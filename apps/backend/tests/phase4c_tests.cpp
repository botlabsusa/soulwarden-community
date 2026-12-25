#include <chrono>
#include <filesystem>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>
#include <sqlite3.h>

#include "gamedata/appearance_tables.h"
#include "gamedata/territory_data.h"
#include "server/http/admin_access.h"
#include "server/http/request_handler.h"
#include "server/http/router.h"
#include "server/http/routes.h"
#include "state/store.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/test_players.h"
#include "world/world.h"

namespace soulwarden::backend::tests {
namespace {

using nlohmann::json;

constexpr const char* kP4cSteam = "76561198000044001";
constexpr const char* kP4cChar = "4c4c4c4c-0000-4000-8000-000000000001";
constexpr const char* kP4cAdminToken = "p4c4-test-admin-token-0123456789abcdef";

struct P4cTestClock final : world::WorldClock {
    time_point current{std::chrono::seconds(1000)};
    std::int64_t wallBase{1798000000000000000LL};
    [[nodiscard]] time_point now() const override { return current; }
    [[nodiscard]] std::int64_t wall_offset_ns() const override { return wallBase; }
};

struct P4cNoopSink final : world::SessionSink {
    void character_lost(world::LostCause) override {}
};

std::string seed_p4c_character(state::Store& store) {
    const auto player = add_player(store, kP4cSteam, "Phase4CTester", kP4cChar, "MonarchGovernor",
                                   state::WorldPosition{9000.0F, 5000.0F, 50.0F});
    return player.account.personaId;
}

void phase4c_schema_v25_and_gamedata(const Options& options) {
    const std::filesystem::path tmpDir = options.workDirectory / "soulwarden-p4c1-test";
    std::error_code ec;
    std::filesystem::remove_all(tmpDir, ec);
    std::filesystem::create_directories(tmpDir, ec);
    const std::filesystem::path dbPath = tmpDir / "p4c1.sqlite3";

    // Create a fresh DB, seed a character, then downgrade to v24 to verify automatic v24 -> v25 migration.
    {
        state::Store s1;
        check(s1.open(dbPath.string()), "P4C1: open fresh SQLite store");
        check(s1.schema_version() >= 25, "P4C1: schema_version() >= 25");
        (void)seed_p4c_character(s1);
    }

    {
        sqlite3* db = nullptr;
        check(sqlite3_open(dbPath.c_str(), &db) == SQLITE_OK && db != nullptr, "P4C1: raw sqlite open");
        if (db != nullptr) {
            const char* sql =
                "DROP TABLE IF EXISTS settlement_stations;"
                "DROP TABLE IF EXISTS settlement_lifestyle_buffs;"
                "DROP TABLE IF EXISTS town_project_missions;"
                "PRAGMA user_version=24;";
            check(sqlite3_exec(db, sql, nullptr, nullptr, nullptr) == SQLITE_OK,
                  "P4C1: simulate existing v24 database");
            sqlite3_close(db);
        }
    }

    state::Store store;
    check(store.open(dbPath.string()), "P4C1: reopen and auto-migrate v24 -> v25");
    check(store.find_character(kP4cChar).has_value(), "P4C1: existing character preserved across v24 -> v25 migration");

    state::SettlementStationRow stRow{12, "forge", 4, "2026-12-25T17:00:00Z"};
    check(store.upsert_settlement_station(stRow), "P4C1: upsert settlement_stations");
    const auto stList = store.list_settlement_stations(12);
    check(stList.size() == 1 && stList[0].stationId == "forge" && stList[0].tier == 4,
          "P4C1: list_settlement_stations returns persisted row");

    state::SettlementLifestyleBuffRow bRow{12, "armorer_inspiration", true, 1000, 260200};
    check(store.upsert_settlement_lifestyle_buff(bRow), "P4C1: upsert settlement_lifestyle_buffs");
    const auto bList = store.list_settlement_lifestyle_buffs(12);
    check(bList.size() == 1 && bList[0].active && bList[0].expiresAt == 260200,
          "P4C1: list_settlement_lifestyle_buffs returns persisted row");

    state::TownProjectMissionRow mRow;
    mRow.characterId = kP4cChar;
    mRow.territoryId = 12;
    mRow.templateId = "tp_armaments_iron_weapons";
    mRow.title = "Armaments: Forge Iron Weaponry";
    mRow.category = "Crafting/Armaments";
    mRow.objectiveText = "Deliver 10 Iron Armaments";
    mRow.targetCount = 10;
    mRow.xpReward = 1450;
    mRow.standingReward = 350;
    mRow.coinReward = 2500;
    std::uint64_t mid = 0;
    check(store.insert_town_project_mission(mRow, &mid) && mid > 0, "P4C1: insert town_project_missions");
    const auto foundM = store.find_town_project_mission(mid);
    check(foundM.has_value() && foundM->title == mRow.title, "P4C1: find_town_project_mission returns inserted row");

    const std::filesystem::path gdPath = (std::getenv("SOULWARDEN_GAMEDATA_DIR") ? std::filesystem::path(std::getenv("SOULWARDEN_GAMEDATA_DIR")) : (std::filesystem::path(std::getenv("HOME") ? std::getenv("HOME") : ".") / ".local/share/soulwarden/gamedata")) / "territory-data.json";
    if (std::filesystem::exists(gdPath)) {
        gamedata::TerritoryData td;
        check(td.load(gdPath.string()), "P4C1: load extracted territory-data.json: " + td.error());
        check(td.settlements().size() == 13, "P4C1: territory-data.json has 13 settlements");
        check(td.stations().size() == 10, "P4C1: territory-data.json has 10 stations");
        check(td.lifestyle_buffs().size() == 12, "P4C1: territory-data.json has 12 lifestyle buffs");
        check(td.mission_templates().size() == 12, "P4C1: territory-data.json has 12 mission templates");
    }

    std::filesystem::remove_all(tmpDir, ec);
}

void phase4c_stations_and_lifestyle_buffs(const Options& options) {
    const std::filesystem::path dbPath = options.workDirectory / "soulwarden-p4c2-test.sqlite3";
    std::error_code ec;
    std::filesystem::remove(dbPath, ec);

    state::Store store;
    check(store.open(dbPath.string()), "P4C2: open store");
    gamedata::AppearanceTables appearance;
    P4cTestClock clock;
    world::World world(clock, store, appearance);

    check(world.territory().station_tier(12, "forge") == 5, "P4C2: default Monarch's Bluffs Forge is Tier 5");
    check(world.territory().set_station_tier(12, "forge", 3).ok(), "P4C2: set Monarch's Bluffs Forge to Tier 3");
    check(world.territory().station_tier(12, "forge") == 3, "P4C2: persisted Forge tier reads back as 3");
    check(!world.territory().set_station_tier(12, "forge", 9).ok(), "P4C2: tier 9 rejected");
    check(!world.territory().set_station_tier(999, "forge", 5).ok(), "P4C2: unknown settlement rejected");

    const std::uint64_t t0 = 1766680000ULL;
    const auto act = world.territory().activate_buff(12, "armorer_inspiration", false, t0);
    check(act.ok() && act.affectedCount == 1, "P4C2: activate Armorer's Inspiration in Monarch's Bluffs");
    check(world.territory().active_crafting_gs_bonus(12, "armorer_inspiration", t0 + 100) == 5,
          "P4C2: Armorer's Inspiration grants +5 Min GS while active");
    check(world.territory().active_crafting_gs_bonus(12, "armorer_inspiration", t0 + 259200) == 0,
          "P4C2: Armorer's Inspiration expires cleanly at +259,200s (72h)");

    const auto presetRes = world.territory().renew_all_buffs(12, "crafting_gs", false, t0 + 1000);
    check(presetRes.ok() && presetRes.affectedCount == 5, "P4C2: renew_all_buffs(preset=crafting_gs) activates 5 buffs");
    check(world.territory().active_buffs(12, t0 + 2000).size() == 5, "P4C2: 5 active buffs in Monarch's Bluffs");

    const auto allRes = world.territory().activate_buff(0, "healthy_toast", true, t0 + 2000);
    check(allRes.ok() && allRes.affectedCount == 13, "P4C2: activate_buff(allSettlements=true) hits all 13 settlements");

    const auto deact = world.territory().deactivate_buff(12, "armorer_inspiration", false);
    check(deact.ok() && deact.affectedCount == 1, "P4C2: deactivate Armorer's Inspiration");
    check(world.territory().active_crafting_gs_bonus(12, "armorer_inspiration", t0 + 2500) == 0,
          "P4C2: deactivated buff returns 0 GS bonus");

    std::filesystem::remove(dbPath, ec);
}

void phase4c_town_project_missions_and_solo_tuning(const Options& options) {
    const std::filesystem::path dbPath = options.workDirectory / "soulwarden-p4c3-test.sqlite3";
    std::error_code ec;
    std::filesystem::remove(dbPath, ec);

    state::Store store;
    check(store.open(dbPath.string()), "P4C3: open store");
    const std::string persona = seed_p4c_character(store);
    check(store.set_currency(kP4cChar, state::kCurrencyCoin, 1000ULL), "P4C3: seed initial 10.00 coin");

    gamedata::AppearanceTables appearance;
    P4cTestClock clock;
    world::World world(clock, store, appearance);
    P4cNoopSink sink;
    const auto entered = world.enter(1, sink, kP4cChar, persona);
    check(entered.entity != nullptr, "P4C3: character enters world");

    world::SoloTuning tuning = world.solo_tuning();
    tuning.characterXpMultiplier = 2.0F;
    tuning.coinMultiplier = 2.0F;
    (void)world.set_solo_tuning(tuning);

    const auto ref = world.territory().refresh_board(12, kP4cChar);
    check(ref.ok() && ref.affectedCount == 6, "P4C3: refresh_board populates 6 available missions");

    const auto missions = store.list_town_project_missions(kP4cChar, 12);
    check(missions.size() == 6 && missions[0].status == "available", "P4C3: 6 available missions persisted in SQLite");
    const std::uint64_t missionId = missions[0].id;
    const std::uint32_t targetCount = missions[0].targetCount;
    const std::uint64_t baseXp = missions[0].xpReward;
    const std::uint64_t baseStanding = missions[0].standingReward;
    const std::uint64_t baseCoin = missions[0].coinReward;

    const auto started = world.territory().start_mission(kP4cChar, 12, missionId);
    check(started.ok() && started.mission.has_value() && started.mission->status == "active",
          "P4C3: start_mission transitions mission to active");

    const auto earlyComplete = world.territory().complete_mission(kP4cChar, missionId);
    check(!earlyComplete.ok() && earlyComplete.error == world::TerritoryError::missionNotReady,
          "P4C3: complete_mission rejects incomplete mission");

    const auto prog1 = world.territory().progress_mission(kP4cChar, missionId, 1);
    check(prog1.ok() && prog1.mission->currentCount == 1, "P4C3: progress_mission increments by 1");
    const auto prog2 = world.territory().progress_mission(kP4cChar, missionId, targetCount + 5);
    check(prog2.ok() && prog2.mission->currentCount == targetCount, "P4C3: progress_mission clamps at targetCount");

    const auto done = world.territory().complete_mission(kP4cChar, missionId);
    check(done.ok() && done.mission.has_value() && done.mission->status == "completed",
          "P4C3: complete_mission transitions mission to completed");
    check(done.xpAwarded == baseXp * 2, "P4C3: XP reward scaled 2.0x by SoloTuning");
    check(done.coinAwarded == baseCoin * 2, "P4C3: Coin reward scaled 2.0x by SoloTuning");
    check(done.standingAwarded == baseStanding, "P4C3: Territory Standing reward awarded");
    check(store.currency(kP4cChar, state::kCurrencyCoin) == 1000ULL + baseCoin * 2,
          "P4C3: character wallet coin increased by scaled mission reward");

    const auto ref2 = world.territory().refresh_board(12, kP4cChar);
    check(ref2.ok() && ref2.affectedCount == 6, "P4C3: second refresh_board succeeds");
    const auto afterRefresh = store.list_town_project_missions(kP4cChar, 12);
    std::size_t completedCnt = 0;
    for (const auto& m : afterRefresh) {
        if (m.status == "completed") {
            ++completedCnt;
        }
    }
    check(completedCnt == 1, "P4C3: refresh_board preserves completed mission history");

    std::filesystem::remove(dbPath, ec);
}

void phase4c_admin_http_auth_and_roundtrip(const Options& options) {
    const std::filesystem::path dbPath = options.workDirectory / "soulwarden-p4c4-test.sqlite3";
    std::error_code ec;
    std::filesystem::remove(dbPath, ec);

    state::Store store;
    check(store.open(dbPath.string()), "P4C4: open store");
    (void)seed_p4c_character(store);

    gamedata::AppearanceTables appearance;
    P4cTestClock clock;
    world::World world(clock, store, appearance);
    world.tick();
    server::http::AdminAccess access;
    check(access.add(kP4cAdminToken, kP4cSteam), "P4C4: register admin token");

    server::http::Router router;
    const server::http::Services services{store, "127.0.0.1:32210", "test-version", "", appearance, world};
    server::http::register_admin_routes(router, services, access);

    const auto dispatch = [&](const std::string& method,
                              const std::string& target,
                              const std::string& body,
                              bool withAuth) {
        service::HttpRequest req;
        req.method = method;
        const std::size_t qpos = target.find('?');
        req.path = qpos == std::string::npos ? target : target.substr(0, qpos);
        req.query = qpos == std::string::npos ? "" : target.substr(qpos + 1);
        req.target = target;
        req.body = body;
        if (withAuth) {
            req.headers.emplace_back(server::http::kAdminTokenHeader, kP4cAdminToken);
        }
        return server::http::handle_request(router, req);
    };

    const auto unauthGet = dispatch("GET", "/admin/v1/territory", "", false);
    check(unauthGet.status == 401, "P4C4: unauthenticated GET /admin/v1/territory returns HTTP 401");
    const auto unauthPost = dispatch("POST", "/admin/v1/territory",
                                     json{{"action", "activate_buff"}, {"territoryId", 12}, {"buffId", "armorer_inspiration"}}.dump(),
                                     false);
    check(unauthPost.status == 401, "P4C4: unauthenticated POST /admin/v1/territory returns HTTP 401");

    const auto postBuff = dispatch("POST", "/admin/v1/territory",
                                   json{{"action", "activate_buff"}, {"territoryId", 12}, {"buffId", "armorer_inspiration"}}.dump(),
                                   true);
    check(postBuff.status == 200, "P4C4: authenticated POST activate_buff returns HTTP 200");

    const auto postStation = dispatch("POST", "/admin/v1/territory",
                                      json{{"action", "set_station_tier"}, {"territoryId", 12}, {"stationId", "forge"}, {"tier", 4}}.dump(),
                                      true);
    check(postStation.status == 200, "P4C4: authenticated POST set_station_tier returns HTTP 200");

    const auto postRefresh = dispatch("POST", "/admin/v1/territory",
                                      json{{"action", "refresh_board"}, {"territoryId", 12}, {"characterId", kP4cChar}}.dump(),
                                      true);
    check(postRefresh.status == 200, "P4C4: authenticated POST refresh_board returns HTTP 200");

    const auto authGet = dispatch("GET", "/admin/v1/territory?territoryId=12", "", true);
    check(authGet.status == 200, "P4C4: authenticated GET /admin/v1/territory returns HTTP 200");
    const json snap = json::parse(authGet.body);
    check(snap.value("schemaVersion", 0) >= 25, "P4C4: snapshot schemaVersion >= 25");
    check(snap.value("settlementCount", 0) == 13, "P4C4: snapshot settlementCount == 13");
    check(snap.value("buffCatalogCount", 0) == 12, "P4C4: snapshot buffCatalogCount == 12");
    check(snap.value("activeBuffCount", 0) == 1, "P4C4: snapshot activeBuffCount == 1");
    check(snap.contains("settlements") && snap["settlements"].size() == 1, "P4C4: filtered settlements size == 1");
    check(snap.contains("missions") && snap["missions"].size() == 6, "P4C4: snapshot contains 6 refreshed missions");

    const std::uint64_t mid = snap["missions"][0]["id"].get<std::uint64_t>();
    const std::uint32_t tcnt = snap["missions"][0]["targetCount"].get<std::uint32_t>();
    check(dispatch("POST", "/admin/v1/territory",
                   json{{"action", "start_mission"}, {"characterId", kP4cChar}, {"territoryId", 12}, {"missionId", mid}}.dump(),
                   true).status == 200,
          "P4C4: POST start_mission returns HTTP 200");
    check(dispatch("POST", "/admin/v1/territory",
                   json{{"action", "progress_mission"}, {"characterId", kP4cChar}, {"missionId", mid}, {"delta", tcnt}}.dump(),
                   true).status == 200,
          "P4C4: POST progress_mission returns HTTP 200");
    const auto compResp = dispatch("POST", "/admin/v1/territory",
                                   json{{"action", "complete_mission"}, {"characterId", kP4cChar}, {"missionId", mid}}.dump(),
                                   true);
    check(compResp.status == 200, "P4C4: POST complete_mission returns HTTP 200");
    const json compJson = json::parse(compResp.body);
    check(compJson.value("ok", false) && compJson.value("xpAwarded", 0ULL) > 0 && compJson.value("standingAwarded", 0ULL) > 0,
          "P4C4: complete_mission response includes xpAwarded and standingAwarded");

    std::filesystem::remove(dbPath, ec);
}

} // namespace

std::vector<Case> phase4c_cases() {
    return {
        {"P4C1", "Schema v25 auto-migration, CRUD, and territory-data.json load", phase4c_schema_v25_and_gamedata},
        {"P4C2", "Territory Planning station tiers and 3-day Lifestyle Buffs", phase4c_stations_and_lifestyle_buffs},
        {"P4C3", "Town Project Board mission lifecycle with SoloTuning reward scaling", phase4c_town_project_missions_and_solo_tuning},
        {"P4C4", "/admin/v1/territory strict 401 auth boundary and live HTTP round-trip", phase4c_admin_http_auth_and_roundtrip},
    };
}

} // namespace soulwarden::backend::tests

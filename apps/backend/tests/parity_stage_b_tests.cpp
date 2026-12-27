// Stage B (Aeternum new-player parity) tests:
// - PB1: schema v29 migration + rested XP offline-in-settlement accrual (<8h grace = 0, >8h accrues +1%/hr up to the 150% cap,
//   outside a settlement = 0, persists across reload).
// - PB2: rested XP 1:1 drain on character XP gain (2x while the pool lasts, partial pool +780 with 50 rested -> +830, no drain on
//   trade skill / weapon mastery XP, replicated in the restedExp field, integrates with SoloTuning).
// - PB3: transmog / Styleselector auto-unlock on gear acquire (starter gear, inventory grant, SQLite persistence, idempotent,
//   /admin/v1/transmog).
// - PB4: zero regression with rested_xp == 0, unlockAllStoreCosmetics on/off, /admin/v1/rested round-trip.

#include <chrono>
#include <cstdio>
#include <future>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include <sqlite3.h>
#include <nlohmann/json.hpp>

#include "core/encoding/base64.h"
#include "gamedata/housing_data.h"
#include "gamedata/item_catalog.h"
#include "gamedata/poi_data.h"
#include "gamedata/progression_tables.h"
#include "gamedata/quest_data.h"
#include "server/http/admin_access.h"
#include "server/http/request_handler.h"
#include "server/http/router.h"
#include "server/http/routes.h"
#include "server/hub/wire.h"
#include "server/rep/states/state_codecs.h"
#include "state/creation_data.h"
#include "state/store.h"
#include "state/world.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/manual_clock.h"
#include "support/test_players.h"
#include "world/solo_tuning.h"
#include "world/world.h"

namespace soulwarden::backend::tests {
namespace {

using nlohmann::json;

std::string hex_text(const server::hub::Bytes& data) {
    std::string out;
    char buffer[3];
    for (const std::uint8_t byte : data) {
        std::snprintf(buffer, sizeof buffer, "%02x", byte);
        out += buffer;
    }
    return out;
}
using namespace std::chrono_literals;

constexpr const char* kPbAdminToken = "parity-stage-b-admin-token-0123456789abcdef";
constexpr const char* kWindsward = "pb-windsward";
constexpr const char* kWild = "pb-wild";

std::filesystem::path game_data_dir() {
    const char* home = std::getenv("HOME");
    return std::filesystem::path(home != nullptr ? home : ".") / ".local/share/soulwarden/gamedata";
}

struct Sink : world::SessionSink {
    void character_lost(world::LostCause) override {}
};

struct StageBHost {
    ManualClock clock;
    state::Store store;
    gamedata::AppearanceTables tables;
    gamedata::ItemCatalog catalog;
    gamedata::ProgressionTables progression;
    gamedata::QuestData quests;
    gamedata::PoiData pois;
    gamedata::HousingData housing;
    std::unique_ptr<world::World> world;
    std::filesystem::path dbPath;
    bool dataLoaded{false};
    Sink sink;
    world::SessionId nextSession{100};

    explicit StageBHost(const std::string& name, bool fileDb = false) {
        if (fileDb) {
            dbPath = std::filesystem::temp_directory_path() / ("soulwarden-" + name + ".sqlite");
            std::filesystem::remove(dbPath);
            (void)store.open(dbPath.string());
        } else {
            (void)store.open(":memory:");
        }
        const std::filesystem::path dir = game_data_dir();
        const bool questsOk = quests.load((dir / "quest-data.json").string());
        const bool progressionOk = progression.load((dir / "progression-tables.json").string());
        const bool catalogOk = catalog.load((dir / "item-catalog.json").string());
        const bool poisOk = pois.load((dir / gamedata::kPoiDataFile).string());
        const bool housingOk = housing.load((dir / gamedata::kHousingDataFile).string());
        dataLoaded = questsOk && progressionOk && catalogOk && poisOk && housingOk;
        world::WorldOptions options;
        options.itemCatalog = &catalog;
        options.progressionTables = &progression;
        options.questData = &quests;
        options.poiData = &pois;
        options.housingData = &housing;
        world = std::make_unique<world::World>(clock, store, tables, options);
        world->start_thread(std::chrono::milliseconds(1));
    }

    ~StageBHost() {
        world.reset();
        if (!dbPath.empty()) {
            std::filesystem::remove(dbPath);
        }
    }

    world::SessionId enter(const std::string& characterId, const std::string& personaId) {
        const world::SessionId session = nextSession++;
        world->post([this, session, characterId, personaId](world::World& w) { (void)w.enter(session, sink, characterId, personaId); });
        settle();
        return session;
    }

    void leave(world::SessionId session) {
        world->post([session](world::World& w) { (void)w.leave(session); });
        settle();
    }

    void settle() {
        std::promise<void> done;
        world->post([&done](world::World&) { done.set_value(); });
        done.get_future().wait();
        // A second round so that tasks posted by the first are done too.
        std::promise<void> again;
        world->post([&again](world::World&) { again.set_value(); });
        again.get_future().wait();
    }

    template <class Fn>
    void run(Fn fn) {
        world->post(std::move(fn));
        settle();
    }
};

state::WorldPosition windsward_settlement() {
    return state::WorldPosition{9339.53F, 2690.74F, 88.8F};
}

state::WorldPosition wilderness() {
    return state::WorldPosition{9339.53F, 2100.0F, 60.0F};
}

std::uint64_t level_span(const gamedata::ProgressionTables& tables, std::uint32_t level) {
    return tables.level(level + 1)->experience - tables.level(level)->experience;
}

std::int64_t scalar(const std::filesystem::path& db, const std::string& sql) {
    sqlite3* raw = nullptr;
    if (sqlite3_open(db.string().c_str(), &raw) != SQLITE_OK) {
        sqlite3_close(raw);
        return -1;
    }
    sqlite3_stmt* statement = nullptr;
    std::int64_t value = -1;
    if (sqlite3_prepare_v2(raw, sql.c_str(), -1, &statement, nullptr) == SQLITE_OK && sqlite3_step(statement) == SQLITE_ROW) {
        value = sqlite3_column_int64(statement, 0);
    }
    sqlite3_finalize(statement);
    sqlite3_close(raw);
    return value;
}

bool exec_sql(const std::filesystem::path& db, const char* sql) {
    sqlite3* raw = nullptr;
    if (sqlite3_open(db.string().c_str(), &raw) != SQLITE_OK) {
        sqlite3_close(raw);
        return false;
    }
    const bool ok = sqlite3_exec(raw, sql, nullptr, nullptr, nullptr) == SQLITE_OK;
    sqlite3_close(raw);
    return ok;
}

// ---- PB1 ---------------------------------------------------------------------------------------------------------------

void pb1_schema_and_accrual(const Options&) {
    // Migration from a v28 database that already has a progress row.
    {
        const std::filesystem::path db = std::filesystem::temp_directory_path() / "soulwarden-pb1-v28.sqlite";
        std::filesystem::remove(db);
        {
            state::Store store;
            check(store.open(db.string()), "PB1: a new database opens at schema 29");
        }
        check(scalar(db, "PRAGMA user_version") >= 29, "PB1: a new database has user_version >= 29");
        // Make it look like v28: drop the new columns and table, set the version back.
        check(exec_sql(db, "ALTER TABLE character_progress DROP COLUMN rested_xp; ALTER TABLE character_progress DROP COLUMN last_logout_at;"
                           "ALTER TABLE character_progress DROP COLUMN last_logout_in_sanctuary; DROP TABLE character_transmog_unlocks;"
                           "PRAGMA user_version=28;"),
              "PB1: the database is put back to schema 28");
        check(scalar(db, "PRAGMA user_version") == 28, "PB1: user_version 28 before the migration");
        {
            state::Store store;
            check(store.open(db.string()), "PB1: a schema 28 database opens and migrates");
            check(store.schema_version() >= 29, "PB1: Store::schema_version reports >= 29");
        }
        check(scalar(db, "PRAGMA user_version") >= 29, "PB1: the migration sets user_version >= 29");
        check(scalar(db, "SELECT COUNT(*) FROM pragma_table_info('character_progress') WHERE name IN ('rested_xp','last_logout_at','last_logout_in_sanctuary')") == 3,
              "PB1: character_progress has rested_xp, last_logout_at, last_logout_in_sanctuary");
        check(scalar(db, "SELECT COUNT(*) FROM sqlite_master WHERE type='table' AND name='character_transmog_unlocks'") == 1,
              "PB1: character_transmog_unlocks exists");
        {
            state::Store store;
            check(store.open(db.string()) && scalar(db, "PRAGMA user_version") >= 29, "PB1: opening again is idempotent");
        }
        std::filesystem::remove(db);
    }

    StageBHost host("pb1", true);
    check(host.dataLoaded, "PB1: game data (progression, catalog, poi, housing) loads");
    const Player town = add_player(host.store, "76561198000006101", "Rested Town", kWindsward, "RestedTown", windsward_settlement());
    const Player wild = add_player(host.store, "76561198000006102", "Rested Wild", kWild, "RestedWild", wilderness());
    check(host.store.rested(kWindsward).restedXp == 0 && host.store.rested(kWindsward).lastLogoutAt == 0,
          "PB1: an existing character starts with rested_xp 0 and no logout");

    world::SessionId s = host.enter(kWindsward, town.account.personaId);
    bool inTown = false;
    bool inWild = true;
    host.run([&](world::World& w) {
        if (const world::Entity* e = w.find_character(kWindsward)) inTown = w.in_settlement(*e);
    });
    check(inTown, "PB1: the Windsward settlement center is in a settlement");
    host.leave(s);
    const state::RestedRow logout = host.store.rested(kWindsward);
    check(logout.lastLogoutAt > 0 && logout.lastLogoutInSanctuary, "PB1: logout in Windsward records the time and the settlement flag");

    world::SessionId sw = host.enter(kWild, wild.account.personaId);
    host.run([&](world::World& w) {
        if (const world::Entity* e = w.find_character(kWild)) inWild = w.in_settlement(*e);
    });
    check(!inWild, "PB1: a place in the wilderness is not in a settlement");
    host.leave(sw);
    check(!host.store.rested(kWild).lastLogoutInSanctuary && host.store.rested(kWild).lastLogoutAt > 0,
          "PB1: logout in the wilderness records the time without the settlement flag");

    // Under the 8 hour grace: nothing.
    host.clock.advance(7h);
    s = host.enter(kWindsward, town.account.personaId);
    check(host.store.rested(kWindsward).restedXp == 0, "PB1: 7 hours offline in a settlement gives no rested XP");
    host.leave(s);

    // Exactly 8 hours: still nothing (more than 8 hours is needed).
    host.clock.advance(8h);
    s = host.enter(kWindsward, town.account.personaId);
    check(host.store.rested(kWindsward).restedXp == 0, "PB1: 8 hours offline gives no rested XP");
    host.leave(s);

    // 8 h + 10 h: 10% of the level XP.
    host.clock.advance(18h);
    s = host.enter(kWindsward, town.account.personaId);
    const std::uint32_t level = host.store.progress(kWindsward).level;
    const std::uint64_t span = level_span(host.progression, level);
    const std::uint64_t expected = span * 10 / 100;
    const std::uint64_t got = host.store.rested(kWindsward).restedXp;
    check(got == expected && got > 0, "PB1: 18 hours offline in a settlement gives 10% of the level XP (got " + std::to_string(got)
                                          + ", expected " + std::to_string(expected) + ")");
    std::uint64_t entityRested = 0;
    host.run([&](world::World& w) {
        if (const world::Entity* e = w.find_character(kWindsward)) entityRested = e->progression.restedExperience;
    });
    check(entityRested == got, "PB1: the entity in the world has the accrued rested pool");
    check(host.store.rested(kWindsward).lastLogoutAt == 0, "PB1: the logout is consumed at the world entry");
    host.leave(s);

    // Wilderness: long offline gives nothing.
    host.clock.advance(40h);
    sw = host.enter(kWild, wild.account.personaId);
    check(host.store.rested(kWild).restedXp == 0, "PB1: 40 hours offline outside a settlement gives no rested XP");
    host.leave(sw);

    // Cap: a very long offline time stops at 150%.
    host.clock.advance(2000h);
    s = host.enter(kWindsward, town.account.personaId);
    const std::uint32_t level2 = host.store.progress(kWindsward).level;
    const std::uint64_t cap = level_span(host.progression, level2) * 3 / 2;
    check(host.store.rested(kWindsward).restedXp == cap, "PB1: the rested pool caps at 150% of the level XP (" + std::to_string(cap) + ")");
    host.leave(s);

    // Persistence across reload.
    host.world.reset();
    {
        state::Store reopened;
        check(reopened.open(host.dbPath.string()) && reopened.rested(kWindsward).restedXp == cap,
              "PB1: the rested pool persists across a reload of the database");
    }
}

// ---- PB2 ---------------------------------------------------------------------------------------------------------------

void pb2_drain(const Options&) {
    StageBHost host("pb2");
    check(host.dataLoaded, "PB2: game data loads");
    const Player p = add_player(host.store, "76561198000006201", "Drain", "pb-drain", "DrainChar", windsward_settlement());
    const std::string id = "pb-drain";
    (void)host.enter(id, p.account.personaId);

    auto xp = [&] { return host.store.progress(id).experience; };
    auto pool = [&] { return host.store.rested(id).restedXp; };
    auto give = [&](std::uint64_t amount, bool rested = true) {
        host.run([&](world::World& w) { (void)w.progress().add_experience(id, amount, true, rested); });
    };

    host.run([&](world::World& w) { (void)w.progress().set_rested_experience(id, 1000); });
    const std::uint64_t before = xp();
    give(100);
    check(xp() == before + 200 && pool() == 900, "PB2: 100 XP with a pool of 1000 gives 200 and leaves 900");

    // Partial pool: +780 with 50 rested -> +830, pool 0.
    host.run([&](world::World& w) { (void)w.progress().set_rested_experience(id, 50); });
    const std::uint64_t beforePartial = xp();
    give(780);
    check(xp() == beforePartial + 830 && pool() == 0, "PB2: +780 XP with 50 rested gives +830 and empties the pool");

    // Pool empty: normal XP.
    const std::uint64_t beforeEmpty = xp();
    give(40);
    check(xp() == beforeEmpty + 40 && pool() == 0, "PB2: with an empty pool the gain is unchanged");

    // Quest-style plan (plan_experience) drains too.
    host.run([&](world::World& w) { (void)w.progress().set_rested_experience(id, 500); });
    const std::uint64_t beforePlan = xp();
    host.run([&](world::World& w) {
        world::Progress::Plan plan = w.progress().plan_experience(id, 120);
        if (plan.ok() && w.progress().write(plan)) {
            (void)w.progress().finish(plan, "pb2 plan");
        }
    });
    check(xp() == beforePlan + 240 && pool() == 380, "PB2: a planned gain (quest turn-in path) of 120 gives 240 and drains 120");

    // Trade skill and weapon mastery do not drain.
    host.run([&](world::World& w) {
        (void)w.skills().add_experience(id, "Mining", 50);
        (void)w.skills().add_experience(id, "FireMagicAbilityTable", 50);
    });
    check(pool() == 380, "PB2: trade skill and weapon mastery XP do not drain the rested pool");

    // Admin grant does not drain.
    const std::uint64_t beforeAdmin = xp();
    give(30, false);
    check(xp() == beforeAdmin + 30 && pool() == 380, "PB2: an explicit admin XP grant does not drain the rested pool");

    // SoloTuning: character XP multiplier applies first, then the rested bonus doubles the scaled amount.
    world::SoloTuning tuning = host.world->solo_tuning();
    tuning.characterXpMultiplier = 2.0F;
    check(host.world->set_solo_tuning(tuning), "PB2: characterXpMultiplier 2");
    const std::uint64_t beforeTuned = xp();
    give(50);
    check(xp() == beforeTuned + 200 && pool() == 280, "PB2: 50 XP x2 SoloTuning = 100, plus 100 rested bonus = 200, pool 380 -> 280");
    tuning.characterXpMultiplier = 1.0F;
    tuning.restedXpEnabled = false;
    check(host.world->set_solo_tuning(tuning), "PB2: restedXpEnabled false");
    const std::uint64_t beforeOff = xp();
    give(20);
    check(xp() == beforeOff + 20 && pool() == 280, "PB2: restedXpEnabled=false: no bonus and no drain");
    tuning.restedXpEnabled = true;
    check(host.world->set_solo_tuning(tuning), "PB2: restedXpEnabled true again");

    // Replication: the owner progression state carries restedExp.
    world::Entity entity;
    entity.progression.level = 3;
    entity.progression.experience = 950;
    entity.progression.restedExperience = 0x01020304;
    const std::string hex = hex_text(server::rep::encode_progression_state(entity, server::rep::View::owner, host.clock));
    check(hex.size() >= 8 && hex.substr(hex.size() - 8) == "01020304", "PB2: restedExp of the Progression state carries the pool (" + hex + ")");
    std::uint64_t live = 0;
    host.run([&](world::World& w) {
        if (const world::Entity* e = w.find_character(id)) live = e->progression.restedExperience;
    });
    check(live == 280, "PB2: the live entity pool follows the drains");
    const world::Entity* snapshot = nullptr;
    (void)snapshot;
    world::Entity copy;
    host.run([&](world::World& w) {
        if (const world::Entity* e = w.find_character(id)) copy = *e;
    });
    const std::string liveHex = hex_text(server::rep::encode_progression_state(copy, server::rep::View::owner, host.clock));
    check(liveHex.substr(liveHex.size() - 8) == "00000118", "PB2: the live character replicates restedExp 280 (" + liveHex + ")");
}

// ---- PB3 ---------------------------------------------------------------------------------------------------------------

std::set<std::uint32_t> unlock_set(state::Store& store, const std::string& id) {
    std::set<std::uint32_t> out;
    for (const state::TransmogUnlockRow& row : store.list_transmog_unlocks(id)) {
        out.insert(row.appearanceCrc);
    }
    return out;
}

void pb3_transmog(const Options&) {
    StageBHost host("pb3");
    check(host.dataLoaded, "PB3: game data loads");
    server::http::Router router;
    const server::http::Services services{host.store, "127.0.0.1:32210", "test-version", "", host.tables, *host.world};
    server::http::register_gateway_routes(router, services);
    server::http::AdminAccess access;
    check(access.add(kPbAdminToken, "76561198000006300"), "PB3: admin token");
    server::http::register_admin_routes(router, services, access);

    state::AccountOrigin origin{};
    const auto account = host.store.login_account("76561198000006301", "Transmog", false, origin);
    state::AppearanceNames appearance;
    appearance.fill("none");
    appearance[state::kAppearanceGender] = "Male";
    service::HttpRequest request;
    request.method = "POST";
    request.host = "gateway.test";
    request.path = "/prod/game/worlds/" + state::local_world().worldId + "/characters";
    request.target = request.path;
    request.headers.emplace_back("x-nw-auth", encoding::local_jwt(json{{"personaId", account->personaId}}.dump()));
    state::MenuDocument document;
    document.name = "TransmogOcc";
    document.appearance = appearance;
    document.backstory = "Archetype_Occultist";
    document.worldId = state::local_world().worldId;
    request.body = json{{"Name", document.name}, {"CharacterCreationParams", state::make_menu_document(document)}}.dump();
    std::string route;
    const service::HttpResponse reply = router.dispatch(request, route);
    check(reply.status == 200, "PB3: the Occultist character is created");
    const std::string id = reply.status == 200 ? json::parse(reply.body)["Character"]["CharacterId"].get<std::string>() : "";

    const gamedata::ItemDefinition* chest = host.catalog.find("OccultistArchetypeChest");
    check(chest != nullptr && chest->armorAppearanceM != 0 && chest->armorAppearanceF != 0, "PB3: OccultistArchetypeChest has appearance CRCs");
    std::set<std::uint32_t> starterExpected;
    std::size_t gearItems = 0;
    for (const state::ItemRow& item : host.store.list_items(id)) {
        if (const gamedata::ItemDefinition* def = host.catalog.find(item.itemId)) {
            if (def->armorAppearanceM != 0) starterExpected.insert(def->armorAppearanceM);
            if (def->armorAppearanceF != 0) starterExpected.insert(def->armorAppearanceF);
            if (def->armorAppearanceM != 0 || def->armorAppearanceF != 0) ++gearItems;
        }
    }
    const std::set<std::uint32_t> starter = unlock_set(host.store, id);
    check(gearItems > 0 && !starterExpected.empty() && starter == starterExpected,
          "PB3: character creation records the starter gear appearances (" + std::to_string(starter.size()) + " unlocks)");
    check(chest != nullptr && starter.count(chest->armorAppearanceM) == 1, "PB3: the starter Occultist chest look is collected");

    // Inventory grant of another armor piece.
    const gamedata::ItemDefinition* reward = host.catalog.find("OccultistArchetypeFeet_Upgrade");
    check(reward != nullptr && reward->armorAppearanceM != 0, "PB3: the reward item has an appearance");
    world::ItemResult given;
    host.run([&](world::World& w) { given = w.inventory().give(id, "OccultistArchetypeFeet_Upgrade", 1); });
    // The character is not in the world: give still writes rows? Check holdings from store.
    bool hasReward = false;
    for (const state::ItemRow& item : host.store.list_items(id)) {
        hasReward = hasReward || item.itemId == "OccultistArchetypeFeet_Upgrade";
    }
    const std::set<std::uint32_t> afterGrant = unlock_set(host.store, id);
    check(given.ok() && hasReward && reward != nullptr && afterGrant.count(reward->armorAppearanceM) == 1,
          "PB3: an inventory grant records the appearance of the new gear");

    // Idempotent: give again.
    const std::size_t countBefore = host.store.list_transmog_unlocks(id).size();
    host.run([&](world::World& w) { (void)w.inventory().give(id, "OccultistArchetypeFeet_Upgrade", 1); });
    check(host.store.list_transmog_unlocks(id).size() == countBefore, "PB3: a duplicate item adds no duplicate unlock");

    // Kept after the item is gone: remove from the bag is not tested here; clearing is admin only.
    // Admin GET.
    const auto admin = [&](const char* method, const std::string& path, const std::string& body, bool token = true) {
        service::HttpRequest r;
        r.method = method;
        const auto q = path.find('?');
        r.path = q == std::string::npos ? path : path.substr(0, q);
        r.query = q == std::string::npos ? "" : path.substr(q + 1);
        r.target = path;
        r.body = body;
        if (token) r.headers.emplace_back(server::http::kAdminTokenHeader, kPbAdminToken);
        return server::http::handle_request(router, r);
    };
    const auto listed = admin("GET", "/admin/v1/transmog?characterId=" + id, "");
    bool shape = false;
    if (listed.status == 200) {
        const json doc = json::parse(listed.body);
        shape = doc["unlockCount"].get<std::size_t>() == countBefore && doc["unlocks"].is_array() && !doc["unlocks"].empty()
                && doc["unlocks"][0].contains("appearanceCrc") && doc["unlocks"][0].contains("itemId") && doc["unlocks"][0].contains("unlockedAt");
    }
    check(listed.status == 200 && shape, "PB3: GET /admin/v1/transmog lists appearance CRCs, itemId, unlockedAt");
    check(admin("GET", "/admin/v1/transmog?characterId=" + id, "", false).status != 200, "PB3: /admin/v1/transmog needs the admin token");

    const auto cleared = admin("POST", "/admin/v1/transmog", json{{"characterId", id}, {"action", "clear"}}.dump());
    check(cleared.status == 200 && host.store.list_transmog_unlocks(id).empty(), "PB3: POST clear removes the unlocks");
    const auto synced = admin("POST", "/admin/v1/transmog", json{{"characterId", id}, {"action", "sync"}}.dump());
    check(synced.status == 200 && unlock_set(host.store, id) == afterGrant, "PB3: POST sync collects the appearances of the gear the character has");

    // Persistence: rows are in SQLite (list reads the table).
    bool named = false;
    for (const state::TransmogUnlockRow& row : host.store.list_transmog_unlocks(id)) {
        named = named || (!row.itemId.empty() && !row.unlockedAt.empty());
    }
    check(named, "PB3: unlock rows keep the source item and the time");
}

// ---- PB4 ---------------------------------------------------------------------------------------------------------------

void pb4_no_regression(const Options&) {
    StageBHost host("pb4");
    check(host.dataLoaded, "PB4: game data loads");
    const Player p = add_player(host.store, "76561198000006401", "Plain", "pb-plain", "PlainChar", wilderness());
    const std::string id = "pb-plain";
    (void)host.enter(id, p.account.personaId);
    const std::uint64_t before = host.store.progress(id).experience;
    host.run([&](world::World& w) { (void)w.progress().add_experience(id, 75); });
    check(host.store.progress(id).experience == before + 75 && host.store.rested(id).restedXp == 0,
          "PB4: with rested_xp 0 a gain of 75 gives exactly 75");
    world::Entity copy;
    host.run([&](world::World& w) {
        if (const world::Entity* e = w.find_character(id)) copy = *e;
    });
    const std::string hex = hex_text(server::rep::encode_progression_state(copy, server::rep::View::owner, host.clock));
    check(hex.substr(hex.size() - 8) == "00000000", "PB4: restedExp stays 0 on the wire when the pool is empty");

    server::http::Router router;
    const server::http::Services services{host.store, "127.0.0.1:32210", "test-version", "", host.tables, *host.world};
    server::http::AdminAccess access;
    check(access.add(kPbAdminToken, "76561198000006400"), "PB4: admin token");
    server::http::register_admin_routes(router, services, access);
    const auto admin = [&](const char* method, const std::string& path, const std::string& body, bool token = true) {
        service::HttpRequest r;
        r.method = method;
        const auto q = path.find('?');
        r.path = q == std::string::npos ? path : path.substr(0, q);
        r.query = q == std::string::npos ? "" : path.substr(q + 1);
        r.target = path;
        r.body = body;
        if (token) r.headers.emplace_back(server::http::kAdminTokenHeader, kPbAdminToken);
        return server::http::handle_request(router, r);
    };

    const auto off = admin("POST", "/admin/v1/tuning", R"({"unlockAllStoreCosmetics":false})");
    const auto offGet = admin("GET", "/admin/v1/tuning", "");
    check(off.status == 200 && offGet.status == 200 && !json::parse(offGet.body)["tuning"]["unlockAllStoreCosmetics"].get<bool>(),
          "PB4: unlockAllStoreCosmetics=false round-trips");
    const auto on = admin("POST", "/admin/v1/tuning", R"({"unlockAllStoreCosmetics":true})");
    check(on.status == 200 && host.world->solo_tuning().unlockAllStoreCosmetics, "PB4: unlockAllStoreCosmetics=true round-trips");
    const auto restedTuning = admin("POST", "/admin/v1/tuning", R"({"restedXpEnabled":true,"restedXpAccrualMultiplier":2})");
    check(restedTuning.status == 200 && host.world->solo_tuning().restedXpAccrualMultiplier == 2.0F,
          "PB4: restedXpEnabled and restedXpAccrualMultiplier round-trip through /admin/v1/tuning");

    const auto set = admin("POST", "/admin/v1/rested", json{{"characterId", id}, {"restedXp", 300}}.dump());
    const auto got = admin("GET", "/admin/v1/rested?characterId=" + id, "");
    check(set.status == 200 && got.status == 200 && json::parse(got.body)["restedXp"].get<std::uint64_t>() == 300
              && host.store.rested(id).restedXp == 300,
          "PB4: POST /admin/v1/rested restedXp=300 and GET returns 300");
    const auto add = admin("POST", "/admin/v1/rested", json{{"characterId", id}, {"addRestedXp", 25}}.dump());
    check(add.status == 200 && host.store.rested(id).restedXp == 325, "PB4: addRestedXp=25 makes 325");
    check(admin("GET", "/admin/v1/rested?characterId=" + id, "", false).status != 200, "PB4: /admin/v1/rested needs the admin token");
    check(admin("POST", "/admin/v1/rested", json{{"characterId", "missing"}, {"restedXp", 1}}.dump()).status == 404,
          "PB4: an unknown character is 404");
    check(admin("POST", "/admin/v1/rested", json{{"characterId", id}, {"restedXp", -1}}.dump()).status == 400,
          "PB4: a negative restedXp is refused");

    // With the pool set by admin, the next gain drains.
    const std::uint64_t xpBefore = host.store.progress(id).experience;
    host.run([&](world::World& w) { (void)w.progress().add_experience(id, 25); });
    check(host.store.progress(id).experience == xpBefore + 50 && host.store.rested(id).restedXp == 300,
          "PB4: the admin-set pool gives the bonus on the next gain");
}

} // namespace

std::vector<Case> parity_stage_b_cases() {
    return {
        {"PB1", "Schema v29 + rested XP offline-in-settlement accrual (grace, rate, cap, wilderness, reload)", pb1_schema_and_accrual},
        {"PB2", "Rested XP 1:1 drain on character XP (2x, partial pool, skills untouched, restedExp wire, SoloTuning)", pb2_drain},
        {"PB3", "Transmog auto-unlock on starter gear and inventory grant, idempotent, /admin/v1/transmog", pb3_transmog},
        {"PB4", "Zero regression with rested_xp 0, unlockAllStoreCosmetics toggle, /admin/v1/rested round-trip", pb4_no_regression},
    };
}

} // namespace soulwarden::backend::tests

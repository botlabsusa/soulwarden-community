// Phase 5B (Mounts & Riding) tests:
// - P5B1: Schema v30 migration + mount unlock persistence + 9401_BefriendHorse completion unlocking
//   Moonshadow + Lv 20 Vector_Mounts_PushQuest eligibility.
// - P5B2: Summon / ride / sprint / dismount state transitions (refuses summon with no mount or in
//   combat; applies Riding 50/100/150/200 speed bonuses; sprint consumes stamina; dismounts on
//   command or combat hit).
// - P5B3: Riding progression (cap 250) + Mount Vittles feeding (T1-T4 XP & Riding requirements,
//   3/day daily cap enforced across tiers, persists across store reload).
// - P5B4: /admin/v1/mounts GET/POST round-trip (401 unauthed, 200 authed) + wire message 6268/6271
//   codec & handler verification.

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <future>
#include <memory>
#include <string>
#include <vector>

#include <sqlite3.h>
#include <nlohmann/json.hpp>

#include "gamedata/housing_data.h"
#include "gamedata/item_catalog.h"
#include "gamedata/poi_data.h"
#include "gamedata/progression_tables.h"
#include "gamedata/quest_data.h"
#include "gamedata/stamina_data.h"
#include "server/http/admin_access.h"
#include "server/http/request_handler.h"
#include "server/http/router.h"
#include "server/http/routes.h"
#include "server/rep/mount_messages.h"
#include "state/store.h"
#include "state/world.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/manual_clock.h"
#include "support/test_players.h"
#include "world/mounts.h"
#include "world/world.h"

namespace soulwarden::backend::tests {
namespace {

using nlohmann::json;
using namespace std::chrono_literals;

constexpr const char* kP5bAdminToken = "phase5b-mounts-admin-token-0123456789abcdef";

std::filesystem::path game_data_dir() {
    const char* home = std::getenv("HOME");
    return std::filesystem::path(home != nullptr ? home : ".") / ".local/share/soulwarden/gamedata";
}

bool exec_sql(const std::filesystem::path& path, const std::string& sql) {
    sqlite3* db = nullptr;
    if (sqlite3_open(path.string().c_str(), &db) != SQLITE_OK) {
        if (db != nullptr) sqlite3_close(db);
        return false;
    }
    const bool ok = sqlite3_exec(db, sql.c_str(), nullptr, nullptr, nullptr) == SQLITE_OK;
    sqlite3_close(db);
    return ok;
}

int scalar(const std::filesystem::path& path, const std::string& sql) {
    sqlite3* db = nullptr;
    int value = -1;
    if (sqlite3_open(path.string().c_str(), &db) == SQLITE_OK) {
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db, sql.c_str(), -1, &stmt, nullptr) == SQLITE_OK) {
            if (sqlite3_step(stmt) == SQLITE_ROW) {
                value = sqlite3_column_int(stmt, 0);
            }
            sqlite3_finalize(stmt);
        }
        sqlite3_close(db);
    }
    return value;
}

struct MountSink : world::SessionSink {
    void character_lost(world::LostCause) override {}
};

struct MountTestHost {
    ManualClock clock;
    state::Store store;
    gamedata::AppearanceTables tables;
    gamedata::ItemCatalog catalog;
    gamedata::ProgressionTables progression;
    gamedata::QuestData quests;
    gamedata::PoiData pois;
    gamedata::HousingData housing;
    gamedata::StaminaData stamina;
    std::unique_ptr<world::World> world;
    std::filesystem::path dbPath;
    bool dataLoaded{false};
    MountSink sink;
    world::SessionId nextSession{500};

    explicit MountTestHost(const std::string& name, bool fileDb = false) {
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
        const bool staminaOk = stamina.load((dir / "stamina-data.json").string());
        dataLoaded = questsOk && progressionOk && catalogOk && poisOk && housingOk && staminaOk;
        world::WorldOptions options;
        options.itemCatalog = &catalog;
        options.progressionTables = &progression;
        options.questData = &quests;
        options.poiData = &pois;
        options.housingData = &housing;
        options.staminaData = &stamina;
        world = std::make_unique<world::World>(clock, store, tables, options);
        world->start_thread(std::chrono::milliseconds(1));
    }

    ~MountTestHost() {
        world.reset();
        if (!dbPath.empty()) {
            std::filesystem::remove(dbPath);
        }
    }

    void settle() {
        std::promise<void> done;
        world->post([&done](world::World&) { done.set_value(); });
        done.get_future().get();
    }

    template <class Fn>
    void run(Fn&& fn) {
        std::promise<void> done;
        world->post([&](world::World& w) {
            fn(w);
            done.set_value();
        });
        done.get_future().get();
    }

    world::SessionId enter(const std::string& characterId, const std::string& personaId) {
        const world::SessionId session = nextSession++;
        run([&](world::World& w) { (void)w.enter(session, sink, characterId, personaId); });
        return session;
    }
};

state::WorldPosition everfall_pos() {
    state::WorldPosition pos;
    pos.x = 8950.0F;
    pos.y = 5228.0F;
    pos.z = 151.0F;
    return pos;
}

bool approx(float a, float b, float eps = 0.005F) {
    return std::fabs(a - b) <= eps;
}

// ---- P5B1 ---------------------------------------------------------------------------------------------------------------

void p5b1_schema_unlock_and_quests(const Options&) {
    // 1. Fresh DB opens at schema v30 and v29 -> v30 migration is idempotent.
    {
        const std::filesystem::path db = std::filesystem::temp_directory_path() / "soulwarden-p5b1-schema.sqlite";
        std::filesystem::remove(db);
        {
            state::Store store;
            check(store.open(db.string()), "P5B1: a new database opens at schema 30");
            check(store.schema_version() == 33, "P5B1: Store::schema_version reports 30");
        }
        check(scalar(db, "PRAGMA user_version") == 33, "P5B1: fresh DB has user_version 30");
        // Roll back to simulated v29.
        check(exec_sql(db, "DROP TABLE character_mounts; DROP TABLE character_mount_state; PRAGMA user_version=29;"),
              "P5B1: simulated schema v29 DB prepared");
        check(scalar(db, "PRAGMA user_version") == 29, "P5B1: user_version is 29 before migration");
        {
            state::Store store;
            check(store.open(db.string()), "P5B1: schema v29 database opens and migrates to v30");
            check(store.schema_version() == 33, "P5B1: Store::schema_version reports 30 after migration");
        }
        check(scalar(db, "PRAGMA user_version") == 33, "P5B1: PRAGMA user_version is 30 after migration");
        check(scalar(db, "SELECT COUNT(*) FROM sqlite_master WHERE type='table' AND name IN ('character_mounts','character_mount_state')") == 2,
              "P5B1: character_mounts and character_mount_state tables exist");
        {
            state::Store store;
            check(store.open(db.string()) && scalar(db, "PRAGMA user_version") == 33, "P5B1: reopening v30 is idempotent");
        }
        std::filesystem::remove(db);
    }

    // 2. Mount unlock persistence + 9401_BefriendHorse unlocks Moonshadow + Lv 20 Vector_Mounts_PushQuest eligibility.
    MountTestHost host("p5b1-world", true);
    check(host.dataLoaded, "P5B1: gamedata loads cleanly");
    const Player p = add_player(host.store, "76561198000007501", "RiderOne", "p5b-rider-1", "RiderOne", everfall_pos());
    const std::string id = "p5b-rider-1";
    (void)host.enter(id, p.account.personaId);

    // At level 1, Vector_Mounts_PushQuest should NOT be active yet.
    bool hasVectorAtLv1 = false;
    host.run([&](world::World& w) {
        if (const world::Entity* e = w.find_character(id)) {
            const gamedata::QuestObjective* vec = host.quests.objective("Vector_Mounts_PushQuest");
            check(vec != nullptr, "P5B1: Vector_Mounts_PushQuest exists in quest-data.json");
            for (const world::QuestInstance& q : e->quests.active) {
                if (vec != nullptr && q.objectiveCrc == vec->crc) {
                    hasVectorAtLv1 = true;
                }
            }
        }
    });
    check(!hasVectorAtLv1, "P5B1: Vector_Mounts_PushQuest is not pushed at level 1");

    // Advance character to level 20 -> tick quests -> Vector_Mounts_PushQuest pushed!
    bool hasVectorAtLv20 = false;
    host.run([&](world::World& w) {
        (void)w.progress().set_level(id, 20);
    });
    host.clock.advance(std::chrono::milliseconds(50));
    host.run([&](world::World& w) {
        w.quests().tick();
        if (const world::Entity* e = w.find_character(id)) {
            const gamedata::QuestObjective* vec = host.quests.objective("Vector_Mounts_PushQuest");
            for (const world::QuestInstance& q : e->quests.active) {
                if (vec != nullptr && q.objectiveCrc == vec->crc) {
                    hasVectorAtLv20 = true;
                }
            }
        }
    });
    check(hasVectorAtLv20, "P5B1: Vector_Mounts_PushQuest is automatically pushed at level 20");

    // Completing 9401_BefriendHorse unlocks Moonshadow and sets it active.
    host.run([&](world::World& w) {
        w.mounts().on_quest_completed(id, "9401_BefriendHorse");
    });

    const auto mounts = host.store.list_character_mounts(id);
    const auto st = host.store.mount_state(id);
    check(mounts.size() == 1 && mounts[0].mountId == world::mount_rules::kMountMoonshadowId
              && mounts[0].mountName == world::mount_rules::kMountMoonshadowName
              && mounts[0].mountType == world::mount_rules::kMountTypeHorse,
          "P5B1: completing 9401_BefriendHorse unlocks Moonshadow in character_mounts");
    check(st.activeMountId == world::mount_rules::kMountMoonshadowId,
          "P5B1: Moonshadow is automatically set as active_mount_id");

    // Verify persistence across a fresh Store reopen on the same SQLite file.
    {
        state::Store reopened;
        check(reopened.open(host.dbPath.string()), "P5B1: reopened SQLite database");
        const auto persisted = reopened.list_character_mounts(id);
        const auto persistedState = reopened.mount_state(id);
        check(persisted.size() == 1 && persisted[0].mountId == world::mount_rules::kMountMoonshadowId
                  && persistedState.activeMountId == world::mount_rules::kMountMoonshadowId,
              "P5B1: unlocked mount and active selection persist across Store reload");
    }
}

// ---- P5B2 ---------------------------------------------------------------------------------------------------------------

void p5b2_summon_ride_sprint_dismount(const Options&) {
    MountTestHost host("p5b2");
    check(host.dataLoaded, "P5B2: gamedata loads");
    const Player p = add_player(host.store, "76561198000007502", "RiderTwo", "p5b-rider-2", "RiderTwo", everfall_pos());
    const std::string id = "p5b-rider-2";
    (void)host.enter(id, p.account.personaId);

    // 1. Summon refused when no mount unlocked.
    world::MountActionResult noMountRes;
    host.run([&](world::World& w) { noMountRes = w.mounts().summon(id); });
    check(noMountRes.error == world::MountError::noMountUnlocked, "P5B2: summon refused when no mount is unlocked");

    // 2. Unlock Moonshadow and verify summon at Riding 0 -> base 2.0x speed.
    world::MountActionResult summonRes;
    host.run([&](world::World& w) {
        (void)w.mounts().unlock(id, world::mount_rules::kMountMoonshadowId);
        summonRes = w.mounts().summon(id);
    });
    check(summonRes.ok() && summonRes.mounted && approx(summonRes.moveMultiplier, 2.0F),
          "P5B2: summon succeeds with Moonshadow and applies 2.0x base mounted speed at Riding 0");

    // 3. Verify Riding 50 / 100 / 150 / 200 speed bonuses.
    const std::pair<std::uint32_t, float> tiers[] = {
        {50, 2.0F * 1.048F},
        {100, 2.0F * 1.134F},
        {150, 2.0F * 1.220F},
        {200, 2.0F * 1.251F},
    };
    for (const auto& [rank, expectedMove] : tiers) {
        float observedMove = 0.0F;
        host.run([&](world::World& w) {
            (void)w.skills().set_rank(id, world::mount_rules::kRidingSkillId, gamedata::ProgressionKind::tradeSkill, rank, 0);
            if (world::Entity* e = w.find_character(id)) {
                w.gear().refresh(*e);
                observedMove = e->moveMultiplier;
            }
        });
        check(approx(observedMove, expectedMove),
              "P5B2: Riding rank " + std::to_string(rank) + " applies expected mounted speed bonus");
    }

    // 4. Sprint consumes stamina and boosts move multiplier by 1.20x.
    float staminaBefore = 0.0F;
    float staminaAfter = 0.0F;
    world::MountActionResult sprintRes;
    host.run([&](world::World& w) {
        if (const world::Entity* e = w.find_character(id)) {
            staminaBefore = e->vitals.stamina;
        }
        sprintRes = w.mounts().sprint(id);
        if (const world::Entity* e = w.find_character(id)) {
            staminaAfter = e->vitals.stamina;
        }
    });
    check(sprintRes.ok() && sprintRes.sprinting && staminaAfter < staminaBefore
              && approx(sprintRes.moveMultiplier, 2.0F * 1.251F * 1.20F),
          "P5B2: mount sprint consumes stamina and applies 1.20x sprint multiplier");

    // 5. Explicit dismount restores on-foot speed (1.0x).
    world::MountActionResult dismountRes;
    host.run([&](world::World& w) { dismountRes = w.mounts().dismount(id, "test"); });
    check(dismountRes.ok() && !dismountRes.mounted && approx(dismountRes.moveMultiplier, 1.0F),
          "P5B2: explicit dismount restores on-foot speed multiplier");

    // 6. Combat hit dismounts automatically and blocks re-summon during combat lockout, then allows summon after lockout.
    world::MountActionResult combatSummonBlocked;
    bool mountedAfterCombat = true;
    world::MountActionResult postLockoutSummon;
    host.run([&](world::World& w) {
        (void)w.mounts().summon(id);
        w.mounts().on_combat_event(id, "creature_hit");
        mountedAfterCombat = w.mounts().is_mounted(id);
        combatSummonBlocked = w.mounts().summon(id);
    });
    check(!mountedAfterCombat, "P5B2: combat hit automatically dismounts the character");
    check(combatSummonBlocked.error == world::MountError::inCombat, "P5B2: re-summon refused during combat lockout");

    host.clock.advance(6s);
    host.run([&](world::World& w) { postLockoutSummon = w.mounts().summon(id); });
    check(postLockoutSummon.ok() && postLockoutSummon.mounted, "P5B2: summon succeeds after combat lockout expires");
}

// ---- P5B3 ---------------------------------------------------------------------------------------------------------------

void p5b3_riding_cap_and_feeding(const Options&) {
    MountTestHost host("p5b3", true);
    check(host.dataLoaded, "P5B3: gamedata loads");
    const Player p = add_player(host.store, "76561198000007503", "RiderThree", "p5b-rider-3", "RiderThree", everfall_pos());
    const std::string id = "p5b-rider-3";
    (void)host.enter(id, p.account.personaId);

    host.run([&](world::World& w) { (void)w.mounts().unlock(id, world::mount_rules::kMountMoonshadowId); });

    // T3 requires Riding 75, T4 requires Riding 150.
    world::MountFeedResult t3Early;
    world::MountFeedResult t4Early;
    host.run([&](world::World& w) {
        t3Early = w.mounts().feed(id, 3, "2026-12-26");
        t4Early = w.mounts().feed(id, 4, "2026-12-26");
    });
    check(t3Early.error == world::MountError::ridingRankTooLow, "P5B3: T3 feed refused below Riding 75");
    check(t4Early.error == world::MountError::ridingRankTooLow, "P5B3: T4 feed refused below Riding 150");

    // Feed 3 times on 2026-12-26 (T1=1250, T2=2500, T1=1250 -> 5000 XP), 4th feed refused by 3/day cap!
    world::MountFeedResult f1, f2, f3, f4;
    host.run([&](world::World& w) {
        f1 = w.mounts().feed(id, 1, "2026-12-26");
        f2 = w.mounts().feed(id, 2, "2026-12-26");
        f3 = w.mounts().feed(id, 1, "2026-12-26");
        f4 = w.mounts().feed(id, 1, "2026-12-26");
    });
    check(f1.ok() && f1.xpAwarded == 1250 && f1.dailyFeeds == 1, "P5B3: 1st feed T1 awards 1250 Riding XP");
    check(f2.ok() && f2.xpAwarded == 2500 && f2.dailyFeeds == 2, "P5B3: 2nd feed T2 awards 2500 Riding XP");
    check(f3.ok() && f3.xpAwarded == 1250 && f3.dailyFeeds == 3 && f3.ridingRank >= 10,
          "P5B3: 3rd feed T1 reaches 3/3 daily cap and advances Riding rank");
    check(f4.error == world::MountError::dailyFeedLimitReached, "P5B3: 4th feed on same day refused by 3/day cap");

    // Verify daily feed state persists across store reload.
    {
        state::Store reopened;
        check(reopened.open(host.dbPath.string()), "P5B3: reopened SQLite DB");
        const auto st = reopened.mount_state(id);
        check(st.dailyFeeds == 3 && st.feedDay == "2026-12-26", "P5B3: daily feed count and day persist across reload");
    }

    // Next UTC day resets counter; test T4 at Riding 150 and verify Riding caps cleanly at 250.
    world::MountFeedResult nextDayT4;
    std::uint32_t cappedRank = 0;
    host.run([&](world::World& w) {
        (void)w.skills().set_rank(id, world::mount_rules::kRidingSkillId, gamedata::ProgressionKind::tradeSkill, 150, 0);
        nextDayT4 = w.mounts().feed(id, 4, "2026-12-27");
        const auto huge = w.skills().add_experience(id, world::mount_rules::kRidingSkillId, 5000000, false);
        cappedRank = huge.rank;
    });
    check(nextDayT4.ok() && nextDayT4.xpAwarded == 28000 && nextDayT4.dailyFeeds == 1,
          "P5B3: next UTC day resets daily cap and T4 feed awards 28,000 Riding XP at Riding 150+");
    check(cappedRank == world::mount_rules::kRidingCap, "P5B3: Riding trade skill caps cleanly at 250");
}

// ---- P5B4 ---------------------------------------------------------------------------------------------------------------

void p5b4_admin_api_and_wire(const Options&) {
    MountTestHost host("p5b4");
    check(host.dataLoaded, "P5B4: gamedata loads");
    const Player p = add_player(host.store, "76561198000007504", "RiderFour", "p5b-rider-4", "RiderFour", everfall_pos());
    const std::string id = "p5b-rider-4";
    (void)host.enter(id, p.account.personaId);

    server::http::Router router;
    const server::http::Services services{host.store, "127.0.0.1:32210", "test-version", "", host.tables, *host.world};
    server::http::AdminAccess access;
    check(access.add(kP5bAdminToken, "76561198000007500"), "P5B4: admin token registered");
    server::http::register_admin_routes(router, services, access);

    const auto admin = [&](const char* method, const std::string& path, const std::string& body, bool token = true) {
        service::HttpRequest r;
        r.method = method;
        const auto q = path.find('?');
        r.path = q == std::string::npos ? path : path.substr(0, q);
        r.query = q == std::string::npos ? "" : path.substr(q + 1);
        r.target = path;
        r.body = body;
        if (token) r.headers.emplace_back(server::http::kAdminTokenHeader, kP5bAdminToken);
        return server::http::handle_request(router, r);
    };

    // 1. Auth enforcement (401 without admin token).
    check(admin("GET", "/admin/v1/mounts?characterId=" + id, "", false).status == 401,
          "P5B4: GET /admin/v1/mounts without token returns 401");
    check(admin("POST", "/admin/v1/mounts", json{{"characterId", id}, {"action", "unlock"}}.dump(), false).status == 401,
          "P5B4: POST /admin/v1/mounts without token returns 401");

    // 2. Authed round-trip: unlock -> unlock 2nd -> select -> summon -> sprint -> feed -> dismount -> GET.
    const auto unlock1 = admin("POST", "/admin/v1/mounts",
                               json{{"characterId", id}, {"action", "unlock"}, {"mountId", world::mount_rules::kMountMoonshadowId}}.dump());
    check(unlock1.status == 200 && json::parse(unlock1.body)["activeMountId"] == world::mount_rules::kMountMoonshadowId,
          "P5B4: POST unlock Moonshadow returns 200 and activates it");

    const auto unlock2 = admin("POST", "/admin/v1/mounts",
                               json{{"characterId", id}, {"action", "unlock"}, {"mountId", world::mount_rules::kMountBloodfeastId}}.dump());
    const auto select2 = admin("POST", "/admin/v1/mounts",
                               json{{"characterId", id}, {"action", "select"}, {"mountId", world::mount_rules::kMountBloodfeastId}}.dump());
    check(unlock2.status == 200 && select2.status == 200
              && json::parse(select2.body)["activeMountId"] == world::mount_rules::kMountBloodfeastId,
          "P5B4: POST select switches activeMountId to Bloodfeast");

    const auto summoned = admin("POST", "/admin/v1/mounts", json{{"characterId", id}, {"action", "summon"}}.dump());
    check(summoned.status == 200 && json::parse(summoned.body)["mounted"].get<bool>(),
          "P5B4: POST summon mounts character");

    const auto sprinted = admin("POST", "/admin/v1/mounts", json{{"characterId", id}, {"action", "sprint"}}.dump());
    check(sprinted.status == 200 && json::parse(sprinted.body)["sprinting"].get<bool>(),
          "P5B4: POST sprint activates mount sprint");

    const auto fed = admin("POST", "/admin/v1/mounts", json{{"characterId", id}, {"action", "feed"}, {"tier", 1}}.dump());
    check(fed.status == 200 && json::parse(fed.body)["dailyFeeds"].get<std::uint32_t>() == 1
              && json::parse(fed.body)["ridingRank"].get<std::uint32_t>() >= 2,
          "P5B4: POST feed awards Riding XP and increments dailyFeeds");

    const auto dismounted = admin("POST", "/admin/v1/mounts", json{{"characterId", id}, {"action", "dismount"}}.dump());
    check(dismounted.status == 200 && !json::parse(dismounted.body)["mounted"].get<bool>(),
          "P5B4: POST dismount unmounts character");

    const auto got = admin("GET", "/admin/v1/mounts?characterId=" + id, "");
    const json gotJson = json::parse(got.body);
    check(got.status == 200 && gotJson["unlockedMounts"].size() == 2 && gotJson["ridingCap"] == 250
              && gotJson["dailyFeedCap"] == 3 && gotJson["dailyFeeds"] == 1,
          "P5B4: GET /admin/v1/mounts returns full mount & Riding state");

    // 3. Wire message 6268 / 6271 codec round-trip.
    const auto summonWire = server::rep::mount_request_body(0x1122334455667788ULL, 0xAABBCCDDEEFF0011ULL, server::rep::MountWireAction::summon);
    const auto parsedSummon = server::rep::read_mount_request(summonWire, server::rep::kTypeMountRequest);
    check(parsedSummon.has_value() && parsedSummon->target == 0x1122334455667788ULL
              && parsedSummon->entity == 0xAABBCCDDEEFF0011ULL
              && parsedSummon->action == server::rep::MountWireAction::summon
              && parsedSummon->hasActionByte,
          "P5B4: wire message 6268 summon request encodes and decodes cleanly");

    const auto dismountWire = server::rep::mount_request_body(0x11ULL, 0x22ULL, server::rep::MountWireAction::dismount);
    const auto parsedDismount = server::rep::read_mount_request(dismountWire, server::rep::kTypeMountAction);
    check(parsedDismount.has_value() && parsedDismount->action == server::rep::MountWireAction::dismount,
          "P5B4: wire message 6271 dismount request encodes and decodes cleanly");

    const auto headerOnly6268 = server::rep::mount_request_body(0x11ULL, 0x22ULL, server::rep::MountWireAction::toggle);
    const auto parsedToggle = server::rep::read_mount_request(headerOnly6268, server::rep::kTypeMountRequest);
    check(parsedToggle.has_value() && parsedToggle->action == server::rep::MountWireAction::toggle && !parsedToggle->hasActionByte,
          "P5B4: header-only 6268 defaults to toggle action");
}

} // namespace

std::vector<Case> phase5b_mounts_cases() {
    return {
        {"P5B1", "Schema v30 migration, Moonshadow unlock on 9401_BefriendHorse, Lv 20 Vector_Mounts_PushQuest", p5b1_schema_unlock_and_quests},
        {"P5B2", "Summon, ride, Riding 50/100/150/200 speed bonuses, sprint stamina, combat & command dismount", p5b2_summon_ride_sprint_dismount},
        {"P5B3", "Riding progression cap 250 + Mount Vittles T1-T4 feeding & 3/day cap persistence", p5b3_riding_cap_and_feeding},
        {"P5B4", "/admin/v1/mounts GET/POST auth & round-trip + wire message 6268/6271 codec", p5b4_admin_api_and_wire},
    };
}

} // namespace soulwarden::backend::tests

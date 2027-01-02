#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "gamedata/appearance_tables.h"
#include "gamedata/territory_data.h"
#include "server/http/admin_access.h"
#include "server/http/request_handler.h"
#include "server/http/router.h"
#include "server/http/routes.h"
#include "server/rep/replication.h"
#include "server/rep/states/state_codecs.h"
#include "state/store.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/test_players.h"
#include "world/territory.h"
#include "world/world.h"

namespace soulwarden::backend::tests {
namespace {

using nlohmann::json;

constexpr const char* kP21fSteam = "76561198000021601";
constexpr const char* kP21fChar = "21f021f0-0000-4000-8000-000000000001";
constexpr const char* kP21fAdminToken = "p21f-test-admin-token-0123456789abcdef";

constexpr std::uint32_t kTerritoryWindsward = 6;
constexpr std::uint32_t kTerritoryMonarchs = 12;
constexpr std::uint32_t kCommunityCrc = 630309906U;
constexpr std::uint32_t kBlacksmith1Crc = 3221089780U;
constexpr std::uint32_t kBlacksmith2Crc = 2696574437U;
constexpr std::uint32_t kArmorerBuffProjectCrc = 4281938261U;

struct P21fClock final : world::WorldClock {
    time_point current{std::chrono::seconds(2000)};
    std::int64_t wallBase{1798100000000000000LL};
    [[nodiscard]] time_point now() const override { return current; }
    [[nodiscard]] std::int64_t wall_offset_ns() const override { return wallBase; }
};

void seed_p21f_character(state::Store& store) {
    (void)add_player(store, kP21fSteam, "Phase21FTester", kP21fChar, "WindswardGovernor",
                     state::WorldPosition{9000.0F, 5000.0F, 50.0F});
}

// P21F1: Territory level & progression persistence in backend_metadata (0 schema bump) + validation.
void p21f1_level_persistence_and_validation(const Options& options) {
    const std::filesystem::path tmpDir = options.workDirectory / "soulwarden-p21f1-test";
    std::error_code ec;
    std::filesystem::remove_all(tmpDir, ec);
    std::filesystem::create_directories(tmpDir, ec);
    const std::filesystem::path dbPath = tmpDir / "p21f1.sqlite3";

    int schemaBefore = 0;
    {
        state::Store store;
        check(store.open(dbPath.string()), "P21F1: open SQLite store");
        schemaBefore = store.schema_version();
        gamedata::AppearanceTables appearance;
        P21fClock clock;
        world::World world(clock, store, appearance);

        check(world.territory().territory_level(kTerritoryWindsward) == 0, "P21F1: initial territory level is 0");
        check(world.territory().territory_points(kTerritoryWindsward) == 0, "P21F1: initial points are 0");

        const auto badTerr = world.territory().set_territory_level(999, 2);
        check(!badTerr.ok() && badTerr.error == world::TerritoryError::unknownSettlement,
              "P21F1: unknown settlement rejected");

        const auto badLvl = world.territory().set_territory_level(kTerritoryWindsward, 11);
        check(!badLvl.ok() && badLvl.error == world::TerritoryError::badTerritoryLevel,
              "P21F1: level > 10 rejected");

        const auto okSet = world.territory().set_territory_level(kTerritoryWindsward, 3);
        check(okSet.ok(), "P21F1: set_territory_level(6, 3) succeeds");
        check(world.territory().territory_level(kTerritoryWindsward) == 3, "P21F1: territory level is now 3");
        check(world.territory().territory_points(kTerritoryWindsward) == 600, "P21F1: level 3 sets baseline points to 600");
        check(store.schema_version() == schemaBefore, "P21F1: no schema bump required (uses backend_metadata)");
        check(store.get_metadata(world::territory_progression::kMetadataKey).has_value(),
              "P21F1: progression persisted in backend_metadata");
    }

    // Reopen database and confirm persistence survived restart.
    {
        state::Store store;
        check(store.open(dbPath.string()), "P21F1: reopen SQLite store");
        gamedata::AppearanceTables appearance;
        P21fClock clock;
        world::World world(clock, store, appearance);

        check(world.territory().territory_level(kTerritoryWindsward) == 3, "P21F1: territory level 3 persisted across restart");
        check(world.territory().territory_points(kTerritoryWindsward) == 600, "P21F1: territory points persisted across restart");
        check(world.territory().territory_level(kTerritoryMonarchs) == 0, "P21F1: other territories remain unaffected at level 0");
    }

    std::filesystem::remove_all(tmpDir, ec);
}

// P21F2: Level-gated Settlement & Lifestyle projects on both LandClaim (3086) and TerritoryInterface (1746) wire states.
void p21f2_claim_3086_and_board_1746_encoding(const Options& options) {
    const std::filesystem::path tmpDir = options.workDirectory / "soulwarden-p21f2-test";
    std::error_code ec;
    std::filesystem::remove_all(tmpDir, ec);
    std::filesystem::create_directories(tmpDir, ec);
    const std::filesystem::path dbPath = tmpDir / "p21f2.sqlite3";

    state::Store store;
    check(store.open(dbPath.string()), "P21F2: open SQLite store");
    gamedata::AppearanceTables appearance;
    P21fClock clock;
    world::World world(clock, store, appearance);

    // At level 0: only AlwaysAvailable project (CommunityProjectId, key 6).
    {
        const auto claimProjs = world.territory().claim_projects(kTerritoryWindsward);
        check(claimProjs.size() == 1 && claimProjs[0].projectId == kCommunityCrc
                  && claimProjs[0].progressionType == world::territory_progression::kTypeAlwaysAvailable,
              "P21F2: level 0 has only AlwaysAvailable project");
    }

    // Raise to level 1: Settlement project unlocks (key 2) alongside AlwaysAvailable (key 6).
    check(world.territory().set_territory_level(kTerritoryWindsward, 1).ok(), "P21F2: set level 1");
    {
        const auto claimProjs = world.territory().claim_projects(kTerritoryWindsward);
        check(claimProjs.size() == 2
                  && claimProjs[0].progressionType == world::territory_progression::kTypeAlwaysAvailable
                  && claimProjs[1].progressionType == world::territory_progression::kTypeSettlement
                  && claimProjs[1].projectId == kBlacksmith1Crc,
              "P21F2: level 1 unlocks Settlement project (BlacksmithProjectId, type 2)");
    }

    // Raise to level 2 and contribute 250 points: Lifestyle project unlocks (key 3) and progress updates on 1746.
    check(world.territory().set_territory_level(kTerritoryWindsward, 2).ok(), "P21F2: set level 2");
    check(world.territory().contribute_project(kTerritoryWindsward, kCommunityCrc, 250U).ok(),
          "P21F2: contribute 250 points");

    const auto claimProjs = world.territory().claim_projects(kTerritoryWindsward);
    const auto boardProjs = world.territory().board_projects(kTerritoryWindsward);
    check(claimProjs.size() == 3 && boardProjs.size() == 3,
          "P21F2: level 2 exposes AlwaysAvailable (6), Settlement (2), and Lifestyle (3)");
    check(boardProjs[0].progressionType == 6 && boardProjs[0].currentProgress == 0,
          "P21F2: AlwaysAvailable entry has key 6 and progress 0");
    check(boardProjs[1].progressionType == 2 && boardProjs[1].projectId == kBlacksmith1Crc && boardProjs[1].currentProgress == 250,
          "P21F2: Settlement entry has key 2 and real progress 250");
    check(boardProjs[2].progressionType == 3 && boardProjs[2].currentProgress == 250,
          "P21F2: Lifestyle entry has key 3 and real progress 250");

    // Verify wire encoding of type 3086 (LandClaimManagerComponentReplicatedState, field 15).
    world::Entity& worldEnt = world.world_entity();
    world::LandClaim claim;
    claim.territory = static_cast<std::uint16_t>(kTerritoryWindsward);
    claim.level = world.territory().territory_level(kTerritoryWindsward);
    claim.upgrades = {{world::territory_progression::kCategoryBlacksmithing, 1}};
    claim.activeProjects = claimProjs;
    claim.projects = world.territory().active_project_crcs(kTerritoryWindsward);
    worldEnt.object.landClaims = {claim};
    world.touch(worldEnt.id, world::ComponentKey::landClaims);

    const server::hub::Bytes encoded3086 = server::rep::encode_land_claim_state(worldEnt, server::rep::View::observer, clock);
    check(!encoded3086.empty(), "P21F2: type 3086 encodes non-empty payload");

    // Build the exact expected field-15 TerritoryProgressionSummaryData bytes and verify they appear in encoded3086.
    server::hub::Writer expectedSummary;
    expectedSummary.size(1); // 1 upgrade
    expectedSummary.u32(world::territory_progression::kCategoryBlacksmithing);
    expectedSummary.u8(1);
    expectedSummary.size(static_cast<std::uint32_t>(claimProjs.size()));
    for (const auto& p : claimProjs) {
        expectedSummary.u32(p.projectId);
        expectedSummary.u8(p.progressionType);
        expectedSummary.u32(p.activeState);
    }
    expectedSummary.u8(claim.level);
    const server::hub::Bytes summaryBytes = expectedSummary.data();
    check(std::search(encoded3086.begin(), encoded3086.end(), summaryBytes.begin(), summaryBytes.end()) != encoded3086.end(),
          "P21F2: type 3086 field 15 carries upgrades, typed activeProjects (6/2/3), and territoryLevel");

    // Verify wire encoding of type 1746 (TerritoryInterfaceReplicatedState, group 1 field 0).
    world::Entity boardEnt;
    boardEnt.kind = world::EntityKind::object;
    boardEnt.object.territorySlot = 3;
    boardEnt.object.territory = static_cast<std::uint16_t>(kTerritoryWindsward);
    boardEnt.object.projects = world.territory().active_project_crcs(kTerritoryWindsward);
    boardEnt.object.projectEntries = boardProjs;

    const server::hub::Bytes encoded1746 = server::rep::encode_territory_interface_state(boardEnt, server::rep::View::observer, clock);
    check(!encoded1746.empty(), "P21F2: type 1746 encodes non-empty payload");

    server::hub::Writer expectedBoard;
    expectedBoard.size(static_cast<std::uint32_t>(boardProjs.size()));
    for (const auto& e : boardProjs) {
        expectedBoard.u8(e.progressionType);
        expectedBoard.u32(e.projectId);
        expectedBoard.u64(e.timeProjectEnds);
        expectedBoard.u32(e.currentProgress);
    }
    const server::hub::Bytes boardBytes = expectedBoard.data();
    check(std::search(encoded1746.begin(), encoded1746.end(), boardBytes.begin(), boardBytes.end()) != encoded1746.end(),
          "P21F2: type 1746 group 1 field 0 carries typed active projects with real currentProgress");

    std::filesystem::remove_all(tmpDir, ec);
}

// P21F3: Settlement project completion grants category upgrade in 3086 and station-tier unlock WITHOUT lowering default T5.
void p21f3_settlement_completion_and_station_tier_guard(const Options& options) {
    const std::filesystem::path tmpDir = options.workDirectory / "soulwarden-p21f3-test";
    std::error_code ec;
    std::filesystem::remove_all(tmpDir, ec);
    std::filesystem::create_directories(tmpDir, ec);
    const std::filesystem::path dbPath = tmpDir / "p21f3.sqlite3";

    state::Store store;
    check(store.open(dbPath.string()), "P21F3: open SQLite store");
    gamedata::AppearanceTables appearance;
    P21fClock clock;
    world::World world(clock, store, appearance);

    // Default forge tier in Windsward is 5; completing BlacksmithProjectId (T2->T3) must NEVER lower it below 5.
    check(world.territory().station_tier(kTerritoryWindsward, "forge") == 5, "P21F3: default Windsward forge tier is 5");
    check(world.territory().set_territory_level(kTerritoryWindsward, 1).ok(), "P21F3: set Windsward level 1");
    check(world.territory().contribute_project(kTerritoryWindsward, kBlacksmith1Crc, 900U).ok(),
          "P21F3: complete BlacksmithProjectId (900/900)");

    check(world.territory().station_tier(kTerritoryWindsward, "forge") == 5,
          "P21F3: completing T2->T3 BlacksmithProjectId does NOT lower default tier 5");
    const auto upgrades = world.territory().territory_upgrades(kTerritoryWindsward);
    check(upgrades.size() == 1 && upgrades[0].category == world::territory_progression::kCategoryBlacksmithing
              && upgrades[0].level == 1,
          "P21F3: Blacksmithing category upgrade level 1 recorded for type 3086");

    // Now test in Monarch's Bluffs with forge explicitly set to Tier 2: completing BlacksmithProjectId raises it to Tier 3!
    check(world.territory().set_station_tier(kTerritoryMonarchs, "forge", 2).ok(), "P21F3: lower Monarch's forge to T2");
    check(world.territory().station_tier(kTerritoryMonarchs, "forge") == 2, "P21F3: Monarch's forge is T2");
    check(world.territory().set_territory_level(kTerritoryMonarchs, 2).ok(), "P21F3: set Monarch's level 2");
    check(world.territory().contribute_project(kTerritoryMonarchs, kBlacksmith1Crc, 900U).ok(),
          "P21F3: complete BlacksmithProjectId in Monarch's Bluffs");
    check(world.territory().station_tier(kTerritoryMonarchs, "forge") == 3,
          "P21F3: completing BlacksmithProjectId raises T2 forge to T3");

    // Next active Settlement project in Monarch's Bluffs (at level 2) should now be BlacksmithProjectId2 (T3->T4).
    const auto snap = world.territory().progression_snapshot(kTerritoryMonarchs);
    bool hasBs2 = false;
    for (const auto& ap : snap.activeProjects) {
        if (ap.crc == kBlacksmith2Crc) {
            hasBs2 = true;
        }
    }
    check(hasBs2, "P21F3: completing BlacksmithProjectId advances active project to BlacksmithProjectId2");

    check(world.territory().contribute_project(kTerritoryMonarchs, kBlacksmith2Crc, 1500U).ok(),
          "P21F3: complete BlacksmithProjectId2 (1500/1500)");
    check(world.territory().station_tier(kTerritoryMonarchs, "forge") == 4,
          "P21F3: completing BlacksmithProjectId2 raises T3 forge to T4");

    std::filesystem::remove_all(tmpDir, ec);
}

// P21F4: Lifestyle project completion activates the matching 3-day Lifestyle Buff and advances to the next Lifestyle project.
void p21f4_lifestyle_project_grants_buff(const Options& options) {
    const std::filesystem::path tmpDir = options.workDirectory / "soulwarden-p21f4-test";
    std::error_code ec;
    std::filesystem::remove_all(tmpDir, ec);
    std::filesystem::create_directories(tmpDir, ec);
    const std::filesystem::path dbPath = tmpDir / "p21f4.sqlite3";

    state::Store store;
    check(store.open(dbPath.string()), "P21F4: open SQLite store");
    gamedata::AppearanceTables appearance;
    P21fClock clock;
    world::World world(clock, store, appearance);

    check(world.territory().set_territory_level(kTerritoryWindsward, 2).ok(), "P21F4: set Windsward level 2");
    check(world.territory().active_crafting_gs_bonus(kTerritoryWindsward, "armorer_inspiration") == 0,
          "P21F4: Armorer's Inspiration buff starts inactive");

    const auto beforeSnap = world.territory().progression_snapshot(kTerritoryWindsward);
    std::uint32_t firstLifestyleCrc = 0;
    for (const auto& ap : beforeSnap.activeProjects) {
        if (ap.progressionType == world::territory_progression::kTypeLifestyle) {
            firstLifestyleCrc = ap.crc;
        }
    }
    check(firstLifestyleCrc == kArmorerBuffProjectCrc,
          "P21F4: first active Lifestyle project is OutfittersInspirationProjectId");

    // Contribute 1000 points directly to that Lifestyle project to complete it.
    check(world.territory().contribute_project(kTerritoryWindsward, firstLifestyleCrc, 1000U).ok(),
          "P21F4: complete Lifestyle project (1000/1000)");

    check(world.territory().active_crafting_gs_bonus(kTerritoryWindsward, "armorer_inspiration") == 5,
          "P21F4: completing OutfittersInspirationProjectId activates +5 GS Armorer's Inspiration buff");

    const auto afterSnap = world.territory().progression_snapshot(kTerritoryWindsward);
    std::uint32_t nextLifestyleCrc = 0;
    for (const auto& ap : afterSnap.activeProjects) {
        if (ap.progressionType == world::territory_progression::kTypeLifestyle) {
            nextLifestyleCrc = ap.crc;
        }
    }
    check(nextLifestyleCrc != 0 && nextLifestyleCrc != firstLifestyleCrc,
          "P21F4: completing Lifestyle project advances to the next Lifestyle project");

    std::filesystem::remove_all(tmpDir, ec);
}

// P21F5: Admin/board TerritorySystem::complete_mission rises territory level and syncs live world_entity landClaims (3086).
void p21f5_complete_mission_syncs_world_claim(const Options& options) {
    const std::filesystem::path tmpDir = options.workDirectory / "soulwarden-p21f5-test";
    std::error_code ec;
    std::filesystem::remove_all(tmpDir, ec);
    std::filesystem::create_directories(tmpDir, ec);
    const std::filesystem::path dbPath = tmpDir / "p21f5.sqlite3";

    state::Store store;
    check(store.open(dbPath.string()), "P21F5: open SQLite store");
    seed_p21f_character(store);
    gamedata::AppearanceTables appearance;
    P21fClock clock;
    world::World world(clock, store, appearance);
    world.tick();

    // Seed a live LandClaim on the world entity for Monarch's Bluffs (territory 12) at level 0.
    world::Entity& worldEnt = world.world_entity();
    worldEnt.object.landClaims = {world::LandClaim{static_cast<std::uint16_t>(kTerritoryMonarchs), {kCommunityCrc}, 0, 0, {}, {}}};
    world.touch(worldEnt.id, world::ComponentKey::landClaims);
    const std::uint64_t versionBefore = worldEnt.changed.at(world::ComponentKey::landClaims);

    // Refresh board, start, progress, and complete a Town Project mission.
    check(world.territory().refresh_board(kTerritoryMonarchs, kP21fChar).ok(), "P21F5: refresh board");
    const auto missions = store.list_town_project_missions(kP21fChar, kTerritoryMonarchs);
    check(!missions.empty(), "P21F5: board has available missions");
    const std::uint64_t mid = missions[0].id;
    const std::uint32_t target = missions[0].targetCount;

    check(world.territory().start_mission(kP21fChar, kTerritoryMonarchs, mid).ok(), "P21F5: start mission");
    check(world.territory().progress_mission(kP21fChar, mid, target).ok(), "P21F5: progress mission");
    const auto comp = world.territory().complete_mission(kP21fChar, mid);
    check(comp.ok(), "P21F5: complete_mission succeeds");

    // 150 points >= level 1 threshold (100) -> territory level rises to 1 and live world_entity landClaims is synced & touched!
    check(world.territory().territory_level(kTerritoryMonarchs) == 1,
          "P21F5: complete_mission raises territory level from 0 to 1");
    check(worldEnt.object.landClaims[0].level == 1,
          "P21F5: live world_entity landClaim level updated to 1");
    check(worldEnt.object.landClaims[0].activeProjects.size() == 2,
          "P21F5: live world_entity landClaim now includes Settlement project alongside AlwaysAvailable");
    check(worldEnt.changed.at(world::ComponentKey::landClaims) > versionBefore,
          "P21F5: world_entity landClaims component touched for replication");

    std::filesystem::remove_all(tmpDir, ec);
}

// P21F6: Admin HTTP route GET/POST /admin/v1/territory reads and sets territory level and contributes project progress.
void p21f6_admin_http_territory_level_route(const Options& options) {
    const std::filesystem::path tmpDir = options.workDirectory / "soulwarden-p21f6-test";
    std::error_code ec;
    std::filesystem::remove_all(tmpDir, ec);
    std::filesystem::create_directories(tmpDir, ec);
    const std::filesystem::path dbPath = tmpDir / "p21f6.sqlite3";

    state::Store store;
    check(store.open(dbPath.string()), "P21F6: open SQLite store");
    seed_p21f_character(store);
    gamedata::AppearanceTables appearance;
    P21fClock clock;
    world::World world(clock, store, appearance);
    world.tick();

    server::http::AdminAccess access;
    check(access.add(kP21fAdminToken, kP21fSteam), "P21F6: register admin token");
    server::http::Router router;
    const server::http::Services services{store, "127.0.0.1:32210", "test-version", "", appearance, world};
    server::http::register_admin_routes(router, services, access);

    const auto dispatch = [&](const std::string& method, const std::string& target, const std::string& body, bool auth) {
        service::HttpRequest req;
        req.method = method;
        const std::size_t qpos = target.find('?');
        req.path = qpos == std::string::npos ? target : target.substr(0, qpos);
        req.query = qpos == std::string::npos ? "" : target.substr(qpos + 1);
        req.target = target;
        req.body = body;
        if (auth) {
            req.headers.emplace_back(server::http::kAdminTokenHeader, kP21fAdminToken);
        }
        return server::http::handle_request(router, req);
    };

    // Unauthenticated rejected.
    check(dispatch("POST", "/admin/v1/territory",
                   json{{"action", "set_territory_level"}, {"territoryId", 6}, {"level", 3}}.dump(), false).status == 401,
          "P21F6: unauthenticated set_territory_level returns 401");

    // Out-of-range level rejected with 400.
    check(dispatch("POST", "/admin/v1/territory",
                   json{{"action", "set_territory_level"}, {"territoryId", 6}, {"level", 99}}.dump(), true).status == 400,
          "P21F6: out-of-range level returns 400");

    // Set Windsward (6) to level 2.
    const auto setResp = dispatch("POST", "/admin/v1/territory",
                                  json{{"action", "set_territory_level"}, {"territoryId", 6}, {"level", 2}}.dump(), true);
    check(setResp.status == 200, "P21F6: POST set_territory_level returns 200");
    const json setJson = json::parse(setResp.body);
    check(setJson.value("ok", false) && setJson.value("territoryLevel", 0) == 2
              && setJson.value("progressionPoints", 0ULL) == 300ULL
              && setJson.value("activeProjectCount", 0) == 3,
          "P21F6: set_territory_level response reports level 2, 300 points, 3 active projects");

    // Contribute 200 points via admin route.
    const auto contribResp = dispatch("POST", "/admin/v1/territory",
                                      json{{"action", "contribute_project"}, {"territoryId", 6}, {"points", 200}}.dump(), true);
    check(contribResp.status == 200, "P21F6: POST contribute_project returns 200");

    // GET /admin/v1/territory?territoryId=6 reflects level, points, upgrades, and activeProjects with progress 200.
    const auto getResp = dispatch("GET", "/admin/v1/territory?territoryId=6", "", true);
    check(getResp.status == 200, "P21F6: GET /admin/v1/territory?territoryId=6 returns 200");
    const json snap = json::parse(getResp.body);
    check(snap.contains("settlements") && snap["settlements"].size() == 1, "P21F6: 1 filtered settlement");
    const json& s = snap["settlements"][0];
    check(s.value("territoryLevel", 0) == 2 && s.value("progressionPoints", 0ULL) == 500ULL,
          "P21F6: GET snapshot shows territoryLevel 2 and progressionPoints 500");
    check(s.contains("activeProjects") && s["activeProjects"].size() == 3
              && s["activeProjects"][1].value("currentProgress", 0U) == 200U,
          "P21F6: GET snapshot exposes activeProjects with live currentProgress 200");

    std::filesystem::remove_all(tmpDir, ec);
}

} // namespace

std::vector<Case> phase21f_town_projects_cases() {
    return {
        {"P21F1", "Territory level & progression persistence in backend_metadata (0 schema bump) and validation",
         p21f1_level_persistence_and_validation},
        {"P21F2", "Level-gated Settlement & Lifestyle projects on LandClaim (3086) and TerritoryInterface (1746) wire states",
         p21f2_claim_3086_and_board_1746_encoding},
        {"P21F3", "Settlement project completion grants category upgrade and station-tier unlock without lowering default T5",
         p21f3_settlement_completion_and_station_tier_guard},
        {"P21F4", "Lifestyle project completion activates 3-day lifestyle buff and advances active project",
         p21f4_lifestyle_project_grants_buff},
        {"P21F5", "Town project mission completion raises territory level and syncs live world_entity landClaims (3086)",
         p21f5_complete_mission_syncs_world_claim},
        {"P21F6", "Admin HTTP GET/POST /admin/v1/territory reads/sets territory level and project contributions",
         p21f6_admin_http_territory_level_route},
    };
}

} // namespace soulwarden::backend::tests

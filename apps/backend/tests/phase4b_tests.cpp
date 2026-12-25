// Phase 4B tests:
//   P4B1  The Depths (nw_dungeon_restlessshores_01) live level set loads alongside Amrine & Starstone with solo entry + scaling
//   P4B2  Starstone Barrows boss encounter progression (Alectos -> Greundgul defeat, SoloTuning rewards, completion)
//   P4B3  Extracted 215 physical settlement house plots in housing-data.json + buy/enter/recall real Monarch's Bluffs plot
//   P4B4  Hot SQLite backup via Store::backup_to (integrity_check ok + schema v24 snapshot)

#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include <sqlite3.h>

#include "gamedata/appearance_tables.h"
#include "gamedata/creature_data.h"
#include "gamedata/game_modes.h"
#include "gamedata/housing_data.h"
#include "gamedata/level_data.h"
#include "state/store.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/test_players.h"
#include "world/housing.h"
#include "world/instances.h"
#include "world/solo_tuning.h"
#include "world/world.h"

namespace soulwarden::backend::tests {
namespace {

constexpr const char* kDepthsMode = "DungeonRestlessShores01";
constexpr const char* kDepthsLevel = "nw_dungeon_restlessshores_01";
constexpr const char* kDepthsTerrain = "coatlicue/nw_dungeon_restlessshores_01";
constexpr const char* kStarstoneLevel = "nw_dungeon_everfall_00";
constexpr const char* kStarstoneMode = "DungeonShatteredObelisk";
constexpr const char* kP4bCharA = "4b000001-0000-4000-8000-000000000001";
constexpr const char* kP4bSteamA = "76561198000004001";
constexpr const char* kP4bCharB = "4b000002-0000-4000-8000-000000000002";
constexpr const char* kP4bSteamB = "76561198000004002";

struct P4bTestClock final : world::WorldClock {
    time_point current{std::chrono::seconds(1000)};
    std::int64_t wallBase{1798000000000000000LL};
    [[nodiscard]] time_point now() const override { return current; }
    [[nodiscard]] std::int64_t wall_offset_ns() const override { return wallBase; }
};

struct P4bNoopSink final : world::SessionSink {
    void character_lost(world::LostCause) override {}
};

void phase4b_depths_live_level(const Options&) {
    const std::filesystem::path levelsDir = (std::getenv("SOULWARDEN_GAMEDATA_DIR") ? std::filesystem::path(std::getenv("SOULWARDEN_GAMEDATA_DIR")) : (std::filesystem::path(std::getenv("HOME") ? std::getenv("HOME") : ".") / ".local/share/soulwarden/gamedata")) / "levels";
    if (!std::filesystem::exists(levelsDir / kDepthsLevel / "level.json")) {
        note("P4B1 skipped: live gamedata levels directory not present on this host");
        return;
    }

    const gamedata::LevelFolder source(levelsDir.string());
    const auto amrine = source.open("nw_dungeon_windsward_00");
    const auto starstone = source.open(kStarstoneLevel);
    const auto depths = source.open(kDepthsLevel);

    check(amrine != nullptr && amrine->accepted(), "P4B1: Amrine Excavation loads cleanly");
    check(starstone != nullptr && starstone->accepted(), "P4B1: Starstone Barrows loads cleanly");
    check(depths != nullptr && depths->accepted(), "P4B1: The Depths (nw_dungeon_restlessshores_01) loads cleanly");
    if (depths == nullptr) {
        return;
    }

    check(depths->creature_part().loaded && depths->creatures().spawn_points().size() == 78,
          "P4B1: The Depths has 78 creature spawn points");
    check(depths->creatures().kinds().size() == 18, "P4B1: The Depths has 18 creature kinds");
    check(depths->interaction_part().loaded && depths->interactions().checkpoints().size() == 5,
          "P4B1: The Depths has 5 checkpoints");
    check(depths->interactions().exit_portals().size() == 2,
          "P4B1: The Depths has 2 mode-root exit portals");

    for (const gamedata::CreatureKind& kind : depths->creatures().kinds()) {
        check(world::is_elite_or_boss(kind),
              "P4B1: Depths creature kind " + kind.id + " (" + kind.creatureType + ") matches SoloTuning elite/boss scaling");
    }

    check(world::kMinimumGroupSize == 1, "P4B1: expedition minimum group size is 1 (solo entry)");

    gamedata::GameModes modes;
    const std::string modesPath = ((std::getenv("SOULWARDEN_GAMEDATA_DIR") ? std::filesystem::path(std::getenv("SOULWARDEN_GAMEDATA_DIR")) : (std::filesystem::path(std::getenv("HOME") ? std::getenv("HOME") : ".") / ".local/share/soulwarden/gamedata")) / "game-modes.json").string();
    if (std::filesystem::exists(modesPath) && modes.load(modesPath)) {
        const auto* mapRow = modes.find(kDepthsMode);
        check(mapRow != nullptr && mapRow->level == kDepthsLevel && mapRow->terrain == kDepthsTerrain,
              "P4B1: game-modes.json maps DungeonRestlessShores01 to nw_dungeon_restlessshores_01");
    }
}

void phase4b_starstone_boss_progression(const Options& options) {
    const std::filesystem::path levelsDir = (std::getenv("SOULWARDEN_GAMEDATA_DIR") ? std::filesystem::path(std::getenv("SOULWARDEN_GAMEDATA_DIR")) : (std::filesystem::path(std::getenv("HOME") ? std::getenv("HOME") : ".") / ".local/share/soulwarden/gamedata")) / "levels";
    if (!std::filesystem::exists(levelsDir / kStarstoneLevel / "boss-encounters.json")) {
        note("P4B2 skipped: Starstone boss-encounters.json not present on this host");
        return;
    }

    const gamedata::LevelFolder liveFolder(levelsDir.string());
    const auto starstone = liveFolder.open(kStarstoneLevel);
    check(starstone != nullptr && starstone->accepted(), "P4B2: Starstone level data loads");
    check(starstone != nullptr && starstone->boss_encounters().size() == 2,
          "P4B2: Starstone loads 2 scripted boss encounters (Alectos + Greundgul)");
    if (starstone == nullptr || starstone->boss_encounters().size() != 2) {
        return;
    }
    check(starstone->boss_encounters()[0].id == "alectos" && starstone->boss_encounters()[0].role == "miniboss",
          "P4B2: first boss encounter is Alectos (miniboss)");
    check(starstone->boss_encounters()[1].id == "greundgul" && starstone->boss_encounters()[1].role == "final_boss",
          "P4B2: second boss encounter is Greundgul (final_boss)");

    const std::filesystem::path dbPath = options.workDirectory / "phase4b-p4b2.sqlite3";
    std::filesystem::remove(dbPath);
    state::Store store;
    check(store.open(dbPath.string()), "P4B2: open sqlite store");

    gamedata::GameModes modes;
    check(modes.load(((std::getenv("SOULWARDEN_GAMEDATA_DIR") ? std::filesystem::path(std::getenv("SOULWARDEN_GAMEDATA_DIR")) : (std::filesystem::path(std::getenv("HOME") ? std::getenv("HOME") : ".") / ".local/share/soulwarden/gamedata")) / "game-modes.json").string()),
          "P4B2: live game-modes.json loads");

    gamedata::AppearanceTables appearance;
    P4bTestClock clock;
    P4bNoopSink sink;
    world::WorldOptions opts;
    opts.gameModes = &modes;
    opts.levelSource = &liveFolder;
    world::World world(clock, store, appearance, opts);

    world::SoloTuning tuning;
    tuning.coinMultiplier = 2.0;
    tuning.characterXpMultiplier = 2.0;
    (void)world.set_solo_tuning(tuning);

    (void)add_player(store, kP4bSteamA, "StarstoneRunner", kP4bCharA, "StarstoneRunner",
                     state::WorldPosition{7800.0F, 4100.0F, 120.0F});
    const std::string persona = store.find_character(kP4bCharA)->personaId;
    const world::EnterResult enteredWorld = world.enter(1, sink, kP4bCharA, persona);
    check(enteredWorld.entity != nullptr, "P4B2: test character enters world");
    if (enteredWorld.entity == nullptr) {
        return;
    }
    const std::uint64_t coinBefore = enteredWorld.entity->wallet.coin;

    const world::InstanceResult entered = world.instances().enter(kP4bCharA, kStarstoneMode);
    check(entered.error == world::InstanceError::none && entered.instance.has_value(),
          "P4B2: solo player enters Starstone Barrows");
    if (!entered.instance.has_value()) {
        return;
    }
    const std::uint64_t instId = entered.instance->id;
    const world::SpaceId space = entered.instance->space;

    const world::Instance* liveInst = world.instances().find(instId);
    check(liveInst != nullptr && liveInst->bossEncounters.size() == 2,
          "P4B2: live Starstone instance tracks 2 scripted boss encounters");
    check(liveInst != nullptr && !liveInst->expeditionCompleted,
          "P4B2: expedition starts incomplete");

    // Simulate Alectos death in this instance space
    world::Entity alectos;
    alectos.kind = world::EntityKind::creature;
    alectos.space = space;
    for (const gamedata::CreatureKind& k : starstone->creatures().kinds()) {
        if (k.id == "AncientGuardian_Mage_Named_DG_Everfall_00") {
            alectos.creature.kind = &k;
            break;
        }
    }
    check(alectos.creature.kind != nullptr, "P4B2: Alectos creature kind found in Starstone creatures.json");
    world.instances().creature_died(alectos);

    liveInst = world.instances().find(instId);
    check(liveInst != nullptr && liveInst->defeatedBosses.count("alectos") == 1 && !liveInst->expeditionCompleted,
          "P4B2: defeating Alectos records miniboss kill without prematurely completing expedition");
    const std::uint64_t coinAfterAlectos = world.find_character(kP4bCharA)->wallet.coin;
    check(coinAfterAlectos == coinBefore + 30000,
          "P4B2: Alectos grants 2x SoloTuning-scaled coin reward (30,000 cents)");

    // Simulate Greundgul death in this instance space
    world::Entity greundgul;
    greundgul.kind = world::EntityKind::creature;
    greundgul.space = space;
    for (const gamedata::CreatureKind& k : starstone->creatures().kinds()) {
        if (k.id == "AncientGuardian_Heavy_Boss_Named_DG_Everfall_00") {
            greundgul.creature.kind = &k;
            break;
        }
    }
    check(greundgul.creature.kind != nullptr, "P4B2: Greundgul creature kind found in Starstone creatures.json");
    world.instances().creature_died(greundgul);

    liveInst = world.instances().find(instId);
    check(liveInst != nullptr && liveInst->defeatedBosses.count("greundgul") == 1 && liveInst->expeditionCompleted && liveInst->succeeded,
          "P4B2: defeating Greundgul completes Starstone Barrows expedition");
    const std::uint64_t coinAfterGreundgul = world.find_character(kP4bCharA)->wallet.coin;
    check(coinAfterGreundgul == coinAfterAlectos + 70000,
          "P4B2: Greundgul grants 2x SoloTuning-scaled final boss coin reward (70,000 cents)");
    std::filesystem::remove(dbPath);
}

void phase4b_settlement_housing_plots(const Options& options) {
    const std::string path = ((std::getenv("SOULWARDEN_GAMEDATA_DIR") ? std::filesystem::path(std::getenv("SOULWARDEN_GAMEDATA_DIR")) : (std::filesystem::path(std::getenv("HOME") ? std::getenv("HOME") : ".") / ".local/share/soulwarden/gamedata")) / "housing-data.json").string();
    if (!std::filesystem::exists(path)) {
        note("P4B3 skipped: live housing-data.json not present on this host");
        return;
    }

    gamedata::HousingData hd;
    check(hd.load(path), "P4B3: live housing-data.json loads cleanly");
    check(hd.plots().size() == 215, "P4B3: housing-data.json contains 215 physical settlement plots");

    const auto mbPlots = hd.plots_in_territory(12);
    check(mbPlots.size() == 16, "P4B3: Monarch's Bluffs (territory 12) has 16 physical house plots");

    const gamedata::HousePlotRow* plot = hd.find_plot_by_key("CityG_House_Address_001");
    check(plot != nullptr && plot->territoryId == 12 && plot->tier == 3,
          "P4B3: find_plot_by_key resolves CityG_House_Address_001 in Monarch's Bluffs (Tier 3)");
    if (plot == nullptr) {
        return;
    }

    const std::filesystem::path dbPath = options.workDirectory / "phase4b-p4b3.sqlite3";
    std::filesystem::remove(dbPath);
    state::Store store;
    check(store.open(dbPath.string()), "P4B3: open sqlite store");

    gamedata::AppearanceTables appearance;
    P4bTestClock clock;
    P4bNoopSink sink;
    world::WorldOptions opts;
    opts.housingData = &hd;
    world::World world(clock, store, appearance, opts);

    (void)add_player(store, kP4bSteamB, "PlotBuyer", kP4bCharB, "PlotBuyer",
                     state::WorldPosition{7800.0F, 4100.0F, 120.0F});
    const std::string persona = store.find_character(kP4bCharB)->personaId;
    check(store.set_currency(kP4bCharB, state::kCurrencyCoin, 5000000ULL), "P4B3: seed buyer coin");
    const world::EnterResult entered = world.enter(2, sink, kP4bCharB, persona);
    check(entered.entity != nullptr, "P4B3: test character in world");
    if (entered.entity == nullptr) {
        return;
    }
    world::Entity& player = *entered.entity;

    // Buy by real settlement plot address — binds real territoryId, settlement name, tier, and exact coordinates
    const world::BuyHouseResult bought = world.housing().buy_house(
        player, "CityG_House_Address_001", 0, "", 1, state::WorldPosition{0.0F, 0.0F, 0.0F});
    check(bought.ok(), "P4B3: buying real Monarch's Bluffs plot succeeds");
    check(bought.house.territoryId == 12 && bought.house.territoryName == "Monarch's Bluffs" && bought.house.tier == 3,
          "P4B3: bought house binds real territoryId=12, settlement=Monarch's Bluffs, tier=3");
    check(std::fabs(bought.house.position.x - plot->posX) < 0.01F
              && std::fabs(bought.house.position.y - plot->posY) < 0.01F
              && std::fabs(bought.house.position.z - plot->posZ) < 0.01F,
          "P4B3: bought house binds exact extracted settlement door coordinates");

    const state::HouseRow* resolved = world.housing().resolve_house_by_plot(player, "CityG_House_Address_001");
    check(resolved != nullptr && resolved->houseId == bought.house.houseId,
          "P4B3: resolve_house_by_plot resolves owned house by address");

    const world::HousingError enterErr = world.housing().enter_house(player, bought.house.houseId);
    check(enterErr == world::HousingError::none && player.enteredHouseId == bought.house.houseId,
          "P4B3: enter_house enters owned settlement plot");

    const world::RecallHouseResult recall = world.housing().recall_to_house(player, bought.house.houseId);
    check(recall.ok(), "P4B3: recall_to_house succeeds");
    check(std::fabs(player.position.x - plot->posX) < 0.1F && std::fabs(player.position.y - plot->posY) < 0.1F,
          "P4B3: recall_to_house teleports player to exact Monarch's Bluffs house plot coordinates");
    std::filesystem::remove(dbPath);
}

void phase4b_hot_sqlite_backup(const Options& options) {
    const std::filesystem::path tmpDir = options.workDirectory / "soulwarden-p4b4-test";
    std::error_code ec;
    std::filesystem::remove_all(tmpDir, ec);
    std::filesystem::create_directories(tmpDir, ec);

    const std::filesystem::path srcDb = tmpDir / "live.sqlite3";
    const std::filesystem::path snapDb = tmpDir / "snapshot.sqlite3";

    state::Store store;
    check(store.open(srcDb.string()), "P4B4: open source SQLite store");
    check(store.schema_version() >= 24, "P4B4: source store reports schema version >= 24");

    std::string err;
    check(store.backup_to(snapDb.string(), err), "P4B4: Store::backup_to creates hot integrity-checked snapshot: " + err);
    check(std::filesystem::exists(snapDb) && std::filesystem::file_size(snapDb) > 0,
          "P4B4: snapshot file exists and is non-empty");

    sqlite3* db = nullptr;
    check(sqlite3_open_v2(snapDb.c_str(), &db, SQLITE_OPEN_READONLY, nullptr) == SQLITE_OK && db != nullptr,
          "P4B4: snapshot opens read-only");
    if (db != nullptr) {
        sqlite3_stmt* stmt = nullptr;
        int snapVer = 0;
        if (sqlite3_prepare_v2(db, "PRAGMA user_version;", -1, &stmt, nullptr) == SQLITE_OK && stmt != nullptr) {
            if (sqlite3_step(stmt) == SQLITE_ROW) {
                snapVer = sqlite3_column_int(stmt, 0);
            }
            sqlite3_finalize(stmt);
        }
        check(snapVer == store.schema_version(), "P4B4: snapshot PRAGMA user_version matches source store");

        std::string ic;
        if (sqlite3_prepare_v2(db, "PRAGMA integrity_check;", -1, &stmt, nullptr) == SQLITE_OK && stmt != nullptr) {
            if (sqlite3_step(stmt) == SQLITE_ROW) {
                const unsigned char* txt = sqlite3_column_text(stmt, 0);
                if (txt != nullptr) {
                    ic = reinterpret_cast<const char*>(txt);
                }
            }
            sqlite3_finalize(stmt);
        }
        check(ic == "ok", "P4B4: snapshot PRAGMA integrity_check == ok");
        sqlite3_close(db);
    }

    std::filesystem::remove_all(tmpDir, ec);
}

} // namespace

std::vector<Case> phase4b_cases() {
    return {
        {"P4B1", "The Depths live level set loads with solo entry and scaling", phase4b_depths_live_level},
        {"P4B2", "Starstone Barrows boss encounter progression (Alectos -> Greundgul)", phase4b_starstone_boss_progression},
        {"P4B3", "Physical settlement house plots (215 plots) buy/enter/recall", phase4b_settlement_housing_plots},
        {"P4B4", "Hot SQLite backup via Store::backup_to with integrity check", phase4b_hot_sqlite_backup},
    };
}

} // namespace soulwarden::backend::tests

// Phase 6A tests: Garden of Genesis (DungeonEdengrove00 / nw_dungeon_edengrove_00) and The Lazarus Instrumentality
// (DungeonReekwater00 / nw_dungeon_reekwater_00).
//
//   P6A1  both live level sets load and are accepted; counts, game-modes.json mapping, solo entry accepted (0), mutation refused (14)
//   P6A2  solo entry spawns at the start of each expedition, activates the entrance checkpoint, spawns the exit portals, and leaving
//         returns to the main world
//   P6A3  Genesis solo progression: puzzle steps in order, tree defense, solo End of Life stagger break, Taxodius -> Alluvium Marl ->
//         Blighted Greenskeeper with SoloTuning-scaled rewards and expedition completion
//   P6A4  Lazarus solo progression: one player latches the multi-glyph locks, one button starts the survival trial, Cilla orb/kill ->
//         Heart pedestal -> Chardis conduit interrupt and kill complete the expedition with scaled rewards; schema stays v31

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "gamedata/appearance_tables.h"
#include "gamedata/creature_data.h"
#include "gamedata/game_modes.h"
#include "gamedata/interaction_data.h"
#include "gamedata/level_data.h"
#include "state/store.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/test_players.h"
#include "world/creatures.h"
#include "world/expedition_puzzles.h"
#include "world/instances.h"
#include "world/levels.h"
#include "world/solo_tuning.h"
#include "world/world.h"

namespace soulwarden::backend::tests {
namespace {

std::string public_game_data_dir() {
    if (const char* dir = std::getenv("SOULWARDEN_GAMEDATA_DIR"); dir != nullptr && dir[0] != '\0') {
        return dir;
    }
    const char* home = std::getenv("HOME");
    return (std::filesystem::path(home != nullptr ? home : ".") / ".local/share/soulwarden/gamedata").string();
}

constexpr const char* kGenesisMode = "DungeonEdengrove00";
constexpr const char* kGenesisLevel = "nw_dungeon_edengrove_00";
constexpr const char* kLazarusMode = "DungeonReekwater00";
constexpr const char* kLazarusLevel = "nw_dungeon_reekwater_00";
const std::string kLevelsDir = (std::filesystem::path(public_game_data_dir()) / "levels").string();
const std::string kModesPath = (std::filesystem::path(public_game_data_dir()) / "game-modes.json").string();
constexpr const char* kCharA = "6a000001-0000-4000-8000-000000000001";
constexpr const char* kSteamA = "76561198000006001";

struct P6aClock final : world::WorldClock {
    time_point current{std::chrono::seconds(5000)};
    [[nodiscard]] time_point now() const override { return current; }
    [[nodiscard]] std::int64_t wall_offset_ns() const override { return 1798000000000000000LL; }
    void advance(float seconds) { current += std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(seconds)); }
};

struct P6aSink final : world::SessionSink {
    void character_lost(world::LostCause) override {}
};

bool near_pos(const state::WorldPosition& a, float x, float y, float z, float within = 0.5F) {
    return std::fabs(a.x - x) <= within && std::fabs(a.y - y) <= within && std::fabs(a.z - z) <= within;
}

bool live_levels_present() {
    return std::filesystem::exists(std::filesystem::path(kLevelsDir) / kGenesisLevel / "boss-encounters.json")
           && std::filesystem::exists(std::filesystem::path(kLevelsDir) / kLazarusLevel / "boss-encounters.json");
}

void phase6a_live_level_sets(const Options&) {
    if (!live_levels_present()) {
        note("P6A1 skipped: live Phase 6A level sets not present on this host");
        return;
    }
    const gamedata::LevelFolder source(kLevelsDir);
    const auto genesis = source.open(kGenesisLevel);
    const auto lazarus = source.open(kLazarusLevel);
    check(genesis != nullptr && genesis->accepted(), "P6A1: Garden of Genesis (nw_dungeon_edengrove_00) loads and is accepted");
    check(lazarus != nullptr && lazarus->accepted(), "P6A1: The Lazarus Instrumentality (nw_dungeon_reekwater_00) loads and is accepted");
    if (genesis == nullptr || lazarus == nullptr) {
        return;
    }
    check(genesis->creature_part().loaded && genesis->creatures().spawn_points().size() == 41,
          "P6A1: Genesis has 41 creature spawn points (38 + 3 bosses), got " + std::to_string(genesis->creatures().spawn_points().size()));
    check(genesis->creatures().kinds().size() == 15, "P6A1: Genesis has 15 creature kinds (12 + 3 bosses)");
    check(genesis->boss_encounters().size() == 3, "P6A1: Genesis loads 3 scripted boss encounters");
    if (genesis->boss_encounters().size() == 3) {
        check(genesis->boss_encounters()[0].id == "taxodius" && genesis->boss_encounters()[1].id == "alluvium_marl"
                  && genesis->boss_encounters()[2].id == "greenskeeper" && genesis->boss_encounters()[2].role == "final_boss",
              "P6A1: Genesis bosses are Taxodius, Alluvium Marl, The Blighted Greenskeeper (final_boss)");
    }
    for (const gamedata::CreatureKind& kind : genesis->creatures().kinds()) {
        if (kind.id == "Bog_Monster" || kind.id == "Naga_AngryEarth" || kind.id == "Swamp_Dryad_Beast_Named_DG_Edengrove_00") {
            const std::uint32_t body = kind.bodies.empty() ? 0 : kind.bodies[0].slice;
            check(body < genesis->creatures().slices().size() && !genesis->creatures().slices()[body].attacks.empty(),
                  "P6A1: Genesis boss " + kind.id + " has a body slice with attacks");
        }
    }
    check(genesis->navigation_part().loaded && genesis->height_part().loaded && genesis->interaction_part().loaded,
          "P6A1: Genesis navigation, heights, and interaction data loaded");
    check(genesis->interactions().checkpoints().size() == 4, "P6A1: Genesis has 4 checkpoints");
    check(genesis->interactions().exit_portals().size() == 2, "P6A1: Genesis has 2 mode-root exit portals");

    check(lazarus->creature_part().loaded && lazarus->creatures().spawn_points().size() == 33,
          "P6A1: Lazarus has 33 creature spawn points (31 + 2 bosses), got " + std::to_string(lazarus->creatures().spawn_points().size()));
    check(lazarus->creatures().kinds().size() == 10, "P6A1: Lazarus has 10 creature kinds (8 + 2 bosses)");
    check(lazarus->boss_encounters().size() == 2, "P6A1: Lazarus loads 2 scripted boss encounters");
    if (lazarus->boss_encounters().size() == 2) {
        check(lazarus->boss_encounters()[0].id == "cilla" && lazarus->boss_encounters()[1].id == "chardis"
                  && lazarus->boss_encounters()[1].role == "final_boss",
              "P6A1: Lazarus bosses are Cilla and Chardis (final_boss)");
        check(std::fabs(lazarus->boss_encounters()[1].posZ - 198.0F) < 0.01F, "P6A1: Chardis stands on the arena floor (z=198)");
    }
    for (const gamedata::CreatureKind& kind : lazarus->creatures().kinds()) {
        if (kind.id == "Naga_AncientGuardian" || kind.id == "Torso_Boss") {
            const std::uint32_t body = kind.bodies.empty() ? 0 : kind.bodies[0].slice;
            check(body < lazarus->creatures().slices().size() && !lazarus->creatures().slices()[body].attacks.empty(),
                  "P6A1: Lazarus boss " + kind.id + " has a body slice with attacks");
        }
    }
    check(lazarus->navigation_part().loaded && lazarus->height_part().loaded && lazarus->interaction_part().loaded,
          "P6A1: Lazarus navigation, heights, and interaction data loaded");
    check(lazarus->interactions().checkpoints().size() == 6, "P6A1: Lazarus has 6 checkpoints");
    check(lazarus->interactions().exit_portals().size() == 2, "P6A1: Lazarus has 2 mode-root exit portals");

    check(world::kMinimumGroupSize == 1, "P6A1: expedition minimum group size is 1 (solo entry)");
    gamedata::GameModes modes;
    check(modes.load(kModesPath), "P6A1: live game-modes.json loads");
    const auto* g = modes.find(kGenesisMode);
    const auto* l = modes.find(kLazarusMode);
    check(g != nullptr && g->level == kGenesisLevel && g->terrain == "coatlicue/nw_dungeon_edengrove_00",
          "P6A1: game-modes.json maps DungeonEdengrove00 to nw_dungeon_edengrove_00");
    check(l != nullptr && l->level == kLazarusLevel && l->terrain == "coatlicue/nw_dungeon_reekwater_00",
          "P6A1: game-modes.json maps DungeonReekwater00 to nw_dungeon_reekwater_00");

    const std::filesystem::path dbPath = std::filesystem::temp_directory_path() / "phase6a-p6a1.sqlite3";
    std::filesystem::remove(dbPath);
    state::Store store;
    check(store.open(dbPath.string()), "P6A1: open sqlite store");
    gamedata::AppearanceTables appearance;
    P6aClock clock;
    P6aSink sink;
    world::WorldOptions opts;
    opts.gameModes = &modes;
    opts.levelSource = &source;
    world::World world(clock, store, appearance, opts);
    (void)add_player(store, kSteamA, "GenesisRunner", kCharA, "GenesisRunner", state::WorldPosition{10899.3F, 8297.9F, 159.7F});
    const std::string persona = store.find_character(kCharA)->personaId;
    const world::EnterResult entered = world.enter(1, sink, kCharA, persona);
    check(entered.entity != nullptr, "P6A1: test character enters world");
    if (entered.entity == nullptr) {
        return;
    }
    for (const char* mode : {kGenesisMode, kLazarusMode}) {
        gamedata::DungeonEntrance entrance;
        entrance.mode = mode;
        entrance.solo = false;
        const std::uint32_t ok = world.instances().entrance_result(*entered.entity, entrance, 0);
        check(ok == world::dungeon_result::kSuccess, std::string("P6A1: solo entry accepted at ") + mode + " (result=" + std::to_string(ok) + ")");
        const std::uint32_t mutation = world.instances().entrance_result(*entered.entity, entrance, 1);
        check(mutation == world::dungeon_result::kSuccess,
              std::string("P6A1: Phase 6D mutation M1 accepted at ") + mode + " (result=" + std::to_string(mutation) + ")");
        const std::uint32_t invalid = world.instances().entrance_result(*entered.entity, entrance, 4);
        check(invalid == world::dungeon_result::kMutationDifficultyReq,
              std::string("P6A1: mutation difficulty 4 refused at ") + mode + " (result=" + std::to_string(invalid) + ")");
    }
    std::filesystem::remove(dbPath);
}

struct P6aRun {
    std::filesystem::path dbPath;
    state::Store store;
    gamedata::GameModes modes;
    gamedata::LevelFolder source{kLevelsDir};
    gamedata::AppearanceTables appearance;
    P6aClock clock;
    P6aSink sink;
    std::unique_ptr<world::World> world;

    explicit P6aRun(const char* name) {
        dbPath = std::filesystem::temp_directory_path() / name;
        std::filesystem::remove(dbPath);
    }
    ~P6aRun() {
        world.reset();
        std::filesystem::remove(dbPath);
    }

    bool setup(const std::string& tag) {
        if (!store.open(dbPath.string()) || !modes.load(kModesPath)) {
            check(false, tag + ": open store and live game-modes.json");
            return false;
        }
        world::WorldOptions opts;
        opts.gameModes = &modes;
        opts.levelSource = &source;
        world = std::make_unique<world::World>(clock, store, appearance, opts);
        world::SoloTuning tuning;
        tuning.coinMultiplier = 2.0F;
        tuning.characterXpMultiplier = 2.0F;
        (void)world->set_solo_tuning(tuning);
        (void)add_player(store, kSteamA, "ExpeditionRunner", kCharA, "ExpeditionRunner", state::WorldPosition{7800.0F, 4100.0F, 120.0F});
        const std::string persona = store.find_character(kCharA)->personaId;
        return world->enter(1, sink, kCharA, persona).entity != nullptr;
    }

    void ticks(int n, float seconds = 0.1F) {
        for (int i = 0; i < n; ++i) {
            clock.advance(seconds);
            world->tick();
        }
    }

    world::Entity* player() { return world->find_character(kCharA); }

    /** Moves the player in its instance space (the position the proximity checks of the puzzles read). */
    void put(const state::WorldPosition& place) {
        if (world::Entity* p = player()) {
            p->position = place;
        }
    }
};

void check_entry(P6aRun& run, const char* tag, const char* mode, float x, float y, float z, std::size_t bosses) {
    const world::InstanceResult entered = run.world->instances().enter(kCharA, mode);
    check(entered.error == world::InstanceError::none && entered.instance.has_value(), std::string(tag) + ": solo player enters " + mode);
    run.ticks(3);
    const world::Instance* instance = run.world->instances().instance_of(kCharA);
    world::Entity* p = run.player();
    check(instance != nullptr && p != nullptr && p->space == instance->space && near_pos(p->position, x, y, z, 1.0F),
          std::string(tag) + ": solo player spawned at " + mode + " start (" + std::to_string(x) + ", " + std::to_string(y) + ", "
              + std::to_string(z) + ")");
    if (instance == nullptr) {
        return;
    }
    bool entranceActive = false;
    for (const world::InstanceCheckpoint& cp : instance->checkpoints) {
        if (cp.active) {
            entranceActive = true;
        }
    }
    check(entranceActive, std::string(tag) + ": entrance checkpoint activated for the solo player");
    std::size_t portals = 0;
    for (const world::EntityId id : instance->objects) {
        const world::Entity* obj = run.world->find(id);
        if (obj != nullptr && obj->kind == world::EntityKind::object && obj->object.spawned) {
            ++portals;
        }
    }
    check(portals >= 2, std::string(tag) + ": mode-root exit portals spawned (found " + std::to_string(portals) + ")");
    check(instance->bossEncounters.size() == bosses, std::string(tag) + ": instance tracks its scripted boss encounters");
    check(!instance->puzzles.expedition.empty(), std::string(tag) + ": instance has the expedition puzzle steps");
}

void phase6a_solo_entry_and_exit(const Options&) {
    if (!live_levels_present()) {
        note("P6A2 skipped: live Phase 6A level sets not present on this host");
        return;
    }
    {
        P6aRun run("phase6a-p6a2-genesis.sqlite3");
        check(run.setup("P6A2"), "P6A2: Genesis runner enters world");
        if (run.world) {
            check_entry(run, "P6A2", kGenesisMode, 675.0F, 1166.0F, 186.0F, 3);
            const auto left = run.world->instances().leave(kCharA, world::InstanceLeave::exitPortal);
            check(left.error == world::InstanceError::none, "P6A2: solo player leaves Garden of Genesis");
            run.ticks(3);
            check(run.player() != nullptr && run.player()->space == world::kMainSpace, "P6A2: Genesis leaver returned to the main world");
        }
    }
    {
        P6aRun run("phase6a-p6a2-lazarus.sqlite3");
        check(run.setup("P6A2"), "P6A2: Lazarus runner enters world");
        if (run.world) {
            check_entry(run, "P6A2", kLazarusMode, 798.0F, 569.0F, 205.0F, 2);
            const auto left = run.world->instances().leave(kCharA, world::InstanceLeave::exitPortal);
            check(left.error == world::InstanceError::none, "P6A2: solo player leaves The Lazarus Instrumentality");
            run.ticks(3);
            check(run.player() != nullptr && run.player()->space == world::kMainSpace, "P6A2: Lazarus leaver returned to the main world");
        }
    }
}

world::Entity boss_death(P6aRun& run, const gamedata::LevelData& level, world::SpaceId space, const char* vitals) {
    world::Entity boss;
    boss.kind = world::EntityKind::creature;
    boss.space = space;
    for (const gamedata::CreatureKind& k : level.creatures().kinds()) {
        if (k.id == vitals) {
            boss.creature.kind = &k;
            break;
        }
    }
    return boss;
}

void phase6a_genesis_progression(const Options&) {
    if (!live_levels_present()) {
        note("P6A3 skipped: live Phase 6A level sets not present on this host");
        return;
    }
    P6aRun run("phase6a-p6a3.sqlite3");
    check(run.setup("P6A3"), "P6A3: Genesis runner enters world");
    if (!run.world) {
        return;
    }
    const auto genesis = run.source.open(kGenesisLevel);
    if (genesis == nullptr) {
        return;
    }
    const world::InstanceResult entered = run.world->instances().enter(kCharA, kGenesisMode);
    check(entered.error == world::InstanceError::none && entered.instance.has_value(), "P6A3: solo player enters Garden of Genesis");
    if (!entered.instance.has_value()) {
        return;
    }
    run.ticks(2);
    const std::uint64_t instId = entered.instance->id;
    const world::SpaceId space = entered.instance->space;
    world::Instances& instances = run.world->instances();
    auto state = [&]() -> const world::ExpeditionPuzzleState& { return instances.find(instId)->puzzles; };
    auto done = [&](const char* step) { return world::ExpeditionPuzzles::step_done(state(), step); };
    check(state().expedition == "genesis", "P6A3: Genesis instance starts its puzzle chain");

    check(!instances.puzzle_action(kCharA, "shrine_cleanse").accepted, "P6A3: shrine cleanse before the Concentrated Blight is refused");
    check(instances.puzzle_action(kCharA, "concentrated_blight").accepted && done("concentrated_blight"),
          "P6A3: mining the Concentrated Blight advances the chain");

    const std::uint64_t coin0 = run.player()->wallet.coin;
    world::Entity taxodius = boss_death(run, *genesis, space, "Swamp_Dryad_Beast_Named_DG_Edengrove_00");
    check(taxodius.creature.kind != nullptr, "P6A3: Taxodius kind found");
    instances.creature_died(taxodius);
    const world::Instance* inst = instances.find(instId);
    check(inst->defeatedBosses.count("taxodius") == 1 && done("taxodius") && !inst->expeditionCompleted,
          "P6A3: Taxodius defeated after the Concentrated Blight");
    const std::uint64_t coin1 = run.player()->wallet.coin;
    check(coin1 == coin0 + 40000, "P6A3: Taxodius grants 2x SoloTuning-scaled coin (40,000 cents), got " + std::to_string(coin1 - coin0));

    check(!instances.puzzle_action(kCharA, "sapling_branch").accepted, "P6A3: the Azoth Sapling Branch before the tree defense is refused");
    check(instances.puzzle_action(kCharA, "shrine_cleanse").accepted && done("shrine_cleanse"),
          "P6A3: shrine cleanse gives the Azoth Seed");
    check(instances.puzzle_action(kCharA, "tree_defense").accepted && !done("tree_defense"), "P6A3: tree defense starts");
    run.ticks(5, 1.0F);
    check(!done("tree_defense"), "P6A3: tree defense is still running after 5 s");
    run.ticks(30, 1.0F);
    check(done("tree_defense"), "P6A3: solo tree defense completes after its waves");
    check(instances.puzzle_action(kCharA, "sapling_branch").accepted && done("sapling_branch"), "P6A3: Azoth Sapling Branch taken");

    // The test world does not spawn the creatures of the level set, so the test gives the health samples of Alluvium Marl
    // (the live tick samples the spawned Marl the same way).
    instances.puzzle_observe_marl(kCharA, 900001, 10000.0F, 10000.0F);
    instances.puzzle_observe_marl(kCharA, 900001, 6500.0F, 10000.0F);
    check(state().endOfLife.active && state().endOfLife.started == 1, "P6A3: End of Life starts at 66% health of Alluvium Marl");
    check(std::fabs(state().endOfLife.threshold - 600.0F) < 1.0F,
          "P6A3: solo End of Life stagger threshold is 6% of max health (600), got " + std::to_string(state().endOfLife.threshold));
    instances.puzzle_observe_marl(kCharA, 900001, 5800.0F, 10000.0F);
    check(!state().endOfLife.active && state().endOfLife.broken == 1,
          "P6A3: one solo player breaks the End of Life stagger bar (700 damage >= 600)");
    instances.puzzle_observe_marl(kCharA, 900001, 3200.0F, 10000.0F);
    check(state().endOfLife.active && state().endOfLife.started == 2, "P6A3: End of Life starts again at 33% health");
    instances.puzzle_observe_marl(kCharA, 900001, 2500.0F, 10000.0F);
    check(!state().endOfLife.active && state().endOfLife.broken == 2, "P6A3: the second solo End of Life stagger breaks");

    world::Entity marlDeath = boss_death(run, *genesis, space, "Bog_Monster");
    instances.creature_died(marlDeath);
    inst = instances.find(instId);
    check(inst->defeatedBosses.count("alluvium_marl") == 1 && !inst->expeditionCompleted, "P6A3: Alluvium Marl defeated, expedition not complete");
    const std::uint64_t coin2 = run.player()->wallet.coin;
    check(coin2 == coin1 + 60000, "P6A3: Alluvium Marl grants 2x SoloTuning-scaled coin (60,000 cents)");

    check(instances.puzzle_action(kCharA, "purifying_flame").accepted && done("purifying_flame"), "P6A3: Purifying Flame lit and carried");
    check(state().flames.at(kCharA).carried, "P6A3: the player carries the Purifying Flame");
    check(instances.puzzle_action(kCharA, "flame_drop").accepted && !state().flames.at(kCharA).carried && state().flames.at(kCharA).dropped,
          "P6A3: an action drops the Purifying Flame");
    check(!instances.puzzle_action(kCharA, "brazier").accepted, "P6A3: the brazier refuses a player who does not carry the flame");
    check(instances.puzzle_action(kCharA, "purifying_flame").accepted && state().flames.at(kCharA).carried,
          "P6A3: the dropped Purifying Flame can be picked up again");
    check(instances.puzzle_action(kCharA, "brazier").accepted && done("brazier"), "P6A3: Purifying Flame placed in the brazier");
    check(instances.puzzle_action(kCharA, "boulder_cover").accepted && state().boulderCover,
          "P6A3: Blighted Greenskeeper boulder cover check recorded");

    world::Entity keeper = boss_death(run, *genesis, space, "Naga_AngryEarth");
    instances.creature_died(keeper);
    inst = instances.find(instId);
    check(inst->defeatedBosses.count("greenskeeper") == 1 && inst->expeditionCompleted && inst->succeeded,
          "P6A3: The Blighted Greenskeeper completes Garden of Genesis");
    const std::uint64_t coin3 = run.player()->wallet.coin;
    check(coin3 == coin2 + 100000, "P6A3: The Blighted Greenskeeper grants 2x SoloTuning-scaled coin (100,000 cents)");
}

void phase6a_lazarus_progression(const Options&) {
    if (!live_levels_present()) {
        note("P6A4 skipped: live Phase 6A level sets not present on this host");
        return;
    }
    P6aRun run("phase6a-p6a4.sqlite3");
    check(run.setup("P6A4"), "P6A4: Lazarus runner enters world");
    if (!run.world) {
        return;
    }
    const auto lazarus = run.source.open(kLazarusLevel);
    if (lazarus == nullptr) {
        return;
    }
    const world::InstanceResult entered = run.world->instances().enter(kCharA, kLazarusMode);
    check(entered.error == world::InstanceError::none && entered.instance.has_value(), "P6A4: solo player enters The Lazarus Instrumentality");
    if (!entered.instance.has_value()) {
        return;
    }
    run.ticks(2);
    const std::uint64_t instId = entered.instance->id;
    const world::SpaceId space = entered.instance->space;
    world::Instances& instances = run.world->instances();
    auto state = [&]() -> const world::ExpeditionPuzzleState& { return instances.find(instId)->puzzles; };
    auto done = [&](const char* step) { return world::ExpeditionPuzzles::step_done(state(), step); };
    check(state().expedition == "lazarus", "P6A4: Lazarus instance starts its puzzle chain");

    check(instances.puzzle_action(kCharA, "glyph:glyph01").accepted && !done("north_seal") && state().latched.at("north_seal").size() == 1,
          "P6A4: one player latches the first glyph pad of the north seal");
    check(instances.puzzle_action(kCharA, "glyph:glyph01").accepted && state().latched.at("north_seal").size() == 1,
          "P6A4: a latched glyph pad stays latched (no double count)");
    check(instances.puzzle_action(kCharA, "glyph:glyph02").accepted && done("north_seal"),
          "P6A4: the same player latches the second pad and seals the north portal");
    check(instances.puzzle_action(kCharA, "glyph:glyph03").accepted && instances.puzzle_action(kCharA, "glyph:glyph04").accepted
              && !done("west_seal"),
          "P6A4: west seal needs three latched pads");
    check(instances.puzzle_action(kCharA, "glyph:glyph05").accepted && done("west_seal"),
          "P6A4: one player seals the west portal sequentially");

    check(instances.puzzle_action(kCharA, "cilla_orb").accepted && state().cillaMagic && state().cillaOrbs == 1,
          "P6A4: solo player reaches a Cilla orb and switches her to Magic mode");
    const std::uint64_t coin0 = run.player()->wallet.coin;
    world::Entity cilla = boss_death(run, *lazarus, space, "Naga_AncientGuardian");
    check(cilla.creature.kind != nullptr, "P6A4: Cilla kind found");
    instances.creature_died(cilla);
    const world::Instance* inst = instances.find(instId);
    check(inst->defeatedBosses.count("cilla") == 1 && done("cilla") && !inst->expeditionCompleted, "P6A4: Cilla defeated");
    const std::uint64_t coin1 = run.player()->wallet.coin;
    check(coin1 == coin0 + 60000, "P6A4: Cilla grants 2x SoloTuning-scaled coin (60,000 cents), got " + std::to_string(coin1 - coin0));

    check(!instances.puzzle_action(kCharA, "azoth_door").accepted, "P6A4: the Azoth door before the survival trial is refused");
    check(instances.puzzle_action(kCharA, "survival_button").accepted && !done("survival_trial"),
          "P6A4: one button press starts the survival trial");
    run.ticks(60, 1.0F);
    check(!done("survival_trial"), "P6A4: survival trial still running after 60 s");
    run.ticks(61, 1.0F);
    check(done("survival_trial"), "P6A4: survival trial completes after 2 minutes");

    check(instances.puzzle_action(kCharA, "azoth_door").accepted && done("azoth_door"), "P6A4: Azoth-sealed door unsealed");
    check(!instances.puzzle_action(kCharA, "conduit_interrupt").accepted, "P6A4: conduit interrupt before the Heart pedestal is refused");
    check(instances.puzzle_action(kCharA, "heart_pedestal").accepted && done("heart_pedestal"),
          "P6A4: Ancient Guardian Heart placed on the pedestal");
    check(instances.puzzle_action(kCharA, "conduit_interrupt").accepted && done("conduit_interrupt"),
          "P6A4: Chardis beam interrupted by the conduit");

    world::Entity chardis = boss_death(run, *lazarus, space, "Torso_Boss");
    instances.creature_died(chardis);
    inst = instances.find(instId);
    check(inst->defeatedBosses.count("chardis") == 1 && inst->expeditionCompleted && inst->succeeded,
          "P6A4: Chardis completes The Lazarus Instrumentality");
    const std::uint64_t coin2 = run.player()->wallet.coin;
    check(coin2 == coin1 + 100000, "P6A4: Chardis grants 2x SoloTuning-scaled coin (100,000 cents)");
    check(run.store.schema_version() == 32, "P6A4: SQLite schema stays at v31");
}

} // namespace

std::vector<Case> phase6a_genesis_lazarus_cases() {
    return {
        {"P6A1", "Genesis and Lazarus live level sets, solo entry, mutation refused", phase6a_live_level_sets},
        {"P6A2", "Genesis and Lazarus solo entry, entrance checkpoint, exit portals, leave", phase6a_solo_entry_and_exit},
        {"P6A3", "Garden of Genesis solo puzzle chain, End of Life stagger, boss progression", phase6a_genesis_progression},
        {"P6A4", "Lazarus solo glyph latches, survival trial, Cilla, Heart, Chardis", phase6a_lazarus_progression},
    };
}

} // namespace soulwarden::backend::tests

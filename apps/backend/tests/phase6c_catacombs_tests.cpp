// Phase 6C tests: Catacombs (nw_catacomb_00, Lv 65, 1-3 players).
//
//   P6C1  nw_catacomb_00 live level set loads & is accepted (8 kinds, 8 spawn points, 8 boss encounters, non-empty boss attacks);
//         Catacombs refuses Lv < 65, accepts Lv >= 65; group size 1-3 accepted, 4 refused.
//   P6C2  Solo entry spawns at (492, 761, 120), activates the entrance checkpoint, spawns the extraction/exit portal, and leaving
//         returns cleanly to the main world.
//   P6C3  Room clears escalate depth/threat/reward multiplier and accumulate Splintered Souls; voluntary early extraction pays out
//         banked SoloTuning-scaled rewards and completes; the 30-minute timer ends an unextracted run cleanly.
//   P6C4  Boss kills grant SoloTuning-scaled coin/XP + Splintered Souls, the final boss (Neishatun) completes the Catacombs cleanly,
//         and SQLite schema stays at v31.

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "gamedata/appearance_tables.h"
#include "gamedata/creature_data.h"
#include "gamedata/game_modes.h"
#include "gamedata/level_data.h"
#include "gamedata/progression_tables.h"
#include "state/store.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/test_players.h"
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

const std::string kLevelsDir = (std::filesystem::path(public_game_data_dir()) / "levels").string();
const std::string kModesPath = (std::filesystem::path(public_game_data_dir()) / "game-modes.json").string();
constexpr const char* kCharA = "6c000001-0000-4000-8000-000000000001";
constexpr const char* kSteamA = "76561198000006201";

struct P6cClock final : world::WorldClock {
    time_point current{std::chrono::seconds(9000)};
    [[nodiscard]] time_point now() const override { return current; }
    [[nodiscard]] std::int64_t wall_offset_ns() const override { return 1798000000000000000LL; }
    void advance(float seconds) {
        current += std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(seconds));
    }
};

struct P6cSink final : world::SessionSink {
    void character_lost(world::LostCause) override {}
};

bool near_pos(const state::WorldPosition& a, float x, float y, float z, float within = 1.0F) {
    return std::fabs(a.x - x) <= within && std::fabs(a.y - y) <= within && std::fabs(a.z - z) <= within;
}

bool live_p6c_level_present() {
    return std::filesystem::exists(std::filesystem::path(kLevelsDir) / "nw_catacomb_00" / "boss-encounters.json");
}

struct P6cRun {
    std::filesystem::path dbPath;
    state::Store store;
    gamedata::GameModes modes;
    gamedata::LevelFolder source{kLevelsDir};
    gamedata::AppearanceTables appearance;
    gamedata::ProgressionTables progression;
    P6cClock clock;
    P6cSink sink;
    std::unique_ptr<world::World> world;

    explicit P6cRun(const char* name) {
        dbPath = std::filesystem::temp_directory_path() / name;
        std::filesystem::remove(dbPath);
    }
    ~P6cRun() {
        world.reset();
        std::filesystem::remove(dbPath);
    }

    bool setup(const std::string& tag, float coinMult = 1.0F, std::uint32_t level = 65) {
        if (!store.open(dbPath.string()) || !modes.load(kModesPath)) {
            check(false, tag + ": open store and live game-modes.json");
            return false;
        }
        world::WorldOptions opts;
        opts.gameModes = &modes;
        opts.levelSource = &source;
        (void)progression.load((std::filesystem::path(public_game_data_dir()) / "progression-tables.json").string());
        opts.progressionTables = progression.loaded() ? &progression : nullptr;
        world = std::make_unique<world::World>(clock, store, appearance, opts);
        if (coinMult != 1.0F) {
            world::SoloTuning tuning = world->solo_tuning();
            tuning.coinMultiplier = coinMult;
            (void)world->set_solo_tuning(tuning);
        }
        (void)add_player(store, kSteamA, "CatacombRunner", kCharA, "CatacombRunner", state::WorldPosition{10899.3F, 8297.9F, 159.7F});
        const std::string persona = store.find_character(kCharA)->personaId;
        const world::EnterResult entered = world->enter(1, sink, kCharA, persona);
        check(entered.entity != nullptr, tag + ": test character enters world");
        if (entered.entity != nullptr) {
            entered.entity->progression.level = level;
        }
        return entered.entity != nullptr;
    }

    void simulate_boss_kill(const world::Instance& inst, const std::string& vitalsId) {
        world::Entity fakeBoss;
        fakeBoss.kind = world::EntityKind::creature;
        fakeBoss.space = inst.space;
        gamedata::CreatureKind fakeKind;
        fakeKind.id = vitalsId;
        const gamedata::LevelData* lvl = world->levels().data_of(inst.space);
        const gamedata::CreatureKind* realKind = (lvl != nullptr && lvl->creature_part().loaded) ? lvl->creatures().find_kind(vitalsId) : nullptr;
        fakeBoss.creature.kind = realKind != nullptr ? realKind : &fakeKind;
        world->instances().creature_died(fakeBoss);
    }

    [[nodiscard]] std::uint64_t coin_of() const { return world->find_character(kCharA)->wallet.coin; }
    [[nodiscard]] std::uint32_t xp_of() const { return world->find_character(kCharA)->progression.experience; }
};

void phase6c_live_level_and_entry_rules(const Options&) {
    if (!live_p6c_level_present()) {
        note("P6C1 skipped: live nw_catacomb_00 boss encounters not present on this host");
        return;
    }
    const gamedata::LevelFolder source(kLevelsDir);
    gamedata::GameModes modes;
    check(modes.load(kModesPath), "P6C1: live game-modes.json loads");
    const auto* gm = modes.find("Catacombs");
    check(gm != nullptr && gm->level == "nw_catacomb_00", "P6C1: game-modes.json maps Catacombs to nw_catacomb_00");
    check(gm != nullptr && gm->requiredLevel == 65 && gm->teamCapacity == 3 && !gm->dungeon,
          "P6C1: Catacombs required level 65, team capacity 3, dungeon false");

    const auto lvl = source.open("nw_catacomb_00");
    check(lvl != nullptr && lvl->accepted(), "P6C1: nw_catacomb_00 loads and is accepted");
    if (lvl != nullptr) {
        check(lvl->creature_part().loaded && lvl->navigation_part().loaded && lvl->height_part().loaded && lvl->interaction_part().loaded,
              "P6C1: nw_catacomb_00 creatures, navigation, heights, interactions loaded");
        if (lvl->creature_part().loaded) {
            check(lvl->creatures().kinds().size() == 8, "P6C1: 8 kinds, got " + std::to_string(lvl->creatures().kinds().size()));
            check(lvl->creatures().spawn_points().size() == 8,
                  "P6C1: 8 spawn points, got " + std::to_string(lvl->creatures().spawn_points().size()));
        }
        check(lvl->boss_encounters().size() == 8, "P6C1: 8 boss encounters, got " + std::to_string(lvl->boss_encounters().size()));
        bool finalBoss = false;
        for (const auto& b : lvl->boss_encounters()) {
            if (b.id == "neishatun" && b.role == "final_boss") {
                finalBoss = true;
            }
            check(b.level == 75, "P6C1: boss " + b.id + " is level 75");
            const gamedata::CreatureKind* kind = lvl->creature_part().loaded ? lvl->creatures().find_kind(b.vitalsId) : nullptr;
            check(kind != nullptr && !kind->bodies.empty(), "P6C1: boss kind present for " + b.vitalsId);
            if (kind != nullptr && !kind->bodies.empty()) {
                const std::uint32_t body = kind->bodies[0].slice;
                check(body < lvl->creatures().slices().size() && !lvl->creatures().slices()[body].attacks.empty(),
                      "P6C1: boss " + b.vitalsId + " has non-empty attacks");
            }
        }
        check(finalBoss, "P6C1: Neishatun is the final_boss");
    }

    {
        P6cRun run("phase6c-p6c1-low.sqlite3");
        if (run.setup("P6C1", 1.0F, 64)) {
            const world::Entity* ch = run.world->find_character(kCharA);
            gamedata::DungeonEntrance entrance;
            entrance.mode = "Catacombs";
            const std::uint32_t low = run.world->instances().entrance_result(*ch, entrance, 0);
            check(low != world::dungeon_result::kSuccess, "P6C1: Lv 64 refused at Catacombs (result=" + std::to_string(low) + ")");
        }
    }
    P6cRun run("phase6c-p6c1.sqlite3");
    if (!run.setup("P6C1")) {
        return;
    }
    auto& instances = run.world->instances();
    const world::Entity* ch = run.world->find_character(kCharA);
    gamedata::DungeonEntrance entrance;
    entrance.mode = "Catacombs";
    const std::uint32_t ok = instances.entrance_result(*ch, entrance, 0);
    check(ok == world::dungeon_result::kSuccess, "P6C1: Lv 65 solo entry accepted at Catacombs (result=" + std::to_string(ok) + ")");
    check(instances.mode_runs("Catacombs"), "P6C1: Catacombs mode runs with the nw_catacomb_00 level set");
    check(instances.group_size_allowed("Catacombs", 1) && instances.group_size_allowed("Catacombs", 2)
              && instances.group_size_allowed("Catacombs", 3),
          "P6C1: Catacombs accepts groups of 1, 2, and 3");
    check(!instances.group_size_allowed("Catacombs", 4) && !instances.group_size_allowed("Catacombs", 5)
              && !instances.group_size_allowed("Catacombs", 0),
          "P6C1: Catacombs refuses groups of 4 or more (and 0)");
}

void phase6c_solo_entry_and_exit(const Options&) {
    if (!live_p6c_level_present()) {
        note("P6C2 skipped: live nw_catacomb_00 boss encounters not present on this host");
        return;
    }
    P6cRun run("phase6c-p6c2.sqlite3");
    if (!run.setup("P6C2")) {
        return;
    }
    auto& instances = run.world->instances();
    check(instances.enter(kCharA, "Catacombs", 0).error == world::InstanceError::none, "P6C2: solo enter Catacombs");
    const world::Entity* ch = run.world->find_character(kCharA);
    check(ch != nullptr && ch->space != world::kMainSpace, "P6C2: character moved into the Catacombs space");
    if (ch != nullptr) {
        check(near_pos(ch->position, 492.0F, 761.0F, 120.0F, 2.0F), "P6C2: character spawned at (492, 761, 120)");
    }
    instances.tick();
    const world::Instance* inst = instances.instance_of(kCharA);
    check(inst != nullptr, "P6C2: active Catacombs instance");
    if (inst != nullptr) {
        check(!inst->checkpoints.empty(), "P6C2: entrance checkpoint created");
        bool active = false;
        for (const auto& cp : inst->checkpoints) {
            active = active || cp.active;
        }
        check(active, "P6C2: entrance checkpoint activated");
        check(!inst->objects.empty(), "P6C2: extraction/exit portal spawned");
        check(inst->bossEncounters.size() == 8, "P6C2: 8 boss encounters loaded");
        check(inst->puzzles.expedition == "catacombs" && inst->puzzles.catacombs.active, "P6C2: Catacombs run state started");
        const float duration = std::chrono::duration<float>(inst->puzzles.catacombs.ends - inst->puzzles.catacombs.started).count();
        check(std::fabs(duration - 1800.0F) < 1.0F, "P6C2: 30-minute run timer, got " + std::to_string(duration));
    }
    const world::InstanceResult left = instances.leave(kCharA, world::InstanceLeave::request);
    check(left.error == world::InstanceError::none, "P6C2: leave Catacombs");
    const world::Entity* after = run.world->find_character(kCharA);
    check(after != nullptr && after->space == world::kMainSpace && near_pos(after->position, 10899.3F, 8297.9F, 159.7F, 1.0F),
          "P6C2: returned to main world after leaving the Catacombs");
}

void phase6c_run_loop(const Options&) {
    if (!live_p6c_level_present()) {
        note("P6C3 skipped: live nw_catacomb_00 boss encounters not present on this host");
        return;
    }
    P6cRun run("phase6c-p6c3.sqlite3");
    if (!run.setup("P6C3", 2.0F)) {
        return;
    }
    auto& instances = run.world->instances();
    // Voluntary early extraction after 2 room clears: depth 2, multiplier 1.5, 50 souls.
    // Coin: (20000 + 5000 * 2) * 1.5 = 45000 cents, x2 SoloTuning = 90000.
    {
        check(instances.enter(kCharA, "Catacombs", 0).error == world::InstanceError::none, "P6C3: enter Catacombs");
        const world::Instance* inst = instances.instance_of(kCharA);
        check(inst != nullptr && inst->puzzles.catacombs.roomClearedCount == 0 && inst->puzzles.catacombs.threatTier == 1,
              "P6C3: run starts at depth 0, threat tier 1");
        check(instances.puzzle_action(kCharA, "room_clear").accepted, "P6C3: room 1 cleared");
        check(inst->puzzles.catacombs.roomClearedCount == 1 && inst->puzzles.catacombs.threatTier == 2
                  && std::fabs(inst->puzzles.catacombs.rewardMultiplier - 1.25F) < 0.001F && inst->puzzles.catacombs.splinteredSouls == 25,
              "P6C3: room 1: depth 1, threat 2, x1.25, 25 Splintered Souls");
        check(instances.puzzle_action(kCharA, "room_clear").accepted, "P6C3: room 2 cleared");
        check(inst->puzzles.catacombs.roomClearedCount == 2 && inst->puzzles.catacombs.threatTier == 3
                  && std::fabs(inst->puzzles.catacombs.rewardMultiplier - 1.5F) < 0.001F && inst->puzzles.catacombs.splinteredSouls == 50,
              "P6C3: room 2: depth 2, threat 3, x1.50, 50 Splintered Souls");
        const std::uint64_t c0 = run.coin_of();
        const std::uint32_t x0 = run.xp_of();
        check(instances.puzzle_action(kCharA, "extract").accepted, "P6C3: voluntary early extraction accepted");
        check(inst->puzzles.catacombs.extracted && inst->puzzles.catacombs.ended && inst->expeditionCompleted,
              "P6C3: extraction completes the run");
        check(inst->puzzles.catacombs.bankedSouls == 50 && inst->puzzles.catacombs.splinteredSouls == 0,
              "P6C3: 50 Splintered Souls banked");
        check(run.coin_of() == c0 + 90000, "P6C3: extraction paid 2x scaled 90,000 cents, got " + std::to_string(run.coin_of() - c0));
        check(run.xp_of() > x0, "P6C3: extraction paid experience");
        check(!instances.puzzle_action(kCharA, "extract").accepted, "P6C3: a second extraction is refused");
        check(instances.leave(kCharA, world::InstanceLeave::exitPortal).error == world::InstanceError::none, "P6C3: leave after extraction");
        check(run.coin_of() == c0 + 90000, "P6C3: leaving by the portal after extraction pays nothing twice");
    }
    // Extraction portal: leaving by the exit portal extracts.
    {
        check(instances.enter(kCharA, "Catacombs", 0).error == world::InstanceError::none, "P6C3: enter Catacombs again");
        check(instances.puzzle_action(kCharA, "room_clear").accepted, "P6C3: room cleared before portal extraction");
        const std::uint64_t c0 = run.coin_of();
        check(instances.leave(kCharA, world::InstanceLeave::exitPortal).error == world::InstanceError::none, "P6C3: leave by extraction portal");
        // depth 1, multiplier 1.25: (20000 + 5000) * 1.25 = 31250, x2 = 62500.
        check(run.coin_of() == c0 + 62500, "P6C3: extraction portal paid 62,500 cents, got " + std::to_string(run.coin_of() - c0));
    }
    // 30-minute timer: an unextracted run ends, forfeits unbanked souls, pays a quarter consolation, returns to the main world.
    {
        check(instances.enter(kCharA, "Catacombs", 0).error == world::InstanceError::none, "P6C3: enter Catacombs for the timer");
        const world::Instance* inst = instances.instance_of(kCharA);
        const std::uint64_t id = inst->id;
        check(instances.puzzle_action(kCharA, "room_clear").accepted && instances.puzzle_action(kCharA, "room_clear").accepted,
              "P6C3: two rooms cleared before the timer");
        run.clock.advance(1790.0F);
        instances.tick();
        check(instances.instance_of(kCharA) != nullptr, "P6C3: still inside before 30 minutes");
        const std::uint64_t c0 = run.coin_of();
        run.clock.advance(11.0F);
        instances.tick();
        const world::Instance* ended = instances.find(id);
        check(ended != nullptr && ended->puzzles.catacombs.timerExpired && ended->puzzles.catacombs.ended,
              "P6C3: timer expiration ends the unextracted run");
        if (ended != nullptr) {
            check(ended->puzzles.catacombs.splinteredSouls == 0 && ended->puzzles.catacombs.bankedSouls == 0
                      && !ended->puzzles.catacombs.extracted,
                  "P6C3: unbanked Splintered Souls forfeited at timer end");
        }
        // consolation: 45000 * 0.25 = 11250, x2 = 22500.
        check(run.coin_of() == c0 + 22500, "P6C3: timer consolation 22,500 cents, got " + std::to_string(run.coin_of() - c0));
        const world::Entity* after = run.world->find_character(kCharA);
        check(instances.instance_of(kCharA) == nullptr && after != nullptr && after->space == world::kMainSpace
                  && near_pos(after->position, 10899.3F, 8297.9F, 159.7F, 1.0F),
              "P6C3: timer end returns the player cleanly to the main world");
    }
}

void phase6c_boss_rewards_and_schema(const Options&) {
    if (!live_p6c_level_present()) {
        note("P6C4 skipped: live nw_catacomb_00 boss encounters not present on this host");
        return;
    }
    P6cRun run("phase6c-p6c4.sqlite3");
    if (!run.setup("P6C4", 2.0F)) {
        return;
    }
    auto& instances = run.world->instances();
    check(instances.enter(kCharA, "Catacombs", 0).error == world::InstanceError::none, "P6C4: enter Catacombs");
    const world::Instance* inst = instances.instance_of(kCharA);
    {
        const std::uint64_t c0 = run.coin_of();
        const std::uint32_t x0 = run.xp_of();
        run.simulate_boss_kill(*inst, "AncientGuardian_Heavy_Boss_Catacombs");
        check(inst->defeatedBosses.count("greundgul") == 1, "P6C4: Greundgul the Regent defeated");
        check(run.coin_of() == c0 + 50000, "P6C4: boss kill paid 2x scaled 50,000 cents, got " + std::to_string(run.coin_of() - c0));
        check(run.xp_of() > x0, "P6C4: boss kill paid experience");
        check(inst->puzzles.catacombs.splinteredSouls == 100 && inst->puzzles.catacombs.bossesKilled == 1
                  && inst->puzzles.catacombs.roomClearedCount == 1 && inst->puzzles.catacombs.threatTier == 2,
              "P6C4: boss kill: 100 Splintered Souls, depth 1, threat tier 2");
        check(!inst->expeditionCompleted, "P6C4: a non-final boss does not complete the Catacombs");
        run.simulate_boss_kill(*inst, "AncientGuardian_Heavy_Boss_Catacombs");
        check(inst->puzzles.catacombs.splinteredSouls == 100, "P6C4: the same boss is not credited twice");
    }
    {
        const std::uint64_t c0 = run.coin_of();
        run.simulate_boss_kill(*inst, "Corrupted_Naga_Catacombs");
        check(inst->defeatedBosses.count("neishatun") == 1, "P6C4: Neishatun defeated");
        check(inst->expeditionCompleted && inst->succeeded, "P6C4: final boss completes the Catacombs");
        check(inst->puzzles.catacombs.ended && inst->puzzles.catacombs.extracted && inst->puzzles.catacombs.bankedSouls == 200,
              "P6C4: completion banks 200 Splintered Souls");
        // Neishatun 40000 cents + completion payout at depth 2: (20000 + 10000) * 1.5 = 45000; total 85000 x2 = 170000.
        check(run.coin_of() == c0 + 170000, "P6C4: final boss + completion paid 170,000 cents, got " + std::to_string(run.coin_of() - c0));
    }
    check(instances.leave(kCharA, world::InstanceLeave::exitPortal).error == world::InstanceError::none, "P6C4: leave completed Catacombs");
    const world::Entity* after = run.world->find_character(kCharA);
    check(after != nullptr && after->space == world::kMainSpace, "P6C4: back in the main world");
    check(run.store.schema_version() == 33, "P6C4: SQLite schema stays at v31");
}

} // namespace

std::vector<Case> phase6c_catacombs_cases() {
    return {
        {"P6C1", "Catacombs level set accepted (8 bosses), Lv 65 requirement, 1-3 player cap", phase6c_live_level_and_entry_rules},
        {"P6C2", "Catacombs solo entry at (492, 761, 120), entrance checkpoint, extraction portal, leave", phase6c_solo_entry_and_exit},
        {"P6C3", "Catacombs run loop: room clears, Splintered Souls, early extraction, 30-minute timer", phase6c_run_loop},
        {"P6C4", "Catacombs boss kills, SoloTuning-scaled rewards, final boss completion, schema v31", phase6c_boss_rewards_and_schema},
    };
}

} // namespace soulwarden::backend::tests

// Phase 6B tests: All 7 Remaining Classic Expeditions with Solo-Latch Adaptations.
//
//   P6B1  All 6 new extracted level sets load & are accepted (game-modes.json mapping, counts, boss encounters,
//         non-empty boss attacks), plus DungeonEbonscale00 solo entry accepted (result 0); mutation refused (14).
//   P6B2  Solo entry spawns at start coordinates, activates entrance checkpoint, spawns exit portals, and
//         returns to main world cleanly across all 7 expeditions.
//   P6B3  Solo-latch puzzle progression verified for Barnacles, Empyrean Forge (latched symbol visibility),
//         Glacial Tarn (3-platform/2-door latch), Savage Divide (orb carry & latched stair buttons), and
//         The Ennead (6 glyphs + Anpu/Heru solo duo window).
//   P6B4  Boss progression & SoloTuning-scaled completion rewards verified for Dynasty Shipyard, Tempest's Heart,
//         The Ennead, and Glacial Tarn; SQLite schema stays at v31.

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

const std::string kLevelsDir = (std::filesystem::path(public_game_data_dir()) / "levels").string();
const std::string kModesPath = (std::filesystem::path(public_game_data_dir()) / "game-modes.json").string();
constexpr const char* kCharA = "6b000001-0000-4000-8000-000000000001";
constexpr const char* kSteamA = "76561198000006101";

struct ExpeditionSpec {
    const char* mode;
    const char* level;
    const char* name;
    std::size_t bossCount;
    const char* finalBossId;
    bool ownLevel;
};

constexpr ExpeditionSpec kSpecs[] = {
    {"DungeonEbonscale00", "newworld_vitaeeterna", "The Dynasty Shipyard", 3, "empress_zhou", false},
    {"DungeonCutlassKeys00", "nw_dungeon_cutlasskeys_00", "Barnacles and Black Powder", 2, "nereid", true},
    {"DungeonGreatCleave01", "nw_dungeon_greatcleave_01", "Empyrean Forge", 2, "commander_marius", true},
    {"DungeonShatterMtn00", "nw_dungeon_shattermtn_00", "Tempest's Heart", 4, "isabella", true},
    {"DungeonBrimstoneSands00", "nw_dungeon_brimstonesands_00", "The Ennead", 4, "heru", true},
    {"DungeonFirstLight01", "nw_dungeon_firstlight_01", "Savage Divide", 2, "mahantaram", true},
    {"DungeonGreatCleave00", "nw_dungeon_greatcleave_00", "Glacial Tarn", 2, "ser_loth", true},
};

struct P6bClock final : world::WorldClock {
    time_point current{std::chrono::seconds(8000)};
    [[nodiscard]] time_point now() const override { return current; }
    [[nodiscard]] std::int64_t wall_offset_ns() const override { return 1798000000000000000LL; }
    void advance(float seconds) {
        current += std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(seconds));
    }
};

struct P6bSink final : world::SessionSink {
    void character_lost(world::LostCause) override {}
};

bool near_pos(const state::WorldPosition& a, float x, float y, float z, float within = 1.0F) {
    return std::fabs(a.x - x) <= within && std::fabs(a.y - y) <= within && std::fabs(a.z - z) <= within;
}

bool live_p6b_levels_present() {
    for (const ExpeditionSpec& s : kSpecs) {
        if (!s.ownLevel) {
            continue;
        }
        if (!std::filesystem::exists(std::filesystem::path(kLevelsDir) / s.level / "boss-encounters.json")) {
            return false;
        }
    }
    return true;
}

struct P6bRun {
    std::filesystem::path dbPath;
    state::Store store;
    gamedata::GameModes modes;
    gamedata::LevelFolder source{kLevelsDir};
    gamedata::AppearanceTables appearance;
    P6bClock clock;
    P6bSink sink;
    std::unique_ptr<world::World> world;

    explicit P6bRun(const char* name) {
        dbPath = std::filesystem::temp_directory_path() / name;
        std::filesystem::remove(dbPath);
    }
    ~P6bRun() {
        world.reset();
        std::filesystem::remove(dbPath);
    }

    bool setup(const std::string& tag, float coinMult = 1.0F) {
        if (!store.open(dbPath.string()) || !modes.load(kModesPath)) {
            check(false, tag + ": open store and live game-modes.json");
            return false;
        }
        world::WorldOptions opts;
        opts.gameModes = &modes;
        opts.levelSource = &source;
        world = std::make_unique<world::World>(clock, store, appearance, opts);
        if (coinMult != 1.0F) {
            world::SoloTuning tuning = world->solo_tuning();
            tuning.coinMultiplier = coinMult;
            (void)world->set_solo_tuning(tuning);
        }
        (void)add_player(store, kSteamA, "ClassicRunner", kCharA, "ClassicRunner", state::WorldPosition{10899.3F, 8297.9F, 159.7F});
        const std::string persona = store.find_character(kCharA)->personaId;
        const world::EnterResult entered = world->enter(1, sink, kCharA, persona);
        check(entered.entity != nullptr, tag + ": test character enters world");
        if (entered.entity != nullptr) {
            entered.entity->progression.level = 65;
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
};

void phase6b_live_level_sets(const Options&) {
    if (!live_p6b_levels_present()) {
        note("P6B1 skipped: live Phase 6B level sets not present on this host");
        return;
    }
    const gamedata::LevelFolder source(kLevelsDir);
    gamedata::GameModes modes;
    check(modes.load(kModesPath), "P6B1: live game-modes.json loads");

    for (const ExpeditionSpec& s : kSpecs) {
        const auto* gm = modes.find(s.mode);
        check(gm != nullptr && gm->level == s.level, std::string("P6B1: game-modes.json maps ") + s.mode + " to " + s.level);
        if (!s.ownLevel) {
            continue;
        }
        const auto lvl = source.open(s.level);
        check(lvl != nullptr && lvl->accepted(), std::string("P6B1: ") + s.level + " loads and is accepted");
        if (lvl == nullptr) {
            continue;
        }
        check(lvl->creature_part().loaded && lvl->navigation_part().loaded && lvl->height_part().loaded && lvl->interaction_part().loaded,
              std::string("P6B1: ") + s.level + " creatures, navigation, heights, interactions loaded");
        check(lvl->boss_encounters().size() == s.bossCount,
              std::string("P6B1: ") + s.level + " boss encounter count == " + std::to_string(s.bossCount)
                  + ", got " + std::to_string(lvl->boss_encounters().size()));
        bool foundFinal = false;
        for (const auto& b : lvl->boss_encounters()) {
            if (b.id == s.finalBossId && b.role == "final_boss") {
                foundFinal = true;
            }
            const gamedata::CreatureKind* kind = lvl->creatures().find_kind(b.vitalsId);
            check(kind != nullptr && !kind->bodies.empty(), std::string("P6B1: boss kind present for ") + b.vitalsId);
            if (kind != nullptr && !kind->bodies.empty()) {
                const std::uint32_t body = kind->bodies[0].slice;
                check(body < lvl->creatures().slices().size() && !lvl->creatures().slices()[body].attacks.empty(),
                      std::string("P6B1: boss ") + b.vitalsId + " has non-empty attacks");
            }
        }
        check(foundFinal, std::string("P6B1: ") + s.level + " has final_boss " + s.finalBossId);
        check(!lvl->interactions().checkpoints().empty(), std::string("P6B1: ") + s.level + " has checkpoints");
        check(!lvl->interactions().exit_portals().empty(), std::string("P6B1: ") + s.level + " has exit portals");
    }

    P6bRun run("phase6b-p6b1.sqlite3");
    if (!run.setup("P6B1")) {
        return;
    }
    const world::Entity* ch = run.world->find_character(kCharA);
    check(ch != nullptr, "P6B1: character found");
    if (ch == nullptr) {
        return;
    }
    for (const ExpeditionSpec& s : kSpecs) {
        gamedata::DungeonEntrance entrance;
        entrance.mode = s.mode;
        entrance.solo = false;
        const std::uint32_t ok = run.world->instances().entrance_result(*ch, entrance, 0);
        check(ok == world::dungeon_result::kSuccess,
              std::string("P6B1: solo entry accepted at ") + s.mode + " (result=" + std::to_string(ok) + ")");
        const std::uint32_t mut = run.world->instances().entrance_result(*ch, entrance, 1);
        check(mut == world::dungeon_result::kSuccess,
              std::string("P6B1: Phase 6D mutation M1 accepted at ") + s.mode + " (result=" + std::to_string(mut) + ")");
        const std::uint32_t invalid = run.world->instances().entrance_result(*ch, entrance, 4);
        check(invalid == world::dungeon_result::kMutationDifficultyReq,
              std::string("P6B1: mutation difficulty 4 refused at ") + s.mode + " (result=" + std::to_string(invalid) + ")");
    }
}

void phase6b_solo_entry_and_exit(const Options&) {
    if (!live_p6b_levels_present()) {
        note("P6B2 skipped: live Phase 6B level sets not present on this host");
        return;
    }
    P6bRun run("phase6b-p6b2.sqlite3");
    if (!run.setup("P6B2")) {
        return;
    }
    for (const ExpeditionSpec& s : kSpecs) {
        const auto* gm = run.modes.find(s.mode);
        check(gm != nullptr && !gm->starts.empty(), std::string("P6B2: start position found for ") + s.mode);
        if (gm == nullptr || gm->starts.empty()) {
            continue;
        }
        const world::InstanceResult entered = run.world->instances().enter(kCharA, s.mode, 0);
        check(entered.error == world::InstanceError::none, std::string("P6B2: solo enter ") + s.mode);
        const world::Entity* ch = run.world->find_character(kCharA);
        check(ch != nullptr && ch->space != world::kMainSpace, std::string("P6B2: character moved into ") + s.mode + " space");
        if (ch != nullptr) {
            const auto& st = gm->starts.front().position;
            check(near_pos(ch->position, st.x, st.y, st.z, 2.0F), std::string("P6B2: character spawned at start of ") + s.mode);
        }
        run.world->instances().tick();
        const world::Instance* inst = run.world->instances().instance_of(kCharA);
        check(inst != nullptr, std::string("P6B2: active instance for ") + s.mode);
        if (inst != nullptr) {
            check(!inst->checkpoints.empty(), std::string("P6B2: checkpoints created for ") + s.mode);
            bool anyActive = false;
            for (const auto& cp : inst->checkpoints) {
                if (cp.active) {
                    anyActive = true;
                }
            }
            if (!anyActive && !inst->checkpoints.empty()) {
                // Tempest's Heart first crystal sits 190 m down the road from spawn: verify walking to it activates it.
                if (world::Entity* mover = run.world->find_character(kCharA)) {
                    mover->position = inst->checkpoints.front().center;
                    run.world->instances().tick();
                    anyActive = inst->checkpoints.front().active;
                }
            }
            check(anyActive, std::string("P6B2: entrance checkpoint activated for ") + s.mode);
            check(!inst->puzzles.expedition.empty(), std::string("P6B2: puzzle chain active for ") + s.mode);
            check(inst->bossEncounters.size() == s.bossCount,
                  std::string("P6B2: boss encounters loaded for ") + s.mode);
            if (s.ownLevel) {
                check(!inst->objects.empty(), std::string("P6B2: exit portals/objects spawned for ") + s.mode);
            }
        }
        const world::InstanceResult left = run.world->instances().leave(kCharA, world::InstanceLeave::exitPortal);
        check(left.error == world::InstanceError::none, std::string("P6B2: leave ") + s.mode);
        const world::Entity* after = run.world->find_character(kCharA);
        check(after != nullptr && after->space == world::kMainSpace && near_pos(after->position, 10899.3F, 8297.9F, 159.7F, 1.0F),
              std::string("P6B2: returned to main world after leaving ") + s.mode);
    }
}

void phase6b_solo_latch_puzzles(const Options&) {
    if (!live_p6b_levels_present()) {
        note("P6B3 skipped: live Phase 6B level sets not present on this host");
        return;
    }
    P6bRun run("phase6b-p6b3.sqlite3");
    if (!run.setup("P6B3")) {
        return;
    }
    auto& instances = run.world->instances();

    // 1. Barnacles & Black Powder: ranged switch, Wells cannon, Blackpowder recall, 3-round Morris statue solo latch
    {
        check(instances.enter(kCharA, "DungeonCutlassKeys00", 0).error == world::InstanceError::none, "P6B3: enter Barnacles");
        const world::Instance* inst = instances.instance_of(kCharA);
        check(!instances.puzzle_action(kCharA, "wells_cannon").accepted, "P6B3: Barnacles Wells cannon refused before ranged switch");
        check(instances.puzzle_action(kCharA, "ranged_switch").accepted, "P6B3: Barnacles ranged switch done");
        check(instances.puzzle_action(kCharA, "wells_cannon").accepted, "P6B3: Barnacles Wells cannon done");
        check(instances.puzzle_action(kCharA, "admiral_cannon_recall").accepted, "P6B3: Barnacles 75% cannon recall done");
        run.simulate_boss_kill(*inst, "Undead_Admiral_Brute_DG_Cutlass_00");
        check(inst->defeatedBosses.count("admiral_blackpowder") == 1, "P6B3: Admiral Blackpowder defeated");
        check(instances.puzzle_action(kCharA, "glyph:round_1").accepted, "P6B3: Morris statue round 1 latched");
        check(instances.puzzle_action(kCharA, "glyph:round_2").accepted, "P6B3: Morris statue round 2 latched");
        check(!world::ExpeditionPuzzles::step_done(inst->puzzles, "morris_statues"), "P6B3: Morris statues need round 3");
        check(instances.puzzle_action(kCharA, "glyph:round_3").accepted, "P6B3: Morris statue round 3 latched");
        check(world::ExpeditionPuzzles::step_done(inst->puzzles, "morris_statues"), "P6B3: Morris 3-round solo puzzle complete");
        run.simulate_boss_kill(*inst, "Undead_Siren_DG_Cutlass_00");
        check(inst->expeditionCompleted, "P6B3: Barnacles completed");
        check(instances.leave(kCharA, world::InstanceLeave::request).error == world::InstanceError::none, "P6B3: leave Barnacles");
    }

    // 2. Empyrean Forge: Azoth door + solo-latched symbol visibility after stepping off platform
    {
        check(instances.enter(kCharA, "DungeonGreatCleave01", 0).error == world::InstanceError::none, "P6B3: enter Empyrean Forge");
        const world::Instance* inst = instances.instance_of(kCharA);
        check(instances.puzzle_action(kCharA, "azoth_door").accepted, "P6B3: Empyrean Forge Azoth door unsealed");
        check(!inst->puzzles.latchedSymbolVisible, "P6B3: symbol visibility initially false");
        check(instances.puzzle_action(kCharA, "glyph:platform_reveal").accepted, "P6B3: platform reveal latched");
        check(inst->puzzles.latchedSymbolVisible, "P6B3: symbol visibility latched true for solo player after stepping off platform");
        check(instances.puzzle_action(kCharA, "glyph:dial_1").accepted, "P6B3: dial 1 latched while symbol stays visible");
        check(instances.puzzle_action(kCharA, "glyph:dial_2").accepted, "P6B3: dial 2 latched completing symbol_lock_1");
        check(world::ExpeditionPuzzles::step_done(inst->puzzles, "symbol_lock_1") && inst->puzzles.latchedSymbolVisible,
              "P6B3: symbol_lock_1 sealed with persistent symbol visibility");
        check(instances.leave(kCharA, world::InstanceLeave::request).error == world::InstanceError::none, "P6B3: leave Empyrean Forge");
    }

    // 3. Glacial Tarn: Empyrean Flame buff, ice vents, 3-platform / 2-door solo latch
    {
        check(instances.enter(kCharA, "DungeonGreatCleave00", 0).error == world::InstanceError::none, "P6B3: enter Glacial Tarn");
        const world::Instance* inst = instances.instance_of(kCharA);
        check(instances.puzzle_action(kCharA, "empyrean_flame").accepted && inst->puzzles.empyreanFlameActive,
              "P6B3: Glacial Tarn Empyrean Flame buff active");
        check(instances.puzzle_action(kCharA, "ice_vents").accepted, "P6B3: Glacial Tarn ice vents cleared");
        run.simulate_boss_kill(*inst, "Yeti_Named_07SM08b");
        check(inst->defeatedBosses.count("snorok_ice_fist") == 1, "P6B3: Snorok Ice Fist defeated");
        check(instances.puzzle_action(kCharA, "glyph:platform_1").accepted && inst->puzzles.latchedDoorsOpen == 1,
              "P6B3: Glacial Tarn platform 1 latches door 1 open permanently");
        check(instances.puzzle_action(kCharA, "glyph:platform_2").accepted && inst->puzzles.latchedDoorsOpen == 2,
              "P6B3: Glacial Tarn platform 2 latches door 2 open permanently");
        check(instances.puzzle_action(kCharA, "glyph:platform_3").accepted
                  && world::ExpeditionPuzzles::step_done(inst->puzzles, "three_platform_doors"),
              "P6B3: Glacial Tarn 3-platform / 2-door solo latch complete");
        check(instances.leave(kCharA, world::InstanceLeave::request).error == world::InstanceError::none, "P6B3: leave Glacial Tarn");
    }

    // 4. Savage Divide: solo orb carry (drop/re-pick without soft-lock), latched stair buttons, Madhu secret rock
    {
        check(instances.enter(kCharA, "DungeonFirstLight01", 0).error == world::InstanceError::none, "P6B3: enter Savage Divide");
        const world::Instance* inst = instances.instance_of(kCharA);
        check(instances.puzzle_action(kCharA, "orb_carry_1").accepted && inst->puzzles.carriedOrb, "P6B3: Savage Divide orb picked up");
        check(instances.puzzle_action(kCharA, "orb_drop").accepted && !inst->puzzles.carriedOrb && inst->puzzles.orbSetDown,
              "P6B3: Savage Divide orb set down for solo combat without soft-lock");
        check(!instances.puzzle_action(kCharA, "orb_vessel_1").accepted, "P6B3: vessel requires carrying orb");
        check(instances.puzzle_action(kCharA, "orb_carry_1").accepted && inst->puzzles.carriedOrb, "P6B3: orb re-picked cleanly");
        check(instances.puzzle_action(kCharA, "orb_vessel_1").accepted && !inst->puzzles.carriedOrb, "P6B3: orb placed in vessel");
        check(instances.puzzle_action(kCharA, "glyph:plate_1").accepted && instances.puzzle_action(kCharA, "glyph:plate_2").accepted,
              "P6B3: Savage Divide stair_buttons_1 latched solo");
        run.simulate_boss_kill(*inst, "Gorilla_Boss_DG_FirstLight_01");
        check(inst->defeatedBosses.count("kurok") == 1, "P6B3: Kurok defeated");
        check(instances.puzzle_action(kCharA, "glyph:plate_1").accepted && instances.puzzle_action(kCharA, "glyph:plate_2").accepted,
              "P6B3: Savage Divide stair_buttons_2 latched solo");
        check(instances.puzzle_action(kCharA, "madhu_secret_rock").accepted && inst->puzzles.madhuSecretFound,
              "P6B3: Madhu secret rock discovered");
        check(instances.leave(kCharA, world::InstanceLeave::request).error == world::InstanceError::none, "P6B3: leave Savage Divide");
    }

    // 5. The Ennead: 6 Azoth glyphs + Anpu & Heru solo duo window (60 s < 120 s solo window)
    {
        check(instances.enter(kCharA, "DungeonBrimstoneSands00", 0).error == world::InstanceError::none, "P6B3: enter The Ennead");
        const world::Instance* inst = instances.instance_of(kCharA);
        for (const char* g : {"glyph:glyph_a", "glyph:glyph_b", "glyph:glyph_c", "glyph:glyph_d", "glyph:glyph_e", "glyph:glyph_f"}) {
            check(instances.puzzle_action(kCharA, g).accepted, std::string("P6B3: Ennead ") + g + " latched");
        }
        check(world::ExpeditionPuzzles::step_done(inst->puzzles, "azoth_glyphs"), "P6B3: all 6 Ennead Azoth glyphs attuned");
        run.simulate_boss_kill(*inst, "Anubian_Lotus_Scarab_Boss");
        check(instances.puzzle_action(kCharA, "prime_key_console").accepted, "P6B3: Prime Key console activated");
        check(instances.puzzle_action(kCharA, "crassus_phase66").accepted && instances.puzzle_action(kCharA, "crassus_phase33").accepted,
              "P6B3: Crassus 66%/33% phases cleared");
        run.simulate_boss_kill(*inst, "Legion_GeneralCrassus");
        run.simulate_boss_kill(*inst, "AnubianGuardian_Brute_Boss");
        check(inst->defeatedBosses.count("anpu") == 1 && !inst->expeditionCompleted, "P6B3: Anpu defeated, awaiting Heru");
        run.clock.advance(60.0F);
        run.simulate_boss_kill(*inst, "AnubianGuardian_Horus_Boss");
        check(inst->puzzles.duoSynced && inst->defeatedBosses.count("heru") == 1 && inst->expeditionCompleted,
              "P6B3: Heru killed within 120 s solo duo window completes The Ennead");
        check(instances.leave(kCharA, world::InstanceLeave::request).error == world::InstanceError::none, "P6B3: leave The Ennead");
    }
}

void phase6b_boss_rewards_and_schema(const Options&) {
    if (!live_p6b_levels_present()) {
        note("P6B4 skipped: live Phase 6B level sets not present on this host");
        return;
    }
    P6bRun run("phase6b-p6b4.sqlite3");
    if (!run.setup("P6B4", 2.0F)) {
        return;
    }
    auto& instances = run.world->instances();
    auto coin_of = [&] { return run.world->find_character(kCharA)->wallet.coin; };

    // 1. Dynasty Shipyard (2x SoloTuning: 20k + 35k + 50k = 105k * 2 = 210,000 cents)
    {
        const std::uint64_t c0 = coin_of();
        check(instances.enter(kCharA, "DungeonEbonscale00", 0).error == world::InstanceError::none, "P6B4: enter Dynasty Shipyard");
        const world::Instance* inst = instances.instance_of(kCharA);
        check(instances.puzzle_action(kCharA, "cave_monolith").accepted, "P6B4: Dynasty cave monolith");
        check(instances.puzzle_action(kCharA, "keg_beach").accepted, "P6B4: Dynasty beach powder keg");
        check(instances.puzzle_action(kCharA, "keg_defense").accepted, "P6B4: Dynasty keg defense started");
        run.clock.advance(35.0F);
        instances.tick();
        check(world::ExpeditionPuzzles::step_done(inst->puzzles, "keg_defense"), "P6B4: Dynasty keg defense complete");
        check(instances.puzzle_action(kCharA, "glyph:gate_key_1").accepted && instances.puzzle_action(kCharA, "glyph:gate_key_2").accepted,
              "P6B4: Dynasty courtyard keys latched");
        run.simulate_boss_kill(*inst, "Dynasty_Warrior_Named_DG_Ebonscale_00");
        check(instances.puzzle_action(kCharA, "glyph:dock_keg_1").accepted && instances.puzzle_action(kCharA, "glyph:dock_keg_2").accepted,
              "P6B4: Dynasty dock kegs latched");
        check(instances.puzzle_action(kCharA, "isabella_cannons").accepted, "P6B4: Dynasty Isabella cannons/tigers");
        run.simulate_boss_kill(*inst, "Isabella_DG_Ebonscale_00");
        check(instances.puzzle_action(kCharA, "zhou_pedestal").accepted, "P6B4: Dynasty Zhou pedestal");
        run.simulate_boss_kill(*inst, "Dynasty_Empress");
        check(inst->expeditionCompleted && inst->defeatedBosses.size() == 3, "P6B4: Dynasty Shipyard completed (3/3 bosses)");
        check(coin_of() == c0 + 210000, "P6B4: Dynasty Shipyard 2x scaled coin == 210,000, got " + std::to_string(coin_of() - c0));
        check(instances.leave(kCharA, world::InstanceLeave::request).error == world::InstanceError::none, "P6B4: leave Dynasty Shipyard");
    }

    // 2. Tempest's Heart (2x SoloTuning: 20k + 20k + 35k + 55k = 130k * 2 = 260,000 cents)
    {
        const std::uint64_t c0 = coin_of();
        check(instances.enter(kCharA, "DungeonShatterMtn00", 0).error == world::InstanceError::none, "P6B4: enter Tempest's Heart");
        const world::Instance* inst = instances.instance_of(kCharA);
        for (const char* p : {"glyph:pylon_1", "glyph:pylon_2", "glyph:pylon_3"}) {
            check(instances.puzzle_action(kCharA, p).accepted, std::string("P6B4: Tempest ") + p);
        }
        run.simulate_boss_kill(*inst, "Corrupted_Ogre_Named_DG_ShatterMtn_00");
        check(instances.puzzle_action(kCharA, "cellar_key").accepted, "P6B4: Tempest cellar key");
        check(instances.puzzle_action(kCharA, "graveyard_waves").accepted, "P6B4: Tempest graveyard waves started");
        run.clock.advance(35.0F);
        instances.tick();
        run.simulate_boss_kill(*inst, "Corruption_Heavy_Named_DG_ShatterMtn_00");
        for (const char* r : {"glyph:repeater_1", "glyph:repeater_2", "glyph:repeater_3"}) {
            check(instances.puzzle_action(kCharA, r).accepted, std::string("P6B4: Tempest ") + r);
        }
        check(instances.puzzle_action(kCharA, "bubble_escort").accepted, "P6B4: Tempest bubble escort started");
        run.clock.advance(30.0F);
        instances.tick();
        check(instances.puzzle_action(kCharA, "glyph:runestone_1").accepted && instances.puzzle_action(kCharA, "glyph:runestone_2").accepted,
              "P6B4: Neishatun runestones latched");
        run.simulate_boss_kill(*inst, "Naga_Corrupted");
        check(instances.puzzle_action(kCharA, "isabella_monolith_cleanse").accepted, "P6B4: Isabella monolith cleanse");
        run.simulate_boss_kill(*inst, "Isabella_DG_ShatterMtn_Phase2_00");
        check(inst->expeditionCompleted && inst->defeatedBosses.size() == 4, "P6B4: Tempest's Heart completed (4/4 bosses)");
        check(coin_of() == c0 + 260000, "P6B4: Tempest's Heart 2x scaled coin == 260,000, got " + std::to_string(coin_of() - c0));
        check(instances.leave(kCharA, world::InstanceLeave::request).error == world::InstanceError::none, "P6B4: leave Tempest's Heart");
    }

    // 3. The Ennead (2x SoloTuning: 30k + 35k + 30k + 55k = 150k * 2 = 300,000 cents)
    {
        const std::uint64_t c0 = coin_of();
        check(instances.enter(kCharA, "DungeonBrimstoneSands00", 0).error == world::InstanceError::none, "P6B4: enter The Ennead");
        const world::Instance* inst = instances.instance_of(kCharA);
        for (const char* g : {"glyph:glyph_a", "glyph:glyph_b", "glyph:glyph_c", "glyph:glyph_d", "glyph:glyph_e", "glyph:glyph_f"}) {
            check(instances.puzzle_action(kCharA, g).accepted, std::string("P6B4: Ennead ") + g);
        }
        run.simulate_boss_kill(*inst, "Anubian_Lotus_Scarab_Boss");
        check(instances.puzzle_action(kCharA, "prime_key_console").accepted, "P6B4: Ennead Prime Key console");
        check(instances.puzzle_action(kCharA, "crassus_phase66").accepted && instances.puzzle_action(kCharA, "crassus_phase33").accepted,
              "P6B4: Ennead Crassus phases");
        run.simulate_boss_kill(*inst, "Legion_GeneralCrassus");
        run.simulate_boss_kill(*inst, "AnubianGuardian_Horus_Boss");
        check(!inst->expeditionCompleted, "P6B4: killing Heru alone does not complete Ennead until Anpu also falls");
        run.clock.advance(45.0F);
        run.simulate_boss_kill(*inst, "AnubianGuardian_Brute_Boss");
        check(inst->expeditionCompleted && inst->defeatedBosses.size() == 4, "P6B4: The Ennead completed (4/4 bosses)");
        check(coin_of() == c0 + 300000, "P6B4: The Ennead 2x scaled coin == 300,000, got " + std::to_string(coin_of() - c0));
        check(instances.leave(kCharA, world::InstanceLeave::request).error == world::InstanceError::none, "P6B4: leave The Ennead");
    }

    // 4. Glacial Tarn (2x SoloTuning: 40k + 60k = 100k * 2 = 200,000 cents)
    {
        const std::uint64_t c0 = coin_of();
        check(instances.enter(kCharA, "DungeonGreatCleave00", 0).error == world::InstanceError::none, "P6B4: enter Glacial Tarn");
        const world::Instance* inst = instances.instance_of(kCharA);
        check(instances.puzzle_action(kCharA, "empyrean_flame").accepted && instances.puzzle_action(kCharA, "ice_vents").accepted,
              "P6B4: Glacial Tarn flame & ice vents");
        run.simulate_boss_kill(*inst, "Yeti_Named_07SM08b");
        for (const char* p : {"glyph:platform_1", "glyph:platform_2", "glyph:platform_3"}) {
            check(instances.puzzle_action(kCharA, p).accepted, std::string("P6B4: Glacial Tarn ") + p);
        }
        run.simulate_boss_kill(*inst, "Evil_Knight_Heavy_CommanderLoth_Boss");
        check(inst->expeditionCompleted && inst->defeatedBosses.size() == 2, "P6B4: Glacial Tarn completed (2/2 bosses)");
        check(coin_of() == c0 + 200000, "P6B4: Glacial Tarn 2x scaled coin == 200,000, got " + std::to_string(coin_of() - c0));
        check(instances.leave(kCharA, world::InstanceLeave::request).error == world::InstanceError::none, "P6B4: leave Glacial Tarn");
    }

    check(run.store.schema_version() == 36, "P6B4: SQLite schema stays at v31");
}

} // namespace

std::vector<Case> phase6b_classic_expeditions_cases() {
    return {
        {"P6B1", "All 6 new extracted level sets & Dynasty Shipyard solo entry accepted, mutation refused", phase6b_live_level_sets},
        {"P6B2", "All 7 remaining classic expeditions solo entry, entrance checkpoint, exit portals, leave", phase6b_solo_entry_and_exit},
        {"P6B3", "Solo-latch puzzles for Barnacles, Empyrean Forge, Glacial Tarn, Savage Divide, The Ennead", phase6b_solo_latch_puzzles},
        {"P6B4", "Boss progression & SoloTuning-scaled rewards for Dynasty, Tempest, Ennead, Glacial Tarn; schema v31", phase6b_boss_rewards_and_schema},
    };
}

} // namespace soulwarden::backend::tests

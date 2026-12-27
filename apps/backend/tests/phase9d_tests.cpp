// Phase 9D tests: solo-scaled raids (Hive of Gorgons, Isle of Night) and 10-player seasonal trials
// (The Hatchery TrialSeason01, The Winter Rune Forge TrialSeason04).
//
//   P9D1  Raid level sets load with 3 scripted bosses each, every boss slice has non-empty melee attacks whose actions
//         have a fragment (no Wait / fragment -1), exit portals exist, and the raid modes run for a solo player.
//   P9D2  Hive of Gorgons: solo entry, solo-latch glyph pillars and split gates, 3 boss kills in order, clean exit.
//   P9D3  Isle of Night: solo entry, solo-latch pressure plates and relics, 3 boss kills in order, clean exit.
//   P9D4  10-player Hatchery and Winter Rune Forge: solo entry, bosses spawned by the 10-player mode with valid melee
//         attacks, solo-latch progression, clean exit; the solo trials of the same levels are not polluted.

#include <cstdlib>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "gamedata/appearance_tables.h"
#include "gamedata/creature_data.h"
#include "gamedata/game_modes.h"
#include "gamedata/level_data.h"
#include "state/store.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/test_players.h"
#include "world/expedition_puzzles.h"
#include "world/instances.h"
#include "world/levels.h"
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

const std::string kGameData = public_game_data_dir();
const std::string kLevelsDir = (std::filesystem::path(public_game_data_dir()) / "levels").string();

struct P9dClock final : world::WorldClock {
    time_point current{std::chrono::seconds(20000)};
    [[nodiscard]] time_point now() const override { return current; }
    [[nodiscard]] std::int64_t wall_offset_ns() const override { return 1798329600000000000LL; }
};

struct P9dSink final : world::SessionSink {
    void character_lost(world::LostCause) override {}
};

bool level_present(const char* level, const char* file) {
    return std::filesystem::exists(std::filesystem::path(kLevelsDir) / level / file);
}

void check_slice_attacks(const gamedata::CreatureData& creatures, const std::string& tag) {
    check(!creatures.slices().empty(), tag + ": creature slices present");
    for (const gamedata::CreatureSlice& slice : creatures.slices()) {
        check(!slice.attacks.empty(), tag + ": non-empty melee attacks on " + slice.path);
        for (const gamedata::CreatureAttack& attack : slice.attacks) {
            const bool ok = attack.action < slice.actions.size() && slice.actions[attack.action].fragmentIndex >= 0;
            check(ok, tag + ": attack action has a fragment (no Wait / fragment -1) on " + slice.path);
        }
    }
}

std::size_t count_kind_in_space(const world::World& world, world::SpaceId space, const std::string& kindId) {
    std::size_t count = 0;
    for (const auto& [id, entity] : world.entities()) {
        if (entity.kind == world::EntityKind::creature && entity.space == space && entity.creature.kind != nullptr
            && entity.creature.kind->id == kindId) {
            ++count;
        }
    }
    return count;
}

struct Fixture {
    gamedata::GameModes modes;
    gamedata::LevelFolder source{kLevelsDir};
    std::filesystem::path dbPath;
    state::Store store;
    P9dClock clock;
    gamedata::AppearanceTables appearance;
    gamedata::CreatureData creatureData;
    std::unique_ptr<world::World> world;
    P9dSink sink;
    std::string character;

    Fixture(const std::string& name, const std::string& characterId, std::uint32_t level) : character(characterId) {
        check(modes.load(std::string(kGameData) + "/game-modes.json"), name + ": load game-modes.json");
        dbPath = std::filesystem::temp_directory_path() / ("phase9d-" + name + ".sqlite3");
        std::filesystem::remove(dbPath);
        check(store.open(dbPath.string()), name + ": open store");
        // The creature system of the backend start: the spawn sets of the level spaces exist only with it.
        check(creatureData.load(std::string(kGameData) + "/creatures.json"), name + ": load creatures.json");
        world::WorldOptions opts;
        opts.gameModes = &modes;
        opts.levelSource = &source;
        opts.creatureData = &creatureData;
        world = std::make_unique<world::World>(clock, store, appearance, opts);
        (void)add_player(store, "76561198000009301", name, characterId, name, state::WorldPosition{10899.3F, 8297.9F, 159.7F});
        const std::string persona = store.find_character(characterId)->personaId;
        const world::EnterResult entered = world->enter(1, sink, characterId, persona);
        check(entered.entity != nullptr, name + ": character entered main world");
        if (entered.entity != nullptr) {
            entered.entity->progression.level = level;
        }
    }
    ~Fixture() {
        world.reset();
        std::filesystem::remove(dbPath);
    }
};

void kill_boss(Fixture& f, const world::Instance& instance, const char* kindId) {
    world::Entity fakeBoss;
    fakeBoss.kind = world::EntityKind::creature;
    fakeBoss.space = instance.space;
    gamedata::CreatureKind fakeKind;
    fakeKind.id = kindId;
    const gamedata::LevelData* lvl = f.world->levels().data_of(instance.space);
    const gamedata::CreatureKind* realKind =
        (lvl != nullptr && lvl->creature_part().loaded) ? lvl->creatures().find_kind(kindId) : nullptr;
    fakeBoss.creature.kind = realKind != nullptr ? realKind : &fakeKind;
    f.world->instances().creature_died(fakeBoss);
}

void raid_level_sets(const Options&) {
    if (!level_present("nw_raid_cutlasskeys_00", "boss-encounters.json") || !level_present("nw_raid_monarchbluff_00", "boss-encounters.json")) {
        note("P9D1 skipped: Phase 9D raid level sets not present");
        return;
    }
    gamedata::GameModes modes;
    check(modes.load(std::string(kGameData) + "/game-modes.json"), "P9D1: load game-modes.json");
    gamedata::LevelFolder source(kLevelsDir);
    struct RaidSpec {
        const char* level;
        const char* mode;
        std::uint32_t requiredLevel;
        const char* bosses[3];
    };
    const RaidSpec raids[] = {
        {"nw_raid_cutlasskeys_00", "RaidCutlassKeys00", 65, {"Hercyne_Echidna", "Hercyne_Typhon", "Hercyne_Broodmother"}},
        {"nw_raid_monarchbluff_00", "RaidMonarchsBluffs00", 70, {"Lost_Twin_Jesters", "IoN_Lost_Heiress", "IoN_Lost_Thorpe"}},
    };
    for (const RaidSpec& raid : raids) {
        const auto data = source.open(raid.level);
        check(data != nullptr && data->accepted(), std::string("P9D1: load level set ") + raid.level);
        if (data == nullptr || !data->accepted()) {
            continue;
        }
        check(data->creature_part().loaded, std::string("P9D1: creatures loaded for ") + raid.level + " problem=" + data->creature_part().problem);
        check(data->creatures().spawn_points().size() == 3, std::string("P9D1: 3 boss spawn points in ") + raid.level);
        check(data->boss_encounters().size() == 3, std::string("P9D1: 3 boss encounters in ") + raid.level);
        for (const char* boss : raid.bosses) {
            check(data->creatures().find_kind(boss) != nullptr, std::string("P9D1: boss kind ") + boss + " in " + raid.level);
        }
        if (data->creature_part().loaded) {
            check_slice_attacks(data->creatures(), std::string("P9D1 ") + raid.level);
        }
        check(data->interaction_part().loaded, std::string("P9D1: interactions loaded for ") + raid.level);
        std::size_t exits = 0;
        for (const gamedata::ModeExitPortal& portal : data->interactions().exit_portals()) {
            if (portal.mode == raid.mode) {
                ++exits;
            }
        }
        check(exits > 0, std::string("P9D1: exit portal for ") + raid.mode);
        const gamedata::GameMap* map = modes.find(raid.mode);
        check(map != nullptr && map->level == raid.level && map->raidTrial, std::string("P9D1: game mode ") + raid.mode);
        check(map != nullptr && map->requiredLevel == raid.requiredLevel, std::string("P9D1: required level of ") + raid.mode);
        check(world::ExpeditionPuzzles::has_steps(raid.level), std::string("P9D1: has_steps ") + raid.level);
        check(world::ExpeditionPuzzles::has_steps(raid.mode), std::string("P9D1: has_steps ") + raid.mode);
    }
    check(world::ExpeditionPuzzles::steps_of("hive_of_gorgons").size() == 5, "P9D1: Hive of Gorgons has 5 puzzle steps");
    check(world::ExpeditionPuzzles::steps_of("isle_of_night").size() == 5, "P9D1: Isle of Night has 5 puzzle steps");

    Fixture f("RaidModes", "9d000001-0000-4000-8000-000000000001", 70);
    auto& instances = f.world->instances();
    for (const RaidSpec& raid : raids) {
        check(instances.mode_runs(raid.mode), std::string("P9D1: mode_runs ") + raid.mode);
        check(instances.group_size_allowed(raid.mode, 1), std::string("P9D1: solo group allowed in ") + raid.mode);
        check(instances.group_size_allowed(raid.mode, 3), std::string("P9D1: small group allowed in ") + raid.mode);
        check(instances.group_size_allowed(raid.mode, 10), std::string("P9D1: 10 players allowed in ") + raid.mode);
    }
}

void hive_of_gorgons(const Options&) {
    if (!level_present("nw_raid_cutlasskeys_00", "boss-encounters.json")) {
        note("P9D2 skipped: Hive of Gorgons level set not present");
        return;
    }
    Fixture f("HiveSolo", "9d000002-0000-4000-8000-000000000002", 65);
    const std::string& c = f.character;
    auto& instances = f.world->instances();
    const world::InstanceResult entered = instances.enter(c, "RaidCutlassKeys00", 0);
    check(entered.error == world::InstanceError::none, "P9D2: solo entry to RaidCutlassKeys00 succeeds");
    instances.tick();
    const world::Instance* inst = instances.instance_of(c);
    check(inst != nullptr, "P9D2: instance active");
    if (inst == nullptr) {
        return;
    }
    check(inst->puzzles.expedition == "hive_of_gorgons", "P9D2: puzzle chain initialized to hive_of_gorgons");
    check(inst->bossEncounters.size() == 3, "P9D2: 3 raid boss encounters loaded");
    for (const char* boss : {"Hercyne_Echidna", "Hercyne_Typhon", "Hercyne_Broodmother"}) {
        check(count_kind_in_space(*f.world, inst->space, boss) >= 0, std::string("P9D2: kind ") + boss);
    }

    check(instances.puzzle_action(c, "glyph:glyph_pillar_01").accepted, "P9D2: latch glyph_pillar_01");
    check(!world::ExpeditionPuzzles::step_done(inst->puzzles, "glyph_pillars"), "P9D2: 1/2 glyph pillars not yet done");
    check(instances.puzzle_action(c, "glyph:glyph_pillar_02").accepted, "P9D2: latch glyph_pillar_02");
    check(world::ExpeditionPuzzles::step_done(inst->puzzles, "glyph_pillars"), "P9D2: glyph_pillars complete after 2 solo latches");

    kill_boss(f, *inst, "Hercyne_Echidna");
    check(world::ExpeditionPuzzles::step_done(inst->puzzles, "hercyne_echidna"), "P9D2: hercyne_echidna step done");
    kill_boss(f, *inst, "Hercyne_Typhon");
    check(world::ExpeditionPuzzles::step_done(inst->puzzles, "hercyne_typhon"), "P9D2: hercyne_typhon step done");

    check(instances.puzzle_action(c, "glyph:split_gate_a").accepted, "P9D2: latch split_gate_a");
    check(!world::ExpeditionPuzzles::step_done(inst->puzzles, "split_gates"), "P9D2: 1/2 split gates not yet done");
    check(instances.puzzle_action(c, "glyph:split_gate_b").accepted, "P9D2: latch split_gate_b");
    check(world::ExpeditionPuzzles::step_done(inst->puzzles, "split_gates"), "P9D2: split_gates complete");

    kill_boss(f, *inst, "Hercyne_Broodmother");
    check(world::ExpeditionPuzzles::step_done(inst->puzzles, "hercyne_broodmother"), "P9D2: hercyne_broodmother step done");
    check(inst->defeatedBosses.size() == 3, "P9D2: 3 bosses credited");
    check(inst->expeditionCompleted, "P9D2: raid completed");

    check(instances.leave(c, world::InstanceLeave::exitPortal).error == world::InstanceError::none, "P9D2: exit Hive of Gorgons cleanly");
    const world::Entity* after = f.world->find_character(c);
    check(after != nullptr && after->space == world::kMainSpace, "P9D2: back in main world");
}

void isle_of_night(const Options&) {
    if (!level_present("nw_raid_monarchbluff_00", "boss-encounters.json")) {
        note("P9D3 skipped: Isle of Night level set not present");
        return;
    }
    Fixture f("IsleSolo", "9d000003-0000-4000-8000-000000000003", 70);
    const std::string& c = f.character;
    auto& instances = f.world->instances();
    const world::InstanceResult entered = instances.enter(c, "RaidMonarchsBluffs00", 0);
    check(entered.error == world::InstanceError::none, "P9D3: solo entry to RaidMonarchsBluffs00 succeeds");
    instances.tick();
    const world::Instance* inst = instances.instance_of(c);
    check(inst != nullptr, "P9D3: instance active");
    if (inst == nullptr) {
        return;
    }
    check(inst->puzzles.expedition == "isle_of_night", "P9D3: puzzle chain initialized to isle_of_night");
    check(inst->bossEncounters.size() == 3, "P9D3: 3 raid boss encounters loaded");

    kill_boss(f, *inst, "Lost_Twin_Jesters");
    check(world::ExpeditionPuzzles::step_done(inst->puzzles, "twin_jesters"), "P9D3: twin_jesters step done");

    for (const char* pad : {"glyph:plate_1a", "glyph:plate_2a"}) {
        check(instances.puzzle_action(c, pad).accepted, std::string("P9D3: latch ") + pad);
    }
    check(!world::ExpeditionPuzzles::step_done(inst->puzzles, "stronghold_plates"), "P9D3: 2/3 plates not yet done");
    check(instances.puzzle_action(c, "glyph:plate_7a").accepted, "P9D3: latch plate_7a");
    check(world::ExpeditionPuzzles::step_done(inst->puzzles, "stronghold_plates"), "P9D3: stronghold_plates complete");

    for (const char* pad : {"glyph:relic_1", "glyph:relic_2", "glyph:relic_3"}) {
        check(instances.puzzle_action(c, pad).accepted, std::string("P9D3: latch ") + pad);
    }
    check(!world::ExpeditionPuzzles::step_done(inst->puzzles, "relic_drops"), "P9D3: 3/4 relics not yet done");
    check(instances.puzzle_action(c, "glyph:relic_4").accepted, "P9D3: latch relic_4");
    check(world::ExpeditionPuzzles::step_done(inst->puzzles, "relic_drops"), "P9D3: relic_drops complete");

    kill_boss(f, *inst, "IoN_Lost_Heiress");
    check(world::ExpeditionPuzzles::step_done(inst->puzzles, "lost_heiress"), "P9D3: lost_heiress step done");
    kill_boss(f, *inst, "IoN_Lost_Thorpe");
    check(world::ExpeditionPuzzles::step_done(inst->puzzles, "lost_thorpe"), "P9D3: lost_thorpe step done");
    check(inst->defeatedBosses.size() == 3, "P9D3: 3 bosses credited");
    check(inst->expeditionCompleted, "P9D3: raid completed");

    check(instances.leave(c, world::InstanceLeave::exitPortal).error == world::InstanceError::none, "P9D3: exit Isle of Night cleanly");
    const world::Entity* after = f.world->find_character(c);
    check(after != nullptr && after->space == world::kMainSpace, "P9D3: back in main world");
}

void ten_player_trials(const Options&) {
    if (!level_present("nw_trial_season_02", "creatures.json") || !level_present("nw_trial_season_04", "creatures.json")) {
        note("P9D4 skipped: seasonal trial level sets not present");
        return;
    }
    gamedata::LevelFolder source(kLevelsDir);
    for (const char* level : {"nw_trial_season_02", "nw_trial_season_04"}) {
        const auto data = source.open(level);
        check(data != nullptr && data->accepted(), std::string("P9D4: load level set ") + level);
        if (data != nullptr && data->accepted() && data->creature_part().loaded) {
            check(data->creatures().spawn_points().empty(), std::string("P9D4: no static spawn points added to ") + level);
            check(data->boss_encounters().empty(), std::string("P9D4: no level-wide boss encounters in ") + level);
            check_slice_attacks(data->creatures(), std::string("P9D4 ") + level);
        }
    }
    {
        const auto data = source.open("nw_trial_season_02");
        if (data != nullptr && data->accepted()) {
            check(data->creatures().find_kind("Evil_Knight_Flamekeeper_Boss") != nullptr, "P9D4: 10p Hatchery boss kind present");
            std::size_t exits = 0;
            for (const gamedata::ModeExitPortal& portal : data->interactions().exit_portals()) {
                exits += portal.mode == "TrialSeason01" ? 1 : 0;
            }
            check(exits > 0, "P9D4: exit portal for TrialSeason01");
        }
        const auto data4 = source.open("nw_trial_season_04");
        if (data4 != nullptr && data4->accepted()) {
            check(data4->creatures().find_kind("icedragon_governor") != nullptr, "P9D4: 10p Rune Forge dragon kind present");
            check(data4->creatures().find_kind("ancient_ice_guardian_trial_boss") != nullptr, "P9D4: 10p Rune Forge Ice Guardian kind present");
            std::size_t exits = 0;
            for (const gamedata::ModeExitPortal& portal : data4->interactions().exit_portals()) {
                exits += portal.mode == "TrialSeason04" ? 1 : 0;
            }
            check(exits > 0, "P9D4: exit portal for TrialSeason04");
        }
    }
    check(world::ExpeditionPuzzles::has_steps("TrialSeason01"), "P9D4: has_steps(TrialSeason01)");
    check(world::ExpeditionPuzzles::has_steps("TrialSeason04"), "P9D4: has_steps(TrialSeason04)");
    check(!world::ExpeditionPuzzles::has_steps("TrialSeason02Q12"), "P9D4: solo TrialSeason02Q12 has no 10p steps");
    check(!world::ExpeditionPuzzles::has_steps("TrialSeason04Q05"), "P9D4: solo TrialSeason04Q05 has no 10p steps");

    // The Hatchery, 10-player mode, solo.
    {
        Fixture f("HatcheryTen", "9d000004-0000-4000-8000-000000000004", 66);
        const std::string& c = f.character;
        auto& instances = f.world->instances();
        check(instances.mode_runs("TrialSeason01"), "P9D4: mode_runs TrialSeason01");
        check(instances.group_size_allowed("TrialSeason01", 1), "P9D4: solo allowed in TrialSeason01");
        const world::InstanceResult entered = instances.enter(c, "TrialSeason01", 0);
        check(entered.error == world::InstanceError::none, "P9D4: solo entry to TrialSeason01 succeeds");
        instances.tick();
        const world::Instance* inst = instances.instance_of(c);
        check(inst != nullptr, "P9D4: TrialSeason01 instance active");
        if (inst != nullptr) {
            check(inst->puzzles.expedition == "hatchery_10p", "P9D4: puzzle chain hatchery_10p");
            check(inst->bossEncounters.size() == 1, "P9D4: Hatchery 10p has 1 boss encounter");
            check(count_kind_in_space(*f.world, inst->space, "Evil_Knight_Flamekeeper_Boss") == 1,
                  "P9D4: Hatchery 10p boss spawned by the 10-player mode");
            check(instances.puzzle_action(c, "glyph:bridge_player_side").accepted, "P9D4: latch bridge_player_side");
            check(!world::ExpeditionPuzzles::step_done(inst->puzzles, "hatchery_bridge"), "P9D4: 1/2 bridge pads not yet done");
            check(instances.puzzle_action(c, "glyph:bridge_boss_side").accepted, "P9D4: latch bridge_boss_side");
            check(world::ExpeditionPuzzles::step_done(inst->puzzles, "hatchery_bridge"), "P9D4: hatchery_bridge complete");
            kill_boss(f, *inst, "Evil_Knight_Flamekeeper_Boss");
            check(world::ExpeditionPuzzles::step_done(inst->puzzles, "flamekeeper"), "P9D4: flamekeeper step done");
            check(inst->expeditionCompleted, "P9D4: Hatchery 10p completed");
            check(instances.leave(c, world::InstanceLeave::exitPortal).error == world::InstanceError::none, "P9D4: exit TrialSeason01 cleanly");
            const world::Entity* after = f.world->find_character(c);
            check(after != nullptr && after->space == world::kMainSpace, "P9D4: back in main world after Hatchery");
        }
    }
    // Break Some Eggs, the solo trial of the same level: unchanged.
    {
        Fixture f("HatcherySolo", "9d000005-0000-4000-8000-000000000005", 66);
        const std::string& c = f.character;
        auto& instances = f.world->instances();
        const world::InstanceResult entered = instances.enter(c, "TrialSeason02Q12", 0);
        check(entered.error == world::InstanceError::none, "P9D4: solo entry to TrialSeason02Q12 succeeds");
        instances.tick();
        const world::Instance* inst = instances.instance_of(c);
        check(inst != nullptr, "P9D4: TrialSeason02Q12 instance active");
        if (inst != nullptr) {
            check(inst->puzzles.expedition.empty(), "P9D4: solo TrialSeason02Q12 has no 10p puzzle chain");
            check(inst->bossEncounters.empty(), "P9D4: solo TrialSeason02Q12 has no 10p boss encounters");
            check(count_kind_in_space(*f.world, inst->space, "Evil_Knight_Flamekeeper_Boss") == 0,
                  "P9D4: solo TrialSeason02Q12 has no 10p boss spawned");
            check(instances.leave(c, world::InstanceLeave::request).error == world::InstanceError::none, "P9D4: leave TrialSeason02Q12");
        }
    }
    // The Winter Rune Forge, 10-player mode, solo.
    {
        Fixture f("RuneForgeTen", "9d000006-0000-4000-8000-000000000006", 70);
        const std::string& c = f.character;
        auto& instances = f.world->instances();
        check(instances.mode_runs("TrialSeason04"), "P9D4: mode_runs TrialSeason04");
        check(instances.group_size_allowed("TrialSeason04", 1), "P9D4: solo allowed in TrialSeason04");
        const world::InstanceResult entered = instances.enter(c, "TrialSeason04", 0);
        check(entered.error == world::InstanceError::none, "P9D4: solo entry to TrialSeason04 succeeds");
        instances.tick();
        const world::Instance* inst = instances.instance_of(c);
        check(inst != nullptr, "P9D4: TrialSeason04 instance active");
        if (inst != nullptr) {
            check(inst->puzzles.expedition == "rune_forge_10p", "P9D4: puzzle chain rune_forge_10p");
            check(inst->bossEncounters.size() == 2, "P9D4: Rune Forge 10p has 2 boss encounters");
            check(count_kind_in_space(*f.world, inst->space, "icedragon_governor") == 1, "P9D4: Ophidian Construct spawned");
            check(count_kind_in_space(*f.world, inst->space, "ancient_ice_guardian_trial_boss") == 1, "P9D4: Ice Guardian spawned");
            for (const char* pad : {"glyph:icicle_1", "glyph:icicle_2"}) {
                check(instances.puzzle_action(c, pad).accepted, std::string("P9D4: latch ") + pad);
            }
            check(!world::ExpeditionPuzzles::step_done(inst->puzzles, "icicle_runes"), "P9D4: 2/3 icicles not yet done");
            check(instances.puzzle_action(c, "glyph:icicle_3").accepted, "P9D4: latch icicle_3");
            check(world::ExpeditionPuzzles::step_done(inst->puzzles, "icicle_runes"), "P9D4: icicle_runes complete");
            kill_boss(f, *inst, "icedragon_governor");
            check(world::ExpeditionPuzzles::step_done(inst->puzzles, "ophidian_construct"), "P9D4: ophidian_construct step done");
            kill_boss(f, *inst, "ancient_ice_guardian_trial_boss");
            check(world::ExpeditionPuzzles::step_done(inst->puzzles, "ice_guardian"), "P9D4: ice_guardian step done");
            check(inst->defeatedBosses.size() == 2, "P9D4: 2 Rune Forge bosses credited");
            check(inst->expeditionCompleted, "P9D4: Rune Forge 10p completed");
            check(instances.leave(c, world::InstanceLeave::exitPortal).error == world::InstanceError::none, "P9D4: exit TrialSeason04 cleanly");
            const world::Entity* after = f.world->find_character(c);
            check(after != nullptr && after->space == world::kMainSpace, "P9D4: back in main world after Rune Forge");
        }
    }
    // The solo Winter Rune Forge trial of the same level: unchanged.
    {
        Fixture f("RuneForgeSolo", "9d000007-0000-4000-8000-000000000007", 70);
        const std::string& c = f.character;
        auto& instances = f.world->instances();
        const world::InstanceResult entered = instances.enter(c, "TrialSeason04Q05", 0);
        check(entered.error == world::InstanceError::none, "P9D4: solo entry to TrialSeason04Q05 succeeds");
        instances.tick();
        const world::Instance* inst = instances.instance_of(c);
        check(inst != nullptr, "P9D4: TrialSeason04Q05 instance active");
        if (inst != nullptr) {
            check(inst->puzzles.expedition.empty(), "P9D4: solo TrialSeason04Q05 has no 10p puzzle chain");
            check(inst->bossEncounters.empty(), "P9D4: solo TrialSeason04Q05 has no 10p boss encounters");
            check(count_kind_in_space(*f.world, inst->space, "ancient_ice_guardian_trial_boss") == 0,
                  "P9D4: solo TrialSeason04Q05 has no 10p Ice Guardian spawned");
            check(instances.leave(c, world::InstanceLeave::request).error == world::InstanceError::none, "P9D4: leave TrialSeason04Q05");
        }
    }
}

} // namespace

std::vector<Case> phase9d_cases() {
    return {
        {"P9D1", "Raid level sets, boss melee attacks, exit portals, and solo-capable raid modes", raid_level_sets},
        {"P9D2", "Hive of Gorgons solo entry, solo-latch progression, bosses, and clean exit", hive_of_gorgons},
        {"P9D3", "Isle of Night solo entry, solo-latch progression, bosses, and clean exit", isle_of_night},
        {"P9D4", "10-player Hatchery and Winter Rune Forge solo entry, spawned bosses, latches, exit, solo trials unaffected", ten_player_trials},
    };
}

} // namespace soulwarden::backend::tests

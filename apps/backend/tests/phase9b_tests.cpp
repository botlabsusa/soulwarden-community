// Phase 9B tests: Remaining Soul Trials (3 MSQ + 5 seasonal), Daily Soul Trial Rotation, and The Lighthouse.
//
//   P9B1  All 8 newly extracted own-level Solo Trial sets load cleanly, every creature slice has non-empty melee
//         attacks, and Encounters::runs_mode returns true for all 8 modes.
//   P9B2  All 5 main-world daily-variant Soul Trial recipes are unblocked; deterministic 3-of-19 UTC-day rotation;
//         DailySoloTrials reward grant + per-day SQLite v33 lockout persistence + v32->v33 migration check.
//   P9B3  The Lighthouse (DungeonDunwood02, nw_dungeon_dunwood_02, Lv 65) level set, 3 bosses with non-empty melee
//         attacks, solo entry, full 6-step solo-latch puzzle chain, and clean exit back to main world.

#include <cstdlib>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include <sqlite3.h>

#include "gamedata/appearance_tables.h"
#include "gamedata/creature_data.h"
#include "gamedata/encounter_data.h"
#include "gamedata/game_modes.h"
#include "gamedata/level_data.h"
#include "state/store.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/server_host.h"
#include "support/test_players.h"
#include "world/encounters.h"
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
constexpr const char* kCharA = "9b000001-0000-4000-8000-000000000001";
constexpr const char* kSteamA = "76561198000009201";

struct P9bClock final : world::WorldClock {
    time_point current{std::chrono::seconds(10000)};
    [[nodiscard]] time_point now() const override { return current; }
    [[nodiscard]] std::int64_t wall_offset_ns() const override { return 1798329600000000000LL; }
    void advance(float seconds) {
        current += std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(seconds));
    }
};

struct P9bSink final : world::SessionSink {
    void character_lost(world::LostCause) override {}
};

bool exec_sql_p9b(const std::filesystem::path& dbPath, const char* sql) {
    sqlite3* db = nullptr;
    if (sqlite3_open(dbPath.c_str(), &db) != SQLITE_OK || db == nullptr) {
        if (db != nullptr) {
            sqlite3_close(db);
        }
        return false;
    }
    const bool ok = sqlite3_exec(db, sql, nullptr, nullptr, nullptr) == SQLITE_OK;
    sqlite3_close(db);
    return ok;
}

std::string scalar_sql_p9b(const std::filesystem::path& dbPath, const char* sql) {
    sqlite3* db = nullptr;
    if (sqlite3_open(dbPath.c_str(), &db) != SQLITE_OK || db == nullptr) {
        if (db != nullptr) {
            sqlite3_close(db);
        }
        return {};
    }
    sqlite3_stmt* stmt = nullptr;
    std::string out;
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr) == SQLITE_OK && stmt != nullptr) {
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            const unsigned char* txt = sqlite3_column_text(stmt, 0);
            if (txt != nullptr) {
                out = reinterpret_cast<const char*>(txt);
            }
        }
        sqlite3_finalize(stmt);
    }
    sqlite3_close(db);
    return out;
}

struct TrialSpec {
    const char* level;
    const char* mode;
};

constexpr TrialSpec kNewTrials[] = {
    {"nw_ori_fl_questadiana", "QuestAdiana"},
    {"nw_ori_sm_questisabella", "QuestIsabella"},
    {"nw_trial_dw_dracula", "QuestDracula"},
    {"nw_trial_season_02", "TrialSeason02Q12"},
    {"nw_trial_season_02_q13", "TrialSeason02Q13"},
    {"nw_trial_season_04", "TrialSeason04Q05"},
    {"nw_trial_season_04_daichidojo", "TrialSeason04Q02"},
    {"nw_trial_season_04_deviceroom", "TrialSeason04Q06"},
};

void msq_and_seasonal_trial_level_sets(const Options&) {
    if (!std::filesystem::exists(std::filesystem::path(kLevelsDir) / "nw_ori_fl_questadiana" / "level.json")) {
        note("P9B1 skipped: Phase 9B trial level sets not present");
        return;
    }

    gamedata::GameModes modes;
    check(modes.load(std::string(kGameData) + "/game-modes.json"), "P9B1: load game-modes.json");
    gamedata::LevelFolder source(kLevelsDir);

    state::Store store;
    check(store.open(":memory:"), "P9B1: open in-memory store");
    P9bClock clock;
    gamedata::AppearanceTables appearance;
    world::WorldOptions opts;
    opts.gameModes = &modes;
    opts.levelSource = &source;
    world::World world(clock, store, appearance, opts);

    // Encounters keeps pointers into each LevelData, and the world keeps those sets in Levels.
    // Keep every opened set alive for the life of this world.
    std::vector<std::unique_ptr<gamedata::LevelData>> keptLevels;
    for (const TrialSpec& spec : kNewTrials) {
        auto data = source.open(spec.level);
        check(data != nullptr && data->accepted(), std::string("P9B1: load level set ") + spec.level);
        if (data == nullptr || !data->accepted()) {
            continue;
        }
        check(data->creature_part().loaded, std::string("P9B1: creatures loaded for ") + spec.level + " problem=" + data->creature_part().problem);
        check(!data->creatures().slices().empty(), std::string("P9B1: non-empty creature slices for ") + spec.level);
        for (const auto& slice : data->creatures().slices()) {
            check(!slice.attacks.empty(), std::string("P9B1: non-empty melee attacks on ") + spec.level + " / " + slice.path);
        }
        check(data->encounter_part().loaded, std::string("P9B1: encounter-data loaded for ") + spec.level);
        const std::size_t added = world.encounters().add_level(spec.level, *data);
        check(added > 0, std::string("P9B1: encounters added for ") + spec.level);
        check(world.encounters().runs_mode(spec.mode), std::string("P9B1: runs_mode true for ") + spec.mode);
        keptLevels.push_back(std::move(data));
    }
}

void daily_soul_trial_recipes_and_rotation(const Options&) {
    const auto& pool = world::Encounters::daily_soul_trial_pool();
    check(pool.size() == 19, "P9B2: Daily Soul Trial pool has 19 trials");
    std::set<std::string_view> uniquePool(pool.begin(), pool.end());
    check(uniquePool.size() == 19, "P9B2: all 19 pool entries are distinct");

    const std::int64_t dayA = world::Encounters::utc_day_from_seconds(1798329600LL);
    const std::int64_t dayB = dayA + 1;
    const auto rotA1 = world::Encounters::active_daily_soul_trials(dayA);
    const auto rotA2 = world::Encounters::active_daily_soul_trials(dayA);
    const auto rotB = world::Encounters::active_daily_soul_trials(dayB);
    check(rotA1 == rotA2, "P9B2: active_daily_soul_trials is deterministic for the same UTC day");
    check(rotA1[0] != rotA1[1] && rotA1[0] != rotA1[2] && rotA1[1] != rotA1[2], "P9B2: 3 distinct active trials per UTC day");
    check(rotA1 != rotB, "P9B2: rotation changes across UTC days");
    for (std::string_view m : rotA1) {
        check(world::Encounters::is_active_daily_soul_trial(m, dayA), "P9B2: active trial matches is_active_daily_soul_trial");
    }

    std::string_view inactiveOnDayA;
    for (std::string_view m : pool) {
        if (!world::Encounters::is_active_daily_soul_trial(m, dayA)) {
            inactiveOnDayA = m;
            break;
        }
    }
    check(!inactiveOnDayA.empty(), "P9B2: found an inactive trial on dayA");

    const std::filesystem::path tmpDb = std::filesystem::temp_directory_path() / "soulwarden-phase9b-mig-test.sqlite3";
    std::filesystem::remove(tmpDb);
    {
        state::Store s;
        check(s.open(tmpDb.string()), "P9B2: fresh store opens at schema v33");
        check(scalar_sql_p9b(tmpDb, "PRAGMA user_version;") == "34", "P9B2: fresh DB has user_version = 33");
        check(scalar_sql_p9b(tmpDb, "PRAGMA integrity_check;") == "ok", "P9B2: fresh DB integrity_check = ok");
    }
    check(exec_sql_p9b(tmpDb, "DROP TABLE character_daily_trial_claims; PRAGMA user_version=32;"),
          "P9B2: downgraded temp DB to schema v32");
    {
        state::Store s;
        check(s.open(tmpDb.string()), "P9B2: v32->v33 migration succeeds");
        check(scalar_sql_p9b(tmpDb, "PRAGMA user_version;") == "34", "P9B2: migrated DB has user_version = 33");
        check(scalar_sql_p9b(tmpDb, "PRAGMA integrity_check;") == "ok", "P9B2: migrated DB integrity_check = ok");
    }
    std::filesystem::remove(tmpDb);

    if (!std::filesystem::exists(std::filesystem::path(kGameData) / "encounter-data.json")) {
        note("P9B2 skipped live encounter checks: encounter-data.json not present");
        return;
    }

    ServerHost host;
    const std::filesystem::path dir(kGameData);
    check(host.catalog.load((dir / "item-catalog.json").string()), "P9B2: load item-catalog.json");
    check(host.loot.load((dir / "loot-tables.json").string()), "P9B2: load loot-tables.json");
    check(host.perks.load((dir / "perk-data.json").string()), "P9B2: load perk-data.json");
    check(host.encounters.load((dir / "encounter-data.json").string()), "P9B2: load main-world encounter-data.json");
    check(host.creatures.load((dir / "creatures.json").string()), "P9B2: load creatures.json");
    check(host.interactions.load((dir / "interaction-data.json").string()), "P9B2: load interaction-data.json");
    check(host.gathering.load(dir.string()), "P9B2: load gathering-data.json");
    check(host.store.open(":memory:"), "P9B2: open in-memory store");

    for (const char* dailyMode : {"QuestMedea", "QuestMedusa", "QuestHeartforge", "QuestMammoth", "QuestGawain"}) {
        bool found = false;
        bool unblocked = false;
        for (const auto& recipe : host.encounters.recipes()) {
            if (recipe.daily && recipe.mode == dailyMode) {
                found = true;
                if (recipe.refused.empty()) {
                    unblocked = true;
                }
            }
        }
        check(found, std::string("P9B2: daily-variant recipe present for ") + dailyMode);
        check(unblocked, std::string("P9B2: daily-variant encounter recipe unblocked for ") + dailyMode);
        check(host.world.encounters().has_daily_recipe(dailyMode),
              std::string("P9B2: runner has unrefused daily recipe for ") + dailyMode);
    }

    (void)add_player(host.store, kSteamA, "DailyTester", kCharA, "DailyTester", state::WorldPosition{100.0F, 100.0F, 100.0F});
    const std::string persona = host.store.find_character(kCharA)->personaId;
    P9bSink sink;
    const world::EnterResult entered = host.world.enter(1, sink, kCharA, persona);
    check(entered.entity != nullptr, "P9B2: character entered world");
    world::Entity* ch = host.world.find_character(kCharA);
    check(ch != nullptr, "P9B2: character entity present");
    if (ch == nullptr) {
        return;
    }
    ch->progression.level = 65;

    const auto rInactive = host.world.encounters().award_daily_soul_trial_reward(*ch, inactiveOnDayA, dayA);
    check(!rInactive.awarded && rInactive.notInRotation, "P9B2: non-active trial returns notInRotation");

    const auto rFirst = host.world.encounters().award_daily_soul_trial_reward(*ch, rotA1[0], dayA);
    check(rFirst.awarded && !rFirst.alreadyClaimed, "P9B2: first active daily trial claim succeeds");
    check(!rFirst.items.empty(), "P9B2: DailySoloTrials loot table produced at least one reward item");
    check(host.store.has_daily_trial_claim(kCharA, std::string(rotA1[0]), dayA), "P9B2: claim persisted in SQLite");

    const auto rDup = host.world.encounters().award_daily_soul_trial_reward(*ch, rotA1[0], dayA);
    check(!rDup.awarded && rDup.alreadyClaimed, "P9B2: duplicate claim on same UTC day blocked");

    const auto rSecond = host.world.encounters().award_daily_soul_trial_reward(*ch, rotA1[1], dayA);
    check(rSecond.awarded, "P9B2: second distinct active trial on same UTC day succeeds");
    check(host.store.list_daily_trial_claims(kCharA, dayA).size() == 2, "P9B2: 2 claims recorded for dayA");

    const auto rNextDay = host.world.encounters().award_daily_soul_trial_reward(*ch, rotB[0], dayB);
    check(rNextDay.awarded, "P9B2: next UTC day active trial awards cleanly");
}

void lighthouse_expedition_and_solo_latches(const Options&) {
    if (!std::filesystem::exists(std::filesystem::path(kLevelsDir) / "nw_dungeon_dunwood_02" / "boss-encounters.json")) {
        note("P9B3 skipped: Lighthouse level set not present");
        return;
    }

    gamedata::GameModes modes;
    check(modes.load(std::string(kGameData) + "/game-modes.json"), "P9B3: load game-modes.json");
    gamedata::LevelFolder source(kLevelsDir);
    const auto levelData = source.open("nw_dungeon_dunwood_02");
    check(levelData != nullptr && levelData->accepted(), "P9B3: load nw_dungeon_dunwood_02 level set");
    if (levelData == nullptr) {
        return;
    }
    check(levelData->creature_part().loaded, "P9B3: Lighthouse creatures.json loaded");
    check(levelData->creatures().spawn_points().size() == 3, "P9B3: Lighthouse has 3 boss spawn points");
    check(levelData->boss_encounters().size() == 3, "P9B3: Lighthouse has 3 boss encounters");
    for (const auto& slice : levelData->creatures().slices()) {
        check(!slice.attacks.empty(), std::string("P9B3: Lighthouse slice has melee attacks: ") + slice.path);
    }

    check(world::ExpeditionPuzzles::has_steps("nw_dungeon_dunwood_02"), "P9B3: has_steps(nw_dungeon_dunwood_02)");
    check(world::ExpeditionPuzzles::has_steps("DungeonDunwood02"), "P9B3: has_steps(DungeonDunwood02)");
    check(world::ExpeditionPuzzles::steps_of("lighthouse").size() == 6, "P9B3: lighthouse has 6 puzzle steps");

    const std::filesystem::path dbPath = std::filesystem::temp_directory_path() / "phase9b-lighthouse.sqlite3";
    std::filesystem::remove(dbPath);
    state::Store store;
    check(store.open(dbPath.string()), "P9B3: open store");
    P9bClock clock;
    gamedata::AppearanceTables appearance;
    world::WorldOptions opts;
    opts.gameModes = &modes;
    opts.levelSource = &source;
    auto world = std::make_unique<world::World>(clock, store, appearance, opts);

    (void)add_player(store, kSteamA, "LighthouseSolo", kCharA, "LighthouseSolo", state::WorldPosition{10899.3F, 8297.9F, 159.7F});
    const std::string persona = store.find_character(kCharA)->personaId;
    P9bSink sink;
    const world::EnterResult enteredWorld = world->enter(1, sink, kCharA, persona);
    check(enteredWorld.entity != nullptr, "P9B3: character entered main world");
    if (enteredWorld.entity != nullptr) {
        enteredWorld.entity->progression.level = 65;
    }

    auto& instances = world->instances();
    const world::InstanceResult entered = instances.enter(kCharA, "DungeonDunwood02", 0);
    check(entered.error == world::InstanceError::none, "P9B3: solo entry to DungeonDunwood02 succeeds");
    instances.tick();
    const world::Instance* inst = instances.instance_of(kCharA);
    check(inst != nullptr, "P9B3: instance active");
    if (inst == nullptr) {
        world.reset();
        std::filesystem::remove(dbPath);
        return;
    }
    check(inst->puzzles.expedition == "lighthouse", "P9B3: puzzle chain initialized to lighthouse");

    check(instances.puzzle_action(kCharA, "glyph:mirror_west").accepted, "P9B3: latch mirror_west");
    check(!world::ExpeditionPuzzles::step_done(inst->puzzles, "beacon_mirrors"), "P9B3: 1/3 mirrors not yet done");
    check(instances.puzzle_action(kCharA, "glyph:mirror_north").accepted, "P9B3: latch mirror_north");
    check(instances.puzzle_action(kCharA, "glyph:mirror_east").accepted, "P9B3: latch mirror_east");
    check(world::ExpeditionPuzzles::step_done(inst->puzzles, "beacon_mirrors"), "P9B3: beacon_mirrors complete after 3 solo latches");

    auto kill_boss = [&](const char* vitalsId) {
        world::Entity fakeBoss;
        fakeBoss.kind = world::EntityKind::creature;
        fakeBoss.space = inst->space;
        gamedata::CreatureKind fakeKind;
        fakeKind.id = vitalsId;
        const gamedata::LevelData* lvl = world->levels().data_of(inst->space);
        const gamedata::CreatureKind* realKind =
            (lvl != nullptr && lvl->creature_part().loaded) ? lvl->creatures().find_kind(vitalsId) : nullptr;
        fakeBoss.creature.kind = realKind != nullptr ? realKind : &fakeKind;
        instances.creature_died(fakeBoss);
    };

    kill_boss("Ghost_Shackled_Named_00");
    check(world::ExpeditionPuzzles::step_done(inst->puzzles, "keeper_warden"), "P9B3: keeper_warden step done");

    check(instances.puzzle_action(kCharA, "lantern_channel").accepted, "P9B3: start lantern_channel");
    clock.advance(31.0F);
    instances.tick();
    check(world::ExpeditionPuzzles::step_done(inst->puzzles, "lantern_channel"), "P9B3: lantern_channel timer completed");

    kill_boss("CK_Ghost_Shipwrecked_Named_10WS08_Isle");
    check(world::ExpeditionPuzzles::step_done(inst->puzzles, "storm_summoner"), "P9B3: storm_summoner step done");

    check(instances.puzzle_action(kCharA, "glyph:seal_lower").accepted, "P9B3: latch seal_lower");
    check(!world::ExpeditionPuzzles::step_done(inst->puzzles, "lighthouse_seal"), "P9B3: 1/2 seal pads not yet done");
    check(instances.puzzle_action(kCharA, "glyph:seal_upper").accepted, "P9B3: latch seal_upper");
    check(world::ExpeditionPuzzles::step_done(inst->puzzles, "lighthouse_seal"), "P9B3: lighthouse_seal complete");

    kill_boss("Dunwood_Boss_Tower_Named_06");
    check(world::ExpeditionPuzzles::step_done(inst->puzzles, "beacon_sovereign"), "P9B3: beacon_sovereign step done");

    check(instances.leave(kCharA, world::InstanceLeave::request).error == world::InstanceError::none, "P9B3: leave DungeonDunwood02 cleanly");
    const world::Entity* after = world->find_character(kCharA);
    check(after != nullptr && after->space == world::kMainSpace, "P9B3: back in main world");

    world.reset();
    std::filesystem::remove(dbPath);
}

} // namespace

std::vector<Case> phase9b_cases() {
    return {
        {"P9B1", "MSQ and seasonal own-level Soul Trial sets load with melee attacks", msq_and_seasonal_trial_level_sets},
        {"P9B2", "Daily Soul Trial recipes, 3-of-19 UTC rotation, and per-day reward lockout", daily_soul_trial_recipes_and_rotation},
        {"P9B3", "The Lighthouse bosses and solo-latch puzzle progression", lighthouse_expedition_and_solo_latches},
    };
}

} // namespace soulwarden::backend::tests

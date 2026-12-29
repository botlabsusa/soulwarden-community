// Phase 18D: the Herihor Community Edition stand-in for Challenging Pharaoh (1625_0701_challengingpharaoh) task 38
// (1625_0701_d_03_01_Kill_1_Imhotep), in a world with the live game data and two characters.

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "gamedata/appearance_tables.h"
#include "gamedata/creature_data.h"
#include "gamedata/game_modes.h"
#include "gamedata/interaction_data.h"
#include "gamedata/item_catalog.h"
#include "gamedata/level_data.h"
#include "gamedata/loot_tables.h"
#include "gamedata/poi_data.h"
#include "gamedata/progression_tables.h"
#include "gamedata/quest_data.h"
#include "gamedata/fishing_data.h"
#include "gamedata/housing_data.h"
#include "gamedata/mission_data.h"
#include "state/store.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/test_players.h"
#include "world/creatures.h"
#include "world/entity.h"
#include "world/quests.h"
#include "world/world.h"

namespace soulwarden::backend::tests {
namespace {

constexpr const char* kA = "18d00001-0000-4000-8000-000000000001";
constexpr const char* kB = "18d00002-0000-4000-8000-000000000002";
constexpr const char* kQuest = "1625_0701_challengingpharaoh";
constexpr const char* kTask38 = "1625_0701_d_03_01_Kill_1_Imhotep";
constexpr const char* kHerihor = "AnubianGuardian_Reaver_Named_00";
const state::WorldPosition kTask{4808.187F, 9364.142F, 360.940F};
const state::WorldPosition kChamber{4808.187F, 9384.142F, 360.940F};       // 20 m from the task position
const state::WorldPosition kHysteresis{4808.187F, 9434.142F, 360.940F};    // 70 m: between 60 and 80 m
const state::WorldPosition kAway{4808.187F, 9464.142F, 360.940F};          // 100 m: beyond 80 m
const state::WorldPosition kFar{7800.0F, 4100.0F, 120.0F};

std::filesystem::path data_dir() {
    if (const char* fromEnv = std::getenv("SOULWARDEN_GAMEDATA_DIR"); fromEnv != nullptr && *fromEnv != 0) {
        return fromEnv;
    }
    const char* home = std::getenv("HOME");
    return std::filesystem::path(home != nullptr ? home : "") / ".local/share/soulwarden/gamedata";
}

struct Clock final : world::WorldClock {
    time_point current{std::chrono::seconds(9000)};
    [[nodiscard]] time_point now() const override { return current; }
    [[nodiscard]] std::int64_t wall_offset_ns() const override { return 1798000000000000000LL; }
};

struct Sink final : world::SessionSink {
    void character_lost(world::LostCause) override {}
};

struct D18 {
    std::filesystem::path dbPath;
    state::Store store;
    gamedata::AppearanceTables appearance;
    gamedata::ItemCatalog catalog;
    gamedata::ProgressionTables progression;
    gamedata::CreatureData creatures;
    gamedata::LootTables loot;
    gamedata::QuestData quests;
    gamedata::PoiData pois;
    gamedata::InteractionData interactions;
    gamedata::GameModes modes;
    gamedata::LevelFolder levels;
    gamedata::FishingData fishing;
    gamedata::HousingData housing;
    gamedata::MissionData missions;
    Clock clock;
    Sink sinkA;
    Sink sinkB;
    std::unique_ptr<world::World> world;
    bool ok{false};

    explicit D18(const char* name)
        : dbPath(std::filesystem::temp_directory_path() / name), levels((data_dir() / "levels").string()) {
        std::filesystem::remove(dbPath);
        const std::filesystem::path dir = data_dir();
        if (!std::filesystem::exists(dir / "quest-data.json") || !std::filesystem::exists(dir / "creatures.json")) {
            note("P18D: no game data: the case checks nothing");
            return;
        }
        const bool loaded = store.open(dbPath.string()) && catalog.load((dir / "item-catalog.json").string())
                            && progression.load((dir / "progression-tables.json").string())
                            && creatures.load((dir / "creatures.json").string()) && loot.load((dir / "loot-tables.json").string())
                            && quests.load((dir / "quest-data.json").string()) && pois.load((dir / "poi-data.json").string())
                            && interactions.load((dir / "interaction-data.json").string())
                            && modes.load((dir / "game-modes.json").string())
                            && fishing.load((dir / "fishing-data.json").string())
                            && housing.load((dir / "housing-data.json").string())
                            && missions.load((dir / "mission-data.json").string());
        check(loaded, "P18D: the live game data loads");
        if (!loaded) {
            return;
        }
        world::WorldOptions opts;
        opts.itemCatalog = &catalog;
        opts.progressionTables = &progression;
        opts.creatureData = &creatures;
        opts.lootTables = &loot;
        opts.questData = &quests;
        opts.poiData = &pois;
        opts.interactionData = &interactions;
        opts.gameModes = &modes;
        opts.levelSource = &levels;
        opts.fishingData = &fishing;
        opts.housingData = &housing;
        opts.missionData = &missions;
        world = std::make_unique<world::World>(clock, store, appearance, opts);
        (void)add_player(store, "76561198000018101", "Phase18DA", kA, "Phase18DA", kFar);
        (void)add_player(store, "76561198000018102", "Phase18DB", kB, "Phase18DB", kFar);
        const world::EnterResult a = world->enter(1, sinkA, kA, store.find_character(kA)->personaId);
        const world::EnterResult b = world->enter(2, sinkB, kB, store.find_character(kB)->personaId);
        check(a.entity != nullptr && b.entity != nullptr, "P18D: two test characters enter the world");
        ok = a.entity != nullptr && b.entity != nullptr;
        if (ok) {
            a.entity->progression.level = 65;
            b.entity->progression.level = 65;
        }
    }
    ~D18() {
        world.reset();
        std::filesystem::remove(dbPath);
    }

    world::Entity* who(const char* id) { return world->find_character(id); }
    void run(int ticks = 2) {
        for (int i = 0; i < ticks; ++i) {
            clock.current += std::chrono::milliseconds(500);
            world->tick();
        }
    }
    void put(const char* id, const state::WorldPosition& p) {
        (void)world->travel(id, p);
        // A travel leaves the position estimated, and an estimated position is in no POI (the StayActive goto regresses).
        // The next accepted position report of the client makes it exact: the test does the same.
        who(id)->positionEstimated = false;
        run();
    }
    /** Grants the quest and moves it to task 38. */
    bool to_task38(const char* id, const char* tag) {
        world::Entity& c = *who(id);
        const world::QuestResult g = world->quests().grant(c, kQuest, "command", 0);
        const world::QuestResult a = world->quests().advance(c, kQuest, kTask38);
        const std::optional<std::uint8_t> s = world->quests().task_state(c, kQuest, kTask38);
        check(g.ok() && a.ok() && s && *s == world::quest_state::kActive,
              std::string(tag) + ": " + id + " has Challenging Pharaoh task 38 Active");
        run();
        return s && *s == world::quest_state::kActive;
    }
    std::optional<std::uint8_t> task38(const char* id) { return world->quests().task_state(*who(id), kQuest, kTask38); }
    bool task38_done(const char* id) {
        const auto s = task38(id);
        return s && (*s == world::quest_state::kComplete || *s == world::quest_state::kCompleteActive);
    }
    std::vector<world::EntityId> copies(const std::string& owner = {}) {
        std::vector<world::EntityId> out;
        for (const auto& [id, e] : world->entities()) {
            if (e.kind == world::EntityKind::creature && !e.creature.ceStandInOwner.empty()
                && (owner.empty() || e.creature.ceStandInOwner == owner)) {
                out.push_back(id);
            }
        }
        return out;
    }
    /** Kills a creature with the hits of one character. */
    void kill(world::EntityId creature, const char* by) {
        world::Entity* c = world->find(creature);
        const float hp = c != nullptr ? c->vitals.healthMax : 0.0F;
        (void)world->creatures().hurt(creature, hp * 2.0F + 1.0F, who(by)->id);
    }
    std::uint64_t instance_of(const char* id) {
        for (const world::QuestInstance& q : who(id)->quests.active) {
            if (q.objective == kQuest) {
                return q.instance;
            }
        }
        return 0;
    }
};

void p18d1(const Options&) {
    D18 d("soulwarden-p18d1.sqlite");
    if (!d.ok) {
        return;
    }
    d.put(kA, kFar);
    check(d.copies().empty(), "P18D1: no stand-in copy while the character has no Challenging Pharaoh quest");
    d.to_task38(kA, "P18D1");
    d.run(3);
    check(d.copies().empty(), "P18D1: no stand-in copy while task 38 is Active but the character is far from the chamber");
    d.put(kA, kChamber);
    check(d.copies(kA).size() == 1, "P18D1: exactly one stand-in copy for A in the chamber with task 38 Active");
    const auto ids = d.copies(kA);
    if (ids.size() == 1) {
        const world::Entity* c = d.world->find(ids[0]);
        check(c != nullptr && c->creature.kind != nullptr && c->creature.kind->id == kHerihor,
              "P18D1: the copy is Herihor (AnubianGuardian_Reaver_Named_00)");
        const float dx = c->position.x - kTask.x;
        const float dy = c->position.y - kTask.y;
        check(c != nullptr && std::sqrt(dx * dx + dy * dy) < 20.0F, "P18D1: the copy stands near the task position");
    }
    d.run(10);
    check(d.copies(kA).size() == 1, "P18D1: later ticks keep exactly one copy (no duplicates)");
}

void p18d2(const Options&) {
    D18 d("soulwarden-p18d2.sqlite");
    if (!d.ok) {
        return;
    }
    d.put(kA, kChamber);
    d.to_task38(kA, "P18D2");
    const auto ids = d.copies(kA);
    check(ids.size() == 1, "P18D2: one stand-in copy for A");
    if (ids.size() != 1) {
        return;
    }
    d.kill(ids[0], kA);
    check(d.task38_done(kA), "P18D2: the kill of the stand-in copy by its owner completes task 38");
    const auto next = d.world->quests().task_state(*d.who(kA), kQuest, "1625_0701_d_03_05_TalkTo_1624_Imhotep_v4p1");
    const auto swap = d.world->quests().task_state(*d.who(kA), kQuest, "1625_0701_d_03_02_SliceSwap_1624_Imhotep_v4p1_On");
    check((next && *next == world::quest_state::kActive) || (swap && *swap != world::quest_state::kActive),
          "P18D2: the quest advances past task 38");
    d.run(3);
    check(d.copies().empty(), "P18D2: no stand-in copy is left after task 38 completes");
}

void p18d3(const Options&) {
    D18 d("soulwarden-p18d3.sqlite");
    if (!d.ok) {
        return;
    }
    d.put(kA, kChamber);
    d.put(kB, kChamber);
    d.to_task38(kA, "P18D3");
    d.to_task38(kB, "P18D3");
    check(d.copies(kA).size() == 1 && d.copies(kB).size() == 1, "P18D3: A and B each have their own single copy");
    const auto a = d.copies(kA);
    if (a.size() == 1) {
        d.kill(a[0], kB);
        check(!d.task38_done(kA), "P18D3: B killing A's copy does not complete A's task 38 (the owner did no damage)");
        check(!d.task38_done(kB), "P18D3: B killing A's copy does not complete B's task 38");
    }
    d.run(3);
    check(d.copies(kA).size() == 1, "P18D3: A's copy comes back once while A's task 38 is still Active");

    // An ordinary Herihor killed by A does not credit task 38.
    const world::CreatureResult ordinary = d.world->creatures().spawn(kHerihor, kChamber, 0.0F);
    check(ordinary.entity != nullptr && ordinary.entity->creature.ceStandInOwner.empty(), "P18D3: an ordinary Herihor is spawned");
    if (ordinary.entity != nullptr) {
        d.kill(ordinary.entity->id, kA);
    }
    check(!d.task38_done(kA), "P18D3: the kill of an ordinary Herihor does not credit task 38");
    check(!d.task38_done(kB), "P18D3: B's task 38 is still not credited");
}

void p18d4(const Options&) {
    D18 d("soulwarden-p18d4.sqlite");
    if (!d.ok) {
        return;
    }
    d.put(kA, kChamber);
    d.to_task38(kA, "P18D4");
    check(d.copies(kA).size() == 1, "P18D4: one copy for A");
    d.put(kA, kHysteresis);
    check(d.copies(kA).size() == 1, "P18D4: at 70 m (between 60 and 80 m) the copy stays");
    d.put(kA, kAway);
    check(d.copies().empty(), "P18D4: beyond 80 m the copy is removed");
    d.put(kA, kChamber);
    check(d.copies(kA).size() == 1, "P18D4: re-entering the chamber spawns exactly one copy");
    d.run(5);
    check(d.copies(kA).size() == 1, "P18D4: re-entry leaves exactly one copy");

    // The task becomes inactive: a reset of the quest (it cannot be abandoned: CanBeAbandoned 0).
    const std::uint64_t instance = d.instance_of(kA);
    const world::QuestResult r = d.world->quests().reset(*d.who(kA), instance);
    check(r.ok(), "P18D4: A resets Challenging Pharaoh");
    d.run(3);
    check(d.copies().empty(), "P18D4: no stand-in copy is left after the task becomes inactive (reset)");
}

void p18d5(const Options&) {
    D18 d("soulwarden-p18d5.sqlite");
    if (!d.ok) {
        return;
    }
    d.put(kA, kChamber);
    d.to_task38(kA, "P18D5");
    check(d.copies(kA).size() == 1, "P18D5: one copy for A");
    // advance past task 38 makes it inactive without a kill of the copy.
    const world::QuestResult adv = d.world->quests().advance(*d.who(kA), kQuest, "1625_0701_d_03_05_TalkTo_1624_Imhotep_v4p1");
    check(adv.ok() && (!d.task38(kA).has_value() || *d.task38(kA) != world::quest_state::kActive),
          "P18D5: advance moves A past task 38");
    d.run(3);
    check(d.copies().empty(), "P18D5: no stand-in copy is left after task 38 becomes inactive (advance)");

    d.put(kB, kChamber);
    d.to_task38(kB, "P18D5");
    check(d.copies(kB).size() == 1, "P18D5: one copy for B");
    check(d.world->leave(2), "P18D5: B disconnects");
    d.run(3);
    check(d.copies().empty(), "P18D5: no stand-in copy is left after the owner disconnects");
}

} // namespace

std::vector<Case> phase18d_cases() {
    return {
        {"P18D1", "Phase 18D: the Herihor CE stand-in appears only while Challenging Pharaoh task 38 is Active and the owner is in the chamber, exactly one", p18d1},
        {"P18D2", "Phase 18D: the owner's kill of the stand-in copy completes task 38, the quest advances, and the copy is gone", p18d2},
        {"P18D3", "Phase 18D: no task 38 credit for another character's kill of the copy, and none from an ordinary Herihor", p18d3},
        {"P18D4", "Phase 18D: hysteresis, removal beyond 80 m, re-entry spawns exactly one copy, reset removes it", p18d4},
        {"P18D5", "Phase 18D: no leftover copy after the task becomes inactive (advance) or the owner disconnects", p18d5},
    };
}

} // namespace soulwarden::backend::tests

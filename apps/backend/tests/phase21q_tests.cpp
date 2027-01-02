// Phase 21Q: reward skip, weapon-family and dungeon evaluators.
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

#include "gamedata/appearance_tables.h"
#include "gamedata/chest_data.h"
#include "gamedata/combat_tables.h"
#include "gamedata/encounter_data.h"
#include "gamedata/fishing_data.h"
#include "gamedata/housing_data.h"
#include "gamedata/territory_data.h"
#include "gamedata/conversation_data.h"
#include "gamedata/crafting_data.h"
#include "gamedata/creature_data.h"
#include "gamedata/game_modes.h"
#include "gamedata/gathering_data.h"
#include "gamedata/interaction_data.h"
#include "gamedata/item_catalog.h"
#include "gamedata/level_data.h"
#include "gamedata/loot_tables.h"
#include "gamedata/mission_data.h"
#include "gamedata/perk_data.h"
#include "gamedata/poi_data.h"
#include "gamedata/progression_tables.h"
#include "gamedata/quest_object_data.h"
#include "gamedata/trigger_data.h"
#include "state/store.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/test_players.h"
#include "world/quest_support.h"
#include "world/quests.h"
#include "world/world.h"
#include "world/inventory.h"

namespace soulwarden::backend::tests {
namespace {

using nlohmann::json;

std::filesystem::path p21q_gamedata_dir() {
    if (const char* env = std::getenv("SOULWARDEN_GAMEDATA_DIR"); env != nullptr && *env != '\0') {
        return std::filesystem::path(env);
    }
    if (const char* home = std::getenv("HOME"); home != nullptr && *home != '\0') {
        return std::filesystem::path(home) / ".local" / "share" / "soulwarden" / "gamedata";
    }
    return {};
}

bool p21q_have_live_data() {
    const std::filesystem::path dir = p21q_gamedata_dir();
    return !dir.empty() && std::filesystem::exists(dir / "quest-data.json")
           && std::filesystem::exists(dir / "creatures.json")
           && std::filesystem::exists(dir / "loot-tables.json");
}

struct P21qClock final : world::WorldClock {
    time_point current{std::chrono::seconds(2000)};
    time_point now() const override { return current; }
    std::int64_t wall_offset_ns() const override { return 0; }
    void advance(std::chrono::milliseconds duration) { current += duration; }
};

struct P21qSink final : world::SessionSink {
    void character_lost(world::LostCause) override {}
};

const std::string kP21qChar = "p21q-char-1";

struct P21qLive {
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
    gamedata::MissionData missions;
    gamedata::CraftingData crafting;
    gamedata::GatheringData gathering;
    gamedata::ConversationData conversations;
    gamedata::ChestData chests;
    gamedata::TriggerData triggers;
    gamedata::QuestObjectData questObjects;
    gamedata::CombatTables combatTables;
    gamedata::EncounterData encounters;
    gamedata::FishingData fishing;
    gamedata::HousingData housing;
    gamedata::TerritoryData territories;
    gamedata::PerkData perks;
    P21qClock clock;
    P21qSink sink;
    std::unique_ptr<world::World> world;

    explicit P21qLive(const char* name)
        : dbPath(std::filesystem::temp_directory_path() / name), levels((p21q_gamedata_dir() / "levels").string()) {
        std::filesystem::remove(dbPath);
    }
    ~P21qLive() {
        world.reset();
        std::filesystem::remove(dbPath);
    }

    bool setup(const std::string& tag) {
        const std::filesystem::path dir = p21q_gamedata_dir();
        const bool loaded = store.open(dbPath.string())
                            && appearance.load((dir / "appearance-tables.json").string())
                            && catalog.load((dir / "item-catalog.json").string())
                            && combatTables.load((dir / "combat-tables.json").string())
                            && progression.load((dir / "progression-tables.json").string())
                            && creatures.load((dir / "creatures.json").string()) && loot.load((dir / "loot-tables.json").string())
                            && quests.load((dir / "quest-data.json").string()) && pois.load((dir / "poi-data.json").string())
                            && interactions.load((dir / "interaction-data.json").string())
                            && modes.load((dir / "game-modes.json").string()) && missions.load((dir / "mission-data.json").string())
                            && crafting.load(dir.string()) && crafting.match_catalog(catalog) && gathering.load(dir.string())
                            && conversations.load((dir / "conversation-data.json").string())
                            && chests.load((dir / "chest-data.json").string()) && triggers.load((dir / "trigger-data.json").string())
                            && questObjects.load((dir / "quest-objects.json").string())
                            && encounters.load((dir / "encounter-data.json").string())
                            && territories.load((dir / "territory-data.json").string())
                            && fishing.load((dir / "fishing-data.json").string())
                            && housing.load((dir / "housing-data.json").string())
                            && perks.load((dir / "perk-data.json").string());
        if (loaded) {
            quests.bind_missions(missions);
        }
        check(loaded, tag + ": the live game data loads");
        if (!loaded) {
            return false;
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
        opts.missionData = &missions;
        opts.craftingData = &crafting;
        opts.gatheringData = &gathering;
        opts.conversationData = &conversations;
        opts.chestData = &chests;
        opts.triggerData = &triggers;
        opts.questObjectData = &questObjects;
        opts.combatTables = &combatTables;
        opts.encounterData = &encounters;
        opts.territoryData = &territories;
        opts.fishingData = &fishing;
        opts.housingData = &housing;
        opts.perkData = &perks;
        world = std::make_unique<world::World>(clock, store, appearance, opts);
        (void)add_player(store, "76561198000021602", "Phase21NC", kP21qChar, "Phase21NC", state::WorldPosition{1000.0F, 1000.0F, 50.0F});
        const auto row = store.find_character(kP21qChar);
        if (!row) {
            check(false, tag + ": the test character row exists");
            return false;
        }
        const world::EnterResult entered = world->enter(1, sink, kP21qChar, row->personaId);
        check(entered.entity != nullptr, tag + ": the test character enters the world");
        if (entered.entity != nullptr) {
            entered.entity->progression.level = 65;
        }
        return entered.entity != nullptr;
    }

    world::Entity* character() { return world->find_character(kP21qChar); }
};

const json* p21q_row(const json& manifest, const std::string& id) {
    for (const char* list : {"objectives", "missions", "missionTemplates"}) {
        if (!manifest.contains(list)) {
            continue;
        }
        for (const json& row : manifest[list]) {
            if (row.value("id", "") == id) {
                return &row;
            }
        }
    }
    return nullptr;
}





void p21q_run(P21qLive& live, int ticks = 3) {
    for (int i = 0; i < ticks; ++i) {
        live.clock.advance(std::chrono::milliseconds(500));
        live.world->tick();
    }
}

void p21q_move(P21qLive& live, float x, float y) {
    world::Entity* ch = live.character();
    ch->position = state::WorldPosition{x, y, 50.0F};
    ch->positionEstimated = false;
    live.world->quests().moved(*ch);
    p21q_run(live);
}

const world::QuestInstance* p21q_quest(P21qLive& live, const std::string& id) {
    world::Entity* ch = live.character();
    for (const world::QuestInstance& q : ch->quests.active) {
        if (q.objective == id) return &q;
    }
    return nullptr;
}

bool p21q_done(P21qLive& live, const std::string& id, std::size_t index) {
    const world::QuestInstance* q = p21q_quest(live, id);
    if (q == nullptr || index >= q->tasks.size()) return false;
    const auto st = q->tasks[index].state;
    return st == world::quest_state::kComplete || st == world::quest_state::kCompleteActive;
}

void p21q_finish_tasks(P21qLive& live, const std::string& id) {
    const gamedata::QuestObjective* obj = live.quests.objective(id);
    if (obj == nullptr) return;
    for (int round = 0; round < 12 && p21q_quest(live, id) != nullptr; ++round) {
        std::vector<std::string> ids;
        for (const gamedata::QuestNode& node : obj->nodes) {
            if (node.task != gamedata::kNoTask) ids.push_back(live.quests.task(node.task).id);
        }
        world::Entity* ch = live.character();
        (void)live.world->quests().complete_active_tasks(*ch, id, ids);
        p21q_run(live);
        const world::QuestInstance* q = p21q_quest(live, id);
        if (q == nullptr || live.world->quests().ready(*q)) break;
    }
}

void p21q1_reward_skip(const Options&) {
    if (!p21q_have_live_data()) { note("P21Q1: no game data"); return; }
    P21qLive live("soulwarden-p21q1.sqlite");
    if (!live.setup("P21Q1")) return;
    world::QuestSupport support(*live.world);
    const json manifest = support.manifest({});
    if (const char* out = std::getenv("SOULWARDEN_P21Q_MANIFEST_OUT"); out != nullptr && *out != 0) {
        std::ofstream file(out);
        file << manifest.dump();
    }
    for (int n = 1; n <= 9; ++n) {
        std::string id;
        for (const json& row : manifest["objectives"]) {
            const std::string rid = row.value("id", "");
            if (rid.rfind("13_Summer_0" + std::to_string(n) + "_", 0) == 0) id = rid;
        }
        const json* row = id.empty() ? nullptr : p21q_row(manifest, id);
        check(row != nullptr && row->value("supported", false),
              "P21Q1: " + (id.empty() ? "13_Summer_0" + std::to_string(n) : id) + " is supported"
                  + (row != nullptr ? " " + (*row)["blocked"].dump() : std::string{}));
    }
    p21q_move(live, 8871.2F, 4197.9F);
    world::Entity* ch = live.character();
    const std::string id = "13_Summer_01_Welcome";
    check(live.world->quests().grant(*ch, id, "test", 0).ok(), "P21Q1: 13_Summer_01_Welcome granted");
    p21q_finish_tasks(live, id);
    const world::QuestInstance* q = p21q_quest(live, id);
    std::string states;
    if (q != nullptr) {
        for (const auto& st : q->tasks) states += " " + std::to_string(static_cast<int>(st.state));
    }
    const bool selfCompleted = q == nullptr && live.world->quests().conditional(*ch, "13_Summer_01_2023");
    check(selfCompleted || (q != nullptr && live.world->quests().ready(*q)),
          "P21Q1: 13_Summer_01_Welcome is ready for its hand-in or completed itself (states:" + states + ")");
    world::HandInResult handed;
    if (q != nullptr) {
        handed = live.world->quests().hand_in(*ch, q->instance);
        check(handed.ok(), "P21Q1: the hand-in succeeds without the missing reward item (" + handed.detail + ")");
    } else {
        check(selfCompleted, "P21Q1: the self hand-in succeeds without the missing reward item");
    }
    check(p21q_quest(live, id) == nullptr, "P21Q1: 13_Summer_01_Welcome is completed");
    check(selfCompleted || handed.experience > 0 || handed.coin > 0, "P21Q1: the rest of the reward is paid (experience "
          + std::to_string(handed.experience) + ", coin " + std::to_string(handed.coin) + ")");
    check(world::Inventory::count(*ch, "13_Summer_01_QuestReward") == 0, "P21Q1: the missing reward item is not given");
}

void p21q2_weapon_family(const Options&) {
    if (!p21q_have_live_data()) { note("P21Q2: no game data"); return; }
    P21qLive live("soulwarden-p21q2.sqlite");
    if (!live.setup("P21Q2")) return;
    world::QuestSupport support(*live.world);
    const json manifest = support.manifest({});
    const json* row = p21q_row(manifest, "06A_TS_02_ForgeSword");
    check(row != nullptr && row->value("supported", false),
          "P21Q2: 06A_TS_02_ForgeSword is supported" + (row != nullptr ? " " + (*row)["blocked"].dump() : std::string{}));
    p21q_move(live, 9337.0F, 2720.0F);
    world::Entity* ch = live.character();
    const std::string id = "06A_TS_02_ForgeSword";
    check(live.world->quests().grant(*ch, id, "test", 0).ok(), "P21Q2: 06A_TS_02_ForgeSword granted");
    const gamedata::QuestObjective* obj = live.quests.objective(id);
    if (obj == nullptr) return;
    auto index_of = [&](const std::string& taskId, std::uint8_t type) -> std::size_t {
        for (std::size_t i = 0; i < obj->nodes.size(); ++i) {
            if (obj->nodes[i].task == gamedata::kNoTask) continue;
            const gamedata::QuestTask& t = live.quests.task(obj->nodes[i].task);
            if (t.id == taskId && t.type == type) return i;
        }
        return obj->nodes.size();
    };
    const std::size_t craft = index_of("06A_TS_02_ForgeSword_craftRecipe1", gamedata::task_type::kCraftWeaponFamily);
    check(craft < obj->nodes.size(), "P21Q2: the craft-weapon-family task exists");
    // Walk the earlier steps, then craft.
    for (int round = 0; round < 10; ++round) {
        const world::QuestInstance* q = p21q_quest(live, id);
        if (q == nullptr || craft >= q->tasks.size() || q->tasks[craft].state == world::quest_state::kActive || p21q_done(live, id, craft)) break;
        std::vector<std::string> ids;
        for (std::size_t i = 0; i < obj->nodes.size(); ++i) {
            if (i != craft && obj->nodes[i].task != gamedata::kNoTask
                && live.quests.task(obj->nodes[i].task).type != gamedata::task_type::kCraftWeaponFamily) {
                ids.push_back(live.quests.task(obj->nodes[i].task).id);
            }
        }
        (void)live.world->quests().complete_active_tasks(*ch, id, ids);
        p21q_run(live);
    }
    const world::QuestInstance* q = p21q_quest(live, id);
    const bool active = q != nullptr && craft < q->tasks.size() && q->tasks[craft].state == world::quest_state::kActive;
    check(active || p21q_done(live, id, craft), "P21Q2: the craft-weapon-family task is active");
    world::QuestEvent hatchet;
    hatchet.kind = world::QuestEventKind::craft;
    hatchet.keys = {"Procedural_HatchetT2"};
    hatchet.amounts = {1};
    (void)live.world->quests().event(*ch, hatchet);
    check(!p21q_done(live, id, craft), "P21Q2: crafting a hatchet does not credit the sword family task");
    world::QuestEvent sword;
    sword.kind = world::QuestEventKind::craft;
    sword.keys = {"Procedural_LongswordT2"};
    sword.amounts = {1};
    (void)live.world->quests().event(*ch, sword);
    p21q_run(live);
    check(p21q_quest(live, id) == nullptr || p21q_done(live, id, craft), "P21Q2: crafting a sword credits the sword family task");

    std::size_t have = obj->nodes.size();
    for (std::size_t i = 0; i < obj->nodes.size(); ++i) {
        if (obj->nodes[i].task != gamedata::kNoTask
            && live.quests.task(obj->nodes[i].task).type == gamedata::task_type::kHaveItemsWithWeaponFamily) {
            have = i;
            break;
        }
    }
    check(have < obj->nodes.size(), "P21Q2: the have-items-with-weapon-family task exists");
    check(live.world->inventory().give(ch->characterId, "1hSwordT2", 1).ok(), "P21Q2: a sword is given to the bag");
    p21q_run(live);
    check(p21q_quest(live, id) == nullptr || p21q_done(live, id, have),
          "P21Q2: a sword in the bag satisfies the have-items-with-weapon-family task");
}

void p21q3_dungeon_and_kiln(const Options&) {
    if (!p21q_have_live_data()) { note("P21Q3: no game data"); return; }
    P21qLive live("soulwarden-p21q3.sqlite");
    if (!live.setup("P21Q3")) return;
    world::QuestSupport support(*live.world);
    const json manifest = support.manifest({});
    for (const char* id : {"S04_GT_EXPD_RPT_B", "Vector_Kiln_PushQuest"}) {
        const json* row = p21q_row(manifest, id);
        check(row != nullptr && row->value("supported", false),
              std::string("P21Q3: ") + id + " is supported" + (row != nullptr ? " " + (*row)["blocked"].dump() : std::string{}));
    }
    for (const char* id : {"01_SoleSurvivor", "01_SoleSurvivor2", "0699_0102_Barkimedes2_v2", "12_getoffbeach", "S_getoffbeach",
                           "MountRace_ScaleTest_1", "Objective_Artifact_Set2_1hThrowingAxe"}) {
        const json* row = p21q_row(manifest, id);
        check(row != nullptr && !row->value("supported", false), std::string("P21Q3: ") + id + " stays blocked");
    }
    // Vector kiln: refining GypsumOrbBlue stands in for the missing recipe GypsumOrb.
    p21q_move(live, 8871.0F, 7963.0F);
    world::Entity* ch = live.character();
    const std::string kiln = "Vector_Kiln_PushQuest";
    if (p21q_quest(live, kiln) == nullptr) {
        check(live.world->quests().grant(*ch, kiln, "test", 0).ok(), "P21Q3: Vector_Kiln_PushQuest granted");
    }
    const gamedata::QuestObjective* kobj = live.quests.objective(kiln);
    std::size_t craft = kobj != nullptr ? kobj->nodes.size() : 0;
    for (std::size_t i = 0; kobj != nullptr && i < kobj->nodes.size(); ++i) {
        if (kobj->nodes[i].task != gamedata::kNoTask && live.quests.task(kobj->nodes[i].task).type == gamedata::task_type::kRefineRecipe) craft = i;
    }
    check(kobj != nullptr && craft < kobj->nodes.size(), "P21Q3: the kiln craft task exists");
    for (int round = 0; round < 6 && kobj != nullptr; ++round) {
        const world::QuestInstance* q = p21q_quest(live, kiln);
        if (q == nullptr || craft >= q->tasks.size() || q->tasks[craft].state == world::quest_state::kActive || p21q_done(live, kiln, craft)) break;
        std::vector<std::string> ids;
        for (std::size_t i = 0; i < kobj->nodes.size(); ++i) {
            if (i != craft && kobj->nodes[i].task != gamedata::kNoTask) ids.push_back(live.quests.task(kobj->nodes[i].task).id);
        }
        (void)live.world->quests().complete_active_tasks(*ch, kiln, ids);
        p21q_run(live);
    }
    world::QuestEvent refine;
    refine.kind = world::QuestEventKind::refine;
    refine.keys = {"GypsumOrbBlue"};
    refine.amounts = {1};
    (void)live.world->quests().event(*ch, refine);
    p21q_run(live);
    check(p21q_quest(live, kiln) == nullptr || p21q_done(live, kiln, craft),
          "P21Q3: refining GypsumOrbBlue credits the kiln craft task");
}

void p21q4_expedition(const Options&) {
    if (!p21q_have_live_data()) { note("P21Q4: no game data"); return; }
    P21qLive live("soulwarden-p21q4.sqlite");
    if (!live.setup("P21Q4")) return;
    p21q_move(live, 10871.5F, 7910.1F);
    world::Entity* ch = live.character();
    const std::string id = "S04_GT_EXPD_RPT_B";
    if (p21q_quest(live, id) == nullptr) {
        check(live.world->quests().grant(*ch, id, "test", 0).ok(), "P21Q4: S04_GT_EXPD_RPT_B granted");
    } else {
        check(true, "P21Q4: S04_GT_EXPD_RPT_B granted");
    }
    const gamedata::QuestObjective* obj = live.quests.objective(id);
    std::size_t dungeon = obj != nullptr ? obj->nodes.size() : 0;
    for (std::size_t i = 0; obj != nullptr && i < obj->nodes.size(); ++i) {
        if (obj->nodes[i].task != gamedata::kNoTask && live.quests.task(obj->nodes[i].task).type == gamedata::task_type::kCompleteDungeon) dungeon = i;
    }
    check(obj != nullptr && dungeon < obj->nodes.size(), "P21Q4: the complete-dungeon task exists");
    for (int round = 0; round < 6 && obj != nullptr; ++round) {
        const world::QuestInstance* q = p21q_quest(live, id);
        if (q == nullptr || dungeon >= q->tasks.size() || q->tasks[dungeon].state == world::quest_state::kActive || p21q_done(live, id, dungeon)) break;
        std::vector<std::string> ids;
        for (std::size_t i = 0; i < obj->nodes.size(); ++i) {
            if (i != dungeon && obj->nodes[i].task != gamedata::kNoTask) ids.push_back(live.quests.task(obj->nodes[i].task).id);
        }
        (void)live.world->quests().complete_active_tasks(*ch, id, ids);
        p21q_run(live);
    }
    const world::InstanceResult entered = live.world->instances().enter(ch->characterId, "DungeonGreatCleave00", 0);
    check(entered.error == world::InstanceError::none, "P21Q4: the character enters Glacial Tarn");
    ch = live.character();
    const world::Instance* inst = live.world->instances().instance_of(ch->characterId);
    check(inst != nullptr && !inst->expeditionCompleted, "P21Q4: the expedition starts incomplete");
    check(!p21q_done(live, id, dungeon), "P21Q4: the complete-dungeon task waits before the expedition is completed");
    if (inst == nullptr) return;
    const std::uint64_t instId = inst->id;
    const world::SpaceId space = inst->space;
    std::vector<std::string> bosses;
    for (const gamedata::LevelBossEncounter& boss : inst->bossEncounters) bosses.push_back(boss.id);
    note("P21Q4: boss encounters " + std::to_string(bosses.size()));
    auto& puzzles = live.world->instances();
    (void)puzzles.puzzle_action(ch->characterId, "empyrean_flame");
    (void)puzzles.puzzle_action(ch->characterId, "ice_vents");
    for (const std::string& bossId : bosses) {
        inst = live.world->instances().find(instId);
        if (inst == nullptr || inst->expeditionCompleted) break;
        for (const gamedata::LevelBossEncounter& boss : inst->bossEncounters) {
            if (boss.id != bossId) continue;
            world::Entity creature;
            creature.kind = world::EntityKind::creature;
            creature.space = space;
            gamedata::CreatureKind fakeKind;
            fakeKind.id = boss.vitalsId;
            creature.creature.kind = &fakeKind;
            live.world->instances().creature_died(creature);
            if (bossId == "snorok_ice_fist") {
                (void)puzzles.puzzle_action(ch->characterId, "glyph:platform_1");
                (void)puzzles.puzzle_action(ch->characterId, "glyph:platform_2");
                (void)puzzles.puzzle_action(ch->characterId, "glyph:platform_3");
            }
        }
    }
    p21q_run(live);
    inst = live.world->instances().find(instId);
    check(inst != nullptr && inst->expeditionCompleted, "P21Q4: defeating the bosses completes the expedition");
    check(p21q_quest(live, id) == nullptr || p21q_done(live, id, dungeon),
          "P21Q4: completing the expedition completes the complete-dungeon task");
}

} // namespace

std::vector<Case> phase21q_cases() {
    return {
        {"P21Q1", "Phase 21Q: missing reward items are skipped for 13_Summer_01-09", p21q1_reward_skip},
        {"P21Q2", "Phase 21Q: weapon-family craft and bag evaluators", p21q2_weapon_family},
        {"P21Q3", "Phase 21Q: kiln recipe stand-in and rows left blocked", p21q3_dungeon_and_kiln},
        {"P21Q4", "Phase 21Q: complete-dungeon evaluator", p21q4_expedition},
    };
}

} // namespace soulwarden::backend::tests

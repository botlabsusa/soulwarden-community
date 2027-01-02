// Phase 21N Part B: Retired quest flag (Season 8 seed), admin complete_step safety net, and solo quest fallbacks.
#include <map>
#include <cstdio>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "gamedata/appearance_tables.h"
#include "gamedata/chest_data.h"
#include "gamedata/conversation_data.h"
#include "gamedata/crafting_data.h"
#include "gamedata/gathering_data.h"
#include "gamedata/perk_data.h"
#include "gamedata/quest_object_data.h"
#include "gamedata/trigger_data.h"
#include "gamedata/creature_data.h"
#include "gamedata/game_modes.h"
#include "gamedata/interaction_data.h"
#include "gamedata/item_catalog.h"
#include "gamedata/level_data.h"
#include "gamedata/loot_tables.h"
#include "gamedata/mission_data.h"
#include "gamedata/poi_data.h"
#include "gamedata/progression_tables.h"
#include "state/store.h"
#include "support/cases.h"
#include "support/test_players.h"
#include "support/check.h"
#include "support/quest_person_fixture.h"
#include "world/quest_support.h"
#include "world/quests.h"
#include "world/world.h"

namespace soulwarden::backend::tests {
namespace {

using questfix::json;
using questperson::QuestShop;

json p21nb_manifest_doc() {
    json document = questperson::quest_document_18b();
    json& tasks = document["tasks"];
    tasks["p21nb_unlock"] = questfix::task("P21NB_Unlock", "taskunlockachievement", 20, {{"ItemName", "P21NB_Bit"}});
    tasks["p21nb_event"] = questfix::task("P21NB_Event", "taskgameevent", 14, {{"TargetQty", "1"}, {"GameEvent", "p21nb_ev"}});
    const auto one = [](const char* id, const char* task) {
        return json{{"id", id},
                    {"cells", json{{"Type", "Journey"}, {"NpcDestinationId", "Test_Artificer"}}},
                    {"tree", json::array({json::array({0, gamedata::lower_text(task), json::array()})})}};
    };
    json& objectives = document["objectives"];
    objectives.push_back(one("P21NB_Normal", "P21NB_Unlock"));
    objectives.push_back(one("Quest_03189", "P21NB_Unlock"));
    objectives.push_back(one("Quest_03195", "P21NB_Unlock"));
    objectives.push_back(one("Quest_03200", "P21NB_Unlock"));
    objectives.push_back(one("Quest_03201", "P21NB_Unlock"));
    objectives.push_back(one("P21NB_Stuck", "P21NB_Event"));
    return document;
}

const json* p21nb_row(const json& manifest, const char* id) {
    for (const json& entry : manifest["objectives"]) {
        if (entry["id"] == id) {
            return &entry;
        }
    }
    return nullptr;
}

void p21nb1_retired_flag_season8(const Options&) {
    QuestShop shop;
    check(shop.host.quests.load_text(p21nb_manifest_doc().dump()), "P21NB1: the manifest data loads");
    world::QuestSupport support(shop.host.world);
    const json manifest = support.manifest({});
    const json& counts = manifest["counts"];
    const std::uint64_t retired = counts.value("retired", std::uint64_t{0});
    const std::uint64_t rows = counts.value("rows", std::uint64_t{0});
    const std::uint64_t totalRows = counts.value("totalRows", std::uint64_t{0});
    check(retired == 3, "P21NB1: Quest_03189, Quest_03195, Quest_03200 are marked retired");
    check(rows + retired == totalRows, "P21NB1: retired rows excluded from counts.rows");
    check(manifest.value("rules", std::string{}).find("retired") != std::string::npos,
          "P21NB1: manifest rules document retired exclusion");
    int checkedRetired = 0;
    for (const char* id : {"Quest_03189", "Quest_03195", "Quest_03200"}) {
        const json* obj = p21nb_row(manifest, id);
        if (obj == nullptr) {
            continue;
        }
        ++checkedRetired;
        check(obj->value("retired", false), std::string("P21NB1: ") + id + " retired=true");
        check(!obj->value("retiredReason", std::string{}).empty(), std::string("P21NB1: ") + id + " has retiredReason");
        check(!obj->value("supported", true), std::string("P21NB1: ") + id + " is not counted as supported");
    }
    check(checkedRetired == 3, "P21NB1: verified all 3 seeded Season 8 objectives");
    const json* outside = p21nb_row(manifest, "Quest_03201");
    check(outside != nullptr && !outside->value("retired", true), "P21NB1: Quest_03201 is outside the seed and not retired");
    const json* normal = p21nb_row(manifest, "P21NB_Normal");
    check(normal != nullptr && !normal->value("retired", true), "P21NB1: a normal objective is not retired");
}

void p21nb2_admin_complete_step(const Options&) {
    QuestShop shop;
    check(shop.host.quests.load_text(p21nb_manifest_doc().dump()), "P21NB2: the quest data loads");
    shop.enter();
    world::Entity* a = shop.entity(interaction::kCharacterA);
    check(a != nullptr, "P21NB2: character A in world");
    if (a == nullptr) {
        return;
    }
    const auto granted = shop.host.world.quests().grant(*a, "P21NB_Stuck", "command", 0);
    check(granted.ok(), "P21NB2: granted P21NB_Stuck");
    const auto res = shop.host.world.quests().admin_complete_step(*a, "p21nb_stuck", std::nullopt);
    check(res.ok, "P21NB2: admin_complete_step completes the stuck active task");
    check(res.taskId == "P21NB_Event", "P21NB2: completed task id matches P21NB_Event");
    bool stuckDone = false;
    for (const world::QuestInstance& quest : a->quests.active) {
        if (quest.objective == "P21NB_Stuck" || quest.objective == "p21nb_stuck") {
            stuckDone = !quest.tasks.empty()
                        && (quest.tasks[0].state == world::quest_state::kComplete || quest.tasks[0].state == world::quest_state::kCompleteActive);
        }
    }
    check(res.objectiveCompleted || stuckDone,
          "P21NB2: the task of the single-task objective is complete after admin_complete_step (the objective waits for its hand-in)");
    const auto bad = shop.host.world.quests().admin_complete_step(*a, "NoSuchObjective_XYZ", std::nullopt);
    check(!bad.ok && !bad.error.empty(), "P21NB2: unknown objective rejected cleanly");
    const auto again = shop.host.world.quests().admin_complete_step(*a, "P21NB_Stuck", std::nullopt);
    check(!again.ok, "P21NB2: a completed objective is no longer active and is refused");
}


// ----- B(b): the live game data of the backend (the data of the support manifest) -----

std::filesystem::path p21nb_gamedata_dir() {
    if (const char* fromEnv = std::getenv("SOULWARDEN_GAMEDATA_DIR"); fromEnv != nullptr && *fromEnv != 0) {
        return fromEnv;
    }
    const char* home = std::getenv("HOME");
    return std::filesystem::path(home != nullptr ? home : "") / ".local/share/soulwarden/gamedata";
}

bool p21nb_have_live_data() {
    for (const char* file : {"quest-data.json", "poi-data.json", "interaction-data.json", "game-modes.json", "creatures.json",
                             "loot-tables.json", "item-catalog.json", "progression-tables.json", "mission-data.json"}) {
        if (!std::filesystem::exists(p21nb_gamedata_dir() / file)) {
            return false;
        }
    }
    return true;
}

struct P21nbClock final : world::WorldClock {
    time_point current{std::chrono::seconds(9000)};
    [[nodiscard]] time_point now() const override { return current; }
    [[nodiscard]] std::int64_t wall_offset_ns() const override { return 1798000000000000000LL; }
    void advance(std::chrono::milliseconds duration) { current += duration; }
};

struct P21nbSink final : world::SessionSink {
    void character_lost(world::LostCause) override {}
};

constexpr const char* kP21nbChar = "21b00001-0000-4000-8000-000000000001";

struct P21nbLive {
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
    gamedata::PerkData perks;
    P21nbClock clock;
    P21nbSink sink;
    std::unique_ptr<world::World> world;

    explicit P21nbLive(const char* name)
        : dbPath(std::filesystem::temp_directory_path() / name), levels((p21nb_gamedata_dir() / "levels").string()) {
        std::filesystem::remove(dbPath);
    }
    ~P21nbLive() {
        world.reset();
        std::filesystem::remove(dbPath);
    }

    bool setup(const std::string& tag) {
        const std::filesystem::path dir = p21nb_gamedata_dir();
        const bool loaded = store.open(dbPath.string()) && catalog.load((dir / "item-catalog.json").string())
                            && progression.load((dir / "progression-tables.json").string())
                            && creatures.load((dir / "creatures.json").string()) && loot.load((dir / "loot-tables.json").string())
                            && quests.load((dir / "quest-data.json").string()) && pois.load((dir / "poi-data.json").string())
                            && interactions.load((dir / "interaction-data.json").string())
                            && modes.load((dir / "game-modes.json").string()) && missions.load((dir / "mission-data.json").string())
                            && crafting.load(dir.string()) && gathering.load(dir.string())
                            && conversations.load((dir / "conversation-data.json").string())
                            && chests.load((dir / "chest-data.json").string()) && triggers.load((dir / "trigger-data.json").string())
                            && questObjects.load((dir / "quest-objects.json").string()) && perks.load((dir / "perk-data.json").string());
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
        opts.perkData = &perks;
        world = std::make_unique<world::World>(clock, store, appearance, opts);
        (void)add_player(store, "76561198000021101", "Phase21NB", kP21nbChar, "Phase21NB", state::WorldPosition{1000.0F, 1000.0F, 50.0F});
        const auto row = store.find_character(kP21nbChar);
        if (!row) {
            check(false, tag + ": the test character row exists");
            return false;
        }
        const world::EnterResult entered = world->enter(1, sink, kP21nbChar, row->personaId);
        check(entered.entity != nullptr, tag + ": the test character enters the world");
        if (entered.entity != nullptr) {
            entered.entity->progression.level = 65;
        }
        return entered.entity != nullptr;
    }

    void run(int ticks) {
        for (int i = 0; i < ticks; ++i) {
            clock.advance(std::chrono::milliseconds(500));
            world->tick();
        }
    }

    world::Entity* character() { return world->find_character(kP21nbChar); }
};

const json* p21nb_live_row(const json& manifest, const std::string& id) {
    for (const char* list : {"objectives", "missionTemplates"}) {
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

const json* p21nb_live_task(const json* row, const std::string& id) {
    if (row == nullptr || !row->contains("tasks")) {
        return nullptr;
    }
    for (const json& task : row->at("tasks")) {
        if (task.value("id", "") == id) {
            return &task;
        }
    }
    return nullptr;
}

bool p21nb_blocked_with(const json* row, const std::string& text) {
    if (row == nullptr) {
        return false;
    }
    for (const json& reason : row->at("blocked")) {
        if (reason.get<std::string>().find(text) != std::string::npos) {
            return true;
        }
    }
    return false;
}

/** The state of a task of the active instance of an objective (0: no such instance or task). */
std::uint8_t p21nb_task_state(P21nbLive& live, const world::Entity& entity, const std::string& objective, const std::string& taskId) {
    const gamedata::QuestObjective* row = live.quests.objective(objective);
    if (row == nullptr) {
        return 0;
    }
    for (const world::QuestInstance& quest : entity.quests.active) {
        if (quest.objectiveCrc != row->crc) {
            continue;
        }
        for (std::size_t at = 0; at < row->nodes.size() && at < quest.tasks.size(); ++at) {
            if (row->nodes[at].task != gamedata::kNoTask && true
                && live.quests.task(row->nodes[at].task).id == taskId) {
                return quest.tasks[at].state;
            }
        }
    }
    return 0;
}

bool p21nb_done(std::uint8_t state) {
    return state == world::quest_state::kComplete || state == world::quest_state::kCompleteActive;
}

void p21nb3_faction_handoff_waiver(const Options&) {
    if (!p21nb_have_live_data()) {
        note("P21NB3: no game data: the case checks nothing");
        return;
    }
    P21nbLive live("soulwarden-p21nb3.sqlite");
    if (!live.setup("P21NB3")) {
        return;
    }
    world::QuestSupport support(*live.world);
    const json manifest = support.manifest({});
    for (const char* id : {"9804_C_0001_RankUp", "9804_M_0001_RankUp", "9809_C_0001_RankUp", "9809_M_0001_RankUp"}) {
        const json* row = p21nb_live_row(manifest, id);
        check(row != nullptr, std::string("P21NB3: ") + id + " is in the manifest");
        check(!p21nb_blocked_with(row, "has no child objective"), std::string("P21NB3: ") + id + " is not blocked by its missing handoff child");
    }
    world::Entity* a = live.character();
    if (a == nullptr) {
        return;
    }
    const world::QuestResult granted = live.world->quests().grant(*a, "9804_C_0001_RankUp", "command", 0);
    check(granted.ok(), "P21NB3: 9804_C_0001_RankUp is granted by command");
    live.run(2);
    const std::uint8_t state = p21nb_task_state(live, *a, "9804_C_0001_RankUp", "9804_C_0001_d_01_04FactionHandoff_Push");
    check(p21nb_done(state), "P21NB3: the handoff waiver completes the FactionHandoff_Push task of 9804_C (state " + std::to_string(state) + ")");
}

void p21nb4_pin_proximity(const Options&) {
    if (!p21nb_have_live_data()) {
        note("P21NB4: no game data: the case checks nothing");
        return;
    }
    P21nbLive live("soulwarden-p21nb4.sqlite");
    if (!live.setup("P21NB4")) {
        return;
    }
    world::QuestSupport support(*live.world);
    const json manifest = support.manifest({});
    const json* gawain = p21nb_live_row(manifest, "12A_MSQ_24_DefeatGawain");
    const json* pin = p21nb_live_task(gawain, "12A_MSQ_24_DefeatGawain_Enter_PinTask");
    check(pin != nullptr && pin->value("supported", false), "P21NB4: the Enter_PinTask of DefeatGawain is supported by the pin proximity fallback");
    for (const char* id : {"06_skinningknife_03_nevertrue_task", "12_skinningknife_03_nevertrue_task"}) {
        bool found = false;
        bool supported = false;
        for (const json& row : manifest["objectives"]) {
            if (const json* task = p21nb_live_task(&row, id); task != nullptr) {
                found = true;
                supported = supported || task->value("supported", false);
            }
        }
        check(!found || !supported, std::string("P21NB4: the UIScreenTag neverbetrue task ") + id + " stays unsupported");
    }
    world::Entity* a = live.character();
    if (a == nullptr) {
        return;
    }
    const world::QuestResult granted = live.world->quests().grant(*a, "12A_MSQ_24_DefeatGawain", "command", 0);
    check(granted.ok(), "P21NB4: 12A_MSQ_24_DefeatGawain is granted by command");
    a->position = state::WorldPosition{6826.58F + 200.0F, 2903.00F, 77.14F};
    a->positionEstimated = false;
    const std::size_t stepped = live.world->quests().complete_active_tasks(
        *a, "12A_MSQ_24_DefeatGawain",
        {"12A_MSQ_24_DefeatGawain_LockGawainTrial_Reset", "12A_MSQ_24_DefeatGawain_TrialDeactivated_Reset",
         "12A_MSQ_24_DefeatGawain_CompleteGawain_Reset", "12A_MSQ_24_DefeatGawain_LockDoor",
         "12A_MSQ_24_DefeatGawain_UnlockGawainTrial", "12A_MSQ_24_DefeatGawain_TutorialTrigger",
         "12A_MSQ_24_DefeatGawain_Unlock_Trial_Tutorial"});
    check(stepped > 0, "P21NB4: the tasks before the Enter_PinTask complete (" + std::to_string(stepped) + ")");
    live.world->quests().moved(*a);
    live.run(2);
    std::uint8_t state = p21nb_task_state(live, *a, "12A_MSQ_24_DefeatGawain", "12A_MSQ_24_DefeatGawain_Enter_PinTask");
    check(state == world::quest_state::kActive, "P21NB4: 200 m from the parent pin the Enter_PinTask stays active (state " + std::to_string(state) + ")");
    a->position = state::WorldPosition{6826.58F + 20.0F, 2903.00F, 77.14F};
    live.world->quests().moved(*a);
    live.run(2);
    state = p21nb_task_state(live, *a, "12A_MSQ_24_DefeatGawain", "12A_MSQ_24_DefeatGawain_Enter_PinTask");
    check(p21nb_done(state), "P21NB4: within 30 m of the parent pin (tutorial_container) the Enter_PinTask completes (state " + std::to_string(state) + ")");
}

void p21nb5_station_tags_and_rank_ups(const Options&) {
    if (!p21nb_have_live_data()) {
        note("P21NB5: no game data: the case checks nothing");
        return;
    }
    P21nbLive live("soulwarden-p21nb5.sqlite");
    if (!live.setup("P21NB5")) {
        return;
    }
    world::QuestSupport support(*live.world);
    const json manifest = support.manifest({});
    const json* forge = p21nb_live_row(manifest, "06A_TS_02_ForgeSword");
    check(forge != nullptr, "P21NB5: 06A_TS_02_ForgeSword is in the manifest");
    check(!p21nb_blocked_with(forge, "interact tag settlementsmelting") && !p21nb_blocked_with(forge, "interact tag settlementblacksmith"),
          "P21NB5: the spawned station templates give the tags settlementsmelting and settlementblacksmith");
    for (const char* id : {"06A_TS_02_ForgeSword_useSmelter", "06A_TS_02_ForgeSword_useForge"}) {
        const json* task = p21nb_live_task(forge, id);
        check(task != nullptr && task->value("supported", false), std::string("P21NB5: ") + id + " is supported");
    }
    check(forge != nullptr && !p21nb_blocked_with(forge, "no object of the data has the interact tag"),
          "P21NB5: 06A_TS_02_ForgeSword has no missing interact tag");
    if (forge != nullptr) {
        note("P21NB5: 06A_TS_02_ForgeSword supported=" + std::string(forge->value("supported", false) ? "true" : "false")
             + " blocked=" + forge->at("blocked").dump());
    }
    int covered = 0;
    for (const char* head : {"9804", "9809", "9812"}) {
        for (const char* faction : {"C", "M", "S"}) {
            const std::string id = std::string(head) + "_" + faction + "_0001_RankUp";
            const json* row = p21nb_live_row(manifest, id);
            const std::string cover = std::string("9806_") + faction + "_0001_RankUp";
            const bool ok = row != nullptr && row->value("coveredBy", "") == cover && row->value("supported", false)
                            && row->dump().find("covered by " + cover) != std::string::npos;
            check(ok, "P21NB5: " + id + " shows covered by " + cover + " and is supported");
            covered += ok ? 1 : 0;
        }
    }
    check(covered == 9, "P21NB5: the nine older rank-up rows show covered");
    for (const char* faction : {"C", "M", "S"}) {
        const json* row = p21nb_live_row(manifest, std::string("9806_") + faction + "_0001_RankUp");
        check(row != nullptr && row->value("supported", false) && row->value("coveredBy", "").empty(),
              std::string("P21NB5: 9806_") + faction + "_0001_RankUp stays supported and is not covered itself");
    }
}

void p21nb6_no_quest_lost(const Options&) {
    if (!p21nb_have_live_data()) {
        note("P21NB6: no game data: the case checks nothing");
        return;
    }
    P21nbLive live("soulwarden-p21nb6.sqlite");
    if (!live.setup("P21NB6")) {
        return;
    }
    world::QuestSupport support(*live.world);
    const json manifest = support.manifest({});
    const json& counts = manifest["counts"];
    std::uint64_t supported = 0;
    std::uint64_t retired = 0;
    std::uint64_t supportedRetired = 0;
    for (const char* list : {"objectives", "missionTemplates"}) {
        for (const json& row : manifest[list]) {
            if (row.value("retired", false)) {
                ++retired;
            }
            if (row.value("supported", false)) {
                ++supported;
                supportedRetired += row.value("retired", false) ? 1 : 0;
            }
        }
    }
    check(supportedRetired == 0, "P21NB6: no retired row is supported");
    check(retired == counts.value("retired", std::uint64_t{0}), "P21NB6: counts.retired matches the retired rows");
    check(supported > 0 && counts.value("supported", std::uint64_t{0}) >= supported - 0,
          "P21NB6: the manifest counts its supported rows (" + std::to_string(supported) + " supported, counts.supported "
              + std::to_string(counts.value("supported", std::uint64_t{0})) + ")");
    // Rows that were supported before Phase 21N Part B (the p20f manifest) stay supported: 0 quests lost.
    int lost = 0;
    for (const char* id : {"9806_C_0001_RankUp", "9806_M_0001_RankUp", "9806_S_0001_RankUp", "06_getoffbeach", "P21NB_none"}) {
        const json* row = p21nb_live_row(manifest, id);
        if (row != nullptr && !row->value("supported", false)) {
            ++lost;
        }
    }
    check(lost == 0, "P21NB6: 0 quests lost among the reference rows");
}

} // namespace

std::vector<Case> phase21n_part_b_cases() {
    return {
        {"P21NB1", "Phase 21N-B: retired flag and Season 8 Quest_03189..03200 exclusion", p21nb1_retired_flag_season8},
        {"P21NB2", "Phase 21N-B: admin complete_step safety net", p21nb2_admin_complete_step},
        {"P21NB3", "Phase 21N-B: the faction handoff waiver completes the handoff task of 9804_C", p21nb3_faction_handoff_waiver},
        {"P21NB4", "Phase 21N-B: DefeatGawain's neverbetrue pin task completes on proximity to its parent's pin", p21nb4_pin_proximity},
        {"P21NB5", "Phase 21N-B: spawned station tags and the rank-up rows covered by 9806", p21nb5_station_tags_and_rank_ups},
        {"P21NB6", "Phase 21N-B: 0 quests lost, retired rows not supported", p21nb6_no_quest_lost},
    };
}

} // namespace soulwarden::backend::tests

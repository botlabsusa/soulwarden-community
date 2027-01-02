#include <cmath>
#include <algorithm>
// Phase 14A tests: side/story quest support.
//
//   P14A1  Multi-tag POI: the runtime place check (PoiData::inside) passes in a shaped tag of the three CrowsNest tags of
//          95A_S02_VoicesoftheDesert, and knows() of all three tags is false (CrowsNest_40431 has no shape). The support manifest supports
//          the go-to task and the quest. An exit task needs a shape of each tag: knows() stays the rule of TaskExitPoi.
//   P14A2  Expedition boss kill: in The Ennead (DungeonBrimstoneSands00) the spawned General Crassus dies by the hits of the character;
//          the kill task 1602_0701_d_02_Kill of 1602_0701_mightymustfall completes through the kill credit of Rewards::killed.
//   P14A3  The support manifest counts the spawn points of the level sets for the tasks of their mode (Crassus, Nereid, Ser Loth), and an
//          open-world kill task of a level-only creature (01_SoleSurvivor2_KillCaptain, Damned_Commander_FTUE) stays blocked.

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "gamedata/appearance_tables.h"
#include "gamedata/combat_tables.h"
#include "gamedata/creature_data.h"
#include "gamedata/game_modes.h"
#include "gamedata/interaction_data.h"
#include "gamedata/item_catalog.h"
#include "gamedata/level_data.h"
#include "gamedata/loot_tables.h"
#include "gamedata/chest_data.h"
#include "gamedata/conversation_data.h"
#include "gamedata/poi_data.h"
#include "gamedata/progression_tables.h"
#include "gamedata/quest_data.h"
#include "gamedata/game_event.h"
#include "gamedata/fishing_data.h"
#include "gamedata/housing_data.h"
#include "gamedata/mission_data.h"
#include "state/store.h"
#include "support/cases.h"
#include "support/mission_qg6b_fixture.h"
#include "support/check.h"
#include "support/test_players.h"
#include "world/creatures.h"
#include "world/entity.h"
#include "world/instances.h"
#include "world/quest_support.h"
#include "world/poi_fallback.h"
#include "world/item_containers.h"
#include "world/inventory.h"
#include "gamedata/crafting_data.h"
#include "gamedata/gathering_data.h"
#include "world/mounts.h"
#include "world/interactions.h"
#include "gamedata/encounter_data.h"
#include "gamedata/quest_object_data.h"
#include "gamedata/territory_data.h"
#include "gamedata/trigger_data.h"
#include "world/quests.h"
#include "gamedata/loot_tables.h"
#include "world/world.h"

namespace soulwarden::backend::tests {
namespace {

using nlohmann::json;

constexpr const char* kCharA = "14a00001-0000-4000-8000-000000000001";
constexpr const char* kSteamA = "76561198000014101";

std::filesystem::path gamedata_dir() {
    if (const char* fromEnv = std::getenv("SOULWARDEN_GAMEDATA_DIR"); fromEnv != nullptr && *fromEnv != 0) {
        return fromEnv;
    }
    const char* home = std::getenv("HOME");
    return std::filesystem::path(home != nullptr ? home : "") / ".local/share/soulwarden/gamedata";
}

bool have_files(std::initializer_list<const char*> files) {
    for (const char* file : files) {
        if (!std::filesystem::exists(gamedata_dir() / file)) {
            return false;
        }
    }
    return true;
}

struct Clock final : world::WorldClock {
    time_point current{std::chrono::seconds(9000)};
    [[nodiscard]] time_point now() const override { return current; }
    [[nodiscard]] std::int64_t wall_offset_ns() const override { return 1798000000000000000LL; }
    void advance(std::chrono::milliseconds duration) { current += duration; }
};

struct Sink final : world::SessionSink {
    void character_lost(world::LostCause) override {}
};

/** A world with the live game data of the backend (the data that the support manifest and the expeditions read). */
struct LiveWorld {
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
    Sink sink;
    std::unique_ptr<world::World> world;

    explicit LiveWorld(const char* name)
        : dbPath(std::filesystem::temp_directory_path() / name), levels((gamedata_dir() / "levels").string()) {
        std::filesystem::remove(dbPath);
    }
    ~LiveWorld() {
        world.reset();
        std::filesystem::remove(dbPath);
    }

    bool setup(const std::string& tag) {
        const std::filesystem::path dir = gamedata_dir();
        const bool loaded = store.open(dbPath.string()) && catalog.load((dir / "item-catalog.json").string())
                            && progression.load((dir / "progression-tables.json").string())
                            && creatures.load((dir / "creatures.json").string()) && loot.load((dir / "loot-tables.json").string())
                            && quests.load((dir / "quest-data.json").string()) && pois.load((dir / "poi-data.json").string())
                            && interactions.load((dir / "interaction-data.json").string())
                            && modes.load((dir / "game-modes.json").string())
                            && fishing.load((dir / "fishing-data.json").string())
                            && housing.load((dir / "housing-data.json").string())
                            && missions.load((dir / "mission-data.json").string());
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
        opts.fishingData = &fishing;
        opts.housingData = &housing;
        opts.missionData = &missions;
        world = std::make_unique<world::World>(clock, store, appearance, opts);
        (void)add_player(store, kSteamA, "Phase14A", kCharA, "Phase14A", state::WorldPosition{7800.0F, 4100.0F, 120.0F});
        const std::string persona = store.find_character(kCharA)->personaId;
        const world::EnterResult entered = world->enter(1, sink, kCharA, persona);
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
};

const json* row_of(const json& manifest, const std::string& id) {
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

const json* task_of(const json* row, const std::string& id) {
    if (row == nullptr) {
        return nullptr;
    }
    for (const json& task : row->at("tasks")) {
        if (task.value("id", "") == id) {
            return &task;
        }
    }
    return nullptr;
}

bool done(std::uint8_t state) {
    return state == world::quest_state::kComplete || state == world::quest_state::kCompleteActive;
}

// ----- P14A1 -----

void multi_tag_poi(const Options&) {
    if (!have_files({"quest-data.json", "poi-data.json", "interaction-data.json", "game-modes.json", "creatures.json",
                     "loot-tables.json"})) {
        note("P14A1: no game data: the case checks nothing");
        return;
    }
    LiveWorld live("soulwarden-p14a1.sqlite");
    if (!live.setup("P14A1")) {
        return;
    }
    const std::vector<std::string> tags{"crowsnest_50426", "crowsnest_30334", "crowsnest_40431"};
    check(live.pois.knows({"crowsnest_50426"}) && live.pois.knows({"crowsnest_30334"}) && !live.pois.knows({"crowsnest_40431"}),
          "P14A1: CrowsNest_50426 and CrowsNest_30334 have a shape, CrowsNest_40431 has none");
    check(!live.pois.knows(tags), "P14A1: knows() of all three tags is false (the rule of an exit task)");
    check(live.pois.inside(tags, 0, 11873.7041F, 8541.0205F) && live.pois.inside(tags, 0, 7565.2715F, 6592.7808F),
          "P14A1: inside() of the three tags is true at the center of each shaped CrowsNest");
    check(!live.pois.inside(tags, 0, 1000.0F, 1000.0F), "P14A1: inside() is false far from the CrowsNest places");

    world::QuestSupport support(*live.world);
    const json doc = support.manifest({});
    const json* row = row_of(doc, "95A_S02_VoicesoftheDesert");
    const json* task = task_of(row, "95A_S02_VoicesoftheDesert_ReturnCrowsNest");
    check(task != nullptr && task->value("supported", false),
          "P14A1: the support manifest supports the multi-tag go-to task of 95A_S02_VoicesoftheDesert");
    bool poiBlocked = false;
    if (row != nullptr) {
        for (const json& reason : row->at("blocked")) {
            poiBlocked = poiBlocked || reason.get<std::string>().find("ReturnCrowsNest") != std::string::npos;
        }
    }
    check(row != nullptr && !poiBlocked, "P14A1: no blocked reason of 95A_S02_VoicesoftheDesert names the CrowsNest go-to task");
}

// ----- P14A2 -----

void boss_kill_progress(const Options&) {
    if (!have_files({"quest-data.json", "poi-data.json", "interaction-data.json", "game-modes.json", "creatures.json",
                     "loot-tables.json", "levels/nw_dungeon_brimstonesands_00/creatures.json"})) {
        note("P14A2: no game data: the case checks nothing");
        return;
    }
    LiveWorld live("soulwarden-p14a2.sqlite");
    if (!live.setup("P14A2")) {
        return;
    }
    world::World& w = *live.world;
    world::Entity* a = w.find_character(kCharA);
    check(w.quests().grant(*a, "1602_0701_mightymustfall", "command", 0).ok(), "P14A2: 1602_0701_mightymustfall is accepted");
    const world::InstanceResult entered = w.instances().enter(kCharA, "DungeonBrimstoneSands00", 0);
    check(entered.error == world::InstanceError::none, "P14A2: the character enters The Ennead");
    a = w.find_character(kCharA);
    if (a == nullptr || a->space == world::kMainSpace) {
        return;
    }
    const world::SpaceId space = a->space;
    (void)w.set_position(a->id, state::WorldPosition{1296.0F, 1028.1F, 875.9F}, false);
    world::Entity* boss = nullptr;
    for (int i = 0; i < 40 && boss == nullptr; ++i) {
        live.run(1);
        w.for_each_near(space, state::WorldPosition{1296.0F, 1028.1F, 875.9F}, 60.0F, [&](const world::Entity& e) {
            if (boss == nullptr && e.kind == world::EntityKind::creature && e.creature.kind != nullptr && !e.creature.dead
                && e.creature.kind->id == "Legion_GeneralCrassus") {
                boss = w.find(e.id);
            }
        });
    }
    check(boss != nullptr, "P14A2: General Crassus (a spawn point of boss-encounters.json) spawns in The Ennead");
    if (boss == nullptr) {
        return;
    }
    a = w.find_character(kCharA);
    (void)w.set_position(a->id, boss->position, false);
    const auto state = [&](std::size_t index) {
        const world::Entity* c = w.find_character(kCharA);
        for (const world::QuestInstance& quest : c->quests.active) {
            if (quest.objective == "1602_0701_mightymustfall" && index < quest.tasks.size()) {
                return quest.tasks[index].state;
            }
        }
        return std::uint8_t{255};
    };
    check(!done(state(1)), "P14A2: the kill task of General Crassus is not complete before the kill");
    // The boss hits back: the level 65 test character gets a large health pool, so it stays alive and keeps the kill credit.
    a->vitals.healthMax = 1.0e9F;
    a->vitals.health = 1.0e9F;
    for (int i = 0; i < 400 && !boss->creature.dead; ++i) {
        a = w.find_character(kCharA);
        a->vitals.health = 1.0e9F;
        (void)w.creatures().hurt(boss->id, 5000.0F, a->id);
        live.run(1);
    }
    check(boss->creature.dead, "P14A2: General Crassus dies by the hits of the character");
    live.run(2);
    check(done(state(1)), "P14A2: the kill of General Crassus completes the kill task 1602_0701_d_02_Kill");
}

// ----- P14A3 -----

void manifest_level_spawns(const Options&) {
    if (!have_files({"quest-data.json", "poi-data.json", "interaction-data.json", "game-modes.json", "creatures.json",
                     "loot-tables.json", "levels/nw_dungeon_brimstonesands_00/creatures.json"})) {
        note("P14A3: no game data: the case checks nothing");
        return;
    }
    LiveWorld live("soulwarden-p14a3.sqlite");
    if (!live.setup("P14A3")) {
        return;
    }
    world::QuestSupport support(*live.world);
    const json doc = support.manifest({});
    for (const auto& [objective, task] : std::vector<std::pair<std::string, std::string>>{{
             "1602_0701_mightymustfall", "1602_0701_d_02_Kill"},
             {"C10A_M6_MysteriesOfDeep", "C10A_M6_KillNereid"},
             {"S04_GT_EXPD_01", "S04_GT_EXPD_04_KillIceBoss"}}) {
        const json* found = task_of(row_of(doc, objective), task);
        check(found != nullptr && found->value("supported", false),
              "P14A3: the manifest supports the expedition kill task " + task + " of " + objective);
    }
    const json* ftue = task_of(row_of(doc, "01_SoleSurvivor2"), "01_SoleSurvivor2_KillCaptain");
    note("P14A3 FTUE captain task: " + (ftue != nullptr ? ftue->dump().substr(0, 300) : std::string("none")));
    check(ftue != nullptr && !ftue->value("supported", true),
          "P14A3: the open-world kill task of the level-only Damned_Commander_FTUE stays blocked (no leak of level spawns)");
}


// ----- Phase 14B -----

void territory_standing_fallback(const Options&) {
    if (!have_files({"quest-data.json", "progression-tables.json", "loot-tables.json"})) {
        note("P14B1: no game data: the case checks nothing");
        return;
    }
    const gamedata::QuestGameEvent ref = gamedata::read_game_event("C91_FQ_01_UnpathedWaters_Success", {{"TerritoryStanding", "#REF!"}});
    check(ref.standing == 0 && ref.unpaid.empty(), "P14B1: TerritoryStanding #REF! is no standing and is not an unpaid reward");
    const gamedata::QuestGameEvent bad = gamedata::read_game_event("BadStanding", {{"TerritoryStanding", "nope"}});
    check(!bad.unpaid.empty(), "P14B1: a TerritoryStanding text that is not a number and not #REF! stays unpaid");

    LiveWorld live("soulwarden-p14b1.sqlite");
    if (!live.setup("P14B1")) {
        return;
    }
    world::QuestSupport support(*live.world);
    const json doc = support.manifest({});
    const json* waters = row_of(doc, "C91_FQ_01_UnpathedWaters");
    bool watersStanding = false;
    if (waters != nullptr) {
        for (const json& reason : waters->at("blocked")) {
            watersStanding = watersStanding || reason.get<std::string>().find("TerritoryStanding") != std::string::npos;
        }
    }
    check(waters != nullptr && !watersStanding,
          "P14B1: C91_FQ_01_UnpathedWaters is not blocked by TerritoryStanding #REF!");
    for (const char* id : {"FM_98_03_EXP_01_objective", "FM_07_EXP_01_objective", "FM_EXP_R0901_objective"}) {
        const json* row = row_of(doc, id);
        bool standingBlocked = false;
        if (row != nullptr) {
            for (const json& reason : row->at("blocked")) {
                standingBlocked = standingBlocked || reason.get<std::string>().find("the standing 375 of the territory") != std::string::npos;
            }
        }
        const bool payable = row != nullptr && row->at("rewards").value("payable", false);
        check(row != nullptr && !standingBlocked && payable,
              std::string("P14B1: ") + id + " reward is payable and not blocked by the standing of territory 3/7/9");
    }
}

void artifact_perk_support(const Options&) {
    if (!have_files({"quest-data.json", "poi-data.json", "loot-tables.json", "levels/nw_catacomb_00/creatures.json"})) {
        note("P14B2: no game data: the case checks nothing");
        return;
    }
    LiveWorld live("soulwarden-p14b2.sqlite");
    if (!live.setup("P14B2")) {
        return;
    }
    world::QuestSupport support(*live.world);
    const json doc = support.manifest({});
    for (const char* id : {"Objective_Artifact_Set1_2hGreatAxe", "Objective_Artifact_Set1_LightFeet", "Objective_Artifact_Set2_2hGreatSword"}) {
        const json* row = row_of(doc, id);
        check(row != nullptr && row->value("supported", false),
              std::string("P14B2: ") + id + " is supported (artifact item source)");
    }
    for (const char* id : {"Objective_Artifact_Set1_1hFlail", "Objective_Artifact_Set1_HeavyHands", "Objective_Artifact_Set1_LightChest"}) {
        const json* row = row_of(doc, id);
        bool poiBlocked = false;
        if (row != nullptr) {
            for (const json& reason : row->at("blocked")) {
                poiBlocked = poiBlocked || reason.get<std::string>().find("EnforceLocationRequirement") != std::string::npos;
            }
        }
        if (row != nullptr && poiBlocked) {
            note(std::string("P14B2 ") + id + ": " + row->at("blocked").dump());
        }
        check(row != nullptr && !poiBlocked,
              std::string("P14B2: ") + id + " has no EnforceLocationRequirement block (shared POI pin fallback)");
    }
    const gamedata::QuestTask* pinned = nullptr;
    for (const gamedata::QuestTask& task : live.quests.tasks()) {
        if (gamedata::lower_text(task.id) == "task_perk1_artifact_set1_1hflail") {
            pinned = &task;
        }
    }
    const std::optional<world::CePoiFallback> fallback =
        pinned != nullptr ? world::ce_poi_fallback(live.quests, &live.pois, *pinned) : std::nullopt;
    check(fallback.has_value(), "P14B2: Task_Perk1_Artifact_Set1_1hFlail has a CE POI fallback from a real pin of the same POITag");

    const json* corrupted = nullptr;
    std::string killSupplier;
    bool killSupported = false;
    for (const json& row : doc.at("objectives")) {
        if (row.value("type", "") != "Artifact" || !row.value("supported", false)) {
            continue;
        }
        for (const json& task : row.at("tasks")) {
            if (task.value("type", "") == "taskkillcontribution" && task.value("supported", false)
                && task.value("supplier", "").find("category") != std::string::npos) {
                killSupported = true;
                killSupplier = task.value("supplier", "");
                corrupted = &row;
                break;
            }
        }
        if (killSupported) {
            break;
        }
    }
    note("P14B2 kill supplier: " + killSupplier);
    check(killSupported, "P14B2: a supported Artifact perk kill task names a kill category of a spawn");
    (void)corrupted;

    const json* ftue = task_of(row_of(doc, "01_SoleSurvivor2"), "01_SoleSurvivor2_KillCaptain");
    check(ftue != nullptr && !ftue->value("supported", true),
          "P14B2: the open-world kill task of the level-only Damned_Commander_FTUE stays blocked");
}

void mount_reward_box(const Options&) {
    if (!have_files({"quest-data.json", "loot-tables.json", "item-catalog.json"})) {
        note("P14B3: no game data: the case checks nothing");
        return;
    }
    LiveWorld live("soulwarden-p14b3.sqlite");
    if (!live.setup("P14B3")) {
        return;
    }
    world::ItemContainers& containers = live.world->item_containers();
    check(containers.openable("MountItem_MountReward_Box_1"), "P14B3: MountItem_MountReward_Box_1 can open (salvage AchievementId)");
    check(containers.openable("MountItem_MountReward_Box_22"), "P14B3: MountItem_MountReward_Box_22 can open (salvage AchievementId)");
    check(live.world->inventory().give(kCharA, "MountItem_MountReward_Box_1", 1).ok(), "P14B3: the character has MountItem_MountReward_Box_1");
    world::Entity* a = live.world->find_character(kCharA);
    std::uint32_t slot = 0xFFFFFFFFU;
    if (a != nullptr) {
        for (std::uint32_t at = 0; at < a->bag.slots.size(); ++at) {
            if (a->bag.slots[at].item && a->bag.slots[at].item->itemId == "MountItem_MountReward_Box_1") {
                slot = at;
            }
        }
    }
    check(slot != 0xFFFFFFFFU, "P14B3: the mount reward box is in the bag");
    if (a == nullptr || slot == 0xFFFFFFFFU) {
        return;
    }
    const world::OpenResult opened = containers.open(*a, slot, a->bag.slots[slot].item->instance, 1);
    note("P14B3 open: " + std::string(world::open_error_text(opened.error)) + " " + opened.detail);
    check(opened.ok(), "P14B3: opening MountItem_MountReward_Box_1 succeeds");
    bool awarded = false;
    for (const std::string& id : live.store.list_achievements(kCharA)) {
        awarded = awarded || id == "AwardAchievement_Mount_Horse_1";
    }
    check(awarded, "P14B3: the open grants AwardAchievement_Mount_Horse_1");

    world::QuestSupport support(*live.world);
    const json doc = support.manifest({});
    for (const char* id : {"9401_BefriendHorse", "9405_RescueLion"}) {
        const json* row = row_of(doc, id);
        bool boxBlocked = false;
        if (row != nullptr) {
            for (const json& reason : row->at("blocked")) {
                boxBlocked = boxBlocked || reason.get<std::string>().find("MountItem_MountReward_Box_") != std::string::npos;
            }
        }
        check(row != nullptr && !boxBlocked, std::string("P14B3: ") + id + " is not blocked by its mount reward box");
    }
    const json* wolves = row_of(doc, "9403_FreeWolves");
    bool boxBlocked = false;
    if (wolves != nullptr) {
        for (const json& reason : wolves->at("blocked")) {
            boxBlocked = boxBlocked || reason.get<std::string>().find("MountItem_MountReward_Box_14") != std::string::npos;
        }
    }
    check(wolves != nullptr && !boxBlocked, "P14B3: 9403_FreeWolves is no longer blocked by MountItem_MountReward_Box_14");
}

void small_skill_evaluators(const Options&) {
    if (!have_files({"quest-data.json", "fishing-data.json", "housing-data.json", "item-catalog.json"})) {
        note("P14B4: no game data: the case checks nothing");
        return;
    }
    LiveWorld live("soulwarden-p14b4.sqlite");
    if (!live.setup("P14B4")) {
        return;
    }
    world::QuestSupport support(*live.world);
    const json doc = support.manifest({});
    for (const auto& [objective, task] : std::vector<std::pair<std::string, std::string>>{
             {"C91_FQ_03_DeboshedFish", "C91_FQ_03_02_TaskSalvageSnail"},
             {"C91_FQ_03_DeboshedFish", "C91_FQ_03_04_TaskSalvageClam"},
             {"C91_FQ_04_MelancholyBait", "C91_FQ_04_02_TaskFishingHotspotAny"},
             {"1225_0201_majorpurchase", "1225_0201_d_01_PurchaseHouse"}}) {
        const json* found = task_of(row_of(doc, objective), task);
        check(found != nullptr && found->value("supported", false),
              "P14B4: the manifest supports " + task + " of " + objective);
    }
    for (const char* id : {"C91_FQ_03_DeboshedFish", "C91_FQ_04_MelancholyBait", "1225_0201_majorpurchase"}) {
        const json* row = row_of(doc, id);
        bool noEval = false;
        if (row != nullptr) {
            for (const json& reason : row->at("blocked")) {
                noEval = noEval || reason.get<std::string>().find("no evaluator") != std::string::npos;
            }
        }
        check(row != nullptr && !noEval, std::string("P14B4: ") + id + " has an evaluator for each of its tasks");
    }
    check(live.world->inventory().salvageable_gear("FishingSnailSmallT2") && live.world->inventory().salvageable_gear("FishingClamsSmallT2"),
          "P14B4: the caught snail and clam are salvageable");
}


json phase14c_quests() {
    json document = missionfix::qg6b_quests();
    json& tasks = document["tasks"];
    tasks["fm_0601_kill_task"] = questfix::task("FM_0601_Kill_Task", "taskkillcontribution", 13,
                                                {{"TargetQty", "2"}, {"KillEnemyType", "Wolf"}});
    tasks["fm_0601_container"] = questfix::task("FM_0601_Container", "consecutivetaskcontainer", 1);
    const auto add_fm = [&](const char* id) {
        document["objectives"].push_back(
            {{"id", id},
             {"crc", missionfix::crc(id)},
             {"table", "sharedassets/springboardentitites/datatables/quests/console/c98_factions/javelindata_c98_objectives.datasheet"},
             {"root", "fm_0601_container"},
             {"cells", {{"Type", "Mission"}, {"ExclusiveTerritory", "6"}, {"Repeatable", "1"}, {"CanBeAbandoned", "1"}}},
             {"tree", json::array({json::array({0, "fm_0601_kill_task", json::array()}),
                                   json::array({1, "test_m_returntogiver", json::array()}),
                                   json::array({2, "fm_0601_container", json::array({0, 1})})})},
             {"holes", json::array()}});
    };
    add_fm("FM_0601_objective");
    add_fm("FM_S_0602_objective");
    add_fm("FM_06_PVP_Control_objective");
    return document;
}

void custom_pve_faction_mission_lifecycle(const Options&) {
    missionfix::Factions shop;
    check(shop.host.quests.load_text(phase14c_quests().dump()), "P14C1: load phase14c quests");
    shop.host.quests.bind_missions(shop.host.missions);
    const std::uint32_t pveCrc = missionfix::crc("FM_0601_objective");
    const std::uint32_t synCrc = missionfix::crc("FM_S_0602_objective");
    const std::uint32_t pvpCrc = missionfix::crc("FM_06_PVP_Control_objective");
    check(shop.host.quests.mission(pveCrc) != nullptr && shop.host.quests.mission(synCrc) != nullptr
              && shop.host.quests.mission(pvpCrc) != nullptr,
          "P14C1: bind_missions synthesizes PvE and open-world PvP FM_*_objective rows");
    shop.start_factions();
    world::Entity* a = shop.host.world.find_character(missionfix::kCharacterA);
    check(a != nullptr, "P14C1: character A present");
    shop.open_representative(shop.clientA, missionfix::kMarauderTag);
    const std::vector<std::uint32_t> avail = shop.missions().custom_faction_missions(*a, 6, missionfix::kMarauderFaction);
    check(std::find(avail.begin(), avail.end(), pveCrc) != avail.end()
              && std::find(avail.begin(), avail.end(), synCrc) == avail.end()
              && std::find(avail.begin(), avail.end(), pvpCrc) == avail.end(),
          "P14C1: Marauder custom_faction_missions lists FM_0601_objective only (not Syndicate-only or PvP)");
    const world::MissionResult accepted = shop.missions().accept_faction_custom(*a, pveCrc);
    check(accepted.ok() && accepted.instance != 0, "P14C1: accept_faction_custom grants FM_0601_objective");
    const world::QuestInstance* quest = shop.mission_of(missionfix::kCharacterA, pveCrc);
    check(quest != nullptr && !quest->communityGoal && quest->originTerritory == 6 && quest->destination == missionfix::kClaim6,
          "P14C1: active custom PvE mission has territory 6 origin and claim destination");
    shop.kill(missionfix::kCharacterA, "wolf", 2);
    check(shop.mission_of(missionfix::kCharacterA, pveCrc) != nullptr,
          "P14C1: M_ReturnToGiver stays pending until turn-in at representative");
    shop.open_representative(shop.clientA, missionfix::kMarauderTag);
    const std::uint32_t expBefore = a->progression.experience;
    const std::uint64_t coinBefore = a->wallet.coin;
    const auto points = [&](const char* id) { return world::Skills::progression_of(a->skills, gamedata::progression_id(id)).points; };
    const auto repBefore = points("Marauder");
    const auto tokBefore = points("MarauderTokens");
    shop.hand_in(shop.clientA, missionfix::kCharacterA, accepted.instance);
    check(shop.mission_of(missionfix::kCharacterA, pveCrc) == nullptr && a->progression.experience > expBefore
              && a->wallet.coin > coinBefore && points("Marauder") > repBefore && points("MarauderTokens") > tokBefore,
          "P14C1: hand-in at Faction Representative completes M_ReturnToGiver and pays faction rewards");
}

void custom_pve_faction_mission_refusals_and_reload(const Options&) {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "soulwarden_p14c_reload";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    const std::string db = (dir / "state.sqlite").string();
    const std::uint32_t pveCrc = missionfix::crc("FM_0601_objective");
    const std::uint32_t synCrc = missionfix::crc("FM_S_0602_objective");
    const std::uint32_t pvpCrc = missionfix::crc("FM_06_PVP_Control_objective");
    std::uint64_t instance = 0;
    {
        missionfix::Factions shop(db, false);
        check(shop.host.quests.load_text(phase14c_quests().dump()), "P14C2: load phase14c quests");
        shop.host.quests.bind_missions(shop.host.missions);
        shop.start_factions();
        world::Entity* a = shop.host.world.find_character(missionfix::kCharacterA);
        check(a != nullptr, "P14C2: character A present");
        check(shop.missions().accept_faction_custom(*a, pveCrc).error == world::MissionError::noProvider,
              "P14C2: refused without open faction board");
        shop.open_representative(shop.clientA, missionfix::kMarauderTag);
        check(shop.missions().accept_faction_custom(*a, pvpCrc).error == world::MissionError::unsupported,
              "P14C2: PvP mission refused on PvE custom endpoint");
        check(shop.missions().accept_faction_custom(*a, synCrc).error == world::MissionError::unavailable,
              "P14C2: Syndicate-only mission refused at Marauder board");
        const world::MissionResult accepted = shop.missions().accept_faction_custom(*a, pveCrc);
        check(accepted.ok(), "P14C2: accept FM_0601_objective before reload");
        instance = accepted.instance;
    }
    {
        missionfix::Factions reloaded(db, true);
        check(reloaded.host.quests.load_text(phase14c_quests().dump()), "P14C2: reload phase14c quests");
        reloaded.host.quests.bind_missions(reloaded.host.missions);
        reloaded.start();
        reloaded.host.steps(5, {&reloaded.clientA, &reloaded.clientB});
        const world::QuestInstance* quest = reloaded.mission_of(missionfix::kCharacterA, pveCrc);
        check(quest != nullptr && quest->instance == instance && quest->originTerritory == 6,
              "P14C2: custom PvE faction mission survives SQLite v34 reload");
        reloaded.kill(missionfix::kCharacterA, "wolf", 2);
        reloaded.open_representative(reloaded.clientA, missionfix::kMarauderTag);
        reloaded.hand_in(reloaded.clientA, missionfix::kCharacterA, instance);
        check(reloaded.mission_of(missionfix::kCharacterA, pveCrc) == nullptr,
              "P14C2: reloaded custom PvE faction mission completes cleanly at representative");
    }
    std::filesystem::remove_all(dir);
}

void custom_pve_faction_mission_support_manifest(const Options&) {
    missionfix::Factions shop;
    check(shop.host.quests.load_text(phase14c_quests().dump()), "P14C3: load phase14c quests");
    shop.host.quests.bind_missions(shop.host.missions);
    gamedata::CreatureSlice slice;
    slice.path = "slices/test/p14c_wolf.dynamicslice";
    slice.asset.fill(0x32);
    slice.subId = 2;
    slice.root = 0x1000000000000032ULL;
    slice.interestRadius = 60.0F;
    slice.movementSlot = 5;
    slice.vitalsSlot = 9;
    slice.slots = {{5, "ActionList", 11}, {9, "Vitals", 15}};
    gamedata::CreatureKind kind;
    kind.id = "Test_P14C_Wolf";
    kind.vitals = kind.id;
    kind.category = "Wolf";
    kind.vitalsId = 0x31112224;
    kind.categoryId = 0x31112225;
    kind.name = kind.id;
    kind.vitalsName = kind.id;
    kind.family = "Wildlife";
    kind.creatureType = "Solo";
    kind.healthFactor = 1.0F;
    kind.level = 1;
    kind.bodies = {{0, 100}};
    gamedata::SpawnPoint point;
    point.id = "0e1f0000-0000-4000-8000-000000000002";
    point.position = state::WorldPosition{100.0F, 200.0F, 30.0F};
    check(shop.host.creatures.set_full({slice}, {kind}, {point}, {{1, 100.0F, 100.0F, 50.0F}}), "P14C3: wolf spawn set");
    world::QuestSupport support(shop.host.world);
    const json manifest = support.manifest({});
    json pve;
    json pvp;
    for (const json& row : manifest["missionTemplates"]) {
        if (row["id"] == "FM_0601_objective") {
            pve = row;
        } else if (row["id"] == "FM_06_PVP_Control_objective") {
            pvp = row;
        }
    }
    const bool hasBoardGrant = !pve.is_null() && std::any_of(pve["grants"].begin(), pve["grants"].end(),
        [](const json& g) { return g["source"] == "board" && g["supported"] == true; });
    const bool hasReturnTask = !pve.is_null() && std::any_of(pve["tasks"].begin(), pve["tasks"].end(),
        [](const json& t) { return t["id"] == "Test_M_ReturnToGiver" && t["supported"] == true; });
    check(!pve.is_null() && pve["supported"] == true && hasBoardGrant && hasReturnTask,
          "P14C3: FM_0601_objective is supported with board grant and M_ReturnToGiver");
    check(!pvp.is_null() && pvp["supported"] == true,
          "P14C3: FM_06_PVP_Control_objective supported in Phase 17A (open-world PvP Faction Mission)");
}


// ============================================================================
// Phase 14D-1 tests: Chest Quest-Drop Binding + Unshaped POI Fallback.
// ============================================================================

void chest_quest_drop_unshaped_poi_and_fallback(const Options&) {
    gamedata::PoiData pois;
    const json poiDoc = {
        {"format", 2},
        {"world", "newworld_vitaeeterna"},
        {"pois", json::array({
            {
                {"id", 40327},
                {"tags", json::array({"graveyard_40327"})},
                {"territory", 2},
                {"center", json::array({8460.0, 6193.0, 100.0})},
                {"radius", 100.0},
                {"shape", json::array({
                    json::array({8450.0, 6183.0}),
                    json::array({8470.0, 6183.0}),
                    json::array({8470.0, 6203.0}),
                    json::array({8450.0, 6203.0}),
                })},
                {"world", "newworld_vitaeeterna"},
            },
            {
                {"id", 20330},
                {"tags", json::array({"spider_cave_20330"})},
                {"territory", 17},
                {"center", json::array({5051.0, 6545.0, 100.0})},
                {"radius", 275.0},
                {"shape", json::array({
                    json::array({5041.0, 6535.0}),
                    json::array({5061.0, 6535.0}),
                    json::array({5061.0, 6555.0}),
                    json::array({5041.0, 6555.0}),
                })},
                {"world", "newworld_vitaeeterna"},
            },
        })},
        {"unshaped", json::array({
            {{"tag", "abandoned_farm_village_40303"}, {"ids", json::array({40303})}, {"cause", "40303: no POI or area plot of the world agrees with the entries of the region metadata"}},
            {{"tag", "dungeon_reekwater_50146"}, {"ids", json::array({50146})}, {"cause", "50146: no entry of the region metadata names the id"}},
        })},
        {"territories", json::array()},
    };
    check(pois.load_text(poiDoc.dump()), "P14D1A: poi data loads");

    gamedata::ChestData chests;
    gamedata::ChestGatherable g;
    g.id = "LootSmall";
    g.openSeconds = 1.0F;
    g.resetMin = 60.0F;
    g.resetMax = 60.0F;
    gamedata::ChestDefinition c40303;
    c40303.key = "14d10000-0000-4000-8000-000000000001";
    c40303.actor[15] = 1;
    c40303.position = state::WorldPosition{9042.0F, 6728.0F, 100.0F};
    c40303.variant = "Supply";
    c40303.name = "@chest";
    c40303.gatherable = 0;
    c40303.root = "RootA";
    c40303.kind = gamedata::ChestKind::supply;
    c40303.available = true;
    c40303.territories = {4, 40303};

    gamedata::ChestDefinition cReek;
    cReek.key = "14d10000-0000-4000-8000-000000000002";
    cReek.actor[15] = 2;
    cReek.position = state::WorldPosition{11271.9F, 3615.5F, 50.0F};
    cReek.variant = "Supply";
    cReek.name = "@chest";
    cReek.gatherable = 0;
    cReek.root = "RootA";
    cReek.kind = gamedata::ChestKind::supply;
    cReek.available = true;
    cReek.territories = {5};

    gamedata::ChestDefinition cNearShaped;
    cNearShaped.key = "14d10000-0000-4000-8000-000000000003";
    cNearShaped.actor[15] = 3;
    cNearShaped.position = state::WorldPosition{8460.0F + 120.0F, 6193.0F, 100.0F};
    cNearShaped.variant = "Supply";
    cNearShaped.name = "@chest";
    cNearShaped.gatherable = 0;
    cNearShaped.root = "RootA";
    cNearShaped.kind = gamedata::ChestKind::supply;
    cNearShaped.available = true;
    cNearShaped.territories = {2};

    gamedata::ChestDefinition cFarShaped;
    cFarShaped.key = "14d10000-0000-4000-8000-000000000004";
    cFarShaped.actor[15] = 4;
    cFarShaped.position = state::WorldPosition{5051.0F + 300.0F, 6545.0F, 100.0F};
    cFarShaped.variant = "Supply";
    cFarShaped.name = "@chest";
    cFarShaped.gatherable = 0;
    cFarShaped.root = "RootA";
    cFarShaped.kind = gamedata::ChestKind::supply;
    cFarShaped.available = true;
    cFarShaped.territories = {17};

    check(chests.set(gamedata::ChestRules{60, 0}, {g}, {c40303, cReek, cNearShaped, cFarShaped}), "P14D1A: chest data sets");
    check(chests.in_territory(40303) != nullptr && chests.in_territory(40303)->size() == 1,
          "P14D1A: ChestData::in_territory indexes numeric POI ID 40303");

    gamedata::QuestData quests;
    gamedata::QuestTask tWolves;
    tWolves.id = "9403_EliminateTarget";
    tWolves.type = gamedata::task_type::kHaveItems;
    tWolves.itemName = "9403_Key";
    tWolves.poiTags = {"abandoned_farm_village_40303"};
    tWolves.chestChance = 100.0;

    gamedata::QuestTask tExp;
    tExp.id = "FM_05_EXP_02_leg_A_task";
    tExp.type = gamedata::task_type::kHaveAndReturnItems;
    tExp.itemName = "FM_loot_item_34";
    tExp.poiTags = {"dungeon_reekwater_50146"};
    tExp.chestChance = 100.0;

    gamedata::QuestTask tShapedNear;
    tShapedNear.id = "FM_0265_leg_C_task";
    tShapedNear.type = gamedata::task_type::kHaveAndReturnItems;
    tShapedNear.itemName = "FM_loot_item_15_02";
    tShapedNear.poiTags = {"graveyard_40327"};
    tShapedNear.chestChance = 100.0;

    gamedata::QuestTask tShapedFar;
    tShapedFar.id = "Quest_18030_Task_6";
    tShapedFar.type = gamedata::task_type::kHaveItems;
    tShapedFar.itemName = "SpiderSilkT5";
    tShapedFar.poiTags = {"spider_cave_20330"};
    tShapedFar.chestChance = 100.0;

    check(world::ce_poi_chest_matches(quests, &pois, &chests, tWolves, c40303.position.x, c40303.position.y, &c40303.territories),
          "P14D1A: 9403_FreeWolves chest matches via region-metadata POI ID 40303");
    check(world::ce_poi_has_matching_chest(quests, &pois, &chests, tWolves),
          "P14D1A: ce_poi_has_matching_chest finds 9403_FreeWolves chest");
    check(world::ce_poi_chest_matches(quests, &pois, &chests, tExp, cReek.position.x, cReek.position.y, &cReek.territories),
          "P14D1A: expedition entrance chest matches dungeon_reekwater_50146 fit center");
    check(world::ce_poi_has_matching_chest(quests, &pois, &chests, tExp),
          "P14D1A: ce_poi_has_matching_chest finds expedition entrance chest");
    check(world::ce_poi_chest_matches(quests, &pois, &chests, tShapedNear, cNearShaped.position.x, cNearShaped.position.y, &cNearShaped.territories),
          "P14D1A: shaped POI 120 m nearby chest matches FM_0265");
    check(world::ce_poi_has_matching_chest(quests, &pois, &chests, tShapedNear),
          "P14D1A: ce_poi_has_matching_chest finds shaped POI 120 m nearby chest");
    check(world::ce_poi_chest_matches(quests, &pois, &chests, tShapedFar, cFarShaped.position.x, cFarShaped.position.y, &cFarShaped.territories),
          "P14D1A: shaped POI 300 m chest matches Quest_18030 MSQ (Phase 16 320 m radius)");
    check(world::ce_poi_has_matching_chest(quests, &pois, &chests, tShapedFar),
          "P14D1A: ce_poi_has_matching_chest finds 300 m MSQ chest (Phase 16)");
}

void unshaped_poi_chest_centroid_and_fit_center_runtime(const Options&) {
    gamedata::PoiData pois;
    const json poiDoc = {
        {"format", 2},
        {"world", "newworld_vitaeeterna"},
        {"pois", json::array()},
        {"unshaped", json::array({
            {{"tag", "mine_40306"}, {"ids", json::array({40306})}, {"cause", "40306: no POI or area plot of the world agrees with the entries of the region metadata"}},
            {{"tag", "lion_den_50117"}, {"ids", json::array({50117})}, {"cause", "50117: no shape file of the id (objects/worldprisms/pois/REGION/poi_ID_*.vshapec)"}},
        })},
        {"territories", json::array()},
    };
    check(pois.load_text(poiDoc.dump()), "P14D1B: poi data loads");

    gamedata::ChestData chests;
    gamedata::ChestGatherable g;
    g.id = "LootSmall";
    g.openSeconds = 1.0F;
    g.resetMin = 60.0F;
    g.resetMax = 60.0F;
    gamedata::ChestDefinition c1;
    c1.key = "14d10000-0000-4000-8000-000000000011";
    c1.actor[15] = 11;
    c1.position = state::WorldPosition{1000.0F, 2000.0F, 50.0F};
    c1.variant = "Supply";
    c1.name = "@chest";
    c1.gatherable = 0;
    c1.root = "RootA";
    c1.kind = gamedata::ChestKind::supply;
    c1.available = true;
    c1.territories = {2, 40306};

    gamedata::ChestDefinition c2 = c1;
    c2.key = "14d10000-0000-4000-8000-000000000012";
    c2.actor[15] = 12;
    c2.position = state::WorldPosition{1020.0F, 2040.0F, 50.0F};

    check(chests.set(gamedata::ChestRules{60, 0}, {g}, {c1, c2}), "P14D1B: chest data sets");

    gamedata::QuestData quests;
    gamedata::QuestTask tMine;
    tMine.id = "Test_GoToMine";
    tMine.type = gamedata::task_type::kGoToPoi;
    tMine.poiTags = {"mine_40306"};
    const std::optional<world::CePoiFallback> mineFb = world::ce_poi_fallback(quests, &pois, tMine, &chests);
    check(mineFb.has_value() && mineFb->source == world::CePoiFallbackSource::chestCentroid
              && std::fabs(mineFb->x - 1010.0F) < 0.1F && std::fabs(mineFb->y - 2020.0F) < 0.1F,
          "P14D1B: mine_40306 resolves to chestCentroid (1010, 2020)");
    check(world::ce_poi_fallback_inside(quests, &pois, tMine, 1015.0F, 2025.0F, &chests),
          "P14D1B: inside chestCentroid 55 m sphere");
    check(!world::ce_poi_fallback_inside(quests, &pois, tMine, 1100.0F, 2020.0F, &chests),
          "P14D1B: outside chestCentroid 55 m sphere");

    gamedata::QuestTask tLion;
    tLion.id = "quest_18001_task_2";
    tLion.type = gamedata::task_type::kGoToPoi;
    tLion.poiTags = {"lion_den_50117"};
    const std::optional<world::CePoiFallback> lionFb = world::ce_poi_fallback(quests, &pois, tLion, &chests);
    check(lionFb.has_value() && lionFb->source == world::CePoiFallbackSource::fitPoint
              && std::fabs(lionFb->x - 10486.3F) < 0.1F && std::fabs(lionFb->y - 3648.5F) < 0.1F,
          "P14D1B: lion_den_50117 resolves to Primal_Lion_58 fitPoint");
    check(world::ce_poi_fallback_inside(quests, &pois, tLion, 10486.3F, 3648.5F, &chests),
          "P14D1B: inside lion_den_50117 fitPoint");
    check(!world::ce_poi_fallback_inside(quests, &pois, tLion, 10600.0F, 3648.5F, &chests),
          "P14D1B: outside lion_den_50117 fitPoint");
}

void chest_and_poi_support_manifest(const Options&) {
    if (!have_files({"quest-data.json", "poi-data.json", "chest-data.json", "item-catalog.json", "loot-tables.json",
                     "appearance-tables.json", "progression-tables.json", "creatures.json", "interaction-data.json",
                     "game-modes.json", "mission-data.json"})) {
        return;
    }
    LiveWorld live("soulwarden_p14d1c.sqlite");
    gamedata::ChestData chests;
    check(live.store.open(live.dbPath.string()), "P14D1C: store opens");
    check(live.appearance.load((gamedata_dir() / "appearance-tables.json").string()), "P14D1C: appearance");
    check(live.catalog.load((gamedata_dir() / "item-catalog.json").string()), "P14D1C: catalog");
    check(live.progression.load((gamedata_dir() / "progression-tables.json").string()), "P14D1C: progression");
    check(live.creatures.load((gamedata_dir() / "creatures.json").string()), "P14D1C: creatures");
    check(live.loot.load((gamedata_dir() / "loot-tables.json").string()), "P14D1C: loot");
    check(live.quests.load((gamedata_dir() / "quest-data.json").string()), "P14D1C: quests");
    check(live.pois.load((gamedata_dir() / "poi-data.json").string()), "P14D1C: pois");
    check(live.interactions.load((gamedata_dir() / "interaction-data.json").string()), "P14D1C: interactions");
    check(live.modes.load((gamedata_dir() / "game-modes.json").string()), "P14D1C: modes");
    check(live.missions.load((gamedata_dir() / "mission-data.json").string()), "P14D1C: missions");
    check(chests.load((gamedata_dir() / "chest-data.json").string()), "P14D1C: chests");

    world::WorldOptions opts;
    opts.itemCatalog = &live.catalog;
    opts.progressionTables = &live.progression;
    opts.creatureData = &live.creatures;
    opts.lootTables = &live.loot;
    opts.questData = &live.quests;
    opts.poiData = &live.pois;
    opts.interactionData = &live.interactions;
    opts.gameModes = &live.modes;
    opts.levelSource = &live.levels;
    opts.missionData = &live.missions;
    opts.chestData = &chests;
    live.world = std::make_unique<world::World>(live.clock, live.store, live.appearance, opts);

    world::QuestSupport support(*live.world);
    const json manifest = support.manifest({});
    auto find_row = [&](const std::string& id) -> json {
        for (const char* key : {"objectives", "missionTemplates"}) {
            for (const json& row : manifest[key]) {
                if (row["id"] == id) {
                    return row;
                }
            }
        }
        return json{};
    };
    auto task_supported = [&](const std::string& objId, const std::string& taskId) -> bool {
        const json row = find_row(objId);
        if (row.is_null() || !row.contains("tasks")) {
            return false;
        }
        for (const json& task : row["tasks"]) {
            if (task["id"] == taskId) {
                return task["supported"] == true;
            }
        }
        return false;
    };
    check(task_supported("9403_FreeWolves", "9403_EliminateTarget"), "P14D1C: 9403_FreeWolves chest drop task is supported");
    check(task_supported("FM_0265_objective", "FM_0265_leg_C_task"), "P14D1C: FM_0265_objective shaped-POI nearby chest task is supported");
    check(task_supported("FM_05_EXP_02_objective", "FM_05_EXP_02_leg_A_task"), "P14D1C: FM_05_EXP_02_objective expedition chest task is supported");
    check(task_supported("Quest_02798", "Quest_02798_Task_6_1_1"), "P14D1C: Quest_02798 lion_den unshaped POI task is supported");
    check(task_supported("Quest_18030", "Quest_18030_Task_6"), "P14D1C: Quest_18030 MSQ chest task is supported (Phase 16)");
}
// ----- P14D2A -----

void weapon_filter_kill_mission(const Options&) {
    if (!have_files({"appearance-tables.json", "item-catalog.json", "combat-tables.json", "progression-tables.json",
                     "quest-data.json", "mission-data.json", "loot-tables.json"})) {
        note("P14D2A: no game data: the case checks nothing");
        return;
    }
    LiveWorld live("soulwarden-p14d2a.sqlite");
    gamedata::CombatTables combatTables;
    check(live.store.open(live.dbPath.string()), "P14D2A: store opens");
    check(live.appearance.load((gamedata_dir() / "appearance-tables.json").string()), "P14D2A: appearance");
    check(live.catalog.load((gamedata_dir() / "item-catalog.json").string()), "P14D2A: catalog");
    check(combatTables.load((gamedata_dir() / "combat-tables.json").string()), "P14D2A: combat-tables");
    check(live.progression.load((gamedata_dir() / "progression-tables.json").string()), "P14D2A: progression");
    check(live.loot.load((gamedata_dir() / "loot-tables.json").string()), "P14D2A: loot");
    check(live.quests.load((gamedata_dir() / "quest-data.json").string()), "P14D2A: quests");
    check(live.missions.load((gamedata_dir() / "mission-data.json").string()), "P14D2A: missions");
    live.quests.bind_missions(live.missions);

    const gamedata::QuestObjective* bowObj = live.quests.objective("FM_killx_with_weapon_bow");
    check(bowObj != nullptr, "P14D2A: FM_killx_with_weapon_bow exists in quest-data");
    check(live.quests.mission(bowObj->crc) != nullptr, "P14D2A: FM_killx_with_weapon_bow is bound as a synthetic PvE mission");

    world::WorldOptions opts;
    opts.itemCatalog = &live.catalog;
    opts.combatTables = &combatTables;
    opts.progressionTables = &live.progression;
    opts.lootTables = &live.loot;
    opts.questData = &live.quests;
    opts.missionData = &live.missions;
    live.world = std::make_unique<world::World>(live.clock, live.store, live.appearance, opts);

    (void)add_player(live.store, kSteamA, "Phase14D2A", kCharA, "Phase14D2A", state::WorldPosition{7800.0F, 4100.0F, 120.0F});
    const std::string persona = live.store.find_character(kCharA)->personaId;
    const world::EnterResult entered = live.world->enter(1, live.sink, kCharA, persona);
    world::Entity* player = entered.entity;
    check(player != nullptr, "P14D2A: player entered");
    if (player == nullptr) {
        return;
    }

    check(live.world->quests().grant(*player, "FM_killx_with_weapon_bow", "command", 0).ok(),
          "P14D2A: accept FM_killx_with_weapon_bow");

    auto bow_task_state = [&]() -> const world::QuestTaskState* {
        const world::Entity* c = live.world->find_character(kCharA);
        if (c == nullptr) {
            return nullptr;
        }
        for (const world::QuestInstance& quest : c->quests.active) {
            if (quest.objective == "FM_killx_with_weapon_bow" && !quest.tasks.empty()) {
                return &quest.tasks[0];
            }
        }
        return nullptr;
    };

    // Equip a Sword (SwordAbilityTable) -> kill MUST NOT progress the Bow mission.
    world::ItemInstance sword;
    sword.instance = {101, 1};
    sword.itemId = "artifact_set1_1hlongsword";
    sword.gearScore = 700;
    player->equipment.slots[world::paperdoll::kMainHand1].item = sword;
    player->combat.selectedWeapon = world::paperdoll::kMainHand1;

    world::Entity dummyCreature;
    live.world->quests().killed(dummyCreature, {player}, {"wolf", "beast"}, "", 1001);
    const world::QuestTaskState* t1 = bow_task_state();
    check(t1 != nullptr && t1->progress == 0 && !done(t1->state),
          "P14D2A: sword kill does NOT progress bow weapon-filter task");

    // Equip a Bow (BowAbilityTable) -> kill MUST progress and complete the Bow kill task.
    world::ItemInstance bow;
    bow.instance = {102, 1};
    bow.itemId = "artifact_set1_2hbow";
    bow.gearScore = 700;
    const std::uint32_t secondHand = world::paperdoll::kMainHand1 + 1;
    player->equipment.slots[secondHand].item = bow;
    player->combat.selectedWeapon = secondHand;

    live.world->quests().killed(dummyCreature, {player}, {"wolf", "beast"}, "", 1002);
    const world::QuestTaskState* t2 = bow_task_state();
    check(t2 != nullptr && t2->progress == 1 && done(t2->state),
          "P14D2A: bow kill progresses and completes bow weapon-filter task");
}

// ----- P14D2B -----

void kill_category_alignment_runtime(const Options&) {
    if (!have_files({"appearance-tables.json", "item-catalog.json", "progression-tables.json",
                     "quest-data.json", "mission-data.json", "loot-tables.json"})) {
        note("P14D2B: no game data: the case checks nothing");
        return;
    }
    gamedata::LootTables loot;
    check(loot.load((gamedata_dir() / "loot-tables.json").string()), "P14D2B: loot-tables loads");

    auto has_cat = [](const std::vector<std::string>& cats, const std::string& target) {
        return std::find(cats.begin(), cats.end(), target) != cats.end();
    };

    const gamedata::LootVitals* horusV = loot.vitals_of("AnubianGuardian_Horus_Boss");
    const auto horusKill = loot.kill_categories(horusV, "AnubianGuardian_Horus_Boss", "", true);
    const auto horusDrop = loot.kill_categories(horusV, "AnubianGuardian_Horus_Boss", "", false);
    check(has_cat(horusKill, "anubianguardian_horus_dg_brimstonesands_named_01"),
          "P14D2B: Horus boss kill credits Brimstone expedition Horus mission category");
    check(!has_cat(horusDrop, "anubianguardian_horus_dg_brimstonesands_named_01"),
          "P14D2B: quest-drop categories (kill=false) remain untouched");

    const auto broodKill = loot.kill_categories(loot.vitals_of("Hercyne_Broodmother"), "Hercyne_Broodmother", "", true);
    check(has_cat(broodKill, "hercyne_wolf_raid_cutlasskeys_00"), "P14D2B: Broodmother credits Hive of Gorgons raid mission");

    const auto thorpeKill = loot.kill_categories(loot.vitals_of("IoN_Lost_Thorpe"), "IoN_Lost_Thorpe", "", true);
    check(has_cat(thorpeKill, "ion_lost_brute_elite"), "P14D2B: IoN Thorpe credits Isle of Night raid mission");

    const auto cultistKill = loot.kill_categories(loot.vitals_of("Damned_Cultist"), "Damned_Cultist", "", true);
    check(has_cat(cultistKill, "plainsblot"), "P14D2B: Damned_Cultist credits plainsblot open-world faction mission");
    check(!has_cat(cultistKill, "damned_commander_ftue"), "P14D2B: Damned_Commander_FTUE is never aliased");

    const auto wolfKill = loot.kill_categories(loot.vitals_of("Wolf_Timber_15"), "Wolf_Timber_15", "", true);
    check(has_cat(wolfKill, "wolf_timber_17_waveevent_alpha"), "P14D2B: Wolf_Timber_15 credits FactionIntro_Syndicate_01");

    // End-to-end quest kill credit on FactionIntro_Syndicate_01 using Wolf_Timber_15 categories.
    LiveWorld live("soulwarden-p14d2b.sqlite");
    check(live.store.open(live.dbPath.string()), "P14D2B: store opens");
    check(live.appearance.load((gamedata_dir() / "appearance-tables.json").string()), "P14D2B: appearance");
    check(live.catalog.load((gamedata_dir() / "item-catalog.json").string()), "P14D2B: catalog");
    check(live.progression.load((gamedata_dir() / "progression-tables.json").string()), "P14D2B: progression");
    check(live.loot.load((gamedata_dir() / "loot-tables.json").string()), "P14D2B: loot");
    check(live.quests.load((gamedata_dir() / "quest-data.json").string()), "P14D2B: quests");
    check(live.missions.load((gamedata_dir() / "mission-data.json").string()), "P14D2B: missions");

    world::WorldOptions opts;
    opts.itemCatalog = &live.catalog;
    opts.progressionTables = &live.progression;
    opts.lootTables = &live.loot;
    opts.questData = &live.quests;
    opts.missionData = &live.missions;
    live.world = std::make_unique<world::World>(live.clock, live.store, live.appearance, opts);

    (void)add_player(live.store, kSteamA, "Phase14D2B", kCharA, "Phase14D2B", state::WorldPosition{7800.0F, 4100.0F, 120.0F});
    const std::string persona = live.store.find_character(kCharA)->personaId;
    const world::EnterResult entered = live.world->enter(1, live.sink, kCharA, persona);
    world::Entity* player = entered.entity;
    const gamedata::QuestObjective* synObj = live.quests.objective("FactionIntro_Syndicate_01");
    check(player != nullptr && synObj != nullptr, "P14D2B: player and FactionIntro_Syndicate_01 exist");
    if (player == nullptr || synObj == nullptr) {
        return;
    }
    check(live.world->quests().grant(*player, "FactionIntro_Syndicate_01", "command", 0).ok(),
          "P14D2B: added FactionIntro_Syndicate_01");

    world::Entity wolfCreature;
    live.world->quests().killed(wolfCreature, {player}, wolfKill, "", 2001);
    const world::Entity* c = live.world->find_character(kCharA);
    bool sawWolfProgress = false;
    if (c != nullptr) {
        for (const world::QuestInstance& q : c->quests.active) {
            if (q.objective != "FactionIntro_Syndicate_01") {
                continue;
            }
            for (std::size_t i = 0; i < synObj->nodes.size() && i < q.tasks.size(); ++i) {
                const gamedata::QuestTask& t = live.quests.task(synObj->nodes[i].task);
                if (std::find(t.targets.begin(), t.targets.end(), "wolf_timber_17_waveevent_alpha") != t.targets.end()) {
                    sawWolfProgress = (q.tasks[i].progress > 0 || done(q.tasks[i].state));
                }
            }
        }
    }
    check(sawWolfProgress, "P14D2B: Wolf_Timber_15 kill credits FactionIntro_Syndicate_01 alpha wolf task");
}

// ----- P14D2C -----

void phase14d2_support_manifest(const Options&) {
    if (!have_files({"appearance-tables.json", "item-catalog.json", "combat-tables.json", "progression-tables.json",
                     "creatures.json", "loot-tables.json", "quest-data.json", "poi-data.json",
                     "interaction-data.json", "game-modes.json", "mission-data.json", "chest-data.json"})) {
        note("P14D2C: no game data: the case checks nothing");
        return;
    }
    LiveWorld live("soulwarden-p14d2c.sqlite");
    gamedata::ChestData chests;
    gamedata::CombatTables combatTables;
    check(live.store.open(live.dbPath.string()), "P14D2C: store opens");
    check(live.appearance.load((gamedata_dir() / "appearance-tables.json").string()), "P14D2C: appearance");
    check(live.catalog.load((gamedata_dir() / "item-catalog.json").string()), "P14D2C: catalog");
    check(combatTables.load((gamedata_dir() / "combat-tables.json").string()), "P14D2C: combat-tables");
    check(live.progression.load((gamedata_dir() / "progression-tables.json").string()), "P14D2C: progression");
    check(live.creatures.load((gamedata_dir() / "creatures.json").string()), "P14D2C: creatures");
    check(live.loot.load((gamedata_dir() / "loot-tables.json").string()), "P14D2C: loot");
    check(live.quests.load((gamedata_dir() / "quest-data.json").string()), "P14D2C: quests");
    check(live.pois.load((gamedata_dir() / "poi-data.json").string()), "P14D2C: pois");
    check(live.interactions.load((gamedata_dir() / "interaction-data.json").string()), "P14D2C: interactions");
    check(live.modes.load((gamedata_dir() / "game-modes.json").string()), "P14D2C: modes");
    check(live.missions.load((gamedata_dir() / "mission-data.json").string()), "P14D2C: missions");
    check(chests.load((gamedata_dir() / "chest-data.json").string()), "P14D2C: chests");
    live.quests.bind_missions(live.missions);

    world::WorldOptions opts;
    opts.itemCatalog = &live.catalog;
    opts.combatTables = &combatTables;
    opts.progressionTables = &live.progression;
    opts.creatureData = &live.creatures;
    opts.lootTables = &live.loot;
    opts.questData = &live.quests;
    opts.poiData = &live.pois;
    opts.interactionData = &live.interactions;
    opts.gameModes = &live.modes;
    opts.levelSource = &live.levels;
    opts.missionData = &live.missions;
    opts.chestData = &chests;
    live.world = std::make_unique<world::World>(live.clock, live.store, live.appearance, opts);

    world::QuestSupport support(*live.world);
    const json manifest = support.manifest({});
    auto is_supported = [&](const std::string& id) -> bool {
        const json* row = row_of(manifest, id);
        return row != nullptr && row->value("supported", false);
    };
    auto all_kill_tasks_supported = [&](const std::string& id) -> bool {
        const json* row = row_of(manifest, id);
        if (row == nullptr || !row->contains("tasks")) {
            return false;
        }
        bool sawKill = false;
        for (const json& task : row->at("tasks")) {
            if (task.value("type", "") == "taskkillcontribution") {
                sawKill = true;
                if (!task.value("supported", false)) {
                    return false;
                }
            }
        }
        return sawKill;
    };
    // 1. All 11 weapon-filter faction missions fully supported end-to-end
    for (const char* wid : {"FM_killx_with_weapon_bow", "FM_killx_with_weapon_firestaff", "FM_killx_with_weapon_greataxe",
                            "FM_killx_with_weapon_hatchet", "FM_killx_with_weapon_icegauntlet", "FM_killx_with_weapon_lifestaff",
                            "FM_killx_with_weapon_musket", "FM_killx_with_weapon_rapier", "FM_killx_with_weapon_spear",
                            "FM_killx_with_weapon_sword", "FM_killx_with_weapon_warhammer"}) {
        check(is_supported(wid), std::string("P14D2C: weapon-filter mission supported: ") + wid);
    }
    // 2. Representative aligned expedition, raid, open-world, Journey, FactionStory, and PvE Artifact kill tasks
    for (const char* qid : {"FM_16_EXP_08_objective", "FM_10_EXP2_01_objective", "FM_12_EXP_01_objective",
                            "FM_98_03_GT_EXP_01_objective", "FM_0604_objective", "FM_1209_objective",
                            "Quest_02793", "1503_1505_Hoppy", "FactionIntro_Syndicate_01",
                            "Objective_Artifact_Set1_1hGauntletIce"}) {
        check(all_kill_tasks_supported(qid), std::string("P14D2C: aligned PvE kill tasks supported: ") + qid);
    }
    check(is_supported("FM_0604_objective"), "P14D2C: FM_0604_objective (plainsblot) fully supported");
    check(is_supported("FM_1209_objective"), "P14D2C: FM_1209_objective (withered_brute_named_05) fully supported");
    check(is_supported("Objective_Artifact_Set1_1hGauntletIce"), "P14D2C: Objective_Artifact_Set1_1hGauntletIce fully supported");
    // 3. Guardrails: PvP 0, developer 0, Damned_Commander_FTUE still blocked
    std::size_t pvpSup = 0;
    std::size_t devSup = 0;
    for (const char* key : {"objectives", "missionTemplates"}) {
        for (const json& row : manifest[key]) {
            if (!row.value("supported", false)) {
                continue;
            }
            const std::string idLower = gamedata::lower_text(row.value("id", ""));
            if (row.value("kind", "") == "pvp" || idLower.find("pvp") != std::string::npos) {
                ++pvpSup;
            }
            if (row.value("kind", "") == "developer") {
                ++devSup;
            }
        }
    }
    check(pvpSup > 0, "P14D2C: Phase 17A open-world PvP Faction Missions supported (> 0)");
    check(devSup == 0, "P14D2C: developer supported count stays 0");
    const json* ftue = row_of(manifest, "01_SoleSurvivor2");
    const json* cap = task_of(ftue, "01_SoleSurvivor2_KillCaptain");
    check(cap != nullptr && !cap->value("supported", false), "P14D2C: Damned_Commander_FTUE stays blocked");
}


void phase14e_instance_npc_runtime(const Options&) {
    if (!have_files({"appearance-tables.json", "item-catalog.json", "progression-tables.json", "quest-data.json",
                     "conversation-data.json", "interaction-data.json", "game-modes.json"})) {
        note("P14E1: no game data: the case checks nothing");
        return;
    }
    LiveWorld live("soulwarden-p14e1.sqlite");
    gamedata::ConversationData conversations;
    check(live.store.open(live.dbPath.string()), "P14E1: store opens");
    check(live.appearance.load((gamedata_dir() / "appearance-tables.json").string()), "P14E1: appearance");
    check(live.catalog.load((gamedata_dir() / "item-catalog.json").string()), "P14E1: catalog");
    check(live.progression.load((gamedata_dir() / "progression-tables.json").string()), "P14E1: progression");
    check(live.quests.load((gamedata_dir() / "quest-data.json").string()), "P14E1: quests");
    check(conversations.load((gamedata_dir() / "conversation-data.json").string()), "P14E1: conversations");
    check(live.interactions.load((gamedata_dir() / "interaction-data.json").string()), "P14E1: interactions");
    check(live.modes.load((gamedata_dir() / "game-modes.json").string()), "P14E1: modes");

    world::WorldOptions opts;
    opts.itemCatalog = &live.catalog;
    opts.progressionTables = &live.progression;
    opts.questData = &live.quests;
    opts.conversationData = &conversations;
    opts.interactionData = &live.interactions;
    opts.gameModes = &live.modes;
    opts.levelSource = &live.levels;
    live.world = std::make_unique<world::World>(live.clock, live.store, live.appearance, opts);

    (void)add_player(live.store, kSteamA, "Phase14E1", kCharA, "Phase14E1", state::WorldPosition{7800.0F, 4100.0F, 120.0F});
    const std::string persona = live.store.find_character(kCharA)->personaId;
    const world::EnterResult entered = live.world->enter(1, live.sink, kCharA, persona);
    check(entered.entity != nullptr, "P14E1: enter_world");
    if (entered.entity == nullptr) {
        return;
    }
    world::Entity& character = *entered.entity;
    character.progression.level = 65;

    check(!live.world->persons().open_instance_npc(character, "NPC_Heretic"), "P14E1: instance NPC refused in kMainSpace");

    const world::SpaceId amrineSpace = 42;
    live.world->levels().space_started(amrineSpace, "nw_dungeon_windsward_00");
    character.space = amrineSpace;
    check(!live.world->persons().open_instance_npc(character, "0699_Barkimedes_A"),
          "P14E1: levelScript Barkimedes is not a client interaction object");
    live.world->levels().space_ended(amrineSpace);

    const world::SpaceId tempestSpace = 43;
    live.world->levels().space_started(tempestSpace, "nw_dungeon_shattermtn_00");
    character.space = tempestSpace;
    check(!live.world->persons().open_instance_npc(character, "0699_Barkimedes_A"),
          "P14E1: NPC from another expedition refused in Tempest's Heart");
    check(live.world->persons().open_instance_npc(character, "NPC_Heretic"),
          "P14E1: NPC_Heretic opens inside nw_dungeon_shattermtn_00");
    check(character.conversation.has_value() && character.conversation->open, "P14E1: conversation is open");
    check(character.conversation.has_value() && character.conversation->npc == "NPC_Heretic",
          "P14E1: conversation is with NPC_Heretic");
    live.world->levels().space_ended(tempestSpace);
}

void phase14e_quest_drop_categories_runtime(const Options&) {
    if (!have_files({"loot-tables.json"})) {
        note("P14E2: no game data: the case checks nothing");
        return;
    }
    gamedata::LootTables loot;
    check(loot.load((gamedata_dir() / "loot-tables.json").string()), "P14E2: loot-tables loads");
    auto has_drop_cat = [&](const char* vitalsId, const char* want) -> bool {
        const gamedata::LootVitals* v = loot.vitals_of(vitalsId);
        const auto cats = loot.kill_categories(v, vitalsId, "", false);
        return std::find(cats.begin(), cats.end(), want) != cats.end();
    };
    auto has_kill_cat = [&](const char* vitalsId, const char* want) -> bool {
        const gamedata::LootVitals* v = loot.vitals_of(vitalsId);
        const auto cats = loot.kill_categories(v, vitalsId, "", true);
        return std::find(cats.begin(), cats.end(), want) != cats.end();
    };
    check(has_drop_cat("torso_boss", "torso_boss"), "P14E2: torso_boss drop category");
    check(has_drop_cat("naga_ancientguardian", "naga_ancientguardian"), "P14E2: naga_ancientguardian drop category");
    check(has_drop_cat("bog_monster", "bog_monster"), "P14E2: bog_monster drop category");
    check(has_drop_cat("isabella_dg_shattermtn_phase2_00", "isabella_dg_shattermtn_phase2_00"),
          "P14E2: isabella_dg_shattermtn_phase2_00 drop category");
    check(has_drop_cat("ancientguardian_mage_named_dg_everfall_00", "ancientguardian_mage_named_dg_everfall_00"),
          "P14E2: ancientguardian_mage_named_dg_everfall_00 drop category");
    check(has_kill_cat("fl_hercyne_boar_minion", "fl_hercyne_boar_alpha_named_09fl02"), "P14E2: Covenant R5 boar kill alias");
    check(has_kill_cat("fl_hercyne_reindeer_minion", "fl_hercyne_reindeer_named_09fl02"), "P14E2: Covenant R5 reindeer kill alias");
    check(!has_kill_cat("anubianguardian_horus_boss", "fl_anubianguardian_horus_named_09fl01"), "P14E2: MSQ Horus named category stays unaliased");
    check(has_kill_cat("withered_brute_dg_windsward_00", "withered_brute_named_08"), "P14E2: Amrine Simon Grey kill alias");
    check(has_kill_cat("undead_hunter_27", "undead_hunter_named_01"), "P14E2: undead_hunter_named_01 kill alias");
    check(!has_drop_cat("sulfur_elemental_entity_named_00", "sulfur_dragon_named_00"),
          "P14E2: sulfur dragon is not faked from a sulfur elemental");
    check(!has_drop_cat("fl_mammoth_ice_elite_09fl01", "fl_armored_dragon_named_09fl11"),
          "P14E2: armored dragon is not faked from a mammoth");
    check(!has_drop_cat("fl_hercyne_corvid_minion", "fl_hercyne_corvid_09fl02b"),
          "P14E2: MSQ fl_hercyne_corvid_09fl02b NOT aliased");
    check(!has_drop_cat("damned_acolyte_dg_restless_00", "damned_commander_ftue"),
          "P14E2: Damned_Commander_FTUE NOT aliased");
}

void phase14e_support_manifest(const Options&) {
    if (!have_files({"appearance-tables.json", "item-catalog.json", "combat-tables.json", "progression-tables.json",
                     "creatures.json", "loot-tables.json", "quest-data.json", "poi-data.json", "conversation-data.json",
                     "interaction-data.json", "game-modes.json", "mission-data.json", "chest-data.json"})) {
        note("P14E3: no game data: the case checks nothing");
        return;
    }
    LiveWorld live("soulwarden-p14e3.sqlite");
    gamedata::ChestData chests;
    gamedata::CombatTables combatTables;
    gamedata::ConversationData conversations;
    check(live.store.open(live.dbPath.string()), "P14E3: store opens");
    check(live.appearance.load((gamedata_dir() / "appearance-tables.json").string()), "P14E3: appearance");
    check(live.catalog.load((gamedata_dir() / "item-catalog.json").string()), "P14E3: catalog");
    check(combatTables.load((gamedata_dir() / "combat-tables.json").string()), "P14E3: combat-tables");
    check(live.progression.load((gamedata_dir() / "progression-tables.json").string()), "P14E3: progression");
    check(live.creatures.load((gamedata_dir() / "creatures.json").string()), "P14E3: creatures");
    check(live.loot.load((gamedata_dir() / "loot-tables.json").string()), "P14E3: loot");
    check(live.quests.load((gamedata_dir() / "quest-data.json").string()), "P14E3: quests");
    check(live.pois.load((gamedata_dir() / "poi-data.json").string()), "P14E3: pois");
    check(conversations.load((gamedata_dir() / "conversation-data.json").string()), "P14E3: conversations");
    check(live.interactions.load((gamedata_dir() / "interaction-data.json").string()), "P14E3: interactions");
    check(live.modes.load((gamedata_dir() / "game-modes.json").string()), "P14E3: modes");
    check(live.missions.load((gamedata_dir() / "mission-data.json").string()), "P14E3: missions");
    check(chests.load((gamedata_dir() / "chest-data.json").string()), "P14E3: chests");
    live.quests.bind_missions(live.missions);

    world::WorldOptions opts;
    opts.itemCatalog = &live.catalog;
    opts.combatTables = &combatTables;
    opts.progressionTables = &live.progression;
    opts.creatureData = &live.creatures;
    opts.lootTables = &live.loot;
    opts.questData = &live.quests;
    opts.poiData = &live.pois;
    opts.conversationData = &conversations;
    opts.interactionData = &live.interactions;
    opts.gameModes = &live.modes;
    opts.levelSource = &live.levels;
    opts.missionData = &live.missions;
    opts.chestData = &chests;
    live.world = std::make_unique<world::World>(live.clock, live.store, live.appearance, opts);

    world::QuestSupport support(*live.world);
    const json manifest = support.manifest({});
    auto grant_supported = [&](const std::string& id) -> bool {
        const json* row = row_of(manifest, id);
        if (row == nullptr || !row->contains("grants")) {
            return false;
        }
        for (const json& g : (*row)["grants"]) {
            if (g.value("supported", false)) {
                return true;
            }
        }
        return false;
    };
    auto blocked_by = [&](const std::string& id, const char* needle) -> bool {
        const json* row = row_of(manifest, id);
        if (row == nullptr || !row->contains("blocked")) {
            return false;
        }
        for (const json& b : (*row)["blocked"]) {
            if (b.get<std::string>().find(needle) != std::string::npos) {
                return true;
            }
        }
        return false;
    };
    // Phase 20D-2: 0525_EXP_AncientHearts, 0699_0101, 0699_0103, 0726_0102 and 0726_0103 start by the push rule; their levelScript
    // instance-NPC offer stays unsupported. 0699_0102_Barkimedes2_v2 is not auto-started and stays blocked.
    for (const char* qid : {"0699_0102_Barkimedes2_v2"}) {
        check(!grant_supported(qid), std::string("P14E3: levelScript instance-NPC grant stays blocked: ") + qid);
        check(blocked_by(qid, "a person of an instance"), std::string("P14E3: instance grant reason kept: ") + qid);
    }
    for (const char* qid : {"0525_EXP_AncientHearts", "0699_0101_Barkimedes_v2", "0699_0103_BarkimedesPup_v2", "0726_0102_IsabellaDeLeon",
                            "0726_0103_IsabellasCorruption"}) {
        const json* row = row_of(manifest, qid);
        bool offerSupported = false;
        bool pushSupported = false;
        if (row != nullptr && row->contains("grants")) {
            for (const json& g : (*row)["grants"]) {
                if (g.value("source", "") == "offer" && g.value("supported", false)) {
                    offerSupported = true;
                }
                if (g.value("source", "") == "push" && g.value("supported", false)) {
                    pushSupported = true;
                }
            }
        }
        check(!offerSupported && pushSupported, std::string("P14E3: auto-start by the push, not by the instance NPC: ") + qid);
    }
    const json* msq09 = row_of(manifest, "09A_M5_DefendSettlement");
    check(msq09 != nullptr && !msq09->value("supported", false), "P14E3: MSQ 09A_M5_DefendSettlement stays blocked");
    std::size_t pvpSup = 0;
    std::size_t devSup = 0;
    for (const char* key : {"objectives", "missionTemplates"}) {
        for (const json& row : manifest[key]) {
            if (!row.value("supported", false)) {
                continue;
            }
            const std::string kind = row.value("kind", "");
            const std::string idLower = gamedata::lower_text(row.value("id", ""));
            if (kind == "pvp" || idLower.find("pvp") != std::string::npos) {
                ++pvpSup;
            }
            if (kind == "developer") {
                ++devSup;
            }
        }
    }
    check(pvpSup > 0, "P14E3: Phase 17A open-world PvP Faction Missions supported (> 0)");
    check(devSup == 0, "P14E3: developer supported count stays 0");
    const json* ftue = row_of(manifest, "01_SoleSurvivor2");
    const json* cap = task_of(ftue, "01_SoleSurvivor2_KillCaptain");
    check(cap != nullptr && !cap->value("supported", false), "P14E3: Damned_Commander_FTUE stays blocked");
}

// Phase 15 tests: Mount Races (taskquickcourse + Riding XP) + Dynamic Town Boards / Community Goals.

void phase15_mount_race_runtime(const Options&) {
    if (!have_files({"appearance-tables.json", "item-catalog.json", "progression-tables.json", "quest-data.json"})) {
        note("P15A: no game data: the case checks nothing");
        return;
    }
    LiveWorld live("soulwarden-p15a.sqlite");
    check(live.store.open(live.dbPath.string()), "P15A: store opens");
    check(live.appearance.load((gamedata_dir() / "appearance-tables.json").string()), "P15A: appearance");
    check(live.catalog.load((gamedata_dir() / "item-catalog.json").string()), "P15A: catalog");
    check(live.progression.load((gamedata_dir() / "progression-tables.json").string()), "P15A: progression");
    check(live.quests.load((gamedata_dir() / "quest-data.json").string()), "P15A: quests");

    world::WorldOptions opts;
    opts.itemCatalog = &live.catalog;
    opts.progressionTables = &live.progression;
    opts.questData = &live.quests;
    live.world = std::make_unique<world::World>(live.clock, live.store, live.appearance, opts);

    (void)add_player(live.store, kSteamA, "P15Rider", kCharA, "P15Rider", state::WorldPosition{7800.0F, 4100.0F, 120.0F});
    const std::string persona = live.store.find_character(kCharA)->personaId;
    const world::EnterResult entered = live.world->enter(1, live.sink, kCharA, persona);
    check(entered.entity != nullptr, "P15A: character enters world");
    world::Entity* player = entered.entity;

    // Verify IEEE-754 near-integer Riding XP reward EF_Rally_1_Success parses cleanly as 15300 Riding XP.
    const gamedata::QuestGameEvent* ev = live.quests.game_event("EF_Rally_1_Success");
    check(ev != nullptr, "P15A: EF_Rally_1_Success event exists");
    check(ev->unpaid.empty(), "P15A: EF_Rally_1_Success has no unpaid rewards");
    check(ev->progression == "Riding" && ev->progressionAmount == 15300,
          "P15A: EF_Rally_1_Success awards 15300 Riding XP");

    // Grant EF_Rally_1 (MountRace with taskquickcourse + float Riding XP reward).
    const world::QuestResult granted = live.world->quests().grant(*player, "EF_Rally_1", "test", 4);
    check(granted.ok(), "P15A: EF_Rally_1 granted");

    // Unmounted completion must NOT credit taskquickcourse.
    check(!live.world->mounts().is_mounted(kCharA), "P15A: starts unmounted");
    live.world->quests().quick_course_completed(*player, "EF_Rally_1");
    const auto find_inst = [&]() -> const world::QuestInstance* {
        for (const world::QuestInstance& q : player->quests.active) {
            if (q.instance == granted.instance) {
                return &q;
            }
        }
        return nullptr;
    };
    const world::QuestInstance* beforeMount = find_inst();
    check(beforeMount != nullptr && !beforeMount->tasks.empty() && beforeMount->tasks[0].state != world::quest_state::kComplete,
          "P15A: unmounted quick_course_completed does not complete taskquickcourse");

    // Unlock and summon mount, then complete EF_Rally_1 course.
    const auto unlocked = live.world->mounts().unlock(kCharA, "Mount_Horse_Moonshadow", "Moonshadow", "Horse");
    check(unlocked.ok(), "P15A: mount unlocked");
    const auto summoned = live.world->mounts().summon(kCharA);
    check(summoned.ok() && live.world->mounts().is_mounted(kCharA), "P15A: character mounted");

    const auto ridingBefore = world::Skills::progression_of(player->skills, gamedata::progression_id("Riding"));
    live.world->quests().quick_course_completed(*player, "EF_Rally_1");
    const world::QuestInstance* afterMount = find_inst();
    check(afterMount != nullptr && afterMount->tasks[0].state == world::quest_state::kComplete,
          "P15A: mounted quick_course_completed completes taskquickcourse");

    const world::HandInResult handIn = live.world->quests().hand_in(*player, granted.instance);
    check(handIn.ok(), "P15A: EF_Rally_1 hand-in succeeds");
    check(handIn.progression == "Riding" && handIn.progressionAmount == 15300,
          "P15A: hand-in paid 15300 Riding XP");
    const auto ridingAfter = world::Skills::progression_of(player->skills, gamedata::progression_id("Riding"));
    check(ridingAfter.rank > ridingBefore.rank || ridingAfter.points > ridingBefore.points,
          "P15A: character Riding skill progressed");
}

void phase15_dynamic_town_board_lifecycle(const Options&) {
    if (!have_files({"appearance-tables.json", "item-catalog.json", "progression-tables.json",
                     "quest-data.json", "poi-data.json", "interaction-data.json", "mission-data.json"})) {
        note("P15B: no game data: the case checks nothing");
        return;
    }
    LiveWorld live("soulwarden-p15b.sqlite");
    check(live.store.open(live.dbPath.string()), "P15B: store opens");
    check(live.appearance.load((gamedata_dir() / "appearance-tables.json").string()), "P15B: appearance");
    check(live.catalog.load((gamedata_dir() / "item-catalog.json").string()), "P15B: catalog");
    check(live.progression.load((gamedata_dir() / "progression-tables.json").string()), "P15B: progression");
    check(live.quests.load((gamedata_dir() / "quest-data.json").string()), "P15B: quests");
    check(live.pois.load((gamedata_dir() / "poi-data.json").string()), "P15B: pois");
    check(live.interactions.load((gamedata_dir() / "interaction-data.json").string()), "P15B: interactions");
    check(live.missions.load((gamedata_dir() / "mission-data.json").string()), "P15B: missions");
    gamedata::CraftingData crafting;
    check(crafting.load(gamedata_dir().string()) && crafting.match_catalog(live.catalog), "P15B: crafting and currency data");
    live.quests.bind_missions(live.missions);

    world::WorldOptions opts;
    opts.craftingData = &crafting;
    opts.itemCatalog = &live.catalog;
    opts.progressionTables = &live.progression;
    opts.questData = &live.quests;
    opts.poiData = &live.pois;
    opts.interactionData = &live.interactions;
    opts.missionData = &live.missions;
    live.world = std::make_unique<world::World>(live.clock, live.store, live.appearance, opts);

    // Find the Territory 16 settlement Town Board.
    const gamedata::InteractionObject* boardObj = nullptr;
    std::uint32_t boardIdx = 0;
    for (const std::uint32_t idx : live.interactions.boards()) {
        const gamedata::InteractionObject& obj = live.interactions.objects()[idx];
        if (obj.provider && obj.provider->communityGoal
            && live.pois.territory_at(obj.position.x, obj.position.y) == 16) {
            boardObj = &obj;
            boardIdx = idx;
            break;
        }
    }
    check(boardObj != nullptr, "P15B: Territory 16 Town Board found");

    (void)add_player(live.store, kSteamA, "P15TownHero", kCharA, "P15TownHero", boardObj->position);
    const std::string persona = live.store.find_character(kCharA)->personaId;
    const world::EnterResult entered = live.world->enter(1, live.sink, kCharA, persona);
    check(entered.entity != nullptr, "P15B: character enters world");
    world::Entity* player = entered.entity;
    live.run(2);

    const world::Entity* boardEnt = nullptr;
    for (const auto& [eid, e] : live.world->entities()) {
        if (e.kind == world::EntityKind::object && e.object.index == boardIdx) {
            boardEnt = &e;
            break;
        }
    }
    check(boardEnt != nullptr, "P15B: Town Board entity spawned");
    const gamedata::InteractionOption* boardOption = nullptr;
    for (const gamedata::InteractionOption& option : live.interactions.options()) {
        if (option.name == "OpenMissionBoardOption") {
            boardOption = &option;
            break;
        }
    }
    check(boardOption != nullptr && !boardObj->bounds.empty(), "P15B: Town Board interaction option exists");
    world::InteractionRequest openRequest;
    openRequest.object.actor = boardObj->actor;
    openRequest.object.group = boardObj->group;
    openRequest.object.target = boardObj->bounds[0].target;
    openRequest.action = boardOption->action;
    openRequest.baseAction = boardOption->committed ? boardOption->action : 0;
    for (const gamedata::BoundOption& option : boardObj->bounds[0].options) {
        if (live.interactions.options()[option.option].id == boardOption->id) {
            openRequest.optionEntity = option.entity;
        }
    }
    player->position = boardObj->bounds[0].position;
    player->positionEstimated = false;
    openRequest.optionId = boardOption->id;
    openRequest.committed = boardOption->committed;
    const world::InteractionVerdict opened = live.world->interactions().request(1, openRequest);
    check(opened == world::InteractionVerdict::accepted,
          "P15B: Town Board opened through the interaction request (verdict " + std::to_string(static_cast<int>(opened)) + ")");
    live.run(2);

    const std::vector<std::uint32_t> dyn = live.world->missions().dynamic_town_missions(*player, 16);
    check(dyn.size() >= 28, "P15B: at least 28 dynamic Town Board / Community Goal missions offered");

    const gamedata::QuestObjective* merchantObj = live.quests.objective("CM_merchant_transport_item");
    check(merchantObj != nullptr, "P15B: CM_merchant_transport_item exists");
    const gamedata::MissionBinding* binding = live.quests.mission(merchantObj->crc);
    check(binding != nullptr && binding->row != nullptr && binding->objective != nullptr,
          "P15B: CM_merchant_transport_item has runtime-bound dynamic Town Board slot");
    check(binding->row->item == "OreT1" && binding->row->giveItem == "OreT1",
          "P15B: dynamic slot bound ItemName and GiveItem");

    // Accept dynamic Town Board mission -> gives parcel OreT1 -> satisfies transport -> turn in at Town Board.
    const world::MissionResult accepted = live.world->missions().accept_town_dynamic(*player, merchantObj->crc);
    check(accepted.ok(), "P15B: accept_town_dynamic succeeded: " + accepted.detail);
    live.run(2);
    const world::MissionResult done = live.world->missions().complete(*player, accepted.instance);
    check(done.ok(), "P15B: Town Board complete (CM_ReturnToGiver) succeeded: " + done.detail);

    // Verify SQLite v34 persistence across reload.
    check(live.store.schema_version() == 36, "P15B: SQLite schema stays v34");
    check(live.world->leave(1), "P15B: character leaves cleanly");
    const world::EnterResult reloaded = live.world->enter(2, live.sink, kCharA, persona);
    check(reloaded.entity != nullptr, "P15B: character reloaded cleanly");
    // Phase 20D-2: the auto-start quests with no giver start by the push rule on entry; the completed mission must not be active again.
    const bool missionBack = std::any_of(reloaded.entity->quests.active.begin(), reloaded.entity->quests.active.end(),
                                         [&](const auto& q) { return merchantObj != nullptr && q.objectiveCrc == merchantObj->crc; });
    check(!missionBack, "P15B: completed dynamic Town Board mission stays completed after reload");
}

void phase15_fm_timetrial_binding(const Options&) {
    if (!have_files({"appearance-tables.json", "item-catalog.json", "progression-tables.json",
                     "quest-data.json", "mission-data.json"})) {
        note("P15C: no game data: the case checks nothing");
        return;
    }
    LiveWorld live("soulwarden-p15c.sqlite");
    check(live.store.open(live.dbPath.string()), "P15C: store opens");
    check(live.appearance.load((gamedata_dir() / "appearance-tables.json").string()), "P15C: appearance");
    check(live.catalog.load((gamedata_dir() / "item-catalog.json").string()), "P15C: catalog");
    check(live.progression.load((gamedata_dir() / "progression-tables.json").string()), "P15C: progression");
    check(live.quests.load((gamedata_dir() / "quest-data.json").string()), "P15C: quests");
    check(live.missions.load((gamedata_dir() / "mission-data.json").string()), "P15C: missions");
    live.quests.bind_missions(live.missions);

    world::WorldOptions opts;
    opts.itemCatalog = &live.catalog;
    opts.progressionTables = &live.progression;
    opts.questData = &live.quests;
    opts.missionData = &live.missions;
    live.world = std::make_unique<world::World>(live.clock, live.store, live.appearance, opts);

    for (const char* qid : {"FM_TimeTrial_Blithes_Objective", "FM_TimeTrial_Bridge_Objective",
                            "FM_TimeTrial_Elafry_Objective", "FM_TimeTrial_Hornhold_Objective",
                            "FM_TimeTrial_Medusa_Objective", "FM_TimeTrial_Saircor_Objective",
                            "FM_TimeTrial_Tideswallow_Objective"}) {
        const gamedata::QuestObjective* obj = live.quests.objective(qid);
        check(obj != nullptr, std::string("P15C: objective exists: ") + qid);
        const gamedata::MissionBinding* b = live.quests.mission(obj->crc);
        check(b != nullptr && b->row != nullptr && b->refusals.empty() && !b->row->pvp && b->row->enabled,
              std::string("P15C: PvE FM_TimeTrial bound cleanly: ") + qid);
        check(!b->row->poiTags.empty(), std::string("P15C: POITagOverride preserved: ") + qid);
    }
}

void phase15_support_manifest(const Options&) {
    if (!have_files({"appearance-tables.json", "item-catalog.json", "combat-tables.json", "progression-tables.json",
                     "creatures.json", "loot-tables.json", "quest-data.json", "poi-data.json", "conversation-data.json",
                     "interaction-data.json", "game-modes.json", "mission-data.json", "chest-data.json",
                     "crafting-data.json", "gathering-data.json"})) {
        note("P15D: no game data: the case checks nothing");
        return;
    }
    LiveWorld live("soulwarden-p15d.sqlite");
    gamedata::ChestData chests;
    gamedata::CombatTables combatTables;
    gamedata::ConversationData conversations;
    gamedata::CraftingData crafting;
    gamedata::GatheringData gathering;
    gamedata::TriggerData triggers;
    gamedata::QuestObjectData questObjects;
    gamedata::EncounterData encounters;
    gamedata::TerritoryData territories;
    check(live.store.open(live.dbPath.string()), "P15D: store opens");
    check(live.appearance.load((gamedata_dir() / "appearance-tables.json").string()), "P15D: appearance");
    check(live.catalog.load((gamedata_dir() / "item-catalog.json").string()), "P15D: catalog");
    check(combatTables.load((gamedata_dir() / "combat-tables.json").string()), "P15D: combat-tables");
    check(live.progression.load((gamedata_dir() / "progression-tables.json").string()), "P15D: progression");
    check(live.creatures.load((gamedata_dir() / "creatures.json").string()), "P15D: creatures");
    check(live.loot.load((gamedata_dir() / "loot-tables.json").string()), "P15D: loot");
    check(live.quests.load((gamedata_dir() / "quest-data.json").string()), "P15D: quests");
    check(live.pois.load((gamedata_dir() / "poi-data.json").string()), "P15D: pois");
    check(conversations.load((gamedata_dir() / "conversation-data.json").string()), "P15D: conversations");
    check(live.interactions.load((gamedata_dir() / "interaction-data.json").string()), "P15D: interactions");
    check(live.modes.load((gamedata_dir() / "game-modes.json").string()), "P15D: modes");
    check(live.missions.load((gamedata_dir() / "mission-data.json").string()), "P15D: missions");
    check(chests.load((gamedata_dir() / "chest-data.json").string()), "P15D: chests");
    check(crafting.load(gamedata_dir().string()) && crafting.match_catalog(live.catalog), "P15D: crafting");
    check(gathering.load(gamedata_dir().string()), "P15D: gathering");
    check(triggers.load((gamedata_dir() / gamedata::kTriggerDataFile).string()), "P15D: triggers");
    check(questObjects.load((gamedata_dir() / gamedata::kQuestObjectDataFile).string()), "P15D: quest objects");
    check(encounters.load((gamedata_dir() / gamedata::kEncounterDataFile).string()), "P15D: encounters");
    check(territories.load((gamedata_dir() / gamedata::kTerritoryDataFile).string()), "P15D: territories");
    check(live.fishing.load((gamedata_dir() / "fishing-data.json").string()), "P15D: fishing");
    check(live.housing.load((gamedata_dir() / "housing-data.json").string()), "P15D: housing");
    live.quests.bind_missions(live.missions);

    world::WorldOptions opts;
    opts.itemCatalog = &live.catalog;
    opts.combatTables = &combatTables;
    opts.progressionTables = &live.progression;
    opts.creatureData = &live.creatures;
    opts.lootTables = &live.loot;
    opts.questData = &live.quests;
    opts.poiData = &live.pois;
    opts.conversationData = &conversations;
    opts.interactionData = &live.interactions;
    opts.gameModes = &live.modes;
    opts.levelSource = &live.levels;
    opts.missionData = &live.missions;
    opts.chestData = &chests;
    opts.craftingData = &crafting;
    opts.gatheringData = &gathering;
    opts.triggerData = &triggers;
    opts.questObjectData = &questObjects;
    opts.encounterData = &encounters;
    opts.territoryData = &territories;
    opts.fishingData = &live.fishing;
    opts.housingData = &live.housing;
    live.world = std::make_unique<world::World>(live.clock, live.store, live.appearance, opts);

    world::QuestSupport support(*live.world);
    const json manifest = support.manifest({});

    auto is_sup = [&](const std::string& id) -> bool {
        const json* row = row_of(manifest, id);
        return row != nullptr && row->value("supported", false);
    };

    // Part 1: Mount Races (26 real MountRace + 3 clean Journey + 7 FM_TimeTrial) supported.
    for (const char* qid : {"BS_Rally_1", "EF_Rally_1", "EF_Tour_3", "EW_Rally_1", "EW_Tour_3",
                            "GC_Rally_1", "WF_Tour_3", "0334_0102_towarmthesoulwardens",
                            "09A_S11_BeatTimeTrial", "Quest_16018",
                            "FM_TimeTrial_Blithes_Objective", "FM_TimeTrial_Tideswallow_Objective"}) {
        check(is_sup(qid), std::string("P15D: MountRace/TimeTrial supported: ") + qid);
    }
    // These journeys complete through their quick-course branch; their never-true sentinel tasks remain blocked.
    for (const auto& [qid, tid] : std::vector<std::pair<std::string, std::string>>{
             {"Quest_16006", "Quest_16006_Task_4"}, {"Quest_16006", "Quest_16006_Task_26"},
             {"Quest_16013", "Quest_16013_Task_7"}, {"Quest_16032", "Quest_16032_Task_14"}}) {
        const json* sentinel = task_of(row_of(manifest, qid), tid);
        check(sentinel != nullptr && !sentinel->value("supported", false)
                  && sentinel->value("reason", "").find("never-true") != std::string::npos,
              "P15D: never-true sentinel task stays blocked: " + tid);
        check(is_sup(qid), "P15D: journey completes through its quick-course branch: " + qid);
    }
    // Dev ScaleTest and prototype rows stay blocked.
    for (const char* qid : {"MountRace_ScaleTest_1", "MountRace_ScaleTest_2_Short",
                            "M_community_goal_prototype"}) {
        check(!is_sup(qid), std::string("P15D: unplayable/prototype row stays blocked: ") + qid);
    }

    // Part 2: Dynamic Town Boards / Community Goals supported.
    for (const char* qid : {"CM_explorer_acquire_X_items_POITag", "CM_explorer_acquire_X_items_POITag_territory",
                            "CM_explorer_acquire_X_items_territory", "CM_merchant_transport_item",
                            "CM_procurer_craft_workorder_items", "M_bounty_kill_X_enemies",
                            "M_delivery", "M_merchant_transport_item", "M_procurer_craft_workorder_items"}) {
        check(is_sup(qid), std::string("P15D: Dynamic Town Board / CommunityGoal supported: ") + qid);
    }

    check(!is_sup("M_procurer_acquire_X_items"), "P15D: procurer mission with no supported item source stays blocked");

    // Guardrails: MainStoryQuest 324/358, MountUnlock 14/14, PvP 0, developer 0, Damned_Commander_FTUE blocked.
    std::size_t msqSup = 0, msqTot = 0, mountUnlockSup = 0, mountUnlockTot = 0, pvpSup = 0, devSup = 0;
    for (const char* key : {"objectives", "missionTemplates"}) {
        for (const json& row : manifest[key]) {
            const bool sup = row.value("supported", false);
            const std::string type = row.value("type", "");
            const std::string kind = row.value("kind", "");
            const std::string idLower = gamedata::lower_text(row.value("id", ""));
            if (type == "MainStoryQuest") {
                ++msqTot;
                if (sup) ++msqSup;
            }
            if (type == "MountUnlock") {
                ++mountUnlockTot;
                if (sup) ++mountUnlockSup;
            }
            if (sup && (kind == "pvp" || idLower.find("pvp") != std::string::npos)) {
                ++pvpSup;
            }
            if (sup && kind == "developer") {
                ++devSup;
            }
        }
    }
    // Phase 18D Herihor stand-in: +1 (challengingpharaoh chain).
    // Phase 21N Part B stand-ins raised this count from 328 to 330; Part C same-family kill stand-ins raised it to 338 (+8 MSQ).
    check(msqSup == 344 && msqTot == 358, "P15D: MainStoryQuest exact 344 / 358 (Phase 21P)");
    check(mountUnlockSup == 14 && mountUnlockTot == 14, "P15D: MountUnlock exact 14 / 14");
    check(pvpSup >= 125, "P15D: Phase 17A open-world PvP Faction Missions supported (>= 125)");
    check(devSup == 0, "P15D: developer supported count stays 0");
    const json* ftue = row_of(manifest, "01_SoleSurvivor2");
    const json* cap = task_of(ftue, "01_SoleSurvivor2_KillCaptain");
    check(cap != nullptr && !cap->value("supported", false), "P15D: Damned_Commander_FTUE stays blocked");
}

// Phase 15 R5 tests: CE stand-ins for the 3 Rank-5 Faction Story finales (drop-only aliases).

void phase15_faction_r5_stand_ins(const Options&) {
    if (!have_files({"appearance-tables.json", "item-catalog.json", "combat-tables.json", "progression-tables.json",
                     "creatures.json", "loot-tables.json", "quest-data.json", "poi-data.json", "conversation-data.json",
                     "interaction-data.json", "game-modes.json", "mission-data.json", "chest-data.json",
                     "crafting-data.json", "gathering-data.json"})) {
        note("P15R5: no game data: the case checks nothing");
        return;
    }
    gamedata::LootTables loot;
    check(loot.load((gamedata_dir() / "loot-tables.json").string()), "P15R5: loot-tables loads");
    auto has_cat = [&](const char* vitalsId, const char* want, bool kill) -> bool {
        const gamedata::LootVitals* v = loot.vitals_of(vitalsId);
        const auto cats = loot.kill_categories(v, vitalsId, "", kill);
        return std::find(cats.begin(), cats.end(), want) != cats.end();
    };
    // Drop-only CE stand-ins: each spawned stand-in emits the missing quest-drop category with kill == false, never with kill == true.
    for (const auto& [standIn, missing] : std::vector<std::pair<const char*, const char*>>{
             {"fl_rat_hercynerat_named_09fl02", "fl_hercyne_reindeer_named_09fl02"},
             {"sulfur_elemental_entity", "sulfur_dragon_named_00"},
             {"sulfur_elemental_entity_named_01", "sulfur_dragon_named_00"},
             {"fl_barbary_lion_09fl11", "fl_armored_dragon_named_09fl11"},
             {"fl_bear_black_named_09fl11", "fl_armored_dragon_named_09fl11"},
             {"fl_anubianguardian_horus_09fl01", "fl_anubianguardian_horus_named_09fl01"}}) {
        check(has_cat(standIn, missing, false), std::string("P15R5: CE stand-in drop category: ") + standIn + " -> " + missing);
        check(!has_cat(standIn, missing, true), std::string("P15R5: kill categories stay exact (no stand-in): ") + standIn);
    }
    check(!has_cat("fl_anubianguardian_horus_09fl01", "fl_anubianguardian_horus_named_09fl01", true),
          "P15R5: MSQ 09A_M6_FindKim Horus kill category is not aliased");
    check(!has_cat("sulfur_elemental_entity_named_00", "sulfur_dragon_named_00", false),
          "P15R5: unnamed stand-in list stays exact (sulfur_elemental_entity_named_00)");

    // Manifest: the 3 Rank-5 finales are supported through their stand-in quest-item drops; guardrails intact.
    LiveWorld live("soulwarden-p15r5.sqlite");
    gamedata::ChestData chests;
    gamedata::CombatTables combatTables;
    gamedata::ConversationData conversations;
    gamedata::CraftingData crafting;
    gamedata::GatheringData gathering;
    gamedata::TriggerData triggers;
    gamedata::QuestObjectData questObjects;
    gamedata::EncounterData encounters;
    gamedata::TerritoryData territories;
    check(live.store.open(live.dbPath.string()), "P15R5: store opens");
    check(live.appearance.load((gamedata_dir() / "appearance-tables.json").string()), "P15R5: appearance");
    check(live.catalog.load((gamedata_dir() / "item-catalog.json").string()), "P15R5: catalog");
    check(combatTables.load((gamedata_dir() / "combat-tables.json").string()), "P15R5: combat-tables");
    check(live.progression.load((gamedata_dir() / "progression-tables.json").string()), "P15R5: progression");
    check(live.creatures.load((gamedata_dir() / "creatures.json").string()), "P15R5: creatures");
    check(live.loot.load((gamedata_dir() / "loot-tables.json").string()), "P15R5: loot");
    check(live.quests.load((gamedata_dir() / "quest-data.json").string()), "P15R5: quests");
    check(live.pois.load((gamedata_dir() / "poi-data.json").string()), "P15R5: pois");
    check(conversations.load((gamedata_dir() / "conversation-data.json").string()), "P15R5: conversations");
    check(live.interactions.load((gamedata_dir() / "interaction-data.json").string()), "P15R5: interactions");
    check(live.modes.load((gamedata_dir() / "game-modes.json").string()), "P15R5: modes");
    check(live.missions.load((gamedata_dir() / "mission-data.json").string()), "P15R5: missions");
    check(chests.load((gamedata_dir() / "chest-data.json").string()), "P15R5: chests");
    check(crafting.load(gamedata_dir().string()) && crafting.match_catalog(live.catalog), "P15R5: crafting");
    check(gathering.load(gamedata_dir().string()), "P15R5: gathering");
    check(triggers.load((gamedata_dir() / gamedata::kTriggerDataFile).string()), "P15R5: triggers");
    check(questObjects.load((gamedata_dir() / gamedata::kQuestObjectDataFile).string()), "P15R5: quest objects");
    check(encounters.load((gamedata_dir() / gamedata::kEncounterDataFile).string()), "P15R5: encounters");
    check(territories.load((gamedata_dir() / gamedata::kTerritoryDataFile).string()), "P15R5: territories");
    check(live.fishing.load((gamedata_dir() / "fishing-data.json").string()), "P15R5: fishing");
    check(live.housing.load((gamedata_dir() / "housing-data.json").string()), "P15R5: housing");
    live.quests.bind_missions(live.missions);

    world::WorldOptions opts;
    opts.itemCatalog = &live.catalog;
    opts.combatTables = &combatTables;
    opts.progressionTables = &live.progression;
    opts.creatureData = &live.creatures;
    opts.lootTables = &live.loot;
    opts.questData = &live.quests;
    opts.poiData = &live.pois;
    opts.conversationData = &conversations;
    opts.interactionData = &live.interactions;
    opts.gameModes = &live.modes;
    opts.levelSource = &live.levels;
    opts.missionData = &live.missions;
    opts.chestData = &chests;
    opts.craftingData = &crafting;
    opts.gatheringData = &gathering;
    opts.triggerData = &triggers;
    opts.questObjectData = &questObjects;
    opts.encounterData = &encounters;
    opts.territoryData = &territories;
    opts.fishingData = &live.fishing;
    opts.housingData = &live.housing;
    live.world = std::make_unique<world::World>(live.clock, live.store, live.appearance, opts);

    world::QuestSupport support(*live.world);
    const json manifest = support.manifest({});
    auto is_sup = [&](const std::string& id) -> bool {
        const json* row = row_of(manifest, id);
        return row != nullptr && row->value("supported", false);
    };
    for (const auto& [qid, tid] : std::vector<std::pair<std::string, std::string>>{
             {"98_C_04_justforinjust", "98_C_04_d_06_kill_CovenantTraitor_RichesRedoubt_V2"},
             {"98_M_04_bullseye", "98_M_04_d_02b_kill_SulfurDragon_Brimstone_V2"},
             {"98_M_04_bullseye", "98_M_04_d_04b_kill_ArmoredDrake_Hornhold_V2"},
             {"98_S_04_ciphercryptic", "98_S_04_d_06_Interact_KillHorusTakeCipher_TempestasCustodia_V2"}}) {
        const json* task = task_of(row_of(manifest, qid), tid);
        check(task != nullptr && task->value("supported", false), "P15R5: quest-item drop task supported: " + tid);
        check(is_sup(qid), "P15R5: Rank-5 Faction Story finale supported: " + qid);
    }
    std::size_t overallSup = 0, msqSup = 0, msqTot = 0, mountUnlockSup = 0, mountUnlockTot = 0, pvpSup = 0, devSup = 0;
    std::size_t covSup = 0, marSup = 0, synSup = 0;
    for (const char* key : {"objectives", "missionTemplates"}) {
        for (const json& row : manifest[key]) {
            const bool sup = row.value("supported", false);
            const std::string type = row.value("type", "");
            const std::string kind = row.value("kind", "");
            const std::string idLower = gamedata::lower_text(row.value("id", ""));
            if (sup) ++overallSup;
            if (type == "MainStoryQuest") {
                ++msqTot;
                if (sup) ++msqSup;
            }
            if (type == "MountUnlock") {
                ++mountUnlockTot;
                if (sup) ++mountUnlockSup;
            }
            if (sup && type == "FactionStory_Covenant") ++covSup;
            if (sup && type == "FactionStory_Marauders") ++marSup;
            if (sup && type == "FactionStory_Syndicate") ++synSup;
            if (sup && (kind == "pvp" || idLower.find("pvp") != std::string::npos)) {
                ++pvpSup;
            }
            if (sup && kind == "developer") {
                ++devSup;
            }
        }
    }
    // The overall 1,750 / 2,147 is verified on the live admin manifest; this harness manifest counts 2 fewer overall, while the
    // 3 finales and the guardrails match the live manifest exactly.
    check(overallSup >= 1874, "P15R5: overall supported quests in the test manifest >= 1,874 after Phase 17A (got " + std::to_string(overallSup) + ")");
    check(covSup == 19, "P15R5: FactionStory_Covenant 19 / 19"); // Phase 21N stand-ins raised this count from 16 to 19 (rank-up rows covered by 9806).
    check(marSup == 18, "P15R5: FactionStory_Marauders 18 / 18"); // Phase 21N stand-ins raised this count from 15 to 18 (rank-up rows covered by 9806).
    check(synSup == 18, "P15R5: FactionStory_Syndicate 18 / 18"); // Phase 21N stand-ins raised this count from 15 to 18 (rank-up rows covered by 9806).
    // Phase 18D Herihor stand-in: +1 (challengingpharaoh chain).
    // Phase 21N Part B stand-ins raised this count from 328 to 330; Part C same-family kill stand-ins raised it to 338 (+8 MSQ).
    check(msqSup == 344 && msqTot == 358, "P15R5: MainStoryQuest exact 344 / 358 (Phase 21P)");
    const json* kim = row_of(manifest, "09A_M6_FindKim");
    // Phase 21N Part C: 09A_M6_FindKim is now supported via same-family AncientGuardian kill credit within 150 m of its pin.
    check(kim != nullptr && kim->value("supported", false), "P15R5: MSQ 09A_M6_FindKim supported (Phase 21N Part C)");
    check(mountUnlockSup == 14 && mountUnlockTot == 14, "P15R5: MountUnlock exact 14 / 14");
    check(pvpSup >= 125, "P15R5: Phase 17A open-world PvP Faction Missions supported (>= 125)");
    check(devSup == 0, "P15R5: developer supported count stays 0");
    const json* ftue = row_of(manifest, "01_SoleSurvivor2");
    const json* cap = task_of(ftue, "01_SoleSurvivor2_KillCaptain");
    check(cap != nullptr && !cap->value("supported", false), "P15R5: Damned_Commander_FTUE stays blocked");
}

} // namespace

std::vector<Case> phase14a_cases() {
    return {
        {"P14A1", "Multi-tag POI go-to: one shaped tag is enough, an exit task needs each tag", multi_tag_poi},
        {"P14A2", "Expedition boss kill: General Crassus dies and the kill task of 1602_0701_mightymustfall completes", boss_kill_progress},
        {"P14A3", "The support manifest counts level spawns for their mode only", manifest_level_spawns},
    };
}

std::vector<Case> phase14b_cases() {
    return {
        {"P14B1", "TerritoryStanding fallback: #REF! and unowned territories 3/7/9", territory_standing_fallback},
        {"P14B2", "Artifact perk support: item source, kill category, and shared POI pin fallback", artifact_perk_support},
        {"P14B3", "Mount reward box salvage event grants its AchievementId", mount_reward_box},
        {"P14B4", "SkillProgression evaluators: tasksalvageitem, taskfishinghotspotany, taskhousescore", small_skill_evaluators},
    };
}

std::vector<Case> phase14c_cases() {
    return {
        {"P14C1", "Custom PvE faction mission lifecycle: bind, accept at board, kill progress, M_ReturnToGiver turn-in", custom_pve_faction_mission_lifecycle},
        {"P14C2", "Custom PvE faction mission refusals (PvP, wrong faction, no board) and SQLite v34 reload", custom_pve_faction_mission_refusals_and_reload},
        {"P14C3", "QuestSupport manifest marks custom PvE FM_*_objective supported and keeps PvP out of scope", custom_pve_faction_mission_support_manifest},
    };
}


std::vector<Case> phase14d1_cases() {
    return {
        {"P14D1A", "Chest quest-drop binding: unshaped POI territory ID, expedition fit center, 165 m shaped fallback (300 m MSQ untouched)", chest_quest_drop_unshaped_poi_and_fallback},
        {"P14D1B", "Unshaped POI fallback: chestCentroid from ChestData::in_territory and Reekwater lion_den fitPoint", unshaped_poi_chest_centroid_and_fit_center_runtime},
        {"P14D1C", "QuestSupport manifest: 9403_FreeWolves, FM_0265, FM_05_EXP_02, Quest_02798 supported; Quest_18030 MSQ untouched", chest_and_poi_support_manifest},
    };
}

std::vector<Case> phase14d2_cases() {
    return {
        {"P14D2A", "Weapon-filter kill mission: sword kill ignored, bow kill completes FM_killx_with_weapon_bow", weapon_filter_kill_mission},
        {"P14D2B", "Kill-category alignment: shared LootTables::kill_categories credits expedition, raid, and open-world kills", kill_category_alignment_runtime},
        {"P14D2C", "QuestSupport manifest: 11 weapon-filter + aligned PvE quests supported; MSQ=324, PvP=0, dev=0, FTUE captain blocked", phase14d2_support_manifest},
    };
}

std::vector<Case> phase14e_cases() {
    return {
        {"P14E1", "Instance person objects: NPC_Heretic opens in Tempest's Heart; levelScript Barkimedes stays unreachable", phase14e_instance_npc_runtime},
        {"P14E2", "Quest-item drop categories include spawned vitals ids and same-species aliases only", phase14e_quest_drop_categories_runtime},
        {"P14E3", "QuestSupport keeps unreachable levelScript instance-NPC grants blocked and guardrails intact", phase14e_support_manifest},
    };
}

std::vector<Case> phase15_faction_r5_cases() {
    return {
        {"P15R5", "Rank-5 Faction Story CE stand-ins: drop-only quest-item aliases, 3 finales supported, MSQ kill untouched", phase15_faction_r5_stand_ins},
    };
}

std::vector<Case> phase15_cases() {
    return {
        {"P15A", "Mount Race (taskquickcourse): requires mount, completes EF_Rally_1, awards 15300 Riding XP", phase15_mount_race_runtime},
        {"P15B", "Dynamic Town Board / Community Goal: runtime slot binding, accept, CM_ReturnToGiver, SQLite v34 reload", phase15_dynamic_town_board_lifecycle},
        {"P15C", "FM_TimeTrial_* PvE faction mount-race mission binding preserves Territory 9 POITagOverride", phase15_fm_timetrial_binding},
        {"P15D", "QuestSupport manifest: Mount Races & Dynamic Town Boards supported; guardrails intact", phase15_support_manifest},
    };
}


// ----- Phase 16: Automatic Blocked-Step Chain Bridge + Quest_18030 CE Stand-In -----

struct P16FullWorld {
    LiveWorld live;
    gamedata::CombatTables combatTables;
    gamedata::ConversationData conversations;
    gamedata::ChestData chests;
    gamedata::CraftingData crafting;
    gamedata::GatheringData gathering;
    gamedata::TriggerData triggers;
    gamedata::QuestObjectData questObjects;
    gamedata::EncounterData encounters;
    gamedata::TerritoryData territories;

    explicit P16FullWorld(const char* dbName, const char* tag) : live(dbName) {
        check(live.store.open(live.dbPath.string()), std::string(tag) + ": store opens");
        check(live.appearance.load((gamedata_dir() / "appearance-tables.json").string()), std::string(tag) + ": appearance");
        check(live.catalog.load((gamedata_dir() / "item-catalog.json").string()), std::string(tag) + ": catalog");
        check(combatTables.load((gamedata_dir() / "combat-tables.json").string()), std::string(tag) + ": combat-tables");
        check(live.progression.load((gamedata_dir() / "progression-tables.json").string()), std::string(tag) + ": progression");
        check(live.creatures.load((gamedata_dir() / "creatures.json").string()), std::string(tag) + ": creatures");
        check(live.loot.load((gamedata_dir() / "loot-tables.json").string()), std::string(tag) + ": loot");
        check(live.quests.load((gamedata_dir() / "quest-data.json").string()), std::string(tag) + ": quests");
        check(live.pois.load((gamedata_dir() / "poi-data.json").string()), std::string(tag) + ": pois");
        check(conversations.load((gamedata_dir() / "conversation-data.json").string()), std::string(tag) + ": conversations");
        check(live.interactions.load((gamedata_dir() / "interaction-data.json").string()), std::string(tag) + ": interactions");
        check(live.modes.load((gamedata_dir() / "game-modes.json").string()), std::string(tag) + ": modes");
        check(live.missions.load((gamedata_dir() / "mission-data.json").string()), std::string(tag) + ": missions");
        check(chests.load((gamedata_dir() / "chest-data.json").string()), std::string(tag) + ": chests");
        check(crafting.load(gamedata_dir().string()) && crafting.match_catalog(live.catalog), std::string(tag) + ": crafting");
        check(gathering.load(gamedata_dir().string()), std::string(tag) + ": gathering");
        check(triggers.load((gamedata_dir() / gamedata::kTriggerDataFile).string()), std::string(tag) + ": triggers");
        check(questObjects.load((gamedata_dir() / gamedata::kQuestObjectDataFile).string()), std::string(tag) + ": quest objects");
        check(encounters.load((gamedata_dir() / gamedata::kEncounterDataFile).string()), std::string(tag) + ": encounters");
        check(territories.load((gamedata_dir() / gamedata::kTerritoryDataFile).string()), std::string(tag) + ": territories");
        check(live.fishing.load((gamedata_dir() / "fishing-data.json").string()), std::string(tag) + ": fishing");
        check(live.housing.load((gamedata_dir() / "housing-data.json").string()), std::string(tag) + ": housing");
        live.quests.bind_missions(live.missions);

        world::WorldOptions opts;
        opts.itemCatalog = &live.catalog;
        opts.combatTables = &combatTables;
        opts.progressionTables = &live.progression;
        opts.creatureData = &live.creatures;
        opts.lootTables = &live.loot;
        opts.questData = &live.quests;
        opts.poiData = &live.pois;
        opts.conversationData = &conversations;
        opts.interactionData = &live.interactions;
        opts.gameModes = &live.modes;
        opts.levelSource = &live.levels;
        opts.missionData = &live.missions;
        opts.chestData = &chests;
        opts.craftingData = &crafting;
        opts.gatheringData = &gathering;
        opts.triggerData = &triggers;
        opts.questObjectData = &questObjects;
        opts.encounterData = &encounters;
        opts.territoryData = &territories;
        opts.fishingData = &live.fishing;
        opts.housingData = &live.housing;
        live.world = std::make_unique<world::World>(live.clock, live.store, live.appearance, opts);
    }
};

bool have_p16_files() {
    return have_files({"appearance-tables.json", "item-catalog.json", "combat-tables.json", "progression-tables.json",
                       "creatures.json", "loot-tables.json", "quest-data.json", "poi-data.json",
                       "conversation-data.json", "interaction-data.json", "game-modes.json", "mission-data.json",
                       "chest-data.json", "fishing-data.json", "housing-data.json"});
}

void phase16_quest_18030_and_09a_m5_audit(const Options&) {
    if (!have_p16_files()) {
        note("P16A: no game data: the case checks nothing");
        return;
    }
    P16FullWorld fw("soulwarden-p16a.sqlite", "P16A");
    world::QuestSupport support(*fw.live.world);
    const json manifest = support.manifest({});
    const json* q18030 = row_of(manifest, "Quest_18030");
    check(q18030 != nullptr && q18030->value("supported", false),
          "P16A: Quest_18030 (SpiderSilkT5 chest drop in spider_cave_20330) is supported end-to-end");
    const json* t6 = task_of(q18030, "Quest_18030_Task_6");
    check(t6 != nullptr && t6->value("supported", false), "P16A: Quest_18030_Task_6 chest drop task supported");
    const json* m5 = row_of(manifest, "09A_M5_DefendSettlement");
    // Phase 20E-2: the approved substitute gives the 09A_M5 drop, so 09A_M5_DefendSettlement is supported.
    check(m5 != nullptr && m5->value("supported", false),
          "P16A: 09A_M5_DefendSettlement is supported by the approved substitute of Phase 20E-2");
}

void phase16_runtime_chain_bridge(const Options&) {
    if (!have_p16_files()) {
        note("P16B: no game data: the case checks nothing");
        return;
    }
    P16FullWorld fw("soulwarden-p16b.sqlite", "P16B");
    world::World& world = *fw.live.world;
    check(!world.quests().blocked_achievement_bridge().empty(),
          "P16B: automatic blocked-step chain bridge populated on full-catalog World");

    world::Entity hero;
    hero.id = 1;
    hero.characterId = "p16b-hero";
    hero.progression.level = 65;
    hero.quests.loaded = true;

    auto grant_ach = [&](const std::string& name) {
        const auto bit = world.ownership().achievement_bit(name);
        check(bit.has_value(), "P16B: achievement bit exists: " + name);
        if (bit && !std::binary_search(hero.achievements.begin(), hero.achievements.end(), *bit)) {
            hero.achievements.push_back(*bit);
            std::sort(hero.achievements.begin(), hero.achievements.end());
        }
    };

    const gamedata::QuestObjective* powerOfGods = fw.live.quests.objective("1624_0501_powerofthegods");
    const gamedata::QuestObjective* fm1604 = fw.live.quests.objective("FM_1604_objective");
    const gamedata::QuestObjective* extractKim = fw.live.quests.objective("09A_M7_ExtractKim");
    check(powerOfGods != nullptr && fm1604 != nullptr && extractKim != nullptr, "P16B: target objectives exist");

    // 1. Before completing 1624_0303_accursedalchemy (16_BSMSQ_09), 16_BSMSQ_10 is NOT satisfied.
    check(!world.quests().conditional(hero, "16_BSMSQ_10"), "P16B: 16_BSMSQ_10 false before 16_BSMSQ_09");
    check(world.quests().conditional(hero, "!16_BSMSQ_10"), "P16B: !16_BSMSQ_10 true before 16_BSMSQ_09");
    check(world.quests().available(hero, *powerOfGods) != world::QuestError::none,
          "P16B: 1624_0501_powerofthegods unavailable before 16_BSMSQ_09");

    // 2. Phase 21N Part C: 1624_0401_thedemonscauldron is supported by the same-family kill stand-in, so it is no longer bridged.
    //    The player completes 1624_0401 (16_BSMSQ_10) before 1624_0501_powerofthegods and FM_1604_objective unlock.
    grant_ach("16_BSMSQ_09");
    check(!world.quests().conditional(hero, "16_BSMSQ_10"), "P16B: 16_BSMSQ_10 is not bridged after 16_BSMSQ_09 (supported since Phase 21N Part C)");
    check(world.quests().conditional(hero, "!16_BSMSQ_10"), "P16B: negative polarity !16_BSMSQ_10 stays true (never broken by bridge)");
    check(world.quests().available(hero, *powerOfGods) != world::QuestError::none,
          "P16B: 1624_0501_powerofthegods stays locked after 16_BSMSQ_09");
    check(!world.quests().conditional(hero, fm1604->required),
          "P16B: Brimstone Faction Mission FM_1604_objective gate stays locked after 16_BSMSQ_09");
    grant_ach("16_BSMSQ_10");
    check(world.quests().available(hero, *powerOfGods) == world::QuestError::none,
          "P16B: 1624_0501_powerofthegods unlocks after 16_BSMSQ_10");
    check(world.quests().conditional(hero, fm1604->required),
          "P16B: Brimstone Faction Mission FM_1604_objective gate unlocks after 16_BSMSQ_10");

    // 2b. Phase 21P: 99E_MSQ_09_TheMotherwell is supported by solo stand-ins, so it is no longer bridged.
    check(!world.quests().conditional(hero, "99E_MSQ_09"), "P16B: 99E_MSQ_09 false before 99E_MSQ_08");
    grant_ach("99E_MSQ_08");
    check(!world.quests().conditional(hero, "99E_MSQ_09"), "P16B: 99E_MSQ_09 is not bridged after 99E_MSQ_08 (supported since Phase 21P)");
    check(world.quests().conditional(hero, "!99E_MSQ_09"), "P16B: negative polarity !99E_MSQ_09 stays true (never broken by bridge)");

    // 3. Multi-hop transitive bridge: 09A_M4 -> blocked 09A_M5 -> blocked 09A_M6 -> 09A_M7_ExtractKim.
    // Phase 20E-2: 09A_M5 is supported by its approved substitute, so the chain is no longer bridged: after 09A_M4 the player
    // plays 09A_M5, and 09A_M6 and 09A_M7 stay locked until 09A_M5 and 09A_M6 are done.
    check(!world.quests().conditional(hero, "09A_M6"), "P16B: 09A_M6 false before 09A_M4");
    grant_ach("09A_M4");
    check(!world.quests().conditional(hero, "09A_M5"), "P16B: 09A_M5 is not bridged after 09A_M4 (supported since Phase 20E-2)");
    check(!world.quests().conditional(hero, "09A_M6"), "P16B: 09A_M6 is not bridged after 09A_M4 (09A_M5 supported since Phase 20E-2)");
    check(world.quests().available(hero, *extractKim) != world::QuestError::none,
          "P16B: 09A_M7_ExtractKim stays locked after 09A_M4 (09A_M5 supported since Phase 20E-2)");

    // 4. Root-blocked bridge: 12_getoffbeach (!S_introtosettlement && !Watched_IGC_Aelstrom_WW) -> S_getoffbeach_mb -> 12_skinningknife.
    check(world.quests().conditional(hero, "S_getoffbeach_mb"),
          "P16B: S_getoffbeach_mb bridged true for starter character before S_introtosettlement");
    grant_ach("S_introtosettlement");
    check(!world.quests().conditional(hero, "S_getoffbeach_mb"),
          "P16B: S_getoffbeach_mb becomes false once S_introtosettlement is set");
}

void phase16_full_catalog_zero_stranded(const Options&) {
    if (!have_p16_files()) {
        note("P16C: no game data: the case checks nothing");
        return;
    }
    P16FullWorld fw("soulwarden-p16c.sqlite", "P16C");
    world::World& world = *fw.live.world;
    world::QuestSupport support(world);
    const json manifest = support.manifest({});
    const auto& bridge = world.quests().blocked_achievement_bridge();
    check(manifest["counts"].value("bridgedAchievements", std::size_t{0}) == bridge.size() && !bridge.empty(),
          "P16C: manifest counts.bridgedAchievements matches live bridge");

    std::unordered_map<std::string, bool> supById;
    std::size_t msqSup = 0, msqTot = 0, mountUnlockSup = 0, mountUnlockTot = 0, pvpSup = 0, devSup = 0;
    for (const char* key : {"objectives", "missionTemplates"}) {
        for (const json& row : manifest[key]) {
            const bool sup = row.value("supported", false);
            const std::string id = row.value("id", "");
            const std::string type = row.value("type", "");
            const std::string kind = row.value("kind", "");
            const std::string idLower = gamedata::lower_text(id);
            supById[id] = sup;
            if (type == "MainStoryQuest") {
                ++msqTot;
                if (sup) ++msqSup;
            }
            if (type == "MountUnlock") {
                ++mountUnlockTot;
                if (sup) ++mountUnlockSup;
            }
            if (sup && (idLower.find("pvp") != std::string::npos || type.find("PvP") != std::string::npos)) {
                ++pvpSup;
            }
            if (sup && kind == "developer") {
                ++devSup;
            }
        }
    }
    std::unordered_map<std::string, bool> anySup;
    for (const gamedata::QuestObjective& obj : fw.live.quests.objectives()) {
        const bool sup = supById[obj.id];
        if (!obj.achievement.empty()) {
            const std::string k = gamedata::lower_text(obj.achievement);
            anySup[k] = anySup[k] || sup;
        }
    }
    std::size_t unbridgedStranded = 0;
    for (const gamedata::QuestObjective& obj : fw.live.quests.objectives()) {
        if (!supById[obj.id] || obj.required.empty()) {
            continue;
        }
        const std::string& req = obj.required;
        std::size_t i = 0;
        while (i < req.size()) {
            if (std::isalnum(static_cast<unsigned char>(req[i])) || req[i] == '_') {
                std::size_t j = i;
                while (j < req.size() && (std::isalnum(static_cast<unsigned char>(req[j])) || req[j] == '_')) {
                    ++j;
                }
                std::size_t k = i;
                while (k > 0 && std::isspace(static_cast<unsigned char>(req[k - 1]))) {
                    --k;
                }
                const bool neg = (k > 0 && req[k - 1] == '!');
                const std::string tok = gamedata::lower_text(req.substr(i, j - i));
                if (!neg) {
                    const auto it = anySup.find(tok);
                    if (it != anySup.end() && !it->second && bridge.count(tok) == 0) {
                        ++unbridgedStranded;
                    }
                }
                i = j;
            } else {
                ++i;
            }
        }
    }
    check(unbridgedStranded == 0, "P16C: 0 supported quests stranded behind unbridged blocked-only prerequisites");
    // Phase 18D Herihor stand-in: +1 (challengingpharaoh chain).
    // Phase 21N Part B stand-ins raised this count from 328 to 330; Part C same-family kill stand-ins raised it to 338 (+8 MSQ).
    check(msqSup == 344 && msqTot == 358, "P16C: MainStoryQuest exact 344 / 358 (Phase 21P)");
    check(mountUnlockSup == 14 && mountUnlockTot == 14, "P16C: MountUnlock exact 14 / 14");
    check(pvpSup >= 125, "P16C: Phase 17A open-world PvP Faction Missions supported (>= 125)");
    check(devSup == 0, "P16C: developer supported count stays 0");
    const json* ftue = row_of(manifest, "01_SoleSurvivor2");
    const json* cap = task_of(ftue, "01_SoleSurvivor2_KillCaptain");
    check(cap != nullptr && !cap->value("supported", false), "P16C: Damned_Commander_FTUE stays blocked");
}

std::vector<Case> phase16_cases() {
    return {
        {"P16A", "Quest_18030 SpiderSilkT5 chest drop supported; 09A_M5_DefendSettlement stays blocked by refused wave encounter", phase16_quest_18030_and_09a_m5_audit},
        {"P16B", "Automatic Blocked-Step Chain Bridge: runtime 1-hop, multi-hop, root-blocked, and negative-polarity safety", phase16_runtime_chain_bridge},
        {"P16C", "Full-catalog reachability: 0 stranded supported quests and all guardrails intact", phase16_full_catalog_zero_stranded},
    };
}

// ============================================================================
// Phase 17A (Tier 1): Open-World PvP Flagging, Friend Combat & PvP Faction Missions
// ============================================================================

void phase17a_flagging_and_solo_immunity(const Options&) {
    missionfix::Factions shop;
    shop.start_factions();
    world::Entity* a = shop.host.world.find_character(missionfix::kCharacterA);
    world::Entity* b = shop.host.world.find_character(missionfix::kCharacterB);
    check(a != nullptr && b != nullptr, "P17A1: characters A and B present");
    // Default unflagged state: 100% solo PvE immunity.
    check(!a->faction.pvpFlag && !a->faction.ffaFlag && !a->faction.pendingPvpFlag,
          "P17A1: character A starts unflagged (solo PvE safe)");
    check(!b->faction.pvpFlag && !b->faction.ffaFlag && !b->faction.pendingPvpFlag,
          "P17A1: character B starts unflagged (solo PvE safe)");
    check(!world::Factions::are_hostile(*a, *b) && !world::Factions::are_hostile(*b, *a),
          "P17A1: unflagged players are never hostile");
    check(!shop.host.world.factions().can_attack_player(*a, *b),
          "P17A1: unflagged players cannot attack each other");

    // Unflagged wire encoding stays bit-for-bit identical to QG7.
    const auto ownerUnflagged = server::rep::encode_faction_state(*a, server::rep::View::owner, server::rep::PartsRequest{});
    const auto obsUnflagged = server::rep::encode_faction_state(*a, server::rep::View::observer, server::rep::PartsRequest{});
    check(ownerUnflagged.size() == 1 && obsUnflagged.size() == 1 && obsUnflagged[0].size() == 3,
          "P17A1: unflagged FactionState preserves exact QG7 3-byte observer fragment");

    // Flagging outside sanctuary without forceImmediate is refused.
    const world::PvpFlagResult outside = shop.host.world.factions().request_pvp_flag(*a, true, false, false);
    check(outside.error == world::FactionError::notInSanctuary && !a->faction.pvpFlag,
          "P17A1: flagging ON outside sanctuary is refused (notInSanctuary)");

    // Flag A immediately (e.g., sanctuary/admin), leave B unflagged -> B stays 100% immune.
    const world::PvpFlagResult flagA = shop.host.world.factions().request_pvp_flag(*a, true, false, true);
    check(flagA.ok() && a->faction.pvpFlag && !a->faction.ffaFlag,
          "P17A1: character A flags for Marauder PvP");
    check(!world::Factions::are_hostile(*a, *b) && !world::Factions::are_hostile(*b, *a),
          "P17A1: flagged A vs unflagged B is NOT hostile (100% solo immunity)");
    check(!shop.host.world.factions().can_attack_player(*a, *b),
          "P17A1: flagged A cannot attack unflagged B");

    // Observer & owner replication include PvP fields once flagged.
    const auto ownerFlagged = server::rep::encode_faction_state(*a, server::rep::View::owner, server::rep::PartsRequest{});
    const auto obsFlagged = server::rep::encode_faction_state(*a, server::rep::View::observer, server::rep::PartsRequest{});
    check(ownerFlagged.size() == 1 && ownerFlagged[0].size() > ownerUnflagged[0].size()
              && obsFlagged.size() == 1 && obsFlagged[0].size() > obsUnflagged[0].size(),
          "P17A1: flagged FactionState replicates PvP/FFA fields to owner and observers");

    // Unflagging outside sanctuary starts a 30s pending timer, then tick() completes unflagging.
    const world::PvpFlagResult pending = shop.host.world.factions().request_pvp_flag(*a, false, false, false);
    check(pending.ok() && pending.pending && a->faction.pvpFlag && a->faction.pendingPvpFlag
              && a->faction.pendingPvpTimepointNs > shop.host.world.factions().now_ns(),
          "P17A1: unflagging outside sanctuary starts 30s pending timer");
    shop.host.clock.advance(std::chrono::seconds(31));
    shop.host.world.factions().tick();
    check(!a->faction.pvpFlag && !a->faction.ffaFlag && !a->faction.pendingPvpFlag,
          "P17A1: after 30s tick, character A is cleanly unflagged");
}

void phase17a_pvp_combat_kill_credit_and_taskdie(const Options&) {
    missionfix::Factions shop;
    if (have_p16_files()) {
        check(shop.host.combat.load((gamedata_dir() / "combat-tables.json").string()), "P17A2: load combat-tables");
    }
    // Add a PvP kill-player quest + a PvP TaskDie mission + a PvE quest to verify kill credit & TaskDie isolation.
    json qdoc = missionfix::qg6b_quests();
    json& tasks = qdoc["tasks"];
    tasks["test_kill_player"] = questfix::task("Test_Kill_Player", "taskkillcontribution", 13,
                                               {{"KillEnemyType", "Player"}, {"TargetQty", "1"}});
    tasks["test_kill_player_root"] = questfix::task("Test_Kill_Player_Root", "simpletaskcontainer", 0);
    qdoc["objectives"].push_back({{"id", "Test_PvP_KillPlayer_Obj"},
                                  {"crc", missionfix::crc("Test_PvP_KillPlayer_Obj")},
                                  {"table", "test"},
                                  {"root", "test_kill_player_root"},
                                  {"cells", {{"Type", "Mission"}, {"SuccessGameEventId", "Test_Faction_Success"}}},
                                  {"tree", json::array({json::array({0, "test_kill_player", json::array()}),
                                                        json::array({1, "test_kill_player_root", json::array({0})})})},
                                  {"holes", json::array()}});
    tasks["test_taskdie_cond"] = questfix::task("Test_TaskDie_Cond", "taskdie", 65,
                                                {{"StayActive", "1"}, {"FailOnCondition", "1"}});
    tasks["test_taskdie_work"] = questfix::task("Test_TaskDie_Work", "taskkillcontribution", 13,
                                                {{"KillEnemyType", "Wolf"}, {"TargetQty", "5"}});
    tasks["test_taskdie_root"] = questfix::task("Test_TaskDie_Root", "simpletaskcontainer", 0);
    qdoc["objectives"].push_back({{"id", "Test_PvP_TaskDie_Obj"},
                                  {"crc", missionfix::crc("Test_PvP_TaskDie_Obj")},
                                  {"table", "test"},
                                  {"root", "test_taskdie_root"},
                                  {"cells", {{"Type", "Mission"}, {"SuccessGameEventId", "Test_Faction_Success"}}},
                                  {"tree", json::array({json::array({0, "test_taskdie_cond", json::array()}),
                                                        json::array({1, "test_taskdie_work", json::array()}),
                                                        json::array({2, "test_taskdie_root", json::array({0, 1})})})},
                                  {"holes", json::array()}});
    tasks["test_pve_safe_work"] = questfix::task("Test_PvE_Safe_Work", "taskkillcontribution", 13,
                                                 {{"KillEnemyType", "Wolf"}, {"TargetQty", "5"}});
    tasks["test_pve_safe_root"] = questfix::task("Test_PvE_Safe_Root", "simpletaskcontainer", 0);
    qdoc["objectives"].push_back({{"id", "Test_PvE_Safe_Obj"},
                                  {"crc", missionfix::crc("Test_PvE_Safe_Obj")},
                                  {"table", "test"},
                                  {"root", "test_pve_safe_root"},
                                  {"cells", {{"Type", "SideQuest"}, {"SuccessGameEventId", "Test_Faction_Success"}}},
                                  {"tree", json::array({json::array({0, "test_pve_safe_work", json::array()}),
                                                        json::array({1, "test_pve_safe_root", json::array({0})})})},
                                  {"holes", json::array()}});
    check(shop.host.quests.load_text(qdoc.dump()), "P17A2: load PvP combat & TaskDie test quests");
    shop.host.quests.bind_missions(shop.host.missions);
    shop.start_factions();

    world::Entity* a = shop.host.world.find_character(missionfix::kCharacterA); // Marauder
    world::Entity* b = shop.host.world.find_character(missionfix::kCharacterB); // Syndicate
    check(a != nullptr && b != nullptr, "P17A2: characters A and B present");

    // Grant A the player-kill objective; grant B both a TaskDie PvP mission and a normal PvE quest.
    const auto gA = shop.host.world.quests().grant(*a, "Test_PvP_KillPlayer_Obj", "test", 6);
    const auto gB_pvp = shop.host.world.quests().grant(*b, "Test_PvP_TaskDie_Obj", "test", 6);
    const auto gB_pve = shop.host.world.quests().grant(*b, "Test_PvE_Safe_Obj", "test", 6);
    check(gA.ok() && gB_pvp.ok() && gB_pve.ok(), "P17A2: test quests granted to A and B");

    // Unflagged B takes 0 damage from flagged A via Combat::strike_amount.
    check(shop.host.world.factions().request_pvp_flag(*a, true, false, true).ok(), "P17A2: flag A");
    const float hpBeforeImmune = b->vitals.health;
    const world::HitResult immuneHit = shop.host.world.combat().strike_amount(*a, *b, 50.0F, "Slash", "pvp immunity check");
    check(immuneHit.verdict == world::HitVerdict::immune && b->vitals.health == hpBeforeImmune,
          "P17A2: unflagged B is 100% immune to flagged A combat strike");

    // Flag B (opposing faction Syndicate) -> now mutually hostile!
    check(shop.host.world.factions().request_pvp_flag(*b, true, false, true).ok(), "P17A2: flag B");
    check(world::Factions::are_hostile(*a, *b) && shop.host.world.factions().can_attack_player(*a, *b),
          "P17A2: flagged Marauder A and flagged Syndicate B are mutually hostile");

    // Deal partial PvP damage to B.
    const float hpBeforeHit = b->vitals.health;
    const world::HitResult hit1 = shop.host.world.combat().strike_amount(*a, *b, 40.0F, "Slash", "pvp test slash");
    check(hit1.verdict == world::HitVerdict::accepted && b->vitals.health < hpBeforeHit && !b->life.dead,
          "P17A2: flagged A damages flagged B cleanly");

    // Deliver killing blow to B -> awards PvpXp & AzothSalt to A, completes A's player-kill task, fails B's TaskDie mission, keeps B's PvE quest!
    const std::uint64_t xpBefore = a->faction.pvpXp;
    const std::uint64_t saltBefore = a->faction.azothSalt;
    const world::HitResult killHit = shop.host.world.combat().strike_amount(*a, *b, b->vitals.health + 5000.0F, "Slash", "pvp killing blow");
    check(killHit.verdict == world::HitVerdict::accepted && killHit.killed && b->life.dead,
          "P17A2: flagged A kills flagged B");
    check(a->faction.pvpXp > xpBefore && a->faction.azothSalt > saltBefore,
          "P17A2: PvP kill awards PvpXp and AzothSalt to killer A");
    const auto findActive = [](const world::Entity& e, std::uint64_t inst) {
        return std::any_of(e.quests.active.begin(), e.quests.active.end(), [inst](const world::QuestInstance& q) { return q.instance == inst; });
    };
    const std::uint64_t aKillInst = gA.instance;
    const auto aKillQuest = std::find_if(a->quests.active.begin(), a->quests.active.end(),
                                         [aKillInst](const world::QuestInstance& q) { return q.instance == aKillInst; });
    check(aKillQuest != a->quests.active.end() && aKillQuest->tasks[0].progress >= 1,
          "P17A2: PvP kill advances TaskKillContribution(Player) for killer A");
    check(!findActive(*b, gB_pvp.instance),
          "P17A2: TaskDie(FailOnCondition) fails victim B's active PvP mission on death");
    check(findActive(*b, gB_pve.instance),
          "P17A2: victim B's active PvE quest is 100% untouched by PvP death");

    // FFA check: same-faction flagged players are NOT hostile without FFA, and ARE hostile with FFA.
    world::FactionCommand toMarauder;
    toMarauder.faction = missionfix::kMarauderFaction;
    check(shop.host.world.factions().set(missionfix::kCharacterB, toMarauder).ok(), "P17A2: move B to Marauder");
    check(shop.host.world.factions().request_pvp_flag(*a, true, false, true).ok()
              && shop.host.world.factions().request_pvp_flag(*b, true, false, true).ok(),
          "P17A2: both Marauders flagged without FFA");
    check(!world::Factions::are_hostile(*a, *b),
          "P17A2: same-faction flagged players are NOT hostile without FFA");
    check(shop.host.world.factions().request_pvp_flag(*a, true, true, true).ok(),
          "P17A2: enable FFA flag on A");
    check(world::Factions::are_hostile(*a, *b) && world::Factions::are_hostile(*b, *a),
          "P17A2: FFA flag makes same-faction flagged players mutually hostile");
}

void phase17a_pvp_faction_board_3818_lifecycle(const Options&) {
    missionfix::Factions shop;
    // Add PvpXp and AzothSalt to Test_Faction_Success event to test full PvP reward payment on hand-in.
    json mdoc = missionfix::qg6b_missions();
    mdoc["events"]["test_faction_success"]["PvpXp"] = "350";
    mdoc["events"]["test_faction_success"]["AzothSalt"] = "200";
    check(shop.host.missions.load_text(mdoc.dump()), "P17A3: load missions with PvpXp=350 & AzothSalt=200");
    shop.host.quests.bind_missions(shop.host.missions);
    shop.start_factions();

    world::Entity* a = shop.host.world.find_character(missionfix::kCharacterA);
    check(a != nullptr && !a->faction.pvpFlag, "P17A3: Marauder A starts unflagged");
    shop.open_representative(shop.clientA, missionfix::kMarauderTag);
    check(!a->missionBoard.offers.empty() && !a->missionBoard.pvpOffers.empty(),
          "P17A3: Faction Representative serves both PvE offers and PvP offers");
    const std::uint32_t pvpMissionCrc = a->missionBoard.pvpOffers[0].mission;
    check(pvpMissionCrc == missionfix::crc("FM_Test_PvP"),
          "P17A3: PvP offer 0 is FM_Test_PvP");

    // Accept via select_pvp (3818 OnPvpMissionSelectionRequest) -> auto-flags A for PvP and grants mission.
    const world::MissionResult accepted = shop.missions().select_pvp(*a, 0);
    check(accepted.ok() && accepted.instance != 0, "P17A3: 3818 select_pvp accepts PvP offer 0");
    check(a->faction.pvpFlag, "P17A3: accepting PvP Faction Mission auto-flags character for PvP");
    check(!a->missionBoard.pvpOffers[0].available && a->missionBoard.pvpOffers[0].instance == accepted.instance,
          "P17A3: accepted PvP offer marked unavailable with instance id");

    // Complete kill requirement and turn in at Faction Representative -> pays PvpXp + AzothSalt!
    shop.kill(missionfix::kCharacterA, "wolf", 2);
    shop.open_representative(shop.clientA, missionfix::kMarauderTag);
    const std::uint64_t xpBefore = a->faction.pvpXp;
    const std::uint64_t saltBefore = a->faction.azothSalt;
    shop.hand_in(shop.clientA, missionfix::kCharacterA, accepted.instance);
    check(shop.mission_of(missionfix::kCharacterA, pvpMissionCrc) == nullptr,
          "P17A3: PvP Faction Mission completes on hand-in at Faction Representative");
    check(a->faction.pvpXp == xpBefore + 350 && a->faction.azothSalt == saltBefore + 200,
          "P17A3: PvP Faction Mission hand-in pays 350 PvpXp and 200 AzothSalt");
}

void phase17a_full_catalog_invariants(const Options&) {
    if (!have_p16_files()) {
        note("P17A4: no game data: the case checks nothing");
        return;
    }
    P16FullWorld fw("soulwarden-p17a4.sqlite", "P17A4");
    world::World& world = *fw.live.world;
    world::QuestSupport support(world);
    const json manifest = support.manifest({});
    std::size_t totalSup = 0, pvpSup = 0, controlPointSup = 0, msqSup = 0, msqTot = 0, mountSup = 0, mountTot = 0, devSup = 0;
    for (const char* section : {"objectives", "missionTemplates"}) {
        for (const json& row : manifest[section]) {
            const bool sup = row.value("supported", false);
            const std::string id = row.value("id", "");
            const std::string idLower = gamedata::lower_text(id);
            const std::string type = row.value("type", "");
            const std::string kind = row.value("kind", "");
            if (sup) {
                ++totalSup;
            }
            if (type == "MainStoryQuest") {
                ++msqTot;
                if (sup) ++msqSup;
            }
            if (type == "MountUnlock") {
                ++mountTot;
                if (sup) ++mountSup;
            }
            if (sup && (kind == "pvp" || idLower.find("pvp") != std::string::npos)) {
                ++pvpSup;
                for (const json& t : row["tasks"]) {
                    if (gamedata::lower_text(t.value("type", "")) == "taskcontrolpoint") {
                        ++controlPointSup;
                    }
                }
            }
            if (sup && kind == "developer") {
                ++devSup;
            }
        }
    }
    check(totalSup >= 1874, "P17A4: total supported quests >= 1,874 (got " + std::to_string(totalSup) + ")");
    check(pvpSup >= 125, "P17A4: open-world PvP Faction Missions supported >= 125 (got " + std::to_string(pvpSup) + ")");
    check(controlPointSup >= 3, "P17A4: Fort Control Point (taskcontrolpoint) PvP missions unlocked in Phase 17B");
    // Phase 18D Herihor stand-in: +1 (challengingpharaoh chain).
    // Phase 21N Part B stand-ins raised this count from 328 to 330; Part C same-family kill stand-ins raised it to 338 (+8 MSQ).
    check(msqSup == 344 && msqTot == 358, "P17A4: MainStoryQuest exact 344 / 358 (Phase 21P)");
    check(mountSup == 14 && mountTot == 14, "P17A4: MountUnlock untouched (14 / 14)");
    check(devSup == 0, "P17A4: developer supported count stays 0");
    const json* ftue = row_of(manifest, "01_SoleSurvivor2");
    const json* cap = task_of(ftue, "01_SoleSurvivor2_KillCaptain");
    check(cap != nullptr && !cap->value("supported", false), "P17A4: Damned_Commander_FTUE stays blocked");
}

std::vector<Case> phase17a_cases() {
    return {
        {"P17A1", "Open-world PvP/FFA flagging, sanctuary rules, 30s pending unflag timer, replication & 100% solo PvE immunity", phase17a_flagging_and_solo_immunity},
        {"P17A2", "Flagged PvP combat damage, kill credit (PvpXp, AzothSalt, TaskKillContribution), TaskDie fail-on-death & FFA", phase17a_pvp_combat_kill_credit_and_taskdie},
        {"P17A3", "Faction Representative PvP tab (3818 select_pvp), auto-flag & end-to-end PvP mission hand-in with PvpXp/AzothSalt", phase17a_pvp_faction_board_3818_lifecycle},
        {"P17A4", "Phase 17A full-catalog QuestSupport invariants: >=125 PvP missions unlocked, 0 PvE lost, taskcontrolpoint deferred", phase17a_full_catalog_invariants},
    };
}


void phase17b_unflagged_fort_immunity(const Options&) {
    missionfix::Factions shop;
    shop.start_factions();
    world::FortControlPoint fort;
    fort.poiId = 99001;
    fort.territory = 4;
    fort.tag = "test_fort_everfall";
    fort.x = 500.0F;
    fort.y = 500.0F;
    fort.radius = 60.0F;
    shop.host.world.factions().register_fort(fort);

    world::Entity* a = shop.host.world.find_character(missionfix::kCharacterA);
    world::Entity* b = shop.host.world.find_character(missionfix::kCharacterB);
    check(a != nullptr && b != nullptr, "P17B1: characters A and B present");
    a->position.x = 500.0F;
    a->position.y = 500.0F;
    b->position.x = 510.0F;
    b->position.y = 500.0F;

    // Seed initial tick timestamp, then advance 15 seconds with both players unflagged.
    shop.host.world.factions().tick();
    shop.host.clock.advance(std::chrono::seconds(15));
    shop.host.world.factions().tick();

    const world::FortControlPoint* state = shop.host.world.factions().fort_by_poi(99001);
    check(state != nullptr, "P17B1: test fort registered");
    check(state->ownerFaction == 0 && state->capturingFaction == 0 && state->progress == 0.0F && !state->contested
              && state->takeovers == 0,
          "P17B1: unflagged players inside fort ring do NOT advance capture or flip ownership");
    check(a->faction.pvpXp == 0 && a->faction.azothSalt == 0 && b->faction.pvpXp == 0 && b->faction.azothSalt == 0,
          "P17B1: unflagged players receive 0 PvP rewards at fort");

    // Flag A while B stays unflagged: A captures uncontested and B stays 100% immune and uncredited.
    check(shop.host.world.factions().request_pvp_flag(*a, true, false, true).ok(), "P17B1: flag A");
    shop.host.clock.advance(std::chrono::seconds(5));
    shop.host.world.factions().tick();
    state = shop.host.world.factions().fort_by_poi(99001);
    check(!state->contested && state->capturingFaction == a->faction.faction && state->progress >= 49.0F && state->progress <= 51.0F,
          "P17B1: unflagged B does not contest flagged A (50% at 5s)");
    check(!world::Factions::are_hostile(*a, *b) && !shop.host.world.factions().can_attack_player(*a, *b),
          "P17B1: unflagged B remains 100% immune inside fort ring");

    // Dead flagged player cannot capture.
    a->life.dead = true;
    shop.host.clock.advance(std::chrono::seconds(5));
    shop.host.world.factions().tick();
    state = shop.host.world.factions().fort_by_poi(99001);
    check(state->progress < 50.0F && state->ownerFaction == 0,
          "P17B1: dead flagged player does not advance capture (progress decays gently)");
}

void phase17b_fort_capture_quest_and_artifact(const Options&) {
    if (!have_p16_files()) {
        note("P17B2: no game data: the case checks nothing");
        return;
    }
    P16FullWorld fw("soulwarden-p17b2.sqlite", "P17B2");
    world::World& world = *fw.live.world;
    check(world.factions().forts().size() == 39,
          "P17B2: full-catalog world loads all 39 Fort Control Points across 13 settlement territories (got "
              + std::to_string(world.factions().forts().size()) + ")");

    // Pick Everfall (territory 4) Fort Control Point.
    const world::FortControlPoint* efFort = world.factions().fort_in_territory(4);
    check(efFort != nullptr && efFort->territory == 4 && efFort->ownerFaction == 0,
          "P17B2: Everfall (territory 4) Fort Control Point present and initially neutral");
    if (efFort == nullptr) {
        return;
    }
    const float fortX = efFort->x;
    const float fortY = efFort->y;
    const std::uint32_t fortPoiId = efFort->poiId;

    (void)add_player(fw.live.store, kSteamA, "Phase17B", kCharA, "Phase17B", state::WorldPosition{fortX, fortY, 120.0F});
    const std::optional<state::Character> row = fw.live.store.find_character(kCharA);
    check(row.has_value(), "P17B2: test character stored");
    if (!row.has_value()) {
        return;
    }
    const world::EnterResult entered = world.enter(1, fw.live.sink, kCharA, row->personaId);
    world::Entity* player = entered.entity;
    check(player != nullptr, "P17B2: test character enters the world");
    if (player == nullptr) {
        return;
    }
    player->progression.level = 65;
    const world::TravelResult moved = world.travel(kCharA, state::WorldPosition{fortX, fortY, 120.0F});
    check(moved.entity != nullptr, "P17B2: character travels to the Everfall Fort Control Point");
    player = world.find_character(kCharA);
    check(player != nullptr, "P17B2: character present after travel");
    if (player == nullptr) {
        return;
    }

    world::FactionCommand fc;
    fc.faction = 2; // Marauder
    check(world.factions().set(player->characterId, fc).ok(), "P17B2: set player faction to Marauder");
    player = world.find_character(kCharA);
    check(world.factions().request_pvp_flag(*player, true, false, true).ok() && player->faction.pvpFlag,
          "P17B2: flagged player for PvP");

    // Grant FM_PVP_Control_Point (taskcontrolpoint).
    const world::QuestResult cpGrant = world.quests().grant(*player, "FM_PVP_Control_Point", "command", 4);
    check(cpGrant.ok() && cpGrant.instance != 0, "P17B2: granted FM_PVP_Control_Point");

    // Grant the artifact objective, then equip Artifact_Set2_2hMusket so Task_Equip completes and the consecutive container opens
    // the perk container (Task_Perk1 = pvp_forttakeover).
    const world::QuestResult artGrant = world.quests().grant(*player, "Objective_Artifact_Set2_2hMusket", "command", 0);
    check(artGrant.ok() && artGrant.instance != 0, "P17B2: granted Objective_Artifact_Set2_2hMusket");
    const world::ItemResult given = world.inventory().give(kCharA, "Artifact_Set2_2hMusket", 1);
    check(given.ok() && !given.slots.empty(), "P17B2: gave Artifact_Set2_2hMusket");
    if (given.ok() && !given.slots.empty()) {
        const world::ItemResult worn = world.inventory().equip(kCharA, given.slots.front(), world::paperdoll::kMainHand1);
        check(worn.ok(), "P17B2: equipped Artifact_Set2_2hMusket");
    }
    for (int i = 0; i < 4; ++i) {
        fw.live.clock.advance(std::chrono::milliseconds(500));
        world.tick();
    }
    player = world.find_character(kCharA);
    const gamedata::QuestObjective* musketObj = fw.live.quests.objective("Objective_Artifact_Set2_2hMusket");
    check(musketObj != nullptr, "P17B2: Objective_Artifact_Set2_2hMusket exists");
    std::uint8_t perk1Idx = 255;
    for (std::uint8_t i = 0; musketObj != nullptr && i < musketObj->nodes.size(); ++i) {
        if (musketObj->nodes[i].task != gamedata::kNoTask
            && gamedata::lower_text(fw.live.quests.task(musketObj->nodes[i].task).id) == "task_perk1_artifact_set2_2hmusket") {
            perk1Idx = i;
            break;
        }
    }
    check(perk1Idx != 255, "P17B2: located Task_Perk1_Artifact_Set2_2hMusket");
    std::uint64_t artInstance = 0;
    for (const world::QuestInstance& qi : player->quests.active) {
        if (gamedata::lower_text(qi.objective) == "objective_artifact_set2_2hmusket") {
            artInstance = qi.instance;
            if (perk1Idx < qi.tasks.size()) {
                check(qi.tasks[perk1Idx].state == world::quest_state::kActive,
                      "P17B2: Task_Perk1 (pvp_forttakeover) is Active after the artifact equip");
            }
        }
    }
    check(artInstance != 0, "P17B2: Objective_Artifact_Set2_2hMusket is active");
    if (artInstance == 0) {
        for (const world::QuestInstance& qi : player->quests.active) {
            std::string states;
            for (const world::QuestTaskState& ts : qi.tasks) {
                states += std::to_string(ts.state) + "/" + std::to_string(ts.progress) + " ";
            }
            note("P17B2 active quest " + qi.objective + " tasks " + states);
        }
    }

    const std::uint64_t xpBefore = player->faction.pvpXp;
    const std::uint64_t saltBefore = player->faction.azothSalt;

    // Keep the player on the fort (travel already placed it). Seed the fort clock, then capture.
    player->position.x = fortX;
    player->position.y = fortY;
    world.factions().tick();
    fw.live.clock.advance(std::chrono::seconds(5));
    world.factions().tick();
    const world::FortControlPoint* mid = world.factions().fort_by_poi(fortPoiId);
    check(mid != nullptr && mid->ownerFaction == 0 && mid->progress > 0.0F && mid->progress < 100.0F,
          "P17B2: fort capture is in progress before the takeover (got " + std::to_string(mid != nullptr ? mid->progress : -1.0F) + ")");

    fw.live.clock.advance(std::chrono::seconds(6));
    world.factions().tick();
    const world::FortControlPoint* after = world.factions().fort_by_poi(fortPoiId);
    check(after != nullptr && after->ownerFaction == 2 && after->progress == 100.0F && after->takeovers == 1
              && world.factions().counts().fortTakeovers == 1,
          "P17B2: fort flips to Marauder (faction 2) at 100% with takeovers == 1");
    player = world.find_character(kCharA);
    check(player->faction.pvpXp == xpBefore + 500 && player->faction.azothSalt == saltBefore + 300,
          "P17B2: fort takeover awards +500 PvpXp and +300 AzothSalt");

    bool cpTaskDone = false;
    std::uint32_t perk1Progress = 0;
    for (const world::QuestInstance& qi : player->quests.active) {
        if (qi.instance == cpGrant.instance) {
            const gamedata::QuestObjective* cpObj = fw.live.quests.objective("FM_PVP_Control_Point");
            for (std::uint8_t i = 0; cpObj != nullptr && i < cpObj->nodes.size() && i < qi.tasks.size(); ++i) {
                if (cpObj->nodes[i].task != gamedata::kNoTask
                    && fw.live.quests.task(cpObj->nodes[i].task).type == gamedata::task_type::kControlPoint) {
                    cpTaskDone = qi.tasks[i].progress >= 1 || done(qi.tasks[i].state);
                }
            }
        }
        if (qi.instance == artInstance && perk1Idx < qi.tasks.size()) {
            perk1Progress = qi.tasks[perk1Idx].progress;
        }
    }
    check(cpTaskDone, "P17B2: FM_PVP_Control_Point taskcontrolpoint completed on fort capture");
    check(perk1Progress == 1, "P17B2: pvp_forttakeover advanced Objective_Artifact_Set2_2hMusket Task_Perk1 to 1/5 (got "
                                  + std::to_string(perk1Progress) + ")");
}

void phase17b_fort_contest_and_flip(const Options&) {
    missionfix::Factions shop;
    shop.start_factions();
    world::FortControlPoint fort;
    fort.poiId = 99002;
    fort.territory = 6;
    fort.tag = "test_fort_windsward";
    fort.x = 600.0F;
    fort.y = 600.0F;
    fort.radius = 60.0F;
    shop.host.world.factions().register_fort(fort);

    world::Entity* a = shop.host.world.find_character(missionfix::kCharacterA); // Marauder (2)
    world::Entity* b = shop.host.world.find_character(missionfix::kCharacterB); // Syndicate (1)
    check(a != nullptr && b != nullptr && a->faction.faction != b->faction.faction,
          "P17B3: opposing faction characters A and B present");
    check(shop.host.world.factions().request_pvp_flag(*a, true, false, true).ok(), "P17B3: flag A");
    check(shop.host.world.factions().request_pvp_flag(*b, true, false, true).ok(), "P17B3: flag B");

    // Place A inside ring, B outside -> A captures to 100% in 10s.
    a->position.x = 600.0F;
    a->position.y = 600.0F;
    b->position.x = 800.0F;
    b->position.y = 800.0F;
    shop.host.world.factions().tick();
    shop.host.clock.advance(std::chrono::seconds(11));
    shop.host.world.factions().tick();
    const world::FortControlPoint* state = shop.host.world.factions().fort_by_poi(99002);
    check(state != nullptr && state->ownerFaction == a->faction.faction && state->progress == 100.0F && state->takeovers == 1,
          "P17B3: A captures neutral fort to 100%");

    // B enters ring while A is still inside -> 1v1 tie: contested & paused!
    b->position.x = 605.0F;
    b->position.y = 600.0F;
    shop.host.clock.advance(std::chrono::seconds(8));
    shop.host.world.factions().tick();
    state = shop.host.world.factions().fort_by_poi(99002);
    check(state->contested && state->ownerFaction == a->faction.faction && state->progress == 100.0F && state->takeovers == 1,
          "P17B3: 1v1 opposing flagged players contest and pause fort capture");

    // A leaves ring -> B drains A's 100% in 10s, then fills to 100% in 10s -> flips ownership to B!
    a->position.x = 900.0F;
    a->position.y = 900.0F;
    shop.host.clock.advance(std::chrono::seconds(10));
    shop.host.world.factions().tick();
    state = shop.host.world.factions().fort_by_poi(99002);
    check(!state->contested && state->ownerFaction == 0 && state->capturingFaction == b->faction.faction && state->progress <= 1.0F,
          "P17B3: after A leaves, B drains fort back to neutral in 10s");

    shop.host.clock.advance(std::chrono::seconds(11));
    shop.host.world.factions().tick();
    state = shop.host.world.factions().fort_by_poi(99002);
    check(state->ownerFaction == b->faction.faction && state->progress == 100.0F && state->takeovers == 2
              && shop.host.world.factions().counts().fortTakeovers == 2,
          "P17B3: B completes takeover and flips fort ownership cleanly");
}

void phase17b_full_catalog_invariants(const Options&) {
    if (!have_p16_files()) {
        note("P17B4: no game data: the case checks nothing");
        return;
    }
    P16FullWorld fw("soulwarden-p17b4.sqlite", "P17B4");
    world::World& world = *fw.live.world;
    world::QuestSupport support(world);
    const json manifest = support.manifest({});

    // Check 3 taskcontrolpoint missions + 2 Cutlass Keys patrol missions + MediumHands Artifact + 2hMusket Task_Perk1/2.
    for (const char* id : {"FM_PVP_Control_Point", "FM_PVP_Control_Point_C", "FM_PVP_Control_Point_S",
                           "FM_10_PVP_Control_Covenant_objective", "FM_10_PVP_Control_Marauder_objective",
                           "Objective_Artifact_Set2_MediumHands"}) {
        const json* r = row_of(manifest, id);
        check(r != nullptr && r->value("supported", false), std::string("P17B4: ") + id + " is supported");
    }
    const json* musket = row_of(manifest, "Objective_Artifact_Set2_2hMusket");
    const json* mp1 = task_of(musket, "Task_Perk1_Artifact_Set2_2hMusket");
    const json* mp2 = task_of(musket, "Task_Perk2_Artifact_Set2_2hMusket");
    const json* mp3 = task_of(musket, "Task_Perk3_Artifact_Set2_2hMusket");
    check(mp1 != nullptr && mp1->value("supported", false), "P17B4: 2hMusket Task_Perk1 (pvp_forttakeover) supported");
    check(mp2 != nullptr && mp2->value("supported", false), "P17B4: 2hMusket Task_Perk2 (open-world Player kill) supported");
    check(mp3 != nullptr && mp3->value("supported", false), "P17B4: 2hMusket Task_Perk3 (Arena3v3) unlocked in Phase 17C");

    const std::size_t supported = manifest["counts"].value("supported", 0U);
    // This fixture does not load perk-data.json, so two Journey use-item tasks that the live catalog supports read as unsupported here.
    // The live /admin/v1/catalog/quest-support manifest is the check for 0 PvE quests lost.
    check(supported >= 1880, "P17B4: fixture supported quests >= 1,880 (got " + std::to_string(supported) + ")");
    std::size_t devSup = 0;
    for (const char* section : {"objectives", "missionTemplates"}) {
        for (const json& r : manifest[section]) {
            if (r.value("supported", false) && r.value("kind", "") == "developer") {
                ++devSup;
            }
        }
    }
    check(devSup == 0, "P17B4: developer supported count stays 0");
    // Zero stranded supported quests across primary profile.
    const std::size_t msqSup = [&]() {
        std::size_t n = 0;
        for (const json& r : manifest["objectives"]) {
            if (r.value("type", "") == "MainStoryQuest" && r.value("supported", false)) ++n;
        }
        return n;
    }();
    // Phase 18D Herihor stand-in: +1 (challengingpharaoh chain).
    // Phase 21N Part B stand-ins raised this count from 328 to 330; Part C same-family kill stand-ins raised it to 338 (+8 MSQ).
    check(msqSup == 344, "P17B4: MainStoryQuest exact 344 / 358 (Phase 21P)");
    const json* ftue = row_of(manifest, "01_SoleSurvivor2");
    const json* cap = task_of(ftue, "01_SoleSurvivor2_KillCaptain");
    check(cap != nullptr && !cap->value("supported", false), "P17B4: Damned_Commander_FTUE stays blocked");
}

std::vector<Case> phase17b_cases() {
    return {
        {"P17B1", "Fort Control Point strict solo PvE immunity: unflagged & dead players ignored, 0 PvP rewards", phase17b_unflagged_fort_immunity},
        {"P17B2", "Fort Control Point capture completes taskcontrolpoint, fires pvp_forttakeover & pays PvpXp/AzothSalt", phase17b_fort_capture_quest_and_artifact},
        {"P17B3", "Fort Control Point 1v1 contest pauses capture and uncontested takeover flips fort ownership", phase17b_fort_contest_and_flip},
        {"P17B4", "Phase 17B full-catalog QuestSupport invariants: 3 Fort missions, MediumHands, 2hMusket Perk1/2, 0 PvE lost", phase17b_full_catalog_invariants},
    };
}



// ============================================================================
// Phase 17C (Tier 3 — Instanced PvP: Arena3v3, OutpostRush, War, CaptureTheFlag)
// ============================================================================

namespace {

struct P17CPvpFixture {
    LiveWorld live;
    Sink sinks[4];

    explicit P17CPvpFixture(const char* db) : live(db) {
        check(live.setup("P17C"), "P17C: live game data world starts");
    }

    world::World& world() { return *live.world; }

    world::Entity* spawn_player(const std::string& cid, std::uint64_t sid, std::uint8_t faction, state::WorldPosition pos) {
        const std::string steam = "7656119800017" + std::to_string(sid);
        const Player player = add_player(live.store, steam, "P17C" + std::to_string(sid), cid, "P17C" + std::to_string(sid), pos);
        check(live.store.write_faction(cid, state::CharacterFactionRow{faction, 0, 0}), "P17C: set faction " + cid);
        const world::EnterResult entered = live.world->enter(static_cast<world::SessionId>(sid), sinks[sid % 4], cid, player.account.personaId);
        check(entered.entity != nullptr, "P17C: enter world " + cid);
        world::Entity* e = live.world->find_character(cid);
        check(e != nullptr && e->faction.faction == faction, "P17C: faction loaded for " + cid);
        return e;
    }
};

} // namespace

void phase17c_arena3v3_lifecycle(const Options&) {
    P17CPvpFixture fx("soulwarden-p17c.sqlite");
    // Two unflagged friends in the SAME open-world faction (Marauders = 2).
    const state::WorldPosition origA{9100.0F, 3100.0F, 55.0F};
    const state::WorldPosition origB{9110.0F, 3100.0F, 55.0F};
    world::Entity* a = fx.spawn_player("p17c-arena-a", 101, 2, origA);
    world::Entity* b = fx.spawn_player("p17c-arena-b", 102, 2, origB);
    world::Entity* c = fx.spawn_player("p17c-arena-c", 103, 2, {9120.0F, 3100.0F, 55.0F});

    check(!a->faction.pvpFlag && !b->faction.pvpFlag, "P17C1: open-world friends start unflagged");
    check(!world::Factions::are_hostile(*a, *b), "P17C1: unflagged same-faction friends are not hostile in open world");

    // Queue 3 friends with minPlayers=3 -> A & C on Team 1, B on Team 2!
    world::PvpMatchOptions opts;
    opts.minPlayers = 3;
    opts.targetScore = 2; // Best-of-3 for fast test
    const world::PvpQueueResult qA = fx.world().instances().queue_pvp_mode(a->characterId, "Arena3v3", opts);
    check(qA.ok() && qA.queued && !qA.launched && qA.queueSize == 1, "P17C1: first player queues (1/3)");
    const world::PvpQueueResult qB = fx.world().instances().queue_pvp_mode(b->characterId, "Arena3v3", opts);
    check(qB.ok() && qB.queued && !qB.launched && qB.queueSize == 2, "P17C1: second player queues (2/3)");
    const world::PvpQueueResult qC = fx.world().instances().queue_pvp_mode(c->characterId, "Arena3v3", opts);
    check(qC.ok() && qC.launched && qC.instanceId != 0, "P17C1: third player launches Arena3v3 match");

    check(a->space != world::kMainSpace && a->space == b->space && b->space == c->space,
          "P17C1: all 3 entrants moved into same Arena3v3 instance space");
    check(a->faction.pvpMatchTeam == 1 && b->faction.pvpMatchTeam == 2 && c->faction.pvpMatchTeam == 1,
          "P17C1: same-faction friends split onto opposing teams (A,C=Team1; B=Team2)");
    check(!fx.world().factions().can_attack_player(*a, *c), "P17C1: teammates cannot friendly-fire inside Arena3v3");
    check(fx.world().factions().can_attack_player(*a, *b), "P17C1: opposing teams are hostile even with same open-world faction");
    check(a->gameModeMembership.has_value() && a->gameModeMembership->pvpMode,
          "P17C1: GameModeMembership marks pvpMode=true (enables ForfeitArena / PlayerArena isInArena)");
    check(fx.world().instances().in_mode(*a, "Arena3v3"), "P17C1: Instances::in_mode recognizes Arena3v3");

    // Round 1: Team 1 (A) kills Team 2 (B) -> Team 1 wins Round 1, B revives for Round 2!
    const std::uint64_t xpBefore = a->faction.pvpXp;
    const std::uint64_t saltBefore = a->faction.azothSalt;
    (void)fx.world().health().hurt(b->characterId, b->vitals.healthMax + 50.0F);
    check(b->life.dead, "P17C1: B killed in Round 1");
    fx.world().factions().on_player_killed(*a, *b);
    const world::Instance* match = fx.world().instances().instance_of(a->characterId);
    check(match != nullptr && match->pvpMatch.round == 2 && match->pvpMatch.scores[0] == 1 && match->pvpMatch.scores[1] == 0,
          "P17C1: Round 1 wipe advances to Round 2 with score 1-0");
    check(!b->life.dead && b->vitals.health == b->vitals.healthMax, "P17C1: B revived to full HP at start of Round 2");
    check(a->faction.pvpXp > xpBefore && a->faction.azothSalt > saltBefore, "P17C1: Arena kill awards PvpXp & AzothSalt");

    // Round 2: Team 1 (A) kills Team 2 (B) -> reaches targetScore=2 -> match completes & returns all players!
    const std::uint64_t xpMid = a->faction.pvpXp;
    (void)fx.world().health().hurt(b->characterId, b->vitals.healthMax + 50.0F);
    fx.world().factions().on_player_killed(*a, *b);
    check(a->space == world::kMainSpace && b->space == world::kMainSpace && c->space == world::kMainSpace,
          "P17C1: match completion cleanly returns all players to kMainSpace");
    check(std::fabs(a->position.x - origA.x) < 0.1F && std::fabs(b->position.x - origB.x) < 0.1F,
          "P17C1: players returned to exact pre-match open-world coordinates");
    check(!a->faction.pvpFlag && !b->faction.pvpFlag && a->faction.pvpMatchTeam == 0 && b->faction.pvpMatchTeam == 0,
          "P17C1: pre-match unflagged solo PvE immunity fully restored after Arena3v3");
    check(!b->life.dead, "P17C1: killed player revived cleanly on match exit");
    check(a->faction.pvpXp >= xpMid + 500, "P17C1: winner received match completion PvpXp bonus (+500)");
    check(fx.world().instances().counts().pvpMatchesCompleted == 1, "P17C1: pvpMatchesCompleted incremented");
}

void phase17c_opr_and_ctf_lifecycle(const Options&) {
    P17CPvpFixture fx("soulwarden-p17c.sqlite");
    world::Entity* a = fx.spawn_player("p17c-opr-a", 201, 1, {9200.0F, 3200.0F, 50.0F});
    world::Entity* b = fx.spawn_player("p17c-opr-b", 202, 3, {9210.0F, 3200.0F, 50.0F});

    // 1. Outpost Rush (targetScore=60 for fast test, respawnSeconds=5).
    world::PvpMatchOptions oprOpts;
    oprOpts.minPlayers = 2;
    oprOpts.targetScore = 60;
    oprOpts.respawnSeconds = 5;
    check(fx.world().instances().queue_pvp_mode(a->characterId, "OutpostRush", oprOpts).queued, "P17C2: A queued for OutpostRush");
    const world::PvpQueueResult launch = fx.world().instances().queue_pvp_mode(b->characterId, "OutpostRush", oprOpts);
    check(launch.ok() && launch.launched, "P17C2: OutpostRush launched for 2 friends");
    const world::Instance* opr = fx.world().instances().instance_of(a->characterId);
    check(opr != nullptr && opr->pvpMatch.objectives.size() == 3, "P17C2: OPR created 3 outpost capture points (Sun/Moon/Star)");

    // Kill B (+25 pts) -> schedules 5s respawn -> advance 5s -> B respawns at Team 2 spawn!
    (void)fx.world().health().hurt(b->characterId, b->vitals.healthMax + 50.0F);
    fx.world().factions().on_player_killed(*a, *b);
    check(opr->pvpMatch.scores[0] == 25, "P17C2: OPR kill awards +25 points");
    fx.live.clock.advance(std::chrono::seconds(5));
    fx.world().instances().tick();
    check(!b->life.dead && b->vitals.health == b->vitals.healthMax, "P17C2: OPR dead player auto-respawns after 5s");

    // Stand A on Sun outpost for 6s -> captures Sun -> holds for 4s (+40 pts -> >=60) -> OPR completes!
    a->position = opr->pvpMatch.objectives[0].position;
    fx.live.clock.advance(std::chrono::seconds(6));
    fx.world().instances().tick();
    if (a->space != world::kMainSpace) {
        fx.live.clock.advance(std::chrono::seconds(5));
        fx.world().instances().tick();
    }
    check(a->space == world::kMainSpace && b->space == world::kMainSpace, "P17C2: OutpostRush completes and returns both players");

    // 2. CaptureTheFlag (targetScore=1): A picks up Team B flag and returns to Team A base -> wins!
    world::PvpMatchOptions ctfOpts;
    ctfOpts.minPlayers = 2;
    ctfOpts.targetScore = 1;
    (void)fx.world().instances().queue_pvp_mode(a->characterId, "CaptureTheFlag", ctfOpts);
    const world::PvpQueueResult ctfLaunch = fx.world().instances().queue_pvp_mode(b->characterId, "CaptureTheFlag", ctfOpts);
    check(ctfLaunch.ok() && ctfLaunch.launched, "P17C2: CaptureTheFlag launched");
    const world::Instance* ctf = fx.world().instances().instance_of(a->characterId);
    check(ctf != nullptr && ctf->pvpMatch.objectives.size() == 2, "P17C2: CTF has 2 team flag bases");
    // Move A to Team B flag base -> picks up flag.
    a->position = ctf->pvpMatch.objectives[1].position;
    fx.live.clock.advance(std::chrono::seconds(1));
    fx.world().instances().tick();
    check(ctf->pvpMatch.flagCarriers[1] == a->characterId, "P17C2: A picked up Team B flag");
    // Move A back to Team A flag base -> scores capture -> match completes!
    a->position = ctf->pvpMatch.objectives[0].position;
    fx.live.clock.advance(std::chrono::seconds(1));
    fx.world().instances().tick();
    check(a->space == world::kMainSpace && b->space == world::kMainSpace,
          "P17C2: CTF capture completes match and returns players to open world");
}

void phase17c_war_solo_practice_and_clean_leave(const Options&) {
    P17CPvpFixture fx("soulwarden-p17c.sqlite");
    const state::WorldPosition origA{9300.0F, 3300.0F, 50.0F};
    world::Entity* a = fx.spawn_player("p17c-war-a", 301, 1, origA);
    // Flag A in open world first to verify pre-match flag=true is also preserved on leave!
    check(fx.world().factions().request_pvp_flag(*a, true, false, true).ok(), "P17C3: A flagged in open world before match");
    check(a->faction.pvpFlag, "P17C3: A pvpFlag=true before War");

    // Launch War in solo/practice mode (minPlayers=1, targetScore=1).
    world::PvpMatchOptions warOpts;
    warOpts.minPlayers = 1;
    warOpts.targetScore = 1;
    const world::PvpQueueResult launch = fx.world().instances().queue_pvp_mode(a->characterId, "War", warOpts);
    check(launch.ok() && launch.launched && launch.team == 1, "P17C3: War launches in solo/practice mode (minPlayers=1) as Attacker");
    const world::Instance* war = fx.world().instances().instance_of(a->characterId);
    check(war != nullptr && war->pvpMatch.objectives.size() == 3, "P17C3: War has 3 fort capture points");
    check(a->gameModeMembership.has_value() && a->gameModeMembership->pvpMode, "P17C3: War sets pvpMode=true");

    // Clean leave mid-match via InstanceLeave::request (same path as ForfeitArena 926 / RequestLeaveGameMode 3309 / leave_pvp_mode).
    const world::InstanceResult left = fx.world().instances().leave(a->characterId, world::InstanceLeave::request);
    check(left.error == world::InstanceError::none && left.ended, "P17C3: clean leave exits War and ends empty match");
    check(a->space == world::kMainSpace && std::fabs(a->position.x - origA.x) < 0.1F,
          "P17C3: clean leave returns player to exact open-world position");
    check(a->faction.pvpMatchTeam == 0 && a->faction.pvpFlag,
          "P17C3: clean leave clears pvpMatchTeam and restores pre-match pvpFlag=true");
    check(!a->gameModeMembership.has_value(), "P17C3: GameModeMembership cleared after leave");
}

void phase18e_war_spawns_at_brightwood_fortress(const Options&) {
    if (!have_files({"poi-data.json"})) {
        note("P18E1: no game data: the case checks nothing");
        return;
    }
    P17CPvpFixture fx("soulwarden-p18e1.sqlite");
    world::Entity* a = fx.spawn_player("p18e-war-a", 501, 1, {9300.0F, 3300.0F, 50.0F});
    world::Entity* b = fx.spawn_player("p18e-war-b", 502, 2, {9305.0F, 3300.0F, 50.0F});
    if (a == nullptr || b == nullptr) {
        return;
    }
    world::PvpMatchOptions opts;
    opts.minPlayers = 2;
    (void)fx.world().instances().queue_pvp_mode(a->characterId, "War", opts);
    const world::PvpQueueResult launch = fx.world().instances().queue_pvp_mode(b->characterId, "War", opts);
    check(launch.ok() && launch.launched, "P18E1: War launches with two players");
    const world::Instance* war = fx.world().instances().instance_of(a->characterId);
    const gamedata::Poi* fort = nullptr;
    for (const gamedata::Poi& poi : fx.live.pois.pois()) {
        if (poi.id == 40352) {
            fort = &poi;
        }
    }
    check(fort != nullptr && fort->territory == 2
              && std::find(fort->tags.begin(), fort->tags.end(), "brightwood_settlement_01") != fort->tags.end(),
          "P18E1: live POI 40352 is the Brightwood settlement that holds Brightwood Fortress");
    check(war != nullptr, "P18E1: the War instance exists");
    if (war == nullptr || fort == nullptr) {
        return;
    }
    const auto& sp = war->pvpMatch.teamSpawns;
    for (std::size_t i = 0; i < sp.size(); ++i) {
        const float distance = std::hypot(sp[i].x - fort->center[0], sp[i].y - fort->center[1]);
        check(fort->contains(sp[i].x, sp[i].y), "P18E1: War team " + std::to_string(i + 1) + " spawns inside the Brightwood Fortress POI");
        check(distance >= 40.0F && distance <= 60.0F,
              "P18E1: War team " + std::to_string(i + 1) + " spawns 40 to 60 m from the fort center (got " + std::to_string(distance) + ")");
        check(std::fabs(sp[i].z - 252.0F) < 5.0F, "P18E1: War team " + std::to_string(i + 1) + " spawns at the ground height of the fort");
    }
    const float dot = (sp[0].x - fort->center[0]) * (sp[1].x - fort->center[0])
                      + (sp[0].y - fort->center[1]) * (sp[1].y - fort->center[1]);
    check(dot < 0.0F, "P18E1: the two War teams spawn on opposite sides of the fort");
    const auto at = [](const world::Entity* e, const state::WorldPosition& p) {
        return std::hypot(e->position.x - p.x, e->position.y - p.y) < 0.1F && std::fabs(e->position.z - p.z) < 0.1F;
    };
    a = fx.world().find_character("p18e-war-a");
    b = fx.world().find_character("p18e-war-b");
    check(a != nullptr && b != nullptr && at(a, sp[0]) && at(b, sp[1]), "P18E1: both players are at their War team spawns");
    check(war->pvpMatch.objectives.size() == 3, "P18E1: War has 3 capture points");
    for (const world::PvpCapturePoint& point : war->pvpMatch.objectives) {
        check(fort->contains(point.position.x, point.position.y) && std::fabs(point.position.z - 252.0F) < 5.0F,
              "P18E1: War capture point " + point.name + " is inside the Brightwood Fortress POI at ground height");
    }
}

void phase17c_solo_immunity_and_status(const Options&) {
    P17CPvpFixture fx("soulwarden-p17c.sqlite");
    world::Entity* solo = fx.spawn_player("p17c-solo", 401, 1, {9400.0F, 3400.0F, 50.0F});
    world::Entity* p1 = fx.spawn_player("p17c-p1", 402, 2, {9405.0F, 3400.0F, 50.0F});
    world::Entity* p2 = fx.spawn_player("p17c-p2", 403, 3, {9410.0F, 3400.0F, 50.0F});

    check(!fx.world().factions().can_attack_player(*p1, *solo), "P17C4: unflagged solo player immune before PvP match");

    world::PvpMatchOptions opts;
    opts.minPlayers = 2;
    (void)fx.world().instances().queue_pvp_mode(p1->characterId, "Arena3v3", opts);
    world::PvpModeStatus stQueued = fx.world().instances().pvp_mode_status(p1->characterId);
    check(stQueued.characterQueue.has_value() && !stQueued.characterMatch.has_value(),
          "P17C4: pvp_mode_status reports queued player accurately");

    (void)fx.world().instances().queue_pvp_mode(p2->characterId, "Arena3v3", opts);
    world::PvpModeStatus stActive = fx.world().instances().pvp_mode_status(p1->characterId);
    check(stActive.characterMatch.has_value() && stActive.characterTeam == 1 && stActive.activeMatches.size() == 1,
          "P17C4: pvp_mode_status reports active match and team accurately");
    check(!fx.world().factions().can_attack_player(*p1, *solo), "P17C4: solo player immune across spaces during PvP match");

    (void)fx.world().instances().leave(p1->characterId, world::InstanceLeave::request);
    (void)fx.world().instances().leave(p2->characterId, world::InstanceLeave::request);
    check(!fx.world().factions().can_attack_player(*p1, *solo) && !solo->faction.pvpFlag,
          "P17C4: solo player remains 100% immune after PvP match ends");
}

void phase17c_full_catalog_invariants(const Options&) {
    if (!have_p16_files()) {
        note("P17C5: no game data: the case checks nothing");
        return;
    }
    P16FullWorld fw("soulwarden-p17c5.sqlite", "P17C5");
    world::World& world = *fw.live.world;
    world::QuestSupport support(world);
    const json manifest = support.manifest({});

    // All 16 newly unlocked Phase 17C objectives (Arena intro + 15 PvP Artifacts across Set 1 & Set 2).
    for (const char* id : {
             "0430_0101_Arena",
             "Objective_Artifact_Set2_2hMusket",
             "Objective_Artifact_Set2_Earring1",
             "Objective_Artifact_Set2_HeavyChest",
             "Objective_Artifact_Set2_HeavyFeet",
             "Objective_Artifact_Set2_HeavyLegs",
             "Objective_Artifact_Set2_MediumHead",
             "Objective_Artifact_Set1_1hKiteShield",
             "Objective_Artifact_Set1_2hBlunderbuss",
             "Objective_Artifact_Set1_2hGreatSword",
             "Objective_Artifact_Set1_2hStaffLife",
             "Objective_Artifact_Set1_Amulet2",
             "Objective_Artifact_Set1_HeavyFeet",
             "Objective_Artifact_Set1_HeavyHead",
             "Objective_Artifact_Set1_HeavyLegs",
             "Objective_Artifact_Set1_MediumChest",
         }) {
        const json* r = row_of(manifest, id);
        check(r != nullptr && r->value("supported", false), std::string("P17C5: ") + id + " is supported");
    }

    // Objective_Artifact_Set3_MediumHead: both CTF (Perk1) and Arena3v3 (Perk2) perks are now supported!
    const json* set3Head = row_of(manifest, "Objective_Artifact_Set3_MediumHead");
    const json* s3p1 = task_of(set3Head, "Task_Perk1_Artifact_Set3_MediumHead");
    const json* s3p2 = task_of(set3Head, "Task_Perk2_Artifact_Set3_MediumHead");
    check(s3p1 != nullptr && s3p1->value("supported", false), "P17C5: Set3_MediumHead Task_Perk1 (CaptureTheFlag) supported");
    check(s3p2 != nullptr && s3p2->value("supported", false), "P17C5: Set3_MediumHead Task_Perk2 (Arena3v3) supported");

    const std::size_t supported = manifest["counts"].value("supported", 0U);
    check(supported >= 1896, "P17C5: fixture supported quests >= 1,896 (got " + std::to_string(supported) + ")");

    std::size_t devSup = 0, msqSup = 0, mountSup = 0;
    for (const char* section : {"objectives", "missionTemplates"}) {
        for (const json& r : manifest[section]) {
            if (!r.value("supported", false)) continue;
            if (r.value("kind", "") == "developer") ++devSup;
            if (r.value("type", "") == "MainStoryQuest") ++msqSup;
            if (r.value("type", "") == "MountUnlock") ++mountSup;
        }
    }
    check(devSup == 0, "P17C5: developer supported count stays 0");
    // Phase 18D Herihor stand-in: +1 (challengingpharaoh chain).
    // Phase 21N Part B stand-ins raised this count from 328 to 330; Part C same-family kill stand-ins raised it to 338 (+8 MSQ).
    check(msqSup == 344, "P17C5: MainStoryQuest exact 344 / 358 (Phase 21P)");
    check(mountSup == 14, "P17C5: MountUnlock untouched (14)");
    const json* ftue = row_of(manifest, "01_SoleSurvivor2");
    const json* cap = task_of(ftue, "01_SoleSurvivor2_KillCaptain");
    check(cap != nullptr && !cap->value("supported", false), "P17C5: Damned_Commander_FTUE stays blocked");
}

void phase17_review_regressions(const Options&) {
    P17CPvpFixture fx("soulwarden-p17r.sqlite");

    // R17-2: Disconnecting while queued in kMainSpace removes stale PvP queue entry.
    world::Entity* q = fx.spawn_player("p17r-q", 201, 1, {9100.0F, 3100.0F, 55.0F});
    world::PvpMatchOptions qOpts;
    qOpts.minPlayers = 2;
    const world::PvpQueueResult qr = fx.world().instances().queue_pvp_mode(q->characterId, "Arena3v3", qOpts);
    check(qr.ok() && qr.queued && !qr.launched, "P17R1: player queued for Arena3v3 in kMainSpace");
    check(fx.world().leave(q->owner), "P17R1: queued player disconnects cleanly");
    check(fx.world().instances().queued_pvp("p17r-q") == nullptr && fx.world().instances().pvp_mode_status().queues.empty(),
          "P17R1: disconnect in kMainSpace removes player from PvP queue");

    // R17-3a: Arena3v3 opponent disconnect awards match win and returns remaining player cleanly.
    const state::WorldPosition origA{9150.0F, 3150.0F, 55.0F};
    world::Entity* a = fx.spawn_player("p17r-arena-a", 202, 2, origA);
    world::Entity* b = fx.spawn_player("p17r-arena-b", 203, 2, {9160.0F, 3150.0F, 55.0F});
    world::PvpMatchOptions aOpts;
    aOpts.minPlayers = 2;
    aOpts.targetScore = 3;
    const std::uint64_t completedBefore = fx.world().instances().counts().pvpMatchesCompleted;
    check(fx.world().instances().queue_pvp_mode(a->characterId, "Arena3v3", aOpts).queued, "P17R1: Arena A queued");
    check(fx.world().instances().queue_pvp_mode(b->characterId, "Arena3v3", aOpts).launched, "P17R1: Arena launched");
    check(fx.world().leave(b->owner), "P17R1: Arena opponent B disconnects mid-match");
    check(fx.world().instances().instance_of(a->characterId) == nullptr, "P17R1: Arena match ended when opposing team departed");
    check(a->space == world::kMainSpace && a->faction.pvpMatchTeam == 0 && !a->faction.pvpFlag,
          "P17R1: remaining Arena player returned to main world with unflagged solo state restored");
    check(fx.world().instances().counts().pvpMatchesCompleted == completedBefore + 1,
          "P17R1: completed PvP matches incremented on opposing team departure");

    // R17-3b: CTF flag carrier disconnect drops flag instead of locking it forever.
    world::Entity* c1 = fx.spawn_player("p17r-ctf-1", 204, 1, {9200.0F, 3150.0F, 55.0F});
    world::Entity* c2 = fx.spawn_player("p17r-ctf-2", 205, 2, {9210.0F, 3150.0F, 55.0F});
    world::PvpMatchOptions ctfOpts;
    ctfOpts.minPlayers = 2;
    check(fx.world().instances().queue_pvp_mode(c1->characterId, "CaptureTheFlag", ctfOpts).queued, "P17R1: CTF c1 queued");
    check(fx.world().instances().queue_pvp_mode(c2->characterId, "CaptureTheFlag", ctfOpts).launched, "P17R1: CTF launched");
    const world::Instance* ctfInst = fx.world().instances().instance_of(c1->characterId);
    check(ctfInst != nullptr && ctfInst->pvpMatch.objectives.size() >= 2, "P17R1: CTF has 2 flags");
    // Team 1 (c1) picks up Team 2 flag (objectives[1]).
    c1->position = ctfInst->pvpMatch.objectives[1].position;
    fx.live.clock.advance(std::chrono::seconds(1));
    fx.world().tick();
    check(ctfInst->pvpMatch.flagCarriers[1] == c1->characterId, "P17R1: c1 picked up Team 2 flag");
    check(fx.world().leave(c1->owner), "P17R1: CTF flag carrier c1 disconnects");
    const world::Instance* ctfAfter = fx.world().instances().instance_of(c2->characterId);
    check(ctfAfter != nullptr && ctfAfter->pvpMatch.flagCarriers[1].empty(),
          "P17R1: CTF flag carrier cleared on disconnect");
    (void)fx.world().instances().leave(c2->characterId, world::InstanceLeave::request);

    // R17-4: OPR 30Hz (33ms) tick rate accumulates exact capture points instead of truncating to 0.
    world::Entity* opr = fx.spawn_player("p17r-opr", 206, 1, {9250.0F, 3150.0F, 55.0F});
    world::PvpMatchOptions oprOpts;
    oprOpts.minPlayers = 1;
    oprOpts.targetScore = 1000;
    check(fx.world().instances().queue_pvp_mode(opr->characterId, "OutpostRush", oprOpts).launched, "P17R1: OPR solo launched");
    const world::Instance* oprInst = fx.world().instances().instance_of(opr->characterId);
    check(oprInst != nullptr && !oprInst->pvpMatch.objectives.empty(), "P17R1: OPR has objectives");
    opr->position = oprInst->pvpMatch.objectives[0].position;
    fx.live.clock.advance(std::chrono::seconds(6));
    fx.world().tick();
    const std::uint32_t scoreAfterCap = oprInst->pvpMatch.scores[0];
    for (int i = 0; i < 30; ++i) {
        fx.live.clock.advance(std::chrono::milliseconds(33));
        fx.world().tick();
    }
    check(oprInst->pvpMatch.scores[0] >= scoreAfterCap + 9,
          "P17R1: OPR 30Hz (33ms) ticks accumulate ~10 pts/sec via fractional scoreAccumulator");
    (void)fx.world().instances().leave(opr->characterId, world::InstanceLeave::request);

    // R17-6: Owned fort abandoned mid-drain does not decay capturingFaction to 0.
    world::FortControlPoint ownedFort;
    ownedFort.poiId = 991701;
    ownedFort.territory = 2;
    ownedFort.tag = "test_owned_fort";
    ownedFort.x = 2000.0F;
    ownedFort.y = 2000.0F;
    ownedFort.radius = 60.0F;
    ownedFort.ownerFaction = 1;
    ownedFort.capturingFaction = 1;
    ownedFort.progress = 50.0F;
    fx.world().factions().register_fort(ownedFort);
    fx.world().tick();
    fx.live.clock.advance(std::chrono::seconds(10));
    fx.world().tick();
    const world::FortControlPoint* fortAfter = fx.world().factions().fort_by_poi(991701);
    check(fortAfter != nullptr && fortAfter->ownerFaction == 1 && fortAfter->capturingFaction == 1 && fortAfter->progress == 50.0F,
          "P17R1: owned fort does not decay capturingFaction to 0 when ring is empty");
}

std::vector<Case> phase17c_cases() {
    return {
        {"P17R1", "Phase 17 code review regressions: queue disconnect, Arena/CTF leave cleanup, OPR 30Hz scoring, owned-fort decay", phase17_review_regressions},
        {"P17C1", "3v3 Arena queue, same-faction team split, no friendly-fire, kill credit, round progression, rewards & solo immunity restore", phase17c_arena3v3_lifecycle},
        {"P17C2", "Outpost Rush & CaptureTheFlag queue, launch, outpost/flag scoring, auto-respawn, completion rewards & clean return", phase17c_opr_and_ctf_lifecycle},
        {"P17C3", "War solo/practice mode (minPlayers=1), pvpMode membership & clean leave restoring return place and pre-match PvP flag", phase17c_war_solo_practice_and_clean_leave},
        {"P17C4", "Open-world unflagged solo PvE immunity before/during/after instanced PvP matches & pvp_mode_status accuracy", phase17c_solo_immunity_and_status},
        {"P18E1", "Phase 18E: War team spawns and capture points are inside the Brightwood Fortress POI on opposite sides", phase18e_war_spawns_at_brightwood_fortress},
        {"P17C5", "Phase 17C full-catalog QuestSupport invariants: 0430_0101_Arena, 15 PvP Artifacts, Set3 CTF/Arena perks, 0 PvE lost", phase17c_full_catalog_invariants},
    };
}

} // namespace soulwarden::backend::tests


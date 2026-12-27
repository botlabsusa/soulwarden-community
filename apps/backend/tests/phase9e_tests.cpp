// Phase 9E tests: zone MSQ unblocks and the gathering yield bonus.
//
//   P9E1  Temporary quest recipes craft only while a quest that names them is active; other locked recipes stay refused.
//   P9E2  TaskGoToTerritory and TaskGatherCyclicState (own pin, SS_VariantName fallback, earlier-pin fallback, sticky StayActive).
//   P9E3  TaskUseItems progresses when the character uses the consumable; the support manifest counts the new tasks and recipes.
//   P9E4  The gathering yield bonus of the tool and of the rank scales the gathered materials.

#include <cstdlib>
#include <filesystem>
#include <cmath>
#include <cstdint>
#include <string>
#include <tuple>
#include <vector>

#include <nlohmann/json.hpp>

#include "gamedata/poi_data.h"
#include "gamedata/quest_data.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/crafting_fixture.h"
#include "support/gathering_fixture.h"
#include "support/quest_fixture.h"
#include "world/consumables.h"
#include "world/crafting.h"
#include "world/gathering.h"
#include "world/quest_support.h"
#include "world/quests.h"

namespace soulwarden::backend::tests {
namespace {

using nlohmann::json;
using world::quest_state::kActive;
using world::quest_state::kComplete;
using world::quest_state::kCompleteActive;

std::string public_game_data_dir() {
    if (const char* dir = std::getenv("SOULWARDEN_GAMEDATA_DIR"); dir != nullptr && dir[0] != '\0') {
        return dir;
    }
    const char* home = std::getenv("HOME");
    return (std::filesystem::path(home != nullptr ? home : ".") / ".local/share/soulwarden/gamedata").string();
}

const std::string kGameData = public_game_data_dir() + "/";
constexpr const char* kA = interaction::kCharacterA;

struct Doc {
    json tasks = json::object();
    json objectives = json::array();
    void task(const char* id, const char* type, std::uint32_t code, json cells = json::object()) {
        tasks[gamedata::lower_text(id)] = questfix::task(id, type, code, cells);
    }
    void objective(const char* id, const std::vector<std::tuple<int, const char*, std::vector<int>>>& tree) {
        json nodes = json::array();
        for (const auto& [index, taskId, children] : tree) {
            nodes.push_back(json::array({index, gamedata::lower_text(taskId), children}));
        }
        objectives.push_back({{"id", id}, {"cells", {{"Type", "MainStoryQuest"}}}, {"tree", nodes}});
    }
    [[nodiscard]] std::string text() const {
        return json{{"format", 1}, {"objectives", objectives}, {"tasks", tasks}, {"achievements", json::array()},
                    {"npa", json::array()}, {"territories", json::array()}, {"backstories", json::array()}}
            .dump();
    }
};

std::uint8_t state_of(ServerHost& host, const char* objective, std::size_t index) {
    const world::QuestInstance* quest = questfix::quest_of(*host.world.find_character(kA), objective);
    return quest != nullptr && index < quest->tasks.size() ? quest->tasks[index].state : 255;
}

std::uint32_t progress_of(ServerHost& host, const char* objective, std::size_t index) {
    const world::QuestInstance* quest = questfix::quest_of(*host.world.find_character(kA), objective);
    return quest != nullptr && index < quest->tasks.size() ? quest->tasks[index].progress : 9999;
}

bool grant(ServerHost& host, const char* objective) {
    return host.world.quests().grant(*host.world.find_character(kA), objective, "command", 0).ok();
}

std::string quest_recipes() {
    json document = json::parse(crafting::craft_document());
    const json inputs = json::array({json::array({"Item", "TestFlintT1", 1})});
    json quest = crafting::recipe_json("P9E_QuestRecipe", {"blacksmith2"}, inputs, "TestBar", 1, 0,
                                       {"recipe unlock or achievement rule (a later stage)", "temporary recipe (no rule)"});
    quest["category"] = "CraftingQuestRecipe";
    quest["known"] = false;
    quest["temporary"] = true;
    json gated = quest;
    gated["id"] = "P9E_GatedRecipe";
    gated["crc"] = gamedata::item_id_crc("P9E_GatedRecipe");
    gated["item"] = "TestIngotB";
    gated["requiredAchievement"] = "P9E_Gate";
    json locked = crafting::recipe_json("P9E_LockedRecipe", {"blacksmith2"}, inputs, "TestIngot", 1, 0,
                                        {"recipe unlock or achievement rule (a later stage)"});
    locked["known"] = false;
    document["recipes"].push_back(quest);
    document["recipes"].push_back(gated);
    document["recipes"].push_back(locked);
    return document.dump();
}

void quest_recipe(const Options&) {
    crafting::Crafter shop(false, false);
    check(shop.host.crafting.set(quest_recipes()), "P9E1: the crafting data loads");
    Doc doc;
    doc.task("P9E_Craft", "taskcraftrecipe", 38, {{"CraftingRecipeId", "P9E_QuestRecipe"}, {"TargetQty", "1"}});
    doc.task("P9E_CraftGated", "taskcraftrecipe", 38, {{"CraftingRecipeId", "P9E_GatedRecipe"}, {"TargetQty", "1"}});
    doc.task("P9E_CraftLocked", "taskcraftrecipe", 38, {{"CraftingRecipeId", "P9E_LockedRecipe"}, {"TargetQty", "1"}});
    doc.task("P9E_CraftRoot", "simpletaskcontainer", 0);
    doc.objective("P9E_CraftQuest", {{0, "P9E_Craft", {}}, {1, "P9E_CraftGated", {}}, {2, "P9E_CraftLocked", {}}, {3, "P9E_CraftRoot", {0, 1, 2}}});
    check(shop.host.quests.load_text(doc.text()), "P9E1: the quest data loads");
    shop.enter(false);
    shop.host.world.inventory().set_coin(kA, 100000);
    shop.give(kA, "TestFlintT1", 5);

    const gamedata::Recipe* recipe = shop.host.crafting.recipe_of("p9e_questrecipe");
    check(recipe != nullptr && world::quest_recipe_supported(*recipe), "P9E1: a temporary quest recipe is supported");
    check(shop.crafting().preview(kA, "P9E_QuestRecipe", 1).verdict == world::CraftVerdict::unsupported,
          "P9E1: without the quest the temporary recipe stays refused");
    check(grant(shop.host, "P9E_CraftQuest"), "P9E1: the craft quest is granted");
    shop.use_station(shop.clientA);
    check(shop.crafting().preview(kA, "P9E_QuestRecipe", 1).verdict == world::CraftVerdict::accepted,
          "P9E1: with the quest active the temporary recipe is accepted");
    check(shop.crafting().preview(kA, "P9E_GatedRecipe", 1).verdict == world::CraftVerdict::unsupported
              && shop.crafting().preview(kA, "P9E_LockedRecipe", 1).verdict == world::CraftVerdict::unsupported,
          "P9E1: achievement-gated and non-quest locked recipes stay refused");
    shop.craft(shop.clientA, kA, "P9E_QuestRecipe", 1, {crafting::entry("TestFlintT1", 1)});
    for (int i = 0; i < 3; ++i) {
        shop.finish();
    }
    check(shop.count(kA, "TestBar") == 1 && state_of(shop.host, "P9E_CraftQuest", 0) == kComplete,
          "P9E1: the craft gives the output and completes the craft task");

    gamedata::CraftingData real;
    check(real.load(kGameData), "P9E1: the extracted crafting data loads");
    std::size_t quest = 0;
    for (const gamedata::Recipe& row : real.recipes()) {
        quest += world::quest_recipe_supported(row) ? 1 : 0;
    }
    bool named = true;
    for (const char* id : {"99f_msq04_soulwardenbanner", "99g_msq_sporesac_recipe", "1625_0502_imhotepremedy", "09a_m5_glue",
                           "17_msq_charmed_salve_recipe", "17_msq_upyrcure_recipe"}) {
        const gamedata::Recipe* row = real.recipe_of(id);
        named = named && row != nullptr && world::quest_recipe_supported(*row);
    }
    check(named && quest == 131, "P9E1: the six MSQ quest recipes and all 131 temporary quest recipes are supported");
}

std::string territory_bounds() {
    return json{{"format", 2},
                {"pois", json::array()},
                {"territories", json::array({{{"id", 17},
                                              {"shape", json::array({json::array({1000.0, 1000.0}), json::array({1100.0, 1000.0}),
                                                                     json::array({1100.0, 1100.0}), json::array({1000.0, 1100.0})})}}})}}
        .dump();
}

void places(const Options&) {
    const auto three = gamedata::parse_quest_pin("8559.94 2198.67 132.0");
    const auto two = gamedata::parse_quest_pin("8481 1145");
    check(three && three->z && std::fabs(*three->z - 132.0F) < 1e-3F && two && !two->z && two->y == 1145.0F
              && !gamedata::parse_quest_pin("") && !gamedata::parse_quest_pin("none"),
          "P9E2: OverrideLocation parses two or three numbers");

    gather::GatherShop shop;
    check(shop.host.pois.load_text(territory_bounds()), "P9E2: the territory bounds load");
    Doc doc;
    doc.task("P9E_Territory", "taskgototerritory", 5, {{"TerritoryID", "17"}, {"TargetQty", "1"}});
    doc.task("P9E_Wait", "taskachievement", 18, {{"ItemName", "P9E_Never"}});
    doc.task("P9E_TerritoryRoot", "consecutivetaskcontainer", 1);
    doc.objective("P9E_TerritoryQuest", {{0, "P9E_Territory", {}}, {1, "P9E_Wait", {}}, {2, "P9E_TerritoryRoot", {0, 1}}});

    doc.task("P9E_Stone1", "taskgathercyclicstate", 32,
             {{"ItemName", "Cyclic_P9E_1"}, {"OverrideLocation", "300 200"}, {"TargetQty", "1"}, {"StayActive", "1"}});
    doc.task("P9E_Stone2", "taskgathercyclicstate", 32, {{"ItemName", "Cyclic_P9E_2"}, {"TargetQty", "1"}, {"StayActive", "1"}});
    doc.task("P9E_Puzzle", "tasktriggerarea", 3, {{"SS_VariantName", "Cyclic_P9E_1,Cyclic_P9E_2"}, {"OverrideLocation", "500 200 30"}});
    doc.task("P9E_PuzzleRoot", "simpletaskcontainer", 0);
    doc.objective("P9E_PuzzleQuest", {{0, "P9E_Stone1", {}}, {1, "P9E_Stone2", {}}, {2, "P9E_Puzzle", {}}, {3, "P9E_PuzzleRoot", {0, 1, 2}}});

    doc.task("P9E_Church", "tasktimer", 64, {{"Duration", "0.1"}, {"OverrideLocation", "700 200 30"}});
    doc.task("P9E_Staff", "taskgathercyclicstate", 32, {{"ItemName", "Cyclic_P9E_Staff"}, {"TargetQty", "1"}});
    doc.task("P9E_StaffRoot", "consecutivetaskcontainer", 1);
    doc.objective("P9E_StaffQuest", {{0, "P9E_Church", {}}, {1, "P9E_Staff", {}}, {2, "P9E_Wait", {}}, {3, "P9E_StaffRoot", {0, 1, 2}}});
    check(shop.host.quests.load_text(doc.text()), "P9E2: the quest data loads");

    const gamedata::QuestData& data = shop.host.quests;
    const gamedata::QuestTask& stone2 = data.task(data.objective("P9E_PuzzleQuest")->nodes[1].task);
    const gamedata::QuestTask& staff = data.task(data.objective("P9E_StaffQuest")->nodes[1].task);
    check(stone2.cyclicAt && stone2.cyclicAt->x == 500.0F && stone2.cyclicRange == gamedata::kCyclicRange,
          "P9E2: a cyclic task with no pin takes the pin of its SS_VariantName puzzle");
    check(staff.cyclicAt && staff.cyclicAt->x == 700.0F && staff.cyclicRange == gamedata::kCyclicFallbackRange,
          "P9E2: a cyclic task with no puzzle pin takes the earlier pin of its objective");

    shop.enter(false);
    const auto move = [&](float x, float y) {
        (void)shop.host.world.travel(kA, state::WorldPosition{x, y, 30.0F}, world::TravelScreen::off);
        shop.placeA = state::WorldPosition{x, y, 30.0F};
        shop.report(shop.clientA, std::nullopt);
        shop.host.steps(3, {&shop.clientA});
    };
    move(100.0F, 200.0F);
    check(grant(shop.host, "P9E_TerritoryQuest") && grant(shop.host, "P9E_PuzzleQuest") && grant(shop.host, "P9E_StaffQuest"),
          "P9E2: the place quests are granted");
    shop.host.advance(std::chrono::milliseconds(500));
    shop.host.steps(3, {&shop.clientA});
    check(state_of(shop.host, "P9E_TerritoryQuest", 0) == kActive, "P9E2: outside the territory the territory task waits");
    check(state_of(shop.host, "P9E_PuzzleQuest", 0) == kActive && state_of(shop.host, "P9E_StaffQuest", 1) == kActive,
          "P9E2: away from the puzzles the cyclic tasks wait");
    move(303.0F, 202.0F);
    check(state_of(shop.host, "P9E_PuzzleQuest", 0) == kCompleteActive && state_of(shop.host, "P9E_PuzzleQuest", 1) == kActive,
          "P9E2: near its own pin the first cyclic task completes");
    move(502.0F, 200.0F);
    check(state_of(shop.host, "P9E_PuzzleQuest", 1) == kCompleteActive, "P9E2: near the fallback pin the second cyclic task completes");
    check(state_of(shop.host, "P9E_PuzzleQuest", 0) == kCompleteActive, "P9E2: a solved StayActive cyclic task stays solved after walking away");
    move(720.0F, 200.0F);
    check(state_of(shop.host, "P9E_StaffQuest", 1) == kComplete, "P9E2: the earlier-pin fallback completes within its wider range");
    move(1050.0F, 1050.0F);
    check(state_of(shop.host, "P9E_TerritoryQuest", 0) == kComplete, "P9E2: entering territory 17 completes the territory task");

    gamedata::QuestData real;
    check(real.load(std::string(kGameData) + "quest-data.json"), "P9E2: the extracted quest data loads");
    std::size_t cyclic = 0;
    std::size_t placed = 0;
    for (const gamedata::QuestTask& task : real.tasks()) {
        if (task.type == gamedata::task_type::kGatherCyclicState) {
            ++cyclic;
            placed += task.cyclicAt ? 1 : 0;
        }
    }
    check(cyclic > 0 && placed == cyclic, "P9E2: each cyclic task of the game data has a place");
}

void use_and_manifest(const Options&) {
    crafting::Crafter shop(false, false);
    std::vector<gamedata::ItemDefinition> items = crafting::craft_items();
    items.push_back(chests::chest_item("17ZQ_DevilsTongue", "Consumable", "Resource", 0, 100));
    shop.host.catalog.set(items);
    check(shop.host.crafting.set(quest_recipes()), "P9E3: the crafting data loads");
    check(shop.host.perks.load(std::string(kGameData) + "perk-data.json") && shop.host.abilities.load(std::string(kGameData) + "ability-data.json"),
          "P9E3: the extracted perk and ability data load");
    check(shop.host.pois.load_text(territory_bounds()), "P9E3: the territory bounds load");
    Doc doc;
    doc.task("P9E_GiveTongue", "taskgiveitem", 33, {{"ItemName", "17ZQ_DevilsTongue"}, {"TargetQty", "2"}});
    doc.task("P9E_UseTongue", "taskuseitems", 35, {{"ItemName", "17ZQ_DevilsTongue"}, {"TargetQty", "2"}});
    doc.task("P9E_GiveFlint", "taskgiveitem", 33, {{"ItemName", "TestFlintT1"}, {"TargetQty", "1"}});
    doc.task("P9E_HaveBar", "taskhaveitems", 25, {{"ItemName", "TestBar"}, {"TargetQty", "1"}});
    doc.task("P9E_Go", "taskgototerritory", 5, {{"TerritoryID", "17"}});
    doc.task("P9E_Cyc", "taskgathercyclicstate", 32, {{"ItemName", "Cyclic_P9E"}, {"OverrideLocation", "10 20 30"}});
    doc.task("P9E_Wait", "taskachievement", 18, {{"ItemName", "P9E_Never"}});
    doc.task("P9E_Root", "consecutivetaskcontainer", 1);
    doc.objective("P9E_UseQuest", {{0, "P9E_GiveTongue", {}}, {1, "P9E_UseTongue", {}}, {2, "P9E_GiveFlint", {}}, {3, "P9E_HaveBar", {}},
                                   {4, "P9E_Go", {}}, {5, "P9E_Cyc", {}}, {6, "P9E_Wait", {}}, {7, "P9E_Root", {0, 1, 2, 3, 4, 5, 6}}});
    doc.task("P9E_NoTerritory", "taskgototerritory", 5);
    doc.task("P9E_NoPin", "taskgathercyclicstate", 32, {{"ItemName", "Cyclic_Nowhere"}});
    doc.task("P9E_BadRoot", "simpletaskcontainer", 0);
    doc.objective("P9E_BadQuest", {{0, "P9E_NoTerritory", {}}, {1, "P9E_NoPin", {}}, {2, "P9E_BadRoot", {0, 1}}});
    check(shop.host.quests.load_text(doc.text()), "P9E3: the quest data loads");

    world::QuestSupport support(shop.host.world);
    const json manifest = support.manifest({});
    bool good = false;
    bool bad = false;
    for (const json& row : manifest["objectives"]) {
        if (row["id"] == "P9E_UseQuest") {
            good = row["tasks"].size() == 8;
            for (const json& task : row["tasks"]) {
                good = good && task["supported"] == true;
            }
            if (!good) {
                note("P9E_UseQuest: " + row.dump());
            }
        } else if (row["id"] == "P9E_BadQuest") {
            bad = row["tasks"].size() == 3 && row["tasks"][0]["supported"] == false && row["tasks"][1]["supported"] == false;
        }
    }
    check(good, "P9E3: the manifest supports the use, quest-recipe output, territory, and cyclic tasks");
    check(bad, "P9E3: a territory task with no id and a cyclic task with no place stay blocked");

    shop.enter(false);
    check(grant(shop.host, "P9E_UseQuest"), "P9E3: the use quest is granted");
    world::Entity& a = *shop.entity(kA);
    std::uint32_t slot = 0;
    for (std::uint32_t i = 0; i < a.bag.slots.size(); ++i) {
        if (a.bag.slots[i].item && a.bag.slots[i].item->itemId == "17ZQ_DevilsTongue") {
            slot = i;
        }
    }
    check(shop.host.world.consumables().use(kA, false, slot) == world::UseVerdict::used, "P9E3: the first use");
    check(progress_of(shop.host, "P9E_UseQuest", 1) == 1 && state_of(shop.host, "P9E_UseQuest", 1) == kActive, "P9E3: one use counts 1 of 2");
    check(shop.host.world.consumables().use(kA, false, slot) == world::UseVerdict::used, "P9E3: the second use");
    check(state_of(shop.host, "P9E_UseQuest", 1) == kComplete, "P9E3: the second use completes the use task");
}

std::uint64_t mined(double toolMultiplier, double rankMultiplier) {
    gather::GatherShop shop(":memory:", false, false);
    json document = gather::gathering_document();
    document["tools"]["TestPick"]["multiplier"] = toolMultiplier;
    for (json& rank : document["ranks"]["Mining"]) {
        rank[2] = rankMultiplier;
    }
    check(shop.host.gathering.set(document.dump(), {{gather::kRegion, gather::region_records()}}), "P9E4: the gathering data loads");
    shop.enter(false);
    check(shop.equip(kA, "TestPick", gather::kPickSlot), "P9E4: the pick is equipped");
    world::Entity& a = *shop.entity(kA);
    const world::GatherParts parts = shop.gathering().parts_of(a, shop.host.gathering.rows()[gather::kOreRow]);
    const double expected = (toolMultiplier > 0.0 ? toolMultiplier - 1.0 : 0.0) + rankMultiplier;
    check(std::fabs(parts.yieldBonus - expected) < 1e-4, "P9E4: the yield bonus is the tool above 1 plus the rank part");
    shop.gather(shop.clientA, shop.capital_block(), 4000);
    return world::Inventory::count(*shop.entity(kA), "TestOreT1");
}

void yield(const Options&) {
    check(world::Gathering::yield_quantity(10, 0.0F, 0.0F) == 10, "P9E4: no bonus keeps the quantity");
    check(world::Gathering::yield_quantity(10, 0.15F, 0.1F) == 12 && world::Gathering::yield_quantity(10, 0.15F, 0.9F) == 11,
          "P9E4: a 15 % bonus on 10 gives 11 or 12");
    check(world::Gathering::yield_quantity(10, -0.3F, 0.5F) == 7 && world::Gathering::yield_quantity(1, -0.9F, 0.99F) == 1,
          "P9E4: a penalty lowers the quantity to at least 1");
    const std::uint64_t plain = mined(1.0, 0.0);
    const std::uint64_t doubled = mined(1.5, 0.5);
    note("P9E4 ore: plain " + std::to_string(plain) + ", doubled " + std::to_string(doubled));
    check(plain > 0 && doubled == plain * 2, "P9E4: a +100 % yield bonus doubles the mined ore");
}

} // namespace

std::vector<Case> phase9e_cases() {
    return {
        {"P9E1", "Temporary quest recipes craft while their quest is active", quest_recipe},
        {"P9E2", "TaskGoToTerritory and TaskGatherCyclicState with fallback pins and sticky progress", places},
        {"P9E3", "TaskUseItems on consumable use and the support manifest uplift", use_and_manifest},
        {"P9E4", "Gathering yield bonus of tools, ranks, and MULT parts", yield},
    };
}

} // namespace soulwarden::backend::tests

// Phase 13B tests: the corruption trails of Quest_28002.
//
//   P13B1  The proximity placements 17_IQ_CorruptionTrail_01..06 of the game data share the row of the first trail (its event
//          IO_17_IQ_CorruptionTrail_01). A character with an active TaskGameEvent that names the variant of a placement and its
//          InteractTag, with TargetQty 1, completes that task when it is in the sphere of that placement, and no other trail task.
//          (The trail tasks of Quest_28002 itself have TargetQty 0, so they are satisfied when they become active.)
//   P13B2  The support manifest supports the six trail tasks of Quest_28002 (their variant is a producer), and Quest_28005 stays blocked.

#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "gamedata/quest_data.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/person_fixture.h"
#include "support/quest_fixture.h"
#include "world/quest_support.h"
#include "world/quests.h"
#include "world/world.h"

namespace soulwarden::backend::tests {
namespace {

using nlohmann::json;
namespace pf = personfix;

constexpr const char* kA = pf::kCharacterA;

std::filesystem::path gamedata_dir() {
    if (const char* fromEnv = std::getenv("SOULWARDEN_GAMEDATA_DIR"); fromEnv != nullptr && *fromEnv != '\0') {
        return fromEnv;
    }
    const char* home = std::getenv("HOME");
    return std::filesystem::path(home != nullptr ? home : "") / ".local/share/soulwarden/gamedata";
}

bool have_game_data() {
    const std::filesystem::path dir = gamedata_dir();
    for (const char* file : {"quest-data.json", "quest-objects.json", "poi-data.json", "trigger-data.json"}) {
        if (!std::filesystem::exists(dir / file)) {
            return false;
        }
    }
    return true;
}

/** A travel to a place, then the report of the client there (the accepted position), and some ticks. */
void move(pf::PersonShop& shop, const state::WorldPosition& place) {
    (void)shop.host.world.travel(kA, place, world::TravelScreen::off);
    shop.placeA = place;
    shop.walk(kA, place);
}

const world::QuestInstance* quest_of(pf::PersonShop& shop, const char* objective) {
    return questfix::quest_of(*shop.entity(kA), objective);
}

std::uint8_t state_of(pf::PersonShop& shop, const char* objective, std::size_t index) {
    const world::QuestInstance* quest = quest_of(shop, objective);
    return quest != nullptr && index < quest->tasks.size() ? quest->tasks[index].state : 255;
}

bool done(std::uint8_t state) {
    return state == world::quest_state::kComplete || state == world::quest_state::kCompleteActive;
}

json trail_quest_document() {
    json tasks = json::object();
    json children = json::array();
    for (int i = 1; i <= 6; ++i) {
        const std::string n = "0" + std::to_string(i);
        const std::string id = "P13B_Trail" + n;
        tasks[gamedata::lower_text(id)] = questfix::task(id.c_str(), "taskgameevent", 14,
                                                         {{"KillEnemyType", "17_IQ_CorruptionTrail_" + n},
                                                          {"InteractTag", "IO_17_IQ_CorruptionTrail_" + n},
                                                          {"TargetQty", "1"}});
        children.push_back(i - 1);
    }
    tasks["p13b_root"] = questfix::task("P13B_Root", "simpletaskcontainer", 0);
    json tree = json::array();
    for (int i = 0; i < 6; ++i) {
        tree.push_back(json::array({i, "p13b_trail0" + std::to_string(i + 1), json::array()}));
    }
    tree.push_back(json::array({6, "p13b_root", children}));
    return json{{"format", 1},
                {"objectives", json::array({{{"id", "P13B_Trails"}, {"cells", {{"Type", "Journey"}}}, {"tree", tree}}})},
                {"tasks", tasks},
                {"achievements", json::array()},
                {"npa", json::array()},
                {"territories", json::array()},
                {"backstories", json::array()}};
}

void trails(const Options&) {
    if (!have_game_data()) {
        note("P13B1: no game data: the case checks nothing");
        return;
    }
    pf::PersonShop shop;
    const std::filesystem::path dir = gamedata_dir();
    const bool loaded = shop.host.quests.load_text(trail_quest_document().dump())
                        && shop.host.questObjects.load((dir / "quest-objects.json").string());
    check(loaded, "P13B1: the trail quest and the quest objects of the game load");
    shop.enter();
    if (!loaded || shop.entity(kA) == nullptr) {
        return;
    }
    check(shop.host.world.quests().grant(*shop.entity(kA), "P13B_Trails", "command", 0).ok(), "P13B1: the trail quest is granted");
    for (std::size_t i = 0; i < 6; ++i) {
        check(state_of(shop, "P13B_Trails", i) == world::quest_state::kActive,
              "P13B1: trail task " + std::to_string(i + 1) + " is active before any trail");
    }
    const state::WorldPosition places[] = {
        {4468.2207F, 7086.7764F, 164.4996F}, {4466.3833F, 7071.6616F, 164.5529F}, {4457.9287F, 7073.7437F, 172.5879F},
        {4446.0332F, 7069.7207F, 179.7104F}, {4453.0112F, 7078.2622F, 188.8488F}, {4462.2861F, 7089.54F, 188.7098F},
    };
    // Visit order 03, 01, 02, 05, 04, 06: a find credits only the task of its own placement.
    const std::size_t order[] = {2, 0, 1, 4, 3, 5};
    std::vector<bool> visited(6, false);
    for (const std::size_t which : order) {
        move(shop, places[which]);
        visited[which] = true;
        const std::uint64_t found = shop.host.world.quest_objects().counts().proximityFound;
        std::string line;
        bool ok = true;
        for (std::size_t i = 0; i < 6; ++i) {
            const bool complete = done(state_of(shop, "P13B_Trails", i));
            line += std::to_string(i + 1) + ":" + std::to_string(state_of(shop, "P13B_Trails", i)) + " ";
            ok = ok && complete == visited[i];
        }
        note("P13B1 at trail 0" + std::to_string(which + 1) + ": found " + std::to_string(found) + " | " + line);
        check(ok, "P13B1: in the sphere of trail 0" + std::to_string(which + 1) + " exactly the visited trail tasks are complete");
    }
    check(shop.host.world.quest_objects().counts().proximityFound >= 6, "P13B1: the six trail placements were found");
}

const json* row_of(const json& manifest, const std::string& id) {
    for (const json& row : manifest["objectives"]) {
        if (row.value("id", "") == id) {
            return &row;
        }
    }
    return nullptr;
}

void manifest(const Options&) {
    if (!have_game_data()) {
        note("P13B2: no game data: the case checks nothing");
        return;
    }
    pf::PersonShop shop;
    const std::filesystem::path dir = gamedata_dir();
    const bool loaded = shop.host.quests.load((dir / "quest-data.json").string())
                        && shop.host.questObjects.load((dir / "quest-objects.json").string())
                        && shop.host.pois.load((dir / "poi-data.json").string())
                        && shop.host.triggers.load((dir / "trigger-data.json").string());
    check(loaded, "P13B2: the quest, quest object, POI, and trigger data of the game load");
    shop.enter();
    if (!loaded) {
        return;
    }
    world::QuestSupport support(shop.host.world);
    const json doc = support.manifest({});
    const json* row = row_of(doc, "Quest_28002");
    check(row != nullptr, "P13B2: the manifest has Quest_28002");
    if (row == nullptr) {
        return;
    }
    std::size_t trailTasks = 0;
    bool trailsOk = true;
    bool trailBlocked = false;
    for (const json& task : row->at("tasks")) {
        const std::string id = task.value("id", "");
        for (const char* trail : {"Quest_28002_Task_26", "Quest_28002_Task_28", "Quest_28002_Task_29", "Quest_28002_Task_30",
                                  "Quest_28002_Task_31", "Quest_28002_Task_32"}) {
            if (id == trail) {
                ++trailTasks;
                trailsOk = trailsOk && task.value("supported", false);
            }
        }
    }
    for (const json& reason : row->at("blocked")) {
        trailBlocked = trailBlocked || reason.get<std::string>().find("corruptiontrail") != std::string::npos;
    }
    note("P13B2 Quest_28002 blocked " + row->at("blocked").dump().substr(0, 300));
    check(trailsOk && trailTasks == 6 && !trailBlocked,
          "P13B2: the six trail tasks of Quest_28002 are supported (" + std::to_string(trailTasks) + ")");
    const json* next = row_of(doc, "Quest_28005");
    bool nextTrails = next != nullptr;
    if (next != nullptr) {
        for (const json& reason : next->at("blocked")) {
            nextTrails = nextTrails && reason.get<std::string>().find("corruptiontrail") == std::string::npos;
        }
    }
    check(next != nullptr && !next->value("supported", true) && nextTrails,
          "P13B2: Quest_28005 stays blocked, and not by its corruption trails");
}

} // namespace

std::vector<Case> phase13b_cases() {
    return {
        {"P13B1", "The corruption trail placements 01..06 give the game event of their own variant", trails},
        {"P13B2", "The support manifest supports the corruption trail tasks of Quest_28002", manifest},
    };
}

} // namespace soulwarden::backend::tests

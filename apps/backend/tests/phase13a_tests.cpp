// Phase 13A tests: the fishing quest tasks.
//
//   P13A1  C91_FQ_02_UndreamedShores: TaskFishingEquip, TaskFishingCast (3), TaskFishingHook (3), TaskFishingReel (3) progress from the
//          fishing actions, in the order of the consecutive container.
//   P13A2  Catch tasks: C91_FQ_05_GildedTombs (any fish, 15), 16_Side_11_FeedIfrit and C91_FQ_07_DepthsClose (a named fish),
//          C91_FQ_06_RotsHead (length >= 20 in), C91_FQ_08_FisherKing (weight >= 30 lbs); a catch below the threshold does not count.
//   P13A3  The support manifest supports the six fishing quests, and a named fish that is not a catchable stays blocked.

#include <cstdlib>
#include <filesystem>
#include <string>

#include <nlohmann/json.hpp>

#include "gamedata/fishing_data.h"
#include "gamedata/quest_data.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/person_fixture.h"
#include "support/quest_fixture.h"
#include "world/ownership.h"
#include "world/quest_support.h"
#include "world/quests.h"

namespace soulwarden::backend::tests {
namespace {

using nlohmann::json;
namespace pf = personfix;

constexpr const char* kA = interaction::kCharacterA;

std::filesystem::path gamedata_dir() {
    if (const char* fromEnv = std::getenv("SOULWARDEN_GAMEDATA_DIR"); fromEnv != nullptr && *fromEnv != '\0') {
        return fromEnv;
    }
    const char* home = std::getenv("HOME");
    return std::filesystem::path(home != nullptr ? home : "") / ".local/share/soulwarden/gamedata";
}

bool have_game_data() {
    const std::filesystem::path dir = gamedata_dir();
    return std::filesystem::exists(dir / "quest-data.json") && std::filesystem::exists(dir / "fishing-data.json");
}

const world::QuestInstance* quest_of(pf::PersonShop& shop, const char* objective) {
    return questfix::quest_of(*shop.entity(kA), objective);
}

std::uint8_t state_of(pf::PersonShop& shop, const char* objective, std::size_t index) {
    const world::QuestInstance* quest = quest_of(shop, objective);
    return quest != nullptr && index < quest->tasks.size() ? quest->tasks[index].state : 255;
}

std::uint32_t progress_of(pf::PersonShop& shop, const char* objective, std::size_t index) {
    const world::QuestInstance* quest = quest_of(shop, objective);
    return quest != nullptr && index < quest->tasks.size() ? quest->tasks[index].progress : 9999;
}

bool done(std::uint8_t state) {
    return state == world::quest_state::kComplete || state == world::quest_state::kCompleteActive;
}

bool grant(pf::PersonShop& shop, const char* objective) {
    return shop.host.world.quests().grant(*shop.entity(kA), objective, "command", 0).ok();
}

void act(pf::PersonShop& shop, const char* action, const std::string& fish = {}, float lbs = 0.0F, float inches = 0.0F) {
    shop.host.world.quests().fishing_action(*shop.entity(kA), action, fish, lbs, inches);
}

bool setup(pf::PersonShop& shop, gamedata::FishingData& fishing, const char* tag) {
    const std::filesystem::path dir = gamedata_dir();
    const bool loaded = shop.host.quests.load((dir / "quest-data.json").string());
    check(loaded, std::string(tag) + ": the quest data of the game loads");
    const bool fish = fishing.load((dir / "fishing-data.json").string());
    check(fish, std::string(tag) + ": the fishing data of the game loads");
    shop.enter();
    return loaded && fish && shop.entity(kA) != nullptr;
}

void tutorial(const Options&) {
    if (!have_game_data()) {
        note("P13A1: no game data: the case checks nothing");
        return;
    }
    pf::PersonShop shop;
    gamedata::FishingData fishing;
    if (!setup(shop, fishing, "P13A1")) {
        return;
    }
    check(grant(shop, "C91_FQ_02_UndreamedShores"), "P13A1: C91_FQ_02_UndreamedShores is granted");
    act(shop, "equip");
    check(done(state_of(shop, "C91_FQ_02_UndreamedShores", 0)), "P13A1: entering the fishing stance completes the equip task");
    act(shop, "cast");
    act(shop, "cast");
    check(progress_of(shop, "C91_FQ_02_UndreamedShores", 1) == 2 && !done(state_of(shop, "C91_FQ_02_UndreamedShores", 1)),
          "P13A1: two casts count 2 of 3");
    act(shop, "cast");
    check(done(state_of(shop, "C91_FQ_02_UndreamedShores", 1)), "P13A1: the third cast completes the cast task");
    for (int i = 0; i < 3; ++i) {
        act(shop, "hook");
    }
    check(done(state_of(shop, "C91_FQ_02_UndreamedShores", 2)), "P13A1: three hooks complete the hook task");
    act(shop, "reel");
    act(shop, "reel");
    check(progress_of(shop, "C91_FQ_02_UndreamedShores", 3) == 2, "P13A1: two reels count 2 of 3");
    act(shop, "reel");
    check(done(state_of(shop, "C91_FQ_02_UndreamedShores", 3)), "P13A1: the third reel completes the reel task");
}

void catches(const Options&) {
    if (!have_game_data()) {
        note("P13A2: no game data: the case checks nothing");
        return;
    }
    pf::PersonShop shop;
    gamedata::FishingData fishing;
    if (!setup(shop, fishing, "P13A2")) {
        return;
    }
    // Any fish.
    check(grant(shop, "C91_FQ_05_GildedTombs"), "P13A2: C91_FQ_05_GildedTombs is granted");
    for (int i = 0; i < 14; ++i) {
        act(shop, "catch", "FishingBassSmallT1", 0.5F, 6.0F);
    }
    note("P13A2 any-fish progress " + std::to_string(progress_of(shop, "C91_FQ_05_GildedTombs", 0)));
    check(progress_of(shop, "C91_FQ_05_GildedTombs", 0) == 14, "P13A2: 14 catches count 14 of 15");
    act(shop, "catch", "FishingSnailSmallT2", 0.5F, 4.0F);
    check(done(state_of(shop, "C91_FQ_05_GildedTombs", 0)), "P13A2: the 15th catch completes the catch-any task");

    // Named fish.
    check(grant(shop, "16_Side_11_FeedIfrit"), "P13A2: 16_Side_11_FeedIfrit is granted");
    act(shop, "catch", "FishingBassSmallT1", 0.5F, 6.0F);
    check(!done(state_of(shop, "16_Side_11_FeedIfrit", 0)), "P13A2: another fish does not count for the named fish task");
    act(shop, "catch", "16_Side_11_TastyFish", 45.0F, 50.0F);
    check(done(state_of(shop, "16_Side_11_FeedIfrit", 0)), "P13A2: a catch of 16_Side_11_TastyFish completes the named fish task");

    check(grant(shop, "C91_FQ_07_DepthsClose"), "P13A2: C91_FQ_07_DepthsClose is granted");
    // The lore page task (Lore_unlock_Fisher_Regent_Title_01_04) comes before the two catch tasks in the root container.
    world::Entity& a7 = *shop.entity(kA);
    check(shop.host.world.ownership().unlock_achievement(a7, "Lore_unlock_Fisher_Regent_Title_01_04",
                                                        shop.host.quests.achievement_index("lore_unlock_fisher_regent_title_01_04").value_or(0)),
          "P13A2: the lore page of C91_FQ_07 is unlocked");
    shop.host.world.quests().achievements_changed(a7);
    check(done(state_of(shop, "C91_FQ_07_DepthsClose", 1)), "P13A2: the lore page completes its achievement task");
    act(shop, "catch", "0223_0101_BarbedCatfish", 20.0F, 25.0F);
    check(done(state_of(shop, "C91_FQ_07_DepthsClose", 4)), "P13A2: a catch of 0223_0101_BarbedCatfish completes its named fish task");
    check(!done(state_of(shop, "C91_FQ_07_DepthsClose", 2)), "P13A2: the Barbed Catfish does not count for the Hooked Squid task");
    act(shop, "catch", "0223_0101_HookedSquid", 12.0F, 20.0F);
    check(done(state_of(shop, "C91_FQ_07_DepthsClose", 2)), "P13A2: a catch of 0223_0101_HookedSquid completes its named fish task");

    // Length >= 20.
    check(grant(shop, "C91_FQ_06_RotsHead"), "P13A2: C91_FQ_06_RotsHead is granted");
    act(shop, "catch", "FishingBassSmallT1", 0.5F, 19.99F);
    check(progress_of(shop, "C91_FQ_06_RotsHead", 1) == 0, "P13A2: a fish below 20 in does not count for the length task");
    for (int i = 0; i < 8; ++i) {
        act(shop, "catch", "FishingBassMediumT1", 3.0F, 20.0F);
    }
    note("P13A2 length progress " + std::to_string(progress_of(shop, "C91_FQ_06_RotsHead", 1)) + " state "
         + std::to_string(state_of(shop, "C91_FQ_06_RotsHead", 1)));
    check(done(state_of(shop, "C91_FQ_06_RotsHead", 1)), "P13A2: 8 fish of 20 in or more complete the length task");

    // Weight >= 30.
    check(grant(shop, "C91_FQ_08_FisherKing"), "P13A2: C91_FQ_08_FisherKing is granted");
    act(shop, "catch", "FishingBassLargeT1", 29.5F, 30.0F);
    check(progress_of(shop, "C91_FQ_08_FisherKing", 3) == 0, "P13A2: a fish below 30 lbs does not count for the weight task");
    for (int i = 0; i < 5; ++i) {
        act(shop, "catch", "16_Side_11_TastyFish", 40.0F, 50.0F);
    }
    note("P13A2 weight progress " + std::to_string(progress_of(shop, "C91_FQ_08_FisherKing", 3)) + " state "
         + std::to_string(state_of(shop, "C91_FQ_08_FisherKing", 3)));
    check(done(state_of(shop, "C91_FQ_08_FisherKing", 3)), "P13A2: 5 fish of 30 lbs or more complete the weight task");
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
        note("P13A3: no game data: the case checks nothing");
        return;
    }
    pf::PersonShop shop;
    gamedata::FishingData fishing;
    if (!setup(shop, fishing, "P13A3")) {
        return;
    }
    world::QuestSupport support(shop.host.world);
    const json before = support.manifest({});
    for (const char* id : {"16_Side_11_FeedIfrit", "C91_FQ_02_UndreamedShores", "C91_FQ_05_GildedTombs", "C91_FQ_06_RotsHead",
                           "C91_FQ_07_DepthsClose", "C91_FQ_08_FisherKing"}) {
        const json* row = row_of(before, id);
        note(std::string("P13A3 ") + id + ": " + (row != nullptr ? row->at("blocked").dump().substr(0, 300) : "missing"));
        // The fixture host has no item catalog and no person slots, so the row can be blocked for those; each fishing task must be supported.
        bool tasksOk = row != nullptr;
        std::size_t fishingTasks = 0;
        if (row != nullptr) {
            for (const json& task : row->at("tasks")) {
                if (task.value("type", "").rfind("taskfishing", 0) == 0) {
                    ++fishingTasks;
                    tasksOk = tasksOk && task.value("supported", false);
                }
            }
            for (const json& reason : row->at("blocked")) {
                tasksOk = tasksOk && reason.get<std::string>().find("evaluator") == std::string::npos;
            }
        }
        check(tasksOk && fishingTasks > 0,
              std::string("P13A3: the support manifest supports each fishing task of ") + id + " (" + std::to_string(fishingTasks) + ")");
    }
    const json* salvage = row_of(before, "C91_FQ_03_DeboshedFish");
    check(salvage != nullptr && salvage->at("supported") == false, "P13A3: C91_FQ_03_DeboshedFish stays blocked (fish salvage)");
}

} // namespace

std::vector<Case> phase13a_cases() {
    return {
        {"P13A1", "The fishing tutorial tasks of C91_FQ_02: equip, cast, hook, reel", tutorial},
        {"P13A2", "The fishing catch tasks: any fish, a named fish, length and weight thresholds", catches},
        {"P13A3", "The support manifest supports the six fishing quests", manifest},
    };
}

} // namespace soulwarden::backend::tests

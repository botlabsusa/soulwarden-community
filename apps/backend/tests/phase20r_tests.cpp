#include <cstdlib>
// Phase 20R: recipe learning from schematic and recipe items, house trophy upgrades, and rune upgrades.

#include <algorithm>
#include <optional>
#include <utility>
#include <cstdint>
#include <string>
#include <vector>

#include "gamedata/progression_tables.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/crafting_fixture.h"
#include "world/crafting.h"
#include "world/ownership.h"
#include "world/skills.h"

namespace soulwarden::backend::tests {
namespace {

std::string p20r_game_data_dir() {
    const char* home = std::getenv("HOME");
    return std::string(home != nullptr ? home : ".") + "/.local/share/soulwarden/gamedata/";
}
constexpr const char* kA = crafting::kCharacterA;

struct RealShop {
    crafting::Crafter shop{false, false};
    RealShop() {
        check(shop.host.progression.load(p20r_game_data_dir() + "progression-tables.json"), "P20R: the extracted progression tables load");
        check(shop.host.catalog.load(p20r_game_data_dir() + "item-catalog.json"), "P20R: the extracted item catalog loads");
        check(shop.host.crafting.load(p20r_game_data_dir()), "P20R: the extracted crafting data loads");
        check(shop.host.quests.load(p20r_game_data_dir() + "quest-data.json"), "P20R: the extracted quest data loads");
        shop.enter(false);
        shop.host.world.inventory().set_coin(kA, 100000000);
    }
    world::Entity& entity() {
        return *shop.host.world.find_character(kA);
    }
    bool has(const std::string& achievement) {
        const std::optional<std::uint32_t> bit = shop.host.world.ownership().achievement_bit(achievement);
        const world::Entity& own = entity();
        return bit && std::binary_search(own.achievements.begin(), own.achievements.end(), *bit);
    }
    std::uint32_t slot_of(const std::string& item) {
        const world::Entity& own = entity();
        for (std::uint32_t i = 0; i < own.bag.slots.size(); ++i) {
            if (own.bag.slots[i].item && own.bag.slots[i].item->itemId == item) {
                return i;
            }
        }
        return 0xFFFFFFFFu;
    }
    void rank(const char* skill, std::uint32_t value) {
        check(shop.host.world.skills().set_rank(kA, skill, gamedata::ProgressionKind::tradeSkill, value, 0).ok(),
              std::string("P20R: ") + skill + " rank set");
    }
    world::CraftPreview preview(const char* recipe) {
        return shop.crafting().preview(kA, recipe, 1);
    }
};

void learning(const Options&) {
    RealShop s;
    const char* schematic = "Schematic_House_HousingItem_Alchemist_Cabinet_C";
    const char* recipe = "House_HousingItem_Alchemist_Cabinet_C";
    s.rank("Furnishing", 200);
    s.shop.give(kA, schematic, 2);
    for (const auto& [item, quantity] : std::vector<std::pair<const char*, std::uint32_t>>{{"TimberT3", 20}, {"IngotT3", 5}, {"WoodStainT3", 1}}) {
        s.shop.give(kA, item, quantity);
    }
    check(s.preview(recipe).verdict == world::CraftVerdict::unsupported, "P20R1: before learning, the schematic recipe is refused");
    check(s.shop.crafting().recipe_taught_by(schematic) == schematic, "P20R1: the furniture schematic teaches its own achievement");
    const world::LearnVerdict learned = s.shop.crafting().learn_from_bag(kA, s.slot_of(schematic));
    check(learned == world::LearnVerdict::learned, std::string("P20R1: using the schematic learns the recipe: ") + world::learn_verdict_text(learned));
    check(s.has(schematic), "P20R1: the character has the Recipe achievement of the schematic");
    check(s.shop.count(kA, schematic) == 1, "P20R1: one unit of the schematic is consumed");
    const world::CraftPreview after = s.preview(recipe);
    check(after.verdict == world::CraftVerdict::noStation, std::string("P20R1: after learning, the recipe plan passes (noStation: the preview needs no station use): ") + world::craft_verdict_text(after.verdict) + ": " + after.detail);

    // Already known: the second schematic stays.
    const world::LearnVerdict again = s.shop.crafting().learn_from_bag(kA, s.slot_of(schematic));
    check(again == world::LearnVerdict::alreadyKnown && s.shop.count(kA, schematic) == 1,
          "P20R2: an already-known recipe keeps the schematic");
    // An item that teaches nothing.
    s.shop.give(kA, "TimberT5", 1);
    check(s.shop.crafting().learn_from_bag(kA, s.slot_of("TimberT5")) == world::LearnVerdict::notLearningItem && s.shop.count(kA, "TimberT5") == 1,
          "P20R2: an item that teaches no recipe stays");
}

void trophy_and_rune(const Options&) {
    RealShop s;
    s.rank("Furnishing", 250);
    const char* trophy = "House_HousingItem_Buff_Alchemy_Bonus_T2";
    check(s.preview(trophy).verdict != world::CraftVerdict::accepted, "P20R3: without the ingredients the trophy upgrade is not accepted");
    for (const auto& [item, quantity] : std::vector<std::pair<const char*, std::uint32_t>>{{"TimberT4", 25}, {"IngotT4", 20}, {"WoodStainT4", 1},
                                                                                          {"AncientTextsT1", 1}}) {
        s.shop.give(kA, item, quantity);
    }
    const world::CraftPreview noPrevious = s.preview(trophy);
    check(noPrevious.verdict != world::CraftVerdict::unsupported, std::string("P20R3: the trophy upgrade is supported: ") + world::craft_verdict_text(noPrevious.verdict) + ": " + noPrevious.detail);
    check(noPrevious.verdict == world::CraftVerdict::missingMaterials, "P20R3: without the previous-tier trophy the upgrade is not accepted");
    s.shop.give(kA, "House_HousingItem_Buff_Alchemy_Bonus_T1", 1);
    const world::CraftPreview withPrevious = s.preview(trophy);
    check(withPrevious.verdict == world::CraftVerdict::noStation,
          std::string("P20R3: with the previous-tier trophy the upgrade plan passes (noStation: the preview needs no station use): ") + world::craft_verdict_text(withPrevious.verdict) + ": " + withPrevious.detail);

    const char* rune = "RuneBeastModeT4A";
    for (const auto& [item, quantity] : std::vector<std::pair<const char*, std::uint32_t>>{{"RuneBeastModeT3A", 1}, {"GypsumOrb", 50},
                                                                                          {"BlockT52", 10}, {"AzureVialT1", 50}}) {
        s.shop.give(kA, item, quantity);
    }
    const world::CraftPreview runePreview = s.preview(rune);
    check(runePreview.verdict == world::CraftVerdict::noStation && runePreview.gearScore == 700,
          std::string("P20R4: the rune upgrade plan passes (noStation) with gear score 700: ") + world::craft_verdict_text(runePreview.verdict) + ": " + runePreview.detail + " "
              + std::to_string(runePreview.gearScore));
}

void locked_and_counts(const Options&) {
    RealShop s;
    for (const char* recipe : {"RuneBileBombT1", "House_HousingItem_Statue_MothersLove"}) {
        const world::CraftPreview p = s.preview(recipe);
        check(p.verdict == world::CraftVerdict::unsupported, std::string("P20R5: the achievement-only recipe ") + recipe + " stays locked");
    }
    const gamedata::Recipe* locked = s.shop.host.crafting.recipe_of("runebilebombt1");
    check(locked != nullptr && !world::learned_recipe_supported(*locked), "P20R5: an achievement-only recipe is not a learned recipe");
    const std::size_t craftable = world::craftable_recipe_count(s.shop.host.crafting);
    note("P20R: craftable recipes " + std::to_string(craftable));
    check(craftable >= 2132, "P20R5: the craftable count is at least 2,132: " + std::to_string(craftable));
}

void unteachable_known(const Options&) {
    RealShop s;
    s.rank("Furnishing", 250);
    const char* recipe = "House_HousingItem_Lighting_Pirate_Decor_SkullCandle01";
    s.shop.give(kA, "BeeswaxT1", 10);
    s.shop.give(kA, "IngotT3", 5);
    s.shop.give(kA, "AncientSkullT1", 1);
    const world::CraftPreview p = s.preview(recipe);
    check(p.verdict == world::CraftVerdict::noStation,
          std::string("P20R6: a recipe with no learning item is known and its plan passes: ") + world::craft_verdict_text(p.verdict) + ": "
              + p.detail);
    std::size_t count = 0;
    bool locked = true;
    std::size_t lockedCount = 0;
    for (const gamedata::Recipe& r : s.shop.host.crafting.recipes()) {
        count += world::unteachable_recipe_known(r) ? 1 : 0;
        if (r.requiredAchievement == "16_Side_19" || r.requiredAchievement == "Lore_unlock_Memorials_Title_01_01") {
            ++lockedCount;
            locked = locked && !world::unteachable_recipe_known(r)
                     && s.preview(r.id.c_str()).verdict == world::CraftVerdict::unsupported;
        }
    }
    check(count == 4523, "P20R6: 4,523 recipes with no learning item are known: " + std::to_string(count));
    check(locked && lockedCount == 8, "P20R6: the 8 achievement-only recipes stay locked: " + std::to_string(lockedCount));
    check(s.preview("House_HousingItem_Alchemist_Cabinet_C").verdict == world::CraftVerdict::unsupported,
          "P20R6: a recipe taught by a schematic still needs learning");
    check(s.preview("2hGreatSword_ToughTimesT5").verdict == world::CraftVerdict::unsupported,
          "P20R6: a deprecated recipe stays refused");
    const std::size_t craftable = world::craftable_recipe_count(s.shop.host.crafting);
    note("P20R6: craftable recipes " + std::to_string(craftable));
    check(craftable >= 7652, "P20R6: the craftable count is at least 7652: " + std::to_string(craftable));
}

} // namespace

std::vector<Case> phase20r_cases() {
    return {
        {"P20R1", "Phase 20R: using a schematic grants its achievement, consumes one unit, and makes the recipe craftable", learning},
        {"P20R3", "Phase 20R: a trophy upgrade with the previous-tier trophy, and a rune upgrade at gear score 700", trophy_and_rune},
        {"P20R5", "Phase 20R: achievement-only recipes stay locked, and the craftable count", locked_and_counts},
        {"P20R6", "Phase 20R: recipes with no learning item are known, and achievement-only recipes stay locked", unteachable_known},
    };
}

} // namespace soulwarden::backend::tests

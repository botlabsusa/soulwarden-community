#include <cstdlib>
// Phase 20R: loot sources for the sourceless learning items.

#include <algorithm>
#include <cctype>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "gamedata/chest_data.h"
#include "gamedata/item_catalog.h"
#include "gamedata/loot_tables.h"
#include "support/cases.h"
#include "support/check.h"
#include "world/learning_loot.h"
#include "world/rewards.h"

namespace soulwarden::backend::tests {
namespace {

using world::LearningLootSource;

std::string p20r_game_data_dir() {
    const char* home = std::getenv("HOME");
    return std::string(home != nullptr ? home : ".") + "/.local/share/soulwarden/gamedata/";
}

std::string lower(std::string text) {
    for (char& c : text) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return text;
}

bool has_skill(const world::LearningLootItem& item, const std::string& skill) {
    const std::string s = std::string("+") + item.skill + "+";
    return s.find("+" + skill + "+") != std::string::npos;
}

struct Sources {
    gamedata::ChestData chests;
    gamedata::LootTables loot;
    gamedata::ItemCatalog catalog;
    Sources() {
        check(chests.load(p20r_game_data_dir() + "chest-data.json"), "P20R7: the extracted chest data loads");
        check(loot.load(p20r_game_data_dir() + "loot-tables.json"), "P20R7: the extracted loot tables load");
        check(catalog.load(p20r_game_data_dir() + "item-catalog.json"), "P20R7: the extracted item catalog loads");
    }
};

// Every (source, level, tags) combination that a placed chest or a creature kill can roll.
struct Roll {
    LearningLootSource source;
    std::uint32_t level;
    std::vector<std::string> tags;
};

std::vector<Roll> world_rolls(const Sources& s) {
    std::vector<Roll> rolls;
    std::set<std::string> seen;
    for (const gamedata::ChestDefinition& chest : s.chests.chests()) {
        LearningLootSource source{};
        if (!world::learning_loot_source_of(chest.root, false, source)) {
            continue;
        }
        const std::uint32_t level = chest.contentLevel.value_or(1);
        std::string key = std::to_string(static_cast<int>(source)) + ":" + std::to_string(level);
        for (const std::string& t : chest.tags) {
            key += ":" + t;
        }
        if (seen.insert(key).second) {
            rolls.push_back(Roll{source, level, chest.tags});
        }
    }
    for (std::uint32_t level = 1; level <= 70; ++level) {
        rolls.push_back(Roll{LearningLootSource::creatureOrElite, level, {}});
    }
    return rolls;
}

void sources_by_skill(const Options&) {
    Sources s;
    const std::vector<Roll> rolls = world_rolls(s);
    std::set<std::string> reachable;
    for (const Roll& roll : rolls) {
        for (const world::LearningLootItem* item : world::learning_loot_candidates(roll.source, roll.level, roll.tags)) {
            reachable.insert(lower(item->item));
        }
    }
    std::size_t missingItems = 0;
    std::size_t missingRows = 0;
    std::size_t rows = 0;
    for (const world::LearningLootItem& item : world::learning_loot_items()) {
        check(s.catalog.find(item.item) != nullptr, std::string("P20R7: the learning item is in the item catalog: ") + item.item);
    }
    for (const world::LearningLootItem& item : world::learning_loot_items()) {
        if (reachable.count(lower(item.item)) == 0) {
            ++missingItems;
            note(std::string("P20R7: no placed source for ") + item.item);
        }
    }
    (void)missingRows;
    (void)rows;
    note("P20R7: learning items " + std::to_string(world::learning_loot_items().size()) + ", without a placed source "
         + std::to_string(missingItems));
    check(missingItems == 0, "P20R7: every mapped learning item has a placed chest or a creature level that can drop it: missing "
                                 + std::to_string(missingItems));

    for (const char* skill : {"Furnishing", "Cooking", "Armoring", "Weaponsmithing", "Engineering", "Arcana", "Jewelcrafting"}) {
        const world::LearningLootItem* sample = nullptr;
        for (const world::LearningLootItem& item : world::learning_loot_items()) {
            if (has_skill(item, skill)) {
                sample = &item;
                break;
            }
        }
        bool dropped = false;
        std::string from;
        if (sample != nullptr) {
            for (const Roll& roll : rolls) {
                const std::vector<const world::LearningLootItem*> candidates =
                    world::learning_loot_candidates(roll.source, roll.level, roll.tags);
                const auto found = std::find(candidates.begin(), candidates.end(), sample);
                if (found == candidates.end()) {
                    continue;
                }
                // Force the chance, and pick this item among the candidates.
                const float pick = (static_cast<float>(found - candidates.begin()) + 0.5F) / static_cast<float>(candidates.size());
                std::vector<world::LootDrop> drops{world::LootDrop{"ExistingDrop", 1, std::nullopt}};
                const world::LearningLootItem* added =
                    world::add_learning_loot(drops, roll.source, roll.level, roll.tags, 0.0F, pick);
                dropped = added == sample && drops.size() == 2 && drops.front().itemId == "ExistingDrop" && drops.back().itemId == sample->item;
                from = std::string(sample->item) + " at level " + std::to_string(roll.level);
                break;
            }
        }
        check(dropped, std::string("P20R7: a ") + skill + " learning item drops from its mapped source: " + from);
    }
}

void small_added_weight(const Options&) {
    Sources s;
    check(world::kLearningLootChance <= 0.015F, "P20R8: the added chance is at most the smallest existing schematic chance of a chest (1.5 percent)");
    // At most one item is added to one roll, and nothing is added when the chance roll fails.
    std::size_t largest = 0;
    for (const Roll& roll : world_rolls(s)) {
        largest = std::max(largest, world::learning_loot_candidates(roll.source, roll.level, roll.tags).size());
        std::vector<world::LootDrop> drops{world::LootDrop{"ExistingDrop", 1, std::nullopt}};
        check(world::add_learning_loot(drops, roll.source, roll.level, roll.tags, world::kLearningLootChance, 0.5F) == nullptr
                  && drops.size() == 1 && drops.front().itemId == "ExistingDrop",
              "P20R8: a failed chance roll adds nothing and keeps the existing drops");
        std::vector<world::LootDrop> hit;
        world::add_learning_loot(hit, roll.source, roll.level, roll.tags, 0.0F, 0.999F);
        check(hit.size() <= 1, "P20R8: a roll adds at most one learning item");
    }
    note("P20R8: largest candidate list of one roll " + std::to_string(largest));
    LearningLootSource source{};
    check(!world::learning_loot_source_of("QuestReward_ZQ2EG_Container03", false, source)
              && !world::learning_loot_source_of("DailySoloTrials", false, source)
              && !world::learning_loot_source_of("FTUE_ArchetypesLoot1", false, source)
              && !world::learning_loot_source_of("ContainerLootAlchemySmall", false, source),
          "P20R8: quest rewards, trials, the FTUE loot, and unmapped chests get no learning item");
    check(world::learning_loot_source_of("ContainerLootSmallLeveled", false, source) && source == LearningLootSource::furnitureChest,
          "P20R8: the small leveled chest is a furniture source");
    check(world::learning_loot_source_of("CreatureLootMaster", true, source) && source == LearningLootSource::creatureOrElite,
          "P20R8: the creature master table is a gear source");
}

void regions_and_bands(const Options&) {
    const std::vector<std::string> cutlass{"CutlassKeys"};
    const std::vector<std::string> windsward{"Windsward"};
    auto contains = [](const std::vector<const world::LearningLootItem*>& list, const char* id) {
        return std::any_of(list.begin(), list.end(), [&](const world::LearningLootItem* i) { return lower(i->item) == lower(id); });
    };
    // A Settler furniture schematic of tier 2 drops in the Settler regions (Windsward), not in Cutlass Keys. A style whose regions
    // have no furniture chest in its tier band falls back to every region (Pirate tier 2 here).
    const auto settlerWindsward = world::learning_loot_candidates(LearningLootSource::furnitureChest, 25, windsward);
    const auto settlerCutlass = world::learning_loot_candidates(LearningLootSource::furnitureChest, 25, cutlass);
    bool pirateSeen = false;
    bool settlerSeen = false;
    for (const world::LearningLootItem& item : world::learning_loot_items()) {
        if (item.source != LearningLootSource::furnitureChest || item.tier != 2) {
            continue;
        }
        if (item.region == 1) {
            settlerSeen = true;
            check(contains(settlerWindsward, item.item) && !contains(settlerCutlass, item.item),
                  std::string("P20R9: a Settler schematic of tier 2 drops in the Settler regions only: ") + item.item);
        }
        if (lower(item.item).find("pirate") != std::string::npos) {
            pirateSeen = true;
            check(item.region == 0 && contains(settlerCutlass, item.item) && contains(settlerWindsward, item.item),
                  std::string("P20R9: a Pirate schematic whose region has no chest of its band drops in every region: ") + item.item);
        }
    }
    check(pirateSeen && settlerSeen, "P20R9: the tier 2 Pirate and Settler samples exist");
    check(world::learning_loot_band(19) == 1 && world::learning_loot_band(20) == 2 && world::learning_loot_band(35) == 3
              && world::learning_loot_band(50) == 4 && world::learning_loot_band(60) == 5,
          "P20R9: the level bands");
    // A cooking recipe is not added by a furniture chest.
    for (const world::LearningLootItem* item : settlerCutlass) {
        check(item->source == LearningLootSource::furnitureChest, "P20R9: a furniture chest adds only furniture schematics");
    }
}

} // namespace

std::vector<Case> phase20r_loot_cases() {
    return {
        {"P20R7", "Phase 20R: sourceless learning items drop from mapped sources, one sample for each trade skill", sources_by_skill},
        {"P20R8", "Phase 20R: the added learning drop chance stays small, and quest rewards are not mapped", small_added_weight},
        {"P20R9", "Phase 20R: furniture schematics follow the region of their style and the level band", regions_and_bands},
    };
}

} // namespace soulwarden::backend::tests

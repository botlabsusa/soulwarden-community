// Phase 20R: loot sources for the learning items that have no drop, shop, or quest source in the extracted data.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace soulwarden::backend::world {

struct LootContext;
struct LootDrop;

/** The kind of loot source a learning item is added to. */
enum class LearningLootSource : std::uint8_t {
    furnitureChest,    // Furnishing schematics: ContainerLootSmallLeveled, ContainerLootLarge
    provisionChest,    // Cooking recipes: ContainerLootCookingSmall, ContainerLootCookingLarge
    creatureOrElite,   // gear patterns and weapon, Hercyne schematics: creature kills (CreatureLootMaster), ChestLootElite
};

/** One sourceless learning item. */
struct LearningLootItem {
    const char* item;
    const char* skill;    // trade skill, or several joined by '+'
    std::uint8_t tier;    // 1 to 5
    std::uint8_t region;  // 0 any, 1 Settler regions, 2 Cutlass Keys, 3 Ebonscale (Dunwood), 4 Brimstone
    LearningLootSource source;
};

/** The generated mapping (learning_loot_data.cpp). */
[[nodiscard]] const std::vector<LearningLootItem>& learning_loot_items();

/** The chance that one roll of a mapped source adds one learning item (1 percent). */
inline constexpr float kLearningLootChance = 0.01F;

/** @return The source kind of a loot table id (a chest root or a creature loot table), or no value when it is not mapped. */
[[nodiscard]] bool learning_loot_source_of(const std::string& tableId, bool creature, LearningLootSource& source);

/** @return The tier band of a content or creature level: 1: 1-19, 2: 20-34, 3: 35-49, 4: 50-59, 5: 60 and more. */
[[nodiscard]] std::uint8_t learning_loot_band(std::uint32_t level);

/** @return The learning items that a roll of this source at this level and with these loot tags can add. */
[[nodiscard]] std::vector<const LearningLootItem*> learning_loot_candidates(LearningLootSource source, std::uint32_t level,
                                                                            const std::vector<std::string>& tags);

/**
 * Adds one learning item to the drops with the chance kLearningLootChance when the source is mapped and an item fits the level band
 * (and, for furniture, the region of the chest). The choice among the fitting items is uniform. Existing drops are not changed.
 * @param unit a random number in [0, 1) for the chance; @param pick a random number in [0, 1) for the choice.
 * @return The added item, or nullptr.
 */
const LearningLootItem* add_learning_loot(std::vector<LootDrop>& drops, LearningLootSource source, std::uint32_t level,
                                         const std::vector<std::string>& tags, float unit, float pick);

} // namespace soulwarden::backend::world

// Phase 20R: loot sources for the learning items that have no drop, shop, or quest source in the extracted data.
#include "world/learning_loot.h"

#include <algorithm>
#include <cctype>

#include "world/rewards.h"

namespace soulwarden::backend::world {
namespace {

std::string lower(std::string_view text) {
    std::string out(text);
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

// Region groups of the furniture styles (the first loot tag of a chest is its territory).
bool region_fits(std::uint8_t region, const std::vector<std::string>& tags) {
    if (region == 0) {
        return true;
    }
    static constexpr const char* kSettler[] = {"windsward", "monarchs", "everfall", "firstlight"};
    for (const std::string& tag : tags) {
        const std::string t = lower(tag);
        if (region == 1) {
            for (const char* s : kSettler) {
                if (t == s) {
                    return true;
                }
            }
        } else if ((region == 2 && t == "cutlasskeys") || (region == 3 && t == "dunwood") || (region == 4 && t == "brimstone")) {
            return true;
        }
    }
    return false;
}

} // namespace

bool learning_loot_source_of(const std::string& tableId, bool creature, LearningLootSource& source) {
    const std::string id = lower(tableId);
    if (creature) {
        if (id == "creaturelootmaster") {
            source = LearningLootSource::creatureOrElite;
            return true;
        }
        return false;
    }
    if (id == "containerlootsmallleveled" || id == "containerlootlarge") {
        source = LearningLootSource::furnitureChest;
        return true;
    }
    if (id == "containerlootcookingsmall" || id == "containerlootcookinglarge") {
        source = LearningLootSource::provisionChest;
        return true;
    }
    if (id == "chestlootelite") {
        source = LearningLootSource::creatureOrElite;
        return true;
    }
    return false;
}

std::uint8_t learning_loot_band(std::uint32_t level) {
    return level < 20 ? 1 : level < 35 ? 2 : level < 50 ? 3 : level < 60 ? 4 : 5;
}

std::vector<const LearningLootItem*> learning_loot_candidates(LearningLootSource source, std::uint32_t level,
                                                             const std::vector<std::string>& tags) {
    std::vector<const LearningLootItem*> out;
    const std::uint8_t band = learning_loot_band(level);
    for (const LearningLootItem& item : learning_loot_items()) {
        if (item.source != source || item.tier != band) {
            continue;
        }
        if (source == LearningLootSource::furnitureChest && !region_fits(item.region, tags)) {
            continue;
        }
        out.push_back(&item);
    }
    return out;
}

const LearningLootItem* add_learning_loot(std::vector<LootDrop>& drops, LearningLootSource source, std::uint32_t level,
                                         const std::vector<std::string>& tags, float unit, float pick) {
    if (!(unit < kLearningLootChance)) {
        return nullptr;
    }
    const std::vector<const LearningLootItem*> candidates = learning_loot_candidates(source, level, tags);
    if (candidates.empty()) {
        return nullptr;
    }
    std::size_t index = static_cast<std::size_t>(pick * static_cast<float>(candidates.size()));
    index = std::min(index, candidates.size() - 1);
    const LearningLootItem* item = candidates[index];
    drops.push_back(LootDrop{item->item, 1, std::nullopt});
    return item;
}

} // namespace soulwarden::backend::world

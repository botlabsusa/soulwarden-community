#include "gamedata/fishing_data.h"

#include <algorithm>
#include <cctype>
#include <fstream>

#include <nlohmann/json.hpp>

namespace soulwarden::backend::gamedata {
namespace {

std::string lower_copy(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

} // namespace

bool FishingData::load(const std::string& path) {
    m_loaded = false;
    m_error.clear();
    m_rewards = {};
    m_baits.clear();
    m_waterTypes.clear();
    m_behaviors.clear();
    m_poles.clear();
    m_catchables.clear();
    m_hotspots.clear();
    m_baitById.clear();
    m_baitByCrc.clear();
    m_waterById.clear();
    m_waterByCrc.clear();
    m_behaviorById.clear();
    m_poleById.clear();
    m_catchableById.clear();
    m_catchableByCrc.clear();
    m_hotspotById.clear();

    std::ifstream in(path);
    if (!in) {
        m_error = "cannot open file";
        return false;
    }

    nlohmann::json root;
    try {
        in >> root;
    } catch (const std::exception& e) {
        m_error = std::string("json parse error: ") + e.what();
        return false;
    }

    if (!root.is_object()) {
        m_error = "root is not a json object";
        return false;
    }

    if (const auto it = root.find("rewards"); it != root.end() && it->is_object()) {
        m_rewards.hookFishingXp = it->value("hookFishingXp", 20U);
        m_rewards.hookCharacterXp = it->value("hookCharacterXp", 5U);
        m_rewards.catchFishingXpBase = it->value("catchFishingXpBase", 20U);
        m_rewards.catchCharacterXpBase = it->value("catchCharacterXpBase", 80U);
        m_rewards.catchTerritoryStandingBase = it->value("catchTerritoryStandingBase", 75U);
    }

    if (const auto it = root.find("baits"); it != root.end() && it->is_array()) {
        m_baits.reserve(it->size());
        for (const auto& j : *it) {
            if (!j.is_object()) continue;
            FishingBaitRow row;
            row.id = j.value("id", std::string{});
            if (row.id.empty()) continue;
            row.crc = j.value("crc", 0U);
            row.category = j.value("category", std::string{"FRESH WATER"});
            if (const auto tags = j.find("requiredWaterTags"); tags != j.end() && tags->is_array()) {
                for (const auto& t : *tags) {
                    if (t.is_string()) row.requiredWaterTags.push_back(t.get<std::string>());
                }
            }
            row.rarityModifier = j.value("rarityModifier", 0.0F);
            row.sizeModifier = j.value("sizeModifier", 0.0F);
            row.nibbleTimeMultiplier = j.value("nibbleTimeMultiplier", 1.0F);
            const std::size_t idx = m_baits.size();
            m_baitById[lower_copy(row.id)] = idx;
            if (row.crc != 0) m_baitByCrc[row.crc] = idx;
            m_baits.push_back(std::move(row));
        }
    }

    if (const auto it = root.find("waterTypes"); it != root.end() && it->is_array()) {
        m_waterTypes.reserve(it->size());
        for (const auto& j : *it) {
            if (!j.is_object()) continue;
            FishingWaterRow row;
            row.id = j.value("id", std::string{});
            if (row.id.empty()) continue;
            row.crc = j.value("crc", 0U);
            row.isSaltwater = j.value("isSaltwater", false);
            row.depth = j.value("depth", std::string{"SHALLOW"});
            row.nibbleMinSec = j.value("nibbleMinSec", 10.0F);
            row.nibbleMaxSec = j.value("nibbleMaxSec", 20.0F);
            row.biteMinSec = j.value("biteMinSec", 1.0F);
            row.biteMaxSec = j.value("biteMaxSec", 1.5F);
            const std::size_t idx = m_waterTypes.size();
            m_waterById[lower_copy(row.id)] = idx;
            if (row.crc != 0) m_waterByCrc[row.crc] = idx;
            m_waterTypes.push_back(std::move(row));
        }
    }

    if (const auto it = root.find("behaviors"); it != root.end() && it->is_array()) {
        m_behaviors.reserve(it->size());
        for (const auto& j : *it) {
            if (!j.is_object()) continue;
            FishingBehaviorRow row;
            row.id = j.value("id", std::string{});
            if (row.id.empty()) continue;
            row.crc = j.value("crc", 0U);
            row.pattern = j.value("pattern", 0U);
            row.localizationKey = j.value("localizationKey", std::string{});
            const std::size_t idx = m_behaviors.size();
            m_behaviorById[lower_copy(row.id)] = idx;
            m_behaviors.push_back(std::move(row));
        }
    }

    if (const auto it = root.find("poles"); it != root.end() && it->is_array()) {
        m_poles.reserve(it->size());
        for (const auto& j : *it) {
            if (!j.is_object()) continue;
            FishingPoleRow row;
            row.id = j.value("id", std::string{});
            if (row.id.empty()) continue;
            row.crc = j.value("crc", 0U);
            row.castMinMeters = j.value("castMinMeters", 5.0F);
            row.castMaxMeters = j.value("castMaxMeters", 12.0F);
            row.rarityModifier = j.value("rarityModifier", 0.0F);
            row.sizeModifier = j.value("sizeModifier", 0.0F);
            row.reelTimeSeconds = j.value("reelTimeSeconds", 8.0F);
            row.tensionGainPerSec = j.value("tensionGainPerSec", 12.5F);
            row.tensionRecoverPerSec = j.value("tensionRecoverPerSec", 27.5F);
            const std::size_t idx = m_poles.size();
            m_poleById[lower_copy(row.id)] = idx;
            m_poles.push_back(std::move(row));
        }
    }

    if (const auto it = root.find("catchables"); it != root.end() && it->is_array()) {
        m_catchables.reserve(it->size());
        for (const auto& j : *it) {
            if (!j.is_object()) continue;
            FishingCatchableRow row;
            row.id = j.value("id", std::string{});
            if (row.id.empty()) continue;
            row.crc = j.value("crc", 0U);
            row.size = j.value("size", std::string{"Medium"});
            row.rarity = j.value("rarity", std::string{"common"});
            if (const auto tags = j.find("waterTags"); tags != j.end() && tags->is_array()) {
                for (const auto& t : *tags) {
                    if (t.is_string()) row.waterTags.push_back(t.get<std::string>());
                }
            }
            row.weightMinLbs = j.value("weightMinLbs", 1.0F);
            row.weightMaxLbs = j.value("weightMaxLbs", 5.0F);
            row.lengthMinIn = j.value("lengthMinIn", 8.0F);
            row.lengthMaxIn = j.value("lengthMaxIn", 16.0F);
            row.fishingXp = j.value("fishingXp", 100U);
            if (const auto behs = j.find("behaviors"); behs != j.end() && behs->is_array()) {
                for (const auto& b : *behs) {
                    if (b.is_string()) row.behaviors.push_back(b.get<std::string>());
                }
            }
            row.tensionMultiplier = j.value("tensionMultiplier", 1.0F);
            const std::size_t idx = m_catchables.size();
            m_catchableById[lower_copy(row.id)] = idx;
            if (row.crc != 0) m_catchableByCrc[row.crc] = idx;
            m_catchables.push_back(std::move(row));
        }
    }

    if (const auto it = root.find("hotspots"); it != root.end() && it->is_array()) {
        m_hotspots.reserve(it->size());
        for (const auto& j : *it) {
            if (!j.is_object()) continue;
            FishingHotspotRow row;
            row.id = j.value("id", std::string{});
            if (row.id.empty()) continue;
            row.crc = j.value("crc", 0U);
            row.displayName = j.value("displayName", std::string{});
            row.requiredLevel = j.value("requiredLevel", 0U);
            row.rarityModifier = j.value("rarityModifier", 0.0F);
            row.sizeModifier = j.value("sizeModifier", 0.0F);
            row.lootTag = j.value("lootTag", std::string{});
            row.nibbleMinSec = j.value("nibbleMinSec", 3.0F);
            row.nibbleMaxSec = j.value("nibbleMaxSec", 6.0F);
            row.biteMinSec = j.value("biteMinSec", 1.0F);
            row.biteMaxSec = j.value("biteMaxSec", 1.5F);
            const std::size_t idx = m_hotspots.size();
            m_hotspotById[lower_copy(row.id)] = idx;
            m_hotspots.push_back(std::move(row));
        }
    }

    m_loaded = true;
    return true;
}

const FishingBaitRow* FishingData::find_bait(std::string_view id) const {
    const auto it = m_baitById.find(lower_copy(id));
    return it == m_baitById.end() ? nullptr : &m_baits[it->second];
}

const FishingBaitRow* FishingData::find_bait_by_crc(std::uint32_t crc) const {
    const auto it = m_baitByCrc.find(crc);
    return it == m_baitByCrc.end() ? nullptr : &m_baits[it->second];
}

const FishingWaterRow* FishingData::find_water(std::string_view id) const {
    const auto it = m_waterById.find(lower_copy(id));
    return it == m_waterById.end() ? nullptr : &m_waterTypes[it->second];
}

const FishingWaterRow* FishingData::find_water_by_crc(std::uint32_t crc) const {
    const auto it = m_waterByCrc.find(crc);
    return it == m_waterByCrc.end() ? nullptr : &m_waterTypes[it->second];
}

const FishingBehaviorRow* FishingData::find_behavior(std::string_view id) const {
    const auto it = m_behaviorById.find(lower_copy(id));
    return it == m_behaviorById.end() ? nullptr : &m_behaviors[it->second];
}

const FishingPoleRow* FishingData::find_pole(std::string_view id) const {
    const auto it = m_poleById.find(lower_copy(id));
    return it == m_poleById.end() ? nullptr : &m_poles[it->second];
}

const FishingCatchableRow* FishingData::find_catchable(std::string_view id) const {
    const auto it = m_catchableById.find(lower_copy(id));
    return it == m_catchableById.end() ? nullptr : &m_catchables[it->second];
}

const FishingCatchableRow* FishingData::find_catchable_by_crc(std::uint32_t crc) const {
    const auto it = m_catchableByCrc.find(crc);
    return it == m_catchableByCrc.end() ? nullptr : &m_catchables[it->second];
}

const FishingHotspotRow* FishingData::find_hotspot(std::string_view id) const {
    const auto it = m_hotspotById.find(lower_copy(id));
    return it == m_hotspotById.end() ? nullptr : &m_hotspots[it->second];
}

} // namespace soulwarden::backend::gamedata

#include "gamedata/housing_data.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <nlohmann/json.hpp>

namespace soulwarden::backend::gamedata {
namespace {

constexpr int kHousingDataFormat = 1;

std::string to_lower_ascii(std::string_view text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return out;
}

} // namespace

bool HousingData::load(const std::string& path) {
    m_loaded = false;
    m_error.clear();
    m_types.clear();
    m_items.clear();
    m_plots.clear();
    m_plotById.clear();
    m_plotByAddress.clear();
    m_plotBySlice.clear();
    m_typeByTier.clear();
    m_typeById.clear();
    m_itemById.clear();
    m_itemByCrc.clear();
    m_trophyCount = 0;
    m_storageCount = 0;

    std::ifstream input(path);
    if (!input.is_open()) {
        m_error = "cannot open file";
        return false;
    }

    nlohmann::json root;
    try {
        input >> root;
    } catch (const std::exception& exc) {
        m_error = std::string("invalid JSON: ") + exc.what();
        return false;
    }

    if (!root.is_object() || root.value("format", 0) != kHousingDataFormat
        || !root.contains("houseTypes") || !root["houseTypes"].is_array()
        || !root.contains("items") || !root["items"].is_array()) {
        m_error = "unexpected housing-data.json format";
        return false;
    }

    for (const auto& entry : root["houseTypes"]) {
        if (!entry.is_object()) {
            continue;
        }
        HouseTypeRow row;
        row.id = entry.value("id", std::string{});
        row.tier = entry.value("tier", 0U);
        row.costCents = entry.value("costCents", std::uint64_t{0});
        row.upkeepCents = entry.value("upkeepCents", std::uint64_t{0});
        row.recallCooldownMinutes = entry.value("recallCooldownMinutes", 240U);
        row.requiredStanding = entry.value("requiredStanding", 1U);
        row.maxItems = entry.value("maxItems", 100U);
        row.maxTrophies = entry.value("maxTrophies", 5U);
        row.maxStorageChests = entry.value("maxStorageChests", 1U);
        row.localizationTag = entry.value("localizationTag", std::string{});
        if (row.id.empty() || row.tier == 0) {
            continue;
        }
        const std::size_t idx = m_types.size();
        m_typeByTier[row.tier] = idx;
        m_typeById[to_lower_ascii(row.id)] = idx;
        m_types.push_back(std::move(row));
    }

    m_items.reserve(root["items"].size());
    for (const auto& entry : root["items"]) {
        if (!entry.is_object()) {
            continue;
        }
        HousingItemRow row;
        row.id = entry.value("id", std::string{});
        row.crc = entry.value("crc", 0U);
        row.tier = entry.value("tier", 0U);
        row.category = entry.value("category", std::string{});
        row.isTrophy = entry.value("isTrophy", false);
        row.trophyGroup = entry.value("trophyGroup", std::string{});
        row.statusEffectId = entry.value("statusEffectId", std::string{});
        row.isStorage = entry.value("isStorage", false);
        row.storageBonus = entry.value("storageBonus", 0U);
        row.isMtx = entry.value("isMtx", false);
        if (row.id.empty()) {
            continue;
        }
        if (row.isTrophy) {
            ++m_trophyCount;
        }
        if (row.isStorage) {
            ++m_storageCount;
        }
        const std::size_t idx = m_items.size();
        m_itemById[to_lower_ascii(row.id)] = idx;
        if (row.crc != 0) {
            m_itemByCrc[row.crc] = idx;
        }
        m_items.push_back(std::move(row));
    }

    if (root.contains("plots") && root["plots"].is_array()) {
        m_plots.reserve(root["plots"].size());
        for (const auto& entry : root["plots"]) {
            if (!entry.is_object()) {
                continue;
            }
            HousePlotRow row;
            row.plotId = entry.value("plotId", std::uint64_t{0});
            row.address = entry.value("address", std::string{});
            row.settlement = entry.value("settlement", std::string{});
            row.territoryId = entry.value("territoryId", 0U);
            row.houseTypeId = entry.value("houseTypeId", std::string{});
            row.tier = entry.value("tier", 1U);
            if (entry.contains("position") && entry["position"].is_array() && entry["position"].size() == 3) {
                row.posX = entry["position"][0].get<float>();
                row.posY = entry["position"][1].get<float>();
                row.posZ = entry["position"][2].get<float>();
            }
            row.yaw = entry.value("yaw", 0.0F);
            row.slice = entry.value("slice", std::string{});
            if (row.plotId == 0) {
                continue;
            }
            const std::size_t idx = m_plots.size();
            m_plotById[row.plotId] = idx;
            if (!row.address.empty()) {
                m_plotByAddress[to_lower_ascii(row.address)] = idx;
            }
            if (!row.slice.empty()) {
                m_plotBySlice[to_lower_ascii(row.slice)] = idx;
            }
            m_plots.push_back(std::move(row));
        }
    }

    m_loaded = true;
    return true;
}

const HouseTypeRow* HousingData::find_type(std::uint32_t tier) const {
    const auto it = m_typeByTier.find(tier);
    return it == m_typeByTier.end() ? nullptr : &m_types[it->second];
}

const HouseTypeRow* HousingData::find_type_by_id(std::string_view id) const {
    const auto it = m_typeById.find(to_lower_ascii(id));
    return it == m_typeById.end() ? nullptr : &m_types[it->second];
}

const HousingItemRow* HousingData::find_item(std::string_view id) const {
    const auto it = m_itemById.find(to_lower_ascii(id));
    return it == m_itemById.end() ? nullptr : &m_items[it->second];
}

const HousingItemRow* HousingData::find_item_by_crc(std::uint32_t crc) const {
    const auto it = m_itemByCrc.find(crc);
    return it == m_itemByCrc.end() ? nullptr : &m_items[it->second];
}


const HousePlotRow* HousingData::find_plot(std::uint64_t plotId) const {
    const auto it = m_plotById.find(plotId);
    return it == m_plotById.end() ? nullptr : &m_plots[it->second];
}

const HousePlotRow* HousingData::find_plot_by_key(std::string_view key) const {
    if (key.empty()) {
        return nullptr;
    }
    bool allDigits = true;
    for (char ch : key) {
        if (ch < '0' || ch > '9') {
            allDigits = false;
            break;
        }
    }
    if (allDigits) {
        try {
            const std::uint64_t id = std::stoull(std::string(key));
            if (const HousePlotRow* p = find_plot(id)) {
                return p;
            }
        } catch (const std::exception&) {
        }
    }
    const std::string low = to_lower_ascii(key);
    if (const auto it = m_plotByAddress.find(low); it != m_plotByAddress.end()) {
        return &m_plots[it->second];
    }
    if (const auto it = m_plotBySlice.find(low); it != m_plotBySlice.end()) {
        return &m_plots[it->second];
    }
    return nullptr;
}

std::vector<const HousePlotRow*> HousingData::plots_in_territory(std::uint32_t territoryId) const {
    std::vector<const HousePlotRow*> out;
    for (const HousePlotRow& p : m_plots) {
        if (territoryId == 0 || p.territoryId == territoryId) {
            out.push_back(&p);
        }
    }
    return out;
}

} // namespace soulwarden::backend::gamedata


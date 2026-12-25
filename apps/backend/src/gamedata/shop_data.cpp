#include "gamedata/shop_data.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>

#include <nlohmann/json.hpp>

#include "gamedata/progression_tables.h"

namespace soulwarden::backend::gamedata {
namespace {

std::uint64_t read_u64(const nlohmann::json& obj, const char* key, std::uint64_t fallback = 0) {
    const auto it = obj.find(key);
    if (it == obj.end() || it->is_null()) {
        return fallback;
    }
    if (it->is_number_unsigned()) {
        return it->get<std::uint64_t>();
    }
    if (it->is_number_integer()) {
        const auto v = it->get<std::int64_t>();
        return v > 0 ? static_cast<std::uint64_t>(v) : 0;
    }
    return fallback;
}

std::string read_str(const nlohmann::json& obj, const char* key) {
    const auto it = obj.find(key);
    if (it == obj.end() || !it->is_string()) {
        return {};
    }
    return it->get<std::string>();
}

} // namespace

std::uint32_t ShopData::conversion_crc(std::string_view id) {
    return progression_id(id);
}

bool ShopData::fail(std::string cause) {
    *this = ShopData{};
    m_error = std::move(cause);
    return false;
}

bool ShopData::load(const std::string& path) {
    std::ifstream file(path);
    if (!file) {
        return fail("could not open " + path);
    }
    std::ostringstream buffer;
    buffer << file.rdbuf();
    return load_text(buffer.str());
}

bool ShopData::load_text(const std::string& text) {
    *this = ShopData{};
    nlohmann::json doc;
    try {
        doc = nlohmann::json::parse(text);
    } catch (const std::exception& err) {
        return fail(std::string("invalid JSON: ") + err.what());
    }
    if (!doc.is_object() || !doc.contains("conversions") || !doc["conversions"].is_array()) {
        return fail("shop-data.json is missing array 'conversions'");
    }
    const auto& arr = doc["conversions"];
    m_conversions.reserve(arr.size());
    for (const auto& item : arr) {
        if (!item.is_object()) {
            continue;
        }
        ShopConversion row;
        row.id = read_str(item, "id");
        if (row.id.empty()) {
            continue;
        }
        row.crc = static_cast<std::uint32_t>(read_u64(item, "crc", conversion_crc(row.id)));
        row.itemId = read_str(item, "itemId");
        row.itemQty = static_cast<std::uint32_t>(std::max<std::uint64_t>(1, read_u64(item, "itemQty", 1)));
        row.bought = item.value("bought", true);
        row.displayOrder = static_cast<std::uint32_t>(read_u64(item, "displayOrder", 0));
        row.progressionId = read_str(item, "progressionId");
        row.rankCheckProgressionId = read_str(item, "rankCheckProgressionId");
        row.requiredRank = static_cast<std::uint32_t>(read_u64(item, "requiredRank", 0));
        row.progressionCost = read_u64(item, "progressionCost", 0);
        row.coinCost = read_u64(item, "coinCost", 0);
        row.progression2Id = read_str(item, "progression2Id");
        row.progression2Cost = read_u64(item, "progression2Cost", 0);
        row.progression3Id = read_str(item, "progression3Id");
        row.progression3Cost = read_u64(item, "progression3Cost", 0);
        row.currencyItemId = read_str(item, "currencyItemId");
        row.currencyItemCost = static_cast<std::uint32_t>(read_u64(item, "currencyItemCost", 0));
        row.cooldownSeconds = read_u64(item, "cooldownSeconds", 0);
        row.entitlementId = read_str(item, "entitlementId");
        row.achievementId = read_str(item, "achievementId");
        if (const auto pit = item.find("perks"); pit != item.end() && pit->is_array()) {
            for (const auto& p : *pit) {
                if (p.is_string() && !p.get<std::string>().empty()) {
                    row.perks.push_back(p.get<std::string>());
                }
            }
        }
        const std::size_t index = m_conversions.size();
        m_byCrc[row.crc] = index;
        m_conversions.push_back(std::move(row));
    }
    m_loaded = true;
    return true;
}

const ShopConversion* ShopData::find(std::uint32_t crc) const {
    const auto it = m_byCrc.find(crc);
    return it == m_byCrc.end() ? nullptr : &m_conversions[it->second];
}

const ShopConversion* ShopData::find(std::string_view id) const {
    return find(conversion_crc(id));
}

} // namespace soulwarden::backend::gamedata


#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace soulwarden::backend::gamedata {

inline constexpr const char* kShopDataFile = "shop-data.json";

/** One currency-conversion shop row from javelindata_itemcurrencyconversion.datasheet. */
struct ShopConversion {
    std::string id;
    std::uint32_t crc{0};
    std::string itemId;
    std::uint32_t itemQty{1};
    bool bought{false};
    std::uint32_t displayOrder{0};
    std::string progressionId;
    std::string rankCheckProgressionId;
    std::uint32_t requiredRank{0};
    std::uint64_t progressionCost{0};
    std::uint64_t coinCost{0};
    std::string progression2Id;
    std::uint64_t progression2Cost{0};
    std::string progression3Id;
    std::uint64_t progression3Cost{0};
    std::string currencyItemId;
    std::uint32_t currencyItemCost{0};
    std::uint64_t cooldownSeconds{0};
    std::string entitlementId;
    std::string achievementId;
    std::vector<std::string> perks;
};

/** Faction & NPC currency-conversion shop catalog loaded from GAMEDATA_DIR/shop-data.json. */
class ShopData {
public:
    /** @return True when the file was read and parsed cleanly. */
    [[nodiscard]] bool load(const std::string& path);
    /** @return True when the JSON text parsed cleanly (tests). */
    [[nodiscard]] bool load_text(const std::string& text);

    [[nodiscard]] bool loaded() const {
        return m_loaded;
    }
    [[nodiscard]] const std::string& error() const {
        return m_error;
    }
    [[nodiscard]] const std::vector<ShopConversion>& conversions() const {
        return m_conversions;
    }
    [[nodiscard]] const ShopConversion* find(std::uint32_t crc) const;
    [[nodiscard]] const ShopConversion* find(std::string_view id) const;

    /** Lower-case CRC-32 used by the client for ConversionID lookups on the wire. */
    [[nodiscard]] static std::uint32_t conversion_crc(std::string_view id);

private:
    bool fail(std::string cause);

    bool m_loaded{false};
    std::string m_error;
    std::vector<ShopConversion> m_conversions;
    std::unordered_map<std::uint32_t, std::size_t> m_byCrc;
};

} // namespace soulwarden::backend::gamedata


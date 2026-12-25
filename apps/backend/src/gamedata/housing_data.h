#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace soulwarden::backend::gamedata {

inline constexpr const char* kHousingDataFile = "housing-data.json";

/** One house tier row from javelindata_housetypes.datasheet (HouseTypeTier1..5). */
struct HouseTypeRow {
    std::string id;
    std::uint32_t tier{1};
    /** Base purchase price in coin cents (e.g. 500000 = 5,000.00 coin). */
    std::uint64_t costCents{0};
    /** Upkeep cost per 5-day cycle in coin cents. */
    std::uint64_t upkeepCents{0};
    /** Fast travel / Recall to House cooldown in minutes (240, 180, 150, 120). */
    std::uint32_t recallCooldownMinutes{240};
    /** Territory standing level required to purchase this tier. */
    std::uint32_t requiredStanding{1};
    /** Maximum placed housing items without territory standing perks (100, 125, 150, 200, 250). */
    std::uint32_t maxItems{100};
    /** Maximum trophy buff items placed in one house (LimiterTrophyBuff = 5). */
    std::uint32_t maxTrophies{5};
    /** Maximum storage chests placed in one house (LimiterStorage = 1..4). */
    std::uint32_t maxStorageChests{1};
    std::string localizationTag;
};

/** One housing furniture / decoration / trophy / storage chest row from javelindata_housingitems(+_mtx).datasheet. */
struct HousingItemRow {
    std::string id;
    std::uint32_t crc{0};
    std::uint32_t tier{0};
    std::string category;
    bool isTrophy{false};
    /** Unique per-house bonus group tag (e.g. "OtherLootLuckBonus", "CombatAncientBonus"). */
    std::string trophyGroup;
    /** Status effect ID applied when this trophy is active (e.g. "HousingDmgAncientsT3"). */
    std::string statusEffectId;
    bool isStorage{false};
    std::uint32_t storageBonus{0};
    bool isMtx{false};
};

/** One physical settlement house-door plot extracted from Aeternum settlement slices (Phase 4B). */
struct HousePlotRow {
    std::uint64_t plotId{0};
    std::string address;
    std::string settlement;
    std::uint32_t territoryId{0};
    std::string houseTypeId;
    std::uint32_t tier{1};
    float posX{0.0F};
    float posY{0.0F};
    float posZ{0.0F};
    float yaw{0.0F};
    std::string slice;
};

class HousingData {
public:
    bool load(const std::string& path);

    [[nodiscard]] bool loaded() const { return m_loaded; }
    [[nodiscard]] const std::string& error() const { return m_error; }

    [[nodiscard]] const std::vector<HouseTypeRow>& types() const { return m_types; }
    [[nodiscard]] const std::vector<HousingItemRow>& items() const { return m_items; }
    [[nodiscard]] const std::vector<HousePlotRow>& plots() const { return m_plots; }
    [[nodiscard]] std::size_t trophy_count() const { return m_trophyCount; }
    [[nodiscard]] std::size_t storage_count() const { return m_storageCount; }

    [[nodiscard]] const HouseTypeRow* find_type(std::uint32_t tier) const;
    [[nodiscard]] const HouseTypeRow* find_type_by_id(std::string_view id) const;
    [[nodiscard]] const HousingItemRow* find_item(std::string_view id) const;
    [[nodiscard]] const HousingItemRow* find_item_by_crc(std::uint32_t crc) const;
    [[nodiscard]] const HousePlotRow* find_plot(std::uint64_t plotId) const;
    [[nodiscard]] const HousePlotRow* find_plot_by_key(std::string_view key) const;
    [[nodiscard]] std::vector<const HousePlotRow*> plots_in_territory(std::uint32_t territoryId) const;

private:
    bool m_loaded{false};
    std::string m_error;
    std::vector<HouseTypeRow> m_types;
    std::vector<HousingItemRow> m_items;
    std::vector<HousePlotRow> m_plots;
    std::unordered_map<std::uint32_t, std::size_t> m_typeByTier;
    std::unordered_map<std::string, std::size_t> m_typeById;
    std::unordered_map<std::string, std::size_t> m_itemById;
    std::unordered_map<std::uint32_t, std::size_t> m_itemByCrc;
    std::unordered_map<std::uint64_t, std::size_t> m_plotById;
    std::unordered_map<std::string, std::size_t> m_plotByAddress;
    std::unordered_map<std::string, std::size_t> m_plotBySlice;
    std::size_t m_trophyCount{0};
    std::size_t m_storageCount{0};
};

} // namespace soulwarden::backend::gamedata


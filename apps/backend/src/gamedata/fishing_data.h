#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace soulwarden::backend::gamedata {

inline constexpr const char* kFishingDataFile = "fishing-data.json";

struct FishingBaitRow {
    std::string id;
    std::uint32_t crc{0};
    /** UI category: "FRESH WATER", "SALT WATER", or "SEAWEED". */
    std::string category;
    std::vector<std::string> requiredWaterTags;
    float rarityModifier{0.0F};
    float sizeModifier{0.0F};
    float nibbleTimeMultiplier{1.0F};
};

struct FishingWaterRow {
    std::string id;
    std::uint32_t crc{0};
    bool isSaltwater{false};
    /** "VERY_SHALLOW", "SHALLOW", or "DEEP". */
    std::string depth;
    float nibbleMinSec{10.0F};
    float nibbleMaxSec{20.0F};
    float biteMinSec{1.0F};
    float biteMaxSec{1.5F};
};

struct FishingBehaviorRow {
    std::string id;
    std::uint32_t crc{0};
    std::uint32_t pattern{0};
    std::string localizationKey;
};

struct FishingPoleRow {
    std::string id;
    std::uint32_t crc{0};
    float castMinMeters{5.0F};
    float castMaxMeters{12.0F};
    float rarityModifier{0.0F};
    float sizeModifier{0.0F};
    float reelTimeSeconds{8.0F};
    float tensionGainPerSec{12.5F};
    float tensionRecoverPerSec{27.5F};
};

struct FishingCatchableRow {
    std::string id;
    std::uint32_t crc{0};
    /** "Small", "Medium", or "Large". */
    std::string size;
    /** "common", "uncommon", "rare", or "legendary". */
    std::string rarity;
    /** "Fresh", "Salt", or both. */
    std::vector<std::string> waterTags;
    float weightMinLbs{1.0F};
    float weightMaxLbs{5.0F};
    float lengthMinIn{8.0F};
    float lengthMaxIn{16.0F};
    std::uint32_t fishingXp{100};
    std::vector<std::string> behaviors;
    float tensionMultiplier{1.0F};
};

struct FishingHotspotRow {
    std::string id;
    std::uint32_t crc{0};
    std::string displayName;
    std::uint32_t requiredLevel{0};
    float rarityModifier{0.0F};
    float sizeModifier{0.0F};
    std::string lootTag;
    float nibbleMinSec{3.0F};
    float nibbleMaxSec{6.0F};
    float biteMinSec{1.0F};
    float biteMaxSec{1.5F};
};

struct FishingRewardsConfig {
    std::uint32_t hookFishingXp{20};
    std::uint32_t hookCharacterXp{5};
    std::uint32_t catchFishingXpBase{20};
    std::uint32_t catchCharacterXpBase{80};
    std::uint32_t catchTerritoryStandingBase{75};
};

class FishingData {
public:
    bool load(const std::string& path);

    [[nodiscard]] bool loaded() const { return m_loaded; }
    [[nodiscard]] const std::string& error() const { return m_error; }

    [[nodiscard]] const FishingRewardsConfig& rewards() const { return m_rewards; }
    [[nodiscard]] const std::vector<FishingBaitRow>& baits() const { return m_baits; }
    [[nodiscard]] const std::vector<FishingWaterRow>& water_types() const { return m_waterTypes; }
    [[nodiscard]] const std::vector<FishingBehaviorRow>& behaviors() const { return m_behaviors; }
    [[nodiscard]] const std::vector<FishingPoleRow>& poles() const { return m_poles; }
    [[nodiscard]] const std::vector<FishingCatchableRow>& catchables() const { return m_catchables; }
    [[nodiscard]] const std::vector<FishingHotspotRow>& hotspots() const { return m_hotspots; }

    [[nodiscard]] const FishingBaitRow* find_bait(std::string_view id) const;
    [[nodiscard]] const FishingBaitRow* find_bait_by_crc(std::uint32_t crc) const;
    [[nodiscard]] const FishingWaterRow* find_water(std::string_view id) const;
    [[nodiscard]] const FishingWaterRow* find_water_by_crc(std::uint32_t crc) const;
    [[nodiscard]] const FishingBehaviorRow* find_behavior(std::string_view id) const;
    [[nodiscard]] const FishingPoleRow* find_pole(std::string_view id) const;
    [[nodiscard]] const FishingCatchableRow* find_catchable(std::string_view id) const;
    [[nodiscard]] const FishingCatchableRow* find_catchable_by_crc(std::uint32_t crc) const;
    [[nodiscard]] const FishingHotspotRow* find_hotspot(std::string_view id) const;

private:
    bool m_loaded{false};
    std::string m_error;
    FishingRewardsConfig m_rewards;
    std::vector<FishingBaitRow> m_baits;
    std::vector<FishingWaterRow> m_waterTypes;
    std::vector<FishingBehaviorRow> m_behaviors;
    std::vector<FishingPoleRow> m_poles;
    std::vector<FishingCatchableRow> m_catchables;
    std::vector<FishingHotspotRow> m_hotspots;

    std::unordered_map<std::string, std::size_t> m_baitById;
    std::unordered_map<std::uint32_t, std::size_t> m_baitByCrc;
    std::unordered_map<std::string, std::size_t> m_waterById;
    std::unordered_map<std::uint32_t, std::size_t> m_waterByCrc;
    std::unordered_map<std::string, std::size_t> m_behaviorById;
    std::unordered_map<std::string, std::size_t> m_poleById;
    std::unordered_map<std::string, std::size_t> m_catchableById;
    std::unordered_map<std::uint32_t, std::size_t> m_catchableByCrc;
    std::unordered_map<std::string, std::size_t> m_hotspotById;
};

} // namespace soulwarden::backend::gamedata

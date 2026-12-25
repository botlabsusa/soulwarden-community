#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace soulwarden::backend::gamedata {

inline constexpr const char* kTerritoryDataFile = "territory-data.json";
inline constexpr std::uint64_t kLifestyleBuffDurationSeconds = 259200; // 72h / 3 days

struct TerritorySettlementRow {
    std::uint32_t id{0};
    std::string name;
    std::string slug;
};

struct TerritoryStationRow {
    std::string id;
    std::string name;
    std::string stationType;
    std::string projectCategory;
    std::uint32_t minTier{2};
    std::uint32_t maxTier{5};
    std::uint32_t defaultTier{5};
};

struct LifestyleBuffRow {
    std::string id;
    std::string name;
    std::string category;
    std::string description;
    std::string projectId;
    std::uint32_t projectCrc{0};
    std::string statusEffectId;
    std::uint64_t durationSeconds{kLifestyleBuffDurationSeconds};
    std::uint32_t craftingGsBonus{0};
    double percentBonus{0.0};
};

struct TownProjectTemplateRow {
    std::string id;
    std::string title;
    std::string category;
    std::string objectiveText;
    std::uint32_t targetCount{1};
    std::uint64_t xpReward{0};
    std::uint64_t standingReward{0};
    std::uint64_t coinReward{0};
};

class TerritoryData {
public:
    bool load(const std::string& path);

    /** Built-in fallback catalog (identical to extracted territory-data.json) for unit tests or missing file. */
    [[nodiscard]] static const TerritoryData& defaults();

    [[nodiscard]] bool loaded() const { return m_loaded; }
    [[nodiscard]] const std::string& error() const { return m_error; }

    [[nodiscard]] const std::vector<TerritorySettlementRow>& settlements() const { return m_settlements; }
    [[nodiscard]] const std::vector<TerritoryStationRow>& stations() const { return m_stations; }
    [[nodiscard]] const std::vector<LifestyleBuffRow>& lifestyle_buffs() const { return m_lifestyleBuffs; }
    [[nodiscard]] const std::vector<TownProjectTemplateRow>& mission_templates() const { return m_missionTemplates; }

    [[nodiscard]] const TerritorySettlementRow* find_settlement(std::uint32_t territoryId) const;
    [[nodiscard]] const TerritoryStationRow* find_station(std::string_view stationId) const;
    [[nodiscard]] const LifestyleBuffRow* find_buff(std::string_view buffId) const;
    [[nodiscard]] const TownProjectTemplateRow* find_template(std::string_view templateId) const;

private:
    void rebuild_indexes();

    bool m_loaded{false};
    std::string m_error;
    std::vector<TerritorySettlementRow> m_settlements;
    std::vector<TerritoryStationRow> m_stations;
    std::vector<LifestyleBuffRow> m_lifestyleBuffs;
    std::vector<TownProjectTemplateRow> m_missionTemplates;
    std::unordered_map<std::uint32_t, std::size_t> m_settlementById;
    std::unordered_map<std::string, std::size_t> m_stationById;
    std::unordered_map<std::string, std::size_t> m_buffById;
    std::unordered_map<std::string, std::size_t> m_templateById;
};

} // namespace soulwarden::backend::gamedata

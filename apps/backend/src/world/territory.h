#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include "gamedata/territory_data.h"
#include "state/store.h"
#include "world/entity.h"

namespace soulwarden::backend::world {

class World;

/** Phase 21F: eTerritoryUpgradeType values verified against client build 22469132. */
namespace territory_progression {
inline constexpr std::uint8_t kTypeFortress = 1;
inline constexpr std::uint8_t kTypeSettlement = 2;
inline constexpr std::uint8_t kTypeLifestyle = 3;
inline constexpr std::uint8_t kTypeWarPrep = 4;
inline constexpr std::uint8_t kTypeWeakenInvasion = 5;
inline constexpr std::uint8_t kTypeAlwaysAvailable = 6;
inline constexpr std::uint8_t kTypeEvent = 7;

inline constexpr std::uint32_t kStateActive = 0;

/** Settlement progression categories (eTerritoryProgressionCategory). */
inline constexpr std::uint32_t kCategoryNone = 0;
inline constexpr std::uint32_t kCategoryBlacksmithing = 1;
inline constexpr std::uint32_t kCategoryEngineering = 2;
inline constexpr std::uint32_t kCategoryOutfitting = 3;
inline constexpr std::uint32_t kCategoryCooking = 4;
inline constexpr std::uint32_t kCategoryAlchemy = 5;
inline constexpr std::uint32_t kCategoryCarpentry = 6;
inline constexpr std::uint32_t kCategoryMasonry = 7;
inline constexpr std::uint32_t kCategoryWeaving = 8;
inline constexpr std::uint32_t kCategoryTanning = 9;
inline constexpr std::uint32_t kCategorySmelting = 10;

inline constexpr std::uint8_t kMaxTerritoryLevel = 10;
inline constexpr const char* kMetadataKey = "territory_progression_v1";
} // namespace territory_progression

struct TerritoryActiveProjectView {
    std::string id;
    std::uint32_t crc{0};
    std::uint8_t progressionType{territory_progression::kTypeAlwaysAvailable};
    std::uint32_t currentProgress{0};
    std::uint32_t progressionNeeded{0};
    std::uint32_t category{0};
    std::string categoryName;
    std::uint32_t projectLevel{1};
};

struct TerritoryProgressionSnapshot {
    std::uint32_t territoryId{0};
    std::uint8_t level{0};
    std::uint64_t points{0};
    std::uint64_t nextLevelPoints{100};
    std::vector<LandClaimUpgrade> upgrades;
    std::vector<TerritoryActiveProjectView> activeProjects;
    std::vector<std::string> completedProjects;
};

enum class TerritoryError : std::uint8_t {
    none = 0,
    unknownSettlement,
    unknownStation,
    badStationTier,
    unknownBuff,
    unknownCharacter,
    missionNotFound,
    missionWrongState,
    missionNotReady,
    badDelta,
    badTerritoryLevel,
    storeFailed,
};

[[nodiscard]] const char* territory_error_text(TerritoryError error);

struct TerritoryOpResult {
    TerritoryError error{TerritoryError::none};
    std::uint32_t affectedCount{0};
    std::uint64_t xpAwarded{0};
    std::uint64_t standingAwarded{0};
    std::uint64_t coinAwarded{0};
    std::optional<state::TownProjectMissionRow> mission;

    [[nodiscard]] bool ok() const { return error == TerritoryError::none; }
};

/**
 * Phase 4C: Territory Planning (per-settlement crafting/refining station tiers),
 * 3-Day Lifestyle Buffs (72h duration, solo-friendly activation/renewal), and
 * Town Project Board missions with SoloTuning-scaled rewards persisted in SQLite (schema v25).
 */
class TerritorySystem {
public:
    TerritorySystem(World& world, state::Store& store, const gamedata::TerritoryData* data);

    [[nodiscard]] const gamedata::TerritoryData& catalog() const;

    /** Sets a settlement's crafting/refining station tier (2..5) and persists to settlement_stations. */
    TerritoryOpResult set_station_tier(std::uint32_t territoryId, std::string_view stationId, std::uint32_t tier);
    /** Returns the persisted tier for a settlement station, or its solo-friendly default (Tier 5). */
    [[nodiscard]] std::uint32_t station_tier(std::uint32_t territoryId, std::string_view stationId) const;

    /** Activates a 3-day Lifestyle Buff in one settlement or across all 13 settlements. */
    TerritoryOpResult activate_buff(std::uint32_t territoryId,
                                    std::string_view buffId,
                                    bool allSettlements = false,
                                    std::optional<std::uint64_t> nowEpoch = std::nullopt);

    /** Deactivates a Lifestyle Buff in one settlement or across all 13 settlements. */
    TerritoryOpResult deactivate_buff(std::uint32_t territoryId,
                                      std::string_view buffId,
                                      bool allSettlements = false);

    /**
     * Renews all currently active buffs by +3 days (259,200s).
     * When preset == "crafting_gs", activates/renews all 5 +5 GS crafting buffs.
     * When preset == "all", activates/renews all 12 Lifestyle Buffs.
     */
    TerritoryOpResult renew_all_buffs(std::uint32_t territoryId,
                                      std::string_view preset = "",
                                      bool allSettlements = false,
                                      std::optional<std::uint64_t> nowEpoch = std::nullopt);

    /** Returns non-expired active Lifestyle Buffs (optionally filtered by territoryId). */
    [[nodiscard]] std::vector<state::SettlementLifestyleBuffRow> active_buffs(
        std::optional<std::uint32_t> territoryId = std::nullopt,
        std::optional<std::uint64_t> nowEpoch = std::nullopt) const;

    /** Gameplay hook: returns active +5 GS crafting bonus for a buffId in a settlement (0 if inactive/expired). */
    [[nodiscard]] std::uint32_t active_crafting_gs_bonus(
        std::uint32_t territoryId,
        std::string_view buffId,
        std::optional<std::uint64_t> nowEpoch = std::nullopt) const;

    /** Refreshes available Town Project Board missions for a settlement (preserves active & completed rows). */
    TerritoryOpResult refresh_board(std::uint32_t territoryId, std::string_view characterId = "");

    /** Starts an available Town Project mission for a character. */
    TerritoryOpResult start_mission(const std::string& characterId, std::uint32_t territoryId, std::uint64_t missionId);

    /** Advances progress on an active Town Project mission (clamped at target_count). */
    TerritoryOpResult progress_mission(const std::string& characterId, std::uint64_t missionId, std::uint32_t delta = 1);

    /** Completes a ready Town Project mission and awards SoloTuning-scaled XP, Territory Standing, and Coin. */
    TerritoryOpResult complete_mission(const std::string& characterId, std::uint64_t missionId);

    /** Phase 21F: returns the persisted territory level (0..10) for a territory. */
    [[nodiscard]] std::uint8_t territory_level(std::uint32_t territoryId) const;
    /** Phase 21F: returns the persisted territory progression points for a territory. */
    [[nodiscard]] std::uint64_t territory_points(std::uint32_t territoryId) const;
    /** Phase 21F: admin route / test helper to set a territory's level (0..10) and sync world state. */
    TerritoryOpResult set_territory_level(std::uint32_t territoryId, std::uint8_t level);
    /** Phase 21F: records town mission or project contribution points, unlocking upgrades/buffs and syncing 3086/1746. */
    TerritoryOpResult contribute_project(std::uint32_t territoryId, std::uint32_t missionProjectCrc, std::uint32_t points);
    /** Phase 21F: active project CRCs for a territory (used by Missions::town_projects). */
    [[nodiscard]] std::vector<std::uint32_t> active_project_crcs(std::uint32_t territoryId) const;
    /** Phase 21F: typed active projects for LandClaimManager (type 3086, field 15). */
    [[nodiscard]] std::vector<LandClaimProject> claim_projects(std::uint32_t territoryId) const;
    /** Phase 21F: typed active projects with live progress for TerritoryInterface (type 1746, group 1 field 0). */
    [[nodiscard]] std::vector<BoardProjectEntry> board_projects(std::uint32_t territoryId) const;
    /** Phase 21F: completed settlement category upgrades for LandClaimManager (type 3086, field 15). */
    [[nodiscard]] std::vector<LandClaimUpgrade> territory_upgrades(std::uint32_t territoryId) const;
    /** Phase 21F: full progression snapshot for a single territory. */
    [[nodiscard]] TerritoryProgressionSnapshot progression_snapshot(std::uint32_t territoryId) const;
    /** Phase 21F: pushes current level, upgrades, and active projects to world_entity landClaims (3086) and spawned town boards (1746). */
    void sync_world_territory_state(std::uint32_t territoryId);

    /** Clean JSON snapshot for GET /admin/v1/territory and SoulwardenLauncher.exe. */
    [[nodiscard]] nlohmann::json snapshot_json(std::optional<std::uint32_t> territoryId = std::nullopt,
                                               std::optional<std::string_view> characterId = std::nullopt,
                                               std::optional<std::uint64_t> nowEpoch = std::nullopt) const;

private:
    [[nodiscard]] static std::uint64_t current_epoch_seconds();
    [[nodiscard]] bool character_exists(const std::string& characterId) const;
    [[nodiscard]] std::uint64_t current_coin(const std::string& characterId) const;

    World& m_world;
    state::Store& m_store;
    const gamedata::TerritoryData* m_data{nullptr};
};

} // namespace soulwarden::backend::world

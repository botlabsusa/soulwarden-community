#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include "gamedata/territory_data.h"
#include "state/store.h"

namespace soulwarden::backend::world {

class World;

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

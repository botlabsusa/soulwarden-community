#pragma once

#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include "state/store.h"
#include "world/entity.h"

namespace soulwarden::backend::world {

class World;

enum class BreachTier : std::uint8_t {
    minor = 1,
    major = 2,
};

enum class BreachState : std::uint8_t {
    active = 1,
    completed = 2,
    expired = 3,
};

struct BreachSite {
    std::uint16_t territoryId{0};
    std::string territoryName;
    std::uint32_t level{25};
    BreachTier defaultTier{BreachTier::minor};
    state::WorldPosition position{};
};

struct ActiveBreach {
    std::uint64_t id{0};
    std::uint16_t territoryId{0};
    std::string territoryName;
    BreachTier tier{BreachTier::minor};
    std::uint32_t level{25};
    state::WorldPosition position{};
    BreachState state{BreachState::active};
    std::uint32_t wave{1};
    std::uint32_t maxWaves{2};
    std::vector<EntityId> spawnedEntities;
    std::set<std::string> participants;
    WorldClock::time_point startedAt{};
    WorldClock::time_point expiresAt{};
};

struct BreachRewardSummary {
    std::uint64_t xpAwarded{0};
    std::uint64_t coinAwarded{0};
    std::uint64_t azothAwarded{0};
    std::uint64_t standingAwarded{0};
    std::uint32_t itemsGranted{0};
    std::string lootTable;
};

/**
 * Phase 21J: Server-scheduled, solo-scaled Corrupted Breaches (open-world portals + Myrkgard Darkness reward/scaling bridge).
 * Replicates per-territory darkness threat & cycle timestamps to LandClaimManagerComponentReplicatedState (type 3086, fields 6 & 7).
 */
class BreachManager {
public:
    explicit BreachManager(World& world);

    void tick();

    /** Called by Creatures::hurt when any creature dies; advances breach waves and closes the breach on final wave clear. */
    void creature_died(const Entity& creature);

    /** Applies SoloTuning breachEnemyHpMultiplier to a newly spawned breach or Myrkgard Darkness creature. */
    void apply_breach_scaling(Entity& creature, std::uint64_t breachId = 0);

    /** Spawns an open-world Corrupted Breach immediately (optional territoryId=0 picks next rotation site). */
    std::optional<std::uint64_t> spawn_breach(std::uint16_t territoryId = 0, std::optional<BreachTier> tierOverride = std::nullopt);

    /** Forces a schedule rotation now (expires stale breaches and fills up to breachMaxActive). */
    std::size_t rotate_now();

    /** Despawns all active open-world breaches and clears LandClaimManager darkness thresholds. */
    std::size_t clear_all();

    /** Grants normal Darkness breach rewards (native loot table + XP + Coin + Azoth + Standing + Darkness_Any_GlobalSuccess). */
    BreachRewardSummary award_breach_rewards(const std::string& characterId, BreachTier tier, std::uint32_t level,
                                             std::uint16_t territoryId, bool emitQuestEvent = true);

    /** Syncs active breach threat & next cycle timestamp to world_entity LandClaimManager (type 3086, fields 6 & 7). */
    void sync_land_claims();

    [[nodiscard]] const std::vector<BreachSite>& sites() const { return m_sites; }
    [[nodiscard]] const std::vector<ActiveBreach>& active() const { return m_active; }
    [[nodiscard]] const ActiveBreach* find(std::uint64_t breachId) const;
    [[nodiscard]] std::uint64_t total_spawned() const { return m_totalSpawned; }
    [[nodiscard]] std::uint64_t total_closed() const { return m_totalClosed; }
    [[nodiscard]] std::uint64_t total_expired() const { return m_totalExpired; }
    [[nodiscard]] WorldClock::time_point next_cycle_at() const { return m_nextCycleAt; }

    [[nodiscard]] nlohmann::json snapshot_json() const;

    /** Maps breach tier + level to the native loot-tables.json Darkness event reward table name. */
    [[nodiscard]] static const char* reward_table_name(BreachTier tier, std::uint32_t level);

private:
    std::size_t spawn_wave(ActiveBreach& breach);
    void despawn_entities(ActiveBreach& breach);
    void close_breach(ActiveBreach& breach);
    std::string pick_breach_kind(bool boss) const;
    std::size_t pick_site_index(std::uint16_t territoryId) const;

    World& m_world;
    std::vector<BreachSite> m_sites;
    std::vector<ActiveBreach> m_active;
    std::uint64_t m_nextId{1};
    std::size_t m_rotationCursor{0};
    bool m_scheduleInitialized{false};
    WorldClock::time_point m_nextCycleAt{};
    std::uint64_t m_totalSpawned{0};
    std::uint64_t m_totalClosed{0};
    std::uint64_t m_totalExpired{0};
};

} // namespace soulwarden::backend::world

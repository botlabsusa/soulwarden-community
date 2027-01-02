#pragma once

#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "state/store.h"
#include "world/entity.h"

namespace soulwarden::backend::world {

class World;

enum class InvasionState : std::uint8_t {
    active = 1,
    won = 2,
    expired = 3,
    stopped = 4,
};

struct InvasionSite {
    std::uint16_t territoryId{0};
    std::string territoryName;
    std::uint32_t level{25};
    state::WorldPosition position{};
};

struct ActiveInvasion {
    std::uint64_t id{0};
    std::uint16_t territoryId{0};
    std::string territoryName;
    std::uint32_t level{25};
    state::WorldPosition position{};
    InvasionState state{InvasionState::active};
    std::uint32_t wave{1};
    std::uint32_t maxWaves{4};
    std::uint32_t wavesCleared{0};
    std::vector<EntityId> spawnedEntities;
    std::set<std::string> participants;
    WorldClock::time_point startedAt{};
    WorldClock::time_point expiresAt{};
};

struct InvasionRewardSummary {
    std::uint32_t tier{0};
    std::uint64_t xpAwarded{0};
    std::uint64_t coinAwarded{0};
    std::uint64_t azothAwarded{0};
    std::uint64_t standingAwarded{0};
    std::uint32_t itemsGranted{0};
    std::string lootTable;
};

/**
 * Phase 21J Part B: Opt-in, server-scheduled, solo-scaled Settlement Defense Invasions.
 * Strictly opt-in: nothing runs or affects players who have not opted in.
 * Uses native loot-tables.json Invasion1Event..Invasion4Event reward roots and verified creature entities.
 */
class InvasionManager {
public:
    explicit InvasionManager(World& world);

    void tick();

    /** Called by Creatures::hurt when any creature dies; advances invasion waves and completes the defense on final wave clear. */
    void creature_died(const Entity& creature);

    /** Applies SoloTuning invasionEnemyHpMultiplier to a newly spawned invasion creature. */
    void apply_invasion_scaling(Entity& creature, std::uint64_t invasionId);

    /** Opts a character in or out of scheduled settlement invasions. */
    bool opt_in(const std::string& characterId);
    bool opt_out(const std::string& characterId);
    [[nodiscard]] bool is_opted_in(const std::string& characterId) const;
    [[nodiscard]] const std::set<std::string>& opted_in() const { return m_optedIn; }

    /** Starts an invasion at the specified territory (0 = next rotation site). Returns active invasion id or nullopt. */
    std::optional<std::uint64_t> start_invasion(std::uint16_t territoryId = 0);

    /** Stops and despawns any active invasion cleanly. */
    bool stop_invasion();

    /** Grants native Invasion1Event..Invasion4Event rewards (loot table + XP + Coin + Azoth + Territory Standing). */
    InvasionRewardSummary award_invasion_rewards(const std::string& characterId, std::uint32_t tier, std::uint32_t level,
                                                 std::uint16_t territoryId);

    [[nodiscard]] const std::vector<InvasionSite>& sites() const { return m_sites; }
    [[nodiscard]] const std::optional<ActiveInvasion>& active() const { return m_active; }
    [[nodiscard]] std::uint64_t total_started() const { return m_totalStarted; }
    [[nodiscard]] std::uint64_t total_won() const { return m_totalWon; }
    [[nodiscard]] std::uint64_t total_expired() const { return m_totalExpired; }

    [[nodiscard]] nlohmann::json snapshot_json() const;

    /** Phase 21R: syncs active invasion state (kind 2) to world_entity WarData (type 1739, slot 5), respecting invasionsEnabled. */
    void sync_war_data();

    /** Maps reward tier (1..4) to native loot-tables.json Invasion event table name. */
    [[nodiscard]] static const char* reward_table_name(std::uint32_t tier);

private:
    std::size_t spawn_wave(ActiveInvasion& inv);
    void despawn_entities(ActiveInvasion& inv);
    void finish_invasion(bool won);
    std::string pick_invader_kind(bool boss) const;
    std::size_t pick_site_index(std::uint16_t territoryId) const;
    bool has_online_opted_in_player() const;

    World& m_world;
    std::vector<InvasionSite> m_sites;
    std::optional<ActiveInvasion> m_active;
    std::set<std::string> m_optedIn;
    std::uint64_t m_nextId{1};
    std::size_t m_rotationCursor{0};
    bool m_scheduleInitialized{false};
    WorldClock::time_point m_nextCycleAt{};
    std::uint64_t m_totalStarted{0};
    std::uint64_t m_totalWon{0};
    std::uint64_t m_totalExpired{0};
};

} // namespace soulwarden::backend::world

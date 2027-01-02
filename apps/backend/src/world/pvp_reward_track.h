#pragma once

#include <cstdint>
#include <string>

#include "world/entity.h"

namespace soulwarden::backend::world {

class World;

/**
 * Phase 21S: PvP Reward Track live replication (slot 34, type 4913) is OFF pending extraction
 * of the original PvP Reward Track reward-pool and Azoth Salt cost datasheets from client archives.
 * While false, slot 34 / type 4913 is not registered in player_codecs() and no live behavior changes.
 */
inline constexpr bool kEnablePvpRewardTrackReplication = false;

/** Phase 21S: PvP Reward Track constants (no real-money purchases; earned strictly from PvP XP & Azoth Salt). */
inline constexpr std::uint64_t kPvpTrackXpPerCheckpoint = 3333ULL;
inline constexpr std::uint64_t kPvpTrackXpPerRank = 10000ULL;
inline constexpr std::uint8_t kPvpTrackCheckpoints = 3U;
inline constexpr std::uint8_t kPvpTrackChoicesPerCheckpoint = 3U;
inline constexpr std::uint16_t kPvpTrackMaxRank = 200U;

struct PvpRewardClaimResult {
    bool ok{false};
    std::string error;
    std::string itemId;
    std::uint32_t azothSaltSpent{0};
    std::uint8_t checkpoint{0};
};

struct PvpRewardResetResult {
    bool ok{false};
    std::string error;
    std::uint16_t newRank{0};
};

/** @return Number of checkpoints (0..3) unlocked on the entity's current track rank from earned PvP XP. */
[[nodiscard]] std::uint8_t pvp_track_unlocked_checkpoints(const Entity& entity);

/**
 * Synchronizes Entity::pvpRewardTrack from Entity::faction.pvpXp and rolls deterministic rewards
 * from the item catalog for the current track rank. Never auto-resets or wipes earned rewards.
 */
void sync_pvp_reward_track(World& world, Entity& entity);

/**
 * Handles C->S 4932 (RewardTrackComponentServerFacet_RequestPurchaseReward):
 * claims a rolled reward at an unlocked checkpoint (0..2) and choice (0..2) using earned Azoth Salt
 * (never premium currency). entryId may be 0 or must match the rolled entryId.
 */
[[nodiscard]] PvpRewardClaimResult claim_pvp_track_reward(World& world, Entity& entity,
                                                          std::uint8_t checkpoint,
                                                          std::uint32_t choiceIndex,
                                                          std::uint32_t entryId);

/**
 * Handles C->S 4910 (RewardTrackComponentServerFacet_RequestResetRewardTrack):
 * advances the track rank ONLY on explicit player request once checkpoint 3 is reached, and rolls fresh rewards.
 */
[[nodiscard]] PvpRewardResetResult reset_pvp_reward_track(World& world, Entity& entity);

} // namespace soulwarden::backend::world

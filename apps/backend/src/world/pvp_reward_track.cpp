#include "world/pvp_reward_track.h"

#include <algorithm>
#include <array>
#include <cstddef>

#include "core/logging/log.h"
#include "gamedata/item_catalog.h"
#include "world/inventory.h"
#include "world/world.h"

namespace soulwarden::backend::world {
namespace {

// Original per-reward Azoth Salt costs are not in the extracted gamedata; default to 0 until extracted.
constexpr std::array<std::uint32_t, kPvpTrackCheckpoints> kCheckpointSaltCost = {0U, 0U, 0U};

constexpr std::array<const char*, 9> kPreferredPvpItems = {
    "PotionHealthT5",
    "PotionManaT5",
    "PotionRegenT5",
    "GypsumOrb",
    "DarkMatter",
    "ChromaticSeal",
    "AzothVialT1",
    "RepairKitT5",
    "HoningStoneT5",
};

std::uint64_t fnv1a_64(std::string_view text, std::uint64_t seed = 14695981039346656037ULL) {
    std::uint64_t h = seed;
    for (unsigned char c : text) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    return h;
}

ItemInstance make_preview_item(const gamedata::ItemCatalog* catalog, std::string_view itemId,
                               std::uint32_t entryId, std::uint16_t gearScore) {
    ItemInstance item;
    item.quantity = 1;
    item.gearScore = gearScore;
    item.durability = 500;
    item.maxDurability = 500;
    item.instance[0] = static_cast<std::uint8_t>((entryId >> 24) & 0xFFU);
    item.instance[1] = static_cast<std::uint8_t>((entryId >> 16) & 0xFFU);
    item.instance[2] = static_cast<std::uint8_t>((entryId >> 8) & 0xFFU);
    item.instance[3] = static_cast<std::uint8_t>(entryId & 0xFFU);
    item.instance[15] = 0x50U; // 'P' marker for PvP track preview
    if (catalog != nullptr) {
        if (const auto* row = catalog->find(itemId)) {
            item.index = row->index;
            item.itemId = row->id;
            if (row->durability > 0) {
                item.durability = row->durability;
                item.maxDurability = row->durability;
            }
        }
    }
    if (item.index == 0) {
        item.index = 1 + (entryId % 100U);
        item.itemId = std::string(itemId);
    }
    return item;
}

void roll_rewards_for_rank(const World& world, Entity& entity, std::uint16_t rank) {
    const gamedata::ItemCatalog* catalog = world.options().itemCatalog;
    std::vector<std::string> pool;
    pool.reserve(kPreferredPvpItems.size());
    if (catalog != nullptr) {
        for (const char* name : kPreferredPvpItems) {
            if (const auto* row = catalog->find(name)) {
                pool.push_back(row->id);
            }
        }
    }
    if (pool.empty()) {
        for (const char* name : kPreferredPvpItems) {
            pool.emplace_back(name);
        }
    }

    const std::uint64_t baseSeed = fnv1a_64(entity.characterId) ^ (static_cast<std::uint64_t>(rank) * 0x9E3779B97F4A7C15ULL);
    entity.pvpRewardTrack.rolledRewards.clear();
    entity.pvpRewardTrack.rolledRewards.reserve(static_cast<std::size_t>(kPvpTrackCheckpoints) * kPvpTrackChoicesPerCheckpoint);

    for (std::uint8_t cp = 0; cp < kPvpTrackCheckpoints; ++cp) {
        for (std::uint8_t choice = 0; choice < kPvpTrackChoicesPerCheckpoint; ++choice) {
            const std::uint32_t slot = static_cast<std::uint32_t>(cp * kPvpTrackChoicesPerCheckpoint + choice);
            const std::size_t pick = static_cast<std::size_t>((baseSeed + slot * 7ULL + cp * 3ULL) % pool.size());
            const std::string& chosenId = pool[pick];
            const std::uint16_t gs = static_cast<std::uint16_t>(std::min<std::uint32_t>(725U, 625U + rank * 5U + cp * 10U));

            Entity::PvpRolledReward reward;
            reward.entryId = static_cast<std::uint32_t>(rank) * 16U + slot + 1U;
            reward.azothSaltCost = kCheckpointSaltCost[cp];
            reward.itemId = chosenId;
            reward.item = make_preview_item(catalog, chosenId, reward.entryId, gs);
            reward.stage = cp;
            reward.rewardType = 1U; // PvpRewardType::Item
            entity.pvpRewardTrack.rolledRewards.push_back(std::move(reward));
        }
    }
    entity.pvpRewardTrack.rolledForRank = rank;
}

} // namespace

std::uint8_t pvp_track_unlocked_checkpoints(const Entity& entity) {
    const std::uint64_t rankBaseXp = static_cast<std::uint64_t>(entity.pvpRewardTrack.pvpXpRank) * kPvpTrackXpPerRank;
    if (entity.faction.pvpXp < rankBaseXp) {
        return 0U;
    }
    const std::uint64_t progress = entity.faction.pvpXp - rankBaseXp;
    if (progress >= kPvpTrackXpPerRank) {
        return kPvpTrackCheckpoints;
    }
    return static_cast<std::uint8_t>(std::min<std::uint64_t>(kPvpTrackCheckpoints, progress / kPvpTrackXpPerCheckpoint));
}

void sync_pvp_reward_track(World& world, Entity& entity) {
    if (entity.kind != EntityKind::player) {
        return;
    }
    bool dirty = !entity.pvpRewardTrack.synced;
    if (entity.pvpRewardTrack.rolledForRank != entity.pvpRewardTrack.pvpXpRank
        || entity.pvpRewardTrack.rolledRewards.empty()) {
        roll_rewards_for_rank(world, entity, entity.pvpRewardTrack.pvpXpRank);
        dirty = true;
    }
    entity.pvpRewardTrack.synced = true;
    if (dirty && kEnablePvpRewardTrackReplication) {
        world.touch(entity.id, ComponentKey::pvpRewardTrack);
    }
}

PvpRewardClaimResult claim_pvp_track_reward(World& world, Entity& entity,
                                            std::uint8_t checkpoint,
                                            std::uint32_t choiceIndex,
                                            std::uint32_t entryId) {
    PvpRewardClaimResult result;
    result.checkpoint = checkpoint;
    if (entity.kind != EntityKind::player) {
        result.error = "not a player entity";
        return result;
    }
    sync_pvp_reward_track(world, entity);
    if (checkpoint >= kPvpTrackCheckpoints || choiceIndex >= kPvpTrackChoicesPerCheckpoint) {
        result.error = "invalid checkpoint or choice index";
        return result;
    }
    const auto slot = static_cast<std::uint8_t>(checkpoint * kPvpTrackChoicesPerCheckpoint + choiceIndex);
    if (slot >= entity.pvpRewardTrack.rolledRewards.size()) {
        result.error = "invalid reward slot";
        return result;
    }
    const Entity::PvpRolledReward& reward = entity.pvpRewardTrack.rolledRewards[slot];
    if (entryId != 0U && entryId != reward.entryId) {
        result.error = "reward entry id does not match";
        return result;
    }
    if (checkpoint >= pvp_track_unlocked_checkpoints(entity)) {
        result.error = "checkpoint not yet unlocked by earned PvP XP";
        return result;
    }
    for (std::uint8_t sel : entity.pvpRewardTrack.selectedRewards) {
        if ((sel / kPvpTrackChoicesPerCheckpoint) == checkpoint) {
            result.error = "checkpoint reward already claimed";
            return result;
        }
    }
    if (entity.faction.azothSalt < reward.azothSaltCost) {
        result.error = "insufficient Azoth Salt";
        return result;
    }
    if (world.options().itemCatalog != nullptr) {
        if (world.options().itemCatalog->find(reward.itemId) == nullptr) {
            result.error = "reward item is not in the catalog";
            return result;
        }
        const ItemResult given = world.inventory().give(entity.characterId, reward.itemId, 1U);
        if (!given.ok()) {
            result.error = "bag full or unable to grant reward item";
            return result;
        }
    }
    entity.faction.azothSalt -= reward.azothSaltCost;
    entity.pvpRewardTrack.selectedRewards.push_back(slot);
    if (kEnablePvpRewardTrackReplication) {
        world.touch(entity.id, ComponentKey::pvpRewardTrack);
    }
    result.ok = true;
    result.itemId = reward.itemId;
    result.azothSaltSpent = reward.azothSaltCost;
    log::write("pvp-track: character %s claimed rank %u cp %u slot %u (%s, salt=%u)",
               entity.characterId.c_str(), static_cast<unsigned>(entity.pvpRewardTrack.pvpXpRank),
               static_cast<unsigned>(checkpoint), static_cast<unsigned>(slot), reward.itemId.c_str(),
               reward.azothSaltCost);
    return result;
}

PvpRewardResetResult reset_pvp_reward_track(World& world, Entity& entity) {
    PvpRewardResetResult result;
    result.newRank = entity.pvpRewardTrack.pvpXpRank;
    if (entity.kind != EntityKind::player) {
        result.error = "not a player entity";
        return result;
    }
    sync_pvp_reward_track(world, entity);
    if (pvp_track_unlocked_checkpoints(entity) < kPvpTrackCheckpoints) {
        result.error = "track not yet complete (checkpoint 3 not reached)";
        return result;
    }
    if (entity.pvpRewardTrack.pvpXpRank >= kPvpTrackMaxRank) {
        result.error = "maximum track rank reached";
        return result;
    }
    ++entity.pvpRewardTrack.pvpXpRank;
    entity.pvpRewardTrack.selectedRewards.clear();
    roll_rewards_for_rank(world, entity, entity.pvpRewardTrack.pvpXpRank);
    if (kEnablePvpRewardTrackReplication) {
        world.touch(entity.id, ComponentKey::pvpRewardTrack);
    }
    result.ok = true;
    result.newRank = entity.pvpRewardTrack.pvpXpRank;
    return result;
}

} // namespace soulwarden::backend::world

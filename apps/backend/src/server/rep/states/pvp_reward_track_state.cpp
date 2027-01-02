#include "server/rep/replication.h"
#include "server/rep/states/state_codecs.h"

// Phase 21S: RewardTrackComponentReplicatedState (slot 34, type 4913).
// Verified against NewWorld.exe build 22469132:
//   - Type UUID {CCEA2E6C-2C3E-4A7F-97A7-C5CB86167960}, ctor 0x3736D00, marshaler vtable 0x82173F0
//   - 3 groups, chained field mask:
//     Group 0: empty
//     Group 1, Field 0: m_pvpXpRank (reader 0x2A42E10): u16 BE
//     Group 2, Field 0: m_rolledRewards (slot[15] 0x3779890 -> 0x3727F40 -> element 0x3777D40):
//                       full vector (changes=0, hasVersion=1, version:size64, count:size) of:
//                         u32 BE entryId + u32 BE azothSaltCost + ItemInstance (0x5CE8C40) + u8 rewardType
//     Group 2, Field 1: m_selectedRewards (slot[15] 0x279E550):
//                       full vector (changes=0, hasVersion=1, version:size64, count:size) of u8
//     Group 2, Field 2: m_debugTrackExcludedTags (omitted)

namespace soulwarden::backend::server::rep {
namespace {

constexpr unsigned kGroups = 3;
constexpr std::uint32_t kNoSlot = 501;

} // namespace

hub::Bytes encode_pvp_reward_track_state(const world::Entity& entity, View view, const world::WorldClock&) {
    if (view != View::owner || entity.kind != world::EntityKind::player) {
        return {};
    }
    const auto found = entity.changed.find(world::ComponentKey::pvpRewardTrack);
    const std::uint64_t version = (found != entity.changed.end() && found->second != 0) ? found->second : 1ULL;

    StateWriter state(kGroups);

    // Group 1, Field 0: m_pvpXpRank (u16 BE).
    state.field(1, 0).u16(entity.pvpRewardTrack.pvpXpRank);

    // Group 2, Field 0: m_rolledRewards (full vector of 0x3777D40 elements).
    {
        hub::Writer& out = state.field(2, 0);
        out.size(0); // full snapshot
        out.u8(1);   // hasVersion = 1
        out.size64(version);
        out.size(static_cast<std::uint32_t>(entity.pvpRewardTrack.rolledRewards.size()));
        for (const world::Entity::PvpRolledReward& reward : entity.pvpRewardTrack.rolledRewards) {
            out.u32(reward.entryId);
            out.u32(reward.azothSaltCost);
            out.raw(encode_item(&reward.item, kNoSlot, world::sync::kLoad));
            out.u8(reward.rewardType);
        }
    }

    // Group 2, Field 1: m_selectedRewards (full vector of u8).
    {
        hub::Writer& out = state.field(2, 1);
        out.size(0); // full snapshot
        out.u8(1);   // hasVersion = 1
        out.size64(version);
        out.size(static_cast<std::uint32_t>(entity.pvpRewardTrack.selectedRewards.size()));
        for (std::uint8_t idx : entity.pvpRewardTrack.selectedRewards) {
            out.u8(idx);
        }
    }

    return state.finish();
}

} // namespace soulwarden::backend::server::rep

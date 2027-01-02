#include <algorithm>
#include <array>

#include "server/rep/group_messages.h"
#include "server/rep/replication.h"
#include "server/rep/states/state_codecs.h"

// Javelin::GroupDataComponentReplicatedState (Phase 21D client wiring; native-specs/phase21de-client-formats.md).
// Type index 942 (e524dc7d-3e3e-4580-9171-42bfeeb785fa), constructor 0x33d8bf0, unmarshal 0x33c6bd0 -> 0x6160ae0.
// Slice: slices/groups/groupgde.dynamicslice (AssetId B442442B49EE524E8C5FCCE5550EDDAD, subId 2), slot kGroupDataSlot.
//
// Six groups (Group 0 + per-member Groups 1..5 for i = 0..4):
//   Group 0:
//     (0, 2 + 5*i + 0) groupMemberRole[i]             u8 (0x279e210 -> 0x87a190)
//     (0, 2 + 5*i + 1) groupMemberMatchmakingRole[i]  u8
//     (0, 2 + 5*i + 2) groupMemberHealth[i]           u8 (0..100%)
//     (0, 2 + 5*i + 3) groupMemberMana[i]             u8 (0..100%)
//     (0, 2 + 5*i + 4) groupMemberFlags[i]            2 raw bytes (0x33f5310 -> 0x878610 len=2)
//     (0, 27)          groupLeaderPingData           ReplicatedLeaderPingData (0x33f5170 -> 0x5ce79f0)
//     (0, 33 + i)      groupMemberBaseData[i]         0x33f5120
//     (0, 38)          groupId                        16 raw UUID bytes (0x33F5360 -> 0x878610 len=16)
//   Group i + 1 (i = 0..4):
//     (i + 1, 3)       groupMemberFaction[i]          u8
//     (i + 1, 4)       groupMemberLevel[i]            u8
//     (i + 1, 6)       groupMemberPingData[i]        ReplicatedPingData (0x33f51c0 -> 0x5ce7aa0)
//     (i + 1, 7)       groupMemberPingTargetPosition[i] u64 target + u8 count (0x33f5210 -> 0x5ce7bb0)

namespace soulwarden::backend::server::rep {
namespace {

constexpr unsigned kGroupDataGroups = 6;
constexpr std::size_t kMaxGroupSlots = 5;
constexpr std::uint8_t kUuidRefFlags = 0x05; // bit 0 present + bit 2 dashed lowercase (0x87aab0)

/** Client reader 0x33F5360 (0x878610, r8d = 0x10): groupId is 16 raw UUID bytes, zero when there is no group. */
std::array<std::uint8_t, 16> group_uuid_bytes(const std::string& dashed) {
    std::array<std::uint8_t, 16> out{};
    std::size_t nibbles = 0;
    int high = 0;
    const auto nibble = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
        if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
        return -1;
    };
    for (const char c : dashed) {
        if (c == '-') continue;
        const int v = nibble(c);
        if (v < 0 || nibbles >= 32) return {};
        if ((nibbles & 1U) == 0U) high = v;
        else out[nibbles / 2] = static_cast<std::uint8_t>((high << 4) | v);
        ++nibbles;
    }
    if (nibbles != 32) return {};
    return out;
}

void write_member_base_data(hub::Writer& w, const world::GroupDataMemberSnapshot* member, std::uint8_t slotIndex) {
    if (member != nullptr) {
        // 0x5ce6b10: PlayerId (0x87aab0) + name string (0x87a3d0)
        w.u8(kUuidRefFlags);
        w.raw(member->characterUuid);
        w.string(member->name);
    } else {
        // Empty slot: absent UUID (flags 0) + empty name
        w.u8(0x00);
        w.string("");
    }
    // The rest of groupMemberBaseData is the nested reader 0x5b55420 called by 0x5ce6b10:
    // 7 * u8 (0x87a190) + u16 (0x87a1c0) = 9 bytes. isLeader and the slot go in the first two bytes.
    std::uint8_t tail[9] = {};
    tail[0] = member != nullptr && member->isLeader ? 1U : 0U;
    tail[1] = member != nullptr ? slotIndex : 0U;
    w.raw(tail);
}

} // namespace

hub::Bytes encode_group_data_state(const world::Entity& entity, View, const world::WorldClock&) {
    if (entity.kind != world::EntityKind::object || !entity.object.groupEntity) {
        return {};
    }
    StateWriter state(kGroupDataGroups);
    const std::size_t count = std::min<std::size_t>(entity.object.groupMembers.size(), kMaxGroupSlots);
    for (std::size_t i = 0; i < kMaxGroupSlots; ++i) {
        const world::GroupDataMemberSnapshot* m = i < count ? &entity.object.groupMembers[i] : nullptr;
        const unsigned base = 2U + static_cast<unsigned>(i) * 5U;
        state.field(0, base + 0U).u8(m != nullptr ? m->role : 0U);
        state.field(0, base + 1U).u8(0U);
        state.field(0, base + 2U).u8(m != nullptr ? m->healthPct : 0U);
        state.field(0, base + 3U).u8(m != nullptr ? m->manaPct : 0U);
        const std::uint8_t flags[2] = {static_cast<std::uint8_t>(m != nullptr && m->online ? 1U : 0U), 0U};
        state.field(0, base + 4U).raw(flags);

        hub::Writer baseWriter;
        write_member_base_data(baseWriter, m, static_cast<std::uint8_t>(i));
        state.field(0, 33U + static_cast<unsigned>(i)).raw(baseWriter.data());

        const unsigned memberGroup = static_cast<unsigned>(i) + 1U;
        state.field(memberGroup, 3U).u8(m != nullptr ? m->faction : 0U);
        state.field(memberGroup, 4U).u8(m != nullptr ? m->level : 0U);
        if (m != nullptr && m->ping) {
            state.field(memberGroup, 6U).raw(write_ping_data(*m->ping));
        }
        if (m != nullptr && m->targetPing) {
            state.field(memberGroup, 7U).raw(write_target_ping_data(*m->targetPing));
        }
    }
    if (entity.object.groupLeaderPing) {
        state.field(0, 27U).raw(write_leader_ping_data(*entity.object.groupLeaderPing));
    }
    state.field(0, 38U).raw(group_uuid_bytes(entity.object.groupDataIdText));
    return state.finish();
}

} // namespace soulwarden::backend::server::rep

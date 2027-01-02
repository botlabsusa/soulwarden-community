#include <array>

#include "server/rep/replication.h"
#include "server/rep/states/state_codecs.h"

// Javelin::GroupsComponentReplicatedState (Phase 21D client wiring; native-specs/phase21de-client-formats.md).
// Type index 1994 (ce526687-ca4b-4647-a599-ec026fdc0c6d), constructor 0x342f250, unmarshal 0x3413870 -> 0x6160ae0.
// Player slice component slot 51 (GroupsComponent on Social child of slices/player.dynamicslice).
//
// Two groups:
//   Group 0:
//     (0, 0) groupId        16 raw UUID bytes (0x33F5360 -> 0x878610 len=16), zero when solo
//     (0, 1) raidId         u64 (0x3464830 -> 0x17B1630 -> 0x87AD90)
//     (0, 2) opposingRaidId u64 (0x3464830 -> 0x17B1630 -> 0x87AD90)
//   Group 1 (owner-only):
//     (1, 5) inboundGroupInvites   replicated map full snapshot (unmarshal 0x3463cb0)
//     (1, 6) outboundGroupInvites  replicated map full snapshot (unmarshal 0x3463cb0)

namespace soulwarden::backend::server::rep {
namespace {

constexpr unsigned kGroupsComponentGroups = 2;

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

hub::Bytes encode_invite_map(const std::vector<world::GroupInviteView>& invites) {
    hub::Writer writer;
    writer.size(0);  // 0 journal changes -> full snapshot (0x3463d31)
    writer.u8(0x01); // revision stamp present (0x61ACCA0)
    writer.u8(0x01); // revision = 1
    const std::size_t count = invites.size() > 255 ? 255 : invites.size();
    writer.u8(static_cast<std::uint8_t>(count)); // entry count (0x3463dd5 -> 0x87a190)
    for (std::size_t i = 0; i < count; ++i) {
        const auto& inv = invites[i];
        writer.raw(inv.inviteUuid);        // 16-byte key UUID (0x3463e31)
        writer.u8(0x00);                   // entry version has=0 (0x3463e5e)
        writer.raw(inv.otherCharacterUuid); // GroupInvite field 0: 16-byte UUID (0x5ce69a4)
        writer.raw(inv.groupUuid);         // GroupInvite field 1: 16-byte UUID (0x5ce69d4)
    }
    return writer.data();
}

} // namespace

hub::Bytes encode_groups_state(const world::Entity& entity, View view, const world::WorldClock&) {
    if (view != View::owner) {
        return {};
    }
    StateWriter state(kGroupsComponentGroups);
    state.field(0, 0).raw(group_uuid_bytes(entity.groupUuidText));
    state.field(0, 1).u64(0);
    state.field(0, 2).u64(0);
    const hub::Bytes inbound = encode_invite_map(entity.inboundGroupInvites);
    const hub::Bytes outbound = encode_invite_map(entity.outboundGroupInvites);
    state.field(1, 5).raw(inbound);
    state.field(1, 6).raw(outbound);
    return state.finish();
}

} // namespace soulwarden::backend::server::rep

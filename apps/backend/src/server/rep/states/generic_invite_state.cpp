#include "server/rep/replication.h"
#include "server/rep/states/state_codecs.h"

// Javelin::PlayerGenericInviteReplicatedState (type 3408, UUID a02118e0-94ab-4945-b421-1fabfb0c4806),
// player slice component slot 58 (client 22469132 ctor 0x33a8a60 / unmarshal 0x3385110 -> 0x6160ae0).
// Two groups:
//   Group 0:
//     (0, 0) m_inviteId           : 16 raw UUID bytes (0x33c0fd0 -> 0x878610 r8d=0x10)
//   Group 1 (owner-only):
//     (1, 0) m_activityCrc        : u32
//     (1, 1) m_forwardType        : u8
//     (1, 2) m_inviteParticipants : size(count) + count * (u8(0x05) + 16-byte UUID + u32 state)
//     (1, 3) m_expiryTimePoint    : u64

namespace soulwarden::backend::server::rep {
namespace {

constexpr unsigned kGroups = 2;
constexpr unsigned kInviteIdField = 0;
constexpr unsigned kActivityCrcField = 0;
constexpr unsigned kForwardTypeField = 1;
constexpr unsigned kParticipantsField = 2;
constexpr unsigned kExpiryField = 3;

} // namespace

hub::Bytes encode_generic_invite_state(const world::Entity& entity, View view, const world::WorldClock&) {
    if (view != View::owner) {
        return {};
    }
    StateWriter state(kGroups);
    state.field(0, kInviteIdField).raw(entity.genericInvite.inviteId);
    state.field(1, kActivityCrcField).u32(entity.genericInvite.activityCrc);
    state.field(1, kForwardTypeField).u8(entity.genericInvite.forwardType);
    {
        hub::Writer& p = state.field(1, kParticipantsField);
        p.size(static_cast<std::uint32_t>(entity.genericInvite.participants.size()));
        for (const world::GenericInviteParticipantSnapshot& entry : entity.genericInvite.participants) {
            p.u8(0x05U);
            p.raw(entry.characterUuid);
            p.u32(entry.state);
        }
    }
    state.field(1, kExpiryField).u64(static_cast<std::uint64_t>(entity.genericInvite.expiryTimeNs));
    return state.finish();
}

} // namespace soulwarden::backend::server::rep

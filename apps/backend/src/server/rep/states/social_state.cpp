#include "server/rep/replication.h"
#include "server/rep/social_messages.h"
#include "server/rep/states/state_codecs.h"

// The Social state of a character (stage QG7; Phase 21C friends/invites/blocks; native-specs/friends-and-blocks.md).
//
// MB::SocialReplicatedState (type 4176, constructor at image RVA 0x3ED7110, apply 0x3EF4450 then 0x3EF3E40), slot 55 of the player slice
// (the component JavSocial of the entity Social). Two groups:
//   group 0 field 0  the title           u32 (0: no title)
//   group 0 field 1  the pronoun         u8
//   group 0 field 2  the chatting state  u32
//   group 1 fields 0, 4, 5, 6            war, friend, incoming invite, and block string sets (full snapshot: 00 01 01 + count + strings).
//
// Always emits a valid full snapshot for the friend map (00 01 01 00 when empty) so JavSocialComponentBus.GetFriends
// on the faction poster (changefactionposter.luac) can never crash.

namespace soulwarden::backend::server::rep {
namespace {

constexpr unsigned kSocialGroups = 2;
constexpr std::uint8_t kEmptyMap[] = {0x00, 0x01, 0x01, 0x00};

} // namespace

hub::Bytes encode_social_state(const world::Entity& entity, View view, const world::WorldClock&) {
    if (view != View::owner) {
        return {};
    }
    StateWriter state(kSocialGroups);
    state.field(0, 0).u32(entity.equippedTitleCrc);
    state.field(0, 1).u8(0);
    state.field(0, 2).u32(0);
    state.field(1, 0).raw(kEmptyMap);
    const hub::Bytes friendsBytes = write_social_string_set(entity.friends);
    const hub::Bytes invitesBytes = write_social_string_set(entity.friendInvites);
    const hub::Bytes blocksBytes = write_social_string_set(entity.blockedCharacters);
    state.field(1, 4).raw(friendsBytes);
    state.field(1, 5).raw(invitesBytes);
    state.field(1, 6).raw(blocksBytes);
    return state.finish();
}

} // namespace soulwarden::backend::server::rep

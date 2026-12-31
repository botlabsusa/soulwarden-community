#include "server/rep/states/state_codecs.h"

#include "server/rep/replication.h"

// GameModeParticipant (type 3312, constructor 0x329ACB0), slot 24 of the player slice.
// Group 0:
//   0 activeGameModes       replicated map (full replacement)
//   1 flags                 6-byte bitset
//   2 queuingForGameModes   replicated map (Phase 20P: full replacement, 21-byte entries)
// Group 1 (Phase 20P: match-ready offer):
//   0 matchmakingServiceActivity        u8
//   1 matchmakingServiceStatus          u32 BE
//   2 matchmakingServiceMatchId         size-prefixed string
//   3 matchmakingServiceDesiredPlayers  u8
//   4 matchmakingServieAcceptedPlayers  u8

namespace soulwarden::backend::server::rep {
namespace {

constexpr std::uint8_t kNoFlags[] = {0x00, 0x00, 0x00, 0x00, 0x00, 0x00};

} // namespace

hub::Bytes encode_game_mode_state(const world::Entity& entity, View view, const world::WorldClock& clock) {
    (void)clock;
    if (view != View::owner || entity.kind != world::EntityKind::player
        || (!entity.gameModeKnown && !entity.pvpQueueEntry.has_value() && !entity.pvpMatchOffer.has_value())) {
        return {};
    }
    const auto found = entity.changed.find(world::ComponentKey::gameModeParticipant);
    const std::uint64_t revision = found != entity.changed.end() && found->second != 0 ? found->second : 1;
    const unsigned groups = entity.pvpMatchOffer.has_value() ? 2U : 1U;
    StateWriter state(groups);

    hub::Writer& modes = state.field(0, 0);
    modes.size(0);
    modes.u8(1);
    modes.size64(revision);
    const std::optional<world::GameModeMembership>& membership = entity.gameModeMembership;
    modes.size(membership ? 1 : 0);
    if (membership) {
        modes.raw(membership->actor);
        modes.u64(membership->group);
        modes.u64(membership->facet);
        modes.u32(membership->modeCrc);
        modes.u32(membership->mapCrc);
        modes.u64(membership->enteredNs);
        modes.u64(0);
    }
    state.field(0, 1).raw(kNoFlags);

    // Group 0 field 2: queuingForGameModes (full replacement; count 0 clears queue once PvP queue was used).
    if (entity.pvpQueueEntry.has_value() || entity.pvpQueueKnown) {
        hub::Writer& queue = state.field(0, 2);
        queue.size(0);
        queue.u8(1);
        queue.size64(revision);
        if (entity.pvpQueueEntry.has_value()) {
            queue.size(1);
            queue.u32(entity.pvpQueueEntry->modeCrc);
            queue.u64(entity.pvpQueueEntry->joinedNs);
            queue.u32(0);
            queue.u32(entity.pvpQueueEntry->matchSize);
            queue.boolean(true);
        } else {
            queue.size(0);
        }
    }

    if (entity.pvpMatchOffer.has_value()) {
        const world::PvpMatchOfferState& offer = *entity.pvpMatchOffer;
        state.field(1, 0).u8(offer.activity);
        state.field(1, 1).u32(offer.status);
        state.field(1, 2).string(offer.matchId);
        state.field(1, 3).u8(offer.desiredPlayers);
        state.field(1, 4).u8(offer.acceptedPlayers);
    }
    return state.finish();
}

} // namespace soulwarden::backend::server::rep

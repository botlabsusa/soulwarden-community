#include "server/rep/replication.h"
#include "server/rep/states/state_codecs.h"

// Javelin::P2PTradeReplicatedState (type 4251, UUID 4eb10812-50bb-410f-8782-1fc556bf5f22),
// player slice component slot 59 (client 22469132 ctor 0x40c85d0 / unmarshal 0x40a8580 -> 0x6160ae0).
// One group (Group 0), 7 fields:
//   (0, 0) ownOfferedItems      : ReplicatedVector<ItemInstance> (client reader 0x40E8F30, same as container_state.cpp)
//   (0, 1) ownOfferedCoin       : u64 (0x8770e0)
//   (0, 2) ownOfferIsLockedIn   : u8 bool (0x1783af0)
//   (0, 3) otherOfferedItems    : ReplicatedVector<ItemInstance> (0x40E8F30)
//   (0, 4) otherOfferedCoin     : u64 (0x8770e0)
//   (0, 5) otherOfferIsLockedIn : u8 bool (0x1783af0)
//   (0, 6) canReceiveOtherItems : u8 bool (0x1783af0)

namespace soulwarden::backend::server::rep {
namespace {

constexpr unsigned kGroups = 1;
constexpr unsigned kOwnOfferedItemsField = 0;
constexpr unsigned kOwnOfferedCoinField = 1;
constexpr unsigned kOwnOfferLockedField = 2;
constexpr unsigned kOtherOfferedItemsField = 3;
constexpr unsigned kOtherOfferedCoinField = 4;
constexpr unsigned kOtherOfferLockedField = 5;
constexpr unsigned kCanReceiveOtherItemsField = 6;

void write_replicated_item_vector(hub::Writer& out, const std::vector<world::ItemInstance>& items) {
    out.size(0U); // Full snapshot (0 journal changes).
    out.u8(0U);   // No sequence.
    out.size(static_cast<std::uint32_t>(items.size()));
    for (std::size_t i = 0; i < items.size(); ++i) {
        out.raw(encode_item(&items[i], static_cast<std::uint32_t>(i), world::sync::kLoad));
    }
}

} // namespace

hub::Bytes encode_p2p_trade_state(const world::Entity& entity, View view, const world::WorldClock&) {
    if (view != View::owner) {
        return {};
    }
    StateWriter state(kGroups);
    write_replicated_item_vector(state.field(0, kOwnOfferedItemsField), entity.p2pTrade.ownOfferedItems);
    state.field(0, kOwnOfferedCoinField).u64(entity.p2pTrade.ownOfferedCoin);
    state.field(0, kOwnOfferLockedField).u8(entity.p2pTrade.ownOfferIsLockedIn ? 1U : 0U);
    write_replicated_item_vector(state.field(0, kOtherOfferedItemsField), entity.p2pTrade.otherOfferedItems);
    state.field(0, kOtherOfferedCoinField).u64(entity.p2pTrade.otherOfferedCoin);
    state.field(0, kOtherOfferLockedField).u8(entity.p2pTrade.otherOfferIsLockedIn ? 1U : 0U);
    state.field(0, kCanReceiveOtherItemsField).u8(entity.p2pTrade.canReceiveOtherItems ? 1U : 0U);
    return state.finish();
}

} // namespace soulwarden::backend::server::rep

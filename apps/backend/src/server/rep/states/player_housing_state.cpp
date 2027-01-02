#include <cstdint>

#include "server/rep/replication.h"
#include "server/rep/states/state_codecs.h"

// MB::PlayerHousingReplicatedState (Phase 21G part B; native-specs/phase21g-housing.md).
// Type index 2768, constructor 0x3569BE0, unmarshal 0x3545A90.
// Player slice component slot 6 (PlayerHousingComponentClientFacet on RootPlayer).
//
// Group 0 (all 9 fields registered in group 0):
//   (0, 0) hasPurchasedHouse              u8 bool
//   (0, 1) ownedHouses                    ReplicatedVector full form (changes=0, version has=0, count=0)
//   (0, 2) lastHouseRequestResponse       u8
//   (0, 3) m_isWithinAPlot                u8 bool
//   (0, 4) m_isFastTravelChanneling       u8 bool
//   (0, 5) m_phasedHousingPlotEntityId    u64
//   (0, 6) m_phasedHouseDataEntityId      u64
//   (0, 7) m_phasedHouseOwnerCharacterId  string
//   (0, 8) m_debugDataString              string

namespace soulwarden::backend::server::rep {
namespace {

constexpr unsigned kPlayerHousingGroups = 1;

} // namespace

hub::Bytes encode_player_housing_state(const world::Entity& entity, View view, const world::WorldClock&) {
    if (view != View::owner) {
        return {};
    }
    const bool inside = entity.enteredHouseId != 0 && entity.houseDataEntityId != 0;
    StateWriter state(kPlayerHousingGroups);

    state.field(0, 0).u8(entity.houses.empty() ? 0U : 1U);
    {
        // Empty ownedHouses full snapshot (change reader 0x359F590 -> full reader 0x359FA80):
        // changes:size = 0, version(has=0):u8 = 0, count:size = 0.
        hub::Writer& owned = state.field(0, 1);
        owned.size(0U);
        owned.u8(0U);
        owned.size(0U);
    }
    state.field(0, 2).u8(0U);
    state.field(0, 3).u8(inside ? 1U : 0U);
    state.field(0, 4).u8(0U);
    state.field(0, 5).u64(0ULL);
    state.field(0, 6).u64(inside ? entity.houseDataEntityId : 0ULL);
    state.field(0, 7).string(inside ? entity.characterId : std::string_view{});
    state.field(0, 8).string(std::string_view{});
    return state.finish();
}

} // namespace soulwarden::backend::server::rep

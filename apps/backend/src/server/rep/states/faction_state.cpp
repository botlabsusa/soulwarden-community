#include "server/rep/states/state_codecs.h"

#include "server/rep/replication.h"

// MB::FactionComponentReplicatedState (type 3152, constructor at image RVA 0x30A7910, common reader 0x17B4110), slot 49 of the player slice
// (stage QG7; fixed in Phase 20P per native-specs/pvp.md).
//
// Group 1 (owner):
//   0 pvpFlagPending            bool (1 byte)
//   1 notifyPending             bool (1 byte)
//   2 pvpFlagPendingEndTime     u64 BE (8 bytes)
//   3 lastFactionChangeTimepoint u64 BE (8 bytes, Unix ns)
//   4 factionChangeCount        u16 BE (2 bytes)
//   5 ffaPendingEndTime         u64 BE (8 bytes)
// Group 2 (owner + observers):
//   0 faction                   u8 (0 none, 1 Syndicate, 2 Marauder, 3 Covenant)
//   1 pvpFlag                   bool (1 byte)
//   2 hasSanctuary              bool (1 byte)
//   3 ffaFlag                   bool (1 byte)

namespace soulwarden::backend::server::rep {
namespace {

constexpr unsigned kFactionGroups = 3;

} // namespace

std::vector<hub::Bytes> encode_faction_state(const world::Entity& entity, View view, const PartsRequest& request) {
    const world::FactionState& faction = entity.faction;
    const bool hasPvpState = faction.pvpFlag || faction.ffaFlag || faction.pendingPvpFlag
                             || faction.pendingPvpTimepointNs != 0 || faction.pvpChanged != 0;
    const bool hasSanctuaryState = faction.inSanctuary || faction.sanctuaryChanged != 0;
    StateWriter state(kFactionGroups);
    if (view == View::owner) {
        if (request.since == 0 && faction.faction == 0 && faction.changedNs == 0 && faction.changes == 0
            && !hasPvpState && !hasSanctuaryState) {
            return {};
        }
        if (hasPvpState) {
            state.field(1, 0).boolean(faction.pendingPvpFlag);
            state.field(1, 1).boolean(faction.pendingPvpFlag);
            state.field(1, 2).u64(faction.pendingPvpTimepointNs);
        }
        state.field(1, 3).u64(faction.changedNs);
        state.field(1, 4).u16(faction.changes);
        if (hasPvpState) {
            state.field(1, 5).u64(0);
        }
        state.field(2, 0).u8(faction.faction);
        if (hasPvpState) {
            state.field(2, 1).boolean(faction.pvpFlag);
            state.field(2, 2).boolean(faction.inSanctuary);
            state.field(2, 3).boolean(faction.ffaFlag);
        } else if (hasSanctuaryState) {
            state.field(2, 2).boolean(faction.inSanctuary);
        }
        return {state.finish()};
    }
    // Observer: public faction (and PvP/sanctuary/FFA flags when active or changed).
    const bool pvpVisible = faction.pvpFlag || faction.ffaFlag || faction.pvpChanged != 0;
    const bool changed = request.since == 0
                             ? (faction.faction != 0 || faction.pvpFlag || faction.ffaFlag || faction.inSanctuary)
                             : (faction.publicChanged > request.since || faction.pvpChanged > request.since
                                || faction.sanctuaryChanged > request.since);
    if (!changed) {
        return {};
    }
    state.field(2, 0).u8(faction.faction);
    if (pvpVisible) {
        state.field(2, 1).boolean(faction.pvpFlag);
        state.field(2, 2).boolean(faction.inSanctuary);
        state.field(2, 3).boolean(faction.ffaFlag);
    } else if (hasSanctuaryState) {
        state.field(2, 2).boolean(faction.inSanctuary);
    }
    return {state.finish()};
}

} // namespace soulwarden::backend::server::rep

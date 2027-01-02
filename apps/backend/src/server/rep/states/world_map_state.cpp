#include "server/rep/replication.h"
#include "server/rep/states/state_codecs.h"

// Phase 21R: World map replicated states on the world entity (slices/globalgde.dynamicslice):
//   - Type 3780 (slot 1): Javelin::GlobalMapDataManagerComponentReplicatedState (ctor 0x37BE1F0, reader 0x382F1B0 -> 0x37B9DD0)
//   - Type 1739 (slot 5): Javelin::WarDataComponentReplicatedState (ctor 0x3F44E50, reader 0x3F72690 -> 0x3F39CB0 -> 0x5B58C10)
// See the Phase 21R world map notes for the verified client 22469132 wire layouts.

namespace soulwarden::backend::server::rep {
namespace {

constexpr unsigned kSingleGroup = 1;

hub::Writer& full_container(StateWriter& state, unsigned field, std::uint64_t version, std::size_t count) {
    hub::Writer& out = state.field(0, field);
    out.size(0);                                      // delta op count = 0 -> full snapshot reader (slot[15])
    out.u8(1);                                        // hasVersion = 1 (0x61ACCA0)
    out.size64(version);                              // monotonic container version
    out.size(static_cast<std::uint32_t>(count));      // entry count (0x87B5C0)
    return out;
}

} // namespace

hub::Bytes encode_global_map_data_state(const world::Entity& entity, View view, const world::WorldClock&) {
    (void)view;
    if (entity.kind != world::EntityKind::object || !entity.object.world || !entity.object.globalMapDataSynced) {
        return {};
    }
    const auto found = entity.changed.find(world::ComponentKey::globalMapData);
    const std::uint64_t version = (found != entity.changed.end() && found->second != 0) ? found->second : 1ULL;
    const std::vector<world::GlobalMapDataEntry>& entries = entity.object.globalMapData;

    StateWriter state(kSingleGroup);
    hub::Writer& out = full_container(state, 0, version, entries.size());
    for (const world::GlobalMapDataEntry& entry : entries) {
        out.u64(entry.entityId);              // map key: EntityId (0x87AD90)
        out.f32(entry.x);                     // worldPosition.x (0x87ACF0)
        out.f32(entry.y);                     // worldPosition.y (0x87ACF0)
        out.u16(entry.territoryId);           // territoryId (0x87A1C0)
        out.u32(entry.spawnerTag);            // spawnerTag AZ::Crc32 (0x87A220)
        out.u8(entry.isActive ? 1U : 0U);     // isActive bool 0|1 (0x37B9EEE)
    }
    return state.finish();
}

hub::Bytes encode_war_data_state(const world::Entity& entity, View view, const world::WorldClock&) {
    (void)view;
    if (entity.kind != world::EntityKind::object || !entity.object.world || !entity.object.warDataSynced) {
        return {};
    }
    const auto found = entity.changed.find(world::ComponentKey::warData);
    const std::uint64_t version = (found != entity.changed.end() && found->second != 0) ? found->second : 1ULL;
    const std::vector<world::WarDataEntry>& entries = entity.object.warData;

    StateWriter state(kSingleGroup);
    hub::Writer& out = full_container(state, 0, version, entries.size());
    for (const world::WarDataEntry& entry : entries) {
        // WarDetails element layout (0x5B58C10 -> 0x5B502A0 -> 0x5B53180 -> 0x15ACC30), 201 bytes with empty raid UUID lists.
        out.raw(entry.attackerGuildId);       // +0x10 attackerGuildId (16 bytes)
        out.raw(entry.defenderGuildId);       // +0x30 defenderGuildId (16 bytes)
        out.u64(0);                           // +0x58 attackerRaid.raidId
        out.size(0);                          // +0x60 attackerRaid.memberUuids (count <= 10)
        out.zeros(16);                        // +0x1C0 attackerRaid.leaderUuid
        out.u64(0);                           // +0x1D0 attackerRaid.reserved64
        out.u64(0);                           // +0x1F8 defenderRaid.raidId
        out.size(0);                          // +0x200 defenderRaid.memberUuids (count <= 10)
        out.zeros(16);                        // +0x360 defenderRaid.leaderUuid
        out.u64(0);                           // +0x370 defenderRaid.reserved64
        out.u8(entry.attackerFaction);        // +0x380 attackerFaction
        out.u8(entry.defenderFaction);        // +0x381 defenderFaction
        out.u16(entry.territoryId);           // +0x382 territoryId
        out.u32(entry.warType);               // +0x384 warType (1 = PvP war, 2 = invasion)
        out.raw(entry.warId);                 // +0x390 warId (16 bytes, non-zero for IsValid)
        out.u64(entry.conquestTimeNs);        // +0x3A8 conquestTime
        out.zeros(16);                        // +0x3C0 unconfirmed UUID (default 0)
        out.u8(entry.warCampTier);            // +0x3D0 warCampTier
        out.u32(0);                           // +0x3D4 unconfirmed u32 (default 0)
        out.u8(0);                            // +0x3E0 unconfirmed u8 (default 0)
        out.u8(0);                            // +0x40C unconfirmed bool 0|1 (default 0)
        out.u32(entry.warPhase);              // +0x410 warPhase (0=PreWar..4=Resolution; 2=Conquest)
        out.u64(entry.phaseEndTimeNs);        // +0x420 phaseEndTime
        out.u32(0);                           // +0x3E8 unconfirmed tail sub-struct u32 (0x15ACC30)
        out.zeros(16);                        // +0x3EC unconfirmed tail sub-struct UUID 1
        out.zeros(16);                        // +0x3FC unconfirmed tail sub-struct UUID 2
    }
    return state.finish();
}

} // namespace soulwarden::backend::server::rep

// Phase 21R: World map replicated states — GlobalMapDataManager (3780, slot 1) & WarData (1739, slot 5).

#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#include "server/hub/wire.h"
#include "server/rep/replication.h"
#include "server/rep/states/state_codecs.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/mission_qg6b_fixture.h"
#include "world/breaches.h"
#include "world/invasions.h"
#include "world/solo_tuning.h"

namespace soulwarden::backend::tests {
namespace {

using missionfix::Factions;
using missionfix::kCharacterA;

const state::WorldPosition kWindswardPos{9339.5F, 2690.7F, 88.8F};

std::filesystem::path p21r_gamedata_dir() {
    if (const char* fromEnv = std::getenv("SOULWARDEN_GAMEDATA_DIR"); fromEnv != nullptr && *fromEnv != 0) {
        return fromEnv;
    }
    const char* home = std::getenv("HOME");
    return std::filesystem::path(home != nullptr ? home : "") / ".local/share/soulwarden/gamedata";
}

struct WorldMapFixture {
    Factions fx;

    WorldMapFixture() {
        const std::filesystem::path dir = p21r_gamedata_dir();
        fx.start_factions();
        check(fx.host.creatures.load((dir / "creatures.json").string()), "P21R: creatures.json loads");
        fx.entity(kCharacterA)->position = kWindswardPos;
    }

    world::World& w() { return fx.host.world; }
    world::Entity* a() { return fx.entity(kCharacterA); }
};

struct DecodedGlobalMapEntry {
    std::uint64_t entityId{0};
    float x{0.0F};
    float y{0.0F};
    std::uint16_t territoryId{0};
    std::uint32_t spawnerTag{0};
    std::uint8_t isActive{0};
};

struct DecodedWarEntry {
    std::array<std::uint8_t, 16> attackerGuildId{};
    std::array<std::uint8_t, 16> defenderGuildId{};
    std::uint64_t attackerRaidId{0};
    std::uint32_t attackerMemberCount{0};
    std::uint64_t defenderRaidId{0};
    std::uint32_t defenderMemberCount{0};
    std::uint8_t attackerFaction{0};
    std::uint8_t defenderFaction{0};
    std::uint16_t territoryId{0};
    std::uint32_t warType{0};
    std::array<std::uint8_t, 16> warId{};
    std::uint64_t conquestTimeNs{0};
    std::uint8_t warCampTier{0};
    std::uint32_t warPhase{0};
    std::uint64_t phaseEndTimeNs{0};
};

bool decode_global_map_state(const server::hub::Bytes& bytes, std::uint64_t& versionOut,
                             std::vector<DecodedGlobalMapEntry>& entriesOut) {
    entriesOut.clear();
    server::hub::Reader r(bytes);
    const std::uint8_t groupMask = r.u8();
    const std::uint8_t fieldMask = r.u8();
    if (!r.ok() || groupMask != 0x01U || fieldMask != 0x01U) {
        return false;
    }
    const std::uint32_t deltaCount = r.size();
    const std::uint8_t hasVersion = r.u8();
    versionOut = r.size64();
    const std::uint32_t count = r.size();
    if (!r.ok() || deltaCount != 0U || hasVersion != 1U) {
        return false;
    }
    for (std::uint32_t i = 0; i < count; ++i) {
        DecodedGlobalMapEntry e;
        e.entityId = r.u64();
        e.x = r.f32();
        e.y = r.f32();
        e.territoryId = r.u16();
        e.spawnerTag = r.u32();
        e.isActive = r.u8();
        if (!r.ok() || e.isActive > 1U) {
            return false;
        }
        entriesOut.push_back(e);
    }
    return r.ok() && r.left() == 0U;
}

bool decode_war_data_state(const server::hub::Bytes& bytes, std::uint64_t& versionOut,
                           std::vector<DecodedWarEntry>& entriesOut) {
    entriesOut.clear();
    server::hub::Reader r(bytes);
    const std::uint8_t groupMask = r.u8();
    const std::uint8_t fieldMask = r.u8();
    if (!r.ok() || groupMask != 0x01U || fieldMask != 0x01U) {
        return false;
    }
    const std::uint32_t deltaCount = r.size();
    const std::uint8_t hasVersion = r.u8();
    versionOut = r.size64();
    const std::uint32_t count = r.size();
    if (!r.ok() || deltaCount != 0U || hasVersion != 1U) {
        return false;
    }
    for (std::uint32_t i = 0; i < count; ++i) {
        DecodedWarEntry e;
        const auto ag = r.raw(16);
        const auto dg = r.raw(16);
        if (!r.ok()) {
            return false;
        }
        std::copy(ag.begin(), ag.end(), e.attackerGuildId.begin());
        std::copy(dg.begin(), dg.end(), e.defenderGuildId.begin());
        e.attackerRaidId = r.u64();
        e.attackerMemberCount = r.size();
        if (e.attackerMemberCount > 10U) {
            return false;
        }
        (void)r.raw(static_cast<std::size_t>(e.attackerMemberCount) * 16U);
        (void)r.raw(16);  // attackerRaid.leaderUuid
        (void)r.u64();    // attackerRaid.reserved64
        e.defenderRaidId = r.u64();
        e.defenderMemberCount = r.size();
        if (e.defenderMemberCount > 10U) {
            return false;
        }
        (void)r.raw(static_cast<std::size_t>(e.defenderMemberCount) * 16U);
        (void)r.raw(16);  // defenderRaid.leaderUuid
        (void)r.u64();    // defenderRaid.reserved64
        e.attackerFaction = r.u8();
        e.defenderFaction = r.u8();
        e.territoryId = r.u16();
        e.warType = r.u32();
        const auto wid = r.raw(16);
        if (!r.ok()) {
            return false;
        }
        std::copy(wid.begin(), wid.end(), e.warId.begin());
        e.conquestTimeNs = r.u64();
        (void)r.raw(16);  // +0x3C0 unconfirmed UUID
        e.warCampTier = r.u8();
        const std::uint32_t unconf3d4 = r.u32();
        const std::uint8_t unconf3e0 = r.u8();
        const std::uint8_t unconf40c = r.u8();
        e.warPhase = r.u32();
        e.phaseEndTimeNs = r.u64();
        const std::uint32_t tailU32 = r.u32();
        const auto tailUuid1 = r.raw(16);
        const auto tailUuid2 = r.raw(16);
        if (!r.ok() || unconf3d4 != 0U || unconf3e0 != 0U || unconf40c != 0U || tailU32 != 0U) {
            return false;
        }
        for (const std::uint8_t b : tailUuid1) {
            if (b != 0U) return false;
        }
        for (const std::uint8_t b : tailUuid2) {
            if (b != 0U) return false;
        }
        entriesOut.push_back(e);
    }
    return r.ok() && r.left() == 0U;
}

// P21R1: Type 3780 (GlobalMapDataManager) serializer round-trip & exact field order.
void test_p21r1_global_map_data_roundtrip(const Options&) {
    world::Entity worldEnt;
    worldEnt.kind = world::EntityKind::object;
    worldEnt.object.world = true;
    worldEnt.object.globalMapDataSynced = true;
    worldEnt.changed[world::ComponentKey::globalMapData] = 42ULL;
    worldEnt.object.globalMapData = {
        {0xB4EAC40000000001ULL, 9339.5F, 2690.75F, 6U, 0xCEDDE8D1U, true},
        {0xB4EAC40000000002ULL, 8120.25F, 4150.5F, 9U, 0x0C6068E2U, false},
    };

    const world::SystemClock clock;
    const server::hub::Bytes bytes =
        server::rep::encode_global_map_data_state(worldEnt, server::rep::View::observer, clock);
    // 2 (masks) + 1 (delta=0) + 1 (hasVer=1) + 1 (ver=42) + 1 (count=2) + 2*23 (entries) = 52 bytes
    check(bytes.size() == 52U, "P21R1: exact 3780 payload size (6 header + 2*23 entry bytes)");

    std::uint64_t ver = 0;
    std::vector<DecodedGlobalMapEntry> decoded;
    check(decode_global_map_state(bytes, ver, decoded), "P21R1: 3780 round-trip decodes cleanly");
    check(ver == 42ULL, "P21R1: version preserved");
    check(decoded.size() == 2U, "P21R1: 2 entries decoded");
    check(decoded[0].entityId == 0xB4EAC40000000001ULL, "P21R1: entry 0 entityId");
    check(std::fabs(decoded[0].x - 9339.5F) < 0.001F && std::fabs(decoded[0].y - 2690.75F) < 0.001F,
          "P21R1: entry 0 worldPosition");
    check(decoded[0].territoryId == 6U, "P21R1: entry 0 territoryId");
    check(decoded[0].spawnerTag == 0xCEDDE8D1U, "P21R1: entry 0 spawnerTag (darkness_minor)");
    check(decoded[0].isActive == 1U, "P21R1: entry 0 isActive=1");
    check(decoded[1].entityId == 0xB4EAC40000000002ULL, "P21R1: entry 1 entityId");
    check(decoded[1].territoryId == 9U, "P21R1: entry 1 territoryId");
    check(decoded[1].spawnerTag == 0x0C6068E2U, "P21R1: entry 1 spawnerTag (darkness_major)");
    check(decoded[1].isActive == 0U, "P21R1: entry 1 isActive=0");
}

// P21R2: Type 1739 (WarData) serializer round-trip & exact field order (both kind 2 invasion & kind 1 PvP war).
void test_p21r2_war_data_roundtrip(const Options&) {
    world::Entity worldEnt;
    worldEnt.kind = world::EntityKind::object;
    worldEnt.object.world = true;
    worldEnt.object.warDataSynced = true;
    worldEnt.changed[world::ComponentKey::warData] = 77ULL;

    world::WarDataEntry inv;
    inv.warId = {0x57, 0x41, 0x52, 0x49, 0x4E, 0x56, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x05};
    inv.territoryId = 6U;
    inv.warType = 2U;  // eWarType_Invasion
    inv.warPhase = 2U; // eWarPhase_Conquest
    inv.attackerFaction = 0U;
    inv.defenderFaction = 2U;
    inv.warCampTier = 1U;
    inv.conquestTimeNs = 1000000000ULL;
    inv.phaseEndTimeNs = 2000000000ULL;

    world::WarDataEntry pvpWar;
    pvpWar.warId = {0x57, 0x41, 0x52, 0x50, 0x56, 0x50, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x09};
    pvpWar.attackerGuildId = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    pvpWar.defenderGuildId = {16, 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1};
    pvpWar.territoryId = 10U;
    pvpWar.warType = 1U;  // eWarType_Pvp
    pvpWar.warPhase = 1U; // eWarPhase_War
    pvpWar.attackerFaction = 1U;
    pvpWar.defenderFaction = 3U;
    pvpWar.warCampTier = 2U;
    pvpWar.conquestTimeNs = 3000000000ULL;
    pvpWar.phaseEndTimeNs = 4000000000ULL;

    worldEnt.object.warData = {inv, pvpWar};

    const world::SystemClock clock;
    const server::hub::Bytes bytes =
        server::rep::encode_war_data_state(worldEnt, server::rep::View::observer, clock);
    // 2 (masks) + 1 (delta=0) + 1 (hasVer=1) + 1 (ver=77) + 1 (count=2) + 2*201 (WarDetails) = 408 bytes
    check(bytes.size() == 408U, "P21R2: exact 1739 payload size (6 header + 2*201 WarDetails bytes)");

    std::uint64_t ver = 0;
    std::vector<DecodedWarEntry> decoded;
    check(decode_war_data_state(bytes, ver, decoded), "P21R2: 1739 round-trip decodes cleanly");
    check(ver == 77ULL, "P21R2: version preserved");
    check(decoded.size() == 2U, "P21R2: 2 war entries decoded");
    check(decoded[0].warType == 2U && decoded[0].warPhase == 2U && decoded[0].territoryId == 6U,
          "P21R2: invasion entry fields match");
    check(decoded[0].warId == inv.warId && decoded[0].conquestTimeNs == 1000000000ULL &&
              decoded[0].phaseEndTimeNs == 2000000000ULL,
          "P21R2: invasion warId and timestamps match");
    check(decoded[1].warType == 1U && decoded[1].warPhase == 1U && decoded[1].territoryId == 10U,
          "P21R2: PvP war entry fields match");
    check(decoded[1].attackerGuildId == pvpWar.attackerGuildId && decoded[1].defenderGuildId == pvpWar.defenderGuildId,
          "P21R2: PvP war guild IDs match");
    check(decoded[1].attackerFaction == 1U && decoded[1].defenderFaction == 3U && decoded[1].warCampTier == 2U,
          "P21R2: PvP war factions and camp tier match");
}

// P21R3: Breach open and close reflected in world entity 3780 (GlobalMapDataManager).
void test_p21r3_breach_open_close_reflected(const Options&) {
    WorldMapFixture f;
    world::Entity& worldEnt = f.w().world_entity();

    auto tuning = f.w().solo_tuning();
    tuning.breachesEnabled = true;
    check(f.w().set_solo_tuning(tuning), "P21R3: enable breaches");

    const auto& sites = f.w().breaches().sites();
    check(sites.size() >= 2U, "P21R3: at least two breach sites exist");
    if (sites.size() < 2U) {
        return;
    }
    const std::uint16_t minorTerritory = sites[0].territoryId;
    std::uint16_t majorTerritory = sites[1].territoryId;
    for (const world::BreachSite& site : sites) {
        if (site.territoryId != minorTerritory) {
            majorTerritory = site.territoryId;
            break;
        }
    }
    const auto bMinor = f.w().breaches().spawn_breach(minorTerritory, world::BreachTier::minor);
    const auto bMajor = f.w().breaches().spawn_breach(majorTerritory, world::BreachTier::major);
    check(bMinor.has_value() && bMajor.has_value(), "P21R3: minor and major breaches spawn");
    check(worldEnt.object.globalMapDataSynced, "P21R3: globalMapDataSynced set true");
    check(worldEnt.object.globalMapData.size() == 2U, "P21R3: 2 entries in world_entity.globalMapData");
    const auto revOpen = worldEnt.changed.find(world::ComponentKey::globalMapData);
    check(revOpen != worldEnt.changed.end() && revOpen->second > 0U, "P21R3: globalMapData component touched on open");

    std::uint64_t ver1 = 0;
    std::vector<DecodedGlobalMapEntry> openEntries;
    const server::hub::Bytes openBytes =
        server::rep::encode_global_map_data_state(worldEnt, server::rep::View::observer, f.w().clock());
    check(decode_global_map_state(openBytes, ver1, openEntries), "P21R3: open 3780 state decodes");
    check(openEntries.size() == 2U, "P21R3: open 3780 has 2 breach icons");
    check(openEntries[0].territoryId == minorTerritory && openEntries[0].spawnerTag == 0xCEDDE8D1U && openEntries[0].isActive == 1U,
          "P21R3: minor breach icon tag and territory match");
    check(openEntries[1].territoryId == majorTerritory && openEntries[1].spawnerTag == 0x0C6068E2U && openEntries[1].isActive == 1U,
          "P21R3: major breach icon tag and territory match");

    const std::uint64_t revBeforeClose = revOpen->second;
    const std::size_t cleared = f.w().breaches().clear_all();
    check(cleared == 2U, "P21R3: clear_all closes both breaches");
    check(worldEnt.object.globalMapData.empty(), "P21R3: globalMapData cleared on breach close");
    check(worldEnt.changed[world::ComponentKey::globalMapData] > revBeforeClose,
          "P21R3: globalMapData revision advances on close");

    std::uint64_t ver2 = 0;
    std::vector<DecodedGlobalMapEntry> closedEntries;
    const server::hub::Bytes closedBytes =
        server::rep::encode_global_map_data_state(worldEnt, server::rep::View::observer, f.w().clock());
    check(decode_global_map_state(closedBytes, ver2, closedEntries), "P21R3: closed 3780 state decodes");
    check(ver2 > ver1 && closedEntries.empty(), "P21R3: closed 3780 emits empty snapshot (count=0) with newer version");
}

// P21R4: Invasion start/end reflected in 1739 (WarData) AND Admin Launcher invasion toggle respected.
void test_p21r4_invasion_and_toggle_respected(const Options&) {
    WorldMapFixture f;
    world::Entity& worldEnt = f.w().world_entity();

    // Default: invasionsEnabled is false. Even if started manually, no invasion entry may be emitted while disabled.
    check(!f.w().solo_tuning().invasionsEnabled, "P21R4: invasionsEnabled defaults to false");
    const auto invWhileOff = f.w().invasions().start_invasion(6U);
    check(invWhileOff.has_value(), "P21R4: manual start works in test");
    check(worldEnt.object.warData.empty(), "P21R4: no invasion entry emitted when invasionsEnabled is false");
    check(!worldEnt.object.warDataSynced, "P21R4: warDataSynced stays false while invasionsEnabled is false");
    check(server::rep::encode_war_data_state(worldEnt, server::rep::View::observer, f.w().clock()).empty(),
          "P21R4: 1739 emits 0 bytes when invasionsEnabled is false");

    // Turn invasionsEnabled ON via set_solo_tuning -> active invasion immediately appears in 1739!
    auto tuning = f.w().solo_tuning();
    tuning.invasionsEnabled = true;
    check(f.w().set_solo_tuning(tuning), "P21R4: enable invasions via tuning");
    check(worldEnt.object.warDataSynced && worldEnt.object.warData.size() == 1U,
          "P21R4: active invasion synced to world_entity.warData when enabled");

    std::uint64_t verOn = 0;
    std::vector<DecodedWarEntry> activeWars;
    const server::hub::Bytes onBytes =
        server::rep::encode_war_data_state(worldEnt, server::rep::View::observer, f.w().clock());
    check(decode_war_data_state(onBytes, verOn, activeWars), "P21R4: active invasion 1739 decodes");
    check(activeWars.size() == 1U, "P21R4: 1 active invasion entry");
    check(activeWars[0].warType == 2U, "P21R4: warType is 2 (eWarType_Invasion)");
    check(activeWars[0].warPhase == 2U, "P21R4: warPhase is 2 (eWarPhase_Conquest)");
    check(activeWars[0].territoryId == 6U, "P21R4: territoryId is 6 (Windsward)");
    bool anyNonZero = false;
    for (const std::uint8_t b : activeWars[0].warId) {
        if (b != 0U) anyNonZero = true;
    }
    check(anyNonZero, "P21R4: warId is non-zero (required by client IsValid)");

    // Toggle invasionsEnabled OFF via set_solo_tuning -> invasion entry immediately clears!
    tuning.invasionsEnabled = false;
    check(f.w().set_solo_tuning(tuning), "P21R4: disable invasions via tuning");
    check(worldEnt.object.warData.empty(), "P21R4: warData cleared when invasionsEnabled toggled off");
    std::uint64_t verToggleOff = 0;
    std::vector<DecodedWarEntry> toggleOffWars;
    const server::hub::Bytes toggleOffBytes =
        server::rep::encode_war_data_state(worldEnt, server::rep::View::observer, f.w().clock());
    check(decode_war_data_state(toggleOffBytes, verToggleOff, toggleOffWars), "P21R4: toggle-off 1739 decodes");
    check(verToggleOff > verOn && toggleOffWars.empty(), "P21R4: toggle-off emits empty snapshot (count=0)");

    // Re-enable and stop invasion -> also clears warData cleanly.
    tuning.invasionsEnabled = true;
    check(f.w().set_solo_tuning(tuning), "P21R4: re-enable invasions");
    check(worldEnt.object.warData.size() == 1U, "P21R4: invasion reappears on re-enable");
    check(f.w().invasions().stop_invasion(), "P21R4: stop_invasion succeeds");
    check(worldEnt.object.warData.empty(), "P21R4: warData empty after stop_invasion");
    std::uint64_t verStopped = 0;
    std::vector<DecodedWarEntry> stoppedWars;
    check(decode_war_data_state(
              server::rep::encode_war_data_state(worldEnt, server::rep::View::observer, f.w().clock()),
              verStopped, stoppedWars),
          "P21R4: post-stop 1739 decodes");
    check(stoppedWars.empty(), "P21R4: post-stop 1739 has 0 entries");
}

// P21R5: No change to existing world-entity replication bytes when map features are off.
void test_p21r5_zero_impact_when_map_features_off(const Options&) {
    WorldMapFixture f;
    world::Entity& worldEnt = f.w().world_entity();

    auto tuning = f.w().solo_tuning();
    tuning.breachesEnabled = false;
    tuning.invasionsEnabled = false;
    check(f.w().set_solo_tuning(tuning), "P21R5: disable breaches and invasions");

    std::size_t nonEmptyCount = 0;
    server::hub::Bytes metadataBytes;
    server::hub::Bytes landClaimsBytes;
    for (const server::rep::StateCodec& codec : server::rep::object_codecs()) {
        const std::uint32_t slot = server::rep::slot_of(codec, worldEnt);
        // Slot 0 is the valid metadata slot; for every other component it means the slice has no such component (rep_session.cpp).
        if (slot == 0U && codec.key != world::ComponentKey::metadata) {
            continue;
        }
        if (codec.key == world::ComponentKey::metadata) {
            check(slot == server::rep::kMetadataSlot && slot == 0U, "P21R5: metadata is replicated at slot 0");
        }
        const server::hub::Bytes encoded = codec.encode(worldEnt, server::rep::View::observer, f.w().clock());
        if (codec.key == world::ComponentKey::globalMapData) {
            check(slot == server::rep::kGlobalMapDataManagerSlot, "P21R5: 3780 registered at slot 1");
            check(codec.type == server::rep::kTypeGlobalMapDataManagerState, "P21R5: 3780 typeId");
            check(encoded.empty(), "P21R5: 3780 emits 0 bytes when map features are off");
        } else if (codec.key == world::ComponentKey::warData) {
            check(slot == server::rep::kWarDataSlot, "P21R5: 1739 registered at slot 5");
            check(codec.type == server::rep::kTypeWarDataState, "P21R5: 1739 typeId");
            check(encoded.empty(), "P21R5: 1739 emits 0 bytes when map features are off");
        } else if (!encoded.empty()) {
            ++nonEmptyCount;
            if (codec.key == world::ComponentKey::metadata) {
                metadataBytes = encoded;
            } else if (codec.key == world::ComponentKey::landClaims) {
                landClaimsBytes = encoded;
            }
        }
    }
    check(!metadataBytes.empty(), "P21R5: metadata still encoded");
    check(!landClaimsBytes.empty(), "P21R5: landClaims still encoded");
    check(nonEmptyCount == 2U, "P21R5: only metadata and landClaims emitted when map features are off");
    check(metadataBytes == server::rep::encode_metadata_state(worldEnt, server::rep::View::observer, f.w().clock()),
          "P21R5: metadata bytes byte-identical");
    check(landClaimsBytes == server::rep::encode_land_claim_state(worldEnt, server::rep::View::observer, f.w().clock()),
          "P21R5: landClaims bytes byte-identical");
}

} // namespace

std::vector<Case> phase21r_worldmap_cases() {
    return {
        {"P21R1", "World map GlobalMapDataManager (3780) serializer round-trip & field order",
         test_p21r1_global_map_data_roundtrip},
        {"P21R2", "World map WarData (1739) serializer round-trip & field order (invasion & PvP war)",
         test_p21r2_war_data_roundtrip},
        {"P21R3", "Breach open and close reflected in world entity 3780 GlobalMapData",
         test_p21r3_breach_open_close_reflected},
        {"P21R4", "Invasion start/end reflected in world entity 1739 WarData & toggle respected",
         test_p21r4_invasion_and_toggle_respected},
        {"P21R5", "World entity replication bytes unchanged when map features are off",
         test_p21r5_zero_impact_when_map_features_off},
    };
}

} // namespace soulwarden::backend::tests

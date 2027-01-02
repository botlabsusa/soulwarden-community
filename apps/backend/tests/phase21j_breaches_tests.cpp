// Phase 21J Part A: Server-scheduled, solo-scaled Corrupted Breaches (open-world portals + Myrkgard Darkness scaling/rewards,
// LandClaimManager type 3086 fields 6 & 7 darkness threshold/cycle sync, and SoloTuning breach schedule controls).

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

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
using nlohmann::json;

const state::WorldPosition kWindswardPos{9339.5F, 2690.7F, 88.8F};

std::filesystem::path p21j_gamedata_dir() {
    if (const char* fromEnv = std::getenv("SOULWARDEN_GAMEDATA_DIR"); fromEnv != nullptr && *fromEnv != 0) {
        return fromEnv;
    }
    const char* home = std::getenv("HOME");
    return std::filesystem::path(home != nullptr ? home : "") / ".local/share/soulwarden/gamedata";
}

struct BreachFixture {
    Factions fx;

    BreachFixture() {
        const std::filesystem::path dir = p21j_gamedata_dir();
        fx.start_factions();
        check(fx.host.creatures.load((dir / "creatures.json").string()), "P21J: creatures.json loads");
        fx.entity(kCharacterA)->position = kWindswardPos;
    }

    world::World& w() { return fx.host.world; }
    world::Entity* a() { return fx.entity(kCharacterA); }
};

void test_p21j1_solo_tuning_breach_fields(const Options&) {
    world::SoloTuning vanilla = world::solo_tuning_preset("vanilla");
    check(vanilla.breachesEnabled, "P21J1: vanilla breachesEnabled true");
    check(vanilla.breachScheduleIntervalSeconds == 900U, "P21J1: vanilla interval 900");
    check(vanilla.breachDurationSeconds == 600U, "P21J1: vanilla duration 600");
    check(vanilla.breachMaxActive == 3U, "P21J1: vanilla maxActive 3");
    check(vanilla.breachRespawnSeconds == 0U, "P21J1: vanilla respawn 0");
    check(std::fabs(vanilla.breachEnemyHpMultiplier - 1.0F) < 0.001F, "P21J1: vanilla hp 1.0");
    check(std::fabs(vanilla.breachEnemyDamageMultiplier - 1.0F) < 0.001F, "P21J1: vanilla dmg 1.0");

    world::SoloTuning balanced = world::solo_tuning_preset("solo-balanced");
    check(balanced.breachRespawnSeconds == 300U, "P21J1: solo-balanced respawn 300");
    check(balanced.breachEnemyHpMultiplier < 0.7F, "P21J1: solo-balanced hp scaled down");
    check(balanced.breachEnemyDamageMultiplier < 0.7F, "P21J1: solo-balanced dmg scaled down");

    world::SoloTuning relaxed = world::solo_tuning_preset("solo-relaxed");
    check(relaxed.breachRespawnSeconds == 180U, "P21J1: solo-relaxed respawn 180");
    check(relaxed.breachEnemyHpMultiplier < balanced.breachEnemyHpMultiplier, "P21J1: solo-relaxed hp < balanced");

    world::SoloTuning patched = vanilla;
    std::string err;
    const json patch = {
        {"breachesEnabled", false},
        {"breachScheduleIntervalSeconds", 120},
        {"breachDurationSeconds", 300},
        {"breachMaxActive", 5},
        {"breachRespawnSeconds", 240},
        {"breachEnemyHpMultiplier", 0.5},
        {"breachEnemyDamageMultiplier", 0.6},
    };
    check(world::apply_solo_tuning_patch(patch, patched, err), "P21J1: patch applies");
    check(!patched.breachesEnabled, "P21J1: breachesEnabled patched false");
    check(patched.breachScheduleIntervalSeconds == 120U, "P21J1: interval patched 120");
    check(patched.breachDurationSeconds == 300U, "P21J1: duration patched 300");
    check(patched.breachMaxActive == 5U, "P21J1: maxActive patched 5");
    check(patched.breachRespawnSeconds == 240U, "P21J1: respawn patched 240");
    check(std::fabs(patched.breachEnemyHpMultiplier - 0.5F) < 0.001F, "P21J1: hp patched 0.5");
    check(std::fabs(patched.breachEnemyDamageMultiplier - 0.6F) < 0.001F, "P21J1: dmg patched 0.6");

    const json serialized = world::solo_tuning_to_json(patched);
    check(serialized.at("breachesEnabled").get<bool>() == false, "P21J1: json breachesEnabled");
    check(serialized.at("breachScheduleIntervalSeconds").get<std::uint32_t>() == 120U, "P21J1: json interval");
    check(serialized.at("breachMaxActive").get<std::uint32_t>() == 5U, "P21J1: json maxActive");

    world::SoloTuning bad = vanilla;
    check(!world::apply_solo_tuning_patch(json{{"breachScheduleIntervalSeconds", 10}}, bad, err), "P21J1: reject interval < 60");
    check(!world::apply_solo_tuning_patch(json{{"breachMaxActive", 99}}, bad, err), "P21J1: reject maxActive > 10");
}

void test_p21j2_spawn_scaling_waves_and_closure(const Options&) {
    BreachFixture p;
    world::SoloTuning tuning = p.w().solo_tuning();
    tuning.breachEnemyHpMultiplier = 0.5F;
    tuning.breachEnemyDamageMultiplier = 0.5F;
    (void)p.w().set_solo_tuning(tuning);

    const auto breachId = p.w().breaches().spawn_breach(6, world::BreachTier::minor);
    check(breachId.has_value(), "P21J2: minor breach spawned");
    const world::ActiveBreach* b = p.w().breaches().find(*breachId);
    check(b != nullptr, "P21J2: active breach found");
    check(b->territoryId == static_cast<std::uint16_t>(6), "P21J2: territory 6 Windsward");
    check(b->wave == 1U, "P21J2: starts on wave 1");
    check(b->maxWaves == 2U, "P21J2: minor breach has 2 waves");
    check(!b->spawnedEntities.empty(), "P21J2: wave 1 spawned mobs");
    check(std::fabs(b->position.z - 153.4F) < 2.0F, "P21J2: Windsward breach is on the ground of a known creature spawn");

    const world::Entity* firstMob = p.w().find(b->spawnedEntities.front());
    check(firstMob != nullptr, "P21J2: first mob exists");
    check(firstMob->creature.breach, "P21J2: mob flagged as breach creature");
    check(firstMob->creature.breachId == *breachId, "P21J2: mob linked to breachId");

    world::Entity* player = p.a();
    check(player != nullptr, "P21J2: player A exists");

    const std::vector<world::EntityId> wave1 = b->spawnedEntities;
    for (const world::EntityId eid : wave1) {
        world::Entity* mob = p.w().find(eid);
        check(mob != nullptr, "P21J2: wave 1 mob exists");
        mob->creature.credit.push_back(world::CreditEntry{player->id, kCharacterA, 100.0F, p.w().clock().now()});
        const auto res = p.w().creatures().hurt(eid, mob->vitals.health + 1000.0F, player->id);
        check(res.error == world::CreatureError::none, "P21J2: wave 1 mob killed");
    }

    b = p.w().breaches().find(*breachId);
    check(b != nullptr, "P21J2: breach still active after wave 1");
    check(b->wave == 2U, "P21J2: advanced to wave 2");
    check(!b->spawnedEntities.empty(), "P21J2: wave 2 spawned mobs");

    const std::vector<world::EntityId> wave2 = b->spawnedEntities;
    for (const world::EntityId eid : wave2) {
        world::Entity* mob = p.w().find(eid);
        check(mob != nullptr, "P21J2: wave 2 mob exists");
        mob->creature.credit.push_back(world::CreditEntry{player->id, kCharacterA, 100.0F, p.w().clock().now()});
        const auto res = p.w().creatures().hurt(eid, mob->vitals.health + 1000.0F, player->id);
        check(res.error == world::CreatureError::none, "P21J2: wave 2 mob killed");
    }

    check(p.w().breaches().find(*breachId) == nullptr, "P21J2: breach closed after final wave");
    check(p.w().breaches().total_closed() == 1ULL, "P21J2: total_closed incremented");
}

void test_p21j3_breach_closure_rewards(const Options&) {
    BreachFixture p;
    const world::Entity* player = p.a();
    check(player != nullptr, "P21J3: player exists");
    const std::uint64_t coinBefore = player->wallet.coin;
    const std::uint64_t azothBefore = p.w().travel_network().azoth(kCharacterA);

    const world::BreachRewardSummary rw =
        p.w().breaches().award_breach_rewards(kCharacterA, world::BreachTier::major, 65U, 6U, true);
    check(rw.xpAwarded > 0, "P21J3: xp awarded");
    check(rw.coinAwarded > 0, "P21J3: coin awarded");
    check(rw.azothAwarded > 0, "P21J3: azoth awarded");
    check(rw.lootTable == std::string("DarknessMajor2EventLoot65"), "P21J3: major lv65 table");

    player = p.a();
    check(player != nullptr, "P21J3: player still exists");
    check(player->wallet.coin > coinBefore, "P21J3: coin increased");
    check(p.w().travel_network().azoth(kCharacterA) > azothBefore, "P21J3: azoth increased");

    check(std::string(world::BreachManager::reward_table_name(world::BreachTier::minor, 15)) == "DarknessMinor1EventLoot25", "P21J3: minor lv15 table");
    check(std::string(world::BreachManager::reward_table_name(world::BreachTier::minor, 45)) == "DarknessMinor1EventLoot45", "P21J3: minor lv45 table");
    check(std::string(world::BreachManager::reward_table_name(world::BreachTier::major, 65)) == "DarknessMajor2EventLoot65", "P21J3: major lv65 table");
}

void test_p21j4_land_claim_3086_darkness_sync(const Options&) {
    BreachFixture p;
    world::Entity& worldEnt = p.w().world_entity();
    world::LandClaim ww;
    ww.territory = 6;
    worldEnt.object.landClaims.push_back(ww);

    const auto breachId = p.w().breaches().spawn_breach(6, world::BreachTier::major);
    check(breachId.has_value(), "P21J4: major breach spawned");

    check(worldEnt.object.landClaims[0].darknessThreshold == 100U, "P21J4: major threat = 100");
    check(worldEnt.object.landClaims[0].darknessCycleEndNs > 0ULL, "P21J4: cycle end timestamp populated");

    const server::hub::Bytes encoded = server::rep::encode_land_claim_state(worldEnt, server::rep::View::owner, p.w().clock());
    check(!encoded.empty(), "P21J4: type 3086 encoded non-empty");

    check(p.w().breaches().clear_all() == static_cast<std::size_t>(1), "P21J4: cleared 1 breach");
    check(worldEnt.object.landClaims[0].darknessThreshold == 0U, "P21J4: threat reset to 0");
}

void test_p21j5_schedule_expiration_and_toggle(const Options&) {
    BreachFixture p;
    world::SoloTuning tuning = p.w().solo_tuning();
    tuning.breachesEnabled = true;
    tuning.breachScheduleIntervalSeconds = 60;
    tuning.breachDurationSeconds = 60;
    tuning.breachMaxActive = 2;
    (void)p.w().set_solo_tuning(tuning);

    check(p.w().breaches().rotate_now() == static_cast<std::size_t>(2), "P21J5: rotate fills to maxActive=2");
    check(p.w().breaches().active().size() == static_cast<std::size_t>(2), "P21J5: 2 active breaches");

    const json snap = p.w().breaches().snapshot_json();
    check(snap.at("enabled").get<bool>() == true, "P21J5: snapshot enabled true");
    check(snap.at("activeCount").get<std::size_t>() == static_cast<std::size_t>(2), "P21J5: snapshot activeCount 2");
    check(snap.at("breaches").size() == static_cast<std::size_t>(2), "P21J5: snapshot breaches size 2");

    tuning.breachesEnabled = false;
    (void)p.w().set_solo_tuning(tuning);
    p.w().breaches().tick();
    check(p.w().breaches().active().empty(), "P21J5: breachesEnabled=false clears active breaches");
}


void test_p21j6_solo_tuning_invasion_fields(const Options&) {
    world::SoloTuning vanilla = world::solo_tuning_preset("vanilla");
    check(!vanilla.invasionsEnabled, "P21J6: vanilla invasionsEnabled defaults to false (opt-in)");
    check(vanilla.invasionScheduleIntervalSeconds == 3600U, "P21J6: vanilla interval 3600");
    check(vanilla.invasionDurationSeconds == 900U, "P21J6: vanilla duration 900");
    check(vanilla.invasionWaveCount == 4U, "P21J6: vanilla waveCount 4");
    check(std::fabs(vanilla.invasionEnemyHpMultiplier - 1.0F) < 0.001F, "P21J6: vanilla hp 1.0");
    check(std::fabs(vanilla.invasionEnemyDamageMultiplier - 1.0F) < 0.001F, "P21J6: vanilla dmg 1.0");

    world::SoloTuning balanced = world::solo_tuning_preset("solo-balanced");
    check(!balanced.invasionsEnabled, "P21J6: solo-balanced still opt-in (false)");
    check(balanced.invasionEnemyHpMultiplier < 0.6F, "P21J6: solo-balanced invasion hp scaled down");
    check(balanced.invasionEnemyDamageMultiplier < 0.6F, "P21J6: solo-balanced invasion dmg scaled down");

    world::SoloTuning relaxed = world::solo_tuning_preset("solo-relaxed");
    check(relaxed.invasionEnemyHpMultiplier < balanced.invasionEnemyHpMultiplier, "P21J6: solo-relaxed hp < balanced");

    world::SoloTuning patched = vanilla;
    std::string err;
    const json patch = {
        {"invasionsEnabled", true},
        {"invasionScheduleIntervalSeconds", 600},
        {"invasionDurationSeconds", 300},
        {"invasionWaveCount", 3},
        {"invasionEnemyHpMultiplier", 0.45},
        {"invasionEnemyDamageMultiplier", 0.50},
    };
    check(world::apply_solo_tuning_patch(patch, patched, err), "P21J6: patch applies");
    check(patched.invasionsEnabled, "P21J6: invasionsEnabled patched true");
    check(patched.invasionScheduleIntervalSeconds == 600U, "P21J6: interval patched 600");
    check(patched.invasionDurationSeconds == 300U, "P21J6: duration patched 300");
    check(patched.invasionWaveCount == 3U, "P21J6: waveCount patched 3");

    const json ser = world::solo_tuning_to_json(patched);
    check(ser.at("invasionsEnabled").get<bool>() == true, "P21J6: json invasionsEnabled");
    check(ser.at("invasionWaveCount").get<std::uint32_t>() == 3U, "P21J6: json waveCount");

    world::SoloTuning bad = vanilla;
    check(!world::apply_solo_tuning_patch(json{{"invasionScheduleIntervalSeconds", 10}}, bad, err), "P21J6: reject interval < 300");
    check(!world::apply_solo_tuning_patch(json{{"invasionWaveCount", 0}}, bad, err), "P21J6: reject waveCount 0");
    check(!world::apply_solo_tuning_patch(json{{"invasionWaveCount", 20}}, bad, err), "P21J6: reject waveCount > 8");
}

void test_p21j7_strict_opt_in_and_schedule(const Options&) {
    BreachFixture p;
    world::SoloTuning tuning = p.w().solo_tuning();
    tuning.invasionsEnabled = true;
    tuning.invasionScheduleIntervalSeconds = 300;
    tuning.invasionDurationSeconds = 300;
    tuning.invasionWaveCount = 2;
    (void)p.w().set_solo_tuning(tuning);

    // First tick initializes schedule; advance past interval WITHOUT opting in -> nothing spawns!
    p.w().invasions().tick();
    p.fx.host.clock.advance(std::chrono::seconds(305));
    p.w().invasions().tick();
    check(!p.w().invasions().active().has_value(), "P21J7: no invasion starts when player has not opted in");
    check(p.w().invasions().total_started() == 0ULL, "P21J7: total_started still 0 without opt-in");

    // Now opt in and advance one cycle -> invasion starts automatically on grounded terrain
    check(p.w().invasions().opt_in(kCharacterA), "P21J7: character A opted in");
    check(p.w().invasions().is_opted_in(kCharacterA), "P21J7: is_opted_in true");
    p.fx.host.clock.advance(std::chrono::seconds(305));
    p.w().invasions().tick();
    check(p.w().invasions().active().has_value(), "P21J7: scheduled invasion started for opted-in player");
    check(p.w().invasions().active()->territoryId == 6U, "P21J7: first rotation territory Windsward");
    check(std::fabs(p.w().invasions().active()->position.z - 153.4F) < 2.0F, "P21J7: Windsward invasion anchored on ground");
}

void test_p21j8_invasion_waves_and_victory(const Options&) {
    BreachFixture p;
    world::SoloTuning tuning = p.w().solo_tuning();
    tuning.invasionWaveCount = 2;
    tuning.invasionEnemyHpMultiplier = 0.5F;
    tuning.invasionEnemyDamageMultiplier = 0.5F;
    (void)p.w().set_solo_tuning(tuning);

    const auto id = p.w().invasions().start_invasion(6);
    check(id.has_value(), "P21J8: force-started Windsward invasion");
    check(p.w().invasions().active().has_value(), "P21J8: active invasion present");
    check(p.w().invasions().active()->wave == 1U, "P21J8: starts on wave 1");
    check(p.w().invasions().active()->maxWaves == 2U, "P21J8: 2 waves configured");
    check(!p.w().invasions().active()->spawnedEntities.empty(), "P21J8: wave 1 invaders spawned");

    const world::Entity* firstMob = p.w().find(p.w().invasions().active()->spawnedEntities.front());
    check(firstMob != nullptr && firstMob->creature.invasion, "P21J8: mob flagged as invasion creature");
    check(firstMob->creature.invasionId == *id, "P21J8: mob linked to invasionId");

    world::Entity* player = p.a();
    check(player != nullptr, "P21J8: player exists");

    // Clear Wave 1
    const std::vector<world::EntityId> wave1 = p.w().invasions().active()->spawnedEntities;
    for (const world::EntityId eid : wave1) {
        world::Entity* mob = p.w().find(eid);
        check(mob != nullptr, "P21J8: wave 1 mob exists");
        mob->creature.credit.push_back(world::CreditEntry{player->id, kCharacterA, 100.0F, p.w().clock().now()});
        check(p.w().creatures().hurt(eid, mob->vitals.health + 1000.0F, player->id).error == world::CreatureError::none, "P21J8: wave 1 mob killed");
    }

    check(p.w().invasions().active().has_value(), "P21J8: still active for wave 2");
    check(p.w().invasions().active()->wave == 2U, "P21J8: advanced to wave 2");
    check(p.w().invasions().active()->wavesCleared == 1U, "P21J8: wavesCleared == 1");

    // Clear Wave 2 -> Victory!
    const std::vector<world::EntityId> wave2 = p.w().invasions().active()->spawnedEntities;
    for (const world::EntityId eid : wave2) {
        world::Entity* mob = p.w().find(eid);
        check(mob != nullptr, "P21J8: wave 2 mob exists");
        mob->creature.credit.push_back(world::CreditEntry{player->id, kCharacterA, 100.0F, p.w().clock().now()});
        check(p.w().creatures().hurt(eid, mob->vitals.health + 1000.0F, player->id).error == world::CreatureError::none, "P21J8: wave 2 mob killed");
    }

    check(!p.w().invasions().active().has_value(), "P21J8: invasion finished after final wave");
    check(p.w().invasions().total_won() == 1ULL, "P21J8: total_won incremented");
}

void test_p21j9_native_invasion_rewards(const Options&) {
    BreachFixture p;
    const world::Entity* player = p.a();
    check(player != nullptr, "P21J9: player exists");
    const std::uint64_t coinBefore = player->wallet.coin;
    const std::uint64_t azothBefore = p.w().travel_network().azoth(kCharacterA);

    const world::InvasionRewardSummary rw = p.w().invasions().award_invasion_rewards(kCharacterA, 4U, 65U, 6U);
    check(rw.tier == 4U, "P21J9: tier 4 reward");
    check(rw.xpAwarded > 0, "P21J9: xp awarded");
    check(rw.coinAwarded > 0, "P21J9: coin awarded");
    check(rw.azothAwarded > 0, "P21J9: azoth awarded");
    check(rw.lootTable == "Invasion4Event", "P21J9: tier 4 maps to Invasion4Event");

    player = p.a();
    check(player->wallet.coin > coinBefore, "P21J9: coin increased");
    check(p.w().travel_network().azoth(kCharacterA) > azothBefore, "P21J9: azoth increased");

    check(std::string(world::InvasionManager::reward_table_name(1U)) == "Invasion1Event", "P21J9: tier 1 table");
    check(std::string(world::InvasionManager::reward_table_name(2U)) == "Invasion2Event", "P21J9: tier 2 table");
    check(std::string(world::InvasionManager::reward_table_name(3U)) == "Invasion3Event", "P21J9: tier 3 table");
    check(std::string(world::InvasionManager::reward_table_name(4U)) == "Invasion4Event", "P21J9: tier 4 table");
}

void test_p21j10_timeout_stop_and_opt_out(const Options&) {
    BreachFixture p;
    world::SoloTuning tuning = p.w().solo_tuning();
    tuning.invasionDurationSeconds = 180;
    tuning.invasionWaveCount = 4;
    (void)p.w().set_solo_tuning(tuning);

    check(p.w().invasions().opt_in(kCharacterA), "P21J10: opt_in succeeds");
    const auto id = p.w().invasions().start_invasion(6);
    check(id.has_value(), "P21J10: started invasion");

    // Snapshot JSON reports active invasion and opted-in roster
    const json snap = p.w().invasions().snapshot_json();
    check(snap.at("optedInCount").get<std::size_t>() == 1U, "P21J10: snapshot optedInCount 1");
    check(!snap.at("active").is_null(), "P21J10: snapshot active non-null");

    // Advance past duration -> expires cleanly without crash
    p.fx.host.clock.advance(std::chrono::seconds(185));
    p.w().invasions().tick();
    check(!p.w().invasions().active().has_value(), "P21J10: invasion expired cleanly");
    check(p.w().invasions().total_expired() == 1ULL, "P21J10: total_expired incremented");

    // Start & manual stop + opt_out
    check(p.w().invasions().start_invasion(4).has_value(), "P21J10: started Everfall invasion");
    check(p.w().invasions().stop_invasion(), "P21J10: stop_invasion succeeded");
    check(!p.w().invasions().active().has_value(), "P21J10: active cleared on stop");
    check(p.w().invasions().opt_out(kCharacterA), "P21J10: opt_out succeeded");
    check(!p.w().invasions().is_opted_in(kCharacterA), "P21J10: is_opted_in false");
}

} // namespace

std::vector<Case> phase21j_breaches_cases() {
    return {
        {"P21J1", "SoloTuning breach schedule and scaling fields, presets, and clamping", test_p21j1_solo_tuning_breach_fields},
        {"P21J2", "Scheduled open-world Corrupted Breach spawn, solo scaling, wave progression, and closure", test_p21j2_spawn_scaling_waves_and_closure},
        {"P21J3", "Corrupted Breach closure awards native Darkness loot table, XP, Coin, Azoth, and Standing", test_p21j3_breach_closure_rewards},
        {"P21J4", "LandClaimManager (3086) darknessThreshold & darknessCycleEndNs sync and wire encoding", test_p21j4_land_claim_3086_darkness_sync},
        {"P21J5", "Corrupted Breach schedule rotation, snapshot JSON, and breachesEnabled toggle", test_p21j5_schedule_expiration_and_toggle},
        {"P21J6", "SoloTuning invasion opt-in, schedule, wave count, and solo scaling fields", test_p21j6_solo_tuning_invasion_fields},
        {"P21J7", "Strict opt-in rule: nothing spawns without opted-in online player; spawns once opted in", test_p21j7_strict_opt_in_and_schedule},
        {"P21J8", "Solo-scaled settlement invasion wave progression and victory completion", test_p21j8_invasion_waves_and_victory},
        {"P21J9", "Native Invasion1Event..Invasion4Event loot roots, XP, Coin, Azoth, and Standing rewards", test_p21j9_native_invasion_rewards},
        {"P21J10", "Invasion timeout expiration, admin stop, opt-out, and snapshot JSON", test_p21j10_timeout_stop_and_opt_out},
    };
}

} // namespace soulwarden::backend::tests

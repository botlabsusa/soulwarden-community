// Phase 21S: Mount Races (6044 / 6065) & PvP Reward Track (4913 serializer, OFF pending datasheet extraction).

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#include "gamedata/quest_data.h"
#include "server/hub/wire.h"
#include "server/rep/pvp_messages.h"
#include "server/rep/replication.h"
#include "server/rep/states/state_codecs.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/mission_qg6b_fixture.h"
#include "world/factions.h"
#include "world/mount_races.h"
#include "world/mounts.h"
#include "world/pvp_reward_track.h"
#include "world/world.h"

namespace soulwarden::backend::tests {
namespace {

using missionfix::Factions;
using missionfix::kCharacterA;
using missionfix::kCharacterB;
using server::hub::Reader;
using server::hub::Writer;
using server::rep::View;
using server::rep::encode_item;
using server::rep::encode_pvp_reward_track_state;
using server::rep::encode_quick_course_state;
using server::rep::kPvpRewardTrackSlot;
using server::rep::kQuickCourseSlot;
using server::rep::kTypeOnQuickCourseEnded;
using server::rep::kTypePvpRewardTrackState;
using server::rep::kTypeQuickCourseState;
using server::rep::kTypeRequestPurchasePvpReward;
using server::rep::kTypeRequestResetPvpRewardTrack;
using server::rep::player_codecs;
using server::rep::quick_course_ended_body;
using server::rep::read_pvp_purchase_reward_request;
using server::rep::read_quick_course_ended;
using world::ComponentKey;
using world::Entity;
using world::MountRacePoint;

std::filesystem::path p21s_gamedata_dir() {
    if (const char* fromEnv = std::getenv("SOULWARDEN_GAMEDATA_DIR"); fromEnv != nullptr && *fromEnv != 0) {
        return fromEnv;
    }
    const char* home = std::getenv("HOME");
    return std::filesystem::path(home != nullptr ? home : "") / ".local/share/soulwarden/gamedata";
}

// P21S1: Mount race start, checkpoints, finish, best time, splits, and real 26-course catalog (excluding MountRace_ScaleTest_*).
void test_p21s1_mount_race_lifecycle_and_catalog(const Options&) {
    Factions fx;
    fx.start_factions();
    const std::filesystem::path dir = p21s_gamedata_dir();
    if (std::filesystem::exists(dir / "quest-data.json")) {
        check(fx.host.quests.load((dir / "quest-data.json").string()), "P21S1: real quest-data.json loads");
        const auto courses = world::load_mount_race_courses(fx.host.world);
        check(courses.size() == 26U, "P21S1: exactly 26 real MountRace courses loaded");
        check(world::find_mount_race_course(fx.host.world, "EF_Tour_0").has_value(), "P21S1: EF_Tour_0 found");
        check(world::find_mount_race_course(fx.host.world, "EW_Rally_2").has_value(), "P21S1: EW_Rally_2 found");
        for (const char* devId : {"MountRace_ScaleTest_1", "MountRace_ScaleTest_1_Short",
                                  "MountRace_ScaleTest_2", "MountRace_ScaleTest_2_Short"}) {
            check(world::is_dev_scale_test_mount_race(devId), std::string("P21S1: dev scale-test identified: ") + devId);
            check(!world::find_mount_race_course(fx.host.world, devId).has_value(),
                  std::string("P21S1: dev scale-test excluded: ") + devId);
        }
    }

    Entity* player = fx.entity(kCharacterA);
    check(player != nullptr, "P21S1: player A exists");
    if (player == nullptr) {
        return;
    }

    const auto devStart = world::start_mount_race(fx.host.world, *player, "MountRace_ScaleTest_1", 1000ULL);
    check(!devStart.ok, "P21S1: starting dev scale-test race is refused");

    const std::vector<MountRacePoint> track = {
        {1000.0F, 1000.0F},
        {1200.0F, 1000.0F},
        {1400.0F, 1100.0F},
        {1600.0F, 1000.0F},
    };

    // Run 1: 15,000 ms total
    player->position = {1000.0F, 1000.0F, 50.0F};
    const auto started = world::start_mount_race(fx.host.world, *player, "EF_Tour_0", 10000ULL, &track);
    check(started.ok, "P21S1: start_mount_race succeeds");
    check(started.checkpointCount == 4U, "P21S1: 4 checkpoints");
    check(player->quickCourse.activeRaceSection.size() == 1U
              && player->quickCourse.activeRaceSection.at(started.courseCrc) == 0U,
          "P21S1: section 0 replicated on start");

    player->position = {1050.0F, 1000.0F, 50.0F};
    check(!world::tick_mount_race(fx.host.world, *player, 12000ULL).has_value(), "P21S1: mid-leg does not finish");
    check(player->quickCourse.activeRaceSection.at(started.courseCrc) == 0U, "P21S1: still section 0");

    player->position = {1200.0F, 1000.0F, 50.0F};
    check(!world::tick_mount_race(fx.host.world, *player, 15000ULL).has_value(), "P21S1: CP1 advances section");
    check(player->quickCourse.activeRaceSection.at(started.courseCrc) == 1U, "P21S1: section 1 replicated");

    player->position = {1400.0F, 1100.0F, 50.0F};
    check(!world::tick_mount_race(fx.host.world, *player, 20000ULL).has_value(), "P21S1: CP2 advances section");
    check(player->quickCourse.activeRaceSection.at(started.courseCrc) == 2U, "P21S1: section 2 replicated");

    player->position = {1600.0F, 1000.0F, 50.0F};
    const auto finished1 = world::tick_mount_race(fx.host.world, *player, 25000ULL);
    check(finished1.has_value() && finished1->succeeded, "P21S1: finish event emitted with succeeded=true");
    check(finished1 && finished1->elapsedMs == 15000ULL, "P21S1: elapsed 15000 ms");
    check(finished1 && finished1->newBestTime, "P21S1: first finish sets newBestTime");
    check(finished1 && finished1->splitsMs.size() == 3U && finished1->splitsMs[0] == 5000ULL
              && finished1->splitsMs[1] == 10000ULL && finished1->splitsMs[2] == 15000ULL,
          "P21S1: splits recorded accurately");
    check(player->quickCourse.activeRaceSection.empty(), "P21S1: activeRaceSection cleared on finish");
    check(player->quickCourse.bestTimesMs.at(started.courseId) == 15000ULL, "P21S1: best time recorded");
    check(player->quickCourse.completions == 1U, "P21S1: completions == 1");

    // Run 2: faster run (11,000 ms) beats best time
    player->position = {1000.0F, 1000.0F, 50.0F};
    const auto started2 = world::start_mount_race(fx.host.world, *player, "EF_Tour_0", 30000ULL, &track);
    check(started2.ok, "P21S1: second run starts");
    player->position = {1200.0F, 1000.0F, 50.0F};
    (void)world::tick_mount_race(fx.host.world, *player, 33000ULL);
    player->position = {1400.0F, 1100.0F, 50.0F};
    (void)world::tick_mount_race(fx.host.world, *player, 37000ULL);
    player->position = {1600.0F, 1000.0F, 50.0F};
    const auto finished2 = world::tick_mount_race(fx.host.world, *player, 41000ULL);
    check(finished2 && finished2->succeeded && finished2->newBestTime && finished2->elapsedMs == 11000ULL,
          "P21S1: faster second run updates best time");
    check(player->quickCourse.bestTimesMs.at(started.courseId) == 11000ULL, "P21S1: best time updated to 11000 ms");
    check(player->quickCourse.completions == 2U, "P21S1: completions == 2");

    // Run 3: slower run (18,000 ms) keeps 11,000 ms best time
    player->position = {1000.0F, 1000.0F, 50.0F};
    (void)world::start_mount_race(fx.host.world, *player, "EF_Tour_0", 50000ULL, &track);
    player->position = {1200.0F, 1000.0F, 50.0F};
    (void)world::tick_mount_race(fx.host.world, *player, 56000ULL);
    player->position = {1400.0F, 1100.0F, 50.0F};
    (void)world::tick_mount_race(fx.host.world, *player, 62000ULL);
    player->position = {1600.0F, 1000.0F, 50.0F};
    const auto finished3 = world::tick_mount_race(fx.host.world, *player, 68000ULL);
    check(finished3 && finished3->succeeded && !finished3->newBestTime, "P21S1: slower run does not overwrite best time");
    check(player->quickCourse.bestTimesMs.at(started.courseId) == 11000ULL, "P21S1: best time remains 11000 ms");

    // Abandon race clears state
    player->position = {1000.0F, 1000.0F, 50.0F};
    (void)world::start_mount_race(fx.host.world, *player, "EF_Tour_0", 70000ULL, &track);
    const auto abandoned = world::abandon_mount_race(fx.host.world, *player, "manual_cancel");
    check(abandoned.has_value() && !abandoned->succeeded, "P21S1: abandon emits failed end event");
    check(player->quickCourse.activeRaceSection.empty(), "P21S1: abandon clears activeRaceSection");
    check(!world::active_mount_race(fx.host.world, player->id).has_value(), "P21S1: no active race after abandon");
}

// P21S2: Existing quest course loop (quests.cpp advance_courses) timing hook + 6044 state.
void test_p21s2_quest_course_loop_timing_hook(const Options&) {
    Factions fx;
    fx.start_factions();
    const std::filesystem::path dir = p21s_gamedata_dir();
    if (!std::filesystem::exists(dir / "quest-data.json")
        || !std::filesystem::exists(dir / "poi-data.json")
        || !std::filesystem::exists(dir / "interaction-data.json")) {
        note("P21S2: real gamedata not present; skipping real-course quest loop check");
        return;
    }

    check(fx.host.quests.load((dir / "quest-data.json").string()), "P21S2: quest-data.json loads");
    check(fx.host.pois.load((dir / "poi-data.json").string()), "P21S2: poi-data.json loads");
    check(fx.host.interactions.load((dir / "interaction-data.json").string()), "P21S2: interaction-data.json loads");

    Entity* player = fx.entity(kCharacterA);
    check(player != nullptr, "P21S2: player A exists");
    if (player == nullptr) {
        return;
    }

    check(fx.host.world.mounts().unlock(kCharacterA, "Mount_Horse_Moonshadow", "Moonshadow", "Horse").ok(),
          "P21S2: unlock mount");
    check(fx.host.world.mounts().summon(kCharacterA).ok(), "P21S2: summon mount");
    check(fx.host.world.mounts().is_mounted(kCharacterA), "P21S2: player is mounted");

    const auto course = world::find_mount_race_course(fx.host.world, "EF_Tour_1");
    check(course.has_value() && course->checkpoints.size() >= 2U, "P21S2: EF_Tour_1 has >= 2 checkpoints");
    if (!course) {
        return;
    }

    const auto granted = fx.host.world.quests().grant(*player, "EF_Tour_1", "test", 0U);
    if (granted.ok()) {
        // Start at checkpoint 0, then ride smoothly in <= 150 m steps so advance_courses does not cancel as a >400 m jump.
        player->position = {course->checkpoints[0].x, course->checkpoints[0].y, 50.0F};
        player->positionEstimated = false;
        fx.host.world.quests().moved(*player);
        fx.host.clock.advance(std::chrono::seconds(1));
        fx.host.world.tick();
        for (std::size_t i = 1; i < course->checkpoints.size(); ++i) {
            const float x0 = player->position.x;
            const float y0 = player->position.y;
            const float x1 = course->checkpoints[i].x;
            const float y1 = course->checkpoints[i].y;
            const float dist = std::hypot(x1 - x0, y1 - y0);
            const int steps = std::max(1, static_cast<int>(std::ceil(dist / 150.0F)));
            for (int step = 1; step <= steps; ++step) {
                const float t = static_cast<float>(step) / static_cast<float>(steps);
                player->position = {x0 + (x1 - x0) * t, y0 + (y1 - y0) * t, 50.0F};
                player->positionEstimated = false;
                fx.host.world.quests().moved(*player);
                fx.host.clock.advance(std::chrono::seconds(2));
                fx.host.world.tick();
            }
        }
        check(player->quickCourse.completions >= 1U,
              "P21S2: advance_courses completed course and updated quickCourse completions");
        check(player->quickCourse.bestTimesMs.count("EF_Tour_1") == 1U
                  && player->quickCourse.bestTimesMs.at("EF_Tour_1") > 0ULL,
              "P21S2: advance_courses recorded best time for EF_Tour_1");
        check(player->quickCourse.activeRaceSection.empty(),
              "P21S2: advance_courses cleared activeRaceSection on finish");
    } else {
        note("P21S2: EF_Tour_1 grant gated by achievement; verified course lookup and mounted state");
        check(course->parTimeMs >= 30000ULL, "P21S2: course par time computed");
    }
}

// P21S3: Type 6044 serializer round-trip & RPC 6065 encode/parse round-trip.
void test_p21s3_6044_serializer_and_6065_parse(const Options&) {
    Factions fx;
    fx.start_factions();
    Entity* player = fx.entity(kCharacterA);
    check(player != nullptr, "P21S3: player A exists");
    if (player == nullptr) {
        return;
    }

    check(kQuickCourseSlot == 38U, "P21S3: QuickCourse slot is 38");
    check(kTypeQuickCourseState == 6044U, "P21S3: QuickCourse state type is 6044");
    check(kTypeOnQuickCourseEnded == 6065U, "P21S3: QuickCourse end RPC type is 6065");

    player->quickCourse.activeRaceSection.clear();
    player->quickCourse.activeRaceSection[0x11223344U] = 2U;
    player->quickCourse.activeRaceSection[0xAABBCCDDU] = 1U;
    fx.host.world.touch(player->id, ComponentKey::quickCourse);

    const auto ownerBytes = encode_quick_course_state(*player, View::owner, fx.host.world.clock());
    check(!ownerBytes.empty(), "P21S3: owner receives 6044 bytes");
    check(encode_quick_course_state(*player, View::observer, fx.host.world.clock()).empty(),
          "P21S3: observer receives no 6044 bytes");

    Reader rd(ownerBytes);
    check(rd.u8() == 0x01U, "P21S3: 6044 group mask == 0x01");
    check(rd.u8() == 0x01U, "P21S3: 6044 group 0 field 0 mask == 0x01");
    check(rd.size() == 0U, "P21S3: 6044 changes == 0 (full snapshot)");
    check(rd.u8() == 1U, "P21S3: 6044 hasVersion == 1");
    const std::uint64_t version = rd.size64();
    check(version >= 1ULL, "P21S3: 6044 version >= 1");
    check(rd.size() == 2U, "P21S3: 6044 map count == 2");
    check(rd.u32() == 0x11223344U && rd.u8() == 2U, "P21S3: 6044 entry 0 matches");
    check(rd.u32() == 0xAABBCCDDU && rd.u8() == 1U, "P21S3: 6044 entry 1 matches");
    check(rd.ok() && rd.left() == 0U, "P21S3: 6044 decoded with 0 trailing bytes");

    const auto okBody = quick_course_ended_body(0x1020304050607080ULL, 0x0102030405060708ULL, 0xCAFEBABEU, true);
    check(okBody.size() == 21U, "P21S3: 6065 body is 21 bytes");
    const auto parsedOk = read_quick_course_ended(okBody);
    check(parsedOk.has_value(), "P21S3: 6065 succeeded parses");
    check(parsedOk && parsedOk->call.target == 0x1020304050607080ULL && parsedOk->call.entity == 0x0102030405060708ULL
              && parsedOk->courseCrc == 0xCAFEBABEU && parsedOk->succeeded,
          "P21S3: 6065 succeeded fields match");

    const auto failBody = quick_course_ended_body(1ULL, 2ULL, 0x12345678U, false);
    const auto parsedFail = read_quick_course_ended(failBody);
    check(parsedFail.has_value() && !parsedFail->succeeded && parsedFail->courseCrc == 0x12345678U,
          "P21S3: 6065 failed parses");

    auto badFlag = failBody;
    badFlag.back() = 2U;
    check(!read_quick_course_ended(badFlag).has_value(), "P21S3: 6065 rejects flag > 1");
    std::vector<std::uint8_t> shortBody(20U, 0U);
    check(!read_quick_course_ended(shortBody).has_value(), "P21S3: 6065 rejects truncated body");
}

// P21S4: Type 4913 PvP Reward Track serializer round-trip, 4932 RPC parse, and claim/reset unit logic.
void test_p21s4_pvp_4913_serializer_roundtrip(const Options&) {
    Factions fx;
    fx.start_factions();
    const std::filesystem::path dir = p21s_gamedata_dir();
    if (std::filesystem::exists(dir / "item-catalog.json")) {
        check(fx.host.catalog.load((dir / "item-catalog.json").string()), "P21S4: item-catalog.json loads");
    }
    Entity* player = fx.entity(kCharacterA);
    check(player != nullptr, "P21S4: player A exists");
    if (player == nullptr) {
        return;
    }

    check(kPvpRewardTrackSlot == 34U, "P21S4: PvP Reward Track slot is 34");
    check(kTypePvpRewardTrackState == 4913U, "P21S4: PvP Reward Track state type is 4913");
    check(kTypeRequestPurchasePvpReward == 4932U, "P21S4: purchase RPC type is 4932");
    check(kTypeRequestResetPvpRewardTrack == 4910U, "P21S4: reset RPC type is 4910");

    world::sync_pvp_reward_track(fx.host.world, *player);
    check(player->pvpRewardTrack.pvpXpRank == 0U, "P21S4: initial rank 0");
    check(player->pvpRewardTrack.rolledRewards.size() == 9U, "P21S4: 9 rolled rewards");
    check(world::pvp_track_unlocked_checkpoints(*player) == 0U, "P21S4: 0 checkpoints at 0 XP");
    check(!world::claim_pvp_track_reward(fx.host.world, *player, 0U, 0U, 0U).ok, "P21S4: locked checkpoint rejected");

    player->faction.pvpXp = 4000ULL;
    player->faction.azothSalt = 1500ULL;
    player->pvpRewardTrack.rolledRewards[1].azothSaltCost = 1000U;
    check(world::pvp_track_unlocked_checkpoints(*player) == 1U, "P21S4: 1 checkpoint unlocked at 4000 XP");
    const std::uint32_t targetEntryId = player->pvpRewardTrack.rolledRewards[1].entryId;
    const auto claimed = world::claim_pvp_track_reward(fx.host.world, *player, 0U, 1U, targetEntryId);
    check(claimed.ok, "P21S4: claim checkpoint 0 choice 1 succeeds");
    check(claimed.azothSaltSpent == 1000U && player->faction.azothSalt == 500ULL,
          "P21S4: Azoth Salt deducted correctly");
    check(!world::claim_pvp_track_reward(fx.host.world, *player, 0U, 2U, 0U).ok,
          "P21S4: double-claim same checkpoint rejected");
    check(!world::reset_pvp_reward_track(fx.host.world, *player).ok,
          "P21S4: reset before checkpoint 3 rejected");

    const auto ownerBytes = encode_pvp_reward_track_state(*player, View::owner, fx.host.world.clock());
    check(!ownerBytes.empty(), "P21S4: owner gets 4913 bytes");
    check(encode_pvp_reward_track_state(*player, View::observer, fx.host.world.clock()).empty(),
          "P21S4: observer gets no 4913 bytes");

    Reader rd(ownerBytes);
    check(rd.u8() == 0x06U, "P21S4: 4913 group mask == 0x06 (groups 1 and 2)");
    check(rd.u8() == 0x01U, "P21S4: group 1 field 0 mask == 0x01");
    check(rd.u16() == 0U, "P21S4: m_pvpXpRank == 0");
    check(rd.u8() == 0x03U, "P21S4: group 2 fields 0 and 1 mask == 0x03");

    check(rd.size() == 0U, "P21S4: m_rolledRewards changes == 0");
    check(rd.u8() == 1U, "P21S4: m_rolledRewards hasVersion == 1");
    check(rd.size64() >= 1ULL, "P21S4: m_rolledRewards version >= 1");
    check(rd.size() == 9U, "P21S4: m_rolledRewards count == 9");
    bool allItemsMatched = true;
    for (std::size_t i = 0; i < 9U; ++i) {
        const auto& expected = player->pvpRewardTrack.rolledRewards[i];
        const std::uint32_t entryId = rd.u32();
        const std::uint32_t saltCost = rd.u32();
        const auto expectedItemBytes = encode_item(&expected.item, 501U, world::sync::kLoad);
        const auto wireItemBytes = rd.raw(expectedItemBytes.size());
        const std::uint8_t rewardType = rd.u8();
        if (entryId != expected.entryId || saltCost != expected.azothSaltCost
            || wireItemBytes.size() != expectedItemBytes.size()
            || !std::equal(wireItemBytes.begin(), wireItemBytes.end(), expectedItemBytes.begin())
            || rewardType != expected.rewardType) {
            allItemsMatched = false;
            break;
        }
    }
    check(allItemsMatched, "P21S4: all 9 m_rolledRewards elements round-trip byte-for-byte");

    check(rd.size() == 0U, "P21S4: m_selectedRewards changes == 0");
    check(rd.u8() == 1U, "P21S4: m_selectedRewards hasVersion == 1");
    check(rd.size64() >= 1ULL, "P21S4: m_selectedRewards version >= 1");
    check(rd.size() == 1U, "P21S4: m_selectedRewards count == 1");
    check(rd.u8() == 1U, "P21S4: m_selectedRewards[0] == 1");
    check(rd.ok() && rd.left() == 0U, "P21S4: 4913 decoded with 0 trailing bytes");

    player->faction.pvpXp = 10000ULL;
    const auto reset = world::reset_pvp_reward_track(fx.host.world, *player);
    check(reset.ok && reset.newRank == 1U && player->pvpRewardTrack.selectedRewards.empty(),
          "P21S4: explicit reset at CP3 advances rank to 1 and clears selections");

    Writer w;
    w.u64(0x1111222233334444ULL);
    w.u64(0x5555666677778888ULL);
    w.u8(2U);
    w.u32(1U);
    w.u32(42U);
    const auto req = read_pvp_purchase_reward_request(w.data());
    check(req.has_value() && req->call.target == 0x1111222233334444ULL && req->call.entity == 0x5555666677778888ULL
              && req->checkpoint == 2U && req->choiceIndex == 1U && req->entryId == 42U,
          "P21S4: 4932 RequestPurchaseReward parses cleanly");
    std::vector<std::uint8_t> bad4932(10U, 0U);
    check(!read_pvp_purchase_reward_request(bad4932).has_value(), "P21S4: 4932 rejects wrong length");
}

// P21S5: Unflagged players stay immune to PvP.
void test_p21s5_unflagged_players_immune_to_pvp(const Options&) {
    Factions fx;
    fx.start_factions();
    Entity* a = fx.entity(kCharacterA);
    Entity* b = fx.entity(kCharacterB);
    check(a != nullptr && b != nullptr, "P21S5: players A and B exist");
    if (a == nullptr || b == nullptr) {
        return;
    }

    a->position = {5000.0F, 5000.0F, 50.0F};
    b->position = {5005.0F, 5000.0F, 50.0F};

    a->faction.pvpFlag = false;
    b->faction.pvpFlag = false;
    check(!world::Factions::are_hostile(*a, *b) && !fx.host.world.factions().can_attack_player(*a, *b),
          "P21S5: neither flagged -> immune");

    a->faction.pvpFlag = true;
    b->faction.pvpFlag = false;
    check(!world::Factions::are_hostile(*a, *b) && !fx.host.world.factions().can_attack_player(*a, *b),
          "P21S5: attacker flagged, target unflagged -> target immune");
    check(!world::Factions::are_hostile(*b, *a) && !fx.host.world.factions().can_attack_player(*b, *a),
          "P21S5: unflagged attacker cannot attack flagged target");

    a->faction.pvpFlag = true;
    b->faction.pvpFlag = true;
    check(world::Factions::are_hostile(*a, *b) && fx.host.world.factions().can_attack_player(*a, *b),
          "P21S5: both flagged in opposing factions -> hostile");
}

// P21S6: No change to existing player replication when PvP reward track is off.
void test_p21s6_no_replication_change_when_pvp_track_off(const Options&) {
    check(!world::kEnablePvpRewardTrackReplication, "P21S6: kEnablePvpRewardTrackReplication is false");
    bool hasPvpTrackCodec = false;
    bool hasQuickCourseCodec = false;
    for (const auto& codec : player_codecs()) {
        if (codec.key == ComponentKey::pvpRewardTrack || codec.slot == kPvpRewardTrackSlot
            || codec.type == kTypePvpRewardTrackState) {
            hasPvpTrackCodec = true;
        }
        if (codec.key == ComponentKey::quickCourse && codec.slot == kQuickCourseSlot
            && codec.type == kTypeQuickCourseState && codec.ownerOnly && codec.afterObjectivesEnable) {
            hasQuickCourseCodec = true;
        }
    }
    check(!hasPvpTrackCodec, "P21S6: slot 34 / type 4913 absent from player_codecs() while PvP track is off");
    check(hasQuickCourseCodec, "P21S6: slot 38 / type 6044 registered owner-only afterObjectivesEnable");
}

} // namespace

std::vector<Case> phase21s_pvp_track_mount_races_cases() {
    return {
        {"P21S1", "Mount race start, checkpoints, finish, best time, splits & 26 real courses",
         test_p21s1_mount_race_lifecycle_and_catalog},
        {"P21S2", "Mount race timing hooked into existing quest course loop (advance_courses)",
         test_p21s2_quest_course_loop_timing_hook},
        {"P21S3", "Mount race 6044 serializer & 6065 RPC encode/parse round-trip",
         test_p21s3_6044_serializer_and_6065_parse},
        {"P21S4", "PvP reward track 4913 serializer round-trip, 4932 parse & claim/reset unit logic",
         test_p21s4_pvp_4913_serializer_roundtrip},
        {"P21S5", "Unflagged players remain immune to PvP attacks",
         test_p21s5_unflagged_players_immune_to_pvp},
        {"P21S6", "No change to existing player replication while PvP reward track is off",
         test_p21s6_no_replication_change_when_pvp_track_off},
    };
}

} // namespace soulwarden::backend::tests

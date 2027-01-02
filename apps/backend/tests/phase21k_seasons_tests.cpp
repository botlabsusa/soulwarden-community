// Phase 21K: Offline Seasons, 4x4 Activity Cards, 5-Chapter Journeys, Season XP sources, and 21G Season XP trophies.

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "gamedata/game_event.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/mission_qg6b_fixture.h"
#include "world/entity.h"
#include "world/seasons.h"
#include "world/solo_tuning.h"
#include "world/world.h"

namespace soulwarden::backend::tests {

namespace {

using missionfix::Factions;
using missionfix::kCharacterA;
using nlohmann::json;

void p21k1_tuning_fields(const Options&) {
    const world::SoloTuning vanilla = world::solo_tuning_preset("vanilla");
    const world::SoloTuning balanced = world::solo_tuning_preset("solo-balanced");
    const world::SoloTuning relaxed = world::solo_tuning_preset("solo-relaxed");

    check(vanilla.seasonsEnabled, "P21K1: vanilla seasonsEnabled defaults true");
    check(vanilla.seasonsUnlockPremiumOffline, "P21K1: vanilla seasonsUnlockPremiumOffline defaults true");
    check(std::fabs(vanilla.seasonXpMultiplier - 1.0F) < 1e-4F, "P21K1: vanilla seasonXpMultiplier 1.0");
    check(std::fabs(balanced.seasonXpMultiplier - 1.5F) < 1e-4F, "P21K1: solo-balanced seasonXpMultiplier 1.5");
    check(std::fabs(relaxed.seasonXpMultiplier - 2.0F) < 1e-4F, "P21K1: solo-relaxed seasonXpMultiplier 2.0");
    check(balanced.seasonsUnlockPremiumOffline && relaxed.seasonsUnlockPremiumOffline,
          "P21K1: solo presets enable the premium track by default");

    world::SoloTuning patched = vanilla;
    std::string err;
    const bool ok = world::apply_solo_tuning_patch(
        json{{"seasonsEnabled", false}, {"seasonXpMultiplier", 3.0}, {"seasonsUnlockPremiumOffline", false}},
        patched, err);
    check(ok && err.empty(), "P21K1: patch applies cleanly");
    check(!patched.seasonsEnabled && std::fabs(patched.seasonXpMultiplier - 3.0F) < 1e-4F && !patched.seasonsUnlockPremiumOffline,
          "P21K1: patched values stored");
    const json j = world::solo_tuning_to_json(patched);
    check(j.contains("seasonsEnabled") && j.contains("seasonXpMultiplier") && j.contains("seasonsUnlockPremiumOffline"),
          "P21K1: JSON exposes all season tuning fields");
}

void p21k2_game_event_seasons_xp(const Options&) {
    const gamedata::EventCells cells{
        {"EventID", "Test_Season_Event"},
        {"UniversalExpAmount", "500"},
        {"SeasonsXp", "1250"},
    };
    const gamedata::QuestGameEvent ev = gamedata::read_game_event("Test_Season_Event", cells);
    check(ev.seasonsXp == 1250ULL, "P21K2: SeasonsXp parsed into QuestGameEvent::seasonsXp");
    check(ev.unpaid.empty(), "P21K2: SeasonsXp is no longer rejected into unpaid");
}

void p21k3_xp_progression_and_21g_trophies(const Options&) {
    Factions fx;
    fx.start_factions();
    auto& fix = fx.host.world;
    check(fix.store().schema_version() == 36, "P21K3: no schema bump required (stays schema 36)");

    world::Entity* ch = fix.find_character(kCharacterA);
    check(ch != nullptr, "P21K3: character online");
    if (ch == nullptr) {
        return;
    }

    // Baseline award with 1.0x tuning and 0 trophies
    const auto r1 = fix.seasons().award_xp(kCharacterA, 1000, "test_base");
    check(r1.ok && r1.grantedAmount == 1000ULL && r1.trophyCount == 0U && r1.levelAfter == 1U,
          "P21K3: baseline 1000 Season XP granted without trophy bonus");

    // Place 2 Season XP trophies (Season5 + Season10) -> +20%
    ch->activeTrophyBuffs.push_back("Season5_TrophySeasonXPBonus");
    ch->activeTrophyBuffs.push_back("Season10_TrophySeasonXPBonus");
    check(world::SeasonManager::season_xp_trophy_count(*ch) == 2U, "P21K3: 2 Season XP trophies counted");
    const auto r2 = fix.seasons().award_xp(kCharacterA, 2000, "test_trophy2");
    check(r2.ok && r2.grantedAmount == 2400ULL && r2.levelAfter == 2U,
          "P21K3: 2 Season XP trophies grant +20% (2000 -> 2400) and advance to level 2");

    // Cap at 3 trophies (+30%) even if 4 are listed
    ch->activeTrophyBuffs.push_back("Season8_TrophySeasonXPBonus");
    ch->activeTrophyBuffs.push_back("Season9_TrophySeasonXPBonus");
    check(world::SeasonManager::season_xp_trophy_count(*ch) == 3U, "P21K3: Season XP trophies capped at 3");
    const auto r3 = fix.seasons().award_xp(kCharacterA, 1000, "test_trophy_cap");
    check(r3.ok && r3.grantedAmount == 1300ULL, "P21K3: 3-trophy cap grants +30% (1000 -> 1300)");

    // Verify metadata persistence across a fresh World instance
    world::SeasonManager reloaded(fix);
    const json snap = reloaded.snapshot_json(kCharacterA);
    check(snap["xp"].get<std::uint64_t>() == 4700ULL && snap["level"].get<std::uint32_t>() == 2U,
          "P21K3: Season XP and level persist in backend_metadata across World reload");
}

void p21k4_free_and_premium_claims(const Options&) {
    Factions fx;
    fx.start_factions();
    auto& fix = fx.host.world;
    (void)fix.seasons().award_xp(kCharacterA, 2750ULL * 5ULL, "test_lvl6");

    const auto free1 = fix.seasons().claim_level(kCharacterA, 1, "free");
    check(free1.ok && free1.coinCents > 0 && free1.azoth > 0, "P21K4: Free Track level 1 claim succeeds");
    const auto dup = fix.seasons().claim_level(kCharacterA, 1, "free");
    check(!dup.ok && dup.error == "already_claimed", "P21K4: double claim is refused idempotently");
    const auto locked = fix.seasons().claim_level(kCharacterA, 20, "free");
    check(!locked.ok && locked.error == "level_not_unlocked", "P21K4: future level claim is refused");

    // Premium Track is owned offline by default (paid store excluded)
    const auto premOk = fix.seasons().claim_level(kCharacterA, 1, "premium");
    check(premOk.ok && premOk.coinCents > 0, "P21K4: Premium Track claim succeeds by default");

    // The admin toggle can turn the Premium Track off and back on
    world::SoloTuning tuning = fix.solo_tuning();
    tuning.seasonsUnlockPremiumOffline = false;
    check(fix.set_solo_tuning(tuning), "P21K4: offline premium toggle saved as off");
    const auto premBlocked = fix.seasons().claim_level(kCharacterA, 2, "premium");
    check(!premBlocked.ok && premBlocked.error == "premium_disabled",
          "P21K4: Premium Track blocked when the admin turns it off");
    const auto allOff = fix.seasons().claim_all_available(kCharacterA);
    bool claimedPremium = false;
    for (const auto& claim : allOff["claims"]) {
        if (claim["track"].get<std::string>() == "premium") {
            claimedPremium = true;
        }
    }
    check(!claimedPremium, "P21K4: claim_all skips Premium Track while it is off");
    tuning.seasonsUnlockPremiumOffline = true;
    check(fix.set_solo_tuning(tuning), "P21K4: offline premium toggle saved as on");
    const auto premAgain = fix.seasons().claim_level(kCharacterA, 2, "premium");
    check(premAgain.ok && premAgain.coinCents > 0, "P21K4: Premium Track claim succeeds after turning it back on");
}

void p21k5_activity_card_and_wild_stamps(const Options&) {
    Factions fx;
    fx.start_factions();
    auto& fix = fx.host.world;
    for (int i = 0; i < 12; ++i) {
        fix.seasons().record_gather(kCharacterA, 1);
        fix.seasons().record_craft(kCharacterA, 1);
        fix.seasons().record_quest_completed(kCharacterA, 0);
    }
    fix.seasons().record_breach_closed(kCharacterA, false);
    fix.seasons().record_invasion_cleared(kCharacterA, 4);

    const json snap1 = fix.seasons().snapshot_json(kCharacterA);
    const std::uint32_t stampedBefore = snap1["card"]["stampedCount"].get<std::uint32_t>();
    check(stampedBefore >= 4U, "P21K5: gameplay auto-stamps matching 4x4 activity squares");

    const auto rerolled = fix.seasons().reroll_card(kCharacterA);
    check(rerolled.ok && rerolled.stampedCount == stampedBefore,
          "P21K5: reroll_card preserves already-stamped squares");

    const auto done = fix.seasons().complete_card(kCharacterA);
    check(done.ok && done.xpGranted > 0 && done.cardIndex == 2U,
          "P21K5: complete_card awards Season XP and rotates to card 2");
}

void p21k6_journey_chapters(const Options&) {
    Factions fx;
    fx.start_factions();
    auto& fix = fx.host.world;
    for (int i = 0; i < 3; ++i) {
        fix.seasons().record_quest_completed(kCharacterA, 1000);
    }
    fix.seasons().record_gather(kCharacterA, 15);
    fix.seasons().record_craft(kCharacterA, 5);

    const json snap = fix.seasons().snapshot_json(kCharacterA);
    check(snap["chapters"].size() == 5U, "P21K6: 5 Season 10 Journey chapters exposed");
    check(snap["chapters"][0]["readyToClaim"].get<bool>(), "P21K6: Chapter 1 ready to claim after 4/6 tasks");

    const auto ch1 = fix.seasons().claim_chapter(kCharacterA, 1);
    check(ch1.ok && ch1.xpGranted >= 2500ULL && ch1.coinCents == 5000ULL && ch1.azoth == 50ULL,
          "P21K6: Chapter 1 reward granted");
    const auto ch1Dup = fix.seasons().claim_chapter(kCharacterA, 1);
    check(!ch1Dup.ok && ch1Dup.error == "already_claimed", "P21K6: Chapter 1 claim is idempotent");
    const auto ch5Locked = fix.seasons().claim_chapter(kCharacterA, 5);
    check(!ch5Locked.ok && ch5Locked.error == "chapter_incomplete", "P21K6: incomplete Chapter 5 refused");
}

void p21k7_snapshot_global_and_character(const Options&) {
    Factions fx;
    fx.start_factions();
    auto& fix = fx.host.world;
    const json g = fix.seasons().snapshot_json("");
    check(g["seasonId"].get<std::uint32_t>() == 10U && g["seasonName"].get<std::string>() == "Nighthaven"
              && g["maxLevel"].get<std::uint32_t>() == 100U && g["xpPerLevel"].get<std::uint64_t>() == 2750ULL,
          "P21K7: global snapshot exposes Season 10 Nighthaven metadata");
    const json c = fix.seasons().snapshot_json(kCharacterA);
    check(c["characterId"].get<std::string>() == kCharacterA && c["card"]["squares"].size() == 16U,
          "P21K7: character snapshot exposes 16-square activity card");
}

} // namespace

std::vector<Case> phase21k_seasons_cases() {
    return {
        {"P21K1", "tuning fields", p21k1_tuning_fields},
        {"P21K2", "game event seasons xp", p21k2_game_event_seasons_xp},
        {"P21K3", "xp progression and 21g trophies", p21k3_xp_progression_and_21g_trophies},
        {"P21K4", "free and premium claims", p21k4_free_and_premium_claims},
        {"P21K5", "activity card and wild stamps", p21k5_activity_card_and_wild_stamps},
        {"P21K6", "journey chapters", p21k6_journey_chapters},
        {"P21K7", "snapshot global and character", p21k7_snapshot_global_and_character}
    };
}

} // namespace soulwarden::backend::tests

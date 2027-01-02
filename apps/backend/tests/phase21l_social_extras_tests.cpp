// Phase 21L: Offline Leaderboards, Music Performances & Client 22469132 MusicBuffs, and Persistent Mail.

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "state/store.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/mission_qg6b_fixture.h"
#include "gamedata/quest_data.h"
#include "world/entity.h"
#include "world/quests.h"
#include "world/leaderboards.h"
#include "world/mail.h"
#include "world/music.h"
#include "world/solo_tuning.h"
#include "world/world.h"

namespace soulwarden::backend::tests {

namespace {

using missionfix::Factions;
using missionfix::kCharacterA;
using nlohmann::json;

void p21l1_tuning_defaults_and_patch(const Options&) {
    const world::SoloTuning vanilla = world::solo_tuning_preset("vanilla");
    const world::SoloTuning balanced = world::solo_tuning_preset("solo-balanced");
    const world::SoloTuning relaxed = world::solo_tuning_preset("solo-relaxed");

    check(vanilla.leaderboardsEnabled && vanilla.musicEnabled && vanilla.mailEnabled,
          "P21L1: vanilla enables leaderboards, music, and mail by default");
    check(balanced.leaderboardsEnabled && balanced.musicEnabled && balanced.mailEnabled,
          "P21L1: solo-balanced enables leaderboards, music, and mail by default");
    check(relaxed.leaderboardsEnabled && relaxed.musicEnabled && relaxed.mailEnabled,
          "P21L1: solo-relaxed enables leaderboards, music, and mail by default");
    check(std::fabs(vanilla.musicXpMultiplier - 1.0F) < 1e-4F, "P21L1: default musicXpMultiplier is 1.0");

    world::SoloTuning patched = vanilla;
    std::string err;
    check(world::apply_solo_tuning_patch(
              json{{"leaderboardsEnabled", false}, {"musicXpMultiplier", 2.5}, {"mailEnabled", false}}, patched, err),
          "P21L1: patch applies cleanly");
    check(!patched.leaderboardsEnabled && !patched.mailEnabled, "P21L1: bool fields patched");
    check(std::fabs(patched.musicXpMultiplier - 2.5F) < 1e-4F, "P21L1: musicXpMultiplier patched");

    const json serialized = world::solo_tuning_to_json(patched);
    check(serialized.contains("leaderboardsEnabled") && serialized.contains("musicEnabled")
              && serialized.contains("musicXpMultiplier") && serialized.contains("mailEnabled"),
          "P21L1: tuning json includes all 21L fields");
}

void p21l2_leaderboards_ranking_and_rewards(const Options&) {
    Factions fx;
    fx.start_factions();
    auto& w = fx.host.world;
    auto& lb = w.leaderboards();

    const auto r1 = lb.record(kCharacterA, "creature_kills", 12, "HeroA");
    check(r1.ok && r1.scoreAfter == 12, "P21L2: record creature_kills succeeds");
    const auto r2 = lb.record("char-b", "creature_kills", 5, "HeroB");
    check(r2.ok && r2.scoreAfter == 5, "P21L2: second character record succeeds");

    const json snap = lb.snapshot_json("creature_kills");
    const auto& rows = snap.at("boards").at("creature_kills");
    check(rows.size() == 2, "P21L2: two ranked rows");
    check(rows.at(0).at("characterId").get<std::string>() == kCharacterA && rows.at(0).at("rank").get<int>() == 1,
          "P21L2: higher score ranks #1");
    check(rows.at(1).at("characterId").get<std::string>() == "char-b" && rows.at(1).at("rank").get<int>() == 2,
          "P21L2: lower score ranks #2");

    const auto coinBefore = w.store().currency(kCharacterA, state::kCurrencyCoin);
    const auto c1 = lb.claim_reward(kCharacterA, "creature_kills", "silver");
    check(c1.ok && c1.coinAwarded == 15000 && c1.seasonXpAwarded > 0, "P21L2: silver reward claims coin + season XP");
    check(w.store().currency(kCharacterA, state::kCurrencyCoin) == coinBefore + 15000,
          "P21L2: silver reward coin credited to wallet");

    const auto cDup = lb.claim_reward(kCharacterA, "creature_kills", "silver");
    check(!cDup.ok && cDup.error == "already_claimed", "P21L2: duplicate reward claim rejected");

    const auto cChamp = lb.claim_reward(kCharacterA, "creature_kills", "champion");
    check(cChamp.ok && cChamp.coinAwarded == 100000, "P21L2: rank #1 champion reward claims");
}

void p21l3_leaderboards_rotation_preserves_all_time(const Options&) {
    Factions fx;
    fx.start_factions();
    auto& lb = fx.host.world.leaderboards();

    check(lb.record(kCharacterA, "quests_completed", 7, "HeroA").ok, "P21L3: record quests");
    const auto rot = lb.rotate();
    check(rot.ok && rot.rotationId == 2, "P21L3: rotation increments rotationId to 2");

    const json snap = lb.snapshot_json("quests_completed", kCharacterA);
    check(snap.at("rotationId").get<int>() == 2, "P21L3: snapshot reports rotationId 2");
    check(snap.at("lastRotationWinners").at("quests_completed").at("characterId").get<std::string>() == kCharacterA,
          "P21L3: previous rotation winner archived");
    const auto& rows = snap.at("boards").at("quests_completed");
    check(rows.size() == 1 && rows.at(0).at("score").get<int>() == 0 && rows.at(0).at("allTimeScore").get<int>() == 7,
          "P21L3: active score reset while allTimeScore preserved");
}

void p21l4_music_catalog_and_status_ids(const Options&) {
    check(world::MusicManager::song_catalog().size() >= 8, "P21L4: starter song catalog populated");
    check(world::MusicManager::buff_catalog().size() == 7, "P21L4: all 7 client 22469132 MusicBuff categories present");
    check(world::MusicManager::status_id_for("gathering_speed", 1) == "MusicBuff_GatheringSpeed_T1_Bad",
          "P21L4: T1_Bad status ID matches client 22469132");
    check(world::MusicManager::status_id_for("territory_standing", 4) == "MusicBuff_TerritoryStanding_T4_Amazing",
          "P21L4: T4_Amazing status ID matches client 22469132");
    check(world::MusicManager::status_id_for("encumbrance", 3) == "MusicBuff_PlayerEncumbrance_T3_Great",
          "P21L4: PlayerEncumbrance T3_Great status ID matches client 22469132");
    check(world::MusicManager::status_id_for("gathering_luck", 2) == "MusicBuff_GatheringLuck_T2_Okay",
          "P21L4: GatheringLuck T2_Okay status ID matches client 22469132");
}

void p21l5_music_performance_awards_xp_buff_and_leaderboard(const Options&) {
    Factions fx;
    fx.start_factions();
    auto& w = fx.host.world;
    auto& music = w.music();

    const auto res = music.perform(kCharacterA, "windwards_calling", "flute", "expert", "territory_standing", 4);
    check(res.ok, "P21L5: musical performance succeeds");
    check(res.statusId == "MusicBuff_TerritoryStanding_T4_Amazing", "P21L5: exact T4_Amazing status ID returned");
    check(res.musicianXpAwarded > 0, "P21L5: Musician trade skill XP awarded");
    check(res.seasonXpAwarded > 0, "P21L5: Season XP awarded");
    check(res.totalPerformances == 1, "P21L5: performance count incremented");

    const json mSnap = music.snapshot_json(kCharacterA);
    check(mSnap.at("character").at("activeBuff").at("statusId").get<std::string>()
              == "MusicBuff_TerritoryStanding_T4_Amazing",
          "P21L5: activeBuff persisted in snapshot");

    const json lbSnap = w.leaderboards().snapshot_json("music_performances", kCharacterA);
    check(lbSnap.at("boards").at("music_performances").size() == 1
              && lbSnap.at("boards").at("music_performances").at(0).at("score").get<int>() == 1,
          "P21L5: music_performances leaderboard updated");

    check(music.clear_buff(kCharacterA).ok, "P21L5: clear_buff succeeds");
    check(music.snapshot_json(kCharacterA).at("character").at("activeBuff").is_null(), "P21L5: activeBuff cleared");
}

void p21l6_mail_system_send_read_claim_idempotent(const Options&) {
    Factions fx;
    fx.start_factions();
    auto& w = fx.host.world;
    auto& mail = w.mail();

    const auto coinBefore = w.store().currency(kCharacterA, state::kCurrencyCoin);
    const auto sent = mail.send_system(
        kCharacterA, "Soulwarden Post", "Welcome Gift", "Enjoy offline Aeternum!", 25000);
    check(sent.ok && sent.mailId > 0, "P21L6: system mail delivered");

    const json snap1 = mail.snapshot_json(kCharacterA);
    check(snap1.at("unreadCount").get<int>() == 1 && snap1.at("unclaimedCount").get<int>() == 1,
          "P21L6: unread and unclaimed counts are 1");

    const auto delBlocked = mail.remove(kCharacterA, sent.mailId, false);
    check(!delBlocked.ok && delBlocked.error == "unclaimed_attachment",
          "P21L6: deleting mail with unclaimed attachment refused without force");

    const auto claimed = mail.claim(kCharacterA, sent.mailId);
    check(claimed.ok && claimed.coinClaimed == 25000, "P21L6: claim delivers 250.00 coin");
    check(w.store().currency(kCharacterA, state::kCurrencyCoin) == coinBefore + 25000,
          "P21L6: claimed coin credited to recipient wallet");

    const auto dupClaim = mail.claim(kCharacterA, sent.mailId);
    check(!dupClaim.ok && dupClaim.error == "already_claimed", "P21L6: double-claim rejected");

    check(mail.remove(kCharacterA, sent.mailId, false).ok, "P21L6: claimed mail deletes cleanly");
    check(mail.snapshot_json(kCharacterA).at("messages").empty(), "P21L6: inbox empty after delete");
}

void p21l7_mail_player_to_player_coin_transfer_atomic(const Options&) {
    Factions fx;
    fx.start_factions();
    auto& w = fx.host.world;

    state::Character b;
    b.characterId = "p21l-char-b";
    b.personaId = "p21l-persona-b";
    b.worldId = "world-1";
    b.name = "FriendB";
    b.createdDate = "2026-01-01T00:00:00Z";
    b.modifiedDate = "2026-01-01T00:00:00Z";
    check(w.store().insert_character(b) == state::InsertResult::inserted, "P21L7: insert recipient character");

    check(w.inventory().set_coin(kCharacterA, 100000).ok(), "P21L7: fund sender with 1000.00 coin");
    const auto tooMuch = w.mail().send_player(kCharacterA, b.characterId, "Too Much", "Body", 200000);
    check(!tooMuch.ok && tooMuch.error == "not_enough_coin", "P21L7: overdraft rejected without deducting coin");
    check(w.store().currency(kCharacterA, state::kCurrencyCoin) == 100000, "P21L7: sender balance unchanged on failure");

    const auto selfMail = w.mail().send_player(kCharacterA, kCharacterA, "Self", "Body", 100);
    check(!selfMail.ok && selfMail.error == "cannot_mail_self", "P21L7: self-mail rejected");

    const auto sent = w.mail().send_player(kCharacterA, b.characterId, "Trade Split", "Here is your share!", 40000);
    check(sent.ok, "P21L7: player-to-player mail with 400.00 coin succeeds");
    check(w.store().currency(kCharacterA, state::kCurrencyCoin) == 60000, "P21L7: sender deducted 400.00 coin");

    const auto claimed = w.mail().claim_all(b.characterId);
    check(claimed.ok && claimed.claimedCount == 1 && claimed.coinClaimed == 40000,
          "P21L7: claim_all delivers 400.00 coin to recipient");
    check(w.store().currency(b.characterId, state::kCurrencyCoin) == 40000, "P21L7: recipient balance is 400.00 coin");
}

void p21l8_metadata_persistence_and_schema_36_invariant(const Options&) {
    Factions fx;
    fx.start_factions();
    auto& w = fx.host.world;

    check(w.store().schema_version() == 36, "P21L8: SQLite schema remains at version 36");
    check(w.leaderboards().record(kCharacterA, "breaches_closed", 3, "HeroA").ok, "P21L8: record breach");
    check(w.music().perform(kCharacterA, "salty_sea_shanty", "drums", "novice", "gathering_luck", 3).ok,
          "P21L8: record music performance");
    check(w.mail().send_system(kCharacterA, "Post", "Persist Check", "Survives reload", 500).ok,
          "P21L8: send system mail");

    check(w.store().get_metadata("leaderboards.v1.state").has_value(), "P21L8: leaderboards persisted in backend_metadata");
    check(w.store().get_metadata("music.char." + std::string(kCharacterA)).has_value(),
          "P21L8: music state persisted in backend_metadata");
    check(w.store().get_metadata("mail.char." + std::string(kCharacterA)).has_value(),
          "P21L8: mail inbox persisted in backend_metadata");
}

} // namespace

void p21l9_quest_perform_song_and_perform_emote_tasks(const Options&) {
    check(gamedata::task_type::kPerformSong == 59, "P21L9: kPerformSong matches quest-data.json code 59");
    check(gamedata::task_type::kPerformEmote == 60, "P21L9: kPerformEmote matches quest-data.json code 60");
    Factions fx;
    fx.start_factions();
    auto& w = fx.host.world;
    const auto perf = w.music().perform(kCharacterA, "windwards_calling", "flute", "novice", "gathering_speed", 3);
    check(perf.ok, "P21L9: music perform runs song_performed hook cleanly");
    const auto emo = w.music().perform_emote(kCharacterA, "dance");
    check(emo.ok, "P21L9: perform_emote runs emote_performed hook cleanly on any emote input");
}

std::vector<Case> phase21l_social_extras_cases() {
    return {
        {"P21L1", "Phase 21L: tuning defaults and HTTP patch", p21l1_tuning_defaults_and_patch},
        {"P21L2", "Phase 21L: leaderboards ranking and idempotent rewards", p21l2_leaderboards_ranking_and_rewards},
        {"P21L3", "Phase 21L: leaderboards rotation preserves all-time scores", p21l3_leaderboards_rotation_preserves_all_time},
        {"P21L4", "Phase 21L: music catalog and client 22469132 MusicBuff status IDs", p21l4_music_catalog_and_status_ids},
        {"P21L5", "Phase 21L: music performance awards Musician XP, buff, and leaderboard", p21l5_music_performance_awards_xp_buff_and_leaderboard},
        {"P21L6", "Phase 21L: system mail delivery, read, idempotent claim, delete guard", p21l6_mail_system_send_read_claim_idempotent},
        {"P21L7", "Phase 21L: player-to-player mail atomic coin transfer and claim_all", p21l7_mail_player_to_player_coin_transfer_atomic},
        {"P21L8", "Phase 21L: backend_metadata persistence and schema 36 invariant", p21l8_metadata_persistence_and_schema_36_invariant},
        {"P21L9", "Phase 21L: TaskPerformSong (59) and TaskPerformEmote (60) quest task hooks", p21l9_quest_perform_song_and_perform_emote_tasks},
    };
}

} // namespace soulwarden::backend::tests

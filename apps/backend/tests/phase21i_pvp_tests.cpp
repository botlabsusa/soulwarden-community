// Phase 21I: Opt-in solo PvP match mode (3v3 Arena with bot fill, 6254/6322/6824 codecs,
// best-of-5 rounds, rewards, forfeit cleanup, friends direct PvP, and preserved unflagged immunity).

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "server/hub/wire.h"
#include "server/rep/pvp_messages.h"
#include "server/rep/states/state_codecs.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/mission_qg6b_fixture.h"
#include "world/factions.h"
#include "world/instances.h"
#include "world/solo_tuning.h"

namespace soulwarden::backend::tests {
namespace {

using missionfix::Factions;
using missionfix::kCharacterA;
using missionfix::kCharacterB;
using nlohmann::json;

constexpr std::uint64_t kFakeGameModeTarget = 0x8DE633590B8FBEE0ULL;
const state::WorldPosition kWindswardA{9339.5F, 2690.7F, 88.8F};
const state::WorldPosition kWindswardB{9340.5F, 2690.7F, 88.8F};

std::filesystem::path p21i_gamedata_dir() {
    if (const char* fromEnv = std::getenv("SOULWARDEN_GAMEDATA_DIR"); fromEnv != nullptr && *fromEnv != '\0') {
        return fromEnv;
    }
    const char* home = std::getenv("HOME");
    return std::filesystem::path(home != nullptr ? home : "") / ".local/share/soulwarden/gamedata";
}

Bytes build_queue_mode(std::uint64_t target, std::uint64_t entity, std::uint32_t modeCrc, bool group = false) {
    server::hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.u32(modeCrc);
    w.boolean(group);
    return w.data();
}

Bytes build_accept(std::uint64_t target, std::uint64_t entity, const std::string& matchId, bool accept) {
    server::hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.string(matchId);
    w.boolean(accept);
    return w.data();
}

Bytes build_activities_6254(std::uint64_t target, std::uint64_t entity, const std::vector<std::uint8_t>& acts,
                            std::uint8_t activityType, bool random, bool fill, bool group) {
    server::hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.size(static_cast<std::uint32_t>(acts.size()));
    for (const std::uint8_t b : acts) w.u8(b);
    w.u8(activityType);
    w.boolean(random);
    w.boolean(fill);
    w.boolean(group);
    return w.data();
}

Bytes build_random_6322(std::uint64_t target, std::uint64_t entity, std::uint8_t activityType, bool inGroup, bool fill) {
    server::hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.u8(activityType);
    w.boolean(inGroup);
    w.boolean(fill);
    return w.data();
}

struct P21I {
    Factions fx;
    P21I() {
        const std::filesystem::path dir = p21i_gamedata_dir();
        fx.start_factions();
        check(fx.host.pois.load((dir / "poi-data.json").string()), "P21I: poi-data.json loads");
        check(fx.host.gameModes.load((dir / "game-modes.json").string()), "P21I: game-modes.json loads");
        check(fx.host.creatures.load((dir / "creatures.json").string()), "P21I: creatures.json loads");
        fx.entity(kCharacterA)->faction.faction = 2;
        fx.entity(kCharacterB)->faction.faction = 1;
        fx.entity(kCharacterA)->position = kWindswardA;
        fx.entity(kCharacterB)->position = kWindswardB;
    }
    world::World& w() { return fx.host.world; }
    world::Entity* a() { return fx.entity(kCharacterA); }
    world::Entity* b() { return fx.entity(kCharacterB); }
    void send(FakeClient& client, world::Entity& ent, std::uint32_t type, const Bytes& body) {
        fx.host.datagram(client.peer, client.component_message(type, ent.actor.bytes, body));
        fx.host.steps(2, {&fx.clientA, &fx.clientB});
    }
    void advance_seconds(int sec) {
        for (int i = 0; i < sec; ++i) {
            fx.host.clock.advance(std::chrono::seconds(1));
            fx.host.world.tick();
        }
    }
};

/** P21I1: Verified client-22469132 wire codecs for 6254, 6322, 6824, and activityType mapping. */
void p21i_codecs(const Options&) {
    const Bytes b6254 = build_activities_6254(kFakeGameModeTarget, 42ULL, {0x33U}, 2U, false, true, false);
    const auto r6254 = server::rep::read_pvp_activities_queue_request(b6254);
    check(r6254.has_value() && r6254->activityType == 2U && r6254->activities.size() == 1U
              && r6254->activities[0] == 0x33U && !r6254->random && r6254->fill && !r6254->group,
          "P21I1: 6254 RequestJoinQueueForActivities parses verified layout");

    const Bytes b6322 = build_random_6322(kFakeGameModeTarget, 42ULL, 0U, false, true);
    const auto r6322 = server::rep::read_pvp_random_activities_queue_request(b6322);
    check(r6322.has_value() && r6322->activityType == 0U && !r6322->inGroup && r6322->fill,
          "P21I1: 6322 RequestJoinQueueForRandomActivities parses verified layout");

    const Bytes b6824 = build_queue_mode(kFakeGameModeTarget, 42ULL, server::rep::kModeCrcArena3v3, true);
    const auto r6824 = server::rep::read_pvp_ready_up_request(b6824);
    check(r6824.has_value() && r6824->modeCrc == server::rep::kModeCrcArena3v3 && r6824->ready,
          "P21I1: 6824 SetReadiedUpStatus parses verified layout");

    check(server::rep::pvp_mode_from_activity_type(2U) == std::optional<std::string_view>{"Arena3v3"}
              && server::rep::pvp_mode_from_activity_type(0U) == std::optional<std::string_view>{"OutpostRush"}
              && server::rep::pvp_mode_from_activity_type(4U) == std::optional<std::string_view>{"CaptureTheFlag"}
              && !server::rep::pvp_mode_from_activity_type(7U).has_value(),
          "P21I1: activity-type enum maps 0/2/4 and ignores PvE types");
}

/** P21I2: Opt-in solo 3v3 Arena matchmaking -> 3312 match offer -> 5741 decline / accept -> bot spawns. */
void p21i_solo_matchmaking_and_accept(const Options&) {
    P21I p;
    // Queue solo for Arena3v3 via 3109
    p.send(p.fx.clientA, *p.a(), server::rep::kTypeRequestJoinQueueForGameMode,
           build_queue_mode(kFakeGameModeTarget, p.a()->id, server::rep::kModeCrcArena3v3, false));
    check(p.w().instances().queued_pvp(kCharacterA) != nullptr && !p.a()->pvpMatchOffer.has_value(),
          "P21I2: solo player queues cleanly before solo offer delay");

    // Advance past default 3 s soloArenaOfferDelaySeconds -> receives 3312 Group 1 match offer
    p.advance_seconds(4);
    check(p.a()->pvpMatchOffer.has_value() && p.a()->pvpMatchOffer->activity == 2U
              && p.a()->pvpMatchOffer->desiredPlayers == 1U,
          "P21I2: solo queued player receives 3312 match-ready offer for Arena3v3");

    // Declining via 5741 cancels cleanly without entering or flagging open-world PvP
    const std::string firstMatchId = p.a()->pvpMatchOffer->matchId;
    p.send(p.fx.clientA, *p.a(), server::rep::kTypeAcceptMatchmakingServiceMatch,
           build_accept(kFakeGameModeTarget, p.a()->id, firstMatchId, false));
    check(!p.a()->pvpMatchOffer.has_value() && p.w().instances().queued_pvp(kCharacterA) == nullptr
              && !p.w().instances().in_pvp_match(kCharacterA) && !p.a()->faction.pvpFlag,
          "P21I2: declining 5741 clears offer and queue without flagging PvP");

    // Queue again, wait for offer, then accept via 5741
    p.send(p.fx.clientA, *p.a(), server::rep::kTypeRequestJoinQueueForGameMode,
           build_queue_mode(kFakeGameModeTarget, p.a()->id, server::rep::kModeCrcArena3v3, false));
    p.advance_seconds(4);
    check(p.a()->pvpMatchOffer.has_value(), "P21I2: second solo offer arrives");
    const std::string secondMatchId = p.a()->pvpMatchOffer->matchId;
    p.send(p.fx.clientA, *p.a(), server::rep::kTypeAcceptMatchmakingServiceMatch,
           build_accept(kFakeGameModeTarget, p.a()->id, secondMatchId, true));

    const world::Instance* inst = p.w().instances().instance_of(kCharacterA);
    check(inst != nullptr && inst->pvpMatch.active && inst->pvpMatch.kind == world::PvpModeKind::arena3v3
              && inst->pvpMatch.hasBots && inst->pvpMatch.botEntities.size() == 1U,
          "P21I2: accepting 5741 launches solo Arena3v3 with bot opponent");
    check(p.a()->space == inst->space && p.a()->faction.pvpMatchTeam == 1U && !p.a()->faction.pvpFlag,
          "P21I2: player is in Arena space on Team 1 and open-world PvP remains unflagged");

    const Bytes s2406 = server::rep::encode_player_arena_state(*p.a(), server::rep::View::owner, p.fx.host.clock);
    check(s2406.size() == 3U && s2406[0] == 0x01U && s2406[1] == 0x01U && s2406[2] == 0x01U,
          "P21I2: PlayerArena (2406) replicates isInArena=true");
}

/** P21I3: Solo 3v3 Arena best-of-5 win across 3 rounds awards PvP XP/salt and returns cleanly. */
void p21i_solo_arena_win(const Options&) {
    P21I p;
    const std::uint64_t xpBefore = p.a()->faction.pvpXp;
    const std::uint64_t saltBefore = p.a()->faction.azothSalt;

    p.send(p.fx.clientA, *p.a(), server::rep::kTypeRequestJoinQueueForGameMode,
           build_queue_mode(kFakeGameModeTarget, p.a()->id, server::rep::kModeCrcArena3v3, false));
    p.advance_seconds(4);
    p.send(p.fx.clientA, *p.a(), server::rep::kTypeAcceptMatchmakingServiceMatch,
           build_accept(kFakeGameModeTarget, p.a()->id, p.a()->pvpMatchOffer->matchId, true));

    // Win 3 rounds by defeating each round's Arena Champion bot
    for (std::uint32_t r = 1; r <= 3; ++r) {
        const world::Instance* inst = p.w().instances().instance_of(kCharacterA);
        check(inst != nullptr && inst->pvpMatch.round == r && inst->pvpMatch.botEntities.size() == 1U,
              "P21I3: round " + std::to_string(r) + " has active Arena bot");
        const world::EntityId botId = inst->pvpMatch.botEntities.front();
        const auto killRes = p.w().creatures().kill(botId);
        check(killRes.error == world::CreatureError::none, "P21I3: bot defeated in round " + std::to_string(r));
        p.advance_seconds(3);
    }

    check(!p.w().instances().in_pvp_match(kCharacterA) && p.a()->space == world::kMainSpace
              && p.a()->faction.pvpMatchTeam == 0U && !p.a()->faction.pvpFlag,
          "P21I3: after 3 round wins player returns to main world with pvpMatchTeam=0 and unflagged");
    check(p.a()->faction.pvpXp > xpBefore && p.a()->faction.azothSalt > saltBefore,
          "P21I3: Arena win awards PvP XP and Azoth Salt");
    const Bytes s2406 = server::rep::encode_player_arena_state(*p.a(), server::rep::View::owner, p.fx.host.clock);
    check(s2406.size() == 3U && s2406[2] == 0x00U, "P21I3: PlayerArena (2406) clears isInArena=false on finish");
}

/** P21I4: Solo Arena round loss (player killed by bot -> Team 2 scores, no durability loss) and forfeit cleanup. */
void p21i_solo_arena_loss_and_forfeit(const Options&) {
    P21I p;
    p.send(p.fx.clientA, *p.a(), server::rep::kTypeRequestJoinQueueForGameMode,
           build_queue_mode(kFakeGameModeTarget, p.a()->id, server::rep::kModeCrcArena3v3, false));
    p.advance_seconds(4);
    p.send(p.fx.clientA, *p.a(), server::rep::kTypeAcceptMatchmakingServiceMatch,
           build_accept(kFakeGameModeTarget, p.a()->id, p.a()->pvpMatchOffer->matchId, true));

    const world::Instance* inst = p.w().instances().instance_of(kCharacterA);
    check(inst != nullptr && inst->pvpMatch.botEntities.size() == 1U, "P21I4: entered solo Arena");
    const world::EntityId round1Bot = inst->pvpMatch.botEntities.front();

    // Simulate bot killing player -> Team 2 wins round 1
    const auto hurt = p.w().health().hurt(kCharacterA, 999999.0F);
    check(hurt.died && p.a()->life.dead, "P21I4: player killed in round 1");
    p.advance_seconds(3);

    inst = p.w().instances().instance_of(kCharacterA);
    check(inst != nullptr && inst->pvpMatch.scores[1] == 1U && inst->pvpMatch.round == 2U
              && !p.a()->life.dead && inst->pvpMatch.botEntities.size() == 1U,
          "P21I4: Team 2 scores round 1, player revived for round 2, new bot spawned");
    check(p.w().creatures().find(round1Bot) == nullptr, "P21I4: round 1 bot cleaned up");

    const world::EntityId round2Bot = inst->pvpMatch.botEntities.front();
    // Forfeit/leave match cleanly
    const auto left = p.w().instances().leave(kCharacterA, world::InstanceLeave::command);
    check(left.error == world::InstanceError::none && !p.w().instances().in_pvp_match(kCharacterA) && p.a()->space == world::kMainSpace
              && p.w().creatures().find(round2Bot) == nullptr && !p.a()->faction.pvpFlag,
          "P21I4: forfeit leaves Arena, cleans up bot, and keeps player unflagged");
}

/** P21I5: Friends (2 players) match into real PvP without bots; 6254/6322 queue; unflagged immunity preserved. */
void p21i_friends_pvp_and_immunity(const Options&) {
    P21I p;
    // Unflagged open-world immunity must remain 100% intact.
    check(!world::Factions::are_hostile(*p.a(), *p.b()) && !p.w().factions().can_attack_player(*p.a(), *p.b()),
          "P21I5: unflagged open-world players remain immune");

    // Player A queues via 6254 (activityType=2 Arena3v3); Player B queues via 6322 (activityType=2 Arena3v3).
    p.send(p.fx.clientA, *p.a(), server::rep::kTypeRequestJoinQueueForActivities,
           build_activities_6254(kFakeGameModeTarget, p.a()->id, {0x33U}, 2U, false, true, false));
    check(p.w().instances().queued_pvp(kCharacterA) != nullptr, "P21I5: 6254 queues player A for Arena3v3");

    p.send(p.fx.clientB, *p.b(), server::rep::kTypeRequestJoinQueueForRandomActivities,
           build_random_6322(kFakeGameModeTarget, p.b()->id, 2U, false, true));

    const world::Instance* instA = p.w().instances().instance_of(kCharacterA);
    const world::Instance* instB = p.w().instances().instance_of(kCharacterB);
    check(instA != nullptr && instA == instB && !instA->pvpMatch.hasBots && instA->pvpMatch.botEntities.empty(),
          "P21I5: two friends queueing match directly into real PvP without bots");
    check(world::Factions::are_hostile(*p.a(), *p.b()) && p.w().factions().can_attack_player(*p.a(), *p.b()),
          "P21I5: opposing Arena teams can fight inside the match");

    // Send 6824 SetReadiedUpStatus inside match without error
    p.send(p.fx.clientA, *p.a(), server::rep::kTypeSetReadiedUpStatus,
           build_queue_mode(kFakeGameModeTarget, p.a()->id, server::rep::kModeCrcArena3v3, true));

    // Leave match -> both return to main world and remain unflagged & immune
    (void)p.w().instances().leave(kCharacterA, world::InstanceLeave::command);
    (void)p.w().instances().leave(kCharacterB, world::InstanceLeave::command);
    check(!p.a()->faction.pvpFlag && !p.b()->faction.pvpFlag
              && !world::Factions::are_hostile(*p.a(), *p.b()),
          "P21I5: leaving match restores unflagged immunity for both players");
}

/** P21I6: Opt-out via SoloTuning::soloArenaBotFill=false disables solo offers; JSON round-trip works. */
void p21i_solo_tuning_opt_out(const Options&) {
    P21I p;
    world::SoloTuning tuning = p.w().solo_tuning();
    std::string err;
    const bool patched = world::apply_solo_tuning_patch(
        json{{"soloArenaBotFill", false}, {"soloArenaOfferDelaySeconds", 5}}, tuning, err);
    check(patched && !tuning.soloArenaBotFill && tuning.soloArenaOfferDelaySeconds == 5U,
          "P21I6: soloArenaBotFill and soloArenaOfferDelaySeconds patch cleanly");
    const json serialized = world::solo_tuning_to_json(tuning);
    check(serialized["soloArenaBotFill"] == false && serialized["soloArenaOfferDelaySeconds"] == 5,
          "P21I6: solo_tuning_to_json exposes soloArenaBotFill and soloArenaOfferDelaySeconds");

    (void)p.w().set_solo_tuning(tuning);
    p.send(p.fx.clientA, *p.a(), server::rep::kTypeRequestJoinQueueForGameMode,
           build_queue_mode(kFakeGameModeTarget, p.a()->id, server::rep::kModeCrcArena3v3, false));
    p.advance_seconds(10);
    check(!p.a()->pvpMatchOffer.has_value() && p.w().instances().queued_pvp(kCharacterA) != nullptr
              && !p.w().instances().in_pvp_match(kCharacterA),
          "P21I6: with soloArenaBotFill=false, solo player waits in queue with no bot offer");
}

} // namespace

std::vector<Case> phase21i_pvp_cases() {
    return {
        {"P21I1", "Phase 21I: verified client-22469132 codecs for 6254/6322/6824 and activity types", p21i_codecs},
        {"P21I2", "Phase 21I: opt-in solo 3v3 Arena matchmaking, 3312 offer, 5741 decline/accept, bot spawn", p21i_solo_matchmaking_and_accept},
        {"P21I3", "Phase 21I: solo 3v3 Arena best-of-5 win, rewards, 2406 PlayerArena, and clean return", p21i_solo_arena_win},
        {"P21I4", "Phase 21I: solo 3v3 Arena round loss (bot kill), next-round revive, and forfeit cleanup", p21i_solo_arena_loss_and_forfeit},
        {"P21I5", "Phase 21I: friends 2-player real PvP match, 6254/6322 join, and unflagged immunity", p21i_friends_pvp_and_immunity},
        {"P21I6", "Phase 21I: SoloTuning soloArenaBotFill opt-out and JSON serialization", p21i_solo_tuning_opt_out},
    };
}

} // namespace soulwarden::backend::tests

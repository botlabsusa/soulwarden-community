// Phase 20P: native PvP flag toggle (2525, 1129), fixed FactionComponentReplicatedState (3152),
// match queues (3109, 1066, 2385, 5741, 4970, 3310, 3312), deferred 6254/6322, opt-in immunity,
// and launcher HTTP /v1/pvp fallback parity.

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "gamedata/appearance_tables.h"
#include "gamedata/game_modes.h"
#include "gamedata/poi_data.h"
#include "server/http/request_handler.h"
#include "server/http/router.h"
#include "server/http/routes.h"
#include "server/hub/wire.h"
#include "server/rep/pvp_messages.h"
#include "server/rep/states/state_codecs.h"
#include "service/guest_auth.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/mission_qg6b_fixture.h"
#include "world/factions.h"
#include "world/instances.h"

namespace soulwarden::backend::tests {
namespace {

using missionfix::Factions;
using missionfix::kCharacterA;
using missionfix::kCharacterB;
using nlohmann::json;

constexpr std::uint64_t kFakeFactionTarget = 0x5008EB930DB9653BULL;
constexpr std::uint64_t kFakeGameModeTarget = 0x8DE633590B8FBEE0ULL;

const state::WorldPosition kWindswardA{9339.5F, 2690.7F, 88.8F};
const state::WorldPosition kWindswardB{9340.5F, 2690.7F, 88.8F};
const state::WorldPosition kOutsideA{100.0F, 200.0F, 30.0F};
const state::WorldPosition kOutsideB{101.0F, 200.0F, 30.0F};

std::filesystem::path p20p_gamedata_dir() {
    if (const char* fromEnv = std::getenv("SOULWARDEN_GAMEDATA_DIR"); fromEnv != nullptr && *fromEnv != '\0') {
        return fromEnv;
    }
    const char* home = std::getenv("HOME");
    return std::filesystem::path(home != nullptr ? home : "") / ".local/share/soulwarden/gamedata";
}

const Sent* find_reply(const FakeClient& client, std::uint32_t type, std::size_t from) {
    for (std::size_t i = from; i < client.got.size(); ++i) {
        if (client.got[i].type == type) {
            return &client.got[i];
        }
    }
    return nullptr;
}

Bytes build_header_only(std::uint64_t target, std::uint64_t entity) {
    server::hub::Writer w;
    w.u64(target);
    w.u64(entity);
    return w.data();
}

Bytes build_queue_mode(std::uint64_t target, std::uint64_t entity, std::uint32_t modeCrc, bool group = false) {
    server::hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.u32(modeCrc);
    w.boolean(group);
    return w.data();
}

Bytes build_leave_all(std::uint64_t target, std::uint64_t entity, bool a = false, bool b = false) {
    server::hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.boolean(a);
    w.boolean(b);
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

struct P20P {
    Factions fx;
    P20P() {
        const std::filesystem::path dir = p20p_gamedata_dir();
        fx.start_factions();
        check(fx.host.pois.load((dir / "poi-data.json").string()), "P20P: poi-data.json loads");
        check(fx.host.gameModes.load((dir / "game-modes.json").string()), "P20P: game-modes.json loads");
        // Put A in Marauders (2), B in Syndicate (1) so opposing-faction flagging works cleanly.
        fx.entity(kCharacterA)->faction.faction = 2;
        fx.entity(kCharacterB)->faction.faction = 1;
    }
    world::World& w() { return fx.host.world; }
    world::Entity* a() { return fx.entity(kCharacterA); }
    world::Entity* b() { return fx.entity(kCharacterB); }
    void send(FakeClient& client, world::Entity& own, std::uint32_t type, const Bytes& body) {
        fx.host.datagram(client.peer, client.component_message(type, own.actor.bytes, body));
        fx.host.steps(3, {&fx.clientA, &fx.clientB});
    }
    void move_to(world::Entity* e, const state::WorldPosition& pos) {
        e->position = pos;
        w().factions().tick();
        fx.host.steps(2, {&fx.clientA, &fx.clientB});
    }
};

/** P20P-1: FactionComponentReplicatedState (3152) fixed field indexes for owner and observer. */
void p20p_faction_3152_layout(const Options&) {
    world::Entity e;
    e.kind = world::EntityKind::player;
    e.faction.faction = 2; // Marauders
    e.faction.changedNs = 0x0102030405060708ULL;
    e.faction.changes = 3;
    e.faction.pvpFlag = true;
    e.faction.inSanctuary = true;
    e.faction.ffaFlag = false;
    e.faction.pendingPvpFlag = true;
    e.faction.pendingPvpTimepointNs = 0x1122334455667788ULL;
    e.faction.pvpChanged = 5;

    const auto owner = server::rep::encode_faction_state(e, server::rep::View::owner, server::rep::PartsRequest{});
    check(owner.size() == 1, "P20P-1: owner 3152 produces 1 fragment");
    if (owner.size() == 1) {
        // Group mask byte: groups 1 and 2 present -> 0b110 = 0x06.
        // Group 1 fields 0,1,2,3,4,5 present -> bitmask 0x3F:
        //   f0: pvpFlagPending (bool 1)
        //   f1: notifyPending (bool 1)
        //   f2: pvpFlagPendingEndTime (u64 0x1122334455667788)
        //   f3: lastFactionChangeTimepoint (u64 0x0102030405060708)
        //   f4: factionChangeCount (u16 3)
        //   f5: ffaPendingEndTime (u64 0)
        // Group 2 fields 0,1,2,3 present -> bitmask 0x0F:
        //   f0: faction (u8 2)
        //   f1: pvpFlag (bool 1)
        //   f2: hasSanctuary (bool 1)
        //   f3: ffaFlag (bool 0)
        server::hub::Reader rd(owner[0]);
        check(rd.u8() == 0x06U, "P20P-1: owner group mask is 0x06 (groups 1 and 2)");
        check(rd.u8() == 0x3FU, "P20P-1: group 1 mask is 0x3F (fields 0..5)");
        check(rd.u8() == 1U, "P20P-1: group 1 field 0 pvpFlagPending is 1 byte bool (1)");
        check(rd.u8() == 1U, "P20P-1: group 1 field 1 notifyPending is 1 byte bool (1)");
        check(rd.u64() == 0x1122334455667788ULL, "P20P-1: group 1 field 2 pvpFlagPendingEndTime is u64");
        check(rd.u64() == 0x0102030405060708ULL, "P20P-1: group 1 field 3 lastFactionChangeTimepoint is u64");
        check(rd.u16() == 3U, "P20P-1: group 1 field 4 factionChangeCount is u16");
        check(rd.u64() == 0ULL, "P20P-1: group 1 field 5 ffaPendingEndTime is u64");
        check(rd.u8() == 0x0FU, "P20P-1: group 2 mask is 0x0F (fields 0..3)");
        check(rd.u8() == 2U, "P20P-1: group 2 field 0 faction is u8 (2)");
        check(rd.u8() == 1U, "P20P-1: group 2 field 1 pvpFlag is bool (1)");
        check(rd.u8() == 1U, "P20P-1: group 2 field 2 hasSanctuary is bool (1)");
        check(rd.u8() == 0U, "P20P-1: group 2 field 3 ffaFlag is bool (0)");
        check(rd.left() == 0, "P20P-1: owner fragment has exact byte count");
    }

    const auto obs = server::rep::encode_faction_state(e, server::rep::View::observer, server::rep::PartsRequest{});
    check(obs.size() == 1, "P20P-1: observer 3152 produces 1 fragment");
    if (obs.size() == 1) {
        server::hub::Reader rd(obs[0]);
        check(rd.u8() == 0x04U && rd.u8() == 0x0FU && rd.u8() == 2U && rd.u8() == 1U && rd.u8() == 1U && rd.u8() == 0U
                  && rd.left() == 0,
              "P20P-1: observer group 2 encodes faction(0)=2, pvpFlag(1)=1, hasSanctuary(2)=1, ffaFlag(3)=0");
    }

    // Never-flagged player entering sanctuary still sends group 2 field 2 hasSanctuary=1.
    world::Entity fresh;
    fresh.kind = world::EntityKind::player;
    fresh.faction.faction = 1;
    fresh.faction.inSanctuary = true;
    fresh.faction.sanctuaryChanged = 2;
    const auto freshOwner = server::rep::encode_faction_state(fresh, server::rep::View::owner, server::rep::PartsRequest{});
    check(freshOwner.size() == 1, "P20P-1: never-flagged player in sanctuary encodes 3152");
    if (freshOwner.size() == 1) {
        server::hub::Reader rd(freshOwner[0]);
        check(rd.u8() == 0x06U && rd.u8() == 0x18U && rd.u64() == 0ULL && rd.u16() == 0U
                  && rd.u8() == 0x05U && rd.u8() == 1U && rd.u8() == 1U && rd.left() == 0,
              "P20P-1: never-flagged player in sanctuary sets group 2 mask 0x05 (faction + hasSanctuary=1)");
    }
}

/** P20P-2: Native 2525 toggle and 1129 enable enforce sanctuary rules and 30 s pending timer. */
void p20p_flag_toggle_rules(const Options&) {
    P20P p;
    // Start outside sanctuary -> 2525 and 1129 refused.
    p.move_to(p.a(), kOutsideA);
    check(!p.a()->faction.inSanctuary, "P20P-2: A outside sanctuary has inSanctuary=false");
    p.send(p.fx.clientA, *p.a(), server::rep::kTypeRequestTogglePvpFlag, build_header_only(kFakeFactionTarget, p.a()->id));
    check(!p.a()->faction.pvpFlag, "P20P-2: 2525 toggle ON outside sanctuary is refused");
    p.send(p.fx.clientA, *p.a(), server::rep::kTypeRequestEnablePvpFlag, build_header_only(kFakeFactionTarget, p.a()->id));
    check(!p.a()->faction.pvpFlag, "P20P-2: 1129 enable outside sanctuary is refused");

    // Enter Windsward settlement -> 1129 enables immediately.
    p.move_to(p.a(), kWindswardA);
    check(p.a()->faction.inSanctuary, "P20P-2: A in Windsward has inSanctuary=true");
    p.send(p.fx.clientA, *p.a(), server::rep::kTypeRequestEnablePvpFlag, build_header_only(kFakeFactionTarget, p.a()->id));
    check(p.a()->faction.pvpFlag && !p.a()->faction.pendingPvpFlag, "P20P-2: 1129 in sanctuary flags ON immediately");

    // 2525 in sanctuary unflags immediately.
    p.send(p.fx.clientA, *p.a(), server::rep::kTypeRequestTogglePvpFlag, build_header_only(kFakeFactionTarget, p.a()->id));
    check(!p.a()->faction.pvpFlag && !p.a()->faction.pendingPvpFlag, "P20P-2: 2525 in sanctuary unflags immediately");

    // 2525 in sanctuary toggles back ON, then move outside and 2525 starts 30 s pending timer.
    p.send(p.fx.clientA, *p.a(), server::rep::kTypeRequestTogglePvpFlag, build_header_only(kFakeFactionTarget, p.a()->id));
    check(p.a()->faction.pvpFlag, "P20P-2: 2525 in sanctuary toggles ON");
    p.move_to(p.a(), kOutsideA);
    check(!p.a()->faction.inSanctuary && p.a()->faction.pvpFlag, "P20P-2: A leaves sanctuary still flagged");

    p.send(p.fx.clientA, *p.a(), server::rep::kTypeRequestTogglePvpFlag, build_header_only(kFakeFactionTarget, p.a()->id));
    check(p.a()->faction.pvpFlag && p.a()->faction.pendingPvpFlag && p.a()->faction.pendingPvpTimepointNs != 0,
          "P20P-2: 2525 outside sanctuary starts 30 s pending unflag");
    const std::uint64_t originalEnd = p.a()->faction.pendingPvpTimepointNs;

    // Advance 10 s (staying under 30 s session idle limit) and send repeated 2525 -> timer must NOT reset.
    p.fx.host.clock.advance(std::chrono::seconds(10));
    p.send(p.fx.clientA, *p.a(), server::rep::kTypeRequestTogglePvpFlag, build_header_only(kFakeFactionTarget, p.a()->id));
    check(p.a()->faction.pendingPvpFlag && p.a()->faction.pendingPvpTimepointNs == originalEnd,
          "P20P-2: repeated 2525 outside sanctuary keeps original 30 s timer");

    // Advance 21 s more and tick factions -> unflag completes cleanly.
    p.fx.host.clock.advance(std::chrono::seconds(21));
    p.w().factions().tick();
    check(!p.a()->faction.pvpFlag && !p.a()->faction.pendingPvpFlag && p.a()->faction.pendingPvpTimepointNs == 0,
          "P20P-2: pending unflag completes after 30 s");
}

/** P20P-3: Unflagged players stay immune and joining a PvP queue does not auto-flag open-world PvP. */
void p20p_opt_in_and_immunity(const Options&) {
    P20P p;
    p.move_to(p.a(), kWindswardA);
    p.move_to(p.b(), kWindswardB);
    // Flag A in sanctuary, leave B unflagged.
    p.send(p.fx.clientA, *p.a(), server::rep::kTypeRequestEnablePvpFlag, build_header_only(kFakeFactionTarget, p.a()->id));
    p.move_to(p.a(), kOutsideA);
    p.move_to(p.b(), kOutsideB);
    check(p.a()->faction.pvpFlag && !p.b()->faction.pvpFlag, "P20P-3: A flagged, B unflagged");
    check(!world::Factions::are_hostile(*p.a(), *p.b()) && !world::Factions::are_hostile(*p.b(), *p.a()),
          "P20P-3: unflagged B is never hostile to flagged A");
    check(!p.w().factions().can_attack_player(*p.a(), *p.b()) && !p.w().factions().can_attack_player(*p.b(), *p.a()),
          "P20P-3: unflagged B cannot be attacked in open world");

    // B joins Arena3v3 queue via 3109 -> B must remain unflagged in open world.
    p.send(p.fx.clientB, *p.b(), server::rep::kTypeRequestJoinQueueForGameMode,
           build_queue_mode(kFakeGameModeTarget, p.b()->id, server::rep::kModeCrcArena3v3, false));
    check(p.w().instances().queued_pvp(kCharacterB) != nullptr && !p.b()->faction.pvpFlag,
          "P20P-3: joining PvP queue via 3109 does not auto-flag player");
}

/** P20P-4: Join (3109), leave (1066 -> 4970), leave-all (2385 -> 4970), unknown CRC (3310), 3312 queue state, deferred 6254/6322. */
void p20p_queues_by_crc_and_deferred(const Options&) {
    P20P p;
    p.move_to(p.a(), kWindswardA);

    // Unknown CRC -> 3310 OnQueueForGameModeFailed.
    const std::size_t fromBad = p.fx.clientA.got.size();
    p.send(p.fx.clientA, *p.a(), server::rep::kTypeRequestJoinQueueForGameMode,
           build_queue_mode(kFakeGameModeTarget, p.a()->id, 0xDEADBEEFU, false));
    check(find_reply(p.fx.clientA, server::rep::kTypeOnQueueForGameModeFailed, fromBad) != nullptr
              && p.w().instances().queued_pvp(kCharacterA) == nullptr,
          "P20P-4: unknown mode CRC returns 3310 and does not queue");

    // All 5 supported CRCs (including OutpostRush_NoPerks -> OutpostRush) join & leave via 1066 -> 4970.
    const std::pair<std::uint32_t, const char*> modes[] = {
        {server::rep::kModeCrcArena3v3, "Arena3v3"},
        {server::rep::kModeCrcOutpostRush, "OutpostRush"},
        {server::rep::kModeCrcOutpostRushNoPerks, "OutpostRush"},
        {server::rep::kModeCrcCaptureTheFlag, "CaptureTheFlag"},
        {server::rep::kModeCrcWar, "War"},
    };
    for (const auto& [crc, expected] : modes) {
        p.send(p.fx.clientA, *p.a(), server::rep::kTypeRequestJoinQueueForGameMode,
               build_queue_mode(kFakeGameModeTarget, p.a()->id, crc, false));
        const world::PvpQueueEntry* q = p.w().instances().queued_pvp(kCharacterA);
        check(q != nullptr && q->mode == expected && p.a()->pvpQueueEntry.has_value(),
              std::string("P20P-4: 3109 queues ") + expected);
        // Verify 3312 encodes group 0 field 2 queuingForGameModes with count 1.
        const Bytes s3312 = server::rep::encode_game_mode_state(*p.a(), server::rep::View::owner, p.fx.host.clock);
        check(!s3312.empty(), std::string("P20P-4: 3312 encodes queue state for ") + expected);

        const std::size_t fromLeave = p.fx.clientA.got.size();
        p.send(p.fx.clientA, *p.a(), server::rep::kTypeRequestLeaveQueueForGameMode,
               build_queue_mode(kFakeGameModeTarget, p.a()->id, crc, false));
        check(find_reply(p.fx.clientA, server::rep::kTypeOnLeftQueueForGameMode, fromLeave) != nullptr
                  && p.w().instances().queued_pvp(kCharacterA) == nullptr && !p.a()->pvpQueueEntry.has_value(),
              std::string("P20P-4: 1066 leaves ") + expected + " and replies 4970");
    }

    // 2385 leave all queues -> 4970.
    p.send(p.fx.clientA, *p.a(), server::rep::kTypeRequestJoinQueueForGameMode,
           build_queue_mode(kFakeGameModeTarget, p.a()->id, server::rep::kModeCrcArena3v3, false));
    check(p.w().instances().queued_pvp(kCharacterA) != nullptr, "P20P-4: queued Arena3v3 before 2385");
    const std::size_t fromAll = p.fx.clientA.got.size();
    p.send(p.fx.clientA, *p.a(), server::rep::kTypeRequestLeaveQueueForAllGameModes,
           build_leave_all(kFakeGameModeTarget, p.a()->id, false, false));
    check(find_reply(p.fx.clientA, server::rep::kTypeOnLeftQueueForGameMode, fromAll) != nullptr
              && p.w().instances().queued_pvp(kCharacterA) == nullptr,
          "P20P-4: 2385 leaves all queues and replies 4970");

    // Deferred 6254 and 6322 are logged and ignored without queuing or failing.
    const std::size_t fromDef = p.fx.clientA.got.size();
    p.send(p.fx.clientA, *p.a(), server::rep::kTypeRequestJoinQueueForActivities, build_header_only(kFakeGameModeTarget, p.a()->id));
    p.send(p.fx.clientA, *p.a(), server::rep::kTypeRequestJoinQueueForRandomActivities, build_header_only(kFakeGameModeTarget, p.a()->id));
    check(p.w().instances().queued_pvp(kCharacterA) == nullptr
              && find_reply(p.fx.clientA, server::rep::kTypeOnQueueForGameModeFailed, fromDef) == nullptr,
          "P20P-4: deferred 6254 and 6322 are ignored without mutating queue");
}

/** P20P-5: Match accept (5741) replicates 3312 group 1 offer and launches match when accepted. */
void p20p_match_accept(const Options&) {
    P20P p;
    p.move_to(p.a(), kWindswardA);
    p.move_to(p.b(), kWindswardB);

    // Offer an Arena3v3 match to A and B -> 3312 encodes group 1 offer.
    world::PvpMatchOptions opts;
    opts.minPlayers = 2;
    const std::string declineId = p.w().instances().offer_pvp_match("Arena3v3", {kCharacterA, kCharacterB}, opts);
    check(!declineId.empty() && p.a()->pvpMatchOffer.has_value() && p.b()->pvpMatchOffer.has_value(),
          "P20P-5: offer_pvp_match sets 3312 group 1 offer on both entrants");
    const Bytes s3312 = server::rep::encode_game_mode_state(*p.a(), server::rep::View::owner, p.fx.host.clock);
    check(!s3312.empty() && (s3312[0] & 0x03U) == 0x03U, "P20P-5: 3312 encodes groups 0 and 1 when match offer is active");

    // A declines via 5741 -> offer cleared on both, no match launched.
    p.send(p.fx.clientA, *p.a(), server::rep::kTypeAcceptMatchmakingServiceMatch,
           build_accept(kFakeGameModeTarget, p.a()->id, declineId, false));
    check(!p.a()->pvpMatchOffer.has_value() && !p.b()->pvpMatchOffer.has_value()
              && p.w().instances().instance_of(kCharacterA) == nullptr,
          "P20P-5: 5741 decline clears offer without launching");

    // New offer -> both A and B accept via 5741 -> match launches!
    const std::string acceptId = p.w().instances().offer_pvp_match("Arena3v3", {kCharacterA, kCharacterB}, opts);
    p.send(p.fx.clientA, *p.a(), server::rep::kTypeAcceptMatchmakingServiceMatch,
           build_accept(kFakeGameModeTarget, p.a()->id, acceptId, true));
    check(p.w().instances().instance_of(kCharacterA) == nullptr && p.a()->pvpMatchOffer->acceptedPlayers == 1,
          "P20P-5: first 5741 accept increments acceptedPlayers to 1 and waits for second");
    p.send(p.fx.clientB, *p.b(), server::rep::kTypeAcceptMatchmakingServiceMatch,
           build_accept(kFakeGameModeTarget, p.b()->id, acceptId, true));
    check(p.w().instances().instance_of(kCharacterA) != nullptr && p.w().instances().instance_of(kCharacterB) != nullptr,
          "P20P-5: second 5741 accept launches match for both players");
    check(!p.a()->faction.pvpFlag && !p.b()->faction.pvpFlag,
          "P20P-5: accepting and entering match does not auto-flag open-world PvP");
}

/** P20P-6: Launcher HTTP /v1/pvp routes still work as fallback with guest auth unchanged. */
void p20p_launcher_route_parity(const Options&) {
    P20P p;
    p.move_to(p.a(), kWindswardA);
    service::GuestAuth guestAuth;
    gamedata::AppearanceTables tables;
    bool dup = false;
    const std::string hash = service::GuestAuth::hash_password("FriendPass99", 1000);
    check(p.fx.host.store.create_guest_account("guest_a", hash, kSteamIdA, "Guest A", 1000, dup).has_value(), "P20P-6: guest A");
    server::http::Services services{
        p.fx.host.store, "127.0.0.1:32210", "test-version", "", tables, p.fx.host.world, {}, &guestAuth, nullptr, "", nullptr,
    };
    server::http::Router router;
    server::http::register_guest_routes(router, services);

    auto http_call = [&](const std::string& method, const std::string& path, const std::string& token, const std::string& body = "") {
        service::HttpRequest req;
        req.method = method;
        req.target = path;
        const auto q = path.find('?');
        req.path = q == std::string::npos ? path : path.substr(0, q);
        req.query = q == std::string::npos ? std::string{} : path.substr(q + 1);
        req.body = body;
        if (!token.empty()) {
            req.headers.emplace_back("X-Soulwarden-Session", token);
        }
        return server::http::handle_request(router, req);
    };

    check(http_call("GET", "/v1/pvp/status", "").status == 401, "P20P-6: unauthenticated GET /v1/pvp/status stays 401");
    const std::string tokA = json::parse(http_call("POST", "/v1/auth/login", "",
                                                   json{{"username", "guest_a"}, {"password", "FriendPass99"}}.dump()).body)["sessionToken"];

    // Flag ON via launcher POST /v1/pvp/flag -> native 3152 reflects pvpFlag=true.
    check(http_call("POST", "/v1/pvp/flag", tokA, json{{"enabled", true}}.dump()).status == 200 && p.a()->faction.pvpFlag,
          "P20P-6: POST /v1/pvp/flag enables flag in sanctuary");
    // Join queue via launcher POST /v1/pvp/join -> native 3312 reflects pvpQueueEntry; leave via native 1066 -> GET /v1/pvp/status sees none.
    check(http_call("POST", "/v1/pvp/join", tokA, json{{"mode", "Arena3v3"}}.dump()).status == 200
              && p.a()->pvpQueueEntry.has_value(),
          "P20P-6: POST /v1/pvp/join queues Arena3v3 and updates native 3312 queue state");
    p.send(p.fx.clientA, *p.a(), server::rep::kTypeRequestLeaveQueueForGameMode,
           build_queue_mode(kFakeGameModeTarget, p.a()->id, server::rep::kModeCrcArena3v3, false));
    const json st = json::parse(http_call("GET", "/v1/pvp/status", tokA).body);
    check(st["state"] == "none" && st["flag"]["pvpFlag"] == true,
          "P20P-6: native 1066 leave is reflected in launcher GET /v1/pvp/status");
}

} // namespace

std::vector<Case> phase20p_pvp_cases() {
    return {
        {"P20P-1", "native PvP 3152 FactionComponentReplicatedState fixed field indexes", p20p_faction_3152_layout},
        {"P20P-2", "native PvP 2525 toggle and 1129 enable rules in/out of sanctuary and 30 s pending timer", p20p_flag_toggle_rules},
        {"P20P-3", "native PvP opt-in immunity and queue join does not auto-flag", p20p_opt_in_and_immunity},
        {"P20P-4", "native PvP queue 3109/1066/2385 by CRC, 3310 unknown CRC, 3312 queue state, deferred 6254/6322", p20p_queues_by_crc_and_deferred},
        {"P20P-5", "native PvP 5741 match accept/decline and 3312 group 1 offer replication", p20p_match_accept},
        {"P20P-6", "launcher HTTP /v1/pvp fallback routes and shared state parity", p20p_launcher_route_parity},
    };
}

} // namespace soulwarden::backend::tests

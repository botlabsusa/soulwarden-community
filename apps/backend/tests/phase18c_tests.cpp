// Phase 18C: friend-safe guest PvP endpoints (/v1/pvp/join, /v1/pvp/leave, /v1/pvp/status), through the HTTP router with
// two fake clients in the world.

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <utility>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "gamedata/appearance_tables.h"
#include "server/http/request_handler.h"
#include "server/http/router.h"
#include "server/http/routes.h"
#include "service/guest_auth.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/client_frames.h"
#include "support/mission_qg6b_fixture.h"
#include "world/factions.h"
#include "world/instances.h"

namespace soulwarden::backend::tests {
namespace {

using nlohmann::json;
using missionfix::Factions;
using missionfix::kCharacterA;
using missionfix::kCharacterB;

struct P18C {
    Factions fx;
    service::GuestAuth guestAuth;
    gamedata::AppearanceTables tables;
    std::unique_ptr<server::http::Services> services;
    server::http::Router router;
    std::string tokenA;
    std::string tokenB;
    std::string tokenC;  // A guest account whose Steam id has no character.

    P18C() {
        fx.start_factions();
        const char* fromEnv = std::getenv("SOULWARDEN_GAMEDATA_DIR");
        const char* home = std::getenv("HOME");
        const std::filesystem::path dir = fromEnv != nullptr && *fromEnv != '\0'
                                              ? std::filesystem::path(fromEnv)
                                              : std::filesystem::path(home != nullptr ? home : "") / ".local/share/soulwarden/gamedata";
        check(fx.host.gameModes.load((dir / "game-modes.json").string()), "P18C: game-modes.json loads");
        state::Store& store = fx.host.store;
        bool dup = false;
        const std::string hash = service::GuestAuth::hash_password("FriendPass99", 1000);
        check(store.create_guest_account("guest_a", hash, kSteamIdA, "Guest A", 1000, dup).has_value(), "P18C: guest A account");
        check(store.create_guest_account("guest_b", hash, kSteamIdB, "Guest B", 1000, dup).has_value(), "P18C: guest B account");
        check(store.create_guest_account("guest_c", hash, "76561202255239999", "Guest C", 1000, dup).has_value(), "P18C: guest C account");
        services = std::make_unique<server::http::Services>(server::http::Services{
            store, "127.0.0.1:32210", "test-version", "", tables, fx.host.world, {}, &guestAuth, nullptr, "", nullptr,
        });
        server::http::register_guest_routes(router, *services);
        tokenA = login("guest_a");
        tokenB = login("guest_b");
        tokenC = login("guest_c");
    }

    std::string login(const std::string& user) {
        service::HttpRequest req;
        req.method = "POST";
        req.path = "/v1/auth/login";
        req.target = req.path;
        req.body = json{{"username", user}, {"password", "FriendPass99"}}.dump();
        const service::HttpResponse res = server::http::handle_request(router, req);
        const json doc = json::parse(res.body, nullptr, false);
        check(res.status == 200 && doc.is_object() && doc.contains("sessionToken"), "P18C: guest login " + user);
        return doc.is_object() && doc.contains("sessionToken") ? doc["sessionToken"].get<std::string>() : std::string{};
    }

    service::HttpResponse call(const std::string& method, const std::string& path, const std::string& token,
                               const std::string& body = "", const std::string& admin = "") {
        service::HttpRequest req;
        req.method = method;
        req.target = path;
        const auto q = path.find('?');
        req.path = q == std::string::npos ? path : path.substr(0, q);
        req.query = q == std::string::npos ? std::string{} : path.substr(q + 1);
        req.body = body;
        if (!token.empty()) {
            req.headers.push_back({"X-Soulwarden-Session", token});
        }
        if (!admin.empty()) {
            req.headers.push_back({"X-Soulwarden-Admin", admin});
        }
        return server::http::handle_request(router, req);
    }

    world::World& w() { return fx.host.world; }
    bool queued(const char* who) { return w().instances().queued_pvp(who) != nullptr; }
    bool in_match(const char* who) {
        const world::Instance* inst = w().instances().instance_of(who);
        return inst != nullptr && inst->pvpMatch.kind != world::PvpModeKind::none;
    }
};

json body_of(const service::HttpResponse& res) {
    const json doc = json::parse(res.body, nullptr, false);
    return doc.is_object() ? doc : json::object();
}

void p18c1(const Options&) {
    P18C p;
    for (const auto& [method, path] : std::vector<std::pair<std::string, std::string>>{
             {"POST", "/v1/pvp/join"}, {"POST", "/v1/pvp/leave"}, {"GET", "/v1/pvp/status"}}) {
        const std::string body = method == "POST" ? R"({"mode":"Arena3v3"})" : "";
        check(p.call(method, path, "", body).status == 401, "P18C1: " + method + " " + path + " without a session is 401");
        check(p.call(method, path, "not-a-session", body).status == 401, "P18C1: " + method + " " + path + " with a bad session is 401");
        check(p.call(method, path, "", body, "some-admin-token").status == 401,
              "P18C1: " + method + " " + path + " with only an admin token is 401");
    }
    check(!p.queued(kCharacterA) && !p.queued(kCharacterB), "P18C1: refused requests queued nobody");
    check(p.call("GET", "/v1/pvp/status", p.tokenA).status == 200, "P18C1: a valid session gets status");
}

void p18c2(const Options&) {
    P18C p;
    check(p.call("POST", "/v1/pvp/join", p.tokenA, R"({"mode":"Duel"})").status == 400, "P18C2: unknown mode is 400");
    check(p.call("POST", "/v1/pvp/join", p.tokenA, R"({"mode":"arena3v3"})").status == 400, "P18C2: mode names are exact");
    check(p.call("POST", "/v1/pvp/join", p.tokenA, R"({"mode":"Arena3v3","minPlayers":1})").status == 400,
          "P18C2: extra minPlayers is 400");
    check(p.call("POST", "/v1/pvp/join", p.tokenA, R"({"mode":"Arena3v3","map":"Arena3v3_02"})").status == 400, "P18C2: extra map is 400");
    check(p.call("POST", "/v1/pvp/join", p.tokenA, R"({"mode":"Arena3v3","targetScore":1})").status == 400,
          "P18C2: extra targetScore is 400");
    check(p.call("POST", "/v1/pvp/join", p.tokenA, json{{"mode", "Arena3v3"}, {"character", kCharacterB}}.dump()).status == 400,
          "P18C2: a character id in the body is 400");
    check(p.call("POST", "/v1/pvp/join?minPlayers=1", p.tokenA, R"({"mode":"Arena3v3"})").status == 400, "P18C2: query parameters are 400");
    check(p.call("POST", "/v1/pvp/join", p.tokenA, "not json").status == 400, "P18C2: a body that is not JSON is 400");
    check(p.call("POST", "/v1/pvp/join", p.tokenA, "{}").status == 400, "P18C2: a missing mode is 400");
    check(p.call("POST", "/v1/pvp/leave", p.tokenA, json{{"character", kCharacterB}}.dump()).status == 400,
          "P18C2: leave with a character id is 400");
    check(!p.queued(kCharacterA) && !p.queued(kCharacterB), "P18C2: rejected joins queued nobody");

    const service::HttpResponse c = p.call("POST", "/v1/pvp/join", p.tokenC, R"({"mode":"Arena3v3"})");
    check(c.status == 409 && body_of(c).value("error", "") == "not_in_world", "P18C2: an account with no character in the world gets 409");
}

void p18c3(const Options&) {
    P18C p;
    const service::HttpResponse idle = p.call("GET", "/v1/pvp/status", p.tokenA);
    const json idleDoc = body_of(idle);
    check(idle.status == 200 && idleDoc.value("state", "") == "none" && idleDoc.contains("queues")
              && idleDoc["queues"].value("Arena3v3", -1) == 0,
          "P18C3: status before joining is none with empty queues");

    const service::HttpResponse joinA = p.call("POST", "/v1/pvp/join", p.tokenA, R"({"mode":"Arena3v3"})");
    const json joinDoc = body_of(joinA);
    check(joinA.status == 200 && joinDoc.value("message", "") == "queued" && joinDoc.value("state", "") == "queued",
          "P18C3: A joins Arena3v3 and is queued");
    check(p.queued(kCharacterA) && !p.queued(kCharacterB), "P18C3: only A's character is in the queue");
    const world::PvpQueueEntry* entry = p.w().instances().queued_pvp(kCharacterA);
    check(entry != nullptr && entry->options.minPlayers == 2, "P18C3: the guest queue uses minPlayers 2");

    const json statusB = body_of(p.call("GET", "/v1/pvp/status", p.tokenB));
    check(statusB.value("state", "") == "none" && statusB.contains("queues") && statusB["queues"].value("Arena3v3", -1) == 1,
          "P18C3: B sees one player waiting in the Arena3v3 queue and is not queued itself");
    check(statusB.dump().find(kCharacterA) == std::string::npos, "P18C3: status does not list other characters' ids");
    const json statusC = body_of(p.call("GET", "/v1/pvp/status", p.tokenC));
    check(statusC.value("state", "") == "notInWorld" && statusC["queues"].value("Arena3v3", -1) == 1,
          "P18C3: a guest not in the world still sees the open queue count");

    // B tries to act on A: B leaves, and A stays queued.
    const service::HttpResponse leaveB = p.call("POST", "/v1/pvp/leave", p.tokenB);
    check(leaveB.status == 200 && !body_of(leaveB).value("leftQueue", true) && p.queued(kCharacterA),
          "P18C3: B's leave does not remove A from the queue");

    const service::HttpResponse joinB = p.call("POST", "/v1/pvp/join", p.tokenB, R"({"mode":"Arena3v3"})");
    const json joinBDoc = body_of(joinB);
    check(joinB.status == 200 && joinBDoc.value("message", "") == "launched" && joinBDoc.value("inMatch", false),
          "P18C3: B joins and the two-guest match starts");
    check(p.in_match(kCharacterA) && p.in_match(kCharacterB), "P18C3: A and B are both in the match");
    const json matchA = body_of(p.call("GET", "/v1/pvp/status", p.tokenA));
    check(matchA.value("state", "") == "inMatch" && matchA.value("mode", "") == "Arena3v3" && matchA.value("team", 0) != 0
              && matchA.value("timeLeftSeconds", 0) > 0,
          "P18C3: A's status shows the Arena match, its team, and the time left");
    check(matchA.contains("queues") && matchA["queues"].value("Arena3v3", -1) == 0, "P18C3: the queue is empty after the launch");
    check(matchA.value("team", 0) != body_of(p.call("GET", "/v1/pvp/status", p.tokenB)).value("team", 0),
          "P18C3: A and B are on different teams");

    const service::HttpResponse leaveA = p.call("POST", "/v1/pvp/leave", p.tokenA);
    check(leaveA.status == 200 && body_of(leaveA).value("leftMatch", false) && !p.in_match(kCharacterA),
          "P18C3: A leaves the match");
    check(body_of(p.call("GET", "/v1/pvp/status", p.tokenA)).value("inMatch", true) == false, "P18C3: A's status is no longer in a match");
}

void p18c4(const Options&) {
    P18C p;
    check(p.call("POST", "/v1/pvp/join", p.tokenA, R"({"mode":"OutpostRush"})").status == 200 && p.queued(kCharacterA),
          "P18C4: A queues for OutpostRush");
    const json queued = body_of(p.call("GET", "/v1/pvp/status", p.tokenA));
    check(queued.value("state", "") == "queued" && queued.value("mode", "") == "OutpostRush", "P18C4: status shows the OutpostRush queue");
    const service::HttpResponse leave = p.call("POST", "/v1/pvp/leave", p.tokenA, "{}");
    check(leave.status == 200 && body_of(leave).value("leftQueue", false) && !p.queued(kCharacterA), "P18C4: A leaves the queue");
    check(body_of(p.call("GET", "/v1/pvp/status", p.tokenA)).value("state", "") == "none", "P18C4: status is none after leaving");
}

void p18c5(const Options&) {
    P18C p;
    int limited = 0;
    int ok = 0;
    service::HttpResponse last;
    for (int i = 0; i < 11; ++i) {
        last = p.call("GET", "/v1/pvp/status", p.tokenA);
        if (last.status == 429) {
            ++limited;
        } else if (last.status == 200) {
            ++ok;
        }
    }
    check(ok == 10 && limited == 1 && last.status == 429, "P18C5: the 11th request in 10 s is 429 (ok " + std::to_string(ok) + ")");
    check(p.call("GET", "/v1/pvp/status", p.tokenB).status == 200, "P18C5: another session is not limited");
}


void p20a_flag(const Options&) {
    P18C p;
    const char* fromEnv = std::getenv("SOULWARDEN_GAMEDATA_DIR");
    const char* home = std::getenv("HOME");
    const std::filesystem::path dir = fromEnv != nullptr && *fromEnv != '\0'
                                          ? std::filesystem::path(fromEnv)
                                          : std::filesystem::path(home != nullptr ? home : "") / ".local/share/soulwarden/gamedata";
    check(p.fx.host.pois.load((dir / "poi-data.json").string()), "P20A: poi-data.json loads");

    check(p.call("POST", "/v1/pvp/flag", "", R"({"enabled":true})").status == 401, "P20A: flag without a session is 401");
    check(p.call("POST", "/v1/pvp/flag", "not-a-session", R"({"enabled":true})").status == 401, "P20A: flag with a bad session is 401");
    check(p.call("POST", "/v1/pvp/flag", p.tokenC, R"({"enabled":true})").status == 409, "P20A: flag when not in the world is 409");

    const service::HttpResponse outside = p.call("POST", "/v1/pvp/flag", p.tokenA, R"({"enabled":true})");
    check(outside.status == 409 && body_of(outside).value("error", "") == "not_in_settlement",
          "P20A: flagging outside a settlement is 409");
    check(!p.w().find_character(kCharacterA)->faction.pvpFlag, "P20A: refused flag leaves A unflagged");

    (void)p.w().travel(kCharacterA, state::WorldPosition{9339.5F, 2690.7F, 88.8F});
    (void)p.w().travel(kCharacterB, state::WorldPosition{9340.5F, 2690.7F, 88.8F});
    p.fx.host.steps(3, {&p.fx.clientA, &p.fx.clientB});
    check(p.w().in_settlement(*p.w().find_character(kCharacterA)), "P20A: A is inside Windsward");

    const service::HttpResponse on = p.call("POST", "/v1/pvp/flag", p.tokenA, R"({"enabled":true})");
    const json onDoc = body_of(on);
    check(on.status == 200 && onDoc.contains("flag") && onDoc["flag"].value("pvpFlag", false),
          "P20A: flag on succeeds inside a settlement");
    check(p.w().find_character(kCharacterA)->faction.pvpFlag, "P20A: A is flagged");
    check(!p.w().find_character(kCharacterB)->faction.pvpFlag, "P20A: B stays unflagged");
    check(!p.w().factions().can_attack_player(*p.w().find_character(kCharacterA), *p.w().find_character(kCharacterB)),
          "P20A: flagged A cannot attack unflagged B");
    check(!p.w().factions().can_attack_player(*p.w().find_character(kCharacterB), *p.w().find_character(kCharacterA)),
          "P20A: unflagged B cannot attack flagged A");

    const json status = body_of(p.call("GET", "/v1/pvp/status", p.tokenA));
    check(status.contains("flag") && status["flag"].value("pvpFlag", false), "P20A: status reports the flag on");

    check(p.call("POST", "/v1/pvp/flag", p.tokenA, R"({"enabled":true,"ffa":true})").status == 400, "P20A: extra key is 400");
    check(p.call("POST", "/v1/pvp/flag", p.tokenA, R"({"enabled":"yes"})").status == 400, "P20A: non-boolean enabled is 400");

    const service::HttpResponse off = p.call("POST", "/v1/pvp/flag", p.tokenA, R"({"enabled":false})");
    check(off.status == 200 && !body_of(off)["flag"].value("pvpFlag", true) && !p.w().find_character(kCharacterA)->faction.pvpFlag,
          "P20A: flag off inside a settlement clears the flag");
}

void p20a_flag_rate(const Options&) {
    P18C p;
    int limited = 0;
    int other = 0;
    service::HttpResponse last;
    for (int i = 0; i < 11; ++i) {
        last = p.call("POST", "/v1/pvp/flag", p.tokenB, R"({"enabled":true})");
        if (last.status == 429) {
            ++limited;
        } else {
            ++other;
        }
    }
    check(limited == 1 && last.status == 429, "P20A: the 11th flag request in 10 s is 429");
    check(other == 10, "P20A: the first 10 flag requests are not rate limited");
}

} // namespace

std::vector<Case> phase18c_cases() {
    return {
        {"P18C1_guest_pvp_requires_session", "Phase 18C: guest PvP endpoints need a guest session; no session, bad session, or admin token only is 401", p18c1},
        {"P18C2_guest_pvp_rejects_modes_and_extras", "Phase 18C: unknown modes, extra parameters, character ids, and accounts not in the world are refused", p18c2},
        {"P18C3_guest_pvp_join_match_status_leave", "Phase 18C: join queues only the caller's character, two guests start a match, status and leave follow", p18c3},
        {"P18C4_guest_pvp_leave_queue", "Phase 18C: leave removes the caller from the queue", p18c4},
        {"P18C5_guest_pvp_rate_limit", "Phase 18C: more than 10 requests in 10 s per session is 429", p18c5},
        {"P20A1_guest_pvp_flag", "Phase 20A: guest flag needs a session, follows settlement rules, toggles, and leaves unflagged players immune", p20a_flag},
        {"P20A2_guest_pvp_flag_rate_limit", "Phase 20A: guest flag shares the PvP rate limit of 10 requests in 10 s", p20a_flag_rate},
    };
}

} // namespace soulwarden::backend::tests

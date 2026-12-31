// Phase 18C: friend-safe guest PvP endpoints (POST /v1/pvp/join, POST /v1/pvp/leave, GET /v1/pvp/status).
// Phase 20A: POST /v1/pvp/flag sets the open-world PvP flag of the caller, and status reports it.
//
// A guest launcher of a signed-in friend calls these routes with its guest session (X-Soulwarden-Session or
// Authorization: Bearer). A route acts only on the in-world character of the account of that session: it never takes a
// character id from the request, and it never reads or honors an admin token. The match settings are fixed
// (minPlayers = 2, the standard score, time, respawn, and map of the mode).

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>

#include <nlohmann/json.hpp>

#include "core/logging/log.h"
#include "server/http/routes.h"
#include "service/guest_auth.h"
#include "world/factions.h"
#include "world/instances.h"

namespace soulwarden::backend::server::http {
namespace {

using nlohmann::json;

/** Requests of one guest session in the window. */
constexpr std::size_t kPvpRateLimit = 10;
constexpr std::chrono::seconds kPvpRateWindow{10};

/** Sliding window of the request times of each guest session token. */
class PvpRateLimiter {
public:
    /** @return True when the request is allowed (and counted). */
    bool allow(const std::string& token, std::chrono::steady_clock::time_point now) {
        const std::lock_guard<std::mutex> lock(m_mutex);
        if (m_windows.size() > 1024) {
            for (auto it = m_windows.begin(); it != m_windows.end();) {
                if (it->second.empty() || now - it->second.back() >= kPvpRateWindow) {
                    it = m_windows.erase(it);
                } else {
                    ++it;
                }
            }
        }
        std::deque<std::chrono::steady_clock::time_point>& window = m_windows[token];
        while (!window.empty() && now - window.front() >= kPvpRateWindow) {
            window.pop_front();
        }
        if (window.size() >= kPvpRateLimit) {
            return false;
        }
        window.push_back(now);
        return true;
    }

private:
    std::mutex m_mutex;
    std::unordered_map<std::string, std::deque<std::chrono::steady_clock::time_point>> m_windows;
};

PvpRateLimiter& pvp_rate_limiter() {
    static PvpRateLimiter limiter;
    return limiter;
}

service::HttpResponse error_reply(int status, const char* error, const std::string& message) {
    return json_reply(status, json{{"ok", false}, {"error", error}, {"message", message}}.dump());
}

/** The session of the request, after the host, auth, and rate-limit checks. */
struct Caller {
    std::optional<service::GuestSession> session;
    service::HttpResponse refusal;
};

Caller authenticate(const Services& services, const RouteContext& context) {
    Caller caller;
    if (!context.request.host.empty()) {
        caller.refusal = json_reply(403, R"({"error":"forbidden"})");
        return caller;
    }
    if (services.guestAuth == nullptr) {
        caller.refusal = error_reply(500, "auth_unavailable", "Guest sign-in is not available.");
        return caller;
    }
    const std::string token = service::GuestAuth::extract_session_token(context.request);
    caller.session = token.empty() ? std::nullopt : services.guestAuth->lookup_session(token);
    if (!caller.session.has_value()) {
        caller.refusal = error_reply(401, "unauthorized", "Sign in with the guest launcher first.");
        return caller;
    }
    if (!pvp_rate_limiter().allow(token, std::chrono::steady_clock::now())) {
        caller.session.reset();
        caller.refusal = error_reply(429, "rate_limited", "Too many PvP requests: at most 10 in 10 seconds.");
        caller.refusal.headers.push_back({"Retry-After", "10"});
    }
    return caller;
}

/** The in-world character of the account of a Steam id. World thread. */
std::string in_world_character(world::World& target, const std::string& steamId) {
    const auto account = target.store().find_account_of_steam_id(steamId);
    if (!account) {
        return {};
    }
    std::string selected;
    int best = 0;
    for (const state::Character& character : target.store().list_characters(account->personaId)) {
        const world::Entity* entity = target.find_character(character.characterId);
        if (entity == nullptr) {
            continue;
        }
        const int score = entity->owner != 0 ? 2 : 1;
        if (score > best) {
            selected = character.characterId;
            best = score;
        }
    }
    return selected;
}

service::HttpResponse not_in_world() {
    return error_reply(409, "not_in_world", "Your character is not in the world. Enter the world with the game first.");
}

service::HttpResponse in_world(const Services& services, std::function<service::HttpResponse(world::World&)> task) {
    world::CallStatus status = world::CallStatus::done;
    auto reply = services.world.call<service::HttpResponse>(std::move(task), kWorldCallLimit, &status);
    if (reply) {
        return *reply;
    }
    return status == world::CallStatus::notStarted
               ? error_reply(503, "world_busy", "The world did not start the request: nothing changed.")
               : error_reply(500, "world_error", "The request stopped with an error: the state is not known.");
}

json queues_json(const world::PvpModeStatus& status) {
    json queues = {{"Arena3v3", 0}, {"OutpostRush", 0}, {"War", 0}, {"CaptureTheFlag", 0}};
    for (const world::PvpQueueEntry& entry : status.queues) {
        const std::string mode = world::Instances::canonical_pvp_mode(entry.kind);
        if (queues.contains(mode)) {
            queues[mode] = queues[mode].get<int>() + 1;
        }
    }
    return queues;
}

void add_flag_json(json& reply, const world::Entity* entity);

/** The state of one character, without the ids of other characters. World thread. */
json character_state_json(world::World& target, const std::string& character) {
    const world::PvpModeStatus st = target.instances().pvp_mode_status(character);
    json reply = {{"ok", true},
                  {"state", "none"},
                  {"mode", ""},
                  {"queued", false},
                  {"inMatch", false},
                  {"team", 0},
                  {"instanceId", 0ULL},
                  {"map", ""},
                  {"scores", {0, 0}},
                  {"kills", {0, 0}},
                  {"targetScore", 0},
                  {"round", 0},
                  {"finished", false},
                  {"timeLeftSeconds", 0},
                  {"queuedSeconds", 0}};
    if (st.characterQueue.has_value()) {
        const auto waited = target.clock().now() - st.characterQueue->queuedAt;
        reply["state"] = "queued";
        reply["mode"] = world::Instances::canonical_pvp_mode(st.characterQueue->kind);
        reply["queued"] = true;
        reply["queuedSeconds"] = std::max<std::int64_t>(0, std::chrono::duration_cast<std::chrono::seconds>(waited).count());
    }
    if (st.characterMatch.has_value()) {
        const world::Instance& inst = *st.characterMatch;
        const auto left = inst.pvpMatch.endsAt - target.clock().now();
        reply["state"] = inst.pvpMatch.finished ? "finished" : "inMatch";
        reply["mode"] = world::Instances::canonical_pvp_mode(inst.pvpMatch.kind);
        reply["inMatch"] = true;
        reply["team"] = st.characterTeam;
        reply["instanceId"] = inst.id;
        reply["map"] = inst.map;
        reply["scores"] = {inst.pvpMatch.scores[0], inst.pvpMatch.scores[1]};
        reply["kills"] = {inst.pvpMatch.kills[0], inst.pvpMatch.kills[1]};
        reply["targetScore"] = inst.pvpMatch.targetScore;
        reply["round"] = inst.pvpMatch.round;
        reply["finished"] = inst.pvpMatch.finished;
        reply["timeLeftSeconds"] =
            inst.pvpMatch.finished ? 0 : std::max<std::int64_t>(0, std::chrono::duration_cast<std::chrono::seconds>(left).count());
    }
    reply["queues"] = queues_json(st);
    add_flag_json(reply, target.find_character(character));
    return reply;
}

/** Phase 20A: the open-world PvP flag of the caller. World thread. */
void add_flag_json(json& reply, const world::Entity* entity) {
    json flag = {{"pvpFlag", false}, {"ffaFlag", false}, {"pending", false}, {"pendingTimepointNs", 0ULL}};
    if (entity != nullptr) {
        flag["pvpFlag"] = entity->faction.pvpFlag;
        flag["ffaFlag"] = entity->faction.ffaFlag;
        flag["pending"] = entity->faction.pendingPvpFlag;
        flag["pendingTimepointNs"] = entity->faction.pendingPvpTimepointNs;
    }
    reply["flag"] = flag;
}

bool is_guest_pvp_mode(const std::string& mode) {
    return mode == "Arena3v3" || mode == "OutpostRush" || mode == "War" || mode == "CaptureTheFlag";
}

service::HttpResponse post_pvp_join(const Services& services, const RouteContext& context) {
    Caller caller = authenticate(services, context);
    if (!caller.session.has_value()) {
        return caller.refusal;
    }
    if (!context.request.query.empty()) {
        return error_reply(400, "invalid_request", "Query parameters are not accepted: send {\"mode\":...} only.");
    }
    const json body = json::parse(context.request.body, nullptr, false);
    if (!body.is_object() || !body.contains("mode") || !body["mode"].is_string()) {
        return error_reply(400, "invalid_request", "Expected JSON object {\"mode\":\"Arena3v3|OutpostRush|War|CaptureTheFlag\"}.");
    }
    for (const auto& [key, value] : body.items()) {
        if (key != "mode") {
            return error_reply(400, "invalid_request", "Only \"mode\" is accepted (no extra parameters).");
        }
    }
    const std::string mode = body["mode"].get<std::string>();
    if (!is_guest_pvp_mode(mode)) {
        return error_reply(400, "unknown_mode", "Unknown mode: use Arena3v3, OutpostRush, War, or CaptureTheFlag.");
    }
    const std::string username = caller.session->username;
    return in_world(services, [steamId = caller.session->steamId, username, mode](world::World& target) {
        const std::string character = in_world_character(target, steamId);
        if (character.empty()) {
            return not_in_world();
        }
        world::PvpMatchOptions options;  // Fixed guest defaults: minPlayers 2, standard settings.
        const world::PvpQueueResult res = target.instances().queue_pvp_mode(character, mode, options);
        if (!res.ok()) {
            const int status = res.error == world::InstanceError::notInWorld ? 409 : 400;
            service::HttpResponse reply = error_reply(status, res.error == world::InstanceError::notInWorld ? "not_in_world" : "join_refused",
                                                      world::instance_error_text(res.error));
            log::write("pvp: guest '%s' join %s refused: %s", username.c_str(), mode.c_str(), world::instance_error_text(res.error));
            return reply;
        }
        log::write("pvp: guest '%s' joined %s: %s (queue %zu)", username.c_str(), mode.c_str(),
                   res.launched ? "match started" : "queued", res.queueSize);
        json reply = character_state_json(target, character);
        reply["message"] = res.launched ? "launched" : "queued";
        reply["launched"] = res.launched;
        reply["queueSize"] = res.queueSize;
        if (res.launched) {
            reply["team"] = res.team;
        }
        return json_reply(200, reply.dump());
    });
}

service::HttpResponse post_pvp_leave(const Services& services, const RouteContext& context) {
    Caller caller = authenticate(services, context);
    if (!caller.session.has_value()) {
        return caller.refusal;
    }
    if (!context.request.query.empty()) {
        return error_reply(400, "invalid_request", "Query parameters are not accepted.");
    }
    if (!context.request.body.empty()) {
        const json body = json::parse(context.request.body, nullptr, false);
        if (!body.is_object() || !body.empty()) {
            return error_reply(400, "invalid_request", "Leave takes no parameters: send an empty body or {}.");
        }
    }
    const std::string username = caller.session->username;
    return in_world(services, [steamId = caller.session->steamId, username](world::World& target) {
        const std::string character = in_world_character(target, steamId);
        if (character.empty()) {
            return not_in_world();
        }
        const bool leftQueue = target.instances().leave_pvp_queue(character);
        bool leftMatch = false;
        if (const world::Instance* inst = target.instances().instance_of(character);
            inst != nullptr && inst->pvpMatch.kind != world::PvpModeKind::none) {
            const world::InstanceResult res = target.instances().leave(character, world::InstanceLeave::request);
            if (res.error != world::InstanceError::none) {
                log::write("pvp: guest '%s' leave refused: %s", username.c_str(), world::instance_error_text(res.error));
                return error_reply(400, "leave_refused", world::instance_error_text(res.error));
            }
            leftMatch = true;
        }
        log::write("pvp: guest '%s' left: queue=%s match=%s", username.c_str(), leftQueue ? "yes" : "no", leftMatch ? "yes" : "no");
        json reply = character_state_json(target, character);
        reply["message"] = "done";
        reply["leftQueue"] = leftQueue;
        reply["leftMatch"] = leftMatch;
        return json_reply(200, reply.dump());
    });
}

service::HttpResponse get_pvp_status(const Services& services, const RouteContext& context) {
    Caller caller = authenticate(services, context);
    if (!caller.session.has_value()) {
        return caller.refusal;
    }
    return in_world(services, [steamId = caller.session->steamId](world::World& target) {
        const std::string character = in_world_character(target, steamId);
        if (character.empty()) {
            // A friend who is not in the world still sees the open queues.
            json reply = {{"ok", true},      {"state", "notInWorld"}, {"mode", ""},    {"queued", false},
                          {"inMatch", false}, {"team", 0},            {"instanceId", 0ULL}, {"map", ""},
                          {"scores", {0, 0}}, {"kills", {0, 0}},      {"targetScore", 0}, {"round", 0},
                          {"finished", false}, {"timeLeftSeconds", 0}, {"queuedSeconds", 0},
                          {"queues", queues_json(target.instances().pvp_mode_status())}};
            add_flag_json(reply, nullptr);
            return json_reply(200, reply.dump());
        }
        return json_reply(200, character_state_json(target, character).dump());
    });
}


service::HttpResponse post_pvp_flag(const Services& services, const RouteContext& context) {
    Caller caller = authenticate(services, context);
    if (!caller.session.has_value()) {
        return caller.refusal;
    }
    if (!context.request.query.empty()) {
        return error_reply(400, "invalid_request", "Query parameters are not accepted: send {\"enabled\":true|false} only.");
    }
    const json body = json::parse(context.request.body, nullptr, false);
    if (!body.is_object() || !body.contains("enabled") || !body["enabled"].is_boolean()) {
        return error_reply(400, "invalid_request", "Expected JSON object {\"enabled\":true|false}.");
    }
    for (const auto& [key, value] : body.items()) {
        if (key != "enabled") {
            return error_reply(400, "invalid_request", "Only \"enabled\" is accepted (no extra parameters).");
        }
    }
    const bool enabled = body["enabled"].get<bool>();
    const std::string username = caller.session->username;
    return in_world(services, [steamId = caller.session->steamId, username, enabled](world::World& target) {
        const std::string character = in_world_character(target, steamId);
        if (character.empty()) {
            return not_in_world();
        }
        world::Entity* entity = target.find_character(character);
        if (entity == nullptr) {
            return not_in_world();
        }
        // Same rules as the admin command, without force: flagging only in a settlement, unflagging immediate there
        // and pending for 30 s outside it. Faction PvP only (no FFA from the guest route).
        const world::PvpFlagResult result = target.factions().request_pvp_flag(*entity, enabled, false, false);
        if (!result.ok()) {
            const char* code = result.error == world::FactionError::notInWorld ? "not_in_world"
                               : result.error == world::FactionError::notInSanctuary ? "not_in_settlement"
                               : result.error == world::FactionError::noFaction ? "no_faction"
                                                                               : "flag_refused";
            const int status = 409;
            log::write("pvp: guest '%s' flag %s refused: %s", username.c_str(), enabled ? "on" : "off",
                       world::faction_error_text(result.error));
            return error_reply(status, code, world::faction_error_text(result.error));
        }
        log::write("pvp: guest '%s' flag %s: pvpFlag=%d pending=%d", username.c_str(), enabled ? "on" : "off",
                   result.pvpFlag ? 1 : 0, result.pending ? 1 : 0);
        json reply = character_state_json(target, character);
        reply["message"] = "done";
        return json_reply(200, reply.dump());
    });
}

} // namespace

void register_guest_pvp_routes(Router& router, const Services& services) {
    const auto bind = [&services](service::HttpResponse (*handler)(const Services&, const RouteContext&)) {
        return [&services, handler](const RouteContext& context) { return handler(services, context); };
    };
    router.add("POST", "", "/v1/pvp/join", "pvp.join", bind(post_pvp_join));
    router.add("POST", "", "/v1/pvp/leave", "pvp.leave", bind(post_pvp_leave));
    router.add("GET", "", "/v1/pvp/status", "pvp.status", bind(get_pvp_status));
    router.add("POST", "", "/v1/pvp/flag", "pvp.flag", bind(post_pvp_flag));
}

} // namespace soulwarden::backend::server::http

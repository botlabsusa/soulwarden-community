// Phase 20C: friend-safe guest Trading Post and storage routes.
//
//   GET  /v1/market    list or search the open sell orders; mine=1 lists the orders of the caller
//   POST /v1/market    action buy | sell | cancel
//   GET  /v1/storage   the storage sheds of the caller (one settlement, or all)
//   POST /v1/storage   action deposit | withdraw | search
//
// A signed-in guest calls these routes with its guest session (X-Soulwarden-Session or Authorization: Bearer), with the
// same host, auth, and rate-limit checks as /v1/pvp. A route acts only on the in-world character of the account of that
// session: a character id or a Steam id in the query or in the body is refused, and an admin token is not read. The
// actions call the same TradingPost and StorageShed methods as /admin/v1/market and /admin/v1/storage, so the fees, the
// ownership checks, and the transactions that move an item are the same. The admin paths refresh_synthetic and
// auto_buyback stay admin only.

#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <initializer_list>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>

#include <nlohmann/json.hpp>

#include "server/http/character_commands.h"
#include "server/http/routes.h"
#include "server/http/services.h"
#include "service/guest_auth.h"
#include "world/storage_shed.h"
#include "world/trading_post.h"
#include "world/world.h"

namespace soulwarden::backend::server::http {
namespace {

using nlohmann::json;

/** Requests of one guest session in the window (the limit of /v1/pvp). */
constexpr std::size_t kRateLimit = 10;
constexpr std::chrono::seconds kRateWindow{10};

class RateLimiter {
public:
    bool allow(const std::string& token, std::chrono::steady_clock::time_point now) {
        const std::lock_guard<std::mutex> lock(m_mutex);
        if (m_windows.size() > 1024) {
            for (auto it = m_windows.begin(); it != m_windows.end();) {
                if (it->second.empty() || now - it->second.back() >= kRateWindow) {
                    it = m_windows.erase(it);
                } else {
                    ++it;
                }
            }
        }
        std::deque<std::chrono::steady_clock::time_point>& window = m_windows[token];
        while (!window.empty() && now - window.front() >= kRateWindow) {
            window.pop_front();
        }
        if (window.size() >= kRateLimit) {
            return false;
        }
        window.push_back(now);
        return true;
    }

private:
    std::mutex m_mutex;
    std::unordered_map<std::string, std::deque<std::chrono::steady_clock::time_point>> m_windows;
};

RateLimiter& rate_limiter() {
    static RateLimiter limiter;
    return limiter;
}

service::HttpResponse error_reply(int status, const char* error, const std::string& message) {
    return json_reply(status, json{{"ok", false}, {"error", error}, {"message", message}}.dump());
}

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
    if (!rate_limiter().allow(token, std::chrono::steady_clock::now())) {
        caller.session.reset();
        caller.refusal = error_reply(429, "rate_limited", "Too many Trading Post or storage requests: at most 10 in 10 seconds.");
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

service::HttpResponse not_in_world() {
    return error_reply(409, "not_in_world", "Your character is not in the world. Enter the world with the game first.");
}

bool is_identity_key(const std::string& key) {
    return key == "character" || key == "characterId" || key == "steamId" || key == "steam_id" || key == "account";
}

/** Refuses a query that names a character or an account, or that has a parameter outside the allowed list. */
std::optional<service::HttpResponse> check_query(const RouteContext& context, std::initializer_list<const char*> allowed) {
    const std::string& raw = context.request.query;
    std::size_t start = 0;
    while (start < raw.size()) {
        const std::size_t amp = raw.find('&', start);
        const std::string part = raw.substr(start, amp == std::string::npos ? std::string::npos : amp - start);
        const std::size_t eq = part.find('=');
        const std::string key = eq == std::string::npos ? part : part.substr(0, eq);
        if (is_identity_key(key)) {
            return error_reply(400, "bad_request", "The query parameter '" + key + "' is not accepted: the route uses your own character.");
        }
        bool ok = false;
        for (const char* name : allowed) {
            ok = ok || key == name;
        }
        if (!ok && !key.empty()) {
            return error_reply(400, "bad_request", "Unknown query parameter '" + key + "'.");
        }
        if (amp == std::string::npos) {
            break;
        }
        start = amp + 1;
    }
    return std::nullopt;
}

bool parse_body(const RouteContext& context, json& body, service::HttpResponse& refusal) {
    if (context.request.body.empty()) {
        refusal = error_reply(400, "bad_request", "The request needs a JSON object body.");
        return false;
    }
    body = json::parse(context.request.body, nullptr, false);
    if (!body.is_object()) {
        refusal = error_reply(400, "bad_request", "The body is not a JSON object.");
        return false;
    }
    for (const auto& [key, value] : body.items()) {
        if (is_identity_key(key)) {
            refusal = error_reply(400, "bad_request", "The field '" + key + "' is not accepted: the route uses your own character.");
            return false;
        }
    }
    return true;
}

/** A whole number field. False with a refusal when the field is present and not a whole number, or missing when required. */
bool read_uint(const json& body, const char* key, std::uint64_t& out, bool required, service::HttpResponse& refusal) {
    if (!body.contains(key)) {
        if (required) {
            refusal = error_reply(400, "bad_request", std::string("Missing field '") + key + "'.");
            return false;
        }
        return true;
    }
    const json& v = body[key];
    if (!v.is_number_unsigned() && !(v.is_number_integer() && v.get<std::int64_t>() >= 0)) {
        refusal = error_reply(400, "bad_request", std::string("The field '") + key + "' must be a whole number.");
        return false;
    }
    out = v.get<std::uint64_t>();
    return true;
}

std::optional<std::uint32_t> settlement_of(const json& body, const char* key) {
    if (!body.contains(key)) {
        return std::nullopt;
    }
    const json& v = body[key];
    if (v.is_number_unsigned() && v.get<std::uint64_t>() <= 0xFFFFFFFFULL) {
        const auto id = static_cast<std::uint32_t>(v.get<std::uint64_t>());
        return world::StorageShed::find_settlement(id) != nullptr ? std::optional<std::uint32_t>(id) : std::nullopt;
    }
    if (v.is_string()) {
        if (const auto* info = world::StorageShed::find_settlement_by_name(v.get<std::string>())) {
            return info->id;
        }
    }
    return std::nullopt;
}

service::HttpResponse get_market(const Services& services, const RouteContext& context) {
    const Caller caller = authenticate(services, context);
    if (!caller.session) {
        return caller.refusal;
    }
    if (auto bad = check_query(context, {"query", "mine", "status", "limit"})) {
        return *bad;
    }
    const commands::QueryArguments query(context.request);
    const std::string search = query.text("query").value_or("");
    const std::string mineText = query.text("mine").value_or("0");
    const bool mine = mineText == "1" || mineText == "true";
    const std::string statusFilter = query.text("status").value_or("");
    std::size_t limit = 100;
    if (const auto limText = query.text("limit")) {
        try {
            const long v = std::stol(*limText);
            if (v > 0 && v <= 500) {
                limit = static_cast<std::size_t>(v);
            }
        } catch (...) {
        }
    }
    const std::string steamId = caller.session->steamId;
    return in_world(services, [=](world::World& target) {
        const std::string selected = in_world_character(target, steamId);
        if (selected.empty()) {
            return not_in_world();
        }
        const auto& tuning = target.solo_tuning();
        json orders = json::array();
        if (mine) {
            for (const auto& r : target.trading_post().my_orders(
                     selected, statusFilter.empty() ? std::nullopt : std::optional<std::string_view>(statusFilter))) {
                orders.push_back(target.trading_post().order_to_json(r));
            }
        } else {
            for (const auto& r : target.trading_post().browse_orders(search, std::nullopt, true, limit)) {
                orders.push_back(target.trading_post().order_to_json(r));
            }
        }
        return json_reply(200, json{
                                   {"ok", true},
                                   {"mine", mine},
                                   {"taxRate", tuning.tradingPostTaxRate},
                                   {"listingFeeRate", tuning.tradingPostListingFeeRate},
                                   {"count", orders.size()},
                                   {"orders", orders},
                               }.dump());
    });
}

service::HttpResponse post_market(const Services& services, const RouteContext& context) {
    const Caller caller = authenticate(services, context);
    if (!caller.session) {
        return caller.refusal;
    }
    if (auto bad = check_query(context, {})) {
        return *bad;
    }
    json body;
    service::HttpResponse refusal;
    if (!parse_body(context, body, refusal)) {
        return refusal;
    }
    if (!body.contains("action") || !body["action"].is_string()) {
        return error_reply(400, "bad_request", "Missing string field 'action'.");
    }
    const std::string action = body["action"].get<std::string>();
    std::uint64_t orderId = 0;
    std::uint64_t quantity = 1;
    std::uint64_t bagSlot = 0;
    std::uint64_t unitPriceCents = 0;
    std::uint64_t durationDays = 14;
    std::uint64_t settlementId = 12;
    if (action == "buy") {
        if (!read_uint(body, "orderId", orderId, true, refusal) || !read_uint(body, "quantity", quantity, false, refusal)) {
            return refusal;
        }
    } else if (action == "sell") {
        if (!read_uint(body, "bagSlot", bagSlot, true, refusal) || !read_uint(body, "quantity", quantity, false, refusal)
            || !read_uint(body, "unitPriceCents", unitPriceCents, true, refusal)
            || !read_uint(body, "durationDays", durationDays, false, refusal)
            || !read_uint(body, "settlementId", settlementId, false, refusal)) {
            return refusal;
        }
        if (bagSlot > 0xFFFFFFFFULL || durationDays > 0xFFFFFFFFULL || settlementId > 0xFFFFFFFFULL) {
            return error_reply(400, "bad_request", "A field is too large.");
        }
    } else if (action == "cancel") {
        if (!read_uint(body, "orderId", orderId, true, refusal)) {
            return refusal;
        }
    } else {
        return error_reply(400, "bad_request", "Unknown market action '" + action + "': use buy, sell, or cancel.");
    }
    if (quantity == 0 || quantity > 0xFFFFFFFFULL) {
        return error_reply(400, "bad_request", "The field 'quantity' must be from 1 to 4294967295.");
    }
    const std::string steamId = caller.session->steamId;
    return in_world(services, [=](world::World& target) -> service::HttpResponse {
        const std::string selected = in_world_character(target, steamId);
        if (selected.empty()) {
            return not_in_world();
        }
        if (action == "buy") {
            const auto res = target.trading_post().buy_order(selected, orderId, static_cast<std::uint32_t>(quantity));
            if (!res.ok()) {
                return error_reply(400, "market_refused", world::market_error_text(res.error));
            }
            return json_reply(200, json{
                                       {"ok", true},
                                       {"orderId", res.orderId},
                                       {"itemId", res.itemId},
                                       {"quantity", res.quantity},
                                       {"unitPriceCents", res.unitPriceCents},
                                       {"subtotalCents", res.subtotalCents},
                                       {"tradingTaxCents", res.tradingTaxCents},
                                       {"totalCostCents", res.totalCostCents},
                                       {"newBalanceCents", res.newBalanceCents},
                                   }.dump());
        }
        if (action == "sell") {
            const auto res = target.trading_post().place_sell_order(
                selected, static_cast<std::uint32_t>(bagSlot), static_cast<std::uint32_t>(quantity), unitPriceCents,
                static_cast<std::uint32_t>(durationDays), static_cast<std::uint32_t>(settlementId));
            if (!res.ok()) {
                return error_reply(400, "market_refused", world::market_error_text(res.error));
            }
            return json_reply(200, json{
                                       {"ok", true},
                                       {"order", target.trading_post().order_to_json(res.order)},
                                       {"listingFeeCents", res.listingFeeCents},
                                       {"transactionChargePerUnitCents", res.transactionChargePerUnitCents},
                                       {"earningPerUnitCents", res.earningPerUnitCents},
                                       {"newBalanceCents", res.newBalanceCents},
                                   }.dump());
        }
        const auto res = target.trading_post().cancel_order(selected, orderId);
        if (!res.ok()) {
            return error_reply(400, "market_refused", world::market_error_text(res.error));
        }
        return json_reply(200, json{
                                   {"ok", true},
                                   {"orderId", res.orderId},
                                   {"itemId", res.itemId},
                                   {"returnedQuantity", res.returnedQuantity},
                                   {"returnedToStorage", res.returnedToStorage},
                               }.dump());
    });
}

service::HttpResponse get_storage(const Services& services, const RouteContext& context) {
    const Caller caller = authenticate(services, context);
    if (!caller.session) {
        return caller.refusal;
    }
    if (auto bad = check_query(context, {"settlement", "sort"})) {
        return *bad;
    }
    const commands::QueryArguments query(context.request);
    const std::string settlementParam = query.text("settlement").value_or("");
    const std::string sortMode = query.text("sort").value_or("slot");
    const std::string steamId = caller.session->steamId;
    return in_world(services, [=](world::World& target) {
        const std::string selected = in_world_character(target, steamId);
        if (selected.empty()) {
            return not_in_world();
        }
        if (!settlementParam.empty()) {
            const world::SettlementInfo* info = world::StorageShed::find_settlement_by_name(settlementParam);
            if (info == nullptr) {
                return error_reply(400, "bad_request", "Unknown settlement '" + settlementParam + "'.");
            }
            json reply = target.storage_shed().summary_to_json(target.storage_shed().shed_summary(selected, info->id, sortMode));
            reply["ok"] = true;
            reply["sort"] = sortMode;
            return json_reply(200, reply.dump());
        }
        json sheds = json::array();
        for (const auto& s : target.storage_shed().all_sheds_summary(selected)) {
            sheds.push_back(target.storage_shed().summary_to_json(s));
        }
        return json_reply(200, json{{"ok", true}, {"settlementCount", sheds.size()}, {"sheds", sheds}}.dump());
    });
}

service::HttpResponse post_storage(const Services& services, const RouteContext& context) {
    const Caller caller = authenticate(services, context);
    if (!caller.session) {
        return caller.refusal;
    }
    if (auto bad = check_query(context, {})) {
        return *bad;
    }
    json body;
    service::HttpResponse refusal;
    if (!parse_body(context, body, refusal)) {
        return refusal;
    }
    if (!body.contains("action") || !body["action"].is_string()) {
        return error_reply(400, "bad_request", "Missing string field 'action'.");
    }
    const std::string action = body["action"].get<std::string>();
    std::optional<std::uint32_t> quantity;
    if (body.contains("quantity")) {
        std::uint64_t q = 0;
        if (!read_uint(body, "quantity", q, false, refusal)) {
            return refusal;
        }
        if (q > 0xFFFFFFFFULL) {
            return error_reply(400, "bad_request", "The field 'quantity' is too large.");
        }
        quantity = static_cast<std::uint32_t>(q);
    }
    std::uint64_t bagSlot = 0;
    std::uint64_t storageItemId = 0;
    std::optional<std::uint32_t> settlement;
    std::string search;
    if (action == "deposit") {
        settlement = settlement_of(body, "settlementId");
        if (!settlement) {
            return error_reply(400, "bad_request", "Invalid or missing settlementId.");
        }
        if (!read_uint(body, "bagSlot", bagSlot, true, refusal)) {
            return refusal;
        }
        if (bagSlot > 0xFFFFFFFFULL) {
            return error_reply(400, "bad_request", "The field 'bagSlot' is too large.");
        }
    } else if (action == "withdraw") {
        if (!read_uint(body, "storageItemId", storageItemId, true, refusal)) {
            return refusal;
        }
    } else if (action == "search") {
        if (body.contains("query")) {
            if (!body["query"].is_string()) {
                return error_reply(400, "bad_request", "The field 'query' must be a string.");
            }
            search = body["query"].get<std::string>();
        }
    } else {
        return error_reply(400, "bad_request", "Unknown storage action '" + action + "': use deposit, withdraw, or search.");
    }
    const std::string steamId = caller.session->steamId;
    return in_world(services, [=](world::World& target) -> service::HttpResponse {
        const std::string selected = in_world_character(target, steamId);
        if (selected.empty()) {
            return not_in_world();
        }
        if (action == "deposit") {
            const auto res = target.storage_shed().deposit(selected, *settlement, static_cast<std::uint32_t>(bagSlot), quantity);
            if (!res.ok()) {
                return error_reply(400, "storage_refused", world::storage_error_text(res.error));
            }
            return json_reply(200, json{
                                       {"ok", true},
                                       {"storageItemId", res.item.storageItemId},
                                       {"settlementId", res.item.settlementId},
                                       {"itemId", res.item.itemId},
                                       {"quantity", res.item.quantity},
                                       {"currentWeightTenths", res.currentWeightTenths},
                                       {"maxWeightTenths", res.maxWeightTenths},
                                   }.dump());
        }
        if (action == "withdraw") {
            // find_storage_item is keyed by the character: the id of a row of another character is not found.
            const auto res = target.storage_shed().withdraw(selected, storageItemId, quantity);
            if (!res.ok()) {
                return error_reply(400, "storage_refused", world::storage_error_text(res.error));
            }
            return json_reply(200, json{
                                       {"ok", true},
                                       {"storageItemId", storageItemId},
                                       {"remainingQuantity", res.item.quantity},
                                       {"currentWeightTenths", res.currentWeightTenths},
                                       {"maxWeightTenths", res.maxWeightTenths},
                                   }.dump());
        }
        json matches = json::array();
        for (const auto& r : target.storage_shed().search(selected, search)) {
            matches.push_back({{"storageItemId", r.storageItemId}, {"settlementId", r.settlementId},
                               {"itemId", r.itemId}, {"quantity", r.quantity}, {"gearScore", r.gearScore}});
        }
        return json_reply(200, json{{"ok", true}, {"count", matches.size()}, {"items", matches}}.dump());
    });
}

} // namespace

void register_guest_market_routes(Router& router, const Services& services) {
    const auto bind = [&services](service::HttpResponse (*handler)(const Services&, const RouteContext&)) {
        return [&services, handler](const RouteContext& context) { return handler(services, context); };
    };
    router.add("GET", "", "/v1/market", "market.guest_get", bind(get_market));
    router.add("POST", "", "/v1/market", "market.guest_post", bind(post_market));
    router.add("GET", "", "/v1/storage", "storage.guest_get", bind(get_storage));
    router.add("POST", "", "/v1/storage", "storage.guest_post", bind(post_storage));
}

} // namespace soulwarden::backend::server::http

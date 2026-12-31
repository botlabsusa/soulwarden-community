// Phase 20C: friend-safe guest Trading Post and storage routes (GET/POST /v1/market, GET/POST /v1/storage), through the
// HTTP router with two guest accounts whose characters are in the world.

#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>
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
#include "world/inventory.h"
#include "world/storage_shed.h"
#include "world/trading_post.h"

namespace soulwarden::backend::tests {
namespace {

using nlohmann::json;
using missionfix::Factions;
using missionfix::kCharacterA;
using missionfix::kCharacterB;

struct P20C {
    Factions fx;
    service::GuestAuth guestAuth;
    gamedata::AppearanceTables tables;
    std::unique_ptr<server::http::Services> services;
    server::http::Router router;
    std::string tokenA;
    std::string tokenB;
    std::string tokenC;  // A guest account whose Steam id has no character.

    P20C() {
        fx.start_factions();
        state::Store& store = fx.host.store;
        bool dup = false;
        const std::string hash = service::GuestAuth::hash_password("FriendPass99", 1000);
        check(store.create_guest_account("guest_a", hash, kSteamIdA, "Guest A", 1000, dup).has_value(), "P20C: guest A account");
        check(store.create_guest_account("guest_b", hash, kSteamIdB, "Guest B", 1000, dup).has_value(), "P20C: guest B account");
        check(store.create_guest_account("guest_c", hash, "76561202255239999", "Guest C", 1000, dup).has_value(), "P20C: guest C account");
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
        check(res.status == 200 && doc.is_object() && doc.contains("sessionToken"), "P20C: guest login " + user);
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

    /** The bag slot of the first stack of an item, or -1. */
    int slot_of(const char* who, const std::string& item) {
        const auto h = w().inventory().holdings(who);
        if (!h) {
            return -1;
        }
        for (std::size_t i = 0; i < h->bag.slots.size(); ++i) {
            if (h->bag.slots[i].item && h->bag.slots[i].item->itemId == item) {
                return static_cast<int>(i);
            }
        }
        return -1;
    }

    std::uint32_t bag_count(const char* who, const std::string& item) {
        std::uint32_t n = 0;
        const auto h = w().inventory().holdings(who);
        if (h) {
            for (const auto& s : h->bag.slots) {
                if (s.item && s.item->itemId == item) {
                    n += s.item->quantity;
                }
            }
        }
        return n;
    }

    std::uint32_t shed_count(const char* who, const std::string& item) {
        std::uint32_t n = 0;
        for (const auto& r : w().storage_shed().search(who, {})) {
            if (r.itemId == item) {
                n += r.quantity;
            }
        }
        return n;
    }
};

json body_of(const service::HttpResponse& res) {
    const json doc = json::parse(res.body, nullptr, false);
    return doc.is_object() ? doc : json::object();
}

void p20c1(const Options&) {
    P20C p;
    for (const auto& [method, path] : std::vector<std::pair<std::string, std::string>>{
             {"GET", "/v1/market"}, {"POST", "/v1/market"}, {"GET", "/v1/storage"}, {"POST", "/v1/storage"}}) {
        const std::string body = method == "POST" ? R"({"action":"search"})" : "";
        check(p.call(method, path, "", body).status == 401, "P20C1: " + method + " " + path + " without a session is 401");
        check(p.call(method, path, "not-a-session", body).status == 401, "P20C1: " + method + " " + path + " with a bad session is 401");
        check(p.call(method, path, "", body, "some-admin-token").status == 401,
              "P20C1: " + method + " " + path + " with only an admin token is 401");
    }
    check(p.call("GET", "/v1/market", p.tokenA).status == 200, "P20C1: a valid session lists the market");
    check(p.call("GET", "/v1/storage", p.tokenA).status == 200, "P20C1: a valid session lists its storage");
    check(p.call("GET", "/v1/market", p.tokenC).status == 409, "P20C1: a guest with no character in the world gets 409");
}

void p20c2(const Options&) {
    P20C p;
    // Overrides that name a character or an account are refused.
    check(p.call("GET", std::string("/v1/market?character=") + kCharacterB, p.tokenA).status == 400, "P20C2: market query character is 400");
    check(p.call("GET", std::string("/v1/storage?character=") + kCharacterB, p.tokenA).status == 400, "P20C2: storage query character is 400");
    check(p.call("GET", std::string("/v1/storage?steamId=") + kSteamIdB, p.tokenA).status == 400, "P20C2: storage query steamId is 400");
    check(p.w().inventory().give(kCharacterA, "TestOre", 10).ok(), "P20C2: give A 10 ore");
    check(p.w().inventory().give(kCharacterB, "TestOre", 10).ok(), "P20C2: give B 10 ore");
    const int slotB = p.slot_of(kCharacterB, "TestOre");
    check(p.call("POST", "/v1/storage", p.tokenA,
                 json{{"action", "deposit"}, {"settlementId", 12}, {"bagSlot", slotB}, {"character", kCharacterB}}.dump()).status == 400,
          "P20C2: deposit with a character id is 400");
    check(p.call("POST", "/v1/market", p.tokenA,
                 json{{"action", "sell"}, {"bagSlot", slotB}, {"unitPriceCents", 100}, {"character", kCharacterB}}.dump()).status == 400,
          "P20C2: sell with a character id is 400");
    check(p.bag_count(kCharacterB, "TestOre") == 10 && p.shed_count(kCharacterB, "TestOre") == 0, "P20C2: B is unchanged");
    // A deposits from its own bag: only A's items move.
    const int slotA = p.slot_of(kCharacterA, "TestOre");
    const auto dep = p.call("POST", "/v1/storage", p.tokenA, json{{"action", "deposit"}, {"settlementId", 12}, {"bagSlot", slotA}, {"quantity", 4}}.dump());
    check(dep.status == 200, "P20C2: A deposits 4 ore: " + dep.body);
    check(p.bag_count(kCharacterA, "TestOre") == 6 && p.shed_count(kCharacterA, "TestOre") == 4, "P20C2: A bag 6, shed 4");
    check(p.bag_count(kCharacterB, "TestOre") == 10, "P20C2: B bag unchanged by A's deposit");
    const std::uint64_t idA = body_of(dep).value("storageItemId", std::uint64_t{0});
    // B cannot withdraw A's storage row.
    const auto steal = p.call("POST", "/v1/storage", p.tokenB, json{{"action", "withdraw"}, {"storageItemId", idA}}.dump());
    check(steal.status == 400, "P20C2: B withdrawing A's storage row is refused");
    check(p.shed_count(kCharacterA, "TestOre") == 4 && p.bag_count(kCharacterB, "TestOre") == 10, "P20C2: nothing moved");
    const auto viewB = body_of(p.call("GET", "/v1/storage?settlement=12", p.tokenB));
    bool bSees = false;
    for (const auto& it : viewB.value("items", json::array())) {
        bSees = bSees || it.value("storageItemId", std::uint64_t{0}) == idA;
    }
    check(!bSees, "P20C2: B's storage view does not show A's row");
}

void p20c3(const Options&) {
    P20C p;
    check(p.w().inventory().give(kCharacterA, "TestOre", 6).ok(), "P20C3: give A 6 ore");
    const int slotA = p.slot_of(kCharacterA, "TestOre");
    const auto dep = p.call("POST", "/v1/storage", p.tokenA, json{{"action", "deposit"}, {"settlementId", "windsward"}, {"bagSlot", slotA}}.dump());
    check(dep.status == 200 && p.shed_count(kCharacterA, "TestOre") == 6 && p.bag_count(kCharacterA, "TestOre") == 0,
          "P20C3: deposit of the whole stack: " + dep.body);
    const std::uint64_t id = body_of(dep).value("storageItemId", std::uint64_t{0});
    const auto w1 = p.call("POST", "/v1/storage", p.tokenA, json{{"action", "withdraw"}, {"storageItemId", id}}.dump());
    check(w1.status == 200, "P20C3: withdraw: " + w1.body);
    const auto w2 = p.call("POST", "/v1/storage", p.tokenA, json{{"action", "withdraw"}, {"storageItemId", id}}.dump());
    check(w2.status == 400, "P20C3: the second withdraw of the same row is refused");
    check(p.bag_count(kCharacterA, "TestOre") == 6 && p.shed_count(kCharacterA, "TestOre") == 0, "P20C3: no duplication: bag 6, shed 0");
}

void p20c4(const Options&) {
    P20C p;
    check(p.w().inventory().set_coin(kCharacterA, 1000000).ok() && p.w().inventory().set_coin(kCharacterB, 1000000).ok(), "P20C4: coin");
    check(p.w().inventory().give(kCharacterA, "TestOre", 5).ok(), "P20C4: give A 5 ore");
    const int slotA = p.slot_of(kCharacterA, "TestOre");
    const auto sell = p.call("POST", "/v1/market", p.tokenA,
                             json{{"action", "sell"}, {"bagSlot", slotA}, {"quantity", 5}, {"unitPriceCents", 1000}, {"durationDays", 3}}.dump());
    check(sell.status == 200, "P20C4: A lists 5 ore: " + sell.body);
    const std::uint64_t order = body_of(sell).value("order", json::object()).value("orderId", std::uint64_t{0});
    check(order != 0 && p.bag_count(kCharacterA, "TestOre") == 0, "P20C4: the listed items left A's bag");
    const auto mine = body_of(p.call("GET", "/v1/market?mine=1", p.tokenA));
    bool listed = false;
    for (const auto& o : mine.value("orders", json::array())) {
        listed = listed || o.value("orderId", std::uint64_t{0}) == order;
    }
    check(listed, "P20C4: A's own orders include the listing");
    // Buying your own listing: refused, as the admin path refuses it (cannotBuyOwnOrder).
    const auto own = p.call("POST", "/v1/market", p.tokenA, json{{"action", "buy"}, {"orderId", order}, {"quantity", 5}}.dump());
    check(own.status == 400 && body_of(own).value("message", "") == "cannot buy your own trading post order",
          "P20C4: buying your own listing is refused: " + own.body);
    // B cannot cancel A's listing.
    check(p.call("POST", "/v1/market", p.tokenB, json{{"action", "cancel"}, {"orderId", order}}.dump()).status == 400,
          "P20C4: B cannot cancel A's listing");
    // B buys all 5; a second buy of the same order is refused.
    const auto b1 = p.call("POST", "/v1/market", p.tokenB, json{{"action", "buy"}, {"orderId", order}, {"quantity", 5}}.dump());
    check(b1.status == 200, "P20C4: B buys 5: " + b1.body);
    const auto b2 = p.call("POST", "/v1/market", p.tokenB, json{{"action", "buy"}, {"orderId", order}, {"quantity", 5}}.dump());
    check(b2.status == 400, "P20C4: the second buy of the sold order is refused: " + b2.body);
    check(p.bag_count(kCharacterB, "TestOre") == 5, "P20C4: no duplication: B has 5 ore");
    check(p.call("POST", "/v1/market", p.tokenA, json{{"action", "cancel"}, {"orderId", order}}.dump()).status == 400,
          "P20C4: A cannot cancel the sold order");
    check(p.bag_count(kCharacterA, "TestOre") == 0 && p.shed_count(kCharacterA, "TestOre") == 0, "P20C4: the sold items did not return to A");
}

} // namespace

std::vector<Case> phase20c_cases() {
    return {
        {"P20C1", "guest market and storage routes need a guest session", p20c1},
        {"P20C2", "guest market and storage routes act only on the caller's own character", p20c2},
        {"P20C3", "a double withdraw does not duplicate items", p20c3},
        {"P20C4", "own listing refused, and a double buy does not duplicate items", p20c4},
    };
}

} // namespace soulwarden::backend::tests

// Code review fix verification tests (private/lan-windows):
// - CR1: Dynamic per-request RepAddress for LAN + Tailscale DTLS (Host header matched against TLS SANs).
// - CR2: Trading Post v26 -> v27 auto-migration, Gear Score & Perks preservation on buy/cancel, and self-buy rejection.
// - CR3: server-key.pem 0600 perms, Admin JSON validation (HTTP 400) & territory owns() (HTTP 404),
//        Fishing rare-catch XP, delete_character Trading Post cleanup, and Town Project coin cap clamping.

#include <chrono>
#include <cstdlib>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <future>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>
#include <sqlite3.h>

#include "core/encoding/base64.h"
#include "gamedata/appearance_tables.h"
#include "gamedata/fishing_data.h"
#include "gamedata/item_catalog.h"
#include "gamedata/perk_data.h"
#include "gamedata/progression_tables.h"
#include "gamedata/territory_data.h"
#include "server/http/admin_access.h"
#include "server/http/router.h"
#include "server/http/routes.h"
#include "server/http/services.h"
#include "service/http_server.h"
#include "service/tls_identity.h"
#include "state/store.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/test_players.h"
#include "world/fishing.h"
#include "world/inventory.h"
#include "world/territory.h"
#include "world/trading_post.h"
#include "world/world.h"

namespace soulwarden::backend::tests {
namespace {

using nlohmann::json;

constexpr const char* kCrSteamA = "76561198880000001";
constexpr const char* kCrSteamB = "76561198880000002";
constexpr const char* kCrCharA = "cr000001-0000-4000-8000-000000000001";
constexpr const char* kCrCharB = "cr000001-0000-4000-8000-000000000002";
constexpr const char* kCrAdminToken = "cr-admin-token-000123456789abcdef";

struct CrTestClock final : world::WorldClock {
    time_point current{std::chrono::seconds(2000)};
    std::int64_t wallBase{1798000000000000000LL};
    [[nodiscard]] time_point now() const override { return current; }
    [[nodiscard]] std::int64_t wall_offset_ns() const override { return wallBase; }
};

struct CrNoopSink final : world::SessionSink {
    void character_lost(world::LostCause) override {}
};

service::HttpResponse run_route(const server::http::Router& router,
                                world::World& world,
                                const service::HttpRequest& req) {
    auto fut = std::async(std::launch::async, [&]() { std::string routeName; return router.dispatch(req, routeName); });
    while (fut.wait_for(std::chrono::milliseconds(1)) != std::future_status::ready) {
        world.tick();
    }
    return fut.get();
}

service::HttpRequest make_admin_req(const std::string& method,
                                    const std::string& path,
                                    const std::string& body = "",
                                    const std::string& token = kCrAdminToken) {
    service::HttpRequest req;
    req.method = method;
    req.path = path;
    req.body = body;
    if (!token.empty()) {
        req.headers.emplace_back(server::http::kAdminTokenHeader, token);
    }
    return req;
}

void write_text_file(const std::filesystem::path& path, const std::string& content) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << content;
}

void cr1_dynamic_rep_address(const Options&) {
    state::Store store;
    check(store.open(":memory:"), "CR1: open in-memory store");
    (void)add_player(store, kCrSteamA, "CrAlpha", kCrCharA, "CrAlpha", state::WorldPosition{9000.0F, 5000.0F, 40.0F});
    const auto chA = store.find_character(kCrCharA);
    check(chA.has_value(), "CR1: seeded character A");
    const std::string jwt = encoding::local_jwt(json{{"personaId", chA->personaId}}.dump());

    CrTestClock clock;
    gamedata::AppearanceTables appearance;
    world::World world(clock, store, appearance);
    const server::http::Services services{
        store,
        "198.51.100.30:32210",
        "[RETAIL].Javelin.1.400.6031.6004151",
        "",
        appearance,
        world,
        {"198.51.100.30", "203.0.113.96", "server.example.ts.net"},
    };
    server::http::Router router;
    server::http::register_gateway_routes(router, services);

    auto call_queue_login = [&](const std::string& hostHeader) -> std::string {
        service::HttpRequest req;
        req.method = "POST";
        req.host = "prod-game-gateway.example.internal";
        req.path = "/prod/game/login/queue/v2";
        req.body = json{{"CharacterId", kCrCharA}}.dump();
        req.headers.emplace_back("x-nw-auth", jwt);
        if (!hostHeader.empty()) {
            req.headers.emplace_back("Host", hostHeader);
        }
        std::string routeName;
        const service::HttpResponse resp = router.dispatch(req, routeName);
        if (resp.status != 200) {
            return "HTTP_" + std::to_string(resp.status);
        }
        const json body = json::parse(resp.body, nullptr, false);
        if (!body.is_object() || !body.contains("LoginQueueResponse")) {
            return "BAD_JSON";
        }
        return body["LoginQueueResponse"]["Token"].value("RepAddress", std::string{});
    };

    check(call_queue_login("198.51.100.30:32200") == "198.51.100.30:32210",
          "CR1: LAN Host 198.51.100.30:32200 returns 198.51.100.30:32210");
    check(call_queue_login("203.0.113.96:32200") == "203.0.113.96:32210",
          "CR1: Tailscale IP Host 203.0.113.96:32200 returns 203.0.113.96:32210");
    check(call_queue_login("server.example.ts.net:32200") == "server.example.ts.net:32210",
          "CR1: Tailscale MagicDNS Host returns server.example.ts.net:32210");
    check(call_queue_login("SERVER.EXAMPLE.TS.NET:32200") == "server.example.ts.net:32210",
          "CR1: case-insensitive DNS Host matches SAN");
    check(call_queue_login("evil.example.com:32200") == "198.51.100.30:32210",
          "CR1: untrusted Host falls back to services.repAddress");
    check(call_queue_login("") == "198.51.100.30:32210",
          "CR1: empty Host falls back to services.repAddress");
}

void cr2_trading_post_gs_perks_and_no_self_buy(const Options&) {
    const std::filesystem::path tmpDir =
        std::filesystem::temp_directory_path() / "soulwarden-cr2-test";
    std::error_code ec;
    std::filesystem::remove_all(tmpDir, ec);
    std::filesystem::create_directories(tmpDir, ec);
    const std::filesystem::path dbPath = tmpDir / "cr2.sqlite3";

    // 1. Create fresh DB, verify schema_version == 27, then simulate a v26 DB and auto-migrate v26 -> v27.
    {
        state::Store s1;
        check(s1.open(dbPath.string()), "CR2: open fresh SQLite store");
        check(s1.schema_version() >= 27, "CR2: schema_version() == 27");
        (void)add_player(s1, kCrSteamA, "SellerA", kCrCharA, "SellerA", state::WorldPosition{9000.0F, 5000.0F, 40.0F});
        (void)add_player(s1, kCrSteamB, "BuyerB", kCrCharB, "BuyerB", state::WorldPosition{9005.0F, 5000.0F, 40.0F});
    }
    {
        sqlite3* db = nullptr;
        check(sqlite3_open(dbPath.c_str(), &db) == SQLITE_OK && db != nullptr, "CR2: raw sqlite open");
        const char* downgradeSql = R"sql(
            DROP TABLE IF EXISTS trading_post_orders;
            CREATE TABLE trading_post_orders (
                order_id INTEGER PRIMARY KEY AUTOINCREMENT,
                seller_character_id TEXT NOT NULL DEFAULT '',
                is_synthetic INTEGER NOT NULL DEFAULT 0,
                item_id TEXT NOT NULL,
                quantity INTEGER NOT NULL DEFAULT 1,
                unit_price_cents INTEGER NOT NULL DEFAULT 100,
                listing_fee_cents INTEGER NOT NULL DEFAULT 0,
                duration_days INTEGER NOT NULL DEFAULT 14,
                created_ns INTEGER NOT NULL DEFAULT 0,
                expires_ns INTEGER NOT NULL DEFAULT 0,
                status TEXT NOT NULL DEFAULT 'open',
                settlement_id INTEGER NOT NULL DEFAULT 12
            );
            INSERT INTO trading_post_orders(seller_character_id, is_synthetic, item_id, quantity, unit_price_cents, status, settlement_id)
            VALUES('', 1, 'IngotT2', 10, 352, 'open', 12);
            PRAGMA user_version=26;
        )sql";
        check(sqlite3_exec(db, downgradeSql, nullptr, nullptr, nullptr) == SQLITE_OK,
              "CR2: simulate v26 trading_post_orders table");
        sqlite3_close(db);
    }

    gamedata::ItemCatalog catalog;
    gamedata::ItemDefinition swordDef;
    swordDef.index = 1;
    swordDef.id = "1hLongsword_CrTestT5";
    swordDef.nameKey = "@1hLongsword_CrTestT5";
    swordDef.type = "Weapon";
    swordDef.itemClass = "Weapon";
    swordDef.tier = 5;
    swordDef.maxStack = 1;
    swordDef.minGearScore = 500;
    swordDef.maxGearScore = 625;
    catalog.set({swordDef});

    state::Store store;
    check(store.open(dbPath.string()), "CR2: reopen and auto-migrate v26 -> v27");
    check(store.schema_version() >= 27, "CR2: store schema_version == 27 after migration");
    const auto migratedOrders = store.list_trading_orders("open");
    check(migratedOrders.size() == 1 && migratedOrders[0].gearScore == 0 && migratedOrders[0].perks.empty(),
          "CR2: pre-existing v26 order preserved with default gearScore=0, perks=''");

    CrTestClock clock;
    gamedata::AppearanceTables appearance;
    gamedata::PerkTables pt;
    auto add_perk = [&](std::uint16_t idx, const char* id) {
        gamedata::PerkRow r;
        r.index = idx;
        r.id = id;
        r.type = "Generated";
        r.itemClass = "Weapon";
        pt.perks.push_back(std::move(r));
    };
    add_perk(1, "PerkID_Weapon_Keen");
    add_perk(2, "PerkID_Weapon_Vicious");
    add_perk(3, "PerkID_Weapon_Enchanted");
    add_perk(4, "PerkID_Weapon_Rogue");
    gamedata::PerkData perkData;
    check(perkData.set(std::move(pt)), "CR2: test perk data accepted");

    world::WorldOptions wopts;
    wopts.itemCatalog = &catalog;
    wopts.perkData = &perkData;
    world::World world(clock, store, appearance, wopts);
    check(world.inventory().set_coin(kCrCharA, 100000).ok(), "CR2: fund seller A");
    check(world.inventory().set_coin(kCrCharB, 100000).ok(), "CR2: fund buyer B");

    world::GiveOptions opts1;
    opts1.gearScore = 625;
    opts1.exactGearScore = true;
    opts1.perks = world::PerkIds{"PerkID_Weapon_Keen", "PerkID_Weapon_Vicious", "", "", ""};
    check(world.inventory().give(kCrCharA, swordDef.id, 1, opts1).ok(), "CR2: give GS 625 2-perk sword to seller A");

    const auto sell1 = world.trading_post().place_sell_order(kCrCharA, 0, 1, 5000, 14, 12);
    check(sell1.ok(), "CR2: place_sell_order succeeds");
    check(sell1.order.gearScore == 625 && sell1.order.perks == "PerkID_Weapon_Keen,PerkID_Weapon_Vicious",
          "CR2: sell order persists gearScore=625 and perks");

    // Self-buy must be rejected without burning coin or closing order
    const std::uint64_t sellerCoinBefore = store.currency(kCrCharA, state::kCurrencyCoin);
    const auto selfBuy = world.trading_post().buy_order(kCrCharA, sell1.order.orderId, 1);
    check(!selfBuy.ok() && selfBuy.error == world::MarketError::cannotBuyOwnOrder,
          "CR2: self-buy rejected with MarketError::cannotBuyOwnOrder");
    check(store.currency(kCrCharA, state::kCurrencyCoin) == sellerCoinBefore,
          "CR2: rejected self-buy does not burn coin");
    const auto stillOpen = store.find_trading_order(sell1.order.orderId);
    check(stillOpen.has_value() && stillOpen->status == "open" && stillOpen->quantity == 1,
          "CR2: rejected self-buy leaves order open");

    // Buyer B buys the order and receives exact GS & perks
    const auto buyB = world.trading_post().buy_order(kCrCharB, sell1.order.orderId, 1);
    check(buyB.ok(), "CR2: buyer B buys seller A's order");
    const auto holdingsB = world.inventory().holdings(kCrCharB);
    check(holdingsB.has_value() && !holdingsB->bag.slots.empty() && holdingsB->bag.slots[0].item.has_value(),
          "CR2: buyer B received item in bag");
    if (holdingsB && !holdingsB->bag.slots.empty() && holdingsB->bag.slots[0].item) {
        const auto& got = *holdingsB->bag.slots[0].item;
        check(got.gearScore == 625 && got.perks[0] == "PerkID_Weapon_Keen" && got.perks[1] == "PerkID_Weapon_Vicious",
              "CR2: bought item preserves exact gearScore=625 and both perks");
    }

    // Cancel order restores exact GS & perks to seller A
    world::GiveOptions opts2;
    opts2.gearScore = 618;
    opts2.exactGearScore = true;
    opts2.perks = world::PerkIds{"PerkID_Weapon_Enchanted", "PerkID_Weapon_Rogue", "", "", ""};
    check(world.inventory().give(kCrCharA, swordDef.id, 1, opts2).ok(), "CR2: give GS 618 2-perk sword to seller A");
    const auto sell2 = world.trading_post().place_sell_order(kCrCharA, 0, 1, 4000, 14, 12);
    check(sell2.ok(), "CR2: place second sell order");
    const auto cancel2 = world.trading_post().cancel_order(kCrCharA, sell2.order.orderId);
    check(cancel2.ok(), "CR2: cancel_order succeeds");
    const auto holdingsA = world.inventory().holdings(kCrCharA);
    check(holdingsA.has_value() && !holdingsA->bag.slots.empty() && holdingsA->bag.slots[0].item.has_value(),
          "CR2: seller A got canceled item back");
    if (holdingsA && !holdingsA->bag.slots.empty() && holdingsA->bag.slots[0].item) {
        const auto& back = *holdingsA->bag.slots[0].item;
        check(back.gearScore == 618 && back.perks[0] == "PerkID_Weapon_Enchanted" && back.perks[1] == "PerkID_Weapon_Rogue",
              "CR2: canceled order restores exact gearScore=618 and both perks");
    }

    std::filesystem::remove_all(tmpDir, ec);
}

void cr3_medium_findings(const Options&) {
    const std::filesystem::path tmpDir =
        std::filesystem::temp_directory_path() / "soulwarden-cr3-test";
    std::error_code ec;
    std::filesystem::remove_all(tmpDir, ec);
    std::filesystem::create_directories(tmpDir, ec);

    // Medium #4: server-key.pem permissions == 0600
    {
        const std::filesystem::path tlsDir = tmpDir / "tls";
        service::TlsIdentity id;
        check(service::load_or_create_identity(tlsDir.string(), id, {"198.51.100.30"}),
              "CR3: generate TLS identity");
        const auto perms = std::filesystem::status(tlsDir / "server-key.pem", ec).permissions()
                           & std::filesystem::perms::mask;
        const auto expected = std::filesystem::perms::owner_read | std::filesystem::perms::owner_write;
        check(!ec && perms == expected, "CR3: server-key.pem has 0600 permissions");
    }

    // Minimal fishing & territory data for #5, #6, #7
    const std::filesystem::path fishJson = tmpDir / "fishing.json";
    write_text_file(fishJson, R"json({
        "format": 1,
        "baits": [],
        "waterTypes": [{"id": "FreshWater_Shallow", "crc": 1, "displayName": "Shallow Fresh Water", "depth": "shallow", "saltwater": false}],
        "behaviors": [{"id": "BehRare", "crc": 10, "difficulty": "hard", "minWeightLbs": 5.0, "maxWeightLbs": 10.0, "minLengthIn": 20.0, "maxLengthIn": 30.0}],
        "catchables": [{"id": "FishLegendaryCrTest", "crc": 100, "rarity": "legendary", "behaviorId": "BehRare", "fishingXp": 777, "waterTypes": ["FreshWater_Shallow"]}],
        "rewards": {"hookFishingXp": 10, "hookCharacterXp": 5, "catchFishingXpBase": 25, "catchCharacterXpBase": 10, "catchTerritoryStandingBase": 5}
    })json");

    const std::filesystem::path terrJson = tmpDir / "territory.json";
    write_text_file(terrJson, R"json({
        "format": "soulwarden-territory-v1",
        "settlements": [{"id": 12, "name": "Monarch's Bluffs", "slug": "monarchs_bluffs"}],
        "stations": [{"id": "forge", "name": "Forge", "stationType": "crafting", "defaultTier": 5, "maxTier": 5}],
        "lifestyleBuffs": [{"id": "armoring_lsb", "name": "Armorer's Inspiration", "category": "crafting", "projectId": "TownProject_Armoring", "projectCrc": 1, "statusEffectId": "ArmoringLSB", "description": "+5 GS", "durationSeconds": 259200}],
        "missionTemplates": [{"id": "tp_cap_test", "title": "Cap Test Delivery", "category": "crafting", "objectiveText": "Deliver test crate", "targetCount": 1, "xpReward": 100, "standingReward": 50, "coinReward": 50000}]
    })json");

    gamedata::FishingData fishData;
    check(fishData.load(fishJson.string()), "CR3: load custom fishing data");
    gamedata::TerritoryData terrData;
    check(terrData.load(terrJson.string()), "CR3: load custom territory data");

    gamedata::ItemCatalog catalog;
    gamedata::ItemDefinition fishItem;
    fishItem.index = 1;
    fishItem.id = "FishLegendaryCrTest";
    fishItem.nameKey = "@FishLegendaryCrTest";
    fishItem.type = "Resource";
    fishItem.itemClass = "Resource";
    fishItem.tier = 5;
    fishItem.maxStack = 100;

    gamedata::ItemDefinition ingotDef;
    ingotDef.index = 2;
    ingotDef.id = "IngotT2";
    ingotDef.nameKey = "@IngotT2";
    ingotDef.type = "Resource";
    ingotDef.itemClass = "Resource";
    ingotDef.tier = 2;
    ingotDef.maxStack = 500;
    catalog.set({fishItem, ingotDef});

    state::Store store;
    check(store.open(":memory:"), "CR3: open in-memory store");
    (void)add_player(store, kCrSteamA, "OwnerA", kCrCharA, "OwnerA", state::WorldPosition{9000.0F, 5000.0F, 40.0F});
    (void)add_player(store, kCrSteamB, "OtherB", kCrCharB, "OtherB", state::WorldPosition{9005.0F, 5000.0F, 40.0F});
    const auto chARow = store.find_character(kCrCharA);
    check(chARow.has_value(), "CR3: seeded char A");

    gamedata::ProgressionTables progression;
    const std::filesystem::path progPath =
        (std::getenv("SOULWARDEN_GAMEDATA_DIR") ? std::filesystem::path(std::getenv("SOULWARDEN_GAMEDATA_DIR")) : (std::filesystem::path(std::getenv("HOME") ? std::getenv("HOME") : ".") / ".local/share/soulwarden/gamedata")) / "progression-tables.json";
    if (std::filesystem::exists(progPath)) {
        check(progression.load(progPath.string()), "CR3: live progression-tables.json loads cleanly");
    }

    CrTestClock clock;
    gamedata::AppearanceTables appearance;
    world::WorldOptions wopts;
    wopts.itemCatalog = &catalog;
    wopts.progressionTables = progression.loaded() ? &progression : nullptr;
    wopts.fishingData = &fishData;
    wopts.territoryData = &terrData;
    world::World world(clock, store, appearance, wopts);

    // Medium #6: Fishing rare-catch XP uses catchRow->fishingXp (777), not catchFishingXpBase (25)
    CrNoopSink sink;
    {
        const auto entered = world.enter(1, sink, kCrCharA, chARow->personaId);
        check(entered.entity != nullptr, "CR3: enter world for fishing check");
        world::Entity& ch = *entered.entity;
        check(world.fishing().enter_stance(ch) == world::FishingError::none, "CR3: fishing enter_stance");
        check(world.fishing().cast(ch, {9008.0F, 5000.0F, 40.0F}, 8.0F, "FreshWater_Shallow").ok(), "CR3: fishing cast");
        check(world.fishing().trigger_bite(ch) == world::FishingError::none, "CR3: fishing trigger_bite");
        check(world.fishing().hook(ch).ok(), "CR3: fishing hook");
        const auto caught = world.fishing().complete_catch(ch);
        check(caught.ok() && caught.fishingXpAwarded == 777,
              "CR3: rare catch awards catchRow->fishingXp (777) instead of catchFishingXpBase (25)");
    }

    // Medium #5: Admin JSON validation (HTTP 400) & territory owns() enforcement (HTTP 404)
    {
        server::http::AdminAccess access;
        check(access.add(kCrAdminToken, kCrSteamA), "CR3: register admin token for Steam A");
        const server::http::Services services{
            store, "127.0.0.1:32210", "[RETAIL].Javelin.1.400.6031.6004151", "", appearance, world};
        server::http::Router router;
        server::http::register_admin_routes(router, services, access);

        const std::vector<std::string> postPaths = {
            "/admin/v1/housing",
            "/admin/v1/fishing",
            "/admin/v1/backups",
            "/admin/v1/territory",
            "/admin/v1/storage",
            "/admin/v1/market",
        };
        for (const std::string& path : postPaths) {
            check(run_route(router, world, make_admin_req("POST", path, "{broken")).status == 400,
                  "CR3: " + path + " rejects malformed JSON with 400");
            check(run_route(router, world, make_admin_req("POST", path, "[]")).status == 400,
                  "CR3: " + path + " rejects array JSON with 400");
            check(run_route(router, world, make_admin_req("POST", path, R"({"action":123})")).status == 400,
                  "CR3: " + path + " rejects non-string action with 400");
        }

        // Wrong field types per endpoint
        check(run_route(router, world, make_admin_req("POST", "/admin/v1/housing", R"({"action":"buy","houseId":"bad"})")).status == 400,
              "CR3: post_housing rejects non-numeric houseId with 400");
        check(run_route(router, world, make_admin_req("POST", "/admin/v1/fishing", R"({"action":"cast","distance":"far"})")).status == 400,
              "CR3: post_fishing rejects non-numeric distance with 400");
        check(run_route(router, world, make_admin_req("POST", "/admin/v1/backups", R"({"action":"create","label":99})")).status == 400,
              "CR3: post_backups rejects non-string label with 400");
        check(run_route(router, world, make_admin_req("POST", "/admin/v1/territory", R"({"action":"activate_buff","territoryId":"nope"})")).status == 400,
              "CR3: post_territory rejects non-numeric territoryId with 400");
        check(run_route(router, world, make_admin_req("POST", "/admin/v1/storage", R"({"action":"deposit","settlementId":-1})")).status == 400,
              "CR3: post_storage rejects negative settlementId with 400");
        check(run_route(router, world, make_admin_req("POST", "/admin/v1/market", R"({"action":"buy","orderId":"bad"})")).status == 400,
              "CR3: post_market rejects non-numeric orderId with 400");

        // Territory owns() enforcement
        auto territoryGet = [](const char* characterId) {
            service::HttpRequest req = make_admin_req("GET", "/admin/v1/territory");
            req.query = std::string("characterId=") + characterId;
            return req;
        };
        check(run_route(router, world, territoryGet(kCrCharB)).status == 404,
              "CR3: GET /admin/v1/territory rejects unowned characterId with 404");
        check(run_route(router, world, territoryGet(kCrCharA)).status == 200,
              "CR3: GET /admin/v1/territory allows owned characterId with 200");
        check(run_route(router, world, make_admin_req("POST", "/admin/v1/territory",
                  json{{"action", "refresh_board"}, {"territoryId", 12}, {"characterId", kCrCharB}}.dump())).status == 404,
              "CR3: POST /admin/v1/territory rejects unowned characterId with 404");
        check(run_route(router, world, make_admin_req("POST", "/admin/v1/territory",
                  json{{"action", "refresh_board"}, {"territoryId", 12}, {"characterId", kCrCharA}}.dump())).status == 200,
              "CR3: POST /admin/v1/territory allows owned characterId with 200");
    }

    // Medium #7b: Town Project coin reward clamps to kWalletLimit
    {
        const auto refreshed = world.territory().refresh_board(12, kCrCharA);
        check(refreshed.ok(), "CR3: refresh town project board for coin-cap check");
        const auto missions = store.list_town_project_missions(kCrCharA, 12);
        check(!missions.empty(), "CR3: seeded town project mission for coin-cap check");
        if (!missions.empty()) {
            const std::uint64_t mid = missions[0].id;
            check(world.territory().start_mission(kCrCharA, 12, mid).ok(), "CR3: start_mission");
            check(world.territory().progress_mission(kCrCharA, mid, 1).ok(), "CR3: progress_mission to target");
            check(world.inventory().set_coin(kCrCharA, world::kWalletLimit - 50).ok(),
                  "CR3: set coin to kWalletLimit - 50");
            const auto done = world.territory().complete_mission(kCrCharA, mid);
            check(done.ok(), "CR3: complete_mission near wallet cap");
            const std::uint64_t afterCoin = store.currency(kCrCharA, state::kCurrencyCoin);
            check(afterCoin == world::kWalletLimit,
                  "CR3: town project coin reward clamped to kWalletLimit");
        }
    }

    // Medium #7a: delete_character removes character's trading_post_orders while preserving synthetic orders
    {
        check(world.trading_post().ensure_synthetic_market() > 0, "CR3: ensure synthetic market orders");
        const std::size_t synthBefore = store.list_trading_orders("open", "").size();
        check(world.inventory().set_coin(kCrCharB, 50000).ok(), "CR3: fund char B");
        check(world.inventory().give(kCrCharB, "IngotT2", 5).ok(), "CR3: give IngotT2 to char B");
        const auto listed = world.trading_post().place_sell_order(kCrCharB, 0, 5, 500, 14, 12);
        check(listed.ok(), "CR3: char B places sell order");
        check(store.list_trading_orders(std::nullopt, kCrCharB).size() == 1,
              "CR3: char B has 1 trading post order before delete");
        check(store.delete_character(kCrCharB) == state::DeleteResult::deleted,
              "CR3: delete char B");
        check(store.list_trading_orders(std::nullopt, kCrCharB).empty(),
              "CR3: deleted char B has 0 orphaned trading_post_orders");
        check(store.list_trading_orders("open", "").size() == synthBefore,
              "CR3: synthetic orders preserved when deleting character");
    }

    std::filesystem::remove_all(tmpDir, ec);
}

} // namespace

std::vector<Case> code_review_cases() {
    return {
        {"REV1", "Dynamic per-request RepAddress for LAN + Tailscale DTLS SANs", cr1_dynamic_rep_address},
        {"REV2", "Trading Post v26->v27 GS & perks preservation on buy/cancel + reject self-buy", cr2_trading_post_gs_perks_and_no_self_buy},
        {"REV3", "Medium code-review fixes: key 0600, admin JSON 400 & owns(), rare fish XP, TP cleanup & coin cap", cr3_medium_findings},
    };
}

} // namespace soulwarden::backend::tests

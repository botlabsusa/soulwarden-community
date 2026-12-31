// Phase 20N: native in-game settlement StorageShed window (interaction action 26, player slot 76 type 1755,
// player slot 77 type 2938 children 0..3, wire 387/1512, wire 2801/2942/2939 routing, weight & slot limits,
// loot-bag coexistence, and launcher HTTP route parity).

#include <algorithm>
#include <cstdio>
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "gamedata/appearance_tables.h"
#include "gamedata/poi_data.h"
#include "server/http/request_handler.h"
#include "server/http/router.h"
#include "server/http/routes.h"
#include "server/hub/wire.h"
#include "server/rep/crafting_messages.h"
#include "server/rep/item_requests.h"
#include "service/guest_auth.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/loot_bag_fixture.h"
#include "world/storage_shed.h"

namespace soulwarden::backend::tests {
namespace {

using namespace bags;
using nlohmann::json;

constexpr std::uint8_t kWindswardShedTag = 1; // object_tagged indexes objects()[tag - 1]
constexpr std::uint8_t kEverfallShedTag = 2;
constexpr std::uint32_t kWindswardSettlement = 6; // Windsward
constexpr std::uint32_t kEverfallSettlement = 4; // Everfall
constexpr std::uint64_t kFakeStorageTarget = 0x5708A6E000000001ULL;

std::optional<std::uint32_t> slot_of(const world::Bag& bag, const std::string& itemId) {
    for (std::uint32_t slot = 0; slot < bag.slots.size(); ++slot) {
        if (bag.slots[slot].item && bag.slots[slot].item->itemId == itemId) {
            return slot;
        }
    }
    return std::nullopt;
}

std::uint32_t held(const world::Bag& bag, const std::string& itemId) {
    std::uint32_t total = 0;
    for (const world::BagSlot& slot : bag.slots) {
        if (slot.item && slot.item->itemId == itemId) {
            total += slot.item->quantity;
        }
    }
    return total;
}

const world::ItemInstance* part_item(const world::LootBag& bag, const std::string& character, const std::string& itemId) {
    const auto it = bag.parts.find(character);
    if (it == bag.parts.end()) {
        return nullptr;
    }
    for (const world::ItemInstance& item : it->second.items) {
        if (item.itemId == itemId) {
            return &item;
        }
    }
    return nullptr;
}

struct Storage2938Metrics {
    bool hasOverflow{false};
    std::uint32_t overflow{0};
    std::vector<std::pair<std::array<std::uint8_t, 16>, std::uint32_t>> weights;
    std::vector<std::pair<std::array<std::uint8_t, 16>, std::uint32_t>> slotCounts;
};

std::optional<Storage2938Metrics> last_storage_metrics(const FakeClient& client, std::size_t from = 0) {
    std::optional<Storage2938Metrics> result;
    for (const Seen& seen : fragments_of(client, kStorageSlot, kStorageType, from)) {
        if (seen.interest != 1) {
            continue;
        }
        Storage2938Metrics m;
        const std::span<const std::uint8_t> f1 = field_of(seen.fragment, 0, 1);
        if (f1.size() == 4) {
            server::hub::Reader r(f1);
            m.overflow = r.u32();
            m.hasOverflow = r.ok();
        }
        auto read_map = [](std::span<const std::uint8_t> raw) {
            std::vector<std::pair<std::array<std::uint8_t, 16>, std::uint32_t>> out;
            if (raw.empty()) {
                return out;
            }
            server::hub::Reader r(raw);
            if (r.size() != 0) {
                return out;
            }
            if (r.u8() == 1) {
                (void)r.size64();
            }
            const std::uint32_t count = r.size();
            for (std::uint32_t i = 0; i < count && r.ok(); ++i) {
                const auto rawKey = r.raw(16);
                std::array<std::uint8_t, 16> key{};
                std::copy(rawKey.begin(), rawKey.end(), key.begin());
                const std::uint32_t val = r.u32();
                if (r.ok()) {
                    out.emplace_back(key, val);
                }
            }
            return out;
        };
        m.weights = read_map(field_of(seen.fragment, 0, 2));
        m.slotCounts = read_map(field_of(seen.fragment, 0, 3));
        if (m.hasOverflow || !m.weights.empty() || !m.slotCounts.empty()) {
            result = std::move(m);
        }
    }
    return result;
}

Bytes storage_id_body(std::uint64_t target, std::uint64_t entity, const std::array<std::uint8_t, 16>& storageId) {
    server::hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.raw(storageId);
    return w.data();
}

struct ShedShop : BagShop {
    std::array<std::uint8_t, 16> windswardActor{};
    std::array<std::uint8_t, 16> everfallActor{};

    ShedShop() : BagShop(":memory:", false, true) {
        // Two storage sheds in interaction data: Windsward (at character spawn {100, 200, 30}) and Everfall ({500, 500, 30}).
        gamedata::InteractionObject ww = object_of(kWindswardShedTag, gamedata::InteractionKind::storage, {101.0F, 200.0F, 30.0F}, {kOpenRow});
        ww.region = "Windsward";
        gamedata::InteractionObject ef = object_of(kEverfallShedTag, gamedata::InteractionKind::storage, {500.0F, 500.0F, 30.0F}, {kOpenRow});
        ef.region = "Everfall";
        windswardActor = ww.actor;
        everfallActor = ef.actor;
        if (!host.interactions.set({option_row("TakeAllOption", 28, true), option_row("OpenStorageOption", 26, true)}, {}, {ww, ef},
                                   {bag_template()})) {
            throw std::runtime_error("P20N: failed to set interactions: " + host.interactions.error());
        }
        if (!host.interactions.set_loot_containers({{"personal", bag_container()}})) {
            throw std::runtime_error("P20N: failed to set loot containers");
        }
        // Add a heavy item for weight-limit testing.
        auto items = bag_items();
        auto heavy = bag_item("TestHeavyAnvil", "Resource", "Resource", 1, 100);
        heavy.weight = 6000; // 600.0 lbs each in tenths -> 2 anvils exceed 1,000.0 lbs (10000 tenths)
        items.push_back(heavy);
        host.catalog.set(items);
    }
};

/** P20N-1: Open via action 26 -> container in slot 76 (1755) + 2938 children 0..3; close (2473) sends empty slot. */
void p20n_open_and_close(const Options&) {
    ShedShop shop;
    shop.enter();
    const auto seeded = shop.host.world.storage_shed().deposit_direct(kCharacterA, kWindswardSettlement, "TestOre", 25);
    check(seeded.ok(), "P20N-1: seed Windsward shed with 25 TestOre");
    const world::InstanceId expectedInst = world::StorageShed::instance_id_for_row(seeded.item.storageItemId);
    check(world::StorageShed::row_id_from_instance(expectedInst) == seeded.item.storageItemId,
          "P20N-1: stable 16-byte instance id round-trips to storageItemId");

    const std::size_t from = shop.clientA.got.size();
    shop.request(shop.clientA, block_for(shop.host.interactions, kWindswardShedTag, kOpenRow));
    shop.pass(100);

    check(replies(shop.clientA, from) == std::vector<std::pair<unsigned, unsigned>>{{26U, 1U}},
          "P20N-1: action 26 OpenStorageOption on kind storage accepted (3743 result 1)");
    check(shop.host.world.storage_shed().has_open_shed(kCharacterA), "P20N-1: character has open shed session");

    const auto list = panels(shop.clientA, from);
    check(!list.empty() && list.back().full && list.back().elements.size() == 1
              && list.back().elements[0].second.quantity == 25
              && list.back().elements[0].second.instance == expectedInst,
          "P20N-1: slot 76 (1755) replicates shed items with stable 16-byte instance id");

    const auto maps = storage_maps(shop.clientA, from);
    check(!maps.empty() && !maps.back().empty() && maps.back()[0].actor == shop.windswardActor
              && maps.back()[0].items.size() == 1 && maps.back()[0].items[0].quantity == 25,
          "P20N-1: slot 77 (2938 child 0) carries shed actor and item list");

    const auto metrics = last_storage_metrics(shop.clientA, from);
    check(metrics.has_value() && metrics->hasOverflow && metrics->overflow == 0
              && !metrics->weights.empty() && metrics->weights[0].first == shop.windswardActor
              && !metrics->slotCounts.empty() && metrics->slotCounts[0].first == shop.windswardActor
              && metrics->slotCounts[0].second == 1U,
          "P20N-1: slot 77 (2938 children 1..3) carries overflow=0, weight map, and slot-count map");

    // Close via 2473 -> clears open shed and sends one empty slot in slot 76.
    const std::size_t closeFrom = shop.clientA.got.size();
    shop.end_block(shop.clientA);
    shop.pass(100);
    check(!shop.host.world.storage_shed().has_open_shed(kCharacterA), "P20N-1: 2473 ends open shed session");
    const auto closePanels = panels(shop.clientA, closeFrom);
    check(!closePanels.empty() && closePanels.back().full && closePanels.back().elements.size() == 1
              && closePanels.back().elements[0].second.index == 0 && closePanels.back().elements[0].second.quantity == 0,
          "P20N-1: close sends one empty slot in slot 76");
}

/** P20N-2: Deposit (2801) and withdraw (2942) round-trip + TakeAll (2939), no duplication or loss. */
void p20n_deposit_withdraw_roundtrip(const Options&) {
    ShedShop shop;
    shop.enter();
    world::Entity& a = *shop.entity(kCharacterA);
    check(shop.host.world.inventory().give(kCharacterA, "TestOre", 10).ok(), "P20N-2: give 10 TestOre to bag");
    const auto bagSlot = slot_of(a.bag, "TestOre");
    check(bagSlot.has_value(), "P20N-2: TestOre in bag");
    const world::InstanceId bagInst = a.bag.slots[*bagSlot].item->instance;

    shop.request(shop.clientA, block_for(shop.host.interactions, kWindswardShedTag, kOpenRow));
    shop.pass(100);

    // Partial deposit: 6 of 10 via 2801 GiveItem.
    std::size_t from = shop.clientA.got.size();
    shop.send(shop.clientA, server::rep::kTypeGiveItem, BagShop::bag_body(a, a, true, bagInst, 6));
    shop.pass(100);
    auto summary = shop.host.world.storage_shed().shed_summary(kCharacterA, kWindswardSettlement);
    check(held(a.bag, "TestOre") == 4 && summary.items.size() == 1 && summary.items[0].quantity == 6,
          "P20N-2: 2801 partial deposit moves 6 to shed, 4 remain in bag (total 10, no dup/loss)");
    const auto panelAfterDep = panels(shop.clientA, from);
    check(!panelAfterDep.empty() && panelAfterDep.back().elements.size() == 1
              && panelAfterDep.back().elements[0].second.quantity == 6,
          "P20N-2: slot 76 updates after 2801 deposit");

    // Partial withdraw: 4 of 6 via 2942 TakeItem using stable storage instance id.
    if (summary.items.empty()) { check(false, "P20N: shed summary is empty before instance lookup"); return; }
    const world::InstanceId shedInst = world::StorageShed::instance_id_for_row(summary.items[0].storageItemId);
    from = shop.clientA.got.size();
    shop.send(shop.clientA, server::rep::kTypeTakeItem, BagShop::bag_body(a, a, true, shedInst, 4));
    shop.pass(100);
    summary = shop.host.world.storage_shed().shed_summary(kCharacterA, kWindswardSettlement);
    check(held(a.bag, "TestOre") == 8 && summary.items.size() == 1 && summary.items[0].quantity == 2,
          "P20N-2: 2942 partial withdraw moves 4 to bag, 2 remain in shed (total 10)");

    // TakeAll (2939): withdraws remaining 2.
    shop.send(shop.clientA, server::rep::kTypeTakeAllItems, BagShop::bag_body(a, a));
    shop.pass(100);
    summary = shop.host.world.storage_shed().shed_summary(kCharacterA, kWindswardSettlement);
    check(held(a.bag, "TestOre") == 10 && summary.items.empty(),
          "P20N-2: 2939 TakeAll empties shed back into bag (exact 10 round-trip)");
    shop.end_block(shop.clientA);
}

/** P20N-3: 387 SetReplicateStorage and 1512 UpdateStorageSession switch settlements cleanly. */
void p20n_replicate_and_switch_session(const Options&) {
    ShedShop shop;
    shop.enter();
    world::Entity& a = *shop.entity(kCharacterA);
    check(shop.host.world.storage_shed().deposit_direct(kCharacterA, kWindswardSettlement, "TestOre", 5).ok(), "P20N-3: seed WW");
    check(shop.host.world.storage_shed().deposit_direct(kCharacterA, kEverfallSettlement, "TestHide", 17).ok(), "P20N-3: seed EF");

    // 387 SetReplicateStorage for Everfall before opening any shed.
    std::size_t from = shop.clientA.got.size();
    shop.send(shop.clientA, server::rep::kTypeSetReplicateStorage, storage_id_body(kFakeStorageTarget, a.id, shop.everfallActor));
    shop.pass(100);
    const auto maps = storage_maps(shop.clientA, from);
    check(!maps.empty() && !maps.back().empty() && maps.back()[0].actor == shop.everfallActor
              && maps.back()[0].items.size() == 1 && maps.back()[0].items[0].quantity == 17,
          "P20N-3: 387 SetReplicateStorage replicates Everfall shed in 2938 (slot 77)");

    // Open Windsward shed, then switch to Everfall via 1512 UpdateStorageSession.
    shop.request(shop.clientA, block_for(shop.host.interactions, kWindswardShedTag, kOpenRow));
    shop.pass(100);
    from = shop.clientA.got.size();
    shop.send(shop.clientA, server::rep::kTypeUpdateStorageSession, storage_id_body(kFakeStorageTarget, a.id, shop.everfallActor));
    shop.pass(100);
    const auto open = shop.host.world.storage_shed().open_shed(kCharacterA);
    const auto list = panels(shop.clientA, from);
    check(open.has_value() && open->settlementId == kEverfallSettlement && open->actor == shop.everfallActor
              && !list.empty() && list.back().elements.size() == 1 && list.back().elements[0].second.quantity == 17,
          "P20N-3: 1512 UpdateStorageSession switches open shed to Everfall and updates slot 76");
    shop.end_block(shop.clientA);
}

/** P20N-4: Weight limit and 500-slot limit are enforced atomically with zero item loss or duplication. */
void p20n_limits_enforced(const Options&) {
    ShedShop shop;
    shop.enter();
    world::Entity& a = *shop.entity(kCharacterA);
    check(shop.host.world.inventory().give(kCharacterA, "TestHeavyAnvil", 2).ok(), "P20N-4: give 2 heavy anvils");
    const auto anvilSlot = slot_of(a.bag, "TestHeavyAnvil");
    const world::InstanceId anvilInst = a.bag.slots[*anvilSlot].item->instance;

    shop.request(shop.clientA, block_for(shop.host.interactions, kWindswardShedTag, kOpenRow));
    shop.pass(100);

    // 2 anvils = 12,000 tenths > 10,000 tenths max weight -> refused, bag still has 2, shed still has 0.
    shop.send(shop.clientA, server::rep::kTypeGiveItem, BagShop::bag_body(a, a, true, anvilInst, 2));
    shop.pass(100);
    check(held(a.bag, "TestHeavyAnvil") == 2
              && shop.host.world.storage_shed().shed_summary(kCharacterA, kWindswardSettlement).items.empty(),
          "P20N-4: weight limit rejects 2801 deposit atomically with zero loss/dup");

    // 1 anvil = 6,000 tenths <= 10,000 tenths -> accepted.
    shop.send(shop.clientA, server::rep::kTypeGiveItem, BagShop::bag_body(a, a, true, anvilInst, 1));
    shop.pass(100);
    check(held(a.bag, "TestHeavyAnvil") == 1
              && shop.host.world.storage_shed().shed_summary(kCharacterA, kWindswardSettlement).items.size() == 1,
          "P20N-4: under-limit deposit succeeds");
    shop.end_block(shop.clientA);

    // Slot limit (kMaxStorageSlots = 500) on Everfall shed: fill 500 unstackable rows, then try to deposit 1 more.
    for (std::uint32_t i = 0; i < world::kMaxStorageSlots; ++i) {
        const auto r = shop.host.world.storage_shed().deposit_direct(kCharacterA, kEverfallSettlement, "TestStone", 1, 0, {}, false);
        if (!r.ok()) {
            check(false, "P20N-4: seed 500 slots");
            return;
        }
    }
    check(shop.host.world.inventory().give(kCharacterA, "TestStone", 1).ok(), "P20N-4: give 1 TestStone");
    const auto stoneSlot = slot_of(a.bag, "TestStone");
    const auto fullRes = shop.host.world.storage_shed().deposit(kCharacterA, kEverfallSettlement, *stoneSlot, 1);
    check(fullRes.error == world::StorageError::shedFull && held(a.bag, "TestStone") == 1
              && shop.host.world.storage_shed().shed_summary(kCharacterA, kEverfallSettlement).items.size() == world::kMaxStorageSlots,
          "P20N-4: 500-slot limit rejects 501st stack with shedFull and zero item loss");
}

/** P20N-5: Loot-bag route (2801/2942/2939) is unaffected when a loot bag is open. */
void p20n_loot_bag_unaffected(const Options&) {
    ShedShop shop;
    shop.enter();
    world::Entity& a = *shop.entity(kCharacterA);
    shop.kill({kCharacterA});
    shop.pass(300);
    const world::LootBag* bag = shop.bag_of(kCharacterA);
    check(bag != nullptr, "P20N-5: loot bag spawned");
    if (bag == nullptr) {
        return;
    }
    const world::InstanceId ore = part_item(*bag, kCharacterA, "TestOre")->instance;
    shop.request(shop.clientA, shop.bag_block(*bag, kOpenRow));
    shop.pass(100);
    check(!shop.host.world.storage_shed().has_open_shed(kCharacterA), "P20N-5: loot bag open does not mark shed open");
    shop.send(shop.clientA, server::rep::kTypeTakeItem, BagShop::bag_body(a, a, true, ore, 2));
    shop.pass(100);
    check(held(a.bag, "TestOre") == 2, "P20N-5: 2942 routes to LootBags when a loot bag is open");
    shop.send(shop.clientA, server::rep::kTypeTakeAllItems, BagShop::bag_body(a, a));
    shop.pass(100);
    check(held(a.bag, "TestOre") == 3 && held(a.bag, "TestSword") == 1,
          "P20N-5: 2939 TakeAll routes to LootBags cleanly");
}

/** P20N-6: Launcher HTTP route (GET/POST /v1/storage) still works and shares live state with native window. */
void p20n_launcher_route_parity(const Options&) {
    ShedShop shop;
    shop.enter();
    world::Entity& a = *shop.entity(kCharacterA);
    check(shop.host.world.inventory().give(kCharacterA, "TestOre", 12).ok(), "P20N-6: give 12 TestOre");

    service::GuestAuth guestAuth;
    gamedata::AppearanceTables tables;
    bool dup = false;
    const std::string hash = service::GuestAuth::hash_password("FriendPass99", 1000);
    check(shop.host.store.create_guest_account("guest_a", hash, kSteamIdA, "Guest A", 1000, dup).has_value(), "P20N-6: guest account");
    server::http::Services services{
        shop.host.store, "127.0.0.1:32210", "test-version", "", tables, shop.host.world, {}, &guestAuth, nullptr, "", nullptr,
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
            req.headers.emplace_back("authorization", "Bearer " + token);
        }
        return server::http::handle_request(router, req);
    };
    const auto loginRes = http_call("POST", "/v1/auth/login", "", json{{"username", "guest_a"}, {"password", "FriendPass99"}}.dump());
    const std::string token = json::parse(loginRes.body)["sessionToken"].get<std::string>();

    // Open native shed first, then deposit 7 via launcher HTTP route -> native slot 76 should reflect it.
    shop.request(shop.clientA, block_for(shop.host.interactions, kWindswardShedTag, kOpenRow));
    shop.pass(100);
    const std::uint32_t slot = *slot_of(a.bag, "TestOre");
    const std::size_t from = shop.clientA.got.size();
    const auto depRes = http_call("POST", "/v1/storage", token,
                                  json{{"action", "deposit"}, {"settlementId", kWindswardSettlement}, {"bagSlot", slot}, {"quantity", 7}}.dump());
    shop.pass(100);
    check(depRes.status == 200, "P20N-6: POST /v1/storage deposit succeeds");
    const auto list = panels(shop.clientA, from);
    check(!list.empty() && list.back().elements.size() == 1 && list.back().elements[0].second.quantity == 7,
          "P20N-6: launcher deposit syncs live to open native slot 76");

    // Withdraw 5 via native 2942 -> GET /v1/storage sees 2 remaining.
    const auto summary = shop.host.world.storage_shed().shed_summary(kCharacterA, kWindswardSettlement);
    if (summary.items.empty()) { check(false, "P20N: shed summary is empty before instance lookup"); return; }
    const world::InstanceId shedInst = world::StorageShed::instance_id_for_row(summary.items[0].storageItemId);
    shop.send(shop.clientA, server::rep::kTypeTakeItem, BagShop::bag_body(a, a, true, shedInst, 5));
    shop.pass(100);
    const auto getRes = http_call("GET", "/v1/storage?settlement=6", token);
    const json doc = json::parse(getRes.body, nullptr, false);
    check(getRes.status == 200 && doc.contains("items") && doc["items"].size() == 1
              && doc["items"][0]["quantity"].get<std::uint32_t>() == 2 && held(a.bag, "TestOre") == 10,
          "P20N-6: native 2942 withdraw is immediately reflected in launcher GET /v1/storage");
    shop.end_block(shop.clientA);
}

/** P20N-7: Wire codecs for 387/1512, 7046 (with 7049), and 7048 match verified spec layouts. */
void p20n_wire_codecs(const Options&) {
    const std::array<std::uint8_t, 16> actor{0x6b, 0xbf, 0x90, 0xec, 0x53, 0xd9, 0xf3, 0x5f, 0, 0, 0, 0, 0, 0, 0, 0};
    const Bytes b32 = storage_id_body(0x1122334455667788ULL, 0x99AABBCCDDEEFF00ULL, actor);
    const auto parsed = server::rep::read_storage_id_request(b32);
    check(parsed.has_value() && parsed->call.target == 0x1122334455667788ULL
              && parsed->call.entity == 0x99AABBCCDDEEFF00ULL && parsed->storageId == actor,
          "P20N-7: 387/1512 reader parses 32-byte header + storageId");
    check(!server::rep::read_storage_id_request(Bytes(31, 0)).has_value(), "P20N-7: 387/1512 rejects non-32-byte body");

    const std::vector<server::rep::StorageSearchItem> items{{0x12345678U, 42U}};
    const Bytes r7046 = server::rep::storage_search_result_body(1ULL, 2ULL, actor, items);
    server::hub::Reader rd46(r7046);
    check(rd46.u64() == 1ULL && rd46.u64() == 2ULL && rd46.raw(16).size() == 16 && rd46.size() == 1U
              && rd46.u8() == 1U && rd46.size() == server::rep::kTypeStorageItemSimple
              && rd46.u32() == 0x12345678U && rd46.u32() == 42U && rd46.left() == 0,
          "P20N-7: 7046 encodes header, uuid, count, present=1, class 7049, crc, qty");

    const Bytes r7048 = server::rep::storage_search_items_body(1ULL, 2ULL, actor, items, 0U, true);
    server::hub::Reader rd48(r7048);
    check(rd48.u64() == 1ULL && rd48.u64() == 2ULL && rd48.raw(16).size() == 16 && rd48.size() == 1U
              && rd48.u32() == 0U && rd48.u8() == 1U && rd48.size() == server::rep::kTypeStorageItemSimple
              && rd48.u32() == 0x12345678U && rd48.u32() == 42U && rd48.u32() == 0U && rd48.u8() == 1U && rd48.left() == 0,
          "P20N-7: 7048 encodes header, uuid, indexed polymorphic 7049 items, page u32, done bool");
}

} // namespace

std::vector<Case> phase20n_storage_cases() {
    return {
        {"P20N-1", "native storage open (action 26) -> slot 76 (1755) + slot 77 (2938 children 0..3) and close (2473)", p20n_open_and_close},
        {"P20N-2", "native storage deposit (2801), withdraw (2942), and take-all (2939) round-trip", p20n_deposit_withdraw_roundtrip},
        {"P20N-3", "native storage 387 SetReplicateStorage and 1512 UpdateStorageSession settlement switch", p20n_replicate_and_switch_session},
        {"P20N-4", "native storage weight limit and 500-slot limit enforced atomically", p20n_limits_enforced},
        {"P20N-5", "loot-bag 2801/2942/2939 route unaffected when loot bag is open", p20n_loot_bag_unaffected},
        {"P20N-6", "launcher HTTP /v1/storage route parity and live sync with native window", p20n_launcher_route_parity},
        {"P20N-7", "native storage wire codecs (387/1512, 7046/7049, 7048)", p20n_wire_codecs},
    };
}

} // namespace soulwarden::backend::tests

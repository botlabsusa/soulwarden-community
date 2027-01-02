// Phase 20M: native in-game Trading Post window (minimum path):
// open via action 21 (S_hearthhome waived without granting), search (832 -> 2538),
// my orders (2556 -> 2278), sell/create (2972 -> 1488 + 634), buy (2212 reason 1 -> 2451/2964),
// cancel (2212 reason 3 -> 2965), failure replies (1298), SWTPORD1 contract id round-trip,
// and launcher HTTP /v1/market route parity.

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "gamedata/appearance_tables.h"
#include "server/http/request_handler.h"
#include "server/http/router.h"
#include "server/http/routes.h"
#include "server/hub/wire.h"
#include "server/rep/trading_post_messages.h"
#include "service/guest_auth.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/loot_bag_fixture.h"
#include "world/trading_post.h"

namespace soulwarden::backend::tests {
namespace {

using namespace bags;
using nlohmann::json;

constexpr std::uint8_t kTradingPostTag = 1; // object_tagged indexes objects()[tag - 1]
constexpr std::uint8_t kStoragePostTag = 2; // storage shed bound that also offers OpenTradingPostOption
constexpr std::uint8_t kOpenTpRow = 1;
constexpr std::uint8_t kGatedStorageRow = 2;
constexpr std::uint64_t kFakeContractsTarget = 0x5750C0A700000001ULL;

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

const Sent* find_reply(const FakeClient& client, std::uint32_t type, std::size_t from) {
    for (std::size_t i = from; i < client.got.size(); ++i) {
        if (client.got[i].type == type) {
            return &client.got[i];
        }
    }
    return nullptr;
}

Bytes build_search_832(std::uint64_t target, std::uint64_t entity, const std::array<std::uint8_t, 16>& lookupId) {
    server::hub::Writer w;
    w.u64(target);
    w.u64(entity);
    // Minimal query payload followed by the trailing 16-byte lookupId.
    w.u32(0);
    w.raw(lookupId);
    return w.data();
}

Bytes build_lookup_2556(std::uint64_t target, std::uint64_t entity, const std::array<std::uint8_t, 16>& lookupId) {
    server::hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.raw(lookupId);
    w.u32(0);
    return w.data();
}

Bytes build_create_2972(std::uint64_t target, std::uint64_t entity, std::uint32_t contractType,
                        std::uint64_t unitPriceCents, std::uint32_t quantity, std::uint32_t durationDays,
                        std::uint32_t itemCrc, const world::InstanceId& itemInstanceId,
                        const std::array<std::uint8_t, 16>& requestId) {
    server::hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.u32(contractType);
    w.u64(unitPriceCents);
    w.u32(quantity);
    w.u32(durationDays);
    w.u32(itemCrc);
    w.u16(500); // gearScore
    w.u8(1);    // rarityLevel
    w.size(0);  // perks
    w.u32(0);   // perkCount
    w.u32(0);   // gemPerkCount
    w.u32(0);   // extra u32
    // Final 36 bytes: itemInstanceId (16), requestId (16), trailing (4)
    w.raw(itemInstanceId);
    w.raw(requestId);
    w.u32(0);
    return w.data();
}

Bytes build_complete_2212(std::uint64_t target, std::uint64_t entity,
                          const std::array<std::uint8_t, 16>& contractId,
                          const std::array<std::uint8_t, 16>& requestId,
                          std::uint32_t contractType, std::uint32_t count, std::uint32_t reason,
                          std::uint32_t itemCrc) {
    server::hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.raw(contractId);
    w.raw(requestId);
    w.u32(contractType);
    w.u32(count);
    w.u32(reason);
    w.u32(itemCrc);
    w.u32(count); // descriptorQuantity
    w.u16(500);   // gearScore
    w.size(0);    // perks
    w.u32(0);     // trailing
    return w.data();
}

struct TpShop : BagShop {
    TpShop() : BagShop(":memory:", false, true) {
        gamedata::InteractionOption takeAll = option_row("TakeAllOption", 28, true);
        gamedata::InteractionOption openTp = option_row("OpenTradingPostOption", 21, true);
        openTp.requiredAchievement = 0; // S_hearthhome
        gamedata::InteractionOption gatedStorage = option_row("OpenStorageOption", 26, true);
        gatedStorage.requiredAchievement = 1; // OtherAchievement (must stay enforced)

        gamedata::InteractionObject tp =
            object_of(kTradingPostTag, gamedata::InteractionKind::tradingPost, {101.0F, 200.0F, 30.0F}, {kOpenTpRow});
        tp.region = "Windsward";
        gamedata::InteractionObject shed =
            object_of(kStoragePostTag, gamedata::InteractionKind::storage, {102.0F, 200.0F, 30.0F}, {kOpenTpRow, kGatedStorageRow});
        shed.region = "Windsward";

        std::vector<gamedata::InteractionAchievement> achs{
            {"S_hearthhome", 2050},
            {"OtherAchievement", 2051},
        };
        if (!host.interactions.set({takeAll, openTp, gatedStorage}, achs, {tp, shed}, {bag_template()})) {
            throw std::runtime_error("P20M: failed to set interactions: " + host.interactions.error());
        }
        if (!host.interactions.set_loot_containers({{"personal", bag_container()}})) {
            throw std::runtime_error("P20M: failed to set loot containers");
        }
        host.catalog.set(bag_items());
    }
};

/** P20M-1: Contract ID SWTPORD1 + big-endian u64 round-trip and rejection of bad prefixes. */
void p20m_contract_id_roundtrip(const Options&) {
    check(!world::TradingPost::order_id_from_contract(world::TradingPost::contract_id_for_order(0ULL)).has_value(),
          "P20M-1: orderId 0 rejected by order_id_from_contract");
    for (const std::uint64_t orderId : {1ULL, 42ULL, 0x0102030405060708ULL, 0xFFFFFFFFFFFFFFFFULL}) {
        const auto cid = world::TradingPost::contract_id_for_order(orderId);
        check(cid[0] == 'S' && cid[1] == 'W' && cid[2] == 'T' && cid[3] == 'P'
                  && cid[4] == 'O' && cid[5] == 'R' && cid[6] == 'D' && cid[7] == '1',
              "P20M-1: contract id starts with SWTPORD1 prefix");
        const auto decoded = world::TradingPost::order_id_from_contract(cid);
        check(decoded.has_value() && *decoded == orderId, "P20M-1: contract id round-trips exact u64 order id");
    }
    std::array<std::uint8_t, 16> bad = world::TradingPost::contract_id_for_order(99);
    bad[7] = '2';
    check(!world::TradingPost::order_id_from_contract(bad).has_value(), "P20M-1: rejects wrong prefix");
}

/** P20M-2: Open via action 21 on tradingPost & storage waives only S_hearthhome without granting it. */
void p20m_open_and_waiver(const Options&) {
    TpShop shop;
    shop.enter();
    world::Entity& a = *shop.entity(kCharacterA);
    check(std::find(a.achievements.begin(), a.achievements.end(), 2050U) != a.achievements.end(),
          "P20M-2: Phase 21T-A grants S_hearthhome at world entry");
    // Remove it in memory to keep proving the server fallback waiver.
    a.achievements.erase(std::remove(a.achievements.begin(), a.achievements.end(), 2050U), a.achievements.end());

    // Open on InteractionKind::tradingPost -> accepted (3743 result 1).
    const std::size_t from1 = shop.clientA.got.size();
    shop.request(shop.clientA, block_for(shop.host.interactions, kTradingPostTag, kOpenTpRow));
    shop.pass(100);
    check(replies(shop.clientA, from1) == std::vector<std::pair<unsigned, unsigned>>{{21U, 1U}},
          "P20M-2: action 21 OpenTradingPostOption accepted on tradingPost with S_hearthhome waived");
    check(shop.host.world.trading_post().has_open_post(kCharacterA), "P20M-2: open trading post session recorded");
    check(std::find(a.achievements.begin(), a.achievements.end(), 2050U) == a.achievements.end(),
          "P20M-2: S_hearthhome achievement is NOT granted on open");

    // Close via 2473 -> clears session.
    shop.end_block(shop.clientA);
    shop.pass(100);
    check(!shop.host.world.trading_post().has_open_post(kCharacterA), "P20M-2: 2473 close clears open post session");

    // Open on InteractionKind::storage (also offers action 21) -> accepted.
    const std::size_t from2 = shop.clientA.got.size();
    shop.request(shop.clientA, block_for(shop.host.interactions, kStoragePostTag, kOpenTpRow));
    shop.pass(100);
    check(replies(shop.clientA, from2) == std::vector<std::pair<unsigned, unsigned>>{{21U, 1U}},
          "P20M-2: action 21 OpenTradingPostOption accepted on storage bound");
    shop.end_block(shop.clientA);
    shop.pass(100);

    // Other required achievements on non-TP options stay enforced (result != 1).
    const std::size_t from3 = shop.clientA.got.size();
    shop.request(shop.clientA, block_for(shop.host.interactions, kStoragePostTag, kGatedStorageRow));
    shop.pass(100);
    const auto r3 = replies(shop.clientA, from3);
    check(!r3.empty() && r3[0].first == 26U && r3[0].second != 1U,
          "P20M-2: non-S_hearthhome achievement requirement stays enforced");
}

/** P20M-3: Search (832 -> 2538) returns open orders and my orders (2556 -> 2278) returns only own orders. */
void p20m_search_and_my_orders(const Options&) {
    TpShop shop;
    shop.enter();
    world::Entity& a = *shop.entity(kCharacterA);
    world::Entity& b = *shop.entity(kCharacterB);
    check(shop.host.world.inventory().give(kCharacterA, "TestOre", 10).ok(), "P20M-3: give A TestOre");
    check(shop.host.world.inventory().give(kCharacterB, "TestOre", 10).ok(), "P20M-3: give B TestOre");
    (void)shop.host.world.inventory().set_coin(kCharacterA, 100000);
    (void)shop.host.world.inventory().set_coin(kCharacterB, 100000);

    const auto sA = shop.host.world.trading_post().place_sell_order(kCharacterA, *slot_of(a.bag, "TestOre"), 5, 500, 14);
    const auto sB = shop.host.world.trading_post().place_sell_order(kCharacterB, *slot_of(b.bag, "TestOre"), 3, 600, 14);
    check(sA.ok() && sB.ok(), "P20M-3: seed A and B orders");

    // 832 SearchContracts from A -> 2538 with both open orders.
    const std::array<std::uint8_t, 16> lookup1{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    const std::size_t fromSearch = shop.clientA.got.size();
    shop.send(shop.clientA, server::rep::kTypeSearchContracts, build_search_832(kFakeContractsTarget, a.id, lookup1));
    shop.pass(100);
    const auto* rSearch = find_reply(shop.clientA, server::rep::kTypeOnSearchContracts, fromSearch);
    check(rSearch != nullptr, "P20M-3: 832 SearchContracts replies with 2538 OnSearchContracts");
    if (rSearch != nullptr) {
        server::hub::Reader rd(rSearch->body);
        check(rd.u64() == kFakeContractsTarget && rd.u64() == a.id, "P20M-3: 2538 echoes header");
        const auto gotId = rd.raw(16);
        check(gotId.size() == 16 && std::equal(gotId.begin(), gotId.end(), lookup1.begin()), "P20M-3: 2538 echoes lookupId");
        check(rd.size() == 2U, "P20M-3: 2538 returns both open sell orders");
    }

    // 2556 LookupContractsByParticipant from A -> 2278 with only A's 1 order.
    const std::array<std::uint8_t, 16> lookup2{16, 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1};
    const std::size_t fromMine = shop.clientA.got.size();
    shop.send(shop.clientA, server::rep::kTypeLookupContractsByParticipant,
              build_lookup_2556(kFakeContractsTarget, a.id, lookup2));
    shop.pass(100);
    const auto* rMine = find_reply(shop.clientA, server::rep::kTypeOnLookupContractsByParticipant, fromMine);
    check(rMine != nullptr, "P20M-3: 2556 LookupContractsByParticipant replies with 2278");
    if (rMine != nullptr) {
        server::hub::Reader rd(rMine->body);
        check(rd.u64() == kFakeContractsTarget && rd.u64() == a.id, "P20M-3: 2278 echoes header");
        const auto gotId = rd.raw(16);
        check(gotId.size() == 16 && std::equal(gotId.begin(), gotId.end(), lookup2.begin()), "P20M-3: 2278 echoes lookupId");
        check(rd.size() == 1U, "P20M-3: 2278 returns only A's own order");
    }
}

/** P20M-4: Sell (2972 -> 1488 + 634) creates order & takes item atomically; failure replies 1298. */
void p20m_sell_and_failures(const Options&) {
    TpShop shop;
    shop.enter();
    world::Entity& a = *shop.entity(kCharacterA);
    check(shop.host.world.inventory().give(kCharacterA, "TestOre", 10).ok(), "P20M-4: give A 10 TestOre");
    (void)shop.host.world.inventory().set_coin(kCharacterA, 100000);
    const std::uint64_t coinBefore = a.wallet.coin;
    const std::uint32_t slot = *slot_of(a.bag, "TestOre");
    const world::InstanceId inst = a.bag.slots[slot].item->instance;
    const std::uint32_t crc = world::TradingPost::item_id_crc("TestOre");

    // Buy order (contractType 0) is refused with 1298.
    const std::array<std::uint8_t, 16> badReq{0xAA, 1};
    const std::size_t fromBad = shop.clientA.got.size();
    shop.send(shop.clientA, server::rep::kTypeCreateContractRequest,
              build_create_2972(kFakeContractsTarget, a.id, server::rep::kContractTypeBuy, 500, 4, 14, crc, inst, badReq));
    shop.pass(100);
    check(find_reply(shop.clientA, server::rep::kTypeOnContractActionFailed, fromBad) != nullptr,
          "P20M-4: contractType 0 (buy order) refused with 1298");
    check(held(a.bag, "TestOre") == 10 && a.wallet.coin == coinBefore,
          "P20M-4: failed create leaves bag and coin untouched");

    // Valid sell order (contractType 1) -> 1488 + 634, takes 4 TestOre and deducts listing fee.
    const std::array<std::uint8_t, 16> reqId{0xBB, 2, 3, 4};
    const std::size_t fromSell = shop.clientA.got.size();
    shop.send(shop.clientA, server::rep::kTypeCreateContractRequest,
              build_create_2972(kFakeContractsTarget, a.id, server::rep::kContractTypeSell, 1000, 4, 14, crc, inst, reqId));
    shop.pass(100);
    const auto* r1488 = find_reply(shop.clientA, server::rep::kTypeOnCreateContractId, fromSell);
    const auto* r634 = find_reply(shop.clientA, server::rep::kTypeOnCreateContract, fromSell);
    check(r1488 != nullptr && r634 != nullptr, "P20M-4: valid 2972 sell replies with 1488 and 634");
    check(held(a.bag, "TestOre") == 6, "P20M-4: 4 TestOre removed from bag atomically");
    check(a.wallet.coin < coinBefore, "P20M-4: listing fee deducted from coin");
    if (r1488 != nullptr) {
        server::hub::Reader rd(r1488->body);
        (void)rd.u64();
        (void)rd.u64();
        const auto cidRaw = rd.raw(16);
        std::array<std::uint8_t, 16> cid{};
        std::copy(cidRaw.begin(), cidRaw.end(), cid.begin());
        const auto orderId = world::TradingPost::order_id_from_contract(cid);
        check(orderId.has_value() && shop.host.world.trading_post().find_order(*orderId).has_value(),
              "P20M-4: 1488 contract id decodes to created DB order");
    }
}

/** P20M-5: Buy (2212 reason 1 -> 2451 partial / 2964 full) moves gold & item atomically; own-buy refused. */
void p20m_buy_and_own_refusal(const Options&) {
    TpShop shop;
    shop.enter();
    world::Entity& a = *shop.entity(kCharacterA);
    world::Entity& b = *shop.entity(kCharacterB);
    check(shop.host.world.inventory().give(kCharacterA, "TestOre", 10).ok(), "P20M-5: give A TestOre");
    (void)shop.host.world.inventory().set_coin(kCharacterA, 100000);
    (void)shop.host.world.inventory().set_coin(kCharacterB, 100000);

    const auto created = shop.host.world.trading_post().place_sell_order(kCharacterA, *slot_of(a.bag, "TestOre"), 6, 1000, 14);
    check(created.ok(), "P20M-5: A posts 6 TestOre @ 1000");
    const auto cid = world::TradingPost::contract_id_for_order(created.order.orderId);
    const std::uint32_t crc = world::TradingPost::item_id_crc("TestOre");

    // A trying to buy own order -> 1298 failure, inventory/gold unchanged.
    const std::uint64_t aCoinBefore = a.wallet.coin;
    const std::size_t fromOwn = shop.clientA.got.size();
    shop.send(shop.clientA, server::rep::kTypeCompleteContractRequest,
              build_complete_2212(kFakeContractsTarget, a.id, cid, {0x11}, server::rep::kContractTypeSell, 2,
                                  server::rep::kCompletionReasonSucceeded, crc));
    shop.pass(100);
    check(find_reply(shop.clientA, server::rep::kTypeOnContractActionFailed, fromOwn) != nullptr,
          "P20M-5: buying own order refused with 1298");
    check(a.wallet.coin == aCoinBefore && held(a.bag, "TestOre") == 4,
          "P20M-5: refused own-buy leaves gold and bag untouched");

    // B partial buy of 2 -> 2451 OnPartiallyCompleteContract; B gets 2 TestOre, B loses gold, A gains proceeds.
    const std::uint64_t bCoinBefore = b.wallet.coin;
    const std::size_t fromPart = shop.clientB.got.size();
    shop.send(shop.clientB, server::rep::kTypeCompleteContractRequest,
              build_complete_2212(kFakeContractsTarget, b.id, cid, {0x22}, server::rep::kContractTypeSell, 2,
                                  server::rep::kCompletionReasonSucceeded, crc));
    shop.pass(100);
    check(find_reply(shop.clientB, server::rep::kTypeOnPartiallyCompleteContract, fromPart) != nullptr,
          "P20M-5: partial buy replies with 2451 OnPartiallyCompleteContract");
    check(held(b.bag, "TestOre") == 2, "P20M-5: buyer received 2 TestOre");
    check(b.wallet.coin < bCoinBefore && a.wallet.coin > aCoinBefore,
          "P20M-5: gold moved from buyer to seller");

    // B full buy of remaining 4 -> 2964 OnFullyCompleteContract.
    const std::size_t fromFull = shop.clientB.got.size();
    shop.send(shop.clientB, server::rep::kTypeCompleteContractRequest,
              build_complete_2212(kFakeContractsTarget, b.id, cid, {0x33}, server::rep::kContractTypeSell, 4,
                                  server::rep::kCompletionReasonSucceeded, crc));
    shop.pass(100);
    check(find_reply(shop.clientB, server::rep::kTypeOnFullyCompleteContract, fromFull) != nullptr,
          "P20M-5: full buy replies with 2964 OnFullyCompleteContract");
    check(held(b.bag, "TestOre") == 6, "P20M-5: buyer now holds all 6 TestOre");

    // Bad contract id -> 1298.
    const std::size_t fromBadId = shop.clientB.got.size();
    shop.send(shop.clientB, server::rep::kTypeCompleteContractRequest,
              build_complete_2212(kFakeContractsTarget, b.id, {0, 1, 2, 3}, {0x44}, server::rep::kContractTypeSell, 1,
                                  server::rep::kCompletionReasonSucceeded, crc));
    shop.pass(100);
    check(find_reply(shop.clientB, server::rep::kTypeOnContractActionFailed, fromBadId) != nullptr,
          "P20M-5: bad contract id replies with 1298");
}

/** P20M-6: Cancel (2212 reason 3 -> 2965) returns item atomically; non-owner cancel refused with 1298. */
void p20m_cancel_order(const Options&) {
    TpShop shop;
    shop.enter();
    world::Entity& a = *shop.entity(kCharacterA);
    world::Entity& b = *shop.entity(kCharacterB);
    check(shop.host.world.inventory().give(kCharacterA, "TestOre", 10).ok(), "P20M-6: give A TestOre");
    (void)shop.host.world.inventory().set_coin(kCharacterA, 100000);

    const auto created = shop.host.world.trading_post().place_sell_order(kCharacterA, *slot_of(a.bag, "TestOre"), 7, 500, 14);
    check(created.ok() && held(a.bag, "TestOre") == 3, "P20M-6: A posted 7 TestOre, 3 left in bag");
    const auto cid = world::TradingPost::contract_id_for_order(created.order.orderId);
    const std::uint32_t crc = world::TradingPost::item_id_crc("TestOre");

    // B cannot cancel A's order -> 1298.
    const std::size_t fromB = shop.clientB.got.size();
    shop.send(shop.clientB, server::rep::kTypeCompleteContractRequest,
              build_complete_2212(kFakeContractsTarget, b.id, cid, {0x55}, server::rep::kContractTypeSell, 7,
                                  server::rep::kCompletionReasonCanceled, crc));
    shop.pass(100);
    check(find_reply(shop.clientB, server::rep::kTypeOnContractActionFailed, fromB) != nullptr,
          "P20M-6: non-owner cancel refused with 1298");
    check(held(a.bag, "TestOre") == 3, "P20M-6: order still open after failed non-owner cancel");

    // A cancels own order -> 2965 OnCancelContract, 7 TestOre returned to A's bag.
    const std::size_t fromA = shop.clientA.got.size();
    shop.send(shop.clientA, server::rep::kTypeCompleteContractRequest,
              build_complete_2212(kFakeContractsTarget, a.id, cid, {0x66}, server::rep::kContractTypeSell, 7,
                                  server::rep::kCompletionReasonCanceled, crc));
    shop.pass(100);
    check(find_reply(shop.clientA, server::rep::kTypeOnCancelContract, fromA) != nullptr,
          "P20M-6: owner cancel replies with 2965 OnCancelContract");
    check(held(a.bag, "TestOre") == 10, "P20M-6: all 7 TestOre returned atomically to seller bag");
}

/** P20M-7: Launcher HTTP GET/POST /v1/market routes still work with guest auth and share live data. */
void p20m_launcher_route_parity(const Options&) {
    TpShop shop;
    shop.enter();
    world::Entity& a = *shop.entity(kCharacterA);
    world::Entity& b = *shop.entity(kCharacterB);
    check(shop.host.world.inventory().give(kCharacterA, "TestOre", 10).ok(), "P20M-7: give A TestOre");
    (void)shop.host.world.inventory().set_coin(kCharacterA, 100000);
    (void)shop.host.world.inventory().set_coin(kCharacterB, 100000);

    service::GuestAuth guestAuth;
    gamedata::AppearanceTables tables;
    bool dup = false;
    const std::string hash = service::GuestAuth::hash_password("FriendPass99", 1000);
    check(shop.host.store.create_guest_account("guest_a", hash, kSteamIdA, "Guest A", 1000, dup).has_value(), "P20M-7: guest A");
    check(shop.host.store.create_guest_account("guest_b", hash, kSteamIdB, "Guest B", 1000, dup).has_value(), "P20M-7: guest B");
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

    // Unauthenticated /v1/market still returns 401 (guest auth unchanged).
    check(http_call("GET", "/v1/market", "").status == 401, "P20M-7: unauthenticated GET /v1/market stays 401");

    const std::string tokA = json::parse(http_call("POST", "/v1/auth/login", "",
                                                   json{{"username", "guest_a"}, {"password", "FriendPass99"}}.dump()).body)["sessionToken"];
    const std::string tokB = json::parse(http_call("POST", "/v1/auth/login", "",
                                                   json{{"username", "guest_b"}, {"password", "FriendPass99"}}.dump()).body)["sessionToken"];

    // A creates a sell order via native 2972 -> visible in launcher GET /v1/market.
    const std::uint32_t slot = *slot_of(a.bag, "TestOre");
    const world::InstanceId inst = a.bag.slots[slot].item->instance;
    const std::uint32_t crc = world::TradingPost::item_id_crc("TestOre");
    shop.send(shop.clientA, server::rep::kTypeCreateContractRequest,
              build_create_2972(kFakeContractsTarget, a.id, server::rep::kContractTypeSell, 750, 5, 14, crc, inst, {0x77}));
    shop.pass(100);

    const auto getRes = http_call("GET", "/v1/market", tokB);
    const json doc = json::parse(getRes.body, nullptr, false);
    check(getRes.status == 200 && doc.contains("orders") && doc["orders"].size() == 1
              && doc["orders"][0]["quantity"].get<std::uint32_t>() == 5,
          "P20M-7: native 2972 sell order immediately visible in launcher GET /v1/market");

    // B buys all 5 via launcher POST /v1/market -> native 832 search now returns 0 open orders.
    const std::uint64_t orderId = doc["orders"][0]["orderId"].get<std::uint64_t>();
    const auto buyRes = http_call("POST", "/v1/market", tokB,
                                  json{{"action", "buy"}, {"orderId", orderId}, {"quantity", 5}}.dump());
    check(buyRes.status == 200 && held(b.bag, "TestOre") == 5, "P20M-7: launcher POST /v1/market buy succeeds");

    const std::size_t fromAfter = shop.clientA.got.size();
    shop.send(shop.clientA, server::rep::kTypeSearchContracts, build_search_832(kFakeContractsTarget, a.id, {0x88}));
    shop.pass(100);
    const auto* rAfter = find_reply(shop.clientA, server::rep::kTypeOnSearchContracts, fromAfter);
    check(rAfter != nullptr, "P20M-7: native 832 search after launcher buy replies with 2538");
    if (rAfter != nullptr) {
        server::hub::Reader rd(rAfter->body);
        (void)rd.u64();
        (void)rd.u64();
        (void)rd.raw(16);
        check(rd.size() == 0U, "P20M-7: native 832 search sees 0 open orders after launcher buy");
    }
}

} // namespace

std::vector<Case> phase20m_tp_cases() {
    return {
        {"P20M-1", "native trading post SWTPORD1 contract id round-trip", p20m_contract_id_roundtrip},
        {"P20M-2", "native trading post open (action 21) waives only S_hearthhome without granting it", p20m_open_and_waiver},
        {"P20M-3", "native trading post search (832 -> 2538) and my orders (2556 -> 2278)", p20m_search_and_my_orders},
        {"P20M-4", "native trading post sell (2972 -> 1488 + 634) atomic item/fee and 1298 failure", p20m_sell_and_failures},
        {"P20M-5", "native trading post buy (2212 reason 1 -> 2451/2964) atomic gold/item and own-order 1298", p20m_buy_and_own_refusal},
        {"P20M-6", "native trading post cancel (2212 reason 3 -> 2965) atomic item return and non-owner 1298", p20m_cancel_order},
        {"P20M-7", "launcher HTTP /v1/market parity, guest auth, and shared order state", p20m_launcher_route_parity},
    };
}

} // namespace soulwarden::backend::tests

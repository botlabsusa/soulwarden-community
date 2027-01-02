// Phase 21E: real LAN player-to-player trade (offer items & coin, lock, confirm, single atomic SQLite Batch swap, duplication & race tests).

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "server/hub/wire.h"
#include "server/rep/states/state_codecs.h"
#include "server/rep/trade_messages.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/server_host.h"
#include "support/test_players.h"
#include "world/inventory.h"
#include "world/p2p_trade.h"
#include "world/world.h"

namespace soulwarden::backend::tests {
namespace {

namespace rep = server::rep;
namespace hub = server::hub;

std::string hex16(const std::array<std::uint8_t, 16>& bytes) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out(32U, '0');
    for (std::size_t i = 0; i < 16U; ++i) {
        out[i * 2U] = kHex[(bytes[i] >> 4U) & 0x0FU];
        out[i * 2U + 1U] = kHex[bytes[i] & 0x0FU];
    }
    return out;
}

struct TradeTestSink : world::SessionSink {
    void character_lost(world::LostCause) override {}
};

std::string enter_trader(ServerHost& host,
                         world::SessionId sessionId,
                         const std::string& suffix,
                         const std::string& name,
                         world::SessionSink& sink,
                         float x = 100.0F,
                         float y = 100.0F) {
    const std::string cid = "p21e-" + suffix;
    const state::WorldPosition pos{x, y, 10.0F};
    const Player p = add_player(host.store, "7656119800022" + suffix, name, cid, name, pos);
    const auto res = host.world.enter(sessionId, sink, cid, p.account.personaId);
    check(res.entity != 0, "P21E: enter_trader " + name);
    return cid;
}

state::ItemRow make_bag_item(const std::string& instId,
                             std::uint32_t slot,
                             const std::string& itemId,
                             std::uint32_t qty,
                             std::uint32_t flags = 0) {
    state::ItemRow row;
    row.instanceId = instId;
    row.container = state::kContainerBag;
    row.slot = slot;
    row.itemId = itemId;
    row.quantity = qty;
    row.gearScore = 500;
    row.durability = 1000;
    row.maxDurability = 1000;
    row.flags = flags;
    row.chrono = slot + 1U;
    return row;
}

std::uint32_t count_item_qty(state::Store& store, const std::string& cid, const std::string& itemId) {
    std::uint32_t total = 0;
    for (const state::ItemRow& row : store.list_items(cid)) {
        if (row.container == state::kContainerBag && row.itemId == itemId) {
            total += row.quantity;
        }
    }
    return total;
}

void p21e_happy_path_items_split_and_coin(const Options&) {
    service::RepServerOptions options;
    options.serverVersion = "test-version";
    ServerHost host(options);

    TradeTestSink sA, sB, sFar;
    const std::string cA = enter_trader(host, 401, "001", "TraderA", sA, 100.0F, 100.0F);
    const std::string cB = enter_trader(host, 402, "002", "TraderB", sB, 105.0F, 100.0F); // 5 m
    const std::string cFar = enter_trader(host, 403, "003", "TraderFar", sFar, 200.0F, 100.0F); // 100 m

    // Range & block checks
    check(host.world.trades().start_session(cA, "TraderFar") == world::TradeError::outOfRange,
          "P21E1: out-of-range trade rejected");
    check(host.store.add_block(cB, cA, 1000), "P21E1: TraderB blocks TraderA");
    check(host.world.trades().start_session(cA, "TraderB") == world::TradeError::blocked,
          "P21E1: blocked trade rejected");
    check(host.store.remove_block(cB, cA), "P21E1: TraderB unblocks TraderA");

    // Seed bags & wallets: A has 10 IronOre (will trade 4) + 1 Sword (full stack) + 5000 coin (will trade 1500)
    // B has 3 Potion (full stack) + 2000 coin (will trade 500)
    const std::string instOre = "00000000000000000000000000000001";
    const std::string instSword = "00000000000000000000000000000002";
    const std::string instPot = "00000000000000000000000000000003";
    check(host.store.write_items(cA, {}, {make_bag_item(instOre, 0, "OreT1", 10), make_bag_item(instSword, 1, "1hSwordT1", 1)}, 5000),
          "P21E1: seed A items & coin");
    check(host.store.write_items(cB, {}, {make_bag_item(instPot, 0, "PotionHealthT1", 3)}, 2000),
          "P21E1: seed B items & coin");
    host.world.inventory().load(*host.world.find_character(cA));
    host.world.inventory().load(*host.world.find_character(cB));

    check(host.world.trades().start_session(cA, "TraderB") == world::TradeError::none, "P21E1: start trade session");
    check(host.world.trades().update_coin(cA, 1500) == world::TradeError::none, "P21E1: A offers 1500 coin");
    check(host.world.trades().update_items(cA, {{instOre, 4}, {instSword, 1}}) == world::TradeError::none,
          "P21E1: A offers 4 OreT1 (partial split) + 1 1hSwordT1 (full)");
    check(host.world.trades().update_coin(cB, 500) == world::TradeError::none, "P21E1: B offers 500 coin");
    check(host.world.trades().update_items(cB, {{instPot, 3}}) == world::TradeError::none, "P21E1: B offers 3 PotionHealthT1");

    // Cannot confirm before both lock
    check(host.world.trades().lock_offer(cA) == world::TradeError::none, "P21E1: A locks");
    check(host.world.trades().confirm(cA).error == world::TradeError::notLocked, "P21E1: cannot confirm before B locks");
    check(host.world.trades().lock_offer(cB) == world::TradeError::none, "P21E1: B locks");

    const auto c1 = host.world.trades().confirm(cA);
    check(c1.error == world::TradeError::none && !c1.completed, "P21E1: A confirms, waiting on B");
    const auto c2 = host.world.trades().confirm(cB);
    check(c2.error == world::TradeError::none && c2.completed, "P21E1: B confirms, atomic swap completes");
    check(!host.world.trades().in_trade(cA) && !host.world.trades().in_trade(cB), "P21E1: session closed after commit");

    // Verify exact DB & live balances (conservation of items and coin — zero duplication!)
    check(host.store.currency(cA, state::kCurrencyCoin) == 4000 && host.world.find_character(cA)->wallet.coin == 4000,
          "P21E1: A coin = 5000 - 1500 + 500 = 4000");
    check(host.store.currency(cB, state::kCurrencyCoin) == 3000 && host.world.find_character(cB)->wallet.coin == 3000,
          "P21E1: B coin = 2000 - 500 + 1500 = 3000");
    check(count_item_qty(host.store, cA, "OreT1") == 6 && count_item_qty(host.store, cB, "OreT1") == 4,
          "P21E1: partial stack split conserves OreT1 (6 + 4 = 10)");
    check(count_item_qty(host.store, cA, "1hSwordT1") == 0 && count_item_qty(host.store, cB, "1hSwordT1") == 1,
          "P21E1: full stack transfers 1hSwordT1 cleanly");
    check(count_item_qty(host.store, cA, "PotionHealthT1") == 3 && count_item_qty(host.store, cB, "PotionHealthT1") == 0,
          "P21E1: full stack transfers PotionHealthT1 cleanly");
}

void p21e_bound_coin_and_space_validation(const Options&) {
    service::RepServerOptions options;
    options.serverVersion = "test-version";
    ServerHost host(options);

    TradeTestSink sA, sB;
    const std::string cA = enter_trader(host, 411, "101", "BoundA", sA);
    const std::string cB = enter_trader(host, 412, "102", "BoundB", sB);

    const std::string instBound = "00000000000000000000000000000011";
    const std::string instLocked = "00000000000000000000000000000012";
    const std::string instGood = "00000000000000000000000000000013";
    check(host.store.write_items(cA, {},
                                 {make_bag_item(instBound, 0, "OreT1", 1, 1U),
                                  make_bag_item(instLocked, 1, "OreT1", 1, 2U),
                                  make_bag_item(instGood, 2, "OreT1", 5, 0U)},
                                 100),
          "P21E2: seed A items");
    // Fill B's bag to exact capacity
    const std::size_t capB = world::kMaxContainerSlots;
    std::vector<state::ItemRow> fullBagB;
    fullBagB.reserve(capB);
    for (std::size_t i = 0; i < capB; ++i) {
        std::array<std::uint8_t, 16> raw{};
        raw[0] = 0xB0;
        raw[14] = static_cast<std::uint8_t>((i >> 8) & 0xFFU);
        raw[15] = static_cast<std::uint8_t>(i & 0xFFU);
        fullBagB.push_back(make_bag_item(hex16(raw), static_cast<std::uint32_t>(i), "TimberT1", 1, 0U));
    }
    check(host.store.write_items(cB, {}, fullBagB, 100), "P21E2: fill B bag completely");
    host.world.inventory().load(*host.world.find_character(cA));
    host.world.inventory().load(*host.world.find_character(cB));

    check(host.world.trades().start_session(cA, "BoundB") == world::TradeError::none, "P21E2: start trade");
    check(host.world.trades().update_items(cA, {{instBound, 1}}) == world::TradeError::boundItem,
          "P21E2: bound item rejected");
    check(host.world.trades().update_items(cA, {{instLocked, 1}}) == world::TradeError::boundItem,
          "P21E2: locked item rejected");
    check(host.world.trades().update_coin(cA, 999) == world::TradeError::insufficientCoin,
          "P21E2: offering more coin than wallet rejected");

    // B's bag is full and B offers nothing -> commit must fail with insufficientSpace and leave both unchanged
    check(host.world.trades().update_items(cA, {{instGood, 5}}) == world::TradeError::none, "P21E2: A offers good item");
    check(host.world.trades().lock_offer(cA) == world::TradeError::none && host.world.trades().lock_offer(cB) == world::TradeError::none,
          "P21E2: both lock");
    check(host.world.trades().confirm(cA).error == world::TradeError::none, "P21E2: A confirms");
    const auto failFull = host.world.trades().confirm(cB);
    check(failFull.error == world::TradeError::insufficientSpace && !failFull.completed,
          "P21E2: full receiver bag rejected at commit with insufficientSpace");
    check(count_item_qty(host.store, cA, "OreT1") == 7 && count_item_qty(host.store, cB, "OreT1") == 0,
          "P21E2: inventories unchanged after insufficientSpace failure");

    // Slot-for-slot swap when B's bag is full (B gives 1 full stack, freeing 1 slot for A's 1 stack) MUST succeed!
    check(host.world.trades().start_session(cA, "BoundB") == world::TradeError::none, "P21E2: start slot-for-slot trade");
    check(host.world.trades().update_items(cA, {{instGood, 5}}) == world::TradeError::none, "P21E2: A offers 1 stack");
    check(host.world.trades().update_items(cB, {{fullBagB[0].instanceId, 1}}) == world::TradeError::none,
          "P21E2: B offers 1 full stack from full bag");
    check(host.world.trades().lock_offer(cA) == world::TradeError::none && host.world.trades().lock_offer(cB) == world::TradeError::none,
          "P21E2: both lock");
    check(host.world.trades().confirm(cA).error == world::TradeError::none, "P21E2: A confirms");
    const auto okSwap = host.world.trades().confirm(cB);
    check(okSwap.error == world::TradeError::none && okSwap.completed,
          "P21E2: slot-for-slot swap succeeds when outgoing full stack frees a bag slot");
}

void p21e_cancel_and_disconnect_unchanged(const Options&) {
    service::RepServerOptions options;
    options.serverVersion = "test-version";
    ServerHost host(options);

    TradeTestSink sA, sB;
    const std::string cA = enter_trader(host, 421, "201", "CancelA", sA);
    const std::string cB = enter_trader(host, 422, "202", "CancelB", sB);
    const std::string instA = "00000000000000000000000000000021";
    check(host.store.write_items(cA, {}, {make_bag_item(instA, 0, "OreT1", 10)}, 1000), "P21E3: seed A");
    check(host.store.write_items(cB, {}, {}, 1000), "P21E3: seed B");
    host.world.inventory().load(*host.world.find_character(cA));
    host.world.inventory().load(*host.world.find_character(cB));

    // Cancel after lock + one confirm
    check(host.world.trades().start_session(cA, "CancelB") == world::TradeError::none, "P21E3: start trade 1");
    check(host.world.trades().update_items(cA, {{instA, 10}}) == world::TradeError::none, "P21E3: A offers item");
    check(host.world.trades().update_coin(cB, 500) == world::TradeError::none, "P21E3: B offers coin");
    check(host.world.trades().lock_offer(cA) == world::TradeError::none && host.world.trades().lock_offer(cB) == world::TradeError::none,
          "P21E3: both lock");
    check(host.world.trades().confirm(cA).error == world::TradeError::none, "P21E3: A confirms");
    check(host.world.trades().cancel(cB, 2U), "P21E3: B cancels before confirming");
    check(!host.world.trades().in_trade(cA) && !host.world.trades().in_trade(cB)
              && count_item_qty(host.store, cA, "OreT1") == 10 && count_item_qty(host.store, cB, "OreT1") == 0
              && host.store.currency(cA, state::kCurrencyCoin) == 1000 && host.store.currency(cB, state::kCurrencyCoin) == 1000,
          "P21E3: cancel leaves both inventories & wallets unchanged");

    // Disconnect mid-trade
    check(host.world.trades().start_session(cA, "CancelB") == world::TradeError::none, "P21E3: start trade 2");
    check(host.world.trades().update_items(cA, {{instA, 5}}) == world::TradeError::none, "P21E3: A offers item");
    check(host.world.trades().lock_offer(cA) == world::TradeError::none && host.world.trades().lock_offer(cB) == world::TradeError::none,
          "P21E3: both lock");
    check(host.world.trades().confirm(cA).error == world::TradeError::none, "P21E3: A confirms");
    check(host.world.leave(422), "P21E3: B disconnects mid-trade");
    check(!host.world.trades().in_trade(cA) && !host.world.trades().in_trade(cB)
              && count_item_qty(host.store, cA, "OreT1") == 10 && count_item_qty(host.store, cB, "OreT1") == 0,
          "P21E3: disconnect cancels trade and leaves inventories unchanged");
}

void p21e_duplication_and_race_guards(const Options&) {
    service::RepServerOptions options;
    options.serverVersion = "test-version";
    ServerHost host(options);

    TradeTestSink sA, sB;
    const std::string cA = enter_trader(host, 431, "301", "RaceA", sA);
    const std::string cB = enter_trader(host, 432, "302", "RaceB", sB);
    const std::string instA = "00000000000000000000000000000031";
    const std::string instB = "00000000000000000000000000000032";
    check(host.store.write_items(cA, {}, {make_bag_item(instA, 0, "OreT1", 10)}, 1000), "P21E4: seed A");
    check(host.store.write_items(cB, {}, {make_bag_item(instB, 0, "TimberT1", 10)}, 1000), "P21E4: seed B");
    host.world.inventory().load(*host.world.find_character(cA));
    host.world.inventory().load(*host.world.find_character(cB));

    // 1. Duplicate instanceId in same offer rejected
    check(host.world.trades().start_session(cA, "RaceB") == world::TradeError::none, "P21E4: start trade 1");
    check(host.world.trades().update_items(cA, {{instA, 5}, {instA, 5}}) == world::TradeError::duplicateItem,
          "P21E4: duplicate instanceId in same offer rejected");

    // 2. Bait-and-switch protection: unlocking after partner confirms resets both confirmations
    check(host.world.trades().update_items(cA, {{instA, 5}}) == world::TradeError::none, "P21E4: A offers 5 OreT1");
    check(host.world.trades().update_coin(cB, 500) == world::TradeError::none, "P21E4: B offers 500 coin");
    check(host.world.trades().lock_offer(cA) == world::TradeError::none && host.world.trades().lock_offer(cB) == world::TradeError::none,
          "P21E4: both lock");
    check(host.world.trades().confirm(cB).error == world::TradeError::none, "P21E4: B confirms");
    check(host.world.trades().cancel_lock(cA) == world::TradeError::none, "P21E4: A unlocks after B confirmed");
    const auto sess = host.world.trades().session_of(cA);
    check(sess.has_value() && !sess->a.confirmed && !sess->b.confirmed,
          "P21E4: unlocking resets BOTH confirmations (no bait-and-switch)");

    // 3. Race condition: item removed from A's bag between lock and commit -> atomic rollback, B's coin/items untouched!
    check(host.world.trades().lock_offer(cA) == world::TradeError::none, "P21E4: A re-locks");
    check(host.world.trades().confirm(cA).error == world::TradeError::none, "P21E4: A confirms");
    // Simulate A dropping/consuming the item out-of-band before B's confirm arrives
    check(host.store.write_items(cA, {instA}, {}, std::nullopt), "P21E4: simulate out-of-band removal of A's offered item");
    const auto raceRes = host.world.trades().confirm(cB);
    check(raceRes.error == world::TradeError::invalidItem && !raceRes.completed,
          "P21E4: commit re-validates ownership and rejects missing item atomically");
    check(count_item_qty(host.store, cB, "OreT1") == 0 && host.store.currency(cB, state::kCurrencyCoin) == 1000
              && host.store.currency(cA, state::kCurrencyCoin) == 1000,
          "P21E4: zero duplication and B's coin untouched after commit race failure");

    // 4. Stale double-confirm cannot run twice
    check(host.world.trades().confirm(cB).error == world::TradeError::noSession,
          "P21E4: stale double-confirm rejected with noSession");

    // 5. Out-of-range race between lock and commit
    check(host.store.write_items(cA, {}, {make_bag_item(instA, 0, "OreT1", 10)}, 1000), "P21E4: restore A item");
    host.world.inventory().load(*host.world.find_character(cA));
    check(host.world.trades().start_session(cA, "RaceB") == world::TradeError::none, "P21E4: start trade 2");
    check(host.world.trades().update_items(cA, {{instA, 10}}) == world::TradeError::none, "P21E4: A offers item");
    check(host.world.trades().lock_offer(cA) == world::TradeError::none && host.world.trades().lock_offer(cB) == world::TradeError::none,
          "P21E4: both lock");
    check(host.world.trades().confirm(cA).error == world::TradeError::none, "P21E4: A confirms");
    host.world.find_character(cB)->position.x += 50.0F; // B walks 50m away
    const auto rangeRace = host.world.trades().confirm(cB);
    check(rangeRace.error == world::TradeError::outOfRange && !rangeRace.completed
              && count_item_qty(host.store, cA, "OreT1") == 10 && count_item_qty(host.store, cB, "OreT1") == 0,
          "P21E4: moving out of range before final confirm aborts commit cleanly");
}

void p21e_wire_codecs(const Options&) {
    // 122 UpdateOfferedCoin
    hub::Writer wCoin;
    wCoin.u64(0x1111ULL);
    wCoin.u64(0x2222ULL);
    wCoin.u64(12345ULL);
    const auto coinReq = rep::read_trade_update_coin_request(wCoin.data());
    check(coinReq.has_value() && coinReq->target == 0x1111ULL && coinReq->entity == 0x2222ULL && coinReq->coin == 12345ULL,
          "P21E5: 122 UpdateOfferedCoin parses coin u64");

    // 1437 UpdateOfferedItems
    hub::Writer wItems;
    wItems.u64(0x1111ULL);
    wItems.u64(0x2222ULL);
    wItems.size(1U);
    std::array<std::uint8_t, 16> uuid{};
    uuid[15] = 0x5A;
    wItems.raw(uuid);
    wItems.u64(7ULL);
    const auto itemsReq = rep::read_trade_update_items_request(wItems.data());
    check(itemsReq.has_value() && itemsReq->items.size() == 1U
              && itemsReq->items[0].instanceIdHex == "0000000000000000000000000000005a"
              && itemsReq->items[0].quantity == 7ULL,
          "P21E5: 1437 UpdateOfferedItems parses 16-byte instanceId + u64 quantity");
}


struct RecordingTradeSink final : world::SessionSink {
    struct FailEvent {
        std::uint32_t activityCrc{0};
        std::uint32_t reason{0};
    };
    std::vector<FailEvent> inviteFailed;
    std::vector<std::string> startedWith;
    std::size_t otherConfirmedCount{0};
    std::vector<std::uint32_t> endedReasons;
    void generic_invite_failed(std::uint32_t activityCrc, std::uint32_t reason) override {
        inviteFailed.push_back({activityCrc, reason});
    }
    void trade_session_started(const std::string& partnerCharacterId) override {
        startedWith.push_back(partnerCharacterId);
    }
    void trade_other_confirmed() override {
        ++otherConfirmedCount;
    }
    void trade_session_ended(std::uint32_t reason) override {
        endedReasons.push_back(reason);
    }
    void character_lost(world::LostCause) override {}
};

void p21e_client_wiring_generic_invite_and_trade_states(const Options&) {
    // 1. Verify 3404 / 3406 / 2454 / 2652 / 3506 wire codecs against client-22469132 formats.
    {
        hub::Writer w;
        w.u64(0x1111ULL);
        w.u64(0x2222ULL);
        w.u32(0xCAFEBABEU);
        w.u8(2U);
        const std::string targetUuid = "00112233-4455-6677-8899-aabbccddeeff";
        w.size(static_cast<std::uint32_t>(targetUuid.size()));
        for (char c : targetUuid) {
            w.u8(static_cast<std::uint8_t>(c));
        }
        const auto req = rep::read_generic_invite_send_request(w.data());
        check(req.has_value() && req->target == 0x1111ULL && req->entity == 0x2222ULL && req->activityCrc == 0xCAFEBABEU
                  && req->forwardType == 2U && req->targetCharacterId == targetUuid,
              "P21E6: 3404 RequestSendNewInvite codec round-trips");
    }
    {
        hub::Writer w;
        w.u64(0x1111ULL);
        w.u64(0x2222ULL);
        w.u8(1U);
        const auto req = rep::read_generic_invite_reply_request(w.data());
        check(req.has_value() && req->target == 0x1111ULL && req->entity == 0x2222ULL && req->accept,
              "P21E6: 3406 RequestReplyToInvite codec round-trips");
    }
    {
        const auto failBytes = rep::write_generic_invite_failed(0x1111ULL, 0x2222ULL, 0xCAFEBABEU, 3U);
        check(failBytes.size() == 24U, "P21E6: 2454 OnInviteFailed is 16B header + 2*u32 = 24B");
    }
    {
        const auto startedBytes = rep::write_trade_session_started(0x1111ULL, 0x2222ULL, "00112233-4455-6677-8899-aabbccddeeff");
        check(startedBytes.size() == 33U && startedBytes[16] == 0x05U && startedBytes[17] == 0x00U && startedBytes[32] == 0xFFU,
              "P21E6: 2652 OnTradeSessionStarted is 16B header + u8(0x05) + 16B partner UUID = 33B");
    }
    {
        const auto confirmedBytes = rep::write_trade_other_confirmed(0x1111ULL, 0x2222ULL);
        check(confirmedBytes.size() == 16U, "P21E6: 3506 OnOtherPlayerConfirmed is 16B header only");
    }

    // 2. End-to-end generic invite -> 3408 -> accept -> start_session -> 2652 -> 4251 -> 3506 -> 2179.
    ServerHost host;
    RecordingTradeSink sinkA;
    RecordingTradeSink sinkB;
    const std::string cA = enter_trader(host, 1, "cA", "AliceTrade", sinkA);
    const std::string cB = enter_trader(host, 2, "cB", "BobTrade", sinkB);
    world::Entity* eA = host.world.find_online_character_by_id_or_name(cA);
    world::Entity* eB = host.world.find_online_character_by_id_or_name(cB);
    check(eA != nullptr && eB != nullptr, "P21E6: both players online");
    if (eA == nullptr || eB == nullptr) {
        return;
    }

    // Give Alice coin + an item.
    const std::string instA = hex16(world::make_instance_id());
    state::ItemRow sword = make_bag_item(instA, 0U, "1hSwordT1", 1U);
    check(host.world.store().write_items(cA, {}, {sword}, 1000ULL), "P21E6: seed Alice item & coin");
    host.world.inventory().load(*eA);
    eA->wallet.coin = 1000ULL;

    // Initial 3408 & 4251 states encode for owner and are empty for observer.
    const hub::Bytes invEmpty = rep::encode_generic_invite_state(*eA, rep::View::owner, host.world.clock());
    const hub::Bytes invObs = rep::encode_generic_invite_state(*eA, rep::View::observer, host.world.clock());
    const hub::Bytes trEmpty = rep::encode_p2p_trade_state(*eA, rep::View::owner, host.world.clock());
    const hub::Bytes trObs = rep::encode_p2p_trade_state(*eA, rep::View::observer, host.world.clock());
    check(!invEmpty.empty() && invObs.empty(), "P21E6: 3408 state is owner-only");
    check(!trEmpty.empty() && trObs.empty(), "P21E6: 4251 state is owner-only");

    // 3404 create invite -> populates 3408 on both players.
    check(host.world.trades().create_generic_invite(cA, 0x12345678U, 1U, cB) == world::TradeError::none,
          "P21E6: create_generic_invite succeeds");
    check(eA->genericInvite.participants.size() == 2U && eB->genericInvite.participants.size() == 2U,
          "P21E6: 3408 snapshot lists both participants on both players");
    const hub::Bytes invActive = rep::encode_generic_invite_state(*eB, rep::View::owner, host.world.clock());
    check(invActive.size() > invEmpty.size(), "P21E6: active 3408 payload grows with participants");

    // 3406 decline -> clears 3408 and fires 2454 OnInviteFailed to inviter.
    check(host.world.trades().reply_generic_invite(cB, false) == world::TradeError::none,
          "P21E6: declining generic invite succeeds");
    check(eA->genericInvite.participants.empty() && eB->genericInvite.participants.empty(),
          "P21E6: decline clears 3408 snapshot on both players");
    check(sinkA.inviteFailed.size() == 1U && sinkA.inviteFailed[0].activityCrc == 0x12345678U,
          "P21E6: decline delivers 2454 OnInviteFailed to inviter");

    // 3404 + 3406 accept -> starts trade session and delivers 2652 OnTradeSessionStarted to BOTH players.
    check(host.world.trades().create_generic_invite(cA, 0x12345678U, 1U, cB) == world::TradeError::none,
          "P21E6: second generic invite succeeds");
    check(host.world.trades().reply_generic_invite(cB, true) == world::TradeError::none,
          "P21E6: accepting generic invite starts trade session");
    check(sinkA.startedWith.size() == 1U && sinkA.startedWith[0] == cB
              && sinkB.startedWith.size() == 1U && sinkB.startedWith[0] == cA,
          "P21E6: 2652 OnTradeSessionStarted delivered to BOTH players with partner UUID");

    // Offer coin + item -> 4251 updates on both sides.
    check(host.world.trades().update_coin(cA, 250ULL) == world::TradeError::none, "P21E6: Alice offers 250 coin");
    check(host.world.trades().update_items(cA, {{instA, 1U}}) == world::TradeError::none, "P21E6: Alice offers sword");
    check(eA->p2pTrade.ownOfferedCoin == 250ULL && eA->p2pTrade.ownOfferedItems.size() == 1U
              && eB->p2pTrade.otherOfferedCoin == 250ULL && eB->p2pTrade.otherOfferedItems.size() == 1U,
          "P21E6: 4251 snapshot mirrors Alice offer to own/other on both players");
    const hub::Bytes trOffered = rep::encode_p2p_trade_state(*eB, rep::View::owner, host.world.clock());
    check(trOffered.size() > trEmpty.size(), "P21E6: 4251 payload grows with offered item");

    // Lock both -> 4251 lock flags update.
    check(host.world.trades().lock_offer(cA) == world::TradeError::none, "P21E6: Alice locks offer");
    check(host.world.trades().lock_offer(cB) == world::TradeError::none, "P21E6: Bob locks offer");
    check(eA->p2pTrade.ownOfferIsLockedIn && eA->p2pTrade.otherOfferIsLockedIn
              && eB->p2pTrade.ownOfferIsLockedIn && eB->p2pTrade.otherOfferIsLockedIn,
          "P21E6: 4251 lock flags true on both players");

    // First confirm -> 3506 OnOtherPlayerConfirmed to partner ONLY.
    const auto c1 = host.world.trades().confirm(cA);
    check(c1.error == world::TradeError::none && !c1.completed, "P21E6: first confirm awaits partner");
    check(sinkB.otherConfirmedCount == 1U && sinkA.otherConfirmedCount == 0U,
          "P21E6: 3506 OnOtherPlayerConfirmed sent to partner only");

    // Second confirm -> atomic swap + 2179 OnTradeSessionEnded to BOTH + 4251 cleared.
    const auto c2 = host.world.trades().confirm(cB);
    check(c2.error == world::TradeError::none && c2.completed, "P21E6: second confirm completes trade");
    check(sinkA.endedReasons.size() == 1U && sinkA.endedReasons[0] == 0U
              && sinkB.endedReasons.size() == 1U && sinkB.endedReasons[0] == 0U,
          "P21E6: 2179 OnTradeSessionEnded(0) sent to BOTH players on commit");
    check(eA->p2pTrade.ownOfferedItems.empty() && eA->p2pTrade.ownOfferedCoin == 0ULL
              && eB->p2pTrade.otherOfferedItems.empty() && eB->p2pTrade.otherOfferedCoin == 0ULL,
          "P21E6: 4251 state cleared on both players after commit");

    // Cancel sends 2179 to BOTH players.
    check(host.world.trades().start_session(cA, cB) == world::TradeError::none, "P21E6: start second session for cancel test");
    check(host.world.trades().cancel(cA, 4U), "P21E6: Alice cancels second session");
    check(sinkA.endedReasons.size() == 2U && sinkA.endedReasons[1] == 4U
              && sinkB.endedReasons.size() == 2U && sinkB.endedReasons[1] == 4U,
          "P21E6: 2179 OnTradeSessionEnded(4) sent to BOTH players on cancel");

    // Disconnect sends 2179 to partner.
    check(host.world.trades().start_session(cA, cB) == world::TradeError::none, "P21E6: start third session for disconnect test");
    host.world.leave(1);
    check(sinkB.endedReasons.size() == 3U && sinkB.endedReasons[2] == 1U,
          "P21E6: 2179 OnTradeSessionEnded(1) sent to partner on disconnect");
}

} // namespace

std::vector<Case> phase21e_trade_cases() {
    return {
        {"P21E1", "Phase 21E: LAN P2P trade happy path (items, partial stack split, coin, atomic DB swap, range & blocks)",
         p21e_happy_path_items_split_and_coin},
        {"P21E2", "Phase 21E: bound/locked item rejection, coin validation, full-bag rejection, and slot-for-slot swap",
         p21e_bound_coin_and_space_validation},
        {"P21E3", "Phase 21E: cancel and disconnect at any stage leave both inventories and wallets unchanged",
         p21e_cancel_and_disconnect_unchanged},
        {"P21E4", "Phase 21E: duplication & race guards (duplicate instanceId, bait-and-switch unlock, commit-time missing item & range race)",
         p21e_duplication_and_race_guards},
        {"P21E5", "Phase 21E: 122 UpdateOfferedCoin and 1437 UpdateOfferedItems wire codecs",
         p21e_wire_codecs},
        {"P21E6", "Phase 21E: Generic invites (3404/3406/2454/3408) & P2P trade client wiring (2652/4251/3506/2179)",
         p21e_client_wiring_generic_invite_and_trade_states},
    };
}

} // namespace soulwarden::backend::tests

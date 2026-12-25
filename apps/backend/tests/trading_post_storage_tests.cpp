// Phase 4A: Solo Trading Post & Global Cross-Town Storage Shed unit tests.
// Covers synthetic market & BUY FROM THIS ORDER, PLACE SELL ORDER (1/3/7/14/28d,
// listing fee, cancel refund, soloMarketAutoBuyback), SoloTuning economy fields,
// and Global Cross-Town Storage Shed (deposit, withdraw, weight limits + Phase 3C
// housing storage chest bonus, cross-town transfer, sorting, schema v24 persistence).

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "gamedata/appearance_tables.h"
#include "gamedata/housing_data.h"
#include "gamedata/item_catalog.h"
#include "state/store.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/test_players.h"
#include "world/housing.h"
#include "world/inventory.h"
#include "world/solo_tuning.h"
#include "world/storage_shed.h"
#include "world/trading_post.h"
#include "world/world.h"

namespace soulwarden::backend::tests {
namespace {

using nlohmann::json;

constexpr const char* kTpsCharA = "4a000001-0000-4000-8000-000000000001";
constexpr const char* kTpsSteamA = "76561198000004001";

gamedata::ItemDefinition make_item_def(const char* id, const char* type, std::uint32_t weightTenths, std::uint32_t maxStack = 1000,
                                       std::uint32_t minGs = 0, std::uint32_t maxGs = 0) {
    gamedata::ItemDefinition def;
    def.id = id;
    def.nameKey = std::string("@") + id + "_MasterName";
    def.type = type;
    def.itemClass = type;
    def.tier = 2;
    def.weight = weightTenths;
    def.maxStack = maxStack;
    def.minGearScore = minGs;
    def.maxGearScore = maxGs;
    return def;
}

std::string sample_housing_with_chest_json() {
    json doc = {
        {"format", 1},
        {"houseTypes",
         json::array({
             {{"id", "HouseTypeTier1"},
              {"tier", 1},
              {"costCents", 500000},
              {"upkeepCents", 5000},
              {"recallCooldownMinutes", 240},
              {"requiredStanding", 1},
              {"maxItems", 100},
              {"maxTrophies", 5},
              {"maxStorageChests", 2},
              {"localizationTag", "@house_type_tier_1"}},
         })},
        {"items",
         json::array({
             {{"id", "House_Storage_Chest_T1"},
              {"crc", 0x30000001U},
              {"tier", 1},
              {"category", "Misc"},
              {"isTrophy", false},
              {"trophyGroup", ""},
              {"statusEffectId", ""},
              {"isStorage", true},
              {"storageBonus", 4000},
              {"isMtx", false}},
         })},
    };
    return doc.dump();
}

struct TpsTestClock final : world::WorldClock {
    time_point current{std::chrono::seconds(2000)};
    std::int64_t wallBase{1798000000000000000LL};
    [[nodiscard]] time_point now() const override { return current; }
    [[nodiscard]] std::int64_t wall_offset_ns() const override { return wallBase; }
};

struct TpsNoopSink final : world::SessionSink {
    void character_lost(world::LostCause) override {}
};

struct TpsFixture {
    std::filesystem::path dbPath;
    std::filesystem::path housingPath;
    state::Store store;
    gamedata::ItemCatalog catalog;
    gamedata::AppearanceTables appearance;
    gamedata::HousingData housingData;
    TpsTestClock clock;
    TpsNoopSink sink;
    world::SessionId nextSession{1};
    std::string persona;
    std::unique_ptr<world::World> world;

    explicit TpsFixture(const std::filesystem::path& workDir, const std::string& tag) {
        dbPath = workDir / ("tps-" + tag + ".sqlite3");
        housingPath = workDir / ("tps-housing-" + tag + ".json");
        std::filesystem::remove(dbPath);
        std::ofstream out(housingPath);
        out << sample_housing_with_chest_json();
        out.close();

        check(housingData.load(housingPath.string()), "sample housing json with storage chest loads");
        check(store.open(dbPath.string()), "tps fixture sqlite store opens at schema v24");

        std::vector<gamedata::ItemDefinition> items;
        items.push_back(make_item_def("IngotT2", "Resource", 2, 10000));
        items.push_back(make_item_def("IngotT3", "Resource", 3, 10000));
        items.push_back(make_item_def("TimberT2", "Resource", 2, 10000));
        items.push_back(make_item_def("PotionHealthT5", "Consumable", 1, 100));
        items.push_back(make_item_def("HeavyCrate", "Resource", 6000, 10)); // 600.0 lbs each
        items.push_back(make_item_def("TestSwordLow", "Weapon", 50, 1, 400, 600));
        items.push_back(make_item_def("TestSwordHigh", "Weapon", 50, 1, 600, 725));
        items.push_back(make_item_def("House_Storage_Chest_T1", "HousingItem", 10, 10));
        catalog.set(std::move(items));

        world::WorldOptions opts;
        opts.itemCatalog = &catalog;
        opts.housingData = &housingData;
        world = std::make_unique<world::World>(clock, store, appearance, opts);
    }

    world::Entity& enter_player(std::uint64_t coinCents = 1000000ULL) {
        (void)add_player(store, kTpsSteamA, "TraderA", kTpsCharA, "TraderA",
                         state::WorldPosition{7800.0F, 4100.0F, 120.0F});
        persona = store.find_character(kTpsCharA)->personaId;
        check(store.set_currency(kTpsCharA, state::kCurrencyCoin, coinCents), "seed player coin");
        const world::EnterResult entered = world->enter(nextSession++, sink, kTpsCharA, persona);
        check(entered.entity != nullptr, "character enters world");
        return *entered.entity;
    }
};

// TPS1: Synthetic market seeding & BUY FROM THIS ORDER (tax calc, coin deduction, item grant, insufficient coin).
void test_synthetic_market_and_buy(const Options& options) {
    TpsFixture fx(options.workDirectory, "tps1");
    fx.enter_player(50000ULL); // 500.00 coin

    const auto orders = fx.world->trading_post().browse_orders("IngotT2");
    check(!orders.empty(), "synthetic market seeds IngotT2 order");
    const state::TradingPostOrderRow ironOrder = orders[0];
    check(ironOrder.isSynthetic && ironOrder.unitPriceCents == 352 && ironOrder.quantity == 500,
          "synthetic Iron Ingot order has 3.52 coin unit price and 500 stock");

    // Buy 10 Iron Ingots at 5% vanilla tax: subtotal = 3520, tax = 176, total = 3696.
    const auto bought = fx.world->trading_post().buy_order(kTpsCharA, ironOrder.orderId, 10);
    check(bought.ok(), "buying 10 Iron Ingots succeeds");
    check(bought.subtotalCents == 3520 && bought.tradingTaxCents == 176 && bought.totalCostCents == 3696,
          "5% vanilla trading tax and total cost calculated accurately");
    check(bought.newBalanceCents == 50000ULL - 3696ULL, "buyer coin deducted atomically");

    const auto afterOrder = fx.store.find_trading_order(ironOrder.orderId);
    check(afterOrder && afterOrder->quantity == 490 && afterOrder->status == "open",
          "order quantity decremented from 500 to 490");

    const auto holdings = fx.world->inventory().holdings(kTpsCharA);
    check(holdings && holdings->bag.slots[0].item && holdings->bag.slots[0].item->itemId == "IngotT2"
              && holdings->bag.slots[0].item->quantity == 10,
          "purchased Iron Ingots granted to player bag");

    // Insufficient coin rejection: try buying 400 more (cost > 140,000 cents > remaining balance).
    const auto tooPoor = fx.world->trading_post().buy_order(kTpsCharA, ironOrder.orderId, 400);
    check(!tooPoor.ok() && tooPoor.error == world::MarketError::notEnoughCoin,
          "purchase exceeding player coin rejected with notEnoughCoin");
}

// TPS2: PLACE SELL ORDER (1/3/7/14/28d, listing fee, cancel refund, and soloMarketAutoBuyback payout).
void test_sell_order_cancel_and_buyback(const Options& options) {
    TpsFixture fx(options.workDirectory, "tps2");
    fx.enter_player(100000ULL); // 1,000.00 coin

    check(fx.world->inventory().give(kTpsCharA, "IngotT2", 50).ok(), "give 50 Iron Ingots to bag slot 0");

    // Invalid duration (5 days) rejected.
    const auto badDur = fx.world->trading_post().place_sell_order(kTpsCharA, 0, 10, 400, 5, 12);
    check(!badDur.ok() && badDur.error == world::MarketError::badDuration, "invalid 5-day duration rejected");

    // Valid durations 1, 3, 7, 14, 28 accepted; list 20 @ 400 cents (gross 8000, 3% listing fee = 240) for 14 days.
    check(world::is_valid_listing_duration(1) && world::is_valid_listing_duration(3) && world::is_valid_listing_duration(7)
              && world::is_valid_listing_duration(14) && world::is_valid_listing_duration(28),
          "all 5 Monarch's Bluffs listing durations valid");
    const auto listed = fx.world->trading_post().place_sell_order(kTpsCharA, 0, 20, 400, 14, 12);
    check(listed.ok(), "place sell order for 20 Iron Ingots succeeds");
    check(listed.listingFeeCents == 240 && listed.transactionChargePerUnitCents == 20 && listed.earningPerUnitCents == 380,
          "vanilla 3% listing fee and 5% transaction charge per unit computed");
    check(listed.newBalanceCents == 100000ULL - 240ULL, "listing fee deducted from coin");

    const auto mineOpen = fx.world->trading_post().my_orders(kTpsCharA, "open");
    check(mineOpen.size() == 1 && mineOpen[0].orderId == listed.order.orderId, "order appears in MY ORDERS");

    // Cancel order -> returns 20 Iron Ingots to bag.
    const auto canceled = fx.world->trading_post().cancel_order(kTpsCharA, listed.order.orderId);
    check(canceled.ok() && canceled.returnedQuantity == 20 && !canceled.returnedToStorage,
          "canceling sell order refunds 20 items to bag");
    const auto afterCancelHoldings = fx.world->inventory().holdings(kTpsCharA);
    check(afterCancelHoldings && afterCancelHoldings->bag.slots[0].item && afterCancelHoldings->bag.slots[0].item->quantity == 50,
          "bag restored to 50 Iron Ingots after cancel");

    // Switch to solo-balanced (2% tax, 1% listing fee, soloMarketAutoBuyback = true) and list 10 @ 350 cents.
    check(fx.world->set_solo_tuning(world::solo_tuning_preset("solo-balanced")), "set solo-balanced tuning");
    const std::uint64_t coinBefore = fx.world->inventory().holdings(kTpsCharA)->wallet.coin;
    const auto listed2 = fx.world->trading_post().place_sell_order(kTpsCharA, 0, 10, 350, 7, 12);
    check(listed2.ok() && listed2.listingFeeCents == 35, "solo-balanced 1% listing fee (35 cents on 3500 gross)");

    const auto buyback = fx.world->trading_post().process_auto_buyback(kTpsCharA);
    // Gross 3500, 2% tax = 70, payout = 3430.
    check(buyback.fulfilledOrders == 1 && buyback.totalPayoutCents == 3430,
          "soloMarketAutoBuyback fulfills player sell order with 2% tax payout");
    const std::uint64_t coinAfter = fx.world->inventory().holdings(kTpsCharA)->wallet.coin;
    check(coinAfter == coinBefore - 35ULL + 3430ULL, "player wallet credited with auto-buyback earnings");
}

// TPS3: SoloTuning economy fields preset defaults, clamping, JSON round-trip & legacy compatibility.
void test_solo_tuning_economy_settings(const Options& options) {
    const auto vanilla = world::solo_tuning_preset("vanilla");
    const auto balanced = world::solo_tuning_preset("solo-balanced");
    const auto relaxed = world::solo_tuning_preset("solo-relaxed");
    check(std::fabs(vanilla.tradingPostTaxRate - 0.05F) < 0.0001F
              && std::fabs(vanilla.tradingPostListingFeeRate - 0.03F) < 0.0001F && !vanilla.soloMarketAutoBuyback,
          "vanilla economy defaults: 5% tax, 3% listing fee, auto-buyback off");
    check(std::fabs(balanced.tradingPostTaxRate - 0.02F) < 0.0001F
              && std::fabs(balanced.tradingPostListingFeeRate - 0.01F) < 0.0001F && balanced.soloMarketAutoBuyback,
          "solo-balanced economy defaults: 2% tax, 1% listing fee, auto-buyback on");
    check(std::fabs(relaxed.tradingPostTaxRate - 0.0F) < 0.0001F
              && std::fabs(relaxed.tradingPostListingFeeRate - 0.0F) < 0.0001F && relaxed.soloMarketAutoBuyback,
          "solo-relaxed economy defaults: 0% tax, 0% listing fee, auto-buyback on");

    // Clamping & persistence.
    world::SoloTuning custom = vanilla;
    std::string err;
    check(world::apply_solo_tuning_patch(
              json{{"tradingPostTaxRate", 0.99}, {"tradingPostListingFeeRate", -0.5}, {"soloMarketAutoBuyback", true}},
              custom, err),
          "patch economy fields succeeds");
    check(std::fabs(custom.tradingPostTaxRate - 0.25F) < 0.0001F && std::fabs(custom.tradingPostListingFeeRate - 0.0F) < 0.0001F
              && custom.soloMarketAutoBuyback && custom.preset == "custom",
          "economy fee rates clamp to [0.0, 0.25] and set preset=custom");

    const auto path = options.workDirectory / "tps3-solo-tuning.json";
    check(world::save_solo_tuning(path, custom, err), "save solo-tuning.json with economy fields");
    world::SoloTuning loaded;
    check(world::load_solo_tuning(path, loaded, err), "reload solo-tuning.json");
    check(std::fabs(loaded.tradingPostTaxRate - 0.25F) < 0.0001F && loaded.soloMarketAutoBuyback,
          "economy fields round-trip cleanly through solo-tuning.json");

    // Backward-compatibility: legacy JSON without Phase 4A fields loads cleanly with vanilla economy defaults.
    const auto legacyPath = options.workDirectory / "tps3-legacy-tuning.json";
    {
        std::ofstream out(legacyPath);
        out << json{{"preset", "vanilla"}, {"characterXpMultiplier", 1.0}}.dump();
    }
    world::SoloTuning legacyLoaded;
    check(world::load_solo_tuning(legacyPath, legacyLoaded, err), "legacy solo-tuning.json loads without error");
    check(std::fabs(legacyLoaded.tradingPostTaxRate - 0.05F) < 0.0001F && !legacyLoaded.soloMarketAutoBuyback,
          "legacy solo-tuning.json preserves vanilla economy defaults");
}

// TPS4: Global Cross-Town Storage Shed deposit, withdraw, housing chest bonus, cross-town transfer, sorting & SQLite reload.
void test_storage_shed_and_cross_town_transfer(const Options& options) {
    std::filesystem::path dbPath;
    std::uint64_t swordLowId = 0;
    {
        TpsFixture fx(options.workDirectory, "tps4");
        dbPath = fx.dbPath;
        world::Entity& player = fx.enter_player(5000000ULL);

        check(world::StorageShed::settlements().size() == 16, "all 16 Aeternum settlements registered");
        check(world::StorageShed::find_settlement_by_name("Monarch's Bluffs")->id == 12, "Monarch's Bluffs resolves to territory 12");

        // Give 2 HeavyCrates (600.0 lbs each = 1200.0 lbs total > 1000.0 lbs base capacity).
        check(fx.world->inventory().give(kTpsCharA, "HeavyCrate", 2).ok(), "give 2 HeavyCrates (1200.0 lbs total)");
        // Depositing 1 crate (600.0 lbs) into Monarch's Bluffs (12) succeeds.
        const auto dep1 = fx.world->storage_shed().deposit(kTpsCharA, 12, 0, 1);
        check(dep1.ok() && dep1.currentWeightTenths == 6000 && dep1.maxWeightTenths == 10000,
              "first 600.0 lb crate fits in 1000.0 lb base Monarch's Bluffs shed");
        // Depositing 2nd crate (total 1200.0 lbs > 1000.0 lbs) fails!
        const auto dep2Fail = fx.world->storage_shed().deposit(kTpsCharA, 12, 0, 1);
        check(!dep2Fail.ok() && dep2Fail.error == world::StorageError::weightLimitExceeded,
              "second 600.0 lb crate rejected when exceeding 1000.0 lb base shed limit");

        // Buy a Tier 1 house in Monarch's Bluffs (territory 12) and place House_Storage_Chest_T1 (+400.0 lbs -> 1400.0 lbs).
        const auto houseRes = fx.world->housing().buy_house(
            player, "plot_mb_01", 12, "Monarch's Bluffs", 1, state::WorldPosition{7800.0F, 4100.0F, 120.0F});
        check(houseRes.ok(), "buy Tier 1 house in Monarch's Bluffs");
        check(fx.world->inventory().give(kTpsCharA, "House_Storage_Chest_T1", 1).ok(), "give housing storage chest");
        const auto placeRes = fx.world->housing().place_item(
            player, houseRes.house.houseId, "House_Storage_Chest_T1", 0, 0, 0, 0, 0, 0, 1);
        check(placeRes.ok(), "place House_Storage_Chest_T1 in Monarch's Bluffs house");
        check(fx.world->storage_shed().max_weight_tenths(kTpsCharA, 12) == 14000,
              "Monarch's Bluffs shed capacity increased to 1400.0 lbs (1000 base + 400 chest bonus)");

        // Now 2nd crate fits!
        const auto dep2Ok = fx.world->storage_shed().deposit(kTpsCharA, 12, 0, 1);
        check(dep2Ok.ok() && dep2Ok.currentWeightTenths == 12000,
              "second 600.0 lb crate succeeds after placing housing storage chest");

        // Deposit two weapons with different Gear Scores to test Gear Score sorting & cross-town transfer.
        world::GiveOptions gsLow;
        gsLow.gearScore = 450;
        world::GiveOptions gsHigh;
        gsHigh.gearScore = 700;
        check(fx.world->inventory().give(kTpsCharA, "TestSwordLow", 1, gsLow).ok(), "give GS 450 sword");
        check(fx.world->inventory().give(kTpsCharA, "TestSwordHigh", 1, gsHigh).ok(), "give GS 700 sword");
        const auto depLow = fx.world->storage_shed().deposit(kTpsCharA, 12, 0);
        const auto depHigh = fx.world->storage_shed().deposit(kTpsCharA, 12, 1);
        check(depLow.ok() && depHigh.ok(), "deposit both swords into Monarch's Bluffs shed");
        swordLowId = depLow.item.storageItemId;

        const auto sortedDesc = fx.world->storage_shed().shed_summary(kTpsCharA, 12, "gear_score_desc");
        check(sortedDesc.items.size() == 3 && sortedDesc.items[0].gearScore == 700 && sortedDesc.items[1].gearScore == 450,
              "gear_score_desc sort places GS 700 sword first");

        // Global cross-town transfer: move GS 450 sword from Monarch's Bluffs (12) -> Windsward (6).
        const auto xfer = fx.world->storage_shed().transfer(kTpsCharA, swordLowId, 6);
        check(xfer.ok() && xfer.item.settlementId == 6 && xfer.item.gearScore == 450,
              "cross-town transfer moves GS 450 sword from Monarch's Bluffs to Windsward");

        // Withdraw GS 700 sword back to player bag.
        const auto wd = fx.world->storage_shed().withdraw(kTpsCharA, depHigh.item.storageItemId);
        check(wd.ok(), "withdraw GS 700 sword back to player bag");
        const auto h = fx.world->inventory().holdings(kTpsCharA);
        check(h && h->bag.slots[0].item && h->bag.slots[0].item->itemId == "TestSwordHigh" && h->bag.slots[0].item->gearScore == 700,
              "withdrawn sword retains GS 700 in player bag");
    }

    // Verify SQLite schema v24 persistence across fresh Store reopen.
    state::Store reopened;
    check(reopened.open(dbPath.string()), "reopen schema v24 sqlite database");
    const auto mbRows = reopened.list_storage_items(kTpsCharA, 12);
    const auto wwRows = reopened.list_storage_items(kTpsCharA, 6);
    check(mbRows.size() == 1 && mbRows[0].itemId == "HeavyCrate" && mbRows[0].quantity == 2,
          "Monarch's Bluffs shed persisted 2 HeavyCrates across reopen");
    check(wwRows.size() == 1 && wwRows[0].itemId == "TestSwordLow" && wwRows[0].gearScore == 450,
          "Windsward shed persisted transferred GS 450 sword across reopen");
}

} // namespace

std::vector<Case> trading_post_storage_cases() {
    return {
        {"TPS1", "Phase 4A: synthetic Trading Post catalog and BUY FROM THIS ORDER with tax", test_synthetic_market_and_buy},
        {"TPS2", "Phase 4A: PLACE SELL ORDER (1/3/7/14/28d), cancel refund, and soloMarketAutoBuyback", test_sell_order_cancel_and_buyback},
        {"TPS3", "Phase 4A: SoloTuning economy fields presets, clamping, and JSON compatibility", test_solo_tuning_economy_settings},
        {"TPS4", "Phase 4A: Global Cross-Town Storage Shed, housing chest bonus, transfer, and schema v24 reload", test_storage_shed_and_cross_town_transfer},
    };
}

} // namespace soulwarden::backend::tests


// Phase 3C: Player Housing, Recall to House & Trophy Buffs unit tests.
// Covers housing-data.json loading, house purchase & 3-house cap, upkeep payment,
// Recall to House teleport & cooldown (including Phase 2 freeFastTravelAndRespec),
// decoration placement/move/removal, item cap & 5-trophy-per-house limit + duplicate
// trophy group rejection, live Statuses trophy buff application, SQLite schema v23
// persistence across restart, and build 22469132 wire RPC encode/decode.

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "gamedata/ability_data.h"
#include "gamedata/housing_data.h"
#include "gamedata/appearance_tables.h"
#include "gamedata/item_catalog.h"
#include "gamedata/progression_tables.h"
#include "server/hub/wire.h"
#include "server/rep/housing_messages.h"
#include "state/store.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/test_players.h"
#include "world/housing.h"
#include "world/inventory.h"
#include "world/skills.h"
#include "world/solo_tuning.h"
#include "world/statuses.h"
#include "world/world.h"

namespace soulwarden::backend::tests {
namespace {

using nlohmann::json;

constexpr const char* kHouseCharA = "3c000001-0000-4000-8000-000000000001";
constexpr const char* kHouseSteamA = "76561198000003001";

gamedata::ItemDefinition make_housing_item_def(const char* id) {
    gamedata::ItemDefinition def;
    def.id = id;
    def.nameKey = std::string("@") + id + "_MasterName";
    def.type = "HousingItem";
    def.itemClass = "UI_Furniture";
    def.tier = 3;
    def.maxStack = 10;
    return def;
}

std::string sample_housing_json() {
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
              {"maxItems", 4},
              {"maxTrophies", 5},
              {"maxStorageChests", 1},
              {"localizationTag", "@house_type_tier_1"}},
             {{"id", "HouseTypeTier2"},
              {"tier", 2},
              {"costCents", 1000000},
              {"upkeepCents", 10000},
              {"recallCooldownMinutes", 180},
              {"requiredStanding", 1},
              {"maxItems", 125},
              {"maxTrophies", 5},
              {"maxStorageChests", 2},
              {"localizationTag", "@house_type_tier_2"}},
         })},
        {"items",
         json::array({
             {{"id", "House_Chair_Oak"},
              {"crc", 0x10000001U},
              {"tier", 1},
              {"category", "Chairs"},
              {"isTrophy", false},
              {"trophyGroup", ""},
              {"statusEffectId", ""},
              {"isStorage", false},
              {"storageBonus", 0},
              {"isMtx", false}},
             {{"id", "House_Storage_Chest_T1"},
              {"crc", 0x10000002U},
              {"tier", 1},
              {"category", "Storage"},
              {"isTrophy", false},
              {"trophyGroup", ""},
              {"statusEffectId", ""},
              {"isStorage", true},
              {"storageBonus", 4000},
              {"isMtx", false}},
             {{"id", "Trophy_LootLuck_T1"},
              {"crc", 0x20000001U},
              {"tier", 2},
              {"category", "Trophies"},
              {"isTrophy", true},
              {"trophyGroup", "OtherLootLuckBonus"},
              {"statusEffectId", "HousingLootLuckT1"},
              {"isStorage", false},
              {"storageBonus", 0},
              {"isMtx", false}},
             {{"id", "Trophy_LootLuck_T2"},
              {"crc", 0x20000002U},
              {"tier", 3},
              {"category", "Trophies"},
              {"isTrophy", true},
              {"trophyGroup", "OtherLootLuckBonus"},
              {"statusEffectId", "HousingLootLuckT2"},
              {"isStorage", false},
              {"storageBonus", 0},
              {"isMtx", false}},
             {{"id", "Trophy_Ancients_T1"},
              {"crc", 0x20000003U},
              {"tier", 2},
              {"category", "Trophies"},
              {"isTrophy", true},
              {"trophyGroup", "CombatAncientBonus"},
              {"statusEffectId", "HousingDmgAncientsT1"},
              {"isStorage", false},
              {"storageBonus", 0},
              {"isMtx", false}},
             {{"id", "Trophy_Corrupted_T1"},
              {"crc", 0x20000004U},
              {"tier", 2},
              {"category", "Trophies"},
              {"isTrophy", true},
              {"trophyGroup", "CombatCorruptedBonus"},
              {"statusEffectId", "HousingDmgCorruptedT1"},
              {"isStorage", false},
              {"storageBonus", 0},
              {"isMtx", false}},
             {{"id", "Trophy_AngryEarth_T1"},
              {"crc", 0x20000005U},
              {"tier", 2},
              {"category", "Trophies"},
              {"isTrophy", true},
              {"trophyGroup", "CombatAngryEarthBonus"},
              {"statusEffectId", "HousingDmgAngryEarthT1"},
              {"isStorage", false},
              {"storageBonus", 0},
              {"isMtx", false}},
             {{"id", "Trophy_Lost_T1"},
              {"crc", 0x20000006U},
              {"tier", 2},
              {"category", "Trophies"},
              {"isTrophy", true},
              {"trophyGroup", "CombatLostBonus"},
              {"statusEffectId", "HousingDmgLostT1"},
              {"isStorage", false},
              {"storageBonus", 0},
              {"isMtx", false}},
             {{"id", "Trophy_Beast_T1"},
              {"crc", 0x20000007U},
              {"tier", 2},
              {"category", "Trophies"},
              {"isTrophy", true},
              {"trophyGroup", "CombatBeastBonus"},
              {"statusEffectId", "HousingDmgBeastT1"},
              {"isStorage", false},
              {"storageBonus", 0},
              {"isMtx", false}},
         })},
    };
    return doc.dump();
}

struct HousingTestClock final : world::WorldClock {
    time_point current{std::chrono::seconds(1000)};
    std::int64_t wallBase{1798000000000000000LL};
    [[nodiscard]] time_point now() const override { return current; }
    [[nodiscard]] std::int64_t wall_offset_ns() const override { return wallBase; }
};

struct HousingNoopSink final : world::SessionSink {
    void character_lost(world::LostCause) override {}
};

struct HousingFixture {
    std::filesystem::path dbPath;
    std::filesystem::path dataPath;
    state::Store store;
    gamedata::ItemCatalog catalog;
    gamedata::AppearanceTables appearance;
    gamedata::HousingData housingData;
    gamedata::ProgressionTables progression;
    HousingTestClock clock;
    HousingNoopSink sink;
    world::SessionId nextSession{1};
    std::string persona;
    std::unique_ptr<world::World> world;

    explicit HousingFixture(const std::filesystem::path& workDir, const std::string& tag) {
        dbPath = workDir / ("housing-" + tag + ".sqlite3");
        dataPath = workDir / ("housing-" + tag + ".json");
        std::filesystem::remove(dbPath);
        std::ofstream out(dataPath);
        out << sample_housing_json();
        out.close();

        check(housingData.load(dataPath.string()), "sample housing-data.json loads cleanly");
        // Phase 5E: the recall cooldown reset spends Azoth through the skills system, which needs the progression tables.
        const std::filesystem::path progressionPath =
            std::filesystem::path(std::getenv("HOME") ? std::getenv("HOME") : ".")
            / ".local/share/soulwarden/gamedata/progression-tables.json";
        (void)progression.load(progressionPath.string());
        check(store.open(dbPath.string()), "housing fixture sqlite store opens at schema v23");

        std::vector<gamedata::ItemDefinition> items;
        items.push_back(make_housing_item_def("House_Chair_Oak"));
        items.push_back(make_housing_item_def("House_Storage_Chest_T1"));
        items.push_back(make_housing_item_def("Trophy_LootLuck_T1"));
        items.push_back(make_housing_item_def("Trophy_LootLuck_T2"));
        items.push_back(make_housing_item_def("Trophy_Ancients_T1"));
        items.push_back(make_housing_item_def("Trophy_Corrupted_T1"));
        items.push_back(make_housing_item_def("Trophy_AngryEarth_T1"));
        items.push_back(make_housing_item_def("Trophy_Lost_T1"));
        items.push_back(make_housing_item_def("Trophy_Beast_T1"));

        world::WorldOptions opts;
        opts.itemCatalog = &catalog;
        opts.housingData = &housingData;
        opts.progressionTables = &progression;
        catalog.set(std::move(items));
        world = std::make_unique<world::World>(clock, store, appearance, opts);
    }

    world::Entity& enter_player(std::uint64_t coinCents = 5000000ULL) {
        (void)add_player(store, kHouseSteamA, "Homeowner", kHouseCharA, "Homeowner",
                         state::WorldPosition{7800.0F, 4100.0F, 120.0F});
        persona = store.find_character(kHouseCharA)->personaId;
        check(store.set_currency(kHouseCharA, state::kCurrencyCoin, coinCents), "seed player coin");
        const world::EnterResult entered = world->enter(nextSession++, sink, kHouseCharA, persona);
        check(entered.entity != nullptr, "character enters world");
        return *entered.entity;
    }
};

// H1: Extracted housing-data.json loads cleanly and contains all 5 tiers, 1000+ items, 68 trophies, 14 storage chests.
void test_housing_live_gamedata(const Options&) {
    const std::filesystem::path livePath =
        std::filesystem::path(std::getenv("HOME") ? std::getenv("HOME") : ".")
        / ".local/share/soulwarden/gamedata/housing-data.json";
    if (!std::filesystem::exists(livePath)) {
        return;
    }
    gamedata::HousingData data;
    check(data.load(livePath.string()), "live housing-data.json loads cleanly");
    check(data.types().size() == 5, "housing-data.json has 5 house tiers");
    check(data.items().size() >= 1000, "housing-data.json has >= 1000 housing items");
    check(data.trophy_count() >= 60, "housing-data.json has >= 60 trophies with status effects");
    check(data.storage_count() >= 10, "housing-data.json has >= 10 storage chests");
    const gamedata::HouseTypeRow* t1 = data.find_type(1);
    check(t1 != nullptr && t1->costCents == 500000 && t1->maxItems == 100 && t1->maxTrophies == 5,
          "HouseTypeTier1 matches build 22469132 (5000 coin, 100 items, 5 trophies)");
}

// H2: House purchase (50% first-house discount), 3-house cap, territory uniqueness, upkeep payment.
void test_housing_buy_cap_upkeep(const Options& options) {
    HousingFixture fx(options.workDirectory, "buy");
    world::Entity& ch = fx.enter_player(4000000ULL);

    // First house: Tier 1 (500,000 cents base -> 250,000 cents with 50% first-house discount).
    const auto b1 = fx.world->housing().buy_house(ch, "mb_plot_1", 10, "Monarch's Bluffs", 1,
                                                  state::WorldPosition{7300.0F, 3900.0F, 85.0F});
    check(b1.ok() && b1.firstHouseDiscount && b1.coinSpent == 250000 && ch.wallet.coin == 3750000,
          "first house applies 50% discount and deducts coin");

    // Duplicate territory rejected.
    const auto dupTerr = fx.world->housing().buy_house(ch, "mb_plot_2", 10, "Monarch's Bluffs", 1,
                                                       state::WorldPosition{7310.0F, 3910.0F, 85.0F});
    check(dupTerr.error == world::HousingError::alreadyOwnsInTerritory, "rejects second house in same territory");

    // Second & third houses: full price (no first-house discount).
    const auto b2 = fx.world->housing().buy_house(ch, "ef_plot_1", 4, "Everfall", 1,
                                                  state::WorldPosition{9000.0F, 5200.0F, 140.0F});
    const auto b3 = fx.world->housing().buy_house(ch, "ww_plot_1", 9, "Windsward", 2,
                                                  state::WorldPosition{9200.0F, 4100.0F, 110.0F});
    check(b2.ok() && !b2.firstHouseDiscount && b2.coinSpent == 500000, "second house charges full Tier 1 price");
    check(b3.ok() && !b3.firstHouseDiscount && b3.coinSpent == 1000000, "third house charges full Tier 2 price");

    // Fourth house hits 3-house cap.
    const auto b4 = fx.world->housing().buy_house(ch, "bw_plot_1", 2, "Brightwood", 1,
                                                  state::WorldPosition{9500.0F, 6300.0F, 250.0F});
    check(b4.error == world::HousingError::maxHousesOwned, "enforces 3-house cap per character");

    // Pay upkeep on house 1 extends upkeepPaidUntilNs and deducts 5,000 cents.
    const std::uint64_t beforeUpkeep = b1.house.upkeepPaidUntilNs;
    const std::uint64_t beforeCoin = ch.wallet.coin;
    const auto pay = fx.world->housing().pay_upkeep(ch, b1.house.houseId);
    check(pay.ok() && pay.coinSpent == 5000 && ch.wallet.coin == beforeCoin - 5000
              && pay.upkeepPaidUntilNs > beforeUpkeep,
          "pay_upkeep deducts upkeep coin and extends upkeep timer by 5 days");
}

// H3: Recall to House teleports character, enforces cooldown, supports reset, and honors Phase 2 freeFastTravelAndRespec.
void test_housing_recall_and_cooldown(const Options& options) {
    HousingFixture fx(options.workDirectory, "recall");
    world::Entity& ch = fx.enter_player(2000000ULL);
    const state::WorldPosition housePos{7321.5F, 3912.25F, 88.0F};
    const auto b1 = fx.world->housing().buy_house(ch, "mb_recall", 10, "Monarch's Bluffs", 1, housePos);
    check(b1.ok(), "buy house for recall test");

    // Recall teleports player and sets cooldown.
    const auto r1 = fx.world->housing().recall_to_house(ch, b1.house.houseId);
    check(r1.ok() && !r1.freeSoloRecall && r1.cooldownUntilNs > 0
              && std::fabs(ch.position.x - housePos.x) < 0.1F && std::fabs(ch.position.y - housePos.y) < 0.1F,
          "Recall to House teleports character to house coordinates and starts cooldown");

    // Immediate second recall fails with recallOnCooldown.
    const auto r2 = fx.world->housing().recall_to_house(ch, b1.house.houseId);
    check(r2.error == world::HousingError::recallOnCooldown, "second recall while on cooldown is rejected");

    // Enabling Phase 2 freeFastTravelAndRespec bypasses cooldown and allows free solo recall.
    world::SoloTuning tuning = fx.world->solo_tuning();
    tuning.freeFastTravelAndRespec = true;
    (void)fx.world->set_solo_tuning(tuning);
    const auto r3 = fx.world->housing().recall_to_house(ch, b1.house.houseId);
    check(r3.ok() && r3.freeSoloRecall && r3.cooldownUntilNs == 0,
          "freeFastTravelAndRespec grants free instant Recall to House with zero cooldown");

    // Disabling freeFastTravelAndRespec and testing explicit reset_recall_cooldown.
    tuning.freeFastTravelAndRespec = false;
    (void)fx.world->set_solo_tuning(tuning);
    check(fx.world->housing().recall_to_house(ch, b1.house.houseId).ok(), "recall sets cooldown again");
    // Phase 5E: a reset of an active cooldown costs 10 to 50 Azoth, so the character needs Azoth.
    check(fx.world->skills().set_balance(kHouseCharA, world::kAzothCurrency, 100, 2500).ok(), "grant 100 Azoth for the reset");
    check(fx.world->housing().reset_recall_cooldown(ch, b1.house.houseId) == world::HousingError::none,
          "reset_recall_cooldown clears cooldown");
    check(fx.world->housing().recall_to_house(ch, b1.house.houseId).ok(), "recall succeeds immediately after reset");
}

// H4: Decoration placement/move/removal, item cap, 5-trophy limit, duplicate trophy group rejection, and SQLite v23 reload.
void test_housing_decorations_trophies_persistence(const Options& options) {
    HousingFixture fx(options.workDirectory, "decor");
    world::Entity& ch = fx.enter_player(3000000ULL);
    const auto b2 = fx.world->housing().buy_house(ch, "ww_decor", 9, "Windsward", 2,
                                                  state::WorldPosition{9200.0F, 4100.0F, 110.0F});
    check(b2.ok(), "buy Tier 2 house (125 item cap, 5 trophy cap)");

    // Give character 6 distinct trophies + 1 duplicate-group trophy + 1 chair.
    const std::vector<const char*> items = {
        "House_Chair_Oak", "Trophy_LootLuck_T1", "Trophy_LootLuck_T2", "Trophy_Ancients_T1",
        "Trophy_Corrupted_T1", "Trophy_AngryEarth_T1", "Trophy_Lost_T1", "Trophy_Beast_T1"};
    for (const char* id : items) {
        check(fx.world->inventory().give(kHouseCharA, id, 1).ok(), std::string("give ") + id);
    }

    // Place chair, move it, and verify bag count dropped from 1 to 0.
    const auto pChair = fx.world->housing().place_item(ch, b2.house.houseId, "House_Chair_Oak",
                                                       1.0F, 2.0F, 3.0F, 0.0F, 0.0F, 0.0F, 1.0F);
    check(pChair.ok() && world::Inventory::count(ch, "House_Chair_Oak") == 0,
          "placing furniture removes it from bag and creates placed item");
    check(fx.world->housing().move_item(ch, b2.house.houseId, pChair.item.instanceId,
                                        4.0F, 5.0F, 6.0F, 0.0F, 0.707F, 0.0F, 0.707F) == world::HousingError::none,
          "move_item updates transform cleanly");

    // Place 5 distinct trophies.
    const std::vector<const char*> fiveTrophies = {
        "Trophy_LootLuck_T1", "Trophy_Ancients_T1", "Trophy_Corrupted_T1", "Trophy_AngryEarth_T1", "Trophy_Lost_T1"};
    std::uint64_t firstTrophyInst = 0;
    for (const char* tid : fiveTrophies) {
        const auto pr = fx.world->housing().place_item(ch, b2.house.houseId, tid, 0, 0, 0, 0, 0, 0, 1);
        check(pr.ok(), std::string("place trophy ") + tid);
        if (firstTrophyInst == 0) {
            firstTrophyInst = pr.item.instanceId;
        }
    }
    check(ch.activeTrophyBuffs.size() == 5, "all 5 distinct trophies are active in activeTrophyBuffs");

    // 6th trophy rejected by 5-trophy limit.
    const auto p6 = fx.world->housing().place_item(ch, b2.house.houseId, "Trophy_Beast_T1", 0, 0, 0, 0, 0, 0, 1);
    check(p6.error == world::HousingError::trophyCapReached, "6th trophy in same house is rejected (5-trophy cap)");

    // Remove 1st trophy -> bag gets it back, active buffs drop to 4; placing duplicate-group Trophy_LootLuck_T2 now works
    // once LootLuck_T1 is removed, and placing LootLuck_T1 again while LootLuck_T2 is placed is rejected as duplicateTrophyType.
    const auto rem = fx.world->housing().remove_item(ch, b2.house.houseId, firstTrophyInst);
    check(rem.ok() && rem.activeTrophyBuffCount == 4 && world::Inventory::count(ch, "Trophy_LootLuck_T1") == 1,
          "removing trophy returns it to bag and drops active trophy count to 4");
    check(fx.world->housing().place_item(ch, b2.house.houseId, "Trophy_LootLuck_T2", 0, 0, 0, 0, 0, 0, 1).ok(),
          "can place LootLuck T2 after removing T1");
    // Remove Lost_T1 so we have 4/5 trophies, then verify LootLuck_T1 is rejected by duplicateTrophyType!
    std::uint64_t lostInst = 0;
    for (const auto& it : ch.houseItems) {
        if (it.itemId == "Trophy_Lost_T1") {
            lostInst = it.instanceId;
        }
    }
    check(fx.world->housing().remove_item(ch, b2.house.houseId, lostInst).ok(), "remove Lost trophy to free slot");
    const auto dupT = fx.world->housing().place_item(ch, b2.house.houseId, "Trophy_LootLuck_T1", 0, 0, 0, 0, 0, 0, 1);
    check(dupT.error == world::HousingError::duplicateTrophyType, "rejects duplicate trophy bonus group in same house");

    // Persistence across restart: reopen Store from disk and reload character into a fresh World!
    {
        state::Store reopened;
        check(reopened.open(fx.dbPath.string()), "reopen sqlite v23 database");
        const auto houses = reopened.list_houses(kHouseCharA);
        const auto placed = reopened.list_all_house_items(kHouseCharA);
        check(houses.size() == 1 && houses[0].plotId == "ww_decor" && placed.size() == 5,
              "owned house and all 5 placed items (1 chair + 4 trophies) persist across SQLite restart");
        bool movedChairFound = false;
        for (const auto& it : placed) {
            if (it.itemId == "House_Chair_Oak" && std::fabs(it.posX - 4.0F) < 0.01F && std::fabs(it.posZ - 6.0F) < 0.01F) {
                movedChairFound = true;
            }
        }
        check(movedChairFound, "moved furniture transform persisted in SQLite");
    }
}

// H5: Wire protocol encode/decode tests for build 22469132 PlayerHousingComponent RPCs.
void test_housing_wire_messages(const Options&) {
    using namespace server::rep;
    using namespace server::hub;

    // 3712 ClientRequestFastTravelHome / 3716 ClientRequestPayTaxes / 3081 ClientRequestTaxesDue layout:
    // target:u64, entity:u64, plotGuid:16, houseId:u64, extra:u64
    Writer wPlot;
    wPlot.u64(0x1122334455667788ULL);
    wPlot.u64(0x99AABBCCDDEEFF00ULL);
    for (std::uint8_t b = 0; b < 16; ++b) {
        wPlot.u8(b);
    }
    wPlot.u64(42ULL);
    wPlot.u64(7ULL);
    const Bytes plotBytes = wPlot.data();
    const auto parsedPlot = read_housing_plot_request(plotBytes, true);
    check(parsedPlot.has_value() && parsedPlot->target == 0x1122334455667788ULL
              && parsedPlot->entity == 0x99AABBCCDDEEFF00ULL && parsedPlot->houseId == 42ULL && parsedPlot->extra == 7ULL,
          "decode HousingPlotRequest (3712/3716/3081/1998/2149) cleanly");

    // 3277 PlaceNewItem: target:u64, entity:u64, bagSlot:u32, pos:3*f32, rot:4*f32
    auto f32_bits = [](float v) {
        std::uint32_t bits = 0;
        std::memcpy(&bits, &v, sizeof(bits));
        return bits;
    };
    Writer wPlace;
    wPlace.u64(1ULL);
    wPlace.u64(2ULL);
    wPlace.u32(9U);
    wPlace.u32(f32_bits(1.5F));
    wPlace.u32(f32_bits(2.5F));
    wPlace.u32(f32_bits(3.5F));
    wPlace.u32(f32_bits(0.0F));
    wPlace.u32(f32_bits(0.0F));
    wPlace.u32(f32_bits(0.0F));
    wPlace.u32(f32_bits(1.0F));
    const Bytes placeBytes = wPlace.data();
    const auto parsedPlace = read_place_house_item_request(placeBytes);
    check(parsedPlace.has_value() && parsedPlace->bagSlot == 9U && std::fabs(parsedPlace->posX - 1.5F) < 0.001F
              && std::fabs(parsedPlace->rotW - 1.0F) < 0.001F,
          "decode PlaceNewItem (3277) cleanly");

    // 3723 MoveItem & 1435 RemoveItem
    Writer wRemove;
    wRemove.u64(1ULL);
    wRemove.u64(2ULL);
    wRemove.u16(123U);
    const auto parsedRemove = read_remove_house_item_request(wRemove.data());
    check(parsedRemove.has_value() && parsedRemove->placedId == 123U, "decode RemoveItem (1435) cleanly");

    // ClientFacet responses: 3694 ReceiveTaxesDue (20B), 952 PayTaxFinished (17B), 3691/892/3046 ItemResult (19B).
    check(receive_taxes_due_body(1, 2, 4533).size() == 20, "ReceiveTaxesDue (3694) encodes to 20 bytes");
    check(pay_tax_finished_body(1, 2, true).size() == 17, "PayTaxRequestFinished (952) encodes to 17 bytes");
    check(house_item_result_body(1, 2, 0, 55).size() == 19, "Place/Move/RemoveItemResult (3691/892/3046) encodes to 19 bytes");
}

} // namespace

std::vector<Case> housing_cases() {
    return {
        {"housing.live_gamedata", "Phase 3C: load extracted build 22469132 housing-data.json", test_housing_live_gamedata},
        {"housing.buy_cap_upkeep", "Phase 3C: house purchase, 50% first discount, 3-house cap, upkeep payment", test_housing_buy_cap_upkeep},
        {"housing.recall_cooldown", "Phase 3C: Recall to House teleport, cooldown, reset, and SoloTuning free recall", test_housing_recall_and_cooldown},
        {"housing.decorations_trophies", "Phase 3C: decoration place/move/remove, 5-trophy cap, duplicate group check, SQLite v23 reload", test_housing_decorations_trophies_persistence},
        {"housing.wire_messages", "Phase 3C: build 22469132 PlayerHousingComponent ServerFacet/ClientFacet wire encode/decode", test_housing_wire_messages},
    };
}

} // namespace soulwarden::backend::tests


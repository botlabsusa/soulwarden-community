// Phase 3A: Faction Shops & Mission Board unit tests (RPC 3741 OnPurchaseItemRequest,
// RPC 3818 OnPvpMissionSelectionRequest, rank gating, token+coin deduction, daily cooldowns,
// SQLite schema 22 persistence, and SoloTuning scaling on faction mission turn-ins).

#include <chrono>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "gamedata/progression_tables.h"
#include "gamedata/shop_data.h"
#include "server/hub/wire.h"
#include "server/rep/quest_messages.h"
#include "state/store.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/mission_qg6b_fixture.h"
#include "support/test_players.h"
#include "support/test_progression.h"
#include "world/factions.h"
#include "world/inventory.h"
#include "world/shops.h"
#include "world/skills.h"
#include "world/solo_tuning.h"
#include "world/world.h"

namespace soulwarden::backend::tests {
namespace {

using nlohmann::json; using chests::kCharacterA;

constexpr const char* kShopCharA = "3a000001-0000-4000-8000-000000000001";
constexpr const char* kShopCharB = "3a000002-0000-4000-8000-000000000002";

gamedata::ItemDefinition make_shop_item(const char* id, const char* type, std::uint32_t tier, std::uint32_t maxStack) {
    gamedata::ItemDefinition def;
    def.id = id;
    def.nameKey = std::string("@") + id + "_MasterName";
    def.type = type;
    def.itemClass = type;
    def.tier = tier;
    def.maxStack = maxStack;
    return def;
}

std::string sample_shop_json() {
    json doc = {
        {"format", 1},
        {"source", "javelindata_itemcurrencyconversion.datasheet"},
        {"conversions",
         json::array({
             {
                 {"id", "M_HoldingRuneT2"},
                 {"crc", gamedata::ShopData::conversion_crc("M_HoldingRuneT2")},
                 {"itemId", "HoldingRuneT2"},
                 {"itemQty", 1},
                 {"bought", true},
                 {"displayOrder", 34},
                 {"progressionId", "MarauderTokens"},
                 {"rankCheckProgressionId", "Marauder"},
                 {"requiredRank", 0},
                 {"progressionCost", 1000},
                 {"coinCost", 25000},
                 {"cooldownSeconds", 0},
             },
             {
                 {"id", "M_MarauderSeal_Soldier"},
                 {"crc", gamedata::ShopData::conversion_crc("M_MarauderSeal_Soldier")},
                 {"itemId", "MarauderSeal_Soldier"},
                 {"itemQty", 1},
                 {"bought", true},
                 {"displayOrder", 35},
                 {"progressionId", "MarauderTokens"},
                 {"rankCheckProgressionId", "Marauder"},
                 {"requiredRank", 0},
                 {"progressionCost", 10},
                 {"coinCost", 0},
                 {"cooldownSeconds", 0},
             },
             {
                 {"id", "M_HoldingRuneT3"},
                 {"crc", gamedata::ShopData::conversion_crc("M_HoldingRuneT3")},
                 {"itemId", "HoldingRuneT3"},
                 {"itemQty", 1},
                 {"bought", true},
                 {"displayOrder", 33},
                 {"progressionId", "MarauderTokens"},
                 {"rankCheckProgressionId", "Marauder"},
                 {"requiredRank", 1},
                 {"progressionCost", 3000},
                 {"coinCost", 50000},
                 {"cooldownSeconds", 0},
             },
             {
                 {"id", "M_GypsumOrb1"},
                 {"crc", gamedata::ShopData::conversion_crc("M_GypsumOrb1")},
                 {"itemId", "GypsumOrb"},
                 {"itemQty", 1},
                 {"bought", true},
                 {"displayOrder", 34},
                 {"progressionId", "MarauderTokens"},
                 {"rankCheckProgressionId", "Marauder"},
                 {"requiredRank", 4},
                 {"progressionCost", 7000},
                 {"coinCost", 0},
                 {"cooldownSeconds", 82800},
             },
             {
                 {"id", "M_GypsumOrb2"},
                 {"crc", gamedata::ShopData::conversion_crc("M_GypsumOrb2")},
                 {"itemId", "GypsumOrb"},
                 {"itemQty", 1},
                 {"bought", true},
                 {"displayOrder", 35},
                 {"progressionId", "MarauderTokens"},
                 {"rankCheckProgressionId", "Marauder"},
                 {"requiredRank", 4},
                 {"progressionCost", 7000},
                 {"coinCost", 0},
                 {"cooldownSeconds", 82800},
             },
             {
                 {"id", "M_ChromaticSeal"},
                 {"crc", gamedata::ShopData::conversion_crc("M_ChromaticSeal")},
                 {"itemId", "ChromaticSeal"},
                 {"itemQty", 1},
                 {"bought", true},
                 {"displayOrder", 110},
                 {"progressionId", "MarauderTokens"},
                 {"rankCheckProgressionId", "Marauder"},
                 {"requiredRank", 5},
                 {"progressionCost", 20000},
                 {"coinCost", 200000},
                 {"cooldownSeconds", 0},
             },
         })},
    };
    return doc.dump();
}

gamedata::FactionRow make_faction_row(std::uint8_t faction, const char* rep, const char* tok) {
    gamedata::FactionRow row;
    row.faction = faction;
    row.reputation = rep;
    row.reputationId = gamedata::progression_id(rep);
    row.token = tok;
    row.tokenId = gamedata::progression_id(tok);
    row.reputationCaps = {3000, 11000, 26000, 49000, 100000, 250000};
    row.requiredLevels = {10, 20, 35, 50, 60, 65};
    row.tokenCaps = {15000, 30000, 45000, 75000, 100000, 200000};
    row.maxRank = 4;
    row.expansionMaxRank = 5;
    row.achievement = std::string(rep) + "_Recruit";
    row.legacyAchievement = row.achievement;
    return row;
}

struct ShopTestClock final : world::WorldClock {
    time_point current{std::chrono::seconds(1000)};
    std::int64_t wallBase{1798000000000000000LL};
    [[nodiscard]] time_point now() const override { return current; }
    [[nodiscard]] std::int64_t wall_offset_ns() const override { return wallBase; }
    void advance(std::chrono::nanoseconds delta) { current += delta; }
};

struct ShopNoopSink final : world::SessionSink {
    void character_lost(world::LostCause) override {}
};

struct ShopEnv {
    state::Store store;
    gamedata::ItemCatalog catalog;
    gamedata::ProgressionTables progression;
    gamedata::AppearanceTables appearance;
    gamedata::ShopData shopData;
    ShopTestClock clock;
    ShopNoopSink sink;
    world::SessionId nextSession{1};
    std::unique_ptr<world::World> world;
    std::string personaA;
    std::string personaB;

    explicit ShopEnv(const std::string& dbPath = ":memory:", bool existing = false) {
        check(store.open(dbPath), "setup: store opens cleanly");
        catalog.set({
            make_shop_item("HoldingRuneT2", "Resource", 2, 100),
            make_shop_item("HoldingRuneT3", "Resource", 3, 100),
            make_shop_item("MarauderSeal_Soldier", "Resource", 2, 100),
            make_shop_item("GypsumOrb", "Resource", 5, 100),
            make_shop_item("ChromaticSeal", "Resource", 5, 100),
        });
        gamedata::ProgressionData pd = test_progression();
        pd.factions = {
            make_faction_row(1, "Syndicate", "SyndicateTokens"),
            make_faction_row(2, "Marauder", "MarauderTokens"),
        };
        progression.set(std::move(pd));
        check(shopData.load_text(sample_shop_json()), "setup: shopData loads: " + shopData.error());

        if (!existing) {
            (void)add_player(store, kSteamIdA, "PlayerA", kShopCharA, "MarauderA", state::WorldPosition{10.0F, 20.0F, 5.0F});
            (void)add_player(store, kSteamIdB, "PlayerB", kShopCharB, "SyndicateB", state::WorldPosition{10.0F, 20.0F, 5.0F});
        }
        personaA = store.find_character(kShopCharA)->personaId;
        personaB = store.find_character(kShopCharB)->personaId;

        world::WorldOptions opts;
        opts.itemCatalog = &catalog;
        opts.progressionTables = &progression;
        opts.shopData = &shopData;
        world = std::make_unique<world::World>(clock, store, appearance, opts);
    }

    world::Entity* enter_char(const std::string& charId, const std::string&, const std::string&) {
        const std::string& persona = (charId == kShopCharA) ? personaA : personaB;
        const auto res = world->enter(nextSession++, sink, charId, persona);
        check(res.entity != nullptr, "character enters world cleanly");
        return res.entity;
    }
};

void faction_shop_gamedata_and_rank_gating(const Options&) {
    ShopEnv env;
    world::Entity* a = env.enter_char(kShopCharA, kSteamIdA, "MarauderA");
    world::Entity* b = env.enter_char(kShopCharB, kSteamIdB, "SyndicateB");
    check(a != nullptr && b != nullptr, "both characters enter world");

    {
        gamedata::ShopData extracted;
        const std::string path = ((std::getenv("SOULWARDEN_GAMEDATA_DIR") ? std::filesystem::path(std::getenv("SOULWARDEN_GAMEDATA_DIR")) : (std::filesystem::path(std::getenv("HOME") ? std::getenv("HOME") : ".") / ".local/share/soulwarden/gamedata")) / "shop-data.json").string();
        if (std::filesystem::exists(path)) {
        check(extracted.load(path), "extracted shop-data.json loads");
        check(extracted.conversions().size() == 1222, "extracted shop-data.json has 1222 conversions");
        const auto* maraRune = extracted.find(std::string_view("M_HoldingRuneT2"));
        const auto* covRune = extracted.find(std::string_view("C_HoldingRuneT2"));
        const auto* synRune = extracted.find(std::string_view("S_HoldingRuneT2"));
        check(maraRune != nullptr && maraRune->itemId == "HoldingRuneT2" && maraRune->progressionId == "MarauderTokens",
              "Marauder Runes of Holding");
        check(covRune != nullptr && covRune->itemId == "HoldingRuneT2" && covRune->progressionId == "CovenantTokens",
              "Covenant Runes of Holding");
        check(synRune != nullptr && synRune->itemId == "HoldingRuneT2" && synRune->progressionId == "SyndicateTokens",
              "Syndicate Runes of Holding");
        const auto* maraSeal = extracted.find(std::string_view("M_MarauderSeal_Soldier"));
        const auto* covSeal = extracted.find(std::string_view("C_CovenantSeal_Soldier"));
        const auto* synSeal = extracted.find(std::string_view("S_SyndicateSeal_Soldier"));
        check(maraSeal != nullptr && covSeal != nullptr && synSeal != nullptr, "faction seals for Marauder, Covenant, Syndicate");
        const auto* gear = extracted.find(std::string_view("M_1hLongsword_MarauderRank6_2"));
        check(gear != nullptr && gear->requiredRank == 5 && gear->progressionId == "MarauderTokens",
              "Destroyer+ Marauder token gear (rank 6 item)");
        const auto* orb1 = extracted.find(std::string_view("M_GypsumOrb1"));
        const auto* orb2 = extracted.find(std::string_view("M_GypsumOrb2"));
        check(orb1 != nullptr && orb2 != nullptr && orb1->itemId == "GypsumOrb" && orb2->itemId == "GypsumOrb"
                  && orb1->cooldownSeconds == 82800 && orb2->cooldownSeconds == 82800,
              "Gypsum Orb daily conversions M_GypsumOrb1 and M_GypsumOrb2");
        check(maraRune != nullptr && extracted.find(maraRune->crc) == maraRune, "conversion CRC lookup");
        }
    }

    check(env.world->factions().set(kShopCharA, world::FactionCommand{2, {}, {}}).ok(), "A joins Marauders");
    check(env.world->skills().set_faction_progress(kShopCharA, gamedata::progression_id("Marauder"), 0, 1000).ok(), "A rank 0");
    check(env.world->skills().set_faction_progress(kShopCharA, gamedata::progression_id("MarauderTokens"), 0, 10000).ok(),
          "A gets 10000 tokens");
    check(env.world->inventory().set_coin(kShopCharA, 100000).ok(), "A gets 1000.00 coin");

    check(env.world->factions().set(kShopCharB, world::FactionCommand{1, {}, {}}).ok(), "B joins Syndicate");
    // Rank 5 needs the expansion rank cap; without it the faction rank cap is 4.
    check(env.world->skills().set_faction_progress(kShopCharB, gamedata::progression_id("Syndicate"), 4, 50000).ok(), "B rank 4");

    const auto wrongFac = env.world->shops().purchase(*b, gamedata::ShopData::conversion_crc("M_MarauderSeal_Soldier"), 1);
    check(wrongFac.error == world::ShopError::wrongFaction, "Syndicate character rejected from Marauder shop");

    const auto lockedR1 = env.world->shops().purchase(*a, gamedata::ShopData::conversion_crc("M_HoldingRuneT3"), 1);
    check(lockedR1.error == world::ShopError::rankLocked, "Rank 0 rejected on Rank 1 HoldingRuneT3");
    const auto lockedR4 = env.world->shops().purchase(*a, gamedata::ShopData::conversion_crc("M_GypsumOrb1"), 1);
    check(lockedR4.error == world::ShopError::rankLocked, "Rank 0 rejected on Rank 4 GypsumOrb1");

    const auto okR0 = env.world->shops().purchase(*a, gamedata::ShopData::conversion_crc("M_HoldingRuneT2"), 1);
    check(okR0.ok() && okR0.tokensSpent == 1000 && okR0.coinSpent == 25000 && okR0.grantedQuantity == 1,
          "Rank 0 Soldier buys M_HoldingRuneT2");
    check(world::Inventory::count(*a, "HoldingRuneT2") == 1, "HoldingRuneT2 granted to bag");
    check(a->wallet.coin == 75000, "coin deducted cleanly (100000 -> 75000)");
    check(world::Skills::progression_of(a->skills, gamedata::progression_id("MarauderTokens")).points == 9000,
          "tokens deducted cleanly (10000 -> 9000)");

    check(env.world->skills().set_faction_progress(kShopCharA, gamedata::progression_id("Marauder"), 1, 5000).ok(), "A promoted to rank 1");
    const auto okR1 = env.world->shops().purchase(*a, gamedata::ShopData::conversion_crc("M_HoldingRuneT3"), 1);
    check(okR1.ok() && world::Inventory::count(*a, "HoldingRuneT3") == 1, "Rank 1 Gladiator buys M_HoldingRuneT3");
    check(a->wallet.coin == 25000, "coin deducted (75000 -> 25000)");
    check(world::Skills::progression_of(a->skills, gamedata::progression_id("MarauderTokens")).points == 6000,
          "tokens deducted (9000 -> 6000)");
}

void faction_shop_currency_deduction_and_wire_rpc(const Options&) {
    {
        server::hub::Writer w;
        w.u64(0x1122334455667788ULL);
        w.u64(0xAABBCCDDEEFF0011ULL);
        w.u32(gamedata::ShopData::conversion_crc("M_HoldingRuneT2"));
        w.u32(3);
        const auto parsed = server::rep::read_purchase_item_request(w.data());
        check(parsed.has_value() && parsed->target == 0x1122334455667788ULL && parsed->entity == 0xAABBCCDDEEFF0011ULL
                  && parsed->conversionId == gamedata::ShopData::conversion_crc("M_HoldingRuneT2") && parsed->quantity == 3,
              "RPC 3741 OnPurchaseItemRequest decodes cleanly");
    }
    {
        server::hub::Writer badZero;
        badZero.u64(1);
        badZero.u64(2);
        badZero.u32(12345);
        badZero.u32(0);
        check(!server::rep::read_purchase_item_request(badZero.data()).has_value(), "RPC 3741 rejects quantity 0");

        server::hub::Writer badHigh;
        badHigh.u64(1);
        badHigh.u64(2);
        badHigh.u32(12345);
        badHigh.u32(10001);
        check(!server::rep::read_purchase_item_request(badHigh.data()).has_value(), "RPC 3741 rejects quantity > 10000");
    }
    {
        server::hub::Writer w;
        w.u64(10);
        w.u64(20);
        w.u32(2);
        const auto parsed = server::rep::read_pvp_mission_selection(w.data());
        check(parsed.has_value() && parsed->target == 10 && parsed->entity == 20 && parsed->index == 2,
              "RPC 3818 OnPvpMissionSelectionRequest decodes cleanly");
    }

    ShopEnv env;
    world::Entity* a = env.enter_char(kShopCharA, kSteamIdA, "MarauderA");
    check(env.world->factions().set(kShopCharA, world::FactionCommand{2, {}, {}}).ok(), "A joins Marauders");
    check(env.world->skills().set_faction_progress(kShopCharA, gamedata::progression_id("Marauder"), 0, 0).ok(), "A rank 0");
    check(env.world->skills().set_faction_progress(kShopCharA, gamedata::progression_id("MarauderTokens"), 0, 500).ok(), "A 500 tokens");
    check(env.world->inventory().set_coin(kShopCharA, 10000).ok(), "A 100.00 coin");

    const auto noCoin = env.world->shops().purchase(*a, gamedata::ShopData::conversion_crc("M_HoldingRuneT2"), 1);
    check(noCoin.error == world::ShopError::notEnoughCoin, "insufficient coin rejected");
    check(a->wallet.coin == 10000 && world::Inventory::count(*a, "HoldingRuneT2") == 0, "no state mutated on coin refusal");

    check(env.world->inventory().set_coin(kShopCharA, 50000).ok(), "A gets 500.00 coin");
    const auto noTok = env.world->shops().purchase(*a, gamedata::ShopData::conversion_crc("M_HoldingRuneT2"), 1);
    check(noTok.error == world::ShopError::notEnoughTokens, "insufficient tokens rejected");
    check(a->wallet.coin == 50000 && world::Skills::progression_of(a->skills, gamedata::progression_id("MarauderTokens")).points == 500
              && world::Inventory::count(*a, "HoldingRuneT2") == 0,
          "no state mutated on token refusal");

    const auto multi = env.world->shops().purchase(*a, gamedata::ShopData::conversion_crc("M_MarauderSeal_Soldier"), 5);
    check(multi.ok() && multi.grantedQuantity == 5 && multi.tokensSpent == 50 && multi.coinSpent == 0,
          "multi-quantity seal purchase succeeds");
    check(world::Inventory::count(*a, "MarauderSeal_Soldier") == 5, "5 seals in bag");
    check(world::Skills::progression_of(a->skills, gamedata::progression_id("MarauderTokens")).points == 450, "tokens 500 -> 450");
}

void faction_shop_daily_cooldown_and_sqlite_persistence(const Options& options) {
    const std::filesystem::path dbPath = options.workDirectory / "faction_shop_cooldown_test.sqlite3";
    std::error_code ec;
    std::filesystem::remove(dbPath, ec);

    const std::uint32_t orb1 = gamedata::ShopData::conversion_crc("M_GypsumOrb1");
    const std::uint32_t orb2 = gamedata::ShopData::conversion_crc("M_GypsumOrb2");

    {
        ShopEnv env(dbPath.string(), false);
        world::Entity* a = env.enter_char(kShopCharA, kSteamIdA, "MarauderA");
        check(env.world->factions().set(kShopCharA, world::FactionCommand{2, {}, {}}).ok(), "A joins Marauders");
        check(env.world->skills().set_faction_progress(kShopCharA, gamedata::progression_id("Marauder"), 4, 80000).ok(), "A rank 4");
        check(env.world->skills().set_faction_progress(kShopCharA, gamedata::progression_id("MarauderTokens"), 4, 50000).ok(),
              "A gets 50000 tokens");

        check(env.world->shops().purchase(*a, orb1, 2).error == world::ShopError::badQuantity,
              "cooldown-gated item rejects quantity > 1");

        const auto p1 = env.world->shops().purchase(*a, orb1, 1);
        check(p1.ok() && p1.cooldownExpiresNs > 0, "Gypsum Orb 1/2 succeeds and sets 23h cooldown");
        const auto p2 = env.world->shops().purchase(*a, orb2, 1);
        check(p2.ok() && p2.cooldownExpiresNs > 0, "Gypsum Orb 2/2 succeeds and sets 23h cooldown");
        check(world::Inventory::count(*a, "GypsumOrb") == 2, "2 Gypsum Orbs granted");

        check(env.world->shops().purchase(*a, orb1, 1).error == world::ShopError::onCooldown, "Gypsum Orb 1 rejected while on cooldown");
        check(env.world->shops().purchase(*a, orb2, 1).error == world::ShopError::onCooldown, "Gypsum Orb 2 rejected while on cooldown");
        check(env.store.list_shop_cooldowns(kShopCharA).size() == 2, "2 cooldown rows persisted in SQLite schema 22");
    }

    {
        ShopEnv env(dbPath.string(), true);
        world::Entity* a = env.enter_char(kShopCharA, kSteamIdA, "MarauderA");
        check(a != nullptr && world::Inventory::count(*a, "GypsumOrb") == 2, "reloaded character keeps 2 Gypsum Orbs");
        check(env.world->shops().purchase(*a, orb1, 1).error == world::ShopError::onCooldown,
              "Gypsum Orb 1 still on cooldown after SQLite reload");
        check(env.world->shops().cooldown_remaining_ns(*a, orb1) > 0, "cooldown_remaining_ns > 0 after reload");

        env.clock.advance(std::chrono::hours(24));
        check(env.world->shops().cooldown_remaining_ns(*a, orb1) == 0, "cooldown expired after 24h");
        const auto p3 = env.world->shops().purchase(*a, orb1, 1);
        check(p3.ok() && world::Inventory::count(*a, "GypsumOrb") == 3, "Gypsum Orb 1 purchasable again after cooldown expires");
    }

    std::filesystem::remove(dbPath, ec);
}

void faction_shop_mission_solo_tuning_scaling(const Options&) {
    auto run_handin = [](float xpMult, float coinMult) -> std::pair<std::uint64_t, std::uint64_t> {
        missionfix::Factions shop;
        shop.start_factions();
        if (xpMult != 1.0F || coinMult != 1.0F) {
            world::SoloTuning t = shop.host.world.solo_tuning();
            t.preset = "custom";
            t.characterXpMultiplier = xpMult;
            t.coinMultiplier = coinMult;
            check(shop.host.world.set_solo_tuning(t), "apply custom SoloTuning");
        }
        world::Entity* a = shop.entity(kCharacterA);
        check(a != nullptr, "player A in world");
        shop.open_representative(shop.clientA, missionfix::kMarauderTag);
        const int killIdx = shop.offer_index(kCharacterA, missionfix::kFactionKill);
        check(killIdx >= 0, "Marauder board offers kill mission");
        shop.select(shop.clientA, kCharacterA, static_cast<std::uint8_t>(killIdx));
        const world::QuestInstance* q = shop.mission_of(kCharacterA, gamedata::quest_crc(missionfix::kFactionKill));
        check(q != nullptr, "faction kill mission active");
        const std::uint64_t inst = q->instance;
        shop.kill(kCharacterA, "wolf", 2);
        shop.open_representative(shop.clientA, missionfix::kMarauderTag);
        const std::uint64_t expBefore = a->progression.experience;
        const std::uint64_t coinBefore = a->wallet.coin;
        shop.hand_in(shop.clientA, kCharacterA, inst);
        check(shop.mission_of(kCharacterA, gamedata::quest_crc(missionfix::kFactionKill)) == nullptr, "faction mission completed");
        return {a->progression.experience - expBefore, a->wallet.coin - coinBefore};
    };

    const auto [baseXp, baseCoin] = run_handin(1.0F, 1.0F);
    const auto [boostXp, boostCoin] = run_handin(2.0F, 2.0F);
    check(baseXp == 270 && baseCoin == 4800, "vanilla faction mission daily-bonus hand-in unchanged (270 XP, 4800 coin units)");
    check(boostXp == 540, "2.0x SoloTuning doubles faction mission character XP (270 -> 540)");
    check(boostCoin == 9600, "2.0x SoloTuning doubles faction mission coin (4800 -> 9600)");
}

} // namespace

std::vector<Case> faction_shop_cases() {
    return {
        {"faction_shop.gamedata_and_rank_gating", "faction shop catalog & rank/faction gating", faction_shop_gamedata_and_rank_gating},
        {"faction_shop.currency_deduction_and_wire_rpc", "RPC 3741/3818 decoding & atomic token/coin deduction",
         faction_shop_currency_deduction_and_wire_rpc},
        {"faction_shop.daily_cooldown_and_sqlite_persistence", "daily Gypsum Orb cooldowns & SQLite schema 22 reload",
         faction_shop_daily_cooldown_and_sqlite_persistence},
        {"faction_shop.mission_solo_tuning_scaling", "Phase 2 SoloTuning scaling on faction mission turn-in",
         faction_shop_mission_solo_tuning_scaling},
    };
}

} // namespace soulwarden::backend::tests


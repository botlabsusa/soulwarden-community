// Phase 3D: Fishing Minigame unit tests.
// Covers fishing-data.json loading, bait equip/change/consume (FRESH WATER / SALT WATER / SEAWEED),
// full Cast -> Bite -> Hook -> Reel -> Catch lifecycle (inventory fish grant, weight/length,
// Fishing XP, Character XP, Territory Standing, personal best), Phase 2 SoloTuning XP scaling
// (1.0x vanilla vs 2.0x boosted), and all 8 build 22469132 wire RPC round-trips.

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "gamedata/appearance_tables.h"
#include "gamedata/fishing_data.h"
#include "gamedata/item_catalog.h"
#include "gamedata/progression_tables.h"
#include "server/rep/fishing_messages.h"
#include "state/store.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/test_players.h"
#include "world/fishing.h"
#include "world/inventory.h"
#include "world/solo_tuning.h"
#include "world/world.h"

namespace soulwarden::backend::tests {
namespace {

using nlohmann::json;

constexpr const char* kFishCharA = "3d000001-0000-4000-8000-000000000001";
constexpr const char* kFishSteamA = "76561198000004001";

struct FishingTestClock final : world::WorldClock {
    time_point current{std::chrono::seconds(1000)};
    std::int64_t wallBase{1798000000000000000LL};
    [[nodiscard]] time_point now() const override { return current; }
    [[nodiscard]] std::int64_t wall_offset_ns() const override { return wallBase; }
};

struct FishingNoopSink final : world::SessionSink {
    void character_lost(world::LostCause) override {}
};

gamedata::ItemDefinition make_fishing_item_def(const char* id, const char* type = "Resource") {
    gamedata::ItemDefinition def;
    def.id = id;
    def.nameKey = std::string("@") + id;
    def.type = type;
    def.itemClass = "Resource";
    def.tier = 2;
    def.maxStack = 500;
    return def;
}

std::string sample_fishing_json() {
    json doc = {
        {"format", 1},
        {"rewards", {
            {"hookFishingXp", 20},
            {"hookCharacterXp", 5},
            {"catchFishingXpBase", 20},
            {"catchCharacterXpBase", 80},
            {"catchTerritoryStandingBase", 75},
        }},
        {"baits", json::array({
            {{"id", "BaitFreshFireflyT3"}, {"crc", 0x10000001U}, {"category", "FRESH WATER"},
             {"requiredWaterTags", json::array({"Fresh"})}, {"rarityModifier", 0.9}, {"sizeModifier", 0.0}, {"nibbleTimeMultiplier", 0.2}},
            {{"id", "BaitSaltGlowwormT3"}, {"crc", 0x10000002U}, {"category", "SALT WATER"},
             {"requiredWaterTags", json::array({"Salt"})}, {"rarityModifier", 0.9}, {"sizeModifier", 0.0}, {"nibbleTimeMultiplier", 0.2}},
            {{"id", "BaitFishT3"}, {"crc", 0x10000003U}, {"category", "SEAWEED"},
             {"requiredWaterTags", json::array({"Fresh", "Salt"})}, {"rarityModifier", 0.75}, {"sizeModifier", 2.0}, {"nibbleTimeMultiplier", 0.2}},
        })},
        {"waterTypes", json::array({
            {{"id", "FreshWater_Shallow"}, {"crc", 0x20000001U}, {"isSaltwater", false}, {"depth", "SHALLOW"},
             {"nibbleMinSec", 10.0}, {"nibbleMaxSec", 20.0}, {"biteMinSec", 1.0}, {"biteMaxSec", 1.5}},
            {{"id", "SaltWater_Deep"}, {"crc", 0x20000002U}, {"isSaltwater", true}, {"depth", "DEEP"},
             {"nibbleMinSec", 5.0}, {"nibbleMaxSec", 15.0}, {"biteMinSec", 1.0}, {"biteMaxSec", 1.5}},
        })},
        {"behaviors", json::array({
            {{"id", "Lazy"}, {"crc", 0x30000001U}, {"pattern", 0}, {"localizationKey", "@ui_fishbehavior_lazy"}},
            {{"id", "Sporadic"}, {"crc", 0x30000002U}, {"pattern", 10101010}, {"localizationKey", "@ui_fishbehavior_sporadic"}},
        })},
        {"poles", json::array({
            {{"id", "2hFishingPoleT3"}, {"crc", 0x40000001U}, {"castMinMeters", 5.0}, {"castMaxMeters", 16.0},
             {"rarityModifier", 0.75}, {"sizeModifier", 0.0}, {"reelTimeSeconds", 8.0}, {"tensionGainPerSec", 12.5}, {"tensionRecoverPerSec", 33.5}},
        })},
        {"catchables", json::array({
            {{"id", "FishingBassMediumT1"}, {"crc", 0x50000001U}, {"size", "Medium"}, {"rarity", "common"},
             {"waterTags", json::array({"Fresh"})}, {"weightMinLbs", 1.0}, {"weightMaxLbs", 5.0},
             {"lengthMinIn", 9.0}, {"lengthMaxIn", 15.0}, {"fishingXp", 110}, {"behaviors", json::array({"Lazy"})}, {"tensionMultiplier", 1.2}},
            {{"id", "FishingBluefishMediumT1"}, {"crc", 0x50000002U}, {"size", "Medium"}, {"rarity", "common"},
             {"waterTags", json::array({"Salt"})}, {"weightMinLbs", 10.0}, {"weightMaxLbs", 20.0},
             {"lengthMinIn", 14.0}, {"lengthMaxIn", 24.0}, {"fishingXp", 110}, {"behaviors", json::array({"Sporadic"})}, {"tensionMultiplier", 1.2}},
        })},
        {"hotspots", json::array({
            {{"id", "Hotspot_Broad_1"}, {"crc", 0x60000001U}, {"displayName", "@hotspot_broad_1"}, {"requiredLevel", 2},
             {"rarityModifier", 7.66}, {"sizeModifier", 0.0}, {"lootTag", "Broad"}, {"nibbleMinSec", 3.0}, {"nibbleMaxSec", 6.0}, {"biteMinSec", 1.0}, {"biteMaxSec", 1.5}},
        })},
    };
    return doc.dump();
}

struct FishingFixture {
    std::filesystem::path dbPath;
    std::filesystem::path dataPath;
    state::Store store;
    gamedata::ItemCatalog catalog;
    gamedata::AppearanceTables appearance;
    gamedata::ProgressionTables progression;
    gamedata::FishingData fishingData;
    FishingTestClock clock;
    FishingNoopSink sink;
    world::SessionId nextSession{1};
    std::string persona;
    std::unique_ptr<world::World> world;

    explicit FishingFixture(const std::filesystem::path& workDir, const std::string& tag) {
        dbPath = workDir / ("fishing-" + tag + ".sqlite3");
        dataPath = workDir / ("fishing-" + tag + ".json");
        std::filesystem::remove(dbPath);
        std::ofstream out(dataPath);
        out << sample_fishing_json();
        out.close();

        check(fishingData.load(dataPath.string()), "sample fishing-data.json loads cleanly");
        check(store.open(dbPath.string()), "fishing fixture sqlite store opens");

        // Load real progression-tables.json if present so Fishing trade skill, Char XP, and Territory Standing all run live!
        const std::filesystem::path progPath =
            std::filesystem::path(std::getenv("HOME") ? std::getenv("HOME") : ".")
            / ".local/share/soulwarden/gamedata/progression-tables.json";
        if (std::filesystem::exists(progPath)) {
            check(progression.load(progPath.string()), "live progression-tables.json loads cleanly");
        }

        std::vector<gamedata::ItemDefinition> items;
        items.push_back(make_fishing_item_def("BaitFreshFireflyT3"));
        items.push_back(make_fishing_item_def("BaitSaltGlowwormT3"));
        items.push_back(make_fishing_item_def("BaitFishT3"));
        items.push_back(make_fishing_item_def("FishingBassMediumT1"));
        items.push_back(make_fishing_item_def("FishingBluefishMediumT1"));
        catalog.set(std::move(items));

        world::WorldOptions opts;
        opts.itemCatalog = &catalog;
        opts.progressionTables = progression.loaded() ? &progression : nullptr;
        opts.fishingData = &fishingData;
        world = std::make_unique<world::World>(clock, store, appearance, opts);
    }

    world::Entity& enter_player() {
        (void)add_player(store, kFishSteamA, "Angler", kFishCharA, "Angler",
                         state::WorldPosition{7800.0F, 4100.0F, 120.0F});
        persona = store.find_character(kFishCharA)->personaId;
        const world::EnterResult entered = world->enter(nextSession++, sink, kFishCharA, persona);
        check(entered.entity != nullptr, "fishing test player enters world");
        return *entered.entity;
    }

    void give_item(world::Entity& entity, const char* itemId, std::uint32_t qty) {
        world::QuestItemAction act;
        act.give = true;
        act.item.itemId = itemId;
        act.item.quantity = qty;
        auto plan = world->inventory().plan_quest_items(entity.characterId, {act}, nullptr);
        check(plan.ok(), "plan give test fishing item");
        {
            state::Store::Batch b(store);
            check(b.open() && world->inventory().write(plan, std::nullopt) && b.commit(), "write test fishing item");
        }
        (void)world->inventory().finish(plan, "test seed");
    }
};

// F1: Live extracted fishing-data.json loads cleanly with all build 22469132 sheets.
void test_fishing_live_gamedata(const Options&) {
    const std::filesystem::path livePath =
        std::filesystem::path(std::getenv("HOME") ? std::getenv("HOME") : ".")
        / ".local/share/soulwarden/gamedata/fishing-data.json";
    if (!std::filesystem::exists(livePath)) {
        return;
    }
    gamedata::FishingData data;
    check(data.load(livePath.string()), "live fishing-data.json loads cleanly");
    check(data.baits().size() == 8, "fishing-data.json has 8 baits");
    check(data.water_types().size() == 6, "fishing-data.json has 6 water types");
    check(data.behaviors().size() == 6, "fishing-data.json has 6 fish behaviors");
    check(data.poles().size() == 26, "fishing-data.json has 26 fishing poles");
    check(data.catchables().size() == 124, "fishing-data.json has 124 catchables");
    check(data.hotspots().size() == 87, "fishing-data.json has 87 hotspots");
    const auto* glow = data.find_bait("BaitSaltGlowwormT3");
    check(glow != nullptr && glow->category == "SALT WATER", "Glowworm Bait is categorized as SALT WATER");
    const auto* seaweed = data.find_bait("BaitFishT3");
    check(seaweed != nullptr && seaweed->category == "SEAWEED", "BaitFishT3 is categorized as SEAWEED");
}

// F2: Bait equip, change, unequip, and bag validation across FRESH WATER, SALT WATER, and SEAWEED.
void test_fishing_bait_lifecycle(const Options& opt) {
    FishingFixture fx(opt.workDirectory, "bait");
    world::Entity& player = fx.enter_player();

    check(fx.world->fishing().enter_stance(player) == world::FishingError::none, "enter fishing stance");
    check(fx.world->fishing().open_bait_box(player) == world::FishingError::none, "open bait box");

    // Reject bait not in bag
    const auto missing = fx.world->fishing().apply_bait(player, "BaitSaltGlowwormT3");
    check(missing.error == world::FishingError::baitNotInBag, "reject equipping bait not in bag");

    // Seed all 3 bait categories and switch between them
    fx.give_item(player, "BaitFreshFireflyT3", 2);
    fx.give_item(player, "BaitSaltGlowwormT3", 2);
    fx.give_item(player, "BaitFishT3", 2);

    const auto bFresh = fx.world->fishing().apply_bait(player, "BaitFreshFireflyT3");
    check(bFresh.ok() && bFresh.category == "FRESH WATER", "equip FRESH WATER bait");

    const auto bSalt = fx.world->fishing().apply_bait_by_crc(player, 0x10000002U);
    check(bSalt.ok() && bSalt.baitId == "BaitSaltGlowwormT3" && bSalt.category == "SALT WATER", "change to SALT WATER bait by CRC");

    const auto bSea = fx.world->fishing().apply_bait(player, "BaitFishT3");
    check(bSea.ok() && bSea.category == "SEAWEED", "change to SEAWEED bait");

    // Unequip with crc 0
    const auto uneq = fx.world->fishing().apply_bait_by_crc(player, 0);
    check(uneq.ok(), "unequip bait with crc 0");
    check(fx.world->fishing().session(player.characterId)->equippedBaitId.empty(), "equipped bait cleared");

    fx.world->fishing().close_bait_box(player);
    fx.world->fishing().exit_stance(player);
    check(fx.world->fishing().session(player.characterId)->phase == world::FishingPhase::none, "exited fishing stance");
}

// F3: Full Cast -> Bite -> Hook -> Reel -> Catch lifecycle (fish in bag, bait consumed, weight/length, XP & Standing).
void test_fishing_full_catch_lifecycle(const Options& opt) {
    FishingFixture fx(opt.workDirectory, "catch");
    world::Entity& player = fx.enter_player();
    fx.give_item(player, "BaitSaltGlowwormT3", 2);

    check(fx.world->fishing().enter_stance(player) == world::FishingError::none, "enter stance");
    check(fx.world->fishing().apply_bait(player, "BaitSaltGlowwormT3").ok(), "equip salt glowworm bait");

    const auto castRes = fx.world->fishing().cast(player, state::WorldPosition{7812.0F, 4100.0F, 118.0F}, 12.0F, "SaltWater_Deep");
    check(castRes.ok() && castRes.waterTypeId == "SaltWater_Deep", "cast into SaltWater_Deep");

    check(fx.world->fishing().trigger_bite(player) == world::FishingError::none, "open bite window");
    const auto hookRes = fx.world->fishing().hook(player);
    check(hookRes.ok(), "hook fish succeeds");
    check(hookRes.catchableId == "FishingBluefishMediumT1", "saltwater pool rolls saltwater fish");
    check(hookRes.weightLbs >= 10.0F && hookRes.weightLbs <= 20.0F, "weight within datasheet range");
    check(hookRes.lengthIn >= 14.0F && hookRes.lengthIn <= 24.0F, "length within datasheet range");

    check(fx.world->fishing().start_reeling(player) == world::FishingError::none, "enter reeling state");
    const auto catchRes = fx.world->fishing().complete_catch(player, /*territoryOverride=*/5);
    check(catchRes.ok(), "complete catch succeeds");
    check(catchRes.catchableId == "FishingBluefishMediumT1", "caught expected fish");
    check(catchRes.isPersonalBest, "first catch of species is personal best");
    check(catchRes.baitConsumed && catchRes.consumedBaitId == "BaitSaltGlowwormT3", "consumed 1 equipped bait");
    check(world::Inventory::count(player, "BaitSaltGlowwormT3") == 1, "bag bait count decremented 2 -> 1");
    check(world::Inventory::count(player, "FishingBluefishMediumT1") == 1, "caught fish granted to inventory");

    if (fx.progression.loaded()) {
        check(hookRes.fishingXpAwarded == 20, "vanilla hook awards +20 Fishing XP");
        check(catchRes.fishingXpAwarded == 110, "vanilla catch awards the catchable fishingXp (+110)");
        check(catchRes.characterXpAwarded == 80, "vanilla catch awards +80 Character XP");
        check(catchRes.territoryStandingAwarded == 75, "vanilla catch awards +75 Territory Standing");
    }
}

// F4: Phase 2 SoloTuning XP scaling (vanilla 1.0x vs boosted 2.0x).
void test_fishing_solo_tuning_scaling(const Options& opt) {
    FishingFixture fx(opt.workDirectory, "tuning");
    if (!fx.progression.loaded()) {
        return;
    }
    world::Entity& player = fx.enter_player();

    // Vanilla 1.0x catch
    check(fx.world->fishing().enter_stance(player) == world::FishingError::none, "enter stance");
    check(fx.world->fishing().cast(player, state::WorldPosition{7808.0F, 4100.0F, 120.0F}, 8.0F, "FreshWater_Shallow").ok(), "cast 1");
    check(fx.world->fishing().trigger_bite(player) == world::FishingError::none, "bite 1");
    const auto h1 = fx.world->fishing().hook(player);
    check(h1.ok() && h1.fishingXpAwarded == 20, "1.0x hook awards 20 Fishing XP");
    const auto c1 = fx.world->fishing().complete_catch(player, 5);
    check(c1.ok() && c1.fishingXpAwarded == 110 && c1.characterXpAwarded == 80, "1.0x catch awards catchable fishingXp 110 + 80 Char XP");

    // Boosted 2.0x SoloTuning catch
    world::SoloTuning boosted = fx.world->solo_tuning();
    boosted.preset = "custom";
    boosted.tradeSkillXpMultiplier = 2.0F;
    boosted.characterXpMultiplier = 2.0F;
    check(fx.world->set_solo_tuning(boosted), "apply 2.0x solo tuning");

    check(fx.world->fishing().cast(player, state::WorldPosition{7808.0F, 4100.0F, 120.0F}, 8.0F, "FreshWater_Shallow").ok(), "cast 2");
    check(fx.world->fishing().trigger_bite(player) == world::FishingError::none, "bite 2");
    const auto h2 = fx.world->fishing().hook(player);
    check(h2.ok() && h2.fishingXpAwarded == 40, "2.0x hook awards 40 Fishing XP");
    const auto c2 = fx.world->fishing().complete_catch(player, 5);
    check(c2.ok() && c2.fishingXpAwarded == 220 && c2.characterXpAwarded == 160, "2.0x catch awards 2x catchable fishingXp 220 + 160 Char XP");
}

// F5: Wire RPC encode/decode round-trips for all 8 build 22469132 FishingComponent RPCs.
void test_fishing_wire_rpc_roundtrip(const Options&) {
    namespace rep = server::rep;
    const std::uint64_t tgt = 0x1122334455667788ULL;
    const std::uint64_t ent = 0x8877665544332211ULL;

    // 3173 / 3175 header
    const auto hdrBytes = rep::fishing_header_body(tgt, ent);
    const auto hdr = rep::read_fishing_header(hdrBytes);
    check(hdr && hdr->target == tgt && hdr->entity == ent, "OpenBaitBox/CloseBaitBox header round-trip");

    // 2309 ApplyBait & 557 OnBaitDataReceived
    const auto baitBytes = rep::apply_bait_body(tgt, ent, 0xCAFEBABEU);
    const auto baitReq = rep::read_apply_bait_request(baitBytes);
    check(baitReq && baitReq->target == tgt && baitReq->entity == ent && baitReq->baitCrc == 0xCAFEBABEU, "ApplyBait round-trip");
    check(rep::bait_data_received_body(tgt, ent, 0xCAFEBABEU) == baitBytes, "OnBaitDataReceived matches ApplyBait layout");

    // 5339 OnFishingStateReceived
    const auto stateBytes = rep::fishing_state_body(tgt, ent, static_cast<std::uint16_t>(world::FishingPhase::hooked));
    const auto stateReq = rep::read_fishing_state_request(stateBytes);
    check(stateReq && stateReq->fishingState == static_cast<std::uint16_t>(world::FishingPhase::hooked), "OnFishingStateReceived round-trip");

    // 2444 OnBobberPositionReceived
    rep::BobberPositionMessage bob{tgt, ent, 7812.5F, 4100.25F, 118.75F, 0x20000002U};
    const auto bobDecoded = rep::read_bobber_position_body(rep::bobber_position_body(bob));
    check(bobDecoded && std::fabs(bobDecoded->bobberX - 7812.5F) < 1e-4F && bobDecoded->waterTypeCrc == 0x20000002U,
          "OnBobberPositionReceived round-trip");

    // 3172 OnFishingCatchDataReceived
    rep::FishingCatchDataMessage cd{tgt, ent, 0x50000002U, 0x30000002U, 1, 14.70F, 19.25F, 0};
    const auto cdDecoded = rep::read_fishing_catch_data_body(rep::fishing_catch_data_body(cd));
    check(cdDecoded && cdDecoded->catchableIdCrc == 0x50000002U && cdDecoded->behaviorIdCrc == 0x30000002U
              && cdDecoded->flags == 1 && std::fabs(cdDecoded->weightLbs - 14.70F) < 1e-3F
              && std::fabs(cdDecoded->lengthIn - 19.25F) < 1e-3F && cdDecoded->extraCount == 0,
          "OnFishingCatchDataReceived round-trip");

    // 5398 OnNotifyPersonalBest
    const auto pbBytes = rep::notify_personal_best_body(tgt, ent, 0x50000002U);
    const auto pbReq = rep::read_apply_bait_request(pbBytes);
    check(pbReq && pbReq->baitCrc == 0x50000002U, "OnNotifyPersonalBest round-trip");
}

} // namespace

std::vector<Case> fishing_cases() {
    return {
        {"fishing.live_gamedata", "Phase 3D: load extracted build 22469132 fishing-data.json", test_fishing_live_gamedata},
        {"fishing.bait_lifecycle", "Phase 3D: bait equip, change, unequip across FRESH WATER / SALT WATER / SEAWEED", test_fishing_bait_lifecycle},
        {"fishing.full_catch_lifecycle", "Phase 3D: Cast -> Bite -> Hook -> Reel -> Catch with bag grant, bait consume, XP & Standing", test_fishing_full_catch_lifecycle},
        {"fishing.solo_tuning_scaling", "Phase 3D: SoloTuning XP scaling on fishing catches (1.0x vanilla vs 2.0x boosted)", test_fishing_solo_tuning_scaling},
        {"fishing.wire_rpc_roundtrip", "Phase 3D: build 22469132 FishingComponent ServerFacet/ClientFacet wire RPC round-trips", test_fishing_wire_rpc_roundtrip},
    };
}

} // namespace soulwarden::backend::tests

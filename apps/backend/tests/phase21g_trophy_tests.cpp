// Phase 21G part A: housing trophy buffs on the server. The combat trophies (DMGVitalsCategory) add damage against the creatures of
// the matching family, the loot luck trophies (GlobalRollMod) are the numeric tag GlobalMod of the loot rolls, and the six season XP
// trophies (no status row in the data of this build, no season progression in this world) are a safe no-op.

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#include <array>
#include <cstdint>

#include "gamedata/ability_data.h"
#include "gamedata/housing_data.h"
#include "gamedata/item_catalog.h"
#include "gamedata/loot_tables.h"
#include "server/hub/wire.h"
#include "server/rep/states/state_codecs.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/passive_fixture.h"
#include "support/state_decoder.h"
#include "state/store.h"
#include "support/manual_clock.h"
#include "support/test_players.h"
#include "world/housing.h"
#include "world/rewards.h"
#include "world/statuses.h"
#include "world/world.h"

namespace soulwarden::backend::tests {
namespace {

using passive::PassiveShop;

std::filesystem::path live_gamedata(const char* file) {
    return std::filesystem::path(std::getenv("HOME") != nullptr ? std::getenv("HOME") : ".") / ".local/share/soulwarden/gamedata"
           / file;
}

world::StatusVerdict give_trophy(PassiveShop& shop, const char* id) {
    world::StatusApply how;
    how.permanent = true;
    how.source = world::StatusSource{world::StatusSourceKind::command, "housing-trophy", 0, 0};
    return shop.world().statuses().apply(*shop.character(), id, how);
}

bool near_ratio(float value, float expected) {
    return std::fabs(value - expected) <= 0.002F;
}

// P21G1: DMGVitalsCategory of the combat trophies on the hits of a player on a creature of the matching family.
void p21g1_trophy_family_damage(const Options&) {
    PassiveShop shop;
    check(shop.host.abilities.load(live_gamedata("ability-data.json").string()), "P21G1: the live ability-data.json loads");
    world::Entity* wolf = shop.wolf(2.0F);
    check(wolf != nullptr && wolf->creature.kind != nullptr, "P21G1: a test wolf spawns");
    const auto strike = [&]() {
        world::Entity* target = shop.world().creatures().find(wolf->id);
        const world::HitResult hit = shop.world().combat().strike_amount(*shop.character(), *target, 100.0F, "Slash", "a test strike");
        check(hit.verdict == world::HitVerdict::accepted, "P21G1: the test strike is accepted");
        return hit.damage.dealt;
    };
    const float base = strike();
    check(base > 0.0F, "P21G1: the strike without a trophy does damage");

    // The wolf is of the family Wildlife: the Ancient trophy (AncientGuardian) adds nothing.
    check(give_trophy(shop, "HousingDmgAncientsT3") == world::StatusVerdict::applied, "P21G1: the Ancient trophy status applies");
    check(near_ratio(strike() / base, 1.0F), "P21G1: the Ancient trophy adds nothing against a Wildlife creature");

    // Beast = Wildlife: +5 % at tier 3.
    check(give_trophy(shop, "HousingDmgBeastsT3") == world::StatusVerdict::applied, "P21G1: the Beast trophy status applies");
    const float beast = strike() / base;
    check(near_ratio(beast, 1.05F), "P21G1: the Beast trophy adds 5 % against a Wildlife creature (ratio " + std::to_string(beast) + ")");

    // The all-combat trophy names every family with '+': +5 % more.
    check(give_trophy(shop, "HousingDmg_AllCombatT3") == world::StatusVerdict::applied, "P21G1: the all-combat trophy status applies");
    const float both = strike() / base;
    check(near_ratio(both, 1.10F), "P21G1: the Beast and all-combat trophies add 10 % together (ratio " + std::to_string(both) + ")");

    // A creature of the family Lost: only the all-combat trophy matches.
    wolf = shop.world().creatures().find(wolf->id);
    auto* kind = const_cast<gamedata::CreatureKind*>(wolf->creature.kind);
    kind->family = "Lost";
    const float lost = strike() / base;
    check(near_ratio(lost, 1.05F), "P21G1: against a Lost creature only the all-combat trophy adds 5 % (ratio " + std::to_string(lost) + ")");
    kind->family = "AncientGuardian";
    const float ancient = strike() / base;
    check(near_ratio(ancient, 1.10F),
          "P21G1: against an AncientGuardian creature the Ancient and all-combat trophies add 10 % (ratio " + std::to_string(ancient) + ")");
    kind->family = "Wildlife";
}

// P21G2: GlobalRollMod of the loot luck trophies is the numeric tag GlobalMod of the loot rolls.
void p21g2_trophy_loot_luck(const Options&) {
    PassiveShop shop;
    check(shop.host.abilities.load(live_gamedata("ability-data.json").string()), "P21G2: the live ability-data.json loads");
    check(shop.host.loot.load(live_gamedata("loot-tables.json").string()), "P21G2: the live loot-tables.json loads");
    world::Rewards& rewards = shop.world().rewards();
    world::Entity& character = *shop.character();
    check(rewards.global_roll_mod(character) == 0U, "P21G2: no loot luck trophy: global roll modifier 0");
    check(give_trophy(shop, "HousingRollBonusGlobalT3") == world::StatusVerdict::applied, "P21G2: the loot luck trophy status applies");
    const std::uint32_t luck = rewards.global_roll_mod(character);
    check(luck == 150U, "P21G2: the tier 3 loot luck trophy gives GlobalRollMod 150 (got " + std::to_string(luck) + ")");

    // RabbitSeasonChestLoot: OR table, ClampMax, condition GlobalMod, one bucket at 99750 of 100000. ClampMax rolls from
    // min(bonus + 1, MaxRoll) to MaxRoll: with a bonus of 99750 or more the bucket is always reached, with 0 almost never.
    const std::optional<std::uint32_t> table = shop.host.loot.table_index("RabbitSeasonChestLoot");
    check(table.has_value(), "P21G2: the table RabbitSeasonChestLoot is in the loot data");
    const auto drops = [&](std::uint32_t mod) {
        world::LootContext roll;
        roll.characterLevel = 60;
        roll.creatureLevel = 60;
        roll.globalRollMod = mod;
        std::size_t count = 0;
        for (int index = 0; index < 400; ++index) {
            if (!rewards.roll_root(*table, roll).empty()) {
                ++count;
            }
        }
        return count;
    };
    const std::size_t without = drops(0);
    const std::size_t with = drops(99750);
    check(with == 400, "P21G2: with GlobalMod 99750 every roll of the GlobalMod table reaches its bucket (" + std::to_string(with) + "/400)");
    check(without < 100, "P21G2: with GlobalMod 0 few rolls reach the bucket (" + std::to_string(without) + "/400)");
}

// P21G3: the six season XP trophy statuses are a safe no-op.
void p21g3_season_xp_trophies_noop(const Options&) {
    PassiveShop shop;
    check(shop.host.abilities.load(live_gamedata("ability-data.json").string()), "P21G3: the live ability-data.json loads");
    world::Entity& character = *shop.character();
    const std::size_t before = character.statuses.size();
    for (const char* id : {"Season5_TrophySeasonXPBonus", "Season6_TrophySeasonXPBonus", "Season7_TrophySeasonXPBonus",
                           "Season8_TrophySeasonXPBonus", "Season9_TrophySeasonXPBonus", "Season10_TrophySeasonXPBonus"}) {
        check(shop.host.abilities.status(id) == nullptr, std::string("P21G3: ") + id + " has no status row in the data of this build");
        check(give_trophy(shop, id) == world::StatusVerdict::unknown, std::string("P21G3: ") + id + " is refused as unknown");
    }
    check(character.statuses.size() == before, "P21G3: the season XP trophies add no status to the character");
    check(shop.world().rewards().global_roll_mod(character) == 0U, "P21G3: the season XP trophies change no loot luck");
    world::Entity* wolf = shop.wolf(2.0F);
    const world::HitResult hit = shop.world().combat().strike_amount(character, *wolf, 100.0F, "Slash", "a test strike");
    check(hit.verdict == world::HitVerdict::accepted && hit.damage.dealt > 0.0F, "P21G3: hits still work after the season XP trophies");
    // A known trophy still applies next to them.
    check(give_trophy(shop, "HousingRollBonusGlobalT1") == world::StatusVerdict::applied, "P21G3: a known trophy status still applies");
}

} // namespace

// P21G4: 2768 PlayerHousingReplicatedState wire round-trip (player slot 6, owner only, empty ownedHouses).
Fragment decode_housing_state(std::uint32_t type, const server::hub::Bytes& data) {
    Fragment fragment;
    fragment.type = type;
    std::size_t position = 0;
    check(detail::read_state(data, position, fragment) && position == data.size(),
          "decode_housing_state consumes all bytes cleanly");
    return fragment;
}

void p21g4_player_housing_state_roundtrip(const Options&) {
    using namespace server::rep;
    world::Entity character;
    character.kind = world::EntityKind::player;
    character.characterId = "11111111-2222-3333-4444-555555555555";
    ManualClock clock;

    // Observer view emits nothing.
    check(encode_player_housing_state(character, View::observer, clock).empty(),
          "P21G4: 2768 PlayerHousing state is owner-only");

    // No house purchased, outside.
    const server::hub::Bytes b0 = encode_player_housing_state(character, View::owner, clock);
    const Fragment f0 = decode_housing_state(kTypePlayerHousingState, b0);
    check(f0.fields.at({0, 0}) == server::hub::Bytes{0x00}, "P21G4: hasPurchasedHouse=0 when no houses owned");
    check(f0.fields.at({0, 1}) == (server::hub::Bytes{0x00, 0x00, 0x00}),
          "P21G4: ownedHouses encodes full-form empty vector (changes=0, version has=0, count=0)");
    check(f0.fields.at({0, 3}) == server::hub::Bytes{0x00}, "P21G4: m_isWithinAPlot=0 when outside");
    check(f0.fields.at({0, 6}) == (server::hub::Bytes{0, 0, 0, 0, 0, 0, 0, 0}),
          "P21G4: m_phasedHouseDataEntityId=0 when outside");

    // Owns a house and is inside it with a spawned HouseData entity.
    state::HouseRow row;
    row.houseId = 42;
    character.houses.push_back(row);
    character.enteredHouseId = 42;
    character.houseDataEntityId = 0x0102030405060708ULL;
    const server::hub::Bytes b1 = encode_player_housing_state(character, View::owner, clock);
    const Fragment f1 = decode_housing_state(kTypePlayerHousingState, b1);
    check(f1.fields.at({0, 0}) == server::hub::Bytes{0x01}, "P21G4: hasPurchasedHouse=1 when owning a house");
    check(f1.fields.at({0, 3}) == server::hub::Bytes{0x01}, "P21G4: m_isWithinAPlot=1 when inside");
    check(f1.fields.at({0, 6}) == (server::hub::Bytes{0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08}),
          "P21G4: m_phasedHouseDataEntityId matches spawned HouseData entity id");
    server::hub::Reader ownerReader(f1.fields.at({0, 7}));
    const std::uint32_t ownerLen = ownerReader.size();
    const auto ownerSpan = ownerReader.raw(ownerLen);
    const std::string ownerStr(reinterpret_cast<const char*>(ownerSpan.data()), ownerSpan.size());
    check(ownerReader.ok() && ownerStr == character.characterId,
          "P21G4: m_phasedHouseOwnerCharacterId carries owner characterId");
}

// P21G5: 3663 HouseDataReplicatedState wire round-trip, quantization (round(m*4), clamp), quaternion, catalog index.
void p21g5_house_data_quantization_and_index(const Options&) {
    using namespace server::rep;
    // Quantization checks: 0.25 m step, rounding, negative two's complement, saturation clamp.
    check(quantize_house_position(0.0F) == 0x0000U, "P21G5: quantize 0.0 m -> 0");
    check(quantize_house_position(1.25F) == 5U, "P21G5: quantize 1.25 m -> 5");
    check(quantize_house_position(-2.5F) == static_cast<std::uint16_t>(static_cast<std::int16_t>(-10)),
          "P21G5: quantize -2.5 m -> -10 (0xFFF6)");
    check(quantize_house_position(10000.0F) == 0x7FFFU, "P21G5: quantize +10000 m clamps to 0x7FFF");
    check(quantize_house_position(-10000.0F) == 0x8000U, "P21G5: quantize -10000 m clamps to 0x8000");

    // Compressed quaternion identity = 0x6E (1 byte).
    server::hub::Writer qw;
    write_compressed_quaternion(qw, 0.0F, 0.0F, 0.0F, 1.0F);
    check(qw.data() == server::hub::Bytes{0x6E}, "P21G5: identity quaternion encodes as 0x6E");

    // ItemCatalog index mapping for live housing items.
    gamedata::ItemCatalog catalog;
    gamedata::HousingData housingData;
    check(catalog.load(live_gamedata("item-catalog.json").string()), "P21G5: live item-catalog.json loads");
    check(housingData.load(live_gamedata("housing-data.json").string()), "P21G5: live housing-data.json loads");
    check(!housingData.items().empty(), "P21G5: housing-data.json has items");
    std::uint32_t sampleIndex = 0;
    for (const gamedata::HousingItemRow& item : housingData.items()) {
        const gamedata::ItemDefinition* def = catalog.find(item.id);
        check(def != nullptr && def->index >= 45534U && def->index <= 46631U,
              "P21G5: housing item " + item.id + " maps into catalog HouseItems range");
        if (sampleIndex == 0) {
            sampleIndex = def->index;
        }
    }

    // Encode 3663 with two placed items and decode via state_decoder.
    world::Entity houseEnt;
    houseEnt.kind = world::EntityKind::object;
    houseEnt.object.houseDataEntity = true;
    houseEnt.object.houseDataItems.push_back(world::HouseDataItemSnapshot{1.5F, -0.75F, 2.0F, 0.0F, 0.0F, 0.0F, 1.0F, sampleIndex, 0U});
    houseEnt.object.houseDataItems.push_back(
        world::HouseDataItemSnapshot{0.0F, 0.0F, 0.0F, 0.0F, 0.0F, 0.70710677F, 0.70710677F, sampleIndex + 1U, 0U});

    ManualClock clock;
    const server::hub::Bytes encoded = encode_house_data_state(houseEnt, View::observer, clock);
    const Fragment decoded = decode_housing_state(kTypeHouseDataState, encoded);
    const server::hub::Bytes& field0 = decoded.fields.at({0, 0});
    server::hub::Reader r(field0);
    check(r.size() == 0U && r.u8() == 0U && r.size() == 2U, "P21G5: 3663 full-form header has changes=0, has=0, count=2");
    check(r.u16() == 6U && r.u16() == static_cast<std::uint16_t>(static_cast<std::int16_t>(-3)) && r.u16() == 8U,
          "P21G5: item 0 quantized position matches (1.5, -0.75, 2.0)");
    check(r.u8() == 0x6EU, "P21G5: item 0 rotation is identity 0x6E");
    check(r.u32() == sampleIndex && r.u8() == 0U, "P21G5: item 0 itemIndex and state=0 match");
    // Item 1: 90 deg yaw quaternion (0, 0, sin 45, cos 45).
    check(r.u16() == 0U && r.u16() == 0U && r.u16() == 0U, "P21G5: item 1 origin position is 0,0,0");
    const std::uint8_t qh1 = r.u8();
    const unsigned largest1 = (qh1 >> 5U) & 3U;
    for (unsigned axis = 0; axis < 4; ++axis) {
        if (axis != largest1 && ((qh1 >> (1U + axis)) & 1U) == 0) {
            (void)r.u8();
        }
    }
    check(r.u32() == sampleIndex + 1U && r.u8() == 0U && r.ok() && r.position() == field0.size(),
          "P21G5: item 1 itemIndex, state=0, and exact byte length match");
}

// P21G6: HouseData entity spawn on EnterPlot, metadata asset/sub, slot 1, re-send on place/move/remove, despawn on exit/disconnect, and kGroupDataSlot == 1.
void p21g6_house_data_lifecycle_and_group_slot(const Options&) {
    using namespace server::rep;
    check(kGroupDataSlot == 1U, "P21G6: kGroupDataSlot is 1 per slices/groups/groupgde.dynamicslice");
    check(kHouseDataSlot == 1U && kPlayerHousingSlot == 6U, "P21G6: HouseData slot=1 and PlayerHousing slot=6");

    gamedata::ItemCatalog catalog;
    gamedata::HousingData housingData;
    check(catalog.load(live_gamedata("item-catalog.json").string()), "P21G6: live item-catalog.json loads");
    check(housingData.load(live_gamedata("housing-data.json").string()), "P21G6: live housing-data.json loads");

    state::Store store;
    check(store.open(":memory:"), "P21G6: open in-memory store");
    ManualClock clock;
    world::WorldOptions worldOpts;
    worldOpts.itemCatalog = &catalog;
    worldOpts.housingData = &housingData;
    gamedata::AppearanceTables appearances;
    world::World world(clock, store, appearances, worldOpts);

    struct NullSink : world::SessionSink {
        void character_lost(world::LostCause) override {}
    } sink;
    const std::string cid = "p21g6-homeowner";
    const Player player = add_player(store, "7656119800021901", "Homeowner", cid, "Homeowner",
                                     state::WorldPosition{100.0F, 100.0F, 10.0F});
    check(store.set_currency(cid, state::kCurrencyCoin, 5000000ULL), "P21G6: seed coin");
    const auto entered = world.enter(1, sink, cid, player.account.personaId);
    check(entered.entity != nullptr, "P21G6: enter player");
    world::Entity& ch = *entered.entity;

    // Pick a real housing item from housing-data.json and put it in the bag.
    std::string testItemId;
    std::uint32_t expectedIndex = 0;
    for (const gamedata::HousingItemRow& it : housingData.items()) {
        if (!it.isTrophy) {
            if (const auto* def = catalog.find(it.id); def != nullptr && def->index > 0) {
                testItemId = it.id;
                expectedIndex = def->index;
                break;
            }
        }
    }
    check(!testItemId.empty(), "P21G6: found a live housing decoration item in catalog");
    {
        world::QuestItemAction give;
        give.give = true;
        give.item.itemId = testItemId;
        give.item.quantity = 1;
        auto plan = world.inventory().plan_quest_items(ch.characterId, {give}, nullptr);
        check(plan.ok(), "P21G6: plan give housing item");
        state::Store::Batch b(store);
        check(b.open() && world.inventory().write(plan, std::nullopt) && b.commit(), "P21G6: persist housing item");
        (void)world.inventory().finish(plan, "P21G6 give");
    }

    // Buy house -> spawns HouseData entity with housedatamaster asset & sub 2.
    const auto bought = world.housing().buy_house(ch, "plot_test_1", 1, "Windsward", 1, ch.position);
    check(bought.ok() && ch.enteredHouseId == bought.house.houseId && ch.houseDataEntityId != 0,
          "P21G6: buy_house spawns HouseData entity");

    // Exit -> despawns HouseData entity and clears houseDataEntityId.
    const world::EntityId firstEid = ch.houseDataEntityId;
    world.housing().exit_house(ch);
    check(ch.enteredHouseId == 0 && ch.houseDataEntityId == 0 && world.find(firstEid) == nullptr,
          "P21G6: exit_house despawns HouseData entity");

    // EnterPlot -> spawns a fresh HouseData entity with expected metadata asset/sub and slot 1 codec.
    check(world.housing().enter_house(ch, bought.house.houseId) == world::HousingError::none,
          "P21G6: enter_house succeeds");
    const world::EntityId hdId = ch.houseDataEntityId;
    const world::Entity* hdEnt = world.find(hdId);
    check(hdEnt != nullptr && hdEnt->kind == world::EntityKind::object && hdEnt->object.houseDataEntity,
          "P21G6: HouseData entity exists in world after enter_house");
    const std::array<std::uint8_t, 16> expectedAsset{
        0x90, 0x1E, 0x86, 0xD0, 0x93, 0xA2, 0x5F, 0x4B, 0xBF, 0xE7, 0x6F, 0x0B, 0x3C, 0xEF, 0x35, 0x4B};
    check(hdEnt->object.asset == expectedAsset && hdEnt->object.subId == 2U,
          "P21G6: HouseData metadata uses housedatamaster asset 901E86D093A25F4BBFE76F0B3CEF354B sub 2");

    // Place -> revision bumps and 3663 carries itemIndex.
    const world::Revision rev0 = hdEnt->changed.at(world::ComponentKey::houseData);
    const auto placed = world.housing().place_item(ch, bought.house.houseId, testItemId, 2.25F, -1.0F, 0.5F, 0, 0, 0, 1);
    check(placed.ok(), "P21G6: place_item succeeds");
    const world::Revision rev1 = hdEnt->changed.at(world::ComponentKey::houseData);
    check(rev1 > rev0 && hdEnt->object.houseDataItems.size() == 1U && hdEnt->object.houseDataItems[0].itemIndex == expectedIndex,
          "P21G6: place_item updates HouseData entity and touches 3663");

    // Move -> revision bumps and position updates.
    check(world.housing().move_item(ch, bought.house.houseId, placed.item.instanceId, 4.0F, 1.5F, 0.0F, 0, 0, 0, 1)
              == world::HousingError::none,
          "P21G6: move_item succeeds");
    const world::Revision rev2 = hdEnt->changed.at(world::ComponentKey::houseData);
    check(rev2 > rev1 && hdEnt->object.houseDataItems[0].posX == 4.0F, "P21G6: move_item touches 3663 with new position");

    // Remove -> revision bumps and items empty.
    const auto removed = world.housing().remove_item(ch, bought.house.houseId, placed.item.instanceId);
    check(removed.ok(), "P21G6: remove_item succeeds");
    const world::Revision rev3 = hdEnt->changed.at(world::ComponentKey::houseData);
    check(rev3 > rev2 && hdEnt->object.houseDataItems.empty(), "P21G6: remove_item touches 3663 with empty list");

    // Disconnect -> despawns HouseData entity.
    check(world.leave(1), "P21G6: disconnect succeeds");
    check(world.find(hdId) == nullptr, "P21G6: disconnect despawns HouseData entity");
}

std::vector<Case> phase21g_trophy_cases() {
    return {
        {"P21G1", "Housing combat trophies (DMGVitalsCategory) add damage against creatures of the matching family", p21g1_trophy_family_damage},
        {"P21G2", "Housing loot luck trophies (GlobalRollMod) are the numeric tag GlobalMod of the loot rolls", p21g2_trophy_loot_luck},
        {"P21G3", "The six season XP trophy statuses are a safe no-op", p21g3_season_xp_trophies_noop},
        {"P21G4", "Phase 21G part B: 2768 PlayerHousingReplicatedState wire round-trip (slot 6, owner-only, empty ownedHouses)", p21g4_player_housing_state_roundtrip},
        {"P21G5", "Phase 21G part B: 3663 HouseDataReplicatedState wire round-trip, quantization, quaternion, and ItemCatalog index", p21g5_house_data_quantization_and_index},
        {"P21G6", "Phase 21G part B: HouseData entity spawn/sync/despawn lifecycle and kGroupDataSlot == 1", p21g6_house_data_lifecycle_and_group_slot},
    };
}

} // namespace soulwarden::backend::tests

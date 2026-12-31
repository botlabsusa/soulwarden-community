// Phase 8A: the other nine heartrunes, the Gypsum Kiln and Trade Skill Aptitude loops, and the 23 h elite chest lockouts.
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#include <sqlite3.h>

#include "state/store.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/chest_fixture.h"
#include "support/crafting_fixture.h"
#include "support/shop_fixture.h"
#include "world/chests.h"
#include "world/runes.h"
#include "world/skills.h"
#include "world/solo_tuning.h"

namespace soulwarden::backend::tests {
namespace {

std::string public_game_data_dir() {
    if (const char* dir = std::getenv("SOULWARDEN_GAMEDATA_DIR"); dir != nullptr && dir[0] != '\0') {
        return dir;
    }
    const char* home = std::getenv("HOME");
    return (std::filesystem::path(home != nullptr ? home : ".") / ".local/share/soulwarden/gamedata").string();
}

using namespace std::chrono_literals;

const std::string kGameData = public_game_data_dir() + "/";

bool has_status(const world::Entity& entity, const char* id) {
    return std::any_of(entity.statuses.begin(), entity.statuses.end(), [&](const world::ActiveStatus& status) { return status.status == id; });
}

std::uint32_t bag_of(const world::Entity& entity, const std::string& itemId) {
    std::uint32_t count = 0;
    for (const world::BagSlot& slot : entity.bag.slots) {
        if (slot.item && slot.item->itemId == itemId) {
            count += slot.item->quantity;
        }
    }
    return count;
}

void install_rune_data(shop::Shop& shop) {
    const char* items[] = {"RuneDetonateT1",   "RuneBileBombT1",  "RuneCannonBlastT1", "RuneGraspingVinesT1", "RuneHereticsFallT1",
                           "RuneStoneFormT1",  "RuneFireStormT1", "RuneSandwormT1",    "RuneBeastModeT1",     "RuneSpinningSwordsT1"};
    const char* abilities[] = {"Ability_Rune_Detonate",     "Ability_Rune_BileBomb",    "Ability_Rune_CannonBlast", "Ability_Rune_GraspingVines",
                               "Ability_Rune_HereticsFall", "Ability_Rune_StoneForm",   "Ability_Rune_FireStorm",   "Ability_Rune_Sandworm",
                               "Ability_Rune_BeastMode",    "Ability_Rune_SpinningSwords"};
    std::vector<gamedata::ItemDefinition> catalog = shop::shop_catalog();
    gamedata::CombatData combat = shop.host.combat.data();
    gamedata::PerkTables perks = shop.host.perks.tables();
    gamedata::WeaponRow base = combat.weapons[2];
    for (std::size_t i = 0; i < 10; ++i) {
        catalog.push_back(shop::definition(items[i], "Weapon", "HeartGem", 3, 500, 500));
        gamedata::WeaponRow weapon = base;
        weapon.id = items[i];
        const std::uint32_t index = static_cast<std::uint32_t>(combat.weapons.size());
        combat.weapons.push_back(weapon);
        std::string key = items[i];
        for (char& c : key) {
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        combat.items[key] = index;
        perks.runes[key] = {abilities[i]};
    }
    const char* rows[] = {"Rune_BileBomb_Projectile", "Rune_CannonBlast_Projectile", "Rune_CannonBlast_Projectile_Dominator",
                          "Rune_CannonBlast_Projectile_Greater", "Rune_CannonBlast_Projectile_Survivor", "Rune_GraspingVines",
                          "Rune_HereticFall_AoE", "Rune_HereticFall_AoE_Dominator", "Rune_StoneForm_Dominator_AoE", "Rune_FireStorm_AOE",
                          "Rune_FireStorm_AOE_Dominator", "Rune_Sandworm", "Rune_Sandworm_Chomp", "Rune_BeastMode_Activate",
                          "Rune_BeastMode_Deactivate", "Rune_SpinningSwords", "Rune_SpinningSwords_Dominator"};
    gamedata::DamageRow row = combat.damageRows[0];
    row.attackCharge = 0.0F;
    for (const char* id : rows) {
        row.id = id;
        combat.damageRows.push_back(row);
    }
    check(shop.host.combat.set(std::move(combat)), "setup: the combat tables with the heartrune rows");
    check(shop.host.perks.load(std::string(kGameData) + "perk-data.json"), "setup: the extracted perk data with the ten heartrunes");
    (void)perks;
    shop.host.catalog.set(std::move(catalog));
    check(shop.host.abilities.load(std::string(kGameData) + "ability-data.json"), "setup: the extracted ability data (rune statuses and spells)");
}

void equip_rune(shop::Shop& shop, const char* item) {
    (void)shop.world().inventory().unequip(shop::kCharacterA, world::paperdoll::kHeartRune);
    world::GiveOptions options;
    options.gearScore = 500;
    const world::ItemResult given = shop.world().inventory().give(shop::kCharacterA, item, 1, options);
    check(given.ok() && !given.slots.empty(), std::string("setup: give ") + item);
    const world::ItemResult worn = shop.world().inventory().equip(shop::kCharacterA, given.slots.front(), world::paperdoll::kHeartRune);
    check(worn.ok(), std::string("setup: equip ") + item);
}

void heartrunes(const Options&) {
    shop::Shop shop;
    install_rune_data(shop);
    shop.character()->look = 0.0F;
    check(shop.wear("TestHammer", world::paperdoll::kMainHand1).ok(), "setup: a hammer in the hand");

    struct Expect {
        const char* item;
        world::RuneFamily family;
    };
    const Expect families[] = {{"RuneDetonateT1", world::RuneFamily::detonate},
                               {"RuneBileBombT1", world::RuneFamily::bileBomb},
                               {"RuneCannonBlastT1", world::RuneFamily::cannonBlast},
                               {"RuneGraspingVinesT1", world::RuneFamily::graspingVines},
                               {"RuneHereticsFallT1", world::RuneFamily::hereticsFall},
                               {"RuneStoneFormT1", world::RuneFamily::stoneForm},
                               {"RuneFireStormT1", world::RuneFamily::fireStorm},
                               {"RuneSandwormT1", world::RuneFamily::sandworm},
                               {"RuneBeastModeT1", world::RuneFamily::beastMode},
                               {"RuneSpinningSwordsT1", world::RuneFamily::spinningSwords}};
    for (const Expect& expect : families) {
        equip_rune(shop, expect.item);
        check(shop.world().runes().equipped_family(*shop.character()) == expect.family,
              std::string("the equipped family of ") + expect.item + " is " + world::rune_family_text(expect.family));
    }

    equip_rune(shop, "RuneBileBombT1");
    world::Entity* north = shop.wolf(0.0F, 3.0F);
    const world::EntityId northId = north->id;
    (void)shop.world().runes().set_charge(shop::kCharacterA, 0.0F);
    (void)shop.strike(*shop.world().creatures().find(northId), "Test_Light");
    check(shop.world().runes().percent_of(shop::kCharacterA) > 0.0F, "Bile Bomb: a hit gives charge (the charge rules are shared)");
    check(shop.world().runes().activate_character(shop::kCharacterA) == world::RuneVerdict::notFull, "Bile Bomb: G before full charge does nothing");

    auto activate = [&](const char* item) {
        equip_rune(shop, item);
        shop.character()->look = 0.0F;
        (void)shop.world().runes().set_charge(shop::kCharacterA, 100.0F);
        return shop.world().runes().activate_character(shop::kCharacterA);
    };
    auto health = [&](world::EntityId id) {
        world::Entity* e = shop.world().creatures().find(id);
        return e != nullptr ? e->vitals.health : 0.0F;
    };

    float before = health(northId);
    check(activate("RuneBileBombT1") == world::RuneVerdict::activated && shop.world().runes().percent_of(shop::kCharacterA) == 0.0F,
          "Bile Bomb: full charge activates and the charge goes to 0");
    check(health(northId) < before, "Bile Bomb: the creature 3 m north takes damage");

    before = health(northId);
    check(activate("RuneCannonBlastT1") == world::RuneVerdict::activated, "Cannon Blast: activates");
    check(health(northId) < before, "Cannon Blast: the creature in front takes the cannonball");

    before = health(northId);
    check(activate("RuneGraspingVinesT1") == world::RuneVerdict::activated, "Grasping Vines: activates");
    check(health(northId) < before, "Grasping Vines: the creature near the character takes damage");

    before = health(northId);
    check(activate("RuneHereticsFallT1") == world::RuneVerdict::activated, "Dark Ascent: activates");
    check(health(northId) < before, "Dark Ascent: the slam hurts the creature near the character");

    check(activate("RuneStoneFormT1") == world::RuneVerdict::activated, "Stoneform: activates");
    check(has_status(*shop.character(), "Rune_StoneForm"), "Stoneform: the caster has the Stoneform status");
    shop.pass(5.0F);

    before = health(northId);
    check(activate("RuneFireStormT1") == world::RuneVerdict::activated, "Fire Storm: activates");
    check(health(northId) < before, "Fire Storm: the tornado corridor hurts the creature to the north");
    check(has_status(*shop.character(), "Rune_FireStorm_Empower"), "Fire Storm: the caster gains Empower");

    before = health(northId);
    check(activate("RuneSandwormT1") == world::RuneVerdict::activated, "The Devourer: activates");
    check(health(northId) < before, "The Devourer: the summon hurts the creature in front");
    check(has_status(*shop.character(), "Status_Rune_Sandworm_Uninterruptible"), "The Devourer: the caster has Grit");

    before = health(northId);
    check(activate("RuneBeastModeT1") == world::RuneVerdict::activated, "Primal Fury: activates");
    check(health(northId) < before && has_status(*shop.character(), "Status_Rune_BeastMode"), "Primal Fury: 3 m stagger damage and the beast status");
    before = health(northId);
    check(shop.world().runes().activate_character(shop::kCharacterA) == world::RuneVerdict::activated, "Primal Fury: G again ends the beast early");
    check(!has_status(*shop.character(), "Status_Rune_BeastMode") && health(northId) < before, "Primal Fury: the end removes the beast and hits within 3 m");

    const std::uint64_t pulsesBefore = shop.world().runes().counts().pulses;
    before = health(northId);
    check(activate("RuneSpinningSwordsT1") == world::RuneVerdict::activated, "Phantom Blades: activates");
    const float afterFirst = health(northId);
    check(afterFirst < before, "Phantom Blades: the first pulse hurts the creature within 4 m");
    shop.pass(7.5F);
    const std::uint64_t pulses = shop.world().runes().counts().pulses - pulsesBefore;
    check(pulses == 10 && health(northId) < afterFirst, "Phantom Blades: 10 pulses over 7 s (one at the activation and nine every 0.7 s)");
    shop.pass(2.0F);
    check(shop.world().runes().counts().pulses - pulsesBefore == 10, "Phantom Blades: no pulse after 7 s");

    check(activate("RuneDetonateT1") == world::RuneVerdict::activated, "Detonate: still activates");
}

void gypsum_kiln(const Options&) {
    using crafting::Crafter;
    Crafter shop(false, false);
    check(shop.host.progression.load(std::string(kGameData) + "progression-tables.json"), "setup: the extracted progression tables");
    check(shop.host.catalog.load(std::string(kGameData) + "item-catalog.json"), "setup: the extracted item catalog");
    check(shop.host.crafting.load(kGameData), "setup: the extracted crafting data");
    stations::StationParts parts = stations::station_parts();
    parts.templates[0].assembly = gamedata::InteractionAssembly{"GypsumStation1", true, stations::kFunctional, stations::kAssemblyComponent, true};
    check(stations::set_stations(shop.host.interactions, std::move(parts)), "setup: the station is a Gypsum Kiln (GypsumStation1)");
    shop.enter(false);

    const gamedata::CraftingData& data = shop.host.crafting;
    const gamedata::Recipe* orb = data.recipe(gamedata::item_id_crc("GypsumOrbBlack"));
    const gamedata::Recipe* cast = data.recipe(gamedata::item_id_crc("CastGypsum_DarkMatter"));
    const gamedata::Recipe* spores = data.recipe(gamedata::item_id_crc("GypsumOrbSpores"));
    check(orb != nullptr && cast != nullptr && spores != nullptr, "the kiln recipes GypsumOrbBlack, GypsumOrbSpores, and CastGypsum_DarkMatter are in the data");
    if (orb == nullptr || cast == nullptr || spores == nullptr) {
        return;
    }
    check(orb->cooldownSeconds == 0 && orb->cooldownQuantity > 0, "GypsumOrbBlack: cooldownSeconds 0 with cooldownQuantity > 0");
    check(spores->cooldownSeconds == 86400 && spores->cooldownQuantity == 1, "GypsumOrbSpores: the daily 86,400 s cooldown");
    check(cast->cooldownSeconds == 604800 && cast->expansion == "Expansion2023", "CastGypsum_DarkMatter: the weekly 604,800 s cooldown, Expansion2023");

    std::size_t expansionRecipes = 0;
    std::size_t zeroSecond = 0;
    for (const gamedata::Recipe& recipe : data.recipes()) {
        if (recipe.expansion == "Expansion2023") {
            ++expansionRecipes;
        }
        if (recipe.cooldownSeconds == 0 && recipe.cooldownQuantity > 0) {
            ++zeroSecond;
        }
    }
    note("Expansion2023 recipes " + std::to_string(expansionRecipes) + ", zero-second cooldown recipes " + std::to_string(zeroSecond));
    check(expansionRecipes > 0 && zeroSecond >= 9, "the data has Expansion2023 recipes and at least 9 zero-second cooldown recipes");

    shop.host.world.inventory().set_coin(crafting::kCharacterA, 100000000);
    shop.give(crafting::kCharacterA, "GypsumBlack", 60);
    shop.give(crafting::kCharacterA, "GypsumOrb", 60);
    for (const char* item : {"AngryEarthSporesT1", "BeastSporesT1", "AncientSporesT1", "EliteAngryEarthSporesT1", "EliteBeastSporesT1"}) {
        shop.give(crafting::kCharacterA, item, 40);
    }

    const world::CraftPreview castPreview = shop.crafting().preview(crafting::kCharacterA, "CastGypsum_DarkMatter", 1);
    check(castPreview.verdict != world::CraftVerdict::expansion && castPreview.verdict != world::CraftVerdict::unsupported,
          "CastGypsum_DarkMatter (Expansion2023) is neither refused for the expansion nor unsupported when the expansion is owned");
    const world::CraftPreview orbPreview = shop.crafting().preview(crafting::kCharacterA, "GypsumOrbBlack", 3);
    check(orbPreview.verdict != world::CraftVerdict::unsupported && orbPreview.verdict != world::CraftVerdict::cooldown,
          "GypsumOrbBlack: a batch of 3 is supported and not refused by a cooldown");

    shop.use_station(shop.clientA);
    auto craftBatch = [&](const char* recipe, std::uint32_t quantity, std::vector<crafting::Entry> entries) {
        shop.craft(shop.clientA, crafting::kCharacterA, recipe, quantity, entries);
        for (std::uint32_t i = 0; i < quantity + 2; ++i) {
            shop.finish();
        }
    };

    // Orb batches with a 0-second cooldown: two batches in a row.
    craftBatch("GypsumOrbBlack", 3, {crafting::entry("GypsumBlack", 3)});
    const std::uint32_t afterFirst = shop.count(crafting::kCharacterA, "GypsumOrb");
    check(afterFirst == 63 && shop.count(crafting::kCharacterA, "GypsumBlack") == 51, "GypsumOrbBlack: a batch of 3 at the kiln gives 3 Gypsum Orbs and uses 9 GypsumBlack");
    craftBatch("GypsumOrbBlack", 4, {crafting::entry("GypsumBlack", 3)});
    check(shop.count(crafting::kCharacterA, "GypsumOrb") == 67 && shop.count(crafting::kCharacterA, "GypsumBlack") == 39,
          "GypsumOrbBlack: a second batch of 4 right after the first is not blocked (no 0-second window)");

    // Sporecraft orb: once per day.
    craftBatch("GypsumOrbSpores", 1, {crafting::entry("AngryEarthSporesT1", 10), crafting::entry("BeastSporesT1", 7), crafting::entry("AncientSporesT1", 5),
                                      crafting::entry("EliteAngryEarthSporesT1", 3), crafting::entry("EliteBeastSporesT1", 1)});
    check(shop.count(crafting::kCharacterA, "GypsumOrb") == 68, "GypsumOrbSpores: the daily spore orb is crafted once");
    craftBatch("GypsumOrbSpores", 1, {crafting::entry("AngryEarthSporesT1", 10), crafting::entry("BeastSporesT1", 7), crafting::entry("AncientSporesT1", 5),
                                      crafting::entry("EliteAngryEarthSporesT1", 3), crafting::entry("EliteBeastSporesT1", 1)});
    check(shop.count(crafting::kCharacterA, "GypsumOrb") == 68, "GypsumOrbSpores: a second craft inside 24 h is refused by the cooldown");
    world::CraftPreview sporePreview = shop.crafting().preview(crafting::kCharacterA, "GypsumOrbSpores", 1);
    check(sporePreview.cooldownLeft.has_value() && *sporePreview.cooldownLeft == 0 && sporePreview.cooldownSeconds > 86000.0
              && sporePreview.cooldownSeconds <= 86400.0,
          "GypsumOrbSpores: 0 crafts left, about 86,400 s to the end (multiplier 1.0)");

    // Weekly Dark Matter cast.
    const std::uint32_t castsBefore = shop.count(crafting::kCharacterA, "CastGypsum_DarkMatter");
    craftBatch("CastGypsum_DarkMatter", 1, {crafting::entry("GypsumOrb", 20)});
    check(shop.count(crafting::kCharacterA, "CastGypsum_DarkMatter") == castsBefore + 1 && shop.count(crafting::kCharacterA, "GypsumOrb") == 48,
          "CastGypsum_DarkMatter: 20 Gypsum Orbs make the weekly cast");
    craftBatch("CastGypsum_DarkMatter", 1, {crafting::entry("GypsumOrb", 20)});
    check(shop.count(crafting::kCharacterA, "CastGypsum_DarkMatter") == castsBefore + 1, "CastGypsum_DarkMatter: a second cast inside the week is refused");

    // Solo multiplier 0.5 halves the timed windows. The cast window started at 1.0, so end it and start a new one at 0.5.
    world::SoloTuning tuning = shop.host.world.solo_tuning();
    tuning.craftCooldownMultiplier = 0.5F;
    check(shop.host.world.set_solo_tuning(tuning), "setup: craftCooldownMultiplier 0.5");
    (void)shop.crafting().set_cooldown(crafting::kCharacterA, "CastGypsum_DarkMatter", 0, 0.0);
    craftBatch("CastGypsum_DarkMatter", 1, {crafting::entry("GypsumOrb", 20)});
    const world::CraftPreview halfPreview = shop.crafting().preview(crafting::kCharacterA, "CastGypsum_DarkMatter", 1);
    check(shop.count(crafting::kCharacterA, "CastGypsum_DarkMatter") == castsBefore + 2 && halfPreview.cooldownSeconds > 302000.0
              && halfPreview.cooldownSeconds <= 302400.0,
          "craftCooldownMultiplier 0.5: a new weekly cast window is 302,400 s (half of 604,800 s)");
    shop.give(crafting::kCharacterA, "GypsumBlue", 5);
    craftBatch("GypsumOrbBlue", 1, {crafting::entry("GypsumBlue", 1)});
    check(shop.count(crafting::kCharacterA, "GypsumOrb") == 29, "GypsumOrbBlue: a 0-second orb recipe still crafts with the multiplier 0.5");

    // Multiplier 0 removes timed cooldowns.
    tuning.craftCooldownMultiplier = 0.0F;
    check(shop.host.world.set_solo_tuning(tuning), "setup: craftCooldownMultiplier 0");
    craftBatch("GypsumOrbSpores", 1, {crafting::entry("AngryEarthSporesT1", 10), crafting::entry("BeastSporesT1", 7), crafting::entry("AncientSporesT1", 5),
                                      crafting::entry("EliteAngryEarthSporesT1", 3), crafting::entry("EliteBeastSporesT1", 1)});
    check(shop.count(crafting::kCharacterA, "GypsumOrb") == 30, "craftCooldownMultiplier 0: the daily spore orb crafts again inside its window");
}

void aptitude(const Options& options) {
    std::filesystem::create_directories(options.workDirectory);
    const auto path = options.workDirectory / "phase8a-aptitude.sqlite3";
    std::filesystem::remove(path);
    chests::ChestShop shop(path.string());
    check(shop.host.progression.load(std::string(kGameData) + "progression-tables.json"), "setup: the extracted progression tables");
    check(shop.host.catalog.load(std::string(kGameData) + "item-catalog.json"), "setup: the extracted item catalog");
    shop.enter();
    world::Skills& skills = shop.host.world.skills();
    const gamedata::ProgressionRow* mining = shop.host.progression.progression("Mining");
    check(mining != nullptr, "setup: Mining");
    if (mining == nullptr) {
        return;
    }
    const std::uint32_t cap = shop.host.progression.rank_cap(*mining);
    check(cap == 250, "Mining rank cap is 250 with the expansion");
    check(skills.set_rank(chests::kCharacterA, "Mining", gamedata::ProgressionKind::tradeSkill, cap, 0).ok(), "setup: Mining at rank 250");
    const std::uint64_t notch = mining->ranks.experience[cap];
    check(notch > 0, "the post-cap experience of Mining is in the table");

    world::SkillResult r = skills.add_experience(chests::kCharacterA, "Mining", notch, false);
    state::AptitudeRow row = skills.aptitude_of(chests::kCharacterA, "Mining");
    world::Entity* a = shop.entity(chests::kCharacterA);
    check(r.ok() && row.aptitudeNotch == 1 && row.aptitudeLevel == 0 && bag_of(*a, "RewardPostCapMiningT1") == 1,
          "1/3: one notch gives RewardPostCapMiningT1 and notch 1");
    check(bag_of(*a, "GypsumGreen") == 1, "1/3: Emerald Gypsum");
    r = skills.add_experience(chests::kCharacterA, "Mining", notch, false);
    row = skills.aptitude_of(chests::kCharacterA, "Mining");
    check(r.ok() && row.aptitudeNotch == 2 && bag_of(*a, "RewardPostCapMiningT2") == 1 && bag_of(*a, "GypsumGreen") == 2,
          "2/3: RewardPostCapMiningT2 and the second Emerald Gypsum");
    r = skills.add_experience(chests::kCharacterA, "Mining", notch, false);
    row = skills.aptitude_of(chests::kCharacterA, "Mining");
    check(r.ok() && row.aptitudeNotch == 0 && row.aptitudeLevel == 1 && bag_of(*a, "RewardPostCapMiningT3") == 1,
          "3/3: RewardPostCapMiningT3, the notch returns to 0, and the aptitude level is 1");
    check(bag_of(*a, "GypsumGreen") == 2, "the Emerald Gypsum daily cap of 2 holds");
    r = skills.add_experience(chests::kCharacterA, "Mining", notch / 2, false);
    row = skills.aptitude_of(chests::kCharacterA, "Mining");
    check(r.ok() && row.aptitudeXp == notch / 2 && row.aptitudeNotch == 0, "a part of a notch stays as aptitude XP");

    check(skills.set_rank(chests::kCharacterA, "Logging", gamedata::ProgressionKind::tradeSkill, 10, 0).ok(), "setup: Logging 10");
    (void)skills.add_experience(chests::kCharacterA, "Logging", 5, false);
    check(skills.aptitude_of(chests::kCharacterA, "Logging").aptitudeXp == 0 && skills.aptitude_of(chests::kCharacterA, "Logging").aptitudeNotch == 0,
          "below the cap: no aptitude progress");

    const gamedata::ProgressionRow* riding = shop.host.progression.progression("Riding");
    if (riding != nullptr) {
        (void)skills.set_rank(chests::kCharacterA, "Riding", gamedata::ProgressionKind::tradeSkill, shop.host.progression.rank_cap(*riding), 0);
        (void)skills.add_experience(chests::kCharacterA, "Riding", 1000000, false);
        check(skills.aptitude_of(chests::kCharacterA, "Riding").aptitudeLevel == 0, "Riding has no aptitude crates");
    }
}

void aptitude_restart(const Options& options) {
    const auto path = options.workDirectory / "phase8a-aptitude.sqlite3";
    state::Store store;
    check(store.open(path.string()), "setup: open the aptitude database again");
    const state::AptitudeRow row = store.aptitude_row(chests::kCharacterA, "Mining");
    check(row.aptitudeLevel == 1 && row.aptitudeNotch == 0 && row.aptitudeXp > 0, "the aptitude level, notch, and XP persist across a restart");
    const state::GypsumDailyRow gypsum = store.gypsum_daily(chests::kCharacterA, "GypsumGreen");
    check(gypsum.count == 2, "the Emerald Gypsum daily counter persists");
}

world::InteractionVerdict open_chest(chests::ChestShop& shop, world::Entity& character, const std::string& key) {
    gamedata::InteractionObject object;
    object.key = key;
    world::InteractionContext context;
    context.object = &object;
    const world::InteractionVerdict verdict = shop.host.world.chests().begin(character, context);
    if (verdict == world::InteractionVerdict::accepted) {
        (void)shop.host.world.chests().complete(character, context);
    }
    return verdict;
}

void clear_bag(chests::ChestShop& shop, const std::string& characterId) {
    world::Entity* entity = shop.entity(characterId.c_str());
    if (entity == nullptr) {
        return;
    }
    std::vector<std::uint32_t> slots;
    for (std::size_t i = 0; i < entity->bag.slots.size(); ++i) {
        if (entity->bag.slots[i].item) {
            slots.push_back(static_cast<std::uint32_t>(i));
        }
    }
    for (auto it = slots.rbegin(); it != slots.rend(); ++it) {
        (void)shop.host.world.inventory().remove(characterId, *it);
    }
}

void elite_lockouts(const Options& options) {
    std::filesystem::create_directories(options.workDirectory);
    const auto path = options.workDirectory / "phase8a-chests.sqlite3";
    std::filesystem::remove(path);
    std::vector<std::string> eliteKeys;
    std::string firstKey;
    {
        chests::ChestShop shop(path.string(), false, false);
        check(shop.host.chests.load(std::string(kGameData) + "chest-data.json"), "setup: the extracted chest data");
        check(shop.host.loot.load(std::string(kGameData) + "loot-tables.json"), "setup: the extracted loot tables");
        check(shop.host.catalog.load(std::string(kGameData) + "item-catalog.json"), "setup: the extracted item catalog");
        world::SoloTuning tuning = shop.host.world.solo_tuning();
        tuning.unlockLockedEliteChests = true;
        check(shop.host.world.set_solo_tuning(tuning), "setup: solo unlock of the locked elite chests");
        shop.enter();
        std::size_t elite = 0;
        std::size_t ordinary = 0;
        std::size_t locked = 0;
        std::size_t resetOk = 0;
        std::size_t available = 0;
        for (const gamedata::ChestDefinition& chest : shop.host.chests.chests()) {
            if (chest.kind != gamedata::ChestKind::elite) {
                continue;
            }
            ++elite;
            chest.available ? ++ordinary : ++locked;
            const gamedata::ChestGatherable* g = shop.host.chests.gatherable_of(chest);
            if (g != nullptr && g->resetMin == 82800.0F && g->resetMax == 82800.0F) {
                ++resetOk;
            }
            if (shop.host.world.chests().is_available(chest)) {
                ++available;
            }
            eliteKeys.push_back(chest.key);
        }
        check(elite == 470 && ordinary == 210 && locked == 260, "470 elite placements: 210 ordinary and 260 lock-gated");
        check(resetOk == 470, "each of the 470 elite placements has the 82,800 s reset");
        check(available == 470, "with the solo unlock all 470 elite placements are lootable");

        world::Entity& a = *shop.entity(chests::kCharacterA);
        std::size_t looted = 0;
        std::size_t blocked = 0;
        std::size_t lockoutOk = 0;
        for (const std::string& key : eliteKeys) {
            clear_bag(shop, chests::kCharacterA);
            if (open_chest(shop, a, key) == world::InteractionVerdict::accepted) {
                const auto claims = shop.host.store.list_loot_claims(chests::kCharacterA);
                const auto found = std::find_if(claims.begin(), claims.end(), [&](const state::LootClaimRow& row) { return row.objectKey == key; });
                if (found != claims.end() && found->state == 2) {
                    ++looted;
                    if (found->resetAt - found->lootedAt == 82800000) {
                        ++lockoutOk;
                    }
                }
            }
            clear_bag(shop, chests::kCharacterA);
            if (open_chest(shop, a, key) == world::InteractionVerdict::refused) {
                ++blocked;
            }
        }
        note("elite placements looted " + std::to_string(looted) + ", 23 h lockouts " + std::to_string(lockoutOk) + ", second opens refused " + std::to_string(blocked));
        check(looted == 470 && lockoutOk == 470, "each of the 470 elite placements is looted once and gets a 23 h (82,800 s) lockout");
        check(blocked == 470, "a second open inside the 23 h is refused for each of the 470 placements");
        firstKey = eliteKeys.front();
    }
    {
        chests::ChestShop shop(path.string(), true, false);
        check(shop.host.chests.load(std::string(kGameData) + "chest-data.json"), "setup: the extracted chest data (restart)");
        check(shop.host.loot.load(std::string(kGameData) + "loot-tables.json"), "setup: the extracted loot tables (restart)");
        check(shop.host.catalog.load(std::string(kGameData) + "item-catalog.json"), "setup: the extracted item catalog (restart)");
        world::SoloTuning tuning = shop.host.world.solo_tuning();
        tuning.unlockLockedEliteChests = true;
        (void)shop.host.world.set_solo_tuning(tuning);
        shop.enter();
        check(shop.host.store.list_loot_claims(chests::kCharacterA).size() == 470, "the restart keeps the 470 elite lockouts");
        world::Entity& a = *shop.entity(chests::kCharacterA);
        check(open_chest(shop, a, firstKey) == world::InteractionVerdict::refused, "after the restart a looted elite chest is still refused");
        const double left = shop.host.world.chests().lockout_remaining(chests::kCharacterA, firstKey);
        check(left > 82000.0 && left <= 82800.0, "the remaining lockout after the restart is about 82,800 s");

        // reset_elite_claims while all 470 lockouts are still running (after 23 h they expire on their own).
        const std::size_t cleared = shop.host.world.chests().reset_elite_claims(chests::kCharacterA);
        check(cleared == 470 && shop.host.store.list_loot_claims(chests::kCharacterA).empty(), "reset_elite_claims clears all 470 elite lockouts");
        clear_bag(shop, chests::kCharacterA);
        check(open_chest(shop, a, firstKey) == world::InteractionVerdict::accepted, "after reset_elite_claims the elite chest can be looted again");
        check(open_chest(shop, a, firstKey) == world::InteractionVerdict::refused, "the new loot starts a new 23 h lockout");

        const auto pass = [&](double seconds) {
            for (double passed = 0.0; passed < seconds; passed += 1.0) {
                shop.host.advance(1s);
                shop.host.tick();
                shop.clientA.exchange(shop.host);
                shop.clientB.exchange(shop.host);
            }
        };
        pass(82795.0);
        check(open_chest(shop, a, firstKey) == world::InteractionVerdict::refused, "5 s before 23 h: still refused");
        pass(10.0);
        clear_bag(shop, chests::kCharacterA);
        check(open_chest(shop, a, firstKey) == world::InteractionVerdict::accepted, "after 23 h the elite chest can be looted again");
        const std::size_t clearedAgain = shop.host.world.chests().reset_elite_claims(chests::kCharacterA);
        check(clearedAgain == 1 && shop.host.store.list_loot_claims(chests::kCharacterA).empty(),
              "reset_elite_claims clears the lockout that the loot after 23 h started");
    }
}

void migration(const Options& options) {
    std::filesystem::create_directories(options.workDirectory);
    const auto scratch = options.workDirectory / "phase8a-migration-scratch.sqlite3";
    std::filesystem::remove(scratch);
    // Optional: point SOULWARDEN_PHASE8A_BACKUP at a schema v31 database backup to check the migration.
    // Without it, a schema v31 database is made here: a new database, minus the two phase 8a tables, at user_version 31.
    const char* backupEnv = std::getenv("SOULWARDEN_PHASE8A_BACKUP");
    if (backupEnv != nullptr && backupEnv[0] != 0) {
        const std::filesystem::path backup = backupEnv;
        check(std::filesystem::exists(backup), "the pre-phase8a backup named by SOULWARDEN_PHASE8A_BACKUP is there");
        if (!std::filesystem::exists(backup)) {
            return;
        }
        std::filesystem::copy_file(backup, scratch);
    } else {
        {
            state::Store fresh;
            check(fresh.open(scratch.string()), "a new scratch database opens at the current schema");
        }
        sqlite3* setup = nullptr;
        check(sqlite3_open(scratch.string().c_str(), &setup) == SQLITE_OK, "open the scratch database to make it schema v31");
        const bool downgraded = sqlite3_exec(setup, "DROP TABLE IF EXISTS character_aptitude; DROP TABLE IF EXISTS character_gypsum_daily; PRAGMA user_version=31;", nullptr, nullptr, nullptr) == SQLITE_OK;
        sqlite3_close(setup);
        check(downgraded, "the scratch database is set back to schema v31 without the phase 8a tables");
    }
    {
        state::Store store;
        check(store.open(scratch.string()), "the scratch copy opens and migrates");
        check(store.schema_version() == 35, "the migrated scratch database is schema version 32");
    }
    sqlite3* db = nullptr;
    check(sqlite3_open(scratch.string().c_str(), &db) == SQLITE_OK, "open the scratch database for checks");
    auto scalar = [&](const char* sql) {
        sqlite3_stmt* st = nullptr;
        std::string out;
        if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW) {
            const unsigned char* t = sqlite3_column_text(st, 0);
            out = t != nullptr ? reinterpret_cast<const char*>(t) : "";
        }
        sqlite3_finalize(st);
        return out;
    };
    check(scalar("PRAGMA user_version") == "35", "PRAGMA user_version = 32");
    check(scalar("PRAGMA integrity_check") == "ok", "PRAGMA integrity_check = ok");
    check(scalar("SELECT count(*) FROM sqlite_master WHERE name IN ('character_aptitude','character_gypsum_daily')") == "2",
          "the aptitude and daily gypsum tables exist");
    sqlite3_close(db);
}

} // namespace

std::vector<Case> phase8a_cases() {
    return {{"P8A1", "phase 8a: the nine heartrunes beyond Detonate", heartrunes},
            {"P8A2", "phase 8a: Gypsum Kiln recipes, expansion gate, zero-second orb batches", gypsum_kiln},
            {"P8A3", "phase 8a: Trade Skill Aptitude milestones, crates, Emerald Gypsum cap", aptitude},
            {"P8A4", "phase 8a: aptitude persistence", aptitude_restart},
            {"P8A5", "phase 8a: 23 h elite chest lockouts across the 470 placements", elite_lockouts},
            {"P8A6", "phase 8a: schema v31 to v32 migration on a scratch copy", migration}};
}

} // namespace soulwarden::backend::tests

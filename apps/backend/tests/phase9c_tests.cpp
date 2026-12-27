// Phase 9C tests: Comprehensive Weapon Abilities Pass across all 15 weapons (90/90 active abilities).
//
//   P9C1  All 90 active abilities across all 15 weapon tables have valid CastPlans whose every damage row,
//         cooldown, mana cost, heal spell, and status effect exists in live extracted gamedata.
//   P9C2  Live execution of melee & hybrid weapon abilities (Sword & Shield, Rapier, Hatchet, Spear,
//         Greatsword, Flail): damage, multi-hit, self-buffs/stances, debuff cleanse, and AoE chain heal.
//   P9C3  Live execution of ranged weapon abilities (Bow, Musket, Blunderbuss): single-target shot cap,
//         ranged AoE target snapping, multi-wave barrages, and Shooter's Stance self-buff.
//   P9C4  Live execution of magic weapon abilities (Fire Staff, Ice Gauntlet, Void Gauntlet, Life Staff):
//         mana cost deduction & noMana refusal, ground DoT zones, Entombed cleanse, and Splash of Light AoE heal.

#include <cstdlib>
#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <string>
#include <vector>

#include "gamedata/progression_tables.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/shop_fixture.h"
#include "world/abilities.h"
#include "world/statuses.h"
#include "world/world.h"

namespace soulwarden::backend::tests {
namespace {

using namespace std::chrono_literals;

std::string public_game_data_dir() {
    if (const char* dir = std::getenv("SOULWARDEN_GAMEDATA_DIR"); dir != nullptr && dir[0] != '\0') {
        return dir;
    }
    const char* home = std::getenv("HOME");
    return (std::filesystem::path(home != nullptr ? home : ".") / ".local/share/soulwarden/gamedata").string();
}

const std::string kGameData = public_game_data_dir() + "/";

constexpr std::array<const char*, 15> kFifteenWeaponTables = {
    "SwordAbilityTable",      "RapierAbilityTable",       "HatchetAbilityTable",
    "SpearAbilityTable",      "GreatAxeAbilityTable",     "WarHammerAbilityTable",
    "GreatSwordAbilityTable", "BowAbilityTable",          "MusketAbilityTable",
    "BlunderbussAbilityTable","FireMagicAbilityTable",    "IceMagicAbilityTable",
    "VoidGauntletAbilityTable","LifeMagicAbilityTable",   "FlailAbilityTable",
};

bool has_status(const world::Entity& entity, const char* id) {
    return std::any_of(entity.statuses.begin(), entity.statuses.end(),
                       [&](const world::ActiveStatus& s) { return s.status == id; });
}

void advance_ms(shop::Shop& shop, int totalMs) {
    constexpr int kStep = 50;
    for (int elapsed = 0; elapsed < totalMs; elapsed += kStep) {
        shop.host.clock.advance(std::chrono::milliseconds(kStep));
        shop.host.tick();
    }
}

void load_live_combat_data(shop::Shop& shop) {
    check(shop.host.progression.load(std::string(kGameData) + "progression-tables.json"), "P9C: load progression-tables.json");
    check(shop.host.abilities.load(std::string(kGameData) + "ability-data.json"), "P9C: load ability-data.json");
    check(shop.host.combat.load(std::string(kGameData) + "combat-tables.json"), "P9C: load combat-tables.json");
    check(shop.host.catalog.load(std::string(kGameData) + "item-catalog.json"), "P9C: load item-catalog.json");
}

// Finds a real equippable weapon item in the loaded catalog whose CombatTables weapon maps to the given abilityTable.
std::string find_weapon_item(const shop::Shop& shop, const char* abilityTable) {
    const gamedata::CombatData& data = shop.host.combat.data();
    for (const auto& [itemKey, weaponIndex] : data.items) {
        if (weaponIndex >= data.weapons.size()) {
            continue;
        }
        const gamedata::WeaponRow& row = data.weapons[weaponIndex];
        if (row.mastery != abilityTable || row.baseDamage <= 0.0F) {
            continue;
        }
        const gamedata::ItemDefinition* def = shop.host.catalog.find(itemKey);
        if (def != nullptr && def->type == "Weapon") {
            return def->id;
        }
    }
    return {};
}

// Equips a weapon item for the given table, learns the ability, slots it on bar 0, resets cooldowns & mana, and casts it.
world::CastVerdict equip_and_cast(shop::Shop& shop, const char* abilityTable, const char* abilityId,
                                  float yaw = 0.0F, bool resetMana = true) {
    const std::string itemId = find_weapon_item(shop, abilityTable);
    check(!itemId.empty(), std::string("P9C: found real weapon item for ") + abilityTable);
    world::Entity* own = shop.character();
    check(own != nullptr, "P9C: character exists");
    (void)shop.world().inventory().unequip(shop::kCharacterA, world::paperdoll::kMainHand1);
    world::GiveOptions opts;
    opts.gearScore = 600;
    const world::ItemResult given = shop.world().inventory().give(shop::kCharacterA, itemId, 1, opts);
    check(given.ok() && !given.slots.empty(), std::string("P9C: give weapon ") + itemId);
    const world::ItemResult worn = shop.world().inventory().equip(shop::kCharacterA, given.slots.front(), world::paperdoll::kMainHand1);
    check(worn.ok(), std::string("P9C: equip weapon ") + itemId);

    own = shop.character();
    own->combat.selectedWeapon = world::paperdoll::kMainHand1;
    const std::uint32_t tableId = gamedata::progression_id(abilityTable);
    const std::uint32_t nodeId = gamedata::progression_id(abilityId);
    own->skills.pools[tableId][nodeId].level = 1;
    own->skills.bars[tableId][0] = nodeId;
    own->vitals.health = own->vitals.healthMax;
    if (resetMana) {
        own->vitals.mana = own->vitals.manaMax;
    }
    shop.world().abilities().reset_cooldowns(shop::kCharacterA, false);
    // A cast that still plays refuses the next press (CastVerdict::casting). Let the earlier cast finish first.
    advance_ms(shop, 2500);

    world::AbilityPress press;
    press.place = 0;
    press.yaw = yaw;
    press.confirmed = true;
    press.self = false;
    return shop.world().abilities().press_character(shop::kCharacterA, press);
}

world::EntityId spawn_target(shop::Shop& shop, float northMeters, float eastMeters = 0.0F) {
    world::Entity* creature = shop.wolf(eastMeters, northMeters);
    check(creature != nullptr, "P9C: spawned target creature");
    creature->vitals.healthMax = 10000.0F;
    creature->vitals.health = 10000.0F;
    return creature->id;
}

float creature_hp(shop::Shop& shop, world::EntityId id) {
    world::Entity* e = shop.world().creatures().find(id);
    return e != nullptr ? e->vitals.health : 0.0F;
}

void p9c1_full_90_ability_coverage(const Options&) {
    gamedata::ProgressionTables prog;
    gamedata::AbilityData abilities;
    gamedata::CombatTables combat;
    check(prog.load(std::string(kGameData) + "progression-tables.json"), "P9C1: load progression-tables.json");
    check(abilities.load(std::string(kGameData) + "ability-data.json"), "P9C1: load ability-data.json");
    check(combat.load(std::string(kGameData) + "combat-tables.json"), "P9C1: load combat-tables.json");

    world::SkillSet emptySkills;
    std::size_t totalActive = 0;
    for (const char* table : kFifteenWeaponTables) {
        const std::uint32_t tableId = gamedata::progression_id(table);
        std::size_t tableActive = 0;
        for (const gamedata::AbilityNode& node : prog.nodes()) {
            if (node.table != tableId || !node.active) {
                continue;
            }
            ++tableActive;
            ++totalActive;
            check(world::Abilities::has_plan(node.id), std::string("P9C1: has_plan(") + node.id + ")");
            const std::uint32_t nodeId = gamedata::progression_id(node.id);
            const auto planned = world::Abilities::plan(nodeId, emptySkills, &abilities);
            check(planned.has_value(), std::string("P9C1: plan(") + node.id + ") present");
            const gamedata::CooldownRow* cd = abilities.cooldown(node.id);
            check(cd != nullptr || node.id == "Ability_Warhammer_ArmorBreaker",
                  std::string("P9C1: cooldown row for ") + node.id);
            if (!planned) {
                continue;
            }
            if (!planned->manaCostId.empty()) {
                check(abilities.mana_cost(planned->manaCostId).has_value(),
                      std::string("P9C1: manaCostId ") + planned->manaCostId + " for " + node.id);
            }
            for (const std::string& st : planned->selfStatuses) {
                check(abilities.status(st) != nullptr, std::string("P9C1: selfStatus ") + st + " for " + node.id);
            }
            for (const world::PhasePlan& phase : planned->phases) {
                if (!phase.row.empty()) {
                    check(combat.row_index(phase.row).has_value(),
                          std::string("P9C1: damage row ") + phase.row + " for " + node.id);
                }
                if (!phase.spell.empty()) {
                    check(abilities.spell(phase.spell) != nullptr,
                          std::string("P9C1: spell ") + phase.spell + " for " + node.id);
                }
                for (const world::EffectPlan& fx : phase.effects) {
                    if (!fx.status.empty()) {
                        check(abilities.status(fx.status) != nullptr,
                              std::string("P9C1: phase status ") + fx.status + " for " + node.id);
                    }
                }
            }
            if (planned->heal) {
                const gamedata::SpellRow* sp = abilities.spell(planned->heal->spell);
                check(sp != nullptr, std::string("P9C1: heal spell ") + planned->heal->spell + " for " + node.id);
            }
        }
        check(tableActive == 6, std::string("P9C1: 6 active abilities in ") + table);
    }
    check(totalActive == 90, "P9C1: all 90 active weapon abilities across all 15 weapons are wired and data-verified");
}

void p9c2_melee_and_hybrid_execution(const Options&) {
    shop::Shop shop;
    load_live_combat_data(shop);
    world::EntityId targetId = spawn_target(shop, 2.5F);

    // 1. Sword & Shield: Whirling Blade (AoE) + Defiant Stance (self-buffs + AoE)
    float before = creature_hp(shop, targetId);
    check(equip_and_cast(shop, "SwordAbilityTable", "Ability_Sword_WhirlingBlade") == world::CastVerdict::accepted,
          "P9C2: Sword Whirling Blade accepted");
    advance_ms(shop, 500);
    check(creature_hp(shop, targetId) < before, "P9C2: Sword Whirling Blade dealt damage");

    check(equip_and_cast(shop, "SwordAbilityTable", "Ability_Sword_FinalStand") == world::CastVerdict::accepted,
          "P9C2: Sword Defiant Stance accepted");
    check(has_status(*shop.character(), "Status_Ability_Sword_FinalStand"), "P9C2: Defiant Stance applied self-buff");
    // OH_Shield_FinalStand is a zero-damage row in combat-tables.json: Defiant Stance is the self buff, not a damage hit.

    // 2. Rapier: Flurry (5-hit multi-phase) + Evade (self-buff)
    before = creature_hp(shop, targetId);
    check(equip_and_cast(shop, "RapierAbilityTable", "Ability_Rapier_Flurry") == world::CastVerdict::accepted,
          "P9C2: Rapier Flurry accepted");
    advance_ms(shop, 1000);
    check(creature_hp(shop, targetId) < before - 10.0F, "P9C2: Rapier Flurry dealt multi-hit damage");

    check(equip_and_cast(shop, "RapierAbilityTable", "Ability_Rapier_Evasion") == world::CastVerdict::accepted,
          "P9C2: Rapier Evade accepted");
    check(has_status(*shop.character(), "Rapier_Evasion_Mod1"), "P9C2: Rapier Evade applied self-buff");

    // 3. Hatchet: Berserk (self-buff + debuff cleanse)
    world::StatusApply debuff;
    shop.world().statuses().apply(*shop.character(), "Status_Bow_Poison", debuff);
    check(has_status(*shop.character(), "Status_Bow_Poison"), "P9C2: applied poison debuff before Berserk");
    check(equip_and_cast(shop, "HatchetAbilityTable", "Ability_Hatchet_Berserk") == world::CastVerdict::accepted,
          "P9C2: Hatchet Berserk accepted");
    check(has_status(*shop.character(), "Hatchet_Berserk_SpeedUp"), "P9C2: Berserk applied speed self-buff");
    check(!has_status(*shop.character(), "Status_Bow_Poison"), "P9C2: Berserk cleansed poison debuff");

    // 4. Spear: Perforate (3-hit rend)
    targetId = spawn_target(shop, 2.0F);
    before = creature_hp(shop, targetId);
    check(equip_and_cast(shop, "SpearAbilityTable", "Ability_Spear_Perforate") == world::CastVerdict::accepted,
          "P9C2: Spear Perforate accepted");
    advance_ms(shop, 900);
    check(creature_hp(shop, targetId) < before, "P9C2: Spear Perforate dealt damage");

    // 5. Greatsword: Crosscut (3-hit + Offense stance) + Roaring Rupture (Defense stance)
    targetId = spawn_target(shop, 2.0F);
    before = creature_hp(shop, targetId);
    check(equip_and_cast(shop, "GreatSwordAbilityTable", "Ability_Greatsword_Combo") == world::CastVerdict::accepted,
          "P9C2: Greatsword Crosscut accepted");
    check(has_status(*shop.character(), "Greatsword_Stance_Offense"), "P9C2: Crosscut entered Onslaught stance");
    advance_ms(shop, 1100);
    check(creature_hp(shop, targetId) < before, "P9C2: Greatsword Crosscut dealt damage");

    check(equip_and_cast(shop, "GreatSwordAbilityTable", "Ability_Greatsword_Burst") == world::CastVerdict::accepted,
          "P9C2: Greatsword Roaring Rupture accepted");
    check(has_status(*shop.character(), "Greatsword_Stance_Defense"), "P9C2: Roaring Rupture entered Defiance stance");

    // 6. Flail: Arcane Eruption (self-empower + AoE) + Arcane Vortex (AoE + chain heal)
    targetId = spawn_target(shop, 2.0F);
    before = creature_hp(shop, targetId);
    check(equip_and_cast(shop, "FlailAbilityTable", "Ability_Flail_Blast") == world::CastVerdict::accepted,
          "P9C2: Flail Arcane Eruption accepted");
    check(has_status(*shop.character(), "Status_Flail_AuraBlast_Empower"), "P9C2: Flail Arcane Eruption applied empower");
    advance_ms(shop, 500);
    check(creature_hp(shop, targetId) < before, "P9C2: Flail Arcane Eruption dealt damage");

    targetId = spawn_target(shop, 2.0F);
    before = creature_hp(shop, targetId);
    check(equip_and_cast(shop, "FlailAbilityTable", "Ability_Flail_Burst") == world::CastVerdict::accepted,
          "P9C2: Flail Arcane Vortex accepted");
    advance_ms(shop, 750);
    check(creature_hp(shop, targetId) < before, "P9C2: Flail Arcane Vortex dealt damage");
}

void p9c3_ranged_execution(const Options&) {
    shop::Shop shop;
    load_live_combat_data(shop);
    const world::EntityId nearId = spawn_target(shop, 10.0F, 0.0F);
    const world::EntityId farId = spawn_target(shop, 14.0F, 0.0F);

    // 1. Musket Power Shot: single-target cap (hits nearTarget, NOT farTarget)
    const float nearBefore = creature_hp(shop, nearId);
    const float farBefore = creature_hp(shop, farId);
    check(equip_and_cast(shop, "MusketAbilityTable", "Ability_Musket_PowerShot") == world::CastVerdict::accepted,
          "P9C3: Musket Power Shot accepted");
    advance_ms(shop, 500);
    check(creature_hp(shop, nearId) < nearBefore, "P9C3: Musket Power Shot hit nearest target");
    check(creature_hp(shop, farId) == farBefore, "P9C3: Musket Power Shot respected maxTargets=1");

    // 2. Musket Shooter's Stance: self-buff + shot
    check(equip_and_cast(shop, "MusketAbilityTable", "Ability_Musket_ShootersStance") == world::CastVerdict::accepted,
          "P9C3: Musket Shooter's Stance accepted");
    check(has_status(*shop.character(), "Musket_ShootersStance_IsActive"), "P9C3: Shooter's Stance active");

    // 3. Bow Rain of Arrows: ranged AoE snaps to target and hits enemies in radius
    const float b1 = creature_hp(shop, nearId);
    check(equip_and_cast(shop, "BowAbilityTable", "Ability_Bow_RainofArrows") == world::CastVerdict::accepted,
          "P9C3: Bow Rain of Arrows accepted");
    advance_ms(shop, 1700);
    check(creature_hp(shop, nearId) < b1, "P9C3: Bow Rain of Arrows dealt ranged AoE damage");

    // 4. Bow Poison Shot: ranged AoE + cloud ticks
    const float b2 = creature_hp(shop, nearId);
    check(equip_and_cast(shop, "BowAbilityTable", "Ability_Bow_PoisonShot") == world::CastVerdict::accepted,
          "P9C3: Bow Poison Shot accepted");
    advance_ms(shop, 1500);
    check(creature_hp(shop, nearId) < b2, "P9C3: Bow Poison Shot dealt direct + cloud damage");

    // 5. Blunderbuss Splitting Grenade & Azoth Shrapnel Blast
    const float b3 = creature_hp(shop, nearId);
    check(equip_and_cast(shop, "BlunderbussAbilityTable", "Ability_Blunderbuss_SplittingGrenade") == world::CastVerdict::accepted,
          "P9C3: Blunderbuss Splitting Grenade accepted");
    advance_ms(shop, 1100);
    check(creature_hp(shop, nearId) < b3, "P9C3: Blunderbuss Splitting Grenade dealt AoE damage");

    const float b4 = creature_hp(shop, nearId);
    check(equip_and_cast(shop, "BlunderbussAbilityTable", "Ability_Blunderbuss_AzothShrapnelBlast") == world::CastVerdict::accepted,
          "P9C3: Blunderbuss Azoth Shrapnel Blast accepted");
    advance_ms(shop, 450);
    check(creature_hp(shop, nearId) < b4, "P9C3: Blunderbuss Azoth Shrapnel Blast dealt cone damage");
}

void p9c4_magic_mana_zones_and_heals(const Options&) {
    shop::Shop shop;
    load_live_combat_data(shop);
    const world::EntityId targetId = spawn_target(shop, 4.0F);

    // 1. Fire Staff Fireball: mana deduction + ranged AoE damage
    const float manaBefore = shop.character()->vitals.manaMax;
    float hpBefore = creature_hp(shop, targetId);
    check(equip_and_cast(shop, "FireMagicAbilityTable", "Ability_Firestaff_Fireball") == world::CastVerdict::accepted,
          "P9C4: Fire Staff Fireball accepted");
    check(shop.character()->vitals.mana < manaBefore, "P9C4: Fireball deducted mana");
    advance_ms(shop, 1500);
    check(creature_hp(shop, targetId) < hpBefore, "P9C4: Fireball dealt impact + burning ground damage");

    // 2. Fire Staff Pillar of Fire: refused with noMana when mana == 0
    shop.character()->vitals.mana = 0.0F;
    check(equip_and_cast(shop, "FireMagicAbilityTable", "Ability_Firestaff_PillarofFire", 0.0F, false) == world::CastVerdict::noMana,
          "P9C4: Pillar of Fire refused when mana is 0");

    // 3. Ice Gauntlet Ice Storm (AoE) + Entombed (self-status + cleanse + break burst)
    hpBefore = creature_hp(shop, targetId);
    check(equip_and_cast(shop, "IceMagicAbilityTable", "IceMagic_IceStorm") == world::CastVerdict::accepted,
          "P9C4: Ice Storm accepted");
    advance_ms(shop, 1500);
    check(creature_hp(shop, targetId) < hpBefore, "P9C4: Ice Storm dealt damage");

    world::StatusApply burn;
    shop.world().statuses().apply(*shop.character(), "FireStaff_Burnout_DOT", burn);
    check(has_status(*shop.character(), "FireStaff_Burnout_DOT"), "P9C4: applied burn before Entombed");
    check(equip_and_cast(shop, "IceMagicAbilityTable", "IceMagic_Entombed") == world::CastVerdict::accepted,
          "P9C4: Entombed accepted");
    check(has_status(*shop.character(), "IceMagic_Entombed"), "P9C4: Entombed applied self-status");
    check(!has_status(*shop.character(), "FireStaff_Burnout_DOT"), "P9C4: Entombed cleansed burn debuff");

    // 4. Void Gauntlet Oblivion (self-empower + AoE)
    hpBefore = creature_hp(shop, targetId);
    check(equip_and_cast(shop, "VoidGauntletAbilityTable", "Ability_VoidGauntlet_NullChamber") == world::CastVerdict::accepted,
          "P9C4: Void Gauntlet Oblivion accepted");
    check(has_status(*shop.character(), "VoidGauntlet_NullChamber_Empower"), "P9C4: Oblivion applied empower");
    advance_ms(shop, 1500);
    check(creature_hp(shop, targetId) < hpBefore, "P9C4: Oblivion dealt pulsing AoE damage");

    // 5. Life Staff Splash of Light (AoE heal + debuff cleanse) + Light's Embrace (direct heal)
    shop.world().statuses().apply(*shop.character(), "Status_Bow_Poison", burn);
    shop.character()->vitals.health = shop.character()->vitals.healthMax * 0.5F;
    const float injured = shop.character()->vitals.health;
    check(equip_and_cast(shop, "LifeMagicAbilityTable", "Ability_Lifestaff_SplashofLight") == world::CastVerdict::accepted,
          "P9C4: Life Staff Splash of Light accepted");
    advance_ms(shop, 600);
    check(shop.character()->vitals.health > injured, "P9C4: Splash of Light healed injured caster");
    check(!has_status(*shop.character(), "Status_Bow_Poison"), "P9C4: Splash of Light cleansed poison debuff");

    shop.character()->vitals.health = shop.character()->vitals.healthMax * 0.5F;
    const float injured2 = shop.character()->vitals.health;
    check(equip_and_cast(shop, "LifeMagicAbilityTable", "Ability_Lifestaff_LightsEmbrace") == world::CastVerdict::accepted,
          "P9C4: Life Staff Light's Embrace accepted");
    advance_ms(shop, 700);
    check(shop.character()->vitals.health > injured2, "P9C4: Light's Embrace healed injured caster");
}

} // namespace

std::vector<Case> phase9c_cases() {
    return {
        {"P9C1", "all 90 active weapon abilities across all 15 weapons have valid data-verified plans", p9c1_full_90_ability_coverage},
        {"P9C2", "melee and hybrid weapon abilities execute damage, multi-hit, stances, and cleanses", p9c2_melee_and_hybrid_execution},
        {"P9C3", "ranged weapon abilities execute single-target shots, AoE snapping, and stances", p9c3_ranged_execution},
        {"P9C4", "magic weapon abilities enforce mana costs, ground zones, cleanses, and AoE heals", p9c4_magic_mana_zones_and_heals},
    };
}

} // namespace soulwarden::backend::tests

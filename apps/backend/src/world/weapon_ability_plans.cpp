// Phase 9C: Server-side CastPlan builders for the 69 newly-wired active weapon abilities
// across Sword & Shield, Rapier, Hatchet, Spear, Greatsword, Bow, Musket, Blunderbuss,
// Fire Staff, Ice Gauntlet, Void Gauntlet, Life Staff, and Flail (bringing total active
// weapon ability coverage to 90/90 across all 15 weapons).
//
// All damage rows, mana cost ids, spell ids, and status effect ids are real extracted rows
// from combat-tables.json and ability-data.json.

#include "world/abilities.h"

#include <chrono>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "gamedata/progression_tables.h"

namespace soulwarden::backend::world {
namespace {

using ms = std::chrono::milliseconds;

bool has_skill(const SkillSet& skills, std::string_view node) {
    const std::uint32_t id = gamedata::progression_id(node);
    for (const auto& [table, nodes] : skills.pools) {
        const auto found = nodes.find(id);
        if (found != nodes.end() && found->second.level != 0) {
            return true;
        }
    }
    return false;
}

PhasePlan around_phase(std::string row, int atMs, float radius, std::vector<EffectPlan> effects = {}) {
    PhasePlan p;
    p.kind = PhaseKind::around;
    p.row = std::move(row);
    p.at = ms(atMs);
    p.radius = radius;
    p.effects = std::move(effects);
    return p;
}

PhasePlan forward_phase(std::string row, int atMs, float range, float width, std::uint32_t maxTargets = 0,
                        std::vector<EffectPlan> effects = {}) {
    PhasePlan p;
    p.kind = PhaseKind::forward;
    p.row = std::move(row);
    p.at = ms(atMs);
    p.range = range;
    p.width = width;
    p.maxTargets = maxTargets;
    p.effects = std::move(effects);
    return p;
}

PhasePlan ranged_aoe_phase(std::string row, int atMs, float range, float offset, float radius,
                           std::vector<EffectPlan> effects = {}) {
    PhasePlan p;
    p.kind = PhaseKind::forward;
    p.row = std::move(row);
    p.at = ms(atMs);
    p.range = range;
    p.offset = offset;
    p.radius = radius;
    p.width = radius;
    p.snapToTarget = true;
    p.effects = std::move(effects);
    return p;
}

CasterMotion dash_motion(float distance, int dashMs) {
    CasterMotion m;
    m.distance = distance * 1.5F;
    m.peak = (distance / std::max(static_cast<float>(dashMs) / 1000.0F, 0.1F)) * 1.5F;
    m.length = ms(dashMs + 250);
    m.dash = distance;
    m.dashTime = ms(dashMs);
    return m;
}

EffectPlan status_fx(std::string id, int delayMs = 0) {
    return EffectPlan{std::move(id), ms(delayMs), 0, ms(0)};
}

EffectPlan stagger_fx() {
    return EffectPlan{"", ms(0), 2, ms(450)};
}

EffectPlan knockdown_fx() {
    return EffectPlan{"", ms(0), 4, ms(1100)};
}

} // namespace

std::optional<CastPlan> weapon_ability_plan(AbilityKind kind, const SkillSet& skills, const gamedata::AbilityData* /*data*/) {
    CastPlan plan;
    plan.kind = kind;

    switch (kind) {
    // ── Sword & Shield (6/6) ────────────────────────────────────────────────
    case AbilityKind::reverseStab:
        plan.length = ms(650);
        plan.phases.push_back(forward_phase("1H_Sword_Attack_Stab", 250, 3.5F, 1.6F));
        return plan;

    case AbilityKind::whirlingBlade: {
        plan.length = ms(700);
        std::vector<EffectPlan> fx;
        if (has_skill(skills, "Upgrade_Sword_WhirlingBlade_Weaken")) {
            fx.push_back(status_fx("Status_Upgrade_Sword_WhirlingBlade_Weaken"));
        }
        plan.phases.push_back(around_phase("1H_Sword_Attack_Spin", 280, 3.2F, std::move(fx)));
        return plan;
    }

    case AbilityKind::leapingStrike: {
        plan.length = ms(750);
        plan.motion = dash_motion(6.0F, 350);
        std::vector<EffectPlan> fx;
        if (has_skill(skills, "Upgrade_Sword_LeapingStrike_Slow")) {
            fx.push_back(status_fx("Status_Upgrade_Sword_LeapingStrike_Slow"));
        }
        plan.phases.push_back(forward_phase("1H_Sword_Attack_Charge", 350, 5.5F, 2.2F, 0, std::move(fx)));
        return plan;
    }

    case AbilityKind::shieldBash:
        // OH_Shield_Attack_Bash carries Sword_ShieldBash_Stun2 via combat-tables rowEffects.
        plan.length = ms(650);
        plan.phases.push_back(forward_phase("OH_Shield_Attack_Bash", 250, 3.5F, 2.2F));
        return plan;

    case AbilityKind::shieldRush: {
        plan.length = ms(750);
        plan.motion = dash_motion(5.0F, 320);
        std::vector<EffectPlan> fx{stagger_fx()};
        if (has_skill(skills, "Upgrade_Sword_Rush_Slow")) {
            fx.push_back(status_fx("Status_Upgrade_Sword_Rush_Slow"));
        }
        plan.phases.push_back(forward_phase("OH_Shield_Attack_Rush", 320, 4.8F, 2.2F, 0, std::move(fx)));
        return plan;
    }

    case AbilityKind::defiantStance:
        plan.length = ms(600);
        plan.selfStatuses = {"Status_Ability_Sword_FinalStand", "Status_Ability_Sword_FinalStand_Armor"};
        plan.phases.push_back(around_phase("OH_Shield_FinalStand", 250, 4.0F));
        return plan;

    // ── Rapier (5 new; Riposte already wired -> 6/6) ────────────────────────
    case AbilityKind::tondo:
        plan.length = ms(550);
        plan.phases.push_back(forward_phase("1H_Rapier_Slash", 220, 4.5F, 2.0F, 0, {status_fx("Rapier_Bleed_DOT")}));
        return plan;

    case AbilityKind::flurry:
        plan.length = ms(950);
        plan.phases.push_back(forward_phase("1H_Rapier_Flurry_Strike_1", 150, 3.5F, 1.6F));
        plan.phases.push_back(forward_phase("1H_Rapier_Flurry_Strike_2", 300, 3.5F, 1.6F));
        plan.phases.push_back(forward_phase("1H_Rapier_Flurry_Strike_3", 450, 3.5F, 1.6F));
        plan.phases.push_back(forward_phase("1H_Rapier_Flurry_Strike_4", 600, 3.5F, 1.6F));
        plan.phases.push_back(forward_phase("1H_Rapier_Flurry_Strike_5", 760, 3.8F, 1.8F, 0, {stagger_fx()}));
        return plan;

    case AbilityKind::flourishAndFinish:
        plan.length = ms(850);
        plan.phases.push_back(forward_phase("1H_Rapier_Flourish", 200, 3.8F, 1.8F, 0, {stagger_fx()}));
        plan.phases.push_back(forward_phase("1H_Rapier_Finish", 540, 4.2F, 1.8F));
        return plan;

    case AbilityKind::fleche:
        plan.length = ms(750);
        plan.motion = dash_motion(8.0F, 350);
        plan.phases.push_back(forward_phase("1H_Rapier_Aerial_Lunge", 300, 8.0F, 1.8F));
        return plan;

    case AbilityKind::evade:
        plan.length = ms(400);
        plan.motion = dash_motion(3.0F, 220);
        plan.selfStatuses = {"Rapier_Evasion_Mod1", "Rapier_Evade_Forward_Damage"};
        return plan;

    // ── Hatchet (6/6) ───────────────────────────────────────────────────────
    case AbilityKind::berserk:
        plan.length = ms(550);
        plan.selfStatuses = {"Hatchet_Berserk_SpeedUp", "Hatchet_Berserk_HP"};
        plan.cleanse = 2;
        plan.phases.push_back(around_phase("Hatchet_Berserk_Taunt", 200, 6.0F));
        return plan;

    case AbilityKind::feralRush:
        plan.length = ms(800);
        plan.motion = dash_motion(5.0F, 300);
        plan.phases.push_back(forward_phase("Hatchet_Damage_SprintAttack1", 250, 4.5F, 1.8F));
        plan.phases.push_back(forward_phase("Hatchet_Damage_SprintAttack2", 550, 4.5F, 1.8F, 0, {stagger_fx()}));
        return plan;

    case AbilityKind::ragingTorrent:
        plan.length = ms(950);
        plan.phases.push_back(forward_phase("Hatchet_Damage_RapidStrikes", 180, 3.5F, 1.8F));
        plan.phases.push_back(forward_phase("Hatchet_Damage_RapidStrikes", 360, 3.5F, 1.8F));
        plan.phases.push_back(forward_phase("Hatchet_Damage_RapidStrikes", 540, 3.5F, 1.8F));
        plan.phases.push_back(forward_phase("Hatchet_Damage_RapidStrikes_FinalBlow", 740, 3.8F, 2.0F));
        return plan;

    case AbilityKind::rendingThrow:
        // Hatchet_Damage_RendingThrow applies Hatchet_RendingThrow_Rend via rowEffects.
        plan.length = ms(550);
        plan.phases.push_back(forward_phase("Hatchet_Damage_RendingThrow", 250, 22.0F, 1.6F, 1));
        return plan;

    case AbilityKind::socialDistancing:
        // Hatchet_Damage_SocialDistancing applies Hatchet_SocialDist_Slow via rowEffects.
        plan.length = ms(600);
        plan.phases.push_back(forward_phase("Hatchet_Damage_SocialDistancing", 240, 18.0F, 1.6F, 1));
        return plan;

    case AbilityKind::infectedThrow:
        // Hatchet_Damage_InfectedThrow applies Hatchet_Infected_Disease + Hatchet_Infected_Weaken via rowEffects.
        plan.length = ms(650);
        plan.phases.push_back(ranged_aoe_phase("Hatchet_Damage_InfectedThrow", 320, 22.0F, 10.0F, 3.0F));
        return plan;

    // ── Spear (6/6) ─────────────────────────────────────────────────────────
    case AbilityKind::javelin:
        plan.length = ms(650);
        plan.phases.push_back(forward_phase("2H_Spear_Javelin", 300, 28.0F, 1.6F, 1, {knockdown_fx()}));
        return plan;

    case AbilityKind::sweep:
        plan.length = ms(800);
        plan.phases.push_back(around_phase("2H_Spear_Sweep", 250, 3.2F, {knockdown_fx()}));
        plan.phases.push_back(forward_phase("2H_Spear_Sweep_Finish", 560, 3.6F, 2.0F));
        return plan;

    case AbilityKind::cyclone:
        // 2H_Spear_Cyclone applies Spear_Cyclone_Slow via rowEffects.
        plan.length = ms(700);
        plan.phases.push_back(around_phase("2H_Spear_Cyclone", 280, 3.5F, {stagger_fx()}));
        return plan;

    case AbilityKind::skewer:
        // 2H_Spear_Skewer_Stab applies Spear_Skewer_Bleed via rowEffects.
        plan.length = ms(700);
        plan.motion = dash_motion(5.0F, 300);
        plan.phases.push_back(forward_phase("2H_Spear_Skewer_Stab", 280, 5.2F, 1.8F));
        return plan;

    case AbilityKind::perforate:
        // 2H_Spear_Perforate applies stacking Spear_Perforate_Rend via rowEffects.
        plan.length = ms(900);
        plan.phases.push_back(forward_phase("2H_Spear_Perforate", 200, 4.0F, 1.6F));
        plan.phases.push_back(forward_phase("2H_Spear_Perforate", 450, 4.0F, 1.6F));
        plan.phases.push_back(forward_phase("2H_Spear_Perforate", 700, 4.2F, 1.6F, 0, {stagger_fx()}));
        return plan;

    case AbilityKind::vaultKick:
        // 2H_Spear_VaultKick applies Spear_VaultKick_Stun via rowEffects.
        plan.length = ms(650);
        plan.phases.push_back(forward_phase("2H_Spear_VaultKick", 260, 4.0F, 1.8F, 1));
        return plan;

    // ── Greatsword (6/6) ────────────────────────────────────────────────────
    case AbilityKind::relentlessRush:
        // Greatsword_DashAttack1/2 apply Greatsword_DashAttack_Slow via rowEffects.
        plan.length = ms(850);
        plan.selfStatuses = {"Greatsword_Stance_Offense"};
        plan.motion = dash_motion(6.0F, 350);
        plan.phases.push_back(forward_phase("Greatsword_DashAttack1", 260, 5.5F, 2.2F));
        plan.phases.push_back(forward_phase("Greatsword_DashAttack2", 560, 5.5F, 2.2F));
        return plan;

    case AbilityKind::crosscut:
        plan.length = ms(1100);
        plan.selfStatuses = {"Greatsword_Stance_Offense"};
        plan.phases.push_back(forward_phase("Greatsword_Combo1", 250, 4.0F, 2.2F));
        plan.phases.push_back(forward_phase("Greatsword_Combo2", 550, 4.0F, 2.2F));
        plan.phases.push_back(forward_phase("Greatsword_Combo3", 900, 4.2F, 2.4F));
        return plan;

    case AbilityKind::skywardSlash:
        // Greatsword_DefenseBreak1 applies Greatsword_Stacking_Rend via rowEffects.
        plan.length = ms(800);
        plan.selfStatuses = {"Greatsword_Stance_Offense"};
        plan.phases.push_back(forward_phase("Greatsword_DefenseBreak1", 260, 4.0F, 2.0F, 0, {stagger_fx()}));
        plan.phases.push_back(forward_phase("Greatsword_DefenseBreak2", 560, 4.2F, 2.0F));
        return plan;

    case AbilityKind::calamityCounter:
        plan.length = ms(750);
        plan.selfStatuses = {"Greatsword_Stance_Defense"};
        plan.phases.push_back(forward_phase("Greatsword_Counter_1", 320, 4.2F, 2.5F, 0, {stagger_fx()}));
        return plan;

    case AbilityKind::steadfastStrike:
        plan.length = ms(850);
        plan.selfStatuses = {"Greatsword_Stance_Defense"};
        plan.phases.push_back(forward_phase("Greatsword_DrainAttack1", 260, 4.5F, 2.0F));
        plan.phases.push_back(forward_phase("Greatsword_DrainAttack2", 580, 4.5F, 2.0F));
        return plan;

    case AbilityKind::roaringRupture:
        plan.length = ms(700);
        plan.selfStatuses = {"Greatsword_Stance_Defense"};
        plan.phases.push_back(around_phase("Greatsword_Burst", 300, 4.0F, {stagger_fx()}));
        return plan;

    // ── Bow (3 new; Penetrating Shot, Explosive Arrow, Rapid Shot already wired -> 6/6)
    case AbilityKind::poisonShot:
        plan.length = ms(650);
        plan.phases.push_back(ranged_aoe_phase("Bow_PoisonShot", 300, 32.0F, 14.0F, 3.0F, {status_fx("Status_Bow_Poison")}));
        plan.phases.push_back(ranged_aoe_phase("Bow_PoisonShotCloud", 1300, 32.0F, 14.0F, 3.0F));
        plan.phases.push_back(ranged_aoe_phase("Bow_PoisonShotCloud", 2300, 32.0F, 14.0F, 3.0F));
        plan.phases.push_back(ranged_aoe_phase("Bow_PoisonShotCloud", 3300, 32.0F, 14.0F, 3.0F));
        return plan;

    case AbilityKind::evadeShot:
        plan.length = ms(600);
        plan.phases.push_back(forward_phase("BowAttackJumpBack", 240, 28.0F, 1.8F, 1, {stagger_fx()}));
        return plan;

    case AbilityKind::rainOfArrows:
        plan.length = ms(750);
        plan.phases.push_back(ranged_aoe_phase("Bow_RainOfArrows_Attack", 350, 35.0F, 15.0F, 4.0F));
        plan.phases.push_back(ranged_aoe_phase("Bow_RainOfArrows_Attack", 950, 35.0F, 15.0F, 4.0F));
        plan.phases.push_back(ranged_aoe_phase("Bow_RainOfArrows_Attack", 1550, 35.0F, 15.0F, 4.0F));
        return plan;

    // ── Musket (5 new; Traps already wired -> 6/6) ──────────────────────────
    case AbilityKind::powerShot:
        plan.length = ms(650);
        plan.phases.push_back(forward_phase("MusketAttack_ChargedShot", 260, 40.0F, 1.6F, 1));
        return plan;

    case AbilityKind::powderBurn:
        // Musket_Damage_PowderBurn applies Musket_PowderBurn_Burn via rowEffects.
        plan.length = ms(650);
        plan.phases.push_back(forward_phase("Musket_Damage_PowderBurn", 260, 40.0F, 1.6F, 1));
        return plan;

    case AbilityKind::shootersStance:
        plan.length = ms(650);
        plan.selfStatuses = {"Musket_ShootersStance_IsActive"};
        plan.phases.push_back(forward_phase("MusketAttack_ShootersStance", 280, 40.0F, 1.6F, 1));
        return plan;

    case AbilityKind::stickyBomb:
        plan.length = ms(650);
        plan.phases.push_back(ranged_aoe_phase("Musket_StickyBomb_Explosion", 800, 22.0F, 10.0F, 3.0F, {stagger_fx()}));
        return plan;

    case AbilityKind::stoppingPower:
        plan.length = ms(650);
        plan.phases.push_back(forward_phase("Musket_Damage_StoppingPower", 260, 35.0F, 1.6F, 1, {stagger_fx()}));
        return plan;

    // ── Blunderbuss (6/6) ───────────────────────────────────────────────────
    case AbilityKind::clawShot:
        plan.length = ms(700);
        plan.motion = dash_motion(6.0F, 350);
        plan.phases.push_back(forward_phase("Blunderbuss_ClawShot_Attack", 260, 16.0F, 1.8F, 1));
        return plan;

    case AbilityKind::netShot:
        // Blunderbuss_Net_Shot applies Blunderbuss_NetShot slow via rowEffects.
        plan.length = ms(600);
        plan.phases.push_back(forward_phase("Blunderbuss_Net_Shot", 240, 14.0F, 3.0F));
        return plan;

    case AbilityKind::azothShrapnelBlast:
        plan.length = ms(650);
        plan.phases.push_back(forward_phase("Blunderbuss_Azoth_Shrapnel", 260, 10.0F, 3.5F));
        return plan;

    case AbilityKind::splittingGrenade:
        plan.length = ms(700);
        plan.phases.push_back(ranged_aoe_phase("Blunderbuss_SplittingGrenade", 500, 22.0F, 10.0F, 3.5F));
        plan.phases.push_back(ranged_aoe_phase("Blunderbuss_SplittingGrenade", 900, 22.0F, 10.0F, 3.5F));
        return plan;

    case AbilityKind::mortarCharge:
        plan.length = ms(800);
        plan.phases.push_back(ranged_aoe_phase("Blunderbuss_Mortar_Charge", 350, 28.0F, 12.0F, 4.0F));
        plan.phases.push_back(ranged_aoe_phase("Blunderbuss_Mortar_Charge", 950, 28.0F, 12.0F, 4.0F));
        plan.phases.push_back(ranged_aoe_phase("Blunderbuss_Mortar_Charge", 1550, 28.0F, 12.0F, 4.0F));
        return plan;

    case AbilityKind::blastShot:
        plan.length = ms(650);
        plan.phases.push_back(forward_phase("Blunderbuss_Vortex_Knockback", 260, 8.0F, 3.0F, 0, {knockdown_fx()}));
        return plan;

    // ── Fire Staff (6/6) ────────────────────────────────────────────────────
    case AbilityKind::pillarOfFire:
        plan.length = ms(650);
        plan.manaCostId = "FireStaff_PillarOfFire";
        plan.phases.push_back(ranged_aoe_phase("Firestaff_Pillar", 320, 28.0F, 12.0F, 3.0F));
        return plan;

    case AbilityKind::meteorShower:
        plan.length = ms(900);
        plan.manaCostId = "FireStaff_Storm";
        plan.phases.push_back(ranged_aoe_phase("FireStaff_Storm", 350, 28.0F, 12.0F, 4.5F));
        plan.phases.push_back(ranged_aoe_phase("FireStaff_Storm", 1050, 28.0F, 12.0F, 4.5F));
        plan.phases.push_back(ranged_aoe_phase("FireStaff_Storm", 1750, 28.0F, 12.0F, 4.5F));
        plan.phases.push_back(ranged_aoe_phase("FireStaff_Storm", 2450, 28.0F, 12.0F, 4.5F));
        return plan;

    case AbilityKind::fireball:
        plan.length = ms(700);
        plan.manaCostId = "FireStaff_Siege";
        plan.phases.push_back(ranged_aoe_phase("Firestaff_Siege", 300, 30.0F, 12.0F, 3.5F, {status_fx("Status_FireStaff_ScorchedEarth_DOT")}));
        plan.phases.push_back(ranged_aoe_phase("Firestaff_Siege_AOE", 1300, 30.0F, 12.0F, 3.5F));
        plan.phases.push_back(ranged_aoe_phase("Firestaff_Siege_AOE", 2300, 30.0F, 12.0F, 3.5F));
        return plan;

    case AbilityKind::incinerate:
        plan.length = ms(750);
        plan.manaCostId = "FireStaff_Incinerate";
        plan.phases.push_back(around_phase("Firestaff_Incinerate", 340, 4.0F, {stagger_fx(), status_fx("FireStaff_Burnout_DOT")}));
        return plan;

    case AbilityKind::flamethrower:
        plan.length = ms(900);
        plan.manaCostId = "FireStaff_FlameThrower";
        plan.selfStatuses = {"FireStaff_FlameThrower"};
        plan.phases.push_back(forward_phase("FireStaff_FlameThrower", 200, 6.0F, 2.2F));
        plan.phases.push_back(forward_phase("FireStaff_FlameThrower", 700, 6.0F, 2.2F));
        plan.phases.push_back(forward_phase("FireStaff_FlameThrower", 1200, 6.0F, 2.2F));
        plan.phases.push_back(forward_phase("FireStaff_FlameThrower", 1700, 6.0F, 2.2F));
        return plan;

    case AbilityKind::burnOut:
        plan.length = ms(800);
        plan.manaCostId = "FireStaff_Speed_Intro";
        plan.motion = dash_motion(10.0F, 450);
        plan.phases.push_back(forward_phase("FireStaff_FireDash", 320, 10.0F, 2.5F, 0, {status_fx("FireStaff_Burnout_DOT")}));
        return plan;

    // ── Ice Gauntlet (5 new; Ice Pylon already wired -> 6/6) ────────────────
    case AbilityKind::iceSpikes:
        plan.length = ms(750);
        plan.manaCostId = "IceMagic_Spikes";
        plan.phases.push_back(forward_phase("IceMagic_Spikes", 250, 8.0F, 2.0F));
        plan.phases.push_back(ranged_aoe_phase("IceMagic_Spikes_End", 550, 8.0F, 6.0F, 2.5F, {stagger_fx()}));
        return plan;

    case AbilityKind::iceStorm:
        plan.length = ms(750);
        plan.manaCostId = "IceMagic_IceStorm";
        plan.phases.push_back(ranged_aoe_phase("IceMagic_IceStorm", 300, 22.0F, 10.0F, 5.0F, {status_fx("IceMagic_IceStorm")}));
        plan.phases.push_back(ranged_aoe_phase("IceMagic_IceStorm", 1300, 22.0F, 10.0F, 5.0F));
        plan.phases.push_back(ranged_aoe_phase("IceMagic_IceStorm", 2300, 22.0F, 10.0F, 5.0F));
        plan.phases.push_back(ranged_aoe_phase("IceMagic_IceStorm", 3300, 22.0F, 10.0F, 5.0F));
        plan.phases.push_back(ranged_aoe_phase("IceMagic_IceStorm", 4300, 22.0F, 10.0F, 5.0F));
        return plan;

    case AbilityKind::windChill:
        plan.length = ms(900);
        plan.manaCostId = "IceMagic_WindChill";
        plan.phases.push_back(forward_phase("IceMagic_WindChill", 200, 7.0F, 2.5F));
        plan.phases.push_back(forward_phase("IceMagic_WindChill", 650, 7.0F, 2.5F));
        plan.phases.push_back(forward_phase("IceMagic_WindChill", 1100, 7.0F, 2.5F));
        plan.phases.push_back(forward_phase("IceMagic_WindChill_End", 1550, 7.0F, 2.5F, 0, {stagger_fx()}));
        return plan;

    case AbilityKind::iceShower:
        plan.length = ms(650);
        plan.manaCostId = "IceMagic_IceShower";
        plan.phases.push_back(ranged_aoe_phase("", 300, 12.0F, 5.0F, 4.0F,
                                               {status_fx("IceMagic_IceShower_Freeze"), status_fx("IceMagic_Frostbite")}));
        plan.phases.push_back(ranged_aoe_phase("", 1500, 12.0F, 5.0F, 4.0F,
                                               {status_fx("IceMagic_Frostbite")}));
        return plan;

    case AbilityKind::entombed:
        plan.length = ms(850);
        plan.manaCostId = "IceMagic_Entombed";
        plan.selfStatuses = {"IceMagic_Entombed", "IceMagic_Entombed_ManaRegen"};
        plan.cleanse = 3;
        plan.phases.push_back(around_phase("IceMagic_Entombed_Break", 800, 4.0F, {stagger_fx()}));
        return plan;

    // ── Void Gauntlet (6/6) ─────────────────────────────────────────────────
    case AbilityKind::voidBlade:
        // VoidGauntlet_Blade_Light applies VoidGauntlet_Disintegrate via rowEffects.
        plan.length = ms(600);
        plan.manaCostId = "VoidGauntlet_VoidBlade";
        plan.selfStatuses = {"VoidGauntlet_VoidBlade"};
        plan.phases.push_back(forward_phase("VoidGauntlet_Blade_Light", 240, 3.8F, 2.0F));
        return plan;

    case AbilityKind::oblivion:
        plan.length = ms(700);
        plan.manaCostId = "VoidGauntlet_NullChamber";
        plan.selfStatuses = {"VoidGauntlet_NullChamber_Empower"};
        plan.phases.push_back(around_phase("VoidGauntlet_Oblivion", 300, 5.0F));
        plan.phases.push_back(around_phase("VoidGauntlet_Oblivion", 1300, 5.0F));
        plan.phases.push_back(around_phase("VoidGauntlet_Oblivion", 2300, 5.0F));
        plan.phases.push_back(around_phase("VoidGauntlet_Oblivion", 3300, 5.0F));
        plan.phases.push_back(around_phase("VoidGauntlet_Oblivion", 4300, 5.0F));
        return plan;

    case AbilityKind::petrifyingScream:
        // VoidGauntlet_Scream applies VoidGauntlet_Scream root via rowEffects.
        plan.length = ms(650);
        plan.manaCostId = "VoidGauntlet_Scream";
        plan.phases.push_back(forward_phase("VoidGauntlet_Scream", 260, 5.5F, 3.0F));
        return plan;

    case AbilityKind::orbOfDecay:
        // VoidGauntlet_DecayingOrb applies VoidGauntlet_Disintegrate via rowEffects.
        plan.length = ms(650);
        plan.manaCostId = "VoidGauntlet_DecayingOrb";
        plan.phases.push_back(forward_phase("VoidGauntlet_DecayingOrb", 280, 20.0F, 2.0F));
        return plan;

    case AbilityKind::balefulTether:
        plan.length = ms(650);
        plan.manaCostId = "VoidGauntlet_DrainingTether";
        plan.selfStatuses = {"VoidGauntlet_DrainingTether_Empower"};
        plan.phases.push_back(forward_phase("VoidGauntlet_DrainingTether", 260, 16.0F, 2.0F, 1,
                                            {status_fx("VoidGauntlet_DrainingTether_Weaken")}));
        return plan;

    case AbilityKind::essenceRupture:
        // VoidGauntlet_EssenceRupture applies VoidGauntlet_EssenceRupture via rowEffects.
        plan.length = ms(650);
        plan.manaCostId = "VoidGauntlet_EssenceRupture";
        plan.phases.push_back(forward_phase("VoidGauntlet_EssenceRupture", 280, 20.0F, 2.0F, 1));
        return plan;

    // ── Life Staff (3 new; Beacon, Divine Embrace, Sacred Ground already wired -> 6/6)
    case AbilityKind::splashOfLight: {
        plan.length = ms(700);
        HealPlan heal;
        heal.spell = "Spell_Ability_Lifestaff_SplashofLight";
        heal.at = ms(400);
        heal.aoe = true;
        heal.aoeRadius = 25.0F;
        heal.cleanse = 2;
        plan.heal = heal;
        return plan;
    }

    case AbilityKind::orbOfProtection: {
        plan.length = ms(650);
        HealPlan heal;
        heal.spell = "Spell_Ability_LifeStaff_OrbofProtection_AOE";
        heal.at = ms(250);
        heal.aoe = true;
        heal.aoeRadius = 4.0F;
        plan.heal = heal;
        plan.phases.push_back(ranged_aoe_phase("LifeStaff_OrbofProtection_Aoe", 280, 22.0F, 10.0F, 3.0F));
        return plan;
    }

    case AbilityKind::lightsEmbrace: {
        plan.length = ms(700);
        HealPlan heal;
        heal.spell = "Spell_LifeStaff_LightsEmbrace";
        heal.at = ms(500);
        plan.heal = heal;
        return plan;
    }

    // ── Flail (6/6) ─────────────────────────────────────────────────────────
    case AbilityKind::arcaneSmite:
        plan.length = ms(750);
        plan.phases.push_back(forward_phase("1H_Flail_Ability_Slam", 320, 4.0F, 2.5F, 0, {status_fx("Status_Flail_HexDoT")}));
        plan.phases.push_back(around_phase("1H_Flail_Ability_Slam_DoT", 1000, 3.0F));
        return plan;

    case AbilityKind::arcaneEruption:
        plan.length = ms(700);
        plan.selfStatuses = {"Status_Flail_AuraBlast_Empower"};
        plan.phases.push_back(around_phase("1H_Flail_Ability_Blast", 280, 3.5F));
        return plan;

    case AbilityKind::arcaneVortex: {
        plan.length = ms(800);
        plan.phases.push_back(around_phase("1H_Flail_Ability_Burst", 250, 3.5F));
        plan.phases.push_back(around_phase("1H_Flail_Ability_Burst_FollowUp", 600, 3.5F));
        HealPlan heal;
        heal.spell = "Spell_Flail_Burst_ChainHeal";
        heal.at = ms(350);
        heal.aoe = true;
        heal.aoeRadius = 6.0F;
        plan.heal = heal;
        return plan;
    }

    case AbilityKind::barrage:
        plan.length = ms(800);
        plan.motion = dash_motion(7.0F, 350);
        plan.phases.push_back(forward_phase("1H_Flail_Ability_Charge", 250, 7.0F, 2.2F));
        plan.phases.push_back(around_phase("1H_Flail_Ability_Charge_AOE", 560, 3.5F, {stagger_fx()}));
        return plan;

    case AbilityKind::trip:
        plan.length = ms(750);
        plan.phases.push_back(forward_phase("1H_Flail_Ability_Trip", 250, 3.5F, 2.2F, 0, {knockdown_fx()}));
        plan.phases.push_back(forward_phase("1H_Flail_Ability_Trip_FollowUp", 580, 3.6F, 2.0F));
        return plan;

    case AbilityKind::wardingBludgeon:
        plan.length = ms(700);
        plan.phases.push_back(forward_phase("1H_Flail_Ability_DefensiveStrike", 280, 3.5F, 2.2F, 0, {stagger_fx()}));
        return plan;

    default:
        return std::nullopt;
    }
}

} // namespace soulwarden::backend::world

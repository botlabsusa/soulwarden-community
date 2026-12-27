#include "world/runes.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include "core/logging/log.h"
#include "gamedata/perk_data.h"
#include "world/world.h"

namespace soulwarden::backend::world {
namespace {

bool same_text(std::string_view left, std::string_view right) {
    if (left.size() != right.size()) {
        return false;
    }
    for (std::size_t index = 0; index < left.size(); ++index) {
        const auto lower = [](char letter) { return letter >= 'A' && letter <= 'Z' ? static_cast<char>(letter + 32) : letter; };
        if (lower(left[index]) != lower(right[index])) {
            return false;
        }
    }
    return true;
}

bool contains_ci(std::string_view haystack, std::string_view needle) {
    if (needle.empty() || needle.size() > haystack.size()) {
        return false;
    }
    const auto lower = [](char letter) { return letter >= 'A' && letter <= 'Z' ? static_cast<char>(letter + 32) : letter; };
    for (std::size_t i = 0; i + needle.size() <= haystack.size(); ++i) {
        bool match = true;
        for (std::size_t j = 0; j < needle.size(); ++j) {
            if (lower(haystack[i + j]) != lower(needle[j])) {
                match = false;
                break;
            }
        }
        if (match) {
            return true;
        }
    }
    return false;
}

RuneFamily family_of_ability(std::string_view ability) {
    if (same_text(ability, rune_rules::kDetonateAbility)) return RuneFamily::detonate;
    if (same_text(ability, rune_rules::kBileBombAbility)) return RuneFamily::bileBomb;
    if (same_text(ability, rune_rules::kCannonBlastAbility)) return RuneFamily::cannonBlast;
    if (same_text(ability, rune_rules::kGraspingVinesAbility)) return RuneFamily::graspingVines;
    if (same_text(ability, rune_rules::kHereticsFallAbility)) return RuneFamily::hereticsFall;
    if (same_text(ability, rune_rules::kStoneFormAbility)) return RuneFamily::stoneForm;
    if (same_text(ability, rune_rules::kFireStormAbility)) return RuneFamily::fireStorm;
    if (same_text(ability, rune_rules::kSandwormAbility)) return RuneFamily::sandworm;
    if (same_text(ability, rune_rules::kBeastModeAbility)) return RuneFamily::beastMode;
    if (same_text(ability, rune_rules::kSpinningSwordsAbility)) return RuneFamily::spinningSwords;
    return RuneFamily::none;
}

} // namespace

const char* rune_family_text(RuneFamily family) {
    switch (family) {
    case RuneFamily::none: return "None";
    case RuneFamily::detonate: return "Detonate";
    case RuneFamily::bileBomb: return "Bile Bomb";
    case RuneFamily::cannonBlast: return "Cannon Blast";
    case RuneFamily::graspingVines: return "Grasping Vines";
    case RuneFamily::hereticsFall: return "Dark Ascent";
    case RuneFamily::stoneForm: return "Stoneform";
    case RuneFamily::fireStorm: return "Fire Storm";
    case RuneFamily::sandworm: return "The Devourer";
    case RuneFamily::beastMode: return "Primal Fury";
    case RuneFamily::spinningSwords: return "Phantom Blades";
    }
    return "Unknown";
}

const char* rune_verdict_text(RuneVerdict verdict) {
    switch (verdict) {
    case RuneVerdict::activated: return "activated";
    case RuneVerdict::noEntity: return "no character in the world";
    case RuneVerdict::noData: return "no perk data, no ability data, or no combat tables";
    case RuneVerdict::dead: return "the character is dead";
    case RuneVerdict::noRune: return "no heart rune with a rule of this backend";
    case RuneVerdict::notFull: return "the charge is not full";
    case RuneVerdict::active: return "an activation runs";
    }
    return "unknown";
}

std::optional<Runes::EquippedRune> Runes::equipped_rune(const Entity& character) const {
    const ItemInstance* rune = character.equipment.item(paperdoll::kHeartRune);
    const gamedata::PerkData* perks = m_world.perk_data();
    const gamedata::CombatTables* tables = m_world.combat().tables();
    if (rune == nullptr || perks == nullptr || tables == nullptr) {
        return std::nullopt;
    }
    const gamedata::WeaponRow* weapon = tables->weapon_of(rune->itemId);
    if (weapon == nullptr) {
        return std::nullopt;
    }
    const std::vector<std::string>& abilities = perks->rune_abilities(weapon->id);
    for (const std::string& ability : abilities) {
        const RuneFamily fam = family_of_ability(ability);
        if (fam != RuneFamily::none) {
            return EquippedRune{rune, weapon, fam};
        }
    }
    return std::nullopt;
}

RuneFamily Runes::equipped_family(const Entity& character) const {
    const auto eq = equipped_rune(character);
    return eq ? eq->family : RuneFamily::none;
}

bool Runes::has_perk_ability(const std::vector<GearPerk>& perks, std::string_view abilityId) const {
    return std::any_of(perks.begin(), perks.end(), [&](const GearPerk& perk) {
        return std::any_of(perk.perk->abilities.begin(), perk.perk->abilities.end(),
                           [&](const std::string& name) { return same_text(name, abilityId); });
    });
}

void Runes::apply_status_if_present(Entity& target, std::string_view statusId, const StatusSource& source, float overrideSeconds) {
    const gamedata::AbilityData* abilities = m_world.options().abilityData;
    if (abilities == nullptr || !abilities->loaded() || statusId.empty()) {
        return;
    }
    const gamedata::StatusRow* row = abilities->status(statusId);
    if (row == nullptr) {
        return;
    }
    StatusApply how;
    if (overrideSeconds > 0.0F) {
        how.seconds = overrideSeconds;
    } else if (row->duration > 0.0F) {
        how.seconds = row->duration;
    } else {
        how.seconds = 5.0F;
    }
    how.source = source;
    m_world.statuses().apply(target, *row, how);
}

state::WorldPosition Runes::forward_target_center(const Entity& caster, float maxRange, float coneHalfWidth) const {
    // Entity::look is yaw in radians from north (+Y), positive to the left (-X).
    const float fx = -std::sin(caster.look);
    const float fy = std::cos(caster.look);
    state::WorldPosition best = caster.position;
    best.x += fx * std::min(maxRange, 6.0F);
    best.y += fy * std::min(maxRange, 6.0F);
    float bestDist = maxRange + 1.0F;
    m_world.for_each_near(caster.space, caster.position, maxRange, [&](const Entity& entity) {
        if (entity.kind != EntityKind::creature || entity.creature.dead || entity.creature.immune()) {
            return;
        }
        const float dx = entity.position.x - caster.position.x;
        const float dy = entity.position.y - caster.position.y;
        const float along = dx * fx + dy * fy;
        const float perp = std::fabs(dx * (-fy) + dy * fx);
        if (along >= -1.0F && along <= maxRange && perp <= coneHalfWidth) {
            const float dist = std::hypot(dx, dy);
            if (dist < bestDist && m_world.navigation(entity.space).sees(caster.position, entity.position, entity.space)) {
                bestDist = dist;
                best = entity.position;
            }
        }
    });
    return best;
}

unsigned Runes::strike_area(Entity& caster, const EquippedRune& rune, const state::WorldPosition& center, float radius, float height,
                            std::string_view damageRowName, const char* label, const std::vector<std::string>& targetStatuses,
                            const StatusSource& source, float* totalDamageOut) {
    const gamedata::CombatTables* tables = m_world.combat().tables();
    if (tables == nullptr) {
        return 0;
    }
    const std::optional<std::uint32_t> row = tables->row_index(damageRowName);
    if (!row) {
        return 0;
    }
    const float h = std::max(height, 0.5F);
    std::vector<std::pair<float, EntityId>> found_;
    m_world.for_each_near(caster.space, center, radius, [&](Entity& entity) {
        if (entity.kind == EntityKind::creature && !entity.creature.dead && std::fabs(entity.position.z - center.z) <= h) {
            found_.emplace_back(horizontal_distance(entity.position, center), entity.id);
        }
    });
    std::sort(found_.begin(), found_.end());
    const std::string itemId = rune.item->itemId;
    const std::uint32_t gearScore = rune.item->gearScore;
    const gamedata::WeaponRow* weapon = rune.weapon;
    const EntityId casterId = caster.id;
    unsigned hits = 0;
    float totalDmg = 0.0F;
    for (const auto& [away, id] : found_) {
        if (hits >= rune_rules::kExplosionMost) {
            break;
        }
        Entity* liveCaster = m_world.find(casterId);
        Entity* target = m_world.creatures().find(id);
        if (liveCaster == nullptr || target == nullptr || target->creature.dead || target->creature.immune()) {
            continue;
        }
        if (!m_world.navigation(target->space).sees(center, target->position, target->space)) {
            continue;
        }
        const float hpBefore = target->vitals.health;
        const HitResult result = m_world.combat().strike(*liveCaster, *target,
                                                         HitWeapon{itemId, paperdoll::kHeartRune, weapon, gearScore, {}}, *row, 1.0F, label);
        if (result.verdict == HitVerdict::accepted) {
            ++hits;
            ++m_counts.explosionHits;
            totalDmg += std::max(0.0F, hpBefore - target->vitals.health);
            if (!target->creature.dead) {
                for (const std::string& statusId : targetStatuses) {
                    apply_status_if_present(*target, statusId, source);
                }
            }
        }
    }
    if (totalDamageOut != nullptr) {
        *totalDamageOut = totalDmg;
    }
    return hits;
}

unsigned Runes::strike_corridor(Entity& caster, const EquippedRune& rune, float length, float halfWidth, float height,
                                std::string_view damageRowName, const char* label, const std::vector<std::string>& targetStatuses,
                                const StatusSource& source) {
    const gamedata::CombatTables* tables = m_world.combat().tables();
    if (tables == nullptr) {
        return 0;
    }
    const std::optional<std::uint32_t> row = tables->row_index(damageRowName);
    if (!row) {
        return 0;
    }
    const float fx = -std::sin(caster.look);
    const float fy = std::cos(caster.look);
    const state::WorldPosition origin = caster.position;
    const float h = std::max(height, 0.5F);
    std::vector<std::pair<float, EntityId>> found_;
    m_world.for_each_near(caster.space, origin, length + halfWidth, [&](Entity& entity) {
        if (entity.kind != EntityKind::creature || entity.creature.dead || std::fabs(entity.position.z - origin.z) > h) {
            return;
        }
        const float dx = entity.position.x - origin.x;
        const float dy = entity.position.y - origin.y;
        const float along = dx * fx + dy * fy;
        const float perp = std::fabs(dx * (-fy) + dy * fx);
        if (along >= -1.0F && along <= length && perp <= halfWidth) {
            found_.emplace_back(std::max(0.0F, along), entity.id);
        }
    });
    std::sort(found_.begin(), found_.end());
    const std::string itemId = rune.item->itemId;
    const std::uint32_t gearScore = rune.item->gearScore;
    const gamedata::WeaponRow* weapon = rune.weapon;
    const EntityId casterId = caster.id;
    unsigned hits = 0;
    for (const auto& [along, id] : found_) {
        if (hits >= rune_rules::kExplosionMost) {
            break;
        }
        Entity* liveCaster = m_world.find(casterId);
        Entity* target = m_world.creatures().find(id);
        if (liveCaster == nullptr || target == nullptr || target->creature.dead || target->creature.immune()) {
            continue;
        }
        if (!m_world.navigation(target->space).sees(origin, target->position, target->space)) {
            continue;
        }
        const HitResult result = m_world.combat().strike(*liveCaster, *target,
                                                         HitWeapon{itemId, paperdoll::kHeartRune, weapon, gearScore, {}}, *row, 1.0F, label);
        if (result.verdict == HitVerdict::accepted) {
            ++hits;
            ++m_counts.explosionHits;
            if (!target->creature.dead) {
                for (const std::string& statusId : targetStatuses) {
                    apply_status_if_present(*target, statusId, source);
                }
            }
        }
    }
    return hits;
}

void Runes::gain(Entity& character, float amount) {
    if (character.kind != EntityKind::player || character.life.dead || !(amount > 0.0F) || !equipped_rune(character)) {
        return;
    }
    CharacterState& state = m_characters[character.characterId];
    const float before = state.charge;
    state.charge = std::min(state.charge + std::min(amount, rune_rules::kGainMost), rune_rules::kChargeMax);
    if (state.charge != before) {
        ++m_counts.gains;
        publish(character, state);
    }
}

void Runes::publish(Entity& character, const CharacterState& state) {
    const float percent = std::clamp(state.charge / rune_rules::kChargeMax * 100.0F, 0.0F, 100.0F);
    if (std::floor(percent) != std::floor(character.runeCharge) || (percent == 0.0F) != (character.runeCharge == 0.0F)) {
        character.runeCharge = percent;
        m_world.touch(character.id, ComponentKey::charge);
    } else {
        character.runeCharge = percent;
    }
}

RuneVerdict Runes::activate(SessionId session) {
    const Entity* character = m_world.entity_of(session);
    if (character == nullptr) {
        return counted(RuneVerdict::noEntity);
    }
    return activate_character(character->characterId);
}

RuneVerdict Runes::activate_character(const std::string& characterId) {
    Entity* character = m_world.find_character(characterId);
    if (character == nullptr) {
        return counted(RuneVerdict::noEntity);
    }
    const gamedata::AbilityData* abilities = m_world.options().abilityData;
    const gamedata::CombatTables* tables = m_world.combat().tables();
    if (m_world.perk_data() == nullptr || abilities == nullptr || !abilities->loaded() || tables == nullptr) {
        return counted(RuneVerdict::noData);
    }
    if (character->life.dead) {
        return counted(RuneVerdict::dead);
    }
    const std::optional<EquippedRune> rune = equipped_rune(*character);
    if (!rune) {
        return counted(RuneVerdict::noRune);
    }
    CharacterState& state = m_characters[characterId];

    // Special case: Primal Fury (BeastMode) can be toggled off early by pressing G again while active!
    if (rune->family == RuneFamily::beastMode) {
        const bool inBeastMode = std::any_of(character->statuses.begin(), character->statuses.end(), [](const ActiveStatus& st) {
            return st.source.kind == StatusSourceKind::rune && same_text(st.status, "Status_Rune_BeastMode");
        });
        if (inBeastMode) {
            (void)m_world.statuses().remove(
                *character, [](const ActiveStatus& st) { return st.source.kind == StatusSourceKind::rune; }, StatusEnd::replaced);
            const StatusSource src{StatusSourceKind::rune, "beastmode-end", paperdoll::kHeartRune, character->id};
            ++m_counts.explosions;
            (void)strike_area(*character, *rune, character->position, 3.0F, 5.0F, "Rune_BeastMode_Deactivate", "Primal Fury End", {}, src);
            return counted(RuneVerdict::activated);
        }
    }

    // A status of an activation runs (the status system has it, with the source "rune").
    if (std::any_of(character->statuses.begin(), character->statuses.end(),
                    [](const ActiveStatus& status) { return status.source.kind == StatusSourceKind::rune; })) {
        return counted(RuneVerdict::active);
    }
    // The action needs a full charge.
    if (state.charge < rune_rules::kChargeMax - 0.01F) {
        return counted(RuneVerdict::notFull);
    }

    const std::vector<GearPerk> perks = m_world.gear().perks_of(*character);
    const std::uint64_t activation = m_nextActivation++;
    const StatusSource runeSource{StatusSourceKind::rune, "activation " + std::to_string(activation), paperdoll::kHeartRune, character->id};
    const StatusSource debuffSource{StatusSourceKind::ability, "rune " + std::to_string(activation), paperdoll::kHeartRune, character->id};
    const std::string mark = log::session_mark(character->owner, characterId);
    const log::Context logCtx(mark);

    switch (rune->family) {
    case RuneFamily::detonate: {
        std::string statusId = rune_rules::kDetonateStatus;
        for (const auto& [ability, status] : rune_rules::kDetonateVariants) {
            if (has_perk_ability(perks, ability) && abilities->status(status) != nullptr) {
                statusId = status;
                break;
            }
        }
        const gamedata::StatusRow* status = abilities->status(statusId);
        if (status == nullptr || !chain_complete(*character, *status)) {
            return counted(RuneVerdict::noData);
        }
        state.charge = 0.0F;
        const float seconds = std::max(status->duration, 0.0F);
        publish(*character, state);
        log::write("world: heart rune: %s activates Detonate with the status %s: the explosion comes in %.1f s",
                   character->name.c_str(), status->id.c_str(), static_cast<double>(seconds));
        StatusApply how;
        how.seconds = seconds;
        how.source = runeSource;
        m_world.statuses().apply(*character, *status, how);
        return counted(RuneVerdict::activated);
    }

    case RuneFamily::bileBomb: {
        if (!tables->row_index("Rune_BileBomb_Projectile")) {
            return counted(RuneVerdict::noData);
        }
        state.charge = 0.0F;
        publish(*character, state);
        const bool isDom = has_perk_ability(perks, "Heartgem_Rune_BileBomb_Dominator");
        const bool isGrt = has_perk_ability(perks, "Heartgem_Rune_BileBomb_Greater");
        const bool isSrv = has_perk_ability(perks, "Heartgem_Rune_BileBomb_Survivor");
        const bool isMaj = has_perk_ability(perks, "Heartgem_Rune_BileBomb_Major");
        std::vector<std::string> targetStatuses;
        if (isDom) targetStatuses.emplace_back("Rune_BileBomb_Dominator");
        else if (isGrt) targetStatuses.emplace_back("Rune_BileBomb_Greater");
        else if (isSrv) targetStatuses.emplace_back("Rune_BileBomb_Survivor");
        else targetStatuses.emplace_back("Rune_BileBomb");
        if (isMaj) targetStatuses.emplace_back("Rune_BileBomb_Major");
        const state::WorldPosition center = forward_target_center(*character, 15.0F, 3.5F);
        ++m_counts.explosions;
        const unsigned hits = strike_area(*character, *rune, center, 3.5F, 5.0F, "Rune_BileBomb_Projectile", "Bile Bomb", targetStatuses, debuffSource);
        if (isSrv && hits > 0) {
            apply_status_if_present(*character, "Rune_BileBomb_Survivor_Heal", debuffSource);
            HealRequest heal;
            heal.amount = std::max(150.0F, character->vitals.healthMax * 0.10F);
            heal.healer = character->id;
            heal.what = "Rune_BileBomb_Survivor_Heal";
            (void)m_world.health().heal(*character, heal);
        }
        log::write("world: heart rune: %s activates Bile Bomb at %.1f %.1f: %u hit(s)", character->name.c_str(),
                   static_cast<double>(center.x), static_cast<double>(center.y), hits);
        return counted(RuneVerdict::activated);
    }

    case RuneFamily::cannonBlast: {
        const bool isDom = has_perk_ability(perks, "Heartgem_Rune_CannonBlast_Dominator");
        const bool isGrt = has_perk_ability(perks, "Heartgem_Rune_CannonBlast_Greater");
        const bool isSrv = has_perk_ability(perks, "Heartgem_Rune_CannonBlast_Survivor");
        const char* dmgRow = "Rune_CannonBlast_Projectile";
        if (isDom && tables->row_index("Rune_CannonBlast_Projectile_Dominator")) dmgRow = "Rune_CannonBlast_Projectile_Dominator";
        else if (isGrt && tables->row_index("Rune_CannonBlast_Projectile_Greater")) dmgRow = "Rune_CannonBlast_Projectile_Greater";
        else if (isSrv && tables->row_index("Rune_CannonBlast_Projectile_Survivor")) dmgRow = "Rune_CannonBlast_Projectile_Survivor";
        if (!tables->row_index(dmgRow)) {
            return counted(RuneVerdict::noData);
        }
        state.charge = 0.0F;
        publish(*character, state);
        const state::WorldPosition center = forward_target_center(*character, 18.0F, 3.0F);
        ++m_counts.explosions;
        const unsigned hits =
            strike_area(*character, *rune, center, 3.0F, 5.0F, dmgRow, "Cannon Blast", {"Rune_CannonBlast_Burn"}, debuffSource);
        log::write("world: heart rune: %s activates Cannon Blast (%s) at %.1f %.1f: %u hit(s)", character->name.c_str(), dmgRow,
                   static_cast<double>(center.x), static_cast<double>(center.y), hits);
        return counted(RuneVerdict::activated);
    }

    case RuneFamily::graspingVines: {
        if (!tables->row_index("Rune_GraspingVines")) {
            return counted(RuneVerdict::noData);
        }
        state.charge = 0.0F;
        publish(*character, state);
        const bool isDom = has_perk_ability(perks, "Heartgem_Rune_GraspingVines_Dominator");
        const bool isSrv = has_perk_ability(perks, "Heartgem_Rune_GraspingVines_Survivor");
        const bool isMaj = has_perk_ability(perks, "Heartgem_Rune_GraspingVines_Major");
        std::vector<std::string> targetStatuses{"Rune_GraspingVines"};
        if (isMaj) targetStatuses.emplace_back("Rune_GraspingVines_Major");
        if (isDom) {
            targetStatuses.emplace_back("Rune_GraspingVines_Dominator_Rend");
            targetStatuses.emplace_back("Rune_GraspingVines_Dominator_ReduceStamRegen");
        }
        ++m_counts.explosions;
        const unsigned hits =
            strike_area(*character, *rune, character->position, 4.0F, 5.0F, "Rune_GraspingVines", "Grasping Vines", targetStatuses, debuffSource);
        if (isSrv) {
            apply_status_if_present(*character, "Rune_GraspingVines_Survivor", debuffSource);
        }
        log::write("world: heart rune: %s activates Grasping Vines: %u hit(s)", character->name.c_str(), hits);
        return counted(RuneVerdict::activated);
    }

    case RuneFamily::hereticsFall: {
        const bool isDom = has_perk_ability(perks, "Heartgem_Rune_HereticsFall_Dominator");
        const bool isGrt = has_perk_ability(perks, "Heartgem_Rune_HereticsFall_Greater");
        const bool isSrv = has_perk_ability(perks, "Heartgem_Rune_HereticsFall_Survivor");
        const bool isMaj = has_perk_ability(perks, "Heartgem_Rune_HereticsFall_Major");
        const char* dmgRow = (isDom && tables->row_index("Rune_HereticFall_AoE_Dominator")) ? "Rune_HereticFall_AoE_Dominator" : "Rune_HereticFall_AoE";
        if (!tables->row_index(dmgRow)) {
            return counted(RuneVerdict::noData);
        }
        state.charge = 0.0F;
        publish(*character, state);
        std::vector<std::string> targetStatuses;
        if (isGrt) targetStatuses.emplace_back("Rune_HereticsFall_Greater");
        float totalDmg = 0.0F;
        ++m_counts.explosions;
        const unsigned hits =
            strike_area(*character, *rune, character->position, 4.0F, 5.0F, dmgRow, "Dark Ascent", targetStatuses, debuffSource, &totalDmg);
        if (isSrv) {
            apply_status_if_present(*character, "Rune_HereticsFall_Survivor", debuffSource);
        }
        if ((isMaj || isDom || isGrt || isSrv) && totalDmg > 0.0F) {
            HealRequest leech;
            leech.amount = totalDmg * 0.25F;
            leech.healer = character->id;
            leech.what = "DarkAscent_Leech";
            (void)m_world.health().heal(*character, leech);
        }
        log::write("world: heart rune: %s activates Dark Ascent (%s): %u hit(s)", character->name.c_str(), dmgRow, hits);
        return counted(RuneVerdict::activated);
    }

    case RuneFamily::stoneForm: {
        std::string statusId = "Rune_StoneForm";
        if (has_perk_ability(perks, "Heartgem_Rune_StoneForm_Dominator") && abilities->status("Rune_StoneForm_Dominator") != nullptr) {
            statusId = "Rune_StoneForm_Dominator";
        } else if (has_perk_ability(perks, "Heartgem_Rune_StoneForm_Greater") && abilities->status("Rune_StoneForm_Greater") != nullptr) {
            statusId = "Rune_StoneForm_Greater";
        } else if (has_perk_ability(perks, "Heartgem_Rune_StoneForm_Survivor") && abilities->status("Rune_StoneForm_Survivor") != nullptr) {
            statusId = "Rune_StoneForm_Survivor";
        } else if (has_perk_ability(perks, "Heartgem_Rune_StoneForm_Major") && abilities->status("Rune_StoneForm_Major") != nullptr) {
            statusId = "Rune_StoneForm_Major";
        }
        const gamedata::StatusRow* status = abilities->status(statusId);
        if (status == nullptr) {
            return counted(RuneVerdict::noData);
        }
        state.charge = 0.0F;
        publish(*character, state);
        // Cleanse debuffs/CC on caster on Stoneform activation.
        (void)m_world.statuses().remove(
            *character,
            [&](const ActiveStatus& st) {
                const gamedata::StatusRow* row = abilities->status(st.status);
                if (row == nullptr) return false;
                const std::string_view cats = row->cells.text("EffectCategories");
                return contains_ci(cats, "Debuff") || contains_ci(cats, "CC") || contains_ci(cats, "Root") || contains_ci(cats, "Slow");
            },
            StatusEnd::replaced);
        StatusApply how;
        how.seconds = std::max(status->duration, 4.0F);
        how.source = runeSource;
        m_world.statuses().apply(*character, *status, how);
        if (same_text(statusId, "Rune_StoneForm_Survivor")) {
            HealRequest heal;
            heal.amount = std::max(200.0F, character->vitals.healthMax * 0.15F);
            heal.healer = character->id;
            heal.what = "Rune_StoneForm_Survivor";
            (void)m_world.health().heal(*character, heal);
        }
        log::write("world: heart rune: %s activates Stoneform (%s) for %.1f s", character->name.c_str(), status->id.c_str(),
                   static_cast<double>(how.seconds));
        return counted(RuneVerdict::activated);
    }

    case RuneFamily::fireStorm: {
        const bool isDom = has_perk_ability(perks, "Heartgem_Rune_FireStorm_Dominator");
        const bool isGrt = has_perk_ability(perks, "Heartgem_Rune_FireStorm_Greater");
        const bool isSrv = has_perk_ability(perks, "Heartgem_Rune_FireStorm_Survivor");
        const bool isMaj = has_perk_ability(perks, "Heartgem_Rune_FireStorm_Major");
        const char* dmgRow = (isDom && tables->row_index("Rune_FireStorm_AOE_Dominator")) ? "Rune_FireStorm_AOE_Dominator" : "Rune_FireStorm_AOE";
        if (!tables->row_index(dmgRow)) {
            return counted(RuneVerdict::noData);
        }
        state.charge = 0.0F;
        publish(*character, state);
        std::vector<std::string> targetStatuses;
        if (isSrv) targetStatuses.emplace_back("Status_Rune_FireStorm_Survivor_DoT");
        else targetStatuses.emplace_back("Rune_FireStorm_DoT");
        if (isMaj || isDom) targetStatuses.emplace_back("Status_Rune_FireStorm_Major");
        ++m_counts.explosions;
        const unsigned hits =
            strike_corridor(*character, *rune, 17.0F, 2.5F, 5.0F, dmgRow, "Fire Storm", targetStatuses, debuffSource);
        apply_status_if_present(*character, "Rune_FireStorm_Empower", debuffSource);
        if (isGrt) apply_status_if_present(*character, "Status_Rune_FireStorm_Greater", debuffSource);
        if (isSrv) {
            (void)m_world.statuses().remove(
                *character,
                [&](const ActiveStatus& st) {
                    const gamedata::StatusRow* row = abilities->status(st.status);
                    return row != nullptr && contains_ci(row->cells.text("EffectCategories"), "DoT");
                },
                StatusEnd::replaced);
        }
        log::write("world: heart rune: %s activates Fire Storm (%s): %u hit(s)", character->name.c_str(), dmgRow, hits);
        return counted(RuneVerdict::activated);
    }

    case RuneFamily::sandworm: {
        if (!tables->row_index("Rune_Sandworm")) {
            return counted(RuneVerdict::noData);
        }
        state.charge = 0.0F;
        publish(*character, state);
        apply_status_if_present(*character, "Status_Rune_Sandworm_Uninterruptible", debuffSource);
        const state::WorldPosition center = forward_target_center(*character, 15.0F, 3.0F);
        const std::vector<std::string> targetStatuses{"Status_Rune_Sandworm_Slow", "Status_Rune_Sandworm_Poison"};
        ++m_counts.explosions;
        unsigned hits = strike_area(*character, *rune, center, 2.5F, 5.0F, "Rune_Sandworm", "The Devourer", targetStatuses, debuffSource);
        if (tables->row_index("Rune_Sandworm_Chomp")) {
            hits += strike_area(*character, *rune, center, 2.0F, 5.0F, "Rune_Sandworm_Chomp", "The Devourer Chomp", {}, debuffSource);
        }
        log::write("world: heart rune: %s activates The Devourer at %.1f %.1f: %u hit(s)", character->name.c_str(),
                   static_cast<double>(center.x), static_cast<double>(center.y), hits);
        return counted(RuneVerdict::activated);
    }

    case RuneFamily::beastMode: {
        if (!tables->row_index("Rune_BeastMode_Activate")) {
            return counted(RuneVerdict::noData);
        }
        state.charge = 0.0F;
        publish(*character, state);
        const bool isDom = has_perk_ability(perks, "Heartgem_Rune_BeastMode_Dominator");
        const bool isGrt = has_perk_ability(perks, "Heartgem_Rune_BeastMode_Greater");
        const bool isSrv = has_perk_ability(perks, "Heartgem_Rune_BeastMode_Survivor");
        ++m_counts.explosions;
        const unsigned hits =
            strike_area(*character, *rune, character->position, 3.0F, 5.0F, "Rune_BeastMode_Activate", "Primal Fury", {}, debuffSource);
        apply_status_if_present(*character, "Status_Rune_BeastMode", runeSource, 10.0F);
        if (isDom) apply_status_if_present(*character, "Status_Rune_BeastMode_Dominator_Buff", runeSource, 10.0F);
        else if (isGrt) apply_status_if_present(*character, "Status_Rune_BeastMode_Greater_Buff", runeSource, 10.0F);
        else if (isSrv) apply_status_if_present(*character, "Status_Rune_BeastMode_Survivor_Buff", runeSource, 10.0F);
        log::write("world: heart rune: %s activates Primal Fury (10 s): %u hit(s)", character->name.c_str(), hits);
        return counted(RuneVerdict::activated);
    }

    case RuneFamily::spinningSwords: {
        const bool isDom = has_perk_ability(perks, "Heartgem_Rune_SpinningSwords_Dominator");
        const char* dmgRow = (isDom && tables->row_index("Rune_SpinningSwords_Dominator")) ? "Rune_SpinningSwords_Dominator" : "Rune_SpinningSwords";
        if (!tables->row_index(dmgRow)) {
            return counted(RuneVerdict::noData);
        }
        state.charge = 0.0F;
        publish(*character, state);
        apply_status_if_present(*character, "Status_Rune_SpinningSwords_Tracker", runeSource, 7.0F);
        const std::vector<std::string> targetStatuses{"Status_Rune_SpinningSwords_Slow", "Status_Rune_SpinningSwords_DodgeSuppressant"};
        ++m_counts.explosions;
        ++m_counts.pulses;
        const unsigned hits =
            strike_area(*character, *rune, character->position, 4.0F, 5.0F, dmgRow, "Phantom Blades", targetStatuses, debuffSource);
        // Schedule 9 remaining pulses every 0.7 s (total 10 pulses over 7.0 s).
        PulseState pulse;
        pulse.itemId = rune->item->itemId;
        pulse.gearScore = rune->item->gearScore;
        pulse.damageRow = dmgRow;
        pulse.radius = 4.0F;
        pulse.height = 5.0F;
        pulse.pulsesLeft = 9;
        pulse.interval = std::chrono::milliseconds(700);
        pulse.nextPulse = m_world.clock().now() + pulse.interval;
        pulse.activation = activation;
        state.pulse = std::move(pulse);
        log::write("world: heart rune: %s activates Phantom Blades (%s, 7 s): initial %u hit(s)", character->name.c_str(), dmgRow, hits);
        return counted(RuneVerdict::activated);
    }

    case RuneFamily::none:
        return counted(RuneVerdict::noRune);
    }
    return counted(RuneVerdict::noRune);
}

void Runes::tick() {
    const WorldClock::time_point now = m_world.clock().now();
    const gamedata::CombatTables* tables = m_world.combat().tables();
    for (auto& [characterId, state] : m_characters) {
        if (!state.pulse) {
            continue;
        }
        Entity* character = m_world.find_character(characterId);
        if (character == nullptr || character->life.dead || tables == nullptr) {
            state.pulse.reset();
            continue;
        }
        if (now < state.pulse->nextPulse) {
            continue;
        }
        const gamedata::WeaponRow* weapon = tables->weapon_of(state.pulse->itemId);
        const ItemInstance* equipped = character->equipment.item(paperdoll::kHeartRune);
        if (weapon == nullptr || equipped == nullptr) {
            state.pulse.reset();
            continue;
        }
        EquippedRune eq{equipped, weapon, RuneFamily::spinningSwords};
        const StatusSource debuffSource{StatusSourceKind::ability, "rune-pulse " + std::to_string(state.pulse->activation),
                                        paperdoll::kHeartRune, character->id};
        ++m_counts.pulses;
        (void)strike_area(*character, eq, character->position, state.pulse->radius, state.pulse->height, state.pulse->damageRow,
                          "Phantom Blades", {"Status_Rune_SpinningSwords_Slow"}, debuffSource);
        if (state.pulse->pulsesLeft <= 1) {
            state.pulse.reset();
        } else {
            --state.pulse->pulsesLeft;
            state.pulse->nextPulse = now + state.pulse->interval;
        }
    }
}

bool Runes::chain_complete(const Entity& character, const gamedata::StatusRow& status) const {
    const gamedata::AbilityData* abilities = m_world.options().abilityData;
    const gamedata::CombatTables* tables = m_world.combat().tables();
    const auto rune = equipped_rune(character);
    if (abilities == nullptr || tables == nullptr || !rune || rune->family != RuneFamily::detonate
        || abilities->spell(rune_rules::kDetonateSpell) == nullptr || !tables->row_index(rune_rules::kDetonateRow)) {
        return false;
    }
    const std::string_view links = status.cells.text("OnEndStatusEffect");
    std::size_t start = 0;
    while (start <= links.size()) {
        std::size_t end = links.find_first_of("+,", start);
        if (end == std::string_view::npos) {
            end = links.size();
        }
        std::string_view part = links.substr(start, end - start);
        while (!part.empty() && part.front() == ' ') part.remove_prefix(1);
        while (!part.empty() && part.back() == ' ') part.remove_suffix(1);
        const gamedata::StatusRow* next = part.empty() ? nullptr : abilities->status(part);
        if (next != nullptr && same_text(next->cells.text("CastSpell"), rune_rules::kDetonateSpell)) {
            return true;
        }
        start = end + 1;
    }
    return false;
}

void Runes::left(Entity& character) {
    if (const auto found = m_characters.find(character.characterId); found != m_characters.end()) {
        found->second.pulse.reset();
    }
    (void)m_world.statuses().remove(
        character, [](const ActiveStatus& status) { return status.source.kind == StatusSourceKind::rune; }, StatusEnd::leave);
}

bool Runes::status_spell(Entity& character, std::string_view spell, const StatusSource& source) {
    (void)source;
    if (same_text(spell, rune_rules::kDetonateSpell)) {
        explode(character, rune_rules::kDetonateSpell, rune_rules::kDetonateRow, "Detonate");
        return true;
    }
    if (same_text(spell, rune_rules::kStoneFormDominatorSpell)) {
        explode(character, rune_rules::kStoneFormDominatorSpell, rune_rules::kStoneFormDominatorRow, "Stoneform Dominator");
        return true;
    }
    return false;
}

void Runes::explode(Entity& start, std::string_view spellName, std::string_view rowName, const char* label) {
    const std::string characterId = start.characterId;
    Entity* character = &start;
    const gamedata::AbilityData* abilities = m_world.options().abilityData;
    const gamedata::CombatTables* tables = m_world.combat().tables();
    const auto rune = equipped_rune(*character);
    if (character->life.dead || !rune || abilities == nullptr || tables == nullptr) {
        ++m_counts.cancelled;
        return;
    }
    const gamedata::SpellRow* spell = abilities->spell(spellName);
    const std::optional<std::uint32_t> row = tables->row_index(rowName);
    if (spell == nullptr || !row) {
        ++m_counts.cancelled;
        return;
    }
    ++m_counts.explosions;
    const state::WorldPosition center = character->position;
    const StatusSource noStatus{StatusSourceKind::ability, label, paperdoll::kHeartRune, character->id};
    const unsigned hits = strike_area(*character, *rune, center, spell->radius, spell->height, rowName, label, {}, noStatus);
    const std::string mark = log::session_mark(character->owner, characterId);
    const log::Context context(mark);
    log::write("world: heart rune: the explosion of %s at %.2f %.2f %.2f (radius %.1f m): %u hit(s)",
               label,
               static_cast<double>(center.x),
               static_cast<double>(center.y),
               static_cast<double>(center.z),
               static_cast<double>(spell->radius),
               hits);
}

bool Runes::set_charge(const std::string& characterId, float percent) {
    Entity* character = m_world.find_character(characterId);
    if (character == nullptr || !std::isfinite(percent)) {
        return false;
    }
    CharacterState& state = m_characters[characterId];
    state.charge = std::clamp(percent, 0.0F, 100.0F) / 100.0F * rune_rules::kChargeMax;
    publish(*character, state);
    return true;
}

void Runes::entered(Entity& character) {
    const auto found = m_characters.find(character.characterId);
    if (found != m_characters.end()) {
        character.runeCharge = std::clamp(found->second.charge / rune_rules::kChargeMax * 100.0F, 0.0F, 100.0F);
    }
}

float Runes::percent_of(const std::string& characterId) const {
    const auto found = m_characters.find(characterId);
    return found == m_characters.end() ? 0.0F : std::clamp(found->second.charge / rune_rules::kChargeMax * 100.0F, 0.0F, 100.0F);
}

} // namespace soulwarden::backend::world

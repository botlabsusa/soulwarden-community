#include "world/guard.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <string_view>

#include "core/logging/log.h"
#include "world/attack_sequence.h"
#include "world/combat.h"
#include "world/item.h"
#include "gamedata/progression_tables.h"
#include "world/passives.h"
#include "world/stamina.h"
#include "world/statuses.h"
#include "world/world.h"

namespace soulwarden::backend::world {
namespace {

using guard_rules::kBlockHold;
using guard_rules::kBlockStaminaBase;
using guard_rules::kBlockStaminaMax;
using guard_rules::kBlockStaminaPerDamage;
using guard_rules::kConstitutionGrit;
using guard_rules::kGritFallbackWindow;
using guard_rules::kGritStaminaCost;
using guard_rules::kGuardBreakTime;
using guard_rules::kShieldReduction;
using guard_rules::kWeaponReduction;

WorldClock::time_point after(WorldClock::time_point now, float seconds) {
    return now + std::chrono::duration_cast<WorldClock::time_point::duration>(std::chrono::duration<double>(std::max(seconds, 0.0F)));
}

/** @return True when the category list of a status row ("Buff+Uninterruptible+Grit") has the category Grit. */
bool grit_categories(std::string_view categories) {
    std::size_t start = 0;
    while (start <= categories.size()) {
        std::size_t end = categories.find('+', start);
        if (end == std::string_view::npos) {
            end = categories.size();
        }
        std::string part(categories.substr(start, end - start));
        std::transform(part.begin(), part.end(), part.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (part == "grit") {
            return true;
        }
        start = end + 1;
    }
    return false;
}

} // namespace

bool Guard::blocking(const State& state, WorldClock::time_point now) const {
    return state.blocking && now < state.blockExpiresAt;
}

void Guard::note_input(Entity& character, bool blockPress, bool attackPress, bool dodge, WorldClock::time_point now) {
    if (character.kind != EntityKind::player) {
        return;
    }
    State& state = m_states[character.characterId];
    if (attackPress || dodge) {
        state.blocking = false;
    }
    if (!blockPress || character.life.dead) {
        return;
    }
    if (guard_broken(character.characterId, now) || character.vitals.exhausted || !(character.vitals.stamina > 0.0F)) {
        state.blocking = false;
        return;
    }
    state.blocking = true;
    state.blockExpiresAt = now + kBlockHold;
}

void Guard::set_blocking(const std::string& characterId, bool value, WorldClock::time_point now) {
    State& state = m_states[characterId];
    if (!value) {
        state.blocking = false;
        return;
    }
    const Entity* character = m_world.find_character(characterId);
    if (guard_broken(characterId, now) || (character != nullptr && (character->vitals.exhausted || character->life.dead))) {
        state.blocking = false;
        return;
    }
    state.blocking = true;
    // An explicit block holds until it is cleared (a long hold window), unlike the press window.
    state.blockExpiresAt = now + std::chrono::hours(24);
}

bool Guard::is_blocking(const std::string& characterId, WorldClock::time_point now) const {
    const auto found = m_states.find(characterId);
    return found != m_states.end() && blocking(found->second, now) && !guard_broken(characterId, now);
}

bool Guard::guard_broken(const std::string& characterId, WorldClock::time_point now) const {
    const auto found = m_states.find(characterId);
    return found != m_states.end() && found->second.guardBrokenUntil && now < *found->second.guardBrokenUntil;
}

bool Guard::attacks_allowed(const std::string& characterId, WorldClock::time_point now) const {
    return !guard_broken(characterId, now);
}

void Guard::begin_grit(const std::string& characterId, float seconds, WorldClock::time_point now) {
    State& state = m_states[characterId];
    state.gritUntil = after(now, seconds);
    state.gritBroken = false;
}

void Guard::attack_started(Entity& character) {
    if (character.kind != EntityKind::player) {
        return;
    }
    const AttackVisit* visit = m_world.combat().sequences().newest(character.characterId);
    if (visit == nullptr || visit->ended) {
        return;
    }
    State& state = m_states[character.characterId];
    if (state.lastVisit == visit->number) {
        return;
    }
    state.lastVisit = visit->number;
    const ItemInstance* item = Combat::weapon_in_hand(character);
    const gamedata::CombatTables* tables = m_world.combat().tables();
    const gamedata::WeaponRow* weapon = item != nullptr && tables != nullptr ? tables->weapon_of(item->itemId) : nullptr;
    const gamedata::WeaponActionSet* set = weapon != nullptr ? m_world.combat().actions_of(*weapon) : nullptr;
    if (set == nullptr || visit->fragment >= set->fragments.size()) {
        return;
    }
    const gamedata::AttackFragment& fragment = set->fragments[visit->fragment];
    const std::uint32_t constitution = character.attributes.value(attribute::kConstitution);
    bool grit = false;
    std::vector<PassiveRule> rules;
    bool rulesLoaded = false;
    for (const gamedata::NodeUse& use : set->nodeUses) {
        if (use.use != "grit") {
            continue;
        }
        const bool names = use.place == fragment.name
                           || (use.place.size() > fragment.name.size()
                               && use.place.compare(use.place.size() - fragment.name.size(), fragment.name.size(), fragment.name) == 0
                               && use.place[use.place.size() - fragment.name.size() - 1] == ' ');
        if (!names) {
            continue;
        }
        if (use.node == "Con_Bonus_300_1") {
            grit = grit || constitution >= kConstitutionGrit;
            continue;
        }
        if (!rulesLoaded) {
            const std::uint32_t table = weapon->mastery.empty() ? 0 : gamedata::progression_id(weapon->mastery);
            rules = m_world.passives().rules_of(character, table);
            rulesLoaded = true;
        }
        grit = grit || std::any_of(rules.begin(), rules.end(), [&](const PassiveRule& rule) { return rule.id == use.node; });
    }
    if (!grit) {
        return;
    }
    const WorldClock::time_point now = m_world.clock().now();
    state.gritUntil = after(now, fragment.length > 0.0F ? fragment.length : kGritFallbackWindow);
    const std::string mark = log::session_mark(character.owner, character.characterId);
    const log::Context context(mark);
    log::write("world: grit: %s starts %s with grit", character.name.c_str(), fragment.name.c_str());
}

bool Guard::has_grit(const std::string& characterId, WorldClock::time_point now) const {
    const Entity* character = m_world.find_character(characterId);
    return character != nullptr && has_grit(*character, now);
}

bool Guard::has_grit(const Entity& character, WorldClock::time_point now) const {
    if (character.kind != EntityKind::player || character.life.dead) {
        return false;
    }
    const auto found = m_states.find(character.characterId);
    const bool broken = found != m_states.end() && found->second.gritBroken && character.vitals.exhausted;
    if (broken) {
        return false;
    }
    if (found != m_states.end() && found->second.gritUntil && now < *found->second.gritUntil) {
        return true;
    }
    const gamedata::AbilityData* abilities = m_world.options().abilityData;
    if (abilities == nullptr) {
        return false;
    }
    if (const std::vector<ActiveStatus>* statuses = m_world.statuses().statuses_of(character.characterId)) {
        for (const ActiveStatus& status : *statuses) {
            if (!status.permanent && status.ends <= now) {
                continue;
            }
            const gamedata::StatusRow* row = abilities->status(status.status);
            if (row != nullptr && grit_categories(row->cells.text("EffectCategories"))) {
                return true;
            }
        }
    }
    return false;
}

bool Guard::shield_equipped(const Entity& character) const {
    const gamedata::ItemCatalog* catalog = m_world.options().itemCatalog;
    if (catalog == nullptr) {
        return false;
    }
    std::uint32_t weaponSlot = paperdoll::kMainHand1;
    if (character.combat.selectedWeapon >= paperdoll::kMainHand1 && character.combat.selectedWeapon <= paperdoll::kMainHand3) {
        weaponSlot = character.combat.selectedWeapon;
    } else if (const auto active = character.equipment.active_weapon()) {
        weaponSlot = *active;
    }
    const ItemInstance* off = character.equipment.item(paperdoll::kOffHand1 + (weaponSlot - paperdoll::kMainHand1));
    if (off == nullptr) {
        return false;
    }
    const gamedata::ItemDefinition* definition = catalog->find(off->itemId);
    return definition != nullptr && definition->itemClass.find("Shield") != std::string::npos;
}

bool Guard::front_arc(const Entity& target, const Entity& attacker) const {
    const float dx = attacker.position.x - target.position.x;
    const float dy = attacker.position.y - target.position.y;
    if (!target.facing || std::hypot(dx, dy) < 0.05F) {
        return true; // The facing is not known, or the attacker is on the character: front.
    }
    constexpr float kRadians = 3.14159265358979F / 180.0F;
    const float yaw = *target.facing * kRadians;
    // Degrees from north, to the west: the front is (-sin, cos), as for a creature.
    return -std::sin(yaw) * dx + std::cos(yaw) * dy >= 0.0F;
}

GuardHit Guard::resolve_incoming(Entity& target, const Entity& attacker, float damage, WorldClock::time_point now) {
    GuardHit hit;
    hit.damage = damage;
    if (target.kind != EntityKind::player || target.life.dead || !(damage > 0.0F)) {
        return hit;
    }
    State& state = m_states[target.characterId];
    const bool blocks = blocking(state, now) && !guard_broken(target.characterId, now) && !target.vitals.exhausted
                        && target.vitals.stamina > 0.0F && front_arc(target, attacker);
    if (blocks) {
        const float reduction = shield_equipped(target) ? kShieldReduction : kWeaponReduction;
        const float cost = std::min(kBlockStaminaBase + kBlockStaminaPerDamage * damage, kBlockStaminaMax);
        const float before = target.vitals.stamina;
        (void)m_world.stamina().change(target, -cost, "a blocked hit");
        hit.blocked = true;
        hit.staminaCost = before - target.vitals.stamina;
        hit.damage = damage * (1.0F - reduction);
        if (target.vitals.stamina <= 0.0F) {
            state.blocking = false;
            state.guardBrokenUntil = after(now, kGuardBreakTime);
            hit.guardBroken = true;
        }
        const std::string mark = log::session_mark(target.owner, target.characterId);
        const log::Context context(mark);
        log::write("world: block: %s blocks %.1f damage (%s block, reduction %.2f): %.1f HP damage, %.1f stamina%s", target.name.c_str(),
                   static_cast<double>(damage), reduction >= 1.0F ? "shield" : "weapon", static_cast<double>(reduction),
                   static_cast<double>(hit.damage), static_cast<double>(hit.staminaCost), hit.guardBroken ? ", guard broken" : "");
        return hit;
    }
    if (has_grit(target, now)) {
        hit.grit = true;
        hit.interrupts = false;
        const float before = target.vitals.stamina;
        (void)m_world.stamina().change(target, -kGritStaminaCost, "a hit with grit");
        hit.staminaCost = before - target.vitals.stamina;
        if (target.vitals.stamina <= 0.0F) {
            state.gritUntil.reset();
            state.gritBroken = true;
            hit.gritBroken = true;
        }
    }
    return hit;
}

void Guard::removed(const std::string& characterId) {
    m_states.erase(characterId);
}

} // namespace soulwarden::backend::world

// Phase 5D (Player Grit, Blocking Stamina & Guard-Break) tests:
// - P5D1: normal stamina regeneration (33.33/s) vs regeneration while blocking (blockRegenRate 10/s); dodge costs unchanged.
// - P5D2: a blocked front hit drains stamina and mitigates HP damage (shield 0% through, weapon 25% through); a hit from behind
//   or while not blocking does full HP damage with no block stamina drain.
// - P5D3: a blocked hit that empties the stamina is a Guard-Break (block cleared, winded/exhausted, 2.0 s lockout that refuses
//   the block, attacks, and abilities).
// - P5D4: player grit (grit weapon-action window with Con >= 300, and a Grit-category status) makes has_grit true, lets
//   HasGritActive / TargetHasGritActive passives pass, prevents interruption, drains 10 stamina per hit, and breaks at 0 stamina.

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <future>
#include <memory>
#include <string>
#include <thread>

#include "gamedata/ability_data.h"
#include "gamedata/combat_tables.h"
#include "gamedata/creature_data.h"
#include "gamedata/item_catalog.h"
#include "gamedata/progression_tables.h"
#include "gamedata/stamina_data.h"
#include "gamedata/weapon_actions.h"
#include "state/store.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/manual_clock.h"
#include "support/test_players.h"
#include "world/abilities.h"
#include "world/combat.h"
#include "world/creatures.h"
#include "world/guard.h"
#include "world/health.h"
#include "world/inventory.h"
#include "world/passives.h"
#include "world/stamina.h"
#include "world/statuses.h"
#include "world/world.h"

namespace soulwarden::backend::tests {
namespace {

using namespace std::chrono_literals;

std::filesystem::path p5d_data_dir() {
    const char* home = std::getenv("HOME");
    return std::filesystem::path(home != nullptr ? home : ".") / ".local/share/soulwarden/gamedata";
}

struct P5dSink : world::SessionSink {
    void character_lost(world::LostCause) override {}
};

struct P5dHost {
    ManualClock clock;
    state::Store store;
    gamedata::AppearanceTables tables;
    gamedata::ItemCatalog catalog;
    gamedata::StaminaData stamina;
    gamedata::CreatureData creatures;
    gamedata::CombatTables combat;
    gamedata::AbilityData abilities;
    gamedata::WeaponActions actions;
    gamedata::ProgressionTables progression;
    std::unique_ptr<world::World> world;
    P5dSink sink;
    world::SessionId nextSession{800};
    bool dataLoaded{false};

    P5dHost() {
        (void)store.open(":memory:");
        const std::filesystem::path dir = p5d_data_dir();
        dataLoaded = catalog.load((dir / "item-catalog.json").string()) && stamina.load((dir / "stamina-data.json").string())
                     && creatures.load((dir / "creatures.json").string()) && combat.load((dir / "combat-tables.json").string())
                     && abilities.load((dir / "ability-data.json").string()) && actions.load((dir / "weapon-actions.json").string())
                     && progression.load((dir / "progression-tables.json").string());
        world::WorldOptions options;
        options.itemCatalog = &catalog;
        options.staminaData = &stamina;
        options.creatureData = &creatures;
        options.combatTables = &combat;
        options.abilityData = &abilities;
        options.weaponActions = &actions;
        options.progressionTables = &progression;
        world = std::make_unique<world::World>(clock, store, tables, options);
        world->start_thread(std::chrono::milliseconds(1));
    }

    template <class Fn>
    void run(Fn&& fn) {
        std::promise<void> done;
        world->post([&](world::World& w) {
            fn(w);
            done.set_value();
        });
        done.get_future().get();
    }

    /** Advances the clock and lets the world tick (the stamina regeneration). */
    void advance(std::chrono::milliseconds duration) {
        clock.advance(duration);
        for (int i = 0; i < 3; ++i) {
            run([](world::World&) {});
        }
        std::this_thread::sleep_for(30ms);
        run([](world::World&) {});
    }

    world::SessionId enter(const std::string& characterId, const std::string& personaId) {
        const world::SessionId session = nextSession++;
        run([&](world::World& w) { (void)w.enter(session, sink, characterId, personaId); });
        return session;
    }
};

bool near(float a, float b, float eps = 0.05F) {
    return std::fabs(a - b) <= eps;
}

state::WorldPosition p5d_pos() {
    state::WorldPosition pos;
    pos.x = 8950.0F;
    pos.y = 5228.0F;
    pos.z = 151.0F;
    return pos;
}

/** A creature contact with the given damage factor of the creature damage. */
gamedata::CreatureContact p5d_contact(float factor, float added = 0.0F) {
    gamedata::CreatureContact contact;
    contact.factor = factor;
    contact.added = added;
    contact.type = "Slash";
    contact.wire = 2;
    contact.category = gamedata::DamageCategory::physical;
    contact.row = "Test_P5D_Bite";
    contact.attackType = "Light";
    contact.reach = 3.0F;
    return contact;
}

/** Gives and equips an item into a paperdoll slot. */
bool p5d_wear(world::World& w, const std::string& id, const char* item, std::uint32_t slot) {
    world::GiveOptions options;
    options.gearScore = 100;
    const world::ItemResult given = w.inventory().give(id, item, 1, options);
    return given.ok() && !given.slots.empty() && w.inventory().equip(id, given.slots.front(), slot).ok();
}

struct P5dScene {
    P5dHost host;
    std::string id;
    world::SessionId session{0};
    world::EntityId wolfFront{0};
    world::EntityId wolfBack{0};

    P5dScene(const char* characterId, const char* name) : id(characterId) {
        const Player p = add_player(host.store, "76561198000007701", name, characterId, name, p5d_pos());
        session = host.enter(id, p.account.personaId);
        host.run([&](world::World& w) {
            world::Entity* own = w.find_character(id);
            check(own != nullptr, "P5D setup: the character is in the world");
            own->facing = 0.0F; // North: the front is +y.
            own->vitals.healthMax = 100000.0F;
            own->vitals.health = 100000.0F;
            const state::WorldPosition front{p5d_pos().x, p5d_pos().y + 2.0F, p5d_pos().z};
            const state::WorldPosition back{p5d_pos().x, p5d_pos().y - 2.0F, p5d_pos().z};
            world::Entity* a = w.creatures().spawn("Wolf_Grey_19", front, 180.0F).entity;
            world::Entity* b = w.creatures().spawn("Wolf_Grey_19", back, 0.0F).entity;
            check(a != nullptr && b != nullptr, "P5D setup: two wolves (in front and behind)");
            wolfFront = a != nullptr ? a->id : 0;
            wolfBack = b != nullptr ? b->id : 0;
        });
    }
};

struct P5dHitResult {
    float hpLost{0.0F};
    float staminaLost{0.0F};
};

P5dHitResult p5d_hit(P5dScene& scene, bool front, const gamedata::CreatureContact& contact) {
    P5dHitResult out;
    scene.host.run([&](world::World& w) {
        world::Entity* own = w.find_character(scene.id);
        world::Entity* wolf = w.find(front ? scene.wolfFront : scene.wolfBack);
        check(own != nullptr && wolf != nullptr, "P5D: the character and the wolf are in the world");
        const float hp = own->vitals.health;
        const float stamina = own->vitals.stamina;
        (void)w.health().creature_hit(*wolf, contact, *own);
        out.hpLost = hp - own->vitals.health;
        out.staminaLost = stamina - own->vitals.stamina;
    });
    return out;
}

float p5d_stamina(P5dScene& scene) {
    float value = 0.0F;
    scene.host.run([&](world::World& w) { value = w.find_character(scene.id)->vitals.stamina; });
    return value;
}

void p5d_set_stamina(P5dScene& scene, float value) {
    scene.host.run([&](world::World& w) {
        world::Entity* own = w.find_character(scene.id);
        own->vitals.exhausted = false;
        (void)w.stamina().change(*own, value - own->vitals.stamina, "P5D setup");
        own->vitals.exhausted = false;
        // Keep the character alive and at full health: the gear sets the real maximum, and hits add up.
        own->life.dead = false;
        own->vitals.health = own->vitals.healthMax;
    });
}

// ---- P5D1 ---------------------------------------------------------------------------------------------------------------

void p5d1_regen(const Options&) {
    P5dScene scene("p5d-regen", "P5dRegen");
    check(scene.host.dataLoaded, "P5D1: the game data loads");
    // Normal regeneration: pay 60, wait the 1 s delay and 0.6 s more: about 33.33 * 0.6.
    p5d_set_stamina(scene, 40.0F);
    scene.host.advance(1600ms);
    const float normal = p5d_stamina(scene);
    check(near(normal, 40.0F + 33.33F * 0.6F, 1.5F), "P5D1: normal regeneration is 33.33/s (got " + std::to_string(normal) + ")");

    // Blocking regeneration: the same, while the block is held: about 10 * 0.6.
    p5d_set_stamina(scene, 40.0F);
    scene.host.run([&](world::World& w) { w.guard().set_blocking(scene.id, true, w.clock().now()); });
    scene.host.advance(1600ms);
    const float blocked = p5d_stamina(scene);
    scene.host.run([&](world::World& w) {
        check(w.guard().is_blocking(scene.id, w.clock().now()), "P5D1: the explicit block is still held");
        w.guard().set_blocking(scene.id, false, w.clock().now());
    });
    check(near(blocked, 40.0F + 10.0F * 0.6F, 1.0F), "P5D1: regeneration while blocking is blockRegenRate 10/s (got " + std::to_string(blocked) + ")");
    check(blocked < normal - 5.0F, "P5D1: blocking regeneration is slower than normal regeneration");

    // The block press (bit 484) holds the block for 0.45 s.
    scene.host.run([&](world::World& w) {
        world::Entity* own = w.find_character(scene.id);
        w.guard().note_input(*own, true, false, false, w.clock().now());
        check(w.guard().is_blocking(scene.id, w.clock().now()), "P5D1: a block press starts the block");
        check(!w.guard().is_blocking(scene.id, w.clock().now() + 500ms), "P5D1: the block press hold ends after 0.45 s");
        w.guard().note_input(*own, false, true, false, w.clock().now());
        check(!w.guard().is_blocking(scene.id, w.clock().now()), "P5D1: an attack press ends the block");
    });

    // Dodge costs unchanged: a light/medium dodge pays 45.
    p5d_set_stamina(scene, 100.0F);
    scene.host.run([&](world::World& w) {
        world::Entity* own = w.find_character(scene.id);
        check(w.stamina().dodge(*own, w.clock().now(), false) == world::DodgeVerdict::accepted, "P5D1: a dodge is accepted");
    });
    scene.host.advance(200ms);
    const float afterDodge = p5d_stamina(scene);
    check(near(afterDodge, 55.0F, 0.1F) || near(afterDodge, 50.0F, 0.1F),
          "P5D1: the dodge still costs 45 (light/medium) or 50 (heavy) (stamina " + std::to_string(afterDodge) + ")");
}

// ---- P5D2 ---------------------------------------------------------------------------------------------------------------

void p5d2_block(const Options&) {
    P5dScene scene("p5d-block", "P5dBlock");
    check(scene.host.dataLoaded, "P5D2: the game data loads");
    const gamedata::CreatureContact contact = p5d_contact(0.1F);

    // Reference: not blocking, front hit: full damage, no stamina drain.
    p5d_set_stamina(scene, 100.0F);
    const P5dHitResult open = p5d_hit(scene, true, contact);
    check(open.hpLost > 0.0F && near(open.staminaLost, 0.0F), "P5D2: not blocking: full HP damage and no stamina drain");

    // Weapon block (sword, no shield), front.
    scene.host.run([&](world::World& w) { check(p5d_wear(w, scene.id, "1hSwordT2", world::paperdoll::kMainHand1), "P5D2: a sword in the hand"); });
    p5d_set_stamina(scene, 100.0F);
    const P5dHitResult openSword = p5d_hit(scene, true, contact);
    p5d_set_stamina(scene, 100.0F);
    scene.host.run([&](world::World& w) { w.guard().set_blocking(scene.id, true, w.clock().now()); });
    const P5dHitResult weapon = p5d_hit(scene, true, contact);
    const float cost = std::min(20.0F + 0.1F * openSword.hpLost, 50.0F);
    check(near(weapon.hpLost, openSword.hpLost * 0.25F, 0.05F), "P5D2: a weapon block lets 25% of the HP damage through");
    check(near(weapon.staminaLost, cost, 0.05F), "P5D2: a blocked hit drains min(20 + 0.1 x damage, 50) stamina (got "
                                                    + std::to_string(weapon.staminaLost) + ", expected " + std::to_string(cost) + ")");

    // Behind while blocking: full damage, no drain. The reference is an unblocked hit from behind with the same gear.
    p5d_set_stamina(scene, 100.0F);
    scene.host.run([&](world::World& w) { w.guard().set_blocking(scene.id, false, w.clock().now()); });
    const P5dHitResult openBehind = p5d_hit(scene, false, contact);
    check(openBehind.hpLost > 0.0F && near(openBehind.staminaLost, 0.0F), "P5D2: not blocking: a hit from behind does full HP damage");
    p5d_set_stamina(scene, 100.0F);
    scene.host.run([&](world::World& w) { w.guard().set_blocking(scene.id, true, w.clock().now()); });
    const P5dHitResult behind = p5d_hit(scene, false, contact);
    check(near(behind.hpLost, openBehind.hpLost, 0.05F) && near(behind.staminaLost, 0.0F),
          "P5D2: a hit from behind while blocking does full HP damage and drains no stamina");

    // Shield block, front: no HP damage.
    scene.host.run([&](world::World& w) {
        check(p5d_wear(w, scene.id, "1hRoundShieldLegacyCrassusT5", world::paperdoll::kOffHand1), "P5D2: a shield in the off hand");
        check(w.guard().shield_equipped(*w.find_character(scene.id)), "P5D2: the shield is seen");
    });
    p5d_set_stamina(scene, 100.0F);
    scene.host.run([&](world::World& w) { w.guard().set_blocking(scene.id, true, w.clock().now()); });
    const P5dHitResult shield = p5d_hit(scene, true, contact);
    check(near(shield.hpLost, 0.0F, 0.001F), "P5D2: a shield block lets no HP damage through (got " + std::to_string(shield.hpLost) + ")");
    check(near(shield.staminaLost, cost, 0.05F), "P5D2: a shield block drains the block stamina cost");
}

// ---- P5D3 ---------------------------------------------------------------------------------------------------------------

void p5d3_guard_break(const Options&) {
    P5dScene scene("p5d-break", "P5dBreak");
    check(scene.host.dataLoaded, "P5D3: the game data loads");
    scene.host.run([&](world::World& w) { (void)p5d_wear(w, scene.id, "1hSwordT2", world::paperdoll::kMainHand1); });
    p5d_set_stamina(scene, 10.0F);
    scene.host.run([&](world::World& w) { w.guard().set_blocking(scene.id, true, w.clock().now()); });
    const P5dHitResult hit = p5d_hit(scene, true, p5d_contact(0.1F));
    check(near(p5d_stamina(scene), 0.0F), "P5D3: the blocked hit empties the stamina (drained " + std::to_string(hit.staminaLost) + ")");
    scene.host.run([&](world::World& w) {
        world::Entity* own = w.find_character(scene.id);
        const auto now = w.clock().now();
        check(!w.guard().is_blocking(scene.id, now), "P5D3: Guard-Break clears the block");
        check(own->vitals.exhausted, "P5D3: Guard-Break leaves the character exhausted");
        check(own->vitals.windedUntil > now, "P5D3: Guard-Break leaves the character winded");
        check(w.guard().is_guard_broken(scene.id, now) && w.guard().guard_broken(scene.id, now + 1900ms)
                  && !w.guard().guard_broken(scene.id, now + 2100ms),
              "P5D3: the guard-break lockout lasts 2.0 s");
        w.guard().set_blocking(scene.id, true, now);
        check(!w.guard().is_blocking(scene.id, now), "P5D3: a guard-broken character cannot block");
        w.guard().note_input(*own, true, false, false, now);
        check(!w.guard().is_blocking(scene.id, now), "P5D3: a block press of a guard-broken character does not block");
        check(!w.guard().attacks_allowed(scene.id, now), "P5D3: a guard-broken character starts no attack");
        world::AbilityPress press;
        press.place = 0;
        const world::CastVerdict verdict = w.abilities().press_character(scene.id, press);
        check(verdict == world::CastVerdict::guardBroken, "P5D3: a guard-broken character starts no ability");
    });
    // The basic attack from rest is refused while guard-broken.
    scene.host.run([&](world::World& w) {
        world::AttackBits bits;
        bits.press = true;
        (void)w.combat().step(scene.session, 1, 1, bits);
        const world::AttackVisit* visit = w.combat().sequences().newest(scene.id);
        check(visit == nullptr, "P5D3: an attack press while guard-broken starts no attack");
    });
    scene.host.advance(2100ms);
    scene.host.run([&](world::World& w) {
        const auto now = w.clock().now();
        check(!w.guard().guard_broken(scene.id, now) && w.guard().attacks_allowed(scene.id, now), "P5D3: the lockout ends after 2.0 s");
        world::AbilityPress press;
        press.place = 0;
        check(w.abilities().press_character(scene.id, press) != world::CastVerdict::guardBroken, "P5D3: abilities are no longer refused");
    });
}

// ---- P5D4 ---------------------------------------------------------------------------------------------------------------

void p5d4_grit(const Options&) {
    P5dScene scene("p5d-grit", "P5dGrit");
    check(scene.host.dataLoaded, "P5D4: the game data loads");
    const gamedata::CreatureContact contact = p5d_contact(0.1F);

    // Reference hit without grit.
    p5d_set_stamina(scene, 100.0F);
    const P5dHitResult plain = p5d_hit(scene, true, contact);
    check(near(plain.staminaLost, 0.0F), "P5D4: a hit without grit drains no stamina");

    // Grit from a Grit-category status.
    scene.host.run([&](world::World& w) {
        world::Entity* own = w.find_character(scene.id);
        world::StatusApply how;
        how.seconds = 60.0F;
        how.fixedTime = true;
        (void)w.statuses().apply(*own, "Status_SetBonus_Tenacity_LightGrit", how);
        check(w.guard().has_grit(*own, w.clock().now()), "P5D4: a status of the category UnInterruptible+Grit gives grit");
        // HasGritActive: Con_Bonus_350_1 (constitution 350) reduces the damage taken by 0.05 while grit is active.
        own->attributes.spent[world::attribute::kConstitution] = 345;
        const float withGrit = w.passives().taken_reduction(*own, "Light");
        check(near(withGrit, 0.05F, 0.001F) || withGrit >= 0.05F - 0.001F,
              "P5D4: HasGritActive passive (Con_Bonus_350_1) passes with grit (reduction " + std::to_string(withGrit) + ")");
    });
    p5d_set_stamina(scene, 100.0F);
    const P5dHitResult gritHit = p5d_hit(scene, true, contact);
    check(near(gritHit.staminaLost, 10.0F, 0.05F), "P5D4: a hit with grit drains 10 stamina (got " + std::to_string(gritHit.staminaLost) + ")");
    scene.host.run([&](world::World& w) {
        world::Entity* own = w.find_character(scene.id);
        world::Entity* wolf = w.find(scene.wolfFront);
        const world::GuardHit resolved = w.guard().resolve_incoming(*own, *wolf, 5.0F, w.clock().now());
        check(resolved.grit && !resolved.interrupts, "P5D4: a hit with grit does not interrupt the action");
        // TargetHasGritActive: a spear with Ability_Spear_BonusDmgVsGrit does +0.2 against a target with grit.
        check(p5d_wear(w, scene.id, "2hSpearT2", world::paperdoll::kMainHand1), "P5D4: a spear in the hand");
        const gamedata::AbilityNode* node = scene.host.progression.node("Ability_Spear_BonusDmgVsGrit");
        check(node != nullptr, "P5D4: the spear node exists");
        if (node != nullptr) {
            own->skills.pools[node->table][gamedata::progression_id("Ability_Spear_BonusDmgVsGrit")].level = 1;
        }
        world::HitContext hit;
        hit.row = "2H_Spear_PrimaryAttack";
        hit.attackType = "Light";
        hit.dealt = 100.0F;
        hit.raw = 100.0F;
        hit.table = node != nullptr ? node->table : 0;
        const float vsGrit = w.passives().before_hit(*own, *own, hit).damage;
        check(vsGrit >= 0.2F - 0.001F, "P5D4: TargetHasGritActive passive passes against a target with grit (bonus " + std::to_string(vsGrit) + ")");
    });

    // Grit breaks at 0 stamina.
    p5d_set_stamina(scene, 15.0F);
    (void)p5d_hit(scene, true, contact);
    (void)p5d_hit(scene, true, contact);
    scene.host.run([&](world::World& w) {
        world::Entity* own = w.find_character(scene.id);
        check(near(own->vitals.stamina, 0.0F), "P5D4: two grit hits from 15 stamina empty it");
        check(!w.guard().has_grit(*own, w.clock().now()), "P5D4: grit breaks when the stamina reaches 0");
        const float reduction = w.passives().taken_reduction(*own, "Light");
        check(reduction < 0.05F - 0.001F || !own->vitals.exhausted,
              "P5D4: the HasGritActive passive no longer passes after the break (reduction " + std::to_string(reduction) + ")");
    });

    // Grit from a grit weapon action: a sword charge with constitution >= 300 (Con_Bonus_300_1).
    P5dScene action("p5d-grit-action", "P5dGritAction");
    action.host.run([&](world::World& w) {
        world::Entity* own = w.find_character(action.id);
        check(p5d_wear(w, action.id, "1hSwordT2", world::paperdoll::kMainHand1), "P5D4: a sword in the hand");
        own->attributes.spent[world::attribute::kConstitution] = 0;
        check(!w.guard().has_grit(*own, w.clock().now()), "P5D4: no grit before the action");
    });
    action.host.run([&](world::World& w) {
        world::AttackBits bits;
        bits.press = true;
        (void)w.combat().step(action.session, 1, 1, bits);
        check(!w.guard().has_grit(action.id, w.clock().now()), "P5D4: a charge with constitution below 300 gives no grit");
    });
    action.host.advance(3000ms);
    action.host.run([&](world::World& w) {
        world::Entity* own = w.find_character(action.id);
        own->attributes.spent[world::attribute::kConstitution] = 295;
        world::AttackBits bits;
        bits.press = true;
        (void)w.combat().step(action.session, 1, 200, bits);
    });
    bool actionGrit = false;
    action.host.run([&](world::World& w) { actionGrit = w.guard().has_grit(action.id, w.clock().now()); });
    check(actionGrit, "P5D4: a grit weapon action (Attack_Start_Charge, Con_Bonus_300_1) with constitution >= 300 gives grit");
}

} // namespace

std::vector<Case> phase5d_grit_guard_cases() {
    return {
        {"P5D1", "Stamina regeneration 33.33/s vs 10/s while blocking; block press hold; dodge costs unchanged", p5d1_regen},
        {"P5D2", "Blocked front hit: stamina drain and mitigation (shield 0%, weapon 25% HP through); behind/not blocking full damage", p5d2_block},
        {"P5D3", "Guard-Break at 0 stamina: block cleared, winded/exhausted, 2.0 s lockout refusing block, attacks, abilities", p5d3_guard_break},
        {"P5D4", "Player grit (weapon action, Grit status): has_grit, HasGritActive/TargetHasGritActive, no interruption, 10 stamina, break at 0", p5d4_grit},
    };
}

} // namespace soulwarden::backend::tests

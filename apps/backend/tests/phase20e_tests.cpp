// Phase 20E: generic attack behaviors for creatures with no attack.
#include <algorithm>
#include <iostream>
#include <cstdlib>
#include <filesystem>
#include <string>

#include "gamedata/creature_data.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/mission_qg6b_fixture.h"
#include "world/combat.h"
#include "world/creatures.h"
#include "world/factions.h"
#include "world/health.h"

namespace soulwarden::backend::tests {
namespace {

void p20e_generic_attacks(const Options&) {
    const char* home = std::getenv("HOME");
    const std::filesystem::path dir = std::filesystem::path(home != nullptr ? home : ".") / ".local/share/soulwarden/gamedata";
    gamedata::CreatureData creatures;
    check(creatures.load((dir / "creatures.json").string()), "P20E1: creatures.json loads");
    const std::size_t fighting = creatures.fighting_kinds();
    std::cout << "P20E1 fighting kinds " << fighting << " of " << creatures.kinds().size() << "\n";
    check(fighting >= 4061, "P20E1: at least 4,061 kinds have an attack after the generic attacks");
    std::size_t generic = 0;
    for (const gamedata::CreatureSlice& slice : creatures.slices()) {
        for (const gamedata::CreatureAttack& attack : slice.attacks) {
            for (const gamedata::CreatureContact& contact : attack.contacts) {
                if (contact.row == "Phase20E_GenericMelee") {
                    ++generic;
                    check(slice.fights(), "P20E1: a slice with a generic melee attack fights: " + slice.path);
                    check(contact.factor == 1.0F && contact.reach > 0.0F, "P20E1: the generic contact has factor 1 and a reach");
                }
            }
        }
    }
    for (const char* path : {"undead_pistoleer.dynamicslice", "turkey.dynamicslice", "/undead_berserker.dynamicslice",
                     "/undead_gravedigger.dynamicslice", "/undead_cryptkeeper.dynamicslice", "/elk.dynamicslice", "/bison.dynamicslice",
                     "/evil_knight_caster.dynamicslice"}) {
        bool found = false;
        for (const gamedata::CreatureSlice& slice : creatures.slices()) {
            if (slice.path.size() >= std::string(path).size() && slice.path.compare(slice.path.size() - std::string(path).size(), std::string(path).size(), path) == 0) {
                found = slice.fights();
            }
        }
        check(found, std::string("P20E1: ") + path + " fights");
    }
    std::size_t rabbits = 0;
    for (const gamedata::CreatureSlice& slice : creatures.slices()) {
        bool rabbit = false;
        bool passive = false;
        for (const std::string& tree : slice.serverTrees) {
            rabbit = rabbit || tree == "critter/rabbit";
            passive = passive || tree.rfind("critter/", 0) == 0 || tree.rfind("cow/", 0) == 0 || tree.rfind("domestic/", 0) == 0
                      || tree.rfind("prey/armadillo/", 0) == 0;
        }
        if (rabbit) {
            ++rabbits;
            check(!slice.fights() && slice.attacks.empty() && !slice.basicShot && slice.areas.empty(),
                  "P20E1: a rabbit stays passive: " + slice.path);
        } else if (passive) {
            check(!slice.fights() && slice.attacks.empty() && !slice.basicShot && slice.areas.empty(),
                  "P20E1: a passive critter or domestic animal stays passive: " + slice.path);
        }
    }
    check(rabbits >= 9, "P20E1: the rabbit slices were checked (" + std::to_string(rabbits) + ")");
    std::size_t rabbitKinds = 0;
    for (const gamedata::CreatureKind& kind : creatures.kinds()) {
        for (const gamedata::CreatureBody& body : kind.bodies) {
            const auto& trees = creatures.slices()[body.slice].serverTrees;
            if (std::find(trees.begin(), trees.end(), "critter/rabbit") != trees.end()) {
                ++rabbitKinds;
                break;
            }
        }
    }
    check(rabbitKinds > 0, "P20E1: rabbit kinds exist (" + std::to_string(rabbitKinds) + ")");
    check(generic > 0, "P20E1: generic melee attacks were added (" + std::to_string(generic) + " slices)");
}

void p20e_damage_and_sanctuary(const Options&) {
    const char* home = std::getenv("HOME");
    const std::filesystem::path dir = std::filesystem::path(home != nullptr ? home : ".") / ".local/share/soulwarden/gamedata";
    missionfix::Factions fx;
    check(fx.host.creatures.load((dir / "creatures.json").string()), "P20E2: creatures.json loads");
    fx.start_factions();
    check(fx.host.pois.load((dir / "poi-data.json").string()), "P20E2: poi-data.json loads");
    world::World& w = fx.host.world;
    fx.host.world.set_creature_behavior(false);
    const auto player = [&](const char* who) { return w.find_character(who); };
    const state::WorldPosition town{9339.5F, 2690.7F, 88.8F};
    const state::WorldPosition wild{100.0F, 200.0F, 30.0F};

    for (const char* suffix : {"/turkey.dynamicslice", "/undead_berserker.dynamicslice", "/elk.dynamicslice", "/evil_knight_caster.dynamicslice"}) {
        const gamedata::CreatureKind* kind = nullptr;
        for (const gamedata::CreatureKind& candidate : fx.host.creatures.kinds()) {
            if (candidate.bodies.empty()) {
                continue;
            }
            const std::string& path = fx.host.creatures.slices()[candidate.bodies[0].slice].path;
            const std::string end = suffix;
            if (path.size() >= end.size() && path.compare(path.size() - end.size(), end.size(), end) == 0) {
                kind = &candidate;
                break;
            }
        }
        check(kind != nullptr, std::string("P20E2: a kind exists for ") + suffix);
        if (kind == nullptr) {
            continue;
        }
        float previous = 0.0F;
        for (const std::uint32_t level : {1U, 60U}) {
            (void)w.travel(missionfix::kCharacterA, wild);
            (void)w.travel(missionfix::kCharacterB, wild);
            world::Entity* creature = w.creatures().spawn(kind->id, wild, 0.0F, level).entity;
            check(creature != nullptr, std::string("P20E2: spawned ") + kind->id);
            if (creature == nullptr) {
                continue;
            }
            const world::EntityId id = creature->id;
            const gamedata::CreatureSlice& body = *creature->creature.body;
            if (body.attacks.empty() && !body.basic_shot()) {
                check(false, std::string("P20E2: the spawned creature has an attack ") + kind->id);
                continue;
            }
            const gamedata::CreatureContact contact = !body.attacks.empty() ? body.attacks.front().contacts.front()
                                                                           : body.basic_shot()->releases.front().damage;
            world::Entity* a = player(missionfix::kCharacterA);
            world::Entity* b = player(missionfix::kCharacterB);
            check(a != nullptr && b != nullptr && !w.in_settlement(*a), "P20E2: the players are outside a settlement");
            a->vitals.health = a->vitals.healthMax = 1000000.0F;
            const float scaled = w.combat().creature_damage(*creature, contact, *a).base;
            check(scaled > 0.0F && scaled >= previous, "P20E2: damage comes from the vitals and grows with the level: " + kind->id);
            previous = scaled;
            const float before = a->vitals.health;
            const world::CreatureHitOutcome hit = w.health().creature_hit(*creature, contact, *a);
            check(hit == world::CreatureHitOutcome::hurt && a->vitals.health < before,
                  "P20E2: the creature hurts a player outside a settlement: " + kind->id);

            a->faction.pvpFlag = false;
            b->faction.pvpFlag = false;
            check(!w.factions().can_attack_player(*a, *b) && !w.factions().can_attack_player(*b, *a),
                  "P20E2: two unflagged players cannot attack each other");
            b->faction.pvpFlag = true;
            check(!w.factions().can_attack_player(*a, *b) && !w.factions().can_attack_player(*b, *a),
                  "P20E2: an unflagged player and a flagged player cannot attack each other");
            b->faction.pvpFlag = false;

            (void)w.travel(missionfix::kCharacterA, town);
            a = player(missionfix::kCharacterA);
            creature = w.find(id);
            check(a != nullptr && creature != nullptr && w.in_settlement(*a), "P20E2: the player is in Windsward");
            if (a != nullptr && creature != nullptr) {
                const float inTown = a->vitals.health;
                const world::CreatureHitOutcome safe = w.health().creature_hit(*creature, contact, *a);
                check(safe == world::CreatureHitOutcome::evaded && a->vitals.health == inTown,
                      "P20E2: the same creature does no damage in a settlement: " + kind->id);
            }
        }
    }
}

} // namespace

std::vector<Case> phase20e_cases() {
    return {{"P20E1", "Phase 20E: generic attacks for creatures with no attack", p20e_generic_attacks},
            {"P20E2", "Phase 20E: generic creature damage scales and players in settlements take no damage", p20e_damage_and_sanctuary}};
}

} // namespace soulwarden::backend::tests

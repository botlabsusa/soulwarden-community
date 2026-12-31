#include <cmath>
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#include "gamedata/creature_data.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/mission_qg6b_fixture.h"
#include "world/creatures.h"
#include "world/factions.h"
#include "world/statuses.h"

// Phase 20E-2: the approved substitutes of 09A_M5_DefendSettlement.
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#include "gamedata/loot_tables.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/server_host.h"
#include "world/quest_support.h"

namespace soulwarden::backend::tests {
namespace {

std::filesystem::path p20e2_dir() {
    const char* home = std::getenv("HOME");
    return std::filesystem::path(home != nullptr ? home : ".") / ".local/share/soulwarden/gamedata";
}

void p20e2_m5(const Options&) {
    const std::filesystem::path dir = p20e2_dir();
    gamedata::LootTables loot;
    check(loot.load((dir / "loot-tables.json").string()), "P20E2M5: loot-tables loads");
    const auto drops = loot.kill_categories(loot.vitals_of("FL_Rat_HercyneRat_09FL02b"), "FL_Rat_HercyneRat_09FL02b",
                                            "FL_Rat_HercyneRat_09FL02b", false);
    check(std::find(drops.begin(), drops.end(), "fl_hercyne_corvid_09fl02b") != drops.end(),
          "P20E2M5: the 09FL02b Hercyne rats give the quest drop of fl_hercyne_corvid_09fl02b");
    const auto kills = loot.kill_categories(loot.vitals_of("FL_Rat_HercyneRat_09FL02b"), "FL_Rat_HercyneRat_09FL02b",
                                            "FL_Rat_HercyneRat_09FL02b", true);
    check(std::find(kills.begin(), kills.end(), "fl_hercyne_corvid_09fl02b") == kills.end(),
          "P20E2M5: the alias is drop-only");
}

} // namespace

// Phase 20E-2: totem healing and the gaze of Medusa.
namespace {

std::filesystem::path fx_dir() {
    const char* home = std::getenv("HOME");
    return std::filesystem::path(home != nullptr ? home : ".") / ".local/share/soulwarden/gamedata";
}

bool ends_with(const std::string& text, const std::string& end) {
    return text.size() >= end.size() && text.compare(text.size() - end.size(), end.size(), end) == 0;
}

const gamedata::CreatureKind* kind_of_slice(const gamedata::CreatureData& data, const std::string& suffix) {
    for (const gamedata::CreatureKind& kind : data.kinds()) {
        if (!kind.bodies.empty() && ends_with(data.slices()[kind.bodies[0].slice].path, suffix)) {
            return &kind;
        }
    }
    return nullptr;
}

bool has_effect(const world::Entity* creature, const std::string& status) {
    return creature != nullptr && std::any_of(creature->creature.effects.begin(), creature->creature.effects.end(),
                                              [&](const world::CreatureEffect& effect) { return effect.status == status; });
}

unsigned stacks_of(const world::Entity* player, const std::string& status) {
    if (player == nullptr) {
        return 0;
    }
    for (const world::ActiveStatus& status_ : player->statuses) {
        if (status_.status == status) {
            return status_.stacks;
        }
    }
    return 0;
}

void run_for(missionfix::Factions& fx, int milliseconds) {
    for (int passed = 0; passed < milliseconds; passed += 100) {
        // The clients keep sending, so the 30 s session idle limit does not end their sessions.
        fx.host.steps(10, {&fx.clientA, &fx.clientB});
    }
}

struct Setup {
    missionfix::Factions fx;
    bool ok{false};
};

void setup(Setup& s, const char* tag) {
    const std::filesystem::path dir = fx_dir();
    check(s.fx.host.creatures.load((dir / "creatures.json").string()), std::string(tag) + ": creatures.json loads");
    check(s.fx.host.abilities.load((dir / "ability-data.json").string()), std::string(tag) + ": ability-data.json loads");
    s.fx.start_factions();
    check(s.fx.host.pois.load((dir / "poi-data.json").string()), std::string(tag) + ": poi-data.json loads");
    s.fx.host.world.set_creature_behavior(false);
    s.ok = true;
}

void p20e2_totem_heal(const Options&) {
    Setup s;
    setup(s, "P20E2T");
    world::World& w = s.fx.host.world;
    const state::WorldPosition wild{100.0F, 200.0F, 30.0F};
    const state::WorldPosition town{9339.5F, 2690.7F, 88.8F};
    const gamedata::CreatureKind* allyKind = kind_of_slice(s.fx.host.creatures, "/desert_scorpion_small.dynamicslice");
    check(allyKind != nullptr, "P20E2T: the small desert scorpion kind exists");
    for (const char* suffix : {"/totem_corrupted.dynamicslice", "/totem_pirate_cursed.dynamicslice",
                               "/totem_pirate_cursed_siren_05wc11.dynamicslice"}) {
        const gamedata::CreatureKind* totemKind = kind_of_slice(s.fx.host.creatures, suffix);
        check(totemKind != nullptr, std::string("P20E2T: a kind exists for ") + suffix);
        if (totemKind == nullptr || allyKind == nullptr) {
            continue;
        }
        world::Entity* totem = w.creatures().spawn(totemKind->id, wild, 0.0F).entity;
        world::Entity* near = w.creatures().spawn(allyKind->id, state::WorldPosition{wild.x + 5.0F, wild.y, wild.z}, 0.0F).entity;
        world::Entity* far = w.creatures().spawn(allyKind->id, state::WorldPosition{wild.x + 30.0F, wild.y, wild.z}, 0.0F).entity;
        check(totem != nullptr && near != nullptr && far != nullptr, std::string("P20E2T: spawned ") + suffix);
        if (totem == nullptr || near == nullptr || far == nullptr) {
            continue;
        }
        const world::EntityId totemId = totem->id;
        const world::EntityId nearId = near->id;
        const world::EntityId farId = far->id;
        run_for(s.fx, 300);
        totem = w.find(totemId);
        near = w.find(nearId);
        far = w.find(farId);
        check(has_effect(totem, "TotemHeal"), std::string("P20E2T: the living totem has TotemHeal: ") + suffix);
        check(has_effect(near, "TotemHeal"), std::string("P20E2T: an allied creature 5 m from the totem has TotemHeal: ") + suffix);
        check(!has_effect(far, "TotemHeal"), std::string("P20E2T: a creature 30 m from the totem has no TotemHeal: ") + suffix);
        if (totem != nullptr && near != nullptr) {
            (void)w.creatures().set_health(totemId, totem->vitals.healthMax * 0.5F);
            (void)w.creatures().set_health(nearId, near->vitals.healthMax * 0.5F);
            const float totemBefore = w.find(totemId)->vitals.health;
            const float nearBefore = w.find(nearId)->vitals.health;
            run_for(s.fx, 5000);
            check(w.find(totemId)->vitals.health > totemBefore, std::string("P20E2T: TotemHeal heals the totem: ") + suffix);
            check(w.find(nearId)->vitals.health > nearBefore, std::string("P20E2T: TotemHeal heals the allied creature: ") + suffix);
        }
        (void)w.creatures().set_health(totemId, 0.0F);
        run_for(s.fx, 300);
        check(!has_effect(w.find(nearId), "TotemHeal"), std::string("P20E2T: TotemHeal ends on the ally when the totem dies: ") + suffix);
        (void)w.creatures().remove(nearId);
        (void)w.creatures().remove(farId);
        (void)w.creatures().remove(totemId);
    }

    // A nest is a stationary target with no Self Heal part: it gets no TotemHeal.
    if (const gamedata::CreatureKind* nestKind = kind_of_slice(s.fx.host.creatures, "/totem_scorpion_nest_sm.dynamicslice")) {
        world::Entity* nest = w.creatures().spawn(nestKind->id, wild, 0.0F).entity;
        check(nest != nullptr, "P20E2T: spawned the nest");
        if (nest != nullptr) {
            const world::EntityId nestId = nest->id;
            run_for(s.fx, 300);
            check(!has_effect(w.find(nestId), "TotemHeal"), "P20E2T: the scorpion nest gets no TotemHeal");
            (void)w.creatures().remove(nestId);
        }
    }

    // A totem in a settlement heals nothing.
    if (const gamedata::CreatureKind* totemKind = kind_of_slice(s.fx.host.creatures, "/totem_corrupted.dynamicslice");
        totemKind != nullptr && allyKind != nullptr) {
        world::Entity* totem = w.creatures().spawn(totemKind->id, town, 0.0F).entity;
        world::Entity* near = w.creatures().spawn(allyKind->id, state::WorldPosition{town.x + 3.0F, town.y, town.z}, 0.0F).entity;
        check(totem != nullptr && near != nullptr, "P20E2T: spawned a totem and an ally in Windsward");
        if (totem != nullptr && near != nullptr) {
            const world::EntityId totemId = totem->id;
            const world::EntityId nearId = near->id;
            check(w.in_settlement(*totem), "P20E2T: the totem is in a settlement");
            run_for(s.fx, 300);
            check(!has_effect(w.find(totemId), "TotemHeal") && !has_effect(w.find(nearId), "TotemHeal"),
                  "P20E2T: a totem in a settlement gives no TotemHeal");
            (void)w.creatures().remove(nearId);
            (void)w.creatures().remove(totemId);
        }
    }
}

void p20e2_medusa_gaze(const Options&) {
    Setup s;
    setup(s, "P20E2G");
    world::World& w = s.fx.host.world;
    const char* a = missionfix::kCharacterA;
    const char* b = missionfix::kCharacterB;
    const state::WorldPosition wild{100.0F, 200.0F, 30.0F};
    const state::WorldPosition town{9339.5F, 2690.7F, 88.8F};
    // Each section starts fresh: statuses of A end, A is at full health, and Medusa is spawned again.
    const auto fresh = [&](const char* id, const state::WorldPosition& at, const state::WorldPosition& playerAt) -> world::EntityId {
        (void)w.travel(a, playerAt);
        world::Entity* player = w.find_character(a);
        if (player != nullptr) {
            (void)w.statuses().remove(*player, [](const world::ActiveStatus&) { return true; }, world::StatusEnd::time);
            player = w.find_character(a);
        }
        if (player != nullptr) {
            player->vitals.health = player->vitals.healthMax;
        }
        world::Entity* boss = w.creatures().spawn(id, at, 0.0F).entity; // yaw 0: faces north (+y)
        check(boss != nullptr && player != nullptr, std::string("P20E2G: spawned ") + id + " and the player is in the world");
        return boss != nullptr ? boss->id : 0;
    };
    const auto despawn = [&](world::EntityId bossId) {
        if (bossId != 0) {
            (void)w.creatures().remove(bossId);
        }
        run_for(s.fx, 200);
    };
    const state::WorldPosition front{wild.x, wild.y + 10.0F, wild.z};
    for (const char* id : {"ai_fl_medusa", "ai_fl_medusa_daily"}) {
        // Stacks, the cadence, and petrification.
        world::EntityId bossId = fresh(id, wild, front);
        world::Entity* player = w.find_character(a);
        check(player != nullptr && !w.in_settlement(*player), "P20E2G: the player is outside a settlement");
        run_for(s.fx, 300);
        check(stacks_of(w.find_character(a), "AI_Medusa_Gaze") == 1, std::string("P20E2G: the first cast gives one gaze stack: ") + id);
        run_for(s.fx, 6000);
        check(stacks_of(w.find_character(a), "AI_Medusa_Gaze") == 2, std::string("P20E2G: the cast each 6 s gives a second stack: ") + id);
        run_for(s.fx, 12000);
        player = w.find_character(a);
        check(player != nullptr && stacks_of(player, "AI_Medusa_Petrification") == 1,
              std::string("P20E2G: 4 stacks give AI_Medusa_Petrification: ") + id);
        check(player != nullptr && std::fabs(player->vitals.health - player->vitals.healthMax * 0.5F) <= player->vitals.healthMax * 0.02F,
              std::string("P20E2G: petrification takes 50 percent of the maximum health: ") + id);
        despawn(bossId);

        // Behind Medusa: no hit.
        bossId = fresh(id, wild, state::WorldPosition{wild.x, wild.y - 10.0F, wild.z});
        run_for(s.fx, 13000);
        player = w.find_character(a);
        check(player != nullptr && stacks_of(player, "AI_Medusa_Gaze") == 0,
              std::string("P20E2G: a player behind Medusa takes no gaze: ") + id);
        despawn(bossId);

        // In front, but outside the 7.5 degree wedge.
        bossId = fresh(id, wild, state::WorldPosition{wild.x + 10.0F, wild.y + 10.0F, wild.z});
        run_for(s.fx, 13000);
        player = w.find_character(a);
        check(player != nullptr && stacks_of(player, "AI_Medusa_Gaze") == 0,
              std::string("P20E2G: a player outside the wedge takes no gaze: ") + id);
        despawn(bossId);

        // In front, but more than 5 m higher.
        bossId = fresh(id, wild, state::WorldPosition{wild.x, wild.y + 10.0F, wild.z + 8.0F});
        run_for(s.fx, 13000);
        player = w.find_character(a);
        check(player != nullptr && stacks_of(player, "AI_Medusa_Gaze") == 0,
              std::string("P20E2G: a player more than 5 m above takes no gaze: ") + id);
        despawn(bossId);
    }

    // In a settlement the gaze does nothing.
    const world::EntityId townBoss = fresh("ai_fl_medusa", town, state::WorldPosition{town.x, town.y + 10.0F, town.z});
    world::Entity* player = w.find_character(a);
    check(player != nullptr && w.in_settlement(*player), "P20E2G: the player is in Windsward");
    run_for(s.fx, 13000);
    player = w.find_character(a);
    check(player != nullptr && stacks_of(player, "AI_Medusa_Gaze") == 0, "P20E2G: the gaze does not hit a player in a settlement");
    despawn(townBoss);

    // Unflagged players stay immune to each other.
    world::Entity* pa = w.find_character(a);
    world::Entity* pb = w.find_character(b);
    check(pa != nullptr && pb != nullptr, "P20E2G: both players are in the world");
    if (pa != nullptr && pb != nullptr) {
        pa->faction.pvpFlag = false;
        pb->faction.pvpFlag = false;
        check(!w.factions().can_attack_player(*pa, *pb) && !w.factions().can_attack_player(*pb, *pa),
              "P20E2G: two unflagged players cannot attack each other");
    }
}

} // namespace



void p20e2_nest_spawns(const Options&) {
    Setup s;
    setup(s, "P20E2N");
    world::World& w = s.fx.host.world;
    const char* a = missionfix::kCharacterA;
    const state::WorldPosition wild{100.0F, 200.0F, 30.0F};
    const state::WorldPosition town{9339.5F, 2690.7F, 88.8F};
    const auto children_of = [&](const state::WorldPosition& nest) {
        std::vector<world::EntityId> ids;
        for (const auto& [id, entity] : w.entities()) {
            if (entity.kind == world::EntityKind::creature && entity.creature.kind != nullptr && !entity.creature.dead
                && entity.creature.kind->id == "Desert_Scorpion_Small") {
                const float dx = entity.position.x - nest.x;
                const float dy = entity.position.y - nest.y;
                if (std::sqrt(dx * dx + dy * dy) <= 3.5F) {
                    ids.push_back(id);
                }
            }
        }
        return ids;
    };
    (void)w.travel(a, state::WorldPosition{wild.x + 5.0F, wild.y, wild.z});
    world::Entity* nest = w.creatures().spawn("Totem_Scorpion_Nest_ELITE", wild, 0.0F).entity;
    check(nest != nullptr, "P20E2N: spawned the Putrid Egg Clutch");
    world::Entity* player = w.find_character(a);
    check(player != nullptr && !w.in_settlement(*player), "P20E2N: the player is outside a settlement");
    if (nest != nullptr) {
        const world::EntityId nestId = nest->id;
        run_for(s.fx, 19000);
        check(children_of(wild).empty(), "P20E2N: no child before 20 s");
        run_for(s.fx, 2000);
        auto kids = children_of(wild);
        check(kids.size() == 1, "P20E2N: the first child comes after 20 s (" + std::to_string(kids.size()) + ")");
        if (!kids.empty()) {
            const world::Entity* child = w.find(kids.front());
            check(child != nullptr && child->creature.body != nullptr && !child->creature.body->stationary(),
                  "P20E2N: the child is a normal moving creature");
        }
        run_for(s.fx, 20000);
        check(children_of(wild).size() == 2, "P20E2N: a second child after 20 s more");
        run_for(s.fx, 20000);
        check(children_of(wild).size() == 3, "P20E2N: a third child after 20 s more");
        run_for(s.fx, 20000);
        check(children_of(wild).size() == 3, "P20E2N: at most 3 living children per nest");
        kids = children_of(wild);
        if (!kids.empty()) {
            (void)w.creatures().set_health(kids.front(), 0.0F);
        }
        run_for(s.fx, 20000);
        check(children_of(wild).size() == 3, "P20E2N: the nest replaces a dead child, up to 3");
        (void)w.creatures().set_health(nestId, 0.0F);
        kids = children_of(wild);
        for (const world::EntityId kid : kids) {
            (void)w.creatures().remove(kid);
        }
        run_for(s.fx, 45000);
        check(children_of(wild).empty(), "P20E2N: a dead nest spawns no more children");
        (void)w.creatures().remove(nestId);
    }

    // No player within 25 m: no spawn.
    (void)w.travel(a, state::WorldPosition{wild.x + 60.0F, wild.y, wild.z});
    (void)w.travel(missionfix::kCharacterB, state::WorldPosition{wild.x + 60.0F, wild.y + 5.0F, wild.z});
    nest = w.creatures().spawn("Totem_Scorpion_Nest_ELITE", wild, 0.0F).entity;
    check(nest != nullptr, "P20E2N: spawned a nest with no player near");
    if (nest != nullptr) {
        const world::EntityId nestId = nest->id;
        run_for(s.fx, 45000);
        check(children_of(wild).empty(), "P20E2N: no child while no player is within 25 m");
        (void)w.creatures().remove(nestId);
    }

    // In a settlement: no spawn.
    (void)w.travel(a, state::WorldPosition{town.x + 5.0F, town.y, town.z});
    nest = w.creatures().spawn("Totem_Scorpion_Nest_ELITE", town, 0.0F).entity;
    check(nest != nullptr, "P20E2N: spawned a nest in Windsward");
    if (nest != nullptr) {
        const world::EntityId nestId = nest->id;
        player = w.find_character(a);
        check(player != nullptr && w.in_settlement(*player) && w.in_settlement(*nest), "P20E2N: the nest and the player are in Windsward");
        run_for(s.fx, 45000);
        check(children_of(town).empty(), "P20E2N: a nest in a settlement spawns nothing");
        (void)w.creatures().remove(nestId);
    }
}

void p20e2_corruption_barb(const Options&) {
    Setup s;
    setup(s, "P20E2B");
    world::World& w = s.fx.host.world;
    const char* a = missionfix::kCharacterA;
    const char* b = missionfix::kCharacterB;
    const state::WorldPosition wild{100.0F, 200.0F, 30.0F};
    const state::WorldPosition town{9339.5F, 2690.7F, 88.8F};
    const auto diseased = [&](const char* who) {
        const world::Entity* player = w.find_character(who);
        return player != nullptr && w.statuses().has(*player, "TotemDisease");
    };
    (void)w.travel(a, state::WorldPosition{wild.x + 5.0F, wild.y, wild.z});
    world::Entity* barb = w.creatures().spawn("Lost_Totem_60", wild, 0.0F).entity;
    check(barb != nullptr, "P20E2B: spawned the Corruption Barb");
    world::Entity* player = w.find_character(a);
    check(player != nullptr && !w.in_settlement(*player), "P20E2B: the player is outside a settlement");
    if (barb != nullptr) {
        const world::EntityId barbId = barb->id;
        run_for(s.fx, 500);
        check(diseased(a), "P20E2B: a player 5 m from the barb gets TotemDisease");
        player = w.find_character(a);
        check(player != nullptr && w.statuses().values(*player).healTaken <= -0.29F,
              "P20E2B: TotemDisease reduces healing by 30 percent");
        run_for(s.fx, 10000);
        check(diseased(a), "P20E2B: TotemDisease is refreshed while the player stays in range");
        (void)w.travel(a, state::WorldPosition{wild.x + 20.0F, wild.y, wild.z});
        run_for(s.fx, 8000);
        check(w.find_character(a) != nullptr && !diseased(a), "P20E2B: TotemDisease fades after the player leaves the range");
        (void)w.travel(a, state::WorldPosition{wild.x + 12.0F, wild.y, wild.z});
        run_for(s.fx, 3000);
        check(!diseased(a), "P20E2B: a player 12 m from the barb gets no TotemDisease");
        (void)w.creatures().set_health(barbId, 0.0F);
        (void)w.travel(a, state::WorldPosition{wild.x + 5.0F, wild.y, wild.z});
        run_for(s.fx, 3000);
        check(!diseased(a), "P20E2B: a dead barb gives no TotemDisease");
        (void)w.creatures().remove(barbId);
    }

    // In a settlement: no TotemDisease.
    (void)w.travel(a, state::WorldPosition{town.x + 5.0F, town.y, town.z});
    barb = w.creatures().spawn("Lost_Totem_60", town, 0.0F).entity;
    check(barb != nullptr, "P20E2B: spawned a barb in Windsward");
    if (barb != nullptr) {
        const world::EntityId barbId = barb->id;
        player = w.find_character(a);
        check(player != nullptr && w.in_settlement(*player), "P20E2B: the player is in Windsward");
        run_for(s.fx, 5000);
        check(!diseased(a), "P20E2B: a barb in a settlement gives no TotemDisease");
        (void)w.creatures().remove(barbId);
    }

    world::Entity* pa = w.find_character(a);
    world::Entity* pb = w.find_character(b);
    check(pa != nullptr && pb != nullptr, "P20E2B: both players are in the world");
    if (pa != nullptr && pb != nullptr) {
        pa->faction.pvpFlag = false;
        pb->faction.pvpFlag = false;
        check(!w.factions().can_attack_player(*pa, *pb) && !w.factions().can_attack_player(*pb, *pa),
              "P20E2B: two unflagged players cannot attack each other");
    }
}

std::vector<Case> phase20e2_cases();

std::vector<Case> phase20e2_cases() {
    return {{"P20E2M5", "Phase 20E-2: 09A_M5 mulch and glue substitute source", p20e2_m5},
            {"P20E2T", "Phase 20E-2: totem healing", p20e2_totem_heal},
            {"P20E2G", "Phase 20E-2: Medusa gaze", p20e2_medusa_gaze},
            {"P20E2N", "Phase 20E-2: nest spawns", p20e2_nest_spawns},
            {"P20E2B", "Phase 20E-2: corruption barbs", p20e2_corruption_barb}};
}

} // namespace soulwarden::backend::tests

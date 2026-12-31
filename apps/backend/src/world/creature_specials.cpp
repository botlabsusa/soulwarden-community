// Phase 20E-2: creature special effects of the stationary targets and of Medusa (docs/systems/creatures.md, stage QG5c1).
//
// Totem healing: a living stationary totem (totem_corrupted, totem_pirate_cursed and its siren variant) gives the status TotemHeal
// (5 percent of the maximum health each 2 s, until removed) to itself and to the allied creatures within 15 m (our rule: each living
// creature that is not a stationary target). The status gets a long explicit duration and is refreshed while a totem covers the
// creature; it ends when no living totem covers it any more.
//
// Medusa's gaze: ai_fl_medusa and ai_fl_medusa_daily cast AI_Medusa_GorgonGaze once each 6 s while a living player is within 45 m (our
// rule). The cast hits each living player in the wedge of the spell: 45 m, 5 m high, and 7.5 degrees to each side of the facing of
// Medusa (our reading of ConeAngle 7.5). Each hit gives one stack of AI_Medusa_Gaze; the stack trigger of the row gives
// AI_Medusa_Petrification at 4 stacks.
//
// Neither effect works in a settlement (the rule of Phase 20E). Both are creature effects: they do not use a PvP path.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "world/creatures.h"
#include "world/statuses.h"
#include "world/world.h"

namespace soulwarden::backend::world {
namespace {

constexpr const char* kTotemHeal = "TotemHeal";
constexpr const char* kGaze = "AI_Medusa_Gaze";
/** The long explicit duration of TotemHeal (1 hour): the effect refreshes it while a totem covers the creature. */
constexpr auto kTotemHealDuration = std::chrono::milliseconds(3'600'000);
constexpr float kTotemHealRange = 15.0F;
constexpr float kGazeRange = 45.0F;
constexpr float kGazeHeight = 5.0F;
/** ConeAngle 7.5 of the spell, read as degrees to each side of the facing. */
constexpr float kGazeHalfAngle = 7.5F;
constexpr auto kGazeInterval = std::chrono::milliseconds(6'000);
constexpr const char* kTotemDisease = "TotemDisease";
constexpr float kNestRange = 25.0F;
constexpr auto kNestInterval = std::chrono::milliseconds(20'000);
constexpr std::size_t kNestMaxChildren = 3;
constexpr float kBarbRange = 10.0F;
constexpr auto kBarbInterval = std::chrono::milliseconds(2'000);
constexpr float kBarbDuration = 6.0F;

bool ends_with(const std::string& text, const char* suffix) {
    const std::string end = suffix;
    return text.size() >= end.size() && text.compare(text.size() - end.size(), end.size(), end) == 0;
}

bool healing_totem(const Entity& entity) {
    if (entity.kind != EntityKind::creature || entity.creature.body == nullptr || entity.creature.dead) {
        return false;
    }
    const gamedata::CreatureSlice& body = *entity.creature.body;
    if (!body.stationary()) {
        return false;
    }
    return ends_with(body.path, "/totem_corrupted.dynamicslice") || ends_with(body.path, "/totem_pirate_cursed.dynamicslice")
           || ends_with(body.path, "/totem_pirate_cursed_siren_05wc11.dynamicslice");
}

bool medusa(const Entity& entity) {
    if (entity.kind != EntityKind::creature || entity.creature.kind == nullptr || entity.creature.dead) {
        return false;
    }
    const std::string& id = entity.creature.kind->id;
    return id == "ai_fl_medusa" || id == "ai_fl_medusa_daily";
}

float flat_distance(const state::WorldPosition& a, const state::WorldPosition& b) {
    const float dx = a.x - b.x;
    const float dy = a.y - b.y;
    return std::sqrt(dx * dx + dy * dy);
}

/** The yaw from one place to another, in degrees (the convention of world/behavior.cpp: north 0). */
float specials_yaw_to(const state::WorldPosition& from, const state::WorldPosition& to) {
    return std::atan2(-(to.x - from.x), to.y - from.y) * 180.0F / 3.14159265F;
}

float specials_turn_between(float a, float b) {
    float d = std::fmod(std::fabs(a - b), 360.0F);
    return d > 180.0F ? 360.0F - d : d;
}

} // namespace

void World::tick_creature_specials() {
    const gamedata::AbilityData* data = options().abilityData;
    if (data == nullptr) {
        return;
    }
    const WorldClock::time_point now = clock().now();

    // Totem healing.
    if (const gamedata::StatusRow* heal = data->status(kTotemHeal)) {
        std::vector<EntityId> totems;
        for (const auto& [id, entity] : m_entities) {
            if (healing_totem(entity) && !in_settlement(entity)) {
                totems.push_back(id);
            }
        }
        std::map<EntityId, EntityId> covered; // creature -> a totem that covers it
        for (const EntityId totemId : totems) {
            const Entity* totem = find(totemId);
            if (totem == nullptr) {
                continue;
            }
            covered.emplace(totemId, totemId);
            std::vector<EntityId> near;
            for_each_near(totem->space, totem->position, kTotemHealRange, [&](Entity& other) {
                if (other.id == totemId || other.kind != EntityKind::creature || other.creature.dead || other.creature.body == nullptr) {
                    return;
                }
                if (other.creature.body->stationary() || in_settlement(other)) {
                    return; // our rule: an allied creature is a living creature that is not a stationary target
                }
                if (flat_distance(totem->position, other.position) <= kTotemHealRange) {
                    near.push_back(other.id);
                }
            });
            for (const EntityId id : near) {
                covered.emplace(id, totemId);
            }
        }
        for (const auto& [id, totemId] : covered) {
            Entity* creature = find(id);
            if (creature == nullptr || creature->creature.dead) {
                continue;
            }
            (void)m_creatures.give_status(*creature, *heal, totemId, kTotemHealDuration);
            m_totemHealed.insert(id);
        }
        for (auto it = m_totemHealed.begin(); it != m_totemHealed.end();) {
            if (covered.count(*it) != 0) {
                ++it;
                continue;
            }
            if (Entity* creature = find(*it); creature != nullptr && creature->kind == EntityKind::creature) {
                (void)m_creatures.remove_statuses(*creature, kTotemHeal, "", "no living totem covers it");
            }
            it = m_totemHealed.erase(it);
        }
    }

    // Medusa's gaze.
    std::set<EntityId> alive;
    std::vector<EntityId> medusas;
    for (const auto& [id, entity] : m_entities) {
        if (medusa(entity)) {
            medusas.push_back(id);
            alive.insert(id);
        }
    }
    for (auto it = m_medusaGazeNext.begin(); it != m_medusaGazeNext.end();) {
        it = alive.count(it->first) != 0 ? std::next(it) : m_medusaGazeNext.erase(it);
    }
    for (const EntityId medusaId : medusas) {
        const Entity* boss = find(medusaId);
        if (boss == nullptr || in_settlement(*boss)) {
            continue;
        }
        std::vector<EntityId> players;
        bool playerNear = false;
        for_each_near(boss->space, boss->position, kGazeRange, [&](Entity& other) {
            if (other.kind != EntityKind::player || other.life.dead) {
                return;
            }
            const float flat = flat_distance(boss->position, other.position);
            if (flat > kGazeRange) {
                return;
            }
            playerNear = true;
            if (std::fabs(boss->position.z - other.position.z) > kGazeHeight || in_settlement(other)) {
                return;
            }
            if (flat > 0.01F && specials_turn_between(specials_yaw_to(boss->position, other.position), boss->creature.yaw) > kGazeHalfAngle) {
                return;
            }
            players.push_back(other.id);
        });
        if (!playerNear) {
            m_medusaGazeNext.erase(medusaId);
            continue;
        }
        auto next = m_medusaGazeNext.find(medusaId);
        if (next != m_medusaGazeNext.end() && now < next->second) {
            continue;
        }
        m_medusaGazeNext[medusaId] = now + kGazeInterval;
        for (const EntityId playerId : players) {
            if (Entity* player = find(playerId); player != nullptr && player->kind == EntityKind::player && !player->life.dead) {
                StatusApply how;
                how.source = StatusSource{StatusSourceKind::command, "AI_Medusa_GorgonGaze", 0, medusaId};
                (void)m_statuses.apply(*player, kGaze, how);
            }
        }
    }

    // Phase 20E-2: nest spawns. A living Totem_Scorpion_Nest_ELITE spawns one Desert_Scorpion_Small every 20 s while a living player
    // is within 25 m (our rule; the first child comes 20 s after a player enters that range). At most 3 living children per nest.
    // Children spawn within 3 m of the nest and use the normal creature AI and loot. A dead nest spawns nothing more; its children live on.
    // No spawning in settlements.
    {
        struct NestSpawnLocal {
            std::vector<EntityId> children;
            WorldClock::time_point next{};
            bool armed{false};
        };
        std::vector<EntityId> nests;
        for (const auto& [id, entity] : m_entities) {
            if (entity.kind == EntityKind::creature && entity.creature.kind != nullptr && entity.creature.kind->id == "Totem_Scorpion_Nest_ELITE") {
                nests.push_back(id);
            }
        }
        for (auto it = m_nestSpawns.begin(); it != m_nestSpawns.end();) {
            const Entity* nest = find(it->first);
            const bool present = nest != nullptr && nest->kind == EntityKind::creature && nest->creature.kind != nullptr
                                 && nest->creature.kind->id == "Totem_Scorpion_Nest_ELITE";
            if (present) {
                ++it;
                continue;
            }
            it = m_nestSpawns.erase(it);
        }
        for (const EntityId nestId : nests) {
            const Entity* nest = find(nestId);
            if (nest == nullptr) {
                continue;
            }
            NestSpawnState& state = m_nestSpawns[nestId];
            std::vector<EntityId> living;
            for (const EntityId child : state.children) {
                const Entity* c = find(child);
                if (c != nullptr && c->kind == EntityKind::creature && !c->creature.dead) {
                    living.push_back(child);
                }
            }
            state.children = living;
            if (nest->creature.dead || in_settlement(*nest)) {
                state.armed = false;
                continue;
            }
            bool playerNear = false;
            for_each_near(nest->space, nest->position, kNestRange, [&](Entity& other) {
                if (other.kind == EntityKind::player && !other.life.dead && !in_settlement(other)
                    && flat_distance(nest->position, other.position) <= kNestRange) {
                    playerNear = true;
                }
            });
            if (!playerNear) {
                state.armed = false;
                continue;
            }
            if (!state.armed) {
                state.armed = true;
                state.next = now + kNestInterval;
                continue;
            }
            if (now < state.next) {
                continue;
            }
            state.next = now + kNestInterval;
            if (state.children.size() >= kNestMaxChildren) {
                continue;
            }
            const float angle = static_cast<float>(state.children.size()) * 2.0943951F;
            const state::WorldPosition at{nest->position.x + 2.0F * std::cos(angle), nest->position.y + 2.0F * std::sin(angle), nest->position.z};
            const std::uint32_t level = nest->creature.level;
            if (Entity* child = m_creatures.spawn("Desert_Scorpion_Small", at, 0.0F, level).entity) {
                if (NestSpawnState* again = &m_nestSpawns[nestId]) {
                    again->children.push_back(child->id);
                }
            }
        }
    }

    // Phase 20E-2: corruption barbs. A living Lost_Totem_60 applies TotemDisease (healing reduced 30 percent) to each living player
    // within 10 m, refreshed every 2 s with a duration of 6 s, so it fades after the player leaves the range (our substitute and rule).
    // Not in settlements. It is a creature effect on players and uses no PvP path.
    if (data->status(kTotemDisease) != nullptr) {
        std::vector<EntityId> barbs;
        for (const auto& [id, entity] : m_entities) {
            if (entity.kind == EntityKind::creature && entity.creature.kind != nullptr && !entity.creature.dead
                && entity.creature.kind->id == "Lost_Totem_60" && !in_settlement(entity)) {
                barbs.push_back(id);
            }
        }
        for (const EntityId barbId : barbs) {
            const Entity* barb = find(barbId);
            if (barb == nullptr) {
                continue;
            }
            auto next = m_barbNext.find(barbId);
            if (next != m_barbNext.end() && now < next->second) {
                continue;
            }
            m_barbNext[barbId] = now + kBarbInterval;
            std::vector<EntityId> players;
            for_each_near(barb->space, barb->position, kBarbRange, [&](Entity& other) {
                if (other.kind == EntityKind::player && !other.life.dead && !in_settlement(other)
                    && flat_distance(barb->position, other.position) <= kBarbRange) {
                    players.push_back(other.id);
                }
            });
            for (const EntityId playerId : players) {
                if (Entity* player = find(playerId); player != nullptr && player->kind == EntityKind::player && !player->life.dead) {
                    StatusApply how;
                    how.seconds = kBarbDuration;
                    how.fixedTime = true;
                    how.source = StatusSource{StatusSourceKind::command, "Lost_Totem_60", 0, barbId};
                    (void)m_statuses.apply(*player, kTotemDisease, how);
                }
            }
        }
        for (auto it = m_barbNext.begin(); it != m_barbNext.end();) {
            const Entity* barb = find(it->first);
            it = (barb != nullptr && barb->kind == EntityKind::creature) ? std::next(it) : m_barbNext.erase(it);
        }
    }
}

} // namespace soulwarden::backend::world

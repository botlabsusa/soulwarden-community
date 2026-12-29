// Phase 18D: Community Edition stand-in for Challenging Pharaoh (1625_0701_challengingpharaoh) task 38,
// 1625_0701_d_03_01_Kill_1_Imhotep. The kill target Imhotep is an encounter entry of the level data that the backend does not spawn,
// so the quest was unsupported. While a character has task 38 Active and is in Imhotep's chamber, the world keeps one copy of Herihor
// (AnubianGuardian_Reaver_Named_00) for that character near the task position. The copy is tagged with the owner's character id
// (Creature::ceStandInOwner). Its kill counts as "imhotep" for the owner only, and only when the owner did damage; it gives no other
// quest credit, no loot, and no quest drops (Rewards::killed). Quest support counts "imhotep" as supplied (QuestSupport::build).

#include <cmath>
#include <string>
#include <unordered_map>
#include <vector>

#include "world/creatures.h"
#include "world/world.h"

namespace soulwarden::backend::world {
namespace {

constexpr const char* kObjective = "1625_0701_challengingpharaoh";
constexpr const char* kTask = "1625_0701_d_03_01_Kill_1_Imhotep";
constexpr const char* kKind = "AnubianGuardian_Reaver_Named_00";
constexpr state::WorldPosition kTaskPosition{4808.187F, 9364.142F, 360.940F};
/** The copy appears while the owner is this far (horizontal, meters) or less from the task position. */
constexpr float kCeStandInSpawnRadius = 60.0F;
/** Hysteresis: the copy goes only when the owner is farther than this from the task position. */
constexpr float kCeStandInLeaveRadius = 80.0F;
/** The copy stands this far from the task position, inside the chamber, at the task height. */
constexpr float kCeStandInOffset = 15.0F;

float flat_distance(const state::WorldPosition& a, const state::WorldPosition& b) {
    const float dx = a.x - b.x;
    const float dy = a.y - b.y;
    return std::sqrt(dx * dx + dy * dy);
}

} // namespace

void World::tick_ce_stand_ins() {
    if (m_options.creatureData == nullptr) {
        return;
    }
    // The copies in the world, by owner. A dead copy (its kill was settled) and a duplicate go.
    std::unordered_map<std::string, EntityId> copies;
    std::vector<EntityId> drop;
    for (const auto& [id, entity] : m_entities) {
        if (entity.kind != EntityKind::creature || entity.creature.ceStandInOwner.empty()) {
            continue;
        }
        if (entity.creature.dead || copies.count(entity.creature.ceStandInOwner) != 0) {
            drop.push_back(id);
            continue;
        }
        copies.emplace(entity.creature.ceStandInOwner, id);
    }
    std::unordered_map<std::string, bool> wanted;
    for_each_character([&](const Entity& character) {
        const std::optional<std::uint8_t> state = m_quests.task_state(character, kObjective, kTask);
        if (!state || *state != quest_state::kActive || character.space != kMainSpace) {
            return;
        }
        const float distance = flat_distance(character.position, kTaskPosition);
        const bool has = copies.count(character.characterId) != 0;
        if (distance <= kCeStandInSpawnRadius || (has && distance <= kCeStandInLeaveRadius)) {
            wanted[character.characterId] = true;
        }
    });
    for (const auto& [owner, id] : copies) {
        if (wanted.count(owner) == 0) {
            drop.push_back(id);
        }
    }
    for (const EntityId id : drop) {
        (void)m_creatures.remove(id);
    }
    for (const auto& [owner, _] : wanted) {
        if (copies.count(owner) != 0) {
            continue;
        }
        const state::WorldPosition place{kTaskPosition.x + kCeStandInOffset, kTaskPosition.y, kTaskPosition.z};
        const CreatureResult made = m_creatures.spawn(kKind, place, 0.0F);
        if (made.entity != nullptr) {
            made.entity->creature.ceStandInOwner = owner;
        }
    }
}

} // namespace soulwarden::backend::world

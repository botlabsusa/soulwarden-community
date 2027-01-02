#include "world/instances.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cctype>

#include "core/logging/log.h"
#include "gamedata/gathering_data.h"
#include "gamedata/interaction_data.h"
#include "gamedata/quest_data.h"
#include "world/encounters.h"
#include "world/gathering.h"
#include "world/position_index.h"
#include "world/interactions.h"
#include "world/levels.h"
#include "world/quests.h"
#include "world/inventory.h"
#include "world/ownership.h"
#include "world/progress.h"
#include "world/solo_tuning.h"
#include "world/rewards.h"
#include "gamedata/loot_tables.h"
#include "world/world.h"

namespace soulwarden::backend::world {

namespace {

/** The interaction actions of an entrance and of an exit portal (the client enum 0x35E99B0; research expeditions.md). */
constexpr std::uint8_t kOpenDungeonMenu = 71;
constexpr std::uint8_t kEnterDungeon = 72;
constexpr std::uint8_t kExitDungeon = 74;

bool same_text(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
           });
}

/**
 * Stage QG9a: the entrance of a game mode (docs/systems/instances.md). OpenDungeonMenu (action 71, committed): the client opens its window
 * itself (dungeonenterscreen); the backend accepts the use. An Enter option (action 72, one time; the option of the Medea entrance has the
 * text EnterQuestCaerDun: the mode comes from m_gameMode of the entrance): the checks of Instances::entrance_result, the result 3094, and the
 * entry in the next tick of the world (the reply 3743 of the request goes first; a move inside the request would end its committed use).
 */
class EntranceHandler final : public InteractionHandler {
public:
    explicit EntranceHandler(World& world) : m_world(world) {}
    [[nodiscard]] const char* name() const override {
        return "the entrance of a game mode";
    }
    [[nodiscard]] InteractionVerdict begin(Entity& character, const InteractionContext& context) override {
        if (context.option->action == kOpenDungeonMenu) {
            return InteractionVerdict::accepted;
        }
        if (context.option->action != kEnterDungeon || !context.object->entrance) {
            return InteractionVerdict::refused;
        }
        const gamedata::DungeonEntrance& entrance = *context.object->entrance;
        const std::uint32_t result = m_world.instances().entrance_result(character, entrance, context.difficulty);
        if (result != dungeon_result::kSuccess) {
            m_world.dungeon_result(character.owner, entrance.target, context.object->group, result);
            return InteractionVerdict::refused;
        }
        // Code review of stage QG9a, finding QG9AR-R6: the result 3094 comes from the entry of the next tick: Success after the commit of its
        // rows and before the level change; EntranceActivationFailure when the entry fails (a store that refused the rows).
        m_world.after(std::chrono::milliseconds(0), [characterId = character.characterId, owner = character.owner, mode = entrance.mode,
                                                     target = entrance.target, group = context.object->group,
                                                     difficulty = context.difficulty](World& world) {
            const InstanceResult entered = world.instances().enter_mode(characterId, mode, [&world, owner, target, group]() {
                world.dungeon_result(owner, target, group, dungeon_result::kSuccess);
            }, difficulty);
            if (entered.error != InstanceError::none) {
                world.dungeon_result(owner, target, group, dungeon_result::kEntranceActivationFailure);
            }
        });
        return InteractionVerdict::accepted;
    }

private:
    World& m_world;
};

/**
 * Stage QG9a: the exit portal of an instance (ExitDungeon, action 74, one time): a server child of the space of the instance. The leave in
 * the next tick of the world (the reply 3743 goes first), with the rows of an exit.
 */
class ExitHandler final : public InteractionHandler {
public:
    explicit ExitHandler(World& world) : m_world(world) {}
    [[nodiscard]] const char* name() const override {
        return "the exit portal of an instance";
    }
    [[nodiscard]] InteractionVerdict begin(Entity& character, const InteractionContext& context) override {
        const Instance* instance = m_world.instances().instance_of(character.characterId);
        // Stage QG9d: a portal of the instance (a server child that the instance system made), or the exit portal of the mode root of its
        // mode that the client makes from the level data (InteractionObject::exitMode). Stage DG3: also the exit stone of the level set of an
        // own level (Amrine: a capital of the level next to the start that the client makes). A level object in an instance has the state
        // of the space of the instance (InteractionContext::levelSpace; one rule, docs/systems/interactions.md).
        const bool own = instance != nullptr
                         && std::find(instance->objects.begin(), instance->objects.end(), context.instance) != instance->objects.end();
        const bool level = instance != nullptr && context.levelSpace == instance->space && context.object != nullptr
                           && (context.catalog != nullptr
                               || (!context.object->exitMode.empty() && same_text(context.object->exitMode, instance->mode)));
        if (context.option->action != kExitDungeon || instance == nullptr || instance->space != character.space || (!own && !level)) {
            return InteractionVerdict::refused;
        }
        m_world.after(std::chrono::milliseconds(0), [characterId = character.characterId](World& world) {
            (void)world.instances().leave(characterId, InstanceLeave::exitPortal);
        });
        return InteractionVerdict::accepted;
    }

private:
    World& m_world;
};

} // namespace

const char* instance_leave_text(InstanceLeave cause) {
    switch (cause) {
    case InstanceLeave::command:
        return "a command";
    case InstanceLeave::exitPortal:
        return "the exit portal";
    case InstanceLeave::request:
        return "a leave request of the client (3309, 1980, or 926)";
    }
    return "unknown";
}

const char* instance_error_text(InstanceError error) {
    switch (error) {
    case InstanceError::none:
        return "none";
    case InstanceError::noData:
        return "the backend has no game modes (make game-modes.json with tools/gamedata/game-modes.sh)";
    case InstanceError::unknownMap:
        return "the game modes have no map with this id (a mode with more than one map needs its map id)";
    case InstanceError::notInWorld:
        return "the character is not in the world";
    case InstanceError::inInstance:
        return "the character is in an instance (instance return first)";
    case InstanceError::notInInstance:
        return "the character is in no instance";
    case InstanceError::unknownInstance:
        return "no instance with this id";
    case InstanceError::wrongMap:
        return "the instance is of a different map";
    case InstanceError::full:
        return "the instance has its largest number of members";
    case InstanceError::storage:
        return "the database did not accept the rows: nothing changed";
    case InstanceError::badReturnPlace:
        return "the place of the character is not a place of a travel: it cannot be its return place";
    }
    return "unknown";
}

Instances::Instances(World& world, state::Store& store, const gamedata::GameModes* data)
    : m_world(world), m_store(store), m_data(data), m_entranceHandler(std::make_unique<EntranceHandler>(world)),
      m_exitHandler(std::make_unique<ExitHandler>(world)), m_puzzles(world) {
    // Stage QG9a: each option of an entrance (OpenDungeonMenu and the Enter options of action 72) and of an exit portal (ExitDungeon). The
    // handlers test the action of the option.
    world.interactions().register_kind_handler(gamedata::InteractionKind::dungeonEntrance, *m_entranceHandler);
    world.interactions().register_kind_handler(gamedata::InteractionKind::dungeonExit, *m_exitHandler);
}

Instances::~Instances() = default;

bool Instances::has_space(SpaceId space) const {
    return space == kMainSpace || m_bySpace.contains(space);
}

const SpaceLevel* Instances::level_of(SpaceId space) const {
    if (space == kMainSpace) {
        return &m_mainLevel;
    }
    const Instance* instance = instance_of_space(space);
    return instance != nullptr ? &instance->level : nullptr;
}

const Instance* Instances::find(std::uint64_t id) const {
    const auto found = m_instances.find(id);
    return found == m_instances.end() ? nullptr : &found->second;
}

const Instance* Instances::instance_of_space(SpaceId space) const {
    const auto found = m_bySpace.find(space);
    return found == m_bySpace.end() ? nullptr : find(found->second);
}

const Instance* Instances::instance_of(const std::string& characterId) const {
    const auto found = m_byCharacter.find(characterId);
    return found == m_byCharacter.end() ? nullptr : find(found->second);
}

void Instances::tick() {
    recover();
    // Stage QG9a: the empty instances with content whose timer came (only the instances: MP-8).
    const WorldClock::time_point now = m_world.clock().now();
    std::vector<std::uint64_t> due;
    for (const auto& [id, instance] : m_instances) {
        if (instance.members.empty() && instance.emptyUntil && *instance.emptyUntil <= now) {
            due.push_back(id);
        }
    }
    for (const std::uint64_t id : due) {
        ++m_counts.emptyEnded;
        end_instance(id, "it was empty for the time of its mode");
    }
    // Stage QG9d: the quest objects of the instances (only the instances with quest objects: MP-8).
    for (auto& [id, instance] : m_instances) {
        if (!instance.questObjects.empty()) {
            look_quest_objects(instance);
        }
        // Stage DG3: the activation of the checkpoints (only the instances with checkpoints and their members: MP-8).
        if (!instance.checkpoints.empty()) {
            look_checkpoints(instance);
        }
        // SD-52: the FTUE satchel and ancient chest by proximity (the ftue_v2 level set has no server interaction objects).
        if (instance.ftue) {
            look_ftue_loot(instance);
        }
        // Phase 6A: the expedition puzzles (only the instances of an expedition with puzzle steps: MP-8).
        if (!instance.puzzles.expedition.empty()) {
            m_puzzles.tick(instance);
            for (const std::string& bossId : m_puzzles.take_ready_bosses(instance)) {
                for (const gamedata::LevelBossEncounter& boss : instance.bossEncounters) {
                    if (boss.id == bossId && instance.defeatedBosses.count(boss.id) == 0) {
                        credit_boss(instance, boss);
                    }
                }
            }
        }
    }
    tick_pvp_matches(now);
}

std::uint32_t Instances::group_size(const Entity& character) const {
    (void)character;
    // [agent] The backend has no group system (roadmap 6.3, stage DG6): the group of an entry is the character.
    return 1;
}

bool Instances::group_size_allowed(std::string_view mode, std::uint32_t groupSize) const {
    if (same_text(mode, "Catacombs")) {
        // Phase 6C: the Catacombs are a mode for 1-3 players.
        return groupSize >= 1 && groupSize <= 3;
    }
    const gamedata::GameModes* modes = data();
    const gamedata::GameMap* map = modes != nullptr ? modes->find(std::string(mode)) : nullptr;
    return map == nullptr || map->teamCapacity == 0 || groupSize <= map->teamCapacity;
}

bool Instances::mode_runs(std::string_view mode) const {
    if (const PvpModeKind pvpKind = pvp_mode_kind(mode); pvpKind != PvpModeKind::none) {
        if (pvpKind == PvpModeKind::war) {
            return true;
        }
        return find_pvp_map(pvpKind, {}) != nullptr;
    }
    const gamedata::GameModes* modes = data();
    const gamedata::GameMap* map = modes != nullptr ? modes->find(std::string(mode)) : nullptr;
    if (map == nullptr || !same_text(map->mode, mode)) {
        return false;
    }
    if (map->level != kMainLevel && map->soloTrial) {
        // Stage QG9e: a solo mode of an own level runs with an accepted data set of its level (the first read of the set gives its instance
        // recipes to the encounter system, Encounters::add_level) and the runner takes each instance recipe of the mode (the rule of stage
        // QG9a: Encounters::runs_mode). The solo modes have IsDungeon 1 too [data: QuestLiang, QuestAdiana]: before this stage the rule of an
        // expedition below took them with the set alone (an instance with no encounter).
        return m_world.levels().available(map->level) && m_world.encounters().runs_mode(std::string(mode));
    }
    if (map->dungeon && map->level != kMainLevel) {
        // Stage DG3 [orchestrator scope: the encounters of an expedition are stage DG5]: an expedition runs with the content of the data set
        // of its level (its creatures, its navigation, its objects, its checkpoints).
        return m_world.levels().available(map->level);
    }
    if (same_text(map->mode, "Catacombs")) {
        // Phase 6C: the Catacombs (nw_catacomb_00, IsDungeon 0) run with an accepted data set of their level.
        return m_world.levels().available(map->level);
    }
    if (map->dungeon && same_text(map->mode, "DungeonEbonscale00")) {
        // Phase 6B: Dynasty Shipyard runs on newworld_vitaeeterna with scripted boss encounters and solo puzzles.
        return true;
    }
    return m_world.encounters().runs_mode(std::string(mode));
}

std::uint32_t Instances::entrance_result(const Entity& character, const gamedata::DungeonEntrance& entrance, std::uint32_t difficulty) const {
    // The checks of an entry, in this order (docs/systems/instances.md, "The entry at the entrance of an expedition"); a refusal changes
    // nothing (rule MP-5). The result values: eDungeonActivateResponse (research dungeons.md 3.3).
    const gamedata::GameModes* modes = data();
    const gamedata::GameMap* map = modes != nullptr ? modes->find(entrance.mode) : nullptr;
    const char* cause = nullptr;
    std::uint32_t result = dungeon_result::kSuccess;
    const std::uint32_t group = group_size(character);
    if (map == nullptr) {
        cause = "the game modes have no map of the mode (or more than one)";
        result = dungeon_result::kEntranceActivationFailure;
    } else if (!same_text(map->mode, entrance.mode)) {
        cause = "the map is of a different mode";
        result = dungeon_result::kEntranceActivationFailure;
    } else if (character.space != kMainSpace || m_byCharacter.contains(character.characterId)) {
        cause = "the character is in an instance";
        result = dungeon_result::kGroupAlreadyInDungeon;
    } else if (difficulty != 0
               && !(difficulty <= 3 && map->mutableMode && m_world.mutators().active(map->mode))) {
        // Stage DG3 / Phase 6D: a mutation tier 1 to 3 is accepted on a mutable mode that is in the active rotation (all 11 by default).
        // A tier of 4 or more, a tier of a mode that is not mutable, and a tier of a mode outside the rotation are refused with 14.
        cause = !map->mutableMode ? "a mutation tier of a mode that is not mutable (IsMutable 0)"
                : difficulty > 3  ? "a mutation tier above M3"
                                  : "a mutation tier of a mutable mode that is not in the active mutation rotation";
        result = dungeon_result::kMutationDifficultyReq;
    } else if (character.progression.level < map->requiredLevel) {
        cause = "the level of the character is below RequiredLevel of the mode";
        result = dungeon_result::kEntranceActivationFailure;
    } else if (!map->entryConditional.empty() && !m_world.quests().conditional(character, map->entryConditional)) {
        // Stage DG3 [data: EntryAchievementConditional; the queue HUD of the client tests it too (CanEnterDungeon)].
        cause = "the character does not have the achievements of EntryAchievementConditional of the mode";
        result = dungeon_result::kEntranceActivationFailure;
    } else if (!map->requiredItemClasses.empty()) {
        // Stage DG3 [data: RequiredConsumableItemClasses; agent: no row of the supported build has one, and the backend has no check of an
        // item class yet].
        cause = "the mode needs an item of RequiredConsumableItemClasses (the backend has no check of an item class)";
        result = dungeon_result::kMissingReqItem;
    } else if (group < kMinimumGroupSize) {
        cause = "the group is smaller than the minimum group size (decision D7: 1)";
        result = dungeon_result::kNotEnoughMembers;
    } else if ((map->teamCapacity != 0 && group > map->teamCapacity) || !group_size_allowed(map->mode, group)) {
        cause = "the group is larger than TeamCapacity of the mode";
        result = dungeon_result::kTooManyMembers;
    } else if (const std::string_view off = encounter_rules::mode_off(entrance.mode, m_world.options().questMedusaRuns); !off.empty()) {
        // Stage QG9b: the setting of the mode (encounter_rules::kQuestMedusaRuns) turns it off; the reason is a literal (it ends with NUL).
        cause = off.data();
        result = dungeon_result::kEntranceActivationFailure;
    } else if (!mode_runs(entrance.mode)) {
        cause = map->level != kMainLevel && !m_world.levels().available(map->level)
                    ? "the backend has no accepted data set of the level of the mode (tools/gamedata/level.sh)"
                    : "the backend does not run the content of the mode (docs/systems/instances.md)";
        result = dungeon_result::kEntranceActivationFailure;
    }
    const_cast<InstanceCounts&>(m_counts).entranceRequests += 1;
    if (cause != nullptr) {
        const_cast<InstanceCounts&>(m_counts).entranceRefused += 1;
        log::write("world: the entry of character %s at the entrance of the mode %s (difficulty %u) is refused: %s (result %u)",
                   character.characterId.c_str(), entrance.mode.c_str(), static_cast<unsigned>(difficulty), cause,
                   static_cast<unsigned>(result));
    } else {
        log::write("world: the entry of character %s at the entrance of the mode %s is accepted (result 0, map %s, group %u)",
                   character.characterId.c_str(), entrance.mode.c_str(), map->id.c_str(), static_cast<unsigned>(group));
    }
    return result;
}

InstanceResult Instances::enter_mode(const std::string& characterId, const std::string& mode, const std::function<void()>& committed,
                                     std::uint32_t difficulty) {
    InstanceResult result;
    const gamedata::GameModes* modes = data();
    const gamedata::GameMap* map = modes != nullptr ? modes->find(mode) : nullptr;
    if (map == nullptr) {
        ++m_counts.refused;
        result.error = InstanceError::unknownMap;
        return result;
    }
    // The empty instance of the mode that the character left (its timer runs) and whose content did not succeed: the character joins it
    // again [agent: the content stays for the timeout of the mode, and a character that left it by mistake comes back to its fight; after a
    // success an entry is a new run].
    std::uint64_t join = 0;
    for (const auto& [id, instance] : m_instances) {
        if (instance.map == map->id && instance.members.empty() && instance.emptyUntil && !instance.succeeded
            && instance.former.contains(characterId)
            && instance.difficulty == (difficulty <= 3 ? difficulty : 0)) {
            // Phase 6D: a join again only of an instance of the same difficulty (a normal run does not join a mutated one, or the other way).
            join = id;
            break;
        }
    }
    result = enter(characterId, map->id, join, committed, difficulty);
    if (result.error == InstanceError::none && join != 0) {
        ++m_counts.rejoined;
    }
    return result;
}

bool Instances::in_mode(const Entity& character, std::string_view mode) const {
    const Instance* instance = instance_of(character.characterId);
    return instance != nullptr && character.space == instance->space && !mode.empty() && same_text(instance->mode, mode);
}

void Instances::content_succeeded(SpaceId space) {
    const auto found = m_bySpace.find(space);
    if (found == m_bySpace.end()) {
        return;
    }
    Instance& instance = m_instances.at(found->second);
    if (m_world.encounters().space_done(space)) {
        instance.succeeded = true;
    }
    log::write("world: the content of instance %llu (%s) succeeded%s", static_cast<unsigned long long>(instance.id), instance.map.c_str(),
               instance.succeeded ? "" : " in part (an other encounter of the mode waits)");
}

void Instances::membership_changed(const std::string& characterId) {
    Entity* character = m_world.find_character(characterId);
    if (character == nullptr) {
        return;
    }
    // The GameModeParticipant state (static read E2 of stage QG9a): the entry of the instance of the character, or the empty map.
    const Instance* instance = instance_of(characterId);
    if (instance != nullptr && instance->ftue && character->space == instance->space) {
        // Stage C1: the client has no FTUE game mode.
        character->gameModeMembership.reset();
    } else if (instance != nullptr && character->space == instance->space) {
        GameModeMembership membership;
        membership.actor = instance->modeActor;
        membership.group = instance->modeEntity;
        membership.facet = instance->modeEntity;
        membership.modeCrc = gamedata::quest_crc(instance->mode);
        membership.mapCrc = gamedata::quest_crc(instance->map);
        const auto member = instance->members.find(characterId);
        membership.enteredNs = m_world.clock().wall_time_ns(member != instance->members.end() ? member->second.entered : instance->started);
        const gamedata::GameMap* map = data() != nullptr ? data()->find(instance->map) : nullptr;
        membership.dungeon = map != nullptr && map->dungeon;
        membership.pvpMode = instance->pvpMatch.kind != PvpModeKind::none;
        character->gameModeMembership = membership;
        character->gameModeKnown = true;
    } else {
        character->gameModeMembership.reset();
    }
    if (character->gameModeKnown) {
        m_world.touch(character->id, ComponentKey::gameModeParticipant);
        // Stage QG9e: the PlayerArena state (isInArena while the membership is in a dungeon mode, false after the leave).
        m_world.touch(character->id, ComponentKey::playerArena);
    }
    // Stage DG3: the home point list (the checkpoints of the instance, or the empty list after the leave).
    home_points_changed(characterId);
    m_world.quests().mode_changed(*character);
}

std::size_t Instances::make_checkpoints(Instance& instance) {
    const gamedata::LevelData* level = m_world.levels().data_of(instance.space);
    if (level == nullptr || !level->interaction_part().loaded) {
        return 0;
    }
    const gamedata::InteractionData& rows = level->interactions();
    for (std::uint32_t index = 0; index < rows.checkpoints().size(); ++index) {
        const gamedata::ModeCheckpoint& data = rows.checkpoints()[index];
        if (!same_text(data.mode, instance.mode) || !same_text(data.map, instance.map) || data.templateIndex >= rows.templates().size()) {
            continue;
        }
        // The server child of the checkpoint (the crystal; the client shows it only after the record of the server: m_isClientAuthoratative
        // false) [data; agent: the mode script that spawns it at the start of the instance is not in the client].
        const Interactions::SpawnedContainer made = m_world.interactions().spawn_container(
            data.templateIndex, data.position, data.yaw, data.spawner + "/instance/" + std::to_string(instance.id), instance.space, &rows);
        InstanceCheckpoint checkpoint;
        checkpoint.index = index;
        checkpoint.center = data.triggerCenter;
        checkpoint.radius = data.triggerRadius;
        checkpoint.cooldown = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::duration<double>(data.cooldown));
        HomePoint& point = checkpoint.point;
        if (made.entity != nullptr) {
            checkpoint.entity = made.entity->id;
            instance.objects.push_back(made.entity->id);
            // The reference of the point: the actor of the child, its G, and the facet target of its HomeComponent (K = root XOR G; the
            // instance id of an entity of the slice is its id XOR K; the target is the instance id plus the component id: protocol notes 4.2).
            point.actor = made.entity->actor.bytes;
            point.group = made.entity->id;
            point.facet = (data.homeEntity ^ (rows.templates()[data.templateIndex].root ^ made.entity->id)) + data.homeComponent;
        }
        point.name = data.name;
        point.position = data.respawn;
        point.cooldownNs = static_cast<std::uint64_t>(checkpoint.cooldown.count());
        point.type = data.type;
        point.id = data.spawner;
        point.unique = index + 1;
        instance.checkpoints.push_back(std::move(checkpoint));
        ++m_counts.checkpointsMade;
    }
    return instance.checkpoints.size();
}

std::size_t Instances::make_exit_portals(Instance& instance) {
    const gamedata::LevelData* level = m_world.levels().data_of(instance.space);
    if (level == nullptr || !level->interaction_part().loaded) {
        return 0;
    }
    const gamedata::InteractionData& rows = level->interactions();
    std::size_t madeCount = 0;
    for (const gamedata::ModeExitPortal& portal : rows.exit_portals()) {
        if (!same_text(portal.mode, instance.mode) || !same_text(portal.map, instance.map)
            || portal.templateIndex >= rows.templates().size()
            || rows.templates()[portal.templateIndex].kind != gamedata::InteractionKind::dungeonExit) {
            continue;
        }
        const Interactions::SpawnedContainer made = m_world.interactions().spawn_container(
            portal.templateIndex, portal.position, portal.yaw,
            portal.spawner + "/instance/" + std::to_string(instance.id), instance.space, &rows);
        if (made.entity != nullptr) {
            instance.objects.push_back(made.entity->id);
            ++madeCount;
        }
    }
    return madeCount;
}

void Instances::look_checkpoints(Instance& instance) {
    bool changed = false;
    for (const auto& [characterId, member] : instance.members) {
        const Entity* character = m_world.find_character(characterId);
        if (character == nullptr || character->space != instance.space || character->life.dead) {
            continue;
        }
        for (InstanceCheckpoint& checkpoint : instance.checkpoints) {
            if (checkpoint.active) {
                continue;
            }
            const float dx = character->position.x - checkpoint.center.x;
            const float dy = character->position.y - checkpoint.center.y;
            const float dz = character->position.z - checkpoint.center.z;
            // [data: the sphere of the detection volume of the server facet of the HomeComponent (5 m for a crystal, 30 m for the entrance)]
            if (dx * dx + dy * dy + dz * dz <= checkpoint.radius * checkpoint.radius) {
                checkpoint.active = true;
                changed = true;
                ++m_counts.checkpointsActivated;
                log::write("world: character %s activated the checkpoint %s of instance %llu (%s) at %.2f %.2f %.2f", characterId.c_str(),
                           checkpoint.point.id.c_str(), static_cast<unsigned long long>(instance.id), instance.map.c_str(),
                           static_cast<double>(checkpoint.center.x), static_cast<double>(checkpoint.center.y),
                           static_cast<double>(checkpoint.center.z));
            }
        }
    }
    if (changed) {
        // [agent] A checkpoint is of the instance: each member gets it (the group of a later stage shares it).
        for (const auto& [characterId, member] : instance.members) {
            home_points_changed(characterId);
        }
    }
}

void Instances::home_points_changed(const std::string& characterId) {
    Entity* character = m_world.find_character(characterId);
    if (character == nullptr) {
        return;
    }
    std::vector<HomePoint> points;
    const Instance* instance = instance_of(characterId);
    if (instance != nullptr && character->space == instance->space) {
        const auto cooldowns = instance->checkpointCooldowns.find(characterId);
        for (const InstanceCheckpoint& checkpoint : instance->checkpoints) {
            if (!checkpoint.active) {
                continue;
            }
            HomePoint point = checkpoint.point;
            if (cooldowns != instance->checkpointCooldowns.end()) {
                const auto used = cooldowns->second.find(point.id);
                if (used != cooldowns->second.end() && used->second > m_world.clock().now()) {
                    point.cooldownEndNs = m_world.clock().wall_time_ns(used->second);
                }
            }
            points.push_back(std::move(point));
        }
    }
    // The first list of the world entry comes with the first checkpoint of an instance; a leave sends the empty list.
    if (!character->homePointsKnown && points.empty() && (instance == nullptr || instance->checkpoints.empty())) {
        return;
    }
    const bool same = character->homePointsKnown && points.size() == character->homePoints.size()
                      && std::equal(points.begin(), points.end(), character->homePoints.begin(), [](const HomePoint& a, const HomePoint& b) {
                             return a.id == b.id && a.group == b.group && a.cooldownEndNs == b.cooldownEndNs;
                         });
    if (same) {
        return;
    }
    character->homePoints = std::move(points);
    character->homePointsKnown = true;
    m_world.touch(character->id, ComponentKey::playerHome);
}

std::optional<state::WorldPosition> Instances::use_checkpoint(const Entity& character, const std::string& id) {
    const auto owned = m_byCharacter.find(character.characterId);
    if (owned == m_byCharacter.end() || id.empty()) {
        return std::nullopt;
    }
    Instance& instance = m_instances.at(owned->second);
    if (character.space != instance.space) {
        return std::nullopt;
    }
    // Code review of stage DG3, finding DG3R-R1: the cooldowns of the character are of the instance (they stay over a leave and a disconnect).
    std::map<std::string, WorldClock::time_point>& cooldowns = instance.checkpointCooldowns[character.characterId];
    const WorldClock::time_point now = m_world.clock().now();
    std::erase_if(cooldowns, [&](const auto& entry) { return entry.second <= now; });
    for (const InstanceCheckpoint& checkpoint : instance.checkpoints) {
        if (!checkpoint.active || checkpoint.point.id != id) {
            continue;
        }
        const auto used = cooldowns.find(id);
        if (used != cooldowns.end() && used->second > now) {
            // [agent; research death-travel.md 4.5: a request of a dead character is not refused] the start of the map.
            log::write("world: the checkpoint %s of instance %llu has its cooldown for character %s: the respawn is at the start of the map",
                       id.c_str(), static_cast<unsigned long long>(instance.id), character.characterId.c_str());
            return std::nullopt;
        }
        cooldowns[id] = now + std::chrono::duration_cast<WorldClock::time_point::duration>(checkpoint.cooldown);
        ++m_counts.checkpointRespawns;
        home_points_changed(character.characterId);
        return checkpoint.point.position;
    }
    return std::nullopt;
}

Instances::ModeRootFiles Instances::mode_root_files(SpaceId space) const {
    // Stage QG9e: the objects of the mode root of an instance of an own level are in the set of its level (its encounter-data.json and the
    // templates of its interaction-data.json); of the main world level in the files of the backend start.
    if (const gamedata::LevelData* level = m_world.levels().data_of(space); level != nullptr) {
        return {level->encounter_part().loaded ? &level->encounters() : nullptr,
                level->interaction_part().loaded ? &level->interactions() : nullptr,
                level->interaction_part().loaded ? &level->interactions() : nullptr};
    }
    return {m_world.encounters().data(), m_world.interactions().data(), nullptr};
}

void Instances::start_content(Instance& instance) {
    // Phase 6D: the affixes of a mutated instance.
    m_world.mutators().start(instance);
    const std::size_t encounters = m_world.encounters().start_space(instance.space, instance.mode);
    instance.content = encounters > 0;
    // The exit portal of the mode (a server child of the mode root: interactobject_portalstone of Medea, 6 m from the start of the map) at
    // the start of the instance [agent: the mode script that spawns it is not in the client]. Stage QG9e: of an own level from its set.
    const ModeRootFiles files = mode_root_files(instance.space);
    const gamedata::EncounterData* recipes = files.recipes;
    const gamedata::InteractionData* catalog = files.catalog;
    std::size_t portals = 0;
    if (recipes != nullptr && catalog != nullptr) {
        for (const gamedata::InstanceObject& object : recipes->instance_objects()) {
            // Stage QG9d [data: m_spawnOnInitialize of the spawner of the mode root; live check of stage QG9c: the client sent ExitDungeon
            // to its own portal of QuestSeraphim]: the client makes a portal whose spawner spawns at the init from the level data (the
            // object with the member mode of interaction-data.json); the instance system makes no second one.
            if (!same_text(object.mode, instance.mode) || !same_text(object.map, instance.map) || object.onInit) {
                continue;
            }
            const std::optional<std::uint32_t> templateIndex = catalog->instance_object(object.slice);
            if (!templateIndex || catalog->templates()[*templateIndex].kind != gamedata::InteractionKind::dungeonExit) {
                continue;
            }
            const Interactions::SpawnedContainer made =
                m_world.interactions().spawn_container(*templateIndex, object.position, object.yaw,
                                                       object.key + "/instance/" + std::to_string(instance.id), instance.space, files.own);
            if (made.entity != nullptr) {
                instance.objects.push_back(made.entity->id);
                ++portals;
            }
        }
    }
    instance.content = instance.content || portals > 0;
    // Stage DG3: the checkpoints of the mode root of an own level, and the content of its level set (its creatures): the instance then waits
    // for the timer of its mode when it is empty, and a former member joins it again [data: TimerThresholdDefault; agent].
    portals += make_exit_portals(instance);
    instance.content = instance.content || portals > 0;
    const std::size_t checkpoints = make_checkpoints(instance);
    const gamedata::LevelData* level = m_world.levels().data_of(instance.space);
    // Phase 6A: the solo puzzle steps of Garden of Genesis and The Lazarus Instrumentality.
    m_puzzles.start(instance);
    if (level != nullptr && !level->boss_encounters().empty()) {
        instance.bossEncounters = level->boss_encounters();
        log::write("instances: loaded %zu scripted boss encounters for instance %llu (%s)",
                   instance.bossEncounters.size(),
                   static_cast<unsigned long long>(instance.id),
                   instance.map.c_str());
    } else if (same_text(instance.mode, "DungeonEbonscale00")) {
        // Phase 6B: Dynasty Shipyard (newworld_vitaeeterna) scripted boss encounters, entrance checkpoint, and exit portal.
        gamedata::LevelBossEncounter chen;
        chen.id = "commander_chen";
        chen.spawnId = "dynasty-boss-chen-0001";
        chen.vitalsId = "Dynasty_Warrior_Named_DG_Ebonscale_00";
        chen.name = "Commander Chen";
        chen.role = "miniboss";
        chen.level = 55;
        chen.posX = 4730.0F;
        chen.posY = 4390.0F;
        chen.posZ = 60.0F;
        chen.triggerRadius = 28.0F;
        chen.coinRewardCents = 20000;
        chen.xpReward = 3000;

        gamedata::LevelBossEncounter isa;
        isa.id = "isabella";
        isa.spawnId = "dynasty-boss-isabella-0002";
        isa.vitalsId = "Isabella_DG_Ebonscale_00";
        isa.name = "Isabella";
        isa.role = "boss";
        isa.level = 55;
        isa.posX = 4725.0F;
        isa.posY = 4250.0F;
        isa.posZ = 47.0F;
        isa.triggerRadius = 34.0F;
        isa.coinRewardCents = 35000;
        isa.xpReward = 5000;
        isa.requiresBosses = {"commander_chen"};

        gamedata::LevelBossEncounter zhou;
        zhou.id = "empress_zhou";
        zhou.spawnId = "dynasty-boss-zhou-0003";
        zhou.vitalsId = "Dynasty_Empress";
        zhou.name = "Empress Zhou";
        zhou.role = "final_boss";
        zhou.level = 55;
        zhou.posX = 4854.70F;
        zhou.posY = 4364.34F;
        zhou.posZ = 83.75F;
        zhou.triggerRadius = 38.0F;
        zhou.coinRewardCents = 50000;
        zhou.xpReward = 7500;
        zhou.requiresBosses = {"isabella"};

        instance.bossEncounters = {std::move(chen), std::move(isa), std::move(zhou)};
        if (instance.checkpoints.empty()) {
            InstanceCheckpoint entrance;
            entrance.index = 0;
            entrance.center = instance.start;
            entrance.radius = 30.0F;
            entrance.point.id = "Checkpoint_Dynasty_Entrance";
            entrance.point.name = "Dynasty Shipyard Entrance";
            entrance.point.position = instance.start;
            entrance.point.unique = 1;
            instance.checkpoints.push_back(std::move(entrance));
            ++m_counts.checkpointsMade;
        }
        if (portals == 0 && catalog != nullptr) {
            for (std::uint32_t ti = 0; ti < catalog->templates().size(); ++ti) {
                if (catalog->templates()[ti].kind == gamedata::InteractionKind::dungeonExit) {
                    const state::WorldPosition portalPos{instance.start.x - 5.0F, instance.start.y, instance.start.z};
                    const Interactions::SpawnedContainer made = m_world.interactions().spawn_container(
                        ti, portalPos, 0.0F, "dynasty_exit/instance/" + std::to_string(instance.id), instance.space, files.own);
                    if (made.entity != nullptr) {
                        instance.objects.push_back(made.entity->id);
                        ++portals;
                    }
                    break;
                }
            }
        }
        log::write("instances: loaded %zu scripted Dynasty Shipyard boss encounters for instance %llu (%s)",
                   instance.bossEncounters.size(), static_cast<unsigned long long>(instance.id), instance.map.c_str());
    }
    if (same_text(instance.mode, "Catacombs")) {
        // Phase 6C: the Catacombs have no static checkpoints or exit portals (procedural rooms): a scripted entrance checkpoint and an
        // extraction portal near the start (492, 761, 120). The level set has no exit portal template, so the portal comes from the
        // templates of the main world (a null catalog). m_puzzles.start above started the run and its 30-minute timer.
        if (instance.checkpoints.empty()) {
            InstanceCheckpoint entrance;
            entrance.index = 0;
            entrance.center = instance.start;
            entrance.radius = 30.0F;
            entrance.point.id = "Checkpoint_Catacombs_Entrance";
            entrance.point.name = "Catacombs Entrance";
            entrance.point.position = instance.start;
            entrance.point.unique = 1;
            instance.checkpoints.push_back(std::move(entrance));
            ++m_counts.checkpointsMade;
        }
        // The exit portal template of the level set (phase6c_catacombs_bosses.py adds the portal stone), else the main world templates
        // (a null catalog).
        const gamedata::InteractionData* ownCatalog = files.own;
        const bool ownPortal = ownCatalog != nullptr && std::any_of(ownCatalog->templates().begin(), ownCatalog->templates().end(),
                                                                   [](const gamedata::InteractionTemplate& t) {
                                                                       return t.kind == gamedata::InteractionKind::dungeonExit;
                                                                   });
        const gamedata::InteractionData* portalCatalog = ownPortal ? ownCatalog : m_world.interactions().data();
        const gamedata::InteractionData* portalOwn = ownPortal ? ownCatalog : nullptr;
        bool hasPortal = false;
        if (portals == 0 && portalCatalog != nullptr) {
            for (std::uint32_t ti = 0; ti < portalCatalog->templates().size(); ++ti) {
                if (portalCatalog->templates()[ti].kind == gamedata::InteractionKind::dungeonExit) {
                    const state::WorldPosition portalPos{instance.start.x - 5.0F, instance.start.y, instance.start.z};
                    const Interactions::SpawnedContainer made = m_world.interactions().spawn_container(
                        ti, portalPos, 0.0F, "catacombs_extraction/instance/" + std::to_string(instance.id), instance.space, portalOwn);
                    if (made.entity != nullptr) {
                        instance.objects.push_back(made.entity->id);
                        ++portals;
                        hasPortal = true;
                    }
                    break;
                }
            }
        }
        instance.content = true;
        log::write("instances: Catacombs instance %llu (%s): %zu boss encounter(s), %zu checkpoint(s), extraction portal %s, run %s",
                   static_cast<unsigned long long>(instance.id), instance.map.c_str(), instance.bossEncounters.size(),
                   instance.checkpoints.size(), hasPortal ? "spawned" : "not spawned",
                   instance.puzzles.catacombs.active ? "started" : "not started");
    }
    instance.content = instance.content || checkpoints > 0 || !instance.bossEncounters.empty()
                       || (level != nullptr && level->creature_part().loaded && !level->creatures().spawn_points().empty());
    // Stage QG9d: the quest objects of the mode root (the heartgems of QuestCaerDun): an object of the mode with a template of the kind
    // gathering, a row of the gathering data (gathering-data.json, member encounterObjects), and a game event that a task of the mode names
    // [data; agent: the mode script that makes them is not in the client]. The instance makes each one while a member has its task active
    // (look_quest_objects). The encounters of the mode wait: the tasks of the quest objects come before the tasks of the encounter (Caer
    // Dun: PlaceHeartgem, SmashHeartgem, then the kill of Umberto and the final seal).
    const gamedata::GatheringData* gathering = m_world.gathering().data();
    const gamedata::QuestData* quests = m_world.quests().data();
    if (recipes != nullptr && catalog != nullptr && gathering != nullptr && quests != nullptr) {
        for (std::uint32_t index = 0; index < recipes->instance_objects().size(); ++index) {
            const gamedata::InstanceObject& object = recipes->instance_objects()[index];
            if (!same_text(object.mode, instance.mode) || !same_text(object.map, instance.map)) {
                continue;
            }
            const std::optional<std::uint32_t> templateIndex = catalog->instance_object(object.slice);
            const std::optional<gamedata::GatheringLink> link = gathering->encounter_object(object.slice);
            if (!templateIndex || catalog->templates()[*templateIndex].kind != gamedata::InteractionKind::gathering || !link
                || link->row >= gathering->rows().size() || gathering->rows()[link->row].event.empty()) {
                continue;
            }
            const std::string event = gamedata::lower_text(gathering->rows()[link->row].event);
            const bool named = std::any_of(quests->tasks().begin(), quests->tasks().end(), [&](const gamedata::QuestTask& task) {
                return same_text(task.gameMode, instance.mode) && std::find(task.targets.begin(), task.targets.end(), event) != task.targets.end();
            });
            if (named) {
                instance.questObjects.push_back(InstanceQuestObject{index, "e:" + event, 0, false});
            }
        }
    }
    if (!instance.questObjects.empty() && encounters > 0) {
        instance.held = true;
        m_world.encounters().hold_space(instance.space, true);
    }
    instance.content = instance.content || !instance.questObjects.empty();
    log::write("world: the content of instance %llu (%s): %zu encounter(s), %zu exit portal(s), %zu quest object(s) of the mode root%s, %zu "
               "checkpoint(s)%s",
               static_cast<unsigned long long>(instance.id), instance.map.c_str(), encounters, portals, instance.questObjects.size(),
               instance.held ? " (the encounters wait for them)" : "", checkpoints,
               instance.content ? "" : "; no content: the instance ends when its last member goes");
}

void Instances::look_quest_objects(Instance& instance) {
    const ModeRootFiles files = mode_root_files(instance.space);
    const gamedata::EncounterData* recipes = files.recipes;
    const gamedata::InteractionData* catalog = files.catalog;
    if (recipes == nullptr || catalog == nullptr) {
        return;
    }
    // The members in the space of the instance (a member that left has no entity there).
    std::vector<const Entity*> present;
    for (const auto& [characterId, member] : instance.members) {
        const Entity* character = m_world.find_character(characterId);
        if (character != nullptr && character->space == instance.space) {
            present.push_back(character);
        }
    }
    bool waiting = false;
    for (InstanceQuestObject& quest : instance.questObjects) {
        const auto wanted_now = [&] {
            return std::any_of(present.begin(), present.end(), [&](const Entity* character) {
                return m_world.quests().mode_task_active(*character, instance.mode, {quest.key});
            });
        };
        if (quest.gathered) {
            if (quest.entity != 0) {
                (void)m_world.interactions().remove_object(quest.entity);
                instance.objects.erase(std::remove(instance.objects.begin(), instance.objects.end(), quest.entity), instance.objects.end());
                quest.entity = 0;
                continue;
            }
            // Code review of stage QG9d, finding QG9DR-R3: the gather ended the use of the object, not its task. When its object is gone
            // and a member has its task active again (a reset of the quest), the object comes again [agent: the gather of the object
            // completes its one task; the mode script that makes it is not in the client].
            if (!wanted_now()) {
                continue;
            }
            quest.gathered = false;
            ++m_counts.questObjectsAgain;
        }
        waiting = true;
        if (quest.entity != 0 || quest.object >= recipes->instance_objects().size()) {
            continue;
        }
        const bool wanted = wanted_now();
        const gamedata::InstanceObject& object = recipes->instance_objects()[quest.object];
        const std::optional<std::uint32_t> templateIndex = catalog->instance_object(object.slice);
        if (!wanted || !templateIndex) {
            continue;
        }
        const Interactions::SpawnedContainer made = m_world.interactions().spawn_container(
            *templateIndex, object.position, object.yaw, object.key + "/instance/" + std::to_string(instance.id), instance.space, files.own);
        if (made.entity == nullptr) {
            continue;
        }
        quest.entity = made.entity->id;
        instance.objects.push_back(made.entity->id);
        m_world.gathering().encounter_object_made(*made.entity, object.slice);
        ++m_counts.questObjectsMade;
        log::write("world: instance %llu (%s) makes its quest object %s (%s) at %.2f %.2f %.2f: a member has the task of its event",
                   static_cast<unsigned long long>(instance.id), instance.map.c_str(), object.spawner.c_str(), quest.key.c_str(),
                   static_cast<double>(object.position.x), static_cast<double>(object.position.y), static_cast<double>(object.position.z));
    }
    if (!instance.held) {
        return;
    }
    const bool later = std::any_of(present.begin(), present.end(), [&](const Entity* character) {
        return m_world.encounters().mode_recipe_task(*character, instance.space);
    });
    if (!waiting || later) {
        instance.held = false;
        m_world.encounters().hold_space(instance.space, false);
        log::write("world: the encounters of instance %llu (%s) start now: %s", static_cast<unsigned long long>(instance.id),
                   instance.map.c_str(), waiting ? "a member has an active task of a recipe of the mode" : "each quest object is gathered");
    }
}

const std::string* Instances::quest_object(EntityId object) const {
    const Entity* entity = object != 0 ? m_world.find(object) : nullptr;
    const Instance* instance = entity != nullptr ? instance_of_space(entity->space) : nullptr;
    const gamedata::EncounterData* recipes = instance != nullptr ? mode_root_files(instance->space).recipes : nullptr;
    if (instance == nullptr || recipes == nullptr) {
        return nullptr;
    }
    for (const InstanceQuestObject& quest : instance->questObjects) {
        if (quest.entity == object && !quest.gathered && quest.object < recipes->instance_objects().size()) {
            return &recipes->instance_objects()[quest.object].slice;
        }
    }
    return nullptr;
}

void Instances::quest_object_gathered(EntityId object) {
    const Entity* entity = m_world.find(object);
    const auto found = entity != nullptr ? m_bySpace.find(entity->space) : m_bySpace.end();
    if (found == m_bySpace.end()) {
        return;
    }
    Instance& instance = m_instances.at(found->second);
    for (InstanceQuestObject& quest : instance.questObjects) {
        if (quest.entity == object && !quest.gathered) {
            quest.gathered = true;
            ++m_counts.questObjectsGathered;
        }
    }
}

void Instances::member_gone(Instance& instance, const std::string& characterId, const char* cause) {
    instance.former.insert(characterId);
    if (!instance.members.empty()) {
        return;
    }
    if (instance.content) {
        const gamedata::GameMap* map = data() != nullptr ? data()->find(instance.map) : nullptr;
        const std::uint32_t timeout = map != nullptr ? map->timeoutSeconds : 0;
        if (timeout > 0) {
            // Stage QG9a [data: TimerThresholdDefault of the mode; agent: the content stays for that time]: the empty instance waits.
            instance.emptyUntil = m_world.clock().now() + std::chrono::seconds(timeout);
            log::write("world: instance %llu (%s) is empty: it ends in %u s (TimerThresholdDefault of the mode) unless a former member enters "
                       "again",
                       static_cast<unsigned long long>(instance.id), instance.map.c_str(), static_cast<unsigned>(timeout));
            return;
        }
    }
    end_instance(instance.id, cause);
}

void Instances::recover() {
    // Code review of stage DG1, finding DG1R-R5: a departure whose exit rows the database refused tries again (here: each tick and each
    // world entry), before the character can play in the main world again.
    for (auto pending = m_pendingExits.begin(); pending != m_pendingExits.end();) {
        if (write_exit(pending->second)) {
            log::write("world: the exit rows of character %s (a departure from an instance) are written now", pending->first.c_str());
            pending = m_pendingExits.erase(pending);
        } else {
            ++pending;
        }
    }
    if (m_recovered) {
        return;
    }
    const std::vector<state::InstanceMemberRow> rows = m_store.list_instance_members();
    if (rows.empty()) {
        m_recovered = true;
        return;
    }
    // One transaction: each character of a row at its return place, and no row. With no commit each row stays, and the next start tries
    // again; the position row of each character has its return place since the entry.
    state::Store::Batch batch(m_store);
    bool ok = batch.open();
    for (const state::InstanceMemberRow& row : rows) {
        // A row of a character that the store does not have (it was deleted) has no position row: its member row goes alone.
        ok = ok && (!m_store.find_character(row.characterId) || m_store.set_character_position(row.characterId, row.returnPlace))
             && m_store.delete_instance_member(row.characterId);
    }
    if (!ok || !batch.commit()) {
        // Code review of stage DG1, finding DG1R-R5: the recovery is not complete: the next tick (or world entry) tries again. Code review
        // of stage QG9a, finding QG9AR-R1: the characters of the rows do not enter the world until then (World::enter, exit_pending).
        m_unrecovered.clear();
        for (const state::InstanceMemberRow& row : rows) {
            m_unrecovered.insert(row.characterId);
        }
        log::write("world: the member rows of the instances of an earlier start (%zu) were not removed: the database did not accept the "
                   "change (the next tick tries again)",
                   rows.size());
        return;
    }
    m_recovered = true;
    m_unrecovered.clear();
    for (const state::InstanceMemberRow& row : rows) {
        ++m_counts.recovered;
        log::write("world: instance %llu (%s) of an earlier start ended with the backend stop: character %s is at its return place %.2f %.2f "
                   "%.2f",
                   static_cast<unsigned long long>(row.instanceId), row.map.c_str(), row.characterId.c_str(),
                   static_cast<double>(row.returnPlace.x), static_cast<double>(row.returnPlace.y), static_cast<double>(row.returnPlace.z));
    }
}

InstanceResult Instances::enter(const std::string& characterId, const std::string& mapId, std::uint64_t join,
                                const std::function<void()>& committed, std::uint32_t difficulty) {
    InstanceResult result;
    const auto refuse = [&](InstanceError error) {
        ++m_counts.refused;
        result.error = error;
        log::write("world: no instance entry of character %s (map %s%s): %s", characterId.c_str(), mapId.c_str(),
                   join != 0 ? (", instance " + std::to_string(join)).c_str() : "", instance_error_text(error));
        return result;
    };
    recover();
    Entity* character = m_world.find_character(characterId);
    if (character == nullptr) {
        return refuse(InstanceError::notInWorld);
    }
    if (character->space != kMainSpace || m_byCharacter.contains(characterId)) {
        return refuse(InstanceError::inInstance);
    }
    const gamedata::GameModes* modes = data();
    if (modes == nullptr) {
        return refuse(InstanceError::noData);
    }
    const gamedata::GameMap* map = modes->find(mapId);
    if (map == nullptr) {
        return refuse(InstanceError::unknownMap);
    }
    const Instance* joined = nullptr;
    if (join != 0) {
        joined = find(join);
        if (joined == nullptr) {
            return refuse(InstanceError::unknownInstance);
        }
        if (joined->map != map->id) {
            return refuse(InstanceError::wrongMap);
        }
        if (joined->members.size() >= joined->capacity) {
            return refuse(InstanceError::full);
        }
    }
    // Code review of stage DG1, finding DG1R-R4: the return place must be a place of a travel (the move of the exit needs it): checked before
    // any row.
    if (!travel_position(character->position)) {
        return refuse(InstanceError::badReturnPlace);
    }
    // The return place: the place of the character now, in the main world.
    InstanceMember member;
    member.characterId = characterId;
    member.returnPlace = character->position;
    member.entered = m_world.clock().now();
    const std::uint64_t id = joined != nullptr ? joined->id : m_nextInstance;
    // One transaction (rule MP-7): the position row gets the return place, and the member row. With no commit nothing changes.
    {
        state::Store::Batch batch(m_store);
        state::InstanceMemberRow row;
        row.characterId = characterId;
        row.instanceId = id;
        row.map = map->id;
        row.returnPlace = member.returnPlace;
        row.enteredNs = m_world.clock().wall_time_ns(member.entered);
        if (!batch.open() || !m_store.set_character_position(characterId, member.returnPlace) || !m_store.write_instance_member(row)
            || !batch.commit()) {
            return refuse(InstanceError::storage);
        }
    }
    // Code review of stage QG9a, finding QG9AR-R6: the rows are in the store: the caller sends its result now (3094 Success of the entrance),
    // before the level change of the move.
    if (committed) {
        committed();
    }
    Instance* instance = nullptr;
    bool made = false;
    if (joined != nullptr) {
        instance = &m_instances.at(joined->id);
        // Stage QG9a: a join of an empty instance stops its timer.
        instance->emptyUntil.reset();
        instance->former.erase(characterId);
    } else {
        made = true;
        ++m_nextInstance;
        Instance made;
        made.id = id;
        made.space = m_nextSpace++;
        made.map = map->id;
        made.mode = map->mode;
        made.level = SpaceLevel{map->level, map->terrain};
        made.start = map->starts.front().position;
        made.heading = map->starts.front().heading;
        made.capacity = map->teamCapacity == 0 ? 1 : map->teamCapacity;
        made.started = member.entered;
        // Phase 6D: a new instance keeps the difficulty of its entry (a join again keeps the difficulty of the instance).
        made.difficulty = difficulty <= 3 ? difficulty : 0;
        const ActorId modeActor = m_world.reserve_actor();
        made.modeActor = modeActor.bytes;
        made.modeEntity = entity_group_id(modeActor);
        instance = &m_instances.emplace(id, std::move(made)).first->second;
        m_bySpace[instance->space] = id;
        ++m_counts.made;
        log::write("world: instance %llu of map %s (mode %s, level %s) made: space %u, start %.2f %.2f %.2f, %u member place(s)",
                   static_cast<unsigned long long>(id), instance->map.c_str(), instance->mode.c_str(), instance->level.level.c_str(),
                   instance->space, static_cast<double>(instance->start.x), static_cast<double>(instance->start.y),
                   static_cast<double>(instance->start.z), instance->capacity);
        // Stage DG2: a space of an own level gets the content of the data set of its level (the first space reads the set), before the
        // move: the character comes to the floors of its level.
        m_world.levels().space_started(instance->space, instance->level.level);
    }
    instance->members[characterId] = member;
    m_byCharacter[characterId] = id;
    ++m_counts.entries;
    {
        const std::string mark = log::session_mark(character->owner, characterId);
        const log::Context context(mark);
        log::write("world: character %s enters instance %llu (%s): return place %.2f %.2f %.2f, %zu member(s)", characterId.c_str(),
                   static_cast<unsigned long long>(id), instance->map.c_str(), static_cast<double>(member.returnPlace.x),
                   static_cast<double>(member.returnPlace.y), static_cast<double>(member.returnPlace.z), instance->members.size());
    }
    result.instance = *instance;
    result.place = instance->start;
    const SpaceMoveError moved = m_world.move_to_space(characterId, instance->space, instance->start);
    if (moved != SpaceMoveError::none) {
        // Not possible after the checks above (the space is there, the start is a place of the data). The rows have the return place: the
        // exit puts the character back.
        log::write("world: the move of character %s into instance %llu failed (%d)", characterId.c_str(), static_cast<unsigned long long>(id),
                   static_cast<int>(moved));
    }
    // Stage QG9a: the content of the mode of a new instance (its encounters, its exit portal), after the move: the participants are in
    // the space. Then the membership of the character (TaskGameMode).
    if (made) {
        start_content(m_instances.at(id));
    }
    membership_changed(characterId);
    return result;
}

bool Instances::write_exit(const InstanceMember& member) {
    state::Store::Batch batch(m_store);
    return batch.open() && m_store.set_character_position(member.characterId, member.returnPlace)
           && m_store.delete_instance_member(member.characterId) && batch.commit();
}

InstanceResult Instances::leave(const std::string& characterId, InstanceLeave cause) {
    InstanceResult result;
    recover();
    const Entity* character = m_world.find_character(characterId);
    if (character == nullptr) {
        ++m_counts.refused;
        result.error = InstanceError::notInWorld;
        return result;
    }
    const auto owned = m_byCharacter.find(characterId);
    if (owned == m_byCharacter.end()) {
        ++m_counts.refused;
        result.error = InstanceError::notInInstance;
        return result;
    }
    Instance& instance = m_instances.at(owned->second);
    // Phase 6C: the extraction portal of a Catacombs run banks the Splintered Souls and pays the run rewards before the member leaves.
    if (cause == InstanceLeave::exitPortal && instance.puzzles.expedition == "catacombs" && !instance.puzzles.catacombs.ended) {
        (void)m_puzzles.catacombs_extract(instance, false);
    }
    const InstanceMember member = instance.members.at(characterId);
    // Code review of stage DG1, finding DG1R-R4: the move of the exit must be possible before its rows and the end of the membership (a
    // return place of a row of an earlier backend can be outside the travel limits).
    if (!travel_position(member.returnPlace) || !m_world.has_space(kMainSpace)) {
        ++m_counts.refused;
        result.error = InstanceError::badReturnPlace;
        log::write("world: no instance exit of character %s: %s", characterId.c_str(), instance_error_text(result.error));
        return result;
    }
    // One transaction (rule MP-7): the position row gets the return place, and the member row goes. With no commit nothing changes.
    if (!write_exit(member)) {
        ++m_counts.refused;
        result.error = InstanceError::storage;
        log::write("world: no instance exit of character %s: %s", characterId.c_str(), instance_error_text(result.error));
        return result;
    }
    const std::uint64_t id = instance.id;
    instance.members.erase(characterId);
    m_byCharacter.erase(owned);
    ++m_counts.exits;
    m_counts.portalLeaves += cause == InstanceLeave::exitPortal ? 1 : 0;
    m_counts.requestLeaves += cause == InstanceLeave::request ? 1 : 0;
    result.instance = instance;
    result.place = member.returnPlace;
    {
        const std::string mark = log::session_mark(character->owner, characterId);
        const log::Context context(mark);
        log::write("world: character %s leaves instance %llu (%s) by %s to its return place %.2f %.2f %.2f, %zu member(s) stay",
                   characterId.c_str(), static_cast<unsigned long long>(id), instance.map.c_str(), instance_leave_text(cause),
                   static_cast<double>(member.returnPlace.x), static_cast<double>(member.returnPlace.y),
                   static_cast<double>(member.returnPlace.z), instance.members.size());
    }
    if (instance.pvpMatch.kind != PvpModeKind::none) {
        for (std::string& carrier : instance.pvpMatch.flagCarriers) {
            if (carrier == characterId) {
                carrier.clear();
            }
        }
        if (Entity* mutableChar = m_world.find_character(characterId)) {
            restore_pvp_member_state(*mutableChar, member);
        }
    }
    const SpaceMoveError moved = m_world.move_to_space(characterId, kMainSpace, member.returnPlace);
    if (moved != SpaceMoveError::none) {
        log::write("world: the move of character %s back to the main world failed (%d)", characterId.c_str(), static_cast<int>(moved));
    }
    member_gone(instance, characterId, "its last member left");
    membership_changed(characterId);
    if (const auto still = m_instances.find(id); still != m_instances.end()) {
        on_pvp_member_departed(still->second, characterId, member.pvpTeam);
    }
    result.ended = !m_instances.contains(id);
    return result;
}

void Instances::character_left(const Entity& character) {
    (void)leave_pvp_queue(character.characterId);
    const auto owned = m_byCharacter.find(character.characterId);
    if (owned == m_byCharacter.end()) {
        return;
    }
    Instance& instance = m_instances.at(owned->second);
    InstanceMember member = instance.members.at(character.characterId);
    // Stage C2: an unfinished FTUE prologue character keeps its in-prologue position on disconnect so reconnect resumes inside ftue_v2.
    if (instance.ftue && !character.ftueCompleted && is_ftue_position(character.position)) {
        member.returnPlace = character.position;
    }
    // Decision D9: the next world entry of the character is at its return place. A transaction that the database did not accept keeps the
    // member row: the recovery of the next start removes it (the position row has the return place since the entry).
    const bool written = write_exit(member);
    if (!written) {
        // Code review of stage DG1, finding DG1R-R5: the exit rows try again (recover) until the database takes them.
        m_pendingExits[character.characterId] = member;
    }
    const std::uint64_t id = instance.id;
    instance.members.erase(character.characterId);
    m_byCharacter.erase(owned);
    ++m_counts.departures;
    log::write("world: character %s left the world in instance %llu (%s): its next world entry is at its return place %.2f %.2f %.2f%s",
               character.characterId.c_str(), static_cast<unsigned long long>(id), instance.map.c_str(),
               static_cast<double>(member.returnPlace.x), static_cast<double>(member.returnPlace.y), static_cast<double>(member.returnPlace.z),
               written ? "" : " (the rows were not written: the next tick and the next world entry try again)");
    if (instance.pvpMatch.kind != PvpModeKind::none) {
        for (std::string& carrier : instance.pvpMatch.flagCarriers) {
            if (carrier == character.characterId) {
                carrier.clear();
            }
        }
    }
    member_gone(instance, character.characterId, "its last member left the world");
    if (const auto still = m_instances.find(id); still != m_instances.end()) {
        on_pvp_member_departed(still->second, character.characterId, member.pvpTeam);
    }
}

void Instances::end_instance(std::uint64_t id, const char* cause) {
    const auto found = m_instances.find(id);
    if (found == m_instances.end()) {
        return;
    }
    // An entity of its space that is not a member and not content is a probe of a command or a spell (each member left, and the spells
    // and projectiles of a member end with its move). The space goes with the instance: a later instance gets a new one.
    const SpaceId space = found->second.space;
    // Stage QG9a: the content goes first, by its own systems (the encounters of the space and the objects of the instance).
    m_world.encounters().hold_space(space, false);
    m_world.encounters().end_space(space);
    for (const EntityId object : found->second.objects) {
        (void)m_world.interactions().remove_object(object);
    }
    clear_arena_bots(found->second);
    const std::size_t removed = m_world.clear_space(space);
    // Stage DG3: the objects of the level set of the space go (their states are of this space).
    m_world.interactions().space_ended(space);
    // Stage DG2: the spawn points of the space go; the data of its level stays for a later instance.
    m_world.levels().space_ended(space);
    log::write("world: instance %llu (%s) ended: %s; space %u is free (%zu other entit%s removed)", static_cast<unsigned long long>(id),
               found->second.map.c_str(), cause, space, removed, removed == 1 ? "y" : "ies");
    m_bySpace.erase(space);
    m_instances.erase(found);
    ++m_counts.ended;
}


void Instances::creature_died(const Entity& creature) {
    if (creature.kind != EntityKind::creature || creature.space == kMainSpace || creature.creature.kind == nullptr) {
        return;
    }
    const auto bySpaceIt = m_bySpace.find(creature.space);
    if (bySpaceIt == m_bySpace.end()) {
        return;
    }
    const auto instIt = m_instances.find(bySpaceIt->second);
    if (instIt == m_instances.end()) {
        return;
    }
    Instance& instance = instIt->second;
    // Phase 21I: solo 3v3 Arena bot opponent defeated -> Team 1 wins the round.
    if (instance.pvpMatch.active && !instance.pvpMatch.finished && instance.pvpMatch.hasBots) {
        PvpMatchState& pm = instance.pvpMatch;
        if (std::find(pm.botEntities.begin(), pm.botEntities.end(), creature.id) != pm.botEntities.end()) {
            bool anyBotAlive = false;
            for (const EntityId botId : pm.botEntities) {
                if (botId == creature.id) {
                    continue;
                }
                const Entity* bot = m_world.creatures().find(botId);
                if (bot != nullptr && !bot->life.dead) {
                    anyBotAlive = true;
                    break;
                }
            }
            if (!anyBotAlive && pm.pendingRoundWinner == 0U) {
                ++pm.kills[0];
                ++pm.scores[0];
                pm.pendingRoundWinner = 1U;
                pm.nextRoundAt = m_world.clock().now() + std::chrono::seconds(2);
                log::write("world: Arena3v3 instance %llu bot defeated: Team 1 wins round %u (score %u-%u)",
                           static_cast<unsigned long long>(instance.id), pm.round, pm.scores[0], pm.scores[1]);
            }
            return;
        }
    }
    if (instance.bossEncounters.empty()) {
        m_world.mutators().creature_died(instance, false);
        return;
    }
    const gamedata::CreatureKind& kind = *creature.creature.kind;
    const gamedata::LevelBossEncounter* matched = nullptr;
    for (const gamedata::LevelBossEncounter& boss : instance.bossEncounters) {
        if (boss.vitalsId == kind.id || (boss.vitalsCrc != 0 && boss.vitalsCrc == kind.vitalsId)) {
            matched = &boss;
            break;
        }
    }
    if (matched == nullptr) {
        m_world.mutators().creature_died(instance, false);
        return;
    }
    if (instance.defeatedBosses.count(matched->id) > 0) {
        return;
    }
    m_world.mutators().creature_died(instance, true);
    // Phase 6A: a boss of an expedition with puzzle steps is credited only after its steps and its earlier bosses are done.
    if (!m_puzzles.boss_died(instance, matched->id)) {
        return;
    }
    credit_boss(instance, *matched);
    // Phase 6C: a Catacombs boss kill adds Splintered Souls and advances the depth; the final boss or a full clear completes the run and
    // banks its rewards.
    if (instance.puzzles.expedition == "catacombs") {
        m_puzzles.catacombs_boss_killed(instance);
        if (instance.expeditionCompleted && !instance.puzzles.catacombs.ended) {
            (void)m_puzzles.catacombs_extract(instance, false);
        }
    }
    for (const std::string& bossId : m_puzzles.take_ready_bosses(instance)) {
        for (const gamedata::LevelBossEncounter& boss : instance.bossEncounters) {
            if (boss.id == bossId && instance.defeatedBosses.count(boss.id) == 0) {
                credit_boss(instance, boss);
            }
        }
    }
}

void Instances::credit_boss(Instance& instance, const gamedata::LevelBossEncounter& boss) {
    const gamedata::LevelBossEncounter* matched = &boss;
    instance.defeatedBosses.insert(matched->id);
    const SoloTuning& tuning = m_world.solo_tuning();
    const std::uint64_t scaledCoin = scale_solo_amount(matched->coinRewardCents, tuning.coinMultiplier, kWalletLimit);

    for (const auto& [characterId, member] : instance.members) {
        if (Entity* player = m_world.find_character(characterId)) {
            if (scaledCoin > 0) {
                const std::uint64_t nextCoin = std::min<std::uint64_t>(kWalletLimit, player->wallet.coin + scaledCoin);
                (void)m_world.inventory().set_coin(characterId, nextCoin);
            }
            if (matched->xpReward > 0) {
                // Progress::add_experience applies the SoloTuning character XP multiplier.
                (void)m_world.progress().add_experience(characterId, matched->xpReward, true);
            }
        }
    }

    log::write("instances: expedition boss defeated: %s (%s) in instance %llu (%s) [%zu/%zu bosses]",
               matched->name.c_str(), matched->role.c_str(),
               static_cast<unsigned long long>(instance.id), instance.map.c_str(),
               instance.defeatedBosses.size(), instance.bossEncounters.size());

    const bool allDefeated = instance.defeatedBosses.size() >= instance.bossEncounters.size();
    const bool enneadDuo = same_text(instance.map, "DungeonBrimstoneSands00");
    if (allDefeated || (!enneadDuo && matched->role == "final_boss")) {
        instance.expeditionCompleted = true;
        instance.succeeded = true;
        log::write("instances: expedition completed: %s (instance %llu, %zu/%zu bosses defeated)",
                   instance.map.c_str(), static_cast<unsigned long long>(instance.id),
                   instance.defeatedBosses.size(), instance.bossEncounters.size());
        // Phase 6D: the score, the medal, and the rewards of a mutated run.
        m_world.mutators().complete(instance);
        // Phase 21Q: TaskCompleteDungeon looks again for the members of the completed expedition.
        for (const auto& [memberId, member] : instance.members) {
            if (Entity* character = m_world.find_character(memberId); character != nullptr) {
                m_world.quests().mode_changed(*character);
            }
        }
    }
}

void Instances::player_died(const Entity& character) {
    const auto found = m_byCharacter.find(character.characterId);
    if (found == m_byCharacter.end() || character.space == kMainSpace) {
        return;
    }
    Instance& instance = m_instances.at(found->second);
    m_world.mutators().player_died(instance);
    // Phase 21I: player defeated by Arena bot opponent -> Team 2 wins the round.
    PvpMatchState& pm = instance.pvpMatch;
    if (pm.active && !pm.finished && pm.kind == PvpModeKind::arena3v3 && pm.hasBots && pm.pendingRoundWinner == 0U) {
        bool team1Alive = false;
        for (const auto& [cid, member] : instance.members) {
            if (member.pvpTeam != 1U) {
                continue;
            }
            const Entity* e = m_world.find_character(cid);
            if (e != nullptr && e->space == instance.space && !e->life.dead) {
                team1Alive = true;
                break;
            }
        }
        if (!team1Alive) {
            ++pm.kills[1];
            ++pm.scores[1];
            pm.pendingRoundWinner = 2U;
            pm.nextRoundAt = m_world.clock().now() + std::chrono::seconds(2);
            log::write("world: Arena3v3 instance %llu Team 1 defeated by bot: Team 2 wins round %u (score %u-%u)",
                       static_cast<unsigned long long>(instance.id), pm.round, pm.scores[0], pm.scores[1]);
        }
    }
}

bool Instances::expedition_space(SpaceId space) const {
    const auto found = m_bySpace.find(space);
    if (found == m_bySpace.end()) {
        return false;
    }
    const std::string& mode = m_instances.at(found->second).mode;
    return mode.size() >= 7 && same_text(std::string_view(mode).substr(0, 7), "Dungeon");
}

std::uint32_t Instances::difficulty_of_space(SpaceId space) const {
    const auto found = m_bySpace.find(space);
    return found == m_bySpace.end() ? 0U : m_instances.at(found->second).difficulty;
}

PuzzleActionResult Instances::puzzle_action(const std::string& characterId, std::string_view action) {
    const auto found = m_byCharacter.find(characterId);
    if (found == m_byCharacter.end()) {
        PuzzleActionResult result;
        result.reason = "the character is not in an instance";
        return result;
    }
    return m_puzzles.action(m_instances.at(found->second), characterId, action);
}

const ExpeditionPuzzleState* Instances::puzzles_of(const std::string& characterId) const {
    const Instance* instance = instance_of(characterId);
    return instance != nullptr ? &instance->puzzles : nullptr;
}

void Instances::puzzle_observe_marl(const std::string& characterId, EntityId boss, float health, float healthMax) {
    const auto found = m_byCharacter.find(characterId);
    if (found != m_byCharacter.end()) {
        m_puzzles.observe_marl(m_instances.at(found->second), boss, health, healthMax, false);
    }
}


namespace {
constexpr const char* kFtueLevel = "ftue_v2";
constexpr const char* kFtueTerrain = "coatlicue/ftue_v2";
constexpr const char* kFtueMap = "ftue_v2";
}

bool Instances::in_ftue(const std::string& characterId) const {
    const Instance* instance = instance_of(characterId);
    return instance != nullptr && instance->ftue;
}

InstanceResult Instances::enter_ftue(const std::string& characterId) {
    InstanceResult result;
    recover();
    Entity* character = m_world.find_character(characterId);
    if (character == nullptr) {
        ++m_counts.refused;
        result.error = InstanceError::notInWorld;
        return result;
    }
    if (in_ftue(characterId) && character->space != kMainSpace) {
        result.instance = *instance_of(characterId);
        result.place = character->position;
        return result;
    }
    if (character->space != kMainSpace || m_byCharacter.contains(characterId)) {
        ++m_counts.refused;
        result.error = InstanceError::inInstance;
        return result;
    }
    const state::WorldPosition savedPos = character->position;
    const bool resumeFtuePos = is_ftue_position(savedPos);
    state::WorldPosition start = resumeFtuePos ? savedPos : state::WorldPosition{kFtueSpawnX, kFtueSpawnY, kFtueSpawnZ};
    InstanceMember member;
    member.characterId = characterId;
    member.returnPlace = state::WorldPosition{9622.62F, 2306.48F, 40.24F};
    member.entered = m_world.clock().now();
    const std::uint64_t id = m_nextInstance;
    {
        state::Store::Batch batch(m_store);
        state::InstanceMemberRow row;
        row.characterId = characterId;
        row.instanceId = id;
        row.map = kFtueMap;
        row.returnPlace = member.returnPlace;
        row.enteredNs = m_world.clock().wall_time_ns(member.entered);
        if (!batch.open() || !m_store.set_character_position(characterId, member.returnPlace) || !m_store.write_instance_member(row)
            || !batch.commit()) {
            ++m_counts.refused;
            result.error = InstanceError::storage;
            return result;
        }
    }
    ++m_nextInstance;
    Instance made;
    made.id = id;
    made.space = m_nextSpace++;
    made.map = kFtueMap;
    made.mode.clear();
    made.ftue = true;
    made.level = SpaceLevel{kFtueLevel, kFtueTerrain};
    made.start = start;
    made.capacity = 1;
    made.started = member.entered;
    Instance* instance = &m_instances.emplace(id, std::move(made)).first->second;
    m_bySpace[instance->space] = id;
    ++m_counts.made;
    m_world.levels().space_started(instance->space, instance->level.level);
    if (const gamedata::LevelData* data = m_world.levels().data_of(instance->space); data != nullptr) {
        if (!resumeFtuePos && data->has_player_spawn()) {
            const auto& spawn = data->player_spawn();
            instance->start = state::WorldPosition{spawn[0], spawn[1], spawn[2]};
        }
        if (!data->boss_encounters().empty()) {
            instance->bossEncounters = data->boss_encounters();
        }
    }
    instance->members[characterId] = member;
    m_byCharacter[characterId] = id;
    ++m_counts.entries;
    result.instance = *instance;
    result.place = instance->start;
    const SpaceMoveError moved = m_world.move_to_space(characterId, instance->space, instance->start);
    if (moved != SpaceMoveError::none) {
        log::write("world: the move of character %s into the ftue_v2 instance %llu failed (%d)", characterId.c_str(),
                   static_cast<unsigned long long>(id), static_cast<int>(moved));
    }
    membership_changed(characterId);
    log::write("world: character %s enters the synthetic ftue_v2 instance %llu at %.2f %.2f %.2f",
               characterId.c_str(), static_cast<unsigned long long>(id), static_cast<double>(instance->start.x),
               static_cast<double>(instance->start.y), static_cast<double>(instance->start.z));
    return result;
}

InstanceResult Instances::complete_ftue(const std::string& characterId) {
    InstanceResult result;
    const state::WorldPosition beach{9622.62F, 2306.48F, 40.24F};
    if (!m_store.set_ftue_completed(characterId, true)) {
        ++m_counts.refused;
        result.error = InstanceError::storage;
        return result;
    }
    Entity* character = m_world.find_character(characterId);
    if (character != nullptr) {
        character->ftueCompleted = true;
    }
    if (character != nullptr && in_ftue(characterId)) {
        const auto owned = m_byCharacter.find(characterId);
        Instance& instance = m_instances.at(owned->second);
        instance.members.at(characterId).returnPlace = beach;
        result = leave(characterId, InstanceLeave::command);
    } else if (character != nullptr && character->space != kMainSpace) {
        (void)m_world.move_to_space(characterId, kMainSpace, beach);
        result.place = beach;
    } else {
        (void)m_store.set_character_position(characterId, beach);
        if (character != nullptr) {
            (void)m_world.set_position(character->id, beach, false);
        }
        result.place = beach;
    }
    character = m_world.find_character(characterId);
    if (character != nullptr && character->space == kMainSpace) {
        const auto beachNow = character->position;
        if (std::fabs(beachNow.x - beach.x) > 0.05F || std::fabs(beachNow.y - beach.y) > 0.05F) {
            (void)m_world.set_position(character->id, beach, false);
        }
        result.place = beach;
        if (character->quests.loaded) {
            (void)m_world.quests().grant(*character, "06_getoffbeach", "territory", 6);
        }
    } else if (character == nullptr) {
        state::QuestGrantRow grant;
        grant.source = "territory";
        grant.key = "6";
        grant.objective = "06_getoffbeach";
        grant.state = "pending";
        (void)m_store.write_quest_grant(characterId, grant);
    }
    log::write("world: character %s completed the FTUE and returns to the Windsward beach", characterId.c_str());
    return result;
}

bool Instances::is_ftue_position(const state::WorldPosition& position) {
    return std::isfinite(position.x) && std::isfinite(position.y) && std::isfinite(position.z)
           && position.x >= 100.0F && position.x <= 1100.0F && position.y >= 100.0F && position.y <= 1100.0F;
}

namespace {
constexpr std::array<const char*, 7> kFtueWeaponPickups{
    "01_SoleSurvivor2_Tutorial_TakeLongsword", "01_SoleSurvivor2_Tutorial_TakeGreatAxe", "01_SoleSurvivor2_Tutorial_TakeBow",
    "01_SoleSurvivor2_Tutorial_TakeRapier",    "01_SoleSurvivor2_Tutorial_TakeFireStaff", "01_SoleSurvivor2_Tutorial_TakeVoidGauntlet",
    "01_SoleSurvivor2_Tutorial_TakeGreatSword"};
constexpr float kFtueLootRadius = 10.0F;

bool near_place(const state::WorldPosition& at, float x, float y, float z) {
    const float dx = at.x - x;
    const float dy = at.y - y;
    const float dz = at.z - z;
    return dx * dx + dy * dy <= kFtueLootRadius * kFtueLootRadius && std::fabs(dz) <= 6.0F;
}

bool task_is_active(const Quests& quests, const Entity& character, const std::string& task) {
    const auto state = quests.task_state(character, "01_SoleSurvivor2", task);
    return state && *state == quest_state::kActive;
}
} // namespace

void Instances::look_ftue_loot(Instance& instance) {
    if (!instance.ftue) {
        return;
    }
    const std::vector<std::string> pickups(kFtueWeaponPickups.begin(), kFtueWeaponPickups.end());
    for (const auto& [characterId, member] : instance.members) {
        (void)member;
        Entity* character = m_world.find_character(characterId);
        if (character == nullptr || character->space != instance.space || character->positionEstimated) {
            continue;
        }
        Quests& quests = m_world.quests();
        bool pickupActive = false;
        for (const std::string& task : pickups) {
            if (task_is_active(quests, *character, task)) {
                pickupActive = true;
                break;
            }
        }
        if (pickupActive && (instance.ftueSatchelLooted || near_place(character->position, 720.6843F, 356.9841F, 19.9692F))) {
            if (!instance.ftueSatchelLooted) {
                const FtueLootResult satchel = loot_ftue_satchel(characterId);
                if (!satchel.ok) {
                    log::write("world: the FTUE Waterlogged Satchel of character %s was not given (%s)", characterId.c_str(),
                               satchel.error.c_str());
                    continue;
                }
            }
            character = m_world.find_character(characterId);
            if (character == nullptr) {
                continue;
            }
            const std::size_t done = m_world.quests().complete_active_tasks(*character, "01_SoleSurvivor2", pickups);
            if (done != 0) {
                log::write("world: character %s has the FTUE archetype weapons of the Waterlogged Satchel: %zu beach weapon pickup task(s) complete",
                           characterId.c_str(), done);
            }
        }
        character = m_world.find_character(characterId);
        if (character == nullptr || instance.ftueChestLooted) {
            continue;
        }
        if (task_is_active(m_world.quests(), *character, "01_SoleSurvivor2_Tutorial_TakeChestLoot")
            && near_place(character->position, 663.9484F, 414.0244F, 26.4870F)) {
            const FtueLootResult chest = loot_ftue_chest(characterId);
            if (!chest.ok) {
                log::write("world: the FTUE Ancient Chest of character %s was not given (%s)", characterId.c_str(), chest.error.c_str());
            }
        }
    }
}

Instances::FtueLootResult Instances::loot_ftue_satchel(const std::string& characterId) {
    FtueLootResult result;
    Entity* character = m_world.find_character(characterId);
    if (character == nullptr || !in_ftue(characterId)) {
        result.error = "character is not in ftue_v2";
        return result;
    }
    Instance& instance = m_instances.at(m_byCharacter.at(characterId));
    if (instance.ftueSatchelLooted) {
        result.error = "satchel already looted";
        return result;
    }
    const gamedata::LootTables* lootTables = m_world.options().lootTables;
    if (lootTables == nullptr || !lootTables->loaded()) {
        result.error = "loot tables not loaded";
        return result;
    }
    const auto tableIdx = lootTables->table_index("FTUE_ArchetypesLoot1");
    if (!tableIdx) {
        result.error = "FTUE_ArchetypesLoot1 missing";
        return result;
    }
    LootContext context;
    context.characterLevel = std::max<std::uint32_t>(1, character->progression.level);
    context.creatureLevel = 1;
    context.tags.push_back(character->archetype.empty() ? "Archetype_Soldier" : character->archetype);
    const std::vector<LootDrop> drops = m_world.rewards().roll_root(*tableIdx, context);
    std::vector<GrantItem> grantItems;
    grantItems.reserve(drops.size());
    for (const LootDrop& drop : drops) {
        if (!drop.itemId.empty() && drop.quantity > 0) {
            GrantItem gi;
            gi.itemId = drop.itemId;
            gi.quantity = drop.quantity;
            gi.gearScore = drop.gearScore;
            grantItems.push_back(std::move(gi));
            result.items.push_back(drop.itemId);
        }
    }
    if (!grantItems.empty()) {
        const ItemResult granted = m_world.inventory().grant(characterId, grantItems, 0, nullptr, false);
        if (!granted.ok()) {
            result.error = "failed to grant satchel items";
            result.items.clear();
            return result;
        }
        m_world.quests().items_touched(*character);
    }
    if (const gamedata::QuestData* qd = m_world.options().questData; qd != nullptr && qd->loaded()) {
        if (const auto bit = qd->achievement_index("MSQ_Tutorial_Loot")) {
            (void)m_world.ownership().unlock_achievement(*character, "MSQ_Tutorial_Loot", *bit);
        }
    }
    instance.ftueSatchelLooted = true;
    result.ok = true;
    log::write("world: character %s looted the FTUE Waterlogged Satchel (archetype %s, %zu item(s))",
               characterId.c_str(), context.tags.front().c_str(), result.items.size());
    return result;
}

Instances::FtueLootResult Instances::loot_ftue_chest(const std::string& characterId) {
    FtueLootResult result;
    Entity* character = m_world.find_character(characterId);
    if (character == nullptr || !in_ftue(characterId)) {
        result.error = "character is not in ftue_v2";
        return result;
    }
    Instance& instance = m_instances.at(m_byCharacter.at(characterId));
    if (instance.ftueChestLooted) {
        result.error = "ancient chest already looted";
        return result;
    }
    const gamedata::LootTables* lootTables = m_world.options().lootTables;
    if (lootTables == nullptr || !lootTables->loaded()) {
        result.error = "loot tables not loaded";
        return result;
    }
    const auto tableIdx = lootTables->table_index("LootSmallT1_FTUE_V2");
    if (!tableIdx) {
        result.error = "LootSmallT1_FTUE_V2 missing";
        return result;
    }
    LootContext context;
    context.characterLevel = std::max<std::uint32_t>(1, character->progression.level);
    context.creatureLevel = 1;
    const std::vector<LootDrop> drops = m_world.rewards().roll_root(*tableIdx, context);
    std::vector<GrantItem> grantItems;
    grantItems.reserve(drops.size());
    for (const LootDrop& drop : drops) {
        if (!drop.itemId.empty() && drop.quantity > 0) {
            GrantItem gi;
            gi.itemId = drop.itemId;
            gi.quantity = drop.quantity;
            gi.gearScore = drop.gearScore;
            grantItems.push_back(std::move(gi));
            result.items.push_back(drop.itemId);
        }
    }
    if (!grantItems.empty()) {
        const ItemResult granted = m_world.inventory().grant(characterId, grantItems, 0, nullptr, false);
        if (!granted.ok()) {
            result.error = "failed to grant ancient chest items";
            result.items.clear();
            return result;
        }
        m_world.quests().items_touched(*character);
    }
    instance.ftueChestLooted = true;
    result.ok = true;
    log::write("world: character %s looted the FTUE Ancient Chest (%zu item(s))",
               characterId.c_str(), result.items.size());
    return result;
}


// ============================================================================
// Phase 17C: Instanced PvP Queue & Match Manager (Arena3v3, OutpostRush, War, CaptureTheFlag)
// ============================================================================

namespace {

constexpr std::uint64_t kPvpMatchWinXp = 500;
constexpr std::uint64_t kPvpMatchWinAzothSalt = 350;
constexpr std::uint64_t kPvpMatchLossXp = 250;
constexpr std::uint64_t kPvpMatchLossAzothSalt = 150;
constexpr std::uint32_t kOprKillPoints = 25;
constexpr std::uint32_t kOprTickPointsPerPoint = 10;
constexpr float kCaptureRatePerSec = 20.0F; // 5 seconds uncontested capture
constexpr float kCtfFlagRadius = 15.0F;

[[nodiscard]] float pvp_horiz_dist(const state::WorldPosition& a, const state::WorldPosition& b) {
    const float dx = a.x - b.x;
    const float dy = a.y - b.y;
    return std::sqrt(dx * dx + dy * dy);
}

[[nodiscard]] state::WorldPosition lerp_pos(const state::WorldPosition& a, const state::WorldPosition& b, float t) {
    return state::WorldPosition{a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
}

} // namespace

PvpModeKind Instances::pvp_mode_kind(std::string_view mode) {
    if (same_text(mode, "Arena3v3") || same_text(mode, "Arena") || same_text(mode, "3v3")) {
        return PvpModeKind::arena3v3;
    }
    if (same_text(mode, "OutpostRush") || same_text(mode, "OutpostRush_NoPerks") || same_text(mode, "OPR")) {
        return PvpModeKind::outpostRush;
    }
    if (same_text(mode, "War")) {
        return PvpModeKind::war;
    }
    if (same_text(mode, "CaptureTheFlag") || same_text(mode, "CTF")) {
        return PvpModeKind::captureTheFlag;
    }
    return PvpModeKind::none;
}

bool Instances::is_pvp_mode(std::string_view mode) {
    return pvp_mode_kind(mode) != PvpModeKind::none;
}

std::string Instances::canonical_pvp_mode(PvpModeKind kind) {
    switch (kind) {
    case PvpModeKind::arena3v3: return "Arena3v3";
    case PvpModeKind::outpostRush: return "OutpostRush";
    case PvpModeKind::war: return "War";
    case PvpModeKind::captureTheFlag: return "CaptureTheFlag";
    case PvpModeKind::none: break;
    }
    return {};
}

const gamedata::GameMap* Instances::find_pvp_map(PvpModeKind kind, std::string_view mapId) const {
    const gamedata::GameModes* modes = data();
    if (modes == nullptr) {
        return nullptr;
    }
    const std::string canonical = canonical_pvp_mode(kind);
    if (!mapId.empty()) {
        if (const gamedata::GameMap* byId = modes->find(mapId);
            byId != nullptr && (same_text(byId->mode, canonical) || pvp_mode_kind(byId->mode) == kind)) {
            return byId;
        }
    }
    if (const gamedata::GameMap* direct = modes->find(canonical); direct != nullptr && pvp_mode_kind(direct->mode) == kind) {
        return direct;
    }
    for (const gamedata::GameMap& map : modes->maps()) {
        if (pvp_mode_kind(map.mode) == kind) {
            return &map;
        }
    }
    return nullptr;
}


bool Instances::in_pvp_match(const std::string& characterId) const {
    const Instance* inst = instance_of(characterId);
    return inst != nullptr && inst->pvpMatch.active && !inst->pvpMatch.finished;
}

void Instances::clear_arena_bots(Instance& instance) {
    for (const EntityId botId : instance.pvpMatch.botEntities) {
        (void)m_world.creatures().remove(botId);
    }
    instance.pvpMatch.botEntities.clear();
}

void Instances::spawn_arena_bots(Instance& instance) {
    clear_arena_bots(instance);
    if (!m_world.creatures().has_data()) {
        return;
    }
    const gamedata::CreatureData* cdata = m_world.options().creatureData;
    if (cdata == nullptr || !cdata->loaded() || cdata->kinds().empty()) {
        return;
    }
    // Prefer humanoid swordsman templates from extracted game data; fall back to any valid kind for minimal test datasets.
    static constexpr const char* kBotCandidates[] = {
        "Damned_1H_Swordsman_M-F_16",
        "Damned_1H_Swordsman_M-F_25",
        "Damned_1H_Swordsman_M-F_60",
    };
    const gamedata::CreatureKind* chosen = nullptr;
    for (const char* id : kBotCandidates) {
        if (const gamedata::CreatureKind* k = cdata->find_kind(id)) {
            chosen = k;
            break;
        }
    }
    if (chosen == nullptr) {
        chosen = &cdata->kinds().front();
    }
    std::optional<std::uint32_t> level = std::nullopt;
    if (instance.pvpMatch.botLevel > 0U && cdata->has_level(instance.pvpMatch.botLevel)) {
        level = instance.pvpMatch.botLevel;
    } else if (cdata->has_level(chosen->level)) {
        level = chosen->level;
    }
    const state::WorldPosition& spawnPos = instance.pvpMatch.teamSpawns[1];
    const float heading = instance.pvpMatch.teamHeadings[1];
    const CreatureResult spawned = m_world.creatures().spawn(chosen->id, spawnPos, heading, level, instance.space);
    if (spawned.entity != nullptr) {
        instance.pvpMatch.botEntities.push_back(spawned.entity->id);
        log::write("world: Arena3v3 instance %llu round %u spawned bot opponent %016llx (%s, level %u) at %.1f %.1f %.1f",
                   static_cast<unsigned long long>(instance.id), instance.pvpMatch.round,
                   static_cast<unsigned long long>(spawned.entity->id), chosen->id.c_str(),
                   spawned.entity->creature.level, spawnPos.x, spawnPos.y, spawnPos.z);
    }
}

std::string Instances::offer_pvp_match(std::string_view mode, const std::vector<std::string>& entrants, PvpMatchOptions options) {
    const PvpModeKind kind = pvp_mode_kind(mode);
    if (kind == PvpModeKind::none || entrants.empty()) {
        return {};
    }
    const std::string canonical = canonical_pvp_mode(kind);
    char buf[40];
    std::snprintf(buf, sizeof(buf), "00000000-0000-4000-8000-%012llx",
                  static_cast<unsigned long long>(m_nextOfferId++));
    PendingPvpOffer offer;
    offer.matchId = buf;
    offer.kind = kind;
    offer.mode = canonical;
    offer.options = std::move(options);
    offer.entrants = entrants;
    const std::uint8_t activity = kind == PvpModeKind::outpostRush ? 0U
                                : (kind == PvpModeKind::arena3v3 ? 2U
                                : (kind == PvpModeKind::captureTheFlag ? 4U : 0x16U));
    const std::uint8_t desired = static_cast<std::uint8_t>(std::min<std::size_t>(entrants.size(), 255U));
    for (const std::string& cid : entrants) {
        if (Entity* e = m_world.find_character(cid)) {
            PvpMatchOfferState st;
            st.activity = activity;
            st.status = 1U;
            st.matchId = offer.matchId;
            st.desiredPlayers = desired;
            st.acceptedPlayers = 0U;
            e->pvpMatchOffer = st;
            e->gameModeKnown = true;
            m_world.touch(e->id, ComponentKey::gameModeParticipant);
        }
    }
    const std::string id = offer.matchId;
    m_pvpOffers.emplace(id, std::move(offer));
    return id;
}

PvpQueueResult Instances::accept_pvp_match(const std::string& characterId, const std::string& matchId, bool accept) {
    PvpQueueResult result;
    const auto it = m_pvpOffers.find(matchId);
    if (it == m_pvpOffers.end()) {
        result.error = InstanceError::unknownInstance;
        return result;
    }
    PendingPvpOffer& offer = it->second;
    if (std::find(offer.entrants.begin(), offer.entrants.end(), characterId) == offer.entrants.end()) {
        result.error = InstanceError::unknownInstance;
        return result;
    }
    result.mode = offer.mode;
    if (!accept) {
        const auto entrants = offer.entrants;
        m_pvpOffers.erase(it);
        for (const std::string& cid : entrants) {
            if (Entity* e = m_world.find_character(cid)) {
                e->pvpMatchOffer.reset();
                m_world.touch(e->id, ComponentKey::gameModeParticipant);
            }
        }
        (void)leave_pvp_queue(characterId);
        return result;
    }
    if (std::find(offer.accepted.begin(), offer.accepted.end(), characterId) == offer.accepted.end()) {
        offer.accepted.push_back(characterId);
    }
    const std::uint8_t acceptedCount = static_cast<std::uint8_t>(std::min<std::size_t>(offer.accepted.size(), 255U));
    for (const std::string& cid : offer.entrants) {
        if (Entity* e = m_world.find_character(cid); e != nullptr && e->pvpMatchOffer.has_value()) {
            e->pvpMatchOffer->acceptedPlayers = acceptedCount;
            m_world.touch(e->id, ComponentKey::gameModeParticipant);
        }
    }
    if (offer.accepted.size() < offer.entrants.size()) {
        result.queued = true;
        result.queueSize = offer.accepted.size();
        return result;
    }
    const PendingPvpOffer ready = std::move(offer);
    m_pvpOffers.erase(it);
    for (const std::string& cid : ready.entrants) {
        if (Entity* e = m_world.find_character(cid)) {
            e->pvpMatchOffer.reset();
            m_world.touch(e->id, ComponentKey::gameModeParticipant);
        }
    }
    Instance* match = launch_pvp_match(ready.kind, ready.mode, ready.options, ready.entrants);
    if (match == nullptr) {
        result.error = InstanceError::storage;
        return result;
    }
    for (const std::string& cid : ready.entrants) {
        (void)leave_pvp_queue(cid);
    }
    result.queued = false;
    result.launched = true;
    result.instanceId = match->id;
    result.map = match->map;
    if (const auto m = match->members.find(characterId); m != match->members.end()) {
        result.team = m->second.pvpTeam;
    }
    return result;
}

const PvpQueueEntry* Instances::queued_pvp(const std::string& characterId) const {
    for (const PvpQueueEntry& entry : m_pvpQueue) {
        if (entry.characterId == characterId) {
            return &entry;
        }
    }
    return nullptr;
}

bool Instances::leave_pvp_queue(const std::string& characterId) {
    const auto before = m_pvpQueue.size();
    m_pvpQueue.erase(std::remove_if(m_pvpQueue.begin(), m_pvpQueue.end(),
                                    [&](const PvpQueueEntry& e) { return e.characterId == characterId; }),
                     m_pvpQueue.end());
    const bool removed = m_pvpQueue.size() != before;
    if (removed) {
        if (Entity* character = m_world.find_character(characterId)) {
            character->pvpQueueKnown = true;
            character->pvpQueueEntry.reset();
            character->gameModeKnown = true;
            m_world.touch(character->id, ComponentKey::gameModeParticipant);
        }
    }
    return removed;
}

PvpQueueResult Instances::queue_pvp_mode(const std::string& characterId, std::string_view mode, PvpMatchOptions options) {
    PvpQueueResult result;
    recover();
    const PvpModeKind kind = pvp_mode_kind(mode);
    if (kind == PvpModeKind::none) {
        ++m_counts.refused;
        result.error = InstanceError::unknownMap;
        return result;
    }
    if (kind != PvpModeKind::war && find_pvp_map(kind, options.mapId) == nullptr) {
        ++m_counts.refused;
        result.error = data() == nullptr ? InstanceError::noData : InstanceError::unknownMap;
        return result;
    }
    Entity* character = m_world.find_character(characterId);
    if (character == nullptr) {
        ++m_counts.refused;
        result.error = InstanceError::notInWorld;
        return result;
    }
    if (character->space != kMainSpace || m_byCharacter.contains(characterId)) {
        ++m_counts.refused;
        result.error = InstanceError::inInstance;
        return result;
    }
    if (!travel_position(character->position)) {
        ++m_counts.refused;
        result.error = InstanceError::badReturnPlace;
        return result;
    }
    if (options.minPlayers == 0) {
        options.minPlayers = 2;
    }
    const std::string canonical = canonical_pvp_mode(kind);
    result.mode = canonical;
    (void)leave_pvp_queue(characterId);
    PvpQueueEntry entry;
    entry.characterId = characterId;
    entry.kind = kind;
    entry.mode = canonical;
    entry.options = options;
    entry.queuedAt = m_world.clock().now();
    m_pvpQueue.push_back(entry);
    ++m_counts.pvpQueuesJoined;
    {
        PvpQueueWireEntry wire;
        wire.modeCrc = gamedata::quest_crc(canonical);
        wire.joinedNs = m_world.clock().wall_time_ns(entry.queuedAt);
        wire.matchSize = 0;
        character->pvpQueueKnown = true;
        character->pvpQueueEntry = wire;
        character->gameModeKnown = true;
        m_world.touch(character->id, ComponentKey::gameModeParticipant);
    }

    // Collect eligible queued characters for this mode.
    std::vector<std::string> eligible;
    std::uint32_t effectiveMin = options.minPlayers;
    PvpMatchOptions launchOpts = options;
    for (const PvpQueueEntry& q : m_pvpQueue) {
        if (q.kind != kind) {
            continue;
        }
        Entity* e = m_world.find_character(q.characterId);
        if (e == nullptr || e->space != kMainSpace || m_byCharacter.contains(q.characterId)) {
            continue;
        }
        eligible.push_back(q.characterId);
        effectiveMin = std::min(effectiveMin, std::max<std::uint32_t>(1, q.options.minPlayers));
        if (launchOpts.targetScore == 0 && q.options.targetScore != 0) {
            launchOpts.targetScore = q.options.targetScore;
        }
        if (launchOpts.timeLimitSeconds == 0 && q.options.timeLimitSeconds != 0) {
            launchOpts.timeLimitSeconds = q.options.timeLimitSeconds;
        }
        if (launchOpts.mapId.empty() && !q.options.mapId.empty()) {
            launchOpts.mapId = q.options.mapId;
        }
    }
    result.queued = true;
    result.queueSize = eligible.size();
    if (eligible.size() < effectiveMin) {
        log::write("world: pvp queue: %s queued for %s (%zu/%u players)", characterId.c_str(), canonical.c_str(),
                   eligible.size(), effectiveMin);
        return result;
    }

    Instance* match = launch_pvp_match(kind, canonical, launchOpts, eligible);
    if (match == nullptr) {
        result.error = InstanceError::storage;
        return result;
    }
    // Remove launched entrants from the queue.
    for (const std::string& cid : eligible) {
        (void)leave_pvp_queue(cid);
    }
    result.queued = false;
    result.launched = true;
    result.instanceId = match->id;
    result.map = match->map;
    if (const auto m = match->members.find(characterId); m != match->members.end()) {
        result.team = m->second.pvpTeam;
    }
    return result;
}

Instance* Instances::launch_pvp_match(PvpModeKind kind, const std::string& modeName, const PvpMatchOptions& options,
                                      const std::vector<std::string>& entrants) {
    if (entrants.empty()) {
        return nullptr;
    }
    std::string mapId;
    SpaceLevel level{kMainLevel, kMainTerrain};
    std::array<state::WorldPosition, 2> spawns{};
    std::array<float, 2> headings{0.0F, 180.0F};
    std::uint32_t capacity = 6;
    if (kind == PvpModeKind::war) {
        mapId = "War";
        level = SpaceLevel{kMainLevel, kMainTerrain};
        // Phase 18E: Brightwood Fortress, Brightwood territory (2), on newworld_vitaeeterna. The fort is poi-data.json POI 40352
        // Brightwood_Settlement_01 (center 9573.999, 6356.0; source objects/worldprisms/pois/r_+04_+03/poi_40352_brightwood_settlement.vshapec),
        // which holds the fortress slice slices/structures/settlements/v2_settlements/fortress_brightwood_complete.dynamicslice
        // (interaction-data.json objects[31834]). Attackers stand 50 m southwest and Defenders 50 m northeast of the fort center, and
        // face each other. Heights are the terrain of heights/r_+04_+03.swh; the z of that POI (227.19) is below the ground.
        spawns[0] = state::WorldPosition{9538.644F, 6320.645F, 251.993F};
        spawns[1] = state::WorldPosition{9609.354F, 6391.355F, 253.857F};
        headings = {315.0F, 135.0F};
        capacity = 100;
    } else {
        const gamedata::GameMap* map = find_pvp_map(kind, options.mapId);
        if (map == nullptr || map->starts.empty()) {
            return nullptr;
        }
        mapId = map->id;
        level = SpaceLevel{map->level, map->terrain};
        spawns[0] = map->starts[0].position;
        headings[0] = map->starts[0].heading;
        if (map->starts.size() >= 2) {
            spawns[1] = map->starts[1].position;
            headings[1] = map->starts[1].heading;
        } else {
            spawns[1] = state::WorldPosition{spawns[0].x + 40.0F, spawns[0].y, spawns[0].z};
            headings[1] = std::fmod(headings[0] + 180.0F, 360.0F);
        }
        capacity = map->teamCapacity > 0 ? map->teamCapacity * 2U : 10U;
    }

    const WorldClock::time_point now = m_world.clock().now();
    const std::uint64_t id = m_nextInstance;
    std::vector<InstanceMember> members;
    members.reserve(entrants.size());
    {
        state::Store::Batch batch(m_store);
        if (!batch.open()) {
            return nullptr;
        }
        for (std::size_t i = 0; i < entrants.size() && i < capacity; ++i) {
            const Entity* e = m_world.find_character(entrants[i]);
            if (e == nullptr || e->space != kMainSpace || !travel_position(e->position)) {
                continue;
            }
            InstanceMember m;
            m.characterId = e->characterId;
            m.returnPlace = e->position;
            m.entered = now;
            m.joinedAt = now;
            m.savedPvpFlag = e->faction.pvpFlag;
            m.savedFfaFlag = e->faction.ffaFlag;
            m.savedPendingPvpFlag = e->faction.pendingPvpFlag;
            m.savedPendingPvpTarget = e->faction.pendingPvpTarget;
            m.savedPendingPvpTimepointNs = e->faction.pendingPvpTimepointNs;
            m.pvpTeam = static_cast<std::uint8_t>((members.size() % 2U) + 1U); // Alternate Team 1 / Team 2
            state::InstanceMemberRow row;
            row.characterId = m.characterId;
            row.instanceId = id;
            row.map = mapId;
            row.returnPlace = m.returnPlace;
            row.enteredNs = m_world.clock().wall_time_ns(now);
            if (!m_store.set_character_position(m.characterId, m.returnPlace) || !m_store.write_instance_member(row)) {
                return nullptr;
            }
            members.push_back(std::move(m));
        }
        if (members.empty() || !batch.commit()) {
            return nullptr;
        }
    }

    ++m_nextInstance;
    Instance made;
    made.id = id;
    made.space = m_nextSpace++;
    made.map = mapId;
    made.mode = modeName;
    made.level = level;
    made.start = spawns[0];
    made.heading = headings[0];
    made.capacity = capacity;
    made.started = now;
    const ActorId modeActor = m_world.reserve_actor();
    made.modeActor = modeActor.bytes;
    made.modeEntity = entity_group_id(modeActor);

    PvpMatchState& pm = made.pvpMatch;
    pm.kind = kind;
    pm.active = true;
    pm.finished = false;
    pm.round = 1;
    pm.teamSpawns = spawns;
    pm.teamHeadings = headings;
    pm.lastTick = now;
    pm.respawnSeconds = options.respawnSeconds > 0 ? options.respawnSeconds : 5U;

    std::uint32_t defaultTarget = 3;
    std::uint32_t defaultDuration = 600;
    if (kind == PvpModeKind::arena3v3) {
        defaultTarget = 3;
        defaultDuration = 600;
    } else if (kind == PvpModeKind::outpostRush) {
        defaultTarget = 1000;
        defaultDuration = 1800;
        pm.objectives.push_back(PvpCapturePoint{"Sun", lerp_pos(spawns[0], spawns[1], 0.25F), 20.0F, 0, 0, 0.0F});
        pm.objectives.push_back(PvpCapturePoint{"Moon", lerp_pos(spawns[0], spawns[1], 0.50F), 20.0F, 0, 0, 0.0F});
        pm.objectives.push_back(PvpCapturePoint{"Star", lerp_pos(spawns[0], spawns[1], 0.75F), 20.0F, 0, 0, 0.0F});
    } else if (kind == PvpModeKind::war) {
        defaultTarget = 3;
        defaultDuration = 1800;
        // Phase 18E: the War capture points across Brightwood Fortress, between its team spawns, at the terrain heights of
        // heights/r_+04_+03.swh.
        pm.objectives.push_back(PvpCapturePoint{"Point A", state::WorldPosition{9559.857F, 6341.858F, 252.066F}, 20.0F, 2, 0, 100.0F});
        pm.objectives.push_back(PvpCapturePoint{"Point B", state::WorldPosition{9581.070F, 6363.071F, 252.586F}, 20.0F, 2, 0, 100.0F});
        pm.objectives.push_back(PvpCapturePoint{"Fort Keep", state::WorldPosition{9598.747F, 6380.748F, 253.934F}, 20.0F, 2, 0, 100.0F});
    } else if (kind == PvpModeKind::captureTheFlag) {
        defaultTarget = 3;
        defaultDuration = 900;
        pm.objectives.push_back(PvpCapturePoint{"Team A Flag", spawns[0], kCtfFlagRadius, 1, 0, 100.0F});
        pm.objectives.push_back(PvpCapturePoint{"Team B Flag", spawns[1], kCtfFlagRadius, 2, 0, 100.0F});
    }
    pm.targetScore = options.targetScore != 0 ? options.targetScore : defaultTarget;
    const std::uint32_t durationSec = options.timeLimitSeconds != 0 ? options.timeLimitSeconds : defaultDuration;
    pm.endsAt = now + std::chrono::seconds(durationSec);

    Instance* instance = &m_instances.emplace(id, std::move(made)).first->second;
    m_bySpace[instance->space] = id;
    ++m_counts.made;
    ++m_counts.pvpMatchesStarted;
    if (instance->level.level != kMainLevel) {
        m_world.levels().space_started(instance->space, instance->level.level);
    }

    for (const InstanceMember& m : members) {
        instance->members[m.characterId] = m;
        m_byCharacter[m.characterId] = id;
        ++m_counts.entries;
        if (Entity* character = m_world.find_character(m.characterId)) {
            character->faction.pvpMatchTeam = m.pvpTeam;
            character->faction.pendingPvpFlag = false;
            character->faction.pendingPvpTarget = false;
            character->faction.pendingPvpTimepointNs = 0;
            character->facing = instance->pvpMatch.teamHeadings[m.pvpTeam - 1];
            m_world.touch(character->id, ComponentKey::faction);
            const state::WorldPosition& spawn = instance->pvpMatch.teamSpawns[m.pvpTeam - 1];
            const SpaceMoveError moved = m_world.move_to_space(m.characterId, instance->space, spawn);
            if (moved != SpaceMoveError::none) {
                log::write("world: pvp match %llu move of %s failed (%d)", static_cast<unsigned long long>(id),
                           m.characterId.c_str(), static_cast<int>(moved));
            }
            membership_changed(m.characterId);
        }
    }
    if (kind == PvpModeKind::arena3v3 && (options.botFill || members.size() == 1U) && m_world.creatures().has_data()) {
        std::uint32_t level = 1U;
        for (const InstanceMember& m : members) {
            if (const Entity* e = m_world.find_character(m.characterId)) {
                level = std::max<std::uint32_t>(level, e->progression.level);
            }
        }
        instance->pvpMatch.hasBots = true;
        instance->pvpMatch.botLevel = level;
        spawn_arena_bots(*instance);
    }
    log::write("world: started PvP %s match instance %llu (map %s, %zu player(s), bots=%u, target %u, limit %us)",
               modeName.c_str(), static_cast<unsigned long long>(id), mapId.c_str(), members.size(),
               instance->pvpMatch.hasBots ? 1U : 0U, instance->pvpMatch.targetScore, durationSec);
    return instance;
}

void Instances::restore_pvp_member_state(Entity& character, const InstanceMember& member) {
    if (character.life.dead) {
        (void)m_world.health().heal(character.characterId);
    }
    character.faction.pvpMatchTeam = 0;
    character.faction.pvpFlag = member.savedPvpFlag;
    character.faction.ffaFlag = member.savedFfaFlag;
    character.faction.pendingPvpFlag = member.savedPendingPvpFlag;
    character.faction.pendingPvpTarget = member.savedPendingPvpTarget;
    character.faction.pendingPvpTimepointNs = member.savedPendingPvpTimepointNs;
    const Revision rev = m_world.touch(character.id, ComponentKey::faction);
    character.faction.pvpChanged = rev;
}

void Instances::start_next_arena_round(Instance& instance) {
    ++instance.pvpMatch.round;
    for (auto& [cid, member] : instance.members) {
        Entity* e = m_world.find_character(cid);
        if (e == nullptr || e->space != instance.space) {
            continue;
        }
        (void)m_world.health().heal(cid);
        const std::size_t idx = member.pvpTeam >= 1 && member.pvpTeam <= 2 ? static_cast<std::size_t>(member.pvpTeam - 1) : 0U;
        e->facing = instance.pvpMatch.teamHeadings[idx];
        (void)m_world.travel(cid, instance.pvpMatch.teamSpawns[idx], TravelScreen::off);
    }
    if (instance.pvpMatch.hasBots) {
        spawn_arena_bots(instance);
    }
    log::write("world: Arena3v3 instance %llu starting round %u (score %u-%u)",
               static_cast<unsigned long long>(instance.id), instance.pvpMatch.round,
               instance.pvpMatch.scores[0], instance.pvpMatch.scores[1]);
}

void Instances::finish_pvp_match(Instance& instance, std::uint8_t winnerTeam, const char* reason) {
    if (!instance.pvpMatch.active || instance.pvpMatch.finished) {
        return;
    }
    instance.pvpMatch.active = false;
    instance.pvpMatch.finished = true;
    instance.pvpMatch.winnerTeam = winnerTeam;
    instance.succeeded = true;
    ++m_counts.pvpMatchesCompleted;

    std::vector<std::string> memberIds;
    memberIds.reserve(instance.members.size());
    for (const auto& [cid, member] : instance.members) {
        memberIds.push_back(cid);
        if (Entity* e = m_world.find_character(cid)) {
            const bool won = winnerTeam != 0 && member.pvpTeam == winnerTeam;
            e->faction.pvpXp += won ? kPvpMatchWinXp : kPvpMatchLossXp;
            e->faction.azothSalt += won ? kPvpMatchWinAzothSalt : kPvpMatchLossAzothSalt;
        }
    }
    log::write("world: PvP %s match instance %llu finished (%s): winner team %u (score %u-%u, kills %u-%u)",
               instance.mode.c_str(), static_cast<unsigned long long>(instance.id), reason, winnerTeam,
               instance.pvpMatch.scores[0], instance.pvpMatch.scores[1],
               instance.pvpMatch.kills[0], instance.pvpMatch.kills[1]);
    clear_arena_bots(instance);
    grant_pvp_match_crates(instance, winnerTeam);
    for (const std::string& cid : memberIds) {
        (void)leave(cid, InstanceLeave::command);
    }
}

// Phase 18B / Phase 20B-2: reward crates at the end of a PvP match, rolled from the loot data and given through
// Inventory::grant (the partial grant of a kill: what fits goes into the bag, the rest is reported as lost).
// The event roots of the loot data are not loaded by the backend, so the table of each event is named here as the data maps it.
// There is no per-player score, so the tier of Outpost Rush and Capture the Flag uses the team result and the presence:
//   loss: the loss table of the mode (outpostrush_loss_t1, capturetheflag_loss_t1);
//   win:  T2 by default; T3 if the winning margin is at least 25% of the score cap and the player was present for at least
//         50% of the match; T4 if the margin is at least 50% of the score cap, with the same presence rule.
// War: war_t1..war_t4 (and the defender-bonus variants) all map to the one level-based table WarEvent, given to both sides
// (the data has no separate loser table).
// Arena3v3: a winner gets arena3v3_win_3_round -> Arena3v3Reward_Win (a DailyArenaCache item); a loser gets nothing extra.
// A match with no winner (winnerTeam 0) gives no crate. A finished match returns early, so a crate is granted once per match.
void Instances::grant_pvp_match_crates(Instance& instance, std::uint8_t winnerTeam) {
    if (winnerTeam != 1 && winnerTeam != 2) {
        return;
    }
    const PvpModeKind kind = instance.pvpMatch.kind;
    const bool opr = kind == PvpModeKind::outpostRush;
    const bool ctf = kind == PvpModeKind::captureTheFlag;
    const bool war = kind == PvpModeKind::war;
    const bool arena = kind == PvpModeKind::arena3v3;
    if (!opr && !ctf && !war && !arena) {
        return;
    }
    const gamedata::LootTables* lootTables = m_world.options().lootTables;
    if (lootTables == nullptr || !lootTables->loaded() || !m_world.rewards().has_data()) {
        return;
    }
    const PvpMatchState& pm = instance.pvpMatch;
    const WorldClock::time_point endedAt = m_world.clock().now();
    const WorldClock::time_point::duration matchLength =
        endedAt > instance.started ? endedAt - instance.started : WorldClock::time_point::duration::zero();
    const std::uint32_t winnerScore = pm.scores[winnerTeam - 1];
    const std::uint32_t loserScore = pm.scores[winnerTeam == 1 ? 1 : 0];
    const std::uint32_t margin = winnerScore > loserScore ? winnerScore - loserScore : 0U;
    const std::uint32_t cap = pm.targetScore;
    // The ids, teams, and join times are copied first: a grant can run quest or inventory hooks that change the members.
    struct RewardMember {
        std::string cid;
        std::uint8_t team;
        WorldClock::time_point joinedAt;
    };
    std::vector<RewardMember> members;
    members.reserve(instance.members.size());
    for (const auto& [cid, member] : instance.members) {
        members.push_back(RewardMember{cid, member.pvpTeam, member.joinedAt});
    }
    for (const RewardMember& rm : members) {
        const std::string& cid = rm.cid;
        Entity* e = m_world.find_character(cid);
        if (e == nullptr) {
            continue;
        }
        const bool won = rm.team == winnerTeam;
        // Present for at least half of the match: from the join to the end.
        const WorldClock::time_point joined = rm.joinedAt == WorldClock::time_point{} ? instance.started : rm.joinedAt;
        const WorldClock::time_point::duration present = endedAt > joined ? endedAt - joined : WorldClock::time_point::duration::zero();
        const bool presentEnough = present * 2 >= matchLength;
        const auto marginAtLeast = [&](std::uint32_t percent) {
            return cap > 0 && static_cast<std::uint64_t>(margin) * 100U >= static_cast<std::uint64_t>(cap) * percent;
        };
        int tier = 2;
        if (presentEnough && marginAtLeast(50)) {
            tier = 4;
        } else if (presentEnough && marginAtLeast(25)) {
            tier = 3;
        }
        const char* table = nullptr;
        if (war) {
            table = "WarEvent";
        } else if (opr || ctf) {
            if (!won) {
                table = opr ? "OutpostRushRewardLossT1" : "CaptureTheFlagRewardLossT1";
            } else if (opr) {
                table = tier == 4 ? "OutpostRushRewardT4" : tier == 3 ? "OutpostRushRewardT3" : "OutpostRushRewardT2";
            } else {
                table = tier == 4 ? "CaptureTheFlagRewardT4" : tier == 3 ? "CaptureTheFlagRewardT3" : "CaptureTheFlagRewardT2";
            }
        } else if (won) {
            table = "Arena3v3Reward_Win";
        }
        if (table == nullptr) {
            continue;
        }
        const auto root = lootTables->table_index(table);
        if (!root) {
            log::write("world: PvP reward table %s is not in the loot data: no crate for %s", table, cid.c_str());
            continue;
        }
        LootContext context;
        context.characterLevel = std::max<std::uint32_t>(1, e->progression.level);
        context.creatureLevel = context.characterLevel;
        if (arena) {
            // The DailyArenaCacheGrant bucket gives a DailyArenaCache item only to a roll with the tag ArenaLimit (the daily arena
            // limit of the live game, which this backend does not track): the winner's roll carries it.
            context.tags.push_back("ArenaLimit");
        }
        const std::vector<GrantItem> items = m_world.rewards().grant_items(m_world.rewards().roll_root(*root, context), context.characterLevel);
        if (items.empty()) {
            continue;
        }
        std::vector<GrantItem> lost;
        const ItemResult given = m_world.inventory().grant(cid, items, 0, &lost, false);
        std::string names;
        for (const GrantItem& item : items) {
            names += (names.empty() ? "" : ", ") + item.itemId + " x" + std::to_string(item.quantity);
        }
        log::write("world: PvP %s match reward of %s (%s, %s, margin %u of %u): %s%s%s", instance.mode.c_str(), cid.c_str(),
                   won ? "win" : "loss", table, margin, cap, names.c_str(), given.ok() ? "" : " (not given)",
                   lost.empty() ? "" : " (some items lost: the bag is full)");
        m_world.quests().items_touched(*e);
    }
}

void Instances::on_pvp_member_departed(Instance& instance, const std::string& characterId, std::uint8_t departedTeam) {
    PvpMatchState& pm = instance.pvpMatch;
    if (!pm.active || pm.finished) {
        return;
    }
    for (std::string& carrier : pm.flagCarriers) {
        if (carrier == characterId) {
            carrier.clear();
        }
    }
    if (pm.kind != PvpModeKind::arena3v3 || departedTeam < 1 || departedTeam > 2) {
        return;
    }
    const std::uint8_t otherTeam = departedTeam == 1 ? 2 : 1;
    bool departedTeamRemaining = false;
    bool departedTeamAlive = false;
    bool otherTeamRemaining = false;
    for (const auto& [cid, m] : instance.members) {
        if (m.pvpTeam == departedTeam) {
            departedTeamRemaining = true;
            const Entity* e = m_world.find_character(cid);
            if (e != nullptr && e->space == instance.space && !e->life.dead) {
                departedTeamAlive = true;
            }
        } else if (m.pvpTeam == otherTeam) {
            otherTeamRemaining = true;
        }
    }
    if (!otherTeamRemaining) {
        return;
    }
    if (!departedTeamRemaining) {
        finish_pvp_match(instance, otherTeam, "opposing team departed");
    } else if (!departedTeamAlive) {
        ++pm.scores[otherTeam - 1];
        if (pm.scores[otherTeam - 1] >= pm.targetScore) {
            finish_pvp_match(instance, otherTeam, "target rounds won");
        } else {
            start_next_arena_round(instance);
        }
    }
}

void Instances::on_pvp_match_kill(Entity& killer, Entity& victim) {
    const auto foundSpace = m_bySpace.find(victim.space);
    if (foundSpace == m_bySpace.end()) {
        return;
    }
    const auto foundInst = m_instances.find(foundSpace->second);
    if (foundInst == m_instances.end()) {
        return;
    }
    Instance& instance = foundInst->second;
    PvpMatchState& pm = instance.pvpMatch;
    if (!pm.active || pm.finished) {
        return;
    }
    const std::uint8_t killerTeam = killer.faction.pvpMatchTeam;
    const std::uint8_t victimTeam = victim.faction.pvpMatchTeam;
    if (killerTeam < 1 || killerTeam > 2 || victimTeam < 1 || victimTeam > 2 || killerTeam == victimTeam) {
        return;
    }
    ++pm.kills[killerTeam - 1];
    const WorldClock::time_point now = m_world.clock().now();

    if (pm.kind == PvpModeKind::arena3v3) {
        bool victimTeamAlive = false;
        for (const auto& [cid, member] : instance.members) {
            if (member.pvpTeam != victimTeam) {
                continue;
            }
            const Entity* e = m_world.find_character(cid);
            if (e != nullptr && e->space == instance.space && !e->life.dead) {
                victimTeamAlive = true;
                break;
            }
        }
        if (!victimTeamAlive) {
            ++pm.scores[killerTeam - 1];
            if (pm.scores[killerTeam - 1] >= pm.targetScore) {
                finish_pvp_match(instance, killerTeam, "target rounds won");
            } else {
                start_next_arena_round(instance);
            }
        }
        return;
    }

    // OutpostRush, War, CaptureTheFlag: schedule auto-respawn for victim.
    if (auto vm = instance.members.find(victim.characterId); vm != instance.members.end()) {
        vm->second.respawnAt = now + std::chrono::seconds(pm.respawnSeconds);
    }
    if (pm.kind == PvpModeKind::outpostRush) {
        pm.scores[killerTeam - 1] += kOprKillPoints;
        if (pm.scores[killerTeam - 1] >= pm.targetScore) {
            finish_pvp_match(instance, killerTeam, "target points reached");
        }
    } else if (pm.kind == PvpModeKind::captureTheFlag) {
        // Drop any flag the victim was carrying.
        for (std::string& carrier : pm.flagCarriers) {
            if (carrier == victim.characterId) {
                carrier.clear();
            }
        }
    }
}

void Instances::tick_pvp_matches(WorldClock::time_point now) {
    // Phase 21I: opt-in solo 3v3 Arena matchmaking — if a single player waits >= soloArenaOfferDelaySeconds
    // with soloArenaBotFill enabled, send them a native 3312 Group 1 match-ready offer for a bot-filled Arena.
    if (m_world.solo_tuning().soloArenaBotFill && !m_pvpQueue.empty()) {
        std::vector<PvpQueueEntry> arenaQueued;
        for (const PvpQueueEntry& entry : m_pvpQueue) {
            if (entry.kind == PvpModeKind::arena3v3) {
                arenaQueued.push_back(entry);
            }
        }
        if (arenaQueued.size() == 1U) {
            const PvpQueueEntry& solo = arenaQueued.front();
            const auto delay = std::chrono::seconds(m_world.solo_tuning().soloArenaOfferDelaySeconds);
            if (now >= solo.queuedAt && (now - solo.queuedAt) >= delay) {
                Entity* e = m_world.find_character(solo.characterId);
                if (e != nullptr && e->space == kMainSpace && !m_byCharacter.contains(solo.characterId)
                    && !e->pvpMatchOffer.has_value()) {
                    PvpMatchOptions soloOpts = solo.options;
                    soloOpts.minPlayers = 1;
                    soloOpts.botFill = true;
                    const std::string matchId = offer_pvp_match("Arena3v3", {solo.characterId}, soloOpts);
                    if (!matchId.empty()) {
                        log::write("world: pvp solo arena offer %s sent to %s (bot fill)",
                                   matchId.c_str(), solo.characterId.c_str());
                    }
                }
            }
        }
    }

    std::vector<std::uint64_t> activeIds;
    for (const auto& [id, inst] : m_instances) {
        if (inst.pvpMatch.active && !inst.pvpMatch.finished) {
            activeIds.push_back(id);
        }
    }
    for (const std::uint64_t id : activeIds) {
        const auto found = m_instances.find(id);
        if (found != m_instances.end()) {
            tick_pvp_match(found->second, now);
        }
    }
}

void Instances::tick_pvp_match(Instance& instance, WorldClock::time_point now) {
    PvpMatchState& pm = instance.pvpMatch;
    if (!pm.active || pm.finished) {
        return;
    }
    const float dt = std::max(0.0F, std::chrono::duration<float>(now - pm.lastTick).count());
    pm.lastTick = now;

    // 0. Phase 21I: pending Arena bot round transition.
    if (pm.pendingRoundWinner != 0U) {
        if (now >= pm.nextRoundAt) {
            const std::uint8_t winner = pm.pendingRoundWinner;
            pm.pendingRoundWinner = 0U;
            pm.nextRoundAt = WorldClock::time_point{};
            clear_arena_bots(instance);
            if (winner >= 1U && winner <= 2U && pm.scores[winner - 1U] >= pm.targetScore) {
                finish_pvp_match(instance, winner, "target rounds won");
            } else {
                start_next_arena_round(instance);
            }
        }
        return;
    }

    // 1. Auto-respawn dead players in OPR/War/CTF once respawn timer elapses.
    if (pm.kind != PvpModeKind::arena3v3) {
        for (auto& [cid, member] : instance.members) {
            if (member.respawnAt == WorldClock::time_point{} || now < member.respawnAt) {
                continue;
            }
            member.respawnAt = WorldClock::time_point{};
            Entity* e = m_world.find_character(cid);
            if (e == nullptr || e->space != instance.space) {
                continue;
            }
            (void)m_world.health().heal(cid);
            const std::size_t idx = member.pvpTeam >= 1 && member.pvpTeam <= 2 ? static_cast<std::size_t>(member.pvpTeam - 1) : 0U;
            e->facing = pm.teamHeadings[idx];
            (void)m_world.travel(cid, pm.teamSpawns[idx], TravelScreen::off);
        }
    }

    // 2. Capture points for OutpostRush & War.
    if ((pm.kind == PvpModeKind::outpostRush || pm.kind == PvpModeKind::war) && dt > 0.0F) {
        std::uint32_t warAttackerOwned = 0;
        for (PvpCapturePoint& pt : pm.objectives) {
            std::uint32_t team1Count = 0;
            std::uint32_t team2Count = 0;
            for (const auto& [cid, member] : instance.members) {
                const Entity* e = m_world.find_character(cid);
                if (e == nullptr || e->space != instance.space || e->life.dead) {
                    continue;
                }
                if (pvp_horiz_dist(e->position, pt.position) <= pt.radius) {
                    if (member.pvpTeam == 1) ++team1Count;
                    else if (member.pvpTeam == 2) ++team2Count;
                }
            }
            if (team1Count > 0 && team2Count == 0) {
                if (pt.ownerTeam != 1) {
                    if (pt.ownerTeam == 2) {
                        pt.progress = std::max(0.0F, pt.progress - kCaptureRatePerSec * dt);
                        if (pt.progress <= 0.0F) {
                            pt.ownerTeam = 0;
                            pt.capturingTeam = 1;
                        }
                    } else {
                        pt.capturingTeam = 1;
                        pt.progress = std::min(100.0F, pt.progress + kCaptureRatePerSec * dt);
                        if (pt.progress >= 100.0F) {
                            pt.ownerTeam = 1;
                        }
                    }
                }
            } else if (team2Count > 0 && team1Count == 0 && pm.kind == PvpModeKind::outpostRush) {
                if (pt.ownerTeam != 2) {
                    if (pt.ownerTeam == 1) {
                        pt.progress = std::max(0.0F, pt.progress - kCaptureRatePerSec * dt);
                        if (pt.progress <= 0.0F) {
                            pt.ownerTeam = 0;
                            pt.capturingTeam = 2;
                        }
                    } else {
                        pt.capturingTeam = 2;
                        pt.progress = std::min(100.0F, pt.progress + kCaptureRatePerSec * dt);
                        if (pt.progress >= 100.0F) {
                            pt.ownerTeam = 2;
                        }
                    }
                }
            }
            if (pm.kind == PvpModeKind::outpostRush && pt.ownerTeam >= 1 && pt.ownerTeam <= 2) {
                const std::size_t idx = static_cast<std::size_t>(pt.ownerTeam - 1);
                pm.scoreAccumulator[idx] += static_cast<float>(kOprTickPointsPerPoint) * dt;
                const auto whole = static_cast<std::uint32_t>(std::floor(pm.scoreAccumulator[idx]));
                if (whole > 0) {
                    pm.scores[idx] += whole;
                    pm.scoreAccumulator[idx] -= static_cast<float>(whole);
                }
            }
            if (pm.kind == PvpModeKind::war && pt.ownerTeam == 1) {
                ++warAttackerOwned;
            }
        }
        if (pm.kind == PvpModeKind::outpostRush) {
            if (pm.scores[0] >= pm.targetScore) {
                finish_pvp_match(instance, 1, "target points reached");
                return;
            }
            if (pm.scores[1] >= pm.targetScore) {
                finish_pvp_match(instance, 2, "target points reached");
                return;
            }
        } else if (pm.kind == PvpModeKind::war) {
            pm.scores[0] = warAttackerOwned;
            if (warAttackerOwned >= pm.targetScore) {
                finish_pvp_match(instance, 1, "attackers captured fort");
                return;
            }
        }
    }

    // 3. Flag pickup & capture for CaptureTheFlag.
    if (pm.kind == PvpModeKind::captureTheFlag && pm.objectives.size() >= 2) {
        for (const auto& [cid, member] : instance.members) {
            const Entity* e = m_world.find_character(cid);
            if (e == nullptr || e->space != instance.space || e->life.dead) {
                continue;
            }
            if (member.pvpTeam < 1 || member.pvpTeam > 2) {
                continue;
            }
            const std::size_t ownIdx = static_cast<std::size_t>(member.pvpTeam - 1);
            const std::size_t enemyIdx = 1U - ownIdx;
            if (pm.flagCarriers[enemyIdx].empty() && pvp_horiz_dist(e->position, pm.objectives[enemyIdx].position) <= kCtfFlagRadius) {
                pm.flagCarriers[enemyIdx] = cid;
            }
            if (pm.flagCarriers[enemyIdx] == cid && pvp_horiz_dist(e->position, pm.objectives[ownIdx].position) <= kCtfFlagRadius) {
                pm.flagCarriers[enemyIdx].clear();
                ++pm.scores[ownIdx];
                if (pm.scores[ownIdx] >= pm.targetScore) {
                    finish_pvp_match(instance, member.pvpTeam, "target flag captures reached");
                    return;
                }
            }
        }
    }

    // 4. Time limit expiration.
    if (pm.endsAt != WorldClock::time_point{} && now >= pm.endsAt) {
        std::uint8_t winner = 0;
        if (pm.kind == PvpModeKind::war) {
            winner = 2; // Defenders win on timeout.
        } else if (pm.scores[0] > pm.scores[1]) {
            winner = 1;
        } else if (pm.scores[1] > pm.scores[0]) {
            winner = 2;
        }
        finish_pvp_match(instance, winner, "match timer expired");
    }
}

PvpModeStatus Instances::pvp_mode_status(const std::string& characterId) const {
    PvpModeStatus status;
    status.queues = m_pvpQueue;
    for (const auto& [id, inst] : m_instances) {
        if (inst.pvpMatch.kind != PvpModeKind::none) {
            status.activeMatches.push_back(inst);
        }
    }
    if (!characterId.empty()) {
        if (const PvpQueueEntry* q = queued_pvp(characterId)) {
            status.characterQueue = *q;
        }
        if (const Instance* inst = instance_of(characterId); inst != nullptr && inst->pvpMatch.kind != PvpModeKind::none) {
            status.characterMatch = *inst;
            if (const auto m = inst->members.find(characterId); m != inst->members.end()) {
                status.characterTeam = m->second.pvpTeam;
            }
        }
    }
    return status;
}

} // namespace soulwarden::backend::world

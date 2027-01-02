#include "world/world.h"

#include "world/titles.h"

#include <vector>
#include "world/quest_support.h"

#include <algorithm>
#include <cctype>
#include <string_view>
#include <cmath>
#include <utility>

#include "gamedata/housing_data.h"
#include "gamedata/poi_data.h"

namespace soulwarden::backend::world {
namespace {

/**
 * Spawn position of a character that has no saved position (meters): a street in Oxboro,
 * 0.3 m above the ground. A spawn high above the ground makes the client fall for some seconds.
 */
constexpr state::WorldPosition kDefaultSpawn{8880.0F, 4250.0F, 138.5F};
/**
 * The position of an entity goes to the store at this interval. While the character moves,
 * only a position that is this far from the saved position goes to the store. The position of
 * a character at rest goes to the store when it is not the saved position.
 */
constexpr std::chrono::seconds kPositionSaveInterval{5};
constexpr float kPositionSaveDistance = 0.5F;
constexpr float kRestSaveDistance = 0.05F;
/**
 * A character moves when two accepted position reports are this far from each other (meters).
 * The reports of a character at rest are equal.
 */
constexpr float kReportMoveDistance = 0.01F;

constexpr ComponentKey kAllComponents[] = {ComponentKey::metadata,    ComponentKey::player,    ComponentKey::movement,
                                           ComponentKey::vitals,      ComponentKey::appearance, ComponentKey::progression,
                                           ComponentKey::attribute,   ComponentKey::currency,  ComponentKey::container,
                                           ComponentKey::paperdoll,   ComponentKey::categorical, ComponentKey::points,
                                           ComponentKey::abilities, ComponentKey::mana, ComponentKey::cooldowns,
                                           ComponentKey::entitlements, ComponentKey::achievements};
/**
 * The states that a new entity of a character also marks (code review of stage 3.3b-S1, finding F2): the statuses that the
 * character keeps across a new session and their speed table; stage QG7: the faction. The first record has them; their encoders give no
 * fragment for a character with no status and no faction. A full record again (touch_all) does not send them.
 */
constexpr ComponentKey kEnteredComponents[] = {ComponentKey::status, ComponentKey::statMultipliers, ComponentKey::stamina,
                                                ComponentKey::faction, ComponentKey::social};
/**
 * The component states of a spell entity (stage 3.3b-S2a; stage 3.3b-S2b: the place of a slice with no Spell component, the vitals
 * of a summon or a trap). A codec gives no fragment for a state that the slice of the spell does not have.
 */
constexpr ComponentKey kSpellComponents[] = {ComponentKey::metadata, ComponentKey::spell, ComponentKey::spellPlace, ComponentKey::vitals,
                                             ComponentKey::delayedEvents};
/** The component states of a creature. */
// Stage QG5c1: the place of a stationary target (a creature with no movement component; slot 0 for a creature that has one).
// Stage QG5c2: the states of an encounter root.
constexpr ComponentKey kEncounterComponents[] = {ComponentKey::metadata, ComponentKey::encounterPlace, ComponentKey::encounterManager,
                                                 ComponentKey::encounterObjectives, ComponentKey::encounterStages};
constexpr ComponentKey kCreatureComponents[] = {ComponentKey::metadata, ComponentKey::movement, ComponentKey::targetPlace,
                                                ComponentKey::vitals,   ComponentKey::marker,   ComponentKey::status};

} // namespace

World::World(const WorldClock& clock,
             state::Store& store,
             const gamedata::AppearanceTables& appearanceTables,
             WorldOptions options)
    : m_clock(clock),
      m_store(store),
      m_appearanceTables(appearanceTables),
      m_options(options),
      m_inventory(*this, store, options.itemCatalog),
      m_progress(*this, store, options.progressionTables),
      m_skills(*this, store, options.progressionTables),
      m_factions(*this, store, options.progressionTables),
      m_ownership(*this, store, options.progressionTables),
      m_navigation(*this, options.navigationData, options.terrain, options.navigationThread),
      m_noNavigation(*this, nullptr, nullptr, false, "-"),
      m_levels(*this, options.levelSource, options.navigationThread),
      m_creatures(*this, options.creatureData),
      m_combat(*this, options.combatTables, options.weaponActions),
      m_health(*this),
      m_rewards(*this, options.lootTables),
      m_groups(*this),
      m_companies(*this),
      m_breaches(*this),
      m_invasions(*this),
      m_seasons(*this),
      m_leaderboards(*this),
      m_music(*this),
      m_mail(*this),
      m_trades(*this),
      m_duels(*this),
      m_abilities(*this, options.abilityData, options.combatTables),
      m_gear(*this),
      m_passives(*this),
      m_consumables(*this),
      m_runes(*this),
      m_statuses(*this),
      m_spells(*this, options.spellData),
      m_projectiles(*this, options.projectileData, options.combatTables),
      m_stamina(*this),
      m_interactions(*this, options.interactionData),
      m_chests(*this, options.chestData),
      m_lootBags(*this),
      m_itemContainers(*this),
      m_worldTime(*this),
      m_gathering(*this, options.gatheringData),
      m_crafting(*this, options.craftingData),
      m_quests(*this, store, options.questData),
      m_questObjects(*this, options.questObjectData),
      m_encounters(*this, options.encounterData),
      m_persons(*this, options.conversationData),
      m_missions(*this, store, options.missionData),
      m_shops(*this, store, options.shopData),
      m_housing(*this, store, options.housingData),
      m_fishing(*this, store, options.fishingData),
      m_storageShed(*this, store, options.itemCatalog, options.housingData),
      m_tradingPost(*this, store, options.itemCatalog),
      m_territory(*this, store, options.territoryData),
      m_mounts(*this, store),
      m_travelNetwork(*this, store),
      m_mutators(*this),
      m_guard(*this),
      m_presets(*this, project_presets()),
      m_instances(*this, store, options.gameModes) {
    m_mutators.load(m_options.soloTuningPath);
    if (!m_options.soloTuningPath.empty()) {
        std::string tuningError;
        if (load_solo_tuning(m_options.soloTuningPath, m_soloTuning, tuningError)) {
            log::write("world: solo tuning loaded from %s (preset=%s)", m_options.soloTuningPath.c_str(), m_soloTuning.preset.c_str());
        } else {
            log::write("world: could not load solo tuning from %s (%s): using vanilla defaults",
                       m_options.soloTuningPath.c_str(), tuningError.c_str());
            m_soloTuning = solo_tuning_preset("vanilla");
        }
    }
    m_random = options.randomSeed;
    m_quests.set_pois(options.poiData);
    m_factions.set_pois(options.poiData);
    m_quests.set_triggers(options.triggerData);
    // Phase 16: automatic blocked-step chain bridge for full-catalog worlds.
    if (options.questData != nullptr && options.questData->loaded() && options.conversationData != nullptr
        && options.conversationData->loaded() && options.itemCatalog != nullptr && options.itemCatalog->loaded()
        && options.poiData != nullptr && options.poiData->loaded()) {
        QuestSupport support(*this);
        m_quests.set_blocked_achievement_bridge(support.blocked_achievement_bridge());
    }
}

World::~World() {
    stop_thread();
}

void World::post(Task task) {
    std::lock_guard lock(m_mutex);
    m_tasks.push_back(std::move(task));
}

void World::run(Task& task, const char* kind) {
    // One bad task must not stop the world thread: all sessions are on it.
    try {
        task(*this);
    } catch (const std::exception& error) {
        log::write("world: a %s stopped with an exception: %s", kind, error.what());
    } catch (...) {
        log::write("world: a %s stopped with an unknown exception", kind);
    }
}

void World::tick() {
    m_thread = std::this_thread::get_id();
    // The real time of the tick: a measurement, not a time of the world.
    const LoadTimer timer(m_load.worldTick);
    std::vector<Task> tasks;
    {
        std::lock_guard lock(m_mutex);
        tasks.swap(m_tasks);
    }
    for (Task& task : tasks) {
        run(task, "task");
    }
    // The timers that are due now. A timer that one of them adds waits for the next tick, so
    // that a timer with no delay cannot keep the tick in a loop.
    const WorldClock::time_point now = m_clock.now();
    std::vector<Task> due;
    const auto end = m_timers.upper_bound(now);
    for (auto timer = m_timers.begin(); timer != end; ++timer) {
        due.push_back(std::move(timer->second));
    }
    m_timers.erase(m_timers.begin(), end);
    for (Task& task : due) {
        run(task, "timer");
    }
    // The tiles of the navigation data that are ready, and the path searches of this tick. Then
    // the spawn point rule and the behavior of the creatures, on the world clock.
    try {
        m_navigation.tick();
        // Stage DG2: the navigation of each own level.
        m_levels.tick();
        // The world time before the creatures (stage 2.2): a phase change scans the points with a time constraint in this tick.
        m_worldTime.tick();
        m_duels.tick();
        m_creatures.tick();
        m_health.tick();
        m_statuses.tick();
        m_runes.tick();
        m_passives.tick();
        m_abilities.tick();
        m_stamina.tick();
        m_spells.tick();
        m_projectiles.tick();
        // The server children of the placements near the characters (stage 2.5b).
        m_interactions.tick();
        // The claims of the chests whose reset time came (stage 3.5b.1).
        m_chests.tick();
        // The bags of the store at the first tick, and the bags whose end came (stage 3.5b.2).
        m_lootBags.tick();
        // The depleted nodes of the store at the first tick, and the nodes whose respawn came (stage 3.6a).
        m_gathering.tick();
        // The characters whose items or place changed: their possession, equip, and place tasks (stage 1.8c; one look each).
        m_quests.tick();
        // Stage QG5a: the characters that moved: their proximity quest objects (one look each, the cells near them).
        m_questObjects.tick();
        // Stage QG5c2: the encounters: the queued deaths and gathers, the due list, the placements near the characters, the participants.
        m_encounters.tick();
        // Phase 21J: server-scheduled solo-scaled Corrupted Breaches.
        m_breaches.tick();
        // Phase 21J Part B: opt-in server-scheduled solo-scaled Settlement Defense Invasions.
        m_invasions.tick();
        // The characters with a person conversation whose bits changed: the presence of the person (stage 2.5c; one look each).
        m_persons.tick();
        // Stage DG1: the member rows of an earlier start at the first tick (a backend stop ends each instance).
        m_instances.tick();
        // Phase 17A: pending open-world PvP flag transitions.
        m_factions.tick();
        // Phase 18D: the Herihor CE stand-in copies of Challenging Pharaoh task 38.
        tick_ce_stand_ins();
        // Phase 20E-2: totem healing and the gaze of Medusa.
        tick_creature_specials();
    } catch (const std::exception& error) {
        log::write("world: the creature system stopped with an exception: %s", error.what());
    }
    save_due_positions();
}

void World::after(std::chrono::milliseconds delay, Task task) {
    m_timers.emplace(m_clock.now() + delay, std::move(task));
}

void World::start_thread(std::chrono::milliseconds period) {
    if (m_running.exchange(true)) {
        return;
    }
    if (m_worker.joinable()) {
        m_worker.join(); // A worker that one of its tasks stopped.
    }
    m_worker = std::thread([this, period] {
        while (m_running) {
            tick();
            std::this_thread::sleep_for(period);
        }
        release_thread();
    });
}

void World::stop_thread() {
    m_running = false;
    // A task of the worker can ask for the stop: the worker then ends after its tick, and it
    // cannot wait for itself. A different thread, and the destructor, wait for a worker that
    // did not get its join, also when the run flag is off already.
    if (m_worker.joinable() && m_worker.get_id() != std::this_thread::get_id()) {
        m_worker.join();
    }
}

void World::release_thread() {
    // Only the thread that is the owner gives the world away: a different thread can be the
    // owner already.
    std::thread::id owner = std::this_thread::get_id();
    m_thread.compare_exchange_strong(owner, std::thread::id{});
}

void World::forget_thread() {
    m_thread = std::thread::id{};
}

state::AppearanceIndexes World::appearance_of(const state::Character& character) const {
    if (character.creationParams.empty()) {
        log::write("world: character %s has no creation data: default appearance", character.characterId.c_str());
        return state::kDefaultAppearance;
    }
    const auto creationData = state::read_creation_data(character.creationParams);
    if (!creationData) {
        log::write("world: the creation data of character %s did not parse: default appearance",
                   character.characterId.c_str());
        return state::kDefaultAppearance;
    }
    const auto indexes = m_appearanceTables.indexes(creationData->appearance);
    if (!indexes) {
        log::write("world: no appearance tables: character %s gets the default appearance",
                   character.characterId.c_str());
        return state::kDefaultAppearance;
    }
    std::string text;
    for (const std::uint8_t index : *indexes) {
        text += " " + std::to_string(index);
    }
    log::write("world: appearance of character %s:%s", character.characterId.c_str(), text.c_str());
    return *indexes;
}

Entity& World::make_entity(const state::Character& character) {
    const ActorId actor = m_ids.next(ActorKind::playerCharacter);
    Entity& entity = m_entities[entity_group_id(actor)];
    entity.id = entity_group_id(actor);
    entity.actor = actor;
    entity.kind = EntityKind::player;
    entity.characterId = character.characterId;
    entity.personaId = character.personaId;
    entity.ftueCompleted = character.ftueCompleted;
    entity.archetype = character.archetype;
    entity.name = character.name;
    if (character.position && valid_position(*character.position)) {
        entity.position = *character.position;
        entity.positionEstimated = true;
        entity.savedPosition = *character.position;
    } else {
        entity.position = kDefaultSpawn;
    }
    entity.appearance = appearance_of(character);
    m_inventory.load(entity);
    // Stage B: the gear that the character has counts as collected transmog appearances (also starter gear and older characters).
    (void)m_inventory.record_transmog_unlocks_of_holdings(entity.characterId);
    m_progress.load(entity);
    // Stage B: the rested experience pool, with the accrual of the time offline after a logout in a settlement.
    m_progress.accrue_rested_on_entry(entity);
    entity.attributes.freeRespec = m_soloTuning.freeFastTravelAndRespec;
    m_skills.load(entity);
    // Phase 20F-2: equipped player title for SocialReplicatedState (4176).
    const std::string equippedTitle = m_store.equipped_title(entity.characterId);
    entity.equippedTitleCrc = equippedTitle.empty() ? 0U : title_id_crc(equippedTitle);
    // Phase 21C: persisted friends, incoming friend invites, and block list for SocialReplicatedState (4176).
    entity.friends = m_store.friends(entity.characterId);
    entity.friendInvites = m_store.incoming_friend_invites(entity.characterId);
    entity.blockedCharacters = m_store.blocked_characters(entity.characterId);
    // Stage QG7: the faction, before the quests (their gates read it).
    m_factions.load(entity);
    m_abilities.entered(entity);
    // The statuses, the item cooldowns, the charge, and the values of the equipment (stages 1.3b and 3.3b-S1): the gear
    // values need the statuses, and the gear refresh gives the statuses of the items again.
    m_statuses.entered(entity);
    m_consumables.entered(entity);
    m_runes.entered(entity);
    m_gear.refresh(entity);
    // The stamina (stage 3.4f-B): each world entry starts with the full stamina, as the health; the client starts full too.
    m_stamina.entered(entity);
    const Revision revision = ++m_revision;
    entity.positionRevision = revision;
    for (const ComponentKey key : kAllComponents) {
        entity.changed[key] = revision;
    }
    for (const ComponentKey key : kEnteredComponents) {
        entity.changed[key] = revision;
    }
    m_characters[entity.characterId] = entity.id;
    m_index.insert(entity.id, entity.space, entity.position);
    // The entitlements and the achievements of the DLC (stage 1.1b), before the first record: the client reads the
    // expansion of the character before its level window and its mastery tree. After the insert of the entity: the
    // reward item of a DLC pack goes into the bag of the entity.
    m_ownership.entered(entity);
    // The loot claims of the character on the chests (stage 3.5b.1): its rows, and its LootTracker.
    m_chests.entered(entity);
    // The states of the loot bags of the character (stage 3.5b.2): its LootTracker entries and its storage map.
    m_lootBags.entered(entity);
    // The cooldowns of the recipes of the character (stage 3.7b): its rows with an active window, and its Crafting state.
    m_crafting.entered(entity);
    // The quests of the character (stage 1.8a), after its achievement bits: its saved quests, its timers, its pending one-time grants
    // (the start objective of a new character). Their states go to the client after the first 2709 of its session.
    m_quests.entered(entity);
    // Stage QG6a: the town entries of the character and the destinations of its missions (after its quests).
    m_missions.entered(entity);
    m_shops.entered(entity);
    m_housing.entered(entity);
    m_companies.on_enter(entity);
    m_fishing.entered(entity);
    m_seasons.entered(entity);
    log::write("world: entity %016llx (actor %s) of character %s (%s) at %.2f %.2f %.2f",
               static_cast<unsigned long long>(entity.id),
               actor_text(entity.actor).c_str(),
               entity.characterId.c_str(),
               entity.name.c_str(),
               entity.position.x,
               entity.position.y,
               entity.position.z);
    return entity;
}

bool World::in_settlement(const Entity& entity) const {
    if (entity.space != kMainSpace) {
        return false;
    }
    const float x = entity.position.x;
    const float y = entity.position.y;
    // The settlement shapes of the points of interest (tags such as Windsward_Settlement_01), without the corrupted settlement.
    if (const gamedata::PoiData* pois = m_options.poiData; pois != nullptr && pois->loaded()) {
        for (const gamedata::Poi* poi : pois->at(x, y)) {
            for (std::string tag : poi->tags) {
                std::transform(tag.begin(), tag.end(), tag.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                constexpr std::string_view kSuffix = "_settlement_01";
                if (tag.size() > kSuffix.size() && tag.compare(tag.size() - kSuffix.size(), kSuffix.size(), kSuffix) == 0
                    && tag.find("corrupted") == std::string::npos) {
                    return true;
                }
            }
        }
    }
    // The house plots of the settlements (housing-data.json): a place within 60 m of a plot of a settlement is in that settlement.
    if (const gamedata::HousingData* housing = m_options.housingData; housing != nullptr && housing->loaded()) {
        constexpr float kPlotRange = 60.0F;
        for (const gamedata::HousePlotRow& plot : housing->plots()) {
            if (std::hypot(plot.posX - x, plot.posY - y) <= kPlotRange) {
                return true;
            }
        }
    }
    return false;
}

void World::record_logout(const Entity& entity) {
    if (entity.kind != EntityKind::player || entity.characterId.empty()) {
        return;
    }
    const std::int64_t now = static_cast<std::int64_t>(m_clock.wall_time_ns(m_clock.now()) / 1000000000ULL);
    const bool sanctuary = in_settlement(entity);
    if (!m_store.set_logout_state(entity.characterId, now, sanctuary)) {
        log::write("world: the logout state of character %s was not saved", entity.characterId.c_str());
    }
}

void World::record_logout_all() {
    for (auto& [id, entity] : m_entities) {
        if (entity.kind == EntityKind::player) {
            record_logout(entity);
        }
    }
}

void World::remove_entity(EntityId id) {
    const auto found = m_entities.find(id);
    if (found == m_entities.end()) {
        return;
    }
    Entity& entity = found->second;
    if (entity.kind == EntityKind::player) {
        m_duels.on_disconnect(entity);
    }
    // Stage DG1 (decision D9) + Phase 17C: a player leaving the world exits any PvP queue and any active instance.
    if (entity.kind == EntityKind::player) {
        m_instances.character_left(entity);
    }
    m_index.erase(id, entity.space, entity.position);
    // The committed interaction of a character ends with its entity (stage 2.5a: the users of the object).
    if (entity.kind == EntityKind::player) {
        // Stage B: the logout time and whether the character is in a settlement (the rested experience accrual).
        record_logout(entity);
        m_interactions.left(entity);
        m_persons.left(entity);
        m_missions.left(entity);
        // The open of a chest ends, and the claims leave the memory (stage 3.5b.1; the rows stay).
        m_chests.left(entity);
        m_lootBags.left(entity);
        // The work of a gather ends (stage 3.6a: a work is not kept over a leave).
        m_gathering.left(entity);
        // The craft batch ends (stage 3.7a: the completed jobs are in the store; the base ended the station use before).
        m_crafting.left(entity);
        // The task index of the character goes (stage 1.8c: its quests stay in the store; its timers end themselves).
        m_quests.left(entity);
        // Stage QG5c2: the character is no participant of an encounter (its link goes with its entity).
        m_encounters.character_left(entity);
        // Phase 21C: refresh online friends' social state when a friend goes offline.
        notify_friends_presence(entity.characterId);
    }
    // Stage QG5c2: a member or a start object of an encounter that a different path removed is done for its instance.
    m_encounters.entity_removed(entity);
    // The auras that follow the entity end with it (stage 3.3b-S2b: no aura stays with no attachment).
    if (entity.kind == EntityKind::creature || entity.kind == EntityKind::player) {
        m_spells.target_left(id);
    }
    if (entity.kind == EntityKind::creature) {
        log::write("world: creature %016llx (%s) removed",
                   static_cast<unsigned long long>(entity.id),
                   entity.creature.kind->id.c_str());
        m_creatures.entity_removed(entity);
        // The external object of its body goes (stage 3.6a: the skinning of a body; a use of it ends at its next check).
        m_interactions.body_removed(entity.id);
        // The entry of its skinned body goes with it (code review of stage 3.6a, finding GA-R1).
        m_gathering.body_removed(entity.id);
        // The projectiles of the creature in the air end with no hit (stage 3.4f-A: the leave of the source).
        m_projectiles.source_left(entity.id);
        // The ground areas of the creature end with it (stage 3.4f-C: the leave of the caster, the rule of a character).
        m_spells.caster_left(entity.id);
    } else if (entity.kind == EntityKind::projectile) {
        // A projectile of a creature (stage 3.4f-A): the projectile system ended its flight before the call.
    } else if (entity.kind == EntityKind::probe) {
        log::write("world: DEVELOPMENT COMMAND: probe entity %016llx removed", static_cast<unsigned long long>(entity.id));
    } else if (entity.kind == EntityKind::object) {
        // A server child (stage 2.5b): the interaction system ended its uses and its grants before the call.
    } else if (entity.kind == EntityKind::spell) {
        m_spells.entity_removed(entity);
    } else if (entity.kind == EntityKind::encounter) {
        // The root of an encounter (stage QG5c2): the encounter system ended its instance before the call.
    } else {
        // The spells of the character end (a cancel: stage 3.3b-S2a). Their entities go away before the entity of the caster.
        m_spells.caster_left(entity.id);
        // The projectiles of the character end with no hit (stage 3.3b-S3).
        m_projectiles.caster_left(entity.id);
        log::write("world: entity %016llx of character %s removed",
                   static_cast<unsigned long long>(entity.id),
                   entity.characterId.c_str());
        // The activation of a heart rune ends with no explosion (finding F4 of the review of stage 1.3b), and the statuses
        // of the gear end (the next entry gives them again from the items). The other statuses stay with the character.
        m_runes.left(found->second);
        // The auras that give the character their statuses take them back while the entity is here (code review of stage
        // 3.3b-S2b, finding F6).
        m_spells.member_left(found->second);
        // The statuses of the rules near the character end: the next entry evaluates them again (stage 3.3b-S5).
        m_passives.left(found->second);
        m_statuses.left(found->second);
        // A dodge of the character ends (stage 3.4f-B): a payment before its mark is cancelled.
        m_stamina.interrupted(entity.characterId, "the character left the world");
        m_characters.erase(entity.characterId);
    }
    m_dirtyPositions.erase(id);
    if (entity.owner != 0) {
        m_owned.erase(entity.owner);
    }
    m_entities.erase(found);
    ++m_revision;
}

void World::damage_dealt(SessionId session, const DamageDealt& damage) {
    if (const auto owned = m_owned.find(session); owned != m_owned.end()) {
        if (const Entity* entity = find(owned->second); entity != nullptr) {
            m_mounts.on_combat_event(entity->characterId, "damage_dealt");
        }
    }
    const auto sink = m_sinks.find(session);
    if (sink != m_sinks.end() && sink->second != nullptr) {
        sink->second->damage_dealt(damage);
    }
}

void World::healed_player(SessionId session, EntityId target, float amount) {
    const auto sink = m_sinks.find(session);
    if (sink != m_sinks.end() && sink->second != nullptr) {
        sink->second->healed_player(target, amount);
    }
}

void World::interaction_cancelled(SessionId session) {
    const auto sink = m_sinks.find(session);
    if (sink != m_sinks.end() && sink->second != nullptr) {
        sink->second->interaction_cancelled();
    }
}

Entity* World::find_online_character_by_id_or_name(std::string_view key) {
    if (key.empty()) {
        return nullptr;
    }
    if (Entity* exact = find_character(std::string(key));
        exact != nullptr && exact->kind == EntityKind::player && exact->owner != 0) {
        return exact;
    }
    for (const auto& [sessionId, entityId] : m_owned) {
        Entity* e = find(entityId);
        if (e == nullptr || e->kind != EntityKind::player || e->owner != sessionId) {
            continue;
        }
        if (e->name.size() == key.size()) {
            bool match = true;
            for (std::size_t i = 0; i < key.size(); ++i) {
                if (std::tolower(static_cast<unsigned char>(e->name[i]))
                    != std::tolower(static_cast<unsigned char>(key[i]))) {
                    match = false;
                    break;
                }
            }
            if (match) {
                return e;
            }
        }
    }
    return nullptr;
}

SessionSink* World::sink_for_character(const std::string& characterId) {
    Entity* entity = find_character(characterId);
    if (entity == nullptr || entity->owner == 0) {
        return nullptr;
    }
    const auto it = m_sinks.find(entity->owner);
    return it != m_sinks.end() ? it->second : nullptr;
}

std::size_t World::relay_public_chat(SessionId session, std::uint32_t channel, const std::string& text) {
    constexpr std::uint32_t area = 0;
    constexpr std::uint32_t global = 2;
    constexpr std::uint32_t company = 3;
    constexpr std::uint32_t group = 7;
    constexpr std::uint32_t recruitment = 14;
    constexpr std::uint32_t faction = 17;
    if ((channel != area && channel != global && channel != company && channel != group && channel != recruitment && channel != faction)
        || text.empty()) {
        return 0;
    }
    const auto source = m_owned.find(session);
    const Entity* sender = source != m_owned.end() ? find(source->second) : nullptr;
    if (sender == nullptr || sender->kind != EntityKind::player || sender->characterId.empty() || sender->owner != session) {
        return 0;
    }
    // Phase 21H: company chat (channel 3) routes to online members of the sender's company.
    const Company* senderCompany = channel == company ? m_companies.find_by_member(sender->characterId) : nullptr;
    if (channel == company && senderCompany == nullptr) {
        return 0;
    }
    const std::uint8_t senderFaction = sender->faction.faction;
    if (channel == faction && senderFaction == 0U) {
        return 0;
    }
    const std::uint64_t senderGroup = sender->groupId != 0ULL ? sender->groupId : (sender->gameModeMembership ? sender->gameModeMembership->group : 0ULL);
    if (channel == group && senderGroup == 0ULL) {
        return 0;
    }
    const std::string senderId = sender->characterId;
    const std::string senderName = sender->name;
    const auto senderSpace = sender->space;
    const state::WorldPosition origin = sender->position;
    std::size_t count = 0;
    // Only the sessions that own a character: a character with no session (a spawned one) gets nothing.
    std::vector<SessionSink*> receivers;
    for (const auto& [receiverSession, entityId] : m_owned) {
        const auto sink = m_sinks.find(receiverSession);
        if (sink == m_sinks.end() || sink->second == nullptr) {
            continue;
        }
        const Entity* receiver = find(entityId);
        if (receiver == nullptr || receiver->kind != EntityKind::player || receiver->owner != receiverSession) {
            continue;
        }
        if (channel == area && receiverSession != session) {
            if (receiver->space != senderSpace) {
                continue;
            }
            const double dx = static_cast<double>(receiver->position.x) - origin.x;
            const double dy = static_cast<double>(receiver->position.y) - origin.y;
            const double dz = static_cast<double>(receiver->position.z) - origin.z;
            const double limit = static_cast<double>(kChatAreaRange);
            if (!(dx * dx + dy * dy + dz * dz <= limit * limit)) {
                continue;
            }
        } else if (channel == faction) {
            if (receiver->faction.faction != senderFaction) {
                continue;
            }
        } else if (channel == group) {
            const std::uint64_t recvGroup = receiver->groupId != 0ULL ? receiver->groupId : (receiver->gameModeMembership ? receiver->gameModeMembership->group : 0ULL);
            if (recvGroup != senderGroup) {
                continue;
            }
        } else if (channel == company) {
            if (!m_companies.same_company(senderId, receiver->characterId)) {
                continue;
            }
        }
        if (receiverSession != session && m_store.is_blocked(receiver->characterId, senderId)) {
            continue;
        }
        receivers.push_back(sink->second);
    }
    for (SessionSink* sink : receivers) {
        sink->public_chat(senderId, senderName, channel, text);
        ++count;
    }
    return count;
}

void World::notify_guild_updated(const std::vector<std::string>& characterIds, const std::array<std::uint8_t, 16>& guildUuid) {
    for (const std::string& cid : characterIds) {
        const Entity* e = find_character(cid);
        if (e == nullptr || e->owner == 0U) continue;
        if (const auto it = m_sinks.find(e->owner); it != m_sinks.end() && it->second != nullptr) {
            it->second->guild_data_updated(guildUuid);
        }
    }
}

void World::notify_guild_kicked(const std::string& characterId) {
    const Entity* e = find_character(characterId);
    if (e == nullptr || e->owner == 0U) return;
    if (const auto it = m_sinks.find(e->owner); it != m_sinks.end() && it->second != nullptr) {
        it->second->guild_kicked();
    }
}

bool World::relay_whisper(SessionId session, const std::string& recipientName, const std::string& text) {
    if (recipientName.empty() || text.empty()) {
        return false;
    }
    const auto source = m_owned.find(session);
    const Entity* sender = source != m_owned.end() ? find(source->second) : nullptr;
    if (sender == nullptr || sender->kind != EntityKind::player || sender->characterId.empty() || sender->owner != session) {
        return false;
    }
    const auto senderSinkIt = m_sinks.find(session);
    SessionSink* senderSink = senderSinkIt != m_sinks.end() ? senderSinkIt->second : nullptr;

    auto eq_ci = [](std::string_view a, std::string_view b) -> bool {
        if (a.size() != b.size()) {
            return false;
        }
        for (std::size_t i = 0; i < a.size(); ++i) {
            const unsigned char ca = static_cast<unsigned char>(a[i]);
            const unsigned char cb = static_cast<unsigned char>(b[i]);
            const unsigned char la = (ca >= 'A' && ca <= 'Z') ? static_cast<unsigned char>(ca + 32) : ca;
            const unsigned char lb = (cb >= 'A' && cb <= 'Z') ? static_cast<unsigned char>(cb + 32) : cb;
            if (la != lb) {
                return false;
            }
        }
        return true;
    };

    SessionId receiverSession = 0;
    const Entity* receiver = nullptr;
    SessionSink* receiverSink = nullptr;
    for (const auto& [candSession, entityId] : m_owned) {
        const Entity* cand = find(entityId);
        if (cand == nullptr || cand->kind != EntityKind::player || cand->owner != candSession) {
            continue;
        }
        if (eq_ci(cand->name, recipientName)) {
            const auto sinkIt = m_sinks.find(candSession);
            if (sinkIt != m_sinks.end() && sinkIt->second != nullptr) {
                receiverSession = candSession;
                receiver = cand;
                receiverSink = sinkIt->second;
                break;
            }
        }
    }

    if (receiver == nullptr || receiverSink == nullptr) {
        if (senderSink != nullptr) {
            senderSink->system_chat_error("Player is offline or does not exist: " + recipientName, recipientName);
        }
        return false;
    }

    if (receiverSession != session && m_store.are_blocked_either_way(sender->characterId, receiver->characterId)) {
        if (senderSink != nullptr) {
            senderSink->system_chat_error("Unable to whisper player: " + receiver->name, receiver->name);
        }
        return false;
    }

    const std::string senderId = sender->characterId;
    const std::string senderName = sender->name;
    const std::string exactRecipient = receiver->name;
    if (senderSink != nullptr) {
        senderSink->whisper_chat(senderId, senderName, exactRecipient, text);
    }
    if (receiverSession != session) {
        receiverSink->whisper_chat(senderId, senderName, exactRecipient, text);
    }
    return true;
}

bool World::set_equipped_title(const std::string& characterId, const std::string& titleId) {
    const auto atMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::system_clock::now().time_since_epoch())
                          .count();
    if (!m_store.set_equipped_title(characterId, titleId, static_cast<std::int64_t>(atMs))) {
        return false;
    }
    if (Entity* entity = find_character(characterId); entity != nullptr) {
        entity->equippedTitleCrc = titleId.empty() ? 0U : title_id_crc(titleId);
        touch(entity->id, ComponentKey::social);
    }
    return true;
}

bool World::is_character_online(const std::string& characterId) const {
    if (characterId.empty()) {
        return false;
    }
    for (const auto& [sessionId, entityId] : m_owned) {
        const auto it = m_entities.find(entityId);
        const Entity* entity = it != m_entities.end() ? &it->second : nullptr;
        if (entity != nullptr && entity->kind == EntityKind::player && entity->owner == sessionId
            && entity->characterId == characterId) {
            return true;
        }
    }
    return false;
}

std::vector<std::string> World::online_character_ids() const {
    std::vector<std::string> out;
    for (const auto& [sessionId, entityId] : m_owned) {
        const auto it = m_entities.find(entityId);
        const Entity* entity = it != m_entities.end() ? &it->second : nullptr;
        if (entity != nullptr && entity->kind == EntityKind::player && entity->owner == sessionId && !entity->characterId.empty()) {
            out.push_back(entity->characterId);
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::vector<World::FriendStatusEntry> World::friends_with_status(const std::string& characterId) {
    std::vector<FriendStatusEntry> out;
    for (const std::string& friendId : m_store.friends(characterId)) {
        FriendStatusEntry entry;
        entry.characterId = friendId;
        entry.online = is_character_online(friendId);
        if (const Entity* entity = find_character(friendId); entity != nullptr) {
            entry.characterName = entity->name;
        } else if (const auto storedName = m_store.character_name_by_id(friendId); storedName) {
            entry.characterName = *storedName;
        }
        out.push_back(std::move(entry));
    }
    return out;
}

void World::refresh_social_state(const std::string& characterId) {
    if (Entity* entity = find_character(characterId); entity != nullptr) {
        entity->friends = m_store.friends(characterId);
        entity->friendInvites = m_store.incoming_friend_invites(characterId);
        entity->blockedCharacters = m_store.blocked_characters(characterId);
        touch(entity->id, ComponentKey::social);
    }
}

void World::notify_friends_presence(const std::string& characterId) {
    if (characterId.empty()) {
        return;
    }
    for (const std::string& friendId : m_store.friends(characterId)) {
        if (Entity* friendEntity = find_character(friendId); friendEntity != nullptr) {
            touch(friendEntity->id, ComponentKey::social);
        }
    }
}

World::SocialActionResult World::request_friend_status_change(const std::string& actorCharacterId, std::uint32_t statusChange,
                                                              const std::string& targetCharacterId) {
    if (actorCharacterId.empty() || targetCharacterId.empty() || actorCharacterId == targetCharacterId) {
        return {false, 4U, "Invalid friend target"};
    }
    if (!m_store.character_name_by_id(targetCharacterId).has_value() && find_character(targetCharacterId) == nullptr) {
        return {false, 1U, "Player not found"};
    }
    const auto atMs = static_cast<std::int64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count());

    // Marked constants matching server/rep/social_messages.h (0=send, 1=accept, 2=reject, 3=cancel, 4=remove).
    if (statusChange == 0U) {
        if (m_store.are_blocked_either_way(actorCharacterId, targetCharacterId)) {
            return {false, 2U, "Player is blocked"};
        }
        const auto existingFriends = m_store.friends(actorCharacterId);
        if (std::find(existingFriends.begin(), existingFriends.end(), targetCharacterId) != existingFriends.end()) {
            return {true, 0U, {}};
        }
        if (existingFriends.size() >= state::Store::kMaxFriendsPerCharacter) {
            return {false, 3U, "Friend list is full"};
        }
        // If target already invited actor, accept immediately into mutual friendship.
        const auto incoming = m_store.incoming_friend_invites(actorCharacterId);
        if (std::find(incoming.begin(), incoming.end(), targetCharacterId) != incoming.end()) {
            if (!m_store.add_friendship(actorCharacterId, targetCharacterId, atMs)) {
                return {false, 4U, "Could not add friend"};
            }
        } else {
            const auto outgoing = m_store.outgoing_friend_invites(actorCharacterId);
            if (outgoing.size() >= state::Store::kMaxFriendInvitesPerCharacter) {
                return {false, 3U, "Too many pending friend invites"};
            }
            if (!m_store.add_friend_invite(actorCharacterId, targetCharacterId, atMs)) {
                return {false, 4U, "Could not send friend invite"};
            }
        }
    } else if (statusChange == 1U) {
        if (m_store.are_blocked_either_way(actorCharacterId, targetCharacterId)) {
            return {false, 2U, "Player is blocked"};
        }
        const auto incoming = m_store.incoming_friend_invites(actorCharacterId);
        if (std::find(incoming.begin(), incoming.end(), targetCharacterId) == incoming.end()) {
            return {false, 4U, "No pending friend invite"};
        }
        if (m_store.friends(actorCharacterId).size() >= state::Store::kMaxFriendsPerCharacter) {
            return {false, 3U, "Friend list is full"};
        }
        if (!m_store.add_friendship(actorCharacterId, targetCharacterId, atMs)) {
            return {false, 4U, "Could not accept friend invite"};
        }
    } else if (statusChange == 2U) {
        (void)m_store.remove_friend_invite(targetCharacterId, actorCharacterId);
    } else if (statusChange == 3U) {
        (void)m_store.remove_friend_invite(actorCharacterId, targetCharacterId);
    } else if (statusChange == 4U) {
        (void)m_store.remove_friendship(actorCharacterId, targetCharacterId);
    } else {
        return {false, 4U, "Unknown friend action"};
    }

    refresh_social_state(actorCharacterId);
    refresh_social_state(targetCharacterId);
    return {true, 0U, {}};
}

World::SocialActionResult World::set_social_block(const std::string& actorCharacterId, const std::string& targetCharacterId) {
    if (actorCharacterId.empty() || targetCharacterId.empty() || actorCharacterId == targetCharacterId) {
        return {false, 4U, "Invalid block target"};
    }
    if (m_store.blocked_characters(actorCharacterId).size() >= state::Store::kMaxBlocksPerCharacter
        && !m_store.is_blocked(actorCharacterId, targetCharacterId)) {
        return {false, 3U, "Block list is full"};
    }
    const auto atMs = static_cast<std::int64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count());
    if (!m_store.add_block(actorCharacterId, targetCharacterId, atMs)) {
        return {false, 4U, "Could not block player"};
    }
    refresh_social_state(actorCharacterId);
    refresh_social_state(targetCharacterId);
    return {true, 0U, {}};
}

World::SocialActionResult World::clear_social_block(const std::string& actorCharacterId, const std::string& targetCharacterId) {
    if (actorCharacterId.empty() || targetCharacterId.empty()) {
        return {false, 4U, "Invalid unblock target"};
    }
    (void)m_store.remove_block(actorCharacterId, targetCharacterId);
    refresh_social_state(actorCharacterId);
    return {true, 0U, {}};
}

bool World::clear_all_social_blocks(const std::string& actorCharacterId) {
    if (!m_store.clear_blocks(actorCharacterId)) {
        return false;
    }
    refresh_social_state(actorCharacterId);
    return true;
}

bool World::remove_all_friends(const std::string& actorCharacterId) {
    const auto previousFriends = m_store.friends(actorCharacterId);
    if (!m_store.clear_friends(actorCharacterId)) {
        return false;
    }
    refresh_social_state(actorCharacterId);
    for (const std::string& otherId : previousFriends) {
        refresh_social_state(otherId);
    }
    return true;
}

bool World::remove_all_friend_invites(const std::string& actorCharacterId) {
    const auto incoming = m_store.incoming_friend_invites(actorCharacterId);
    const auto outgoing = m_store.outgoing_friend_invites(actorCharacterId);
    if (!m_store.clear_friend_invites(actorCharacterId)) {
        return false;
    }
    refresh_social_state(actorCharacterId);
    for (const std::string& otherId : incoming) {
        refresh_social_state(otherId);
    }
    for (const std::string& otherId : outgoing) {
        refresh_social_state(otherId);
    }
    return true;
}

void World::notify_title_unlock(Entity& entity, std::string_view achievementId) {
    if (!is_title_achievement(achievementId)) {
        return;
    }
    const std::uint32_t crc = title_id_crc(achievementId);
    if (crc == 0U) {
        return;
    }
    if (std::find(entity.newTitleCrcs.begin(), entity.newTitleCrcs.end(), crc) == entity.newTitleCrcs.end()) {
        entity.newTitleCrcs.push_back(crc);
    }
    if (entity.owner != 0) {
        const auto sink = m_sinks.find(entity.owner);
        if (sink != m_sinks.end() && sink->second != nullptr) {
            sink->second->title_unlocked(crc);
        }
    }
}

void World::notify_achievement_unlock(Entity& entity, std::string_view achievementId) {
    if (achievementId.empty()) {
        return;
    }
    const std::uint32_t crc = gamedata::quest_crc(achievementId);
    if (crc != 0U) {
        if (std::find(entity.pendingAchievementCrcs.begin(), entity.pendingAchievementCrcs.end(), crc)
            == entity.pendingAchievementCrcs.end()) {
            entity.pendingAchievementCrcs.push_back(crc);
        }
        if (entity.owner != 0) {
            const auto sink = m_sinks.find(entity.owner);
            if (sink != m_sinks.end() && sink->second != nullptr) {
                sink->second->meta_achievements_unlocked({crc});
            }
        }
    }
    notify_title_unlock(entity, achievementId);
}

void World::whisper(SessionId session, std::uint32_t whisperCrc) {
    const auto sink = m_sinks.find(session);
    if (sink != m_sinks.end() && sink->second != nullptr) {
        sink->second->whisper(whisperCrc);
    }
}

void World::quick_course_ended(SessionId session, std::uint32_t courseCrc, bool succeeded) {
    const auto sink = m_sinks.find(session);
    if (sink != m_sinks.end() && sink->second != nullptr) {
        sink->second->quick_course_ended(courseCrc, succeeded);
    }
}

void World::dungeon_result(SessionId session, std::uint64_t target, std::uint64_t entity, std::uint32_t result) {
    const auto sink = m_sinks.find(session);
    if (sink != m_sinks.end() && sink->second != nullptr) {
        sink->second->dungeon_result(target, entity, result);
    }
}

void World::damage_taken(SessionId session, const DamageTaken& damage) {
    if (const auto owned = m_owned.find(session); owned != m_owned.end()) {
        if (const Entity* entity = find(owned->second); entity != nullptr) {
            m_mounts.on_combat_event(entity->characterId, "damage_taken");
        }
    }
    const auto sink = m_sinks.find(session);
    if (sink != m_sinks.end() && sink->second != nullptr) {
        sink->second->damage_taken(damage);
    }
}

void World::died(SessionId session, float respawnSeconds) {
    const auto sink = m_sinks.find(session);
    if (sink != m_sinks.end() && sink->second != nullptr) {
        sink->second->died(respawnSeconds);
    }
}

std::optional<bool> World::auto_pin(const Entity& entity, std::uint8_t type) const {
    const auto sink = entity.owner != 0 ? m_sinks.find(entity.owner) : m_sinks.end();
    return sink != m_sinks.end() && sink->second != nullptr ? sink->second->auto_pin(type) : std::nullopt;
}

bool World::development_message(const std::string& characterId, std::uint32_t type, const std::vector<std::uint8_t>& body) {
    const Entity* entity = find_character(characterId);
    const auto sink = entity != nullptr && entity->owner != 0 ? m_sinks.find(entity->owner) : m_sinks.end();
    if (sink == m_sinks.end() || sink->second == nullptr) {
        return false;
    }
    sink->second->development_message(type, body);
    return true;
}

EnterResult World::enter(SessionId session,
                         SessionSink& sink,
                         const std::string& characterId,
                         const std::string& personaId) {
    EnterResult result;
    // Stage DG1: the member rows of an earlier start go first: the row of the character has its return place. Code review of stage DG1,
    // finding DG1R-R5: a character whose exit rows still wait for the database does not enter (a later save could be undone by its row).
    m_instances.recover();
    if (m_instances.exit_pending(characterId)) {
        log::write("world: character %s does not enter: the exit rows of its departure from an instance wait for the database",
                   characterId.c_str());
        result.error = EnterError::unknownCharacter;
        return result;
    }
    const auto character = m_store.find_character(characterId);
    if (!character) {
        log::write("world: no character %s in the store: session s%u does not enter", characterId.c_str(), session);
        result.error = EnterError::unknownCharacter;
        return result;
    }
    if (character->personaId != personaId) {
        log::write("world: character %s is not a character of account %s: session s%u does not enter",
                   characterId.c_str(),
                   personaId.c_str(),
                   session);
        result.error = EnterError::wrongAccount;
        return result;
    }
    Entity* entity = find_character(characterId);
    if (entity == nullptr) {
        entity = &make_entity(*character);
        // A character that comes into the world: no creature takes it while its client shows the loading screen, and for some time after it.
        m_creatures.behavior().shelter(*entity, true);
    } else if (entity->owner != 0 && entity->owner != session) {
        // A character is in one session at most: the newer session wins. The entity stays
        // with its position, and the row gets the newest position before the change of the
        // owner.
        result.replaced = entity->owner;
        save_position(*entity, 0.0F);
        log::write("world: character %s is in session s%u: that session loses it, and session s%u gets its entity",
                   characterId.c_str(),
                   result.replaced,
                   session);
        m_owned.erase(result.replaced);
        const auto old = m_sinks.find(result.replaced);
        if (old != m_sinks.end()) {
            SessionSink* oldSink = old->second;
            m_sinks.erase(old);
            oldSink->character_lost(LostCause::replaced);
        }
    }
    entity->owner = session;
    m_owned[session] = entity->id;
    // Stage C1/C2: a character that has not completed the FTUE enters its synthetic ftue_v2 space when enabled.
    // If ftuePrologue was turned off while the character was mid-FTUE, recover them safely onto Windsward beach in kMainSpace.
    if (!character->ftueCompleted && m_soloTuning.ftuePrologue && entity->space == kMainSpace) {
        (void)m_instances.enter_ftue(characterId);
    } else if (!character->ftueCompleted && !m_soloTuning.ftuePrologue && entity->space == kMainSpace
               && Instances::is_ftue_position(entity->position) && [&]() {
                   for (const QuestInstance& quest : entity->quests.active) {
                       if (quest.objective == "01_SoleSurvivor2") {
                           return true;
                       }
                   }
                   for (const state::QuestGrantRow& grant : m_store.list_quest_grants(characterId)) {
                       if (grant.objective == "01_SoleSurvivor2") {
                           return true;
                       }
                   }
                   for (const state::QuestRow& row : m_store.list_quests(characterId)) {
                       if (row.objective == "01_SoleSurvivor2") {
                           return true;
                       }
                   }
                   return false;
               }()) {
        const state::WorldPosition beach{9622.62F, 2306.48F, 40.24F};
        m_index.move(entity->id, entity->space, entity->position, beach);
        entity->position = beach;
        entity->savedPosition = beach;
        (void)m_store.set_character_position(characterId, beach);
        log::write("world: character %s recovered from mid-FTUE position to Windsward beach because ftuePrologue is off",
                   characterId.c_str());
    }
    m_sinks[session] = &sink;
    result.entity = entity;
    // Phase 5E: shrine and inn discovery at the world entry.
    m_travelNetwork.on_world_entry(characterId);
    return result;
}

bool World::leave(SessionId session) {
    m_sinks.erase(session);
    const auto owned = m_owned.find(session);
    if (owned == m_owned.end()) {
        return false;
    }
    const EntityId id = owned->second;
    m_owned.erase(owned);
    Entity* entity = find(id);
    if (entity == nullptr || entity->owner != session) {
        return false;
    }
    // The sequence of the basic attacks of the character goes away with its entity (stage 3.3b-M1).
    m_combat.forget_sequence(entity->characterId);
    // Phase 17A: clear PvP damage attribution entries on player leave.
    m_factions.forget_pvp(entity->id);
    // Phase 21D: leave LAN group and clear pending invites on disconnect.
    m_groups.on_disconnect(entity->characterId);
    // Phase 21E: cancel any active P2P trade cleanly on disconnect.
    m_trades.on_disconnect(entity->characterId);
    // Phase 21H: update company member online status on disconnect.
    m_companies.on_disconnect(entity->characterId);
    // Phase 21G part B: despawn any active HouseData entity on disconnect.
    m_housing.on_disconnect(*entity);
    if (entity->life.dead && entity->space == kMainSpace) {
        // A dead character is not dead at its next world entry: its row gets its respawn
        // place, and each world entry starts with the full health (world/health.h). Stage DG1: in an instance the row has the return
        // place (the exit of remove_entity).
        const RespawnPlace respawn = m_health.respawn_place(*entity);
        const std::string mark = log::session_mark(entity->owner, entity->characterId);
        const log::Context context(mark);
        log::write("world: character %s leaves the world dead: its row gets its respawn place (%s)",
                   entity->characterId.c_str(),
                   respawn.name.empty() ? "the place of its death" : respawn.name.c_str());
        place(*entity, respawn.position, true, false);
    }
    save_position(*entity, 0.0F);
    remove_entity(id);
    return true;
}

SpawnError World::spawn_character(const std::string& characterId, const state::WorldPosition& position) {
    if (!valid_position(position)) {
        log::write("world: no entity for character %s: the position is not a position of the world",
                   characterId.c_str());
        return SpawnError::badPosition;
    }
    if (find_character(characterId) != nullptr) {
        return SpawnError::inWorld;
    }
    const auto character = m_store.find_character(characterId);
    if (!character) {
        return SpawnError::unknownCharacter;
    }
    Entity& entity = make_entity(*character);
    m_index.move(entity.id, entity.space, entity.position, position);
    entity.position = position;
    entity.positionEstimated = false;
    log::write("world: entity %016llx of character %s has no session, position %.2f %.2f %.2f",
               static_cast<unsigned long long>(entity.id),
               characterId.c_str(),
               position.x,
               position.y,
               position.z);
    return SpawnError::none;
}

bool World::remove_character(const std::string& characterId, LostCause cause) {
    Entity* entity = find_character(characterId);
    if (entity == nullptr) {
        return false;
    }
    const SessionId owner = entity->owner;
    const EntityId id = entity->id;
    if (owner != 0) {
        m_owned.erase(owner);
        entity->owner = 0;
        const auto sink = m_sinks.find(owner);
        if (sink != m_sinks.end()) {
            SessionSink* lost = sink->second;
            m_sinks.erase(sink);
            lost->character_lost(cause);
        }
    }
    m_mounts.on_character_removed(characterId);
    m_guard.removed(characterId);
    remove_entity(id);
    return true;
}

Entity& World::make_creature(const Creature& creature, const state::WorldPosition& position, float health, SpaceId space) {
    const ActorId actor = m_ids.next(ActorKind::otherEntity);
    Entity& entity = m_entities[entity_group_id(actor)];
    entity.id = entity_group_id(actor);
    entity.actor = actor;
    entity.kind = EntityKind::creature;
    entity.space = space;
    entity.creature = creature;
    entity.name = creature.kind->name.empty() ? creature.kind->id : creature.kind->name;
    entity.position = position;
    entity.vitals = Vitals{};
    entity.vitals.health = health;
    entity.vitals.healthMax = health;
    const Revision revision = ++m_revision;
    entity.positionRevision = revision;
    for (const ComponentKey key : kCreatureComponents) {
        entity.changed[key] = revision;
    }
    m_index.insert(entity.id, entity.space, entity.position);
    log::write("world: creature %016llx (actor %s) of the kind %s, level %u, health %.1f, at %.2f %.2f %.2f%s",
               static_cast<unsigned long long>(entity.id),
               actor_text(entity.actor).c_str(),
               creature.kind->id.c_str(),
               creature.level,
               static_cast<double>(health),
               static_cast<double>(position.x),
               static_cast<double>(position.y),
               static_cast<double>(position.z),
               creature.spawnPoint ? " (spawn point)" : " (command)");
    return entity;
}

void World::place_creature(Entity& entity, const state::WorldPosition& position) {
    if (entity.kind != EntityKind::creature || !valid_position(position)) {
        return;
    }
    m_index.move(entity.id, entity.space, entity.position, position);
    entity.position = position;
    entity.positionRevision = ++m_revision;
}

void World::remove_creature(EntityId id) {
    const Entity* entity = find(id);
    if (entity != nullptr && entity->kind == EntityKind::creature) {
        remove_entity(id);
    }
}

Entity* World::make_probe(const ProbeBody& body, const state::WorldPosition& position, std::vector<RawFragment> fragments, SpaceId space) {
    if (!valid_position(position) || !has_space(space)) {
        return nullptr;
    }
    // An actor id of the command (a level placement) must not be the id of an entity of the world.
    if (body.actor && m_entities.count(entity_group_id(*body.actor)) != 0) {
        return nullptr;
    }
    const ActorId actor = body.actor ? *body.actor : m_ids.next(ActorKind::otherEntity);
    Entity& entity = m_entities[entity_group_id(actor)];
    entity.id = entity_group_id(actor);
    entity.actor = actor;
    entity.kind = EntityKind::probe;
    entity.space = space;
    entity.probe = body;
    entity.name = "probe";
    entity.position = position;
    const Revision revision = ++m_revision;
    entity.positionRevision = revision;
    entity.changed[ComponentKey::metadata] = revision;
    for (RawFragment& fragment : fragments) {
        fragment.changed = revision;
    }
    entity.rawFragments = std::move(fragments);
    m_index.insert(entity.id, entity.space, entity.position);
    log::write("world: DEVELOPMENT COMMAND: probe entity %016llx (actor %s) at %.2f %.2f %.2f with %zu fragment(s)",
               static_cast<unsigned long long>(entity.id),
               actor_text(entity.actor).c_str(),
               static_cast<double>(position.x),
               static_cast<double>(position.y),
               static_cast<double>(position.z),
               entity.rawFragments.size());
    return &entity;
}

Entity& World::make_spell(const SpellBody& body, const state::WorldPosition& position, SpaceId space) {
    const ActorId actor = m_ids.next(ActorKind::otherEntity);
    Entity& entity = m_entities[entity_group_id(actor)];
    entity.id = entity_group_id(actor);
    entity.actor = actor;
    entity.kind = EntityKind::spell;
    entity.space = space;
    entity.spell = body;
    entity.name = body.spellId;
    entity.position = position;
    const Revision revision = ++m_revision;
    entity.positionRevision = revision;
    for (const ComponentKey key : kSpellComponents) {
        entity.changed[key] = revision;
    }
    m_lastSpell = revision;
    m_index.insert(entity.id, entity.space, entity.position);
    return entity;
}

Entity& World::make_projectile(const ProjectileBody& body, const state::WorldPosition& position, SpaceId space) {
    const ActorId actor = m_ids.next(ActorKind::otherEntity);
    Entity& entity = m_entities[entity_group_id(actor)];
    entity.id = entity_group_id(actor);
    entity.actor = actor;
    entity.kind = EntityKind::projectile;
    entity.space = space;
    entity.shot = body;
    entity.name = "projectile";
    entity.position = position;
    const Revision revision = ++m_revision;
    entity.positionRevision = revision;
    entity.changed[ComponentKey::metadata] = revision;
    entity.changed[ComponentKey::projectile] = revision;
    m_lastProjectile = revision;
    m_index.insert(entity.id, entity.space, entity.position);
    return entity;
}

void World::remove_projectile(EntityId id) {
    const Entity* entity = find(id);
    if (entity != nullptr && entity->kind == EntityKind::projectile) {
        remove_entity(id);
    }
}

void World::place_projectile(Entity& entity, const state::WorldPosition& position) {
    if (entity.kind != EntityKind::projectile || !valid_position(position)) {
        return;
    }
    m_index.move(entity.id, entity.space, entity.position, position);
    entity.position = position;
}

std::uint16_t World::territory_of(const Entity& entity) const {
    const gamedata::PoiData* data = m_options.poiData;
    // Stage DG1: the territories are areas of the main world: an entity in an instance is in none (research dungeons.md, open problem P6).
    return data != nullptr && data->loaded() && entity.space == kMainSpace ? data->territory_at(entity.position.x, entity.position.y) : 0;
}

std::array<float, 3> World::velocity_of(const Entity& entity) const {
    if (entity.kind != EntityKind::player || m_clock.now() - entity.velocityAt > kVelocityKeep) {
        return {0.0F, 0.0F, 0.0F};
    }
    return entity.velocity;
}

void World::remove_spell(EntityId id) {
    const Entity* entity = find(id);
    if (entity != nullptr && entity->kind == EntityKind::spell) {
        remove_entity(id);
    }
}

void World::place_spell(Entity& entity, const state::WorldPosition& position) {
    if (entity.kind != EntityKind::spell || !valid_position(position)) {
        return;
    }
    if (entity.position.x == position.x && entity.position.y == position.y && entity.position.z == position.z) {
        return;
    }
    m_index.move(entity.id, entity.space, entity.position, position);
    entity.position = position;
    entity.positionRevision = ++m_revision;
}

bool World::friendly(const Entity& a, const Entity& b) const {
    if (a.kind != EntityKind::player || b.kind != EntityKind::player) {
        return false;
    }
    return a.characterId == b.characterId || m_testFriends.contains({a.characterId, b.characterId});
}

bool World::hostile(const Entity& a, const Entity& b) const {
    const auto side = [](const Entity& entity) {
        // 1: a creature; 2: a character or a spell of a character; 0: neither.
        return entity.kind == EntityKind::creature ? 1 : entity.kind == EntityKind::player || entity.kind == EntityKind::spell ? 2 : 0;
    };
    return side(a) != 0 && side(b) != 0 && side(a) != side(b);
}

void World::set_test_friends(const std::string& characterA, const std::string& characterB) {
    m_testFriends.insert({characterA, characterB});
    m_testFriends.insert({characterB, characterA});
}

Entity& World::make_object(const ObjectBody& body, const ActorId& actor, const state::WorldPosition& position) {
    Entity& entity = m_entities[entity_group_id(actor)];
    entity.id = entity_group_id(actor);
    entity.actor = actor;
    entity.kind = EntityKind::object;
    entity.object = body;
    entity.name = "object";
    entity.position = position;
    const Revision revision = ++m_revision;
    entity.positionRevision = revision;
    entity.changed[ComponentKey::metadata] = revision;
    entity.changed[ComponentKey::interact] = revision;
    m_index.insert(entity.id, entity.space, entity.position);
    log::write("world: object entity %016llx (actor %s) of the interaction data, %zu bound(s), at %.2f %.2f %.2f",
               static_cast<unsigned long long>(entity.id), actor_text(entity.actor).c_str(), body.bounds.size(),
               static_cast<double>(position.x), static_cast<double>(position.y), static_cast<double>(position.z));
    return entity;
}

Entity& World::spawn_object(const ObjectBody& body, const state::WorldPosition& position, SpaceId space) {
    const ActorId actor = m_ids.next(ActorKind::otherEntity);
    Entity& entity = m_entities[entity_group_id(actor)];
    entity.id = entity_group_id(actor);
    entity.actor = actor;
    entity.kind = EntityKind::object;
    // Stage QG9a: a server child of an instance (the exit portal) is in the space of its instance.
    entity.space = space;
    entity.object = body;
    entity.name = "object";
    entity.position = position;
    const Revision revision = ++m_revision;
    entity.positionRevision = revision;
    for (const ComponentKey key : {ComponentKey::metadata, ComponentKey::objectPlace, ComponentKey::buildable, ComponentKey::ownership,
                                   ComponentKey::interact}) {
        entity.changed[key] = revision;
    }
    m_index.insert(entity.id, entity.space, entity.position);
    return entity;
}

Entity& World::world_entity() {
    if (Entity* entity = find(m_worldEntity); entity != nullptr) {
        return *entity;
    }
    // The asset of slices/globalgde.dynamicslice (the asset catalog of the supported build; research map.md 2.5, the static read
    // evidence/quests/qg6a/implement/static/landclaim/LANDCLAIM.md section 4).
    ObjectBody body;
    body.asset = {0xF1, 0x85, 0x5F, 0x94, 0x88, 0x94, 0x55, 0xD7, 0xA6, 0xB0, 0xD0, 0x03, 0xEC, 0x27, 0x81, 0x26};
    body.subId = 2;
    body.spawned = true;
    body.world = true;
    Entity& entity = spawn_object(body, state::WorldPosition{0.0F, 0.0F, 0.0F});
    entity.name = "world";
    m_worldEntity = entity.id;
    log::write("world: the world entity %016llx (actor %s, slices/globalgde)", static_cast<unsigned long long>(entity.id),
               actor_text(entity.actor).c_str());
    return entity;
}

void World::remove_object(EntityId id) {
    // Code review of stage QG5c5, finding QG5C5R-R5: the completion claim of an encounter start object goes with it.
    m_gathering.object_removed(id);
    const Entity* entity = find(id);
    if (entity != nullptr && entity->kind == EntityKind::object && entity->object.spawned) {
        remove_entity(id);
    }
}

Entity* World::make_encounter(const EncounterBody& body, const state::WorldPosition& position, SpaceId space) {
    if (!valid_position(position)) {
        return nullptr;
    }
    const ActorId actor = m_ids.next(ActorKind::otherEntity);
    Entity& entity = m_entities[entity_group_id(actor)];
    entity.id = entity_group_id(actor);
    entity.actor = actor;
    entity.kind = EntityKind::encounter;
    // Stage QG9a: the root of an encounter of an instance (an instance recipe) is in the space of its instance.
    entity.space = space;
    entity.encounter = body;
    entity.name = "encounter";
    entity.position = position;
    const Revision revision = ++m_revision;
    entity.positionRevision = revision;
    for (const ComponentKey key : kEncounterComponents) {
        entity.changed[key] = revision;
    }
    m_index.insert(entity.id, entity.space, entity.position);
    return &entity;
}

void World::remove_encounter(EntityId id) {
    const Entity* entity = find(id);
    if (entity != nullptr && entity->kind == EntityKind::encounter) {
        remove_entity(id);
    }
}

bool World::remove_probe(EntityId id) {
    const Entity* entity = find(id);
    if (entity == nullptr || entity->kind != EntityKind::probe) {
        return false;
    }
    remove_entity(id);
    return true;
}

float World::interest_enter(const Entity& entity) const {
    if (entity.kind == EntityKind::projectile) {
        // A projectile of a creature (stage 3.4f-A, a rule of this project): the distance of a character, while it flies. A session
        // that comes near after its end gets no record of it.
        return entity.shot.ended ? 0.0F : m_options.interestEnter;
    }
    if (entity.kind == EntityKind::probe) {
        return std::min(entity.probe.interestRadius, m_options.interestEnter);
    }
    if (entity.kind == EntityKind::spell) {
        // m_sliceSpawnRadius of the slice of the spell (game data: 50 m for the vortex), not more than the distance of a
        // character. With no slice data: 0 (no session observes it).
        return entity.spell.slice != nullptr ? std::min(entity.spell.slice->interestRadius, m_options.interestEnter) : 0.0F;
    }
    if (entity.kind != EntityKind::creature) {
        return m_options.interestEnter;
    }
    return std::min(std::max(entity.creature.body->interestRadius, m_options.creatureInterestMinimum),
                    m_options.interestEnter);
}

float World::interest_leave(const Entity& entity) const {
    if (entity.kind == EntityKind::projectile) {
        return m_options.interestEnter + m_options.creatureInterestMargin;
    }
    if (entity.kind == EntityKind::probe || entity.kind == EntityKind::spell) {
        return interest_enter(entity) + m_options.creatureInterestMargin;
    }
    if (entity.kind != EntityKind::creature) {
        return m_options.interestLeave;
    }
    return interest_enter(entity) + m_options.creatureInterestMargin;
}

Entity* World::find(EntityId id) {
    const auto found = m_entities.find(id);
    return found == m_entities.end() ? nullptr : &found->second;
}

std::vector<Entity*> World::characters_of_account(const std::string& personaId) {
    std::vector<Entity*> entities;
    for (const auto& [character, id] : m_characters) {
        const auto found = m_entities.find(id);
        if (found != m_entities.end() && found->second.personaId == personaId) {
            entities.push_back(&found->second);
        }
    }
    return entities;
}

Entity* World::find_character(const std::string& characterId) {
    const auto found = m_characters.find(characterId);
    return found == m_characters.end() ? nullptr : find(found->second);
}

Entity* World::entity_of(SessionId session) {
    const auto owned = m_owned.find(session);
    return owned == m_owned.end() ? nullptr : find(owned->second);
}

bool World::set_position(EntityId id, const state::WorldPosition& position, bool moving) {
    Entity* entity = find(id);
    if (entity == nullptr) {
        return false;
    }
    if (entity->kind == EntityKind::player && entity->life.dead) {
        return false; // The camera estimate of the client does not move a dead character.
    }
    if (!valid_position(position)) {
        // The index cannot hold the cell of such a number, and an observer must not get it.
        if (!entity->badPositionLogged) {
            entity->badPositionLogged = true;
            const std::string mark = log::session_mark(entity->owner, entity->characterId);
            const log::Context context(mark);
            log::write("world: a position of entity %016llx is not a position of the world: the entity keeps its "
                       "position",
                       static_cast<unsigned long long>(id));
        }
        return false;
    }
    if (entity->kind == EntityKind::player && entity->owner != 0) {
        m_creatures.behavior().client_arrived(*entity); // The camera estimate of its client.
    }
    place(*entity, position, true, moving);
    return true;
}

bool World::move_character(Entity& entity, const state::WorldPosition& position) {
    if (entity.kind != EntityKind::player || entity.owner != 0 || entity.life.dead || !valid_position(position)) {
        return false;
    }
    place(entity, position, false, true);
    return true;
}

TravelResult World::travel(const std::string& characterId, const state::WorldPosition& position, TravelScreen screen) {
    TravelResult result;
    Entity* entity = find_character(characterId);
    if (entity == nullptr) {
        result.error = TravelError::notInWorld;
        return result;
    }
    if (!travel_position(position)) {
        result.error = TravelError::badPosition;
        return result;
    }
    Travel travel;
    travel.from = entity->position;
    travel.to = position;
    travel.distance =
        std::hypot(position.x - travel.from.x, position.y - travel.from.y, position.z - travel.from.z);
    travel.screen = screen;
    // The row gets the new place first: a travel shows in the entity and in the session only
    // when its row is written. With a write that failed, the row has the old place, and the
    // next world entry of the character would be there. Such a travel changes nothing: the
    // caller gets the error and can do the command again. Stage DG1: a travel in an instance moves the character in its space, and the
    // row keeps the main world position (the return place).
    const bool mainWorld = entity->space == kMainSpace;
    if (mainWorld && !m_store.set_character_position(entity->characterId, position)) {
        const std::string mark = log::session_mark(entity->owner, entity->characterId);
        const log::Context context(mark);
        log::write("world: no travel of character %s (%s) to %.2f %.2f %.2f: the database did not accept the position, "
                   "and the character stays at its place",
                   entity->characterId.c_str(),
                   entity->name.c_str(),
                   static_cast<double>(position.x),
                   static_cast<double>(position.y),
                   static_cast<double>(position.z));
        result.error = TravelError::storage;
        return result;
    }
    // The place is a place on the ground: the client gets it with the spawn lift, as the
    // position of a row, and the character falls to the ground. The next accepted position
    // report of its client is the exact position.
    place(*entity, position, true, false);
    // The position of the entity is the position of the row: a session that ends now saves
    // nothing, and the row has the new place, not the old one.
    if (mainWorld) {
        entity->savedPosition = position;
    }
    entity->positionDirty = false;
    m_dirtyPositions.erase(entity->id);
    entity->lastSave = m_clock.now();
    // The next number, 1 to 15: the client of the owner takes the position of a movement state
    // only when its teleport number is not the number that the client has, and 0 is the start
    // number of a client. The count starts at the number that the client has, not at the
    // number of the entity: a session sends only the last movement state of a tick, and 15
    // travels in one tick would give the entity the number of the client again. Thus each
    // travel before the next movement state of the owner has the same number. An entity with
    // no client counts from its own number.
    const auto sink = entity->owner != 0 ? m_sinks.find(entity->owner) : m_sinks.end();
    const std::optional<std::uint8_t> known =
        sink != m_sinks.end() && sink->second != nullptr ? sink->second->client_teleport() : std::nullopt;
    entity->teleport = static_cast<std::uint8_t>(known.value_or(entity->teleport) % 15 + 1);
    entity->changed[ComponentKey::movement] = m_revision;
    m_lastTravel = m_revision;
    {
        const std::string mark = log::session_mark(entity->owner, entity->characterId);
        const log::Context context(mark);
        log::write("world: travel of character %s (%s): from %.2f %.2f %.2f to %.2f %.2f %.2f (%.1f m), teleport "
                   "number %u",
                   entity->characterId.c_str(),
                   entity->name.c_str(),
                   static_cast<double>(travel.from.x),
                   static_cast<double>(travel.from.y),
                   static_cast<double>(travel.from.z),
                   static_cast<double>(position.x),
                   static_cast<double>(position.y),
                   static_cast<double>(position.z),
                   static_cast<double>(travel.distance),
                   static_cast<unsigned>(entity->teleport));
        if (mainWorld) {
            log::write("rep: position %.2f %.2f %.2f saved", position.x, position.y, position.z);
        }
    }
    // The basic attack of the character ends with the travel (stage 3.3b-M1), and its aim of an ability (code review of stage 3.3b-S6,
    // finding S6-R8: a confirm after the travel would use the place before it).
    m_combat.end_sequence(entity->characterId, SequenceEnd::travel);
    m_abilities.cancel_aim(entity->characterId);
    // A dodge of the character ends with the travel (stage 3.4f-B).
    m_stamina.interrupted(entity->characterId, "a travel");
    // The committed interaction of the character ends (stage 2.5a): the session sends 3746 and 6709 (RepSession::traveled).
    m_interactions.traveled(*entity);
    m_persons.traveled(*entity);
    // The creatures of the new place: the spawn point rule runs in this tick, not at its interval.
    m_creatures.scan_soon();
    m_encounters.scan_soon();
    // No creature of the new place takes the character at once, and the creatures of the old place lose it.
    m_creatures.behavior().shelter(*entity, entity->owner != 0);
    if (sink != m_sinks.end() && sink->second != nullptr) {
        sink->second->traveled(travel);
    }
    result.entity = entity;
    result.distance = travel.distance;
    return result;
}

Navigation& World::navigation(SpaceId space) {
    if (space == kMainSpace || main_level(space)) {
        return m_navigation;
    }
    Navigation* own = m_levels.navigation_of(space);
    return own != nullptr ? *own : m_noNavigation;
}

const Navigation& World::navigation(SpaceId space) const {
    if (space == kMainSpace || main_level(space)) {
        return m_navigation;
    }
    const Navigation* own = m_levels.navigation_of(space);
    return own != nullptr ? *own : m_noNavigation;
}

SpaceMoveError World::move_to_space(const std::string& characterId, SpaceId space, const state::WorldPosition& place) {
    Entity* entity = find_character(characterId);
    if (entity == nullptr) {
        return SpaceMoveError::notInWorld;
    }
    if (!has_space(space)) {
        return SpaceMoveError::noSpace;
    }
    if (entity->space == space) {
        return SpaceMoveError::sameSpace;
    }
    if (!travel_position(place)) {
        return SpaceMoveError::badPosition;
    }
    const SpaceId from = entity->space;
    const state::WorldPosition before = entity->position;
    // What the character does in the old space ends there (the rules of a travel, and the effects that are entities of the old space).
    m_combat.end_sequence(entity->characterId, SequenceEnd::travel);
    m_abilities.cancel_aim(entity->characterId);
    m_abilities.space_left(*entity); // Code review of stage QG9a, finding QG9AR-R5.
    m_stamina.interrupted(entity->characterId, "a change of the space");
    m_interactions.traveled(*entity);
    m_persons.traveled(*entity);
    m_spells.caster_left(entity->id);
    m_spells.target_left(entity->id);
    m_spells.member_left(*entity);
    m_projectiles.caster_left(entity->id);
    // An encounter of the old space loses the character as after a travel: out of its detector, its link goes after the grace time.
    // The cells of the old space, then the cells of the new one. The place is a place on the ground: the client gets it with the spawn
    // lift (an estimated position), and its next accepted position report is the exact position.
    m_index.erase(entity->id, from, entity->position);
    entity->space = space;
    entity->position = place;
    m_index.insert(entity->id, space, place);
    // Code review of stage DG1, finding DG1R-R3: the LootTracker of the new space (the chests and the bags of the old space go; the
    // quest object entries are only for the main world: the encoder) and the storage selection, with no cache of the old place.
    m_chests.space_changed(*entity);
    m_lootBags.space_changed(*entity);
    touch(entity->id, ComponentKey::lootTracker);
    entity->positionEstimated = true;
    entity->moving = false;
    entity->positionRevision = ++m_revision;
    entity->velocity = {0.0F, 0.0F, 0.0F};
    entity->velocitySampleAt = WorldClock::time_point{};
    // The row is the work of the caller (the instance system: the return place). The save rule writes no position of an instance space;
    // in the main world the place of the return is the position of the row.
    entity->positionDirty = false;
    m_dirtyPositions.erase(entity->id);
    entity->lastSave = m_clock.now();
    if (space == kMainSpace) {
        entity->savedPosition = place;
    }
    // The next teleport number, as for a travel (the client of the owner gets a new client context and then the full movement state).
    const auto sink = entity->owner != 0 ? m_sinks.find(entity->owner) : m_sinks.end();
    const std::optional<std::uint8_t> known =
        sink != m_sinks.end() && sink->second != nullptr ? sink->second->client_teleport() : std::nullopt;
    entity->teleport = static_cast<std::uint8_t>(known.value_or(entity->teleport) % 15 + 1);
    entity->changed[ComponentKey::movement] = m_revision;
    // Each session that observes the character compares its interest at once: a session of the old space sends the stop.
    m_lastTravel = m_revision;
    const SpaceLevel* level = level_of(space);
    const Instance* instance = m_instances.instance_of_space(space);
    {
        const std::string mark = log::session_mark(entity->owner, entity->characterId);
        const log::Context context(mark);
        log::write("world: space change of character %s (%s): from space %u at %.2f %.2f %.2f to space %u (%s, instance %llu) at %.2f %.2f "
                   "%.2f, teleport number %u",
                   entity->characterId.c_str(), entity->name.c_str(), from, static_cast<double>(before.x), static_cast<double>(before.y),
                   static_cast<double>(before.z), space, level != nullptr ? level->level.c_str() : "no level",
                   static_cast<unsigned long long>(instance != nullptr ? instance->id : 0), static_cast<double>(place.x),
                   static_cast<double>(place.y), static_cast<double>(place.z), static_cast<unsigned>(entity->teleport));
    }
    // The creatures and the encounters of the new space (the main world after a return) look in this tick, and no creature takes the
    // character at once.
    m_creatures.scan_soon();
    m_encounters.scan_soon();
    m_creatures.behavior().shelter(*entity, entity->owner != 0);
    // The place tasks of the quests, the LootTracker, and the bag selection look at the new place.
    m_quests.moved(*entity);
    m_chests.moved(*entity);
    m_lootBags.moved(*entity);
    if (sink != m_sinks.end() && sink->second != nullptr) {
        SpaceChange change;
        change.from = from;
        change.to = space;
        change.place = place;
        change.level = level != nullptr ? *level : SpaceLevel{};
        change.instance = instance != nullptr ? instance->id : 0;
        sink->second->space_changed(change);
    }
    return SpaceMoveError::none;
}

std::size_t World::clear_space(SpaceId space) {
    if (space == kMainSpace) {
        return 0;
    }
    std::vector<EntityId> ids;
    m_index.for_each_in_space(space, [&](EntityId id) { ids.push_back(id); });
    std::size_t removed = 0;
    for (const EntityId id : ids) {
        const Entity* entity = find(id);
        if (entity == nullptr || entity->kind == EntityKind::player) {
            continue; // A character leaves a space only through move_to_space or with its entity.
        }
        const EntityKind kind = entity->kind;
        if (kind == EntityKind::probe) {
            removed += remove_probe(id) ? 1 : 0;
        } else if (kind == EntityKind::spell) {
            remove_spell(id);
            ++removed;
        } else if (kind == EntityKind::projectile) {
            continue; // A projectile ends with its flight (its source is a creature, and this stage has none in an instance).
        } else if (kind == EntityKind::creature) {
            remove_creature(id);
            ++removed;
        } else {
            remove_entity(id);
            ++removed;
        }
    }
    return removed;
}

std::size_t World::space_entity_count(SpaceId space) const {
    std::size_t count = 0;
    m_index.for_each_in_space(space, [&](EntityId) { ++count; });
    return count;
}

PositionVerdict World::report_position(SessionId session, const PositionReport& report, PositionTrack& track) {
    // The character of a report is the character of the session (rule MP-5).
    Entity* entity = entity_of(session);
    if (entity == nullptr) {
        return PositionVerdict::noEntity;
    }
    if (entity->life.dead) {
        // A dead character stays at the place of its death: a report of its client changes nothing.
        return track.refused(PositionVerdict::dead);
    }
    // The speed multiplier that the client of the session has (the speed table of slot 43 that the session sent; code
    // review of stage 3.3b-S1, finding F1): a haste makes the limit of the window larger only when the client runs faster.
    const float speedFactor = track.client_speed(m_clock.now());
    // The envelope of a dash of an accepted cast (stage 3.3b-S4): the client moves its character with the root motion of
    // the action, one time, and the check accepts it in that envelope.
    const MotionAllowance allowance = m_abilities.motion_allowance(*entity, m_clock.now());
    const PositionVerdict verdict = track.judge(report, entity->position, m_clock.now(), speedFactor, allowance);
    if (verdict != PositionVerdict::accepted) {
        return verdict; // The entity, the index, and the row do not change.
    }
    m_creatures.behavior().client_arrived(*entity); // The client is at the place of its character.
    if (std::isfinite(report.look)) {
        entity->look = report.look; // The look of the camera (Blood Lust: the box in front of it).
    }
    const state::WorldPosition& position = report.position;
    const float moved = std::hypot(position.x - entity->position.x,
                                   position.y - entity->position.y,
                                   position.z - entity->position.z);
    if (moved == 0.0F) {
        // A character at rest sends the same position 30 times each second.
        entity->positionEstimated = false;
        entity->moving = false;
        // Code review of stage QG5a, finding QG5AR-R2: an accepted report with no movement is a look of the proximity objects too (a task
        // that becomes Active, or an object that respawns, while the character stands in the sphere). The set of the marks makes one look
        // for each character at a tick (the cells of the grid near it, as for a move).
        m_questObjects.moved(*entity);
        m_travelNetwork.on_position(entity->characterId); // Phase 5E
        return verdict;
    }
    place(*entity, position, false, moved >= kReportMoveDistance);
    m_travelNetwork.on_position(entity->characterId); // Phase 5E
    // In the movement of a cast (a dash), the observers of the character get its position (stage 3.3b-S4).
    m_abilities.caster_moved(*entity);
    return verdict;
}

void World::place(Entity& entity, const state::WorldPosition& position, bool estimated, bool moving) {
    // The velocity of a character (stage 3.4f-A, velocity_of): the change of the place since the sample, over kVelocitySample at least.
    if (entity.kind == EntityKind::player) {
        const WorldClock::time_point now = m_clock.now();
        const auto passed = now - entity.velocitySampleAt;
        if (entity.velocitySampleAt == WorldClock::time_point{} || passed > kVelocityKeep) {
            entity.velocity = {0.0F, 0.0F, 0.0F};
            entity.velocitySample = position;
            entity.velocitySampleAt = now;
        } else if (passed >= kVelocitySample) {
            const float seconds = std::chrono::duration<float>(passed).count();
            std::array<float, 3> velocity{(position.x - entity.velocitySample.x) / seconds, (position.y - entity.velocitySample.y) / seconds,
                                          (position.z - entity.velocitySample.z) / seconds};
            const float speed = std::sqrt(velocity[0] * velocity[0] + velocity[1] * velocity[1] + velocity[2] * velocity[2]);
            entity.velocity = std::isfinite(speed) && speed <= kVelocityLargest ? velocity : std::array<float, 3>{0.0F, 0.0F, 0.0F};
            entity.velocitySample = position;
            entity.velocitySampleAt = now;
            entity.velocityAt = now;
        }
    }
    m_index.move(entity.id, entity.space, entity.position, position);
    entity.position = position;
    entity.positionEstimated = estimated;
    entity.positionRevision = ++m_revision;
    entity.moving = moving;
    entity.positionDirty = true;
    m_dirtyPositions.insert(entity.id);
    // The range of the committed interaction of the character (stage 2.5b) and of the source of its service grant (code review of stage
    // 2.5b, finding ST-R3): only a character with one (O(1)).
    if (entity.kind == EntityKind::player && (entity.interaction || entity.serviceGrant)) {
        m_interactions.moved(entity);
    }
    // The LootTracker of the character at a new cell (stage 3.5b.1: the claims near it; O(1) when the cell is the same).
    if (entity.kind == EntityKind::player) {
        m_chests.moved(entity);
        // The GlobalStorage selection of its loot bags after a walk (code review of stage 3.5b.2, finding LB-R3; O(1) for a short walk).
        m_lootBags.moved(entity);
        // The tasks of a place of its quests look at the next tick (stage 1.8c; O(1) for a character with no such task).
        m_quests.moved(entity);
        // Stage QG5a: its proximity quest objects look at the next tick (an accepted position only; O(1)).
        if (!estimated) {
            m_questObjects.moved(entity);
        }
    }
}

Revision World::touch(EntityId id, ComponentKey key) {
    Entity* entity = find(id);
    if (entity == nullptr) {
        return 0;
    }
    entity->changed[key] = ++m_revision;
    // Stage 1.8c: a change of the items of a character (each system marks the bag or the paperdoll state after its own change) is the one
    // event of its possession and equip tasks: they look at the next tick (O(1) for a character with no such task).
    if (entity->kind == EntityKind::player && (key == ComponentKey::container || key == ComponentKey::paperdoll)) {
        m_quests.items_touched(*entity);
    }
    // Stage 2.5c: a change of the bits of a character with a person conversation: the presence of the person at the next tick. Stage QG5b:
    // also a change of its quests (the Objectives state): the ObjectiveFlow of a non-persisted achievement reads the quest state.
    if (entity->kind == EntityKind::player && (key == ComponentKey::achievements || key == ComponentKey::objectives)) {
        m_persons.achievements_touched(*entity);
    }
    return m_revision;
}

void World::touch_all(EntityId id) {
    Entity* entity = find(id);
    if (entity == nullptr) {
        return;
    }
    const Revision revision = ++m_revision;
    if (entity->kind == EntityKind::creature) {
        for (const ComponentKey key : kCreatureComponents) {
            entity->changed[key] = revision;
        }
        return;
    }
    if (entity->kind == EntityKind::spell) {
        for (const ComponentKey key : kSpellComponents) {
            entity->changed[key] = revision;
        }
        return;
    }
    if (entity->kind == EntityKind::probe) {
        entity->changed[ComponentKey::metadata] = revision;
        for (RawFragment& fragment : entity->rawFragments) {
            fragment.changed = revision;
        }
        return;
    }
    if (entity->kind == EntityKind::encounter) {
        for (const ComponentKey key : kEncounterComponents) {
            entity->changed[key] = revision;
        }
        return;
    }
    for (const ComponentKey key : kAllComponents) {
        entity->changed[key] = revision;
    }
    // The full record has the full bag and each slot of the paperdoll, not only the slots that changed.
    entity->bag.reset = revision;
    entity->equipment.reset = revision;
}

void World::set_raw_fragment(EntityId id, std::uint32_t slot, std::uint32_t type, std::vector<std::uint8_t> state) {
    Entity* entity = find(id);
    if (entity == nullptr) {
        return;
    }
    RawFragment* fragment = nullptr;
    for (RawFragment& existing : entity->rawFragments) {
        if (existing.slot == slot) {
            fragment = &existing;
        }
    }
    if (fragment == nullptr) {
        fragment = &entity->rawFragments.emplace_back();
    }
    fragment->slot = slot;
    fragment->type = type;
    fragment->state = std::move(state);
    fragment->changed = ++m_revision;
}

bool World::save_position(Entity& entity, float minimumDistance) {
    entity.lastSave = m_clock.now();
    if (!entity.positionDirty) {
        return false;
    }
    if (entity.space != kMainSpace) {
        // Stage DG1: the row of a character in an instance keeps the main world position (its return place).
        entity.positionDirty = false;
        m_dirtyPositions.erase(entity.id);
        return false;
    }
    if (entity.savedPosition) {
        const float distance = std::hypot(entity.position.x - entity.savedPosition->x,
                                          entity.position.y - entity.savedPosition->y,
                                          entity.position.z - entity.savedPosition->z);
        if (distance == 0.0F) {
            entity.positionDirty = false;
            m_dirtyPositions.erase(entity.id);
            return false;
        }
        if (distance < minimumDistance) {
            return false;
        }
    }
    // The log line names the session that plays the character.
    const std::string mark = log::session_mark(entity.owner, entity.characterId);
    const log::Context context(mark);
    if (!m_store.set_character_position(entity.characterId, entity.position)) {
        // The mark stays: the position is not the position of the row, and the world tries
        // the write again at the next interval.
        log::write("rep: the position of character %s was not saved", entity.characterId.c_str());
        return false;
    }
    entity.positionDirty = false;
    m_dirtyPositions.erase(entity.id);
    entity.savedPosition = entity.position;
    log::write("rep: position %.2f %.2f %.2f saved", entity.position.x, entity.position.y, entity.position.z);
    return true;
}

void World::save_due_positions() {
    if (m_dirtyPositions.empty()) {
        return;
    }
    const WorldClock::time_point now = m_clock.now();
    // save_position changes the set: walk a copy.
    const std::vector<EntityId> dirty(m_dirtyPositions.begin(), m_dirtyPositions.end());
    for (const EntityId id : dirty) {
        Entity* entity = find(id);
        if (entity != nullptr && now - entity->lastSave >= kPositionSaveInterval) {
            save_position(*entity, entity->moving ? kPositionSaveDistance : kRestSaveDistance);
        }
    }
}


bool World::set_solo_tuning(const SoloTuning& tuning, std::string* error) {
    const SoloTuning clamped = clamp_solo_tuning(tuning);
    if (!m_options.soloTuningPath.empty()) {
        std::string saveError;
        if (!save_solo_tuning(m_options.soloTuningPath, clamped, saveError)) {
            if (error != nullptr) {
                *error = saveError;
            }
            return false;
        }
    }
    const bool respecChanged = m_soloTuning.freeFastTravelAndRespec != clamped.freeFastTravelAndRespec;
    const bool cosmeticsChanged = m_soloTuning.unlockAllStoreCosmetics != clamped.unlockAllStoreCosmetics;
    const bool seasonPremiumChanged = m_soloTuning.seasonsUnlockPremiumOffline != clamped.seasonsUnlockPremiumOffline;
    const bool breachesToggleChanged = m_soloTuning.breachesEnabled != clamped.breachesEnabled;
    const bool invasionsToggleChanged = m_soloTuning.invasionsEnabled != clamped.invasionsEnabled;
    m_soloTuning = clamped;
    if (respecChanged) {
        for (auto& [id, entity] : m_entities) {
            if (entity.kind == EntityKind::player) {
                entity.attributes.freeRespec = m_soloTuning.freeFastTravelAndRespec;
                touch(id, ComponentKey::attribute);
            }
        }
    }
    if (cosmeticsChanged || seasonPremiumChanged) {
        m_ownership.refresh_all_entitlements();
    }
    if (breachesToggleChanged) {
        m_breaches.sync_land_claims();
    }
    if (invasionsToggleChanged) {
        m_invasions.sync_war_data();
    }
    log::write("world: solo tuning updated (preset=%s, charXP=%.2f, weaponXP=%.2f, tradeXP=%.2f, coin=%.2f, loot=%.2f, eliteHP=%.2f, eliteDmg=%.2f, noFactionCD=%d, freeRespec=%d)",
               m_soloTuning.preset.c_str(),
               static_cast<double>(m_soloTuning.characterXpMultiplier),
               static_cast<double>(m_soloTuning.weaponMasteryXpMultiplier),
               static_cast<double>(m_soloTuning.tradeSkillXpMultiplier),
               static_cast<double>(m_soloTuning.coinMultiplier),
               static_cast<double>(m_soloTuning.lootDropMultiplier),
               static_cast<double>(m_soloTuning.eliteBossHpMultiplier),
               static_cast<double>(m_soloTuning.eliteBossDamageMultiplier),
               m_soloTuning.removeFactionChangeCooldown ? 1 : 0,
               m_soloTuning.freeFastTravelAndRespec ? 1 : 0);
    return true;
}

} // namespace soulwarden::backend::world

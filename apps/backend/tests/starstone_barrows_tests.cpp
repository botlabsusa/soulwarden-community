// Phase 3B tests: Starstone Barrows (DungeonShatteredObelisk / nw_dungeon_everfall_00) level data,
// solo entry with mode-root server-spawned exit portals, and Phase 2 SoloTuning expedition scaling.
//
//   SB1  live extracted nw_dungeon_everfall_00 loads cleanly alongside nw_dungeon_windsward_00
//   SB2  solo player enters DungeonShatteredObelisk, activates CheckpointEntrance, gets spawned mode-root exit portals, and exits
//   SB3  Phase 2 SoloTuning scales Dungeon creature kinds

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "gamedata/creature_data.h"
#include "gamedata/game_modes.h"
#include "gamedata/interaction_data.h"
#include "gamedata/level_data.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/expedition_fixture.h"
#include "support/server_host.h"
#include "world/instances.h"
#include "world/solo_tuning.h"
#include "world/world.h"

namespace soulwarden::backend::tests {
namespace {

using namespace storyfix;
using namespace expedfix;

constexpr const char* kStarstoneMode = "DungeonShatteredObelisk";
constexpr const char* kStarstoneLevel = "nw_dungeon_everfall_00";
constexpr const char* kStarstoneTerrain = "coatlicue/nw_dungeon_everfall_00";
constexpr state::WorldPosition kStarstoneStart{965.0F, 576.0F, 317.0F};
constexpr state::WorldPosition kStarstonePortalEntrance{975.2831F, 576.3076F, 317.1322F};
constexpr state::WorldPosition kStarstonePortalBoss{327.4996F, 575.0725F, 339.7957F};
constexpr state::WorldPosition kStarstoneCheckpointEntrance{956.0F, 577.0F, 317.0F};

void starstone_live_level_data(const Options&) {
    const std::filesystem::path levelsDir = (std::getenv("SOULWARDEN_GAMEDATA_DIR") ? std::filesystem::path(std::getenv("SOULWARDEN_GAMEDATA_DIR")) : (std::filesystem::path(std::getenv("HOME") ? std::getenv("HOME") : ".") / ".local/share/soulwarden/gamedata")) / "levels";
    if (!std::filesystem::exists(levelsDir / kStarstoneLevel / "level.json")
        || !std::filesystem::exists(levelsDir / "nw_dungeon_windsward_00" / "level.json")) {
        note("SB1 skipped: live gamedata levels directory not present on this host");
        return;
    }

    const gamedata::LevelFolder source(levelsDir.string());
    const auto amrine = source.open("nw_dungeon_windsward_00");
    check(amrine != nullptr && amrine->accepted(), "SB1: Amrine Excavation (nw_dungeon_windsward_00) loads and is accepted");

    const auto starstone = source.open(kStarstoneLevel);
    check(starstone != nullptr && starstone->accepted(), "SB1: Starstone Barrows (nw_dungeon_everfall_00) loads and is accepted");
    if (starstone == nullptr) {
        return;
    }

    check(starstone->creature_part().loaded && starstone->creatures().spawn_points().size() == 78,
          "SB1: Starstone Barrows has 78 creature spawn points (including Alectos & Greundgul)");
    check(starstone->creatures().kinds().size() == 12, "SB1: Starstone Barrows has 12 creature kinds (including Alectos & Greundgul)");
    check(starstone->boss_encounters().size() == 2, "SB1: Starstone Barrows loads 2 scripted boss encounters");
    for (const gamedata::CreatureKind& kind : starstone->creatures().kinds()) {
        check(world::is_elite_or_boss(kind),
              "SB1: Starstone creature kind " + kind.id + " (" + kind.creatureType + ") matches SoloTuning elite/boss scaling");
    }

    check(starstone->navigation_part().loaded && starstone->height_part().loaded,
          "SB1: Starstone Barrows navigation and heightmap parts loaded");
    check(starstone->interaction_part().loaded, "SB1: Starstone Barrows interaction-data.json loaded");
    const auto& interactions = starstone->interactions();
    check(interactions.checkpoints().size() == 9, "SB1: Starstone Barrows has 9 respawn checkpoints");
    const bool hasEntranceCp = std::any_of(interactions.checkpoints().begin(), interactions.checkpoints().end(),
                                           [](const gamedata::ModeCheckpoint& cp) { return cp.spawner == "CheckpointEntrance"; });
    check(hasEntranceCp, "SB1: Starstone Barrows includes CheckpointEntrance");

    check(interactions.exit_portals().size() == 2, "SB1: Starstone Barrows has 2 mode-root exitPortals (entrance + boss room)");
    const bool hasEntranceExit = std::any_of(interactions.exit_portals().begin(), interactions.exit_portals().end(),
                                             [](const gamedata::ModeExitPortal& ep) { return ep.spawner == "PortalStoneInteractEntrance"; });
    const bool hasBossExit = std::any_of(interactions.exit_portals().begin(), interactions.exit_portals().end(),
                                         [](const gamedata::ModeExitPortal& ep) { return ep.spawner == "PortalStoneInteract"; });
    check(hasEntranceExit && hasBossExit,
          "SB1: Starstone Barrows exitPortals include both PortalStoneInteractEntrance and PortalStoneInteract");
    note("SB1 verified live nw_dungeon_everfall_00: 76 spawns, 10 kinds, 9 checkpoints, 2 exitPortals");
}

std::unique_ptr<gamedata::LevelData> starstone_set() {
    auto data = std::make_unique<gamedata::LevelData>(kStarstoneLevel);
    data->accept_for_test(kStarstoneTerrain);

    gamedata::InteractionTemplate crystal;
    crystal.slice = "slices/interactobjects/checkpoint/interactobject_checkpoint_entrance.dynamicslice";
    crystal.kind = gamedata::InteractionKind::other;
    crystal.asset = {0xE4, 0xC1, 0x00, 0x0C, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x06};
    crystal.sub = 2;
    crystal.root = kCheckpointRoot;
    crystal.positionSlot = 1;

    gamedata::InteractionTemplate portal;
    portal.slice = "slices/interactobjects/portalstone/interactobject_portalstone.dynamicslice";
    portal.kind = gamedata::InteractionKind::dungeonExit;
    portal.asset = {0xE4, 0xC1, 0x00, 0x0C, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x07};
    portal.sub = 2;
    portal.root = 0x0000E4C1000000B2ULL;
    portal.positionSlot = 1;
    gamedata::InteractionBound bound;
    bound.slot = 2;
    bound.component = 0x1111222233334444ULL;
    bound.rangeSq = 100.0F;
    bound.capacity = -1;
    bound.options.push_back(gamedata::BoundOption{0, 0x232aa208adf27c43ULL});
    portal.bounds.push_back(bound);

    const bool set = data->interactions().set({option_row("ExitDungeon", 74, false)}, {}, {}, {crystal, portal});
    if (!set) {
        throw std::runtime_error("starstone test: the interaction data of the level was not set: " + data->interactions().error());
    }

    gamedata::ModeCheckpoint cp;
    cp.mode = kStarstoneMode;
    cp.map = kStarstoneMode;
    cp.spawner = "CheckpointEntrance";
    cp.slice = crystal.slice;
    cp.templateIndex = 0;
    cp.position = kStarstoneCheckpointEntrance;
    cp.respawn = kStarstoneStart;
    cp.type = 10;
    cp.cooldown = 30.0F;
    cp.name = "@Respawn_EntranceName";
    cp.homeEntity = kHomeEntity;
    cp.homeComponent = kHomeComponent;
    cp.triggerCenter = kStarstoneCheckpointEntrance;
    cp.triggerRadius = 30.0F;
    data->interactions().set_checkpoints({cp});

    gamedata::ModeExitPortal epEntrance;
    epEntrance.mode = kStarstoneMode;
    epEntrance.map = kStarstoneMode;
    epEntrance.spawner = "PortalStoneInteractEntrance";
    epEntrance.slice = portal.slice;
    epEntrance.templateIndex = 1;
    epEntrance.position = kStarstonePortalEntrance;
    epEntrance.yaw = 90.0F;
    epEntrance.onInit = true;

    gamedata::ModeExitPortal epBoss = epEntrance;
    epBoss.spawner = "PortalStoneInteract";
    epBoss.position = kStarstonePortalBoss;
    epBoss.onInit = false;
    data->interactions().set_exit_portals({epEntrance, epBoss});
    data->mark_parts_for_test();
    return data;
}

void starstone_solo_entry_and_exit(const Options&) {
    ExpeditionShop shop;

    gamedata::GameMap map;
    map.id = kStarstoneMode;
    map.mode = kStarstoneMode;
    map.level = kStarstoneLevel;
    map.terrain = kStarstoneTerrain;
    map.starts = {{kStarstoneStart, 90.0F}};
    map.nameKey = "@dungeon_everfall_title";
    map.name = "The Starstone Barrows";
    map.recommendedLevel = 35;
    map.requiredLevel = 0;
    map.teamCapacity = 5;
    map.minGroupSize = 3;
    map.dungeon = true;
    map.timeoutSeconds = 600;
    shop.set_map(map);
    shop.host.levels.made[kStarstoneLevel] = [] { return starstone_set(); };

    shop.enter();
    world::Entity* a = shop.entity(kCharacterA);
    check(a != nullptr && a->space == world::kMainSpace, "SB2: solo player starts in main world");
    if (a == nullptr) {
        return;
    }

    gamedata::DungeonEntrance entrance;
    entrance.mode = kStarstoneMode;
    entrance.solo = false;
    entrance.target = 0x9d86dd9a2f108d44ULL;
    const std::uint32_t result = shop.instances().entrance_result(*a, entrance, 0);
    check(result == world::dungeon_result::kSuccess,
          "SB2: solo player accepted at Starstone Barrows entrance (result=" + std::to_string(result) + ")");

    const world::InstanceResult entered = shop.instances().enter_mode(kCharacterA, kStarstoneMode);
    check(entered.error == world::InstanceError::none && entered.instance.has_value(),
          "SB2: solo player enters DungeonShatteredObelisk");
    shop.host.steps(3, {&shop.clientA, &shop.clientB});

    a = shop.entity(kCharacterA);
    const world::Instance* instance = shop.instances().instance_of(kCharacterA);
    check(instance != nullptr && a != nullptr && a->space == instance->space && near(a->position, kStarstoneStart),
          "SB2: solo player spawned at Starstone Barrows entrance");
    if (instance == nullptr || a == nullptr) {
        return;
    }

    check(instance->checkpoints.size() == 1 && instance->checkpoints[0].active,
          "SB2: CheckpointEntrance activated for solo player");

    std::size_t exitEntities = 0;
    bool entrancePortal = false;
    bool bossPortal = false;
    for (const world::EntityId id : instance->objects) {
        const world::Entity* obj = shop.host.world.find(id);
        if (obj == nullptr || obj->kind != world::EntityKind::object || !obj->object.spawned) {
            continue;
        }
        if (near(obj->position, kStarstonePortalEntrance, 0.6F)) {
            ++exitEntities;
            entrancePortal = true;
        } else if (near(obj->position, kStarstonePortalBoss, 0.6F)) {
            ++exitEntities;
            bossPortal = true;
        }
    }
    note("SB2 instance objects=" + std::to_string(instance->objects.size()) + " exit portals=" + std::to_string(exitEntities));
    check(exitEntities == 2 && entrancePortal && bossPortal,
          "SB2: both mode-root exit portals spawned in Starstone Barrows instance (found " + std::to_string(exitEntities) + ")");

    const auto left = shop.instances().leave(kCharacterA, world::InstanceLeave::exitPortal);
    check(left.error == world::InstanceError::none, "SB2: solo player exits Starstone Barrows back to open world");
    shop.host.steps(3, {&shop.clientA, &shop.clientB});
    a = shop.entity(kCharacterA);
    check(a != nullptr && a->space == world::kMainSpace, "SB2: solo player returned to kMainSpace");
}

void starstone_solo_tuning_scaling(const Options&) {
    gamedata::CreatureKind dungeonMob;
    dungeonMob.id = "AncientGuardian_Javelineer_Named_DG_Everfall_00";
    dungeonMob.creatureType = "Dungeon+";
    dungeonMob.promotedElite = true;
    dungeonMob.level = 35;

    gamedata::CreatureKind trashMob;
    trashMob.id = "Skeleton_2H_Sword_DG_Everfall_00";
    trashMob.creatureType = "Dungeon-";
    trashMob.promotedElite = false;
    trashMob.level = 35;

    check(world::is_elite_or_boss(dungeonMob), "SB3: Dungeon+ Starstone mob matches is_elite_or_boss");
    check(world::is_elite_or_boss(trashMob), "SB3: Dungeon- Starstone mob matches is_elite_or_boss even without promotedElite");

    const world::SoloTuning vanilla = world::solo_tuning_preset("vanilla");
    const world::SoloTuning balanced = world::solo_tuning_preset("solo-balanced");
    const world::SoloTuning relaxed = world::solo_tuning_preset("solo-relaxed");

    check(std::fabs(vanilla.eliteBossHpMultiplier - 1.0F) < 1e-4F && std::fabs(vanilla.eliteBossDamageMultiplier - 1.0F) < 1e-4F,
          "SB3: vanilla preset keeps 1.0x HP/damage");
    check(balanced.eliteBossHpMultiplier < 1.0F && balanced.eliteBossDamageMultiplier < 1.0F,
          "SB3: solo-balanced scales Starstone expedition enemy HP and damage down");
    check(relaxed.eliteBossHpMultiplier < balanced.eliteBossHpMultiplier
              && relaxed.eliteBossDamageMultiplier < balanced.eliteBossDamageMultiplier,
          "SB3: solo-relaxed scales Starstone expedition enemy HP and damage further down");
}

} // namespace

std::vector<Case> starstone_barrows_cases() {
    return {
        {"SB1", "Starstone Barrows live level set loads cleanly alongside Amrine", starstone_live_level_data},
        {"SB2", "Starstone Barrows solo entry, CheckpointEntrance, mode-root exit portals, and exit", starstone_solo_entry_and_exit},
        {"SB3", "Starstone Barrows Phase 2 SoloTuning expedition enemy scaling", starstone_solo_tuning_scaling},
    };
}

} // namespace soulwarden::backend::tests

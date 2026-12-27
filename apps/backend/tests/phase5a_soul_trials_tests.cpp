// Phase 5A: MSQ Solo Soul Trials unblocks and 99A_MSQ_10_GetCrosspiece item source.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#include "gamedata/creature_data.h"
#include "gamedata/encounter_data.h"
#include "gamedata/game_modes.h"
#include "gamedata/interaction_data.h"
#include "gamedata/item_catalog.h"
#include "gamedata/level_data.h"
#include "gamedata/loot_tables.h"
#include "gamedata/progression_tables.h"
#include "gamedata/quest_data.h"
#include "state/store.h"
#include "support/cases.h"
#include "support/client_frames.h"
#include "support/check.h"
#include "support/server_host.h"
#include "support/test_players.h"
#include "world/creatures.h"
#include "world/encounters.h"
#include "world/instances.h"
#include "world/levels.h"
#include "world/position_report.h"
#include "world/quests.h"
#include "world/world.h"

namespace soulwarden::backend::tests {
namespace {

std::filesystem::path game_data_dir() {
    const char* home = std::getenv("HOME");
    return std::filesystem::path(home != nullptr ? home : ".") / ".local/share/soulwarden/gamedata";
}

std::string lower_str(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

void load_phase5a_data(ServerHost& host) {
    const std::filesystem::path dir = game_data_dir();
    (void)host.catalog.load((dir / "item-catalog.json").string());
    (void)host.progression.load((dir / "progression-tables.json").string());
    (void)host.creatures.load((dir / "creatures.json").string());
    (void)host.combat.load((dir / "combat-tables.json").string());
    (void)host.loot.load((dir / "loot-tables.json").string());
    (void)host.interactions.load((dir / "interaction-data.json").string());
    (void)host.quests.load((dir / "quest-data.json").string());
    (void)host.encounters.load((dir / "encounter-data.json").string());
    (void)host.gameModes.load((dir / "game-modes.json").string());
    host.levels.folder = gamedata::LevelFolder((dir / "levels").string());
}

world::Entity* find_boss(world::World& world, world::SpaceId space, std::string_view needle) {
    const std::string lowNeedle = lower_str(needle);
    for (const auto& [eid, entity] : world.entities()) {
        if (entity.kind != world::EntityKind::creature || entity.space != space || entity.creature.dead) {
            continue;
        }
        const gamedata::CreatureKind* kind = entity.creature.kind;
        if (kind == nullptr) {
            continue;
        }
        if (lower_str(kind->vitals).find(lowNeedle) != std::string::npos
            || lower_str(kind->category).find(lowNeedle) != std::string::npos
            || lower_str(kind->id).find(lowNeedle) != std::string::npos
            || lower_str(kind->member).find(lowNeedle) != std::string::npos) {
            return world.find(eid);
        }
    }
    return nullptr;
}

void dump_creatures(world::World& world, world::SpaceId space, const std::string& tag) {
    int n = 0;
    for (const auto& [eid, entity] : world.entities()) {
        if (entity.kind != world::EntityKind::creature || entity.space != space) {
            continue;
        }
        const gamedata::CreatureKind* kind = entity.creature.kind;
        std::cout << tag << " creature id=" << eid << " dead=" << entity.creature.dead
                  << " kind=" << (kind ? kind->id : "?")
                  << " vitals=" << (kind ? kind->vitals : "?")
                  << " cat=" << (kind ? kind->category : "?")
                  << " member=" << (kind ? kind->member : "?")
                  << " pos=" << entity.position.x << "," << entity.position.y << "," << entity.position.z << "\n";
        ++n;
    }
    if (n == 0) {
        std::cout << tag << " no creatures in space " << static_cast<unsigned>(space) << "\n";
    }
}

void pump_seconds(ServerHost& host, FakeClient& client, int seconds) {
    for (int i = 0; i < seconds * 5; ++i) {
        host.clock.advance(std::chrono::milliseconds(200));
        host.steps(1, {&client});
    }
}

struct TrialSpec {
    const char* mode;
    const char* bossNeedle;
    state::WorldPosition moveTo{};
    bool hasMoveTo{false};
};

void run_solo_trial(const char* tag, ServerHost& host, FakeClient& client, const std::string& charId, const TrialSpec& spec) {
    const std::string prefix = std::string(tag) + " (" + spec.mode + "): ";
    const auto& ec = host.world.encounters().counts();
    std::cout << prefix << "before enter placements=" << ec.placements << " taken=" << ec.taken
              << " made=" << ec.made << " membersMade=" << ec.membersMade
              << " levelAvail=";
    if (std::string(spec.mode) == "QuestNihilo") std::cout << host.world.levels().available("nw_ori_gc_questnihilo");
    else if (std::string(spec.mode) == "QuestMotherwell") std::cout << host.world.levels().available("nw_ori_eg_questmotherwell");
    else if (std::string(spec.mode) == "QuestLiang") std::cout << host.world.levels().available("nw_ori_er_questliang");
    else std::cout << "n/a";
    std::cout << " encountersLoaded=" << host.encounters.loaded() << " err=" << host.encounters.error() << std::endl;
    check(host.world.instances().mode_runs(spec.mode), prefix + "Instances::mode_runs is true");

    const world::InstanceResult entered = host.world.instances().enter_mode(charId, spec.mode);
    check(entered.error == world::InstanceError::none, prefix + "enter_mode succeeds");
    if (entered.error != world::InstanceError::none) {
        std::cout << prefix << "enter error=" << static_cast<int>(entered.error) << "\n";
        return;
    }
    world::Entity* player = host.world.find_character(charId);
    check(player != nullptr && player->space != world::kMainSpace, prefix + "character moved into instance space");
    if (player == nullptr) {
        return;
    }
    const world::SpaceId space = player->space;
    if (spec.hasMoveTo) {
        (void)host.world.travel(charId, spec.moveTo, world::TravelScreen::off);
    }

    player = host.world.find_character(charId);
    if (player != nullptr) {
        world::PositionTrack track;
        const world::PositionVerdict verdict = host.world.report_position(
            player->owner, world::PositionReport{1, player->position, wire_height(player->position.z)}, track);
        check(verdict == world::PositionVerdict::accepted, prefix + "client position report accepted");
        player = host.world.find_character(charId);
        check(player != nullptr && !player->positionEstimated, prefix + "positionEstimated cleared by client report");
    }

    world::Entity* boss = nullptr;
    for (int s = 0; s < 20 && boss == nullptr; ++s) {
        pump_seconds(host, client, 1);
        boss = find_boss(host.world, space, spec.bossNeedle);
    }
    check(boss != nullptr, prefix + "boss spawned in instance space (" + spec.bossNeedle + ")");
    if (boss == nullptr) {
        dump_creatures(host.world, space, prefix);
        const auto& ec2 = host.world.encounters().counts();
        const world::Instance* inst = host.world.instances().instance_of(charId);
        std::cout << prefix << "after wait made=" << ec2.made << " membersMade=" << ec2.membersMade
                  << " spawnsSkipped=" << ec2.spawnsSkipped << " content=" << (inst ? inst->content : false) << std::endl;
        int kinds = 0;
        for (const auto& [eid, entity] : host.world.entities()) {
            if (entity.space != space) continue;
            std::cout << prefix << "entity kind=" << static_cast<int>(entity.kind) << " name=" << entity.name << std::endl;
            if (++kinds > 12) break;
        }
        player = host.world.find_character(charId);
        if (player != nullptr) {
            std::cout << prefix << "player pos=" << player->position.x << "," << player->position.y << "," << player->position.z << "\n";
        }
    } else {
        const std::uint64_t succeededBefore = host.world.encounters().counts().succeeded;
        player = host.world.find_character(charId);
        const world::EntityId attacker = player != nullptr ? player->id : 0;
        (void)host.world.creatures().hurt(boss->id, 1000000.0F, attacker);
        boss = host.world.find(boss->id);
        check(boss == nullptr || boss->creature.dead, prefix + "boss defeated");
        for (int s = 0; s < 12 && host.world.encounters().counts().succeeded == succeededBefore; ++s) {
            pump_seconds(host, client, 1);
        }
        check(host.world.encounters().counts().succeeded > succeededBefore, prefix + "encounter succeeded after boss defeat");
    }

    const world::InstanceResult left = host.world.instances().leave(charId);
    check(left.error == world::InstanceError::none, prefix + "leave returns cleanly");
    player = host.world.find_character(charId);
    check(player != nullptr && player->space == world::kMainSpace, prefix + "character returned to main world");
}

void p5a1_gawain_and_crosspiece(const Options&) {
    ServerHost host;
    load_phase5a_data(host);

    const gamedata::CreatureKind* ezraKind = host.creatures.find_kind("AncientGuardian_Heavy_Named_00");
    check(ezraKind != nullptr && ezraKind->category == "AncientGuardian_Heavy_Named_00",
          "P5A1: Ezra (AncientGuardian_Heavy_Named_00) kind injected on main-world load");
    bool hasEzraSpawn = false;
    for (const gamedata::SpawnPoint& sp : host.creatures.spawn_points()) {
        if (sp.id == "phase5a-ezra-forgemaster-99a-msq-10") {
            hasEzraSpawn = true;
            check(std::fabs(sp.position.x - 9507.122F) < 1.0F && std::fabs(sp.position.y - 3986.593F) < 1.0F,
                  "P5A1: Ezra spawn positioned at Ezra Forge");
        }
    }
    check(hasEzraSpawn, "P5A1: Ezra spawn point exists in main-world creatures");

    check(host.quests.objective("99A_MSQ_10_GetCrosspiece") != nullptr, "P5A1: 99A_MSQ_10_GetCrosspiece exists in quest-data");
    const gamedata::QuestTask* dropTask = nullptr;
    for (const gamedata::QuestTask& task : host.quests.tasks()) {
        if (lower_str(task.id) == "99a_msq_10_03_defeatezragethammer") {
            dropTask = &task;
            break;
        }
    }
    check(dropTask != nullptr && dropTask->itemName == "Azoth_Staff_Crook"
              && std::find(dropTask->dropSources.begin(), dropTask->dropSources.end(), "ancientguardian_heavy_named_00")
                     != dropTask->dropSources.end(),
          "P5A1: 99a_msq_10_03_defeatezragethammer drops Azoth_Staff_Crook from ancientguardian_heavy_named_00");
    check(host.catalog.find("Azoth_Staff_Crook") != nullptr, "P5A1: Azoth_Staff_Crook exists in item-catalog");

    Player p = add_player(host.store, "76561198000005901", "PhaseFiveAOne", "p5a1-hero", "P5A1Hero", std::nullopt);
    FakeClient client(27501);
    host.enter(client, p.registration());
    host.steps(4, {&client});


    world::Entity* hero = host.world.find_character(p.characterId);
    check(hero != nullptr, "P5A1: character in world for Ezra drop");
    if (hero != nullptr) {
        const world::QuestResult granted = host.world.quests().grant(*hero, "99A_MSQ_10_GetCrosspiece", "command", 0);
        check(granted.ok(), "P5A1: 99A_MSQ_10_GetCrosspiece granted");
        const world::QuestResult advanced = host.world.quests().advance(*hero, "99A_MSQ_10_GetCrosspiece", "99a_msq_10_03_defeatezragethammer");
        check(advanced.ok(), "P5A1: advanced to 99a_msq_10_03_defeatezragethammer");
        const state::WorldPosition ezraAt{9507.122F, 3986.593F, 125.443F};
        (void)host.world.travel(p.characterId, ezraAt, world::TravelScreen::off);
        hero = host.world.find_character(p.characterId);
        if (hero != nullptr) {
            world::PositionTrack track;
            (void)host.world.report_position(hero->owner, world::PositionReport{1, hero->position, wire_height(hero->position.z)}, track);
        }
        pump_seconds(host, client, 2);
        world::Entity* ezra = find_boss(host.world, world::kMainSpace, "ancientguardian_heavy_named_00");
        if (ezra == nullptr) {
            const world::CreatureResult spawned = host.world.creatures().spawn("AncientGuardian_Heavy_Named_00", ezraAt, 0.0F);
            std::cout << "P5A1: Ezra command spawn error=" << static_cast<int>(spawned.error) << std::endl;
            ezra = find_boss(host.world, world::kMainSpace, "ancientguardian_heavy_named_00");
        }
        check(ezra != nullptr, "P5A1: Ezra (AncientGuardian_Heavy_Named_00) is in the main world");
        if (ezra != nullptr) {
            hero = host.world.find_character(p.characterId);
            (void)host.world.creatures().hurt(ezra->id, 1000000.0F, hero != nullptr ? hero->id : 0);
            pump_seconds(host, client, 2);
        }
        bool gotCrook = false;
        for (const state::ItemRow& item : host.store.list_items(p.characterId)) {
            if (item.itemId == "Azoth_Staff_Crook") {
                gotCrook = true;
            }
        }
        for (const auto& [owner, bag] : host.store.list_loot_bags()) {
            if (owner != p.characterId) {
                continue;
            }
            std::cout << "P5A1 loot bag source=" << bag.source << " items=" << bag.items.size() << std::endl;
            for (const state::ItemRow& item : bag.items) {
                std::cout << "P5A1 loot item " << item.itemId << " qty=" << item.quantity << std::endl;
                if (item.itemId == "Azoth_Staff_Crook") {
                    gotCrook = true;
                }
            }
        }
        check(gotCrook, "P5A1: killing Ezra drops Azoth_Staff_Crook");
        if (!gotCrook) {
            for (const state::ItemRow& item : host.store.list_items(p.characterId)) {
                std::cout << "P5A1 item " << item.itemId << " qty=" << item.quantity << std::endl;
            }
        }
    }

    run_solo_trial("P5A1", host, client, p.characterId, {"QuestGawain", "lost_monarch", {6856.17F, 2932.42F, 78.25F}, true});

}

void p5a2_nihilo_and_motherwell(const Options&) {
    ServerHost host;
    load_phase5a_data(host);

    Player p = add_player(host.store, "76561198000005902", "PhaseFiveATwo", "p5a2-hero", "P5A2Hero", std::nullopt);
    FakeClient client(27502);
    host.enter(client, p.registration());
    host.steps(4, {&client});

    run_solo_trial("P5A2", host, client, p.characterId, {"QuestNihilo", "corrupted_leviathan", {}, false});
    run_solo_trial("P5A2", host, client, p.characterId, {"QuestMotherwell", "elk_motherwell_stag", {1110.0F, 877.0F, 96.0F}, true});
}

void p5a3_liang_and_empress_zhou(const Options&) {
    ServerHost host;
    load_phase5a_data(host);

    Player p = add_player(host.store, "76561198000005903", "PhaseFiveAThree", "p5a3-hero", "P5A3Hero", std::nullopt);
    FakeClient client(27503);
    host.enter(client, p.registration());
    host.steps(4, {&client});

    run_solo_trial("P5A3", host, client, p.characterId, {"QuestLiang", "abominable_liang", {}, false});
    run_solo_trial("P5A3", host, client, p.characterId, {"QuestEmpressZhou", "dynasty_empress_solo", {5271.67F, 4374.79F, 46.13F}, true});
}

void p5a4_varlaam_morgaine_and_yonas(const Options&) {
    ServerHost host;
    load_phase5a_data(host);

    Player p = add_player(host.store, "76561198000005904", "PhaseFiveAFour", "p5a4-hero", "P5A4Hero", std::nullopt);
    FakeClient client(27504);
    host.enter(client, p.registration());
    host.steps(4, {&client});

    run_solo_trial("P5A4", host, client, p.characterId, {"QuestVarlaam", "werewolf_lord", {2365.0F, 4768.0F, 187.14F}, true});
    run_solo_trial("P5A4", host, client, p.characterId, {"QuestMorgaine", "upyr_morgaine", {3548.0F, 4877.0F, 235.0F}, true});
    world::Entity* yonasHero = host.world.find_character(p.characterId);
    check(yonasHero != nullptr, "P5A4: character in world for Yonas quest gate");
    if (yonasHero != nullptr) {
        const world::QuestResult granted = host.world.quests().grant(*yonasHero, "99E_MSQ_10_ToCaerDun", "command", 0);
        check(granted.ok(), "P5A4: 99E_MSQ_10_ToCaerDun granted");
        const world::QuestResult advanced = host.world.quests().advance(*yonasHero, "99E_MSQ_10_ToCaerDun", "99e_msq_10_d_04_04_02_03_01_kill_1_corruptedyonas");
        check(advanced.ok(), "P5A4: advanced to the Yonas boss kill task");
    }
    run_solo_trial("P5A4", host, client, p.characterId, {"QuestYonas", "yonas", {8809.51F, 6626.27F, 318.0F}, true});
}

} // namespace

std::vector<Case> phase5a_soul_trials_cases() {
    return {
        {"P5A1", "Phase 5A: QuestGawain solo trial and 99A_MSQ_10_GetCrosspiece Ezra drop source", p5a1_gawain_and_crosspiece},
        {"P5A2", "Phase 5A: QuestNihilo and QuestMotherwell own-level solo trials", p5a2_nihilo_and_motherwell},
        {"P5A3", "Phase 5A: QuestLiang and QuestEmpressZhou solo trials", p5a3_liang_and_empress_zhou},
        {"P5A4", "Phase 5A: QuestVarlaam, QuestMorgaine, and QuestYonas solo trials", p5a4_varlaam_morgaine_and_yonas},
    };
}

} // namespace soulwarden::backend::tests

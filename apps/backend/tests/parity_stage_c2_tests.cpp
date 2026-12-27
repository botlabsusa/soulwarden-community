// Stage C2 (Aeternum FTUE prologue completion) tests:
// - PC5: levels/ftue_v2/creatures.json & boss-encounters.json load via LevelSource::open and spawn Mariners, Legionnaires, Entities, and Lv 1 Thorpe.
// - PC6: Waterlogged Satchel rolls archetype-keyed FTUE_ArchetypesLoot1, Ancient Chest rolls LootSmallT1_FTUE_V2 (PotionHealthT1), and unlockdoor advances.
// - PC7: Killing Damned_Commander_FTUE (or alternate OTB cutscene) + completing 01_SoleSurvivor2 auto-hands off to kBeachStart with 06_getoffbeach and no baseline double-grant.
// - PC8: Mid-FTUE disconnect/reconnect resumes in ftue_v2 at saved FTUE position when ftuePrologue is true, and safely recovers to kBeachStart when false.

#include <algorithm>
#include <iostream>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "core/encoding/base64.h"
#include "gamedata/creature_data.h"
#include "gamedata/item_catalog.h"
#include "gamedata/level_data.h"
#include "gamedata/loot_tables.h"
#include "gamedata/progression_tables.h"
#include "gamedata/quest_data.h"
#include "gamedata/trigger_data.h"
#include "server/http/router.h"
#include "server/http/routes.h"
#include "state/creation_data.h"
#include "state/store.h"
#include "state/world.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/server_host.h"
#include "support/test_players.h"
#include "world/creatures.h"
#include "world/instances.h"
#include "world/inventory.h"
#include "world/item.h"
#include "world/quests.h"
#include "world/rewards.h"
#include "world/solo_tuning.h"
#include "world/world.h"

namespace soulwarden::backend::tests {
namespace {

using nlohmann::json;

std::filesystem::path game_data_dir() {
    const char* home = std::getenv("HOME");
    return std::filesystem::path(home != nullptr ? home : ".") / ".local/share/soulwarden/gamedata";
}

bool near(float a, float b, float tol = 0.05F) {
    return std::fabs(a - b) < tol;
}

struct CreatedCharacter {
    int status{0};
    std::string id;
};

CreatedCharacter create_character(server::http::Router& router, const std::string& personaId, const std::string& name,
                                  const std::string& archetype, std::optional<bool> skipFtue) {
    state::AppearanceNames appearance;
    appearance.fill("none");
    appearance[state::kAppearanceGender] = "Male";
    service::HttpRequest request;
    request.method = "POST";
    request.host = "gateway.test";
    request.path = "/prod/game/worlds/" + state::local_world().worldId + "/characters";
    request.target = request.path;
    request.headers.emplace_back("x-nw-auth", encoding::local_jwt(json{{"personaId", personaId}}.dump()));
    state::MenuDocument document;
    document.name = name;
    document.appearance = appearance;
    document.backstory = archetype;
    document.worldId = state::local_world().worldId;
    json body{{"Name", name}, {"CharacterCreationParams", state::make_menu_document(document)}};
    if (skipFtue) {
        body["SkipFtue"] = *skipFtue;
    }
    request.body = body.dump();
    std::string route;
    const service::HttpResponse reply = router.dispatch(request, route);
    CreatedCharacter created;
    created.status = reply.status;
    if (reply.status == 200) {
        created.id = json::parse(reply.body)["Character"]["CharacterId"].get<std::string>();
    }
    return created;
}

bool active_objective(const world::Entity& entity, const std::string& objective) {
    for (const world::QuestInstance& quest : entity.quests.active) {
        if (quest.objective == objective) {
            return true;
        }
    }
    return false;
}

std::uint32_t item_count_in_bag(state::Store& store, const std::string& id, const std::string& itemId) {
    std::uint32_t total = 0;
    for (const state::ItemRow& item : store.list_items(id)) {
        if (item.itemId == itemId && item.container == state::kContainerBag) {
            total += item.quantity;
        }
    }
    return total;
}

void load_full_ftue_data(ServerHost& host) {
    const std::filesystem::path dir = game_data_dir();
    (void)host.catalog.load((dir / "item-catalog.json").string());
    (void)host.progression.load((dir / "progression-tables.json").string());
    (void)host.creatures.load((dir / "creatures.json").string());
    (void)host.loot.load((dir / "loot-tables.json").string());
    (void)host.quests.load((dir / "quest-data.json").string());
    (void)host.triggers.load((dir / "trigger-data.json").string());
    host.levels.folder = gamedata::LevelFolder((dir / "levels").string());
}

void pc5_ftue_creatures_and_thorpe(const Options&) {
    const std::filesystem::path levels = game_data_dir() / "levels";
    gamedata::LevelFolder folder(levels.string());
    std::unique_ptr<gamedata::LevelData> data = folder.open("ftue_v2");
    check(data != nullptr && data->accepted(), "PC5: LevelSource::open('ftue_v2') accepts the level set");
    check(data != nullptr && data->creature_part().loaded, "PC5: levels/ftue_v2/creatures.json loads cleanly");
    if (data == nullptr || !data->creature_part().loaded) {
        return;
    }
    check(data->creatures().spawn_points().size() == 10, "PC5: ftue_v2 has 10 creature spawn points");
    check(data->creatures().kinds().size() == 4, "PC5: ftue_v2 has 4 creature kinds");
    check(data->boss_encounters().size() == 1 && data->boss_encounters()[0].vitalsId == "Damned_Commander_FTUE"
              && data->boss_encounters()[0].level == 1,
          "PC5: boss-encounters.json defines Lv 1 Damned_Commander_FTUE");

    ServerHost host;
    load_full_ftue_data(host);
    world::SoloTuning tuning = host.world.solo_tuning();
    tuning.ftuePrologue = true;
    std::string error;
    check(host.world.set_solo_tuning(tuning, &error), "PC5: ftuePrologue can be enabled");

    server::http::Router router;
    const server::http::Services services{host.store, "127.0.0.1:32210", "test-version", "", host.tables, host.world};
    server::http::register_gateway_routes(router, services);
    state::AccountOrigin origin{};
    const auto account = host.store.login_account("76561198000005501", "Parity C2 Spawns", false, origin);
    const CreatedCharacter created = create_character(router, account->personaId, "CTwoSpawns", "Archetype_Occultist", false);

    Player player;
    player.steamId = "76561198000005501";
    player.personaName = "Parity C2 Spawns";
    player.characterId = created.id;
    player.characterName = "CTwoSpawns";
    player.account = *account;
    FakeClient client(27201);
    host.enter(client, player.registration());
    host.steps(6, {&client});

    world::Entity* entity = host.world.find_character(created.id);
    check(entity != nullptr && host.world.instances().in_ftue(created.id), "PC5: character enters ftue_v2");
    if (entity == nullptr) {
        return;
    }
    const world::SpaceId ftueSpace = entity->space;
    std::set<std::string> seenKinds;
    float thorpeHp = 0.0F;
    std::uint32_t thorpeLevel = 0;

    const std::vector<state::WorldPosition> sweep = {
        {481.74F, 846.23F, 83.66F}, // Burning Ship Mariners
        {690.18F, 381.56F, 27.37F}, // Ruins Legionnaire 1
        {590.00F, 383.00F, 20.53F}, // Multi-enemy Ruins Legionnaire + Entities
        {483.27F, 219.25F, 20.36F}, // Thorpe Arena
    };
    for (const state::WorldPosition& pos : sweep) {
        (void)host.world.set_position(entity->id, pos, false);
        host.advance(std::chrono::milliseconds(1500));
        host.steps(4, {&client});
        host.world.for_each_near(ftueSpace, pos, 40.0F, [&](const world::Entity& e) {
            if (e.kind == world::EntityKind::creature && e.creature.kind != nullptr) {
                seenKinds.insert(e.creature.kind->id);
                if (e.creature.kind->id == "Damned_Commander_FTUE") {
                    thorpeHp = e.vitals.healthMax;
                    thorpeLevel = e.creature.level;
                }
            }
        });
    }

    check(seenKinds.count("Corrupted_Sailor_1H_Club_FTUE") == 1, "PC5: Burning Ship Corrupted Mariners spawn in ftue_v2");
    check(seenKinds.count("Legion_Legionnaire_FTUE") == 1, "PC5: Ruins Corrupted Legionnaires spawn in ftue_v2");
    check(seenKinds.count("Corruption_Entity_FTUE") == 1, "PC5: Ruins Corrupted Entities spawn in ftue_v2");
    check(seenKinds.count("Damned_Commander_FTUE") == 1, "PC5: Damned_Commander_FTUE spawns in Thorpe Arena");
    check(thorpeLevel == 1 && thorpeHp > 100.0F && thorpeHp < 1000.0F,
          "PC5: Damned_Commander_FTUE has solo-appropriate Lv 1 FTUE stats (not Lv 49 world-event Thorpe)");
}

void pc6_satchel_chest_and_door(const Options&) {
    ServerHost host;
    load_full_ftue_data(host);
    world::SoloTuning tuning = host.world.solo_tuning();
    tuning.ftuePrologue = true;
    std::string error;
    check(host.world.set_solo_tuning(tuning, &error), "PC6: ftuePrologue can be enabled");

    server::http::Router router;
    const server::http::Services services{host.store, "127.0.0.1:32210", "test-version", "", host.tables, host.world};
    server::http::register_gateway_routes(router, services);
    state::AccountOrigin origin{};
    const auto account = host.store.login_account("76561198000005502", "Parity C2 Satchel", false, origin);
    const CreatedCharacter created = create_character(router, account->personaId, "CTwoSatchel", "Archetype_Occultist", false);

    Player player;
    player.steamId = "76561198000005502";
    player.personaName = "Parity C2 Satchel";
    player.characterId = created.id;
    player.characterName = "CTwoSatchel";
    player.account = *account;
    FakeClient client(27202);
    host.enter(client, player.registration());
    host.steps(4, {&client});

    world::Entity* entity = host.world.find_character(created.id);
    check(entity != nullptr && host.world.instances().in_ftue(created.id), "PC6: Occultist enters ftue_v2");
    if (entity == nullptr) {
        return;
    }

    // Waterlogged Satchel: rolls FTUE_ArchetypesLoot1 for Archetype_Occultist
    const world::Instances::FtueLootResult satchel = host.world.instances().loot_ftue_satchel(created.id);
    check(satchel.ok, "PC6: Waterlogged Satchel loot succeeds");
    check(std::find(satchel.items.begin(), satchel.items.end(), "OccultistArchetype_2hStaffFire") != satchel.items.end(),
          "PC6: Satchel grants Occultist Fire Staff");
    check(std::find(satchel.items.begin(), satchel.items.end(), "OccultistArchetype_1hGauntletIce") != satchel.items.end(),
          "PC6: Satchel grants Occultist Ice Gauntlet");
    check(std::find(satchel.items.begin(), satchel.items.end(), "OccultistArchetypeHead") != satchel.items.end(),
          "PC6: Satchel grants Occultist Hood");
    check(item_count_in_bag(host.store, created.id, "OccultistArchetype_2hStaffFire") >= 1,
          "PC6: Fire Staff persisted in bag");
    const world::Instances::FtueLootResult satchelAgain = host.world.instances().loot_ftue_satchel(created.id);
    check(!satchelAgain.ok, "PC6: Satchel cannot be double-looted in the same ftue_v2 instance");

    // Temple Door (01_SoleSurvivor2_UnlockDoor) auto-unlocks FTUE_AncientRuins_Door and advances directly to EnterRuins_00_Trigger
    const world::QuestResult doorAdv =
        host.world.quests().advance(*entity, "01_SoleSurvivor2", "01_SoleSurvivor2_FTUE_EnterRuins_00_Trigger");
    const auto doorState = host.world.quests().task_state(*entity, "01_SoleSurvivor2", "01_SoleSurvivor2_UnlockDoor");
    check(doorAdv.ok() && doorState && (*doorState == world::quest_state::kComplete || *doorState == world::quest_state::kCompleteActive),
          "PC6: 01_SoleSurvivor2_UnlockDoor auto-completes without blocking progression");

    // Ancient Chest: rolls LootSmallT1_FTUE_V2 -> PotionHealthT1
    const std::uint32_t potionsBefore = item_count_in_bag(host.store, created.id, "PotionHealthT1");
    const world::QuestResult chestAdv =
        host.world.quests().advance(*entity, "01_SoleSurvivor2", "01_SoleSurvivor2_Tutorial_TakeChestLoot");
    check(chestAdv.ok(), "PC6: chest loot task activates cleanly");
    const world::Instances::FtueLootResult chest = host.world.instances().loot_ftue_chest(created.id);
    check(chest.ok && std::find(chest.items.begin(), chest.items.end(), "PotionHealthT1") != chest.items.end(),
          "PC6: Ancient Chest rolls LootSmallT1_FTUE_V2 and grants PotionHealthT1");
    check(item_count_in_bag(host.store, created.id, "PotionHealthT1") == potionsBefore + 1,
          "PC6: PotionHealthT1 persisted in bag");
    host.steps(2, {&client});
    const auto chestState = host.world.quests().task_state(*entity, "01_SoleSurvivor2", "01_SoleSurvivor2_Tutorial_TakeChestLoot");
    check(chestState && (*chestState == world::quest_state::kComplete || *chestState == world::quest_state::kCompleteActive),
          "PC6: Ancient Chest loot satisfies 01_SoleSurvivor2_Tutorial_TakeChestLoot");
}

void pc7_thorpe_kill_and_auto_handoff(const Options&) {
    ServerHost host;
    load_full_ftue_data(host);
    world::SoloTuning tuning = host.world.solo_tuning();
    tuning.ftuePrologue = true;
    tuning.beachArrivalBaseline = true; // Verify Stage A baseline is NOT double-granted on FTUE completion!
    std::string error;
    check(host.world.set_solo_tuning(tuning, &error), "PC7: ftuePrologue and beachArrivalBaseline enabled");

    server::http::Router router;
    const server::http::Services services{host.store, "127.0.0.1:32210", "test-version", "", host.tables, host.world};
    server::http::register_gateway_routes(router, services);
    state::AccountOrigin origin{};
    const auto account = host.store.login_account("76561198000005503", "Parity C2 Handoff", false, origin);
    const CreatedCharacter created = create_character(router, account->personaId, "CTwoHandoff", "Archetype_Occultist", false);

    Player player;
    player.steamId = "76561198000005503";
    player.personaName = "Parity C2 Handoff";
    player.characterId = created.id;
    player.characterName = "CTwoHandoff";
    player.account = *account;
    FakeClient client(27203);
    host.enter(client, player.registration());
    host.steps(4, {&client});

    world::Entity* entity = host.world.find_character(created.id);
    check(entity != nullptr && host.world.instances().in_ftue(created.id), "PC7: character enters ftue_v2");
    if (entity == nullptr) {
        return;
    }

    // Advance to KillCaptain step and deliver real Damned_Commander_FTUE kill credit
    const world::QuestResult killAdv = host.world.quests().advance(*entity, "01_SoleSurvivor2", "01_SoleSurvivor2_KillCaptain");
    check(killAdv.ok(), "PC7: 01_SoleSurvivor2_KillCaptain activates");
    const gamedata::LootVitals* thorpeVitals = host.loot.vitals_of("Damned_Commander_FTUE");
    const std::vector<std::string> categories =
        host.loot.kill_categories(thorpeVitals, "Damned_Commander_FTUE", "Damned_Commander_FTUE", true);
    world::Entity dummyThorpe;
    dummyThorpe.id = 0x9999ULL;
    host.world.quests().killed(dummyThorpe, {entity}, categories, "", 1001ULL);
    const auto killState = host.world.quests().task_state(*entity, "01_SoleSurvivor2", "01_SoleSurvivor2_KillCaptain");
    check(killState && (*killState == world::quest_state::kComplete || *killState == world::quest_state::kCompleteActive),
          "PC7: killing Damned_Commander_FTUE completes 01_SoleSurvivor2_KillCaptain");

    // Complete the final FTUE_Rez trigger + cinematic so 01_SoleSurvivor2 self-completes and auto-hands off to beach!
    const state::WorldPosition rezPos{484.2372F, 220.87F, 21.3629F};
    (void)host.world.set_position(entity->id, rezPos, false);
    entity = host.world.find_character(created.id);
    if (entity != nullptr) {
        entity->positionEstimated = false;
        host.world.quests().place_reported(*entity, 0, true);
        host.steps(3, {&client});
        std::uint32_t rezCrc = 0;
        if (const gamedata::QuestObjective* obj = host.quests.objective("01_SoleSurvivor2")) {
            for (const gamedata::QuestNode& node : obj->nodes) {
                if (node.task != gamedata::kNoTask && host.quests.task(node.task).id == "01_SoleSurvivor2_FTUE_Rez_cinematicComplete") {
                    rezCrc = host.quests.task(node.task).nameCrc;
                    break;
                }
            }
        }
        check(rezCrc != 0, "PC7: resolved FTUE_Rez cinematic CRC from quest-data.json");
        (void)host.world.quests().cinematic(*entity, rezCrc, false);
        (void)host.world.quests().cinematic(*entity, rezCrc, true);
        host.steps(4, {&client});
    }

    const auto stored = host.store.find_character(created.id);
    check(stored && stored->ftueCompleted, "PC7: 01_SoleSurvivor2 completion sets ftueCompleted true in SQLite");
    check(entity != nullptr && entity->ftueCompleted && entity->space == world::kMainSpace && !host.world.instances().in_ftue(created.id),
          "PC7: automatic handoff transitions character to kMainSpace");
    check(entity != nullptr && near(entity->position.x, world::kBeachStart.x) && near(entity->position.y, world::kBeachStart.y)
              && near(entity->position.z, world::kBeachStart.z),
          "PC7: automatic handoff places character at kBeachStart");
    check(entity != nullptr && active_objective(*entity, "06_getoffbeach"),
          "PC7: automatic handoff activates 06_getoffbeach");
    check(entity != nullptr && entity->progression.experience < 950 && entity->wallet.coin == 0
              && item_count_in_bag(host.store, created.id, "PotionHealthT1") == 0,
          "PC7: Stage A beachArrivalBaseline is NOT double-granted after FTUE completion");

    // Alternate Thorpe step: FTUE_01_SoleSurvivor2_OpeningTheBox_IGC instead of killing Damned_Commander_FTUE.
    {
        ServerHost altHost;
        load_full_ftue_data(altHost);
        world::SoloTuning altTuning = altHost.world.solo_tuning();
        altTuning.ftuePrologue = true;
        altTuning.beachArrivalBaseline = true;
        std::string altError;
        check(altHost.world.set_solo_tuning(altTuning, &altError), "PC7: alternate path enables ftuePrologue");
        server::http::Router altRouter;
        const server::http::Services altServices{altHost.store, "127.0.0.1:32210", "test-version", "", altHost.tables, altHost.world};
        server::http::register_gateway_routes(altRouter, altServices);
        state::AccountOrigin altOrigin{};
        const auto altAccount = altHost.store.login_account("76561198000005513", "Parity C2 OTB", false, altOrigin);
        const CreatedCharacter alt = create_character(altRouter, altAccount->personaId, "CTwoOtb", "Archetype_Occultist", false);
        Player altPlayer;
        altPlayer.steamId = "76561198000005513";
        altPlayer.personaName = "Parity C2 OTB";
        altPlayer.characterId = alt.id;
        altPlayer.characterName = "CTwoOtb";
        altPlayer.account = *altAccount;
        FakeClient altClient(27213);
        altHost.enter(altClient, altPlayer.registration());
        altHost.steps(4, {&altClient});
        world::Entity* altEntity = altHost.world.find_character(alt.id);
        check(altEntity != nullptr && altHost.world.instances().in_ftue(alt.id), "PC7: alternate path enters ftue_v2");
        if (altEntity != nullptr) {
            const world::QuestResult otbAdv =
                altHost.world.quests().advance(*altEntity, "01_SoleSurvivor2", "01_SoleSurvivor2_FTUE_OTB_cutsceneComplete");
            check(otbAdv.ok(), "PC7: alternate OpeningTheBox cutscene task activates");
            std::uint32_t otbCrc = 0;
            std::uint32_t altRezCrc = 0;
            if (const gamedata::QuestObjective* obj = altHost.quests.objective("01_SoleSurvivor2")) {
                for (const gamedata::QuestNode& node : obj->nodes) {
                    if (node.task == gamedata::kNoTask) {
                        continue;
                    }
                    const gamedata::QuestTask& task = altHost.quests.task(node.task);
                    if (task.id == "01_SoleSurvivor2_FTUE_OTB_cutsceneComplete") {
                        otbCrc = task.nameCrc;
                    }
                    if (task.id == "01_SoleSurvivor2_FTUE_Rez_cinematicComplete") {
                        altRezCrc = task.nameCrc;
                    }
                }
            }
            check(otbCrc != 0, "PC7: resolved OpeningTheBox cutscene CRC");
            const bool granted = altHost.world.quests().cutscene_requested(*altEntity, otbCrc);
            (void)altHost.world.quests().cutscene_started(*altEntity, otbCrc);
            (void)altHost.world.quests().cutscene_ended(*altEntity);
            const auto otbState =
                altHost.world.quests().task_state(*altEntity, "01_SoleSurvivor2", "01_SoleSurvivor2_FTUE_OTB_cutsceneComplete");
            check(granted && otbState && (*otbState == world::quest_state::kComplete || *otbState == world::quest_state::kCompleteActive),
                  "PC7: completing FTUE_01_SoleSurvivor2_OpeningTheBox_IGC finishes the Thorpe alternate step");
            const state::WorldPosition rezPos{484.2372F, 220.87F, 21.3629F};
            (void)altHost.world.set_position(altEntity->id, rezPos, false);
            altEntity = altHost.world.find_character(alt.id);
            if (altEntity != nullptr) {
                altEntity->positionEstimated = false;
                altHost.world.quests().place_reported(*altEntity, 0, true);
                altHost.steps(3, {&altClient});
                (void)altHost.world.quests().cinematic(*altEntity, altRezCrc, false);
                (void)altHost.world.quests().cinematic(*altEntity, altRezCrc, true);
                altHost.steps(4, {&altClient});
            }
        }
        altEntity = altHost.world.find_character(alt.id);
        const auto altStored = altHost.store.find_character(alt.id);
        check(altStored && altStored->ftueCompleted, "PC7: alternate OpeningTheBox path sets ftueCompleted true");
        check(altEntity != nullptr && altEntity->space == world::kMainSpace && near(altEntity->position.x, world::kBeachStart.x)
                  && near(altEntity->position.y, world::kBeachStart.y),
              "PC7: alternate OpeningTheBox path hands off to kBeachStart");
        check(altEntity != nullptr && active_objective(*altEntity, "06_getoffbeach"),
              "PC7: alternate OpeningTheBox path starts 06_getoffbeach");
    }
}

void pc8_mid_ftue_disconnect_recovery(const Options&) {
    ServerHost host;
    load_full_ftue_data(host);
    world::SoloTuning tuning = host.world.solo_tuning();
    tuning.ftuePrologue = true;
    std::string error;
    check(host.world.set_solo_tuning(tuning, &error), "PC8: ftuePrologue enabled");

    server::http::Router router;
    const server::http::Services services{host.store, "127.0.0.1:32210", "test-version", "", host.tables, host.world};
    server::http::register_gateway_routes(router, services);
    state::AccountOrigin origin{};
    const auto account = host.store.login_account("76561198000005504", "Parity C2 Recovery", false, origin);
    const CreatedCharacter created = create_character(router, account->personaId, "CTwoRecover", "Archetype_Occultist", false);

    Player player;
    player.steamId = "76561198000005504";
    player.personaName = "Parity C2 Recovery";
    player.characterId = created.id;
    player.characterName = "CTwoRecover";
    player.account = *account;

    const state::WorldPosition ruinsPos{690.18F, 381.56F, 27.37F};
    {
        FakeClient client1(27204);
        host.enter(client1, player.registration());
        host.steps(4, {&client1});
        world::Entity* entity = host.world.find_character(created.id);
        check(entity != nullptr && host.world.instances().in_ftue(created.id), "PC8: initial entry enters ftue_v2");
        if (entity != nullptr) {
            (void)host.world.set_position(entity->id, ruinsPos, false);
            (void)host.world.quests().advance(*entity, "01_SoleSurvivor2", "01_SoleSurvivor2_Combat_CorruptedLegionnaire1");
            const world::SessionId sid = entity->owner;
            check(host.world.leave(sid), "PC8: mid-FTUE disconnect succeeds");
        }
    }

    const auto afterLeave = host.store.find_character(created.id);
    check(afterLeave && !afterLeave->ftueCompleted && afterLeave->position
              && near(afterLeave->position->x, ruinsPos.x) && near(afterLeave->position->y, ruinsPos.y),
          "PC8: mid-FTUE disconnect persists saved ftue_v2 position in SQLite");

    // Reconnect with ftuePrologue == true -> resumes in ftue_v2 at saved Ruins position with 01_SoleSurvivor2 intact
    {
        FakeClient client2(27205);
        host.enter(client2, player.registration());
        host.steps(4, {&client2});
        world::Entity* entity = host.world.find_character(created.id);
        check(entity != nullptr && host.world.instances().in_ftue(created.id),
              "PC8: reconnect with ftuePrologue true re-enters ftue_v2");
        check(entity != nullptr && near(entity->position.x, ruinsPos.x) && near(entity->position.y, ruinsPos.y),
              "PC8: reconnect resumes at saved mid-FTUE position");
        check(entity != nullptr && active_objective(*entity, "01_SoleSurvivor2"),
              "PC8: reconnect keeps 01_SoleSurvivor2 active");
        const auto taskState = entity != nullptr
                                   ? host.world.quests().task_state(*entity, "01_SoleSurvivor2", "01_SoleSurvivor2_Combat_CorruptedLegionnaire1")
                                   : std::nullopt;
        check(taskState && *taskState == world::quest_state::kActive,
              "PC8: reconnect keeps 01_SoleSurvivor2 task progress intact");
        if (entity != nullptr) {
            (void)host.world.leave(entity->owner);
        }
    }

    // Now turn ftuePrologue OFF while character is still mid-FTUE, then reconnect -> safe recovery to kBeachStart in kMainSpace!
    tuning.ftuePrologue = false;
    check(host.world.set_solo_tuning(tuning, &error), "PC8: ftuePrologue turned off");
    {
        FakeClient client3(27206);
        host.enter(client3, player.registration());
        host.steps(4, {&client3});
        world::Entity* entity = host.world.find_character(created.id);
        check(entity != nullptr && entity->space == world::kMainSpace && !host.world.instances().in_ftue(created.id),
              "PC8: reconnect with ftuePrologue false enters kMainSpace");
        check(entity != nullptr && near(entity->position.x, world::kBeachStart.x) && near(entity->position.y, world::kBeachStart.y),
              "PC8: reconnect with ftuePrologue false recovers safely to kBeachStart (never stranded)");
    }
}


// ----- SD-52: the FTUE ship (Smoke, 2026-12-26 21:17-21:20 CT) -----

bool task_done(world::World& w, const world::Entity& entity, const std::string& task) {
    const auto state = w.quests().task_state(entity, "01_SoleSurvivor2", task);
    return state && (*state == world::quest_state::kComplete || *state == world::quest_state::kCompleteActive);
}

bool task_active(world::World& w, const world::Entity& entity, const std::string& task) {
    const auto state = w.quests().task_state(entity, "01_SoleSurvivor2", task);
    return state && *state == world::quest_state::kActive;
}

std::uint32_t task_crc(ServerHost& host, const std::string& taskId) {
    if (const gamedata::QuestObjective* obj = host.quests.objective("01_SoleSurvivor2")) {
        for (const gamedata::QuestNode& node : obj->nodes) {
            if (node.task != gamedata::kNoTask && host.quests.task(node.task).id == taskId) {
                return host.quests.task(node.task).nameCrc;
            }
        }
    }
    return 0;
}

void kill_kind(ServerHost& host, world::Entity& entity, const std::string& vitals, const std::string& category, std::uint64_t result) {
    const gamedata::LootVitals* row = host.loot.vitals_of(vitals);
    const std::vector<std::string> categories = host.loot.kill_categories(row, vitals, category, true);
    world::Entity dummy;
    dummy.id = 0x9900ULL + result;
    host.world.quests().killed(dummy, {&entity}, categories, "", 5000ULL + result);
}

void go_to(ServerHost& host, const std::string& id, FakeClient& client, const state::WorldPosition& pos) {
    world::Entity* entity = host.world.find_character(id);
    if (entity == nullptr) {
        return;
    }
    (void)host.world.set_position(entity->id, pos, false);
    entity = host.world.find_character(id);
    if (entity != nullptr) {
        entity->positionEstimated = false;
        host.world.quests().place_reported(*entity, 0, true);
    }
    host.steps(3, {&client});
}

void pc9_ship_deck_cinematics_and_mariner(const Options&) {
    // 1. Every ftue_v2 spawn sits on the floor the player walks (navigation data), not on a lower deck.
    const std::filesystem::path levels = game_data_dir() / "levels";
    gamedata::LevelFolder folder(levels.string());
    std::unique_ptr<gamedata::LevelData> data = folder.open("ftue_v2");
    check(data != nullptr && data->accepted() && data->creature_part().loaded, "PC9: ftue_v2 level set loads");
    if (data == nullptr || !data->creature_part().loaded) {
        return;
    }
    std::size_t mariners = 0;
    for (const gamedata::SpawnPoint& point : data->creatures().spawn_points()) {
        if (point.id.rfind("ftue-ship-mariner-", 0) == 0) {
            ++mariners;
            check(point.position.z > 89.0F && point.position.z < 90.0F,
                  "PC9: ship Mariner " + point.id + " stands on the deck (z 89.3-89.6), not 5.7 m below it (z 83.66)");
            check(point.position.x >= 470.0F && point.position.x <= 480.5F,
                  "PC9: ship Mariner " + point.id + " stands on the deck area the player walks (x 470-480)");
        }
        if (point.id == "ftue-boss-thorpe-0001") {
            check(point.position.z > 22.0F && point.position.z < 22.5F,
                  "PC9: Thorpe stands on the arena floor (z 22.22), not 1.9 m below it (z 20.36)");
        }
    }
    check(mariners == 3, "PC9: ftue_v2 has the 3 ship Mariners");
    check(!data->boss_encounters().empty() && data->boss_encounters()[0].posZ > 22.0F && data->boss_encounters()[0].posZ < 22.5F,
          "PC9: boss-encounters.json puts Thorpe on the arena floor");

    ServerHost host;
    load_full_ftue_data(host);
    world::SoloTuning tuning = host.world.solo_tuning();
    tuning.ftuePrologue = true;
    std::string error;
    check(host.world.set_solo_tuning(tuning, &error), "PC9: ftuePrologue can be enabled");
    server::http::Router router;
    const server::http::Services services{host.store, "127.0.0.1:32210", "test-version", "", host.tables, host.world};
    server::http::register_gateway_routes(router, services);
    state::AccountOrigin origin{};
    const auto account = host.store.login_account("76561198000005509", "Parity C2 Ship", false, origin);
    const CreatedCharacter created = create_character(router, account->personaId, "CTwoShip", "Archetype_Soldier", false);
    Player player;
    player.steamId = "76561198000005509";
    player.personaName = "Parity C2 Ship";
    player.characterId = created.id;
    player.characterName = "CTwoShip";
    player.account = *account;
    FakeClient client(27209);
    host.enter(client, player.registration());
    host.steps(6, {&client});
    world::Entity* entity = host.world.find_character(created.id);
    check(entity != nullptr && host.world.instances().in_ftue(created.id), "PC9: character enters ftue_v2");
    if (entity == nullptr) {
        return;
    }
    check(active_objective(*entity, "01_SoleSurvivor2"), "PC9: 01_SoleSurvivor2 is active at FTUE entry");

    // The spawned Mariners are on the deck in the world.
    std::size_t deckMariners = 0;
    std::size_t lowMariners = 0;
    host.world.for_each_near(entity->space, state::WorldPosition{477.0F, 846.0F, 89.4F}, 40.0F, [&](const world::Entity& e) {
        if (e.kind == world::EntityKind::creature && e.creature.kind != nullptr && e.creature.kind->id == "Corrupted_Sailor_1H_Club_FTUE") {
            if (e.position.z > 89.0F) {
                ++deckMariners;
            } else {
                ++lowMariners;
            }
        }
    });
    check(deckMariners == 3 && lowMariners == 0, "PC9: the 3 spawned ship Mariners are on the deck");

    const std::uint32_t intro = task_crc(host, "01_SoleSurvivor2_FTUE_Intro2_cinematicComplete");
    const std::uint32_t pccm = task_crc(host, "01_SoleSurvivor2_FTUE_PCCM_cutsceneComplete");
    check(intro != 0 && pccm != 0, "PC9: resolved the FTUE_Intro2 and ConfrontingCrewmember CRCs");

    // 2. Smoke's flow: the client starts FTUE_Intro2 and ends it 2 ms later while the level loads.
    (void)host.world.quests().cinematic(*entity, intro, false);
    (void)host.world.quests().cinematic(*entity, intro, true);
    check(task_done(host.world, *entity, "01_SoleSurvivor2_FTUE_Intro2_cinematicStart"), "PC9: the first FTUE_Intro2 start completes cinematicStart");
    check(!task_done(host.world, *entity, "01_SoleSurvivor2_FTUE_Intro2_cinematicComplete"),
          "PC9: the 2 ms abort of FTUE_Intro2 does not complete the intro");
    // The client asks for ConfrontingCrewmember before the intro is watched: no grant (as at 21:17:51 and 21:18:00).
    check(!host.world.quests().cutscene_requested(*entity, pccm), "PC9: ConfrontingCrewmember is not granted before FTUE_Intro2 is watched");
    host.advance(std::chrono::milliseconds(2100));
    host.steps(3, {&client});
    check(task_done(host.world, *entity, "01_SoleSurvivor2_FTUE_Intro2_timer"), "PC9: the 2 s intro timer completes");
    check(!task_done(host.world, *entity, "01_SoleSurvivor2_Container_BK2_FTUE_Intro2"),
          "PC9: the intro container still waits for the real end of FTUE_Intro2");
    // The client plays FTUE_Intro2 again and it ends normally.
    (void)host.world.quests().cinematic(*entity, intro, false);
    (void)host.world.quests().cinematic(*entity, intro, true);
    host.steps(2, {&client});
    check(task_done(host.world, *entity, "01_SoleSurvivor2_Container_BK2_FTUE_Intro2"), "PC9: the real end of FTUE_Intro2 completes the intro container");
    check(host.world.quests().cutscene_requested(*entity, pccm), "PC9: ConfrontingCrewmember is granted after FTUE_Intro2 is watched");
    check(host.world.quests().cutscene_started(*entity, pccm), "PC9: ConfrontingCrewmember starts");
    (void)host.world.quests().cutscene_ended(*entity);
    host.steps(2, {&client});
    check(task_done(host.world, *entity, "01_SoleSurvivor2_Container_IGC_FTUE_PCCM"), "PC9: the end of ConfrontingCrewmember completes its container");

    // 3. Task 11: Defeat the Corrupted Mariner.
    check(task_active(host.world, *entity, "01_SoleSurvivor2_Combat_CorruptedSailor"),
          "PC9: Task 11 (Defeat the Corrupted Mariner) is active after ConfrontingCrewmember");
    kill_kind(host, *entity, "Corrupted_Sailor_1H_Club_FTUE", "Corrupted_Sailor_1H_Club_FTUE", 1);
    host.steps(2, {&client});
    check(task_done(host.world, *entity, "01_SoleSurvivor2_Combat_CorruptedSailor"),
          "PC9: the kill of a Corrupted Mariner completes Task 11");
    check(task_active(host.world, *entity, "01_SoleSurvivor2_Combat_CorruptedSailors_Multi"),
          "PC9: Task 12 (Defeat the Corrupted Mariners, 2) is active after Task 11");
    kill_kind(host, *entity, "Corrupted_Sailor_1H_Club_FTUE", "Corrupted_Sailor_1H_Club_FTUE", 2);
    kill_kind(host, *entity, "Corrupted_Sailor_1H_Club_FTUE", "Corrupted_Sailor_1H_Club_FTUE", 3);
    host.steps(2, {&client});
    check(task_done(host.world, *entity, "01_SoleSurvivor2_Combat_CorruptedSailors_Multi"), "PC9: two more Mariner kills complete Task 12");
    check(task_done(host.world, *entity, "01_SoleSurvivor2_Container_Tutorial1"), "PC9: Container_Tutorial1 completes after the ship fight");
}

void dump_tasks(ServerHost& host, const world::Entity& entity, const char* label) {
    std::string line;
    if (const gamedata::QuestObjective* obj = host.quests.objective("01_SoleSurvivor2")) {
        for (std::size_t i = 0; i < obj->nodes.size(); ++i) {
            const gamedata::QuestNode& node = obj->nodes[i];
            if (node.task == gamedata::kNoTask) {
                continue;
            }
            const std::string& id = host.quests.task(node.task).id;
            const auto state = host.world.quests().task_state(entity, "01_SoleSurvivor2", id);
            if (state && *state == world::quest_state::kActive) {
                line += " [" + std::to_string(i) + "] " + id;
            }
        }
    }
    std::cout << "PC10 dump " << label << ": active tasks:" << (line.empty() ? " (none)" : line) << "\n";
}

void pc10_full_ftue_walk_to_beach(const Options&) {
    ServerHost host;
    load_full_ftue_data(host);
    world::SoloTuning tuning = host.world.solo_tuning();
    tuning.ftuePrologue = true;
    std::string error;
    check(host.world.set_solo_tuning(tuning, &error), "PC10: ftuePrologue can be enabled");
    server::http::Router router;
    const server::http::Services services{host.store, "127.0.0.1:32210", "test-version", "", host.tables, host.world};
    server::http::register_gateway_routes(router, services);
    state::AccountOrigin origin{};
    const auto account = host.store.login_account("76561198000005510", "Parity C2 Walk", false, origin);
    const CreatedCharacter created = create_character(router, account->personaId, "CTwoWalk", "Archetype_Soldier", false);
    Player player;
    player.steamId = "76561198000005510";
    player.personaName = "Parity C2 Walk";
    player.characterId = created.id;
    player.characterName = "CTwoWalk";
    player.account = *account;
    FakeClient client(27210);
    host.enter(client, player.registration());
    host.steps(6, {&client});
    world::Entity* entity = host.world.find_character(created.id);
    check(entity != nullptr && host.world.instances().in_ftue(created.id), "PC10: character enters ftue_v2");
    if (entity == nullptr) {
        return;
    }
    const std::uint32_t intro = task_crc(host, "01_SoleSurvivor2_FTUE_Intro2_cinematicComplete");
    const std::uint32_t pccm = task_crc(host, "01_SoleSurvivor2_FTUE_PCCM_cutsceneComplete");
    (void)host.world.quests().cinematic(*entity, intro, false);
    (void)host.world.quests().cinematic(*entity, intro, true);
    host.advance(std::chrono::milliseconds(2100));
    host.steps(3, {&client});
    (void)host.world.quests().cinematic(*entity, intro, false);
    (void)host.world.quests().cinematic(*entity, intro, true);
    host.steps(2, {&client});
    (void)host.world.quests().cutscene_requested(*entity, pccm);
    (void)host.world.quests().cutscene_started(*entity, pccm);
    (void)host.world.quests().cutscene_ended(*entity);
    host.steps(2, {&client});
    for (std::uint64_t i = 1; i <= 3; ++i) {
        kill_kind(host, *entity, "Corrupted_Sailor_1H_Club_FTUE", "Corrupted_Sailor_1H_Club_FTUE", 10 + i);
    }
    host.steps(2, {&client});
    dump_tasks(host, *entity, "after ship fight");

    auto cinematic = [&](const std::string& task) {
        const std::uint32_t crc = task_crc(host, task);
        (void)host.world.quests().cinematic(*entity, crc, false);
        (void)host.world.quests().cinematic(*entity, crc, true);
        host.steps(2, {&client});
    };
    auto cutscene = [&](const std::string& task) {
        const std::uint32_t crc = task_crc(host, task);
        (void)host.world.quests().cutscene_requested(*entity, crc);
        (void)host.world.quests().cutscene_started(*entity, crc);
        (void)host.world.quests().cutscene_ended(*entity);
        host.steps(2, {&client});
    };
    auto wait = [&](int ms) {
        host.advance(std::chrono::milliseconds(ms));
        host.steps(3, {&client});
    };

    // After the mast fall: Intro3 cinematic, S1 water cutscene, longsword removed, then the swim.
    wait(2500);
    cinematic("01_SoleSurvivor2_FTUE_Intro3_cinematicComplete");
    dump_tasks(host, *entity, "after Intro3");
    cutscene("01_SoleSurvivor2_FTUE_S1_cutsceneComplete");
    dump_tasks(host, *entity, "after S1");
    check(task_done(host.world, *entity, "01_SoleSurvivor2_Container_Boat"), "PC10: Container_Boat completes after the ship sequence");

    const std::vector<std::pair<std::string, state::WorldPosition>> route = {
        {"dash", {755.59F, 342.64F, 20.0F}},
        {"tr", {725.41F, 358.08F, 20.0F}},
        {"satchel", {720.68F, 356.98F, 19.97F}},
        {"ruins00", {714.25F, 379.70F, 24.05F}},
        {"first fight", {690.18F, 381.56F, 27.37F}},
        {"first failsafe", {660.89F, 396.27F, 27.55F}},
        {"chest discovery", {663.02F, 407.28F, 27.55F}},
        {"chest", {663.95F, 414.02F, 26.49F}},
        {"second failsafe", {599.54F, 401.25F, 21.76F}},
        {"climb", {595.99F, 385.82F, 20.53F}},
        {"third failsafe", {569.30F, 373.32F, 26.30F}},
        {"skill failsafe", {564.84F, 371.00F, 26.86F}},
        {"vista", {516.0F, 371.0F, 45.56F}},
        {"stairs", {487.10F, 349.12F, 38.47F}},
        {"cave", {479.59F, 294.95F, 36.52F}},
        {"cave midpoint", {465.32F, 266.99F, 35.86F}},
        {"fountain", {477.73F, 232.44F, 22.36F}},
        {"thorpe", {483.27F, 219.25F, 22.22F}},
        {"rez", {484.24F, 220.87F, 21.36F}},
    };
    bool satchelDone = false;
    bool chestDone = false;
    for (const auto& [label, pos] : route) {
        entity = host.world.find_character(created.id);
        if (entity == nullptr || !host.world.instances().in_ftue(created.id)) {
            break;
        }
        go_to(host, created.id, client, pos);
        entity = host.world.find_character(created.id);
        if (entity == nullptr) {
            break;
        }
        if (label == "satchel" && !satchelDone) {
            // Live path only: Instances::tick grants the satchel by proximity while a pickup task is active.
            satchelDone = true;
            host.steps(6, {&client});
            const auto held = host.world.inventory().holdings(created.id);
            bool hasLongsword = false;
            bool hasHatchet = false;
            std::string bagLine;
            if (held) {
                for (std::size_t i = 0; i < held->bag.slots.size(); ++i) {
                    if (!held->bag.slots[i].item) {
                        continue;
                    }
                    const std::string& itemId = held->bag.slots[i].item->itemId;
                    bagLine += " [" + std::to_string(i) + "]" + itemId;
                    if (itemId == "SoldierArchetype_1hLongsword") {
                        hasLongsword = true;
                    }
                    if (itemId == "SoldierArchetype_1hHatchet") {
                        hasHatchet = true;
                    }
                }
                for (const auto& [slot, eq] : held->equipment.slots) {
                    if (eq.item) {
                        bagLine += " eq[" + std::to_string(slot) + "]" + eq.item->itemId;
                        if (eq.item->itemId == "SoldierArchetype_1hLongsword") {
                            hasLongsword = true;
                        }
                        if (eq.item->itemId == "SoldierArchetype_1hHatchet") {
                            hasHatchet = true;
                        }
                    }
                }
            }
            std::cout << "PC10 holdings satchel:" << bagLine << "\n";
            check(hasLongsword && hasHatchet, "PC10: walking to the satchel gives the Soldier longsword and hatchet");
            auto equipNamed = [&](const std::string& want, std::uint32_t paperdollSlot) {
                const auto now = host.world.inventory().holdings(created.id);
                if (!now) {
                    return false;
                }
                for (const auto& [slot, eq] : now->equipment.slots) {
                    if (eq.item && eq.item->itemId == want) {
                        return true;
                    }
                }
                for (std::size_t i = 0; i < now->bag.slots.size(); ++i) {
                    if (now->bag.slots[i].item && now->bag.slots[i].item->itemId == want) {
                        return host.world.inventory().equip(created.id, static_cast<std::uint32_t>(i), paperdollSlot).ok();
                    }
                }
                return false;
            };
            check(equipNamed("SoldierArchetype_1hLongsword", world::paperdoll::kMainHand1),
                  "PC10: the Soldier equips the archetype longsword");
            check(equipNamed("SoldierArchetype_1hHatchet", world::paperdoll::kMainHand1 + 2),
                  "PC10: the Soldier equips the archetype hatchet");
            host.steps(4, {&client});
            entity = host.world.find_character(created.id);
        }
        if (label == "chest" && !chestDone) {
            // Live path only: proximity grants the ancient chest while Tutorial_TakeChestLoot is active.
            chestDone = true;
            host.steps(6, {&client});
            const auto held = host.world.inventory().holdings(created.id);
            bool potion = false;
            if (held) {
                for (const auto& slot : held->bag.slots) {
                    if (slot.item && slot.item->itemId == "PotionHealthT1") {
                        potion = true;
                    }
                }
                for (const auto& [slot, eq] : held->equipment.slots) {
                    (void)slot;
                    if (eq.item && eq.item->itemId == "PotionHealthT1") {
                        potion = true;
                    }
                }
            }
            check(potion, "PC10: walking to the ancient chest gives PotionHealthT1");
        }
        if (label == "first fight" || label == "chest") {
            kill_kind(host, *entity, "Legion_Legionnaire_FTUE", "Legion_Legionnaire", 30);
            kill_kind(host, *entity, "Legion_Legionnaire_FTUE", "Legion_Legionnaire", 31);
            host.steps(2, {&client});
        }
        if (label == "second failsafe" || label == "climb" || label == "third failsafe") {
            for (std::uint64_t i = 0; i < 4; ++i) {
                kill_kind(host, *entity, "Corruption_Entity_FTUE", "Corruption_Entity_FTUE", 40 + i);
            }
            kill_kind(host, *entity, "Legion_Legionnaire_FTUE", "Legion_Legionnaire", 50);
            host.steps(2, {&client});
        }
        if (label == "vista") {
            wait(1000);
            cinematic("01_SoleSurvivor2_VistaIGC_cinematic_timer");
        }
        if (label == "fountain") {
            cutscene("01_SoleSurvivor2_FTUE_TF_cutsceneComplete");
        }
        if (label == "thorpe") {
            kill_kind(host, *entity, "Damned_Commander_FTUE", "Damned_Commander_FTUE", 60);
            host.steps(2, {&client});
        }
        if (label == "rez") {
            cinematic("01_SoleSurvivor2_FTUE_Rez_cinematicComplete");
        }
        entity = host.world.find_character(created.id);
        if (entity != nullptr) {
            dump_tasks(host, *entity, label.c_str());
        }
        wait(16000);
        entity = host.world.find_character(created.id);
        if (entity != nullptr) {
            dump_tasks(host, *entity, (label + " +16s").c_str());
        }
    }
    host.steps(4, {&client});
    entity = host.world.find_character(created.id);
    const auto stored = host.store.find_character(created.id);
    check(stored && stored->ftueCompleted, "PC10: the full 01_SoleSurvivor2 walk completes the FTUE");
    check(entity != nullptr && entity->space == world::kMainSpace, "PC10: the walk ends in the main world");
    check(entity != nullptr && near(entity->position.x, world::kBeachStart.x, 1.0F) && near(entity->position.y, world::kBeachStart.y, 1.0F),
          "PC10: the walk ends at kBeachStart");
    check(entity != nullptr && active_objective(*entity, "06_getoffbeach"), "PC10: 06_getoffbeach is active on the beach");
}

} // namespace

std::vector<Case> parity_stage_c2_cases() {
    return {
        {"PC5", "ftue_v2 creatures.json & boss-encounters.json spawn Mariners, Legionnaires, Entities, and Lv 1 Thorpe", pc5_ftue_creatures_and_thorpe},
        {"PC6", "Waterlogged Satchel rolls archetype loot, Ancient Chest grants PotionHealthT1, and unlockdoor advances", pc6_satchel_chest_and_door},
        {"PC7", "Damned_Commander_FTUE kill & 01_SoleSurvivor2 completion auto-hand off to kBeachStart without baseline double-grant", pc7_thorpe_kill_and_auto_handoff},
        {"PC8", "Mid-FTUE disconnect/reconnect resumes in ftue_v2 when enabled and recovers to kBeachStart when disabled", pc8_mid_ftue_disconnect_recovery},
        {"PC9", "ftue_v2 ship Mariners on the deck, FTUE_Intro2 -> ConfrontingCrewmember order, and Task 11 advances on a Mariner kill", pc9_ship_deck_cinematics_and_mariner},
        {"PC10", "full 01_SoleSurvivor2 walk from FTUE entry through Thorpe to kBeachStart", pc10_full_ftue_walk_to_beach},
    };
}

} // namespace soulwarden::backend::tests

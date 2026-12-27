// Stage C1 (Aeternum FTUE prologue) tests:
// - PC1: levels/ftue_v2 loads via LevelSource::open with an accepted manifest, playerSpawn, navigation, heights, interactions.
// - PC2: ftuePrologue false keeps the beach start; ftuePrologue true with SkipFtue true also starts on the beach.
// - PC3: ftuePrologue true with SkipFtue false starts the prologue and routes world entry into ftue_v2.
// - PC4: 01_SoleSurvivor2 starts for the prologue character, an FTUE trigger advances inside ftue_v2, and complete_ftue returns to the beach.

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <memory>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "core/encoding/base64.h"
#include "gamedata/item_catalog.h"
#include "gamedata/level_data.h"
#include "gamedata/progression_tables.h"
#include "gamedata/quest_data.h"
#include "gamedata/trigger_data.h"
#include "server/http/admin_access.h"
#include "server/http/request_handler.h"
#include "server/http/router.h"
#include "server/http/routes.h"
#include "server/hub/wire.h"
#include "state/creation_data.h"
#include "state/store.h"
#include "state/world.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/server_host.h"
#include "support/test_players.h"
#include "world/instances.h"
#include "world/quests.h"
#include "world/solo_tuning.h"
#include "world/world.h"

namespace soulwarden::backend::tests {
namespace {

using nlohmann::json;

constexpr const char* kAdminToken = "parity-stage-c1-admin-token-0123456789abcdef";

std::filesystem::path game_data_dir() {
    const char* home = std::getenv("HOME");
    return std::filesystem::path(home != nullptr ? home : ".") / ".local/share/soulwarden/gamedata";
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

std::map<std::string, std::uint32_t> ranks_of(state::Store& store, const std::string& id) {
    std::map<std::string, std::uint32_t> out;
    for (const state::SkillRows::Rank& rank : store.list_skills(id).ranks) {
        out[rank.name] = rank.rank;
    }
    return out;
}

std::uint32_t potions_of(state::Store& store, const std::string& id) {
    std::uint32_t total = 0;
    for (const state::ItemRow& item : store.list_items(id)) {
        if (item.itemId == "PotionHealthT1" && item.container == state::kContainerBag) {
            total += item.quantity;
        }
    }
    return total;
}

bool near(float a, float b) {
    return std::fabs(a - b) < 0.02F;
}

bool has_objective(state::Store& store, const std::string& id, const std::string& objective) {
    for (const state::QuestRow& row : store.list_quests(id)) {
        if (row.objective == objective) {
            return true;
        }
    }
    for (const state::QuestGrantRow& grant : store.list_quest_grants(id)) {
        if (grant.objective == objective) {
            return true;
        }
    }
    return false;
}

bool active_objective(const world::Entity& entity, const std::string& objective) {
    for (const world::QuestInstance& quest : entity.quests.active) {
        if (quest.objective == objective) {
            return true;
        }
    }
    return false;
}

struct LevelInfo {
    std::string level;
    std::string terrain;
    bool ok{false};
};

LevelInfo level_info(const Sent& sent) {
    LevelInfo info;
    server::hub::Reader reader(sent.body);
    info.level = reader.string();
    info.terrain = reader.string();
    for (int index = 0; index < 4; ++index) {
        reader.u32();
    }
    reader.u64();
    reader.size();
    reader.u8();
    reader.u8();
    reader.u8();
    reader.u8();
    reader.u64();
    info.ok = reader.ok() && reader.left() == 0 && sent.type == 1635;
    return info;
}

void load_play_data(ServerHost& host) {
    const std::filesystem::path dir = game_data_dir();
    (void)host.catalog.load((dir / "item-catalog.json").string());
    (void)host.progression.load((dir / "progression-tables.json").string());
    (void)host.quests.load((dir / "quest-data.json").string());
    (void)host.triggers.load((dir / "trigger-data.json").string());
    host.levels.folder = gamedata::LevelFolder((dir / "levels").string());
}

void pc1_level_set(const Options&) {
    const std::filesystem::path levels = game_data_dir() / "levels";
    gamedata::LevelFolder folder(levels.string());
    std::unique_ptr<gamedata::LevelData> data = folder.open("ftue_v2");
    check(data != nullptr && data->accepted(), "PC1: LevelSource::open(\"ftue_v2\") accepts the extracted level set");
    if (data == nullptr || !data->accepted()) {
        return;
    }
    check(data->terrain() == "coatlicue/ftue_v2", "PC1: the terrain of ftue_v2 is coatlicue/ftue_v2");
    check(data->has_player_spawn() && near(data->player_spawn()[0], 479.4876708984375F)
              && near(data->player_spawn()[1], 849.7000122070312F) && near(data->player_spawn()[2], 89.53244018554688F),
          "PC1: playerSpawn is the ship spawn (479.49, 849.70, 89.53)");
    check(data->navigation_part().loaded, "PC1: the navigation of ftue_v2 loads");
    check(data->height_part().loaded, "PC1: the terrain heights of ftue_v2 load");
    check(data->interaction_part().loaded, "PC1: the interaction data of ftue_v2 loads");
}

void pc2_beach_unchanged(const Options&) {
    ServerHost host;
    load_play_data(host);
    host.world.start_thread(std::chrono::milliseconds(1));
    server::http::Router router;
    const server::http::Services services{host.store, "127.0.0.1:32210", "test-version", "", host.tables, host.world};
    server::http::register_gateway_routes(router, services);
    server::http::AdminAccess access;
    check(access.add(kAdminToken, "76561198000005400"), "PC2: admin token");
    server::http::register_admin_routes(router, services, access);
    const auto admin = [&](const char* method, const std::string& body) {
        service::HttpRequest request;
        request.method = method;
        request.path = "/admin/v1/tuning";
        request.target = request.path;
        request.body = body;
        request.headers.emplace_back(server::http::kAdminTokenHeader, kAdminToken);
        return server::http::handle_request(router, request);
    };

    check(!host.world.solo_tuning().ftuePrologue, "PC2: ftuePrologue is false by default");
    const auto got = admin("GET", "");
    check(got.status == 200 && json::parse(got.body)["tuning"].contains("ftuePrologue")
              && !json::parse(got.body)["tuning"]["ftuePrologue"].get<bool>(),
          "PC2: GET /admin/v1/tuning shows ftuePrologue false");

    state::AccountOrigin origin{};
    const auto account = host.store.login_account("76561198000005401", "Parity C1 Beach", false, origin);
    const CreatedCharacter beach = create_character(router, account->personaId, "COneBeach", "Archetype_Occultist", std::nullopt);
    const auto row = host.store.find_character(beach.id);
    check(beach.status == 200 && row && row->ftueCompleted, "PC2: default creation completes the FTUE");
    check(row && row->position && near(row->position->x, world::kBeachStart.x) && near(row->position->y, world::kBeachStart.y)
              && near(row->position->z, world::kBeachStart.z),
          "PC2: default creation starts at the Windsward beach");
    check(has_objective(host.store, beach.id, "06_getoffbeach") && !has_objective(host.store, beach.id, "01_SoleSurvivor2"),
          "PC2: default creation grants the beach start objective, not 01_SoleSurvivor2");
    check(host.store.progress(beach.id).experience == 950 && potions_of(host.store, beach.id) == 3,
          "PC2: default creation applies the beach arrival baseline");

    const auto on = admin("POST", R"({"ftuePrologue":true})");
    check(on.status == 200 && json::parse(on.body)["tuning"]["ftuePrologue"].get<bool>() && host.world.solo_tuning().ftuePrologue,
          "PC2: POST /admin/v1/tuning ftuePrologue=true round-trips");
    const auto accountSkip = host.store.login_account("76561198000005402", "Parity C1 Skip", false, origin);
    const CreatedCharacter skipped = create_character(router, accountSkip->personaId, "COneSkip", "Archetype_Occultist", true);
    const auto skipRow = host.store.find_character(skipped.id);
    check(skipped.status == 200 && skipRow && skipRow->ftueCompleted, "PC2: SkipFtue true keeps ftueCompleted true");
    check(skipRow && skipRow->position && near(skipRow->position->x, world::kBeachStart.x)
              && near(skipRow->position->y, world::kBeachStart.y),
          "PC2: SkipFtue true starts at the Windsward beach");
    check(has_objective(host.store, skipped.id, "06_getoffbeach"), "PC2: SkipFtue true grants the beach start objective");
    check(host.store.progress(skipped.id).experience == 950 && potions_of(host.store, skipped.id) == 3,
          "PC2: SkipFtue true applies the beach arrival baseline");

    const auto off = admin("POST", R"({"ftuePrologue":false})");
    const auto again = admin("GET", "");
    check(off.status == 200 && again.status == 200 && !json::parse(again.body)["tuning"]["ftuePrologue"].get<bool>()
              && !host.world.solo_tuning().ftuePrologue,
          "PC2: POST /admin/v1/tuning ftuePrologue=false round-trips");

    const std::filesystem::path tmp = std::filesystem::temp_directory_path() / "soulwarden-pc2-solo-tuning.json";
    std::ofstream(tmp) << R"({"preset":"vanilla"})";
    world::SoloTuning older;
    std::string error;
    check(world::load_solo_tuning(tmp, older, error) && !older.ftuePrologue,
          "PC2: an older solo-tuning.json without ftuePrologue loads as false");
    std::filesystem::remove(tmp);
    host.world.stop_thread();
}

void pc3_prologue_entry(const Options&) {
    ServerHost host;
    load_play_data(host);
    world::SoloTuning tuning = host.world.solo_tuning();
    tuning.ftuePrologue = true;
    std::string error;
    check(host.world.set_solo_tuning(tuning, &error), "PC3: ftuePrologue can be turned on");

    server::http::Router router;
    const server::http::Services services{host.store, "127.0.0.1:32210", "test-version", "", host.tables, host.world};
    server::http::register_gateway_routes(router, services);
    state::AccountOrigin origin{};
    const auto account = host.store.login_account("76561198000005403", "Parity C1 Prologue", false, origin);
    const CreatedCharacter created = create_character(router, account->personaId, "COnePrologue", "Archetype_Occultist", false);
    const auto row = host.store.find_character(created.id);
    check(created.status == 200 && row && !row->ftueCompleted, "PC3: prologue creation leaves ftueCompleted false");
    check(row && row->position && near(row->position->x, 479.4876708984375F) && near(row->position->y, 849.7000122070312F)
              && near(row->position->z, 89.53244018554688F),
          "PC3: prologue creation starts at the ftue_v2 ship spawn");
    check(has_objective(host.store, created.id, "01_SoleSurvivor2") && !has_objective(host.store, created.id, "06_getoffbeach"),
          "PC3: prologue creation grants 01_SoleSurvivor2 and not the beach start objective");
    check(host.store.progress(created.id).experience == 0 && potions_of(host.store, created.id) == 0,
          "PC3: prologue creation skips the beach arrival baseline");
    const auto ranks = ranks_of(host.store, created.id);
    check(ranks.count("Jewelcrafting") == 1 && ranks.at("Jewelcrafting") == 50 && ranks.count("Mining") == 1
              && ranks.at("Mining") == 50 && ranks.count("Smelting") == 1 && ranks.at("Smelting") == 50,
          "PC3: prologue creation keeps the Occultist trade skill boosts");
    check(ranks.count("FireMagicAbilityTable") == 0 && ranks.count("IceMagicAbilityTable") == 0,
          "PC3: prologue creation does not grant starter weapon mastery");

    Player player;
    player.steamId = "76561198000005403";
    player.personaName = "Parity C1 Prologue";
    player.characterId = created.id;
    player.characterName = "COnePrologue";
    player.account = *account;
    FakeClient client(27100);
    host.enter(client, player.registration());
    host.steps(3, {&client});
    const world::Entity* entity = host.world.find_character(created.id);
    check(entity != nullptr && entity->space != world::kMainSpace && host.world.instances().in_ftue(created.id),
          "PC3: world entry routes the prologue character into the synthetic ftue_v2 space");
    const world::SpaceLevel* level = entity != nullptr ? host.world.level_of(entity->space) : nullptr;
    check(level != nullptr && level->level == "ftue_v2" && level->terrain == "coatlicue/ftue_v2",
          "PC3: the ftue_v2 space names ftue_v2 and coatlicue/ftue_v2");
    check(entity != nullptr && !entity->gameModeMembership.has_value(), "PC3: the ftue_v2 space sends no game-mode entry");
    bool sawLevel = false;
    for (const Sent& sent : client.got) {
        if (sent.type == 1635) {
            const LevelInfo info = level_info(sent);
            sawLevel = info.ok && info.level == "ftue_v2" && info.terrain == "coatlicue/ftue_v2";
        }
    }
    check(sawLevel, "PC3: LevelInfoChanged names ftue_v2 and coatlicue/ftue_v2");
}

void pc4_quest_trigger_and_exit(const Options&) {
    ServerHost host;
    load_play_data(host);
    world::SoloTuning tuning = host.world.solo_tuning();
    tuning.ftuePrologue = true;
    std::string error;
    check(host.world.set_solo_tuning(tuning, &error), "PC4: ftuePrologue can be turned on");

    server::http::Router router;
    const server::http::Services services{host.store, "127.0.0.1:32210", "test-version", "", host.tables, host.world};
    server::http::register_gateway_routes(router, services);
    state::AccountOrigin origin{};
    const auto prologueAccount = host.store.login_account("76561198000005404", "Parity C1 Quest", false, origin);
    const CreatedCharacter prologue = create_character(router, prologueAccount->personaId, "COneQuest", "Archetype_Occultist", false);
    const auto beachAccount = host.store.login_account("76561198000005405", "Parity C1 Done", false, origin);
    const CreatedCharacter beach = create_character(router, beachAccount->personaId, "COneDone", "Archetype_Occultist", true);

    Player player;
    player.steamId = "76561198000005404";
    player.personaName = "Parity C1 Quest";
    player.characterId = prologue.id;
    player.characterName = "COneQuest";
    player.account = *prologueAccount;
    FakeClient client(27110);
    host.enter(client, player.registration());
    host.steps(4, {&client});

    world::Entity* entity = host.world.find_character(prologue.id);
    check(entity != nullptr && active_objective(*entity, "01_SoleSurvivor2"),
          "PC4: 01_SoleSurvivor2 starts for the prologue character");

    Player done;
    done.steamId = "76561198000005405";
    done.personaName = "Parity C1 Done";
    done.characterId = beach.id;
    done.characterName = "COneDone";
    done.account = *beachAccount;
    FakeClient other(27111);
    host.enter(other, done.registration());
    host.steps(4, {&other});
    world::Entity* beachEntity = host.world.find_character(beach.id);
    check(beachEntity != nullptr && beachEntity->space == world::kMainSpace && !active_objective(*beachEntity, "01_SoleSurvivor2")
              && !has_objective(host.store, beach.id, "01_SoleSurvivor2"),
          "PC4: 01_SoleSurvivor2 stays excluded for a character that completed the FTUE");

    check(entity != nullptr && host.world.instances().in_ftue(prologue.id), "PC4: the prologue character is in ftue_v2");
    if (entity != nullptr) {
        const world::QuestResult advanced =
            host.world.quests().advance(*entity, "01_SoleSurvivor2", "01_SoleSurvivor2_Tutorial_Dash_Trigger");
        const auto before = host.world.quests().task_state(*entity, "01_SoleSurvivor2", "01_SoleSurvivor2_Tutorial_Dash_Trigger");
        check(advanced.ok() && before && *before == world::quest_state::kActive,
              "PC4: the FTUE dash trigger task can be made active");
        const state::WorldPosition dash{755.5905F, 342.6405F, 20.0F};
        (void)host.world.set_position(entity->id, dash, false);
        entity = host.world.find_character(prologue.id);
        if (entity != nullptr) {
            entity->positionEstimated = false;
            // Public place path: a position report cue marks the place tasks, and the world tick looks at them.
            host.world.quests().place_reported(*entity, 0, true);
            host.steps(3, {&client});
        }
        entity = host.world.find_character(prologue.id);
        const auto after = entity != nullptr
                               ? host.world.quests().task_state(*entity, "01_SoleSurvivor2", "01_SoleSurvivor2_Tutorial_Dash_Trigger")
                               : std::nullopt;
        check(after && (*after == world::quest_state::kComplete || *after == world::quest_state::kCompleteActive),
              "PC4: the 15 m ftue_v2 trigger radius completes the dash trigger task");
    }

    const world::InstanceResult completed = host.world.instances().complete_ftue(prologue.id);
    entity = host.world.find_character(prologue.id);
    const auto stored = host.store.find_character(prologue.id);
    check(completed.error == world::InstanceError::none && stored && stored->ftueCompleted,
          "PC4: complete_ftue sets ftueCompleted true");
    check(entity != nullptr && entity->space == world::kMainSpace && near(entity->position.x, world::kBeachStart.x)
              && near(entity->position.y, world::kBeachStart.y) && near(entity->position.z, world::kBeachStart.z),
          "PC4: complete_ftue places the character at kBeachStart in kMainSpace");
    check(entity != nullptr && active_objective(*entity, "06_getoffbeach"),
          "PC4: complete_ftue starts the beach objective 06_getoffbeach");
}

} // namespace

std::vector<Case> parity_stage_c1_cases() {
    return {
        {"PC1", "ftue_v2 level set loads with playerSpawn, navigation, heights, and interactions", pc1_level_set},
        {"PC2", "ftuePrologue default false and SkipFtue true keep the beach start", pc2_beach_unchanged},
        {"PC3", "ftuePrologue true and SkipFtue false route world entry into ftue_v2", pc3_prologue_entry},
        {"PC4", "01_SoleSurvivor2, ftue_v2 trigger radius, and complete_ftue beach return", pc4_quest_trigger_and_exit},
    };
}

} // namespace soulwarden::backend::tests

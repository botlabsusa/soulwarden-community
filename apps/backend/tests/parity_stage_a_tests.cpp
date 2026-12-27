// Stage A (Aeternum new-player parity) tests:
// - PA1: the archetype trade skill boosts of build 22469132 are loaded from quest-data.json for all 7 creation archetypes and
//   persisted on character creation.
// - PA2: beachArrivalBaseline = true grants +950 XP (level 3), 150 coin units (1.50 coin), 3x Weak Health Potion, and starter
//   weapon mastery (primary screen level 3 / rank 2, secondary screen level 2 / rank 1).
// - PA3: beachArrivalBaseline = false keeps level 1 / 0 coin / no potions / no weapon mastery, keeps the trade skill boosts, and
//   /admin/v1/tuning GET/POST round-trips beachArrivalBaseline.

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "core/encoding/base64.h"
#include "gamedata/item_catalog.h"
#include "gamedata/progression_tables.h"
#include "gamedata/quest_data.h"
#include "server/http/admin_access.h"
#include "server/http/request_handler.h"
#include "server/http/router.h"
#include "server/http/routes.h"
#include "state/creation_data.h"
#include "state/store.h"
#include "state/world.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/server_host.h"
#include "support/test_players.h"
#include "world/solo_tuning.h"
#include "world/world.h"

namespace soulwarden::backend::tests {
namespace {

using nlohmann::json;

constexpr const char* kPaAdminToken = "parity-stage-a-admin-token-0123456789abcdef";

std::filesystem::path game_data_dir() {
    const char* home = std::getenv("HOME");
    return std::filesystem::path(home != nullptr ? home : ".") / ".local/share/soulwarden/gamedata";
}

struct ParityHost {
    ManualClock clock;
    state::Store store;
    gamedata::AppearanceTables tables;
    gamedata::ItemCatalog catalog;
    gamedata::ProgressionTables progression;
    gamedata::QuestData quests;
    std::unique_ptr<world::World> world;
    bool dataLoaded{false};

    ParityHost() {
        (void)store.open(":memory:");
        const std::filesystem::path dir = game_data_dir();
        const bool questsOk = quests.load((dir / "quest-data.json").string());
        const bool progressionOk = progression.load((dir / "progression-tables.json").string());
        const bool catalogOk = catalog.load((dir / "item-catalog.json").string());
        dataLoaded = questsOk && progressionOk && catalogOk;
        world::WorldOptions options;
        options.itemCatalog = &catalog;
        options.progressionTables = &progression;
        options.questData = &quests;
        world = std::make_unique<world::World>(clock, store, tables, options);
        // The admin routes run their commands on the world thread.
        world->start_thread(std::chrono::milliseconds(1));
    }
};

struct CreatedCharacter {
    int status{0};
    std::string id;
};

CreatedCharacter create_character(ParityHost& host, server::http::Router& router, const std::string& personaId,
                                  const std::string& name, const std::string& archetype) {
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
    request.body = json{{"Name", name}, {"CharacterCreationParams", state::make_menu_document(document)}}.dump();
    std::string route;
    const service::HttpResponse reply = router.dispatch(request, route);
    CreatedCharacter created;
    created.status = reply.status;
    if (reply.status == 200) {
        created.id = json::parse(reply.body)["Character"]["CharacterId"].get<std::string>();
    }
    return created;
}

std::map<std::string, std::pair<std::uint32_t, std::uint64_t>> ranks_of(state::Store& store, const std::string& id) {
    std::map<std::string, std::pair<std::uint32_t, std::uint64_t>> out;
    for (const state::SkillRows::Rank& rank : store.list_skills(id).ranks) {
        out[rank.name] = {rank.rank, rank.points};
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

const std::map<std::string, std::vector<std::string>> kExpectedTradeSkills{
    {"Archetype_Soldier", {"Weaponsmithing", "Smelting", "Mining"}},
    {"Archetype_Destroyer", {"Armoring", "Leatherworking", "Skinning"}},
    {"Archetype_Ranger", {"Engineering", "Woodworking", "Logging"}},
    {"Archetype_Musketeer", {"Armoring", "Weaving", "Harvesting"}},
    {"Archetype_Occultist", {"Jewelcrafting", "Smelting", "Mining"}},
    {"Archetype_Mystic", {"Arcana", "Weaving", "Harvesting"}},
    {"Archetype_Swordsman", {"Cooking", "Leatherworking", "Fishing"}},
};

const std::map<std::string, std::pair<std::string, std::string>> kExpectedWeapons{
    {"Archetype_Soldier", {"SwordAbilityTable", "HatchetAbilityTable"}},
    {"Archetype_Destroyer", {"GreatAxeAbilityTable", "WarHammerAbilityTable"}},
    {"Archetype_Ranger", {"BowAbilityTable", "SpearAbilityTable"}},
    {"Archetype_Musketeer", {"RapierAbilityTable", "MusketAbilityTable"}},
    {"Archetype_Occultist", {"FireMagicAbilityTable", "IceMagicAbilityTable"}},
    {"Archetype_Mystic", {"VoidGauntletAbilityTable", "LifeMagicAbilityTable"}},
    {"Archetype_Swordsman", {"GreatSwordAbilityTable", "BlunderbussAbilityTable"}},
};

void pa1_archetype_trade_skills(const Options&) {
    ParityHost host;
    check(host.dataLoaded, "PA1: quest-data.json, progression-tables.json, and item-catalog.json of build 22469132 load");
    bool loadedAll = true;
    for (const auto& [archetype, skills] : kExpectedTradeSkills) {
        const gamedata::QuestBackstory* backstory = host.quests.backstory(archetype);
        bool ok = backstory != nullptr && backstory->archetype && backstory->tradeSkills.size() == skills.size();
        if (ok) {
            for (std::size_t i = 0; i < skills.size(); ++i) {
                ok = ok && backstory->tradeSkills[i].id == skills[i] && backstory->tradeSkills[i].rank == 50;
            }
        }
        loadedAll = loadedAll && ok;
    }
    const gamedata::QuestBackstory* plain = host.quests.backstory("Backstory1");
    check(loadedAll && (plain == nullptr || plain->tradeSkills.empty()),
          "PA1: quest-data.json has the level 50 trade skill boosts of all 7 creation archetypes (Swordsman: Cooking, "
          "Leatherworking, Fishing)");

    // An older quest-data.json without tradeSkills loads with no boost.
    {
        json doc = {{"format", 1}, {"objectives", json::array()}, {"tasks", json::object()}, {"achievements", json::array()},
                    {"territories", json::array()},
                    {"backstories", json::array({json{{"id", "Archetype_Old"}, {"archetype", true}, {"achievements", json::array()}}})}};
        const std::filesystem::path old = std::filesystem::temp_directory_path() / "soulwarden-pa1-old-quest-data.json";
        std::ofstream(old) << doc.dump();
        gamedata::QuestData legacy;
        const bool ok = legacy.load(old.string());
        const gamedata::QuestBackstory* row = legacy.backstory("Archetype_Old");
        check(ok && row != nullptr && row->tradeSkills.empty(), "PA1: an older quest-data.json without tradeSkills loads with no boost");
        std::filesystem::remove(old);
    }

    server::http::Router router;
    const server::http::Services services{host.store, "127.0.0.1:32210", "test-version", "", host.tables, *host.world};
    server::http::register_gateway_routes(router, services);
    world::SoloTuning off = host.world->solo_tuning();
    off.beachArrivalBaseline = false;
    check(host.world->set_solo_tuning(off), "PA1: beach baseline off for the trade skill check");

    int index = 0;
    bool persistedAll = true;
    std::string detail;
    for (const auto& [archetype, skills] : kExpectedTradeSkills) {
        state::AccountOrigin origin{};
        const auto account = host.store.login_account("7656119800000" + std::to_string(5100 + index), "Parity A", false, origin);
        const CreatedCharacter created = create_character(host, router, account->personaId, "ParityA" + std::to_string(index), archetype);
        const auto ranks = ranks_of(host.store, created.id);
        bool ok = created.status == 200 && ranks.size() == skills.size();
        for (const std::string& skill : skills) {
            const auto found = ranks.find(skill);
            ok = ok && found != ranks.end() && found->second.first == 50 && found->second.second == 0;
        }
        if (!ok) {
            detail += " " + archetype + "(" + std::to_string(created.status) + "," + std::to_string(ranks.size()) + ")";
        }
        persistedAll = persistedAll && ok;
        ++index;
    }
    check(persistedAll, "PA1: each new character of the 7 archetypes has its 3 trade skills at rank 50" + detail);

    // A character with the default backstory (no archetype boosts) gets no trade skill row.
    state::AccountOrigin origin{};
    const auto account = host.store.login_account("76561198000005199", "Parity A", false, origin);
    const CreatedCharacter plainCreated = create_character(host, router, account->personaId, "ParityPlain", "Backstory1");
    check(plainCreated.status == 200 && ranks_of(host.store, plainCreated.id).empty(),
          "PA1: a new character with Backstory1 (no archetype) gets no trade skill row");
}

void pa2_beach_arrival_on(const Options&) {
    ParityHost host;
    check(host.dataLoaded, "PA2: game data loads");
    check(host.world->solo_tuning().beachArrivalBaseline, "PA2: beachArrivalBaseline defaults to true");
    server::http::Router router;
    const server::http::Services services{host.store, "127.0.0.1:32210", "test-version", "", host.tables, *host.world};
    server::http::register_gateway_routes(router, services);

    state::AccountOrigin origin{};
    const auto account = host.store.login_account("76561198000005201", "Parity B", false, origin);
    const CreatedCharacter created = create_character(host, router, account->personaId, "ParityOcc", "Archetype_Occultist");
    const state::ProgressRow progress = host.store.progress(created.id);
    check(created.status == 200 && progress.experience == 950 && progress.level == 3,
          "PA2: a new Occultist has 950 experience and level 3");
    check(host.progression.attribute_points(progress.level) == 10,
          "PA2: level 3 gives 10 attribute points (5 at level 2 and 5 at level 3)");
    check(host.store.currency(created.id, state::kCurrencyCoin) == 150, "PA2: a new Occultist has 150 coin units (1.50 coin)");
    check(potions_of(host.store, created.id) == 3, "PA2: a new Occultist has 3 Weak Health Potions (PotionHealthT1) in the bag");
    const auto ranks = ranks_of(host.store, created.id);
    const auto fire = ranks.find("FireMagicAbilityTable");
    const auto ice = ranks.find("IceMagicAbilityTable");
    check(fire != ranks.end() && fire->second.first == 2 && ice != ranks.end() && ice->second.first == 1,
          "PA2: Fire Staff mastery rank 2 (screen level 3) and Ice Gauntlet mastery rank 1 (screen level 2)");
    check(ranks.count("Jewelcrafting") == 1 && ranks.at("Jewelcrafting").first == 50 && ranks.count("Mining") == 1
              && ranks.at("Mining").first == 50 && ranks.count("Smelting") == 1 && ranks.at("Smelting").first == 50
              && ranks.size() == 5,
          "PA2: the Occultist trade skill boosts (Jewelcrafting, Mining, Smelting 50) stay with the beach baseline");

    bool weaponsAll = true;
    int index = 0;
    for (const auto& [archetype, weapons] : kExpectedWeapons) {
        state::AccountOrigin other{};
        const auto acc = host.store.login_account("7656119800000" + std::to_string(5210 + index), "Parity B", false, other);
        const CreatedCharacter c = create_character(host, router, acc->personaId, "ParityB" + std::to_string(index), archetype);
        const auto r = ranks_of(host.store, c.id);
        const auto primary = r.find(weapons.first);
        const auto secondary = r.find(weapons.second);
        weaponsAll = weaponsAll && c.status == 200 && primary != r.end() && primary->second.first == 2 && secondary != r.end()
                     && secondary->second.first == 1 && r.size() == 5 && host.store.progress(c.id).level == 3
                     && potions_of(host.store, c.id) == 3;
        ++index;
    }
    check(weaponsAll, "PA2: each of the 7 archetypes gets primary mastery rank 2 and secondary mastery rank 1 on the beach");

    // Bag slots: the potion does not share a slot with a start item.
    bool slotsUnique = true;
    std::vector<std::uint32_t> bagSlots;
    for (const state::ItemRow& item : host.store.list_items(created.id)) {
        if (item.container == state::kContainerBag) {
            slotsUnique = slotsUnique && std::find(bagSlots.begin(), bagSlots.end(), item.slot) == bagSlots.end();
            bagSlots.push_back(item.slot);
        }
    }
    check(slotsUnique, "PA2: the potions are in a free bag slot");
}

void pa3_beach_arrival_off(const Options&) {
    ParityHost host;
    check(host.dataLoaded, "PA3: game data loads");
    server::http::Router router;
    const server::http::Services services{host.store, "127.0.0.1:32210", "test-version", "", host.tables, *host.world};
    server::http::register_gateway_routes(router, services);
    server::http::AdminAccess access;
    check(access.add(kPaAdminToken, "76561198000005300"), "PA3: admin token");
    server::http::register_admin_routes(router, services, access);
    const auto admin = [&](const char* method, const std::string& body) {
        service::HttpRequest request;
        request.method = method;
        request.path = "/admin/v1/tuning";
        request.target = request.path;

        request.body = body;
        request.headers.emplace_back(server::http::kAdminTokenHeader, kPaAdminToken);
        return server::http::handle_request(router, request);
    };

    const auto got = admin("GET", "");
    check(got.status == 200 && json::parse(got.body)["tuning"].contains("beachArrivalBaseline")
              && json::parse(got.body)["tuning"]["beachArrivalBaseline"].get<bool>(),
          "PA3: GET /admin/v1/tuning shows beachArrivalBaseline true by default");
    const auto setOff = admin("POST", R"({"beachArrivalBaseline":false})");
    check(setOff.status == 200 && !json::parse(setOff.body)["tuning"]["beachArrivalBaseline"].get<bool>()
              && !host.world->solo_tuning().beachArrivalBaseline,
          "PA3: POST /admin/v1/tuning beachArrivalBaseline=false");
    const auto preset = admin("POST", R"({"preset":"solo-balanced"})");
    check(preset.status == 200 && !json::parse(preset.body)["tuning"]["beachArrivalBaseline"].get<bool>(),
          "PA3: a preset change keeps beachArrivalBaseline");
    const auto bad = admin("POST", R"({"beachArrivalBaseline":"no"})");
    check(bad.status == 400, "PA3: a non-boolean beachArrivalBaseline is refused");

    state::AccountOrigin origin{};
    const auto account = host.store.login_account("76561198000005301", "Parity C", false, origin);
    const CreatedCharacter created = create_character(host, router, account->personaId, "ParityOff", "Archetype_Occultist");
    const state::ProgressRow progress = host.store.progress(created.id);
    const auto ranks = ranks_of(host.store, created.id);
    check(created.status == 200 && progress.level == 1 && progress.experience == 0, "PA3: baseline off: level 1 and 0 experience");
    check(host.store.currency(created.id, state::kCurrencyCoin) == 0, "PA3: baseline off: 0 coin");
    check(potions_of(host.store, created.id) == 0, "PA3: baseline off: no Weak Health Potion");
    check(ranks.count("FireMagicAbilityTable") == 0 && ranks.count("IceMagicAbilityTable") == 0,
          "PA3: baseline off: no starter weapon mastery");
    check(ranks.size() == 3 && ranks.count("Jewelcrafting") == 1 && ranks.at("Jewelcrafting").first == 50
              && ranks.count("Mining") == 1 && ranks.at("Mining").first == 50 && ranks.count("Smelting") == 1
              && ranks.at("Smelting").first == 50,
          "PA3: baseline off: the Occultist trade skill boosts still apply");

    const auto setOn = admin("POST", R"({"beachArrivalBaseline":true})");
    const auto again = admin("GET", "");
    check(setOn.status == 200 && again.status == 200 && json::parse(again.body)["tuning"]["beachArrivalBaseline"].get<bool>()
              && host.world->solo_tuning().beachArrivalBaseline,
          "PA3: POST /admin/v1/tuning beachArrivalBaseline=true round-trips");

    // Persistence of the toggle in solo-tuning.json.
    const std::filesystem::path tmp = std::filesystem::temp_directory_path() / "soulwarden-pa3-solo-tuning.json";
    world::SoloTuning saved;
    saved.beachArrivalBaseline = false;
    std::string error;
    world::SoloTuning loaded;
    check(world::save_solo_tuning(tmp, saved, error) && world::load_solo_tuning(tmp, loaded, error) && !loaded.beachArrivalBaseline,
          "PA3: beachArrivalBaseline=false survives save and load of solo-tuning.json");
    std::filesystem::remove(tmp);
    std::ofstream(tmp) << R"({"preset":"vanilla"})";
    world::SoloTuning older;
    check(world::load_solo_tuning(tmp, older, error) && older.beachArrivalBaseline,
          "PA3: an older solo-tuning.json without the field loads with beachArrivalBaseline true");
    std::filesystem::remove(tmp);
}

} // namespace

std::vector<Case> parity_stage_a_cases() {
    return {
        {"PA1", "Archetype starting trade skill boosts loaded and persisted on character creation", pa1_archetype_trade_skills},
        {"PA2", "beachArrivalBaseline=true: +950 XP, 150 coin, 3 Weak Health Potions, starter weapon mastery", pa2_beach_arrival_on},
        {"PA3", "beachArrivalBaseline=false: flat start with trade skill boosts; /admin/v1/tuning round-trip", pa3_beach_arrival_off},
    };
}

} // namespace soulwarden::backend::tests

// Phase 10A tests: MSQ unblocks (slayer scripts, camp binds, entitlement boxes), taunts, and titles.
//
//   P10A1  TaskSlayerScript counts each distinct puzzle object one time and completes at the last one; the puzzle objects open
//          while the task is active; the support manifest counts the slayer scripts and BindCamp.
//   P10A2  The bind option of a camp saves the camp bind of the character and gives the game event BindCamp.
//   P10A3  A box whose salvage event pays only an EntitlementId opens and records the entitlement of the account.
//   P10A4  TauntAI forces the target of a normal creature to the taunter and holds it for 4 s; an Elite or a Boss ignores it.
//   P10A5  list_titles and equip_title: titles unlock from the Title achievements, and the equipped title stays in the database
//          (schema version 34).

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>
#include <tuple>
#include <vector>

#include <nlohmann/json.hpp>

#include "gamedata/quest_data.h"
#include "server/http/admin_access.h"
#include "server/http/request_handler.h"
#include "server/http/router.h"
#include "server/http/routes.h"
#include "server/http/services.h"
#include "state/store.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/chest_fixture.h"
#include "support/crafting_fixture.h"
#include "support/gathering_fixture.h"
#include "support/idle_fixture.h"
#include "support/quest_fixture.h"
#include "support/shop_fixture.h"
#include "support/station_fixture.h"
#include "world/behavior.h"
#include "world/creatures.h"
#include "world/interactions.h"
#include "world/item_containers.h"
#include "world/quest_support.h"
#include "world/quests.h"

namespace soulwarden::backend::tests {
namespace {

using nlohmann::json;
using world::quest_state::kActive;
using world::quest_state::kComplete;

constexpr const char* kA = interaction::kCharacterA;

struct Doc {
    json tasks = json::object();
    json objectives = json::array();
    void task(const char* id, const char* type, std::uint32_t code, json cells = json::object()) {
        tasks[gamedata::lower_text(id)] = questfix::task(id, type, code, cells);
    }
    void objective(const char* id, const std::vector<std::tuple<int, const char*, std::vector<int>>>& tree) {
        json nodes = json::array();
        for (const auto& [index, taskId, children] : tree) {
            nodes.push_back(json::array({index, gamedata::lower_text(taskId), children}));
        }
        objectives.push_back({{"id", id}, {"cells", {{"Type", "MainStoryQuest"}}}, {"tree", nodes}});
    }
    [[nodiscard]] std::string text() const {
        return json{{"format", 1}, {"objectives", objectives}, {"tasks", tasks}, {"achievements", json::array()},
                    {"npa", json::array()}, {"territories", json::array()}, {"backstories", json::array()}}
            .dump();
    }
};

const world::QuestInstance* quest_of(ServerHost& host, const char* objective) {
    world::Entity* entity = host.world.find_character(kA);
    return entity != nullptr ? questfix::quest_of(*entity, objective) : nullptr;
}

std::uint8_t state_of(ServerHost& host, const char* objective, std::size_t index) {
    const world::QuestInstance* quest = quest_of(host, objective);
    return quest != nullptr && index < quest->tasks.size() ? quest->tasks[index].state : 255;
}

void send_event(ServerHost& host, world::QuestEventKind kind, const char* key) {
    world::QuestEvent event;
    event.kind = kind;
    event.keys = {key};
    (void)host.world.quests().event(*host.world.find_character(kA), event);
}

void slayer_script(const Options&) {
    gather::GatherShop shop;
    shop.enter();
    Doc doc;
    doc.task("P10A_Gong", "taskslayerscript", 82, {{"ItemName", "PuzzleMSQGong"}, {"TargetQty", "1"}, {"StayActive", "1"}});
    doc.task("P10A_Altars", "taskslayerscript", 82, {{"ItemName", "PuzzleMSQAttackMentally"}, {"TargetQty", "1"}});
    doc.task("P10A_Unknown", "taskslayerscript", 82, {{"ItemName", "PuzzleNobodyKnows"}, {"TargetQty", "1"}});
    doc.task("P10A_Bind", "taskgameevent", 14, {{"KillEnemyType", "BindCamp"}, {"TargetQty", "1"}});
    doc.objective("P10A_GongQuest", {{0, "P10A_Gong", {}}});
    doc.objective("P10A_AltarQuest", {{0, "P10A_Altars", {}}});
    doc.objective("P10A_UnknownQuest", {{0, "P10A_Unknown", {}}});
    doc.objective("P10A_BindQuest", {{0, "P10A_Bind", {}}});
    check(shop.host.quests.load_text(doc.text()), "P10A1: the quest data loads");
    world::Quests& quests = shop.host.world.quests();
    check(quests.grant(*shop.entity(kA), "P10A_GongQuest", "command", 0).ok() && quests.grant(*shop.entity(kA), "P10A_AltarQuest", "command", 0).ok(),
          "P10A1: the slayer quests are granted");
    check(state_of(shop.host, "P10A_GongQuest", 0) == kActive, "P10A1: the gong task is active");
    check(quests.quest_object_open(*shop.entity(kA), "IO_99F_MSQ_02_Puzzle1") && quests.quest_object_open(*shop.entity(kA), "io_99f_msq_02_puzzle3")
              && quests.quest_object_open(*shop.entity(kA), "IO_99G_MSQ_SM_AttackMentally_CupAltar"),
          "P10A1: the gong objects and the altar objects open while their slayer tasks are active");
    check(!quests.quest_object_open(*shop.entity(kA), "IO_Something_Else"), "P10A1: an object that no task names stays closed");

    send_event(shop.host, world::QuestEventKind::interact, "IO_99F_MSQ_02_Puzzle1");
    send_event(shop.host, world::QuestEventKind::gameEvent, "99F_MSQ_02_Puzzle1_interact");
    send_event(shop.host, world::QuestEventKind::interact, "IO_99F_MSQ_02_Puzzle1");
    check(state_of(shop.host, "P10A_GongQuest", 0) == kActive, "P10A1: one gong, used three times, does not complete the puzzle");
    send_event(shop.host, world::QuestEventKind::interact, "IO_99F_MSQ_02_Puzzle2");
    check(state_of(shop.host, "P10A_GongQuest", 0) == kActive, "P10A1: two distinct gongs do not complete the puzzle");
    send_event(shop.host, world::QuestEventKind::gameEvent, "99F_MSQ_02_Puzzle3_interact");
    const std::uint8_t gong = state_of(shop.host, "P10A_GongQuest", 0);
    check(gong != kActive && gong != 255, "P10A1: the third distinct gong completes the puzzle (state " + std::to_string(gong) + ")");

    send_event(shop.host, world::QuestEventKind::interact, "IO_99G_MSQ_SM_AttackMentally_BroochAltar");
    send_event(shop.host, world::QuestEventKind::interact, "IO_99G_MSQ_SM_AttackMentally_LogAltar");
    check(state_of(shop.host, "P10A_AltarQuest", 0) == kActive, "P10A1: two of the three altars do not complete the puzzle");
    send_event(shop.host, world::QuestEventKind::interact, "IO_99G_MSQ_SM_AttackMentally_CupAltar");
    const std::uint8_t altars = state_of(shop.host, "P10A_AltarQuest", 0);
    check(altars != kActive && altars != 255, "P10A1: the third distinct altar completes the puzzle (state " + std::to_string(altars) + ")");

    check(world::Quests::slayer_puzzle_objects("PuzzleMSQGong").size() == 3 && world::Quests::slayer_puzzle_objects("Puzzle17ZQCoffins").size() == 12
              && world::Quests::slayer_puzzle_objects("PuzzleNobodyKnows").empty(),
          "P10A1: the puzzle objects of the known scripts, none for an unknown script");
    world::QuestSupport support(shop.host.world);
    const json manifest = support.manifest({});
    note("P10A1 manifest: " + manifest.dump().substr(0, 600));
    const auto task_supported = [&](const char* objective) {
        for (const json& row : manifest["objectives"]) {
            if (row.value("id", "") == objective) {
                return !row["tasks"].empty() && row["tasks"][0].value("supported", false);
            }
        }
        return false;
    };
    check(task_supported("P10A_GongQuest") && task_supported("P10A_AltarQuest")
              && !task_supported("P10A_UnknownQuest") && task_supported("P10A_BindQuest"),
          "P10A1: the manifest supports the known slayer scripts and BindCamp, not an unknown script");
}

void camp_bind(const Options&) {
    crafting::Crafter shop;
    shop.enter();
    Doc doc;
    doc.task("P10A_MakeCamp", "taskgameevent", 14, {{"KillEnemyType", "BindCamp"}, {"TargetQty", "1"}});
    doc.objective("P10A_CampQuest", {{0, "P10A_MakeCamp", {}}});
    check(shop.host.quests.load_text(doc.text()), "P10A2: the quest data loads");
    check(shop.host.world.quests().grant(*shop.entity(kA), "P10A_CampQuest", "command", 0).ok(), "P10A2: the camp quest is granted");
    world::Entity* camp = shop.camp();
    check(camp != nullptr, "P10A2: the camp fixture is there");
    if (camp == nullptr) {
        return;
    }
    check(!shop.host.store.camp_bind(kA), "P10A2: no camp bind before the use");
    shop.request(shop.clientA, stations::child_block(shop.host.interactions, *camp, stations::kBind));
    shop.host.steps(3, {&shop.clientA, &shop.clientB});
    const auto bind = shop.host.store.camp_bind(kA);
    check(bind.has_value(), "P10A2: the bind option saves the camp bind of the character");
    if (bind) {
        note("P10A2 camp bind " + bind->campKey + " at " + std::to_string(bind->x) + " " + std::to_string(bind->y));
    }
    const std::uint8_t state = state_of(shop.host, "P10A_CampQuest", 0);
    check(state != kActive && state != 255, "P10A2: the bind gives the game event BindCamp (state " + std::to_string(state) + ")");
}

void entitlement_box(const Options&) {
    gather::GatherShop shop;
    std::vector<gamedata::ItemDefinition> items = gather::gathering_items();
    items.push_back(chests::chest_item("P10A_SkinBox", "Armor", "Resource+LootContainer", 5, 1));
    shop.host.catalog.set(std::move(items));
    gamedata::LootData loot = gather::gathering_loot();
    loot.containerEvents = {{"p10a_skinbox", "P10A_Skin_Event"}};
    loot.salvageEvents = {{"p10a_skin_event", gamedata::read_game_event("P10A_Skin_Event", {{"EventID", "P10A_Skin_Event"},
                                                                                          {"EntitlementId", "EntitlementSkin_P10A"},
                                                                                          {"EmitTelemetry", "1"}})}};
    check(shop.host.loot.set(std::move(loot)), "P10A3: the loot data of the skin box loads");
    shop.enter();
    world::ItemContainers& containers = shop.host.world.item_containers();
    check(containers.openable("P10A_SkinBox"), "P10A3: a box whose salvage event pays only an entitlement opens");
    check(shop.host.world.inventory().give(kA, "P10A_SkinBox", 1).ok(), "P10A3: A has the skin box");
    world::Entity& a = *shop.entity(kA);
    std::uint32_t slot = 0xFFFFFFFFU;
    for (std::uint32_t at = 0; at < a.bag.slots.size(); ++at) {
        if (a.bag.slots[at].item && a.bag.slots[at].item->itemId == "P10A_SkinBox") {
            slot = at;
        }
    }
    check(slot != 0xFFFFFFFFU, "P10A3: the skin box is in the bag");
    if (slot == 0xFFFFFFFFU) {
        return;
    }
    const world::OpenResult opened = containers.open(a, slot, a.bag.slots[slot].item->instance, 1);
    note("P10A3 open: " + std::string(world::open_error_text(opened.error)) + " " + opened.detail);
    check(opened.ok() && world::Inventory::count(a, "P10A_SkinBox") == 0, "P10A3: the open succeeds with no item and takes the box");
    const std::vector<std::string> aliases = shop.host.store.list_entitlements(a.personaId);
    bool found = false;
    for (const std::string& alias : aliases) {
        found = found || alias == "EntitlementSkin_P10A";
    }
    check(found, "P10A3: the account has the entitlement row EntitlementSkin_P10A");
}

void taunt(const Options&) {
    ServerHost host;
    gamedata::CreatureKind boss = idle::kind_of("P10A_Boss", "SoloBoss", 0x21113333);
    check(host.creatures.set_full({idle::idle_wolf_slice()}, {idle::kind_of("Test_Wolf", "Solo", 0x21112222), boss}, {},
                                  {{1, shop::kWolfHealth, 100.0F, 50.0F}}),
          "P10A4: the creature data");
    gamedata::AbilityTables tables = shop::shop_abilities();
    std::vector<gamedata::StatusRow> rows = tables.statusEffects;
    rows.push_back(shop::status("TauntAI", 4.0F, shop::cells({}, {{"EffectCategories", "Taunt"}})));
    tables.statusEffects = shop::numbered(std::move(rows));
    check(host.abilities.set(std::move(tables)), "P10A4: the ability data with TauntAI");
    host.world.set_creature_behavior(true);
    const Player alpha = add_player(host.store, kSteamIdA, "Tester A", kA, "Alpha", state::WorldPosition{1000.0F, 1010.0F, 30.0F});
    const Player beta = add_player(host.store, kSteamIdB, "Tester B", interaction::kCharacterB, "Beta",
                                                             state::WorldPosition{1002.0F, 1010.0F, 30.0F});
    FakeClient clientA{27200};
    FakeClient clientB{27201};
    host.enter(clientA, alpha.registration());
    host.enter(clientB, beta.registration());
    const auto ticks = [&](int count) {
        for (int index = 0; index < count; ++index) {
            host.clock.advance(std::chrono::milliseconds(10));
            host.world.tick();
        }
    };
    ticks(1200);
    world::Entity* a = host.world.find_character(kA);
    world::Entity* b = host.world.find_character(interaction::kCharacterB);
    check(a != nullptr && b != nullptr, "P10A4: A and B are in the world");
    if (a == nullptr || b == nullptr) {
        return;
    }
    a->vitals.healthMax = a->vitals.health = 100000.0F;
    b->vitals.healthMax = b->vitals.health = 100000.0F;
    const gamedata::StatusRow* tauntRow = host.abilities.status("TauntAI");
    check(tauntRow != nullptr && tauntRow->duration == 4.0F, "P10A4: TauntAI lasts 4 s");
    if (tauntRow == nullptr) {
        return;
    }
    world::Entity* wolf = host.world.creatures().spawn("Test_Wolf", {1000.0F, 1004.0F, 30.0F}, 0.0F).entity;
    check(wolf != nullptr, "P10A4: the wolf is there");
    if (wolf == nullptr) {
        return;
    }
    host.world.creatures().behavior().hurt_by(*wolf, b->id);
    ticks(50);
    note("P10A4 wolf target after B hurt it: " + std::to_string(wolf->creature.mind.target == b->id));
    check(wolf->creature.mind.target == b->id, "P10A4: the wolf fights B");
    check(host.world.creatures().give_status(*wolf, *tauntRow, a->id), "P10A4: A gives the wolf TauntAI");
    check(wolf->creature.mind.target == a->id && wolf->creature.mind.tauntedBy == a->id, "P10A4: the taunt forces the target to A");
    host.world.creatures().behavior().hurt_by(*wolf, b->id);
    ticks(200);
    check(wolf->creature.mind.target == a->id, "P10A4: the wolf keeps A as its target 2 s into the taunt, also after B hurts it");
    ticks(300);
    check(wolf->creature.mind.tauntedBy == 0, "P10A4: the taunt ends after 4 s");

    world::Entity* big = host.world.creatures().spawn("P10A_Boss", {1002.0F, 1004.0F, 30.0F}, 0.0F).entity;
    check(big != nullptr, "P10A4: the boss is there");
    if (big == nullptr) {
        return;
    }
    host.world.creatures().behavior().hurt_by(*big, b->id);
    ticks(50);
    const world::EntityId before = big->creature.mind.target;
    (void)host.world.creatures().give_status(*big, *tauntRow, a->id);
    check(big->creature.mind.tauntedBy == 0 && big->creature.mind.target == before && before == b->id,
          "P10A4: a Boss ignores the taunt and keeps B");
    check(!host.world.creatures().behavior().taunt(*big, a->id, 4.0F), "P10A4: the taunt of a Boss is refused");
}

service::HttpResponse admin_command(ServerHost& host, const char* name, const json& arguments) {
    server::http::AdminAccess access;
    (void)access.add("p10a-token-0123456789abcdef0123456789", kSteamIdA);
    server::http::Services services{host.store, "127.0.0.1:32210", "test-version", "", host.tables, host.world};
    server::http::Router router;
    server::http::register_admin_routes(router, services, access);
    service::HttpRequest request;
    request.method = "POST";
    request.path = "/admin/v1/commands";
    request.target = request.path;
    request.body = json{{"command", name}, {"character", kA}, {"args", arguments}}.dump();
    request.headers.emplace_back(server::http::kAdminTokenHeader, "p10a-token-0123456789abcdef0123456789");
    return server::http::handle_request(router, request);
}

void titles(const Options& options) {
    const auto path = options.workDirectory / "phase10a-titles.sqlite";
    std::filesystem::create_directories(options.workDirectory);
    std::filesystem::remove(path);
    {
        gather::GatherShop shop(path.string());
        shop.enter();
        check(shop.host.store.schema_version() == 34, "P10A5: the schema version is 34");
        shop.host.tick();
        service::HttpResponse none = admin_command(shop.host, "list_titles", json::object());
        note("P10A5 list before: " + std::to_string(none.status) + " " + none.body);
        check(none.status == 200 && json::parse(none.body)["unlocked"].empty() && json::parse(none.body)["equipped"] == "",
              "P10A5: no title is unlocked before the Title achievement");
        service::HttpResponse locked = admin_command(shop.host, "equip_title", {{"title", "TerritoryPermanentOwner02"}});
        check(locked.status == 400, "P10A5: a title that is not unlocked cannot be equipped");
        check(shop.host.store.grant_achievements(kA, {"TerritoryPermanentOwner02", "TerritoryPermanentOwner14", "Lore_Unlock_1"}),
              "P10A5: the Title achievements are saved");
        service::HttpResponse list = admin_command(shop.host, "list_titles", json::object());
        const json listed = list.status == 200 ? json::parse(list.body) : json::object();
        check(list.status == 200 && listed["unlocked"] == json::array({"TerritoryPermanentOwner02", "TerritoryPermanentOwner14"}),
              "P10A5: the unlocked titles are the Title achievements of the character: " + list.body);
        service::HttpResponse other = admin_command(shop.host, "equip_title", {{"title", "Lore_Unlock_1"}});
        check(other.status == 400, "P10A5: an achievement that is not a title cannot be equipped");
        service::HttpResponse equipped = admin_command(shop.host, "equip_title", {{"title", "TerritoryPermanentOwner14"}});
        check(equipped.status == 200 && shop.host.store.equipped_title(kA) == "TerritoryPermanentOwner14",
              "P10A5: the unlocked title is equipped and saved");
    }
    state::Store again;
    check(again.open(path.string()), "P10A5: the database opens again");
    check(again.schema_version() == 34 && again.equipped_title(kA) == "TerritoryPermanentOwner14",
          "P10A5: the equipped title stays after the database opens again");
    check(again.set_equipped_title(kA, "", 0) && again.equipped_title(kA).empty(), "P10A5: an empty title clears the equipped title");
}

} // namespace

std::vector<Case> phase10a_cases() {
    return {
        {"P10A1", "TaskSlayerScript counts distinct puzzle objects and completes at the last one", slayer_script},
        {"P10A2", "The bind option of a camp saves the camp bind and gives BindCamp", camp_bind},
        {"P10A3", "An entitlement reward box opens and records the entitlement of the account", entitlement_box},
        {"P10A4", "TauntAI holds the target for 4 s; a Boss ignores it", taunt},
        {"P10A5", "Titles unlock from the Title achievements and the equipped title persists (schema 34)", titles},
    };
}

} // namespace soulwarden::backend::tests

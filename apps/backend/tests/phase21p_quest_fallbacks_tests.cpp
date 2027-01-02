// Phase 21P: solo fallbacks for remaining player quests.
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

#include "gamedata/appearance_tables.h"
#include "gamedata/chest_data.h"
#include "gamedata/combat_tables.h"
#include "gamedata/encounter_data.h"
#include "gamedata/fishing_data.h"
#include "gamedata/housing_data.h"
#include "gamedata/territory_data.h"
#include "gamedata/conversation_data.h"
#include "gamedata/crafting_data.h"
#include "gamedata/creature_data.h"
#include "gamedata/game_modes.h"
#include "gamedata/gathering_data.h"
#include "gamedata/interaction_data.h"
#include "gamedata/item_catalog.h"
#include "gamedata/level_data.h"
#include "gamedata/loot_tables.h"
#include "gamedata/mission_data.h"
#include "gamedata/perk_data.h"
#include "gamedata/poi_data.h"
#include "gamedata/progression_tables.h"
#include "gamedata/quest_object_data.h"
#include "gamedata/trigger_data.h"
#include "state/store.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/test_players.h"
#include "world/quest_support.h"
#include "world/quests.h"
#include "world/world.h"
#include "world/inventory.h"

namespace soulwarden::backend::tests {
namespace {

using nlohmann::json;

std::filesystem::path p21p_gamedata_dir() {
    if (const char* env = std::getenv("SOULWARDEN_GAMEDATA_DIR"); env != nullptr && *env != '\0') {
        return std::filesystem::path(env);
    }
    if (const char* home = std::getenv("HOME"); home != nullptr && *home != '\0') {
        return std::filesystem::path(home) / ".local" / "share" / "soulwarden" / "gamedata";
    }
    return {};
}

bool p21p_have_live_data() {
    const std::filesystem::path dir = p21p_gamedata_dir();
    return !dir.empty() && std::filesystem::exists(dir / "quest-data.json")
           && std::filesystem::exists(dir / "creatures.json")
           && std::filesystem::exists(dir / "loot-tables.json");
}

struct P21pClock final : world::WorldClock {
    time_point current{std::chrono::seconds(2000)};
    time_point now() const override { return current; }
    std::int64_t wall_offset_ns() const override { return 0; }
    void advance(std::chrono::milliseconds duration) { current += duration; }
};

struct P21pSink final : world::SessionSink {
    void character_lost(world::LostCause) override {}
};

const std::string kP21pChar = "p21p-char-1";

struct P21pLive {
    std::filesystem::path dbPath;
    state::Store store;
    gamedata::AppearanceTables appearance;
    gamedata::ItemCatalog catalog;
    gamedata::ProgressionTables progression;
    gamedata::CreatureData creatures;
    gamedata::LootTables loot;
    gamedata::QuestData quests;
    gamedata::PoiData pois;
    gamedata::InteractionData interactions;
    gamedata::GameModes modes;
    gamedata::LevelFolder levels;
    gamedata::MissionData missions;
    gamedata::CraftingData crafting;
    gamedata::GatheringData gathering;
    gamedata::ConversationData conversations;
    gamedata::ChestData chests;
    gamedata::TriggerData triggers;
    gamedata::QuestObjectData questObjects;
    gamedata::CombatTables combatTables;
    gamedata::EncounterData encounters;
    gamedata::FishingData fishing;
    gamedata::HousingData housing;
    gamedata::TerritoryData territories;
    gamedata::PerkData perks;
    P21pClock clock;
    P21pSink sink;
    std::unique_ptr<world::World> world;

    explicit P21pLive(const char* name)
        : dbPath(std::filesystem::temp_directory_path() / name), levels((p21p_gamedata_dir() / "levels").string()) {
        std::filesystem::remove(dbPath);
    }
    ~P21pLive() {
        world.reset();
        std::filesystem::remove(dbPath);
    }

    bool setup(const std::string& tag) {
        const std::filesystem::path dir = p21p_gamedata_dir();
        const bool loaded = store.open(dbPath.string())
                            && appearance.load((dir / "appearance-tables.json").string())
                            && catalog.load((dir / "item-catalog.json").string())
                            && combatTables.load((dir / "combat-tables.json").string())
                            && progression.load((dir / "progression-tables.json").string())
                            && creatures.load((dir / "creatures.json").string()) && loot.load((dir / "loot-tables.json").string())
                            && quests.load((dir / "quest-data.json").string()) && pois.load((dir / "poi-data.json").string())
                            && interactions.load((dir / "interaction-data.json").string())
                            && modes.load((dir / "game-modes.json").string()) && missions.load((dir / "mission-data.json").string())
                            && crafting.load(dir.string()) && crafting.match_catalog(catalog) && gathering.load(dir.string())
                            && conversations.load((dir / "conversation-data.json").string())
                            && chests.load((dir / "chest-data.json").string()) && triggers.load((dir / "trigger-data.json").string())
                            && questObjects.load((dir / "quest-objects.json").string())
                            && encounters.load((dir / "encounter-data.json").string())
                            && territories.load((dir / "territory-data.json").string())
                            && fishing.load((dir / "fishing-data.json").string())
                            && housing.load((dir / "housing-data.json").string())
                            && perks.load((dir / "perk-data.json").string());
        if (loaded) {
            quests.bind_missions(missions);
        }
        check(loaded, tag + ": the live game data loads");
        if (!loaded) {
            return false;
        }
        world::WorldOptions opts;
        opts.itemCatalog = &catalog;
        opts.progressionTables = &progression;
        opts.creatureData = &creatures;
        opts.lootTables = &loot;
        opts.questData = &quests;
        opts.poiData = &pois;
        opts.interactionData = &interactions;
        opts.gameModes = &modes;
        opts.levelSource = &levels;
        opts.missionData = &missions;
        opts.craftingData = &crafting;
        opts.gatheringData = &gathering;
        opts.conversationData = &conversations;
        opts.chestData = &chests;
        opts.triggerData = &triggers;
        opts.questObjectData = &questObjects;
        opts.combatTables = &combatTables;
        opts.encounterData = &encounters;
        opts.territoryData = &territories;
        opts.fishingData = &fishing;
        opts.housingData = &housing;
        opts.perkData = &perks;
        world = std::make_unique<world::World>(clock, store, appearance, opts);
        (void)add_player(store, "76561198000021601", "Phase21NC", kP21pChar, "Phase21NC", state::WorldPosition{1000.0F, 1000.0F, 50.0F});
        const auto row = store.find_character(kP21pChar);
        if (!row) {
            check(false, tag + ": the test character row exists");
            return false;
        }
        const world::EnterResult entered = world->enter(1, sink, kP21pChar, row->personaId);
        check(entered.entity != nullptr, tag + ": the test character enters the world");
        if (entered.entity != nullptr) {
            entered.entity->progression.level = 65;
        }
        return entered.entity != nullptr;
    }

    world::Entity* character() { return world->find_character(kP21pChar); }
};

const json* p21p_row(const json& manifest, const std::string& id) {
    for (const char* list : {"objectives", "missions", "missionTemplates"}) {
        if (!manifest.contains(list)) {
            continue;
        }
        for (const json& row : manifest[list]) {
            if (row.value("id", "") == id) {
                return &row;
            }
        }
    }
    return nullptr;
}

const json* p21p_task(const json* row, const std::string& id) {
    if (row == nullptr || !row->contains("tasks")) {
        return nullptr;
    }
    for (const json& task : row->at("tasks")) {
        if (task.value("id", "") == id) {
            return &task;
        }
    }
    return nullptr;
}


// Builds the support manifest once for all Phase 21P cases.
struct P21pShared {
    P21pLive live{"soulwarden-p21p-manifest.sqlite"};
    json manifest;
    P21pShared() {
        if (live.setup("P21P manifest")) {
            world::QuestSupport support(*live.world);
            manifest = support.manifest({});
            if (const char* out = std::getenv("SOULWARDEN_P21P_MANIFEST_OUT"); out != nullptr && *out != '\0') {
                std::ofstream file(out);
                file << manifest.dump();
            }
        }
    }
};

const json& p21p_manifest() {
    static P21pShared shared;
    return shared.manifest;
}

void p21p_run(P21pLive& live, int ticks = 3) {
    for (int i = 0; i < ticks; ++i) {
        live.clock.advance(std::chrono::milliseconds(500));
        live.world->tick();
    }
}

void p21p_move(P21pLive& live, float x, float y) {
    world::Entity* ch = live.character();
    ch->position = state::WorldPosition{x, y, 50.0F};
    ch->positionEstimated = false;
    live.world->quests().moved(*ch);
    p21p_run(live);
}

const world::QuestInstance* p21p_quest(P21pLive& live, const std::string& id) {
    world::Entity* ch = live.character();
    for (const world::QuestInstance& q : ch->quests.active) {
        if (q.objective == id) return &q;
    }
    return nullptr;
}

bool p21p_done(P21pLive& live, const std::string& id, std::size_t index) {
    const world::QuestInstance* q = p21p_quest(live, id);
    if (q == nullptr || index >= q->tasks.size()) return false;
    const auto st = q->tasks[index].state;
    return st == world::quest_state::kComplete || st == world::quest_state::kCompleteActive;
}

void p21p_expect(const char* tag, const std::string& qid, const std::string& tid, const std::string& marker) {
    const json* row = p21p_row(p21p_manifest(), qid);
    const json* task = p21p_task(row, tid);
    std::string detail;
    if (row != nullptr && row->contains("blocked")) detail = (*row)["blocked"].dump();
    check(task != nullptr && task->value("supported", false),
          std::string(tag) + ": " + qid + " / " + tid + " is supported " + detail);
    if (task != nullptr && !marker.empty()) {
        const std::string supplier = task->value("supplier", "");
        check(supplier.find(marker) != std::string::npos,
              std::string(tag) + ": " + tid + " names the stand-in '" + marker + "' (supplier: " + supplier + ")");
    }
}

void p21p1_station(const Options&) {
    if (!p21p_have_live_data()) { note("P21P1: no game data"); return; }
    p21p_expect("P21P1", "0424_2022_WC_01", "0424_0101_d_01_OpenConvergenceBox1", "Phase 21P station-tag stand-in");
    const json* row = p21p_row(p21p_manifest(), "0424_2022_WC_01");
    check(row != nullptr && row->value("supported", false), "P21P1: 0424_2022_WC_01 is supported");

    P21pLive live("soulwarden-p21p1.sqlite");
    if (!live.setup("P21P1")) return;
    p21p_move(live, 100.0F, 100.0F);
    world::Entity* ch = live.character();
    check(live.world->quests().grant(*ch, "0424_2022_WC_01", "test", 0).ok(), "P21P1: 0424_2022_WC_01 granted");
    // The hand-in pays territory standing to the territory of the character: stand at the outdoor settlement station.
    const gamedata::QuestObjective* wc01 = live.quests.objective("0424_2022_WC_01");
    check(wc01 != nullptr, "P21P1: 0424_2022_WC_01 exists");
    if (wc01 != nullptr) {
        const gamedata::QuestPin station = world::Quests::phase21p_fallback_pin(live.quests, *wc01, 0, &live.pois);
        p21p_move(live, station.x, station.y);
        ch = live.character();
    }
    // Determine the station from the manifest supplier ("... wcstation -> spawned station <tag>").
    const json* task = p21p_task(row, "0424_0101_d_01_OpenConvergenceBox1");
    const std::string supplier = task != nullptr ? task->value("supplier", "") : std::string{};
    const std::string prefix = "spawned station ";
    const std::size_t at = supplier.find(prefix);
    check(at != std::string::npos, "P21P1: the manifest names the spawned station");
    if (at == std::string::npos) return;
    world::QuestEvent ev;
    ev.kind = world::QuestEventKind::interact;
    ev.keys = {supplier.substr(at + prefix.size())};
    ev.started = false;
    (void)live.world->quests().event(*ch, ev);
    ev.started = true;
    (void)live.world->quests().event(*ch, ev);
    p21p_run(live);
    const bool done = p21p_done(live, "0424_2022_WC_01", 0);
    const std::uint64_t progress = live.world->quests().event_progress(ch->characterId, "EventProgress");
    check(done || (p21p_quest(live, "0424_2022_WC_01") == nullptr && progress >= 500U),
          "P21P1: interacting with the spawned station completes the wcstation task");
    check(progress == 500U, "P21P1: the completed Winter Convergence quest records 500 local EventProgress (got "
                               + std::to_string(progress) + ")");
}

void p21p2_arrival(const Options&) {
    if (!p21p_have_live_data()) { note("P21P2: no game data"); return; }
    p21p_expect("P21P2", "03_SQ_04_WulfstanGlyphs", "03_SQ_04_WulfstanGlyphs_GoToKazu", "Phase 21P arrival autocomplete stand-in");
    p21p_expect("P21P2", "0726_0101_MightyTempest", "0726_0101_d_01a_AreaTrigger", "Phase 21P arrival autocomplete stand-in");
    p21p_expect("P21P2", "09A_S19_DestroyBadPlants_v2", "09A_S19_Plant", "stand-in");

    P21pLive live("soulwarden-p21p2.sqlite");
    if (!live.setup("P21P2")) return;
    const std::pair<const char*, const char*> cases[] = {
        {"03_SQ_04_WulfstanGlyphs", "03_SQ_04_WulfstanGlyphs_GoToKazu"},
        {"0726_0101_MightyTempest", "0726_0101_d_01a_AreaTrigger"},
        {"09A_S19_DestroyBadPlants_v2", "09A_S19_Plant"},
    };
    for (const auto& [qid, tid] : cases) {
        p21p_move(live, 100.0F, 100.0F);
        world::Entity* ch = live.character();
        const gamedata::QuestObjective* obj = live.quests.objective(qid);
        check(obj != nullptr, std::string("P21P2: ") + qid + " exists");
        if (obj == nullptr) continue;
        const gamedata::QuestPin pin = world::Quests::phase21p_fallback_pin(live.quests, *obj, 0, &live.pois);
        if (p21p_quest(live, qid) == nullptr) {
            check(live.world->quests().grant(*ch, qid, "test", 0).ok(), std::string("P21P2: granted ") + qid);
        }
        p21p_move(live, pin.x + 200.0F, pin.y);
        check(p21p_quest(live, qid) != nullptr && !p21p_done(live, qid, 0),
              std::string("P21P2: ") + tid + " waits 200 m from its pin");
        p21p_move(live, pin.x + 5.0F, pin.y);
        check(p21p_quest(live, qid) == nullptr || p21p_done(live, qid, 0),
              std::string("P21P2: ") + tid + " completes within 30 m of its pin");
    }
}

void p21p3_items(const Options&) {
    if (!p21p_have_live_data()) { note("P21P3: no game data"); return; }
    p21p_expect("P21P3", "0424_2022_WC_02", "0424_0105_d_01_HavePresent1", "Phase 21P direct collection credit stand-in");
    p21p_expect("P21P3", "0424_2022_WC_03", "0424_0104_d_01_HaveGleamite1", "Phase 21P direct collection credit stand-in");
    p21p_expect("P21P3", "0424_2022_WC_04", "0424_0108_d_01_HaveYetiHorn1", "Phase 21P direct collection credit stand-in");
    p21p_expect("P21P3", "Quest_42000", "Quest_42000_Task_1", "Phase 21P solo item grant stand-in");
    p21p_expect("P21P3", "13_Summer_03_CatchSturgeon", "13_Summer_03_CatchSturgeon_catch1SturgeonS", "Phase 21P seasonal fishing stand-in");
    for (const char* id : {"0424_2022_WC_01", "0424_2022_WC_02", "0424_2022_WC_03", "0424_2022_WC_04"}) {
        const json* row = p21p_row(p21p_manifest(), id);
        check(row != nullptr && row->value("supported", false), std::string("P21P3: Winter Convergence quest supported: ") + id
              + (row != nullptr ? " " + (*row)["blocked"].dump() : std::string{}));
    }

    {
        P21pLive live("soulwarden-p21p3a.sqlite");
        if (!live.setup("P21P3")) return;
        p21p_move(live, 100.0F, 100.0F);
        world::Entity* ch = live.character();
        check(live.world->quests().grant(*ch, "Quest_42000", "test", 0).ok(), "P21P3: Quest_42000 granted");
        p21p_run(live);
        check(world::Inventory::count(*ch, "17_CQ_SoulFragment") >= 1U,
              "P21P3: 17_CQ_SoulFragment is granted when the step that needs it activates");
    }
    {
        P21pLive live("soulwarden-p21p3b.sqlite");
        if (!live.setup("P21P3")) return;
        p21p_move(live, 100.0F, 100.0F);
        world::Entity* ch = live.character();
        const gamedata::QuestObjective* obj = live.quests.objective("0424_2022_WC_04");
        check(obj != nullptr, "P21P3: 0424_2022_WC_04 exists");
        if (obj == nullptr) return;
        check(live.world->quests().grant(*ch, "0424_2022_WC_04", "test", 0).ok(), "P21P3: 0424_2022_WC_04 granted");
        const gamedata::QuestPin pin = world::Quests::phase21p_fallback_pin(live.quests, *obj, 0, &live.pois);
        p21p_move(live, pin.x + 200.0F, pin.y);
        check(!p21p_done(live, "0424_2022_WC_04", 0), "P21P3: no direct credit for WC_WinterWarrior_Horn far from the pin");
        p21p_move(live, pin.x + 3.0F, pin.y);
        const std::uint64_t progress = live.world->quests().event_progress(ch->characterId, "EventProgress");
        check(p21p_done(live, "0424_2022_WC_04", 0) || progress >= 1500U,
              "P21P3: WC_WinterWarrior_Horn gets direct collection credit near the pin");
        check(progress == 1500U, "P21P3: WC_04 records 1500 local EventProgress (got " + std::to_string(progress) + ")");
    }
}

void p21p4_grants(const Options&) {
    if (!p21p_have_live_data()) { note("P21P4: no game data"); return; }
    for (const char* id : {"0424_2022_WC_01", "09A_M1_EnterZone_RW", "09A_M1_EnterZone_SM"}) {
        const json* row = p21p_row(p21p_manifest(), id);
        bool found = false;
        if (row != nullptr && row->contains("grants")) {
            for (const json& g : (*row)["grants"]) {
                found = found || (g.value("source", "") == "proximity_stand_in" && g.value("supported", false)
                                  && g.value("reason", "").find("stand-in") != std::string::npos);
            }
        }
        check(found && row->value("supported", false), std::string("P21P4: proximity auto-grant stand-in supports ") + id);
    }
    p21p_expect("P21P4", "0726_0106_PossessionOfRusso", "0726_0106_d_01a_TalkToRusso", "Phase 21P unplaced-NPC talk waiver stand-in");

    {
        P21pLive live("soulwarden-p21p4a.sqlite");
        if (!live.setup("P21P4")) return;
        p21p_move(live, 100.0F, 100.0F);
        const gamedata::QuestObjective* obj = live.quests.objective("0424_2022_WC_01");
        check(obj != nullptr, "P21P4: 0424_2022_WC_01 exists");
        if (obj == nullptr) return;
        const gamedata::QuestPin pin = world::Quests::phase21p_fallback_pin(live.quests, *obj, 0, &live.pois);
        p21p_move(live, pin.x + 200.0F, pin.y);
        check(p21p_quest(live, "0424_2022_WC_01") == nullptr, "P21P4: WC_01 is not granted 200 m from its anchor");
        p21p_move(live, pin.x + 2.0F, pin.y + 2.0F);
        check(p21p_quest(live, "0424_2022_WC_01") != nullptr, "P21P4: WC_01 is auto-granted within 30 m of its anchor");
    }
    {
        P21pLive live("soulwarden-p21p4b.sqlite");
        if (!live.setup("P21P4")) return;
        p21p_move(live, 100.0F, 100.0F);
        world::Entity* ch = live.character();
        check(live.world->quests().grant(*ch, "13_Summer_04_Carpenter", "test", 0).ok(), "P21P4: 13_Summer_04_Carpenter granted");
        p21p_run(live);
        check(p21p_done(live, "13_Summer_04_Carpenter", 0)
                  || live.world->quests().event_progress(ch->characterId, "SummerEventProgress") >= 250U,
              "P21P4: the talk-to step of an unplaced NPC is waived");
    }
}

void p21p5_waivers_and_kills(const Options&) {
    if (!p21p_have_live_data()) { note("P21P5: no game data"); return; }
    p21p_expect("P21P5", "12A_MSQ_24_DefeatGawain", "12A_MSQ_24_DefeatGawain_CollectCrownItem", "Phase 21P blank-item waiver stand-in");
    p21p_expect("P21P5", "Quest_28004", "Quest_28004_Task_4", "Phase 21P blank-item waiver stand-in");
    p21p_expect("P21P5", "Quest_28005", "Quest_28005_Task_3", "Phase 21P blank-item waiver stand-in");
    p21p_expect("P21P5", "08a11_08a03_EndOfHerReign", "08a11_08a03_d_02_TaskKillContribution_ZhouTaiying", "stand-in");
    p21p_expect("P21P5", "04A_Side02_06_Amrine", "0411_0413_d_02_task_KillForeman", "stand-in");

    P21pLive live("soulwarden-p21p5.sqlite");
    if (!live.setup("P21P5")) return;
    const gamedata::QuestObjective* bossObj = live.quests.objective("08a11_08a03_EndOfHerReign");
    check(bossObj != nullptr && bossObj->nodes.size() > 1, "P21P5: boss quest exists");
    if (bossObj == nullptr || bossObj->nodes.size() <= 1) return;
    const gamedata::QuestTask& task = live.quests.task(bossObj->nodes[1].task);
    const auto remap = world::Quests::solo_boss_remap_stand_in(*bossObj, task, &live.creatures, &live.loot);
    const auto family = world::same_family_kill_stand_in(live.quests, *bossObj, 1, &live.creatures, &live.loot, &live.pois);
    check(remap.has_value() || family.has_value(), "P21P5: dynasty_empress resolves to an open-world creature stand-in");
    if (!remap) return;
    const auto again = world::Quests::solo_boss_remap_stand_in(*bossObj, task, &live.creatures, &live.loot);
    check(again.has_value() && again->kindId == remap->kindId, "P21P5: boss remap is deterministic");
    if (family) return;
    const gamedata::CreatureKind* kind = live.creatures.find_kind(remap->kindId);
    check(kind != nullptr, "P21P5: remapped creature exists");
    if (kind == nullptr) return;
    world::Entity* ch = live.character();
    check(live.world->quests().grant(*ch, "08a11_08a03_EndOfHerReign", "test", 0).ok(), "P21P5: boss quest granted");
    (void)live.world->quests().complete_active_tasks(*ch, "08a11_08a03_EndOfHerReign",
                                                     {live.quests.task(bossObj->nodes[0].task).id});
    world::Entity creature;
    creature.creature.kind = kind;
    creature.position = ch->position;
    for (std::uint64_t i = 0; i < 3 && p21p_quest(live, "08a11_08a03_EndOfHerReign") != nullptr
                               && !p21p_done(live, "08a11_08a03_EndOfHerReign", 1); ++i) {
        live.world->quests().killed(creature, {ch}, {remap->category}, "", 9100 + i);
    }
    p21p_run(live);
    check(p21p_quest(live, "08a11_08a03_EndOfHerReign") == nullptr || p21p_done(live, "08a11_08a03_EndOfHerReign", 1),
          "P21P5: killing the remapped open-world creature credits the boss task");
}

void p21p6_supported_set(const Options&) {
    if (!p21p_have_live_data()) { note("P21P6: no game data"); return; }
    const json& manifest = p21p_manifest();
    std::unordered_set<std::string> nowSupported;
    std::size_t devSup = 0;
    for (const char* key : {"objectives", "missionTemplates"}) {
        if (!manifest.contains(key)) continue;
        for (const json& row : manifest[key]) {
            if (row.value("supported", false)) {
                nowSupported.insert(std::string(key) + ":" + row.value("id", ""));
                if (row.value("kind", "") == "developer") ++devSup;
            }
        }
    }
    const json& counts = manifest["counts"];
    const std::size_t supported = counts.value("supported", std::size_t{0});
    const std::size_t objectives = counts["supportedByKind"].value("objective", std::size_t{0});
    check(devSup == 0, "P21P6: developer supported count stays 0");
    check(counts.value("retired", std::size_t{0}) == 11, "P21P6: retired count stays 11");
    // Live baseline 18468fc: 1969 supported rows, 952 player objectives, 338 MSQ.
    check(supported > 1969, "P21P6: supported rows increased above 1969 (got " + std::to_string(supported) + ")");
    check(objectives > 952, "P21P6: supported player objectives increased above 952 (got " + std::to_string(objectives) + ")");

    const char* baselineEnv = std::getenv("SOULWARDEN_PHASE21P_BASELINE");
    const std::filesystem::path baselinePath = baselineEnv != nullptr ? baselineEnv : "";
    if (std::filesystem::exists(baselinePath)) {
        std::ifstream in(baselinePath);
        const json baseline = json::parse(in, nullptr, false);
        check(baseline.is_object(), "P21P6: baseline manifest parses");
        std::size_t lost = 0;
        if (baseline.is_object()) {
            for (const char* key : {"objectives", "missionTemplates"}) {
                if (!baseline.contains(key)) continue;
                for (const json& row : baseline[key]) {
                    const std::string id = std::string(key) + ":" + row.value("id", "");
                    if (row.value("supported", false) && nowSupported.count(id) == 0) {
                        ++lost;
                        note("P21P6 LOST: " + id);
                    }
                }
            }
        }
        check(lost == 0, "P21P6: 0 previously supported rows lost compared with the live 18468fc baseline (lost="
                             + std::to_string(lost) + ")");
    }
}

} // namespace

std::vector<Case> phase21p_quest_fallbacks_cases() {
    return {
        {"P21P1", "Phase 21P: station-tag fallback (wcstation) and local EventProgress reward", p21p1_station},
        {"P21P2", "Phase 21P: arrival autocomplete for missing POITag, triggers and game events", p21p2_arrival},
        {"P21P3", "Phase 21P: missing item sources (direct collection credit and solo item grant)", p21p3_items},
        {"P21P4", "Phase 21P: proximity auto-grant for unplaced quest-givers and TalkTo waiver", p21p4_grants},
        {"P21P5", "Phase 21P: blank ItemName waiver and boss remaps", p21p5_waivers_and_kills},
        {"P21P6", "Phase 21P: supported-set comparison against baseline (0 lost, counts up)", p21p6_supported_set},
    };
}

} // namespace soulwarden::backend::tests

// Phase 20: the teleporters. Commit A: the two Asena trial exits and the Morgaine boat (quest-state requirements evaluated with
// Quests::conditional), the MSQ3 Ebonscale exit (from the data: the paired entrance teleporter), and the Season 4 door exit (hand-picked).

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "gamedata/appearance_tables.h"
#include "gamedata/creature_data.h"
#include "gamedata/fishing_data.h"
#include "gamedata/game_modes.h"
#include "gamedata/housing_data.h"
#include "gamedata/interaction_data.h"
#include "gamedata/item_catalog.h"
#include "gamedata/level_data.h"
#include "gamedata/loot_tables.h"
#include "gamedata/mission_data.h"
#include "gamedata/poi_data.h"
#include "gamedata/progression_tables.h"
#include "gamedata/quest_data.h"
#include "gamedata/teleporter_destinations.h"
#include "state/store.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/test_players.h"
#include "world/entity.h"
#include "world/interactions.h"
#include "world/ownership.h"
#include "world/quests.h"
#include "world/world.h"

namespace soulwarden::backend::tests {
namespace {

struct Clock final : world::WorldClock {
    time_point current{std::chrono::seconds(9000)};
    [[nodiscard]] time_point now() const override { return current; }
    [[nodiscard]] std::int64_t wall_offset_ns() const override { return 1798000000000000000LL; }
    void advance(std::chrono::milliseconds duration) { current += duration; }
};

struct Sink final : world::SessionSink {
    void character_lost(world::LostCause) override {}
};

std::filesystem::path gamedata_dir() {
    if (const char* fromEnv = std::getenv("SOULWARDEN_GAMEDATA_DIR"); fromEnv != nullptr && *fromEnv != '\0') {
        return fromEnv;
    }
    const char* home = std::getenv("HOME");
    return std::filesystem::path(home != nullptr ? home : "") / ".local/share/soulwarden/gamedata";
}

struct Live {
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
    gamedata::FishingData fishing;
    gamedata::HousingData housing;
    gamedata::MissionData missions;
    Clock clock;
    Sink sinks[4];
    std::unique_ptr<world::World> world;
    bool ok{false};

    explicit Live(const char* name)
        : dbPath(std::filesystem::temp_directory_path() / name), levels((gamedata_dir() / "levels").string()) {
        std::filesystem::remove(dbPath);
        const std::filesystem::path dir = gamedata_dir();
        const bool loaded = store.open(dbPath.string()) && catalog.load((dir / "item-catalog.json").string())
                            && progression.load((dir / "progression-tables.json").string())
                            && creatures.load((dir / "creatures.json").string()) && loot.load((dir / "loot-tables.json").string())
                            && quests.load((dir / "quest-data.json").string()) && pois.load((dir / "poi-data.json").string())
                            && interactions.load((dir / "interaction-data.json").string())
                            && modes.load((dir / "game-modes.json").string())
                            && fishing.load((dir / "fishing-data.json").string())
                            && housing.load((dir / "housing-data.json").string())
                            && missions.load((dir / "mission-data.json").string());
        check(loaded, std::string(name) + ": the live game data loads");
        if (!loaded) {
            return;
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
        opts.fishingData = &fishing;
        opts.housingData = &housing;
        opts.missionData = &missions;
        world = std::make_unique<world::World>(clock, store, appearance, opts);
        ok = true;
    }
    ~Live() {
        world.reset();
        std::filesystem::remove(dbPath);
    }

    world::Entity* spawn(const std::string& cid, std::uint64_t sid, state::WorldPosition pos) {
        const std::string steam = "7656119800021" + std::to_string(sid);
        const Player player = add_player(store, steam, "P20T" + std::to_string(sid), cid, "P20T" + std::to_string(sid), pos);
        const world::EnterResult entered =
            world->enter(static_cast<world::SessionId>(sid), sinks[sid % 4], cid, player.account.personaId);
        world::Entity* e = world->find_character(cid);
        check(entered.entity != nullptr && e != nullptr, "P20T: enter world " + cid);
        if (e != nullptr) {
            e->progression.level = 65;
        }
        return e;
    }
};

const std::string kA = "p20t-a";

float dist(const state::WorldPosition& a, const state::WorldPosition& b) {
    return std::hypot(std::hypot(a.x - b.x, a.y - b.y), a.z - b.z);
}

std::string verdict_text(world::InteractionVerdict v) {
    return std::to_string(static_cast<int>(v));
}

const gamedata::InteractionObject* object_by_key(const gamedata::InteractionData& data, const std::string& key) {
    for (const gamedata::InteractionObject& o : data.objects()) {
        if (o.key == key) {
            return &o;
        }
    }
    return nullptr;
}

/** Uses the teleporter bound of the object with this slot (or the first teleporter bound when slot is < 0). */
world::InteractionVerdict use_slot(Live& live, world::SessionId session, const std::string& key, int slot) {
    const gamedata::InteractionObject* obj = object_by_key(live.interactions, key);
    if (obj == nullptr) {
        return world::InteractionVerdict::unknownObject;
    }
    const std::uint32_t teleporter = gamedata::interaction_option_id("InteractTeleporter");
    for (std::uint32_t bi = 0; bi < obj->bounds.size(); ++bi) {
        if (slot >= 0 && static_cast<int>(obj->bounds[bi].slot) != slot) {
            continue;
        }
        for (const gamedata::BoundOption& item : obj->bounds[bi].options) {
            const gamedata::InteractionOption& row = live.interactions.options()[item.option];
            if (row.id != teleporter) {
                continue;
            }
            world::InteractionRequest request;
            request.object.actor = obj->actor;
            request.object.group = obj->group;
            request.object.target = obj->bounds[bi].target;
            request.action = row.action;
            request.baseAction = row.committed ? row.action : 0;
            request.optionEntity = item.entity;
            request.optionId = row.id;
            request.committed = row.committed;
            return live.world->interactions().request(session, request);
        }
    }
    return world::InteractionVerdict::unknownOption;
}

const gamedata::InteractionBound* bound_of_slot(const gamedata::InteractionObject& obj, int slot) {
    for (const gamedata::InteractionBound& b : obj.bounds) {
        if (slot < 0 || static_cast<int>(b.slot) == slot) {
            return &b;
        }
    }
    return nullptr;
}

/** Puts the character at the bound of the slot. */
world::Entity* stand_at(Live& live, const std::string& key, int slot) {
    const gamedata::InteractionObject* obj = object_by_key(live.interactions, key);
    check(obj != nullptr, "P20T: the teleporter " + key + " is in the interaction data");
    if (obj == nullptr) {
        return nullptr;
    }
    const gamedata::InteractionBound* b = bound_of_slot(*obj, slot);
    check(b != nullptr, "P20T: the teleporter " + key + " has the slot " + std::to_string(slot));
    if (b == nullptr) {
        return nullptr;
    }
    world::Entity* a = live.world->find_character(kA);
    if (a == nullptr) {
        a = live.spawn(kA, 211, b->position);
    }
    if (a != nullptr) {
        a->position = b->position;
        a->positionEstimated = false;
    }
    return a;
}

bool grant(Live& live, const std::string& objective) {
    world::Entity* a = live.world->find_character(kA);
    const world::QuestResult r = live.world->quests().grant(*a, objective, "command", 0);
    check(r.ok(), "P20T: grant " + objective + " (error " + std::to_string(static_cast<int>(r.error)) + ")");
    return r.ok();
}

/** Sets the state of one task of an active objective of the character. */
bool set_task(Live& live, const std::string& objective, const std::string& task, std::uint8_t state) {
    world::Entity* a = live.world->find_character(kA);
    const gamedata::QuestObjective* row = live.quests.objective(objective);
    if (a == nullptr || row == nullptr) {
        return false;
    }
    for (world::QuestInstance& quest : a->quests.active) {
        if (quest.objective != objective) {
            continue;
        }
        for (std::size_t i = 0; i < row->nodes.size() && i < quest.tasks.size(); ++i) {
            if (row->nodes[i].task != gamedata::kNoTask && live.quests.task(row->nodes[i].task).id == task) {
                quest.tasks[i].state = state;
                return true;
            }
        }
    }
    return false;
}

void give_achievement(Live& live, const char* id) {
    world::Entity* a = live.world->find_character(kA);
    const auto bit = live.world->ownership().achievement_bit(id);
    check(bit.has_value(), std::string("P20T: the achievement ") + id + " exists");
    if (a != nullptr && bit && !std::binary_search(a->achievements.begin(), a->achievements.end(), *bit)) {
        a->achievements.push_back(*bit);
        std::sort(a->achievements.begin(), a->achievements.end());
    }
}

// ---------------------------------------------------------------- commit A

void check_simple_destination(const char* label, const char* key, state::WorldPosition expected) {
    Live live((std::string("soulwarden-p20t-") + label + ".sqlite").c_str());
    if (!live.ok) {
        return;
    }
    const gamedata::TeleporterDestination* dest = gamedata::teleporter_destination(key);
    check(dest != nullptr && !gamedata::teleporter_refused(key), std::string(label) + ": " + key + " has a usable destination");
    if (dest == nullptr) {
        return;
    }
    check(dist(dest->destination, expected) < 0.01F, std::string(label) + ": the destination is the expected landing");
    world::Entity* a = stand_at(live, key, -1);
    if (a == nullptr) {
        return;
    }
    const world::InteractionVerdict v = use_slot(live, 211, key, -1);
    a = live.world->find_character(kA);
    check(v == world::InteractionVerdict::accepted, std::string(label) + ": the teleporter is accepted (verdict " + verdict_text(v) + ")");
    check(a != nullptr && dist(a->position, expected) < 0.5F, std::string(label) + ": the player lands at the expected place");
}

void p20t_ebonscale_exit(const Options&) {
    check_simple_destination("P20TA1", "abf63990-3056-a97d-4e0a-e651e353dac8", {6105.620F, 4255.110F, 80.660F});
}

void p20t_season4_exit(const Options&) {
    check_simple_destination("P20TA2", "87ea00e2-d282-4499-8feb-e3c313360c7a", {6323.086F, 6421.009F, 87.847F});
}

void asena_exit(const char* label, const char* key, const char* objective, const char* task, const char* npa) {
    Live live((std::string("soulwarden-p20t-") + label + ".sqlite").c_str());
    if (!live.ok) {
        return;
    }
    const gamedata::TeleporterDestination* dest = gamedata::teleporter_destination(key);
    check(dest != nullptr && !gamedata::teleporter_refused(key), std::string(label) + ": " + key + " has a usable destination");
    world::Entity* a = stand_at(live, key, -1);
    if (dest == nullptr || a == nullptr) {
        return;
    }
    const state::WorldPosition start = a->position;
    world::InteractionVerdict v = use_slot(live, 211, key, -1);
    a = live.world->find_character(kA);
    check(v != world::InteractionVerdict::accepted && dist(a->position, start) < 0.01F,
          std::string(label) + ": with no quest the exit is refused (verdict " + verdict_text(v) + ")");
    if (!grant(live, objective)) {
        return;
    }
    check(!live.world->quests().conditional(*live.world->find_character(kA), npa),
          std::string(label) + ": the quest alone does not meet " + npa);
    v = use_slot(live, 211, key, -1);
    a = live.world->find_character(kA);
    check(v != world::InteractionVerdict::accepted && dist(a->position, start) < 0.01F,
          std::string(label) + ": before the trial task is complete the exit is refused (verdict " + verdict_text(v) + ")");
    check(set_task(live, objective, task, world::quest_state::kComplete), std::string(label) + ": the task " + task + " is in the quest");
    check(live.world->quests().conditional(*live.world->find_character(kA), npa),
          std::string(label) + ": the completed trial task meets " + npa);
    v = use_slot(live, 211, key, -1);
    a = live.world->find_character(kA);
    check(v == world::InteractionVerdict::accepted,
          std::string(label) + ": after the trial the exit is accepted (verdict " + verdict_text(v) + ")");
    check(a != nullptr && dist(a->position, dest->destination) < 0.5F, std::string(label) + ": the exit moves the player to its destination");
}

void p20t_asena1_exit(const Options&) {
    asena_exit("P20TA3", "e2b5f68a-5a48-7059-6b91-801ceebb4ddb", "Quest_18012", "Quest_18012_Task_14",
               "*17_MSQ_Quest_18012_Asena1TrialComplete");
}

void p20t_asena2_exit(const Options&) {
    asena_exit("P20TA4", "e72506be-837a-0fee-fbdc-0d5494bb38e4", "Quest_18018", "Quest_18018_Task_18",
               "*17_MSQ_Quest_18018_Asena2TrialComplete");
}

void p20t_morgaine_boat(const Options&) {
    const char* label = "P20TA5";
    const std::string key = "606f1ab9-ad1a-b86c-01fd-6077ea93c2c3";
    Live live("soulwarden-p20t-morgaine.sqlite");
    if (!live.ok) {
        return;
    }
    const gamedata::TeleporterDestination* dest = gamedata::teleporter_destination(key);
    check(dest != nullptr && !gamedata::teleporter_refused(key), std::string(label) + ": the Morgaine boat has a usable destination");
    world::Entity* a = stand_at(live, key, -1);
    if (dest == nullptr || a == nullptr) {
        return;
    }
    const state::WorldPosition start = a->position;
    world::InteractionVerdict v = use_slot(live, 211, key, -1);
    a = live.world->find_character(kA);
    check(v != world::InteractionVerdict::accepted && dist(a->position, start) < 0.01F,
          std::string(label) + ": with no quest the boat is refused (verdict " + verdict_text(v) + ")");
    if (!grant(live, "Quest_18009")) {
        return;
    }
    // u:Quest_18009/Quest_18009_Task_1: the task active or complete.
    (void)set_task(live, "Quest_18009", "Quest_18009_Task_1", world::quest_state::kActive);
    const bool open = live.world->quests().conditional(*live.world->find_character(kA), "*SwapActive_18035_Morgaine");
    v = use_slot(live, 211, key, -1);
    a = live.world->find_character(kA);
    note(std::string(label) + " SwapActive with Quest_18009: " + (open ? "true" : "false") + ", verdict " + verdict_text(v));
    check(open == (v == world::InteractionVerdict::accepted),
          std::string(label) + ": the boat moves the player only while *SwapActive_18035_Morgaine is true");
    if (open) {
        check(dist(a->position, dest->destination) < 0.5F, std::string(label) + ": the boat moves the player to its destination");
        // l:Quest_18013: while Quest_18013 is active the swap is off.
        a->position = start;
        if (grant(live, "Quest_18013")) {
            const bool locked = !live.world->quests().conditional(*live.world->find_character(kA), "*SwapActive_18035_Morgaine");
            v = use_slot(live, 211, key, -1);
            a = live.world->find_character(kA);
            check(!locked || (v != world::InteractionVerdict::accepted && dist(a->position, start) < 0.01F),
                  std::string(label) + ": with Quest_18013 active the boat is refused (verdict " + verdict_text(v) + ")");
        }
    } else {
        check(dist(a->position, start) < 0.01F, std::string(label) + ": the refused boat does not move the player");
    }
}

void p20t_other_unresolved_stay_unsupported(const Options&) {
    // The allowlist is only the three teleporters: another bound with an unresolved quest-state requirement stays unsupported.
    Live live("soulwarden-p20t-allowlist.sqlite");
    if (!live.ok) {
        return;
    }
    const std::string key = "b35464fd-f451-4b33-5f65-890190585ac6"; // entrance_questvarlaam_locked, *17_MSQ_Quest_18012_Asena1TrialComplete
    const gamedata::InteractionObject* obj = object_by_key(live.interactions, key);
    check(obj != nullptr && !obj->bounds.empty(), "P20TA6: the Varlaam entrance is in the interaction data");
    if (obj == nullptr || obj->bounds.empty()) {
        return;
    }
    std::size_t bi = obj->bounds.size();
    for (std::size_t i = 0; i < obj->bounds.size(); ++i) {
        if (!obj->bounds[i].unresolved.empty() && !obj->bounds[i].options.empty()) {
            bi = i;
            break;
        }
    }
    check(bi < obj->bounds.size(), "P20TA6: the Varlaam entrance has an unresolved requirement");
    if (bi == obj->bounds.size()) {
        return;
    }
    world::Entity* a = live.spawn(kA, 211, obj->bounds[bi].position);
    if (a == nullptr) {
        return;
    }
    a->position = obj->bounds[bi].position;
    a->positionEstimated = false;
    if (grant(live, "Quest_18012")) {
        (void)set_task(live, "Quest_18012", "Quest_18012_Task_14", world::quest_state::kComplete);
    }
    const gamedata::BoundOption& item = obj->bounds[bi].options[0];
    const gamedata::InteractionOption& row = live.interactions.options()[item.option];
    world::InteractionRequest request;
    request.object.actor = obj->actor;
    request.object.group = obj->group;
    request.object.target = obj->bounds[bi].target;
    request.action = row.action;
    request.baseAction = row.committed ? row.action : 0;
    request.optionEntity = item.entity;
    request.optionId = row.id;
    request.committed = row.committed;
    const world::InteractionVerdict v = live.world->interactions().request(211, request);
    check(v == world::InteractionVerdict::unsupported,
          "P20TA6: a bound outside the allowlist with an unresolved requirement stays unsupported (verdict " + verdict_text(v) + ")");
}


// ---------------------------------------------------------------- commit B: the Necropolis pads (our documented rule)

constexpr state::WorldPosition kNecroStart{4590.205F, 9210.449F, 365.021F};
constexpr state::WorldPosition kNecroGroup1{4584.165F, 9107.949F, 402.371F};
constexpr state::WorldPosition kNecroGroup2{4395.875F, 8965.249F, 373.141F};
constexpr state::WorldPosition kNecroExitPortal{4708.505F, 9077.919F, 417.021F};
const std::string kNecro = "b93dc1c6-4c92-5a50-986a-9889275dc2d5";

void necro_pad(Live& live, const char* label, int slot, state::WorldPosition expected, const char* what) {
    world::Entity* a = stand_at(live, kNecro, slot);
    if (a == nullptr) {
        return;
    }
    const world::InteractionVerdict v = use_slot(live, 211, kNecro, slot);
    a = live.world->find_character(kA);
    note(std::string(label) + " slot " + std::to_string(slot) + " verdict " + verdict_text(v) + " position "
         + std::to_string(a->position.x) + " " + std::to_string(a->position.y) + " " + std::to_string(a->position.z));
    check(v == world::InteractionVerdict::accepted,
          std::string(label) + ": " + what + " (slot " + std::to_string(slot) + ") is accepted (verdict " + verdict_text(v) + ")");
    check(a != nullptr && dist(a->position, expected) < 0.5F, std::string(label) + ": " + what + " lands at the expected place");
}

void p20t_necropolis_pads(const Options&) {
    Live live("soulwarden-p20t-necro.sqlite");
    if (!live.ok) {
        return;
    }
    check(!gamedata::teleporter_refused(kNecro), "P20TB1: the Necropolis complex is no longer refused");
    const gamedata::InteractionObject* obj = object_by_key(live.interactions, kNecro);
    check(obj != nullptr && obj->bounds.size() == 30, "P20TB1: the Necropolis complex has 30 pads");
    if (obj == nullptr) {
        return;
    }
    std::size_t mapped = 0;
    for (const gamedata::InteractionBound& b : obj->bounds) {
        mapped += gamedata::necropolis_pad_destination(b.slot) != nullptr ? 1 : 0;
    }
    check(mapped == 30, "P20TB1: each of the 30 pads has a destination (" + std::to_string(mapped) + ")");
    if (stand_at(live, kNecro, 31) == nullptr) {
        return;
    }
    // The start pad needs its lore achievement.
    give_achievement(live, "Lore_unlock_Tales_of_Brimstone_Sands_Title_17_01");
    necro_pad(live, "P20TB1", 118, kNecroGroup1, "the puzzle start pad");
    necro_pad(live, "P20TB1", 34, kNecroGroup2, "the CORRECT pad of group 1");
    necro_pad(live, "P20TB1", 31, kNecroStart, "a wrong pad of group 1");
}

void p20t_necropolis_final_pads(const Options&) {
    Live live("soulwarden-p20t-necro-final.sqlite");
    if (!live.ok) {
        return;
    }
    if (stand_at(live, kNecro, 49) == nullptr) {
        return;
    }
    give_achievement(live, "16_NecropolisComplete");
    necro_pad(live, "P20TB2", 49, kNecroStart, "the CORRECT pad of group 9 (to the trial-complete platform)");
    necro_pad(live, "P20TB2", 51, kNecroStart, "a wrong pad of group 9");
    necro_pad(live, "P20TB2", 115, kNecroExitPortal, "the trial-complete pad");
    necro_pad(live, "P20TB2", 117, kNecroStart, "the exit portal");
    // Without 16_NecropolisComplete the trial-complete pad and the exit portal keep their achievement gate.
    world::Entity* a = live.world->find_character(kA);
    const auto bit = live.world->ownership().achievement_bit("16_NecropolisComplete");
    if (a != nullptr && bit) {
        a->achievements.erase(std::remove(a->achievements.begin(), a->achievements.end(), *bit), a->achievements.end());
    }
    a = stand_at(live, kNecro, 117);
    const state::WorldPosition before = a->position;
    const world::InteractionVerdict v = use_slot(live, 211, kNecro, 117);
    a = live.world->find_character(kA);
    check(v != world::InteractionVerdict::accepted && dist(a->position, before) < 0.01F,
          "P20TB2: without 16_NecropolisComplete the exit portal is refused (verdict " + verdict_text(v) + ")");
}

} // namespace

std::vector<Case> phase20t_cases() {
    return {
        {"P20TA1", "Phase 20: the MSQ3 Ebonscale exit lands at the paired entrance teleporter", p20t_ebonscale_exit},
        {"P20TA2", "Phase 20: the Season 4 door exit lands at the hand-picked spot by CastleDoor3", p20t_season4_exit},
        {"P20TA3", "Phase 20: the first Asena trial exit opens after Quest_18012_Task_14", p20t_asena1_exit},
        {"P20TA4", "Phase 20: the second Asena trial exit opens after Quest_18018_Task_18", p20t_asena2_exit},
        {"P20TA5", "Phase 20: the Morgaine boat follows *SwapActive_18035_Morgaine", p20t_morgaine_boat},
        {"P20TA6", "Phase 20: other unresolved requirements stay unsupported", p20t_other_unresolved_stay_unsupported},
        {"P20TB1", "Phase 20: the Necropolis start pad, a correct pad, and a wrong pad", p20t_necropolis_pads},
        {"P20TB2", "Phase 20: the Necropolis final pads, the trial-complete pad, and the exit portal", p20t_necropolis_final_pads},
    };
}

} // namespace soulwarden::backend::tests

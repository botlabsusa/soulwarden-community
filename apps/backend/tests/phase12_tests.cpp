// Phase 12 tests: the Ghazi p4 stand-in on the slot of p6, and the Community-Edition POI fallback.
//
//   P12A1  The slot of 1625_Ghazi_p6 at the cave of Brimstone Sands (6453.06, 8312.53, 167.90) is there for a character while
//          SwapActive_1625_Ghazi_p4_On or SwapActive_1625_Ghazi_p6_On is set. While the flag of p4 is set (and the rule of p6 does not
//          hold) it speaks as 1625_Ghazi_p4: it offers 1625_0202_pastprologue and 1624_0301_wateringtheseed, and the hand-in of
//          1625_0202_pastprologue (NpcDestinationId 1625_Ghazi_p4) is not refused as the wrong person. The support manifest supports the
//          two offers of p4.
//   P12B1  The CE POI fallback: a go-to task and a location-rule task of an unshaped POITag are inside within 55 m of their real quest pin
//          (or of the verified fit point), and outside farther away. A task of a tag with an authentic shape gets no fallback.
//   P12B2  Stage B3: the blank POITag go-to tasks of 99C_MSQ_03_AncientBridge and 99E_MSQ_10_ToCaerDun are inside within 55 m of the pin of
//          the adjacent task. The support manifest supports the MSQ quests of 12A, 12B, and B3.

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "gamedata/poi_data.h"
#include "gamedata/quest_data.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/person_fixture.h"
#include "world/ownership.h"
#include "world/persons.h"
#include "world/poi_fallback.h"
#include "world/quest_support.h"
#include "world/quests.h"

namespace soulwarden::backend::tests {
namespace {

using nlohmann::json;
namespace pf = personfix;

std::filesystem::path gamedata_dir() {
    if (const char* fromEnv = std::getenv("SOULWARDEN_GAMEDATA_DIR"); fromEnv != nullptr && *fromEnv != '\0') {
        return fromEnv;
    }
    const char* home = std::getenv("HOME");
    return std::filesystem::path(home != nullptr ? home : "") / ".local/share/soulwarden/gamedata";
}

bool have_game_data() {
    const std::filesystem::path dir = gamedata_dir();
    for (const char* file : {"quest-data.json", "poi-data.json", "interaction-data.json", "conversation-data.json"}) {
        if (!std::filesystem::exists(dir / file)) {
            return false;
        }
    }
    return true;
}

const gamedata::QuestTask* task_of(const gamedata::QuestData& quests, const std::string& id) {
    for (const gamedata::QuestTask& task : quests.tasks()) {
        if (gamedata::lower_text(task.id) == gamedata::lower_text(id)) {
            return &task;
        }
    }
    return nullptr;
}

const json* row_of(const json& manifest, const std::string& id) {
    for (const json& row : manifest["objectives"]) {
        if (row.value("id", "") == id) {
            return &row;
        }
    }
    return nullptr;
}

// ----- P12A1 -----

void ghazi(const Options&) {
    if (!have_game_data()) {
        note("P12A1: no game data: the case checks nothing");
        return;
    }
    const std::filesystem::path dir = gamedata_dir();
    pf::PersonShop shop;
    shop.enter();
    check(shop.host.quests.load((dir / "quest-data.json").string()), "P12A1: the quest data of the game loads");
    check(shop.host.interactions.load((dir / "interaction-data.json").string()), "P12A1: the interaction data of the game loads");
    check(shop.host.conversations.load((dir / "conversation-data.json").string()), "P12A1: the conversation data of the game loads");
    world::Entity* a = shop.entity(pf::kCharacterA);
    check(a != nullptr, "P12A1: the character A is in the world");
    if (a == nullptr) {
        return;
    }
    const gamedata::InteractionData& interactions = shop.host.interactions;
    const gamedata::InteractionObject* slot = nullptr;
    std::uint32_t slotIndex = 0;
    bool p4Slot = false;
    for (std::uint32_t at = 0; at < interactions.objects().size(); ++at) {
        const gamedata::InteractionObject& object = interactions.objects()[at];
        if (!object.person) {
            continue;
        }
        const std::string npc = gamedata::lower_text(object.person->npc);
        if (npc == "1625_ghazi_p6" && slot == nullptr) {
            slot = &object;
            slotIndex = at;
        }
        p4Slot = p4Slot || npc == "1625_ghazi_p4";
    }
    check(slot != nullptr && !p4Slot, "P12A1: the data has the slot of 1625_Ghazi_p6 and no slot of 1625_Ghazi_p4");
    if (slot == nullptr) {
        return;
    }
    check(std::abs(slot->position.x - 6453.062F) < 0.01F && std::abs(slot->position.y - 8312.532F) < 0.01F,
          "P12A1: the slot of p6 is at the cave of Brimstone Sands (6453.06, 8312.53)");
    world::Persons& persons = shop.persons();
    world::Ownership& ownership = shop.host.world.ownership();
    const gamedata::PersonBinding& binding = *slot->person;

    check(!persons.present(*a, binding), "P12A1: with neither flag the slot is not there");

    check(ownership.unlock_achievement(*a, "SwapActive_1625_Ghazi_p4_On", 4549), "P12A1: the flag of p4 is set");
    check(persons.present(*a, binding), "P12A1: with the flag of p4 the slot of p6 is there");
    check(persons.speaks_as_p4(*a, binding), "P12A1: with the flag of p4 the slot speaks as p4");
    const world::PersonSelection p4 = persons.select(*a, binding);
    check(p4.npc != nullptr && p4.npc->id == "1625_Ghazi_p4", "P12A1: the selection of the slot is the NPC row of p4");

    // The conversation of the slot, as Persons::started makes it.
    a->position = slot->bounds[0].position;
    a->positionEstimated = false;
    const auto converse = [&]() {
        world::PersonConversation conversation;
        conversation.object = slotIndex;
        conversation.bound = 0;
        const world::PersonSelection selection = persons.select(*a, binding);
        const bool asP4 = persons.speaks_as_p4(*a, binding);
        conversation.npc = asP4 ? std::string("1625_Ghazi_p4") : binding.npc;
        conversation.state = selection.state;
        conversation.open = true;
        a->conversation = conversation;
    };
    const gamedata::QuestData& quests = shop.host.quests;
    const gamedata::QuestObjective* past = quests.objective("1625_0202_pastprologue");
    const gamedata::QuestObjective* seed = quests.objective("1624_0301_wateringtheseed");
    check(past != nullptr && seed != nullptr, "P12A1: the two quests of p4 are in the quest data");
    if (past == nullptr || seed == nullptr) {
        return;
    }
    check(ownership.unlock_achievement(*a, "16_BSMSQ_05", quests.achievement_index("16_bsmsq_05").value_or(0)), "P12A1: 16_BSMSQ_05 is set");
    converse();
    check(a->conversation->npc == "1625_Ghazi_p4", "P12A1: the conversation is with 1625_Ghazi_p4");
    const world::QuestRequest offerPast = persons.accept(*a, past->crc);
    note("P12A1 offer 1625_0202_pastprologue: " + std::to_string(static_cast<int>(offerPast.result)) + " " + offerPast.detail);
    check(offerPast.result == world::QuestRequestResult::accepted, "P12A1: the slot offers 1625_0202_pastprologue as p4");

    check(ownership.unlock_achievement(*a, "16_BSMSQ_06", quests.achievement_index("16_bsmsq_06").value_or(0)), "P12A1: 16_BSMSQ_06 is set");
    converse();
    const world::QuestRequest offerSeed = persons.accept(*a, seed->crc);
    note("P12A1 offer 1624_0301_wateringtheseed: " + std::to_string(static_cast<int>(offerSeed.result)) + " " + offerSeed.detail);
    check(offerSeed.result == world::QuestRequestResult::accepted, "P12A1: the slot offers 1624_0301_wateringtheseed as p4");

    converse();
    const world::QuestRequest handIn = persons.hand_in(*a, past->crc);
    note("P12A1 hand-in 1625_0202_pastprologue: " + std::to_string(static_cast<int>(handIn.result)) + " " + handIn.detail);
    check(handIn.result != world::QuestRequestResult::wrongPerson && handIn.result != world::QuestRequestResult::notPresent
              && handIn.result != world::QuestRequestResult::noConversation && handIn.result != world::QuestRequestResult::tooFar,
          "P12A1: the hand-in of 1625_0202_pastprologue at the slot is a hand-in to 1625_Ghazi_p4 (not the wrong person)");

    // The flag of p6: the slot is p6 again.
    check(ownership.lock_achievement(*a, "SwapActive_1625_Ghazi_p4_On"), "P12A1: the flag of p4 is removed");
    check(ownership.unlock_achievement(*a, "SwapActive_1625_Ghazi_p6_On", 4551), "P12A1: the flag of p6 is set");
    check(persons.present(*a, binding) && !persons.speaks_as_p4(*a, binding), "P12A1: with the flag of p6 the slot is there as p6");
    const world::PersonSelection p6 = persons.select(*a, binding);
    check(p6.npc != nullptr && gamedata::lower_text(p6.npc->id) == "1625_ghazi_p6", "P12A1: the selection of the slot is the NPC row of p6");
    converse();
    const world::QuestRequest wrong = persons.hand_in(*a, past->crc);
    check(wrong.result == world::QuestRequestResult::wrongPerson, "P12A1: as p6 the slot is not the hand-in person of 1625_0202_pastprologue");

    world::QuestSupport support(shop.host.world);
    const json manifest = support.manifest({});
    for (const char* id : {"1625_0202_pastprologue", "1624_0301_wateringtheseed"}) {
        const json* row = row_of(manifest, id);
        bool slotBlocked = row == nullptr;
        if (row != nullptr) {
            for (const json& grant : row->at("grants")) {
                slotBlocked = slotBlocked || grant.dump().find("no person slot") != std::string::npos;
            }
            for (const json& reason : row->at("blocked")) {
                slotBlocked = slotBlocked || reason.get<std::string>().find("Ghazi_p4") != std::string::npos;
            }
        }
        note(std::string("P12A1 grants ") + id + ": " + (row != nullptr ? row->at("grants").dump().substr(0, 400) : "missing"));
        check(!slotBlocked, std::string("P12A1: the support manifest finds a person slot for the offer of ") + id + " (1625_Ghazi_p4)");
    }
}

// ----- P12B1 and P12B2 -----

struct Loaded {
    gamedata::QuestData quests;
    gamedata::PoiData pois;
    bool ok{false};
};

Loaded load_places() {
    Loaded loaded;
    const std::filesystem::path dir = gamedata_dir();
    loaded.ok = loaded.quests.load((dir / "quest-data.json").string()) && loaded.pois.load((dir / "poi-data.json").string());
    return loaded;
}

void fallback(const Options&) {
    if (!have_game_data()) {
        note("P12B1: no game data: the case checks nothing");
        return;
    }
    Loaded data = load_places();
    check(data.ok, "P12B1: the quest data and the POI data load");
    if (!data.ok) {
        return;
    }
    check(std::abs(world::kCePoiFallbackRadius - 55.0F) < 0.001F, "P12B1: the CE fallback radius is 55 m");

    // A go-to task with its own pin: 12A_MSQ_13_StormBeach (shipwreck_30222, dropped).
    const gamedata::QuestTask* beach = task_of(data.quests, "12A_MSQ_13_StormBeach_GoToBeach");
    check(beach != nullptr && !data.pois.knows(beach->poiTags), "P12B1: shipwreck_30222 has no authentic shape");
    if (beach != nullptr) {
        const auto center = world::ce_poi_fallback(data.quests, &data.pois, *beach);
        check(center && center->source == world::CePoiFallbackSource::ownPin && std::abs(center->x - 7565.910F) < 0.01F
                  && std::abs(center->y - 4236.713F) < 0.01F,
              "P12B1: the go-to task of StormBeach falls back to its own pin (7565.91, 4236.71)");
        if (center) {
            check(world::ce_poi_fallback_inside(data.quests, &data.pois, *beach, center->x + 54.0F, center->y),
                  "P12B1: 54 m from the pin is inside the fallback");
            check(!world::ce_poi_fallback_inside(data.quests, &data.pois, *beach, center->x + 56.0F, center->y),
                  "P12B1: 56 m from the pin is outside the fallback");
        }
    }

    // A location-rule task of an unshaped POITag: 09A_M4_Investigate_Blood (abandoned_village_40044, absent).
    const gamedata::QuestTask* blood = task_of(data.quests, "09A_M4_Investigate_Blood");
    check(blood != nullptr && blood->enforceLocation && !data.pois.knows(blood->poiTags),
          "P12B1: 09A_M4_Investigate_Blood has the location rule of an unshaped tag");
    if (blood != nullptr) {
        const auto center = world::ce_poi_fallback(data.quests, &data.pois, *blood);
        check(center.has_value(), "P12B1: the location rule of 09A_M4 has a CE fallback center");
        if (center) {
            check(world::ce_poi_fallback_inside(data.quests, &data.pois, *blood, center->x, center->y + 50.0F),
                  "P12B1: 50 m from the center the location rule passes");
            check(!world::ce_poi_fallback_inside(data.quests, &data.pois, *blood, center->x, center->y + 60.0F),
                  "P12B1: 60 m from the center the location rule fails");
        }
    }

    // A sibling pin: 99G_MSQ_SM_AssaultStronghold (myrkgardwest, absent, no pin of its own).
    const gamedata::QuestTask* fort = task_of(data.quests, "99G_MSQ_SM_AssaultStronghold_GoToFort");
    if (fort != nullptr) {
        const auto center = world::ce_poi_fallback(data.quests, &data.pois, *fort);
        check(center && center->source == world::CePoiFallbackSource::siblingPin && std::abs(center->x - 9329.345703F) < 0.01F
                  && std::abs(center->y - 9285.861328F) < 0.01F,
              "P12B1: the go-to task of AssaultStronghold falls back to the sibling flag pin (9329.35, 9285.86)");
    } else {
        check(false, "P12B1: the go-to task of AssaultStronghold is in the quest data");
    }

    // A verified fit point: ancient_bridge_40126 (dropped, no pin).
    const gamedata::QuestTask* bridge = task_of(data.quests, "99A_MSQ_14b_02_01a_01_GoToPOI_AncientBridge");
    if (bridge != nullptr) {
        const auto center = world::ce_poi_fallback(data.quests, &data.pois, *bridge);
        check(center && center->source == world::CePoiFallbackSource::fitPoint && std::abs(center->x - 9730.0F) < 0.01F
                  && std::abs(center->y - 3734.0F) < 0.01F,
              "P12B1: ancient_bridge_40126 falls back to its capital fit point (9730.0, 3734.0)");
    } else {
        check(false, "P12B1: the go-to task of ancient_bridge_40126 is in the quest data");
    }

    // Authentic shapes take precedence: a task of a shaped tag gets no fallback (lowermine, placed in Phase 11B).
    std::size_t shaped = 0;
    for (const gamedata::QuestTask& task : data.quests.tasks()) {
        if (!task.poiTags.empty() && data.pois.knows(task.poiTags)) {
            ++shaped;
            if (world::ce_poi_fallback(data.quests, &data.pois, task)) {
                check(false, "P12B1: a task of a shaped tag gets a fallback: " + task.id);
                break;
            }
        }
    }
    check(shaped > 0 && data.pois.knows({"lowermine"}), "P12B1: tasks of authentic shapes (" + std::to_string(shaped) + ") get no fallback");

    // An unshaped tag with no pin, no sibling pin, and no fit point stays without a fallback (tomb_40291).
    if (const gamedata::QuestTask* tomb = task_of(data.quests, "99A_MSQ_01B_02A_TaskKill_Ancients"); tomb != nullptr) {
        const auto center = world::ce_poi_fallback(data.quests, &data.pois, *tomb);
        note(std::string("P12B1 tomb_40291 fallback: ") + (center ? std::to_string(center->x) + " " + std::to_string(center->y) : "none"));
    }
}

void blank_tags(const Options&) {
    if (!have_game_data()) {
        note("P12B2: no game data: the case checks nothing");
        return;
    }
    Loaded data = load_places();
    check(data.ok, "P12B2: the quest data and the POI data load");
    if (!data.ok) {
        return;
    }
    struct Expect {
        const char* task;
        float x;
        float y;
    };
    for (const Expect& expect : {Expect{"99C_MSQ_03_AncientBridge_GoToPOI", 11371.43F, 5556.44F},
                                 Expect{"99E_MSQ_10_d_04_01_GoToPOI_10b", 8773.330F, 6580.665F}}) {
        const gamedata::QuestTask* task = task_of(data.quests, expect.task);
        check(task != nullptr && task->poiTags.empty(), std::string("P12B2: ") + expect.task + " has a blank POITag");
        if (task == nullptr) {
            continue;
        }
        const auto center = world::ce_poi_fallback(data.quests, &data.pois, *task);
        note(std::string("P12B2 center ") + expect.task + ": " + (center ? std::to_string(center->x) + " " + std::to_string(center->y) : "none"));
        check(center && std::abs(center->x - expect.x) < 0.01F && std::abs(center->y - expect.y) < 0.01F,
              std::string("P12B2: ") + expect.task + " falls back to the pin of the adjacent task");
        if (center) {
            check(world::ce_poi_fallback_inside(data.quests, &data.pois, *task, center->x + 30.0F, center->y - 30.0F),
                  std::string("P12B2: ") + expect.task + " arrives inside 55 m");
            check(!world::ce_poi_fallback_inside(data.quests, &data.pois, *task, center->x + 56.0F, center->y),
                  std::string("P12B2: ") + expect.task + " does not arrive 56 m away");
        }
    }
    // Another blank go-to task gets no fallback.
    std::size_t others = 0;
    for (const gamedata::QuestTask& task : data.quests.tasks()) {
        const std::string id = gamedata::lower_text(task.id);
        if (task.poiTags.empty() && (task.type == 6 || task.type == 7) && id != "99c_msq_03_ancientbridge_gotopoi"
            && id != "99e_msq_10_d_04_01_gotopoi_10b" && world::ce_poi_fallback(data.quests, &data.pois, task)) {
            ++others;
        }
    }
    check(others == 0, "P12B2: no other blank POITag go-to task gets a fallback");

    pf::PersonShop shop;
    shop.enter();
    const std::filesystem::path dir = gamedata_dir();
    check(shop.host.quests.load((dir / "quest-data.json").string()) && shop.host.pois.load((dir / "poi-data.json").string())
              && shop.host.interactions.load((dir / "interaction-data.json").string())
              && shop.host.conversations.load((dir / "conversation-data.json").string()),
          "P12B2: the game data loads into the host");
    world::QuestSupport support(shop.host.world);
    const json manifest = support.manifest({});
    for (const char* id : {"99C_MSQ_03_AncientBridge", "99E_MSQ_10_ToCaerDun", "12A_MSQ_13_StormBeach", "09A_M4_ReachSettlement",
                           "99G_MSQ_SM_AssaultStronghold", "99A_MSQ_14_HeartgemGroup"}) {
        const json* row = row_of(manifest, id);
        note(std::string("P12B2 ") + id + ": " + (row != nullptr ? row->at("blocked").dump().substr(0, 300) : "missing"));
    }
    for (const char* id : {"99C_MSQ_03_AncientBridge", "99E_MSQ_10_ToCaerDun"}) {
        const json* row = row_of(manifest, id);
        bool blankBlocked = row == nullptr;
        if (row != nullptr) {
            for (const json& reason : row->at("blocked")) {
                blankBlocked = blankBlocked || reason.get<std::string>().find("no POITag") != std::string::npos;
            }
        }
        check(!blankBlocked, std::string("P12B2: the blank POITag task of ") + id + " is no longer blocked");
    }
}

} // namespace

std::vector<Case> phase12_cases() {
    return {
        {"P12A1", "The slot of Ghazi p6 stands in for Ghazi p4: visibility, offers, and hand-in", ghazi},
        {"P12B1", "The CE POI fallback of unshaped POI tags (55 m around a real pin or fit point)", fallback},
        {"P12B2", "Stage B3: the blank POITag go-to tasks of AncientBridge and ToCaerDun", blank_tags},
    };
}

} // namespace soulwarden::backend::tests

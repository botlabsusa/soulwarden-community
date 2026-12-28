// Phase 13C tests: end-to-end quest chains (accept, objective, completion, hand-in).
//
//   P13C1  The fishing questline: C91_FQ_05_GildedTombs is granted, 14 catches leave it not ready, the 15th catch makes it ready (the
//          catch task and the hidden unlock after it), and the hand-in completes it (the completion achievement C91_FishQ_05).
//          16_Side_11_FeedIfrit: another fish does not count, the named fish makes it ready, and the hand-in pays GlyphStone_Food x5.
//   P13C2  The Ghazi p4 chain: the slot of p6 speaks as p4 and offers 1625_0202_pastprologue; the scroll interaction completes its tasks;
//          the hand-in to p4 at the slot completes it (16_BSMSQ_06, HoningStoneT5 x5); then the slot offers 1624_0301_wateringtheseed.
//   P13C3  The CE POI fallback in play: 12A_MSQ_13_StormBeach is granted; 60 m from its real pin (7565.91, 4236.71) the go-to task of the
//          unshaped shipwreck_30222 stays active; 40 m from the pin it completes, and the quest goes on to its next tasks.

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <initializer_list>
#include <string>

#include "gamedata/fishing_data.h"
#include "gamedata/quest_data.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/person_fixture.h"
#include "support/quest_fixture.h"
#include "world/ownership.h"
#include "world/persons.h"
#include "world/quests.h"

namespace soulwarden::backend::tests {
namespace {

namespace pf = personfix;

constexpr const char* kA = pf::kCharacterA;

std::filesystem::path gamedata_dir() {
    if (const char* fromEnv = std::getenv("SOULWARDEN_GAMEDATA_DIR"); fromEnv != nullptr && *fromEnv != '\0') {
        return fromEnv;
    }
    const char* home = std::getenv("HOME");
    return std::filesystem::path(home != nullptr ? home : "") / ".local/share/soulwarden/gamedata";
}

bool have_files(std::initializer_list<const char*> files) {
    const std::filesystem::path dir = gamedata_dir();
    for (const char* file : files) {
        if (!std::filesystem::exists(dir / file)) {
            return false;
        }
    }
    return true;
}

const world::QuestInstance* quest_of(pf::PersonShop& shop, const char* objective) {
    return questfix::quest_of(*shop.entity(kA), objective);
}

std::uint8_t state_of(pf::PersonShop& shop, const char* objective, std::size_t index) {
    const world::QuestInstance* quest = quest_of(shop, objective);
    return quest != nullptr && index < quest->tasks.size() ? quest->tasks[index].state : 255;
}

bool done(std::uint8_t state) {
    return state == world::quest_state::kComplete || state == world::quest_state::kCompleteActive;
}

bool ready(pf::PersonShop& shop, const char* objective) {
    const world::QuestInstance* quest = quest_of(shop, objective);
    return quest != nullptr && shop.host.world.quests().ready(*quest);
}

std::string states(pf::PersonShop& shop, const char* objective) {
    const world::QuestInstance* quest = quest_of(shop, objective);
    return quest != nullptr ? questfix::states_text(*quest) : "none";
}

bool has_item(const world::HandInResult& paid, const std::string& item) {
    for (const std::string& line : paid.items) {
        if (line.rfind(item, 0) == 0) {
            return true;
        }
    }
    return false;
}

std::string items_text(const world::HandInResult& paid) {
    std::string text;
    for (const std::string& line : paid.items) {
        text += line + " ";
    }
    for (const std::string& line : paid.achievements) {
        text += "[" + line + "] ";
    }
    return text;
}

/** A travel to a place, then the report of the client there (the accepted position), and some ticks. */
void move(pf::PersonShop& shop, const state::WorldPosition& place) {
    (void)shop.host.world.travel(kA, place, world::TravelScreen::off);
    shop.placeA = place;
    shop.walk(kA, place);
}

// ----- P13C1 -----

void fishing_chain(const Options&) {
    if (!have_files({"quest-data.json", "fishing-data.json", "item-catalog.json", "loot-tables.json", "progression-tables.json",
                     "poi-data.json", "crafting-data.json"})) {
        note("P13C1: no game data: the case checks nothing");
        return;
    }
    const std::filesystem::path dir = gamedata_dir();
    pf::PersonShop shop;
    const bool loaded = shop.host.quests.load((dir / "quest-data.json").string())
                        && shop.host.catalog.load((dir / "item-catalog.json").string())
                        && shop.host.loot.load((dir / "loot-tables.json").string())
                        && shop.host.progression.load((dir / "progression-tables.json").string())
                        && shop.host.pois.load((dir / "poi-data.json").string())
                        && shop.host.crafting.load(dir.string());
    gamedata::FishingData fishing;
    const bool fish = fishing.load((dir / "fishing-data.json").string());
    check(loaded && fish, "P13C1: the quest, item, loot, progression, POI, and fishing data of the game load");
    shop.enter();
    world::Entity* a = shop.entity(kA);
    if (!loaded || !fish || a == nullptr) {
        return;
    }
    world::Quests& quests = shop.host.world.quests();
    const auto act = [&](const char* action, const std::string& id = {}, float lbs = 0.0F, float inches = 0.0F) {
        quests.fishing_action(*shop.entity(kA), action, id, lbs, inches);
    };

    // C91_FQ_05_GildedTombs: catch any fish, 15.
    check(quests.grant(*a, "C91_FQ_05_GildedTombs", "command", 16).ok(), "P13C1: C91_FQ_05_GildedTombs is accepted");
    check(quest_of(shop, "C91_FQ_05_GildedTombs") != nullptr && state_of(shop, "C91_FQ_05_GildedTombs", 0) == world::quest_state::kActive,
          "P13C1: the catch-any task of C91_FQ_05 is active after the accept");
    for (int i = 0; i < 14; ++i) {
        act("catch", "FishingBassSmallT1", 0.5F, 6.0F);
    }
    check(!ready(shop, "C91_FQ_05_GildedTombs"), "P13C1: after 14 catches C91_FQ_05 is not ready for its hand-in");
    if (const world::QuestInstance* early = quest_of(shop, "C91_FQ_05_GildedTombs"); early != nullptr) {
        const world::HandInResult refused = quests.hand_in(*a, early->instance);
        check(refused.error != world::QuestError::none && quest_of(shop, "C91_FQ_05_GildedTombs") != nullptr,
              "P13C1: a hand-in of C91_FQ_05 before its 15 catches is refused");
    }
    act("catch", "FishingSnailSmallT2", 0.5F, 4.0F);
    note("P13C1 C91_FQ_05 after 15 catches: " + states(shop, "C91_FQ_05_GildedTombs"));
    check(done(state_of(shop, "C91_FQ_05_GildedTombs", 0)) && ready(shop, "C91_FQ_05_GildedTombs"),
          "P13C1: the 15th catch completes the objective of C91_FQ_05 (ready for its hand-in)");
    if (const world::QuestInstance* doneQuest = quest_of(shop, "C91_FQ_05_GildedTombs"); doneQuest != nullptr) {
        const world::HandInResult paid = quests.hand_in(*a, doneQuest->instance);
        note("P13C1 C91_FQ_05 hand-in: error " + std::to_string(static_cast<int>(paid.error)) + " " + paid.detail + " xp "
             + std::to_string(paid.experience) + " " + items_text(paid));
        check(paid.error == world::QuestError::none && quest_of(shop, "C91_FQ_05_GildedTombs") == nullptr,
              "P13C1: the hand-in of C91_FQ_05 completes it and removes it from the active quests");
        check(quests.objective_completed(*shop.entity(kA), "C91_FQ_05_GildedTombs"),
              "P13C1: the character has the completion of C91_FQ_05_GildedTombs (C91_FishQ_05)");
    }

    // 16_Side_11_FeedIfrit: a named fish.
    a = shop.entity(kA);
    check(quests.grant(*a, "16_Side_11_FeedIfrit", "command", 16).ok(), "P13C1: 16_Side_11_FeedIfrit is accepted");
    act("catch", "FishingBassSmallT1", 0.5F, 6.0F);
    check(!ready(shop, "16_Side_11_FeedIfrit"), "P13C1: another fish does not make 16_Side_11_FeedIfrit ready");
    act("catch", "16_Side_11_TastyFish", 45.0F, 50.0F);
    note("P13C1 FeedIfrit after the named catch: " + states(shop, "16_Side_11_FeedIfrit"));
    check(ready(shop, "16_Side_11_FeedIfrit"), "P13C1: a catch of 16_Side_11_TastyFish completes the objective of 16_Side_11_FeedIfrit");
    if (const world::QuestInstance* doneQuest = quest_of(shop, "16_Side_11_FeedIfrit"); doneQuest != nullptr) {
        const world::HandInResult paid = quests.hand_in(*a, doneQuest->instance);
        note("P13C1 FeedIfrit hand-in: error " + std::to_string(static_cast<int>(paid.error)) + " " + paid.detail + " xp "
             + std::to_string(paid.experience) + " " + items_text(paid));
        check(paid.error == world::QuestError::none && quest_of(shop, "16_Side_11_FeedIfrit") == nullptr,
              "P13C1: the hand-in of 16_Side_11_FeedIfrit completes it");
        check(has_item(paid, "GlyphStone_Food"), "P13C1: the hand-in of 16_Side_11_FeedIfrit pays its reward GlyphStone_Food");
        check(quests.objective_completed(*shop.entity(kA), "16_Side_11_FeedIfrit"),
              "P13C1: the character has the completion of 16_Side_11_FeedIfrit (16_Side_11)");
    }
}

// ----- P13C2 -----

void ghazi_chain(const Options&) {
    if (!have_files({"quest-data.json", "interaction-data.json", "conversation-data.json", "item-catalog.json", "loot-tables.json",
                     "progression-tables.json", "poi-data.json"})) {
        note("P13C2: no game data: the case checks nothing");
        return;
    }
    const std::filesystem::path dir = gamedata_dir();
    pf::PersonShop shop;
    shop.enter();
    check(shop.host.quests.load((dir / "quest-data.json").string())
              && shop.host.interactions.load((dir / "interaction-data.json").string())
              && shop.host.conversations.load((dir / "conversation-data.json").string())
              && shop.host.catalog.load((dir / "item-catalog.json").string())
              && shop.host.loot.load((dir / "loot-tables.json").string())
              && shop.host.progression.load((dir / "progression-tables.json").string())
              && shop.host.pois.load((dir / "poi-data.json").string())
              && shop.host.crafting.load(dir.string()),
          "P13C2: the quest, interaction, conversation, item, loot, progression, and POI data of the game load");
    world::Entity* a = shop.entity(kA);
    if (a == nullptr) {
        return;
    }
    const gamedata::InteractionData& interactions = shop.host.interactions;
    const gamedata::InteractionObject* slot = nullptr;
    std::uint32_t slotIndex = 0;
    for (std::uint32_t at = 0; at < interactions.objects().size(); ++at) {
        const gamedata::InteractionObject& object = interactions.objects()[at];
        if (object.person && gamedata::lower_text(object.person->npc) == "1625_ghazi_p6") {
            slot = &object;
            slotIndex = at;
            break;
        }
    }
    check(slot != nullptr, "P13C2: the data has the slot of 1625_Ghazi_p6");
    if (slot == nullptr) {
        return;
    }
    world::Persons& persons = shop.persons();
    world::Ownership& ownership = shop.host.world.ownership();
    world::Quests& quests = shop.host.world.quests();
    const gamedata::PersonBinding& binding = *slot->person;
    const gamedata::QuestData& data = shop.host.quests;
    const gamedata::QuestObjective* past = data.objective("1625_0202_pastprologue");
    const gamedata::QuestObjective* seed = data.objective("1624_0301_wateringtheseed");
    check(past != nullptr && seed != nullptr, "P13C2: the two quests of p4 are in the quest data");
    if (past == nullptr || seed == nullptr) {
        return;
    }

    check(ownership.unlock_achievement(*a, "SwapActive_1625_Ghazi_p4_On", 4549), "P13C2: the flag of p4 is set");
    check(ownership.unlock_achievement(*a, "16_BSMSQ_05", data.achievement_index("16_bsmsq_05").value_or(0)), "P13C2: 16_BSMSQ_05 is set");
    check(persons.present(*a, binding) && persons.speaks_as_p4(*a, binding), "P13C2: the slot of p6 is there and speaks as p4");
    const auto converse = [&]() {
        a->position = slot->bounds[0].position;
        a->positionEstimated = false;
        world::PersonConversation conversation;
        conversation.object = slotIndex;
        conversation.bound = 0;
        const world::PersonSelection selection = persons.select(*a, binding);
        conversation.npc = persons.speaks_as_p4(*a, binding) ? std::string("1625_Ghazi_p4") : binding.npc;
        conversation.state = selection.state;
        conversation.open = true;
        a->conversation = conversation;
    };

    // Accept from p4.
    converse();
    const world::QuestRequest offer = persons.accept(*a, past->crc);
    note("P13C2 accept 1625_0202_pastprologue: " + std::to_string(static_cast<int>(offer.result)) + " " + offer.detail);
    check(offer.result == world::QuestRequestResult::accepted && quest_of(shop, "1625_0202_pastprologue") != nullptr,
          "P13C2: p4 at the slot of p6 offers 1625_0202_pastprologue, and the character accepts it");
    note("P13C2 after accept: " + states(shop, "1625_0202_pastprologue"));
    check(state_of(shop, "1625_0202_pastprologue", 2) == world::quest_state::kActive,
          "P13C2: the scroll interaction task of 1625_0202_pastprologue is active");

    // A hand-in before the scroll is refused.
    converse();
    const world::QuestRequest early = persons.hand_in(*a, past->crc);
    check(early.result != world::QuestRequestResult::accepted && quest_of(shop, "1625_0202_pastprologue") != nullptr,
          "P13C2: a hand-in of 1625_0202_pastprologue before the scroll is refused");

    // The objective: the interaction with the scroll of Imhotep.
    world::QuestEvent scroll;
    scroll.kind = world::QuestEventKind::interact;
    scroll.keys = {"IO_1625_0202_ImhotepScroll"};
    (void)quests.event(*a, scroll);
    note("P13C2 after the scroll: " + states(shop, "1625_0202_pastprologue"));
    check(done(state_of(shop, "1625_0202_pastprologue", 2)) && ready(shop, "1625_0202_pastprologue"),
          "P13C2: the scroll interaction completes the objective of 1625_0202_pastprologue (ready for its hand-in)");

    // Hand-in to p4.
    converse();
    check(a->conversation->npc == "1625_Ghazi_p4", "P13C2: the hand-in conversation is with 1625_Ghazi_p4");
    const world::QuestRequest handIn = persons.hand_in(*a, past->crc);
    note("P13C2 hand-in 1625_0202_pastprologue: " + std::to_string(static_cast<int>(handIn.result)) + " " + handIn.detail);
    check(handIn.result == world::QuestRequestResult::accepted && quest_of(shop, "1625_0202_pastprologue") == nullptr,
          "P13C2: the hand-in of 1625_0202_pastprologue to p4 at the slot completes it");
    check(quests.objective_completed(*a, "1625_0202_pastprologue"), "P13C2: the character has the completion of 1625_0202_pastprologue (16_BSMSQ_06)");

    // The next quest of the chain.
    converse();
    const world::QuestRequest next = persons.accept(*a, seed->crc);
    note("P13C2 accept 1624_0301_wateringtheseed: " + std::to_string(static_cast<int>(next.result)) + " " + next.detail);
    check(next.result == world::QuestRequestResult::accepted && quest_of(shop, "1624_0301_wateringtheseed") != nullptr,
          "P13C2: after the hand-in, p4 at the slot offers 1624_0301_wateringtheseed, and the character accepts it");
}

// ----- P13C3 -----

void poi_fallback_chain(const Options&) {
    if (!have_files({"quest-data.json", "poi-data.json"})) {
        note("P13C3: no game data: the case checks nothing");
        return;
    }
    const std::filesystem::path dir = gamedata_dir();
    pf::PersonShop shop;
    const bool loaded = shop.host.quests.load((dir / "quest-data.json").string()) && shop.host.pois.load((dir / "poi-data.json").string());
    check(loaded, "P13C3: the quest data and the POI data of the game load");
    shop.enter();
    world::Entity* a = shop.entity(kA);
    if (!loaded || a == nullptr) {
        return;
    }
    world::Quests& quests = shop.host.world.quests();
    check(quests.grant(*a, "12A_MSQ_13_StormBeach", "command", 0).ok(), "P13C3: 12A_MSQ_13_StormBeach is accepted");
    note("P13C3 after accept: " + states(shop, "12A_MSQ_13_StormBeach"));
    check(state_of(shop, "12A_MSQ_13_StormBeach", 0) == world::quest_state::kActive,
          "P13C3: the go-to task of the unshaped shipwreck_30222 is active after the accept");

    constexpr float kPinX = 7565.910F;
    constexpr float kPinY = 4236.713F;
    move(shop, {kPinX + 60.0F, kPinY, a->position.z});
    note("P13C3 60 m from the pin: " + states(shop, "12A_MSQ_13_StormBeach") + " estimated "
         + std::to_string(shop.entity(kA)->positionEstimated));
    check(state_of(shop, "12A_MSQ_13_StormBeach", 0) == world::quest_state::kActive,
          "P13C3: 60 m from the real pin the go-to task stays active");

    move(shop, {kPinX + 40.0F, kPinY, shop.entity(kA)->position.z});
    note("P13C3 40 m from the pin: " + states(shop, "12A_MSQ_13_StormBeach"));
    check(done(state_of(shop, "12A_MSQ_13_StormBeach", 0)),
          "P13C3: 40 m from the real pin (inside the 55 m CE fallback) the go-to task completes");
    check(quest_of(shop, "12A_MSQ_13_StormBeach") != nullptr && !ready(shop, "12A_MSQ_13_StormBeach"),
          "P13C3: the quest goes on to its later tasks (not ready for its hand-in yet)");
}

} // namespace

std::vector<Case> phase13c_cases() {
    return {
        {"P13C1", "The fishing questline chain: accept, catches, completion, and hand-in with its reward", fishing_chain},
        {"P13C2", "The Ghazi p4 chain: offer at the slot of p6, the scroll, hand-in to p4, and the next offer", ghazi_chain},
        {"P13C3", "The CE POI fallback chain: StormBeach accepted, and its go-to task completes near the real pin", poi_fallback_chain},
    };
}

} // namespace soulwarden::backend::tests

// Phase 20D-2: quest blocker stand-ins (drop-only aliases and the auto-start of 9 quests with no start).
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#include "gamedata/loot_tables.h"
#include "gamedata/quest_data.h"
#include "support/cases.h"
#include "support/check.h"
#include "world/quests.h"

namespace soulwarden::backend::tests {
namespace {

std::filesystem::path p20d2_game_data_dir() {
    const char* home = std::getenv("HOME");
    return std::filesystem::path(home != nullptr ? home : ".") / ".local/share/soulwarden/gamedata";
}

bool p20d2_has(const std::vector<std::string>& categories, const std::string& target) {
    return std::find(categories.begin(), categories.end(), target) != categories.end();
}

void p20d2_drop_aliases(const Options&) {
    gamedata::LootTables loot;
    check(loot.load((p20d2_game_data_dir() / "loot-tables.json").string()), "P20D2A: loot-tables loads");
    struct Row {
        const char* vitals;
        const char* category;
        const char* source;
    };
    const Row rows[] = {
        {"FL_Rat_HercyneRat_09FL10", "FL_Rat_HercyneRat_09FL10", "fl_hercyne_reindeer_09fl10"},
        {"FL_Rat_HercyneRat_09FL10", "FL_Rat_HercyneRat_09FL10", "fl_hercyne_boar_09fl10"},
        {"FL_Rat_HercyneRat_09FL10", "FL_Rat_HercyneRat_09FL10", "fl_hercyne_corvid_09fl10"},
        {"Undead_Hunter_27", "Undead_Hunter_02BW03", "undead_hunter_named_01"},
        {"Dune_Phantom_Tank_61", "Dune_Phantom_Tank_16BS04a", "dune_phantom_tank_named_00"},
        {"Elk_Strange_40", "Elk_Stag_Strange_03GC04", "elk_strange_03gc04"},
    };
    for (const Row& row : rows) {
        const gamedata::LootVitals* vitals = loot.vitals_of(row.vitals);
        const auto drops = loot.kill_categories(vitals, row.vitals, row.category, false);
        const auto kills = loot.kill_categories(vitals, row.vitals, row.category, true);
        check(p20d2_has(drops, row.source), std::string("P20D2A: the drops of ") + row.vitals + " give the quest drop of " + row.source);
        // Phase 14E already credits kills of Undead_Hunter_27 as undead_hunter_named_01 (kKillAliases); the other aliases are drop-only.
        if (std::string(row.vitals) != "Undead_Hunter_27") {
            check(!p20d2_has(kills, row.source), std::string("P20D2A: the kills of ") + row.vitals + " do not count as " + row.source);
        }
    }
    // The MSQ drop of 09A_M5 (fl_hercyne_corvid_09fl02b) got no alias in 20D-2; the approved substitute of Phase 20E-2 adds it.
    const auto ratDrops = loot.kill_categories(loot.vitals_of("FL_Rat_HercyneRat_09FL02b"), "FL_Rat_HercyneRat_09FL02b",
                                              "FL_Rat_HercyneRat_09FL02b", false);
    check(p20d2_has(ratDrops, "fl_hercyne_corvid_09fl02b"), "P20D2A: the approved substitute gives the MSQ drop of 09A_M5 from the 09FL02b Hercyne rats");
}

void p20d2_auto_start(const Options&) {
    gamedata::QuestData data;
    check(data.load((p20d2_game_data_dir() / "quest-data.json").string()), "P20D2B: quest-data loads");
    const char* ids[] = {"0525_EXP_AncientHearts",   "0699_0101_Barkimedes_v2",     "0699_0103_BarkimedesPup_v2",
                         "06A_S_02_PowerSpheres",    "0726_0102_IsabellaDeLeon",    "0726_0103_IsabellasCorruption",
                         "0726_0105_DeathOfHeretic", "0726_0107_Repeatable_v2",     "09A_S8_FixAncientWiring"};
    for (const char* id : ids) {
        const gamedata::QuestObjective* objective = data.objective(id);
        check(objective != nullptr && world::Quests::pushed(*objective), std::string("P20D2B: ") + id + " starts by the push rule");
    }
    for (const char* id : {"Quest_08015", "Quest_08016", "S_getoffbeach", "01_SoleSurvivor2", "09A_M5_DefendSettlement"}) {
        const gamedata::QuestObjective* objective = data.objective(id);
        check(objective == nullptr || !world::Quests::pushed(*objective), std::string("P20D2B: ") + id + " does not start by the push rule");
    }
}

} // namespace

std::vector<Case> phase20d2_cases() {
    return {
        {"P20D2A", "Phase 20D-2: drop-only stand-in aliases for the quest items with no source", p20d2_drop_aliases},
        {"P20D2B", "Phase 20D-2: the 9 quests with no start start by the push rule", p20d2_auto_start},
    };
}

} // namespace soulwarden::backend::tests

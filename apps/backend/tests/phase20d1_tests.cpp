// Phase 20D-1: the 10 refused main-world quest encounter recipes.
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#include "gamedata/creature_data.h"
#include "gamedata/encounter_data.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/server_host.h"
#include "world/encounters.h"

namespace soulwarden::backend::tests {
namespace {

std::filesystem::path p20d1_game_data_dir() {
    const char* home = std::getenv("HOME");
    return std::filesystem::path(home != nullptr ? home : ".") / ".local/share/soulwarden/gamedata";
}

void p20d1_load(ServerHost& host) {
    const std::filesystem::path dir = p20d1_game_data_dir();
    (void)host.creatures.load((dir / "creatures.json").string());
    (void)host.interactions.load((dir / "interaction-data.json").string());
    (void)host.gathering.load(dir.string());
    (void)host.loot.load((dir / "loot-tables.json").string());
    (void)host.encounters.load((dir / "encounter-data.json").string());
}

const world::EncounterPlacement* p20d1_find(world::Encounters& encounters, std::string_view rootName) {
    for (const world::EncounterPlacement& placement : encounters.loaded_placements()) {
        if (placement.recipe->rootName == rootName) {
            return &placement;
        }
    }
    return nullptr;
}

void p20d1_recipes_taken(const Options&) {
    ServerHost host;
    p20d1_load(host);
    host.steps(2, {});
    const auto& placements = host.world.encounters().loaded_placements();
    std::size_t refused = 0;
    for (const world::EncounterPlacement& placement : placements) {
        if (!placement.refused.empty()) {
            ++refused;
            std::cout << "P20D1 refused " << placement.recipe->rootName << ": " << placement.refused.front() << "\n";
        }
    }
    std::cout << "P20D1 placements=" << placements.size() << " refused=" << refused << "\n";
    const char* roots[] = {"Enc_WorldEvent_09A_S13_GazsalaThiss",
                           "Enc_WorldEvent_09A_S3_WoundedHercyne",
                           "Enc_WorldEvent_NH_Quest_28006_CorruptedTree",
                           "Enc_WorldEvent_Master_Brazier2",
                           "Enc_DW_Gimmick_Settlement_RotatingBookcase",
                           "Enc_WorldEvent_Carmilla_Mindthief",
                           "Enc_Defense_09A_M5_WaveEvent",
                           "Enc_WorldEvent_09A_S16_HercyneBoarNamed",
                           "Enc_WorldEvent_09A_S17_WagonAttack",
                           "Enc_WorldEvent_Bathory_Guardian"};
    for (const char* root : roots) {
        const world::EncounterPlacement* placement = p20d1_find(host.world.encounters(), root);
        check(placement != nullptr, std::string("P20D1: the recipe ") + root + " is loaded");
        if (placement == nullptr) {
            continue;
        }
        std::string causes;
        for (const std::string& cause : placement->refused) {
            causes += " | " + cause;
        }
        check(placement->refused.empty(), std::string("P20D1: the runner takes ") + root + causes);
    }
    check(refused == 0, "P20D1: no main-world quest encounter recipe is refused (" + std::to_string(refused) + ")");
}

void p20d1_stand_in_kinds(const Options&) {
    ServerHost host;
    p20d1_load(host);
    const gamedata::CreatureData& creatures = host.creatures;
    struct Row {
        const char* member;
        const char* vitals;
    };
    const Row rows[] = {
        {"slices/worldevents/firstlight/interact/summongazsala/worldevent_ai_09a_s13_gazsalathiss.dynamicslice",
         "FL_Armored_Dragon_09A_S13_WaveEvent"},
        {"slices/worldevents/firstlight/encounters/worldevent_ai_09a_s3_hercyne_reindeer.dynamicslice", "FL_Hercyne_Reindeer_WaveEvent"},
        {"slices/characters/inquisitor_flamekeeper.dynamicslice", "Inquisitor_Flamekeeper"},
        {"slices/worldevents/dunwood/worldevent_ai_carmilla_upyr_named.dynamicslice", "Upyr_Mindthief_Named_17DW02_10219"},
        {"slices/worldevents/firstlight/encounters/worldevent_ai_09a_m5_hercyne_boar.dynamicslice", "FL_Hercyne_Boar_09FL02_WaveEvent"},
        {"slices/worldevents/firstlight/encounters/worldevent_ai_09a_s16_hercyne_boar_named.dynamicslice", "Hercyne_Boar_WaveEvent"},
        {"slices/worldevents/firstlight/encounters/worldevent_ai_09a_s17_hercyne_reindeer.dynamicslice",
         "FL_Hercyne_Reindeer_09A_S17_WaveEvent"},
        {"slices/worldevents/dunwood/bathory/worldevent_ai_bathory_meatbag_01.dynamicslice", "Upyr_Thrall_Meatbag_Green_70"},
    };
    for (const Row& row : rows) {
        std::string cause;
        const std::optional<std::uint32_t> kind = creatures.member_kind(row.member, &cause);
        check(kind.has_value(), std::string("P20D1: the member ") + row.member + " has a stand-in kind " + cause);
        if (kind) {
            const gamedata::CreatureKind& k = creatures.kinds()[*kind];
            check(k.vitals == row.vitals, std::string("P20D1: the stand-in of ") + row.member + " keeps the vitals row " + row.vitals
                                              + " (got " + k.vitals + ")");
            check(!k.bodies.empty() && creatures.has_level(k.level),
                  std::string("P20D1: the stand-in of ") + row.member + " has a shown body and a level of the level table");
        }
    }
    // A member that the data gives a kind keeps it: the Bathory guardian.
    const std::optional<std::uint32_t> guardian =
        creatures.member_kind("slices/worldevents/dunwood/bathory/worldevent_ai_bathory_guardian_named.dynamicslice");
    check(guardian.has_value() && creatures.kinds()[*guardian].id.rfind("p20d1_", 0) != 0,
          "P20D1: a member with its own kind is not replaced by a stand-in");
}

void p20d1_structure(const Options&) {
    ServerHost host;
    p20d1_load(host);
    const gamedata::EncounterData& data = host.encounters;
    for (const gamedata::EncounterRecipe& recipe : data.recipes()) {
        if (recipe.rootName == "Enc_WorldEvent_Carmilla_Mindthief") {
            std::size_t phases = 0;
            bool kill = false;
            for (const gamedata::EncounterStage& stage : recipe.stages) {
                phases += stage.objective.kind == gamedata::EncounterObjectiveKind::bossPhase ? 1 : 0;
                kill = kill || (stage.name == "Wave_02 - Kill the Enemies"
                                && stage.objective.kind == gamedata::EncounterObjectiveKind::destroyed
                                && stage.objective.requiredCount == 1);
            }
            check(phases == 0 && kill, "P20D1: Carmilla is a single-phase stand-in that ends at her kill");
        }
        if (recipe.rootName == "Enc_Defense_09A_M5_WaveEvent") {
            std::size_t waits = 0;
            std::size_t triggered = 0;
            for (const gamedata::EncounterStage& stage : recipe.stages) {
                if (stage.objective.kind == gamedata::EncounterObjectiveKind::entityState) {
                    ++waits;
                    triggered += stage.objective.triggers.empty() ? 0 : 1;
                }
            }
            check(waits == 2 && triggered == 2, "P20D1: the two gather waits of the 09A_M5 defense end on a trigger at the encounter");
        }
        if (recipe.rootName == "Enc_WorldEvent_Bathory_Guardian" || recipe.rootName == "Enc_DW_Gimmick_Settlement_RotatingBookcase") {
            check(recipe.parent.spawnOnEnable, "P20D1: the parent spawner of " + recipe.rootName + " starts by itself");
        }
    }
    // The MSQ solo trials of Phase 5A stay taken, and an unrelated recipe is unchanged.
    host.steps(2, {});
    for (const char* root : {"Enc_MSQ3_Empress", "enc_quest_varlaam_trial", "Enc_Morgaine"}) {
        const world::EncounterPlacement* placement = p20d1_find(host.world.encounters(), root);
        check(placement != nullptr && placement->refused.empty(), std::string("P20D1: ") + root + " stays taken");
    }
}

} // namespace

std::vector<Case> phase20d1_cases() {
    return {
        {"P20D1A", "Phase 20D-1: the runner takes the 10 refused main-world quest encounter recipes", p20d1_recipes_taken},
        {"P20D1B", "Phase 20D-1: stand-in kinds for the hidden creature members keep the authored vitals rows", p20d1_stand_in_kinds},
        {"P20D1C", "Phase 20D-1: structural stand-ins (Carmilla single phase, M5 waits, parent spawners)", p20d1_structure},
    };
}

} // namespace soulwarden::backend::tests

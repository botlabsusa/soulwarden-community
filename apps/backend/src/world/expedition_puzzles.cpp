#include "world/expedition_puzzles.h"

#include <algorithm>
#include <cmath>

#include "core/logging/log.h"
#include "gamedata/creature_data.h"
#include "gamedata/level_data.h"
#include "world/creatures.h"
#include "world/entity.h"
#include "world/instances.h"
#include "world/inventory.h"
#include "world/levels.h"
#include "world/progress.h"
#include "world/solo_tuning.h"
#include "world/world.h"

// Phase 6A: Garden of Genesis (nw_dungeon_edengrove_00) and The Lazarus Instrumentality (nw_dungeon_reekwater_00).
// The places are the mode objects of the level sets of build 22469132 (interaction-data.json, modeObjects).

namespace soulwarden::backend::world {

namespace {

using P = state::WorldPosition;

constexpr const char* kGenesisLevel = "nw_dungeon_edengrove_00";
constexpr const char* kLazarusLevel = "nw_dungeon_reekwater_00";
constexpr const char* kDynastyMode = "DungeonEbonscale00";
constexpr const char* kBarnaclesLevel = "nw_dungeon_cutlasskeys_00";
constexpr const char* kEmpyreanForgeLevel = "nw_dungeon_greatcleave_01";
constexpr const char* kTempestLevel = "nw_dungeon_shattermtn_00";
constexpr const char* kEnneadLevel = "nw_dungeon_brimstonesands_00";
constexpr const char* kSavageDivideLevel = "nw_dungeon_firstlight_01";
constexpr const char* kGlacialTarnLevel = "nw_dungeon_greatcleave_00";
constexpr const char* kCatacombsLevel = "nw_catacomb_00";
constexpr const char* kCatacombsMode = "Catacombs";
constexpr const char* kLighthouseLevel = "nw_dungeon_dunwood_02";
constexpr const char* kLighthouseMode = "DungeonDunwood02";
// Phase 9D: the solo-scaled raids and the 10-player seasonal trials.
constexpr const char* kHiveOfGorgonsLevel = "nw_raid_cutlasskeys_00";
constexpr const char* kHiveOfGorgonsMode = "RaidCutlassKeys00";
constexpr const char* kIsleOfNightLevel = "nw_raid_monarchbluff_00";
constexpr const char* kIsleOfNightMode = "RaidMonarchsBluffs00";
constexpr const char* kHatcheryTenMode = "TrialSeason01";
constexpr const char* kRuneForgeTenMode = "TrialSeason04";

// Phase 6C: the Catacombs run.
constexpr float kCatacombsRunSeconds = 1800.0F;
constexpr std::uint32_t kCatacombsRoomSouls = 25;
constexpr std::uint32_t kCatacombsBossSouls = 100;
constexpr std::uint64_t kCatacombsBaseCoinCents = 20000;
constexpr std::uint64_t kCatacombsCoinPerDepthCents = 5000;
constexpr std::uint32_t kCatacombsBaseXp = 3000;
constexpr std::uint32_t kCatacombsXpPerDepth = 500;
constexpr float kCatacombsConsolationFraction = 0.25F;

constexpr float kEnneadDuoSoloWindowSeconds = 120.0F;
constexpr float kEnneadDuoGroupWindowSeconds = 15.0F;

// Solo End of Life: one player breaks the stagger bar with 6% of the maximum health of Marl in the channel (a group: 18%).
constexpr float kEolSoloFraction = 0.06F;
constexpr float kEolGroupFraction = 0.18F;
constexpr float kEolSeconds = 10.0F;

const std::vector<PuzzleStep>& genesis_steps() {
    static const std::vector<PuzzleStep> steps = [] {
        std::vector<PuzzleStep> s;
        PuzzleStep blight;
        blight.id = "concentrated_blight";
        blight.name = "Mine the Concentrated Blight";
        blight.places = {P{745.3976F, 1303.9019F, 176.2593F}, P{604.6866F, 1294.9658F, 176.261F}, P{638.223F, 1490.8939F, 175.9679F},
                         P{650.6863F, 1527.6514F, 175.5574F}, P{819.2736F, 1535.3147F, 159.8214F}};
        s.push_back(blight);

        PuzzleStep taxodius;
        taxodius.id = "taxodius";
        taxodius.name = "Defeat Taxodius";
        taxodius.kind = PuzzleStepKind::boss;
        taxodius.boss = "taxodius";
        taxodius.needs = {"concentrated_blight"};
        s.push_back(taxodius);

        PuzzleStep shrine;
        shrine.id = "shrine_cleanse";
        shrine.name = "Cleanse the blight at the shrine (Azoth Seed)";
        shrine.places = {P{661.6284F, 1568.0942F, 176.4491F}};
        shrine.needs = {"taxodius"};
        s.push_back(shrine);

        PuzzleStep tree;
        tree.id = "tree_defense";
        tree.name = "Defend the growing Azoth tree";
        tree.kind = PuzzleStepKind::timer;
        tree.seconds = 30.0F;
        tree.places = {P{712.3967F, 1527.5129F, 174.0896F}};
        tree.radius = 8.0F;
        tree.needs = {"shrine_cleanse"};
        tree.waveKind = "Swamp_Fiend_DG_Edengrove_00";
        tree.wavesGroup = 4;
        tree.wavesSolo = 2;
        tree.waveGroup = 4;
        tree.waveSolo = 2;
        s.push_back(tree);

        PuzzleStep branch;
        branch.id = "sapling_branch";
        branch.name = "Take the Azoth Sapling Branch";
        branch.places = {P{712.7125F, 1527.52F, 174.3635F}};
        branch.needs = {"tree_defense"};
        s.push_back(branch);

        PuzzleStep marl;
        marl.id = "alluvium_marl";
        marl.name = "Defeat Alluvium Marl, the Caretaker";
        marl.kind = PuzzleStepKind::boss;
        marl.boss = "alluvium_marl";
        marl.needs = {"sapling_branch"};
        s.push_back(marl);

        PuzzleStep flame;
        flame.id = "purifying_flame";
        flame.name = "Light the Azoth Staff with the Purifying Flame";
        flame.places = {P{808.0114F, 1239.4653F, 175.6373F}};
        flame.needs = {"alluvium_marl"};
        s.push_back(flame);

        PuzzleStep brazier;
        brazier.id = "brazier";
        brazier.name = "Place the Purifying Flame in the brazier";
        brazier.places = {P{562.5318F, 1300.8092F, 177.237F}};
        brazier.needs = {"purifying_flame"};
        s.push_back(brazier);

        PuzzleStep boulder;
        boulder.id = "boulder_cover";
        boulder.name = "Take cover behind a boulder of the Blighted Greenskeeper";
        boulder.places = {P{470.0F, 1130.0F, 151.6F}};
        boulder.radius = 14.0F;
        boulder.needs = {"brazier"};
        s.push_back(boulder);

        PuzzleStep keeper;
        keeper.id = "greenskeeper";
        keeper.name = "Defeat The Blighted Greenskeeper";
        keeper.kind = PuzzleStepKind::boss;
        keeper.boss = "greenskeeper";
        keeper.needs = {"brazier"};
        s.push_back(keeper);
        return s;
    }();
    return steps;
}

const std::vector<PuzzleStep>& lazarus_steps() {
    static const std::vector<PuzzleStep> steps = [] {
        std::vector<PuzzleStep> s;
        const std::vector<PuzzlePad> pads = {
            {"glyph01", P{799.0544F, 708.0F, 204.0F}}, {"glyph02", P{800.1942F, 708.0F, 204.0F}},
            {"glyph03", P{797.9041F, 708.0F, 204.0F}}, {"glyph04", P{801.0238F, 708.0F, 204.0F}},
            {"glyph05", P{801.7868F, 708.0F, 204.0F}}, {"glyph06", P{785.3049F, 695.2061F, 204.0F}},
            {"glyph07", P{785.3049F, 695.9654F, 204.0F}}, {"glyph08", P{785.3049F, 696.8764F, 204.0F}},
            {"glyph09", P{785.3049F, 694.3272F, 204.0F}}, {"glyph10", P{785.3049F, 697.8179F, 204.0F}},
        };

        PuzzleStep north;
        north.id = "north_seal";
        north.name = "Seal the north portal (glyph pads)";
        north.kind = PuzzleStepKind::latch;
        north.pads = pads;
        north.padsNeeded = 2;
        north.waveKind = "Skeleton_2H_Sword_DG_Reekwater_00";
        north.waveGroup = 6;
        north.waveSolo = 3;
        s.push_back(north);

        PuzzleStep west;
        west.id = "west_seal";
        west.name = "Seal the west portal (glyph pads)";
        west.kind = PuzzleStepKind::latch;
        west.pads = pads;
        west.padsNeeded = 3;
        west.needs = {"north_seal"};
        west.waveKind = "Skeleton_2H_Sword_DG_Reekwater_00";
        west.waveGroup = 6;
        west.waveSolo = 3;
        s.push_back(west);

        PuzzleStep cillaOrb;
        cillaOrb.id = "cilla_orb";
        cillaOrb.name = "Activate an orb of Cilla (mode switch)";
        cillaOrb.places = {P{720.9999F, 681.0F, 192.0F}};
        cillaOrb.radius = 30.0F;
        cillaOrb.needs = {"west_seal"};
        s.push_back(cillaOrb);

        PuzzleStep cilla;
        cilla.id = "cilla";
        cilla.name = "Defeat Cilla";
        cilla.kind = PuzzleStepKind::boss;
        cilla.boss = "cilla";
        cilla.needs = {"west_seal"};
        s.push_back(cilla);

        PuzzleStep survival;
        survival.id = "survival_trial";
        survival.name = "Survive the Last Walk (2 minutes)";
        survival.kind = PuzzleStepKind::timer;
        survival.seconds = 120.0F;
        survival.places = {P{687.8616F, 764.8751F, 195.8117F}, P{687.8616F, 793.0131F, 197.9342F}, P{687.8616F, 823.9487F, 199.9241F}};
        survival.needs = {"cilla"};
        survival.waveKind = "Skeleton_Crawler_DG_Reekwater_00";
        survival.wavesGroup = 4;
        survival.wavesSolo = 3;
        survival.waveGroup = 6;
        survival.waveSolo = 3;
        s.push_back(survival);

        PuzzleStep door;
        door.id = "azoth_door";
        door.name = "Unseal the Azoth-sealed door";
        door.places = {P{816.5027F, 765.7852F, 199.4286F}};
        door.needs = {"survival_trial"};
        s.push_back(door);

        PuzzleStep heart;
        heart.id = "heart_pedestal";
        heart.name = "Place the Ancient Guardian Heart on the pedestal";
        heart.places = {P{853.9618F, 898.5374F, 202.3663F}};
        heart.needs = {"azoth_door"};
        s.push_back(heart);

        PuzzleStep conduit;
        conduit.id = "conduit_interrupt";
        conduit.name = "Interrupt the beam of Chardis with a conduit orb";
        conduit.places = {P{912.0F, 805.0F, 198.0F}, P{936.0F, 805.0F, 198.0F}};
        conduit.radius = 6.0F;
        conduit.needs = {"heart_pedestal"};
        s.push_back(conduit);

        PuzzleStep chardis;
        chardis.id = "chardis";
        chardis.name = "Defeat Chardis";
        chardis.kind = PuzzleStepKind::boss;
        chardis.boss = "chardis";
        chardis.needs = {"heart_pedestal"};
        s.push_back(chardis);
        return s;
    }();
    return steps;
}


const std::vector<PuzzleStep>& dynasty_steps() {
    static const std::vector<PuzzleStep> steps = [] {
        std::vector<PuzzleStep> s;
        PuzzleStep monolith;
        monolith.id = "cave_monolith";
        monolith.name = "Seal the Cave Azoth Staff monolith";
        monolith.places = {P{4885.71F, 4456.04F, 42.52F}};
        s.push_back(monolith);
        PuzzleStep kegBeach;
        kegBeach.id = "keg_beach";
        kegBeach.name = "Place the beach powder keg";
        kegBeach.places = {P{4841.62F, 4517.93F, 40.55F}};
        kegBeach.needs = {"cave_monolith"};
        s.push_back(kegBeach);
        PuzzleStep kegDef;
        kegDef.id = "keg_defense";
        kegDef.name = "Defend the powder keg until detonation";
        kegDef.kind = PuzzleStepKind::timer;
        kegDef.seconds = 30.0F;
        kegDef.places = {P{4785.25F, 4522.18F, 41.58F}};
        kegDef.radius = 8.0F;
        kegDef.needs = {"keg_beach"};
        kegDef.wavesGroup = 4;
        kegDef.wavesSolo = 2;
        kegDef.waveGroup = 3;
        kegDef.waveSolo = 1;
        s.push_back(kegDef);
        PuzzleStep keys;
        keys.id = "courtyard_keys";
        keys.name = "Unlock the courtyard gates with the gate keys";
        keys.kind = PuzzleStepKind::latch;
        keys.pads = {{"gate_key_1", P{4771.38F, 4386.04F, 59.72F}}, {"gate_key_2", P{4744.84F, 4366.69F, 59.80F}}};
        keys.padsNeeded = 2;
        keys.needs = {"keg_defense"};
        s.push_back(keys);
        PuzzleStep chen;
        chen.id = "commander_chen";
        chen.name = "Defeat Commander Chen";
        chen.kind = PuzzleStepKind::boss;
        chen.boss = "commander_chen";
        chen.needs = {"courtyard_keys"};
        s.push_back(chen);
        PuzzleStep dockKegs;
        dockKegs.id = "dock_kegs";
        dockKegs.name = "Place the dock powder kegs";
        dockKegs.kind = PuzzleStepKind::latch;
        dockKegs.pads = {{"dock_keg_1", P{4634.50F, 4414.51F, 41.22F}}, {"dock_keg_2", P{4632.10F, 4230.67F, 42.53F}}};
        dockKegs.padsNeeded = 2;
        dockKegs.needs = {"commander_chen"};
        s.push_back(dockKegs);
        PuzzleStep isaPhase;
        isaPhase.id = "isabella_cannons";
        isaPhase.name = "Clear Isabella cannon barrage and corrupted tigers";
        isaPhase.places = {P{4725.0F, 4250.0F, 47.0F}};
        isaPhase.radius = 12.0F;
        isaPhase.needs = {"dock_kegs"};
        s.push_back(isaPhase);
        PuzzleStep isabella;
        isabella.id = "isabella";
        isabella.name = "Defeat Isabella";
        isabella.kind = PuzzleStepKind::boss;
        isabella.boss = "isabella";
        isabella.needs = {"isabella_cannons"};
        s.push_back(isabella);
        PuzzleStep zhouPedestal;
        zhouPedestal.id = "zhou_pedestal";
        zhouPedestal.name = "Survive Empress Zhou pedestal and adds phase";
        zhouPedestal.places = {P{4854.70F, 4364.34F, 83.75F}};
        zhouPedestal.radius = 12.0F;
        zhouPedestal.needs = {"isabella"};
        s.push_back(zhouPedestal);
        PuzzleStep zhou;
        zhou.id = "empress_zhou";
        zhou.name = "Defeat Empress Zhou";
        zhou.kind = PuzzleStepKind::boss;
        zhou.boss = "empress_zhou";
        zhou.needs = {"zhou_pedestal"};
        s.push_back(zhou);
        return s;
    }();
    return steps;
}

const std::vector<PuzzleStep>& barnacles_steps() {
    static const std::vector<PuzzleStep> steps = [] {
        std::vector<PuzzleStep> s;
        PuzzleStep sw;
        sw.id = "ranged_switch";
        sw.name = "Trigger the ranged switch and breach the fuse/barrel wall";
        sw.places = {P{520.3F, 1156.3F, 217.3F}};
        s.push_back(sw);
        PuzzleStep wells;
        wells.id = "wells_cannon";
        wells.name = "Load and fire the Wells cannon/keg puzzle";
        wells.places = {P{659.6F, 871.4F, 192.5F}};
        wells.needs = {"ranged_switch"};
        s.push_back(wells);
        PuzzleStep recall;
        recall.id = "admiral_cannon_recall";
        recall.name = "Disrupt Admiral Blackpowder 75% cannon recall";
        recall.places = {P{626.7F, 841.7F, 188.3F}};
        recall.radius = 12.0F;
        recall.needs = {"wells_cannon"};
        s.push_back(recall);
        PuzzleStep admiral;
        admiral.id = "admiral_blackpowder";
        admiral.name = "Defeat Admiral Blackpowder";
        admiral.kind = PuzzleStepKind::boss;
        admiral.boss = "admiral_blackpowder";
        admiral.needs = {"admiral_cannon_recall"};
        s.push_back(admiral);
        PuzzleStep morris;
        morris.id = "morris_statues";
        morris.name = "Complete the 3-round Sergeant Morris statue solo puzzle";
        morris.kind = PuzzleStepKind::latch;
        morris.pads = {{"round_1", P{474.8F, 842.7F, 182.4F}}, {"round_2", P{457.7F, 824.5F, 178.4F}}, {"round_3", P{474.0F, 842.6F, 186.0F}}};
        morris.padsNeeded = 3;
        morris.needs = {"admiral_blackpowder"};
        morris.waveKind = "Drowned_Sailor_1H_Sword_DG_Cutlass_00";
        morris.waveGroup = 3;
        morris.waveSolo = 1;
        s.push_back(morris);
        PuzzleStep nereid;
        nereid.id = "nereid";
        nereid.name = "Defeat Nereid";
        nereid.kind = PuzzleStepKind::boss;
        nereid.boss = "nereid";
        nereid.needs = {"morris_statues"};
        s.push_back(nereid);
        return s;
    }();
    return steps;
}

const std::vector<PuzzleStep>& empyrean_forge_steps() {
    static const std::vector<PuzzleStep> steps = [] {
        std::vector<PuzzleStep> s;
        PuzzleStep door;
        door.id = "azoth_door";
        door.name = "Unseal the Azoth Staff door";
        door.places = {P{652.0F, 260.0F, 236.0F}};
        s.push_back(door);
        PuzzleStep sym1;
        sym1.id = "symbol_lock_1";
        sym1.name = "First symbol-lock puzzle (solo-latched symbol visibility)";
        sym1.kind = PuzzleStepKind::latch;
        sym1.pads = {{"platform_reveal", P{608.2F, 395.1F, 211.7F}}, {"dial_1", P{605.0F, 395.1F, 211.7F}}, {"dial_2", P{611.0F, 395.1F, 211.7F}}};
        sym1.padsNeeded = 3;
        sym1.needs = {"azoth_door"};
        s.push_back(sym1);
        PuzzleStep p1;
        p1.id = "piston_gauntlet_1";
        p1.name = "Clear the first piston gauntlet";
        p1.places = {P{710.5F, 484.9F, 215.0F}};
        p1.needs = {"symbol_lock_1"};
        s.push_back(p1);
        PuzzleStep ifrit;
        ifrit.id = "ifrit";
        ifrit.name = "Defeat Ifrit";
        ifrit.kind = PuzzleStepKind::boss;
        ifrit.boss = "ifrit";
        ifrit.needs = {"piston_gauntlet_1"};
        s.push_back(ifrit);
        PuzzleStep sym2;
        sym2.id = "symbol_lock_2";
        sym2.name = "Second symbol-lock puzzle (solo-latched symbol visibility)";
        sym2.kind = PuzzleStepKind::latch;
        sym2.pads = {{"platform_reveal", P{877.9F, 360.9F, 228.2F}}, {"dial_1", P{874.0F, 360.9F, 228.2F}}, {"dial_2", P{881.0F, 360.9F, 228.2F}}};
        sym2.padsNeeded = 3;
        sym2.needs = {"ifrit"};
        s.push_back(sym2);
        PuzzleStep p2;
        p2.id = "piston_gauntlet_2";
        p2.name = "Clear the second piston gauntlet";
        p2.places = {P{878.0F, 450.0F, 220.0F}};
        p2.needs = {"symbol_lock_2"};
        s.push_back(p2);
        PuzzleStep marius;
        marius.id = "commander_marius";
        marius.name = "Defeat Commander Marius";
        marius.kind = PuzzleStepKind::boss;
        marius.boss = "commander_marius";
        marius.needs = {"piston_gauntlet_2"};
        s.push_back(marius);
        return s;
    }();
    return steps;
}

const std::vector<PuzzleStep>& tempest_steps() {
    static const std::vector<PuzzleStep> steps = [] {
        std::vector<PuzzleStep> s;
        PuzzleStep pylons;
        pylons.id = "monolith_pylons";
        pylons.name = "Cleanse the monolith pylons";
        pylons.kind = PuzzleStepKind::latch;
        pylons.pads = {{"pylon_1", P{1457.3F, 920.3F, 178.0F}}, {"pylon_2", P{1462.0F, 925.0F, 178.0F}}, {"pylon_3", P{1452.0F, 925.0F, 178.0F}}};
        pylons.padsNeeded = 3;
        s.push_back(pylons);
        PuzzleStep uzret;
        uzret.id = "uzret";
        uzret.name = "Defeat Uzret";
        uzret.kind = PuzzleStepKind::boss;
        uzret.boss = "uzret";
        uzret.needs = {"monolith_pylons"};
        s.push_back(uzret);
        PuzzleStep key;
        key.id = "cellar_key";
        key.name = "Retrieve the cellar key";
        key.places = {P{1505.8F, 1149.9F, 142.9F}};
        key.needs = {"uzret"};
        s.push_back(key);
        PuzzleStep graveyard;
        graveyard.id = "graveyard_waves";
        graveyard.name = "Survive the scaled graveyard waves";
        graveyard.kind = PuzzleStepKind::timer;
        graveyard.seconds = 30.0F;
        graveyard.places = {P{1510.9F, 1054.0F, 156.0F}};
        graveyard.radius = 8.0F;
        graveyard.needs = {"cellar_key"};
        graveyard.wavesGroup = 4;
        graveyard.wavesSolo = 2;
        graveyard.waveGroup = 3;
        graveyard.waveSolo = 1;
        s.push_back(graveyard);
        PuzzleStep ekheke;
        ekheke.id = "ekheke";
        ekheke.name = "Defeat Ekheke";
        ekheke.kind = PuzzleStepKind::boss;
        ekheke.boss = "ekheke";
        ekheke.needs = {"graveyard_waves"};
        s.push_back(ekheke);
        PuzzleStep repeaters;
        repeaters.id = "void_repeaters";
        repeaters.name = "Destroy the Void Destroyer repeaters";
        repeaters.kind = PuzzleStepKind::latch;
        repeaters.pads = {{"repeater_1", P{1108.8F, 1789.7F, 183.5F}}, {"repeater_2", P{1100.0F, 1789.7F, 183.5F}}, {"repeater_3", P{1093.0F, 1789.6F, 184.4F}}};
        repeaters.padsNeeded = 3;
        repeaters.needs = {"ekheke"};
        s.push_back(repeaters);
        PuzzleStep escort;
        escort.id = "bubble_escort";
        escort.name = "Solo Azoth Staff bubble escort";
        escort.kind = PuzzleStepKind::timer;
        escort.seconds = 25.0F;
        escort.places = {P{940.8F, 761.2F, 93.9F}};
        escort.radius = 8.0F;
        escort.needs = {"void_repeaters"};
        escort.wavesGroup = 3;
        escort.wavesSolo = 1;
        escort.waveGroup = 3;
        escort.waveSolo = 1;
        s.push_back(escort);
        PuzzleStep runes;
        runes.id = "neishatun_runestones";
        runes.name = "Activate Neishatun runestones";
        runes.kind = PuzzleStepKind::latch;
        runes.pads = {{"runestone_1", P{672.9F, 690.0F, 143.0F}}, {"runestone_2", P{678.0F, 695.0F, 143.0F}}};
        runes.padsNeeded = 2;
        runes.needs = {"bubble_escort"};
        s.push_back(runes);
        PuzzleStep neishatun;
        neishatun.id = "neishatun";
        neishatun.name = "Defeat Neishatun";
        neishatun.kind = PuzzleStepKind::boss;
        neishatun.boss = "neishatun";
        neishatun.needs = {"neishatun_runestones"};
        s.push_back(neishatun);
        PuzzleStep cleanse;
        cleanse.id = "isabella_monolith_cleanse";
        cleanse.name = "Cleanse Isabella corruption monoliths";
        cleanse.places = {P{1867.5F, 1813.4F, 111.0F}};
        cleanse.radius = 12.0F;
        cleanse.needs = {"neishatun"};
        s.push_back(cleanse);
        PuzzleStep isabella;
        isabella.id = "isabella";
        isabella.name = "Defeat Isabella";
        isabella.kind = PuzzleStepKind::boss;
        isabella.boss = "isabella";
        isabella.needs = {"isabella_monolith_cleanse"};
        s.push_back(isabella);
        return s;
    }();
    return steps;
}

const std::vector<PuzzleStep>& ennead_steps() {
    static const std::vector<PuzzleStep> steps = [] {
        std::vector<PuzzleStep> s;
        PuzzleStep glyphs;
        glyphs.id = "azoth_glyphs";
        glyphs.name = "Attune the six Azoth Staff glyphs";
        glyphs.kind = PuzzleStepKind::latch;
        glyphs.pads = {{"glyph_a", P{814.1F, 1152.7F, 868.0F}}, {"glyph_b", P{901.2F, 1152.9F, 868.0F}}, {"glyph_c", P{802.2F, 1287.7F, 874.4F}}, {"glyph_d", P{917.0F, 1246.8F, 881.2F}}, {"glyph_e", P{1179.8F, 965.9F, 861.1F}}, {"glyph_f", P{1317.6F, 851.0F, 845.0F}}};
        glyphs.padsNeeded = 6;
        s.push_back(glyphs);
        PuzzleStep khepri;
        khepri.id = "khepri";
        khepri.name = "Defeat Khepri";
        khepri.kind = PuzzleStepKind::boss;
        khepri.boss = "khepri";
        khepri.needs = {"azoth_glyphs"};
        s.push_back(khepri);
        PuzzleStep console;
        console.id = "prime_key_console";
        console.name = "Activate the Prime Key console";
        console.places = {P{1295.8F, 1489.4F, 948.7F}};
        console.needs = {"khepri"};
        s.push_back(console);
        PuzzleStep c66;
        c66.id = "crassus_phase66";
        c66.name = "Break General Crassus 66% phase";
        c66.places = {P{1296.0F, 1028.1F, 875.9F}};
        c66.radius = 12.0F;
        c66.needs = {"prime_key_console"};
        s.push_back(c66);
        PuzzleStep c33;
        c33.id = "crassus_phase33";
        c33.name = "Break General Crassus 33% phase";
        c33.places = {P{1296.0F, 1028.1F, 875.9F}};
        c33.radius = 12.0F;
        c33.needs = {"crassus_phase66"};
        s.push_back(c33);
        PuzzleStep crassus;
        crassus.id = "general_crassus";
        crassus.name = "Defeat General Crassus";
        crassus.kind = PuzzleStepKind::boss;
        crassus.boss = "general_crassus";
        crassus.needs = {"crassus_phase33"};
        s.push_back(crassus);
        PuzzleStep anpu;
        anpu.id = "anpu";
        anpu.name = "Defeat Anpu";
        anpu.kind = PuzzleStepKind::boss;
        anpu.boss = "anpu";
        anpu.needs = {"general_crassus"};
        s.push_back(anpu);
        PuzzleStep heru;
        heru.id = "heru";
        heru.name = "Defeat Heru";
        heru.kind = PuzzleStepKind::boss;
        heru.boss = "heru";
        heru.needs = {"general_crassus"};
        s.push_back(heru);
        return s;
    }();
    return steps;
}

const std::vector<PuzzleStep>& savage_divide_steps() {
    static const std::vector<PuzzleStep> steps = [] {
        std::vector<PuzzleStep> s;
        PuzzleStep orb;
        orb.id = "orb_carry_1";
        orb.name = "Pick up the Ancient Orb (solo-friendly carry)";
        orb.places = {P{640.6F, 1099.5F, 259.7F}};
        s.push_back(orb);
        PuzzleStep vessel;
        vessel.id = "orb_vessel_1";
        vessel.name = "Place the Ancient Orb in the gate vessel";
        vessel.places = {P{662.4F, 1091.5F, 252.1F}};
        vessel.needs = {"orb_carry_1"};
        s.push_back(vessel);
        PuzzleStep stairs1;
        stairs1.id = "stair_buttons_1";
        stairs1.name = "Latch the first pair of stair buttons";
        stairs1.kind = PuzzleStepKind::latch;
        stairs1.pads = {{"plate_1", P{549.6F, 994.0F, 231.2F}}, {"plate_2", P{525.3F, 993.6F, 231.1F}}};
        stairs1.padsNeeded = 2;
        stairs1.needs = {"orb_vessel_1"};
        s.push_back(stairs1);
        PuzzleStep kurok;
        kurok.id = "kurok";
        kurok.name = "Defeat Kurok";
        kurok.kind = PuzzleStepKind::boss;
        kurok.boss = "kurok";
        kurok.needs = {"stair_buttons_1"};
        s.push_back(kurok);
        PuzzleStep stairs2;
        stairs2.id = "stair_buttons_2";
        stairs2.name = "Latch the second pair of stair buttons";
        stairs2.kind = PuzzleStepKind::latch;
        stairs2.pads = {{"plate_1", P{752.3F, 741.3F, 258.2F}}, {"plate_2", P{775.0F, 762.4F, 253.4F}}};
        stairs2.padsNeeded = 2;
        stairs2.needs = {"kurok"};
        s.push_back(stairs2);
        PuzzleStep madhu;
        madhu.id = "madhu_secret_rock";
        madhu.name = "Inspect Madhu secret rock";
        madhu.places = {P{850.3F, 811.0F, 244.6F}};
        madhu.needs = {"stair_buttons_2"};
        s.push_back(madhu);
        PuzzleStep mahantaram;
        mahantaram.id = "mahantaram";
        mahantaram.name = "Defeat Mahantaram";
        mahantaram.kind = PuzzleStepKind::boss;
        mahantaram.boss = "mahantaram";
        mahantaram.needs = {"stair_buttons_2"};
        s.push_back(mahantaram);
        return s;
    }();
    return steps;
}

const std::vector<PuzzleStep>& glacial_tarn_steps() {
    static const std::vector<PuzzleStep> steps = [] {
        std::vector<PuzzleStep> s;
        PuzzleStep flame;
        flame.id = "empyrean_flame";
        flame.name = "Channel the Empyrean Flame buff";
        flame.places = {P{1155.7F, 773.7F, 227.0F}};
        s.push_back(flame);
        PuzzleStep vents;
        vents.id = "ice_vents";
        vents.name = "Melt the ice vents using the Empyrean Flame";
        vents.places = {P{1155.7F, 773.7F, 227.0F}};
        vents.needs = {"empyrean_flame"};
        s.push_back(vents);
        PuzzleStep snorok;
        snorok.id = "snorok_ice_fist";
        snorok.name = "Defeat Snorok Ice Fist";
        snorok.kind = PuzzleStepKind::boss;
        snorok.boss = "snorok_ice_fist";
        snorok.needs = {"ice_vents"};
        s.push_back(snorok);
        PuzzleStep doors;
        doors.id = "three_platform_doors";
        doors.name = "3-platform / 2-door solo-latch puzzle";
        doors.kind = PuzzleStepKind::latch;
        doors.pads = {{"platform_1", P{910.1F, 457.2F, 236.1F}}, {"platform_2", P{924.6F, 495.6F, 236.3F}}, {"platform_3", P{970.9F, 518.6F, 231.3F}}};
        doors.padsNeeded = 3;
        doors.needs = {"snorok_ice_fist"};
        s.push_back(doors);
        PuzzleStep loth;
        loth.id = "ser_loth";
        loth.name = "Defeat Ser Loth";
        loth.kind = PuzzleStepKind::boss;
        loth.boss = "ser_loth";
        loth.needs = {"three_platform_doors"};
        s.push_back(loth);
        return s;
    }();
    return steps;
}

const std::vector<PuzzleStep> kNoSteps;

float distance2d(const P& a, const P& b) {
    const float dx = a.x - b.x;
    const float dy = a.y - b.y;
    return std::sqrt(dx * dx + dy * dy);
}

const PuzzleStep* find_step(const std::vector<PuzzleStep>& steps, std::string_view id) {
    for (const PuzzleStep& step : steps) {
        if (step.id == id) {
            return &step;
        }
    }
    return nullptr;
}

bool needs_done(const ExpeditionPuzzleState& state, const PuzzleStep& step) {
    return std::all_of(step.needs.begin(), step.needs.end(), [&](const std::string& need) { return state.done.count(need) > 0; });
}

bool solo(const Instance& instance) {
    return instance.members.size() <= 1;
}


/** Phase 9B: The Lighthouse (DungeonDunwood02, nw_dungeon_dunwood_02, Lv 65) with solo-latch adaptations. */
const std::vector<PuzzleStep>& lighthouse_steps() {
    static const std::vector<PuzzleStep> steps = [] {
        std::vector<PuzzleStep> s;

        PuzzleStep mirrors;
        mirrors.id = "beacon_mirrors";
        mirrors.name = "Align the three Lighthouse mirror pads (solo-latched)";
        mirrors.kind = PuzzleStepKind::latch;
        mirrors.radius = 6.0F;
        mirrors.pads = {{"mirror_west", P{499.0F, 512.0F, 82.0F}},
                        {"mirror_north", P{504.0F, 516.0F, 82.0F}},
                        {"mirror_east", P{508.0F, 512.0F, 82.0F}}};
        mirrors.padsNeeded = 3;
        s.push_back(mirrors);

        PuzzleStep warden;
        warden.id = "keeper_warden";
        warden.name = "Defeat Warden of the Beacon";
        warden.kind = PuzzleStepKind::boss;
        warden.needs = {"beacon_mirrors"};
        warden.boss = "keeper_warden";
        s.push_back(warden);

        PuzzleStep lantern;
        lantern.id = "lantern_channel";
        lantern.name = "Survive the Lighthouse Lantern Channel";
        lantern.kind = PuzzleStepKind::timer;
        lantern.needs = {"keeper_warden"};
        lantern.places = {P{517.0F, 529.0F, 82.0F}};
        lantern.radius = 7.0F;
        lantern.seconds = 30.0F;
        lantern.waveKind = "lighthouse_sentry";
        lantern.waveGroup = 2;
        lantern.waveSolo = 1;
        lantern.wavesGroup = 2;
        lantern.wavesSolo = 1;
        s.push_back(lantern);

        PuzzleStep storm;
        storm.id = "storm_summoner";
        storm.name = "Defeat Spectral Storm Summoner";
        storm.kind = PuzzleStepKind::boss;
        storm.needs = {"lantern_channel"};
        storm.boss = "storm_summoner";
        s.push_back(storm);

        PuzzleStep seal;
        seal.id = "lighthouse_seal";
        seal.name = "Unlock the Beacon Summit Seal (solo-latched)";
        seal.kind = PuzzleStepKind::latch;
        seal.needs = {"storm_summoner"};
        seal.radius = 6.0F;
        seal.pads = {{"seal_lower", P{530.0F, 542.0F, 82.0F}},
                     {"seal_upper", P{534.0F, 546.0F, 82.0F}}};
        seal.padsNeeded = 2;
        s.push_back(seal);

        PuzzleStep sovereign;
        sovereign.id = "beacon_sovereign";
        sovereign.name = "Defeat Scourge of the Lighthouse";
        sovereign.kind = PuzzleStepKind::boss;
        sovereign.needs = {"lighthouse_seal"};
        sovereign.boss = "beacon_sovereign";
        s.push_back(sovereign);
        return s;
    }();
    return steps;
}


/** Phase 9D: Hive of Gorgons (RaidCutlassKeys00, nw_raid_cutlasskeys_00, Lv 65, 10 players / min 6, solo-scaled).
 * The glyph pillars of chapter 1 and the split gates of chapter 3 are solo-latched: a pad stays latched once a member steps on it. */
const std::vector<PuzzleStep>& hive_of_gorgons_steps() {
    static const std::vector<PuzzleStep> steps = [] {
        std::vector<PuzzleStep> s;

        PuzzleStep glyphs;
        glyphs.id = "glyph_pillars";
        glyphs.name = "Align the two glyph pillars of the Echidna chamber (solo-latched)";
        glyphs.kind = PuzzleStepKind::latch;
        glyphs.radius = 6.0F;
        glyphs.pads = {{"glyph_pillar_01", P{976.2781F, 1271.524F, 94.0F}},
                       {"glyph_pillar_02", P{998.3029F, 1271.7842F, 94.0F}}};
        glyphs.padsNeeded = 2;
        s.push_back(glyphs);

        PuzzleStep echidna;
        echidna.id = "hercyne_echidna";
        echidna.name = "Defeat Echidna";
        echidna.kind = PuzzleStepKind::boss;
        echidna.boss = "hercyne_echidna";
        echidna.needs = {"glyph_pillars"};
        s.push_back(echidna);

        PuzzleStep typhon;
        typhon.id = "hercyne_typhon";
        typhon.name = "Defeat Typhon";
        typhon.kind = PuzzleStepKind::boss;
        typhon.boss = "hercyne_typhon";
        typhon.needs = {"hercyne_echidna"};
        s.push_back(typhon);

        PuzzleStep split;
        split.id = "split_gates";
        split.name = "Open the two split gates of the Broodmother palace (solo-latched)";
        split.kind = PuzzleStepKind::latch;
        split.radius = 6.0F;
        split.needs = {"hercyne_typhon"};
        split.pads = {{"split_gate_a", P{1238.8F, 791.3F, 195.4F}},
                      {"split_gate_b", P{1202.9F, 790.5F, 195.4F}}};
        split.padsNeeded = 2;
        s.push_back(split);

        PuzzleStep broodmother;
        broodmother.id = "hercyne_broodmother";
        broodmother.name = "Defeat the Broodmother";
        broodmother.kind = PuzzleStepKind::boss;
        broodmother.boss = "hercyne_broodmother";
        broodmother.needs = {"split_gates"};
        s.push_back(broodmother);
        return s;
    }();
    return steps;
}

/** Phase 9D: Isle of Night (RaidMonarchsBluffs00, nw_raid_monarchbluff_00, Lv 70, 10 players / min 6, solo-scaled).
 * The pressure plates and the relic drops of the stronghold puzzle are solo-latched. */
const std::vector<PuzzleStep>& isle_of_night_steps() {
    static const std::vector<PuzzleStep> steps = [] {
        std::vector<PuzzleStep> s;

        PuzzleStep jesters;
        jesters.id = "twin_jesters";
        jesters.name = "Defeat the Twin Jesters";
        jesters.kind = PuzzleStepKind::boss;
        jesters.boss = "twin_jesters";
        s.push_back(jesters);

        PuzzleStep plates;
        plates.id = "stronghold_plates";
        plates.name = "Latch the stronghold pressure plates (solo-latched)";
        plates.kind = PuzzleStepKind::latch;
        plates.radius = 6.0F;
        plates.needs = {"twin_jesters"};
        plates.pads = {{"plate_1a", P{802.5F, 356.7F, 83.4F}},
                       {"plate_2a", P{721.5F, 228.2F, 83.4F}},
                       {"plate_7a", P{744.0F, 276.0F, 101.6F}}};
        plates.padsNeeded = 3;
        s.push_back(plates);

        PuzzleStep relics;
        relics.id = "relic_drops";
        relics.name = "Place the four relics (solo-latched)";
        relics.kind = PuzzleStepKind::latch;
        relics.radius = 6.0F;
        relics.needs = {"stronghold_plates"};
        relics.pads = {{"relic_1", P{762.6235F, 260.9298F, 82.5507F}},
                       {"relic_2", P{753.3306F, 313.5626F, 82.5396F}},
                       {"relic_3", P{754.5F, 307.1F, 82.6F}},
                       {"relic_4", P{761.5087F, 267.2302F, 82.59F}}};
        relics.padsNeeded = 4;
        s.push_back(relics);

        PuzzleStep heiress;
        heiress.id = "lost_heiress";
        heiress.name = "Defeat Dahut, the Lost Heiress";
        heiress.kind = PuzzleStepKind::boss;
        heiress.boss = "lost_heiress";
        heiress.needs = {"relic_drops"};
        s.push_back(heiress);

        PuzzleStep thorpe;
        thorpe.id = "lost_thorpe";
        thorpe.name = "Defeat Thorpe, the Soul Dominion";
        thorpe.kind = PuzzleStepKind::boss;
        thorpe.boss = "lost_thorpe";
        thorpe.needs = {"lost_heiress"};
        s.push_back(thorpe);
        return s;
    }();
    return steps;
}

/** Phase 9D: The Hatchery, 10-player mode (TrialSeason01 on nw_trial_season_02, Lv 66). Keyed by mode: the solo trial
 * TrialSeason02Q12 of the same level gets no steps. */
const std::vector<PuzzleStep>& hatchery_ten_steps() {
    static const std::vector<PuzzleStep> steps = [] {
        std::vector<PuzzleStep> s;

        PuzzleStep bridge;
        bridge.id = "hatchery_bridge";
        bridge.name = "Raise the entry bridge of the Hatchery (solo-latched)";
        bridge.kind = PuzzleStepKind::latch;
        bridge.radius = 6.0F;
        bridge.pads = {{"bridge_player_side", P{1056.4259F, 1004.6132F, 91.8488F}},
                       {"bridge_boss_side", P{1056.4259F, 1057.9644F, 91.6683F}}};
        bridge.padsNeeded = 2;
        s.push_back(bridge);

        PuzzleStep flamekeeper;
        flamekeeper.id = "flamekeeper";
        flamekeeper.name = "Defeat Hadish Azar, Keeper of Flame";
        flamekeeper.kind = PuzzleStepKind::boss;
        flamekeeper.boss = "flamekeeper";
        flamekeeper.needs = {"hatchery_bridge"};
        s.push_back(flamekeeper);
        return s;
    }();
    return steps;
}

/** Phase 9D: The Winter Rune Forge, 10-player mode (TrialSeason04 on nw_trial_season_04, Lv 70). Keyed by mode: the solo trial
 * TrialSeason04Q05 of the same level gets no steps. */
const std::vector<PuzzleStep>& rune_forge_ten_steps() {
    static const std::vector<PuzzleStep> steps = [] {
        std::vector<PuzzleStep> s;

        PuzzleStep icicles;
        icicles.id = "icicle_runes";
        icicles.name = "Break the ice floor with the icicles (solo-latched)";
        icicles.kind = PuzzleStepKind::latch;
        icicles.radius = 6.0F;
        icicles.pads = {{"icicle_1", P{272.0F, 259.0F, 243.0035F}},
                        {"icicle_2", P{289.0424F, 276.3654F, 243.438F}},
                        {"icicle_3", P{294.4095F, 273.5719F, 242.8951F}}};
        icicles.padsNeeded = 3;
        s.push_back(icicles);

        PuzzleStep dragon;
        dragon.id = "ophidian_construct";
        dragon.name = "Defeat the Ancient Ophidian Construct";
        dragon.kind = PuzzleStepKind::boss;
        dragon.boss = "ophidian_construct";
        dragon.needs = {"icicle_runes"};
        s.push_back(dragon);

        PuzzleStep guardian;
        guardian.id = "ice_guardian";
        guardian.name = "Defeat the Ice Guardian";
        guardian.kind = PuzzleStepKind::boss;
        guardian.boss = "ice_guardian";
        guardian.needs = {"ophidian_construct"};
        s.push_back(guardian);
        return s;
    }();
    return steps;
}

/** Phase 9D: a scripted boss of a 10-player trial mode. The kind is in the level set without a spawn point, so the solo trial of
 * the same level never makes it; the instance of the 10-player mode spawns it (spawn_ten_player_bosses). */
struct TenPlayerBoss {
    const char* id;
    const char* kind;
    const char* name;
    const char* role;
    std::uint32_t level;
    P position;
    std::uint64_t coinRewardCents;
    std::uint32_t xpReward;
    const char* requiresBoss;
};

const std::vector<TenPlayerBoss>& hatchery_ten_bosses() {
    static const std::vector<TenPlayerBoss> bosses = {
        {"flamekeeper", "Evil_Knight_Flamekeeper_Boss", "Hadish Azar, Keeper of Flame", "final_boss", 66,
         P{1057.0149F, 1032.7137F, 92.7409F}, 50000, 8000, ""},
    };
    return bosses;
}

const std::vector<TenPlayerBoss>& rune_forge_ten_bosses() {
    static const std::vector<TenPlayerBoss> bosses = {
        {"ophidian_construct", "icedragon_governor", "Ancient Ophidian Construct", "boss", 70,
         P{284.0F, 264.0F, 243.0401F}, 45000, 7000, ""},
        {"ice_guardian", "ancient_ice_guardian_trial_boss", "Ice Guardian", "final_boss", 70,
         P{282.8989F, 362.3755F, 182.7714F}, 60000, 9000, "ophidian_construct"},
    };
    return bosses;
}

void spawn_ten_player_bosses(World& world, Instance& instance, const std::vector<TenPlayerBoss>& bosses) {
    const gamedata::LevelData* level = world.levels().data_of(instance.space);
    if (level == nullptr || !level->creature_part().loaded) {
        return;
    }
    std::size_t spawned = 0;
    for (const TenPlayerBoss& boss : bosses) {
        gamedata::LevelBossEncounter encounter;
        encounter.id = boss.id;
        encounter.spawnId = std::string("phase9d-") + boss.id;
        encounter.vitalsId = boss.kind;
        encounter.name = boss.name;
        encounter.role = boss.role;
        encounter.level = boss.level;
        encounter.posX = boss.position.x;
        encounter.posY = boss.position.y;
        encounter.posZ = boss.position.z;
        encounter.triggerRadius = 36.0F;
        encounter.coinRewardCents = boss.coinRewardCents;
        encounter.xpReward = boss.xpReward;
        if (boss.requiresBoss[0] != '\0') {
            encounter.requiresBosses = {boss.requiresBoss};
        }
        const gamedata::CreatureKind* kind = level->creatures().find_kind(boss.kind);
        if (kind != nullptr) {
            encounter.creatureType = kind->creatureType;
            encounter.vitalsCrc = kind->vitalsId;
            if (world.creatures().spawn_member(level->creatures(), *kind, boss.position, 180.0F, 0, instance.id, nullptr,
                                               instance.space) != nullptr) {
                ++spawned;
            }
        }
        instance.bossEncounters.push_back(std::move(encounter));
    }
    instance.content = true;
    log::write("instances: 10-player trial instance %llu (%s): %zu boss encounter(s), %zu boss(es) spawned",
               static_cast<unsigned long long>(instance.id), instance.mode.c_str(), bosses.size(), spawned);
}
} // namespace

bool ExpeditionPuzzles::has_steps(std::string_view level) {
    return level == kGenesisLevel || level == kLazarusLevel || level == kDynastyMode || level == kBarnaclesLevel
           || level == kEmpyreanForgeLevel || level == kTempestLevel || level == kEnneadLevel || level == kSavageDivideLevel
           || level == kGlacialTarnLevel || level == kCatacombsLevel || level == kCatacombsMode || level == kLighthouseLevel || level == kLighthouseMode
           || level == kHiveOfGorgonsLevel || level == kHiveOfGorgonsMode || level == kIsleOfNightLevel || level == kIsleOfNightMode
           || level == kHatcheryTenMode || level == kRuneForgeTenMode;
}

const std::vector<PuzzleStep>& ExpeditionPuzzles::steps_of(std::string_view expedition) {
    if (expedition == "genesis") {
        return genesis_steps();
    }
    if (expedition == "lazarus") {
        return lazarus_steps();
    }
    if (expedition == "dynasty") {
        return dynasty_steps();
    }
    if (expedition == "barnacles") {
        return barnacles_steps();
    }
    if (expedition == "empyrean_forge") {
        return empyrean_forge_steps();
    }
    if (expedition == "tempest") {
        return tempest_steps();
    }
    if (expedition == "ennead") {
        return ennead_steps();
    }
    if (expedition == "savage_divide") {
        return savage_divide_steps();
    }
    if (expedition == "glacial_tarn") {
        return glacial_tarn_steps();
    }
    if (expedition == "lighthouse") {
        return lighthouse_steps();
    }
    if (expedition == "hive_of_gorgons") {
        return hive_of_gorgons_steps();
    }
    if (expedition == "isle_of_night") {
        return isle_of_night_steps();
    }
    if (expedition == "hatchery_10p") {
        return hatchery_ten_steps();
    }
    if (expedition == "rune_forge_10p") {
        return rune_forge_ten_steps();
    }
    return kNoSteps;
}

bool ExpeditionPuzzles::step_done(const ExpeditionPuzzleState& state, std::string_view step) {
    return state.done.count(std::string(step)) > 0;
}

void ExpeditionPuzzles::start(Instance& instance) {
    if (instance.level.level == kGenesisLevel) {
        instance.puzzles.expedition = "genesis";
    } else if (instance.level.level == kLazarusLevel) {
        instance.puzzles.expedition = "lazarus";
    } else if (instance.mode == kDynastyMode || instance.map == kDynastyMode) {
        instance.puzzles.expedition = "dynasty";
    } else if (instance.level.level == kBarnaclesLevel) {
        instance.puzzles.expedition = "barnacles";
    } else if (instance.level.level == kEmpyreanForgeLevel) {
        instance.puzzles.expedition = "empyrean_forge";
    } else if (instance.level.level == kTempestLevel) {
        instance.puzzles.expedition = "tempest";
    } else if (instance.level.level == kEnneadLevel) {
        instance.puzzles.expedition = "ennead";
    } else if (instance.level.level == kSavageDivideLevel) {
        instance.puzzles.expedition = "savage_divide";
    } else if (instance.level.level == kGlacialTarnLevel) {
        instance.puzzles.expedition = "glacial_tarn";
    } else if (instance.level.level == kLighthouseLevel || instance.mode == kLighthouseMode || instance.map == kLighthouseMode) {
        instance.puzzles.expedition = "lighthouse";
    } else if (instance.level.level == kHiveOfGorgonsLevel || instance.mode == kHiveOfGorgonsMode || instance.map == kHiveOfGorgonsMode) {
        instance.puzzles.expedition = "hive_of_gorgons";
    } else if (instance.level.level == kIsleOfNightLevel || instance.mode == kIsleOfNightMode || instance.map == kIsleOfNightMode) {
        instance.puzzles.expedition = "isle_of_night";
    } else if (instance.mode == kHatcheryTenMode || instance.map == kHatcheryTenMode) {
        // Phase 9D: only the 10-player mode of the level (the solo trial TrialSeason02Q12 shares nw_trial_season_02).
        instance.puzzles.expedition = "hatchery_10p";
        spawn_ten_player_bosses(m_world, instance, hatchery_ten_bosses());
    } else if (instance.mode == kRuneForgeTenMode || instance.map == kRuneForgeTenMode) {
        // Phase 9D: only the 10-player mode of the level (the solo trial TrialSeason04Q05 shares nw_trial_season_04).
        instance.puzzles.expedition = "rune_forge_10p";
        spawn_ten_player_bosses(m_world, instance, rune_forge_ten_bosses());
    } else if (instance.level.level == kCatacombsLevel || instance.mode == kCatacombsMode || instance.map == kCatacombsMode) {
        // Phase 6C: the Catacombs run starts with its timer of 30 minutes.
        instance.puzzles.expedition = "catacombs";
        CatacombsRunState& run = instance.puzzles.catacombs;
        run = CatacombsRunState{};
        run.active = true;
        run.started = m_world.clock().now();
        run.durationSeconds = kCatacombsRunSeconds;
        run.ends = run.started + std::chrono::duration_cast<WorldClock::time_point::duration>(std::chrono::duration<double>(kCatacombsRunSeconds));
        log::write("instances: Catacombs run of instance %llu started: %.0f s timer, %zu member(s)",
                   static_cast<unsigned long long>(instance.id), static_cast<double>(run.durationSeconds), instance.members.size());
    } else {
        return;
    }
    log::write("instances: expedition puzzles of instance %llu (%s): %zu steps", static_cast<unsigned long long>(instance.id),
               instance.puzzles.expedition.c_str(), steps_of(instance.puzzles.expedition).size());
}

namespace {

void spawn_wave(World& world, Instance& instance, const PuzzleStep& step, const P& center) {
    if (step.waveKind.empty()) {
        return;
    }
    const gamedata::LevelData* level = world.levels().data_of(instance.space);
    if (level == nullptr || !level->creature_part().loaded) {
        return;
    }
    const gamedata::CreatureKind* kind = level->creatures().find_kind(step.waveKind);
    if (kind == nullptr) {
        return;
    }
    const std::uint32_t count = solo(instance) ? step.waveSolo : step.waveGroup;
    for (std::uint32_t i = 0; i < count; ++i) {
        const float angle = 6.2831853F * static_cast<float>(i) / static_cast<float>(std::max<std::uint32_t>(1, count));
        const P place{center.x + 6.0F * std::cos(angle), center.y + 6.0F * std::sin(angle), center.z};
        if (Entity* made = world.creatures().spawn_member(level->creatures(), *kind, place, 0.0F, 0, instance.id, nullptr, instance.space)) {
            instance.puzzles.waveCreatures.insert(made->id);
        }
    }
    log::write("instances: expedition puzzle wave of instance %llu (%s): %u x %s", static_cast<unsigned long long>(instance.id),
               step.id.c_str(), count, step.waveKind.c_str());
}

P first_member_place(World& world, const Instance& instance, const P& fallback) {
    for (const auto& [characterId, member] : instance.members) {
        if (const Entity* player = world.find_character(characterId)) {
            return player->position;
        }
    }
    return fallback;
}

} // namespace

PuzzleActionResult ExpeditionPuzzles::action(Instance& instance, const std::string& characterId, std::string_view action) {
    PuzzleActionResult result;
    ExpeditionPuzzleState& state = instance.puzzles;
    if (state.expedition.empty()) {
        result.reason = "the instance has no expedition puzzles";
        return result;
    }
    const std::vector<PuzzleStep>& steps = steps_of(state.expedition);
    ++state.actions;
    const std::string act(action);

    // Phase 6C: the Catacombs run (room clears and the voluntary extraction).
    if (state.expedition == "catacombs") {
        CatacombsRunState& run = state.catacombs;
        if (run.ended) {
            result.reason = "the Catacombs run ended";
            return result;
        }
        if (act == "room_clear" || act == "clear_room" || act == "room_cleared") {
            ++run.roomsCleared;
            run.roomClearedCount = run.roomsCleared + run.bossesKilled;
            run.threatTier = 1 + run.roomClearedCount;
            run.rewardMultiplier = 1.0F + 0.25F * static_cast<float>(run.roomClearedCount);
            run.splinteredSouls += kCatacombsRoomSouls;
            result.accepted = true;
            result.step = "room_clear";
            log::write("instances: Catacombs room cleared in instance %llu: depth %u, threat tier %u, reward x%.2f, %u Splintered Souls",
                       static_cast<unsigned long long>(instance.id), run.roomClearedCount, run.threatTier,
                       static_cast<double>(run.rewardMultiplier), run.splinteredSouls);
            return result;
        }
        if (act == "extract" || act == "extraction" || act == "extract_portal") {
            result.accepted = catacombs_extract(instance, false);
            result.step = "extract";
            if (!result.accepted) {
                result.reason = "the Catacombs run ended";
            }
            return result;
        }
        result.reason = "no Catacombs action of this name (room_clear, extract)";
        return result;
    }

    // Garden of Genesis: the Purifying Flame. Any action that is not the carry drops it; it can be picked up again.
    if (state.expedition == "genesis") {
        CarriedFlame& flame = state.flames[characterId];
        if (act == "flame_drop") {
            if (!flame.carried) {
                result.reason = "the player does not carry the Purifying Flame";
                return result;
            }
            flame.carried = false;
            flame.dropped = true;
            if (const Entity* player = m_world.find_character(characterId)) {
                flame.dropPlace = player->position;
            }
            result.accepted = true;
            result.step = "flame_drop";
            return result;
        }
        if (act == "purifying_flame" && flame.dropped && !flame.carried) {
            flame.carried = true;
            flame.dropped = false;
            result.accepted = true;
            result.step = "purifying_flame";
            return result;
        }
        if (act == "brazier" && !flame.carried) {
            result.reason = "the player does not carry the Purifying Flame";
            return result;
        }
        if (flame.carried && act != "brazier" && act != "purifying_flame") {
            flame.carried = false;
            flame.dropped = true;
            if (const Entity* player = m_world.find_character(characterId)) {
                flame.dropPlace = player->position;
            }
        }
        if (act == "boulder_cover") {
            const PuzzleStep* step = find_step(steps, "boulder_cover");
            if (step == nullptr || !needs_done(state, *step)) {
                result.reason = "the boulder cover is not ready";
                return result;
            }
            state.done.insert("boulder_cover");
            state.boulderCover = true;
            result.accepted = true;
            result.step = "boulder_cover";
            return result;
        }
    }

    // Lazarus: Cilla orb and mode switch (repeatable).
    if (state.expedition == "lazarus" && act == "cilla_orb") {
        const PuzzleStep* step = find_step(steps, "cilla_orb");
        if (step == nullptr || !needs_done(state, *step) || state.done.count("cilla") > 0) {
            result.reason = "no orb of Cilla is active";
            return result;
        }
        state.done.insert("cilla_orb");
        state.cillaMagic = true;
        ++state.cillaOrbs;
        result.accepted = true;
        result.step = "cilla_orb";
        return result;
    }

    // Phase 6B (Savage Divide): solo orb carry without soft-locking solo combat.
    if (state.expedition == "savage_divide") {
        if (act == "orb_drop") {
            if (!state.carriedOrb) {
                result.reason = "the player is not carrying an Ancient Orb";
                return result;
            }
            state.carriedOrb = false;
            state.orbSetDown = true;
            result.accepted = true;
            result.step = "orb_drop";
            return result;
        }
        if (act == "orb_carry_1" && state.orbSetDown && !state.carriedOrb) {
            state.carriedOrb = true;
            state.orbSetDown = false;
            result.accepted = true;
            result.step = "orb_carry_1";
            return result;
        }
        if (act == "orb_vessel_1" && !state.carriedOrb) {
            result.reason = "the player is not carrying the Ancient Orb";
            return result;
        }
    }

    // Latch pads: "glyph:<pad>" or "latch:<step>:<pad>".
    if (act.rfind("glyph:", 0) == 0 || act.rfind("latch:", 0) == 0) {
        std::string stepId;
        std::string padId;
        if (act.rfind("glyph:", 0) == 0) {
            padId = act.substr(6);
            for (const PuzzleStep& step : steps) {
                if (step.kind == PuzzleStepKind::latch && state.done.count(step.id) == 0 && needs_done(state, step)) {
                    stepId = step.id;
                    break;
                }
            }
        } else {
            const std::size_t split = act.find(':', 6);
            if (split != std::string::npos) {
                stepId = act.substr(6, split - 6);
                padId = act.substr(split + 1);
            }
        }
        const PuzzleStep* step = find_step(steps, stepId);
        if (step == nullptr || step->kind != PuzzleStepKind::latch) {
            result.reason = "no glyph lock is open";
            return result;
        }
        if (state.done.count(step->id) > 0 || !needs_done(state, *step)) {
            result.reason = "the glyph lock is not open";
            return result;
        }
        const auto pad = std::find_if(step->pads.begin(), step->pads.end(), [&](const PuzzlePad& p) { return p.id == padId; });
        if (pad == step->pads.end()) {
            result.reason = "no glyph pad of this id";
            return result;
        }
        std::set<std::string>& latched = state.latched[step->id];
        result.step = step->id;
        if (!latched.insert(padId).second) {
            result.accepted = true;
            result.reason = "the glyph pad is already latched";
            return result;
        }
        if (state.expedition == "empyrean_forge" && padId == "platform_reveal") {
            state.latchedSymbolVisible = true;
        }
        if (state.expedition == "glacial_tarn" && step->id == "three_platform_doors") {
            state.latchedDoorsOpen = std::min<std::uint32_t>(2U, static_cast<std::uint32_t>(latched.size()));
        }
        const P waveCenter = first_member_place(m_world, instance, pad->position);
        spawn_wave(m_world, instance, *step, waveCenter);
        if (latched.size() >= step->padsNeeded) {
            state.done.insert(step->id);
            latched.clear();
            log::write("instances: expedition puzzle of instance %llu: %s sealed (%u pads latched)",
                       static_cast<unsigned long long>(instance.id), step->id.c_str(), step->padsNeeded);
        }
        result.accepted = true;
        return result;
    }

    // Survival trial: one button starts it.
    std::string stepId = act;
    if (act == "survival_button") {
        stepId = "survival_trial";
    }
    if (act == "flame_pickup") {
        stepId = "purifying_flame";
    }
    const PuzzleStep* step = find_step(steps, stepId);
    if (step == nullptr || step->kind == PuzzleStepKind::boss) {
        result.reason = "no puzzle step of this action";
        return result;
    }
    result.step = step->id;
    if (state.done.count(step->id) > 0) {
        result.reason = "the step is already done";
        return result;
    }
    if (!needs_done(state, *step)) {
        result.reason = "an earlier step is not done";
        return result;
    }
    if (step->kind == PuzzleStepKind::latch) {
        result.reason = "a glyph lock is sealed by its pads (glyph:<pad>)";
        return result;
    }
    if (step->kind == PuzzleStepKind::timer) {
        if (state.timers.count(step->id) > 0) {
            result.accepted = true;
            result.reason = "the step is running";
            return result;
        }
        const auto now = m_world.clock().now();
        state.timers[step->id] = now + std::chrono::duration_cast<WorldClock::time_point::duration>(std::chrono::duration<float>(step->seconds));
        state.waves[step->id] = 1;
        const P center = step->places.empty() ? first_member_place(m_world, instance, P{}) : step->places.front();
        spawn_wave(m_world, instance, *step, center);
        log::write("instances: expedition puzzle of instance %llu: %s started (%.0f s)", static_cast<unsigned long long>(instance.id),
                   step->id.c_str(), static_cast<double>(step->seconds));
        result.accepted = true;
        return result;
    }
    state.done.insert(step->id);
    if (step->id == "purifying_flame") {
        CarriedFlame& flame = state.flames[characterId];
        flame.carried = true;
        flame.dropped = false;
        if (const Entity* player = m_world.find_character(characterId)) {
            flame.foughtAt = player->life.foughtAt;
            flame.interacting = player->interaction.has_value();
        }
    }
    if (step->id == "brazier") {
        state.flames[characterId].carried = false;
    }
    if (state.expedition == "savage_divide") {
        if (step->id == "orb_carry_1") {
            state.carriedOrb = true;
            state.orbSetDown = false;
        } else if (step->id == "orb_vessel_1") {
            state.carriedOrb = false;
            state.orbSetDown = false;
        } else if (step->id == "madhu_secret_rock") {
            state.madhuSecretFound = true;
        }
    }
    if (state.expedition == "glacial_tarn" && step->id == "empyrean_flame") {
        state.empyreanFlameActive = true;
    }
    log::write("instances: expedition puzzle of instance %llu: %s done", static_cast<unsigned long long>(instance.id), step->id.c_str());
    result.accepted = true;
    return result;
}

void ExpeditionPuzzles::tick(Instance& instance) {
    ExpeditionPuzzleState& state = instance.puzzles;
    if (state.expedition.empty() || instance.members.empty()) {
        return;
    }
    // Phase 6C: the 30-minute timer of a Catacombs run. At its end a run that was not extracted ends: the unbanked Splintered Souls are
    // forfeited and the members get a reduced consolation, then they return to the main world.
    if (state.expedition == "catacombs") {
        CatacombsRunState& run = state.catacombs;
        if (run.active && !run.ended && m_world.clock().now() >= run.ends) {
            run.timerExpired = true;
            const std::uint32_t lost = run.splinteredSouls;
            (void)catacombs_extract(instance, true);
            log::write("instances: Catacombs run of instance %llu ended: the 30-minute timer ended, %u unbanked Splintered Souls forfeited",
                       static_cast<unsigned long long>(instance.id), lost);
            std::vector<std::string> members;
            for (const auto& [characterId, member] : instance.members) {
                members.push_back(characterId);
            }
            for (const std::string& characterId : members) {
                (void)m_world.instances().leave(characterId, InstanceLeave::request);
            }
        }
        return;
    }
    const std::vector<PuzzleStep>& steps = steps_of(state.expedition);
    const auto now = m_world.clock().now();

    // Timers (tree defense, survival trial): waves in even intervals, done at the end.
    for (const PuzzleStep& step : steps) {
        auto timer = state.timers.find(step.id);
        if (timer == state.timers.end()) {
            continue;
        }
        const std::uint32_t waves = std::max<std::uint32_t>(1, solo(instance) ? step.wavesSolo : step.wavesGroup);
        const auto total = std::chrono::duration<float>(step.seconds);
        const auto start = timer->second - std::chrono::duration_cast<WorldClock::time_point::duration>(total);
        const float elapsed = std::chrono::duration<float>(now - start).count();
        const std::uint32_t due = std::min<std::uint32_t>(waves, 1 + static_cast<std::uint32_t>(elapsed / (step.seconds / static_cast<float>(waves))));
        while (state.waves[step.id] < due && now < timer->second) {
            ++state.waves[step.id];
            spawn_wave(m_world, instance, step, step.places.empty() ? P{} : step.places.front());
        }
        if (now >= timer->second) {
            state.timers.erase(timer);
            state.done.insert(step.id);
            log::write("instances: expedition puzzle of instance %llu: %s done (%u waves)", static_cast<unsigned long long>(instance.id),
                       step.id.c_str(), waves);
        }
    }

    // Places: a member near the object of an open step does its action.
    for (const auto& [characterId, member] : instance.members) {
        Entity* player = m_world.find_character(characterId);
        if (player == nullptr || player->space != instance.space || player->life.dead) {
            continue;
        }
        if (state.expedition == "genesis") {
            CarriedFlame& flame = state.flames[characterId];
            if (flame.carried) {
                const bool fought = player->life.foughtAt.has_value() && (!flame.foughtAt || *player->life.foughtAt > *flame.foughtAt);
                const bool interacting = player->interaction.has_value() && !flame.interacting;
                if (fought || interacting) {
                    flame.carried = false;
                    flame.dropped = true;
                    flame.dropPlace = player->position;
                    log::write("instances: character %s dropped the Purifying Flame (an action while carrying)", characterId.c_str());
                }
            }
            flame.foughtAt = player->life.foughtAt;
            flame.interacting = player->interaction.has_value();
            if (flame.dropped && !flame.carried && distance2d(player->position, flame.dropPlace) <= 3.0F) {
                flame.carried = true;
                flame.dropped = false;
            }
        }
        for (const PuzzleStep& step : steps) {
            if (state.done.count(step.id) > 0 || !needs_done(state, step) || step.kind == PuzzleStepKind::boss) {
                continue;
            }
            if (step.kind == PuzzleStepKind::latch) {
                for (const PuzzlePad& pad : step.pads) {
                    if (distance2d(player->position, pad.position) <= 2.5F && std::fabs(player->position.z - pad.position.z) <= 4.0F) {
                        if (state.latched[step.id].count(pad.id) == 0) {
                            (void)action(instance, characterId, "latch:" + step.id + ":" + pad.id);
                        }
                        break;
                    }
                }
                continue;
            }
            if (step.id == "boulder_cover") {
                continue; // a cover check, not a progression step: only by the action
            }
            bool near = false;
            for (const P& place : step.places) {
                if (distance2d(player->position, place) <= step.radius && std::fabs(player->position.z - place.z) <= 6.0F) {
                    near = true;
                    break;
                }
            }
            if (!near) {
                continue;
            }
            if (step.id == "brazier" && !state.flames[characterId].carried) {
                continue;
            }
            if (step.id == "purifying_flame" && state.done.count("purifying_flame") > 0) {
                continue;
            }
            (void)action(instance, characterId, step.id);
        }
    }

    if (state.expedition == "genesis") {
        for (const auto& [id, entity] : m_world.entities()) {
            if (entity.space == instance.space && entity.kind == EntityKind::creature && entity.creature.kind != nullptr
                && entity.creature.kind->id == "Bog_Monster") {
                observe_marl(instance, entity.id, entity.vitals.health, entity.vitals.healthMax, entity.creature.dead);
                break;
            }
        }
    }
}

void ExpeditionPuzzles::observe_marl(Instance& instance, EntityId boss, float health, float healthMax, bool dead) {
    ExpeditionPuzzleState& state = instance.puzzles;
    if (state.expedition != "genesis" || state.done.count("taxodius") == 0 || state.done.count("alluvium_marl") > 0 || dead) {
        return;
    }
    const auto now = m_world.clock().now();
    EndOfLifeState& eol = state.endOfLife;
    if (eol.boss != boss) {
        eol = EndOfLifeState{};
        eol.boss = boss;
        eol.healthMax = healthMax > 0.0F ? healthMax : health;
    }
    const float fraction = eol.healthMax > 0.0F ? health / eol.healthMax : 1.0F;
    if (eol.active) {
        const float lost = std::max(0.0F, eol.lastHealth - health);
        eol.stagger += lost;
        if (eol.stagger >= eol.threshold) {
            eol.active = false;
            ++eol.broken;
            log::write("instances: End of Life of Alluvium Marl broken in instance %llu (%.0f/%.0f)",
                       static_cast<unsigned long long>(instance.id), static_cast<double>(eol.stagger), static_cast<double>(eol.threshold));
        } else if (now >= eol.ends) {
            eol.active = false;
            ++eol.failed;
            log::write("instances: End of Life of Alluvium Marl was not broken in instance %llu", static_cast<unsigned long long>(instance.id));
        }
    } else if ((fraction <= 0.66F && !eol.threshold66) || (fraction <= 0.33F && !eol.threshold33 && eol.threshold66)) {
        if (fraction <= 0.66F && !eol.threshold66) {
            eol.threshold66 = true;
        } else {
            eol.threshold33 = true;
        }
        eol.active = true;
        eol.stagger = 0.0F;
        eol.threshold = eol.healthMax * (solo(instance) ? kEolSoloFraction : kEolGroupFraction);
        eol.ends = now + std::chrono::duration_cast<WorldClock::time_point::duration>(std::chrono::duration<float>(kEolSeconds));
        ++eol.started;
    }
    eol.lastHealth = health;
}

namespace {

const PuzzleStep* boss_step(const std::vector<PuzzleStep>& steps, const std::string& bossId) {
    for (const PuzzleStep& step : steps) {
        if (step.kind == PuzzleStepKind::boss && step.boss == bossId) {
            return &step;
        }
    }
    return nullptr;
}

bool boss_ready(const Instance& instance, const PuzzleStep& step) {
    if (!needs_done(instance.puzzles, step)) {
        return false;
    }
    for (const gamedata::LevelBossEncounter& boss : instance.bossEncounters) {
        if (boss.id == step.boss) {
            for (const std::string& required : boss.requiresBosses) {
                if (instance.defeatedBosses.count(required) == 0) {
                    return false;
                }
            }
        }
    }
    return true;
}

} // namespace

bool ExpeditionPuzzles::boss_died(Instance& instance, const std::string& bossId) {
    ExpeditionPuzzleState& state = instance.puzzles;
    if (state.expedition.empty()) {
        return true;
    }
    const PuzzleStep* step = boss_step(steps_of(state.expedition), bossId);
    if (step == nullptr) {
        return true;
    }
    if (!boss_ready(instance, *step)) {
        state.pendingBosses.insert(bossId);
        log::write("instances: expedition boss %s of instance %llu died before its steps were done: credited later", bossId.c_str(),
                   static_cast<unsigned long long>(instance.id));
        return false;
    }
    // Phase 6B (The Ennead): Anpu & Heru duo solo-friendly sync window (120 s solo, 15 s group).
    if (state.expedition == "ennead" && (bossId == "anpu" || bossId == "heru")) {
        const auto now = m_world.clock().now();
        const float window = solo(instance) ? kEnneadDuoSoloWindowSeconds : kEnneadDuoGroupWindowSeconds;
        if (!state.duoFirstKillAt.has_value()) {
            state.duoFirstBoss = bossId;
            state.duoFirstKillAt = now;
            state.duoWindowSeconds = window;
        } else if (state.duoFirstBoss != bossId) {
            const float elapsed = std::chrono::duration<float>(now - *state.duoFirstKillAt).count();
            if (elapsed <= state.duoWindowSeconds) {
                state.duoSynced = true;
            } else {
                state.duoFirstBoss = bossId;
                state.duoFirstKillAt = now;
                state.duoWindowSeconds = window;
                // Code review of Phase 5-6: the earlier duo boss is already dead and does not come back, so refusing this kill would
                // leave the run with no way to credit it. The late kill is credited as the new first kill of the window instead.
                log::write("instances: Ennead duo window expired (%.1f s > %.1f s) for instance %llu: %s counts as the new first kill",
                           static_cast<double>(elapsed), static_cast<double>(window),
                           static_cast<unsigned long long>(instance.id), bossId.c_str());
            }
        }
    }
    state.done.insert(step->id);
    return true;
}

std::vector<std::string> ExpeditionPuzzles::take_ready_bosses(Instance& instance) {
    std::vector<std::string> ready;
    ExpeditionPuzzleState& state = instance.puzzles;
    if (state.expedition.empty()) {
        return ready;
    }
    bool again = true;
    while (again) {
        again = false;
        for (const std::string& bossId : std::vector<std::string>(state.pendingBosses.begin(), state.pendingBosses.end())) {
            const PuzzleStep* step = boss_step(steps_of(state.expedition), bossId);
            if (step != nullptr && boss_ready(instance, *step)) {
                state.pendingBosses.erase(bossId);
                state.done.insert(step->id);
                ready.push_back(bossId);
                again = true;
            }
        }
    }
    return ready;
}


bool ExpeditionPuzzles::catacombs_extract(Instance& instance, bool consolation) {
    ExpeditionPuzzleState& state = instance.puzzles;
    if (state.expedition != "catacombs") {
        return false;
    }
    CatacombsRunState& run = state.catacombs;
    if (!run.active || run.ended) {
        return false;
    }
    const float fraction = consolation ? kCatacombsConsolationFraction : 1.0F;
    const double baseCoin = static_cast<double>(kCatacombsBaseCoinCents + kCatacombsCoinPerDepthCents * run.roomClearedCount)
                            * static_cast<double>(run.rewardMultiplier) * static_cast<double>(fraction);
    const double baseXp = static_cast<double>(kCatacombsBaseXp + kCatacombsXpPerDepth * run.roomClearedCount)
                          * static_cast<double>(run.rewardMultiplier) * static_cast<double>(fraction);
    const SoloTuning& tuning = m_world.solo_tuning();
    const std::uint64_t coin = scale_solo_amount(static_cast<std::uint64_t>(std::llround(baseCoin)), tuning.coinMultiplier, kWalletLimit);
    const std::uint32_t xp = static_cast<std::uint32_t>(std::llround(baseXp));
    for (const auto& [characterId, member] : instance.members) {
        if (Entity* player = m_world.find_character(characterId)) {
            if (coin > 0) {
                const std::uint64_t nextCoin = std::min<std::uint64_t>(kWalletLimit, player->wallet.coin + coin);
                (void)m_world.inventory().set_coin(characterId, nextCoin);
            }
            if (xp > 0) {
                // Progress::add_experience applies the SoloTuning character XP multiplier.
                (void)m_world.progress().add_experience(characterId, xp, true);
            }
        }
    }
    if (consolation) {
        run.splinteredSouls = 0;
    } else {
        run.bankedSouls += run.splinteredSouls;
        run.splinteredSouls = 0;
        run.extracted = true;
    }
    run.ended = true;
    run.coinPaid = coin;
    run.xpPaid = xp;
    instance.expeditionCompleted = !consolation || instance.expeditionCompleted;
    instance.succeeded = true;
    if (instance.expeditionCompleted) {
        // Phase 21Q: TaskCompleteDungeon looks again for the members of the completed expedition.
        for (const auto& [memberId, member] : instance.members) {
            if (Entity* character = m_world.find_character(memberId); character != nullptr) {
                m_world.quests().mode_changed(*character);
            }
        }
    }
    log::write("instances: Catacombs run of instance %llu %s: depth %u, reward x%.2f, %u Splintered Souls banked, %llu coin cents and %u XP "
               "for each member",
               static_cast<unsigned long long>(instance.id), consolation ? "ended by its timer (consolation)" : "extracted",
               run.roomClearedCount, static_cast<double>(run.rewardMultiplier), run.bankedSouls,
               static_cast<unsigned long long>(coin), xp);
    return true;
}

void ExpeditionPuzzles::catacombs_boss_killed(Instance& instance) {
    CatacombsRunState& run = instance.puzzles.catacombs;
    if (instance.puzzles.expedition != "catacombs" || !run.active || run.ended) {
        return;
    }
    ++run.bossesKilled;
    run.roomClearedCount = run.roomsCleared + run.bossesKilled;
    run.threatTier = 1 + run.roomClearedCount;
    run.rewardMultiplier = 1.0F + 0.25F * static_cast<float>(run.roomClearedCount);
    run.splinteredSouls += kCatacombsBossSouls;
    log::write("instances: Catacombs boss kill in instance %llu: depth %u, threat tier %u, reward x%.2f, %u Splintered Souls",
               static_cast<unsigned long long>(instance.id), run.roomClearedCount, run.threatTier,
               static_cast<double>(run.rewardMultiplier), run.splinteredSouls);
}

} // namespace soulwarden::backend::world

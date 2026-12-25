#include "gamedata/territory_data.h"

#include <fstream>

#include <nlohmann/json.hpp>

namespace soulwarden::backend::gamedata {

void TerritoryData::rebuild_indexes() {
    m_settlementById.clear();
    m_stationById.clear();
    m_buffById.clear();
    m_templateById.clear();
    for (std::size_t i = 0; i < m_settlements.size(); ++i) {
        m_settlementById[m_settlements[i].id] = i;
    }
    for (std::size_t i = 0; i < m_stations.size(); ++i) {
        m_stationById[m_stations[i].id] = i;
    }
    for (std::size_t i = 0; i < m_lifestyleBuffs.size(); ++i) {
        m_buffById[m_lifestyleBuffs[i].id] = i;
    }
    for (std::size_t i = 0; i < m_missionTemplates.size(); ++i) {
        m_templateById[m_missionTemplates[i].id] = i;
    }
}

bool TerritoryData::load(const std::string& path) {
    m_loaded = false;
    m_error.clear();
    m_settlements.clear();
    m_stations.clear();
    m_lifestyleBuffs.clear();
    m_missionTemplates.clear();

    std::ifstream in(path);
    if (!in) {
        m_error = "cannot open file";
        return false;
    }

    nlohmann::json root;
    try {
        in >> root;
    } catch (const std::exception& ex) {
        m_error = std::string("invalid JSON: ") + ex.what();
        return false;
    }

    if (!root.is_object() || root.value("format", "") != "soulwarden-territory-v1") {
        m_error = "unexpected territory-data format";
        return false;
    }

    if (root.contains("settlements") && root["settlements"].is_array()) {
        for (const auto& entry : root["settlements"]) {
            TerritorySettlementRow row;
            row.id = entry.value("id", 0U);
            row.name = entry.value("name", "");
            row.slug = entry.value("slug", "");
            if (row.id != 0 && !row.name.empty()) {
                m_settlements.push_back(std::move(row));
            }
        }
    }

    if (root.contains("stations") && root["stations"].is_array()) {
        for (const auto& entry : root["stations"]) {
            TerritoryStationRow row;
            row.id = entry.value("id", "");
            row.name = entry.value("name", "");
            row.stationType = entry.value("stationType", "crafting");
            row.projectCategory = entry.value("projectCategory", "");
            row.minTier = entry.value("minTier", 2U);
            row.maxTier = entry.value("maxTier", 5U);
            row.defaultTier = entry.value("defaultTier", 5U);
            if (!row.id.empty()) {
                m_stations.push_back(std::move(row));
            }
        }
    }

    if (root.contains("lifestyleBuffs") && root["lifestyleBuffs"].is_array()) {
        for (const auto& entry : root["lifestyleBuffs"]) {
            LifestyleBuffRow row;
            row.id = entry.value("id", "");
            row.name = entry.value("name", "");
            row.category = entry.value("category", "gathering");
            row.description = entry.value("description", "");
            row.projectId = entry.value("projectId", "");
            row.projectCrc = entry.value("projectCrc", 0U);
            row.statusEffectId = entry.value("statusEffectId", "");
            row.durationSeconds = entry.value("durationSeconds", kLifestyleBuffDurationSeconds);
            row.craftingGsBonus = entry.value("craftingGsBonus", 0U);
            row.percentBonus = entry.value("percentBonus", 0.0);
            if (!row.id.empty()) {
                m_lifestyleBuffs.push_back(std::move(row));
            }
        }
    }

    if (root.contains("missionTemplates") && root["missionTemplates"].is_array()) {
        for (const auto& entry : root["missionTemplates"]) {
            TownProjectTemplateRow row;
            row.id = entry.value("id", "");
            row.title = entry.value("title", "");
            row.category = entry.value("category", "");
            row.objectiveText = entry.value("objectiveText", "");
            row.targetCount = entry.value("targetCount", 1U);
            row.xpReward = entry.value("xpReward", 0ULL);
            row.standingReward = entry.value("standingReward", 0ULL);
            row.coinReward = entry.value("coinReward", 0ULL);
            if (!row.id.empty()) {
                m_missionTemplates.push_back(std::move(row));
            }
        }
    }

    rebuild_indexes();
    m_loaded = !m_settlements.empty() && !m_stations.empty() && !m_lifestyleBuffs.empty();
    if (!m_loaded) {
        m_error = "empty territory catalog";
    }
    return m_loaded;
}

const TerritoryData& TerritoryData::defaults() {
    static const TerritoryData kDefaults = []() {
        TerritoryData d;
        d.m_settlements = {
            {2, "Brightwood", "brightwood"},
            {4, "Everfall", "everfall"},
            {5, "Reekwater", "reekwater"},
            {6, "Windsward", "windsward"},
            {8, "Ebonscale Reach", "ebonscale_reach"},
            {10, "Cutlass Keys", "cutlass_keys"},
            {11, "Mourningdale", "mourningdale"},
            {12, "Monarch's Bluffs", "monarchs_bluffs"},
            {13, "Weaver's Fen", "weavers_fen"},
            {14, "Edengrove", "edengrove"},
            {15, "Restless Shore", "restless_shore"},
            {16, "Brimstone Sands", "brimstone_sands"},
            {17, "Nighthaven", "nighthaven"},
        };
        d.m_stations = {
            {"forge", "Forge", "crafting", "Blacksmithing", 2, 5, 5},
            {"outfitting", "Outfitting Station", "crafting", "Outfitting", 2, 5, 5},
            {"workshop", "Workshop", "crafting", "Engineering", 2, 5, 5},
            {"arcana", "Arcana Repository", "crafting", "Alchemy", 2, 5, 5},
            {"kitchen", "Kitchen", "crafting", "Cooking", 2, 5, 5},
            {"stonecutting", "Stonecutting Table", "refining", "Masonry", 2, 5, 5},
            {"smelter", "Smelter", "refining", "Smelting", 2, 5, 5},
            {"loom", "Loom", "refining", "Weaving", 2, 5, 5},
            {"tannery", "Tannery", "refining", "Tanning", 2, 5, 5},
            {"woodshop", "Woodshop", "refining", "Carpentry", 2, 5, 5},
        };
        d.m_lifestyleBuffs = {
            {"armorer_inspiration", "Armorer's Inspiration", "crafting_gs", "+5 Minimum GS when crafting Armor",
             "OutfittersInspirationProjectId", 4281938261U, "OutfittersInspirationLSB", kLifestyleBuffDurationSeconds, 5, 0.0},
            {"weaponsmith_temperament", "Weaponsmith's Temperament", "crafting_gs", "+5 Minimum GS when crafting Weapons",
             "BlacksmithTemperamentProjectId", 1767656898U, "BlacksmithTemperamentLSB", kLifestyleBuffDurationSeconds, 5, 0.0},
            {"arcanist_wisdom", "Arcanist's Wisdom", "crafting_gs", "+5 Minimum GS when crafting Arcana",
             "ArcaneWisdomProjectId", 1660338562U, "ArcaneWisdomLSB", kLifestyleBuffDurationSeconds, 5, 0.0},
            {"engineer_patience", "Engineer's Patience", "crafting_gs", "+5 Minimum GS when crafting Engineering",
             "EngineersPatienceProjectId", 844280886U, "EngineersPatienceLSB", kLifestyleBuffDurationSeconds, 5, 0.0},
            {"chef_techniques", "Chef's Secret Techniques", "crafting_gs", "+5 Minimum GS when crafting Cooking / Bonus Food",
             "ChefsPassionProjectId", 1929839827U, "ChefsPassionLSB", kLifestyleBuffDurationSeconds, 5, 0.0},
            {"healthy_toast", "Healthy Toast", "combat", "+10% Max Health",
             "ArcaneBlessingProjectId", 3344018718U, "ArcaneBlessingLSB", kLifestyleBuffDurationSeconds, 0, 0.10},
            {"hale_and_hearty", "Hale and Hearty", "combat", "+10% Max Stamina / Combat Stamina",
             "HaleandHeartyProjectId", 0U, "HaleandHeartyLSB", kLifestyleBuffDurationSeconds, 0, 0.10},
            {"miners_resolve", "Miner's Resolve", "gathering", "+10% Mining Yield",
             "MinersResolveProjectId", 3702925108U, "MinersResolveLSB", kLifestyleBuffDurationSeconds, 0, 0.10},
            {"lumberjacks_spirit", "Lumberjack's Spirit", "gathering", "+10% Logging Yield",
             "LumberJackSpiritProjectId", 1268736313U, "LumberJackSpiritLSB", kLifestyleBuffDurationSeconds, 0, 0.10},
            {"harvesters_blessing", "Harvester's Blessing", "gathering", "+10% Harvesting Yield",
             "FarmersHarvestProjectId", 2709415009U, "FarmersHarvestLSB", kLifestyleBuffDurationSeconds, 0, 0.10},
            {"hunters_precision", "Hunter's Precision", "gathering", "+10% Skinning Yield",
             "HuntersBountyProjectId", 434658486U, "HuntersBountyLSB", kLifestyleBuffDurationSeconds, 0, 0.10},
            {"fishermans_fortune", "Fisherman's Fortune", "gathering", "+10% Fishing Luck",
             "FishermansFortuneProjectId", 0U, "FishermandFortuneLSB", kLifestyleBuffDurationSeconds, 0, 0.10},
        };
        d.m_missionTemplates = {
            {"tp_armaments_iron_weapons", "Armaments: Forge Iron Weaponry", "Crafting/Armaments",
             "Deliver 10 Iron Armaments to the Town Project Board", 10, 1450, 350, 2500},
            {"tp_armaments_steel_armor", "Armaments: Reinforce Garrison Armor", "Crafting/Armaments",
             "Deliver 8 Steel Armor Plates to the Town Project Board", 8, 2100, 500, 3800},
            {"tp_armaments_arcane_staves", "Armaments: Arcane Defense Stockpile", "Crafting/Armaments",
             "Deliver 6 Arcane Focuses to the Town Project Board", 6, 1850, 425, 3200},
            {"tp_provisioning_travel_rations", "Provisioning: Settlement Travel Rations", "Provisioning/Cooking",
             "Supply 15 Travel Rations to the Settlement Quartermaster", 15, 1200, 300, 2000},
            {"tp_provisioning_hearty_meals", "Provisioning: Garrison Feast Supplies", "Provisioning/Cooking",
             "Supply 10 Hearty Meals to the Town Hall Kitchen", 10, 1750, 400, 3000},
            {"tp_provisioning_healing_potions", "Provisioning: Infused Health Potions", "Provisioning/Cooking",
             "Deliver 12 Health Potions for the Settlement Infirmary", 12, 1950, 450, 3500},
            {"tp_refining_timber_lumber", "Refining: Timber & Lumber Shipment", "Refining/Materials",
             "Deliver 25 Timber to upgrade settlement fortifications", 25, 1350, 325, 2200},
            {"tp_refining_coarse_leather", "Refining: Coarse Leather Bundles", "Refining/Materials",
             "Deliver 25 Coarse Leather to the Settlement Tannery", 25, 1400, 325, 2300},
            {"tp_refining_stone_blocks", "Refining: Masonry Stone Blocks", "Refining/Materials",
             "Deliver 20 Stone Blocks for Town Hall repairs", 20, 1600, 375, 2700},
            {"tp_cull_corrupted_scouts", "Cull: Clear Corrupted Scouts", "Exploration/Cull",
             "Defeat 12 Corrupted Scouts threatening territory roads", 12, 2200, 525, 4000},
            {"tp_cull_wildlife_predators", "Cull: Thin Territory Predators", "Exploration/Cull",
             "Defeat 10 Wolves or Boars near settlement outskirts", 10, 1650, 375, 2800},
            {"tp_explore_supply_caches", "Exploration: Survey Territory Supply Caches", "Exploration/Cull",
             "Inspect 5 Territory Landmarks and Supply Caches", 5, 1900, 450, 3400},
        };
        d.rebuild_indexes();
        d.m_loaded = true;
        return d;
    }();
    return kDefaults;
}

const TerritorySettlementRow* TerritoryData::find_settlement(std::uint32_t territoryId) const {
    const auto it = m_settlementById.find(territoryId);
    return it == m_settlementById.end() ? nullptr : &m_settlements[it->second];
}

const TerritoryStationRow* TerritoryData::find_station(std::string_view stationId) const {
    const auto it = m_stationById.find(std::string(stationId));
    return it == m_stationById.end() ? nullptr : &m_stations[it->second];
}

const LifestyleBuffRow* TerritoryData::find_buff(std::string_view buffId) const {
    const auto it = m_buffById.find(std::string(buffId));
    return it == m_buffById.end() ? nullptr : &m_lifestyleBuffs[it->second];
}

const TownProjectTemplateRow* TerritoryData::find_template(std::string_view templateId) const {
    const auto it = m_templateById.find(std::string(templateId));
    return it == m_templateById.end() ? nullptr : &m_missionTemplates[it->second];
}

} // namespace soulwarden::backend::gamedata

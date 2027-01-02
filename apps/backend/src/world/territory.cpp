#include "world/territory.h"

#include <algorithm>
#include <ctime>
#include <map>
#include <set>
#include <unordered_map>

#include "gamedata/mission_data.h"
#include "world/inventory.h"
#include "world/missions.h"
#include "world/progress.h"
#include "world/skills.h"
#include "world/solo_tuning.h"
#include "world/world.h"

namespace soulwarden::backend::world {

const char* territory_error_text(TerritoryError error) {
    switch (error) {
        case TerritoryError::none: return "ok";
        case TerritoryError::unknownSettlement: return "unknown settlement";
        case TerritoryError::unknownStation: return "unknown station";
        case TerritoryError::badStationTier: return "station tier must be between 2 and 5";
        case TerritoryError::unknownBuff: return "unknown lifestyle buff";
        case TerritoryError::unknownCharacter: return "unknown character";
        case TerritoryError::missionNotFound: return "town project mission not found";
        case TerritoryError::missionWrongState: return "mission is not in the required state";
        case TerritoryError::missionNotReady: return "mission objective is not yet complete";
        case TerritoryError::badDelta: return "progress delta must be at least 1";
        case TerritoryError::badTerritoryLevel: return "territory level must be between 0 and 10";
        case TerritoryError::storeFailed: return "database storage error";
    }
    return "unknown territory error";
}

TerritorySystem::TerritorySystem(World& world, state::Store& store, const gamedata::TerritoryData* data)
    : m_world(world), m_store(store), m_data(data) {}

const gamedata::TerritoryData& TerritorySystem::catalog() const {
    if (m_data != nullptr && m_data->loaded()) {
        return *m_data;
    }
    return gamedata::TerritoryData::defaults();
}

std::uint64_t TerritorySystem::current_epoch_seconds() {
    const std::time_t now = std::time(nullptr);
    return now > 0 ? static_cast<std::uint64_t>(now) : 0ULL;
}

bool TerritorySystem::character_exists(const std::string& characterId) const {
    if (characterId.empty()) {
        return false;
    }
    if (m_world.find_character(characterId) != nullptr) {
        return true;
    }
    return m_store.find_character(characterId).has_value();
}

std::uint64_t TerritorySystem::current_coin(const std::string& characterId) const {
    if (const Entity* entity = m_world.find_character(characterId); entity != nullptr) {
        return entity->wallet.coin;
    }
    return m_store.currency(characterId, state::kCurrencyCoin);
}

TerritoryOpResult TerritorySystem::set_station_tier(std::uint32_t territoryId,
                                                    std::string_view stationId,
                                                    std::uint32_t tier) {
    TerritoryOpResult res;
    const auto& cat = catalog();
    if (cat.find_settlement(territoryId) == nullptr) {
        res.error = TerritoryError::unknownSettlement;
        return res;
    }
    const auto* st = cat.find_station(stationId);
    if (st == nullptr) {
        res.error = TerritoryError::unknownStation;
        return res;
    }
    if (tier < st->minTier || tier > st->maxTier) {
        res.error = TerritoryError::badStationTier;
        return res;
    }
    state::SettlementStationRow row;
    row.territoryId = territoryId;
    row.stationId = st->id;
    row.tier = tier;
    row.updatedAt = state::now_iso8601();
    if (!m_store.upsert_settlement_station(row)) {
        res.error = TerritoryError::storeFailed;
        return res;
    }
    res.affectedCount = 1;
    return res;
}

std::uint32_t TerritorySystem::station_tier(std::uint32_t territoryId, std::string_view stationId) const {
    const auto& cat = catalog();
    const auto* st = cat.find_station(stationId);
    const std::uint32_t defTier = st != nullptr ? st->defaultTier : 5U;
    const auto rows = m_store.list_settlement_stations(territoryId);
    for (const auto& r : rows) {
        if (r.stationId == stationId) {
            return r.tier;
        }
    }
    return defTier;
}

TerritoryOpResult TerritorySystem::activate_buff(std::uint32_t territoryId,
                                                 std::string_view buffId,
                                                 bool allSettlements,
                                                 std::optional<std::uint64_t> nowEpoch) {
    TerritoryOpResult res;
    const auto& cat = catalog();
    const auto* buff = cat.find_buff(buffId);
    if (buff == nullptr) {
        res.error = TerritoryError::unknownBuff;
        return res;
    }
    const bool applyAll = allSettlements || territoryId == 0;
    std::vector<std::uint32_t> targets;
    if (applyAll) {
        for (const auto& s : cat.settlements()) {
            targets.push_back(s.id);
        }
    } else {
        if (cat.find_settlement(territoryId) == nullptr) {
            res.error = TerritoryError::unknownSettlement;
            return res;
        }
        targets.push_back(territoryId);
    }

    const std::uint64_t now = nowEpoch.value_or(current_epoch_seconds());
    const std::uint64_t duration = buff->durationSeconds > 0 ? buff->durationSeconds : gamedata::kLifestyleBuffDurationSeconds;
    for (std::uint32_t tid : targets) {
        state::SettlementLifestyleBuffRow row;
        row.territoryId = tid;
        row.buffId = buff->id;
        row.active = true;
        row.activatedAt = now;
        row.expiresAt = now + duration;
        if (!m_store.upsert_settlement_lifestyle_buff(row)) {
            res.error = TerritoryError::storeFailed;
            return res;
        }
        ++res.affectedCount;
    }
    return res;
}

TerritoryOpResult TerritorySystem::deactivate_buff(std::uint32_t territoryId,
                                                   std::string_view buffId,
                                                   bool allSettlements) {
    TerritoryOpResult res;
    const auto& cat = catalog();
    const auto* buff = cat.find_buff(buffId);
    if (buff == nullptr) {
        res.error = TerritoryError::unknownBuff;
        return res;
    }
    const bool applyAll = allSettlements || territoryId == 0;
    std::vector<std::uint32_t> targets;
    if (applyAll) {
        for (const auto& s : cat.settlements()) {
            targets.push_back(s.id);
        }
    } else {
        if (cat.find_settlement(territoryId) == nullptr) {
            res.error = TerritoryError::unknownSettlement;
            return res;
        }
        targets.push_back(territoryId);
    }

    for (std::uint32_t tid : targets) {
        state::SettlementLifestyleBuffRow row;
        row.territoryId = tid;
        row.buffId = buff->id;
        row.active = false;
        row.activatedAt = 0;
        row.expiresAt = 0;
        if (!m_store.upsert_settlement_lifestyle_buff(row)) {
            res.error = TerritoryError::storeFailed;
            return res;
        }
        ++res.affectedCount;
    }
    return res;
}

TerritoryOpResult TerritorySystem::renew_all_buffs(std::uint32_t territoryId,
                                                   std::string_view preset,
                                                   bool allSettlements,
                                                   std::optional<std::uint64_t> nowEpoch) {
    TerritoryOpResult res;
    const auto& cat = catalog();
    const bool applyAll = allSettlements || territoryId == 0;
    std::vector<std::uint32_t> targets;
    if (applyAll) {
        for (const auto& s : cat.settlements()) {
            targets.push_back(s.id);
        }
    } else {
        if (cat.find_settlement(territoryId) == nullptr) {
            res.error = TerritoryError::unknownSettlement;
            return res;
        }
        targets.push_back(territoryId);
    }

    const std::uint64_t now = nowEpoch.value_or(current_epoch_seconds());

    if (preset == "crafting_gs" || preset == "all") {
        for (std::uint32_t tid : targets) {
            for (const auto& b : cat.lifestyle_buffs()) {
                if (preset == "crafting_gs" && b.category != "crafting_gs") {
                    continue;
                }
                state::SettlementLifestyleBuffRow row;
                row.territoryId = tid;
                row.buffId = b.id;
                row.active = true;
                row.activatedAt = now;
                row.expiresAt = now + (b.durationSeconds > 0 ? b.durationSeconds : gamedata::kLifestyleBuffDurationSeconds);
                if (!m_store.upsert_settlement_lifestyle_buff(row)) {
                    res.error = TerritoryError::storeFailed;
                    return res;
                }
                ++res.affectedCount;
            }
        }
        return res;
    }

    // Default: renew all currently active (non-expired) buffs in the target settlement(s) by +3 days.
    const auto existing = applyAll
        ? m_store.list_settlement_lifestyle_buffs(std::nullopt)
        : m_store.list_settlement_lifestyle_buffs(territoryId);
    for (const auto& r : existing) {
        if (!r.active || (r.expiresAt > 0 && now >= r.expiresAt)) {
            continue;
        }
        const auto* b = cat.find_buff(r.buffId);
        const std::uint64_t dur = (b != nullptr && b->durationSeconds > 0)
            ? b->durationSeconds
            : gamedata::kLifestyleBuffDurationSeconds;
        state::SettlementLifestyleBuffRow updated = r;
        updated.active = true;
        updated.activatedAt = now;
        updated.expiresAt = now + dur;
        if (!m_store.upsert_settlement_lifestyle_buff(updated)) {
            res.error = TerritoryError::storeFailed;
            return res;
        }
        ++res.affectedCount;
    }
    return res;
}

std::vector<state::SettlementLifestyleBuffRow> TerritorySystem::active_buffs(
    std::optional<std::uint32_t> territoryId,
    std::optional<std::uint64_t> nowEpoch) const {
    const std::uint64_t now = nowEpoch.value_or(current_epoch_seconds());
    const auto rows = m_store.list_settlement_lifestyle_buffs(territoryId);
    std::vector<state::SettlementLifestyleBuffRow> out;
    out.reserve(rows.size());
    for (const auto& r : rows) {
        if (r.active && (r.expiresAt == 0 || now < r.expiresAt)) {
            out.push_back(r);
        }
    }
    return out;
}

std::uint32_t TerritorySystem::active_crafting_gs_bonus(std::uint32_t territoryId,
                                                        std::string_view buffId,
                                                        std::optional<std::uint64_t> nowEpoch) const {
    const auto* buff = catalog().find_buff(buffId);
    if (buff == nullptr || buff->craftingGsBonus == 0) {
        return 0;
    }
    const auto rows = active_buffs(territoryId, nowEpoch);
    for (const auto& r : rows) {
        if (r.buffId == buffId) {
            return buff->craftingGsBonus;
        }
    }
    return 0;
}

TerritoryOpResult TerritorySystem::refresh_board(std::uint32_t territoryId, std::string_view characterId) {
    TerritoryOpResult res;
    const auto& cat = catalog();
    if (cat.find_settlement(territoryId) == nullptr) {
        res.error = TerritoryError::unknownSettlement;
        return res;
    }
    const std::optional<std::string_view> charFilter =
        characterId.empty() ? std::optional<std::string_view>(std::string_view(""))
                            : std::optional<std::string_view>(characterId);
    if (!m_store.delete_available_town_project_missions(territoryId, charFilter)) {
        res.error = TerritoryError::storeFailed;
        return res;
    }

    const auto& templates = cat.mission_templates();
    if (templates.empty()) {
        return res;
    }
    // Curate 6 missions spanning all 4 categories deterministically rotated by territoryId + current time.
    const std::size_t count = std::min<std::size_t>(6, templates.size());
    const std::size_t offset = static_cast<std::size_t>(territoryId) % templates.size();
    for (std::size_t i = 0; i < count; ++i) {
        const auto& tmpl = templates[(offset + i * 2) % templates.size()];
        state::TownProjectMissionRow row;
        row.characterId = std::string(characterId);
        row.territoryId = territoryId;
        row.templateId = tmpl.id;
        row.title = tmpl.title;
        row.category = tmpl.category;
        row.objectiveText = tmpl.objectiveText;
        row.targetCount = tmpl.targetCount;
        row.currentCount = 0;
        row.status = "available";
        row.xpReward = tmpl.xpReward;
        row.standingReward = tmpl.standingReward;
        row.coinReward = tmpl.coinReward;
        std::uint64_t newId = 0;
        if (!m_store.insert_town_project_mission(row, &newId)) {
            res.error = TerritoryError::storeFailed;
            return res;
        }
        ++res.affectedCount;
    }
    return res;
}

TerritoryOpResult TerritorySystem::start_mission(const std::string& characterId,
                                                 std::uint32_t territoryId,
                                                 std::uint64_t missionId) {
    TerritoryOpResult res;
    if (!character_exists(characterId)) {
        res.error = TerritoryError::unknownCharacter;
        return res;
    }
    if (territoryId != 0 && catalog().find_settlement(territoryId) == nullptr) {
        res.error = TerritoryError::unknownSettlement;
        return res;
    }
    auto rowOpt = m_store.find_town_project_mission(missionId);
    if (!rowOpt.has_value()) {
        res.error = TerritoryError::missionNotFound;
        return res;
    }
    auto row = *rowOpt;
    if (territoryId != 0 && row.territoryId != territoryId) {
        res.error = TerritoryError::missionNotFound;
        return res;
    }
    if (row.status != "available") {
        res.error = TerritoryError::missionWrongState;
        return res;
    }
    if (!row.characterId.empty() && row.characterId != characterId) {
        res.error = TerritoryError::missionNotFound;
        return res;
    }
    row.characterId = characterId;
    row.status = "active";
    row.startedAt = state::now_iso8601();
    if (!m_store.update_town_project_mission(row)) {
        res.error = TerritoryError::storeFailed;
        return res;
    }
    res.affectedCount = 1;
    res.mission = std::move(row);
    return res;
}

TerritoryOpResult TerritorySystem::progress_mission(const std::string& characterId,
                                                    std::uint64_t missionId,
                                                    std::uint32_t delta) {
    TerritoryOpResult res;
    if (delta == 0) {
        res.error = TerritoryError::badDelta;
        return res;
    }
    if (!character_exists(characterId)) {
        res.error = TerritoryError::unknownCharacter;
        return res;
    }
    auto rowOpt = m_store.find_town_project_mission(missionId);
    if (!rowOpt.has_value() || rowOpt->characterId != characterId) {
        res.error = TerritoryError::missionNotFound;
        return res;
    }
    auto row = *rowOpt;
    if (row.status != "active") {
        res.error = TerritoryError::missionWrongState;
        return res;
    }
    const std::uint64_t next = static_cast<std::uint64_t>(row.currentCount) + delta;
    row.currentCount = static_cast<std::uint32_t>(std::min<std::uint64_t>(next, row.targetCount));
    if (!m_store.update_town_project_mission(row)) {
        res.error = TerritoryError::storeFailed;
        return res;
    }
    res.affectedCount = 1;
    res.mission = std::move(row);
    return res;
}

TerritoryOpResult TerritorySystem::complete_mission(const std::string& characterId, std::uint64_t missionId) {
    TerritoryOpResult res;
    if (!character_exists(characterId)) {
        res.error = TerritoryError::unknownCharacter;
        return res;
    }
    auto rowOpt = m_store.find_town_project_mission(missionId);
    if (!rowOpt.has_value() || rowOpt->characterId != characterId) {
        res.error = TerritoryError::missionNotFound;
        return res;
    }
    auto row = *rowOpt;
    if (row.status != "active") {
        res.error = TerritoryError::missionWrongState;
        return res;
    }
    if (row.currentCount < row.targetCount) {
        res.error = TerritoryError::missionNotReady;
        return res;
    }

    const SoloTuning& tuning = m_world.solo_tuning();
    const std::uint64_t scaledXp = scale_solo_amount(row.xpReward, tuning.characterXpMultiplier, kExperienceLimit);
    const std::uint64_t scaledCoin = scale_solo_amount(row.coinReward, tuning.coinMultiplier, 1000000000ULL);
    const std::uint64_t standing = row.standingReward;

    row.status = "completed";
    row.completedAt = state::now_iso8601();
    if (!m_store.update_town_project_mission(row)) {
        res.error = TerritoryError::storeFailed;
        return res;
    }

    // Apply SoloTuning-scaled rewards (gracefully tolerates minimal test environments without progression tables).
    if (scaledXp > 0) {
        (void)m_world.progress().add_experience(characterId, scaledXp, /*applyTuning=*/false);
    }
    if (standing > 0) {
        (void)m_world.skills().give_standing(characterId, static_cast<std::uint16_t>(row.territoryId), standing);
    }
    if (scaledCoin > 0) {
        const std::uint64_t curCoin = current_coin(characterId);
        const std::uint64_t cappedCoin =
            curCoin >= kWalletLimit
                ? kWalletLimit
                : curCoin + std::min<std::uint64_t>(scaledCoin, kWalletLimit - curCoin);
        (void)m_world.inventory().set_coin(characterId, cappedCoin);
    }

    // Phase 21F: contribute town mission progress toward the territory's settlement progression & active projects.
    constexpr std::uint32_t kAdminMissionContribution = 150U;
    (void)contribute_project(row.territoryId, 0U, kAdminMissionContribution);

    res.affectedCount = 1;
    res.xpAwarded = scaledXp;
    res.standingAwarded = standing;
    res.coinAwarded = scaledCoin;
    res.mission = std::move(row);
    return res;
}

namespace {

constexpr std::uint64_t kLevelThresholds[territory_progression::kMaxTerritoryLevel + 1] = {
    0ULL, 100ULL, 300ULL, 600ULL, 1000ULL, 1500ULL, 2100ULL, 2800ULL, 3600ULL, 4500ULL, 5500ULL,
};

std::uint8_t level_for_points(std::uint64_t points) {
    std::uint8_t lvl = 0;
    for (std::uint8_t i = 1; i <= territory_progression::kMaxTerritoryLevel; ++i) {
        if (points >= kLevelThresholds[i]) {
            lvl = i;
        }
    }
    return lvl;
}

std::uint64_t points_for_level(std::uint8_t level) {
    const std::uint8_t clamped = std::min(level, territory_progression::kMaxTerritoryLevel);
    return kLevelThresholds[clamped];
}

std::uint64_t next_level_points(std::uint8_t level) {
    if (level >= territory_progression::kMaxTerritoryLevel) {
        return kLevelThresholds[territory_progression::kMaxTerritoryLevel];
    }
    return kLevelThresholds[level + 1];
}

std::uint8_t progression_type_from_name(std::string_view type) {
    if (type == "Fortress") return territory_progression::kTypeFortress;
    if (type == "Settlement") return territory_progression::kTypeSettlement;
    if (type == "Lifestyle") return territory_progression::kTypeLifestyle;
    if (type == "WarPrep") return territory_progression::kTypeWarPrep;
    if (type == "WeakenInvasion") return territory_progression::kTypeWeakenInvasion;
    if (type == "AlwaysAvailable") return territory_progression::kTypeAlwaysAvailable;
    if (type == "Event") return territory_progression::kTypeEvent;
    return 0;
}

std::uint32_t settlement_category_from_name(std::string_view cat) {
    if (cat == "Blacksmithing") return territory_progression::kCategoryBlacksmithing;
    if (cat == "Engineering") return territory_progression::kCategoryEngineering;
    if (cat == "Outfitting") return territory_progression::kCategoryOutfitting;
    if (cat == "Cooking") return territory_progression::kCategoryCooking;
    if (cat == "Alchemy") return territory_progression::kCategoryAlchemy;
    if (cat == "Carpentry") return territory_progression::kCategoryCarpentry;
    if (cat == "Masonry") return territory_progression::kCategoryMasonry;
    if (cat == "Weaving") return territory_progression::kCategoryWeaving;
    if (cat == "Tanning") return territory_progression::kCategoryTanning;
    if (cat == "Smelting") return territory_progression::kCategorySmelting;
    return territory_progression::kCategoryNone;
}

const char* settlement_category_name(std::uint32_t cat) {
    switch (cat) {
        case territory_progression::kCategoryBlacksmithing: return "Blacksmithing";
        case territory_progression::kCategoryEngineering: return "Engineering";
        case territory_progression::kCategoryOutfitting: return "Outfitting";
        case territory_progression::kCategoryCooking: return "Cooking";
        case territory_progression::kCategoryAlchemy: return "Alchemy";
        case territory_progression::kCategoryCarpentry: return "Carpentry";
        case territory_progression::kCategoryMasonry: return "Masonry";
        case territory_progression::kCategoryWeaving: return "Weaving";
        case territory_progression::kCategoryTanning: return "Tanning";
        case territory_progression::kCategorySmelting: return "Smelting";
        default: return "None";
    }
}

const char* station_id_for_category(std::uint32_t cat) {
    switch (cat) {
        case territory_progression::kCategoryBlacksmithing: return "forge";
        case territory_progression::kCategoryEngineering: return "workshop";
        case territory_progression::kCategoryOutfitting: return "outfitting";
        case territory_progression::kCategoryCooking: return "kitchen";
        case territory_progression::kCategoryAlchemy: return "arcana";
        case territory_progression::kCategoryCarpentry: return "woodshop";
        case territory_progression::kCategoryMasonry: return "stonecutting";
        case territory_progression::kCategoryWeaving: return "loom";
        case territory_progression::kCategoryTanning: return "tannery";
        case territory_progression::kCategorySmelting: return "smelter";
        default: return "";
    }
}

struct ProjectSpec {
    std::string id;
    std::uint32_t crc{0};
    std::uint8_t progressionType{0};
    std::uint32_t level{1};
    std::uint32_t tier{2};
    std::uint32_t category{0};
    std::string categoryName;
    std::uint32_t progressionNeeded{0};
    std::string prevProjectId;
    std::string lifestyleBuffEffectId;
};

struct PersistedTerritoryState {
    std::uint8_t level{0};
    std::uint64_t points{0};
    std::map<std::string, std::uint32_t> projectProgress;
    std::set<std::string> completedProjects;
    std::map<std::uint32_t, std::uint8_t> categoryLevels;
};

std::map<std::uint32_t, PersistedTerritoryState> load_all_progression(state::Store& store) {
    std::map<std::uint32_t, PersistedTerritoryState> all;
    const auto raw = store.get_metadata(territory_progression::kMetadataKey);
    if (!raw.has_value() || raw->empty()) {
        return all;
    }
    try {
        const nlohmann::json root = nlohmann::json::parse(*raw);
        if (!root.is_object() || !root.contains("territories") || !root["territories"].is_object()) {
            return all;
        }
        for (const auto& [k, v] : root["territories"].items()) {
            if (!v.is_object()) {
                continue;
            }
            const std::uint32_t tid = static_cast<std::uint32_t>(std::stoul(k));
            PersistedTerritoryState st;
            st.level = static_cast<std::uint8_t>(std::min<std::uint64_t>(
                v.value("level", 0ULL), territory_progression::kMaxTerritoryLevel));
            st.points = v.value("points", 0ULL);
            if (v.contains("projectProgress") && v["projectProgress"].is_object()) {
                for (const auto& [pk, pv] : v["projectProgress"].items()) {
                    if (pv.is_number_unsigned()) {
                        st.projectProgress[pk] = static_cast<std::uint32_t>(pv.get<std::uint64_t>());
                    }
                }
            }
            if (v.contains("completedProjects") && v["completedProjects"].is_array()) {
                for (const auto& entry : v["completedProjects"]) {
                    if (entry.is_string()) {
                        st.completedProjects.insert(entry.get<std::string>());
                    }
                }
            }
            if (v.contains("categoryLevels") && v["categoryLevels"].is_object()) {
                for (const auto& [ck, cv] : v["categoryLevels"].items()) {
                    if (cv.is_number_unsigned()) {
                        const std::uint32_t cat = static_cast<std::uint32_t>(std::stoul(ck));
                        st.categoryLevels[cat] = static_cast<std::uint8_t>(std::min<std::uint64_t>(cv.get<std::uint64_t>(), 255ULL));
                    }
                }
            }
            all[tid] = std::move(st);
        }
    } catch (...) {
        return {};
    }
    return all;
}

bool save_all_progression(state::Store& store, const std::map<std::uint32_t, PersistedTerritoryState>& all) {
    nlohmann::json territories = nlohmann::json::object();
    for (const auto& [tid, st] : all) {
        nlohmann::json progress = nlohmann::json::object();
        for (const auto& [pk, pv] : st.projectProgress) {
            progress[pk] = pv;
        }
        nlohmann::json completed = nlohmann::json::array();
        for (const auto& id : st.completedProjects) {
            completed.push_back(id);
        }
        nlohmann::json categories = nlohmann::json::object();
        for (const auto& [ck, cv] : st.categoryLevels) {
            categories[std::to_string(ck)] = cv;
        }
        territories[std::to_string(tid)] = {
            {"level", st.level},
            {"points", st.points},
            {"projectProgress", std::move(progress)},
            {"completedProjects", std::move(completed)},
            {"categoryLevels", std::move(categories)},
        };
    }
    nlohmann::json root{
        {"version", 1},
        {"territories", std::move(territories)},
    };
    return store.set_metadata(territory_progression::kMetadataKey, root.dump());
}

std::vector<ProjectSpec> project_specs_for_world(const World& world, const gamedata::TerritoryData& cat) {
    std::vector<ProjectSpec> specs;
    if (const gamedata::MissionData* mdata = world.missions().data(); mdata != nullptr && !mdata->projects().empty()) {
        specs.reserve(mdata->projects().size());
        for (const gamedata::MissionProject& p : mdata->projects()) {
            const std::uint8_t ptype = progression_type_from_name(p.type);
            if (ptype == 0) {
                continue;
            }
            ProjectSpec spec;
            spec.id = p.id;
            spec.crc = p.crc;
            spec.progressionType = ptype;
            spec.level = p.level > 0 ? p.level : 1U;
            spec.tier = p.tier;
            spec.category = settlement_category_from_name(p.category);
            spec.categoryName = p.category;
            if (ptype == territory_progression::kTypeAlwaysAvailable) {
                spec.progressionNeeded = 0U;
            } else if (p.progressionNeeded > 0U) {
                spec.progressionNeeded = p.progressionNeeded;
            } else {
                spec.progressionNeeded = (ptype == territory_progression::kTypeLifestyle) ? 1000U : 900U;
            }
            spec.prevProjectId = p.prevProjectId;
            spec.lifestyleBuffEffectId = p.lifestyleBuffEffectId;
            specs.push_back(std::move(spec));
        }
        return specs;
    }

    // Fallback catalog when MissionData is not loaded (e.g., standalone TerritorySystem tests).
    specs.push_back({"CommunityProjectId", 630309906U, territory_progression::kTypeAlwaysAvailable, 1, 1, 0, "AlwaysAvailable", 0, "", ""});
    specs.push_back({"BlacksmithProjectId", 3221089780U, territory_progression::kTypeSettlement, 1, 2, territory_progression::kCategoryBlacksmithing, "Blacksmithing", 900, "", ""});
    specs.push_back({"BlacksmithProjectId2", 2696574437U, territory_progression::kTypeSettlement, 2, 3, territory_progression::kCategoryBlacksmithing, "Blacksmithing", 1500, "BlacksmithProjectId", ""});
    specs.push_back({"BlacksmithProjectId3", 3619505523U, territory_progression::kTypeSettlement, 3, 4, territory_progression::kCategoryBlacksmithing, "Blacksmithing", 3000, "BlacksmithProjectId2", ""});
    specs.push_back({"SmeltingProjectId", 4167761087U, territory_progression::kTypeSettlement, 1, 3, territory_progression::kCategorySmelting, "Smelting", 900, "", ""});
    specs.push_back({"SmeltingProjectId2", 1106475756U, territory_progression::kTypeSettlement, 2, 4, territory_progression::kCategorySmelting, "Smelting", 1500, "SmeltingProjectId", ""});
    specs.push_back({"EngineeringProjectId", 3251382872U, territory_progression::kTypeSettlement, 1, 2, territory_progression::kCategoryEngineering, "Engineering", 900, "", ""});
    specs.push_back({"OutfittingProjectId", 2220614008U, territory_progression::kTypeSettlement, 1, 2, territory_progression::kCategoryOutfitting, "Outfitting", 900, "", ""});
    specs.push_back({"CookingProjectId", 1116409385U, territory_progression::kTypeSettlement, 1, 2, territory_progression::kCategoryCooking, "Cooking", 900, "", ""});
    specs.push_back({"AlchemistProjectId", 1734832804U, territory_progression::kTypeSettlement, 1, 2, territory_progression::kCategoryAlchemy, "Alchemy", 900, "", ""});
    specs.push_back({"CarpentryProjectId", 2829357662U, territory_progression::kTypeSettlement, 1, 3, territory_progression::kCategoryCarpentry, "Carpentry", 900, "", ""});
    specs.push_back({"MasonryProjectId", 3935775224U, territory_progression::kTypeSettlement, 1, 3, territory_progression::kCategoryMasonry, "Masonry", 900, "", ""});
    specs.push_back({"WeavingProjectId", 790794754U, territory_progression::kTypeSettlement, 1, 3, territory_progression::kCategoryWeaving, "Weaving", 900, "", ""});
    specs.push_back({"TanningProjectId", 872841938U, territory_progression::kTypeSettlement, 1, 3, territory_progression::kCategoryTanning, "Tanning", 900, "", ""});
    for (const auto& buff : cat.lifestyle_buffs()) {
        if (buff.projectCrc == 0U || buff.projectId.empty()) {
            continue;
        }
        specs.push_back({buff.projectId, buff.projectCrc, territory_progression::kTypeLifestyle, 1, 2, 0, buff.id, 1000, "", buff.statusEffectId});
    }
    return specs;
}

std::vector<TerritoryActiveProjectView> select_active_projects(const PersistedTerritoryState& st,
                                                               const std::vector<ProjectSpec>& specs) {
    std::vector<TerritoryActiveProjectView> active;
    // 1. AlwaysAvailable projects are always active (progressionType 6).
    for (const auto& p : specs) {
        if (p.progressionType == territory_progression::kTypeAlwaysAvailable) {
            active.push_back({p.id, p.crc, p.progressionType, 0U, 0U, p.category, p.categoryName, p.level});
        }
    }
    // 2. Settlement project (progressionType 2): unlocked starting at territory level 1.
    if (st.level >= 1) {
        for (const auto& p : specs) {
            if (p.progressionType != territory_progression::kTypeSettlement) {
                continue;
            }
            if (st.completedProjects.count(p.id) > 0) {
                continue;
            }
            if (p.level > st.level) {
                continue;
            }
            if (!p.prevProjectId.empty() && st.completedProjects.count(p.prevProjectId) == 0) {
                continue;
            }
            const auto progIt = st.projectProgress.find(p.id);
            const std::uint32_t prog = progIt != st.projectProgress.end() ? progIt->second : 0U;
            active.push_back({p.id, p.crc, p.progressionType, prog, p.progressionNeeded, p.category, p.categoryName, p.level});
            break; // One active Settlement project per territory (unique key 2 in type 1746 map).
        }
    }
    // 3. Lifestyle project (progressionType 3): unlocked starting at territory level 2.
    if (st.level >= 2) {
        const ProjectSpec* firstLifestyle = nullptr;
        const ProjectSpec* selectedLifestyle = nullptr;
        for (const auto& p : specs) {
            if (p.progressionType != territory_progression::kTypeLifestyle) {
                continue;
            }
            if (firstLifestyle == nullptr) {
                firstLifestyle = &p;
            }
            if (st.completedProjects.count(p.id) == 0) {
                selectedLifestyle = &p;
                break;
            }
        }
        if (selectedLifestyle == nullptr) {
            selectedLifestyle = firstLifestyle;
        }
        if (selectedLifestyle != nullptr) {
            const auto progIt = st.projectProgress.find(selectedLifestyle->id);
            const std::uint32_t prog = progIt != st.projectProgress.end() ? progIt->second : 0U;
            active.push_back({selectedLifestyle->id, selectedLifestyle->crc, selectedLifestyle->progressionType,
                              prog, selectedLifestyle->progressionNeeded, selectedLifestyle->category,
                              selectedLifestyle->categoryName, selectedLifestyle->level});
        }
    }
    return active;
}

const gamedata::LifestyleBuffRow* find_lifestyle_buff_for_project(const gamedata::TerritoryData& cat,
                                                                  const ProjectSpec& spec) {
    for (const auto& b : cat.lifestyle_buffs()) {
        if ((spec.crc != 0U && b.projectCrc == spec.crc) ||
            (!spec.id.empty() && b.projectId == spec.id) ||
            (!spec.lifestyleBuffEffectId.empty() && b.statusEffectId == spec.lifestyleBuffEffectId)) {
            return &b;
        }
    }
    return nullptr;
}

} // namespace

std::uint8_t TerritorySystem::territory_level(std::uint32_t territoryId) const {
    if (territoryId == 0) {
        return 0;
    }
    const auto all = load_all_progression(m_store);
    const auto it = all.find(territoryId);
    return it != all.end() ? it->second.level : 0;
}

std::uint64_t TerritorySystem::territory_points(std::uint32_t territoryId) const {
    if (territoryId == 0) {
        return 0;
    }
    const auto all = load_all_progression(m_store);
    const auto it = all.find(territoryId);
    return it != all.end() ? it->second.points : 0ULL;
}

TerritoryProgressionSnapshot TerritorySystem::progression_snapshot(std::uint32_t territoryId) const {
    TerritoryProgressionSnapshot snap;
    snap.territoryId = territoryId;
    const auto all = load_all_progression(m_store);
    PersistedTerritoryState st;
    if (const auto it = all.find(territoryId); it != all.end()) {
        st = it->second;
    }
    snap.level = st.level;
    snap.points = st.points;
    snap.nextLevelPoints = next_level_points(st.level);
    for (const auto& [cat, lvl] : st.categoryLevels) {
        if (cat != 0 && lvl > 0) {
            snap.upgrades.push_back({cat, lvl});
        }
    }
    const auto specs = project_specs_for_world(m_world, catalog());
    snap.activeProjects = select_active_projects(st, specs);
    snap.completedProjects.assign(st.completedProjects.begin(), st.completedProjects.end());
    return snap;
}

std::vector<std::uint32_t> TerritorySystem::active_project_crcs(std::uint32_t territoryId) const {
    const auto snap = progression_snapshot(territoryId);
    std::vector<std::uint32_t> crcs;
    crcs.reserve(snap.activeProjects.size());
    for (const auto& p : snap.activeProjects) {
        crcs.push_back(p.crc);
    }
    return crcs;
}

std::vector<LandClaimProject> TerritorySystem::claim_projects(std::uint32_t territoryId) const {
    const auto snap = progression_snapshot(territoryId);
    std::vector<LandClaimProject> out;
    out.reserve(snap.activeProjects.size());
    for (const auto& p : snap.activeProjects) {
        out.push_back({p.crc, p.progressionType, territory_progression::kStateActive});
    }
    return out;
}

std::vector<BoardProjectEntry> TerritorySystem::board_projects(std::uint32_t territoryId) const {
    const auto snap = progression_snapshot(territoryId);
    std::vector<BoardProjectEntry> out;
    out.reserve(snap.activeProjects.size());
    for (const auto& p : snap.activeProjects) {
        out.push_back({p.progressionType, p.crc, 0ULL, p.currentProgress});
    }
    return out;
}

std::vector<LandClaimUpgrade> TerritorySystem::territory_upgrades(std::uint32_t territoryId) const {
    return progression_snapshot(territoryId).upgrades;
}

void TerritorySystem::sync_world_territory_state(std::uint32_t territoryId) {
    if (territoryId == 0) {
        return;
    }
    const auto snap = progression_snapshot(territoryId);
    std::vector<std::uint32_t> crcs;
    std::vector<LandClaimProject> claimProjs;
    std::vector<BoardProjectEntry> boardProjs;
    crcs.reserve(snap.activeProjects.size());
    claimProjs.reserve(snap.activeProjects.size());
    boardProjs.reserve(snap.activeProjects.size());
    for (const auto& p : snap.activeProjects) {
        crcs.push_back(p.crc);
        claimProjs.push_back({p.crc, p.progressionType, territory_progression::kStateActive});
        boardProjs.push_back({p.progressionType, p.crc, 0ULL, p.currentProgress});
    }

    // 1. Update LandClaimManager state (type 3086, field 15) on the world entity if it exists.
    if (m_world.world_entity_id() != 0) {
        if (Entity* worldEntity = m_world.find(m_world.world_entity_id()); worldEntity != nullptr) {
            bool touched = false;
            for (LandClaim& claim : worldEntity->object.landClaims) {
                if (claim.territory == territoryId) {
                    claim.level = snap.level;
                    claim.upgrades = snap.upgrades;
                    claim.projects = crcs;
                    claim.activeProjects = claimProjs;
                    touched = true;
                    break;
                }
            }
            if (touched) {
                m_world.touch(worldEntity->id, ComponentKey::landClaims);
            }
        }
    }

    // 2. Update any spawned town project board entities (type 1746) in this territory.
    std::vector<EntityId> boardIds;
    for (const auto& [eid, ent] : m_world.entities()) {
        if (ent.kind == EntityKind::object && ent.object.territorySlot != 0 && ent.object.territory == territoryId) {
            boardIds.push_back(eid);
        }
    }
    for (const EntityId eid : boardIds) {
        if (Entity* board = m_world.find(eid); board != nullptr) {
            board->object.projects = crcs;
            board->object.projectEntries = boardProjs;
            m_world.touch(eid, ComponentKey::territoryInterface);
        }
    }
}

TerritoryOpResult TerritorySystem::set_territory_level(std::uint32_t territoryId, std::uint8_t level) {
    TerritoryOpResult res;
    if (catalog().find_settlement(territoryId) == nullptr) {
        res.error = TerritoryError::unknownSettlement;
        return res;
    }
    if (level > territory_progression::kMaxTerritoryLevel) {
        res.error = TerritoryError::badTerritoryLevel;
        return res;
    }
    auto all = load_all_progression(m_store);
    PersistedTerritoryState& st = all[territoryId];
    st.level = level;
    st.points = points_for_level(level);
    if (!save_all_progression(m_store, all)) {
        res.error = TerritoryError::storeFailed;
        return res;
    }
    sync_world_territory_state(territoryId);
    res.affectedCount = 1;
    return res;
}

TerritoryOpResult TerritorySystem::contribute_project(std::uint32_t territoryId,
                                                      std::uint32_t missionProjectCrc,
                                                      std::uint32_t points) {
    TerritoryOpResult res;
    if (territoryId == 0) {
        res.error = TerritoryError::unknownSettlement;
        return res;
    }
    if (points == 0) {
        res.error = TerritoryError::badDelta;
        return res;
    }
    auto all = load_all_progression(m_store);
    PersistedTerritoryState& st = all[territoryId];
    st.points += points;
    const std::uint8_t derivedLevel = level_for_points(st.points);
    if (derivedLevel > st.level) {
        st.level = derivedLevel;
    }

    const auto& cat = catalog();
    const auto specs = project_specs_for_world(m_world, cat);
    const auto active = select_active_projects(st, specs);

    auto findSpec = [&](const std::string& id) -> const ProjectSpec* {
        for (const auto& s : specs) {
            if (s.id == id) return &s;
        }
        return nullptr;
    };

    // Determine which active project(s) receive the contribution.
    std::vector<const ProjectSpec*> targets;
    for (const auto& ap : active) {
        if (ap.progressionType == territory_progression::kTypeAlwaysAvailable) {
            continue;
        }
        if (missionProjectCrc != 0U && ap.crc == missionProjectCrc) {
            if (const ProjectSpec* spec = findSpec(ap.id); spec != nullptr) {
                targets.push_back(spec);
            }
        }
    }
    if (targets.empty()) {
        // AlwaysAvailable or generic town mission: advance active Settlement and Lifestyle projects.
        for (const auto& ap : active) {
            if (ap.progressionType == territory_progression::kTypeSettlement ||
                ap.progressionType == territory_progression::kTypeLifestyle) {
                if (const ProjectSpec* spec = findSpec(ap.id); spec != nullptr) {
                    targets.push_back(spec);
                }
            }
        }
    }

    std::vector<std::pair<std::string, std::uint32_t>> stationUnlocks;
    std::vector<std::string> buffUnlocks;

    for (const ProjectSpec* spec : targets) {
        if (spec == nullptr || spec->progressionNeeded == 0U) {
            continue;
        }
        std::uint32_t& cur = st.projectProgress[spec->id];
        const std::uint64_t nextProg = static_cast<std::uint64_t>(cur) + points;
        if (nextProg >= spec->progressionNeeded) {
            st.projectProgress.erase(spec->id);
            st.completedProjects.insert(spec->id);
            if (spec->progressionType == territory_progression::kTypeSettlement) {
                if (spec->category != territory_progression::kCategoryNone) {
                    const std::uint8_t newLvl = static_cast<std::uint8_t>(std::min<std::uint32_t>(spec->level, 255U));
                    st.categoryLevels[spec->category] = std::max(st.categoryLevels[spec->category], newLvl);
                    const char* stationId = station_id_for_category(spec->category);
                    if (stationId[0] != 0) {
                        const std::uint32_t unlockedTier = std::clamp(spec->tier + 1U, 2U, 5U);
                        stationUnlocks.emplace_back(stationId, unlockedTier);
                    }
                }
            } else if (spec->progressionType == territory_progression::kTypeLifestyle) {
                if (const auto* buff = find_lifestyle_buff_for_project(cat, *spec); buff != nullptr) {
                    buffUnlocks.push_back(buff->id);
                }
            }
        } else {
            cur = static_cast<std::uint32_t>(nextProg);
        }
    }

    if (!save_all_progression(m_store, all)) {
        res.error = TerritoryError::storeFailed;
        return res;
    }

    // Apply station-tier unlocks WITHOUT ever lowering the default tier of 5 (or any higher current tier).
    if (cat.find_settlement(territoryId) != nullptr) {
        for (const auto& [stationId, unlockedTier] : stationUnlocks) {
            const std::uint32_t currentTier = station_tier(territoryId, stationId);
            if (unlockedTier > currentTier) {
                (void)set_station_tier(territoryId, stationId, unlockedTier);
            }
        }
        for (const auto& buffId : buffUnlocks) {
            (void)activate_buff(territoryId, buffId, /*allSettlements=*/false);
        }
    }

    sync_world_territory_state(territoryId);
    res.affectedCount = 1;
    return res;
}

nlohmann::json TerritorySystem::snapshot_json(std::optional<std::uint32_t> territoryId,
                                              std::optional<std::string_view> characterId,
                                              std::optional<std::uint64_t> nowEpoch) const {
    const auto& cat = catalog();
    const std::uint64_t now = nowEpoch.value_or(current_epoch_seconds());

    // Index persisted station tiers
    const auto stationRows = m_store.list_settlement_stations(territoryId);
    std::unordered_map<std::uint64_t, std::unordered_map<std::string, std::uint32_t>> tierOverrides;
    for (const auto& sr : stationRows) {
        tierOverrides[sr.territoryId][sr.stationId] = sr.tier;
    }

    // Active (non-expired) buffs
    const auto actBuffs = active_buffs(territoryId, now);
    std::unordered_map<std::uint32_t, std::uint32_t> activeBuffCountBySettlement;
    nlohmann::json activeBuffsJson = nlohmann::json::array();
    for (const auto& b : actBuffs) {
        ++activeBuffCountBySettlement[b.territoryId];
        const auto* sInfo = cat.find_settlement(b.territoryId);
        const auto* bInfo = cat.find_buff(b.buffId);
        const std::uint64_t rem = b.expiresAt > now ? (b.expiresAt - now) : 0ULL;
        activeBuffsJson.push_back({
            {"territoryId", b.territoryId},
            {"settlementName", sInfo != nullptr ? sInfo->name : ""},
            {"buffId", b.buffId},
            {"buffName", bInfo != nullptr ? bInfo->name : b.buffId},
            {"category", bInfo != nullptr ? bInfo->category : ""},
            {"activatedAt", b.activatedAt},
            {"expiresAt", b.expiresAt},
            {"remainingSeconds", rem},
        });
    }

    // Settlements array with station tiers
    nlohmann::json settlementsJson = nlohmann::json::array();
    for (const auto& s : cat.settlements()) {
        if (territoryId.has_value() && *territoryId != 0 && s.id != *territoryId) {
            continue;
        }
        nlohmann::json stArr = nlohmann::json::array();
        const auto ovIt = tierOverrides.find(s.id);
        for (const auto& st : cat.stations()) {
            std::uint32_t tier = st.defaultTier;
            if (ovIt != tierOverrides.end()) {
                if (const auto tIt = ovIt->second.find(st.id); tIt != ovIt->second.end()) {
                    tier = tIt->second;
                }
            }
            stArr.push_back({
                {"id", st.id},
                {"name", st.name},
                {"stationType", st.stationType},
                {"tier", tier},
            });
        }
        const auto progSnap = progression_snapshot(s.id);
        nlohmann::json upgradesArr = nlohmann::json::array();
        for (const auto& up : progSnap.upgrades) {
            upgradesArr.push_back({
                {"category", up.category},
                {"categoryName", settlement_category_name(up.category)},
                {"level", up.level},
            });
        }
        nlohmann::json activeProjArr = nlohmann::json::array();
        for (const auto& ap : progSnap.activeProjects) {
            activeProjArr.push_back({
                {"id", ap.id},
                {"crc", ap.crc},
                {"progressionType", ap.progressionType},
                {"currentProgress", ap.currentProgress},
                {"progressionNeeded", ap.progressionNeeded},
                {"category", ap.category},
                {"categoryName", ap.categoryName},
                {"level", ap.projectLevel},
            });
        }
        settlementsJson.push_back({
            {"id", s.id},
            {"name", s.name},
            {"slug", s.slug},
            {"territoryLevel", progSnap.level},
            {"progressionPoints", progSnap.points},
            {"nextLevelPoints", progSnap.nextLevelPoints},
            {"upgrades", std::move(upgradesArr)},
            {"activeProjects", std::move(activeProjArr)},
            {"completedProjects", progSnap.completedProjects},
            {"activeBuffCount", activeBuffCountBySettlement[s.id]},
            {"stations", std::move(stArr)},
        });
    }

    // Buff catalog
    nlohmann::json buffCatalogJson = nlohmann::json::array();
    for (const auto& b : cat.lifestyle_buffs()) {
        buffCatalogJson.push_back({
            {"id", b.id},
            {"name", b.name},
            {"category", b.category},
            {"description", b.description},
            {"projectId", b.projectId},
            {"statusEffectId", b.statusEffectId},
            {"durationSeconds", b.durationSeconds},
            {"craftingGsBonus", b.craftingGsBonus},
            {"percentBonus", b.percentBonus},
        });
    }

    // Missions
    const auto missionRows = m_store.list_town_project_missions(characterId, territoryId);
    std::size_t activeMissionCount = 0;
    std::size_t completedMissionCount = 0;
    nlohmann::json missionsJson = nlohmann::json::array();
    for (const auto& m : missionRows) {
        if (m.status == "active") {
            ++activeMissionCount;
        } else if (m.status == "completed") {
            ++completedMissionCount;
        }
        const auto* sInfo = cat.find_settlement(m.territoryId);
        missionsJson.push_back({
            {"id", m.id},
            {"characterId", m.characterId},
            {"territoryId", m.territoryId},
            {"settlementName", sInfo != nullptr ? sInfo->name : ""},
            {"templateId", m.templateId},
            {"title", m.title},
            {"category", m.category},
            {"objectiveText", m.objectiveText},
            {"targetCount", m.targetCount},
            {"currentCount", m.currentCount},
            {"status", m.status},
            {"xpReward", m.xpReward},
            {"standingReward", m.standingReward},
            {"coinReward", m.coinReward},
            {"startedAt", m.startedAt},
            {"completedAt", m.completedAt},
        });
    }

    return nlohmann::json{
        {"schemaVersion", m_store.schema_version()},
        {"settlementCount", cat.settlements().size()},
        {"buffCatalogCount", cat.lifestyle_buffs().size()},
        {"activeBuffCount", actBuffs.size()},
        {"activeMissionCount", activeMissionCount},
        {"completedMissionCount", completedMissionCount},
        {"settlements", std::move(settlementsJson)},
        {"buffCatalog", std::move(buffCatalogJson)},
        {"activeBuffs", std::move(activeBuffsJson)},
        {"missions", std::move(missionsJson)},
    };
}

} // namespace soulwarden::backend::world

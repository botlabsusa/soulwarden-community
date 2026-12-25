#include "world/territory.h"

#include <algorithm>
#include <ctime>
#include <unordered_map>

#include "world/inventory.h"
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

    res.affectedCount = 1;
    res.xpAwarded = scaledXp;
    res.standingAwarded = standing;
    res.coinAwarded = scaledCoin;
    res.mission = std::move(row);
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
        settlementsJson.push_back({
            {"id", s.id},
            {"name", s.name},
            {"slug", s.slug},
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

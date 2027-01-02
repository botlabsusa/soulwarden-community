#include "world/leaderboards.h"

#include <algorithm>
#include <chrono>
#include <cctype>

#include "state/store.h"
#include "world/entity.h"
#include "world/inventory.h"
#include "world/seasons.h"
#include "world/solo_tuning.h"
#include "world/world.h"

namespace soulwarden::backend::world {

namespace {

constexpr const char* kMetadataKey = "leaderboards.v1.state";

struct RewardTierDef {
    const char* name;
    std::uint64_t minScore;
    bool requireRankOne;
    std::uint64_t coinCents;
    std::uint64_t seasonXp;
};

constexpr RewardTierDef kRewardTiers[] = {
    {"bronze", 1, false, 5000, 100},
    {"silver", 10, false, 15000, 250},
    {"gold", 50, false, 50000, 500},
    {"champion", 1, true, 100000, 1000},
};

std::string lower_ascii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        out.push_back(static_cast<char>(std::tolower(c)));
    }
    return out;
}

std::uint64_t now_epoch() {
    using namespace std::chrono;
    return static_cast<std::uint64_t>(duration_cast<seconds>(system_clock::now().time_since_epoch()).count());
}

const RewardTierDef* find_tier(std::string_view tier) {
    const std::string key = lower_ascii(tier);
    for (const auto& def : kRewardTiers) {
        if (key == def.name) {
            return &def;
        }
    }
    return nullptr;
}

} // namespace

const std::vector<std::string>& LeaderboardManager::categories() {
    static const std::vector<std::string> kCats = {
        "creature_kills",
        "elite_kills",
        "quests_completed",
        "resources_gathered",
        "items_crafted",
        "breaches_closed",
        "invasions_cleared",
        "music_performances",
        "season_xp",
    };
    return kCats;
}

bool LeaderboardManager::is_valid_category(std::string_view category) {
    const std::string key = lower_ascii(category);
    for (const auto& c : categories()) {
        if (c == key) {
            return true;
        }
    }
    return false;
}

void LeaderboardManager::ensure_loaded() {
    if (m_loaded) {
        return;
    }
    m_loaded = true;
    m_state = State{};
    const auto raw = m_world.store().get_metadata(kMetadataKey);
    if (!raw || raw->empty()) {
        return;
    }
    try {
        const nlohmann::json j = nlohmann::json::parse(*raw);
        if (!j.is_object()) {
            return;
        }
        m_state.rotationId = std::max<std::uint32_t>(1, j.value("rotationId", 1U));
        if (j.contains("entries") && j["entries"].is_object()) {
            for (const auto& [cat, catObj] : j["entries"].items()) {
                if (!is_valid_category(cat) || !catObj.is_object()) {
                    continue;
                }
                auto& byChar = m_state.entries[cat];
                for (const auto& [cid, row] : catObj.items()) {
                    if (!row.is_object()) {
                        continue;
                    }
                    LeaderboardEntry e;
                    e.characterId = cid;
                    e.characterName = row.value("characterName", std::string{});
                    e.score = row.value("score", std::uint64_t{0});
                    e.allTimeScore = row.value("allTimeScore", e.score);
                    e.bestSingle = row.value("bestSingle", std::uint64_t{0});
                    e.updatedAtEpoch = row.value("updatedAtEpoch", std::uint64_t{0});
                    byChar[cid] = std::move(e);
                }
            }
        }
        if (j.contains("claimed") && j["claimed"].is_object()) {
            for (const auto& [k, v] : j["claimed"].items()) {
                if (v.is_boolean() && v.get<bool>()) {
                    m_state.claimed[k] = true;
                }
            }
        }
        if (j.contains("lastRotationWinners") && j["lastRotationWinners"].is_object()) {
            m_state.lastRotationWinners = j["lastRotationWinners"];
        }
    } catch (...) {
        // Keep clean defaults if metadata could not be parsed.
    }
}

void LeaderboardManager::save() {
    nlohmann::json entriesJson = nlohmann::json::object();
    for (const auto& [cat, byChar] : m_state.entries) {
        nlohmann::json catObj = nlohmann::json::object();
        for (const auto& [cid, e] : byChar) {
            catObj[cid] = {
                {"characterName", e.characterName},
                {"score", e.score},
                {"allTimeScore", e.allTimeScore},
                {"bestSingle", e.bestSingle},
                {"updatedAtEpoch", e.updatedAtEpoch},
            };
        }
        entriesJson[cat] = std::move(catObj);
    }
    nlohmann::json claimedJson = nlohmann::json::object();
    for (const auto& [k, v] : m_state.claimed) {
        if (v) {
            claimedJson[k] = true;
        }
    }
    const nlohmann::json payload = {
        {"rotationId", m_state.rotationId},
        {"entries", std::move(entriesJson)},
        {"claimed", std::move(claimedJson)},
        {"lastRotationWinners", m_state.lastRotationWinners},
    };
    (void)m_world.store().set_metadata(kMetadataKey, payload.dump());
}

std::string LeaderboardManager::resolve_character_name(const std::string& characterId, std::string_view fallback) {
    if (!fallback.empty()) {
        return std::string(fallback);
    }
    if (const Entity* entity = m_world.find_character(characterId)) {
        if (!entity->name.empty()) {
            return entity->name;
        }
    }
    if (const auto row = m_world.store().find_character(characterId)) {
        if (!row->name.empty()) {
            return row->name;
        }
    }
    return characterId;
}

std::vector<LeaderboardEntry> LeaderboardManager::ranked_entries(const std::string& category) const {
    std::vector<LeaderboardEntry> out;
    const auto it = m_state.entries.find(category);
    if (it == m_state.entries.end()) {
        return out;
    }
    out.reserve(it->second.size());
    for (const auto& [_, e] : it->second) {
        if (e.score > 0 || e.allTimeScore > 0) {
            out.push_back(e);
        }
    }
    std::sort(out.begin(), out.end(), [](const LeaderboardEntry& a, const LeaderboardEntry& b) {
        if (a.score != b.score) {
            return a.score > b.score;
        }
        if (a.allTimeScore != b.allTimeScore) {
            return a.allTimeScore > b.allTimeScore;
        }
        return a.characterId < b.characterId;
    });
    return out;
}

LeaderboardActionResult LeaderboardManager::record(const std::string& characterId,
                                                   std::string_view category,
                                                   std::uint64_t delta,
                                                   std::string_view characterName) {
    LeaderboardActionResult res;
    if (!m_world.solo_tuning().leaderboardsEnabled) {
        res.error = "leaderboards_disabled";
        return res;
    }
    if (characterId.empty() || delta == 0) {
        res.error = "invalid_arguments";
        return res;
    }
    const std::string cat = lower_ascii(category);
    if (!is_valid_category(cat)) {
        res.error = "unknown_category";
        return res;
    }
    ensure_loaded();
    auto& entry = m_state.entries[cat][characterId];
    entry.characterId = characterId;
    entry.characterName = resolve_character_name(characterId, characterName);
    entry.score += delta;
    entry.allTimeScore += delta;
    if (delta > entry.bestSingle) {
        entry.bestSingle = delta;
    }
    entry.updatedAtEpoch = now_epoch();
    save();

    res.ok = true;
    res.category = cat;
    res.scoreAfter = entry.score;
    res.rotationId = m_state.rotationId;
    return res;
}

void LeaderboardManager::record_creature_died(const Entity& creature) {
    if (!m_world.solo_tuning().leaderboardsEnabled) {
        return;
    }
    if (creature.creature.credit.empty()) {
        return;
    }
    const bool elite = creature.creature.kind != nullptr && is_elite_or_boss(*creature.creature.kind);
    for (const auto& credit : creature.creature.credit) {
        if (credit.characterId.empty()) {
            continue;
        }
        (void)record(credit.characterId, "creature_kills", 1);
        if (elite) {
            (void)record(credit.characterId, "elite_kills", 1);
        }
    }
}

void LeaderboardManager::record_quest_completed(const std::string& characterId) {
    (void)record(characterId, "quests_completed", 1);
}

void LeaderboardManager::record_gather(const std::string& characterId, std::uint64_t count) {
    (void)record(characterId, "resources_gathered", count);
}

void LeaderboardManager::record_craft(const std::string& characterId, std::uint64_t count) {
    (void)record(characterId, "items_crafted", count);
}

void LeaderboardManager::record_breach_closed(const std::string& characterId, bool major) {
    (void)record(characterId, "breaches_closed", major ? 2 : 1);
}

void LeaderboardManager::record_invasion_cleared(const std::string& characterId, std::uint32_t tier) {
    (void)record(characterId, "invasions_cleared", std::max<std::uint64_t>(1, tier));
}

void LeaderboardManager::record_music_performance(const std::string& characterId) {
    (void)record(characterId, "music_performances", 1);
}

void LeaderboardManager::record_season_xp(const std::string& characterId, std::uint64_t amount) {
    if (amount > 0) {
        (void)record(characterId, "season_xp", amount);
    }
}

LeaderboardActionResult LeaderboardManager::claim_reward(const std::string& characterId,
                                                         std::string_view category,
                                                         std::string_view tier) {
    LeaderboardActionResult res;
    if (!m_world.solo_tuning().leaderboardsEnabled) {
        res.error = "leaderboards_disabled";
        return res;
    }
    if (characterId.empty()) {
        res.error = "character_required";
        return res;
    }
    const std::string cat = lower_ascii(category);
    if (!is_valid_category(cat)) {
        res.error = "unknown_category";
        return res;
    }
    const RewardTierDef* def = find_tier(tier);
    if (def == nullptr) {
        res.error = "unknown_tier";
        return res;
    }
    ensure_loaded();

    const std::string claimKey =
        std::to_string(m_state.rotationId) + ":" + cat + ":" + characterId + ":" + def->name;
    if (m_state.claimed.contains(claimKey)) {
        res.error = "already_claimed";
        res.category = cat;
        res.tier = def->name;
        res.rotationId = m_state.rotationId;
        return res;
    }

    const auto ranked = ranked_entries(cat);
    std::uint64_t score = 0;
    std::size_t rank = 0;
    for (std::size_t i = 0; i < ranked.size(); ++i) {
        if (ranked[i].characterId == characterId) {
            score = ranked[i].score;
            rank = i + 1;
            break;
        }
    }
    if (score < def->minScore) {
        res.error = "score_too_low";
        return res;
    }
    if (def->requireRankOne && rank != 1) {
        res.error = "not_rank_one";
        return res;
    }

    const ItemResult granted = m_world.inventory().grant(characterId, {}, def->coinCents);
    if (!granted.ok()) {
        res.error = "grant_failed";
        return res;
    }
    const auto sxp = m_world.seasons().award_xp(characterId, def->seasonXp, "leaderboard_reward");

    m_state.claimed[claimKey] = true;
    save();

    res.ok = true;
    res.category = cat;
    res.tier = def->name;
    res.scoreAfter = score;
    res.coinAwarded = def->coinCents;
    res.seasonXpAwarded = sxp.grantedAmount;
    res.rotationId = m_state.rotationId;
    return res;
}

LeaderboardActionResult LeaderboardManager::rotate() {
    LeaderboardActionResult res;
    ensure_loaded();
    nlohmann::json winners = nlohmann::json::object();
    for (const auto& cat : categories()) {
        const auto ranked = ranked_entries(cat);
        if (!ranked.empty() && ranked.front().score > 0) {
            winners[cat] = {
                {"characterId", ranked.front().characterId},
                {"characterName", ranked.front().characterName},
                {"score", ranked.front().score},
            };
        }
        auto it = m_state.entries.find(cat);
        if (it != m_state.entries.end()) {
            for (auto& [_, e] : it->second) {
                e.score = 0;
            }
        }
    }
    m_state.lastRotationWinners = std::move(winners);
    m_state.rotationId += 1;
    save();

    res.ok = true;
    res.rotationId = m_state.rotationId;
    return res;
}

nlohmann::json LeaderboardManager::snapshot_json(std::string_view categoryFilter,
                                                 std::string_view characterIdFilter) {
    ensure_loaded();
    const std::string catFilter = lower_ascii(categoryFilter);

    nlohmann::json boards = nlohmann::json::object();
    for (const auto& cat : categories()) {
        if (!catFilter.empty() && catFilter != cat) {
            continue;
        }
        const auto ranked = ranked_entries(cat);
        nlohmann::json rows = nlohmann::json::array();
        for (std::size_t i = 0; i < ranked.size(); ++i) {
            const auto& e = ranked[i];
            if (!characterIdFilter.empty() && e.characterId != characterIdFilter) {
                continue;
            }
            nlohmann::json claimable = nlohmann::json::array();
            for (const auto& def : kRewardTiers) {
                const std::string claimKey =
                    std::to_string(m_state.rotationId) + ":" + cat + ":" + e.characterId + ":" + def.name;
                const bool eligible =
                    e.score >= def.minScore && (!def.requireRankOne || i == 0) && !m_state.claimed.contains(claimKey);
                if (eligible) {
                    claimable.push_back(def.name);
                }
            }
            rows.push_back({
                {"rank", i + 1},
                {"characterId", e.characterId},
                {"characterName", e.characterName},
                {"score", e.score},
                {"allTimeScore", e.allTimeScore},
                {"bestSingle", e.bestSingle},
                {"updatedAtEpoch", e.updatedAtEpoch},
                {"claimableTiers", std::move(claimable)},
            });
        }
        boards[cat] = std::move(rows);
    }

    return {
        {"enabled", m_world.solo_tuning().leaderboardsEnabled},
        {"rotationId", m_state.rotationId},
        {"categories", categories()},
        {"lastRotationWinners", m_state.lastRotationWinners},
        {"boards", std::move(boards)},
    };
}

} // namespace soulwarden::backend::world

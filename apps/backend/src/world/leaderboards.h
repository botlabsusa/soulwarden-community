#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <nlohmann/json.hpp>

namespace soulwarden::backend::world {

class World;
struct Entity;

struct LeaderboardEntry {
    std::string characterId;
    std::string characterName;
    std::uint64_t score{0};
    std::uint64_t allTimeScore{0};
    std::uint64_t bestSingle{0};
    std::uint64_t updatedAtEpoch{0};
};

struct LeaderboardActionResult {
    bool ok{false};
    std::string error;
    std::string category;
    std::string tier;
    std::uint64_t scoreAfter{0};
    std::uint64_t coinAwarded{0};
    std::uint64_t seasonXpAwarded{0};
    std::uint32_t rotationId{1};
};

/**
 * Phase 21L: Offline Leaderboards & Personal Bests backed by backend_metadata (schema 36).
 *
 * Client 22469132 LeaderboardComponent RPC type IDs (5165/5166/5423/5425/5484/5486) have not
 * been live-captured, so zero speculative wire packets are emitted. All categories, personal
 * bests, quarterly rotations, and offline milestone rewards are tracked server-side and exposed
 * via /admin/v1/leaderboards.
 */
class LeaderboardManager {
public:
    explicit LeaderboardManager(World& world) : m_world(world) {}

    [[nodiscard]] static bool is_valid_category(std::string_view category);
    [[nodiscard]] static const std::vector<std::string>& categories();

    LeaderboardActionResult record(const std::string& characterId,
                                   std::string_view category,
                                   std::uint64_t delta,
                                   std::string_view characterName = {});

    void record_creature_died(const Entity& creature);
    void record_quest_completed(const std::string& characterId);
    void record_gather(const std::string& characterId, std::uint64_t count = 1);
    void record_craft(const std::string& characterId, std::uint64_t count = 1);
    void record_breach_closed(const std::string& characterId, bool major);
    void record_invasion_cleared(const std::string& characterId, std::uint32_t tier);
    void record_music_performance(const std::string& characterId);
    void record_season_xp(const std::string& characterId, std::uint64_t amount);

    LeaderboardActionResult claim_reward(const std::string& characterId,
                                         std::string_view category,
                                         std::string_view tier);

    LeaderboardActionResult rotate();

    [[nodiscard]] nlohmann::json snapshot_json(std::string_view categoryFilter = {},
                                               std::string_view characterIdFilter = {});

private:
    struct State {
        std::uint32_t rotationId{1};
        // category -> characterId -> LeaderboardEntry
        std::unordered_map<std::string, std::unordered_map<std::string, LeaderboardEntry>> entries;
        // "rot:category:characterId:tier" -> true
        std::unordered_map<std::string, bool> claimed;
        // category -> {characterId, characterName, score} from previous rotation
        nlohmann::json lastRotationWinners = nlohmann::json::object();
    };

    void ensure_loaded();
    void save();
    [[nodiscard]] std::string resolve_character_name(const std::string& characterId, std::string_view fallback);
    [[nodiscard]] std::vector<LeaderboardEntry> ranked_entries(const std::string& category) const;

    World& m_world;
    bool m_loaded{false};
    State m_state;
};

} // namespace soulwarden::backend::world

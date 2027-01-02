#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <nlohmann/json.hpp>

namespace soulwarden::backend::world {

class World;
struct Entity;

inline constexpr std::uint32_t kActiveSeasonId = 10;
inline constexpr const char* kActiveSeasonName = "Nighthaven";
inline constexpr std::uint32_t kMaxSeasonLevel = 100;
inline constexpr std::uint64_t kSeasonXpPerLevel = 2750;
inline constexpr std::uint32_t kActivityCardSize = 16;
inline constexpr std::uint32_t kMaxWildStamps = 3;
inline constexpr std::uint32_t kJourneyChapterCount = 5;
inline constexpr std::uint32_t kJourneyChapterRequiredTasks = 4;
inline constexpr std::uint32_t kMaxSeasonXpTrophies = 3;
inline constexpr float kSeasonXpPerTrophyBonus = 0.10F;

enum class SeasonTaskKind : std::uint8_t {
    creatureKill = 0,
    eliteKill = 1,
    questComplete = 2,
    gather = 3,
    craft = 4,
    breachClose = 5,
    invasionWin = 6,
    activityStamp = 7,
    activityCardComplete = 8,
    seasonLevel = 9,
    seasonXp = 10,
};

struct ActivitySquare {
    SeasonTaskKind kind{SeasonTaskKind::creatureKill};
    std::string label;
    std::uint32_t target{1};
    std::uint32_t progress{0};
    bool stamped{false};
    bool wildStamped{false};
};

struct ActivityCardState {
    std::uint32_t cardIndex{1};
    std::uint32_t cardsCompleted{0};
    std::uint32_t wildStamps{0};
    std::uint32_t lineBonusMask{0}; // bit 0..9 for each of the 10 lines that already granted a wild stamp
    std::uint8_t rerollCount{0};
    std::array<std::uint16_t, 2> claimedTasksMask{};
    std::array<ActivitySquare, kActivityCardSize> squares{};
};

struct JourneyTask {
    std::string id;
    SeasonTaskKind kind{SeasonTaskKind::creatureKill};
    std::string label;
    std::uint32_t target{1};
    std::uint32_t progress{0};
};

struct JourneyChapter {
    std::uint32_t chapter{1};
    std::string title;
    bool claimed{false};
    std::vector<JourneyTask> tasks;
};

struct CharacterSeasonState {
    std::uint32_t seasonId{kActiveSeasonId};
    std::uint64_t xp{0};
    std::vector<std::uint32_t> claimedFree;
    std::vector<std::uint32_t> claimedPremium;
    std::vector<std::uint16_t> claimedRewardIndices;
    ActivityCardState card;
    std::array<JourneyChapter, kJourneyChapterCount> chapters{};
};

struct SeasonXpAwardResult {
    bool ok{false};
    std::uint64_t baseAmount{0};
    std::uint64_t grantedAmount{0};
    std::uint32_t trophyCount{0};
    float trophyBonus{0.0F};
    float tuningMultiplier{1.0F};
    std::uint32_t levelBefore{1};
    std::uint32_t levelAfter{1};
    std::uint64_t totalXp{0};
};

struct SeasonClaimResult {
    bool ok{false};
    std::string error;
    std::uint32_t level{0};
    std::string track;
    std::uint64_t coinCents{0};
    std::uint64_t azoth{0};
    std::uint64_t standing{0};
    std::vector<std::string> items;
};

struct SeasonCardResult {
    bool ok{false};
    std::string error;
    std::uint32_t stampedCount{0};
    std::uint32_t linesCompleted{0};
    std::uint32_t wildStamps{0};
    std::uint64_t xpGranted{0};
    std::uint32_t cardIndex{1};
};

struct SeasonChapterResult {
    bool ok{false};
    std::string error;
    std::uint32_t chapter{0};
    std::uint64_t xpGranted{0};
    std::uint64_t coinCents{0};
    std::uint64_t azoth{0};
    std::vector<std::string> items;
};

class SeasonManager {
  public:
    explicit SeasonManager(World& world);

    /** Returns number of placed Season XP trophies (Season5..Season10_TrophySeasonXPBonus, capped at 3). */
    [[nodiscard]] static std::uint32_t season_xp_trophy_count(const Entity& character);
    /** Returns additive Season XP bonus from placed housing trophies (+0.10 per trophy, max +0.30). */
    [[nodiscard]] static float season_xp_trophy_bonus(const Entity& character);
    /** Computes 1-based Season Pass level (1..100) from cumulative Season XP. */
    [[nodiscard]] static std::uint32_t level_for_xp(std::uint64_t xp);
    /** Counts completed rows/columns/diagonals (0..10) on a 4x4 activity card. */
    [[nodiscard]] static std::uint32_t completed_lines(const ActivityCardState& card);
    /** Required completed tasks for Season 10 chapter 1..5 (from javelindata_chapterdata_season10.datasheet: 2/2/3/3/4). */
    [[nodiscard]] static std::uint32_t chapter_required_tasks(std::uint32_t chapter);

    /** Syncs initial Season 10 replicated state onto character entity when entering the world. */
    void entered(Entity& character);
    /** Rebuilds Entity::seasonSnapshot and touches slots 72 (5485), 73 (5606), and 65 (911) when changed. */
    void sync_entity_snapshot(Entity& character);

    /** Native RPC 5611 handler: redeems a Season 10 Free/Premium/Journey/Chapter reward by (seasonCrc, rewardCrc). */
    [[nodiscard]] bool redeem_reward_by_crc(const std::string& characterId, std::uint32_t seasonCrc, std::uint32_t rewardCrc);
    /** Native RPC 5645 handler: stamps square (row, col) using a wild stamp or completed activity task. */
    [[nodiscard]] SeasonCardResult stamp_square_rpc(const std::string& characterId, std::uint32_t taskCrc,
                                                    std::uint8_t taskIndex, std::uint8_t row, std::uint8_t col,
                                                    bool useWildStamp);

    /** Awards Season XP to characterId, applying SoloTuning::seasonXpMultiplier and 21G Season XP trophies. */
    SeasonXpAwardResult award_xp(const std::string& characterId, std::uint64_t baseAmount, std::string_view source);

    /** Gameplay hooks that award Season XP and advance Activity Card + Journey tasks. */
    void creature_died(const Entity& creature);
    void record_quest_completed(const std::string& characterId, std::uint64_t eventSeasonsXp);
    void record_breach_closed(const std::string& characterId, bool major);
    void record_invasion_cleared(const std::string& characterId, std::uint32_t tier);
    void record_gather(const std::string& characterId, std::uint32_t count = 1);
    void record_craft(const std::string& characterId, std::uint32_t count = 1);

    /** Season Pass reward claims (Free Track default; Premium gated behind SoloTuning::seasonsUnlockPremiumOffline). */
    SeasonClaimResult claim_level(const std::string& characterId, std::uint32_t level, std::string_view track = "free");
    nlohmann::json claim_all_available(const std::string& characterId);

    /** 4x4 Activity Card actions. */
    SeasonCardResult stamp_square(const std::string& characterId, std::uint32_t squareIndex, bool useWildStamp);
    SeasonCardResult complete_card(const std::string& characterId);
    SeasonCardResult reroll_card(const std::string& characterId);

    /** 5-Chapter Journey reward claim. */
    SeasonChapterResult claim_chapter(const std::string& characterId, std::uint32_t chapter);

    /** Full admin/inspection snapshot for a character (or global config if characterId is empty). */
    [[nodiscard]] nlohmann::json snapshot_json(const std::string& characterId);

  private:
    CharacterSeasonState& load_or_init(const std::string& characterId);
    void save(const std::string& characterId, const CharacterSeasonState& state);
    void init_card(ActivityCardState& card, std::uint32_t cardIndex, std::uint32_t seedSalt) const;
    void init_chapters(std::array<JourneyChapter, kJourneyChapterCount>& chapters) const;
    void advance_tasks(const std::string& characterId, CharacterSeasonState& state, SeasonTaskKind kind, std::uint32_t delta);
    void sync_level_and_xp_tasks(CharacterSeasonState& state);
    void check_line_wild_stamps(ActivityCardState& card);
    std::string grant_season_loot(Entity& character, std::uint32_t seed);

    World& m_world;
    std::unordered_map<std::string, CharacterSeasonState> m_cache;
};

} // namespace soulwarden::backend::world

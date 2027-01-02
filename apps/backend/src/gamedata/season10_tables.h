#pragma once

#include <array>
#include <cstdint>
#include <span>

namespace soulwarden::backend::gamedata {

// Verified directly from New World client build 22469132 datasheets (sharedassets/springboardentitites/datatables/seasonsrewards/).
inline constexpr std::uint32_t kSeason10IdCrc = 0x22215AD9U;                   // crc32("season10")
inline constexpr std::uint32_t kActivitiesCurrentTasksGroupCrc = 0x8D0024E9U;  // crc32("activitiescurrenttasks")
inline constexpr std::uint32_t kSeasonPassProgressionCrc = 0x1955870EU;        // crc32("seasonpass")
inline constexpr const char* kEntitlementSeasonPassPurchaseSeason10 = "Entitlement_SeasonPassPurchase_Season10";
inline constexpr std::uint32_t kEntitlementSeasonPassPurchaseSeason10Bit = 3318U;
inline constexpr std::uint32_t kSeason10BitmaskWords = 5U;                     // ceil(291 / 64)
inline constexpr std::uint64_t kSeason10XpPerLevel = 2750ULL;
inline constexpr std::uint64_t kSeason10StampXp = 50ULL;
inline constexpr std::uint64_t kSeason10LineBonusXp = 250ULL;
inline constexpr std::uint64_t kSeason10CardBonusXp = 150ULL;
inline constexpr std::uint32_t kSeason10TasksPerList = 21U;

enum class Season10RewardKind : std::uint8_t {
    freePass = 0,
    premiumPass = 1,
    journeyTask = 2,
    chapterComplete = 3,
};

struct Season10RewardEntry {
    std::uint32_t rewardCrc;
    std::uint16_t rewardIndex;
    Season10RewardKind kind;
    std::uint8_t levelOrChapter;
    std::uint32_t seasonsXp;
    bool requiresPremium;
    const char* rewardId;
    const char* itemId;
};

struct Season10ChapterEntry {
    std::uint8_t chapterIndex;
    std::uint8_t requiredTasks;
    std::uint16_t rewardIndex;
    std::uint32_t rewardCrc;
};

struct Season10JourneyTaskEntry {
    std::uint8_t chapterIndex;
    std::uint16_t statIndex;
    std::uint32_t targetValue;
    std::uint16_t rewardIndex;
    std::uint32_t rewardCrc;
    const char* statId;
};

struct Season10ActivityTaskEntry {
    std::uint32_t taskCrc;
    std::uint8_t category; // 0=Pve, 1=Pvp, 2=Crafting, 3=Gathering, 4=Expedition, 5=Season
    std::uint16_t statIndex;
    std::uint32_t targetValue;
    const char* taskId;
    const char* statId;
};

[[nodiscard]] std::span<const Season10RewardEntry> season10_rewards();
[[nodiscard]] std::span<const Season10ChapterEntry> season10_chapters();
[[nodiscard]] std::span<const Season10JourneyTaskEntry> season10_journey_tasks();
[[nodiscard]] std::span<const Season10ActivityTaskEntry> season10_activity_tasks();

[[nodiscard]] const Season10RewardEntry* find_season10_reward_by_crc(std::uint32_t rewardCrc);
[[nodiscard]] const Season10RewardEntry* find_season10_pass_reward(std::uint32_t level, bool premium);
[[nodiscard]] const Season10RewardEntry* find_season10_chapter_reward(std::uint32_t chapter);
[[nodiscard]] const Season10ActivityTaskEntry* find_season10_activity_task_by_crc(std::uint32_t taskCrc);
[[nodiscard]] std::array<std::uint32_t, kSeason10TasksPerList> season10_activity_list_for_card(std::uint32_t cardIndex);

} // namespace soulwarden::backend::gamedata

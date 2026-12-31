#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <utility>

#include "server/hub/wire.h"
#include "server/rep/item_requests.h"

// Phase 20F-3: native MetaAchievements wire messages (client build 22469132).
// Authoritative spec: native-specs/achievements.md.

namespace soulwarden::backend::server::rep {

/** Client -> server MetaAchievementComponentServerFacet messages. */
inline constexpr std::uint32_t kTypeGetPendingMetaAchievements = 843;      // ServerRequestGetPendingMetaAchievements
inline constexpr std::uint32_t kTypeGetMetaAchievementsSummary = 3092;     // ServerRequestMetaAchievementsSummary
inline constexpr std::uint32_t kTypeGetMetaAchievementsProgress = 3794;    // ServerRequestMetaAchievementsProgressForCategory
inline constexpr std::uint32_t kTypeClearPendingMetaAchievements = 3227;   // ServerRequestClearPendingMetaAchievements

/** Server -> client MetaAchievementComponentClientFacet messages. */
inline constexpr std::uint32_t kTypeMetaAchievementsSummary = 1679;        // ClientReceiveMetaAchievementsSummaryInformation
inline constexpr std::uint32_t kTypeMetaAchievementsProgress = 3800;       // ClientReceiveMetaAchievementsProgress
inline constexpr std::uint32_t kTypeMetaAchievementsUnlocked = 3801;       // ClientMetaAchievementsUnlocked
inline constexpr std::uint32_t kTypeRewardPendingMetaAchievements = 3802;  // ClientOnReceiveRewardPendingMetaAchievements

inline constexpr std::size_t kAchievementHeaderBytes = 16;

/** Live-test flippable constants (see native-specs/achievements.md). */
inline constexpr bool kAchievementIdHashLowercase = true;
inline constexpr bool kAchievementsSummaryUnlockedInFirstList = false;
inline constexpr bool kAchievementsSummaryMinimalEmpty = false;
inline constexpr bool kAchievementsProgressIncludeMapEntries = true;

struct AchievementProgressRequest {
    ComponentCall call;
    std::uint32_t categoryId{0};
};

struct AchievementClearPendingRequest {
    ComponentCall call;
    bool clearAll{false};
};

[[nodiscard]] std::uint32_t achievement_id_crc(std::string_view achievementId);

[[nodiscard]] std::optional<ComponentCall> read_achievement_header_only(std::span<const std::uint8_t> body);
[[nodiscard]] std::optional<AchievementProgressRequest> read_achievement_progress_request(std::span<const std::uint8_t> body);
[[nodiscard]] std::optional<AchievementClearPendingRequest> read_achievement_clear_pending(std::span<const std::uint8_t> body);

[[nodiscard]] hub::Bytes write_meta_achievements_summary(
    std::uint64_t target, std::uint64_t entity,
    std::span<const std::uint32_t> unlockedCrcs,
    std::span<const std::pair<std::uint32_t, std::uint32_t>> categoryPairs = {});

[[nodiscard]] hub::Bytes write_meta_achievements_progress(
    std::uint64_t target, std::uint64_t entity,
    std::span<const std::pair<std::uint32_t, std::uint32_t>> progressEntries,
    std::span<const std::uint32_t> unlockedCrcs);

[[nodiscard]] hub::Bytes write_meta_achievements_unlocked(
    std::uint64_t target, std::uint64_t entity,
    std::span<const std::uint32_t> unlockedCrcs);

[[nodiscard]] hub::Bytes write_reward_pending_meta_achievements(
    std::uint64_t target, std::uint64_t entity,
    std::span<const std::uint32_t> pendingCrcs);

} // namespace soulwarden::backend::server::rep

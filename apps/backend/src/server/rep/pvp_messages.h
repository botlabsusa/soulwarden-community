#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "server/hub/wire.h"
#include "server/rep/item_requests.h"

// Phase 20P: Native PvP flag toggle and match queue wire messages (client build 22469132).
// Authoritative spec: native-specs/pvp.md.

namespace soulwarden::backend::server::rep {

/** Client -> server PvP flag messages (FactionComponentServerFacet, header-only 16 bytes). */
inline constexpr std::uint32_t kTypeRequestTogglePvpFlag = 2525; // FactionComponentServerFacet_RequestTogglePvpFlag
inline constexpr std::uint32_t kTypeRequestEnablePvpFlag = 1129; // FactionComponentServerFacet_RequestEnablePvpFlagFromClient

/** Client -> server PvP queue messages (GameModeParticipantComponentServerFacet). */
inline constexpr std::uint32_t kTypeRequestJoinQueueForGameMode = 3109;         // RequestJoinQueueForGameMode
inline constexpr std::uint32_t kTypeRequestLeaveQueueForGameMode = 1066;        // RequestLeaveQueueForGameMode
inline constexpr std::uint32_t kTypeRequestLeaveQueueForAllGameModes = 2385;    // RequestLeaveQueueForAllGameModes
inline constexpr std::uint32_t kTypeAcceptMatchmakingServiceMatch = 5741;       // AcceptMatchmakingServiceMatch
inline constexpr std::uint32_t kTypeRequestJoinQueueForActivities = 6254;       // deferred: log and ignore
inline constexpr std::uint32_t kTypeRequestJoinQueueForRandomActivities = 6322; // RequestJoinQueueForRandomActivities
inline constexpr std::uint32_t kTypeSetReadiedUpStatus = 6824;                  // SetReadiedUpStatus

/** Server -> client PvP queue replies (GameModeParticipantComponentClientFacet). */
inline constexpr std::uint32_t kTypeOnLeftQueueForGameMode = 4970;     // OnLeftQueueForGameModeMsg
inline constexpr std::uint32_t kTypeOnQueueForGameModeFailed = 3310;   // OnQueueForGameModeFailedMsg

// Phase 21S: PvP Reward Track (4913) C->S RPCs & Mount Races (6044) RPC 6065 (verified client 22469132).
inline constexpr std::uint32_t kTypeRequestPurchasePvpReward = 4932;    // RewardTrackComponentServerFacet_RequestPurchaseReward
inline constexpr std::uint32_t kTypeRequestResetPvpRewardTrack = 4910;  // RewardTrackComponentServerFacet_RequestResetRewardTrack
inline constexpr std::uint32_t kTypeOnQuickCourseEnded = 6065;          // QuickCourseComponent RPC (u32 courseCrc + u8 succeeded)
inline constexpr const char* kQuickCourseComponentName = "RootPlayer/74db50b3-ea29-4b41-b1c4-514beebfa906";

/** Verified lower-case GameModeId CRC-32 values from client build 22469132. */
inline constexpr std::uint32_t kModeCrcArena3v3 = 0x1FAD9D42U;
inline constexpr std::uint32_t kModeCrcOutpostRush = 0x91B99A18U;
inline constexpr std::uint32_t kModeCrcOutpostRushNoPerks = 0x131032EFU; // treated as OutpostRush
inline constexpr std::uint32_t kModeCrcCaptureTheFlag = 0x930FCE8FU;
inline constexpr std::uint32_t kModeCrcWar = 0x6C12ED31U;

/** Request 3109 / 1066: header + u32 game-mode CRC + bool group flag. */
struct PvpQueueModeRequest {
    ComponentCall call;
    std::uint32_t modeCrc{0};
    bool group{false};
};

/** Request 2385: header + two bools. */
struct PvpLeaveAllQueuesRequest {
    ComponentCall call;
    bool first{false};
    bool second{false};
};

/** Request 5741: header + matchId string + accept bool. */
struct PvpAcceptMatchRequest {
    ComponentCall call;
    std::string matchId;
    bool accept{false};
};

/** Request 6254 (Phase 21I, verified client 22469132): header + size(n<=50) + n*u8 + u8 activityType + bool random + bool fill + bool group. */
struct PvpActivitiesQueueRequest {
    ComponentCall call;
    std::vector<std::uint8_t> activities;
    std::uint8_t activityType{0x16};
    bool random{false};
    bool fill{false};
    bool group{false};
};

/** Request 6322 (Phase 21I, verified client 22469132): header + u8 activityType + bool inGroup + bool fill. */
struct PvpRandomActivitiesQueueRequest {
    ComponentCall call;
    std::uint8_t activityType{0x16};
    bool inGroup{false};
    bool fill{false};
};

/** Request 6824 (Phase 21I, verified client 22469132): header + u32 modeCrc + bool ready. */
struct PvpReadyUpRequest {
    ComponentCall call;
    std::uint32_t modeCrc{0};
    bool ready{false};
};

[[nodiscard]] std::optional<std::string_view> pvp_mode_from_crc(std::uint32_t modeCrc);
[[nodiscard]] std::optional<std::string_view> pvp_mode_from_activity_type(std::uint8_t activityType);
[[nodiscard]] std::uint32_t pvp_mode_crc(std::string_view canonicalMode);
[[nodiscard]] std::uint8_t pvp_activity_type(std::string_view canonicalMode);

[[nodiscard]] std::optional<ComponentCall> read_pvp_header_only(std::span<const std::uint8_t> body);
[[nodiscard]] std::optional<PvpQueueModeRequest> read_pvp_queue_mode_request(std::span<const std::uint8_t> body);
[[nodiscard]] std::optional<PvpLeaveAllQueuesRequest> read_pvp_leave_all_queues_request(std::span<const std::uint8_t> body);
[[nodiscard]] std::optional<PvpAcceptMatchRequest> read_pvp_accept_match_request(std::span<const std::uint8_t> body);
[[nodiscard]] std::optional<PvpActivitiesQueueRequest> read_pvp_activities_queue_request(std::span<const std::uint8_t> body);
[[nodiscard]] std::optional<PvpRandomActivitiesQueueRequest> read_pvp_random_activities_queue_request(std::span<const std::uint8_t> body);
[[nodiscard]] std::optional<PvpReadyUpRequest> read_pvp_ready_up_request(std::span<const std::uint8_t> body);

[[nodiscard]] hub::Bytes left_queue_reply_body(std::uint64_t target, std::uint64_t entity,
                                               std::uint32_t modeCrc, std::uint32_t reason = 1U);
[[nodiscard]] hub::Bytes queue_failed_reply_body(std::uint64_t target, std::uint64_t entity, std::uint32_t reason);

/** Phase 21S (verified 0x3701920): 4932 RequestPurchaseReward: header + u8 checkpoint + u32 choice + u32 entryId. */
struct PvpPurchaseRewardRequest {
    ComponentCall call;
    std::uint8_t checkpoint{0};
    std::uint32_t choiceIndex{0};
    std::uint32_t entryId{0};
};

/** Phase 21S (verified 0x3708EC0): 6065 QuickCourseComponent RPC: header + u32 courseCrc + u8 succeeded. */
struct QuickCourseEndedMessage {
    ComponentCall call;
    std::uint32_t courseCrc{0};
    bool succeeded{false};
};

[[nodiscard]] std::optional<PvpPurchaseRewardRequest> read_pvp_purchase_reward_request(std::span<const std::uint8_t> body);
[[nodiscard]] std::optional<QuickCourseEndedMessage> read_quick_course_ended(std::span<const std::uint8_t> body);
[[nodiscard]] hub::Bytes quick_course_ended_body(std::uint64_t target, std::uint64_t entity,
                                                 std::uint32_t courseCrc, bool succeeded);

} // namespace soulwarden::backend::server::rep

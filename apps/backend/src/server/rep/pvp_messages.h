#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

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
inline constexpr std::uint32_t kTypeRequestJoinQueueForRandomActivities = 6322; // deferred: log and ignore

/** Server -> client PvP queue replies (GameModeParticipantComponentClientFacet). */
inline constexpr std::uint32_t kTypeOnLeftQueueForGameMode = 4970;     // OnLeftQueueForGameModeMsg
inline constexpr std::uint32_t kTypeOnQueueForGameModeFailed = 3310;   // OnQueueForGameModeFailedMsg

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

[[nodiscard]] std::optional<std::string_view> pvp_mode_from_crc(std::uint32_t modeCrc);
[[nodiscard]] std::uint32_t pvp_mode_crc(std::string_view canonicalMode);
[[nodiscard]] std::uint8_t pvp_activity_type(std::string_view canonicalMode);

[[nodiscard]] std::optional<ComponentCall> read_pvp_header_only(std::span<const std::uint8_t> body);
[[nodiscard]] std::optional<PvpQueueModeRequest> read_pvp_queue_mode_request(std::span<const std::uint8_t> body);
[[nodiscard]] std::optional<PvpLeaveAllQueuesRequest> read_pvp_leave_all_queues_request(std::span<const std::uint8_t> body);
[[nodiscard]] std::optional<PvpAcceptMatchRequest> read_pvp_accept_match_request(std::span<const std::uint8_t> body);

[[nodiscard]] hub::Bytes left_queue_reply_body(std::uint64_t target, std::uint64_t entity,
                                               std::uint32_t modeCrc, std::uint32_t reason = 1U);
[[nodiscard]] hub::Bytes queue_failed_reply_body(std::uint64_t target, std::uint64_t entity, std::uint32_t reason);

} // namespace soulwarden::backend::server::rep

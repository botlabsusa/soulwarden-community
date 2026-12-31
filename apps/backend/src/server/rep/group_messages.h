#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace soulwarden::backend::server::rep {

// Phase 20F-4: Groups & Group Finder wire IDs verified against client 22469132.
// Client -> Server (GroupsComponentServerFacet):
inline constexpr std::uint32_t kTypeGroupAllActivityLobbyCounts = 5461;
inline constexpr std::uint32_t kTypeGroupActivityLobbyCounts = 5463;
inline constexpr std::uint32_t kTypeGroupFinderGetList = 1960;
inline constexpr std::uint32_t kTypeGroupFinderGetGroup = 1147;
inline constexpr std::uint32_t kTypeGroupFinderCreateGroup = 3509;
inline constexpr std::uint32_t kTypeGroupFinderRemoveGroup = 1683;
inline constexpr std::uint32_t kTypeGroupInvite = 3492;
inline constexpr std::uint32_t kTypeGroupReplyInvite = 3495;
inline constexpr std::uint32_t kTypeGroupWithdrawInvites = 3471;
inline constexpr std::uint32_t kTypeGroupLeave = 2252;
inline constexpr std::uint32_t kTypeGroupChooseRole = 5390;
inline constexpr std::uint32_t kTypeGroupPing = 2407;
inline constexpr std::uint32_t kTypeGroupCancelPing = 3486;
inline constexpr std::uint32_t kTypeGroupTargetPing = 3490;
inline constexpr std::uint32_t kTypeGroupCancelTargetPing = 3491;
inline constexpr std::uint32_t kTypeGroupSetName = 2196;
inline constexpr std::uint32_t kTypeGroupSetLeader = 3502;
inline constexpr std::uint32_t kTypeGroupSetIcon = 3504;
inline constexpr std::uint32_t kTypeGroupSetColor = 3505;
inline constexpr std::uint32_t kTypeGroupSetObjective = 3507;

// Server -> Client (GroupsComponentClientFacet):
inline constexpr std::uint32_t kTypeGroupAllActivityLobbyCountsReply = 5459;
inline constexpr std::uint32_t kTypeGroupActivityLobbyCountsReply = 5458;
inline constexpr std::uint32_t kTypeGroupFinderGetListSuccess = 3461;
inline constexpr std::uint32_t kTypeGroupFinderGetGroupFailed = 1730;
inline constexpr std::uint32_t kTypeGroupFinderCreateGroupFailed = 1089;
inline constexpr std::uint32_t kTypeGroupFinderRemoveGroupSuccess = 3459;
inline constexpr std::uint32_t kTypeGroupReceivedError = 3453;

// Live-test flippable constants (see native-specs/groups.md):
// 5459 accepts count <= 4 (u32[count]); false sends 4 zeros [0,0,0,0], true sends count=0.
inline constexpr bool kGroupLobbyCountsSendEmpty = false;
// Single-byte error code for 1089 (CreateGroupFailed) and 1730 (GetGroupFailed).
inline constexpr std::uint8_t kGroupFinderErrorCode = 1;
// Error code for 3453 (OnReceivedErrorMessage) in solo-offline mode.
inline constexpr std::uint32_t kGroupInviteErrorCode = 1;

struct GroupHeader {
    std::uint64_t target{0};
    std::uint64_t entity{0};
};

struct GroupActivityRequest {
    std::uint64_t target{0};
    std::uint64_t entity{0};
    std::uint8_t activityType{0};
};

struct GroupLeaveRequest {
    std::uint64_t target{0};
    std::uint64_t entity{0};
    std::uint32_t reason{0};
};

struct GroupChooseRoleRequest {
    std::uint64_t target{0};
    std::uint64_t entity{0};
    std::uint8_t role{0};
};

// Reads the 16-byte header (accepts trailing fields for requests whose payload we don't need).
std::optional<GroupHeader> read_group_header(std::span<const std::uint8_t> body);
// Reads an exact 16-byte header-only request (5461, 3486).
std::optional<GroupHeader> read_group_header_only(std::span<const std::uint8_t> body);
// Reads 5463 RequestJoinableLobbyCountsForActivity (header + u8 activityType).
std::optional<GroupActivityRequest> read_group_activity_request(std::span<const std::uint8_t> body);
// Reads 2252 RequestLeaveGroup (header + u32 reason).
std::optional<GroupLeaveRequest> read_group_leave_request(std::span<const std::uint8_t> body);
// Reads 5390 RequestChooseRole (header + u8 role).
std::optional<GroupChooseRoleRequest> read_group_choose_role_request(std::span<const std::uint8_t> body);

// Writes 5459 OnAllActivityJoinableLobbyCountsReceived.
std::vector<std::uint8_t> write_all_activity_lobby_counts(std::uint64_t target, std::uint64_t entity);
// Writes 5458 OnJoinableLobbyCountsForActivityReceived (0 lobbies for activityType).
std::vector<std::uint8_t> write_activity_lobby_counts(std::uint64_t target,
                                                      std::uint64_t entity,
                                                      std::uint8_t activityType);
// Writes 3461 OnGroupFinderGetGroupListSuccess (0 lobbies, empty token, hasMore=false).
std::vector<std::uint8_t> write_group_finder_list_empty(std::uint64_t target, std::uint64_t entity);
// Writes 1089 / 1730 GroupFinder*Failed (header + u8 errorCode).
std::vector<std::uint8_t> write_group_finder_failed(std::uint64_t target,
                                                    std::uint64_t entity,
                                                    std::uint8_t errorCode);
// Writes 3459 OnGroupFinderRemoveGroupSuccess (16-byte header only).
std::vector<std::uint8_t> write_group_header_only(std::uint64_t target, std::uint64_t entity);
// Writes 3453 OnReceivedErrorMessage (header + u32 errorCode + u8(0) absent UUID).
std::vector<std::uint8_t> write_group_error_message(std::uint64_t target,
                                                    std::uint64_t entity,
                                                    std::uint32_t errorCode);

} // namespace soulwarden::backend::server::rep

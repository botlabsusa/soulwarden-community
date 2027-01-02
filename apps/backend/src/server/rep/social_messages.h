#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>

#include "server/hub/wire.h"
#include "server/rep/item_requests.h"

// Phase 21C: persisted friends and block list wire messages (client build 22469132).
// Authoritative spec: native-specs/friends-and-blocks.md.

namespace soulwarden::backend::server::rep {

/** Client -> server friend/block messages (SocialComponentServerFacet). */
inline constexpr std::uint32_t kTypeRequestFriendStatusChange = 6533;  // SocialComponentServerFacet_RequestFriendStatusChangeFromClient
inline constexpr std::uint32_t kTypeSetSocialBlock = 2799;             // SocialComponentServerFacet_SetSocialBlock
inline constexpr std::uint32_t kTypeRequestClearSocialBlock = 2770;    // SocialComponentServerFacet_RequestClearSocialBlock
inline constexpr std::uint32_t kTypeClearAllSocialBlocks = 3412;       // SocialComponentServerFacet_ClearAllSocialBlocks
inline constexpr std::uint32_t kTypeRequestRemoveAllFriends = 4158;    // SocialComponentServerFacet_RequestRemoveAllFriends
inline constexpr std::uint32_t kTypeRequestRemoveAllFriendInvites = 4159; // SocialComponentServerFacet_RequestRemoveAllFriendInvites

/** Server -> client social error message (SocialComponentClientFacet). */
inline constexpr std::uint32_t kTypeSocialOnErrorMessage = 4132;       // SocialComponentClientFacet_OnErrorMessage

inline constexpr std::size_t kSocialCharacterIdLimit = 40;             // verified 0x28 at 0x328C440

/**
 * Live-test flippable: client 22469132 validates statusChange <= 4 at 0x17876F0.
 * Enum member order is marked here so any action code can be reassigned if live testing differs.
 */
inline constexpr std::uint32_t kFriendStatusSendInvite = 0;
inline constexpr std::uint32_t kFriendStatusAcceptInvite = 1;
inline constexpr std::uint32_t kFriendStatusRejectInvite = 2;
inline constexpr std::uint32_t kFriendStatusCancelInvite = 3;
inline constexpr std::uint32_t kFriendStatusRemoveFriend = 4;
inline constexpr std::uint32_t kFriendStatusMax = 4;

/** Marked error codes for 4132 OnErrorMessage (not yet verified against retail error string table). */
inline constexpr std::uint32_t kSocialErrorUnknownTarget = 1;
inline constexpr std::uint32_t kSocialErrorBlocked = 2;
inline constexpr std::uint32_t kSocialErrorLimitReached = 3;
inline constexpr std::uint32_t kSocialErrorInvalidAction = 4;

struct FriendStatusChangeRequest {
    ComponentCall call;
    std::uint32_t statusChange{0};
    std::string targetCharacterId;
};

struct SocialBlockRequest {
    ComponentCall call;
    std::string targetCharacterId;
};

struct SocialRemoveAllRequest {
    ComponentCall call;
    bool flag{false};
};

[[nodiscard]] std::optional<FriendStatusChangeRequest> read_friend_status_change(std::span<const std::uint8_t> body);
[[nodiscard]] std::optional<SocialBlockRequest> read_social_block_request(std::span<const std::uint8_t> body);
[[nodiscard]] std::optional<ComponentCall> read_social_header_only(std::span<const std::uint8_t> body);
[[nodiscard]] std::optional<SocialRemoveAllRequest> read_social_remove_all(std::span<const std::uint8_t> body);

[[nodiscard]] hub::Bytes write_social_error_message(std::uint64_t target, std::uint64_t entity, std::uint32_t errorCode,
                                                    const std::string& message, std::uint64_t param = 0);

/**
 * Encodes a full snapshot of a SocialReplicatedState (4176) string set (fields 4, 5, 6).
 * Empty sets emit the exact 4 bytes {0x00, 0x01, 0x01, 0x00}.
 */
[[nodiscard]] hub::Bytes write_social_string_set(std::span<const std::string> entries);

} // namespace soulwarden::backend::server::rep

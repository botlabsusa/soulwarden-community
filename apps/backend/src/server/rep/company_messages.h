#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "world/companies.h"

namespace soulwarden::backend::server::rep {

// Phase 20F-6 / Phase 21H: GuildsComponent (Companies) wire IDs verified against client 22469132.
// Client -> Server (GuildsComponentServerFacet):
inline constexpr std::uint32_t kTypeGuildGetGuilds = 3639;
inline constexpr std::uint32_t kTypeGuildListByName = 3633;
inline constexpr std::uint32_t kTypeGuildListByMembers = 3635;
inline constexpr std::uint32_t kTypeGuildListByClaims = 3638;
inline constexpr std::uint32_t kTypeGuildNameAvailability = 3632;
inline constexpr std::uint32_t kTypeGuildCreate = 3611;
inline constexpr std::uint32_t kTypeGuildCreateInvite = 3612;
inline constexpr std::uint32_t kTypeGuildGetInvites = 3613;
inline constexpr std::uint32_t kTypeGuildRespondInvite = 118;
inline constexpr std::uint32_t kTypeGuildLeave = 3543;
inline constexpr std::uint32_t kTypeGuildRefreshData = 5492;
inline constexpr std::uint32_t kTypeGuildBatchCreateInvites = 40;
inline constexpr std::uint32_t kTypeGuildEditIcon = 696;
inline constexpr std::uint32_t kTypeGuildDeleteAllInvites = 2104;
inline constexpr std::uint32_t kTypeGuildRemoveMember = 2485;
inline constexpr std::uint32_t kTypeGuildSetMemberRank = 2591;
inline constexpr std::uint32_t kTypeGuildEditMotd = 3348;
inline constexpr std::uint32_t kTypeGuildSetSiegeWindow = 3615;
inline constexpr std::uint32_t kTypeGuildDepositTreasury = 3618;
inline constexpr std::uint32_t kTypeGuildWithdrawTreasury = 3620;
inline constexpr std::uint32_t kTypeGuildSetTreasuryLimit = 3621;

// Server -> Client (GuildsComponentClientFacet):
inline constexpr std::uint32_t kTypeGuildOrderedListReply = 1410;
inline constexpr std::uint32_t kTypeGuildUnorderedListReply = 3610;
inline constexpr std::uint32_t kTypeGuildNameAvailableReply = 2386;
inline constexpr std::uint32_t kTypeGuildDataUpdated = 5429;
inline constexpr std::uint32_t kTypeGuildInviteResponded = 3247;
inline constexpr std::uint32_t kTypeGuildKicked = 3598;
inline constexpr std::uint32_t kTypeGuildEditCrestSucceeded = 1598;
inline constexpr std::uint32_t kTypeGuildCreateFailed = 3542;
inline constexpr std::uint32_t kTypeGuildInviteCreateFailed = 3599;
inline constexpr std::uint32_t kTypeGuildRespondInviteFailed = 286;
inline constexpr std::uint32_t kTypeGuildRequestError = 3087;
inline constexpr std::uint32_t kTypeGuildGetInvitesFailed = 195;
inline constexpr std::uint32_t kTypeGuildLeaveFailed = 3600;
inline constexpr std::uint32_t kTypeGuildSetRankFailed = 3603;
inline constexpr std::uint32_t kTypeGuildRemoveMemberFailed = 3100;
inline constexpr std::uint32_t kTypeGuildDataRequestFailed = 3608;

// Player slice component name (Social child, slot 56).
inline constexpr const char* kGuildsComponentName = "Social/0c61a87f-8f6e-4acc-a20e-db70951a115d";

// Error codes (see native-specs/phase21h-companies.md):
inline constexpr bool kCompanyNameAvailableSolo = false;
inline constexpr std::uint8_t kCompanyCreateFailedCode = 1;
inline constexpr std::uint32_t kCompanyRequestErrorCode = 1;

using GuildRequestUuid = std::array<std::uint8_t, 16>;

struct GuildHeader {
    std::uint64_t target{0};
    std::uint64_t entity{0};
};

struct GuildQueryRequest {
    std::uint64_t target{0};
    std::uint64_t entity{0};
    GuildRequestUuid requestId{};
    std::vector<GuildRequestUuid> guildIds;
};

struct GuildNameAvailabilityRequest {
    std::uint64_t target{0};
    std::uint64_t entity{0};
    GuildRequestUuid requestId{};
    std::string name;
};

struct GuildCreateRequest {
    std::uint64_t target{0};
    std::uint64_t entity{0};
    std::string name;
    world::CompanyCrest crest;
};

struct GuildTargetCharRequest {
    std::uint64_t target{0};
    std::uint64_t entity{0};
    std::string targetCharacterId;
};

struct GuildBatchInvitesRequest {
    std::uint64_t target{0};
    std::uint64_t entity{0};
    std::vector<std::string> targetCharacterIds;
};

struct GuildRespondInviteRequest {
    std::uint64_t target{0};
    std::uint64_t entity{0};
    GuildRequestUuid guildId{};
    bool accept{false};
};

struct GuildSetRankRequest {
    std::uint64_t target{0};
    std::uint64_t entity{0};
    std::string targetCharacterId;
    std::uint8_t rank{0};
};

struct GuildEditIconRequest {
    std::uint64_t target{0};
    std::uint64_t entity{0};
    world::CompanyCrest crest;
};

struct GuildEditMotdRequest {
    std::uint64_t target{0};
    std::uint64_t entity{0};
    std::string motd;
};

std::optional<GuildHeader> read_guild_header(std::span<const std::uint8_t> body);
std::optional<GuildHeader> read_guild_header_only(std::span<const std::uint8_t> body);
std::optional<GuildQueryRequest> read_guild_query_request(std::span<const std::uint8_t> body);
std::optional<GuildQueryRequest> read_guild_get_guilds_request(std::span<const std::uint8_t> body);
std::optional<GuildNameAvailabilityRequest> read_guild_name_availability(std::span<const std::uint8_t> body);
std::optional<GuildCreateRequest> read_guild_create_request(std::span<const std::uint8_t> body);
std::optional<GuildTargetCharRequest> read_guild_target_char_request(std::span<const std::uint8_t> body);
std::optional<GuildBatchInvitesRequest> read_guild_batch_invites_request(std::span<const std::uint8_t> body);
std::optional<GuildRespondInviteRequest> read_guild_respond_invite_request(std::span<const std::uint8_t> body);
std::optional<GuildSetRankRequest> read_guild_set_rank_request(std::span<const std::uint8_t> body);
std::optional<GuildEditIconRequest> read_guild_edit_icon_request(std::span<const std::uint8_t> body);
std::optional<GuildEditMotdRequest> read_guild_edit_motd_request(std::span<const std::uint8_t> body);

std::vector<std::uint8_t> write_guild_ordered_empty(std::uint64_t target,
                                                    std::uint64_t entity,
                                                    const GuildRequestUuid& requestId);
std::vector<std::uint8_t> write_guild_unordered_empty(std::uint64_t target,
                                                      std::uint64_t entity,
                                                      const GuildRequestUuid& requestId);
std::vector<std::uint8_t> write_guild_ordered_list(std::uint64_t target,
                                                   std::uint64_t entity,
                                                   const GuildRequestUuid& requestId,
                                                   std::span<const world::Company> companies);
std::vector<std::uint8_t> write_guild_unordered_list(std::uint64_t target,
                                                     std::uint64_t entity,
                                                     const GuildRequestUuid& requestId,
                                                     std::span<const world::Company> companies);
std::vector<std::uint8_t> write_guild_name_available(std::uint64_t target,
                                                     std::uint64_t entity,
                                                     const GuildRequestUuid& requestId,
                                                     std::string_view name,
                                                     bool available);
std::vector<std::uint8_t> write_guild_data_updated(std::uint64_t target,
                                                   std::uint64_t entity,
                                                   const GuildRequestUuid& guildId);
std::vector<std::uint8_t> write_guild_invite_responded(std::uint64_t target,
                                                       std::uint64_t entity,
                                                       bool accepted);
std::vector<std::uint8_t> write_guild_create_failed(std::uint64_t target,
                                                    std::uint64_t entity,
                                                    std::uint8_t errorCode);
std::vector<std::uint8_t> write_guild_invite_create_failed(std::uint64_t target,
                                                           std::uint64_t entity,
                                                           std::uint32_t errorCode);
std::vector<std::uint8_t> write_guild_respond_invite_failed(std::uint64_t target,
                                                            std::uint64_t entity,
                                                            std::uint32_t errorCode,
                                                            std::string_view context = {},
                                                            std::uint32_t reason = 0);
std::vector<std::uint8_t> write_guild_request_error(std::uint64_t target,
                                                    std::uint64_t entity,
                                                    std::uint32_t errorCode,
                                                    std::string_view context = {});
std::vector<std::uint8_t> write_guild_header_only(std::uint64_t target, std::uint64_t entity);

} // namespace soulwarden::backend::server::rep

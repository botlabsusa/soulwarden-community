#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace soulwarden::backend::server::rep {

// Phase 20F-6: GuildsComponent (Companies) wire IDs verified against client 22469132.
// Client -> Server (GuildsComponentServerFacet):
inline constexpr std::uint32_t kTypeGuildGetGuilds = 3639;
inline constexpr std::uint32_t kTypeGuildListByName = 3633;
inline constexpr std::uint32_t kTypeGuildListByMembers = 3635;
inline constexpr std::uint32_t kTypeGuildListByClaims = 3638;
inline constexpr std::uint32_t kTypeGuildNameAvailability = 3632;
inline constexpr std::uint32_t kTypeGuildCreate = 3611;
inline constexpr std::uint32_t kTypeGuildGetInvites = 3613;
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
inline constexpr std::uint32_t kTypeGuildCreateFailed = 3542;
inline constexpr std::uint32_t kTypeGuildRequestError = 3087;
inline constexpr std::uint32_t kTypeGuildGetInvitesFailed = 195;
inline constexpr std::uint32_t kTypeGuildLeaveFailed = 3600;
inline constexpr std::uint32_t kTypeGuildDataRequestFailed = 3608;

// Live-test flippable constants (see native-specs/companies.md):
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
};

struct GuildNameAvailabilityRequest {
    std::uint64_t target{0};
    std::uint64_t entity{0};
    GuildRequestUuid requestId{};
    std::string name;
};

std::optional<GuildHeader> read_guild_header(std::span<const std::uint8_t> body);
std::optional<GuildHeader> read_guild_header_only(std::span<const std::uint8_t> body);
std::optional<GuildQueryRequest> read_guild_query_request(std::span<const std::uint8_t> body);
std::optional<GuildNameAvailabilityRequest> read_guild_name_availability(std::span<const std::uint8_t> body);

std::vector<std::uint8_t> write_guild_ordered_empty(std::uint64_t target,
                                                    std::uint64_t entity,
                                                    const GuildRequestUuid& requestId);
std::vector<std::uint8_t> write_guild_unordered_empty(std::uint64_t target,
                                                      std::uint64_t entity,
                                                      const GuildRequestUuid& requestId);
std::vector<std::uint8_t> write_guild_name_available(std::uint64_t target,
                                                     std::uint64_t entity,
                                                     const GuildRequestUuid& requestId,
                                                     std::string_view name,
                                                     bool available);
std::vector<std::uint8_t> write_guild_create_failed(std::uint64_t target,
                                                    std::uint64_t entity,
                                                    std::uint8_t errorCode);
std::vector<std::uint8_t> write_guild_request_error(std::uint64_t target,
                                                    std::uint64_t entity,
                                                    std::uint32_t errorCode,
                                                    std::string_view context = {});
std::vector<std::uint8_t> write_guild_header_only(std::uint64_t target, std::uint64_t entity);

} // namespace soulwarden::backend::server::rep

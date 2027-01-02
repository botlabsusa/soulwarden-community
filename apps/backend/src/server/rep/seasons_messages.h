#pragma once

#include <cstdint>
#include <optional>
#include <span>

#include "server/hub/wire.h"
#include "server/rep/item_requests.h"

namespace soulwarden::backend::server::rep {

// Verified directly from New World client build 22469132 (NewWorld.exe + typeindex.json + slice-ids.json).
inline constexpr const char* kSeasonsRewardsComponentName = "SeasonsRewards/1937fe82-e3fc-4f21-9788-8bdfec29a43b";

inline constexpr std::uint32_t kTypeRequestRedeemSeasonsReward = 5611;      // C->S (unmarshal 0x3D8F590)
inline constexpr std::uint32_t kTypeOnRedeemSeasonsRewardResponse = 5629;   // S->C (unmarshal 0x3D914B0)
inline constexpr std::uint32_t kTypeActivitiesRequestStampSquare = 5645;    // C->S (unmarshal 0x3D71930)
inline constexpr std::uint32_t kTypeOnActivitiesStampResponse = 5686;       // S->C (unmarshal 0x3D72710)
inline constexpr std::uint32_t kTypeActivitiesRequestNewCard = 5647;        // C->S (unmarshal 0x3D71860)
inline constexpr std::uint32_t kTypeOnActivitiesNewCardResponse = 5687;     // S->C (unmarshal 0x3D72950)
inline constexpr std::uint32_t kTypeActivitiesRequestReroll = 5648;         // C->S (unmarshal 0x3D71BE0)
inline constexpr std::uint32_t kTypeOnActivitiesRerollResponse = 5688;      // S->C (unmarshal 0x3D72A20)

inline constexpr std::uint32_t kSeasonsResultFailure = 0U;
inline constexpr std::uint32_t kSeasonsResultSuccess = 1U;

struct RedeemSeasonsRewardRequest {
    ComponentCall call;
    std::uint32_t seasonCrc{0};
    std::uint32_t rewardCrc{0};
};

struct ActivitiesStampSquareRequest {
    ComponentCall call;
    std::uint32_t taskCrc{0};
    std::uint8_t taskIndex{0};
    std::uint8_t col{0};
    std::uint8_t row{0};
    bool useWildStamp{false};
};

[[nodiscard]] std::optional<RedeemSeasonsRewardRequest> read_redeem_seasons_reward_request(std::span<const std::uint8_t> body);
[[nodiscard]] std::optional<ActivitiesStampSquareRequest> read_activities_stamp_square_request(std::span<const std::uint8_t> body);
[[nodiscard]] std::optional<ComponentCall> read_seasons_header_only(std::span<const std::uint8_t> body);

[[nodiscard]] hub::Bytes write_redeem_seasons_reward_response(std::uint64_t target, std::uint64_t entity,
                                                              std::uint32_t seasonCrc, std::uint32_t rewardCrc,
                                                              std::uint32_t result);
[[nodiscard]] hub::Bytes write_activities_result_response(std::uint64_t target, std::uint64_t entity,
                                                          std::uint32_t result);

} // namespace soulwarden::backend::server::rep

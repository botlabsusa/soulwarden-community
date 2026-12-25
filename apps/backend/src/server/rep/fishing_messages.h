#pragma once

#include <cstdint>
#include <optional>
#include <span>

#include "server/hub/wire.h"

// Phase 3D: FishingComponent wire RPCs verified from build 22469132 NewWorld.exe + typeindex.json.
//
// ServerFacet (Client -> Server):
//   3173 FishingComponentServerFacet_OpenBaitBoxAction        (target:u64, entity:u64)
//   3175 FishingComponentServerFacet_CloseBaitBoxAction       (target:u64, entity:u64)
//   2309 FishingComponentServerFacet_ApplyBaitAction          (target:u64, entity:u64, baitCrc:u32)
//   5339 FishingComponentServerFacet_OnFishingStateReceived   (target:u64, entity:u64, fishingState:u16)
//
// ClientFacet (Server -> Client):
//    557 FishingComponentClientFacet_OnBaitDataReceived       (target:u64, entity:u64, baitCrc:u32)
//   2444 FishingComponentClientFacet_OnBobberPositionReceived (target:u64, entity:u64, bobberX:f32, bobberY:f32, bobberZ:f32, waterTypeCrc:u32)
//   3172 FishingComponentClientFacet_OnFishingCatchDataReceived (target:u64, entity:u64, catchableIdCrc:u32, behaviorIdCrc:u32, flags:u8, weight:f32, length:f32, extraCount:size)
//   5398 FishingComponentClientFacet_OnNotifyPersonalBest     (target:u64, entity:u64, fishIdCrc:u32)

namespace soulwarden::backend::server::rep {

inline constexpr std::uint32_t kTypeOpenBaitBox = 3173;
inline constexpr std::uint32_t kTypeCloseBaitBox = 3175;
inline constexpr std::uint32_t kTypeApplyBait = 2309;
inline constexpr std::uint32_t kTypeFishingStateReceived = 5339;

inline constexpr std::uint32_t kTypeBaitDataReceived = 557;
inline constexpr std::uint32_t kTypeBobberPositionReceived = 2444;
inline constexpr std::uint32_t kTypeFishingCatchDataReceived = 3172;
inline constexpr std::uint32_t kTypeNotifyPersonalBest = 5398;

struct FishingFacetHeader {
    std::uint64_t target{0};
    std::uint64_t entity{0};
};

struct ApplyBaitRequest {
    std::uint64_t target{0};
    std::uint64_t entity{0};
    std::uint32_t baitCrc{0};
};

struct FishingStateRequest {
    std::uint64_t target{0};
    std::uint64_t entity{0};
    std::uint16_t fishingState{0};
};

struct BobberPositionMessage {
    std::uint64_t target{0};
    std::uint64_t entity{0};
    float bobberX{0.0F};
    float bobberY{0.0F};
    float bobberZ{0.0F};
    std::uint32_t waterTypeCrc{0};
};

struct FishingCatchDataMessage {
    std::uint64_t target{0};
    std::uint64_t entity{0};
    std::uint32_t catchableIdCrc{0};
    std::uint32_t behaviorIdCrc{0};
    std::uint8_t flags{0};
    float weightLbs{0.0F};
    float lengthIn{0.0F};
    std::uint32_t extraCount{0};
};

[[nodiscard]] std::optional<FishingFacetHeader> read_fishing_header(std::span<const std::uint8_t> body);
[[nodiscard]] std::optional<ApplyBaitRequest> read_apply_bait_request(std::span<const std::uint8_t> body);
[[nodiscard]] std::optional<FishingStateRequest> read_fishing_state_request(std::span<const std::uint8_t> body);

[[nodiscard]] hub::Bytes fishing_header_body(std::uint64_t target, std::uint64_t entity);
[[nodiscard]] hub::Bytes apply_bait_body(std::uint64_t target, std::uint64_t entity, std::uint32_t baitCrc);
[[nodiscard]] hub::Bytes fishing_state_body(std::uint64_t target, std::uint64_t entity, std::uint16_t fishingState);

[[nodiscard]] hub::Bytes bait_data_received_body(std::uint64_t target, std::uint64_t entity, std::uint32_t baitCrc);
[[nodiscard]] hub::Bytes bobber_position_body(const BobberPositionMessage& msg);
[[nodiscard]] hub::Bytes fishing_catch_data_body(const FishingCatchDataMessage& msg);
[[nodiscard]] hub::Bytes notify_personal_best_body(std::uint64_t target, std::uint64_t entity, std::uint32_t fishIdCrc);

[[nodiscard]] std::optional<BobberPositionMessage> read_bobber_position_body(std::span<const std::uint8_t> body);
[[nodiscard]] std::optional<FishingCatchDataMessage> read_fishing_catch_data_body(std::span<const std::uint8_t> body);

} // namespace soulwarden::backend::server::rep

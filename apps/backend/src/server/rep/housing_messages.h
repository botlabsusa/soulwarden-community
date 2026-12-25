#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>

#include "server/hub/wire.h"
#include "world/ids.h"

// Phase 3C: PlayerHousingComponent wire RPCs verified from build 22469132 NewWorld.exe + typeindex.json.
//
// ServerFacet (Client -> Server):
//   3700 PlayerHousingComponentServerFacet_ClientRequestBuyHome            (target:u64, entity:u64)
//   3701 PlayerHousingComponentServerFacet_ClientRequestAbandonHome        (target:u64, entity:u64)
//    544 PlayerHousingComponentServerFacet_ClientRequestEnterPlot          (target:u64, entity:u64, plotGuid:16, houseId:u64)
//   2149 PlayerHousingComponentServerFacet_ClientRequestExitPlot           (target:u64, entity:u64, plotGuid:16, houseId:u64, extra:u64)
//   3712 PlayerHousingComponentServerFacet_ClientRequestFastTravelHome     (target:u64, entity:u64, plotGuid:16, houseId:u64, extra:u64)
//   1998 PlayerHousingComponentServerFacet_ClientRequestResetCooldown      (target:u64, entity:u64, plotGuid:16, houseId:u64, extra:u64)
//   3716 PlayerHousingComponentServerFacet_ClientRequestPayTaxes           (target:u64, entity:u64, plotGuid:16, houseId:u64, extra:u64)
//   3081 PlayerHousingComponentServerFacet_ClientRequestTaxesDue           (target:u64, entity:u64, plotGuid:16, houseId:u64, extra:u64)
//   3277 PlayerHousingComponentServerFacet_PlaceNewItem                    (target:u64, entity:u64, bagSlot:u32, pos:3*f32, rot:4*f32, ...)
//   3723 PlayerHousingComponentServerFacet_MoveItem                        (target:u64, entity:u64, placedId:u16, pos:3*f32, rot:4*f32, ...)
//   1435 PlayerHousingComponentServerFacet_RemoveItem                      (target:u64, entity:u64, placedId:u16, ...)
//   5490 PlayerHousingComponentServerFacet_ClientRequestRemoveAllFurniture (target:u64, entity:u64, ...)
//
// ClientFacet (Server -> Client):
//   3694 PlayerHousingComponentClientFacet_ClientReceiveTaxesDue           (target:u64, entity:u64, taxesDue:u32)
//    952 PlayerHousingComponentClientFacet_PayTaxRequestFinished           (target:u64, entity:u64, success:u8)
//   3691 PlayerHousingComponentClientFacet_PlaceNewItemResult              (target:u64, entity:u64, resultCode:u8, placedId:u16)
//    892 PlayerHousingComponentClientFacet_MoveItemResult                  (target:u64, entity:u64, resultCode:u8, placedId:u16)
//   3046 PlayerHousingComponentClientFacet_RemoveItemResult                (target:u64, entity:u64, resultCode:u8, placedId:u16)

namespace soulwarden::backend::server::rep {

inline constexpr std::uint32_t kTypeBuyHome = 3700;
inline constexpr std::uint32_t kTypeAbandonHome = 3701;
inline constexpr std::uint32_t kTypeEnterPlot = 544;
inline constexpr std::uint32_t kTypeExitPlot = 2149;
inline constexpr std::uint32_t kTypeFastTravelHome = 3712;
inline constexpr std::uint32_t kTypeResetHouseCooldown = 1998;
inline constexpr std::uint32_t kTypePayTaxes = 3716;
inline constexpr std::uint32_t kTypeTaxesDue = 3081;
inline constexpr std::uint32_t kTypePlaceNewHouseItem = 3277;
inline constexpr std::uint32_t kTypeMoveHouseItem = 3723;
inline constexpr std::uint32_t kTypeRemoveHouseItem = 1435;
inline constexpr std::uint32_t kTypeRemoveAllFurniture = 5490;

inline constexpr std::uint32_t kTypeReceiveTaxesDue = 3694;
inline constexpr std::uint32_t kTypePayTaxFinished = 952;
inline constexpr std::uint32_t kTypePlaceHouseItemResult = 3691;
inline constexpr std::uint32_t kTypeMoveHouseItemResult = 892;
inline constexpr std::uint32_t kTypeRemoveHouseItemResult = 3046;

struct HousingFacetHeader {
    std::uint64_t target{0};
    std::uint64_t entity{0};
};

struct HousingPlotRequest {
    std::uint64_t target{0};
    std::uint64_t entity{0};
    std::array<std::uint8_t, 16> plotGuid{};
    std::uint64_t houseId{0};
    std::uint64_t extra{0};
};

struct PlaceHouseItemRequest {
    std::uint64_t target{0};
    std::uint64_t entity{0};
    std::uint32_t bagSlot{0};
    float posX{0.0F};
    float posY{0.0F};
    float posZ{0.0F};
    float rotX{0.0F};
    float rotY{0.0F};
    float rotZ{0.0F};
    float rotW{1.0F};
};

struct MoveHouseItemRequest {
    std::uint64_t target{0};
    std::uint64_t entity{0};
    std::uint16_t placedId{0};
    float posX{0.0F};
    float posY{0.0F};
    float posZ{0.0F};
    float rotX{0.0F};
    float rotY{0.0F};
    float rotZ{0.0F};
    float rotW{1.0F};
};

struct RemoveHouseItemRequest {
    std::uint64_t target{0};
    std::uint64_t entity{0};
    std::uint16_t placedId{0};
};

[[nodiscard]] std::optional<HousingFacetHeader> read_housing_header(std::span<const std::uint8_t> body);
[[nodiscard]] std::optional<HousingPlotRequest> read_housing_plot_request(std::span<const std::uint8_t> body, bool hasExtraU64);
[[nodiscard]] std::optional<PlaceHouseItemRequest> read_place_house_item_request(std::span<const std::uint8_t> body);
[[nodiscard]] std::optional<MoveHouseItemRequest> read_move_house_item_request(std::span<const std::uint8_t> body);
[[nodiscard]] std::optional<RemoveHouseItemRequest> read_remove_house_item_request(std::span<const std::uint8_t> body);

[[nodiscard]] hub::Bytes receive_taxes_due_body(std::uint64_t target, std::uint64_t entity, std::uint32_t taxesDueCents);
[[nodiscard]] hub::Bytes pay_tax_finished_body(std::uint64_t target, std::uint64_t entity, bool success);
[[nodiscard]] hub::Bytes house_item_result_body(std::uint64_t target, std::uint64_t entity, std::uint8_t resultCode,
                                                std::uint16_t placedId);

} // namespace soulwarden::backend::server::rep


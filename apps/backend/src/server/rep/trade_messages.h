#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace soulwarden::backend::server::rep {

// Phase 20F-5: P2PTradeComponent wire IDs verified against client 22469132.
// Client -> Server (P2PTradeComponentServerFacet):
inline constexpr std::uint32_t kTypeTradeUpdateOfferedCoin = 122;
inline constexpr std::uint32_t kTypeTradeUpdateOfferedItems = 1437;
inline constexpr std::uint32_t kTypeTradeLockInOffer = 4202;
inline constexpr std::uint32_t kTypeTradeCancelOfferLockIn = 5263;
inline constexpr std::uint32_t kTypeTradeConfirm = 495;
inline constexpr std::uint32_t kTypeTradeCancel = 4252;

// Server -> Client (P2PTradeComponentClientFacet), all sharing unmarshaler 0x26d52a0 (header + u32):
inline constexpr std::uint32_t kTypeTradeUpdateOfferedCoinResp = 4253;
inline constexpr std::uint32_t kTypeTradeUpdateOfferedItemsResp = 688;
inline constexpr std::uint32_t kTypeTradeLockInOfferResp = 3364;
inline constexpr std::uint32_t kTypeTradeCancelOfferLockInResp = 5264;
inline constexpr std::uint32_t kTypeTradeConfirmResp = 4254;
inline constexpr std::uint32_t kTypeTradeSessionEnded = 2179;

// Live-test flippable constants (see native-specs/trade.md):
inline constexpr std::uint32_t kP2PTradeNoSessionErrorCode = 1;
inline constexpr bool kP2PTradeCancelEchoReason = true;
inline constexpr std::uint32_t kP2PTradeEndedDefaultReason = 0;

struct TradeHeader {
    std::uint64_t target{0};
    std::uint64_t entity{0};
};

struct TradeCancelRequest {
    std::uint64_t target{0};
    std::uint64_t entity{0};
    std::uint32_t reason{0};
};

std::optional<TradeHeader> read_trade_header(std::span<const std::uint8_t> body);
std::optional<TradeHeader> read_trade_header_only(std::span<const std::uint8_t> body);
std::optional<TradeCancelRequest> read_trade_cancel_request(std::span<const std::uint8_t> body);

// Writes 4253 / 688 / 3364 / 5264 / 4254 / 2179 (16-byte header + u32 code).
std::vector<std::uint8_t> write_trade_code_response(std::uint64_t target,
                                                    std::uint64_t entity,
                                                    std::uint32_t code);

} // namespace soulwarden::backend::server::rep

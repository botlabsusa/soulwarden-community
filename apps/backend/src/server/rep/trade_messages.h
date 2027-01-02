#pragma once

#include <cstdint>
#include <string>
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
// Phase 21E client-22469132 verified server->client notifications:
inline constexpr std::uint32_t kTypeTradeSessionStarted = 2652;
inline constexpr std::uint32_t kTypeTradeOtherPlayerConfirmed = 3506;

// Phase 21E client-22469132 verified Generic Invite wire IDs (slot 58):
inline constexpr std::uint32_t kTypeGenericInviteSend = 3404;
inline constexpr std::uint32_t kTypeGenericInviteReply = 3406;
inline constexpr std::uint32_t kTypeGenericInviteFailed = 2454;

// Verified slice-ids.json component names on Social entity (slots 58 & 59):
inline constexpr const char* kGenericInviteComponentName = "Social/dcbf75d3-a2b8-4ebf-ac79-c129b04ed8dc";
inline constexpr const char* kP2PTradeComponentName = "Social/1f2752a0-a122-4aba-a48b-4db039640df4";

// Live-test flippable constants (see native-specs/trade.md):
inline constexpr std::uint32_t kP2PTradeNoSessionErrorCode = 1;
inline constexpr bool kP2PTradeCancelEchoReason = true;
inline constexpr std::uint32_t kP2PTradeEndedDefaultReason = 0;

struct TradeHeader {
    std::uint64_t target{0};
    std::uint64_t entity{0};
};

struct TradeUpdateCoinRequest {
    std::uint64_t target{0};
    std::uint64_t entity{0};
    std::uint64_t coin{0};
};

struct TradeItemEntry {
    std::string instanceIdHex;
    std::uint64_t quantity{0};
};

struct TradeUpdateItemsRequest {
    std::uint64_t target{0};
    std::uint64_t entity{0};
    std::vector<TradeItemEntry> items;
};

struct TradeCancelRequest {
    std::uint64_t target{0};
    std::uint64_t entity{0};
    std::uint32_t reason{0};
};

std::optional<TradeHeader> read_trade_header(std::span<const std::uint8_t> body);
std::optional<TradeHeader> read_trade_header_only(std::span<const std::uint8_t> body);
std::optional<TradeUpdateCoinRequest> read_trade_update_coin_request(std::span<const std::uint8_t> body);
std::optional<TradeUpdateItemsRequest> read_trade_update_items_request(std::span<const std::uint8_t> body);
std::optional<TradeCancelRequest> read_trade_cancel_request(std::span<const std::uint8_t> body);

struct GenericInviteSendRequest {
    std::uint64_t target{0};
    std::uint64_t entity{0};
    std::uint32_t activityCrc{0};
    std::uint8_t forwardType{0};
    std::string targetCharacterId;
};

struct GenericInviteReplyRequest {
    std::uint64_t target{0};
    std::uint64_t entity{0};
    bool accept{false};
};

// Phase 21E generic invite codecs (3404 / 3406 / 2454):
std::optional<GenericInviteSendRequest> read_generic_invite_send_request(std::span<const std::uint8_t> body);
std::optional<GenericInviteReplyRequest> read_generic_invite_reply_request(std::span<const std::uint8_t> body);
std::vector<std::uint8_t> write_generic_invite_failed(std::uint64_t target,
                                                      std::uint64_t entity,
                                                      std::uint32_t activityCrc,
                                                      std::uint32_t reason);

// Phase 21E trade notifications (2652 OnTradeSessionStarted / 3506 OnOtherPlayerConfirmed):
std::vector<std::uint8_t> write_trade_session_started(std::uint64_t target,
                                                      std::uint64_t entity,
                                                      std::string_view partnerCharacterId);
std::vector<std::uint8_t> write_trade_other_confirmed(std::uint64_t target,
                                                      std::uint64_t entity);

// Writes 4253 / 688 / 3364 / 5264 / 4254 / 2179 (16-byte header + u32 code).
std::vector<std::uint8_t> write_trade_code_response(std::uint64_t target,
                                                    std::uint64_t entity,
                                                    std::uint32_t code);

} // namespace soulwarden::backend::server::rep

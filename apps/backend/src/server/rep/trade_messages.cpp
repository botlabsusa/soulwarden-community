#include "server/rep/trade_messages.h"

#include <array>

#include "server/hub/wire.h"

namespace soulwarden::backend::server::rep {
namespace {
std::string hex16(const std::array<std::uint8_t, 16>& bytes) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out(32U, '0');
    for (std::size_t i = 0; i < 16U; ++i) {
        out[i * 2U] = kHex[(bytes[i] >> 4U) & 0x0FU];
        out[i * 2U + 1U] = kHex[bytes[i] & 0x0FU];
    }
    return out;
}
} // namespace

std::optional<TradeHeader> read_trade_header(std::span<const std::uint8_t> body) {
    if (body.size() < 16U) {
        return std::nullopt;
    }
    hub::Reader r(body);
    TradeHeader out;
    out.target = r.u64();
    out.entity = r.u64();
    if (!r.ok()) {
        return std::nullopt;
    }
    return out;
}

std::optional<TradeHeader> read_trade_header_only(std::span<const std::uint8_t> body) {
    if (body.size() != 16U) {
        return std::nullopt;
    }
    return read_trade_header(body);
}


std::optional<TradeUpdateCoinRequest> read_trade_update_coin_request(std::span<const std::uint8_t> body) {
    if (body.size() < 24U) {
        return std::nullopt;
    }
    hub::Reader r(body);
    TradeUpdateCoinRequest out;
    out.target = r.u64();
    out.entity = r.u64();
    out.coin = r.u64();
    if (!r.ok()) {
        return std::nullopt;
    }
    return out;
}

std::optional<TradeUpdateItemsRequest> read_trade_update_items_request(std::span<const std::uint8_t> body) {
    if (body.size() < 17U) {
        return std::nullopt;
    }
    hub::Reader r(body);
    TradeUpdateItemsRequest out;
    out.target = r.u64();
    out.entity = r.u64();
    const std::size_t count = r.size();
    if (!r.ok() || count > 64U) {
        return std::nullopt;
    }
    out.items.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        std::array<std::uint8_t, 16> uuid{};
        for (std::uint8_t& b : uuid) {
            b = r.u8();
        }
        const std::uint64_t qty = r.u64();
        if (!r.ok()) {
            return std::nullopt;
        }
        out.items.push_back(TradeItemEntry{hex16(uuid), qty});
    }
    return out;
}

std::optional<TradeCancelRequest> read_trade_cancel_request(std::span<const std::uint8_t> body) {
    if (body.size() != 20U) {
        return std::nullopt;
    }
    hub::Reader r(body);
    TradeCancelRequest out;
    out.target = r.u64();
    out.entity = r.u64();
    out.reason = r.u32();
    if (!r.ok() || r.left() != 0U) {
        return std::nullopt;
    }
    return out;
}

namespace {
std::array<std::uint8_t, 16> parse_uuid_bytes(std::string_view text) {
    std::array<std::uint8_t, 16> out{};
    std::size_t nibbles = 0;
    for (char ch : text) {
        if (ch == '-' || ch == '{' || ch == '}') {
            continue;
        }
        std::uint8_t v = 0;
        if (ch >= '0' && ch <= '9') {
            v = static_cast<std::uint8_t>(ch - '0');
        } else if (ch >= 'a' && ch <= 'f') {
            v = static_cast<std::uint8_t>(10 + (ch - 'a'));
        } else if (ch >= 'A' && ch <= 'F') {
            v = static_cast<std::uint8_t>(10 + (ch - 'A'));
        } else {
            break;
        }
        if (nibbles >= 32U) {
            break;
        }
        if ((nibbles & 1U) == 0U) {
            out[nibbles >> 1U] = static_cast<std::uint8_t>(v << 4U);
        } else {
            out[nibbles >> 1U] |= v;
        }
        ++nibbles;
    }
    return out;
}
} // namespace

std::optional<GenericInviteSendRequest> read_generic_invite_send_request(std::span<const std::uint8_t> body) {
    if (body.size() < 22U) {
        return std::nullopt;
    }
    hub::Reader r(body);
    GenericInviteSendRequest out;
    out.target = r.u64();
    out.entity = r.u64();
    out.activityCrc = r.u32();
    out.forwardType = r.u8();
    const std::size_t len = r.size();
    if (!r.ok() || len > 40U || r.left() < len) {
        return std::nullopt;
    }
    out.targetCharacterId.resize(len);
    for (std::size_t i = 0; i < len; ++i) {
        out.targetCharacterId[i] = static_cast<char>(r.u8());
    }
    if (!r.ok()) {
        return std::nullopt;
    }
    return out;
}

std::optional<GenericInviteReplyRequest> read_generic_invite_reply_request(std::span<const std::uint8_t> body) {
    if (body.size() != 17U) {
        return std::nullopt;
    }
    hub::Reader r(body);
    GenericInviteReplyRequest out;
    out.target = r.u64();
    out.entity = r.u64();
    out.accept = r.u8() != 0U;
    if (!r.ok() || r.left() != 0U) {
        return std::nullopt;
    }
    return out;
}

std::vector<std::uint8_t> write_generic_invite_failed(std::uint64_t target,
                                                      std::uint64_t entity,
                                                      std::uint32_t activityCrc,
                                                      std::uint32_t reason) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.u32(activityCrc);
    w.u32(reason);
    return w.data();
}

std::vector<std::uint8_t> write_trade_session_started(std::uint64_t target,
                                                      std::uint64_t entity,
                                                      std::string_view partnerCharacterId) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.u8(0x05U);
    w.raw(parse_uuid_bytes(partnerCharacterId));
    return w.data();
}

std::vector<std::uint8_t> write_trade_other_confirmed(std::uint64_t target,
                                                      std::uint64_t entity) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    return w.data();
}

std::vector<std::uint8_t> write_trade_code_response(std::uint64_t target,
                                                    std::uint64_t entity,
                                                    std::uint32_t code) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.u32(code);
    return w.data();
}

} // namespace soulwarden::backend::server::rep

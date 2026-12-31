#include "server/rep/trade_messages.h"

#include "server/hub/wire.h"

namespace soulwarden::backend::server::rep {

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

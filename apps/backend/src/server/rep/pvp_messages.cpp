#include "server/rep/pvp_messages.h"

namespace soulwarden::backend::server::rep {

std::optional<std::string_view> pvp_mode_from_crc(std::uint32_t modeCrc) {
    switch (modeCrc) {
    case kModeCrcArena3v3:
        return std::string_view{"Arena3v3"};
    case kModeCrcOutpostRush:
    case kModeCrcOutpostRushNoPerks:
        return std::string_view{"OutpostRush"};
    case kModeCrcCaptureTheFlag:
        return std::string_view{"CaptureTheFlag"};
    case kModeCrcWar:
        return std::string_view{"War"};
    default:
        return std::nullopt;
    }
}

std::uint32_t pvp_mode_crc(std::string_view canonicalMode) {
    if (canonicalMode == "Arena3v3") {
        return kModeCrcArena3v3;
    }
    if (canonicalMode == "OutpostRush") {
        return kModeCrcOutpostRush;
    }
    if (canonicalMode == "CaptureTheFlag") {
        return kModeCrcCaptureTheFlag;
    }
    if (canonicalMode == "War") {
        return kModeCrcWar;
    }
    return 0;
}

std::uint8_t pvp_activity_type(std::string_view canonicalMode) {
    if (canonicalMode == "OutpostRush") {
        return 0;
    }
    if (canonicalMode == "Arena3v3") {
        return 2;
    }
    if (canonicalMode == "CaptureTheFlag") {
        return 4;
    }
    return 0x16;
}

std::optional<ComponentCall> read_pvp_header_only(std::span<const std::uint8_t> body) {
    if (body.size() != 16) {
        return std::nullopt;
    }
    hub::Reader rd(body);
    ComponentCall call;
    call.target = rd.u64();
    call.entity = rd.u64();
    if (!rd.ok() || rd.left() != 0) {
        return std::nullopt;
    }
    return call;
}

std::optional<PvpQueueModeRequest> read_pvp_queue_mode_request(std::span<const std::uint8_t> body) {
    if (body.size() != 21) {
        return std::nullopt;
    }
    hub::Reader rd(body);
    PvpQueueModeRequest req;
    req.call.target = rd.u64();
    req.call.entity = rd.u64();
    req.modeCrc = rd.u32();
    const std::uint8_t g = rd.u8();
    if (!rd.ok() || rd.left() != 0 || g > 1) {
        return std::nullopt;
    }
    req.group = g != 0;
    return req;
}

std::optional<PvpLeaveAllQueuesRequest> read_pvp_leave_all_queues_request(std::span<const std::uint8_t> body) {
    if (body.size() != 18) {
        return std::nullopt;
    }
    hub::Reader rd(body);
    PvpLeaveAllQueuesRequest req;
    req.call.target = rd.u64();
    req.call.entity = rd.u64();
    const std::uint8_t a = rd.u8();
    const std::uint8_t b = rd.u8();
    if (!rd.ok() || rd.left() != 0 || a > 1 || b > 1) {
        return std::nullopt;
    }
    req.first = a != 0;
    req.second = b != 0;
    return req;
}

std::optional<PvpAcceptMatchRequest> read_pvp_accept_match_request(std::span<const std::uint8_t> body) {
    if (body.size() < 18) {
        return std::nullopt;
    }
    hub::Reader rd(body);
    PvpAcceptMatchRequest req;
    req.call.target = rd.u64();
    req.call.entity = rd.u64();
    req.matchId = rd.string();
    const std::uint8_t accept = rd.u8();
    if (!rd.ok() || rd.left() != 0 || accept > 1) {
        return std::nullopt;
    }
    req.accept = accept != 0;
    return req;
}

hub::Bytes left_queue_reply_body(std::uint64_t target, std::uint64_t entity, std::uint32_t modeCrc, std::uint32_t reason) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.u32(modeCrc);
    w.u32(reason);
    return w.data();
}

hub::Bytes queue_failed_reply_body(std::uint64_t target, std::uint64_t entity, std::uint32_t reason) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.u32(reason);
    return w.data();
}

} // namespace soulwarden::backend::server::rep

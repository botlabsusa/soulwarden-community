#include "server/rep/group_messages.h"

#include <cmath>

#include "server/hub/wire.h"

namespace soulwarden::backend::server::rep {

namespace {
world::PingData read_ping_fields(hub::Reader& r) {
    world::PingData p;
    p.type = r.u8();
    for (float& v : p.position) v = r.f32();
    return p;
}
} // namespace

std::optional<GroupPingRequest> read_group_ping_request(std::span<const std::uint8_t> body) {
    if (body.size() != 30U) return std::nullopt;
    hub::Reader r(body);
    GroupPingRequest out;
    out.header.target = r.u64();
    out.header.entity = r.u64();
    out.ping = read_ping_fields(r);
    const std::uint8_t shout = r.u8();
    if (!r.ok() || out.ping.type > world::kPingTypeMax || shout > 1U) return std::nullopt;
    for (const float v : out.ping.position) {
        if (!std::isfinite(v)) return std::nullopt;
    }
    out.ping.shout = shout != 0U;
    return out;
}

std::optional<GroupTargetPingRequest> read_group_target_ping_request(std::span<const std::uint8_t> body) {
    if (body.size() != 24U) return std::nullopt;
    hub::Reader r(body);
    GroupTargetPingRequest out;
    out.header.target = r.u64();
    out.header.entity = r.u64();
    out.targetId = r.u64();
    if (!r.ok()) return std::nullopt;
    return out;
}

std::vector<std::uint8_t> write_ping_data(const world::PingData& ping) {
    hub::Writer w;
    w.u8(ping.type);
    for (const float v : ping.position) w.f32(v);
    w.boolean(ping.shout);
    w.u8(ping.count);
    return w.data();
}

std::vector<std::uint8_t> write_leader_ping_data(const world::LeaderPingData& ping) {
    auto out = write_ping_data(ping.ping);
    out.push_back(ping.memberIndex);
    return out;
}

std::vector<std::uint8_t> write_target_ping_data(const world::TargetPingData& ping) {
    hub::Writer w;
    w.u64(ping.target);
    w.u8(ping.count);
    return w.data();
}

std::optional<world::PingData> read_ping_data(std::span<const std::uint8_t> data) {
    if (data.size() != 15U) return std::nullopt;
    hub::Reader r(data);
    world::PingData p = read_ping_fields(r);
    const std::uint8_t shout = r.u8();
    p.shout = shout != 0U;
    p.count = r.u8();
    if (!r.ok() || p.type > world::kPingTypeMax || shout > 1U) return std::nullopt;
    return p;
}

std::optional<world::LeaderPingData> read_leader_ping_data(std::span<const std::uint8_t> data) {
    if (data.size() != 16U) return std::nullopt;
    const auto p = read_ping_data(data.first(15));
    if (!p) return std::nullopt;
    return world::LeaderPingData{*p, data[15]};
}

std::optional<world::TargetPingData> read_target_ping_data(std::span<const std::uint8_t> data) {
    if (data.size() != 9U) return std::nullopt;
    hub::Reader r(data);
    world::TargetPingData p;
    p.target = r.u64();
    p.count = r.u8();
    if (!r.ok()) return std::nullopt;
    return p;
}

std::optional<GroupHeader> read_group_header(std::span<const std::uint8_t> body) {
    if (body.size() < 16U) {
        return std::nullopt;
    }
    hub::Reader r(body);
    GroupHeader out;
    out.target = r.u64();
    out.entity = r.u64();
    if (!r.ok()) {
        return std::nullopt;
    }
    return out;
}

std::optional<GroupHeader> read_group_header_only(std::span<const std::uint8_t> body) {
    if (body.size() != 16U) {
        return std::nullopt;
    }
    return read_group_header(body);
}

std::optional<GroupActivityRequest> read_group_activity_request(std::span<const std::uint8_t> body) {
    if (body.size() != 17U) {
        return std::nullopt;
    }
    hub::Reader r(body);
    GroupActivityRequest out;
    out.target = r.u64();
    out.entity = r.u64();
    out.activityType = r.u8();
    if (!r.ok() || r.left() != 0U) {
        return std::nullopt;
    }
    return out;
}

std::optional<GroupLeaveRequest> read_group_leave_request(std::span<const std::uint8_t> body) {
    if (body.size() != 20U) {
        return std::nullopt;
    }
    hub::Reader r(body);
    GroupLeaveRequest out;
    out.target = r.u64();
    out.entity = r.u64();
    out.reason = r.u32();
    if (!r.ok() || r.left() != 0U) {
        return std::nullopt;
    }
    return out;
}


std::optional<GroupInviteRequest> read_group_invite_request(std::span<const std::uint8_t> body) {
    if (body.size() < 16U) {
        return std::nullopt;
    }
    hub::Reader r(body);
    GroupInviteRequest out;
    out.target = r.u64();
    out.entity = r.u64();
    if (!r.ok()) {
        return std::nullopt;
    }
    if (r.left() > 0U) {
        out.targetIdOrName = r.string();
        if (!r.ok()) {
            return std::nullopt;
        }
        if (r.left() >= 16U) {
            for (std::uint8_t& b : out.uuid) {
                b = r.u8();
            }
            if (!r.ok()) {
                return std::nullopt;
            }
        }
        if (r.left() >= 1U) {
            out.isRaid = (r.u8() != 0U);
        }
    }
    return out;
}

std::optional<GroupReplyInviteRequest> read_group_reply_invite_request(std::span<const std::uint8_t> body) {
    if (body.size() < 36U) {
        return std::nullopt;
    }
    hub::Reader r(body);
    GroupReplyInviteRequest out;
    out.target = r.u64();
    out.entity = r.u64();
    for (std::uint8_t& b : out.inviteUuid) {
        b = r.u8();
    }
    out.reply = r.u32();
    if (!r.ok()) {
        return std::nullopt;
    }
    return out;
}

std::optional<GroupTargetRequest> read_group_target_request(std::span<const std::uint8_t> body) {
    if (body.size() < 16U) {
        return std::nullopt;
    }
    hub::Reader r(body);
    GroupTargetRequest out;
    out.target = r.u64();
    out.entity = r.u64();
    if (!r.ok()) {
        return std::nullopt;
    }
    if (r.left() > 0U) {
        out.targetIdOrName = r.string();
        if (!r.ok()) {
            return std::nullopt;
        }
    }
    return out;
}

std::optional<GroupChooseRoleRequest> read_group_choose_role_request(std::span<const std::uint8_t> body) {
    if (body.size() != 17U) {
        return std::nullopt;
    }
    hub::Reader r(body);
    GroupChooseRoleRequest out;
    out.target = r.u64();
    out.entity = r.u64();
    out.role = r.u8();
    if (!r.ok() || r.left() != 0U) {
        return std::nullopt;
    }
    return out;
}

std::vector<std::uint8_t> write_all_activity_lobby_counts(std::uint64_t target, std::uint64_t entity) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    if (kGroupLobbyCountsSendEmpty) {
        w.size(0U);
    } else {
        w.size(4U);
        w.u32(0U);
        w.u32(0U);
        w.u32(0U);
        w.u32(0U);
    }
    return w.data();
}

std::vector<std::uint8_t> write_activity_lobby_counts(std::uint64_t target,
                                                      std::uint64_t entity,
                                                      std::uint8_t activityType) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.u8(activityType);
    w.size(0U); // 0 lobbies (0x87b5c0 varint count)
    return w.data();
}

std::vector<std::uint8_t> write_group_finder_list_empty(std::uint64_t target, std::uint64_t entity) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.size(0U);     // lobby count = 0 (0x87b5c0)
    w.string("");   // pageToken = "" (0x87a3d0)
    w.boolean(false); // hasMore = false (0x878610 1 byte: 0 or 1)
    return w.data();
}

std::vector<std::uint8_t> write_group_finder_failed(std::uint64_t target,
                                                    std::uint64_t entity,
                                                    std::uint8_t errorCode) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.u8(errorCode);
    return w.data();
}

std::vector<std::uint8_t> write_group_header_only(std::uint64_t target, std::uint64_t entity) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    return w.data();
}

std::vector<std::uint8_t> write_group_error_message(std::uint64_t target,
                                                    std::uint64_t entity,
                                                    std::uint32_t errorCode) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.u32(errorCode);
    w.u8(0U); // Optional<UUID> absent (0x87aab0)
    return w.data();
}

} // namespace soulwarden::backend::server::rep

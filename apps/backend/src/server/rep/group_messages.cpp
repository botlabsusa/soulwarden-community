#include "server/rep/group_messages.h"

#include "server/hub/wire.h"

namespace soulwarden::backend::server::rep {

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

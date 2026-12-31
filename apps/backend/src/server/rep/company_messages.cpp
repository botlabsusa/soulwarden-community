#include "server/rep/company_messages.h"

#include "server/hub/wire.h"

#include <algorithm>

namespace soulwarden::backend::server::rep {

std::optional<GuildHeader> read_guild_header(std::span<const std::uint8_t> body) {
    if (body.size() < 16U) {
        return std::nullopt;
    }
    hub::Reader r(body);
    GuildHeader out;
    out.target = r.u64();
    out.entity = r.u64();
    if (!r.ok()) {
        return std::nullopt;
    }
    return out;
}

std::optional<GuildHeader> read_guild_header_only(std::span<const std::uint8_t> body) {
    if (body.size() != 16U) {
        return std::nullopt;
    }
    return read_guild_header(body);
}

std::optional<GuildQueryRequest> read_guild_query_request(std::span<const std::uint8_t> body) {
    if (body.size() < 32U) {
        return std::nullopt;
    }
    hub::Reader r(body);
    GuildQueryRequest out;
    out.target = r.u64();
    out.entity = r.u64();
    const auto uuid = r.raw(16U);
    if (!r.ok() || uuid.size() != 16U) {
        return std::nullopt;
    }
    std::copy(uuid.begin(), uuid.end(), out.requestId.begin());
    return out;
}

std::optional<GuildNameAvailabilityRequest> read_guild_name_availability(std::span<const std::uint8_t> body) {
    if (body.size() < 33U) {
        return std::nullopt;
    }
    hub::Reader r(body);
    GuildNameAvailabilityRequest out;
    out.target = r.u64();
    out.entity = r.u64();
    const auto uuid = r.raw(16U);
    if (!r.ok() || uuid.size() != 16U) {
        return std::nullopt;
    }
    std::copy(uuid.begin(), uuid.end(), out.requestId.begin());
    out.name = r.string();
    if (!r.ok()) {
        return std::nullopt;
    }
    return out;
}

std::vector<std::uint8_t> write_guild_ordered_empty(std::uint64_t target,
                                                    std::uint64_t entity,
                                                    const GuildRequestUuid& requestId) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.raw(requestId);
    w.size(0U);   // 0 guilds (0x3489090)
    w.string(""); // empty page token (0x87a3d0)
    return w.data();
}

std::vector<std::uint8_t> write_guild_unordered_empty(std::uint64_t target,
                                                      std::uint64_t entity,
                                                      const GuildRequestUuid& requestId) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.raw(requestId);
    w.size(0U); // 0 guilds (0x3489090)
    return w.data();
}

std::vector<std::uint8_t> write_guild_name_available(std::uint64_t target,
                                                     std::uint64_t entity,
                                                     const GuildRequestUuid& requestId,
                                                     std::string_view name,
                                                     bool available) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.raw(requestId);
    w.string(name);
    w.boolean(available);
    return w.data();
}

std::vector<std::uint8_t> write_guild_create_failed(std::uint64_t target,
                                                    std::uint64_t entity,
                                                    std::uint8_t errorCode) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.u8(errorCode);
    return w.data();
}

std::vector<std::uint8_t> write_guild_request_error(std::uint64_t target,
                                                    std::uint64_t entity,
                                                    std::uint32_t errorCode,
                                                    std::string_view context) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.u32(errorCode);
    w.string(context);
    return w.data();
}

std::vector<std::uint8_t> write_guild_header_only(std::uint64_t target, std::uint64_t entity) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    return w.data();
}

} // namespace soulwarden::backend::server::rep

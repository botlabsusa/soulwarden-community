#include "server/rep/titles_messages.h"

namespace soulwarden::backend::server::rep {

std::optional<ComponentCall> read_title_header_only(std::span<const std::uint8_t> body) {
    if (body.size() != kTitleHeaderBytes) {
        return std::nullopt;
    }
    hub::Reader r(body);
    ComponentCall call;
    call.target = r.u64();
    call.entity = r.u64();
    if (!r.ok() || r.left() != 0) {
        return std::nullopt;
    }
    return call;
}

std::optional<SetTitleRequest> read_set_title_request(std::span<const std::uint8_t> body) {
    if (body.size() != kSetTitlePayloadBytes) {
        return std::nullopt;
    }
    hub::Reader r(body);
    SetTitleRequest req;
    req.call.target = r.u64();
    req.call.entity = r.u64();
    req.titleCrc = r.u32();
    if (!r.ok() || r.left() != 0) {
        return std::nullopt;
    }
    return req;
}

hub::Bytes write_title_unlock(std::uint64_t target, std::uint64_t entity, std::uint32_t titleCrc) {
    hub::Writer out;
    out.u64(target);
    out.u64(entity);
    out.u32(titleCrc);
    return out.data();
}

hub::Bytes write_available_titles(std::uint64_t target, std::uint64_t entity,
                                  std::span<const std::uint32_t> available,
                                  std::span<const std::uint32_t> newTitles) {
    hub::Writer out;
    out.u64(target);
    out.u64(entity);
    const auto first = kTitles4147NewListFirst ? newTitles : available;
    const auto second = kTitles4147NewListFirst ? available : newTitles;
    out.size(static_cast<std::uint32_t>(first.size()));
    for (const std::uint32_t crc : first) {
        out.u32(crc);
    }
    out.size(static_cast<std::uint32_t>(second.size()));
    for (const std::uint32_t crc : second) {
        out.u32(crc);
    }
    return out.data();
}

} // namespace soulwarden::backend::server::rep

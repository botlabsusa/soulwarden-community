#include "server/rep/company_messages.h"

#include "server/hub/wire.h"

#include <algorithm>

namespace soulwarden::backend::server::rep {
namespace {

bool read_crest(hub::Reader& r, world::CompanyCrest& out) {
    out.fgImage = r.u16();
    for (float& f : out.fgColor) f = r.f32();
    out.bgImage = r.u16();
    for (float& f : out.bgColor) f = r.f32();
    return r.ok();
}

void write_crest(hub::Writer& w, const world::CompanyCrest& c) {
    w.u16(c.fgImage);
    for (const float f : c.fgColor) w.f32(f);
    w.u16(c.bgImage);
    for (const float f : c.bgColor) w.f32(f);
}

// Client 22469132 GuildListElement (0x3489090 -> 0x34892D0 -> 0x5CE7390 + 0x5B51160 + 0x29B7330).
void write_guild_list_element(hub::Writer& w, const world::Company& co) {
    std::string masterName;
    std::string masterCharId;
    for (const world::CompanyMember& m : co.members) {
        if (m.rank == world::kCompanyRankGovernor) {
            masterName = m.name;
            masterCharId = m.characterId;
            break;
        }
    }
    if (masterCharId.empty() && !co.members.empty()) {
        masterName = co.members.front().name;
        masterCharId = co.members.front().characterId;
    }

    w.raw(co.uuid);                                          // guildId (16 raw bytes)
    w.string(co.name);                                       // 0x5B51160: guildName
    w.string(co.motd);                                       // description/motd
    w.u8(co.faction);                                        // faction
    write_crest(w, co.crest);                                // 0x29B7330: 36-byte GuildCrest
    w.u32(static_cast<std::uint32_t>(co.members.size()));    // numMembers
    w.u32(0U);                                               // numClaims
    w.u32(0U);                                               // siegeWindow
    w.f32(0.0F);                                             // score/rating
    w.string(masterName);                                    // guildMasterName
    const std::array<std::uint8_t, 16> zeroUuid{};
    w.raw(zeroUuid);                                         // secondary UUID (worldId)
    if (!masterCharId.empty()) {
        w.u8(0x05);
        w.raw(world::CompanyManager::parse_or_hash_uuid(masterCharId));
    } else {
        w.u8(0x00);
    }
    w.u64(co.createdMs);                                     // createdTime
}

} // namespace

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

std::optional<GuildQueryRequest> read_guild_get_guilds_request(std::span<const std::uint8_t> body) {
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
    if (r.left() > 0U) {
        const std::uint32_t count = r.size();
        if (!r.ok() || count > 64U) {
            return std::nullopt;
        }
        out.guildIds.reserve(count);
        for (std::uint32_t i = 0; i < count; ++i) {
            const auto gid = r.raw(16U);
            if (!r.ok() || gid.size() != 16U) {
                return std::nullopt;
            }
            GuildRequestUuid g{};
            std::copy(gid.begin(), gid.end(), g.begin());
            out.guildIds.push_back(g);
        }
    }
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

std::optional<GuildCreateRequest> read_guild_create_request(std::span<const std::uint8_t> body) {
    if (body.size() < 16U + 1U + 36U) {
        return std::nullopt;
    }
    hub::Reader r(body);
    GuildCreateRequest out;
    out.target = r.u64();
    out.entity = r.u64();
    out.name = r.string();
    if (!r.ok() || out.name.size() > world::kCompanyNameMaxLen) {
        return std::nullopt;
    }
    if (!read_crest(r, out.crest)) {
        return std::nullopt;
    }
    return out;
}

std::optional<GuildTargetCharRequest> read_guild_target_char_request(std::span<const std::uint8_t> body) {
    if (body.size() < 17U) {
        return std::nullopt;
    }
    hub::Reader r(body);
    GuildTargetCharRequest out;
    out.target = r.u64();
    out.entity = r.u64();
    out.targetCharacterId = r.string();
    if (!r.ok() || out.targetCharacterId.size() > 40U) {
        return std::nullopt;
    }
    return out;
}

std::optional<GuildBatchInvitesRequest> read_guild_batch_invites_request(std::span<const std::uint8_t> body) {
    if (body.size() < 17U) {
        return std::nullopt;
    }
    hub::Reader r(body);
    GuildBatchInvitesRequest out;
    out.target = r.u64();
    out.entity = r.u64();
    const std::uint32_t count = r.size();
    if (!r.ok() || count > 32U) {
        return std::nullopt;
    }
    out.targetCharacterIds.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        std::string id = r.string();
        if (!r.ok() || id.size() > 40U) {
            return std::nullopt;
        }
        out.targetCharacterIds.push_back(std::move(id));
    }
    return out;
}

std::optional<GuildRespondInviteRequest> read_guild_respond_invite_request(std::span<const std::uint8_t> body) {
    if (body.size() < 33U) {
        return std::nullopt;
    }
    hub::Reader r(body);
    GuildRespondInviteRequest out;
    out.target = r.u64();
    out.entity = r.u64();
    const auto gid = r.raw(16U);
    if (!r.ok() || gid.size() != 16U) {
        return std::nullopt;
    }
    std::copy(gid.begin(), gid.end(), out.guildId.begin());
    const std::uint8_t acceptByte = r.u8();
    if (!r.ok() || acceptByte > 1U) {
        return std::nullopt;
    }
    out.accept = acceptByte != 0U;
    return out;
}

std::optional<GuildSetRankRequest> read_guild_set_rank_request(std::span<const std::uint8_t> body) {
    if (body.size() < 18U) {
        return std::nullopt;
    }
    hub::Reader r(body);
    GuildSetRankRequest out;
    out.target = r.u64();
    out.entity = r.u64();
    out.targetCharacterId = r.string();
    out.rank = r.u8();
    if (!r.ok() || out.targetCharacterId.size() > 40U) {
        return std::nullopt;
    }
    return out;
}

std::optional<GuildEditIconRequest> read_guild_edit_icon_request(std::span<const std::uint8_t> body) {
    if (body.size() < 16U + 36U) {
        return std::nullopt;
    }
    hub::Reader r(body);
    GuildEditIconRequest out;
    out.target = r.u64();
    out.entity = r.u64();
    if (!read_crest(r, out.crest)) {
        return std::nullopt;
    }
    return out;
}

std::optional<GuildEditMotdRequest> read_guild_edit_motd_request(std::span<const std::uint8_t> body) {
    if (body.size() < 17U) {
        return std::nullopt;
    }
    hub::Reader r(body);
    GuildEditMotdRequest out;
    out.target = r.u64();
    out.entity = r.u64();
    out.motd = r.string();
    if (!r.ok() || out.motd.size() > world::kCompanyMotdMaxLen) {
        return std::nullopt;
    }
    return out;
}

std::vector<std::uint8_t> write_guild_ordered_empty(std::uint64_t target,
                                                    std::uint64_t entity,
                                                    const GuildRequestUuid& requestId) {
    return write_guild_ordered_list(target, entity, requestId, {});
}

std::vector<std::uint8_t> write_guild_unordered_empty(std::uint64_t target,
                                                      std::uint64_t entity,
                                                      const GuildRequestUuid& requestId) {
    return write_guild_unordered_list(target, entity, requestId, {});
}

std::vector<std::uint8_t> write_guild_ordered_list(std::uint64_t target,
                                                   std::uint64_t entity,
                                                   const GuildRequestUuid& requestId,
                                                   std::span<const world::Company> companies) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.raw(requestId);
    w.size(static_cast<std::uint32_t>(companies.size()));
    for (const world::Company& co : companies) {
        write_guild_list_element(w, co);
    }
    w.string(""); // empty page token (0x87a3d0)
    return w.data();
}

std::vector<std::uint8_t> write_guild_unordered_list(std::uint64_t target,
                                                     std::uint64_t entity,
                                                     const GuildRequestUuid& requestId,
                                                     std::span<const world::Company> companies) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.raw(requestId);
    w.size(static_cast<std::uint32_t>(companies.size()));
    for (const world::Company& co : companies) {
        write_guild_list_element(w, co);
    }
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

std::vector<std::uint8_t> write_guild_data_updated(std::uint64_t target,
                                                   std::uint64_t entity,
                                                   const GuildRequestUuid& guildId) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.raw(guildId);
    return w.data();
}

std::vector<std::uint8_t> write_guild_invite_responded(std::uint64_t target,
                                                       std::uint64_t entity,
                                                       bool accepted) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.boolean(accepted);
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

std::vector<std::uint8_t> write_guild_invite_create_failed(std::uint64_t target,
                                                           std::uint64_t entity,
                                                           std::uint32_t errorCode) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.u32(errorCode);
    return w.data();
}

std::vector<std::uint8_t> write_guild_respond_invite_failed(std::uint64_t target,
                                                            std::uint64_t entity,
                                                            std::uint32_t errorCode,
                                                            std::string_view context,
                                                            std::uint32_t reason) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.u32(errorCode);
    w.string(context);
    w.u32(reason);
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

#include <algorithm>
#include <cstdint>

#include "server/rep/replication.h"
#include "server/rep/states/state_codecs.h"

// Javelin::GuildsComponentReplicatedState (Phase 21H; native-specs/phase21h-companies.md).
// Type index 3147 (F5398BCB-8AF9-47C7-84C6-B8AFBF249F34), constructor 0x34DFD30, unmarshal 0x34C9700.
// Player slice component slot 56 (Social/0c61a87f-8f6e-4acc-a20e-db70951a115d).
//
// Only fields confirmed against client 22469132 readers are written:
//   Group 0:
//     (0, 0) guildId                         16 raw UUID bytes (0x33F5360 -> 0x878610 len 16)
//     (0, 1) guildRank                       u16 (0x2A42E10 -> 0x87A1C0)
//   Group 1 (owner-only):
//     (1, 2) guildMessageOfTheDay            string (0x17B3750 -> 0x87A3D0)
//     (1, 3) guildMessageOfTheDayAuthor      PlayerId (0x34CA540 -> 0x87AAB0)
//     (1, 4) guildMessageOfTheDayTime        u64 (0x279E480 -> 0x87AD90)
//     (1,14) guildMembersCharacterIdString   ReplicatedVector<string> (0x17B32E0 / 0x17B4550)
//     (1,15) guildMembersRank                ReplicatedVector<u16> (0x2F9A100 / 0x2F9C1C0)
//     (1,16) guildMembersOnlineStatus        ReplicatedVector<u8> (0x2F9BEF0 / 0x2F6B450)
//     (1,17) guildMembersLastOnlineTime      ReplicatedVector<u64> (0x2F9B940 / 0x2F6B130)
//     (1,18) guildMemberWasKicked            u8 bool (0x17B3CB0)
//     (1,22) guildInvites                    ReplicatedMap<Uuid16, GuildInvite> (0x34C9870 / 0x34CA590)
//     (1,23) numberOfOutstandingInvites      u64 (0x2A43500 -> 0x87AD90)

namespace soulwarden::backend::server::rep {
namespace {

constexpr unsigned kGuildsComponentGroups = 2;

void write_crest_bytes(hub::Writer& w, std::uint16_t fgImage, const std::array<float, 4>& fgColor,
                       std::uint16_t bgImage, const std::array<float, 4>& bgColor) {
    w.u16(fgImage);
    for (const float f : fgColor) w.f32(f);
    w.u16(bgImage);
    for (const float f : bgColor) w.f32(f);
}

} // namespace

hub::Bytes encode_guilds_state(const world::Entity& entity, View view, const world::WorldClock&) {
    if (view != View::owner) {
        return {};
    }
    const world::GuildSnapshot& g = entity.guild;
    StateWriter state(kGuildsComponentGroups);

    // Group 0
    state.field(0, 0).raw(g.guildUuid);
    state.field(0, 1).u16(g.guildRank);

    // Group 1
    state.field(1, 2).string(g.motd);
    {
        hub::Writer& author = state.field(1, 3);
        if (g.hasMotdAuthor) {
            author.u8(0x05);
            author.raw(g.motdAuthorUuid);
        } else {
            author.u8(0x00);
        }
    }
    state.field(1, 4).u64(g.motdTimeMs);

    const std::size_t n = std::min({g.memberCharIds.size(), g.memberRanks.size(),
                                    g.memberOnline.size(), g.memberLastOnline.size()});
    {
        hub::Writer& ids = state.field(1, 14);
        ids.size(0U);
        ids.u8(0U);
        ids.size(static_cast<std::uint32_t>(n));
        for (std::size_t i = 0; i < n; ++i) {
            ids.string(g.memberCharIds[i]);
        }
    }
    {
        hub::Writer& ranks = state.field(1, 15);
        ranks.size(0U);
        ranks.u8(0U);
        ranks.size(static_cast<std::uint32_t>(n));
        for (std::size_t i = 0; i < n; ++i) {
            ranks.u16(g.memberRanks[i]);
        }
    }
    {
        hub::Writer& online = state.field(1, 16);
        online.size(0U);
        online.u8(0U);
        online.size(static_cast<std::uint32_t>(n));
        for (std::size_t i = 0; i < n; ++i) {
            online.u8(g.memberOnline[i]);
        }
    }
    {
        hub::Writer& last = state.field(1, 17);
        last.size(0U);
        last.u8(0U);
        last.size(static_cast<std::uint32_t>(n));
        for (std::size_t i = 0; i < n; ++i) {
            last.u64(g.memberLastOnline[i]);
        }
    }

    state.field(1, 18).u8(g.wasKicked ? 1U : 0U);

    {
        hub::Writer& invs = state.field(1, 22);
        invs.size(0U);
        invs.u8(0U);
        invs.size(static_cast<std::uint32_t>(g.invites.size()));
        for (const world::GuildInviteSnapshot& inv : g.invites) {
            invs.raw(inv.guildUuid);
            invs.string(inv.guildName);
            write_crest_bytes(invs, inv.fgImage, inv.fgColor, inv.bgImage, inv.bgColor);
            invs.string(inv.inviterName);
            invs.u32(inv.faction);
            invs.u64(inv.createdMs);
        }
    }

    state.field(1, 23).u64(g.outstandingInvites);
    return state.finish();
}

} // namespace soulwarden::backend::server::rep

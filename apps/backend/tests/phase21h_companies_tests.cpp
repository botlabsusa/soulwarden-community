// Phase 21H: real companies (guilds), client-22469132 wire codecs & 3147 replication,
// invites, ranks (Governor/Consul/Officer/Settler), kick/leave, crest/MOTD, company chat, and persistence.

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "gamedata/slice_ids.h"
#include "server/hub/wire.h"
#include "server/rep/chat_messages.h"
#include "server/rep/company_messages.h"
#include "server/rep/states/state_codecs.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/fake_client.h"
#include "support/server_host.h"
#include "support/state_decoder.h"
#include "support/test_players.h"
#include "world/companies.h"
#include "world/world.h"

namespace soulwarden::backend::tests {
namespace {

namespace rep = server::rep;
namespace hub = server::hub;
using Bytes = std::vector<std::uint8_t>;

const Sent* find_msg(const FakeClient& client, std::uint32_t type, std::size_t from = 0) {
    for (std::size_t i = from; i < client.got.size(); ++i) {
        if (client.got[i].type == type) {
            return &client.got[i];
        }
    }
    return nullptr;
}

std::size_t count_chat_on(const FakeClient& client, std::uint32_t channel, std::string_view text, std::size_t from = 0) {
    std::size_t hits = 0;
    for (std::size_t i = from; i < client.got.size(); ++i) {
        if (client.got[i].type != rep::kTypeReceiveBatchedChatMessages) continue;
        hub::Reader r(client.got[i].body);
        (void)r.u64();
        (void)r.u64();
        const std::uint32_t count = r.size();
        for (std::uint32_t k = 0; k < count && r.ok(); ++k) {
            (void)r.string(); // senderId
            (void)r.string(); // senderName
            (void)r.u8();     // senderKind
            (void)r.string(); // recipientName
            const std::uint32_t ch = r.u32();
            const std::string body = r.string();
            (void)r.string(); // filtered
            (void)r.raw(5U);
            const std::uint32_t links = r.size();
            for (std::uint32_t l = 0; l < links; ++l) (void)r.raw(rep::kChatLinkSize);
            (void)r.u32();
            (void)r.string();
            (void)r.u8();
            (void)r.u8();
            if (r.ok() && ch == channel && body == text) {
                ++hits;
            }
        }
    }
    return hits;
}

// Client-22469132 decoder for Javelin::GuildsComponentReplicatedState (type 3147, slot 56, 2 groups).
struct DecodedGuilds3147 {
    bool ok{false};
    std::array<std::uint8_t, 16> guildId{};
    std::uint16_t guildRank{0xFFFFU};
    std::string motd;
    bool hasMotdAuthor{false};
    std::uint64_t motdTime{0};
    std::vector<std::string> memberIds;
    std::vector<std::uint16_t> memberRanks;
    std::vector<std::uint8_t> memberOnline;
    std::vector<std::uint64_t> memberLastOnline;
    bool wasKicked{false};
    std::vector<std::pair<std::array<std::uint8_t, 16>, std::string>> invites;
    std::uint64_t outstandingInvites{0};
};

DecodedGuilds3147 decode_guilds_3147_client(std::span<const std::uint8_t> bytes) {
    DecodedGuilds3147 out;
    hub::Reader r(bytes);
    const std::uint8_t groupMask = r.u8();
    if (!r.ok()) return out;
    for (unsigned g = 0; g < 2U; ++g) {
        if ((groupMask & (1U << g)) == 0U) continue;
        unsigned base = 0;
        for (;;) {
            const std::uint8_t fm = r.u8();
            if (!r.ok()) return out;
            for (unsigned b = 0; b < 7U; ++b) {
                if ((fm & (1U << b)) == 0U) continue;
                const unsigned f = base + b;
                if (g == 0U && f == 0U) {
                    const auto raw = r.raw(16U);
                    if (!r.ok() || raw.size() != 16U) return out;
                    std::copy(raw.begin(), raw.end(), out.guildId.begin());
                } else if (g == 0U && f == 1U) {
                    out.guildRank = r.u16();
                } else if (g == 1U && f == 2U) {
                    out.motd = r.string();
                } else if (g == 1U && f == 3U) {
                    const std::uint8_t fl = r.u8();
                    out.hasMotdAuthor = (fl & 1U) != 0U;
                    if (out.hasMotdAuthor) (void)r.raw(16U);
                } else if (g == 1U && f == 4U) {
                    out.motdTime = r.u64();
                } else if (g == 1U && f == 14U) {
                    if (r.size() != 0U || r.u8() != 0U) return out;
                    const std::uint32_t n = r.size();
                    for (std::uint32_t i = 0; i < n; ++i) out.memberIds.push_back(r.string());
                } else if (g == 1U && f == 15U) {
                    if (r.size() != 0U || r.u8() != 0U) return out;
                    const std::uint32_t n = r.size();
                    for (std::uint32_t i = 0; i < n; ++i) out.memberRanks.push_back(r.u16());
                } else if (g == 1U && f == 16U) {
                    if (r.size() != 0U || r.u8() != 0U) return out;
                    const std::uint32_t n = r.size();
                    for (std::uint32_t i = 0; i < n; ++i) out.memberOnline.push_back(r.u8());
                } else if (g == 1U && f == 17U) {
                    if (r.size() != 0U || r.u8() != 0U) return out;
                    const std::uint32_t n = r.size();
                    for (std::uint32_t i = 0; i < n; ++i) out.memberLastOnline.push_back(r.u64());
                } else if (g == 1U && f == 18U) {
                    out.wasKicked = r.u8() != 0U;
                } else if (g == 1U && f == 22U) {
                    if (r.size() != 0U || r.u8() != 0U) return out;
                    const std::uint32_t n = r.size();
                    for (std::uint32_t i = 0; i < n; ++i) {
                        const auto key = r.raw(16U);
                        if (!r.ok() || key.size() != 16U) return out;
                        std::array<std::uint8_t, 16> gid{};
                        std::copy(key.begin(), key.end(), gid.begin());
                        const std::string gname = r.string();
                        (void)r.raw(36U); // GuildCrest
                        (void)r.string(); // inviterName
                        (void)r.u32();    // faction
                        (void)r.u64();    // createdMs
                        out.invites.emplace_back(gid, gname);
                    }
                } else if (g == 1U && f == 23U) {
                    out.outstandingInvites = r.u64();
                } else {
                    return out;
                }
                if (!r.ok()) return out;
            }
            if ((fm & 0x80U) == 0U) break;
            base += 7U;
        }
    }
    out.ok = r.ok() && r.left() == 0U;
    return out;
}

struct ThreeCompanyFixture {
    gamedata::SliceIds slice;
    std::unique_ptr<ServerHost> host;
    std::array<std::unique_ptr<FakeClient>, 3> c;
    std::array<Player, 3> p;
    const gamedata::SliceIds::Component* guildComp{nullptr};
    const gamedata::SliceIds::Component* chatComp{nullptr};

    explicit ThreeCompanyFixture(const std::string& tag, const std::string& dbPath = ":memory:") {
        const char* fromEnv = std::getenv("SOULWARDEN_GAMEDATA_DIR");
        const char* home = std::getenv("HOME");
        const std::filesystem::path dir = fromEnv != nullptr && fromEnv[0] != 0
                                              ? std::filesystem::path(fromEnv)
                                              : std::filesystem::path(home != nullptr ? home : "") / ".local/share/soulwarden/gamedata";
        check(slice.load((dir / "slice-ids.json").string()), "P21H: slice-ids.json loads");
        guildComp = slice.find_named(rep::kGuildsComponentName);
        chatComp = slice.find_named(rep::kChatComponentName);
        check(guildComp != nullptr && chatComp != nullptr, "P21H: GuildsComponent & ChatComponent found in slice");

        service::RepServerOptions options;
        options.serverVersion = "test-21h";
        options.playerSlice = &slice;
        host = std::make_unique<ServerHost>(options, dbPath);

        const std::array<std::string, 3> names = {"Alice" + tag, "Bob" + tag, "Cara" + tag};
        for (std::size_t i = 0; i < 3; ++i) {
            p[i] = add_player(host->store, "7656119800021800" + std::to_string(i), names[i],
                              "p21h-" + tag + "-" + std::to_string(i), names[i],
                              state::WorldPosition{100.0F + static_cast<float>(i) * 2.0F, 200.0F, 30.0F});
            c[i] = std::make_unique<FakeClient>(static_cast<std::uint16_t>(28100 + i));
            host->enter(*c[i], p[i].registration());
        }
        step();
    }

    world::Entity& ent(std::size_t i) { return *host->world.find_character(p[i].characterId); }
    std::uint64_t guild_target(std::size_t i) { return slice.target(ent(i).id, *guildComp); }
    std::uint64_t chat_target(std::size_t i) { return slice.target(ent(i).id, *chatComp); }

    void step() {
        host->steps(4, {c[0].get(), c[1].get(), c[2].get()});
    }

    void send_guild(std::size_t i, std::uint32_t type, const Bytes& body) {
        host->datagram(c[i]->peer, c[i]->component_message(type, ent(i).actor.bytes, body));
        step();
    }

    void say(std::size_t i, std::uint32_t channel, const std::string& text) {
        hub::Writer w;
        w.u64(chat_target(i));
        w.u64(ent(i).id);
        w.u32(channel);
        w.string(text);
        w.string("");
        w.size(0U);
        host->datagram(c[i]->peer, c[i]->component_message(rep::kTypeSendChatMessage, ent(i).actor.bytes, w.data()));
        step();
    }

    Bytes make_create(std::size_t i, const std::string& name, std::uint16_t fgImg = 7, std::uint16_t bgImg = 3) {
        hub::Writer w;
        w.u64(guild_target(i));
        w.u64(ent(i).id);
        w.string(name);
        w.u16(fgImg);
        w.f32(1.0F); w.f32(0.5F); w.f32(0.25F); w.f32(1.0F);
        w.u16(bgImg);
        w.f32(0.1F); w.f32(0.2F); w.f32(0.3F); w.f32(1.0F);
        return w.data();
    }
};

void p21h_codecs_and_3147_layout(const Options&) {
    const std::uint64_t t = 0x1122334455667788ULL;
    const std::uint64_t e = 0x8877665544332211ULL;

    // 3611 RequestCreateGuild
    {
        hub::Writer w;
        w.u64(t); w.u64(e); w.string("Iron Vanguard");
        w.u16(12); w.f32(1.0F); w.f32(0.0F); w.f32(0.0F); w.f32(1.0F);
        w.u16(5);  w.f32(0.0F); w.f32(0.0F); w.f32(1.0F); w.f32(1.0F);
        const auto req = rep::read_guild_create_request(w.data());
        check(req && req->name == "Iron Vanguard" && req->crest.fgImage == 12 && req->crest.bgImage == 5,
              "P21HC1: 3611 RequestCreateGuild codec");
    }
    // 118 RequestRespondToGuildInvite
    {
        const rep::GuildRequestUuid gid{1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16};
        hub::Writer w; w.u64(t); w.u64(e); w.raw(gid); w.u8(1);
        const auto req = rep::read_guild_respond_invite_request(w.data());
        check(req && req->guildId == gid && req->accept, "P21HC1: 118 RequestRespondToGuildInvite codec");
    }
    // 2591 RequestSetGuildMemberRank
    {
        hub::Writer w; w.u64(t); w.u64(e); w.string("char-target"); w.u8(1);
        const auto req = rep::read_guild_set_rank_request(w.data());
        check(req && req->targetCharacterId == "char-target" && req->rank == 1U, "P21HC1: 2591 RequestSetGuildMemberRank codec");
    }
    // 3147 GuildsComponentReplicatedState round-trip with client-22469132 decoder
    {
        world::Entity ent;
        ent.guild.guildUuid = {0xAA, 0xBB, 0xCC, 0xDD, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
        ent.guild.guildRank = world::kCompanyRankGovernor;
        ent.guild.motd = "Welcome!";
        ent.guild.hasMotdAuthor = true;
        ent.guild.motdAuthorUuid = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
        ent.guild.motdTimeMs = 123456789ULL;
        ent.guild.memberCharIds = {"c1", "c2"};
        ent.guild.memberRanks = {0, 3};
        ent.guild.memberOnline = {1, 0};
        ent.guild.memberLastOnline = {1000, 2000};
        ent.guild.outstandingInvites = 1;
        world::GuildInviteSnapshot inv;
        inv.guildUuid = ent.guild.guildUuid;
        inv.guildName = "Iron Vanguard";
        inv.inviterName = "Alice";
        inv.faction = 2;
        inv.createdMs = 9999;
        ent.guild.invites.push_back(inv);

        const hub::Bytes encoded = rep::encode_guilds_state(ent, rep::View::owner, world::SystemClock{});
        const DecodedGuilds3147 dec = decode_guilds_3147_client(encoded);
        check(dec.ok && dec.guildId == ent.guild.guildUuid && dec.guildRank == 0U && dec.motd == "Welcome!"
                  && dec.memberIds.size() == 2U && dec.memberRanks[1] == 3U && dec.invites.size() == 1U
                  && dec.invites[0].second == "Iron Vanguard" && dec.outstandingInvites == 1U,
              "P21HC1: 3147 GuildsComponentReplicatedState decodes cleanly with client-22469132 layout");
        check(rep::encode_guilds_state(ent, rep::View::observer, world::SystemClock{}).empty(),
              "P21HC1: 3147 is owner-only");
    }
}

void p21h_create_availability_and_directory(const Options&) {
    ThreeCompanyFixture fx("cr");
    const rep::GuildRequestUuid reqId{1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16};

    // Availability before create -> true
    {
        const std::size_t mark = fx.c[0]->got.size();
        hub::Writer w; w.u64(fx.guild_target(0)); w.u64(fx.ent(0).id); w.raw(reqId); w.string("Company Alpha");
        fx.send_guild(0, rep::kTypeGuildNameAvailability, w.data());
        const Sent* r = find_msg(*fx.c[0], rep::kTypeGuildNameAvailableReply, mark);
        check(r != nullptr && !r->body.empty() && r->body.back() == 1U, "P21HC2: unused company name is available");
    }

    // Create company
    {
        const std::size_t mark = fx.c[0]->got.size();
        fx.send_guild(0, rep::kTypeGuildCreate, fx.make_create(0, "Company Alpha", 11, 4));
        check(find_msg(*fx.c[0], rep::kTypeGuildDataUpdated, mark) != nullptr, "P21HC2: 3611 sends 5429 OnGuildDataUpdated");
        const world::Company* co = fx.host->world.companies().find_by_member(fx.p[0].characterId);
        check(co != nullptr && co->name == "Company Alpha" && co->crest.fgImage == 11 && co->crest.bgImage == 4
                  && co->members.size() == 1U && co->members[0].rank == world::kCompanyRankGovernor,
              "P21HC2: company created with Governor rank and crest");
        const hub::Bytes raw3147 = rep::encode_guilds_state(fx.ent(0), rep::View::owner, fx.host->world.clock());
        const DecodedGuilds3147 dec = decode_guilds_3147_client(raw3147);
        check(dec.ok && co != nullptr && dec.guildId == co->uuid && dec.guildRank == 0U && dec.memberIds.size() == 1U,
              "P21HC2: 3147 state reflects created company");
    }

    // Availability after create (case-insensitive) -> false; duplicate create -> 3542
    {
        const std::size_t mark = fx.c[1]->got.size();
        hub::Writer w; w.u64(fx.guild_target(1)); w.u64(fx.ent(1).id); w.raw(reqId); w.string("company alpha");
        fx.send_guild(1, rep::kTypeGuildNameAvailability, w.data());
        const Sent* r = find_msg(*fx.c[1], rep::kTypeGuildNameAvailableReply, mark);
        check(r != nullptr && !r->body.empty() && r->body.back() == 0U, "P21HC2: taken name is unavailable");

        const std::size_t m2 = fx.c[1]->got.size();
        fx.send_guild(1, rep::kTypeGuildCreate, fx.make_create(1, "Company Alpha"));
        check(find_msg(*fx.c[1], rep::kTypeGuildCreateFailed, m2) != nullptr, "P21HC2: duplicate name rejected with 3542");
    }

    // Directory list (3633 -> 1410) & GetGuilds (3639 -> 3610) return the company
    {
        const std::size_t mark = fx.c[1]->got.size();
        hub::Writer w; w.u64(fx.guild_target(1)); w.u64(fx.ent(1).id); w.raw(reqId);
        fx.send_guild(1, rep::kTypeGuildListByName, w.data());
        const Sent* r = find_msg(*fx.c[1], rep::kTypeGuildOrderedListReply, mark);
        check(r != nullptr && r->body.size() > 80U, "P21HC2: 3633 returns 1410 with GuildListElement");
        if (r != nullptr) {
            hub::Reader rd(r->body);
            (void)rd.u64(); (void)rd.u64(); (void)rd.raw(16U);
            check(rd.size() == 1U, "P21HC2: 1410 lists 1 company");
            (void)rd.raw(16U);
            check(rd.string() == "Company Alpha", "P21HC2: 1410 element carries company name");
        }
    }
}

void p21h_invite_accept_decline(const Options&) {
    ThreeCompanyFixture fx("inv");
    fx.send_guild(0, rep::kTypeGuildCreate, fx.make_create(0, "Vanguard"));
    const world::Company* co = fx.host->world.companies().find_by_member(fx.p[0].characterId);
    check(co != nullptr, "P21HC3: company exists");
    const auto gid = co->uuid;

    // Alice invites Bob (3612) and Cara (40 batch)
    {
        hub::Writer w; w.u64(fx.guild_target(0)); w.u64(fx.ent(0).id); w.string(fx.p[1].characterId);
        fx.send_guild(0, rep::kTypeGuildCreateInvite, w.data());
        hub::Writer bw; bw.u64(fx.guild_target(0)); bw.u64(fx.ent(0).id); bw.size(1U); bw.string(fx.p[2].characterId);
        fx.send_guild(0, rep::kTypeGuildBatchCreateInvites, bw.data());

        check(fx.ent(1).guild.invites.size() == 1U && fx.ent(1).guild.invites[0].guildName == "Vanguard",
              "P21HC3: Bob receives invite in 3147 snapshot");
        check(fx.ent(2).guild.invites.size() == 1U, "P21HC3: Cara receives batch invite in 3147 snapshot");
        check(fx.ent(0).guild.outstandingInvites == 2U, "P21HC3: Alice sees 2 outstanding invites");
    }

    // Bob accepts (118 accept=1), Cara declines (118 accept=0)
    {
        const std::size_t mBob = fx.c[1]->got.size();
        hub::Writer w; w.u64(fx.guild_target(1)); w.u64(fx.ent(1).id); w.raw(gid); w.u8(1U);
        fx.send_guild(1, rep::kTypeGuildRespondInvite, w.data());
        check(find_msg(*fx.c[1], rep::kTypeGuildInviteResponded, mBob) != nullptr, "P21HC3: Bob gets 3247 on accept");
        check(find_msg(*fx.c[1], rep::kTypeGuildDataUpdated, mBob) != nullptr, "P21HC3: Bob gets 5429 on join");

        hub::Writer dw; dw.u64(fx.guild_target(2)); dw.u64(fx.ent(2).id); dw.raw(gid); dw.u8(0U);
        fx.send_guild(2, rep::kTypeGuildRespondInvite, dw.data());
        check(fx.host->world.companies().find_by_member(fx.p[2].characterId) == nullptr && fx.ent(2).guild.invites.empty(),
              "P21HC3: Cara declined and invite cleared");

        check(fx.host->world.companies().same_company(fx.p[0].characterId, fx.p[1].characterId), "P21HC3: Alice and Bob in same company");
        check(fx.ent(1).guild.guildRank == world::kCompanyRankSettler && fx.ent(1).guild.memberCharIds.size() == 2U,
              "P21HC3: Bob joined as Settler (3) and sees 2 members in 3147");
    }
}

void p21h_ranks_and_permissions(const Options&) {
    ThreeCompanyFixture fx("rnk");
    fx.send_guild(0, rep::kTypeGuildCreate, fx.make_create(0, "Crown Guard"));
    const auto gid = fx.host->world.companies().find_by_member(fx.p[0].characterId)->uuid;

    // Invite & join Bob and Cara
    for (std::size_t i : {1U, 2U}) {
        hub::Writer iw; iw.u64(fx.guild_target(0)); iw.u64(fx.ent(0).id); iw.string(fx.p[i].characterId);
        fx.send_guild(0, rep::kTypeGuildCreateInvite, iw.data());
        hub::Writer rw; rw.u64(fx.guild_target(i)); rw.u64(fx.ent(i).id); rw.raw(gid); rw.u8(1U);
        fx.send_guild(i, rep::kTypeGuildRespondInvite, rw.data());
    }

    auto set_rank = [&](std::size_t actor, std::size_t target, std::uint8_t rank) {
        hub::Writer w; w.u64(fx.guild_target(actor)); w.u64(fx.ent(actor).id); w.string(fx.p[target].characterId); w.u8(rank);
        fx.send_guild(actor, rep::kTypeGuildSetMemberRank, w.data());
    };

    // Settler Bob cannot promote Cara
    {
        const std::size_t m = fx.c[1]->got.size();
        set_rank(1, 2, static_cast<std::uint8_t>(world::kCompanyRankOfficer));
        check(find_msg(*fx.c[1], rep::kTypeGuildSetRankFailed, m) != nullptr, "P21HC4: Settler cannot change ranks");
    }
    // Governor Alice promotes Bob Settler -> Officer -> Consul, and Cara -> Officer
    set_rank(0, 1, static_cast<std::uint8_t>(world::kCompanyRankOfficer));
    check(fx.ent(1).guild.guildRank == world::kCompanyRankOfficer, "P21HC4: Bob promoted to Officer (2)");
    set_rank(0, 1, static_cast<std::uint8_t>(world::kCompanyRankConsul));
    check(fx.ent(1).guild.guildRank == world::kCompanyRankConsul, "P21HC4: Bob promoted to Consul (1)");

    // Consul Bob can promote Cara to Officer (2) and demote back to Settler (3), but cannot promote Cara to Consul (1)
    set_rank(1, 2, static_cast<std::uint8_t>(world::kCompanyRankOfficer));
    check(fx.ent(2).guild.guildRank == world::kCompanyRankOfficer, "P21HC4: Consul promotes Settler to Officer");
    set_rank(1, 2, static_cast<std::uint8_t>(world::kCompanyRankSettler));
    check(fx.ent(2).guild.guildRank == world::kCompanyRankSettler, "P21HC4: Consul demotes Officer to Settler");
    {
        const std::size_t m = fx.c[1]->got.size();
        set_rank(1, 2, static_cast<std::uint8_t>(world::kCompanyRankConsul));
        check(find_msg(*fx.c[1], rep::kTypeGuildSetRankFailed, m) != nullptr, "P21HC4: Consul cannot promote to Consul");
    }
    // Governor Alice transfers Governor (0) to Bob -> Alice becomes Consul (1), Bob becomes Governor (0)
    set_rank(0, 1, static_cast<std::uint8_t>(world::kCompanyRankGovernor));
    check(fx.ent(1).guild.guildRank == world::kCompanyRankGovernor && fx.ent(0).guild.guildRank == world::kCompanyRankConsul,
          "P21HC4: Governor transfer swaps Governor to Bob and Consul to Alice");
}

void p21h_kick_leave_crest_motd(const Options&) {
    ThreeCompanyFixture fx("klm");
    fx.send_guild(0, rep::kTypeGuildCreate, fx.make_create(0, "Stonehammer"));
    const auto gid = fx.host->world.companies().find_by_member(fx.p[0].characterId)->uuid;

    for (std::size_t i : {1U, 2U}) {
        hub::Writer iw; iw.u64(fx.guild_target(0)); iw.u64(fx.ent(0).id); iw.string(fx.p[i].characterId);
        fx.send_guild(0, rep::kTypeGuildCreateInvite, iw.data());
        hub::Writer rw; rw.u64(fx.guild_target(i)); rw.u64(fx.ent(i).id); rw.raw(gid); rw.u8(1U);
        fx.send_guild(i, rep::kTypeGuildRespondInvite, rw.data());
    }

    // Edit crest (696 -> 1598) and MOTD (3348)
    {
        const std::size_t m = fx.c[0]->got.size();
        hub::Writer w; w.u64(fx.guild_target(0)); w.u64(fx.ent(0).id);
        w.u16(22); w.f32(0.2F); w.f32(0.8F); w.f32(0.2F); w.f32(1.0F);
        w.u16(9);  w.f32(0.0F); w.f32(0.0F); w.f32(0.0F); w.f32(1.0F);
        fx.send_guild(0, rep::kTypeGuildEditIcon, w.data());
        check(find_msg(*fx.c[0], rep::kTypeGuildEditCrestSucceeded, m) != nullptr, "P21HC5: 696 returns 1598");
        check(fx.host->world.companies().find_by_uuid(gid)->crest.fgImage == 22, "P21HC5: crest updated");

        hub::Writer mw; mw.u64(fx.guild_target(0)); mw.u64(fx.ent(0).id); mw.string("Raid at 8pm!");
        fx.send_guild(0, rep::kTypeGuildEditMotd, mw.data());
        check(fx.ent(1).guild.motd == "Raid at 8pm!" && fx.ent(1).guild.hasMotdAuthor, "P21HC5: MOTD replicated to members");
    }

    // Kick Cara (2485 -> 3598 to Cara + wasKicked)
    {
        const std::size_t m = fx.c[2]->got.size();
        hub::Writer w; w.u64(fx.guild_target(0)); w.u64(fx.ent(0).id); w.string(fx.p[2].characterId);
        fx.send_guild(0, rep::kTypeGuildRemoveMember, w.data());
        check(find_msg(*fx.c[2], rep::kTypeGuildKicked, m) != nullptr, "P21HC5: kicked player receives 3598");
        check(fx.ent(2).guild.wasKicked && fx.host->world.companies().find_by_member(fx.p[2].characterId) == nullptr,
              "P21HC5: kicked player removed from company");
    }

    // Governor Alice leaves -> Bob auto-promoted to Governor; then Bob leaves -> company disbanded
    {
        hub::Writer lw; lw.u64(fx.guild_target(0)); lw.u64(fx.ent(0).id);
        fx.send_guild(0, rep::kTypeGuildLeave, lw.data());
        check(fx.host->world.companies().find_by_member(fx.p[0].characterId) == nullptr, "P21HC5: Alice left");
        check(fx.ent(1).guild.guildRank == world::kCompanyRankGovernor, "P21HC5: Bob auto-promoted to Governor");

        hub::Writer lw2; lw2.u64(fx.guild_target(1)); lw2.u64(fx.ent(1).id);
        fx.send_guild(1, rep::kTypeGuildLeave, lw2.data());
        check(fx.host->world.companies().find_by_uuid(gid) == nullptr, "P21HC5: last member leaving disbands company");
    }
}

void p21h_company_chat(const Options&) {
    ThreeCompanyFixture fx("cht");
    // Before joining any company, company chat delivers to nobody
    {
        const std::size_t s0 = fx.c[0]->got.size();
        fx.say(0, rep::kChatChannelCompany, "alone");
        check(count_chat_on(*fx.c[0], rep::kChatChannelCompany, "alone", s0) == 0U, "P21HC6: no company chat when ungrouped");
    }
    // Alice creates company, Bob joins; Cara stays outside
    fx.send_guild(0, rep::kTypeGuildCreate, fx.make_create(0, "Chat Guild"));
    const auto gid = fx.host->world.companies().find_by_member(fx.p[0].characterId)->uuid;
    hub::Writer iw; iw.u64(fx.guild_target(0)); iw.u64(fx.ent(0).id); iw.string(fx.p[1].characterId);
    fx.send_guild(0, rep::kTypeGuildCreateInvite, iw.data());
    hub::Writer rw; rw.u64(fx.guild_target(1)); rw.u64(fx.ent(1).id); rw.raw(gid); rw.u8(1U);
    fx.send_guild(1, rep::kTypeGuildRespondInvite, rw.data());

    const std::size_t s0 = fx.c[0]->got.size();
    const std::size_t s1 = fx.c[1]->got.size();
    const std::size_t s2 = fx.c[2]->got.size();
    fx.say(0, rep::kChatChannelCompany, "hello company");
    check(count_chat_on(*fx.c[0], rep::kChatChannelCompany, "hello company", s0) == 1U, "P21HC6: sender receives company chat");
    check(count_chat_on(*fx.c[1], rep::kChatChannelCompany, "hello company", s1) == 1U, "P21HC6: companymate receives company chat");
    check(count_chat_on(*fx.c[2], rep::kChatChannelCompany, "hello company", s2) == 0U, "P21HC6: outsider does not receive company chat");

    // Blocking suppresses company chat
    check(fx.host->store.add_block(fx.p[1].characterId, fx.p[0].characterId, 100), "P21HC6: Bob blocks Alice");
    const std::size_t b1 = fx.c[1]->got.size();
    fx.say(0, rep::kChatChannelCompany, "blocked msg");
    check(count_chat_on(*fx.c[1], rep::kChatChannelCompany, "blocked msg", b1) == 0U, "P21HC6: blocker does not receive company chat");
}

void p21h_persistence_across_restart(const Options&) {
    const std::filesystem::path tmpDb = std::filesystem::temp_directory_path() / "soulwarden-p21h-persist.sqlite3";
    std::error_code ec;
    std::filesystem::remove(tmpDb, ec);

    std::array<std::uint8_t, 16> savedUuid{};
    {
        ThreeCompanyFixture fx("prs", tmpDb.string());
        fx.send_guild(0, rep::kTypeGuildCreate, fx.make_create(0, "Persistent Co", 15, 8));
        savedUuid = fx.host->world.companies().find_by_member(fx.p[0].characterId)->uuid;
        hub::Writer mw; mw.u64(fx.guild_target(0)); mw.u64(fx.ent(0).id); mw.string("Persisted MOTD");
        fx.send_guild(0, rep::kTypeGuildEditMotd, mw.data());
        hub::Writer iw; iw.u64(fx.guild_target(0)); iw.u64(fx.ent(0).id); iw.string(fx.p[1].characterId);
        fx.send_guild(0, rep::kTypeGuildCreateInvite, iw.data());
        hub::Writer rw; rw.u64(fx.guild_target(1)); rw.u64(fx.ent(1).id); rw.raw(savedUuid); rw.u8(1U);
        fx.send_guild(1, rep::kTypeGuildRespondInvite, rw.data());
        hub::Writer sw; sw.u64(fx.guild_target(0)); sw.u64(fx.ent(0).id); sw.string(fx.p[1].characterId); sw.u8(1U);
        fx.send_guild(0, rep::kTypeGuildSetMemberRank, sw.data());
    }

    // Reopen fresh ServerHost against the same SQLite DB
    {
        gamedata::SliceIds slice;
        const char* fromEnv = std::getenv("SOULWARDEN_GAMEDATA_DIR");
        const char* home = std::getenv("HOME");
        const std::filesystem::path dir = fromEnv != nullptr && fromEnv[0] != 0
                                              ? std::filesystem::path(fromEnv)
                                              : std::filesystem::path(home != nullptr ? home : "") / ".local/share/soulwarden/gamedata";
        check(slice.load((dir / "slice-ids.json").string()), "P21HC7: slice loads on restart");
        service::RepServerOptions options;
        options.serverVersion = "test-21h-reload";
        options.playerSlice = &slice;
        ServerHost host2(options, tmpDb.string());
        host2.world.companies().load();
        const world::Company* co = host2.world.companies().find_by_uuid(savedUuid);
        check(co != nullptr && co->name == "Persistent Co" && co->motd == "Persisted MOTD"
                  && co->crest.fgImage == 15 && co->crest.bgImage == 8 && co->members.size() == 2U,
              "P21HC7: company, crest, MOTD, and members persisted across restart");
        if (co != nullptr) {
            check(co->members[0].rank == world::kCompanyRankGovernor && co->members[1].rank == world::kCompanyRankConsul,
                  "P21HC7: member ranks persisted across restart");
        }
    }
    std::filesystem::remove(tmpDb, ec);
}

} // namespace

std::vector<Case> phase21h_companies_cases() {
    return {
        {"P21HC1", "Phase 21H: Companies client-22469132 codecs and 3147 replicated state layout", p21h_codecs_and_3147_layout},
        {"P21HC2", "Phase 21H: Company creation, name availability, directory list, and 3147 sync", p21h_create_availability_and_directory},
        {"P21HC3", "Phase 21H: Company invite, batch invite, accept, decline, and 3147 member sync", p21h_invite_accept_decline},
        {"P21HC4", "Phase 21H: Company ranks (Governor/Consul/Officer/Settler), permissions, leadership transfer", p21h_ranks_and_permissions},
        {"P21HC5", "Phase 21H: Company kick, leave (auto-succession & disband), crest edit, MOTD edit", p21h_kick_leave_crest_motd},
        {"P21HC6", "Phase 21H: Company chat (channel 3) routing and block enforcement", p21h_company_chat},
        {"P21HC7", "Phase 21H: Company persistence across restart in backend_metadata", p21h_persistence_across_restart},
    };
}

} // namespace soulwarden::backend::tests

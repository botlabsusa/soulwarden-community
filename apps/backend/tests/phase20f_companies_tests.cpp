// Phase 20F-6: native Companies / Guilds (3639->3610, 3633/3635/3638->1410, 3632->2386, 3611->3542, 3613->195, 3543->3600).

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
#include "server/rep/titles_messages.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/fake_client.h"
#include "support/server_host.h"
#include "support/test_players.h"
#include "world/world.h"

namespace soulwarden::backend::tests {
namespace {

namespace rep = server::rep;
namespace hub = server::hub;
using Bytes = std::vector<std::uint8_t>;

Bytes co_header(std::uint64_t target, std::uint64_t entity) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    return w.data();
}

const Sent* find_reply(const FakeClient& client, std::uint32_t type, std::size_t from = 0) {
    for (std::size_t i = from; i < client.got.size(); ++i) {
        if (client.got[i].type == type) {
            return &client.got[i];
        }
    }
    return nullptr;
}

struct CompanyFixture {
    gamedata::SliceIds slice;
    std::unique_ptr<ServerHost> host;
    std::unique_ptr<FakeClient> client;
    const gamedata::SliceIds::Component* comp{nullptr};
    Player player;

    CompanyFixture() {
        const char* fromEnv = std::getenv("SOULWARDEN_GAMEDATA_DIR");
        const char* home = std::getenv("HOME");
        const std::filesystem::path dir = fromEnv != nullptr && fromEnv[0] != 0
                                              ? std::filesystem::path(fromEnv)
                                              : std::filesystem::path(home != nullptr ? home : "") / ".local/share/soulwarden/gamedata";
        const bool loaded = slice.load((dir / "slice-ids.json").string());
        check(loaded, "P20F-6: slice-ids.json loads");
        comp = loaded ? slice.find_named(rep::kSocialComponentName) : nullptr;
        check(comp != nullptr, "P20F-6: player slice has component for facet check");
        service::RepServerOptions options;
        options.serverVersion = "test-version";
        options.playerSlice = &slice;
        host = std::make_unique<ServerHost>(options);
        player = add_player(host->store, "76561198000206905", "Company Tester", "p20f-co-char", "CompanyHero",
                            state::WorldPosition{100.0F, 200.0F, 30.0F});
        client = std::make_unique<FakeClient>(27350);
        host->enter(*client, player.registration());
        step();
    }

    world::Entity& own() {
        return *host->world.find_character(player.characterId);
    }

    std::uint64_t target() {
        return slice.target(own().id, *comp);
    }

    void step() {
        host->steps(3, {client.get()});
    }

    void send(std::uint32_t type, const Bytes& body) {
        host->datagram(client->peer, client->component_message(type, own().actor.bytes, body));
        step();
    }
};

void p20f_company_codecs(const Options&) {
    const std::uint64_t t = 0x1111222233334444ULL;
    const std::uint64_t e = 0x5555666677778888ULL;
    const rep::GuildRequestUuid uuid{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};

    {
        const Bytes b = rep::write_guild_ordered_empty(t, e, uuid);
        hub::Reader r(b);
        check(b.size() == 34U && r.u64() == t && r.u64() == e && r.raw(16U).size() == 16U
                  && r.size() == 0U && r.string().empty() && r.ok() && r.left() == 0U,
              "P20FCO1: 1410 ordered guilds empty layout");
    }
    {
        const Bytes b = rep::write_guild_unordered_empty(t, e, uuid);
        hub::Reader r(b);
        check(b.size() == 33U && r.u64() == t && r.u64() == e && r.raw(16U).size() == 16U
                  && r.size() == 0U && r.ok() && r.left() == 0U,
              "P20FCO1: 3610 unordered guilds empty layout");
    }
    {
        const Bytes b = rep::write_guild_name_available(t, e, uuid, "SoloCo", false);
        hub::Reader r(b);
        check(r.u64() == t && r.u64() == e && r.raw(16U).size() == 16U && r.string() == "SoloCo"
                  && r.u8() == 0U && r.ok() && r.left() == 0U,
              "P20FCO1: 2386 name available layout");
    }
    {
        const Bytes b = rep::write_guild_create_failed(t, e, 1U);
        check(b.size() == 17U && b[16] == 1U, "P20FCO1: 3542 create failed layout");
    }
    {
        const Bytes b = rep::write_guild_request_error(t, e, 2U, "err");
        hub::Reader r(b);
        check(r.u64() == t && r.u64() == e && r.u32() == 2U && r.string() == "err" && r.ok() && r.left() == 0U,
              "P20FCO1: 3087 request error layout");
    }
}

void p20f_company_session(const Options&) {
    CompanyFixture f;
    const std::uint64_t tgt = f.target();
    const std::uint64_t ent = f.own().id;
    const rep::GuildRequestUuid uuid{0xA, 0xB, 0xC, 0xD, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};

    // 3639 -> 3610 echoing uuid
    {
        const std::size_t mark = f.client->got.size();
        hub::Writer w; w.u64(tgt); w.u64(ent); w.raw(uuid); w.size(0U);
        f.send(rep::kTypeGuildGetGuilds, w.data());
        const Sent* resp = find_reply(*f.client, rep::kTypeGuildUnorderedListReply, mark);
        check(resp != nullptr && resp->body.size() == 33U, "P20FCO2: 3639 replies with 3610");
        if (resp != nullptr) {
            hub::Reader r(resp->body);
            check(r.u64() == tgt && r.u64() == ent && r.raw(16U)[0] == 0xA && r.size() == 0U,
                  "P20FCO2: 3610 echoes requestId");
        }
    }
    // 3633/3635/3638 -> 1410
    for (const std::uint32_t q : {rep::kTypeGuildListByName, rep::kTypeGuildListByMembers, rep::kTypeGuildListByClaims}) {
        const std::size_t mark = f.client->got.size();
        hub::Writer w; w.u64(tgt); w.u64(ent); w.raw(uuid);
        f.send(q, w.data());
        const Sent* resp = find_reply(*f.client, rep::kTypeGuildOrderedListReply, mark);
        check(resp != nullptr && resp->body.size() == 34U, "P20FCO2: list guilds query replies with 1410");
    }
    // 3632 -> 2386 echoing uuid & name
    {
        const std::size_t mark = f.client->got.size();
        hub::Writer w; w.u64(tgt); w.u64(ent); w.raw(uuid); w.string("Ironbound");
        f.send(rep::kTypeGuildNameAvailability, w.data());
        const Sent* resp = find_reply(*f.client, rep::kTypeGuildNameAvailableReply, mark);
        check(resp != nullptr, "P20FCO2: 3632 replies with 2386");
        if (resp != nullptr) {
            hub::Reader r(resp->body);
            check(r.u64() == tgt && r.u64() == ent && r.raw(16U)[0] == 0xA && r.string() == "Ironbound"
                      && r.u8() == (rep::kCompanyNameAvailableSolo ? 1U : 0U),
                  "P20FCO2: 2386 echoes uuid and name");
        }
    }
    // 3611 -> 3542, 3613 -> 195, 3543 -> 3600, 3348 -> 3087
    {
        std::size_t mark = f.client->got.size();
        f.send(rep::kTypeGuildCreate, co_header(tgt, ent));
        check(find_reply(*f.client, rep::kTypeGuildCreateFailed, mark) != nullptr, "P20FCO2: 3611 -> 3542");

        mark = f.client->got.size();
        f.send(rep::kTypeGuildGetInvites, co_header(tgt, ent));
        check(find_reply(*f.client, rep::kTypeGuildGetInvitesFailed, mark) != nullptr, "P20FCO2: 3613 -> 195");

        mark = f.client->got.size();
        f.send(rep::kTypeGuildLeave, co_header(tgt, ent));
        check(find_reply(*f.client, rep::kTypeGuildLeaveFailed, mark) != nullptr, "P20FCO2: 3543 -> 3600");

        mark = f.client->got.size();
        f.send(rep::kTypeGuildEditMotd, co_header(tgt, ent));
        check(find_reply(*f.client, rep::kTypeGuildRequestError, mark) != nullptr, "P20FCO2: 3348 -> 3087");
    }
    // Wrong entity rejected
    {
        const std::size_t mark = f.client->got.size();
        f.send(rep::kTypeGuildLeave, co_header(tgt, ent + 1U));
        check(find_reply(*f.client, rep::kTypeGuildLeaveFailed, mark) == nullptr,
              "P20FCO2: mismatched entity is ignored");
    }
    check(!rep::social_capture_type(rep::kTypeGuildGetGuilds), "P20FCO2: 3639 removed from capture");
    check(!rep::social_capture_type(rep::kTypeGuildLeave), "P20FCO2: 3543 removed from capture");
}

} // namespace

std::vector<Case> phase20f_companies_cases() {
    return {
        {"P20FCO1", "Phase 20F-6: Companies / Guilds wire codecs (1410/3610/2386/3542/3087)", p20f_company_codecs},
        {"P20FCO2", "Phase 20F-6: Companies queries, availability, create/invites/leave/mgmt, facet check", p20f_company_session},
    };
}

} // namespace soulwarden::backend::tests

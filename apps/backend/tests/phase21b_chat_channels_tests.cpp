// Phase 21B: faction (17), company (3), group (7), and recruitment (14) chat channels, respecting blocks.

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "gamedata/slice_ids.h"
#include "server/hub/wire.h"
#include "server/rep/chat_messages.h"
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

Bytes make_channel_send(std::uint64_t target, std::uint64_t entity, std::uint32_t channel, const std::string& body) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.u32(channel);
    w.string(body);
    w.string("");
    w.size(0);
    return w.data();
}

std::size_t count_chat(const FakeClient& client, std::uint32_t channel, const std::string& expectedBody, std::size_t from) {
    std::size_t n = 0;
    for (std::size_t i = from; i < client.got.size(); ++i) {
        if (client.got[i].type != rep::kTypeReceiveBatchedChatMessages) {
            continue;
        }
        hub::Reader r(client.got[i].body);
        (void)r.u64();
        (void)r.u64();
        if (r.size() != 1) {
            continue;
        }
        (void)r.string();
        (void)r.string();
        (void)r.u8();
        (void)r.string();
        const std::uint32_t ch = r.u32();
        const std::string body = r.string();
        if (ch == channel && body == expectedBody) {
            ++n;
        }
    }
    return n;
}

struct ThreePlayerChatFixture {
    gamedata::SliceIds slice;
    std::unique_ptr<ServerHost> host;
    std::unique_ptr<FakeClient> c[3];
    const gamedata::SliceIds::Component* chatComp{nullptr};
    Player p[3];

    ThreePlayerChatFixture(const std::string& suffix) {
        const char* fromEnv = std::getenv("SOULWARDEN_GAMEDATA_DIR");
        const char* home = std::getenv("HOME");
        const std::filesystem::path dir = fromEnv != nullptr && *fromEnv != '\0'
                                              ? std::filesystem::path(fromEnv)
                                              : std::filesystem::path(home != nullptr ? home : "") / ".local/share/soulwarden/gamedata";
        const bool loaded = slice.load((dir / "slice-ids.json").string());
        check(loaded, "P21B: slice-ids.json loads");
        chatComp = loaded ? slice.find_named(rep::kChatComponentName) : nullptr;
        check(chatComp != nullptr, "P21B: player slice has Chat component");
        service::RepServerOptions options;
        options.serverVersion = "test-version";
        options.playerSlice = &slice;
        host = std::make_unique<ServerHost>(options);
        for (int i = 0; i < 3; ++i) {
            p[i] = add_player(host->store, "7656119800021200" + std::to_string(i), "ChatP" + std::to_string(i),
                              "p21b-" + suffix + "-" + std::to_string(i), "Ch" + suffix + std::to_string(i),
                              state::WorldPosition{100.0F + static_cast<float>(i) * 5.0F, 200.0F, 30.0F});
            c[i] = std::make_unique<FakeClient>(static_cast<std::uint16_t>(27421 + i));
            host->enter(*c[i], p[i].registration());
        }
        step();
    }

    world::Entity* entity(int i) { return host->world.find_character(p[i].characterId); }
    void step() { host->steps(3, {c[0].get(), c[1].get(), c[2].get()}); }
    void say(int i, std::uint32_t channel, const std::string& body) {
        world::Entity* e = entity(i);
        const Bytes msg = make_channel_send(slice.target(e->id, *chatComp), e->id, channel, body);
        host->datagram(c[i]->peer, c[i]->component_message(rep::kTypeSendChatMessage, e->actor.bytes, msg));
        step();
    }
};

void p21b_faction_chat(const Options&) {
    ThreePlayerChatFixture fx("f");
    // Unaligned player sends Faction chat -> nobody receives it.
    const std::size_t s0[3] = {fx.c[0]->got.size(), fx.c[1]->got.size(), fx.c[2]->got.size()};
    fx.say(0, rep::kChatChannelFaction, "no faction yet");
    check(count_chat(*fx.c[0], rep::kChatChannelFaction, "no faction yet", s0[0]) == 0
              && count_chat(*fx.c[1], rep::kChatChannelFaction, "no faction yet", s0[1]) == 0,
          "P21B1: unaligned faction chat goes to nobody");

    // Put P0 and P1 in Marauders (1), P2 in Syndicate (2).
    fx.entity(0)->faction.faction = 1;
    fx.entity(1)->faction.faction = 1;
    fx.entity(2)->faction.faction = 2;

    const std::size_t s1[3] = {fx.c[0]->got.size(), fx.c[1]->got.size(), fx.c[2]->got.size()};
    fx.say(0, rep::kChatChannelFaction, "for the marauders");
    check(count_chat(*fx.c[0], rep::kChatChannelFaction, "for the marauders", s1[0]) == 1, "P21B1: sender gets faction line");
    check(count_chat(*fx.c[1], rep::kChatChannelFaction, "for the marauders", s1[1]) == 1, "P21B1: same-faction peer gets faction line");
    check(count_chat(*fx.c[2], rep::kChatChannelFaction, "for the marauders", s1[2]) == 0, "P21B1: other faction does not receive line");

    // P1 blocks P0 -> P1 no longer receives P0's faction chat.
    check(fx.host->store.add_block(fx.p[1].characterId, fx.p[0].characterId, 100), "P21B1: P1 blocks P0");
    const std::size_t s2[3] = {fx.c[0]->got.size(), fx.c[1]->got.size(), fx.c[2]->got.size()};
    fx.say(0, rep::kChatChannelFaction, "muted in faction");
    check(count_chat(*fx.c[0], rep::kChatChannelFaction, "muted in faction", s2[0]) == 1, "P21B1: sender still sees own faction line");
    check(count_chat(*fx.c[1], rep::kChatChannelFaction, "muted in faction", s2[1]) == 0, "P21B1: blocker does not see faction line");
}

void p21b_group_and_company_chat(const Options&) {
    ThreePlayerChatFixture fx("g");
    // Ungrouped player sends Group chat -> nobody receives it.
    const std::size_t s0 = fx.c[0]->got.size();
    fx.say(0, rep::kChatChannelGroup, "solo group");
    check(count_chat(*fx.c[0], rep::kChatChannelGroup, "solo group", s0) == 0, "P21B2: ungrouped group chat goes to nobody");

    // Put P0 and P1 in group 42, P2 in group 99.
    world::GameModeMembership g42;
    g42.group = 42;
    world::GameModeMembership g99;
    g99.group = 99;
    fx.entity(0)->gameModeMembership = g42;
    fx.entity(1)->gameModeMembership = g42;
    fx.entity(2)->gameModeMembership = g99;

    const std::size_t s1[3] = {fx.c[0]->got.size(), fx.c[1]->got.size(), fx.c[2]->got.size()};
    fx.say(0, rep::kChatChannelGroup, "pulling boss");
    check(count_chat(*fx.c[0], rep::kChatChannelGroup, "pulling boss", s1[0]) == 1, "P21B2: sender gets group line");
    check(count_chat(*fx.c[1], rep::kChatChannelGroup, "pulling boss", s1[1]) == 1, "P21B2: groupmate gets group line");
    check(count_chat(*fx.c[2], rep::kChatChannelGroup, "pulling boss", s1[2]) == 0, "P21B2: other group does not receive line");

    // Company chat (3) is empty until Phase 21H.
    const std::size_t sc[3] = {fx.c[0]->got.size(), fx.c[1]->got.size(), fx.c[2]->got.size()};
    fx.say(0, rep::kChatChannelCompany, "company ping");
    check(count_chat(*fx.c[0], rep::kChatChannelCompany, "company ping", sc[0]) == 0
              && count_chat(*fx.c[1], rep::kChatChannelCompany, "company ping", sc[1]) == 0
              && count_chat(*fx.c[2], rep::kChatChannelCompany, "company ping", sc[2]) == 0,
          "P21B2: company chat is empty until Phase 21H");
}

void p21b_recruitment_chat(const Options&) {
    ThreePlayerChatFixture fx("r");
    fx.entity(0)->faction.faction = 1;
    fx.entity(1)->faction.faction = 2;
    fx.entity(2)->faction.faction = 3;
    check(fx.host->store.add_block(fx.p[2].characterId, fx.p[0].characterId, 100), "P21B3: P2 blocks P0");

    const std::size_t s0[3] = {fx.c[0]->got.size(), fx.c[1]->got.size(), fx.c[2]->got.size()};
    fx.say(0, rep::kChatChannelRecruitment, "LFM Lazarus");
    check(count_chat(*fx.c[0], rep::kChatChannelRecruitment, "LFM Lazarus", s0[0]) == 1, "P21B3: sender gets recruitment line");
    check(count_chat(*fx.c[1], rep::kChatChannelRecruitment, "LFM Lazarus", s0[1]) == 1, "P21B3: other-faction player gets recruitment line");
    check(count_chat(*fx.c[2], rep::kChatChannelRecruitment, "LFM Lazarus", s0[2]) == 0, "P21B3: blocker does not receive recruitment line");
}

} // namespace

std::vector<Case> phase21b_chat_channels_cases() {
    return {
        {"P21B1", "Phase 21B: faction chat (17) routes to same-faction sessions and respects blocks", p21b_faction_chat},
        {"P21B2", "Phase 21B: group chat (7) routes to group members and company chat (3) is empty until 21H",
         p21b_group_and_company_chat},
        {"P21B3", "Phase 21B: recruitment chat (14) broadcasts to all online sessions and respects blocks", p21b_recruitment_chat},
    };
}

} // namespace soulwarden::backend::tests

// Phase 21A: whispers (channel 11), 1886 offline/unknown error reply, and block enforcement.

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

Bytes make_chat_send(std::uint64_t target, std::uint64_t entity, std::uint32_t channel, const std::string& body,
                     const std::string& recipient = {}) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.u32(channel);
    w.string(body);
    w.string(recipient);
    w.size(0);
    return w.data();
}

struct Decoded293 {
    std::string senderId;
    std::string senderName;
    std::string recipientName;
    std::uint32_t channel{0};
    std::string body;
};

Decoded293 decode_293(std::span<const std::uint8_t> body) {
    hub::Reader r(body);
    (void)r.u64();
    (void)r.u64();
    check(r.size() == 1, "P21A: 293 batch has 1 entry");
    Decoded293 out;
    out.senderId = r.string();
    out.senderName = r.string();
    (void)r.u8();
    out.recipientName = r.string();
    out.channel = r.u32();
    out.body = r.string();
    return out;
}

struct Decoded1886 {
    std::string senderName;
    std::string recipientName;
    std::uint32_t channel{0};
    std::string body;
    std::uint32_t paramCount{0};
};

Decoded1886 decode_1886(std::span<const std::uint8_t> body) {
    hub::Reader r(body);
    (void)r.u64();
    (void)r.u64();
    Decoded1886 out;
    out.senderName = r.string();
    out.recipientName = r.string();
    out.channel = r.u32();
    out.body = r.string();
    out.paramCount = r.size();
    check(r.ok() && r.left() == 0, "P21A: 1886 decodes cleanly");
    return out;
}

std::vector<const Sent*> replies_of(const FakeClient& client, std::uint32_t type, std::size_t from) {
    std::vector<const Sent*> out;
    for (std::size_t i = from; i < client.got.size(); ++i) {
        if (client.got[i].type == type) {
            out.push_back(&client.got[i]);
        }
    }
    return out;
}

struct WhisperFixture {
    gamedata::SliceIds slice;
    std::unique_ptr<ServerHost> host;
    std::unique_ptr<FakeClient> clientA;
    std::unique_ptr<FakeClient> clientB;
    const gamedata::SliceIds::Component* chatComp{nullptr};
    Player playerA;
    Player playerB;

    WhisperFixture(const std::string& suffix) {
        const char* fromEnv = std::getenv("SOULWARDEN_GAMEDATA_DIR");
        const char* home = std::getenv("HOME");
        const std::filesystem::path dir = fromEnv != nullptr && *fromEnv != '\0'
                                              ? std::filesystem::path(fromEnv)
                                              : std::filesystem::path(home != nullptr ? home : "") / ".local/share/soulwarden/gamedata";
        const bool loaded = slice.load((dir / "slice-ids.json").string());
        check(loaded, "P21A: slice-ids.json loads");
        chatComp = loaded ? slice.find_named(rep::kChatComponentName) : nullptr;
        check(chatComp != nullptr, "P21A: player slice has Chat component");
        service::RepServerOptions options;
        options.serverVersion = "test-version";
        options.playerSlice = &slice;
        host = std::make_unique<ServerHost>(options);
        playerA = add_player(host->store, "76561198000211001", "WhisperA", "p21a-a-" + suffix, "Alden" + suffix,
                             state::WorldPosition{100.0F, 200.0F, 30.0F});
        playerB = add_player(host->store, "76561198000211002", "WhisperB", "p21a-b-" + suffix, "Bryn" + suffix,
                             state::WorldPosition{500.0F, 600.0F, 30.0F});
        clientA = std::make_unique<FakeClient>(27411);
        clientB = std::make_unique<FakeClient>(27412);
        host->enter(*clientA, playerA.registration());
        host->enter(*clientB, playerB.registration());
        step();
    }

    world::Entity* entityA() { return host->world.find_character(playerA.characterId); }
    world::Entity* entityB() { return host->world.find_character(playerB.characterId); }
    std::uint64_t targetA() { return slice.target(entityA()->id, *chatComp); }
    std::uint64_t targetB() { return slice.target(entityB()->id, *chatComp); }

    void step() {
        host->steps(3, {clientA.get(), clientB.get()});
    }

    void sendA(const Bytes& body) {
        host->datagram(clientA->peer, clientA->component_message(rep::kTypeSendChatMessage, entityA()->actor.bytes, body));
        step();
    }
};

void p21a_whisper_delivery_and_offline_error(const Options&) {
    WhisperFixture fx("1");
    const std::size_t a0 = fx.clientA->got.size();
    const std::size_t b0 = fx.clientB->got.size();

    // Case-insensitive recipient name ("bryn1") routes to Bryn1 and echoes to Alden1.
    fx.sendA(make_chat_send(fx.targetA(), fx.entityA()->id, rep::kChatChannelWhisper, "meet at windsward", "bryn1"));

    const auto aMsgs = replies_of(*fx.clientA, rep::kTypeReceiveBatchedChatMessages, a0);
    const auto bMsgs = replies_of(*fx.clientB, rep::kTypeReceiveBatchedChatMessages, b0);
    check(aMsgs.size() == 1 && bMsgs.size() == 1, "P21A1: both sender and recipient receive 293 whisper");
    if (!aMsgs.empty() && !bMsgs.empty()) {
        const auto da = decode_293(aMsgs[0]->body);
        const auto db = decode_293(bMsgs[0]->body);
        check(da.channel == rep::kChatChannelWhisper && da.senderName == "Alden1" && da.recipientName == "Bryn1"
                  && da.body == "meet at windsward",
              "P21A1: sender sees whisper with exact recipientName");
        check(db.channel == rep::kChatChannelWhisper && db.senderName == "Alden1" && db.recipientName == "Bryn1"
                  && db.body == "meet at windsward",
              "P21A1: recipient sees whisper with exact senderName and recipientName");
    }

    // Whisper to offline / unknown character sends 1886 error to sender and nothing to B.
    const std::size_t a1 = fx.clientA->got.size();
    const std::size_t b1 = fx.clientB->got.size();
    fx.sendA(make_chat_send(fx.targetA(), fx.entityA()->id, rep::kChatChannelWhisper, "hello?", "GhostPlayer"));
    const auto errs = replies_of(*fx.clientA, rep::kTypeReceiveLocalizedSystemChatMessage, a1);
    check(errs.size() == 1, "P21A1: offline whisper sends 1886 ReceiveLocalizedSystemChatMessage");
    check(replies_of(*fx.clientB, rep::kTypeReceiveBatchedChatMessages, b1).empty(), "P21A1: other player gets nothing");
    if (!errs.empty()) {
        const auto d = decode_1886(errs[0]->body);
        check(d.channel == rep::kChatChannelSystem && d.recipientName == "GhostPlayer" && !d.body.empty(),
              "P21A1: 1886 carries System channel and offline recipient");
    }
}

void p21a_whisper_respects_blocks(const Options&) {
    WhisperFixture fx("2");
    // B blocks A -> A cannot whisper B, gets 1886 error, B gets nothing.
    check(fx.host->store.add_block(fx.playerB.characterId, fx.playerA.characterId, 100), "P21A2: B blocks A");
    const std::size_t a0 = fx.clientA->got.size();
    const std::size_t b0 = fx.clientB->got.size();
    fx.sendA(make_chat_send(fx.targetA(), fx.entityA()->id, rep::kChatChannelWhisper, "blocked msg", "Bryn2"));
    check(replies_of(*fx.clientA, rep::kTypeReceiveLocalizedSystemChatMessage, a0).size() == 1,
          "P21A2: blocked sender receives 1886 error");
    check(replies_of(*fx.clientA, rep::kTypeReceiveBatchedChatMessages, a0).empty(), "P21A2: blocked sender gets no whisper echo");
    check(replies_of(*fx.clientB, rep::kTypeReceiveBatchedChatMessages, b0).empty(), "P21A2: blocking recipient gets no whisper");

    // Unblock -> whisper succeeds again.
    check(fx.host->store.remove_block(fx.playerB.characterId, fx.playerA.characterId), "P21A2: B unblocks A");
    const std::size_t a1 = fx.clientA->got.size();
    const std::size_t b1 = fx.clientB->got.size();
    fx.sendA(make_chat_send(fx.targetA(), fx.entityA()->id, rep::kChatChannelWhisper, "unblocked!", "Bryn2"));
    check(replies_of(*fx.clientA, rep::kTypeReceiveBatchedChatMessages, a1).size() == 1
              && replies_of(*fx.clientB, rep::kTypeReceiveBatchedChatMessages, b1).size() == 1,
          "P21A2: whisper succeeds after unblock");
}

} // namespace

std::vector<Case> phase21a_whispers_cases() {
    return {
        {"P21A1", "Phase 21A: whisper delivery (channel 11) and 1886 offline/unknown error reply",
         p21a_whisper_delivery_and_offline_error},
        {"P21A2", "Phase 21A: whispers respect social blocks in both directions", p21a_whisper_respects_blocks},
    };
}

} // namespace soulwarden::backend::tests

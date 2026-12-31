// Phase 20F-5: native P2PTrade (122->4253, 1437->688, 4202->3364, 5263->5264, 495->4254, 4252->2179).

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "gamedata/slice_ids.h"
#include "server/hub/wire.h"
#include "server/rep/chat_messages.h"
#include "server/rep/titles_messages.h"
#include "server/rep/trade_messages.h"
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

Bytes tr_header(std::uint64_t target, std::uint64_t entity) {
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

struct TradeFixture {
    gamedata::SliceIds slice;
    std::unique_ptr<ServerHost> host;
    std::unique_ptr<FakeClient> client;
    const gamedata::SliceIds::Component* comp{nullptr};
    Player player;

    TradeFixture() {
        const char* fromEnv = std::getenv("SOULWARDEN_GAMEDATA_DIR");
        const char* home = std::getenv("HOME");
        const std::filesystem::path dir = fromEnv != nullptr && fromEnv[0] != 0
                                              ? std::filesystem::path(fromEnv)
                                              : std::filesystem::path(home != nullptr ? home : "") / ".local/share/soulwarden/gamedata";
        const bool loaded = slice.load((dir / "slice-ids.json").string());
        check(loaded, "P20F-5: slice-ids.json loads");
        comp = loaded ? slice.find_named(rep::kSocialComponentName) : nullptr;
        check(comp != nullptr, "P20F-5: player slice has component for facet check");
        service::RepServerOptions options;
        options.serverVersion = "test-version";
        options.playerSlice = &slice;
        host = std::make_unique<ServerHost>(options);
        player = add_player(host->store, "76561198000206904", "Trade Tester", "p20f-tr-char", "TradeHero",
                            state::WorldPosition{100.0F, 200.0F, 30.0F});
        client = std::make_unique<FakeClient>(27340);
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

void p20f_trade_codecs(const Options&) {
    const std::uint64_t t = 0x1111222233334444ULL;
    const std::uint64_t e = 0x5555666677778888ULL;

    const Bytes b = rep::write_trade_code_response(t, e, 9U);
    hub::Reader r(b);
    check(b.size() == 20U && r.u64() == t && r.u64() == e && r.u32() == 9U && r.ok() && r.left() == 0U,
          "P20FTR1: 0x26d52a0 response layout (header + u32)");

    check(!rep::read_trade_header_only(Bytes(15, 0)).has_value(), "P20FTR1: header-only rejects 15B");
    check(!rep::read_trade_header_only(Bytes(17, 0)).has_value(), "P20FTR1: header-only rejects 17B");
    check(rep::read_trade_header_only(tr_header(t, e)).has_value(), "P20FTR1: header-only accepts 16B");

    hub::Writer cw;
    cw.u64(t); cw.u64(e); cw.u32(3U);
    const auto c = rep::read_trade_cancel_request(cw.data());
    check(c.has_value() && c->reason == 3U, "P20FTR1: 4252 CancelTrade reader");
    check(!rep::read_trade_cancel_request(Bytes(16, 0)).has_value(), "P20FTR1: 4252 rejects 16B");
}

void p20f_trade_session(const Options&) {
    TradeFixture f;
    const std::uint64_t tgt = f.target();
    const std::uint64_t ent = f.own().id;

    // 122 -> 4253
    {
        const std::size_t mark = f.client->got.size();
        hub::Writer w; w.u64(tgt); w.u64(ent); w.u64(500U);
        f.send(rep::kTypeTradeUpdateOfferedCoin, w.data());
        const Sent* resp = find_reply(*f.client, rep::kTypeTradeUpdateOfferedCoinResp, mark);
        check(resp != nullptr && resp->body.size() == 20U, "P20FTR2: 122 replies with 4253");
    }
    // 1437 -> 688
    {
        const std::size_t mark = f.client->got.size();
        hub::Writer w; w.u64(tgt); w.u64(ent); w.size(0U);
        f.send(rep::kTypeTradeUpdateOfferedItems, w.data());
        const Sent* resp = find_reply(*f.client, rep::kTypeTradeUpdateOfferedItemsResp, mark);
        check(resp != nullptr && resp->body.size() == 20U, "P20FTR2: 1437 replies with 688");
    }
    // 4202 -> 3364, 5263 -> 5264, 495 -> 4254
    for (const auto& [reqType, respType] : std::vector<std::pair<std::uint32_t, std::uint32_t>>{
             {rep::kTypeTradeLockInOffer, rep::kTypeTradeLockInOfferResp},
             {rep::kTypeTradeCancelOfferLockIn, rep::kTypeTradeCancelOfferLockInResp},
             {rep::kTypeTradeConfirm, rep::kTypeTradeConfirmResp}}) {
        const std::size_t mark = f.client->got.size();
        f.send(reqType, tr_header(tgt, ent));
        const Sent* resp = find_reply(*f.client, respType, mark);
        check(resp != nullptr && resp->body.size() == 20U, "P20FTR2: header-only trade action replies with paired code");
    }
    // 4252 -> 2179 echoing reason
    {
        const std::size_t mark = f.client->got.size();
        hub::Writer w; w.u64(tgt); w.u64(ent); w.u32(4U);
        f.send(rep::kTypeTradeCancel, w.data());
        const Sent* resp = find_reply(*f.client, rep::kTypeTradeSessionEnded, mark);
        check(resp != nullptr, "P20FTR2: 4252 replies with 2179");
        if (resp != nullptr) {
            hub::Reader r(resp->body);
            check(r.u64() == tgt && r.u64() == ent && r.u32() == 4U && r.ok() && r.left() == 0U,
                  "P20FTR2: 2179 echoes cancel reason");
        }
    }
    // Wrong entity rejected
    {
        const std::size_t mark = f.client->got.size();
        f.send(rep::kTypeTradeConfirm, tr_header(tgt, ent + 1U));
        check(find_reply(*f.client, rep::kTypeTradeConfirmResp, mark) == nullptr,
              "P20FTR2: mismatched entity is ignored");
    }
    check(!rep::social_capture_type(rep::kTypeTradeLockInOffer), "P20FTR2: 4202 removed from capture");
    check(!rep::social_capture_type(rep::kTypeTradeCancel), "P20FTR2: 4252 removed from capture");
}

} // namespace

std::vector<Case> phase20f_trade_cases() {
    return {
        {"P20FTR1", "Phase 20F-5: P2PTrade wire codecs (0x26d52a0 response and cancel reader)", p20f_trade_codecs},
        {"P20FTR2", "Phase 20F-5: P2PTrade solo session replies, cancel echo, facet check", p20f_trade_session},
    };
}

} // namespace soulwarden::backend::tests

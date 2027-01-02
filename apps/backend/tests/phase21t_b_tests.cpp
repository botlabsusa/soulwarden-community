// Phase 21T-B: group pings (2407, 3486, 3490, 3491 and GroupData state 942).
#include <array>
#include <cstdint>
#include <limits>
#include <optional>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "gamedata/slice_ids.h"
#include "server/hub/wire.h"
#include "server/rep/chat_messages.h"
#include "server/rep/group_messages.h"
#include "server/rep/states/state_codecs.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/fake_client.h"
#include "support/server_host.h"
#include "support/test_players.h"
#include "world/groups.h"
#include "world/world.h"

namespace soulwarden::backend::tests {
namespace {

namespace rep = server::rep;
namespace hub = server::hub;
using Bytes = std::vector<std::uint8_t>;

// Walks one replicated state with the client 22469132 field sizes (client readers, not the server encoder).
struct ClientWalk {
    bool ok{false};
    std::map<std::pair<unsigned, unsigned>, std::vector<std::uint8_t>> fields;
    std::size_t end{0};
    std::string error;
};

std::size_t hub_size(std::span<const std::uint8_t> b, std::size_t& p, bool& ok) {
    if (p >= b.size()) { ok = false; return 0; }
    const std::uint8_t first = b[p++];
    if (first < 0x80) return first;
    if (p >= b.size()) { ok = false; return 0; }
    return (static_cast<std::size_t>(first & 0x7F) << 8) | b[p++];
}

ClientWalk walk_client_state(std::span<const std::uint8_t> b, std::uint32_t type) {
    ClientWalk w;
    const unsigned groups = type == 942 ? 6U : 2U;
    std::size_t p = 0;
    bool ok = true;
    auto need = [&](std::size_t n) { if (p + n > b.size()) ok = false; return ok; };
    if (!need(1)) { w.error = "empty"; return w; }
    const std::uint8_t gm = b[p++];
    for (unsigned g = 0; g < groups && ok; ++g) {
        if (((gm >> g) & 1U) == 0U) continue;
        unsigned base = 0;
        for (;;) {
            if (!need(1)) break;
            const std::uint8_t m = b[p++];
            for (unsigned bit = 0; bit < 7 && ok; ++bit) {
                if (((m >> bit) & 1U) == 0U) continue;
                const unsigned f = base + bit;
                const std::size_t st = p;
                int size = -1;
                if (type == 1994 && g == 0) {
                    size = f == 0 ? 16 : (f <= 2 ? 8 : -1);          // groupId 16 raw; raidId/opposingRaidId u64
                } else if (type == 1994 && g == 1 && (f == 5 || f == 6)) {
                    (void)hub_size(b, p, ok);                         // 0 -> full snapshot
                    if (!need(1)) break;
                    const std::uint8_t has = b[p++];
                    if (has != 0) (void)hub_size(b, p, ok);
                    if (!need(1)) break;
                    const std::uint8_t count = b[p++];
                    for (unsigned i = 0; i < count && ok; ++i) {
                        if (!need(17)) break;
                        p += 16;
                        const std::uint8_t ev = b[p++];
                        if (ev != 0) (void)hub_size(b, p, ok);
                        if (!need(32)) break;
                        p += 32;
                    }
                    size = static_cast<int>(p - st);
                    p = st;
                } else if (type == 942 && g == 0) {
                    if (f == 0) size = 3;
                    else if (f == 1) size = 10;
                    else if (f >= 2 && f <= 26) size = ((f - 2) % 5 == 4) ? 2 : 1;
                    else if (f == 27) size = 16;                // ReplicatedLeaderPingData
                    else if (f >= 33 && f <= 37) {
                        // 0x5ce6b10: flags u8 (+16 UUID when bit 0) + name string, then 0x5b55420: 7 u8 + u16
                        if (!need(1)) break;
                        const std::uint8_t flags = b[p++];
                        if ((flags & 1U) != 0U) p += 16;
                        const std::size_t ln = hub_size(b, p, ok);
                        p += ln + 9;
                        size = static_cast<int>(p - st);
                        p = st;
                    } else if (f == 38) size = 16;                   // groupId 16 raw
                    else if (f == 39) size = 8;
                    else if (f >= 40 && f <= 48) size = 1;
                } else if (type == 942 && g >= 1) {
                    if (f == 0) size = 3;
                    else if (f == 1) size = 10;
                    else if (f >= 2 && f <= 4) size = 1;
                    else if (f == 6) size = 15;                 // ReplicatedPingData
                    else if (f == 7) size = 9;                  // target id + count
                }
                if (size < 0 || !need(static_cast<std::size_t>(size))) {
                    ok = false;
                    w.error = "field (" + std::to_string(g) + "," + std::to_string(f) + ") at " + std::to_string(st);
                    break;
                }
                w.fields[{g, f}] = std::vector<std::uint8_t>(b.begin() + static_cast<std::ptrdiff_t>(st),
                                                            b.begin() + static_cast<std::ptrdiff_t>(st + static_cast<std::size_t>(size)));
                p += static_cast<std::size_t>(size);
            }
            if (!ok || (m & 0x80U) == 0U) break;
            base += 7;
        }
    }
    w.end = p;
    w.ok = ok && p == b.size();
    if (ok && p != b.size()) w.error = "trailing bytes " + std::to_string(b.size() - p);
    return w;
}



constexpr std::array<float, 3> kPosition{100.5F, 200.25F, -30.0F};

Bytes ping_body(std::uint64_t target, std::uint64_t entity, std::uint8_t type = 3, bool shout = true) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.u8(type);
    for (const float v : kPosition) w.f32(v);
    w.boolean(shout);
    return w.data();
}

Bytes target_body(std::uint64_t target, std::uint64_t entity, std::uint64_t id = 0x0102030405060708ULL) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.u64(id);
    return w.data();
}

Bytes header_body(std::uint64_t target, std::uint64_t entity) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    return w.data();
}

struct PingFixture {
    std::unique_ptr<ServerHost> host;
    std::vector<Player> players;
    std::vector<std::unique_ptr<FakeClient>> clients;

    PingFixture() {
        service::RepServerOptions options;
        options.serverVersion = "test-version";
        host = std::make_unique<ServerHost>(options);
        for (std::size_t i = 0; i < 3; ++i) {
            const std::string n = std::to_string(i);
            players.push_back(add_player(host->store, "7656119800021710" + n, "Ping Tester " + n,
                                         "p21tb-char-" + n, "PingHero" + n,
                                         state::WorldPosition{100.0F, 200.0F, 30.0F}));
            clients.push_back(std::make_unique<FakeClient>(static_cast<std::uint16_t>(27440 + i)));
            host->enter(*clients.back(), players.back().registration());
        }
        step();
    }

    void step() { host->steps(3, {clients[0].get(), clients[1].get(), clients[2].get()}); }
    std::string cid(std::size_t i) const { return players[i].characterId; }
    world::Entity& own(std::size_t i) { return *host->world.find_character(cid(i)); }

    void send(std::size_t i, std::uint32_t type, const Bytes& body) {
        host->datagram(clients[i]->peer, clients[i]->component_message(type, own(i).actor.bytes, body));
        step();
    }

    void ping(std::size_t i, std::uint8_t type = 3, bool shout = true) {
        send(i, rep::kTypeGroupPing, ping_body(1, own(i).id, type, shout));
    }
    void target(std::size_t i) {
        send(i, rep::kTypeGroupTargetPing, target_body(1, own(i).id));
    }
    void cancel(std::size_t i, std::uint32_t type) {
        send(i, type, header_body(1, own(i).id));
    }

    void form_group() {
        const auto inv = host->world.groups().invite(cid(0), "PingHero1");
        check(inv.error == world::GroupError::none, "P21T ping: invite");
        check(host->world.groups().reply_invite(cid(1), inv.inviteUuid, true) == world::GroupError::none,
              "P21T ping: accept");
    }

    world::Entity* group() {
        return host->world.find(host->world.groups().group_entity_id(own(0).groupId));
    }

    ClientWalk state() {
        world::Entity* g = group();
        check(g != nullptr, "P21T ping: group entity exists");
        if (g == nullptr) return {};
        ClientWalk w = walk_client_state(rep::encode_group_data_state(*g, rep::View::observer, host->world.clock()), 942);
        check(w.ok, "P21T ping: 942 decodes: " + w.error);
        return w;
    }

    std::optional<world::PingData> member(unsigned slot) {
        const ClientWalk w = state();
        const auto it = w.fields.find({slot + 1U, 6U});
        return it == w.fields.end() ? std::nullopt : rep::read_ping_data(it->second);
    }
    std::optional<world::TargetPingData> target_of(unsigned slot) {
        const ClientWalk w = state();
        const auto it = w.fields.find({slot + 1U, 7U});
        return it == w.fields.end() ? std::nullopt : rep::read_target_ping_data(it->second);
    }
    std::optional<world::LeaderPingData> leader() {
        const ClientWalk w = state();
        const auto it = w.fields.find({0U, 27U});
        return it == w.fields.end() ? std::nullopt : rep::read_leader_ping_data(it->second);
    }
};

void p21t4_parse(const Options&) {
    const Bytes b = ping_body(11, 22);
    const auto p = rep::read_group_ping_request(b);
    check(b.size() == 30 && p && p->header.target == 11 && p->header.entity == 22 && p->ping.type == 3
              && p->ping.position == kPosition && p->ping.shout,
          "P21T4: 2407 reads type, position and shout");
    const auto plain = rep::read_group_ping_request(ping_body(11, 22, 0, false));
    check(plain && plain->ping.type == 0 && !plain->ping.shout, "P21T4: 2407 contextual ping without shout");

    const Bytes t = target_body(11, 22);
    const auto tp = rep::read_group_target_ping_request(t);
    check(t.size() == 24 && tp && tp->header.target == 11 && tp->header.entity == 22
              && tp->targetId == 0x0102030405060708ULL, "P21T4: 3490 reads the target id");

    bool shortOk = true;
    for (std::size_t n = 0; n < b.size(); ++n) {
        shortOk = shortOk && !rep::read_group_ping_request(std::span<const std::uint8_t>(b).first(n));
    }
    for (std::size_t n = 0; n < t.size(); ++n) {
        shortOk = shortOk && !rep::read_group_target_ping_request(std::span<const std::uint8_t>(t).first(n));
    }
    Bytes extra = b;
    extra.push_back(0);
    Bytes extraT = t;
    extraT.push_back(0);
    check(shortOk && !rep::read_group_ping_request(extra) && !rep::read_group_target_ping_request(extraT),
          "P21T4: 2407 and 3490 reject every shorter length and trailing bytes");

    Bytes badShout = b;
    badShout.back() = 2;
    hub::Writer nan;
    nan.u64(11); nan.u64(22); nan.u8(1);
    nan.f32(std::numeric_limits<float>::quiet_NaN());
    nan.f32(0); nan.f32(0); nan.u8(0);
    check(!rep::read_group_ping_request(ping_body(11, 22, 15)) && !rep::read_group_ping_request(badShout)
              && !rep::read_group_ping_request(nan.data()),
          "P21T4: 2407 rejects invalid type, boolean and coordinate");

    PingFixture f;
    f.form_group();
    const auto rev = f.group()->changed[world::ComponentKey::groupData];
    f.send(1, rep::kTypeGroupPing, extra);
    f.send(1, rep::kTypeGroupTargetPing, header_body(1, f.own(1).id));
    f.send(1, rep::kTypeGroupPing, ping_body(1, f.own(0).id));
    check(f.group()->changed[world::ComponentKey::groupData] == rev && !f.member(0) && !f.member(1),
          "P21T4: malformed pings and a ping naming another entity do not change the group");
}

void p21t5_serializers(const Options&) {
    const world::PingData p{3, kPosition, true, 7};
    const Bytes pb = rep::write_ping_data(p);
    const Bytes expectedPing{3, 0x42, 0xc9, 0x00, 0x00, 0x43, 0x48, 0x40, 0x00,
                             0xc1, 0xf0, 0x00, 0x00, 1, 7};
    check(pb == expectedPing, "P21T5: ReplicatedPingData wire bytes");
    check(rep::read_ping_data(pb) == p, "P21T5: ReplicatedPingData round-trip");

    const world::LeaderPingData l{p, 4};
    const Bytes lb = rep::write_leader_ping_data(l);
    Bytes expectedLeader = expectedPing;
    expectedLeader.push_back(4);
    check(lb == expectedLeader, "P21T5: ReplicatedLeaderPingData wire bytes");
    check(rep::read_leader_ping_data(lb) == l, "P21T5: ReplicatedLeaderPingData round-trip");

    const world::TargetPingData t{0x0102030405060708ULL, 9};
    const Bytes tb = rep::write_target_ping_data(t);
    check(tb == Bytes{1, 2, 3, 4, 5, 6, 7, 8, 9}, "P21T5: target ping wire bytes");
    check(rep::read_target_ping_data(tb) == t, "P21T5: target ping round-trip");

    check(rep::read_ping_data(rep::write_ping_data(world::PingData{})) == world::PingData{}
              && rep::read_leader_ping_data(rep::write_leader_ping_data(world::LeaderPingData{})) == world::LeaderPingData{}
              && rep::read_target_ping_data(rep::write_target_ping_data(world::TargetPingData{})) == world::TargetPingData{},
          "P21T5: cancelled values round-trip");
    check(!rep::read_ping_data(lb) && !rep::read_leader_ping_data(pb) && !rep::read_target_ping_data(pb),
          "P21T5: replicated ping readers reject wrong lengths");
}

void p21t6_member(const Options&) {
    PingFixture f;
    f.form_group();
    check(!f.member(0) && !f.member(1) && !f.leader() && !f.target_of(1), "P21T6: no ping fields before the first ping");
    const auto rev = f.group()->changed[world::ComponentKey::groupData];
    f.ping(1, 3, true);
    check(f.member(1) == world::PingData{3, kPosition, true, 1}, "P21T6: member 1 ping sets (2, 6) with count 1");
    check(!f.member(0) && !f.leader(), "P21T6: a non-leader ping does not set leader or other member slots");
    check(f.group()->changed[world::ComponentKey::groupData] > rev, "P21T6: ping marks the group data for replication");

    f.ping(1, 3, true);
    check(f.member(1) && f.member(1)->count == 2, "P21T6: repeated ping increments the count");
    f.ping(1, 0, false);
    check(f.member(1) == world::PingData{world::kPingTypeMove, kPosition, false, 3},
          "P21T6: contextual ping is sent as Move (2)");

    f.target(1);
    check(f.target_of(1) == world::TargetPingData{0x0102030405060708ULL, 1}, "P21T6: target ping sets (2, 7)");
    f.target(1);
    check(f.target_of(1) && f.target_of(1)->count == 2, "P21T6: repeated target ping increments its count");

    f.host->world.groups().set_role(f.cid(1), 1);
    check(f.member(1) && f.member(1)->count == 3 && f.target_of(1) && f.target_of(1)->count == 2,
          "P21T6: group state refresh keeps the pings");
    check(world::next_ping_count(255) == 1, "P21T6: count wraps past the cancelled value 0");
}

void p21t7_leader(const Options&) {
    PingFixture f;
    f.form_group();
    f.ping(0, 1, true);
    check(f.leader() == world::LeaderPingData{world::PingData{1, kPosition, true, 1}, 0},
          "P21T7: leader ping sets (0, 27) with member index 0");
    check(f.member(0) == world::PingData{1, kPosition, true, 1}, "P21T7: leader ping also sets the leader member slot");
    f.ping(0, 4, false);
    check(f.leader() == world::LeaderPingData{world::PingData{4, kPosition, false, 2}, 0},
          "P21T7: second leader ping increments the count");

    check(f.host->world.groups().promote_leader(f.cid(0), "PingHero1") == world::GroupError::none, "P21T7: promote");
    check(f.leader() && f.leader()->ping.count == 0 && f.leader()->ping.type == 0,
          "P21T7: changing leader clears the previous leader ping");
    f.ping(1, 5, false);
    check(f.leader() == world::LeaderPingData{world::PingData{5, kPosition, false, 1}, 1},
          "P21T7: new leader ping has member index 1");
}

void p21t8_cancel(const Options&) {
    PingFixture f;
    f.form_group();
    f.ping(0);
    f.ping(1);
    f.target(0);
    f.target(1);

    f.cancel(1, rep::kTypeGroupCancelPing);
    check(f.member(1) == world::PingData{}, "P21T8: 3486 sets the member ping type and count to 0");
    check(f.leader() && f.leader()->ping.count == 1 && f.member(0) && f.member(0)->count == 1,
          "P21T8: a member cancel keeps the leader ping");
    check(f.target_of(1) && f.target_of(1)->count == 1, "P21T8: 3486 keeps the target ping");

    f.cancel(1, rep::kTypeGroupCancelTargetPing);
    check(f.target_of(1) == world::TargetPingData{}, "P21T8: 3491 clears the member target ping");
    check(f.target_of(0) && f.target_of(0)->count == 1, "P21T8: another member keeps its target ping");

    f.cancel(0, rep::kTypeGroupCancelPing);
    check(f.member(0) == world::PingData{} && f.leader() == world::LeaderPingData{world::PingData{}, 0},
          "P21T8: leader cancel clears both member and leader pings");
    f.ping(1);
    check(f.member(1) && f.member(1)->count == 1, "P21T8: a new ping after cancel is active again");
}

void p21t9_solo(const Options&) {
    PingFixture f;
    f.form_group();
    const auto rev = f.group()->changed[world::ComponentKey::groupData];
    const std::size_t mark = f.clients[2]->got.size();
    f.ping(2);
    f.target(2);
    f.cancel(2, rep::kTypeGroupCancelPing);
    f.cancel(2, rep::kTypeGroupCancelTargetPing);

    check(!world::kEnableSoloPingGroupEntity, "P21T9: solo ping group entity is disabled");
    check(f.own(2).groupId == 0 && f.host->world.groups().group_id_of(f.cid(2)) == 0
              && f.host->world.groups().group_by_id(2) == std::nullopt,
          "P21T9: solo requests create no group");
    check(f.group()->changed[world::ComponentKey::groupData] == rev && !f.member(0) && !f.member(1) && !f.leader(),
          "P21T9: solo requests do not change another group");
    bool clean = true;
    for (std::size_t i = mark; i < f.clients[2]->got.size(); ++i) {
        if (f.clients[2]->got[i].type == rep::kTypeGroupReceivedError) clean = false;
    }
    check(clean, "P21T9: solo requests get no error reply");
}

} // namespace

std::vector<Case> phase21t_ping_cases() {
    return {
        {"P21T4", "Phase 21T-B: 2407 and 3490 ping request parsing", p21t4_parse},
        {"P21T5", "Phase 21T-B: replicated ping serializer round-trips", p21t5_serializers},
        {"P21T6", "Phase 21T-B: group member ping and target ping slots and counts", p21t6_member},
        {"P21T7", "Phase 21T-B: leader ping", p21t7_leader},
        {"P21T8", "Phase 21T-B: cancel ping and target ping", p21t8_cancel},
        {"P21T9", "Phase 21T-B: solo ping is a no-op", p21t9_solo},
    };
}

} // namespace soulwarden::backend::tests

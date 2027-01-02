// Phase 21D: real LAN groups for friends (max 5, invite/accept/decline/leave/kick/promote, group chat 7, shared quest kill credit).

#include <array>
#include <span>
#include <algorithm>
#include <map>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "server/hub/wire.h"
#include "server/rep/chat_messages.h"
#include "server/rep/group_messages.h"
#include "server/rep/states/state_codecs.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/fake_client.h"
#include "support/server_host.h"
#include "support/state_decoder.h"
#include "support/test_players.h"
#include "world/groups.h"
#include "world/world.h"

namespace soulwarden::backend::tests {
namespace {

namespace rep = server::rep;
namespace hub = server::hub;

struct GroupChatSink : world::SessionSink {
    std::vector<std::pair<std::uint32_t, std::string>> chat;
    void character_lost(world::LostCause) override {}
    void public_chat(const std::string&, const std::string&, std::uint32_t channel, const std::string& text) override {
        chat.emplace_back(channel, text);
    }
};

std::string enter_player(ServerHost& host,
                         world::SessionId sessionId,
                         const std::string& suffix,
                         const std::string& name,
                         world::SessionSink& sink,
                         float x = 100.0F,
                         float y = 100.0F) {
    const std::string cid = "p21d-" + suffix;
    const state::WorldPosition pos{x, y, 10.0F};
    const Player p = add_player(host.store, "7656119800021" + suffix, name, cid, name, pos);
    const auto res = host.world.enter(sessionId, sink, cid, p.account.personaId);
    check(res.entity != 0, "P21D: enter_player " + name);
    return cid;
}

void p21d_lifecycle_max5_blocks_kick_promote(const Options&) {
    service::RepServerOptions options;
    options.serverVersion = "test-version";
    ServerHost host(options);

    GroupChatSink s1, s2, s3, s4, s5, s6;
    const std::string c1 = enter_player(host, 101, "001", "Alice", s1);
    const std::string c2 = enter_player(host, 102, "002", "Bob", s2);
    const std::string c3 = enter_player(host, 103, "003", "Cara", s3);
    const std::string c4 = enter_player(host, 104, "004", "Dan", s4);
    const std::string c5 = enter_player(host, 105, "005", "Eve", s5);
    const std::string c6 = enter_player(host, 106, "006", "Frank", s6);

    // Offline / self / blocked checks
    check(host.world.groups().invite(c1, "NobodyOnline").error == world::GroupError::notOnline,
          "P21D1: inviting offline player fails with notOnline");
    check(host.world.groups().invite(c1, "Alice").error == world::GroupError::selfTarget,
          "P21D1: inviting self fails with selfTarget");
    check(host.store.add_block(c2, c1, 1000), "P21D1: Bob blocks Alice");
    check(host.world.groups().invite(c1, "bob").error == world::GroupError::blocked,
          "P21D1: inviting blocker fails with blocked");
    check(host.store.remove_block(c2, c1), "P21D1: Bob unblocks Alice");

    // Invite + decline
    const auto invDecline = host.world.groups().invite(c1, "Bob");
    check(invDecline.error == world::GroupError::none && host.world.groups().pending_invites_for(c2).size() == 1,
          "P21D1: invite recorded for Bob");
    check(host.world.groups().reply_invite(c2, invDecline.inviteUuid, false) == world::GroupError::none,
          "P21D1: Bob declines invite");
    check(host.world.groups().group_id_of(c1) == 0 && host.world.groups().group_id_of(c2) == 0
              && host.world.groups().pending_invites_for(c2).empty(),
          "P21D1: decline forms no group and clears invite");

    // Invite + accept up to max 5
    const auto inv2 = host.world.groups().invite(c1, "Bob");
    check(inv2.error == world::GroupError::none && host.world.groups().reply_invite(c2, inv2.inviteUuid, true) == world::GroupError::none,
          "P21D1: Alice + Bob form a group");
    const auto g12 = host.world.groups().group_of_character(c1);
    check(g12.has_value() && g12->members.size() == 2 && g12->leaderCharacterId == c1
              && host.world.find_character(c1)->groupId == g12->id && host.world.find_character(c2)->groupId == g12->id,
          "P21D1: both entities carry matching groupId and Alice is leader");

    // Non-leader cannot invite or kick
    check(host.world.groups().invite(c2, "Cara").error == world::GroupError::notLeader,
          "P21D1: non-leader cannot invite");
    check(host.world.groups().kick(c2, "Alice") == world::GroupError::notLeader,
          "P21D1: non-leader cannot kick");

    for (const auto& [cid, name] : std::vector<std::pair<std::string, std::string>>{{c3, "Cara"}, {c4, "Dan"}, {c5, "Eve"}}) {
        const auto inv = host.world.groups().invite(c1, name);
        check(inv.error == world::GroupError::none && host.world.groups().reply_invite(cid, inv.inviteUuid, true) == world::GroupError::none,
              "P21D1: " + name + " joins group");
    }
    check(host.world.groups().group_of_character(c1)->members.size() == 5, "P21D1: group reaches max 5 members");
    check(host.world.groups().invite(c1, "Frank").error == world::GroupError::groupFull,
          "P21D1: 6th invite rejected with groupFull");

    // Promote leader + kick + leader leave auto-promotion + disband below 2
    check(host.world.groups().promote_leader(c1, "Bob") == world::GroupError::none
              && host.world.groups().group_of_character(c1)->leaderCharacterId == c2,
          "P21D1: Alice promotes Bob to leader");
    check(host.world.groups().kick(c2, "Eve") == world::GroupError::none
              && host.world.groups().group_id_of(c5) == 0 && host.world.find_character(c5)->groupId == 0,
          "P21D1: Bob kicks Eve");
    check(host.world.groups().leave(c2) == world::GroupError::none, "P21D1: leader Bob leaves");
    const auto afterLeave = host.world.groups().group_of_character(c1);
    check(afterLeave.has_value() && afterLeave->members.size() == 3 && afterLeave->leaderCharacterId == c1,
          "P21D1: leader leaving auto-promotes next member (Alice)");
    check(host.world.groups().kick(c1, "Dan") == world::GroupError::none, "P21D1: Alice kicks Dan (2 left)");
    check(host.world.groups().leave(c3) == world::GroupError::none, "P21D1: Cara leaves (<2 -> disband)");
    check(host.world.groups().group_id_of(c1) == 0 && host.world.find_character(c1)->groupId == 0,
          "P21D1: group disbands cleanly when dropping below 2 members");
}

void p21d_group_chat_channel7(const Options&) {
    service::RepServerOptions options;
    options.serverVersion = "test-version";
    ServerHost host(options);

    GroupChatSink s1, s2, s3;
    const std::string c1 = enter_player(host, 201, "101", "Lia", s1);
    const std::string c2 = enter_player(host, 202, "102", "Max", s2);
    const std::string c3 = enter_player(host, 203, "103", "Nora", s3);

    // Ungrouped channel 7 sends to 0
    check(host.world.relay_public_chat(201, 7, "solo?") == 0, "P21D2: ungrouped channel 7 delivers to 0");

    // Form group Lia + Max (Nora outside)
    const auto inv = host.world.groups().invite(c1, "Max");
    check(inv.error == world::GroupError::none && host.world.groups().reply_invite(c2, inv.inviteUuid, true) == world::GroupError::none,
          "P21D2: Lia and Max form group");

    const std::size_t delivered = host.world.relay_public_chat(201, 7, "pulling boss");
    check(delivered == 2 && s1.chat.size() == 1 && s2.chat.size() == 1 && s3.chat.empty(),
          "P21D2: channel 7 delivers to group members only, excluding Nora");

    // Leave disbands -> channel 7 returns to 0
    check(host.world.groups().leave(c2) == world::GroupError::none, "P21D2: Max leaves");
    check(host.world.relay_public_chat(201, 7, "after disband") == 0,
          "P21D2: channel 7 delivers to 0 after group disbands");
}

void p21d_shared_quest_kill_credit_and_range(const Options&) {
    service::RepServerOptions options;
    options.serverVersion = "test-version";
    ServerHost host(options);

    GroupChatSink s1, s2, s3;
    const std::string c1 = enter_player(host, 301, "201", "Killer", s1, 100.0F, 100.0F);
    const std::string c2 = enter_player(host, 302, "202", "NearMate", s2, 130.0F, 100.0F); // 30 m (within 60 m)
    const std::string c3 = enter_player(host, 303, "203", "FarMate", s3, 250.0F, 100.0F);  // 150 m (outside 60 m)

    const auto inv2 = host.world.groups().invite(c1, "NearMate");
    check(inv2.error == world::GroupError::none && host.world.groups().reply_invite(c2, inv2.inviteUuid, true) == world::GroupError::none,
          "P21D3: NearMate joins group");
    const auto inv3 = host.world.groups().invite(c1, "FarMate");
    check(inv3.error == world::GroupError::none && host.world.groups().reply_invite(c3, inv3.inviteUuid, true) == world::GroupError::none,
          "P21D3: FarMate joins group");

    const auto* e1 = host.world.find_character(c1);
    const auto* e2 = host.world.find_character(c2);
    const auto* e3 = host.world.find_character(c3);
    check(e1 != nullptr && e2 != nullptr && e3 != nullptr && e1->groupId != 0 && e1->groupId == e2->groupId && e1->groupId == e3->groupId,
          "P21D3: all three share the same LAN groupId");
    check(world::horizontal_distance(e1->position, e2->position) <= world::kGroupQuestCreditRange,
          "P21D3: NearMate is within kGroupQuestCreditRange (60m)");
    check(world::horizontal_distance(e1->position, e3->position) > world::kGroupQuestCreditRange,
          "P21D3: FarMate is outside kGroupQuestCreditRange (60m)");

    // Disconnect cleanup: Killer disconnects -> NearMate becomes leader; FarMate disconnects -> group disbands
    check(host.world.leave(301), "P21D3: Killer disconnects");
    const auto afterDisc = host.world.groups().group_of_character(c2);
    check(afterDisc.has_value() && afterDisc->members.size() == 2 && afterDisc->leaderCharacterId == c2,
          "P21D3: disconnect removes Killer and promotes NearMate to leader");
    check(host.world.leave(303), "P21D3: FarMate disconnects");
    check(host.world.groups().group_id_of(c2) == 0 && host.world.find_character(c2)->groupId == 0,
          "P21D3: second disconnect disbands group cleanly");
}

void p21d_wire_codecs(const Options&) {
    hub::Writer wInv;
    wInv.u64(0x1111ULL);
    wInv.u64(0x2222ULL);
    wInv.string("Bob");
    std::array<std::uint8_t, 16> uuid{};
    uuid[0] = 0xAB;
    wInv.raw(uuid);
    wInv.u8(0);
    const auto invReq = rep::read_group_invite_request(wInv.data());
    check(invReq.has_value() && invReq->target == 0x1111ULL && invReq->entity == 0x2222ULL
              && invReq->targetIdOrName == "Bob" && invReq->uuid[0] == 0xAB && !invReq->isRaid,
          "P21D4: 3492 RequestGroupInvite parses target, entity, name, uuid, and isRaid");

    hub::Writer wRep;
    wRep.u64(0x1111ULL);
    wRep.u64(0x2222ULL);
    wRep.raw(uuid);
    wRep.u32(1U);
    const auto repReq = rep::read_group_reply_invite_request(wRep.data());
    check(repReq.has_value() && repReq->inviteUuid[0] == 0xAB && repReq->reply == 1U,
          "P21D4: 3495 RequestReplyToGroupInvite parses inviteUuid and accept reply");

    hub::Writer wTgt;
    wTgt.u64(0x1111ULL);
    wTgt.u64(0x2222ULL);
    wTgt.string("Cara");
    const auto tgtReq = rep::read_group_target_request(wTgt.data());
    check(tgtReq.has_value() && tgtReq->targetIdOrName == "Cara",
          "P21D4: 3502/4514 group target request parses targetIdOrName");
}

} // namespace

void p21d_replicated_states_and_group_entity(const Options&) {
    service::RepServerOptions options;
    options.serverVersion = "test-version";
    ServerHost host(options);


    GroupChatSink s1, s2, s3;
    const std::string c1 = enter_player(host, 401, "401", "Alice", s1);
    const std::string c2 = enter_player(host, 402, "402", "Bob", s2);
    const std::string c3 = enter_player(host, 403, "403", "Cara", s3);

    world::Entity* e1 = host.world.find_online_character_by_id_or_name(c1);
    world::Entity* e2 = host.world.find_online_character_by_id_or_name(c2);
    world::Entity* e3 = host.world.find_online_character_by_id_or_name(c3);
    check(e1 != nullptr && e2 != nullptr && e3 != nullptr, "P21D5: all 3 players online");

    // 1. Solo state 1994: owner gets non-empty fragment, observer gets empty; groupUuidText is empty.
    check(e1->groupUuidText.empty(), "P21D5: solo player has empty groupUuidText");
    check(!e1->changed.contains(world::ComponentKey::groups), "P21D5: solo entered player defers ComponentKey::groups until group activity");
    const hub::Bytes soloOwner = rep::encode_groups_state(*e1, rep::View::owner, host.world.clock());
    const hub::Bytes soloObserver = rep::encode_groups_state(*e1, rep::View::observer, host.world.clock());
    check(!soloOwner.empty(), "P21D5: solo owner 1994 state encodes");
    check(soloObserver.empty(), "P21D5: observer 1994 state is empty");

    // 2. Invite updates outbound (Alice) and inbound (Bob) invite snapshots and touches ComponentKey::groups.
    const world::Revision rev1Before = e1->changed[world::ComponentKey::groups];
    const world::Revision rev2Before = e2->changed[world::ComponentKey::groups];
    const auto inv = host.world.groups().invite(c1, "Bob");
    check(inv.error == world::GroupError::none, "P21D5: Alice invites Bob");
    check(e1->outboundGroupInvites.size() == 1 && e1->inboundGroupInvites.empty(),
          "P21D5: Alice has 1 outbound invite in state 1994");
    check(e2->inboundGroupInvites.size() == 1 && e2->outboundGroupInvites.empty(),
          "P21D5: Bob has 1 inbound invite in state 1994");
    check(e1->changed[world::ComponentKey::groups] > rev1Before && e2->changed[world::ComponentKey::groups] > rev2Before,
          "P21D5: invite touches ComponentKey::groups on both players");
    const hub::Bytes invBytes = rep::encode_groups_state(*e2, rep::View::owner, host.world.clock());
    check(invBytes.size() > soloOwner.size(), "P21D5: inbound invite grows encoded 1994 state");

    // 3. Accept forms group, clears invites, spawns groupgde entity, and encodes 942 GroupData state.
    check(host.world.groups().reply_invite(c2, inv.inviteUuid, true) == world::GroupError::none,
          "P21D5: Bob accepts invite");
    check(e1->inboundGroupInvites.empty() && e1->outboundGroupInvites.empty(),
          "P21D5: Alice invites cleared after accept");
    check(e2->inboundGroupInvites.empty() && e2->outboundGroupInvites.empty(),
          "P21D5: Bob invites cleared after accept");
    check(e1->groupUuidText.size() == 36 && e1->groupUuidText == e2->groupUuidText,
          "P21D5: Alice and Bob share dashed 36-char group UUID");

    const world::EntityId groupEntId = host.world.groups().group_entity_id(e1->groupId);
    check(groupEntId != 0, "P21D5: group entity spawned");
    const world::Entity* groupEnt = host.world.find(groupEntId);
    check(groupEnt != nullptr && groupEnt->kind == world::EntityKind::object && groupEnt->object.groupEntity,
          "P21D5: group entity is a groupEntity object");
    check(groupEnt->object.subId == 2 && groupEnt->object.asset[0] == 0xB4 && groupEnt->object.asset[15] == 0xAD,
          "P21D5: group entity uses slices/groups/groupgde.dynamicslice AssetId and subId 2");
    check(groupEnt->object.groupMembers.size() == 2 && groupEnt->object.groupMembers[0].isLeader
              && !groupEnt->object.groupMembers[1].isLeader,
          "P21D5: group entity has 2 members with Alice as leader");
    const hub::Bytes gdBytes = rep::encode_group_data_state(*groupEnt, rep::View::observer, host.world.clock());
    check(!gdBytes.empty(), "P21D5: 942 GroupData state encodes non-empty");
    const world::Revision gdRev1 = groupEnt->changed.at(world::ComponentKey::groupData);

    // 4. Role change, 3rd member join, leader promotion, and kick all update 942 state.
    host.world.groups().set_role(c2, 2U);
    check(groupEnt->changed.at(world::ComponentKey::groupData) > gdRev1 && groupEnt->object.groupMembers[1].role == 2U,
          "P21D5: set_role updates group entity snapshot and revision");
    const auto inv3 = host.world.groups().invite(c1, "Cara");
    check(inv3.error == world::GroupError::none && host.world.groups().reply_invite(c3, inv3.inviteUuid, true) == world::GroupError::none,
          "P21D5: Cara joins group");
    check(groupEnt->object.groupMembers.size() == 3, "P21D5: group entity has 3 members");

    const world::Revision gdRev2 = groupEnt->changed.at(world::ComponentKey::groupData);
    check(host.world.groups().promote_leader(c1, "Bob") == world::GroupError::none, "P21D5: promote Bob");
    check(groupEnt->changed.at(world::ComponentKey::groupData) > gdRev2 && !groupEnt->object.groupMembers[0].isLeader
              && groupEnt->object.groupMembers[1].isLeader,
          "P21D5: promote_leader updates leader flag in group entity");

    check(host.world.groups().kick(c2, "Cara") == world::GroupError::none, "P21D5: Bob kicks Cara");
    check(e3->groupId == 0 && e3->groupUuidText.empty(), "P21D5: kicked Cara has empty groupUuidText");
    check(groupEnt->object.groupMembers.size() == 2, "P21D5: group entity shrinks to 2 members after kick");

    // 5. Auto-disband when Bob leaves removes the group entity from World and clears Alice's groupUuidText.
    check(host.world.groups().leave(c2) == world::GroupError::none, "P21D5: Bob leaves -> auto-disband");
    check(host.world.find(groupEntId) == nullptr, "P21D5: disbanded group entity removed from World");
    check(e1->groupId == 0 && e1->groupUuidText.empty(), "P21D5: Alice groupUuidText cleared on disband");
}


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

void p21d_client_field_sizes_1994_942(const Options&) {
    service::RepServerOptions options;
    options.serverVersion = "test-version";
    ServerHost host(options);
    GroupChatSink s1, s2;
    const std::string c1 = enter_player(host, 601, "601", "SizeAlice", s1);
    const std::string c2 = enter_player(host, 602, "602", "SizeBob", s2);
    world::Entity* e1 = host.world.find_online_character_by_id_or_name(c1);
    world::Entity* e2 = host.world.find_online_character_by_id_or_name(c2);
    check(e1 != nullptr && e2 != nullptr, "P21D6: both players online");
    if (e1 == nullptr || e2 == nullptr) return;

    const hub::Bytes solo = rep::encode_groups_state(*e1, rep::View::owner, host.world.clock());
    const ClientWalk soloWalk = walk_client_state(solo, 1994);
    check(soloWalk.ok, "P21D6: solo 1994 reads to the end with client field sizes: " + soloWalk.error);
    const auto soloGid = soloWalk.fields.find({0, 0});
    check(soloGid != soloWalk.fields.end() && soloGid->second.size() == 16
              && std::all_of(soloGid->second.begin(), soloGid->second.end(), [](std::uint8_t v) { return v == 0; }),
          "P21D6: solo 1994 groupId is 16 zero bytes");
    const auto soloRaid = soloWalk.fields.find({0, 1});
    const auto soloOpp = soloWalk.fields.find({0, 2});
    check(soloRaid != soloWalk.fields.end() && soloRaid->second.size() == 8 && soloOpp != soloWalk.fields.end() && soloOpp->second.size() == 8,
          "P21D6: 1994 raidId and opposingRaidId are u64");

    const auto inv = host.world.groups().invite(c1, "SizeBob");
    check(inv.error == world::GroupError::none, "P21D6: invite");
    const ClientWalk invWalk = walk_client_state(rep::encode_groups_state(*e2, rep::View::owner, host.world.clock()), 1994);
    check(invWalk.ok && invWalk.fields.count({1, 5}) == 1, "P21D6: 1994 with an inbound invite reads to the end: " + invWalk.error);
    check(host.world.groups().reply_invite(c2, inv.inviteUuid, true) == world::GroupError::none, "P21D6: accept");

    e1 = host.world.find_online_character_by_id_or_name(c1);
    const ClientWalk grouped = walk_client_state(rep::encode_groups_state(*e1, rep::View::owner, host.world.clock()), 1994);
    check(grouped.ok, "P21D6: grouped 1994 reads to the end with client field sizes: " + grouped.error);
    const auto gid = grouped.fields.find({0, 0});
    check(gid != grouped.fields.end() && gid->second.size() == 16 && e1->groupUuidText.size() == 36
              && gid->second[0] == static_cast<std::uint8_t>(std::stoi(e1->groupUuidText.substr(0, 2), nullptr, 16))
              && gid->second[15] == static_cast<std::uint8_t>(std::stoi(e1->groupUuidText.substr(34, 2), nullptr, 16))
              && std::any_of(gid->second.begin(), gid->second.end(), [](std::uint8_t v) { return v != 0; }),
          "P21D6: grouped 1994 groupId is the 16 raw UUID bytes");

    const world::Entity* groupEnt = host.world.find(host.world.groups().group_entity_id(e1->groupId));
    check(groupEnt != nullptr, "P21D6: group entity");
    if (groupEnt == nullptr) return;
    const ClientWalk gd = walk_client_state(rep::encode_group_data_state(*groupEnt, rep::View::observer, host.world.clock()), 942);
    check(gd.ok, "P21D6: 942 reads to the end with client field sizes: " + gd.error);
    const auto dgid = gd.fields.find({0, 38});
    check(dgid != gd.fields.end() && dgid->second.size() == 16 && gid != grouped.fields.end() && dgid->second == gid->second,
          "P21D6: 942 groupId is the same 16 raw UUID bytes as 1994");
    bool baseOk = true;
    for (unsigned i = 0; i < 5; ++i) {
        const auto it = gd.fields.find({0, 33 + i});
        if (it == gd.fields.end()) { baseOk = false; continue; }
        const auto& v = it->second;
        std::size_t expect = 0;
        if (i < 2) {
            const std::string name = i == 0 ? "SizeAlice" : "SizeBob";
            expect = 1 + 16 + 1 + name.size() + 9;
        } else {
            expect = 1 + 1 + 9;
        }
        baseOk = baseOk && v.size() == expect;
    }
    check(baseOk, "P21D6: 942 groupMemberBaseData is uuid ref + name + 9 tail bytes (client 0x5ce6b10 + 0x5b55420)");
    check(gd.fields.count({1, 3}) == 1 && gd.fields.at({1, 3}).size() == 1 && gd.fields.count({2, 4}) == 1 && gd.fields.at({2, 4}).size() == 1,
          "P21D6: 942 member faction and level are u8");
}

std::vector<Case> phase21d_groups_cases() {
    return {
        {"P21D1", "Phase 21D: LAN group invite/accept/decline, max-5 cap, blocks, promote, kick, and auto-disband",
         p21d_lifecycle_max5_blocks_kick_promote},
        {"P21D2", "Phase 21D: LAN group chat channel 7 routing and isolation on leave/disband",
         p21d_group_chat_channel7},
        {"P21D3", "Phase 21D: LAN group quest-credit range rules and disconnect cleanup/auto-promotion",
         p21d_shared_quest_kill_credit_and_range},
        {"P21D4", "Phase 21D: 3492/3495/3502/4514 group wire request codecs",
         p21d_wire_codecs},
        {"P21D5", "Phase 21D: 1994 GroupsComponent & 942 GroupData replicated state client wiring and group entity lifecycle",
         p21d_replicated_states_and_group_entity},
        {"P21D6", "Phase 21D fix: 1994 and 942 field sizes follow the client 22469132 readers (groupId 16 raw bytes, raid ids u64, base data tail 9 bytes)",
         p21d_client_field_sizes_1994_942},
    };
}

} // namespace soulwarden::backend::tests

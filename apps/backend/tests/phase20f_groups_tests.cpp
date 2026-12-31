// Phase 20F-4: native Groups & Group Finder (5461->5459, 5463->5458, 1960->3461, 1147->1730, 3509->1089, 1683->3459, 3492->3453).

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "gamedata/slice_ids.h"
#include "server/hub/wire.h"
#include "server/rep/chat_messages.h"
#include "server/rep/group_messages.h"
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

Bytes grp_header(std::uint64_t target, std::uint64_t entity) {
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

struct GroupsFixture {
    gamedata::SliceIds slice;
    std::unique_ptr<ServerHost> host;
    std::unique_ptr<FakeClient> client;
    const gamedata::SliceIds::Component* comp{nullptr};
    Player player;

    GroupsFixture() {
        const char* fromEnv = std::getenv("SOULWARDEN_GAMEDATA_DIR");
        const char* home = std::getenv("HOME");
        const std::filesystem::path dir = fromEnv != nullptr && *fromEnv != 0
                                              ? std::filesystem::path(fromEnv)
                                              : std::filesystem::path(home != nullptr ? home : "") / ".local/share/soulwarden/gamedata";
        const bool loaded = slice.load((dir / "slice-ids.json").string());
        check(loaded, "P20F-4: slice-ids.json loads");
        comp = loaded ? slice.find_named(rep::kSocialComponentName) : nullptr;
        check(comp != nullptr, "P20F-4: player slice has component for facet check");
        service::RepServerOptions options;
        options.serverVersion = "test-version";
        options.playerSlice = &slice;
        host = std::make_unique<ServerHost>(options);
        player = add_player(host->store, "76561198000206903", "Group Tester", "p20f-grp-char", "GroupHero",
                            state::WorldPosition{100.0F, 200.0F, 30.0F});
        client = std::make_unique<FakeClient>(27330);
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

void p20fg_codecs(const Options&) {
    const std::uint64_t t = 0x1111222233334444ULL;
    const std::uint64_t e = 0x5555666677778888ULL;

    // 5459 all activity lobby counts (varint count <= 4 + count * u32)
    {
        const Bytes b = rep::write_all_activity_lobby_counts(t, e);
        hub::Reader r(b);
        check(r.u64() == t && r.u64() == e, "P20FG1: 5459 header");
        const std::uint32_t cnt = r.size();
        check(cnt == (rep::kGroupLobbyCountsSendEmpty ? 0U : 4U), "P20FG1: 5459 varint count");
        for (std::uint32_t i = 0; i < cnt; ++i) {
            check(r.u32() == 0U, "P20FG1: 5459 zero count");
        }
        check(r.ok() && r.left() == 0U, "P20FG1: 5459 exact length");
    }

    // 5458 activity lobby counts (header + u8 activityType + varint(0))
    {
        const Bytes b = rep::write_activity_lobby_counts(t, e, 3U);
        hub::Reader r(b);
        check(r.u64() == t && r.u64() == e && r.u8() == 3U && r.size() == 0U && r.ok() && r.left() == 0U,
              "P20FG1: 5458 layout (header + u8 + varint(0))");
    }

    // 3461 empty group finder list (header + varint(0) + string("") + bool(false) = 19 bytes)
    {
        const Bytes b = rep::write_group_finder_list_empty(t, e);
        hub::Reader r(b);
        check(b.size() == 19U && r.u64() == t && r.u64() == e && r.size() == 0U && r.string().empty()
                  && r.u8() == 0U && r.ok() && r.left() == 0U,
              "P20FG1: 3461 empty list layout");
    }

    // 3453 error message (header + u32 error + u8(0) absent UUID = 21 bytes)
    {
        const Bytes b = rep::write_group_error_message(t, e, 7U);
        hub::Reader r(b);
        check(b.size() == 21U && r.u64() == t && r.u64() == e && r.u32() == 7U && r.u8() == 0U && r.ok() && r.left() == 0U,
              "P20FG1: 3453 error layout");
    }

    check(!rep::read_group_header_only(Bytes(15, 0)).has_value(), "P20FG1: header-only rejects 15B");
    check(!rep::read_group_header_only(Bytes(17, 0)).has_value(), "P20FG1: header-only rejects 17B");
    check(rep::read_group_header_only(grp_header(t, e)).has_value(), "P20FG1: header-only accepts 16B");

    hub::Writer act;
    act.u64(t); act.u64(e); act.u8(2U);
    const auto a = rep::read_group_activity_request(act.data());
    check(a.has_value() && a->activityType == 2U, "P20FG1: 5463 reader");

    hub::Writer lv;
    lv.u64(t); lv.u64(e); lv.u32(5U);
    const auto l = rep::read_group_leave_request(lv.data());
    check(l.has_value() && l->reason == 5U, "P20FG1: 2252 reader");

    hub::Writer rl;
    rl.u64(t); rl.u64(e); rl.u8(1U);
    const auto role = rep::read_group_choose_role_request(rl.data());
    check(role.has_value() && role->role == 1U, "P20FG1: 5390 reader");
}

void p20fg_group_finder(const Options&) {
    GroupsFixture f;
    const std::uint64_t tgt = f.target();
    const std::uint64_t ent = f.own().id;

    // 5461 -> 5459
    std::size_t mark = f.client->got.size();
    f.send(rep::kTypeGroupAllActivityLobbyCounts, grp_header(tgt, ent));
    check(find_reply(*f.client, rep::kTypeGroupAllActivityLobbyCountsReply, mark) != nullptr,
          "P20FG2: 5461 replies with 5459");

    // 5463 -> 5458 echoing activityType
    {
        mark = f.client->got.size();
        hub::Writer w;
        w.u64(tgt); w.u64(ent); w.u8(2U);
        f.send(rep::kTypeGroupActivityLobbyCounts, w.data());
        const Sent* r5458 = find_reply(*f.client, rep::kTypeGroupActivityLobbyCountsReply, mark);
        check(r5458 != nullptr, "P20FG2: 5463 replies with 5458");
        if (r5458 != nullptr) {
            hub::Reader rd(r5458->body);
            check(rd.u64() == tgt && rd.u64() == ent && rd.u8() == 2U && rd.size() == 0U && rd.ok() && rd.left() == 0U,
                  "P20FG2: 5458 echoes activityType=2 and count=0");
        }
    }

    // 1960 -> 3461 empty list
    {
        mark = f.client->got.size();
        hub::Writer w;
        w.u64(tgt); w.u64(ent); w.u32(0U);
        f.send(rep::kTypeGroupFinderGetList, w.data());
        const Sent* r3461 = find_reply(*f.client, rep::kTypeGroupFinderGetListSuccess, mark);
        check(r3461 != nullptr && r3461->body.size() == 19U, "P20FG2: 1960 replies with 3461 empty list");
    }

    // 1147 -> 1730 failed
    {
        mark = f.client->got.size();
        hub::Writer w;
        w.u64(tgt); w.u64(ent); w.u64(99U);
        f.send(rep::kTypeGroupFinderGetGroup, w.data());
        const Sent* r1730 = find_reply(*f.client, rep::kTypeGroupFinderGetGroupFailed, mark);
        check(r1730 != nullptr && r1730->body.size() == 17U, "P20FG2: 1147 replies with 1730");
    }

    // 3509 -> 1089 failed
    {
        mark = f.client->got.size();
        hub::Writer w;
        w.u64(tgt); w.u64(ent); w.u32(1U);
        f.send(rep::kTypeGroupFinderCreateGroup, w.data());
        const Sent* r1089 = find_reply(*f.client, rep::kTypeGroupFinderCreateGroupFailed, mark);
        check(r1089 != nullptr && r1089->body.size() == 17U, "P20FG2: 3509 replies with 1089");
    }

    // 1683 -> 3459 remove success
    {
        mark = f.client->got.size();
        f.send(rep::kTypeGroupFinderRemoveGroup, grp_header(tgt, ent));
        const Sent* r3459 = find_reply(*f.client, rep::kTypeGroupFinderRemoveGroupSuccess, mark);
        check(r3459 != nullptr && r3459->body.size() == 16U, "P20FG2: 1683 replies with 3459");
    }

    // Wrong entity ID is rejected
    mark = f.client->got.size();
    f.send(rep::kTypeGroupAllActivityLobbyCounts, grp_header(tgt, ent + 1U));
    check(find_reply(*f.client, rep::kTypeGroupAllActivityLobbyCountsReply, mark) == nullptr,
          "P20FG2: mismatched entity is ignored");
}

void p20fg_solo_actions(const Options&) {
    GroupsFixture f;
    const std::uint64_t tgt = f.target();
    const std::uint64_t ent = f.own().id;

    // 3492 invite -> 3453 error
    {
        const std::size_t mark = f.client->got.size();
        hub::Writer w;
        w.u64(tgt); w.u64(ent); w.u64(42U);
        f.send(rep::kTypeGroupInvite, w.data());
        const Sent* r3453 = find_reply(*f.client, rep::kTypeGroupReceivedError, mark);
        check(r3453 != nullptr, "P20FG3: 3492 invite replies with 3453 error");
        if (r3453 != nullptr) {
            hub::Reader rd(r3453->body);
            check(rd.u64() == tgt && rd.u64() == ent && rd.u32() == rep::kGroupInviteErrorCode
                      && rd.u8() == 0U && rd.ok() && rd.left() == 0U,
                  "P20FG3: 3453 carries error code and absent UUID");
        }
    }

    // 5390 role + 2252 leave + 2407/3486 pings handled cleanly with no 3453 error
    {
        const std::size_t mark = f.client->got.size();
        hub::Writer r; r.u64(tgt); r.u64(ent); r.u8(2U);
        f.send(rep::kTypeGroupChooseRole, r.data());
        hub::Writer l; l.u64(tgt); l.u64(ent); l.u32(0U);
        f.send(rep::kTypeGroupLeave, l.data());
        f.send(rep::kTypeGroupPing, grp_header(tgt, ent));
        f.send(rep::kTypeGroupCancelPing, grp_header(tgt, ent));
        check(find_reply(*f.client, rep::kTypeGroupReceivedError, mark) == nullptr,
              "P20FG3: role/leave/ping are clean solo no-ops");
    }

    check(!rep::social_capture_type(rep::kTypeGroupFinderGetList), "P20FG3: 1960 removed from capture");
    check(!rep::social_capture_type(rep::kTypeGroupLeave), "P20FG3: 2252 removed from capture");
    check(!rep::social_capture_type(rep::kTypeGroupChooseRole), "P20FG3: 5390 removed from capture");
}

} // namespace

std::vector<Case> phase20f_groups_cases() {
    return {
        {"P20FG1", "Phase 20F-4: Groups & Group Finder wire codecs (5459/5458/3461/3453)", p20fg_codecs},
        {"P20FG2", "Phase 20F-4: Group Finder lobby counts, empty list, create/get/remove, facet check", p20fg_group_finder},
        {"P20FG3", "Phase 20F-4: Solo group invite error, role/leave/pings, capture removal", p20fg_solo_actions},
    };
}

} // namespace soulwarden::backend::tests

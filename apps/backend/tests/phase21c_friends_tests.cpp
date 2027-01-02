// Phase 21C: persisted friends, friend invites, social block list, and LAN online status.

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include <unistd.h>

#include "gamedata/slice_ids.h"
#include "server/hub/wire.h"
#include "server/rep/social_messages.h"
#include "server/rep/states/state_codecs.h"
#include "server/rep/titles_messages.h"
#include "state/store.h"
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

Bytes make_friend_status_body(std::uint64_t target, std::uint64_t entity, std::uint32_t status, const std::string& targetCharId) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.u32(status);
    w.string(targetCharId);
    return w.data();
}

Bytes make_block_body(std::uint64_t target, std::uint64_t entity, const std::string& targetCharId) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.string(targetCharId);
    return w.data();
}

Bytes make_header_only_body(std::uint64_t target, std::uint64_t entity) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    return w.data();
}

Bytes make_remove_all_body(std::uint64_t target, std::uint64_t entity, bool flag) {
    hub::Writer w;
    w.u64(target);
    w.u64(entity);
    w.u8(flag ? 1U : 0U);
    return w.data();
}

std::size_t count_replies(const FakeClient& client, std::uint32_t type, std::size_t from = 0) {
    std::size_t n = 0;
    for (std::size_t i = from; i < client.got.size(); ++i) {
        if (client.got[i].type == type) {
            ++n;
        }
    }
    return n;
}

struct TwoPlayerSocialFixture {
    gamedata::SliceIds slice;
    std::unique_ptr<ServerHost> host;
    std::unique_ptr<FakeClient> clientA;
    std::unique_ptr<FakeClient> clientB;
    const gamedata::SliceIds::Component* socialComp{nullptr};
    Player playerA;
    Player playerB;

    TwoPlayerSocialFixture(const std::string& suffix) {
        const char* fromEnv = std::getenv("SOULWARDEN_GAMEDATA_DIR");
        const char* home = std::getenv("HOME");
        const std::filesystem::path dir = fromEnv != nullptr && *fromEnv != '\0'
                                              ? std::filesystem::path(fromEnv)
                                              : std::filesystem::path(home != nullptr ? home : "") / ".local/share/soulwarden/gamedata";
        const bool loaded = slice.load((dir / "slice-ids.json").string());
        check(loaded, "P21C: slice-ids.json loads");
        socialComp = loaded ? slice.find_named(rep::kSocialComponentName) : nullptr;
        check(socialComp != nullptr, "P21C: player slice has Social component");
        service::RepServerOptions options;
        options.serverVersion = "test-version";
        options.playerSlice = &slice;
        host = std::make_unique<ServerHost>(options);
        playerA = add_player(host->store, "76561198000210001", "SocialA", "p21c-a-" + suffix, "Alice" + suffix,
                             state::WorldPosition{100.0F, 200.0F, 30.0F});
        playerB = add_player(host->store, "76561198000210002", "SocialB", "p21c-b-" + suffix, "Bob" + suffix,
                             state::WorldPosition{105.0F, 200.0F, 30.0F});
        clientA = std::make_unique<FakeClient>(27401);
        clientB = std::make_unique<FakeClient>(27402);
        host->enter(*clientA, playerA.registration());
        host->enter(*clientB, playerB.registration());
        step();
    }

    world::Entity* entityA() { return host->world.find_character(playerA.characterId); }
    world::Entity* entityB() { return host->world.find_character(playerB.characterId); }
    std::uint64_t targetA() { return slice.target(entityA()->id, *socialComp); }
    std::uint64_t targetB() { return slice.target(entityB()->id, *socialComp); }

    void step() {
        if (clientA && clientB) {
            host->steps(3, {clientA.get(), clientB.get()});
        } else if (clientA) {
            host->steps(3, {clientA.get()});
        }
    }

    void sendA(std::uint32_t type, const Bytes& body) {
        host->datagram(clientA->peer, clientA->component_message(type, entityA()->actor.bytes, body));
        step();
    }

    void sendB(std::uint32_t type, const Bytes& body) {
        host->datagram(clientB->peer, clientB->component_message(type, entityB()->actor.bytes, body));
        step();
    }
};

void p21c_schema_and_persistence(const Options&) {
    const auto tmpDb = std::filesystem::temp_directory_path()
                       / ("sw_p21c_" + std::to_string(static_cast<long long>(::getpid())) + ".sqlite");
    std::filesystem::remove(tmpDb);

    {
        state::Store store;
        check(store.open(tmpDb.string()), "P21C1: fresh database opens");
        check(store.schema_version() == 36, "P21C1: schema version is 36");
        check(store.add_friend_invite("char-a", "char-b", 1000), "P21C1: add_friend_invite succeeds");
        check(store.incoming_friend_invites("char-b") == std::vector<std::string>{"char-a"}, "P21C1: incoming invite persisted");
        check(store.outgoing_friend_invites("char-a") == std::vector<std::string>{"char-b"}, "P21C1: outgoing invite persisted");
        check(store.add_friendship("char-a", "char-b", 2000), "P21C1: add_friendship succeeds");
        check(store.incoming_friend_invites("char-b").empty(), "P21C1: accepting clears pending invite");
        check(store.friends("char-a") == std::vector<std::string>{"char-b"}, "P21C1: A has B as friend");
        check(store.friends("char-b") == std::vector<std::string>{"char-a"}, "P21C1: B has A as friend");
        check(store.add_block("char-a", "char-c", 3000), "P21C1: add_block succeeds");
        check(store.is_blocked("char-a", "char-c"), "P21C1: A blocks C");
        check(!store.is_blocked("char-c", "char-a"), "P21C1: block is one-way");
        check(store.are_blocked_either_way("char-c", "char-a"), "P21C1: either-way check detects block");
    }
    {
        state::Store reopened;
        check(reopened.open(tmpDb.string()), "P21C1: reopen succeeds");
        check(reopened.friends("char-a") == std::vector<std::string>{"char-b"}, "P21C1: friendship survives reopen");
        check(reopened.blocked_characters("char-a") == std::vector<std::string>{"char-c"}, "P21C1: block survives reopen");
        check(reopened.add_block("char-a", "char-b", 4000), "P21C1: blocking a friend succeeds");
        check(reopened.friends("char-a").empty() && reopened.friends("char-b").empty(), "P21C1: blocking removes mutual friendship");
        check(reopened.remove_block("char-a", "char-b"), "P21C1: unblock succeeds");
        check(!reopened.is_blocked("char-a", "char-b"), "P21C1: B unblocked");
    }
    std::filesystem::remove(tmpDb);
}

void p21c_wire_and_social_state(const Options&) {
    const hub::Bytes emptySet = rep::write_social_string_set({});
    check(emptySet == hub::Bytes{0x00, 0x01, 0x01, 0x00}, "P21C2: empty string set matches 00 01 01 00");

    const std::vector<std::string> sample{"char-1", "char-2"};
    const hub::Bytes nonEmpty = rep::write_social_string_set(sample);
    hub::Reader reader(nonEmpty);
    check(reader.u8() == 0x00 && reader.u8() == 0x01 && reader.u8() == 0x01, "P21C2: full snapshot header bytes");
    check(reader.size() == 2 && reader.string() == "char-1" && reader.string() == "char-2" && reader.left() == 0 && reader.ok(),
          "P21C2: full snapshot encodes all entries");

    const auto fs = rep::read_friend_status_change(make_friend_status_body(10, 20, rep::kFriendStatusSendInvite, "char-b"));
    check(fs.has_value() && fs->call.target == 10 && fs->call.entity == 20 && fs->statusChange == 0 && fs->targetCharacterId == "char-b",
          "P21C2: 6533 RequestFriendStatusChangeFromClient parses");
    check(!rep::read_friend_status_change(make_friend_status_body(10, 20, 99, "char-b")).has_value(),
          "P21C2: 6533 rejects statusChange > 4");

    const auto blk = rep::read_social_block_request(make_block_body(10, 20, "char-c"));
    check(blk.has_value() && blk->targetCharacterId == "char-c", "P21C2: 2799/2770 block request parses");

    // Verify encode_social_state always produces a valid friend map even with no friends (faction poster crash guard).
    world::Entity emptyEntity;
    struct DummyClock final : world::WorldClock { time_point now() const override { return {}; } std::int64_t wall_offset_ns() const override { return 0; } } testClock;
    const hub::Bytes emptyState = rep::encode_social_state(emptyEntity, rep::View::owner, testClock);
    check(!emptyState.empty(), "P21C2: empty SocialReplicatedState always encodes for owner");
    check(rep::encode_social_state(emptyEntity, rep::View::observer, testClock).empty(), "P21C2: SocialReplicatedState is owner-only");

    world::Entity populated;
    populated.friends = {"friend-1"};
    populated.friendInvites = {"inviter-1"};
    populated.blockedCharacters = {"blocked-1"};
    const hub::Bytes popState = rep::encode_social_state(populated, rep::View::owner, testClock);
    check(popState.size() > emptyState.size(), "P21C2: populated SocialReplicatedState includes friends/invites/blocks");
}

void p21c_lan_friends_and_online_status(const Options&) {
    TwoPlayerSocialFixture fx("lan");
    check(fx.entityA() != nullptr && fx.entityB() != nullptr, "P21C3: both entities live");

    // Alice invites Bob via 6533.
    fx.sendA(rep::kTypeRequestFriendStatusChange,
             make_friend_status_body(fx.targetA(), fx.entityA()->id, rep::kFriendStatusSendInvite, fx.playerB.characterId));
    check(fx.host->store.incoming_friend_invites(fx.playerB.characterId) == std::vector<std::string>{fx.playerA.characterId},
          "P21C3: Bob receives persisted friend invite from Alice");
    check(fx.entityB()->friendInvites == std::vector<std::string>{fx.playerA.characterId}, "P21C3: Bob entity has live invite");

    // Bob accepts via 6533.
    fx.sendB(rep::kTypeRequestFriendStatusChange,
             make_friend_status_body(fx.targetB(), fx.entityB()->id, rep::kFriendStatusAcceptInvite, fx.playerA.characterId));
    check(fx.entityA()->friends == std::vector<std::string>{fx.playerB.characterId}, "P21C3: Alice entity has Bob as friend");
    check(fx.entityB()->friends == std::vector<std::string>{fx.playerA.characterId}, "P21C3: Bob entity has Alice as friend");

    // Online status reports Bob online for Alice.
    const auto statusOnline = fx.host->world.friends_with_status(fx.playerA.characterId);
    check(statusOnline.size() == 1 && statusOnline[0].characterId == fx.playerB.characterId && statusOnline[0].online,
          "P21C3: Bob shows online in Alice's friend status");

    // Bob leaves -> online status reports Bob offline.
    fx.host->world.leave(fx.entityB()->owner);
    fx.clientB.reset();
    fx.step();
    const auto statusOffline = fx.host->world.friends_with_status(fx.playerA.characterId);
    check(statusOffline.size() == 1 && statusOffline[0].characterId == fx.playerB.characterId && !statusOffline[0].online,
          "P21C3: Bob shows offline after disconnect");

    // Alice removes Bob via 6533.
    fx.sendA(rep::kTypeRequestFriendStatusChange,
             make_friend_status_body(fx.targetA(), fx.entityA()->id, rep::kFriendStatusRemoveFriend, fx.playerB.characterId));
    check(fx.entityA()->friends.empty() && fx.host->store.friends(fx.playerB.characterId).empty(),
          "P21C3: friend removal clears both sides");
}

void p21c_blocks_and_bulk_clear(const Options&) {
    TwoPlayerSocialFixture fx("blk");
    check(fx.entityA() != nullptr && fx.entityB() != nullptr, "P21C4: entities live");

    // Seed friendship, then A blocks B via 2799.
    check(fx.host->store.add_friendship(fx.playerA.characterId, fx.playerB.characterId, 100), "P21C4: seeded friendship");
    fx.host->world.refresh_social_state(fx.playerA.characterId);
    fx.host->world.refresh_social_state(fx.playerB.characterId);

    fx.sendA(rep::kTypeSetSocialBlock, make_block_body(fx.targetA(), fx.entityA()->id, fx.playerB.characterId));
    check(fx.entityA()->blockedCharacters == std::vector<std::string>{fx.playerB.characterId}, "P21C4: A blocks B");
    check(fx.entityA()->friends.empty() && fx.entityB()->friends.empty(), "P21C4: block breaks existing friendship");

    // Blocked player trying to invite gets 4132 OnErrorMessage.
    const std::size_t beforeErr = fx.clientB->got.size();
    fx.sendB(rep::kTypeRequestFriendStatusChange,
             make_friend_status_body(fx.targetB(), fx.entityB()->id, rep::kFriendStatusSendInvite, fx.playerA.characterId));
    check(count_replies(*fx.clientB, rep::kTypeSocialOnErrorMessage, beforeErr) == 1,
          "P21C4: blocked friend invite returns 4132 OnErrorMessage");

    // Clear single block (2770), re-block, clear all blocks (3412).
    fx.sendA(rep::kTypeRequestClearSocialBlock, make_block_body(fx.targetA(), fx.entityA()->id, fx.playerB.characterId));
    check(fx.entityA()->blockedCharacters.empty(), "P21C4: 2770 clears single block");

    fx.sendA(rep::kTypeSetSocialBlock, make_block_body(fx.targetA(), fx.entityA()->id, fx.playerB.characterId));
    check(fx.entityA()->blockedCharacters.size() == 1, "P21C4: re-blocked");
    fx.sendA(rep::kTypeClearAllSocialBlocks, make_header_only_body(fx.targetA(), fx.entityA()->id));
    check(fx.entityA()->blockedCharacters.empty(), "P21C4: 3412 clears all blocks");

    // Remove all friends (4158) and remove all invites (4159).
    check(fx.host->store.add_friendship(fx.playerA.characterId, fx.playerB.characterId, 200), "P21C4: re-added friendship");
    fx.host->world.refresh_social_state(fx.playerA.characterId);
    fx.sendA(rep::kTypeRequestRemoveAllFriends, make_remove_all_body(fx.targetA(), fx.entityA()->id, true));
    check(fx.entityA()->friends.empty() && fx.host->store.friends(fx.playerB.characterId).empty(), "P21C4: 4158 removes all friends");

    check(fx.host->store.add_friend_invite(fx.playerB.characterId, fx.playerA.characterId, 300), "P21C4: seeded invite");
    fx.host->world.refresh_social_state(fx.playerA.characterId);
    fx.sendA(rep::kTypeRequestRemoveAllFriendInvites, make_remove_all_body(fx.targetA(), fx.entityA()->id, true));
    check(fx.entityA()->friendInvites.empty() && fx.host->store.incoming_friend_invites(fx.playerA.characterId).empty(),
          "P21C4: 4159 removes all friend invites");
}

} // namespace

std::vector<Case> phase21c_friends_cases() {
    return {
        {"P21C1", "Phase 21C: schema v36 friends, invites, and block list persistence", p21c_schema_and_persistence},
        {"P21C2", "Phase 21C: social wire codecs and non-crashing SocialReplicatedState (4176)", p21c_wire_and_social_state},
        {"P21C3", "Phase 21C: LAN friend invite/accept/remove and online status tracking", p21c_lan_friends_and_online_status},
        {"P21C4", "Phase 21C: social block, 4132 error on blocked invite, and bulk clear messages", p21c_blocks_and_bulk_clear},
    };
}

} // namespace soulwarden::backend::tests

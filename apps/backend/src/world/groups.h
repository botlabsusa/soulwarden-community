#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "world/group_ping.h"
#include "world/ids.h"

namespace soulwarden::backend::world {

class World;

// Phase 21D: real LAN groups for friends (ephemeral session state, max 5 members).
inline constexpr std::size_t kGroupMaxMembers = 5;
// Horizontal distance (meters, same SpaceId) for shared quest kill credit among group members.
inline constexpr float kGroupQuestCreditRange = 60.0F;

using GroupId = std::uint64_t;

struct GroupMember {
    std::string characterId;
    std::string name;
    std::uint8_t role{0};
    bool isLeader{false};
    std::optional<PingData> ping;
    std::optional<TargetPingData> targetPing;
};

struct Group {
    GroupId id{0};
    std::array<std::uint8_t, 16> uuid{};
    EntityId entityId{0};
    std::string leaderCharacterId;
    std::vector<GroupMember> members;
    std::optional<LeaderPingData> leaderPing;
    std::string leaderPingCharacterId;
};

struct PendingGroupInvite {
    std::array<std::uint8_t, 16> inviteUuid{};
    GroupId groupId{0}; // 0 when inviter is not yet in a group (group forms on accept)
    std::string inviterCharacterId;
    std::string inviterName;
    std::string inviteeCharacterId;
};

enum class GroupError {
    none = 0,
    notOnline,
    selfTarget,
    blocked,
    notInGroup,
    notLeader,
    alreadyInGroup,
    groupFull,
    inviteNotFound,
    targetNotInGroup,
};

struct GroupInviteResult {
    GroupError error{GroupError::none};
    std::array<std::uint8_t, 16> inviteUuid{};
    std::string inviteeCharacterId;
};

class GroupManager {
public:
    explicit GroupManager(World& world);

    [[nodiscard]] GroupInviteResult invite(const std::string& inviterCharacterId, std::string_view targetIdOrName);
    [[nodiscard]] GroupError reply_invite(const std::string& inviteeCharacterId,
                                          std::optional<std::array<std::uint8_t, 16>> inviteUuid,
                                          bool accept);
    std::size_t withdraw_invites(const std::string& inviterCharacterId);
    [[nodiscard]] GroupError leave(const std::string& characterId);
    [[nodiscard]] GroupError kick(const std::string& leaderCharacterId, std::string_view targetIdOrName);
    [[nodiscard]] GroupError promote_leader(const std::string& leaderCharacterId, std::string_view targetIdOrName);
    void set_role(const std::string& characterId, std::uint8_t role);
    // Phase 21T-B: pings update the existing group entity; solo players have none and their requests are ignored.
    void ping(const std::string& characterId, PingData ping);
    void cancel_ping(const std::string& characterId);
    void target_ping(const std::string& characterId, std::uint64_t target);
    void cancel_target_ping(const std::string& characterId);
    void on_disconnect(const std::string& characterId);

    [[nodiscard]] GroupId group_id_of(const std::string& characterId) const;
    [[nodiscard]] std::optional<Group> group_by_id(GroupId id) const;
    [[nodiscard]] std::optional<Group> group_of_character(const std::string& characterId) const;
    [[nodiscard]] EntityId group_entity_id(GroupId id) const;
    [[nodiscard]] std::vector<PendingGroupInvite> pending_invites_for(const std::string& inviteeCharacterId) const;
    [[nodiscard]] std::vector<PendingGroupInvite> outbound_invites_of(const std::string& inviterCharacterId) const;
    [[nodiscard]] std::vector<std::string> member_character_ids(GroupId id) const;

private:
    Group* ping_group(const std::string& characterId, std::size_t& index);
    void sync_entity_group(const std::string& characterId, GroupId groupId);
    void sync_player_invites(const std::string& characterId);
    void sync_group_state(GroupId id);
    void disband_group(GroupId id);
    std::array<std::uint8_t, 16> make_uuid(std::uint64_t seed);

    World& m_world;
    GroupId m_nextGroupId{1};
    std::uint64_t m_nextInviteSeq{1};
    std::map<GroupId, Group> m_groups;
    std::map<std::string, GroupId> m_memberToGroup;
    std::vector<PendingGroupInvite> m_pendingInvites;
};

} // namespace soulwarden::backend::world

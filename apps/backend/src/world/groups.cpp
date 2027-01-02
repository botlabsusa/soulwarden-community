#include "world/groups.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

#include "core/logging/log.h"
#include "world/world.h"

namespace soulwarden::backend::world {
namespace {

/** Asset id of slices/groups/groupgde.dynamicslice (subId 2) in client 22469132 assetcatalog.catalog. */
constexpr std::array<std::uint8_t, 16> kGroupGdeSliceAsset{0xB4, 0x42, 0x44, 0x2B, 0x49, 0xEE, 0x52, 0x4E,
                                                            0x8C, 0x5F, 0xCC, 0xE5, 0x55, 0x0E, 0xDD, 0xAD};
constexpr std::uint32_t kGroupGdeSliceSubId = 2;

bool equals_ignore_case(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

std::string uuid_to_dashed_string(const std::array<std::uint8_t, 16>& u) {
    char buf[40];
    std::snprintf(buf, sizeof(buf),
                  "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
                  u[0], u[1], u[2], u[3], u[4], u[5], u[6], u[7],
                  u[8], u[9], u[10], u[11], u[12], u[13], u[14], u[15]);
    return std::string(buf);
}

int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

std::array<std::uint8_t, 16> parse_character_uuid(std::string_view text) {
    std::array<std::uint8_t, 16> out{};
    std::size_t nibbles = 0;
    int high = -1;
    for (const char c : text) {
        if (c == '-' || c == '{' || c == '}') {
            continue;
        }
        const int v = hex_nibble(c);
        if (v < 0) {
            nibbles = 0;
            break;
        }
        if (nibbles >= 32) {
            nibbles = 0;
            break;
        }
        if ((nibbles & 1U) == 0U) {
            high = v;
        } else {
            out[nibbles / 2] = static_cast<std::uint8_t>((high << 4) | v);
        }
        ++nibbles;
    }
    if (nibbles == 32) {
        return out;
    }
    // Deterministic 16-byte fallback for non-UUID test character IDs.
    std::uint64_t h1 = 0xCBF29CE484222325ULL;
    std::uint64_t h2 = 0x84222325CBF29CE4ULL;
    for (const unsigned char c : text) {
        h1 ^= c;
        h1 *= 0x100000001B3ULL;
        h2 ^= static_cast<std::uint64_t>(c) + 0x9E3779B97F4A7C15ULL;
        h2 *= 0x100000001B3ULL;
    }
    for (int i = 0; i < 8; ++i) {
        out[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>((h1 >> (56 - i * 8)) & 0xFFU);
        out[static_cast<std::size_t>(8 + i)] = static_cast<std::uint8_t>((h2 >> (56 - i * 8)) & 0xFFU);
    }
    out[6] = static_cast<std::uint8_t>((out[6] & 0x0FU) | 0x40U);
    out[8] = static_cast<std::uint8_t>((out[8] & 0x3FU) | 0x80U);
    return out;
}

std::uint8_t percent_u8(float cur, float maxVal) {
    if (maxVal <= 0.0F) {
        return 100U;
    }
    const float clamped = std::clamp(cur / maxVal, 0.0F, 1.0F);
    return static_cast<std::uint8_t>(std::lround(clamped * 100.0F));
}

} // namespace

GroupManager::GroupManager(World& world) : m_world(world) {}

std::array<std::uint8_t, 16> GroupManager::make_uuid(std::uint64_t seed) {
    std::array<std::uint8_t, 16> u{};
    const std::uint64_t hi = 0x534F554C57415244ULL ^ (seed * 0x9E3779B97F4A7C15ULL);
    const std::uint64_t lo = 0x21D0000000000000ULL | (seed & 0x000FFFFFFFFFFFFFULL);
    for (int i = 0; i < 8; ++i) {
        u[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>((hi >> (56 - i * 8)) & 0xFFU);
        u[static_cast<std::size_t>(8 + i)] = static_cast<std::uint8_t>((lo >> (56 - i * 8)) & 0xFFU);
    }
    u[6] = static_cast<std::uint8_t>((u[6] & 0x0FU) | 0x40U);
    u[8] = static_cast<std::uint8_t>((u[8] & 0x3FU) | 0x80U);
    return u;
}

void GroupManager::sync_player_invites(const std::string& characterId) {
    Entity* entity = m_world.find_online_character_by_id_or_name(characterId);
    if (entity == nullptr) {
        return;
    }
    entity->inboundGroupInvites.clear();
    entity->outboundGroupInvites.clear();
    for (const PendingGroupInvite& inv : m_pendingInvites) {
        std::array<std::uint8_t, 16> grpUuid{};
        if (inv.groupId != 0) {
            if (const auto it = m_groups.find(inv.groupId); it != m_groups.end()) {
                grpUuid = it->second.uuid;
            }
        }
        if (inv.inviteeCharacterId == characterId) {
            entity->inboundGroupInvites.push_back(GroupInviteView{
                .inviteUuid = inv.inviteUuid,
                .otherCharacterUuid = parse_character_uuid(inv.inviterCharacterId),
                .groupUuid = grpUuid,
            });
        }
        if (inv.inviterCharacterId == characterId) {
            entity->outboundGroupInvites.push_back(GroupInviteView{
                .inviteUuid = inv.inviteUuid,
                .otherCharacterUuid = parse_character_uuid(inv.inviteeCharacterId),
                .groupUuid = grpUuid,
            });
        }
    }
    m_world.touch(entity->id, ComponentKey::groups);
}

void GroupManager::sync_entity_group(const std::string& characterId, GroupId groupId) {
    Entity* entity = m_world.find_online_character_by_id_or_name(characterId);
    if (entity == nullptr) {
        return;
    }
    entity->groupId = groupId;
    if (groupId != 0) {
        const auto it = m_groups.find(groupId);
        entity->groupUuidText = it != m_groups.end() ? uuid_to_dashed_string(it->second.uuid) : std::string{};
    } else {
        entity->groupUuidText.clear();
    }
    sync_player_invites(characterId);
}

void GroupManager::sync_group_state(GroupId id) {
    const auto it = m_groups.find(id);
    if (it == m_groups.end()) {
        return;
    }
    Group& group = it->second;
    if (group.entityId == 0) {
        ObjectBody body;
        body.asset = kGroupGdeSliceAsset;
        body.subId = kGroupGdeSliceSubId;
        body.spawned = true;
        body.groupEntity = true;
        body.groupEntityId = group.id;
        Entity& obj = m_world.spawn_object(body, state::WorldPosition{0.0F, 0.0F, 0.0F});
        obj.name = "group";
        group.entityId = obj.id;
    }
    Entity* obj = m_world.find(group.entityId);
    if (obj == nullptr) {
        return;
    }
    obj->object.groupDataIdText = uuid_to_dashed_string(group.uuid);
    obj->object.groupMembers.clear();
    obj->object.groupMembers.reserve(group.members.size());
    for (const GroupMember& m : group.members) {
        GroupDataMemberSnapshot snap;
        snap.characterUuid = parse_character_uuid(m.characterId);
        snap.name = m.name;
        snap.role = m.role;
        snap.isLeader = m.isLeader;
        snap.ping = m.ping;
        snap.targetPing = m.targetPing;
        if (const Entity* pe = m_world.find_online_character_by_id_or_name(m.characterId); pe != nullptr) {
            snap.online = true;
            snap.healthPct = percent_u8(pe->vitals.health, pe->vitals.healthMax);
            snap.manaPct = percent_u8(pe->vitals.mana, pe->vitals.manaMax);
            snap.faction = pe->faction.faction;
            snap.level = static_cast<std::uint8_t>(std::min<std::uint32_t>(pe->progression.level, 255U));
        } else {
            snap.online = false;
            snap.healthPct = 0U;
            snap.manaPct = 0U;
        }
        obj->object.groupMembers.push_back(std::move(snap));
    }
    if (group.leaderPing) {
        group.leaderPing->memberIndex = 0xFF;
        for (std::size_t i = 0; i < group.members.size(); ++i) {
            if (group.members[i].characterId == group.leaderPingCharacterId) {
                group.leaderPing->memberIndex = static_cast<std::uint8_t>(i);
            }
        }
        if (group.leaderPing->memberIndex == 0xFF || group.leaderPingCharacterId != group.leaderCharacterId) {
            group.leaderPing->ping = PingData{};
        }
    }
    obj->object.groupLeaderPing = group.leaderPing;
    m_world.touch(obj->id, ComponentKey::groupData);
}

Group* GroupManager::ping_group(const std::string& characterId, std::size_t& index) {
    const auto member = m_memberToGroup.find(characterId);
    if (member == m_memberToGroup.end()) {
        return nullptr;
    }
    const auto it = m_groups.find(member->second);
    if (it == m_groups.end() || it->second.entityId == 0 || m_world.find(it->second.entityId) == nullptr) {
        return nullptr;
    }
    auto& members = it->second.members;
    for (std::size_t i = 0; i < members.size() && i < kGroupMaxMembers; ++i) {
        if (members[i].characterId == characterId) {
            index = i;
            return &it->second;
        }
    }
    return nullptr;
}

void GroupManager::ping(const std::string& characterId, PingData ping) {
    std::size_t i = 0;
    Group* group = ping_group(characterId, i);
    if (group == nullptr || ping.type > kPingTypeMax) return;
    GroupMember& m = group->members[i];
    if (ping.type == kPingTypeContextual) ping.type = kPingTypeMove;
    ping.count = next_ping_count(m.ping ? m.ping->count : std::uint8_t{0});
    m.ping = ping;
    if (group->leaderCharacterId == characterId) {
        PingData leader = ping;
        leader.count = next_ping_count(group->leaderPing ? group->leaderPing->ping.count : std::uint8_t{0});
        group->leaderPing = LeaderPingData{leader, static_cast<std::uint8_t>(i)};
        group->leaderPingCharacterId = characterId;
    }
    sync_group_state(group->id);
}

void GroupManager::cancel_ping(const std::string& characterId) {
    std::size_t i = 0;
    Group* group = ping_group(characterId, i);
    if (group == nullptr) return;
    GroupMember& m = group->members[i];
    bool changed = false;
    if (m.ping && m.ping->count != 0U) {
        m.ping = PingData{};
        changed = true;
    }
    if (group->leaderCharacterId == characterId && group->leaderPing && group->leaderPing->ping.count != 0U) {
        group->leaderPing->ping = PingData{};
        changed = true;
    }
    if (changed) sync_group_state(group->id);
}

void GroupManager::target_ping(const std::string& characterId, std::uint64_t target) {
    std::size_t i = 0;
    Group* group = ping_group(characterId, i);
    if (group == nullptr) return;
    GroupMember& m = group->members[i];
    const std::uint8_t count = next_ping_count(m.targetPing ? m.targetPing->count : std::uint8_t{0});
    m.targetPing = TargetPingData{target, count};
    sync_group_state(group->id);
}

void GroupManager::cancel_target_ping(const std::string& characterId) {
    std::size_t i = 0;
    Group* group = ping_group(characterId, i);
    if (group == nullptr) return;
    GroupMember& m = group->members[i];
    if (m.targetPing && m.targetPing->count != 0U) {
        m.targetPing = TargetPingData{};
        sync_group_state(group->id);
    }
}

void GroupManager::disband_group(GroupId id) {
    const auto it = m_groups.find(id);
    if (it == m_groups.end()) {
        return;
    }
    const EntityId groupEntityId = it->second.entityId;
    const std::vector<GroupMember> members = it->second.members;
    std::vector<std::string> affectedInvitees;
    for (const PendingGroupInvite& inv : m_pendingInvites) {
        if (inv.groupId == id) {
            affectedInvitees.push_back(inv.inviteeCharacterId);
        }
    }
    m_pendingInvites.erase(
        std::remove_if(m_pendingInvites.begin(), m_pendingInvites.end(),
                       [id](const PendingGroupInvite& inv) { return inv.groupId == id; }),
        m_pendingInvites.end());
    for (const GroupMember& m : members) {
        m_memberToGroup.erase(m.characterId);
    }
    m_groups.erase(it);
    if (groupEntityId != 0) {
        m_world.remove_object(groupEntityId);
    }
    for (const GroupMember& m : members) {
        sync_entity_group(m.characterId, 0);
    }
    for (const std::string& cid : affectedInvitees) {
        sync_player_invites(cid);
    }
    log::write("groups: disbanded group %llu", static_cast<unsigned long long>(id));
}

GroupInviteResult GroupManager::invite(const std::string& inviterCharacterId, std::string_view targetIdOrName) {
    GroupInviteResult result;
    Entity* inviter = m_world.find_online_character_by_id_or_name(inviterCharacterId);
    if (inviter == nullptr) {
        result.error = GroupError::notOnline;
        return result;
    }
    Entity* target = m_world.find_online_character_by_id_or_name(targetIdOrName);
    if (target == nullptr) {
        result.error = GroupError::notOnline;
        return result;
    }
    if (target->characterId == inviter->characterId) {
        result.error = GroupError::selfTarget;
        return result;
    }
    if (m_world.store().is_blocked(target->characterId, inviterCharacterId) || m_world.store().is_blocked(inviterCharacterId, target->characterId)) {
        result.error = GroupError::blocked;
        return result;
    }
    if (group_id_of(target->characterId) != 0) {
        result.error = GroupError::alreadyInGroup;
        return result;
    }

    const GroupId inviterGroupId = group_id_of(inviter->characterId);
    if (inviterGroupId != 0) {
        const auto git = m_groups.find(inviterGroupId);
        if (git == m_groups.end()) {
            result.error = GroupError::notInGroup;
            return result;
        }
        if (git->second.leaderCharacterId != inviter->characterId) {
            result.error = GroupError::notLeader;
            return result;
        }
        if (git->second.members.size() >= kGroupMaxMembers) {
            result.error = GroupError::groupFull;
            return result;
        }
    }

    m_pendingInvites.erase(
        std::remove_if(m_pendingInvites.begin(), m_pendingInvites.end(),
                       [&](const PendingGroupInvite& inv) {
                           return inv.inviterCharacterId == inviter->characterId && inv.inviteeCharacterId == target->characterId;
                       }),
        m_pendingInvites.end());

    PendingGroupInvite pending;
    pending.inviteUuid = make_uuid(++m_nextInviteSeq);
    pending.groupId = inviterGroupId;
    pending.inviterCharacterId = inviter->characterId;
    pending.inviterName = inviter->name;
    pending.inviteeCharacterId = target->characterId;
    m_pendingInvites.push_back(pending);

    sync_player_invites(inviter->characterId);
    sync_player_invites(target->characterId);

    result.error = GroupError::none;
    result.inviteUuid = pending.inviteUuid;
    result.inviteeCharacterId = target->characterId;
    log::write("groups: %s invited %s (group %llu)", inviter->name.c_str(), target->name.c_str(),
               static_cast<unsigned long long>(inviterGroupId));
    return result;
}

GroupError GroupManager::reply_invite(const std::string& inviteeCharacterId,
                                      std::optional<std::array<std::uint8_t, 16>> inviteUuid,
                                      bool accept) {
    auto it = m_pendingInvites.end();
    for (auto cur = m_pendingInvites.begin(); cur != m_pendingInvites.end(); ++cur) {
        if (cur->inviteeCharacterId != inviteeCharacterId) {
            continue;
        }
        if (!inviteUuid.has_value() || cur->inviteUuid == *inviteUuid) {
            it = cur;
            break;
        }
    }
    if (it == m_pendingInvites.end()) {
        return GroupError::inviteNotFound;
    }

    const PendingGroupInvite inv = *it;
    m_pendingInvites.erase(it);

    if (!accept) {
        sync_player_invites(inv.inviterCharacterId);
        sync_player_invites(inv.inviteeCharacterId);
        log::write("groups: %s declined invite from %s", inviteeCharacterId.c_str(), inv.inviterName.c_str());
        return GroupError::none;
    }

    Entity* invitee = m_world.find_online_character_by_id_or_name(inviteeCharacterId);
    Entity* inviter = m_world.find_online_character_by_id_or_name(inv.inviterCharacterId);
    if (invitee == nullptr || inviter == nullptr) {
        sync_player_invites(inv.inviterCharacterId);
        sync_player_invites(inv.inviteeCharacterId);
        return GroupError::notOnline;
    }
    if (m_world.store().is_blocked(inviteeCharacterId, inv.inviterCharacterId) || m_world.store().is_blocked(inv.inviterCharacterId, inviteeCharacterId)) {
        sync_player_invites(inv.inviterCharacterId);
        sync_player_invites(inv.inviteeCharacterId);
        return GroupError::blocked;
    }
    if (group_id_of(invitee->characterId) != 0) {
        sync_player_invites(inv.inviterCharacterId);
        sync_player_invites(inv.inviteeCharacterId);
        return GroupError::alreadyInGroup;
    }

    GroupId gid = group_id_of(inviter->characterId);
    if (gid == 0) {
        gid = m_nextGroupId++;
        Group g;
        g.id = gid;
        g.uuid = make_uuid(0x10000000ULL + gid);
        g.leaderCharacterId = inviter->characterId;
        g.members.push_back(GroupMember{inviter->characterId, inviter->name, 0, true, std::nullopt, std::nullopt});
        m_groups.emplace(gid, std::move(g));
        m_memberToGroup[inviter->characterId] = gid;
        sync_entity_group(inviter->characterId, gid);
    }

    auto git = m_groups.find(gid);
    if (git == m_groups.end()) {
        return GroupError::notInGroup;
    }
    if (git->second.members.size() >= kGroupMaxMembers) {
        sync_player_invites(inv.inviterCharacterId);
        sync_player_invites(inv.inviteeCharacterId);
        return GroupError::groupFull;
    }

    git->second.members.push_back(GroupMember{invitee->characterId, invitee->name, 0, false, std::nullopt, std::nullopt});
    m_memberToGroup[invitee->characterId] = gid;

    // Clear any other pending invites targeting this invitee and refresh those inviters.
    std::vector<std::string> otherInviters;
    for (const PendingGroupInvite& other : m_pendingInvites) {
        if (other.inviteeCharacterId == invitee->characterId) {
            otherInviters.push_back(other.inviterCharacterId);
        }
    }
    m_pendingInvites.erase(
        std::remove_if(m_pendingInvites.begin(), m_pendingInvites.end(),
                       [&](const PendingGroupInvite& other) { return other.inviteeCharacterId == invitee->characterId; }),
        m_pendingInvites.end());

    sync_entity_group(inviter->characterId, gid);
    sync_entity_group(invitee->characterId, gid);
    for (const std::string& cid : otherInviters) {
        sync_player_invites(cid);
    }
    sync_group_state(gid);

    log::write("groups: %s joined group %llu (%zu/%zu members)", invitee->name.c_str(),
               static_cast<unsigned long long>(gid), git->second.members.size(), kGroupMaxMembers);
    return GroupError::none;
}

std::size_t GroupManager::withdraw_invites(const std::string& inviterCharacterId) {
    std::vector<std::string> invitees;
    for (const PendingGroupInvite& inv : m_pendingInvites) {
        if (inv.inviterCharacterId == inviterCharacterId) {
            invitees.push_back(inv.inviteeCharacterId);
        }
    }
    const std::size_t before = m_pendingInvites.size();
    m_pendingInvites.erase(
        std::remove_if(m_pendingInvites.begin(), m_pendingInvites.end(),
                       [&](const PendingGroupInvite& inv) { return inv.inviterCharacterId == inviterCharacterId; }),
        m_pendingInvites.end());
    const std::size_t removed = before - m_pendingInvites.size();
    if (removed > 0) {
        sync_player_invites(inviterCharacterId);
        for (const std::string& cid : invitees) {
            sync_player_invites(cid);
        }
    }
    return removed;
}

GroupError GroupManager::leave(const std::string& characterId) {
    const GroupId gid = group_id_of(characterId);
    if (gid == 0) {
        return GroupError::notInGroup;
    }
    auto git = m_groups.find(gid);
    if (git == m_groups.end()) {
        m_memberToGroup.erase(characterId);
        sync_entity_group(characterId, 0);
        return GroupError::notInGroup;
    }

    auto& members = git->second.members;
    const bool wasLeader = (git->second.leaderCharacterId == characterId);
    members.erase(std::remove_if(members.begin(), members.end(),
                                 [&](const GroupMember& m) { return m.characterId == characterId; }),
                  members.end());
    m_memberToGroup.erase(characterId);
    sync_entity_group(characterId, 0);

    if (members.size() <= 1) {
        disband_group(gid);
        return GroupError::none;
    }
    if (wasLeader) {
        members.front().isLeader = true;
        git->second.leaderCharacterId = members.front().characterId;
        log::write("groups: promoted %s to leader of group %llu", members.front().name.c_str(),
                   static_cast<unsigned long long>(gid));
    }
    sync_group_state(gid);
    return GroupError::none;
}

GroupError GroupManager::kick(const std::string& leaderCharacterId, std::string_view targetIdOrName) {
    const GroupId gid = group_id_of(leaderCharacterId);
    if (gid == 0) {
        return GroupError::notInGroup;
    }
    auto git = m_groups.find(gid);
    if (git == m_groups.end()) {
        return GroupError::notInGroup;
    }
    if (git->second.leaderCharacterId != leaderCharacterId) {
        return GroupError::notLeader;
    }

    auto& members = git->second.members;
    auto targetIt = std::find_if(members.begin(), members.end(), [&](const GroupMember& m) {
        return m.characterId == targetIdOrName || equals_ignore_case(m.name, targetIdOrName);
    });
    if (targetIt == members.end()) {
        return GroupError::targetNotInGroup;
    }
    if (targetIt->characterId == leaderCharacterId) {
        return GroupError::selfTarget;
    }

    const std::string kickedId = targetIt->characterId;
    const std::string kickedName = targetIt->name;
    members.erase(targetIt);
    m_memberToGroup.erase(kickedId);
    sync_entity_group(kickedId, 0);

    log::write("groups: %s kicked %s from group %llu", leaderCharacterId.c_str(), kickedName.c_str(),
               static_cast<unsigned long long>(gid));
    if (members.size() <= 1) {
        disband_group(gid);
    } else {
        sync_group_state(gid);
    }
    return GroupError::none;
}

GroupError GroupManager::promote_leader(const std::string& leaderCharacterId, std::string_view targetIdOrName) {
    const GroupId gid = group_id_of(leaderCharacterId);
    if (gid == 0) {
        return GroupError::notInGroup;
    }
    auto git = m_groups.find(gid);
    if (git == m_groups.end()) {
        return GroupError::notInGroup;
    }
    if (git->second.leaderCharacterId != leaderCharacterId) {
        return GroupError::notLeader;
    }

    auto& members = git->second.members;
    auto targetIt = std::find_if(members.begin(), members.end(), [&](const GroupMember& m) {
        return m.characterId == targetIdOrName || equals_ignore_case(m.name, targetIdOrName);
    });
    if (targetIt == members.end()) {
        return GroupError::targetNotInGroup;
    }
    if (targetIt->characterId == leaderCharacterId) {
        return GroupError::none;
    }

    for (GroupMember& m : members) {
        m.isLeader = (m.characterId == targetIt->characterId);
    }
    git->second.leaderCharacterId = targetIt->characterId;
    sync_group_state(gid);
    log::write("groups: promoted %s to leader of group %llu", targetIt->name.c_str(),
               static_cast<unsigned long long>(gid));
    return GroupError::none;
}

void GroupManager::set_role(const std::string& characterId, std::uint8_t role) {
    const GroupId gid = group_id_of(characterId);
    if (gid == 0) {
        return;
    }
    auto git = m_groups.find(gid);
    if (git == m_groups.end()) {
        return;
    }
    for (GroupMember& m : git->second.members) {
        if (m.characterId == characterId) {
            m.role = role;
            sync_group_state(gid);
            return;
        }
    }
}

void GroupManager::on_disconnect(const std::string& characterId) {
    std::vector<std::string> affected;
    for (const PendingGroupInvite& inv : m_pendingInvites) {
        if (inv.inviterCharacterId == characterId) {
            affected.push_back(inv.inviteeCharacterId);
        } else if (inv.inviteeCharacterId == characterId) {
            affected.push_back(inv.inviterCharacterId);
        }
    }
    m_pendingInvites.erase(
        std::remove_if(m_pendingInvites.begin(), m_pendingInvites.end(),
                       [&](const PendingGroupInvite& inv) {
                           return inv.inviterCharacterId == characterId || inv.inviteeCharacterId == characterId;
                       }),
        m_pendingInvites.end());
    for (const std::string& cid : affected) {
        sync_player_invites(cid);
    }
    (void)leave(characterId);
}

GroupId GroupManager::group_id_of(const std::string& characterId) const {
    const auto it = m_memberToGroup.find(characterId);
    return it == m_memberToGroup.end() ? 0 : it->second;
}

EntityId GroupManager::group_entity_id(GroupId id) const {
    const auto it = m_groups.find(id);
    return it == m_groups.end() ? 0 : it->second.entityId;
}

std::optional<Group> GroupManager::group_by_id(GroupId id) const {
    const auto it = m_groups.find(id);
    if (it == m_groups.end()) {
        return std::nullopt;
    }
    return it->second;
}

std::optional<Group> GroupManager::group_of_character(const std::string& characterId) const {
    return group_by_id(group_id_of(characterId));
}

std::vector<PendingGroupInvite> GroupManager::pending_invites_for(const std::string& inviteeCharacterId) const {
    std::vector<PendingGroupInvite> out;
    for (const PendingGroupInvite& inv : m_pendingInvites) {
        if (inv.inviteeCharacterId == inviteeCharacterId) {
            out.push_back(inv);
        }
    }
    return out;
}

std::vector<PendingGroupInvite> GroupManager::outbound_invites_of(const std::string& inviterCharacterId) const {
    std::vector<PendingGroupInvite> out;
    for (const PendingGroupInvite& inv : m_pendingInvites) {
        if (inv.inviterCharacterId == inviterCharacterId) {
            out.push_back(inv);
        }
    }
    return out;
}

std::vector<std::string> GroupManager::member_character_ids(GroupId id) const {
    std::vector<std::string> out;
    const auto it = m_groups.find(id);
    if (it == m_groups.end()) {
        return out;
    }
    out.reserve(it->second.members.size());
    for (const GroupMember& m : it->second.members) {
        out.push_back(m.characterId);
    }
    return out;
}

} // namespace soulwarden::backend::world

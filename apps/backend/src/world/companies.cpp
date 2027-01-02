#include "world/companies.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>

#include <nlohmann/json.hpp>

#include "core/logging/log.h"
#include "state/store.h"
#include "world/entity.h"
#include "world/world.h"

namespace soulwarden::backend::world {
namespace {

constexpr const char* kCompaniesMetadataKey = "companies.v1";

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

std::string trim_copy(std::string_view s) {
    std::size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) {
        ++start;
    }
    std::size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) {
        --end;
    }
    return std::string(s.substr(start, end - start));
}

bool valid_company_name(std::string_view name) {
    if (name.size() < kCompanyNameMinLen || name.size() > kCompanyNameMaxLen) {
        return false;
    }
    for (const unsigned char c : name) {
        if (c < 0x20 || c == 0x7F) {
            return false;
        }
    }
    return true;
}

int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

std::array<std::uint8_t, 16> make_company_uuid(std::uint64_t id, std::uint64_t salt) {
    std::array<std::uint8_t, 16> u{};
    const std::uint64_t hi = (0x5011C0A100000000ULL ^ (salt * 0x9E3779B97F4A7C15ULL));
    const std::uint64_t lo = (0x8000000000000000ULL | (id & 0x3FFFFFFFFFFFFFFFULL));
    for (int i = 0; i < 8; ++i) {
        u[i] = static_cast<std::uint8_t>((hi >> (56 - i * 8)) & 0xFFU);
        u[8 + i] = static_cast<std::uint8_t>((lo >> (56 - i * 8)) & 0xFFU);
    }
    u[6] = static_cast<std::uint8_t>((u[6] & 0x0FU) | 0x40U); // UUID v4 marker
    u[8] = static_cast<std::uint8_t>((u[8] & 0x3FU) | 0x80U); // RFC 4122 variant
    return u;
}

nlohmann::json crest_to_json(const CompanyCrest& c) {
    return nlohmann::json{
        {"fgImage", c.fgImage},
        {"fgColor", {c.fgColor[0], c.fgColor[1], c.fgColor[2], c.fgColor[3]}},
        {"bgImage", c.bgImage},
        {"bgColor", {c.bgColor[0], c.bgColor[1], c.bgColor[2], c.bgColor[3]}},
    };
}

CompanyCrest crest_from_json(const nlohmann::json& j) {
    CompanyCrest c;
    if (!j.is_object()) {
        return c;
    }
    c.fgImage = j.value("fgImage", std::uint16_t{0});
    c.bgImage = j.value("bgImage", std::uint16_t{0});
    if (j.contains("fgColor") && j["fgColor"].is_array() && j["fgColor"].size() == 4) {
        for (std::size_t i = 0; i < 4; ++i) {
            c.fgColor[i] = j["fgColor"][i].get<float>();
        }
    }
    if (j.contains("bgColor") && j["bgColor"].is_array() && j["bgColor"].size() == 4) {
        for (std::size_t i = 0; i < 4; ++i) {
            c.bgColor[i] = j["bgColor"][i].get<float>();
        }
    }
    return c;
}

} // namespace

CompanyManager::CompanyManager(World& world) : m_world(world) {}

std::array<std::uint8_t, 16> CompanyManager::parse_or_hash_uuid(std::string_view text) {
    std::array<std::uint8_t, 16> out{};
    std::size_t nibbles = 0;
    int high = -1;
    for (const char c : text) {
        if (c == '-' || c == '{' || c == '}') {
            continue;
        }
        const int v = hex_nibble(c);
        if (v < 0 || nibbles >= 32) {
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
    std::uint64_t h1 = 0xCBF29CE484222325ULL;
    std::uint64_t h2 = 0x100000001B3ULL;
    for (const unsigned char c : text) {
        h1 = (h1 ^ c) * 0x100000001B3ULL;
        h2 = (h2 ^ static_cast<std::uint64_t>(c + 17U)) * 0x9E3779B97F4A7C15ULL;
    }
    for (int i = 0; i < 8; ++i) {
        out[i] = static_cast<std::uint8_t>((h1 >> (56 - i * 8)) & 0xFFU);
        out[8 + i] = static_cast<std::uint8_t>((h2 >> (56 - i * 8)) & 0xFFU);
    }
    return out;
}

std::string CompanyManager::uuid_to_string(const std::array<std::uint8_t, 16>& u) {
    char buf[40];
    std::snprintf(buf, sizeof(buf),
                  "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
                  u[0], u[1], u[2], u[3], u[4], u[5], u[6], u[7],
                  u[8], u[9], u[10], u[11], u[12], u[13], u[14], u[15]);
    return std::string(buf);
}

std::uint64_t CompanyManager::now_ms() const {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count());
}

void CompanyManager::load() {
    m_loaded = true;
    m_companies.clear();
    m_invites.clear();
    m_nextId = 1;
    const auto raw = m_world.store().get_metadata(kCompaniesMetadataKey);
    if (!raw.has_value() || raw->empty()) {
        return;
    }
    try {
        const nlohmann::json root = nlohmann::json::parse(*raw);
        if (!root.is_object()) {
            return;
        }
        m_nextId = root.value("nextId", std::uint64_t{1});
        if (root.contains("companies") && root["companies"].is_array()) {
            for (const auto& j : root["companies"]) {
                if (!j.is_object()) continue;
                Company co;
                co.id = j.value("id", std::uint64_t{0});
                co.uuidText = j.value("uuid", std::string{});
                co.uuid = parse_or_hash_uuid(co.uuidText);
                co.name = j.value("name", std::string{});
                co.crest = crest_from_json(j.value("crest", nlohmann::json::object()));
                co.faction = j.value("faction", std::uint8_t{0});
                co.motd = j.value("motd", std::string{});
                co.motdAuthorCharacterId = j.value("motdAuthor", std::string{});
                co.motdTimeMs = j.value("motdTimeMs", std::uint64_t{0});
                co.createdMs = j.value("createdMs", std::uint64_t{0});
                if (j.contains("members") && j["members"].is_array()) {
                    for (const auto& mj : j["members"]) {
                        if (!mj.is_object()) continue;
                        CompanyMember m;
                        m.characterId = mj.value("characterId", std::string{});
                        m.name = mj.value("name", std::string{});
                        m.rank = mj.value("rank", kCompanyRankSettler);
                        m.lastOnlineMs = mj.value("lastOnlineMs", std::uint64_t{0});
                        if (!m.characterId.empty()) {
                            co.members.push_back(std::move(m));
                        }
                    }
                }
                if (!co.name.empty() && !co.members.empty()) {
                    if (co.id >= m_nextId) {
                        m_nextId = co.id + 1;
                    }
                    m_companies.push_back(std::move(co));
                }
            }
        }
        if (root.contains("invites") && root["invites"].is_array()) {
            for (const auto& ij : root["invites"]) {
                if (!ij.is_object()) continue;
                CompanyInvite inv;
                inv.guildUuidText = ij.value("guildUuid", std::string{});
                inv.guildUuid = parse_or_hash_uuid(inv.guildUuidText);
                inv.guildName = ij.value("guildName", std::string{});
                inv.crest = crest_from_json(ij.value("crest", nlohmann::json::object()));
                inv.inviterCharacterId = ij.value("inviterId", std::string{});
                inv.inviterName = ij.value("inviterName", std::string{});
                inv.inviteeCharacterId = ij.value("inviteeId", std::string{});
                inv.faction = ij.value("faction", std::uint32_t{0});
                inv.createdMs = ij.value("createdMs", std::uint64_t{0});
                if (!inv.inviteeCharacterId.empty() && find_by_uuid(inv.guildUuid) != nullptr) {
                    m_invites.push_back(std::move(inv));
                }
            }
        }
    } catch (const std::exception& ex) {
        log::write("companies: failed to parse persisted state: %s", ex.what());
    }
}

void CompanyManager::save() {
    nlohmann::json cos = nlohmann::json::array();
    for (const Company& co : m_companies) {
        nlohmann::json mems = nlohmann::json::array();
        for (const CompanyMember& m : co.members) {
            mems.push_back({
                {"characterId", m.characterId},
                {"name", m.name},
                {"rank", m.rank},
                {"lastOnlineMs", m.lastOnlineMs},
            });
        }
        cos.push_back({
            {"id", co.id},
            {"uuid", co.uuidText},
            {"name", co.name},
            {"crest", crest_to_json(co.crest)},
            {"faction", co.faction},
            {"motd", co.motd},
            {"motdAuthor", co.motdAuthorCharacterId},
            {"motdTimeMs", co.motdTimeMs},
            {"createdMs", co.createdMs},
            {"members", std::move(mems)},
        });
    }
    nlohmann::json invs = nlohmann::json::array();
    for (const CompanyInvite& inv : m_invites) {
        invs.push_back({
            {"guildUuid", inv.guildUuidText},
            {"guildName", inv.guildName},
            {"crest", crest_to_json(inv.crest)},
            {"inviterId", inv.inviterCharacterId},
            {"inviterName", inv.inviterName},
            {"inviteeId", inv.inviteeCharacterId},
            {"faction", inv.faction},
            {"createdMs", inv.createdMs},
        });
    }
    nlohmann::json root{
        {"version", 1},
        {"nextId", m_nextId},
        {"companies", std::move(cos)},
        {"invites", std::move(invs)},
    };
    if (!m_world.store().set_metadata(kCompaniesMetadataKey, root.dump())) {
        log::write("companies: failed to persist metadata");
    }
}

Company* CompanyManager::find_mut_by_uuid(const std::array<std::uint8_t, 16>& uuid) {
    for (Company& co : m_companies) {
        if (co.uuid == uuid) {
            return &co;
        }
    }
    return nullptr;
}

const Company* CompanyManager::find_by_uuid(const std::array<std::uint8_t, 16>& uuid) const {
    for (const Company& co : m_companies) {
        if (co.uuid == uuid) {
            return &co;
        }
    }
    return nullptr;
}

Company* CompanyManager::find_mut_by_member(std::string_view characterId) {
    for (Company& co : m_companies) {
        for (const CompanyMember& m : co.members) {
            if (m.characterId == characterId) {
                return &co;
            }
        }
    }
    return nullptr;
}

const Company* CompanyManager::find_by_member(std::string_view characterId) const {
    for (const Company& co : m_companies) {
        for (const CompanyMember& m : co.members) {
            if (m.characterId == characterId) {
                return &co;
            }
        }
    }
    return nullptr;
}

const CompanyMember* CompanyManager::find_member(const Company& co, std::string_view characterId) const {
    for (const CompanyMember& m : co.members) {
        if (m.characterId == characterId) {
            return &m;
        }
    }
    return nullptr;
}

CompanyMember* CompanyManager::find_member_mut(Company& co, std::string_view characterId) {
    for (CompanyMember& m : co.members) {
        if (m.characterId == characterId) {
            return &m;
        }
    }
    return nullptr;
}

bool CompanyManager::same_company(std::string_view a, std::string_view b) const {
    if (a.empty() || b.empty()) {
        return false;
    }
    const Company* ca = find_by_member(a);
    return ca != nullptr && find_member(*ca, b) != nullptr;
}

std::string CompanyManager::resolve_target_character_id(std::string_view key, std::string* outName, std::uint8_t* outFaction) const {
    if (key.empty()) {
        return {};
    }
    if (Entity* online = m_world.find_online_character_by_id_or_name(key); online != nullptr) {
        if (outName != nullptr) *outName = online->name;
        if (outFaction != nullptr) *outFaction = online->faction.faction;
        return online->characterId;
    }
    if (const auto row = m_world.store().find_character(std::string(key)); row.has_value()) {
        if (outName != nullptr) *outName = row->name;
        if (outFaction != nullptr) *outFaction = 0U;
        return row->characterId;
    }
    if (const auto id = m_world.store().find_character_id_by_name(std::string(key)); id.has_value()) {
        if (const auto row = m_world.store().find_character(*id); row.has_value()) {
            if (outName != nullptr) *outName = row->name;
            if (outFaction != nullptr) *outFaction = 0U;
        }
        return *id;
    }
    return {};
}

bool CompanyManager::is_name_available(std::string_view rawName) const {
    const std::string trimmed = trim_copy(rawName);
    if (!valid_company_name(trimmed)) {
        return false;
    }
    for (const Company& co : m_companies) {
        if (equals_ignore_case(co.name, trimmed)) {
            return false;
        }
    }
    return true;
}

void CompanyManager::on_enter(Entity& player) {
    if (!m_loaded) {
        load();
    }
    if (Company* co = find_mut_by_member(player.characterId); co != nullptr) {
        if (CompanyMember* m = find_member_mut(*co, player.characterId); m != nullptr) {
            m->name = player.name;
            m->lastOnlineMs = now_ms();
        }
        sync_company_members(*co);
    } else {
        sync_entity(player);
    }
}

void CompanyManager::on_disconnect(std::string_view characterId) {
    if (!m_loaded || characterId.empty()) {
        return;
    }
    if (Company* co = find_mut_by_member(characterId); co != nullptr) {
        if (CompanyMember* m = find_member_mut(*co, characterId); m != nullptr) {
            m->lastOnlineMs = now_ms();
        }
        save();
        for (const CompanyMember& m : co->members) {
            if (m.characterId == characterId) continue;
            if (Entity* e = m_world.find_character(m.characterId); e != nullptr && e->owner != 0U) {
                sync_entity(*e);
            }
        }
    }
}

void CompanyManager::sync_entity(Entity& entity, bool markKicked) {
    GuildSnapshot snap;
    snap.wasKicked = markKicked;
    if (const Company* co = find_by_member(entity.characterId); co != nullptr) {
        snap.guildUuid = co->uuid;
        snap.guildUuidText = co->uuidText;
        if (const CompanyMember* self = find_member(*co, entity.characterId); self != nullptr) {
            snap.guildRank = self->rank;
        }
        snap.motd = co->motd;
        if (!co->motdAuthorCharacterId.empty()) {
            snap.hasMotdAuthor = true;
            snap.motdAuthorUuid = parse_or_hash_uuid(co->motdAuthorCharacterId);
        }
        snap.motdTimeMs = co->motdTimeMs;
        for (const CompanyMember& m : co->members) {
            snap.memberCharIds.push_back(m.characterId);
            snap.memberRanks.push_back(m.rank);
            const Entity* online = m_world.find_character(m.characterId);
            const bool isOnline = online != nullptr && online->owner != 0U;
            snap.memberOnline.push_back(isOnline ? 1U : 0U);
            snap.memberLastOnline.push_back(m.lastOnlineMs);
        }
        std::uint64_t outCount = 0;
        for (const CompanyInvite& inv : m_invites) {
            if (inv.guildUuid == co->uuid) {
                ++outCount;
            }
        }
        snap.outstandingInvites = outCount;
    }
    for (const CompanyInvite& inv : m_invites) {
        if (inv.inviteeCharacterId == entity.characterId) {
            GuildInviteSnapshot is;
            is.guildUuid = inv.guildUuid;
            is.guildName = inv.guildName;
            is.fgImage = inv.crest.fgImage;
            is.fgColor = inv.crest.fgColor;
            is.bgImage = inv.crest.bgImage;
            is.bgColor = inv.crest.bgColor;
            is.inviterName = inv.inviterName;
            is.faction = inv.faction;
            is.createdMs = inv.createdMs;
            snap.invites.push_back(std::move(is));
        }
    }
    entity.guild = std::move(snap);
    m_world.touch(entity.id, ComponentKey::guilds);
}

void CompanyManager::sync_company_members(const Company& co) {
    for (const CompanyMember& m : co.members) {
        if (Entity* e = m_world.find_character(m.characterId); e != nullptr && e->owner != 0U) {
            sync_entity(*e);
        }
    }
}

void CompanyManager::sync_player(std::string_view characterId) {
    if (!m_loaded) {
        load();
    }
    if (Entity* e = m_world.find_character(std::string(characterId)); e != nullptr && e->owner != 0U) {
        sync_entity(*e);
    }
}

CompanyActionResult CompanyManager::create_company(const Entity& creator, std::string_view rawName, const CompanyCrest& crest) {
    if (!m_loaded) {
        load();
    }
    CompanyActionResult res;
    if (find_by_member(creator.characterId) != nullptr) {
        res.error = CompanyError::alreadyInCompany;
        return res;
    }
    const std::string trimmed = trim_copy(rawName);
    if (!valid_company_name(trimmed)) {
        res.error = CompanyError::invalidName;
        return res;
    }
    if (!is_name_available(trimmed)) {
        res.error = CompanyError::nameTaken;
        return res;
    }
    const std::uint64_t now = now_ms();
    Company co;
    co.id = m_nextId++;
    co.uuid = make_company_uuid(co.id, now);
    co.uuidText = uuid_to_string(co.uuid);
    co.name = trimmed;
    co.crest = crest;
    co.faction = creator.faction.faction;
    co.createdMs = now;
    co.members.push_back(CompanyMember{creator.characterId, creator.name, kCompanyRankGovernor, now});
    // Clear any pending invites to this creator since they now own a company.
    m_invites.erase(std::remove_if(m_invites.begin(), m_invites.end(),
                                   [&](const CompanyInvite& i) { return i.inviteeCharacterId == creator.characterId; }),
                    m_invites.end());
    res.guildUuid = co.uuid;
    res.notifyMembers.push_back(creator.characterId);
    m_companies.push_back(std::move(co));
    save();
    sync_company_members(m_companies.back());
    return res;
}

CompanyActionResult CompanyManager::invite_member(const Entity& inviter, std::string_view targetKey) {
    if (!m_loaded) {
        load();
    }
    CompanyActionResult res;
    Company* co = find_mut_by_member(inviter.characterId);
    if (co == nullptr) {
        res.error = CompanyError::notInCompany;
        return res;
    }
    const CompanyMember* actor = find_member(*co, inviter.characterId);
    if (actor == nullptr || actor->rank > kCompanyRankOfficer) {
        res.error = CompanyError::permissionDenied;
        return res;
    }
    if (co->members.size() >= kCompanyMaxMembers) {
        res.error = CompanyError::companyFull;
        return res;
    }
    std::string targetName;
    std::uint8_t targetFaction = 0;
    const std::string targetId = resolve_target_character_id(targetKey, &targetName, &targetFaction);
    if (targetId.empty()) {
        res.error = CompanyError::targetNotFound;
        return res;
    }
    if (targetId == inviter.characterId) {
        res.error = CompanyError::selfTarget;
        return res;
    }
    if (find_by_member(targetId) != nullptr) {
        res.error = CompanyError::targetAlreadyInCompany;
        return res;
    }
    if (co->faction != 0U && targetFaction != 0U && co->faction != targetFaction) {
        res.error = CompanyError::targetWrongFaction;
        return res;
    }
    for (const CompanyInvite& existing : m_invites) {
        if (existing.guildUuid == co->uuid && existing.inviteeCharacterId == targetId) {
            res.error = CompanyError::alreadyInvited;
            return res;
        }
    }
    CompanyInvite inv;
    inv.guildUuid = co->uuid;
    inv.guildUuidText = co->uuidText;
    inv.guildName = co->name;
    inv.crest = co->crest;
    inv.inviterCharacterId = inviter.characterId;
    inv.inviterName = inviter.name;
    inv.inviteeCharacterId = targetId;
    inv.faction = co->faction;
    inv.createdMs = now_ms();
    m_invites.push_back(std::move(inv));
    save();
    res.guildUuid = co->uuid;
    res.targetCharacterId = targetId;
    sync_company_members(*co);
    sync_player(targetId);
    return res;
}

CompanyActionResult CompanyManager::respond_to_invite(const Entity& invitee, const std::array<std::uint8_t, 16>& guildUuid, bool accept) {
    if (!m_loaded) {
        load();
    }
    CompanyActionResult res;
    const auto it = std::find_if(m_invites.begin(), m_invites.end(), [&](const CompanyInvite& i) {
        return i.inviteeCharacterId == invitee.characterId && i.guildUuid == guildUuid;
    });
    if (it == m_invites.end()) {
        res.error = CompanyError::inviteNotFound;
        return res;
    }
    const std::array<std::uint8_t, 16> gid = it->guildUuid;
    m_invites.erase(it);
    Company* co = find_mut_by_uuid(gid);
    if (!accept) {
        save();
        res.guildUuid = gid;
        sync_player(invitee.characterId);
        if (co != nullptr) {
            sync_company_members(*co);
        }
        return res;
    }
    if (co == nullptr) {
        save();
        res.error = CompanyError::inviteNotFound;
        sync_player(invitee.characterId);
        return res;
    }
    if (find_by_member(invitee.characterId) != nullptr) {
        save();
        res.error = CompanyError::alreadyInCompany;
        sync_player(invitee.characterId);
        return res;
    }
    if (co->members.size() >= kCompanyMaxMembers) {
        save();
        res.error = CompanyError::companyFull;
        sync_player(invitee.characterId);
        return res;
    }
    co->members.push_back(CompanyMember{invitee.characterId, invitee.name, kCompanyRankSettler, now_ms()});
    // Remove any other pending invites for this player.
    m_invites.erase(std::remove_if(m_invites.begin(), m_invites.end(),
                                   [&](const CompanyInvite& i) { return i.inviteeCharacterId == invitee.characterId; }),
                    m_invites.end());
    res.guildUuid = co->uuid;
    for (const CompanyMember& m : co->members) {
        res.notifyMembers.push_back(m.characterId);
    }
    save();
    sync_company_members(*co);
    return res;
}

CompanyActionResult CompanyManager::leave_company(const Entity& leaver) {
    if (!m_loaded) {
        load();
    }
    CompanyActionResult res;
    Company* co = find_mut_by_member(leaver.characterId);
    if (co == nullptr) {
        res.error = CompanyError::notInCompany;
        return res;
    }
    const auto mit = std::find_if(co->members.begin(), co->members.end(),
                                  [&](const CompanyMember& m) { return m.characterId == leaver.characterId; });
    if (mit == co->members.end()) {
        res.error = CompanyError::notInCompany;
        return res;
    }
    const bool wasGovernor = mit->rank == kCompanyRankGovernor;
    const std::array<std::uint8_t, 16> gid = co->uuid;
    res.guildUuid = gid;
    co->members.erase(mit);
    if (co->members.empty()) {
        m_invites.erase(std::remove_if(m_invites.begin(), m_invites.end(),
                                       [&](const CompanyInvite& i) { return i.guildUuid == gid; }),
                        m_invites.end());
        m_companies.erase(std::remove_if(m_companies.begin(), m_companies.end(),
                                         [&](const Company& c) { return c.uuid == gid; }),
                          m_companies.end());
        save();
        sync_player(leaver.characterId);
        return res;
    }
    if (wasGovernor) {
        auto best = std::min_element(co->members.begin(), co->members.end(),
                                     [](const CompanyMember& a, const CompanyMember& b) { return a.rank < b.rank; });
        if (best != co->members.end()) {
            best->rank = kCompanyRankGovernor;
        }
    }
    for (const CompanyMember& m : co->members) {
        res.notifyMembers.push_back(m.characterId);
    }
    save();
    sync_player(leaver.characterId);
    sync_company_members(*co);
    return res;
}

CompanyActionResult CompanyManager::kick_member(const Entity& actor, std::string_view targetKey) {
    if (!m_loaded) {
        load();
    }
    CompanyActionResult res;
    Company* co = find_mut_by_member(actor.characterId);
    if (co == nullptr) {
        res.error = CompanyError::notInCompany;
        return res;
    }
    const CompanyMember* act = find_member(*co, actor.characterId);
    if (act == nullptr || act->rank > kCompanyRankOfficer) {
        res.error = CompanyError::permissionDenied;
        return res;
    }
    std::string targetId = std::string(targetKey);
    auto mit = std::find_if(co->members.begin(), co->members.end(), [&](const CompanyMember& m) {
        return m.characterId == targetKey || equals_ignore_case(m.name, targetKey);
    });
    if (mit == co->members.end()) {
        res.error = CompanyError::targetNotInCompany;
        return res;
    }
    if (mit->characterId == actor.characterId) {
        res.error = CompanyError::selfTarget;
        return res;
    }
    // Must have strictly higher rank (numerically lower) than target.
    if (act->rank >= mit->rank) {
        res.error = CompanyError::permissionDenied;
        return res;
    }
    targetId = mit->characterId;
    res.guildUuid = co->uuid;
    res.targetCharacterId = targetId;
    co->members.erase(mit);
    for (const CompanyMember& m : co->members) {
        res.notifyMembers.push_back(m.characterId);
    }
    save();
    if (Entity* kicked = m_world.find_character(targetId); kicked != nullptr && kicked->owner != 0U) {
        sync_entity(*kicked, true);
    }
    sync_company_members(*co);
    return res;
}

CompanyActionResult CompanyManager::set_member_rank(const Entity& actor, std::string_view targetKey, std::uint16_t newRank) {
    if (!m_loaded) {
        load();
    }
    CompanyActionResult res;
    if (newRank > kCompanyRankSettler) {
        res.error = CompanyError::invalidRank;
        return res;
    }
    Company* co = find_mut_by_member(actor.characterId);
    if (co == nullptr) {
        res.error = CompanyError::notInCompany;
        return res;
    }
    CompanyMember* act = find_member_mut(*co, actor.characterId);
    if (act == nullptr || act->rank > kCompanyRankConsul) {
        res.error = CompanyError::permissionDenied;
        return res;
    }
    auto mit = std::find_if(co->members.begin(), co->members.end(), [&](const CompanyMember& m) {
        return m.characterId == targetKey || equals_ignore_case(m.name, targetKey);
    });
    if (mit == co->members.end()) {
        res.error = CompanyError::targetNotInCompany;
        return res;
    }
    if (mit->characterId == actor.characterId) {
        res.error = CompanyError::selfTarget;
        return res;
    }
    if (newRank == kCompanyRankGovernor) {
        if (act->rank != kCompanyRankGovernor) {
            res.error = CompanyError::permissionDenied;
            return res;
        }
        act->rank = kCompanyRankConsul;
        mit->rank = kCompanyRankGovernor;
    } else {
        // Actor must outrank target currently, and if actor is Consul, cannot promote to Consul or higher.
        if (act->rank >= mit->rank || (act->rank != kCompanyRankGovernor && newRank <= act->rank)) {
            res.error = CompanyError::permissionDenied;
            return res;
        }
        mit->rank = newRank;
    }
    res.guildUuid = co->uuid;
    res.targetCharacterId = mit->characterId;
    for (const CompanyMember& m : co->members) {
        res.notifyMembers.push_back(m.characterId);
    }
    save();
    sync_company_members(*co);
    return res;
}

CompanyActionResult CompanyManager::edit_crest(const Entity& actor, const CompanyCrest& crest) {
    if (!m_loaded) {
        load();
    }
    CompanyActionResult res;
    Company* co = find_mut_by_member(actor.characterId);
    if (co == nullptr) {
        res.error = CompanyError::notInCompany;
        return res;
    }
    const CompanyMember* act = find_member(*co, actor.characterId);
    if (act == nullptr || act->rank > kCompanyRankConsul) {
        res.error = CompanyError::permissionDenied;
        return res;
    }
    co->crest = crest;
    for (CompanyInvite& inv : m_invites) {
        if (inv.guildUuid == co->uuid) {
            inv.crest = crest;
        }
    }
    res.guildUuid = co->uuid;
    for (const CompanyMember& m : co->members) {
        res.notifyMembers.push_back(m.characterId);
    }
    save();
    sync_company_members(*co);
    return res;
}

CompanyActionResult CompanyManager::edit_motd(const Entity& actor, std::string_view motd) {
    if (!m_loaded) {
        load();
    }
    CompanyActionResult res;
    if (motd.size() > kCompanyMotdMaxLen) {
        res.error = CompanyError::invalidMotd;
        return res;
    }
    for (const unsigned char c : motd) {
        if (c < 0x20 && c != '\n' && c != '\r' && c != '\t') {
            res.error = CompanyError::invalidMotd;
            return res;
        }
    }
    Company* co = find_mut_by_member(actor.characterId);
    if (co == nullptr) {
        res.error = CompanyError::notInCompany;
        return res;
    }
    const CompanyMember* act = find_member(*co, actor.characterId);
    if (act == nullptr || act->rank > kCompanyRankOfficer) {
        res.error = CompanyError::permissionDenied;
        return res;
    }
    co->motd = std::string(motd);
    co->motdAuthorCharacterId = actor.characterId;
    co->motdTimeMs = now_ms();
    res.guildUuid = co->uuid;
    for (const CompanyMember& m : co->members) {
        res.notifyMembers.push_back(m.characterId);
    }
    save();
    sync_company_members(*co);
    return res;
}

CompanyActionResult CompanyManager::delete_all_invites(const Entity& actor) {
    if (!m_loaded) {
        load();
    }
    CompanyActionResult res;
    Company* co = find_mut_by_member(actor.characterId);
    if (co == nullptr) {
        res.error = CompanyError::notInCompany;
        return res;
    }
    const CompanyMember* act = find_member(*co, actor.characterId);
    if (act == nullptr || act->rank > kCompanyRankConsul) {
        res.error = CompanyError::permissionDenied;
        return res;
    }
    std::vector<std::string> affected;
    m_invites.erase(std::remove_if(m_invites.begin(), m_invites.end(), [&](const CompanyInvite& i) {
        if (i.guildUuid == co->uuid) {
            affected.push_back(i.inviteeCharacterId);
            return true;
        }
        return false;
    }), m_invites.end());
    res.guildUuid = co->uuid;
    save();
    sync_company_members(*co);
    for (const std::string& id : affected) {
        sync_player(id);
    }
    return res;
}

std::vector<Company> CompanyManager::list_companies(const std::vector<std::array<std::uint8_t, 16>>& filterUuids) const {
    if (filterUuids.empty()) {
        return m_companies;
    }
    std::vector<Company> out;
    for (const auto& u : filterUuids) {
        if (const Company* co = find_by_uuid(u); co != nullptr) {
            out.push_back(*co);
        }
    }
    return out;
}

std::vector<CompanyInvite> CompanyManager::invites_for(std::string_view inviteeCharacterId) const {
    std::vector<CompanyInvite> out;
    for (const CompanyInvite& inv : m_invites) {
        if (inv.inviteeCharacterId == inviteeCharacterId) {
            out.push_back(inv);
        }
    }
    return out;
}

} // namespace soulwarden::backend::world

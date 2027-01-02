#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "world/ids.h"

namespace soulwarden::backend::world {

class World;
struct Entity;

// Phase 21H: real companies (guilds) persisted in backend_metadata ("companies.v1").
// Client 22469132 ranks validated by 0x34C7100: -1 = none, 0 = Governor, 1 = Consul, 2 = Officer, 3 = Settler.
inline constexpr std::uint16_t kCompanyRankGovernor = 0;
inline constexpr std::uint16_t kCompanyRankConsul = 1;
inline constexpr std::uint16_t kCompanyRankOfficer = 2;
inline constexpr std::uint16_t kCompanyRankSettler = 3;
inline constexpr std::uint16_t kCompanyRankNone = 0xFFFFU;

inline constexpr std::size_t kCompanyNameMinLen = 3;
inline constexpr std::size_t kCompanyNameMaxLen = 24;
inline constexpr std::size_t kCompanyMotdMaxLen = 120;
inline constexpr std::size_t kCompanyMaxMembers = 100;

struct CompanyCrest {
    std::uint16_t fgImage{0};
    std::array<float, 4> fgColor{1.0F, 1.0F, 1.0F, 1.0F};
    std::uint16_t bgImage{0};
    std::array<float, 4> bgColor{0.0F, 0.0F, 0.0F, 1.0F};
};

struct CompanyMember {
    std::string characterId;
    std::string name;
    std::uint16_t rank{kCompanyRankSettler};
    std::uint64_t lastOnlineMs{0};
};

struct Company {
    std::uint64_t id{0};
    std::array<std::uint8_t, 16> uuid{};
    std::string uuidText;
    std::string name;
    CompanyCrest crest;
    std::uint8_t faction{0};
    std::string motd;
    std::string motdAuthorCharacterId;
    std::uint64_t motdTimeMs{0};
    std::uint64_t createdMs{0};
    std::vector<CompanyMember> members;
};

struct CompanyInvite {
    std::array<std::uint8_t, 16> guildUuid{};
    std::string guildUuidText;
    std::string guildName;
    CompanyCrest crest;
    std::string inviterCharacterId;
    std::string inviterName;
    std::string inviteeCharacterId;
    std::uint32_t faction{0};
    std::uint64_t createdMs{0};
};

enum class CompanyError {
    none = 0,
    invalidName,
    nameTaken,
    alreadyInCompany,
    notInCompany,
    permissionDenied,
    targetNotFound,
    selfTarget,
    targetAlreadyInCompany,
    targetWrongFaction,
    targetNotInCompany,
    companyFull,
    alreadyInvited,
    inviteNotFound,
    invalidRank,
    invalidMotd,
};

struct CompanyActionResult {
    CompanyError error{CompanyError::none};
    std::array<std::uint8_t, 16> guildUuid{};
    std::string targetCharacterId;
    std::vector<std::string> notifyMembers;
};

class CompanyManager {
public:
    explicit CompanyManager(World& world);

    /** Loads persisted companies and invites from backend_metadata ("companies.v1"). */
    void load();

    /** Updates online status and replicates GuildsComponentReplicatedState (3147) on world entry. */
    void on_enter(Entity& player);

    /** Updates online status / lastOnlineMs and notifies company members on disconnect. */
    void on_disconnect(std::string_view characterId);

    /** True if the trimmed company name is valid (3..24 bytes) and unused (case-insensitive). */
    [[nodiscard]] bool is_name_available(std::string_view rawName) const;

    /** Creates a new company with creator as Governor (0). */
    CompanyActionResult create_company(const Entity& creator, std::string_view rawName, const CompanyCrest& crest);

    /** Invites a target player (by characterId or character name) to inviter's company. */
    CompanyActionResult invite_member(const Entity& inviter, std::string_view targetKey);

    /** Accepts or declines a pending company invite for invitee. */
    CompanyActionResult respond_to_invite(const Entity& invitee, const std::array<std::uint8_t, 16>& guildUuid, bool accept);

    /** Removes leaver from their company (auto-promotes next highest rank if Governor leaves; disbands if last). */
    CompanyActionResult leave_company(const Entity& leaver);

    /** Kicks target from actor's company (requires Officer+ and strictly higher rank than target). */
    CompanyActionResult kick_member(const Entity& actor, std::string_view targetKey);

    /** Promotes or demotes target across Governor(0)/Consul(1)/Officer(2)/Settler(3). */
    CompanyActionResult set_member_rank(const Entity& actor, std::string_view targetKey, std::uint16_t newRank);

    /** Updates company crest (Governor/Consul). */
    CompanyActionResult edit_crest(const Entity& actor, const CompanyCrest& crest);

    /** Updates company MOTD (Governor/Consul/Officer, max 120 bytes). */
    CompanyActionResult edit_motd(const Entity& actor, std::string_view motd);

    /** Clears all outstanding invites for actor's company (Governor/Consul). */
    CompanyActionResult delete_all_invites(const Entity& actor);

    /** Forces a fresh 3147 snapshot push for this player. */
    void sync_player(std::string_view characterId);

    /** Lookup helpers. */
    [[nodiscard]] const Company* find_by_uuid(const std::array<std::uint8_t, 16>& uuid) const;
    [[nodiscard]] const Company* find_by_member(std::string_view characterId) const;
    [[nodiscard]] bool same_company(std::string_view a, std::string_view b) const;
    [[nodiscard]] std::vector<Company> list_companies(const std::vector<std::array<std::uint8_t, 16>>& filterUuids = {}) const;
    [[nodiscard]] std::vector<CompanyInvite> invites_for(std::string_view inviteeCharacterId) const;

    /** Helper: parse dashed UUID or deterministic 16-byte hash for non-UUID test IDs. */
    [[nodiscard]] static std::array<std::uint8_t, 16> parse_or_hash_uuid(std::string_view text);
    [[nodiscard]] static std::string uuid_to_string(const std::array<std::uint8_t, 16>& uuid);

private:
    Company* find_mut_by_uuid(const std::array<std::uint8_t, 16>& uuid);
    Company* find_mut_by_member(std::string_view characterId);
    const CompanyMember* find_member(const Company& co, std::string_view characterId) const;
    CompanyMember* find_member_mut(Company& co, std::string_view characterId);
    std::string resolve_target_character_id(std::string_view key, std::string* outName = nullptr, std::uint8_t* outFaction = nullptr) const;
    std::uint64_t now_ms() const;
    void sync_company_members(const Company& co);
    void sync_entity(Entity& entity, bool markKicked = false);
    void save();

    World& m_world;
    bool m_loaded{false};
    std::uint64_t m_nextId{1};
    std::vector<Company> m_companies;
    std::vector<CompanyInvite> m_invites;
};

} // namespace soulwarden::backend::world

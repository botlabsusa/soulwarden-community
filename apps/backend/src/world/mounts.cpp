#include "world/mounts.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <ctime>

#include "core/logging/log.h"
#include "gamedata/progression_tables.h"
#include "world/gear.h"
#include "world/instances.h"
#include "world/skills.h"
#include "world/stamina.h"
#include "world/world.h"

namespace soulwarden::backend::world {
namespace {

std::string lower_copy(std::string_view text) {
    std::string out(text);
    for (char& ch : out) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return out;
}

void default_mount_metadata(const std::string& mountId, std::string& name, std::string& type) {
    const std::string lower = lower_copy(mountId);
    if (lower == lower_copy(mount_rules::kMountMoonshadowId) || lower == "moonshadow") {
        if (name.empty()) name = mount_rules::kMountMoonshadowName;
        if (type.empty()) type = mount_rules::kMountTypeHorse;
        return;
    }
    if (lower == lower_copy(mount_rules::kMountBloodfeastId) || lower == "bloodfeast") {
        if (name.empty()) name = mount_rules::kMountBloodfeastName;
        if (type.empty()) type = mount_rules::kMountTypeDireWolf;
        return;
    }
    if (lower == lower_copy(mount_rules::kMountYaeHuaId) || lower == "yae hua" || lower == "yaehua") {
        if (name.empty()) name = mount_rules::kMountYaeHuaName;
        if (type.empty()) type = mount_rules::kMountTypeLion;
        return;
    }
    if (name.empty()) {
        name = mountId;
    }
    if (type.empty()) {
        if (lower.find("wolf") != std::string::npos) {
            type = mount_rules::kMountTypeDireWolf;
        } else if (lower.find("lion") != std::string::npos || lower.find("sabre") != std::string::npos) {
            type = mount_rules::kMountTypeLion;
        } else {
            type = mount_rules::kMountTypeHorse;
        }
    }
}

} // namespace

const char* mount_error_text(MountError error) {
    switch (error) {
    case MountError::none:
        return "ok";
    case MountError::noCharacter:
        return "character not found";
    case MountError::dead:
        return "character is dead";
    case MountError::noMountUnlocked:
        return "no mount unlocked";
    case MountError::unknownMount:
        return "unknown mount id";
    case MountError::notUnlocked:
        return "mount is not unlocked";
    case MountError::inCombat:
        return "cannot summon mount while in combat";
    case MountError::restrictedArea:
        return "cannot summon mount in this area";
    case MountError::notMounted:
        return "character is not mounted";
    case MountError::noStamina:
        return "not enough stamina for mount sprint";
    case MountError::dailyFeedLimitReached:
        return "daily mount feed limit (3/day) reached";
    case MountError::ridingRankTooLow:
        return "riding skill rank is too low for this feed tier";
    case MountError::invalidTier:
        return "invalid mount vittles tier (expected 1-4)";
    case MountError::storeFailed:
        return "database persistence failed";
    }
    return "unknown mount error";
}

Mounts::Mounts(World& world, state::Store& store) : m_world(world), m_store(store) {}

float Mounts::riding_speed_bonus(std::uint32_t ridingRank, bool onRoad) {
    // Spec (new-world.guide / mount-quest-and-riding.md):
    // Riding 50: +5.2% road / +4.8% off-road
    // Riding 100: +13.4% / +13.4%
    // Riding 150: +21.5% / +22.0%
    // Riding 200: +24.4% / +25.1%
    if (ridingRank >= 200) {
        return onRoad ? 0.244F : 0.251F;
    }
    if (ridingRank >= 150) {
        return onRoad ? 0.215F : 0.220F;
    }
    if (ridingRank >= 100) {
        return 0.134F;
    }
    if (ridingRank >= 50) {
        return onRoad ? 0.052F : 0.048F;
    }
    return 0.0F;
}

bool Mounts::feed_tier_spec(std::uint32_t tier, std::uint32_t& minRidingRank, std::uint64_t& ridingXp) {
    // Spec (mount-quest-and-riding.md, Chronos Gaming Oct 2025):
    // T1: 1,250 XP (Riding 0/1+), T2: 2,500 XP (0/1+), T3 Hardy: 8,000 XP (Riding 75+), T4 Luxury: 28,000 XP (Riding 150+).
    switch (tier) {
    case 1:
        minRidingRank = 0;
        ridingXp = 1250;
        return true;
    case 2:
        minRidingRank = 0;
        ridingXp = 2500;
        return true;
    case 3:
        minRidingRank = 75;
        ridingXp = 8000;
        return true;
    case 4:
        minRidingRank = 150;
        ridingXp = 28000;
        return true;
    default:
        return false;
    }
}

std::string Mounts::current_utc_day() {
    const std::time_t now = std::time(nullptr);
    std::tm utc{};
#if defined(_WIN32)
    gmtime_s(&utc, &now);
#else
    gmtime_r(&now, &utc);
#endif
    char buffer[16]{};
    std::snprintf(buffer, sizeof(buffer), "%04d-%02d-%02d", utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday);
    return std::string(buffer);
}

std::uint32_t Mounts::riding_rank_of(const std::string& characterId, std::uint64_t* pointsOut) const {
    const std::uint32_t wireId = gamedata::progression_id(mount_rules::kRidingSkillId);
    if (const Entity* entity = m_world.find_character(characterId); entity != nullptr) {
        const ProgressionRank rank = Skills::progression_of(entity->skills, wireId);
        if (pointsOut != nullptr) {
            *pointsOut = rank.points;
        }
        return std::min<std::uint32_t>(rank.rank, mount_rules::kRidingCap);
    }
    const state::SkillRows snap = m_store.list_skills(characterId);
    for (const state::SkillRows::Rank& row : snap.ranks) {
        if (row.id == wireId) {
            if (pointsOut != nullptr) {
                *pointsOut = row.points;
            }
            return std::min<std::uint32_t>(row.rank, mount_rules::kRidingCap);
        }
    }
    if (pointsOut != nullptr) {
        *pointsOut = 0;
    }
    return 0;
}

void Mounts::refresh_entity_speed(const std::string& characterId) {
    Entity* entity = m_world.find_character(characterId);
    if (entity == nullptr) {
        return;
    }
    m_world.gear().refresh(*entity);
}

MountActionResult Mounts::unlock(const std::string& characterId,
                                 const std::string& mountId,
                                 const std::string& mountName,
                                 const std::string& mountType) {
    MountActionResult result;
    if (mountId.empty()) {
        result.error = MountError::unknownMount;
        return result;
    }
    if (!m_store.find_character(characterId).has_value() && m_world.find_character(characterId) == nullptr) {
        result.error = MountError::noCharacter;
        return result;
    }

    state::MountUnlockRow row;
    row.characterId = characterId;
    row.mountId = mountId;
    row.mountName = mountName;
    row.mountType = mountType;
    default_mount_metadata(row.mountId, row.mountName, row.mountType);

    bool inserted = false;
    if (!m_store.unlock_character_mount(row, &inserted)) {
        result.error = MountError::storeFailed;
        return result;
    }

    state::MountStateRow st = m_store.mount_state(characterId);
    st.characterId = characterId;
    if (st.activeMountId.empty()) {
        st.activeMountId = row.mountId;
        if (!m_store.save_mount_state(st)) {
            result.error = MountError::storeFailed;
            return result;
        }
    }

    MountRuntimeState& rt = m_runtime[characterId];
    if (rt.activeMountId.empty()) {
        rt.activeMountId = st.activeMountId;
    }
    result.activeMountId = st.activeMountId;
    result.mounted = rt.mounted;
    result.sprinting = rt.sprinting;
    if (const Entity* entity = m_world.find_character(characterId); entity != nullptr) {
        result.moveMultiplier = entity->moveMultiplier;
        result.sprintMultiplier = entity->sprintMultiplier;
    }
    if (inserted) {
        log::write("mounts: character %s unlocked mount %s (%s, %s; active=%s)",
                   characterId.c_str(), row.mountId.c_str(), row.mountName.c_str(),
                   row.mountType.c_str(), st.activeMountId.c_str());
    }
    return result;
}

MountActionResult Mounts::select(const std::string& characterId, const std::string& mountId) {
    MountActionResult result;
    if (mountId.empty()) {
        result.error = MountError::unknownMount;
        return result;
    }
    if (!m_store.find_character(characterId).has_value() && m_world.find_character(characterId) == nullptr) {
        result.error = MountError::noCharacter;
        return result;
    }
    const auto unlocked = m_store.list_character_mounts(characterId);
    const bool owns = std::any_of(unlocked.begin(), unlocked.end(), [&](const state::MountUnlockRow& r) {
        return r.mountId == mountId;
    });
    if (!owns) {
        result.error = MountError::notUnlocked;
        return result;
    }
    state::MountStateRow st = m_store.mount_state(characterId);
    st.characterId = characterId;
    st.activeMountId = mountId;
    if (!m_store.save_mount_state(st)) {
        result.error = MountError::storeFailed;
        return result;
    }
    MountRuntimeState& rt = m_runtime[characterId];
    rt.activeMountId = mountId;
    result.activeMountId = mountId;
    result.mounted = rt.mounted;
    result.sprinting = rt.sprinting;
    if (const Entity* entity = m_world.find_character(characterId); entity != nullptr) {
        result.moveMultiplier = entity->moveMultiplier;
        result.sprintMultiplier = entity->sprintMultiplier;
    }
    return result;
}

bool Mounts::is_mounted(const std::string& characterId) const {
    const auto it = m_runtime.find(characterId);
    return it != m_runtime.end() && it->second.mounted;
}

bool Mounts::in_combat(const std::string& characterId) const {
    const auto it = m_runtime.find(characterId);
    if (it == m_runtime.end() || !it->second.lastCombatAt.has_value()) {
        return false;
    }
    const WorldClock::time_point now = m_world.clock().now();
    return now >= *it->second.lastCombatAt && (now - *it->second.lastCombatAt) < mount_rules::kCombatLockout;
}

MountActionResult Mounts::summon(const std::string& characterId) {
    MountActionResult result;
    Entity* entity = m_world.find_character(characterId);
    if (entity == nullptr) {
        result.error = MountError::noCharacter;
        return result;
    }
    if (entity->life.dead) {
        result.error = MountError::dead;
        return result;
    }
    if (in_combat(characterId)) {
        result.error = MountError::inCombat;
        return result;
    }
    if (entity->enteredHouseId != 0 || m_world.instances().in_ftue(characterId)) {
        result.error = MountError::restrictedArea;
        return result;
    }

    const auto unlocked = m_store.list_character_mounts(characterId);
    if (unlocked.empty()) {
        result.error = MountError::noMountUnlocked;
        return result;
    }

    state::MountStateRow st = m_store.mount_state(characterId);
    std::string activeId = st.activeMountId;
    const bool activeOwned = !activeId.empty() && std::any_of(unlocked.begin(), unlocked.end(), [&](const state::MountUnlockRow& r) {
        return r.mountId == activeId;
    });
    if (!activeOwned) {
        activeId = unlocked.front().mountId;
        st.characterId = characterId;
        st.activeMountId = activeId;
        (void)m_store.save_mount_state(st);
    }

    MountRuntimeState& rt = m_runtime[characterId];
    rt.mounted = true;
    rt.sprinting = false;
    rt.activeMountId = activeId;
    refresh_entity_speed(characterId);

    result.mounted = true;
    result.sprinting = false;
    result.activeMountId = activeId;
    result.moveMultiplier = entity->moveMultiplier;
    result.sprintMultiplier = entity->sprintMultiplier;
    log::write("mounts: character %s summoned mount %s (move=%.3f sprint=%.3f)",
               characterId.c_str(), activeId.c_str(),
               static_cast<double>(result.moveMultiplier), static_cast<double>(result.sprintMultiplier));
    return result;
}

MountActionResult Mounts::sprint(const std::string& characterId) {
    MountActionResult result;
    Entity* entity = m_world.find_character(characterId);
    if (entity == nullptr) {
        result.error = MountError::noCharacter;
        return result;
    }
    if (entity->life.dead) {
        result.error = MountError::dead;
        return result;
    }
    const auto it = m_runtime.find(characterId);
    if (it == m_runtime.end() || !it->second.mounted) {
        result.error = MountError::notMounted;
        return result;
    }
    if (m_world.stamina().exhausted(*entity) || entity->vitals.stamina <= 0.0F) {
        result.error = MountError::noStamina;
        return result;
    }
    const float spent = m_world.stamina().change(*entity, -mount_rules::kMountDashStaminaCost, "mount sprint");
    if (!(spent < 0.0F)) {
        result.error = MountError::noStamina;
        return result;
    }

    it->second.sprinting = true;
    refresh_entity_speed(characterId);

    result.mounted = true;
    result.sprinting = true;
    result.activeMountId = it->second.activeMountId;
    result.moveMultiplier = entity->moveMultiplier;
    result.sprintMultiplier = entity->sprintMultiplier;
    return result;
}

MountActionResult Mounts::dismount(const std::string& characterId, const char* cause) {
    MountActionResult result;
    const auto it = m_runtime.find(characterId);
    const bool wasMounted = it != m_runtime.end() && it->second.mounted;
    if (it != m_runtime.end()) {
        it->second.mounted = false;
        it->second.sprinting = false;
        result.activeMountId = it->second.activeMountId;
    }
    if (wasMounted) {
        refresh_entity_speed(characterId);
        log::write("mounts: character %s dismounted (%s)", characterId.c_str(), cause != nullptr ? cause : "unknown");
    }
    if (const Entity* entity = m_world.find_character(characterId); entity != nullptr) {
        result.moveMultiplier = entity->moveMultiplier;
        result.sprintMultiplier = entity->sprintMultiplier;
    }
    return result;
}

MountFeedResult Mounts::feed(const std::string& characterId, std::uint32_t tier, const std::string& dayOverride) {
    MountFeedResult result;
    result.tier = tier;
    if (!m_store.find_character(characterId).has_value() && m_world.find_character(characterId) == nullptr) {
        result.error = MountError::noCharacter;
        return result;
    }

    std::uint32_t minRank = 0;
    std::uint64_t xpAward = 0;
    if (!feed_tier_spec(tier, minRank, xpAward)) {
        result.error = MountError::invalidTier;
        return result;
    }

    const auto unlocked = m_store.list_character_mounts(characterId);
    if (unlocked.empty()) {
        result.error = MountError::noMountUnlocked;
        return result;
    }

    std::uint64_t currentPoints = 0;
    const std::uint32_t currentRank = riding_rank_of(characterId, &currentPoints);
    if (currentRank < minRank) {
        result.error = MountError::ridingRankTooLow;
        result.ridingRank = currentRank;
        result.ridingPoints = currentPoints;
        return result;
    }

    const std::string today = dayOverride.empty() ? current_utc_day() : dayOverride;
    state::MountStateRow st = m_store.mount_state(characterId);
    st.characterId = characterId;
    if (st.feedDay != today) {
        st.feedDay = today;
        st.dailyFeeds = 0;
    }
    if (st.dailyFeeds >= mount_rules::kDailyFeedCap) {
        result.error = MountError::dailyFeedLimitReached;
        result.dailyFeeds = st.dailyFeeds;
        result.feedDay = st.feedDay;
        result.ridingRank = currentRank;
        result.ridingPoints = currentPoints;
        return result;
    }

    const SkillResult skillRes = m_world.skills().add_experience(characterId, mount_rules::kRidingSkillId, xpAward, true);
    if (!skillRes.ok()) {
        result.error = MountError::storeFailed;
        return result;
    }

    st.dailyFeeds += 1;
    if (!m_store.save_mount_state(st)) {
        result.error = MountError::storeFailed;
        return result;
    }

    // Refresh speed if mounted in case a 50/100/150/200 speed tier was just crossed.
    if (is_mounted(characterId)) {
        refresh_entity_speed(characterId);
    }

    result.xpAwarded = xpAward;
    result.ridingRank = std::min<std::uint32_t>(skillRes.rank, mount_rules::kRidingCap);
    result.ridingPoints = skillRes.points;
    result.dailyFeeds = st.dailyFeeds;
    result.feedDay = st.feedDay;
    log::write("mounts: character %s fed mount (T%u, +%llu Riding XP -> rank %u, daily %u/%u on %s)",
               characterId.c_str(), tier, static_cast<unsigned long long>(xpAward),
               result.ridingRank, result.dailyFeeds, mount_rules::kDailyFeedCap, today.c_str());
    return result;
}

void Mounts::on_quest_completed(const std::string& characterId, std::string_view objectiveId) {
    const std::string lower = lower_copy(objectiveId);
    if (lower == "9401_befriendhorse") {
        (void)unlock(characterId, mount_rules::kMountMoonshadowId, mount_rules::kMountMoonshadowName, mount_rules::kMountTypeHorse);
    } else if (lower == "9403_freewolves") {
        (void)unlock(characterId, mount_rules::kMountBloodfeastId, mount_rules::kMountBloodfeastName, mount_rules::kMountTypeDireWolf);
    } else if (lower == "9405_rescuelion") {
        (void)unlock(characterId, mount_rules::kMountYaeHuaId, mount_rules::kMountYaeHuaName, mount_rules::kMountTypeLion);
    }
}

void Mounts::on_combat_event(const std::string& characterId, const char* cause) {
    if (characterId.empty()) {
        return;
    }
    MountRuntimeState& rt = m_runtime[characterId];
    rt.lastCombatAt = m_world.clock().now();
    if (rt.mounted) {
        (void)dismount(characterId, cause != nullptr ? cause : "combat");
    }
}

void Mounts::on_character_removed(const std::string& characterId) {
    m_runtime.erase(characterId);
}

void Mounts::apply_speed_multipliers(const Entity& character, float& moveMultiplier, float& sprintMultiplier) const {
    const auto it = m_runtime.find(character.characterId);
    if (it == m_runtime.end() || !it->second.mounted) {
        return;
    }
    const std::uint32_t rank = riding_rank_of(character.characterId);
    const float bonus = riding_speed_bonus(rank, false);
    const float mountedMove = mount_rules::kBaseMountSpeed * (1.0F + bonus);
    const float mountedSprint = mountedMove * mount_rules::kMountSprintFactor;
    moveMultiplier = it->second.sprinting ? mountedSprint : mountedMove;
    sprintMultiplier = mountedSprint;
}

MountStatusSnapshot Mounts::status(const std::string& characterId, const std::string& dayOverride) const {
    MountStatusSnapshot snap;
    snap.characterId = characterId;
    snap.unlockedMounts = m_store.list_character_mounts(characterId);
    const state::MountStateRow st = m_store.mount_state(characterId);
    snap.activeMountId = st.activeMountId;
    const std::string today = dayOverride.empty() ? current_utc_day() : dayOverride;
    snap.feedDay = today;
    snap.dailyFeeds = (st.feedDay == today) ? st.dailyFeeds : 0;

    std::uint64_t pts = 0;
    snap.ridingRank = riding_rank_of(characterId, &pts);
    snap.ridingPoints = pts;
    snap.ridingSpeedBonus = riding_speed_bonus(snap.ridingRank, false);
    snap.inCombat = in_combat(characterId);

    if (const auto it = m_runtime.find(characterId); it != m_runtime.end()) {
        snap.mounted = it->second.mounted;
        snap.sprinting = it->second.sprinting;
        if (snap.activeMountId.empty()) {
            snap.activeMountId = it->second.activeMountId;
        }
    }
    if (const Entity* entity = m_world.find_character(characterId); entity != nullptr) {
        snap.moveMultiplier = entity->moveMultiplier;
        snap.sprintMultiplier = entity->sprintMultiplier;
    }
    return snap;
}

} // namespace soulwarden::backend::world

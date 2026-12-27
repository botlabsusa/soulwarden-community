#pragma once

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "state/store.h"
#include "world/entity.h"
#include "world/world_clock.h"

// Phase 5B: Mounts & Riding trade skill (spec: mount-quest-and-riding.md, Roadmap 5.7).
//
// - Persists per-character unlocked mounts (character_mounts) and active mount + daily Mount Vittles
//   feed counter (character_mount_state, schema v30).
// - Completing 9401_BefriendHorse ("My Kingdom for a Horse") unlocks Moonshadow (Mount_Horse_Moonshadow)
//   and sets it active if no mount is selected.
// - Riding trade skill cap 250 (progression-tables.json), speed bonus tiers at 50 / 100 / 150 / 200.
// - Mount Vittles feeding: 3/day cap shared across tiers T1-T4, awarding Riding XP.
// - Summon / ride / sprint (dash stamina) / dismount state transitions; dismounts on combat damage/attack.

namespace soulwarden::backend::world {

class World;

namespace mount_rules {

inline constexpr const char* kMountMoonshadowId = "Mount_Horse_Moonshadow";
inline constexpr const char* kMountMoonshadowName = "Moonshadow";
inline constexpr const char* kMountTypeHorse = "Horse";

inline constexpr const char* kMountBloodfeastId = "Mount_DireWolf_Bloodfeast";
inline constexpr const char* kMountBloodfeastName = "Bloodfeast";
inline constexpr const char* kMountTypeDireWolf = "DireWolf";

inline constexpr const char* kMountYaeHuaId = "Mount_Lion_YaeHua";
inline constexpr const char* kMountYaeHuaName = "Yae Hua";
inline constexpr const char* kMountTypeLion = "Lion";

inline constexpr const char* kRidingSkillId = "Riding";
inline constexpr std::uint32_t kRidingCap = 250;
inline constexpr std::uint32_t kDailyFeedCap = 3;

/** Official: all three mount types roughly double standard sprint speed. */
inline constexpr float kBaseMountSpeed = 2.0F;
/** Mounted sprint/dash burst multiplier on top of mounted run speed. */
inline constexpr float kMountSprintFactor = 1.20F;
/** Stamina consumed per mount sprint/dash activation. */
inline constexpr float kMountDashStaminaCost = 25.0F;
/** Combat lockout duration after taking or dealing damage during which summoning is refused. */
inline constexpr std::chrono::seconds kCombatLockout{5};

} // namespace mount_rules

enum class MountError : std::uint8_t {
    none = 0,
    noCharacter,
    dead,
    noMountUnlocked,
    unknownMount,
    notUnlocked,
    inCombat,
    restrictedArea,
    notMounted,
    noStamina,
    dailyFeedLimitReached,
    ridingRankTooLow,
    invalidTier,
    storeFailed,
};

[[nodiscard]] const char* mount_error_text(MountError error);

struct MountRuntimeState {
    bool mounted{false};
    bool sprinting{false};
    std::string activeMountId;
    std::optional<WorldClock::time_point> lastCombatAt;
};

struct MountStatusSnapshot {
    std::string characterId;
    std::vector<state::MountUnlockRow> unlockedMounts;
    std::string activeMountId;
    bool mounted{false};
    bool sprinting{false};
    bool inCombat{false};
    std::uint32_t ridingRank{0};
    std::uint64_t ridingPoints{0};
    std::uint32_t ridingCap{mount_rules::kRidingCap};
    float ridingSpeedBonus{0.0F};
    float moveMultiplier{1.0F};
    float sprintMultiplier{1.0F};
    std::uint32_t dailyFeeds{0};
    std::uint32_t dailyFeedCap{mount_rules::kDailyFeedCap};
    std::string feedDay;
};

struct MountFeedResult {
    MountError error{MountError::none};
    std::uint32_t tier{1};
    std::uint64_t xpAwarded{0};
    std::uint32_t ridingRank{0};
    std::uint64_t ridingPoints{0};
    std::uint32_t dailyFeeds{0};
    std::uint32_t dailyFeedCap{mount_rules::kDailyFeedCap};
    std::string feedDay;

    [[nodiscard]] bool ok() const {
        return error == MountError::none;
    }
};

struct MountActionResult {
    MountError error{MountError::none};
    bool mounted{false};
    bool sprinting{false};
    std::string activeMountId;
    float moveMultiplier{1.0F};
    float sprintMultiplier{1.0F};

    [[nodiscard]] bool ok() const {
        return error == MountError::none;
    }
};

class Mounts {
public:
    Mounts(World& world, state::Store& store);

    /** @return Off-road (or road) Riding speed bonus fraction (e.g. 0.048F at 50, 0.134F at 100, 0.220F at 150, 0.251F at 200). */
    [[nodiscard]] static float riding_speed_bonus(std::uint32_t ridingRank, bool onRoad = false);

    /** @return Riding XP awarded and minimum Riding rank required for Mount Vittles tier 1..4. */
    [[nodiscard]] static bool feed_tier_spec(std::uint32_t tier, std::uint32_t& minRidingRank, std::uint64_t& ridingXp);

    /** @return Current UTC calendar day string ("YYYY-MM-DD"). */
    [[nodiscard]] static std::string current_utc_day();

    /** Unlocks a mount for a character (persisted in character_mounts); auto-selects it if no active mount is set. */
    MountActionResult unlock(const std::string& characterId,
                             const std::string& mountId,
                             const std::string& mountName = "",
                             const std::string& mountType = "");

    /** Selects an already-unlocked mount as the character's active mount. */
    MountActionResult select(const std::string& characterId, const std::string& mountId);

    /** Summons the character's active mount if out of combat, alive, and not in a restricted space. */
    MountActionResult summon(const std::string& characterId);

    /** Activates mounted sprint/dash, consuming stamina through Stamina::change. */
    MountActionResult sprint(const std::string& characterId);

    /** Dismounts the character (no-op success if already on foot). */
    MountActionResult dismount(const std::string& characterId, const char* cause = "player");

    /** Feeds the character's mount with Mount Vittles tier 1..4 (enforces 3/day cap & Riding rank requirement). */
    MountFeedResult feed(const std::string& characterId, std::uint32_t tier = 1, const std::string& dayOverride = "");

    /** Called by Quests when an objective completes (e.g. 9401_BefriendHorse -> unlocks Moonshadow). */
    void on_quest_completed(const std::string& characterId, std::string_view objectiveId);

    /** Called on combat damage taken or dealt: records combat timestamp and dismounts if mounted. */
    void on_combat_event(const std::string& characterId, const char* cause = "combat");

    /** Clears transient runtime mount state when a character leaves the world. */
    void on_character_removed(const std::string& characterId);

    /** @return True if the character is currently mounted in runtime state. */
    [[nodiscard]] bool is_mounted(const std::string& characterId) const;

    /** @return True if the character is currently in the combat lockout window. */
    [[nodiscard]] bool in_combat(const std::string& characterId) const;

    /**
     * Called by Gear::refresh after on-foot speed calculation: replaces move and sprint multipliers
     * with mounted speed (base 2.0x * (1 + riding bonus) [* sprint factor]) when mounted.
     */
    void apply_speed_multipliers(const Entity& character, float& moveMultiplier, float& sprintMultiplier) const;

    /** Returns a complete snapshot of mount unlocks, active state, Riding rank, and daily feed counter. */
    [[nodiscard]] MountStatusSnapshot status(const std::string& characterId, const std::string& dayOverride = "") const;

private:
    [[nodiscard]] std::uint32_t riding_rank_of(const std::string& characterId, std::uint64_t* pointsOut = nullptr) const;
    void refresh_entity_speed(const std::string& characterId);

    World& m_world;
    state::Store& m_store;
    std::unordered_map<std::string, MountRuntimeState> m_runtime;
};

} // namespace soulwarden::backend::world

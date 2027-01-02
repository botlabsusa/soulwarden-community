#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

#include <nlohmann/json.hpp>

#include "gamedata/creature_data.h"

namespace soulwarden::backend::world {

/**
 * Solo-offline balance, economy, and QoL tuning configuration.
 *
 * Defaults are strictly vanilla (1.0x multipliers, toggles false) so absent config files
 * and existing unit tests preserve upstream behavior identically.
 */
struct SoloTuning {
    std::string preset{"vanilla"};
    float characterXpMultiplier{1.0F};
    float weaponMasteryXpMultiplier{1.0F};
    float tradeSkillXpMultiplier{1.0F};
    float coinMultiplier{1.0F};
    float lootDropMultiplier{1.0F};
    float eliteBossHpMultiplier{1.0F};
    float eliteBossDamageMultiplier{1.0F};
    bool removeFactionChangeCooldown{false};
    bool freeFastTravelAndRespec{false};
    bool unlockAllStoreCosmetics{false};
    /** Phase 4A: Solo Trading Post economy settings (vanilla defaults: 5% tax, 3% listing fee, auto-buyback off). */
    float tradingPostTaxRate{0.05F};
    float tradingPostListingFeeRate{0.03F};
    bool soloMarketAutoBuyback{false};
    /**
     * Stage A (Aeternum new-player parity): a new character that skips the FTUE starts as on the beach after "Soul Survivor":
     * +950 character experience, +150 coin units (1.50 coin), 3 Weak Health Potions, and starter weapon mastery (primary
     * screen level 3, secondary screen level 2). The archetype trade skill boosts do not depend on this toggle. Default true.
     */
    bool beachArrivalBaseline{true};
    /**
     * Stage B (Aeternum parity): the rested experience pool. When on, a character that logged out in a settlement and was offline
     * for more than 8 hours gets 1% of the experience of its level per hour past the 8 hours (times restedXpAccrualMultiplier), up to
     * 150%, and each gain of character experience takes the same amount from the pool as bonus. Default true.
     */
    bool restedXpEnabled{true};
    /** Stage B: scales the offline accrual of the rested pool (0 to 10, default 1). */
    float restedXpAccrualMultiplier{1.0F};
    /**
     * Stage C1 (Aeternum parity): a new character that does not skip the FTUE starts in the synthetic ftue_v2 prologue.
     * Default false: a new character starts on the Windsward beach, as before.
     */
    bool ftuePrologue{false};
    /**
     * Phase 5C: the share of the maximum durability that each durable item of the paperdoll and of the bag loses at a PvE death of the
     * character (0 to 50, default 10: 10%). 0: no durability loss. No item is dropped on death.
     */
    double deathDurabilityLossPercent{10.0};
    /**
     * Phase 5E: spendable Azoth, shrine discovery, and the fast-travel cost.
     * Cost = ceil((fastTravelBaseAzoth + fastTravelAzothPer100m * distance_m / 100
     *             + fastTravelAzothPer10Load * load / 10) * fastTravelCostMultiplier), 0 with freeFastTravelAndRespec.
     * The base 50 is the Aeternum rule; the distance and load rates (5 per 100 m, 4 per 10 load) are 2021 background values.
     */
    double fastTravelBaseAzoth{50.0};
    double fastTravelAzothPer100m{5.0};
    double fastTravelAzothPer10Load{4.0};
    double fastTravelCostMultiplier{1.0};
    /** Radius in meters around a travel place (spirit shrine or inn) that discovers it, and around a shrine that counts as an origin. */
    double shrineDiscoveryRadius{30.0};
    /** A fast-travel destination must be discovered by the character. */
    bool requireDiscoveredDestination{true};
    /**
     * Phase 6D (#83): the Solo/Co-op Scaling Presets. expeditionEnemyHpMultiplier and expeditionEnemyDamageMultiplier scale each creature
     * spawned inside an expedition instance (modes Dungeon*), on top of the elite/boss multipliers and the mutation tier multipliers.
     * Clamped 0.15 to 2.0, default 1.0. scalingPreset names the preset that set them (solo, duo, trio, full_group, or custom).
     */
    std::string scalingPreset{"solo-balanced"};
    float expeditionEnemyHpMultiplier{1.0F};
    float expeditionEnemyDamageMultiplier{1.0F};
    /**
     * Phase 8A: Solo unlock for the 260 glyph/tarot/sarcophagus/script-locked Elite Chest placements (all 470 Elite Chests
     * lootable with their persistent 23 h / 82,800 s per-character lockout). False in vanilla default for upstream test parity;
     * true in solo-balanced and solo-relaxed presets.
     */
    bool unlockLockedEliteChests{false};
    /**
     * Phase 8A: Multiplier for timed crafting/Gypsum Kiln cooldowns (0.0 to 1.0, default 1.0 = vanilla timers).
     * 0.0 disables timed recipe cooldowns for solo play; 0.5 halves them.
     */
    float craftCooldownMultiplier{1.0F};
    /**
     * Phase 21I: Opt-in solo 3v3 Arena bot fill. When true, a solo player queued for Arena3v3 receives a native
     * match-ready offer after soloArenaOfferDelaySeconds if no second human player joins, spawning a level-matched
     * Arena Champion bot at Team 2's spawn. Setting false restricts Arena3v3 to 2+ human players.
     */
    bool soloArenaBotFill{true};
    /** Phase 21I: Seconds a solo Arena3v3 queued player waits before receiving a bot-filled match offer (0..30, default 3). */
    std::uint32_t soloArenaOfferDelaySeconds{3};
    /**
     * Phase 21J: Server-scheduled solo-scaled Corrupted Breaches (open-world portals + Myrkgard Darkness encounters).
     * breachesEnabled toggles scheduled breaches; breachScheduleIntervalSeconds (60..7200, default 900) controls open-world
     * rotation; breachDurationSeconds (60..3600, default 600) controls active breach lifetime; breachMaxActive (0..10, default 3)
     * caps simultaneous open-world breaches; breachRespawnSeconds (0..7200, default 0 = vanilla 3000s) overrides Myrkgard Darkness
     * respawn; breachEnemyHpMultiplier/breachEnemyDamageMultiplier (0.15..2.0, default 1.0 vanilla) scale breach enemies for solo play.
     */
    bool breachesEnabled{true};
    std::uint32_t breachScheduleIntervalSeconds{900};
    std::uint32_t breachDurationSeconds{600};
    std::uint32_t breachMaxActive{3};
    std::uint32_t breachRespawnSeconds{0};
    float breachEnemyHpMultiplier{1.0F};
    float breachEnemyDamageMultiplier{1.0F};
    /**
     * Phase 21J Part B: Opt-in, server-scheduled, solo-scaled Settlement Defense Invasions.
     * invasionsEnabled defaults to false (strictly opt-in); nothing happens to players who have not opted in.
     */
    bool invasionsEnabled{false};
    std::uint32_t invasionScheduleIntervalSeconds{3600};
    std::uint32_t invasionDurationSeconds{900};
    std::uint32_t invasionWaveCount{4};
    float invasionEnemyHpMultiplier{1.0F};
    float invasionEnemyDamageMultiplier{1.0F};
    /**
     * Phase 21K: Offline Seasons, Activity Cards & Journeys.
     * Paid store and Marks of Fortune are excluded. The premium track is owned offline
     * in every preset; seasonsUnlockPremiumOffline can be set to false to disable it.
     */
    bool seasonsEnabled{true};
    float seasonXpMultiplier{1.0F};
    bool seasonsUnlockPremiumOffline{true};
    /** Phase 21L: Offline Leaderboards, Music Performances, and Mail. */
    bool leaderboardsEnabled{true};
    bool musicEnabled{true};
    float musicXpMultiplier{1.0F};
    bool mailEnabled{true};
};

inline constexpr float kMinRewardMultiplier = 1.0F;
inline constexpr float kMaxRewardMultiplier = 5.0F;
inline constexpr float kMinExpeditionMultiplier = 0.15F;
inline constexpr float kMaxExpeditionMultiplier = 2.0F;
inline constexpr float kMinEnemyMultiplier = 0.25F;
inline constexpr float kMaxEnemyMultiplier = 1.0F;
inline constexpr float kMinMarketFeeRate = 0.0F;
inline constexpr float kMaxMarketFeeRate = 0.25F;

[[nodiscard]] bool is_known_solo_preset(std::string_view name);
[[nodiscard]] SoloTuning solo_tuning_preset(std::string_view name);
[[nodiscard]] SoloTuning clamp_solo_tuning(SoloTuning tuning);
[[nodiscard]] nlohmann::json solo_tuning_to_json(const SoloTuning& tuning);
[[nodiscard]] nlohmann::json solo_tuning_presets_json();
[[nodiscard]] nlohmann::json solo_tuning_hooks_json();
[[nodiscard]] bool apply_solo_tuning_patch(const nlohmann::json& patch, SoloTuning& out, std::string& error);
[[nodiscard]] bool load_solo_tuning(const std::filesystem::path& path, SoloTuning& out, std::string& error);
[[nodiscard]] bool save_solo_tuning(const std::filesystem::path& path, const SoloTuning& tuning, std::string& error);
[[nodiscard]] bool is_elite_or_boss(const gamedata::CreatureKind& kind);
[[nodiscard]] std::uint64_t scale_solo_amount(std::uint64_t amount, float multiplier, std::uint64_t limit);

} // namespace soulwarden::backend::world

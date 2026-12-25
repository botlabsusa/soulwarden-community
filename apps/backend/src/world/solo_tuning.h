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
};

inline constexpr float kMinRewardMultiplier = 1.0F;
inline constexpr float kMaxRewardMultiplier = 5.0F;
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

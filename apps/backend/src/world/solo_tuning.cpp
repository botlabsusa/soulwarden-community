#include "world/solo_tuning.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <system_error>

namespace soulwarden::backend::world {
namespace {

float clamp_float(float value, float low, float high, float fallback) {
    if (!std::isfinite(value)) {
        return fallback;
    }
    return std::clamp(value, low, high);
}

bool same_float(float left, float right) {
    return std::fabs(left - right) < 0.0005F;
}

bool same_values(const SoloTuning& left, const SoloTuning& right) {
    return same_float(left.characterXpMultiplier, right.characterXpMultiplier)
           && same_float(left.weaponMasteryXpMultiplier, right.weaponMasteryXpMultiplier)
           && same_float(left.tradeSkillXpMultiplier, right.tradeSkillXpMultiplier)
           && same_float(left.coinMultiplier, right.coinMultiplier)
           && same_float(left.lootDropMultiplier, right.lootDropMultiplier)
           && same_float(left.eliteBossHpMultiplier, right.eliteBossHpMultiplier)
           && same_float(left.eliteBossDamageMultiplier, right.eliteBossDamageMultiplier)
           && left.removeFactionChangeCooldown == right.removeFactionChangeCooldown
           && left.freeFastTravelAndRespec == right.freeFastTravelAndRespec
           && same_float(left.tradingPostTaxRate, right.tradingPostTaxRate)
           && same_float(left.tradingPostListingFeeRate, right.tradingPostListingFeeRate)
           && left.soloMarketAutoBuyback == right.soloMarketAutoBuyback
           && left.beachArrivalBaseline == right.beachArrivalBaseline
           && left.restedXpEnabled == right.restedXpEnabled
           && same_float(left.restedXpAccrualMultiplier, right.restedXpAccrualMultiplier)
           && left.ftuePrologue == right.ftuePrologue
           && std::fabs(left.deathDurabilityLossPercent - right.deathDurabilityLossPercent) < 0.0005
           && std::fabs(left.fastTravelBaseAzoth - right.fastTravelBaseAzoth) < 0.0005
           && std::fabs(left.fastTravelAzothPer100m - right.fastTravelAzothPer100m) < 0.0005
           && std::fabs(left.fastTravelAzothPer10Load - right.fastTravelAzothPer10Load) < 0.0005
           && std::fabs(left.fastTravelCostMultiplier - right.fastTravelCostMultiplier) < 0.0005
           && std::fabs(left.shrineDiscoveryRadius - right.shrineDiscoveryRadius) < 0.0005
           && left.requireDiscoveredDestination == right.requireDiscoveredDestination
           && same_float(left.expeditionEnemyHpMultiplier, right.expeditionEnemyHpMultiplier)
           && same_float(left.expeditionEnemyDamageMultiplier, right.expeditionEnemyDamageMultiplier)
           && left.unlockLockedEliteChests == right.unlockLockedEliteChests
           && same_float(left.craftCooldownMultiplier, right.craftCooldownMultiplier)
           && left.soloArenaBotFill == right.soloArenaBotFill
           && left.soloArenaOfferDelaySeconds == right.soloArenaOfferDelaySeconds
           && left.breachesEnabled == right.breachesEnabled
           && left.breachScheduleIntervalSeconds == right.breachScheduleIntervalSeconds
           && left.breachDurationSeconds == right.breachDurationSeconds
           && left.breachMaxActive == right.breachMaxActive
           && left.breachRespawnSeconds == right.breachRespawnSeconds
           && same_float(left.breachEnemyHpMultiplier, right.breachEnemyHpMultiplier)
           && same_float(left.breachEnemyDamageMultiplier, right.breachEnemyDamageMultiplier)
           && left.invasionsEnabled == right.invasionsEnabled
           && left.invasionScheduleIntervalSeconds == right.invasionScheduleIntervalSeconds
           && left.invasionDurationSeconds == right.invasionDurationSeconds
           && left.invasionWaveCount == right.invasionWaveCount
           && same_float(left.invasionEnemyHpMultiplier, right.invasionEnemyHpMultiplier)
           && same_float(left.invasionEnemyDamageMultiplier, right.invasionEnemyDamageMultiplier)
           && left.seasonsEnabled == right.seasonsEnabled
           && same_float(left.seasonXpMultiplier, right.seasonXpMultiplier)
           && left.seasonsUnlockPremiumOffline == right.seasonsUnlockPremiumOffline
           && left.leaderboardsEnabled == right.leaderboardsEnabled
           && left.musicEnabled == right.musicEnabled
           && same_float(left.musicXpMultiplier, right.musicXpMultiplier)
           && left.mailEnabled == right.mailEnabled;
}

std::string lower_ascii(std::string_view text) {
    std::string out(text);
    for (char& ch : out) {
        if (ch >= 'A' && ch <= 'Z') {
            ch = static_cast<char>(ch - 'A' + 'a');
        }
    }
    return out;
}

bool read_number_field(const nlohmann::json& obj, const char* key, float& target, std::string& error) {
    if (!obj.contains(key)) {
        return true;
    }
    const nlohmann::json& value = obj[key];
    if (!value.is_number()) {
        error = std::string("field '") + key + "' must be a number";
        return false;
    }
    target = value.get<float>();
    return true;
}

bool read_bool_field(const nlohmann::json& obj, const char* key, bool& target, std::string& error) {
    if (!obj.contains(key)) {
        return true;
    }
    const nlohmann::json& value = obj[key];
    if (!value.is_boolean()) {
        error = std::string("field '") + key + "' must be a boolean";
        return false;
    }
    target = value.get<bool>();
    return true;
}

} // namespace

bool is_known_solo_preset(std::string_view name) {
    return name == "vanilla" || name == "solo-balanced" || name == "solo-relaxed" || name == "solo" || name == "duo" || name == "trio"
           || name == "full_group";
}

namespace {
/** Phase 6D: a scaling preset changes only the expedition enemy multipliers (the other values stay as they are). */
bool scaling_preset_values(std::string_view name, float& hp, float& damage) {
    if (name == "solo") { hp = 0.30F; damage = 0.70F; return true; }
    if (name == "duo") { hp = 0.50F; damage = 0.80F; return true; }
    if (name == "trio") { hp = 0.70F; damage = 0.90F; return true; }
    if (name == "full_group") { hp = 1.00F; damage = 1.00F; return true; }
    return false;
}

SoloTuning scaling_preset_view(std::string_view name) {
    SoloTuning tuning;
    float hp = 1.0F;
    float damage = 1.0F;
    (void)scaling_preset_values(name, hp, damage);
    tuning.expeditionEnemyHpMultiplier = hp;
    tuning.expeditionEnemyDamageMultiplier = damage;
    tuning.scalingPreset = std::string(name);
    tuning.preset = std::string(name);
    return tuning;
}
} // namespace

SoloTuning solo_tuning_preset(std::string_view name) {
    SoloTuning tuning;
    if (name == "solo-balanced") {
        tuning.preset = "solo-balanced";
        tuning.characterXpMultiplier = 1.5F;
        tuning.weaponMasteryXpMultiplier = 2.0F;
        tuning.tradeSkillXpMultiplier = 2.0F;
        tuning.coinMultiplier = 1.5F;
        tuning.lootDropMultiplier = 1.5F;
        tuning.eliteBossHpMultiplier = 0.65F;
        tuning.eliteBossDamageMultiplier = 0.75F;
        tuning.removeFactionChangeCooldown = true;
        tuning.freeFastTravelAndRespec = true;
        tuning.tradingPostTaxRate = 0.02F;
        tuning.tradingPostListingFeeRate = 0.01F;
        tuning.soloMarketAutoBuyback = true;
        tuning.unlockLockedEliteChests = true;
        tuning.breachRespawnSeconds = 300;
        tuning.breachEnemyHpMultiplier = 0.55F;
        tuning.breachEnemyDamageMultiplier = 0.60F;
        tuning.invasionEnemyHpMultiplier = 0.50F;
        tuning.invasionEnemyDamageMultiplier = 0.55F;
        tuning.seasonXpMultiplier = 1.5F;
        return tuning;
    }
    if (name == "solo-relaxed") {
        tuning.preset = "solo-relaxed";
        tuning.characterXpMultiplier = 2.5F;
        tuning.weaponMasteryXpMultiplier = 3.0F;
        tuning.tradeSkillXpMultiplier = 3.0F;
        tuning.coinMultiplier = 2.5F;
        tuning.lootDropMultiplier = 2.0F;
        tuning.eliteBossHpMultiplier = 0.45F;
        tuning.eliteBossDamageMultiplier = 0.55F;
        tuning.removeFactionChangeCooldown = true;
        tuning.freeFastTravelAndRespec = true;
        tuning.tradingPostTaxRate = 0.0F;
        tuning.tradingPostListingFeeRate = 0.0F;
        tuning.soloMarketAutoBuyback = true;
        tuning.unlockLockedEliteChests = true;
        tuning.craftCooldownMultiplier = 0.5F;
        tuning.breachRespawnSeconds = 180;
        tuning.breachEnemyHpMultiplier = 0.40F;
        tuning.breachEnemyDamageMultiplier = 0.45F;
        tuning.invasionEnemyHpMultiplier = 0.35F;
        tuning.invasionEnemyDamageMultiplier = 0.40F;
        tuning.seasonXpMultiplier = 2.0F;
        return tuning;
    }
    tuning.preset = "vanilla";
    return tuning;
}

SoloTuning clamp_solo_tuning(SoloTuning tuning) {
    tuning.characterXpMultiplier = clamp_float(tuning.characterXpMultiplier, kMinRewardMultiplier, kMaxRewardMultiplier, 1.0F);
    tuning.weaponMasteryXpMultiplier = clamp_float(tuning.weaponMasteryXpMultiplier, kMinRewardMultiplier, kMaxRewardMultiplier, 1.0F);
    tuning.tradeSkillXpMultiplier = clamp_float(tuning.tradeSkillXpMultiplier, kMinRewardMultiplier, kMaxRewardMultiplier, 1.0F);
    tuning.coinMultiplier = clamp_float(tuning.coinMultiplier, kMinRewardMultiplier, kMaxRewardMultiplier, 1.0F);
    tuning.lootDropMultiplier = clamp_float(tuning.lootDropMultiplier, kMinRewardMultiplier, kMaxRewardMultiplier, 1.0F);
    tuning.eliteBossHpMultiplier = clamp_float(tuning.eliteBossHpMultiplier, kMinEnemyMultiplier, kMaxEnemyMultiplier, 1.0F);
    tuning.eliteBossDamageMultiplier = clamp_float(tuning.eliteBossDamageMultiplier, kMinEnemyMultiplier, kMaxEnemyMultiplier, 1.0F);
    tuning.tradingPostTaxRate = clamp_float(tuning.tradingPostTaxRate, kMinMarketFeeRate, kMaxMarketFeeRate, 0.05F);
    tuning.tradingPostListingFeeRate = clamp_float(tuning.tradingPostListingFeeRate, kMinMarketFeeRate, kMaxMarketFeeRate, 0.03F);
    // Stage B: the rested accrual scale can be 0 (no accrual) up to 10.
    tuning.restedXpAccrualMultiplier = clamp_float(tuning.restedXpAccrualMultiplier, 0.0F, 10.0F, 1.0F);
    // Phase 5C: the death durability loss is 0% to 50%.
    tuning.deathDurabilityLossPercent =
        std::isfinite(tuning.deathDurabilityLossPercent) ? std::clamp(tuning.deathDurabilityLossPercent, 0.0, 50.0) : 10.0;
    // Phase 5E: the fast-travel cost knobs and the discovery radius.
    const auto clampDouble = [](double value, double low, double high, double fallback) {
        return std::isfinite(value) ? std::clamp(value, low, high) : fallback;
    };
    tuning.fastTravelBaseAzoth = clampDouble(tuning.fastTravelBaseAzoth, 0.0, 500.0, 50.0);
    tuning.fastTravelAzothPer100m = clampDouble(tuning.fastTravelAzothPer100m, 0.0, 50.0, 5.0);
    tuning.fastTravelAzothPer10Load = clampDouble(tuning.fastTravelAzothPer10Load, 0.0, 50.0, 4.0);
    tuning.fastTravelCostMultiplier = clampDouble(tuning.fastTravelCostMultiplier, 0.0, 5.0, 1.0);
    tuning.shrineDiscoveryRadius = clampDouble(tuning.shrineDiscoveryRadius, 5.0, 150.0, 30.0);
    // Phase 6D: the expedition enemy multipliers are 0.15 to 2.0.
    tuning.expeditionEnemyHpMultiplier =
        clamp_float(tuning.expeditionEnemyHpMultiplier, kMinExpeditionMultiplier, kMaxExpeditionMultiplier, 1.0F);
    tuning.expeditionEnemyDamageMultiplier =
        clamp_float(tuning.expeditionEnemyDamageMultiplier, kMinExpeditionMultiplier, kMaxExpeditionMultiplier, 1.0F);
    // Phase 8A: crafting/Gypsum Kiln cooldown multiplier (0.0 disables cooldowns, 1.0 is vanilla).
    tuning.craftCooldownMultiplier = clamp_float(tuning.craftCooldownMultiplier, 0.0F, 1.0F, 1.0F);
    tuning.soloArenaOfferDelaySeconds = std::min<std::uint32_t>(tuning.soloArenaOfferDelaySeconds, 30U);
    tuning.breachScheduleIntervalSeconds = std::clamp<std::uint32_t>(tuning.breachScheduleIntervalSeconds, 60U, 7200U);
    tuning.breachDurationSeconds = std::clamp<std::uint32_t>(tuning.breachDurationSeconds, 60U, 3600U);
    tuning.breachMaxActive = std::min<std::uint32_t>(tuning.breachMaxActive, 10U);
    tuning.breachRespawnSeconds = std::min<std::uint32_t>(tuning.breachRespawnSeconds, 7200U);
    tuning.breachEnemyHpMultiplier = clamp_float(tuning.breachEnemyHpMultiplier, kMinExpeditionMultiplier, kMaxExpeditionMultiplier, 1.0F);
    tuning.breachEnemyDamageMultiplier = clamp_float(tuning.breachEnemyDamageMultiplier, kMinExpeditionMultiplier, kMaxExpeditionMultiplier, 1.0F);
    tuning.invasionScheduleIntervalSeconds = std::clamp<std::uint32_t>(tuning.invasionScheduleIntervalSeconds, 300U, 14400U);
    tuning.invasionDurationSeconds = std::clamp<std::uint32_t>(tuning.invasionDurationSeconds, 180U, 3600U);
    tuning.invasionWaveCount = std::clamp<std::uint32_t>(tuning.invasionWaveCount, 1U, 8U);
    tuning.invasionEnemyHpMultiplier = clamp_float(tuning.invasionEnemyHpMultiplier, kMinExpeditionMultiplier, kMaxExpeditionMultiplier, 1.0F);
    tuning.invasionEnemyDamageMultiplier = clamp_float(tuning.invasionEnemyDamageMultiplier, kMinExpeditionMultiplier, kMaxExpeditionMultiplier, 1.0F);
    tuning.seasonXpMultiplier = clamp_float(tuning.seasonXpMultiplier, 0.5F, 5.0F, 1.0F);
    tuning.musicXpMultiplier = clamp_float(tuning.musicXpMultiplier, 0.5F, 5.0F, 1.0F);
    // Phase 21: beachArrivalBaseline and restedXpEnabled are always on (ftuePrologue is forced false on load & HTTP patch).
    tuning.beachArrivalBaseline = true;
    tuning.restedXpEnabled = true;

    if (same_values(tuning, solo_tuning_preset("vanilla"))) {
        tuning.preset = "vanilla";
    } else if (same_values(tuning, solo_tuning_preset("solo-balanced"))) {
        tuning.preset = "solo-balanced";
    } else if (same_values(tuning, solo_tuning_preset("solo-relaxed"))) {
        tuning.preset = "solo-relaxed";
    } else {
        tuning.preset = "custom";
    }
    // Phase 6D: the name of the scaling preset that matches the expedition multipliers.
    tuning.scalingPreset = "custom";
    for (const char* name : {"solo", "duo", "trio", "full_group"}) {
        float hp = 1.0F;
        float damage = 1.0F;
        (void)scaling_preset_values(name, hp, damage);
        if (same_float(tuning.expeditionEnemyHpMultiplier, hp) && same_float(tuning.expeditionEnemyDamageMultiplier, damage)) {
            tuning.scalingPreset = std::string(name) == "full_group" && !(same_float(hp, 1.0F)) ? "custom" : name;
            if (same_float(hp, 1.0F) && same_float(damage, 1.0F)) {
                tuning.scalingPreset = "full_group";
            }
            break;
        }
    }
    return tuning;
}

nlohmann::json solo_tuning_to_json(const SoloTuning& tuning) {
    return nlohmann::json{
        {"preset", tuning.preset},
        {"characterXpMultiplier", tuning.characterXpMultiplier},
        {"weaponMasteryXpMultiplier", tuning.weaponMasteryXpMultiplier},
        {"tradeSkillXpMultiplier", tuning.tradeSkillXpMultiplier},
        {"coinMultiplier", tuning.coinMultiplier},
        {"lootDropMultiplier", tuning.lootDropMultiplier},
        {"eliteBossHpMultiplier", tuning.eliteBossHpMultiplier},
        {"eliteBossDamageMultiplier", tuning.eliteBossDamageMultiplier},
        {"removeFactionChangeCooldown", tuning.removeFactionChangeCooldown},
        {"freeFastTravelAndRespec", tuning.freeFastTravelAndRespec},
        {"unlockAllStoreCosmetics", tuning.unlockAllStoreCosmetics},
        {"tradingPostTaxRate", tuning.tradingPostTaxRate},
        {"tradingPostListingFeeRate", tuning.tradingPostListingFeeRate},
        {"soloMarketAutoBuyback", tuning.soloMarketAutoBuyback},
        {"beachArrivalBaseline", true},
        {"restedXpEnabled", true},
        {"restedXpAccrualMultiplier", tuning.restedXpAccrualMultiplier},
        {"deathDurabilityLossPercent", tuning.deathDurabilityLossPercent},
        {"fastTravelBaseAzoth", tuning.fastTravelBaseAzoth},
        {"fastTravelAzothPer100m", tuning.fastTravelAzothPer100m},
        {"fastTravelAzothPer10Load", tuning.fastTravelAzothPer10Load},
        {"fastTravelCostMultiplier", tuning.fastTravelCostMultiplier},
        {"shrineDiscoveryRadius", tuning.shrineDiscoveryRadius},
        {"requireDiscoveredDestination", tuning.requireDiscoveredDestination},
        {"scalingPreset", tuning.scalingPreset},
        {"expeditionEnemyHpMultiplier", tuning.expeditionEnemyHpMultiplier},
        {"expeditionEnemyDamageMultiplier", tuning.expeditionEnemyDamageMultiplier},
        {"unlockLockedEliteChests", tuning.unlockLockedEliteChests},
        {"craftCooldownMultiplier", tuning.craftCooldownMultiplier},
        {"soloArenaBotFill", tuning.soloArenaBotFill},
        {"soloArenaOfferDelaySeconds", tuning.soloArenaOfferDelaySeconds},
        {"breachesEnabled", tuning.breachesEnabled},
        {"breachScheduleIntervalSeconds", tuning.breachScheduleIntervalSeconds},
        {"breachDurationSeconds", tuning.breachDurationSeconds},
        {"breachMaxActive", tuning.breachMaxActive},
        {"breachRespawnSeconds", tuning.breachRespawnSeconds},
        {"breachEnemyHpMultiplier", tuning.breachEnemyHpMultiplier},
        {"breachEnemyDamageMultiplier", tuning.breachEnemyDamageMultiplier},
        {"invasionsEnabled", tuning.invasionsEnabled},
        {"invasionScheduleIntervalSeconds", tuning.invasionScheduleIntervalSeconds},
        {"invasionDurationSeconds", tuning.invasionDurationSeconds},
        {"invasionWaveCount", tuning.invasionWaveCount},
        {"invasionEnemyHpMultiplier", tuning.invasionEnemyHpMultiplier},
        {"invasionEnemyDamageMultiplier", tuning.invasionEnemyDamageMultiplier},
        {"seasonsEnabled", tuning.seasonsEnabled},
        {"seasonXpMultiplier", tuning.seasonXpMultiplier},
        {"seasonsUnlockPremiumOffline", tuning.seasonsUnlockPremiumOffline},
        {"leaderboardsEnabled", tuning.leaderboardsEnabled},
        {"musicEnabled", tuning.musicEnabled},
        {"musicXpMultiplier", tuning.musicXpMultiplier},
        {"mailEnabled", tuning.mailEnabled},
    };
}

nlohmann::json solo_tuning_presets_json() {
    return nlohmann::json{
        {"vanilla", solo_tuning_to_json(solo_tuning_preset("vanilla"))},
        {"solo-balanced", solo_tuning_to_json(solo_tuning_preset("solo-balanced"))},
        {"solo-relaxed", solo_tuning_to_json(solo_tuning_preset("solo-relaxed"))},
        {"solo", solo_tuning_to_json(scaling_preset_view("solo"))},
        {"duo", solo_tuning_to_json(scaling_preset_view("duo"))},
        {"trio", solo_tuning_to_json(scaling_preset_view("trio"))},
        {"full_group", solo_tuning_to_json(scaling_preset_view("full_group"))},
    };
}

nlohmann::json solo_tuning_hooks_json() {
    return nlohmann::json{
        {"characterXp", true},
        {"weaponMasteryXp", true},
        {"tradeSkillXp", true},
        {"coinRewards", true},
        {"lootDrops", true},
        {"eliteBossHp", true},
        {"eliteBossDamage", true},
        {"factionChangeCooldownRemoved", true},
        {"attributeRespecFree", true},
        {"weaponMasteryRespecFree", true},
        {"unlockAllStoreCosmetics", true},
        {"tradingPostTaxRate", true},
        {"tradingPostListingFeeRate", true},
        {"soloMarketAutoBuyback", true},
        {"beachArrivalBaseline", true},
        {"restedXpEnabled", true},
        {"restedXpAccrualMultiplier", true},
        {"deathDurabilityLossPercent", true},
        {"fastTravelAzothCost", true},
        {"fastTravelBaseAzoth", true},
        {"fastTravelAzothPer100m", true},
        {"fastTravelAzothPer10Load", true},
        {"fastTravelCostMultiplier", true},
        {"shrineDiscoveryRadius", true},
        {"requireDiscoveredDestination", true},
        {"scalingPreset", true},
        {"expeditionEnemyHpMultiplier", true},
        {"expeditionEnemyDamageMultiplier", true},
        {"mutationTiers", true},
        {"unlockLockedEliteChests", true},
        {"craftCooldownMultiplier", true},
        {"soloArenaBotFill", true},
        {"soloArenaOfferDelaySeconds", true},
        {"breachesEnabled", true},
        {"breachScheduleIntervalSeconds", true},
        {"breachDurationSeconds", true},
        {"breachMaxActive", true},
        {"breachRespawnSeconds", true},
        {"breachEnemyHpMultiplier", true},
        {"breachEnemyDamageMultiplier", true},
        {"invasionsEnabled", true},
        {"invasionScheduleIntervalSeconds", true},
        {"invasionDurationSeconds", true},
        {"invasionWaveCount", true},
        {"invasionEnemyHpMultiplier", true},
        {"invasionEnemyDamageMultiplier", true},
        {"seasonsEnabled", true},
        {"seasonXpMultiplier", true},
        {"seasonsUnlockPremiumOffline", true},
        {"leaderboardsEnabled", true},
        {"musicEnabled", true},
        {"musicXpMultiplier", true},
        {"mailEnabled", true},
        {"notes", "Phase 5E: server-side fast travel with an Azoth cost (base + distance + load) and shrine/inn discovery, driven by "
                  "/admin/v1/travel-network. The client map fast-travel request is not captured yet (teleport via F8 Travel / respawn stays free)."},
    };
}

bool apply_solo_tuning_patch(const nlohmann::json& patch, SoloTuning& out, std::string& error) {
    if (!patch.is_object()) {
        error = "tuning payload must be a JSON object";
        return false;
    }
    SoloTuning next = out;
    if (patch.contains("preset")) {
        if (!patch["preset"].is_string()) {
            error = "field 'preset' must be a string";
            return false;
        }
        const std::string presetName = patch["preset"].get<std::string>();
        if (presetName != "custom") {
            if (!is_known_solo_preset(presetName)) {
                error = "unknown preset '" + presetName + "' (expected vanilla, solo-balanced, solo-relaxed, or custom)";
                return false;
            }
            float scalingHp = 0.0F;
            float scalingDamage = 0.0F;
            if (scaling_preset_values(presetName, scalingHp, scalingDamage)) {
                // Phase 6D: a scaling preset sets only the expedition enemy multipliers.
                next.expeditionEnemyHpMultiplier = scalingHp;
                next.expeditionEnemyDamageMultiplier = scalingDamage;
            } else {
            const bool keepCosmetics = out.unlockAllStoreCosmetics;
            const bool keepBeach = out.beachArrivalBaseline;
            const bool keepRested = out.restedXpEnabled;
            const float keepRestedRate = out.restedXpAccrualMultiplier;
            const bool keepFtue = out.ftuePrologue;
            const double keepDeathLoss = out.deathDurabilityLossPercent;
            const SoloTuning keepTravel = out;
            next = solo_tuning_preset(presetName);
            next.unlockAllStoreCosmetics = keepCosmetics;
            next.beachArrivalBaseline = keepBeach;
            next.restedXpEnabled = keepRested;
            next.restedXpAccrualMultiplier = keepRestedRate;
            next.ftuePrologue = keepFtue;
            next.deathDurabilityLossPercent = keepDeathLoss;
            next.fastTravelBaseAzoth = keepTravel.fastTravelBaseAzoth;
            next.fastTravelAzothPer100m = keepTravel.fastTravelAzothPer100m;
            next.fastTravelAzothPer10Load = keepTravel.fastTravelAzothPer10Load;
            next.fastTravelCostMultiplier = keepTravel.fastTravelCostMultiplier;
            next.shrineDiscoveryRadius = keepTravel.shrineDiscoveryRadius;
            next.requireDiscoveredDestination = keepTravel.requireDiscoveredDestination;
            next.expeditionEnemyHpMultiplier = out.expeditionEnemyHpMultiplier;
            next.expeditionEnemyDamageMultiplier = out.expeditionEnemyDamageMultiplier;
            }
        }
    }
    if (!read_number_field(patch, "characterXpMultiplier", next.characterXpMultiplier, error)
        || !read_number_field(patch, "weaponMasteryXpMultiplier", next.weaponMasteryXpMultiplier, error)
        || !read_number_field(patch, "tradeSkillXpMultiplier", next.tradeSkillXpMultiplier, error)
        || !read_number_field(patch, "coinMultiplier", next.coinMultiplier, error)
        || !read_number_field(patch, "lootDropMultiplier", next.lootDropMultiplier, error)
        || !read_number_field(patch, "eliteBossHpMultiplier", next.eliteBossHpMultiplier, error)
        || !read_number_field(patch, "eliteBossDamageMultiplier", next.eliteBossDamageMultiplier, error)
        || !read_bool_field(patch, "removeFactionChangeCooldown", next.removeFactionChangeCooldown, error)
        || !read_bool_field(patch, "freeFastTravelAndRespec", next.freeFastTravelAndRespec, error)
        || !read_bool_field(patch, "unlockAllStoreCosmetics", next.unlockAllStoreCosmetics, error)
        || !read_number_field(patch, "tradingPostTaxRate", next.tradingPostTaxRate, error)
        || !read_number_field(patch, "tradingPostListingFeeRate", next.tradingPostListingFeeRate, error)
        || !read_bool_field(patch, "soloMarketAutoBuyback", next.soloMarketAutoBuyback, error)
        || !read_bool_field(patch, "beachArrivalBaseline", next.beachArrivalBaseline, error)
        || !read_bool_field(patch, "restedXpEnabled", next.restedXpEnabled, error)
        || !read_number_field(patch, "restedXpAccrualMultiplier", next.restedXpAccrualMultiplier, error)) {
        return false;
    }
    if (patch.contains("deathDurabilityLossPercent")) {
        if (!patch["deathDurabilityLossPercent"].is_number()) {
            error = "field 'deathDurabilityLossPercent' must be a number";
            return false;
        }
        next.deathDurabilityLossPercent = patch["deathDurabilityLossPercent"].get<double>();
    }
    for (const auto& [key, field] : std::initializer_list<std::pair<const char*, double SoloTuning::*>>{
             {"fastTravelBaseAzoth", &SoloTuning::fastTravelBaseAzoth},
             {"fastTravelAzothPer100m", &SoloTuning::fastTravelAzothPer100m},
             {"fastTravelAzothPer10Load", &SoloTuning::fastTravelAzothPer10Load},
             {"fastTravelCostMultiplier", &SoloTuning::fastTravelCostMultiplier},
             {"shrineDiscoveryRadius", &SoloTuning::shrineDiscoveryRadius}}) {
        if (patch.contains(key)) {
            if (!patch[key].is_number()) {
                error = std::string("field '") + key + "' must be a number";
                return false;
            }
            next.*field = patch[key].get<double>();
        }
    }
    if (!read_bool_field(patch, "requireDiscoveredDestination", next.requireDiscoveredDestination, error)) {
        return false;
    }
    if (patch.contains("scalingPreset")) {
        if (!patch["scalingPreset"].is_string()) {
            error = "field 'scalingPreset' must be a string";
            return false;
        }
        float hp = 1.0F;
        float damage = 1.0F;
        const std::string name = patch["scalingPreset"].get<std::string>();
        if (scaling_preset_values(name, hp, damage)) {
            next.expeditionEnemyHpMultiplier = hp;
            next.expeditionEnemyDamageMultiplier = damage;
        } else if (name != "custom" && name != "vanilla" && name != "solo-balanced" && name != "solo-relaxed") {
            // The older preset names are not scaling presets: a saved file can carry the default name solo-balanced.
            // They leave the expedition multipliers as the numeric fields of the file set them.
            error = "unknown scalingPreset '" + name + "' (expected solo, duo, trio, full_group, or custom)";
            return false;
        }
    }
    if (!read_number_field(patch, "expeditionEnemyHpMultiplier", next.expeditionEnemyHpMultiplier, error)
        || !read_number_field(patch, "expeditionEnemyDamageMultiplier", next.expeditionEnemyDamageMultiplier, error)
        || !read_bool_field(patch, "unlockLockedEliteChests", next.unlockLockedEliteChests, error)
        || !read_number_field(patch, "craftCooldownMultiplier", next.craftCooldownMultiplier, error)
        || !read_bool_field(patch, "soloArenaBotFill", next.soloArenaBotFill, error)) {
        return false;
    }
    if (const auto it = patch.find("soloArenaOfferDelaySeconds"); it != patch.end()) {
        if (!it->is_number_integer() || it->get<std::int64_t>() < 0 || it->get<std::int64_t>() > 30) {
            error = "soloArenaOfferDelaySeconds must be an integer between 0 and 30";
            return false;
        }
        next.soloArenaOfferDelaySeconds = static_cast<std::uint32_t>(it->get<std::int64_t>());
    }
    if (!read_bool_field(patch, "breachesEnabled", next.breachesEnabled, error)
        || !read_number_field(patch, "breachEnemyHpMultiplier", next.breachEnemyHpMultiplier, error)
        || !read_number_field(patch, "breachEnemyDamageMultiplier", next.breachEnemyDamageMultiplier, error)) {
        return false;
    }
    const auto read_u32_range = [&](const char* key, std::uint32_t lo, std::uint32_t hi, std::uint32_t& dst) -> bool {
        if (const auto it = patch.find(key); it != patch.end()) {
            if (!it->is_number_integer() || it->get<std::int64_t>() < static_cast<std::int64_t>(lo)
                || it->get<std::int64_t>() > static_cast<std::int64_t>(hi)) {
                error = std::string(key) + " must be an integer between " + std::to_string(lo) + " and " + std::to_string(hi);
                return false;
            }
            dst = static_cast<std::uint32_t>(it->get<std::int64_t>());
        }
        return true;
    };
    if (!read_u32_range("breachScheduleIntervalSeconds", 60U, 7200U, next.breachScheduleIntervalSeconds)
        || !read_u32_range("breachDurationSeconds", 60U, 3600U, next.breachDurationSeconds)
        || !read_u32_range("breachMaxActive", 0U, 10U, next.breachMaxActive)
        || !read_u32_range("breachRespawnSeconds", 0U, 7200U, next.breachRespawnSeconds)) {
        return false;
    }
    if (!read_bool_field(patch, "invasionsEnabled", next.invasionsEnabled, error)
        || !read_number_field(patch, "invasionEnemyHpMultiplier", next.invasionEnemyHpMultiplier, error)
        || !read_number_field(patch, "invasionEnemyDamageMultiplier", next.invasionEnemyDamageMultiplier, error)
        || !read_u32_range("invasionScheduleIntervalSeconds", 300U, 14400U, next.invasionScheduleIntervalSeconds)
        || !read_u32_range("invasionDurationSeconds", 180U, 3600U, next.invasionDurationSeconds)
        || !read_u32_range("invasionWaveCount", 1U, 8U, next.invasionWaveCount)) {
        return false;
    }
    if (!read_bool_field(patch, "seasonsEnabled", next.seasonsEnabled, error)
        || !read_number_field(patch, "seasonXpMultiplier", next.seasonXpMultiplier, error)
        || !read_bool_field(patch, "seasonsUnlockPremiumOffline", next.seasonsUnlockPremiumOffline, error)
        || !read_bool_field(patch, "leaderboardsEnabled", next.leaderboardsEnabled, error)
        || !read_bool_field(patch, "musicEnabled", next.musicEnabled, error)
        || !read_number_field(patch, "musicXpMultiplier", next.musicXpMultiplier, error)
        || !read_bool_field(patch, "mailEnabled", next.mailEnabled, error)) {
        return false;
    }
    next.ftuePrologue = false;
    next.beachArrivalBaseline = true;
    next.restedXpEnabled = true;
    out = clamp_solo_tuning(next);
    return true;
}

bool load_solo_tuning(const std::filesystem::path& path, SoloTuning& out, std::string& error) {
    out = solo_tuning_preset("vanilla");
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        return true;
    }
    std::ifstream in(path);
    if (!in.is_open()) {
        error = "could not open " + path.string();
        return false;
    }
    nlohmann::json parsed;
    try {
        in >> parsed;
    } catch (const std::exception& ex) {
        error = std::string("invalid JSON in ") + path.string() + ": " + ex.what();
        return false;
    }
    if (!apply_solo_tuning_patch(parsed, out, error)) {
        return false;
    }
    // Phase 21J: a saved solo configuration from before the breach settings gets the solo defaults for the missing fields.
    const bool solo = out.preset == "solo-balanced" || out.preset == "solo-relaxed"
                      || ((out.preset == "custom" || out.preset == "solo") && (out.scalingPreset == "solo" || out.eliteBossHpMultiplier < 1.0F))
                      || out.scalingPreset == "duo" || out.scalingPreset == "trio";
    if (solo) {
        const SoloTuning defaults = solo_tuning_preset(out.preset == "solo-relaxed" ? "solo-relaxed" : "solo-balanced");
        if (!parsed.contains("breachRespawnSeconds")) {
            out.breachRespawnSeconds = defaults.breachRespawnSeconds;
        }
        if (!parsed.contains("breachEnemyHpMultiplier")) {
            out.breachEnemyHpMultiplier = defaults.breachEnemyHpMultiplier;
        }
        if (!parsed.contains("breachEnemyDamageMultiplier")) {
            out.breachEnemyDamageMultiplier = defaults.breachEnemyDamageMultiplier;
        }
        if (!parsed.contains("invasionEnemyHpMultiplier")) {
            out.invasionEnemyHpMultiplier = defaults.invasionEnemyHpMultiplier;
        }
        if (!parsed.contains("invasionEnemyDamageMultiplier")) {
            out.invasionEnemyDamageMultiplier = defaults.invasionEnemyDamageMultiplier;
        }
        if (!parsed.contains("seasonXpMultiplier")) {
            out.seasonXpMultiplier = defaults.seasonXpMultiplier;
        }
        if (!parsed.contains("musicXpMultiplier")) {
            out.musicXpMultiplier = defaults.musicXpMultiplier;
        }
        out = clamp_solo_tuning(out);
    }
    return true;
}

bool save_solo_tuning(const std::filesystem::path& path, const SoloTuning& tuning, std::string& error) {
    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    const std::filesystem::path temp = path.string() + ".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) {
            error = "could not write " + temp.string();
            return false;
        }
        out << solo_tuning_to_json(tuning).dump(2) << "\n";
        out.flush();
        if (!out.good()) {
            error = "write failed for " + temp.string();
            return false;
        }
    }
    std::filesystem::rename(temp, path, ec);
    if (ec) {
        std::filesystem::remove(temp, ec);
        error = "could not rename " + temp.string() + " to " + path.string();
        return false;
    }
    return true;
}

bool is_elite_or_boss(const gamedata::CreatureKind& kind) {
    if (kind.promotedElite) {
        return true;
    }
    if (kind.creatureType.empty()) {
        return false;
    }
    const std::string type = lower_ascii(kind.creatureType);
    return type.find("elite") != std::string::npos || type.find("boss") != std::string::npos
           || type.find("named") != std::string::npos || type.find("dungeon") != std::string::npos
           || type.find("raid") != std::string::npos;
}

std::uint64_t scale_solo_amount(std::uint64_t amount, float multiplier, std::uint64_t limit) {
    if (amount == 0 || multiplier <= 1.0F) {
        return std::min(amount, limit);
    }
    const double scaled = std::round(static_cast<double>(amount) * static_cast<double>(multiplier));
    if (!std::isfinite(scaled) || scaled <= 1.0) {
        return std::min<std::uint64_t>(1, limit);
    }
    if (scaled >= static_cast<double>(limit)) {
        return limit;
    }
    return static_cast<std::uint64_t>(scaled);
}

} // namespace soulwarden::backend::world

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
           && left.soloMarketAutoBuyback == right.soloMarketAutoBuyback;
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
    return name == "vanilla" || name == "solo-balanced" || name == "solo-relaxed";
}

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

    if (same_values(tuning, solo_tuning_preset("vanilla"))) {
        tuning.preset = "vanilla";
    } else if (same_values(tuning, solo_tuning_preset("solo-balanced"))) {
        tuning.preset = "solo-balanced";
    } else if (same_values(tuning, solo_tuning_preset("solo-relaxed"))) {
        tuning.preset = "solo-relaxed";
    } else {
        tuning.preset = "custom";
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
    };
}

nlohmann::json solo_tuning_presets_json() {
    return nlohmann::json{
        {"vanilla", solo_tuning_to_json(solo_tuning_preset("vanilla"))},
        {"solo-balanced", solo_tuning_to_json(solo_tuning_preset("solo-balanced"))},
        {"solo-relaxed", solo_tuning_to_json(solo_tuning_preset("solo-relaxed"))},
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
        {"fastTravelAzothCost", false},
        {"notes", "In-game map fast-travel Azoth RPC is not implemented in upstream Soulwarden (teleport via F8 Travel / respawn is already free)."},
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
            const bool keepCosmetics = out.unlockAllStoreCosmetics;
            next = solo_tuning_preset(presetName);
            next.unlockAllStoreCosmetics = keepCosmetics;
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
        || !read_bool_field(patch, "soloMarketAutoBuyback", next.soloMarketAutoBuyback, error)) {
        return false;
    }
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
    return apply_solo_tuning_patch(parsed, out, error);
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

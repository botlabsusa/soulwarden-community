#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

// Phase 6D: mutated expeditions (M1-M3), mutators, run scoring, medals, and the Dark Matter reward.
//
// The client sends the difficulty of an entry at the record +0x70 (0: the normal mode, 1 to 3: a mutation tier). A tier is accepted only
// on a mode with IsMutable 1 (11 expedition modes of build 22469132). The tier, its affixes, and the run counters live in the Instance
// (memory only). The best medal of each character, mode, and tier is an achievement row of the existing table `achievements`
// (sw.mutation.<mode>.m<tier>.<bronze|silver|gold>), so the SQLite schema stays at version 31. The rotation and the overrides are in
// mutators.json beside solo-tuning.json.
//
// Private-server choices (the extracts and the guides give no tier HP/damage multipliers and no current medal thresholds):
//   M1 1.25x HP / 1.20x damage, +25% coin/XP;  M2 1.60x / 1.45x, +55%;  M3 2.10x / 1.80x, +100%.
//   Dark Matter by tier and medal: M1 16/24/32, M2 32/48/64, M3 64/96/128 (Bronze/Silver/Gold).
//   Score: 20000 completion + 6000 per boss + 250 per other enemy + a time bonus of up to 15000 (linear under the par time of 1800 s)
//   - 2500 per player death. Bronze < 25000, Silver 25000-49999, Gold >= 50000.

namespace soulwarden::backend::world {

class World;
struct Instance;

inline constexpr const char* kDarkMatterItem = "DarkMatter";

struct MutationTierRules {
    std::uint32_t tier{0};
    float hpMultiplier{1.0F};
    float damageMultiplier{1.0F};
    float rewardBonus{0.0F};
    std::uint32_t darkMatter[3]{0, 0, 0};
};

[[nodiscard]] const MutationTierRules& mutation_tier_rules(std::uint32_t tier);
[[nodiscard]] const std::vector<std::string>& mutable_expedition_modes();
[[nodiscard]] const std::vector<std::string>& elemental_affixes();
[[nodiscard]] const std::vector<std::string>& promotion_affixes();
[[nodiscard]] const std::vector<std::string>& curse_affixes();
/** Bronze (0), Silver (1), Gold (2) for a score. */
[[nodiscard]] std::uint32_t mutation_medal_rank(std::int64_t score);
[[nodiscard]] const char* mutation_medal_name(std::uint32_t rank);

/** The mutation state of one instance. */
struct MutationRun {
    std::string elemental;
    std::string promotion;
    std::string curse;
    std::uint32_t kills{0};
    std::uint32_t bossKills{0};
    std::uint32_t deaths{0};
    bool scored{false};
    std::int64_t score{0};
    std::string medal;
    std::uint32_t darkMatter{0};
    std::uint64_t coinCents{0};
    std::uint64_t xp{0};
};

class Mutators {
public:
    explicit Mutators(World& world) : m_world(world) {}

    /** Loads mutators.json beside solo-tuning.json (no file: the default rotation). */
    void load(const std::filesystem::path& soloTuningPath);

    [[nodiscard]] bool active(std::string_view mode) const;
    /** The affixes of a mode for a tier (elemental always; promotion from M2; curse from M3). */
    void affixes_for(std::string_view mode, std::uint32_t tier, std::string& elemental, std::string& promotion, std::string& curse) const;

    /** start_content: assigns the affixes of a new mutated instance. */
    void start(Instance& instance);
    void creature_died(Instance& instance, bool boss);
    void player_died(Instance& instance);
    /** The expedition of a mutated instance completed: score, medal, rewards, best medal. Once per instance. */
    void complete(Instance& instance);
    [[nodiscard]] std::int64_t score_of(const Instance& instance) const;

    /** HP and damage multipliers of the mutation tier of the space (1 when the space is no mutated instance). */
    [[nodiscard]] float hp_multiplier(std::uint32_t difficulty) const;
    [[nodiscard]] float damage_multiplier(std::uint32_t difficulty) const;

    [[nodiscard]] nlohmann::json to_json() const;
    /** POST /admin/v1/mutators. */
    bool apply(const nlohmann::json& body, std::string& error);

private:
    bool save(std::string& error);
    [[nodiscard]] std::uint64_t period() const;

    World& m_world;
    std::filesystem::path m_path;
    std::string m_rotation{"weekly"};
    /** Empty: each mutable mode is active. */
    std::vector<std::string> m_activeModes;
    /** Overrides by lower-case mode: empty string means no override. */
    std::vector<std::pair<std::string, std::string>> m_elementalOverride;
    std::vector<std::pair<std::string, std::string>> m_promotionOverride;
    std::vector<std::pair<std::string, std::string>> m_curseOverride;
    std::string m_globalElemental;
    std::string m_globalPromotion;
    std::string m_globalCurse;
};

} // namespace soulwarden::backend::world

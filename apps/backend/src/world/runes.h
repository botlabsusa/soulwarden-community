#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

#include "gamedata/ability_data.h"
#include "world/entity.h"
#include "world/gear.h"
#include "world/ids.h"
#include "world/world_clock.h"

// The heart rune system (stage 1.3b + Phase 8A all 10 Heartrunes): the charge of the heart rune
// of a character and its activation across all 10 New World Heartrune families:
//   1. Detonate       (Ability_Rune_Detonate)
//   2. Bile Bomb      (Ability_Rune_BileBomb)
//   3. Cannon Blast   (Ability_Rune_CannonBlast)
//   4. Grasping Vines (Ability_Rune_GraspingVines)
//   5. Dark Ascent    (Ability_Rune_HereticsFall)
//   6. Stoneform      (Ability_Rune_StoneForm)
//   7. Fire Storm     (Ability_Rune_FireStorm)
//   8. The Devourer   (Ability_Rune_Sandworm)
//   9. Primal Fury    (Ability_Rune_BeastMode)
//  10. Phantom Blades (Ability_Rune_SpinningSwords)
// World thread only.

namespace soulwarden::backend::world {

class World;

enum class RuneFamily : std::uint8_t {
    none = 0,
    detonate,
    bileBomb,
    cannonBlast,
    graspingVines,
    hereticsFall,
    stoneForm,
    fireStorm,
    sandworm,
    beastMode,
    spinningSwords,
};

[[nodiscard]] const char* rune_family_text(RuneFamily family);

namespace rune_rules {
/** The largest charge (ChargeComponent of the player slice, m_initMax). The state has the percent of it. */
inline constexpr float kChargeMax = 60.0F;
/** The largest charge of one gain (the client setting heartgem-max-charge-per-gain, default 6.0). */
inline constexpr float kGainMost = 6.0F;
/** The 10 heartrune EquipAbility names in perk-data.json. */
inline constexpr const char* kDetonateAbility = "Ability_Rune_Detonate";
inline constexpr const char* kBileBombAbility = "Ability_Rune_BileBomb";
inline constexpr const char* kCannonBlastAbility = "Ability_Rune_CannonBlast";
inline constexpr const char* kGraspingVinesAbility = "Ability_Rune_GraspingVines";
inline constexpr const char* kHereticsFallAbility = "Ability_Rune_HereticsFall";
inline constexpr const char* kStoneFormAbility = "Ability_Rune_StoneForm";
inline constexpr const char* kFireStormAbility = "Ability_Rune_FireStorm";
inline constexpr const char* kSandwormAbility = "Ability_Rune_Sandworm";
inline constexpr const char* kBeastModeAbility = "Ability_Rune_BeastMode";
inline constexpr const char* kSpinningSwordsAbility = "Ability_Rune_SpinningSwords";

/** Detonate damage row, spell, base status, and variant perks. */
inline constexpr const char* kDetonateRow = "Rune_Detonate_AoE";
inline constexpr const char* kDetonateSpell = "Rune_Detonate_AoE";
inline constexpr const char* kDetonateStatus = "Rune_Detonate";
inline constexpr std::array<std::array<const char*, 2>, 3> kDetonateVariants = {{
    {"Heartgem_Rune_Detonate_Dominator", "Rune_Detonate_Dominator"},
    {"Heartgem_Rune_Detonate_Greater", "Rune_Detonate_Greater"},
    {"Heartgem_Rune_Detonate_Major", "Rune_Detonate_Major"},
}};

/** Stoneform Dominator end-status explosion spell and damage row. */
inline constexpr const char* kStoneFormDominatorSpell = "Rune_StoneForm_Dominator_AoE";
inline constexpr const char* kStoneFormDominatorRow = "Rune_StoneForm_Dominator_AoE";

/** Largest number of creatures hit by one rune effect (a limit of the cost, as ability_rules::kAreaMost). */
inline constexpr std::size_t kExplosionMost = 32;
} // namespace rune_rules

enum class RuneVerdict : std::uint8_t {
    /** The activation started (or BeastMode toggled off cleanly). */
    activated,
    /** The session is the owner of no entity. */
    noEntity,
    /** The backend has no perk data, no ability data, or no combat tables. */
    noData,
    /** The character is dead. */
    dead,
    /** The character has no heart rune, or a rune whose ability has no rule of this backend. */
    noRune,
    /** The charge is not full. */
    notFull,
    /** A status of an activation runs. */
    active,
};
inline constexpr std::size_t kRuneVerdictCount = 7;

/** @return A short text for a log line, for example "the charge is not full". */
[[nodiscard]] const char* rune_verdict_text(RuneVerdict verdict);

/** Counts of the rune system, for the log and for the tests. */
struct RuneCounts {
    std::array<std::uint64_t, kRuneVerdictCount> activations{};
    /** Charge gains, AoE/projectile/pulse triggers, hits landed, and cancelled activations (death, exit). */
    std::uint64_t gains{0};
    std::uint64_t explosions{0};
    std::uint64_t explosionHits{0};
    std::uint64_t cancelled{0};
    /** Phase 8A: Phantom Blades pulses executed and total non-Detonate rune hits. */
    std::uint64_t pulses{0};
};

class Runes {
public:
    explicit Runes(World& world) : m_world(world) {}

    /** A character gets charge (points, before the limit of one gain). Works for all 10 equipped Heartrunes. */
    void gain(Entity& character, float amount);
    /** A session gives the key of the heart rune (input bit 450). */
    RuneVerdict activate(SessionId session);
    /** The activation for a character in the world (also a command). */
    RuneVerdict activate_character(const std::string& characterId);
    /** World tick: drives timed pulsing Heartrunes (Phantom Blades 0.7 s pulses over 7 s). */
    void tick();
    /** A command sets the charge of a character (0 to 100 percent). @return False: the character is not in the world. */
    bool set_charge(const std::string& characterId, float percent);
    /** The world made the entity of a character: it gets the charge of the character. */
    void entered(Entity& character);
    /** The character leaves the world: the status of an activation ends with no explosion (finding F4). */
    void left(Entity& character);
    /** The status system ended the status of an activation before its time (a death, a leave): no explosion comes. */
    void activation_cancelled() {
        ++m_counts.cancelled;
    }
    /**
     * The CastSpell of a status of a character (world/statuses.h): handles Rune_Detonate_AoE and
     * Rune_StoneForm_Dominator_AoE. @return False for a spell that this system does not have.
     */
    bool status_spell(Entity& character, std::string_view spell, const StatusSource& source);
    /** @return The charge of a character in percent (0 to 100). */
    [[nodiscard]] float percent_of(const std::string& characterId) const;
    /** @return The equipped Heartrune family of a character (RuneFamily::none if none equipped). */
    [[nodiscard]] RuneFamily equipped_family(const Entity& character) const;

    [[nodiscard]] const RuneCounts& counts() const {
        return m_counts;
    }

private:
    struct EquippedRune {
        const ItemInstance* item{nullptr};
        const gamedata::WeaponRow* weapon{nullptr};
        RuneFamily family{RuneFamily::none};
    };

    struct PulseState {
        std::string itemId;
        std::uint32_t gearScore{500};
        std::string damageRow;
        float radius{4.0F};
        float height{5.0F};
        std::uint32_t pulsesLeft{0};
        WorldClock::time_point nextPulse{};
        std::chrono::milliseconds interval{700};
        std::uint64_t activation{0};
    };

    struct CharacterState {
        float charge{0.0F};
        std::optional<PulseState> pulse;
    };

    RuneVerdict counted(RuneVerdict verdict) {
        ++m_counts.activations[static_cast<std::size_t>(verdict)];
        return verdict;
    }
    /** @return The equipped Heartrune (item, weapon row, and family) of a character, or nullopt. */
    [[nodiscard]] std::optional<EquippedRune> equipped_rune(const Entity& character) const;
    /** @return True when the data has the whole chain from the Detonate activation status to the explosion. */
    [[nodiscard]] bool chain_complete(const Entity& character, const gamedata::StatusRow& status) const;
    /** Puts the charge into the entity and marks the charge state. */
    void publish(Entity& character, const CharacterState& state);
    /** Helper: checks if the character's gear perks contain a given ability id. */
    [[nodiscard]] bool has_perk_ability(const std::vector<GearPerk>& perks, std::string_view abilityId) const;
    /** Helper: applies a status effect by id to a target entity if the status row exists in ability data. */
    void apply_status_if_present(Entity& target, std::string_view statusId, const StatusSource& source, float overrideSeconds = -1.0F);
    /** Helper: strikes creatures in a cylinder around center with LoS check, applying optional on-hit statuses. */
    unsigned strike_area(Entity& caster, const EquippedRune& rune, const state::WorldPosition& center, float radius, float height,
                         std::string_view damageRowName, const char* label, const std::vector<std::string>& targetStatuses,
                         const StatusSource& source, float* totalDamageOut = nullptr);
    /** Helper: strikes creatures along a forward corridor from caster along character.look. */
    unsigned strike_corridor(Entity& caster, const EquippedRune& rune, float length, float halfWidth, float height,
                             std::string_view damageRowName, const char* label, const std::vector<std::string>& targetStatuses,
                             const StatusSource& source);
    /** Helper: picks an impact center forward along character.look (snapping to nearest LoS creature in range if any). */
    [[nodiscard]] state::WorldPosition forward_target_center(const Entity& caster, float maxRange, float coneHalfWidth) const;
    /** Detonate explosion (Rune_Detonate_AoE) and Stoneform Dominator explosion (Rune_StoneForm_Dominator_AoE). */
    void explode(Entity& character, std::string_view spellName, std::string_view rowName, const char* label);

    World& m_world;
    std::unordered_map<std::string, CharacterState> m_characters;
    std::uint64_t m_nextActivation{1};
    RuneCounts m_counts;
};

} // namespace soulwarden::backend::world

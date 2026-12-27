#pragma once

#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <string>

#include "world/entity.h"
#include "world/world_clock.h"

// Phase 5D: Player Grit, Blocking Stamina & Guard-Break. Transient state of each character (not in the database; schema stays v30).
// World thread only.
//
// Blocking. The client sends the block press (block_press_virtual, bit 484) and no verified hold/release bit exists, so a block press
// holds the block for kBlockHold (0.45 s) and each new press refreshes it. An attack press, a dodge, or a guard-break clears it.
// set_blocking() sets it explicitly (tests, and a future hold/release bit). While the character blocks, its stamina regenerates at
// blockRegenRate (10/s) instead of regenRate (33.33/s) (Stamina::regenerate).
//
// A blocked hit (Guard::resolve_incoming, from Health::creature_hit after the dodge immunity check): the character blocks, is not
// guard-broken, is not exhausted, and the attacker is in the front arc (dot of the facing and the direction to the attacker >= 0; front
// when the facing is not known). The stamina cost is kBlockStaminaBase (20) + kBlockStaminaPerDamage (0.1) x the damage, at most
// kBlockStaminaMax (50). A shield in the off hand of the weapon set takes all HP damage (blockDamageReduction 1.0); a weapon block takes
// 75 percent of it (blockDamageReduction 0.75, 25 percent of the HP damage stays). The stamina goes through Stamina::change. When it
// reaches 0, the character is guard-broken: the block ends, the character is winded and exhausted (Stamina::change), and for
// kGuardBreakTime (2 s) it cannot block and starts no attack and no ability.
//
// Grit. has_grit() is true in the grit window of a grit weapon action and while a status of the category Grit or UnInterruptible+Grit is
// on the character. The window starts when a new attack visit starts whose fragment has a grit node use (weapon-actions.json nodeUses,
// use "grit") that the character has: Con_Bonus_300_1 with constitution >= 300, or a learned node / perk of its rules. The window lasts
// the length of the fragment (kGritFallbackWindow when the length is not known). A hit on a character with grit does not interrupt its
// interaction, costs kGritStaminaCost (10) stamina, and breaks the grit when the stamina reaches 0 (no grit until the stamina is full
// again).

namespace soulwarden::backend::world {

class World;

namespace guard_rules {
inline constexpr std::chrono::milliseconds kBlockHold{450};
inline constexpr float kGuardBreakTime = 2.0F;
inline constexpr float kBlockStaminaBase = 20.0F;
inline constexpr float kBlockStaminaPerDamage = 0.1F;
inline constexpr float kBlockStaminaMax = 50.0F;
inline constexpr float kShieldReduction = 1.0F;
inline constexpr float kWeaponReduction = 0.75F;
inline constexpr float kGritStaminaCost = 10.0F;
inline constexpr float kGritFallbackWindow = 1.0F;
inline constexpr std::uint32_t kConstitutionGrit = 300;
} // namespace guard_rules

struct GuardHit {
    /** The HP damage that stays after the block. */
    float damage{0.0F};
    bool blocked{false};
    bool guardBroken{false};
    bool grit{false};
    bool gritBroken{false};
    /** False when grit kept the action of the character (the interaction is not ended by the hit). */
    bool interrupts{true};
    float staminaCost{0.0F};
};

class Guard {
public:
    explicit Guard(World& world) : m_world(world) {}

    /** One input step of the character: a block press refreshes the block; an attack press or a dodge ends it. */
    void note_input(Entity& character, bool blockPress, bool attackPress, bool dodge, WorldClock::time_point now);
    /** Sets or clears the block explicitly. A guard-broken or exhausted character cannot start a block. */
    void set_blocking(const std::string& characterId, bool blocking, WorldClock::time_point now);
    [[nodiscard]] bool is_blocking(const std::string& characterId, WorldClock::time_point now) const;
    [[nodiscard]] bool guard_broken(const std::string& characterId, WorldClock::time_point now) const;
    [[nodiscard]] bool is_guard_broken(const std::string& characterId, WorldClock::time_point now) const {
        return guard_broken(characterId, now);
    }
    /** False while the guard-break lockout runs: the character starts no attack and no ability. */
    [[nodiscard]] bool attacks_allowed(const std::string& characterId, WorldClock::time_point now) const;

    /** A new attack visit of the character started: starts the grit window when the fragment is a grit action of the character. */
    void attack_started(Entity& character);
    /** Starts a grit window of `seconds` explicitly (tests). */
    void begin_grit(const std::string& characterId, float seconds, WorldClock::time_point now);
    [[nodiscard]] bool has_grit(const Entity& character, WorldClock::time_point now) const;
    [[nodiscard]] bool has_grit(const std::string& characterId, WorldClock::time_point now) const;
    /** @return True when a shield is in the off hand of the weapon set of the character. */
    [[nodiscard]] bool shield_equipped(const Entity& character) const;

    /** Resolves one creature hit on a player: block, guard-break, grit. @return The HP damage that stays. */
    GuardHit resolve_incoming(Entity& target, const Entity& attacker, float damage, WorldClock::time_point now);

    /** The character left the world: its state is forgotten. */
    void removed(const std::string& characterId);

private:
    struct State {
        bool blocking{false};
        WorldClock::time_point blockExpiresAt{};
        std::optional<WorldClock::time_point> guardBrokenUntil;
        std::optional<WorldClock::time_point> gritUntil;
        /** The grit broke at 0 stamina: no grit until the stamina is full again. */
        bool gritBroken{false};
        std::uint32_t lastVisit{0};
    };
    [[nodiscard]] bool blocking(const State& state, WorldClock::time_point now) const;
    [[nodiscard]] bool front_arc(const Entity& target, const Entity& attacker) const;

    World& m_world;
    std::map<std::string, State> m_states;
};

} // namespace soulwarden::backend::world

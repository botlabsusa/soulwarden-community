#pragma once

#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "state/store.h"
#include "world/ids.h"
#include "world/world_clock.h"

// Phase 6A: the solo puzzle chains and solo latches of the expeditions, one state for each instance.
//
// The framework is a list of steps for each expedition (PuzzleStep). A step is done by an action of a member: the step with the id of the
// action, when each step it needs is done. A step of the kind latch is a set of pads (the glyph pads of a portal seal): a pad that a member
// steps on or activates stays latched for the current seal, so one player latches the pads of a multi-pad lock one after the other. A step
// of the kind timer runs for a time (the survival trial) and is done at its end. A step of the kind boss is done by the kill of its boss.
// Phase 6B (the 7 remaining expeditions) adds its expeditions as more step tables in expedition_puzzles.cpp.
//
// The live client has no server objects for the puzzle objects of these levels (the mode objects of the level set are not interaction
// objects of the backend). A member near the place of a puzzle object does its action (Instances::tick calls tick()). The tests and the
// admin tools call action() directly.

namespace soulwarden::backend::world {

class World;
struct Entity;
struct Instance;

enum class PuzzleStepKind : std::uint8_t {
    action,
    latch,
    timer,
    boss,
};

struct PuzzlePad {
    std::string id;
    state::WorldPosition position;
};

struct PuzzleStep {
    std::string id;
    std::string name;
    PuzzleStepKind kind{PuzzleStepKind::action};
    /** The steps that are done before this step can be done. */
    std::vector<std::string> needs;
    /** The places of the object of the step (a member near one of them does the action). Empty: no place. */
    std::vector<state::WorldPosition> places;
    float radius{5.0F};
    /** latch: the pads of the lock, and the number of pads that the lock needs. */
    std::vector<PuzzlePad> pads;
    std::uint32_t padsNeeded{0};
    /** timer: the time of the step in seconds. */
    float seconds{0.0F};
    /** boss: the id of the boss encounter (boss-encounters.json). */
    std::string boss;
    /** The kind of the wave that the step spawns (a creature kind of the level set), and the wave size for a group and for one player. */
    std::string waveKind;
    std::uint32_t waveGroup{0};
    std::uint32_t waveSolo{0};
    /** The number of waves of a timer step (tree defense, survival trial) for a group and for one player. */
    std::uint32_t wavesGroup{0};
    std::uint32_t wavesSolo{0};
};

/** The End of Life channel of Alluvium Marl (Garden of Genesis): the stagger bar at 66% and 33% of its health. */
struct EndOfLifeState {
    EntityId boss{0};
    float lastHealth{-1.0F};
    float healthMax{0.0F};
    bool threshold66{false};
    bool threshold33{false};
    bool active{false};
    float stagger{0.0F};
    float threshold{0.0F};
    WorldClock::time_point ends{};
    std::uint32_t started{0};
    std::uint32_t broken{0};
    std::uint32_t failed{0};
};

struct CarriedFlame {
    bool carried{false};
    bool dropped{false};
    state::WorldPosition dropPlace;
    std::optional<WorldClock::time_point> foughtAt;
    bool interacting{false};
};

/**
 * Phase 6C: the state of one Catacombs run (Catacombs, level nw_catacomb_00, level 65, 1-3 players). The run has a timer of 30 minutes.
 * A cleared room or a boss kill raises the depth (roomClearedCount) and the reward multiplier, and gives Splintered Souls (the cursed
 * currency of the run). A voluntary extraction (the action "extract" or the extraction portal) banks the Splintered Souls and pays the
 * SoloTuning-scaled coin and experience of the run. The end of the timer of a run that was not extracted forfeits the unbanked Splintered
 * Souls and pays a reduced consolation (a quarter).
 */
struct CatacombsRunState {
    bool active{false};
    WorldClock::time_point started{};
    WorldClock::time_point ends{};
    float durationSeconds{1800.0F};
    /** The Splintered Souls of the run that are not banked yet. */
    std::uint32_t splinteredSouls{0};
    /** The Splintered Souls banked by an extraction or a completion. */
    std::uint32_t bankedSouls{0};
    std::uint32_t roomsCleared{0};
    std::uint32_t bossesKilled{0};
    /** The depth of the run: the cleared rooms and the killed bosses. */
    std::uint32_t roomClearedCount{0};
    /** 1 + the depth. */
    std::uint32_t threatTier{1};
    /** 1 + 0.25 for each step of the depth. */
    float rewardMultiplier{1.0F};
    bool extracted{false};
    bool timerExpired{false};
    /** The run ended: extracted, completed, or the timer ended. */
    bool ended{false};
    std::uint64_t coinPaid{0};
    std::uint32_t xpPaid{0};
};

struct ExpeditionPuzzleState {
    /** The key of the expedition ("genesis", "lazarus"), empty for an instance without puzzle steps. */
    std::string expedition;
    std::set<std::string> done;
    /** latch steps: the latched pads of the current lock. */
    std::map<std::string, std::set<std::string>> latched;
    /** timer steps that run: their end, and the waves spawned. */
    std::map<std::string, WorldClock::time_point> timers;
    std::map<std::string, std::uint32_t> waves;
    /** The creatures of the waves of this instance. */
    std::set<EntityId> waveCreatures;
    /** The boss kills that came before their steps were ready: credited when the steps are done. */
    std::set<std::string> pendingBosses;
    std::map<std::string, CarriedFlame> flames;
    EndOfLifeState endOfLife;
    /** Cilla: true while she is in Magic mode (after an orb). */
    bool cillaMagic{false};
    std::uint32_t cillaOrbs{0};
    /** The Blighted Greenskeeper: a member took cover behind a boulder before the Vile Blast. */
    bool boulderCover{false};
    /** Phase 6B (Empyrean Forge): stepping on the symbol platform latches symbol visibility for a solo player. */
    bool latchedSymbolVisible{false};
    /** Phase 6B (Glacial Tarn): 3-platform / 2-door solo-latch count (doors latched permanently open). */
    std::uint32_t latchedDoorsOpen{0};
    /** Phase 6B (Glacial Tarn): Empyrean Flame buff active for ice vents. */
    bool empyreanFlameActive{false};
    /** Phase 6B (Savage Divide): solo orb carry without soft-locking combat, plus Madhu secret rock. */
    bool carriedOrb{false};
    bool orbSetDown{false};
    bool madhuSecretFound{false};
    /** Phase 6B (The Ennead): Anpu & Heru duo solo-friendly sync window (120 s solo, 15 s group). */
    std::string duoFirstBoss;
    std::optional<WorldClock::time_point> duoFirstKillAt;
    float duoWindowSeconds{0.0F};
    bool duoSynced{false};
    std::uint32_t actions{0};
    /** Phase 6C (Catacombs, nw_catacomb_00): the run of the 1-3 player mode. */
    CatacombsRunState catacombs;
};

struct PuzzleActionResult {
    bool accepted{false};
    std::string step;
    std::string reason;
};

class ExpeditionPuzzles {
public:
    explicit ExpeditionPuzzles(World& world) : m_world(world) {}

    /** Instances::start_content: gives the instance the steps of its expedition (by its level). */
    void start(Instance& instance);
    /** Instances::tick: the places of the puzzle objects, the timers, the flame carry, and the End of Life stagger. */
    void tick(Instance& instance);
    /**
     * Instances::creature_died, before the boss rewards: records the kill of a boss step.
     * @return False when the kill of this boss is not credited yet (its steps or its earlier bosses are not done): no reward, no completion.
     */
    [[nodiscard]] bool boss_died(Instance& instance, const std::string& bossId);
    /** After a boss kill was credited: credits the pending kills whose steps are done now. @return The boss ids credited now. */
    [[nodiscard]] std::vector<std::string> take_ready_bosses(Instance& instance);
    /** Alluvium Marl health sample (tick): End of Life at 66% and 33%, solo-scaled stagger threshold. */
    void observe_marl(Instance& instance, EntityId boss, float health, float healthMax, bool dead);

    /** A member does an action (a step id, "glyph:<pad>", "flame_drop", "boulder_cover", "cill_orb"...). */
    PuzzleActionResult action(Instance& instance, const std::string& characterId, std::string_view action);

    [[nodiscard]] static bool has_steps(std::string_view level);
    [[nodiscard]] static const std::vector<PuzzleStep>& steps_of(std::string_view expedition);
    [[nodiscard]] static bool step_done(const ExpeditionPuzzleState& state, std::string_view step);

    /**
     * Phase 6C: banks the Splintered Souls of a Catacombs run and pays each member the SoloTuning-scaled coin and experience of the run
     * (a consolation: a quarter), and ends the run. False when the instance is no Catacombs run or the run ended before.
     */
    bool catacombs_extract(Instance& instance, bool consolation);
    /** Phase 6C: a credited Catacombs boss kill: Splintered Souls, depth, threat tier, and reward multiplier. */
    void catacombs_boss_killed(Instance& instance);

private:
    World& m_world;
};

} // namespace soulwarden::backend::world

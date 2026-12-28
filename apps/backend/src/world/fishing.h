#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>

#include "gamedata/fishing_data.h"
#include "state/store.h"
#include "world/entity.h"

namespace soulwarden::backend::world {

class World;

/** Fishing minigame state machine matching New World FishingComponent transitions. */
enum class FishingPhase : std::uint16_t {
    none = 0,
    equipped = 1,
    baitBoxOpen = 2,
    casting = 3,
    waitingForBite = 4,
    biteWindow = 5,
    hooked = 6,
    reeling = 7,
    caught = 8,
};

[[nodiscard]] const char* fishing_phase_text(FishingPhase phase);

enum class FishingError {
    none,
    noData,
    notInStance,
    unknownBait,
    baitNotInBag,
    invalidState,
    noCatchablePool,
    inventoryFailed,
};

[[nodiscard]] const char* fishing_error_text(FishingError error);

struct FishingSessionState {
    FishingPhase phase{FishingPhase::none};
    bool baitBoxOpen{false};
    std::string equippedBaitId;
    std::uint32_t equippedBaitCrc{0};
    state::WorldPosition bobberPosition{};
    std::string waterTypeId{"FreshWater_Shallow"};
    std::uint32_t waterTypeCrc{0};
    float castDistanceMeters{0.0F};
    /** Phase 14B: true when the active cast targets a fishing hotspot (TaskFishingHotspotAny). */
    bool inHotspot{false};
    std::string pendingCatchableId;
    std::uint32_t pendingCatchableCrc{0};
    std::string pendingBehaviorId{"Lazy"};
    std::uint32_t pendingBehaviorCrc{0};
    float pendingWeightLbs{0.0F};
    float pendingLengthIn{0.0F};
    std::uint64_t totalCatches{0};
    std::unordered_map<std::string, float> personalBestLbs;
};

struct FishingBaitResult {
    FishingError error{FishingError::none};
    std::string baitId;
    std::uint32_t baitCrc{0};
    std::string category;
    [[nodiscard]] bool ok() const { return error == FishingError::none; }
};

struct FishingCastResult {
    FishingError error{FishingError::none};
    state::WorldPosition bobberPosition{};
    std::string waterTypeId;
    std::uint32_t waterTypeCrc{0};
    float castDistanceMeters{0.0F};
    float nibbleWaitSec{12.0F};
    [[nodiscard]] bool ok() const { return error == FishingError::none; }
};

struct FishingHookResult {
    FishingError error{FishingError::none};
    std::string catchableId;
    std::uint32_t catchableCrc{0};
    std::string behaviorId;
    std::uint32_t behaviorCrc{0};
    float weightLbs{0.0F};
    float lengthIn{0.0F};
    std::uint64_t fishingXpAwarded{0};
    std::uint64_t characterXpAwarded{0};
    [[nodiscard]] bool ok() const { return error == FishingError::none; }
};

struct FishingCatchResult {
    FishingError error{FishingError::none};
    std::string catchableId;
    std::uint32_t catchableCrc{0};
    std::string behaviorId;
    std::uint32_t behaviorCrc{0};
    float weightLbs{0.0F};
    float lengthIn{0.0F};
    bool isPersonalBest{false};
    bool baitConsumed{false};
    std::string consumedBaitId;
    std::uint64_t fishingXpAwarded{0};
    std::uint64_t characterXpAwarded{0};
    std::uint64_t territoryStandingAwarded{0};
    [[nodiscard]] bool ok() const { return error == FishingError::none; }
};

/** Phase 3D: Fishing Minigame system (world thread only). */
class Fishing {
public:
    Fishing(World& world, state::Store& store, const gamedata::FishingData* data);

    [[nodiscard]] const gamedata::FishingData* data() const { return m_data; }

    void entered(Entity& character);
    void left(const std::string& characterId);

    [[nodiscard]] const FishingSessionState* session(const std::string& characterId) const;

    /** Enter / exit [F3] fishing stance. */
    FishingError enter_stance(Entity& character);
    void exit_stance(Entity& character);

    /** Open / close [R] EQUIP BAIT menu. */
    FishingError open_bait_box(Entity& character);
    void close_bait_box(Entity& character);

    /** Equip or change bait by ID or CRC (crc == 0 or empty id unequips bait). */
    FishingBaitResult apply_bait_by_crc(Entity& character, std::uint32_t baitCrc);
    FishingBaitResult apply_bait(Entity& character, std::string_view baitId);

    /** Cast bobber into water; resolves water type & depth and starts bite wait. */
    FishingCastResult cast(Entity& character,
                           state::WorldPosition bobberPosition,
                           float castDistanceMeters,
                           std::string_view waterTypeOverride = {});

    /** Open the bite window (or transition directly from waitingForBite). */
    FishingError trigger_bite(Entity& character);

    /** Hook fish on [Left Mouse Button] during bite window -> awards immediate +20 Fishing XP (scaled) & rolls catch data. */
    FishingHookResult hook(Entity& character);

    /** Enter reeling tension state. */
    FishingError start_reeling(Entity& character);

    /** Complete catch: consumes 1 bait if equipped, grants fish item to bag, awards Fishing XP, Char XP, and Territory Standing. */
    FishingCatchResult complete_catch(Entity& character, std::uint16_t territoryOverride = 0);

    /** Cancel/fail an active cast or reel cleanly (returns to equipped stance). */
    void cancel_cast(Entity& character);

    /** Handle client FishingComponentServerFacet_OnFishingStateReceived (RPC 5339). */
    FishingError handle_client_state(Entity& character,
                                     std::uint16_t clientState,
                                     FishingCastResult* outCast = nullptr,
                                     FishingHookResult* outHook = nullptr,
                                     FishingCatchResult* outCatch = nullptr);

private:
    FishingSessionState& ensure_session(const std::string& characterId);
    const gamedata::FishingCatchableRow* roll_catchable(const FishingSessionState& state,
                                                        const gamedata::FishingWaterRow* water,
                                                        const gamedata::FishingBaitRow* bait);

    World& m_world;
    state::Store& m_store;
    const gamedata::FishingData* m_data{nullptr};
    std::unordered_map<std::string, FishingSessionState> m_sessions;
};

} // namespace soulwarden::backend::world

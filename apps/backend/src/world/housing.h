#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "gamedata/housing_data.h"
#include "state/store.h"
#include "world/entity.h"

namespace soulwarden::backend::world {

class World;

enum class HousingError : std::uint8_t {
    none,
    noData,
    invalidTier,
    maxHousesOwned,
    alreadyOwnsPlot,
    alreadyOwnsInTerritory,
    notEnoughCoin,
    houseNotFound,
    unknownItem,
    notInBag,
    itemCapReached,
    trophyCapReached,
    duplicateTrophyType,
    storageCapReached,
    placedItemNotFound,
    recallOnCooldown,
    bagFull,
    storeFailed,
    /** Phase 5E: the Azoth balance is below the cost of a recall cooldown reset (10 to 50 Azoth). */
    notEnoughAzoth,
};

[[nodiscard]] const char* housing_error_text(HousingError error);

struct BuyHouseResult {
    HousingError error{HousingError::none};
    state::HouseRow house;
    std::uint64_t coinSpent{0};
    bool firstHouseDiscount{false};

    [[nodiscard]] bool ok() const { return error == HousingError::none; }
};

struct PayUpkeepResult {
    HousingError error{HousingError::none};
    std::uint64_t houseId{0};
    std::uint64_t coinSpent{0};
    std::uint64_t upkeepPaidUntilNs{0};

    [[nodiscard]] bool ok() const { return error == HousingError::none; }
};

struct RecallHouseResult {
    HousingError error{HousingError::none};
    std::uint64_t houseId{0};
    state::WorldPosition destination{};
    std::uint64_t cooldownUntilNs{0};
    bool freeSoloRecall{false};

    [[nodiscard]] bool ok() const { return error == HousingError::none; }
};

struct PlaceHouseItemResult {
    HousingError error{HousingError::none};
    state::HouseItemRow item;
    std::size_t activeTrophyBuffCount{0};

    [[nodiscard]] bool ok() const { return error == HousingError::none; }
};

struct RemoveHouseItemResult {
    HousingError error{HousingError::none};
    std::uint64_t instanceId{0};
    std::string itemId;
    std::size_t activeTrophyBuffCount{0};

    [[nodiscard]] bool ok() const { return error == HousingError::none; }
};

struct HousingCounts {
    std::uint64_t housesBought{0};
    std::uint64_t housesAbandoned{0};
    std::uint64_t upkeepsPaid{0};
    std::uint64_t recalls{0};
    std::uint64_t cooldownResets{0};
    /** Phase 5E: the Azoth paid for recall cooldown resets. */
    std::uint64_t resetAzothPaid{0};
    std::uint64_t itemsPlaced{0};
    std::uint64_t itemsMoved{0};
    std::uint64_t itemsRemoved{0};
    std::uint64_t trophyRecomputes{0};
};

/**
 * Phase 3C: Player Housing, Recall to House & Trophy Buffs.
 *
 * Manages up to 3 owned houses per character across settlements, 5-day upkeep cycles,
 * Recall to House teleports with cooldown (honoring Phase 2 freeFastTravelAndRespec),
 * decoration placement/move/removal with house item caps and 5-trophy-per-house limits
 * (1 per trophy bonus group per house), and live Statuses trophy buff application.
 */
class Housing {
public:
    static constexpr std::size_t kMaxHousesPerCharacter = 3;
    static constexpr std::uint32_t kDefaultMaxTrophiesPerHouse = 5;
    static constexpr std::uint64_t kUpkeepPeriodSeconds = 5ULL * 24ULL * 3600ULL;

    Housing(World& world, state::Store& store, const gamedata::HousingData* data);

    [[nodiscard]] const gamedata::HousingData* data() const { return m_data; }
    [[nodiscard]] const HousingCounts& counts() const { return m_counts; }

    /** Loads owned houses and placed furniture from SQLite and applies active trophy buffs. */
    void entered(Entity& character);

    /** Purchases a house on a plot (50% first-house discount if character owns 0 houses). */
    BuyHouseResult buy_house(Entity& character, const std::string& plotId, std::uint32_t territoryId,
                             const std::string& territoryName, std::uint32_t tier, state::WorldPosition position);

    /** Abandons an owned house and deletes its placed items (returning items to bag best-effort). */
    HousingError abandon_house(Entity& character, std::uint64_t houseId);

    /** Marks the character as currently inside an owned house (0 = none), spawning/syncing the HouseData entity. */
    HousingError enter_house(Entity& character, std::uint64_t houseId);
    void exit_house(Entity& character);
    /** Phase 21G part B: despawns any active HouseData entity when the character disconnects. */
    void on_disconnect(Entity& character);

    /** @return Upkeep coin cents due for the given house (0 if unknown). */
    [[nodiscard]] std::uint64_t taxes_due(const Entity& character, std::uint64_t houseId) const;

    /** Pays 5-day upkeep for an owned house and reactivates its trophy buffs if previously expired. */
    PayUpkeepResult pay_upkeep(Entity& character, std::uint64_t houseId);

    /** Teleports the character to their owned house (respects cooldown unless freeFastTravelAndRespec). */
    RecallHouseResult recall_to_house(Entity& character, std::uint64_t houseId);

    /**
     * Resets Recall to House cooldown for an owned house. Phase 5E: while a cooldown is active and freeFastTravelAndRespec is off,
     * the reset costs clamp(round(10 + 40 * remaining / full cooldown), 10, 50) Azoth; notEnoughAzoth when the balance is below it.
     */
    HousingError reset_recall_cooldown(Entity& character, std::uint64_t houseId);

    /** Places a housing item from the character's bag into an owned house (atomic SQLite write). */
    PlaceHouseItemResult place_item(Entity& character, std::uint64_t houseId, std::string_view itemId,
                                    float posX, float posY, float posZ,
                                    float rotX, float rotY, float rotZ, float rotW);

    /** Places a housing item by bag slot index (for wire RPC 3277 PlaceNewItem). */
    PlaceHouseItemResult place_item_from_slot(Entity& character, std::uint64_t houseId, std::uint32_t bagSlot,
                                              float posX, float posY, float posZ,
                                              float rotX, float rotY, float rotZ, float rotW);

    /** Moves an already-placed housing item to a new position/rotation. */
    HousingError move_item(Entity& character, std::uint64_t houseId, std::uint64_t instanceId,
                           float posX, float posY, float posZ,
                           float rotX, float rotY, float rotZ, float rotW);

    /** Removes a placed item from a house and returns it to the character's bag (atomic SQLite write). */
    RemoveHouseItemResult remove_item(Entity& character, std::uint64_t houseId, std::uint64_t instanceId);

    /** Removes all placed items from an owned house and returns them to the character's bag. */
    HousingError remove_all_furniture(Entity& character, std::uint64_t houseId);

    /** Recomputes active trophy status effects across all owned houses whose upkeep is current. */
    std::size_t recompute_trophy_buffs(Entity& character);

    /** Resolves a house by explicit houseId, or falls back to character.enteredHouseId / first owned house. */
    [[nodiscard]] const state::HouseRow* resolve_house(const Entity& character, std::uint64_t houseId) const;
    [[nodiscard]] const state::HouseRow* resolve_house_by_plot(const Entity& character, std::string_view plotKey) const;
    [[nodiscard]] bool upkeep_active(const state::HouseRow& house) const;
    [[nodiscard]] std::uint64_t now_ns() const;

private:
    state::HouseRow* find_house_mut(Entity& character, std::uint64_t houseId);
    void sync_house_data_entity(Entity& character);
    void despawn_house_data_entity(Entity& character);

    World& m_world;
    state::Store& m_store;
    const gamedata::HousingData* m_data{nullptr};
    HousingCounts m_counts;
};

} // namespace soulwarden::backend::world


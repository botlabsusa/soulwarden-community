#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <nlohmann/json.hpp>

#include "gamedata/housing_data.h"
#include "gamedata/interaction_data.h"
#include "gamedata/item_catalog.h"
#include "state/store.h"
#include "world/entity.h"
#include "world/interactions.h"

namespace soulwarden::backend::world {

class World;

/** Base storage shed weight capacity per settlement in tenths (10000 = 1,000.0 lbs). */
inline constexpr std::uint64_t kBaseStorageWeightTenths = 10000;
/** Maximum unique stack slots per settlement storage shed. */
inline constexpr std::uint32_t kMaxStorageSlots = 500;
/** Sync reason sent on slot 76 after 1512 UpdateStorageSession (spec: 47). */
inline constexpr std::uint8_t kSyncStorageSessionSwitch = 47;

struct SettlementInfo {
    std::uint32_t id{0};
    const char* name{""};
    const char* slug{""};
};

enum class StorageError : std::uint8_t {
    none = 0,
    unknownCharacter,
    unknownSettlement,
    sameSettlement,
    badSlot,
    emptySlot,
    itemLocked,
    itemProtected,
    badQuantity,
    notFound,
    weightLimitExceeded,
    shedFull,
    bagFull,
    unknownItem,
    storeFailed,
};

[[nodiscard]] const char* storage_error_text(StorageError error);

struct StorageOpResult {
    StorageError error{StorageError::none};
    state::StorageItemRow item{};
    std::uint64_t currentWeightTenths{0};
    std::uint64_t maxWeightTenths{kBaseStorageWeightTenths};

    [[nodiscard]] bool ok() const { return error == StorageError::none; }
};

struct StorageShedSummary {
    std::uint32_t settlementId{0};
    std::string settlementName;
    std::uint64_t baseWeightTenths{kBaseStorageWeightTenths};
    std::uint64_t housingChestBonusTenths{0};
    std::uint64_t maxWeightTenths{kBaseStorageWeightTenths};
    std::uint64_t currentWeightTenths{0};
    std::vector<state::StorageItemRow> items;
};

/**
 * Phase 4A: Global Cross-Town Storage Shed with SQLite persistence (schema v24)
 * and Phase 3C housing storage chest capacity bonuses.
 */
struct OpenShedSession {
    std::array<std::uint8_t, 16> actor{};
    std::uint32_t settlementId{12};
    std::uint8_t syncReason{sync::kContainerTransfer};
};

struct StorageTakeAllResult {
    StorageError error{StorageError::none};
    std::uint32_t moved{0};
    std::uint32_t left{0};

    [[nodiscard]] bool ok() const { return error == StorageError::none; }
};

class StorageShed {
public:
    StorageShed(World& world,
                state::Store& store,
                const gamedata::ItemCatalog* itemCatalog,
                const gamedata::HousingData* housingData);
    ~StorageShed();

    [[nodiscard]] static const std::vector<SettlementInfo>& settlements();
    [[nodiscard]] static const SettlementInfo* find_settlement(std::uint32_t settlementId);
    [[nodiscard]] static const SettlementInfo* find_settlement_by_name(std::string_view nameOrId);

    [[nodiscard]] std::uint64_t item_weight_tenths(std::string_view itemId, std::uint32_t quantity) const;
    [[nodiscard]] std::uint64_t housing_chest_bonus_tenths(const std::string& characterId, std::uint32_t settlementId) const;
    [[nodiscard]] std::uint64_t max_weight_tenths(const std::string& characterId, std::uint32_t settlementId) const;
    [[nodiscard]] std::uint64_t current_weight_tenths(const std::string& characterId, std::uint32_t settlementId) const;

    [[nodiscard]] StorageShedSummary shed_summary(const std::string& characterId,
                                                  std::uint32_t settlementId,
                                                  std::string_view sortMode = "slot") const;
    [[nodiscard]] std::vector<StorageShedSummary> all_sheds_summary(const std::string& characterId) const;
    [[nodiscard]] std::vector<state::StorageItemRow> search(const std::string& characterId, std::string_view query) const;
    /** Phase 21N: total quantity of itemId held across all settlement storage sheds of characterId. */
    [[nodiscard]] std::uint64_t count_item(const std::string& characterId, std::string_view itemId) const;
    /** Phase 21N: deducts crafting ingredients across settlement storage sheds (caller holds Store::Batch). */
    [[nodiscard]] bool consume_for_craft(const std::string& characterId,
                                         const std::vector<std::pair<std::string, std::uint32_t>>& items);

    /** Atomically moves an item (or partial stack) from the player's bag into a settlement's Storage Shed. */
    [[nodiscard]] StorageOpResult deposit(const std::string& characterId,
                                          std::uint32_t settlementId,
                                          std::uint32_t bagSlot,
                                          std::optional<std::uint32_t> quantity = std::nullopt);

    /** Atomically moves an item (or partial stack) from a Storage Shed back into the player's bag. */
    [[nodiscard]] StorageOpResult withdraw(const std::string& characterId,
                                           std::uint64_t storageItemId,
                                           std::optional<std::uint32_t> quantity = std::nullopt);

    /** Atomically transfers an item directly between ANY two settlements' Storage Sheds (free in solo mode). */
    [[nodiscard]] StorageOpResult transfer(const std::string& characterId,
                                           std::uint64_t storageItemId,
                                           std::uint32_t targetSettlementId,
                                           std::optional<std::uint32_t> quantity = std::nullopt);

    /** Inserts an item directly into a settlement's Storage Shed (used as overflow fallback on order cancel). */
    [[nodiscard]] StorageOpResult deposit_direct(const std::string& characterId,
                                                 std::uint32_t settlementId,
                                                 const std::string& itemId,
                                                 std::uint32_t quantity,
                                                 std::uint32_t gearScore = 0,
                                                 const std::string& perks = {},
                                                 bool enforceWeight = true);

    [[nodiscard]] nlohmann::json summary_to_json(const StorageShedSummary& summary) const;

    // Phase 20N: native in-game storage window (action 26, slot 76 type 1755, slot 77 type 2938, 387/1512, 2801/2942/2939).
    /** Deterministic, stable 16-byte instance id derived from StorageItemRow::storageItemId (no DB schema change). */
    [[nodiscard]] static InstanceId instance_id_for_row(std::uint64_t storageItemId);
    /** Reverses instance_id_for_row; returns nullopt if the tag does not match or id is 0. */
    [[nodiscard]] static std::optional<std::uint64_t> row_id_from_instance(const InstanceId& instance);

    /** Maps a storage interaction object (kind storage) to its settlement id (2..17) via PoiData territory polygons. */
    [[nodiscard]] std::optional<std::uint32_t> settlement_for_object(const gamedata::InteractionObject& object) const;
    /** Maps a 16-byte storage id (shed actor: 8 bytes + 8 zero bytes) to its settlement id (2..17). */
    [[nodiscard]] std::optional<std::uint32_t> settlement_for_storage_actor(const std::array<std::uint8_t, 16>& actor) const;

    [[nodiscard]] bool has_open_shed(const std::string& characterId) const;
    [[nodiscard]] std::optional<OpenShedSession> open_shed(const std::string& characterId) const;
    /** Called by LootBags::refresh so loot-bag updates do not drop an active shed's 2938 key. */
    void append_replicated_keys(const std::string& characterId, std::vector<StorageKey>& keys) const;

    /** Wire 387 SetReplicateStorage: replicates one settlement's items, weight, and slot count in slot 77 (2938). */
    bool set_replicate_storage(const std::string& characterId, const std::array<std::uint8_t, 16>& storageId);
    /** Wire 1512 UpdateStorageSession: switches the open shed session to another settlement and updates slot 76 + 77. */
    bool update_storage_session(const std::string& characterId, const std::array<std::uint8_t, 16>& storageId);
    /** Wire 2801 GiveItem while a shed is open: deposits by bag item instance id into the open settlement. */
    [[nodiscard]] StorageOpResult deposit_by_instance(const std::string& characterId,
                                                      const InstanceId& instance,
                                                      std::uint32_t quantity);
    /** Wire 2942 TakeItem while a shed is open: withdraws by storage row instance id from the open settlement. */
    [[nodiscard]] StorageOpResult withdraw_by_instance(const std::string& characterId,
                                                       const InstanceId& instance,
                                                       std::uint32_t quantity);
    /** Wire 2939 TakeAllItems while a shed is open: withdraws as many stacks as fit into the player's bag. */
    [[nodiscard]] StorageTakeAllResult take_all_open(const std::string& characterId);

    /** InteractionHandler callbacks for InteractionKind::storage + OpenStorageOption (action 26). */
    [[nodiscard]] InteractionVerdict begin_interaction(Entity& character, const InteractionContext& context);
    void started_interaction(Entity& character, const InteractionContext& context);
    void ended_interaction(Entity& character, const InteractionContext& context, InteractionEnd cause);

private:
    [[nodiscard]] std::uint32_t max_stack_for(std::string_view itemId) const;
    [[nodiscard]] std::uint32_t needed_new_slots(const std::vector<state::StorageItemRow>& existing,
                                                 const std::string& itemId,
                                                 std::uint32_t quantity,
                                                 std::uint32_t gearScore,
                                                 const std::string& perks) const;
    [[nodiscard]] bool add_to_shed_rows(const std::string& characterId,
                                        std::uint32_t settlementId,
                                        const std::string& itemId,
                                        std::uint32_t quantity,
                                        std::uint32_t gearScore,
                                        const std::string& perks,
                                        state::StorageItemRow& outRow);
    [[nodiscard]] ItemInstance row_to_item_instance(const state::StorageItemRow& row) const;
    [[nodiscard]] std::vector<ItemInstance> build_shed_items(const std::string& characterId, std::uint32_t settlementId) const;
    void set_panel(Entity& character, std::uint32_t settlementId, std::uint8_t syncReason);
    void clear_panel(Entity& character);
    void replicate_storage(Entity& character, const std::array<std::uint8_t, 16>& actor, std::uint32_t settlementId);
    void sync_open_shed_if_active(const std::string& characterId, std::uint32_t settlementId);

    World& m_world;
    state::Store& m_store;
    const gamedata::ItemCatalog* m_itemCatalog{nullptr};
    const gamedata::HousingData* m_housingData{nullptr};
    std::unique_ptr<InteractionHandler> m_handler;
    std::unordered_map<std::string, OpenShedSession> m_openSheds;
};

} // namespace soulwarden::backend::world


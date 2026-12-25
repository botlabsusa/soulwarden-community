#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include "gamedata/housing_data.h"
#include "gamedata/item_catalog.h"
#include "state/store.h"

namespace soulwarden::backend::world {

class World;

/** Base storage shed weight capacity per settlement in tenths (10000 = 1,000.0 lbs). */
inline constexpr std::uint64_t kBaseStorageWeightTenths = 10000;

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
class StorageShed {
public:
    StorageShed(World& world,
                state::Store& store,
                const gamedata::ItemCatalog* itemCatalog,
                const gamedata::HousingData* housingData);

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

private:
    [[nodiscard]] std::uint32_t max_stack_for(std::string_view itemId) const;
    [[nodiscard]] bool add_to_shed_rows(const std::string& characterId,
                                        std::uint32_t settlementId,
                                        const std::string& itemId,
                                        std::uint32_t quantity,
                                        std::uint32_t gearScore,
                                        const std::string& perks,
                                        state::StorageItemRow& outRow);

    World& m_world;
    state::Store& m_store;
    const gamedata::ItemCatalog* m_itemCatalog{nullptr};
    const gamedata::HousingData* m_housingData{nullptr};
};

} // namespace soulwarden::backend::world


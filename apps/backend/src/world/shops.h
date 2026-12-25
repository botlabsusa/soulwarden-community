#pragma once

#include <cstdint>
#include <string>

#include "gamedata/shop_data.h"
#include "state/store.h"
#include "world/entity.h"

// Faction Armory & NPC currency-conversion shops (Phase 3A; RPC 3741 ObjectiveInteractorComponentServerFacet_OnPurchaseItemRequest).
//
// Validates faction ownership, RequiredCategoricalProgressionRank (0..5), BuyCooldownSeconds (persisted in SQLite table
// character_shop_cooldowns), faction token + coin + optional secondary progression/item costs, and inventory capacity, then commits all
// changes atomically in one Store::Batch transaction and replicates updated bag, coin, and categorical progression states.

namespace soulwarden::backend::world {

class World;

inline constexpr std::uint32_t kShopMaxQuantity = 10000;

enum class ShopError : std::uint8_t {
    none,
    noData,
    unknownConversion,
    notBuyable,
    badQuantity,
    wrongFaction,
    rankLocked,
    onCooldown,
    notEnoughTokens,
    notEnoughCoin,
    notEnoughItems,
    bagFull,
    unknownItem,
    storeFailed,
};

[[nodiscard]] const char* shop_error_text(ShopError error);

struct ShopPurchaseResult {
    ShopError error{ShopError::none};
    std::string conversionId;
    std::string itemId;
    std::uint32_t quantity{0};
    std::uint32_t grantedQuantity{0};
    std::uint64_t tokensSpent{0};
    std::uint64_t coinSpent{0};
    std::uint64_t cooldownExpiresNs{0};

    [[nodiscard]] bool ok() const {
        return error == ShopError::none;
    }
};

class Shops {
public:
    Shops(World& world, state::Store& store, const gamedata::ShopData* data);

    [[nodiscard]] const gamedata::ShopData* data() const {
        return m_data != nullptr && m_data->loaded() ? m_data : nullptr;
    }

    /** Loads persisted active shop purchase cooldowns for a character entering the world. */
    void entered(Entity& entity);

    /**
     * Handles RPC 3741 (ObjectiveInteractorComponentServerFacet_OnPurchaseItemRequest).
     * Atomically validates rank, cooldown, tokens, coin, optional item cost, and bag space, then commits and replicates.
     */
    ShopPurchaseResult purchase(Entity& character, std::uint32_t conversionCrc, std::uint32_t quantity);

    /** @return Remaining cooldown in nanoseconds for a conversion (0 if available now). */
    [[nodiscard]] std::uint64_t cooldown_remaining_ns(const Entity& character, std::uint32_t conversionCrc) const;

    struct Counts {
        std::uint64_t requests{0};
        std::uint64_t purchases{0};
        std::uint64_t refusals{0};
    };
    [[nodiscard]] const Counts& counts() const {
        return m_counts;
    }

private:
    [[nodiscard]] std::uint64_t now_ns() const;

    World& m_world;
    state::Store& m_store;
    const gamedata::ShopData* m_data;
    Counts m_counts;
};

} // namespace soulwarden::backend::world


#pragma once

#include <cstddef>
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <nlohmann/json.hpp>

#include "gamedata/interaction_data.h"
#include "gamedata/item_catalog.h"
#include "state/store.h"
#include "world/entity.h"
#include "world/interactions.h"

namespace soulwarden::backend::world {

class World;

enum class MarketError : std::uint8_t {
    none = 0,
    unknownCharacter,
    unknownItem,
    badSlot,
    emptySlot,
    itemLocked,
    itemProtected,
    badQuantity,
    badPrice,
    badDuration,
    orderNotFound,
    orderNotOpen,
    notOrderOwner,
    cannotBuyOwnOrder,
    notEnoughCoin,
    bagFull,
    storeFailed,
};

[[nodiscard]] const char* market_error_text(MarketError error);
[[nodiscard]] bool is_valid_listing_duration(std::uint32_t durationDays);

struct MarketBuyResult {
    MarketError error{MarketError::none};
    std::uint64_t orderId{0};
    std::string itemId;
    std::uint32_t quantity{0};
    std::uint64_t unitPriceCents{0};
    std::uint64_t subtotalCents{0};
    std::uint64_t tradingTaxCents{0};
    std::uint64_t totalCostCents{0};
    std::uint64_t newBalanceCents{0};

    [[nodiscard]] bool ok() const { return error == MarketError::none; }
};

struct MarketSellResult {
    MarketError error{MarketError::none};
    state::TradingPostOrderRow order{};
    std::uint64_t listingFeeCents{0};
    std::uint64_t transactionChargePerUnitCents{0};
    std::uint64_t earningPerUnitCents{0};
    std::uint64_t newBalanceCents{0};

    [[nodiscard]] bool ok() const { return error == MarketError::none; }
};

struct MarketCancelResult {
    MarketError error{MarketError::none};
    std::uint64_t orderId{0};
    std::string itemId;
    std::uint32_t returnedQuantity{0};
    bool returnedToStorage{false};

    [[nodiscard]] bool ok() const { return error == MarketError::none; }
};

struct MarketBuybackResult {
    std::uint32_t fulfilledOrders{0};
    std::uint64_t totalPayoutCents{0};
    std::vector<std::uint64_t> fulfilledOrderIds;
};

/**
 * Phase 4A: Solo-Friendly Trading Post with synthetic market seeding,
 * tax/listing-fee calculations grounded in SoloTuning, SQLite persistence (schema v24),
 * and optional solo auto-buyback for player sell orders.
 */
struct OpenTradingPostSession {
    std::array<std::uint8_t, 16> actor{};
    std::uint32_t settlementId{12};
};

class TradingPost {
public:
    TradingPost(World& world, state::Store& store, const gamedata::ItemCatalog* itemCatalog);
    ~TradingPost();

    /** Ensures synthetic solo-friendly sell orders exist in SQLite when none are open. */
    std::size_t ensure_synthetic_market();

    /** Refreshes/restocks synthetic sell orders (replenishing sold-out curated listings). */
    std::size_t refresh_synthetic_market();

    /** Browse open orders with optional search query, category, settlement, and limit. */
    [[nodiscard]] std::vector<state::TradingPostOrderRow> browse_orders(std::string_view query = {},
                                                                        std::optional<std::uint32_t> settlementId = std::nullopt,
                                                                        bool includeSynthetic = true,
                                                                        std::size_t limit = 100);

    /** List a character's own orders (MY ORDERS), optionally filtered by status ("open", "sold", "canceled", "expired"). */
    [[nodiscard]] std::vector<state::TradingPostOrderRow> my_orders(const std::string& characterId,
                                                                    std::optional<std::string_view> status = std::nullopt);

    /** BUY FROM THIS ORDER: atomic coin deduction + tax + item grant + order decrement. */
    [[nodiscard]] MarketBuyResult buy_order(const std::string& buyerCharacterId,
                                            std::uint64_t orderId,
                                            std::uint32_t quantity);

    /** PLACE SELL ORDER: validates 1/3/7/14/28d duration, deducts listing fee, removes item from bag, persists order. */
    [[nodiscard]] MarketSellResult place_sell_order(const std::string& sellerCharacterId,
                                                    std::uint32_t bagSlot,
                                                    std::uint32_t quantity,
                                                    std::uint64_t unitPriceCents,
                                                    std::uint32_t durationDays,
                                                    std::uint32_t settlementId = 12);

    /** Cancel an open player sell order and return unsold items to bag (or Storage Shed if bag is full). */
    [[nodiscard]] MarketCancelResult cancel_order(const std::string& sellerCharacterId, std::uint64_t orderId);

    /** Runs simulated buyer fulfillment for open player sell orders when soloMarketAutoBuyback is enabled (or force=true). */
    [[nodiscard]] MarketBuybackResult process_auto_buyback(std::optional<std::string_view> sellerCharacterId = std::nullopt,
                                                           bool force = false);

    [[nodiscard]] nlohmann::json order_to_json(const state::TradingPostOrderRow& row) const;

    // Phase 20M: native in-game Trading Post helpers (SWTPORD1 contract id, action 21 handler, bag slot lookup).
    [[nodiscard]] static std::array<std::uint8_t, 16> contract_id_for_order(std::uint64_t orderId);
    [[nodiscard]] static std::optional<std::uint64_t> order_id_from_contract(const std::array<std::uint8_t, 16>& contractId);
    [[nodiscard]] static std::uint32_t item_id_crc(std::string_view itemId);

    [[nodiscard]] bool has_open_post(const std::string& characterId) const;
    [[nodiscard]] std::uint32_t open_settlement(const std::string& characterId) const;
    [[nodiscard]] std::optional<std::uint32_t> find_bag_slot_for_sell(const std::string& characterId,
                                                                      std::uint32_t itemCrc,
                                                                      const InstanceId& itemInstanceId) const;
    [[nodiscard]] std::optional<state::TradingPostOrderRow> find_order(std::uint64_t orderId) const;

    [[nodiscard]] InteractionVerdict begin_interaction(Entity& character, const InteractionContext& context);
    void started_interaction(Entity& character, const InteractionContext& context);
    void ended_interaction(Entity& character, const InteractionContext& context, InteractionEnd cause);

private:
    [[nodiscard]] std::uint64_t now_ns() const;
    [[nodiscard]] std::uint64_t reference_price_cents(std::string_view itemId) const;
    [[nodiscard]] std::uint64_t compute_fee_cents(std::uint64_t amountCents, float rate, bool minOneWhenNonZero) const;
    [[nodiscard]] std::uint64_t current_coin(const std::string& characterId) const;

    World& m_world;
    state::Store& m_store;
    const gamedata::ItemCatalog* m_itemCatalog{nullptr};
    std::unique_ptr<InteractionHandler> m_handler;
    std::unordered_map<std::string, OpenTradingPostSession> m_openPosts;
};

} // namespace soulwarden::backend::world


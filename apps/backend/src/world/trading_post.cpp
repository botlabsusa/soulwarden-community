#include "world/trading_post.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <unordered_set>

#include "core/logging/log.h"
#include "gamedata/poi_data.h"
#include "server/hub/wire.h"
#include "world/inventory.h"
#include "world/solo_exchange.h"
#include "world/storage_shed.h"
#include "world/world.h"

namespace soulwarden::backend::world {
namespace {

constexpr std::uint64_t kSecondNs = 1000000000ULL;
constexpr std::uint64_t kDaySeconds = 86400ULL;

std::string join_perks(const PerkIds& perks) {
    std::string out;
    for (std::size_t i = 0; i < perks.size(); ++i) {
        if (!perks[i].empty()) {
            if (!out.empty()) {
                out.push_back(',');
            }
            out += perks[i];
        }
    }
    return out;
}

PerkIds split_perks(std::string_view text) {
    PerkIds out{};
    std::size_t idx = 0;
    std::size_t start = 0;
    while (start < text.size() && idx < out.size()) {
        const std::size_t comma = text.find(',', start);
        const std::size_t end = comma == std::string_view::npos ? text.size() : comma;
        if (end > start) {
            out[idx++] = std::string(text.substr(start, end - start));
        }
        if (comma == std::string_view::npos) {
            break;
        }
        start = comma + 1;
    }
    return out;
}

bool has_any_perk(const PerkIds& perks) {
    for (const std::string& p : perks) {
        if (!p.empty()) {
            return true;
        }
    }
    return false;
}

GiveOptions give_options_for_order(const state::TradingPostOrderRow& order) {
    GiveOptions opts;
    if (order.gearScore > 0) {
        opts.gearScore = order.gearScore;
        opts.exactGearScore = true;
    }
    const PerkIds perks = split_perks(order.perks);
    if (has_any_perk(perks)) {
        opts.perks = perks;
    }
    return opts;
}

struct SyntheticListingSpec {
    const char* itemId;
    std::uint32_t quantity;
    std::uint64_t unitPriceCents;
};

// Realistic solo-friendly market stock using verified build 22469132 item IDs
// (Iron Ingot at 3.52 coin matches a Monarch's Bluffs reference capture).
constexpr SyntheticListingSpec kSyntheticListings[] = {
    {"IngotT2", 500, 352},
    {"IngotT3", 250, 950},
    {"IngotT4", 200, 1850},
    {"IngotT5", 100, 3200},
    {"IngotT51", 50, 8500},
    {"IngotT52", 100, 4200},
    {"IngotT53", 25, 16500},

    {"TimberT2", 500, 180},
    {"TimberT3", 250, 480},
    {"TimberT4", 200, 1100},
    {"TimberT5", 100, 2400},
    {"TimberT51", 50, 7200},

    {"ClothT2", 500, 190},
    {"ClothT3", 250, 520},
    {"ClothT4", 200, 1200},
    {"ClothT5", 100, 2600},
    {"ClothT51", 50, 7400},

    {"LeatherT2", 500, 185},
    {"LeatherT3", 250, 500},
    {"LeatherT4", 200, 1150},
    {"LeatherT5", 100, 2500},
    {"LeatherT51", 50, 7300},

    {"FluxT3", 500, 120},
    {"FluxT4", 250, 280},
    {"FluxT5", 200, 650},
    {"SandpaperT3", 500, 120},
    {"SandpaperT4", 250, 280},
    {"SandpaperT5", 200, 650},
    {"TanninT3", 500, 120},
    {"TanninT4", 250, 280},
    {"TanninT5", 200, 650},
    {"ClothWeaveT3", 500, 120},
    {"ClothWeaveT4", 250, 280},
    {"ClothWeaveT5", 200, 650},
    {"SolventT3", 500, 120},
    {"SolventT4", 250, 280},
    {"SolventT5", 200, 650},

    {"HoldingRuneT2", 10, 28000},
    {"HoldingRuneT3", 10, 55000},
    {"HoldingRuneT4", 10, 110000},
    {"HoldingRuneT5", 10, 165000},

    {"Bundle_AzothVial_5", 50, 8200},
    {"AzothWaterT1", 50, 1800},
    {"PotionHealthT3", 200, 240},
    {"PotionHealthT4", 200, 480},
    {"PotionHealthT5", 200, 950},
    {"PotionManaT4", 200, 450},
    {"PotionManaT5", 200, 880},
    {"PotionRegenT4", 100, 1450},
    {"HoningStoneT4", 50, 2900},
    {"HoningStoneT5", 50, 5800},
};

std::string lower_ascii(std::string_view text) {
    std::string out(text);
    for (char& ch : out) {
        if (ch >= 'A' && ch <= 'Z') {
            ch = static_cast<char>(ch - 'A' + 'a');
        }
    }
    return out;
}

} // namespace

const char* market_error_text(MarketError error) {
    switch (error) {
        case MarketError::none: return "ok";
        case MarketError::unknownCharacter: return "unknown character";
        case MarketError::unknownItem: return "unknown item in catalog";
        case MarketError::badSlot: return "invalid bag slot";
        case MarketError::emptySlot: return "bag slot is empty";
        case MarketError::itemLocked: return "item is locked";
        case MarketError::itemProtected: return "item cannot be listed on the Trading Post";
        case MarketError::badQuantity: return "invalid quantity";
        case MarketError::badPrice: return "unit price must be at least 0.01 coin";
        case MarketError::badDuration: return "duration must be 1, 3, 7, 14, or 28 days";
        case MarketError::orderNotFound: return "trading post order not found";
        case MarketError::orderNotOpen: return "trading post order is no longer open";
        case MarketError::notOrderOwner: return "character does not own this order";
        case MarketError::cannotBuyOwnOrder: return "cannot buy your own trading post order";
        case MarketError::notEnoughCoin: return "insufficient coin";
        case MarketError::bagFull: return "player bag is full";
        case MarketError::storeFailed: return "database storage error";
    }
    return "unknown trading post error";
}

bool is_valid_listing_duration(std::uint32_t durationDays) {
    return durationDays == 1 || durationDays == 3 || durationDays == 7 || durationDays == 14 || durationDays == 28;
}

namespace {

constexpr const char* kOpenTradingPostOption = "OpenTradingPostOption";
constexpr std::array<std::uint8_t, 8> kContractIdPrefix = {'S', 'W', 'T', 'P', 'O', 'R', 'D', '1'};

class TradingPostHandler final : public InteractionHandler {
public:
    explicit TradingPostHandler(TradingPost& post) : m_post(post) {}

    [[nodiscard]] const char* name() const override { return "trading post"; }
    [[nodiscard]] InteractionVerdict begin(Entity& character, const InteractionContext& context) override {
        return m_post.begin_interaction(character, context);
    }
    void started(Entity& character, const InteractionContext& context) override {
        m_post.started_interaction(character, context);
    }
    void end(Entity& character, const InteractionContext& context, InteractionEnd cause) override {
        m_post.ended_interaction(character, context, cause);
    }

private:
    TradingPost& m_post;
};

} // namespace

TradingPost::TradingPost(World& world, state::Store& store, const gamedata::ItemCatalog* itemCatalog)
    : m_world(world), m_store(store), m_itemCatalog(itemCatalog), m_handler(std::make_unique<TradingPostHandler>(*this)) {
    const std::uint32_t optId = gamedata::interaction_option_id(kOpenTradingPostOption);
    world.interactions().register_handler(gamedata::InteractionKind::tradingPost, optId, *m_handler);
    world.interactions().register_handler(gamedata::InteractionKind::storage, optId, *m_handler);
}

TradingPost::~TradingPost() = default;

std::uint64_t TradingPost::now_ns() const {
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
}

std::uint64_t TradingPost::reference_price_cents(std::string_view itemId) const {
    for (const SyntheticListingSpec& spec : kSyntheticListings) {
        if (lower_ascii(spec.itemId) == lower_ascii(itemId)) {
            return spec.unitPriceCents;
        }
    }
    if (const auto entry = exchange_lookup(m_itemCatalog, itemId)) {
        return entry->unitPriceCents;
    }
    return 1000;
}

std::uint64_t TradingPost::compute_fee_cents(std::uint64_t amountCents, float rate, bool minOneWhenNonZero) const {
    if (amountCents == 0 || rate <= 0.0F) {
        return 0;
    }
    const double raw = std::round(static_cast<double>(amountCents) * static_cast<double>(rate));
    if (!std::isfinite(raw) || raw <= 0.0) {
        return minOneWhenNonZero ? 1ULL : 0ULL;
    }
    const std::uint64_t rounded = static_cast<std::uint64_t>(raw);
    if (minOneWhenNonZero && rounded == 0) {
        return 1ULL;
    }
    return rounded;
}

std::uint64_t TradingPost::current_coin(const std::string& characterId) const {
    if (const Entity* entity = m_world.find_character(characterId)) {
        return entity->wallet.coin;
    }
    return m_store.currency(characterId, state::kCurrencyCoin);
}

std::size_t TradingPost::ensure_synthetic_market() {
    const auto openOrders = m_store.list_trading_orders("open");
    for (const state::TradingPostOrderRow& row : openOrders) {
        if (row.isSynthetic && row.quantity > 0) {
            return 0;
        }
    }
    return refresh_synthetic_market();
}

std::size_t TradingPost::refresh_synthetic_market() {
    const auto existing = m_store.list_trading_orders("open");
    std::unordered_set<std::string> activeSyntheticItems;
    for (const state::TradingPostOrderRow& row : existing) {
        if (row.isSynthetic && row.quantity > 0) {
            activeSyntheticItems.insert(row.itemId);
        }
    }

    const std::uint64_t now = now_ns();
    const std::uint64_t expires = now + 28ULL * kDaySeconds * kSecondNs;
    std::size_t seeded = 0;

    state::Store::Batch batch(m_store);
    if (!batch.open()) {
        return 0;
    }
    for (const SyntheticListingSpec& spec : kSyntheticListings) {
        if (activeSyntheticItems.count(spec.itemId) > 0) {
            continue;
        }
        if (m_itemCatalog != nullptr && m_itemCatalog->find(spec.itemId) == nullptr) {
            continue;
        }
        state::TradingPostOrderRow row;
        row.sellerCharacterId = "";
        row.isSynthetic = true;
        row.itemId = spec.itemId;
        row.quantity = spec.quantity;
        row.unitPriceCents = spec.unitPriceCents;
        row.listingFeeCents = 0;
        row.durationDays = 28;
        row.createdNs = now;
        row.expiresNs = expires;
        row.status = "open";
        row.settlementId = 12; // Monarch's Bluffs default linked market
        if (m_store.insert_trading_order(row)) {
            ++seeded;
        }
    }
    if (!batch.commit()) {
        return 0;
    }
    return seeded;
}

std::vector<state::TradingPostOrderRow> TradingPost::browse_orders(std::string_view query,
                                                                   std::optional<std::uint32_t> settlementId,
                                                                   bool includeSynthetic,
                                                                   std::size_t limit) {
    (void)ensure_synthetic_market();
    const auto all = m_store.list_trading_orders("open");
    const std::string needle = lower_ascii(query);
    std::vector<state::TradingPostOrderRow> out;
    for (const state::TradingPostOrderRow& row : all) {
        if (!includeSynthetic && row.isSynthetic) {
            continue;
        }
        if (settlementId && row.settlementId != *settlementId) {
            continue;
        }
        if (!needle.empty()) {
            bool match = lower_ascii(row.itemId).find(needle) != std::string::npos;
            if (!match) {
                if (const auto ex = exchange_lookup(m_itemCatalog, row.itemId)) {
                    match = lower_ascii(ex->name).find(needle) != std::string::npos
                            || lower_ascii(ex->category).find(needle) != std::string::npos;
                }
            }
            if (!match) {
                continue;
            }
        }
        out.push_back(row);
        if (limit > 0 && out.size() >= limit) {
            break;
        }
    }
    return out;
}

std::vector<state::TradingPostOrderRow> TradingPost::my_orders(const std::string& characterId,
                                                               std::optional<std::string_view> status) {
    return m_store.list_trading_orders(status, characterId);
}

MarketBuyResult TradingPost::buy_order(const std::string& buyerCharacterId,
                                       std::uint64_t orderId,
                                       std::uint32_t quantity) {
    MarketBuyResult res;
    if (!m_store.find_character(buyerCharacterId)) {
        res.error = MarketError::unknownCharacter;
        return res;
    }
    if (quantity == 0) {
        res.error = MarketError::badQuantity;
        return res;
    }
    const auto orderOpt = m_store.find_trading_order(orderId);
    if (!orderOpt) {
        res.error = MarketError::orderNotFound;
        return res;
    }
    state::TradingPostOrderRow order = *orderOpt;
    if (order.status != "open" || order.quantity == 0) {
        res.error = MarketError::orderNotOpen;
        return res;
    }
    if (quantity > order.quantity) {
        res.error = MarketError::badQuantity;
        return res;
    }

    if (!order.isSynthetic && !order.sellerCharacterId.empty() && order.sellerCharacterId == buyerCharacterId) {
        res.error = MarketError::cannotBuyOwnOrder;
        return res;
    }
    if (order.unitPriceCents > 0 && static_cast<std::uint64_t>(quantity) > kWalletLimit / order.unitPriceCents + 1) {
        res.error = MarketError::notEnoughCoin;
        return res;
    }
    const std::uint64_t subtotal = order.unitPriceCents * static_cast<std::uint64_t>(quantity);
    const float taxRate = m_world.solo_tuning().tradingPostTaxRate;
    const std::uint64_t tax = compute_fee_cents(subtotal, taxRate, false);
    const std::uint64_t totalCost = subtotal + tax;

    if (current_coin(buyerCharacterId) < totalCost) {
        res.error = MarketError::notEnoughCoin;
        return res;
    }

    std::uint64_t newCoin = 0;
    {
        state::Store::Batch batch(m_store);
        if (!batch.open()) {
            res.error = MarketError::storeFailed;
            return res;
        }
        const GiveOptions giveOpts = give_options_for_order(order);
        const ItemResult bought =
            m_world.inventory().buy_item(buyerCharacterId, order.itemId, quantity, totalCost, &newCoin, nullptr, giveOpts);
        if (!bought.ok()) {
            if (bought.error == ItemError::notEnoughCoin) {
                res.error = MarketError::notEnoughCoin;
            } else if (bought.error == ItemError::bagFull) {
                res.error = MarketError::bagFull;
            } else if (bought.error == ItemError::unknownItem) {
                res.error = MarketError::unknownItem;
            } else {
                res.error = MarketError::storeFailed;
            }
            return res;
        }

        order.quantity -= quantity;
        if (order.quantity == 0) {
            order.status = "sold";
        }
        if (!m_store.update_trading_order(order)) {
            res.error = MarketError::storeFailed;
            return res;
        }

        // Credit player seller when buying another player's non-synthetic order.
        if (!order.isSynthetic && !order.sellerCharacterId.empty() && order.sellerCharacterId != buyerCharacterId
            && m_store.find_character(order.sellerCharacterId)) {
            const std::uint64_t sellerCoin = current_coin(order.sellerCharacterId);
            const std::uint64_t sellerPayout = std::min<std::uint64_t>(kWalletLimit, sellerCoin + subtotal);
            if (!m_world.inventory().set_coin(order.sellerCharacterId, sellerPayout).ok()) {
                res.error = MarketError::storeFailed;
                return res;
            }
        }

        if (!batch.commit()) {
            res.error = MarketError::storeFailed;
            return res;
        }
    }

    res.orderId = order.orderId;
    res.itemId = order.itemId;
    res.quantity = quantity;
    res.unitPriceCents = order.unitPriceCents;
    res.subtotalCents = subtotal;
    res.tradingTaxCents = tax;
    res.totalCostCents = totalCost;
    res.newBalanceCents = newCoin;
    return res;
}

MarketSellResult TradingPost::place_sell_order(const std::string& sellerCharacterId,
                                               std::uint32_t bagSlot,
                                               std::uint32_t quantity,
                                               std::uint64_t unitPriceCents,
                                               std::uint32_t durationDays,
                                               std::uint32_t settlementId) {
    MarketSellResult res;
    if (!is_valid_listing_duration(durationDays)) {
        res.error = MarketError::badDuration;
        return res;
    }
    if (unitPriceCents == 0 || unitPriceCents > kWalletLimit) {
        res.error = MarketError::badPrice;
        return res;
    }
    if (quantity == 0) {
        res.error = MarketError::badQuantity;
        return res;
    }
    const auto holdings = m_world.inventory().holdings(sellerCharacterId);
    if (!holdings) {
        res.error = MarketError::unknownCharacter;
        return res;
    }
    if (bagSlot >= holdings->bag.slots.size()) {
        res.error = MarketError::badSlot;
        return res;
    }
    const auto& slotOpt = holdings->bag.slots[bagSlot].item;
    if (!slotOpt) {
        res.error = MarketError::emptySlot;
        return res;
    }
    const ItemInstance item = *slotOpt;
    if ((item.flags & 2U) != 0U) {
        res.error = MarketError::itemLocked;
        return res;
    }
    if (m_itemCatalog != nullptr) {
        if (const gamedata::ItemDefinition* def = m_itemCatalog->find(item.itemId)) {
            if (def->removal_protected()) {
                res.error = MarketError::itemProtected;
                return res;
            }
        }
    }
    if (quantity > item.quantity) {
        res.error = MarketError::badQuantity;
        return res;
    }

    const SoloTuning& tuning = m_world.solo_tuning();
    const std::uint64_t grossCents = unitPriceCents * static_cast<std::uint64_t>(quantity);
    const std::uint64_t listingFee = compute_fee_cents(grossCents, tuning.tradingPostListingFeeRate, tuning.tradingPostListingFeeRate > 0.0F);
    const std::uint64_t txChargePerUnit = compute_fee_cents(unitPriceCents, tuning.tradingPostTaxRate, false);
    const std::uint64_t earningPerUnit = unitPriceCents > txChargePerUnit ? (unitPriceCents - txChargePerUnit) : 0ULL;

    const std::uint64_t coin = current_coin(sellerCharacterId);
    if (coin < listingFee) {
        res.error = MarketError::notEnoughCoin;
        return res;
    }
    const std::uint64_t afterCoin = coin - listingFee;

    const std::uint64_t now = now_ns();
    state::TradingPostOrderRow row;
    row.sellerCharacterId = sellerCharacterId;
    row.isSynthetic = false;
    row.itemId = item.itemId;
    row.quantity = quantity;
    row.unitPriceCents = unitPriceCents;
    row.listingFeeCents = listingFee;
    row.durationDays = durationDays;
    row.createdNs = now;
    row.expiresNs = now + static_cast<std::uint64_t>(durationDays) * kDaySeconds * kSecondNs;
    row.status = "open";
    row.settlementId = StorageShed::find_settlement(settlementId) != nullptr ? settlementId : 12U;
    row.gearScore = item.gearScore;
    row.perks = join_perks(item.perks);

    {
        state::Store::Batch batch(m_store);
        if (!batch.open()) {
            res.error = MarketError::storeFailed;
            return res;
        }
        const ItemResult rem = m_world.inventory().remove(sellerCharacterId, bagSlot, quantity);
        if (!rem.ok()) {
            res.error = MarketError::storeFailed;
            return res;
        }
        if (listingFee > 0) {
            const ItemResult coinRes = m_world.inventory().set_coin(sellerCharacterId, afterCoin);
            if (!coinRes.ok()) {
                res.error = MarketError::storeFailed;
                return res;
            }
        }
        std::uint64_t orderId = 0;
        if (!m_store.insert_trading_order(row, &orderId)) {
            res.error = MarketError::storeFailed;
            return res;
        }
        row.orderId = orderId;
        if (!batch.commit()) {
            res.error = MarketError::storeFailed;
            return res;
        }
    }

    res.order = row;
    res.listingFeeCents = listingFee;
    res.transactionChargePerUnitCents = txChargePerUnit;
    res.earningPerUnitCents = earningPerUnit;
    res.newBalanceCents = afterCoin;
    return res;
}

MarketCancelResult TradingPost::cancel_order(const std::string& sellerCharacterId, std::uint64_t orderId) {
    MarketCancelResult res;
    if (!m_store.find_character(sellerCharacterId)) {
        res.error = MarketError::unknownCharacter;
        return res;
    }
    const auto orderOpt = m_store.find_trading_order(orderId);
    if (!orderOpt) {
        res.error = MarketError::orderNotFound;
        return res;
    }
    state::TradingPostOrderRow order = *orderOpt;
    if (order.isSynthetic || order.sellerCharacterId != sellerCharacterId) {
        res.error = MarketError::notOrderOwner;
        return res;
    }
    if (order.status != "open") {
        res.error = MarketError::orderNotOpen;
        return res;
    }

    const std::uint32_t returnQty = order.quantity;
    bool toStorage = false;
    {
        state::Store::Batch batch(m_store);
        if (!batch.open()) {
            res.error = MarketError::storeFailed;
            return res;
        }
        order.status = "canceled";
        if (!m_store.update_trading_order(order)) {
            res.error = MarketError::storeFailed;
            return res;
        }
        if (returnQty > 0) {
            const GiveOptions giveOpts = give_options_for_order(order);
            const ItemResult given = m_world.inventory().give(sellerCharacterId, order.itemId, returnQty, giveOpts);
            if (!given.ok()) {
                // Fall back to the order's settlement Storage Shed if the player bag is full.
                const StorageOpResult shedRes = m_world.storage_shed().deposit_direct(
                    sellerCharacterId, order.settlementId, order.itemId, returnQty, order.gearScore, order.perks, false);
                if (!shedRes.ok()) {
                    res.error = MarketError::storeFailed;
                    return res;
                }
                toStorage = true;
            }
        }
        if (!batch.commit()) {
            res.error = MarketError::storeFailed;
            return res;
        }
    }

    res.orderId = order.orderId;
    res.itemId = order.itemId;
    res.returnedQuantity = returnQty;
    res.returnedToStorage = toStorage;
    return res;
}

MarketBuybackResult TradingPost::process_auto_buyback(std::optional<std::string_view> sellerCharacterId, bool force) {
    MarketBuybackResult result;
    const SoloTuning& tuning = m_world.solo_tuning();
    if (!tuning.soloMarketAutoBuyback && !force) {
        return result;
    }

    const auto openOrders = m_store.list_trading_orders("open", sellerCharacterId);
    for (state::TradingPostOrderRow order : openOrders) {
        if (order.isSynthetic || order.sellerCharacterId.empty() || order.quantity == 0) {
            continue;
        }
        if (!m_store.find_character(order.sellerCharacterId)) {
            continue;
        }
        const std::uint64_t refPrice = reference_price_cents(order.itemId);
        const std::uint64_t maxFairPrice = std::max<std::uint64_t>(refPrice * 3ULL, 50000ULL);
        if (!force && order.unitPriceCents > maxFairPrice) {
            continue;
        }

        const std::uint64_t gross = order.unitPriceCents * static_cast<std::uint64_t>(order.quantity);
        const std::uint64_t txCharge = compute_fee_cents(gross, tuning.tradingPostTaxRate, false);
        const std::uint64_t payout = gross > txCharge ? (gross - txCharge) : 0ULL;

        state::Store::Batch batch(m_store);
        if (!batch.open()) {
            continue;
        }
        order.quantity = 0;
        order.status = "sold";
        if (!m_store.update_trading_order(order)) {
            continue;
        }
        const std::uint64_t curCoin = current_coin(order.sellerCharacterId);
        const std::uint64_t nextCoin = std::min<std::uint64_t>(kWalletLimit, curCoin + payout);
        if (!m_world.inventory().set_coin(order.sellerCharacterId, nextCoin).ok()) {
            continue;
        }
        if (!batch.commit()) {
            continue;
        }
        result.fulfilledOrders += 1;
        result.totalPayoutCents += payout;
        result.fulfilledOrderIds.push_back(order.orderId);
    }
    return result;
}

nlohmann::json TradingPost::order_to_json(const state::TradingPostOrderRow& row) const {
    std::string displayName = row.itemId;
    if (const auto ex = exchange_lookup(m_itemCatalog, row.itemId)) {
        displayName = ex->name;
    }
    const SoloTuning& tuning = m_world.solo_tuning();
    const std::uint64_t taxPerUnit = compute_fee_cents(row.unitPriceCents, tuning.tradingPostTaxRate, false);
    return nlohmann::json{
        {"orderId", row.orderId},
        {"sellerCharacterId", row.sellerCharacterId},
        {"isSynthetic", row.isSynthetic},
        {"itemId", row.itemId},
        {"name", displayName},
        {"quantity", row.quantity},
        {"unitPriceCents", row.unitPriceCents},
        {"unitPrice", static_cast<double>(row.unitPriceCents) / 100.0},
        {"taxPerUnitCents", taxPerUnit},
        {"buyPriceWithTaxCents", row.unitPriceCents + taxPerUnit},
        {"listingFeeCents", row.listingFeeCents},
        {"durationDays", row.durationDays},
        {"createdNs", row.createdNs},
        {"expiresNs", row.expiresNs},
        {"status", row.status},
        {"settlementId", row.settlementId},
        {"gearScore", row.gearScore},
        {"perks", row.perks},
    };
}

std::array<std::uint8_t, 16> TradingPost::contract_id_for_order(std::uint64_t orderId) {
    std::array<std::uint8_t, 16> out{};
    std::copy(kContractIdPrefix.begin(), kContractIdPrefix.end(), out.begin());
    for (int i = 0; i < 8; ++i) {
        out[8 + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>((orderId >> (56 - i * 8)) & 0xFFU);
    }
    return out;
}

std::optional<std::uint64_t> TradingPost::order_id_from_contract(const std::array<std::uint8_t, 16>& contractId) {
    if (!std::equal(kContractIdPrefix.begin(), kContractIdPrefix.end(), contractId.begin())) {
        return std::nullopt;
    }
    std::uint64_t id = 0;
    for (int i = 0; i < 8; ++i) {
        id = (id << 8U) | static_cast<std::uint64_t>(contractId[8 + static_cast<std::size_t>(i)]);
    }
    return id == 0 ? std::nullopt : std::optional<std::uint64_t>(id);
}

std::uint32_t TradingPost::item_id_crc(std::string_view itemId) {
    const std::string lower = lower_ascii(itemId);
    return server::hub::crc32(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(lower.data()), lower.size()));
}

bool TradingPost::has_open_post(const std::string& characterId) const {
    return m_openPosts.find(characterId) != m_openPosts.end();
}

std::uint32_t TradingPost::open_settlement(const std::string& characterId) const {
    const auto it = m_openPosts.find(characterId);
    return it != m_openPosts.end() ? it->second.settlementId : 12U;
}

std::optional<std::uint32_t> TradingPost::find_bag_slot_for_sell(const std::string& characterId,
                                                                 std::uint32_t itemCrc,
                                                                 const InstanceId& itemInstanceId) const {
    const auto holdings = m_world.inventory().holdings(characterId);
    if (!holdings) {
        return std::nullopt;
    }
    const bool hasInst = std::any_of(itemInstanceId.begin(), itemInstanceId.end(), [](std::uint8_t b) { return b != 0; });
    if (hasInst) {
        for (std::size_t i = 0; i < holdings->bag.slots.size(); ++i) {
            const auto& slotOpt = holdings->bag.slots[i].item;
            if (slotOpt && slotOpt->instance == itemInstanceId) {
                return static_cast<std::uint32_t>(i);
            }
        }
    }
    if (itemCrc != 0) {
        for (std::size_t i = 0; i < holdings->bag.slots.size(); ++i) {
            const auto& slotOpt = holdings->bag.slots[i].item;
            if (slotOpt && (slotOpt->flags & kItemLocked) == 0U && item_id_crc(slotOpt->itemId) == itemCrc) {
                return static_cast<std::uint32_t>(i);
            }
        }
    }
    return std::nullopt;
}

std::optional<state::TradingPostOrderRow> TradingPost::find_order(std::uint64_t orderId) const {
    return m_store.find_trading_order(orderId);
}

InteractionVerdict TradingPost::begin_interaction(Entity& character, const InteractionContext& context) {
    (void)character;
    if (context.object == nullptr) {
        return InteractionVerdict::refused;
    }
    if (context.object->kind != gamedata::InteractionKind::tradingPost
        && context.object->kind != gamedata::InteractionKind::storage) {
        return InteractionVerdict::refused;
    }
    return InteractionVerdict::accepted;
}

void TradingPost::started_interaction(Entity& character, const InteractionContext& context) {
    if (context.object == nullptr) {
        return;
    }
    std::uint32_t settlementId = 12U;
    const gamedata::PoiData* pois = m_world.options().poiData;
    if (pois != nullptr && pois->loaded()) {
        const std::uint16_t territory = pois->territory_at(context.object->position.x, context.object->position.y);
        if (StorageShed::find_settlement(territory) != nullptr) {
            settlementId = static_cast<std::uint32_t>(territory);
        }
    } else if (!context.object->region.empty()) {
        if (const SettlementInfo* info = StorageShed::find_settlement_by_name(context.object->region)) {
            settlementId = info->id;
        }
    }
    m_openPosts[character.characterId] = OpenTradingPostSession{context.object->actor, settlementId};
    const std::string mark = log::session_mark(character.owner, character.characterId);
    const log::Context logContext(mark);
    log::write("world: trading post: character %s opened settlement %u post", character.characterId.c_str(), settlementId);
}

void TradingPost::ended_interaction(Entity& character, const InteractionContext& context, InteractionEnd cause) {
    (void)context;
    (void)cause;
    if (m_openPosts.erase(character.characterId) == 0) {
        return;
    }
    const std::string mark = log::session_mark(character.owner, character.characterId);
    const log::Context logContext(mark);
    log::write("world: trading post: character %s closed post", character.characterId.c_str());
}

} // namespace soulwarden::backend::world


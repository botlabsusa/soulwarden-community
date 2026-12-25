#include "world/shops.h"

#include <algorithm>
#include <limits>
#include <optional>
#include <vector>

#include "gamedata/progression_tables.h"
#include "core/logging/log.h"
#include "world/factions.h"
#include "world/inventory.h"
#include "world/skills.h"
#include "world/world.h"

namespace soulwarden::backend::world {
namespace {

constexpr std::uint64_t kSecondNs = 1000000000ULL;

bool mul_overflow(std::uint64_t a, std::uint64_t b, std::uint64_t& out) {
    if (a != 0 && b > std::numeric_limits<std::uint64_t>::max() / a) {
        return true;
    }
    out = a * b;
    return false;
}

bool is_faction_progression(const gamedata::ProgressionTables* tables, std::uint32_t progressionId) {
    if (tables == nullptr) {
        return false;
    }
    for (const gamedata::FactionRow& row : tables->factions()) {
        if (row.reputationId == progressionId || row.tokenId == progressionId) {
            return true;
        }
    }
    return false;
}

} // namespace

const char* shop_error_text(ShopError error) {
    switch (error) {
    case ShopError::none:
        return "ok";
    case ShopError::noData:
        return "no shop data";
    case ShopError::unknownConversion:
        return "unknown shop conversion";
    case ShopError::notBuyable:
        return "item is not buyable";
    case ShopError::badQuantity:
        return "invalid purchase quantity";
    case ShopError::wrongFaction:
        return "wrong faction for this shop";
    case ShopError::rankLocked:
        return "faction rank too low";
    case ShopError::onCooldown:
        return "purchase limit reached (on cooldown)";
    case ShopError::notEnoughTokens:
        return "not enough faction tokens";
    case ShopError::notEnoughCoin:
        return "not enough coin";
    case ShopError::notEnoughItems:
        return "missing required currency item";
    case ShopError::bagFull:
        return "inventory full";
    case ShopError::unknownItem:
        return "unknown item in catalog";
    case ShopError::storeFailed:
        return "database write failed";
    }
    return "unknown shop error";
}

Shops::Shops(World& world, state::Store& store, const gamedata::ShopData* data)
    : m_world(world), m_store(store), m_data(data) {}

std::uint64_t Shops::now_ns() const {
    return m_world.clock().wall_time_ns(m_world.clock().now());
}

void Shops::entered(Entity& entity) {
    entity.shopCooldowns.clear();
    if (entity.characterId.empty()) {
        return;
    }
    const std::uint64_t now = now_ns();
    for (const state::ShopCooldownRow& row : m_store.list_shop_cooldowns(entity.characterId)) {
        if (row.expiresNs > now) {
            entity.shopCooldowns[row.conversionCrc] = row.expiresNs;
        }
    }
}

std::uint64_t Shops::cooldown_remaining_ns(const Entity& character, std::uint32_t conversionCrc) const {
    const auto it = character.shopCooldowns.find(conversionCrc);
    if (it == character.shopCooldowns.end()) {
        return 0;
    }
    const std::uint64_t now = now_ns();
    return it->second > now ? (it->second - now) : 0;
}

ShopPurchaseResult Shops::purchase(Entity& character, std::uint32_t conversionCrc, std::uint32_t quantity) {
    ++m_counts.requests;
    ShopPurchaseResult result;
    result.quantity = quantity;

    auto refuse = [&](ShopError err) {
        result.error = err;
        ++m_counts.refusals;
        return result;
    };

    const gamedata::ShopData* shopData = data();
    if (shopData == nullptr) {
        return refuse(ShopError::noData);
    }
    if (quantity == 0 || quantity > kShopMaxQuantity) {
        return refuse(ShopError::badQuantity);
    }
    const gamedata::ShopConversion* row = shopData->find(conversionCrc);
    if (row == nullptr) {
        return refuse(ShopError::unknownConversion);
    }
    result.conversionId = row->id;
    result.itemId = row->itemId;
    if (!row->bought || row->itemId.empty()) {
        return refuse(ShopError::notBuyable);
    }

    // Cooldown-gated rows (e.g., Gypsum Orb 1 & 2 = 23h, Azoth Inductor = 7d) are 1 purchase per cooldown window.
    const std::uint64_t now = now_ns();
    if (row->cooldownSeconds > 0) {
        if (quantity > 1) {
            return refuse(ShopError::badQuantity);
        }
        if (const auto it = character.shopCooldowns.find(row->crc); it != character.shopCooldowns.end() && it->second > now) {
            result.cooldownExpiresNs = it->second;
            return refuse(ShopError::onCooldown);
        }
    }

    // Faction & rank gating.
    if (!row->rankCheckProgressionId.empty()) {
        if (const std::optional<std::uint8_t> reqFaction = faction_number(row->rankCheckProgressionId); reqFaction.has_value()) {
            if (character.faction.faction != *reqFaction) {
                return refuse(ShopError::wrongFaction);
            }
        }
        const std::uint32_t rankProgId = gamedata::progression_id(row->rankCheckProgressionId);
        const std::uint32_t currentRank = Skills::progression_of(character.skills, rankProgId).rank;
        if (currentRank < row->requiredRank) {
            return refuse(ShopError::rankLocked);
        }
    } else if (!row->progressionId.empty() && row->requiredRank > 0) {
        const std::uint32_t rankProgId = gamedata::progression_id(row->progressionId);
        const std::uint32_t currentRank = Skills::progression_of(character.skills, rankProgId).rank;
        if (currentRank < row->requiredRank) {
            return refuse(ShopError::rankLocked);
        }
    }

    // Also ensure a faction-token shop row matches the character's faction even if rankCheckProgressionId is blank.
    const gamedata::ProgressionTables* tables = m_world.factions().tables();
    if (tables != nullptr && !row->progressionId.empty()) {
        const std::uint32_t progId = gamedata::progression_id(row->progressionId);
        for (const gamedata::FactionRow& frow : tables->factions()) {
            if (frow.tokenId == progId && character.faction.faction != frow.faction) {
                return refuse(ShopError::wrongFaction);
            }
        }
    }

    // Coin cost check.
    std::uint64_t totalCoin = 0;
    if (mul_overflow(row->coinCost, quantity, totalCoin)) {
        return refuse(ShopError::badQuantity);
    }
    if (character.wallet.coin < totalCoin) {
        return refuse(ShopError::notEnoughCoin);
    }

    // Progression / token cost plan (primary + optional secondary/tertiary).
    Skills::Plan skillPlan = m_world.skills().plan_none(character.characterId);
    if (!skillPlan.ok()) {
        return refuse(ShopError::storeFailed);
    }
    bool hasSkillCost = false;
    std::uint64_t primaryTokensSpent = 0;

    auto apply_prog_cost = [&](const std::string& progName, std::uint64_t unitCost, bool isPrimary) -> ShopError {
        if (progName.empty() || unitCost == 0) {
            return ShopError::none;
        }
        std::uint64_t total = 0;
        if (mul_overflow(unitCost, quantity, total)
            || total > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
            return ShopError::badQuantity;
        }
        const std::uint32_t progId = gamedata::progression_id(progName);
        ProgressError err = ProgressError::none;
        if (is_faction_progression(tables, progId)) {
            err = m_world.skills().add_faction_points(skillPlan, progId, -static_cast<std::int64_t>(total));
        } else {
            err = m_world.skills().add_balance(skillPlan, progName, -static_cast<std::int64_t>(total),
                                               std::numeric_limits<std::uint64_t>::max());
        }
        if (err == ProgressError::notEnoughBalance) {
            return ShopError::notEnoughTokens;
        }
        if (err != ProgressError::none) {
            return ShopError::notEnoughTokens;
        }
        hasSkillCost = true;
        if (isPrimary) {
            primaryTokensSpent = total;
        }
        return ShopError::none;
    };

    if (const ShopError e = apply_prog_cost(row->progressionId, row->progressionCost, true); e != ShopError::none) {
        return refuse(e);
    }
    if (const ShopError e = apply_prog_cost(row->progression2Id, row->progression2Cost, false); e != ShopError::none) {
        return refuse(e);
    }
    if (const ShopError e = apply_prog_cost(row->progression3Id, row->progression3Cost, false); e != ShopError::none) {
        return refuse(e);
    }

    // Item grant (+ optional currency item cost).
    std::uint64_t grantQty64 = 0;
    if (mul_overflow(row->itemQty, quantity, grantQty64) || grantQty64 == 0
        || grantQty64 > std::numeric_limits<std::uint32_t>::max()) {
        return refuse(ShopError::badQuantity);
    }
    std::vector<QuestItemAction> actions;
    if (!row->currencyItemId.empty() && row->currencyItemCost > 0) {
        std::uint64_t itemCost64 = 0;
        if (mul_overflow(row->currencyItemCost, quantity, itemCost64)
            || itemCost64 > std::numeric_limits<std::uint32_t>::max()) {
            return refuse(ShopError::badQuantity);
        }
        if (Inventory::count(character, row->currencyItemId) < itemCost64) {
            return refuse(ShopError::notEnoughItems);
        }
        QuestItemAction take;
        take.give = false;
        take.item.itemId = row->currencyItemId;
        take.item.quantity = static_cast<std::uint32_t>(itemCost64);
        actions.push_back(std::move(take));
    }

    QuestItemAction give;
    give.give = true;
    give.item.itemId = row->itemId;
    give.item.quantity = static_cast<std::uint32_t>(grantQty64);
    for (std::size_t i = 0; i < row->perks.size() && i < kPerkPlaces; ++i) {
        give.item.perks[i] = row->perks[i];
    }
    actions.push_back(std::move(give));

    Inventory::Plan itemPlan = m_world.inventory().plan_quest_items(character.characterId, actions, nullptr);
    if (!itemPlan.ok()) {
        if (itemPlan.error == ItemError::bagFull) {
            return refuse(ShopError::bagFull);
        }
        if (itemPlan.error == ItemError::unknownItem || itemPlan.error == ItemError::noCatalog) {
            return refuse(ShopError::unknownItem);
        }
        return refuse(ShopError::storeFailed);
    }

    const std::uint64_t newCoin = character.wallet.coin - totalCoin;
    const std::uint64_t cooldownExpiresNs = row->cooldownSeconds > 0 ? (now + row->cooldownSeconds * kSecondNs) : 0;

    // Atomic SQLite commit of items, coin, progression tokens, and cooldown row.
    {
        state::Store::Batch batch(m_store);
        if (!batch.open()) {
            return refuse(ShopError::storeFailed);
        }
        const std::optional<std::uint64_t> coinWrite = totalCoin > 0 ? std::optional<std::uint64_t>(newCoin) : std::nullopt;
        bool ok = m_world.inventory().write(itemPlan, coinWrite);
        if (ok && hasSkillCost) {
            ok = m_world.skills().write(skillPlan);
        }
        if (ok && cooldownExpiresNs > 0) {
            ok = m_store.write_shop_cooldown(character.characterId, state::ShopCooldownRow{row->crc, cooldownExpiresNs});
        }
        if (!ok || !batch.commit()) {
            return refuse(ShopError::storeFailed);
        }
    }

    // Apply to live entity and mark replicated states dirty.
    (void)m_world.inventory().finish(itemPlan, "faction shop purchase");
    if (totalCoin > 0) {
        m_world.inventory().coin_written(character.characterId, newCoin);
    }
    if (hasSkillCost) {
        (void)m_world.skills().finish(skillPlan, "faction shop purchase");
    }
    if (cooldownExpiresNs > 0) {
        character.shopCooldowns[row->crc] = cooldownExpiresNs;
    }

    ++m_counts.purchases;
    result.grantedQuantity = static_cast<std::uint32_t>(grantQty64);
    result.tokensSpent = primaryTokensSpent;
    result.coinSpent = totalCoin;
    result.cooldownExpiresNs = cooldownExpiresNs;

    log::write("shops: character %s purchased %s (%s x%u): tokens=%llu coin=%llu%s",
               character.characterId.c_str(), row->id.c_str(), row->itemId.c_str(), result.grantedQuantity,
               static_cast<unsigned long long>(result.tokensSpent), static_cast<unsigned long long>(result.coinSpent),
               cooldownExpiresNs > 0 ? " (cooldown set)" : "");
    return result;
}

} // namespace soulwarden::backend::world


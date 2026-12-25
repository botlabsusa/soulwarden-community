#include "world/storage_shed.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <sstream>

#include "world/inventory.h"
#include "world/world.h"

namespace soulwarden::backend::world {
namespace {

std::string lower_ascii(std::string_view text) {
    std::string out(text);
    for (char& ch : out) {
        if (ch >= 'A' && ch <= 'Z') {
            ch = static_cast<char>(ch - 'A' + 'a');
        }
    }
    return out;
}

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

} // namespace

const char* storage_error_text(StorageError error) {
    switch (error) {
        case StorageError::none: return "ok";
        case StorageError::unknownCharacter: return "unknown character";
        case StorageError::unknownSettlement: return "unknown settlement";
        case StorageError::sameSettlement: return "source and target settlement are identical";
        case StorageError::badSlot: return "invalid bag slot";
        case StorageError::emptySlot: return "bag slot is empty";
        case StorageError::itemLocked: return "item is locked";
        case StorageError::itemProtected: return "item cannot be moved to storage";
        case StorageError::badQuantity: return "invalid quantity";
        case StorageError::notFound: return "storage item not found";
        case StorageError::weightLimitExceeded: return "storage shed weight limit exceeded";
        case StorageError::bagFull: return "player bag is full";
        case StorageError::unknownItem: return "unknown item in catalog";
        case StorageError::storeFailed: return "database storage error";
    }
    return "unknown storage error";
}

StorageShed::StorageShed(World& world,
                         state::Store& store,
                         const gamedata::ItemCatalog* itemCatalog,
                         const gamedata::HousingData* housingData)
    : m_world(world), m_store(store), m_itemCatalog(itemCatalog), m_housingData(housingData) {}

const std::vector<SettlementInfo>& StorageShed::settlements() {
    static const std::vector<SettlementInfo> kSettlements = {
        {2, "Brightwood", "brightwood"},
        {3, "Great Cleave", "great_cleave"},
        {4, "Everfall", "everfall"},
        {5, "Reekwater", "reekwater"},
        {6, "Windsward", "windsward"},
        {7, "Shattered Mountain", "shattered_mountain"},
        {8, "Ebonscale Reach", "ebonscale_reach"},
        {9, "Elysian Wilds", "elysian_wilds"},
        {10, "Cutlass Keys", "cutlass_keys"},
        {11, "Mourningdale", "mourningdale"},
        {12, "Monarch's Bluffs", "monarchs_bluffs"},
        {13, "Weaver's Fen", "weavers_fen"},
        {14, "Edengrove", "edengrove"},
        {15, "Restless Shore", "restless_shore"},
        {16, "Brimstone Sands", "brimstone_sands"},
        {17, "Nighthaven", "nighthaven"},
    };
    return kSettlements;
}

const SettlementInfo* StorageShed::find_settlement(std::uint32_t settlementId) {
    for (const SettlementInfo& info : settlements()) {
        if (info.id == settlementId) {
            return &info;
        }
    }
    return nullptr;
}

const SettlementInfo* StorageShed::find_settlement_by_name(std::string_view nameOrId) {
    if (nameOrId.empty()) {
        return nullptr;
    }
    std::uint32_t parsedId = 0;
    const auto [ptr, ec] = std::from_chars(nameOrId.data(), nameOrId.data() + nameOrId.size(), parsedId);
    if (ec == std::errc() && ptr == nameOrId.data() + nameOrId.size()) {
        return find_settlement(parsedId);
    }
    const std::string needle = lower_ascii(nameOrId);
    for (const SettlementInfo& info : settlements()) {
        if (lower_ascii(info.name) == needle || lower_ascii(info.slug) == needle) {
            return &info;
        }
    }
    // Convenience alias for First Light -> Elysian Wilds (territory 9).
    if (needle == "first light" || needle == "first_light") {
        return find_settlement(9);
    }
    return nullptr;
}

std::uint64_t StorageShed::item_weight_tenths(std::string_view itemId, std::uint32_t quantity) const {
    if (quantity == 0) {
        return 0;
    }
    std::uint64_t unitWeight = 1;
    if (m_itemCatalog != nullptr) {
        if (const gamedata::ItemDefinition* def = m_itemCatalog->find(itemId)) {
            unitWeight = def->weight;
        }
    }
    return unitWeight * static_cast<std::uint64_t>(quantity);
}

std::uint32_t StorageShed::max_stack_for(std::string_view itemId) const {
    if (m_itemCatalog != nullptr) {
        if (const gamedata::ItemDefinition* def = m_itemCatalog->find(itemId)) {
            return std::max<std::uint32_t>(1, def->maxStack);
        }
    }
    return 10000;
}

std::uint64_t StorageShed::housing_chest_bonus_tenths(const std::string& characterId, std::uint32_t settlementId) const {
    if (m_housingData == nullptr || !m_housingData->loaded()) {
        return 0;
    }
    const auto houses = m_store.list_houses(characterId);
    std::uint64_t bonus = 0;
    for (const state::HouseRow& house : houses) {
        if (house.territoryId != settlementId) {
            continue;
        }
        const auto items = m_store.list_house_items(characterId, house.houseId);
        for (const state::HouseItemRow& placed : items) {
            if (const gamedata::HousingItemRow* hItem = m_housingData->find_item(placed.itemId)) {
                if (hItem->isStorage) {
                    bonus += static_cast<std::uint64_t>(hItem->storageBonus);
                }
            }
        }
    }
    return bonus;
}

std::uint64_t StorageShed::max_weight_tenths(const std::string& characterId, std::uint32_t settlementId) const {
    return kBaseStorageWeightTenths + housing_chest_bonus_tenths(characterId, settlementId);
}

std::uint64_t StorageShed::current_weight_tenths(const std::string& characterId, std::uint32_t settlementId) const {
    const auto rows = m_store.list_storage_items(characterId, settlementId);
    std::uint64_t total = 0;
    for (const state::StorageItemRow& row : rows) {
        total += item_weight_tenths(row.itemId, row.quantity);
    }
    return total;
}

StorageShedSummary StorageShed::shed_summary(const std::string& characterId,
                                             std::uint32_t settlementId,
                                             std::string_view sortMode) const {
    StorageShedSummary summary;
    summary.settlementId = settlementId;
    if (const SettlementInfo* info = find_settlement(settlementId)) {
        summary.settlementName = info->name;
    } else {
        summary.settlementName = "Settlement " + std::to_string(settlementId);
    }
    summary.baseWeightTenths = kBaseStorageWeightTenths;
    summary.housingChestBonusTenths = housing_chest_bonus_tenths(characterId, settlementId);
    summary.maxWeightTenths = summary.baseWeightTenths + summary.housingChestBonusTenths;
    summary.items = m_store.list_storage_items(characterId, settlementId);
    for (const state::StorageItemRow& row : summary.items) {
        summary.currentWeightTenths += item_weight_tenths(row.itemId, row.quantity);
    }
    if (sortMode == "gear_score_desc") {
        std::sort(summary.items.begin(), summary.items.end(), [](const state::StorageItemRow& a, const state::StorageItemRow& b) {
            if (a.gearScore != b.gearScore) return a.gearScore > b.gearScore;
            return a.itemId < b.itemId;
        });
    } else if (sortMode == "gear_score_asc") {
        std::sort(summary.items.begin(), summary.items.end(), [](const state::StorageItemRow& a, const state::StorageItemRow& b) {
            if (a.gearScore != b.gearScore) return a.gearScore < b.gearScore;
            return a.itemId < b.itemId;
        });
    } else if (sortMode == "name") {
        std::sort(summary.items.begin(), summary.items.end(), [](const state::StorageItemRow& a, const state::StorageItemRow& b) {
            return a.itemId < b.itemId;
        });
    }
    return summary;
}

std::vector<StorageShedSummary> StorageShed::all_sheds_summary(const std::string& characterId) const {
    std::vector<StorageShedSummary> out;
    out.reserve(settlements().size());
    for (const SettlementInfo& info : settlements()) {
        out.push_back(shed_summary(characterId, info.id));
    }
    return out;
}

std::vector<state::StorageItemRow> StorageShed::search(const std::string& characterId, std::string_view query) const {
    const auto all = m_store.list_storage_items(characterId);
    if (query.empty()) {
        return all;
    }
    const std::string needle = lower_ascii(query);
    std::vector<state::StorageItemRow> matched;
    for (const state::StorageItemRow& row : all) {
        if (lower_ascii(row.itemId).find(needle) != std::string::npos) {
            matched.push_back(row);
        }
    }
    return matched;
}

bool StorageShed::add_to_shed_rows(const std::string& characterId,
                                   std::uint32_t settlementId,
                                   const std::string& itemId,
                                   std::uint32_t quantity,
                                   std::uint32_t gearScore,
                                   const std::string& perks,
                                   state::StorageItemRow& outRow) {
    const std::uint32_t stackLimit = max_stack_for(itemId);
    auto existing = m_store.list_storage_items(characterId, settlementId);
    std::uint32_t maxSlot = 0;
    for (const state::StorageItemRow& row : existing) {
        maxSlot = std::max(maxSlot, row.slot + 1);
    }

    std::uint32_t remaining = quantity;
    if (stackLimit > 1 && perks.empty()) {
        for (state::StorageItemRow& row : existing) {
            if (remaining == 0) {
                break;
            }
            if (row.itemId == itemId && row.gearScore == gearScore && row.perks.empty() && row.quantity < stackLimit) {
                const std::uint32_t room = stackLimit - row.quantity;
                const std::uint32_t add = std::min(room, remaining);
                row.quantity += add;
                if (!m_store.update_storage_item(characterId, row)) {
                    return false;
                }
                outRow = row;
                remaining -= add;
            }
        }
    }

    while (remaining > 0) {
        const std::uint32_t chunk = std::min(remaining, stackLimit);
        state::StorageItemRow fresh;
        fresh.settlementId = settlementId;
        fresh.itemId = itemId;
        fresh.quantity = chunk;
        fresh.gearScore = gearScore;
        fresh.perks = perks;
        fresh.slot = maxSlot++;
        std::uint64_t newId = 0;
        if (!m_store.insert_storage_item(characterId, fresh, &newId)) {
            return false;
        }
        fresh.storageItemId = newId;
        outRow = fresh;
        remaining -= chunk;
    }
    return true;
}

StorageOpResult StorageShed::deposit(const std::string& characterId,
                                     std::uint32_t settlementId,
                                     std::uint32_t bagSlot,
                                     std::optional<std::uint32_t> quantity) {
    StorageOpResult res;
    if (find_settlement(settlementId) == nullptr) {
        res.error = StorageError::unknownSettlement;
        return res;
    }
    const auto holdings = m_world.inventory().holdings(characterId);
    if (!holdings) {
        res.error = StorageError::unknownCharacter;
        return res;
    }
    if (bagSlot >= holdings->bag.slots.size()) {
        res.error = StorageError::badSlot;
        return res;
    }
    const auto& slotOpt = holdings->bag.slots[bagSlot].item;
    if (!slotOpt) {
        res.error = StorageError::emptySlot;
        return res;
    }
    const ItemInstance item = *slotOpt;
    if ((item.flags & 2U) != 0U) {
        res.error = StorageError::itemLocked;
        return res;
    }
    if (m_itemCatalog != nullptr) {
        if (const gamedata::ItemDefinition* def = m_itemCatalog->find(item.itemId)) {
            if (def->removal_protected()) {
                res.error = StorageError::itemProtected;
                return res;
            }
        }
    }
    const std::uint32_t moveQty = quantity.value_or(item.quantity);
    if (moveQty == 0 || moveQty > item.quantity) {
        res.error = StorageError::badQuantity;
        return res;
    }
    const std::uint64_t curWeight = current_weight_tenths(characterId, settlementId);
    const std::uint64_t maxWeight = max_weight_tenths(characterId, settlementId);
    const std::uint64_t addWeight = item_weight_tenths(item.itemId, moveQty);
    if (curWeight + addWeight > maxWeight) {
        res.error = StorageError::weightLimitExceeded;
        res.currentWeightTenths = curWeight;
        res.maxWeightTenths = maxWeight;
        return res;
    }

    const std::string perksStr = join_perks(item.perks);
    {
        state::Store::Batch batch(m_store);
        if (!batch.open()) {
            res.error = StorageError::storeFailed;
            return res;
        }
        const ItemResult rem = m_world.inventory().remove(characterId, bagSlot, moveQty);
        if (!rem.ok()) {
            res.error = rem.error == ItemError::storeFailed ? StorageError::storeFailed : StorageError::badSlot;
            return res;
        }
        if (!add_to_shed_rows(characterId, settlementId, item.itemId, moveQty, item.gearScore, perksStr, res.item)) {
            res.error = StorageError::storeFailed;
            return res;
        }
        if (!batch.commit()) {
            res.error = StorageError::storeFailed;
            return res;
        }
    }
    res.currentWeightTenths = current_weight_tenths(characterId, settlementId);
    res.maxWeightTenths = maxWeight;
    return res;
}

StorageOpResult StorageShed::withdraw(const std::string& characterId,
                                      std::uint64_t storageItemId,
                                      std::optional<std::uint32_t> quantity) {
    StorageOpResult res;
    if (!m_store.find_character(characterId)) {
        res.error = StorageError::unknownCharacter;
        return res;
    }
    const auto rowOpt = m_store.find_storage_item(characterId, storageItemId);
    if (!rowOpt) {
        res.error = StorageError::notFound;
        return res;
    }
    state::StorageItemRow row = *rowOpt;
    const std::uint32_t moveQty = quantity.value_or(row.quantity);
    if (moveQty == 0 || moveQty > row.quantity) {
        res.error = StorageError::badQuantity;
        return res;
    }

    GiveOptions giveOpts;
    if (row.gearScore > 0) {
        giveOpts.gearScore = row.gearScore;
    }
    const PerkIds perks = split_perks(row.perks);
    if (has_any_perk(perks)) {
        giveOpts.perks = perks;
    }

    {
        state::Store::Batch batch(m_store);
        if (!batch.open()) {
            res.error = StorageError::storeFailed;
            return res;
        }
        const ItemResult given = m_world.inventory().give(characterId, row.itemId, moveQty, giveOpts);
        if (!given.ok()) {
            if (given.error == ItemError::bagFull) {
                res.error = StorageError::bagFull;
            } else if (given.error == ItemError::unknownItem) {
                res.error = StorageError::unknownItem;
            } else {
                res.error = StorageError::storeFailed;
            }
            return res;
        }
        if (moveQty == row.quantity) {
            if (!m_store.delete_storage_item(characterId, row.storageItemId)) {
                res.error = StorageError::storeFailed;
                return res;
            }
            row.quantity = 0;
        } else {
            row.quantity -= moveQty;
            if (!m_store.update_storage_item(characterId, row)) {
                res.error = StorageError::storeFailed;
                return res;
            }
        }
        if (!batch.commit()) {
            res.error = StorageError::storeFailed;
            return res;
        }
    }
    res.item = row;
    res.currentWeightTenths = current_weight_tenths(characterId, row.settlementId);
    res.maxWeightTenths = max_weight_tenths(characterId, row.settlementId);
    return res;
}

StorageOpResult StorageShed::transfer(const std::string& characterId,
                                      std::uint64_t storageItemId,
                                      std::uint32_t targetSettlementId,
                                      std::optional<std::uint32_t> quantity) {
    StorageOpResult res;
    if (find_settlement(targetSettlementId) == nullptr) {
        res.error = StorageError::unknownSettlement;
        return res;
    }
    if (!m_store.find_character(characterId)) {
        res.error = StorageError::unknownCharacter;
        return res;
    }
    const auto rowOpt = m_store.find_storage_item(characterId, storageItemId);
    if (!rowOpt) {
        res.error = StorageError::notFound;
        return res;
    }
    state::StorageItemRow src = *rowOpt;
    if (src.settlementId == targetSettlementId) {
        res.error = StorageError::sameSettlement;
        return res;
    }
    const std::uint32_t moveQty = quantity.value_or(src.quantity);
    if (moveQty == 0 || moveQty > src.quantity) {
        res.error = StorageError::badQuantity;
        return res;
    }

    const std::uint64_t targetCur = current_weight_tenths(characterId, targetSettlementId);
    const std::uint64_t targetMax = max_weight_tenths(characterId, targetSettlementId);
    const std::uint64_t moveWeight = item_weight_tenths(src.itemId, moveQty);
    if (targetCur + moveWeight > targetMax) {
        res.error = StorageError::weightLimitExceeded;
        res.currentWeightTenths = targetCur;
        res.maxWeightTenths = targetMax;
        return res;
    }

    {
        state::Store::Batch batch(m_store);
        if (!batch.open()) {
            res.error = StorageError::storeFailed;
            return res;
        }
        if (moveQty == src.quantity) {
            if (!m_store.delete_storage_item(characterId, src.storageItemId)) {
                res.error = StorageError::storeFailed;
                return res;
            }
        } else {
            src.quantity -= moveQty;
            if (!m_store.update_storage_item(characterId, src)) {
                res.error = StorageError::storeFailed;
                return res;
            }
        }
        if (!add_to_shed_rows(characterId, targetSettlementId, src.itemId, moveQty, src.gearScore, src.perks, res.item)) {
            res.error = StorageError::storeFailed;
            return res;
        }
        if (!batch.commit()) {
            res.error = StorageError::storeFailed;
            return res;
        }
    }
    res.currentWeightTenths = current_weight_tenths(characterId, targetSettlementId);
    res.maxWeightTenths = targetMax;
    return res;
}

StorageOpResult StorageShed::deposit_direct(const std::string& characterId,
                                            std::uint32_t settlementId,
                                            const std::string& itemId,
                                            std::uint32_t quantity,
                                            std::uint32_t gearScore,
                                            const std::string& perks,
                                            bool enforceWeight) {
    StorageOpResult res;
    if (find_settlement(settlementId) == nullptr) {
        res.error = StorageError::unknownSettlement;
        return res;
    }
    if (!m_store.find_character(characterId)) {
        res.error = StorageError::unknownCharacter;
        return res;
    }
    if (quantity == 0) {
        res.error = StorageError::badQuantity;
        return res;
    }
    const std::uint64_t curWeight = current_weight_tenths(characterId, settlementId);
    const std::uint64_t maxWeight = max_weight_tenths(characterId, settlementId);
    const std::uint64_t addWeight = item_weight_tenths(itemId, quantity);
    if (enforceWeight && curWeight + addWeight > maxWeight) {
        res.error = StorageError::weightLimitExceeded;
        res.currentWeightTenths = curWeight;
        res.maxWeightTenths = maxWeight;
        return res;
    }
    {
        state::Store::Batch batch(m_store);
        if (!batch.open()) {
            res.error = StorageError::storeFailed;
            return res;
        }
        if (!add_to_shed_rows(characterId, settlementId, itemId, quantity, gearScore, perks, res.item)) {
            res.error = StorageError::storeFailed;
            return res;
        }
        if (!batch.commit()) {
            res.error = StorageError::storeFailed;
            return res;
        }
    }
    res.currentWeightTenths = current_weight_tenths(characterId, settlementId);
    res.maxWeightTenths = maxWeight;
    return res;
}

nlohmann::json StorageShed::summary_to_json(const StorageShedSummary& summary) const {
    nlohmann::json itemsJson = nlohmann::json::array();
    for (const state::StorageItemRow& row : summary.items) {
        itemsJson.push_back({
            {"storageItemId", row.storageItemId},
            {"settlementId", row.settlementId},
            {"itemId", row.itemId},
            {"quantity", row.quantity},
            {"gearScore", row.gearScore},
            {"perks", row.perks},
            {"slot", row.slot},
            {"weightTenths", item_weight_tenths(row.itemId, row.quantity)},
            {"weight", static_cast<double>(item_weight_tenths(row.itemId, row.quantity)) / 10.0},
        });
    }
    return nlohmann::json{
        {"settlementId", summary.settlementId},
        {"settlementName", summary.settlementName},
        {"baseWeightTenths", summary.baseWeightTenths},
        {"housingChestBonusTenths", summary.housingChestBonusTenths},
        {"maxWeightTenths", summary.maxWeightTenths},
        {"currentWeightTenths", summary.currentWeightTenths},
        {"currentWeight", static_cast<double>(summary.currentWeightTenths) / 10.0},
        {"maxWeight", static_cast<double>(summary.maxWeightTenths) / 10.0},
        {"itemCount", summary.items.size()},
        {"items", itemsJson},
    };
}

} // namespace soulwarden::backend::world


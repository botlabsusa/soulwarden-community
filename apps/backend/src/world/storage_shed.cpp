#include "world/storage_shed.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstring>
#include <limits>
#include <sstream>

#include "gamedata/poi_data.h"
#include "core/logging/log.h"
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
        case StorageError::shedFull: return "storage shed slot limit exceeded";
        case StorageError::bagFull: return "player bag is full";
        case StorageError::unknownItem: return "unknown item in catalog";
        case StorageError::storeFailed: return "database storage error";
    }
    return "unknown storage error";
}

namespace {

constexpr const char* kOpenStorageOption = "OpenStorageOption";
constexpr std::array<std::uint8_t, 8> kStorageInstanceTag = {'S', 'W', 'S', 'H', 'E', 'D', 0x00, 0x01};
constexpr std::size_t kMaxReplicatedStorageKeys = 30;

class StorageShedHandler final : public InteractionHandler {
public:
    explicit StorageShedHandler(StorageShed& shed) : m_shed(shed) {}

    [[nodiscard]] const char* name() const override {
        return "storage shed";
    }
    [[nodiscard]] InteractionVerdict begin(Entity& character, const InteractionContext& context) override {
        return m_shed.begin_interaction(character, context);
    }
    void started(Entity& character, const InteractionContext& context) override {
        m_shed.started_interaction(character, context);
    }
    void end(Entity& character, const InteractionContext& context, InteractionEnd cause) override {
        m_shed.ended_interaction(character, context, cause);
    }

private:
    StorageShed& m_shed;
};

} // namespace

StorageShed::StorageShed(World& world,
                         state::Store& store,
                         const gamedata::ItemCatalog* itemCatalog,
                         const gamedata::HousingData* housingData)
    : m_world(world),
      m_store(store),
      m_itemCatalog(itemCatalog),
      m_housingData(housingData),
      m_handler(std::make_unique<StorageShedHandler>(*this)) {
    world.interactions().register_handler(gamedata::InteractionKind::storage,
                                          gamedata::interaction_option_id(kOpenStorageOption),
                                          *m_handler);
}

StorageShed::~StorageShed() = default;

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

std::uint64_t StorageShed::count_item(const std::string& characterId, std::string_view itemId) const {
    if (characterId.empty() || itemId.empty()) {
        return 0;
    }
    const std::string needle = lower_ascii(itemId);
    std::uint64_t total = 0;
    for (const state::StorageItemRow& row : m_store.list_storage_items(characterId)) {
        if (lower_ascii(row.itemId) == needle) {
            total += row.quantity;
        }
    }
    return total;
}

bool StorageShed::consume_for_craft(const std::string& characterId,
                                    const std::vector<std::pair<std::string, std::uint32_t>>& items) {
    if (items.empty()) {
        return true;
    }
    std::vector<state::StorageItemRow> rows = m_store.list_storage_items(characterId);
    std::vector<std::uint32_t> touchedSettlements;
    for (const auto& [itemId, need] : items) {
        if (need == 0) {
            continue;
        }
        std::uint32_t remaining = need;
        const std::string needle = lower_ascii(itemId);
        for (state::StorageItemRow& row : rows) {
            if (remaining == 0) {
                break;
            }
            if (row.quantity == 0 || lower_ascii(row.itemId) != needle) {
                continue;
            }
            const std::uint32_t take = std::min(remaining, row.quantity);
            row.quantity -= take;
            remaining -= take;
            const bool ok = (row.quantity == 0)
                                ? m_store.delete_storage_item(characterId, row.storageItemId)
                                : m_store.update_storage_item(characterId, row);
            if (!ok) {
                return false;
            }
            if (std::find(touchedSettlements.begin(), touchedSettlements.end(), row.settlementId) == touchedSettlements.end()) {
                touchedSettlements.push_back(row.settlementId);
            }
        }
        if (remaining != 0) {
            return false;
        }
    }
    for (const std::uint32_t sid : touchedSettlements) {
        sync_open_shed_if_active(characterId, sid);
    }
    return true;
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
    const auto existingRows = m_store.list_storage_items(characterId, settlementId);
    if (existingRows.size() + needed_new_slots(existingRows, item.itemId, moveQty, item.gearScore, perksStr) > kMaxStorageSlots) {
        res.error = StorageError::shedFull;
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
    sync_open_shed_if_active(characterId, settlementId);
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
    sync_open_shed_if_active(characterId, row.settlementId);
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
    const auto targetExisting = m_store.list_storage_items(characterId, targetSettlementId);
    if (targetExisting.size() + needed_new_slots(targetExisting, src.itemId, moveQty, src.gearScore, src.perks) > kMaxStorageSlots) {
        res.error = StorageError::shedFull;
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
    sync_open_shed_if_active(characterId, src.settlementId);
    sync_open_shed_if_active(characterId, targetSettlementId);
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

std::uint32_t StorageShed::needed_new_slots(const std::vector<state::StorageItemRow>& existing,
                                            const std::string& itemId,
                                            std::uint32_t quantity,
                                            std::uint32_t gearScore,
                                            const std::string& perks) const {
    const std::uint32_t stackLimit = max_stack_for(itemId);
    std::uint32_t remaining = quantity;
    if (stackLimit > 1 && perks.empty()) {
        for (const state::StorageItemRow& row : existing) {
            if (remaining == 0) {
                break;
            }
            if (row.itemId == itemId && row.gearScore == gearScore && row.perks.empty() && row.quantity < stackLimit) {
                const std::uint32_t room = stackLimit - row.quantity;
                remaining -= std::min(room, remaining);
            }
        }
    }
    if (remaining == 0) {
        return 0;
    }
    return (remaining + stackLimit - 1U) / stackLimit;
}

InstanceId StorageShed::instance_id_for_row(std::uint64_t storageItemId) {
    InstanceId id{};
    std::copy(kStorageInstanceTag.begin(), kStorageInstanceTag.end(), id.begin());
    for (int i = 0; i < 8; ++i) {
        id[8 + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>((storageItemId >> (56 - i * 8)) & 0xFFU);
    }
    return id;
}

std::optional<std::uint64_t> StorageShed::row_id_from_instance(const InstanceId& instance) {
    if (!std::equal(kStorageInstanceTag.begin(), kStorageInstanceTag.end(), instance.begin())) {
        return std::nullopt;
    }
    std::uint64_t id = 0;
    for (int i = 0; i < 8; ++i) {
        id = (id << 8U) | static_cast<std::uint64_t>(instance[8 + static_cast<std::size_t>(i)]);
    }
    if (id == 0) {
        return std::nullopt;
    }
    return id;
}

std::optional<std::uint32_t> StorageShed::settlement_for_object(const gamedata::InteractionObject& object) const {
    if (object.kind != gamedata::InteractionKind::storage) {
        return std::nullopt;
    }
    const gamedata::PoiData* pois = m_world.options().poiData;
    if (pois != nullptr && pois->loaded()) {
        const std::uint16_t territory = pois->territory_at(object.position.x, object.position.y);
        if (find_settlement(territory) != nullptr) {
            return static_cast<std::uint32_t>(territory);
        }
    }
    if (!object.region.empty()) {
        if (const SettlementInfo* info = find_settlement_by_name(object.region)) {
            return info->id;
        }
    }
    return 12U; // Windsward fallback when POI polygons are not loaded (e.g. minimal unit fixtures).
}

std::optional<std::uint32_t> StorageShed::settlement_for_storage_actor(const std::array<std::uint8_t, 16>& actor) const {
    const gamedata::InteractionData* data = m_world.interactions().data();
    if (data == nullptr) {
        return std::nullopt;
    }
    for (const gamedata::InteractionObject& object : data->objects()) {
        if (object.kind == gamedata::InteractionKind::storage && object.actor == actor) {
            return settlement_for_object(object);
        }
    }
    return std::nullopt;
}

bool StorageShed::has_open_shed(const std::string& characterId) const {
    return m_openSheds.find(characterId) != m_openSheds.end();
}

std::optional<OpenShedSession> StorageShed::open_shed(const std::string& characterId) const {
    const auto it = m_openSheds.find(characterId);
    if (it == m_openSheds.end()) {
        return std::nullopt;
    }
    return it->second;
}

ItemInstance StorageShed::row_to_item_instance(const state::StorageItemRow& row) const {
    ItemInstance item;
    item.itemId = row.itemId;
    item.quantity = row.quantity;
    item.gearScore = row.gearScore;
    item.instance = instance_id_for_row(row.storageItemId);
    item.perks = split_perks(row.perks);
    if (m_itemCatalog != nullptr) {
        if (const gamedata::ItemDefinition* def = m_itemCatalog->find(row.itemId)) {
            item.index = def->index;
            item.maxDurability = def->durability;
            item.durability = def->durability;
        }
    }
    const gamedata::PerkData* perkData = m_world.perk_data();
    if (perkData != nullptr) {
        for (std::size_t i = 0; i < kPerkPlaces; ++i) {
            if (!item.perks[i].empty()) {
                if (const gamedata::PerkRow* perk = perkData->find(item.perks[i])) {
                    item.perkIndex[i] = perk->index;
                }
            }
        }
    }
    return item;
}

std::vector<ItemInstance> StorageShed::build_shed_items(const std::string& characterId, std::uint32_t settlementId) const {
    const auto rows = m_store.list_storage_items(characterId, settlementId);
    std::vector<ItemInstance> items;
    items.reserve(rows.size());
    for (const state::StorageItemRow& row : rows) {
        if (row.quantity == 0) {
            continue;
        }
        items.push_back(row_to_item_instance(row));
    }
    return items;
}

void StorageShed::set_panel(Entity& character, std::uint32_t settlementId, std::uint8_t syncReason) {
    Bag panel;
    const auto items = build_shed_items(character.characterId, settlementId);
    panel.slots.reserve(items.size());
    for (const ItemInstance& item : items) {
        BagSlot slot;
        slot.item = item;
        slot.action = syncReason;
        panel.slots.push_back(std::move(slot));
    }
    const Revision revision = m_world.touch(character.id, ComponentKey::selectedContainer);
    panel.reset = revision;
    for (BagSlot& slot : panel.slots) {
        slot.changed = revision;
    }
    character.selectedContainer = std::move(panel);
}

void StorageShed::clear_panel(Entity& character) {
    Bag panel;
    // Spec: a close (2473) or end of use leaves one empty slot in slot 76.
    BagSlot emptySlot;
    emptySlot.item = std::nullopt;
    emptySlot.action = sync::kContainerTransfer;
    const Revision revision = m_world.touch(character.id, ComponentKey::selectedContainer);
    emptySlot.changed = revision;
    panel.reset = revision;
    panel.slots.push_back(std::move(emptySlot));
    character.selectedContainer = std::move(panel);
}

void StorageShed::replicate_storage(Entity& character, const std::array<std::uint8_t, 16>& actor, std::uint32_t settlementId) {
    const auto items = build_shed_items(character.characterId, settlementId);
    const std::uint64_t weightTenths = current_weight_tenths(character.characterId, settlementId);
    const std::uint32_t weightU32 = static_cast<std::uint32_t>(
        std::min<std::uint64_t>(weightTenths, std::numeric_limits<std::uint32_t>::max()));
    const std::uint32_t slotCountU32 = static_cast<std::uint32_t>(items.size());

    auto upsert_key = [&](std::vector<StorageKey>& map) {
        StorageKey key{actor, items};
        auto it = std::find_if(map.begin(), map.end(), [&](const StorageKey& k) { return k.actor == actor; });
        if (it != map.end()) {
            *it = std::move(key);
        } else {
            map.insert(map.begin(), std::move(key));
            if (map.size() > kMaxReplicatedStorageKeys) {
                map.resize(kMaxReplicatedStorageKeys);
            }
        }
    };
    auto upsert_metric = [&](std::vector<StorageMetric>& vec, std::uint32_t value) {
        auto it = std::find_if(vec.begin(), vec.end(), [&](const StorageMetric& m) { return m.actor == actor; });
        if (it != vec.end()) {
            it->value = value;
        } else {
            vec.insert(vec.begin(), StorageMetric{actor, value});
            if (vec.size() > kMaxReplicatedStorageKeys) {
                vec.resize(kMaxReplicatedStorageKeys);
            }
        }
    };

    upsert_key(character.storageMap);
    upsert_metric(character.storageWeights, weightU32);
    upsert_metric(character.storageSlotCounts, slotCountU32);
    m_world.touch(character.id, ComponentKey::globalStorage);
}

void StorageShed::sync_open_shed_if_active(const std::string& characterId, std::uint32_t settlementId) {
    const auto it = m_openSheds.find(characterId);
    if (it == m_openSheds.end() || it->second.settlementId != settlementId) {
        return;
    }
    Entity* character = m_world.find_character(characterId);
    if (character == nullptr) {
        return;
    }
    set_panel(*character, settlementId, it->second.syncReason);
    replicate_storage(*character, it->second.actor, settlementId);
}

void StorageShed::append_replicated_keys(const std::string& characterId, std::vector<StorageKey>& keys) const {
    const auto it = m_openSheds.find(characterId);
    if (it == m_openSheds.end()) {
        return;
    }
    const auto& actor = it->second.actor;
    const auto exists = std::find_if(keys.begin(), keys.end(), [&](const StorageKey& k) { return k.actor == actor; });
    if (exists != keys.end()) {
        return;
    }
    StorageKey shedKey{actor, build_shed_items(characterId, it->second.settlementId)};
    keys.insert(keys.begin(), std::move(shedKey));
    if (keys.size() > kMaxReplicatedStorageKeys) {
        keys.resize(kMaxReplicatedStorageKeys);
    }
}

InteractionVerdict StorageShed::begin_interaction(Entity& character, const InteractionContext& context) {
    (void)character;
    if (context.object == nullptr || context.object->kind != gamedata::InteractionKind::storage) {
        return InteractionVerdict::refused;
    }
    if (!settlement_for_object(*context.object).has_value()) {
        return InteractionVerdict::refused;
    }
    return InteractionVerdict::accepted;
}

void StorageShed::started_interaction(Entity& character, const InteractionContext& context) {
    if (context.object == nullptr) {
        return;
    }
    const std::uint32_t settlementId = settlement_for_object(*context.object).value_or(12U);
    m_openSheds[character.characterId] = OpenShedSession{context.object->actor, settlementId, sync::kContainerTransfer};
    set_panel(character, settlementId, sync::kContainerTransfer);
    replicate_storage(character, context.object->actor, settlementId);
    const std::string mark = log::session_mark(character.owner, character.characterId);
    const log::Context logContext(mark);
    log::write("world: storage shed: character %s opened settlement %u shed", character.characterId.c_str(), settlementId);
}

void StorageShed::ended_interaction(Entity& character, const InteractionContext& context, InteractionEnd cause) {
    (void)context;
    (void)cause;
    if (m_openSheds.erase(character.characterId) == 0) {
        return;
    }
    clear_panel(character);
    const std::string mark = log::session_mark(character.owner, character.characterId);
    const log::Context logContext(mark);
    log::write("world: storage shed: character %s closed shed", character.characterId.c_str());
}

bool StorageShed::set_replicate_storage(const std::string& characterId, const std::array<std::uint8_t, 16>& storageId) {
    Entity* character = m_world.find_character(characterId);
    if (character == nullptr) {
        return false;
    }
    const auto settlementId = settlement_for_storage_actor(storageId);
    if (!settlementId) {
        return false;
    }
    replicate_storage(*character, storageId, *settlementId);
    return true;
}

bool StorageShed::update_storage_session(const std::string& characterId, const std::array<std::uint8_t, 16>& storageId) {
    Entity* character = m_world.find_character(characterId);
    if (character == nullptr) {
        return false;
    }
    const auto it = m_openSheds.find(characterId);
    if (it == m_openSheds.end()) {
        return false;
    }
    const auto settlementId = settlement_for_storage_actor(storageId);
    if (!settlementId) {
        return false;
    }
    it->second.actor = storageId;
    it->second.settlementId = *settlementId;
    it->second.syncReason = kSyncStorageSessionSwitch;
    set_panel(*character, *settlementId, kSyncStorageSessionSwitch);
    replicate_storage(*character, storageId, *settlementId);
    return true;
}

StorageOpResult StorageShed::deposit_by_instance(const std::string& characterId,
                                                 const InstanceId& instance,
                                                 std::uint32_t quantity) {
    StorageOpResult res;
    const auto open = m_openSheds.find(characterId);
    if (open == m_openSheds.end()) {
        res.error = StorageError::notFound;
        return res;
    }
    const auto holdings = m_world.inventory().holdings(characterId);
    if (!holdings) {
        res.error = StorageError::unknownCharacter;
        return res;
    }
    std::optional<std::uint32_t> foundSlot;
    for (std::size_t i = 0; i < holdings->bag.slots.size(); ++i) {
        const auto& slotOpt = holdings->bag.slots[i].item;
        if (slotOpt && slotOpt->instance == instance) {
            foundSlot = static_cast<std::uint32_t>(i);
            break;
        }
    }
    if (!foundSlot) {
        res.error = StorageError::notFound;
        return res;
    }
    const std::optional<std::uint32_t> qty = quantity > 0 ? std::optional<std::uint32_t>(quantity) : std::nullopt;
    return deposit(characterId, open->second.settlementId, *foundSlot, qty);
}

StorageOpResult StorageShed::withdraw_by_instance(const std::string& characterId,
                                                  const InstanceId& instance,
                                                  std::uint32_t quantity) {
    StorageOpResult res;
    const auto open = m_openSheds.find(characterId);
    if (open == m_openSheds.end()) {
        res.error = StorageError::notFound;
        return res;
    }
    const auto rowId = row_id_from_instance(instance);
    if (!rowId) {
        res.error = StorageError::notFound;
        return res;
    }
    const auto rowOpt = m_store.find_storage_item(characterId, *rowId);
    if (!rowOpt || rowOpt->settlementId != open->second.settlementId) {
        res.error = StorageError::notFound;
        return res;
    }
    const std::optional<std::uint32_t> qty = quantity > 0 ? std::optional<std::uint32_t>(quantity) : std::nullopt;
    return withdraw(characterId, *rowId, qty);
}

StorageTakeAllResult StorageShed::take_all_open(const std::string& characterId) {
    StorageTakeAllResult out;
    const auto open = m_openSheds.find(characterId);
    if (open == m_openSheds.end()) {
        out.error = StorageError::notFound;
        return out;
    }
    const auto rows = m_store.list_storage_items(characterId, open->second.settlementId);
    for (const state::StorageItemRow& row : rows) {
        const StorageOpResult r = withdraw(characterId, row.storageItemId, row.quantity);
        if (r.ok()) {
            out.moved += row.quantity;
        } else {
            out.left += row.quantity;
            if (out.error == StorageError::none) {
                out.error = r.error;
            }
            if (r.error == StorageError::bagFull) {
                // Count remaining rows as left and stop.
                continue;
            }
        }
    }
    if (out.moved > 0 && out.left == 0) {
        out.error = StorageError::none;
    }
    return out;
}

} // namespace soulwarden::backend::world


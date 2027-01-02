#include "world/housing.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <unordered_set>

#include "core/logging/log.h"
#include "world/inventory.h"
#include "world/quests.h"
#include "world/statuses.h"
#include "world/skills.h"
#include "world/world.h"

namespace soulwarden::backend::world {
namespace {

/** Asset id of slices/housing/housedatamaster.dynamicslice (subId 2) in client 22469132 assetcatalog.catalog. */
constexpr std::array<std::uint8_t, 16> kHouseDataMasterSliceAsset{
    0x90, 0x1E, 0x86, 0xD0, 0x93, 0xA2, 0x5F, 0x4B, 0xBF, 0xE7, 0x6F, 0x0B, 0x3C, 0xEF, 0x35, 0x4B};
constexpr std::uint32_t kHouseDataMasterSliceSubId = 2;

constexpr std::uint64_t kSecondNs = 1000000000ULL;
constexpr std::uint64_t kMinuteNs = 60ULL * kSecondNs;

StatusSource trophy_status_source() {
    StatusSource src;
    src.kind = StatusSourceKind::command;
    src.id = "housing-trophy";
    return src;
}

} // namespace

const char* housing_error_text(HousingError error) {
    switch (error) {
    case HousingError::none:
        return "ok";
    case HousingError::noData:
        return "no housing data loaded";
    case HousingError::invalidTier:
        return "invalid house tier";
    case HousingError::maxHousesOwned:
        return "maximum 3 houses already owned";
    case HousingError::alreadyOwnsPlot:
        return "already owns a house on this plot";
    case HousingError::alreadyOwnsInTerritory:
        return "already owns a house in this territory";
    case HousingError::notEnoughCoin:
        return "not enough coin";
    case HousingError::houseNotFound:
        return "house not found";
    case HousingError::unknownItem:
        return "unknown housing item";
    case HousingError::notInBag:
        return "housing item not in bag";
    case HousingError::itemCapReached:
        return "house item placement limit reached";
    case HousingError::trophyCapReached:
        return "house trophy limit (5) reached";
    case HousingError::duplicateTrophyType:
        return "duplicate trophy bonus type in same house";
    case HousingError::storageCapReached:
        return "house storage chest limit reached";
    case HousingError::placedItemNotFound:
        return "placed house item not found";
    case HousingError::recallOnCooldown:
        return "recall to house is on cooldown";
    case HousingError::bagFull:
        return "inventory bag is full";
    case HousingError::storeFailed:
        return "database write failed";
    case HousingError::notEnoughAzoth:
        return "not enough Azoth to reset the recall cooldown";
    }
    return "unknown housing error";
}

Housing::Housing(World& world, state::Store& store, const gamedata::HousingData* data)
    : m_world(world), m_store(store), m_data(data) {}

std::uint64_t Housing::now_ns() const {
    return m_world.clock().wall_time_ns(m_world.clock().now());
}

bool Housing::upkeep_active(const state::HouseRow& house) const {
    return house.upkeepPaidUntilNs == 0 || house.upkeepPaidUntilNs > now_ns();
}

const state::HouseRow* Housing::resolve_house(const Entity& character, std::uint64_t houseId) const {
    if (houseId != 0) {
        for (const state::HouseRow& h : character.houses) {
            if (h.houseId == houseId) {
                return &h;
            }
        }
        return nullptr;
    }
    if (character.enteredHouseId != 0) {
        for (const state::HouseRow& h : character.houses) {
            if (h.houseId == character.enteredHouseId) {
                return &h;
            }
        }
    }
    return character.houses.empty() ? nullptr : &character.houses.front();
}

const state::HouseRow* Housing::resolve_house_by_plot(const Entity& character, std::string_view plotKey) const {
    if (plotKey.empty()) {
        return nullptr;
    }
    std::string canonicalId(plotKey);
    if (m_data != nullptr && m_data->loaded()) {
        if (const gamedata::HousePlotRow* plot = m_data->find_plot_by_key(plotKey)) {
            canonicalId = std::to_string(plot->plotId);
        }
    }
    for (const state::HouseRow& h : character.houses) {
        if (h.plotId == plotKey || h.plotId == canonicalId) {
            return &h;
        }
    }
    return nullptr;
}

state::HouseRow* Housing::find_house_mut(Entity& character, std::uint64_t houseId) {
    if (houseId != 0) {
        for (state::HouseRow& h : character.houses) {
            if (h.houseId == houseId) {
                return &h;
            }
        }
        return nullptr;
    }
    if (character.enteredHouseId != 0) {
        for (state::HouseRow& h : character.houses) {
            if (h.houseId == character.enteredHouseId) {
                return &h;
            }
        }
    }
    return character.houses.empty() ? nullptr : &character.houses.front();
}

void Housing::entered(Entity& character) {
    character.houses.clear();
    character.houseItems.clear();
    character.activeTrophyBuffs.clear();
    character.enteredHouseId = 0;
    if (character.characterId.empty()) {
        return;
    }
    character.houses = m_store.list_houses(character.characterId);
    character.houseItems = m_store.list_all_house_items(character.characterId);
    (void)recompute_trophy_buffs(character);
    m_world.touch(character.id, ComponentKey::playerHousing);
}

BuyHouseResult Housing::buy_house(Entity& character, const std::string& plotId, std::uint32_t territoryId,
                                  const std::string& territoryName, std::uint32_t tier, state::WorldPosition position) {
    BuyHouseResult result;
    auto refuse = [&](HousingError e) {
        result.error = e;
        return result;
    };

    if (m_data == nullptr || !m_data->loaded()) {
        return refuse(HousingError::noData);
    }
    std::uint32_t resolvedTerritoryId = territoryId;
    std::string resolvedTerritoryName = territoryName;
    std::uint32_t resolvedTier = tier;
    state::WorldPosition resolvedPosition = position;
    std::string effectivePlotId = plotId;

    if (!plotId.empty()) {
        if (const gamedata::HousePlotRow* plot = m_data->find_plot_by_key(plotId)) {
            effectivePlotId = std::to_string(plot->plotId);
            resolvedTerritoryId = plot->territoryId;
            if (!plot->settlement.empty()) {
                resolvedTerritoryName = plot->settlement;
            }
            resolvedTier = plot->tier;
            resolvedPosition = state::WorldPosition{plot->posX, plot->posY, plot->posZ};
        }
    }

    const gamedata::HouseTypeRow* typeRow = m_data->find_type(resolvedTier);
    if (typeRow == nullptr) {
        return refuse(HousingError::invalidTier);
    }
    if (character.houses.size() >= kMaxHousesPerCharacter) {
        return refuse(HousingError::maxHousesOwned);
    }
    if (effectivePlotId.empty()) {
        effectivePlotId = "plot_" + std::to_string(resolvedTerritoryId) + "_t" + std::to_string(resolvedTier);
    }
    for (const state::HouseRow& existing : character.houses) {
        if (existing.plotId == effectivePlotId) {
            return refuse(HousingError::alreadyOwnsPlot);
        }
        if (resolvedTerritoryId != 0 && existing.territoryId == resolvedTerritoryId) {
            return refuse(HousingError::alreadyOwnsInTerritory);
        }
    }

    const bool firstDiscount = character.houses.empty();
    const std::uint64_t cost = firstDiscount ? (typeRow->costCents / 2ULL) : typeRow->costCents;
    if (character.wallet.coin < cost) {
        return refuse(HousingError::notEnoughCoin);
    }

    const std::uint64_t now = now_ns();
    state::HouseRow row;
    row.plotId = effectivePlotId;
    row.territoryId = resolvedTerritoryId;
    row.territoryName = resolvedTerritoryName;
    row.tier = resolvedTier;
    row.position = resolvedPosition;
    row.purchasedAtNs = now;
    row.upkeepPaidUntilNs = now + kUpkeepPeriodSeconds * kSecondNs;
    row.recallCooldownUntilNs = 0;

    const std::uint64_t newCoin = character.wallet.coin - cost;
    std::uint64_t insertedId = 0;
    {
        state::Store::Batch batch(m_store);
        if (!batch.open()) {
            return refuse(HousingError::storeFailed);
        }
        bool ok = true;
        if (cost > 0) {
            ok = m_store.set_currency(character.characterId, state::kCurrencyCoin, newCoin);
        }
        if (ok) {
            ok = m_store.insert_house(character.characterId, row, &insertedId);
        }
        if (!ok || !batch.commit()) {
            return refuse(HousingError::storeFailed);
        }
    }

    row.houseId = insertedId;
    if (cost > 0) {
        m_world.inventory().coin_written(character.characterId, newCoin);
    }
    character.houses.push_back(row);
    character.enteredHouseId = row.houseId;
    ++m_counts.housesBought;
    sync_house_data_entity(character);

    result.house = row;
    result.coinSpent = cost;
    result.firstHouseDiscount = firstDiscount;
    m_world.quests().progression_changed(character); // Phase 14B: TaskHouseScore.
    return result;
}

HousingError Housing::abandon_house(Entity& character, std::uint64_t houseId) {
    const state::HouseRow* house = resolve_house(character, houseId);
    if (house == nullptr) {
        return HousingError::houseNotFound;
    }
    const std::uint64_t targetId = house->houseId;

    // Collect items placed in this house to return to bag best-effort.
    std::vector<QuestItemAction> returns;
    for (const state::HouseItemRow& item : character.houseItems) {
        if (item.houseId == targetId) {
            QuestItemAction give;
            give.give = true;
            give.item.itemId = item.itemId;
            give.item.quantity = 1;
            returns.push_back(std::move(give));
        }
    }

    std::optional<Inventory::Plan> returnPlan;
    if (!returns.empty()) {
        Inventory::Plan plan = m_world.inventory().plan_quest_items(character.characterId, returns, nullptr);
        if (plan.ok()) {
            returnPlan = std::move(plan);
        }
    }

    {
        state::Store::Batch batch(m_store);
        if (!batch.open()) {
            return HousingError::storeFailed;
        }
        bool ok = m_store.delete_house(character.characterId, targetId);
        if (ok && returnPlan.has_value()) {
            ok = m_world.inventory().write(*returnPlan, std::nullopt);
        }
        if (!ok || !batch.commit()) {
            return HousingError::storeFailed;
        }
    }

    if (returnPlan.has_value()) {
        (void)m_world.inventory().finish(*returnPlan, "abandon house return");
    }
    character.houses.erase(
        std::remove_if(character.houses.begin(), character.houses.end(),
                       [targetId](const state::HouseRow& h) { return h.houseId == targetId; }),
        character.houses.end());
    character.houseItems.erase(
        std::remove_if(character.houseItems.begin(), character.houseItems.end(),
                       [targetId](const state::HouseItemRow& it) { return it.houseId == targetId; }),
        character.houseItems.end());
    if (character.enteredHouseId == targetId) {
        character.enteredHouseId = 0;
        despawn_house_data_entity(character);
    } else {
        m_world.touch(character.id, ComponentKey::playerHousing);
    }
    ++m_counts.housesAbandoned;
    (void)recompute_trophy_buffs(character);
    return HousingError::none;
}

void Housing::sync_house_data_entity(Entity& character) {
    if (character.enteredHouseId == 0) {
        despawn_house_data_entity(character);
        return;
    }
    Entity* obj = character.houseDataEntityId != 0 ? m_world.find(character.houseDataEntityId) : nullptr;
    if (obj == nullptr) {
        ObjectBody body;
        body.asset = kHouseDataMasterSliceAsset;
        body.subId = kHouseDataMasterSliceSubId;
        body.spawned = true;
        body.houseDataEntity = true;
        body.houseDataOwnerCharacterId = character.characterId;
        body.houseDataHouseId = character.enteredHouseId;
        Entity& spawned = m_world.spawn_object(body, character.position);
        spawned.name = "housedata";
        character.houseDataEntityId = spawned.id;
        obj = &spawned;
    }
    obj->object.houseDataOwnerCharacterId = character.characterId;
    obj->object.houseDataHouseId = character.enteredHouseId;
    obj->object.houseDataItems.clear();
    const gamedata::ItemCatalog* catalog = m_world.options().itemCatalog;
    for (const state::HouseItemRow& row : character.houseItems) {
        if (row.houseId != character.enteredHouseId) {
            continue;
        }
        HouseDataItemSnapshot snap;
        snap.posX = row.posX;
        snap.posY = row.posY;
        snap.posZ = row.posZ;
        snap.rotX = row.rotX;
        snap.rotY = row.rotY;
        snap.rotZ = row.rotZ;
        snap.rotW = row.rotW;
        if (catalog != nullptr) {
            if (const gamedata::ItemDefinition* def = catalog->find(row.itemId); def != nullptr) {
                snap.itemIndex = def->index;
            }
        }
        snap.state = 0U;
        obj->object.houseDataItems.push_back(snap);
    }
    m_world.touch(obj->id, ComponentKey::houseData);
    m_world.touch(character.id, ComponentKey::playerHousing);
}

void Housing::despawn_house_data_entity(Entity& character) {
    if (character.houseDataEntityId != 0) {
        const EntityId eid = character.houseDataEntityId;
        character.houseDataEntityId = 0;
        m_world.remove_object(eid);
    }
    m_world.touch(character.id, ComponentKey::playerHousing);
}

HousingError Housing::enter_house(Entity& character, std::uint64_t houseId) {
    const state::HouseRow* house = resolve_house(character, houseId);
    if (house == nullptr) {
        return HousingError::houseNotFound;
    }
    character.enteredHouseId = house->houseId;
    sync_house_data_entity(character);
    return HousingError::none;
}

void Housing::exit_house(Entity& character) {
    character.enteredHouseId = 0;
    despawn_house_data_entity(character);
}

void Housing::on_disconnect(Entity& character) {
    exit_house(character);
}

std::uint64_t Housing::taxes_due(const Entity& character, std::uint64_t houseId) const {
    const state::HouseRow* house = resolve_house(character, houseId);
    if (house == nullptr || m_data == nullptr || !m_data->loaded()) {
        return 0;
    }
    const gamedata::HouseTypeRow* typeRow = m_data->find_type(house->tier);
    return typeRow != nullptr ? typeRow->upkeepCents : 0;
}

PayUpkeepResult Housing::pay_upkeep(Entity& character, std::uint64_t houseId) {
    PayUpkeepResult result;
    auto refuse = [&](HousingError e) {
        result.error = e;
        return result;
    };

    if (m_data == nullptr || !m_data->loaded()) {
        return refuse(HousingError::noData);
    }
    state::HouseRow* house = find_house_mut(character, houseId);
    if (house == nullptr) {
        return refuse(HousingError::houseNotFound);
    }
    const gamedata::HouseTypeRow* typeRow = m_data->find_type(house->tier);
    if (typeRow == nullptr) {
        return refuse(HousingError::invalidTier);
    }
    const std::uint64_t cost = typeRow->upkeepCents;
    if (character.wallet.coin < cost) {
        return refuse(HousingError::notEnoughCoin);
    }

    const std::uint64_t now = now_ns();
    const std::uint64_t base = std::max(now, house->upkeepPaidUntilNs);
    const std::uint64_t newPaidUntil = base + kUpkeepPeriodSeconds * kSecondNs;
    const std::uint64_t newCoin = character.wallet.coin - cost;

    state::HouseRow updated = *house;
    updated.upkeepPaidUntilNs = newPaidUntil;
    {
        state::Store::Batch batch(m_store);
        if (!batch.open()) {
            return refuse(HousingError::storeFailed);
        }
        bool ok = true;
        if (cost > 0) {
            ok = m_store.set_currency(character.characterId, state::kCurrencyCoin, newCoin);
        }
        if (ok) {
            ok = m_store.update_house(character.characterId, updated);
        }
        if (!ok || !batch.commit()) {
            return refuse(HousingError::storeFailed);
        }
    }

    house->upkeepPaidUntilNs = newPaidUntil;
    if (cost > 0) {
        m_world.inventory().coin_written(character.characterId, newCoin);
    }
    ++m_counts.upkeepsPaid;
    (void)recompute_trophy_buffs(character);

    result.houseId = house->houseId;
    result.coinSpent = cost;
    result.upkeepPaidUntilNs = newPaidUntil;
    return result;
}

RecallHouseResult Housing::recall_to_house(Entity& character, std::uint64_t houseId) {
    RecallHouseResult result;
    auto refuse = [&](HousingError e) {
        result.error = e;
        return result;
    };

    state::HouseRow* house = find_house_mut(character, houseId);
    if (house == nullptr) {
        return refuse(HousingError::houseNotFound);
    }

    const bool freeSolo = m_world.solo_tuning().freeFastTravelAndRespec;
    const std::uint64_t now = now_ns();
    if (!freeSolo && house->recallCooldownUntilNs > now) {
        result.cooldownUntilNs = house->recallCooldownUntilNs;
        return refuse(HousingError::recallOnCooldown);
    }

    const TravelResult tr = m_world.travel(character.characterId, house->position, TravelScreen::automatic);
    if (tr.error != TravelError::none) {
        return refuse(HousingError::storeFailed);
    }

    std::uint32_t cooldownMinutes = 240;
    if (m_data != nullptr && m_data->loaded()) {
        if (const gamedata::HouseTypeRow* typeRow = m_data->find_type(house->tier)) {
            cooldownMinutes = typeRow->recallCooldownMinutes;
        }
    }
    const std::uint64_t nextCooldown = freeSolo ? 0ULL : (now + static_cast<std::uint64_t>(cooldownMinutes) * kMinuteNs);
    state::HouseRow updated = *house;
    updated.recallCooldownUntilNs = nextCooldown;
    if (!m_store.update_house(character.characterId, updated)) {
        return refuse(HousingError::storeFailed);
    }
    house->recallCooldownUntilNs = nextCooldown;
    character.enteredHouseId = house->houseId;
    ++m_counts.recalls;

    result.houseId = house->houseId;
    result.destination = house->position;
    result.cooldownUntilNs = nextCooldown;
    result.freeSoloRecall = freeSolo;
    return result;
}

HousingError Housing::reset_recall_cooldown(Entity& character, std::uint64_t houseId) {
    state::HouseRow* house = find_house_mut(character, houseId);
    if (house == nullptr) {
        return HousingError::houseNotFound;
    }
    // Phase 5E: a reset of an active cooldown costs 10 to 50 Azoth by the remaining share, unless freeFastTravelAndRespec is on.
    std::uint64_t azothCost = 0;
    const std::uint64_t now = now_ns();
    if (!m_world.solo_tuning().freeFastTravelAndRespec && house->recallCooldownUntilNs > now) {
        std::uint32_t cooldownMinutes = 240;
        if (m_data != nullptr && m_data->loaded()) {
            if (const gamedata::HouseTypeRow* typeRow = m_data->find_type(house->tier)) {
                cooldownMinutes = typeRow->recallCooldownMinutes;
            }
        }
        const double full = static_cast<double>(cooldownMinutes) * static_cast<double>(kMinuteNs);
        const double fraction = full > 0.0 ? std::clamp(static_cast<double>(house->recallCooldownUntilNs - now) / full, 0.0, 1.0) : 1.0;
        azothCost = static_cast<std::uint64_t>(std::clamp(std::lround(10.0 + 40.0 * fraction), 10L, 50L));
        if (Skills::balance(character.skills, kAzothCurrency) < azothCost) {
            log::write("housing: character %s cannot reset the recall cooldown of house %llu: %llu Azoth needed, %llu available",
                       character.characterId.c_str(), static_cast<unsigned long long>(houseId),
                       static_cast<unsigned long long>(azothCost),
                       static_cast<unsigned long long>(Skills::balance(character.skills, kAzothCurrency)));
            return HousingError::notEnoughAzoth;
        }
    }
    // Code review of Phase 5-6: the Azoth is taken before the cooldown is cleared, so a failed payment never gives a free reset, and a
    // failed write of the house gives the Azoth back.
    Skills& skills = m_world.skills();
    if (azothCost > 0) {
        Skills::Plan pay = skills.plan_none(character.characterId);
        if (!pay.ok() || skills.add_balance(pay, kAzothCurrency, -static_cast<std::int64_t>(azothCost), 0) != ProgressError::none
            || !skills.write(pay)) {
            return HousingError::storeFailed;
        }
        (void)skills.finish(pay, "the Azoth cost of a recall cooldown reset");
    }
    state::HouseRow updated = *house;
    updated.recallCooldownUntilNs = 0;
    if (!m_store.update_house(character.characterId, updated)) {
        if (azothCost > 0) {
            Skills::Plan refund = skills.plan_none(character.characterId);
            if (refund.ok()
                && skills.add_balance(refund, kAzothCurrency, static_cast<std::int64_t>(azothCost), std::numeric_limits<std::uint64_t>::max())
                       == ProgressError::none
                && skills.write(refund)) {
                (void)skills.finish(refund, "the refund of a failed recall cooldown reset");
            }
        }
        return HousingError::storeFailed;
    }
    house->recallCooldownUntilNs = 0;
    if (azothCost > 0) {
        m_counts.resetAzothPaid += azothCost;
    }
    ++m_counts.cooldownResets;
    log::write("housing: character %s reset the recall cooldown of house %llu for %llu Azoth", character.characterId.c_str(),
               static_cast<unsigned long long>(houseId), static_cast<unsigned long long>(azothCost));
    return HousingError::none;
}

PlaceHouseItemResult Housing::place_item(Entity& character, std::uint64_t houseId, std::string_view itemId,
                                         float posX, float posY, float posZ,
                                         float rotX, float rotY, float rotZ, float rotW) {
    PlaceHouseItemResult result;
    auto refuse = [&](HousingError e) {
        result.error = e;
        return result;
    };

    if (m_data == nullptr || !m_data->loaded()) {
        return refuse(HousingError::noData);
    }
    const state::HouseRow* house = resolve_house(character, houseId);
    if (house == nullptr) {
        return refuse(HousingError::houseNotFound);
    }
    const gamedata::HouseTypeRow* typeRow = m_data->find_type(house->tier);
    if (typeRow == nullptr) {
        return refuse(HousingError::invalidTier);
    }
    const gamedata::HousingItemRow* itemRow = m_data->find_item(itemId);
    if (itemRow == nullptr) {
        return refuse(HousingError::unknownItem);
    }

    std::uint32_t totalInHouse = 0;
    std::uint32_t trophiesInHouse = 0;
    std::uint32_t storageInHouse = 0;
    for (const state::HouseItemRow& placed : character.houseItems) {
        if (placed.houseId != house->houseId) {
            continue;
        }
        ++totalInHouse;
        if (placed.isTrophy) {
            ++trophiesInHouse;
            if (itemRow->isTrophy && !itemRow->trophyGroup.empty() && placed.trophyGroup == itemRow->trophyGroup) {
                return refuse(HousingError::duplicateTrophyType);
            }
        }
        if (const gamedata::HousingItemRow* existingMeta = m_data->find_item(placed.itemId);
            existingMeta != nullptr && existingMeta->isStorage) {
            ++storageInHouse;
        }
    }

    if (totalInHouse >= typeRow->maxItems) {
        return refuse(HousingError::itemCapReached);
    }
    const std::uint32_t maxTrophies = typeRow->maxTrophies > 0 ? typeRow->maxTrophies : kDefaultMaxTrophiesPerHouse;
    if (itemRow->isTrophy && trophiesInHouse >= maxTrophies) {
        return refuse(HousingError::trophyCapReached);
    }
    if (itemRow->isStorage && storageInHouse >= typeRow->maxStorageChests) {
        return refuse(HousingError::storageCapReached);
    }

    if (Inventory::count(character, itemRow->id) < 1) {
        return refuse(HousingError::notInBag);
    }

    QuestItemAction take;
    take.give = false;
    take.item.itemId = itemRow->id;
    take.item.quantity = 1;
    Inventory::Plan itemPlan = m_world.inventory().plan_quest_items(character.characterId, {take}, nullptr);
    if (!itemPlan.ok()) {
        return refuse(HousingError::notInBag);
    }

    state::HouseItemRow placedRow;
    placedRow.houseId = house->houseId;
    placedRow.itemId = itemRow->id;
    placedRow.posX = posX;
    placedRow.posY = posY;
    placedRow.posZ = posZ;
    placedRow.rotX = rotX;
    placedRow.rotY = rotY;
    placedRow.rotZ = rotZ;
    placedRow.rotW = rotW;
    placedRow.isTrophy = itemRow->isTrophy;
    placedRow.trophyGroup = itemRow->trophyGroup;
    placedRow.trophyBuffId = itemRow->statusEffectId;

    std::uint64_t insertedInstanceId = 0;
    {
        state::Store::Batch batch(m_store);
        if (!batch.open()) {
            return refuse(HousingError::storeFailed);
        }
        bool ok = m_world.inventory().write(itemPlan, std::nullopt);
        if (ok) {
            ok = m_store.insert_house_item(character.characterId, placedRow, &insertedInstanceId);
        }
        if (!ok || !batch.commit()) {
            return refuse(HousingError::storeFailed);
        }
    }

    placedRow.instanceId = insertedInstanceId;
    (void)m_world.inventory().finish(itemPlan, "place housing item");
    character.houseItems.push_back(placedRow);
    ++m_counts.itemsPlaced;

    result.item = placedRow;
    result.activeTrophyBuffCount = recompute_trophy_buffs(character);
    m_world.quests().progression_changed(character); // Phase 14B: TaskHouseScore.
    if (character.enteredHouseId == placedRow.houseId) {
        sync_house_data_entity(character);
    }
    return result;
}

PlaceHouseItemResult Housing::place_item_from_slot(Entity& character, std::uint64_t houseId, std::uint32_t bagSlot,
                                                   float posX, float posY, float posZ,
                                                   float rotX, float rotY, float rotZ, float rotW) {
    PlaceHouseItemResult result;
    if (bagSlot < character.bag.slots.size() && character.bag.slots[bagSlot].item.has_value()) {
        return place_item(character, houseId, character.bag.slots[bagSlot].item->itemId, posX, posY, posZ,
                          rotX, rotY, rotZ, rotW);
    }
    result.error = HousingError::notInBag;
    return result;
}

HousingError Housing::move_item(Entity& character, std::uint64_t houseId, std::uint64_t instanceId,
                                float posX, float posY, float posZ,
                                float rotX, float rotY, float rotZ, float rotW) {
    const state::HouseRow* house = resolve_house(character, houseId);
    if (house == nullptr) {
        return HousingError::houseNotFound;
    }
    state::HouseItemRow* target = nullptr;
    for (state::HouseItemRow& item : character.houseItems) {
        if (item.houseId == house->houseId && item.instanceId == instanceId) {
            target = &item;
            break;
        }
    }
    if (target == nullptr) {
        return HousingError::placedItemNotFound;
    }
    if (!m_store.update_house_item_transform(character.characterId, instanceId, posX, posY, posZ, rotX, rotY, rotZ, rotW)) {
        return HousingError::storeFailed;
    }
    target->posX = posX;
    target->posY = posY;
    target->posZ = posZ;
    target->rotX = rotX;
    target->rotY = rotY;
    target->rotZ = rotZ;
    target->rotW = rotW;
    ++m_counts.itemsMoved;
    if (character.enteredHouseId == house->houseId) {
        sync_house_data_entity(character);
    }
    return HousingError::none;
}

RemoveHouseItemResult Housing::remove_item(Entity& character, std::uint64_t houseId, std::uint64_t instanceId) {
    RemoveHouseItemResult result;
    auto refuse = [&](HousingError e) {
        result.error = e;
        return result;
    };

    const state::HouseRow* house = resolve_house(character, houseId);
    if (house == nullptr) {
        return refuse(HousingError::houseNotFound);
    }
    auto it = std::find_if(character.houseItems.begin(), character.houseItems.end(),
                           [&](const state::HouseItemRow& row) {
                               return row.houseId == house->houseId && row.instanceId == instanceId;
                           });
    if (it == character.houseItems.end()) {
        return refuse(HousingError::placedItemNotFound);
    }
    const std::string itemId = it->itemId;

    QuestItemAction give;
    give.give = true;
    give.item.itemId = itemId;
    give.item.quantity = 1;
    Inventory::Plan itemPlan = m_world.inventory().plan_quest_items(character.characterId, {give}, nullptr);
    if (!itemPlan.ok()) {
        return refuse(itemPlan.error == ItemError::bagFull ? HousingError::bagFull : HousingError::storeFailed);
    }

    {
        state::Store::Batch batch(m_store);
        if (!batch.open()) {
            return refuse(HousingError::storeFailed);
        }
        bool ok = m_store.delete_house_item(character.characterId, instanceId);
        if (ok) {
            ok = m_world.inventory().write(itemPlan, std::nullopt);
        }
        if (!ok || !batch.commit()) {
            return refuse(HousingError::storeFailed);
        }
    }

    character.houseItems.erase(it);
    (void)m_world.inventory().finish(itemPlan, "remove housing item");
    ++m_counts.itemsRemoved;

    result.instanceId = instanceId;
    result.itemId = itemId;
    result.activeTrophyBuffCount = recompute_trophy_buffs(character);
    if (character.enteredHouseId == house->houseId) {
        sync_house_data_entity(character);
    }
    return result;
}

HousingError Housing::remove_all_furniture(Entity& character, std::uint64_t houseId) {
    const state::HouseRow* house = resolve_house(character, houseId);
    if (house == nullptr) {
        return HousingError::houseNotFound;
    }
    const std::uint64_t targetId = house->houseId;

    std::vector<QuestItemAction> returns;
    for (const state::HouseItemRow& item : character.houseItems) {
        if (item.houseId == targetId) {
            QuestItemAction give;
            give.give = true;
            give.item.itemId = item.itemId;
            give.item.quantity = 1;
            returns.push_back(std::move(give));
        }
    }
    if (returns.empty()) {
        return HousingError::none;
    }

    Inventory::Plan itemPlan = m_world.inventory().plan_quest_items(character.characterId, returns, nullptr);
    if (!itemPlan.ok()) {
        return itemPlan.error == ItemError::bagFull ? HousingError::bagFull : HousingError::storeFailed;
    }

    {
        state::Store::Batch batch(m_store);
        if (!batch.open()) {
            return HousingError::storeFailed;
        }
        bool ok = m_store.delete_all_house_items(character.characterId, targetId);
        if (ok) {
            ok = m_world.inventory().write(itemPlan, std::nullopt);
        }
        if (!ok || !batch.commit()) {
            return HousingError::storeFailed;
        }
    }

    character.houseItems.erase(
        std::remove_if(character.houseItems.begin(), character.houseItems.end(),
                       [targetId](const state::HouseItemRow& it) { return it.houseId == targetId; }),
        character.houseItems.end());
    (void)m_world.inventory().finish(itemPlan, "remove all housing items");
    m_counts.itemsRemoved += returns.size();
    (void)recompute_trophy_buffs(character);
    if (character.enteredHouseId == targetId) {
        sync_house_data_entity(character);
    }
    return HousingError::none;
}

std::size_t Housing::recompute_trophy_buffs(Entity& character) {
    const StatusSource src = trophy_status_source();
    (void)m_world.statuses().remove_source(character, src, StatusEnd::source);
    character.activeTrophyBuffs.clear();

    for (const state::HouseRow& house : character.houses) {
        if (!upkeep_active(house)) {
            continue;
        }
        std::uint32_t maxTrophies = kDefaultMaxTrophiesPerHouse;
        if (m_data != nullptr && m_data->loaded()) {
            if (const gamedata::HouseTypeRow* typeRow = m_data->find_type(house.tier)) {
                if (typeRow->maxTrophies > 0) {
                    maxTrophies = typeRow->maxTrophies;
                }
            }
        }
        std::uint32_t count = 0;
        std::unordered_set<std::string> groupsInHouse;
        for (const state::HouseItemRow& item : character.houseItems) {
            if (item.houseId != house.houseId || !item.isTrophy || item.trophyBuffId.empty()) {
                continue;
            }
            if (count >= maxTrophies) {
                break;
            }
            if (!item.trophyGroup.empty() && !groupsInHouse.insert(item.trophyGroup).second) {
                continue;
            }
            ++count;
            character.activeTrophyBuffs.push_back(item.trophyBuffId);
            // Phase 21G/21K: the six season XP trophies (Season5..Season10_TrophySeasonXPBonus) have no status row in the status data of
            // this build; they stay listed in activeTrophyBuffs and SeasonManager::season_xp_trophy_bonus reads them (+10% Season XP each, max +30%).
            StatusApply how;
            how.permanent = true;
            how.source = src;
            (void)m_world.statuses().apply(character, item.trophyBuffId, how);
        }
    }
    ++m_counts.trophyRecomputes;
    return character.activeTrophyBuffs.size();
}

} // namespace soulwarden::backend::world


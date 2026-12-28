#include "world/fishing.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <vector>

#include "world/inventory.h"
#include "world/progress.h"
#include "world/skills.h"
#include "world/solo_tuning.h"
#include "world/world.h"

namespace soulwarden::backend::world {

const char* fishing_phase_text(FishingPhase phase) {
    switch (phase) {
    case FishingPhase::none: return "none";
    case FishingPhase::equipped: return "equipped";
    case FishingPhase::baitBoxOpen: return "bait_box_open";
    case FishingPhase::casting: return "casting";
    case FishingPhase::waitingForBite: return "waiting_for_bite";
    case FishingPhase::biteWindow: return "bite_window";
    case FishingPhase::hooked: return "hooked";
    case FishingPhase::reeling: return "reeling";
    case FishingPhase::caught: return "caught";
    }
    return "unknown";
}

const char* fishing_error_text(FishingError error) {
    switch (error) {
    case FishingError::none: return "ok";
    case FishingError::noData: return "fishing data not loaded";
    case FishingError::notInStance: return "not in fishing stance";
    case FishingError::unknownBait: return "unknown bait item";
    case FishingError::baitNotInBag: return "bait not in inventory";
    case FishingError::invalidState: return "invalid fishing state transition";
    case FishingError::noCatchablePool: return "no catchable fish in water pool";
    case FishingError::inventoryFailed: return "inventory update failed";
    }
    return "unknown";
}

Fishing::Fishing(World& world, state::Store& store, const gamedata::FishingData* data)
    : m_world(world), m_store(store), m_data(data) {}

void Fishing::entered(Entity& character) {
    (void)ensure_session(character.characterId);
}

void Fishing::left(const std::string& characterId) {
    m_sessions.erase(characterId);
}

const FishingSessionState* Fishing::session(const std::string& characterId) const {
    const auto it = m_sessions.find(characterId);
    return it == m_sessions.end() ? nullptr : &it->second;
}

namespace {

constexpr double kGramsPerPound = 453.59237;

std::int64_t lbs_to_grams(float lbs) {
    return std::max<std::int64_t>(1, static_cast<std::int64_t>(std::llround(static_cast<double>(lbs) * kGramsPerPound)));
}

float grams_to_lbs(std::int64_t grams) {
    return static_cast<float>(static_cast<double>(grams) / kGramsPerPound);
}

} // namespace

FishingSessionState& Fishing::ensure_session(const std::string& characterId) {
    auto [it, inserted] = m_sessions.emplace(characterId, FishingSessionState{});
    if (inserted) {
        const auto rows = m_store.list_fishing_records(characterId);
        for (const auto& row : rows) {
            it->second.personalBestLbs[row.itemId] = grams_to_lbs(row.bestWeightGrams);
            it->second.totalCatches += row.catchCount;
        }
    }
    return it->second;
}

FishingError Fishing::enter_stance(Entity& character) {
    if (m_data == nullptr || !m_data->loaded()) {
        return FishingError::noData;
    }
    auto& st = ensure_session(character.characterId);
    const bool wasOut = st.phase != FishingPhase::none;
    st.phase = FishingPhase::equipped;
    st.baitBoxOpen = false;
    if (!wasOut) {
        m_world.quests().fishing_action(character, "equip"); // Phase 13A: TaskFishingEquip.
    }
    return FishingError::none;
}

void Fishing::exit_stance(Entity& character) {
    auto& st = ensure_session(character.characterId);
    st.phase = FishingPhase::none;
    st.baitBoxOpen = false;
    st.pendingCatchableId.clear();
    st.pendingCatchableCrc = 0;
}

FishingError Fishing::open_bait_box(Entity& character) {
    if (m_data == nullptr || !m_data->loaded()) {
        return FishingError::noData;
    }
    auto& st = ensure_session(character.characterId);
    if (st.phase == FishingPhase::none) {
        st.phase = FishingPhase::equipped;
    }
    st.baitBoxOpen = true;
    st.phase = FishingPhase::baitBoxOpen;
    return FishingError::none;
}

void Fishing::close_bait_box(Entity& character) {
    auto& st = ensure_session(character.characterId);
    st.baitBoxOpen = false;
    if (st.phase == FishingPhase::baitBoxOpen) {
        st.phase = FishingPhase::equipped;
    }
}

FishingBaitResult Fishing::apply_bait_by_crc(Entity& character, std::uint32_t baitCrc) {
    FishingBaitResult res;
    if (m_data == nullptr || !m_data->loaded()) {
        res.error = FishingError::noData;
        return res;
    }
    if (baitCrc == 0) {
        auto& st = ensure_session(character.characterId);
        st.equippedBaitId.clear();
        st.equippedBaitCrc = 0;
        return res;
    }
    const auto* row = m_data->find_bait_by_crc(baitCrc);
    if (row == nullptr) {
        res.error = FishingError::unknownBait;
        return res;
    }
    return apply_bait(character, row->id);
}

FishingBaitResult Fishing::apply_bait(Entity& character, std::string_view baitId) {
    FishingBaitResult res;
    if (m_data == nullptr || !m_data->loaded()) {
        res.error = FishingError::noData;
        return res;
    }
    auto& st = ensure_session(character.characterId);
    if (baitId.empty()) {
        st.equippedBaitId.clear();
        st.equippedBaitCrc = 0;
        return res;
    }
    const auto* row = m_data->find_bait(baitId);
    if (row == nullptr) {
        res.error = FishingError::unknownBait;
        return res;
    }
    if (Inventory::count(character, row->id) < 1) {
        res.error = FishingError::baitNotInBag;
        return res;
    }
    st.equippedBaitId = row->id;
    st.equippedBaitCrc = row->crc;
    if (st.phase == FishingPhase::none) {
        st.phase = FishingPhase::equipped;
    }
    res.baitId = row->id;
    res.baitCrc = row->crc;
    res.category = row->category;
    return res;
}

FishingCastResult Fishing::cast(Entity& character,
                                state::WorldPosition bobberPosition,
                                float castDistanceMeters,
                                std::string_view waterTypeOverride) {
    FishingCastResult res;
    if (m_data == nullptr || !m_data->loaded()) {
        res.error = FishingError::noData;
        return res;
    }
    auto& st = ensure_session(character.characterId);
    if (st.phase == FishingPhase::none) {
        st.phase = FishingPhase::equipped;
    }
    st.baitBoxOpen = false;
    st.castDistanceMeters = std::clamp(castDistanceMeters, 1.0F, 30.0F);
    st.bobberPosition = bobberPosition;

    // Resolve water type & hotspot status: explicit hotspot id or deep-water hotspot cast (Phase 14B).
    const gamedata::FishingWaterRow* water = nullptr;
    bool inHotspot = false;
    if (!waterTypeOverride.empty()) {
        water = m_data->find_water(waterTypeOverride);
        inHotspot = (m_data->find_hotspot(waterTypeOverride) != nullptr);
    }
    if (!inHotspot && !m_data->hotspots().empty() && st.castDistanceMeters >= 8.0F) {
        inHotspot = true;
    }
    st.inHotspot = inHotspot;
    if (water == nullptr) {
        bool preferSalt = false;
        if (!st.equippedBaitId.empty()) {
            if (const auto* bait = m_data->find_bait(st.equippedBaitId)) {
                preferSalt = (bait->category == "SALT WATER");
            }
        }
        const std::string depthSuffix =
            st.castDistanceMeters >= 11.0F ? "Deep" : (st.castDistanceMeters <= 5.5F ? "VeryShallow" : "Shallow");
        const std::string wid = std::string(preferSalt ? "SaltWater_" : "FreshWater_") + depthSuffix;
        water = m_data->find_water(wid);
        if (water == nullptr && !m_data->water_types().empty()) {
            water = &m_data->water_types().front();
        }
    }

    if (water != nullptr) {
        st.waterTypeId = water->id;
        st.waterTypeCrc = water->crc;
    } else {
        st.waterTypeId = "FreshWater_Shallow";
        st.waterTypeCrc = 0;
    }

    float nibbleMin = water != nullptr ? water->nibbleMinSec : 10.0F;
    float nibbleMax = water != nullptr ? water->nibbleMaxSec : 20.0F;
    if (!st.equippedBaitId.empty()) {
        if (const auto* bait = m_data->find_bait(st.equippedBaitId)) {
            if (bait->nibbleTimeMultiplier > 0.0F && bait->nibbleTimeMultiplier < 1.0F) {
                nibbleMin *= (1.0F - bait->nibbleTimeMultiplier);
                nibbleMax *= (1.0F - bait->nibbleTimeMultiplier);
            }
        }
    }
    const float u = m_world.random_unit();
    res.nibbleWaitSec = nibbleMin + u * std::max(0.0F, nibbleMax - nibbleMin);
    res.bobberPosition = st.bobberPosition;
    res.waterTypeId = st.waterTypeId;
    res.waterTypeCrc = st.waterTypeCrc;
    res.castDistanceMeters = st.castDistanceMeters;

    st.phase = FishingPhase::waitingForBite;
    st.pendingCatchableId.clear();
    st.pendingCatchableCrc = 0;
    m_world.quests().fishing_action(character, "cast"); // Phase 13A: TaskFishingCast.
    return res;
}

FishingError Fishing::trigger_bite(Entity& character) {
    if (m_data == nullptr || !m_data->loaded()) {
        return FishingError::noData;
    }
    auto& st = ensure_session(character.characterId);
    if (st.phase != FishingPhase::waitingForBite && st.phase != FishingPhase::casting) {
        return FishingError::invalidState;
    }
    st.phase = FishingPhase::biteWindow;
    return FishingError::none;
}

const gamedata::FishingCatchableRow* Fishing::roll_catchable(const FishingSessionState& state,
                                                             const gamedata::FishingWaterRow* water,
                                                             const gamedata::FishingBaitRow* bait) {
    if (m_data == nullptr || m_data->catchables().empty()) {
        return nullptr;
    }
    const std::string wantWater = (water != nullptr && water->isSaltwater) ? "Salt" : "Fresh";
    const float rarityBoost = (bait != nullptr ? bait->rarityModifier : 0.0F)
                              + (water != nullptr && water->depth == "DEEP" ? 0.5F : 0.0F);
    const float sizeBoost = (bait != nullptr ? bait->sizeModifier : 0.0F)
                            + (state.castDistanceMeters >= 11.0F ? 1.0F : 0.0F);

    std::vector<const gamedata::FishingCatchableRow*> pool;
    std::vector<float> weights;
    pool.reserve(m_data->catchables().size());
    weights.reserve(m_data->catchables().size());

    float totalWeight = 0.0F;
    for (const auto& c : m_data->catchables()) {
        const bool waterMatch = c.waterTags.empty()
                                || std::find(c.waterTags.begin(), c.waterTags.end(), wantWater) != c.waterTags.end();
        if (!waterMatch) {
            continue;
        }
        float w = 10.0F;
        if (c.rarity == "uncommon") {
            w = 4.5F + rarityBoost * 2.0F;
        } else if (c.rarity == "rare") {
            w = 1.8F + rarityBoost * 1.5F;
        } else if (c.rarity == "legendary") {
            w = 0.4F + rarityBoost * 0.8F;
        }
        if (c.size == "Large" && sizeBoost > 0.0F) {
            w *= (1.0F + std::min(sizeBoost, 5.0F) * 0.15F);
        } else if (c.size == "Medium") {
            w *= 1.15F;
        }
        pool.push_back(&c);
        weights.push_back(w);
        totalWeight += w;
    }

    if (pool.empty()) {
        return &m_data->catchables().front();
    }

    float pick = m_world.random_unit() * totalWeight;
    for (std::size_t i = 0; i < pool.size(); ++i) {
        if (pick <= weights[i] || i + 1 == pool.size()) {
            return pool[i];
        }
        pick -= weights[i];
    }
    return pool.back();
}

FishingHookResult Fishing::hook(Entity& character) {
    FishingHookResult res;
    if (m_data == nullptr || !m_data->loaded()) {
        res.error = FishingError::noData;
        return res;
    }
    auto& st = ensure_session(character.characterId);
    if (st.phase != FishingPhase::biteWindow && st.phase != FishingPhase::waitingForBite) {
        res.error = FishingError::invalidState;
        return res;
    }

    const auto* water = m_data->find_water(st.waterTypeId);
    const auto* bait = st.equippedBaitId.empty() ? nullptr : m_data->find_bait(st.equippedBaitId);
    const auto* caught = roll_catchable(st, water, bait);
    if (caught == nullptr) {
        res.error = FishingError::noCatchablePool;
        return res;
    }

    // Roll weight (lbs) & length (inches) within datasheet range, nudged by bait size modifier.
    const float sizeBias = bait != nullptr ? std::clamp(bait->sizeModifier * 0.05F, 0.0F, 0.35F) : 0.0F;
    const float uW = std::clamp(m_world.random_unit() + sizeBias, 0.0F, 1.0F);
    const float uL = std::clamp(m_world.random_unit() + sizeBias, 0.0F, 1.0F);
    const float weight = std::round((caught->weightMinLbs + uW * std::max(0.0F, caught->weightMaxLbs - caught->weightMinLbs)) * 100.0F) / 100.0F;
    const float length = std::round((caught->lengthMinIn + uL * std::max(0.0F, caught->lengthMaxIn - caught->lengthMinIn)) * 100.0F) / 100.0F;

    std::string behId = "Lazy";
    if (!caught->behaviors.empty()) {
        const std::size_t bi = static_cast<std::size_t>(m_world.random_unit() * static_cast<float>(caught->behaviors.size()));
        behId = caught->behaviors[std::min(bi, caught->behaviors.size() - 1)];
    }
    const auto* behRow = m_data->find_behavior(behId);

    st.pendingCatchableId = caught->id;
    st.pendingCatchableCrc = caught->crc;
    st.pendingBehaviorId = behRow != nullptr ? behRow->id : behId;
    st.pendingBehaviorCrc = behRow != nullptr ? behRow->crc : 0U;
    st.pendingWeightLbs = weight;
    st.pendingLengthIn = length;
    st.phase = FishingPhase::hooked;
    m_world.quests().fishing_action(character, "hook"); // Phase 13A: TaskFishingHook.

    // Immediate hook XP popup (+20 Fishing XP at 1.0x, scaled by SoloTuning::tradeSkillXpMultiplier).
    const auto& rw = m_data->rewards();
    if (rw.hookFishingXp > 0) {
        const auto sr = m_world.skills().add_experience(character.characterId, "Fishing", rw.hookFishingXp, true);
        if (sr.ok()) {
            res.fishingXpAwarded = scale_solo_amount(rw.hookFishingXp, m_world.solo_tuning().tradeSkillXpMultiplier, kSkillExperienceLimit);
        }
    }
    if (rw.hookCharacterXp > 0) {
        const auto pr = m_world.progress().add_experience(character.characterId, rw.hookCharacterXp, true);
        if (pr.ok()) {
            res.characterXpAwarded = scale_solo_amount(rw.hookCharacterXp, m_world.solo_tuning().characterXpMultiplier, kExperienceLimit);
        }
    }

    res.catchableId = st.pendingCatchableId;
    res.catchableCrc = st.pendingCatchableCrc;
    res.behaviorId = st.pendingBehaviorId;
    res.behaviorCrc = st.pendingBehaviorCrc;
    res.weightLbs = st.pendingWeightLbs;
    res.lengthIn = st.pendingLengthIn;
    return res;
}

FishingError Fishing::start_reeling(Entity& character) {
    if (m_data == nullptr || !m_data->loaded()) {
        return FishingError::noData;
    }
    auto& st = ensure_session(character.characterId);
    if (st.phase != FishingPhase::hooked && st.phase != FishingPhase::biteWindow) {
        return FishingError::invalidState;
    }
    st.phase = FishingPhase::reeling;
    m_world.quests().fishing_action(character, "reel"); // Phase 13A: TaskFishingReel.
    return FishingError::none;
}

FishingCatchResult Fishing::complete_catch(Entity& character, std::uint16_t territoryOverride) {
    FishingCatchResult res;
    if (m_data == nullptr || !m_data->loaded()) {
        res.error = FishingError::noData;
        return res;
    }
    auto& st = ensure_session(character.characterId);
    if (st.pendingCatchableId.empty()) {
        // Allow direct catch resolution if client skipped an intermediate state message.
        if (st.phase == FishingPhase::biteWindow || st.phase == FishingPhase::waitingForBite) {
            const auto hr = hook(character);
            if (!hr.ok()) {
                res.error = hr.error;
                return res;
            }
        } else {
            res.error = FishingError::invalidState;
            return res;
        }
    }

    std::vector<QuestItemAction> actions;
    QuestItemAction giveFish;
    giveFish.give = true;
    giveFish.item.itemId = st.pendingCatchableId;
    giveFish.item.quantity = 1;
    actions.push_back(giveFish);

    bool willConsumeBait = false;
    std::string baitToConsume;
    if (!st.equippedBaitId.empty() && Inventory::count(character, st.equippedBaitId) >= 1) {
        QuestItemAction takeBait;
        takeBait.give = false;
        takeBait.item.itemId = st.equippedBaitId;
        takeBait.item.quantity = 1;
        actions.push_back(takeBait);
        willConsumeBait = true;
        baitToConsume = st.equippedBaitId;
    }

    Inventory::Plan itemPlan = m_world.inventory().plan_quest_items(character.characterId, actions, nullptr);
    if (!itemPlan.ok()) {
        res.error = FishingError::inventoryFailed;
        return res;
    }

    {
        state::Store::Batch batch(m_store);
        if (!batch.open() || !m_world.inventory().write(itemPlan, std::nullopt) || !batch.commit()) {
            res.error = FishingError::inventoryFailed;
            return res;
        }
    }
    (void)m_world.inventory().finish(itemPlan, "fishing catch");
    // Phase 13A / 14B: the fishing catch tasks (the fish id, weight in lbs, length in inches, hotspot flag).
    m_world.quests().fishing_action(character, "catch", st.pendingCatchableId, st.pendingWeightLbs, st.pendingLengthIn, st.inHotspot);

    // If equipped bait ran out, clear equipped bait slot.
    if (willConsumeBait && Inventory::count(character, baitToConsume) == 0) {
        st.equippedBaitId.clear();
        st.equippedBaitCrc = 0;
    }

    // Track and persist personal best weight per fish species in SQLite (schema v26).
    const std::int64_t weightGrams = lbs_to_grams(st.pendingWeightLbs);
    bool foundPersisted = false;
    std::int64_t prevBestGrams = 0;
    std::uint32_t prevCatchCount = 0;
    for (const auto& rec : m_store.list_fishing_records(character.characterId)) {
        if (rec.itemId == st.pendingCatchableId) {
            foundPersisted = true;
            prevBestGrams = rec.bestWeightGrams;
            prevCatchCount = rec.catchCount;
            break;
        }
    }
    const bool isPB = !foundPersisted || weightGrams > prevBestGrams;
    const std::int64_t newBestGrams = foundPersisted ? std::max(prevBestGrams, weightGrams) : weightGrams;
    const std::uint32_t newCatchCount = prevCatchCount + 1U;
    const std::int64_t nowSec = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    state::FishingRecordRow recRow;
    recRow.characterId = character.characterId;
    recRow.itemId = st.pendingCatchableId;
    recRow.bestWeightGrams = newBestGrams;
    recRow.catchCount = newCatchCount;
    recRow.lastCaughtAt = nowSec;
    (void)m_store.upsert_fishing_record(recRow);

    st.personalBestLbs[st.pendingCatchableId] = grams_to_lbs(newBestGrams);
    ++st.totalCatches;

    // Award Fishing Trade Skill XP, Character XP, and Territory Standing (respecting SoloTuning!).
    const auto& rw = m_data->rewards();
    const auto* catchRow = m_data->find_catchable(st.pendingCatchableId);
    const std::uint64_t baseFishingXp = catchRow != nullptr && catchRow->fishingXp > 0
                                            ? static_cast<std::uint64_t>(catchRow->fishingXp)
                                            : static_cast<std::uint64_t>(rw.catchFishingXpBase);
    const std::uint64_t baseCharXp = rw.catchCharacterXpBase;
    const std::uint64_t baseStanding = rw.catchTerritoryStandingBase;

    if (baseFishingXp > 0) {
        const auto sr = m_world.skills().add_experience(character.characterId, "Fishing", baseFishingXp, true);
        if (sr.ok()) {
            res.fishingXpAwarded = scale_solo_amount(baseFishingXp, m_world.solo_tuning().tradeSkillXpMultiplier, kSkillExperienceLimit);
        }
    }
    if (baseCharXp > 0) {
        const auto pr = m_world.progress().add_experience(character.characterId, baseCharXp, true);
        if (pr.ok()) {
            res.characterXpAwarded = scale_solo_amount(baseCharXp, m_world.solo_tuning().characterXpMultiplier, kExperienceLimit);
        }
    }
    const std::uint16_t territory = territoryOverride != 0 ? territoryOverride : m_world.territory_of(character);
    if (territory != 0 && baseStanding > 0) {
        const auto str = m_world.skills().give_standing(character.characterId, territory, baseStanding);
        if (str.ok()) {
            res.territoryStandingAwarded = baseStanding;
        }
    }

    res.catchableId = st.pendingCatchableId;
    res.catchableCrc = st.pendingCatchableCrc;
    res.behaviorId = st.pendingBehaviorId;
    res.behaviorCrc = st.pendingBehaviorCrc;
    res.weightLbs = st.pendingWeightLbs;
    res.lengthIn = st.pendingLengthIn;
    res.isPersonalBest = isPB;
    res.baitConsumed = willConsumeBait;
    res.consumedBaitId = baitToConsume;

    st.phase = FishingPhase::equipped;
    st.pendingCatchableId.clear();
    st.pendingCatchableCrc = 0;
    return res;
}

void Fishing::cancel_cast(Entity& character) {
    auto& st = ensure_session(character.characterId);
    if (st.phase != FishingPhase::none) {
        st.phase = FishingPhase::equipped;
    }
    st.pendingCatchableId.clear();
    st.pendingCatchableCrc = 0;
}

FishingError Fishing::handle_client_state(Entity& character,
                                          std::uint16_t clientState,
                                          FishingCastResult* outCast,
                                          FishingHookResult* outHook,
                                          FishingCatchResult* outCatch) {
    switch (static_cast<FishingPhase>(clientState)) {
    case FishingPhase::none:
        exit_stance(character);
        return FishingError::none;
    case FishingPhase::equipped:
        return enter_stance(character);
    case FishingPhase::baitBoxOpen:
        return open_bait_box(character);
    case FishingPhase::casting:
    case FishingPhase::waitingForBite: {
        state::WorldPosition bobber = character.position;
        bobber.x += 8.0F;
        const auto cr = cast(character, bobber, 8.0F);
        if (outCast != nullptr) *outCast = cr;
        return cr.error;
    }
    case FishingPhase::biteWindow:
        return trigger_bite(character);
    case FishingPhase::hooked: {
        const auto hr = hook(character);
        if (outHook != nullptr) *outHook = hr;
        return hr.error;
    }
    case FishingPhase::reeling:
        return start_reeling(character);
    case FishingPhase::caught: {
        const auto cr = complete_catch(character);
        if (outCatch != nullptr) *outCatch = cr;
        return cr.error;
    }
    default:
        cancel_cast(character);
        return FishingError::none;
    }
}

} // namespace soulwarden::backend::world

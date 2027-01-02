#include "world/invasions.h"

#include <algorithm>
#include <chrono>
#include <cmath>

#include "core/logging/log.h"
#include "gamedata/creature_data.h"
#include "gamedata/loot_tables.h"
#include "world/solo_tuning.h"
#include "world/world.h"

namespace soulwarden::backend::world {

namespace {

std::string lower_ascii(std::string_view text) {
    std::string out(text);
    for (char& ch : out) {
        if (ch >= 65 && ch <= 90) {
            ch = static_cast<char>(ch + 32);
        }
    }
    return out;
}

} // namespace

InvasionManager::InvasionManager(World& world)
    : m_world(world) {
    // 10 settlement defense sites across Aeternum territories (anchored to outdoor creature spawns on start).
    m_sites = {
        {6,  "Windsward",       25, {9620.0F,  2690.0F,  89.0F}},
        {12, "Monarchs Bluffs", 25, {7640.0F,  3725.0F,  89.0F}},
        {4,  "Everfall",        30, {9200.0F,  4220.0F, 129.0F}},
        {2,  "Brightwood",      35, {9855.0F,  6356.0F, 227.0F}},
        {10, "Cutlass Keys",    40, {8205.0F,  1916.0F, 109.0F}},
        {13, "Weavers Fen",     45, {11725.0F, 5332.0F,  45.0F}},
        {15, "Restless Shore",  50, {13290.0F, 4420.0F,  65.0F}},
        {11, "Mourningdale",    55, {13460.0F, 6961.0F, 149.0F}},
        {14, "Edengrove",       60, {11200.0F, 7923.0F, 130.0F}},
        {17, "Nighthaven",      65, {5080.0F,  6850.0F,  93.0F}},
    };
}

const char* InvasionManager::reward_table_name(std::uint32_t tier) {
    if (tier >= 4U) return "Invasion4Event";
    if (tier == 3U) return "Invasion3Event";
    if (tier == 2U) return "Invasion2Event";
    return "Invasion1Event";
}

bool InvasionManager::opt_in(const std::string& characterId) {
    if (characterId.empty()) {
        return false;
    }
    return m_optedIn.insert(characterId).second;
}

bool InvasionManager::opt_out(const std::string& characterId) {
    return m_optedIn.erase(characterId) > 0;
}

bool InvasionManager::is_opted_in(const std::string& characterId) const {
    return m_optedIn.count(characterId) != 0;
}

bool InvasionManager::has_online_opted_in_player() const {
    if (m_optedIn.empty()) {
        return false;
    }
    for (const auto& [eid, ent] : m_world.entities()) {
        (void)eid;
        if (ent.kind == EntityKind::player && m_optedIn.count(ent.characterId) != 0) {
            return true;
        }
    }
    return false;
}

void InvasionManager::apply_invasion_scaling(Entity& creature, std::uint64_t invasionId) {
    if (creature.kind != EntityKind::creature) {
        return;
    }
    creature.creature.invasion = true;
    creature.creature.invasionId = invasionId;
    const float mult = m_world.solo_tuning().invasionEnemyHpMultiplier;
    if (std::fabs(mult - 1.0F) > 0.0005F) {
        creature.vitals.healthMax = std::max(1.0F, creature.vitals.healthMax * mult);
        creature.vitals.health = std::min(creature.vitals.health * mult, creature.vitals.healthMax);
        creature.vitals.health = std::max(1.0F, creature.vitals.health);
        m_world.touch(creature.id, ComponentKey::vitals);
    }
}

std::string InvasionManager::pick_invader_kind(bool boss) const {
    const gamedata::CreatureData* data = m_world.creatures().data();
    if (data == nullptr || !data->loaded() || data->kinds().empty()) {
        return {};
    }
    std::string fallback;
    std::string regularMatch;
    std::string bossMatch;
    for (const gamedata::CreatureKind& k : data->kinds()) {
        if (fallback.empty()) {
            fallback = k.id;
        }
        const std::string low = lower_ascii(k.id);
        const bool isCorrupted = low.find("corruption") != std::string::npos || low.find("inquisitor") != std::string::npos;
        if (!isCorrupted) {
            continue;
        }
        const bool isElite = low.find("elite") != std::string::npos || low.find("seraphim") != std::string::npos
                             || low.find("cleric") != std::string::npos;
        if (boss && isElite && bossMatch.empty()) {
            bossMatch = k.id;
            break;
        }
        if (!boss && !isElite && regularMatch.empty()) {
            regularMatch = k.id;
            break;
        }
        if (regularMatch.empty()) {
            regularMatch = k.id;
        }
    }
    if (boss && !bossMatch.empty()) {
        return bossMatch;
    }
    return regularMatch.empty() ? fallback : regularMatch;
}

std::size_t InvasionManager::pick_site_index(std::uint16_t territoryId) const {
    if (territoryId != 0) {
        for (std::size_t i = 0; i < m_sites.size(); ++i) {
            if (m_sites[i].territoryId == territoryId) {
                return i;
            }
        }
    }
    return m_rotationCursor % m_sites.size();
}

std::size_t InvasionManager::spawn_wave(ActiveInvasion& inv) {
    if (!m_world.creatures().has_data()) {
        return 0;
    }
    const bool finalWave = inv.wave >= inv.maxWaves;
    const bool hasBoss = finalWave || (inv.wave >= 3U);
    const std::size_t regularCount = inv.wave == 1U ? 3U : (finalWave ? 3U : 4U);
    const std::string regularKind = pick_invader_kind(false);
    const std::string bossKind = pick_invader_kind(true);
    if (regularKind.empty()) {
        return 0;
    }

    std::size_t spawned = 0;
    const auto spawn_one = [&](const std::string& kindId, std::size_t slot, std::size_t total) {
        const float angle = (6.2831853F * static_cast<float>(slot)) / static_cast<float>(std::max<std::size_t>(1, total));
        const float radius = 2.0F + static_cast<float>(slot % 3U);
        state::WorldPosition pos{
            inv.position.x + std::cos(angle) * radius,
            inv.position.y + std::sin(angle) * radius,
            inv.position.z,
        };
        if (const auto ground = m_world.navigation().ground_height(pos)) {
            if (std::fabs(*ground - inv.position.z) <= 3.0F) {
                pos.z = *ground;
            } else {
                pos = inv.position;
            }
        }
        const CreatureResult res = m_world.creatures().spawn(kindId, pos, 0.0F, inv.level, kMainSpace);
        if (res.error == CreatureError::none && res.entity != nullptr) {
            apply_invasion_scaling(*res.entity, inv.id);
            inv.spawnedEntities.push_back(res.entity->id);
            ++spawned;
        }
    };

    const std::size_t total = regularCount + (hasBoss ? 1U : 0U);
    for (std::size_t i = 0; i < regularCount; ++i) {
        spawn_one(regularKind, i, total);
    }
    if (hasBoss && !bossKind.empty()) {
        spawn_one(bossKind, regularCount, total);
    }
    return spawned;
}

void InvasionManager::despawn_entities(ActiveInvasion& inv) {
    for (const EntityId eid : inv.spawnedEntities) {
        if (m_world.find(eid) != nullptr) {
            (void)m_world.creatures().remove(eid);
        }
    }
    inv.spawnedEntities.clear();
}

std::optional<std::uint64_t> InvasionManager::start_invasion(std::uint16_t territoryId) {
    if (m_sites.empty() || !m_world.creatures().has_data() || m_active.has_value()) {
        return std::nullopt;
    }
    const std::size_t siteIdx = pick_site_index(territoryId);
    const InvasionSite& site = m_sites[siteIdx];
    m_rotationCursor = (siteIdx + 1) % m_sites.size();

    const SoloTuning& tuning = m_world.solo_tuning();
    const WorldClock::time_point now = m_world.clock().now();

    ActiveInvasion inv;
    inv.id = m_nextId++;
    inv.territoryId = site.territoryId;
    inv.territoryName = site.territoryName;
    inv.level = site.level;
    inv.position = site.position;
    // Anchor at nearest known outdoor creature spawn within 150 m so enemies stand cleanly on terrain.
    if (const gamedata::CreatureData* data = m_world.creatures().data()) {
        float best = 150.0F * 150.0F;
        for (const gamedata::SpawnPoint& point : data->spawn_points()) {
            const float dx = point.position.x - site.position.x;
            const float dy = point.position.y - site.position.y;
            const float distance = dx * dx + dy * dy;
            if (distance >= best) {
                continue;
            }
            if (point.ground && std::fabs(point.position.z - *point.ground) > 1.5F) {
                continue;
            }
            best = distance;
            inv.position = point.position;
        }
    }
    inv.state = InvasionState::active;
    inv.wave = 1;
    inv.maxWaves = std::clamp<std::uint32_t>(tuning.invasionWaveCount, 1U, 8U);
    inv.startedAt = now;
    inv.expiresAt = now + std::chrono::seconds(tuning.invasionDurationSeconds);

    const std::size_t spawned = spawn_wave(inv);
    if (spawned == 0) {
        return std::nullopt;
    }
    const std::uint64_t id = inv.id;
    m_active = std::move(inv);
    ++m_totalStarted;

    if (!m_scheduleInitialized) {
        m_scheduleInitialized = true;
        m_nextCycleAt = now + std::chrono::seconds(tuning.invasionScheduleIntervalSeconds);
    }
    sync_war_data();
    log::write("world: invasions: started Settlement Defense Invasion #%llu in %s (territory %u, lv %u, wave 1/%u, %zu invaders)",
               static_cast<unsigned long long>(id), site.territoryName.c_str(),
               static_cast<unsigned>(site.territoryId), site.level, m_active->maxWaves, spawned);
    return id;
}

bool InvasionManager::stop_invasion() {
    if (!m_active) {
        return false;
    }
    log::write("world: invasions: stopped Invasion #%llu in %s",
               static_cast<unsigned long long>(m_active->id), m_active->territoryName.c_str());
    despawn_entities(*m_active);
    m_active.reset();
    sync_war_data();
    return true;
}

void InvasionManager::sync_war_data() {
    if (m_world.world_entity_id() == 0) {
        return;
    }
    Entity* worldEntity = m_world.find(m_world.world_entity_id());
    if (worldEntity == nullptr) {
        return;
    }
    std::vector<WarDataEntry> nextWars;
    if (m_world.solo_tuning().invasionsEnabled && m_active.has_value() && m_active->state == InvasionState::active) {
        const ActiveInvasion& inv = *m_active;
        WarDataEntry entry;
        // Deterministic non-zero 16-byte UUID ("WARINV " + big-endian invasion id) so client WarDetails::IsValid() holds.
        entry.warId = {0x57, 0x41, 0x52, 0x49, 0x4E, 0x56, 0x00, 0x01,
                       static_cast<std::uint8_t>((inv.id >> 56U) & 0xFFU),
                       static_cast<std::uint8_t>((inv.id >> 48U) & 0xFFU),
                       static_cast<std::uint8_t>((inv.id >> 40U) & 0xFFU),
                       static_cast<std::uint8_t>((inv.id >> 32U) & 0xFFU),
                       static_cast<std::uint8_t>((inv.id >> 24U) & 0xFFU),
                       static_cast<std::uint8_t>((inv.id >> 16U) & 0xFFU),
                       static_cast<std::uint8_t>((inv.id >> 8U) & 0xFFU),
                       static_cast<std::uint8_t>(inv.id & 0xFFU)};
        entry.territoryId = inv.territoryId;
        entry.warType = 2U;   // eWarType_Invasion
        entry.warPhase = 2U;  // eWarPhase_Conquest (active defense)
        entry.attackerFaction = 0U;
        entry.defenderFaction = 0U;
        for (const LandClaim& claim : worldEntity->object.landClaims) {
            if (claim.territory == inv.territoryId) {
                entry.defenderFaction = claim.ownerFaction;
                break;
            }
        }
        entry.warCampTier = 0U;
        entry.conquestTimeNs = static_cast<std::uint64_t>(std::max<std::int64_t>(
            0, std::chrono::duration_cast<std::chrono::nanoseconds>(inv.startedAt.time_since_epoch()).count()));
        entry.phaseEndTimeNs = static_cast<std::uint64_t>(std::max<std::int64_t>(
            0, std::chrono::duration_cast<std::chrono::nanoseconds>(inv.expiresAt.time_since_epoch()).count()));
        nextWars.push_back(entry);
    }
    if (worldEntity->object.warData != nextWars) {
        worldEntity->object.warData = std::move(nextWars);
        worldEntity->object.warDataSynced = true;
        m_world.touch(worldEntity->id, ComponentKey::warData);
    }
}

void InvasionManager::tick() {
    const SoloTuning& tuning = m_world.solo_tuning();
    const WorldClock::time_point now = m_world.clock().now();

    if (m_active) {
        if (now >= m_active->expiresAt) {
            finish_invasion(false);
        }
    }

    // Strictly opt-in: never schedule or auto-start unless invasionsEnabled is true AND an opted-in player is online.
    if (!tuning.invasionsEnabled || !m_world.creatures().has_data()) {
        return;
    }
    if (!m_scheduleInitialized) {
        m_scheduleInitialized = true;
        m_nextCycleAt = now + std::chrono::seconds(tuning.invasionScheduleIntervalSeconds);
        return;
    }
    if (now >= m_nextCycleAt) {
        m_nextCycleAt = now + std::chrono::seconds(tuning.invasionScheduleIntervalSeconds);
        if (!m_active && has_online_opted_in_player()) {
            (void)start_invasion(0);
        }
    }
}

void InvasionManager::creature_died(const Entity& creature) {
    if (!creature.creature.invasion || creature.creature.invasionId == 0 || !m_active) {
        return;
    }
    ActiveInvasion& inv = *m_active;
    if (inv.id != creature.creature.invasionId || inv.state != InvasionState::active) {
        return;
    }
    for (const CreditEntry& entry : creature.creature.credit) {
        if (!entry.characterId.empty()) {
            inv.participants.insert(entry.characterId);
        }
    }
    inv.spawnedEntities.erase(
        std::remove(inv.spawnedEntities.begin(), inv.spawnedEntities.end(), creature.id),
        inv.spawnedEntities.end());

    bool anyAlive = false;
    for (const EntityId eid : inv.spawnedEntities) {
        const Entity* mob = m_world.find(eid);
        if (mob != nullptr && mob->kind == EntityKind::creature && !mob->creature.dead) {
            anyAlive = true;
            break;
        }
    }
    if (anyAlive) {
        return;
    }

    ++inv.wavesCleared;
    if (inv.wave < inv.maxWaves) {
        ++inv.wave;
        inv.spawnedEntities.clear();
        const std::size_t spawned = spawn_wave(inv);
        log::write("world: invasions: Invasion #%llu (%s) advancing to wave %u/%u (%zu invaders)",
                   static_cast<unsigned long long>(inv.id), inv.territoryName.c_str(),
                   inv.wave, inv.maxWaves, spawned);
        if (spawned == 0) {
            finish_invasion(true);
        }
        return;
    }

    finish_invasion(true);
}

void InvasionManager::finish_invasion(bool won) {
    if (!m_active) {
        return;
    }
    ActiveInvasion inv = std::move(*m_active);
    m_active.reset();
    despawn_entities(inv);
    sync_war_data();

    inv.state = won ? InvasionState::won : InvasionState::expired;
    if (won) {
        ++m_totalWon;
    } else {
        ++m_totalExpired;
    }

    std::uint32_t tier = 0;
    if (won) {
        tier = 4U;
    } else if (inv.wavesCleared > 0 && inv.maxWaves > 0) {
        const float ratio = static_cast<float>(inv.wavesCleared) / static_cast<float>(inv.maxWaves);
        tier = ratio >= 0.75F ? 3U : (ratio >= 0.40F ? 2U : 1U);
    }

    const std::vector<std::string> participants(inv.participants.begin(), inv.participants.end());
    log::write("world: invasions: Invasion #%llu in %s %s (waves %u/%u, tier %u, %zu participant(s))",
               static_cast<unsigned long long>(inv.id), inv.territoryName.c_str(),
               won ? "VICTORY" : "EXPIRED", inv.wavesCleared, inv.maxWaves, tier, participants.size());

    if (tier > 0) {
        for (const std::string& cid : participants) {
            (void)award_invasion_rewards(cid, tier, inv.level, inv.territoryId);
        }
    }
}

InvasionRewardSummary InvasionManager::award_invasion_rewards(const std::string& characterId,
                                                              std::uint32_t tier,
                                                              std::uint32_t level,
                                                              std::uint16_t territoryId) {
    InvasionRewardSummary summary;
    if (tier == 0) {
        return summary;
    }
    const std::uint32_t clampedTier = std::clamp<std::uint32_t>(tier, 1U, 4U);
    summary.tier = clampedTier;
    Entity* character = m_world.find_character(characterId);
    if (character == nullptr) {
        return summary;
    }
    const SoloTuning& tuning = m_world.solo_tuning();

    // 1. SoloTuning-scaled Character XP
    const std::uint64_t baseXp = static_cast<std::uint64_t>(clampedTier) * 400ULL + static_cast<std::uint64_t>(level) * 25ULL;
    const std::uint64_t scaledXp = scale_solo_amount(baseXp, tuning.characterXpMultiplier, kExperienceLimit);
    if (scaledXp > 0) {
        (void)m_world.progress().add_experience(characterId, scaledXp, /*applyTuning=*/false);
        m_world.seasons().record_invasion_cleared(characterId, tier);
        m_world.leaderboards().record_invasion_cleared(characterId, tier);
        summary.xpAwarded = scaledXp;
    }

    // 2. SoloTuning-scaled Coin (hundredths of a coin)
    const std::uint64_t baseCoin = static_cast<std::uint64_t>(clampedTier) * 2500ULL + static_cast<std::uint64_t>(level) * 75ULL;
    const std::uint64_t scaledCoin = scale_solo_amount(baseCoin, tuning.coinMultiplier, kWalletLimit);
    if (scaledCoin > 0) {
        const std::uint64_t curCoin = character->wallet.coin;
        const std::uint64_t capped = curCoin >= kWalletLimit
                                         ? kWalletLimit
                                         : curCoin + std::min<std::uint64_t>(scaledCoin, kWalletLimit - curCoin);
        if (m_world.inventory().set_coin(characterId, capped).ok()) {
            summary.coinAwarded = scaledCoin;
        }
    }

    // 3. Spendable Azoth (15 * tier, capped at Azoth cap)
    const std::uint64_t azothGain = static_cast<std::uint64_t>(clampedTier) * 15ULL;
    const std::uint64_t curAzoth = m_world.travel_network().azoth(characterId);
    const std::uint64_t azothCap = m_world.travel_network().azoth_cap();
    if (curAzoth < azothCap) {
        const std::uint64_t nextAzoth = std::min<std::uint64_t>(azothCap, curAzoth + azothGain);
        if (m_world.travel_network().set_azoth(characterId, nextAzoth)) {
            summary.azothAwarded = nextAzoth - curAzoth;
        }
    }

    // 4. Territory Standing (250 * tier)
    if (territoryId != 0) {
        const std::uint64_t standing = static_cast<std::uint64_t>(clampedTier) * 250ULL;
        if (m_world.skills().give_standing(characterId, territoryId, standing).ok()) {
            summary.standingAwarded = standing;
        }
    }

    // 5. Native Invasion loot table roll (Invasion1Event..Invasion4Event)
    const char* tableName = reward_table_name(clampedTier);
    summary.lootTable = tableName;
    const gamedata::LootTables* lootTables = m_world.options().lootTables;
    if (lootTables != nullptr && lootTables->loaded() && m_world.rewards().has_data()) {
        if (const auto root = lootTables->table_index(tableName)) {
            LootContext context;
            context.characterLevel = std::max<std::uint32_t>(1, character->progression.level);
            context.creatureLevel = std::max<std::uint32_t>(1, level);
            context.globalRollMod = m_world.rewards().global_roll_mod(*character);
            const std::vector<GrantItem> items =
                m_world.rewards().grant_items(m_world.rewards().roll_root(*root, context), context.characterLevel);
            if (!items.empty()) {
                std::vector<GrantItem> lost;
                if (m_world.inventory().grant(characterId, items, 0, &lost, false).ok()) {
                    for (const GrantItem& item : items) {
                        summary.itemsGranted += item.quantity;
                    }
                    m_world.quests().items_touched(*character);
                }
            }
        }
    }

    log::write("world: invasions: rewarded %s (tier %u, table %s): +%llu xp, +%llu coin, +%llu azoth, +%llu standing, %u item(s)",
               characterId.c_str(), clampedTier, tableName,
               static_cast<unsigned long long>(summary.xpAwarded),
               static_cast<unsigned long long>(summary.coinAwarded),
               static_cast<unsigned long long>(summary.azothAwarded),
               static_cast<unsigned long long>(summary.standingAwarded),
               summary.itemsGranted);
    return summary;
}

nlohmann::json InvasionManager::snapshot_json() const {
    const SoloTuning& tuning = m_world.solo_tuning();
    const WorldClock::time_point now = m_world.clock().now();
    std::int64_t nextCycleInSec = 0;
    if (m_scheduleInitialized && m_nextCycleAt > now) {
        nextCycleInSec = std::chrono::duration_cast<std::chrono::seconds>(m_nextCycleAt - now).count();
    }
    nlohmann::json activeJson = nullptr;
    if (m_active) {
        const ActiveInvasion& inv = *m_active;
        const std::int64_t remSec =
            inv.expiresAt > now ? std::chrono::duration_cast<std::chrono::seconds>(inv.expiresAt - now).count() : 0;
        activeJson = nlohmann::json{
            {"id", inv.id},
            {"territoryId", inv.territoryId},
            {"territoryName", inv.territoryName},
            {"level", inv.level},
            {"wave", inv.wave},
            {"maxWaves", inv.maxWaves},
            {"wavesCleared", inv.wavesCleared},
            {"mobsRemaining", inv.spawnedEntities.size()},
            {"participants", inv.participants.size()},
            {"remainingSeconds", remSec},
            {"position", {{"x", inv.position.x}, {"y", inv.position.y}, {"z", inv.position.z}}},
        };
    }
    nlohmann::json optedArr = nlohmann::json::array();
    for (const std::string& cid : m_optedIn) {
        optedArr.push_back(cid);
    }
    return nlohmann::json{
        {"enabled", tuning.invasionsEnabled},
        {"scheduleIntervalSeconds", tuning.invasionScheduleIntervalSeconds},
        {"durationSeconds", tuning.invasionDurationSeconds},
        {"waveCount", tuning.invasionWaveCount},
        {"enemyHpMultiplier", tuning.invasionEnemyHpMultiplier},
        {"enemyDamageMultiplier", tuning.invasionEnemyDamageMultiplier},
        {"nextCycleInSeconds", nextCycleInSec},
        {"optedInCount", m_optedIn.size()},
        {"optedIn", optedArr},
        {"active", activeJson},
        {"totalStarted", m_totalStarted},
        {"totalWon", m_totalWon},
        {"totalExpired", m_totalExpired},
    };
}

} // namespace soulwarden::backend::world

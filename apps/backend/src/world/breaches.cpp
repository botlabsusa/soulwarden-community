#include "world/breaches.h"

#include <algorithm>
#include <chrono>
#include <cmath>

#include "gamedata/creature_data.h"
#include "gamedata/loot_tables.h"
#include "core/logging/log.h"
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

const char* tier_text(BreachTier tier) {
    return tier == BreachTier::major ? "major" : "minor";
}

} // namespace

BreachManager::BreachManager(World& world)
    : m_world(world) {
    // 10 open-world Corrupted Breach sites across Aeternum territories (safely outside settlement safe zones).
    m_sites = {
        {6,  "Windsward",       15, BreachTier::minor, {9620.0F,  2690.0F,  89.0F}},
        {12, "Monarchs Bluffs", 18, BreachTier::minor, {7640.0F,  3725.0F,  89.0F}},
        {4,  "Everfall",        22, BreachTier::minor, {9200.0F,  4220.0F, 129.0F}},
        {2,  "Brightwood",      32, BreachTier::minor, {9855.0F,  6356.0F, 227.0F}},
        {10, "Cutlass Keys",    35, BreachTier::minor, {8205.0F,  1916.0F, 109.0F}},
        {13, "Weavers Fen",     38, BreachTier::major, {11725.0F, 5332.0F,  45.0F}},
        {15, "Restless Shore",  45, BreachTier::major, {13290.0F, 4420.0F,  65.0F}},
        {11, "Mourningdale",    50, BreachTier::major, {13460.0F, 6961.0F, 149.0F}},
        {14, "Edengrove",       55, BreachTier::major, {11200.0F, 7923.0F, 130.0F}},
        {17, "Nighthaven",      65, BreachTier::major, {5080.0F,  6850.0F,  93.0F}},
    };
}

const char* BreachManager::reward_table_name(BreachTier tier, std::uint32_t level) {
    if (tier == BreachTier::major) {
        if (level <= 29) return "DarknessMajor2EventLoot25";
        if (level <= 39) return "DarknessMajor2EventLoot35";
        if (level <= 49) return "DarknessMajor2EventLoot45";
        if (level <= 59) return "DarknessMajor2EventLoot55";
        if (level <= 64) return "DarknessMajor2EventLoot60";
        return "DarknessMajor2EventLoot65";
    }
    if (level <= 29) return "DarknessMinor1EventLoot25";
    if (level <= 39) return "DarknessMinor1EventLoot35";
    if (level <= 49) return "DarknessMinor1EventLoot45";
    if (level <= 59) return "DarknessMinor1EventLoot55";
    return "DarknessMinor1EventLoot60";
}

void BreachManager::apply_breach_scaling(Entity& creature, std::uint64_t breachId) {
    if (creature.kind != EntityKind::creature) {
        return;
    }
    creature.creature.breach = true;
    creature.creature.breachId = breachId;
    const float mult = m_world.solo_tuning().breachEnemyHpMultiplier;
    if (std::fabs(mult - 1.0F) > 0.0005F) {
        creature.vitals.healthMax = std::max(1.0F, creature.vitals.healthMax * mult);
        creature.vitals.health = std::min(creature.vitals.health * mult, creature.vitals.healthMax);
        creature.vitals.health = std::max(1.0F, creature.vitals.health);
        m_world.touch(creature.id, ComponentKey::vitals);
    }
}

std::string BreachManager::pick_breach_kind(bool boss) const {
    const gamedata::CreatureData* data = m_world.creatures().data();
    if (data == nullptr || !data->loaded() || data->kinds().empty()) {
        return {};
    }
    std::string fallback;
    std::string corruptedMatch;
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
        if (!boss && !isElite && corruptedMatch.empty()) {
            corruptedMatch = k.id;
            break;
        }
        if (corruptedMatch.empty()) {
            corruptedMatch = k.id;
        }
    }
    if (boss && !bossMatch.empty()) {
        return bossMatch;
    }
    return corruptedMatch.empty() ? fallback : corruptedMatch;
}

std::size_t BreachManager::pick_site_index(std::uint16_t territoryId) const {
    if (territoryId != 0) {
        for (std::size_t i = 0; i < m_sites.size(); ++i) {
            if (m_sites[i].territoryId == territoryId) {
                return i;
            }
        }
    }
    for (std::size_t offset = 0; offset < m_sites.size(); ++offset) {
        const std::size_t idx = (m_rotationCursor + offset) % m_sites.size();
        const std::uint16_t tid = m_sites[idx].territoryId;
        const bool busy = std::any_of(m_active.begin(), m_active.end(), [tid](const ActiveBreach& b) {
            return b.state == BreachState::active && b.territoryId == tid;
        });
        if (!busy) {
            return idx;
        }
    }
    return m_rotationCursor % m_sites.size();
}

std::size_t BreachManager::spawn_wave(ActiveBreach& breach) {
    if (!m_world.creatures().has_data()) {
        return 0;
    }
    const bool finalWave = breach.wave >= breach.maxWaves;
    const std::size_t regularCount = breach.tier == BreachTier::major ? (finalWave ? 2U : 4U) : (finalWave ? 2U : 3U);
    const std::string regularKind = pick_breach_kind(false);
    const std::string bossKind = pick_breach_kind(true);
    if (regularKind.empty()) {
        return 0;
    }

    std::size_t spawned = 0;
    const auto spawn_one = [&](const std::string& kindId, std::size_t slot, std::size_t total) {
        const float angle = (6.2831853F * static_cast<float>(slot)) / static_cast<float>(std::max<std::size_t>(1, total));
        const float radius = 2.0F + static_cast<float>(slot % 3U);
        state::WorldPosition pos{
            breach.position.x + std::cos(angle) * radius,
            breach.position.y + std::sin(angle) * radius,
            breach.position.z,
        };
        if (const auto ground = m_world.navigation().ground_height(pos)) {
            if (std::fabs(*ground - breach.position.z) <= 3.0F) {
                pos.z = *ground;
            } else {
                pos = breach.position;
            }
        }
        const CreatureResult res = m_world.creatures().spawn(kindId, pos, 0.0F, breach.level, kMainSpace);
        if (res.error == CreatureError::none && res.entity != nullptr) {
            apply_breach_scaling(*res.entity, breach.id);
            breach.spawnedEntities.push_back(res.entity->id);
            ++spawned;
        }
    };

    const std::size_t total = regularCount + (finalWave ? 1U : 0U);
    for (std::size_t i = 0; i < regularCount; ++i) {
        spawn_one(regularKind, i, total);
    }
    if (finalWave && !bossKind.empty()) {
        spawn_one(bossKind, regularCount, total);
    }
    return spawned;
}

void BreachManager::despawn_entities(ActiveBreach& breach) {
    for (const EntityId eid : breach.spawnedEntities) {
        if (m_world.find(eid) != nullptr) {
            (void)m_world.creatures().remove(eid);
        }
    }
    breach.spawnedEntities.clear();
}

std::optional<std::uint64_t> BreachManager::spawn_breach(std::uint16_t territoryId, std::optional<BreachTier> tierOverride) {
    if (m_sites.empty() || !m_world.creatures().has_data()) {
        return std::nullopt;
    }
    const std::size_t siteIdx = pick_site_index(territoryId);
    const BreachSite& site = m_sites[siteIdx];
    m_rotationCursor = (siteIdx + 1) % m_sites.size();

    const WorldClock::time_point now = m_world.clock().now();
    const auto duration = std::chrono::seconds(m_world.solo_tuning().breachDurationSeconds);
    const BreachTier tier = tierOverride.value_or(site.defaultTier);

    ActiveBreach breach;
    breach.id = m_nextId++;
    breach.territoryId = site.territoryId;
    breach.territoryName = site.territoryName;
    breach.tier = tier;
    breach.level = site.level;
    breach.position = site.position;
    // The settlement height is not the height 280 m away. Anchor the breach at a known outdoor creature spawn near the site.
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
            breach.position = point.position;
        }
    }
    breach.state = BreachState::active;
    breach.wave = 1;
    breach.maxWaves = tier == BreachTier::major ? 3U : 2U;
    breach.startedAt = now;
    breach.expiresAt = now + duration;

    const std::size_t spawned = spawn_wave(breach);
    if (spawned == 0) {
        return std::nullopt;
    }
    const std::uint64_t id = breach.id;
    m_active.push_back(std::move(breach));
    ++m_totalSpawned;

    if (!m_scheduleInitialized) {
        m_scheduleInitialized = true;
        m_nextCycleAt = now + std::chrono::seconds(m_world.solo_tuning().breachScheduleIntervalSeconds);
    }
    sync_land_claims();
    log::write("world: breaches: spawned %s Corrupted Breach #%llu in %s (territory %u, lv %u, wave 1/%u, %zu mobs)",
               tier_text(tier), static_cast<unsigned long long>(id), site.territoryName.c_str(),
               static_cast<unsigned>(site.territoryId), site.level, tier == BreachTier::major ? 3U : 2U, spawned);
    return id;
}

std::size_t BreachManager::rotate_now() {
    const SoloTuning& tuning = m_world.solo_tuning();
    const WorldClock::time_point now = m_world.clock().now();
    m_scheduleInitialized = true;
    m_nextCycleAt = now + std::chrono::seconds(tuning.breachScheduleIntervalSeconds);
    if (!tuning.breachesEnabled || tuning.breachMaxActive == 0 || !m_world.creatures().has_data()) {
        sync_land_claims();
        return 0;
    }
    std::size_t spawnedCount = 0;
    while (m_active.size() < tuning.breachMaxActive && spawnedCount < m_sites.size()) {
        if (!spawn_breach()) {
            break;
        }
        ++spawnedCount;
    }
    sync_land_claims();
    return spawnedCount;
}

std::size_t BreachManager::clear_all() {
    const std::size_t cleared = m_active.size();
    for (ActiveBreach& breach : m_active) {
        despawn_entities(breach);
    }
    m_active.clear();
    sync_land_claims();
    return cleared;
}

void BreachManager::tick() {
    const SoloTuning& tuning = m_world.solo_tuning();
    const WorldClock::time_point now = m_world.clock().now();

    // 1. Expire overdue active breaches (or clear if disabled).
    bool changed = false;
    for (auto it = m_active.begin(); it != m_active.end();) {
        if (!tuning.breachesEnabled || now >= it->expiresAt) {
            log::write("world: breaches: %s Corrupted Breach #%llu in %s %s",
                       tier_text(it->tier), static_cast<unsigned long long>(it->id),
                       it->territoryName.c_str(), tuning.breachesEnabled ? "expired" : "cleared (disabled)");
            despawn_entities(*it);
            if (tuning.breachesEnabled) {
                ++m_totalExpired;
            }
            it = m_active.erase(it);
            changed = true;
        } else {
            ++it;
        }
    }

    // 2. Server-run schedule: auto-spawn breaches when enabled, creature data loaded, and at least one player is online.
    if (tuning.breachesEnabled && tuning.breachMaxActive > 0 && m_world.creatures().has_data()) {
        if (!m_scheduleInitialized) {
            m_scheduleInitialized = true;
            m_nextCycleAt = now + std::chrono::seconds(tuning.breachScheduleIntervalSeconds);
        }
        if (now >= m_nextCycleAt) {
            m_nextCycleAt = now + std::chrono::seconds(tuning.breachScheduleIntervalSeconds);
            bool hasPlayer = false;
            for (const auto& [eid, ent] : m_world.entities()) {
                (void)eid;
                if (ent.kind == EntityKind::player) {
                    hasPlayer = true;
                    break;
                }
            }
            if (hasPlayer) {
                std::size_t attempts = 0;
                while (m_active.size() < tuning.breachMaxActive && attempts < m_sites.size()) {
                    ++attempts;
                    if (!spawn_breach()) {
                        break;
                    }
                }
            }
            changed = true;
        }
    }

    if (changed) {
        sync_land_claims();
    }
}

void BreachManager::creature_died(const Entity& creature) {
    if (!creature.creature.breach || creature.creature.breachId == 0) {
        return;
    }
    const auto it = std::find_if(m_active.begin(), m_active.end(), [&](const ActiveBreach& b) {
        return b.id == creature.creature.breachId && b.state == BreachState::active;
    });
    if (it == m_active.end()) {
        return;
    }
    ActiveBreach& breach = *it;
    for (const CreditEntry& entry : creature.creature.credit) {
        if (!entry.characterId.empty()) {
            breach.participants.insert(entry.characterId);
        }
    }
    breach.spawnedEntities.erase(
        std::remove(breach.spawnedEntities.begin(), breach.spawnedEntities.end(), creature.id),
        breach.spawnedEntities.end());

    // Check if any living mobs remain in this wave.
    bool anyAlive = false;
    for (const EntityId eid : breach.spawnedEntities) {
        const Entity* mob = m_world.find(eid);
        if (mob != nullptr && mob->kind == EntityKind::creature && !mob->creature.dead) {
            anyAlive = true;
            break;
        }
    }
    if (anyAlive) {
        return;
    }

    if (breach.wave < breach.maxWaves) {
        ++breach.wave;
        breach.spawnedEntities.clear();
        const std::size_t spawned = spawn_wave(breach);
        log::write("world: breaches: Corrupted Breach #%llu (%s) advancing to wave %u/%u (%zu mobs)",
                   static_cast<unsigned long long>(breach.id), breach.territoryName.c_str(),
                   breach.wave, breach.maxWaves, spawned);
        if (spawned == 0) {
            close_breach(breach);
            m_active.erase(it);
            sync_land_claims();
        }
        return;
    }

    close_breach(breach);
    m_active.erase(it);
    sync_land_claims();
}

void BreachManager::close_breach(ActiveBreach& breach) {
    breach.state = BreachState::completed;
    ++m_totalClosed;
    const std::vector<std::string> participants(breach.participants.begin(), breach.participants.end());
    log::write("world: breaches: %s Corrupted Breach #%llu in %s CLOSED (%zu participant(s))",
               tier_text(breach.tier), static_cast<unsigned long long>(breach.id),
               breach.territoryName.c_str(), participants.size());
    for (const std::string& cid : participants) {
        (void)award_breach_rewards(cid, breach.tier, breach.level, breach.territoryId, true);
    }
}

BreachRewardSummary BreachManager::award_breach_rewards(const std::string& characterId,
                                                        BreachTier tier,
                                                        std::uint32_t level,
                                                        std::uint16_t territoryId,
                                                        bool emitQuestEvent) {
    BreachRewardSummary summary;
    Entity* character = m_world.find_character(characterId);
    if (character == nullptr) {
        return summary;
    }
    const SoloTuning& tuning = m_world.solo_tuning();
    const bool major = tier == BreachTier::major;

    // 1. SoloTuning-scaled Character XP
    const std::uint64_t baseXp = major ? (500ULL + static_cast<std::uint64_t>(level) * 35ULL)
                                       : (250ULL + static_cast<std::uint64_t>(level) * 20ULL);
    const std::uint64_t scaledXp = scale_solo_amount(baseXp, tuning.characterXpMultiplier, kExperienceLimit);
    if (scaledXp > 0) {
        (void)m_world.progress().add_experience(characterId, scaledXp, /*applyTuning=*/false);
        m_world.seasons().record_breach_closed(characterId, major);
        m_world.leaderboards().record_breach_closed(characterId, major);
        summary.xpAwarded = scaledXp;
    }

    // 2. SoloTuning-scaled Coin (hundredths of a coin)
    const std::uint64_t baseCoin = major ? (3000ULL + static_cast<std::uint64_t>(level) * 100ULL)
                                         : (1500ULL + static_cast<std::uint64_t>(level) * 50ULL);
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

    // 3. Spendable Azoth (15 minor / 30 major, capped at Azoth cap)
    const std::uint64_t azothGain = major ? 30ULL : 15ULL;
    const std::uint64_t curAzoth = m_world.travel_network().azoth(characterId);
    const std::uint64_t azothCap = m_world.travel_network().azoth_cap();
    if (curAzoth < azothCap) {
        const std::uint64_t nextAzoth = std::min<std::uint64_t>(azothCap, curAzoth + azothGain);
        if (m_world.travel_network().set_azoth(characterId, nextAzoth)) {
            summary.azothAwarded = nextAzoth - curAzoth;
        }
    }

    // 4. Territory Standing
    if (territoryId != 0) {
        const std::uint64_t standing = major ? 500ULL : 250ULL;
        if (m_world.skills().give_standing(characterId, territoryId, standing).ok()) {
            summary.standingAwarded = standing;
        }
    }

    // 5. Native Darkness Loot Table roll (DarknessMinor1EventLoot25..60 / DarknessMajor2EventLoot25..65)
    const char* tableName = reward_table_name(tier, level);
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

    // 6. Native Darkness_Any_GlobalSuccess quest/faction mission event (completes FM_corruption_breach)
    if (emitQuestEvent) {
        QuestEvent event;
        event.kind = QuestEventKind::gameEvent;
        event.keys = {"Darkness_Any_GlobalSuccess"};
        event.result = 0xB4EAC40000000000ULL ^ m_totalClosed;
        (void)m_world.quests().event(*character, event);
    }

    log::write("world: breaches: rewarded %s (%s lv %u, table %s): +%llu xp, +%llu coin, +%llu azoth, +%llu standing, %u item(s)",
               characterId.c_str(), tier_text(tier), level, tableName,
               static_cast<unsigned long long>(summary.xpAwarded),
               static_cast<unsigned long long>(summary.coinAwarded),
               static_cast<unsigned long long>(summary.azothAwarded),
               static_cast<unsigned long long>(summary.standingAwarded),
               summary.itemsGranted);
    return summary;
}

void BreachManager::sync_land_claims() {
    if (m_world.world_entity_id() == 0) {
        return;
    }
    Entity* worldEntity = m_world.find(m_world.world_entity_id());
    if (worldEntity == nullptr) {
        return;
    }
    const bool enabled = m_world.solo_tuning().breachesEnabled;
    const std::uint64_t cycleEndNs =
        (enabled && m_scheduleInitialized)
            ? static_cast<std::uint64_t>(std::max<std::int64_t>(
                  0, std::chrono::duration_cast<std::chrono::nanoseconds>(m_nextCycleAt.time_since_epoch()).count()))
            : 0ULL;

    if (!worldEntity->object.landClaims.empty()) {
        bool changed = false;
        for (LandClaim& claim : worldEntity->object.landClaims) {
            std::uint32_t threat = 0;
            for (const ActiveBreach& b : m_active) {
                if (b.state == BreachState::active && b.territoryId == claim.territory) {
                    threat = std::max<std::uint32_t>(threat, b.tier == BreachTier::major ? 100U : 50U);
                }
            }
            if (claim.darknessThreshold != threat || claim.darknessCycleEndNs != cycleEndNs) {
                claim.darknessThreshold = threat;
                claim.darknessCycleEndNs = cycleEndNs;
                changed = true;
            }
        }
        if (changed) {
            m_world.touch(worldEntity->id, ComponentKey::landClaims);
        }
    }

    // Phase 21R: sync live breach map icons to GlobalMapDataManager (type 3780, slot 1).
    // spawnerTag values are AZ::Crc32 (lowercase CRC-32) of "darkness_minor" and "darkness_major".
    constexpr std::uint32_t kSpawnerTagDarknessMinor = 0xCEDDE8D1U;
    constexpr std::uint32_t kSpawnerTagDarknessMajor = 0x0C6068E2U;
    std::vector<GlobalMapDataEntry> nextMap;
    if (enabled) {
        for (const ActiveBreach& b : m_active) {
            if (b.state != BreachState::active) {
                continue;
            }
            GlobalMapDataEntry entry;
            entry.entityId = 0xB4EAC40000000000ULL | b.id;
            entry.x = b.position.x;
            entry.y = b.position.y;
            entry.territoryId = b.territoryId;
            entry.spawnerTag = (b.tier == BreachTier::major) ? kSpawnerTagDarknessMajor : kSpawnerTagDarknessMinor;
            entry.isActive = true;
            nextMap.push_back(entry);
        }
    }
    if (worldEntity->object.globalMapData != nextMap) {
        worldEntity->object.globalMapData = std::move(nextMap);
        worldEntity->object.globalMapDataSynced = true;
        m_world.touch(worldEntity->id, ComponentKey::globalMapData);
    }
}

const ActiveBreach* BreachManager::find(std::uint64_t breachId) const {
    for (const ActiveBreach& b : m_active) {
        if (b.id == breachId) {
            return &b;
        }
    }
    return nullptr;
}

nlohmann::json BreachManager::snapshot_json() const {
    const SoloTuning& tuning = m_world.solo_tuning();
    const WorldClock::time_point now = m_world.clock().now();
    std::int64_t nextCycleInSec = 0;
    if (m_scheduleInitialized && m_nextCycleAt > now) {
        nextCycleInSec = std::chrono::duration_cast<std::chrono::seconds>(m_nextCycleAt - now).count();
    }
    nlohmann::json arr = nlohmann::json::array();
    for (const ActiveBreach& b : m_active) {
        const std::int64_t remSec =
            b.expiresAt > now ? std::chrono::duration_cast<std::chrono::seconds>(b.expiresAt - now).count() : 0;
        arr.push_back(nlohmann::json{
            {"id", b.id},
            {"territoryId", b.territoryId},
            {"territoryName", b.territoryName},
            {"tier", tier_text(b.tier)},
            {"level", b.level},
            {"wave", b.wave},
            {"maxWaves", b.maxWaves},
            {"mobsRemaining", b.spawnedEntities.size()},
            {"participants", b.participants.size()},
            {"remainingSeconds", remSec},
            {"position", {{"x", b.position.x}, {"y", b.position.y}, {"z", b.position.z}}},
        });
    }
    return nlohmann::json{
        {"enabled", tuning.breachesEnabled},
        {"scheduleIntervalSeconds", tuning.breachScheduleIntervalSeconds},
        {"durationSeconds", tuning.breachDurationSeconds},
        {"maxActive", tuning.breachMaxActive},
        {"respawnSeconds", tuning.breachRespawnSeconds},
        {"enemyHpMultiplier", tuning.breachEnemyHpMultiplier},
        {"enemyDamageMultiplier", tuning.breachEnemyDamageMultiplier},
        {"nextCycleInSeconds", nextCycleInSec},
        {"activeCount", m_active.size()},
        {"totalSpawned", m_totalSpawned},
        {"totalClosed", m_totalClosed},
        {"totalExpired", m_totalExpired},
        {"breaches", arr},
    };
}

} // namespace soulwarden::backend::world

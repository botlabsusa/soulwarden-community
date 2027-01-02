#include "world/factions.h"

#include <algorithm>
#include <cctype>

#include "core/logging/log.h"
#include "world/interactions.h"
#include "world/persons.h"
#include "world/quests.h"
#include "world/skills.h"
#include "world/world.h"

namespace soulwarden::backend::world {
namespace {

/** The service Faction_Selection of a conversation state (the client enum of the services: 4; protocol notes 4.55). */
constexpr std::uint32_t kServiceFactionSelection = 4;
constexpr std::uint64_t kNanosecondsPerSecond = 1000000000ULL;
/** Phase 17A: pending unflag countdown when unflagging outside a sanctuary (30 seconds). */
constexpr std::uint64_t kPvpUnflagDelayNs = 30ULL * kNanosecondsPerSecond;
/** Phase 17A: PvP damage contribution attribution window (30 seconds). */
constexpr std::uint64_t kPvpContributionWindowNs = 30ULL * kNanosecondsPerSecond;
/** Phase 17A: open-world PvP player kill rewards (PvP XP and Azoth Salt). */
constexpr std::uint64_t kPvpKillXp = 250;
constexpr std::uint64_t kPvpKillAzothSalt = 150;
/** Phase 17B: Fort Control Point capture parameters (responsive for 1 to few players on a private server). */
constexpr float kFortCaptureRadius = 60.0F;
constexpr float kFortCaptureRatePerSec = 10.0F;     // 10s solo capture from 0% to 100%
constexpr float kFortExtraPlayerBonus = 2.5F;       // +2.5%/s per additional net friendly player
constexpr float kFortMaxCaptureRatePerSec = 20.0F;  // 5s minimum capture time with a squad
constexpr float kFortDecayRatePerSec = 2.0F;        // Gentle decay when ring is abandoned mid-capture
constexpr std::uint64_t kFortTakeoverPvpXp = 500;
constexpr std::uint64_t kFortTakeoverAzothSalt = 300;
constexpr std::uint8_t kFfaControlFaction = 4;

bool is_fort_control_poi(const gamedata::Poi& poi, std::string& matchedTag) {
    if (poi.territory == 0 || poi.area) {
        return false;
    }
    for (const std::string& tag : poi.tags) {
        // Influence Towers across the 12 classic settlement territories (*_tower_01..03 / *_influence_tower_01..03).
        const bool isInfluenceTower =
            tag.find("_influence_tower_") != std::string::npos
            || (tag.find("_tower_") != std::string::npos && tag.rfind("ancient_tower_", 0) != 0
                && tag.rfind("boss_tower_", 0) != 0 && tag.rfind("wizard_tower_", 0) != 0);
        // Territory 17 (Nighthaven) uses poi_*_factionarea POIs as its 3 control points.
        const bool isNighthavenControl =
            poi.territory == 17 && tag.find("factionarea") != std::string::npos;
        if (isInfluenceTower || isNighthavenControl) {
            matchedTag = tag;
            return true;
        }
    }
    return false;
}

std::string lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

} // namespace

const char* faction_error_text(FactionError error) {
    switch (error) {
    case FactionError::none:
        return "no error";
    case FactionError::unknownCharacter:
        return "the store has no character with this id";
    case FactionError::notInWorld:
        return "the character is not in the world";
    case FactionError::noData:
        return "the backend has no faction data (the member factions of progression-tables.json)";
    case FactionError::badFaction:
        return "the faction is not Syndicate (1), Marauder (2), or Covenant (3)";
    case FactionError::sameFaction:
        return "the character has this faction already";
    case FactionError::notOffered:
        return "the data does not offer the faction (no active recruitment task of the faction with the Faction_Selection service, and no "
               "recruitment achievement of the faction)";
    case FactionError::onCooldown:
        return "the wait after the last change is not over";
    case FactionError::notEnoughAzoth:
        return "the Azoth balance is below the cost of the change";
    case FactionError::noFaction:
        return "cannot flag for faction PvP without joining a faction (or enable FFA)";
    case FactionError::notInSanctuary:
        return "open-world PvP flagging requires being inside a sanctuary (settlement)";
    case FactionError::storeFailed:
        return "the database did not take the change";
    }
    return "unknown error";
}

const char* faction_name(std::uint8_t faction) {
    switch (faction) {
    case 1:
        return "Syndicate";
    case 2:
        return "Marauder";
    case 3:
        return "Covenant";
    default:
        return "None";
    }
}

std::optional<std::uint8_t> faction_number(const std::string& text) {
    const std::string key = lower(text);
    if (key == "0" || key == "none") {
        return std::uint8_t{0};
    }
    for (std::uint8_t faction = 1; faction <= gamedata::kFactionCount; ++faction) {
        if (key == std::to_string(faction) || key == lower(faction_name(faction)) || key == "faction" + std::to_string(faction)) {
            return faction;
        }
    }
    // The data names the faction of a story with an "s" (FactionStory_Marauders, FactionIntro_Marauders_01).
    if (key == "marauders") {
        return std::uint8_t{2};
    }
    return std::nullopt;
}

Factions::Factions(World& world, state::Store& store, const gamedata::ProgressionTables* tables)
    : m_world(world), m_store(store), m_source(tables) {}

void Factions::load(Entity& entity) {
    const state::CharacterFactionRow row = m_store.faction(entity.characterId);
    entity.faction.faction = row.faction;
    entity.faction.changedNs = row.changedNs;
    entity.faction.changes = row.changes;
    entity.faction.publicChanged = 0;
}

std::optional<FactionState> Factions::view(const std::string& characterId) {
    if (const Entity* entity = m_world.find_character(characterId)) {
        return entity->faction;
    }
    if (!m_store.find_character(characterId)) {
        return std::nullopt;
    }
    const state::CharacterFactionRow row = m_store.faction(characterId);
    return FactionState{row.faction, row.changedNs, row.changes, 0};
}

std::uint64_t Factions::now_ns() const {
    return m_world.clock().wall_time_ns(m_world.clock().now());
}

const gamedata::FactionRow* Factions::row(std::uint8_t faction) const {
    const gamedata::ProgressionTables* data = tables();
    return data != nullptr ? data->faction(faction) : nullptr;
}

std::uint8_t Factions::recruitment_faction(const std::string& achievement) const {
    const gamedata::ProgressionTables* data = tables();
    if (data == nullptr || achievement.empty()) {
        return gamedata::kNoFaction;
    }
    const std::string key = lower(achievement);
    for (const gamedata::FactionRow& faction : data->factions()) {
        if (lower(faction.achievement) == key) {
            return faction.faction;
        }
    }
    return gamedata::kNoFaction;
}

std::uint64_t Factions::wait_left(const FactionState& state) const {
    if (m_world.solo_tuning().removeFactionChangeCooldown) {
        return 0;
    }
    // GetCooldownEndTime (0x30B1DE0): lastFactionChangeTimepoint plus Faction Change Cooldown Seconds; no branch for the count. A time of 0
    // (the join, a character with no change) ends in 1970: no wait.
    const gamedata::ProgressionTables* data = tables();
    if (data == nullptr || state.changedNs == 0) {
        return 0;
    }
    const std::uint64_t end = state.changedNs + static_cast<std::uint64_t>(data->faction_change().cooldownSeconds) * kNanosecondsPerSecond;
    const std::uint64_t now = now_ns();
    return end > now ? end - now : 0;
}

std::uint64_t Factions::change_cost(const Entity& character) const {
    // The cost getter (0x30B1EC0): 0 with no faction, and 0 when the level index (the level of the screen minus 1) is below Faction Change
    // Cost Level (no plus 1: the first cost is at the level 21 of the screen); else the provider of PlayerDataManager (virtual +0x518) with
    // factionChangeCount.
    const gamedata::ProgressionTables* data = tables();
    if (data == nullptr || character.faction.faction == gamedata::kNoFaction || character.progression.level == 0
        || character.progression.level - 1 < data->faction_change().costLevel) {
        return 0;
    }
    // The provider (0x67F8670 -> 0x5C41E30): unsigned min(Max, Min + u16(count) x Increment). Max 0 of the data gives 0 at each level and
    // count (static read S4 of stage QG7).
    const gamedata::FactionChange& change = data->faction_change();
    const std::uint64_t raw = static_cast<std::uint64_t>(change.costMin)
                              + static_cast<std::uint64_t>(change.costIncrement) * static_cast<std::uint64_t>(character.faction.changes);
    return std::min<std::uint64_t>(change.costMax, raw);
}

bool Factions::offered(const Entity& character, std::uint8_t faction) const {
    const gamedata::FactionRow* data = row(faction);
    if (data == nullptr) {
        return false;
    }
    const auto service = [&] {
        return m_world.interactions().require_service(character.characterId, kConversationServiceKind, kServiceFactionSelection)
               == ServiceError::none;
    };
    // The recruitment achievement of the faction (the Bio change panel: CanSetFactionWithResults with the achievement check, 0x30AD140
    // result 10; the states 98xx_Rep*_01_b offer Faction_Selection with it). A character with no faction has no Bio change button
    // (UpdateFactionButton of skills/bio.luac): it needs the service of the conversation.
    const Quests& quests = m_world.quests();
    const bool achievement = (!data->achievement.empty() && quests.conditional(character, data->achievement))
                             || (!data->legacyAchievement.empty() && quests.conditional(character, data->legacyAchievement));
    if (achievement && (character.faction.faction != gamedata::kNoFaction || service())) {
        return true;
    }
    // The recruitment: the active objective whose completion achievement is the RequiredAchievementId of the faction, with its
    // TaskChooseFaction task active (the states 98xx_Rep*_01 need RequiredActiveObjectiveId and RequiredActiveTaskId and offer
    // Faction_Selection), and the service of that conversation.
    return quests.choose_faction_active(character, faction) && service();
}

FactionError Factions::check(const Entity& character, std::uint8_t faction, std::uint64_t* cost, std::uint64_t* waitNs) const {
    if (tables() == nullptr) {
        return FactionError::noData;
    }
    if (faction == gamedata::kNoFaction || faction > gamedata::kFactionCount) {
        return FactionError::badFaction;
    }
    if (faction == character.faction.faction) {
        return FactionError::sameFaction;
    }
    if (!offered(character, faction)) {
        return FactionError::notOffered;
    }
    // A change (the character has a faction): the wait, then the cost. The join of a character with no faction has neither (the getters
    // return no wait for the time 0, and 0 Azoth with no faction).
    const std::uint64_t left = wait_left(character.faction);
    if (waitNs != nullptr) {
        *waitNs = left;
    }
    if (left != 0) {
        return FactionError::onCooldown;
    }
    const std::uint64_t price = change_cost(character);
    if (cost != nullptr) {
        *cost = price;
    }
    if (price != 0 && Skills::balance(character.skills, kAzothCurrency) < price) {
        return FactionError::notEnoughAzoth;
    }
    return FactionError::none;
}

FactionResult Factions::request(Entity& character, std::uint8_t faction) {
    ++m_counts.requests;
    FactionResult result;
    result.inWorld = true;
    result.before = character.faction.faction;
    result.state = character.faction;
    std::uint64_t cost = 0;
    std::uint64_t wait = 0;
    result.error = check(character, faction, &cost, &wait);
    result.waitNs = wait;
    if (!result.ok()) {
        ++m_counts.refusals;
        // The client published the faction of the request on its HUD (0x30C2E50) and its conversation waits for a faction field: the owner
        // gets the faction of the server again (the apply 0x30B6210 republishes a received field also when it is the same value).
        m_world.touch(character.id, ComponentKey::faction);
        log::write("factions: the request of character %s for the faction %s (%u) is refused: %s; the faction stays %s",
                   character.characterId.c_str(), faction_name(faction), faction, faction_error_text(result.error),
                   faction_name(character.faction.faction));
        return result;
    }
    FactionState after = character.faction;
    after.faction = faction;
    if (character.faction.faction != gamedata::kNoFaction) {
        // A change: the wait starts now, and the count goes up (factionChangeCount). The join of a character with no faction keeps the time
        // 0: the first change from the Bio screen has no wait (owg_faction_select_confirm: "you can change your faction from the Bio screen
        // once. After that, you can change it again every 30 days").
        after.changedNs = now_ns();
        after.changes = static_cast<std::uint16_t>(std::min<std::uint32_t>(after.changes + 1U, 0xFFFF));
    }
    return apply(&character, character.characterId, character.faction, after, cost, "the request of the client");
}

FactionResult Factions::set(const std::string& characterId, const FactionCommand& command) {
    FactionResult result;
    if (command.faction > gamedata::kFactionCount) {
        result.error = FactionError::badFaction;
        return result;
    }
    Entity* character = m_world.find_character(characterId);
    const std::optional<FactionState> before = character != nullptr ? std::optional<FactionState>(character->faction) : view(characterId);
    if (!before) {
        result.error = FactionError::unknownCharacter;
        return result;
    }
    FactionState after = *before;
    after.faction = command.faction;
    if (command.changedNs) {
        after.changedNs = *command.changedNs;
    }
    if (command.changes) {
        after.changes = *command.changes;
    }
    return apply(character, characterId, *before, after, 0, "a command");
}

FactionResult Factions::apply(Entity* character, const std::string& characterId, const FactionState before, FactionState after,
                              std::uint64_t cost, const char* what) {
    // `before` is a copy: the caller can give the state of the entity, which this function changes.
    FactionResult result;
    result.inWorld = character != nullptr;
    result.before = before.faction;
    result.state = before;
    result.cost = cost;
    const auto refuse = [&](FactionError error) {
        result.error = error;
        if (character != nullptr) {
            m_world.touch(character->id, ComponentKey::faction);
        }
        log::write("factions: the change of character %s to %s (%s) is refused: %s; no change", characterId.c_str(), faction_name(after.faction),
                   what, faction_error_text(error));
        return result;
    };
    // One transaction: the faction row and the Azoth of the cost (the skills rows).
    Skills::Plan pay = m_world.skills().plan_none(characterId);
    if (cost != 0) {
        const ProgressError error = pay.ok() ? m_world.skills().add_balance(pay, kAzothCurrency, -static_cast<std::int64_t>(cost), 0)
                                             : pay.error;
        if (error != ProgressError::none) {
            return refuse(error == ProgressError::notEnoughBalance ? FactionError::notEnoughAzoth : FactionError::storeFailed);
        }
    }
    // Code review of stage QG7, finding QG7R-R1 (MP-7): the quest ends of the change go into the same transaction (the quest plan with the
    // faction row and the cost as its hook); a refused part changes nothing.
    QuestCommitHook hook;
    hook.write = [&]() {
        return m_store.write_faction(characterId, state::CharacterFactionRow{after.faction, after.changedNs, after.changes})
               && (cost == 0 || m_world.skills().write(pay));
    };
    const std::optional<QuestError> ended =
        character != nullptr && before.faction != after.faction ? m_world.quests().faction_ends(*character, after.faction, hook) : std::nullopt;
    if (ended) {
        if (*ended != QuestError::none) {
            return refuse(FactionError::storeFailed);
        }
    } else {
        state::Store::Batch batch(m_store);
        const bool written = batch.open() && hook.write() && batch.commit();
        if (!written) {
            return refuse(FactionError::storeFailed);
        }
    }
    if (cost != 0) {
        (void)m_world.skills().finish(pay, "the cost of a faction change");
    }
    if (before.faction == gamedata::kNoFaction && after.faction != gamedata::kNoFaction) {
        ++m_counts.joins;
    } else if (before.faction != after.faction) {
        ++m_counts.changes;
    }
    result.state = after;
    log::write("factions: character %s: %s -> %s (%s; last change %llu, %u change(s), %llu Azoth)", characterId.c_str(),
               faction_name(before.faction), faction_name(after.faction), what, static_cast<unsigned long long>(after.changedNs),
               after.changes, static_cast<unsigned long long>(cost));
    if (character == nullptr) {
        return result;
    }
    const Revision revision = m_world.touch(character->id, ComponentKey::faction);
    after.publicChanged = before.faction != after.faction ? revision : before.publicChanged;
    character->faction = after;
    result.state = after;
    // The quests of the character: the gates, TaskChooseFaction, the objectives with ShouldResetOnFactionChange, the rank-up rows
    // (docs/systems/factions.md, the quests).
    if (before.faction != after.faction) {
        // Phase 17A: changing faction resets open-world PvP/FFA flagging so solo PvE stays safe.
        if (character->faction.pvpFlag || character->faction.ffaFlag || character->faction.pendingPvpFlag) {
            character->faction.pvpFlag = false;
            character->faction.ffaFlag = false;
            character->faction.pendingPvpFlag = false;
            character->faction.pendingPvpTarget = false;
            character->faction.pendingPvpTimepointNs = 0;
            character->faction.pvpChanged = revision;
        }
        m_world.quests().faction_changed(*character, before.faction);
        // Code review of stage QG6b, finding QG6BR-R5: an open faction board of the old faction closes (a new open checks the faction).
        m_world.missions().faction_changed(*character);
    }
    return result;
}

PvpFlagResult Factions::request_pvp_flag(Entity& character, bool enable, bool ffa, bool forceImmediate) {
    PvpFlagResult result;
    const auto fill = [&]() {
        result.pvpFlag = character.faction.pvpFlag;
        result.ffaFlag = character.faction.ffaFlag;
        result.pending = character.faction.pendingPvpFlag;
        result.pendingTimepointNs = character.faction.pendingPvpTimepointNs;
        return result;
    };
    if (character.kind != EntityKind::player) {
        result.error = FactionError::notInWorld;
        return fill();
    }
    const bool inSettlement = m_world.in_settlement(character);
    if (character.faction.inSanctuary != inSettlement) {
        character.faction.inSanctuary = inSettlement;
        character.faction.sanctuaryChanged = m_world.touch(character.id, ComponentKey::faction);
    }
    const bool sanctuary = forceImmediate || inSettlement;
    const std::uint64_t now = now_ns();
    if (enable) {
        if (character.faction.faction == gamedata::kNoFaction && !ffa) {
            result.error = FactionError::noFaction;
            m_world.touch(character.id, ComponentKey::faction);
            return fill();
        }
        if (!sanctuary) {
            result.error = FactionError::notInSanctuary;
            m_world.touch(character.id, ComponentKey::faction);
            return fill();
        }
        character.faction.pvpFlag = true;
        character.faction.ffaFlag = ffa;
        character.faction.pendingPvpFlag = false;
        character.faction.pendingPvpTarget = false;
        character.faction.pendingPvpTimepointNs = 0;
        const Revision rev = m_world.touch(character.id, ComponentKey::faction);
        character.faction.pvpChanged = rev;
        ++m_counts.pvpFlags;
        log::write("factions: character %s flagged for %s PvP%s", character.characterId.c_str(),
                   ffa ? "FFA" : faction_name(character.faction.faction),
                   forceImmediate ? " (immediate)" : " (sanctuary)");
        return fill();
    }
    // Unflagging (enable == false): always allowed; immediate in sanctuary (or forceImmediate), 30s pending timer outside.
    if (!character.faction.pvpFlag && !character.faction.ffaFlag && !character.faction.pendingPvpFlag) {
        return fill();
    }
    if (sanctuary) {
        character.faction.pvpFlag = false;
        character.faction.ffaFlag = false;
        character.faction.pendingPvpFlag = false;
        character.faction.pendingPvpTarget = false;
        character.faction.pendingPvpTimepointNs = 0;
        const Revision rev = m_world.touch(character.id, ComponentKey::faction);
        character.faction.pvpChanged = rev;
        ++m_counts.pvpUnflags;
        log::write("factions: character %s unflagged from PvP%s", character.characterId.c_str(),
                   forceImmediate ? " (immediate)" : " (sanctuary)");
        return fill();
    }
    character.faction.pendingPvpFlag = true;
    character.faction.pendingPvpTarget = false;
    character.faction.pendingPvpTimepointNs = now + kPvpUnflagDelayNs;
    m_world.touch(character.id, ComponentKey::faction);
    log::write("factions: character %s started 30s pending PvP unflag outside sanctuary", character.characterId.c_str());
    return fill();
}

void Factions::tick() {
    const std::uint64_t now = now_ns();
    std::vector<EntityId> due;
    std::vector<std::pair<EntityId, bool>> sanctuaryUpdates;
    for (const auto& [id, entity] : m_world.entities()) {
        if (entity.kind != EntityKind::player) {
            continue;
        }
        const bool inSettlement = m_world.in_settlement(entity);
        if (entity.faction.inSanctuary != inSettlement) {
            sanctuaryUpdates.emplace_back(id, inSettlement);
        }
        if (entity.faction.pendingPvpFlag && entity.faction.pendingPvpTimepointNs != 0
            && now >= entity.faction.pendingPvpTimepointNs) {
            due.push_back(id);
        }
    }
    for (const auto& [id, inSettlement] : sanctuaryUpdates) {
        Entity* character = m_world.find(id);
        if (character == nullptr) {
            continue;
        }
        character->faction.inSanctuary = inSettlement;
        character->faction.sanctuaryChanged = m_world.touch(character->id, ComponentKey::faction);
    }
    for (const EntityId id : due) {
        Entity* character = m_world.find(id);
        if (character == nullptr || !character->faction.pendingPvpFlag) {
            continue;
        }
        const bool targetFlag = character->faction.pendingPvpTarget;
        character->faction.pvpFlag = targetFlag;
        if (!targetFlag) {
            character->faction.ffaFlag = false;
            ++m_counts.pvpUnflags;
        } else {
            ++m_counts.pvpFlags;
        }
        character->faction.pendingPvpFlag = false;
        character->faction.pendingPvpTarget = false;
        character->faction.pendingPvpTimepointNs = 0;
        const Revision rev = m_world.touch(character->id, ComponentKey::faction);
        character->faction.pvpChanged = rev;
        log::write("factions: character %s pending PvP transition completed (pvpFlag=%u)", character->characterId.c_str(),
                   targetFlag ? 1U : 0U);
    }
    tick_forts(now);
}

bool Factions::are_hostile(const Entity& attacker, const Entity& target) {
    if (attacker.kind != EntityKind::player || target.kind != EntityKind::player) {
        return false;
    }
    if (attacker.id == target.id || attacker.space != target.space) {
        return false;
    }
    // Phase 21T-C: only the two players of an accepted duel. Every other pair keeps the existing rules.
    if (attacker.duelId != 0 && attacker.duelId == target.duelId
        && attacker.duelOpponent == target.id && target.duelOpponent == attacker.id) {
        return attacker.duelActive && target.duelActive;
    }
    // Phase 17C: inside an instanced PvP match, opposing teams (1 vs 2) are hostile even if same open-world faction; teammates cannot friendly-fire.
    if (attacker.faction.pvpMatchTeam != 0 || target.faction.pvpMatchTeam != 0) {
        return attacker.faction.pvpMatchTeam != 0 && target.faction.pvpMatchTeam != 0
               && attacker.faction.pvpMatchTeam != target.faction.pvpMatchTeam;
    }
    // Solo PvE immunity: BOTH players must be explicitly PvP-flagged in open world.
    if (!attacker.faction.pvpFlag || !target.faction.pvpFlag) {
        return false;
    }
    if (attacker.faction.ffaFlag || target.faction.ffaFlag) {
        return true;
    }
    return attacker.faction.faction != gamedata::kNoFaction && target.faction.faction != gamedata::kNoFaction
           && attacker.faction.faction != target.faction.faction;
}

bool Factions::can_attack_player(const Entity& attacker, const Entity& target) const {
    if (!are_hostile(attacker, target)) {
        return false;
    }
    // An accepted duel is consensual, so the pair can fight wherever it started.
    if (attacker.duelId != 0 && attacker.duelId == target.duelId
        && attacker.duelOpponent == target.id && target.duelOpponent == attacker.id) {
        return true;
    }
    // Instanced PvP matches run in dedicated spaces and are not blocked by open-world settlement sanctuaries.
    if (attacker.faction.pvpMatchTeam != 0 && target.faction.pvpMatchTeam != 0) {
        return true;
    }
    if (m_world.in_settlement(attacker) || m_world.in_settlement(target)) {
        return false;
    }
    return true;
}

void Factions::note_pvp_damage(const Entity& attacker, const Entity& victim, float damage) {
    if (!are_hostile(attacker, victim) || !(damage > 0.0F)) {
        return;
    }
    const std::uint64_t now = now_ns();
    auto& list = m_pvpDamage[victim.id];
    list.erase(std::remove_if(list.begin(), list.end(), [&](const PvpContribution& entry) {
                   return now > entry.lastHitNs && (now - entry.lastHitNs) > kPvpContributionWindowNs;
               }),
               list.end());
    for (PvpContribution& entry : list) {
        if (entry.attacker == attacker.id) {
            entry.lastHitNs = now;
            entry.damage += damage;
            return;
        }
    }
    list.push_back(PvpContribution{attacker.id, now, damage});
}

void Factions::on_player_killed(Entity& killer, Entity& victim) {
    if (!are_hostile(killer, victim)) {
        return;
    }
    const std::uint64_t now = now_ns();
    std::vector<Entity*> credited;
    credited.push_back(&killer);
    if (const auto found = m_pvpDamage.find(victim.id); found != m_pvpDamage.end()) {
        for (const PvpContribution& entry : found->second) {
            if (entry.attacker == killer.id) {
                continue;
            }
            if (now > entry.lastHitNs && (now - entry.lastHitNs) > kPvpContributionWindowNs) {
                continue;
            }
            if (Entity* contributor = m_world.find(entry.attacker);
                contributor != nullptr && contributor->kind == EntityKind::player && are_hostile(*contributor, victim)) {
                credited.push_back(contributor);
            }
        }
        m_pvpDamage.erase(found);
    }
    ++m_counts.pvpKills;
    for (Entity* recipient : credited) {
        recipient->faction.pvpXp += kPvpKillXp;
        recipient->faction.azothSalt += kPvpKillAzothSalt;
    }
    const std::vector<std::string> categories = {"player", "pvpplayer", "enemyplayer"};
    m_world.quests().killed(victim, credited, categories, {}, {});
    if (victim.faction.pvpMatchTeam != 0) {
        m_world.instances().on_pvp_match_kill(killer, victim);
    }
    log::write("factions: PvP kill: %s defeated %s (%zu credited, +%llu PvpXp, +%llu AzothSalt each)",
               killer.characterId.c_str(), victim.characterId.c_str(), credited.size(),
               static_cast<unsigned long long>(kPvpKillXp), static_cast<unsigned long long>(kPvpKillAzothSalt));
}

void Factions::forget_pvp(EntityId entityId) {
    m_pvpDamage.erase(entityId);
    for (auto& [victim, list] : m_pvpDamage) {
        list.erase(std::remove_if(list.begin(), list.end(), [&](const PvpContribution& entry) { return entry.attacker == entityId; }),
                   list.end());
    }
}

void Factions::set_pois(const gamedata::PoiData* pois) {
    m_forts.clear();
    if (pois == nullptr || !pois->loaded()) {
        return;
    }
    for (const gamedata::Poi& poi : pois->pois()) {
        std::string tag;
        if (!is_fort_control_poi(poi, tag)) {
            continue;
        }
        FortControlPoint fort;
        fort.poiId = poi.id;
        fort.territory = poi.territory;
        fort.tag = std::move(tag);
        fort.x = poi.center[0];
        fort.y = poi.center[1];
        fort.radius = kFortCaptureRadius;
        m_forts.push_back(std::move(fort));
    }
    if (!m_forts.empty()) {
        log::write("factions: loaded %zu Fort Control Points across open-world territories", m_forts.size());
    }
}

void Factions::register_fort(FortControlPoint fort) {
    for (FortControlPoint& existing : m_forts) {
        if (existing.poiId != 0 && existing.poiId == fort.poiId) {
            existing = std::move(fort);
            return;
        }
    }
    m_forts.push_back(std::move(fort));
}

const FortControlPoint* Factions::fort_by_poi(std::uint32_t poiId) const {
    for (const FortControlPoint& fort : m_forts) {
        if (fort.poiId == poiId) {
            return &fort;
        }
    }
    return nullptr;
}

const FortControlPoint* Factions::fort_in_territory(std::uint16_t territory) const {
    for (const FortControlPoint& fort : m_forts) {
        if (fort.territory == territory) {
            return &fort;
        }
    }
    return nullptr;
}

void Factions::tick_forts(std::uint64_t now) {
    if (m_forts.empty()) {
        return;
    }
    struct Side {
        std::uint8_t faction{0};
        bool ffa{false};
        std::vector<EntityId> players;
    };
    for (FortControlPoint& fort : m_forts) {
        if (fort.lastTickNs == 0 || now <= fort.lastTickNs) {
            fort.lastTickNs = now;
            continue;
        }
        const float dtSec = std::min(30.0F, static_cast<float>(now - fort.lastTickNs) / static_cast<float>(kNanosecondsPerSecond));
        fort.lastTickNs = now;
        if (!(dtSec > 0.0F)) {
            continue;
        }
        const float radiusSq = fort.radius * fort.radius;
        std::vector<Side> sides;
        for (const auto& [id, entity] : m_world.entities()) {
            // Strict solo PvE immunity: unflagged, dead, in-match, or non-open-world players are completely ignored.
            if (entity.kind != EntityKind::player || entity.space != kMainSpace || entity.life.dead
                || !(entity.vitals.health > 0.0F) || !entity.faction.pvpFlag || entity.faction.pvpMatchTeam != 0) {
                continue;
            }
            const float dx = entity.position.x - fort.x;
            const float dy = entity.position.y - fort.y;
            if ((dx * dx + dy * dy) > radiusSq) {
                continue;
            }
            if (entity.faction.ffaFlag) {
                const std::uint8_t capFaction =
                    entity.faction.faction != gamedata::kNoFaction ? entity.faction.faction : kFfaControlFaction;
                sides.push_back(Side{capFaction, true, {id}});
            } else if (entity.faction.faction != gamedata::kNoFaction) {
                bool placed = false;
                for (Side& side : sides) {
                    if (!side.ffa && side.faction == entity.faction.faction) {
                        side.players.push_back(id);
                        placed = true;
                        break;
                    }
                }
                if (!placed) {
                    sides.push_back(Side{entity.faction.faction, false, {id}});
                }
            }
        }
        if (sides.empty()) {
            fort.contested = false;
            if (fort.ownerFaction == 0 && fort.progress > 0.0F && fort.progress < 100.0F) {
                fort.progress = std::max(0.0F, fort.progress - kFortDecayRatePerSec * dtSec);
                if (fort.progress == 0.0F) {
                    fort.capturingFaction = 0;
                }
            }
            continue;
        }
        std::size_t topIdx = 0;
        std::size_t topCount = 0;
        std::size_t secondCount = 0;
        for (std::size_t i = 0; i < sides.size(); ++i) {
            const std::size_t n = sides[i].players.size();
            if (n > topCount) {
                secondCount = topCount;
                topCount = n;
                topIdx = i;
            } else if (n > secondCount) {
                secondCount = n;
            }
        }
        if (sides.size() >= 2 && topCount == secondCount) {
            // Opposing flagged players tied in the ring: capture is contested and paused.
            fort.contested = true;
            continue;
        }
        fort.contested = (sides.size() >= 2);
        const Side& leader = sides[topIdx];
        const std::size_t netCount = topCount - secondCount;
        const float rate = std::min(kFortMaxCaptureRatePerSec,
                                    kFortCaptureRatePerSec + kFortExtraPlayerBonus * static_cast<float>(netCount > 0 ? netCount - 1 : 0));
        const float delta = rate * dtSec;
        if (fort.ownerFaction == leader.faction) {
            // Already owned by leader's faction: restore any partial drain back to 100%.
            if (fort.progress < 100.0F) {
                fort.capturingFaction = leader.faction;
                fort.progress = std::min(100.0F, fort.progress + delta);
            }
            continue;
        }
        if (fort.capturingFaction != leader.faction && fort.progress > 0.0F) {
            fort.progress -= delta;
            if (fort.progress <= 0.0F) {
                const float overflow = -fort.progress;
                fort.ownerFaction = 0;
                for (LandClaim& claim : m_world.world_entity().object.landClaims) {
                    if (claim.territory == fort.territory && claim.ownerFaction != 0) {
                        claim.ownerFaction = 0;
                        m_world.touch(m_world.world_entity().id, ComponentKey::landClaims);
                    }
                }
                fort.capturingFaction = leader.faction;
                fort.progress = std::min(100.0F, overflow);
            }
        } else {
            fort.capturingFaction = leader.faction;
            fort.progress = std::min(100.0F, fort.progress + delta);
        }
        if (fort.progress >= 100.0F) {
            const std::uint8_t prevOwner = fort.ownerFaction;
            fort.ownerFaction = leader.faction;
            // Phase 20B-1: the territory panel reads the owner of the claim of the territory.
            {
                Entity& worldEntity = m_world.world_entity();
                for (LandClaim& claim : worldEntity.object.landClaims) {
                    if (claim.territory == fort.territory) {
                        const std::uint8_t owner = fort.ownerFaction >= 1 && fort.ownerFaction <= 3 ? fort.ownerFaction : 0;
                        if (claim.ownerFaction != owner) {
                            claim.ownerFaction = owner;
                            m_world.touch(worldEntity.id, ComponentKey::landClaims);
                        }
                    }
                }
            }
            fort.capturingFaction = leader.faction;
            fort.progress = 100.0F;
            ++fort.takeovers;
            ++m_counts.fortTakeovers;
            const std::string terrKey = std::to_string(fort.territory);
            for (const EntityId pid : leader.players) {
                Entity* player = m_world.find(pid);
                if (player == nullptr || player->kind != EntityKind::player || !player->faction.pvpFlag) {
                    continue;
                }
                player->faction.pvpXp += kFortTakeoverPvpXp;
                player->faction.azothSalt += kFortTakeoverAzothSalt;
                QuestEvent cpEvent;
                cpEvent.kind = QuestEventKind::controlPoint;
                cpEvent.keys = {terrKey};
                cpEvent.amounts = {1U};
                m_world.quests().event(*player, cpEvent);
                QuestEvent geEvent;
                geEvent.kind = QuestEventKind::gameEvent;
                geEvent.keys = {"pvp_forttakeover"};
                geEvent.amounts = {1U};
                m_world.quests().event(*player, geEvent);
            }
            log::write("factions: Fort Control Point %s (poi=%u, territory=%u) captured by faction %u (was %u; %zu players credited)",
                       fort.tag.c_str(), fort.poiId, static_cast<unsigned>(fort.territory), static_cast<unsigned>(leader.faction),
                       static_cast<unsigned>(prevOwner), leader.players.size());
        }
    }
}

} // namespace soulwarden::backend::world

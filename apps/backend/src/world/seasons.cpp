#include "world/seasons.h"
#include "gamedata/season10_tables.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <string>
#include <vector>

#include "gamedata/creature_data.h"
#include "gamedata/loot_tables.h"
#include "core/logging/log.h"
#include "state/store.h"
#include "world/entity.h"
#include "world/solo_tuning.h"
#include "world/world.h"

namespace soulwarden::backend::world {

namespace {

constexpr std::array<std::array<std::uint32_t, 4>, 10> kCardLines{{
    {0, 1, 2, 3},
    {4, 5, 6, 7},
    {8, 9, 10, 11},
    {12, 13, 14, 15},
    {0, 4, 8, 12},
    {1, 5, 9, 13},
    {2, 6, 10, 14},
    {3, 7, 11, 15},
    {0, 5, 10, 15},
    {3, 6, 9, 12},
}};

constexpr std::array<const char*, 7> kSeasonLootTables{{
    "SeasonsArmorBySlot_Leg",
    "SeasonsWeapons_bonus",
    "SeasonsRings_Leg",
    "SeasonsEarrings_Leg",
    "SeasonsAmulets_Leg",
    "Season8Items",
    "SeasonalServer_Bonus_Box",
}};

struct CardTaskTemplate {
    SeasonTaskKind kind;
    const char* label;
    std::uint32_t target;
};

constexpr std::array<CardTaskTemplate, 16> kCardPool{{
    {SeasonTaskKind::creatureKill, "Defeat 5 Creatures", 5},
    {SeasonTaskKind::creatureKill, "Defeat 10 Creatures", 10},
    {SeasonTaskKind::eliteKill, "Defeat 1 Elite or Boss", 1},
    {SeasonTaskKind::eliteKill, "Defeat 2 Elites or Bosses", 2},
    {SeasonTaskKind::questComplete, "Complete 1 Quest", 1},
    {SeasonTaskKind::questComplete, "Complete 2 Quests", 2},
    {SeasonTaskKind::gather, "Gather 5 Resources", 5},
    {SeasonTaskKind::gather, "Gather 10 Resources", 10},
    {SeasonTaskKind::craft, "Craft 3 Items", 3},
    {SeasonTaskKind::craft, "Craft 5 Items", 5},
    {SeasonTaskKind::breachClose, "Close 1 Corrupted Breach", 1},
    {SeasonTaskKind::invasionWin, "Clear 1 Settlement Invasion", 1},
    {SeasonTaskKind::creatureKill, "Defeat 8 Creatures", 8},
    {SeasonTaskKind::gather, "Gather 8 Resources", 8},
    {SeasonTaskKind::craft, "Craft 2 Items", 2},
    {SeasonTaskKind::questComplete, "Complete 1 Mission or Quest", 1},
}};

std::string lower_ascii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        out.push_back(static_cast<char>(std::tolower(c)));
    }
    return out;
}

std::string metadata_key(const std::string& characterId) {
    return "seasons.char." + characterId + ".s" + std::to_string(kActiveSeasonId);
}

bool contains_level(const std::vector<std::uint32_t>& levels, std::uint32_t level) {
    return std::find(levels.begin(), levels.end(), level) != levels.end();
}

const char* task_kind_name(SeasonTaskKind kind) {
    switch (kind) {
        case SeasonTaskKind::creatureKill: return "creature_kill";
        case SeasonTaskKind::eliteKill: return "elite_kill";
        case SeasonTaskKind::questComplete: return "quest_complete";
        case SeasonTaskKind::gather: return "gather";
        case SeasonTaskKind::craft: return "craft";
        case SeasonTaskKind::breachClose: return "breach_close";
        case SeasonTaskKind::invasionWin: return "invasion_win";
        case SeasonTaskKind::activityStamp: return "activity_stamp";
        case SeasonTaskKind::activityCardComplete: return "activity_card_complete";
        case SeasonTaskKind::seasonLevel: return "season_level";
        case SeasonTaskKind::seasonXp: return "season_xp";
    }
    return "unknown";
}

} // namespace

SeasonManager::SeasonManager(World& world) : m_world(world) {}

std::uint32_t SeasonManager::season_xp_trophy_count(const Entity& character) {
    std::uint32_t count = 0;
    for (const std::string& buff : character.activeTrophyBuffs) {
        const std::string low = lower_ascii(buff);
        if (low.find("trophyseasonxpbonus") != std::string::npos) {
            ++count;
            if (count >= kMaxSeasonXpTrophies) {
                return kMaxSeasonXpTrophies;
            }
        }
    }
    return count;
}

float SeasonManager::season_xp_trophy_bonus(const Entity& character) {
    return static_cast<float>(season_xp_trophy_count(character)) * kSeasonXpPerTrophyBonus;
}

std::uint32_t SeasonManager::level_for_xp(std::uint64_t xp) {
    const std::uint64_t levelsGained = xp / kSeasonXpPerLevel;
    const std::uint64_t lvl = 1 + levelsGained;
    return static_cast<std::uint32_t>(std::min<std::uint64_t>(lvl, kMaxSeasonLevel));
}

std::uint32_t SeasonManager::chapter_required_tasks(std::uint32_t chapter) {
    // Verified from client build 22469132 javelindata_chapterdata_season10.datasheet: 2, 2, 3, 3, 4.
    switch (chapter) {
    case 1: return 2U;
    case 2: return 2U;
    case 3: return 3U;
    case 4: return 3U;
    case 5: return 4U;
    default: return kJourneyChapterRequiredTasks;
    }
}

std::uint32_t SeasonManager::completed_lines(const ActivityCardState& card) {
    std::uint32_t count = 0;
    for (const auto& line : kCardLines) {
        if (card.squares[line[0]].stamped && card.squares[line[1]].stamped && card.squares[line[2]].stamped
            && card.squares[line[3]].stamped) {
            ++count;
        }
    }
    return count;
}

void SeasonManager::init_card(ActivityCardState& card, std::uint32_t cardIndex, std::uint32_t seedSalt) const {
    card.cardIndex = std::max<std::uint32_t>(1, cardIndex);
    card.lineBonusMask = 0;
    for (std::uint32_t i = 0; i < kActivityCardSize; ++i) {
        const std::size_t idx = (static_cast<std::size_t>(i) + static_cast<std::size_t>(card.cardIndex) * 5U + seedSalt * 3U)
                                % kCardPool.size();
        const CardTaskTemplate& tpl = kCardPool[idx];
        card.squares[i] = ActivitySquare{tpl.kind, tpl.label, tpl.target, 0, false, false};
    }
}

void SeasonManager::init_chapters(std::array<JourneyChapter, kJourneyChapterCount>& chapters) const {
    chapters[0] = JourneyChapter{
        1,
        "Chapter 1: Aeternum Arrival",
        false,
        {
            {"s10_ch1_kills", SeasonTaskKind::creatureKill, "Defeat 15 Creatures", 15, 0},
            {"s10_ch1_quests", SeasonTaskKind::questComplete, "Complete 3 Quests", 3, 0},
            {"s10_ch1_gather", SeasonTaskKind::gather, "Gather 15 Resources", 15, 0},
            {"s10_ch1_craft", SeasonTaskKind::craft, "Craft 5 Items", 5, 0},
            {"s10_ch1_stamps", SeasonTaskKind::activityStamp, "Stamp 4 Activity Card Squares", 4, 0},
            {"s10_ch1_xp", SeasonTaskKind::seasonXp, "Earn 2,750 Season XP", 2750, 0},
        },
    };
    chapters[1] = JourneyChapter{
        2,
        "Chapter 2: Corruption Hunter",
        false,
        {
            {"s10_ch2_breach", SeasonTaskKind::breachClose, "Close 2 Corrupted Breaches", 2, 0},
            {"s10_ch2_elite", SeasonTaskKind::eliteKill, "Defeat 3 Elites or Bosses", 3, 0},
            {"s10_ch2_quests", SeasonTaskKind::questComplete, "Complete 6 Quests", 6, 0},
            {"s10_ch2_gather", SeasonTaskKind::gather, "Gather 30 Resources", 30, 0},
            {"s10_ch2_card", SeasonTaskKind::activityCardComplete, "Complete 1 Activity Card", 1, 0},
            {"s10_ch2_lvl", SeasonTaskKind::seasonLevel, "Reach Season Pass Level 10", 10, 0},
        },
    };
    chapters[2] = JourneyChapter{
        3,
        "Chapter 3: Settlement Defender",
        false,
        {
            {"s10_ch3_inv", SeasonTaskKind::invasionWin, "Clear 1 Settlement Defense Invasion", 1, 0},
            {"s10_ch3_breach", SeasonTaskKind::breachClose, "Close 5 Corrupted Breaches", 5, 0},
            {"s10_ch3_elite", SeasonTaskKind::eliteKill, "Defeat 8 Elites or Bosses", 8, 0},
            {"s10_ch3_craft", SeasonTaskKind::craft, "Craft 20 Items", 20, 0},
            {"s10_ch3_stamps", SeasonTaskKind::activityStamp, "Stamp 16 Activity Card Squares", 16, 0},
            {"s10_ch3_lvl", SeasonTaskKind::seasonLevel, "Reach Season Pass Level 20", 20, 0},
        },
    };
    chapters[3] = JourneyChapter{
        4,
        "Chapter 4: Nighthaven Veteran",
        false,
        {
            {"s10_ch4_inv", SeasonTaskKind::invasionWin, "Clear 2 Settlement Defense Invasions", 2, 0},
            {"s10_ch4_breach", SeasonTaskKind::breachClose, "Close 10 Corrupted Breaches", 10, 0},
            {"s10_ch4_elite", SeasonTaskKind::eliteKill, "Defeat 15 Elites or Bosses", 15, 0},
            {"s10_ch4_card", SeasonTaskKind::activityCardComplete, "Complete 3 Activity Cards", 3, 0},
            {"s10_ch4_quests", SeasonTaskKind::questComplete, "Complete 15 Quests", 15, 0},
            {"s10_ch4_lvl", SeasonTaskKind::seasonLevel, "Reach Season Pass Level 40", 40, 0},
        },
    };
    chapters[4] = JourneyChapter{
        5,
        "Chapter 5: Master of Nighthaven",
        false,
        {
            {"s10_ch5_inv", SeasonTaskKind::invasionWin, "Clear 3 Settlement Defense Invasions", 3, 0},
            {"s10_ch5_breach", SeasonTaskKind::breachClose, "Close 15 Corrupted Breaches", 15, 0},
            {"s10_ch5_elite", SeasonTaskKind::eliteKill, "Defeat 25 Elites or Bosses", 25, 0},
            {"s10_ch5_card", SeasonTaskKind::activityCardComplete, "Complete 5 Activity Cards", 5, 0},
            {"s10_ch5_lvl", SeasonTaskKind::seasonLevel, "Reach Season Pass Level 65", 65, 0},
            {"s10_ch5_xp", SeasonTaskKind::seasonXp, "Earn 150,000 Season XP", 150000, 0},
        },
    };
}

CharacterSeasonState& SeasonManager::load_or_init(const std::string& characterId) {
    if (auto it = m_cache.find(characterId); it != m_cache.end()) {
        return it->second;
    }
    CharacterSeasonState st;
    st.seasonId = kActiveSeasonId;
    init_card(st.card, 1, 0);
    init_chapters(st.chapters);

    if (const auto raw = m_world.store().get_metadata(metadata_key(characterId)); raw && !raw->empty()) {
        try {
            const nlohmann::json j = nlohmann::json::parse(*raw);
            if (j.is_object()) {
                st.xp = j.value("xp", std::uint64_t{0});
                if (j.contains("claimedFree") && j["claimedFree"].is_array()) {
                    for (const auto& lv : j["claimedFree"]) {
                        if (lv.is_number_unsigned()) {
                            st.claimedFree.push_back(lv.get<std::uint32_t>());
                        }
                    }
                }
                if (j.contains("claimedPremium") && j["claimedPremium"].is_array()) {
                    for (const auto& lv : j["claimedPremium"]) {
                        if (lv.is_number_unsigned()) {
                            st.claimedPremium.push_back(lv.get<std::uint32_t>());
                        }
                    }
                }
                if (j.contains("claimedRewardIndices") && j["claimedRewardIndices"].is_array()) {
                    for (const auto& ri : j["claimedRewardIndices"]) {
                        if (ri.is_number_unsigned()) {
                            st.claimedRewardIndices.push_back(static_cast<std::uint16_t>(ri.get<std::uint32_t>()));
                        }
                    }
                }
                if (j.contains("card") && j["card"].is_object()) {
                    const auto& cj = j["card"];
                    st.card.cardIndex = cj.value("cardIndex", 1U);
                    st.card.cardsCompleted = cj.value("cardsCompleted", 0U);
                    st.card.wildStamps = std::min<std::uint32_t>(cj.value("wildStamps", 0U), kMaxWildStamps);
                    st.card.lineBonusMask = cj.value("lineBonusMask", 0U);
                    st.card.rerollCount = static_cast<std::uint8_t>(cj.value("rerollCount", 0U));
                    if (cj.contains("claimedTasksMask") && cj["claimedTasksMask"].is_array() && cj["claimedTasksMask"].size() == 2) {
                        st.card.claimedTasksMask[0] = static_cast<std::uint16_t>(cj["claimedTasksMask"][0].get<std::uint32_t>());
                        st.card.claimedTasksMask[1] = static_cast<std::uint16_t>(cj["claimedTasksMask"][1].get<std::uint32_t>());
                    }
                    if (cj.contains("squares") && cj["squares"].is_array() && cj["squares"].size() == kActivityCardSize) {
                        for (std::uint32_t i = 0; i < kActivityCardSize; ++i) {
                            const auto& sj = cj["squares"][i];
                            st.card.squares[i].kind = static_cast<SeasonTaskKind>(sj.value("kind", 0U));
                            st.card.squares[i].label = sj.value("label", st.card.squares[i].label);
                            st.card.squares[i].target = std::max<std::uint32_t>(1U, sj.value("target", 1U));
                            st.card.squares[i].progress = sj.value("progress", 0U);
                            st.card.squares[i].stamped = sj.value("stamped", false);
                            st.card.squares[i].wildStamped = sj.value("wildStamped", false);
                        }
                    }
                }
                if (j.contains("chapters") && j["chapters"].is_array()) {
                    for (std::size_t ci = 0; ci < std::min<std::size_t>(j["chapters"].size(), kJourneyChapterCount); ++ci) {
                        const auto& chj = j["chapters"][ci];
                        st.chapters[ci].claimed = chj.value("claimed", false);
                        if (chj.contains("progress") && chj["progress"].is_array()) {
                            for (std::size_t ti = 0;
                                 ti < std::min<std::size_t>(chj["progress"].size(), st.chapters[ci].tasks.size()); ++ti) {
                                st.chapters[ci].tasks[ti].progress = chj["progress"][ti].get<std::uint32_t>();
                            }
                        }
                    }
                }
            }
        } catch (...) {
            // Fall back to clean defaults if metadata was corrupted.
        }
    }
    sync_level_and_xp_tasks(st);
    auto [it, _] = m_cache.emplace(characterId, std::move(st));
    return it->second;
}

void SeasonManager::save(const std::string& characterId, const CharacterSeasonState& state) {
    nlohmann::json squares = nlohmann::json::array();
    for (const ActivitySquare& sq : state.card.squares) {
        squares.push_back({
            {"kind", static_cast<std::uint32_t>(sq.kind)},
            {"label", sq.label},
            {"target", sq.target},
            {"progress", sq.progress},
            {"stamped", sq.stamped},
            {"wildStamped", sq.wildStamped},
        });
    }
    nlohmann::json chapters = nlohmann::json::array();
    for (const JourneyChapter& ch : state.chapters) {
        nlohmann::json prog = nlohmann::json::array();
        for (const JourneyTask& t : ch.tasks) {
            prog.push_back(t.progress);
        }
        chapters.push_back({{"chapter", ch.chapter}, {"claimed", ch.claimed}, {"progress", prog}});
    }
    const nlohmann::json payload = {
        {"seasonId", state.seasonId},
        {"xp", state.xp},
        {"claimedFree", state.claimedFree},
        {"claimedPremium", state.claimedPremium},
        {"claimedRewardIndices", state.claimedRewardIndices},
        {"card",
         {
             {"cardIndex", state.card.cardIndex},
             {"cardsCompleted", state.card.cardsCompleted},
             {"wildStamps", state.card.wildStamps},
             {"lineBonusMask", state.card.lineBonusMask},
             {"rerollCount", state.card.rerollCount},
             {"claimedTasksMask", {state.card.claimedTasksMask[0], state.card.claimedTasksMask[1]}},
             {"squares", squares},
         }},
        {"chapters", chapters},
    };
    (void)m_world.store().set_metadata(metadata_key(characterId), payload.dump());
    if (Entity* character = m_world.find_character(characterId)) {
        sync_entity_snapshot(*character);
    }
}

void SeasonManager::check_line_wild_stamps(ActivityCardState& card) {
    for (std::uint32_t li = 0; li < kCardLines.size(); ++li) {
        const std::uint32_t bit = 1U << li;
        if ((card.lineBonusMask & bit) != 0U) {
            continue;
        }
        const auto& line = kCardLines[li];
        if (card.squares[line[0]].stamped && card.squares[line[1]].stamped && card.squares[line[2]].stamped
            && card.squares[line[3]].stamped) {
            card.lineBonusMask |= bit;
            if (card.wildStamps < kMaxWildStamps) {
                ++card.wildStamps;
            }
        }
    }
}

void SeasonManager::sync_level_and_xp_tasks(CharacterSeasonState& state) {
    const std::uint32_t lvl = level_for_xp(state.xp);
    const std::uint32_t xpClamped = static_cast<std::uint32_t>(std::min<std::uint64_t>(state.xp, 1000000000ULL));
    for (JourneyChapter& ch : state.chapters) {
        for (JourneyTask& t : ch.tasks) {
            if (t.kind == SeasonTaskKind::seasonLevel) {
                t.progress = std::min(t.target, std::max(t.progress, lvl));
            } else if (t.kind == SeasonTaskKind::seasonXp) {
                t.progress = std::min(t.target, std::max(t.progress, xpClamped));
            }
        }
    }
}

void SeasonManager::advance_tasks(const std::string& characterId, CharacterSeasonState& state, SeasonTaskKind kind,
                                  std::uint32_t delta) {
    if (delta == 0U) {
        return;
    }
    std::uint32_t newlyStamped = 0;
    for (ActivitySquare& sq : state.card.squares) {
        if (sq.kind == kind && !sq.stamped) {
            sq.progress = std::min(sq.target, sq.progress + delta);
            if (sq.progress >= sq.target) {
                sq.stamped = true;
                ++newlyStamped;
            }
        }
    }
    if (newlyStamped > 0U) {
        check_line_wild_stamps(state.card);
    }
    for (JourneyChapter& ch : state.chapters) {
        for (JourneyTask& t : ch.tasks) {
            if (t.kind == kind && t.progress < t.target) {
                t.progress = std::min(t.target, t.progress + delta);
            }
            if (newlyStamped > 0U && t.kind == SeasonTaskKind::activityStamp && t.progress < t.target) {
                t.progress = std::min(t.target, t.progress + newlyStamped);
            }
        }
    }
    save(characterId, state);
}

SeasonXpAwardResult SeasonManager::award_xp(const std::string& characterId, std::uint64_t baseAmount,
                                            std::string_view source) {
    SeasonXpAwardResult out;
    out.baseAmount = baseAmount;
    const SoloTuning& tuning = m_world.solo_tuning();
    if (!tuning.seasonsEnabled || characterId.empty() || baseAmount == 0U) {
        return out;
    }
    CharacterSeasonState& state = load_or_init(characterId);
    out.levelBefore = level_for_xp(state.xp);
    out.tuningMultiplier = tuning.seasonXpMultiplier;

    if (const Entity* character = m_world.find_character(characterId)) {
        out.trophyCount = season_xp_trophy_count(*character);
        out.trophyBonus = season_xp_trophy_bonus(*character);
    }
    const double mult = static_cast<double>(out.tuningMultiplier) * (1.0 + static_cast<double>(out.trophyBonus));
    const std::uint64_t granted = std::max<std::uint64_t>(1U, static_cast<std::uint64_t>(std::floor(static_cast<double>(baseAmount) * mult)));
    state.xp += granted;
    sync_level_and_xp_tasks(state);
    save(characterId, state);
    if (source != "leaderboard_reward" && granted > 0) {
        m_world.leaderboards().record_season_xp(characterId, granted);
    }

    out.ok = true;
    out.grantedAmount = granted;
    out.totalXp = state.xp;
    out.levelAfter = level_for_xp(state.xp);
    if (out.levelAfter > out.levelBefore) {
        log::write("seasons: character %s reached Season %u (%s) level %u (+%llu XP from %.*s)",
                   characterId.c_str(), kActiveSeasonId, kActiveSeasonName, out.levelAfter,
                   static_cast<unsigned long long>(granted), static_cast<int>(source.size()), source.data());
    }
    return out;
}

void SeasonManager::creature_died(const Entity& creature) {
    if (!m_world.solo_tuning().seasonsEnabled || creature.creature.credit.empty()) {
        return;
    }
    const bool elite = creature.creature.kind != nullptr && is_elite_or_boss(*creature.creature.kind);
    const std::uint64_t xp = elite ? 50ULL : 15ULL;
    std::vector<std::string> credited;
    for (const CreditEntry& entry : creature.creature.credit) {
        if (entry.characterId.empty() || std::find(credited.begin(), credited.end(), entry.characterId) != credited.end()) {
            continue;
        }
        credited.push_back(entry.characterId);
        (void)award_xp(entry.characterId, xp, elite ? "elite_kill" : "creature_kill");
        CharacterSeasonState& state = load_or_init(entry.characterId);
        advance_tasks(entry.characterId, state, SeasonTaskKind::creatureKill, 1);
        if (elite) {
            advance_tasks(entry.characterId, state, SeasonTaskKind::eliteKill, 1);
        }
    }
}

void SeasonManager::record_quest_completed(const std::string& characterId, std::uint64_t eventSeasonsXp) {
    if (!m_world.solo_tuning().seasonsEnabled || characterId.empty()) {
        return;
    }
    const std::uint64_t xp = eventSeasonsXp > 0U ? eventSeasonsXp : 150ULL;
    (void)award_xp(characterId, xp, "quest_complete");
    CharacterSeasonState& state = load_or_init(characterId);
    advance_tasks(characterId, state, SeasonTaskKind::questComplete, 1);
}

void SeasonManager::record_breach_closed(const std::string& characterId, bool major) {
    if (!m_world.solo_tuning().seasonsEnabled || characterId.empty()) {
        return;
    }
    (void)award_xp(characterId, major ? 750ULL : 400ULL, major ? "breach_major" : "breach_minor");
    CharacterSeasonState& state = load_or_init(characterId);
    advance_tasks(characterId, state, SeasonTaskKind::breachClose, 1);
}

void SeasonManager::record_invasion_cleared(const std::string& characterId, std::uint32_t tier) {
    if (!m_world.solo_tuning().seasonsEnabled || characterId.empty() || tier == 0U) {
        return;
    }
    (void)award_xp(characterId, 300ULL * tier, "invasion_clear");
    CharacterSeasonState& state = load_or_init(characterId);
    advance_tasks(characterId, state, SeasonTaskKind::invasionWin, 1);
}

void SeasonManager::record_gather(const std::string& characterId, std::uint32_t count) {
    if (!m_world.solo_tuning().seasonsEnabled || characterId.empty() || count == 0U) {
        return;
    }
    (void)award_xp(characterId, 10ULL * count, "gather");
    CharacterSeasonState& state = load_or_init(characterId);
    advance_tasks(characterId, state, SeasonTaskKind::gather, count);
}

void SeasonManager::record_craft(const std::string& characterId, std::uint32_t count) {
    if (!m_world.solo_tuning().seasonsEnabled || characterId.empty() || count == 0U) {
        return;
    }
    (void)award_xp(characterId, 10ULL * count, "craft");
    CharacterSeasonState& state = load_or_init(characterId);
    advance_tasks(characterId, state, SeasonTaskKind::craft, count);
}

std::string SeasonManager::grant_season_loot(Entity& character, std::uint32_t seed) {
    const gamedata::LootTables* lootTables = m_world.options().lootTables;
    if (lootTables == nullptr || !lootTables->loaded() || !m_world.rewards().has_data()) {
        return {};
    }
    const char* tableName = kSeasonLootTables[seed % kSeasonLootTables.size()];
    const auto root = lootTables->table_index(tableName);
    if (!root) {
        return {};
    }
    LootContext context;
    context.characterLevel = std::max<std::uint32_t>(1, character.progression.level);
    context.creatureLevel = context.characterLevel;
    context.globalRollMod = m_world.rewards().global_roll_mod(character);
    const std::vector<GrantItem> items =
        m_world.rewards().grant_items(m_world.rewards().roll_root(*root, context), context.characterLevel);
    if (items.empty()) {
        return {};
    }
    std::vector<GrantItem> lost;
    if (m_world.inventory().grant(character.characterId, items, 0, &lost, false).ok()) {
        m_world.quests().items_touched(character);
        return items.front().itemId;
    }
    return {};
}

SeasonClaimResult SeasonManager::claim_level(const std::string& characterId, std::uint32_t level,
                                             std::string_view track) {
    SeasonClaimResult out;
    out.level = level;
    out.track = std::string(track);
    if (characterId.empty() || level < 1U || level > kMaxSeasonLevel) {
        out.error = "invalid_level";
        return out;
    }
    const bool premium = (track == "premium");
    if (track != "free" && !premium) {
        out.error = "invalid_track";
        return out;
    }
    if (premium && !m_world.solo_tuning().seasonsUnlockPremiumOffline) {
        out.error = "premium_disabled";
        return out;
    }
    CharacterSeasonState& state = load_or_init(characterId);
    const std::uint32_t currentLevel = level_for_xp(state.xp);
    if (level > currentLevel) {
        out.error = "level_not_unlocked";
        return out;
    }
    auto& claimed = premium ? state.claimedPremium : state.claimedFree;
    if (contains_level(claimed, level)) {
        out.error = "already_claimed";
        return out;
    }
    Entity* character = m_world.find_character(characterId);
    if (character == nullptr) {
        out.error = "character_offline";
        return out;
    }

    const std::uint64_t coinCents = (premium ? 3500ULL : 2000ULL) + static_cast<std::uint64_t>(level) * 150ULL
                                    + ((level % 10U == 0U) ? 5000ULL : 0ULL);
    const std::uint64_t azoth = (premium ? 25ULL : 15ULL) + static_cast<std::uint64_t>(level % 5U) * 5ULL;
    const std::uint64_t standing = (level % 10U == 0U) ? 500ULL : 0ULL;

    const std::uint64_t curCoin = character->wallet.coin;
    const std::uint64_t cappedCoin =
        curCoin >= kWalletLimit ? kWalletLimit : curCoin + std::min<std::uint64_t>(coinCents, kWalletLimit - curCoin);
    (void)m_world.inventory().set_coin(characterId, cappedCoin);
    const std::uint64_t curAzoth = m_world.travel_network().azoth(characterId);
    const std::uint64_t azothCap = m_world.travel_network().azoth_cap();
    if (curAzoth < azothCap) {
        (void)m_world.travel_network().set_azoth(characterId, std::min<std::uint64_t>(azothCap, curAzoth + azoth));
    }
    if (standing > 0U) {
        (void)m_world.skills().give_standing(characterId, 6U, standing);
    }
    if (level % 5U == 0U || premium) {
        const std::string item = grant_season_loot(*character, level + (premium ? 100U : 0U));
        if (!item.empty()) {
            out.items.push_back(item);
        }
    }

    claimed.push_back(level);
    std::sort(claimed.begin(), claimed.end());
    save(characterId, state);

    out.ok = true;
    out.coinCents = coinCents;
    out.azoth = azoth;
    out.standing = standing;
    return out;
}

nlohmann::json SeasonManager::claim_all_available(const std::string& characterId) {
    nlohmann::json claimedArr = nlohmann::json::array();
    if (characterId.empty()) {
        return {{"claimedCount", 0}, {"claims", claimedArr}};
    }
    CharacterSeasonState& state = load_or_init(characterId);
    const std::uint32_t maxLv = level_for_xp(state.xp);
    const bool allowPremium = m_world.solo_tuning().seasonsUnlockPremiumOffline;
    for (std::uint32_t lv = 1; lv <= maxLv; ++lv) {
        if (!contains_level(state.claimedFree, lv)) {
            const SeasonClaimResult r = claim_level(characterId, lv, "free");
            if (r.ok) {
                claimedArr.push_back({{"level", r.level}, {"track", "free"}, {"coinCents", r.coinCents},
                                      {"azoth", r.azoth}, {"standing", r.standing}, {"items", r.items}});
            }
        }
        if (allowPremium && !contains_level(state.claimedPremium, lv)) {
            const SeasonClaimResult r = claim_level(characterId, lv, "premium");
            if (r.ok) {
                claimedArr.push_back({{"level", r.level}, {"track", "premium"}, {"coinCents", r.coinCents},
                                      {"azoth", r.azoth}, {"standing", r.standing}, {"items", r.items}});
            }
        }
    }
    return {{"claimedCount", claimedArr.size()}, {"claims", claimedArr}};
}

SeasonCardResult SeasonManager::stamp_square(const std::string& characterId, std::uint32_t squareIndex,
                                             bool useWildStamp) {
    SeasonCardResult out;
    if (characterId.empty() || squareIndex >= kActivityCardSize) {
        out.error = "invalid_square";
        return out;
    }
    CharacterSeasonState& state = load_or_init(characterId);
    ActivitySquare& sq = state.card.squares[squareIndex];
    if (sq.stamped) {
        out.error = "already_stamped";
        return out;
    }
    if (useWildStamp) {
        if (state.card.wildStamps == 0U) {
            out.error = "no_wild_stamps";
            return out;
        }
        --state.card.wildStamps;
        sq.wildStamped = true;
    } else if (sq.progress < sq.target) {
        out.error = "task_incomplete";
        return out;
    }
    sq.stamped = true;
    sq.progress = sq.target;
    check_line_wild_stamps(state.card);
    for (JourneyChapter& ch : state.chapters) {
        for (JourneyTask& t : ch.tasks) {
            if (t.kind == SeasonTaskKind::activityStamp && t.progress < t.target) {
                t.progress = std::min(t.target, t.progress + 1U);
            }
        }
    }
    save(characterId, state);

    out.ok = true;
    for (const ActivitySquare& s : state.card.squares) {
        if (s.stamped) {
            ++out.stampedCount;
        }
    }
    out.linesCompleted = completed_lines(state.card);
    out.wildStamps = state.card.wildStamps;
    out.cardIndex = state.card.cardIndex;
    return out;
}

SeasonCardResult SeasonManager::complete_card(const std::string& characterId) {
    SeasonCardResult out;
    if (characterId.empty()) {
        out.error = "invalid_character";
        return out;
    }
    CharacterSeasonState& state = load_or_init(characterId);
    std::uint32_t stamped = 0;
    for (const ActivitySquare& s : state.card.squares) {
        if (s.stamped) {
            ++stamped;
        }
    }
    if (stamped == 0U) {
        out.error = "card_empty";
        return out;
    }
    const std::uint32_t lines = completed_lines(state.card);
    // Verified from client build 22469132 javelindata_seasonsrewardscarddata_s10.datasheet: 50/stamp, 250/line, 150/card.
    const std::uint64_t baseXp = gamedata::kSeason10StampXp * stamped
                                 + gamedata::kSeason10LineBonusXp * lines
                                 + (stamped >= 4U ? gamedata::kSeason10CardBonusXp : 0ULL);
    const SeasonXpAwardResult xpRes = award_xp(characterId, baseXp, "activity_card_complete");

    ++state.card.cardsCompleted;
    state.card.rerollCount = 0;
    state.card.claimedTasksMask = {};
    const std::uint32_t nextIdx = state.card.cardIndex + 1U;
    init_card(state.card, nextIdx, state.card.cardsCompleted);
    advance_tasks(characterId, state, SeasonTaskKind::activityCardComplete, 1);

    out.ok = true;
    out.stampedCount = stamped;
    out.linesCompleted = lines;
    out.wildStamps = state.card.wildStamps;
    out.xpGranted = xpRes.grantedAmount;
    out.cardIndex = state.card.cardIndex;
    return out;
}

SeasonCardResult SeasonManager::reroll_card(const std::string& characterId) {
    SeasonCardResult out;
    if (characterId.empty()) {
        out.error = "invalid_character";
        return out;
    }
    CharacterSeasonState& state = load_or_init(characterId);
    const std::uint32_t salt = state.card.cardIndex + state.card.cardsCompleted + 7U;
    for (std::uint32_t i = 0; i < kActivityCardSize; ++i) {
        if (!state.card.squares[i].stamped) {
            const std::size_t idx = (static_cast<std::size_t>(i) * 3U + salt) % kCardPool.size();
            const CardTaskTemplate& tpl = kCardPool[idx];
            state.card.squares[i] = ActivitySquare{tpl.kind, tpl.label, tpl.target, 0, false, false};
        }
    }
    if (state.card.rerollCount < 255U) {
        ++state.card.rerollCount;
    }
    save(characterId, state);

    out.ok = true;
    for (const ActivitySquare& s : state.card.squares) {
        if (s.stamped) {
            ++out.stampedCount;
        }
    }
    out.linesCompleted = completed_lines(state.card);
    out.wildStamps = state.card.wildStamps;
    out.cardIndex = state.card.cardIndex;
    return out;
}

SeasonChapterResult SeasonManager::claim_chapter(const std::string& characterId, std::uint32_t chapter) {
    SeasonChapterResult out;
    out.chapter = chapter;
    if (characterId.empty() || chapter < 1U || chapter > kJourneyChapterCount) {
        out.error = "invalid_chapter";
        return out;
    }
    CharacterSeasonState& state = load_or_init(characterId);
    JourneyChapter& ch = state.chapters[chapter - 1U];
    if (ch.claimed) {
        out.error = "already_claimed";
        return out;
    }
    std::uint32_t done = 0;
    for (const JourneyTask& t : ch.tasks) {
        if (t.progress >= t.target) {
            ++done;
        }
    }
    if (done < chapter_required_tasks(chapter)) {
        out.error = "chapter_incomplete";
        return out;
    }
    Entity* character = m_world.find_character(characterId);
    if (character == nullptr) {
        out.error = "character_offline";
        return out;
    }

    const std::uint64_t coinCents = 5000ULL * chapter;
    const std::uint64_t azoth = 50ULL * chapter;
    const std::uint64_t curCoin = character->wallet.coin;
    const std::uint64_t cappedCoin =
        curCoin >= kWalletLimit ? kWalletLimit : curCoin + std::min<std::uint64_t>(coinCents, kWalletLimit - curCoin);
    (void)m_world.inventory().set_coin(characterId, cappedCoin);
    const std::uint64_t curAzoth = m_world.travel_network().azoth(characterId);
    const std::uint64_t azothCap = m_world.travel_network().azoth_cap();
    if (curAzoth < azothCap) {
        (void)m_world.travel_network().set_azoth(characterId, std::min<std::uint64_t>(azothCap, curAzoth + azoth));
    }
    const std::string item = grant_season_loot(*character, 500U + chapter);
    if (!item.empty()) {
        out.items.push_back(item);
    }

    ch.claimed = true;
    save(characterId, state);
    const SeasonXpAwardResult xpRes = award_xp(characterId, 2500ULL * chapter, "journey_chapter");

    out.ok = true;
    out.xpGranted = xpRes.grantedAmount;
    out.coinCents = coinCents;
    out.azoth = azoth;
    return out;
}

nlohmann::json SeasonManager::snapshot_json(const std::string& characterId) {
    const SoloTuning& tuning = m_world.solo_tuning();
    nlohmann::json j = {
        {"seasonId", kActiveSeasonId},
        {"seasonName", kActiveSeasonName},
        {"enabled", tuning.seasonsEnabled},
        {"xpMultiplier", tuning.seasonXpMultiplier},
        {"unlockPremiumOffline", tuning.seasonsUnlockPremiumOffline},
        {"maxLevel", kMaxSeasonLevel},
        {"xpPerLevel", kSeasonXpPerLevel},
    };
    if (characterId.empty()) {
        return j;
    }
    CharacterSeasonState& state = load_or_init(characterId);
    const std::uint32_t lvl = level_for_xp(state.xp);
    std::uint32_t trophyCount = 0;
    float trophyBonus = 0.0F;
    if (const Entity* character = m_world.find_character(characterId)) {
        trophyCount = season_xp_trophy_count(*character);
        trophyBonus = season_xp_trophy_bonus(*character);
    }

    std::uint32_t stamped = 0;
    nlohmann::json squares = nlohmann::json::array();
    for (std::uint32_t i = 0; i < kActivityCardSize; ++i) {
        const ActivitySquare& sq = state.card.squares[i];
        if (sq.stamped) {
            ++stamped;
        }
        squares.push_back({
            {"index", i},
            {"kind", task_kind_name(sq.kind)},
            {"label", sq.label},
            {"progress", sq.progress},
            {"target", sq.target},
            {"stamped", sq.stamped},
            {"wildStamped", sq.wildStamped},
        });
    }

    nlohmann::json chapters = nlohmann::json::array();
    for (const JourneyChapter& ch : state.chapters) {
        std::uint32_t done = 0;
        nlohmann::json tasks = nlohmann::json::array();
        for (const JourneyTask& t : ch.tasks) {
            const bool complete = t.progress >= t.target;
            if (complete) {
                ++done;
            }
            tasks.push_back({
                {"id", t.id},
                {"kind", task_kind_name(t.kind)},
                {"label", t.label},
                {"progress", t.progress},
                {"target", t.target},
                {"completed", complete},
            });
        }
        chapters.push_back({
            {"chapter", ch.chapter},
            {"title", ch.title},
            {"completedTasks", done},
            {"requiredTasks", chapter_required_tasks(ch.chapter)},
            {"readyToClaim", done >= chapter_required_tasks(ch.chapter) && !ch.claimed},
            {"claimed", ch.claimed},
            {"tasks", tasks},
        });
    }

    j["characterId"] = characterId;
    j["level"] = lvl;
    j["xp"] = state.xp;
    j["xpIntoLevel"] = (lvl >= kMaxSeasonLevel) ? 0ULL : (state.xp % kSeasonXpPerLevel);
    j["xpToNextLevel"] = (lvl >= kMaxSeasonLevel) ? 0ULL : (kSeasonXpPerLevel - (state.xp % kSeasonXpPerLevel));
    j["trophyCount"] = trophyCount;
    j["trophyXpBonus"] = trophyBonus;
    j["claimedFree"] = state.claimedFree;
    j["claimedPremium"] = state.claimedPremium;
    j["card"] = {
        {"cardIndex", state.card.cardIndex},
        {"cardsCompleted", state.card.cardsCompleted},
        {"stampedCount", stamped},
        {"linesCompleted", completed_lines(state.card)},
        {"wildStamps", state.card.wildStamps},
        {"maxWildStamps", kMaxWildStamps},
        {"squares", squares},
    };
    j["chapters"] = chapters;
    return j;
}

void SeasonManager::entered(Entity& character) {
    if (character.kind != EntityKind::player || character.characterId.empty()) {
        return;
    }
    sync_entity_snapshot(character);
}

void SeasonManager::sync_entity_snapshot(Entity& character) {
    if (character.kind != EntityKind::player || character.characterId.empty()) {
        return;
    }
    const CharacterSeasonState& state = load_or_init(character.characterId);
    Entity::SeasonReplicationSnapshot snap;
    snap.initialized = true;
    snap.seasonIdCrc = gamedata::kSeason10IdCrc;
    snap.seasonXp = state.xp;
    snap.seasonLevel = level_for_xp(state.xp);
    snap.cardTemplate = static_cast<std::uint8_t>(((state.card.cardIndex > 0 ? state.card.cardIndex - 1U : 0U) % 10U) + 1U);
    std::uint16_t stampedMask = 0;
    std::uint16_t wildMask = 0;
    for (std::uint32_t i = 0; i < kActivityCardSize; ++i) {
        if (state.card.squares[i].stamped) {
            stampedMask |= static_cast<std::uint16_t>(1U << i);
        }
        if (state.card.squares[i].wildStamped) {
            wildMask |= static_cast<std::uint16_t>(1U << i);
        }
    }
    snap.stampedMask = stampedMask;
    snap.wildStampedMask = wildMask;
    snap.claimedTasksMask = state.card.claimedTasksMask;
    snap.rewardClaimed = !state.claimedFree.empty() || !state.claimedPremium.empty() || !state.claimedRewardIndices.empty();
    snap.rerollCount = state.card.rerollCount;
    const auto taskList = gamedata::season10_activity_list_for_card(state.card.cardIndex);
    snap.activitiesTasks.assign(taskList.begin(), taskList.end());
    snap.cardCount = static_cast<std::uint16_t>(std::min<std::uint32_t>(state.card.cardsCompleted, 65535U));
    snap.wildStampCount = static_cast<std::uint16_t>(std::min<std::uint32_t>(state.card.wildStamps, 65535U));
    snap.wildStampAwardBound = 0;
    snap.wildStampAwardsThisSession = 0;
    snap.wildStampAwardRemaining = 0;
    snap.firstCharacterConnectTime = 0;

    auto set_redeem_bit = [&](std::uint16_t rewardIndex) {
        const std::size_t word = rewardIndex / 64U;
        const std::size_t bit = rewardIndex % 64U;
        if (word < snap.redeemBitmask.size()) {
            snap.redeemBitmask[word] |= (std::uint64_t{1} << bit);
        }
    };
    for (std::uint32_t lv : state.claimedFree) {
        if (const auto* r = gamedata::find_season10_pass_reward(lv, false)) {
            set_redeem_bit(r->rewardIndex);
        }
    }
    for (std::uint32_t lv : state.claimedPremium) {
        if (const auto* r = gamedata::find_season10_pass_reward(lv, true)) {
            set_redeem_bit(r->rewardIndex);
        }
    }
    for (const JourneyChapter& ch : state.chapters) {
        if (ch.claimed) {
            if (const auto* r = gamedata::find_season10_chapter_reward(ch.chapter)) {
                set_redeem_bit(r->rewardIndex);
            }
        }
    }
    for (std::uint16_t idx : state.claimedRewardIndices) {
        set_redeem_bit(idx);
    }

    std::array<std::uint32_t, 11> progressByKind{};
    for (const JourneyChapter& ch : state.chapters) {
        for (const JourneyTask& t : ch.tasks) {
            const auto k = static_cast<std::size_t>(t.kind);
            if (k < progressByKind.size()) {
                progressByKind[k] = std::max(progressByKind[k], t.progress);
            }
        }
    }
    progressByKind[static_cast<std::size_t>(SeasonTaskKind::activityCardComplete)] =
        std::max(progressByKind[static_cast<std::size_t>(SeasonTaskKind::activityCardComplete)], state.card.cardsCompleted);
    progressByKind[static_cast<std::size_t>(SeasonTaskKind::seasonLevel)] = snap.seasonLevel;

    auto map_stat_value = [&](const char* statId) -> std::uint32_t {
        if (statId == nullptr || statId[0] == '\0') return 0;
        const std::string_view sv(statId);
        if (sv.find("CompleteActivityCard") != std::string_view::npos) {
            return progressByKind[static_cast<std::size_t>(SeasonTaskKind::activityCardComplete)];
        }
        if (sv.find("Breach") != std::string_view::npos) {
            return progressByKind[static_cast<std::size_t>(SeasonTaskKind::breachClose)];
        }
        if (sv.find("KillNamed") != std::string_view::npos) {
            return progressByKind[static_cast<std::size_t>(SeasonTaskKind::eliteKill)];
        }
        if (sv.find("Kill") != std::string_view::npos) {
            return progressByKind[static_cast<std::size_t>(SeasonTaskKind::creatureKill)];
        }
        if (sv.find("Gather") != std::string_view::npos || sv.find("Skin") != std::string_view::npos
            || sv.find("Mine") != std::string_view::npos || sv.find("Harvest") != std::string_view::npos
            || sv.find("Log") != std::string_view::npos) {
            return progressByKind[static_cast<std::size_t>(SeasonTaskKind::gather)];
        }
        if (sv.find("Craft") != std::string_view::npos || sv.find("Refine") != std::string_view::npos
            || sv.find("Salvage") != std::string_view::npos) {
            return progressByKind[static_cast<std::size_t>(SeasonTaskKind::craft)];
        }
        if (sv.find("Quest") != std::string_view::npos || sv.find("Mission") != std::string_view::npos) {
            return progressByKind[static_cast<std::size_t>(SeasonTaskKind::questComplete)];
        }
        if (sv.find("Invasion") != std::string_view::npos) {
            return progressByKind[static_cast<std::size_t>(SeasonTaskKind::invasionWin)];
        }
        return 0;
    };

    std::unordered_map<std::uint16_t, std::uint32_t> journeyMap;
    for (const auto& jt : gamedata::season10_journey_tasks()) {
        const std::uint32_t v = map_stat_value(jt.statId);
        auto it = journeyMap.find(jt.statIndex);
        if (it == journeyMap.end()) {
            journeyMap.emplace(jt.statIndex, v);
        } else {
            it->second = std::max(it->second, v);
        }
    }
    snap.journeyStats.reserve(journeyMap.size());
    for (const auto& [sidx, val] : journeyMap) {
        snap.journeyStats.push_back({sidx, val});
    }
    std::sort(snap.journeyStats.begin(), snap.journeyStats.end(),
              [](const auto& a, const auto& b) { return a.statIndex < b.statIndex; });

    std::unordered_map<std::uint16_t, std::uint32_t> actMap;
    for (std::uint32_t tcrc : snap.activitiesTasks) {
        if (const auto* at = gamedata::find_season10_activity_task_by_crc(tcrc)) {
            const std::uint32_t v = map_stat_value(at->statId);
            auto it = actMap.find(at->statIndex);
            if (it == actMap.end()) {
                actMap.emplace(at->statIndex, v);
            } else {
                it->second = std::max(it->second, v);
            }
        }
    }
    snap.activityStats.reserve(actMap.size());
    for (const auto& [sidx, val] : actMap) {
        snap.activityStats.push_back({sidx, val});
    }
    std::sort(snap.activityStats.begin(), snap.activityStats.end(),
              [](const auto& a, const auto& b) { return a.statIndex < b.statIndex; });

    const bool xpOrLevelChanged = !character.seasonSnapshot.initialized
                                  || character.seasonSnapshot.seasonXp != snap.seasonXp
                                  || character.seasonSnapshot.seasonLevel != snap.seasonLevel;
    const bool statsChanged = !character.seasonSnapshot.initialized
                              || character.seasonSnapshot.journeyStats != snap.journeyStats
                              || character.seasonSnapshot.activityStats != snap.activityStats;
    const bool rewardsChanged = character.seasonSnapshot != snap;

    character.seasonSnapshot = std::move(snap);
    if (rewardsChanged) {
        m_world.touch(character.id, ComponentKey::seasonsRewards);
    }
    if (statsChanged) {
        m_world.touch(character.id, ComponentKey::seasons);
    }
    if (xpOrLevelChanged) {
        m_world.touch(character.id, ComponentKey::categorical);
    }
}

bool SeasonManager::redeem_reward_by_crc(const std::string& characterId, std::uint32_t seasonCrc, std::uint32_t rewardCrc) {
    if (characterId.empty() || seasonCrc != gamedata::kSeason10IdCrc) {
        return false;
    }
    const auto* entry = gamedata::find_season10_reward_by_crc(rewardCrc);
    if (entry == nullptr) {
        return false;
    }
    switch (entry->kind) {
    case gamedata::Season10RewardKind::freePass: {
        if (entry->levelOrChapter == 0U) {
            CharacterSeasonState& state = load_or_init(characterId);
            if (std::find(state.claimedRewardIndices.begin(), state.claimedRewardIndices.end(), entry->rewardIndex)
                != state.claimedRewardIndices.end()) {
                return false;
            }
            state.claimedRewardIndices.push_back(entry->rewardIndex);
            save(characterId, state);
            if (entry->seasonsXp > 0U) {
                (void)award_xp(characterId, entry->seasonsXp, "season_pass_level0");
            }
            return true;
        }
        return claim_level(characterId, entry->levelOrChapter, "free").ok;
    }
    case gamedata::Season10RewardKind::premiumPass:
        return claim_level(characterId, entry->levelOrChapter, "premium").ok;
    case gamedata::Season10RewardKind::chapterComplete:
        return claim_chapter(characterId, entry->levelOrChapter).ok;
    case gamedata::Season10RewardKind::journeyTask: {
        CharacterSeasonState& state = load_or_init(characterId);
        if (std::find(state.claimedRewardIndices.begin(), state.claimedRewardIndices.end(), entry->rewardIndex)
            != state.claimedRewardIndices.end()) {
            return false;
        }
        state.claimedRewardIndices.push_back(entry->rewardIndex);
        save(characterId, state);
        if (entry->seasonsXp > 0U) {
            (void)award_xp(characterId, entry->seasonsXp, "journey_task_reward");
        }
        return true;
    }
    }
    return false;
}

SeasonCardResult SeasonManager::stamp_square_rpc(const std::string& characterId, std::uint32_t taskCrc,
                                                 std::uint8_t taskIndex, std::uint8_t row, std::uint8_t col,
                                                 bool useWildStamp) {
    (void)taskCrc;
    SeasonCardResult out;
    if (characterId.empty() || row >= 4U || col >= 4U) {
        out.error = "invalid_square";
        return out;
    }
    const std::uint32_t squareIndex = static_cast<std::uint32_t>(row) * 4U + static_cast<std::uint32_t>(col);
    CharacterSeasonState& state = load_or_init(characterId);
    ActivitySquare& sq = state.card.squares[squareIndex];
    if (sq.stamped) {
        out.error = "already_stamped";
        return out;
    }
    if (useWildStamp) {
        return stamp_square(characterId, squareIndex, true);
    }
    if (taskIndex < 32U) {
        const std::size_t word = taskIndex / 16U;
        const std::size_t bit = taskIndex % 16U;
        state.card.claimedTasksMask[word] |= static_cast<std::uint16_t>(1U << bit);
    }
    sq.progress = sq.target;
    return stamp_square(characterId, squareIndex, false);
}

} // namespace soulwarden::backend::world

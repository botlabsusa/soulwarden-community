#include "world/music.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>

#include "state/store.h"
#include "world/entity.h"
#include "world/leaderboards.h"
#include "world/quests.h"
#include "world/seasons.h"
#include "world/skills.h"
#include "world/solo_tuning.h"
#include "world/statuses.h"
#include "world/world.h"

namespace soulwarden::backend::world {

namespace {

std::string lower_ascii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        out.push_back(static_cast<char>(std::tolower(c)));
    }
    return out;
}

std::uint64_t now_epoch() {
    using namespace std::chrono;
    return static_cast<std::uint64_t>(duration_cast<seconds>(system_clock::now().time_since_epoch()).count());
}

std::string metadata_key(const std::string& characterId) {
    return "music.char." + characterId;
}

bool is_valid_instrument(std::string_view inst) {
    const std::string k = lower_ascii(inst);
    return k == "flute" || k == "guitar" || k == "mandolin" || k == "upright_bass" || k == "drums";
}

const char* rating_suffix(std::uint32_t ratingStars) {
    switch (ratingStars) {
    case 1:
        return "T1_Bad";
    case 2:
        return "T2_Okay";
    case 3:
        return "T3_Great";
    default:
        return "T4_Amazing";
    }
}

} // namespace

const std::vector<MusicSongDef>& MusicManager::song_catalog() {
    static const std::vector<MusicSongDef> kSongs = {
        {"windwards_calling", "Windward's Calling", 0, {"flute", "guitar", "mandolin", "upright_bass", "drums"}},
        {"yonder_breeze", "Yonder Breeze", 0, {"flute", "guitar", "mandolin"}},
        {"blacksmiths_temper", "Blacksmith's Temper", 0, {"guitar", "upright_bass", "drums"}},
        {"salty_sea_shanty", "Salty Sea Shanty", 0, {"flute", "guitar", "mandolin", "upright_bass", "drums"}},
        {"ebonscale_lullaby", "Ebonscale Lullaby", 0, {"flute", "mandolin"}},
        {"brimstone_caravan", "Brimstone Caravan", 0, {"guitar", "mandolin", "upright_bass", "drums"}},
        {"winds_of_aeternum", "Winds of Aeternum", 0, {"flute", "guitar", "mandolin", "upright_bass", "drums"}},
        {"shattered_mountain_march", "Shattered Mountain March", 0, {"guitar", "upright_bass", "drums"}},
    };
    return kSongs;
}

const std::vector<MusicBuffDef>& MusicManager::buff_catalog() {
    static const std::vector<MusicBuffDef> kBuffs = {
        {"gathering_speed", "Decidedly Dexterous", "MusicBuff_GatheringSpeed", "Gathering Speed (+75% efficiency)", {1800, 2400, 3600, 5400}},
        {"territory_standing", "Territorial Triumph", "MusicBuff_TerritoryStanding", "Territory Standing (+10% to +30%)", {1800, 2400, 3600, 5400}},
        {"group_xp", "All Together Now", "MusicBuff_GroupXPSharing", "Group & Solo XP (+4% to +15%)", {1800, 2400, 3600, 5400}},
        {"encumbrance", "Song in Your Step", "MusicBuff_PlayerEncumbrance", "Encumbrance (+200 to +1000)", {1800, 3600, 5400, 7200}},
        {"gathering_yield", "Fortune's Favor", "MusicBuff_GatheringYield", "Gathering Yield (+3% to +10%)", {1800, 2400, 3600, 5400}},
        {"gathering_luck", "Luck's Labor", "MusicBuff_GatheringLuck", "Gathering Luck (+200 to +500)", {1800, 2400, 3600, 5400}},
        {"gathering_xp", "Never Stop Learning", "MusicBuff_GatheringXP", "Gathering XP (+4% to +10%)", {1800, 2400, 3600, 5400}},
    };
    return kBuffs;
}

std::string MusicManager::status_id_for(std::string_view buffKey, std::uint32_t ratingStars) {
    const std::string k = lower_ascii(buffKey);
    const std::uint32_t clamped = std::clamp<std::uint32_t>(ratingStars, 1, 4);
    for (const auto& def : buff_catalog()) {
        if (def.key == k) {
            return def.statusPrefix + "_" + rating_suffix(clamped);
        }
    }
    return {};
}

MusicManager::CharMusicState& MusicManager::load_state(const std::string& characterId) {
    if (auto it = m_cache.find(characterId); it != m_cache.end()) {
        return it->second;
    }
    CharMusicState st;
    // Everyone gets the full starter song library unlocked offline by default.
    for (const auto& s : song_catalog()) {
        st.unlockedSongs.push_back(s.id);
    }
    if (const auto raw = m_world.store().get_metadata(metadata_key(characterId)); raw && !raw->empty()) {
        try {
            const nlohmann::json j = nlohmann::json::parse(*raw);
            if (j.is_object()) {
                st.totalPerformances = j.value("totalPerformances", std::uint64_t{0});
                st.bestRating = j.value("bestRating", 0U);
                st.tipsReceived = j.value("tipsReceived", std::uint64_t{0});
                if (j.contains("unlockedSongs") && j["unlockedSongs"].is_array()) {
                    for (const auto& item : j["unlockedSongs"]) {
                        if (item.is_string()) {
                            const std::string id = item.get<std::string>();
                            if (std::find(st.unlockedSongs.begin(), st.unlockedSongs.end(), id) == st.unlockedSongs.end()) {
                                st.unlockedSongs.push_back(id);
                            }
                        }
                    }
                }
                if (j.contains("activeBuff") && j["activeBuff"].is_object()) {
                    const auto& ab = j["activeBuff"];
                    ActiveMusicBuff b;
                    b.buffKey = ab.value("buffKey", std::string{});
                    b.displayName = ab.value("displayName", std::string{});
                    b.statusId = ab.value("statusId", std::string{});
                    b.ratingStars = ab.value("ratingStars", 4U);
                    b.startedAtEpoch = ab.value("startedAtEpoch", std::uint64_t{0});
                    b.expiresAtEpoch = ab.value("expiresAtEpoch", std::uint64_t{0});
                    if (!b.buffKey.empty() && b.expiresAtEpoch > now_epoch()) {
                        st.activeBuff = std::move(b);
                    }
                }
            }
        } catch (...) {
            // Fall back to clean defaults.
        }
    }
    auto [it, _] = m_cache.emplace(characterId, std::move(st));
    return it->second;
}

void MusicManager::save_state(const std::string& characterId, const CharMusicState& state) {
    nlohmann::json payload = {
        {"unlockedSongs", state.unlockedSongs},
        {"totalPerformances", state.totalPerformances},
        {"bestRating", state.bestRating},
        {"tipsReceived", state.tipsReceived},
    };
    if (state.activeBuff.has_value()) {
        const auto& b = *state.activeBuff;
        payload["activeBuff"] = {
            {"buffKey", b.buffKey},
            {"displayName", b.displayName},
            {"statusId", b.statusId},
            {"ratingStars", b.ratingStars},
            {"startedAtEpoch", b.startedAtEpoch},
            {"expiresAtEpoch", b.expiresAtEpoch},
        };
    }
    (void)m_world.store().set_metadata(metadata_key(characterId), payload.dump());
}

MusicActionResult MusicManager::perform(const std::string& characterId,
                                        std::string_view songId,
                                        std::string_view instrument,
                                        std::string_view difficulty,
                                        std::string_view buffKey,
                                        std::uint32_t ratingStars) {
    MusicActionResult res;
    if (!m_world.solo_tuning().musicEnabled) {
        res.error = "music_disabled";
        return res;
    }
    if (characterId.empty()) {
        res.error = "character_required";
        return res;
    }

    const std::string songKey = songId.empty() ? std::string{"windwards_calling"} : lower_ascii(songId);
    const MusicSongDef* songDef = nullptr;
    for (const auto& s : song_catalog()) {
        if (s.id == songKey) {
            songDef = &s;
            break;
        }
    }
    if (songDef == nullptr) {
        res.error = "unknown_song";
        return res;
    }

    const std::string instKey = instrument.empty() ? std::string{"flute"} : lower_ascii(instrument);
    if (!is_valid_instrument(instKey)) {
        res.error = "unknown_instrument";
        return res;
    }

    const std::string diffKey = difficulty.empty() ? std::string{"skilled"} : lower_ascii(difficulty);
    std::uint64_t baseXp = 80;
    std::uint64_t seasonXp = 45;
    if (diffKey == "novice") {
        baseXp = 45;
        seasonXp = 25;
    } else if (diffKey == "skilled") {
        baseXp = 80;
        seasonXp = 45;
    } else if (diffKey == "expert") {
        baseXp = 140;
        seasonXp = 75;
    } else {
        res.error = "unknown_difficulty";
        return res;
    }

    const std::string bKey = buffKey.empty() ? std::string{"territory_standing"} : lower_ascii(buffKey);
    const MusicBuffDef* buffDef = nullptr;
    for (const auto& b : buff_catalog()) {
        if (b.key == bKey) {
            buffDef = &b;
            break;
        }
    }
    if (buffDef == nullptr) {
        res.error = "unknown_buff";
        return res;
    }

    const std::uint32_t clampedRating = std::clamp<std::uint32_t>(ratingStars == 0 ? 4 : ratingStars, 1, 4);
    const double ratingFactor = (clampedRating == 1) ? 0.65 : (clampedRating == 2) ? 0.85 : (clampedRating == 3) ? 1.15 : 1.40;
    const float mult = std::max(0.25F, m_world.solo_tuning().musicXpMultiplier);
    const std::uint64_t xpAwarded = std::max<std::uint64_t>(
        1, static_cast<std::uint64_t>(std::llround(static_cast<double>(baseXp) * ratingFactor * static_cast<double>(mult))));

    const SkillResult skillRes = m_world.skills().add_experience(characterId, "Musician", xpAwarded);
    const std::string statusId = status_id_for(bKey, clampedRating);
    const std::uint32_t durationSec = buffDef->durationSeconds[clampedRating - 1];

    bool appliedLive = false;
    if (Entity* entity = m_world.find_character(characterId)) {
        (void)m_world.statuses().remove_rows(*entity, {}, {"MusicBuff"}, StatusEnd::replaced);
        StatusApply how;
        how.seconds = static_cast<float>(durationSec);
        const StatusVerdict verdict = m_world.statuses().apply(*entity, statusId, how);
        appliedLive = (verdict == StatusVerdict::applied || verdict == StatusVerdict::renewed);
        m_world.quests().song_performed(*entity, songDef->id);
    }

    const std::uint64_t now = now_epoch();
    CharMusicState& state = load_state(characterId);
    state.totalPerformances += 1;
    if (clampedRating > state.bestRating) {
        state.bestRating = clampedRating;
    }
    ActiveMusicBuff active;
    active.buffKey = buffDef->key;
    active.displayName = buffDef->displayName;
    active.statusId = statusId;
    active.ratingStars = clampedRating;
    active.startedAtEpoch = now;
    active.expiresAtEpoch = now + durationSec;
    state.activeBuff = active;
    save_state(characterId, state);

    m_world.leaderboards().record_music_performance(characterId);
    const auto sxp = m_world.seasons().award_xp(characterId, seasonXp, "music_performance");

    res.ok = true;
    res.songId = songDef->id;
    res.instrument = instKey;
    res.difficulty = diffKey;
    res.ratingStars = clampedRating;
    res.buffKey = buffDef->key;
    res.statusId = statusId;
    res.statusAppliedLive = appliedLive;
    res.musicianXpAwarded = xpAwarded;
    res.musicianRank = skillRes.ok() ? skillRes.rank : 0U;
    res.seasonXpAwarded = sxp.grantedAmount;
    res.totalPerformances = state.totalPerformances;
    return res;
}

MusicActionResult MusicManager::unlock_song(const std::string& characterId, std::string_view songId) {
    MusicActionResult res;
    if (characterId.empty() || songId.empty()) {
        res.error = "invalid_arguments";
        return res;
    }
    const std::string key = lower_ascii(songId);
    CharMusicState& state = load_state(characterId);
    if (std::find(state.unlockedSongs.begin(), state.unlockedSongs.end(), key) == state.unlockedSongs.end()) {
        state.unlockedSongs.push_back(key);
        save_state(characterId, state);
    }
    res.ok = true;
    res.songId = key;
    res.totalPerformances = state.totalPerformances;
    return res;
}

MusicActionResult MusicManager::perform_emote(const std::string& characterId, std::string_view emote) {
    MusicActionResult res;
    if (characterId.empty()) {
        res.error = "character_required";
        return res;
    }
    if (Entity* entity = m_world.find_character(characterId)) {
        m_world.quests().emote_performed(*entity, emote);
    }
    res.ok = true;
    return res;
}

MusicActionResult MusicManager::clear_buff(const std::string& characterId) {
    MusicActionResult res;
    if (characterId.empty()) {
        res.error = "character_required";
        return res;
    }
    CharMusicState& state = load_state(characterId);
    state.activeBuff.reset();
    save_state(characterId, state);
    if (Entity* entity = m_world.find_character(characterId)) {
        (void)m_world.statuses().remove_rows(*entity, {}, {"MusicBuff"}, StatusEnd::command);
    }
    res.ok = true;
    res.totalPerformances = state.totalPerformances;
    return res;
}

nlohmann::json MusicManager::snapshot_json(const std::string& characterId) {
    nlohmann::json songs = nlohmann::json::array();
    for (const auto& s : song_catalog()) {
        songs.push_back({
            {"id", s.id},
            {"title", s.title},
            {"minMusicianRank", s.minMusicianRank},
            {"instruments", s.instruments},
        });
    }
    nlohmann::json buffs = nlohmann::json::array();
    for (const auto& b : buff_catalog()) {
        buffs.push_back({
            {"key", b.key},
            {"displayName", b.displayName},
            {"statusPrefix", b.statusPrefix},
            {"summary", b.summary},
        });
    }

    nlohmann::json out = {
        {"enabled", m_world.solo_tuning().musicEnabled},
        {"musicXpMultiplier", m_world.solo_tuning().musicXpMultiplier},
        {"songs", std::move(songs)},
        {"buffs", std::move(buffs)},
    };
    if (!characterId.empty()) {
        CharMusicState& state = load_state(characterId);
        if (state.activeBuff && state.activeBuff->expiresAtEpoch <= now_epoch()) {
            state.activeBuff.reset();
            save_state(characterId, state);
        }
        nlohmann::json activeJson = nullptr;
        if (state.activeBuff) {
            const auto& b = *state.activeBuff;
            activeJson = {
                {"buffKey", b.buffKey},
                {"displayName", b.displayName},
                {"statusId", b.statusId},
                {"ratingStars", b.ratingStars},
                {"startedAtEpoch", b.startedAtEpoch},
                {"expiresAtEpoch", b.expiresAtEpoch},
            };
        }
        out["character"] = {
            {"characterId", characterId},
            {"totalPerformances", state.totalPerformances},
            {"bestRating", state.bestRating},
            {"tipsReceived", state.tipsReceived},
            {"unlockedSongs", state.unlockedSongs},
            {"activeBuff", std::move(activeJson)},
        };
    }
    return out;
}

} // namespace soulwarden::backend::world

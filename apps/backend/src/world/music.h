#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <nlohmann/json.hpp>

namespace soulwarden::backend::world {

class World;

struct MusicSongDef {
    std::string id;
    std::string title;
    std::uint32_t minMusicianRank{0};
    std::vector<std::string> instruments;
};

struct MusicBuffDef {
    std::string key;
    std::string displayName;
    std::string statusPrefix;
    std::string summary;
    std::uint32_t durationSeconds[4]{1800, 2400, 3600, 5400};
};

struct ActiveMusicBuff {
    std::string buffKey;
    std::string displayName;
    std::string statusId;
    std::uint32_t ratingStars{4};
    std::uint64_t startedAtEpoch{0};
    std::uint64_t expiresAtEpoch{0};
};

struct MusicActionResult {
    bool ok{false};
    std::string error;
    std::string songId;
    std::string instrument;
    std::string difficulty;
    std::uint32_t ratingStars{0};
    std::string buffKey;
    std::string statusId;
    bool statusAppliedLive{false};
    std::uint64_t musicianXpAwarded{0};
    std::uint32_t musicianRank{0};
    std::uint64_t seasonXpAwarded{0};
    std::uint64_t totalPerformances{0};
};

/**
 * Phase 21L: Offline Music Performances, Musician Trade Skill, and Client 22469132 MusicBuffs.
 *
 * Persists per-character song unlocks, performance history, and active buff metadata in
 * backend_metadata (schema 36). Applies the real client 22469132 MusicBuff_<Buff>_T<n>_<Rating>
 * status effect via Statuses::apply when the character is online and awards real Musician
 * trade-skill XP via Skills::add_experience("Musician", xp).
 */
class MusicManager {
public:
    explicit MusicManager(World& world) : m_world(world) {}

    [[nodiscard]] static const std::vector<MusicSongDef>& song_catalog();
    [[nodiscard]] static const std::vector<MusicBuffDef>& buff_catalog();
    [[nodiscard]] static std::string status_id_for(std::string_view buffKey, std::uint32_t ratingStars);

    MusicActionResult perform(const std::string& characterId,
                              std::string_view songId,
                              std::string_view instrument,
                              std::string_view difficulty,
                              std::string_view buffKey,
                              std::uint32_t ratingStars);

    MusicActionResult unlock_song(const std::string& characterId, std::string_view songId);
    MusicActionResult clear_buff(const std::string& characterId);
    MusicActionResult perform_emote(const std::string& characterId, std::string_view emote);

    [[nodiscard]] nlohmann::json snapshot_json(const std::string& characterId);

private:
    struct CharMusicState {
        std::vector<std::string> unlockedSongs;
        std::uint64_t totalPerformances{0};
        std::uint32_t bestRating{0};
        std::uint64_t tipsReceived{0};
        std::optional<ActiveMusicBuff> activeBuff;
    };

    CharMusicState& load_state(const std::string& characterId);
    void save_state(const std::string& characterId, const CharMusicState& state);

    World& m_world;
    std::unordered_map<std::string, CharMusicState> m_cache;
};

} // namespace soulwarden::backend::world

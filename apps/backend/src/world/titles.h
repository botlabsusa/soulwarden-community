#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Phase 20F-2: native titles (client build 22469132).
// Authoritative spec: native-specs/titles.md.

namespace soulwarden::backend::world {

/**
 * Live-test flippable: TitleDataManager is keyed by AZ::Crc32. True hashes the title id
 * lower-cased (matching gamedata::quest_crc); flip to false if the live client uses raw case.
 */
inline constexpr bool kTitleIdHashLowercase = true;

/** Phase 10A / 20F-2: the 14 Title achievements of the quest data (category Title). */
inline constexpr std::array<const char*, 14> kTitleAchievements{
    "TerritoryPermanentOwner02", "TerritoryPermanentOwner04", "TerritoryPermanentOwner05", "TerritoryPermanentOwner06",
    "TerritoryPermanentOwner08", "TerritoryPermanentOwner09", "TerritoryPermanentOwner10", "TerritoryPermanentOwner11",
    "TerritoryPermanentOwner12", "TerritoryPermanentOwner13", "TerritoryPermanentOwner14", "TerritoryPermanentOwner15",
    "TerritoryPermanentOwner16", "TerritoryPermanentOwner17"};

[[nodiscard]] std::uint32_t title_id_crc(std::string_view titleId);
[[nodiscard]] std::optional<std::string_view> title_id_from_crc(std::uint32_t crc);
[[nodiscard]] bool is_title_achievement(std::string_view id);
[[nodiscard]] std::vector<std::string> unlocked_title_ids(const std::vector<std::string>& achievements);

} // namespace soulwarden::backend::world

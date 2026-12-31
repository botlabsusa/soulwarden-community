#include "world/titles.h"

#include <algorithm>
#include <span>

#include "gamedata/quest_data.h"
#include "server/hub/wire.h"

namespace soulwarden::backend::world {

std::uint32_t title_id_crc(std::string_view titleId) {
    if (titleId.empty()) {
        return 0U;
    }
    if constexpr (kTitleIdHashLowercase) {
        return gamedata::quest_crc(titleId);
    } else {
        return server::hub::crc32(
            std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(titleId.data()), titleId.size()));
    }
}

std::optional<std::string_view> title_id_from_crc(std::uint32_t crc) {
    if (crc == 0U) {
        return std::nullopt;
    }
    for (const char* title : kTitleAchievements) {
        if (title_id_crc(title) == crc) {
            return std::string_view(title);
        }
    }
    return std::nullopt;
}

bool is_title_achievement(std::string_view id) {
    for (const char* title : kTitleAchievements) {
        if (id == title) {
            return true;
        }
    }
    return false;
}

std::vector<std::string> unlocked_title_ids(const std::vector<std::string>& achievements) {
    std::vector<std::string> titles;
    for (const char* title : kTitleAchievements) {
        if (std::find(achievements.begin(), achievements.end(), title) != achievements.end()) {
            titles.emplace_back(title);
        }
    }
    return titles;
}

} // namespace soulwarden::backend::world

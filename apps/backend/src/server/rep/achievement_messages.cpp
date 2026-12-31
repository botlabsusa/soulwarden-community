#include "server/rep/achievement_messages.h"

#include "gamedata/quest_data.h"

namespace soulwarden::backend::server::rep {

std::uint32_t achievement_id_crc(std::string_view achievementId) {
    if (achievementId.empty()) {
        return 0U;
    }
    if constexpr (kAchievementIdHashLowercase) {
        return gamedata::quest_crc(achievementId);
    } else {
        return hub::crc32(std::span<const std::uint8_t>(
            reinterpret_cast<const std::uint8_t*>(achievementId.data()), achievementId.size()));
    }
}

std::optional<ComponentCall> read_achievement_header_only(std::span<const std::uint8_t> body) {
    if (body.size() != kAchievementHeaderBytes) {
        return std::nullopt;
    }
    hub::Reader r(body);
    ComponentCall call;
    call.target = r.u64();
    call.entity = r.u64();
    if (!r.ok() || r.left() != 0) {
        return std::nullopt;
    }
    return call;
}

std::optional<AchievementProgressRequest> read_achievement_progress_request(std::span<const std::uint8_t> body) {
    if (body.size() != kAchievementHeaderBytes + 4) {
        return std::nullopt;
    }
    hub::Reader r(body);
    AchievementProgressRequest req;
    req.call.target = r.u64();
    req.call.entity = r.u64();
    req.categoryId = r.u32();
    if (!r.ok() || r.left() != 0) {
        return std::nullopt;
    }
    return req;
}

std::optional<AchievementClearPendingRequest> read_achievement_clear_pending(std::span<const std::uint8_t> body) {
    if (body.size() != kAchievementHeaderBytes + 1) {
        return std::nullopt;
    }
    hub::Reader r(body);
    AchievementClearPendingRequest req;
    req.call.target = r.u64();
    req.call.entity = r.u64();
    req.clearAll = r.u8() != 0;
    if (!r.ok() || r.left() != 0) {
        return std::nullopt;
    }
    return req;
}

hub::Bytes write_meta_achievements_summary(
    std::uint64_t target, std::uint64_t entity,
    std::span<const std::uint32_t> unlockedCrcs,
    std::span<const std::pair<std::uint32_t, std::uint32_t>> categoryPairs) {
    hub::Writer out;
    out.u64(target);
    out.u64(entity);
    if constexpr (kAchievementsSummaryMinimalEmpty) {
        out.size(0);
        out.size(0);
        out.size(0);
        return out.data();
    }
    // Field 1 (+0x60): list<u32>
    if constexpr (kAchievementsSummaryUnlockedInFirstList) {
        out.size(static_cast<std::uint32_t>(unlockedCrcs.size()));
        for (const std::uint32_t crc : unlockedCrcs) {
            out.u32(crc);
        }
    } else {
        out.size(0);
    }
    // Field 2 (+0x20): list<pair<u32, u32>>
    out.size(static_cast<std::uint32_t>(categoryPairs.size()));
    for (const auto& [k, v] : categoryPairs) {
        out.u32(k);
        out.u32(v);
    }
    // Field 3 (+0x40): list<u32>
    if constexpr (!kAchievementsSummaryUnlockedInFirstList) {
        out.size(static_cast<std::uint32_t>(unlockedCrcs.size()));
        for (const std::uint32_t crc : unlockedCrcs) {
            out.u32(crc);
        }
    } else {
        out.size(0);
    }
    return out.data();
}

hub::Bytes write_meta_achievements_progress(
    std::uint64_t target, std::uint64_t entity,
    std::span<const std::pair<std::uint32_t, std::uint32_t>> progressEntries,
    std::span<const std::uint32_t> unlockedCrcs) {
    hub::Writer out;
    out.u64(target);
    out.u64(entity);
    // Field 1: map<u32, u32>
    if constexpr (kAchievementsProgressIncludeMapEntries) {
        out.size(static_cast<std::uint32_t>(progressEntries.size()));
        for (const auto& [k, v] : progressEntries) {
            out.u32(k);
            out.u32(v);
        }
    } else {
        out.size(0);
    }
    // Field 2: list<u32>
    out.size(static_cast<std::uint32_t>(unlockedCrcs.size()));
    for (const std::uint32_t crc : unlockedCrcs) {
        out.u32(crc);
    }
    return out.data();
}

hub::Bytes write_meta_achievements_unlocked(
    std::uint64_t target, std::uint64_t entity,
    std::span<const std::uint32_t> unlockedCrcs) {
    hub::Writer out;
    out.u64(target);
    out.u64(entity);
    out.size(static_cast<std::uint32_t>(unlockedCrcs.size()));
    for (const std::uint32_t crc : unlockedCrcs) {
        out.u32(crc);
    }
    return out.data();
}

hub::Bytes write_reward_pending_meta_achievements(
    std::uint64_t target, std::uint64_t entity,
    std::span<const std::uint32_t> pendingCrcs) {
    hub::Writer out;
    out.u64(target);
    out.u64(entity);
    out.size(static_cast<std::uint32_t>(pendingCrcs.size()));
    for (const std::uint32_t crc : pendingCrcs) {
        out.u32(crc);
    }
    return out.data();
}

} // namespace soulwarden::backend::server::rep

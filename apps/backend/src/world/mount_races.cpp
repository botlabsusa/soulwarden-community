#include "world/mount_races.h"

#include <algorithm>
#include <cmath>
#include <map>

#include "core/logging/log.h"
#include "gamedata/interaction_data.h"
#include "gamedata/poi_data.h"
#include "gamedata/quest_data.h"
#include "world/data_rules.h"
#include "world/quests.h"
#include "world/world.h"

namespace soulwarden::backend::world {
namespace {

constexpr float kCheckpointRadiusMeters = 25.0F;
constexpr float kExpectedMountSpeedMps = 8.5F;
constexpr std::uint64_t kMinParTimeMs = 30000ULL;

std::map<const World*, std::map<EntityId, ActiveMountRace>>& race_store() {
    static std::map<const World*, std::map<EntityId, ActiveMountRace>> store;
    return store;
}

float point_distance(MountRacePoint a, MountRacePoint b) {
    return std::hypot(a.x - b.x, a.y - b.y);
}

std::vector<MountRacePoint> build_default_checkpoints(const World& world, const gamedata::QuestObjective& objective) {
    const gamedata::PoiData* pois = world.options().poiData;
    const gamedata::InteractionData* interactions = world.options().interactionData;
    const gamedata::QuestData* qd = world.options().questData;

    const auto find_npc = [&](std::string_view name) -> std::optional<MountRacePoint> {
        if (name.empty() || interactions == nullptr || !interactions->loaded()) {
            return std::nullopt;
        }
        const std::string wanted = gamedata::lower_text(name);
        for (const auto& obj : interactions->objects()) {
            if (obj.person && gamedata::lower_text(obj.person->npc) == wanted) {
                return MountRacePoint{obj.position.x, obj.position.y};
            }
        }
        return std::nullopt;
    };

    std::string courseItemName;
    if (qd != nullptr && qd->loaded()) {
        for (const auto& node : objective.nodes) {
            if (node.task != gamedata::kNoTask && qd->task(node.task).type == gamedata::task_type::kQuickCourse) {
                courseItemName = qd->task(node.task).itemName;
                break;
            }
        }
    }

    std::optional<MountRacePoint> start = find_npc(objective.id);
    if (!start && !courseItemName.empty()) {
        start = find_npc(courseItemName);
    }
    if (!start && !objective.destination.empty()) {
        start = find_npc(objective.destination);
    }
    if (!start) {
        // Deterministic fallback anchor seeded by objective CRC so courses always have valid geometry.
        const std::uint32_t h = objective.crc != 0 ? objective.crc : mount_race_course_crc(objective.id);
        start = MountRacePoint{7000.0F + static_cast<float>(h % 2000U), 3000.0F + static_cast<float>((h / 2000U) % 2000U)};
    }

    // Prefer nearby POIs in the same territory (consistent with quests.cpp build_course).
    if (pois != nullptr && pois->loaded()) {
        std::vector<std::pair<float, MountRacePoint>> nearby;
        const std::uint16_t territory = pois->territory_at(start->x, start->y);
        for (const gamedata::Poi& poi : pois->pois()) {
            if (poi.area || (territory != 0 && poi.territory != territory)) {
                continue;
            }
            const MountRacePoint pt{poi.center[0], poi.center[1]};
            const float d = point_distance(pt, *start);
            if (d >= 120.0F && d <= 1200.0F) {
                nearby.emplace_back(d, pt);
            }
        }
        std::stable_sort(nearby.begin(), nearby.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        std::vector<MountRacePoint> points{*start};
        for (const auto& [dist, pt] : nearby) {
            (void)dist;
            bool separate = true;
            for (const MountRacePoint& existing : points) {
                if (point_distance(existing, pt) < 120.0F) {
                    separate = false;
                    break;
                }
            }
            if (separate) {
                points.push_back(pt);
            }
            if (points.size() == 3) {
                break;
            }
        }
        if (points.size() >= 2) {
            const bool loop = gamedata::lower_text(objective.id).find("rally") != std::string::npos
                              || gamedata::lower_text(courseItemName).find("rally") != std::string::npos;
            if (loop || points.size() == 2) {
                points.push_back(*start);
            }
            return points;
        }
    }

    // Deterministic 4-point course around the start anchor when POI data is not loaded.
    std::vector<MountRacePoint> points;
    points.push_back(*start);
    points.push_back(MountRacePoint{start->x + 150.0F, start->y + 40.0F});
    points.push_back(MountRacePoint{start->x + 280.0F, start->y - 60.0F});
    points.push_back(MountRacePoint{start->x + 120.0F, start->y - 140.0F});
    return points;
}

std::uint64_t compute_par_time_ms(const std::vector<MountRacePoint>& points) {
    float totalDist = 0.0F;
    for (std::size_t i = 1; i < points.size(); ++i) {
        totalDist += point_distance(points[i - 1], points[i]);
    }
    const std::uint64_t ms = static_cast<std::uint64_t>((totalDist / kExpectedMountSpeedMps) * 1000.0F) + 15000ULL;
    return std::max(kMinParTimeMs, ms);
}

bool is_real_mount_race_row(const gamedata::QuestObjective& obj) {
    if (!data_rules::same_text(obj.type, "MountRace")) {
        return false;
    }
    if (is_dev_scale_test_mount_race(obj.id)) {
        return false;
    }
    // Real player MountRace courses define SuccessGameEventId.
    return !obj.successEvent.empty();
}

} // namespace

std::uint32_t mount_race_course_crc(std::string_view courseId) {
    std::uint32_t crc = 0xFFFFFFFFU;
    for (char ch : courseId) {
        const unsigned char c = static_cast<unsigned char>(ch >= 'A' && ch <= 'Z' ? ch + ('a' - 'A') : ch);
        crc ^= c;
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc & 1U) ? ((crc >> 1) ^ 0xEDB88320U) : (crc >> 1);
        }
    }
    return ~crc;
}

bool is_dev_scale_test_mount_race(std::string_view objectiveId) {
    const std::string lower = gamedata::lower_text(objectiveId);
    return lower.rfind("mountrace_scaletest", 0) == 0;
}

std::vector<MountRaceCourse> load_mount_race_courses(const World& world) {
    std::vector<MountRaceCourse> courses;
    const gamedata::QuestData* qd = world.options().questData;
    if (qd == nullptr || !qd->loaded()) {
        return courses;
    }
    for (const gamedata::QuestObjective& obj : qd->objectives()) {
        if (!is_real_mount_race_row(obj)) {
            continue;
        }
        MountRaceCourse course;
        course.id = obj.id;
        course.crc = obj.crc != 0 ? obj.crc : mount_race_course_crc(obj.id);
        course.requiredAchievementId = obj.required;
        course.successGameEventId = obj.successEvent;
        course.checkpoints = build_default_checkpoints(world, obj);
        course.parTimeMs = compute_par_time_ms(course.checkpoints);
        course.timeLimitMs = course.parTimeMs * 2ULL;
        courses.push_back(std::move(course));
    }
    return courses;
}

std::optional<MountRaceCourse> find_mount_race_course(const World& world, std::string_view courseId) {
    if (is_dev_scale_test_mount_race(courseId)) {
        return std::nullopt;
    }
    const gamedata::QuestData* qd = world.options().questData;
    if (qd == nullptr || !qd->loaded()) {
        return std::nullopt;
    }
    const std::string needle = gamedata::lower_text(courseId);
    for (const gamedata::QuestObjective& obj : qd->objectives()) {
        if (!is_real_mount_race_row(obj)) {
            continue;
        }
        if (gamedata::lower_text(obj.id) == needle) {
            MountRaceCourse course;
            course.id = obj.id;
            course.crc = obj.crc != 0 ? obj.crc : mount_race_course_crc(obj.id);
            course.requiredAchievementId = obj.required;
            course.successGameEventId = obj.successEvent;
            course.checkpoints = build_default_checkpoints(world, obj);
            course.parTimeMs = compute_par_time_ms(course.checkpoints);
            course.timeLimitMs = course.parTimeMs * 2ULL;
            return course;
        }
    }
    return std::nullopt;
}

MountRaceStartResult start_mount_race(World& world, Entity& entity,
                                      std::string_view courseId,
                                      std::uint64_t nowMs,
                                      const std::vector<MountRacePoint>* customCheckpoints) {
    MountRaceStartResult result;
    if (entity.kind != EntityKind::player) {
        result.error = "not a player entity";
        return result;
    }
    if (entity.life.dead) {
        result.error = "cannot start a mount race while dead";
        return result;
    }
    if (is_dev_scale_test_mount_race(courseId)) {
        result.error = "dev scale-test race rows are not playable";
        return result;
    }

    std::optional<MountRaceCourse> course = find_mount_race_course(world, courseId);
    if (!course && customCheckpoints != nullptr && customCheckpoints->size() >= 2) {
        // Allow explicit synthetic course in unit tests when quest-data.json is not loaded.
        MountRaceCourse synthetic;
        synthetic.id = std::string(courseId);
        synthetic.crc = mount_race_course_crc(courseId);
        synthetic.checkpoints = *customCheckpoints;
        synthetic.parTimeMs = compute_par_time_ms(synthetic.checkpoints);
        synthetic.timeLimitMs = synthetic.parTimeMs * 2ULL;
        course = std::move(synthetic);
    }
    if (!course) {
        result.error = "unknown mount race course";
        return result;
    }
    if (customCheckpoints != nullptr && customCheckpoints->size() >= 2) {
        course->checkpoints = *customCheckpoints;
        course->parTimeMs = compute_par_time_ms(course->checkpoints);
        course->timeLimitMs = course->parTimeMs * 2ULL;
    }

    ActiveMountRace run;
    run.courseId = course->id;
    run.courseCrc = course->crc;
    run.checkpoints = course->checkpoints;
    run.currentSection = 0U;
    run.startedAtMs = nowMs;
    run.parTimeMs = course->parTimeMs;
    run.timeLimitMs = course->timeLimitMs;
    run.splitsMs.clear();

    race_store()[&world][entity.id] = run;
    entity.quickCourse.activeRaceSection.clear();
    entity.quickCourse.activeRaceSection[run.courseCrc] = 0U;
    entity.quickCourse.synced = true;
    world.touch(entity.id, ComponentKey::quickCourse);

    result.ok = true;
    result.courseId = run.courseId;
    result.courseCrc = run.courseCrc;
    result.checkpointCount = run.checkpoints.size();
    result.parTimeMs = run.parTimeMs;
    log::write("mount-race: character %s started course %s (crc=0x%08X, %zu checkpoints, par=%llu ms)",
               entity.characterId.c_str(), run.courseId.c_str(), run.courseCrc, run.checkpoints.size(),
               static_cast<unsigned long long>(run.parTimeMs));
    return result;
}

std::optional<MountRaceEndEvent> tick_mount_race(World& world, Entity& entity, std::uint64_t nowMs) {
    auto wIt = race_store().find(&world);
    if (wIt == race_store().end()) {
        return std::nullopt;
    }
    auto it = wIt->second.find(entity.id);
    if (it == wIt->second.end()) {
        return std::nullopt;
    }

    ActiveMountRace& run = it->second;
    const std::uint64_t elapsedMs = nowMs >= run.startedAtMs ? (nowMs - run.startedAtMs) : 0ULL;

    if (entity.life.dead) {
        return abandon_mount_race(world, entity, "player_died");
    }
    if (elapsedMs > run.timeLimitMs) {
        return abandon_mount_race(world, entity, "time_expired");
    }

    const std::size_t nextIndex = static_cast<std::size_t>(run.currentSection) + 1U;
    if (nextIndex >= run.checkpoints.size()) {
        return abandon_mount_race(world, entity, "invalid_course");
    }

    const MountRacePoint here{entity.position.x, entity.position.y};
    if (point_distance(here, run.checkpoints[nextIndex]) > kCheckpointRadiusMeters) {
        return std::nullopt;
    }

    run.currentSection = static_cast<std::uint8_t>(nextIndex);
    run.splitsMs.push_back(elapsedMs);

    // Did we cross the final checkpoint?
    if (nextIndex + 1U >= run.checkpoints.size()) {
        MountRaceEndEvent ev;
        ev.entityId = entity.id;
        ev.courseId = run.courseId;
        ev.courseCrc = run.courseCrc;
        ev.succeeded = true;
        ev.elapsedMs = elapsedMs;
        ev.splitsMs = run.splitsMs;
        ev.reason = "completed";

        entity.quickCourse.lastSplitsMs[run.courseId] = run.splitsMs;
        auto bestIt = entity.quickCourse.bestTimesMs.find(run.courseId);
        if (bestIt == entity.quickCourse.bestTimesMs.end() || elapsedMs < bestIt->second) {
            entity.quickCourse.bestTimesMs[run.courseId] = elapsedMs;
            ev.newBestTime = true;
        }
        ++entity.quickCourse.completions;
        entity.quickCourse.activeRaceSection.erase(run.courseCrc);
        entity.quickCourse.synced = true;
        wIt->second.erase(it);
        world.touch(entity.id, ComponentKey::quickCourse);
        world.quick_course_ended(entity.owner, ev.courseCrc, true);

        // Complete any active TaskQuickCourse quest objective for this course.
        world.quests().quick_course_completed(entity, ev.courseId);

        log::write("mount-race: character %s finished course %s in %llu ms (newBest=%u, completions=%u)",
                   entity.characterId.c_str(), ev.courseId.c_str(),
                   static_cast<unsigned long long>(elapsedMs), ev.newBestTime ? 1U : 0U,
                   entity.quickCourse.completions);
        return ev;
    }

    // Intermediate checkpoint reached -> replicate updated section in 6044.
    entity.quickCourse.activeRaceSection[run.courseCrc] = run.currentSection;
    entity.quickCourse.synced = true;
    world.touch(entity.id, ComponentKey::quickCourse);
    return std::nullopt;
}

std::optional<MountRaceEndEvent> abandon_mount_race(World& world, Entity& entity, std::string_view reason) {
    auto wIt = race_store().find(&world);
    if (wIt == race_store().end()) {
        return std::nullopt;
    }
    auto it = wIt->second.find(entity.id);
    if (it == wIt->second.end()) {
        return std::nullopt;
    }
    MountRaceEndEvent ev;
    ev.entityId = entity.id;
    ev.courseId = it->second.courseId;
    ev.courseCrc = it->second.courseCrc;
    ev.succeeded = false;
    ev.splitsMs = it->second.splitsMs;
    ev.reason = std::string(reason);

    entity.quickCourse.activeRaceSection.erase(ev.courseCrc);
    entity.quickCourse.synced = true;
    wIt->second.erase(it);
    world.touch(entity.id, ComponentKey::quickCourse);
    world.quick_course_ended(entity.owner, ev.courseCrc, false);
    return ev;
}

std::optional<ActiveMountRace> active_mount_race(const World& world, EntityId entityId) {
    const auto wIt = race_store().find(&world);
    if (wIt == race_store().end()) {
        return std::nullopt;
    }
    const auto it = wIt->second.find(entityId);
    if (it == wIt->second.end()) {
        return std::nullopt;
    }
    return it->second;
}

void forget_mount_race(const World& world, EntityId entityId) {
    auto wIt = race_store().find(&world);
    if (wIt != race_store().end()) {
        wIt->second.erase(entityId);
    }
}

} // namespace soulwarden::backend::world

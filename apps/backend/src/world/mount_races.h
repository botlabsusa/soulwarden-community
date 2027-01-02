#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "world/entity.h"

namespace soulwarden::backend::world {

class World;

struct MountRacePoint {
    float x{0.0F};
    float y{0.0F};
};

struct MountRaceCourse {
    std::string id;
    std::uint32_t crc{0};
    std::string requiredAchievementId;
    std::string successGameEventId;
    std::uint64_t parTimeMs{90000ULL};
    std::uint64_t timeLimitMs{180000ULL};
    std::vector<MountRacePoint> checkpoints;
};

struct ActiveMountRace {
    std::string courseId;
    std::uint32_t courseCrc{0};
    std::vector<MountRacePoint> checkpoints;
    std::uint8_t currentSection{0};
    std::uint64_t startedAtMs{0};
    std::uint64_t parTimeMs{90000ULL};
    std::uint64_t timeLimitMs{180000ULL};
    std::vector<std::uint64_t> splitsMs;
};

struct MountRaceStartResult {
    bool ok{false};
    std::string error;
    std::string courseId;
    std::uint32_t courseCrc{0};
    std::size_t checkpointCount{0};
    std::uint64_t parTimeMs{0};
};

struct MountRaceEndEvent {
    EntityId entityId{0};
    std::string courseId;
    std::uint32_t courseCrc{0};
    bool succeeded{false};
    std::uint64_t elapsedMs{0};
    bool newBestTime{false};
    std::vector<std::uint64_t> splitsMs;
    std::string reason;
};

/** @return Lower-case CRC-32 for a mount race course ID. */
[[nodiscard]] std::uint32_t mount_race_course_crc(std::string_view courseId);

/** @return True for dev scale-test MountRace rows (MountRace_ScaleTest_*), which are intentionally excluded. */
[[nodiscard]] bool is_dev_scale_test_mount_race(std::string_view objectiveId);

/** @return All real MountRace courses loaded from quest-data.json (excludes MountRace_ScaleTest_*). */
[[nodiscard]] std::vector<MountRaceCourse> load_mount_race_courses(const World& world);

/** @return A single real MountRace course by id (case-insensitive), or std::nullopt if unknown or dev scale-test. */
[[nodiscard]] std::optional<MountRaceCourse> find_mount_race_course(const World& world, std::string_view courseId);

/** Starts a solo timed mount race for a player and updates ComponentKey::quickCourse (6044). */
[[nodiscard]] MountRaceStartResult start_mount_race(World& world, Entity& entity,
                                                    std::string_view courseId,
                                                    std::uint64_t nowMs,
                                                    const std::vector<MountRacePoint>* customCheckpoints = nullptr);

/**
 * Advances an active solo mount race based on entity position and elapsed time.
 * Updates 6044 activeRaceSection on each checkpoint, emits RPC 6065 on finish/cancel,
 * and returns a MountRaceEndEvent on finish/cancel.
 */
[[nodiscard]] std::optional<MountRaceEndEvent> tick_mount_race(World& world, Entity& entity, std::uint64_t nowMs);

/** Cancels an active mount race for the entity, clearing 6044 activeRaceSection and emitting RPC 6065 (succeeded=false). */
[[nodiscard]] std::optional<MountRaceEndEvent> abandon_mount_race(World& world, Entity& entity,
                                                                  std::string_view reason = "abandoned");

/** @return Active race for an entity, if any. */
[[nodiscard]] std::optional<ActiveMountRace> active_mount_race(const World& world, EntityId entityId);

/** Clears any active race tracked for an entity (e.g. on disconnect or world teardown). */
void forget_mount_race(const World& world, EntityId entityId);

} // namespace soulwarden::backend::world

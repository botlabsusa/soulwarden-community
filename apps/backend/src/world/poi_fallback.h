#pragma once

// Phase 12 (stage 12B + B3): the Community-Edition POI fallback.
//
// CE APPROXIMATION, NOT AUTHENTIC QG3 GEOMETRY. Some quest tasks name a POITag whose point of interest has no shape in poi-data.json
// (the shape file is dropped or absent), and two go-to tasks of the main story have a blank POITag. The authentic shapes of
// poi-data.json stay untouched and always take precedence: the fallback applies only when no tag of the task has a shape.
//
// The fallback place of such a task is a horizontal sphere of kCePoiFallbackRadius (55 m) around a real place of the game data:
//   1. the OverrideLocation pin of the task itself (when it has one that is not 0 0), else
//   2. the OverrideLocation pin of a sibling task of the same objective: a sibling with the same POITag first, else the sibling
//      nearest in the tree order (99G_MSQ_SM_AssaultStronghold: the flag pin before the go-to task of myrkgardwest), else
//   3. for a dropped shape with no pin in its quests, the verified capital fit point of the Phase 11B spike (spike11b-fit.json),
//      in the static table kCePoiFitCenters.
// Stage B3: a go-to task with a blank POITag of 99C_MSQ_03_AncientBridge or 99E_MSQ_10_ToCaerDun uses its own pin, else the pin of the
// adjacent task of its objective (the nearest in the tree order).
//
// The runtime quest evaluator (world/quests.cpp: the go-to arrival, the location rule of the counters, the drops, and the chests) and
// the support manifest (world/quest_support.cpp) both use these functions, so the analyzer and the runtime do not drift.

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

#include "gamedata/chest_data.h"
#include "gamedata/poi_data.h"
#include "gamedata/quest_data.h"

namespace soulwarden::backend::world {

/** The horizontal radius (meters) of the CE fallback sphere. */
inline constexpr float kCePoiFallbackRadius = 55.0F;
/** Phase 14D-1 / Phase 16: horizontal radius (meters) around a shaped POI center for quest chest drops when no chest sits inside its polygon (320 m covers Quest_18030 spider_cave_20330 at 300.8 m). */
inline constexpr float kCeShapedPoiChestRadius = 320.0F;

/** Where a CE fallback center comes from. */
enum class CePoiFallbackSource {
    none,
    ownPin,
    siblingPin,
    fitPoint,
    chestCentroid,
};

struct CePoiFallback {
    float x{0.0F};
    float y{0.0F};
    CePoiFallbackSource source{CePoiFallbackSource::none};
};

/**
 * @return The CE fallback place of a task, or no value when the task needs none (its tags have an authentic shape, or it is no place
 *         or chest-drop task) or when no real place of the data gives a center. pois null or not loaded: no value.
 */
[[nodiscard]] std::optional<CePoiFallback> ce_poi_fallback(const gamedata::QuestData& quests, const gamedata::PoiData* pois,
                                                         const gamedata::QuestTask& task,
                                                         const gamedata::ChestData* chests = nullptr);

/** @return True when the task has a CE fallback place and (x, y) is within kCePoiFallbackRadius of its center. */
[[nodiscard]] bool ce_poi_fallback_inside(const gamedata::QuestData& quests, const gamedata::PoiData* pois, const gamedata::QuestTask& task,
                                         float x, float y, const gamedata::ChestData* chests = nullptr);

/**
 * Phase 14D-1: @return True when an open-world chest at (chestX, chestY) with optional region-metadata territory/POI IDs satisfies a
 * chest-drop task via CE fallback (unshaped POI territory ID match, unshaped POI 55 m fallback sphere, or shaped POI 165 m center
 * fallback). Shared by runtime Quests::plan_chest_drops and QuestSupport.
 */
[[nodiscard]] bool ce_poi_chest_matches(const gamedata::QuestData& quests, const gamedata::PoiData* pois,
                                        const gamedata::ChestData* chests, const gamedata::QuestTask& task, float chestX, float chestY,
                                        const std::vector<std::uint32_t>* chestTerritories = nullptr);

/** Phase 14D-1: @return True when chests has at least one ordinary chest satisfying ce_poi_chest_matches for task. */
[[nodiscard]] bool ce_poi_has_matching_chest(const gamedata::QuestData& quests, const gamedata::PoiData* pois,
                                             const gamedata::ChestData* chests, const gamedata::QuestTask& task);

} // namespace soulwarden::backend::world

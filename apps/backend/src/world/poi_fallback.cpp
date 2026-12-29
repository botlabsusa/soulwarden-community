#include "world/poi_fallback.h"

#include <array>
#include <cmath>
#include <cstdlib>
#include <string>

#include "gamedata/loot_tables.h"

namespace soulwarden::backend::world {
namespace {

using gamedata::QuestObjective;
using gamedata::QuestPin;
using gamedata::QuestTask;

/** A verified CE fallback center of a dropped shape with no quest pin (Phase 11B spike, spike11b-fit.json: the best capital fit). */
struct FitCenter {
    std::string_view tag;
    float x;
    float y;
    std::string_view source;
};

constexpr std::array<FitCenter, 19> kCePoiFitCenters{{
    // ancient_bridge_40126: fit 0.643 (27 of 42 positives), r_+04_+01/capitals/pois/pois.capitals.json entry 5.
    {"ancient_bridge_40126", 9730.0F, 3734.0F, "r_+04_+01/capitals/pois/pois.capitals.json #5"},
    // crater_corruptedminewest_50332: fit 0.853 (58 of 68 positives), r_+05_+03/capitals/pois/pois.capitals.json entry 128.
    {"crater_corruptedminewest_50332", 11133.5F, 6740.3F, "r_+05_+03/capitals/pois/pois.capitals.json #128"},
    // Phase 14D-1: Reekwater Primal Lion dens (exact Primal_Lion_58/59/60/61 spawn coordinates in creatures.json).
    {"lion_den_50117", 10486.3F, 3648.5F, "creatures.json Primal_Lion_58"},
    {"lion_den_50123", 10449.2F, 3120.8F, "creatures.json Primal_Lion_60"},
    {"lion_den_50134", 10307.5F, 2737.1F, "creatures.json Primal_Lion_59"},
    {"lion_den_50135", 10321.6F, 2472.8F, "creatures.json Primal_Lion_61"},
    // Phase 14D-1: Open-world unshaped Faction Mission POIs with 0 metadata chest tags (verified sibling POI chest clusters).
    {"abandoned_fishing_village_40246", 8562.6F, 5361.6F, "territory 4 near cave_40247"},
    {"abandoned_village_40259", 9202.9F, 5311.6F, "territory 2 near abandoned_village_40258"},
    {"cave_40224", 9992.7F, 4500.9F, "territory 4 near undead_bastion_40227"},
    {"dynasty_bridge_20202", 5836.0F, 5089.8F, "territory 8 near dynasty_shrine_20203"},
    {"withered_farm_30116", 7180.9F, 3124.9F, "territory 12 near watchtower 30117"},
    // Phase 14D-1: Expedition dungeon entrance POIs (nearest open-world chest to interaction-data.json dungeonEntrance).
    {"dungeon_reekwater_50146", 11271.9F, 3615.5F, "dungeonentrance_reekwater00 nearest chest"},
    {"amrine_dungeon", 9262.5F, 3138.6F, "dungeonentrance_amrine nearest chest"},
    {"isabella_dungeon", 9658.4F, 9638.0F, "dungeonentrance_shattermtn00 nearest chest"},
    {"dungeon_entrance_20204", 5353.7F, 4274.9F, "dungeonentrance_ebonscale00 nearest chest"},
    {"dungeon_barnacles", 8078.3F, 446.3F, "dungeonentrance_cutlasskeys nearest chest"},
    // Phase 17B: Cutlass Keys (Territory 10) unshaped PvP Fort / FactionArea POIs (verified chest-data & sibling Influence Towers).
    {"pirate_fort_30056", 5398.3F, 680.8F, "chest-data.json territory 30056 BuriedTreasure_08_16/17 mean"},
    {"poi_30035_factionarea", 7026.0F, 1846.0F, "poi-data.json Cutlass_Keys_Influence_Tower_02 (territory 10)"},
    {"poi_30037_factionarea", 7425.0F, 805.0F, "poi-data.json Cutlass_Keys_Influence_Tower_03 (territory 10)"},
}};

/** Stage B3: the go-to tasks with a blank POITag and a real pin next to them. */
constexpr std::array<std::string_view, 2> kBlankTagPinTasks{{
    "99c_msq_03_ancientbridge_gotopoi",
    "99e_msq_10_d_04_01_gotopoi_10b",
}};

bool real_pin(const std::optional<QuestPin>& pin) {
    return pin && std::isfinite(pin->x) && std::isfinite(pin->y) && !(pin->x == 0.0F && pin->y == 0.0F);
}

bool is_go_to(const QuestTask& task) {
    return task.type == gamedata::task_type::kGoToPoi || task.type == gamedata::task_type::kGoToPoiOnTerritory;
}

bool blank_tag_pin_task(const QuestTask& task) {
    const std::string id = gamedata::lower_text(task.id);
    for (const std::string_view known : kBlankTagPinTasks) {
        if (id == known) {
            return true;
        }
    }
    return false;
}

bool shares_tag(const QuestTask& a, const QuestTask& b) {
    for (const std::string& tag : a.poiTags) {
        for (const std::string& other : b.poiTags) {
            if (gamedata::lower_text(tag) == gamedata::lower_text(other)) {
                return true;
            }
        }
    }
    return false;
}

/** The sibling pin of a task in its objectives: a sibling with the same POITag first (when sameTag), else the nearest in tree order. */
std::optional<QuestPin> sibling_pin(const gamedata::QuestData& quests, const QuestTask& task, bool sameTag, bool onlySame) {
    std::optional<QuestPin> best;
    std::size_t bestDistance = 0;
    bool bestSame = false;
    bool bestAfter = false;
    for (const QuestObjective& objective : quests.objectives()) {
        for (std::size_t at = 0; at < objective.nodes.size(); ++at) {
            const std::uint32_t index = objective.nodes[at].task;
            if (index >= quests.tasks().size() || quests.task(index).id != task.id) {
                continue;
            }
            for (std::size_t other = 0; other < objective.nodes.size(); ++other) {
                const std::uint32_t otherIndex = objective.nodes[other].task;
                if (other == at || otherIndex >= quests.tasks().size()) {
                    continue;
                }
                const QuestTask& sibling = quests.task(otherIndex);
                if (!real_pin(sibling.pinAt)) {
                    continue;
                }
                if (onlySame && !shares_tag(task, sibling)) {
                    continue;
                }
                const bool same = sameTag && shares_tag(task, sibling);
                const std::size_t distance = other > at ? other - at : at - other;
                if (!best || (same && !bestSame) || (same == bestSame && (distance < bestDistance || (distance == bestDistance && other > at && !bestAfter)))) {
                    best = sibling.pinAt;
                    bestDistance = distance;
                    bestSame = same;
                    bestAfter = other > at;
                }
            }
        }
    }
    return best;
}

/** Phase 14B: a real OverrideLocation pin of any task in the quest data that shares a POITag with task. */
std::optional<QuestPin> shared_tag_pin(const gamedata::QuestData& quests, const QuestTask& task) {
    for (const QuestTask& other : quests.tasks()) {
        if (other.id != task.id && real_pin(other.pinAt) && shares_tag(task, other)) {
            return other.pinAt;
        }
    }
    return std::nullopt;
}

void append_unique_id(std::vector<std::uint32_t>& out, std::uint32_t value) {
    if (value < 1000U) {
        return;
    }
    for (const std::uint32_t existing : out) {
        if (existing == value) {
            return;
        }
    }
    out.push_back(value);
}

/** Phase 14D-1: extract numeric POI IDs (>= 1000) from PoiData::cause(tag) (e.g. "40303: ...") and any trailing _DDDDD tag suffix. */
std::vector<std::uint32_t> unshaped_poi_ids(const gamedata::PoiData* pois, const std::vector<std::string>& tags) {
    std::vector<std::uint32_t> ids;
    for (const std::string& tag : tags) {
        if (pois != nullptr && pois->knows({tag})) {
            continue;
        }
        if (pois != nullptr) {
            const std::string cause = pois->cause(tag);
            std::size_t at = 0;
            while (at < cause.size()) {
                while (at < cause.size() && (cause[at] < '0' || cause[at] > '9')) {
                    ++at;
                }
                const std::size_t start = at;
                while (at < cause.size() && cause[at] >= '0' && cause[at] <= '9') {
                    ++at;
                }
                if (at > start && at < cause.size() && cause[at] == ':') {
                    const unsigned long parsed = std::strtoul(cause.substr(start, at - start).c_str(), nullptr, 10);
                    if (parsed >= 1000UL && parsed <= 0xFFFFFFFFUL) {
                        append_unique_id(ids, static_cast<std::uint32_t>(parsed));
                    }
                }
            }
        }
        const std::size_t under = tag.rfind('_');
        if (under != std::string::npos && under + 1 < tag.size()) {
            bool allDigits = true;
            for (std::size_t i = under + 1; i < tag.size(); ++i) {
                if (tag[i] < '0' || tag[i] > '9') {
                    allDigits = false;
                    break;
                }
            }
            if (allDigits) {
                const unsigned long parsed = std::strtoul(tag.substr(under + 1).c_str(), nullptr, 10);
                if (parsed >= 1000UL && parsed <= 0xFFFFFFFFUL) {
                    append_unique_id(ids, static_cast<std::uint32_t>(parsed));
                }
            }
        }
    }
    return ids;
}

/** Phase 14D-1: centroid of ordinary chests tagged with an unshaped POI numeric ID in region metadata. */
std::optional<CePoiFallback> chest_poi_centroid(const gamedata::PoiData* pois, const gamedata::ChestData* chests,
                                                const std::vector<std::string>& tags) {
    if (chests == nullptr || !chests->loaded()) {
        return std::nullopt;
    }
    const std::vector<std::uint32_t> ids = unshaped_poi_ids(pois, tags);
    double sumX = 0.0;
    double sumY = 0.0;
    std::size_t count = 0;
    for (const std::uint32_t id : ids) {
        const std::vector<std::uint32_t>* list = chests->in_territory(id);
        if (list == nullptr) {
            continue;
        }
        for (const std::uint32_t index : *list) {
            const gamedata::ChestDefinition& chest = chests->chests()[index];
            if (!chest.available) {
                continue;
            }
            sumX += static_cast<double>(chest.position.x);
            sumY += static_cast<double>(chest.position.y);
            ++count;
        }
    }
    if (count == 0) {
        return std::nullopt;
    }
    return CePoiFallback{static_cast<float>(sumX / static_cast<double>(count)),
                         static_cast<float>(sumY / static_cast<double>(count)), CePoiFallbackSource::chestCentroid};
}

} // namespace

std::optional<CePoiFallback> ce_poi_fallback(const gamedata::QuestData& quests, const gamedata::PoiData* pois, const QuestTask& task,
                                             const gamedata::ChestData* chests) {
    if (pois == nullptr || !pois->loaded()) {
        return std::nullopt;
    }
    if (task.poiTags.empty()) {
        // Stage B3: only the two blank go-to tasks of the main story with a nearby real pin.
        if (!is_go_to(task) || !blank_tag_pin_task(task)) {
            return std::nullopt;
        }
        if (real_pin(task.pinAt)) {
            return CePoiFallback{task.pinAt->x, task.pinAt->y, CePoiFallbackSource::ownPin};
        }
        if (const std::optional<QuestPin> pin = sibling_pin(quests, task, false, false)) {
            return CePoiFallback{pin->x, pin->y, CePoiFallbackSource::siblingPin};
        }
        return std::nullopt;
    }
    // An authentic shape of any tag of the task takes precedence: no fallback.
    for (const std::string& tag : task.poiTags) {
        if (pois->knows({tag})) {
            return std::nullopt;
        }
    }
    const bool placeTask = is_go_to(task) || task.type == gamedata::task_type::kPatrol || task.enforceLocation;
    const bool chestTask = task.chestChance > 0.0 && gamedata::is_possession(task.type);
    if (!placeTask && !chestTask) {
        return std::nullopt;
    }
    if (real_pin(task.pinAt)) {
        return CePoiFallback{task.pinAt->x, task.pinAt->y, CePoiFallbackSource::ownPin};
    }
    if (const std::optional<QuestPin> pin = sibling_pin(quests, task, true, true)) {
        return CePoiFallback{pin->x, pin->y, CePoiFallbackSource::siblingPin};
    }
    for (const std::string& tag : task.poiTags) {
        for (const FitCenter& fit : kCePoiFitCenters) {
            if (gamedata::lower_text(tag) == fit.tag) {
                return CePoiFallback{fit.x, fit.y, CePoiFallbackSource::fitPoint};
            }
        }
    }
    // Phase 14D-1: centroid of ordinary chests tagged with this unshaped POI ID in region metadata.
    if (const std::optional<CePoiFallback> centroid = chest_poi_centroid(pois, chests, task.poiTags)) {
        return centroid;
    }
    // Phase 14B: a real OverrideLocation pin of another quest task with the same POITag (e.g. Artifact perk POIs whose shapes are absent).
    if (const std::optional<QuestPin> pin = shared_tag_pin(quests, task)) {
        return CePoiFallback{pin->x, pin->y, CePoiFallbackSource::siblingPin};
    }
    // No sibling with the same POITag and no fit point: the nearest sibling pin of the quest (99G_MSQ_SM_AssaultStronghold).
    if (const std::optional<QuestPin> pin = sibling_pin(quests, task, true, false)) {
        return CePoiFallback{pin->x, pin->y, CePoiFallbackSource::siblingPin};
    }
    return std::nullopt;
}

bool ce_poi_fallback_inside(const gamedata::QuestData& quests, const gamedata::PoiData* pois, const QuestTask& task, float x, float y,
                            const gamedata::ChestData* chests) {
    const std::optional<CePoiFallback> center = ce_poi_fallback(quests, pois, task, chests);
    if (!center) {
        return false;
    }
    const float dx = x - center->x;
    const float dy = y - center->y;
    return dx * dx + dy * dy <= kCePoiFallbackRadius * kCePoiFallbackRadius;
}

bool ce_poi_chest_matches(const gamedata::QuestData& quests, const gamedata::PoiData* pois, const gamedata::ChestData* chests,
                          const QuestTask& task, float chestX, float chestY, const std::vector<std::uint32_t>* chestTerritories) {
    if (pois == nullptr || !pois->loaded() || task.poiTags.empty() || !(task.chestChance > 0.0)) {
        return false;
    }
    // 1. Unshaped POI numeric ID present directly in the chest region-metadata territories[].
    if (chestTerritories != nullptr && !chestTerritories->empty()) {
        const std::vector<std::uint32_t> ids = unshaped_poi_ids(pois, task.poiTags);
        for (const std::uint32_t id : ids) {
            for (const std::uint32_t tid : *chestTerritories) {
                if (tid == id) {
                    return true;
                }
            }
        }
    }
    // 2. Unshaped POI 55 m CE fallback sphere (pin, fit point, or chest centroid).
    if (ce_poi_fallback_inside(quests, pois, task, chestX, chestY, chests)) {
        return true;
    }
    // 3. Shaped POI whose authentic polygon has ZERO ordinary chests: allow chests within kCeShapedPoiChestRadius (165 m) of center.
    const auto poi_has_interior_chest = [&](const gamedata::Poi& poi) -> bool {
        if (chests == nullptr || !chests->loaded()) {
            return false;
        }
        const float cx = 0.5F * (poi.minX + poi.maxX);
        const float cy = 0.5F * (poi.minY + poi.maxY);
        const float hx = 0.5F * (poi.maxX - poi.minX);
        const float hy = 0.5F * (poi.maxY - poi.minY);
        const float boundRadius = std::hypot(hx, hy) + 1.0F;
        bool hasInterior = false;
        chests->for_each_near(state::WorldPosition{cx, cy, 0.0F}, boundRadius, [&](std::uint32_t chestIdx) {
            if (hasInterior) {
                return;
            }
            const gamedata::ChestDefinition& c = chests->chests()[chestIdx];
            if (c.available && poi.contains(c.position.x, c.position.y)) {
                hasInterior = true;
            }
        });
        return hasInterior;
    };
    const float radiusSq = kCeShapedPoiChestRadius * kCeShapedPoiChestRadius;
    for (const std::string& tag : task.poiTags) {
        const std::vector<std::uint32_t>* list = pois->with_tag(tag);
        if (list == nullptr) {
            continue;
        }
        for (const std::uint32_t index : *list) {
            const gamedata::Poi& poi = pois->pois()[index];
            if (task.territory != 0 && poi.territory != task.territory) {
                continue;
            }
            if (poi_has_interior_chest(poi)) {
                continue;
            }
            const float dx = chestX - poi.center[0];
            const float dy = chestY - poi.center[1];
            if (dx * dx + dy * dy <= radiusSq) {
                return true;
            }
        }
    }
    return false;
}

bool ce_poi_has_matching_chest(const gamedata::QuestData& quests, const gamedata::PoiData* pois, const gamedata::ChestData* chests,
                               const QuestTask& task) {
    if (pois == nullptr || !pois->loaded() || chests == nullptr || !chests->loaded() || task.poiTags.empty()
        || !(task.chestChance > 0.0)) {
        return false;
    }
    // 1. O(1) region-metadata territory/POI ID lookup.
    for (const std::uint32_t id : unshaped_poi_ids(pois, task.poiTags)) {
        const std::vector<std::uint32_t>* list = chests->in_territory(id);
        if (list != nullptr && !list->empty()) {
            return true;
        }
    }
    // 2. O(1) spatial-grid lookup within kCePoiFallbackRadius (55 m) of the CE fallback center.
    if (const std::optional<CePoiFallback> center = ce_poi_fallback(quests, pois, task, chests)) {
        bool found = false;
        const state::WorldPosition pos{center->x, center->y, 0.0F};
        chests->for_each_near(pos, kCePoiFallbackRadius, [&](std::uint32_t index) {
            if (chests->chests()[index].available) {
                found = true;
            }
        });
        if (found) {
            return true;
        }
    }
    // 3. O(1) spatial-grid lookup within kCeShapedPoiChestRadius (165 m) of a shaped POI center.
    for (const std::string& tag : task.poiTags) {
        const std::vector<std::uint32_t>* list = pois->with_tag(tag);
        if (list == nullptr) {
            continue;
        }
        for (const std::uint32_t poiIndex : *list) {
            const gamedata::Poi& poi = pois->pois()[poiIndex];
            if (task.territory != 0 && poi.territory != task.territory) {
                continue;
            }
            bool found = false;
            const state::WorldPosition pos{poi.center[0], poi.center[1], 0.0F};
            chests->for_each_near(pos, kCeShapedPoiChestRadius, [&](std::uint32_t index) {
                if (chests->chests()[index].available) {
                    found = true;
                }
            });
            if (found) {
                return true;
            }
        }
    }
    return false;
}

} // namespace soulwarden::backend::world

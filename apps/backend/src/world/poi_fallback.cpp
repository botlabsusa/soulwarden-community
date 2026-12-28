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

constexpr std::array<FitCenter, 2> kCePoiFitCenters{{
    // ancient_bridge_40126: fit 0.643 (27 of 42 positives), r_+04_+01/capitals/pois/pois.capitals.json entry 5.
    {"ancient_bridge_40126", 9730.0F, 3734.0F, "r_+04_+01/capitals/pois/pois.capitals.json #5"},
    // crater_corruptedminewest_50332: fit 0.853 (58 of 68 positives), r_+05_+03/capitals/pois/pois.capitals.json entry 128.
    {"crater_corruptedminewest_50332", 11133.5F, 6740.3F, "r_+05_+03/capitals/pois/pois.capitals.json #128"},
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

} // namespace

std::optional<CePoiFallback> ce_poi_fallback(const gamedata::QuestData& quests, const gamedata::PoiData* pois, const QuestTask& task) {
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
    if (!placeTask) {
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
    // No sibling with the same POITag and no fit point: the nearest sibling pin of the quest (99G_MSQ_SM_AssaultStronghold).
    if (const std::optional<QuestPin> pin = sibling_pin(quests, task, true, false)) {
        return CePoiFallback{pin->x, pin->y, CePoiFallbackSource::siblingPin};
    }
    return std::nullopt;
}

bool ce_poi_fallback_inside(const gamedata::QuestData& quests, const gamedata::PoiData* pois, const QuestTask& task, float x, float y) {
    const std::optional<CePoiFallback> center = ce_poi_fallback(quests, pois, task);
    if (!center) {
        return false;
    }
    const float dx = x - center->x;
    const float dy = y - center->y;
    return dx * dx + dy * dy <= kCePoiFallbackRadius * kCePoiFallbackRadius;
}

} // namespace soulwarden::backend::world

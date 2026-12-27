#include "world/travel_network.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <string_view>

#include "core/logging/log.h"
#include "gamedata/crafting_data.h"
#include "gamedata/travel_places.h"
#include "world/health.h"
#include "world/inventory.h"
#include "world/skills.h"
#include "world/world.h"

namespace soulwarden::backend::world {
namespace {

constexpr std::uint64_t kDefaultAzothCap = 2500;

std::string lower(std::string_view text) {
    std::string out(text);
    for (char& ch : out) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return out;
}

double distance_between(const state::WorldPosition& a, const state::WorldPosition& b) {
    return std::sqrt(std::pow(static_cast<double>(a.x) - b.x, 2) + std::pow(static_cast<double>(a.y) - b.y, 2)
                     + std::pow(static_cast<double>(a.z) - b.z, 2));
}

} // namespace

const char* travel_network_error_text(TravelNetworkError error) {
    switch (error) {
    case TravelNetworkError::none:
        return "ok";
    case TravelNetworkError::noCharacter:
        return "no character with this id";
    case TravelNetworkError::notInWorld:
        return "the character is not in the world";
    case TravelNetworkError::noPlaces:
        return "the backend has no travel places";
    case TravelNetworkError::unknownDestination:
        return "the travel places have no place with this id";
    case TravelNetworkError::notDiscovered:
        return "the destination is not discovered";
    case TravelNetworkError::badOrigin:
        return "fast travel must start in a settlement or at a spirit shrine";
    case TravelNetworkError::dead:
        return "the character is dead";
    case TravelNetworkError::inCombat:
        return "the character is in combat";
    case TravelNetworkError::notEnoughAzoth:
        return "not enough Azoth";
    case TravelNetworkError::travelFailed:
        return "the travel failed";
    case TravelNetworkError::storeFailed:
        return "the database did not take the change";
    }
    return "unknown";
}

std::uint64_t TravelNetwork::azoth_cap() const {
    const gamedata::CraftingData* crafting = m_world.options().craftingData;
    if (crafting != nullptr && crafting->loaded()) {
        if (const gamedata::CraftCurrency* currency = crafting->currency(kAzothCurrency); currency != nullptr && currency->cap > 0) {
            return currency->cap;
        }
    }
    return kDefaultAzothCap;
}

std::uint64_t TravelNetwork::azoth(const std::string& characterId) const {
    if (const Entity* entity = m_world.find_character(characterId); entity != nullptr) {
        return Skills::balance(entity->skills, kAzothCurrency);
    }
    Skills::Plan plan = m_world.skills().plan_none(characterId);
    return plan.ok() ? Skills::balance(plan.skills, kAzothCurrency) : 0;
}

bool TravelNetwork::set_azoth(const std::string& characterId, std::uint64_t amount) {
    const std::uint64_t cap = azoth_cap();
    if (amount > cap) {
        return false;
    }
    return m_world.skills().set_balance(characterId, kAzothCurrency, amount, cap).ok();
}

std::vector<state::DiscoveredPlaceRow> TravelNetwork::list_discovered(const std::string& characterId) const {
    return m_store.list_discovered_places(characterId);
}

bool TravelNetwork::is_discovered(const std::string& characterId, const std::string& placeId) const {
    const gamedata::TravelPlaces* places = m_world.options().travelPlaces;
    const gamedata::TravelPlace* place = places != nullptr ? places->find(placeId) : nullptr;
    const std::string wanted = lower(place != nullptr ? place->id : placeId);
    for (const state::DiscoveredPlaceRow& row : m_store.list_discovered_places(characterId)) {
        if (lower(row.placeId) == wanted) {
            return true;
        }
    }
    return false;
}

bool TravelNetwork::mark(const std::string& characterId, const std::string& placeId, const std::string& kind) {
    const std::int64_t now = static_cast<std::int64_t>(m_world.clock().wall_time_ns(m_world.clock().now()));
    return m_store.mark_place_discovered(characterId, placeId, kind, now);
}

bool TravelNetwork::discover(const std::string& characterId, const std::string& placeId) {
    const gamedata::TravelPlaces* places = m_world.options().travelPlaces;
    const gamedata::TravelPlace* place = places != nullptr && places->loaded() ? places->find(placeId) : nullptr;
    if (place == nullptr || !m_store.find_character(characterId)) {
        return false;
    }
    if (is_discovered(characterId, place->id)) {
        return true;
    }
    if (!mark(characterId, place->id, place->kind)) {
        return false;
    }
    log::write("travel: character %s discovered %s (%s, %s) by command", characterId.c_str(), place->id.c_str(),
               place->kind.c_str(), place->name.c_str());
    return true;
}

bool TravelNetwork::undiscover(const std::string& characterId, const std::string& placeId) {
    const gamedata::TravelPlaces* places = m_world.options().travelPlaces;
    const gamedata::TravelPlace* place = places != nullptr ? places->find(placeId) : nullptr;
    return m_store.remove_discovered_place(characterId, place != nullptr ? place->id : placeId);
}

int TravelNetwork::discover_all(const std::string& characterId) {
    const gamedata::TravelPlaces* places = m_world.options().travelPlaces;
    if (places == nullptr || !places->loaded() || !m_store.find_character(characterId)) {
        return -1;
    }
    int added = 0;
    for (const gamedata::TravelPlace& place : places->places()) {
        if (is_discovered(characterId, place.id)) {
            continue;
        }
        if (!mark(characterId, place.id, place.kind)) {
            return -1;
        }
        ++added;
    }
    return added;
}

std::vector<std::string> TravelNetwork::check_proximity(const std::string& characterId, const state::WorldPosition& position) {
    std::vector<std::string> found;
    const gamedata::TravelPlaces* places = m_world.options().travelPlaces;
    if (places == nullptr || !places->loaded()) {
        return found;
    }
    const double radius = m_world.solo_tuning().shrineDiscoveryRadius;
    std::vector<const gamedata::TravelPlace*> near;
    for (const gamedata::TravelPlace& place : places->places()) {
        if (distance_between(place.position, position) <= radius) {
            near.push_back(&place);
        }
    }
    if (near.empty()) {
        return found;
    }
    const std::vector<state::DiscoveredPlaceRow> known = m_store.list_discovered_places(characterId);
    for (const gamedata::TravelPlace* place : near) {
        const bool already = std::any_of(known.begin(), known.end(), [&](const state::DiscoveredPlaceRow& row) {
            return lower(row.placeId) == lower(place->id);
        });
        if (already) {
            continue;
        }
        if (mark(characterId, place->id, place->kind)) {
            found.push_back(place->id);
            log::write("travel: character %s discovered %s (%s, %s)", characterId.c_str(), place->id.c_str(),
                       place->kind.c_str(), place->name.c_str());
        }
    }
    return found;
}

void TravelNetwork::on_position(const std::string& characterId) {
    const Entity* entity = m_world.find_character(characterId);
    if (entity == nullptr || entity->space != kMainSpace || entity->life.dead) {
        return;
    }
    (void)check_proximity(characterId, entity->position);
}

void TravelNetwork::on_world_entry(const std::string& characterId) {
    const Entity* entity = m_world.find_character(characterId);
    const gamedata::TravelPlaces* places = m_world.options().travelPlaces;
    if (entity == nullptr || entity->space != kMainSpace || places == nullptr || !places->loaded()) {
        return;
    }
    (void)check_proximity(characterId, entity->position);
    if (!m_store.list_discovered_places(characterId).empty()) {
        return;
    }
    // A character with no discovered place gets the travel place nearest to where it enters (its starting settlement).
    const gamedata::TravelPlace* nearest = nullptr;
    double best = 0.0;
    for (const gamedata::TravelPlace& place : places->places()) {
        const double away = distance_between(place.position, entity->position);
        if (nearest == nullptr || away < best) {
            nearest = &place;
            best = away;
        }
    }
    if (nearest != nullptr && mark(characterId, nearest->id, nearest->kind)) {
        log::write("travel: character %s starts with %s (%s, %s) discovered, %.0f m away", characterId.c_str(),
                   nearest->id.c_str(), nearest->kind.c_str(), nearest->name.c_str(), best);
    }
}

TravelQuote TravelNetwork::quote(const std::string& characterId, const std::string& destination, bool ignoreOrigin) const {
    TravelQuote q;
    const SoloTuning& tuning = m_world.solo_tuning();
    q.azothCap = azoth_cap();
    q.multiplier = tuning.fastTravelCostMultiplier;
    const Entity* entity = m_world.find_character(characterId);
    if (entity == nullptr) {
        q.error = m_store.find_character(characterId) ? TravelNetworkError::notInWorld : TravelNetworkError::noCharacter;
        return q;
    }
    q.azoth = Skills::balance(entity->skills, kAzothCurrency);
    const gamedata::TravelPlaces* places = m_world.options().travelPlaces;
    if (places == nullptr || !places->loaded()) {
        q.error = TravelNetworkError::noPlaces;
        return q;
    }
    // 1. The destination exists.
    const gamedata::TravelPlace* place = places->find(destination);
    if (place == nullptr) {
        q.error = TravelNetworkError::unknownDestination;
        return q;
    }
    q.destination = place->id;
    q.destinationKind = place->kind;
    q.destinationName = place->name;
    q.destinationDiscovered = is_discovered(characterId, place->id);

    q.distance = distance_between(entity->position, place->position);
    q.load = static_cast<double>(m_world.inventory().encumbrance(*entity).current) / 10.0;
    q.baseCost = tuning.fastTravelBaseAzoth;
    q.distanceCost = tuning.fastTravelAzothPer100m * q.distance / 100.0;
    q.loadCost = tuning.fastTravelAzothPer10Load * q.load / 10.0;
    q.free = tuning.freeFastTravelAndRespec;
    if (q.free) {
        q.cost = 0;
    } else {
        const double raw = (q.baseCost + q.distanceCost + q.loadCost) * q.multiplier;
        q.cost = static_cast<std::uint64_t>(std::ceil(std::max(0.0, raw) - 1e-9));
    }

    q.originInSettlement = m_world.in_settlement(*entity);
    for (const gamedata::TravelPlace& shrine : places->places()) {
        if (shrine.kind == "shrine" && distance_between(shrine.position, entity->position) <= tuning.shrineDiscoveryRadius) {
            q.originNearShrine = true;
            q.originShrine = shrine.id;
            break;
        }
    }
    q.originOk = ignoreOrigin || q.originInSettlement || q.originNearShrine;
    q.alive = !entity->life.dead;
    q.inCombat = entity->life.foughtAt.has_value() && m_world.clock().now() >= *entity->life.foughtAt
                 && m_world.clock().now() - *entity->life.foughtAt < Health::kRestTime;

    // 2. The destination is discovered.
    if (tuning.requireDiscoveredDestination && !q.destinationDiscovered) {
        q.error = TravelNetworkError::notDiscovered;
        return q;
    }
    // 3. The origin is a sanctuary.
    if (!q.originOk) {
        q.error = TravelNetworkError::badOrigin;
        return q;
    }
    // 4. Alive and not in combat.
    if (!q.alive) {
        q.error = TravelNetworkError::dead;
        return q;
    }
    if (q.inCombat) {
        q.error = TravelNetworkError::inCombat;
        return q;
    }
    // 5. Enough Azoth.
    if (q.cost > q.azoth) {
        q.error = TravelNetworkError::notEnoughAzoth;
        return q;
    }
    return q;
}

FastTravelResult TravelNetwork::fast_travel(const std::string& characterId, const std::string& destination, bool ignoreOrigin) {
    FastTravelResult result;
    result.quote = quote(characterId, destination, ignoreOrigin);
    result.azothAfter = result.quote.azoth;
    if (!result.quote.ok()) {
        return result;
    }
    const gamedata::TravelPlaces* places = m_world.options().travelPlaces;
    const gamedata::TravelPlace* place = places->find(result.quote.destination);
    if (place == nullptr) {
        result.quote.error = TravelNetworkError::unknownDestination;
        return result;
    }
    const state::WorldPosition target = place->position;
    Skills& skills = m_world.skills();
    const std::uint64_t cost = result.quote.cost;
    if (cost > 0) {
        Skills::Plan pay = skills.plan_none(characterId);
        const ProgressError error = pay.ok() ? skills.add_balance(pay, kAzothCurrency, -static_cast<std::int64_t>(cost), 0) : pay.error;
        if (error != ProgressError::none || !skills.write(pay)) {
            result.quote.error = error == ProgressError::notEnoughBalance ? TravelNetworkError::notEnoughAzoth
                                                                          : TravelNetworkError::storeFailed;
            return result;
        }
        (void)skills.finish(pay, "the Azoth cost of a fast travel");
        result.azothSpent = cost;
    }
    const TravelResult travel = m_world.travel(characterId, target, TravelScreen::automatic);
    if (travel.error != TravelError::none) {
        if (cost > 0) {
            Skills::Plan refund = skills.plan_none(characterId);
            if (refund.ok() && skills.add_balance(refund, kAzothCurrency, static_cast<std::int64_t>(cost), azoth_cap()) == ProgressError::none
                && skills.write(refund)) {
                (void)skills.finish(refund, "the refund of a failed fast travel");
            }
            result.azothSpent = 0;
        }
        result.quote.error = TravelNetworkError::travelFailed;
        result.azothAfter = azoth(characterId);
        return result;
    }
    result.traveled = true;
    result.azothAfter = azoth(characterId);
    // Arriving at a place discovers it (and the places near it).
    (void)check_proximity(characterId, target);
    log::write("travel: character %s fast travels to %s (%s): %.0f m, load %.1f, %llu Azoth%s, balance %llu",
               characterId.c_str(), place->id.c_str(), place->kind.c_str(), result.quote.distance, result.quote.load,
               static_cast<unsigned long long>(cost), result.quote.free ? " (free)" : "",
               static_cast<unsigned long long>(result.azothAfter));
    return result;
}

} // namespace soulwarden::backend::world

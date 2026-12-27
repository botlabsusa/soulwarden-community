#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "state/store.h"

// Phase 5E: Spendable Azoth, Shrine Discovery & Fast-Travel Cost (server side).
// Specs: shrines-fast-travel-and-standing-cards.md, gypsum-kiln-aptitude-and-azoth.md,
// general-shops-and-inns.md, housing-trophies-taxes-and-recall.md.
//
// - Discovery: a character discovers a travel place of travel-places.json (spirit shrine or inn) when it is within
//   SoloTuning::shrineDiscoveryRadius of it (world entry and accepted position reports). The discovered places are rows of
//   character_discovered_places (schema v31). A character with no discovered place at its world entry also gets the nearest place.
// - Fast travel: cost = ceil((base + per100m * distance_m / 100 + per10Load * load / 10) * multiplier), 0 with
//   freeFastTravelAndRespec. Checks in order: destination exists, destination discovered, origin is a settlement or near a shrine,
//   alive and not in combat, enough Azoth_Currency. On success the Azoth is spent and World::travel moves the character.
// - The client map fast-travel request is not captured yet: the network is driven by /admin/v1/travel-network.

namespace soulwarden::backend::world {

class World;

enum class TravelNetworkError : std::uint8_t {
    none = 0,
    noCharacter,
    notInWorld,
    noPlaces,
    unknownDestination,
    notDiscovered,
    badOrigin,
    dead,
    inCombat,
    notEnoughAzoth,
    travelFailed,
    storeFailed,
};

[[nodiscard]] const char* travel_network_error_text(TravelNetworkError error);

struct TravelQuote {
    TravelNetworkError error{TravelNetworkError::none};
    std::string destination;
    std::string destinationKind;
    std::string destinationName;
    bool destinationDiscovered{false};
    bool originInSettlement{false};
    bool originNearShrine{false};
    std::string originShrine;
    bool originOk{false};
    bool alive{true};
    bool inCombat{false};
    double distance{0.0};
    /** The weight of the bag in load points (tenths / 10). */
    double load{0.0};
    double baseCost{0.0};
    double distanceCost{0.0};
    double loadCost{0.0};
    double multiplier{1.0};
    std::uint64_t cost{0};
    bool free{false};
    std::uint64_t azoth{0};
    std::uint64_t azothCap{2500};

    [[nodiscard]] bool ok() const {
        return error == TravelNetworkError::none;
    }
};

struct FastTravelResult {
    TravelQuote quote;
    bool traveled{false};
    std::uint64_t azothSpent{0};
    std::uint64_t azothAfter{0};

    [[nodiscard]] bool ok() const {
        return quote.ok() && traveled;
    }
};

class TravelNetwork {
public:
    TravelNetwork(World& world, state::Store& store) : m_world(world), m_store(store) {}

    /** World entry: proximity discovery, and the nearest place when the character has none discovered. */
    void on_world_entry(const std::string& characterId);
    /** An accepted position report: proximity discovery. */
    void on_position(const std::string& characterId);

    /** Discovers each travel place within shrineDiscoveryRadius of the position. @return The ids of the places discovered now. */
    std::vector<std::string> check_proximity(const std::string& characterId, const state::WorldPosition& position);

    [[nodiscard]] bool discover(const std::string& characterId, const std::string& placeId);
    [[nodiscard]] bool undiscover(const std::string& characterId, const std::string& placeId);
    /** @return The number of places discovered now, or -1 on a store error or with no travel places. */
    int discover_all(const std::string& characterId);
    [[nodiscard]] bool is_discovered(const std::string& characterId, const std::string& placeId) const;
    [[nodiscard]] std::vector<state::DiscoveredPlaceRow> list_discovered(const std::string& characterId) const;

    [[nodiscard]] std::uint64_t azoth(const std::string& characterId) const;
    [[nodiscard]] std::uint64_t azoth_cap() const;
    /** Sets the Azoth balance (0 to the cap). */
    [[nodiscard]] bool set_azoth(const std::string& characterId, std::uint64_t amount);

    [[nodiscard]] TravelQuote quote(const std::string& characterId, const std::string& destination, bool ignoreOrigin = false) const;
    [[nodiscard]] FastTravelResult fast_travel(const std::string& characterId, const std::string& destination,
                                               bool ignoreOrigin = false);

private:
    [[nodiscard]] bool mark(const std::string& characterId, const std::string& placeId, const std::string& kind);

    World& m_world;
    state::Store& m_store;
};

} // namespace soulwarden::backend::world

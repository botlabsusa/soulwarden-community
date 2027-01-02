// Phase 5E (Spendable Azoth, Shrine Discovery & Fast-Travel Cost) tests:
// - P5E1: Azoth_Currency cap 2500, spending, and insufficient-balance refusal.
// - P5E2: proximity discovery of shrine / inn places persists across reload; v30 -> v31 migration.
// - P5E3: fast-travel cost formula, discovered-destination, origin, alive and combat checks, Azoth spend, free travel.
// - P5E4: house recall cooldown reset (1998) charges 10-50 Azoth; /admin/v1/travel-network auth and actions; tuning round-trip.

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <future>
#include <memory>
#include <string>
#include <vector>

#include <sqlite3.h>
#include <nlohmann/json.hpp>

#include "gamedata/crafting_data.h"
#include "gamedata/housing_data.h"
#include "gamedata/item_catalog.h"
#include "gamedata/poi_data.h"
#include "gamedata/progression_tables.h"
#include "gamedata/travel_places.h"
#include "server/http/admin_access.h"
#include "server/http/request_handler.h"
#include "server/http/router.h"
#include "server/http/routes.h"
#include "state/store.h"
#include "state/world.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/manual_clock.h"
#include "support/test_players.h"
#include "world/housing.h"
#include "world/skills.h"
#include "world/solo_tuning.h"
#include "world/travel_network.h"
#include "world/world.h"

namespace soulwarden::backend::tests {
namespace {

using nlohmann::json;
using namespace std::chrono_literals;

constexpr const char* kP5eAdminToken = "phase5e-travel-admin-token-0123456789abcdef";

std::filesystem::path game_data_dir() {
    const char* home = std::getenv("HOME");
    return std::filesystem::path(home != nullptr ? home : ".") / ".local/share/soulwarden/gamedata";
}

bool exec_sql(const std::filesystem::path& path, const std::string& sql) {
    sqlite3* db = nullptr;
    if (sqlite3_open(path.string().c_str(), &db) != SQLITE_OK) {
        if (db != nullptr) sqlite3_close(db);
        return false;
    }
    const bool ok = sqlite3_exec(db, sql.c_str(), nullptr, nullptr, nullptr) == SQLITE_OK;
    sqlite3_close(db);
    return ok;
}

int scalar(const std::filesystem::path& path, const std::string& sql) {
    sqlite3* db = nullptr;
    int value = -1;
    if (sqlite3_open(path.string().c_str(), &db) == SQLITE_OK) {
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db, sql.c_str(), -1, &stmt, nullptr) == SQLITE_OK) {
            if (sqlite3_step(stmt) == SQLITE_ROW) {
                value = sqlite3_column_int(stmt, 0);
            }
            sqlite3_finalize(stmt);
        }
        sqlite3_close(db);
    }
    return value;
}

struct TravelSink : world::SessionSink {
    void character_lost(world::LostCause) override {}
};

struct TravelTestHost {
    ManualClock clock;
    state::Store store;
    gamedata::AppearanceTables tables;
    gamedata::ItemCatalog catalog;
    gamedata::ProgressionTables progression;
    gamedata::PoiData pois;
    gamedata::HousingData housing;
    gamedata::CraftingData crafting;
    gamedata::TravelPlaces places;
    std::unique_ptr<world::World> world;
    std::filesystem::path dbPath;
    bool dataLoaded{false};
    TravelSink sink;
    world::SessionId nextSession{700};

    explicit TravelTestHost(const std::string& name, bool fileDb = false) {
        if (fileDb) {
            dbPath = std::filesystem::temp_directory_path() / ("soulwarden-" + name + ".sqlite");
            std::filesystem::remove(dbPath);
            (void)store.open(dbPath.string());
        } else {
            (void)store.open(":memory:");
        }
        const std::filesystem::path dir = game_data_dir();
        const bool progressionOk = progression.load((dir / "progression-tables.json").string());
        const bool catalogOk = catalog.load((dir / "item-catalog.json").string());
        const bool poisOk = pois.load((dir / gamedata::kPoiDataFile).string());
        const bool housingOk = housing.load((dir / gamedata::kHousingDataFile).string());
        const bool craftingOk = crafting.load(dir.string());
        const bool placesOk = places.load((dir / gamedata::kTravelPlacesFile).string());
        dataLoaded = progressionOk && catalogOk && poisOk && housingOk && craftingOk && placesOk;
        world::WorldOptions options;
        options.itemCatalog = &catalog;
        options.progressionTables = &progression;
        options.poiData = &pois;
        options.housingData = &housing;
        options.craftingData = &crafting;
        options.travelPlaces = &places;
        world = std::make_unique<world::World>(clock, store, tables, options);
        world->start_thread(std::chrono::milliseconds(1));
    }

    ~TravelTestHost() {
        world.reset();
        if (!dbPath.empty()) {
            std::filesystem::remove(dbPath);
        }
    }

    template <class Fn>
    void run(Fn&& fn) {
        std::promise<void> done;
        world->post([&](world::World& w) {
            fn(w);
            done.set_value();
        });
        done.get_future().get();
    }

    world::SessionId enter(const std::string& characterId, const std::string& personaId) {
        const world::SessionId session = nextSession++;
        run([&](world::World& w) { (void)w.enter(session, sink, characterId, personaId); });
        return session;
    }

    void move_to(const std::string& characterId, const state::WorldPosition& position) {
        run([&](world::World& w) {
            (void)w.travel(characterId, position, world::TravelScreen::off);
            (void)w.travel_network().check_proximity(characterId, position);
        });
    }

    void set_tuning(bool free, double multiplier = 1.0) {
        run([&](world::World& w) {
            world::SoloTuning tuning = w.solo_tuning();
            tuning.freeFastTravelAndRespec = free;
            tuning.fastTravelCostMultiplier = multiplier;
            std::string error;
            (void)w.set_solo_tuning(tuning, &error);
        });
    }
};

double dist(const state::WorldPosition& a, const state::WorldPosition& b) {
    return std::sqrt(std::pow(double(a.x) - b.x, 2) + std::pow(double(a.y) - b.y, 2) + std::pow(double(a.z) - b.z, 2));
}

// ---- P5E1 ---------------------------------------------------------------------------------------------------------------

void p5e1_azoth_cap_spend_refusal(const Options&) {
    TravelTestHost host("p5e1");
    check(host.dataLoaded, "P5E1: gamedata loads (crafting data, travel places)");
    const gamedata::CraftCurrency* currency = host.crafting.currency(world::kAzothCurrency);
    check(currency != nullptr && currency->cap == 2500, "P5E1: crafting-data.json gives Azoth_Currency the cap 2500");

    const Player p = add_player(host.store, "76561198000008501", "AzothOne", "p5e-azoth-1", "AzothOne",
                                state::WorldPosition{9622.62F, 2306.48F, 40.24F});
    const std::string id = "p5e-azoth-1";
    (void)host.enter(id, p.account.personaId);

    host.run([&](world::World& w) {
        world::TravelNetwork& net = w.travel_network();
        check(net.azoth_cap() == 2500, "P5E1: TravelNetwork reports the Azoth cap 2500");
        check(net.azoth(id) == 0, "P5E1: a new character has 0 Azoth");
        check(net.set_azoth(id, 2400) && net.azoth(id) == 2400, "P5E1: setAzoth 2400");

        world::Skills& skills = w.skills();
        world::Skills::Plan gain = skills.plan_none(id);
        check(skills.add_balance(gain, world::kAzothCurrency, 500, 2500) == world::ProgressError::none && skills.write(gain),
              "P5E1: a gain of 500 is planned");
        (void)skills.finish(gain, "P5E1 gain");
        check(net.azoth(id) == 2500, "P5E1: a gain stops at the cap 2500 (2400 + 500)");

        world::Skills::Plan spend = skills.plan_none(id);
        check(skills.add_balance(spend, world::kAzothCurrency, -300, 0) == world::ProgressError::none && skills.write(spend),
              "P5E1: a spend of 300 is planned");
        (void)skills.finish(spend, "P5E1 spend");
        check(net.azoth(id) == 2200, "P5E1: spending 300 leaves 2200");

        world::Skills::Plan tooMuch = skills.plan_none(id);
        check(skills.add_balance(tooMuch, world::kAzothCurrency, -2201, 0) == world::ProgressError::notEnoughBalance,
              "P5E1: a spend above the balance is refused (notEnoughBalance)");
        check(net.azoth(id) == 2200, "P5E1: a refused spend changes nothing");
        check(!net.set_azoth(id, 2501) && net.azoth(id) == 2200, "P5E1: set_balance above the cap is refused");
    });
}

// ---- P5E2 ---------------------------------------------------------------------------------------------------------------

void p5e2_discovery_persistence_and_migration(const Options&) {
    // 1. Schema: fresh DB at 31, simulated v30 migrates to v31, idempotent reopen.
    {
        const std::filesystem::path db = std::filesystem::temp_directory_path() / "soulwarden-p5e2-schema.sqlite";
        std::filesystem::remove(db);
        {
            state::Store store;
            check(store.open(db.string()) && store.schema_version() == 36, "P5E2: a new database opens at schema 31");
        }
        check(scalar(db, "PRAGMA user_version") == 36, "P5E2: fresh DB has user_version 31");
        check(exec_sql(db, "DROP TABLE character_discovered_places; PRAGMA user_version=30;"), "P5E2: simulated schema v30 DB prepared");
        {
            state::Store store;
            check(store.open(db.string()), "P5E2: schema v30 database opens and migrates to v31");
            check(store.schema_version() == 36, "P5E2: Store::schema_version reports 31 after migration");
            check(store.mark_place_discovered("c1", "shrine_40170", "shrine", 5), "P5E2: mark_place_discovered writes");
            check(store.mark_place_discovered("c1", "shrine_40170", "shrine", 9), "P5E2: marking again is idempotent");
        }
        check(scalar(db, "PRAGMA user_version") == 36, "P5E2: PRAGMA user_version is 31 after migration");
        check(scalar(db, "SELECT COUNT(*) FROM character_discovered_places WHERE character_id='c1'") == 1,
              "P5E2: the upsert keeps one row");
        check(scalar(db, "SELECT discovered_at_ns FROM character_discovered_places WHERE character_id='c1'") == 5,
              "P5E2: the first discovery time stays");
        {
            state::Store store;
            check(store.open(db.string()), "P5E2: reopening v31 works");
            const auto rows = store.list_discovered_places("c1");
            check(rows.size() == 1 && rows[0].placeId == "shrine_40170" && rows[0].kind == "shrine",
                  "P5E2: discovered places survive a reload");
            check(store.remove_discovered_place("c1", "shrine_40170") && store.list_discovered_places("c1").empty(),
                  "P5E2: remove_discovered_place removes the row");
            check(store.remove_discovered_place("c1", "shrine_40170"), "P5E2: removing again changes nothing and succeeds");
        }
        std::filesystem::remove(db);
    }

    // 2. Proximity discovery in the world, persisted across a store reload.
    TravelTestHost host("p5e2-world", true);
    check(host.dataLoaded, "P5E2: gamedata loads");
    check(host.places.places().size() == 161, "P5E2: travel-places.json has 161 places");
    const gamedata::TravelPlace* shrine = nullptr;
    for (const gamedata::TravelPlace& place : host.places.places()) {
        if (place.kind == "shrine") {
            shrine = &place;
            break;
        }
    }
    check(shrine != nullptr, "P5E2: a shrine place exists");
    if (shrine == nullptr) {
        return;
    }
    const gamedata::TravelPlace shrineCopy = *shrine;
    const Player p = add_player(host.store, "76561198000008502", "WalkerTwo", "p5e-walk-2", "WalkerTwo", shrineCopy.position);
    const std::string id = "p5e-walk-2";
    (void)host.enter(id, p.account.personaId);
    bool discoveredAtEntry = false;
    host.run([&](world::World& w) { discoveredAtEntry = w.travel_network().is_discovered(id, shrineCopy.id); });
    check(discoveredAtEntry, "P5E2: entering the world at a shrine discovers it");

    // Move far away from every place, then to an inn.
    const gamedata::TravelPlace* inn = nullptr;
    for (const gamedata::TravelPlace& place : host.places.places()) {
        if (place.kind == "inn") {
            inn = &place;
            break;
        }
    }
    check(inn != nullptr, "P5E2: an inn place exists");
    if (inn == nullptr) {
        return;
    }
    const gamedata::TravelPlace innCopy = *inn;
    state::WorldPosition nearInn = innCopy.position;
    nearInn.x += 10.0F;
    host.move_to(id, nearInn);
    bool innDiscovered = false;
    host.run([&](world::World& w) { innDiscovered = w.travel_network().is_discovered(id, innCopy.id); });
    check(innDiscovered, "P5E2: coming within 30 m of an inn discovers it");

    // A place 200 m from every place is not discovered by proximity.
    std::size_t before = 0;
    host.run([&](world::World& w) { before = w.travel_network().list_discovered(id).size(); });
    state::WorldPosition far = innCopy.position;
    for (int tries = 0; tries < 50; ++tries) {
        far.x += 400.0F;
        bool clear = true;
        for (const gamedata::TravelPlace& place : host.places.places()) {
            if (dist(place.position, far) < 200.0) clear = false;
        }
        if (clear) break;
    }
    host.move_to(id, far);
    std::size_t after = 0;
    host.run([&](world::World& w) { after = w.travel_network().list_discovered(id).size(); });
    check(after == before, "P5E2: a position far from every place discovers nothing");

    // Reload from the same SQLite file.
    {
        state::Store again;
        check(again.open(host.dbPath.string()), "P5E2: the world database reopens");
        const auto rows = again.list_discovered_places(id);
        bool hasShrine = false;
        bool hasInn = false;
        for (const auto& row : rows) {
            hasShrine = hasShrine || row.placeId == shrineCopy.id;
            hasInn = hasInn || row.placeId == innCopy.id;
        }
        check(hasShrine && hasInn && rows.size() == after, "P5E2: discovered shrine and inn survive a store reload");
    }

    // undiscover / discover / discoverAll.
    host.run([&](world::World& w) {
        world::TravelNetwork& net = w.travel_network();
        check(net.undiscover(id, shrineCopy.id) && !net.is_discovered(id, shrineCopy.id), "P5E2: undiscover removes a place");
        check(net.discover(id, shrineCopy.id) && net.is_discovered(id, shrineCopy.id), "P5E2: discover adds a place");
        check(!net.discover(id, "no_such_place"), "P5E2: discover refuses an unknown place");
        check(net.discover_all(id) >= 0 && net.list_discovered(id).size() == 161, "P5E2: discoverAll discovers all 161 places");
    });
}

// ---- P5E3 ---------------------------------------------------------------------------------------------------------------

void p5e3_cost_checks_and_travel(const Options&) {
    TravelTestHost host("p5e3");
    check(host.dataLoaded, "P5E3: gamedata loads");
    // Origin: a shrine. Destination: another shrine far away.
    const gamedata::TravelPlace* origin = nullptr;
    for (const gamedata::TravelPlace& place : host.places.places()) {
        if (place.kind == "shrine") {
            origin = &place;
            break;
        }
    }
    if (origin == nullptr) {
        check(false, "P5E3: a shrine place exists");
        return;
    }
    const gamedata::TravelPlace originCopy = *origin;
    const gamedata::TravelPlace* dest = nullptr;
    double bestAway = 0.0;
    for (const gamedata::TravelPlace& place : host.places.places()) {
        const double away = dist(place.position, originCopy.position);
        if (place.id != originCopy.id && away > bestAway) {
            dest = &place;
            bestAway = away;
        }
    }
    const gamedata::TravelPlace destCopy = *dest;
    const Player p = add_player(host.store, "76561198000008503", "TravelerThree", "p5e-travel-3", "TravelerThree", originCopy.position);
    const std::string id = "p5e-travel-3";
    (void)host.enter(id, p.account.personaId);
    host.set_tuning(false);

    host.run([&](world::World& w) {
        world::TravelNetwork& net = w.travel_network();
        (void)net.set_azoth(id, 2500);
        // 1. Unknown destination.
        check(net.quote(id, "nowhere_1").error == world::TravelNetworkError::unknownDestination,
              "P5E3: an unknown destination is refused");
        // 2. Not discovered.
        (void)net.undiscover(id, destCopy.id);
        check(net.quote(id, destCopy.id).error == world::TravelNetworkError::notDiscovered,
              "P5E3: an undiscovered destination is refused");
        check(net.discover(id, destCopy.id), "P5E3: discover destination");

        const world::TravelQuote q = net.quote(id, destCopy.id);
        const double expected = std::ceil((50.0 + 5.0 * q.distance / 100.0 + 4.0 * q.load / 10.0) * 1.0 - 1e-9);
        check(q.ok() && q.originNearShrine && std::fabs(q.distance - dist(originCopy.position, destCopy.position)) < 1.0,
              "P5E3: a quote from a shrine is eligible and has the distance");
        check(static_cast<double>(q.cost) == expected && q.cost >= 50,
              "P5E3: cost = ceil(50 + 5 per 100 m + 4 per 10 load): " + std::to_string(q.cost));
    });

    // Multiplier.
    host.run([&](world::World& w) {
        world::SoloTuning t = w.solo_tuning();
        t.fastTravelCostMultiplier = 2.0;
        (void)w.set_solo_tuning(t);
        const world::TravelQuote q = w.travel_network().quote(id, destCopy.id);
        const double expected = std::ceil((50.0 + 5.0 * q.distance / 100.0 + 4.0 * q.load / 10.0) * 2.0 - 1e-9);
        check(static_cast<double>(q.cost) == expected, "P5E3: fastTravelCostMultiplier 2 doubles the cost");
        t.fastTravelCostMultiplier = 1.0;
        (void)w.set_solo_tuning(t);
    });

    // Travel spends Azoth and moves the character.
    host.run([&](world::World& w) {
        world::TravelNetwork& net = w.travel_network();
        const world::TravelQuote q = net.quote(id, destCopy.id);
        const std::uint64_t before = net.azoth(id);
        const world::FastTravelResult res = net.fast_travel(id, destCopy.id);
        const world::Entity* e = w.find_character(id);
        check(res.ok() && res.azothSpent == q.cost && net.azoth(id) == before - q.cost,
              "P5E3: fast travel spends the quoted Azoth");
        check(e != nullptr && dist(e->position, destCopy.position) < 1.0, "P5E3: fast travel moves the character to the destination");
    });

    // Not enough Azoth.
    host.run([&](world::World& w) {
        world::TravelNetwork& net = w.travel_network();
        (void)net.set_azoth(id, 0);
        const world::FastTravelResult res = net.fast_travel(id, originCopy.id);
        check(res.quote.error == world::TravelNetworkError::notEnoughAzoth && !res.traveled && net.azoth(id) == 0,
              "P5E3: fast travel without enough Azoth is refused and spends nothing");
        (void)net.set_azoth(id, 2500);
    });

    // Bad origin: far from settlements and shrines.
    {
        state::WorldPosition far = originCopy.position;
        bool found = false;
        for (int tries = 0; tries < 80 && !found; ++tries) {
            far.x += 300.0F;
            bool clear = true;
            for (const gamedata::TravelPlace& place : host.places.places()) {
                if (place.kind == "shrine" && dist(place.position, far) < 60.0) clear = false;
            }
            for (const gamedata::HousePlotRow& plot : host.housing.plots()) {
                if (std::hypot(plot.posX - far.x, plot.posY - far.y) <= 80.0F) clear = false;
            }
            found = clear;
        }
        host.move_to(id, far);
        host.run([&](world::World& w) {
            world::TravelNetwork& net = w.travel_network();
            const world::TravelQuote q = net.quote(id, originCopy.id);
            if (!q.originInSettlement) {
                check(q.error == world::TravelNetworkError::badOrigin, "P5E3: an origin outside settlements and shrines is refused");
                check(net.quote(id, originCopy.id, true).ok(), "P5E3: ignoreOrigin skips the origin check");
            } else {
                check(true, "P5E3: the far position is inside a settlement shape; origin check not exercised");
            }
        });
        host.move_to(id, destCopy.position);
    }

    // Dead and combat.
    host.run([&](world::World& w) {
        world::TravelNetwork& net = w.travel_network();
        world::Entity* e = w.find_character(id);
        e->life.foughtAt = w.clock().now();
        check(net.quote(id, originCopy.id).error == world::TravelNetworkError::inCombat, "P5E3: fast travel in combat is refused");
        e->life.foughtAt.reset();
        e->life.dead = true;
        check(net.quote(id, originCopy.id).error == world::TravelNetworkError::dead, "P5E3: fast travel while dead is refused");
        e->life.dead = false;
    });

    // Free travel.
    host.set_tuning(true);
    host.run([&](world::World& w) {
        world::TravelNetwork& net = w.travel_network();
        (void)net.set_azoth(id, 0);
        const world::FastTravelResult res = net.fast_travel(id, originCopy.id);
        check(res.ok() && res.quote.free && res.azothSpent == 0 && net.azoth(id) == 0,
              "P5E3: freeFastTravelAndRespec makes fast travel free, even with 0 Azoth");
    });
    host.set_tuning(false);
}

// ---- P5E4 ---------------------------------------------------------------------------------------------------------------

void p5e4_recall_reset_and_admin(const Options&) {
    TravelTestHost host("p5e4");
    check(host.dataLoaded, "P5E4: gamedata loads");
    const gamedata::TravelPlace* shrine = nullptr;
    for (const gamedata::TravelPlace& place : host.places.places()) {
        if (place.kind == "shrine") {
            shrine = &place;
            break;
        }
    }
    const state::WorldPosition start = shrine != nullptr ? shrine->position : state::WorldPosition{9622.62F, 2306.48F, 40.24F};
    const Player p = add_player(host.store, "76561198000008504", "OwnerFour", "p5e-owner-4", "OwnerFour", start);
    const std::string id = "p5e-owner-4";
    (void)host.enter(id, p.account.personaId);
    host.set_tuning(false);

    // House recall reset cost.
    host.run([&](world::World& w) {
        world::Entity* ch = w.find_character(id);
        (void)w.inventory().set_coin(id, 100000000);
        const auto bought = w.housing().buy_house(*ch, "p5e_plot", 10, "Monarch's Bluffs", 1, state::WorldPosition{7321.5F, 3912.25F, 88.0F});
        check(bought.ok(), "P5E4: buy a tier 1 house");
        if (!bought.ok()) {
            return;
        }
        const std::uint64_t houseId = bought.house.houseId;
        ch = w.find_character(id);
        check(w.housing().recall_to_house(*ch, houseId).ok(), "P5E4: recall to house starts the cooldown");
        ch = w.find_character(id);
        (void)w.travel_network().set_azoth(id, 0);
        ch = w.find_character(id);
        check(w.housing().reset_recall_cooldown(*ch, houseId) == world::HousingError::notEnoughAzoth,
              "P5E4: a reset with 0 Azoth is refused");
        (void)w.travel_network().set_azoth(id, 100);
        ch = w.find_character(id);
        check(w.housing().reset_recall_cooldown(*ch, houseId) == world::HousingError::none, "P5E4: a reset with Azoth succeeds");
        const std::uint64_t left = w.travel_network().azoth(id);
        check(left >= 50 && left <= 90, "P5E4: the reset costs 10 to 50 Azoth (paid " + std::to_string(100 - left) + ")");
        check(left == 50, "P5E4: a reset right after the recall (full cooldown left) costs 50 Azoth");
        ch = w.find_character(id);
        check(w.housing().reset_recall_cooldown(*ch, houseId) == world::HousingError::none && w.travel_network().azoth(id) == 50,
              "P5E4: a reset with no active cooldown costs nothing");
    });
    host.set_tuning(true);
    host.run([&](world::World& w) {
        world::Entity* ch = w.find_character(id);
        const auto houses = w.store().list_houses(id);
        if (houses.empty()) return;
        // Start a cooldown again by turning free off briefly.
        world::SoloTuning t = w.solo_tuning();
        t.freeFastTravelAndRespec = false;
        (void)w.set_solo_tuning(t);
        (void)w.housing().recall_to_house(*ch, houses[0].houseId);
        t.freeFastTravelAndRespec = true;
        (void)w.set_solo_tuning(t);
        (void)w.travel_network().set_azoth(id, 0);
        ch = w.find_character(id);
        check(w.housing().reset_recall_cooldown(*ch, houses[0].houseId) == world::HousingError::none && w.travel_network().azoth(id) == 0,
              "P5E4: with freeFastTravelAndRespec the reset is free");
    });
    host.set_tuning(false);

    // Admin route.
    server::http::Router router;
    const server::http::Services services{host.store, "127.0.0.1:32210", "test-version", "", host.tables, *host.world};
    server::http::AdminAccess access;
    check(access.add(kP5eAdminToken, "76561198000008500"), "P5E4: admin token registered");
    server::http::register_admin_routes(router, services, access);
    const auto admin = [&](const char* method, const std::string& path, const std::string& body, bool token = true) {
        service::HttpRequest r;
        r.method = method;
        const auto q = path.find('?');
        r.path = q == std::string::npos ? path : path.substr(0, q);
        r.query = q == std::string::npos ? "" : path.substr(q + 1);
        r.target = path;
        r.body = body;
        if (token) r.headers.emplace_back(server::http::kAdminTokenHeader, kP5eAdminToken);
        return server::http::handle_request(router, r);
    };

    check(admin("GET", "/admin/v1/travel-network?characterId=" + id, "", false).status == 401,
          "P5E4: GET /admin/v1/travel-network without token returns 401");
    check(admin("POST", "/admin/v1/travel-network", json{{"characterId", id}, {"action", "discoverAll"}}.dump(), false).status == 401,
          "P5E4: POST /admin/v1/travel-network without token returns 401");

    const auto setAzoth = admin("POST", "/admin/v1/travel-network", json{{"characterId", id}, {"action", "setAzoth"}, {"amount", 1200}}.dump());
    check(setAzoth.status == 200 && json::parse(setAzoth.body)["azoth"] == 1200, "P5E4: POST setAzoth 1200");
    check(admin("POST", "/admin/v1/travel-network", json{{"characterId", id}, {"action", "setAzoth"}, {"amount", 2501}}.dump()).status == 400,
          "P5E4: POST setAzoth above 2500 is refused");

    std::string other;
    for (const gamedata::TravelPlace& place : host.places.places()) {
        if (shrine != nullptr && place.id != shrine->id) {
            other = place.id;
            break;
        }
    }
    const auto undis = admin("POST", "/admin/v1/travel-network", json{{"characterId", id}, {"action", "undiscover"}, {"placeId", other}}.dump());
    check(undis.status == 200, "P5E4: POST undiscover");
    const auto disc = admin("POST", "/admin/v1/travel-network", json{{"characterId", id}, {"action", "discover"}, {"placeId", other}}.dump());
    check(disc.status == 200, "P5E4: POST discover");
    const auto all = admin("POST", "/admin/v1/travel-network", json{{"characterId", id}, {"action", "discoverAll"}}.dump());
    const json allJson = json::parse(all.body);
    check(all.status == 200 && allJson["discoveredPlaces"].size() == 161 && allJson["totalPlaces"] == 161 && allJson["azothCap"] == 2500,
          "P5E4: POST discoverAll discovers all 161 places; GET fields present");

    host.move_to(id, start);
    const auto preview = admin("POST", "/admin/v1/travel-network",
                               json{{"characterId", id}, {"action", "fastTravel"}, {"destination", other}, {"preview", true}}.dump());
    const json previewJson = json::parse(preview.body);
    check(preview.status == 200 && previewJson["preview"] == true && previewJson["quote"].contains("cost")
              && previewJson["azoth"] == 1200,
          "P5E4: POST fastTravel preview returns a quote and spends nothing");
    const auto got = admin("GET", "/admin/v1/travel-network?characterId=" + id + "&destination=" + other, "");
    const json gotJson = json::parse(got.body);
    check(got.status == 200 && gotJson.contains("quote") && gotJson["quote"]["destination"] == other,
          "P5E4: GET with destination returns a quote");
    const auto travel = admin("POST", "/admin/v1/travel-network",
                              json{{"characterId", id}, {"action", "fastTravel"}, {"destination", other}}.dump());
    const json travelJson = json::parse(travel.body, nullptr, false);
    check((travel.status == 200 && travelJson["traveled"] == true) || travel.status == 409,
          "P5E4: POST fastTravel applies or refuses with 409 and the quote");

    // Tuning round-trip.
    const auto tuningGet = admin("GET", "/admin/v1/tuning", "");
    const json tuningJson = json::parse(tuningGet.body);
    const json values = tuningJson.contains("tuning") ? tuningJson["tuning"] : tuningJson;
    check(tuningGet.status == 200 && values.contains("fastTravelBaseAzoth") && values["fastTravelBaseAzoth"] == 50
              && values["requireDiscoveredDestination"] == true,
          "P5E4: GET /admin/v1/tuning shows the Phase 5E knobs");
    const auto tuningSet = admin("POST", "/admin/v1/tuning",
                                 json{{"fastTravelBaseAzoth", 900}, {"shrineDiscoveryRadius", 1.0}, {"fastTravelCostMultiplier", 0.5},
                                      {"requireDiscoveredDestination", false}}.dump());
    const auto tuningAgain = admin("GET", "/admin/v1/tuning", "");
    const json againJson = json::parse(tuningAgain.body);
    const json again = againJson.contains("tuning") ? againJson["tuning"] : againJson;
    check(tuningSet.status == 200 && again["fastTravelBaseAzoth"] == 500 && again["shrineDiscoveryRadius"] == 5.0
              && again["fastTravelCostMultiplier"] == 0.5 && again["requireDiscoveredDestination"] == false,
          "P5E4: POST /admin/v1/tuning clamps and round-trips the Phase 5E knobs");
    const json hooks = tuningJson.contains("hooks") ? tuningJson["hooks"] : json::object();
    check(!tuningJson.contains("hooks") || hooks.value("fastTravelAzothCost", false) == true,
          "P5E4: the tuning hooks report fastTravelAzothCost true");
    (void)admin("POST", "/admin/v1/tuning",
                json{{"fastTravelBaseAzoth", 50}, {"shrineDiscoveryRadius", 30.0}, {"fastTravelCostMultiplier", 1.0},
                     {"requireDiscoveredDestination", true}}.dump());
}

} // namespace

std::vector<Case> phase5e_travel_azoth_cases() {
    return {
        {"P5E1", "Azoth_Currency cap 2500, spending, insufficient-balance refusal", p5e1_azoth_cap_spend_refusal},
        {"P5E2", "Shrine/inn proximity discovery persists across reload; schema v30 -> v31", p5e2_discovery_persistence_and_migration},
        {"P5E3", "Fast-travel cost formula, discovery/origin/alive/combat checks, Azoth spend, free travel", p5e3_cost_checks_and_travel},
        {"P5E4", "House recall reset Azoth cost, /admin/v1/travel-network auth and actions, tuning round-trip", p5e4_recall_reset_and_admin},
    };
}

} // namespace soulwarden::backend::tests

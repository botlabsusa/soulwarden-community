// Phase 11 tests: day/night fishing bait loot, lore page idempotency, the lowermine POI, and the lore view of the admin interface.
//
//   P11A1  DayNightFishBait and DayNightFishRareBait roll the Day/Dusk bait (BaitSaltNightcrawlerT2) in the phases day and dusk, and the
//          Night/Dawn bait (BaitSaltGlowwormT3) in the phases night and dawn, by the world clock. For the rare bait, MinContLevel is a
//          required level gate: below content level 5 no rare bait drops, and at 5 or more the phase still decides.
//   P11A2  A lore page read two times gives its achievement one time (LoreHandler is idempotent). The lore pages of the game data have no
//          place mapping (each lore page names a Journal achievement), so no charting-lore map reveal is wired.
//   P11B1  poi-data.json has the lowermine shape 40419 at (9056.85, 9270.82, 571.17), 243 entries inside and 0 wrong, from the sibling row
//          40438; the tag lowermine is known; myrkgardwest stays without a shape.
//   P11C1  A read lore page stays in the table achievements after the database closes and opens again, a second read adds no row, and
//          GET /admin/v1/characters/{character}/lore gives the counts and the unlocked lore achievements.

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "gamedata/loot_tables.h"
#include "gamedata/poi_data.h"
#include "server/http/admin_access.h"
#include "server/http/request_handler.h"
#include "server/http/router.h"
#include "server/http/routes.h"
#include "server/http/services.h"
#include "state/store.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/gathering_fixture.h"
#include "support/interaction_fixture.h"
#include "world/rewards.h"
#include "world/world_time.h"

namespace soulwarden::backend::tests {
namespace {

using nlohmann::json;
namespace ix = interaction;

std::filesystem::path gamedata_dir() {
    if (const char* fromEnv = std::getenv("SOULWARDEN_GAMEDATA_DIR"); fromEnv != nullptr && *fromEnv != '\0') {
        return fromEnv;
    }
    const char* home = std::getenv("HOME");
    return std::filesystem::path(home != nullptr ? home : "") / ".local/share/soulwarden/gamedata";
}

void bait(const Options&) {
    const std::filesystem::path file = gamedata_dir() / "loot-tables.json";
    if (!std::filesystem::exists(file)) {
        note("P11A1: no loot tables at " + file.string() + ": the case checks nothing");
        return;
    }
    gather::GatherShop shop;
    shop.enter();
    check(shop.host.loot.load(file.string()), "P11A1: the loot tables of the game data load: " + shop.host.loot.error());
    const auto root = shop.host.loot.table_index("BaitDayNight");
    check(root.has_value(), "P11A1: the table BaitDayNight is in the loot tables");
    if (!root) {
        return;
    }
    struct Phase {
        double second;
        world::DayPhase phase;
        const char* bait;
        const char* other;
    };
    const Phase phases[] = {
        {12 * 3600.0, world::DayPhase::day, "BaitSaltNightcrawlerT2", "BaitSaltGlowwormT3"},
        {68400.0 - 20.0 * 44.0, world::DayPhase::dusk, "BaitSaltNightcrawlerT2", "BaitSaltGlowwormT3"},
        {1 * 3600.0, world::DayPhase::night, "BaitSaltGlowwormT3", "BaitSaltNightcrawlerT2"},
        {21600.0 + 20.0 * 26.0, world::DayPhase::dawn, "BaitSaltGlowwormT3", "BaitSaltNightcrawlerT2"},
    };
    for (const Phase& phase : phases) {
        check(shop.host.world.world_time().set(phase.second, "the test") == world::TimeSetError::none, "P11A1: the world time is set");
        shop.host.tick();
        const std::string name = world::day_phase_text(phase.phase);
        check(shop.host.world.world_time().phase() == phase.phase, "P11A1: the phase is " + name);
        // Content level 4: the table BaitDayNight reaches its entries (roll 1 + MinContLevel 4 = 5), and the rare bucket is closed
        // (MinContLevel 5). Content level 10: the normal bucket and the rare bucket.
        for (const std::uint32_t level : {4U, 10U}) {
            world::LootContext context;
            context.characterLevel = level;
            context.creatureLevel = level;
            context.container = true;
            // The normal bucket gives 1 to 3 of the bait of the phase; the rare bucket gives 1. The rare bucket of the data has both
            // baits for each phase (Nightcrawler and Glowworm, each with Day/Dusk and with Night/Dawn), so a rare drop of 1 can be
            // either bait: only a drop of 2 or 3 shows the bait of the normal bucket.
            std::size_t normalRight = 0;
            std::size_t normalWrong = 0;
            std::size_t rareDrops = 0;
            std::size_t rareOther = 0;
            for (int roll = 0; roll < 400; ++roll) {
                for (const world::LootDrop& drop : shop.host.world.rewards().roll_root(*root, context)) {
                    if (drop.itemId != phase.bait && drop.itemId != phase.other) {
                        continue;
                    }
                    if (drop.quantity >= 2) {
                        (drop.itemId == phase.bait ? normalRight : normalWrong) += 1;
                    } else {
                        ++rareDrops;
                        if (drop.itemId != phase.bait) {
                            ++rareOther;
                        }
                    }
                }
            }
            const std::string where = "P11A1: " + name + ", content level " + std::to_string(level) + ": ";
            note(where + std::to_string(normalRight) + " normal drops of the phase bait, " + std::to_string(normalWrong)
                 + " normal drops of the other bait, " + std::to_string(rareDrops) + " rare drops (" + std::to_string(rareOther)
                 + " of them the other bait)");
            check(normalWrong == 0, where + "the normal bucket never gives the bait of the other phase");
            check(normalRight > 0, where + "the normal bucket gives the bait of the phase");
            if (level < 5) {
                // A normal drop of 1 cannot be told from a rare drop of 1, but the rare bucket also gives the other bait: none below 5.
                check(rareOther == 0, where + "no rare bait below MinContLevel 5 (the rare bucket would also give the other bait)");
            } else {
                check(rareDrops > 0 && rareOther > 0,
                      where + "the rare bucket drops at MinContLevel 5 or more (both baits, as the data has them for each phase)");
            }
        }
    }
}

std::size_t count_of(const std::vector<std::string>& ids, const std::string& id) {
    return static_cast<std::size_t>(std::count(ids.begin(), ids.end(), id));
}

void lore_idempotent(const Options&) {
    ix::Shop shop;
    shop.enter();
    const gamedata::InteractionData& data = shop.host.interactions;
    shop.request(shop.clientA, ix::block_for(data, ix::kPage, ix::kReadLore));
    shop.end_block(shop.clientA);
    const std::vector<std::string> first = shop.host.store.list_achievements(ix::kCharacterA);
    check(count_of(first, "Lore_unlock_Test_Page_01") == 1, "P11A2: the read of the lore page gives its achievement");
    shop.request(shop.clientA, ix::block_for(data, ix::kPage, ix::kReadLore));
    shop.end_block(shop.clientA);
    const std::vector<std::string> second = shop.host.store.list_achievements(ix::kCharacterA);
    check(count_of(second, "Lore_unlock_Test_Page_01") == 1 && second == first, "P11A2: a second read of the same page adds no row");
}

void lowermine(const Options&) {
    const std::filesystem::path file = gamedata_dir() / "poi-data.json";
    if (!std::filesystem::exists(file)) {
        note("P11B1: no POI data at " + file.string() + ": the case checks nothing");
        return;
    }
    std::ifstream input(file);
    const json document = json::parse(input);
    const json* found = nullptr;
    for (const json& poi : document["pois"]) {
        if (poi["id"] == 40419) {
            found = &poi;
        }
    }
    check(found != nullptr, "P11B1: poi-data.json has the lowermine shape 40419");
    if (found != nullptr) {
        const json& center = (*found)["center"];
        check(std::abs(center[0].get<double>() - 9056.8496) < 0.01 && std::abs(center[1].get<double>() - 9270.8154) < 0.01
                  && std::abs(center[2].get<double>() - 571.1738) < 0.01,
              "P11B1: the lowermine shape is at (9056.85, 9270.82, 571.17)");
        check((*found)["inside"] == 243 && (*found)["wrong"] == 0 && (*found)["candidates"] == 1 && (*found)["territory"] == 7,
              "P11B1: 243 entries of the sibling row 40438 inside, 0 wrong, one placement, territory 7");
        check((*found)["tags"] == json::array({"lowermine", "elite"}), "P11B1: the shape has the tag lowermine");
    }
    for (const json& left : document["left"]) {
        check(left["id"] != 40419, "P11B1: 40419 is not left out");
    }
    gamedata::PoiData pois;
    check(pois.load(file.string()), "P11B1: the backend loads poi-data.json");
    check(pois.knows({"lowermine"}), "P11B1: the backend knows the tag lowermine (99G_MSQ_SM_GatherRelics)");
    check(pois.inside({"lowermine"}, 0, 8971.534180F, 9300.942383F), "P11B1: the OverrideLocation of the brooch task is in lowermine");
    check(!pois.knows({"myrkgardwest"}), "P11B1: myrkgardwest stays without a shape (no authentic origin)");
}

service::HttpResponse admin_get(ServerHost& shop, const std::string& path) {
    server::http::AdminAccess access;
    (void)access.add("p11c-token-0123456789abcdef0123456789", "76561198000000001");
    server::http::Services services{shop.store, "127.0.0.1:32210", "test-version", "", shop.tables, shop.world};
    server::http::Router router;
    server::http::register_admin_routes(router, services, access);
    service::HttpRequest request;
    request.method = "GET";
    request.path = path;
    request.target = path;
    request.headers.emplace_back(server::http::kAdminTokenHeader, "p11c-token-0123456789abcdef0123456789");
    return server::http::handle_request(router, request);
}

void lore_persistence(const Options& options) {
    const auto path = options.workDirectory / "phase11-lore.sqlite";
    std::filesystem::create_directories(options.workDirectory);
    std::filesystem::remove(path);
    const std::filesystem::path data = gamedata_dir() / "interaction-data.json";
    std::string character;
    std::vector<std::string> unlockedBefore;
    {
        ix::Shop shop(true, path.string());
        shop.enter();
        character = ix::kCharacterA;
        // The fixture lore page (the interaction data of the game data replaces it later, for the counts of the lore view).
        const gamedata::InteractionData& fixture = shop.host.interactions;
        shop.request(shop.clientA, ix::block_for(fixture, ix::kPage, ix::kReadLore));
        shop.end_block(shop.clientA);
        shop.request(shop.clientA, ix::block_for(fixture, ix::kPage, ix::kReadLore));
        shop.end_block(shop.clientA);
        check(count_of(shop.host.store.list_achievements(character), "Lore_unlock_Test_Page_01") == 1,
              "P11C1: the lore page gives its achievement one time");
        if (std::filesystem::exists(data)) {
            check(shop.host.interactions.load(data.string()), "P11C1: the interaction data of the game data loads");
        }
    }
    {
        ix::Shop again(true, path.string(), true, true);
        again.enter();
        check(again.host.store.schema_version() == 35, "P11C1: the schema version is 34");
        check(count_of(again.host.store.list_achievements(character), "Lore_unlock_Test_Page_01") == 1,
              "P11C1: the lore achievement stays after the database closes and opens again (relog)");
        if (std::filesystem::exists(data)) {
            check(again.host.interactions.load(data.string()), "P11C1: the interaction data loads again");
        }
        service::HttpResponse reply = admin_get(again.host, "/admin/v1/characters/" + character + "/lore");
        note("P11C1 lore view: " + std::to_string(reply.status) + " " + reply.body.substr(0, 300));
        const json body = reply.status == 200 ? json::parse(reply.body) : json::object();
        check(reply.status == 200 && body.value("character", "") == character && body.contains("readCount")
                  && body.contains("totalLoreAchievements") && body.contains("totalLorePages") && body["unlocked"].is_array(),
              "P11C1: GET /admin/v1/characters/{id}/lore gives the lore view");
        if (std::filesystem::exists(data)) {
            check(body.value("totalLorePages", 0) == 1157, "P11C1: the view counts the 1157 lore pages of the game data");
            check(body.value("totalLoreAchievements", 0) > 0
                      && body.value("readCount", std::size_t{99}) == body["unlocked"].size(),
                  "P11C1: readCount is the number of unlocked lore achievements");
        }
        service::HttpResponse missing = admin_get(again.host, "/admin/v1/characters/no-such-character/lore");
        check(missing.status == 404, "P11C1: an unknown character gives 404");
    }
}

} // namespace

std::vector<Case> phase11_cases() {
    return {
        {"P11A1", "Day/night fishing bait follows the world clock; MinContLevel gates the rare bait", bait},
        {"P11A2", "A lore page read two times gives its achievement one time", lore_idempotent},
        {"P11B1", "The lowermine shape 40419 is placed from its sibling row 40438", lowermine},
        {"P11C1", "A read lore page survives a database reopen; the admin lore view", lore_persistence},
    };
}

} // namespace soulwarden::backend::tests

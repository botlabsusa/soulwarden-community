// Phase 4D Polish unit tests:
// - P4D1: SQLite-persisted fishing personal bests (schema v25 -> v26 auto-migration, CRUD,
//   character delete cleanup, survival across Store/World restart, and /admin/v1/fishing 401/200).
// - P4D2: Tailscale + LAN TLS SAN generation and CA self-verification (127.0.0.1, localhost,
//   198.51.100.30, 203.0.113.96, server.example.ts.net, soulwarden-host) + auto-regeneration on SAN change.

#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <mbedtls/x509_crt.h>
#include <nlohmann/json.hpp>
#include <sqlite3.h>

#include "gamedata/appearance_tables.h"
#include "gamedata/fishing_data.h"
#include "gamedata/item_catalog.h"
#include "gamedata/progression_tables.h"
#include "server/http/admin_access.h"
#include "server/http/request_handler.h"
#include "server/http/router.h"
#include "server/http/routes.h"
#include "service/network.h"
#include "service/tls_identity.h"
#include "state/store.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/test_players.h"
#include "world/fishing.h"
#include "world/world.h"

namespace soulwarden::backend::tests {
namespace {

using nlohmann::json;

constexpr const char* kP4dChar = "4d000001-0000-4000-8000-000000000001";
constexpr const char* kP4dCharB = "4d000001-0000-4000-8000-000000000002";
constexpr const char* kP4dSteam = "76561198000004401";
constexpr const char* kP4dSteamB = "76561198000004402";
constexpr const char* kP4dAdminToken = "p4d-secret-admin-token-0123456789abcdef";

struct P4dTestClock final : world::WorldClock {
    time_point current{std::chrono::seconds(2000)};
    std::int64_t wallBase{1798000000000000000LL};
    [[nodiscard]] time_point now() const override { return current; }
    [[nodiscard]] std::int64_t wall_offset_ns() const override { return wallBase; }
};

struct P4dNoopSink final : world::SessionSink {
    void character_lost(world::LostCause) override {}
};

void write_minimal_fishing_json(const std::filesystem::path& path) {
    const json doc = {
        {"format", 1},
        {"rewards", {
            {"hookFishingXp", 20},
            {"hookCharacterXp", 5},
            {"catchFishingXpBase", 20},
            {"catchCharacterXpBase", 80},
            {"catchTerritoryStandingBase", 75},
        }},
        {"baits", json::array({
            {{"id", "BaitFreshFireflyT3"}, {"crc", 0x10000001U}, {"category", "FRESH WATER"},
             {"requiredWaterTags", json::array({"Fresh"})}, {"rarityModifier", 0.9}, {"sizeModifier", 0.0}, {"nibbleTimeMultiplier", 0.2}},
        })},
        {"waterTypes", json::array({
            {{"id", "FreshWater_Shallow"}, {"crc", 0x20000001U}, {"isSaltwater", false}, {"depth", "SHALLOW"},
             {"nibbleMinSec", 10.0}, {"nibbleMaxSec", 20.0}, {"biteMinSec", 1.0}, {"biteMaxSec", 1.5}},
        })},
        {"behaviors", json::array({
            {{"id", "Lazy"}, {"crc", 0x30000001U}, {"pattern", 0}, {"localizationKey", "@ui_fishbehavior_lazy"}},
        })},
        {"poles", json::array({
            {{"id", "2hFishingPoleT3"}, {"crc", 0x40000001U}, {"castMinMeters", 5.0}, {"castMaxMeters", 16.0},
             {"rarityModifier", 0.75}, {"sizeModifier", 0.0}, {"reelTimeSeconds", 8.0}, {"tensionGainPerSec", 12.5}, {"tensionRecoverPerSec", 33.5}},
        })},
        {"catchables", json::array({
            {{"id", "FishingBassMediumT1"}, {"crc", 0x50000001U}, {"size", "Medium"}, {"rarity", "common"},
             {"waterTags", json::array({"Fresh"})}, {"weightMinLbs", 1.0}, {"weightMaxLbs", 5.0},
             {"lengthMinIn", 9.0}, {"lengthMaxIn", 15.0}, {"fishingXp", 110}, {"behaviors", json::array({"Lazy"})}, {"tensionMultiplier", 1.2}},
        })},
        {"hotspots", json::array()},
    };
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << doc.dump(2);
}

void phase4d_fishing_personal_bests_persistence(const Options& options) {
    const std::filesystem::path dbPath = options.workDirectory / "soulwarden-p4d1-test.sqlite3";
    const std::filesystem::path fishJsonPath = options.workDirectory / "soulwarden-p4d1-fishing.json";
    std::error_code ec;
    std::filesystem::remove(dbPath, ec);
    std::filesystem::remove(fishJsonPath, ec);
    write_minimal_fishing_json(fishJsonPath);

    std::string personaA;
    // 1. Create fresh DB, verify schema_version == 26, then simulate v25 DB and auto-migrate v25 -> v26.
    {
        state::Store s1;
        check(s1.open(dbPath.string()), "P4D1: open fresh SQLite store");
        check(s1.schema_version() >= 26, "P4D1: schema_version() >= 26");
        (void)add_player(s1, kP4dSteam, "AnglerOne", kP4dChar, "AnglerOne", state::WorldPosition{9000.0F, 5000.0F, 40.0F});
        (void)add_player(s1, kP4dSteamB, "AnglerTwo", kP4dCharB, "AnglerTwo", state::WorldPosition{9005.0F, 5000.0F, 40.0F});
        const auto chA = s1.find_character(kP4dChar);
        check(chA.has_value(), "P4D1: seeded character A");
        personaA = chA->personaId;
    }
    {
        sqlite3* db = nullptr;
        check(sqlite3_open(dbPath.c_str(), &db) == SQLITE_OK && db != nullptr, "P4D1: raw sqlite open");
        const char* dropSql = "DROP TABLE IF EXISTS character_fishing_records; PRAGMA user_version=25;";
        check(sqlite3_exec(db, dropSql, nullptr, nullptr, nullptr) == SQLITE_OK, "P4D1: simulate v25 database");
        sqlite3_close(db);
    }

    // 2. Reopen -> auto-migrates v25 -> v26, preserves characters, verify Store CRUD + restart survival.
    gamedata::FishingData fishData;
    check(fishData.load(fishJsonPath.string()), "P4D1: load minimal fishing data");

    gamedata::ItemCatalog catalog;
    gamedata::ItemDefinition bassDef;
    bassDef.id = "FishingBassMediumT1";
    bassDef.nameKey = "@FishingBassMediumT1";
    bassDef.type = "Resource";
    bassDef.itemClass = "Resource";
    bassDef.tier = 1;
    bassDef.maxStack = 500;
    catalog.set({bassDef});

    gamedata::AppearanceTables appearance;
    P4dTestClock clock;

    {
        state::Store store;
        check(store.open(dbPath.string()), "P4D1: reopen and auto-migrate v25 -> v26");
        check(store.find_character(kP4dChar).has_value(), "P4D1: character preserved across v25 -> v26");
        check(store.count_fishing_records() == 0, "P4D1: initial fishing record count == 0");

        check(store.upsert_fishing_record({kP4dCharB, "FishTroutT1", 5000, 2, 1798000010}),
              "P4D1: upsert record for second character");

        world::WorldOptions wopts;
        wopts.itemCatalog = &catalog;
        wopts.fishingData = &fishData;
        world::World world(clock, store, appearance, wopts);
        P4dNoopSink sink;
        const auto entered = world.enter(1, sink, kP4dChar, personaA);
        check(entered.entity != nullptr, "P4D1: enter world");
        world::Entity& ch = *entered.entity;

        // First catch on kP4dChar -> must be a personal best and persisted to SQLite.
        check(world.fishing().enter_stance(ch) == world::FishingError::none, "P4D1: enter stance");
        const auto cr = world.fishing().cast(ch, {9008.0F, 5000.0F, 40.0F}, 8.0F, "FreshWater_Shallow");
        check(cr.ok(), "P4D1: cast");
        check(world.fishing().trigger_bite(ch) == world::FishingError::none, "P4D1: bite");
        const auto hr = world.fishing().hook(ch);
        check(hr.ok(), "P4D1: hook");
        const auto catch1 = world.fishing().complete_catch(ch, 12);
        check(catch1.ok() && catch1.isPersonalBest, "P4D1: first catch is personal best");

        const auto recs = store.list_fishing_records(kP4dChar);
        check(recs.size() == 1 && recs[0].itemId == "FishingBassMediumT1" && recs[0].catchCount == 1 && recs[0].bestWeightGrams > 0,
              "P4D1: first catch persisted in character_fishing_records");
    }

    // 3. Simulate full server restart: brand-new Store + brand-new World against the same SQLite DB!
    {
        state::Store store2;
        check(store2.open(dbPath.string()), "P4D1: reopen SQLite store after restart");
        check(store2.count_fishing_records() == 2, "P4D1: both characters' records survive restart");

        // Bump kP4dChar's persisted best to 90000g (~198 lbs, heavier than any rollable 1-5 lbs Bass)
        // so the next catch after restart is guaranteed NOT to beat the persisted PB!
        check(store2.upsert_fishing_record({kP4dChar, "FishingBassMediumT1", 90000, 1, 1798000020}),
              "P4D1: raise persisted PB above rollable max");
        check(store2.list_fishing_records(kP4dChar)[0].bestWeightGrams == 90000,
              "P4D1: persisted PB is 90000g");

        world::WorldOptions wopts;
        wopts.itemCatalog = &catalog;
        wopts.fishingData = &fishData;
        world::World world2(clock, store2, appearance, wopts);
        world2.tick();
        P4dNoopSink sink2;
        const auto entered2 = world2.enter(2, sink2, kP4dChar, personaA);
        check(entered2.entity != nullptr, "P4D1: re-enter world after restart");
        world::Entity& ch2 = *entered2.entity;

        // Session should already be hydrated from SQLite!
        const auto* st2 = world2.fishing().session(kP4dChar);
        check(st2 != nullptr && st2->personalBestLbs.size() == 1 && st2->totalCatches == 1,
              "P4D1: session hydrated personalBestLbs & totalCatches from SQLite on restart");

        check(world2.fishing().enter_stance(ch2) == world::FishingError::none, "P4D1: enter stance after restart");
        check(world2.fishing().cast(ch2, {9008.0F, 5000.0F, 40.0F}, 8.0F, "FreshWater_Shallow").ok(), "P4D1: cast after restart");
        check(world2.fishing().trigger_bite(ch2) == world::FishingError::none, "P4D1: bite after restart");
        check(world2.fishing().hook(ch2).ok(), "P4D1: hook after restart");
        const auto catch2 = world2.fishing().complete_catch(ch2, 12);
        check(catch2.ok() && !catch2.isPersonalBest,
              "P4D1: lighter catch after restart is NOT a personal best");

        const auto recsAfter = store2.list_fishing_records(kP4dChar);
        check(recsAfter.size() == 1 && recsAfter[0].bestWeightGrams == 90000 && recsAfter[0].catchCount == 2,
              "P4D1: persisted PB stays 90000g and catchCount increments to 2");

        // 4. Verify /admin/v1/fishing strict 401 auth boundary and 200 payload with schemaVersion, personalBestCount, personalBests.
        server::http::AdminAccess access;
        check(access.add(kP4dAdminToken, kP4dSteam), "P4D1: register admin token");
        server::http::Router router;
        const server::http::Services services{store2, "127.0.0.1:32210", "test-version", "", appearance, world2};
        server::http::register_admin_routes(router, services, access);

        const auto dispatch = [&](const std::string& target, bool withAuth) {
            service::HttpRequest req;
            req.method = "GET";
            const std::size_t qpos = target.find('?');
            req.path = qpos == std::string::npos ? target : target.substr(0, qpos);
            req.query = qpos == std::string::npos ? "" : target.substr(qpos + 1);
            req.target = target;
            if (withAuth) {
                req.headers.emplace_back(server::http::kAdminTokenHeader, kP4dAdminToken);
            }
            return server::http::handle_request(router, req);
        };

        check(dispatch("/admin/v1/fishing", false).status == 401,
              "P4D1: unauthenticated GET /admin/v1/fishing returns HTTP 401");

        const auto respAll = dispatch("/admin/v1/fishing", true);
        check(respAll.status == 200, "P4D1: authenticated GET /admin/v1/fishing returns HTTP 200");
        const json bodyAll = json::parse(respAll.body);
        check(bodyAll.value("schemaVersion", 0) >= 26, "P4D1: /admin/v1/fishing reports schemaVersion >= 26");
        check(bodyAll.value("personalBestCount", 0) == 2, "P4D1: personalBestCount == 2 across all characters");
        check(bodyAll.contains("personalBests") && bodyAll["personalBests"].size() == 2, "P4D1: personalBests has 2 rows");
        check(bodyAll["personalBests"][0]["bestWeightGrams"].get<std::int64_t>() == 90000
                  && bodyAll["personalBests"][1]["bestWeightGrams"].get<std::int64_t>() == 5000,
              "P4D1: personalBests ordered by bestWeightGrams DESC");
        check(bodyAll.contains("counts") && bodyAll["counts"]["catchables"].get<int>() == 1,
              "P4D1: existing counts fields preserved for backward compatibility");

        const auto respFiltered = dispatch(std::string("/admin/v1/fishing?characterId=") + kP4dCharB, true);
        check(respFiltered.status == 200, "P4D1: filtered GET /admin/v1/fishing?characterId=... returns HTTP 200");
        const json bodyFiltered = json::parse(respFiltered.body);
        check(bodyFiltered.value("personalBestCount", 0) == 1
                  && bodyFiltered["personalBests"].size() == 1
                  && bodyFiltered["personalBests"][0]["characterId"] == kP4dCharB,
              "P4D1: characterId filter returns only that character's personal bests");

        // 5. Character deletion cleans up character_fishing_records via kCharacterTables.
        check(store2.delete_character(kP4dCharB) == state::DeleteResult::deleted, "P4D1: delete second character");
        check(store2.count_fishing_records(kP4dCharB) == 0 && store2.count_fishing_records() == 1,
              "P4D1: delete_character removes rows from character_fishing_records");
    }

    std::filesystem::remove(dbPath, ec);
    std::filesystem::remove(fishJsonPath, ec);
}

void phase4d_tls_tailscale_sans(const Options& options) {
    const std::filesystem::path tlsDir = options.workDirectory / "soulwarden-p4d2-tls";
    std::error_code ec;
    std::filesystem::remove_all(tlsDir, ec);

    const auto parsed = service::parse_san_list(" 198.51.100.30, 203.0.113.96 ; server.example.ts.net  soulwarden-host 0.0.0.0 203.0.113.96 ");
    check(parsed.size() == 4
              && parsed[0] == "198.51.100.30"
              && parsed[1] == "203.0.113.96"
              && parsed[2] == "server.example.ts.net"
              && parsed[3] == "soulwarden-host",
          "P4D2: parse_san_list splits, trims, deduplicates, and drops 0.0.0.0");

    service::TlsIdentity id;
    check(service::load_or_create_identity(tlsDir.string(), id, parsed),
          "P4D2: load_or_create_identity generates cert with LAN + Tailscale SANs");
    check(id.certificatePem.find("BEGIN CERTIFICATE") != std::string::npos,
          "P4D2: generated certificate PEM is non-empty");

    mbedtls_x509_crt crt;
    mbedtls_x509_crt_init(&crt);
    const int parseRc = mbedtls_x509_crt_parse(
        &crt,
        reinterpret_cast<const unsigned char*>(id.certificatePem.c_str()),
        id.certificatePem.size() + 1);
    check(parseRc == 0, "P4D2: mbedtls_x509_crt_parse succeeds");

    // Self-verify cert against itself as CA + check hostname matching.
    std::uint32_t verifyFlags = 0;
    check(mbedtls_x509_crt_verify(&crt, &crt, nullptr, "server.example.ts.net", &verifyFlags, nullptr, nullptr) == 0
              && verifyFlags == 0,
          "P4D2: cert verifies cleanly for DNS server.example.ts.net");
    check(mbedtls_x509_crt_verify(&crt, &crt, nullptr, "soulwarden-host", &verifyFlags, nullptr, nullptr) == 0
              && verifyFlags == 0,
          "P4D2: cert verifies cleanly for DNS soulwarden-host");
    check(mbedtls_x509_crt_verify(&crt, &crt, nullptr, "localhost", &verifyFlags, nullptr, nullptr) == 0
              && verifyFlags == 0,
          "P4D2: cert verifies cleanly for DNS localhost");

    // Inspect all SAN entries directly (both DNS and IPv4).
    std::vector<std::string> foundDns;
    std::vector<std::string> foundIps;
    for (const mbedtls_x509_sequence* cur = &crt.subject_alt_names; cur != nullptr && cur->buf.p != nullptr; cur = cur->next) {
        mbedtls_x509_subject_alternative_name san{};
        if (mbedtls_x509_parse_subject_alt_name(&cur->buf, &san) == 0) {
            if (san.type == MBEDTLS_X509_SAN_DNS_NAME) {
                foundDns.emplace_back(reinterpret_cast<const char*>(san.san.unstructured_name.p),
                                      san.san.unstructured_name.len);
            } else if (san.type == MBEDTLS_X509_SAN_IP_ADDRESS && san.san.unstructured_name.len == 4) {
                char ipBuf[INET_ADDRSTRLEN]{};
                if (inet_ntop(AF_INET, san.san.unstructured_name.p, ipBuf, sizeof(ipBuf)) != nullptr) {
                    foundIps.emplace_back(ipBuf);
                }
            }
            mbedtls_x509_free_subject_alt_name(&san);
        }
    }
    const auto has = [](const std::vector<std::string>& v, const std::string& s) {
        return std::find(v.begin(), v.end(), s) != v.end();
    };
    check(has(foundIps, "127.0.0.1"), "P4D2: SAN includes IP 127.0.0.1");
    check(has(foundIps, "198.51.100.30"), "P4D2: SAN includes LAN IP 198.51.100.30");
    check(has(foundIps, "203.0.113.96"), "P4D2: SAN includes Tailscale IP 203.0.113.96");
    check(has(foundDns, "localhost"), "P4D2: SAN includes DNS localhost");
    check(has(foundDns, "server.example.ts.net"), "P4D2: SAN includes Tailscale MagicDNS server.example.ts.net");
    check(has(foundDns, "soulwarden-host"), "P4D2: SAN includes DNS soulwarden-host");
    mbedtls_x509_crt_free(&crt);

    // Reloading with the same SANs reuses the existing cert; changing SANs triggers regeneration.
    service::TlsIdentity idReload;
    check(service::load_or_create_identity(tlsDir.string(), idReload, parsed)
              && idReload.certificatePem == id.certificatePem,
          "P4D2: unchanged SAN list reuses existing certificate");

    std::vector<std::string> expanded = parsed;
    expanded.push_back("203.0.113.97");
    service::TlsIdentity idRegen;
    check(service::load_or_create_identity(tlsDir.string(), idRegen, expanded)
              && idRegen.certificatePem != id.certificatePem,
          "P4D2: changed SAN list automatically regenerates certificate");

    std::filesystem::remove_all(tlsDir, ec);
}

} // namespace

std::vector<Case> phase4d_cases() {
    return {
        {"P4D1", "SQLite v26 fishing personal bests persistence, restart survival & /admin/v1/fishing", phase4d_fishing_personal_bests_persistence},
        {"P4D2", "Tailscale + LAN TLS SAN cert generation, CA verification & SAN-change regeneration", phase4d_tls_tailscale_sans},
    };
}

} // namespace soulwarden::backend::tests

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "core/encoding/base64.h"
#include "gamedata/appearance_tables.h"
#include "gamedata/item_catalog.h"
#include "gamedata/progression_tables.h"
#include "server/http/admin_access.h"
#include "server/http/request_handler.h"
#include "server/http/router.h"
#include "server/http/routes.h"
#include "service/guest_auth.h"
#include "service/patch_manifest.h"
#include "state/identity.h"
#include "state/store.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/test_players.h"
#include "world/world.h"

namespace soulwarden::backend::tests {
namespace {

using nlohmann::json;

constexpr const char* kGaAdminToken = "ga-secret-admin-token-0123456789abcdef01";
constexpr const char* kGaAdminSteam = "76561198000000001";

struct GaClock final : world::WorldClock {
    time_point current{std::chrono::seconds(3000)};
    [[nodiscard]] time_point now() const override { return current; }
    [[nodiscard]] std::int64_t wall_offset_ns() const override { return 1798000000000000000LL; }
};

service::HttpRequest make_req(const std::string& method,
                              const std::string& path,
                              const std::string& body = "",
                              const std::string& host = "") {
    service::HttpRequest req;
    req.method = method;
    req.path = path;
    req.target = path;
    req.host = host;
    req.body = body;
    return req;
}

std::string make_jwt_for_persona(const std::string& personaId) {
    const json claims = {
        {"iss", "soulwarden-local"},
        {"sub", "acc-test"},
        {"aud", "new-world"},
        {"personaId", personaId},
    };
    return encoding::local_jwt(claims.dump());
}

void test_ga1_schema_hash_and_sessions(const Options& options) {
    std::error_code ec;
    const std::filesystem::path dir = options.workDirectory / "ga1";
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    const std::filesystem::path dbPath = dir / "ga1.sqlite3";

    state::Store store;
    check(store.open(dbPath.string()), "GA1: open fresh SQLite store");
    check(store.schema_version() == 36, "GA1: schema_version is 30");

    // Password hashing & verification
    const std::string h1 = service::GuestAuth::hash_password("S3cur3Pass!", 10000);
    const std::string h2 = service::GuestAuth::hash_password("S3cur3Pass!", 10000);
    check(h1.rfind("pbkdf2-sha256$10000$", 0) == 0, "GA1: hash has pbkdf2-sha256 format");
    check(h1 != h2, "GA1: unique random salts produce distinct hashes");
    check(service::GuestAuth::verify_password("S3cur3Pass!", h1), "GA1: correct password verifies");
    check(!service::GuestAuth::verify_password("WrongPass!", h1), "GA1: wrong password fails verification");
    check(!service::GuestAuth::verify_password("S3cur3Pass!", "plaintext$bad"), "GA1: malformed hash fails");

    // Unique 17-digit SteamID64
    const std::string sid1 = service::GuestAuth::generate_unique_steam_id(store);
    const std::string sid2 = service::GuestAuth::generate_unique_steam_id(store);
    check(sid1.size() == 17 && state::is_steam_id(sid1) && sid1 != kGaAdminSteam,
          "GA1: generated SteamID64 is 17-digit individual ID distinct from admin");
    check(sid1 != sid2, "GA1: consecutive generated SteamID64s are distinct");

    // Metadata persistence
    service::GuestAuth auth;
    check(!auth.require_guest_auth(store), "GA1: requireGuestAuth defaults to false");
    check(auth.set_require_guest_auth(store, true) && auth.require_guest_auth(store),
          "GA1: requireGuestAuth persists true");
    check(auth.set_require_guest_auth(store, false) && !auth.require_guest_auth(store),
          "GA1: requireGuestAuth persists false");

    // Guest CRUD + case-insensitive unique username + session revocation
    bool dup = false;
    const auto created = store.create_guest_account("Alice.Guest", h1, sid1, "Alice", 1000, dup);
    check(created.has_value() && !dup && created->username == "Alice.Guest" && created->enabled,
          "GA1: create_guest_account succeeds");
    bool dup2 = false;
    const auto duplicate = store.create_guest_account("alice.guest", h2, sid2, "Alice2", 1001, dup2);
    check(!duplicate.has_value() && dup2, "GA1: case-insensitive duplicate username rejected");

    const auto session = auth.create_session(*created);
    check(auth.lookup_session(session.token).has_value(), "GA1: session lookup succeeds");
    check(auth.has_active_session_for_steam_id(sid1), "GA1: active session tracked by steamId");

    // Revoke on disable / password reset / delete
    check(store.update_guest_enabled(created->accountId, false), "GA1: disable guest account");
    auth.revoke_sessions_for_account(created->accountId);
    check(!auth.lookup_session(session.token).has_value(), "GA1: session revoked on disable");
    check(!auth.has_active_session_for_steam_id(sid1), "GA1: steamId session cleared on revoke");

    check(store.delete_guest_account(created->accountId), "GA1: delete guest account");
    check(!store.find_guest_by_id(created->accountId).has_value(), "GA1: deleted guest not found");

    std::filesystem::remove_all(dir, ec);
}

void test_ga2_auth_admin_and_gateway_enforcement(const Options& options) {
    std::error_code ec;
    const std::filesystem::path dir = options.workDirectory / "ga2";
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);

    state::Store store;
    check(store.open((dir / "ga2.sqlite3").string()), "GA2: open store");
    gamedata::AppearanceTables tables;
    gamedata::ItemCatalog catalog;
    gamedata::ProgressionTables progression;
    GaClock clock;
    world::World world(clock, store, tables);
    server::http::AdminAccess adminAccess;
    check(adminAccess.add(kGaAdminToken, kGaAdminSteam), "GA2: register admin token");
    service::GuestAuth guestAuth;

    const server::http::Services services{
        store,
        "127.0.0.1:32210",
        "test-version",
        "",
        tables,
        world,
        {"127.0.0.1", "203.0.113.10"},
        &guestAuth,
        &adminAccess,
        kGaAdminSteam,
        nullptr,
    };

    server::http::Router router;
    server::http::register_guest_routes(router, services);
    server::http::register_admin_routes(router, services, adminAccess);
    server::http::register_gateway_routes(router, services);

    // Unauthenticated /admin/v1/guests -> 401
    {
        const auto res = server::http::handle_request(router, make_req("GET", "/admin/v1/guests"));
        check(res.status == 401, "GA2: GET /admin/v1/guests without token returns 401");
    }

    // Malformed POST /admin/v1/guests -> 400
    {
        auto req = make_req("POST", "/admin/v1/guests", "not-json");
        req.headers.push_back({server::http::kAdminTokenHeader, kGaAdminToken});
        const auto res = server::http::handle_request(router, req);
        check(res.status == 400, "GA2: malformed JSON on POST /admin/v1/guests returns 400");
    }

    // Create guest via admin
    std::int64_t bobId = 0;
    std::string bobSteamId;
    {
        auto req = make_req("POST", "/admin/v1/guests",
                            R"({"action":"create","username":"bob_friend","password":"FriendPass99","displayName":"Bob"})");
        req.headers.push_back({server::http::kAdminTokenHeader, kGaAdminToken});
        const auto res = server::http::handle_request(router, req);
        check(res.status == 200, "GA2: admin create guest returns 200");
        check(res.body.find("passwordHash") == std::string::npos
                  && res.body.find("password_hash") == std::string::npos
                  && res.body.find("pbkdf2-sha256") == std::string::npos,
              "GA2: admin create response never leaks password hash");
        const json doc = json::parse(res.body);
        bobId = doc["guest"]["accountId"].get<std::int64_t>();
        bobSteamId = doc["guest"]["steamId"].get<std::string>();
        check(bobId > 0 && bobSteamId.size() == 17, "GA2: created guest has valid id and steamId");
    }

    // Duplicate username -> 409
    {
        auto req = make_req("POST", "/admin/v1/guests",
                            R"({"action":"create","username":"BOB_FRIEND","password":"OtherPass99"})");
        req.headers.push_back({server::http::kAdminTokenHeader, kGaAdminToken});
        const auto res = server::http::handle_request(router, req);
        check(res.status == 409, "GA2: duplicate username returns 409");
    }

    // GET /admin/v1/guests returns guest without hash
    {
        auto req = make_req("GET", "/admin/v1/guests");
        req.headers.push_back({server::http::kAdminTokenHeader, kGaAdminToken});
        const auto res = server::http::handle_request(router, req);
        check(res.status == 200, "GA2: GET /admin/v1/guests returns 200");
        check(res.body.find("pbkdf2-sha256") == std::string::npos, "GA2: GET /admin/v1/guests never leaks hash");
        const json doc = json::parse(res.body);
        check(doc["schemaVersion"] == 36 && doc["requireGuestAuth"] == false && doc["guestCount"] == 1,
              "GA2: GET /admin/v1/guests returns expected metadata");
    }

    // Public /v1/auth/login wrong password -> 401
    {
        const auto res = server::http::handle_request(
            router, make_req("POST", "/v1/auth/login", R"({"username":"bob_friend","password":"WrongPassword"})"));
        check(res.status == 401, "GA2: /v1/auth/login rejects wrong password with 401");
    }

    // Public /v1/auth/login valid -> 200 + sessionToken
    std::string sessionToken;
    {
        const auto res = server::http::handle_request(
            router, make_req("POST", "/v1/auth/login", R"({"username":"bob_friend","password":"FriendPass99"})"));
        check(res.status == 200, "GA2: /v1/auth/login succeeds with 200");
        const json doc = json::parse(res.body);
        sessionToken = doc["sessionToken"].get<std::string>();
        check(doc["ok"] == true && doc["steamId"] == bobSteamId && doc["displayName"] == "Bob"
                  && sessionToken.size() == 64 && doc["expiresAt"].get<std::int64_t>() > 0,
              "GA2: /v1/auth/login returns sessionToken, steamId, displayName, expiresAt");
    }

    // GET /v1/auth/me with Bearer token -> 200
    {
        auto req = make_req("GET", "/v1/auth/me");
        req.headers.push_back({"Authorization", "Bearer " + sessionToken});
        const auto res = server::http::handle_request(router, req);
        check(res.status == 200, "GA2: GET /v1/auth/me succeeds with Bearer token");
        const json doc = json::parse(res.body);
        check(doc["authenticated"] == true && doc["steamId"] == bobSteamId, "GA2: /v1/auth/me matches guest");
    }

    // Gateway requireGuestAuth enforcement
    const Player adminPlayer = add_player(store, kGaAdminSteam, "AdminUser", "ga2-char-admin", "AdminHero", std::nullopt);
    const Player bobPlayer = add_player(store, bobSteamId, "Bob", "ga2-char-bob", "BobHero", std::nullopt);
    const Player unauthPlayer = add_player(store, "76561198000099999", "Stranger", "ga2-char-stranger", "Stranger", std::nullopt);

    auto call_get_login_info = [&](const std::string& personaId, const std::string& extraHeader = "", const std::string& extraVal = "") {
        auto req = make_req("GET", "/prod/game/getlogininfo", "", "gateway.nw.test");
        req.headers.push_back({"x-nw-auth", make_jwt_for_persona(personaId)});
        if (!extraHeader.empty()) {
            req.headers.push_back({extraHeader, extraVal});
        }
        return server::http::handle_request(router, req);
    };

    // With requireGuestAuth == false, stranger is allowed
    check(call_get_login_info(unauthPlayer.account.personaId).status == 200,
          "GA2: gateway allows login when requireGuestAuth is false");

    // Enable requireGuestAuth via admin route
    {
        auto req = make_req("POST", "/admin/v1/guests", R"({"action":"set_require_guest_auth","requireGuestAuth":true})");
        req.headers.push_back({server::http::kAdminTokenHeader, kGaAdminToken});
        const auto res = server::http::handle_request(router, req);
        check(res.status == 200, "GA2: admin enables requireGuestAuth");
    }

    // Stranger blocked (401), admin SteamID allowed (200), admin token allowed (200), signed-in Bob allowed (200)
    check(call_get_login_info(unauthPlayer.account.personaId).status == 401,
          "GA2: gateway blocks unauthenticated guest when requireGuestAuth is true");
    check(call_get_login_info(adminPlayer.account.personaId).status == 200,
          "GA2: gateway allows configured admin SteamID bypass");
    check(call_get_login_info(unauthPlayer.account.personaId, server::http::kAdminTokenHeader, kGaAdminToken).status == 200,
          "GA2: gateway allows X-Soulwarden-Admin header bypass");
    check(call_get_login_info(bobPlayer.account.personaId).status == 200,
          "GA2: gateway allows signed-in guest by active SteamID session");

    // Logout revokes session -> /v1/auth/me 401 and gateway 401
    {
        auto req = make_req("POST", "/v1/auth/logout");
        req.headers.push_back({service::kGuestSessionHeader, sessionToken});
        const auto res = server::http::handle_request(router, req);
        check(res.status == 200, "GA2: /v1/auth/logout returns 200");
    }
    {
        auto req = make_req("GET", "/v1/auth/me");
        req.headers.push_back({"Authorization", "Bearer " + sessionToken});
        check(server::http::handle_request(router, req).status == 401, "GA2: /v1/auth/me 401 after logout");
    }
    check(call_get_login_info(bobPlayer.account.personaId).status == 401,
          "GA2: gateway blocks guest after logout");

    // Disable guest -> login returns 403
    {
        auto req = make_req("POST", "/admin/v1/guests",
                            json({{"action", "set_enabled"}, {"accountId", bobId}, {"enabled", false}}).dump());
        req.headers.push_back({server::http::kAdminTokenHeader, kGaAdminToken});
        check(server::http::handle_request(router, req).status == 200, "GA2: admin disables guest");
    }
    {
        const auto res = server::http::handle_request(
            router, make_req("POST", "/v1/auth/login", R"({"username":"bob_friend","password":"FriendPass99"})"));
        check(res.status == 403, "GA2: disabled guest login returns 403");
    }

    // Re-enable, reset password -> old fails, new works
    {
        auto req = make_req("POST", "/admin/v1/guests",
                            json({{"action", "set_enabled"}, {"accountId", bobId}, {"enabled", true}}).dump());
        req.headers.push_back({server::http::kAdminTokenHeader, kGaAdminToken});
        check(server::http::handle_request(router, req).status == 200, "GA2: admin re-enables guest");
    }
    {
        auto req = make_req("POST", "/admin/v1/guests",
                            json({{"action", "reset_password"}, {"accountId", bobId}, {"password", "NewPass2026!"}}).dump());
        req.headers.push_back({server::http::kAdminTokenHeader, kGaAdminToken});
        check(server::http::handle_request(router, req).status == 200, "GA2: admin resets password");
    }
    check(server::http::handle_request(
              router, make_req("POST", "/v1/auth/login", R"({"username":"bob_friend","password":"FriendPass99"})"))
              .status == 401,
          "GA2: old password fails after reset");
    check(server::http::handle_request(
              router, make_req("POST", "/v1/auth/login", R"({"username":"bob_friend","password":"NewPass2026!"})"))
              .status == 200,
          "GA2: new password succeeds after reset");

    // Delete guest
    {
        auto req = make_req("POST", "/admin/v1/guests", json({{"action", "delete"}, {"accountId", bobId}}).dump());
        req.headers.push_back({server::http::kAdminTokenHeader, kGaAdminToken});
        check(server::http::handle_request(router, req).status == 200, "GA2: admin deletes guest");
    }
    check(store.list_guest_accounts().empty(), "GA2: guest table empty after delete");

    std::filesystem::remove_all(dir, ec);
}

void test_ga3_manifest_and_whitelisted_files(const Options& options) {
    std::error_code ec;
    const std::filesystem::path dir = options.workDirectory / "ga3";
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir / "patch" / "guest-launcher", ec);

    const std::string fakeDll = "FAKE-STEAM-API64-BYTES-12345";
    const std::string fakeExe = "FAKE-GUEST-LAUNCHER-EXE-67890-ABCDE";
    const std::string secretEnv = std::string("SOULWARDEN_ADMIN_TOKEN") + "=topsecret";
    {
        std::ofstream(dir / "patch" / "steam_api64.dll", std::ios::binary) << fakeDll;
        std::ofstream(dir / "patch" / "guest-launcher" / "SoulwardenGuestLauncher.exe", std::ios::binary) << fakeExe;
        std::ofstream(dir / "patch" / "NewWorld.exe", std::ios::binary) << "AMAZON-CLIENT-DO-NOT-SERVE";
        std::ofstream(dir / "backend.env", std::ios::binary) << secretEnv;
    }

    state::Store store;
    check(store.open((dir / "ga3.sqlite3").string()), "GA3: open store");
    gamedata::AppearanceTables tables;
    gamedata::ItemCatalog catalog;
    gamedata::ProgressionTables progression;
    GaClock clock;
    world::World world(clock, store, tables);
    service::GuestAuth guestAuth;
    service::PatchManifest manifest((dir / "patch").string(), "testrev-schema28");

    const server::http::Services services{
        store,
        "127.0.0.1:32210",
        "test-version",
        "",
        tables,
        world,
        {},
        &guestAuth,
        nullptr,
        "",
        &manifest,
    };

    server::http::Router router;
    server::http::register_guest_routes(router, services);

    // GET /v1/client/manifest.json
    std::string dllSha;
    std::string exeSha;
    {
        const auto res = server::http::handle_request(router, make_req("GET", "/v1/client/manifest.json"));
        check(res.status == 200, "GA3: GET /v1/client/manifest.json returns 200");
        const json doc = json::parse(res.body);
        check(doc["serverVersion"] == "testrev-schema28"
                  && doc["schemaVersion"] == 36
                  && doc["requiredClientBuild"] == "22469132"
                  && doc["requiredExePath"] == "Bin64/NewWorld.exe"
                  && doc["requiredExeSha256"] == service::kRequiredExeSha256
                  && doc["requireGuestAuth"] == false,
              "GA3: manifest top-level fields match expected spec");
        check(doc["patchFiles"].is_array() && doc["patchFiles"].size() == 2,
              "GA3: manifest lists both whitelisted Soulwarden patch files");
        dllSha = doc["patchFiles"][0]["sha256"].get<std::string>();
        exeSha = doc["patchFiles"][1]["sha256"].get<std::string>();
        check(doc["patchFiles"][0]["name"] == "steam_api64.dll"
                  && doc["patchFiles"][0]["sizeBytes"] == fakeDll.size()
                  && dllSha.size() == 64,
              "GA3: manifest steam_api64.dll entry has exact size and 64-char SHA-256");
        check(doc["patchFiles"][1]["name"] == "SoulwardenGuestLauncher.exe"
                  && doc["patchFiles"][1]["sizeBytes"] == fakeExe.size()
                  && exeSha.size() == 64,
              "GA3: manifest SoulwardenGuestLauncher.exe entry has exact size and 64-char SHA-256");
    }

    // Download whitelisted files
    {
        const auto res = server::http::handle_request(router, make_req("GET", "/v1/client/files/steam_api64.dll"));
        check(res.status == 200 && res.contentType == "application/octet-stream" && res.body == fakeDll,
              "GA3: GET /v1/client/files/steam_api64.dll serves exact bytes");
        bool hasShaHeader = false;
        for (const auto& [k, v] : res.headers) {
            if (k == "X-Soulwarden-Sha256" && v == dllSha) hasShaHeader = true;
        }
        check(hasShaHeader, "GA3: steam_api64.dll response includes matching X-Soulwarden-Sha256 header");
    }
    {
        const auto res = server::http::handle_request(router, make_req("GET", "/v1/client/files/SoulwardenGuestLauncher.exe"));
        check(res.status == 200 && res.body == fakeExe,
              "GA3: GET /v1/client/files/SoulwardenGuestLauncher.exe serves exact bytes");
    }

    // Strict whitelist: block NewWorld.exe, traversal, secrets, unknown files
    for (const char* forbidden : {
             "/v1/client/files/NewWorld.exe",
             "/v1/client/files/backend.env",
             "/v1/client/files/..%2Fbackend.env",
             "/v1/client/files/../backend.env",
             "/v1/client/files/soulwarden.sqlite3",
             "/v1/client/files/SoulwardenLauncher.exe",
             "/v1/client/files/assets.pak",
         }) {
        const auto res = server::http::handle_request(router, make_req("GET", forbidden));
        check(res.status == 404, std::string("GA3: blocked non-whitelisted path ") + forbidden);
    }

    std::filesystem::remove_all(dir, ec);
}


void test_ga4_platform_scoped_linux_files(const Options& options) {
    std::error_code ec;
    const std::filesystem::path dir = options.workDirectory / "ga4";
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir / "patch" / "guest-launcher", ec);
    std::filesystem::create_directories(dir / "patch" / "linux-launcher", ec);

    const std::string fakeDll = "FAKE-STEAM-API64-BYTES-LINUX-COMMON";
    const std::string fakeExe = "FAKE-GUEST-LAUNCHER-EXE-WINDOWS-ONLY";
    const std::string gui = "#!/usr/bin/env python3\n# fake linux gui\n";
    const std::string engine = "#!/usr/bin/env bash\n# fake linux engine\n";
    const std::string wrapper = "#!/usr/bin/env bash\n# fake linux wrapper\n";
    const std::string prereqs = "#!/usr/bin/env bash\n# fake prereqs installer\n";
    {
        std::ofstream(dir / "patch" / "steam_api64.dll", std::ios::binary) << fakeDll;
        std::ofstream(dir / "patch" / "guest-launcher" / "SoulwardenGuestLauncher.exe", std::ios::binary) << fakeExe;
        std::ofstream(dir / "patch" / "linux-launcher" / "soulwarden-launcher-gui.py", std::ios::binary) << gui;
        std::ofstream(dir / "patch" / "linux-launcher" / "play-soulwarden-linux.sh", std::ios::binary) << engine;
        std::ofstream(dir / "patch" / "linux-launcher" / "Soulwarden-Linux-Launcher.sh", std::ios::binary) << wrapper;
        std::ofstream(dir / "patch" / "linux-launcher" / "install-linux-prereqs.sh", std::ios::binary) << prereqs;
        std::ofstream(dir / "patch" / "linux-launcher" / "README-CACHYOS.txt", std::ios::binary) << "not served";
    }

    state::Store store;
    check(store.open((dir / "ga4.sqlite3").string()), "GA4: open store");
    gamedata::AppearanceTables tables;
    gamedata::ItemCatalog catalog;
    gamedata::ProgressionTables progression;
    GaClock clock;
    world::World world(clock, store, tables);
    service::GuestAuth guestAuth;
    service::PatchManifest manifest((dir / "patch").string(), "testrev-schema34");

    const server::http::Services services{
        store,
        "127.0.0.1:32210",
        "test-version",
        "",
        tables,
        world,
        {},
        &guestAuth,
        nullptr,
        "",
        &manifest,
    };

    server::http::Router router;
    server::http::register_guest_routes(router, services);

    const auto shaOf = [](const std::filesystem::path& path) {
        std::string hex;
        std::uint64_t size = 0;
        check(service::PatchManifest::compute_file_sha256(path, hex, size), "GA4: hash fixture " + path.filename().string());
        return hex;
    };

    const auto res = server::http::handle_request(router, make_req("GET", "/v1/client/manifest.json"));
    check(res.status == 200, "GA4: GET /v1/client/manifest.json returns 200");
    const json doc = json::parse(res.body);

    // Windows list is unchanged: exactly the hook and the Windows guest launcher, no Linux scripts.
    check(doc["patchFiles"].is_array() && doc["patchFiles"].size() == 2
              && doc["patchFiles"][0]["name"] == "steam_api64.dll"
              && doc["patchFiles"][1]["name"] == "SoulwardenGuestLauncher.exe",
          "GA4: patchFiles still lists only the Windows hook and guest launcher");
    for (const auto& f : doc["patchFiles"]) {
        const std::string name = f["name"].get<std::string>();
        check(name.find(".sh") == std::string::npos && name.find(".py") == std::string::npos,
              "GA4: patchFiles contains no Linux script (" + name + ")");
    }

    check(doc.contains("linuxFiles") && doc["linuxFiles"].is_array() && doc["linuxFiles"].size() == 5,
          "GA4: linuxFiles lists the shared hook plus the four Linux launcher files");
    if (doc.contains("linuxFiles") && doc["linuxFiles"].is_array() && doc["linuxFiles"].size() == 5) {
        const auto& lf = doc["linuxFiles"];
        check(lf[0]["name"] == "steam_api64.dll" && lf[0]["platform"] == "common"
                  && lf[0]["installPath"] == "Bin64/steam_api64.dll"
                  && lf[0]["sha256"] == shaOf(dir / "patch" / "steam_api64.dll")
                  && lf[0]["sha256"] == doc["patchFiles"][0]["sha256"],
              "GA4: linuxFiles[0] is the shared steam_api64.dll with the same SHA-256 as patchFiles");
        const std::vector<std::string> expected = {
            "soulwarden-launcher-gui.py", "play-soulwarden-linux.sh",
            "Soulwarden-Linux-Launcher.sh", "install-linux-prereqs.sh"};
        for (std::size_t i = 0; i < expected.size(); ++i) {
            const auto& f = lf[i + 1];
            check(f["name"] == expected[i] && f["platform"] == "linux" && f["installPath"] == expected[i]
                      && f["url"] == "/v1/client/files/" + expected[i]
                      && f["sha256"] == shaOf(dir / "patch" / "linux-launcher" / expected[i])
                      && f["sizeBytes"] == std::filesystem::file_size(dir / "patch" / "linux-launcher" / expected[i]),
                  "GA4: linuxFiles entry " + expected[i] + " has platform linux, url, size and matching SHA-256");
        }
        for (const auto& f : lf) {
            check(f["name"] != "SoulwardenGuestLauncher.exe", "GA4: linuxFiles never lists SoulwardenGuestLauncher.exe");
        }
    }

    // Serving Linux files.
    const std::vector<std::pair<std::string, std::string>> served = {
        {"soulwarden-launcher-gui.py", gui}, {"play-soulwarden-linux.sh", engine},
        {"Soulwarden-Linux-Launcher.sh", wrapper}, {"install-linux-prereqs.sh", prereqs}};
    for (const auto& [name, bytes] : served) {
        const auto file = server::http::handle_request(router, make_req("GET", "/v1/client/files/" + name));
        bool shaHeader = false;
        for (const auto& [k, v] : file.headers) {
            if (k == "X-Soulwarden-Sha256" && v == shaOf(dir / "patch" / "linux-launcher" / name)) shaHeader = true;
        }
        check(file.status == 200 && file.body == bytes && shaHeader,
              "GA4: GET /v1/client/files/" + name + " serves exact bytes with matching SHA-256 header");
    }
    {
        const auto file = server::http::handle_request(router, make_req("GET", "/v1/client/files/steam_api64.dll"));
        check(file.status == 200 && file.body == fakeDll, "GA4: steam_api64.dll still served for both platforms");
        const auto exe = server::http::handle_request(router, make_req("GET", "/v1/client/files/SoulwardenGuestLauncher.exe"));
        check(exe.status == 200 && exe.body == fakeExe, "GA4: SoulwardenGuestLauncher.exe still served for Windows");
    }
    for (const char* forbidden : {
             "/v1/client/files/README-CACHYOS.txt",
             "/v1/client/files/linux-launcher",
             "/v1/client/files/..%2Flinux-launcher%2Fsoulwarden-launcher-gui.py",
         }) {
        const auto file = server::http::handle_request(router, make_req("GET", forbidden));
        check(file.status == 404, std::string("GA4: blocked non-whitelisted path ") + forbidden);
    }

    // Fallback: files placed directly in the patch dir (no linux-launcher subfolder).
    std::filesystem::remove_all(dir / "patch" / "linux-launcher", ec);
    std::ofstream(dir / "patch" / "play-soulwarden-linux.sh", std::ios::binary) << engine;
    {
        const auto again = server::http::handle_request(router, make_req("GET", "/v1/client/manifest.json"));
        const json doc2 = json::parse(again.body);
        check(doc2["linuxFiles"].size() == 2 && doc2["linuxFiles"][1]["name"] == "play-soulwarden-linux.sh",
              "GA4: linuxFiles falls back to files placed directly in the patch dir");
        check(doc2["patchFiles"].size() == 2, "GA4: patchFiles unchanged when Linux files are present");
    }

    std::filesystem::remove_all(dir, ec);
}

} // namespace

std::vector<Case> guest_auth_manifest_cases() {
    return {
        {"GA1", "Schema v28 guest_accounts, PBKDF2-SHA256 password hashing & session revocation", test_ga1_schema_hash_and_sessions},
        {"GA2", "Public /v1/auth/*, admin /admin/v1/guests & gateway requireGuestAuth enforcement", test_ga2_auth_admin_and_gateway_enforcement},
        {"GA3", "Public /v1/client/manifest.json & strictly whitelisted /v1/client/files/{name}", test_ga3_manifest_and_whitelisted_files},
        {"GA4", "Platform-scoped linuxFiles manifest entries & Linux launcher file serving", test_ga4_platform_scoped_linux_files},
    };
}

} // namespace soulwarden::backend::tests

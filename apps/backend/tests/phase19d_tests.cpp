// Phase 19D: admin bug report filing, POST /admin/v1/bugreports (admin token, a character of the admin account).

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "core/encoding/base64.h"
#include "gamedata/appearance_tables.h"
#include "server/http/admin_access.h"
#include "server/http/request_handler.h"
#include "server/http/router.h"
#include "server/http/routes.h"
#include "service/bug_reports.h"
#include "service/guest_auth.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/mission_qg6b_fixture.h"

namespace soulwarden::backend::tests {
namespace {

using nlohmann::json;
using missionfix::Factions;
using missionfix::kCharacterA;
using missionfix::kCharacterB;

constexpr const char* kAdminA = "phase19d-admin-token-A-0123456789-abcdef";
constexpr const char* kAdminB = "phase19d-admin-token-B-0123456789-abcdef";

std::filesystem::path temp_dir19d(const std::string& name) {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / ("soulwarden-phase19d-" + name);
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    return dir;
}

struct P19D {
    Factions fx;
    service::GuestAuth guestAuth;
    gamedata::AppearanceTables tables;
    server::http::AdminAccess admin;
    std::unique_ptr<server::http::Services> services;
    server::http::Router router;
    std::filesystem::path dir;
    std::string guestA;

    explicit P19D(const std::string& name) {
        dir = temp_dir19d(name);
        service::bug_report_store().set_caps_for_test(0, 0);
        service::bug_report_store().open(dir / "bugreports");
        server::http::reset_bug_report_rate_limiter_for_tests();
        fx.start_factions();
        state::Store& store = fx.host.store;
        bool dup = false;
        const std::string hash = service::GuestAuth::hash_password("FriendPass99", 1000);
        check(store.create_guest_account("guest_a", hash, kSteamIdA, "Guest A", 1000, dup).has_value(), "P19D: guest A");
        check(admin.add(kAdminA, kSteamIdA), "P19D: admin token for account A");
        check(admin.add(kAdminB, kSteamIdB), "P19D: admin token for account B");
        services = std::make_unique<server::http::Services>(server::http::Services{
            store, "127.0.0.1:32210", "test-version", "", tables, fx.host.world, {}, &guestAuth, &admin, "", nullptr,
        });
        server::http::register_guest_routes(router, *services);
        server::http::register_admin_routes(router, *services, admin);
        server::http::register_bug_report_admin_routes(router, *services, admin);
        service::HttpRequest req;
        req.method = "POST";
        req.path = "/v1/auth/login";
        req.target = req.path;
        req.body = json{{"username", "guest_a"}, {"password", "FriendPass99"}}.dump();
        const service::HttpResponse res = server::http::handle_request(router, req);
        const json doc = json::parse(res.body, nullptr, false);
        guestA = doc.is_object() && doc.contains("sessionToken") ? doc["sessionToken"].get<std::string>() : std::string{};
        check(!guestA.empty(), "P19D: guest login");
    }

    service::HttpResponse call(const std::string& method, const std::string& path, const std::string& body = "",
                               const std::string& adminToken = "", const std::string& session = "") {
        service::HttpRequest req;
        req.method = method;
        req.target = path;
        const auto q = path.find('?');
        req.path = q == std::string::npos ? path : path.substr(0, q);
        req.query = q == std::string::npos ? std::string{} : path.substr(q + 1);
        req.body = body;
        if (!adminToken.empty()) {
            req.headers.push_back({"X-Soulwarden-Admin", adminToken});
        }
        if (!session.empty()) {
            req.headers.push_back({"X-Soulwarden-Session", session});
        }
        return server::http::handle_request(router, req);
    }
};

json body19d(const service::HttpResponse& res) {
    const json doc = json::parse(res.body, nullptr, false);
    return doc.is_object() ? doc : json::object();
}

std::string header19d(const service::HttpResponse& res, const std::string& name) {
    for (const auto& h : res.headers) {
        if (h.first == name) {
            return h.second;
        }
    }
    return {};
}

const std::string kJpeg19d = std::string("\xFF\xD8\xFF\xE0", 4) + std::string(64, '\x11') + std::string("\xFF\xD9", 2);
const std::string kPng19d = std::string("\x89PNG\r\n\x1A\n", 8) + std::string(48, '\x22');

std::string admin_body(const std::string& character, const std::string& category = "bug",
                       const std::string& description = "Admin saw a stuck door.", const std::string& image = kJpeg19d,
                       const std::string& mime = "image/jpeg") {
    return json{{"category", category},
                {"description", description},
                {"screenshot", {{"mime", mime}, {"data", encoding::base64(image)}}},
                {"client", {{"launcherVersion", "1.0.0"}, {"launcherKind", "admin"}, {"clientBuild", "22469132"}}},
                {"character", character}}
        .dump();
}

std::string read_all19d(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

void p19d1(const Options&) {
    P19D p("auth");
    const std::string body = admin_body(kCharacterA);
    check(p.call("POST", "/admin/v1/bugreports", body).status == 401, "P19D1: no admin token is 401");
    check(p.call("POST", "/admin/v1/bugreports", body, "wrong-token-0123456789abcdef0123456789").status == 401,
          "P19D1: wrong admin token is 401");
    check(p.call("POST", "/admin/v1/bugreports", body, "", p.guestA).status == 401, "P19D1: a guest session is not admin access");
    check(service::bug_report_store().count() == 0, "P19D1: refused requests stored nothing");
    // Admin access disabled: the admin bug report routes are not registered.
    server::http::Router bare;
    server::http::register_guest_routes(bare, *p.services);
    service::HttpRequest req;
    req.method = "POST";
    req.path = "/admin/v1/bugreports";
    req.target = req.path;
    req.body = body;
    req.headers.push_back({"X-Soulwarden-Admin", kAdminA});
    check(server::http::handle_request(bare, req).status == 404, "P19D1: without admin routes the endpoint is 404");
}

void p19d2(const Options&) {
    P19D p("character");
    auto post = [&](const std::string& body, const std::string& token = kAdminA) {
        return p.call("POST", "/admin/v1/bugreports", body, token);
    };
    check(post(admin_body(kCharacterB)).status == 404, "P19D2: a character of another account is 404");
    check(post(admin_body("cccccccc-0000-4000-8000-00000000000c")).status == 404, "P19D2: an unknown character is 404");
    check(post(admin_body(kCharacterA, "bug", "B files as A."), kAdminB).status == 404,
          "P19D2: account B cannot file as character A");
    json missing = json::parse(admin_body(kCharacterA));
    missing.erase("character");
    check(post(missing.dump()).status == 400, "P19D2: missing character is 400");
    json numeric = json::parse(admin_body(kCharacterA));
    numeric["character"] = 5;
    check(post(numeric.dump()).status == 400, "P19D2: character that is not text is 400");
    check(post(admin_body("")).status == 400, "P19D2: empty character is 400");
    check(service::bug_report_store().count() == 0, "P19D2: refused requests stored nothing");
    check(post(admin_body(kCharacterB), kAdminB).status == 201, "P19D2: account B files as its own character B");
}

void p19d3(const Options&) {
    P19D p("validation");
    auto guest = [&](const std::string& body) { return p.call("POST", "/v1/bugreports", body, "", p.guestA); };
    auto admin = [&](json doc) {
        if (!doc.contains("character")) {
            doc["character"] = kCharacterA;
        }
        return p.call("POST", "/admin/v1/bugreports", doc.dump(), kAdminA);
    };
    const json base = json::parse(admin_body(kCharacterA));
    std::vector<std::pair<std::string, json>> cases;
    json c = base; c["category"] = "exploit"; cases.push_back({"bad category", c});
    c = base; c["description"] = ""; cases.push_back({"empty description", c});
    c = base; c["description"] = std::string(4001, 'x'); cases.push_back({"4001 characters", c});
    c = base; c["extra"] = 1; cases.push_back({"unknown top-level key", c});
    c = base; c["screenshot"]["path"] = "x"; cases.push_back({"unknown screenshot key", c});
    c = base; c["client"]["token"] = "x"; cases.push_back({"unknown client key", c});
    c = base; c["screenshot"]["data"] = encoding::base64(std::string("GIF89a") + std::string(20, 'a')); cases.push_back({"bad magic bytes", c});
    c = base; c["screenshot"]["mime"] = "image/png"; cases.push_back({"mime mismatch", c});
    c = base; c["screenshot"]["mime"] = "image/gif"; cases.push_back({"unsupported mime", c});
    c = base; c["screenshot"]["data"] = "!!!not base64!!!"; cases.push_back({"not base64", c});
    c = base; c["client"]["launcherVersion"] = "C:\\Users\\someone\\launcher"; cases.push_back({"path in client", c});
    c = base; c["client"]["launcherKind"] = "macos"; cases.push_back({"unknown launcherKind", c});
    c = base; c["screenshot"]["data"] = encoding::base64(std::string("\xFF\xD8\xFF\xE0", 4) + std::string(3U * 1024U * 1024U, 'a'));
    cases.push_back({"image over 3 MiB", c});
    for (const auto& [name, doc] : cases) {
        json g = doc;
        g.erase("character");
        const auto gr = guest(g.dump());
        const auto ar = admin(doc);
        check(gr.status == ar.status && body19d(gr).value("error", "") == body19d(ar).value("error", ""),
              "P19D3: " + name + " refused the same way (guest " + std::to_string(gr.status) + ", admin " +
                  std::to_string(ar.status) + ")");
        check(ar.status == 400 || ar.status == 413, "P19D3: " + name + " is 400 or 413");
        server::http::reset_bug_report_rate_limiter_for_tests();
    }
    check(p.call("POST", "/admin/v1/bugreports", "not json", kAdminA).status == 400, "P19D3: body that is not JSON is 400");
    check(p.call("POST", "/admin/v1/bugreports", std::string(5U * 1024U * 1024U, ' '), kAdminA).status == 413,
          "P19D3: body over the body cap is 413");
    check(service::bug_report_store().count() == 0, "P19D3: rejected reports stored nothing");
    c = base; c.erase("screenshot");
    {
        json g = c;
        g.erase("character");
        const auto gr = guest(g.dump());
        const auto ar = admin(c);
        check(gr.status == 201 && ar.status == 201, "P20A: missing screenshot is accepted by guest and admin (guest "
                                                         + std::to_string(gr.status) + ", admin " + std::to_string(ar.status) + ")");
        check(service::bug_report_store().count() == 2, "P20A: both text-only reports are stored");
        server::http::reset_bug_report_rate_limiter_for_tests();
    }
    c = base; c["description"] = std::string(4000, 'y');
    check(admin(c).status == 201, "P19D3: 4000 characters is accepted");
    server::http::reset_bug_report_rate_limiter_for_tests();
    c = base; c["screenshot"] = {{"mime", "image/png"}, {"data", encoding::base64(kPng19d)}};
    check(admin(c).status == 201, "P19D3: a PNG screenshot is accepted");
}

void p19d4(const Options&) {
    P19D p("stored");
    const auto res = p.call("POST", "/admin/v1/bugreports",
                            admin_body(kCharacterA, "quest", "Quest marker missing in C:\\Users\\someone\\logs\\game.log"), kAdminA);
    check(res.status == 201, "P19D4: admin report stored: " + std::to_string(res.status) + " " + res.body);
    const std::string id = body19d(res).value("id", "");
    const auto report = service::bug_report_store().get(id);
    check(report.has_value(), "P19D4: stored");
    if (!report) {
        return;
    }
    const auto row = p.fx.host.store.find_character(kCharacterA);
    check(row.has_value() && report->characterName == row->name && !report->characterName.empty(),
          "P19D4: character name of the selected character: " + report->characterName);
    check(report->source == "admin" && report->launcherKind == "admin", "P19D4: source and launcherKind are admin");
    check(report->accountUsername == "guest_a", "P19D4: account of the admin token: " + report->accountUsername);
    check(!report->createdAt.empty() && report->createdAt.back() == 'Z', "P19D4: server time set");
    check(report->description.find("someone") == std::string::npos && report->description.find("<user>") != std::string::npos,
          "P19D4: personal path redacted: " + report->description);
    if (p.fx.host.world.find_character(kCharacterA) != nullptr) {
        check(report->hasPosition, "P19D4: position filled for a character in the world");
    }
    const std::string stored = read_all19d(p.dir / "bugreports" / id / "report.json");
    check(stored.find(kAdminA) == std::string::npos, "P19D4: admin token not stored");
    check(stored.find("\"source\": \"admin\"") != std::string::npos, "P19D4: source admin on disk");

    const json list = body19d(p.call("GET", "/admin/v1/bugreports", "", kAdminA));
    bool found = false;
    for (const auto& item : list.value("reports", json::array())) {
        if (item.value("id", "") == id) {
            found = item.value("character", "") == report->characterName && item.value("source", "") == "admin" &&
                    item.value("launcherKind", "") == "admin";
        }
    }
    check(found, "P19D4: admin list shows the report with its character and source admin");
    const json view = body19d(p.call("GET", "/admin/v1/bugreports/" + id, "", kAdminA));
    check(view["report"].value("source", "") == "admin" && view["report"]["character"].value("name", "") == report->characterName,
          "P19D4: admin detail shows source admin and the character");
    const auto shot = p.call("GET", "/admin/v1/bugreports/" + id + "/screenshot", "", kAdminA);
    check(shot.status == 200 && shot.body == kJpeg19d, "P19D4: screenshot stored");

    // A guest report keeps its old shape on disk (no source) and is listed as source guest.
    const std::string gid = body19d(p.call("POST", "/v1/bugreports",
                                           json{{"category", "bug"}, {"description", "Guest report."},
                                                {"screenshot", {{"mime", "image/jpeg"}, {"data", encoding::base64(kJpeg19d)}}}}
                                               .dump(),
                                           "", p.guestA))
                                .value("id", "");
    check(!gid.empty(), "P19D4: guest report stored");
    check(read_all19d(p.dir / "bugreports" / gid / "report.json").find("\"source\"") == std::string::npos,
          "P19D4: guest report file has no source field");
    const json gview = body19d(p.call("GET", "/admin/v1/bugreports/" + gid, "", kAdminA));
    check(gview["report"].value("source", "") == "guest", "P19D4: guest report listed as source guest");

    service::bug_report_store().open(p.dir / "bugreports");
    const auto again = service::bug_report_store().get(id);
    check(again && again->source == "admin", "P19D4: source kept after the index is rebuilt");
}

void p19d5(const Options&) {
    P19D p("ratelimit");
    check(p.call("POST", "/admin/v1/bugreports", admin_body(kCharacterA), kAdminA).status == 201, "P19D5: first admin report is 201");
    const auto burst = p.call("POST", "/admin/v1/bugreports", admin_body(kCharacterA), kAdminA);
    check(burst.status == 429, "P19D5: a second admin report within 10 s is 429");
    const std::string retry = header19d(burst, "Retry-After");
    check(!retry.empty() && std::atoi(retry.c_str()) >= 1 && std::atoi(retry.c_str()) <= 11, "P19D5: 429 has Retry-After: " + retry);
    check(p.call("POST", "/admin/v1/bugreports", admin_body(kCharacterB), kAdminB).status == 201,
          "P19D5: another admin token is not limited");
    check(p.call("POST", "/v1/bugreports", admin_body(kCharacterA), "", p.guestA).status == 400,
          "P19D5: guest endpoint still rejects the character key");
    const std::string guestBody = json{{"category", "bug"}, {"description", "Guest report."},
                                       {"screenshot", {{"mime", "image/jpeg"}, {"data", encoding::base64(kJpeg19d)}}}}
                                      .dump();
    check(p.call("POST", "/v1/bugreports", guestBody, "", p.guestA).status == 201, "P19D5: guest session is not limited by admin reports");
    check(service::bug_report_store().count() == 3, "P19D5: limited report stored nothing");
}

}  // namespace


void p20a_admin_text_only(const Options&) {
    P19D p("textonly");
    json body = json::parse(admin_body(kCharacterA));
    body.erase("screenshot");
    const service::HttpResponse res = p.call("POST", "/admin/v1/bugreports", body.dump(), kAdminA);
    const json doc = body19d(res);
    check(res.status == 201 && doc.contains("id"), "P20A: text-only admin report is 201");
    const std::string id = doc.value("id", "");
    const json view = body19d(p.call("GET", "/admin/v1/bugreports/" + id, "", kAdminA));
    check(view.contains("report") && view["report"].contains("screenshot") && view["report"]["screenshot"].is_null(),
          "P20A: text-only admin report view has screenshot null");
    check(p.call("GET", "/admin/v1/bugreports/" + id + "/screenshot", "", kAdminA).status == 404,
          "P20A: text-only admin screenshot is 404");
    const json list = body19d(p.call("GET", "/admin/v1/bugreports", "", kAdminA));
    check(list.dump().find(id) != std::string::npos, "P20A: text-only admin report is listed");
}

std::vector<Case> phase19d_cases() {
    return {
        {"P19D1_admin_bugreport_auth", "Phase 19D: admin filing needs the admin token and registered admin routes", p19d1},
        {"P19D2_admin_bugreport_character", "Phase 19D: unknown or unowned character is 404; missing character is 400", p19d2},
        {"P19D3_admin_bugreport_validation", "Phase 19D: admin filing shares the guest validation and caps", p19d3},
        {"P19D4_admin_bugreport_stored", "Phase 19D: stored admin report has the character, source admin, and shows in the list", p19d4},
        {"P19D5_admin_bugreport_rate_limit", "Phase 19D: admin filing is rate limited per admin token", p19d5},
        {"P20A4_text_only_admin_bugreport", "Phase 20A: an admin report without a screenshot is stored, listed, and its screenshot route is 404", p20a_admin_text_only},
    };
}

}  // namespace soulwarden::backend::tests

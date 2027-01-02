// Phase 19A: bug report storage, guest endpoint POST /v1/bugreports, and admin endpoints /admin/v1/bugreports...,
// through the HTTP router with fake guest clients.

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

constexpr const char* kAdminToken = "phase19a-admin-token-0123456789-abcdef";

std::filesystem::path temp_dir(const std::string& name) {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / ("soulwarden-phase19a-" + name);
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    return dir;
}

struct P19A {
    Factions fx;
    service::GuestAuth guestAuth;
    gamedata::AppearanceTables tables;
    server::http::AdminAccess admin;
    std::unique_ptr<server::http::Services> services;
    server::http::Router router;
    std::filesystem::path dir;
    std::string tokenA;
    std::string tokenB;
    std::string tokenC;

    explicit P19A(const std::string& name) {
        dir = temp_dir(name);
        service::bug_report_store().set_caps_for_test(0, 0);
        service::bug_report_store().open(dir / "bugreports");
        server::http::reset_bug_report_rate_limiter_for_tests();
        fx.start_factions();
        state::Store& store = fx.host.store;
        bool dup = false;
        const std::string hash = service::GuestAuth::hash_password("FriendPass99", 1000);
        check(store.create_guest_account("guest_a", hash, kSteamIdA, "Guest A", 1000, dup).has_value(), "P19A: guest A");
        check(store.create_guest_account("guest_b", hash, kSteamIdB, "Guest B", 1000, dup).has_value(), "P19A: guest B");
        check(store.create_guest_account("guest_c", hash, "76561202255239999", "Guest C", 1000, dup).has_value(), "P19A: guest C");
        check(admin.add(kAdminToken, "76561198000000001"), "P19A: admin token");
        services = std::make_unique<server::http::Services>(server::http::Services{
            store, "127.0.0.1:32210", "test-version", "", tables, fx.host.world, {}, &guestAuth, &admin, "", nullptr,
        });
        server::http::register_guest_routes(router, *services);
        server::http::register_admin_routes(router, *services, admin);
        server::http::register_bug_report_admin_routes(router, *services, admin);
        tokenA = login("guest_a");
        tokenB = login("guest_b");
        tokenC = login("guest_c");
    }

    std::string login(const std::string& user) {
        service::HttpRequest req;
        req.method = "POST";
        req.path = "/v1/auth/login";
        req.target = req.path;
        req.body = json{{"username", user}, {"password", "FriendPass99"}}.dump();
        const service::HttpResponse res = server::http::handle_request(router, req);
        const json doc = json::parse(res.body, nullptr, false);
        check(res.status == 200 && doc.is_object() && doc.contains("sessionToken"), "P19A: guest login " + user);
        return doc.is_object() && doc.contains("sessionToken") ? doc["sessionToken"].get<std::string>() : std::string{};
    }

    service::HttpResponse call(const std::string& method, const std::string& path, const std::string& session,
                               const std::string& body = "", const std::string& adminToken = "") {
        service::HttpRequest req;
        req.method = method;
        req.target = path;
        const auto q = path.find('?');
        req.path = q == std::string::npos ? path : path.substr(0, q);
        req.query = q == std::string::npos ? std::string{} : path.substr(q + 1);
        req.body = body;
        if (!session.empty()) {
            req.headers.push_back({"X-Soulwarden-Session", session});
        }
        if (!adminToken.empty()) {
            req.headers.push_back({"X-Soulwarden-Admin", adminToken});
        }
        return server::http::handle_request(router, req);
    }
};

json body_of(const service::HttpResponse& res) {
    const json doc = json::parse(res.body, nullptr, false);
    return doc.is_object() ? doc : json::object();
}

std::string header_of(const service::HttpResponse& res, const std::string& name) {
    for (const auto& h : res.headers) {
        if (h.first == name) {
            return h.second;
        }
    }
    return {};
}

const std::string kJpeg = std::string("\xFF\xD8\xFF\xE0", 4) + std::string(64, '\x11') + std::string("\xFF\xD9", 2);
const std::string kPng = std::string("\x89PNG\r\n\x1A\n", 8) + std::string(48, '\x22');

std::string report_body(const std::string& category = "bug", const std::string& description = "The door did not open.",
                        const std::string& image = kJpeg, const std::string& mime = "image/jpeg") {
    return json{{"category", category},
                {"description", description},
                {"screenshot", {{"mime", mime}, {"data", encoding::base64(image)}}},
                {"client", {{"launcherVersion", "1.19.0"}, {"launcherKind", "windows-guest"}, {"clientBuild", "22469132"}}}}
        .dump();
}

std::string submit(P19A& p, const std::string& token, const std::string& body = report_body()) {
    const auto res = p.call("POST", "/v1/bugreports", token, body);
    const json doc = body_of(res);
    check(res.status == 201 && doc.contains("id"), "P19A: submit status " + std::to_string(res.status) + " " + res.body);
    return doc.contains("id") ? doc["id"].get<std::string>() : std::string{};
}

std::string read_all(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

void p19a1(const Options&) {
    P19A p("auth");
    const std::string body = report_body();
    check(p.call("POST", "/v1/bugreports", "", body).status == 401, "P19A1: no session is 401");
    check(p.call("POST", "/v1/bugreports", "not-a-session", body).status == 401, "P19A1: bad session is 401");
    check(p.call("POST", "/v1/bugreports", "", body, kAdminToken).status == 401, "P19A1: admin token only is 401");
    for (const auto& [method, path] : std::vector<std::pair<std::string, std::string>>{{"GET", "/admin/v1/bugreports"},
                                                                                     {"GET", "/admin/v1/bugreports/20261229-000000-abcdef"},
                                                                                     {"DELETE", "/admin/v1/bugreports/20261229-000000-abcdef"}}) {
        check(p.call(method, path, "").status == 401, "P19A1: admin " + method + " " + path + " without token is 401");
        check(p.call(method, path, p.tokenA).status == 401, "P19A1: admin " + method + " " + path + " with a guest session is 401");
    }
    check(p.call("GET", "/admin/v1/bugreports", "", "", "wrong-token").status == 401, "P19A1: wrong admin token is 401");
    check(service::bug_report_store().count() == 0, "P19A1: refused requests stored nothing");
    const auto list = p.call("GET", "/admin/v1/bugreports", "", "", kAdminToken);
    check(list.status == 200 && body_of(list)["count"] == 0 && body_of(list)["reports"].empty(), "P19A1: admin list starts empty");
}

void p19a2(const Options&) {
    P19A p("validation");
    auto post = [&](const std::string& body) { return p.call("POST", "/v1/bugreports", p.tokenA, body).status; };
    check(post(report_body("exploit")) == 400, "P19A2: bad category is 400");
    check(post(report_body("Bug")) == 400, "P19A2: category is exact");
    check(post(report_body("bug", "")) == 400, "P19A2: empty description is 400");
    check(post(report_body("bug", "   \n ")) == 400, "P19A2: blank description is 400");
    check(post(report_body("bug", std::string(4001, 'x'))) == 400, "P19A2: 4001 characters is 400");
    check(post("not json") == 400, "P19A2: body that is not JSON is 400");
    check(post("[]") == 400, "P19A2: body that is not an object is 400");
    json extra = json::parse(report_body());
    extra["character"] = "someone";
    check(post(extra.dump()) == 400, "P19A2: unknown top-level key is 400");
    json extraShot = json::parse(report_body());
    extraShot["screenshot"]["path"] = "x";
    check(post(extraShot.dump()) == 400, "P19A2: unknown screenshot key is 400");
    json extraClient = json::parse(report_body());
    extraClient["client"]["token"] = "x";
    check(post(extraClient.dump()) == 400, "P19A2: unknown client key is 400");
    check(post(report_body("bug", "x", std::string("GIF89a") + std::string(20, 'a'))) == 400, "P19A2: bad magic bytes is 400");
    check(post(report_body("bug", "x", kJpeg, "image/png")) == 400, "P19A2: mime that does not match the bytes is 400");
    check(post(report_body("bug", "x", kJpeg, "image/gif")) == 400, "P19A2: unsupported mime is 400");
    json badB64 = json::parse(report_body());
    badB64["screenshot"]["data"] = "!!!not base64!!!";
    check(post(badB64.dump()) == 400, "P19A2: data that is not base64 is 400");
    json noShot = json::parse(report_body());
    noShot.erase("screenshot");
    check(p.call("POST", "/v1/bugreports", p.tokenB, noShot.dump()).status == 201, "P20A: missing screenshot is accepted");
    const std::string big = std::string("\xFF\xD8\xFF\xE0", 4) + std::string(3U * 1024U * 1024U, 'a');
    check(post(report_body("bug", "x", big)) == 413, "P19A2: image over 3 MiB is 413");
    check(post(std::string(5U * 1024U * 1024U, ' ')) == 413, "P19A2: body over the body cap is 413");
    json pathClient = json::parse(report_body());
    pathClient["client"]["launcherVersion"] = "C:\\Users\\alice\\launcher";
    check(post(pathClient.dump()) == 400, "P19A2: a file path in client.launcherVersion is 400");
    json pathBuild = json::parse(report_body());
    pathBuild["client"]["clientBuild"] = "/home/alice/build";
    check(post(pathBuild.dump()) == 400, "P19A2: a file path in client.clientBuild is 400");
    json badKind = json::parse(report_body());
    badKind["client"]["launcherKind"] = "macos";
    check(post(badKind.dump()) == 400, "P19A2: unknown launcherKind is 400");
    check(service::bug_report_store().count() == 1, "P19A2: rejected reports stored nothing; the text-only report of B is the one stored");
    check(post(report_body("bug", std::string(4000, 'y'))) == 201, "P19A2: 4000 characters is accepted");
    server::http::reset_bug_report_rate_limiter_for_tests();
    check(post(report_body("crash", "png shot", kPng, "image/png")) == 201, "P19A2: a PNG screenshot is accepted");
}

void p19a3(const Options&) {
    P19A p("ratelimit");
    check(p.call("POST", "/v1/bugreports", p.tokenA, report_body()).status == 201, "P19A3: first report is 201");
    const auto burst = p.call("POST", "/v1/bugreports", p.tokenA, report_body());
    check(burst.status == 429, "P19A3: a second report within 10 s is 429 (burst guard)");
    const std::string retry = header_of(burst, "Retry-After");
    check(!retry.empty() && std::atoi(retry.c_str()) >= 1 && std::atoi(retry.c_str()) <= 11, "P19A3: 429 has Retry-After: " + retry);
    check(p.call("POST", "/v1/bugreports", p.tokenB, report_body()).status == 201, "P19A3: another session is not limited");
    check(service::bug_report_store().count() == 2, "P19A3: limited report stored nothing");
}

void p19a4(const Options&) {
    P19A p("storage");
    const std::string id = submit(p, p.tokenA, report_body("quest", "Quest marker missing."));
    check(service::BugReportStore::valid_id(id), "P19A4: id format " + id);
    const std::filesystem::path dir = p.dir / "bugreports" / id;
    check(std::filesystem::exists(dir / "report.json"), "P19A4: report.json written");
    check(std::filesystem::exists(dir / "screenshot.jpg"), "P19A4: screenshot.jpg written");
    check(read_all(dir / "screenshot.jpg") == kJpeg, "P19A4: screenshot bytes round trip");
    const json stored = json::parse(read_all(dir / "report.json"), nullptr, false);
    check(stored.is_object() && stored["id"] == id && stored["description"] == "Quest marker missing.", "P19A4: report.json content");
    check(read_all(dir / "report.json").find(p.tokenA) == std::string::npos, "P19A4: the session token is not stored");
    bool temp = false;
    for (const auto& e : std::filesystem::directory_iterator(dir)) {
        temp = temp || e.path().extension() == ".tmp";
    }
    check(!temp, "P19A4: no temp file left");
    // Simulated restart: a fresh index from disk.
    service::bug_report_store().open(p.dir / "bugreports");
    check(service::bug_report_store().count() == 1, "P19A4: index rebuilt after restart");
    const auto again = service::bug_report_store().get(id);
    check(again && again->category == "quest" && again->screenshotBytes == kJpeg.size(), "P19A4: rebuilt report matches");
    const auto view = p.call("GET", "/admin/v1/bugreports/" + id, "", "", kAdminToken);
    check(view.status == 200 && body_of(view)["report"]["id"] == id, "P19A4: admin view after restart");
}

void p19a5(const Options&) {
    P19A p("context");
    json body = json::parse(report_body("pvp", "Damage through a wall."));
    const auto res = p.call("POST", "/v1/bugreports", p.tokenA, body.dump());
    check(res.status == 201, "P19A5: submit");
    const std::string id = body_of(res).value("id", "");
    const auto report = service::bug_report_store().get(id);
    check(report.has_value(), "P19A5: stored");
    if (!report) {
        return;
    }
    check(report->accountUsername == "guest_a", "P19A5: account username filled by the server: " + report->accountUsername);
    check(!report->createdAt.empty() && report->createdAt.back() == 'Z', "P19A5: server time set");
    check(report->launcherKind == "windows-guest" && report->clientBuild == "22469132", "P19A5: client fields kept");
    const world::Entity* entity = p.fx.host.world.find_character(kCharacterA);
    if (entity != nullptr) {
        check(!report->characterName.empty(), "P19A5: in-world character name filled: " + report->characterName);
        check(report->hasPosition, "P19A5: position filled");
    }
    const auto view = body_of(p.call("GET", "/admin/v1/bugreports/" + id, "", "", kAdminToken));
    check(view["report"]["account"]["username"] == "guest_a", "P19A5: admin view shows the account");
    check(view["report"].contains("zone") && view["report"].contains("position"), "P19A5: admin view has zone and position");
    // A guest whose account has no character still files a report, with no character context.
    server::http::reset_bug_report_rate_limiter_for_tests();
    const std::string idC = submit(p, p.tokenC);
    const auto rc = service::bug_report_store().get(idC);
    check(rc && rc->accountUsername == "guest_c" && rc->characterName.empty() && !rc->hasPosition,
          "P19A5: account without a character has empty character context");
}

void p19a6(const Options&) {
    P19A p("admin");
    const std::string id1 = submit(p, p.tokenA, report_body("bug", "First report."));
    const std::string id2 = submit(p, p.tokenB, report_body("crash", "Second report.", kPng, "image/png"));
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));
    const std::string id3 = submit(p, p.tokenC, report_body("other", "Third report."));
    auto list = body_of(p.call("GET", "/admin/v1/bugreports", "", "", kAdminToken));
    check(list["count"] == 3 && list["reports"].size() == 3, "P19A6: list has 3 reports");
    if (list["reports"].size() == 3) {
        check(list["reports"][0]["id"] == id3, "P19A6: newest first");
        check(list["reports"][0].contains("descriptionPreview") && list["reports"][0]["account"] == "guest_c", "P19A6: summary fields");
    }
    check(list["storage"]["reports"] == 3 && list["storage"]["maxReports"] == 500, "P19A6: storage summary");
    const auto view = body_of(p.call("GET", "/admin/v1/bugreports/" + id2, "", "", kAdminToken));
    check(view["report"]["description"] == "Second report." && view["report"]["status"] == "open", "P19A6: detail view");
    check(view["report"]["screenshot"]["url"] == "/admin/v1/bugreports/" + id2 + "/screenshot", "P19A6: screenshot url");
    const auto shot = p.call("GET", "/admin/v1/bugreports/" + id2 + "/screenshot", "", "", kAdminToken);
    check(shot.status == 200 && shot.contentType == "image/png" && shot.body == kPng, "P19A6: PNG screenshot bytes and type");
    const auto shot1 = p.call("GET", "/admin/v1/bugreports/" + id1 + "/screenshot", "", "", kAdminToken);
    check(shot1.status == 200 && shot1.contentType == "image/jpeg" && shot1.body == kJpeg, "P19A6: JPEG screenshot bytes and type");
    check(p.call("GET", "/admin/v1/bugreports/" + id2 + "/screenshot", "").status == 401, "P19A6: screenshot needs admin");
    const auto resolved = p.call("POST", "/admin/v1/bugreports/" + id1 + "/resolve", "", R"({"note":"fixed in 19B"})", kAdminToken);
    check(resolved.status == 200 && body_of(resolved)["report"]["status"] == "resolved" &&
              body_of(resolved)["report"]["resolutionNote"] == "fixed in 19B",
          "P19A6: resolve with note");
    check(p.call("POST", "/admin/v1/bugreports/" + id1 + "/resolve", "", R"({"other":1})", kAdminToken).status == 400,
          "P19A6: unknown key on resolve is 400");
    auto open = body_of(p.call("GET", "/admin/v1/bugreports?status=open", "", "", kAdminToken));
    auto done = body_of(p.call("GET", "/admin/v1/bugreports?status=resolved", "", "", kAdminToken));
    check(open["count"] == 2 && done["count"] == 1 && done["reports"][0]["id"] == id1, "P19A6: status filter");
    check(done["openCount"] == 2, "P19A6: openCount");
    check(p.call("GET", "/admin/v1/bugreports?status=closed", "", "", kAdminToken).status == 400, "P19A6: bad status filter is 400");
    service::bug_report_store().open(p.dir / "bugreports");
    const auto persisted = service::bug_report_store().get(id1);
    check(persisted && persisted->status == "resolved" && persisted->resolutionNote == "fixed in 19B", "P19A6: resolve persisted");
    const auto reopened = p.call("POST", "/admin/v1/bugreports/" + id1 + "/reopen", "", "", kAdminToken);
    check(reopened.status == 200 && body_of(reopened)["report"]["status"] == "open" &&
              body_of(reopened)["report"]["resolutionNote"] == "",
          "P19A6: reopen");
    const auto del = p.call("DELETE", "/admin/v1/bugreports/" + id2, "", "", kAdminToken);
    check(del.status == 200 && body_of(del)["deleted"] == true, "P19A6: DELETE");
    check(!std::filesystem::exists(p.dir / "bugreports" / id2), "P19A6: deleted directory removed");
    check(p.call("GET", "/admin/v1/bugreports/" + id2, "", "", kAdminToken).status == 404, "P19A6: deleted report is 404");
    check(p.call("POST", "/admin/v1/bugreports/" + id3 + "/delete", "", "", kAdminToken).status == 200, "P19A6: POST delete");
    check(p.call("POST", "/admin/v1/bugreports/" + id3 + "/delete", "", "", kAdminToken).status == 404, "P19A6: second delete is 404");
    check(service::bug_report_store().count() == 1, "P19A6: one report left");
    check(p.call("GET", "/admin/v1/bugreports/20200101-000000-000000", "", "", kAdminToken).status == 404, "P19A6: unknown id is 404");
}

void p19a7(const Options&) {
    P19A p("traversal");
    const std::string id = submit(p, p.tokenA);
    for (const std::string& bad : {"..", "..%2F..", "%2e%2e", "20261229-000000-ABCDEF", "20261229-000000-abcde", "2026122-000000-abcdef",
                                   "20261229_000000-abcdef", "....", "soulwarden.sqlite3"}) {
        const int s1 = p.call("GET", "/admin/v1/bugreports/" + bad, "", "", kAdminToken).status;
        const int s2 = p.call("DELETE", "/admin/v1/bugreports/" + bad, "", "", kAdminToken).status;
        const int s3 = p.call("GET", "/admin/v1/bugreports/" + bad + "/screenshot", "", "", kAdminToken).status;
        check(s1 == 400 || s1 == 404, "P19A7: bad id refused on view: " + bad + " -> " + std::to_string(s1));
        check(s2 == 400 || s2 == 404, "P19A7: bad id refused on delete: " + bad + " -> " + std::to_string(s2));
        check(s3 == 400 || s3 == 404, "P19A7: bad id refused on screenshot: " + bad + " -> " + std::to_string(s3));
    }
    check(!service::BugReportStore::valid_id("../" + id), "P19A7: valid_id rejects traversal");
    check(!service::BugReportStore::valid_id(id + "/x"), "P19A7: valid_id rejects a slash");
    check(!service::bug_report_store().get("../../etc/passwd").has_value(), "P19A7: store get refuses traversal");
    check(service::bug_report_store().count() == 1 && std::filesystem::exists(p.dir / "bugreports" / id / "report.json"),
          "P19A7: nothing deleted");
}

void p19a8(const Options&) {
    P19A p("caps");
    service::bug_report_store().set_caps_for_test(2, 0);
    submit(p, p.tokenA);
    submit(p, p.tokenB);
    const auto full = p.call("POST", "/v1/bugreports", p.tokenC, report_body());
    check(full.status == 507 && body_of(full)["error"] == "storage_full", "P19A8: report count cap is 507");
    check(service::bug_report_store().count() == 2, "P19A8: full store kept 2");
    service::bug_report_store().set_caps_for_test(0, 0);
    P19A q("caps-bytes");
    service::bug_report_store().set_caps_for_test(0, 100);
    const auto fullBytes = q.call("POST", "/v1/bugreports", q.tokenA, report_body());
    check(fullBytes.status == 507, "P19A8: byte cap is 507");
    service::bug_report_store().set_caps_for_test(0, 0);
}

void p19a9(const Options&) {
    P19A p("redact");
    const std::string desc = "Crash in C:\\Users\\Alice\\Documents\\log.txt and c:/users/carol/x, also /home/user/.config and /home/alice/a; "
                             "keep D:\\Games\\NewWorld and /srv/data/ and C:\\Users\\";
    const std::string id = submit(p, p.tokenA, report_body("crash", desc));
    const auto r = service::bug_report_store().get(id);
    const std::string want = "Crash in C:\\Users\\<user>\\Documents\\log.txt and c:/users/<user>/x, also /home/<user>/.config and /home/<user>/a; "
                             "keep D:\\Games\\NewWorld and /srv/data/ and C:\\Users\\";
    check(r && r->description == want, "P19A9: personal paths redacted: " + (r ? r->description : std::string("none")));
    const std::string stored = read_all(p.dir / "bugreports" / id / "report.json");
    check(stored.find("Alice") == std::string::npos && stored.find("carol") == std::string::npos &&
              stored.find("alice") == std::string::npos,
          "P19A9: user names not on disk");
}

}  // namespace


void p20a_text_only(const Options&) {
    P19A p("p20a");
    json guest = json::parse(report_body());
    guest.erase("screenshot");
    const service::HttpResponse g = p.call("POST", "/v1/bugreports", p.tokenA, guest.dump());
    const json gd = body_of(g);
    check(g.status == 201 && gd.contains("id"), "P20A: text-only guest report is 201");
    const std::string gid = gd.value("id", "");
    const json view = body_of(p.call("GET", "/admin/v1/bugreports/" + gid, "", "", kAdminToken));
    check(view.contains("report") && view["report"].contains("screenshot") && view["report"]["screenshot"].is_null(),
          "P20A: text-only guest report view has screenshot null");
    check(p.call("GET", "/admin/v1/bugreports/" + gid + "/screenshot", "", "", kAdminToken).status == 404,
          "P20A: text-only guest screenshot is 404");
    json bad = guest;
    bad["screenshot"] = "nope";
    check(p.call("POST", "/v1/bugreports", p.tokenB, bad.dump()).status == 400, "P20A: screenshot that is not an object is still 400");
}

std::vector<Case> phase19a_cases() {
    return {
        {"P19A1_bugreport_auth", "Phase 19A: bug report submit needs a guest session; admin routes need the admin token", p19a1},
        {"P19A2_bugreport_validation", "Phase 19A: bad category, text length, image size, magic bytes, unknown keys, and paths are refused", p19a2},
        {"P19A3_bugreport_rate_limit", "Phase 19A: burst guard returns 429 with Retry-After, per session", p19a3},
        {"P19A4_bugreport_storage_round_trip", "Phase 19A: files written atomically, no token stored, index rebuilt after restart", p19a4},
        {"P19A5_bugreport_server_context", "Phase 19A: the server fills account, character, zone, position, and time", p19a5},
        {"P19A6_bugreport_admin", "Phase 19A: admin list, filter, view, screenshot, resolve, reopen, and delete", p19a6},
        {"P19A7_bugreport_id_traversal", "Phase 19A: bad ids and path traversal are refused", p19a7},
        {"P19A8_bugreport_caps", "Phase 19A: report count and byte caps return 507", p19a8},
        {"P19A9_bugreport_redact_paths", "Phase 19A: personal paths in the description are redacted before storing", p19a9},
        {"P20A3_text_only_guest_bugreport", "Phase 20A: a guest report without a screenshot is stored, and its screenshot route is 404", p20a_text_only},
    };
}

}  // namespace soulwarden::backend::tests

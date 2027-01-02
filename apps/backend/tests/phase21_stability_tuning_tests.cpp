// Phase 21: regression tests for quest-support off-thread caching (world-hang fix) and locked tuning defaults.

#include <chrono>
#include <future>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <unistd.h>
#include <nlohmann/json.hpp>

#include "server/http/admin_access.h"
#include "server/http/router.h"
#include "server/http/routes.h"
#include "server/http/services.h"
#include "state/store.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/server_host.h"
#include "world/solo_tuning.h"
#include "world/world.h"

namespace soulwarden::backend::tests {
namespace {

using json = nlohmann::json;
constexpr const char* kP21AdminToken = "p21-stability-tuning-admin-token-0123456789abcdef";

void p21_quest_support_off_thread_and_cached(const Options&) {
    service::RepServerOptions options;
    options.serverVersion = "test-version";
    ServerHost host(options);

    server::http::Router router;
    const server::http::Services services{host.store, "127.0.0.1:32210", "test-version", "", host.tables, host.world};
    server::http::AdminAccess access;
    check(access.add(kP21AdminToken, "76561198000000001"), "P21H1: admin token registered");
    server::http::register_admin_routes(router, services, access);

    // host.world is NOT ticking on a background thread here. GET /admin/v1/catalog/quest-support
    // must still succeed immediately (status 200) because it runs off the world thread and never blocks World::tick().
    service::HttpRequest req;
    req.method = "GET";
    req.path = "/admin/v1/catalog/quest-support";
    req.target = req.path;
    req.headers.emplace_back(server::http::kAdminTokenHeader, kP21AdminToken);

    std::string routeName;
    const auto r1 = router.dispatch(req, routeName);
    check(r1.status == 200 && !r1.body.empty(), "P21H1: GET /admin/v1/catalog/quest-support succeeds without blocking on world thread");

    // Start the world thread and run overlapping quest-support requests concurrently with /admin/v1/state.
    host.world.start_thread(std::chrono::milliseconds(5));
    auto fut1 = std::async(std::launch::async, [&] {
        std::string rn;
        return router.dispatch(req, rn);
    });
    auto fut2 = std::async(std::launch::async, [&] {
        std::string rn;
        return router.dispatch(req, rn);
    });

    service::HttpRequest stateReq;
    stateReq.method = "GET";
    stateReq.path = "/admin/v1/state";
    stateReq.target = stateReq.path;
    stateReq.headers.emplace_back(server::http::kAdminTokenHeader, kP21AdminToken);
    const auto t0 = std::chrono::steady_clock::now();
    std::string stateRoute;
    const auto stateResp = router.dispatch(stateReq, stateRoute);
    const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    check(stateResp.status == 200 && elapsedMs < 2000, "P21H1: GET /admin/v1/state responds immediately (<2s) while quest-support runs");

    const auto r2 = fut1.get();
    const auto r3 = fut2.get();
    check(r2.status == 200 && r3.status == 200 && r2.body == r1.body && r3.body == r1.body,
          "P21H1: concurrent GET /admin/v1/catalog/quest-support requests share cache and return identical JSON");
    host.world.stop_thread();
}

void p21_tuning_defaults_locked(const Options&) {
    service::RepServerOptions options;
    options.serverVersion = "test-version";
    ServerHost host(options);
    host.world.start_thread(std::chrono::milliseconds(5));

    server::http::Router router;
    const server::http::Services services{host.store, "127.0.0.1:32210", "test-version", "", host.tables, host.world};
    server::http::AdminAccess access;
    check(access.add(kP21AdminToken, "76561198000000001"), "P21T1: admin token registered");
    server::http::register_admin_routes(router, services, access);

    auto admin = [&](const char* method, const std::string& body) {
        service::HttpRequest req;
        req.method = method;
        req.path = "/admin/v1/tuning";
        req.target = req.path;
        req.body = body;
        req.headers.emplace_back(server::http::kAdminTokenHeader, kP21AdminToken);
        std::string routeName;
        return router.dispatch(req, routeName);
    };

    const auto get0 = admin("GET", "");
    check(get0.status == 200, "P21T1: GET /admin/v1/tuning returns 200");
    const json j0 = json::parse(get0.body)["tuning"];
    check(!j0.contains("ftuePrologue"), "P21T1: ftuePrologue removed from GET /admin/v1/tuning");
    check(j0.value("beachArrivalBaseline", false) && j0.value("restedXpEnabled", false),
          "P21T1: beachArrivalBaseline and restedXpEnabled report true");

    // Attempt to enable FTUE and disable beachArrivalBaseline / restedXpEnabled while adjusting restedXpAccrualMultiplier.
    const auto post = admin(
        "POST",
        R"({"ftuePrologue":true,"beachArrivalBaseline":false,"restedXpEnabled":false,"restedXpAccrualMultiplier":3.5})");
    check(post.status == 200, "P21T1: POST /admin/v1/tuning accepts payload and ignores locked flags");
    const json j1 = json::parse(post.body)["tuning"];
    check(!j1.contains("ftuePrologue") && !host.world.solo_tuning().ftuePrologue, "P21T1: ftuePrologue stays false and omitted");
    check(j1.value("beachArrivalBaseline", false) && host.world.solo_tuning().beachArrivalBaseline,
          "P21T1: beachArrivalBaseline ignores false and stays true");
    check(j1.value("restedXpEnabled", false) && host.world.solo_tuning().restedXpEnabled,
          "P21T1: restedXpEnabled ignores false and stays true");
    check(j1.value("restedXpAccrualMultiplier", 0.0) > 3.49 && j1.value("restedXpAccrualMultiplier", 0.0) < 3.51,
          "P21T1: restedXpAccrualMultiplier remains adjustable");

    // Persisted file with legacy false/true values can never override after restart.
    const auto tmp = std::filesystem::temp_directory_path()
                     / ("sw_p21t1_" + std::to_string(static_cast<long long>(::getpid())) + ".json");
    {
        std::ofstream out(tmp);
        out << R"({"preset":"custom","ftuePrologue":true,"beachArrivalBaseline":false,"restedXpEnabled":false,"restedXpAccrualMultiplier":4.0})";
    }
    world::SoloTuning loaded;
    std::string err;
    check(world::load_solo_tuning(tmp, loaded, err) && !loaded.ftuePrologue && loaded.beachArrivalBaseline && loaded.restedXpEnabled
              && loaded.restedXpAccrualMultiplier > 3.99F && loaded.restedXpAccrualMultiplier < 4.01F,
          "P21T1: load_solo_tuning enforces defaults across restart while keeping restedXpAccrualMultiplier");
    std::filesystem::remove(tmp);

    host.world.stop_thread();
}

} // namespace

std::vector<Case> phase21_stability_tuning_cases() {
    return {
        {"P21H1", "Phase 21: GET /admin/v1/catalog/quest-support runs off-thread and caches without starving World::tick",
         p21_quest_support_off_thread_and_cached},
        {"P21T1", "Phase 21: FTUE option removed; beachArrivalBaseline and restedXpEnabled locked true across POST and restart",
         p21_tuning_defaults_locked},
    };
}

} // namespace soulwarden::backend::tests

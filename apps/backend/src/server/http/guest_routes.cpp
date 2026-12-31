#include <fstream>
#include <string>

#include <nlohmann/json.hpp>

#include "core/logging/log.h"
#include "server/http/routes.h"
#include "service/guest_auth.h"
#include "service/patch_manifest.h"

namespace soulwarden::backend::server::http {
namespace {

using nlohmann::json;

service::HttpResponse post_auth_login(const Services& services, const RouteContext& context) {
    if (!context.request.host.empty()) {
        return json_reply(403, R"({"error":"forbidden"})");
    }
    if (services.guestAuth == nullptr) {
        return json_reply(500, R"({"error":"auth_unavailable"})");
    }
    const json body = json::parse(context.request.body, nullptr, false);
    if (!body.is_object()
        || !body.contains("username") || !body["username"].is_string()
        || !body.contains("password") || !body["password"].is_string()) {
        return json_reply(400, R"({"error":"invalid_request","message":"Expected JSON object with string username and password."})");
    }
    const std::string username = body["username"].get<std::string>();
    const std::string password = body["password"].get<std::string>();
    if (username.empty() || password.empty()) {
        return json_reply(400, R"({"error":"invalid_request","message":"Username and password are required."})");
    }
    const auto account = services.store.find_guest_by_username(username);
    if (!account.has_value()) {
        return json_reply(401, R"({"error":"invalid_credentials","message":"Invalid username or password."})");
    }
    if (!account->enabled) {
        return json_reply(403, R"({"error":"account_disabled","message":"This guest account is disabled."})");
    }
    if (!service::GuestAuth::verify_password(password, account->passwordHash)) {
        return json_reply(401, R"({"error":"invalid_credentials","message":"Invalid username or password."})");
    }
    (void)services.store.update_guest_last_login(account->accountId, service::GuestAuth::now_ns());
    const service::GuestSession session = services.guestAuth->create_session(*account);
    log::write("auth: guest '%s' signed in (steamId=%s)", account->username.c_str(), account->steamId.c_str());
    const json reply = {
        {"ok", true},
        {"sessionToken", session.token},
        {"steamId", session.steamId},
        {"displayName", session.displayName},
        {"username", session.username},
        {"expiresAt", session.expiresAtSec},
    };
    return json_reply(200, reply.dump());
}

service::HttpResponse post_auth_logout(const Services& services, const RouteContext& context) {
    if (!context.request.host.empty()) {
        return json_reply(403, R"({"error":"forbidden"})");
    }
    if (services.guestAuth == nullptr) {
        return json_reply(500, R"({"error":"auth_unavailable"})");
    }
    std::string token = service::GuestAuth::extract_session_token(context.request);
    if (token.empty() && !context.request.body.empty()) {
        const json body = json::parse(context.request.body, nullptr, false);
        if (!body.is_object()) {
            return json_reply(400, R"({"error":"invalid_request","message":"Expected JSON object."})");
        }
        if (body.contains("sessionToken")) {
            if (!body["sessionToken"].is_string()) {
                return json_reply(400, R"({"error":"invalid_request","message":"sessionToken must be a string."})");
            }
            token = body["sessionToken"].get<std::string>();
        }
    }
    if (!token.empty()) {
        services.guestAuth->revoke_session(token);
    }
    return json_reply(200, R"({"ok":true})");
}

service::HttpResponse get_auth_me(const Services& services, const RouteContext& context) {
    if (!context.request.host.empty()) {
        return json_reply(403, R"({"error":"forbidden"})");
    }
    if (services.guestAuth == nullptr) {
        return json_reply(500, R"({"error":"auth_unavailable"})");
    }
    const std::string token = service::GuestAuth::extract_session_token(context.request);
    const auto session = services.guestAuth->lookup_session(token);
    if (!session.has_value()) {
        return json_reply(401, R"({"authenticated":false,"error":"unauthorized"})");
    }
    const json reply = {
        {"authenticated", true},
        {"username", session->username},
        {"steamId", session->steamId},
        {"displayName", session->displayName},
        {"expiresAt", session->expiresAtSec},
    };
    return json_reply(200, reply.dump());
}

service::HttpResponse get_client_manifest(const Services& services, const RouteContext& context) {
    if (!context.request.host.empty()) {
        return json_reply(403, R"({"error":"forbidden"})");
    }
    const bool requireGuestAuth =
        services.guestAuth != nullptr && services.guestAuth->require_guest_auth(services.store);
    json patchFiles = json::array();
    std::string serverVersion = "unknown-schema" + std::to_string(services.store.schema_version());
    if (services.patchManifest != nullptr) {
        serverVersion = services.patchManifest->server_version();
        for (const auto& info : services.patchManifest->list_patch_files()) {
            patchFiles.push_back({
                {"name", info.name},
                {"installPath", info.installPath},
                {"sizeBytes", info.sizeBytes},
                {"sha256", info.sha256},
                {"url", info.url},
            });
        }
    }
    // Platform-scoped Linux list. Kept out of "patchFiles" so existing Windows Guest
    // Launchers (which read only "patchFiles") never download Linux scripts.
    json linuxFiles = json::array();
    if (services.patchManifest != nullptr) {
        for (const auto& info : services.patchManifest->list_linux_files()) {
            linuxFiles.push_back({
                {"name", info.name},
                {"installPath", info.installPath},
                {"sizeBytes", info.sizeBytes},
                {"sha256", info.sha256},
                {"url", info.url},
                {"platform", info.name == "steam_api64.dll" ? "common" : "linux"},
            });
        }
    }
    const json reply = {
        {"serverVersion", serverVersion},
        {"schemaVersion", services.store.schema_version()},
        {"requiredClientBuild", service::kRequiredClientBuild},
        {"requiredExePath", service::kRequiredExePath},
        {"requiredExeSha256", service::kRequiredExeSha256},
        {"requireGuestAuth", requireGuestAuth},
        {"patchFiles", std::move(patchFiles)},
        {"linuxFiles", std::move(linuxFiles)},
    };
    return json_reply(200, reply.dump());
}

service::HttpResponse get_client_file(const Services& services, const RouteContext& context) {
    if (!context.request.host.empty()) {
        return json_reply(403, R"({"error":"forbidden"})");
    }
    if (services.patchManifest == nullptr) {
        return json_reply(404, R"({"error":"not_found"})");
    }
    const auto it = context.parameters.find("name");
    if (it == context.parameters.end()) {
        return json_reply(404, R"({"error":"not_found"})");
    }
    const auto info = services.patchManifest->resolve_whitelisted_file(it->second);
    if (!info.has_value()) {
        return json_reply(404, R"({"error":"not_found"})");
    }
    std::ifstream file(info->diskPath, std::ios::binary);
    if (!file.is_open()) {
        return json_reply(404, R"({"error":"not_found"})");
    }
    std::string bytes(static_cast<std::size_t>(info->sizeBytes), char{});
    if (info->sizeBytes > 0) {
        file.read(bytes.data(), static_cast<std::streamsize>(info->sizeBytes));
        if (static_cast<std::uint64_t>(file.gcount()) != info->sizeBytes) {
            return json_reply(500, R"({"error":"read_failed"})");
        }
    }
    service::HttpResponse response;
    response.status = 200;
    response.contentType = "application/octet-stream";
    response.headers.push_back({"X-Soulwarden-Sha256", info->sha256});
    response.headers.push_back({"Cache-Control", "no-store"});
    response.body = std::move(bytes);
    return response;
}

} // namespace

void register_guest_routes(Router& router, const Services& services) {
    const auto bind = [&services](service::HttpResponse (*handler)(const Services&, const RouteContext&)) {
        return [&services, handler](const RouteContext& context) { return handler(services, context); };
    };
    router.add("POST", "", "/v1/auth/login", "auth.login", bind(post_auth_login));
    router.add("POST", "", "/v1/auth/logout", "auth.logout", bind(post_auth_logout));
    router.add("GET", "", "/v1/auth/me", "auth.me", bind(get_auth_me));
    router.add("GET", "", "/v1/client/manifest.json", "client.manifest", bind(get_client_manifest));
    router.add("GET", "", "/v1/client/files/{name}", "client.file", bind(get_client_file));
    register_guest_pvp_routes(router, services);
    register_guest_market_routes(router, services);
    register_bug_report_guest_routes(router, services);
}

} // namespace soulwarden::backend::server::http

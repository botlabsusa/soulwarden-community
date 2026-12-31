// Phase 19A: bug report endpoints.
//
// Guest (the guest session of the player, X-Soulwarden-Session or Authorization: Bearer; never an admin token):
//   POST /v1/bugreports
// Admin (X-Soulwarden-Admin, as the other /admin/v1 routes):
//   POST   /admin/v1/bugreports                  (Phase 19D: file a report as a character of the admin account)
//   GET    /admin/v1/bugreports?status=open|resolved|all
//   GET    /admin/v1/bugreports/{id}
//   GET    /admin/v1/bugreports/{id}/screenshot
//   POST   /admin/v1/bugreports/{id}/resolve      (optional {"note": "..."})
//   POST   /admin/v1/bugreports/{id}/reopen
//   DELETE /admin/v1/bugreports/{id}              (also POST /admin/v1/bugreports/{id}/delete)
//
// The server fills the account, character, zone, position, and time of a report itself. No token is stored.

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "core/encoding/base64.h"
#include "core/logging/log.h"
#include "gamedata/territory_data.h"
#include "server/http/admin_access.h"
#include "server/http/routes.h"
#include "server/http/services.h"
#include "service/bug_reports.h"
#include "service/guest_auth.h"
#include "world/world.h"

namespace soulwarden::backend::server::http {
namespace {

using nlohmann::json;

constexpr std::size_t kMaxDescriptionChars = 4000;
constexpr std::size_t kMaxNoteChars = 1000;
constexpr std::size_t kMaxClientFieldChars = 64;
constexpr std::size_t kMaxImageBytes = service::BugReportStore::kMaxImageBytes;
/** Base64 of 3 MiB is 4 MiB; the rest is for the JSON and the description. */
constexpr std::size_t kMaxGuestBodyBytes = 4U * 1024U * 1024U + 64U * 1024U;
constexpr std::size_t kMaxAdminBodyBytes = 16U * 1024U;

constexpr std::size_t kReportsPerWindow = 3;
constexpr std::chrono::minutes kRateWindow{10};
constexpr std::chrono::seconds kBurstGap{10};

/** Per guest session: the times of the stored reports in the last 10 minutes. */
class BugReportRateLimiter {
public:
    /** @return 0 when allowed, else the seconds to wait. */
    std::int64_t check(const std::string& token, std::chrono::steady_clock::time_point now) {
        const std::lock_guard<std::mutex> lock(m_mutex);
        if (m_windows.size() > 1024) {
            for (auto it = m_windows.begin(); it != m_windows.end();) {
                if (it->second.empty() || now - it->second.back() >= kRateWindow) {
                    it = m_windows.erase(it);
                } else {
                    ++it;
                }
            }
        }
        std::deque<std::chrono::steady_clock::time_point>& window = m_windows[token];
        while (!window.empty() && now - window.front() >= kRateWindow) {
            window.pop_front();
        }
        if (!window.empty() && now - window.back() < kBurstGap) {
            const auto wait = std::chrono::duration_cast<std::chrono::seconds>(kBurstGap - (now - window.back())).count();
            return std::max<std::int64_t>(1, wait + 1);
        }
        if (window.size() >= kReportsPerWindow) {
            const auto wait = std::chrono::duration_cast<std::chrono::seconds>(kRateWindow - (now - window.front())).count();
            return std::max<std::int64_t>(1, wait + 1);
        }
        return 0;
    }

    void clear() {
        const std::lock_guard<std::mutex> lock(m_mutex);
        m_windows.clear();
    }

    void record(const std::string& token, std::chrono::steady_clock::time_point now) {
        const std::lock_guard<std::mutex> lock(m_mutex);
        m_windows[token].push_back(now);
    }

private:
    std::mutex m_mutex;
    std::unordered_map<std::string, std::deque<std::chrono::steady_clock::time_point>> m_windows;
};

BugReportRateLimiter& rate_limiter() {
    static BugReportRateLimiter limiter;
    return limiter;
}

service::HttpResponse error_reply(int status, const char* error, const std::string& message) {
    return json_reply(status, json{{"ok", false}, {"error", error}, {"message", message}}.dump());
}

// ---------- text checks ----------

/** @return The number of UTF-8 characters, or no value when the text is not valid UTF-8 or has control characters other than \n, \r, \t. */
std::optional<std::size_t> utf8_length(const std::string& text, bool allowNewlines) {
    std::size_t count = 0;
    for (std::size_t i = 0; i < text.size();) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        std::size_t len = 0;
        if (c < 0x80) {
            len = 1;
            if (c < 0x20 && !(allowNewlines && (c == '\n' || c == '\r' || c == '\t'))) {
                return std::nullopt;
            }
            if (c == 0x7F) {
                return std::nullopt;
            }
        } else if ((c & 0xE0) == 0xC0) {
            len = 2;
        } else if ((c & 0xF0) == 0xE0) {
            len = 3;
        } else if ((c & 0xF8) == 0xF0) {
            len = 4;
        } else {
            return std::nullopt;
        }
        if (i + len > text.size()) {
            return std::nullopt;
        }
        for (std::size_t k = 1; k < len; ++k) {
            if ((static_cast<unsigned char>(text[i + k]) & 0xC0) != 0x80) {
                return std::nullopt;
            }
        }
        i += len;
        ++count;
    }
    return count;
}

bool is_word(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

bool starts_with_at(const std::string& text, std::size_t at, const char* prefix) {
    const std::string p(prefix);
    return text.compare(at, p.size(), p) == 0;
}

/**
 * @return True when the text looks like a filesystem path: a Windows drive (C:\ or C:/), a UNC path (\\), a home
 * path (~/), a parent path (../ or ..\), a file: URL, or an absolute Unix path under a known root.
 */
bool looks_like_path(const std::string& text) {
    static const char* kRoots[] = {"/home/", "/root/", "/Users/", "/users/", "/tmp/", "/var/", "/etc/", "/mnt/",
                                   "/media/", "/opt/", "/usr/", "/srv/", "/run/", "/Volumes/"};
    for (std::size_t i = 0; i < text.size(); ++i) {
        const bool boundary = i == 0 || !is_word(text[i - 1]);
        if (boundary && i + 2 < text.size() && ((text[i] >= 'A' && text[i] <= 'Z') || (text[i] >= 'a' && text[i] <= 'z')) &&
            text[i + 1] == ':' && (text[i + 2] == '\\' || text[i + 2] == '/')) {
            return true;
        }
        if (starts_with_at(text, i, "\\\\") || starts_with_at(text, i, "../") || starts_with_at(text, i, "..\\") ||
            starts_with_at(text, i, "file://")) {
            return true;
        }
        if (boundary && text[i] == '~' && i + 1 < text.size() && text[i + 1] == '/') {
            return true;
        }
        if (boundary && text[i] == '/') {
            for (const char* root : kRoots) {
                if (starts_with_at(text, i, root)) {
                    return true;
                }
            }
        }
    }
    return false;
}



bool starts_with_ci(const std::string& text, std::size_t at, const char* prefix) {
    for (std::size_t k = 0; prefix[k] != '\0'; ++k) {
        if (at + k >= text.size()) {
            return false;
        }
        char a = text[at + k];
        char b = prefix[k];
        if (a >= 'A' && a <= 'Z') {
            a = static_cast<char>(a - 'A' + 'a');
        }
        if (b >= 'A' && b <= 'Z') {
            b = static_cast<char>(b - 'A' + 'a');
        }
        if (a != b) {
            return false;
        }
    }
    return true;
}

/**
 * Phase 19A: hides the user name in personal paths of a description: "C:\Users\<name>\" (either slash, any case)
 * becomes "C:\Users\<user>\", and "/home/<name>/" becomes "/home/<user>/". Other text is not changed.
 */
std::string redact_personal_paths(const std::string& text) {
    std::string out;
    std::size_t i = 0;
    while (i < text.size()) {
        const bool boundary = i == 0 || !is_word(text[i - 1]);
        std::size_t prefixLen = 0;
        char sep = '\0';
        if (boundary && i + 3 < text.size() && ((text[i] >= 'A' && text[i] <= 'Z') || (text[i] >= 'a' && text[i] <= 'z')) &&
            text[i + 1] == ':' && (text[i + 2] == '\\' || text[i + 2] == '/')) {
            sep = text[i + 2];
            const std::string users = sep == '/' ? "users/" : "users\\";
            if (starts_with_ci(text, i + 3, users.c_str())) {
                prefixLen = 3 + 6;
            }
        } else if (boundary && text[i] == '/' && starts_with_ci(text, i, "/home/")) {
            sep = '/';
            prefixLen = 6;
        }
        if (prefixLen != 0) {
            const std::size_t nameStart = i + prefixLen;
            std::size_t end = nameStart;
            while (end < text.size() && text[end] != sep && text[end] != '\n' && text[end] != '\r') {
                ++end;
            }
            if (end < text.size() && text[end] == sep && end > nameStart) {
                out.append(text, i, prefixLen);
                out += "<user>";
                i = end;  // the closing separator is copied by the next loop step
                continue;
            }
        }
        out += text[i];
        ++i;
    }
    return out;
}

std::string trim(const std::string& text) {
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) {
        return {};
    }
    const auto last = text.find_last_not_of(" \t\r\n");
    return text.substr(first, last - first + 1);
}

bool only_keys(const json& doc, const std::vector<std::string>& allowed, std::string& unknown) {
    for (const auto& [key, value] : doc.items()) {
        if (std::find(allowed.begin(), allowed.end(), key) == allowed.end()) {
            unknown = key;
            return false;
        }
    }
    return true;
}

bool is_jpeg(const std::string& d) {
    return d.size() >= 3 && static_cast<unsigned char>(d[0]) == 0xFF && static_cast<unsigned char>(d[1]) == 0xD8 &&
           static_cast<unsigned char>(d[2]) == 0xFF;
}

bool is_png(const std::string& d) {
    static const unsigned char kPng[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    if (d.size() < 8) {
        return false;
    }
    for (std::size_t i = 0; i < 8; ++i) {
        if (static_cast<unsigned char>(d[i]) != kPng[i]) {
            return false;
        }
    }
    return true;
}

// ---------- JSON views ----------

std::string preview(const std::string& text) {
    std::string flat = text;
    std::replace(flat.begin(), flat.end(), '\n', ' ');
    std::replace(flat.begin(), flat.end(), '\r', ' ');
    if (flat.size() <= 160) {
        return flat;
    }
    std::size_t cut = 160;
    while (cut > 0 && (static_cast<unsigned char>(flat[cut]) & 0xC0) == 0x80) {
        --cut;
    }
    return flat.substr(0, cut) + "...";
}

json summary_json(const service::BugReport& r) {
    return json{{"id", r.id},
                {"status", r.status},
                {"category", r.category},
                {"createdAt", r.createdAt},
                {"resolvedAt", r.resolvedAt},
                {"account", r.accountUsername},
                {"character", r.characterName},
                {"level", r.level},
                {"territoryId", r.territoryId},
                {"territory", r.territoryName},
                {"descriptionPreview", preview(r.description)},
                {"launcherKind", r.launcherKind},
                {"launcherVersion", r.launcherVersion},
                {"source", r.source.empty() ? "guest" : r.source},
                {"screenshotMime", r.screenshotMime},
                {"screenshotBytes", r.screenshotBytes}};
}

json detail_json(const service::BugReport& r) {
    json position = nullptr;
    if (r.hasPosition) {
        position = {{"x", r.x}, {"y", r.y}, {"z", r.z}};
    }
    return json{{"id", r.id},
                {"status", r.status},
                {"category", r.category},
                {"description", r.description},
                {"createdAt", r.createdAt},
                {"resolvedAt", r.resolvedAt},
                {"resolutionNote", r.resolutionNote},
                {"account", {{"username", r.accountUsername}}},
                {"character", {{"name", r.characterName}, {"inWorld", r.inWorld}}},
                {"zone", {{"level", r.level}, {"territoryId", r.territoryId}, {"territory", r.territoryName}}},
                {"position", position},
                {"client", {{"launcherVersion", r.launcherVersion}, {"launcherKind", r.launcherKind}, {"clientBuild", r.clientBuild}}},
                {"source", r.source.empty() ? "guest" : r.source},
                {"screenshot", r.screenshotBytes == 0 && r.screenshotMime.empty()
                                    ? json(nullptr)
                                    : json{{"mime", r.screenshotMime}, {"bytes", r.screenshotBytes}, {"url", "/admin/v1/bugreports/" + r.id + "/screenshot"}}}};
}

// ---------- guest ----------

/** The in-world context of the account of a Steam id. World thread. */
void fill_world_context(world::World& target, const std::string& steamId, service::BugReport& report) {
    const auto account = target.store().find_account_of_steam_id(steamId);
    if (!account) {
        return;
    }
    const state::Character* chosen = nullptr;
    const world::Entity* chosenEntity = nullptr;
    int best = 0;
    const auto characters = target.store().list_characters(account->personaId);
    for (const state::Character& character : characters) {
        const world::Entity* entity = target.find_character(character.characterId);
        if (entity == nullptr) {
            continue;
        }
        const int score = entity->owner != 0 ? 2 : 1;
        if (score > best) {
            chosen = &character;
            chosenEntity = entity;
            best = score;
        }
    }
    if (chosen == nullptr) {
        if (characters.size() == 1) {
            report.characterName = characters.front().name;
        }
        return;
    }
    report.characterName = chosen->name;
    report.inWorld = chosenEntity->owner != 0;
    report.hasPosition = true;
    report.x = chosenEntity->position.x;
    report.y = chosenEntity->position.y;
    report.z = chosenEntity->position.z;
    if (const world::SpaceLevel* level = target.level_of(chosenEntity->space)) {
        report.level = level->level;
    }
    report.territoryId = target.territory_of(*chosenEntity);
    if (report.territoryId != 0) {
        if (const auto* row = gamedata::TerritoryData::defaults().find_settlement(report.territoryId)) {
            report.territoryName = row->name;
        }
    }
}

/**
 * Phase 19D: the validation shared by the guest endpoint and the admin filing endpoint: JSON object, allowed keys,
 * category, description (1 to 4000 characters, personal paths redacted), screenshot (mime, base64, 3 MiB, magic bytes),
 * and client fields. @return An error reply, or no value when the report and image are filled.
 */
std::optional<service::HttpResponse> parse_bug_report_body(const std::string& body, const std::vector<std::string>& allowedKeys,
                                                         service::BugReport& report, std::string& image) {
    const json doc = json::parse(body, nullptr, false);
    if (!doc.is_object()) {
        return std::optional<service::HttpResponse>(error_reply(400, "bad_request", "The body must be a JSON object."));
    }
    std::string unknown;
    if (!only_keys(doc, allowedKeys, unknown)) {
        return std::optional<service::HttpResponse>(error_reply(400, "unknown_key", "Unknown key: " + (looks_like_path(unknown) ? std::string("(path)") : unknown.substr(0, 40))));
    }
    if (!doc.contains("category") || !doc["category"].is_string()) {
        return std::optional<service::HttpResponse>(error_reply(400, "bad_category", "category must be one of bug, quest, pvp, crash, other."));
    }
    report.category = doc["category"].get<std::string>();
    if (report.category != "bug" && report.category != "quest" && report.category != "pvp" && report.category != "crash" &&
        report.category != "other") {
        return std::optional<service::HttpResponse>(error_reply(400, "bad_category", "category must be one of bug, quest, pvp, crash, other."));
    }
    if (!doc.contains("description") || !doc["description"].is_string()) {
        return std::optional<service::HttpResponse>(error_reply(400, "bad_description", "description must be text of 1 to 4000 characters."));
    }
    report.description = trim(doc["description"].get<std::string>());
    report.description = redact_personal_paths(report.description);
    const auto descLen = utf8_length(report.description, true);
    if (!descLen || *descLen == 0 || *descLen > kMaxDescriptionChars) {
        return std::optional<service::HttpResponse>(error_reply(400, "bad_description", "description must be text of 1 to 4000 characters."));
    }
    // Phase 20A: the screenshot is optional. When it is present, the checks below are unchanged.
    if (!doc.contains("screenshot") || doc["screenshot"].is_null()) {
        report.screenshotMime.clear();
        image.clear();
    } else if (!doc["screenshot"].is_object()) {
        return std::optional<service::HttpResponse>(error_reply(400, "bad_screenshot", "screenshot must be {mime, data}."));
    } else {
    const json& shot = doc["screenshot"];
    if (!only_keys(shot, {"mime", "data"}, unknown)) {
        return std::optional<service::HttpResponse>(error_reply(400, "unknown_key", "Unknown key in screenshot."));
    }
    if (!shot.contains("mime") || !shot["mime"].is_string() || !shot.contains("data") || !shot["data"].is_string()) {
        return std::optional<service::HttpResponse>(error_reply(400, "bad_screenshot", "screenshot must be {mime, data}."));
    }
    report.screenshotMime = shot["mime"].get<std::string>();
    if (report.screenshotMime != "image/jpeg" && report.screenshotMime != "image/png") {
        return std::optional<service::HttpResponse>(error_reply(400, "bad_screenshot", "screenshot.mime must be image/jpeg or image/png."));
    }
    const std::string& data = shot["data"].get_ref<const std::string&>();
    if (data.size() > ((kMaxImageBytes + 2) / 3) * 4) {
        return std::optional<service::HttpResponse>(error_reply(413, "too_large", "The screenshot is too large: at most 3 MiB."));
    }
    if (!encoding::base64_decode(data, image) || image.empty()) {
        return std::optional<service::HttpResponse>(error_reply(400, "bad_screenshot", "screenshot.data must be base64 image data."));
    }
    if (image.size() > kMaxImageBytes) {
        return std::optional<service::HttpResponse>(error_reply(413, "too_large", "The screenshot is too large: at most 3 MiB."));
    }
    if ((report.screenshotMime == "image/jpeg" && !is_jpeg(image)) || (report.screenshotMime == "image/png" && !is_png(image))) {
        return std::optional<service::HttpResponse>(error_reply(400, "bad_image", "The screenshot bytes do not match its mime type."));
    }
    }
    if (doc.contains("client")) {
        const json& client = doc["client"];
        if (!client.is_object()) {
            return std::optional<service::HttpResponse>(error_reply(400, "bad_client", "client must be an object."));
        }
        if (!only_keys(client, {"launcherVersion", "launcherKind", "clientBuild"}, unknown)) {
            return std::optional<service::HttpResponse>(error_reply(400, "unknown_key", "Unknown key in client."));
        }
        for (const char* key : {"launcherVersion", "launcherKind", "clientBuild"}) {
            if (!client.contains(key)) {
                continue;
            }
            if (!client[key].is_string()) {
                return std::optional<service::HttpResponse>(error_reply(400, "bad_client", std::string("client.") + key + " must be text."));
            }
            const std::string value = client[key].get<std::string>();
            const auto len = utf8_length(value, false);
            if (!len || *len > kMaxClientFieldChars) {
                return std::optional<service::HttpResponse>(error_reply(400, "bad_client", std::string("client.") + key + " must be at most 64 characters."));
            }
            if (looks_like_path(value)) {
                return std::optional<service::HttpResponse>(error_reply(400, "path_rejected", std::string("client.") + key + " must not be a file path."));
            }
            if (std::string(key) == "launcherVersion") {
                report.launcherVersion = value;
            } else if (std::string(key) == "launcherKind") {
                report.launcherKind = value;
            } else {
                report.clientBuild = value;
            }
        }
        if (!report.launcherKind.empty() && report.launcherKind != "windows-guest" && report.launcherKind != "linux-guest" &&
            report.launcherKind != "admin") {
            return std::optional<service::HttpResponse>(error_reply(400, "bad_client", "client.launcherKind must be windows-guest, linux-guest, or admin."));
        }
    }
    return std::nullopt;
}

service::HttpResponse post_bug_report(const Services& services, const RouteContext& context) {
    const service::HttpRequest& request = context.request;
    if (!request.host.empty()) {
        return json_reply(403, R"({"error":"forbidden"})");
    }
    if (services.guestAuth == nullptr) {
        return error_reply(500, "auth_unavailable", "Guest sign-in is not available.");
    }
    const std::string token = service::GuestAuth::extract_session_token(request);
    const auto session = token.empty() ? std::nullopt : services.guestAuth->lookup_session(token);
    if (!session.has_value()) {
        return error_reply(401, "unauthorized", "Sign in with the launcher first.");
    }
    if (request.body.size() > kMaxGuestBodyBytes) {
        return error_reply(413, "too_large", "The report is too large: at most 3 MiB of image.");
    }
    const auto now = std::chrono::steady_clock::now();
    if (const std::int64_t wait = rate_limiter().check(token, now); wait > 0) {
        auto reply = error_reply(429, "rate_limited", "Too many bug reports: at most 3 in 10 minutes, and 1 in 10 seconds.");
        reply.headers.push_back({"Retry-After", std::to_string(wait)});
        return reply;
    }
    service::BugReport report;
    std::string image;
    if (auto bad = parse_bug_report_body(request.body, {"category", "description", "screenshot", "client"}, report, image)) {
        return *bad;
    }

    // Server-filled context.
    report.accountUsername = session->username;
    world::CallStatus status = world::CallStatus::done;
    (void)services.world.call<int>(
        [&](world::World& target) {
            fill_world_context(target, session->steamId, report);
            return 0;
        },
        kWorldCallLimit, &status);

    service::BugReportStore& store = service::bug_report_store();
    if (!store.is_open()) {
        return error_reply(500, "storage_unavailable", "Bug report storage is not available.");
    }
    const auto result = store.add(report, image);
    if (result == service::BugReportStore::AddResult::full) {
        return error_reply(507, "storage_full", "Bug report storage is full. The admin must delete old reports.");
    }
    if (result != service::BugReportStore::AddResult::stored) {
        return error_reply(500, "storage_error", "The report could not be stored.");
    }
    rate_limiter().record(token, std::chrono::steady_clock::now());
    log::write("bug reports: stored %s category=%s account=%s character=%s image=%zu bytes launcher=%s", report.id.c_str(),
               report.category.c_str(), report.accountUsername.c_str(), report.characterName.c_str(), image.size(),
               report.launcherKind.c_str());
    service::HttpResponse reply = json_reply(201, json{{"ok", true}, {"id", report.id}}.dump());
    return reply;
}


// ---------- admin ----------

std::optional<std::string> admin_caller(const AdminAccess& access, const RouteContext& context, service::HttpResponse& refusal) {
    const service::HttpRequest& request = context.request;
    if (!request.host.empty() || !request.header("Origin").empty()) {
        refusal = json_reply(403, R"({"error":"forbidden"})");
        return std::nullopt;
    }
    auto steamId = access.steam_id(request);
    if (!steamId) {
        refusal = json_reply(401, R"({"error":"no access"})");
    }
    return steamId;
}

// ---------- admin filing (Phase 19D) ----------

enum class AdminCharacterLookup { owned, missing };

struct AdminCharacterContext {
    AdminCharacterLookup lookup{AdminCharacterLookup::missing};
    std::string accountUsername;
};

/** World thread: checks that the character belongs to the account of the admin token and fills the report context. */
AdminCharacterContext fill_admin_character_context(world::World& target, const std::string& steamId, const std::string& characterId,
                                                   service::BugReport& report) {
    AdminCharacterContext result;
    const auto account = target.store().find_account_of_steam_id(steamId);
    const auto row = account ? target.store().find_character(characterId) : std::nullopt;
    if (!account || !row || row->personaId != account->personaId) {
        return result;
    }
    result.lookup = AdminCharacterLookup::owned;
    if (const auto guest = target.store().find_guest_by_steam_id(steamId)) {
        result.accountUsername = guest->username;
    } else {
        result.accountUsername = account->personaName;
    }
    report.characterName = row->name;
    if (const world::Entity* entity = target.find_character(characterId)) {
        report.inWorld = entity->owner != 0;
        report.hasPosition = true;
        report.x = entity->position.x;
        report.y = entity->position.y;
        report.z = entity->position.z;
        if (const world::SpaceLevel* level = target.level_of(entity->space)) {
            report.level = level->level;
        }
        report.territoryId = target.territory_of(*entity);
        if (report.territoryId != 0) {
            if (const auto* territory = gamedata::TerritoryData::defaults().find_settlement(report.territoryId)) {
                report.territoryName = territory->name;
            }
        }
    }
    return result;
}

service::HttpResponse post_admin_bug_report(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    const auto steamId = admin_caller(access, context, refusal);
    if (!steamId) {
        return refusal;
    }
    const service::HttpRequest& request = context.request;
    if (request.body.size() > kMaxGuestBodyBytes) {
        return error_reply(413, "too_large", "The report is too large: at most 3 MiB of image.");
    }
    // Rate limit per admin token, with the same limits as guests. The key is a hash, so the token is not kept.
    const std::string rateKey = "admin:" + request.header(kAdminTokenHeader);
    const auto now = std::chrono::steady_clock::now();
    if (const std::int64_t wait = rate_limiter().check(rateKey, now); wait > 0) {
        auto reply = error_reply(429, "rate_limited", "Too many bug reports: at most 3 in 10 minutes, and 1 in 10 seconds.");
        reply.headers.push_back({"Retry-After", std::to_string(wait)});
        return reply;
    }
    service::BugReport report;
    std::string image;
    if (auto bad = parse_bug_report_body(request.body, {"category", "description", "screenshot", "client", "character"}, report, image)) {
        return *bad;
    }
    const json doc = json::parse(request.body, nullptr, false);
    if (!doc.contains("character") || !doc["character"].is_string() || doc["character"].get<std::string>().empty() ||
        doc["character"].get<std::string>().size() > 64) {
        return error_reply(400, "bad_character", "character must be the id of a character of the admin account.");
    }
    const std::string characterId = doc["character"].get<std::string>();
    AdminCharacterContext found;
    world::CallStatus status = world::CallStatus::done;
    (void)services.world.call<int>(
        [&](world::World& target) {
            found = fill_admin_character_context(target, *steamId, characterId, report);
            return 0;
        },
        kWorldCallLimit, &status);
    if (status != world::CallStatus::done) {
        return error_reply(503, "world_unavailable", "The world did not answer. Try again.");
    }
    if (found.lookup != AdminCharacterLookup::owned) {
        return error_reply(404, "not_found", "The account of this start has no character with this id.");
    }
    report.accountUsername = found.accountUsername;
    report.source = "admin";
    report.launcherKind = "admin";

    service::BugReportStore& store = service::bug_report_store();
    if (!store.is_open()) {
        return error_reply(500, "storage_unavailable", "Bug report storage is not available.");
    }
    const auto result = store.add(report, image);
    if (result == service::BugReportStore::AddResult::full) {
        return error_reply(507, "storage_full", "Bug report storage is full. The admin must delete old reports.");
    }
    if (result != service::BugReportStore::AddResult::stored) {
        return error_reply(500, "storage_error", "The report could not be stored.");
    }
    rate_limiter().record(rateKey, std::chrono::steady_clock::now());
    log::write("bug reports: stored %s category=%s account=%s character=%s image=%zu bytes launcher=%s source=admin", report.id.c_str(),
               report.category.c_str(), report.accountUsername.c_str(), report.characterName.c_str(), image.size(),
               report.launcherKind.c_str());
    return json_reply(201, json{{"ok", true}, {"id", report.id}}.dump());
}

std::string query_value(const std::string& query, const std::string& key, bool& other) {
    std::string value;
    std::size_t start = 0;
    while (start <= query.size() && !query.empty()) {
        const std::size_t amp = query.find('&', start);
        const std::string part = query.substr(start, amp == std::string::npos ? std::string::npos : amp - start);
        const std::size_t eq = part.find('=');
        const std::string name = part.substr(0, eq);
        if (name == key && eq != std::string::npos) {
            value = part.substr(eq + 1);
        } else if (!part.empty()) {
            other = true;
        }
        if (amp == std::string::npos) {
            break;
        }
        start = amp + 1;
    }
    return value;
}

std::string param_id(const RouteContext& context) {
    const auto it = context.parameters.find("id");
    return it == context.parameters.end() ? std::string{} : it->second;
}

service::HttpResponse get_bug_reports(const Services&, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    if (!admin_caller(access, context, refusal)) {
        return refusal;
    }
    bool other = false;
    std::string status = query_value(context.request.query, "status", other);
    if (other) {
        return error_reply(400, "bad_query", "Only the query parameter status is allowed.");
    }
    if (status.empty()) {
        status = "all";
    }
    if (status != "open" && status != "resolved" && status != "all") {
        return error_reply(400, "bad_query", "status must be open, resolved, or all.");
    }
    service::BugReportStore& store = service::bug_report_store();
    json reports = json::array();
    std::size_t open = 0;
    for (const service::BugReport& r : store.list("all")) {
        if (r.status == "open") {
            ++open;
        }
    }
    for (const service::BugReport& r : store.list(status)) {
        reports.push_back(summary_json(r));
    }
    const json reply = {{"ok", true},
                        {"status", status},
                        {"count", reports.size()},
                        {"openCount", open},
                        {"reports", std::move(reports)},
                        {"storage",
                         {{"reports", store.count()},
                          {"bytes", store.total_bytes()},
                          {"maxReports", service::BugReportStore::kMaxReports},
                          {"maxBytes", service::BugReportStore::kMaxTotalBytes}}}};
    return json_reply(200, reply.dump());
}

service::HttpResponse get_bug_report(const Services&, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    if (!admin_caller(access, context, refusal)) {
        return refusal;
    }
    const std::string id = param_id(context);
    if (!service::BugReportStore::valid_id(id)) {
        return error_reply(400, "bad_id", "The report id is not valid.");
    }
    const auto report = service::bug_report_store().get(id);
    if (!report) {
        return error_reply(404, "not_found", "No report with this id.");
    }
    return json_reply(200, json{{"ok", true}, {"report", detail_json(*report)}}.dump());
}

service::HttpResponse get_bug_report_screenshot(const Services&, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    if (!admin_caller(access, context, refusal)) {
        return refusal;
    }
    const std::string id = param_id(context);
    if (!service::BugReportStore::valid_id(id)) {
        return error_reply(400, "bad_id", "The report id is not valid.");
    }
    std::string mime;
    const auto image = service::bug_report_store().screenshot(id, mime);
    if (!image) {
        return error_reply(404, "not_found", "No report with this id.");
    }
    service::HttpResponse reply;
    reply.status = 200;
    reply.contentType = mime == "image/png" ? "image/png" : "image/jpeg";
    reply.body = *image;
    reply.headers.push_back({"Cache-Control", "no-store"});
    return reply;
}

service::HttpResponse change_status(const AdminAccess& access, const RouteContext& context, bool resolved) {
    service::HttpResponse refusal;
    if (!admin_caller(access, context, refusal)) {
        return refusal;
    }
    const std::string id = param_id(context);
    if (!service::BugReportStore::valid_id(id)) {
        return error_reply(400, "bad_id", "The report id is not valid.");
    }
    std::string note;
    if (resolved && !trim(context.request.body).empty()) {
        if (context.request.body.size() > kMaxAdminBodyBytes) {
            return error_reply(413, "too_large", "The note is too long.");
        }
        const json doc = json::parse(context.request.body, nullptr, false);
        if (!doc.is_object()) {
            return error_reply(400, "bad_request", "The body must be a JSON object.");
        }
        std::string unknown;
        if (!only_keys(doc, {"note"}, unknown)) {
            return error_reply(400, "unknown_key", "Unknown key.");
        }
        if (doc.contains("note")) {
            if (!doc["note"].is_string()) {
                return error_reply(400, "bad_note", "note must be text.");
            }
            note = trim(doc["note"].get<std::string>());
            const auto len = utf8_length(note, true);
            if (!len || *len > kMaxNoteChars) {
                return error_reply(400, "bad_note", "note must be at most 1000 characters.");
            }
        }
    }
    service::BugReport updated;
    if (!service::bug_report_store().set_status(id, resolved, note, updated)) {
        return error_reply(404, "not_found", "No report with this id.");
    }
    log::write("bug reports: %s %s", resolved ? "resolved" : "reopened", id.c_str());
    return json_reply(200, json{{"ok", true}, {"report", detail_json(updated)}}.dump());
}

service::HttpResponse resolve_bug_report(const Services&, const AdminAccess& access, const RouteContext& context) {
    return change_status(access, context, true);
}

service::HttpResponse reopen_bug_report(const Services&, const AdminAccess& access, const RouteContext& context) {
    return change_status(access, context, false);
}

service::HttpResponse delete_bug_report(const Services&, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    if (!admin_caller(access, context, refusal)) {
        return refusal;
    }
    const std::string id = param_id(context);
    if (!service::BugReportStore::valid_id(id)) {
        return error_reply(400, "bad_id", "The report id is not valid.");
    }
    if (!service::bug_report_store().remove(id)) {
        return error_reply(404, "not_found", "No report with this id.");
    }
    log::write("bug reports: deleted %s", id.c_str());
    return json_reply(200, json{{"ok", true}, {"id", id}, {"deleted", true}}.dump());
}

}  // namespace

void register_bug_report_guest_routes(Router& router, const Services& services) {
    router.add("POST", "", "/v1/bugreports", "bugreports.submit",
               [&services](const RouteContext& context) { return post_bug_report(services, context); });
}

void register_bug_report_admin_routes(Router& router, const Services& services, const AdminAccess& access) {
    const auto bind = [&services, &access](service::HttpResponse (*handler)(const Services&, const AdminAccess&, const RouteContext&)) {
        return [&services, &access, handler](const RouteContext& context) { return handler(services, access, context); };
    };
    router.add("POST", "", "/admin/v1/bugreports", "admin.bugreports_submit", bind(post_admin_bug_report));  // Phase 19D
    router.add("GET", "", "/admin/v1/bugreports", "admin.bugreports_list", bind(get_bug_reports));
    router.add("GET", "", "/admin/v1/bugreports/{id}", "admin.bugreports_get", bind(get_bug_report));
    router.add("GET", "", "/admin/v1/bugreports/{id}/screenshot", "admin.bugreports_screenshot", bind(get_bug_report_screenshot));
    router.add("POST", "", "/admin/v1/bugreports/{id}/resolve", "admin.bugreports_resolve", bind(resolve_bug_report));
    router.add("POST", "", "/admin/v1/bugreports/{id}/reopen", "admin.bugreports_reopen", bind(reopen_bug_report));
    router.add("DELETE", "", "/admin/v1/bugreports/{id}", "admin.bugreports_delete", bind(delete_bug_report));
    router.add("POST", "", "/admin/v1/bugreports/{id}/delete", "admin.bugreports_delete_post", bind(delete_bug_report));
}

void reset_bug_report_rate_limiter_for_tests() {
    rate_limiter().clear();
}

}  // namespace soulwarden::backend::server::http

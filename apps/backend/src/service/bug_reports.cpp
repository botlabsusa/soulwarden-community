// Phase 19A: on-disk bug report storage. See bug_reports.h.

#include "service/bug_reports.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <random>
#include <system_error>

#include <nlohmann/json.hpp>

#include "core/logging/log.h"

namespace soulwarden::backend::service {
namespace {

using nlohmann::json;

std::tm utc_tm(std::time_t t) {
    std::tm out{};
#if defined(_WIN32)
    gmtime_s(&out, &t);
#else
    gmtime_r(&t, &out);
#endif
    return out;
}

std::string image_name(const std::string& mime) {
    return mime == "image/png" ? "screenshot.png" : "screenshot.jpg";
}

bool write_atomic(const std::filesystem::path& target, const std::string& data) {
    const std::filesystem::path temp = target.string() + ".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out) {
            return false;
        }
        out.write(data.data(), static_cast<std::streamsize>(data.size()));
        out.flush();
        if (!out) {
            return false;
        }
    }
    std::error_code ec;
    std::filesystem::rename(temp, target, ec);
    if (ec) {
        std::filesystem::remove(temp, ec);
        return false;
    }
    return true;
}

std::optional<std::string> read_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return std::nullopt;
    }
    std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return data;
}

json to_json(const BugReport& r) {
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
                {"screenshot", {{"mime", r.screenshotMime}, {"bytes", r.screenshotBytes}}}};
}

json stored_json(const BugReport& r) {
    json doc = to_json(r);
    if (!r.source.empty()) {
        doc["source"] = r.source;
    }
    return doc;
}

std::string text_of(const json& doc, const char* key) {
    const auto it = doc.find(key);
    return it != doc.end() && it->is_string() ? it->get<std::string>() : std::string{};
}

std::optional<BugReport> from_json(const json& doc) {
    if (!doc.is_object()) {
        return std::nullopt;
    }
    BugReport r;
    r.id = text_of(doc, "id");
    if (!BugReportStore::valid_id(r.id)) {
        return std::nullopt;
    }
    r.status = text_of(doc, "status") == "resolved" ? "resolved" : "open";
    r.category = text_of(doc, "category");
    r.description = text_of(doc, "description");
    r.createdAt = text_of(doc, "createdAt");
    r.resolvedAt = text_of(doc, "resolvedAt");
    r.resolutionNote = text_of(doc, "resolutionNote");
    if (doc.contains("account") && doc["account"].is_object()) {
        r.accountUsername = text_of(doc["account"], "username");
    }
    if (doc.contains("character") && doc["character"].is_object()) {
        r.characterName = text_of(doc["character"], "name");
        r.inWorld = doc["character"].contains("inWorld") && doc["character"]["inWorld"].is_boolean() &&
                    doc["character"]["inWorld"].get<bool>();
    }
    if (doc.contains("zone") && doc["zone"].is_object()) {
        r.level = text_of(doc["zone"], "level");
        r.territoryName = text_of(doc["zone"], "territory");
        if (doc["zone"].contains("territoryId") && doc["zone"]["territoryId"].is_number_unsigned()) {
            r.territoryId = doc["zone"]["territoryId"].get<std::uint16_t>();
        }
    }
    if (doc.contains("position") && doc["position"].is_object()) {
        const json& p = doc["position"];
        if (p.contains("x") && p.contains("y") && p.contains("z") && p["x"].is_number() && p["y"].is_number() && p["z"].is_number()) {
            r.hasPosition = true;
            r.x = p["x"].get<float>();
            r.y = p["y"].get<float>();
            r.z = p["z"].get<float>();
        }
    }
    if (doc.contains("client") && doc["client"].is_object()) {
        r.launcherVersion = text_of(doc["client"], "launcherVersion");
        r.launcherKind = text_of(doc["client"], "launcherKind");
        r.clientBuild = text_of(doc["client"], "clientBuild");
    }
    r.source = text_of(doc, "source");
    if (doc.contains("screenshot") && doc["screenshot"].is_object()) {
        r.screenshotMime = text_of(doc["screenshot"], "mime");
        if (doc["screenshot"].contains("bytes") && doc["screenshot"]["bytes"].is_number_unsigned()) {
            r.screenshotBytes = doc["screenshot"]["bytes"].get<std::uint64_t>();
        }
    }
    return r;
}

std::string random_hex6() {
    std::random_device rd;
    const std::uint32_t value = (static_cast<std::uint32_t>(rd()) ^ (static_cast<std::uint32_t>(rd()) << 1)) & 0xFFFFFFU;
    char buffer[8];
    std::snprintf(buffer, sizeof(buffer), "%06x", value);
    return buffer;
}

}  // namespace

std::string bug_report_utc_now() {
    const std::time_t now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    const std::tm tm = utc_tm(now);
    char buffer[32];
    std::strftime(buffer, sizeof(buffer), "%Y-%m-%dT%H:%M:%SZ", &tm);
    return buffer;
}

bool BugReportStore::valid_id(const std::string& id) {
    if (id.size() != 22) {
        return false;
    }
    for (std::size_t i = 0; i < id.size(); ++i) {
        const char c = id[i];
        if (i == 8 || i == 15) {
            if (c != '-') {
                return false;
            }
        } else if (i > 15) {
            if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
                return false;
            }
        } else if (!(c >= '0' && c <= '9')) {
            return false;
        }
    }
    return true;
}

void BugReportStore::open(const std::filesystem::path& directory) {
    const std::lock_guard<std::mutex> lock(m_mutex);
    m_directory = directory;
    std::error_code ec;
    std::filesystem::create_directories(m_directory, ec);
    rebuild_locked();
    log::write("bug reports: %zu report(s), %llu bytes in %s", m_reports.size(), static_cast<unsigned long long>(m_totalBytes),
               m_directory.string().c_str());
}

bool BugReportStore::is_open() const {
    const std::lock_guard<std::mutex> lock(m_mutex);
    return !m_directory.empty();
}

std::filesystem::path BugReportStore::dir_of(const std::string& id) const {
    return m_directory / id;
}

void BugReportStore::rebuild_locked() {
    m_reports.clear();
    m_totalBytes = 0;
    std::error_code ec;
    if (m_directory.empty() || !std::filesystem::is_directory(m_directory, ec)) {
        return;
    }
    for (const auto& entry : std::filesystem::directory_iterator(m_directory, ec)) {
        if (!entry.is_directory(ec)) {
            continue;
        }
        const std::string id = entry.path().filename().string();
        if (!valid_id(id)) {
            continue;
        }
        const auto text = read_file(entry.path() / "report.json");
        if (!text) {
            continue;
        }
        auto report = from_json(json::parse(*text, nullptr, false));
        if (!report || report->id != id) {
            continue;
        }
        std::uint64_t bytes = text->size();
        const auto image = entry.path() / image_name(report->screenshotMime);
        if (std::filesystem::is_regular_file(image, ec)) {
            bytes += std::filesystem::file_size(image, ec);
        }
        m_totalBytes += bytes;
        m_reports.push_back(std::move(*report));
    }
    std::sort(m_reports.begin(), m_reports.end(), [](const BugReport& a, const BugReport& b) {
        if (a.createdAt != b.createdAt) {
            return a.createdAt > b.createdAt;
        }
        return a.id > b.id;
    });
}

BugReportStore::AddResult BugReportStore::add(BugReport& report, const std::string& image) {
    const std::lock_guard<std::mutex> lock(m_mutex);
    if (m_directory.empty()) {
        return AddResult::error;
    }
    const std::time_t now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    const std::tm tm = utc_tm(now);
    char stamp[32];
    std::strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &tm);
    std::string id;
    std::error_code ec;
    for (int attempt = 0; attempt < 16; ++attempt) {
        const std::string candidate = std::string(stamp) + "-" + random_hex6();
        const bool used = std::filesystem::exists(m_directory / candidate, ec) ||
                          std::any_of(m_reports.begin(), m_reports.end(), [&](const BugReport& r) { return r.id == candidate; });
        if (!used) {
            id = candidate;
            break;
        }
    }
    if (id.empty()) {
        return AddResult::error;
    }
    report.id = id;
    char iso[32];
    std::strftime(iso, sizeof(iso), "%Y-%m-%dT%H:%M:%SZ", &tm);
    report.createdAt = iso;
    report.status = "open";
    report.screenshotBytes = image.size();
    const std::string text = stored_json(report).dump(2);
    if (m_reports.size() + 1 > m_maxReports || m_totalBytes + text.size() + image.size() > m_maxTotalBytes) {
        return AddResult::full;
    }
    const std::filesystem::path dir = m_directory / id;
    std::filesystem::create_directories(dir, ec);
    if (ec) {
        return AddResult::error;
    }
    if ((!image.empty() && !write_atomic(dir / image_name(report.screenshotMime), image)) || !write_atomic(dir / "report.json", text)) {
        std::filesystem::remove_all(dir, ec);
        return AddResult::error;
    }
    m_totalBytes += text.size() + image.size();
    m_reports.insert(m_reports.begin(), report);
    std::stable_sort(m_reports.begin(), m_reports.end(), [](const BugReport& a, const BugReport& b) {
        return a.createdAt > b.createdAt;
    });
    return AddResult::stored;
}

std::vector<BugReport> BugReportStore::list(const std::string& status) const {
    const std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<BugReport> out;
    for (const BugReport& r : m_reports) {
        if (status == "all" || status.empty() || r.status == status) {
            out.push_back(r);
        }
    }
    return out;
}

std::optional<BugReport> BugReportStore::get(const std::string& id) const {
    if (!valid_id(id)) {
        return std::nullopt;
    }
    const std::lock_guard<std::mutex> lock(m_mutex);
    for (const BugReport& r : m_reports) {
        if (r.id == id) {
            return r;
        }
    }
    return std::nullopt;
}

std::optional<std::string> BugReportStore::screenshot(const std::string& id, std::string& mime) const {
    const auto report = get(id);
    if (!report) {
        return std::nullopt;
    }
    std::filesystem::path path;
    {
        const std::lock_guard<std::mutex> lock(m_mutex);
        path = dir_of(id) / image_name(report->screenshotMime);
    }
    mime = report->screenshotMime;
    if (report->screenshotBytes == 0 || mime.empty()) {
        return std::nullopt;
    }
    return read_file(path);
}

bool BugReportStore::set_status(const std::string& id, bool resolved, const std::string& note, BugReport& updated) {
    if (!valid_id(id)) {
        return false;
    }
    const std::lock_guard<std::mutex> lock(m_mutex);
    for (BugReport& r : m_reports) {
        if (r.id != id) {
            continue;
        }
        BugReport next = r;
        next.status = resolved ? "resolved" : "open";
        next.resolvedAt = resolved ? bug_report_utc_now() : std::string{};
        next.resolutionNote = resolved ? note : std::string{};
        const std::filesystem::path file = dir_of(id) / "report.json";
        std::error_code ec;
        const auto before = std::filesystem::file_size(file, ec);
        const std::string text = stored_json(next).dump(2);
        if (!write_atomic(file, text)) {
            return false;
        }
        m_totalBytes = m_totalBytes - (ec ? 0 : before) + text.size();
        r = next;
        updated = next;
        return true;
    }
    return false;
}

bool BugReportStore::remove(const std::string& id) {
    if (!valid_id(id)) {
        return false;
    }
    const std::lock_guard<std::mutex> lock(m_mutex);
    for (auto it = m_reports.begin(); it != m_reports.end(); ++it) {
        if (it->id != id) {
            continue;
        }
        const std::filesystem::path dir = dir_of(id);
        std::error_code ec;
        std::uint64_t bytes = 0;
        for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
            if (entry.is_regular_file(ec)) {
                bytes += entry.file_size(ec);
            }
        }
        std::filesystem::remove_all(dir, ec);
        if (ec) {
            return false;
        }
        m_totalBytes = m_totalBytes > bytes ? m_totalBytes - bytes : 0;
        m_reports.erase(it);
        return true;
    }
    return false;
}

std::size_t BugReportStore::count() const {
    const std::lock_guard<std::mutex> lock(m_mutex);
    return m_reports.size();
}

std::uint64_t BugReportStore::total_bytes() const {
    const std::lock_guard<std::mutex> lock(m_mutex);
    return m_totalBytes;
}

void BugReportStore::set_caps_for_test(std::size_t maxReports, std::uint64_t maxTotalBytes) {
    const std::lock_guard<std::mutex> lock(m_mutex);
    m_maxReports = maxReports == 0 ? kMaxReports : maxReports;
    m_maxTotalBytes = maxTotalBytes == 0 ? kMaxTotalBytes : maxTotalBytes;
}

BugReportStore& bug_report_store() {
    static BugReportStore store;
    return store;
}

}  // namespace soulwarden::backend::service

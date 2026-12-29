// Phase 19A: bug reports filed by players (guest launchers) and reviewed in the Admin Launcher.
//
// Storage is on disk, with no database schema change: <data dir>/bugreports/<id>/report.json and
// <data dir>/bugreports/<id>/screenshot.jpg (or .png). The id is YYYYMMDD-HHMMSS-<6 hex> (UTC), so ids sort by time.
// Each file is written to a temp file and renamed. An index of the reports is kept in memory and rebuilt from disk
// when the directory is set (at the start of the backend).

#pragma once

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace soulwarden::backend::service {

struct BugReport {
    std::string id;
    std::string status{"open"};  // "open" or "resolved"
    std::string category;
    std::string description;
    std::string createdAt;  // ISO 8601 UTC
    std::string resolvedAt;
    std::string resolutionNote;
    std::string accountUsername;
    std::string characterName;
    bool inWorld{false};
    std::string level;
    std::uint16_t territoryId{0};
    std::string territoryName;
    bool hasPosition{false};
    float x{0.0F};
    float y{0.0F};
    float z{0.0F};
    std::string launcherVersion;
    std::string launcherKind;
    std::string source;  // Phase 19D: "admin" for reports filed by the Admin Launcher; empty for guest reports
    std::string clientBuild;
    std::string screenshotMime;
    std::uint64_t screenshotBytes{0};
};

class BugReportStore {
public:
    static constexpr std::size_t kMaxReports = 500;
    static constexpr std::uint64_t kMaxTotalBytes = 1024ULL * 1024ULL * 1024ULL;
    static constexpr std::size_t kMaxImageBytes = 3U * 1024U * 1024U;

    /** Sets the directory (<data dir>/bugreports) and rebuilds the index from disk. */
    void open(const std::filesystem::path& directory);

    [[nodiscard]] bool is_open() const;

    /** @return True when the text is a report id (YYYYMMDD-HHMMSS-<6 lowercase hex>). */
    [[nodiscard]] static bool valid_id(const std::string& id);

    enum class AddResult { stored, full, error };

    /**
     * Stores a new report and its screenshot. The id and createdAt of the report are set here.
     * @return full when the report count or the total size cap would be passed.
     */
    AddResult add(BugReport& report, const std::string& image);

    /** @return The reports, newest first, filtered by status ("open", "resolved", or "all"). */
    [[nodiscard]] std::vector<BugReport> list(const std::string& status) const;

    [[nodiscard]] std::optional<BugReport> get(const std::string& id) const;

    /** @return The screenshot bytes and sets mime, or no value. */
    [[nodiscard]] std::optional<std::string> screenshot(const std::string& id, std::string& mime) const;

    /** Marks a report resolved (with an optional note) or open again. @return False when the id is not there. */
    bool set_status(const std::string& id, bool resolved, const std::string& note, BugReport& updated);

    /** Deletes a report and its screenshot. @return False when the id is not there. */
    bool remove(const std::string& id);

    [[nodiscard]] std::size_t count() const;
    [[nodiscard]] std::uint64_t total_bytes() const;

    /** Test aid: the caps of the store (0 keeps the default). */
    void set_caps_for_test(std::size_t maxReports, std::uint64_t maxTotalBytes);

private:
    void rebuild_locked();
    [[nodiscard]] std::filesystem::path dir_of(const std::string& id) const;

    mutable std::mutex m_mutex;
    std::filesystem::path m_directory;
    std::vector<BugReport> m_reports;  // newest first
    std::uint64_t m_totalBytes{0};
    std::size_t m_maxReports{kMaxReports};
    std::uint64_t m_maxTotalBytes{kMaxTotalBytes};
};

/** @return The bug report store of this backend process. */
BugReportStore& bug_report_store();

/** @return The current UTC time as ISO 8601 text (YYYY-MM-DDTHH:MM:SSZ). */
[[nodiscard]] std::string bug_report_utc_now();

}  // namespace soulwarden::backend::service

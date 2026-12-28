#pragma once

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace soulwarden::backend::service {

inline constexpr const char* kRequiredClientBuild = "22469132";
inline constexpr const char* kRequiredExePath = "Bin64/NewWorld.exe";
inline constexpr const char* kRequiredExeSha256 =
    "8654F01D324636D9F74F1C793B0CC4A417C3C5FA9847D9913C358CA29E0FDC8E";

struct PatchFileInfo {
    std::string name;
    std::string installPath;
    std::filesystem::path diskPath;
    std::uint64_t sizeBytes{0};
    std::string sha256;
    std::string url;
};

class PatchManifest {
public:
    PatchManifest(std::string patchDir, std::string serverVersion);

    [[nodiscard]] const std::string& patch_dir() const { return m_patchDir; }
    [[nodiscard]] const std::string& server_version() const { return m_serverVersion; }

    [[nodiscard]] std::vector<PatchFileInfo> list_patch_files();
    // Linux guest launcher files (plus the shared steam_api64.dll hook). Advertised only in the
    // manifest's separate "linuxFiles" array so Windows launchers never see or download them.
    [[nodiscard]] std::vector<PatchFileInfo> list_linux_files();
    [[nodiscard]] std::optional<PatchFileInfo> resolve_whitelisted_file(const std::string& name);

    [[nodiscard]] static bool compute_file_sha256(const std::filesystem::path& path,
                                                  std::string& hexOut,
                                                  std::uint64_t& sizeOut);

private:
    struct CachedDigest {
        std::int64_t mtimeTicks{0};
        std::uint64_t sizeBytes{0};
        std::string sha256;
    };

    [[nodiscard]] std::optional<PatchFileInfo> stat_and_hash(const std::string& name,
                                                             const std::string& installPath,
                                                             const std::filesystem::path& diskPath);
    [[nodiscard]] std::optional<PatchFileInfo> resolve_linux_file(const std::string& name);

    std::string m_patchDir;
    std::string m_serverVersion;
    std::mutex m_cacheMutex;
    std::unordered_map<std::string, CachedDigest> m_cache;
};

} // namespace soulwarden::backend::service

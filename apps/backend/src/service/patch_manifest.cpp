#include "service/patch_manifest.h"

#include <array>
#include <fstream>
#include <system_error>

#include <mbedtls/sha256.h>

namespace soulwarden::backend::service {
namespace {

std::string to_hex_upper(const unsigned char* data, std::size_t length) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(length * 2);
    for (std::size_t i = 0; i < length; ++i) {
        out.push_back(kHex[(data[i] >> 4) & 0x0F]);
        out.push_back(kHex[data[i] & 0x0F]);
    }
    return out;
}

} // namespace

PatchManifest::PatchManifest(std::string patchDir, std::string serverVersion)
    : m_patchDir(std::move(patchDir)), m_serverVersion(std::move(serverVersion)) {}

bool PatchManifest::compute_file_sha256(const std::filesystem::path& path,
                                        std::string& hexOut,
                                        std::uint64_t& sizeOut) {
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) {
        return false;
    }
    mbedtls_sha256_context ctx;
    mbedtls_sha256_init(&ctx);
    if (mbedtls_sha256_starts(&ctx, 0) != 0) {
        mbedtls_sha256_free(&ctx);
        return false;
    }
    std::array<char, 65536> buffer{};
    std::uint64_t total = 0;
    while (file.good()) {
        file.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const std::streamsize got = file.gcount();
        if (got > 0) {
            total += static_cast<std::uint64_t>(got);
            if (mbedtls_sha256_update(&ctx,
                                      reinterpret_cast<const unsigned char*>(buffer.data()),
                                      static_cast<std::size_t>(got))
                != 0) {
                mbedtls_sha256_free(&ctx);
                return false;
            }
        }
    }
    if (file.bad()) {
        mbedtls_sha256_free(&ctx);
        return false;
    }
    std::array<unsigned char, 32> digest{};
    const bool ok = mbedtls_sha256_finish(&ctx, digest.data()) == 0;
    mbedtls_sha256_free(&ctx);
    if (!ok) {
        return false;
    }
    hexOut = to_hex_upper(digest.data(), digest.size());
    sizeOut = total;
    return true;
}

std::optional<PatchFileInfo> PatchManifest::stat_and_hash(const std::string& name,
                                                          const std::string& installPath,
                                                          const std::filesystem::path& diskPath) {
    if (m_patchDir.empty()) {
        return std::nullopt;
    }
    std::error_code ec;
    if (!std::filesystem::is_regular_file(diskPath, ec) || ec) {
        return std::nullopt;
    }
    const std::uint64_t fileSize = std::filesystem::file_size(diskPath, ec);
    if (ec) {
        return std::nullopt;
    }
    const auto mtime = std::filesystem::last_write_time(diskPath, ec);
    if (ec) {
        return std::nullopt;
    }
    const std::int64_t mtimeTicks = mtime.time_since_epoch().count();
    const std::string key = diskPath.string();

    {
        std::lock_guard lock(m_cacheMutex);
        const auto it = m_cache.find(key);
        if (it != m_cache.end() && it->second.mtimeTicks == mtimeTicks && it->second.sizeBytes == fileSize) {
            PatchFileInfo info;
            info.name = name;
            info.installPath = installPath;
            info.diskPath = diskPath;
            info.sizeBytes = it->second.sizeBytes;
            info.sha256 = it->second.sha256;
            info.url = "/v1/client/files/" + name;
            return info;
        }
    }

    std::string sha256;
    std::uint64_t hashedSize = 0;
    if (!compute_file_sha256(diskPath, sha256, hashedSize)) {
        return std::nullopt;
    }

    {
        std::lock_guard lock(m_cacheMutex);
        m_cache[key] = CachedDigest{mtimeTicks, hashedSize, sha256};
    }

    PatchFileInfo info;
    info.name = name;
    info.installPath = installPath;
    info.diskPath = diskPath;
    info.sizeBytes = hashedSize;
    info.sha256 = std::move(sha256);
    info.url = "/v1/client/files/" + name;
    return info;
}

std::vector<PatchFileInfo> PatchManifest::list_patch_files() {
    std::vector<PatchFileInfo> result;
    if (auto hook = resolve_whitelisted_file("steam_api64.dll")) {
        result.push_back(std::move(*hook));
    }
    if (auto launcher = resolve_whitelisted_file("SoulwardenGuestLauncher.exe")) {
        result.push_back(std::move(*launcher));
    }
    return result;
}

namespace {

// Linux launcher files, in manifest order. Exact names only.
constexpr std::array<const char*, 4> kLinuxLauncherFiles = {
    "soulwarden-launcher-gui.py",
    "play-soulwarden-linux.sh",
    "Soulwarden-Linux-Launcher.sh",
    "install-linux-prereqs.sh",
};

} // namespace

std::optional<PatchFileInfo> PatchManifest::resolve_linux_file(const std::string& name) {
    if (m_patchDir.empty()) {
        return std::nullopt;
    }
    for (const char* allowed : kLinuxLauncherFiles) {
        if (name != allowed) {
            continue;
        }
        // Look in <patchDir>/linux-launcher/, then <patchDir>/linux-cachyos/, then <patchDir>/.
        for (const char* sub : {"linux-launcher", "linux-cachyos"}) {
            const std::filesystem::path candidate = std::filesystem::path(m_patchDir) / sub / name;
            std::error_code ec;
            if (std::filesystem::is_regular_file(candidate, ec) && !ec) {
                return stat_and_hash(name, name, candidate);
            }
        }
        return stat_and_hash(name, name, std::filesystem::path(m_patchDir) / name);
    }
    return std::nullopt;
}

std::vector<PatchFileInfo> PatchManifest::list_linux_files() {
    std::vector<PatchFileInfo> result;
    if (auto hook = resolve_whitelisted_file("steam_api64.dll")) {
        result.push_back(std::move(*hook));
    }
    for (const char* name : kLinuxLauncherFiles) {
        if (auto file = resolve_linux_file(name)) {
            result.push_back(std::move(*file));
        }
    }
    return result;
}

std::optional<PatchFileInfo> PatchManifest::resolve_whitelisted_file(const std::string& name) {
    // STRICT WHITELIST: only exact Soulwarden filenames are ever served.
    if (name == "steam_api64.dll") {
        return stat_and_hash("steam_api64.dll",
                             "Bin64/steam_api64.dll",
                             std::filesystem::path(m_patchDir) / "steam_api64.dll");
    }
    if (name == "SoulwardenGuestLauncher.exe") {
        return stat_and_hash("SoulwardenGuestLauncher.exe",
                             "SoulwardenGuestLauncher.exe",
                             std::filesystem::path(m_patchDir) / "guest-launcher" / "SoulwardenGuestLauncher.exe");
    }
    if (auto linuxFile = resolve_linux_file(name)) {
        return linuxFile;
    }
    return std::nullopt;
}

} // namespace soulwarden::backend::service

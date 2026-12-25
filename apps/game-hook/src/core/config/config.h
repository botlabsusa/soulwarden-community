#pragma once

#include <Windows.h>

#include <cstdint>

namespace soulwarden::core::config {

struct Settings {
    char backendHost[128] = "127.0.0.1";
    wchar_t backendHostWide[128] = L"127.0.0.1";
    std::uint16_t httpPort = 32200;
    std::uint16_t dtlsPort = 32210;
    char steamId[32] = "";
    wchar_t steamNameWide[129] = L"";
    char adminToken[256] = "";
    char iniPath[MAX_PATH] = "";
};

/**
 * Loads configuration once with precedence: environment variables > soulwarden.ini > defaults.
 * Looks for soulwarden.ini beside steam_api64.dll (Bin64\soulwarden.ini), then in its parent
 * directory (game root), or at SOULWARDEN_CONFIG if set.
 */
const Settings& settings() noexcept;

} // namespace soulwarden::core::config

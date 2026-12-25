#include "core/config/config.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <mutex>

#include "core/logging/log.h"

namespace soulwarden::core::config {
namespace {

std::once_flag g_loaded;
Settings g_settings{};

bool file_exists(const wchar_t* path) noexcept {
    if (path == nullptr || path[0] == L'\0') {
        return false;
    }
    const DWORD attrs = GetFileAttributesW(path);
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

bool find_ini_path(wchar_t* outPath, DWORD capacity) noexcept {
    outPath[0] = L'\0';

    if (const DWORD envLen = GetEnvironmentVariableW(L"SOULWARDEN_CONFIG", outPath, capacity);
        envLen > 0 && envLen < capacity && file_exists(outPath)) {
        return true;
    }
    outPath[0] = L'\0';

    HMODULE self = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&find_ini_path),
                            &self)) {
        return false;
    }
    wchar_t modulePath[MAX_PATH]{};
    const DWORD modLen = GetModuleFileNameW(self, modulePath, MAX_PATH);
    if (modLen == 0 || modLen >= MAX_PATH) {
        return false;
    }

    wchar_t* lastSlash = std::wcsrchr(modulePath, L'\\');
    if (lastSlash == nullptr) {
        return false;
    }
    *lastSlash = L'\0';

    // 1. Beside steam_api64.dll (e.g. Bin64\soulwarden.ini)
    wchar_t candidate[MAX_PATH]{};
    if (swprintf(candidate, MAX_PATH, L"%ls\\soulwarden.ini", modulePath) > 0 && file_exists(candidate)) {
        wcsncpy(outPath, candidate, capacity - 1);
        outPath[capacity - 1] = L'\0';
        return true;
    }

    // 2. Parent directory (game root soulwarden.ini)
    if (wchar_t* parentSlash = std::wcsrchr(modulePath, L'\\'); parentSlash != nullptr) {
        *parentSlash = L'\0';
        if (swprintf(candidate, MAX_PATH, L"%ls\\soulwarden.ini", modulePath) > 0 && file_exists(candidate)) {
            wcsncpy(outPath, candidate, capacity - 1);
            outPath[capacity - 1] = L'\0';
            return true;
        }
    }

    return false;
}

bool read_env_a(const char* name, char* out, DWORD capacity) noexcept {
    const DWORD len = GetEnvironmentVariableA(name, out, capacity);
    return len > 0 && len < capacity;
}

bool read_env_w(const wchar_t* name, wchar_t* out, DWORD capacity) noexcept {
    const DWORD len = GetEnvironmentVariableW(name, out, capacity);
    return len > 0 && len < capacity;
}

bool read_ini_a(const wchar_t* iniPath, const wchar_t* key, char* out, DWORD capacity) noexcept {
    if (iniPath[0] == L'\0') {
        return false;
    }
    wchar_t wide[256]{};
    const DWORD len = GetPrivateProfileStringW(L"Soulwarden", key, L"", wide, 256, iniPath);
    if (len == 0) {
        return false;
    }
    const int converted = WideCharToMultiByte(CP_UTF8, 0, wide, -1, out, static_cast<int>(capacity), nullptr, nullptr);
    return converted > 1;
}

bool read_ini_w(const wchar_t* iniPath, const wchar_t* key, wchar_t* out, DWORD capacity) noexcept {
    if (iniPath[0] == L'\0') {
        return false;
    }
    const DWORD len = GetPrivateProfileStringW(L"Soulwarden", key, L"", out, capacity, iniPath);
    return len > 0 && len < capacity;
}

std::uint16_t parse_port(const char* text, std::uint16_t fallback) noexcept {
    if (text == nullptr || text[0] == '\0') {
        return fallback;
    }
    char* end = nullptr;
    const unsigned long value = std::strtoul(text, &end, 10);
    if (end != text && *end == '\0' && value > 0 && value <= 65535) {
        return static_cast<std::uint16_t>(value);
    }
    return fallback;
}

void load_once() noexcept {
    wchar_t iniPath[MAX_PATH]{};
    if (find_ini_path(iniPath, MAX_PATH)) {
        WideCharToMultiByte(CP_UTF8, 0, iniPath, -1, g_settings.iniPath, MAX_PATH, nullptr, nullptr);
    }

    // Backend host: SOULWARDEN_BACKEND_HOST > SOULWARDEN_BACKEND_HTTP_HOST > INI BackendHost > 127.0.0.1
    char buffer[256]{};
    if (read_env_a("SOULWARDEN_BACKEND_HOST", buffer, sizeof(g_settings.backendHost))
        || read_env_a("SOULWARDEN_BACKEND_HTTP_HOST", buffer, sizeof(g_settings.backendHost))
        || read_ini_a(iniPath, L"BackendHost", buffer, sizeof(g_settings.backendHost))) {
        std::strncpy(g_settings.backendHost, buffer, sizeof(g_settings.backendHost) - 1);
        g_settings.backendHost[sizeof(g_settings.backendHost) - 1] = '\0';
    }
    MultiByteToWideChar(CP_UTF8, 0, g_settings.backendHost, -1, g_settings.backendHostWide, 128);

    // HTTP port: SOULWARDEN_HTTP_PORT > SOULWARDEN_BACKEND_HTTP_PORT > INI HttpPort > 32200
    if (read_env_a("SOULWARDEN_HTTP_PORT", buffer, sizeof(buffer))
        || read_env_a("SOULWARDEN_BACKEND_HTTP_PORT", buffer, sizeof(buffer))
        || read_ini_a(iniPath, L"HttpPort", buffer, sizeof(buffer))) {
        g_settings.httpPort = parse_port(buffer, g_settings.httpPort);
    }

    // DTLS port: SOULWARDEN_DTLS_PORT > INI DtlsPort > 32210
    if (read_env_a("SOULWARDEN_DTLS_PORT", buffer, sizeof(buffer))
        || read_ini_a(iniPath, L"DtlsPort", buffer, sizeof(buffer))) {
        g_settings.dtlsPort = parse_port(buffer, g_settings.dtlsPort);
    }

    // Steam ID: SOULWARDEN_STEAM_ID > INI SteamId
    if (read_env_a("SOULWARDEN_STEAM_ID", buffer, sizeof(g_settings.steamId))
        || read_ini_a(iniPath, L"SteamId", buffer, sizeof(g_settings.steamId))) {
        std::strncpy(g_settings.steamId, buffer, sizeof(g_settings.steamId) - 1);
        g_settings.steamId[sizeof(g_settings.steamId) - 1] = '\0';
    }

    // Steam/Persona Name: SOULWARDEN_STEAM_NAME > SOULWARDEN_PERSONA_NAME > INI SteamName > INI PersonaName
    wchar_t wideBuf[129]{};
    if (read_env_w(L"SOULWARDEN_STEAM_NAME", wideBuf, 129)
        || read_env_w(L"SOULWARDEN_PERSONA_NAME", wideBuf, 129)
        || read_ini_w(iniPath, L"SteamName", wideBuf, 129)
        || read_ini_w(iniPath, L"PersonaName", wideBuf, 129)) {
        wcsncpy(g_settings.steamNameWide, wideBuf, 128);
        g_settings.steamNameWide[128] = L'\0';
    }

    // Admin token: INI fallback (env SOULWARDEN_ADMIN_TOKEN is handled and cleared by admin_client.cpp)
    if (read_ini_a(iniPath, L"AdminToken", buffer, sizeof(g_settings.adminToken))) {
        std::strncpy(g_settings.adminToken, buffer, sizeof(g_settings.adminToken) - 1);
        g_settings.adminToken[sizeof(g_settings.adminToken) - 1] = '\0';
    }

    if (g_settings.iniPath[0] != '\0') {
        core::log::write("config: loaded %s (backend %s:%u, dtls %u)",
                         g_settings.iniPath,
                         g_settings.backendHost,
                         static_cast<unsigned>(g_settings.httpPort),
                         static_cast<unsigned>(g_settings.dtlsPort));
    } else {
        core::log::write("config: no soulwarden.ini found (backend %s:%u, dtls %u)",
                         g_settings.backendHost,
                         static_cast<unsigned>(g_settings.httpPort),
                         static_cast<unsigned>(g_settings.dtlsPort));
    }
}

} // namespace

const Settings& settings() noexcept {
    std::call_once(g_loaded, load_once);
    return g_settings;
}

} // namespace soulwarden::core::config

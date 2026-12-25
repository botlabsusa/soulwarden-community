#include "service/guest_auth.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/md.h>
#include <mbedtls/pkcs5.h>

namespace soulwarden::backend::service {
namespace {

bool fill_random_bytes(unsigned char* out, std::size_t length) {
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context drbg;
    mbedtls_entropy_init(&entropy);
    mbedtls_ctr_drbg_init(&drbg);
    static constexpr const char* kPersonalization = "soulwarden-guest-auth";
    bool ok = mbedtls_ctr_drbg_seed(&drbg,
                                    mbedtls_entropy_func,
                                    &entropy,
                                    reinterpret_cast<const unsigned char*>(kPersonalization),
                                    std::strlen(kPersonalization))
              == 0;
    if (ok) {
        ok = mbedtls_ctr_drbg_random(&drbg, out, length) == 0;
    }
    mbedtls_ctr_drbg_free(&drbg);
    mbedtls_entropy_free(&entropy);
    return ok;
}

std::string to_hex_lower(const unsigned char* data, std::size_t length) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(length * 2);
    for (std::size_t i = 0; i < length; ++i) {
        out.push_back(kHex[(data[i] >> 4) & 0x0F]);
        out.push_back(kHex[data[i] & 0x0F]);
    }
    return out;
}

int hex_nibble(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

bool from_hex(std::string_view hex, std::vector<unsigned char>& out) {
    if (hex.empty() || (hex.size() % 2) != 0) {
        return false;
    }
    out.resize(hex.size() / 2);
    for (std::size_t i = 0; i < out.size(); ++i) {
        const int hi = hex_nibble(hex[i * 2]);
        const int lo = hex_nibble(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) {
            return false;
        }
        out[i] = static_cast<unsigned char>((hi << 4) | lo);
    }
    return true;
}

bool constant_time_equal(const unsigned char* a, const unsigned char* b, std::size_t length) {
    unsigned char diff = 0;
    for (std::size_t i = 0; i < length; ++i) {
        diff = static_cast<unsigned char>(diff | (a[i] ^ b[i]));
    }
    return diff == 0;
}

bool starts_with_ignore_case(std::string_view text, std::string_view prefix) {
    if (text.size() < prefix.size()) {
        return false;
    }
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(text[i]))
            != std::tolower(static_cast<unsigned char>(prefix[i]))) {
            return false;
        }
    }
    return true;
}

std::string trim_copy(std::string_view text) {
    std::size_t start = 0;
    while (start < text.size() && std::isspace(static_cast<unsigned char>(text[start])) != 0) {
        ++start;
    }
    std::size_t end = text.size();
    while (end > start && std::isspace(static_cast<unsigned char>(text[end - 1])) != 0) {
        --end;
    }
    return std::string(text.substr(start, end - start));
}

} // namespace

GuestAuth::GuestAuth(std::int64_t sessionTtlSec)
    : m_sessionTtlSec(sessionTtlSec > 0 ? sessionTtlSec : kDefaultGuestSessionTtlSec) {}

bool GuestAuth::is_valid_username(std::string_view username) {
    if (username.size() < 2 || username.size() > 32) {
        return false;
    }
    for (const char ch : username) {
        const unsigned char uch = static_cast<unsigned char>(ch);
        const bool ok = std::isalnum(uch) != 0 || ch == '.' || ch == '_' || ch == '-';
        if (!ok) {
            return false;
        }
    }
    return true;
}

bool GuestAuth::is_valid_password(std::string_view password) {
    return password.size() >= 6 && password.size() <= 256;
}

std::string GuestAuth::hash_password(std::string_view password, unsigned int iterations) {
    if (iterations < 1000) {
        iterations = kPbkdf2Iterations;
    }
    std::array<unsigned char, 16> salt{};
    if (!fill_random_bytes(salt.data(), salt.size())) {
        return {};
    }
    std::array<unsigned char, 32> derived{};
    const int rc = mbedtls_pkcs5_pbkdf2_hmac_ext(
        MBEDTLS_MD_SHA256,
        reinterpret_cast<const unsigned char*>(password.data()),
        password.size(),
        salt.data(),
        salt.size(),
        iterations,
        static_cast<std::uint32_t>(derived.size()),
        derived.data());
    if (rc != 0) {
        return {};
    }
    return "pbkdf2-sha256$" + std::to_string(iterations) + "$"
           + to_hex_lower(salt.data(), salt.size()) + "$"
           + to_hex_lower(derived.data(), derived.size());
}

bool GuestAuth::verify_password(std::string_view password, std::string_view storedHash) {
    static constexpr std::string_view kPrefix = "pbkdf2-sha256$";
    if (storedHash.substr(0, kPrefix.size()) != kPrefix) {
        return false;
    }
    const std::size_t iterStart = kPrefix.size();
    const std::size_t saltSep = storedHash.find('$', iterStart);
    if (saltSep == std::string_view::npos || saltSep == iterStart) {
        return false;
    }
    const std::size_t hashSep = storedHash.find('$', saltSep + 1);
    if (hashSep == std::string_view::npos || hashSep == saltSep + 1
        || storedHash.find('$', hashSep + 1) != std::string_view::npos) {
        return false;
    }
    const std::string iterText(storedHash.substr(iterStart, saltSep - iterStart));
    for (const char ch : iterText) {
        if (ch < '0' || ch > '9') {
            return false;
        }
    }
    const unsigned long parsedIter = std::strtoul(iterText.c_str(), nullptr, 10);
    if (parsedIter < 1000 || parsedIter > 5000000) {
        return false;
    }
    std::vector<unsigned char> salt;
    std::vector<unsigned char> expected;
    if (!from_hex(storedHash.substr(saltSep + 1, hashSep - saltSep - 1), salt)
        || !from_hex(storedHash.substr(hashSep + 1), expected)
        || salt.size() < 8 || expected.empty() || expected.size() > 64) {
        return false;
    }
    std::vector<unsigned char> derived(expected.size(), 0);
    const int rc = mbedtls_pkcs5_pbkdf2_hmac_ext(
        MBEDTLS_MD_SHA256,
        reinterpret_cast<const unsigned char*>(password.data()),
        password.size(),
        salt.data(),
        salt.size(),
        static_cast<unsigned int>(parsedIter),
        static_cast<std::uint32_t>(derived.size()),
        derived.data());
    if (rc != 0) {
        return false;
    }
    return constant_time_equal(derived.data(), expected.data(), expected.size());
}

std::string GuestAuth::generate_unique_steam_id(state::Store& store) {
    static constexpr std::uint64_t kSteamIdIndividualBase = 0x0110000100000000ULL;
    for (int attempt = 0; attempt < 64; ++attempt) {
        std::array<unsigned char, 4> bytes{};
        if (!fill_random_bytes(bytes.data(), bytes.size())) {
            return {};
        }
        std::uint32_t low = (static_cast<std::uint32_t>(bytes[0]) << 24)
                            | (static_cast<std::uint32_t>(bytes[1]) << 16)
                            | (static_cast<std::uint32_t>(bytes[2]) << 8)
                            | static_cast<std::uint32_t>(bytes[3]);
        if (low < 2U) {
            low += 2U;
        }
        const std::string candidate = std::to_string(kSteamIdIndividualBase | static_cast<std::uint64_t>(low));
        if (candidate != kDefaultLocalSteamId && !store.find_guest_by_steam_id(candidate).has_value()) {
            return candidate;
        }
    }
    return {};
}

std::string GuestAuth::extract_session_token(const HttpRequest& request) {
    const std::string auth = trim_copy(request.header("Authorization"));
    if (starts_with_ignore_case(auth, "Bearer ")) {
        const std::string token = trim_copy(std::string_view(auth).substr(7));
        if (!token.empty()) {
            return token;
        }
    }
    return trim_copy(request.header(kGuestSessionHeader));
}

std::int64_t GuestAuth::now_sec() {
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

std::int64_t GuestAuth::now_ns() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

bool GuestAuth::require_guest_auth(state::Store& store) const {
    const auto val = store.get_metadata(kRequireGuestAuthMetadataKey);
    return val.has_value() && *val == "true";
}

bool GuestAuth::set_require_guest_auth(state::Store& store, bool required) {
    return store.set_metadata(kRequireGuestAuthMetadataKey, required ? "true" : "false");
}

void GuestAuth::evict_expired_locked(std::int64_t nowSec) {
    for (auto it = m_sessions.begin(); it != m_sessions.end();) {
        if (it->second.expiresAtSec <= nowSec) {
            it = m_sessions.erase(it);
        } else {
            ++it;
        }
    }
}

GuestSession GuestAuth::create_session(const state::GuestAccountRow& account) {
    std::array<unsigned char, 32> raw{};
    (void)fill_random_bytes(raw.data(), raw.size());
    const std::int64_t now = now_sec();
    GuestSession session;
    session.token = to_hex_lower(raw.data(), raw.size());
    session.accountId = account.accountId;
    session.username = account.username;
    session.steamId = account.steamId;
    session.displayName = account.displayName.empty() ? account.username : account.displayName;
    session.expiresAtSec = now + m_sessionTtlSec;

    std::lock_guard lock(m_mutex);
    evict_expired_locked(now);
    m_sessions[session.token] = session;
    return session;
}

std::optional<GuestSession> GuestAuth::lookup_session(const std::string& token) {
    if (token.empty()) {
        return std::nullopt;
    }
    const std::int64_t now = now_sec();
    std::lock_guard lock(m_mutex);
    evict_expired_locked(now);
    const auto it = m_sessions.find(token);
    if (it == m_sessions.end()) {
        return std::nullopt;
    }
    return it->second;
}

void GuestAuth::revoke_session(const std::string& token) {
    if (token.empty()) {
        return;
    }
    std::lock_guard lock(m_mutex);
    m_sessions.erase(token);
}

void GuestAuth::revoke_sessions_for_account(std::int64_t accountId) {
    std::lock_guard lock(m_mutex);
    for (auto it = m_sessions.begin(); it != m_sessions.end();) {
        if (it->second.accountId == accountId) {
            it = m_sessions.erase(it);
        } else {
            ++it;
        }
    }
}

bool GuestAuth::has_active_session_for_steam_id(const std::string& steamId) {
    if (steamId.empty()) {
        return false;
    }
    const std::int64_t now = now_sec();
    std::lock_guard lock(m_mutex);
    evict_expired_locked(now);
    for (const auto& [tok, session] : m_sessions) {
        if (session.steamId == steamId) {
            return true;
        }
    }
    return false;
}

std::size_t GuestAuth::active_session_count() {
    const std::int64_t now = now_sec();
    std::lock_guard lock(m_mutex);
    evict_expired_locked(now);
    return m_sessions.size();
}

} // namespace soulwarden::backend::service

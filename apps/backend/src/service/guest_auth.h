#pragma once

#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

#include "service/http_server.h"
#include "state/store.h"

namespace soulwarden::backend::service {

inline constexpr const char* kGuestSessionHeader = "X-Soulwarden-Session";
inline constexpr std::int64_t kDefaultGuestSessionTtlSec = 24 * 60 * 60;
inline constexpr unsigned int kPbkdf2Iterations = 100000;
inline constexpr const char* kRequireGuestAuthMetadataKey = "require_guest_auth";
inline constexpr const char* kDefaultLocalSteamId = "76561198000000001";

struct GuestSession {
    std::string token;
    std::int64_t accountId{0};
    std::string username;
    std::string steamId;
    std::string displayName;
    std::int64_t expiresAtSec{0};
};

class GuestAuth {
public:
    explicit GuestAuth(std::int64_t sessionTtlSec = kDefaultGuestSessionTtlSec);

    [[nodiscard]] static bool is_valid_username(std::string_view username);
    [[nodiscard]] static bool is_valid_password(std::string_view password);

    [[nodiscard]] static std::string hash_password(std::string_view password,
                                                   unsigned int iterations = kPbkdf2Iterations);
    [[nodiscard]] static bool verify_password(std::string_view password,
                                              std::string_view storedHash);

    [[nodiscard]] static std::string generate_unique_steam_id(state::Store& store);
    [[nodiscard]] static std::string extract_session_token(const HttpRequest& request);

    [[nodiscard]] static std::int64_t now_sec();
    [[nodiscard]] static std::int64_t now_ns();

    [[nodiscard]] bool require_guest_auth(state::Store& store) const;
    [[nodiscard]] bool set_require_guest_auth(state::Store& store, bool required);

    [[nodiscard]] GuestSession create_session(const state::GuestAccountRow& account);
    [[nodiscard]] std::optional<GuestSession> lookup_session(const std::string& token);
    void revoke_session(const std::string& token);
    void revoke_sessions_for_account(std::int64_t accountId);
    [[nodiscard]] bool has_active_session_for_steam_id(const std::string& steamId);
    [[nodiscard]] std::size_t active_session_count();

private:
    void evict_expired_locked(std::int64_t nowSec);

    std::int64_t m_sessionTtlSec{kDefaultGuestSessionTtlSec};
    std::mutex m_mutex;
    std::unordered_map<std::string, GuestSession> m_sessions;
};

} // namespace soulwarden::backend::service

// Soulwarden Test Buddy — standalone headless scripted second player for live LAN testing.
// Speaks the real HTTP 32200 (Omni token + Gateway character API) and UDP 32210 (DTLS 1.2 + Carrier + Hub) protocol.
// Private dev/test tool (not for public fork).

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/error.h>
#include <mbedtls/ssl.h>
#include <nlohmann/json.hpp>

#include "gamedata/slice_ids.h"
#include "server/carrier/carrier.h"
#include "server/hub/wire.h"
#include "server/rep/chat_messages.h"
#include "server/rep/group_messages.h"
#include "server/rep/quest_messages.h"
#include "server/rep/trade_messages.h"
#include "state/creation_data.h"
#include "state/store.h"
#include "support/client_frames.h"
#include "support/fake_client.h"
#include "support/state_decoder.h"
#include "world/ids.h"

namespace {

using namespace soulwarden::backend;
namespace hub = server::hub;
namespace rep = server::rep;
using nlohmann::json;

std::atomic<bool> g_stop{false};

void on_signal(int) {
    g_stop.store(true);
}

std::string timestamp_now() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t tt = std::chrono::system_clock::to_time_t(now);
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()) % 1000;
    std::tm tm{};
    localtime_r(&tt, &tm);
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d:%02d.%03lld",
                  tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
                  tm.tm_hour, tm.tm_min, tm.tm_sec,
                  static_cast<long long>(ms.count()));
    return buf;
}

std::string hex16(const std::array<std::uint8_t, 16>& bytes) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out(32U, '0');
    for (std::size_t i = 0; i < 16U; ++i) {
        out[i * 2U] = kHex[(bytes[i] >> 4U) & 0x0FU];
        out[i * 2U + 1U] = kHex[bytes[i] & 0x0FU];
    }
    return out;
}

std::string uuid_dashed(const std::array<std::uint8_t, 16>& bytes) {
    const std::string h = hex16(bytes);
    return h.substr(0, 8) + "-" + h.substr(8, 4) + "-" + h.substr(12, 4) + "-" + h.substr(16, 4) + "-" + h.substr(20, 12);
}

// ---------- Simple HTTP/1.1 client over TCP ----------

struct HttpReply {
    int status{0};
    std::string body;
};

HttpReply http_request(const std::string& host,
                       std::uint16_t port,
                       const std::string& method,
                       const std::string& path,
                       const std::vector<std::pair<std::string, std::string>>& headers,
                       const std::string& body) {
    HttpReply reply;
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        return reply;
    }
    timeval tv{};
    tv.tv_sec = 10;
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    ::inet_pton(AF_INET, host.c_str(), &addr.sin_addr);
    if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        ::close(fd);
        return reply;
    }

    std::ostringstream req;
    req << method << " " << path << " HTTP/1.1\r\n";
    bool hasHost = false;
    for (const auto& [k, v] : headers) {
        if (k == "Host" || k == "host") { hasHost = true; req << "X-Soulwarden-Host: " << v << "\r\n"; }
        req << k << ": " << v << "\r\n";
    }
    if (!hasHost) {
        req << "Host: " << host << ":" << port << "\r\n";
    }
    req << "Connection: close\r\n";
    if (!body.empty() || method == "POST") {
        req << "Content-Type: application/json\r\n";
        req << "Content-Length: " << body.size() << "\r\n";
    }
    req << "\r\n" << body;
    const std::string rawReq = req.str();

    std::size_t sent = 0;
    while (sent < rawReq.size()) {
        const ssize_t n = ::send(fd, rawReq.data() + sent, rawReq.size() - sent, 0);
        if (n <= 0) break;
        sent += static_cast<std::size_t>(n);
    }

    std::string rawResp;
    char buf[4096];
    std::size_t expectedTotal = std::string::npos;
    for (;;) {
        const ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
        if (n <= 0) break;
        rawResp.append(buf, static_cast<std::size_t>(n));
        if (expectedTotal == std::string::npos) {
            const std::size_t he = rawResp.find("\r\n\r\n");
            if (he != std::string::npos) {
                std::string hdrLower = rawResp.substr(0, he);
                for (char& ch : hdrLower) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                const std::size_t cl = hdrLower.find("content-length:");
                if (cl != std::string::npos) {
                    const std::size_t len = static_cast<std::size_t>(std::strtoull(hdrLower.c_str() + cl + 15, nullptr, 10));
                    expectedTotal = he + 4 + len;
                }
            }
        }
        if (expectedTotal != std::string::npos && rawResp.size() >= expectedTotal) break;
    }
    ::close(fd);

    const std::size_t hdrEnd = rawResp.find("\r\n\r\n");
    if (hdrEnd == std::string::npos) {
        return reply;
    }
    const std::size_t sp1 = rawResp.find(' ');
    if (sp1 != std::string::npos && sp1 + 4 <= hdrEnd) {
        reply.status = std::atoi(rawResp.c_str() + sp1 + 1);
    }
    reply.body = rawResp.substr(hdrEnd + 4);
    return reply;
}

// ---------- Extended bundle decoder supporting 1994, 942, 3408, 4251 ----------

unsigned extended_group_count(std::uint32_t type) {
    switch (type) {
    case 1994: return 2;
    case 942:  return 6;
    case 3408: return 2;
    case 4251: return 1;
    default:   return tests::detail::group_count(type);
    }
}

int extended_value_size(std::uint32_t type, unsigned group, unsigned field, std::span<const std::uint8_t> rest) {
    if (type == 1994) {
        // Client 22469132: (0,0) groupId 16 raw bytes (0x33F5360); (0,1) raidId and (0,2) opposingRaidId u64 (0x3464830).
        if (group == 0 && field == 0) {
            return rest.size() >= 16 ? 16 : -1;
        }
        if (group == 0 && (field == 1 || field == 2)) {
            return rest.size() >= 8 ? 8 : -1;
        }
        if (group == 1 && (field == 5 || field == 6)) {
            hub::Reader r(rest);
            (void)r.size(); // 0 -> full snapshot
            const std::uint8_t hasSeq = r.u8();
            if (hasSeq != 0) (void)r.size64();
            const std::uint8_t count = r.u8();
            if (!r.ok()) return -1;
            for (unsigned i = 0; i < count; ++i) {
                if (r.left() < 17U) return -1;
                for (int k = 0; k < 16; ++k) (void)r.u8();
                const std::uint8_t ev = r.u8();
                if (ev != 0) (void)r.size64();
                if (r.left() < 32U) return -1;
                for (int k = 0; k < 32; ++k) (void)r.u8();
            }
            return r.ok() ? static_cast<int>(r.position()) : -1;
        }
        return -1;
    }
    if (type == 942) {
        // Sizes from the client 22469132 field readers (constructor 0x33D8BF0).
        if (group == 0) {
            if (field == 0) return rest.size() >= 3 ? 3 : -1;    // leader relative position: 3 u8 (0x33F5410)
            if (field == 1) return rest.size() >= 10 ? 10 : -1;   // leader absolute position: world position (0x2A433D0)
            if (field >= 2 && field < 27) {
                const unsigned sub = (field - 2) % 5;
                return sub == 4 ? 2 : 1;                          // role/mm/health/mana u8, flags 2 bytes (0x33F5310)
            }
            if (field == 27) return rest.size() >= 8 ? 8 : -1;    // leader ping data (0x33F5170 -> 0x5ce79f0 = 0x5ce7aa0 7 bytes + u8)
            if (field >= 28 && field <= 32) return rest.size() >= 6 ? 6 : -1; // raid member position: 3 f16 (0x33F5520)
            if (field >= 33 && field <= 37) {
                // groupMemberBaseData (0x33F5120 -> 0x5ce6b10): PlayerId (flags u8, +16 UUID when bit 0), name string,
                // then nested reader 0x5b55420: 7 u8 + u16 = 9 bytes.
                hub::Reader r(rest);
                const std::uint8_t flags = r.u8();
                if (!r.ok()) return -1;
                if ((flags & 1U) != 0U) {
                    if (r.left() < 16U) return -1;
                    for (int k = 0; k < 16; ++k) (void)r.u8();
                }
                (void)r.string();
                if (!r.ok() || r.left() < 9U) return -1;
                for (int k = 0; k < 9; ++k) (void)r.u8();
                return static_cast<int>(r.position());
            }
            if (field == 38) return rest.size() >= 16 ? 16 : -1;  // groupId 16 raw bytes (0x33F5360)
            if (field == 39) return rest.size() >= 8 ? 8 : -1;    // groupDungeonTime u64 (0x279E480)
            if (field >= 40 && field <= 48) return rest.size() >= 1 ? 1 : -1;
        } else if (group >= 1 && group <= 5) {
            if (field == 0) return rest.size() >= 3 ? 3 : -1;     // relative position, 3 u8
            if (field == 1) return rest.size() >= 10 ? 10 : -1;   // absolute position, world position
            if (field == 2) {                                     // gameModeIndex (0x33F5260): u8 flag, + u8 when 1
                if (rest.empty()) return -1;
                if (rest[0] == 1U) return rest.size() >= 2 ? 2 : -1;
                return 1;
            }
            if (field == 3 || field == 4) return rest.size() >= 1 ? 1 : -1; // faction, level u8
            if (field == 5) return rest.size() >= 8 ? 8 : -1;     // waypoint: 2 f32 (0x33F53C0 -> 0x87ACF0)
            if (field == 6) return rest.size() >= 7 ? 7 : -1;     // ping data (0x33F51C0 -> 0x5ce7aa0: u8 + f32 + bool + u8 = 7)
            if (field == 7) return rest.size() >= 9 ? 9 : -1;     // ping target (0x33F5210 -> 0x5ce7bb0)
            if (field == 8) {                                     // houseIds replicated container
                hub::Reader r(rest);
                const std::uint32_t changes = r.size();
                if (!r.ok()) return -1;
                if (changes == 0U) {
                    const std::uint8_t has = r.u8();
                    if (has != 0U) (void)r.size64();
                    const std::uint32_t count = r.size();
                    if (!r.ok() || r.left() < static_cast<std::size_t>(count) * 16U) return -1;
                    return static_cast<int>(r.position() + static_cast<std::size_t>(count) * 16U);
                }
                return -1;
            }
        }
        return -1;
    }
    if (type == 3408) {
        if (group == 0 && field == 0) return rest.size() >= 16 ? 16 : -1;
        if (group == 1) {
            if (field == 0) return rest.size() >= 4 ? 4 : -1;
            if (field == 1) return rest.size() >= 1 ? 1 : -1;
            if (field == 2) {
                hub::Reader r(rest);
                const std::uint32_t count = r.size();
                if (!r.ok()) return -1;
                const std::size_t bytes = static_cast<std::size_t>(count) * 21U;
                return r.position() + bytes <= rest.size() ? static_cast<int>(r.position() + bytes) : -1;
            }
            if (field == 3) return rest.size() >= 8 ? 8 : -1;
        }
        return -1;
    }
    if (type == 4251) {
        if (group == 0) {
            if (field == 0 || field == 3) return tests::detail::value_size(1755, 0, 0, rest);
            if (field == 1 || field == 4) return rest.size() >= 8 ? 8 : -1;
            if (field == 2 || field == 5 || field == 6) return rest.size() >= 1 ? 1 : -1;
        }
        return -1;
    }
    return tests::detail::value_size(type, group, field, rest);
}

bool read_extended_state(std::span<const std::uint8_t> data, std::size_t& position, tests::Fragment& fragment) {
    const unsigned groups = extended_group_count(fragment.type);
    if (groups == 0 || position >= data.size()) {
        return false;
    }
    const std::uint8_t groupMask = data[position++];
    auto read_one = [&](unsigned group, unsigned field) -> bool {
        const int sz = extended_value_size(fragment.type, group, field, data.subspan(position));
        if (sz < 0 || position + static_cast<std::size_t>(sz) > data.size()) {
            return false;
        }
        fragment.fields[{group, field}] = hub::Bytes(data.begin() + static_cast<std::ptrdiff_t>(position),
                                                     data.begin() + static_cast<std::ptrdiff_t>(position + sz));
        position += static_cast<std::size_t>(sz);
        return true;
    };
    for (unsigned group = 0; group < groups; ++group) {
        if ((groupMask & (1U << group)) == 0) {
            continue;
        }
        if (fragment.type == 11) {
            hub::Reader r(data.subspan(position));
            const std::uint64_t mask = r.size64();
            position += r.position();
            for (unsigned f = 0; f < 64; ++f) {
                if (((mask >> f) & 1U) != 0 && !read_one(group, f)) return false;
            }
            continue;
        }
        for (unsigned base = 0;; base += 7) {
            if (position >= data.size()) return false;
            const std::uint8_t mask = data[position++];
            for (unsigned bit = 0; bit < 7; ++bit) {
                if ((mask & (1U << bit)) != 0 && !read_one(group, base + bit)) return false;
            }
            if ((mask & 0x80U) == 0) break;
        }
    }
    return true;
}

tests::Bundle read_extended_bundle(std::span<const std::uint8_t> body) {
    tests::Bundle bundle;
    hub::Reader r(body);
    if (r.u8() != 1) {
        return bundle;
    }
    bundle.sequence = r.size64();
    bundle.instance = r.u8();
    (void)r.u8();
    const std::uint8_t unreliable = r.u8();
    const std::uint8_t hasControl = r.u8();
    if (unreliable > 1 || hasControl > 1) {
        return bundle;
    }
    if (hasControl == 1) {
        const std::uint32_t stopCount = r.size();
        const std::uint32_t count = r.size();
        if (stopCount > count || count > 100) {
            return bundle;
        }
        for (std::uint32_t i = 0; i < count; ++i) {
            (i < stopCount ? bundle.stops : bundle.pauses).push_back(r.u16());
        }
    }
    const std::uint32_t payloadSize = r.size();
    if (!r.ok() || r.position() + payloadSize != body.size()) {
        return bundle;
    }
    const auto payload = body.subspan(r.position());
    std::size_t pos = 0;
    while (pos < payload.size()) {
        hub::Reader head(payload.subspan(pos));
        tests::Record rec;
        rec.interest = head.size();
        const unsigned count = head.u8();
        pos += head.position();
        for (unsigned i = 0; i < count; ++i) {
            hub::Reader fh(payload.subspan(pos));
            tests::Fragment frag;
            frag.slot = fh.size();
            frag.type = fh.size();
            pos += fh.position();
            if (!read_extended_state(payload, pos, frag)) {
                return bundle;
            }
            rec.fragments.push_back(std::move(frag));
        }
        bundle.records.push_back(std::move(rec));
    }
    bundle.complete = (pos == payload.size());
    return bundle;
}

// ---------- Real DTLS 1.2 over UDP Client ----------

class DtlsUdpClient {
public:
    ~DtlsUdpClient() { close(); }

    bool connect(const std::string& host, std::uint16_t port) {
        close();
        m_fd = ::socket(AF_INET, SOCK_DGRAM, 0);
        if (m_fd < 0) return false;
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(port);
        ::inet_pton(AF_INET, host.c_str(), &addr.sin_addr);
        if (::connect(m_fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
            close();
            return false;
        }

        mbedtls_entropy_init(&m_entropy);
        mbedtls_ctr_drbg_init(&m_drbg);
        mbedtls_ssl_config_init(&m_conf);
        mbedtls_ssl_init(&m_ssl);
        m_inited = true;

        static const char kPers[] = "soulwarden-test-buddy";
        if (mbedtls_ctr_drbg_seed(&m_drbg, mbedtls_entropy_func, &m_entropy,
                                  reinterpret_cast<const unsigned char*>(kPers), sizeof(kPers) - 1) != 0) {
            close();
            return false;
        }
        if (mbedtls_ssl_config_defaults(&m_conf, MBEDTLS_SSL_IS_CLIENT,
                                        MBEDTLS_SSL_TRANSPORT_DATAGRAM,
                                        MBEDTLS_SSL_PRESET_DEFAULT) != 0) {
            close();
            return false;
        }
        mbedtls_ssl_conf_authmode(&m_conf, MBEDTLS_SSL_VERIFY_NONE);
        mbedtls_ssl_conf_min_tls_version(&m_conf, MBEDTLS_SSL_VERSION_TLS1_2);
        mbedtls_ssl_conf_max_tls_version(&m_conf, MBEDTLS_SSL_VERSION_TLS1_2);
        mbedtls_ssl_conf_rng(&m_conf, mbedtls_ctr_drbg_random, &m_drbg);
        mbedtls_ssl_conf_handshake_timeout(&m_conf, 300, 4000);
        if (mbedtls_ssl_setup(&m_ssl, &m_conf) != 0) {
            close();
            return false;
        }
        mbedtls_ssl_set_timer_cb(&m_ssl, this, &DtlsUdpClient::set_timer, &DtlsUdpClient::get_timer);
        mbedtls_ssl_set_bio(&m_ssl, this, &DtlsUdpClient::bio_send, &DtlsUdpClient::bio_recv, &DtlsUdpClient::bio_recv_timeout);

        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
        for (;;) {
            const int rc = mbedtls_ssl_handshake(&m_ssl);
            if (rc == 0) {
                m_connected = true;
                return true;
            }
            if (rc != MBEDTLS_ERR_SSL_WANT_READ && rc != MBEDTLS_ERR_SSL_WANT_WRITE && rc != MBEDTLS_ERR_SSL_TIMEOUT) {
                close();
                return false;
            }
            if (std::chrono::steady_clock::now() >= deadline) {
                close();
                return false;
            }
        }
    }

    bool send(std::span<const std::uint8_t> data) {
        if (!m_connected || data.empty()) return false;
        const int rc = mbedtls_ssl_write(&m_ssl, data.data(), data.size());
        return rc > 0;
    }

    std::vector<hub::Bytes> poll_recv(int timeoutMs) {
        std::vector<hub::Bytes> out;
        if (!m_connected) return out;
        for (int iter = 0; iter < 32; ++iter) {
            pollfd pfd{};
            pfd.fd = m_fd;
            pfd.events = POLLIN;
            const int pr = ::poll(&pfd, 1, iter == 0 ? timeoutMs : 0);
            if (pr <= 0) break;
            std::uint8_t buf[4096];
            const int n = mbedtls_ssl_read(&m_ssl, buf, sizeof(buf));
            if (n > 0) {
                out.emplace_back(buf, buf + n);
            } else if (n == MBEDTLS_ERR_SSL_WANT_READ || n == MBEDTLS_ERR_SSL_WANT_WRITE) {
                continue;
            } else {
                break;
            }
        }
        return out;
    }

    void close() {
        if (m_connected) {
            mbedtls_ssl_close_notify(&m_ssl);
            m_connected = false;
        }
        if (m_inited) {
            mbedtls_ssl_free(&m_ssl);
            mbedtls_ssl_config_free(&m_conf);
            mbedtls_ctr_drbg_free(&m_drbg);
            mbedtls_entropy_free(&m_entropy);
            m_inited = false;
        }
        if (m_fd >= 0) {
            ::close(m_fd);
            m_fd = -1;
        }
    }

private:
    static int bio_send(void* ctx, const unsigned char* buf, std::size_t len) {
        auto* self = static_cast<DtlsUdpClient*>(ctx);
        const ssize_t n = ::send(self->m_fd, buf, len, 0);
        if (n < 0) return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
        return static_cast<int>(n);
    }

    static int bio_recv(void* ctx, unsigned char* buf, std::size_t len) {
        auto* self = static_cast<DtlsUdpClient*>(ctx);
        const ssize_t n = ::recv(self->m_fd, buf, len, MSG_DONTWAIT);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) return MBEDTLS_ERR_SSL_WANT_READ;
            return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
        }
        return static_cast<int>(n);
    }

    static int bio_recv_timeout(void* ctx, unsigned char* buf, std::size_t len, std::uint32_t timeoutMs) {
        auto* self = static_cast<DtlsUdpClient*>(ctx);
        pollfd pfd{};
        pfd.fd = self->m_fd;
        pfd.events = POLLIN;
        const int pr = ::poll(&pfd, 1, static_cast<int>(timeoutMs == 0 ? 500U : timeoutMs));
        if (pr == 0) return MBEDTLS_ERR_SSL_TIMEOUT;
        if (pr < 0) return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
        return bio_recv(ctx, buf, len);
    }

    static void set_timer(void* ctx, std::uint32_t intMs, std::uint32_t finMs) {
        auto* self = static_cast<DtlsUdpClient*>(ctx);
        self->m_intMs = intMs;
        self->m_finMs = finMs;
        self->m_timerStart = std::chrono::steady_clock::now();
    }

    static int get_timer(void* ctx) {
        auto* self = static_cast<DtlsUdpClient*>(ctx);
        if (self->m_finMs == 0) return -1;
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - self->m_timerStart).count();
        if (elapsed >= static_cast<long long>(self->m_finMs)) return 2;
        if (elapsed >= static_cast<long long>(self->m_intMs)) return 1;
        return 0;
    }

    int m_fd{-1};
    bool m_inited{false};
    bool m_connected{false};
    mbedtls_entropy_context m_entropy{};
    mbedtls_ctr_drbg_context m_drbg{};
    mbedtls_ssl_config m_conf{};
    mbedtls_ssl_context m_ssl{};
    std::uint32_t m_intMs{0};
    std::uint32_t m_finMs{0};
    std::chrono::steady_clock::time_point m_timerStart{};
};

// ---------- Packet Logger ----------

class PacketLog {
public:
    explicit PacketLog(const std::string& path) {
        if (!path.empty()) {
            m_file.open(path, std::ios::out | std::ios::app);
        }
    }

    void write(const std::string& who, const std::string& dir, const std::string& detail) {
        const std::string line = "[" + timestamp_now() + "] [" + who + "] " + dir + " " + detail;
        if (m_file.is_open()) {
            m_file << line << "\n";
            m_file.flush();
        }
    }

private:
    std::ofstream m_file;
};

// ---------- Buddy Session ----------

struct BuddyConfig {
    std::string host{"127.0.0.1"};
    std::uint16_t httpPort{32200};
    std::uint16_t udpPort{32210};
    std::string steamId{"76561199999900001"};
    std::string personaName{"TestBuddyA"};
    std::string characterName{"TestBuddyA"};
    std::string sliceIdsPath{(std::filesystem::path(std::getenv("HOME") != nullptr ? std::getenv("HOME") : ".") / ".local/share/soulwarden/gamedata/slice-ids.json").string()};
    std::string dbPath{(std::filesystem::path(std::getenv("HOME") != nullptr ? std::getenv("HOME") : ".") / ".local/share/soulwarden/data/soulwarden.sqlite3").string()};
    std::string followName;
    std::string chatMessage{"Test Buddy reporting in!"};
    std::uint64_t tradeCoin{1};
    std::string tradeItemId{"OreT1"};
    bool autoAcceptGroup{true};
    bool autoAcceptTrade{true};
    bool autoAnswerTrade{true};
    float spawnX{8880.0F};
    float spawnY{4250.0F};
    float spawnZ{30.0F};
};

struct ObservedPlayer {
    std::string name;
    std::string characterId;
    float x{0.0F};
    float y{0.0F};
    float z{0.0F};
    bool hasPos{false};
};

struct BuddyStats {
    bool parsed1994{false};
    bool parsed942{false};
    bool parsed3408{false};
    bool parsed4251{false};
    bool parsed2652{false};
    bool parsed3506{false};
    bool parsed2179{false};
    bool gotGroupChat7{false};
    std::string lastGroupId;
    std::string lastGroupDataId;
    std::vector<std::string> lastGroupMembers;
    std::string lastGroupChatText;
    std::uint32_t lastTradeEndCode{999};
    std::uint64_t lastOwnOfferedCoin{0};
    std::uint64_t lastOtherOfferedCoin{0};
    std::size_t lastOwnOfferedItems{0};
    std::size_t lastOtherOfferedItems{0};
    std::uint64_t maxOwnOfferedCoin{0};
    std::uint64_t maxOtherOfferedCoin{0};
    std::size_t maxOwnOfferedItems{0};
    std::size_t maxOtherOfferedItems{0};
    std::size_t tradeEndCount{0};
    std::size_t tradeStartCount{0};
};

class BuddyClient {
public:
    BuddyClient(BuddyConfig cfg, const gamedata::SliceIds& sliceIds, PacketLog& log)
        : m_cfg(std::move(cfg)), m_sliceIds(sliceIds), m_log(log), m_wire(41000) {}

    bool provision_via_http() {
        const std::string ticket = tests::local_ticket_text(m_cfg.steamId, m_cfg.personaName);
        const std::string tokenBody = json{{"platformAuth", {{"ticket", ticket}}}}.dump();
        const HttpReply tokResp = http_request(
            m_cfg.host, m_cfg.httpPort, "POST", "/games/newworld/tokens",
            {{"Host", "tokenservice.soulwarden.local"}}, tokenBody);
        m_log.write(m_cfg.characterName, "HTTP", "POST /games/newworld/tokens -> " + std::to_string(tokResp.status));
        if (tokResp.status != 200) {
            std::cerr << "[" << m_cfg.characterName << "] token login failed HTTP " << tokResp.status << ": " << tokResp.body << "\n";
            return false;
        }
        const json tokJson = json::parse(tokResp.body, nullptr, false);
        if (!tokJson.is_object() || !tokJson.contains("accessToken")) {
            std::cerr << "[" << m_cfg.characterName << "] missing accessToken\n";
            return false;
        }
        m_accessToken = tokJson["accessToken"].get<std::string>();
        if (tokJson.contains("account") && tokJson["account"].is_object()
            && tokJson["account"].contains("personaId") && tokJson["account"]["personaId"].is_string()) {
            m_personaId = tokJson["account"]["personaId"].get<std::string>();
        }

        std::vector<std::pair<std::string, std::string>> gwHeaders = {
            {"Host", "gateway.soulwarden.local"},
            {"x-nw-auth", m_accessToken},
        };
        if (const char* adminTok = std::getenv("SOULWARDEN_ADMIN_TOKEN"); adminTok != nullptr && adminTok[0] != '\0') {
            gwHeaders.emplace_back("X-Soulwarden-Admin", adminTok);
        }
        const HttpReply infoResp = http_request(
            m_cfg.host, m_cfg.httpPort, "GET", "/prod/game/getlogininfo",
            gwHeaders, "");
        m_log.write(m_cfg.characterName, "HTTP", "GET /prod/game/getlogininfo -> " + std::to_string(infoResp.status));
        if (infoResp.status != 200) {
            std::cerr << "[" << m_cfg.characterName << "] getlogininfo failed HTTP " << infoResp.status << ": " << infoResp.body << "\n";
            return false;
        }
        const json infoJson = json::parse(infoResp.body, nullptr, false);
        if (!infoJson.contains("LoginInfoList")) return false;
        const json& list = infoJson["LoginInfoList"];
        std::string worldId = tests::kWorldId;
        if (list.contains("Worlds") && list["Worlds"].is_array() && !list["Worlds"].empty()) {
            worldId = list["Worlds"][0].value("WorldId", worldId);
        }
        if (list.contains("Characters") && list["Characters"].is_array()) {
            for (const auto& ch : list["Characters"]) {
                if (ch.value("Name", "") == m_cfg.characterName) {
                    m_characterId = ch.value("CharacterId", "");
                    if (m_personaId.empty()) m_personaId = ch.value("PersonaId", "");
                    break;
                }
            }
        }

        if (m_characterId.empty()) {
            state::MenuDocument doc;
            doc.name = m_cfg.characterName;
            doc.worldId = worldId;
            doc.backstory = "Archetype_Soldier";
            const std::string createBody = json{
                {"Name", m_cfg.characterName},
                {"SkipFtue", true},
                {"CharacterCreationParams", state::make_menu_document(doc)},
            }.dump();
            const HttpReply crResp = http_request(
                m_cfg.host, m_cfg.httpPort, "POST", "/prod/game/worlds/" + worldId + "/characters",
                gwHeaders, createBody);
            m_log.write(m_cfg.characterName, "HTTP", "POST create_character -> " + std::to_string(crResp.status));
            if (crResp.status != 200 && crResp.status != 201) {
                std::cerr << "[" << m_cfg.characterName << "] create_character failed HTTP " << crResp.status << ": " << crResp.body << "\n";
                return false;
            }
            const json crJson = json::parse(crResp.body, nullptr, false);
            if (crJson.contains("CharacterId")) {
                m_characterId = crJson["CharacterId"].get<std::string>();
            } else if (crJson.contains("Character") && crJson["Character"].contains("CharacterId")) {
                m_characterId = crJson["Character"]["CharacterId"].get<std::string>();
            }
            if (m_characterId.empty()) {
                const HttpReply info2 = http_request(
                    m_cfg.host, m_cfg.httpPort, "GET", "/prod/game/getlogininfo",
                    {{"Host", "gateway.soulwarden.local"}, {"x-nw-auth", m_accessToken}}, "");
                const json j2 = json::parse(info2.body, nullptr, false);
                if (j2.contains("LoginInfoList") && j2["LoginInfoList"].contains("Characters")) {
                    for (const auto& ch : j2["LoginInfoList"]["Characters"]) {
                        if (ch.value("Name", "") == m_cfg.characterName) {
                            m_characterId = ch.value("CharacterId", "");
                            if (m_personaId.empty()) m_personaId = ch.value("PersonaId", "");
                            break;
                        }
                    }
                }
            }
        }

        if (m_personaId.empty() && !m_cfg.dbPath.empty()) {
            state::Store store;
            if (store.open(m_cfg.dbPath)) {
                if (const auto acc = store.find_account_of_steam_id(m_cfg.steamId)) {
                    m_personaId = acc->personaId;
                }
            }
        }
        return !m_characterId.empty() && !m_personaId.empty();
    }

    void prepare_offline_test_character() {
        if (m_cfg.dbPath.empty() || m_characterId.empty()) return;
        if (m_cfg.steamId.rfind("765611999999", 0) != 0) return;

        state::Store store;
        if (!store.open(m_cfg.dbPath)) return;

        if (!m_cfg.followName.empty()) {
            const auto targetCharId = store.find_character_id_by_name(m_cfg.followName);
            const auto targetRow = targetCharId ? store.find_character(*targetCharId) : std::nullopt;
            if (targetRow && targetRow->position.has_value()) {
                m_cfg.spawnX = targetRow->position->x + 2.0F;
                m_cfg.spawnY = targetRow->position->y;
                m_cfg.spawnZ = targetRow->position->z;
                m_log.write(m_cfg.characterName, "INFO", "follow target " + m_cfg.followName + " found at ("
                    + std::to_string(targetRow->position->x) + ", " + std::to_string(targetRow->position->y) + ", " + std::to_string(targetRow->position->z) + ")");
            }
        }

        (void)store.set_character_position(m_characterId, state::WorldPosition{m_cfg.spawnX, m_cfg.spawnY, m_cfg.spawnZ});

        const auto items = store.list_items(m_characterId);
        bool hasTradeItem = false;
        std::uint32_t maxSlot = 0;
        for (const auto& it : items) {
            if (it.container == state::kContainerBag) {
                maxSlot = std::max(maxSlot, it.slot + 1U);
                if (it.itemId == m_cfg.tradeItemId && it.quantity >= 1 && (it.flags & 0xFFU) == 0) {
                    hasTradeItem = true;
                    m_bagTradeItemHex = it.instanceId;
                }
            }
        }
        const std::uint64_t curCoin = store.currency(m_characterId, state::kCurrencyCoin);
        if (!hasTradeItem || curCoin < 500U) {
            std::vector<state::ItemRow> add;
            if (!hasTradeItem) {
                state::ItemRow row;
                std::string u = state::new_uuid();
                u.erase(std::remove(u.begin(), u.end(), '-'), u.end());
                row.instanceId = u;
                row.container = state::kContainerBag;
                row.slot = maxSlot;
                row.itemId = m_cfg.tradeItemId;
                row.quantity = 10;
                row.gearScore = 100;
                row.durability = 1000;
                row.maxDurability = 1000;
                row.flags = 0;
                row.chrono = maxSlot + 10U;
                m_bagTradeItemHex = row.instanceId;
                add.push_back(std::move(row));
            }
            const std::uint64_t newCoin = std::max<std::uint64_t>(curCoin, 5000ULL);
            (void)store.write_items(m_characterId, {}, add, newCoin);
            m_log.write(m_cfg.characterName, "INFO", "seeded offline test buddy: item=" + m_cfg.tradeItemId + " hex=" + m_bagTradeItemHex + " coin=" + std::to_string(newCoin));
        }
    }

    bool connect_and_register() {
        if (!m_dtls.connect(m_cfg.host, m_cfg.udpPort)) {
            std::cerr << "[" << m_cfg.characterName << "] DTLS connect failed\n";
            return false;
        }
        m_log.write(m_cfg.characterName, "DTLS", "connected to " + m_cfg.host + ":" + std::to_string(m_cfg.udpPort));

        send_raw(m_wire.connect_request(), "carrier_connect");
        std::this_thread::sleep_for(std::chrono::milliseconds(80));
        pump(100);

        tests::Registration reg;
        reg.characterId = m_characterId;
        reg.personaId = m_personaId;
        reg.steamId = m_cfg.steamId;
        reg.personaName = m_cfg.personaName;
        send_raw(m_wire.registration(reg), "RegistrationRequestV3(19)");

        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (m_ownEntityId == 0 && std::chrono::steady_clock::now() < deadline) {
            pump(50);
        }
        if (m_ownEntityId == 0) {
            std::cerr << "[" << m_cfg.characterName << "] failed to receive own EntityId in initial bundle\n";
            return false;
        }

        send_objectives_autopin();
        send_position(m_cfg.spawnX, m_cfg.spawnY, m_cfg.spawnZ);
        pump(150);
        return true;
    }

    void disconnect() {
        if (m_ownEntityId != 0) {
            send_raw(m_wire.carrier_close(), "carrier_close");
        }
        m_dtls.close();
    }

    void send_position(float x, float y, float z) {
        m_posX = x;
        m_posY = y;
        m_posZ = z;
        send_raw(m_wire.report_at(++m_inputSeq, x, y, z), "ClientInput(1589) pos");
    }

    void send_group_invite(const std::string& targetName) {
        hub::Writer body;
        body.u64(target_of("Social/9d7614d2-ef0c-479f-aa39-a8e44338cc86"));
        body.u64(m_ownEntityId);
        body.string(targetName);
        body.zeros(16);
        body.u8(0);
        send_raw(m_wire.component_message(rep::kTypeGroupInvite, m_ownActor.bytes, body.data()),
                 "GroupInvite(3492) target=" + targetName);
    }

    void send_group_reply(const std::array<std::uint8_t, 16>& inviteUuid, bool accept) {
        hub::Writer body;
        body.u64(target_of("Social/9d7614d2-ef0c-479f-aa39-a8e44338cc86"));
        body.u64(m_ownEntityId);
        body.raw(inviteUuid);
        body.u32(accept ? 1U : 2U);
        send_raw(m_wire.component_message(rep::kTypeGroupReplyInvite, m_ownActor.bytes, body.data()),
                 "GroupReplyInvite(3495) accept=" + std::string(accept ? "true" : "false"));
    }

    void send_group_chat(const std::string& text) {
        hub::Writer body;
        body.u64(target_of(rep::kChatComponentName));
        body.u64(m_ownEntityId);
        body.u32(rep::kChatChannelGroup);
        body.string(text);
        body.string("");
        body.size(0);
        send_raw(m_wire.component_message(rep::kTypeSendChatMessage, m_ownActor.bytes, body.data()),
                 "SendChatMessage(1291) ch=7 body=" + text);
    }

    void send_trade_invite(const std::string& targetCharId) {
        hub::Writer body;
        body.u64(target_of(rep::kGenericInviteComponentName));
        body.u64(m_ownEntityId);
        body.u32(0x54524144U);
        body.u8(0U);
        body.string(targetCharId);
        send_raw(m_wire.component_message(rep::kTypeGenericInviteSend, m_ownActor.bytes, body.data()),
                 "GenericInviteSend(3404) target=" + targetCharId);
    }

    void send_trade_invite_reply(bool accept) {
        hub::Writer body;
        body.u64(target_of(rep::kGenericInviteComponentName));
        body.u64(m_ownEntityId);
        body.u8(accept ? 1U : 0U);
        send_raw(m_wire.component_message(rep::kTypeGenericInviteReply, m_ownActor.bytes, body.data()),
                 "GenericInviteReply(3406) accept=" + std::string(accept ? "true" : "false"));
    }

    void send_trade_coin(std::uint64_t coin) {
        hub::Writer body;
        body.u64(target_of(rep::kP2PTradeComponentName));
        body.u64(m_ownEntityId);
        body.u64(coin);
        send_raw(m_wire.component_message(rep::kTypeTradeUpdateOfferedCoin, m_ownActor.bytes, body.data()),
                 "TradeUpdateCoin(122) coin=" + std::to_string(coin));
    }

    void send_trade_item(const std::string& instanceHex, std::uint64_t qty) {
        if (instanceHex.size() != 32U) return;
        std::array<std::uint8_t, 16> uuid{};
        for (std::size_t i = 0; i < 16U; ++i) {
            uuid[i] = static_cast<std::uint8_t>(std::stoul(instanceHex.substr(i * 2U, 2U), nullptr, 16));
        }
        hub::Writer body;
        body.u64(target_of(rep::kP2PTradeComponentName));
        body.u64(m_ownEntityId);
        body.size(1U);
        body.raw(uuid);
        body.u64(qty);
        send_raw(m_wire.component_message(rep::kTypeTradeUpdateOfferedItems, m_ownActor.bytes, body.data()),
                 "TradeUpdateItems(1437) inst=" + instanceHex + " qty=" + std::to_string(qty));
    }

    void send_trade_lock() {
        send_raw(m_wire.component_call(rep::kTypeTradeLockInOffer, m_ownActor.bytes,
                                       target_of(rep::kP2PTradeComponentName), m_ownEntityId),
                 "TradeLockInOffer(4202)");
    }

    void send_trade_confirm() {
        send_raw(m_wire.component_call(rep::kTypeTradeConfirm, m_ownActor.bytes,
                                       target_of(rep::kP2PTradeComponentName), m_ownEntityId),
                 "TradeConfirm(495)");
    }

    void send_trade_cancel(std::uint32_t reason = 1) {
        hub::Writer body;
        body.u64(target_of(rep::kP2PTradeComponentName));
        body.u64(m_ownEntityId);
        body.u32(reason);
        send_raw(m_wire.component_message(rep::kTypeTradeCancel, m_ownActor.bytes, body.data()),
                 "TradeCancel(4252) reason=" + std::to_string(reason));
    }

    void pump(int timeoutMs) {
        const auto datagrams = m_dtls.poll_recv(timeoutMs);
        if (!datagrams.empty()) {
            const std::size_t before = m_wire.got.size();
            m_wire.read(datagrams);
            const hub::Bytes ack = m_wire.acknowledgement();
            if (!ack.empty()) {
                m_dtls.send(ack);
            }
            for (std::size_t i = before; i < m_wire.got.size(); ++i) {
                handle_server_message(m_wire.got[i]);
            }
        }
    }

    [[nodiscard]] const std::string& character_id() const { return m_characterId; }
    [[nodiscard]] const std::string& bag_trade_item_hex() const { return m_bagTradeItemHex; }
    [[nodiscard]] const BuddyStats& stats() const { return m_stats; }

private:
    std::uint64_t target_of(const char* name) const {
        if (const auto* comp = m_sliceIds.find_named(name)) {
            return m_sliceIds.target(m_ownEntityId, *comp);
        }
        return m_ownEntityId;
    }

    void send_objectives_autopin() {
        hub::Writer body;
        body.u64(target_of(rep::kObjectivesComponentName));
        body.u64(m_ownEntityId);
        body.size(0U);
        send_raw(m_wire.component_message(rep::kTypeObjectiveAutoPinning, m_ownActor.bytes, body.data()),
                 "SetObjectiveAutoPinning(2709)");
    }

    void send_raw(const hub::Bytes& datagram, const std::string& label) {
        if (datagram.empty()) return;
        const bool ok = m_dtls.send(datagram);
        m_log.write(m_cfg.characterName, ok ? "SEND" : "SEND_ERR", label + " (" + std::to_string(datagram.size()) + "B)");
    }

    void handle_server_message(const tests::Sent& msg) {
        m_log.write(m_cfg.characterName, "RECV", "type=" + std::to_string(msg.type) + " (" + std::to_string(msg.body.size()) + "B)");
        if (msg.type == 8) {
            handle_bundle(msg.body);
            return;
        }
        if (msg.type == rep::kTypeReceiveBatchedChatMessages) {
            handle_chat_batch(msg.body);
            return;
        }
        if (msg.type == rep::kTypeTradeSessionStarted) {
            if (msg.body.size() >= 33U && msg.body[16] == 0x05U) {
                std::array<std::uint8_t, 16> partner{};
                std::memcpy(partner.data(), msg.body.data() + 17U, 16U);
                m_stats.parsed2652 = true;
                ++m_stats.tradeStartCount;
                m_inTrade = true;
                m_tradeAnsweredThisSession = false;
                m_log.write(m_cfg.characterName, "PARSE", "2652 OnTradeSessionStarted partner=" + uuid_dashed(partner));
                if (m_cfg.autoAnswerTrade && !m_tradeAnsweredThisSession) {
                    m_tradeAnsweredThisSession = true;
                    if (!m_bagTradeItemHex.empty()) {
                        send_trade_item(m_bagTradeItemHex, 1U);
                    }
                    if (m_cfg.tradeCoin > 0U) {
                        send_trade_coin(m_cfg.tradeCoin);
                    }
                    send_trade_lock();
                }
            }
            return;
        }
        if (msg.type == rep::kTypeTradeOtherPlayerConfirmed) {
            if (msg.body.size() >= 16U) {
                m_stats.parsed3506 = true;
                m_log.write(m_cfg.characterName, "PARSE", "3506 OnOtherPlayerConfirmed");
                if (m_cfg.autoAnswerTrade && m_inTrade) {
                    send_trade_confirm();
                }
            }
            return;
        }
        if (msg.type == rep::kTypeTradeSessionEnded) {
            if (msg.body.size() >= 20U) {
                hub::Reader r(std::span<const std::uint8_t>(msg.body).subspan(16U));
                const std::uint32_t code = r.u32();
                m_stats.parsed2179 = true;
                m_stats.lastTradeEndCode = code;
                ++m_stats.tradeEndCount;
                m_inTrade = false;
                m_log.write(m_cfg.characterName, "PARSE", "2179 OnTradeSessionEnded code=" + std::to_string(code));
            }
            return;
        }
    }

    void handle_chat_batch(std::span<const std::uint8_t> body) {
        if (body.size() < 17U) return;
        hub::Reader r(body);
        (void)r.u64();
        (void)r.u64();
        const std::uint32_t count = r.size();
        for (std::uint32_t i = 0; i < count && r.ok(); ++i) {
            const std::string senderId = r.string();
            const std::string senderName = r.string();
            (void)r.u8();
            const std::string recipient = r.string();
            const std::uint32_t channel = r.u32();
            const std::string text = r.string();
            const std::string filtered = r.string();
            for (int k = 0; k < 5; ++k) (void)r.u8();
            const std::uint32_t links = r.size();
            for (std::uint32_t l = 0; l < links; ++l) {
                for (std::size_t b = 0; b < rep::kChatLinkSize; ++b) (void)r.u8();
            }
            (void)r.u32();
            (void)r.string();
            (void)r.u8();
            (void)r.u8();
            if (!r.ok()) break;
            m_log.write(m_cfg.characterName, "CHAT", "ch=" + std::to_string(channel) + " from=" + senderName + " text=" + text);
            if (channel == rep::kChatChannelGroup) {
                m_stats.gotGroupChat7 = true;
                m_stats.lastGroupChatText = text;
            }
        }
    }

    void handle_bundle(std::span<const std::uint8_t> body) {
        const tests::Bundle b = read_extended_bundle(body);
        for (const tests::Record& rec : b.records) {
            for (const tests::Fragment& frag : rec.fragments) {
                if (frag.type == 10 && m_ownEntityId == 0) {
                    const auto actorBytes = tests::field_of(frag, 0, 1);
                    if (actorBytes.size() == 16U) {
                        std::memcpy(m_ownActor.bytes.data(), actorBytes.data(), 16U);
                        m_ownEntityId = world::entity_group_id(m_ownActor);
                        m_log.write(m_cfg.characterName, "PARSE", "own EntityId=" + std::to_string(m_ownEntityId) + " actor=" + world::actor_text(m_ownActor));
                    }
                } else if (frag.type == 3935 && rec.interest != 1) {
                    auto& pl = m_players[rec.interest];
                    if (const auto f0 = tests::field_of(frag, 2, 0); f0.size() > 1) {
                        hub::Reader r(f0.subspan(1));
                        pl.characterId = r.string();
                    }
                    if (const auto f1 = tests::field_of(frag, 2, 1); !f1.empty()) {
                        hub::Reader r(f1);
                        pl.name = r.string();
                    }
                } else if (frag.type == 11 && rec.interest != 1) {
                    if (const auto f0 = tests::field_of(frag, 0, 0); f0.size() >= 12U) {
                        hub::Reader r(f0);
                        auto& pl = m_players[rec.interest];
                        pl.x = r.f32();
                        pl.y = r.f32();
                        pl.z = r.f32();
                        pl.hasPos = true;
                        if (!m_cfg.followName.empty() && pl.name == m_cfg.followName) {
                            const float dx = pl.x - m_posX;
                            const float dy = pl.y - m_posY;
                            if (dx * dx + dy * dy > 9.0F) {
                                send_position(pl.x + 2.0F, pl.y, pl.z);
                            }
                        }
                    }
                } else if (frag.type == 1994) {
                    m_stats.parsed1994 = true;
                    if (const auto g0 = tests::field_of(frag, 0, 0); g0.size() == 16U) {
                        std::array<std::uint8_t, 16> raw{};
                        std::memcpy(raw.data(), g0.data(), 16U);
                        const bool zero = std::all_of(raw.begin(), raw.end(), [](std::uint8_t b) { return b == 0; });
                        const std::string gid = zero ? std::string{} : uuid_dashed(raw);
                        const bool joined = m_stats.lastGroupId.empty() && !gid.empty();
                        m_stats.lastGroupId = gid;
                        m_log.write(m_cfg.characterName, "PARSE", "1994 GroupsComponent groupId=" + gid);
                        if (joined && !m_cfg.chatMessage.empty() && !m_sentWelcomeChat) {
                            m_sentWelcomeChat = true;
                            send_group_chat(m_cfg.chatMessage);
                        }
                    }
                    if (const auto inb = tests::field_of(frag, 1, 5); !inb.empty()) {
                        hub::Reader r(inb);
                        (void)r.size();
                        const std::uint8_t hasSeq = r.u8();
                        if (hasSeq != 0) (void)r.size64();
                        const std::uint8_t count = r.u8();
                        if (r.ok() && count > 0) {
                            std::array<std::uint8_t, 16> inviteUuid{};
                            for (std::uint8_t& byte : inviteUuid) byte = r.u8();
                            m_log.write(m_cfg.characterName, "PARSE", "1994 inboundGroupInvite uuid=" + uuid_dashed(inviteUuid));
                            if (m_cfg.autoAcceptGroup && inviteUuid != m_lastRepliedGroupInvite) {
                                m_lastRepliedGroupInvite = inviteUuid;
                                send_group_reply(inviteUuid, true);
                            }
                        }
                    }
                } else if (frag.type == 942) {
                    m_stats.parsed942 = true;
                    if (const auto g38 = tests::field_of(frag, 0, 38); g38.size() == 16U) {
                        std::array<std::uint8_t, 16> raw{};
                        std::memcpy(raw.data(), g38.data(), 16U);
                        m_stats.lastGroupDataId = uuid_dashed(raw);
                    }
                    std::vector<std::string> names;
                    for (unsigned f = 33; f <= 37; ++f) {
                        if (const auto mb = tests::field_of(frag, 0, f); !mb.empty() && (mb[0] & 1U) != 0U && mb.size() > 17U) {
                            hub::Reader r(mb.subspan(17U));
                            const std::string nm = r.string();
                            if (!nm.empty()) names.push_back(nm);
                        }
                    }
                    if (!names.empty()) m_stats.lastGroupMembers = names;
                    m_log.write(m_cfg.characterName, "PARSE", "942 GroupData groupId=" + m_stats.lastGroupDataId + " members=" + std::to_string(names.size()));
                } else if (frag.type == 3408) {
                    m_stats.parsed3408 = true;
                    std::array<std::uint8_t, 16> invId{};
                    if (const auto f0 = tests::field_of(frag, 0, 0); f0.size() == 16U) {
                        std::memcpy(invId.data(), f0.data(), 16U);
                    }
                    const bool nonZero = std::any_of(invId.begin(), invId.end(), [](std::uint8_t c) { return c != 0; });
                    m_log.write(m_cfg.characterName, "PARSE", "3408 GenericInvite inviteId=" + uuid_dashed(invId));
                    if (nonZero && invId != m_lastRepliedGenericInvite && m_cfg.autoAcceptTrade) {
                        m_lastRepliedGenericInvite = invId;
                        send_trade_invite_reply(true);
                    }
                } else if (frag.type == 4251) {
                    m_stats.parsed4251 = true;
                    if (const auto f1 = tests::field_of(frag, 0, 1); f1.size() == 8U) {
                        hub::Reader r(f1);
                        m_stats.lastOwnOfferedCoin = r.u64();
                    }
                    if (const auto f4 = tests::field_of(frag, 0, 4); f4.size() == 8U) {
                        hub::Reader r(f4);
                        m_stats.lastOtherOfferedCoin = r.u64();
                    }
                    if (const auto f0 = tests::field_of(frag, 0, 0); !f0.empty()) {
                        hub::Reader r(f0);
                        if (r.size() == 0) {
                            if (r.u8() != 0) (void)r.size64();
                            m_stats.lastOwnOfferedItems = r.size();
                        }
                    }
                    if (const auto f3 = tests::field_of(frag, 0, 3); !f3.empty()) {
                        hub::Reader r(f3);
                        if (r.size() == 0) {
                            if (r.u8() != 0) (void)r.size64();
                            m_stats.lastOtherOfferedItems = r.size();
                        }
                    }
                    m_stats.maxOwnOfferedCoin = std::max(m_stats.maxOwnOfferedCoin, m_stats.lastOwnOfferedCoin);
                    m_stats.maxOtherOfferedCoin = std::max(m_stats.maxOtherOfferedCoin, m_stats.lastOtherOfferedCoin);
                    m_stats.maxOwnOfferedItems = std::max(m_stats.maxOwnOfferedItems, m_stats.lastOwnOfferedItems);
                    m_stats.maxOtherOfferedItems = std::max(m_stats.maxOtherOfferedItems, m_stats.lastOtherOfferedItems);
                    bool ownLocked = false;
                    bool otherLocked = false;
                    if (const auto f2 = tests::field_of(frag, 0, 2); f2.size() == 1U) ownLocked = f2[0] != 0;
                    if (const auto f5 = tests::field_of(frag, 0, 5); f5.size() == 1U) otherLocked = f5[0] != 0;
                    m_log.write(m_cfg.characterName, "PARSE",
                        "4251 P2PTrade ownCoin=" + std::to_string(m_stats.lastOwnOfferedCoin)
                        + " otherCoin=" + std::to_string(m_stats.lastOtherOfferedCoin)
                        + " ownItems=" + std::to_string(m_stats.lastOwnOfferedItems)
                        + " otherItems=" + std::to_string(m_stats.lastOtherOfferedItems)
                        + " ownLocked=" + std::to_string(ownLocked)
                        + " otherLocked=" + std::to_string(otherLocked));
                    if (m_cfg.autoAnswerTrade && m_inTrade && ownLocked && otherLocked) {
                        send_trade_confirm();
                    }
                }
            }
        }
    }

    BuddyConfig m_cfg;
    const gamedata::SliceIds& m_sliceIds;
    PacketLog& m_log;
    DtlsUdpClient m_dtls;
    tests::FakeClient m_wire;
    std::string m_accessToken;
    std::string m_personaId;
    std::string m_characterId;
    world::ActorId m_ownActor{};
    world::EntityId m_ownEntityId{0};
    std::uint16_t m_inputSeq{0};
    float m_posX{0.0F};
    float m_posY{0.0F};
    float m_posZ{0.0F};
    std::string m_bagTradeItemHex;
    bool m_sentWelcomeChat{false};
    bool m_inTrade{false};
    bool m_tradeAnsweredThisSession{false};
    std::array<std::uint8_t, 16> m_lastRepliedGroupInvite{};
    std::array<std::uint8_t, 16> m_lastRepliedGenericInvite{};
    std::map<std::uint32_t, ObservedPlayer> m_players;
    BuddyStats m_stats;
};

int run_selftest(const BuddyConfig& baseCfg, const std::string& logPath) {
    gamedata::SliceIds sliceIds;
    if (!sliceIds.load(baseCfg.sliceIdsPath)) {
        std::cerr << "FAIL: could not load slice-ids.json from " << baseCfg.sliceIdsPath << "\n";
        return 1;
    }
    PacketLog log(logPath);

    BuddyConfig cfgA = baseCfg;
    cfgA.steamId = "76561199999900001";
    cfgA.personaName = "TestBuddyA";
    cfgA.characterName = "TestBuddyA";
    cfgA.autoAcceptGroup = false;
    cfgA.autoAcceptTrade = false;
    cfgA.autoAnswerTrade = false;
    cfgA.spawnX = 8880.0F;
    cfgA.spawnY = 4250.0F;
    cfgA.spawnZ = 30.0F;

    BuddyConfig cfgB = baseCfg;
    cfgB.steamId = "76561199999900002";
    cfgB.personaName = "TestBuddyB";
    cfgB.characterName = "TestBuddyB";
    cfgB.autoAcceptGroup = true;
    cfgB.autoAcceptTrade = true;
    cfgB.autoAnswerTrade = false;
    cfgB.chatMessage = "Hello from TestBuddyB on group chat 7!";
    cfgB.spawnX = 8882.0F;
    cfgB.spawnY = 4250.0F;
    cfgB.spawnZ = 30.0F;

    BuddyClient a(cfgA, sliceIds, log);
    BuddyClient b(cfgB, sliceIds, log);

    if (!a.provision_via_http() || !b.provision_via_http()) {
        std::cerr << "FAIL: HTTP account/character provisioning failed\n";
        return 1;
    }
    a.prepare_offline_test_character();
    b.prepare_offline_test_character();

    if (!a.connect_and_register() || !b.connect_and_register()) {
        std::cerr << "FAIL: DTLS/UDP registration failed\n";
        return 1;
    }

    auto pump_both = [&](int ms) {
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
        while (std::chrono::steady_clock::now() < until) {
            a.pump(25);
            b.pump(25);
        }
    };

    // 1. Group up: A invites B -> B auto-accepts (1994 -> 3495) -> both get 1994 + 942 + group chat 7
    a.send_group_invite(cfgB.characterName);
    pump_both(800);
    a.send_group_chat("Hello from TestBuddyA on group chat 7!");
    pump_both(600);

    // 2. Trade #1 (happy path): A invites B (3404) -> B auto-accepts (3408 -> 3406) -> both get 2652
    a.send_trade_invite(b.character_id());
    pump_both(800);

    a.send_trade_item(a.bag_trade_item_hex(), 1U);
    a.send_trade_coin(1U);
    b.send_trade_item(b.bag_trade_item_hex(), 1U);
    b.send_trade_coin(1U);
    pump_both(500);
    a.send_trade_lock();
    b.send_trade_lock();
    pump_both(500);
    a.send_trade_confirm();
    pump_both(400);
    b.send_trade_confirm();
    pump_both(600);

    const std::size_t endsAfterTrade1 = a.stats().tradeEndCount;
    const std::uint32_t trade1Code = a.stats().lastTradeEndCode;

    // 3. Trade #2 (cancel path): A invites B -> both get 2652 -> A adds coin -> B cancels (4252) -> both get 2179
    a.send_trade_invite(b.character_id());
    pump_both(800);
    a.send_trade_coin(5U);
    pump_both(400);
    b.send_trade_cancel(1U);
    pump_both(600);

    const std::size_t endsAfterTrade2 = a.stats().tradeEndCount;

    a.disconnect();
    b.disconnect();

    const bool ok1994 = a.stats().parsed1994 && b.stats().parsed1994 && !a.stats().lastGroupId.empty() && a.stats().lastGroupId == b.stats().lastGroupId;
    const bool ok942  = a.stats().parsed942 && b.stats().parsed942 && a.stats().lastGroupMembers.size() >= 2;
    const bool okChat = a.stats().gotGroupChat7 && b.stats().gotGroupChat7;
    const bool ok3408 = b.stats().parsed3408;
    const bool ok2652 = a.stats().parsed2652 && b.stats().parsed2652 && a.stats().tradeStartCount >= 2;
    const bool ok4251 = a.stats().parsed4251 && b.stats().parsed4251 && a.stats().maxOtherOfferedCoin >= 1;
    const bool ok3506 = b.stats().parsed3506;
    const bool ok2179 = a.stats().parsed2179 && b.stats().parsed2179 && endsAfterTrade1 >= 1 && trade1Code == 0 && endsAfterTrade2 > endsAfterTrade1;

    const auto tag = [](bool v) { return v ? "PASS" : "FAIL"; };
    std::cout << "=== Soulwarden Test Buddy Live Self-Test ===\n"
              << "  1994 (GroupsComponent):        " << tag(ok1994) << " (groupId=" << a.stats().lastGroupId << ")\n"
              << "  942  (GroupData):              " << tag(ok942)  << " (members=" << a.stats().lastGroupMembers.size() << ")\n"
              << "  293  (Group chat ch 7):        " << tag(okChat) << " (A_got='" << a.stats().lastGroupChatText << "', B_got='" << b.stats().lastGroupChatText << "')\n"
              << "  3408 (GenericInvite):          " << tag(ok3408) << "\n"
              << "  2652 (OnTradeSessionStarted):  " << tag(ok2652) << " (starts=" << a.stats().tradeStartCount << ")\n"
              << "  4251 (P2PTradeState):          " << tag(ok4251) << " (maxOtherCoin=" << a.stats().maxOtherOfferedCoin << ", maxOtherItems=" << a.stats().maxOtherOfferedItems << ")\n"
              << "  3506 (OnOtherPlayerConfirmed): " << tag(ok3506) << "\n"
              << "  2179 (OnTradeSessionEnded):    " << tag(ok2179) << " (trade1Code=" << trade1Code << ", totalEnds=" << endsAfterTrade2 << ")\n"
              << "  Packet log: " << logPath << "\n";

    const bool allOk = ok1994 && ok942 && okChat && ok3408 && ok2652 && ok4251 && ok3506 && ok2179;
    std::cout << "SELFTEST RESULT: " << (allOk ? "PASS" : "FAIL") << "\n";
    return allOk ? 0 : 1;
}

void print_usage() {
    std::cout << "Usage: soulwarden-test-buddy [options]\n"
              << "  --selftest                 Run live two-buddy group/chat/trade/cancel self-test\n"
              << "  --follow <CharacterName>   Spawn near and follow named player\n"
              << "  --invite-group <Name>      Send group invite (3492) to named player after login\n"
              << "  --invite-trade <NameOrId>  Send generic trade invite (3404) to target after login\n"
              << "  --name <BuddyName>         Buddy character name (default: TestBuddyA)\n"
              << "  --steam-id <SteamId>       Fake Steam ID (default: 76561199999900001)\n"
              << "  --host <IP>                Server host (default: 127.0.0.1)\n"
              << "  --http-port <Port>         HTTP port (default: 32200)\n"
              << "  --udp-port <Port>          UDP DTLS port (default: 32210)\n"
              << "  --trade-coin <N>           Coin to offer in trades (default: 1)\n"
              << "  --trade-item <ItemId>      Cheap item to offer in trades (default: OreT1)\n"
              << "  --chat-msg <Text>          Line to post in group chat 7 on join\n"
              << "  --log <Path>               Packet log file (default: /tmp/soulwarden-test-buddy.log)\n"
              << "  --x <F> --y <F> --z <F>    Explicit spawn coordinates\n";
}

} // namespace

int main(int argc, char** argv) {
    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);

    BuddyConfig cfg;
    bool selftest = false;
    std::string logPath = "/tmp/soulwarden-test-buddy.log";
    std::string inviteGroup;
    std::string inviteTrade;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        auto next = [&]() -> std::string { return (i + 1 < argc) ? argv[++i] : ""; };
        if (arg == "--selftest") selftest = true;
        else if (arg == "--follow") cfg.followName = next();
        else if (arg == "--invite-group") inviteGroup = next();
        else if (arg == "--invite-trade") inviteTrade = next();
        else if (arg == "--name") { cfg.characterName = next(); cfg.personaName = cfg.characterName; }
        else if (arg == "--steam-id") cfg.steamId = next();
        else if (arg == "--host") cfg.host = next();
        else if (arg == "--http-port") cfg.httpPort = static_cast<std::uint16_t>(std::stoul(next()));
        else if (arg == "--udp-port") cfg.udpPort = static_cast<std::uint16_t>(std::stoul(next()));
        else if (arg == "--trade-coin") cfg.tradeCoin = std::stoull(next());
        else if (arg == "--trade-item") cfg.tradeItemId = next();
        else if (arg == "--chat-msg") cfg.chatMessage = next();
        else if (arg == "--log") logPath = next();
        else if (arg == "--slice-ids") cfg.sliceIdsPath = next();
        else if (arg == "--db") cfg.dbPath = next();
        else if (arg == "--x") cfg.spawnX = std::stof(next());
        else if (arg == "--y") cfg.spawnY = std::stof(next());
        else if (arg == "--z") cfg.spawnZ = std::stof(next());
        else if (arg == "--help" || arg == "-h") { print_usage(); return 0; }
    }

    if (selftest) {
        return run_selftest(cfg, logPath);
    }

    gamedata::SliceIds sliceIds;
    if (!sliceIds.load(cfg.sliceIdsPath)) {
        std::cerr << "Could not load slice-ids.json from " << cfg.sliceIdsPath << "\n";
        return 1;
    }
    PacketLog log(logPath);
    BuddyClient buddy(cfg, sliceIds, log);
    if (!buddy.provision_via_http()) return 1;
    buddy.prepare_offline_test_character();
    if (!buddy.connect_and_register()) return 1;

    std::cout << "Test Buddy '" << cfg.characterName << "' online (charId=" << buddy.character_id()
              << ", follow='" << cfg.followName << "', log=" << logPath << "). Ctrl-C or SIGTERM to stop.\n"
              << std::flush;

    if (!inviteGroup.empty()) {
        buddy.send_group_invite(inviteGroup);
    }
    if (!inviteTrade.empty()) {
        std::string targetId = inviteTrade;
        if (!cfg.dbPath.empty() && inviteTrade.find('-') == std::string::npos) {
            state::Store store;
            if (store.open(cfg.dbPath)) {
                if (const auto cid = store.find_character_id_by_name(inviteTrade)) {
                    targetId = *cid;
                }
            }
        }
        buddy.send_trade_invite(targetId);
    }

    auto lastHeartbeat = std::chrono::steady_clock::now();
    while (!g_stop.load()) {
        buddy.pump(100);
        const auto now = std::chrono::steady_clock::now();
        if (now - lastHeartbeat >= std::chrono::seconds(2)) {
            lastHeartbeat = now;
            buddy.send_position(cfg.spawnX, cfg.spawnY, cfg.spawnZ);
        }
    }

    buddy.disconnect();
    std::cout << "Test Buddy '" << cfg.characterName << "' disconnected.\n";
    return 0;
}

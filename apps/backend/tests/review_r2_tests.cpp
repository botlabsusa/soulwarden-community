// Review R2: logging privacy, HTTP error context and diagnostics timeout.

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <regex>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "core/capture/http_capture.h"
#include "core/logging/log.h"
#include "server/http/request_handler.h"
#include "service/http_server.h"
#include "support/cases.h"
#include "support/check.h"
#include "support/server_host.h"
#include "support/test_players.h"

namespace soulwarden::backend::tests {
namespace {

namespace fs = std::filesystem;

std::string read_file(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
}

bool has(const std::string& text, const std::string& part) {
    return text.find(part) != std::string::npos;
}

class HexEnvironment {
public:
    HexEnvironment() {
        const char* value = std::getenv(kName);
        if (value != nullptr) {
            m_saved = value;
        }
        set(nullptr);
    }
    ~HexEnvironment() {
        set(m_saved ? m_saved->c_str() : nullptr);
    }
    HexEnvironment(const HexEnvironment&) = delete;
    HexEnvironment& operator=(const HexEnvironment&) = delete;

    static void set(const char* value) {
        if (value == nullptr) {
            ::unsetenv(kName);
        } else {
            ::setenv(kName, value, 1);
        }
    }

private:
    static constexpr const char* kName = "SOULWARDEN_LOG_PACKET_HEX";
    std::optional<std::string> m_saved;
};

std::vector<std::string> packet_logs(ServerHost& host, FakeClient& client, const Player& player) {
    const std::size_t start = log_lines().size();
    host.enter(client, player.registration());
    host.steps(2, {&client});
    std::vector<std::string> result;
    for (std::size_t i = start; i < log_lines().size(); ++i) {
        const std::string& line = log_lines()[i];
        if (line.rfind("rep: in ", 0) == 0 || line.rfind("rep: out ", 0) == 0
            || line.rfind("rep: message on channel", 0) == 0) {
            result.push_back(line);
        }
    }
    return result;
}

void packet_logging(const Options&) {
    HexEnvironment environment;
    ServerHost host;
    const Player player = add_player(host.store, kSteamIdA, "Tester A", "aaaaaaaa-0000-4000-8000-00000000000a", "Alpha",
                                     state::WorldPosition{100.0F, 200.0F, 50.0F});
    const std::regex hidden(R"(^rep: (in [0-9]+|out [0-9]+|message on channel [0-9]+) \([0-9]+ bytes\) \(payload not logged\) \[s)");
    const std::regex raw(R"(^rep: (in [0-9]+|out [0-9]+|message on channel [0-9]+) \([0-9]+ bytes\) [0-9a-f]+(\.\.\.)? \[s)");

    unsigned port = 27100;
    const auto verify_hidden = [&](const std::string& label) {
        FakeClient client(static_cast<std::uint16_t>(port++));
        const auto lines = packet_logs(host, client, player);
        bool in = false, out = false, message = false, all = !lines.empty();
        for (const auto& line : lines) {
            in = in || line.rfind("rep: in ", 0) == 0;
            out = out || line.rfind("rep: out ", 0) == 0;
            message = message || line.rfind("rep: message on channel", 0) == 0;
            all = all && std::regex_search(line, hidden);
        }
        check(all && in && out && message,
              "R2-1: " + label + ": incoming, outgoing and message logs keep direction and length without raw bytes ("
                  + std::to_string(lines.size()) + " lines)");
    };
    verify_hidden("default");
    HexEnvironment::set("0");
    verify_hidden("SOULWARDEN_LOG_PACKET_HEX=0");

    HexEnvironment::set("1");
    FakeClient client(static_cast<std::uint16_t>(port++));
    const auto lines = packet_logs(host, client, player);
    bool in = false, out = false, message = false, all = !lines.empty();
    for (const auto& line : lines) {
        in = in || line.rfind("rep: in ", 0) == 0;
        out = out || line.rfind("rep: out ", 0) == 0;
        message = message || line.rfind("rep: message on channel", 0) == 0;
        all = all && std::regex_search(line, raw);
    }
    check(all && in && out && message, "R2-1: SOULWARDEN_LOG_PACKET_HEX=1 records raw hexadecimal packet payloads");
    HexEnvironment::set(nullptr);
    verify_hidden("after disabling");
}

service::HttpRequest make_request(const std::string& method, const std::string& target, const std::string& body = {}) {
    service::HttpRequest request;
    request.method = method;
    request.target = target;
    const std::size_t query = target.find('?');
    request.path = target.substr(0, query);
    request.query = query == std::string::npos ? std::string{} : target.substr(query + 1);
    request.host = "localhost";
    request.body = body;
    return request;
}

class Captures {
public:
    explicit Captures(const Options& options) : m_folder(options.workDirectory / "r2-captures") {
        fs::remove_all(m_folder);
        fs::create_directories(m_folder);
        capture::enable(m_folder.string());
    }
    ~Captures() {
        std::error_code error;
        fs::remove_all(m_folder, error);
    }
    Captures(const Captures&) = delete;
    Captures& operator=(const Captures&) = delete;

    std::string record(const service::HttpRequest& request, const service::HttpResponse& response, const std::string& route = "test.route") {
        for (const auto& entry : fs::directory_iterator(m_folder)) {
            fs::remove_all(entry.path());
        }
        capture::record(request, response, route);
        std::string result;
        for (const auto& entry : fs::directory_iterator(m_folder)) {
            result += read_file(entry.path());
        }
        return result;
    }

private:
    fs::path m_folder;
};

std::string joined_logs() {
    std::string text;
    for (const auto& line : log_lines()) {
        text += line + "\n";
    }
    return text;
}

void query_stripping(const Options& options) {
    Captures captures(options);
    server::http::Router router;
    std::string received;
    router.add("*", "", "*", "test.query", [&](const server::http::RouteContext& context) {
        received = context.request.query;
        return server::http::json_reply(200, "{}");
    });
    for (const std::string path : {"/items", "/v1/auth/login", "/admin/v1/test", "/unknown"}) {
        const auto request = make_request("GET", path + "?token=query-secret&x=1");
        (void)server::http::handle_request(router, request);
        check(received == "token=query-secret&x=1", "R2-2: the handler still receives the query of " + path);
        const std::string file = captures.record(request, service::HttpResponse{});
        check(has(file, "GET " + path + "?(not recorded)\n") && !has(file, "query-secret"),
              "R2-2: the capture removes the query of " + path);
        check(log_count(" localhost" + path + "?(not recorded) -> 200") == 1, "R2-2: the access log removes the query of " + path);
    }
    check(!has(joined_logs(), "query-secret"), "R2-2: no log line contains the query");
    check(capture::recorded_target(make_request("GET", "/items")) == "/items", "R2-2: a path without a query is unchanged");
    check(capture::recorded_target(make_request("GET", "/items?")).find('=') == std::string::npos
              && capture::recorded_target(make_request("GET", "http://localhost/items?a=secret")) == "http://localhost/items?(not recorded)",
          "R2-2: an absolute URL loses its query");
    check(capture::recorded_target(make_request("GET", "/items#fragment-secret")) == "/items?(not recorded)",
          "R2-2: a fragment is not recorded");

    log::write("test: fetch %s and %s unchanged %s", "https://example.test/a?token=url-secret",
               "wss://example.test/b?key=ws-secret", "http://example.test/plain");
    check(log_count("test: fetch https://example.test/a?(not recorded) and wss://example.test/b?(not recorded) unchanged http://example.test/plain") == 1,
          "R2-2: URLs in other log lines lose their queries");
    const std::string mark = " [s7]";
    {
        const log::Context context(mark);
        log::write("test: %s", "http://example.test/?x=1");
    }
    check(!log_lines().empty() && log_lines().back() == "test: http://example.test/?(not recorded) [s7]",
          "R2-2: removing a query preserves the session mark");

    auto request = make_request("GET", "/items");
    request.headers = {{"Referer", "http://localhost/page?token=referer-secret"}};
    service::HttpResponse response;
    response.headers = {{"Location", "/next?code=location-secret"}};
    const std::string file = captures.record(request, response);
    check(has(file, "Referer: http://localhost/page?(not recorded)") && has(file, "Location: /next?(not recorded)")
              && !has(file, "referer-secret") && !has(file, "location-secret"),
          "R2-2: captured URL headers lose their queries");
}

void header_redaction(const Options& options, const std::string& id, const std::vector<std::string>& names) {
    Captures captures(options);
    for (const auto& name : names) {
        auto request = make_request("GET", "/items");
        request.headers = {{name, "request-secret-value"}, {"X-Normal", "visible-request"}};
        service::HttpResponse response;
        response.headers = {{name, "reply-secret-value"}, {"X-Normal", "visible-reply"}};
        const std::string file = captures.record(request, response);
        check(has(file, name + ": (not recorded)\nX-Normal: visible-request")
                  && has(file, name + ": (not recorded)\nX-Normal: visible-reply")
                  && !has(file, "request-secret-value") && !has(file, "reply-secret-value"),
              id + ": request and reply capture redact " + name);
        check(request.headers.front().second == "request-secret-value" && response.headers.front().second == "reply-secret-value",
              id + ": the actual request and reply keep " + name);
    }
}

void cookies(const Options& options) {
    header_redaction(options, "R2-3", {"Cookie", "cOoKiE"});
}

void set_cookies(const Options& options) {
    header_redaction(options, "R2-4", {"Set-Cookie", "set-cookie"});
}

void admin_header(const Options& options) {
    header_redaction(options, "R2-5", {"X-Soulwarden-Admin", "x-soulwarden-admin"});
}

void reply_tokens(const Options& options) {
    header_redaction(options, "R2-6", {"X-Auth-Token", "X-Refresh-Token", "Authorization", "X-Soulwarden-Session",
                                     "x-nw-auth", "x-amzn-token"});
    Captures captures(options);
    service::HttpResponse response;
    response.headers = {{"X-Custom-One", "Bearer bearer-secret"},
                        {"X-Custom-Two", "eyJhbGciOiJIUzI1NiJ9.eyJzdWIiOiIxIn0.signature"},
                        {"Cache-Control", "no-store"}};
    const std::string file = captures.record(make_request("GET", "/items"), response);
    check(has(file, "X-Custom-One: (not recorded)") && has(file, "X-Custom-Two: (not recorded)")
              && !has(file, "bearer-secret") && !has(file, "eyJhbGci") && has(file, "Cache-Control: no-store"),
          "R2-6: token values in other reply headers are redacted and normal headers stay");
}

void body_redaction(const Options& options) {
    Captures captures(options);
    const std::vector<std::pair<std::string, std::string>> routes = {
        {"/v1/auth/login", "auth.login"},
        {"/prod/game/getlogininfo/jwt", "gateway.get_login_info"},
        {"/prod/game/login/queue/v2", "gateway.queue_login"},
        {"/games/newworld/tokens", "omni.create_token"},
        {"/prod/credentials/omni", "gateway.omni_credentials"},
        {"/", "aws.sts"},
        {"/admin/v1/guests", "admin.guests_post"},
    };
    for (const auto& [path, route] : routes) {
        const auto request = make_request("POST", path, "opaque-request-secret");
        service::HttpResponse response;
        response.body = std::string("\0binary-reply-secret", 20);
        const std::string file = captures.record(request, response, route);
        check(has(file, "REQUEST BODY 21 bytes\n(not recorded)\n") && has(file, "20 bytes\n(not recorded)\n")
                  && !has(file, "opaque-request-secret") && !has(file, "62 69 6e 61 72 79") && !has(file, "binary-reply-secret"),
              "R2-7: request and reply bodies of " + route + " are not recorded");
    }

    service::HttpResponse response;
    response.body = R"({"nested":[{"accessToken":"nested-reply-secret"}]})";
    std::string file = captures.record(make_request("POST", "/admin/v1/commands", R"({"password":"nested-request-secret"})"),
                                       response, "admin.commands");
    check(!has(file, "nested-request-secret") && !has(file, "nested-reply-secret")
              && file.find("(not recorded)") != std::string::npos,
          "R2-7: credential fields on other routes are not recorded");

    response.body = R"({"items":["TestOre"]})";
    file = captures.record(make_request("POST", "/admin/v1/commands", R"({"command":"give_item"})"), response, "admin.commands");
    check(has(file, R"({"command":"give_item"})") && has(file, R"({"items":["TestOre"]})"),
          "R2-7: bodies without credentials remain in the capture");
}

std::uint16_t loopback_port() {
    const int probe = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bind(probe, reinterpret_cast<sockaddr*>(&address), sizeof(address));
    socklen_t size = sizeof(address);
    getsockname(probe, reinterpret_cast<sockaddr*>(&address), &size);
    close(probe);
    return ntohs(address.sin_port);
}

/** Sends one request. @return The reply; peer receives the address of this client. */
std::string exchange(std::uint16_t port, const std::string& method, const std::string& target, std::string& peer) {
    const int client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    timeval timeout{3, 0};
    setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(port);
    std::string reply;
    const std::string request = method + " " + target + " HTTP/1.1\r\nHost: localhost\r\nX-Soulwarden-Host: localhost\r\nContent-Length: 0\r\n\r\n";
    if (connect(client, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0) {
        sockaddr_in local{};
        socklen_t size = sizeof(local);
        getsockname(client, reinterpret_cast<sockaddr*>(&local), &size);
        peer = "127.0.0.1:" + std::to_string(ntohs(local.sin_port));
        if (send(client, request.data(), request.size(), MSG_NOSIGNAL) == static_cast<ssize_t>(request.size())) {
            char buffer[4096];
            for (;;) {
                const std::size_t end = reply.find("\r\n\r\n");
                const std::size_t at = reply.find("Content-Length: ");
                if (end != std::string::npos && at != std::string::npos && at < end) {
                    const std::size_t length = std::strtoul(reply.c_str() + at + 16, nullptr, 10);
                    if (reply.size() >= end + 4 + length) {
                        break;
                    }
                }
                const ssize_t n = recv(client, buffer, sizeof(buffer), 0);
                if (n <= 0) {
                    break;
                }
                reply.append(buffer, static_cast<std::size_t>(n));
            }
        }
    }
    close(client);
    return reply;
}

void http_errors(const Options&) {
    net::startup();
    server::http::Router router;
    router.add("POST", "", "/test/throw", "test.throw", [](const server::http::RouteContext&) -> service::HttpResponse {
        throw std::runtime_error("forced failure at http://localhost/inner?token=exception-secret");
    });
    router.add_exact("GET", "localhost", "/test/exact", "test.exact", [](const server::http::RouteContext&) -> service::HttpResponse {
        throw std::runtime_error("exact failure");
    });
    router.add("GET", "", "/test/error", "test.error", [](const server::http::RouteContext&) {
        return server::http::json_reply(503, "{}");
    });

    std::string peerThrow, peerExact, peerError, peerUnknown;
    std::string replyThrow, replyExact, replyError;
    {
        service::HttpServer server;
        const auto port = loopback_port();
        const bool started = server.start("127.0.0.1", port, [&](const service::HttpRequest& request) {
            return server::http::handle_request(router, request);
        });
        check(started, "R2-8: the HTTP listener starts");
        if (!started) {
            return;
        }
        replyThrow = exchange(port, "POST", "/test/throw?token=request-secret", peerThrow);
        replyExact = exchange(port, "GET", "/test/exact?token=request-secret", peerExact);
        replyError = exchange(port, "GET", "/test/error?token=request-secret", peerError);
        (void)exchange(port, "GET", "/test/missing", peerUnknown);
        server.stop();
    }
    check(replyThrow.rfind("HTTP/1.1 400", 0) == 0 && has(replyThrow, "Bad Request") && replyExact.rfind("HTTP/1.1 400", 0) == 0,
          "R2-8: an exception still gives the same 400 reply");
    check(replyError.rfind("HTTP/1.1 503", 0) == 0, "R2-8: an error reply keeps its status");
    check(log_count("http: POST /test/throw failed: forced failure at http://localhost/inner?(not recorded) "
                    "handler=test.throw request=\"POST /test/throw\" peer=" + peerThrow) == 1,
          "R2-8: the exception log names the route, method, path and peer");
    check(log_count("handler=test.exact request=\"GET /test/exact\" peer=" + peerExact) == 1,
          "R2-8: an exact route is named in its exception log");
    check(log_count("http: error status 503 handler=test.error request=\"GET /test/error\" peer=" + peerError) == 1,
          "R2-8: a server error reply logs the same request context");

    std::string peerDirect;
    {
        service::HttpServer server;
        const auto port = loopback_port();
        const bool started = server.start("127.0.0.1", port, [](const service::HttpRequest&) -> service::HttpResponse {
            throw std::runtime_error("direct failure");
        });
        check(started, "R2-8: the second HTTP listener starts");
        if (started) {
            (void)exchange(port, "GET", "/direct?secret=request-secret", peerDirect);
            server.stop();
        }
    }
    check(log_count("http: GET /direct failed: direct failure handler=HttpServer::serve request=\"GET /direct\" peer=" + peerDirect) == 1,
          "R2-8: a handler without a route logs HttpServer::serve");
    const std::string logs = joined_logs();
    check(!has(logs, "request-secret") && !has(logs, "exception-secret"), "R2-8: error logs contain no query values");
}

void diagnostics_timeout(const Options& options) {
    // golden: <repository>/apps/backend/tests/golden
    const fs::path repository = options.goldenDirectory.parent_path().parent_path().parent_path().parent_path();
    check(!fs::exists(repository / "tools" / "win-launcher-gui") && !fs::exists(repository / "tools" / "linux-admin-launcher"),
          "R2-9: the public Community Edition does not include the Admin Launcher");
    check(fs::exists(repository / "tools" / "win-guest-launcher" / "SoulwardenGuestLauncher.csproj"),
          "R2-9: the public Community Edition includes the Windows Guest Launcher");
}

} // namespace

std::vector<Case> review_r2_cases() {
    return {
        {"R2-1", "Review R2: raw hexadecimal packet logging is off by default and can be enabled", packet_logging},
        {"R2-2", "Review R2: logged and captured URLs and paths lose their queries", query_stripping},
        {"R2-3", "Review R2: captures redact Cookie headers", cookies},
        {"R2-4", "Review R2: captures redact Set-Cookie headers", set_cookies},
        {"R2-5", "Review R2: captures redact the X-Soulwarden-Admin header", admin_header},
        {"R2-6", "Review R2: captures redact tokens in reply headers", reply_tokens},
        {"R2-7", "Review R2: captures redact authentication request and reply bodies", body_redaction},
        {"R2-8", "Review R2: HTTP exceptions and errors log the handler and request summary", http_errors},
        {"R2-9", "Review R2: the public tree ships the Guest Launcher and not the Admin Launcher", diagnostics_timeout},
    };
}

} // namespace soulwarden::backend::tests

#include "service/http_server.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <exception>

#include "core/logging/log.h"

namespace soulwarden::backend::service {
namespace {

constexpr std::size_t kMaxHeaderBytes = 64 * 1024;
constexpr std::size_t kMaxBodyBytes = 64 * 1024 * 1024;
/** The stop waits this long for the connection threads. A handler has its own, shorter limits. */
constexpr std::chrono::seconds kConnectionStopLimit{10};

bool equals_ignore_case(const std::string& left, const std::string& right) {
    return left.size() == right.size()
           && std::equal(left.begin(), left.end(), right.begin(), [](char a, char b) {
                  return std::tolower(static_cast<unsigned char>(a))
                         == std::tolower(static_cast<unsigned char>(b));
              });
}

std::string trim(const std::string& text) {
    std::size_t begin = 0;
    std::size_t end = text.size();
    while (begin < end && std::isspace(static_cast<unsigned char>(text[begin]))) {
        ++begin;
    }
    while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1]))) {
        --end;
    }
    return text.substr(begin, end - begin);
}

/** Reads more bytes into the buffer. @return False at end of stream or on error. */
bool fill(net::Socket socket, std::string& buffer) {
    char chunk[16384];
    const auto received = recv(socket, chunk, sizeof(chunk), 0);
    if (received <= 0) {
        return false;
    }
    buffer.append(chunk, static_cast<std::size_t>(received));
    return true;
}

bool send_all(net::Socket socket, const std::string& data) {
    std::size_t sent = 0;
    while (sent < data.size()) {
        const auto result = send(socket,
                                 data.data() + sent,
                                 static_cast<int>(std::min<std::size_t>(data.size() - sent, 1 << 20)),
                                 0);
        if (result <= 0) {
            return false;
        }
        sent += static_cast<std::size_t>(result);
    }
    return true;
}

thread_local const std::string* t_httpRoute = nullptr;

std::string short_text(std::string text, std::size_t limit = 200) {
    if (text.size() > limit) {
        text.resize(limit);
        text += "...";
    }
    for (char& c : text) {
        const auto value = static_cast<unsigned char>(c);
        if (value < 32 || value == 127) {
            c = '_';
        }
    }
    return text;
}

std::string peer_of(net::Socket socket) {
    sockaddr_in address{};
#if defined(_WIN32)
    int size = sizeof(address);
#else
    socklen_t size = sizeof(address);
#endif
    char text[INET_ADDRSTRLEN]{};
    if (getpeername(socket, reinterpret_cast<sockaddr*>(&address), &size) != 0
        || address.sin_family != AF_INET
        || inet_ntop(AF_INET, &address.sin_addr, text, sizeof(text)) == nullptr) {
        return "unknown";
    }
    return std::string(text) + ":" + std::to_string(ntohs(address.sin_port));
}

std::string error_context(net::Socket socket, const HttpRequest& request) {
    const std::string handler = t_httpRoute != nullptr ? *t_httpRoute : std::string("HttpServer::serve");
    return "handler=" + short_text(handler)
           + " request=\"" + short_text(request.method, 20) + " "
           + short_text(request.target.substr(0, request.target.find_first_of("?#"))) + "\""
           + " peer=" + peer_of(socket);
}

const char* reason(int status) {
    switch (status) {
    case 200: return "OK";
    case 201: return "Created";
    case 204: return "No Content";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 409: return "Conflict";
    case 500: return "Internal Server Error";
    default: return "Status";
    }
}

/** Decodes a chunked body that is complete in the buffer. @return False when more data is needed. */
enum class ChunkedState { incomplete, complete, invalid };

ChunkedState decode_chunked(const std::string& buffer, std::size_t offset, std::string& body, std::size_t& consumed) {
    body.clear();
    std::size_t position = offset;
    for (;;) {
        const std::size_t lineEnd = buffer.find("\r\n", position);
        if (lineEnd == std::string::npos) {
            return ChunkedState::incomplete;
        }
        // Code review #408: the size must start with a hex digit (after optional spaces). strtoul would
        // accept "-1" and read it as ULONG_MAX, and a huge size made position + size + 2 wrap.
        std::size_t digits = position;
        while (digits < lineEnd && (buffer[digits] == ' ' || buffer[digits] == '\t')) {
            ++digits;
        }
        if (digits >= lineEnd || std::isxdigit(static_cast<unsigned char>(buffer[digits])) == 0) {
            return ChunkedState::invalid;
        }
        errno = 0;
        const unsigned long long size = std::strtoull(buffer.c_str() + digits, nullptr, 16);
        position = lineEnd + 2;
        if (errno == ERANGE || size > kMaxBodyBytes || size > kMaxBodyBytes - body.size()) {
            return ChunkedState::invalid;
        }
        if (size == 0) {
            const std::size_t trailerEnd = buffer.find("\r\n", position);
            if (trailerEnd == std::string::npos) {
                return ChunkedState::incomplete;
            }
            consumed = trailerEnd + 2;
            return ChunkedState::complete;
        }
        // Overflow-safe: size <= kMaxBodyBytes, so the sums cannot wrap.
        if (buffer.size() < position || buffer.size() - position < size + 2) {
            return ChunkedState::incomplete;
        }
        body.append(buffer, position, static_cast<std::size_t>(size));
        position += static_cast<std::size_t>(size) + 2;
    }
}

} // namespace

void set_http_route(const std::string* route) {
    t_httpRoute = route;
}

std::string HttpRequest::header(const std::string& name) const {
    for (const auto& [key, value] : headers) {
        if (equals_ignore_case(key, name)) {
            return value;
        }
    }
    return {};
}

HttpServer::~HttpServer() {
    stop();
}

bool HttpServer::start(const std::string& host, std::uint16_t port, HttpHandler handler) {
    m_handler = std::move(handler);
    m_listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (m_listener == net::kInvalidSocket) {
        return false;
    }
    int enabled = 1;
    setsockopt(m_listener, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&enabled), sizeof(enabled));
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    if (inet_pton(AF_INET, host.c_str(), &address.sin_addr) != 1) {
        return false;
    }
    if (bind(m_listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0
        || listen(m_listener, 64) != 0) {
        net::close_socket(m_listener);
        m_listener = net::kInvalidSocket;
        return false;
    }
    m_running = true;
    m_acceptThread = std::thread([this] { accept_loop(); });
    return true;
}

void HttpServer::stop() {
    if (!m_running.exchange(false)) {
        return;
    }
#if defined(_WIN32)
    net::close_socket(m_listener);
#else
    shutdown(m_listener, SHUT_RDWR);
    net::close_socket(m_listener);
#endif
    if (m_acceptThread.joinable()) {
        m_acceptThread.join();
    }
    // No new connection comes now. A connection thread waits in recv between two requests:
    // the shutdown of its socket ends that wait. A thread that is in a handler ends after its
    // reply. The thread closes its socket itself.
    std::unique_lock lock(m_connectionsMutex);
    for (const net::Socket socket : m_connections) {
        net::shutdown_socket(socket);
    }
    // The stop waits for each thread: a thread that runs uses this object, and the caller
    // destroys the object after the stop. A time limit only writes a line.
    while (!m_connectionsChanged.wait_for(lock, kConnectionStopLimit, [this] { return m_connections.empty(); })) {
        log::write("http: %zu connection thread(s) still run after %lld s: the stop waits for them handler=HttpServer::stop",
                   m_connections.size(),
                   static_cast<long long>(kConnectionStopLimit.count()));
    }
    // Each thread did its last use of this object. The join waits for the end of the thread
    // function, which uses nothing of this object after it set its mark.
    std::list<Connection> threads;
    threads.swap(m_threads);
    lock.unlock();
    for (Connection& connection : threads) {
        if (connection.thread.joinable()) {
            connection.thread.join();
        }
    }
}

void HttpServer::reap(std::unique_lock<std::mutex>& lock) {
    std::list<Connection> ended;
    for (auto connection = m_threads.begin(); connection != m_threads.end();) {
        const auto next = std::next(connection);
        if (connection->done) {
            ended.splice(ended.end(), m_threads, connection);
        }
        connection = next;
    }
    // A thread with the mark does not take the mutex again: the join needs no lock, and it
    // ends at once.
    lock.unlock();
    for (Connection& connection : ended) {
        connection.thread.join();
    }
    lock.lock();
}

std::size_t HttpServer::connection_count() {
    std::lock_guard lock(m_connectionsMutex);
    return m_connections.size();
}

void HttpServer::accept_loop() {
    while (m_running) {
        const net::Socket client = accept(m_listener, nullptr, nullptr);
        if (client == net::kInvalidSocket) {
            if (!m_running) {
                break;
            }
            continue;
        }
        int enabled = 1;
        setsockopt(client, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&enabled), sizeof(enabled));
        std::unique_lock lock(m_connectionsMutex);
        reap(lock);
        m_connections.insert(client);
        // The thread stays joinable: the stop waits for it before the caller destroys this
        // object. The thread reads its list entry only with the mutex, which this function
        // holds until the entry has the thread.
        m_threads.emplace_back();
        const auto entry = std::prev(m_threads.end());
        entry->thread = std::thread([this, client, entry] {
            serve(client);
            // The socket leaves the list before its close: the number of a closed socket can
            // go to a new connection.
            std::lock_guard guard(m_connectionsMutex);
            m_connections.erase(client);
            net::close_socket(client);
            entry->done = true;
            // The last use of this object: the stop can return after this call.
            m_connectionsChanged.notify_all();
        });
    }
}

void HttpServer::serve(net::Socket socket) {
    std::string buffer;
    for (;;) {
        std::size_t headerEnd;
        while ((headerEnd = buffer.find("\r\n\r\n")) == std::string::npos) {
            if (buffer.size() > kMaxHeaderBytes || !fill(socket, buffer)) {
                return;
            }
        }
        HttpRequest request;
        std::size_t lineStart = 0;
        bool first = true;
        while (lineStart < headerEnd) {
            std::size_t lineEnd = buffer.find("\r\n", lineStart);
            const std::string line = buffer.substr(lineStart, lineEnd - lineStart);
            lineStart = lineEnd + 2;
            if (first) {
                first = false;
                const std::size_t methodEnd = line.find(' ');
                const std::size_t targetEnd = line.rfind(' ');
                if (methodEnd == std::string::npos || targetEnd == methodEnd) {
                    return;
                }
                request.method = line.substr(0, methodEnd);
                request.target = line.substr(methodEnd + 1, targetEnd - methodEnd - 1);
                continue;
            }
            const std::size_t colon = line.find(':');
            if (colon != std::string::npos) {
                request.headers.emplace_back(trim(line.substr(0, colon)), trim(line.substr(colon + 1)));
            }
        }
        const std::size_t bodyStart = headerEnd + 4;
        std::size_t consumed = bodyStart;
        if (equals_ignore_case(request.header("Transfer-Encoding"), "chunked")) {
            for (;;) {
                const ChunkedState state = decode_chunked(buffer, bodyStart, request.body, consumed);
                if (state == ChunkedState::complete) {
                    break;
                }
                if (state == ChunkedState::invalid) {
                    // Code review #408: a malformed chunked body fails the request; the connection closes.
                    return;
                }
                if (buffer.size() > kMaxBodyBytes || !fill(socket, buffer)) {
                    return;
                }
            }
        } else {
            const auto refuse = [&](const std::string& status) {
                const std::string body = "{\"message\":\"" + status.substr(4) + "\"}";
                send_all(socket, "HTTP/1.1 " + status + "\r\nContent-Type: application/json\r\nContent-Length: "
                                     + std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
            };
            const std::string* contentLength = nullptr;
            for (const auto& [key, value] : request.headers) {
                if (equals_ignore_case(key, "Content-Length")) {
                    if (contentLength != nullptr && *contentLength != value) {
                        refuse("400 Bad Request");
                        return;
                    }
                    contentLength = &value;
                }
            }
            std::size_t length = 0;
            if (contentLength == nullptr) {
                // POST, PUT and PATCH must say how long their content is. Other methods without a length have no body.
                if (request.method == "POST" || request.method == "PUT" || request.method == "PATCH") {
                    refuse("411 Length Required");
                    return;
                }
            } else {
                const std::string& text = *contentLength;
                if (text.empty()) {
                    refuse("400 Bad Request");
                    return;
                }
                for (const char c : text) {
                    if (c < '0' || c > '9') {
                        refuse("400 Bad Request");
                        return;
                    }
                    const std::size_t digit = static_cast<std::size_t>(c - '0');
                    if (length > kMaxBodyBytes / 10) {
                        return;
                    }
                    length = length * 10 + digit;
                    if (length > kMaxBodyBytes) {
                        return;
                    }
                }
            }
            while (buffer.size() < bodyStart + length) {
                if (!fill(socket, buffer)) {
                    return;
                }
            }
            request.body = buffer.substr(bodyStart, length);
            consumed = bodyStart + length;
        }
        buffer.erase(0, consumed);

        const std::size_t question = request.target.find('?');
        request.path = request.target.substr(0, question);
        request.query = question == std::string::npos ? std::string{} : request.target.substr(question + 1);
        request.host = request.header("X-Soulwarden-Host");

        // A handler that throws must not stop the process: this thread has no other handler
        // for an exception.
        HttpResponse response;
        bool threw = false;
        t_httpRoute = nullptr;
        try {
            response = m_handler(request);
        } catch (const std::exception& error) {
            threw = true;
            log::write("http: %s %s failed: %s %s", short_text(request.method, 20).c_str(),
                       short_text(request.target.substr(0, request.target.find_first_of("?#"))).c_str(),
                       short_text(log::without_url_queries(error.what()), 500).c_str(),
                       error_context(socket, request).c_str());
            response = HttpResponse{};
            response.status = 400;
            response.body = R"({"message":"Bad Request"})";
        }
        if (!threw && response.status >= 500) {
            log::write("http: error status %d %s", response.status, error_context(socket, request).c_str());
        }
        std::string head = "HTTP/1.1 " + std::to_string(response.status) + " " + reason(response.status) + "\r\n";
        if (!response.contentType.empty()) {
            head += "Content-Type: " + response.contentType + "\r\n";
        }
        for (const auto& [key, value] : response.headers) {
            head += key + ": " + value + "\r\n";
        }
        head += "Content-Length: " + std::to_string(response.body.size()) + "\r\nConnection: keep-alive\r\n\r\n";
        if (!send_all(socket, head) || (!response.body.empty() && !send_all(socket, response.body))) {
            t_httpRoute = nullptr;
            return;
        }
        t_httpRoute = nullptr;
    }
}

} // namespace soulwarden::backend::service

// Code review hardening: chunked HTTP bodies (#408) and carrier messages with a chunk count of 0 (#282).

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include "server/carrier/carrier.h"
#include "service/http_server.h"
#include "support/cases.h"
#include "support/check.h"

namespace soulwarden::backend::tests {
namespace {

namespace carrier = server::carrier;
using Bytes = std::vector<std::uint8_t>;

std::uint16_t free_loopback_port() {
    const int probe = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bind(probe, reinterpret_cast<sockaddr*>(&address), sizeof(address));
    socklen_t length = sizeof(address);
    getsockname(probe, reinterpret_cast<sockaddr*>(&address), &length);
    close(probe);
    return ntohs(address.sin_port);
}

/** Sends one request and reads until the server closes or the timeout. @return false when the connection failed. */
bool http_exchange(std::uint16_t port, const std::string& request, std::string& reply) {
    const int client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    timeval timeout{5, 0};
    setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(port);
    if (connect(client, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
        close(client);
        return false;
    }
    std::size_t sent = 0;
    while (sent < request.size()) {
        const ssize_t n = send(client, request.data() + sent, request.size() - sent, MSG_NOSIGNAL);
        if (n <= 0) {
            break;
        }
        sent += static_cast<std::size_t>(n);
    }
    reply.clear();
    char buffer[4096];
    for (;;) {
        const ssize_t n = recv(client, buffer, sizeof(buffer), 0);
        if (n <= 0) {
            break;
        }
        reply.append(buffer, static_cast<std::size_t>(n));
    }
    close(client);
    return true;
}

void chunked_http_decode(const Options&) {
    net::startup();
    std::mutex mutex;
    std::vector<std::string> bodies;
    service::HttpServer server;
    const std::uint16_t port = free_loopback_port();
    const bool started = server.start("127.0.0.1", port, [&](const service::HttpRequest& request) {
        std::lock_guard guard(mutex);
        bodies.push_back(request.body);
        service::HttpResponse response;
        response.status = 200;
        response.body = "ok:" + request.body;
        return response;
    });
    check(started, "H21O1: the HTTP listener starts on a loopback port");
    if (!started) {
        return;
    }

    std::string reply;
    const std::string valid = "POST /echo HTTP/1.1\r\nHost: localhost\r\nTransfer-Encoding: chunked\r\n\r\n"
                              "4\r\nWiki\r\n5\r\npedia\r\n0\r\n\r\n";
    check(http_exchange(port, valid, reply) && reply.find("200") != std::string::npos && reply.find("ok:Wikipedia") != std::string::npos,
          "H21O1: a valid chunked body still decodes: " + reply);

    const std::string huge = "POST /echo HTTP/1.1\r\nHost: localhost\r\nTransfer-Encoding: chunked\r\n\r\n"
                             "FFFFFFFFFFFFFFFF\r\nab\r\n0\r\n\r\n";
    reply.clear();
    check(http_exchange(port, huge, reply) && reply.find("ok:") == std::string::npos,
          "H21O1: a chunk size of FFFFFFFFFFFFFFFF is rejected without reaching the handler: " + reply);

    const std::string negative = "POST /echo HTTP/1.1\r\nHost: localhost\r\nTransfer-Encoding: chunked\r\n\r\n"
                                 "-1\r\nab\r\n0\r\n\r\n";
    reply.clear();
    check(http_exchange(port, negative, reply) && reply.find("ok:") == std::string::npos,
          "H21O1: a chunk size of -1 is rejected without reaching the handler: " + reply);

    const std::string overLimit = "POST /echo HTTP/1.1\r\nHost: localhost\r\nTransfer-Encoding: chunked\r\n\r\n"
                                  "4000001\r\n";
    reply.clear();
    check(http_exchange(port, overLimit, reply) && reply.find("ok:") == std::string::npos,
          "H21O1: a chunk size above 64 MiB is rejected: " + reply);

    const std::string notHex = "POST /echo HTTP/1.1\r\nHost: localhost\r\nTransfer-Encoding: chunked\r\n\r\n"
                               "zz\r\n\r\n0\r\n\r\n";
    reply.clear();
    check(http_exchange(port, notHex, reply) && reply.find("ok:") == std::string::npos,
          "H21O1: a chunk size line that does not start with a hex digit is rejected: " + reply);

    reply.clear();
    const std::string get = "GET /healthz HTTP/1.1\r\nHost: localhost\r\n\r\n";
    check(http_exchange(port, get, reply) && reply.find("200") != std::string::npos,
          "H21O1: the server still answers after the rejected requests: " + reply);
    server.stop();
    std::lock_guard guard(mutex);
    check(bodies.size() == 2 && bodies[0] == "Wikipedia" && bodies[1].empty(),
          "H21O1: only the valid chunked request and the GET reached the handler (" + std::to_string(bodies.size()) + ")");
}

void put16(Bytes& out, std::uint16_t value) {
    out.push_back(static_cast<std::uint8_t>(value >> 8));
    out.push_back(static_cast<std::uint8_t>(value));
}

/** One reliable message on channel 0 with explicit sequence numbers. chunks < 0: no chunk count field. */
Bytes reliable_datagram(std::uint16_t datagramSequence, std::uint16_t sequence, std::uint16_t reliableSequence, int chunks,
                        const std::string& data) {
    Bytes out{0x80, 0x01};
    put16(out, datagramSequence);
    std::uint8_t flags = 0x20 | 0x01;
    if (chunks >= 0) {
        flags |= 0x04;
    }
    out.push_back(flags);
    put16(out, static_cast<std::uint16_t>(data.size()));
    out.push_back(0);
    if (chunks >= 0) {
        put16(out, static_cast<std::uint16_t>(chunks));
    }
    put16(out, sequence);
    put16(out, reliableSequence);
    out.insert(out.end(), data.begin(), data.end());
    return out;
}

void carrier_zero_chunks(const Options&) {
    std::vector<std::string> delivered;
    carrier::Connection connection([](std::span<const std::uint8_t>) {},
                                   [&](std::uint8_t, std::span<const std::uint8_t> data) {
                                       delivered.emplace_back(data.begin(), data.end());
                                   });

    const Bytes first = reliable_datagram(1, 0, 0, -1, "first");
    connection.receive(first);
    check(delivered.size() == 1 && delivered[0] == "first", "H21O2: a normal reliable message is delivered");

    // A reliable message with the chunks flag and a chunk count of 0. Before the fix, release_received never returns.
    const Bytes zero = reliable_datagram(2, 1, 1, 0, "zero");
    connection.receive(zero);
    check(delivered.size() == 1, "H21O2: a chunk count of 0 delivers nothing and the call returns");

    const Bytes later = reliable_datagram(3, 2, 2, -1, "later");
    connection.receive(later);
    check(delivered.size() == 2 && delivered[1] == "later", "H21O2: a later in-order message is still delivered");

    // The guard in release_received: a zero-chunk message that arrives before its turn is skipped when it gets there.
    std::vector<std::string> second;
    carrier::Connection other([](std::span<const std::uint8_t>) {},
                              [&](std::uint8_t, std::span<const std::uint8_t> data) {
                                  second.emplace_back(data.begin(), data.end());
                              });
    const Bytes futureZero = reliable_datagram(1, 1, 1, 0, "zero");
    other.receive(futureZero);
    check(second.empty(), "H21O2: an out-of-order chunk count of 0 waits and delivers nothing");
    const Bytes head = reliable_datagram(2, 0, 0, -1, "head");
    other.receive(head);
    const Bytes after = reliable_datagram(3, 2, 2, -1, "after");
    other.receive(after);
    check(second.size() == 2 && second[0] == "head" && second[1] == "after",
          "H21O2: the queued chunk count of 0 is skipped and later messages are delivered (" + std::to_string(second.size()) + ")");
}

} // namespace

std::vector<Case> phase21o_hardening_cases() {
    return {
        {"H21O1", "Code review #408: crafted chunked HTTP bodies are rejected and the server stays up", chunked_http_decode},
        {"H21O2", "Code review #282: a carrier message with chunk count 0 is dropped and later messages are delivered", carrier_zero_chunks},
    };
}

} // namespace soulwarden::backend::tests

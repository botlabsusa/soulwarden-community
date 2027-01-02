// Review R1: capture file names, unknown behavior tree nodes and Content-Length validation.

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "core/capture/http_capture.h"
#include "service/http_server.h"
#include "support/cases.h"
#include "support/check.h"
#include "world/behavior_tree.h"

namespace soulwarden::backend::tests {
namespace {

void capture_names(const Options& options) {
    namespace fs = std::filesystem;
    const fs::path base = options.workDirectory / "r1-captures";
    const fs::path folder = base / "inside";
    fs::remove_all(base);
    fs::create_directories(folder);
    fs::create_directories(base / "outside");
    capture::enable(folder.string());

    service::HttpRequest request;
    request.method = "POST";
    request.path = "/healthz";
    request.target = request.path;
    request.host = "localhost";
    capture::record(request, service::HttpResponse{}, "normal");

    request.method = "/../../outside/escape";
    request.path = "/../../outside/path";
    request.target = "/items\r\nINJECTED";
    capture::record(request, service::HttpResponse{}, "unsafe");

    request.method = std::string(300, 'A');
    request.path = "/ok";
    request.target = request.path;
    capture::record(request, service::HttpResponse{}, "long");

    std::size_t inside = 0, outside = 0, normal = 0, unsafe = 0;
    bool safeNames = true, safeLines = true;
    for (const auto& entry : fs::recursive_directory_iterator(base)) {
        if (!entry.is_regular_file()) {
            continue;
        }
        if (entry.path().parent_path() != folder) {
            ++outside;
            continue;
        }
        ++inside;
        const std::string name = entry.path().filename().string();
        safeNames = safeNames && name.size() < 255;
        for (const unsigned char c : entry.path().stem().string()) {
            safeNames = safeNames && (std::isalnum(c) != 0 || c == '_' || c == '-');
        }
        std::ifstream input(entry.path(), std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
        if (text.find("ROUTE normal\nPOST /healthz\n") == 0) {
            ++normal;
        }
        if (text.find("ROUTE unsafe\n") == 0) {
            ++unsafe;
            safeLines = text.find("\nINJECTED") == std::string::npos && text.find("\r") == std::string::npos
                        && text.find("/items__INJECTED\n") != std::string::npos;
        }
    }
    check(inside == 3 && outside == 0, "R1-1: all captures stay in the capture folder (" + std::to_string(inside) + " inside, "
                                           + std::to_string(outside) + " outside)");
    check(safeNames && normal == 1 && unsafe == 1, "R1-1: capture file names contain only safe characters and normal requests keep their text");
    check(safeLines, "R1-1: control characters in the recorded path do not add lines to the capture");
    fs::remove_all(base);
}

void unknown_tree_node(const Options&) {
    namespace tree = world::tree;
    tree::TreeFile file;
    file.name = "r1";
    file.root = R"({"node":"in_fight"})";
    std::string error;
    check(tree::compile(file, {}, error) != nullptr, "R1-2: a known node compiles: " + error);

    file.root = R"({"node":"no_such_node"})";
    error.clear();
    const auto unknown = tree::compile(file, {}, error);
    check(unknown == nullptr && error.find("unknown node \"no_such_node\"") != std::string::npos,
          "R1-2: an unknown node fails to compile with its cause: " + error);

    file.root = R"({"node":"once","child":{"node":"no_such_child"}})";
    error.clear();
    const auto child = tree::compile(file, {}, error);
    check(child == nullptr && error.find("unknown node \"no_such_child\"") != std::string::npos,
          "R1-2: an unknown child node fails to compile: " + error);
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

/** Sends a request and reads the first complete response, or until the server closes. */
std::string exchange(std::uint16_t port, const std::string& request) {
    const int client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    timeval timeout{3, 0};
    setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(port);
    std::string reply;
    if (connect(client, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0
        && send(client, request.data(), request.size(), MSG_NOSIGNAL) == static_cast<ssize_t>(request.size())) {
        char buffer[4096];
        for (;;) {
            const std::size_t end = reply.find("\r\n\r\n");
            const std::size_t lengthAt = reply.find("Content-Length: ");
            if (end != std::string::npos && lengthAt != std::string::npos && lengthAt < end) {
                const std::size_t length = std::strtoul(reply.c_str() + lengthAt + 16, nullptr, 10);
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
    close(client);
    return reply;
}

void content_length(const Options&) {
    net::startup();
    std::atomic<int> handled{0};
    service::HttpServer server;
    const std::uint16_t port = loopback_port();
    const bool started = server.start("127.0.0.1", port, [&](const service::HttpRequest& request) {
        ++handled;
        service::HttpResponse response;
        response.body = "handled:" + request.body;
        return response;
    });
    check(started, "R1-3: the HTTP listener starts on a loopback port");
    if (!started) {
        return;
    }
    const auto expect = [&](const std::string& request, const std::string& status, const std::string& body) {
        const std::string reply = exchange(port, request);
        check(reply.rfind("HTTP/1.1 " + status, 0) == 0 && reply.find(body) != std::string::npos,
              "R1-3: expected " + status + " for " + request.substr(0, request.find("\r\n\r\n")) + "; got " + reply);
    };

    expect("GET / HTTP/1.1\r\nHost: localhost\r\n\r\n", "200", "handled:");
    expect("POST / HTTP/1.1\r\nHost: localhost\r\ncontent-length: 3\r\n\r\nabc", "200", "handled:abc");
    expect("POST / HTTP/1.1\r\nHost: localhost\r\nContent-Length: 0\r\n\r\n", "200", "handled:");
    expect("POST / HTTP/1.1\r\nHost: localhost\r\nTransfer-Encoding: chunked\r\n\r\n2\r\nok\r\n0\r\n\r\n", "200", "handled:ok");

    static const std::vector<std::string> invalid{
std::string(""), std::string("abc"), std::string("-1"), std::string("+1"), std::string("1x"),
                                   std::string("1, 1") };
    for (const std::string& value : invalid) {
        expect("POST / HTTP/1.1\r\nHost: localhost\r\nContent-Length: " + value + "\r\n\r\n", "400", "Bad Request");
    }
    const std::string overflow = exchange(port, "POST / HTTP/1.1\r\nHost: localhost\r\nContent-Length: 999999999999999999999999\r\n\r\n");
    check(overflow.find("handled:") == std::string::npos && overflow.find("200 OK") == std::string::npos,
          "R1-3: a Content-Length above the body limit is rejected: " + overflow);
    expect("POST / HTTP/1.1\r\nHost: localhost\r\nContent-Length: 0\r\nContent-Length: 1\r\n\r\nx", "400", "Bad Request");
    static const std::vector<std::string> methods{"POST", "PUT", "PATCH"};
    for (const std::string& method : methods) {
        expect(method + " / HTTP/1.1\r\nHost: localhost\r\n\r\n{}", "411", "Length Required");
    }
    expect("GET / HTTP/1.1\r\nHost: localhost\r\n\r\n", "200", "handled:");
    server.stop();
    check(handled == 5, "R1-3: only the valid requests reached the handler (" + std::to_string(handled.load()) + ")");
}

} // namespace

std::vector<Case> review_r1_cases() {
    return {
        {"R1-1", "Review R1: capture file names and recorded request lines are sanitized", capture_names},
        {"R1-2", "Review R1: an unknown behavior tree node fails to compile", unknown_tree_node},
        {"R1-3", "Review R1: missing and invalid Content-Length headers are rejected", content_length},
    };
}

} // namespace soulwarden::backend::tests

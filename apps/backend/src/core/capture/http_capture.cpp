#include "core/capture/http_capture.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <initializer_list>
#include <fstream>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

namespace soulwarden::backend::capture {
namespace {

std::string g_directory;
std::atomic<unsigned> g_sequence{0};

std::string sanitize(const std::string& text) {
    std::string output;
    for (const char character : text) {
        output += std::isalnum(static_cast<unsigned char>(character)) != 0 ? character : '_';
        if (output.size() >= 80) {
            break;
        }
    }
    return output;
}

/** Replaces control characters so that the recorded request stays on one line. */
std::string single_line(std::string text) {
    for (char& character : text) {
        const auto value = static_cast<unsigned char>(character);
        if (value < 32 || value == 127) {
            character = '_';
        }
    }
    return text;
}

bool is_text(const std::string& body) {
    for (const unsigned char character : body) {
        if (character < 9 || (character > 13 && character < 32)) {
            return false;
        }
    }
    return true;
}

void write_body(std::ofstream& output, const std::string& body) {
    if (is_text(body)) {
        output << body << "\n";
        return;
    }
    char cell[4];
    for (std::size_t index = 0; index < body.size(); ++index) {
        std::snprintf(cell, sizeof(cell), "%02x", static_cast<unsigned char>(body[index]));
        output << cell << ((index + 1) % 32 == 0 ? "\n" : " ");
    }
    output << "\n";
}

std::string lower(std::string text) {
    for (char& c : text) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return text;
}

bool contains_any(const std::string& text, std::initializer_list<std::string_view> parts) {
    for (const std::string_view part : parts) {
        if (text.find(part) != std::string::npos) {
            return true;
        }
    }
    return false;
}

/** @return True for a request or reply header whose value must not be in a capture file. */
bool secret_header(const std::string& name) {
    const std::string key = lower(name);
    return key == "x-soulwarden-admin" || key == "x-soulwarden-session" || key == "authorization"
           || key == "proxy-authorization" || key == "cookie" || key == "cookie2" || key == "set-cookie"
           || key == "set-cookie2" || key == "x-nw-auth"
           || contains_any(key, {"token", "secret", "password", "credential", "auth", "session", "jwt",
                                 "ticket", "cookie", "api-key", "apikey", "signature"});
}

std::string recorded_header(const std::string& name, const std::string& value) {
    if (secret_header(name)) {
        return "(not recorded)";
    }
    const std::string key = lower(name);
    const std::string text = lower(value);
    if (text.rfind("bearer ", 0) == 0 || text.rfind("basic ", 0) == 0
        || (value.rfind("eyJ", 0) == 0 && std::count(value.begin(), value.end(), '.') == 2)) {
        return "(not recorded)";
    }
    if (key == "location" || key == "content-location" || key == "referer" || key == "referrer"
        || text.find("://") != std::string::npos) {
        const std::size_t query = text.find_first_of("?#");
        if (query != std::string::npos) {
            return value.substr(0, query) + "?(not recorded)";
        }
    }
    return value;
}

bool authentication(const service::HttpRequest& request, const std::string& routeName) {
    const std::string path = lower(request.path.empty() ? request.target.substr(0, request.target.find('?')) : request.path);
    const std::string route = lower(routeName);
    const std::string host = lower(request.host);
    return contains_any(path, {"auth", "login", "log-in", "logout", "signin", "sign-in", "signup", "sign-up",
                               "credential", "token", "password", "passwd", "register", "federat"})
           || contains_any(route, {"auth", "login", "logout", "credential", "token", "password"})
           || route == "aws.sts" || route == "admin.guests_post"
           || host.rfind("sts.", 0) == 0 || host.find("tokenservice") != std::string::npos;
}

bool credential_body(const std::string& body) {
    if (body.empty() || !is_text(body)) {
        return false;
    }
    const auto document = nlohmann::json::parse(body, nullptr, false);
    if (!document.is_discarded()) {
        std::vector<const nlohmann::json*> pending{&document};
        while (!pending.empty()) {
            const nlohmann::json* item = pending.back();
            pending.pop_back();
            if (item->is_object()) {
                for (auto it = item->begin(); it != item->end(); ++it) {
                    std::string key;
                    for (const char c : it.key()) {
                        if (c != '-' && c != '_') {
                            key += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                        }
                    }
                    const auto& value = it.value();
                    const bool present = !value.is_null()
                                         && !(value.is_string() && value.get_ref<const std::string&>().empty())
                                         && (value.is_string() || value.is_object() || value.is_array() || value.is_number());
                    const bool credential = contains_any(key, {"password", "passwd", "secret", "credential", "authorization"})
                                            || key == "token" || key == "tokens" || key == "jwt"
                                            || key == "ticket" || key == "cookie" || key == "cookies"
                                            || key == "apikey" || key == "privatekey" || key == "accesskeyid"
                                            || (key.size() > 5 && key.compare(key.size() - 5, 5, "token") == 0)
                                            || (key.size() > 6 && key.compare(key.size() - 6, 6, "ticket") == 0);
                    if (credential && present) {
                        return true;
                    }
                    pending.push_back(&value);
                }
            } else if (item->is_array()) {
                for (const auto& value : *item) {
                    pending.push_back(&value);
                }
            }
        }
        return false;
    }
    const std::string text = lower(body);
    return contains_any(text, {"password=", "passwd=", "token=", "secret=", "ticket=",
                               "<sessiontoken>", "<secretaccesskey>", "<password>", "<token>", "\"password\"",
                               "\"token\"", "\"accesstoken\"", "\"refreshtoken\""});
}

void write_recorded_body(std::ofstream& output, const std::string& body, bool secret) {
    if (!body.empty() && (secret || credential_body(body))) {
        output << "(not recorded)\n";
        return;
    }
    write_body(output, body);
}

} // namespace

std::string recorded_target(const service::HttpRequest& request) {
    const std::size_t query = request.target.find_first_of("?#");
    if (query == std::string::npos) {
        return request.target;
    }
    return request.target.substr(0, query) + "?(not recorded)";
}

void enable(const std::string& directory) {
    std::filesystem::create_directories(directory);
    g_directory = directory;
}

void record(const service::HttpRequest& request, const service::HttpResponse& response, const std::string& routeName) {
    if (g_directory.empty()) {
        return;
    }
    char prefix[16];
    std::snprintf(prefix, sizeof(prefix), "%05u", g_sequence.fetch_add(1));
    const std::string name = std::string(prefix) + "-" + sanitize(request.method) + "-" + sanitize(request.host) + "-"
                             + sanitize(request.path.substr(0, request.path.find_first_of("?#"))) + ".txt";
    std::ofstream output(std::filesystem::path(g_directory) / name, std::ios::binary);
    output << "ROUTE " << routeName << "\n"
           << single_line(request.method) << " " << single_line(recorded_target(request)) << "\nHOST " << request.host << "\n";
    for (const auto& [key, value] : request.headers) {
        // The token of the admin interface is a secret of one start: no file has it.
        output << key << ": " << recorded_header(key, value) << "\n";
    }
    const bool secret = authentication(request, routeName);
    output << "\nREQUEST BODY " << request.body.size() << " bytes\n";
    write_recorded_body(output, request.body, secret);
    output << "\nREPLY " << response.status << " " << response.contentType << " " << response.body.size() << " bytes\n";
    for (const auto& [key, value] : response.headers) {
        output << key << ": " << recorded_header(key, value) << "\n";
    }
    write_recorded_body(output, response.body, secret);
}

} // namespace soulwarden::backend::capture

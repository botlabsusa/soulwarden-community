#pragma once

#include <string>

#include "service/http_server.h"

namespace soulwarden::backend::capture {

/** Enables protocol capture into a directory. Capture is off until this call. */
void enable(const std::string& directory);

/**
 * @return The target of a request for a log line and for a capture file. Every query (and
 *         fragment) is replaced by "(not recorded)": a sender can put a token in the query.
 */
[[nodiscard]] std::string recorded_target(const service::HttpRequest& request);

/** Writes one request and reply pair when capture is enabled. */
void record(const service::HttpRequest& request, const service::HttpResponse& response, const std::string& routeName);

} // namespace soulwarden::backend::capture

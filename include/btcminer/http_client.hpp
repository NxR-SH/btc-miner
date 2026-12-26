#pragma once

// Tiny HTTP client used by the telemetry reporter (`--report-to`): posts a
// JSON body to an http:// URL and returns the response body. Plain HTTP on
// purpose — the dashboard lives on the LAN; TLS would require the full
// OpenSSL stack on the client side too.

#include <string>

namespace btcminer {

// POSTs `json` to `url` ("http://host[:port]/path", path defaults to "/").
// Returns true when a 2xx response was received; `response_body` receives
// the (small) response payload. `error` (optional) explains failures.
bool http_post_json(const std::string& url, const std::string& json,
                    std::string* response_body, std::string* error = nullptr);

}  // namespace btcminer

// A single blocking HTTPS/HTTP GET, shared by the update check and the relay directory.
// Backends: WinHTTP (Windows), libcurl (other desktops when KQ9E_HAVE_CURL), libSceHttp (PS5).
#pragma once

#include <string>

namespace kq9e {

// GET `url` ("https://host[:port]/path", or http://). `accept` sets the Accept header when it is
// not empty. On success writes the body (capped at 1 MiB) and returns true; otherwise clears the
// body and fills `error`. Roughly 5 s of timeouts; call it from a worker thread.
bool http_get(const std::string& url, const std::string& accept, std::string& body, std::string& error);

// Sends a GET or POST. `body` may be empty; content_type/user_agent/accept may be empty (defaults:
// "FourSwordsRecomp/1.0" UA). Returns true when an HTTP response was received (any status; see
// `status`); false on transport error with `error` filled. Response body capped at 8 MiB.
bool http_request(const std::string& method, const std::string& url, const std::string& body,
                  const std::string& content_type, const std::string& user_agent, const std::string& accept,
                  int& status, std::string& out_body, std::string& error);

}  // namespace kq9e

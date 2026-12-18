// A single blocking HTTPS/HTTP GET, shared by the update check and the relay directory.
// Backends: WinHTTP (Windows), libcurl (other desktops when KQ9E_HAVE_CURL), libSceHttp (PS5).
#pragma once

#include <string>

namespace kq9e {

// GET `url` ("https://host[:port]/path", or http://). `accept` sets the Accept header when it is
// not empty. On success writes the body (capped at 1 MiB) and returns true; otherwise clears the
// body and fills `error`. Roughly 5 s of timeouts; call it from a worker thread.
bool http_get(const std::string& url, const std::string& accept, std::string& body, std::string& error);

}  // namespace kq9e

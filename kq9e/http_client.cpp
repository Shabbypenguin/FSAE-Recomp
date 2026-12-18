#include "http_client.hpp"

#include <cstdint>
#include <cstdio>
#include <string>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winhttp.h>
#endif

#if !defined(_WIN32) && defined(KQ9E_HAVE_CURL)
#include <curl/curl.h>
#endif

#ifdef __PROSPERO__
#include <cstddef>
#include <mutex>

extern "C" {
int sceNetInit(void);
int sceNetPoolCreate(const char* name, int size, int flags);
int sceSslInit(size_t pool_size);
int sceHttpInit(int net_pool_id, int ssl_context, size_t pool_size);
int sceHttpCreateTemplate(int http_context, const char* user_agent, int http_version, int automatic_proxy);
int sceHttpCreateConnectionWithURL(int template_id, const char* url, int keep_alive);
int sceHttpCreateRequestWithURL(int connection, int method, const char* url, uint64_t content_length);
int sceHttpSetConnectTimeOut(int id, uint32_t microseconds);
int sceHttpSetRecvTimeOut(int id, uint32_t microseconds);
int sceHttpSetSendTimeOut(int id, uint32_t microseconds);
int sceHttpSetResolveTimeOut(int id, uint32_t microseconds);
int sceHttpAddRequestHeader(int id, const char* name, const char* value, uint32_t mode);
int sceHttpSendRequest(int request, const void* data, size_t size);
int sceHttpGetStatusCode(int request, int* status);
int sceHttpReadData(int request, void* data, size_t size);
int sceHttpDeleteRequest(int request);
int sceHttpDeleteConnection(int connection);
int sceHttpDeleteTemplate(int template_id);
}
#endif

namespace kq9e {
namespace {

constexpr size_t kMaxBody = 1024 * 1024;  // 1 MiB

#ifdef __PROSPERO__
std::string hex_rc(int rc) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "0x%08X", static_cast<unsigned>(rc));
    return buf;
}
#endif

#ifdef _WIN32
struct WinHttpHandle {
    HINTERNET h = nullptr;
    WinHttpHandle() = default;
    explicit WinHttpHandle(HINTERNET v) : h(v) {}
    ~WinHttpHandle() { if (h) WinHttpCloseHandle(h); }
    WinHttpHandle(const WinHttpHandle&) = delete;
    WinHttpHandle& operator=(const WinHttpHandle&) = delete;
    explicit operator bool() const { return h != nullptr; }
};

std::wstring widen(const std::string& s) {
    if (s.empty()) return std::wstring();
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    if (n <= 0) return std::wstring();
    std::wstring out(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), out.data(), n);
    return out;
}

// "https://host[:port]/path" -> parts. Returns false when the URL is not one we can fetch.
bool split_url(const std::string& url, bool& secure, std::string& host, uint16_t& port, std::string& path) {
    size_t i = 0;
    if (url.compare(0, 8, "https://") == 0) {
        secure = true;
        port = 443;
        i = 8;
    } else if (url.compare(0, 7, "http://") == 0) {
        secure = false;
        port = 80;
        i = 7;
    } else {
        return false;
    }
    const size_t slash = url.find('/', i);
    std::string authority = url.substr(i, slash == std::string::npos ? std::string::npos : slash - i);
    path = slash == std::string::npos ? "/" : url.substr(slash);
    if (authority.empty()) return false;
    const size_t colon = authority.rfind(':');
    if (colon != std::string::npos && authority.find(']') == std::string::npos) {
        const std::string port_text = authority.substr(colon + 1);
        if (port_text.empty()) return false;
        unsigned value = 0;
        for (char c : port_text) {
            if (c < '0' || c > '9') return false;
            value = value * 10 + unsigned(c - '0');
            if (value > 65535) return false;
        }
        if (value == 0) return false;
        port = uint16_t(value);
        authority.resize(colon);
    }
    if (authority.empty()) return false;
    host = authority;
    return true;
}
#endif  // _WIN32

#if !defined(_WIN32) && defined(KQ9E_HAVE_CURL)
size_t curl_write_cb(char* ptr, size_t size, size_t nmemb, void* userdata) {
    const size_t total = size * nmemb;
    auto* out = static_cast<std::string*>(userdata);
    if (!out) return 0;
    if (out->size() + total > kMaxBody) return 0;
    out->append(ptr, total);
    return total;
}
#endif

#ifdef __PROSPERO__
// Net / SSL / HTTP are initialised once and kept for the life of the process: the contexts are
// shared by every request, and tearing them down while another thread is mid-request is unsafe.
struct Ps5HttpContext {
    int net_pool = -1;
    int ssl = -1;
    int http = -1;
    std::string error;
};

Ps5HttpContext& ps5_http_context() {
    static Ps5HttpContext ctx;
    static std::once_flag once;
    std::call_once(once, [] {
        sceNetInit();  // already up in most titles; a repeat call is harmless
        ctx.net_pool = sceNetPoolCreate("fsr-http", 128 * 1024, 0);
        if (ctx.net_pool < 0) {
            ctx.error = "sceNetPoolCreate failed " + hex_rc(ctx.net_pool);
            return;
        }
        ctx.ssl = sceSslInit(512 * 1024);
        if (ctx.ssl < 0) {
            ctx.error = "sceSslInit failed " + hex_rc(ctx.ssl);
            return;
        }
        ctx.http = sceHttpInit(ctx.net_pool, ctx.ssl, 256 * 1024);
        if (ctx.http < 0) {
            ctx.error = "sceHttpInit failed " + hex_rc(ctx.http);
            return;
        }
    });
    return ctx;
}
#endif

}  // namespace

#ifdef _WIN32
bool http_get(const std::string& url, const std::string& accept, std::string& body, std::string& error) {
    body.clear();
    error.clear();

    bool secure = true;
    std::string host, path;
    uint16_t port = 443;
    if (!split_url(url, secure, host, port, path)) {
        error = "unsupported URL";
        return false;
    }

    WinHttpHandle session(WinHttpOpen(L"FourSwordsRecomp/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                      WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session) {
        error = "WinHttpOpen failed";
        return false;
    }
    // Timeouts (ms): resolve, connect, send, receive.
    WinHttpSetTimeouts(session.h, 4000, 4000, 4000, 4000);

    const std::wstring whost = widen(host);
    WinHttpHandle connect(WinHttpConnect(session.h, whost.c_str(), INTERNET_PORT(port), 0));
    if (!connect) {
        error = "WinHttpConnect failed";
        return false;
    }

    const std::wstring wpath = widen(path);
    WinHttpHandle request(WinHttpOpenRequest(connect.h, L"GET", wpath.c_str(), nullptr, WINHTTP_NO_REFERER,
                                             WINHTTP_DEFAULT_ACCEPT_TYPES,
                                             secure ? WINHTTP_FLAG_SECURE : 0));
    if (!request) {
        error = "WinHttpOpenRequest failed";
        return false;
    }

    std::wstring headers = L"User-Agent: FourSwordsRecomp\r\n";
    if (!accept.empty()) headers += L"Accept: " + widen(accept) + L"\r\n";
    if (!WinHttpSendRequest(request.h, headers.c_str(), DWORD(-1L), WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) {
        error = "WinHttpSendRequest failed";
        return false;
    }
    if (!WinHttpReceiveResponse(request.h, nullptr)) {
        error = "WinHttpReceiveResponse failed";
        return false;
    }

    DWORD status = 0;
    DWORD status_size = sizeof(status);
    if (!WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size, WINHTTP_NO_HEADER_INDEX)) {
        error = "WinHttpQueryHeaders failed";
        return false;
    }
    if (status != 200) {
        error = "HTTP status " + std::to_string(static_cast<unsigned long>(status));
        return false;
    }

    for (;;) {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request.h, &available)) {
            error = "WinHttpQueryDataAvailable failed";
            body.clear();
            return false;
        }
        if (available == 0) break;
        std::string chunk;
        chunk.resize(available);
        DWORD read = 0;
        if (!WinHttpReadData(request.h, &chunk[0], available, &read)) {
            error = "WinHttpReadData failed";
            body.clear();
            return false;
        }
        chunk.resize(read);
        body += chunk;
        if (body.size() > kMaxBody) {
            error = "response too large";
            body.clear();
            return false;
        }
    }
    return true;
}
#elif defined(__PROSPERO__)
bool http_get(const std::string& url, const std::string& accept, std::string& body, std::string& error) {
    body.clear();
    error.clear();

    Ps5HttpContext& ctx = ps5_http_context();
    if (ctx.http < 0) {
        error = ctx.error.empty() ? "libSceHttp unavailable" : ctx.error;
        return false;
    }

    constexpr uint32_t kTimeoutUs = 5 * 1000 * 1000;
    int tmpl = -1, conn = -1, req = -1;

    // Every exit path below goes through this, so the three ids are always released.
    const auto attempt = [&]() -> bool {
        tmpl = sceHttpCreateTemplate(ctx.http, "FourSwordsRecomp/1.0", 2 /* HTTP/1.1 */, 1 /* auto proxy */);
        if (tmpl < 0) {
            error = "sceHttpCreateTemplate failed " + hex_rc(tmpl);
            return false;
        }
        sceHttpSetResolveTimeOut(tmpl, kTimeoutUs);
        sceHttpSetConnectTimeOut(tmpl, kTimeoutUs);
        sceHttpSetSendTimeOut(tmpl, kTimeoutUs);
        sceHttpSetRecvTimeOut(tmpl, kTimeoutUs);

        conn = sceHttpCreateConnectionWithURL(tmpl, url.c_str(), 1 /* keep alive */);
        if (conn < 0) {
            error = "sceHttpCreateConnectionWithURL failed " + hex_rc(conn);
            return false;
        }
        req = sceHttpCreateRequestWithURL(conn, 0 /* GET */, url.c_str(), 0);
        if (req < 0) {
            error = "sceHttpCreateRequestWithURL failed " + hex_rc(req);
            return false;
        }
        if (!accept.empty()) sceHttpAddRequestHeader(req, "Accept", accept.c_str(), 0);

        const int sent = sceHttpSendRequest(req, nullptr, 0);
        if (sent < 0) {
            error = "sceHttpSendRequest failed " + hex_rc(sent);
            return false;
        }
        int status = 0;
        const int st = sceHttpGetStatusCode(req, &status);
        if (st < 0) {
            error = "sceHttpGetStatusCode failed " + hex_rc(st);
            return false;
        }
        if (status != 200) {
            error = "HTTP status " + std::to_string(status);
            return false;
        }
        char chunk[4096];
        for (;;) {
            const int read = sceHttpReadData(req, chunk, sizeof chunk);
            if (read < 0) {
                error = "sceHttpReadData failed " + hex_rc(read);
                return false;
            }
            if (read == 0) break;
            if (body.size() + size_t(read) > kMaxBody) {
                error = "response too large";
                return false;
            }
            body.append(chunk, size_t(read));
        }
        return true;
    };

    const bool ok = attempt();
    if (req >= 0) sceHttpDeleteRequest(req);
    if (conn >= 0) sceHttpDeleteConnection(conn);
    if (tmpl >= 0) sceHttpDeleteTemplate(tmpl);
    if (!ok) body.clear();
    return ok;
}
#elif defined(KQ9E_HAVE_CURL)
bool http_get(const std::string& url, const std::string& accept, std::string& body, std::string& error) {
    body.clear();
    error.clear();
    CURL* curl = curl_easy_init();
    if (!curl) {
        error = "curl_easy_init failed";
        return false;
    }
    struct curl_slist* headers = nullptr;
    headers = curl_slist_append(headers, "User-Agent: FourSwordsRecomp");
    if (!accept.empty()) headers = curl_slist_append(headers, ("Accept: " + accept).c_str());

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, 4000L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, 4000L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curl_write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);

    const CURLcode res = curl_easy_perform(curl);
    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);

    if (res != CURLE_OK) {
        error = std::string("curl: ") + curl_easy_strerror(res);
        body.clear();
        return false;
    }
    if (status != 200) {
        error = "HTTP status " + std::to_string(status);
        body.clear();
        return false;
    }
    return true;
}
#else
bool http_get(const std::string& url, const std::string& accept, std::string& body, std::string& error) {
    (void)url;
    (void)accept;
    body.clear();
    error = "no HTTP backend";
    return false;
}
#endif

}  // namespace kq9e

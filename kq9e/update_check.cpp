#include "update_check.hpp"

#include <cctype>
#include <cstdlib>
#include <sstream>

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

namespace kq9e {
namespace {

std::string trim_ascii(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    size_t b = s.size();
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

bool parse_int_strict(const std::string& s, int& out) {
    if (s.empty()) return false;
    int value = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
        const int digit = c - '0';
        if (value > (2147483647 - digit) / 10) return false;
        value = value * 10 + digit;
    }
    out = value;
    return true;
}

#ifdef _WIN32
struct WinHttpHandle {
    HINTERNET h = nullptr;
    WinHttpHandle() = default;
    explicit WinHttpHandle(HINTERNET v) : h(v) {}
    ~WinHttpHandle() { if (h) WinHttpCloseHandle(h); }
    WinHttpHandle(const WinHttpHandle&) = delete;
    WinHttpHandle& operator=(const WinHttpHandle&) = delete;
    WinHttpHandle(WinHttpHandle&& o) noexcept : h(o.h) { o.h = nullptr; }
    WinHttpHandle& operator=(WinHttpHandle&& o) noexcept {
        if (this != &o) { if (h) WinHttpCloseHandle(h); h = o.h; o.h = nullptr; }
        return *this;
    }
    explicit operator bool() const { return h != nullptr; }
};

bool http_get_github_latest(std::string& body, std::string& error) {
    body.clear();
    error.clear();

    WinHttpHandle session(WinHttpOpen(L"FourSwordsRecomp/1.0",
                                      WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                      WINHTTP_NO_PROXY_NAME,
                                      WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session) {
        error = "WinHttpOpen failed";
        return false;
    }

    // Timeouts (ms): resolve, connect, send, receive.
    WinHttpSetTimeouts(session.h, 4000, 4000, 4000, 4000);

    WinHttpHandle connect(WinHttpConnect(session.h, L"api.github.com", INTERNET_DEFAULT_HTTPS_PORT, 0));
    if (!connect) {
        error = "WinHttpConnect failed";
        return false;
    }

    WinHttpHandle request(WinHttpOpenRequest(connect.h, L"GET",
                                             L"/repos/Shabbypenguin/FSAE-Recomp/releases/latest",
                                             nullptr, WINHTTP_NO_REFERER,
                                             WINHTTP_DEFAULT_ACCEPT_TYPES,
                                             WINHTTP_FLAG_SECURE));
    if (!request) {
        error = "WinHttpOpenRequest failed";
        return false;
    }

    const wchar_t* headers =
        L"User-Agent: FourSwordsRecomp\r\n"
        L"Accept: application/vnd.github+json\r\n";
    if (!WinHttpSendRequest(request.h, headers, static_cast<DWORD>(-1L),
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) {
        error = "WinHttpSendRequest failed";
        return false;
    }

    if (!WinHttpReceiveResponse(request.h, nullptr)) {
        error = "WinHttpReceiveResponse failed";
        return false;
    }

    DWORD status = 0;
    DWORD status_size = sizeof(status);
    if (!WinHttpQueryHeaders(request.h,
                             WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX,
                             &status, &status_size, WINHTTP_NO_HEADER_INDEX)) {
        error = "WinHttpQueryHeaders failed";
        return false;
    }
    if (status != 200) {
        error = "HTTP status " + std::to_string(static_cast<unsigned long>(status));
        // Still read body for completeness? not necessary.
        return false;
    }

    for (;;) {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request.h, &available)) {
            error = "WinHttpQueryDataAvailable failed";
            return false;
        }
        if (available == 0) break;
        std::string chunk;
        chunk.resize(available);
        DWORD read = 0;
        if (!WinHttpReadData(request.h, &chunk[0], available, &read)) {
            error = "WinHttpReadData failed";
            return false;
        }
        chunk.resize(read);
        body += chunk;
        // Guard against absurdly large responses.
        if (body.size() > 1024 * 1024) {
            error = "response too large";
            return false;
        }
    }
    return true;
}
#elif defined(KQ9E_HAVE_CURL)
size_t curl_write_cb(char* ptr, size_t size, size_t nmemb, void* userdata) {
    const size_t total = size * nmemb;
    auto* out = static_cast<std::string*>(userdata);
    if (!out) return 0;
    if (out->size() + total > 1024 * 1024) return 0;
    out->append(ptr, total);
    return total;
}

bool http_get_github_latest(std::string& body, std::string& error) {
    body.clear();
    error.clear();
    CURL* curl = curl_easy_init();
    if (!curl) {
        error = "curl_easy_init failed";
        return false;
    }
    struct curl_slist* headers = nullptr;
    headers = curl_slist_append(headers, "User-Agent: FourSwordsRecomp");
    headers = curl_slist_append(headers, "Accept: application/vnd.github+json");

    curl_easy_setopt(curl, CURLOPT_URL,
                     "https://api.github.com/repos/Shabbypenguin/FSAE-Recomp/releases/latest");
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
bool http_get_github_latest(std::string& body, std::string& error) {
    body.clear();
    error = "update check not available (no HTTP backend)";
    return false;
}
#endif

} // namespace

bool parse_semver(const std::string& s, std::vector<int>& parts) {
    parts.clear();
    std::string t = trim_ascii(s);
    if (t.empty()) return false;
    size_t i = 0;
    if (t[i] == 'v' || t[i] == 'V') ++i;
    if (i >= t.size() || t[i] < '0' || t[i] > '9') {
        parts.clear();
        return false;
    }

    while (i < t.size()) {
        if (t[i] < '0' || t[i] > '9') break;
        size_t j = i;
        while (j < t.size() && t[j] >= '0' && t[j] <= '9') ++j;
        int value = 0;
        if (!parse_int_strict(t.substr(i, j - i), value)) {
            parts.clear();
            return false;
        }
        parts.push_back(value);
        i = j;
        if (i >= t.size()) break;
        if (t[i] == '.') {
            ++i;
            // Trailing dot with no digits is not accepted.
            if (i >= t.size() || t[i] < '0' || t[i] > '9') {
                parts.clear();
                return false;
            }
            continue;
        }
        // Suffix ('-', '+', or anything else) stops parsing.
        break;
    }

    return !parts.empty();
}

int compare_semver(const std::string& a, const std::string& b) {
    std::vector<int> pa;
    std::vector<int> pb;
    const bool oka = parse_semver(a, pa);
    const bool okb = parse_semver(b, pb);
    if (!oka) pa.clear();
    if (!okb) pb.clear();
    const size_t n = pa.size() > pb.size() ? pa.size() : pb.size();
    for (size_t i = 0; i < n; ++i) {
        const int va = i < pa.size() ? pa[i] : 0;
        const int vb = i < pb.size() ? pb[i] : 0;
        if (va < vb) return -1;
        if (va > vb) return 1;
    }
    return 0;
}

bool semver_is_newer(const std::string& candidate, const std::string& current) {
    return compare_semver(candidate, current) > 0;
}

static bool find_json_key(const std::string& json, const std::string& key, size_t& pos_after_colon) {
    const std::string needle = "\"" + key + "\"";
    size_t pos = 0;
    while (pos < json.size()) {
        const size_t found = json.find(needle, pos);
        if (found == std::string::npos) return false;
        // Ensure this looks like a key (followed by whitespace then ':').
        size_t i = found + needle.size();
        while (i < json.size() && (json[i] == ' ' || json[i] == '\t' || json[i] == '\r' || json[i] == '\n')) ++i;
        if (i < json.size() && json[i] == ':') {
            ++i;
            while (i < json.size() && (json[i] == ' ' || json[i] == '\t' || json[i] == '\r' || json[i] == '\n')) ++i;
            pos_after_colon = i;
            return true;
        }
        pos = found + needle.size();
    }
    return false;
}

bool json_extract_string(const std::string& json, const std::string& key, std::string& out) {
    out.clear();
    size_t i = 0;
    if (!find_json_key(json, key, i)) return false;
    if (i >= json.size() || json[i] != '"') return false;
    ++i;
    std::string result;
    while (i < json.size()) {
        const char c = json[i++];
        if (c == '"') {
            out = result;
            return true;
        }
        if (c == '\\') {
            if (i >= json.size()) return false;
            const char e = json[i++];
            switch (e) {
                case '"': result.push_back('"'); break;
                case '\\': result.push_back('\\'); break;
                case '/': result.push_back('/'); break;
                case 'b': result.push_back('\b'); break;
                case 'f': result.push_back('\f'); break;
                case 'n': result.push_back('\n'); break;
                case 'r': result.push_back('\r'); break;
                case 't': result.push_back('\t'); break;
                case 'u': {
                    // Minimal handling: keep the escape as-is for URL/tag safety by skipping 4 hex digits.
                    // GitHub tag_name/html_url won't contain \u escapes in practice.
                    if (i + 4 > json.size()) return false;
                    // Decode basic ASCII \u00XX.
                    auto hex = [](char ch) -> int {
                        if (ch >= '0' && ch <= '9') return ch - '0';
                        if (ch >= 'a' && ch <= 'f') return 10 + (ch - 'a');
                        if (ch >= 'A' && ch <= 'F') return 10 + (ch - 'A');
                        return -1;
                    };
                    int h0 = hex(json[i + 0]);
                    int h1 = hex(json[i + 1]);
                    int h2 = hex(json[i + 2]);
                    int h3 = hex(json[i + 3]);
                    if (h0 < 0 || h1 < 0 || h2 < 0 || h3 < 0) return false;
                    const int code = (h0 << 12) | (h1 << 8) | (h2 << 4) | h3;
                    if (code >= 0x20 && code <= 0x7E) {
                        result.push_back(static_cast<char>(code));
                    }
                    // For non-ASCII, drop the escape (not expected for our fields).
                    i += 4;
                    break;
                }
                default:
                    // Unknown escape: preserve the char.
                    result.push_back(e);
                    break;
            }
            continue;
        }
        // Control chars are not expected; keep them as-is.
        result.push_back(c);
    }
    return false;
}

bool json_extract_bool(const std::string& json, const std::string& key, bool& out) {
    size_t i = 0;
    if (!find_json_key(json, key, i)) return false;
    if (json.compare(i, 4, "true") == 0) {
        out = true;
        return true;
    }
    if (json.compare(i, 5, "false") == 0) {
        out = false;
        return true;
    }
    return false;
}

bool parse_github_latest_release_json(const std::string& body, ReleaseInfo& out) {
    out = ReleaseInfo{};
    out.found_tag = json_extract_string(body, "tag_name", out.tag_name);
    out.found_url = json_extract_string(body, "html_url", out.html_url);
    // prerelease/draft default false when missing.
    bool v = false;
    if (json_extract_bool(body, "prerelease", v)) out.prerelease = v;
    if (json_extract_bool(body, "draft", v)) out.draft = v;
    return out.found_tag;
}

bool release_is_update(const ReleaseInfo& info, const std::string& current_version) {
    if (!info.found_tag) return false;
    if (info.draft) return false;
    if (info.prerelease) return false;
    if (info.tag_name.empty()) return false;
    return semver_is_newer(info.tag_name, current_version);
}

UpdateChecker::~UpdateChecker() {
    if (worker_.joinable()) {
        worker_.join();
    }
}

void UpdateChecker::set_result(UpdateResult r) {
    std::lock_guard<std::mutex> lock(mu_);
    result_ = std::move(r);
}

void UpdateChecker::start(const std::string& current_version) {
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (started_) return;
        started_ = true;
        result_.state = UpdateState::Checking;
        result_.latest_tag.clear();
        result_.html_url.clear();
        result_.error.clear();
    }

    // Launch worker. The thread captures only what's needed.
    try {
        worker_ = std::thread([this, current_version]() { this->run(current_version); });
    } catch (...) {
        UpdateResult r;
        r.state = UpdateState::Failed;
        r.error = "failed to start update-check thread";
        set_result(std::move(r));
    }
}

UpdateResult UpdateChecker::poll() const {
    std::lock_guard<std::mutex> lock(mu_);
    return result_;
}

bool UpdateChecker::started() const {
    std::lock_guard<std::mutex> lock(mu_);
    return started_;
}

void UpdateChecker::run(std::string current_version) {
    std::string body;
    std::string error;
    if (!http_get_github_latest(body, error)) {
        UpdateResult r;
        r.state = UpdateState::Failed;
        r.error = error.empty() ? "HTTP request failed" : error;
        set_result(std::move(r));
        return;
    }

    ReleaseInfo info;
    if (!parse_github_latest_release_json(body, info)) {
        UpdateResult r;
        r.state = UpdateState::Failed;
        r.error = "failed to parse release JSON";
        set_result(std::move(r));
        return;
    }

    UpdateResult r;
    r.latest_tag = info.tag_name;
    r.html_url = info.html_url;

    if (info.draft) {
        // Drafts are not public releases; treat as no update available.
        r.state = UpdateState::UpToDate;
        set_result(std::move(r));
        return;
    }
    if (info.prerelease) {
        // Policy: do not offer prereleases as automatic updates.
        r.state = UpdateState::UpToDate;
        set_result(std::move(r));
        return;
    }
    if (semver_is_newer(info.tag_name, current_version)) {
        r.state = UpdateState::Available;
    } else {
        r.state = UpdateState::UpToDate;
    }
    set_result(std::move(r));
}

} // namespace kq9e

#include "update_check.hpp"

#include <cctype>
#include <cstdlib>
#include <sstream>

#include "http_client.hpp"

namespace kq9e {
namespace {

constexpr const char* kLatestReleaseUrl =
    "https://api.github.com/repos/Shabbypenguin/FSAE-Recomp/releases/latest";

constexpr const char* kReleasesAtomUrl =
    "https://github.com/Shabbypenguin/FSAE-Recomp/releases.atom";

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

bool parse_github_releases_atom(const std::string& body, ReleaseInfo& out) {
    out = ReleaseInfo{};
    const size_t entry_start = body.find("<entry");
    if (entry_start == std::string::npos) return false;
    const size_t end_marker_pos = body.find("</entry>", entry_start);
    if (end_marker_pos == std::string::npos) return false;
    const size_t entry_end = end_marker_pos + std::string("</entry>").size();
    const std::string entry = body.substr(entry_start, entry_end - entry_start);

    std::string tag;
    // Prefer a <link ... href=".../releases/tag/<TAG>"> attribute.
    size_t pos = 0;
    while (true) {
        const size_t linkpos = entry.find("<link", pos);
        if (linkpos == std::string::npos) break;
        const size_t hrefpos = entry.find("href=", linkpos);
        if (hrefpos == std::string::npos) break;
        const size_t q = entry.find('"', hrefpos);
        if (q == std::string::npos) break;
        const size_t q2 = entry.find('"', q + 1);
        if (q2 == std::string::npos) break;
        const std::string href = entry.substr(q + 1, q2 - q - 1);
        pos = q2 + 1;

        const std::string marker = "/releases/tag/";
        const size_t m = href.find(marker);
        if (m != std::string::npos) {
            tag = href.substr(m + marker.size());
            const size_t cut = tag.find_first_of(" \t\r\n?#");
            if (cut != std::string::npos) tag.erase(cut);
            break;
        }
    }

    // Fallback: <id>tag:github.com,2008:Repository/<id>/<TAG></id>
    if (tag.empty()) {
        const size_t idpos = entry.find("<id>");
        if (idpos != std::string::npos) {
            const size_t idend = entry.find("</id>", idpos);
            if (idend != std::string::npos) {
                const std::string id = entry.substr(idpos + 4, idend - (idpos + 4));
                const size_t slash = id.rfind('/');
                if (slash != std::string::npos && slash + 1 < id.size()) {
                    tag = id.substr(slash + 1);
                    const size_t cut = tag.find_first_of(" \t\r\n");
                    if (cut != std::string::npos) tag.erase(cut);
                }
            }
        }
    }

    if (tag.empty()) return false;
    out.tag_name = tag;
    out.html_url = "https://github.com/Shabbypenguin/FSAE-Recomp/releases/tag/" + tag;
    out.found_tag = true;
    out.found_url = true;
    out.prerelease = false;
    out.draft = false;
    return true;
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
    ReleaseInfo info;
    bool parsed = false;
    std::string api_error;

    // Primary: GitHub releases/latest JSON API.
    if (http_get(kLatestReleaseUrl, "application/vnd.github+json", body, error)) {
        if (parse_github_latest_release_json(body, info)) {
            parsed = true;
        } else {
            api_error = "failed to parse release JSON";
        }
    } else {
        api_error = error.empty() ? "HTTP request failed" : error;
    }

    // Fallback: GitHub releases Atom feed (no unauthenticated API rate limit).
    if (!parsed) {
        std::string atom_body;
        std::string atom_error;
        if (http_get(kReleasesAtomUrl, "application/atom+xml", atom_body, atom_error)) {
            if (parse_github_releases_atom(atom_body, info)) {
                parsed = true;
            } else {
                atom_error = "failed to parse releases atom";
            }
        } else {
            if (atom_error.empty()) atom_error = "HTTP request failed";
        }

        if (!parsed) {
            UpdateResult r;
            r.state = UpdateState::Failed;
            r.error = "api: " + (api_error.empty() ? "unknown error" : api_error)
                    + "; atom: " + (atom_error.empty() ? "unknown error" : atom_error);
            set_result(std::move(r));
            return;
        }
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

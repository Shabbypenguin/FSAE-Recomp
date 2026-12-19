#pragma once

#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace kq9e {

enum class UpdateState : uint8_t {
    Idle = 0,
    Checking,
    UpToDate,
    Available,
    Failed,
};

struct UpdateResult {
    UpdateState state = UpdateState::Idle;
    std::string latest_tag;  // e.g. "v1.0.3" as reported by the release
    std::string html_url;    // release page URL
    std::string error;       // human-readable failure reason (optional, for logs)
};

struct ReleaseInfo {
    std::string tag_name;
    std::string html_url;
    bool prerelease = false;
    bool draft = false;
    bool found_tag = false;
    bool found_url = false;
};

// Parses a semantic version string. Accepts optional leading 'v'/'V'.
// Components are dot-separated integers; parsing stops at '-', '+', or any
// non-digit/non-dot character. Missing trailing components are treated as 0 by
// comparison, but only components actually present are stored. Returns false if
// no version number could be parsed (empty/garbage).
bool parse_semver(const std::string& s, std::vector<int>& parts);

// Compares two semantic versions. Returns -1 if a < b, 0 if equal, 1 if a > b.
// Unparseable inputs are treated as empty (0.0.0).
int compare_semver(const std::string& a, const std::string& b);

// True when candidate is strictly newer than current.
bool semver_is_newer(const std::string& candidate, const std::string& current);

// Minimal JSON extraction helpers (no external JSON library). These look for a
// top-level "key": "value" / "key": true|false pair and are sufficient for the
// GitHub releases/latest response.
bool json_extract_string(const std::string& json, const std::string& key, std::string& out);
bool json_extract_bool(const std::string& json, const std::string& key, bool& out);

// Parses the fields we care about from a GitHub releases/latest JSON body.
// Returns true when at least tag_name was found.
bool parse_github_latest_release_json(const std::string& body, ReleaseInfo& out);

// Parses the newest release from a GitHub releases Atom feed body (no unauthenticated
// API rate limit). Finds the first <entry> block and extracts the newest release tag
// from the entry's <link ... href=".../releases/tag/<TAG>"> (or the <id>
// tag:github.com,2008:Repository/<id>/<TAG> as a fallback), sets tag_name,
// html_url = "https://github.com/Shabbypenguin/FSAE-Recomp/releases/tag/" + tag,
// found_tag, found_url, prerelease=false, draft=false. Returns false if no tag found.
// Feed entries are ordered newest-first.
bool parse_github_releases_atom(const std::string& body, ReleaseInfo& out);

// Decides whether a release should be offered as an update over current_version.
// Policy: drafts are ignored; prereleases are ignored (not offered as updates);
// only a strictly newer semantic version is reported as Available.
bool release_is_update(const ReleaseInfo& info, const std::string& current_version);

// Background, non-blocking update checker. One check per app run (caller
// decides when). The worker thread performs the HTTP GET and writes the result
// under a mutex; poll() returns a copy and does no UI work.
class UpdateChecker {
public:
    UpdateChecker() = default;
    ~UpdateChecker();

    UpdateChecker(const UpdateChecker&) = delete;
    UpdateChecker& operator=(const UpdateChecker&) = delete;

    // Starts a background check if one has not already been started. No-op if a
    // check is already running or has completed. Safe to call from the UI thread.
    void start(const std::string& current_version);

    // Non-blocking. Returns a snapshot of the current result.
    UpdateResult poll() const;

    // True once start() has been accepted (even if the check has since finished).
    bool started() const;

private:
    void run(std::string current_version);
    void set_result(UpdateResult r);

    mutable std::mutex mu_;
    UpdateResult result_{};
    bool started_ = false;
    std::thread worker_;
};

} // namespace kq9e

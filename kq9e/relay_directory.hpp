// The public relay list: a small JSON file fetched from the project's repository on boot, cached
// beside settings.ini, and merged into the player's relay list as read-only "official" entries.
// Falls back to the cache, then to one built-in entry, so online play always has a relay to try.
#pragma once

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "app_settings.hpp"

namespace kq9e {

// Strict parser for relays.json (version 1). Returns false (with `error` set) when the file is not
// usable at all: oversized, not an object, wrong version/protocol, or no valid relay left after
// per-entry validation. Individual malformed entries are skipped, not fatal.
bool parse_relays_json(const std::string& body, uint16_t protocol, std::vector<Settings::Relay>& out,
                       std::string& error);

// Rebuilds s.relays as [official entries..., the player's own entries...], dropping user entries
// that duplicate an official host:port. The selected relay is kept by identity (host:port) when it
// still exists, otherwise index 0; relay_index always ends up in range. Returns true when the list
// (or the selection) changed. selected_key_out, when given, receives the resulting "host:port".
bool merge_official_relays(Settings& s, const std::vector<Settings::Relay>& official,
                           std::string* selected_key_out = nullptr);

// The entries used when there is no cache and no network yet.
std::vector<Settings::Relay> builtin_official_relays();

class RelayDirectory {
public:
    struct Snapshot {
        uint64_t generation = 0;
        bool have_official = false;
        std::string source;  // "builtin" | "cache" | "remote"
        std::string error;   // last fetch failure, if any
        std::vector<Settings::Relay> official;
    };

    RelayDirectory() = default;
    ~RelayDirectory();
    RelayDirectory(const RelayDirectory&) = delete;
    RelayDirectory& operator=(const RelayDirectory&) = delete;

    // UI thread, once at boot. Reads the cache (or falls back to the built-in list) synchronously:
    // no network, so it is safe before the first frame.
    void init(const std::filesystem::path& cache_path, uint16_t protocol);

    // Starts the one background fetch for this run. No-op if already started.
    void start_remote();

    // Non-blocking copy of the current state.
    Snapshot poll() const;

    // True once start_remote() has been accepted.
    bool started() const;

private:
    void run();

    mutable std::mutex mu_;
    Snapshot snapshot_;
    std::filesystem::path cache_path_;
    uint16_t protocol_ = 0;
    bool started_ = false;
    std::thread worker_;
};

}  // namespace kq9e

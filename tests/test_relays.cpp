// The public relay list: strict JSON parsing, the on-disk cache, the official/user merge, and the
// settings.ini round trip. No network: RelayDirectory::init() only reads the cache file.
#include "app_settings.hpp"
#include "netplay/protocol.hpp"
#include "relay_directory.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

static int failures = 0;
#define CHECK(cond)                                                       \
    do {                                                                  \
        if (!(cond)) {                                                    \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                   \
        }                                                                 \
    } while (0)

static bool write_text(const fs::path& p, const std::string& s) {
    std::ofstream out(p, std::ios::binary);
    out << s;
    return (bool)out;
}

static std::string read_text(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), {});
}

static const char* const kGoodBody =
    "{\n"
    "  \"version\": 1,\n"
    "  \"protocol\": 5,\n"
    "  \"relays\": [\n"
    "    { \"name\": \"Four Swords relay\", \"host\": \"shabbyflix.xyz\", \"port\": 27400 }\n"
    "  ]\n"
    "}\n";

static void test_parse_valid() {
    std::vector<kq9e::Settings::Relay> relays;
    std::string error;
    CHECK(kq9e::parse_relays_json(kGoodBody, 5, relays, error));
    CHECK(error.empty());
    CHECK(relays.size() == 1);
    if (relays.size() == 1) {
        CHECK(relays[0].name == "Four Swords relay");
        CHECK(relays[0].host == "shabbyflix.xyz");
        CHECK(relays[0].port == 27400);
        CHECK(relays[0].official);
    }

    // The relays.json published at the repository root must itself be valid for this build's
    // protocol version, or every player's fetch would fall back to the cache.
#ifdef KQ9E_SHIPPED_RELAYS_JSON
    {
        const std::string body = read_text(fs::path(KQ9E_SHIPPED_RELAYS_JSON));
        CHECK(!body.empty());
        std::vector<kq9e::Settings::Relay> shipped;
        std::string shipped_error;
        CHECK(kq9e::parse_relays_json(body, kq9e::net::kProtocol, shipped, shipped_error));
        if (!shipped_error.empty()) std::fprintf(stderr, "relays.json: %s\n", shipped_error.c_str());
        CHECK(!shipped.empty());
    }
#endif

    // Port is optional and defaults to 27400; name falls back to the host.
    relays.clear();
    CHECK(kq9e::parse_relays_json(
        "{\"version\":1,\"protocol\":5,\"relays\":[{\"host\":\"a.example\"}]}", 5, relays, error));
    CHECK(relays.size() == 1);
    if (relays.size() == 1) {
        CHECK(relays[0].port == 27400);
        CHECK(relays[0].name == "a.example");
    }

    // Names are trimmed and capped at 32 bytes.
    relays.clear();
    CHECK(kq9e::parse_relays_json(
        "{\"version\":1,\"protocol\":5,\"relays\":"
        "[{\"name\":\"   padded   \",\"host\":\"a.example\"},"
        " {\"name\":\"0123456789012345678901234567890123456789\",\"host\":\"b.example\"}]}",
        5, relays, error));
    CHECK(relays.size() == 2);
    if (relays.size() == 2) {
        CHECK(relays[0].name == "padded");
        CHECK(relays[1].name.size() == 32);
    }
}

static void test_parse_invalid() {
    std::vector<kq9e::Settings::Relay> relays;
    std::string error;

    // Protocol mismatch rejects the whole file.
    CHECK(!kq9e::parse_relays_json(kGoodBody, 4, relays, error));
    CHECK(!error.empty());
    CHECK(relays.empty());

    // Version mismatch, missing keys, wrong types.
    CHECK(!kq9e::parse_relays_json("{\"version\":2,\"protocol\":5,\"relays\":[{\"host\":\"a.example\"}]}", 5,
                                   relays, error));
    CHECK(!kq9e::parse_relays_json("{\"protocol\":5,\"relays\":[{\"host\":\"a.example\"}]}", 5, relays, error));
    CHECK(!kq9e::parse_relays_json("{\"version\":1,\"relays\":[{\"host\":\"a.example\"}]}", 5, relays, error));
    CHECK(!kq9e::parse_relays_json("{\"version\":\"1\",\"protocol\":5,\"relays\":[{\"host\":\"a.example\"}]}", 5,
                                   relays, error));
    CHECK(!kq9e::parse_relays_json("{\"version\":1,\"protocol\":5}", 5, relays, error));
    CHECK(!kq9e::parse_relays_json("{\"version\":1,\"protocol\":5,\"relays\":{}}", 5, relays, error));

    // Not JSON / not an object / truncated / trailing junk.
    CHECK(!kq9e::parse_relays_json("", 5, relays, error));
    CHECK(!kq9e::parse_relays_json("not json", 5, relays, error));
    CHECK(!kq9e::parse_relays_json("[1,2,3]", 5, relays, error));
    CHECK(!kq9e::parse_relays_json("{\"version\":1,\"protocol\":5,\"relays\":[{\"host\":\"a.example\"}]", 5,
                                   relays, error));
    CHECK(!kq9e::parse_relays_json("{\"version\":1,\"protocol\":5,\"relays\":[{\"host\":\"a.example\"}]} junk", 5,
                                   relays, error));

    // An empty array is not usable.
    CHECK(!kq9e::parse_relays_json("{\"version\":1,\"protocol\":5,\"relays\":[]}", 5, relays, error));

    // Every entry invalid -> the file is rejected (scheme, slash, space, bad port, empty host).
    CHECK(!kq9e::parse_relays_json(
        "{\"version\":1,\"protocol\":5,\"relays\":["
        "{\"host\":\"https://a.example\"},"
        "{\"host\":\"a.example/path\"},"
        "{\"host\":\"a example\"},"
        "{\"host\":\"\"},"
        "{\"host\":\"a.example\",\"port\":0},"
        "{\"host\":\"a.example\",\"port\":70000},"
        "{\"host\":\"a.example\",\"port\":\"27400\"},"
        "{\"host\":\"a.example\",\"port\":27400.5},"
        "{\"host\":42},"
        "\"a.example\"]}",
        5, relays, error));
    CHECK(relays.empty());

    // A host longer than 253 characters is skipped.
    {
        const std::string long_host = std::string(254, 'a');
        CHECK(!kq9e::parse_relays_json(
            "{\"version\":1,\"protocol\":5,\"relays\":[{\"host\":\"" + long_host + "\"}]}", 5, relays, error));
    }

    // Bad entries are skipped while good ones survive.
    relays.clear();
    CHECK(kq9e::parse_relays_json(
        "{\"version\":1,\"protocol\":5,\"relays\":["
        "{\"host\":\"bad host\"},"
        "{\"name\":\"Good\",\"host\":\"good.example\",\"port\":27401}]}",
        5, relays, error));
    CHECK(relays.size() == 1);
    if (relays.size() == 1) {
        CHECK(relays[0].host == "good.example");
        CHECK(relays[0].port == 27401);
    }

    // More than 16 entries: the file is rejected rather than silently truncated.
    {
        std::string body = "{\"version\":1,\"protocol\":5,\"relays\":[";
        for (int i = 0; i < 17; ++i) {
            if (i) body += ",";
            body += "{\"host\":\"h" + std::to_string(i) + ".example\"}";
        }
        body += "]}";
        relays.clear();
        CHECK(!kq9e::parse_relays_json(body, 5, relays, error));
        CHECK(relays.empty());
    }
    // Exactly 16 is fine.
    {
        std::string body = "{\"version\":1,\"protocol\":5,\"relays\":[";
        for (int i = 0; i < 16; ++i) {
            if (i) body += ",";
            body += "{\"host\":\"h" + std::to_string(i) + ".example\"}";
        }
        body += "]}";
        relays.clear();
        CHECK(kq9e::parse_relays_json(body, 5, relays, error));
        CHECK(relays.size() == 16);
    }

    // A body over 64 KiB is refused before parsing.
    {
        std::string body = "{\"version\":1,\"protocol\":5,\"relays\":[{\"host\":\"a.example\"}],\"pad\":\"";
        body += std::string(70 * 1024, 'x');
        body += "\"}";
        relays.clear();
        CHECK(!kq9e::parse_relays_json(body, 5, relays, error));
    }

    // Duplicate host:port (host compared case-insensitively) collapses to one entry.
    relays.clear();
    CHECK(kq9e::parse_relays_json(
        "{\"version\":1,\"protocol\":5,\"relays\":["
        "{\"name\":\"First\",\"host\":\"Dup.Example\",\"port\":27400},"
        "{\"name\":\"Second\",\"host\":\"dup.example\",\"port\":27400},"
        "{\"name\":\"Other port\",\"host\":\"dup.example\",\"port\":27401}]}",
        5, relays, error));
    CHECK(relays.size() == 2);
    if (relays.size() == 2) {
        CHECK(relays[0].name == "First");
        CHECK(relays[1].name == "Other port");
    }
}

static void test_cache(const fs::path& dir) {
    const fs::path cache = dir / "relays.json";

    // A good cache is used as-is.
    std::error_code ec;
    fs::remove(cache, ec);
    CHECK(write_text(cache, "{\"version\":1,\"protocol\":5,\"relays\":"
                            "[{\"name\":\"Cached\",\"host\":\"cached.example\",\"port\":27402}]}"));
    {
        kq9e::RelayDirectory directory;
        directory.init(cache, 5);
        const auto snap = directory.poll();
        CHECK(snap.source == "cache");
        CHECK(snap.have_official);
        CHECK(snap.generation == 1);
        CHECK(snap.official.size() == 1);
        if (snap.official.size() == 1) {
            CHECK(snap.official[0].host == "cached.example");
            CHECK(snap.official[0].port == 27402);
            CHECK(snap.official[0].official);
        }
    }

    // A corrupt cache falls back to the built-in list.
    CHECK(write_text(cache, "{\"version\":1,\"protocol\":5,\"relays\": [ truncated"));
    {
        kq9e::RelayDirectory directory;
        directory.init(cache, 5);
        const auto snap = directory.poll();
        CHECK(snap.source == "builtin");
        CHECK(snap.official.size() == 1);
        if (snap.official.size() == 1) CHECK(snap.official[0].host == "shabbyflix.xyz");
        CHECK(!snap.error.empty());
    }

    // A cache for another protocol is ignored entirely.
    CHECK(write_text(cache, "{\"version\":1,\"protocol\":4,\"relays\":[{\"host\":\"old.example\"}]}"));
    {
        kq9e::RelayDirectory directory;
        directory.init(cache, 5);
        const auto snap = directory.poll();
        CHECK(snap.source == "builtin");
        CHECK(snap.official.size() == 1);
        if (snap.official.size() == 1) CHECK(snap.official[0].host == "shabbyflix.xyz");
    }

    // No cache at all: built-in, and nothing to report.
    fs::remove(cache, ec);
    {
        kq9e::RelayDirectory directory;
        directory.init(cache, 5);
        const auto snap = directory.poll();
        CHECK(snap.source == "builtin");
        CHECK(snap.error.empty());
        CHECK(!directory.started());
    }

    const auto builtin = kq9e::builtin_official_relays();
    CHECK(builtin.size() == 1);
    if (builtin.size() == 1) {
        CHECK(builtin[0].host == "shabbyflix.xyz");
        CHECK(builtin[0].port == 27400);
        CHECK(builtin[0].official);
    }
}

static void test_merge() {
    // The new official list replaces the previous official entries; user entries are kept in order.
    {
        kq9e::Settings s;
        s.relays = {{"Old official", "old.example", 27400, true},
                    {"Mine", "mine.example", 27401, false},
                    {"Local", "127.0.0.1", 27400, false}};
        s.relay_index = 1;
        const std::vector<kq9e::Settings::Relay> official{{"New official", "new.example", 27400, true}};
        std::string selected;
        CHECK(kq9e::merge_official_relays(s, official, &selected));
        CHECK(s.relays.size() == 3);
        if (s.relays.size() == 3) {
            CHECK(s.relays[0].host == "new.example" && s.relays[0].official);
            CHECK(s.relays[1].host == "mine.example" && !s.relays[1].official);
            CHECK(s.relays[2].host == "127.0.0.1" && !s.relays[2].official);
        }
        // The selection followed "mine.example:27401" to its new index.
        CHECK(s.relay_index == 1);
        CHECK(selected == "mine.example:27401");
    }

    // A user entry that duplicates an official host:port is dropped (host case-insensitive).
    {
        kq9e::Settings s;
        s.relays = {{"My copy", "Shabbyflix.XYZ", 27400, false}, {"Mine", "mine.example", 27401, false}};
        s.relay_index = 0;
        std::string selected;
        CHECK(kq9e::merge_official_relays(s, kq9e::builtin_official_relays(), &selected));
        CHECK(s.relays.size() == 2);
        if (s.relays.size() == 2) {
            CHECK(s.relays[0].host == "shabbyflix.xyz" && s.relays[0].official);
            CHECK(s.relays[1].host == "mine.example");
        }
        // The dropped duplicate's address still exists (as the official entry), so it stays selected.
        CHECK(s.relay_index == 0);
        CHECK(selected == "shabbyflix.xyz:27400");
    }

    // The selected relay disappearing falls back to index 0.
    {
        kq9e::Settings s;
        s.relays = {{"Official", "old.example", 27400, true}};
        s.relay_index = 0;
        CHECK(kq9e::merge_official_relays(s, {{"Official", "new.example", 27400, true}}));
        CHECK(s.relays.size() == 1);
        CHECK(s.relay_index == 0);
        if (s.relays.size() == 1) CHECK(s.relays[0].host == "new.example");
    }

    // An out-of-range index is clamped into the merged list.
    {
        kq9e::Settings s;
        s.relays = {{"Mine", "mine.example", 27401, false}};
        s.relay_index = 9;
        CHECK(kq9e::merge_official_relays(s, kq9e::builtin_official_relays()));
        CHECK(s.relays.size() == 2);
        CHECK(s.relay_index >= 0 && s.relay_index < int(s.relays.size()));
    }

    // Merging the same list twice changes nothing the second time.
    {
        kq9e::Settings s;
        s.relays = {{"Mine", "mine.example", 27401, false}};
        s.relay_index = 0;
        CHECK(kq9e::merge_official_relays(s, kq9e::builtin_official_relays()));
        CHECK(!kq9e::merge_official_relays(s, kq9e::builtin_official_relays()));
    }

    // An empty official list never empties the player's relays.
    {
        kq9e::Settings s;
        s.relays = {{"Mine", "mine.example", 27401, false}};
        s.relay_index = 0;
        CHECK(!kq9e::merge_official_relays(s, {}));
        CHECK(s.relays.size() == 1);
        CHECK(s.relays[0].host == "mine.example");
    }
}

static void test_settings_round_trip(const fs::path& dir) {
    const fs::path path = dir / "settings.ini";

    // Defaults: one official entry.
    const kq9e::Settings defaults;
    CHECK(defaults.relays.size() == 1);
    if (defaults.relays.size() == 1) {
        CHECK(defaults.relays[0].host == "shabbyflix.xyz");
        CHECK(defaults.relays[0].official);
    }

    {
        kq9e::Settings s;
        s.relays = {{"Official A", "a.example", 27400, true},
                    {"Official B", "b.example", 27410, true},
                    {"Mine", "mine.example", 27401, false}};
        s.relay_index = 2;
        CHECK(kq9e::save_settings(path, s));
        const std::string text = read_text(path);
        CHECK(text.find("official_relay = Official A | a.example | 27400") != std::string::npos);
        CHECK(text.find("official_relay = Official B | b.example | 27410") != std::string::npos);
        CHECK(text.find("relay = Mine | mine.example | 27401") != std::string::npos);

        const kq9e::Settings loaded = kq9e::load_settings(path);
        CHECK(loaded.relays.size() == 3);
        if (loaded.relays.size() == 3) {
            CHECK(loaded.relays[0].official && loaded.relays[0].host == "a.example");
            CHECK(loaded.relays[1].official && loaded.relays[1].host == "b.example");
            CHECK(!loaded.relays[2].official && loaded.relays[2].host == "mine.example");
        }
        CHECK(loaded.relay_index == 2);
    }

    // Official entries are written first even when the vector is not in that order, and the
    // selection keeps pointing at the same relay.
    {
        kq9e::Settings s;
        s.relays = {{"Mine", "mine.example", 27401, false}, {"Official", "a.example", 27400, true}};
        s.relay_index = 0;
        CHECK(kq9e::save_settings(path, s));
        const kq9e::Settings loaded = kq9e::load_settings(path);
        CHECK(loaded.relays.size() == 2);
        if (loaded.relays.size() == 2) {
            CHECK(loaded.relays[0].official && loaded.relays[0].host == "a.example");
            CHECK(!loaded.relays[1].official && loaded.relays[1].host == "mine.example");
        }
        CHECK(loaded.relay_index == 1);
        if (loaded.relay_index >= 0 && loaded.relay_index < int(loaded.relays.size()))
            CHECK(loaded.relays[size_t(loaded.relay_index)].host == "mine.example");
    }

    // An old settings.ini (no official_relay lines): everything loads as a user relay, and the
    // boot-time merge then prepends the official list and drops the duplicate copy.
    {
        CHECK(write_text(path, "[online]\nrelay_index = 1\n"
                               "relay = Four Swords relay | shabbyflix.xyz | 27400\n"
                               "relay = Custom | example.org | 27401\n"));
        kq9e::Settings loaded = kq9e::load_settings(path);
        CHECK(loaded.relays.size() == 2);
        for (const auto& r : loaded.relays) CHECK(!r.official);
        CHECK(loaded.relay_index == 1);

        CHECK(kq9e::merge_official_relays(loaded, kq9e::builtin_official_relays()));
        CHECK(loaded.relays.size() == 2);
        if (loaded.relays.size() == 2) {
            CHECK(loaded.relays[0].official && loaded.relays[0].host == "shabbyflix.xyz");
            CHECK(!loaded.relays[1].official && loaded.relays[1].host == "example.org");
        }
        // "example.org:27401" was selected before the merge and still is.
        CHECK(loaded.relay_index == 1);
    }

    // The legacy local-relay migration still runs, and official flags survive it.
    {
        CHECK(write_text(path, "[online]\nrelay_index = 2\n"
                               "official_relay = Four Swords relay | shabbyflix.xyz | 27400\n"
                               "relay = This PC (kq9e-relay) | 127.0.0.1 | 27400\n"
                               "relay = Custom | example.org | 27401\n"));
        const kq9e::Settings loaded = kq9e::load_settings(path);
        CHECK(loaded.relays.size() == 2);
        if (loaded.relays.size() == 2) {
            CHECK(loaded.relays[0].official);
            CHECK(loaded.relays[1].host == "example.org");
        }
        CHECK(loaded.relay_index >= 0 && loaded.relay_index < int(loaded.relays.size()));
    }
}

int main() {
    const fs::path dir = fs::temp_directory_path() / "kq9e_test_relays";
    std::error_code ec;
    fs::create_directories(dir, ec);

    test_parse_valid();
    test_parse_invalid();
    test_cache(dir);
    test_merge();
    test_settings_round_trip(dir);

    fs::remove_all(dir, ec);
    if (failures) {
        std::fprintf(stderr, "test_relays: %d check(s) failed\n", failures);
        return 1;
    }
    std::printf("test_relays: all checks passed\n");
    return 0;
}

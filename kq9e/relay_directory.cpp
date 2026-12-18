#include "relay_directory.hpp"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <system_error>
#include <unordered_set>

#include "http_client.hpp"

namespace kq9e {
namespace {

constexpr size_t kMaxBodyBytes = 64 * 1024;
constexpr size_t kMaxRelays = 16;
constexpr size_t kMaxHostLen = 253;
constexpr size_t kMaxNameBytes = 32;
constexpr uint16_t kDefaultPort = 27400;

const char* const kDefaultUrls[] = {
    "https://raw.githubusercontent.com/Shabbypenguin/FSAE-Recomp/main/relays.json",
    "https://raw.githubusercontent.com/Shabbypenguin/FSAE-Recomp/master/relays.json",
};

// ---- a very small JSON reader (relays.json has a fixed, tiny shape) ----

struct JsonValue {
    enum class Type { Null, Bool, Number, String, Array, Object } type = Type::Null;
    bool boolean = false;
    bool is_int = false;
    long long number = 0;
    std::string str;
    std::vector<JsonValue> items;    // Array
    std::vector<std::string> keys;   // Object
    std::vector<JsonValue> values;   // Object (parallel to keys)

    const JsonValue* find(const std::string& key) const {
        for (size_t i = 0; i < keys.size(); ++i)
            if (keys[i] == key) return &values[i];
        return nullptr;
    }
};

struct JsonReader {
    const std::string& text;
    size_t pos = 0;
    int depth = 0;

    explicit JsonReader(const std::string& t) : text(t) {}

    void skip_ws() {
        while (pos < text.size()) {
            const char c = text[pos];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') ++pos;
            else break;
        }
    }
    bool literal(const char* word) {
        const size_t n = std::char_traits<char>::length(word);
        if (text.compare(pos, n, word) != 0) return false;
        pos += n;
        return true;
    }
    static void append_utf8(std::string& out, unsigned cp) {
        if (cp < 0x80) {
            out.push_back(char(cp));
        } else if (cp < 0x800) {
            out.push_back(char(0xC0 | (cp >> 6)));
            out.push_back(char(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            out.push_back(char(0xE0 | (cp >> 12)));
            out.push_back(char(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(char(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(char(0xF0 | (cp >> 18)));
            out.push_back(char(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(char(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(char(0x80 | (cp & 0x3F)));
        }
    }
    bool hex4(unsigned& out) {
        if (pos + 4 > text.size()) return false;
        out = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = text[pos + size_t(i)];
            int digit;
            if (c >= '0' && c <= '9') digit = c - '0';
            else if (c >= 'a' && c <= 'f') digit = 10 + (c - 'a');
            else if (c >= 'A' && c <= 'F') digit = 10 + (c - 'A');
            else return false;
            out = (out << 4) | unsigned(digit);
        }
        pos += 4;
        return true;
    }
    bool string(std::string& out) {
        if (pos >= text.size() || text[pos] != '"') return false;
        ++pos;
        out.clear();
        while (pos < text.size()) {
            const unsigned char c = static_cast<unsigned char>(text[pos++]);
            if (c == '"') return true;
            if (c < 0x20) return false;  // raw control characters are not allowed in JSON strings
            if (c != '\\') {
                out.push_back(char(c));
                continue;
            }
            if (pos >= text.size()) return false;
            const char e = text[pos++];
            switch (e) {
            case '"': out.push_back('"'); break;
            case '\\': out.push_back('\\'); break;
            case '/': out.push_back('/'); break;
            case 'b': out.push_back('\b'); break;
            case 'f': out.push_back('\f'); break;
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'u': {
                unsigned cp = 0;
                if (!hex4(cp)) return false;
                if (cp >= 0xD800 && cp <= 0xDBFF) {  // surrogate pair
                    if (pos + 1 >= text.size() || text[pos] != '\\' || text[pos + 1] != 'u') return false;
                    pos += 2;
                    unsigned low = 0;
                    if (!hex4(low) || low < 0xDC00 || low > 0xDFFF) return false;
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                    return false;  // lone low surrogate
                }
                append_utf8(out, cp);
                break;
            }
            default: return false;
            }
        }
        return false;
    }
    bool number(JsonValue& out) {
        const size_t start = pos;
        if (pos < text.size() && text[pos] == '-') ++pos;
        if (pos >= text.size() || text[pos] < '0' || text[pos] > '9') return false;
        while (pos < text.size() && text[pos] >= '0' && text[pos] <= '9') ++pos;
        bool integral = true;
        if (pos < text.size() && text[pos] == '.') {
            integral = false;
            ++pos;
            if (pos >= text.size() || text[pos] < '0' || text[pos] > '9') return false;
            while (pos < text.size() && text[pos] >= '0' && text[pos] <= '9') ++pos;
        }
        if (pos < text.size() && (text[pos] == 'e' || text[pos] == 'E')) {
            integral = false;
            ++pos;
            if (pos < text.size() && (text[pos] == '+' || text[pos] == '-')) ++pos;
            if (pos >= text.size() || text[pos] < '0' || text[pos] > '9') return false;
            while (pos < text.size() && text[pos] >= '0' && text[pos] <= '9') ++pos;
        }
        out.type = JsonValue::Type::Number;
        out.is_int = false;
        out.number = 0;
        if (integral) {
            const std::string digits = text.substr(start, pos - start);
            try {
                size_t consumed = 0;
                out.number = std::stoll(digits, &consumed);
                out.is_int = consumed == digits.size();
            } catch (...) {
                out.is_int = false;  // out of range: treated as "not an integer we can use"
            }
        }
        return true;
    }
    bool value(JsonValue& out) {
        if (++depth > 8) return false;  // relays.json is three levels deep
        struct DepthGuard {
            int& d;
            ~DepthGuard() { --d; }
        } guard{depth};
        (void)guard;
        skip_ws();
        if (pos >= text.size()) return false;
        const char c = text[pos];
        if (c == '{') {
            ++pos;
            out = JsonValue{};
            out.type = JsonValue::Type::Object;
            skip_ws();
            if (pos < text.size() && text[pos] == '}') { ++pos; return true; }
            for (;;) {
                skip_ws();
                std::string key;
                if (!string(key)) return false;
                skip_ws();
                if (pos >= text.size() || text[pos] != ':') return false;
                ++pos;
                JsonValue member;
                if (!value(member)) return false;
                out.keys.push_back(key);
                out.values.push_back(std::move(member));
                skip_ws();
                if (pos < text.size() && text[pos] == ',') { ++pos; continue; }
                if (pos < text.size() && text[pos] == '}') { ++pos; return true; }
                return false;
            }
        }
        if (c == '[') {
            ++pos;
            out = JsonValue{};
            out.type = JsonValue::Type::Array;
            skip_ws();
            if (pos < text.size() && text[pos] == ']') { ++pos; return true; }
            for (;;) {
                JsonValue item;
                if (!value(item)) return false;
                out.items.push_back(std::move(item));
                skip_ws();
                if (pos < text.size() && text[pos] == ',') { ++pos; continue; }
                if (pos < text.size() && text[pos] == ']') { ++pos; return true; }
                return false;
            }
        }
        if (c == '"') {
            out = JsonValue{};
            out.type = JsonValue::Type::String;
            return string(out.str);
        }
        if (c == 't' || c == 'f') {
            out = JsonValue{};
            out.type = JsonValue::Type::Bool;
            if (literal("true")) { out.boolean = true; return true; }
            if (literal("false")) { out.boolean = false; return true; }
            return false;
        }
        if (c == 'n') {
            out = JsonValue{};
            out.type = JsonValue::Type::Null;
            return literal("null");
        }
        out = JsonValue{};
        return number(out);
    }
};

bool parse_json_document(const std::string& text, JsonValue& out) {
    JsonReader reader(text);
    if (!reader.value(out)) return false;
    reader.skip_ws();
    return reader.pos == text.size();
}

// ---- field validation ----

bool valid_utf8(const std::string& s) {
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        const size_t n = c < 0x80 ? 1 : (c >= 0xC2 && c <= 0xDF) ? 2 :
                         (c >= 0xE0 && c <= 0xEF) ? 3 : (c >= 0xF0 && c <= 0xF4) ? 4 : 0;
        if (!n || i + n > s.size()) return false;
        for (size_t j = 1; j < n; ++j)
            if ((static_cast<unsigned char>(s[i + j]) & 0xC0) != 0x80) return false;
        if ((n == 3 && c == 0xE0 && static_cast<unsigned char>(s[i + 1]) < 0xA0) ||
            (n == 3 && c == 0xED && static_cast<unsigned char>(s[i + 1]) >= 0xA0) ||
            (n == 4 && c == 0xF0 && static_cast<unsigned char>(s[i + 1]) < 0x90) ||
            (n == 4 && c == 0xF4 && static_cast<unsigned char>(s[i + 1]) >= 0x90)) return false;
        i += n;
    }
    return true;
}

std::string trim_ascii(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    size_t b = s.size();
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

bool valid_host(const std::string& host) {
    if (host.empty() || host.size() > kMaxHostLen) return false;
    for (char c : host) {
        const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                        c == '.' || c == '-' || c == '_' || c == ':';
        if (!ok) return false;
    }
    return true;
}

std::string lower_ascii(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return s;
}

std::string relay_key(const Settings::Relay& r) {
    return lower_ascii(r.host) + ":" + std::to_string(r.port);
}

std::string relay_address(const Settings::Relay& r) {
    return r.host + ":" + std::to_string(r.port);
}

bool same_list(const std::vector<Settings::Relay>& a, const std::vector<Settings::Relay>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (a[i].name != b[i].name || a[i].host != b[i].host || a[i].port != b[i].port ||
            a[i].official != b[i].official)
            return false;
    return true;
}

std::string read_file(const std::filesystem::path& path, size_t max_bytes) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::string();
    std::string body;
    body.resize(max_bytes + 1);
    in.read(body.data(), std::streamsize(body.size()));
    body.resize(size_t(in.gcount()));
    return body;
}

bool write_file_atomically(const std::filesystem::path& path, const std::string& body) {
    std::filesystem::path tmp = path;
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out.write(body.data(), std::streamsize(body.size()));
        if (!out) return false;
    }
    std::error_code ec;
    std::filesystem::rename(tmp, path, ec);
    if (ec) {
        std::error_code ignored;
        std::filesystem::remove(tmp, ignored);
        return false;
    }
    return true;
}

}  // namespace

std::vector<Settings::Relay> builtin_official_relays() {
    return {{"Four Swords relay", "shabbyflix.xyz", kDefaultPort, true}};
}

bool parse_relays_json(const std::string& body, uint16_t protocol, std::vector<Settings::Relay>& out,
                       std::string& error) {
    out.clear();
    error.clear();

    if (body.empty()) {
        error = "empty relay list";
        return false;
    }
    if (body.size() > kMaxBodyBytes) {
        error = "relay list too large";
        return false;
    }

    JsonValue doc;
    if (!parse_json_document(body, doc) || doc.type != JsonValue::Type::Object) {
        error = "relay list is not a JSON object";
        return false;
    }

    const JsonValue* version = doc.find("version");
    if (!version || version->type != JsonValue::Type::Number || !version->is_int) {
        error = "missing version";
        return false;
    }
    if (version->number != 1) {
        error = "unsupported version " + std::to_string(version->number);
        return false;
    }

    const JsonValue* wire = doc.find("protocol");
    if (!wire || wire->type != JsonValue::Type::Number || !wire->is_int) {
        error = "missing protocol";
        return false;
    }
    if (wire->number != static_cast<long long>(protocol)) {
        error = "relay list is for protocol " + std::to_string(wire->number) + ", this build speaks " +
                std::to_string(protocol);
        return false;
    }

    const JsonValue* relays = doc.find("relays");
    if (!relays || relays->type != JsonValue::Type::Array) {
        error = "missing relays";
        return false;
    }
    if (relays->items.empty()) {
        error = "relay list is empty";
        return false;
    }
    if (relays->items.size() > kMaxRelays) {
        error = "too many relays (" + std::to_string(relays->items.size()) + ")";
        return false;
    }

    std::unordered_set<std::string> seen;
    for (const JsonValue& item : relays->items) {
        if (item.type != JsonValue::Type::Object) continue;

        const JsonValue* host_value = item.find("host");
        if (!host_value || host_value->type != JsonValue::Type::String) continue;
        const std::string host = trim_ascii(host_value->str);
        if (!valid_host(host)) continue;

        uint16_t port = kDefaultPort;
        if (const JsonValue* port_value = item.find("port")) {
            if (port_value->type != JsonValue::Type::Number || !port_value->is_int) continue;
            if (port_value->number < 1 || port_value->number > 65535) continue;
            port = uint16_t(port_value->number);
        }

        std::string name;
        if (const JsonValue* name_value = item.find("name")) {
            if (name_value->type != JsonValue::Type::String) continue;
            name = trim_ascii(name_value->str);
            if (!valid_utf8(name)) continue;
            bool control = false;
            for (char c : name)
                if (static_cast<unsigned char>(c) < 0x20) control = true;
            if (control) continue;
            name = truncate_utf8(name, kMaxNameBytes);
        }
        if (name.empty()) name = host;

        Settings::Relay relay{name, host, port, true};
        if (!seen.insert(relay_key(relay)).second) continue;  // duplicate host:port
        out.push_back(std::move(relay));
    }

    if (out.empty()) {
        error = "no usable relay entries";
        return false;
    }
    return true;
}

bool merge_official_relays(Settings& s, const std::vector<Settings::Relay>& official,
                           std::string* selected_key_out) {
    if (official.empty()) {
        // Never leave the player without a relay: keep whatever is already there.
        if (selected_key_out && !s.relays.empty()) {
            const int index = std::clamp(s.relay_index, 0, int(s.relays.size()) - 1);
            *selected_key_out = relay_address(s.relays[size_t(index)]);
        }
        return false;
    }

    const std::vector<Settings::Relay> before = s.relays;
    const int before_index = s.relay_index;

    std::string selected;
    if (!s.relays.empty()) {
        const int index = std::clamp(s.relay_index, 0, int(s.relays.size()) - 1);
        selected = relay_key(s.relays[size_t(index)]);
    }

    std::vector<Settings::Relay> merged;
    std::unordered_set<std::string> official_keys;
    for (Settings::Relay relay : official) {
        relay.official = true;
        if (!official_keys.insert(relay_key(relay)).second) continue;
        merged.push_back(std::move(relay));
    }
    for (Settings::Relay relay : s.relays) {
        if (relay.official) continue;  // replaced wholesale by the list above
        relay.official = false;
        if (official_keys.count(relay_key(relay))) continue;  // the player's copy of an official relay
        merged.push_back(std::move(relay));
    }

    int index = 0;
    if (!selected.empty()) {
        for (size_t i = 0; i < merged.size(); ++i) {
            if (relay_key(merged[i]) == selected) {
                index = int(i);
                break;
            }
        }
    }

    s.relays = std::move(merged);
    s.relay_index = std::clamp(index, 0, int(s.relays.size()) - 1);
    if (selected_key_out) *selected_key_out = relay_address(s.relays[size_t(s.relay_index)]);
    return !same_list(before, s.relays) || before_index != s.relay_index;
}

RelayDirectory::~RelayDirectory() {
    if (worker_.joinable()) worker_.join();
}

void RelayDirectory::init(const std::filesystem::path& cache_path, uint16_t protocol) {
    std::lock_guard<std::mutex> lock(mu_);
    cache_path_ = cache_path;
    protocol_ = protocol;

    std::vector<Settings::Relay> cached;
    std::string error;
    const std::string body = read_file(cache_path, kMaxBodyBytes);
    if (!body.empty() && parse_relays_json(body, protocol, cached, error)) {
        snapshot_.official = std::move(cached);
        snapshot_.source = "cache";
        snapshot_.error.clear();
    } else {
        snapshot_.official = builtin_official_relays();
        snapshot_.source = "builtin";
        snapshot_.error = body.empty() ? std::string() : error;  // a corrupt cache is worth reporting
    }
    snapshot_.have_official = !snapshot_.official.empty();
    snapshot_.generation = 1;
}

void RelayDirectory::start_remote() {
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (started_) return;
        started_ = true;
    }
    try {
        worker_ = std::thread([this] { this->run(); });
    } catch (...) {
        std::lock_guard<std::mutex> lock(mu_);
        snapshot_.error = "could not start the relay-list thread";
    }
}

RelayDirectory::Snapshot RelayDirectory::poll() const {
    std::lock_guard<std::mutex> lock(mu_);
    return snapshot_;
}

bool RelayDirectory::started() const {
    std::lock_guard<std::mutex> lock(mu_);
    return started_;
}

void RelayDirectory::run() {
    uint16_t protocol = 0;
    std::filesystem::path cache_path;
    {
        std::lock_guard<std::mutex> lock(mu_);
        protocol = protocol_;
        cache_path = cache_path_;
    }

    std::vector<std::string> urls;
    if (const char* override_url = std::getenv("KQ9E_RELAYS_URL"); override_url && *override_url) {
        urls.emplace_back(override_url);
    } else {
        for (const char* url : kDefaultUrls) urls.emplace_back(url);
    }

    std::string last_error = "relay list unavailable";
    for (const std::string& url : urls) {
        std::string body;
        std::string error;
        if (!http_get(url, "", body, error)) {
            last_error = error.empty() ? "HTTP request failed" : error;
            continue;
        }
        std::vector<Settings::Relay> relays;
        if (!parse_relays_json(body, protocol, relays, error)) {
            last_error = error.empty() ? "could not read the relay list" : error;
            continue;  // a 200 with an unusable body: try the next candidate
        }
        if (!cache_path.empty() && !write_file_atomically(cache_path, body)) {
            // Not fatal: the list is good even when it cannot be cached for the next run.
        }
        std::lock_guard<std::mutex> lock(mu_);
        snapshot_.official = std::move(relays);
        snapshot_.have_official = !snapshot_.official.empty();
        snapshot_.source = "remote";
        snapshot_.error.clear();
        ++snapshot_.generation;
        return;
    }

    std::lock_guard<std::mutex> lock(mu_);
    snapshot_.error = last_error;  // the current list (cache or built-in) stays in place
}

}  // namespace kq9e

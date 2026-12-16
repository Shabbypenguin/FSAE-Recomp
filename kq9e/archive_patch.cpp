// [MODS] Stage C per-entry archive merger for KMSG, NARC/BLZ, LZ11 offset tables, and zeldat/zelmap.
#include "archive_patch.hpp"

#include "ntr/rom.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <map>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace kq9e::mods {
namespace {

uint16_t rd16(const uint8_t* p) { return uint16_t(p[0]) | (uint16_t(p[1]) << 8); }
uint32_t rd32(const uint8_t* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}
void wr16(uint8_t* p, uint16_t v) {
    p[0] = uint8_t(v);
    p[1] = uint8_t(v >> 8);
}
void wr32(uint8_t* p, uint32_t v) {
    p[0] = uint8_t(v);
    p[1] = uint8_t(v >> 8);
    p[2] = uint8_t(v >> 16);
    p[3] = uint8_t(v >> 24);
}

std::string lower_ascii(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool ends_with_ci(const std::string& s, const std::string& suffix) {
    if (s.size() < suffix.size()) return false;
    return lower_ascii(s.substr(s.size() - suffix.size())) == lower_ascii(suffix);
}

std::optional<size_t> parse_leading_index(const std::string& rel) {
    // Matches "0003.bin", "0003_RGCN.ncgr", "3", "subdir/0003.bin" -> uses filename stem leading digits.
    const size_t slash = rel.find_last_of('/');
    const std::string fname = slash == std::string::npos ? rel : rel.substr(slash + 1);
    size_t n = 0;
    while (n < fname.size() && std::isdigit(static_cast<unsigned char>(fname[n]))) n++;
    if (n == 0) return std::nullopt;
    if (n < fname.size() && fname[n] != '.' && fname[n] != '_') return std::nullopt;
    return size_t(std::strtoull(fname.substr(0, n).c_str(), nullptr, 10));
}

// ---- Minimal RFC 8259 JSON parser (sufficient for KMSG JSON patches) ----
struct JsonMember;

struct JsonVal {
    enum Kind { Null, Bool, Number, String, Array, Object } kind = Null;
    std::string str;
    double num = 0;
    std::vector<JsonVal> arr;
    std::vector<JsonMember> obj;
};

struct JsonMember {
    std::string key;
    JsonVal value;
};

struct JsonParser {
    const char* p;
    const char* end;

    void ws() {
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    }
    char peek() {
        ws();
        return p < end ? *p : '\0';
    }
    void append_utf8(std::string& out, uint32_t cp) {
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
    uint16_t hex4() {
        if (p + 4 > end) throw std::runtime_error("JSON truncated \\uXXXX");
        uint16_t v = 0;
        for (int i = 0; i < 4; i++) {
            char c = *p++;
            v <<= 4;
            if (c >= '0' && c <= '9') v |= uint16_t(c - '0');
            else if (c >= 'a' && c <= 'f') v |= uint16_t(10 + c - 'a');
            else if (c >= 'A' && c <= 'F') v |= uint16_t(10 + c - 'A');
            else throw std::runtime_error("JSON bad hex escape");
        }
        return v;
    }
    std::string parse_str() {
        ws();
        if (p >= end || *p != '"') throw std::runtime_error("JSON expected string");
        p++;
        std::string out;
        while (p < end) {
            char c = *p++;
            if (c == '"') return out;
            if (c == '\\') {
                if (p >= end) throw std::runtime_error("JSON trailing backslash");
                char e = *p++;
                switch (e) {
                case '"': case '\\': case '/': out.push_back(e); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    uint32_t cp = hex4();
                    if (cp >= 0xD800 && cp <= 0xDBFF && p + 2 <= end && p[0] == '\\' && p[1] == 'u') {
                        p += 2;
                        const uint16_t lo = hex4();
                        cp = 0x10000 + (((cp - 0xD800) << 10) | (lo - 0xDC00));
                    }
                    append_utf8(out, cp);
                    break;
                }
                default: throw std::runtime_error("JSON bad escape");
                }
            } else {
                out.push_back(c);
            }
        }
        throw std::runtime_error("JSON unterminated string");
    }
    JsonVal parse_val() {
        char c = peek();
        if (c == '"') {
            JsonVal v;
            v.kind = JsonVal::String;
            v.str = parse_str();
            return v;
        }
        if (c == '{') {
            p++;
            JsonVal v;
            v.kind = JsonVal::Object;
            if (peek() == '}') {
                p++;
                return v;
            }
            while (true) {
                std::string k = parse_str();
                if (peek() != ':') throw std::runtime_error("JSON expected ':'");
                p++;
                v.obj.push_back({std::move(k), parse_val()});
                char nxt = peek();
                if (nxt == ',') { p++; continue; }
                if (nxt == '}') { p++; break; }
                throw std::runtime_error("JSON expected ',' or '}'");
            }
            return v;
        }
        if (c == '[') {
            p++;
            JsonVal v;
            v.kind = JsonVal::Array;
            if (peek() == ']') {
                p++;
                return v;
            }
            while (true) {
                v.arr.push_back(parse_val());
                char nxt = peek();
                if (nxt == ',') { p++; continue; }
                if (nxt == ']') { p++; break; }
                throw std::runtime_error("JSON expected ',' or ']'");
            }
            return v;
        }
        if (c == 't' && end - p >= 4 && std::memcmp(p, "true", 4) == 0) {
            p += 4;
            JsonVal v;
            v.kind = JsonVal::Bool;
            v.num = 1;
            return v;
        }
        if (c == 'f' && end - p >= 5 && std::memcmp(p, "false", 5) == 0) {
            p += 5;
            JsonVal v;
            v.kind = JsonVal::Bool;
            return v;
        }
        if (c == 'n' && end - p >= 4 && std::memcmp(p, "null", 4) == 0) {
            p += 4;
            return JsonVal{};
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            char* endp = nullptr;
            double d = std::strtod(p, &endp);
            if (endp == p) throw std::runtime_error("JSON bad number");
            p = endp;
            JsonVal v;
            v.kind = JsonVal::Number;
            v.num = d;
            return v;
        }
        throw std::runtime_error("JSON unexpected token");
    }
};

// ---- KMSG encoding & JSON merging ----
int slot_from_name(const std::string& k) {
    static const std::pair<const char*, int> kNames[] = {
        {"jp", 0}, {"en_us", 1}, {"en_eu", 2}, {"de", 3}, {"fr_eu", 4},
        {"fr_us", 5}, {"es_eu", 6}, {"es_us", 7}, {"it", 8}, {"unused9", 9},
    };
    const std::string l = lower_ascii(k);
    for (const auto& [name, idx] : kNames) {
        if (l == name) return idx;
    }
    if (l.rfind("slot", 0) == 0 && l.size() > 4) return std::atoi(l.c_str() + 4);
    return -1;
}

void utf8_to_utf16le(std::string_view s, std::vector<uint8_t>& out) {
    size_t i = 0;
    while (i < s.size()) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        uint32_t cp = 0;
        size_t len = 1;
        if (c < 0x80) cp = c;
        else if ((c >> 5) == 0x6) { cp = c & 0x1F; len = 2; }
        else if ((c >> 4) == 0xE) { cp = c & 0x0F; len = 3; }
        else if ((c >> 3) == 0x1E) { cp = c & 0x07; len = 4; }
        for (size_t k = 1; k < len && i + k < s.size(); k++) {
            cp = (cp << 6) | (static_cast<unsigned char>(s[i + k]) & 0x3F);
        }
        i += len;
        if (cp < 0x10000) {
            out.push_back(uint8_t(cp & 0xFF));
            out.push_back(uint8_t(cp >> 8));
        } else {
            cp -= 0x10000;
            const uint16_t hi = uint16_t(0xD800 + (cp >> 10));
            const uint16_t lo = uint16_t(0xDC00 + (cp & 0x3FF));
            out.push_back(uint8_t(hi & 0xFF));
            out.push_back(uint8_t(hi >> 8));
            out.push_back(uint8_t(lo & 0xFF));
            out.push_back(uint8_t(lo >> 8));
        }
    }
}

struct KmsgTag {
    bool is_ruby = false;
    uint16_t cmd = 0;
    std::vector<uint16_t> args;
    std::string ruby_text;
};

KmsgTag parse_kmsg_tag(const std::string& body) {
    KmsgTag t;
    const size_t colon = body.find(':');
    const std::string name = colon == std::string::npos ? body : body.substr(0, colon);
    const std::string rest = colon == std::string::npos ? "" : body.substr(colon + 1);

    if (name == "end") t.cmd = 0x00;
    else if (name == "nl") t.cmd = 0x01;
    else if (name == "page") t.cmd = 0x04;
    else if (name == "choice") t.cmd = 0x06;
    else if (name == "/choice") t.cmd = 0x0E;
    else if (name == "/ruby") t.cmd = 0x13;
    else if (name == "wait") { t.cmd = 0x02; t.args.push_back(uint16_t(std::strtoul(rest.c_str(), nullptr, 0))); }
    else if (name == "pause") { t.cmd = 0x03; t.args.push_back(uint16_t(std::strtoul(rest.c_str(), nullptr, 0))); }
    else if (name == "color") { t.cmd = 0x08; t.args.push_back(uint16_t(std::strtoul(rest.c_str(), nullptr, 0))); }
    else if (name == "ruby") {
        t.is_ruby = true;
        t.cmd = 0x12;
        for (size_t i = 0; i < rest.size(); i++) {
            if ((rest[i] == '{' || rest[i] == '}') && i + 1 < rest.size() && rest[i + 1] == rest[i]) i++;
            t.ruby_text.push_back(rest[i]);
        }
    } else if (name == "cmd") {
        const size_t c2 = rest.find(':');
        const std::string cmd_s = c2 == std::string::npos ? rest : rest.substr(0, c2);
        t.cmd = uint16_t(std::strtoul(cmd_s.c_str(), nullptr, 0));
        if (c2 != std::string::npos) {
            std::string args_s = rest.substr(c2 + 1);
            size_t p = 0;
            while (p < args_s.size()) {
                size_t comma = args_s.find(',', p);
                std::string tok = comma == std::string::npos ? args_s.substr(p) : args_s.substr(p, comma - p);
                if (!tok.empty()) t.args.push_back(uint16_t(std::strtoul(tok.c_str(), nullptr, 0)));
                if (comma == std::string::npos) break;
                p = comma + 1;
            }
        }
    } else {
        throw std::runtime_error("unknown KMSG tag {" + body + "}");
    }
    return t;
}

std::vector<uint8_t> encode_kmsg_text(int slot, const std::string& text) {
    std::vector<uint8_t> out;
    size_t i = 0;
    const size_t n = text.size();
    auto emit_lit = [&](const std::string& lit) {
        if (lit.empty()) return;
        if (slot == 0) utf8_to_utf16le(lit, out);
        else out.insert(out.end(), lit.begin(), lit.end());
    };
    std::string lit;
    while (i < n) {
        char ch = text[i];
        if (ch == '{') {
            if (i + 1 < n && text[i + 1] == '{') {
                lit.push_back('{');
                i += 2;
                continue;
            }
            const size_t close = text.find('}', i + 1);
            if (close == std::string::npos) throw std::runtime_error("unclosed KMSG tag brace");
            emit_lit(lit);
            lit.clear();
            const KmsgTag t = parse_kmsg_tag(text.substr(i + 1, close - i - 1));
            if (slot == 0) {
                out.push_back(0x7F);
                out.push_back(0x00);
                out.push_back(uint8_t(t.cmd & 0xFF));
                out.push_back(uint8_t(t.cmd >> 8));
                if (t.is_ruby) {
                    utf8_to_utf16le(t.ruby_text, out);
                    out.push_back(0);
                    out.push_back(0);
                } else {
                    for (uint16_t a : t.args) {
                        out.push_back(uint8_t(a & 0xFF));
                        out.push_back(uint8_t(a >> 8));
                    }
                }
            } else {
                if (t.is_ruby) throw std::runtime_error("{ruby:...} is only valid in jp slot 0");
                const bool is_even = (out.size() & 1u) == 0;
                out.push_back(0x7F);
                if (is_even) out.push_back(0x00);
                out.push_back(uint8_t(t.cmd & 0xFF));
                out.push_back(uint8_t(t.cmd >> 8));
                for (uint16_t a : t.args) {
                    out.push_back(uint8_t(a & 0xFF));
                    out.push_back(uint8_t(a >> 8));
                }
            }
            i = close + 1;
        } else if (ch == '}') {
            if (i + 1 < n && text[i + 1] == '}') {
                lit.push_back('}');
                i += 2;
                continue;
            }
            throw std::runtime_error("stray '}' in KMSG text");
        } else {
            lit.push_back(ch);
            i++;
        }
    }
    emit_lit(lit);
    return out;
}

bool patch_kmsg(std::vector<uint8_t>& blob, const std::vector<EntryPatch>& patches, size_t& applied,
                std::string& err) {
    if (blob.size() < 16 || std::memcmp(blob.data(), "KMSG", 4) != 0) {
        err = "target is not a KMSG file";
        return false;
    }
    const uint32_t ver = rd32(blob.data() + 4);
    const uint32_t count = rd32(blob.data() + 8);
    const uint32_t unk = rd32(blob.data() + 12);
    if (16ull + count * 84ull > blob.size()) {
        err = "corrupt KMSG table";
        return false;
    }

    struct MsgRow {
        uint32_t id = 0;
        std::vector<uint8_t> slots[10];
    };
    std::vector<MsgRow> rows(count);
    std::unordered_map<uint32_t, size_t> id_to_idx;
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t* rp = blob.data() + 16 + i * 84;
        rows[i].id = rd32(rp);
        id_to_idx[rows[i].id] = i;
        for (int s = 0; s < 10; s++) {
            const uint32_t off = rd32(rp + 4 + s * 8);
            const uint32_t sz = rd32(rp + 8 + s * 8);
            if (sz > 0 && size_t(off) + sz <= blob.size()) {
                rows[i].slots[s].assign(blob.begin() + off, blob.begin() + off + sz);
            }
        }
    }

    auto apply_strings_obj = [&](uint32_t msg_id, const JsonVal& strs) {
        if (strs.kind != JsonVal::Object) return;
        auto it = id_to_idx.find(msg_id);
        if (it == id_to_idx.end()) return;
        MsgRow& row = rows[it->second];
        for (const auto& [lang_key, val] : strs.obj) {
            if (val.kind != JsonVal::String) continue;
            const int slot = slot_from_name(lang_key);
            if (slot < 0 || slot >= 10) continue;
            row.slots[slot] = encode_kmsg_text(slot, val.str);
            applied++;
        }
    };

    for (const EntryPatch& ep : patches) {
        if (!ends_with_ci(ep.rel_path, ".json")) continue;
        try {
            JsonParser jp{reinterpret_cast<const char*>(ep.data.data()),
                          reinterpret_cast<const char*>(ep.data.data() + ep.data.size())};
            const JsonVal root = jp.parse_val();
            if (root.kind != JsonVal::Object) continue;
            bool handled_entries = false;
            for (const auto& [k, v] : root.obj) {
                if (k == "entries" && v.kind == JsonVal::Array) {
                    handled_entries = true;
                    for (const JsonVal& item : v.arr) {
                        if (item.kind != JsonVal::Object) continue;
                        uint32_t mid = 0;
                        bool has_id = false;
                        const JsonVal* strs = nullptr;
                        for (const auto& [ik, iv] : item.obj) {
                            if (ik == "id" && iv.kind == JsonVal::Number) {
                                mid = uint32_t(iv.num);
                                has_id = true;
                            } else if (ik == "strings" && iv.kind == JsonVal::Object) {
                                strs = &iv;
                            }
                        }
                        if (has_id && strs) apply_strings_obj(mid, *strs);
                    }
                }
            }
            if (!handled_entries) {
                for (const auto& [k, v] : root.obj) {
                    if (!k.empty() && std::isdigit(static_cast<unsigned char>(k[0])) && v.kind == JsonVal::Object) {
                        apply_strings_obj(uint32_t(std::strtoul(k.c_str(), nullptr, 10)), v);
                    }
                }
            }
        } catch (const std::exception& e) {
            err = "KMSG JSON parse error in " + ep.rel_path + ": " + e.what();
            return false;
        }
    }

    const size_t base_off = 16 + size_t(count) * 84;
    std::vector<uint8_t> out(base_off, 0);
    std::memcpy(out.data(), "KMSG", 4);
    wr32(out.data() + 4, ver);
    wr32(out.data() + 8, count);
    wr32(out.data() + 12, unk);

    for (uint32_t i = 0; i < count; i++) {
        wr32(out.data() + 16 + i * 84, rows[i].id);
        for (int s = 0; s < 10; s++) {
            if (rows[i].slots[s].empty()) continue;
            while (out.size() % 4 != 0) out.push_back(0);
            const uint32_t off = uint32_t(out.size());
            const uint32_t sz = uint32_t(rows[i].slots[s].size());
            out.insert(out.end(), rows[i].slots[s].begin(), rows[i].slots[s].end());
            wr32(out.data() + 16 + i * 84 + 4 + s * 8, off);
            wr32(out.data() + 16 + i * 84 + 8 + s * 8, sz);
        }
    }
    while (out.size() % 4 != 0) out.push_back(0);
    blob = std::move(out);
    return true;
}

// ---- NARC (+ optional BLZ) per-entry patching ----
bool is_raw_narc(const std::vector<uint8_t>& b) {
    return b.size() >= 16 && std::memcmp(b.data(), "NARC", 4) == 0 && rd32(b.data() + 8) == b.size() &&
           rd16(b.data() + 12) == 16 && rd16(b.data() + 14) == 3;
}

void parse_btnf_names(const std::vector<uint8_t>& btnf, std::unordered_map<std::string, size_t>& name_to_id) {
    auto walk = [&](auto& self, uint16_t dir_id, const std::string& prefix) -> void {
        const size_t idx = dir_id & 0x0FFFu;
        if (idx * 8 + 8 > btnf.size()) return;
        const uint32_t off = rd32(btnf.data() + idx * 8);
        uint16_t fid = rd16(btnf.data() + idx * 8 + 4);
        size_t p = off;
        while (p < btnf.size()) {
            const uint8_t ln = btnf[p++];
            if (ln == 0) break;
            const bool is_dir = (ln & 0x80) != 0;
            const size_t nlen = ln & 0x7Fu;
            if (p + nlen > btnf.size()) break;
            std::string nm(reinterpret_cast<const char*>(btnf.data() + p), nlen);
            p += nlen;
            if (is_dir) {
                if (p + 2 > btnf.size()) break;
                const uint16_t sub = rd16(btnf.data() + p);
                p += 2;
                self(self, sub, prefix + nm + "/");
            } else {
                name_to_id[lower_ascii(prefix + nm)] = fid++;
            }
        }
    };
    walk(walk, 0xF000u, "");
}

bool patch_narc(std::vector<uint8_t>& blob, bool wrap_blz, const std::vector<EntryPatch>& patches, size_t& applied,
                std::string& err) {
    std::vector<uint8_t> dec;
    try {
        dec = wrap_blz ? ntr::blz_decompress(blob) : blob;
    } catch (const std::exception& e) {
        err = std::string("NARC BLZ decompress failed: ") + e.what();
        return false;
    }
    if (!is_raw_narc(dec)) {
        err = "not a valid NARC archive";
        return false;
    }

    std::vector<uint8_t> btaf, btnf, gmif;
    size_t pos = 16;
    while (pos + 8 <= dec.size()) {
        const uint32_t ss = rd32(dec.data() + pos + 4);
        if (ss < 8 || pos + ss > dec.size()) break;
        if (std::memcmp(dec.data() + pos, "BTAF", 4) == 0) {
            btaf.assign(dec.begin() + pos + 8, dec.begin() + pos + ss);
        } else if (std::memcmp(dec.data() + pos, "BTNF", 4) == 0) {
            btnf.assign(dec.begin() + pos + 8, dec.begin() + pos + ss);
        } else if (std::memcmp(dec.data() + pos, "GMIF", 4) == 0) {
            gmif.assign(dec.begin() + pos + 8, dec.begin() + pos + ss);
        }
        pos += ss;
    }
    if (btaf.size() < 4) {
        err = "NARC missing BTAF";
        return false;
    }

    const uint32_t count = rd32(btaf.data());
    if (4 + size_t(count) * 8 > btaf.size()) {
        err = "NARC corrupt BTAF";
        return false;
    }

    std::vector<std::vector<uint8_t>> files(count);
    size_t align = 32;
    uint8_t pad_byte = 0xFF;
    uint32_t prev_end = 0;
    for (uint32_t i = 0; i < count; i++) {
        const uint32_t s = rd32(btaf.data() + 4 + i * 8);
        const uint32_t e = rd32(btaf.data() + 8 + i * 8);
        if ((s % 32) != 0) align = 4;
        if (i > 0 && s > prev_end && prev_end < gmif.size()) pad_byte = gmif[prev_end];
        prev_end = e;
        if (s <= e && e <= gmif.size()) {
            files[i].assign(gmif.begin() + s, gmif.begin() + e);
        }
    }
    if (count > 0 && gmif.size() > prev_end) pad_byte = gmif[prev_end];

    std::unordered_map<std::string, size_t> name_to_id;
    parse_btnf_names(btnf, name_to_id);

    for (const EntryPatch& ep : patches) {
        const std::string norm = lower_ascii(ep.rel_path);
        auto it = name_to_id.find(norm);
        std::optional<size_t> idx;
        if (it != name_to_id.end()) idx = it->second;
        else idx = parse_leading_index(norm);
        if (idx && *idx < files.size()) {
            files[*idx] = ep.data;
            applied++;
        }
    }

    std::vector<uint8_t> new_btaf(4 + size_t(count) * 8, 0);
    wr32(new_btaf.data(), count);
    std::vector<uint8_t> new_gmif;
    new_gmif.reserve(gmif.size());
    for (uint32_t i = 0; i < count; i++) {
        while (new_gmif.size() % align != 0) new_gmif.push_back(pad_byte);
        const uint32_t s = uint32_t(new_gmif.size());
        new_gmif.insert(new_gmif.end(), files[i].begin(), files[i].end());
        const uint32_t e = uint32_t(new_gmif.size());
        wr32(new_btaf.data() + 4 + i * 8, s);
        wr32(new_btaf.data() + 8 + i * 8, e);
    }
    while (new_gmif.size() % align != 0) new_gmif.push_back(pad_byte);

    const uint32_t sb = uint32_t(8 + new_btaf.size());
    const uint32_t sn = uint32_t(8 + btnf.size());
    const uint32_t sg = uint32_t(8 + new_gmif.size());
    const uint32_t total = 16 + sb + sn + sg;

    std::vector<uint8_t> out(16, 0);
    std::memcpy(out.data(), "NARC", 4);
    wr16(out.data() + 4, 0xFFFEu);
    wr16(out.data() + 6, 0x0100u);
    wr32(out.data() + 8, total);
    wr16(out.data() + 12, 16);
    wr16(out.data() + 14, 3);

    auto append_sec = [&](const char* tag, const std::vector<uint8_t>& body) {
        const size_t o = out.size();
        out.resize(o + 8);
        std::memcpy(out.data() + o, tag, 4);
        wr32(out.data() + o + 4, uint32_t(8 + body.size()));
        out.insert(out.end(), body.begin(), body.end());
    };
    append_sec("BTAF", new_btaf);
    append_sec("BTNF", btnf);
    append_sec("GMIF", new_gmif);

    blob = wrap_blz ? ntr::blz_compress(out) : std::move(out);
    return true;
}

// ---- LZ11 offset-table patching (subtask*.cmp) ----
bool patch_otab_lz11(std::vector<uint8_t>& blob, const std::vector<EntryPatch>& patches, size_t& applied,
                     std::string& err) {
    const bool is_lz11 = !blob.empty() && blob[0] == 0x11;
    std::vector<uint8_t> dec;
    try {
        const size_t cap = std::min<size_t>(ntr::kLz11DefaultMaxOutput,
                                            std::max<size_t>(blob.size() * 64u, 4u * 1024u * 1024u));
        dec = is_lz11 ? ntr::lz11_decompress(blob, cap) : blob;
    } catch (const std::exception& e) {
        err = std::string("LZ11 decompress failed: ") + e.what();
        return false;
    }
    if (dec.size() < 8) {
        err = "offset-table archive too small";
        return false;
    }
    const uint32_t first = rd32(dec.data());
    if (first < 8 || (first % 4) != 0 || first > dec.size()) {
        err = "invalid offset-table header";
        return false;
    }
    const size_t n_u32 = first / 4;
    const size_t count = n_u32 - 1;
    std::vector<std::vector<uint8_t>> entries(count);
    for (size_t i = 0; i < count; i++) {
        const uint32_t s = rd32(dec.data() + i * 4);
        const uint32_t e = rd32(dec.data() + (i + 1) * 4);
        if (s <= e && e <= dec.size()) entries[i].assign(dec.begin() + s, dec.begin() + e);
    }

    for (const EntryPatch& ep : patches) {
        const auto idx = parse_leading_index(ep.rel_path);
        if (idx && *idx < count) {
            entries[*idx] = ep.data;
            applied++;
        }
    }

    const size_t table_sz = n_u32 * 4;
    std::vector<uint8_t> rebuilt(table_sz, 0);
    for (size_t i = 0; i < count; i++) {
        while (rebuilt.size() % 4 != 0) rebuilt.push_back(0);
        wr32(rebuilt.data() + i * 4, uint32_t(rebuilt.size()));
        rebuilt.insert(rebuilt.end(), entries[i].begin(), entries[i].end());
    }
    while (rebuilt.size() % 4 != 0) rebuilt.push_back(0);
    wr32(rebuilt.data() + count * 4, uint32_t(rebuilt.size()));

    blob = is_lz11 ? ntr::lz11_compress(rebuilt) : std::move(rebuilt);
    return true;
}

// ---- zeldat / zelmap 8-byte slot table patching (compresses ONLY modified LZ11 slots) ----
bool patch_zeldat(std::vector<uint8_t>& blob, const std::vector<EntryPatch>& patches, size_t& applied,
                  std::string& err) {
    if (blob.size() < 8) {
        err = "zeldat/zelmap archive too small";
        return false;
    }
    const uint32_t first = rd32(blob.data());
    if (first < 8 || (first % 8) != 0 || first > blob.size()) {
        err = "invalid zeldat/zelmap table";
        return false;
    }
    const size_t count = first / 8;

    struct Slot {
        bool compressed = false;
        std::vector<uint8_t> raw_chunk;  // either untouched raw/LZ11 bytes or updated payload
        bool replaced = false;
    };
    std::vector<Slot> slots(count);
    for (size_t i = 0; i < count; i++) {
        const uint32_t off = rd32(blob.data() + i * 8);
        const uint32_t sf = rd32(blob.data() + i * 8 + 4);
        const uint32_t sz = sf & 0x7FFFFFFFu;
        slots[i].compressed = (sf & 0x80000000u) != 0;
        if (sz > 0 && size_t(off) + sz <= blob.size()) {
            slots[i].raw_chunk.assign(blob.begin() + off, blob.begin() + off + sz);
        }
    }

    for (const EntryPatch& ep : patches) {
        const auto idx = parse_leading_index(ep.rel_path);
        if (idx && *idx < count) {
            slots[*idx].raw_chunk = slots[*idx].compressed && !ep.data.empty() ? ntr::lz11_compress(ep.data) : ep.data;
            slots[*idx].replaced = true;
            applied++;
        }
    }

    std::vector<uint8_t> out(count * 8, 0);
    for (size_t i = 0; i < count; i++) {
        while (out.size() % 4 != 0) out.push_back(0);
        const uint32_t off = uint32_t(out.size());
        const uint32_t sz = uint32_t(slots[i].raw_chunk.size());
        const uint32_t sf = sz | (slots[i].compressed ? 0x80000000u : 0u);
        wr32(out.data() + i * 8, off);
        wr32(out.data() + i * 8 + 4, sf);
        out.insert(out.end(), slots[i].raw_chunk.begin(), slots[i].raw_chunk.end());
    }
    while (out.size() % 4 != 0) out.push_back(0);
    blob = std::move(out);
    return true;
}

}  // namespace

bool patch_archive_entries(const std::string& nitro_path, std::vector<uint8_t>& archive_bytes,
                           const std::vector<EntryPatch>& patches, size_t* applied_count, std::string* error_out) {
    size_t applied = 0;
    std::string err;
    const std::string l = lower_ascii(nitro_path);
    bool ok = false;

    if (ends_with_ci(l, ".kmsg") ||
        (archive_bytes.size() >= 4 && std::memcmp(archive_bytes.data(), "KMSG", 4) == 0)) {
        ok = patch_kmsg(archive_bytes, patches, applied, err);
    } else if (ends_with_ci(l, ".blz") || ends_with_ci(l, ".narc") || is_raw_narc(archive_bytes)) {
        const bool wrap_blz = ends_with_ci(l, ".blz") || !is_raw_narc(archive_bytes);
        ok = patch_narc(archive_bytes, wrap_blz, patches, applied, err);
    } else if (ends_with_ci(l, ".cmp") || (!archive_bytes.empty() && archive_bytes[0] == 0x11)) {
        ok = patch_otab_lz11(archive_bytes, patches, applied, err);
    } else {
        ok = patch_zeldat(archive_bytes, patches, applied, err);
    }

    if (applied_count) *applied_count = applied;
    if (!ok && error_out) *error_out = err;
    return ok;
}

}  // namespace kq9e::mods

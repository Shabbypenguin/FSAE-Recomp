// [MODS] Stage A mods/ folder loader, NitroFS patch application, and netplay compatibility hashing.
#include "mods.hpp"

// [MODS] Stage C per-entry archive patching support.
#include "archive_patch.hpp"
#include "ntr/rom.hpp"
#include "ntr/rom_patch.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <unordered_map>
#include <chrono>
#include <system_error>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace fs = std::filesystem;

namespace kq9e::mods {
namespace {

std::string trim(std::string s) {
    auto is_ws = [](unsigned char c) { return std::isspace(c) != 0; };
    while (!s.empty() && is_ws(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
    while (!s.empty() && is_ws(static_cast<unsigned char>(s.back()))) s.pop_back();
    return s;
}

std::string lower_ascii(std::string s) {
    for (char& ch : s) ch = char(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}

std::string normalize_rel(const fs::path& rel) {
    std::string s = rel.generic_string();
    while (!s.empty() && s.front() == '/') s.erase(s.begin());
    return lower_ascii(s);
}

bool ends_with_ci(const std::string& s, const std::string& suffix) {
    const std::string l = lower_ascii(s);
    for (char& c : const_cast<std::string&>(l)) {
        (void)c;
    }
    if (l.size() < suffix.size()) return false;
    return l.substr(l.size() - suffix.size()) == lower_ascii(suffix);
}

bool parse_bool(const std::string& v, bool fallback) {
    const std::string l = lower_ascii(trim(v));
    if (l == "1" || l == "true" || l == "yes" || l == "on") return true;
    if (l == "0" || l == "false" || l == "no" || l == "off") return false;
    return fallback;
}

bool read_bytes(const fs::path& p, std::vector<uint8_t>& out) {
    std::ifstream f(p, std::ios::binary | std::ios::ate);
    if (!f) return false;
    const auto sz = f.tellg();
    if (sz < 0) return false;
    out.resize(size_t(sz));
    f.seekg(0);
    if (sz > 0) f.read(reinterpret_cast<char*>(out.data()), sz);
    return f.good() || f.eof();
}

void parse_mod_ini(const fs::path& ini_path, ModInfo& info) {
    std::ifstream f(ini_path);
    if (!f) return;
    std::string line;
    while (std::getline(f, line)) {
        const std::string t = trim(line);
        if (t.empty() || t[0] == '#' || t[0] == ';' || t[0] == '[') continue;
        const size_t eq = t.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = lower_ascii(trim(t.substr(0, eq)));
        const std::string v = trim(t.substr(eq + 1));
        if (k == "name" && !v.empty()) info.name = v;
        else if (k == "version") info.version = v;
        else if (k == "author") info.author = v;
        else if (k == "enabled") info.enabled = parse_bool(v, info.enabled);
        else if (k == "priority") {
            try {
                info.priority = std::stoi(v);
            } catch (...) {
            }
        }
    }
}

void collect_rom_files(const fs::path& root, std::map<std::string, fs::path>& out, bool direct_mode) {
    std::error_code ec;
    for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
         it != end && !ec; it.increment(ec)) {
        const fs::path p = it->path();
        const std::string fname = p.filename().string();
        if (fname.empty() || fname[0] == '.') {
            if (it->is_directory(ec)) it.disable_recursion_pending();
            continue;
        }
        if (direct_mode && it.depth() == 0 && it->is_directory(ec)) {
            const std::string l = lower_ascii(fname);
            if (l == "entries" || l == "patches" || l == "textures") {
                it.disable_recursion_pending();
                continue;
            }
        }
        if (!it->is_regular_file(ec)) continue;
        const fs::path rel = fs::relative(p, root, ec);
        if (ec) continue;
        const std::string norm = normalize_rel(rel);
        if (direct_mode && it.depth() == 0) {
            if (norm == "mod.ini" || ends_with_ci(norm, ".txt") || ends_with_ci(norm, ".md") ||
                ends_with_ci(norm, ".json")) {
                continue;
            }
        }
        out[norm] = p;
    }
}

// [MODS] Collects Stage C per-entry overrides under <mod_dir>/entries/<archive_path>/<entry_rel_path>.
void collect_entry_files(const fs::path& entries_root,
                         std::map<std::string, std::vector<std::pair<std::string, fs::path>>>& out) {
    std::error_code ec;
    if (!fs::exists(entries_root, ec) || !fs::is_directory(entries_root, ec)) return;
    for (const auto& arch_dir : fs::directory_iterator(entries_root, ec)) {
        if (!arch_dir.is_directory(ec)) continue;
        const std::string archive_name = lower_ascii(arch_dir.path().filename().string());
        if (archive_name.empty() || archive_name[0] == '.') continue;
        auto& list = out[archive_name];
        for (fs::recursive_directory_iterator it(arch_dir.path(), fs::directory_options::skip_permission_denied, ec),
             end;
             it != end && !ec; it.increment(ec)) {
            if (!it->is_regular_file(ec)) continue;
            const fs::path rel = fs::relative(it->path(), arch_dir.path(), ec);
            if (ec) continue;
            const std::string norm_rel = rel.generic_string();
            if (!norm_rel.empty() && norm_rel[0] != '_') list.emplace_back(norm_rel, it->path());
        }
        std::sort(list.begin(), list.end(),
                  [](const auto& a, const auto& b) { return lower_ascii(a.first) < lower_ascii(b.first); });
    }
}

uint64_t compute_effective_hash(const std::vector<std::pair<std::string, std::vector<uint8_t>>>& sorted_files) {
    if (sorted_files.empty()) return 0;

    // Concatenate deterministic per-file (path + length + SHA-1) records, then SHA-1 the manifest.
    std::vector<uint8_t> manifest;
    manifest.reserve(sorted_files.size() * 64);
    for (const auto& [path, data] : sorted_files) {
        manifest.insert(manifest.end(), path.begin(), path.end());
        manifest.push_back(0);
        const uint32_t sz = uint32_t(data.size());
        manifest.push_back(uint8_t(sz));
        manifest.push_back(uint8_t(sz >> 8));
        manifest.push_back(uint8_t(sz >> 16));
        manifest.push_back(uint8_t(sz >> 24));
        const ntr::Sha1Digest d = ntr::sha1(data);
        manifest.insert(manifest.end(), d.begin(), d.end());
    }
    const ntr::Sha1Digest root = ntr::sha1(manifest);
    uint64_t h = 0;
    for (int i = 0; i < 8; i++) h |= uint64_t(root[size_t(i)]) << (i * 8);
    return h ? h : 1;
}

}  // namespace

std::filesystem::path resolve_mods_dir(const std::filesystem::path* cli_dir,
                                       const std::filesystem::path& default_dir) {
    if (cli_dir && !cli_dir->empty()) return *cli_dir;
    if (const char* env = std::getenv("KQ9E_MODS_DIR"); env && env[0] != '\0') return fs::path(env);
    return default_dir;
}

std::string format_hash(uint64_t h, bool short_tag) {
    char buf[32];
    if (short_tag) std::snprintf(buf, sizeof buf, "%08x", uint32_t(h));
    else std::snprintf(buf, sizeof buf, "%016llx", (unsigned long long)h);
    return buf;
}

ModSet scan_mods(const std::filesystem::path& mods_dir, bool include_disabled) {
    ModSet set;
    set.mods_dir = mods_dir;
    if (mods_dir.empty()) return set;

    std::error_code ec;
    if (!fs::exists(mods_dir, ec) || !fs::is_directory(mods_dir, ec)) return set;

    for (const auto& entry : fs::directory_iterator(mods_dir, ec)) {
        if (!entry.is_directory(ec)) continue;
        const fs::path dir = entry.path();
        const std::string id = dir.filename().string();
        if (id.empty() || id[0] == '.' || id[0] == '_' || ends_with_ci(id, ".disabled")) continue;

        ModInfo info;
        info.id = id;
        info.name = id;
        info.dir = dir;
        parse_mod_ini(dir / "mod.ini", info);
        if (!info.enabled && !include_disabled) continue;

        const fs::path rom_sub = dir / "rom";
        if (fs::exists(rom_sub, ec) && fs::is_directory(rom_sub, ec)) {
            collect_rom_files(rom_sub, info.nitro_files, false);
        } else {
            collect_rom_files(dir, info.nitro_files, true);
        }
        // [MODS] Also scan Stage C per-entry overrides under <mod>/entries/<archive>/...
        collect_entry_files(dir / "entries", info.entry_files);
        set.mods.push_back(std::move(info));
    }

    std::sort(set.mods.begin(), set.mods.end(), [](const ModInfo& a, const ModInfo& b) {
        if (a.priority != b.priority) return a.priority < b.priority;
        return lower_ascii(a.id) < lower_ascii(b.id);
    });
    return set;
}

bool set_mod_enabled(ModInfo& mod, bool enabled) {
    const fs::path ini_path = mod.dir / "mod.ini";
    std::error_code ec;
    const bool had_ini = fs::exists(ini_path, ec);
    if (ec) return false;
    std::vector<std::string> lines;
    bool replaced = false;
    {
        std::ifstream in(ini_path);
        if (had_ini && !in) return false;
        std::string line;
        while (std::getline(in, line)) {
            const std::string t = trim(line);
            const size_t eq = t.find('=');
            if (eq != std::string::npos && !t.empty() && t[0] != '#' && t[0] != ';' && t[0] != '[' &&
                lower_ascii(trim(t.substr(0, eq))) == "enabled") {
                lines.push_back(std::string("enabled=") + (enabled ? "true" : "false"));
                replaced = true;
            } else {
                lines.push_back(line);
            }
        }
    }
    if (!replaced) lines.push_back(std::string("enabled=") + (enabled ? "true" : "false"));
    fs::path tmp = ini_path;
    tmp += ".tmp-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        for (const std::string& l : lines) out << l << '\n';
        out.flush();
        if (!out) {
            out.close();
            fs::remove(tmp, ec);
            return false;
        }
        out.close();
        if (!out) {
            fs::remove(tmp, ec);
            return false;
        }
    }
#ifdef _WIN32
    if (!MoveFileExW(tmp.c_str(), ini_path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        ec = std::error_code(int(GetLastError()), std::system_category());
#else
    fs::rename(tmp, ini_path, ec);
#endif
    if (ec) {
        std::error_code cleanup;
        fs::remove(tmp, cleanup);
        return false;
    }
    mod.enabled = enabled;
    return true;
}

bool apply_mods(std::vector<uint8_t>& rom, ModSet& set, std::string* error_out) {
    set.applied_paths.clear();
    set.unmatched_paths.clear();
    set.hash = 0;
    set.summary = "vanilla";

    if (set.mods.empty()) return true;

    // Resolve Stage A overrides in priority order (later mods overwrite earlier ones for the same file),
    // then layer Stage C per-entry overrides sequentially per archive across mods.
    std::map<std::string, std::vector<uint8_t>> merged_files;
    std::map<std::string, bool> touched_by_mod;
    size_t active_mods = 0;
    size_t entry_patches_applied = 0;

    for (const ModInfo& m : set.mods) {
        if (!m.enabled || (m.nitro_files.empty() && m.entry_files.empty())) continue;
        active_mods++;
        for (const auto& [nitro_path, host_path] : m.nitro_files) {
            std::vector<uint8_t> data;
            if (!read_bytes(host_path, data)) {
                std::string err = "mods: failed to read " + host_path.string();
                std::fprintf(stderr, "%s\n", err.c_str());
                if (error_out) *error_out = err;
                return false;
            }
            merged_files[nitro_path] = std::move(data);
            touched_by_mod[nitro_path] = true;
        }
    }

    // Parse base ROM once if any mod uses Stage C entries/ so we can extract untouched base archives.
    bool has_entries = false;
    for (const ModInfo& m : set.mods) {
        if (!m.enabled) continue;
        if (!m.entry_files.empty()) {
            has_entries = true;
            break;
        }
    }
    std::optional<ntr::Rom> base_rom;
    if (has_entries) {
        try {
            base_rom = ntr::Rom::from_bytes(rom);
        } catch (const std::exception& e) {
            std::string err = std::string("mods: could not parse ROM for entry patches: ") + e.what();
            if (error_out) *error_out = err;
            return false;
        }
    }

    for (const ModInfo& m : set.mods) {
        if (!m.enabled) continue;
        for (const auto& [archive_path, entry_list] : m.entry_files) {
            auto mit = merged_files.find(archive_path);
            if (mit == merged_files.end()) {
                auto nf = base_rom->find_file(archive_path);
                if (!nf) {
                    // Case-insensitive search across NitroFS entries as fallback.
                    std::optional<ntr::NitroFile> found;
                    for (const ntr::NitroFile& cand : base_rom->files()) {
                        if (lower_ascii(cand.path) == archive_path) {
                            found = cand;
                            break;
                        }
                    }
                    nf = found;
                }
                if (!nf) {
                    std::fprintf(stderr, "mods: warning: skipping unknown archive '%s' in %s/entries\n",
                                 archive_path.c_str(), m.id.c_str());
                    set.unmatched_paths.push_back(archive_path);
                    continue;
                }
                const auto span = base_rom->fat_file(nf->id);
                mit = merged_files.emplace(archive_path, std::vector<uint8_t>(span.begin(), span.end())).first;
            }

            std::vector<EntryPatch> epatches;
            epatches.reserve(entry_list.size());
            for (const auto& [rel_path, host_path] : entry_list) {
                std::vector<uint8_t> data;
                if (!read_bytes(host_path, data)) {
                    std::string err = "mods: failed to read " + host_path.string();
                    std::fprintf(stderr, "%s\n", err.c_str());
                    if (error_out) *error_out = err;
                    return false;
                }
                epatches.push_back({rel_path, std::move(data)});
            }

            size_t applied_here = 0;
            std::string perr;
            if (!patch_archive_entries(archive_path, mit->second, epatches, &applied_here, &perr)) {
                std::string err = "mods: failed patching " + archive_path + " from " + m.id + ": " + perr;
                std::fprintf(stderr, "%s\n", err.c_str());
                if (error_out) *error_out = err;
                return false;
            }
            if (applied_here > 0) {
                touched_by_mod[archive_path] = true;
                entry_patches_applied += applied_here;
            }
        }
    }

    if (merged_files.empty()) return true;

    std::vector<ntr::NitroOverride> overrides;
    overrides.reserve(merged_files.size());
    std::unordered_map<std::string, size_t> path_to_idx;
    for (auto& [nitro_path, data] : merged_files) {
        if (!touched_by_mod[nitro_path]) continue;
        path_to_idx[lower_ascii(nitro_path)] = overrides.size();
        overrides.push_back({nitro_path, std::move(data)});
    }

    ntr::NitroPatchResult res;
    if (!ntr::patch_nitrofs(rom, overrides, &res)) {
        std::fprintf(stderr, "mods: %s\n", res.error.c_str());
        if (error_out) *error_out = res.error;
        return false;
    }

    for (const std::string& miss : res.unmatched_paths) {
        std::fprintf(stderr, "mods: warning: ignoring unknown NitroFS path '%s'\n", miss.c_str());
        set.unmatched_paths.push_back(miss);
    }

    set.applied_paths = res.applied_paths;

    if (res.matched > 0) {
        std::vector<std::pair<std::string, std::vector<uint8_t>>> applied_bytes;
        applied_bytes.reserve(res.applied_paths.size());
        for (const std::string& p : res.applied_paths) {
            auto it = path_to_idx.find(lower_ascii(p));
            if (it != path_to_idx.end()) {
                applied_bytes.emplace_back(lower_ascii(p), overrides[it->second].data);
            }
        }
        std::sort(applied_bytes.begin(), applied_bytes.end(),
                  [](const auto& a, const auto& b) { return a.first < b.first; });
        set.hash = compute_effective_hash(applied_bytes);
        set.summary = std::to_string(active_mods) + (active_mods == 1 ? " mod [" : " mods [") +
                      format_hash(set.hash, true) + "]";
        std::fprintf(stderr,
                     "mods: applied %zu file override(s) + %zu entry patch(es) from %zu mod(s) (%zu relocated), "
                     "hash=%s\n",
                     res.matched, entry_patches_applied, active_mods, res.relocated, format_hash(set.hash).c_str());
    }
    return true;
}

}  // namespace kq9e::mods

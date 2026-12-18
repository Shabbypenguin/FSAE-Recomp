#include "setup.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <system_error>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

#include "dsi_swi.hpp"
#include "cia.hpp"
#include "zip_file.hpp"
#include "ntr/recomp.h"
#include "ntr/rom.hpp"
#include "ntr/process.hpp"
#include "rom_region.hpp"
#include "recomp/recomp.hpp"
#include "ui_assets.hpp"
#include "vnand.hpp"
#include "paths.hpp"
#include "i18n.hpp"
#include "i18n_app.hpp"
#ifdef __PROSPERO__
#include "libtcc.h"
#endif

namespace fs = std::filesystem;

namespace kq9e::setup {

namespace {

constexpr uintmax_t kMaxInputFileBytes = 64u * 1024u * 1024u;
std::atomic<uint64_t> g_temp_serial{0};

#ifdef _WIN32
constexpr const char* kModuleName = "kq9e_game.dll";
constexpr const char* kClangName = "clang.exe";
constexpr const char* kLinkerName = "lld-link.exe";
constexpr const char* kElfLinkerName = "ld.lld.exe";
#elif defined(__APPLE__)
constexpr const char* kModuleName = "libkq9e_game.dylib";
constexpr const char* kClangName = "clang";
constexpr const char* kLinkerName = "ld64.lld";
constexpr const char* kElfLinkerName = "ld.lld";
#else
constexpr const char* kModuleName = "libkq9e_game.so";
constexpr const char* kClangName = "clang";
constexpr const char* kLinkerName = "ld.lld";
constexpr const char* kElfLinkerName = "ld.lld";
#endif
constexpr int kManifestFormat = 1;

#ifdef __PROSPERO__
bool write_all(const fs::path& p, const void* data, size_t size);
void tcc_error(void* opaque, const char* message) {
    *static_cast<std::string*>(opaque) = message ? message : "unknown TinyCC error";
}

std::string build_module_memory(const fs::path& gen, const fs::path& include, const fs::path& out_module,
                               const Callbacks& cb, float from, float to) {
    const auto log = [&](const std::string& line) { if (cb.log) cb.log(line); };
    std::string error;
    log("tcc new");
    TCCState* st = tcc_new();
    log("tcc new ok");
    if (!st) return "TinyCC could not create a compiler state.";
    tcc_set_error_func(st, &error, tcc_error);
    log("tcc error_func set");
    auto fail = [&](const std::string& fallback) {
        tcc_delete(st);
        return fallback + (error.empty() ? std::string() : ": " + error);
    };
    int rc = tcc_set_options(st, "-nostdlib -nostdinc -w");
    log("tcc set_options rc=" + std::to_string(rc));
    if (rc < 0) return fail("TinyCC setup failed");
    log("tcc options ok");
    rc = tcc_set_output_type(st, TCC_OUTPUT_MEMORY);
    log("tcc set_output_type rc=" + std::to_string(rc));
    if (rc < 0) return fail("TinyCC setup failed");
    rc = tcc_add_include_path(st, path_to_utf8(gen).c_str());
    log("tcc include gen rc=" + std::to_string(rc));
    if (rc < 0) return fail("TinyCC setup failed");
    rc = tcc_add_include_path(st, path_to_utf8(include).c_str());
    log("tcc include include rc=" + std::to_string(rc));
    if (rc < 0) return fail("TinyCC setup failed");
    rc = tcc_add_symbol(st, "memcpy", reinterpret_cast<const void*>(std::memcpy));
    log("tcc sym memcpy rc=" + std::to_string(rc));
    if (rc < 0) return fail("TinyCC setup failed");
    rc = tcc_add_symbol(st, "memset", reinterpret_cast<const void*>(std::memset));
    log("tcc sym memset rc=" + std::to_string(rc));
    if (rc < 0) return fail("TinyCC setup failed");
    std::vector<fs::path> sources{gen / "func_table.c"};
    for (int i = 0; i < 64; ++i) {
        char name[32];
        std::snprintf(name, sizeof name, "funcs_%03d.c", i);
        sources.push_back(gen / name);
    }
    for (size_t i = 0; i < sources.size(); ++i) {
        if (cb.cancel && *cb.cancel) return fail("cancelled");
        log("tcc compiling " + sources[i].filename().string());
        if (tcc_add_file(st, path_to_utf8(sources[i]).c_str()) < 0)
            return fail("TinyCC failed compiling " + sources[i].filename().string());
        if (cb.progress) {
            char buf[128];
            std::snprintf(buf, sizeof buf, kq9e::tr("Building the game (%d of %d)"), i + 1, 65);
            cb.progress(from + (to - from) * float(i + 1) / float(sources.size()), std::string(buf));
        }
    }
    log("tcc compiled 65/65");
    log("tcc relocate");
    if (tcc_relocate(st) < 0) return fail("TinyCC relocation failed");
    if (!tcc_get_symbol(st, NTR_GAME_LOAD_SYMBOL)) return fail("TinyCC did not produce ntr_game_load");
    tcc_delete(st);
    log("tcc done");
    const char marker[] = "tcc-gen\n";
    if (!write_all(out_module, marker, sizeof(marker) - 1)) return "Cannot write the TinyCC module marker.";
    return {};
}
#endif

using Region = RomRegion;
const Region* region_for_code(const uint8_t* rom, size_t size) {
    return find_rom_region(rom, size);
}

// [ARM7-WIN] Added "arm7.txt" so built-in setup extracts ARM7 seeds and includes them in generator_id().
const char* const kConfigFiles[] = {"functions.txt", "arm7.txt", "labels.txt", "hooks.txt", "regions.txt"};

std::vector<uint8_t> read_all(const fs::path& p) {
    std::error_code ec;
    const uintmax_t size = fs::file_size(p, ec);
    if (ec || size == 0 || size > kMaxInputFileBytes) return {};
    std::ifstream f(p, std::ios::binary);
    if (!f) return {};
    std::vector<uint8_t> data(static_cast<size_t>(size));
    f.read(reinterpret_cast<char*>(data.data()), std::streamsize(data.size()));
    if (!f || f.gcount() != std::streamsize(data.size())) return {};
    return data;
}

fs::path unique_temp_path(const fs::path& p) {
    fs::path tmp = p;
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
#ifdef _WIN32
    const auto pid = GetCurrentProcessId();
#else
    const auto pid = getpid();
#endif
    tmp += ".tmp-" + std::to_string(pid) + "-" + std::to_string(stamp) + "-" +
           std::to_string(g_temp_serial.fetch_add(1));
    return tmp;
}

bool replace_file(const fs::path& from, const fs::path& to, std::error_code& ec) {
#ifdef _WIN32
    if (MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        ec.clear();
        return true;
    }
    ec = std::error_code(int(GetLastError()), std::system_category());
    return false;
#else
    fs::rename(from, to, ec);
    return !ec;
#endif
}

bool write_all(const fs::path& p, const void* data, size_t size) {
    const fs::path tmp = unique_temp_path(p);
    {
        std::ofstream f(tmp, std::ios::binary);
        if (!f) return false;
        f.write(static_cast<const char*>(data), std::streamsize(size));
        f.flush();
        if (!f) {
            f.close();
            std::error_code cleanup;
            fs::remove(tmp, cleanup);
            return false;
        }
        f.close();
        if (!f) {
            std::error_code cleanup;
            fs::remove(tmp, cleanup);
            return false;
        }
    }
    std::error_code ec;
    if (replace_file(tmp, p, ec)) return true;
    fs::remove(tmp, ec);
    return false;
}

std::string hex(const uint8_t* p, size_t n) {
    static const char* d = "0123456789abcdef";
    std::string s;
    for (size_t i = 0; i < n; i++) s += d[p[i] >> 4], s += d[p[i] & 15];
    return s;
}

// What identifies a build: the embedded config, the module header, the ABI and the recompiler revision.
std::string generator_id(const Region& region) {
    std::string blob = std::to_string(kRecompilerRevision) + ":" + std::to_string(NTR_ABI_VERSION) + ":" + region.name;
    for (const char* f : kConfigFiles)
        if (const ui::Asset* a = ui::find_asset(std::string(region.config_dir) + f)) blob.append(reinterpret_cast<const char*>(a->data), a->size);
    if (const ui::Asset* a = ui::find_asset("recomp.h")) blob.append(reinterpret_cast<const char*>(a->data), a->size);
    uint8_t h[20];
    ntr::dsi::sha1(reinterpret_cast<const uint8_t*>(blob.data()), uint32_t(blob.size()), h);
    return hex(h, 8);
}

std::map<std::string, std::string> read_manifest(const fs::path& p) {
    std::map<std::string, std::string> m;
    std::ifstream f(p);
    std::string line;
    while (std::getline(f, line)) {
        if (line.empty() || line[0] == '#') continue;
        auto eq = line.find(" = ");
        if (eq != std::string::npos) m[line.substr(0, eq)] = line.substr(eq + 3);
    }
    return m;
}

// Whether the ARM9i binary is readable (modcrypt already removed): its last 16 bytes are the TWL autoload entry.
bool arm9i_plain(const std::vector<uint8_t>& r) {
    auto rd = [&](size_t o) { return uint32_t(r[o]) | uint32_t(r[o + 1]) << 8 | uint32_t(r[o + 2]) << 16 | uint32_t(r[o + 3]) << 24; };
    const uint32_t off = rd(0x1C0), size = rd(0x1CC);
    if (size < 0x14 || uint64_t(off) + size > r.size()) return false;
    const uint32_t run = rd(off + size - 16), run_size = rd(off + size - 12);
    return run_size + 0x14 == size && run >= 0x02000000 && run < 0x03000000;
}

bool identity_matches(std::vector<uint8_t> rom, const Region& region) {
    if (rom.size() != region.rom_size) return false;
    if (arm9i_plain(rom)) ntr::vnand::modcrypt_decrypt(rom);
    std::fill(rom.begin() + 0x4000, rom.begin() + 0x4800, 0);
    uint8_t hash[20];
    ntr::dsi::sha1(rom.data(), uint32_t(rom.size()), hash);
    return hex(hash, sizeof hash) == region.identity_sha1;
}

std::string build_module(const Toolchain& tc, const fs::path& gen, const fs::path& include, const fs::path& obj_dir,
                         const fs::path& out_module, const Callbacks& cb, float from, float to, ModuleTarget target) {
    std::vector<fs::path> sources;
    for (const auto& e : fs::directory_iterator(gen))
        if (e.path().extension() == ".c") sources.push_back(e.path());
    std::sort(sources.begin(), sources.end());
    if (sources.empty()) return "the recompiler produced no source files";
    fs::create_directories(obj_dir);
    std::vector<std::string> common = {"-c", "-O1", "-w", "-ffreestanding", "-fno-stack-protector", "-nostdlibinc",
                                       "-DNTR_GAME_MODULE=1", "-I" + path_to_utf8(gen), "-I" + path_to_utf8(include)};
#ifdef _WIN32
    if (target == ModuleTarget::ElfPs5) {
        common.insert(common.begin(), "--target=x86_64-unknown-freebsd");
        common.push_back("-fPIC");
        common.push_back("-fvisibility=hidden");
    } else
    common.insert(common.begin(), "--target=x86_64-pc-windows-msvc");
#elif defined(__APPLE__)
    common.push_back("-fPIC");
    common.push_back("-fvisibility=hidden");
#else
    common.insert(common.begin(), "--target=x86_64-unknown-linux-gnu");
    common.push_back("-fPIC");
    common.push_back("-fvisibility=hidden");
#endif
    std::atomic<size_t> next{0}, done{0};
    std::atomic<bool> failed{false};
    std::mutex m;
    std::string error;
    std::vector<fs::path> objects(sources.size());
    const unsigned n = std::max(1u, std::min(std::thread::hardware_concurrency(), unsigned(sources.size())));
    std::vector<std::thread> workers;
    for (unsigned w = 0; w < n; w++)
        workers.emplace_back([&] {
            for (;;) {
                const size_t i = next++;
                if (i >= sources.size() || failed || (cb.cancel && *cb.cancel)) return;
                objects[i] = obj_dir / (sources[i].filename().string() + ".o");
                std::vector<std::string> args = common;
                args.push_back(path_to_utf8(sources[i]));
                args.push_back("-o");
                args.push_back(path_to_utf8(objects[i]));
                const proc::Result r = proc::run(tc.clang, args, cb.cancel);
                if (!r.started || r.exit_code != 0) {
                    std::lock_guard<std::mutex> lock(m);
                    if (!failed.exchange(true)) error = "the compiler failed on " + sources[i].filename().string() + ":\n" + r.output.substr(0, 1500);
                    return;
                }
                const size_t d = ++done;
                if (cb.progress) {
                    char buf[128];
                    std::snprintf(buf, sizeof buf, kq9e::tr("Building the game (%d of %d)"), (int)d, (int)sources.size());
                    cb.progress(from + (to - from) * 0.95f * float(d) / float(sources.size()), std::string(buf));
                }
            }
        });
    for (std::thread& t : workers) t.join();
    if (failed) return error;
    if (cb.cancel && *cb.cancel) return "cancelled";
    if (cb.progress) cb.progress(from + (to - from) * 0.97f, std::string(kq9e::tr("Linking the game")));
    std::vector<std::string> link;
#ifdef _WIN32
    if (target == ModuleTarget::ElfPs5) link = {"-shared", "-o", path_to_utf8(out_module)};
    else
    link = {"/dll", "/noentry", "/nodefaultlib", "/noimplib", "/out:" + path_to_utf8(out_module)};
#elif defined(__APPLE__)
    link = {"-dylib", "-arch", "arm64", "-platform_version", "macos", "11.0", "11.0", "-o", path_to_utf8(out_module)};
#else
    link = {"-shared", "-o", path_to_utf8(out_module)};
#endif
    for (const fs::path& o : objects) link.push_back(path_to_utf8(o));
    const fs::path& linker = target == ModuleTarget::ElfPs5 ? tc.elf_linker : tc.linker;
    const proc::Result r = proc::run(linker, link, cb.cancel);
    if (!r.started || r.exit_code != 0) return "the linker failed:\n" + r.output.substr(0, 1500);
    return {};
}

std::string lower_ext(const fs::path& p) {
    std::string e = p.extension().string();
    std::transform(e.begin(), e.end(), e.begin(), [](unsigned char c){ return (char)std::tolower(c); });
    return e;
}

bool supported_dump(const std::vector<uint8_t>& bytes) {
    std::vector<uint8_t> extracted;
    if (const std::string err = cia_extract_rom(bytes, extracted, kRomRegions[0].rom_size, kRomRegions[1].rom_size); !err.empty()) return false;
    const RomRegion* r = region_for_code(extracted.data(), extracted.size());
    if (!r) return false;
    return identity_matches(extracted, *r);
}

std::vector<uint8_t> read_rom_source(const fs::path& rom_source, std::string& error) {
    error.clear();
    std::string ext = lower_ext(rom_source);
    if (ext == ".zip") {
        std::error_code ec;
        auto sz = fs::file_size(rom_source, ec);
        if (!ec && sz > 64u * 1024u * 1024u) { error = "ZIP archive too large."; return {}; }
    }
    std::vector<uint8_t> data = read_all(rom_source);
    if (data.empty()) { error = "Cannot read " + path_to_utf8(rom_source) + "."; return {}; }
    if (ext != ".zip") return data;
    std::vector<kq9e::ZipEntry> entries;
    if (const std::string zerr = kq9e::zip_extract_all(data, entries); !zerr.empty()) { error = zerr; return {}; }
    std::vector<size_t> cands;
    for (size_t i = 0; i < entries.size(); ++i) {
        if (entries[i].is_dir) continue;
        std::string e = lower_ext(fs::path(entries[i].name));
        if (e != ".nds" && e != ".srl" && e != ".dsi" && e != ".cia") continue;
        std::string base = fs::path(entries[i].name).filename().string();
        if (base.empty() || base[0] == '.') continue;
        if (entries[i].name.find("__MACOSX") != std::string::npos) continue;
        cands.push_back(i);
    }
    if (cands.empty()) { error = "No supported Four Swords Anniversary Edition dump found in " + path_to_utf8(rom_source) + "."; return {}; }
    size_t chosen = cands[0];
    if (cands.size() > 1) {
        bool found = false;
        for (size_t idx : cands) {
            if (supported_dump(entries[idx].data)) { chosen = idx; found = true; break; }
        }
        if (!found) { error = "No supported Four Swords Anniversary Edition dump found in " + path_to_utf8(rom_source) + "."; return {}; }
    }
    return entries[chosen].data;
}

}  // namespace

Toolchain find_toolchain(const fs::path& base) {
    Toolchain tc;
    std::error_code ec;
    const fs::path root = fs::weakly_canonical(base, ec);
    if (ec || !root.is_absolute()) {
        tc.error = "The application folder could not be resolved.";
        return tc;
    }
    const fs::path bin = fs::weakly_canonical(root / "toolchain" / "bin", ec);
    const fs::path relative = bin.lexically_relative(root);
    if (ec || relative.empty() || *relative.begin() == "..") {
        tc.error = "The bundled compiler folder is not inside the application folder.";
        return tc;
    }
    if (fs::exists(bin / kClangName, ec) && fs::exists(bin / kLinkerName, ec)) {
        tc.clang = bin / kClangName;
        tc.linker = bin / kLinkerName;
        tc.elf_linker = bin / kElfLinkerName;
        return tc;
    }
#ifdef _WIN32
    tc.error = "The bundled compiler is missing. Reinstall the application with its toolchain, then try again.";
#else
    tc.error = "No C compiler was found. Install clang and lld (for example: sudo apt install clang lld), then try again.";
#endif
    return tc;
}

RomInfo inspect_rom(const std::filesystem::path& rom_source) {
    RomInfo info;
    std::string rerr;
    std::vector<uint8_t> rom = read_rom_source(rom_source, rerr);
    if (rom.empty()) {
        info.error = rerr.empty() ? ("Cannot read " + path_to_utf8(rom_source) + ".") : rerr;
        return info;
    }
    std::vector<uint8_t> extracted;
    if (const std::string err = cia_extract_rom(rom, extracted, kRomRegions[0].rom_size, kRomRegions[1].rom_size); !err.empty()) {
        info.error = err;
        return info;
    }
    rom.swap(extracted);
    const RomRegion* region = region_for_code(rom.data(), rom.size());
    if (!region) {
        info.error = "Use a supported Four Swords Anniversary Edition dump: USA (KQ9E) or Europe (KQ9V). A .zip containing the dump is supported; extract .7z and other archives first. CIA files are supported.";
        return info;
    }
    info.was_plain = arm9i_plain(rom);
    if (info.was_plain) ntr::vnand::modcrypt_decrypt(rom);
    if (!identity_matches(rom, *region)) {
        info.error = "This " + std::string(region->name) + " dump doesn't match the known good dump (it may be damaged or modified).";
        return info;
    }
    info.ok = true;
    info.region = region;
    std::vector<uint8_t> plain = rom;
    ntr::vnand::modcrypt_decrypt(plain);
    info.plain_sha1 = ntr::to_hex(ntr::sha1({plain.data(), plain.size()}));
    return info;
}

Status check(const fs::path& base) {
    Status s;
    const fs::path dir = base / "game";
    const auto m = read_manifest(dir / "manifest.ini");
    auto get = [&](const char* k) {
        auto it = m.find(k);
        return it == m.end() ? std::string() : it->second;
    };
    std::error_code ec;
    s.rom_kept = fs::is_regular_file(dir / "rom.nds", ec);
    if (m.empty()) {
        s.reason = "The game has not been set up yet.";
        return s;
    }
    std::vector<uint8_t> rom = s.rom_kept ? read_all(dir / "rom.nds") : std::vector<uint8_t>{};
    const Region* region = rom.empty() ? nullptr : region_for_code(rom.data(), rom.size());
    if (!region || rom.size() != region->rom_size || !identity_matches(rom, *region) || get("region") != region->name ||
        get("format") != std::to_string(kManifestFormat) || get("generator") != generator_id(*region) ||
        get("abi") != std::to_string(NTR_ABI_VERSION)) {
        s.reason = "This version builds the game differently, so it has to be set up again.";
        return s;
    }
    std::vector<uint8_t> plain = rom;
    ntr::vnand::modcrypt_decrypt(plain);
    const std::string plain_sha1 = ntr::to_hex(ntr::sha1(plain));
    if (get("rom_plain_sha1") != plain_sha1) {
        s.reason = "The game module was built from a different ROM; run setup again.";
        return s;
    }
    s.rom_plain_sha1 = plain_sha1;
    s.region = region->name;
    s.rom = dir / "rom.nds";
    s.module = dir / kModuleName;
    if (!fs::is_regular_file(s.rom, ec) || !fs::is_regular_file(s.module, ec)) {
        s.reason = "Some of the game's files are missing, so it has to be set up again.";
        return s;
    }
    s.ready = true;
    return s;
}

std::string run(const fs::path& install_dir, const fs::path& data_dir, const fs::path& rom_source, const Callbacks& cb, ModuleTarget target) {
    const fs::path dir = target == ModuleTarget::ElfPs5 ? data_dir / "ps5" / "game" : data_dir / "game";
    const char* module_name = target == ModuleTarget::ElfPs5 ? "kq9e_game.elf" : kModuleName;
    const fs::path work = dir / "work";
    std::error_code ec;
    auto progress = [&](float f, const std::string& s) {
        if (cb.progress) cb.progress(f, s);
    };
    auto log = [&](const std::string& s) {
        if (cb.log) cb.log(s);
    };
    try {
        fs::create_directories(dir);
#ifndef __PROSPERO__
        const Toolchain tc = find_toolchain(install_dir);
        if (!tc.error.empty()) return tc.error;
        if (target == ModuleTarget::ElfPs5 && !fs::is_regular_file(tc.elf_linker))
            return "The bundled ELF linker is missing. Reinstall with a package containing ld.lld, then try again.";
        log("compiler: " + path_to_utf8(tc.clang));
#endif

        // 1. The ROM: check it, and normalise it to the console's form (modcrypt on) for the runtime copy.
        progress(0.0f, std::string(kq9e::tr("Checking your ROM")));
        const fs::path src = rom_source.empty() ? dir / "rom.nds" : rom_source;
        std::string rerr;
        std::vector<uint8_t> rom = read_rom_source(src, rerr);
        if (rom.empty()) return rerr.empty() ? ("Cannot read " + path_to_utf8(src) + ".") : rerr;
        std::vector<uint8_t> extracted;
        if (const std::string err = cia_extract_rom(rom, extracted, kRomRegions[0].rom_size, kRomRegions[1].rom_size); !err.empty()) return err;
        rom.swap(extracted);
        const Region* region = region_for_code(rom.data(), rom.size());
        if (!region)
            return "Use a supported Four Swords Anniversary Edition dump: USA (KQ9E) or Europe (KQ9V). A .zip containing the dump is supported; extract .7z and other archives first. CIA files are supported.";
        if (cb.region) cb.region(region->game_code);
        const bool was_plain = arm9i_plain(rom);
        if (was_plain) ntr::vnand::modcrypt_decrypt(rom);  // CTR: the same operation encrypts again
        if (!identity_matches(rom, *region))
            return "This " + std::string(region->name) + " dump doesn't match the known good dump (it may be damaged or modified).";
        log(std::string("rom ok") + (was_plain ? " (modcrypt was already removed)" : ""));
        fs::remove(dir / "manifest.ini", ec);
        if (!write_all(dir / "rom.nds", rom.data(), rom.size())) return "Cannot write the ROM copy into " + path_to_utf8(dir) + ".";
        if (cb.cancel && *cb.cancel) return "cancelled";

        // 2. Work area: config and header from inside the program, and a readable copy for the recompiler.
#ifndef __PROSPERO__
        fs::remove_all(work, ec);
#endif
        const fs::path config = work / "config", gen = work / "gen", include = work / "include", obj = work / "obj";
        fs::create_directories(config);
        fs::create_directories(gen);
        fs::create_directories(include / "ntr");
        for (const char* f : kConfigFiles) {
            const ui::Asset* a = ui::find_asset(std::string(region->config_dir) + f);
            if (!a || !write_all(config / f, a->data, a->size)) return std::string("This program lacks its file ") + f + ".";
        }
        const ui::Asset* header = ui::find_asset("recomp.h");
        if (!header || !write_all(include / "ntr" / "recomp.h", header->data, header->size)) return "This program lacks its recomp.h.";
#ifdef __PROSPERO__
        const char* tcc_headers[] = {"stdint.h", "stddef.h", "stdarg.h", "stdbool.h", "float.h", "stdalign.h",
                                     "stdnoreturn.h", "stdatomic.h", "tgmath.h", "varargs.h", "tccdefs.h"};
        for (const char* name : tcc_headers) {
            const ui::Asset* asset = ui::find_asset(std::string("tcc/") + name);
            if (!asset) return std::string("This program lacks its TinyCC header tcc/") + name + ".";
            if (!write_all(include / name, asset->data, asset->size))
                return std::string("Cannot write TinyCC header ") + name + ".";
        }
#endif
        std::vector<uint8_t> plain = rom;
        ntr::vnand::modcrypt_decrypt(plain);
        const std::string plain_sha1 = ntr::to_hex(ntr::sha1(plain));
        if (!write_all(work / "rom_plain.nds", plain.data(), plain.size())) return "Cannot write the work files.";
        plain.clear();
        plain.shrink_to_fit();

        // 3. Recompile.
        progress(0.08f, std::string(kq9e::tr("Translating the game")));
        {
            ntr::Rom r = ntr::Rom::open(work / "rom_plain.nds");
            // [ARM7-WIN] Load ARM7 modules when arm7.txt is present (matches recompiler/src/main.cpp; otherwise
            // hooks.txt's arm7 hooks fail with "unknown module arm7" and ARM7 code is omitted).
            const bool arm7 = fs::exists(config / "arm7.txt");
            recomp::Program program = recomp::load_program(r, arm7);
            recomp::load_regions(program, config);
            program.config = recomp::load_config(program, config);
            progress(0.12f, std::string(kq9e::tr("Analysing the game")));
            recomp::Analysis analysis = recomp::analyze(program);
            progress(0.22f, std::string(kq9e::tr("Writing the game's code")));
            recomp::EmitOptions emit_options;
            emit_options.rom_sha1 = plain_sha1;
            emit_options.config_id = config.filename().string();
            emit_options.progress = [](void* ctx, const char* stage, size_t index, size_t total) {
                const Callbacks* cb = static_cast<const Callbacks*>(ctx);
                if (cb && cb->log) cb->log(std::string("[emit] ") + (stage ? stage : "") + " " +
                                           std::to_string(index) + "/" + std::to_string(total));
            };
            emit_options.progress_ctx = const_cast<void*>(static_cast<const void*>(&cb));
            const recomp::EmitStats stats = recomp::emit_c(program, analysis, gen, emit_options);
            log("recompiled " + std::to_string(stats.functions) + " functions (" + std::to_string(stats.instructions) + " instructions)");
        }
        fs::remove(work / "rom_plain.nds", ec);
        if (cb.cancel && *cb.cancel) return "cancelled";

        // 4. Build the module next to the old one, then swap.
        const fs::path module = dir / module_name, fresh = work / module_name;
#ifdef __PROSPERO__
        const std::string err = build_module_memory(gen, include, fresh, cb, 0.26f, 0.98f);
#else
        const std::string err = build_module(tc, gen, include, obj, fresh, cb, 0.26f, 0.98f, target);
#endif
        if (!err.empty()) return err;
        if (!replace_file(fresh, module, ec)) return "Cannot put the built game in place: " + ec.message();

        // 5. Record it.
        progress(0.99f, std::string(kq9e::tr("Finishing")));
        std::ostringstream m;
        m << "# Written by setup. Delete this file to run setup again.\nformat = " << kManifestFormat
          << "\ngenerator = " << generator_id(*region) << "\nregion = " << region->name
          << "\nabi = " << NTR_ABI_VERSION << "\nrom_plain_sha1 = " << plain_sha1
          << "\nrom = rom.nds\nmodule = " << module_name << "\n";
        const std::string text = m.str();
        if (!write_all(dir / "manifest.ini", text.data(), text.size())) return "Cannot write the manifest.";
        const char* keep_work = std::getenv("KQ9E_SETUP_KEEP_WORK");
#ifndef __PROSPERO__
        if (!keep_work || !*keep_work || std::strcmp(keep_work, "0") == 0) fs::remove_all(work, ec);
#endif
        progress(1.0f, std::string(kq9e::tr("Done")));
        return {};
    } catch (const std::exception& e) {
        return std::string("Setup failed: ") + e.what();
    }
}

}  // namespace kq9e::setup

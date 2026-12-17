#include "module_loader.hpp"

#include <cstdio>
#include <filesystem>
#include <cstring>
#include <string>
#include <vector>

#include "kq9e_hooks.hpp"
#include "ntr/recomp.h"
#include "paths.hpp"

#ifdef __PROSPERO__
#include "libtcc.h"
#elif defined(_WIN32)
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace kq9e {

namespace {
#ifdef __PROSPERO__
void tcc_error(void* opaque, const char* message) {
    *static_cast<std::string*>(opaque) = message ? message : "unknown TinyCC error";
}
#endif
bool trusted_module_path(const std::filesystem::path& path, const std::filesystem::path& root) {
    if (!path.is_absolute() || !root.is_absolute()) return false;
#ifdef __PROSPERO__
    auto norm = [](std::filesystem::path p) {
        p = p.lexically_normal();
        if (p.filename().empty()) p = p.parent_path();
        return p;
    };
    const auto norm_root = norm(root);
    const auto norm_module = norm(path);
    const auto relative = norm_module.lexically_relative(norm_root);
#else
    std::error_code ec;
    const auto canonical_root = std::filesystem::canonical(root, ec);
    if (ec) return false;
    const auto canonical_module = std::filesystem::canonical(path, ec);
    if (ec) return false;
    const auto relative = canonical_module.lexically_relative(canonical_root);
#endif
    if (relative.empty() || relative == ".") return false;
    for (const auto& part : relative)
        if (part == "..") return false;
    return true;
}

bool initialize_game(NtrGameLoadFn entry, ntr::GameCode& code) {
    if (!entry) return false;
    NtrHostApi api;
    ntr_fill_host_api(&api);
    api.find_hook = [](const char* name) -> void* {
        void* h = kq9e::find_hook(name);
        if (!h) std::fprintf(stderr, "missing hook %s\n", name);
        return h;
    };
    const NtrGameInfo* info = entry(&api);
    if (!info || info->abi != NTR_ABI_VERSION) return false;
    code = {info->functions, info->function_count, info->overlays, info->overlay_count,
            info->rom_sha1, info->config_id};
    return true;
}
}  // namespace

bool load_module(const std::filesystem::path& path, const std::filesystem::path& trusted_root,
                 ntr::GameCode& code, const char* game_code) {
    if (!trusted_module_path(path, trusted_root)) return false;
    set_game_code(game_code);
#ifdef __PROSPERO__
    static std::vector<TCCState*> states;
    const auto gen = path.parent_path() / "work" / "gen";
    const auto include = path.parent_path() / "work" / "include";
    std::string error;
    TCCState* st = tcc_new();
    if (!st) { std::fprintf(stderr, "TinyCC could not create a compiler state\n"); return false; }
    tcc_set_error_func(st, &error, tcc_error);
    auto fail = [&](const char* where) {
        std::fprintf(stderr, "%s%s%s\n", where, error.empty() ? "" : ": ", error.c_str());
        tcc_delete(st);
        return false;
    };
    if (tcc_set_options(st, "-nostdlib -nostdinc -w") < 0) return fail("TinyCC setup failed");
    if (tcc_set_output_type(st, TCC_OUTPUT_MEMORY) < 0) return fail("TinyCC setup failed");
    if (tcc_add_include_path(st, path_to_utf8(gen).c_str()) < 0) return fail("TinyCC setup failed");
    if (tcc_add_include_path(st, path_to_utf8(include).c_str()) < 0) return fail("TinyCC setup failed");
    if (tcc_add_symbol(st, "memcpy", reinterpret_cast<const void*>(std::memcpy)) < 0) return fail("TinyCC setup failed");
    if (tcc_add_symbol(st, "memset", reinterpret_cast<const void*>(std::memset)) < 0) return fail("TinyCC setup failed");
    std::vector<std::filesystem::path> sources{gen / "func_table.c"};
    for (int i = 0; i < 64; ++i) {
        char name[32];
        std::snprintf(name, sizeof name, "funcs_%03d.c", i);
        sources.push_back(gen / name);
    }
    for (const auto& source : sources)
        if (tcc_add_file(st, path_to_utf8(source).c_str()) < 0) return fail("TinyCC compile failed");
    if (tcc_relocate(st) < 0) return fail("TinyCC relocation failed");
    auto entry = reinterpret_cast<NtrGameLoadFn>(tcc_get_symbol(st, NTR_GAME_LOAD_SYMBOL));
    if (!entry) return fail("TinyCC did not produce ntr_game_load");
    states.push_back(st);
    return initialize_game(entry, code);
#elif defined(_WIN32)
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    HMODULE lib = LoadLibraryExW(path.c_str(), nullptr,
                                 LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    auto entry = lib ? reinterpret_cast<NtrGameLoadFn>(reinterpret_cast<void*>(GetProcAddress(lib, NTR_GAME_LOAD_SYMBOL))) : nullptr;
#else
    void* lib = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!lib) std::fprintf(stderr, "%s\n", dlerror());
    auto entry = lib ? reinterpret_cast<NtrGameLoadFn>(dlsym(lib, NTR_GAME_LOAD_SYMBOL)) : nullptr;
#endif
    return initialize_game(entry, code);
}

bool load_module(const std::string& utf8_path, ntr::GameCode& code, const char* game_code) {
    std::error_code ec;
    const auto path = std::filesystem::absolute(path_from_utf8(utf8_path), ec);
    if (ec) return false;
    return load_module(path, path.parent_path(), code, game_code);
}


}  // namespace kq9e

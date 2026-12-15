#include "module_loader.hpp"

#include <cstdio>
#include <filesystem>

#include "kq9e_hooks.hpp"
#include "ntr/recomp.h"
#include "paths.hpp"

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace kq9e {

namespace {
bool trusted_module_path(const std::filesystem::path& path, const std::filesystem::path& root) {
    if (!path.is_absolute() || !root.is_absolute()) return false;
    std::error_code ec;
    const auto canonical_root = std::filesystem::canonical(root, ec);
    if (ec) return false;
    const auto canonical_module = std::filesystem::canonical(path, ec);
    if (ec) return false;
    const auto relative = canonical_module.lexically_relative(canonical_root);
    if (relative.empty() || relative == ".") return false;
    for (const auto& part : relative)
        if (part == "..") return false;
    return true;
}
}  // namespace

bool load_module(const std::filesystem::path& path, const std::filesystem::path& trusted_root,
                 ntr::GameCode& code, const char* game_code) {
    if (!trusted_module_path(path, trusted_root)) return false;
    set_game_code(game_code);
#ifdef _WIN32
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    HMODULE lib = LoadLibraryExW(path.c_str(), nullptr,
                                 LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    auto entry = lib ? reinterpret_cast<NtrGameLoadFn>(reinterpret_cast<void*>(GetProcAddress(lib, NTR_GAME_LOAD_SYMBOL))) : nullptr;
#else
    void* lib = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!lib) std::fprintf(stderr, "%s\n", dlerror());
    auto entry = lib ? reinterpret_cast<NtrGameLoadFn>(dlsym(lib, NTR_GAME_LOAD_SYMBOL)) : nullptr;
#endif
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

bool load_module(const std::string& utf8_path, ntr::GameCode& code, const char* game_code) {
    std::error_code ec;
    const auto path = std::filesystem::absolute(path_from_utf8(utf8_path), ec);
    if (ec) return false;
    return load_module(path, path.parent_path(), code, game_code);
}


}  // namespace kq9e

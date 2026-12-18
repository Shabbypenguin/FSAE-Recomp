#include "paths.hpp"

#include <cstdlib>

namespace kq9e {

AppPaths app_paths(const std::filesystem::path& base) {
#ifdef _WIN32
    const char* module_name = "kq9e_game.dll";
#elif defined(__APPLE__)
    const char* module_name = "libkq9e_game.dylib";
#else
    const char* module_name = "libkq9e_game.so";
#endif
    AppPaths p;
    p.module = base / "game" / module_name;
    p.rom = base / "game" / "rom.nds";
    p.save = base / "saves" / "kq9e.sav";
    p.settings = base / "settings.ini";
    return p;
}

std::filesystem::path resolve_data_dir(const std::filesystem::path& install_base,
                                       const std::filesystem::path* cli_data,
                                       const std::string& env_value) {
    std::filesystem::path base;
    if (cli_data && !cli_data->empty()) base = *cli_data;
    else if (!env_value.empty()) base = path_from_utf8(env_value);
    else if (std::getenv("APPIMAGE")) {
        const char* xdg = std::getenv("XDG_DATA_HOME");
        if (xdg && *xdg) base = path_from_utf8(xdg) / "FourSwordsRecomp";
        else {
            const char* home = std::getenv("HOME");
            if (home && *home) base = path_from_utf8(home) / ".local" / "share" / "FourSwordsRecomp";
            else base = install_base;
        }
        if (base == install_base) return install_base;
    } else return install_base;
    std::error_code ec;
    auto abs = std::filesystem::absolute(base, ec);
    if (ec) return base;
    return abs;
}

}  // namespace kq9e

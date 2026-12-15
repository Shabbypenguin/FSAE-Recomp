#include "paths.hpp"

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

}  // namespace kq9e

#pragma once
#include <filesystem>
#include <string>

#include "ntr/runtime.hpp"

namespace kq9e {

// Loads the recompiled game (kq9e_game.dll / libkq9e_game.so) and wires its hooks; false with a message on stderr.
bool load_module(const std::filesystem::path& path, const std::filesystem::path& trusted_root,
                 ntr::GameCode& code, const char* game_code);
bool load_module(const std::string& utf8_path, ntr::GameCode& code, const char* game_code);

}  // namespace kq9e

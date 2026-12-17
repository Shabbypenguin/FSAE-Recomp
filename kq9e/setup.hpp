// Setup: turns the player's ROM into the game. The release carries no game code: setup checks the ROM, keeps a copy of it
// next to the program, recompiles it to C and builds that with a C compiler into game/kq9e_game.dll (.so), recording what
// it did in game/manifest.ini. Launches after that only read the manifest.
#pragma once

#include <atomic>
#include <filesystem>
#include <functional>
#include <string>

#include "rom_region.hpp"

namespace kq9e::setup {

enum class ModuleTarget { Native, ElfPs5 };

// Bump when the recompiler's output changes in a way its inputs (config files, recomp.h, ABI) do not show.
constexpr int kRecompilerRevision = 1;

struct Status {
    bool ready = false;
    std::string reason;                  // why not ready
    std::string rom_plain_sha1;
    std::string region;
    std::filesystem::path rom, module;   // when ready
    bool rom_kept = false;               // a checked copy of the ROM is already there: run("") rebuilds from it
};
// base is the data folder.
Status check(const std::filesystem::path& base);

struct Toolchain {
    std::filesystem::path clang, linker, elf_linker;
    std::string error;
};
// <program folder>/toolchain/bin, else an installed LLVM (PATH, C:/Program Files/LLVM/bin). base is the program/install folder.
Toolchain find_toolchain(const std::filesystem::path& base);

struct RomInfo {
    bool ok = false;
    std::string error;
    const RomRegion* region = nullptr;  // points into kRomRegions on success
    bool was_plain = false;              // the dump already had modcrypt removed
    std::string plain_sha1;
};
// Fast validation only (read, CIA extract, size/game-code/identity check). No toolchain, no build.
RomInfo inspect_rom(const std::filesystem::path& rom_source);

struct Callbacks {
    std::function<void(float, const std::string&)> progress;  // 0..1 and the current step
    std::function<void(const std::string&)> log;
    std::function<void(const std::string&)> region;             // game code once the dump is identified
    const std::atomic<bool>* cancel = nullptr;
};
// Sets the game up from `rom_source` (empty: rebuild from the kept copy). Returns an error text, or empty on success.
// install_dir is the program/install folder (toolchain lives there); data_dir is the writable root.
std::string run(const std::filesystem::path& install_dir, const std::filesystem::path& data_dir,
                const std::filesystem::path& rom_source, const Callbacks& cb,
                ModuleTarget target = ModuleTarget::Native);

}  // namespace kq9e::setup

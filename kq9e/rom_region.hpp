#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace kq9e {

struct RomRegion {
    const char* game_code;
    const char* name;
    size_t rom_size;
    const char* identity_sha1;
    const char* config_dir;
};

inline constexpr RomRegion kRomRegions[] = {
    {"KQ9E", "USA", 14496768, "8d77ab26c662a587d7cdebeffea4f512539ee0d6", "kq9e/"},
    {"KQ9V", "Europe", 14848000, "aca4b2fd6fd8b212ab7bc29703b138206dea4600", "kq9e/eu/"},
};

inline const RomRegion* find_rom_region(const uint8_t* rom, size_t size) {
    if (!rom || size < 0x10) return nullptr;
    for (const RomRegion& region : kRomRegions)
        if (std::memcmp(rom + 0x0c, region.game_code, 4) == 0)
            return size == region.rom_size ? &region : nullptr;
    return nullptr;
}

}  // namespace kq9e

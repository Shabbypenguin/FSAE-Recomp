// [MODS] NitroFS runtime file replacement and TWL HMAC digest recomputation for mods.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace ntr {

struct NitroOverride {
    std::string path;  // NitroFS path, e.g. "us.kmsg" or "subdir/file.bin"
    std::vector<uint8_t> data;
};

struct NitroPatchResult {
    size_t matched = 0;
    size_t relocated = 0;
    std::vector<std::string> applied_paths;
    std::vector<std::string> unmatched_paths;
    std::string error;
};

// Patches NitroFS files inside an in-memory NTR or TWL/DSiWare ROM image.
// For DSi/TWL ROMs with sector/block digest tables, derives the 64-byte HMAC key
// dynamically from the ROM image itself and updates FAT, relocated offsets, TWL digest
// tables, master HMAC, and header CRC-16.
bool patch_nitrofs(std::vector<uint8_t>& rom, const std::vector<NitroOverride>& overrides,
                   NitroPatchResult* result = nullptr);

}  // namespace ntr

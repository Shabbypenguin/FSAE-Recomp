// [MODS] Stage C per-entry archive merger for KMSG, NARC/BLZ, LZ11 offset tables, and zeldat/zelmap.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace kq9e::mods {

struct EntryPatch {
    std::string rel_path;  // relative path inside entries/<archive_name>/
    std::vector<uint8_t> data;
};

// Patches individual entries inside `archive_bytes` (in-place) according to the format of `nitro_path`
// (KMSG JSON patches, NARC/BLZ entries, LZ11 offset-table entries, or zeldat/zelmap chunk slots).
bool patch_archive_entries(const std::string& nitro_path, std::vector<uint8_t>& archive_bytes,
                           const std::vector<EntryPatch>& patches, size_t* applied_count = nullptr,
                           std::string* error_out = nullptr);

}  // namespace kq9e::mods

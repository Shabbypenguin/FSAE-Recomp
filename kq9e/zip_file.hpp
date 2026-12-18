#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace kq9e {

struct ZipEntry {
    std::string name;
    std::vector<uint8_t> data;
    bool is_dir = false;
};

// Extracts every entry of a (non-encrypted, single-disk) ZIP archive.
// Returns an empty string on success and fills `out`; otherwise returns a
// one-line error message. Plain stored (method 0) and deflate (method 8)
// entries are supported; other methods and encrypted entries are rejected.
std::string zip_extract_all(const std::vector<uint8_t>& archive,
                            std::vector<ZipEntry>& out);

}  // namespace kq9e
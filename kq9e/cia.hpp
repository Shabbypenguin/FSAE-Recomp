#pragma once

#include <cstdint>
#include <cstddef>
#include <string>
#include <vector>

namespace kq9e {

// Extracts a supported unencrypted CIA content. Non-CIA input is passed through.
std::string cia_extract_rom(const std::vector<uint8_t>& file, std::vector<uint8_t>& rom_out,
                            size_t min_rom_size = 1, size_t max_rom_size = 64u * 1024u * 1024u);

}  // namespace kq9e

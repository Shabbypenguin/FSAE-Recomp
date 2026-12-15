// DSi BIOS SWIs that FreeBIOS's DSi images don't implement (see dsi_swi.cpp).
#pragma once
#include <cstdint>

namespace ntr::dsi {

struct Mem {
    void* ctx;
    uint8_t (*read8)(void* ctx, uint32_t addr);
    void (*write8)(void* ctx, uint32_t addr, uint8_t value);
};

// SWIs 0x20-0x28 (RSA, SHA-1). r = r0..r3 in/out. Returns false for other numbers.
bool crypto_swi(const Mem& mem, uint32_t num, uint32_t* r);
// ARM7 SWI 0x1B as the DSi BIOS does it.
bool pitch_table_arm7(uint32_t* r);
void sha1(const uint8_t* p, uint32_t n, uint8_t out[20]);

}  // namespace ntr::dsi

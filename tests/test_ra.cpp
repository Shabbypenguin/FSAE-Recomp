#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "ra.hpp"

#include "rl_achievements.h"
#include "rl_retroachievements.h"
#include "rc_consoles.h"
#include "rc_hash.h"

// Stubs for the HTTP adapter (provided by kq9e/ra.cpp in the app); the test does not exercise HTTP.
extern "C" int rl__ra_http_builtin_usable(void) { return 1; }
extern "C" void rl__ra_http_builtin(const char* url, const char* post_data, const char* content_type,
                                    const char* user_agent, void (*done)(void*, int, const char*, size_t),
                                    void* token, void* ud) {
    (void)url; (void)post_data; (void)content_type; (void)user_agent; (void)ud;
    if (done) done(token, -1, nullptr, 0);
}

int main() {
    if (rl_ra_available() != 1) {
        std::fprintf(stderr, "rl_ra_available() != 1\n");
        return 1;
    }

    const size_t buf_size = 0x200 + 0x40 + 0x40 + 0xA00;
    std::vector<uint8_t> buf(buf_size);
    for (size_t i = 0; i < buf_size; i++) buf[i] = static_cast<uint8_t>((i * 37 + 13) & 0xFF);

    // NDS header fields (little-endian).
    auto put32 = [&](size_t off, uint32_t v) {
        buf[off + 0] = v & 0xFF;
        buf[off + 1] = (v >> 8) & 0xFF;
        buf[off + 2] = (v >> 16) & 0xFF;
        buf[off + 3] = (v >> 24) & 0xFF;
    };
    put32(0x20, 0x00000200);  // arm9 address
    put32(0x2C, 0x00000040);  // arm9 size
    put32(0x30, 0x00000240);  // arm7 address
    put32(0x3C, 0x00000040);  // arm7 size
    put32(0x68, 0x00000280);  // icon address

    char hash[33] = {0};
    int ok = rc_hash_generate_from_buffer(hash, RC_CONSOLE_NINTENDO_DS, buf.data(), buf.size());
    if (!ok) {
        std::fprintf(stderr, "rc_hash_generate_from_buffer failed\n");
        return 2;
    }

    const char* expected = "5790e0ca0dc4c0dfed7ee8fb20c9752a";
    if (std::strcmp(hash, expected) != 0) {
        std::fprintf(stderr, "hash mismatch: got %s expected %s\n", hash, expected);
        return 3;
    }
    // Address mapping checks.
    {
        uint32_t real, avail;
        // 0 -> 0x02000000
        if (!kq9e::ra::map_logical_address(0x00000000u, real, avail) || real != 0x02000000u) { std::fprintf(stderr, "map 0 failed\n"); return 4; }
        // 0x00FFFFFF -> 0x02FFFFFF avail 1
        if (!kq9e::ra::map_logical_address(0x00FFFFFFu, real, avail) || real != 0x02FFFFFFu || avail != 1) { std::fprintf(stderr, "map end main failed\n"); return 5; }
        // 0x01000000 -> 0x0E000000
        if (!kq9e::ra::map_logical_address(0x01000000u, real, avail) || real != 0x0E000000u) { std::fprintf(stderr, "map dtcm start failed\n"); return 6; }
        // 0x01003FFF -> 0x0E003FFF avail 1
        if (!kq9e::ra::map_logical_address(0x01003FFFu, real, avail) || real != 0x0E003FFFu || avail != 1) { std::fprintf(stderr, "map dtcm end failed\n"); return 7; }
        // 0x01004000 -> false
        if (kq9e::ra::map_logical_address(0x01004000u, real, avail)) { std::fprintf(stderr, "map oob dtcm should fail\n"); return 8; }
    }
    std::printf("ra: available=1 hash=%s OK\n", hash);
    return 0;
}
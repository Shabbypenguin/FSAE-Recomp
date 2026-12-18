#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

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
    std::printf("ra: available=1 hash=%s OK\n", hash);
    return 0;
}
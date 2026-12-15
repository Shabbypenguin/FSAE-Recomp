// ROM-free unit tests for ntr::Aes (DSi AES-CTR mode and 4-slot key model).
// Uses only published NIST SP 800-38A CTR test vectors and synthetic data — zero game data.
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "dsi_aes.hpp"

namespace {

int g_fail = 0;

#define AES_CHECK(cond)                                                                      \
    do {                                                                                     \
        if (!(cond)) {                                                                       \
            std::fprintf(stderr, "test_dsi_aes:%d: CHECK failed: %s\n", __LINE__, #cond);    \
            ++g_fail;                                                                        \
        }                                                                                    \
    } while (0)

void test_nist_ctr_vector() {
    // NIST SP 800-38A F.5.1 CTR-AES128.Encrypt (published standard vector).
    const std::array<uint8_t, 16> key = {
        0x2b, 0x7e, 0x15, 0x16, 0x28, 0xae, 0xd2, 0xa6,
        0xab, 0xf7, 0x15, 0x88, 0x09, 0xcf, 0x4f, 0x3c
    };
    const std::array<uint8_t, 16> init_ctr = {
        0xf0, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7,
        0xf8, 0xf9, 0xfa, 0xfb, 0xfc, 0xfd, 0xfe, 0xff
    };
    const uint8_t pt[64] = {
        0x6b, 0xc1, 0xbe, 0xe2, 0x2e, 0x40, 0x9f, 0x96, 0xe9, 0x3d, 0x7e, 0x11, 0x73, 0x93, 0x17, 0x2a,
        0xae, 0x2d, 0x8a, 0x57, 0x1e, 0x03, 0xac, 0x9c, 0x9e, 0xb7, 0x6f, 0xac, 0x45, 0xaf, 0x8e, 0x51,
        0x30, 0xc8, 0x1c, 0x46, 0xa3, 0x5c, 0xe4, 0x11, 0xe5, 0xfb, 0xc1, 0x19, 0x1a, 0x0a, 0x52, 0xef,
        0xf6, 0x9f, 0x24, 0x45, 0xdf, 0x4f, 0x9b, 0x17, 0xad, 0x2b, 0x41, 0x7b, 0xe6, 0x6c, 0x37, 0x10
    };
    const uint8_t expected[64] = {
        0x87, 0x4d, 0x61, 0x91, 0xb6, 0x20, 0xe3, 0x26, 0x1b, 0xef, 0x68, 0x64, 0x99, 0x0d, 0xb6, 0xce,
        0x98, 0x06, 0xf6, 0x6b, 0x79, 0x70, 0xfd, 0xff, 0x86, 0x17, 0x18, 0x7b, 0xb9, 0xff, 0xfd, 0xff,
        0x5a, 0xe4, 0xdf, 0x3e, 0xdb, 0xd5, 0xd3, 0x5e, 0x5b, 0x4f, 0x09, 0x02, 0x0d, 0xb0, 0x3e, 0xab,
        0x1e, 0x03, 0x1d, 0xda, 0x2f, 0xbe, 0x03, 0xd1, 0x79, 0x21, 0x70, 0xa0, 0xf3, 0x00, 0x9c, 0xee
    };

    ntr::Aes128 cipher(key);
    uint8_t out[64]{};
    auto ctr = init_ctr;
    ntr::Aes::ctr_xcrypt_bytes(cipher, ctr, pt, out, sizeof(pt));
    AES_CHECK(std::memcmp(out, expected, sizeof(expected)) == 0);

    // Decrypt symmetry
    uint8_t roundtrip[64]{};
    ctr = init_ctr;
    ntr::Aes::ctr_xcrypt_bytes(cipher, ctr, out, roundtrip, sizeof(out));
    AES_CHECK(std::memcmp(roundtrip, pt, sizeof(pt)) == 0);
}

void test_ctr_tails_and_rollover() {
    const std::array<uint8_t, 16> key = {
        0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
        0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f
    };
    const std::array<uint8_t, 16> ctr_roll = {
        0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
        0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff
    };
    ntr::Aes128 cipher(key);

    for (size_t len : {size_t(1), size_t(7), size_t(15), size_t(17), size_t(31), size_t(33), size_t(50)}) {
        std::vector<uint8_t> pt(len);
        for (size_t i = 0; i < len; ++i) pt[i] = uint8_t(i * 37u + 11u);

        std::vector<uint8_t> ct(len), rt(len);
        auto c1 = ctr_roll;
        ntr::Aes::ctr_xcrypt_bytes(cipher, c1, pt.data(), ct.data(), len);
        auto c2 = ctr_roll;
        ntr::Aes::ctr_xcrypt_bytes(cipher, c2, ct.data(), rt.data(), len);
        AES_CHECK(rt == pt);

        // Verify exact counter rollover to 00..00 after the first block
        if (len >= 17) {
            std::array<uint8_t, 16> zero_ctr{};
            uint8_t ct_block2[16]{};
            const size_t rem = len - 16;
            const size_t check_n = rem < 16 ? rem : 16;
            ntr::Aes::ctr_xcrypt_bytes(cipher, zero_ctr, pt.data() + 16, ct_block2, check_n);
            AES_CHECK(std::memcmp(ct.data() + 16, ct_block2, check_n) == 0);
        }
    }
}

void test_key_slots_and_fifo_streaming() {
    ntr::Aes aes;
    uint8_t kn[4][16]{}, kx[4][16]{}, ky[4][16]{}, ck[16]{};
    aes.reset_slots(kn, kx, ky, ck);

    // Program slot 2 via KeyX + KeyY (derivation triggers on offset >= 0xC)
    for (uint32_t i = 0; i < 4; ++i) {
        aes.write_key_x(2, i * 4, 0x11223344u + i, 0xFFFFFFFFu);
        aes.write_key_y(2, i * 4, 0x55667788u + i, 0xFFFFFFFFu);
    }
    // Set IV and BlkCnt = 2 blocks
    for (uint32_t i = 0; i < 4; ++i) aes.write_iv(i * 4, 0x01020304u + i, 0xFFFFFFFFu);
    aes.write_blkcnt(2u << 16);

    // Start CTR mode (mode=2), apply key slot 2 (bit 24 + slot<<26), start (bit 31)
    const uint32_t cnt = (1u << 31) | (2u << 28) | (2u << 26) | (1u << 24) | (3u << 14);
    AES_CHECK(aes.write_cnt(cnt));
    AES_CHECK(aes.op_active());
    AES_CHECK(aes.is_ctr());
    AES_CHECK(aes.mode() == 2);
    AES_CHECK(aes.key_slot() == 2);
    AES_CHECK(aes.in_dma_size() == 0);
    AES_CHECK(aes.out_dma_size() == 16);

    // Feed 2 blocks (8 words)
    uint32_t in_words[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    for (uint32_t w : in_words) aes.write_input_fifo(w);
    AES_CHECK(!aes.op_active());
    AES_CHECK(aes.op_in_bytes() == 32);
    AES_CHECK(aes.op_out_bytes() == 32);
    AES_CHECK(aes.output_fifo_level() == 8);

    uint32_t out_words[8]{};
    for (int i = 0; i < 8; ++i) AES_CHECK(aes.read_output_fifo(out_words[i]));
    AES_CHECK(aes.output_fifo_level() == 0);
    const uint64_t ct_hash = aes.op_out_hash();

    // Feed ciphertext back with the same key/IV -> must recover plaintext
    aes.write_blkcnt(2u << 16);
    AES_CHECK(aes.write_cnt(cnt));
    for (uint32_t w : out_words) aes.write_input_fifo(w);
    for (int i = 0; i < 8; ++i) {
        uint32_t w = 0;
        AES_CHECK(aes.read_output_fifo(w));
        AES_CHECK(w == in_words[i]);
    }
    AES_CHECK(aes.op_out_hash() != ct_hash);
}

}  // namespace

int test_dsi_aes() {
    g_fail = 0;
    test_nist_ctr_vector();
    test_ctr_tails_and_rollover();
    test_key_slots_and_fifo_streaming();
    return g_fail;
}

// ROM-free regression for the native SPU ADPCM shadow comparator.
#include <cstdio>
#include <cstdint>

#include "spu_shadow.hpp"

#define CHECK(cond)                                                                       \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                                   \
        }                                                                                 \
    } while (0)

namespace {
std::uint32_t ram[256] = {};
std::uint64_t frame_counter = 0;

std::uint32_t mem_read(void* /*ctx*/, std::uint32_t addr, bool* ok) {
    if (addr >= 0x02000000u && addr < 0x02000400u) {
        *ok = true;
        return ram[(addr - 0x02000000u) / 4u];
    }
    *ok = false;
    return 0;
}

constexpr std::uint32_t kEnabledAdpcm =
    (1u << 31) | (2u << 29) | (1u << 27);  // enabled, ADPCM, loop repeat
}  // namespace

int test_spu_shadow() {
    int failures = 0;
    ram[0] = static_cast<std::uint16_t>(-100);
    ram[1] = 0x00000087u;
    for (int i = 2; i < 256; i++) ram[i] = 0;

    frame_counter = 0;
    ntr::SpuShadow shadow(mem_read, nullptr, &frame_counter, 0);

    std::int32_t sh = 0;
    CHECK(!ntr::SpuShadow::pre_run(&shadow, 0, 0x10000u, kEnabledAdpcm | 100u, 0x02000000u, 0, 0, 16, 100, 0,
                                   false, &sh));

    // One key-on, 60 consecutive mixer ticks, and frame changes while the
    // decoder is running. Compare against independently calculated samples.
    constexpr std::int32_t expected[] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, -89, -91, -90, -89};
    constexpr std::int32_t expected_after_loop[] = {-100, -100, -100, -100, -100, -100, -100, -100, -111, -141,
                                                     -137, -134};
    bool saw_nonzero = false;
    for (int i = 0; i < 60; i++) {
        if (i % 7 == 0) frame_counter++;
        std::int32_t sh = 0;
        bool ok = ntr::SpuShadow::pre_run(&shadow, 0, 0x10000u, kEnabledAdpcm | 100u, 0x02000000u, 0, 0, 16, 100, 0,
                                          (i == 0), &sh);
        CHECK(ok);
        if (i < static_cast<int>(sizeof(expected) / sizeof(expected[0]))) CHECK(sh == expected[i] * 100);
        if (i >= 34 && i < 34 + static_cast<int>(sizeof(expected_after_loop) / sizeof(expected_after_loop[0])))
            CHECK(sh == expected_after_loop[i - 34] * 100);
        if (sh != 0) saw_nonzero = true;
        ntr::SpuShadow::post_run(&shadow, 0, 0x10000u, sh, sh);
    }
    CHECK(saw_nonzero);
    CHECK(shadow.loops() > 0);
    CHECK(shadow.frame_boundaries() > 0);
    CHECK(shadow.matching_after_loop_frame() > 0);

    // A mismatch survives a new key-on and a disabled (ineligible) tick.
    const std::uint64_t mm_before = shadow.mismatches();
    const std::uint64_t tot_before = shadow.total();
    const std::uint64_t mal_before = shadow.matching_after_loop_frame();
    ntr::SpuShadow::post_run(&shadow, 0, 0x10000u, 123, 456);
    CHECK(shadow.mismatches() == mm_before + 1);
    CHECK(shadow.max_abs() >= 333);

    std::int32_t sh2 = 0;
    bool ok2 = ntr::SpuShadow::pre_run(&shadow, 0, 0x10000u, kEnabledAdpcm | 100u, 0x02000000u, 0, 0, 16, 100, 0,
                                       true, &sh2);
    CHECK(ok2);
    CHECK(shadow.mismatches() == mm_before + 1);  // key-on does not erase global mismatch

    frame_counter++;
    ntr::SpuShadow::post_run(&shadow, 0, 0x10000u, sh2, sh2);
    CHECK(shadow.matching_after_loop_frame() == mal_before);

    bool ok3 = ntr::SpuShadow::pre_run(&shadow, 0, 0x10000u, 0x00000000u, 0x02000000u, 0, 0, 16, 100, 0, false, &sh2);
    CHECK(!ok3);
    CHECK(shadow.mismatches() == mm_before + 1);
    CHECK(shadow.total() == tot_before + 2);  // disabled tick adds no comparison
    return failures;
}

int run_unsupported_spu_fixture() {
    ntr::SpuShadow shadow(mem_read, nullptr, &frame_counter, 0);
    // Matching nonzero coverage first, so unsupported is the only failing condition.
    ntr::SpuShadow::post_run(&shadow, 0, 0x10000u, 5, 5);
    std::int32_t cur = 0;
    constexpr std::uint32_t kPcm8 = (1u << 31) | (0u << 29);  // PCM8
    // srcAddr 0x08000000 is outside valid sample memory -> FIFO read fails -> unsupported.
    ntr::SpuShadow::pre_run(&shadow, 0, 0x10000u, kPcm8 | 100u, 0x08000000u, 0, 0, 16, 100, 0, true, &cur);
    return shadow.finish_compare();
}

int test_spu_shadow_finish_compare() {
    int failures = 0;
    {
        ntr::SpuShadow shadow(mem_read, nullptr, &frame_counter, 0);
        CHECK(shadow.finish_compare() == 1);  // no coverage
        ntr::SpuShadow::post_run(&shadow, 0, 0x10000u, 0, 0);
        CHECK(shadow.finish_compare() == 1);  // silent coverage only
        ntr::SpuShadow::post_run(&shadow, 0, 0x10000u, 5, 5);
        CHECK(shadow.finish_compare() == 0);  // matching nonzero coverage
        ntr::SpuShadow::post_run(&shadow, 0, 0x10000u, 5, 6);
        CHECK(shadow.finish_compare() == 1);  // mismatch
    }
    CHECK(run_unsupported_spu_fixture() == 1);
    return failures;
}

int test_spu_shadow_pulse() {
    int failures = 0;
    // Pulse/PSG on a pulse-capable channel (8): duty 0 for 4 samples, then duty 1.
    frame_counter = 0;
    ntr::SpuShadow shadow(mem_read, nullptr, &frame_counter, 8);
    constexpr std::uint32_t kEnabledPulse = (1u << 31) | (3u << 29);  // enabled, pulse type
    // duty 0 (bits 24-26 = 0): table is seven -0x7FFF then +0x7FFF
    std::int32_t sh = 0;
    const std::int32_t duty0[4] = {-0x7FFF, -0x7FFF, -0x7FFF, -0x7FFF};
    for (int i = 0; i < 4; i++) {
        if (i % 2 == 0) frame_counter++;
        bool ok = ntr::SpuShadow::pre_run(&shadow, 8, 0x8000u, kEnabledPulse | 100u, 0x02000000u, 0x8100u, 0, 0, 100, 0,
                                          (i == 0), &sh);
        CHECK(ok);
        CHECK(sh == duty0[i] * 100);
        ntr::SpuShadow::post_run(&shadow, 8, 0x8000u, sh, sh);
    }
    // duty 1 (bits 24-26 = 1): table is six -0x7FFF then two +0x7FFF
    const std::int32_t duty1[4] = {-0x7FFF, -0x7FFF, 0x7FFF, 0x7FFF};
    for (int i = 0; i < 4; i++) {
        bool ok = ntr::SpuShadow::pre_run(&shadow, 8, 0x8000u, (kEnabledPulse | (1u << 24)) | 100u, 0x02000000u, 0x8100u, 0, 0,
                                          100, 0, false, &sh);
        CHECK(ok);
        CHECK(sh == duty1[i] * 100);
        ntr::SpuShadow::post_run(&shadow, 8, 0x8000u, sh, sh);
    }
    CHECK(shadow.loops() == 0);
    CHECK(shadow.frame_boundaries() > 0);
    CHECK(shadow.finish_compare() == 0);
    return failures;
}

int test_spu_shadow_pcm8() {
    int failures = 0;
    // PCM8: sign-extended byte reads, val << 8, loop repeat.
    for (int i = 0; i < 256; i++) ram[i] = 0;
    ram[0] = 0x04030201u;  // bytes 01 02 03 04
    ram[1] = 0x08070605u;  // bytes 05 06 07 08
    ram[2] = 0x0C0B0A09u;  // bytes 09 0A 0B 0C
    ram[3] = 0xFFFEFDFCu;  // bytes FC FD FE FF (sign extension)
    frame_counter = 0;
    ntr::SpuShadow shadow(mem_read, nullptr, &frame_counter, 0);
    constexpr std::uint32_t kPcm8Loop = (1u << 31) | (0u << 29) | (1u << 27);  // PCM8, loop repeat
    std::int32_t sh = 0;
    // two skipped samples (pos -3 -> -2 -> -1), then bytes 01..0F; pos 16 wraps to loopPos 0.
    const std::int32_t expected[19] = {
        0, 0,
        0x0100, 0x0200, 0x0300, 0x0400, 0x0500, 0x0600, 0x0700, 0x0800,
        0x0900, 0x0A00, 0x0B00, 0x0C00, -0x0400, -0x0300, -0x0200, -0x0100,
        0x0100};
    for (int i = 0; i < 19; i++) {
        if (i % 5 == 0) frame_counter++;
        bool ok = ntr::SpuShadow::pre_run(&shadow, 0, 0x10000u, kPcm8Loop, 0x02000000u, 0, 0, 16, 1, 0, (i == 0), &sh);
        CHECK(ok);
        CHECK(sh == expected[i]);
        ntr::SpuShadow::post_run(&shadow, 0, 0x10000u, sh, sh);
    }
    CHECK(shadow.loops() > 0);
    CHECK(shadow.supported());
    return failures;
}

int test_spu_shadow_pcm16() {
    int failures = 0;
    // PCM16: little-endian s16 reads (no shift), loop repeat.
    for (int i = 0; i < 256; i++) ram[i] = 0;
    ram[0] = 0x00020001u;  // s16 0x0001, 0x0002
    ram[1] = 0x00040003u;  // s16 0x0003, 0x0004
    ram[2] = 0xFFFF0005u;  // s16 0x0005, 0xFFFF (-1)
    ram[3] = 0x00070006u;  // s16 0x0006, 0x0007
    frame_counter = 0;
    ntr::SpuShadow shadow(mem_read, nullptr, &frame_counter, 0);
    constexpr std::uint32_t kPcm16Loop = (1u << 31) | (1u << 29) | (1u << 27);  // PCM16, loop repeat
    std::int32_t sh = 0;
    // two skipped samples, then s16 samples 1..7; pos 8 wraps (8*2 >= length 16) to sample 0.
    const std::int32_t expected[11] = {0, 0, 1, 2, 3, 4, 5, -1, 6, 7, 1};
    for (int i = 0; i < 11; i++) {
        if (i % 5 == 0) frame_counter++;
        bool ok = ntr::SpuShadow::pre_run(&shadow, 0, 0x10000u, kPcm16Loop, 0x02000000u, 0, 0, 16, 1, 0, (i == 0), &sh);
        CHECK(ok);
        CHECK(sh == expected[i]);
        ntr::SpuShadow::post_run(&shadow, 0, 0x10000u, sh, sh);
    }
    CHECK(shadow.loops() > 0);
    CHECK(shadow.supported());
    return failures;
}

int test_spu_shadow_noise() {
    int failures = 0;
    frame_counter = 0;
    ntr::SpuShadow shadow(mem_read, nullptr, &frame_counter, 14);
    constexpr std::uint32_t kNoise = (1u << 31) | (3u << 29);  // enabled, type 3 (noise on ch 14)
    std::int32_t sh = 0;
    // melonDS noise LFSR: NoiseVal = 0x7FFF; if LSB set -> (NoiseVal>>1)^0x6000 and out=-0x7FFF,
    // else NoiseVal >>= 1 and out=+0x7FFF. The seeded low bits produce 14 -0x7FFF samples first.
    for (int i = 0; i < 30; i++) {
        if (i % 5 == 0) frame_counter++;
        bool ok = ntr::SpuShadow::pre_run(&shadow, 14, 0x10000u, kNoise, 0x02000000u, 0, 0, 16, 1, 0, (i == 0), &sh);
        CHECK(ok);
        const std::int32_t expect = (i < 14 || i == 28) ? -0x7FFF : 0x7FFF;
        CHECK(sh == expect);
        ntr::SpuShadow::post_run(&shadow, 14, 0x10000u, sh, sh);
    }
    CHECK(shadow.supported());
    return failures;
}

int test_spu_shadow_type3_low() {
    int failures = 0;
    // type 3 on a channel < 8 is melonDS DoRun's default case: returns 0, still supported.
    frame_counter = 0;
    ntr::SpuShadow shadow(mem_read, nullptr, &frame_counter, 0);
    constexpr std::uint32_t kType3 = (1u << 31) | (3u << 29);  // enabled, type 3 on channel 0 (<8)
    std::int32_t sh = 0;
    for (int i = 0; i < 4; i++) {
        if (i % 2 == 0) frame_counter++;
        bool ok = ntr::SpuShadow::pre_run(&shadow, 0, 0x10000u, kType3, 0x02000000u, 0, 0, 16, 1, 0, (i == 0), &sh);
        CHECK(ok);
        CHECK(sh == 0);
        ntr::SpuShadow::post_run(&shadow, 0, 0x10000u, sh, sh);
    }
    CHECK(shadow.supported());
    return failures;
}

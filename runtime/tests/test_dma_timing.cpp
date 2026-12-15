// Per-unit DMA timing against melonDS's own timing functions.
//
// ntr::Dma owns the channel in native mode and advances its own copy of the addresses, but
// melonDS's UnitTimings9_16/32 and UnitTimings7_16/32 read DMA::CurSrcAddr / DMA::CurDstAddr to
// choose the memory region, the sequential or non-sequential timing, and -- for a decrementing
// main-RAM source -- the position inside the 32-byte line. Publishing those fields only at run
// boundaries therefore timed every unit of a run with the FIRST unit's address.
//
// The oracle here is melonDS's own convention, visible in DMA::Run9 (DMA.cpp): UnitTimings is
// called with CurSrcAddr/CurDstAddr still pointing at the unit about to be transferred, and the
// addresses are advanced afterwards. So for unit i the correct query address is
// start + i * inc * width, and this test compares that sequence against the stale one.
//
// This game's own transfers are immediate-mode, incrementing, 32-bit main-RAM copies, which is why
// the live route could not catch this: the two sequences agree for them. These cases are
// synthetic, and are the only coverage the exposed modes have.
//
// melonDS-linked (it uses the real DMA and the real timing tables), so it is part of the game
// build's `input` test and absent from the ROM-free configuration.

#include <cstdint>
#include <cstdio>
#include <memory>
#include <vector>

#include "DMA.h"
#include "NDS.h"

namespace {

int g_fail = 0;

#define CHECK(cond)                                                                           \
    do {                                                                                      \
        if (!(cond)) {                                                                        \
            std::fprintf(stderr, "test_dma_timing:%d: CHECK failed: %s\n", __LINE__, #cond);  \
            g_fail++;                                                                         \
        }                                                                                     \
    } while (0)

constexpr uint32_t kMainRam = 0x02000000;
constexpr uint32_t kSharedWram = 0x03000000;

// A bare NDS with just the two timing tables the DMA timing functions consult. Setting them here
// rather than booting a console keeps the cases exact and independent of any reset path.
struct Fixture {
    std::unique_ptr<melonDS::NDS> nds = std::make_unique<melonDS::NDS>();

    void region(uint32_t addr, uint32_t len, uint8_t rgn, uint8_t n16, uint8_t s16, uint8_t n32,
                uint8_t s32) {
        for (uint32_t a = addr; a < addr + len; a += 0x4000) {
            const uint32_t id = a >> 14;
            nds->ARM9Regions[id] = rgn;
            nds->ARM9MemTimings[id][4] = n16;  // non-sequential, 16-bit
            nds->ARM9MemTimings[id][5] = s16;  // sequential, 16-bit
            nds->ARM9MemTimings[id][6] = n32;
            nds->ARM9MemTimings[id][7] = s32;
        }
    }
};

// One run's worth of per-unit cycle counts, with the addresses advanced per unit (what melonDS's
// own loop does, and what the native loop must do) or held at the first unit's (the defect).
std::vector<uint32_t> timings16(melonDS::DMA& d, uint32_t src, uint32_t dst, int32_t src_inc,
                                int32_t dst_inc, uint32_t units, bool per_unit) {
    std::vector<uint32_t> out;
    d.ResetBurstTable();
    bool burststart = true;
    for (uint32_t i = 0; i < units; i++) {
        const uint32_t s = per_unit ? uint32_t(src + int32_t(i) * src_inc * 2) : src;
        const uint32_t t = per_unit ? uint32_t(dst + int32_t(i) * dst_inc * 2) : dst;
        d.NtrSetUnitAddrs(s, t);
        out.push_back(d.UnitTimings9_16(burststart));
        burststart = false;
    }
    return out;
}

int first_difference(const std::vector<uint32_t>& a, const std::vector<uint32_t>& b) {
    for (size_t i = 0; i < a.size() && i < b.size(); i++)
        if (a[i] != b[i]) return int(i);
    return -1;
}

// A decrementing 16-bit main-RAM source: UnitTimings9_16 takes the
// "((CurSrcAddr & 0x1F) == 0x1E) ? 7 : 8" branch, so the cycle count depends on where in the
// 32-byte line each unit sits. Every 16th unit is the cheap one -- unless the address never moves.
void test_decrementing_main_ram_source() {
    Fixture f;
    f.region(kMainRam, 0x400000, melonDS::Mem9_MainRAM, 9, 2, 10, 4);
    f.region(kSharedWram, 0x8000, melonDS::Mem9_WRAM, 4, 1, 4, 1);
    melonDS::DMA d(0, 0, *f.nds);

    melonDS::NtrDmaState s {};
    s.cnt = 0x80000000u;        // enabled, 16-bit
    s.src_addr_inc = -1;        // decrementing source
    s.dst_addr_inc = 1;
    s.rem_count = s.iter_count = 32;
    s.running = 1;
    d.ApplyNtrState(s);

    // Start at ...1E so the first unit is the cheap one and the rest are not: the stale sequence
    // then charges 7 cycles for all 32 units.
    const uint32_t src = kMainRam + 0x1000 + 0x1E;
    const std::vector<uint32_t> per_unit = timings16(d, src, kSharedWram, -1, 1, 32, true);
    const std::vector<uint32_t> stale = timings16(d, src, kSharedWram, -1, 1, 32, false);

    CHECK(per_unit.size() == 32 && stale.size() == 32);
    // The defect is visible from the second unit onwards.
    const int diff = first_difference(per_unit, stale);
    CHECK(diff == 1);
    if (diff != 1)
        std::fprintf(stderr, "  per_unit[0..3]=%u,%u,%u,%u stale[0..3]=%u,%u,%u,%u\n", per_unit[0],
                     per_unit[1], per_unit[2], per_unit[3], stale[0], stale[1], stale[2], stale[3]);
    // And it is not a rounding difference: holding the address costs a whole cycle per unit for 31
    // of the 32 units here.
    uint32_t sum_per_unit = 0, sum_stale = 0;
    for (uint32_t v : per_unit) sum_per_unit += v;
    for (uint32_t v : stale) sum_stale += v;
    CHECK(sum_per_unit != sum_stale);
    CHECK(sum_per_unit > sum_stale);  // the stale address is the cheap one, so the defect runs fast
    if (sum_per_unit == sum_stale)
        std::fprintf(stderr, "  sums equal (%u): the alignment branch did not move\n", sum_per_unit);
}

// A transfer that crosses a 16 KiB timing region mid-run: the region id, and with it the whole
// timing class, is taken from the address. Held at the first unit's, every later unit is charged
// at the region the run started in.
void test_region_crossing_mid_run() {
    Fixture f;
    // Two adjacent 16 KiB pages of shared WRAM with deliberately different timings, so a crossing
    // is visible as a different cycle count rather than only as a different region id. Neither end
    // is main RAM, so UnitTimings9_16 takes its last branch and the cost is src_s + dst_s -- which
    // is exactly what moves when the source crosses the page.
    f.region(kSharedWram, 0x4000, melonDS::Mem9_WRAM, 4, 1, 4, 1);
    f.region(kSharedWram + 0x4000, 0x4000, melonDS::Mem9_WRAM, 9, 7, 9, 7);
    f.region(0x06000000, 0x4000, melonDS::Mem9_VRAM, 2, 1, 2, 1);
    melonDS::DMA d(0, 0, *f.nds);

    melonDS::NtrDmaState s {};
    s.cnt = 0x80000000u;
    s.src_addr_inc = 1;
    s.dst_addr_inc = 1;
    s.rem_count = s.iter_count = 8;
    s.running = 1;
    d.ApplyNtrState(s);

    // The source crosses into the slower page four units in; the destination stays put in VRAM.
    const uint32_t src = kSharedWram + 0x4000 - 4 * 2;
    const std::vector<uint32_t> per_unit = timings16(d, src, 0x06000000, 1, 1, 8, true);
    const std::vector<uint32_t> stale = timings16(d, src, 0x06000000, 1, 1, 8, false);
    CHECK(per_unit.size() == 8 && stale.size() == 8);
    // Both sequences are legal; what matters is that they are not the same, so a run that crosses
    // the boundary is mistimed when the address is held.
    uint32_t sum_per_unit = 0, sum_stale = 0;
    for (uint32_t v : per_unit) sum_per_unit += v;
    for (uint32_t v : stale) sum_stale += v;
    CHECK(sum_per_unit != sum_stale);
    if (sum_per_unit == sum_stale)
        std::fprintf(stderr, "  region crossing produced no timing difference (sum %u); the case no "
                             "longer covers the defect and needs rebuilding\n", sum_per_unit);
}

// The game's own shape: immediate-mode, incrementing, 32-bit, main RAM to main RAM. Both sequences
// agree -- this is why 9,000 frames of the measured route could not have caught the defect, and the
// identity gates for this fix are expected to be byte-identical.
void test_measured_route_shape_is_insensitive() {
    Fixture f;
    f.region(kMainRam, 0x400000, melonDS::Mem9_MainRAM, 9, 2, 10, 4);
    melonDS::DMA d(0, 0, *f.nds);

    melonDS::NtrDmaState s {};
    s.cnt = 0x80000000u | (1u << 26);  // 32-bit
    s.src_addr_inc = 1;
    s.dst_addr_inc = 1;
    s.rem_count = s.iter_count = 16;
    s.running = 1;
    d.ApplyNtrState(s);

    std::vector<uint32_t> per_unit, stale;
    for (int pass = 0; pass < 2; pass++) {
        const bool pu = (pass == 0);
        std::vector<uint32_t>& out = pu ? per_unit : stale;
        d.ResetBurstTable();
        bool burststart = true;
        for (uint32_t i = 0; i < 16; i++) {
            const uint32_t a = kMainRam + 0x1000 + (pu ? i * 4 : 0);
            const uint32_t b = kMainRam + 0x9000 + (pu ? i * 4 : 0);
            d.NtrSetUnitAddrs(a, b);
            out.push_back(d.UnitTimings9_32(burststart));
            burststart = false;
        }
    }
    CHECK(first_difference(per_unit, stale) == -1);  // main RAM to main RAM is a flat cost
}

}  // namespace

int test_dma_timing() {
    g_fail = 0;
    test_decrementing_main_ram_source();
    test_region_crossing_mid_run();
    test_measured_route_shape_is_insensitive();
    if (g_fail == 0) std::printf("dma timing: all tests passed\n");
    return g_fail;
}

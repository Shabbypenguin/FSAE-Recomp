// ROM-free tests for ntr::MemMap: every mapping case the hardware actually has, driven from
// synthetic register values only. No melonDS, no ROM.

#include "mem_map.hpp"

#include <cstdio>

namespace {

int g_fail = 0;

#define CHECK(cond)                                                                        \
    do {                                                                                   \
        if (!(cond)) {                                                                     \
            std::fprintf(stderr, "test_mem_map:%d: CHECK failed: %s\n", __LINE__, #cond);  \
            g_fail++;                                                                      \
        }                                                                                  \
    } while (0)

using ntr::Bank;
using ntr::MapInputs;
using ntr::MemMap;
using ntr::PageTarget;

// The host facts every case shares: melonDS's allocation sizes.
MapInputs base_inputs(bool dsi) {
    MapInputs in;
    in.dsi = dsi;
    in.main_ram_mask = dsi ? 0xFFFFFFu : 0x3FFFFFu;
    in.itcm_physical = 0x8000;
    in.dtcm_physical = 0x4000;
    in.arm7_wram_size = 0x10000;
    in.shared_wram_size = 0x8000;
    in.nwram_size = dsi ? 0x40000u : 0u;
    return in;
}

bool is(PageTarget t, Bank b, uint32_t off) { return t.bank() == b && t.offset() == off; }

// WRAMCNT 0-3: the four ways the 32 KiB shared WRAM is split, including the two that leave a CPU
// with nothing -- and the ARM7's fallback to its own WRAM, which the ARM9 does not have.
void test_shared_wram_configurations() {
    MemMap m;
    MapInputs in = base_inputs(false);

    in.wramcnt = 0;  // all 32 KiB to the ARM9
    m.rebuild(in);
    CHECK(m.swram(0).mapped && m.swram(0).offset == 0 && m.swram(0).mask == 0x7FFF);
    CHECK(!m.swram(1).mapped);
    CHECK(is(m.read_addr(0, 0x03000000), ntr::kBankSharedWram, 0x0000));
    CHECK(is(m.read_addr(0, 0x03007000), ntr::kBankSharedWram, 0x7000));
    CHECK(is(m.read_addr(0, 0x03008000), ntr::kBankSharedWram, 0x0000));  // mirrors every 32 KiB
    CHECK(m.read_addr(1, 0x03000000).bank() == ntr::kBankArm7Wram);      // ARM7 falls back
    CHECK(is(m.read_addr(1, 0x03000000), ntr::kBankArm7Wram, 0x0000));

    in.wramcnt = 1;  // second half to the ARM9, first half to the ARM7
    m.rebuild(in);
    CHECK(is(m.read_addr(0, 0x03000000), ntr::kBankSharedWram, 0x4000));
    CHECK(is(m.read_addr(0, 0x03003000), ntr::kBankSharedWram, 0x7000));
    CHECK(is(m.read_addr(0, 0x03004000), ntr::kBankSharedWram, 0x4000));  // 16 KiB window mirrors
    CHECK(is(m.read_addr(1, 0x03000000), ntr::kBankSharedWram, 0x0000));

    in.wramcnt = 2;  // the halves swapped
    m.rebuild(in);
    CHECK(is(m.read_addr(0, 0x03000000), ntr::kBankSharedWram, 0x0000));
    CHECK(is(m.read_addr(1, 0x03000000), ntr::kBankSharedWram, 0x4000));

    in.wramcnt = 3;  // all 32 KiB to the ARM7; the ARM9 sees nothing
    m.rebuild(in);
    CHECK(!m.swram(0).mapped);
    CHECK(m.read_addr(0, 0x03000000).absent());
    CHECK(m.read_addr(0, 0x03FFF000).absent());
    CHECK(is(m.read_addr(1, 0x03000000), ntr::kBankSharedWram, 0x0000));
    CHECK(is(m.read_addr(1, 0x03007000), ntr::kBankSharedWram, 0x7000));

    // The ARM7's own WRAM is at 0x03800000 whatever the split says, and mirrors every 64 KiB.
    CHECK(is(m.read_addr(1, 0x03800000), ntr::kBankArm7Wram, 0x0000));
    CHECK(is(m.read_addr(1, 0x0380F000), ntr::kBankArm7Wram, 0xF000));
    CHECK(is(m.read_addr(1, 0x03810000), ntr::kBankArm7Wram, 0x0000));
    // ... while the ARM9 sees shared WRAM (or nothing) across the whole of 0x03xxxxxx.
    CHECK(m.read_addr(0, 0x03800000).absent());
}

// Main RAM: 4 MiB mirrored four times across 0x02000000-0x02FFFFFF on a DS, 16 MiB exactly once on
// a DSi, and a second window at 0x0C000000 that only the DSi has.
void test_main_ram_mirroring() {
    MemMap m;

    MapInputs ds = base_inputs(false);
    ds.wramcnt = 0;
    m.rebuild(ds);
    CHECK(is(m.read_addr(0, 0x02000000), ntr::kBankMainRam, 0x000000));
    CHECK(is(m.read_addr(0, 0x023FF000), ntr::kBankMainRam, 0x3FF000));
    CHECK(is(m.read_addr(0, 0x02400000), ntr::kBankMainRam, 0x000000));  // mirror 2
    CHECK(is(m.read_addr(0, 0x02C00000), ntr::kBankMainRam, 0x000000));  // mirror 4
    CHECK(is(m.read_addr(1, 0x02800000), ntr::kBankMainRam, 0x000000));
    CHECK(m.read_addr(0, 0x0C000000).absent());  // no DSi window on a DS
    CHECK(m.read_addr(1, 0x0C000000).absent());

    MapInputs dsi = base_inputs(true);
    dsi.wramcnt = 0;
    m.rebuild(dsi);
    CHECK(is(m.read_addr(0, 0x02400000), ntr::kBankMainRam, 0x400000));  // 16 MiB: no mirror
    CHECK(is(m.read_addr(0, 0x02FFF000), ntr::kBankMainRam, 0xFFF000));
    CHECK(is(m.read_addr(0, 0x0C000000), ntr::kBankMainRam, 0x000000));
    CHECK(is(m.read_addr(0, 0x0CFFF000), ntr::kBankMainRam, 0xFFF000));
    CHECK(is(m.read_addr(1, 0x0C400000), ntr::kBankMainRam, 0x400000));
}

// ITCM sits at 0 and DTCM where CP15 puts it; both are in front of the bus, ITCM first, and both
// mirror within their physical size.
void test_tcm_priority_and_mirroring() {
    MemMap m;
    MapInputs in = base_inputs(true);
    in.wramcnt = 0;

    // Disabled: no TCM anywhere, and the DTCM match must not fire at address 0.
    in.cp15_control = 0;
    in.dtcm_setting = 0x02000000 | (0x0A << 1);
    in.itcm_setting = (0x0F << 1);
    m.rebuild(in);
    CHECK(m.itcm_size() == 0 && m.dtcm_size() == 0 && m.dtcm_base() == 0xFFFFFFFF);
    CHECK(m.read_addr(0, 0x00000000).absent());
    CHECK(is(m.read_addr(0, 0x02000000), ntr::kBankMainRam, 0));

    // ITCM enabled at 32 KiB (its physical size), DTCM enabled at 16 KiB over main RAM.
    in.cp15_control = (1u << 16) | (1u << 18);
    in.itcm_setting = (0x07 << 1);        // 0x200 << 7 = 0x10000, twice the physical size
    in.dtcm_setting = 0x02700000 | (0x05 << 1);  // 0x200 << 5 = 0x4000 at 0x02700000
    m.rebuild(in);
    CHECK(m.itcm_size() == 0x10000);
    CHECK(m.dtcm_size() == 0x4000);
    CHECK(m.dtcm_base() == 0x02700000);
    CHECK(is(m.read_addr(0, 0x00000000), ntr::kBankItcm, 0x0000));
    CHECK(is(m.read_addr(0, 0x00007000), ntr::kBankItcm, 0x7000));
    CHECK(is(m.read_addr(0, 0x00008000), ntr::kBankItcm, 0x0000));  // mirrors within 32 KiB
    CHECK(is(m.read_addr(0, 0x0000F000), ntr::kBankItcm, 0x7000));
    CHECK(m.read_addr(0, 0x00010000).absent());                     // past ITCMSize: nothing here
    // DTCM wins over main RAM at the same address...
    CHECK(is(m.read_addr(0, 0x02700000), ntr::kBankDtcm, 0x0000));
    CHECK(is(m.read_addr(0, 0x02703000), ntr::kBankDtcm, 0x3000));
    CHECK(is(m.read_addr(0, 0x02704000), ntr::kBankMainRam, 0x704000));  // one page past it
    // ... and the ARM7 has no TCM at all, so it still sees main RAM there.
    CHECK(is(m.read_addr(1, 0x02700000), ntr::kBankMainRam, 0x700000));

    // ITCM in front of DTCM: put DTCM inside the ITCM window and ITCM must win.
    in.dtcm_setting = 0x00004000 | (0x05 << 1);
    m.rebuild(in);
    CHECK(m.dtcm_base() == 0x00004000);
    CHECK(is(m.read_addr(0, 0x00004000), ntr::kBankItcm, 0x4000));
}

// NWRAM: part assignment, the per-CPU windows, position mirroring, and a window that claims an
// address with nothing mapped at it (which reads zero rather than falling through).
void test_nwram_windows() {
    MemMap m;
    MapInputs in = base_inputs(true);
    in.wramcnt = 1;  // so a fall-through would be visible as shared WRAM
    in.scfg_ext[0] = 1u << 25;
    in.scfg_ext[1] = 1u << 25;

    // Bank A: part 0 -> ARM9 slot, position 0; part 1 -> ARM9, position 1; part 2 -> ARM7, pos 0.
    // Byte layout: bit7 = mapped, bits 0-1 = CPU slot, bits 2-3 = position.
    in.mbk[0][0] = 0x80u | (0x84u << 8) | (0x81u << 16);
    in.mbk[1][0] = in.mbk[0][0];
    // ARM9 window for bank A: start 0x03000000, end 0x03040000, size 3 (4 parts = mask 3).
    in.mbk[0][5] = (0x00u << 4) | (0x04u << 20) | (3u << 12);
    // ARM7 window for bank A: start 0x03010000, end 0x03020000, size 0 (mask 0).
    in.mbk[1][5] = (0x01u << 4) | (0x02u << 20) | (0u << 12);
    m.rebuild(in);

    CHECK(m.nwram_window(0, 0).start == 0x03000000 && m.nwram_window(0, 0).end == 0x03040000);
    CHECK(m.nwram_window(0, 0).mask == 3);
    CHECK(is(m.nwram_part(0, 0, 0), ntr::kBankNwramA, 0x00000));
    CHECK(is(m.nwram_part(0, 0, 1), ntr::kBankNwramA, 0x10000));
    CHECK(m.nwram_part(0, 0, 2).absent());
    CHECK(is(m.nwram_part(1, 0, 0), ntr::kBankNwramA, 0x20000));

    CHECK(is(m.read_addr(0, 0x03000000), ntr::kBankNwramA, 0x00000));
    CHECK(is(m.read_addr(0, 0x0300F000), ntr::kBankNwramA, 0x0F000));
    CHECK(is(m.read_addr(0, 0x03010000), ntr::kBankNwramA, 0x10000));  // position 1 -> part 1
    CHECK(m.read_addr(0, 0x03020000).absent());  // claimed by the window, no part at position 2
    CHECK(is(m.read_addr(0, 0x03040000), ntr::kBankSharedWram, 0x4000));  // past the window
    // The ARM7's window is its own: narrower, and it resolves to the part assigned to its slot.
    CHECK(is(m.read_addr(1, 0x03010000), ntr::kBankNwramA, 0x20000));
    CHECK(is(m.read_addr(1, 0x03000000), ntr::kBankSharedWram, 0x0000));  // outside the ARM7 window

    // Bank B: 32 KiB parts, eight of them, and the DSP slot (bit 1) is not a CPU map.
    in.mbk[0][1] = 0x80u | (0x82u << 8);  // part 0 -> ARM9 pos 0; part 1 -> DSP
    in.mbk[1][1] = in.mbk[0][1];
    // B and C are addressed in 32 KiB units: index 0x20 is 0x03100000, 0x28 is 0x03140000.
    in.mbk[0][6] = (0x20u << 3) | (0x28u << 19) | (3u << 12);
    in.mbk[1][6] = 0;
    m.rebuild(in);
    CHECK(m.nwram_window(0, 1).start == 0x03100000 && m.nwram_window(0, 1).end == 0x03140000);
    CHECK(is(m.nwram_part(0, 1, 0), ntr::kBankNwramB, 0x00000));
    CHECK(m.nwram_part(0, 1, 1).absent());  // the DSP's, not the ARM9's
    CHECK(m.nwram_part(1, 1, 1).absent());
    CHECK(is(m.read_addr(0, 0x03100000), ntr::kBankNwramB, 0x00000));
    CHECK(is(m.read_addr(0, 0x03107000), ntr::kBankNwramB, 0x07000));
    CHECK(m.read_addr(0, 0x03108000).absent());  // position 1 is the DSP's part

    // SCFG_EXT gates the whole thing: with the enable bit clear the windows disappear and the
    // shared WRAM shows through again.
    in.scfg_ext[0] = 0;
    m.rebuild(in);
    CHECK(is(m.read_addr(0, 0x03000000), ntr::kBankSharedWram, 0x4000));
    CHECK(is(m.read_addr(0, 0x03100000), ntr::kBankSharedWram, 0x4000));
}

// A write to an NWRAM window reaches EVERY part mapped at that position, not just the one a read
// resolves to. This is the case that cannot be expressed as a single page target.
void test_nwram_write_fanout() {
    MemMap m;
    MapInputs in = base_inputs(true);
    in.wramcnt = 1;
    in.scfg_ext[0] = 1u << 25;
    in.scfg_ext[1] = 1u << 25;

    // Bank A parts 0, 2 and 3 all mapped to the ARM9 at position 0; part 1 to the ARM7 at 0.
    in.mbk[0][0] = 0x80u | (0x81u << 8) | (0x80u << 16) | (0x80u << 24);
    in.mbk[1][0] = in.mbk[0][0];
    in.mbk[0][5] = (0x00u << 4) | (0x04u << 20) | (0u << 12);  // ARM9: 0x03000000-0x03040000, mask 0
    in.mbk[1][5] = (0x00u << 4) | (0x04u << 20) | (0u << 12);  // ARM7: the same window
    m.rebuild(in);

    // A read sees the highest-priority part. melonDS walks parts from last to first, so the lowest
    // numbered part assigned to a position wins.
    CHECK(is(m.read_addr(0, 0x03000000), ntr::kBankNwramA, 0x00000));

    PageTarget out[MemMap::kMaxWriteFanout];
    uint32_t n = m.write_fanout(0, 0x03000000, out);
    CHECK(n == 3);
    CHECK(is(out[0], ntr::kBankNwramA, 0x00000));
    CHECK(is(out[1], ntr::kBankNwramA, 0x20000));
    CHECK(is(out[2], ntr::kBankNwramA, 0x30000));
    // The offset inside each part follows the address.
    n = m.write_fanout(0, 0x03003000, out);
    CHECK(n == 3);
    CHECK(is(out[0], ntr::kBankNwramA, 0x03000));
    CHECK(is(out[1], ntr::kBankNwramA, 0x23000));
    CHECK(is(out[2], ntr::kBankNwramA, 0x33000));
    // The ARM7's write reaches only the part assigned to the ARM7 slot.
    n = m.write_fanout(1, 0x03000000, out);
    CHECK(n == 1);
    CHECK(is(out[0], ntr::kBankNwramA, 0x10000));

    // Outside any NWRAM window the fan-out is just the read target.
    n = m.write_fanout(0, 0x02000000, out);
    CHECK(n == 1 && is(out[0], ntr::kBankMainRam, 0x000000));
    // Inside a window with nothing mapped: no target at all, and a write goes nowhere.
    in.mbk[0][0] = 0;
    in.mbk[1][0] = 0;
    m.rebuild(in);
    CHECK(m.read_addr(0, 0x03000000).absent());
    CHECK(m.write_fanout(0, 0x03000000, out) == 0);
}

// Rebuilding from a different register set must leave no trace of the previous one: this is the
// restore path, where a savestate load replaces every surface at once.
void test_restore_replaces_everything() {
    MemMap m;
    MapInputs a = base_inputs(true);
    a.wramcnt = 0;
    a.scfg_ext[0] = 1u << 25;
    a.mbk[0][0] = 0x80u;
    a.mbk[0][5] = (0x00u << 4) | (0x04u << 20) | (3u << 12);
    a.cp15_control = (1u << 16) | (1u << 18);
    a.itcm_setting = (0x07 << 1);
    a.dtcm_setting = 0x02700000 | (0x05 << 1);
    m.rebuild(a);
    CHECK(is(m.read_addr(0, 0x03000000), ntr::kBankNwramA, 0));
    CHECK(is(m.read_addr(0, 0x00000000), ntr::kBankItcm, 0));
    CHECK(is(m.read_addr(0, 0x02700000), ntr::kBankDtcm, 0));

    MapInputs b = base_inputs(true);
    b.wramcnt = 3;  // the ARM9 loses the shared WRAM entirely
    m.rebuild(b);
    CHECK(m.read_addr(0, 0x03000000).absent());   // the NWRAM window is gone
    CHECK(m.read_addr(0, 0x00000000).absent());   // ITCM is gone
    CHECK(is(m.read_addr(0, 0x02700000), ntr::kBankMainRam, 0x700000));  // DTCM is gone
    CHECK(is(m.read_addr(1, 0x03000000), ntr::kBankSharedWram, 0x0000));
    CHECK(m.rebuilds() == 2);

    // And back again: the same inputs give the same map, which is what makes caching it safe.
    m.rebuild(a);
    CHECK(is(m.read_addr(0, 0x03000000), ntr::kBankNwramA, 0));
    CHECK(is(m.read_addr(0, 0x00000000), ntr::kBankItcm, 0));
    CHECK(is(m.read_addr(0, 0x02700000), ntr::kBankDtcm, 0));
    CHECK(a == m.inputs());
}

// Every page target must land inside its bank, which is what lets a decoder trust (bank, offset).
void test_every_page_is_in_bounds() {
    MemMap m;
    MapInputs in = base_inputs(true);
    in.wramcnt = 1;
    in.scfg_ext[0] = 1u << 25;
    in.scfg_ext[1] = 1u << 25;
    in.mbk[0][0] = 0x80u | (0x84u << 8) | (0x88u << 16) | (0x8Cu << 24);
    in.mbk[1][0] = in.mbk[0][0];
    in.mbk[0][1] = 0x80u | (0x84u << 8);
    in.mbk[1][1] = in.mbk[0][1];
    in.mbk[0][3] = 0x80u | (0x84u << 8);
    in.mbk[1][3] = in.mbk[0][3];
    for (uint32_t c = 0; c < 2; c++)
        for (uint32_t n = 0; n < 3; n++) in.mbk[c][5 + n] = 0xFFFFFFFFu;  // widest possible windows
    in.cp15_control = (1u << 16) | (1u << 18);
    in.itcm_setting = (0x1F << 1);  // an absurd ITCM size: must not run off the end of the table
    in.dtcm_setting = 0xFFFFF000 | (0x1F << 1);
    m.rebuild(in);

    ntr::PhysicalStore store {};
    store.size[ntr::kBankMainRam] = 0x1000000;
    store.size[ntr::kBankSharedWram] = 0x8000;
    store.size[ntr::kBankArm7Wram] = 0x10000;
    store.size[ntr::kBankNwramA] = 0x40000;
    store.size[ntr::kBankNwramB] = 0x40000;
    store.size[ntr::kBankNwramC] = 0x40000;
    store.size[ntr::kBankItcm] = 0x8000;
    store.size[ntr::kBankDtcm] = 0x4000;

    uint32_t bad = 0, mapped = 0;
    PageTarget out[MemMap::kMaxWriteFanout];
    for (uint32_t cpu = 0; cpu < 2; cpu++) {
        for (uint32_t page = 0; page < MemMap::kNumPages; page++) {
            const PageTarget t = m.read_page(cpu, page);
            if (t.absent()) continue;
            mapped++;
            if (!store.contains(t)) bad++;
            const uint32_t n = m.write_fanout(cpu, page << MemMap::kPageShift, out);
            for (uint32_t i = 0; i < n; i++)
                if (!store.contains(out[i])) bad++;
        }
    }
    CHECK(bad == 0);
    CHECK(mapped > 0);
}

}  // namespace

int test_mem_map() {
    g_fail = 0;
    test_shared_wram_configurations();
    test_main_ram_mirroring();
    test_tcm_priority_and_mirroring();
    test_nwram_windows();
    test_nwram_write_fanout();
    test_restore_replaces_everything();
    test_every_page_is_in_bounds();
    if (g_fail == 0) {
        std::printf("mem_map: all tests passed\n");
    }
    return g_fail;
}

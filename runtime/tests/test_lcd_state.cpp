#include "lcd_state.hpp"

#include <cstdio>

namespace {

int g_fail = 0;

#define CHECK(cond)                                                                         \
    do {                                                                                    \
        if (!(cond)) {                                                                      \
            std::fprintf(stderr, "test_lcd_state:%d: CHECK failed: %s\n", __LINE__, #cond); \
            g_fail++;                                                                       \
        }                                                                                   \
    } while (0)

void test_ro_mask_and_vmatch() {
    ntr::LcdState s;
    ntr::LcdState::StepOutput out;

    // Advance to line 192 with VBlank IRQ enabled so bit 0 is set.
    s.set_dispstat(0, 0x0008, 0xFFFF);
    s.start_scanline(0, 0, out);
    for (uint32_t l = 1; l <= 192; l++) s.start_scanline(l, l, out);
    CHECK((s.dispstat(0) & 0x0001) != 0);

    // Try clearing bit 0 and setting bit 6 (both in ro_mask = 0x0047).
    // Bit 0 must stay set; bit 6 must stay clear.
    s.set_dispstat(0, 0x0040, 0xFFFF);
    CHECK((s.dispstat(0) & 0x0001) != 0);
    CHECK((s.dispstat(0) & 0x0040) == 0);

    // 9-bit VMatch derivation: VMatch = (DispStat >> 8) | ((DispStat & 0x80) << 1).
    // Program 260 = 0x104 -> byte1 = 0x04, bit7 = 1.
    s.set_dispstat(1, 0x0480, 0xFF80);
    CHECK(s.vmatch(1) == 260);
    s.set_dispstat(1, 0x0000, 0x0080);
    CHECK(s.vmatch(1) == 4);
}

// HBlank is two steps (the caller executes the DMA poke between them); nothing writes DISPSTAT in
// between here, so running them back to back reproduces the old single-call behaviour.
void hblank(ntr::LcdState& s, uint32_t line, uint64_t ts, ntr::LcdState::StepOutput& out) {
    s.start_hblank(line, ts, out);
    s.hblank_irqs(ts, out);
}

void test_hblank_asymmetry() {
    ntr::LcdState s;
    ntr::LcdState::StepOutput out;

    // Enable HBlank IRQ on CPU 0.
    s.set_dispstat(0, 0x0010, 0xFFFF);
    s.start_scanline(0, 0, out);

    // Visible line 0: both HBlank IRQ and HBlank DMA (0x02) fire.
    hblank(s, 0, 100, out);
    CHECK((s.dispstat(0) & 0x0002) != 0);
    CHECK(out.irqs.size() == 1 && out.irqs[0].cpu == 0 && out.irqs[0].irq == 1);
    CHECK(out.dma_pokes.size() == 1 && out.dma_pokes[0].cpu == 0 && out.dma_pokes[0].mode == 0x02);

    // Line 191: still visible, DMA 0x02 still fires.
    for (uint32_t l = 1; l <= 191; l++) s.start_scanline(l, l * 200, out);
    hblank(s, 191, 191 * 200 + 100, out);
    CHECK(out.irqs.size() == 1 && out.irqs[0].irq == 1);
    CHECK(out.dma_pokes.size() == 1 && out.dma_pokes[0].mode == 0x02);

    // Line 192: VBlank! HBlank IRQ STILL fires, HBlank DMA 0x02 MUST NOT fire.
    s.start_scanline(192, 192 * 200, out);
    hblank(s, 192, 192 * 200 + 100, out);
    CHECK(out.irqs.size() == 1 && out.irqs[0].cpu == 0 && out.irqs[0].irq == 1);
    CHECK(out.dma_pokes.empty());
}

void test_dma_schedule() {
    ntr::LcdState s;
    ntr::LcdState::StepOutput out;

    s.start_scanline(0, 0, out);
    CHECK(out.dma_pokes.empty());
    s.start_scanline(1, 1, out);
    CHECK(out.dma_pokes.empty());

    // Lines 2..191: mode 0x03 only.
    for (uint32_t l = 2; l < 192; l++) {
        s.start_scanline(l, l, out);
        CHECK(out.dma_pokes.size() == 1 && out.dma_pokes[0].cpu == 0 && out.dma_pokes[0].mode == 0x03);
    }

    // Line 192: mode 0x03 + stop 0x04 + mode 0x01 (cpu0) + mode 0x11 (cpu1).
    s.start_scanline(192, 192, out);
    CHECK(out.stop_dma_04);
    CHECK(out.dma_pokes.size() == 3);
    CHECK(out.dma_pokes[0].cpu == 0 && out.dma_pokes[0].mode == 0x03);
    CHECK(out.dma_pokes[1].cpu == 0 && out.dma_pokes[1].mode == 0x01);
    CHECK(out.dma_pokes[2].cpu == 1 && out.dma_pokes[2].mode == 0x11);

    // Line 193: mode 0x03.
    s.start_scanline(193, 193, out);
    CHECK(out.dma_pokes.size() == 1 && out.dma_pokes[0].mode == 0x03);

    // Line 194: stop 0x03, no pokes.
    s.start_scanline(194, 194, out);
    CHECK(out.stop_dma_03);
    CHECK(out.dma_pokes.empty());

    // DisplayFIFO: pokes 0x04 for x < 256, nothing at 256.
    s.display_fifo(0, 10, out);
    CHECK(out.dma_pokes.size() == 1 && out.dma_pokes[0].mode == 0x04);
    s.display_fifo(256, 20, out);
    CHECK(out.dma_pokes.empty());
}

void test_vcount_override_and_edge_rule() {
    ntr::LcdState s;
    ntr::LcdState::StepOutput out;

    // Enable VBlank IRQ and VMatch=50 on CPU 0.
    s.set_dispstat(0, 0x3228, 0xFFFF);  // VMatch=50 (0x32), VBlank IRQ (0x08), VMatch IRQ (0x20)
    CHECK(s.vmatch(0) == 50);

    // Override VCount to jump straight to 192.
    s.start_scanline(0, 0, out);
    s.set_vcount(191, 0x1FF);
    s.start_scanline(1, 10, out);
    CHECK(s.vcount() == 191);
    // Next scanline increments to 192 -> VBlank IRQ fires, flag set.
    s.start_scanline(2, 20, out);
    CHECK(s.vcount() == 192);
    CHECK(out.irqs.size() == 1 && out.irqs[0].irq == 0);
    CHECK((s.dispstat(0) & 0x0001) != 0);

    // Skip line 262 by jumping from 192 to 191 via VCountOverride: VBlank flag stays set.
    s.set_vcount(191, 0x1FF);
    s.start_scanline(3, 30, out);
    CHECK(s.vcount() == 191);
    CHECK((s.dispstat(0) & 0x0001) != 0);

    // Hit line 192 again while VBlank flag is still set -> edge rule suppresses VBlank IRQ!
    s.start_scanline(4, 40, out);
    CHECK(s.vcount() == 192);
    CHECK(out.irqs.empty());

    // Jump to line 50 via VCountOverride -> VMatch is checked AFTER override, so VMatch IRQ fires.
    s.set_vcount(50, 0x1FF);
    s.start_scanline(5, 50, out);
    CHECK(s.vcount() == 50);
    CHECK(out.irqs.size() == 1 && out.irqs[0].cpu == 0 && out.irqs[0].irq == 2);
}

void test_seed_reset_and_gaps() {
    ntr::LcdState s;
    ntr::LcdState::StepOutput out;

    // 1. seed() sets DispStat[0..1], VCount, derives VMatch, and clears NextVCount/VCountOverride.
    s.set_vcount(123, 0x1FF);
    CHECK(s.vcount_override());
    s.seed(0x04C0, 0x0040, 17);  // cpu0: bit6 + VMatch=260 (0x04 | 0x100); cpu1: bit6
    CHECK(s.dispstat(0) == 0x04C0);
    CHECK(s.dispstat(1) == 0x0040);
    CHECK(s.vmatch(0) == 260);
    CHECK(s.vmatch(1) == 0);
    CHECK(s.vcount() == 17);
    CHECK(s.next_vcount() == 0);
    CHECK(!s.vcount_override());

    // 2. VBlank clear at line 262.
    s.seed(0x0040, 0x0040, 0);
    s.start_scanline(0, 0, out);
    for (uint32_t l = 1; l <= 192; l++) s.start_scanline(l, l, out);
    CHECK((s.dispstat(0) & 0x0001) != 0);
    CHECK((s.dispstat(1) & 0x0001) != 0);
    for (uint32_t l = 193; l <= 261; l++) s.start_scanline(l, l, out);
    CHECK((s.dispstat(0) & 0x0001) != 0);
    s.start_scanline(262, 262, out);
    CHECK((s.dispstat(0) & 0x0001) == 0);
    CHECK((s.dispstat(1) & 0x0001) == 0);

    // 3. HBlank IRQ on CPU 1 (fires on both visible and VBlank lines, no DMA on VBlank).
    s.reset();
    s.set_dispstat(1, 0x0010, 0xFFFF);
    s.start_scanline(0, 0, out);
    hblank(s, 0, 10, out);
    CHECK(out.irqs.size() == 1 && out.irqs[0].cpu == 1 && out.irqs[0].irq == 1);
    CHECK(out.dma_pokes.size() == 1 && out.dma_pokes[0].mode == 0x02);
    for (uint32_t l = 1; l <= 192; l++) s.start_scanline(l, l, out);
    hblank(s, 192, 200, out);
    CHECK(out.irqs.size() == 1 && out.irqs[0].cpu == 1 && out.irqs[0].irq == 1);
    CHECK(out.dma_pokes.empty());

    // 4. VMatch flag clearing on next scanline.
    s.reset();
    s.set_dispstat(0, 0x0520, 0xFFFF);  // VMatch=5, VMatch IRQ enabled
    s.start_scanline(0, 0, out);
    for (uint32_t l = 1; l <= 5; l++) s.start_scanline(l, l, out);
    CHECK((s.dispstat(0) & 0x0004) != 0);
    CHECK(out.irqs.size() == 1 && out.irqs[0].cpu == 0 && out.irqs[0].irq == 2);
    s.start_scanline(6, 6, out);
    CHECK((s.dispstat(0) & 0x0004) == 0);

    // 5. Masked multi-write NextVCount merge (low byte then high byte).
    s.reset();
    s.set_vcount(0x00AB, 0x00FF);
    CHECK(s.next_vcount() == 0x00AB);
    s.set_vcount(0x0100, 0xFF00);
    CHECK(s.next_vcount() == 0x01AB);
    CHECK(s.vcount_override());
    s.start_scanline(1, 1, out);
    CHECK(s.vcount() == 0x01AB);
    CHECK(!s.vcount_override());

    // 6. reset() clears all state.
    s.reset();
    CHECK(s.dispstat(0) == 0 && s.dispstat(1) == 0);
    CHECK(s.vmatch(0) == 0 && s.vmatch(1) == 0);
    CHECK(s.vcount() == 0 && s.next_vcount() == 0 && !s.vcount_override());
}

}  // namespace

// The HBlank IRQ enable bits are read when hblank_irqs() runs, not when start_hblank() runs,
// because melonDS reads them after the HBlank DMA poke. A DISPSTAT write landing between the two
// -- which is what an active HBlank DMA could do -- therefore decides the IRQ, as it would in
// melonDS. Nothing in KQ9E drives an active LCD DMA, so this rule can only be checked here.
void test_hblank_irq_enable_read_after_dma() {
    ntr::LcdState::StepOutput out;

    // Enabled only *after* start_hblank: the IRQ must still fire.
    {
        ntr::LcdState s;
        s.start_scanline(0, 0, out);
        s.start_hblank(0, 100, out);
        CHECK(out.irqs.empty());  // not decided yet
        s.set_dispstat(0, 0x0010, 0xFFFF);
        s.hblank_irqs(100, out);
        CHECK(out.irqs.size() == 1 && out.irqs[0].cpu == 0 && out.irqs[0].irq == 1);
    }

    // Disabled after start_hblank: the IRQ must not fire.
    {
        ntr::LcdState s;
        s.set_dispstat(0, 0x0010, 0xFFFF);
        s.start_scanline(0, 0, out);
        s.start_hblank(0, 100, out);
        s.set_dispstat(0, 0x0000, 0x0010);
        s.hblank_irqs(100, out);
        CHECK(out.irqs.empty());
    }

    // start_hblank still decides the DMA poke itself, before any of that.
    {
        ntr::LcdState s;
        s.start_scanline(0, 0, out);
        s.start_hblank(0, 100, out);
        CHECK(out.dma_pokes.size() == 1 && out.dma_pokes[0].mode == 0x02);
    }
}

// Savestate pull with a VCOUNT write pending. Rollback saves land on frame boundaries, where an
// override is almost never outstanding, so the only place this round-trip gets exercised is here.
void test_load_state_restores_pending_override() {
    ntr::LcdState s;

    // A state captured mid-scanline with a delayed VCOUNT write of 300 outstanding.
    s.load_state(0x0042, 0x004A, 100, 5, 7, /*next_vcount=*/300, /*vcount_override=*/true);
    CHECK(s.dispstat(0) == 0x0042);
    CHECK(s.dispstat(1) == 0x004A);
    CHECK(s.vcount() == 100);
    CHECK(s.vmatch(0) == 5);
    CHECK(s.vmatch(1) == 7);
    CHECK(s.next_vcount() == 300);
    CHECK(s.vcount_override());

    // The next scanline must apply it instead of advancing to 101, and clear the flag.
    ntr::LcdState::StepOutput out;
    s.start_scanline(1, 1000, out);
    CHECK(s.step_vcount() == 101);  // what the branches saw, before the override
    CHECK(s.vcount() == 300);       // what the override produced
    CHECK(!s.vcount_override());

    // And the opposite: loading with no override pending must not invent one.
    s.load_state(0, 0, 50, 0, 0, 300, false);
    CHECK(!s.vcount_override());
    s.start_scanline(2, 2000, out);
    CHECK(s.vcount() == 51);
}

int test_lcd_state() {
    g_fail = 0;
    test_ro_mask_and_vmatch();
    test_hblank_asymmetry();
    test_dma_schedule();
    test_vcount_override_and_edge_rule();
    test_seed_reset_and_gaps();
    test_hblank_irq_enable_read_after_dma();
    test_load_state_restores_pending_override();
    if (g_fail == 0) {
        std::printf("lcd_state: all tests passed\n");
    }
    return g_fail;
}

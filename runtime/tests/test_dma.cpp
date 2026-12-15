#include "dma.hpp"

#include <cstdio>
#include <vector>

namespace {

int g_fail = 0;

#define CHECK(cond)                                                                    \
    do {                                                                               \
        if (!(cond)) {                                                                 \
            std::fprintf(stderr, "test_dma:%d: CHECK failed: %s\n", __LINE__, #cond);  \
            g_fail++;                                                                  \
        }                                                                              \
    } while (0)

void test_immediate_32bit_and_irq() {
    ntr::Dma dma;
    std::vector<ntr::Dma::IrqEvent> irqs;

    // ARM9 DMA0: immediate 32-bit copy of 3 words, IRQ on completion, no repeat.
    dma.write_src(0, 0x02001000u);
    dma.write_dst(0, 0x02002000u);
    // bit31=enable, bit30=IRQ, bit26=32bit, count=3
    CHECK(dma.write_cnt(0, 0xC4000003u) == true);
    const auto& c = dma.channel(0);
    CHECK(c.start_mode == 0);
    CHECK(c.running == 2);
    CHECK(c.in_progress);
    CHECK(c.rem_count == 3);
    CHECK(c.iter_count == 3);
    CHECK(c.src_addr_inc == 1 && c.dst_addr_inc == 1);

    dma.begin_run(0);
    CHECK(c.running == 1 && c.executing);
    dma.step_unit(0, 4);
    dma.step_unit(0, 4);
    CHECK(c.rem_count == 1 && c.cur_src_addr == 0x02001008u && c.cur_dst_addr == 0x02002008u);
    // Interrupted mid-transfer: no IRQ yet, still in progress.
    CHECK(dma.end_run(0, 500, irqs) == false);
    CHECK(irqs.empty());
    CHECK(c.in_progress && !c.executing);

    // Resume and finish last word.
    dma.begin_run(0);
    dma.step_unit(0, 4);
    CHECK(dma.end_run(0, 520, irqs) == true);
    CHECK((c.cnt & 0x80000000u) == 0);  // one-shot cleared enable
    CHECK(!c.in_progress && c.running == 0);
    CHECK(irqs.size() == 1 && irqs[0].cpu == 0 && irqs[0].irq == 8 && irqs[0].timestamp == 520);
}

void test_repeat_reload_and_addr_modes() {
    ntr::Dma dma;
    std::vector<ntr::Dma::IrqEvent> irqs;

    // ARM9 DMA1: VBlank mode (1), repeat (bit25), dst inc+reload (0x00600000), src dec (0x00800000), 16-bit, count=2.
    dma.write_src(1, 0x02000100u);
    dma.write_dst(1, 0x06000000u);
    CHECK(dma.write_cnt(1, 0x8AE00002u) == false);  // VBlank does not start immediately
    const auto& c = dma.channel(1);
    CHECK(c.start_mode == 1);
    CHECK(c.src_addr_inc == -1 && c.dst_addr_inc == 1);
    CHECK(c.running == 0);

    // First VBlank trigger.
    CHECK(dma.start(1) == true);
    dma.begin_run(1);
    dma.step_unit(1, 2);
    dma.step_unit(1, 2);
    CHECK(dma.end_run(1, 1000, irqs) == true);
    CHECK((c.cnt & 0x80000000u) != 0);  // repeat keeps enable set
    CHECK(c.cur_src_addr == 0x020000FCu);
    CHECK(c.cur_dst_addr == 0x06000004u);

    // Second VBlank trigger: dst reloads to 0x06000000, src stays at 0x020000FC.
    CHECK(dma.start(1) == true);
    CHECK(c.cur_dst_addr == 0x06000000u);
    CHECK(c.cur_src_addr == 0x020000FCu);
    CHECK(c.rem_count == 2);

    // StopIfNeeded clears enable when mode matches.
    dma.stop_if_needed(1, 2);
    CHECK((c.cnt & 0x80000000u) != 0);
    dma.stop_if_needed(1, 1);
    CHECK((c.cnt & 0x80000000u) == 0);
}

void test_gxfifo_chunking_and_arm7_count_masks() {
    ntr::Dma dma;
    std::vector<ntr::Dma::IrqEvent> irqs;

    // ARM9 DMA2: GXFIFO mode (7), 200 words -> IterCount capped at 112.
    dma.write_src(2, 0x02100000u);
    dma.write_dst(2, 0x04000400u);
    // mode=7 (0x38000000), dst=fixed (0x00400000), 32-bit (0x04000000), count=200
    dma.write_cnt(2, 0xBC400000u | 200u);
    CHECK(dma.start(2) == true);
    const auto& g = dma.channel(2);
    CHECK(g.is_gxfifo_dma);
    CHECK(g.rem_count == 200 && g.iter_count == 112);

    // ARM7 DMA0..2 count=0 means 0x4000; ARM7 DMA3 count=0 means 0x10000.
    dma.write_cnt(4, 0x80000000u);  // immediate, count 0
    CHECK(dma.channel(4).rem_count == 0x4000u);
    CHECK(dma.channel(4).start_mode == 0x10u);

    dma.write_cnt(7, 0x80000000u);  // immediate, count 0
    CHECK(dma.channel(7).rem_count == 0x10000u);
    CHECK(dma.channel(7).start_mode == 0x10u);
}

}  // namespace

int test_dma() {
    g_fail = 0;
    test_immediate_32bit_and_irq();
    test_repeat_reload_and_addr_modes();
    test_gxfifo_chunking_and_arm7_count_masks();
    if (g_fail == 0) {
        std::printf("dma: all tests passed\n");
    }
    return g_fail;
}

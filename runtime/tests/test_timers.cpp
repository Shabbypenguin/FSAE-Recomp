#include "timers.hpp"

#include <cstdio>
#include <vector>

namespace {

int g_fail = 0;

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        if (!(cond)) {                                                                   \
            std::fprintf(stderr, "test_timers:%d: CHECK failed: %s\n", __LINE__, #cond); \
            g_fail++;                                                                    \
        }                                                                                \
    } while (0)

void test_prescalers_and_overflow() {
    ntr::Timers t;
    std::vector<ntr::Timers::IrqEvent> irqs;

    // Prescaler 1 (shift=0 -> cycle_shift=10), reload=0xFFFE, enable+IRQ (0xC0).
    t.write_reload(0, 0xFFFE);
    t.write_cnt(0, 0x00C0);
    CHECK(t.counter_u16(0) == 0xFFFE);
    CHECK(t.check_mask(0) == 0x01);

    t.run_timers(0, 1, 100, irqs);
    CHECK(t.counter_u16(0) == 0xFFFF);
    CHECK(irqs.empty());

    // Overflow: 0xFFFF + 1 -> reloads to 0xFFFE, raises IRQ 3 on cpu 0.
    t.run_timers(0, 1, 101, irqs);
    CHECK(t.counter_u16(0) == 0xFFFE);
    CHECK(irqs.size() == 1 && irqs[0].cpu == 0 && irqs[0].irq == 3 && irqs[0].timestamp == 101);

    // Prescaler 64 (0x01): 64 cycles == 1 tick.
    t.reset();
    t.write_reload(1, 0x0000);
    t.write_cnt(1, 0x0081);
    t.run_timers(0, 63, 200, irqs);
    CHECK(t.counter_u16(1) == 0);
    t.run_timers(0, 1, 201, irqs);
    CHECK(t.counter_u16(1) == 1);

    // Prescaler 256 (0x02): 256 cycles == 1 tick.
    t.reset();
    t.write_reload(2, 0x0000);
    t.write_cnt(2, 0x0082);
    t.run_timers(0, 255, 300, irqs);
    CHECK(t.counter_u16(2) == 0);
    t.run_timers(0, 1, 301, irqs);
    CHECK(t.counter_u16(2) == 1);

    // Prescaler 1024 (0x03): 1024 cycles == 1 tick.
    t.reset();
    t.write_reload(3, 0x0000);
    t.write_cnt(3, 0x0083);
    t.run_timers(0, 1023, 400, irqs);
    CHECK(t.counter_u16(3) == 0);
    t.run_timers(0, 1, 401, irqs);
    CHECK(t.counter_u16(3) == 1);
}

void test_cascade_and_cpu1() {
    ntr::Timers t;
    std::vector<ntr::Timers::IrqEvent> irqs;

    // ARM7 (cpu 1): TM0 reloads 0xFFFE (overflows every 2 cycles), TM1 cascades with reload 0xFFFF and IRQ.
    t.write_reload(4, 0xFFFE);
    t.write_cnt(4, 0x0080);  // enable, prescaler 1, no IRQ
    t.write_reload(5, 0xFFFF);
    t.write_cnt(5, 0x00C4);  // enable, cascade, IRQ
    CHECK(t.check_mask(1) == 0x01);  // cascaded timer is NOT in check_mask

    // 2 cycles -> TM0 overflows once -> TM1 ticks from 0xFFFF and overflows -> IRQ 4 on cpu 1.
    t.run_timers(1, 2, 500, irqs);
    CHECK(t.counter_u16(4) == 0xFFFE);
    CHECK(t.counter_u16(5) == 0xFFFF);
    CHECK(irqs.size() == 1 && irqs[0].cpu == 1 && irqs[0].irq == 4 && irqs[0].timestamp == 500);

    // Multi-overflow in one 64-cycle block: 4 cycles -> 2 overflows of TM0 -> 2 overflows of TM1.
    t.run_timers(1, 4, 504, irqs);
    CHECK(irqs.size() == 2);
}

}  // namespace

int test_timers() {
    g_fail = 0;
    test_prescalers_and_overflow();
    test_cascade_and_cpu1();
    if (g_fail == 0) {
        std::printf("timers: all tests passed\n");
    }
    return g_fail;
}

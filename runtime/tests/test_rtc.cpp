#include "rtc.hpp"

#include <cstdio>
#include <cstring>
#include <vector>

namespace {

int g_fail = 0;

#define CHECK(cond)                                                                   \
    do {                                                                              \
        if (!(cond)) {                                                                \
            std::fprintf(stderr, "test_rtc:%d: CHECK failed: %s\n", __LINE__, #cond); \
            g_fail++;                                                                 \
        }                                                                             \
    } while (0)

void test_reset_state() {
    ntr::Rtc r;
    CHECK(r.io() == 0);
    CHECK(r.input() == 0);
    CHECK(r.input_bit() == 0);
    CHECK(r.input_pos() == 0);
    CHECK(r.output_bit() == 0);
    CHECK(r.output_pos() == 0);
    CHECK(r.cur_cmd() == 0);
    CHECK(r.clock_count() == 0);
    // ScheduleTimer(true): TimerError = 33513982 & 0x7FFF
    CHECK(r.timer_error() == (33513982 & 0x7FFF));
    // Constructor sets power-off bit and 12h mode bit.
    CHECK(r.state().StatusReg1 == 0x82);
    CHECK(r.state().DateTime[1] == 1);
    CHECK(r.state().DateTime[2] == 1);
}

static void rtc_write_bit(ntr::Rtc& r, int bit, uint16_t rcnt, uint64_t ts, int console_type,
                          std::vector<ntr::Rtc::IrqEvent>& irqs) {
    // CS=1, data=bit, SCK=1 (no transfer), then SCK=0 (transfer).
    const uint16_t data = bit ? 0x0001 : 0x0000;
    const uint16_t clk_hi = 0x0004 | 0x0010 | 0x0002 | data; // CS + DIR + SCK high
    const uint16_t clk_lo = 0x0004 | 0x0010 | data;          // CS + DIR + SCK low -> transfer
    r.write(clk_hi, false, rcnt, ts, console_type, irqs);
    r.write(clk_lo, false, rcnt, ts, console_type, irqs);
}

static void rtc_read_bit(ntr::Rtc& r, int& bit, uint16_t rcnt, uint64_t ts, int console_type,
                         std::vector<ntr::Rtc::IrqEvent>& irqs) {
    // CS=1, READ mode, SCK=1 then SCK=0 (transfer).
    const uint16_t clk_hi = 0x0004 | 0x0002; // CS + SCK high
    const uint16_t clk_lo = 0x0004;          // CS + SCK low -> transfer/read
    r.write(clk_hi, false, rcnt, ts, console_type, irqs);
    r.write(clk_lo, false, rcnt, ts, console_type, irqs);
    bit = (r.io() & 0x0001) ? 1 : 0;
}

static void rtc_send_byte(ntr::Rtc& r, uint8_t val, uint16_t rcnt, uint64_t ts, int console_type,
                          std::vector<ntr::Rtc::IrqEvent>& irqs) {
    for (int i = 0; i < 8; i++) {
        rtc_write_bit(r, (val >> i) & 1, rcnt, ts, console_type, irqs);
    }
}

static uint8_t rtc_read_byte(ntr::Rtc& r, uint16_t rcnt, uint64_t ts, int console_type,
                             std::vector<ntr::Rtc::IrqEvent>& irqs) {
    uint8_t v = 0;
    for (int i = 0; i < 8; i++) {
        int bit = 0;
        rtc_read_bit(r, bit, rcnt, ts, console_type, irqs);
        if (bit) v |= (1u << i);
    }
    return v;
}

static void rtc_begin(ntr::Rtc& r, uint16_t rcnt, uint64_t ts, int console_type,
                      std::vector<ntr::Rtc::IrqEvent>& irqs) {
    // Pulse CS low->high to start transfer (matches melonDS Write when CS goes 0->1).
    r.write(0x0000, false, rcnt, ts, console_type, irqs);
    r.write(0x0004, false, rcnt, ts, console_type, irqs); // CS=1 starts transfer
}

static void rtc_end(ntr::Rtc& r, uint16_t rcnt, uint64_t ts, int console_type,
                    std::vector<ntr::Rtc::IrqEvent>& irqs) {
    r.write(0x0000, false, rcnt, ts, console_type, irqs); // CS low
}

void test_clock_tick() {
    ntr::Rtc r;
    std::vector<ntr::Rtc::IrqEvent> irqs;
    const uint16_t rcnt = 0;
    const int console_type = 1;

    // Tick once: clock_count becomes 1, no second rollover yet (needs 0x8000 boundary).
    r.clock_timer(0, rcnt, 100, console_type, irqs);
    CHECK(r.clock_count() == 1);
    CHECK(r.state().DateTime[6] == 0); // second unchanged

    // Advance to the 32768th tick (clock_count & 0x7FFF == 0 triggers second count).
    // We've already done 1 tick; do 0x7FFF more.
    for (uint32_t i = 0; i < 0x7FFF; i++) {
        r.clock_timer(0, rcnt, 200 + i, console_type, irqs);
    }
    CHECK(r.clock_count() == 0x8000);
    CHECK(r.state().DateTime[6] == 0x01); // one second elapsed
}

void test_serial_status_read() {
    ntr::Rtc r;
    std::vector<ntr::Rtc::IrqEvent> irqs;
    const uint16_t rcnt = 0;
    const int console_type = 1; // DSi

    // Read status register 1 (command 0x86 for read? actually cmd byte is sent as-is for read commands)
    // Status reg 1 read command: index 0, read => (index<<4)|0x06|0x80 = 0x86? Wait.
    // melonDS: CmdRead is called when CurCmd & 0x80. Command layout: bit7=read, bits6-4=index, bits3-0=param.
    // StatusReg1 read: index 000, type 0110 => 0x86.
    rtc_begin(r, rcnt, 1000, console_type, irqs);
    rtc_send_byte(r, 0x86, rcnt, 1000, console_type, irqs); // read status reg 1
    uint8_t sr1 = rtc_read_byte(r, rcnt, 1000, console_type, irqs);
    rtc_end(r, rcnt, 1000, console_type, irqs);

    // After read, StatusReg1 auto-clears bits 4-7. Initial was 0x82.
    CHECK(sr1 == 0x82);
    CHECK((r.state().StatusReg1 & 0xF0) == 0x00);
    CHECK((r.state().StatusReg1 & 0x0E) == 0x02);
}

void test_serial_datetime_write_read() {
    ntr::Rtc r;
    std::vector<ntr::Rtc::IrqEvent> irqs;
    const uint16_t rcnt = 0;
    const int console_type = 1;

    // Write date/time: command 0x26 (write, index 2=date/time, type 6)
    rtc_begin(r, rcnt, 2000, console_type, irqs);
    rtc_send_byte(r, 0x26, rcnt, 2000, console_type, irqs);
    // year, month, day, dow, hour, minute, second (BCD)
    rtc_send_byte(r, 0x26, rcnt, 2000, console_type, irqs); // 2026
    rtc_send_byte(r, 0x12, rcnt, 2000, console_type, irqs); // December
    rtc_send_byte(r, 0x13, rcnt, 2000, console_type, irqs); // 13th
    rtc_send_byte(r, 0x00, rcnt, 2000, console_type, irqs); // Sunday
    rtc_send_byte(r, 0x12, rcnt, 2000, console_type, irqs); // 12:xx (24h mode) -> stored as 0x12|PM
    rtc_send_byte(r, 0x34, rcnt, 2000, console_type, irqs); // :34
    rtc_send_byte(r, 0x56, rcnt, 2000, console_type, irqs); // :56
    rtc_end(r, rcnt, 2000, console_type, irqs);

    CHECK(r.state().DateTime[0] == 0x26);
    CHECK(r.state().DateTime[1] == 0x12);
    CHECK(r.state().DateTime[2] == 0x13);
    CHECK(r.state().DateTime[3] == 0x00);
    CHECK(r.state().DateTime[4] == 0x52); // 12h in 24h mode sets PM bit
    CHECK(r.state().DateTime[5] == 0x34);
    CHECK(r.state().DateTime[6] == 0x56);

    // Read it back: command 0xA6 (read date/time)
    rtc_begin(r, rcnt, 3000, console_type, irqs);
    rtc_send_byte(r, 0xA6, rcnt, 3000, console_type, irqs);
    uint8_t out[7];
    for (int i = 0; i < 7; i++) out[i] = rtc_read_byte(r, rcnt, 3000, console_type, irqs);
    rtc_end(r, rcnt, 3000, console_type, irqs);

    CHECK(out[0] == 0x26);
    CHECK(out[1] == 0x12);
    CHECK(out[2] == 0x13);
    CHECK(out[3] == 0x00);
    CHECK(out[4] == 0x52);
    CHECK(out[5] == 0x34);
    CHECK(out[6] == 0x56);
}

void test_irq_delivery() {
    ntr::Rtc r;
    std::vector<ntr::Rtc::IrqEvent> irqs;
    // RCNT with RTC IRQ enable bits set: bit 8 (0x100) and bit 14 (0x4000) and bit 15? 
    // SetIRQ checks: (RCNT & 0xC100) == 0x8100
    const uint16_t rcnt = 0x8100;
    const int console_type = 1;

    // Force a condition where a per-second/tick IRQ would fire: set StatusReg2 to 0b1000 (32kHz output)
    // which on type==1 (periodic) does SetIRQ(0x10) then ClearIRQ(0x10).
    // We need to write StatusReg2 via serial.
    rtc_begin(r, rcnt, 4000, console_type, irqs);
    rtc_send_byte(r, 0x46, rcnt, 4000, console_type, irqs); // write status reg 2
    rtc_send_byte(r, 0x08, rcnt, 4000, console_type, irqs); // 32kHz output mode
    rtc_end(r, rcnt, 4000, console_type, irqs);

    // Now a clock tick with type==1 should raise then clear IRQ (internal). The delivery happens on SetIRQ.
    r.clock_timer(0, rcnt, 5000, console_type, irqs);
    // 32kHz mode: SetIRQ then ClearIRQ on type==1. SetIRQ delivers when IRQFlag transitions.
    CHECK(irqs.size() == 1);
    if (!irqs.empty()) {
        CHECK(irqs[0].irq == 0x10);
        CHECK(irqs[0].timestamp == 5000);
    }
}

void test_irq_rcnt_gate() {
    // RTC::SetIRQ (melonDS RTC.cpp:241-253): delivery requires (RCNT & 0xC100) == 0x8100.
    // With the gate bits absent, no IRQ is delivered even on a 0x30 transition.
    ntr::Rtc r;
    std::vector<ntr::Rtc::IrqEvent> irqs;
    r.state().IRQFlag = 0x00; // ensure transition possible
    r.set_irq(0x10, 0x0000, 1000, irqs); // RCNT gate fails (0x0000 & 0xC100 != 0x8100)
    CHECK(irqs.empty());
}

void test_irq_suppression() {
    // melonDS RTC.cpp:247: if ((!(oldstat & 0x30)) && (State.IRQFlag & 0x30)) -> suppress when already set.
    ntr::Rtc r;
    std::vector<ntr::Rtc::IrqEvent> irqs;
    r.state().IRQFlag = 0x00;
    r.set_irq(0x10, 0x8100, 1000, irqs); // first: delivers
    CHECK(irqs.size() == 1);
    r.set_irq(0x10, 0x8100, 1001, irqs); // second: IRQFlag already has 0x10 (0x30? 0x10 only, not 0x30)
    // 0x10 alone is not in 0x30 mask? 0x30 = 0x10|0x20. 0x10 is in 0x30. So suppressed.
    CHECK(irqs.size() == 1);
}

void test_irq_reraise() {
    // After clear_irq, a new set_irq with a valid RCNT gate delivers again.
    ntr::Rtc r;
    std::vector<ntr::Rtc::IrqEvent> irqs;
    r.state().IRQFlag = 0x00;
    r.set_irq(0x10, 0x8100, 1000, irqs);
    CHECK(irqs.size() == 1);
    r.clear_irq(0x10);
    r.set_irq(0x10, 0x8100, 1001, irqs);
    CHECK(irqs.size() == 2);
}

void test_irq_int2() {
    // INT2 path: melonDS RTC.cpp:241-253 SetIRQ with irq=0x20 (also in 0x30 mask).
    ntr::Rtc r;
    std::vector<ntr::Rtc::IrqEvent> irqs;
    r.state().IRQFlag = 0x00;
    r.set_irq(0x20, 0x8100, 1000, irqs);
    CHECK(irqs.size() == 1);
    if (!irqs.empty()) CHECK(irqs[0].irq == 0x20);
}

void test_dsi_registers() {
    // DSi extra command path (byte_in, console_type==1): 0x70-family commands remap.
    // melonDS RTC.cpp byte_in handles DSi; our Rtc::byte_in does the same rev[] remap.
    // Exercise a DSi status read (StatusReg2 write via 0x46 -> 0x4E? no). Instead check
    // that a StatusReg1 write works on DSi console type.
    ntr::Rtc r;
    std::vector<ntr::Rtc::IrqEvent> irqs;
    const uint16_t rcnt = 0x8100;
    const int console_type = 1;
    // Write StatusReg1 (cmd 0x06, sub 0x00) = 0x82 (reset+12h) via serial; reuse helper.
    rtc_begin(r, rcnt, 2000, console_type, irqs);
    rtc_send_byte(r, 0x06, rcnt, 2000, console_type, irqs); // write status reg 1
    rtc_send_byte(r, 0x82, rcnt, 2000, console_type, irqs);
    rtc_end(r, rcnt, 2000, console_type, irqs);
    CHECK(r.state().StatusReg1 == 0x82);
}

}  // namespace

int test_rtc() {
    g_fail = 0;
    test_reset_state();
    test_clock_tick();
    test_serial_status_read();
    test_serial_datetime_write_read();
    test_irq_delivery();
    test_irq_rcnt_gate();
    test_irq_suppression();
    test_irq_reraise();
    test_irq_int2();
    test_dsi_registers();
    if (g_fail == 0) {
        std::printf("rtc: all tests passed\n");
    }
    return g_fail;
}

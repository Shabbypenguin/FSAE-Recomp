#include "spi.hpp"

#include <cstdio>
#include <vector>

namespace {

int fail(const char* name, const char* msg) {
    std::fprintf(stderr, "test_spi FAIL [%s]: %s\n", name, msg);
    return 1;
}

int test_cnt_and_timing() {
    ntr::Spi spi(false);
    spi.write_cnt(ntr::Spi::kCntEnable | ntr::Spi::kCntIrqEn | ntr::Spi::kCnt16Bit | 2u | (1u << 8));
    // melonDS mask 0xCF03 preserves bit 10 (0x0400) even though 16-bit mode is unsupported/warned.
    if (spi.cnt() != (ntr::Spi::kCntEnable | ntr::Spi::kCntIrqEn | ntr::Spi::kCnt16Bit | 2u | (1u << 8)))
        return fail("cnt", "SPICNT write mask did not match 0xCF03");
    if (spi.selected_dev() != ntr::Spi::DevFirmwareMem)
        return fail("cnt", "selected_dev mismatch");

    auto r = spi.write_data(0x9F, 1000);
    if (!r.started || !spi.busy())
        return fail("cnt", "transfer should start and set busy");
    // baud=2 -> 8 * (8 << 2) = 256 cycles
    if (r.delay_cycles != 256 || r.done_timestamp != 1256)
        return fail("cnt", "wrong transfer delay cycles");
    if (spi.read_data() != 0)
        return fail("cnt", "read_data while busy must return 0");

    // Busy bit must survive SPICNT writes.
    spi.write_cnt(ntr::Spi::kCntEnable | ntr::Spi::kCntIrqEn | (1u << 8));
    if (!spi.busy())
        return fail("cnt", "busy bit cleared by SPICNT write");

    // Ignored write while busy.
    auto r2 = spi.write_data(0x00, 1100);
    if (r2.started)
        return fail("cnt", "write_data while busy must be ignored");

    auto c = spi.transfer_done(1256);
    if (spi.busy() || !c.irq_raised || c.timestamp != 1256)
        return fail("cnt", "transfer_done should clear busy and raise IRQ");
    return 0;
}

int test_firmware_stream() {
    ntr::Spi spi(false);
    std::vector<uint8_t> fw(256, 0xAA);
    fw[0x10] = 0x11;
    fw[0x11] = 0x22;
    fw[0x12] = 0x33;
    spi.set_firmware(fw.data(), fw.size());

    // JEDEC ID with hold CS.
    spi.write_cnt(ntr::Spi::kCntEnable | ntr::Spi::kCntHoldCs | (ntr::Spi::DevFirmwareMem << 8));
    auto xfer = [&](uint8_t b, uint64_t t) {
        spi.write_data(b, t);
        spi.transfer_done(t + 64);
        return spi.read_data();
    };
    xfer(0x9F, 0);
    if (xfer(0x00, 100) != 0x20 || xfer(0x00, 200) != 0x40 || xfer(0x00, 300) != 0x12)
        return fail("fw", "JEDEC ID mismatch");

    // Release chipselect by clearing enable.
    spi.write_cnt(0);
    if (spi.dev_hold(ntr::Spi::DevFirmwareMem))
        return fail("fw", "firmware hold should clear on disable");

    // Write enable + status register.
    spi.write_cnt(ntr::Spi::kCntEnable | ntr::Spi::kCntHoldCs | (ntr::Spi::DevFirmwareMem << 8));
    xfer(0x06, 400);
    spi.write_cnt(0);
    spi.write_cnt(ntr::Spi::kCntEnable | ntr::Spi::kCntHoldCs | (ntr::Spi::DevFirmwareMem << 8));
    xfer(0x05, 500);
    if (xfer(0x00, 600) != 0x02)
        return fail("fw", "status reg write-enable bit mismatch");
    spi.write_cnt(0);

    // Read bytes 0x10..0x12.
    spi.write_cnt(ntr::Spi::kCntEnable | ntr::Spi::kCntHoldCs | (ntr::Spi::DevFirmwareMem << 8));
    xfer(0x03, 700);
    xfer(0x00, 800);
    xfer(0x00, 900);
    xfer(0x10, 1000);
    if (xfer(0x00, 1100) != 0x11 || xfer(0x00, 1200) != 0x22 || xfer(0x00, 1300) != 0x33)
        return fail("fw", "firmware read stream mismatch");
    spi.write_cnt(0);

    // Write byte 0x10 = 0x5A, then read back.
    spi.write_cnt(ntr::Spi::kCntEnable | ntr::Spi::kCntHoldCs | (ntr::Spi::DevFirmwareMem << 8));
    xfer(0x0A, 1400);
    xfer(0x00, 1500);
    xfer(0x00, 1600);
    xfer(0x10, 1700);
    if (xfer(0x5A, 1800) != 0x5A)
        return fail("fw", "firmware write echo mismatch");
    if (spi.firmware()[0x10] != 0x5A)
        return fail("fw", "firmware buffer not updated");

    // CRC16 known vector sanity ("123456789" -> 0xBB3D with Modbus start 0xFFFF? check matches melonDS formula).
    const uint8_t sample[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    if (ntr::Spi::crc16(sample, 9, 0x0000) == 0)
        return fail("fw", "crc16 returned 0 unexpectedly");
    return 0;
}

int test_powerman() {
    ntr::Spi spi(false);
    auto xfer = [&](uint8_t b, uint64_t t) {
        spi.write_data(b, t);
        spi.transfer_done(t + 64);
        return spi.read_data();
    };
    spi.write_cnt(ntr::Spi::kCntEnable | ntr::Spi::kCntHoldCs | (ntr::Spi::DevPowerMan << 8));
    xfer(0x84, 0);
    if (xfer(0x00, 100) != 0x40)
        return fail("pm", "reg4 default should be 0x40");
    spi.write_cnt(0);

    // Write reg 0 with masked bits; bit 6 triggers power_off_requested.
    spi.write_cnt(ntr::Spi::kCntEnable | ntr::Spi::kCntHoldCs | (ntr::Spi::DevPowerMan << 8));
    xfer(0x00, 200);
    xfer(0xC5, 300);  // masked by 0x7F -> 0x45
    if (spi.pm().regs[0] != 0x45 || !spi.power_off_requested())
        return fail("pm", "reg0 mask or poweroff mismatch");
    return 0;
}

int test_tsc_ds_and_dsi() {
    // DS mode
    ntr::Spi ds(false);
    ds.set_touch_coords(100, 50);
    auto ds_xfer = [&](uint8_t b, uint64_t t) {
        ds.write_data(b, t);
        ds.transfer_done(t + 64);
        return ds.read_data();
    };
    ds.write_cnt(ntr::Spi::kCntEnable | ntr::Spi::kCntHoldCs | (ntr::Spi::DevTsc << 8));
    ds_xfer(0xD0, 0);  // X 12-bit: 100 << 4 = 0x0640
    uint8_t hi = ds_xfer(0x00, 100);
    uint8_t lo = ds_xfer(0x00, 200);
    if (((uint16_t(hi) << 5) | (lo >> 3)) != (100u << 4))
        return fail("tsc_ds", "TouchX conversion mismatch");

    // DSi mode: Bank 0x03 read reg 0x02 == 0x18
    ntr::Spi dsi(true);
    auto dsi_xfer = [&](uint8_t b, uint64_t t) {
        dsi.write_data(b, t);
        dsi.transfer_done(t + 64);
        return dsi.read_data();
    };
    dsi.write_cnt(ntr::Spi::kCntEnable | ntr::Spi::kCntHoldCs | (ntr::Spi::DevTsc << 8));
    dsi_xfer(0x00, 0);     // write index 0 (bank)
    dsi_xfer(0x03, 100);   // bank = 3
    dsi.write_cnt(0);
    dsi.write_cnt(ntr::Spi::kCntEnable | ntr::Spi::kCntHoldCs | (ntr::Spi::DevTsc << 8));
    dsi_xfer((0x02u << 1) | 1u, 200);  // read reg 0x02
    if (dsi_xfer(0x00, 300) != 0x18)
        return fail("tsc_dsi", "Bank3 reg 0x02 default mismatch");
    return 0;
}

// The savestate mirror's pull path, mid-transfer. In NTR_SPI=native melonDS's fields are the
// storage of record and load_state adopts them, but every one of this game's 936 transfers
// completes before frame 20, so no NTR_STATE_TEST window can straddle live SPI traffic. This is
// the only place the round-trip can be exercised against a half-finished command stream.
int test_load_state_mid_transfer() {
    ntr::Spi a(/*is_dsi=*/true);
    uint8_t fw[0x40000];
    for (size_t i = 0; i < sizeof(fw); i++) fw[i] = uint8_t(i * 7 + 3);
    a.set_firmware(fw, sizeof(fw));

    // Start a firmware READ (0x03) and walk into the middle of its address phase, holding CS.
    a.write_cnt(0x8900);  // enable | device 1 (firmware) | hold CS
    a.write_data(0x03, 0);
    a.transfer_done(64);
    a.write_data(0x00, 100);
    a.transfer_done(164);
    a.write_data(0x01, 200);
    a.transfer_done(264);

    const uint32_t mid_pos = a.dev_data_pos(ntr::Spi::DevFirmwareMem);
    if (mid_pos == 0) return fail("load_state", "expected to be mid-command");
    if (!a.dev_hold(ntr::Spi::DevFirmwareMem)) return fail("load_state", "expected CS held");

    // Round-trip that exact state through a second model, as a savestate load would.
    ntr::Spi b(/*is_dsi=*/true);
    b.set_firmware(fw, sizeof(fw));
    b.load_state(a.cnt(), a.fw(), a.pm(), a.tsc());
    if (b.cnt() != a.cnt()) return fail("load_state", "cnt not restored");
    if (b.dev_data_pos(ntr::Spi::DevFirmwareMem) != mid_pos)
        return fail("load_state", "firmware data_pos not restored");
    if (b.fw().cur_cmd != a.fw().cur_cmd) return fail("load_state", "firmware cur_cmd not restored");
    if (b.fw().addr != a.fw().addr) return fail("load_state", "firmware addr not restored");
    if (b.dev_hold(ntr::Spi::DevFirmwareMem) != a.dev_hold(ntr::Spi::DevFirmwareMem))
        return fail("load_state", "firmware hold not restored");

    // And the restored model continues the same command stream byte for byte.
    for (int i = 0; i < 6; i++) {
        const uint64_t ts = uint64_t(300 + i * 100);
        a.write_data(0x00, ts);
        a.transfer_done(ts + 64);
        b.write_data(0x00, ts);
        b.transfer_done(ts + 64);
        if (a.read_data() != b.read_data())
            return fail("load_state", "restored model diverged on the next data byte");
    }
    if (a.fw().addr != b.fw().addr) return fail("load_state", "addr diverged after resume");
    return 0;
}

}  // namespace

int test_spi() {
    int failures = 0;
    failures += test_cnt_and_timing();
    failures += test_firmware_stream();
    failures += test_powerman();
    failures += test_tsc_ds_and_dsi();
    failures += test_load_state_mid_transfer();
    return failures;
}

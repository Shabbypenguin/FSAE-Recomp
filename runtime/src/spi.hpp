#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace ntr {

// Pure, melonDS-free model of the DS/DSi ARM7 SPI bus (SPICNT/SPIDATA) and its three devices:
// PowerMan (0), FirmwareMem (1), and TSC/DSi_TSC (2).
// Matches melonDS::SPIHost, FirmwareMem, PowerMan, TSC, and DSi_TSC semantics exactly.
class Spi {
public:
    enum Device : uint8_t {
        DevPowerMan = 0,
        DevFirmwareMem = 1,
        DevTsc = 2,
        DevMax = 3,
    };

    static constexpr uint16_t kCntBaudMask = 0x0003u;
    static constexpr uint16_t kCntBusy = 1u << 7;
    static constexpr uint16_t kCntDevShift = 8;
    static constexpr uint16_t kCntDevMask = 0x0300u;
    static constexpr uint16_t kCnt16Bit = 0x0400u;
    static constexpr uint16_t kCntHoldCs = 1u << 11;
    static constexpr uint16_t kCntIrqEn = 1u << 14;
    static constexpr uint16_t kCntEnable = 1u << 15;
    static constexpr uint16_t kCntWriteMask = 0xCF03u;

    struct FirmwareState {
        bool hold = false;
        uint32_t data_pos = 0;
        uint8_t data = 0;
        uint8_t cur_cmd = 0;
        uint8_t status_reg = 0;
        uint32_t addr = 0;
    };

    struct PowerManState {
        bool hold = false;
        uint32_t data_pos = 0;
        uint8_t data = 0;
        uint8_t index = 0;
        std::array<uint8_t, 8> regs {};
        std::array<uint8_t, 8> reg_masks {};
    };

    struct TscState {
        bool hold = false;
        uint32_t data_pos = 0;
        uint8_t data = 0;
        uint8_t control_byte = 0;
        uint16_t conv_result = 0;
        uint16_t touch_x = 0;
        uint16_t touch_y = 0;
        // DSi TSC registers (used when is_dsi && tsc_mode != 0).
        uint8_t tsc_mode = 0;
        uint8_t bank = 0;
        uint8_t index = 0;
        std::array<uint8_t, 0x80> bank3_regs {};
    };

    struct TransferResult {
        bool started = false;
        bool busy_before = false;
        bool enabled = false;
        uint8_t device = 0;
        uint8_t out_data = 0;
        uint32_t delay_cycles = 0;
        uint64_t done_timestamp = 0;
    };

    struct CompletionResult {
        bool irq_raised = false;
        uint64_t timestamp = 0;
    };

    explicit Spi(bool is_dsi = false);

    void reset();

    // Load the edited firmware image the guest actually sees (after runtime/reset edits).
    void set_firmware(const uint8_t* data, size_t size);
    const std::vector<uint8_t>& firmware() const { return fw_data_; }
    uint32_t firmware_mask() const { return fw_mask_; }

    // Apply external inputs (matching melonDS::TSC/DSi_TSC::SetTouchCoords and PowerMan::SetBatteryLevelOkay).
    void set_touch_coords(uint16_t x, uint16_t y);
    void set_battery_level_okay(bool okay);

    // Optional mic sample provider for DS-mode TSC control byte 0x60.
    void set_last_mic_sample(int16_t sample) { last_mic_sample_ = sample; }

    // Register operations matching SPIHost.
    uint16_t read_cnt() const { return cnt_; }
    void write_cnt(uint16_t val);

    uint8_t read_data() const;
    TransferResult write_data(uint8_t val, uint64_t timestamp);
    CompletionResult transfer_done(uint64_t timestamp);

    // Accessors for shadow comparison and tests.
    uint16_t cnt() const { return cnt_; }
    uint8_t selected_dev() const { return uint8_t((cnt_ >> kCntDevShift) & 0x3u); }
    bool busy() const { return (cnt_ & kCntBusy) != 0; }
    bool enabled() const { return (cnt_ & kCntEnable) != 0; }
    bool irq_enabled() const { return (cnt_ & kCntIrqEn) != 0; }
    bool hold_cs() const { return (cnt_ & kCntHoldCs) != 0; }
    bool is_dsi() const { return is_dsi_; }
    bool power_off_requested() const { return power_off_requested_; }

    const FirmwareState& fw() const { return fw_; }
    const PowerManState& pm() const { return pm_; }
    const TscState& tsc() const { return tsc_; }

    // Adopt a complete state: used in native mode after a savestate load, where melonDS's own
    // fields are the storage of record and this is the pull side of the mirror.
    void load_state(uint16_t cnt, const FirmwareState& fw, const PowerManState& pm,
                    const TscState& tsc);

    uint8_t dev_data(uint8_t dev) const;
    bool dev_hold(uint8_t dev) const;
    uint32_t dev_data_pos(uint8_t dev) const;

    static uint16_t crc16(const uint8_t* data, uint32_t len, uint32_t start);
    static uint32_t transfer_delay_cycles(uint16_t cnt) { return 8u * (8u << (cnt & kCntBaudMask)); }

private:
    void release_device(uint8_t dev);
    void fw_write(uint8_t val);
    void fw_release();
    void pm_write(uint8_t val);
    void pm_release();
    void tsc_write(uint8_t val);
    void tsc_write_ds(uint8_t val);
    void tsc_release();

    bool is_dsi_ = false;
    uint16_t cnt_ = 0;
    bool power_off_requested_ = false;
    int16_t last_mic_sample_ = 0;

    std::vector<uint8_t> fw_data_;
    uint32_t fw_mask_ = 0;

    FirmwareState fw_ {};
    PowerManState pm_ {};
    TscState tsc_ {};
};

}  // namespace ntr

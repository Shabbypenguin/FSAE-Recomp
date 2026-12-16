#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "spi.hpp"

namespace melonDS { struct NtrSpiState; class NDS; }

namespace ntr {

// Shadow comparator for ntr::Spi against melonDS::SPIHost (NTR_SPI=shadow).
// Off by default; never mutates emulator state.
// Runtime refuses to start NTR_SPI=shadow when NTR_STATE_TEST is set or KQ9E_NET_ROLLBACK != "0".
class SpiShadow {
public:
    SpiShadow(const uint64_t* frames, bool is_dsi, const uint8_t* fw_data, size_t fw_size);
    ~SpiShadow();
    SpiShadow(const SpiShadow&) = delete;
    SpiShadow& operator=(const SpiShadow&) = delete;

    // External input mirrors (called from runtime.cpp where melonDS receives touch coords).
    void set_touch_coords(uint16_t x, uint16_t y);
    void set_battery_level_okay(bool okay);

    // Optional fault hook? No, fault injection is done temporarily for gate verification.

    static void on_read_cnt(void* ctx, uint16_t val);
    static void on_write_cnt(void* ctx, uint16_t val, const melonDS::NtrSpiState* state);
    static void on_read_data(void* ctx, uint8_t result, const melonDS::NtrSpiState* state);
    static void on_write_data(void* ctx, uint8_t val, bool started, uint32_t delay_cycles,
                              uint64_t timestamp, const melonDS::NtrSpiState* state);
    static void on_transfer_done(void* ctx, uint64_t timestamp, bool irq_raised, const melonDS::NtrSpiState* state);

    int finish_compare();

    uint64_t mismatches() const { return mismatches_; }
    uint64_t comparisons() const { return comparisons_; }
    uint64_t transfers() const { return transfers_; }
    uint64_t completions() const { return completions_; }
    uint64_t irqs() const { return irqs_; }

private:
    void detach();
    void fail_mismatch(const char* what, uint64_t shadow_val, uint64_t ref_val, const char* context);
    void check_state(const char* context, const melonDS::NtrSpiState* state);

    const uint64_t* frames_ = nullptr;
    Spi spi_;

    bool detached_ = false;
    bool reported_ = false;
    bool have_first_mismatch_ = false;
    bool prev_busy_ = false;
    bool have_pending_xfer_ = false;
    uint64_t expected_done_ts_ = 0;

    uint64_t mismatches_ = 0;
    uint64_t comparisons_ = 0;
    uint64_t transfers_ = 0;
    uint64_t ignored_writes_ = 0;
    uint64_t completions_ = 0;
    uint64_t irqs_ = 0;
    uint64_t irq_en_transfers_ = 0;
    uint64_t writes_16bit_ = 0;
    uint64_t busy_0_to_1_ = 0;
    uint64_t busy_1_to_0_ = 0;
    uint64_t cnt_reads_ = 0;
    uint64_t cnt_reads_busy_ = 0;
    uint64_t data_reads_ = 0;
    uint64_t data_reads_busy_ = 0;
    uint64_t cnt_writes_ = 0;
    uint64_t total_lateness_ = 0;
    uint64_t max_lateness_ = 0;
    uint64_t xfer_hash_ = 1469598103934665603ull;
    std::array<uint64_t, 4> dev_transfers_ {};
    std::array<uint64_t, 4> dev_irq_en_ {};
    std::array<uint64_t, 4> dev_cnt_writes_ {};
    std::array<uint64_t, 256> fw_cmd_counts_ {};
};

// NTR_SPI=native: ntr::Spi is the authority. melonDS's SPIHost logic is skipped entirely (its
// proof counters stay at zero), and melonDS's own register fields become a one-way mirror that
// this class writes through after every decision -- so SPIHost::DoSavestate and the three device
// DoSavestates are unchanged, and a savestate load is adopted by pulling the restored fields back.
//
// Inputs stay melonDS's: the touch coordinates come from NDS::TouchScreen into melonDS's TSC and
// are pulled in before each transfer, and a mic conversion reads melonDS's Mic exactly where
// melonDS's TSC would, so the sample stream advances identically.
class SpiNative {
public:
    SpiNative(melonDS::NDS* nds, bool is_dsi, const uint8_t* fw_data, size_t fw_size);
    ~SpiNative();
    SpiNative(const SpiNative&) = delete;
    SpiNative& operator=(const SpiNative&) = delete;

    static void on_write_cnt(void* ctx, uint16_t val);
    static void on_write_data(void* ctx, uint8_t val, uint64_t timestamp);
    static uint8_t on_read_data(void* ctx);
    static void on_transfer_done(void* ctx, uint64_t timestamp);
    static void on_reset(void* ctx);

    // Host input, fed with raw screen coordinates by the runtime's touch path.
    void set_touch_coords(uint16_t x, uint16_t y);

    // Mirror. push happens after every decision; pull adopts what a savestate restored.
    void sync_from_nds();
    // Returns non-zero if melonDS's own SPI path ran at all (see DmaNative::finish).
    int finish();

    uint64_t cnt_writes() const { return cnt_writes_; }
    uint64_t transfers() const { return transfers_; }
    uint64_t completions() const { return completions_; }
    uint64_t data_reads() const { return data_reads_; }
    uint64_t irqs() const { return irqs_; }
    uint64_t mic_conversions() const { return mic_conversions_; }
    const std::array<uint64_t, 4>& dev_transfers() const { return dev_transfers_; }

private:
    void write_through();
    void pull_inputs(uint8_t val);
    void detach();

    melonDS::NDS* nds_ = nullptr;
    Spi spi_;
    bool detached_ = false;
    bool reported_ = false;
    uint64_t cnt_writes_ = 0, transfers_ = 0, completions_ = 0, data_reads_ = 0, irqs_ = 0;
    uint64_t mic_conversions_ = 0;
    uint64_t busy_0_to_1_ = 0, busy_1_to_0_ = 0;
    std::array<uint64_t, 4> dev_transfers_ {};
};

}  // namespace ntr

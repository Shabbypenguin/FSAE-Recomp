#pragma once

#include <cstdint>
#include <vector>

#include "rtc.hpp"

namespace melonDS { class NDS; }

namespace ntr {

// Shadow comparator for ntr::Rtc against melonDS::RTC (NTR_RTC=shadow).
// Off by default; never mutates emulator state.
class RtcShadow {
public:
    explicit RtcShadow(const uint64_t* frames);
    ~RtcShadow();
    RtcShadow(const RtcShadow&) = delete;
    RtcShadow& operator=(const RtcShadow&) = delete;

    void seed_from_ref(uint16_t io, uint8_t input, uint32_t input_bit, uint32_t input_pos,
                       const uint8_t* output, uint32_t output_bit, uint32_t output_pos,
                       uint8_t cur_cmd,
                       const void* ref_state, uint32_t ref_state_size,
                       int32_t timer_error, uint32_t clock_count);

    static void on_write(void* ctx, uint16_t val, bool byte, uint16_t rcnt, uint64_t timestamp, int console_type,
                         uint16_t ref_io, uint8_t ref_input, uint32_t ref_input_bit, uint32_t ref_input_pos,
                         const uint8_t* ref_output, uint32_t ref_output_bit, uint32_t ref_output_pos,
                         uint8_t ref_cur_cmd,
                         const void* ref_state, uint32_t ref_state_size,
                         int32_t ref_timer_error, uint32_t ref_clock_count);
    static void on_clock_timer(void* ctx, uint32_t param, uint16_t rcnt, uint64_t timestamp, int console_type,
                               uint16_t ref_io, uint8_t ref_input, uint32_t ref_input_bit, uint32_t ref_input_pos,
                               const uint8_t* ref_output, uint32_t ref_output_bit, uint32_t ref_output_pos,
                               uint8_t ref_cur_cmd,
                               const void* ref_state, uint32_t ref_state_size,
                               int32_t ref_timer_error, uint32_t ref_clock_count);
    static void on_irq_raise(void* ctx, uint8_t irq, uint64_t timestamp);

    int finish_compare();

    uint64_t mismatches() const { return mismatches_; }
    uint64_t write_comparisons() const { return write_comparisons_; }
    uint64_t tick_comparisons() const { return tick_comparisons_; }
    uint64_t irq_comparisons() const { return irq_comparisons_; }
    uint64_t state_comparisons() const { return state_comparisons_; }

private:
    void detach();
    void fail_mismatch(const char* what, uint64_t shadow_val, uint64_t ref_val, const char* detail = nullptr);
    void compare_state(uint16_t ref_io, uint8_t ref_input, uint32_t ref_input_bit, uint32_t ref_input_pos,
                       const uint8_t* ref_output, uint32_t ref_output_bit, uint32_t ref_output_pos,
                       uint8_t ref_cur_cmd,
                       const void* ref_state, uint32_t ref_state_size,
                       int32_t ref_timer_error, uint32_t ref_clock_count);
    void check_irqs(const std::vector<Rtc::IrqEvent>& shadow_irqs);

    const uint64_t* frames_ = nullptr;
    Rtc rtc_;
    std::vector<Rtc::IrqEvent> pending_irqs_; // reference IRQs collected via on_irq_raise

    bool detached_ = false;
    bool reported_ = false;
    bool have_first_mismatch_ = false;

    uint64_t mismatches_ = 0;
    uint64_t write_comparisons_ = 0;
    uint64_t tick_comparisons_ = 0;
    uint64_t irq_comparisons_ = 0;
    uint64_t state_comparisons_ = 0;
};


// Native authority mode for NTR_RTC=native.
// Owns RTC serial/state/clock decisions and IRQ raises; melonDS's RTC logic is skipped.
// melonDS RTC fields remain the storage of record (write-through) so DoSavestate works unchanged.
class RtcNative {
public:
    explicit RtcNative(melonDS::NDS* nds);
    ~RtcNative();
    RtcNative(const RtcNative&) = delete;
    RtcNative& operator=(const RtcNative&) = delete;

    static void on_write(void* ctx, uint16_t val, bool byte, uint16_t rcnt, uint64_t timestamp, int console_type);
    static void on_clock_timer(void* ctx, uint32_t param, uint16_t rcnt, uint64_t timestamp, int console_type);
    static void on_reset(void* ctx);

    void sync_from_nds();
    int finish();

    uint64_t write_calls() const { return write_calls_; }
    uint64_t tick_calls() const { return tick_calls_; }
    uint64_t irqs_raised() const { return irqs_raised_; }

private:
    void write_through();
    void detach();

    melonDS::NDS* nds_ = nullptr;
    Rtc rtc_;
    std::vector<Rtc::IrqEvent> irqs_;
    bool detached_ = false;
    bool reported_ = false;
    uint64_t write_calls_ = 0;
    uint64_t tick_calls_ = 0;
    uint64_t irqs_raised_ = 0;
};

}  // namespace ntr
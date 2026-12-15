#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace ntr {

// Pure DS RTC model mirroring melonDS::RTC (serial register protocol, date/time counters,
// 32768 Hz clock timer, IRQ raise). melonDS-free so it can be unit-tested ROM-free.
//
// Scheduling (NDS.ScheduleEvent) and host persistence (Platform::WriteDateTime) are
// intentionally omitted; the model reproduces state transitions and IRQ decisions only.
class Rtc {
public:
    struct StateData {
        uint8_t StatusReg1 = 0;
        uint8_t StatusReg2 = 0;
        uint8_t DateTime[7] = {};
        uint8_t Alarm1[3] = {};
        uint8_t Alarm2[3] = {};
        uint8_t ClockAdjust = 0;
        uint8_t FreeReg = 0;

        uint8_t IRQFlag = 0;

        uint32_t MinuteCount = 0;
        uint8_t FOUT1 = 0;
        uint8_t FOUT2 = 0;
        uint8_t AlarmDate1[3] = {};
        uint8_t AlarmDate2[3] = {};
    };

    struct IrqEvent {
        uint8_t irq;       // IRQ bit mask passed to SetIRQ (0x10 or 0x20)
        uint64_t timestamp;
    };

    Rtc() { reset(); }

    void reset();

    // Mirrors melonDS::RTC::Reset() (preserves date/time/state; resets serial+clock+schedule).
    // Returns the delay (in 33513982Hz cycles) until the next tick.
    int32_t reset_runtime();

    // Serial bus IO (mirrors melonDS::RTC::Write). consoleType: 0=DS, 1=DSi.
    // rcnt is the ARM7 RCNT value used by SetIRQ to decide CPU IRQ delivery.
    void write(uint16_t val, bool byte, uint16_t rcnt, uint64_t timestamp,
               int console_type, std::vector<IrqEvent>& out_irqs);

    // 32768 Hz clock tick (mirrors melonDS::RTC::ClockTimer).
    // Returns the delay (in 33513982Hz cycles) until the next tick, for scheduling.
    int32_t clock_timer(uint32_t param, uint16_t rcnt, uint64_t timestamp,
                        int console_type, std::vector<IrqEvent>& out_irqs);

    // Compute next-tick delay and update TimerError. Returns delay.
    int32_t schedule_timer(bool first);

    // Seed from reference state (for shadow install).
    void seed(uint16_t io, uint8_t input, uint32_t input_bit, uint32_t input_pos,
              const uint8_t* output, uint32_t output_bit, uint32_t output_pos,
              uint8_t cur_cmd,
              const void* state, uint32_t state_size,
              int32_t timer_error, uint32_t clock_count);

    // Accessors for shadow comparison.
    uint16_t io() const { return io_; }
    uint8_t input() const { return input_; }
    uint32_t input_bit() const { return input_bit_; }
    uint32_t input_pos() const { return input_pos_; }
    const uint8_t* output() const { return output_; }
    uint32_t output_bit() const { return output_bit_; }
    uint32_t output_pos() const { return output_pos_; }
    uint8_t cur_cmd() const { return cur_cmd_; }
    void set_irq(uint8_t irq, uint16_t rcnt, uint64_t timestamp, std::vector<IrqEvent>& out_irqs);
    void clear_irq(uint8_t irq);
    StateData& state() { return state_; }
    const StateData& state() const { return state_; }
    int32_t timer_error() const { return timer_error_; }
    uint32_t clock_count() const { return clock_count_; }

    static constexpr uint32_t kStateSize = sizeof(StateData);

private:
    void reset_state();

    uint8_t bcd(uint8_t val) const;
    uint8_t from_bcd(uint8_t val) const;
    uint8_t bcd_increment(uint8_t val) const;
    uint8_t bcd_sanitize(uint8_t val, uint8_t vmin, uint8_t vmax) const;

    void process_irq(int type, uint16_t rcnt, uint64_t timestamp, int console_type, std::vector<IrqEvent>& out_irqs);

    uint8_t days_in_month() const;
    void count_year();
    void count_month();
    void check_end_of_month();
    void count_day();
    void count_hour();
    void count_minute();
    void count_second(uint16_t rcnt, uint64_t timestamp, int console_type, std::vector<IrqEvent>& out_irqs);

    void write_date_time(int num, uint8_t val);
    void cmd_read(int console_type);
    void cmd_write(uint8_t val, uint16_t rcnt, uint64_t timestamp, int console_type, std::vector<IrqEvent>& out_irqs);
    void byte_in(uint8_t val, uint16_t rcnt, uint64_t timestamp, int console_type, std::vector<IrqEvent>& out_irqs);

    uint16_t io_ = 0;

    uint8_t input_ = 0;
    uint32_t input_bit_ = 0;
    uint32_t input_pos_ = 0;

    uint8_t output_[8] = {};
    uint32_t output_bit_ = 0;
    uint32_t output_pos_ = 0;

    uint8_t cur_cmd_ = 0;

    StateData state_ {};

    int32_t timer_error_ = 0;
    uint32_t clock_count_ = 0;
};

}  // namespace ntr

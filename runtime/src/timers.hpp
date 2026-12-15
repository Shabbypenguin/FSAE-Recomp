#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace ntr {

// Pure DS timer model for both CPUs (4 timers each: tid 0..3 = ARM9, 4..7 = ARM7).
// melonDS-free so it can be unit-tested ROM-free.
//
// Uses the same 16.10 fixed-point counter representation and loop-iteration granularity
// as melonDS::NDS::RunTimers (no sub-iteration event scheduling).
class Timers {
public:
    static constexpr uint32_t kNumTimers = 8;
    static constexpr uint32_t kIrqTimer0 = 3;
    static constexpr int32_t kPrescalerShifts[4] = {0, 6, 8, 10};

    struct TimerState {
        uint16_t reload = 0;
        uint16_t cnt = 0;
        uint32_t counter = 0;      // 16.10 fixed-point
        uint32_t cycle_shift = 10; // 10 - kPrescalerShifts[cnt & 3]
    };

    struct IrqEvent {
        uint32_t cpu;
        uint32_t irq;
        uint64_t timestamp;
    };

    Timers() { reset(); }

    void reset();
    void load_state(const TimerState* timers, const uint8_t* check_mask);

    void write_reload(uint32_t tid, uint16_t reload);
    void write_cnt(uint32_t tid, uint16_t cnt);

    // Advance all non-cascaded enabled timers for `cpu` by `cycles` (at `timestamp`),
    // appending any raised timer IRQs to `out_irqs`.
    void run_timers(uint32_t cpu, int32_t cycles, uint64_t timestamp, std::vector<IrqEvent>& out_irqs);

    const TimerState& timer(uint32_t tid) const { return timers_[tid]; }
    uint16_t counter_u16(uint32_t tid) const { return uint16_t(timers_[tid].counter >> 10); }
    uint8_t check_mask(uint32_t cpu) const { return check_mask_[cpu & 1]; }

private:
    void run_timer(uint32_t tid, int32_t cycles, uint64_t timestamp, std::vector<IrqEvent>& out_irqs);
    void handle_overflow(uint32_t tid, uint64_t timestamp, std::vector<IrqEvent>& out_irqs);

    std::array<TimerState, kNumTimers> timers_ {};
    uint8_t check_mask_[2] {};
};

}  // namespace ntr

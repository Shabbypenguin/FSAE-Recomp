#include "timers.hpp"

namespace ntr {

void Timers::reset() {
    for (auto& t : timers_) {
        t.reload = 0;
        t.cnt = 0;
        t.counter = 0;
        t.cycle_shift = 10;
    }
    check_mask_[0] = 0;
    check_mask_[1] = 0;
}

void Timers::write_reload(uint32_t tid, uint16_t reload) {
    if (tid >= kNumTimers) return;
    timers_[tid].reload = reload;
}

void Timers::write_cnt(uint32_t tid, uint16_t cnt) {
    if (tid >= kNumTimers) return;
    TimerState& t = timers_[tid];
    const uint16_t cur_start = uint16_t(t.cnt & (1u << 7));
    const uint16_t new_start = uint16_t(cnt & (1u << 7));

    t.cnt = cnt;
    t.cycle_shift = uint32_t(10 - kPrescalerShifts[cnt & 0x03]);

    if (!cur_start && new_start) {
        t.counter = uint32_t(t.reload) << 10;
    }

    const uint32_t cpu = tid >> 2;
    const uint8_t bit = uint8_t(1u << (tid & 0x03));
    if ((cnt & 0x84) == 0x80) {
        check_mask_[cpu] |= bit;
    } else {
        check_mask_[cpu] &= uint8_t(~bit);
    }
}

void Timers::handle_overflow(uint32_t tid, uint64_t timestamp, std::vector<IrqEvent>& out_irqs) {
    TimerState* t = &timers_[tid];

    t->counter += uint32_t(t->reload) << 10;
    if (t->cnt & (1u << 6)) {
        out_irqs.push_back({tid >> 2, kIrqTimer0 + (tid & 0x03), timestamp});
    }

    if ((tid & 0x03) == 3) return;

    for (;;) {
        tid++;
        t = &timers_[tid];

        if ((t->cnt & 0x84) != 0x84) break;

        t->counter += (1u << 10);
        if (!(t->counter >> 26)) break;

        // Matches melonDS quirk: cascaded reload assigns rather than adds.
        t->counter = uint32_t(t->reload) << 10;
        if (t->cnt & (1u << 6)) {
            out_irqs.push_back({tid >> 2, kIrqTimer0 + (tid & 0x03), timestamp});
        }

        if ((tid & 0x03) == 3) break;
    }
}

void Timers::run_timer(uint32_t tid, int32_t cycles, uint64_t timestamp, std::vector<IrqEvent>& out_irqs) {
    TimerState& t = timers_[tid];
    t.counter += uint32_t(cycles << t.cycle_shift);
    while (t.counter >> 26) {
        t.counter -= (1u << 26);
        handle_overflow(tid, timestamp, out_irqs);
    }
}

void Timers::run_timers(uint32_t cpu, int32_t cycles, uint64_t timestamp, std::vector<IrqEvent>& out_irqs) {
    if (cpu > 1) return;
    out_irqs.clear();
    const uint8_t mask = check_mask_[cpu];
    const uint32_t base = cpu << 2;
    if (mask & 0x1) run_timer(base + 0, cycles, timestamp, out_irqs);
    if (mask & 0x2) run_timer(base + 1, cycles, timestamp, out_irqs);
    if (mask & 0x4) run_timer(base + 2, cycles, timestamp, out_irqs);
    if (mask & 0x8) run_timer(base + 3, cycles, timestamp, out_irqs);
}

void Timers::load_state(const TimerState* timers, const uint8_t* check_mask) {
    if (!timers) return;
    for (uint32_t i = 0; i < kNumTimers; i++) timers_[i] = timers[i];
    if (check_mask) { check_mask_[0] = check_mask[0]; check_mask_[1] = check_mask[1]; }
}

}  // namespace ntr

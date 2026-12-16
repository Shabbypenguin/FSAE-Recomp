#pragma once

#include <array>
#include <cstdint>
#include <set>
#include <vector>

#include "timers.hpp"

namespace melonDS { class NDS; }

namespace ntr {

// Shadow comparator for ntr::Timers against melonDS::NDS::RunTimers (NTR_TIMERS=shadow).
// Off by default; never mutates emulator state.
// Runtime refuses to start NTR_TIMERS=shadow when NTR_STATE_TEST is set or KQ9E_NET_ROLLBACK != "0".
class TimerShadow {
public:
    explicit TimerShadow(const uint64_t* frames);
    ~TimerShadow();
    TimerShadow(const TimerShadow&) = delete;
    TimerShadow& operator=(const TimerShadow&) = delete;

    static void on_write_reload(void* ctx, uint32_t tid, uint16_t reload);
    static void on_write_cnt(void* ctx, uint32_t tid, uint16_t cnt,
                             uint32_t ref_counter, uint16_t ref_reload, uint16_t ref_cnt);
    static void on_irq_raise(void* ctx, uint32_t cpu, uint32_t irq, uint64_t timestamp);
    static void on_run_timers(void* ctx, uint32_t cpu, int32_t cycles, uint64_t timestamp,
                              const uint32_t* ref_counters, const uint16_t* ref_reloads, const uint16_t* ref_cnts);

    int finish_compare();

    uint64_t mismatches() const { return mismatches_; }
    uint64_t run_calls() const { return run_calls_; }
    uint64_t timer_comparisons() const { return timer_comparisons_; }
    uint64_t irq_comparisons() const { return irq_comparisons_; }

private:
    struct TimerUsage {
        bool ever_enabled = false;
        uint8_t prescaler_mask = 0;  // bit i = prescaler i (0=1,1=64,2=256,3=1024) used while enabled
        bool ever_cascade = false;
        bool ever_irq_en = false;
        uint64_t cnt_writes = 0;
        uint64_t reload_writes = 0;
        uint64_t irqs = 0;
        std::set<uint16_t> reloads;
    };

    void detach();
    void fail_mismatch(uint32_t tid, const char* what, uint64_t shadow_val, uint64_t ref_val,
                       const char* detail = nullptr);
    void check_irqs(uint32_t cpu);

    const uint64_t* frames_ = nullptr;
    Timers timers_;
    std::vector<Timers::IrqEvent> pending_irqs_;
    std::vector<Timers::IrqEvent> shadow_irqs_;

    bool detached_ = false;
    bool reported_ = false;
    bool have_first_mismatch_ = false;

    uint64_t mismatches_ = 0;
    uint64_t run_calls_ = 0;
    uint64_t timer_comparisons_ = 0;
    uint64_t cnt_writes_compared_ = 0;
    uint64_t irq_comparisons_ = 0;
    uint64_t irq_hash_ = 1469598103934665603ull;
    std::array<TimerUsage, Timers::kNumTimers> usage_ {};
};

// Native authority mode for NTR_TIMERS=native.
// Owns all 8 timer registers, counters, cascade, and IRQ raises; melonDS's RunTimers body is skipped.
class TimerNative {
public:
    explicit TimerNative(melonDS::NDS* nds);
    ~TimerNative();
    TimerNative(const TimerNative&) = delete;
    TimerNative& operator=(const TimerNative&) = delete;

    static void on_write_reload(void* ctx, uint32_t tid, uint16_t reload);
    static void on_write_cnt(void* ctx, uint32_t tid, uint16_t cnt);
    static uint16_t on_get_counter(void* ctx, uint32_t tid);
    static uint16_t on_get_cnt(void* ctx, uint32_t tid);
    static void on_run_timers(void* ctx, uint32_t cpu, int32_t cycles, uint64_t timestamp);

    int finish();
    void sync_from_nds();

    uint64_t run_calls() const { return run_calls_; }
    uint64_t irqs() const { return irqs_; }
    uint64_t irq_hash() const { return irq_hash_; }

private:
    void detach();

    melonDS::NDS* nds_ = nullptr;
    Timers timers_;
    std::vector<Timers::IrqEvent> irqs_buf_;
    bool detached_ = false;
    bool reported_ = false;
    uint64_t run_calls_ = 0;
    uint64_t irqs_ = 0;
    uint64_t irq_hash_ = 1469598103934665603ull;
};

}  // namespace ntr

#include "timer_shadow.hpp"

#include <cstdio>

#include "NDS.h"
#include "runtime_internal.hpp"

namespace ntr {

namespace {
inline uint64_t fnv1a_u64(uint64_t h, uint64_t v) {
    for (int i = 0; i < 8; i++) {
        h ^= (v >> (i * 8)) & 0xFFu;
        h *= 1099511628211ull;
    }
    return h;
}
inline uint64_t fnv1a_u32(uint64_t h, uint32_t v) {
    for (int i = 0; i < 4; i++) {
        h ^= (v >> (i * 8)) & 0xFFu;
        h *= 1099511628211ull;
    }
    return h;
}
}  // namespace

TimerShadow::TimerShadow(const uint64_t* frames) : frames_(frames) {}

TimerShadow::~TimerShadow() {
    detach();
}

void TimerShadow::detach() {
    if (detached_) return;
    if (melonDS::NtrTimer.ctx == this) {
        melonDS::NtrTimer.ctx = nullptr;
        melonDS::NtrTimer.write_reload = nullptr;
        melonDS::NtrTimer.write_cnt = nullptr;
        melonDS::NtrTimer.irq_raise = nullptr;
        melonDS::NtrTimer.run_timers = nullptr;
    }
    detached_ = true;
}

void TimerShadow::fail_mismatch(uint32_t tid, const char* what, uint64_t shadow_val, uint64_t ref_val,
                                const char* detail) {
    mismatches_++;
    if (!have_first_mismatch_) {
        have_first_mismatch_ = true;
        const uint64_t frame = frames_ ? (*frames_ + 1) : 0;
        const uint32_t cpu = tid >> 2;
        const uint32_t idx = tid & 0x03;
        if (detail && detail[0]) {
            ntr::log("TIMER shadow MISMATCH frame=%llu cpu=%u timer=%u (tid=%u) field=%s shadow=0x%llx melonds=0x%llx (%s)\n",
                     (unsigned long long)frame, cpu, idx, tid, what,
                     (unsigned long long)shadow_val, (unsigned long long)ref_val, detail);
        } else {
            ntr::log("TIMER shadow MISMATCH frame=%llu cpu=%u timer=%u (tid=%u) field=%s shadow=0x%llx melonds=0x%llx\n",
                     (unsigned long long)frame, cpu, idx, tid, what,
                     (unsigned long long)shadow_val, (unsigned long long)ref_val);
        }
    }
}

void TimerShadow::check_irqs(uint32_t cpu) {
    const uint32_t tid_base = cpu << 2;
    if (shadow_irqs_.size() != pending_irqs_.size()) {
        fail_mismatch(tid_base, "irq_count", shadow_irqs_.size(), pending_irqs_.size(),
                      shadow_irqs_.size() > pending_irqs_.size() ? "shadow raised extra IRQ"
                                                                 : "melonds raised extra IRQ");
        pending_irqs_.clear();
        return;
    }
    for (size_t i = 0; i < shadow_irqs_.size(); i++) {
        const auto& s = shadow_irqs_[i];
        const auto& r = pending_irqs_[i];
        const uint32_t tid = tid_base + ((r.irq >= Timers::kIrqTimer0) ? (r.irq - Timers::kIrqTimer0) : 0);
        irq_comparisons_++;
        irq_hash_ = fnv1a_u64(fnv1a_u32(fnv1a_u32(irq_hash_, r.cpu), r.irq), r.timestamp);
        if (tid < Timers::kNumTimers) usage_[tid].irqs++;
        if (s.cpu != r.cpu) {
            fail_mismatch(tid, "irq_cpu", s.cpu, r.cpu, "wrong CPU");
        } else if (s.irq != r.irq) {
            fail_mismatch(tid, "irq_num", s.irq, r.irq, "wrong timer IRQ number");
        } else if (s.timestamp != r.timestamp) {
            fail_mismatch(tid, "irq_timestamp", s.timestamp, r.timestamp, "wrong timestamp at timer IRQ");
        }
    }
    pending_irqs_.clear();
}

void TimerShadow::on_write_reload(void* ctx, uint32_t tid, uint16_t reload) {
    auto* self = static_cast<TimerShadow*>(ctx);
    if (!self || tid >= Timers::kNumTimers) return;
    self->timers_.write_reload(tid, reload);
    self->usage_[tid].reload_writes++;
    self->usage_[tid].reloads.insert(reload);
}

void TimerShadow::on_write_cnt(void* ctx, uint32_t tid, uint16_t cnt,
                               uint32_t ref_counter, uint16_t ref_reload, uint16_t ref_cnt) {
    auto* self = static_cast<TimerShadow*>(ctx);
    if (!self || tid >= Timers::kNumTimers) return;
    self->timers_.write_cnt(tid, cnt);
    self->cnt_writes_compared_++;

    TimerUsage& u = self->usage_[tid];
    u.cnt_writes++;
    if (cnt & 0x80) {
        u.ever_enabled = true;
        u.prescaler_mask |= uint8_t(1u << (cnt & 0x03));
        if (cnt & 0x04) u.ever_cascade = true;
        if (cnt & 0x40) u.ever_irq_en = true;
    }

    const auto& t = self->timers_.timer(tid);
    if (t.counter != ref_counter)
        self->fail_mismatch(tid, "Counter@write_cnt", t.counter, ref_counter);
    if (t.reload != ref_reload)
        self->fail_mismatch(tid, "Reload@write_cnt", t.reload, ref_reload);
    if (t.cnt != ref_cnt)
        self->fail_mismatch(tid, "Cnt@write_cnt", t.cnt, ref_cnt);
}

void TimerShadow::on_irq_raise(void* ctx, uint32_t cpu, uint32_t irq, uint64_t timestamp) {
    auto* self = static_cast<TimerShadow*>(ctx);
    if (!self) return;
    self->pending_irqs_.push_back({cpu, irq, timestamp});
}

void TimerShadow::on_run_timers(void* ctx, uint32_t cpu, int32_t cycles, uint64_t timestamp,
                                const uint32_t* ref_counters, const uint16_t* ref_reloads, const uint16_t* ref_cnts) {
    auto* self = static_cast<TimerShadow*>(ctx);
    if (!self || cpu > 1) return;

    self->timers_.run_timers(cpu, cycles, timestamp, self->shadow_irqs_);
    self->run_calls_++;

    const uint32_t base = cpu << 2;
    for (uint32_t i = 0; i < 4; i++) {
        const uint32_t tid = base + i;
        const auto& t = self->timers_.timer(tid);
        self->timer_comparisons_++;
        if (t.counter != ref_counters[i])
            self->fail_mismatch(tid, "Counter", t.counter, ref_counters[i]);
        if (t.reload != ref_reloads[i])
            self->fail_mismatch(tid, "Reload", t.reload, ref_reloads[i]);
        if (t.cnt != ref_cnts[i])
            self->fail_mismatch(tid, "Cnt", t.cnt, ref_cnts[i]);
    }

    self->check_irqs(cpu);
}

int TimerShadow::finish_compare() {
    detach();
    if (reported_) {
        return (mismatches_ == 0 && run_calls_ > 0 && timer_comparisons_ > 0) ? 0 : 1;
    }
    reported_ = true;

    const char* reason = nullptr;
    if (mismatches_ > 0) {
        reason = "mismatch";
    } else if (run_calls_ == 0 || timer_comparisons_ == 0) {
        reason = "zero compared ticks";
    }

    if (reason) {
        ntr::log("TIMER shadow finish_compare: FAIL (%s): run_calls=%llu timer_cmp=%llu "
                 "cnt_writes=%llu irqs=%llu mismatches=%llu\n",
                 reason,
                 (unsigned long long)run_calls_,
                 (unsigned long long)timer_comparisons_,
                 (unsigned long long)cnt_writes_compared_,
                 (unsigned long long)irq_comparisons_,
                 (unsigned long long)mismatches_);
        return 1;
    }

    ntr::log("TIMER shadow finish_compare: PASS: run_calls=%llu melonds_run_timer_calls=%llu timer_cmp=%llu "
             "cnt_writes=%llu irqs=%llu irq_hash=%016llx mismatches=0\n",
             (unsigned long long)run_calls_,
             (unsigned long long)melonDS::NtrTimer.melonds_run_timer_calls,
             (unsigned long long)timer_comparisons_,
             (unsigned long long)cnt_writes_compared_,
             (unsigned long long)irq_comparisons_,
             (unsigned long long)irq_hash_);
    const int presc_vals[4] = {1, 64, 256, 1024};
    for (uint32_t tid = 0; tid < Timers::kNumTimers; tid++) {
        const TimerUsage& u = usage_[tid];
        char pbuf[64] = "";
        int pos = 0;
        for (int p = 0; p < 4; p++) {
            if (u.prescaler_mask & (1u << p)) {
                pos += std::snprintf(pbuf + pos, sizeof(pbuf) - size_t(pos), "%s%d", pos ? "," : "", presc_vals[p]);
            }
        }
        ntr::log("  cpu%u TM%u: enabled=%d prescalers=[%s] cascade=%d irq_en=%d "
                 "cnt_w=%llu rel_w=%llu irqs=%llu distinct_reloads=%zu\n",
                 tid >> 2, tid & 0x03,
                 u.ever_enabled ? 1 : 0, pbuf,
                 u.ever_cascade ? 1 : 0,
                 u.ever_irq_en ? 1 : 0,
                 (unsigned long long)u.cnt_writes,
                 (unsigned long long)u.reload_writes,
                 (unsigned long long)u.irqs,
                 u.reloads.size());
    }
    return 0;
}

TimerNative::TimerNative(melonDS::NDS* nds) : nds_(nds) {}

TimerNative::~TimerNative() {
    detach();
}

void TimerNative::detach() {
    if (detached_) return;
    if (melonDS::NtrTimer.ctx == this) {
        melonDS::NtrTimer.ctx = nullptr;
        melonDS::NtrTimer.native = false;
        melonDS::NtrTimer.native_write_reload = nullptr;
        melonDS::NtrTimer.native_write_cnt = nullptr;
        melonDS::NtrTimer.native_get_counter = nullptr;
        melonDS::NtrTimer.native_get_cnt = nullptr;
        melonDS::NtrTimer.native_run_timers = nullptr;
    }
    detached_ = true;
}

void TimerNative::on_write_reload(void* ctx, uint32_t tid, uint16_t reload) {
    auto* self = static_cast<TimerNative*>(ctx);
    self->timers_.write_reload(tid, reload);
    if (self->nds_ && tid < Timers::kNumTimers) {
        const auto& t = self->timers_.timer(tid);
        self->nds_->Timers[tid].Reload = t.reload;
        self->nds_->Timers[tid].Cnt = t.cnt;
        self->nds_->Timers[tid].Counter = t.counter;
        self->nds_->Timers[tid].CycleShift = t.cycle_shift;
    }
}

void TimerNative::on_write_cnt(void* ctx, uint32_t tid, uint16_t cnt) {
    auto* self = static_cast<TimerNative*>(ctx);
    self->timers_.write_cnt(tid, cnt);
    if (self->nds_ && tid < Timers::kNumTimers) {
        const auto& t = self->timers_.timer(tid);
        self->nds_->Timers[tid].Reload = t.reload;
        self->nds_->Timers[tid].Cnt = t.cnt;
        self->nds_->Timers[tid].Counter = t.counter;
        self->nds_->Timers[tid].CycleShift = t.cycle_shift;
        static_cast<RecompNDS*>(self->nds_)->timer_check_mask()[tid >> 2] = self->timers_.check_mask(tid >> 2);
    }
}

uint16_t TimerNative::on_get_counter(void* ctx, uint32_t tid) {
    return static_cast<TimerNative*>(ctx)->timers_.counter_u16(tid);
}

uint16_t TimerNative::on_get_cnt(void* ctx, uint32_t tid) {
    return static_cast<TimerNative*>(ctx)->timers_.timer(tid).cnt;
}

void TimerNative::on_run_timers(void* ctx, uint32_t cpu, int32_t cycles, uint64_t timestamp) {
    auto* self = static_cast<TimerNative*>(ctx);
    self->timers_.run_timers(cpu, cycles, timestamp, self->irqs_buf_);
    if (self->nds_) {
        const uint32_t base = (cpu & 1u) << 2;
        for (uint32_t i = 0; i < 4; i++) {
            const uint32_t tid = base + i;
            const auto& t = self->timers_.timer(tid);
            self->nds_->Timers[tid].Reload = t.reload;
            self->nds_->Timers[tid].Cnt = t.cnt;
            self->nds_->Timers[tid].Counter = t.counter;
            self->nds_->Timers[tid].CycleShift = t.cycle_shift;
        }
        static_cast<RecompNDS*>(self->nds_)->timer_check_mask()[cpu & 1] = self->timers_.check_mask(cpu & 1);
    }
    self->run_calls_++;
    for (const auto& ev : self->irqs_buf_) {
        self->nds_->SetIRQ(ev.cpu, ev.irq);
        self->irqs_++;
        self->irq_hash_ = fnv1a_u64(fnv1a_u32(fnv1a_u32(self->irq_hash_, ev.cpu), ev.irq), ev.timestamp);
    }
}

void TimerNative::sync_from_nds() {
    if (!nds_) return;
    Timers::TimerState ts[Timers::kNumTimers];
    for (uint32_t tid = 0; tid < Timers::kNumTimers; tid++) {
        ts[tid].reload = nds_->Timers[tid].Reload;
        ts[tid].cnt = nds_->Timers[tid].Cnt;
        ts[tid].counter = nds_->Timers[tid].Counter;
        ts[tid].cycle_shift = nds_->Timers[tid].CycleShift;
    }
    timers_.load_state(ts, static_cast<RecompNDS*>(nds_)->timer_check_mask());
}

int TimerNative::finish() {
    const uint64_t melonds_calls = melonDS::NtrTimer.melonds_run_timer_calls;
    detach();
    if (reported_) return 0;
    reported_ = true;
    ntr::log("TIMER native: native_run_calls=%llu melonds_run_timer_calls=%llu irqs=%llu irq_hash=%016llx\n",
             (unsigned long long)run_calls_,
             (unsigned long long)melonds_calls,
             (unsigned long long)irqs_,
             (unsigned long long)irq_hash_);
    if (melonds_calls != 0) {
        ntr::log("TIMER native: FAIL (melonDS still ran the timer: %llu calls)\n", (unsigned long long)melonds_calls);
        return 1;
    }
    return 0;
}

}  // namespace ntr

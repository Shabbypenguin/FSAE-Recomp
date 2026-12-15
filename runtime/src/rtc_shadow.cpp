#include "rtc_shadow.hpp"

#include <cstdio>
#include <cstring>

#include "runtime_internal.hpp"
#include "RTC.h"

namespace ntr {

RtcShadow::RtcShadow(const uint64_t* frames) : frames_(frames) {}

RtcShadow::~RtcShadow() {
    detach();
}

void RtcShadow::detach() {
    if (detached_) return;
    if (melonDS::NtrRtc.ctx == this) {
        melonDS::NtrRtc.ctx = nullptr;
        melonDS::NtrRtc.write = nullptr;
        melonDS::NtrRtc.clock_timer = nullptr;
        melonDS::NtrRtc.irq_raise = nullptr;
    }
    detached_ = true;
}

void RtcShadow::seed_from_ref(uint16_t io, uint8_t input, uint32_t input_bit, uint32_t input_pos,
                              const uint8_t* output, uint32_t output_bit, uint32_t output_pos,
                              uint8_t cur_cmd,
                              const void* ref_state, uint32_t ref_state_size,
                              int32_t timer_error, uint32_t clock_count) {
    rtc_.seed(io, input, input_bit, input_pos,
              output, output_bit, output_pos,
              cur_cmd, ref_state, ref_state_size,
              timer_error, clock_count);
}

void RtcShadow::fail_mismatch(const char* what, uint64_t shadow_val, uint64_t ref_val, const char* detail) {
    mismatches_++;
    if (!have_first_mismatch_) {
        have_first_mismatch_ = true;
        const uint64_t frame = frames_ ? (*frames_ + 1) : 0;
        if (detail && detail[0]) {
            ntr::log("RTC shadow MISMATCH frame=%llu field=%s shadow=0x%llx melonds=0x%llx (%s)\n",
                     (unsigned long long)frame, what,
                     (unsigned long long)shadow_val, (unsigned long long)ref_val, detail);
        } else {
            ntr::log("RTC shadow MISMATCH frame=%llu field=%s shadow=0x%llx melonds=0x%llx\n",
                     (unsigned long long)frame, what,
                     (unsigned long long)shadow_val, (unsigned long long)ref_val);
        }
    }
}

void RtcShadow::compare_state(uint16_t ref_io, uint8_t ref_input, uint32_t ref_input_bit, uint32_t ref_input_pos,
                              const uint8_t* ref_output, uint32_t ref_output_bit, uint32_t ref_output_pos,
                              uint8_t ref_cur_cmd,
                              const void* ref_state, uint32_t ref_state_size,
                              int32_t ref_timer_error, uint32_t ref_clock_count) {
    state_comparisons_++;

    if (rtc_.io() != ref_io) fail_mismatch("io", rtc_.io(), ref_io);
    if (rtc_.input() != ref_input) fail_mismatch("input", rtc_.input(), ref_input);
    if (rtc_.input_bit() != ref_input_bit) fail_mismatch("input_bit", rtc_.input_bit(), ref_input_bit);
    if (rtc_.input_pos() != ref_input_pos) fail_mismatch("input_pos", rtc_.input_pos(), ref_input_pos);
    if (rtc_.output_bit() != ref_output_bit) fail_mismatch("output_bit", rtc_.output_bit(), ref_output_bit);
    if (rtc_.output_pos() != ref_output_pos) fail_mismatch("output_pos", rtc_.output_pos(), ref_output_pos);
    if (rtc_.cur_cmd() != ref_cur_cmd) fail_mismatch("cur_cmd", rtc_.cur_cmd(), ref_cur_cmd);

    for (int i = 0; i < 8; i++) {
        const uint8_t sv = rtc_.output()[i];
        const uint8_t rv = ref_output ? ref_output[i] : 0;
        if (sv != rv) {
            char name[32];
            std::snprintf(name, sizeof(name), "output[%d]", i);
            fail_mismatch(name, sv, rv);
        }
    }

    if (ref_state && ref_state_size == Rtc::kStateSize) {
        const uint8_t* s = reinterpret_cast<const uint8_t*>(&rtc_.state());
        const uint8_t* r = static_cast<const uint8_t*>(ref_state);
        if (std::memcmp(s, r, Rtc::kStateSize) != 0) {
            for (uint32_t i = 0; i < Rtc::kStateSize; i++) {
                if (s[i] != r[i]) {
                    char name[64];
                    std::snprintf(name, sizeof(name), "state.byte[%u]", i);
                    fail_mismatch(name, s[i], r[i], "StateData differs");
                    break;
                }
            }
            const Rtc::StateData* rs = static_cast<const Rtc::StateData*>(ref_state);
            const Rtc::StateData& ss = rtc_.state();
            if (ss.StatusReg1 != rs->StatusReg1) fail_mismatch("StatusReg1", ss.StatusReg1, rs->StatusReg1);
            if (ss.StatusReg2 != rs->StatusReg2) fail_mismatch("StatusReg2", ss.StatusReg2, rs->StatusReg2);
            if (ss.IRQFlag != rs->IRQFlag) fail_mismatch("IRQFlag", ss.IRQFlag, rs->IRQFlag);
            for (int i = 0; i < 7; i++) {
                if (ss.DateTime[i] != rs->DateTime[i]) {
                    char name[32]; std::snprintf(name, sizeof(name), "DateTime[%d]", i);
                    fail_mismatch(name, ss.DateTime[i], rs->DateTime[i]);
                }
            }
            if (ss.MinuteCount != rs->MinuteCount) fail_mismatch("MinuteCount", ss.MinuteCount, rs->MinuteCount);
            if (ss.ClockAdjust != rs->ClockAdjust) fail_mismatch("ClockAdjust", ss.ClockAdjust, rs->ClockAdjust);
            if (ss.FreeReg != rs->FreeReg) fail_mismatch("FreeReg", ss.FreeReg, rs->FreeReg);
            if (ss.FOUT1 != rs->FOUT1) fail_mismatch("FOUT1", ss.FOUT1, rs->FOUT1);
            if (ss.FOUT2 != rs->FOUT2) fail_mismatch("FOUT2", ss.FOUT2, rs->FOUT2);
        }
    } else {
        fail_mismatch("state.size", ref_state_size, Rtc::kStateSize, "unexpected StateData size");
    }

    if (rtc_.timer_error() != ref_timer_error) fail_mismatch("timer_error", (uint64_t)(uint32_t)rtc_.timer_error(), (uint64_t)(uint32_t)ref_timer_error);
    if (rtc_.clock_count() != ref_clock_count) fail_mismatch("clock_count", rtc_.clock_count(), ref_clock_count);
}

void RtcShadow::check_irqs(const std::vector<Rtc::IrqEvent>& shadow_irqs) {
    if (shadow_irqs.size() != pending_irqs_.size()) {
        fail_mismatch("irq_count", shadow_irqs.size(), pending_irqs_.size(),
                      shadow_irqs.size() > pending_irqs_.size() ? "shadow raised extra IRQ" : "melonds raised extra IRQ");
        pending_irqs_.clear();
        return;
    }
    for (size_t i = 0; i < shadow_irqs.size(); i++) {
        const auto& s = shadow_irqs[i];
        const auto& r = pending_irqs_[i];
        irq_comparisons_++;
        if (s.irq != r.irq) fail_mismatch("irq_mask", s.irq, r.irq, "wrong RTC IRQ bit");
        if (s.timestamp != r.timestamp) fail_mismatch("irq_timestamp", s.timestamp, r.timestamp, "wrong timestamp at RTC IRQ");
    }
    pending_irqs_.clear();
}

void RtcShadow::on_write(void* ctx, uint16_t val, bool byte, uint16_t rcnt, uint64_t timestamp, int console_type,
                         uint16_t ref_io, uint8_t ref_input, uint32_t ref_input_bit, uint32_t ref_input_pos,
                         const uint8_t* ref_output, uint32_t ref_output_bit, uint32_t ref_output_pos,
                         uint8_t ref_cur_cmd,
                         const void* ref_state, uint32_t ref_state_size,
                         int32_t ref_timer_error, uint32_t ref_clock_count) {
    auto* self = static_cast<RtcShadow*>(ctx);
    if (!self) return;

    std::vector<Rtc::IrqEvent> shadow_irqs;
    self->rtc_.write(val, byte, rcnt, timestamp, console_type, shadow_irqs);
    self->write_comparisons_++;
    self->compare_state(ref_io, ref_input, ref_input_bit, ref_input_pos,
                        ref_output, ref_output_bit, ref_output_pos,
                        ref_cur_cmd, ref_state, ref_state_size,
                        ref_timer_error, ref_clock_count);
    self->check_irqs(shadow_irqs);
}

void RtcShadow::on_clock_timer(void* ctx, uint32_t param, uint16_t rcnt, uint64_t timestamp, int console_type,
                               uint16_t ref_io, uint8_t ref_input, uint32_t ref_input_bit, uint32_t ref_input_pos,
                               const uint8_t* ref_output, uint32_t ref_output_bit, uint32_t ref_output_pos,
                               uint8_t ref_cur_cmd,
                               const void* ref_state, uint32_t ref_state_size,
                               int32_t ref_timer_error, uint32_t ref_clock_count) {
    auto* self = static_cast<RtcShadow*>(ctx);
    if (!self) return;

    std::vector<Rtc::IrqEvent> shadow_irqs;
    self->rtc_.clock_timer(param, rcnt, timestamp, console_type, shadow_irqs);
    self->tick_comparisons_++;
    self->compare_state(ref_io, ref_input, ref_input_bit, ref_input_pos,
                        ref_output, ref_output_bit, ref_output_pos,
                        ref_cur_cmd, ref_state, ref_state_size,
                        ref_timer_error, ref_clock_count);
    self->check_irqs(shadow_irqs);
}

void RtcShadow::on_irq_raise(void* ctx, uint8_t irq, uint64_t timestamp) {
    auto* self = static_cast<RtcShadow*>(ctx);
    if (!self) return;
    self->pending_irqs_.push_back({irq, timestamp});
}

int RtcShadow::finish_compare() {
    detach();
    if (reported_) {
        return (mismatches_ == 0 && state_comparisons_ > 0) ? 0 : 1;
    }
    reported_ = true;

    const char* reason = nullptr;
    if (mismatches_ > 0) {
        reason = "mismatch";
    } else if (state_comparisons_ == 0) {
        reason = "zero comparisons";
    }

    if (reason) {
        ntr::log("RTC shadow finish_compare: FAIL (%s): writes=%llu ticks=%llu state_cmp=%llu irqs=%llu mismatches=%llu\n",
                 reason,
                 (unsigned long long)write_comparisons_,
                 (unsigned long long)tick_comparisons_,
                 (unsigned long long)state_comparisons_,
                 (unsigned long long)irq_comparisons_,
                 (unsigned long long)mismatches_);
        return 1;
    }

    ntr::log("RTC shadow finish_compare: PASS: writes=%llu ticks=%llu state_cmp=%llu irqs=%llu mismatches=0\n",
             (unsigned long long)write_comparisons_,
             (unsigned long long)tick_comparisons_,
             (unsigned long long)state_comparisons_,
             (unsigned long long)irq_comparisons_);
    const auto& st = rtc_.state();
    ntr::log("  date=%02x-%02x-%02x dow=%02x time=%02x:%02x:%02x StatusReg1=0x%02x StatusReg2=0x%02x IRQFlag=0x%02x ClockCount=%u TimerError=%d\n",
             st.DateTime[0], st.DateTime[1], st.DateTime[2], st.DateTime[3],
             st.DateTime[4], st.DateTime[5], st.DateTime[6],
             st.StatusReg1, st.StatusReg2, st.IRQFlag,
             (unsigned)rtc_.clock_count(), (int)rtc_.timer_error());
    ntr::log("  serial: io=0x%04x cur_cmd=0x%02x input_pos=%u output_pos=%u input_bit=%u output_bit=%u\n",
             rtc_.io(), rtc_.cur_cmd(), (unsigned)rtc_.input_pos(), (unsigned)rtc_.output_pos(),
             (unsigned)rtc_.input_bit(), (unsigned)rtc_.output_bit());
    return 0;
}


// ---- RtcNative ----

RtcNative::RtcNative(melonDS::NDS* nds) : nds_(nds) {}

RtcNative::~RtcNative() {
    detach();
}

void RtcNative::detach() {
    if (detached_) return;
    if (melonDS::NtrRtc.ctx == this) {
        melonDS::NtrRtc.ctx = nullptr;
        melonDS::NtrRtc.native = false;
        melonDS::NtrRtc.native_write = nullptr;
        melonDS::NtrRtc.native_clock_timer = nullptr;
        melonDS::NtrRtc.native_reset = nullptr;
    }
    detached_ = true;
}

void RtcNative::write_through() {
    const auto& st = rtc_.state();
    melonDS::RTC::StateData ms {};
    static_assert(sizeof(ms) == Rtc::kStateSize, "RTC StateData size must match");
    std::memcpy(&ms, &st, sizeof(ms));
    nds_->RTC.NtrSetRawState(rtc_.io(), rtc_.input(), rtc_.input_bit(), rtc_.input_pos(),
                             rtc_.output(), rtc_.output_bit(), rtc_.output_pos(),
                             rtc_.cur_cmd(), ms, rtc_.timer_error(), rtc_.clock_count());
}

void RtcNative::sync_from_nds() {
    melonDS::RTC::StateData ms {};
    nds_->RTC.GetState(ms);
    rtc_.seed(nds_->RTC.GetIO(), nds_->RTC.GetInput(), nds_->RTC.GetInputBit(), nds_->RTC.GetInputPos(),
              nds_->RTC.GetOutput(), nds_->RTC.GetOutputBit(), nds_->RTC.GetOutputPos(),
              nds_->RTC.GetCurCmd(), &ms, (uint32_t)sizeof(ms),
              nds_->RTC.GetTimerError(), nds_->RTC.GetClockCount());
}

void RtcNative::on_write(void* ctx, uint16_t val, bool byte, uint16_t rcnt, uint64_t timestamp, int console_type) {
    auto* self = static_cast<RtcNative*>(ctx);
    self->irqs_.clear();
    self->rtc_.write(val, byte, rcnt, timestamp, console_type, self->irqs_);
    self->write_calls_++;
    self->write_through();
    for (const auto& ev : self->irqs_) {
        (void)ev;
        self->nds_->SetIRQ(1, melonDS::IRQ_RTC);
        self->irqs_raised_++;
    }
}

void RtcNative::on_clock_timer(void* ctx, uint32_t param, uint16_t rcnt, uint64_t timestamp, int console_type) {
    auto* self = static_cast<RtcNative*>(ctx);
    self->irqs_.clear();
    const int32_t delay = self->rtc_.clock_timer(param, rcnt, timestamp, console_type, self->irqs_);
    self->tick_calls_++;
    self->write_through();
    for (const auto& ev : self->irqs_) {
        (void)ev;
        self->nds_->SetIRQ(1, melonDS::IRQ_RTC);
        self->irqs_raised_++;
    }
    self->nds_->ScheduleEvent(melonDS::Event_RTC, true, delay, 0, 0);
}

void RtcNative::on_reset(void* ctx) {
    auto* self = static_cast<RtcNative*>(ctx);
    // Mirror melonDS::RTC::Reset(): preserve date/time State, reset serial + clock + schedule.
    const int32_t delay = self->rtc_.reset_runtime();
    self->write_through();
    // Same as melonDS ScheduleTimer(true): !first == false.
    self->nds_->ScheduleEvent(melonDS::Event_RTC, false, delay, 0, 0);
}

int RtcNative::finish() {
    const uint64_t melonds_writes = melonDS::NtrRtc.melonds_write_calls;
    const uint64_t melonds_ticks = melonDS::NtrRtc.melonds_clock_timer_calls;
    detach();
    if (reported_) return 0;
    reported_ = true;
    ntr::log("RTC native: native_writes=%llu native_ticks=%llu native_irqs=%llu melonds_write_calls=%llu melonds_clock_timer_calls=%llu\n",
             (unsigned long long)write_calls_,
             (unsigned long long)tick_calls_,
             (unsigned long long)irqs_raised_,
             (unsigned long long)melonds_writes,
             (unsigned long long)melonds_ticks);
    const auto& st = rtc_.state();
    ntr::log("  date=%02x-%02x-%02x dow=%02x time=%02x:%02x:%02x StatusReg1=0x%02x StatusReg2=0x%02x IRQFlag=0x%02x ClockCount=%u TimerError=%d\n",
             st.DateTime[0], st.DateTime[1], st.DateTime[2], st.DateTime[3],
             st.DateTime[4], st.DateTime[5], st.DateTime[6],
             st.StatusReg1, st.StatusReg2, st.IRQFlag,
             (unsigned)rtc_.clock_count(), (int)rtc_.timer_error());
    ntr::log("  serial: io=0x%04x cur_cmd=0x%02x input_pos=%u output_pos=%u input_bit=%u output_bit=%u\n",
             rtc_.io(), rtc_.cur_cmd(), (unsigned)rtc_.input_pos(), (unsigned)rtc_.output_pos(),
             (unsigned)rtc_.input_bit(), (unsigned)rtc_.output_bit());
    if (melonds_writes != 0 || melonds_ticks != 0) {
        ntr::log("RTC native: FAIL (melonDS still wrote/ticked: writes=%llu ticks=%llu)\n",
                 (unsigned long long)melonds_writes, (unsigned long long)melonds_ticks);
        return 1;
    }
    return 0;
}

}  // namespace ntr

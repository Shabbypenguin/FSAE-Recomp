#include "lcd_shadow.hpp"

#include <cstdio>

#include "GPU.h"
#include "runtime_internal.hpp"

namespace ntr {

LcdShadow::~LcdShadow() {
    detach();
}

void LcdShadow::detach() {
    if (detached_) return;
    if (melonDS::NtrLcd.ctx == this) {
        melonDS::NtrLcd.ctx = nullptr;
        melonDS::NtrLcd.start_frame = nullptr;
        melonDS::NtrLcd.irq_raise = nullptr;
        melonDS::NtrLcd.dma_start = nullptr;
        melonDS::NtrLcd.dma_check = nullptr;
        melonDS::NtrLcd.dma_stop = nullptr;
        melonDS::NtrLcd.dispstat_write = nullptr;
        melonDS::NtrLcd.dispstat_write_raw = nullptr;
        melonDS::NtrLcd.vcount_write = nullptr;
        melonDS::NtrLcd.start_scanline = nullptr;
        melonDS::NtrLcd.start_hblank = nullptr;
        melonDS::NtrLcd.display_fifo = nullptr;
        melonDS::NtrLcd.finish_frame = nullptr;
    }
    detached_ = true;
}

void LcdShadow::fail_mismatch(const char* what, uint32_t line, uint64_t shadow_val, uint64_t ref_val,
                              const char* detail) {
    mismatches_++;
    if (!have_first_mismatch_) {
        have_first_mismatch_ = true;
        if (detail && detail[0]) {
            ntr::log("LCD shadow MISMATCH frame=%llu line=%u field=%s shadow=0x%llx melonds=0x%llx (%s)\n",
                     (unsigned long long)frame_idx_, line, what,
                     (unsigned long long)shadow_val, (unsigned long long)ref_val, detail);
        } else {
            ntr::log("LCD shadow MISMATCH frame=%llu line=%u field=%s shadow=0x%llx melonds=0x%llx\n",
                     (unsigned long long)frame_idx_, line, what,
                     (unsigned long long)shadow_val, (unsigned long long)ref_val);
        }
    }
}

void LcdShadow::check_irqs(uint32_t line, const LcdState::StepOutput& out) {
    if (out.irqs.size() != pending_irqs_.size()) {
        fail_mismatch("irq_count", line, out.irqs.size(), pending_irqs_.size(),
                      out.irqs.size() > pending_irqs_.size() ? "shadow raised extra IRQ" : "melonds raised extra IRQ");
        pending_irqs_.clear();
        return;
    }
    for (size_t i = 0; i < out.irqs.size(); i++) {
        const auto& s = out.irqs[i];
        const auto& r = pending_irqs_[i];
        irq_comparisons_++;
        if (r.cpu < 2 && r.irq < 3) irq_counts_[r.cpu][r.irq]++;
        if (s.cpu != r.cpu) {
            fail_mismatch("irq_cpu", line, s.cpu, r.cpu, "wrong CPU");
        } else if (s.irq != r.irq) {
            fail_mismatch("irq_num", line, s.irq, r.irq, "wrong IRQ number");
        } else if (s.vcount != r.vcount) {
            fail_mismatch("irq_vcount", line, s.vcount, r.vcount, "wrong VCount at IRQ");
        } else if (s.timestamp != r.timestamp) {
            fail_mismatch("irq_timestamp", line, s.timestamp, r.timestamp, "wrong SysTimestamp at IRQ");
        }
    }
    pending_irqs_.clear();
}

void LcdShadow::check_dmas(uint32_t line, const LcdState::StepOutput& out) {
    // Bidirectional comparison of CheckDMAs sites (regardless of whether a DMA channel is active).
    if (out.dma_pokes.size() != pending_dmas_.size()) {
        fail_mismatch("dma_poke_count", line, out.dma_pokes.size(), pending_dmas_.size(),
                      out.dma_pokes.size() > pending_dmas_.size() ? "shadow emitted extra DMA poke"
                                                                  : "melonds checked extra DMA poke");
    } else {
        for (size_t i = 0; i < out.dma_pokes.size(); i++) {
            const auto& s = out.dma_pokes[i];
            const auto& r = pending_dmas_[i];
            dma_checks_compared_++;
            dma_checks_by_mode_[r.mode]++;
            if (r.active) dma_active_compared_++;
            if (s.cpu != r.cpu) {
                fail_mismatch("dma_cpu", line, s.cpu, r.cpu, "wrong CPU");
            } else if (s.mode != r.mode) {
                fail_mismatch("dma_mode", line, s.mode, r.mode, "wrong DMA mode");
            } else if (s.vcount != r.vcount) {
                fail_mismatch("dma_vcount", line, s.vcount, r.vcount, "wrong VCount at DMA check");
            } else if (s.timestamp != r.timestamp) {
                fail_mismatch("dma_timestamp", line, s.timestamp, r.timestamp, "wrong SysTimestamp at DMA check");
            }
        }
    }

    // Bidirectional comparison of StopDMAs(0, 0x03) and StopDMAs(0, 0x04).
    if (out.stop_dma_03 != pending_stop_03_) {
        fail_mismatch("dma_stop_03", line, out.stop_dma_03 ? 1 : 0, pending_stop_03_ ? 1 : 0,
                      out.stop_dma_03 ? "shadow stopped DMA 0x03 unexpectedly" : "melonds stopped DMA 0x03 unexpectedly");
    } else if (out.stop_dma_03) {
        dma_stops_compared_++;
    }
    if (out.stop_dma_04 != pending_stop_04_) {
        fail_mismatch("dma_stop_04", line, out.stop_dma_04 ? 1 : 0, pending_stop_04_ ? 1 : 0,
                      out.stop_dma_04 ? "shadow stopped DMA 0x04 unexpectedly" : "melonds stopped DMA 0x04 unexpectedly");
    } else if (out.stop_dma_04) {
        dma_stops_compared_++;
    }

    pending_dmas_.clear();
    pending_stop_03_ = false;
    pending_stop_04_ = false;
}

void LcdShadow::on_start_frame(void* ctx, uint64_t /*timestamp*/) {
    auto* self = static_cast<LcdShadow*>(ctx);
    if (!self) return;
    self->pending_irqs_.clear();
    self->pending_dmas_.clear();
    self->pending_stop_03_ = false;
    self->pending_stop_04_ = false;
}

void LcdShadow::on_irq_raise(void* ctx, uint32_t cpu, uint32_t irq, uint16_t vcount, uint64_t timestamp) {
    auto* self = static_cast<LcdShadow*>(ctx);
    if (!self) return;
    self->pending_irqs_.push_back({cpu, irq, vcount, timestamp});
}

void LcdShadow::on_dma_check(void* ctx, uint32_t cpu, uint32_t mode, uint16_t vcount, uint64_t timestamp, bool active) {
    auto* self = static_cast<LcdShadow*>(ctx);
    if (!self) return;
    self->pending_dmas_.push_back({cpu, mode, vcount, timestamp, active});
}

void LcdShadow::on_dma_stop(void* ctx, uint32_t cpu, uint32_t mode, uint16_t vcount, uint64_t /*timestamp*/) {
    auto* self = static_cast<LcdShadow*>(ctx);
    if (!self) return;
    if (cpu == 0 && mode == 0x03) {
        self->pending_stop_03_ = true;
    } else if (cpu == 0 && mode == 0x04) {
        self->pending_stop_04_ = true;
    } else {
        self->fail_mismatch("dma_stop_unknown", vcount, 0, mode, "unexpected StopDMAs mode");
    }
}

void LcdShadow::on_dispstat_write_raw(void* ctx, uint32_t cpu, uint16_t val, uint16_t mask,
                                      uint16_t ref_dispstat, uint16_t ref_vmatch) {
    auto* self = static_cast<LcdShadow*>(ctx);
    if (!self || cpu > 1) return;
    self->state_.set_dispstat(cpu, val, mask);
    self->dispstat_writes_compared_++;
    if (self->state_.dispstat(cpu) != ref_dispstat) {
        self->fail_mismatch(cpu == 0 ? "DispStat[0]@write" : "DispStat[1]@write",
                            self->state_.vcount(), self->state_.dispstat(cpu), ref_dispstat);
    }
    if (self->state_.vmatch(cpu) != ref_vmatch) {
        self->fail_mismatch(cpu == 0 ? "VMatch[0]@write" : "VMatch[1]@write",
                            self->state_.vcount(), self->state_.vmatch(cpu), ref_vmatch);
    }
}

void LcdShadow::on_vcount_write(void* ctx, uint16_t val, uint16_t mask) {
    auto* self = static_cast<LcdShadow*>(ctx);
    if (!self) return;
    self->state_.set_vcount(val, mask);
    self->vcount_writes_++;
}

void LcdShadow::on_start_scanline(void* ctx, uint32_t line, uint16_t ref_vcount, uint16_t ref_d0, uint16_t ref_d1,
                                  uint16_t ref_vm0, uint16_t ref_vm1, uint64_t timestamp) {
    auto* self = static_cast<LcdShadow*>(ctx);
    if (!self) return;
    self->state_.start_scanline(line, timestamp, self->step_);
    self->scanline_comparisons_++;

    if (self->state_.vcount() != ref_vcount)
        self->fail_mismatch("VCount", line, self->state_.vcount(), ref_vcount);
    if (self->state_.dispstat(0) != ref_d0)
        self->fail_mismatch("DispStat[0]", line, self->state_.dispstat(0), ref_d0);
    if (self->state_.dispstat(1) != ref_d1)
        self->fail_mismatch("DispStat[1]", line, self->state_.dispstat(1), ref_d1);
    if (self->state_.vmatch(0) != ref_vm0)
        self->fail_mismatch("VMatch[0]", line, self->state_.vmatch(0), ref_vm0);
    if (self->state_.vmatch(1) != ref_vm1)
        self->fail_mismatch("VMatch[1]", line, self->state_.vmatch(1), ref_vm1);

    self->check_irqs(line, self->step_);
    self->check_dmas(line, self->step_);
}

void LcdShadow::on_start_hblank(void* ctx, uint32_t line, uint16_t ref_vcount, uint16_t ref_d0, uint16_t ref_d1,
                                uint64_t timestamp) {
    auto* self = static_cast<LcdShadow*>(ctx);
    if (!self) return;
    self->state_.start_hblank(line, timestamp, self->step_);
    // The tap fires at the end of melonDS's StartHBlank, so by here melonDS has already done both
    // halves; with nothing executing the DMA in between, running them back to back is equivalent.
    self->state_.hblank_irqs(timestamp, self->step_);
    self->hblank_comparisons_++;

    if (self->state_.vcount() != ref_vcount)
        self->fail_mismatch("VCount@hblank", line, self->state_.vcount(), ref_vcount);
    if (self->state_.dispstat(0) != ref_d0)
        self->fail_mismatch("DispStat[0]@hblank", line, self->state_.dispstat(0), ref_d0);
    if (self->state_.dispstat(1) != ref_d1)
        self->fail_mismatch("DispStat[1]@hblank", line, self->state_.dispstat(1), ref_d1);

    self->check_irqs(line, self->step_);
    self->check_dmas(line, self->step_);
}

void LcdShadow::on_display_fifo(void* ctx, uint32_t x, uint16_t ref_vcount, uint64_t timestamp) {
    auto* self = static_cast<LcdShadow*>(ctx);
    if (!self) return;
    self->state_.display_fifo(x, timestamp, self->step_);
    if (self->state_.vcount() != ref_vcount)
        self->fail_mismatch("VCount@fifo", ref_vcount, self->state_.vcount(), ref_vcount);
    self->check_dmas(ref_vcount, self->step_);
}

void LcdShadow::on_finish_frame(void* ctx, uint32_t /*total_scanlines*/, uint16_t /*dispstat0*/, uint16_t /*dispstat1*/,
                                uint16_t /*vcount*/, uint16_t /*vmatch0*/, uint16_t /*vmatch1*/,
                                uint64_t /*timestamp*/) {
    auto* self = static_cast<LcdShadow*>(ctx);
    if (!self) return;
    self->frame_comparisons_++;
    self->frame_idx_++;
}

int LcdShadow::finish_compare() {
    detach();
    if (reported_) {
        return (mismatches_ == 0 && scanline_comparisons_ > 0 && frame_comparisons_ > 0) ? 0 : 1;
    }
    reported_ = true;

    const char* reason = nullptr;
    if (mismatches_ > 0) {
        reason = "mismatch";
    } else if (scanline_comparisons_ == 0 || frame_comparisons_ == 0) {
        reason = "zero compared ticks";
    }

    const uint32_t modes[] = {0x01, 0x02, 0x03, 0x04, 0x11};
    char dma_chk_buf[160];
    int pos = 0;
    for (uint32_t m : modes) {
        auto it = dma_checks_by_mode_.find(m);
        const uint64_t cnt = (it != dma_checks_by_mode_.end()) ? it->second : 0;
        pos += std::snprintf(dma_chk_buf + pos, sizeof(dma_chk_buf) - size_t(pos),
                             "%s%02x=%llu", pos ? " " : "", m, (unsigned long long)cnt);
    }

    if (reason) {
        ntr::log("LCD shadow finish_compare: FAIL (%s): frames=%llu scanlines=%llu hblanks=%llu "
                 "dispstat_writes=%llu vcount_writes=%llu irqs=%llu dma_checks=%llu dma_stops=%llu "
                 "dma_active=%llu mismatches=%llu\n",
                 reason,
                 (unsigned long long)frame_comparisons_,
                 (unsigned long long)scanline_comparisons_,
                 (unsigned long long)hblank_comparisons_,
                 (unsigned long long)dispstat_writes_compared_,
                 (unsigned long long)vcount_writes_,
                 (unsigned long long)irq_comparisons_,
                 (unsigned long long)dma_checks_compared_,
                 (unsigned long long)dma_stops_compared_,
                 (unsigned long long)dma_active_compared_,
                 (unsigned long long)mismatches_);
        return 1;
    }

    ntr::log("LCD shadow finish_compare: PASS: frames=%llu scanlines=%llu hblanks=%llu "
             "dispstat_writes=%llu vcount_writes=%llu irqs=%llu "
             "(cpu0 vb=%llu hb=%llu vm=%llu; cpu1 vb=%llu hb=%llu vm=%llu) "
             "dma_checks=%llu [%s] dma_stops=%llu dma_active=%llu (%s) mismatches=0\n",
             (unsigned long long)frame_comparisons_,
             (unsigned long long)scanline_comparisons_,
             (unsigned long long)hblank_comparisons_,
             (unsigned long long)dispstat_writes_compared_,
             (unsigned long long)vcount_writes_,
             (unsigned long long)irq_comparisons_,
             (unsigned long long)irq_counts_[0][0],
             (unsigned long long)irq_counts_[0][1],
             (unsigned long long)irq_counts_[0][2],
             (unsigned long long)irq_counts_[1][0],
             (unsigned long long)irq_counts_[1][1],
             (unsigned long long)irq_counts_[1][2],
             (unsigned long long)dma_checks_compared_,
             dma_chk_buf,
             (unsigned long long)dma_stops_compared_,
             (unsigned long long)dma_active_compared_,
             dma_active_compared_ == 0 ? "NO active DMA transfers in this game - vacuous for DMA data"
                                       : "active DMA transfers observed");
    return 0;
}

}  // namespace ntr

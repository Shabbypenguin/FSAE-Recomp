#include "dma_shadow.hpp"

#include <cstdio>

#include "NDS.h"
#include "GPU.h"
#include "GPU3D.h"
#include "NDSCart.h"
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

DmaShadow::DmaShadow(const uint64_t* frames) : frames_(frames) {}

DmaShadow::~DmaShadow() {
    detach();
}

void DmaShadow::detach() {
    if (detached_) return;
    if (melonDS::NtrDma.ctx == this) {
        melonDS::NtrDma.ctx = nullptr;
        melonDS::NtrDma.write_src = nullptr;
        melonDS::NtrDma.write_dst = nullptr;
        melonDS::NtrDma.write_cnt = nullptr;
        melonDS::NtrDma.start = nullptr;
        melonDS::NtrDma.stop_if_needed = nullptr;
        melonDS::NtrDma.stall_if_running = nullptr;
        melonDS::NtrDma.begin_run = nullptr;
        melonDS::NtrDma.unit_transfer = nullptr;
        melonDS::NtrDma.irq_raise = nullptr;
        melonDS::NtrDma.end_run = nullptr;
    }
    detached_ = true;
}

void DmaShadow::fail_mismatch(uint32_t id, const char* what, uint64_t shadow_val, uint64_t ref_val,
                              const char* detail) {
    mismatches_++;
    if (!have_first_mismatch_) {
        have_first_mismatch_ = true;
        const uint64_t frame = frames_ ? (*frames_ + 1) : 0;
        const uint32_t cpu = id >> 2;
        const uint32_t ch = id & 3u;
        if (detail && detail[0]) {
            ntr::log("DMA shadow MISMATCH frame=%llu cpu=%u ch=%u (id=%u) field=%s shadow=0x%llx melonds=0x%llx (%s)\n",
                     (unsigned long long)frame, cpu, ch, id, what,
                     (unsigned long long)shadow_val, (unsigned long long)ref_val, detail);
        } else {
            ntr::log("DMA shadow MISMATCH frame=%llu cpu=%u ch=%u (id=%u) field=%s shadow=0x%llx melonds=0x%llx\n",
                     (unsigned long long)frame, cpu, ch, id, what,
                     (unsigned long long)shadow_val, (unsigned long long)ref_val);
        }
    }
}

void DmaShadow::check_state(uint32_t id, const char* context, const melonDS::NtrDmaState* state) {
    if (!state || id >= Dma::kNumChannels) return;
    comparisons_++;
    const auto& c = dma_.channel(id);

    if (c.src_addr != state->src_addr) fail_mismatch(id, "SrcAddr", c.src_addr, state->src_addr, context);
    if (c.dst_addr != state->dst_addr) fail_mismatch(id, "DstAddr", c.dst_addr, state->dst_addr, context);
    if (c.cnt != state->cnt) fail_mismatch(id, "Cnt", c.cnt, state->cnt, context);
    if (c.start_mode != state->start_mode) fail_mismatch(id, "StartMode", c.start_mode, state->start_mode, context);
    if (c.cur_src_addr != state->cur_src_addr) fail_mismatch(id, "CurSrcAddr", c.cur_src_addr, state->cur_src_addr, context);
    if (c.cur_dst_addr != state->cur_dst_addr) fail_mismatch(id, "CurDstAddr", c.cur_dst_addr, state->cur_dst_addr, context);
    if (c.rem_count != state->rem_count) fail_mismatch(id, "RemCount", c.rem_count, state->rem_count, context);
    if (c.iter_count != state->iter_count) fail_mismatch(id, "IterCount", c.iter_count, state->iter_count, context);
    if (c.src_addr_inc != state->src_addr_inc) fail_mismatch(id, "SrcAddrInc", uint32_t(c.src_addr_inc), uint32_t(state->src_addr_inc), context);
    if (c.dst_addr_inc != state->dst_addr_inc) fail_mismatch(id, "DstAddrInc", uint32_t(c.dst_addr_inc), uint32_t(state->dst_addr_inc), context);
    if (c.running != state->running) fail_mismatch(id, "Running", c.running, state->running, context);
    if (c.in_progress != state->in_progress) fail_mismatch(id, "InProgress", c.in_progress, state->in_progress, context);
    if (c.executing != state->executing) fail_mismatch(id, "Executing", c.executing, state->executing, context);
    if (c.stall != state->stall) fail_mismatch(id, "Stall", c.stall, state->stall, context);
    if (c.is_gxfifo_dma != state->is_gxfifo_dma) fail_mismatch(id, "IsGXFIFODMA", c.is_gxfifo_dma, state->is_gxfifo_dma, context);
}

void DmaShadow::check_irqs(uint32_t id, const char* context) {
    if (shadow_irqs_.size() != pending_irqs_.size()) {
        fail_mismatch(id, "irq_count", shadow_irqs_.size(), pending_irqs_.size(), context);
        shadow_irqs_.clear();
        pending_irqs_.clear();
        return;
    }
    for (size_t i = 0; i < shadow_irqs_.size(); i++) {
        const auto& s = shadow_irqs_[i];
        const auto& r = pending_irqs_[i];
        irq_comparisons_++;
        irq_hash_ = fnv1a_u64(fnv1a_u32(fnv1a_u32(irq_hash_, r.cpu), r.irq), r.timestamp);
        if (id < Dma::kNumChannels) usage_[id].irqs++;
        if (s.cpu != r.cpu) fail_mismatch(id, "irq_cpu", s.cpu, r.cpu, context);
        else if (s.irq != r.irq) fail_mismatch(id, "irq_num", s.irq, r.irq, context);
        else if (s.timestamp != r.timestamp) fail_mismatch(id, "irq_timestamp", s.timestamp, r.timestamp, context);
    }
    shadow_irqs_.clear();
    pending_irqs_.clear();
}

void DmaShadow::on_write_src(void* ctx, uint32_t id, uint32_t val, const melonDS::NtrDmaState* state) {
    auto* self = static_cast<DmaShadow*>(ctx);
    if (!self || id >= Dma::kNumChannels) return;
    self->usage_[id].src_writes++;
    self->dma_.write_src(id, val);
    self->check_state(id, "write_src", state);
}

void DmaShadow::on_write_dst(void* ctx, uint32_t id, uint32_t val, const melonDS::NtrDmaState* state) {
    auto* self = static_cast<DmaShadow*>(ctx);
    if (!self || id >= Dma::kNumChannels) return;
    self->usage_[id].dst_writes++;
    self->dma_.write_dst(id, val);
    self->check_state(id, "write_dst", state);
}

void DmaShadow::on_write_cnt(void* ctx, uint32_t id, uint32_t val, const melonDS::NtrDmaState* state) {
    auto* self = static_cast<DmaShadow*>(ctx);
    if (!self || id >= Dma::kNumChannels) return;
    auto& u = self->usage_[id];
    u.cnt_writes++;
    self->dma_.write_cnt(id, val, false);
    if (val & 0x80000000u) {
        const auto& c = self->dma_.channel(id);
        u.start_mode_mask |= (1u << (c.start_mode & 0x7u));
        if (val & (1u << 25)) u.ever_repeat = true;
        if (val & (1u << 30)) u.ever_irq_en = true;
        if (val & (1u << 26)) u.ever_32bit = true;
    }
    self->check_state(id, "write_cnt", state);
}

void DmaShadow::on_start(void* ctx, uint32_t id, uint64_t /*timestamp*/, const melonDS::NtrDmaState* state) {
    auto* self = static_cast<DmaShadow*>(ctx);
    if (!self || id >= Dma::kNumChannels) return;
    self->starts_++;
    self->usage_[id].starts++;
    self->dma_.start(id);
    if (self->dma_.channel(id).is_gxfifo_dma) {
        self->usage_[id].ever_gxfifo = true;
    }
    self->check_state(id, "start", state);
}

void DmaShadow::on_stop_if_needed(void* ctx, uint32_t id, uint32_t mode, const melonDS::NtrDmaState* state) {
    auto* self = static_cast<DmaShadow*>(ctx);
    if (!self || id >= Dma::kNumChannels) return;
    self->dma_.stop_if_needed(id, mode);
    self->check_state(id, "stop_if_needed", state);
}

void DmaShadow::on_stall_if_running(void* ctx, uint32_t id, const melonDS::NtrDmaState* state) {
    auto* self = static_cast<DmaShadow*>(ctx);
    if (!self || id >= Dma::kNumChannels) return;
    self->dma_.stall_if_running(id);
    self->check_state(id, "stall_if_running", state);
}

void DmaShadow::on_begin_run(void* ctx, uint32_t id, const melonDS::NtrDmaState* state) {
    auto* self = static_cast<DmaShadow*>(ctx);
    if (!self || id >= Dma::kNumChannels) return;
    self->dma_.begin_run(id);
    self->check_state(id, "begin_run", state);
}

void DmaShadow::on_unit_transfer(void* ctx, uint32_t id, uint32_t width_bytes,
                                 uint32_t src_addr, uint32_t dst_addr, uint32_t val) {
    auto* self = static_cast<DmaShadow*>(ctx);
    if (!self || id >= Dma::kNumChannels) return;
    const auto& c = self->dma_.channel(id);
    if (c.cur_src_addr != src_addr) {
        self->fail_mismatch(id, "unit_src_addr", c.cur_src_addr, src_addr, "unit_transfer");
    }
    if (c.cur_dst_addr != dst_addr) {
        self->fail_mismatch(id, "unit_dst_addr", c.cur_dst_addr, dst_addr, "unit_transfer");
    }
    self->unit_transfers_++;
    auto& u = self->usage_[id];
    if (width_bytes == 4) u.units_32++;
    else u.units_16++;
    u.transfer_hash = fnv1a_u32(fnv1a_u32(fnv1a_u32(fnv1a_u32(u.transfer_hash, width_bytes), src_addr), dst_addr), val);
    self->dma_.step_unit(id, width_bytes);
}

void DmaShadow::on_irq_raise(void* ctx, uint32_t cpu, uint32_t irq, uint64_t timestamp) {
    auto* self = static_cast<DmaShadow*>(ctx);
    if (!self) return;
    self->pending_irqs_.push_back({cpu, irq, timestamp});
}

void DmaShadow::on_end_run(void* ctx, uint32_t id, uint64_t timestamp, const melonDS::NtrDmaState* state) {
    auto* self = static_cast<DmaShadow*>(ctx);
    if (!self || id >= Dma::kNumChannels) return;
    self->shadow_irqs_.clear();
    if (self->dma_.end_run(id, timestamp, self->shadow_irqs_)) {
        self->completions_++;
        self->usage_[id].completions++;
    }
    self->check_state(id, "end_run", state);
    self->check_irqs(id, "end_run");
}

int DmaShadow::finish_compare() {
    detach();
    if (reported_) {
        return (mismatches_ == 0 && comparisons_ > 0) ? 0 : 1;
    }
    reported_ = true;

    const char* reason = nullptr;
    if (mismatches_ > 0) {
        reason = "mismatch";
    } else if (comparisons_ == 0) {
        reason = "zero comparisons";
    }

    if (reason) {
        ntr::log("DMA shadow finish_compare: FAIL (%s): comparisons=%llu starts=%llu completions=%llu "
                 "units=%llu irqs=%llu mismatches=%llu\n",
                 reason,
                 (unsigned long long)comparisons_,
                 (unsigned long long)starts_,
                 (unsigned long long)completions_,
                 (unsigned long long)unit_transfers_,
                 (unsigned long long)irq_comparisons_,
                 (unsigned long long)mismatches_);
        return 1;
    }

    ntr::log("DMA shadow finish_compare: PASS: comparisons=%llu starts=%llu completions=%llu "
             "units=%llu irqs=%llu irq_hash=%016llx melonds_start_calls=%llu melonds_run_calls=%llu mismatches=0\n",
             (unsigned long long)comparisons_,
             (unsigned long long)starts_,
             (unsigned long long)completions_,
             (unsigned long long)unit_transfers_,
             (unsigned long long)irq_comparisons_,
             (unsigned long long)irq_hash_,
             (unsigned long long)melonDS::NtrDma.melonds_start_calls,
             (unsigned long long)melonDS::NtrDma.melonds_run_calls);
    for (uint32_t id = 0; id < Dma::kNumChannels; id++) {
        const auto& u = usage_[id];
        char mbuf[64] = "";
        int pos = 0;
        for (uint32_t m = 0; m < 8; m++) {
            if (u.start_mode_mask & (1u << m)) {
                pos += std::snprintf(mbuf + pos, sizeof(mbuf) - size_t(pos), "%s%u", pos ? "," : "", m);
            }
        }
        ntr::log("  cpu%u DMA%u: src_w=%llu dst_w=%llu cnt_w=%llu modes=[%s] repeat=%d irq_en=%d 32b=%d gxfifo=%d "
                 "starts=%llu comp=%llu u16=%llu u32=%llu irqs=%llu xfer_hash=%016llx\n",
                 id >> 2, id & 3u,
                 (unsigned long long)u.src_writes,
                 (unsigned long long)u.dst_writes,
                 (unsigned long long)u.cnt_writes,
                 mbuf,
                 u.ever_repeat ? 1 : 0,
                 u.ever_irq_en ? 1 : 0,
                 u.ever_32bit ? 1 : 0,
                 u.ever_gxfifo ? 1 : 0,
                 (unsigned long long)u.starts,
                 (unsigned long long)u.completions,
                 (unsigned long long)u.units_16,
                 (unsigned long long)u.units_32,
                 (unsigned long long)u.irqs,
                 (unsigned long long)u.transfer_hash);
    }
    return 0;
}

DmaNative::DmaNative(melonDS::NDS* nds) : nds_(nds) {}

DmaNative::~DmaNative() {
    detach();
}

void DmaNative::detach() {
    if (detached_) return;
    if (melonDS::NtrDma.ctx == this) {
        melonDS::NtrDma.ctx = nullptr;
        melonDS::NtrDma.native = false;
        melonDS::NtrDma.native_write_src = nullptr;
        melonDS::NtrDma.native_write_dst = nullptr;
        melonDS::NtrDma.native_write_cnt = nullptr;
        melonDS::NtrDma.native_start = nullptr;
        melonDS::NtrDma.native_stop_if_needed = nullptr;
        melonDS::NtrDma.native_stall_if_running = nullptr;
        melonDS::NtrDma.native_run = nullptr;
    }
    detached_ = true;
}

void DmaNative::sync_from_nds() {
    if (!nds_) return;
    auto* rnds = static_cast<RecompNDS*>(nds_);
    for (uint32_t id = 0; id < Dma::kNumChannels; id++) {
        melonDS::NtrDmaState s {};
        rnds->dma(int(id)).FillNtrState(s);
        Dma::Channel c {};
        c.src_addr = s.src_addr;
        c.dst_addr = s.dst_addr;
        c.cnt = s.cnt;
        c.start_mode = s.start_mode;
        c.cur_src_addr = s.cur_src_addr;
        c.cur_dst_addr = s.cur_dst_addr;
        c.rem_count = s.rem_count;
        c.iter_count = s.iter_count;
        c.src_addr_inc = s.src_addr_inc;
        c.dst_addr_inc = s.dst_addr_inc;
        c.running = s.running;
        c.in_progress = s.in_progress;
        c.executing = s.executing;
        c.stall = s.stall;
        c.is_gxfifo_dma = s.is_gxfifo_dma;
        dma_.set_channel(id, c);
    }
}

void DmaNative::push_channel(uint32_t id) {
    if (!nds_ || id >= Dma::kNumChannels) return;
    const auto& c = dma_.channel(id);
    melonDS::NtrDmaState s {};
    s.src_addr = c.src_addr;
    s.dst_addr = c.dst_addr;
    s.cnt = c.cnt;
    s.start_mode = c.start_mode;
    s.cur_src_addr = c.cur_src_addr;
    s.cur_dst_addr = c.cur_dst_addr;
    s.rem_count = c.rem_count;
    s.iter_count = c.iter_count;
    s.src_addr_inc = c.src_addr_inc;
    s.dst_addr_inc = c.dst_addr_inc;
    s.running = c.running;
    s.in_progress = c.in_progress;
    s.executing = c.executing;
    s.stall = c.stall;
    s.is_gxfifo_dma = c.is_gxfifo_dma;
    static_cast<RecompNDS*>(nds_)->dma(int(id)).ApplyNtrState(s);
}

void DmaNative::on_write_src(void* ctx, uint32_t id, uint32_t val) {
    auto* self = static_cast<DmaNative*>(ctx);
    self->dma_.write_src(id, val);
}

void DmaNative::on_write_dst(void* ctx, uint32_t id, uint32_t val) {
    auto* self = static_cast<DmaNative*>(ctx);
    self->dma_.write_dst(id, val);
}

void DmaNative::on_write_cnt(void* ctx, uint32_t id, uint32_t val) {
    auto* self = static_cast<DmaNative*>(ctx);
    const uint32_t old_cnt = self->dma_.channel(id).cnt;
    self->dma_.write_cnt(id, val, false);
    self->push_channel(id);

    if (!(old_cnt & 0x80000000u) && (val & 0x80000000u)) {
        const auto& c = self->dma_.channel(id);
        if ((c.start_mode & 0x7u) == 0) {
            on_start(ctx, id);
        } else if (c.start_mode == 0x05u || c.start_mode == 0x12u) {
            self->nds_->NDSCartSlots[0]->CheckDMA(c.cpu);
        } else if (c.start_mode == 0x07u) {
            self->nds_->GPU.GPU3D.CheckFIFODMA();
        }
    }
}

void DmaNative::on_start(void* ctx, uint32_t id) {
    auto* self = static_cast<DmaNative*>(ctx);
    if (!self->dma_.start(id)) return;
    self->starts_++;
    self->ch_starts_[id]++;
    self->push_channel(id);
    auto* rnds = static_cast<RecompNDS*>(self->nds_);
    rnds->dma(int(id)).ResetBurstTable();
    const uint32_t cpu = id >> 2;
    const uint32_t num = id & 3u;
    self->nds_->StopCPU(cpu, 1u << num);
}

void DmaNative::on_stop_if_needed(void* ctx, uint32_t id, uint32_t mode) {
    auto* self = static_cast<DmaNative*>(ctx);
    self->dma_.stop_if_needed(id, mode);
    self->push_channel(id);
}

void DmaNative::on_stall_if_running(void* ctx, uint32_t id) {
    auto* self = static_cast<DmaNative*>(ctx);
    self->dma_.stall_if_running(id);
    self->push_channel(id);
}

void DmaNative::on_run(void* ctx, uint32_t id) {
    auto* self = static_cast<DmaNative*>(ctx);
    auto* rnds = static_cast<RecompNDS*>(self->nds_);
    melonDS::DMA& mdma = rnds->dma(int(id));
    const uint32_t cpu = id >> 2;
    const uint32_t num = id & 3u;

    if (cpu == 0) {
        if (self->nds_->ARM9Timestamp >= self->nds_->ARM9Target) return;
    } else {
        if (self->nds_->ARM7Timestamp >= self->nds_->ARM7Target) return;
    }

    self->runs_++;
    bool burststart = (self->dma_.channel(id).running == 2);
    self->dma_.begin_run(id);
    self->push_channel(id);

    const bool is32 = (self->dma_.channel(id).cnt & (1u << 26)) != 0;
    if (cpu == 0) {
        if (!is32) {
            while (self->dma_.channel(id).iter_count > 0 && !self->dma_.channel(id).stall) {
                // The unit about to move, published before the timing query: the shared
                // UnitTimings* read melonDS's channel, not ours.
                const uint32_t src = self->dma_.channel(id).cur_src_addr;
                const uint32_t dst = self->dma_.channel(id).cur_dst_addr;
                mdma.NtrSetUnitAddrs(src, dst);
                self->nds_->ARM9Timestamp += (mdma.UnitTimings9_16(burststart) << self->nds_->ARM9ClockShift);
                burststart = false;
                melonDS::NtrBusOriginScope origin(melonDS::NtrBusOrigin_Dma);
                const uint16_t val = self->nds_->ARM9Read16(src);
                self->nds_->ARM9Write16(dst, val);
                self->dma_.step_unit(id, 2);
                self->units_++;
                self->ch_units_[id]++;
                melonDS::NtrDmaState cur {};
                mdma.FillNtrState(cur);
                // Tripwire, free of charge because the stall check already needs this state:
                // melonDS's channel must still hold the address this unit touched. If a later
                // edit drops the publish above, the timing query silently goes back to using
                // the first unit's address and this counter catches it on the first transfer.
                if (cur.cur_src_addr != src || cur.cur_dst_addr != dst) self->mirror_violations_++;
                if (cur.stall) self->dma_.stall_if_running(id);
                if (self->nds_->ARM9Timestamp >= self->nds_->ARM9Target) break;
            }
        } else {
            while (self->dma_.channel(id).iter_count > 0 && !self->dma_.channel(id).stall) {
                // The unit about to move, published before the timing query: the shared
                // UnitTimings* read melonDS's channel, not ours.
                const uint32_t src = self->dma_.channel(id).cur_src_addr;
                const uint32_t dst = self->dma_.channel(id).cur_dst_addr;
                mdma.NtrSetUnitAddrs(src, dst);
                self->nds_->ARM9Timestamp += (mdma.UnitTimings9_32(burststart) << self->nds_->ARM9ClockShift);
                burststart = false;
                melonDS::NtrBusOriginScope origin(melonDS::NtrBusOrigin_Dma);
                const uint32_t val = self->nds_->ARM9Read32(src);
                self->nds_->ARM9Write32(dst, val);
                self->dma_.step_unit(id, 4);
                self->units_++;
                self->ch_units_[id]++;
                melonDS::NtrDmaState cur {};
                mdma.FillNtrState(cur);
                // Tripwire, free of charge because the stall check already needs this state:
                // melonDS's channel must still hold the address this unit touched. If a later
                // edit drops the publish above, the timing query silently goes back to using
                // the first unit's address and this counter catches it on the first transfer.
                if (cur.cur_src_addr != src || cur.cur_dst_addr != dst) self->mirror_violations_++;
                if (cur.stall) self->dma_.stall_if_running(id);
                if (self->nds_->ARM9Timestamp >= self->nds_->ARM9Target) break;
            }
        }
    } else {
        if (!is32) {
            while (self->dma_.channel(id).iter_count > 0 && !self->dma_.channel(id).stall) {
                // The unit about to move, published before the timing query: the shared
                // UnitTimings* read melonDS's channel, not ours.
                const uint32_t src = self->dma_.channel(id).cur_src_addr;
                const uint32_t dst = self->dma_.channel(id).cur_dst_addr;
                mdma.NtrSetUnitAddrs(src, dst);
                self->nds_->ARM7Timestamp += mdma.UnitTimings7_16(burststart);
                burststart = false;
                melonDS::NtrBusOriginScope origin(melonDS::NtrBusOrigin_Dma);
                const uint16_t val = self->nds_->ARM7Read16(src);
                self->nds_->ARM7Write16(dst, val);
                self->dma_.step_unit(id, 2);
                self->units_++;
                self->ch_units_[id]++;
                melonDS::NtrDmaState cur {};
                mdma.FillNtrState(cur);
                // Tripwire, free of charge because the stall check already needs this state:
                // melonDS's channel must still hold the address this unit touched. If a later
                // edit drops the publish above, the timing query silently goes back to using
                // the first unit's address and this counter catches it on the first transfer.
                if (cur.cur_src_addr != src || cur.cur_dst_addr != dst) self->mirror_violations_++;
                if (cur.stall) self->dma_.stall_if_running(id);
                if (self->nds_->ARM7Timestamp >= self->nds_->ARM7Target) break;
            }
        } else {
            while (self->dma_.channel(id).iter_count > 0 && !self->dma_.channel(id).stall) {
                // The unit about to move, published before the timing query: the shared
                // UnitTimings* read melonDS's channel, not ours.
                const uint32_t src = self->dma_.channel(id).cur_src_addr;
                const uint32_t dst = self->dma_.channel(id).cur_dst_addr;
                mdma.NtrSetUnitAddrs(src, dst);
                self->nds_->ARM7Timestamp += mdma.UnitTimings7_32(burststart);
                burststart = false;
                melonDS::NtrBusOriginScope origin(melonDS::NtrBusOrigin_Dma);
                const uint32_t val = self->nds_->ARM7Read32(src);
                self->nds_->ARM7Write32(dst, val);
                self->dma_.step_unit(id, 4);
                self->units_++;
                self->ch_units_[id]++;
                melonDS::NtrDmaState cur {};
                mdma.FillNtrState(cur);
                // Tripwire, free of charge because the stall check already needs this state:
                // melonDS's channel must still hold the address this unit touched. If a later
                // edit drops the publish above, the timing query silently goes back to using
                // the first unit's address and this counter catches it on the first transfer.
                if (cur.cur_src_addr != src || cur.cur_dst_addr != dst) self->mirror_violations_++;
                if (cur.stall) self->dma_.stall_if_running(id);
                if (self->nds_->ARM7Timestamp >= self->nds_->ARM7Target) break;
            }
        }
    }

    const uint64_t ts = (cpu == 0) ? (self->nds_->ARM9Timestamp >> self->nds_->ARM9ClockShift)
                                   : self->nds_->ARM7Timestamp;
    self->irqs_buf_.clear();
    const bool completed = self->dma_.end_run(id, ts, self->irqs_buf_);
    self->push_channel(id);

    if (!completed) {
        if (self->dma_.channel(id).iter_count == 0) {
            self->nds_->ResumeCPU(cpu, 1u << num);
            if (cpu == 0 && self->dma_.channel(id).start_mode == 0x07u) {
                self->nds_->GPU.GPU3D.CheckFIFODMA();
            }
        }
        return;
    }

    self->completions_++;
    for (const auto& ev : self->irqs_buf_) {
        self->irqs_++;
        self->nds_->SetIRQ(ev.cpu, ev.irq);
    }
    self->nds_->ResumeCPU(cpu, 1u << num);
    const uint32_t mode = self->dma_.channel(id).start_mode;
    if ((cpu == 0 && mode == 0x05u) || (cpu == 1 && mode == 0x12u)) {
        self->nds_->NDSCartSlots[0]->CheckDMA(cpu);
    }
}

int DmaNative::finish() {
    const uint64_t m_starts = melonDS::NtrDma.melonds_start_calls;
    const uint64_t m_runs = melonDS::NtrDma.melonds_run_calls;
    detach();
    if (reported_) return 0;
    reported_ = true;
    ntr::log("DMA native: native_starts=%llu native_runs=%llu native_comp=%llu native_units=%llu "
             "native_irqs=%llu mirror_violations=%llu melonds_start_calls=%llu melonds_run_calls=%llu\n",
             (unsigned long long)starts_,
             (unsigned long long)runs_,
             (unsigned long long)completions_,
             (unsigned long long)units_,
             (unsigned long long)irqs_,
             (unsigned long long)mirror_violations_,
             (unsigned long long)m_starts,
             (unsigned long long)m_runs);
    for (uint32_t id = 0; id < Dma::kNumChannels; id++) {
        if (ch_starts_[id] || ch_units_[id]) {
            ntr::log("  cpu%u DMA%u: starts=%llu units=%llu\n",
                     id >> 2, id & 3u,
                     (unsigned long long)ch_starts_[id],
                     (unsigned long long)ch_units_[id]);
        }
    }
    // A unit timed by an address it did not touch is a wrong timestamp, not a cosmetic mismatch.
    if (mirror_violations_ != 0) {
        ntr::log("DMA native: FAIL (%llu unit(s) were timed with a stale address: melonDS's channel "
                 "did not hold the address the unit touched)\n",
                 (unsigned long long)mirror_violations_);
        return 1;
    }
    // The same contract as RtcNative, IpcNative and TimerNative: melonDS's own path running at all
    // means ntr::Dma was not the authority, and that must fail the run rather than only print.
    if (m_starts != 0 || m_runs != 0) {
        ntr::log("DMA native: FAIL (melonDS's DMA path ran: start_calls=%llu run_calls=%llu)\n",
                 (unsigned long long)m_starts, (unsigned long long)m_runs);
        return 1;
    }
    return 0;
}

}  // namespace ntr

#include "ipc_shadow.hpp"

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

IpcShadow::IpcShadow(const uint64_t* frames) : frames_(frames) {}

IpcShadow::~IpcShadow() {
    detach();
}

void IpcShadow::detach() {
    if (detached_) return;
    if (melonDS::NtrIpc.ctx == this) {
        melonDS::NtrIpc.ctx = nullptr;
        melonDS::NtrIpc.irq_raise = nullptr;
        melonDS::NtrIpc.sync_read = nullptr;
        melonDS::NtrIpc.sync_write = nullptr;
        melonDS::NtrIpc.fifo_cnt_read = nullptr;
        melonDS::NtrIpc.fifo_cnt_write = nullptr;
        melonDS::NtrIpc.fifo_send = nullptr;
        melonDS::NtrIpc.fifo_recv = nullptr;
    }
    detached_ = true;
}

void IpcShadow::fail_mismatch(uint32_t cpu, const char* what, uint64_t shadow_val, uint64_t ref_val,
                              const char* detail) {
    mismatches_++;
    if (!have_first_mismatch_) {
        have_first_mismatch_ = true;
        const uint64_t frame = frames_ ? (*frames_ + 1) : 0;
        if (detail && detail[0]) {
            ntr::log("IPC shadow MISMATCH frame=%llu cpu=%u field=%s shadow=0x%llx melonds=0x%llx (%s)\n",
                     (unsigned long long)frame, cpu, what,
                     (unsigned long long)shadow_val, (unsigned long long)ref_val, detail);
        } else {
            ntr::log("IPC shadow MISMATCH frame=%llu cpu=%u field=%s shadow=0x%llx melonds=0x%llx\n",
                     (unsigned long long)frame, cpu, what,
                     (unsigned long long)shadow_val, (unsigned long long)ref_val);
        }
    }
}

void IpcShadow::check_state(uint32_t cpu, const char* context, const melonDS::NtrIpcState* state) {
    if (!state) return;
    comparisons_++;

    for (uint32_t c = 0; c < Ipc::kNumCpus; c++) {
        const uint16_t s_sync = ipc_.sync_raw(c);
        if (s_sync != state->sync[c]) {
            fail_mismatch(cpu, c == 0 ? "IPCSync9" : "IPCSync7", s_sync, state->sync[c], context);
        }
        const uint16_t s_cnt = ipc_.fifo_cnt_raw(c);
        if (s_cnt != state->fifo_cnt[c]) {
            fail_mismatch(cpu, c == 0 ? "IPCFIFOCnt9" : "IPCFIFOCnt7", s_cnt, state->fifo_cnt[c], context);
        }
        const auto& f = ipc_.fifo(c);
        if (f.level() != state->fifo_level[c]) {
            fail_mismatch(cpu, c == 0 ? "IPCFIFO9.level" : "IPCFIFO7.level",
                          f.level(), state->fifo_level[c], context);
        } else {
            const uint32_t n = f.level();
            for (uint32_t i = 0; i < n; i++) {
                const uint32_t sw = f.peek_at(i);
                const uint32_t rw = state->fifo_words[c][i];
                if (sw != rw) {
                    char buf[48];
                    std::snprintf(buf, sizeof(buf), "%s[%u]", c == 0 ? "IPCFIFO9" : "IPCFIFO7", i);
                    fail_mismatch(cpu, buf, sw, rw, context);
                    break;
                }
            }
        }
        if (state->fifo_level[c] > usage_[c].fifo_max_depth) {
            usage_[c].fifo_max_depth = state->fifo_level[c];
        }
    }
}

void IpcShadow::check_irqs(uint32_t cpu, const char* context) {
    if (shadow_irqs_.size() != pending_irqs_.size()) {
        fail_mismatch(cpu, "irq_count", shadow_irqs_.size(), pending_irqs_.size(), context);
        shadow_irqs_.clear();
        pending_irqs_.clear();
        return;
    }
    for (size_t i = 0; i < shadow_irqs_.size(); i++) {
        const auto& s = shadow_irqs_[i];
        const auto& r = pending_irqs_[i];
        irq_comparisons_++;
        irq_hash_ = fnv1a_u64(fnv1a_u32(fnv1a_u32(irq_hash_, r.cpu), r.irq), r.timestamp);
        if (r.cpu < Ipc::kNumCpus) {
            if (r.irq == Ipc::kIrqIpcSync) usage_[r.cpu].irq_sync++;
            else if (r.irq == Ipc::kIrqIpcSendDone) usage_[r.cpu].irq_send_done++;
            else if (r.irq == Ipc::kIrqIpcRecv) usage_[r.cpu].irq_recv++;
        }
        if (s.cpu != r.cpu) {
            fail_mismatch(cpu, "irq_cpu", s.cpu, r.cpu, context);
        } else if (s.irq != r.irq) {
            fail_mismatch(cpu, "irq_num", s.irq, r.irq, context);
        } else if (s.timestamp != r.timestamp) {
            fail_mismatch(cpu, "irq_timestamp", s.timestamp, r.timestamp, context);
        }
    }
    shadow_irqs_.clear();
    pending_irqs_.clear();
}

void IpcShadow::on_irq_raise(void* ctx, uint32_t cpu, uint32_t irq, uint64_t timestamp) {
    auto* self = static_cast<IpcShadow*>(ctx);
    if (!self) return;
    self->pending_irqs_.push_back({cpu, irq, timestamp});
}

void IpcShadow::on_sync_read(void* ctx, uint32_t cpu, uint32_t width, uint32_t addr, uint32_t ref_val,
                             const melonDS::NtrIpcState* state) {
    auto* self = static_cast<IpcShadow*>(ctx);
    if (!self || cpu > 1) return;
    self->usage_[cpu].sync_reads++;
    const uint32_t s_val = (width == 8) ? self->ipc_.read_sync8(cpu, addr & 1u)
                                        : self->ipc_.read_sync16(cpu);
    if (s_val != ref_val) {
        self->fail_mismatch(cpu, "IPCSYNC_read", s_val, ref_val,
                            width == 8 ? "read8" : (width == 16 ? "read16" : "read32"));
    }
    self->check_state(cpu, "sync_read", state);
}

void IpcShadow::on_sync_write(void* ctx, uint32_t cpu, uint32_t width, uint32_t /*addr*/, uint32_t val,
                              uint64_t timestamp, const melonDS::NtrIpcState* state) {
    auto* self = static_cast<IpcShadow*>(ctx);
    if (!self || cpu > 1) return;
    self->usage_[cpu].sync_writes++;
    self->shadow_irqs_.clear();
    if (width == 8) {
        self->ipc_.write_sync8_hi(cpu, uint8_t(val & 0xFFu), timestamp, self->shadow_irqs_);
    } else {
        self->ipc_.write_sync16(cpu, uint16_t(val & 0xFFFFu), timestamp, self->shadow_irqs_);
    }
    self->check_state(cpu, "sync_write", state);
    self->check_irqs(cpu, "sync_write");
}

void IpcShadow::on_fifo_cnt_read(void* ctx, uint32_t cpu, uint16_t ref_val,
                                 const melonDS::NtrIpcState* state) {
    auto* self = static_cast<IpcShadow*>(ctx);
    if (!self || cpu > 1) return;
    self->usage_[cpu].fifo_cnt_reads++;
    const uint16_t s_val = self->ipc_.read_fifo_cnt(cpu);
    if (s_val != ref_val) {
        self->fail_mismatch(cpu, "IPCFIFOCNT_read", s_val, ref_val, "read16");
    }
    self->check_state(cpu, "fifo_cnt_read", state);
}

void IpcShadow::on_fifo_cnt_write(void* ctx, uint32_t cpu, uint16_t val, uint64_t timestamp,
                                  const melonDS::NtrIpcState* state) {
    auto* self = static_cast<IpcShadow*>(ctx);
    if (!self || cpu > 1) return;
    self->usage_[cpu].fifo_cnt_writes++;
    self->shadow_irqs_.clear();
    self->ipc_.write_fifo_cnt(cpu, val, timestamp, self->shadow_irqs_);
    self->check_state(cpu, "fifo_cnt_write", state);
    self->check_irqs(cpu, "fifo_cnt_write");
}

void IpcShadow::on_fifo_send(void* ctx, uint32_t cpu, uint32_t val, uint64_t timestamp,
                             const melonDS::NtrIpcState* state) {
    auto* self = static_cast<IpcShadow*>(ctx);
    if (!self || cpu > 1) return;
    self->usage_[cpu].fifo_sends++;
    const uint16_t prev_err = self->ipc_.fifo_cnt_raw(cpu) & 0x4000u;
    self->shadow_irqs_.clear();
    self->ipc_.write_fifo_send(cpu, val, timestamp, self->shadow_irqs_);
    if (!prev_err && (self->ipc_.fifo_cnt_raw(cpu) & 0x4000u)) {
        self->usage_[cpu].fifo_errors++;
    }
    self->check_state(cpu, "fifo_send", state);
    self->check_irqs(cpu, "fifo_send");
}

void IpcShadow::on_fifo_recv(void* ctx, uint32_t cpu, uint32_t ref_val, uint64_t timestamp,
                             const melonDS::NtrIpcState* state) {
    auto* self = static_cast<IpcShadow*>(ctx);
    if (!self || cpu > 1) return;
    self->usage_[cpu].fifo_recvs++;
    const uint16_t prev_err = self->ipc_.fifo_cnt_raw(cpu) & 0x4000u;
    self->shadow_irqs_.clear();
    const uint32_t s_val = self->ipc_.read_fifo_recv(cpu, timestamp, self->shadow_irqs_);
    if (!prev_err && (self->ipc_.fifo_cnt_raw(cpu) & 0x4000u)) {
        self->usage_[cpu].fifo_errors++;
    }
    if (s_val != ref_val) {
        self->fail_mismatch(cpu, "IPCFIFORECV_read", s_val, ref_val, "read32");
    }
    self->check_state(cpu, "fifo_recv", state);
    self->check_irqs(cpu, "fifo_recv");
}

int IpcShadow::finish_compare() {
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
        ntr::log("IPC shadow finish_compare: FAIL (%s): comparisons=%llu irqs=%llu mismatches=%llu\n",
                 reason,
                 (unsigned long long)comparisons_,
                 (unsigned long long)irq_comparisons_,
                 (unsigned long long)mismatches_);
        return 1;
    }

    ntr::log("IPC shadow finish_compare: PASS: comparisons=%llu irqs=%llu irq_hash=%016llx mismatches=0\n",
             (unsigned long long)comparisons_,
             (unsigned long long)irq_comparisons_,
             (unsigned long long)irq_hash_);
    // The same two counters NTR_IPC=native reports, so the A/B is on identical numbers: here they
    // are melonDS's real workload, and in native mode they must both be zero.
    ntr::log("  melonDS path: reads=%llu writes=%llu\n",
             (unsigned long long)melonDS::NtrIpc.melonds_read_calls,
             (unsigned long long)melonDS::NtrIpc.melonds_write_calls);
    for (uint32_t c = 0; c < Ipc::kNumCpus; c++) {
        const auto& u = usage_[c];
        ntr::log("  cpu%u: sync_r=%llu sync_w=%llu fifo_cnt_r=%llu fifo_cnt_w=%llu "
                 "fifo_send=%llu fifo_recv=%llu fifo_max_depth=%llu fifo_err=%llu "
                 "irq_sync=%llu irq_send_done=%llu irq_recv=%llu\n",
                 c,
                 (unsigned long long)u.sync_reads,
                 (unsigned long long)u.sync_writes,
                 (unsigned long long)u.fifo_cnt_reads,
                 (unsigned long long)u.fifo_cnt_writes,
                 (unsigned long long)u.fifo_sends,
                 (unsigned long long)u.fifo_recvs,
                 (unsigned long long)u.fifo_max_depth,
                 (unsigned long long)u.fifo_errors,
                 (unsigned long long)u.irq_sync,
                 (unsigned long long)u.irq_send_done,
                 (unsigned long long)u.irq_recv);
    }
    return 0;
}

// ---------------------------------------------------------------------------------------------
// NTR_IPC=native

IpcNative::IpcNative(RecompNDS* nds) : nds_(nds) {}

IpcNative::~IpcNative() { detach(); }

void IpcNative::detach() {
    if (detached_) return;
    detached_ = true;
    melonDS::NtrIpcTap& tap = melonDS::NtrIpc;
    if (tap.ctx == this) {
        tap.native = false;
        tap.ctx = nullptr;
        tap.own_read = nullptr;
        tap.own_write = nullptr;
        tap.own_reset = nullptr;
    }
}

// Adopt melonDS's fields: at attach (after NDS::Reset) and after every savestate load.
void IpcNative::sync_from_nds() {
    RecompNDS::IpcMirror m {};
    nds_->ipc_mirror_load(m);
    Ipc::Fifo f[2];
    for (uint32_t c = 0; c < 2; c++) {
        for (uint32_t i = 0; i < Ipc::kFifoDepth; i++) f[c].entries[i] = m.words[c][i];
        f[c].num_occupied = m.level[c];
        f[c].read_pos = m.read_pos[c];
        f[c].write_pos = m.write_pos[c];
    }
    ipc_.load_state(m.sync, m.fifo_cnt, f);
}

void IpcNative::write_through() {
    RecompNDS::IpcMirror m {};
    for (uint32_t c = 0; c < 2; c++) {
        m.sync[c] = ipc_.sync_raw(c);
        m.fifo_cnt[c] = ipc_.fifo_cnt_raw(c);
        const Ipc::Fifo& f = ipc_.fifo(c);
        for (uint32_t i = 0; i < Ipc::kFifoDepth; i++) m.words[c][i] = f.entries[i];
        m.level[c] = f.num_occupied;
        m.read_pos[c] = f.read_pos;
        m.write_pos[c] = f.write_pos;
    }
    nds_->ipc_mirror_store(m);
}

// The IRQs the model decided on, delivered through melonDS exactly as its own handlers would, and
// re-announced to any observation tap so a ledger sees the same stream in both modes.
void IpcNative::deliver_irqs() {
    const melonDS::NtrIpcTap& tap = melonDS::NtrIpc;
    for (const Ipc::IrqEvent& e : irq_buf_) {
        nds_->SetIRQ(e.cpu, e.irq);
        irqs_++;
        if (e.irq == Ipc::kIrqIpcSync) irq_kinds_[0]++;
        else if (e.irq == Ipc::kIrqIpcSendDone) irq_kinds_[1]++;
        else irq_kinds_[2]++;
        if (tap.irq_raise) tap.irq_raise(tap.ctx, e.cpu, e.irq, e.timestamp);
    }
    irq_buf_.clear();
}

bool IpcNative::on_read(void* ctx, uint32_t cpu, uint32_t kind, uint32_t width,
                        uint32_t byte_offset, uint64_t timestamp, uint32_t* out) {
    auto* self = static_cast<IpcNative*>(ctx);
    self->reads_++;
    self->irq_buf_.clear();
    switch (kind) {
    case melonDS::NtrIpcKind_Sync:
        if (width == 8) *out = self->ipc_.read_sync8(cpu, byte_offset);
        else *out = self->ipc_.read_sync16(cpu);  // a 32-bit read returns the same 16 bits
        break;
    case melonDS::NtrIpcKind_FifoCnt:
        *out = self->ipc_.read_fifo_cnt(cpu);
        break;
    case melonDS::NtrIpcKind_FifoRecv:
        *out = self->ipc_.read_fifo_recv(cpu, timestamp, self->irq_buf_);
        break;
    default:
        self->reads_--;
        return false;
    }
    self->write_through();
    self->deliver_irqs();
    return true;
}

bool IpcNative::on_write(void* ctx, uint32_t cpu, uint32_t kind, uint32_t width,
                         uint32_t byte_offset, uint32_t val, uint64_t timestamp) {
    auto* self = static_cast<IpcNative*>(ctx);
    self->writes_++;
    self->irq_buf_.clear();
    switch (kind) {
    case melonDS::NtrIpcKind_Sync:
        if (width == 8) self->ipc_.write_sync8_hi(cpu, uint8_t(val), timestamp, self->irq_buf_);
        else self->ipc_.write_sync16(cpu, uint16_t(val), timestamp, self->irq_buf_);
        break;
    case melonDS::NtrIpcKind_FifoCnt:
        self->ipc_.write_fifo_cnt(cpu, uint16_t(val), timestamp, self->irq_buf_);
        break;
    case melonDS::NtrIpcKind_FifoSend:
        self->ipc_.write_fifo_send(cpu, val, timestamp, self->irq_buf_);
        self->words_sent_[cpu & 1u]++;
        break;
    default:
        self->writes_--;
        return false;
    }
    self->write_through();
    self->deliver_irqs();
    return true;
}

void IpcNative::on_reset(void* ctx) {
    static_cast<IpcNative*>(ctx)->sync_from_nds();
}

int IpcNative::finish() {
    detach();
    if (reported_) return 0;
    reported_ = true;
    const melonDS::NtrIpcTap& tap = melonDS::NtrIpc;
    ntr::log("ipc native: %llu reads, %llu writes, %llu words ARM9->ARM7, %llu ARM7->ARM9, "
             "%llu IRQs (sync=%llu send_done=%llu recv=%llu) | final sync9=%04x sync7=%04x "
             "cnt9=%04x cnt7=%04x fifo9=%u fifo7=%u | melonDS path: reads=%llu writes=%llu\n",
             (unsigned long long)reads_, (unsigned long long)writes_,
             (unsigned long long)words_sent_[0], (unsigned long long)words_sent_[1],
             (unsigned long long)irqs_, (unsigned long long)irq_kinds_[0],
             (unsigned long long)irq_kinds_[1], (unsigned long long)irq_kinds_[2],
             ipc_.sync_raw(0), ipc_.sync_raw(1), ipc_.fifo_cnt_raw(0), ipc_.fifo_cnt_raw(1),
             ipc_.fifo(0).level(), ipc_.fifo(1).level(),
             (unsigned long long)tap.melonds_read_calls,
             (unsigned long long)tap.melonds_write_calls);
    if (tap.melonds_read_calls != 0 || tap.melonds_write_calls != 0) {
        ntr::log("IPC native: FAIL (melonDS IPC path ran: reads=%llu writes=%llu)\n",
                 (unsigned long long)tap.melonds_read_calls, (unsigned long long)tap.melonds_write_calls);
        return 1;
    }
    return 0;
}

}  // namespace ntr
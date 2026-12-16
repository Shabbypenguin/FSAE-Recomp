#include "lcd_ledger.hpp"

#include "GPU.h"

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

inline uint64_t fnv1a_u16(uint64_t h, uint16_t v) {
    h ^= v & 0xFFu;
    h *= 1099511628211ull;
    h ^= (v >> 8) & 0xFFu;
    h *= 1099511628211ull;
    return h;
}

}  // namespace

LcdLedger::LcdLedger(const std::string& path) : path_(path) {
    fp_ = std::fopen(path.c_str(), "wb");
    if (!fp_) {
        std::fprintf(stderr, "lcd ledger: cannot open %s for writing\n", path.c_str());
        return;
    }
    std::fprintf(fp_, "# NTR_LCD_LEDGER v2\n");
    std::fprintf(fp_, "# WARNING: Only valid for a non-replaying run (no NTR_STATE_TEST, KQ9E_NET_ROLLBACK=0).\n");
    std::fprintf(fp_, "# Replayed frames are recorded twice and double-counted in the summary.\n");
    std::fprintf(fp_, "# frame numbering: 1-based, matches headless on_frame() frame numbers\n");
    std::fprintf(fp_, "# frame lines d0 d1 hash irqs=[cpu:irq@vcount+cyc,...] dmas=[mode@vcount+cyc,...] ds0 ds1 vc vm0 vm1\n");
}

LcdLedger::~LcdLedger() {
    finish();
}

void LcdLedger::note_mask(uint32_t cpu, uint16_t mask) {
    if (cpu > 1) return;
    mask &= 0x38;
    if (first_frame_mask_[cpu].find(mask) == first_frame_mask_[cpu].end()) {
        first_frame_mask_[cpu][mask] = frame_idx_;
    }
}

void LcdLedger::on_start_frame(void* ctx, uint64_t timestamp) {
    auto* self = static_cast<LcdLedger*>(ctx);
    if (!self || !self->fp_) return;
    self->frame_start_ts_ = timestamp;
    self->in_frame_ = true;
    self->irqs_.clear();
    self->dmas_.clear();
}

void LcdLedger::on_irq_raise(void* ctx, uint32_t cpu, uint32_t irq, uint16_t vcount, uint64_t timestamp) {
    auto* self = static_cast<LcdLedger*>(ctx);
    if (!self || !self->fp_ || !self->in_frame_) return;
    const uint64_t off = timestamp - self->frame_start_ts_;
    self->irqs_.push_back({cpu, irq, vcount, off});
    if (cpu < 2 && irq < 3) self->irq_counts_[cpu][irq]++;
}

void LcdLedger::on_dma_start(void* ctx, uint32_t cpu, uint32_t mode, uint16_t vcount, uint64_t timestamp) {
    auto* self = static_cast<LcdLedger*>(ctx);
    if (!self || !self->fp_ || !self->in_frame_) return;
    const uint64_t off = timestamp - self->frame_start_ts_;
    self->dmas_.push_back({cpu, mode, vcount, off});
    self->dma_counts_[mode]++;
}

void LcdLedger::on_dispstat_write(void* ctx, uint32_t cpu, uint16_t mask, uint16_t vmatch) {
    auto* self = static_cast<LcdLedger*>(ctx);
    if (!self || !self->fp_ || cpu > 1) return;
    self->note_mask(cpu, mask);
    if (self->first_frame_vmatch_[cpu].find(vmatch) == self->first_frame_vmatch_[cpu].end()) {
        self->first_frame_vmatch_[cpu][vmatch] = self->frame_idx_;
    }
}

void LcdLedger::on_finish_frame(void* ctx, uint32_t total_scanlines, uint16_t dispstat0, uint16_t dispstat1,
                                uint16_t vcount, uint16_t vmatch0, uint16_t vmatch1, uint64_t /*timestamp*/) {
    auto* self = static_cast<LcdLedger*>(ctx);
    if (!self || !self->fp_) return;

    self->note_mask(0, dispstat0);
    self->note_mask(1, dispstat1);

    uint64_t h = 1469598103934665603ull;
    h = fnv1a_u32(h, total_scanlines);
    h = fnv1a_u16(h, dispstat0 & 0x38);
    h = fnv1a_u16(h, dispstat1 & 0x38);
    h = fnv1a_u32(h, uint32_t(self->irqs_.size()));
    for (const auto& e : self->irqs_) {
        h = fnv1a_u32(h, e.cpu);
        h = fnv1a_u32(h, e.irq);
        h = fnv1a_u16(h, e.vcount);
        h = fnv1a_u64(h, e.cycle_off);
    }
    h = fnv1a_u32(h, uint32_t(self->dmas_.size()));
    for (const auto& d : self->dmas_) {
        h = fnv1a_u32(h, d.cpu);
        h = fnv1a_u32(h, d.mode);
        h = fnv1a_u16(h, d.vcount);
        h = fnv1a_u64(h, d.cycle_off);
    }
    h = fnv1a_u16(h, dispstat0);
    h = fnv1a_u16(h, dispstat1);
    h = fnv1a_u16(h, vcount);
    h = fnv1a_u16(h, vmatch0);
    h = fnv1a_u16(h, vmatch1);
    self->overall_hash_ = fnv1a_u64(self->overall_hash_, h);

    std::fprintf(self->fp_, "F %llu lines=%u d0=%02x d1=%02x hash=%016llx irqs=[",
                 (unsigned long long)self->frame_idx_, total_scanlines,
                 unsigned(dispstat0 & 0x38), unsigned(dispstat1 & 0x38),
                 (unsigned long long)h);
    for (size_t i = 0; i < self->irqs_.size(); i++) {
        const auto& e = self->irqs_[i];
        std::fprintf(self->fp_, "%s%u:%u@%u+%llu", i ? "," : "", e.cpu, e.irq, unsigned(e.vcount),
                     (unsigned long long)e.cycle_off);
    }
    std::fprintf(self->fp_, "] dmas=[");
    for (size_t i = 0; i < self->dmas_.size(); i++) {
        const auto& d = self->dmas_[i];
        std::fprintf(self->fp_, "%s%02x@%u+%llu", i ? "," : "", d.mode, unsigned(d.vcount),
                     (unsigned long long)d.cycle_off);
    }
    std::fprintf(self->fp_, "] ds0=%04x ds1=%04x vc=%u vm0=%u vm1=%u\n",
                 unsigned(dispstat0), unsigned(dispstat1),
                 unsigned(vcount), unsigned(vmatch0), unsigned(vmatch1));

    self->frame_idx_++;
    self->in_frame_ = false;
    self->irqs_.clear();
    self->dmas_.clear();
}

void LcdLedger::finish() {
    if (melonDS::NtrLcd.ctx == this) {
        melonDS::NtrLcd.ctx = nullptr;
        melonDS::NtrLcd.start_frame = nullptr;
        melonDS::NtrLcd.irq_raise = nullptr;
        melonDS::NtrLcd.dma_start = nullptr;
        melonDS::NtrLcd.dispstat_write = nullptr;
        melonDS::NtrLcd.finish_frame = nullptr;
    }
    if (!fp_ || finished_) return;
    finished_ = true;

    std::fprintf(fp_, "# summary frames=%llu overall_hash=%016llx\n",
                 (unsigned long long)(frame_idx_ - 1), (unsigned long long)overall_hash_);
    for (uint32_t cpu = 0; cpu < 2; cpu++) {
        std::fprintf(fp_, "# cpu%u irq_counts vblank=%llu hblank=%llu vcount=%llu masks=[",
                     cpu,
                     (unsigned long long)irq_counts_[cpu][0],
                     (unsigned long long)irq_counts_[cpu][1],
                     (unsigned long long)irq_counts_[cpu][2]);
        bool first = true;
        for (const auto& [mask, frm] : first_frame_mask_[cpu]) {
            std::fprintf(fp_, "%s%02x@f%llu", first ? "" : ",", unsigned(mask), (unsigned long long)frm);
            first = false;
        }
        std::fprintf(fp_, "] vmatch=[");
        first = true;
        for (const auto& [vm, frm] : first_frame_vmatch_[cpu]) {
            std::fprintf(fp_, "%s%u@f%llu", first ? "" : ",", unsigned(vm), (unsigned long long)frm);
            first = false;
        }
        std::fprintf(fp_, "]\n");
    }
    std::fprintf(fp_, "# dma_counts");
    const uint32_t modes[] = {0x01, 0x02, 0x03, 0x04, 0x11};
    for (uint32_t m : modes) {
        auto it = dma_counts_.find(m);
        const uint64_t cnt = (it != dma_counts_.end()) ? it->second : 0;
        std::fprintf(fp_, " %02x=%llu", m, (unsigned long long)cnt);
    }
    std::fprintf(fp_, "\n");
    std::fclose(fp_);
    fp_ = nullptr;
}

}  // namespace ntr

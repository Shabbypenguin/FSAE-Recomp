#include "lcd_state.hpp"

namespace ntr {

void LcdState::reset() {
    dispstat_[0] = 0;
    dispstat_[1] = 0;
    vmatch_[0] = 0;
    vmatch_[1] = 0;
    vcount_ = 0;
    next_vcount_ = 0;
    step_vcount_ = 0;
    vcount_override_ = false;
}

void LcdState::set_lcd_init_flag() {
    dispstat_[0] |= uint16_t(1u << 6);
    dispstat_[1] |= uint16_t(1u << 6);
}

void LcdState::seed(uint16_t dispstat0, uint16_t dispstat1, uint16_t vcount) {
    dispstat_[0] = dispstat0;
    dispstat_[1] = dispstat1;
    vmatch_[0] = uint16_t((dispstat0 >> 8) | ((dispstat0 & 0x0080u) << 1));
    vmatch_[1] = uint16_t((dispstat1 >> 8) | ((dispstat1 & 0x0080u) << 1));
    vcount_ = vcount;
    next_vcount_ = 0;
    vcount_override_ = false;
}

void LcdState::load_state(uint16_t dispstat0, uint16_t dispstat1, uint16_t vcount, uint16_t vmatch0,
                          uint16_t vmatch1, uint16_t next_vcount, bool vcount_override) {
    dispstat_[0] = dispstat0;
    dispstat_[1] = dispstat1;
    vmatch_[0] = vmatch0;
    vmatch_[1] = vmatch1;
    vcount_ = vcount;
    step_vcount_ = vcount;
    next_vcount_ = next_vcount;
    vcount_override_ = vcount_override;
}

void LcdState::set_dispstat_irq(uint32_t cpu, uint32_t num, uint64_t timestamp, StepOutput& out) {
    const uint16_t irq_mask = uint16_t(1u << num);
    const uint16_t enable_mask = uint16_t(1u << (num + 3));

    // Edge-triggered: if the status flag is already set, suppress the IRQ.
    if (dispstat_[cpu] & irq_mask) return;

    dispstat_[cpu] |= irq_mask;
    if (dispstat_[cpu] & enable_mask) {
        out.irqs.push_back({cpu, num, vcount_, timestamp});
    }
}

void LcdState::set_dispstat(uint32_t cpu, uint16_t val, uint16_t mask) {
    if (cpu > 1) return;

    val &= uint16_t(mask & ~kDispStatRoMask);
    dispstat_[cpu] &= uint16_t(~mask | kDispStatRoMask);
    dispstat_[cpu] |= val;

    vmatch_[cpu] = uint16_t((dispstat_[cpu] >> 8) | ((dispstat_[cpu] & 0x0080u) << 1));
}

void LcdState::set_vcount(uint16_t val, uint16_t mask) {
    val &= uint16_t(mask & 0x01FFu);
    next_vcount_ = uint16_t((next_vcount_ & ~mask) | (val & mask));
    vcount_override_ = true;
}

void LcdState::start_scanline(uint32_t line, uint64_t timestamp, StepOutput& out) {
    out.clear();

    // 1. Clear HBlank flags.
    dispstat_[0] &= uint16_t(~(1u << 1));
    dispstat_[1] &= uint16_t(~(1u << 1));

    // 2. Advance VCount (or reset to 0 at start of frame).
    if (line == 0) {
        vcount_ = 0;
    } else {
        vcount_ = uint16_t((vcount_ + 1u) & 0x01FFu);
    }
    step_vcount_ = vcount_;  // before step 5's delayed write: what every branch below tests

    // 3. Display DMA (mode 0x03) on lines 2..193, stopped at line 194.
    if (vcount_ >= 2 && vcount_ < 194) {
        out.dma_pokes.push_back({0, kDmaDisplay, vcount_, timestamp});
    } else if (vcount_ == 194) {
        out.stop_dma_03 = true;
    }

    // 4. VBlank transitions.
    if (vcount_ == 192) {
        set_dispstat_irq(0, kIrqVBlank, timestamp, out);
        set_dispstat_irq(1, kIrqVBlank, timestamp, out);
        dispstat_[0] |= uint16_t(1u << 0);
        dispstat_[1] |= uint16_t(1u << 0);
        out.stop_dma_04 = true;
        out.dma_pokes.push_back({0, kDmaVBlank9, vcount_, timestamp});
        out.dma_pokes.push_back({1, kDmaVBlank7, vcount_, timestamp});
    } else if (vcount_ == 262) {
        dispstat_[0] &= uint16_t(~(1u << 0));
        dispstat_[1] &= uint16_t(~(1u << 0));
    }

    // 5. Apply delayed VCOUNT write from the previous scanline.
    if (vcount_override_) {
        vcount_ = next_vcount_;
        vcount_override_ = false;
    }

    // 6. VMatch check against the (possibly overridden) VCount.
    for (uint32_t cpu = 0; cpu < 2; cpu++) {
        if (vcount_ == vmatch_[cpu]) {
            set_dispstat_irq(cpu, kIrqVMatch, timestamp, out);
        } else {
            dispstat_[cpu] &= uint16_t(~(1u << 2));
        }
    }
}

void LcdState::start_hblank(uint32_t /*line*/, uint64_t timestamp, StepOutput& out) {
    out.clear();

    dispstat_[0] |= uint16_t(1u << 1);
    dispstat_[1] |= uint16_t(1u << 1);

    // HBlank asymmetry: HBlank DMA (0x02) runs only on visible lines 0..191.
    if (vcount_ < 192) {
        out.dma_pokes.push_back({0, kDmaHBlank9, vcount_, timestamp});
    }
    // The IRQ enable bits are NOT read here: melonDS reads them after the DMA poke, so that is
    // hblank_irqs()' job and the caller runs it in that order.
}

void LcdState::hblank_irqs(uint64_t timestamp, StepOutput& out) {
    // Appends; the caller has already executed start_hblank()'s output.
    // HBlank IRQ fires on every line where the enable bit is set (no edge check).
    if (dispstat_[0] & (1u << 4)) {
        out.irqs.push_back({0, kIrqHBlank, vcount_, timestamp});
    }
    if (dispstat_[1] & (1u << 4)) {
        out.irqs.push_back({1, kIrqHBlank, vcount_, timestamp});
    }
}

void LcdState::display_fifo(uint32_t x, uint64_t timestamp, StepOutput& out) {
    out.clear();
    if (x < 256) {
        out.dma_pokes.push_back({0, kDmaDispFifo, vcount_, timestamp});
    }
}

}  // namespace ntr

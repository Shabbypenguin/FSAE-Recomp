#pragma once

#include <cstdint>
#include <vector>

namespace ntr {

// Pure LCD timing state machine (Stage 2 of the LCD plan).
// Owns the register/IRQ/DMA *decisions*, not the event scheduling.
// Has no dependency on melonDS so it can be unit-tested ROM-free.
class LcdState {
public:
    static constexpr uint16_t kDispStatRoMask = 0x0047;
    static constexpr uint16_t kIrqVBlank = 0;
    static constexpr uint16_t kIrqHBlank = 1;
    static constexpr uint16_t kIrqVMatch = 2;

    static constexpr uint32_t kDmaVBlank9 = 0x01;
    static constexpr uint32_t kDmaHBlank9 = 0x02;
    static constexpr uint32_t kDmaDisplay = 0x03;
    static constexpr uint32_t kDmaDispFifo = 0x04;
    static constexpr uint32_t kDmaVBlank7 = 0x11;

    struct IrqEvent {
        uint32_t cpu;
        uint32_t irq;
        uint16_t vcount;
        uint64_t timestamp;
    };

    struct DmaEvent {
        uint32_t cpu;
        uint32_t mode;
        uint16_t vcount;
        uint64_t timestamp;
    };

    struct StepOutput {
        std::vector<IrqEvent> irqs;
        std::vector<DmaEvent> dma_pokes;
        bool stop_dma_03 = false;
        bool stop_dma_04 = false;

        void clear() {
            irqs.clear();
            dma_pokes.clear();
            stop_dma_03 = false;
            stop_dma_04 = false;
        }
    };

    LcdState() { reset(); }

    void reset();
    // The DSi's "LCD init flag": DISPSTAT bit 6 on both CPUs, set by DSi::Reset and
    // DSi::SoftReset. Bit 6 is inside kDispStatRoMask, so set_dispstat() can never produce it.
    void set_lcd_init_flag();
    // Retained only for the shadow comparator and the unit tests: the native path replaces it
    // (constructor plus boot_state_matches). Does NOT seed NextVCount or VCountOverride (both are reset to 0/false).
    void seed(uint16_t dispstat0, uint16_t dispstat1, uint16_t vcount);

    // Savestate: melonDS's GPU savestate already carries all five registers plus the delayed
    // write, so the one-way mirror is the savestate and this is the pull side of it.
    void load_state(uint16_t dispstat0, uint16_t dispstat1, uint16_t vcount, uint16_t vmatch0,
                    uint16_t vmatch1, uint16_t next_vcount, bool vcount_override);

    // Register writes (raw unmasked values as received by hardware).
    void set_dispstat(uint32_t cpu, uint16_t val, uint16_t mask);
    void set_vcount(uint16_t val, uint16_t mask);

    // Scanline/HBlank/DisplayFIFO decision steps.
    // Timestamps are passed through verbatim (e.g. SysTimestamp at the tap) and never scheduled.
    void start_scanline(uint32_t line, uint64_t timestamp, StepOutput& out);
    // HBlank is two steps, because melonDS evaluates the HBlank IRQ enable bits *after* the HBlank
    // DMA poke (GPU.cpp StartHBlank) and the poke belongs to the caller. start_hblank() sets the
    // HBlank flags and decides the DMA; hblank_irqs() then reads the enable bits and appends the
    // IRQs to the same StepOutput, so a DMA that writes DISPSTAT in between is seen by the enable
    // check, exactly as melonDS would see it. hblank_irqs() appends and does not clear.
    void start_hblank(uint32_t line, uint64_t timestamp, StepOutput& out);
    void hblank_irqs(uint64_t timestamp, StepOutput& out);
    void display_fifo(uint32_t x, uint64_t timestamp, StepOutput& out);

    // Read-only state accessors.
    uint16_t dispstat(uint32_t cpu) const { return cpu < 2 ? dispstat_[cpu] : 0; }
    uint16_t vmatch(uint32_t cpu) const { return cpu < 2 ? vmatch_[cpu] : 0; }
    uint16_t vcount() const { return vcount_; }
    uint16_t next_vcount() const { return next_vcount_; }
    bool vcount_override() const { return vcount_override_; }
    // VCount as it stood during the last start_scanline's decisions, i.e. before step 5 applied a
    // delayed VCOUNT write. Every branch in melonDS's body except the VMatch check uses this one,
    // and so does the renderer's window update, so a native body needs both values.
    uint16_t step_vcount() const { return step_vcount_; }

private:
    void set_dispstat_irq(uint32_t cpu, uint32_t num, uint64_t timestamp, StepOutput& out);

    uint16_t dispstat_[2] {};
    uint16_t vmatch_[2] {};
    uint16_t vcount_ = 0;
    uint16_t next_vcount_ = 0;
    uint16_t step_vcount_ = 0;
    bool vcount_override_ = false;
};

}  // namespace ntr

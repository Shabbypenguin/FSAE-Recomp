#pragma once

#include <cstdint>
#include <map>
#include <vector>

#include "lcd_state.hpp"

namespace ntr {

// Shadow comparator for LcdState against melonDS's GPU LCD timing (NTR_LCD=shadow).
// Off by default; never mutates emulator state.
//
// Runtime refuses to start NTR_LCD=shadow when NTR_STATE_TEST is set or KQ9E_NET_ROLLBACK != "0":
// shadow state is not rewound on rollback or state load, so replayed frames guarantee false mismatches.
class LcdShadow {
public:
    LcdShadow() = default;
    ~LcdShadow();
    LcdShadow(const LcdShadow&) = delete;
    LcdShadow& operator=(const LcdShadow&) = delete;

    // Transitional crutch: seeded from melonDS's post-boot state (does not seed NextVCount or VCountOverride).
    void seed(uint16_t dispstat0, uint16_t dispstat1, uint16_t vcount) {
        state_.seed(dispstat0, dispstat1, vcount);
    }

    // melonDS::NtrLcd tap callbacks.
    static void on_start_frame(void* ctx, uint64_t timestamp);
    static void on_irq_raise(void* ctx, uint32_t cpu, uint32_t irq, uint16_t vcount, uint64_t timestamp);
    static void on_dma_check(void* ctx, uint32_t cpu, uint32_t mode, uint16_t vcount, uint64_t timestamp, bool active);
    static void on_dma_stop(void* ctx, uint32_t cpu, uint32_t mode, uint16_t vcount, uint64_t timestamp);
    static void on_dispstat_write_raw(void* ctx, uint32_t cpu, uint16_t val, uint16_t mask,
                                      uint16_t ref_dispstat, uint16_t ref_vmatch);
    static void on_vcount_write(void* ctx, uint16_t val, uint16_t mask);
    static void on_start_scanline(void* ctx, uint32_t line, uint16_t ref_vcount, uint16_t ref_d0, uint16_t ref_d1,
                                  uint16_t ref_vm0, uint16_t ref_vm1, uint64_t timestamp);
    static void on_start_hblank(void* ctx, uint32_t line, uint16_t ref_vcount, uint16_t ref_d0, uint16_t ref_d1,
                                uint64_t timestamp);
    static void on_display_fifo(void* ctx, uint32_t x, uint16_t ref_vcount, uint64_t timestamp);
    static void on_finish_frame(void* ctx, uint32_t total_scanlines, uint16_t dispstat0, uint16_t dispstat1,
                                uint16_t vcount, uint16_t vmatch0, uint16_t vmatch1, uint64_t timestamp);

    // Detaches from melonDS::NtrLcd and returns 0 only if at least one scanline/frame
    // was compared and zero mismatches occurred.
    int finish_compare();

    uint64_t mismatches() const { return mismatches_; }
    uint64_t scanline_comparisons() const { return scanline_comparisons_; }
    uint64_t hblank_comparisons() const { return hblank_comparisons_; }
    uint64_t frame_comparisons() const { return frame_comparisons_; }
    uint64_t irq_comparisons() const { return irq_comparisons_; }
    uint64_t dma_checks_compared() const { return dma_checks_compared_; }
    uint64_t dma_stops_compared() const { return dma_stops_compared_; }
    uint64_t dma_active_compared() const { return dma_active_compared_; }
    uint64_t dispstat_writes_compared() const { return dispstat_writes_compared_; }
    uint64_t vcount_writes() const { return vcount_writes_; }

private:
    struct ObservedDma {
        uint32_t cpu;
        uint32_t mode;
        uint16_t vcount;
        uint64_t timestamp;
        bool active;
    };

    void detach();
    void fail_mismatch(const char* what, uint32_t line, uint64_t shadow_val, uint64_t ref_val, const char* detail = nullptr);
    void check_irqs(uint32_t line, const LcdState::StepOutput& out);
    void check_dmas(uint32_t line, const LcdState::StepOutput& out);

    LcdState state_;
    LcdState::StepOutput step_;

    uint64_t frame_idx_ = 1;  // 1-based, matches headless on_frame() and LcdLedger
    bool detached_ = false;
    bool reported_ = false;
    bool have_first_mismatch_ = false;

    // Events observed from melonDS during the current StartScanline/StartHBlank/DisplayFIFO step.
    std::vector<LcdState::IrqEvent> pending_irqs_;
    std::vector<ObservedDma> pending_dmas_;
    bool pending_stop_03_ = false;
    bool pending_stop_04_ = false;

    // Comparison counters
    uint64_t mismatches_ = 0;
    uint64_t scanline_comparisons_ = 0;
    uint64_t hblank_comparisons_ = 0;
    uint64_t frame_comparisons_ = 0;
    uint64_t irq_comparisons_ = 0;
    uint64_t irq_counts_[2][3] {};       // [cpu][0=VBlank,1=HBlank,2=VMatch]
    uint64_t dma_checks_compared_ = 0;   // bidirectional CheckDMAs sites compared
    uint64_t dma_stops_compared_ = 0;    // bidirectional StopDMAs (0x03/0x04) sites compared
    uint64_t dma_active_compared_ = 0;   // CheckDMAs sites where DMAsInMode was actually true
    uint64_t dispstat_writes_compared_ = 0;
    uint64_t vcount_writes_ = 0;
    std::map<uint32_t, uint64_t> dma_checks_by_mode_;
};

}  // namespace ntr

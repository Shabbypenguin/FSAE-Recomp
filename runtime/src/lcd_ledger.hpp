#pragma once

#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

namespace ntr {

// Cycle-stamped LCD timing ledger (NTR_LCD_LEDGER=<file>).
// Off by default; attached to melonDS::NtrLcd only when NTR_LCD_LEDGER is set.
// Read-only instrumentation: never mutates emulator state.
class LcdLedger {
public:
    explicit LcdLedger(const std::string& path);
    ~LcdLedger();
    LcdLedger(const LcdLedger&) = delete;
    LcdLedger& operator=(const LcdLedger&) = delete;

    bool is_open() const { return fp_ != nullptr; }

    static void on_start_frame(void* ctx, uint64_t timestamp);
    static void on_irq_raise(void* ctx, uint32_t cpu, uint32_t irq, uint16_t vcount, uint64_t timestamp);
    static void on_dma_start(void* ctx, uint32_t cpu, uint32_t mode, uint16_t vcount, uint64_t timestamp);
    static void on_dispstat_write(void* ctx, uint32_t cpu, uint16_t mask, uint16_t vmatch);
    static void on_finish_frame(void* ctx, uint32_t total_scanlines, uint16_t dispstat0, uint16_t dispstat1,
                                uint16_t vcount, uint16_t vmatch0, uint16_t vmatch1, uint64_t timestamp);

    void finish();

private:
    struct IrqEvent {
        uint32_t cpu;
        uint32_t irq;
        uint16_t vcount;
        uint64_t cycle_off;
    };
    struct DmaEvent {
        uint32_t cpu;
        uint32_t mode;
        uint16_t vcount;
        uint64_t cycle_off;
    };

    void note_mask(uint32_t cpu, uint16_t mask);

    FILE* fp_ = nullptr;
    std::string path_;
    bool finished_ = false;
    bool in_frame_ = false;
    uint64_t frame_idx_ = 1;  // 1-based, matches headless on_frame() frame numbers
    uint64_t frame_start_ts_ = 0;
    uint64_t overall_hash_ = 1469598103934665603ull;

    std::vector<IrqEvent> irqs_;
    std::vector<DmaEvent> dmas_;

    // Summary counters
    uint64_t irq_counts_[2][3] {};       // [cpu][0=VBlank,1=HBlank,2=VCount]
    std::map<uint32_t, uint64_t> dma_counts_;
    std::map<uint16_t, uint64_t> first_frame_mask_[2];
    std::map<uint16_t, uint64_t> first_frame_vmatch_[2];
};

}  // namespace ntr

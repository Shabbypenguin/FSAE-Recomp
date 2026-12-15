#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace ntr {

// Pure, melonDS-free model of both CPUs' four DMA channels (0..3 = ARM9, 4..7 = ARM7).
// Matches melonDS::DMA register/latch/counter/completion/IRQ semantics exactly.
class Dma {
public:
    static constexpr uint32_t kNumChannels = 8;
    static constexpr uint32_t kIrqDma0 = 8;  // IRQ_DMA0..IRQ_DMA3 == 8..11

    struct IrqEvent {
        uint32_t cpu = 0;        // 0 = ARM9, 1 = ARM7
        uint32_t irq = 0;        // kIrqDma0 + num
        uint64_t timestamp = 0;  // ARM9Timestamp >> ARM9ClockShift (cpu 0) or ARM7Timestamp (cpu 1)
    };

    struct Channel {
        uint32_t cpu = 0;
        uint32_t num = 0;
        uint32_t count_mask = 0;

        uint32_t src_addr = 0;
        uint32_t dst_addr = 0;
        uint32_t cnt = 0;

        uint32_t start_mode = 0;
        uint32_t cur_src_addr = 0;
        uint32_t cur_dst_addr = 0;
        uint32_t rem_count = 0;
        uint32_t iter_count = 0;
        int32_t src_addr_inc = 0;
        int32_t dst_addr_inc = 0;

        uint32_t running = 0;
        bool in_progress = false;
        bool executing = false;
        bool stall = false;
        bool is_gxfifo_dma = false;
    };

    Dma();

    void reset();

    void write_src(uint32_t id, uint32_t val);
    void write_dst(uint32_t id, uint32_t val);
    // Returns true if WriteCnt triggered an immediate Start() (when auto_start is true).
    bool write_cnt(uint32_t id, uint32_t val, bool auto_start = true);
    // Start a channel. Returns true if it actually started (Running was 0).
    bool start(uint32_t id);
    void stop_if_needed(uint32_t id, uint32_t mode);
    void stall_if_running(uint32_t id);

    // Run step mirror: called on entering DMA::Run9/Run7 (when timestamp < target).
    void begin_run(uint32_t id);
    // Advance one transferred unit (width_bytes = 2 or 4).
    void step_unit(uint32_t id, uint32_t width_bytes);
    // Finish a DMA::Run9/Run7 invocation; pushes IRQ if completed with IRQ bit set.
    // Returns true if the channel fully completed (RemCount == 0).
    bool end_run(uint32_t id, uint64_t timestamp, std::vector<IrqEvent>& irqs);

    const Channel& channel(uint32_t id) const { return ch_[id]; }
    void set_channel(uint32_t id, const Channel& c);

private:
    std::array<Channel, kNumChannels> ch_ {};
};

}  // namespace ntr

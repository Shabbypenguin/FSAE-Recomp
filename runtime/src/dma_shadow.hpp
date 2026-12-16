#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "dma.hpp"

namespace melonDS { class NDS; struct NtrDmaState; }

namespace ntr {

// Shadow comparator for ntr::Dma against melonDS::DMA (NTR_DMA=shadow).
// Off by default; never mutates emulator state.
// Runtime refuses to start NTR_DMA=shadow when NTR_STATE_TEST is set or KQ9E_NET_ROLLBACK != "0".
class DmaShadow {
public:
    explicit DmaShadow(const uint64_t* frames);
    ~DmaShadow();
    DmaShadow(const DmaShadow&) = delete;
    DmaShadow& operator=(const DmaShadow&) = delete;

    static void on_write_src(void* ctx, uint32_t id, uint32_t val, const melonDS::NtrDmaState* state);
    static void on_write_dst(void* ctx, uint32_t id, uint32_t val, const melonDS::NtrDmaState* state);
    static void on_write_cnt(void* ctx, uint32_t id, uint32_t val, const melonDS::NtrDmaState* state);
    static void on_start(void* ctx, uint32_t id, uint64_t timestamp, const melonDS::NtrDmaState* state);
    static void on_stop_if_needed(void* ctx, uint32_t id, uint32_t mode, const melonDS::NtrDmaState* state);
    static void on_stall_if_running(void* ctx, uint32_t id, const melonDS::NtrDmaState* state);
    static void on_begin_run(void* ctx, uint32_t id, const melonDS::NtrDmaState* state);
    static void on_unit_transfer(void* ctx, uint32_t id, uint32_t width_bytes,
                                 uint32_t src_addr, uint32_t dst_addr, uint32_t val);
    static void on_irq_raise(void* ctx, uint32_t cpu, uint32_t irq, uint64_t timestamp);
    static void on_end_run(void* ctx, uint32_t id, uint64_t timestamp, const melonDS::NtrDmaState* state);

    int finish_compare();

    uint64_t mismatches() const { return mismatches_; }
    uint64_t comparisons() const { return comparisons_; }
    uint64_t starts() const { return starts_; }
    uint64_t completions() const { return completions_; }
    uint64_t unit_transfers() const { return unit_transfers_; }
    uint64_t irq_comparisons() const { return irq_comparisons_; }

private:
    struct ChannelUsage {
        uint64_t src_writes = 0;
        uint64_t dst_writes = 0;
        uint64_t cnt_writes = 0;
        uint64_t starts = 0;
        uint64_t completions = 0;
        uint64_t units_16 = 0;
        uint64_t units_32 = 0;
        uint64_t irqs = 0;
        uint64_t transfer_hash = 1469598103934665603ull;
        uint32_t start_mode_mask = 0;  // bit (mode & 0x7) = mode used
        bool ever_repeat = false;
        bool ever_irq_en = false;
        bool ever_32bit = false;
        bool ever_gxfifo = false;
    };

    void detach();
    void fail_mismatch(uint32_t id, const char* what, uint64_t shadow_val, uint64_t ref_val,
                       const char* detail = nullptr);
    void check_state(uint32_t id, const char* context, const melonDS::NtrDmaState* state);
    void check_irqs(uint32_t id, const char* context);

    const uint64_t* frames_ = nullptr;
    Dma dma_;
    std::vector<Dma::IrqEvent> pending_irqs_;
    std::vector<Dma::IrqEvent> shadow_irqs_;

    bool detached_ = false;
    bool reported_ = false;
    bool have_first_mismatch_ = false;

    uint64_t mismatches_ = 0;
    uint64_t comparisons_ = 0;
    uint64_t starts_ = 0;
    uint64_t completions_ = 0;
    uint64_t unit_transfers_ = 0;
    uint64_t irq_comparisons_ = 0;
    uint64_t irq_hash_ = 1469598103934665603ull;
    std::array<ChannelUsage, Dma::kNumChannels> usage_ {};
};

// Native authority mode for NTR_DMA=native.
// ntr::Dma owns decisions, latching, counters, addresses, completion, and IRQs;
// melonDS::DMA fields remain storage of record for DoSavestate and IO reads.
// melonDS::DMA::WriteCnt/Start/StopIfNeeded/StallIfRunning/Run9/Run7 bodies are skipped.
class DmaNative {
public:
    explicit DmaNative(melonDS::NDS* nds);
    ~DmaNative();
    DmaNative(const DmaNative&) = delete;
    DmaNative& operator=(const DmaNative&) = delete;

    void sync_from_nds();

    static void on_write_src(void* ctx, uint32_t id, uint32_t val);
    static void on_write_dst(void* ctx, uint32_t id, uint32_t val);
    static void on_write_cnt(void* ctx, uint32_t id, uint32_t val);
    static void on_start(void* ctx, uint32_t id);
    static void on_stop_if_needed(void* ctx, uint32_t id, uint32_t mode);
    static void on_stall_if_running(void* ctx, uint32_t id);
    static void on_run(void* ctx, uint32_t id);

    // Returns non-zero if melonDS's own DMA path ran at all: the takeover claim is then false, and
    // a run must not exit 0 just because a human did not read the log line.
    int finish();

    uint64_t starts() const { return starts_; }
    uint64_t runs() const { return runs_; }
    uint64_t completions() const { return completions_; }
    uint64_t units() const { return units_; }
    uint64_t irqs() const { return irqs_; }
    // Units whose timing query saw an address other than the one the unit touched (see on_run).
    uint64_t mirror_violations() const { return mirror_violations_; }

private:
    void detach();
    void push_channel(uint32_t id);

    melonDS::NDS* nds_ = nullptr;
    Dma dma_;
    std::vector<Dma::IrqEvent> irqs_buf_;
    bool detached_ = false;
    bool reported_ = false;
    uint64_t starts_ = 0;
    uint64_t runs_ = 0;
    uint64_t completions_ = 0;
    uint64_t units_ = 0;
    uint64_t irqs_ = 0;
    uint64_t mirror_violations_ = 0;
    std::array<uint64_t, Dma::kNumChannels> ch_starts_ {};
    std::array<uint64_t, Dma::kNumChannels> ch_units_ {};
};

}  // namespace ntr

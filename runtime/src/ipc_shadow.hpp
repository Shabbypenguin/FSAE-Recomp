#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "ipc.hpp"

namespace melonDS { struct NtrIpcState; }

namespace ntr {

// Shadow comparator for ntr::Ipc against melonDS::NDS IPC handlers (NTR_IPC=shadow).
// Off by default; never mutates emulator state.
// Runtime refuses to start NTR_IPC=shadow when NTR_STATE_TEST is set or KQ9E_NET_ROLLBACK != "0".
class IpcShadow {
public:
    explicit IpcShadow(const uint64_t* frames);
    ~IpcShadow();
    IpcShadow(const IpcShadow&) = delete;
    IpcShadow& operator=(const IpcShadow&) = delete;

    static void on_irq_raise(void* ctx, uint32_t cpu, uint32_t irq, uint64_t timestamp);
    static void on_sync_read(void* ctx, uint32_t cpu, uint32_t width, uint32_t addr, uint32_t ref_val,
                             const melonDS::NtrIpcState* state);
    static void on_sync_write(void* ctx, uint32_t cpu, uint32_t width, uint32_t addr, uint32_t val,
                              uint64_t timestamp, const melonDS::NtrIpcState* state);
    static void on_fifo_cnt_read(void* ctx, uint32_t cpu, uint16_t ref_val,
                                 const melonDS::NtrIpcState* state);
    static void on_fifo_cnt_write(void* ctx, uint32_t cpu, uint16_t val, uint64_t timestamp,
                                  const melonDS::NtrIpcState* state);
    static void on_fifo_send(void* ctx, uint32_t cpu, uint32_t val, uint64_t timestamp,
                             const melonDS::NtrIpcState* state);
    static void on_fifo_recv(void* ctx, uint32_t cpu, uint32_t ref_val, uint64_t timestamp,
                             const melonDS::NtrIpcState* state);

    int finish_compare();

    uint64_t mismatches() const { return mismatches_; }
    uint64_t comparisons() const { return comparisons_; }
    uint64_t irq_comparisons() const { return irq_comparisons_; }

private:
    struct CpuUsage {
        uint64_t sync_reads = 0;
        uint64_t sync_writes = 0;
        uint64_t sync_irqs_sent = 0;
        uint64_t fifo_cnt_reads = 0;
        uint64_t fifo_cnt_writes = 0;
        uint64_t fifo_sends = 0;
        uint64_t fifo_recvs = 0;
        uint64_t fifo_max_depth = 0;
        uint64_t fifo_errors = 0;
        uint64_t irq_sync = 0;
        uint64_t irq_send_done = 0;
        uint64_t irq_recv = 0;
    };

    void detach();
    void fail_mismatch(uint32_t cpu, const char* what, uint64_t shadow_val, uint64_t ref_val,
                       const char* detail = nullptr);
    void check_state(uint32_t cpu, const char* context, const melonDS::NtrIpcState* state);
    void check_irqs(uint32_t cpu, const char* context);

    const uint64_t* frames_ = nullptr;
    Ipc ipc_;
    std::vector<Ipc::IrqEvent> pending_irqs_;
    std::vector<Ipc::IrqEvent> shadow_irqs_;

    bool detached_ = false;
    bool reported_ = false;
    bool have_first_mismatch_ = false;

    uint64_t mismatches_ = 0;
    uint64_t comparisons_ = 0;
    uint64_t irq_comparisons_ = 0;
    uint64_t irq_hash_ = 1469598103934665603ull;
    std::array<CpuUsage, Ipc::kNumCpus> usage_ {};
};

// NTR_IPC=native: ntr::Ipc is the authority. melonDS's own IPC handler bodies never run (its proof
// counters stay at zero) and its IPCSYNC / IPCFIFOCNT / both FIFOs become a one-way mirror written
// through after every access, so DoSavestate is unchanged. RecompNDS::arm7_ipc_send is one reader
// of those fields outside the handlers, but not the only one: DSi.cpp reads IPCSync9 directly
// (DSi.cpp ~2894). Behaviour is correct either way; the claim that arm7_ipc_send is the sole
// external reader was wrong.
class IpcNative {
public:
    explicit IpcNative(class RecompNDS* nds);
    ~IpcNative();
    IpcNative(const IpcNative&) = delete;
    IpcNative& operator=(const IpcNative&) = delete;

    static bool on_read(void* ctx, uint32_t cpu, uint32_t kind, uint32_t width,
                        uint32_t byte_offset, uint64_t timestamp, uint32_t* out);
    static bool on_write(void* ctx, uint32_t cpu, uint32_t kind, uint32_t width,
                         uint32_t byte_offset, uint32_t val, uint64_t timestamp);
    static void on_reset(void* ctx);

    void sync_from_nds();
    int finish();

    uint64_t reads() const { return reads_; }
    uint64_t writes() const { return writes_; }
    uint64_t irqs() const { return irqs_; }
    uint64_t words_sent(uint32_t cpu) const { return words_sent_[cpu & 1u]; }

private:
    void write_through();
    void deliver_irqs();
    void detach();

    class RecompNDS* nds_ = nullptr;
    Ipc ipc_;
    std::vector<Ipc::IrqEvent> irq_buf_;
    bool detached_ = false;
    bool reported_ = false;
    uint64_t reads_ = 0, writes_ = 0, irqs_ = 0;
    std::array<uint64_t, Ipc::kNumCpus> words_sent_ {};
    std::array<uint64_t, 3> irq_kinds_ {};  // sync / send-done / recv
};

}  // namespace ntr

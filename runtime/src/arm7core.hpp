// The ARM7 as recompiled code (docs/ARM7.md). Like the ARM9's runtime it serves the generated code (GuestCore), but it
// is not the master: the scheduler (RuntimeImpl::advance) lets it catch up to a target time, as melonDS's ARM7.Execute
// did. It runs on its own host fibers (one per ARM7 guest thread) and switches back to the scheduler's fiber when it
// reaches the target, halts, or waits for a DMA.
//
// melonDS keeps the hardware (ARM7Timestamp is this CPU's time, its bus, IRQ flags and halt state); BIOS calls and IRQ
// entry are done here; code without a recompiled function runs on melonDS's ARMv4 interpreter.
#pragma once

#include <memory>
#include <unordered_map>
#include <vector>

#include "arm7_state.hpp"
#include "fiber.hpp"
#include "runtime_internal.hpp"

namespace ntr {

class Arm7Core final : public GuestCore {
public:
    using FunctionIndex = std::unordered_map<u32, std::vector<const NtrFuncEntry*>>;
    Arm7Core(RuntimeImpl& rt, RecompNDS& nds, const FunctionIndex& functions);
    ~Arm7Core() override;

    // Takes over from melonDS's ARM7 in its current state (at boot: its entry point). Run before the first catch-up.
    void start();
    bool started() const { return started_; }
    // The scheduler's ARM7 catch-up: runs until ARM7Timestamp reaches `target` (or the ARM7 halts or waits for a DMA).
    // `caller` is the fiber this is called on.
    void run_until(u64 target, Fiber* caller);

    // ---- GuestCore (services for the ARM7's recompiled code) ----
    u32 bus_read32(u32 a) override;
    u32 bus_read16(u32 a) override;
    u32 bus_read8(u32 a) override;
    void bus_write32(u32 a, u32 v) override;
    void bus_write16(u32 a, u32 v) override;
    void bus_write8(u32 a, u32 v) override;
    void call(u32 target) override;
    void jump(u32 target, u32 from, u32 entry_lr) override;
    void swi(u32 number, u32 pc) override;
    void poll() override;
    u32* spsr_slot() override;
    void set_cpsr(u32 value, u32 mask) override;
    void exception_return(u32 target) override;
    u32 user_reg(u32 r) override;
    void set_user_reg(u32 r, u32 v) override;
    u32 mrc(u32, u32, u32, u32, u32) override { return 0; }  // (no coprocessors on the ARM7)
    void mcr(u32, u32, u32, u32, u32, u32) override {}
    void trace_enter(NtrCpu*, u32 addr) override;
    // Debug (generated code built with NTR_TRACE_ENTRY): the most-entered functions since the last report, and the
    // last entries. NTR_ARM7_TRACE=N reports every N frames.
    void report();

    // ---- SDK services (hooks on the ARM7 SDK's OS functions, see ntr_arm7_* in arm7core.cpp) ----
    u32 cpsr() const { return ntr_get_cpsr(const_cast<NtrCpu*>(&cpu)); }
    u32 current_token() const { return kFiberToken7Base + current_fiber_ * 4; }
    void mark_saved() { fibers_[current_fiber_].saved = true; }
    void resume_at(u32 pc);
    void discard_token(u32 pc);
    // OS_IrqHandler (ARM7, TWL SDK): the lowest pending IRQ of IE/IF, else of IE2/IF2; its handler from the matching
    // table, with the callee-saved registers stored at `save_area` and OS_IrqHandler_ThreadSwitch after it.
    void irq_dispatch(u32 table, u32 table2, u32 save_area, u32 thread_switch);

    // ---- rollback ----
    using Saved = Arm7Saved;
    void save(Saved& s) const;
    void load(const Saved& s);

    // Main-RAM page dirty tracking (4 KiB pages). Track only; does not change copies.
    std::array<uint8_t, 512> mainram_dirty{};
    void mainram_mark_dirty(u32 addr);
    bool mainram_page_dirty(u32 page) const;
    void mainram_restore_fast_path(u32 addr);
    void mainram_invalidate_fast_path();

    NtrCpu cpu{};

    static constexpr u32 kFiberToken7Base = 0xEF000000u;  // (the ARM9's are 0xEE000000 + 4n)

private:
    bool is_token(u32 a) const { return a >= kFiberToken7Base && a < kFiberToken7Base + 0x01000000u; }
    void map_pages();
    void after_io_write(u32 addr);
    void yield();
    void halt();
    bool irq_pending() const;
    void take_irq();
    void swap_banks(u32 old_mode, u32 new_mode);
    const NtrFuncEntry* lookup(u32 target) const;
    void interpret(u32 target, u32 stop);
    void bios_swi(u32 number, u32 pc);
    void to_melon();
    void from_melon();
    void enter_fiber_lr_ring(u32 prev, u32 k);
    static void fiber_main(void* arg);
    [[noreturn]] void die(const char* what, u32 a, u32 b);

    RuntimeImpl& rt_;
    RecompNDS& nds_;
    const FunctionIndex& functions_;
    bool started_ = false;
    u64 target_ = 0;
    Fiber* caller_ = nullptr;
    u32 bank_usr_[2]{}, bank_fiq_[8]{}, bank_svc_[3]{}, bank_abt_[3]{}, bank_irq_[3]{}, bank_und_[3]{}, fiq_usr_[5]{};
    std::vector<GuestFiber> fibers_;
    u32 current_fiber_ = 0;
    std::vector<uint8_t*> read_pages_, write_pages_;
    struct PagesKey {  // what map_pages depends on
        uint8_t* main;
        u32 main_mask;
        uint8_t* wram;
        uint8_t* swram;
        u32 swram_mask;
        u32 scfg;
        u32 start[3], end[3], mask[3];
        uint8_t* a[4];
        uint8_t* b[8];
        uint8_t* c[8];
    };
    PagesKey pages_key_{};
    bool pages_key_valid_ = false;
    u64 interp_entries_ = 0;
    std::unordered_map<u32, u64> interp_seen_;
    struct Entry { u32 fiber, addr, lr, sp; };
    Entry entries_[32]{};
    u32 entry_pos_ = 0;
    std::unordered_map<u32, u64> entry_counts_;
};

}  // namespace ntr

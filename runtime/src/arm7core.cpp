// The ARM7 as recompiled code (see arm7core.hpp, docs/ARM7.md).
#include "arm7core.hpp"

// [ARM7-WIN] Explicit <algorithm> include for std::sort / std::fill on MSVC/clang-cl STL.
#include <algorithm>
#include <cstring>

namespace ntr {

namespace {
constexpr u32 kIrqVector7 = 0x03FFFFFCu;  // the BIOS jumps to [0x03FFFFFC] (ARM7 work RAM mirror of 0x0380FFFC)
constexpr u32 kIntrCheck7 = 0x0380FFF8u;  // BIOS IRQ flags (IntrWait), set by the game's IRQ handlers
}  // namespace

Arm7Core::Arm7Core(RuntimeImpl& rt, RecompNDS& nds, const FunctionIndex& functions)
    : rt_(rt), nds_(nds), functions_(functions) {
    cpu.runtime = static_cast<GuestCore*>(this);
    read_pages_.assign(1u << 20, nullptr);
    write_pages_.assign(1u << 20, nullptr);
    cpu.read_pages = read_pages_.data();
    cpu.write_pages = write_pages_.data();
    cpu.mainram_dirty = mainram_dirty.data();
}

Arm7Core::~Arm7Core() {
    for (GuestFiber& f : fibers_)
        if (f.fiber) fiber_destroy(f.fiber);
}

void Arm7Core::trace_enter(NtrCpu* c, u32 addr) {
    entries_[entry_pos_++ % 32] = {current_fiber_, addr, c->r[14], c->r[13]};
    entry_counts_[addr]++;
}

void Arm7Core::report() {
    melonDS::ARMv4& a = nds_.ARM7;
    log("ARM7 report: thread %u/%zu, halted %d, IME %u IE %08x IF %08x, IntrCheck %08x, cpsr %08x, lr %08x, sp %08x, interp %llu\n",
        current_fiber_, fibers_.size(), int(a.Halted), nds_.IME[1], nds_.IE[1], nds_.IF[1], ntr_rd32(&cpu, kIntrCheck7), cpsr(),
        cpu.r[14], cpu.r[13], (unsigned long long)interp_entries_);
    log("  r0-r7 %08x %08x %08x %08x %08x %08x %08x %08x\n", cpu.r[0], cpu.r[1], cpu.r[2], cpu.r[3], cpu.r[4], cpu.r[5], cpu.r[6], cpu.r[7]);
    std::vector<std::pair<u64, u32>> v;
    for (auto& [ad, n] : entry_counts_) v.push_back({n, ad});
    std::sort(v.rbegin(), v.rend());
    for (size_t i = 0; i < v.size() && i < 12; i++) log("  %08x x%llu\n", v[i].second, (unsigned long long)v[i].first);
    entry_counts_.clear();
    for (u32 i = entry_pos_ > 32 ? entry_pos_ - 32 : 0; i < entry_pos_; i++) {
        const Entry& e = entries_[i % 32];
        log("    t%u %08x lr %08x sp %08x\n", e.fiber, e.addr, e.lr, e.sp);
    }
}

[[noreturn]] void Arm7Core::die(const char* what, u32 a, u32 b) {
    report();
    log("ARM7: r0-r3 %08x %08x %08x %08x, sp %08x, lr %08x, cpsr %08x, thread %u\n", cpu.r[0], cpu.r[1], cpu.r[2],
        cpu.r[3], cpu.r[13], cpu.r[14], cpsr(), current_fiber_);
    fatal("ARM7: %s (%08x, %08x)", what, a, b);
}

// ---- memory ----

// Page tables: main RAM, and the 0x03 region as the ARM7 sees it (DSi NWRAM windows, shared WRAM, ARM7 WRAM). NWRAM
// is read directly but written through melonDS (a write can go to several banks). Rebuilt when the mapping changes.
void Arm7Core::map_pages() {
    melonDS::DSi& d = nds_;
    // (Called on every catch-up, since the ARM9 can change the mapping too: a cheap comparison of what it depends on.)
    PagesKey key;
    std::memset(&key, 0, sizeof key);
    key.main = d.MainRAM;
    key.main_mask = d.MainRAMMask;
    key.wram = d.ARM7WRAM;
    key.swram = d.SWRAM_ARM7.Mem;
    key.swram_mask = d.SWRAM_ARM7.Mask;
    key.scfg = d.SCFG_EXT[1];
    std::memcpy(key.start, d.NWRAMStart[1], sizeof key.start);
    std::memcpy(key.end, d.NWRAMEnd[1], sizeof key.end);
    std::memcpy(key.mask, d.NWRAMMask[1], sizeof key.mask);
    std::memcpy(key.a, d.NWRAMMap_A[1], sizeof key.a);
    std::memcpy(key.b, d.NWRAMMap_B[1], sizeof key.b);
    std::memcpy(key.c, d.NWRAMMap_C[1], sizeof key.c);
    if (pages_key_valid_ && std::memcmp(&key, &pages_key_, sizeof key) == 0) return;
    pages_key_ = key;
    pages_key_valid_ = true;
    std::fill(read_pages_.begin(), read_pages_.end(), nullptr);
    std::fill(write_pages_.begin(), write_pages_.end(), nullptr);
    for (u32 a = 0x02000000; a < 0x03000000; a += 0x1000)
        read_pages_[a >> 12] = write_pages_[a >> 12] = d.MainRAM + (a & d.MainRAMMask);

    const bool nwram = d.SCFG_EXT[1] & (1u << 25);
    for (u32 a = 0x03000000; a < 0x04000000; a += 0x1000) {
        if (nwram) {
            int hit = -1;
            for (int w = 0; w < 3 && hit < 0; w++)
                if (a >= d.NWRAMStart[1][w] && a < d.NWRAMEnd[1][w]) hit = w;
            if (hit >= 0) {
                uint8_t* p = nullptr;
                if (hit == 0) p = d.NWRAMMap_A[1][(a >> 16) & d.NWRAMMask[1][0]];
                else if (hit == 1) p = d.NWRAMMap_B[1][(a >> 15) & d.NWRAMMask[1][1]];
                else p = d.NWRAMMap_C[1][(a >> 15) & d.NWRAMMask[1][2]];
                if (p) read_pages_[a >> 12] = p + (a & (hit == 0 ? 0xFFFFu : 0x7FFFu));
                continue;  // (writes: melonDS)
            }
        }
        uint8_t* p;
        if (a < 0x03800000 && d.SWRAM_ARM7.Mem) p = d.SWRAM_ARM7.Mem + (a & d.SWRAM_ARM7.Mask);
        else p = d.ARM7WRAM + (a & (d.ARM7WRAMSize - 1));
        read_pages_[a >> 12] = write_pages_[a >> 12] = p;
    }
}

void Arm7Core::mainram_mark_dirty(u32 addr) {
    u32 off = addr;
    if (addr >= 0x02000000u && addr < 0x03000000u) off = addr - 0x02000000u;
    if (off >= 0x01000000u) return;
    const u32 page = off >> 12;
    if (page >= 4096) return;
    mainram_dirty[page >> 3] |= (uint8_t)(1u << (page & 7));
}
bool Arm7Core::mainram_page_dirty(u32 page) const {
    if (page >= 4096) return false;
    return (mainram_dirty[page >> 3] >> (page & 7)) & 1u;
}
void Arm7Core::mainram_restore_fast_path(u32 addr) {
    u32 off = addr;
    if (addr >= 0x02000000u && addr < 0x03000000u) off = addr - 0x02000000u;
    if (off >= 0x01000000u) return;
    const u32 vpage = 0x2000u + (off >> 12);
    if (vpage >= write_pages_.size()) return;
    if (write_pages_[vpage] == nullptr) write_pages_[vpage] = nds_.MainRAM + (off & nds_.MainRAMMask);
}
void Arm7Core::mainram_invalidate_fast_path() {
    for (u32 a = 0x02000000u; a < 0x03000000u; a += 0x1000u) write_pages_[a >> 12] = nullptr;
}

u32 Arm7Core::bus_read32(u32 a) {
    melonDS::NtrBusOriginScope origin(melonDS::NtrBusOrigin_CpuSlow);
    if (rt_.bus_census_) rt_.bus_census_->record_slow_path(BusCpu::Arm7, 4, BusDirection::Read, a);
    nds_.ARM7Timestamp = u64(cpu.cycles);
    const u32 v = nds_.ARM7Read32(a);
    return v;
}
u32 Arm7Core::bus_read16(u32 a) {
    melonDS::NtrBusOriginScope origin(melonDS::NtrBusOrigin_CpuSlow);
    if (rt_.bus_census_) rt_.bus_census_->record_slow_path(BusCpu::Arm7, 2, BusDirection::Read, a);
    nds_.ARM7Timestamp = u64(cpu.cycles);
    const u32 v = nds_.ARM7Read16(a);
    return v;
}
u32 Arm7Core::bus_read8(u32 a) {
    melonDS::NtrBusOriginScope origin(melonDS::NtrBusOrigin_CpuSlow);
    if (rt_.bus_census_) rt_.bus_census_->record_slow_path(BusCpu::Arm7, 1, BusDirection::Read, a);
    nds_.ARM7Timestamp = u64(cpu.cycles);
    return nds_.ARM7Read8(a);
}
void Arm7Core::bus_write32(u32 a, u32 v) {
    melonDS::NtrBusOriginScope origin(melonDS::NtrBusOrigin_CpuSlow);
    if (rt_.bus_census_) rt_.bus_census_->record_slow_path(BusCpu::Arm7, 4, BusDirection::Write, a);
    nds_.ARM7Timestamp = u64(cpu.cycles);
    nds_.ARM7Write32(a, v);
    after_io_write(a);
}
void Arm7Core::bus_write16(u32 a, u32 v) {
    melonDS::NtrBusOriginScope origin(melonDS::NtrBusOrigin_CpuSlow);
    if (rt_.bus_census_) rt_.bus_census_->record_slow_path(BusCpu::Arm7, 2, BusDirection::Write, a);
    nds_.ARM7Timestamp = u64(cpu.cycles);
    nds_.ARM7Write16(a, u16(v));
    after_io_write(a);
}
void Arm7Core::bus_write8(u32 a, u32 v) {
    melonDS::NtrBusOriginScope origin(melonDS::NtrBusOrigin_CpuSlow);
    if (rt_.bus_census_) rt_.bus_census_->record_slow_path(BusCpu::Arm7, 1, BusDirection::Write, a);
    nds_.ARM7Timestamp = u64(cpu.cycles);
    nds_.ARM7Write8(a, u8(v));
    after_io_write(a);
}

void Arm7Core::after_io_write(u32 addr) {
    if ((addr >> 24) != 0x04) {
        if ((addr >> 24) == 0x03) map_pages();  // (cheap unless the mapping changed)
        return;
    }
    cpu.cycles = int64_t(nds_.ARM7Timestamp);
    // HALTCNT, a DMA that stops this CPU, or new IRQ enables: back to the scheduler / take the IRQ now.
    if (nds_.ARM7.Halted || (nds_.CPUStop & melonDS::CPUStop_DMA7)) poll();
    else if ((addr & 0xFFFFF000u) == 0x04000000u && (addr & 0xFFF) >= 0x208 && (addr & 0xFFF) < 0x220) cpu.next_event = 0;
    else if ((addr & 0xFFFFF000u) == 0x04000000u && (addr & 0xFFF) >= 0x240 && (addr & 0xFFF) < 0x250) map_pages();
}

// ---- scheduling ----

void Arm7Core::start() {
    melonDS::ARMv4& a = nds_.ARM7;
    const bool thumb = a.CPSR & 0x20;
    const u32 pc = a.R[15] - (thumb ? 2 : 4);
    from_melon();
    fibers_.push_back({fiber_create(1u << 20, &Arm7Core::fiber_main, this), pc | (thumb ? 1u : 0u), true, false});
    current_fiber_ = 0;
    enter_fiber_lr_ring(0, 0);
    cpu.cycles = int64_t(nds_.ARM7Timestamp);
    started_ = true;
    log("ARM7: recompiled code takes over at %08x (cpsr %08x)\n", pc, cpsr());
}

void Arm7Core::fiber_main(void* arg) {
    Arm7Core* self = static_cast<Arm7Core*>(arg);
    self->rt_.cleanup_dead_fibers(self->fibers_);
    const u32 pc = self->fibers_[self->current_fiber_].start_pc;
    const u32 lr = self->cpu.r[14];
    self->call(pc);
    self->call(lr);  // a thread function returned to its initial LR (OS_ExitThread)
    fatal("ARM7: guest thread started at %08x ran past its exit function %08x", pc, lr);
}

void Arm7Core::run_until(u64 target, Fiber* caller) {
    if (!started_) start();
    map_pages();
    melonDS::ARMv4& a = nds_.ARM7;
    if (a.Halted) {
        if (a.Halted == 2) a.Halted = 0;
        else if (nds_.HaltInterrupted(1)) a.Halted = 0;
        else {
            nds_.ARM7Timestamp = target;
            return;
        }
    }
    target_ = target;
    caller_ = caller;
    cpu.cycles = int64_t(nds_.ARM7Timestamp);
    cpu.next_event = 0;  // (IRQs are checked on the way back in)
    fiber_switch(caller, fibers_[current_fiber_].fiber);
}

void Arm7Core::yield() {
    if (nds_.ARM7.Halted && cpu.cycles < int64_t(target_)) cpu.cycles = int64_t(target_);  // (halted: time passes)
    nds_.ARM7Timestamp = u64(cpu.cycles);
    fiber_switch(fibers_[current_fiber_].fiber, caller_);
    cpu.cycles = int64_t(nds_.ARM7Timestamp);
}

void Arm7Core::poll() {
    while (cpu.cycles >= int64_t(target_) || nds_.ARM7.Halted || (nds_.CPUStop & melonDS::CPUStop_DMA7)) yield();
    if (irq_pending()) take_irq();
    cpu.next_event = int64_t(target_);
}

void Arm7Core::halt() {
    nds_.ARM7.Halt(1);
    poll();
}

bool Arm7Core::irq_pending() const { return nds_.ARM7.IRQ && !(cpu.cpsr_ctrl & 0x80); }

// BIOS IRQ entry: stmfd sp!, {r0-r3, r12, lr}; mov r0, #0x04000000; add lr, pc, #0; ldr pc, [r0, #-4]; then
// ldmfd sp!, {r0-r3, r12, lr}; subs pc, lr, #4. The interrupted "PC" is the current fiber's token (see ARM9).
void Arm7Core::take_irq() {
    const u32 old = cpsr();
    swap_banks(old & 0x1F, 0x12);
    cpu.cpsr_ctrl = 0x92 | (old & 0x40);
    bank_irq_[2] = old;
    fibers_[current_fiber_].saved = true;
    cpu.r[14] = current_token() + 4;
    u32 sp = cpu.r[13] - 24;
    const u32 frame[6] = {cpu.r[0], cpu.r[1], cpu.r[2], cpu.r[3], cpu.r[12], cpu.r[14]};
    for (int i = 0; i < 6; i++) ntr_wr32(&cpu, sp + 4 * i, frame[i]);
    cpu.r[13] = sp;
    cpu.r[0] = 0x04000000;
    cpu.r[14] = kBiosIrqReturn;
    call(ntr_rd32(&cpu, kIrqVector7));
    if ((cpu.cpsr_ctrl & 0x1F) != 0x12) die("IRQ handler returned in another mode", cpu.cpsr_ctrl, 0);
    sp = cpu.r[13];
    cpu.r[0] = ntr_rd32(&cpu, sp);
    cpu.r[1] = ntr_rd32(&cpu, sp + 4);
    cpu.r[2] = ntr_rd32(&cpu, sp + 8);
    cpu.r[3] = ntr_rd32(&cpu, sp + 12);
    cpu.r[12] = ntr_rd32(&cpu, sp + 16);
    cpu.r[14] = ntr_rd32(&cpu, sp + 20);
    cpu.r[13] = sp + 24;
    const u32 pc = cpu.r[14] - 4;
    const u32 spsr = bank_irq_[2];
    set_cpsr(spsr, 0xFFFFFFFF);
    resume_at(pc | ((spsr >> 5) & 1));
}

// ---- CPU modes ----

void Arm7Core::swap_banks(u32 old_mode, u32 new_mode) {
    old_mode &= 0x1F;
    new_mode &= 0x1F;
    if (old_mode == new_mode) return;
    auto bank = [&](u32 mode) -> u32* {
        switch (mode) {
        case 0x11: return &bank_fiq_[5];
        case 0x12: return bank_irq_;
        case 0x13: return bank_svc_;
        case 0x17: return bank_abt_;
        case 0x1B: return bank_und_;
        default: return bank_usr_;
        }
    };
    if (old_mode == 0x11)
        for (int i = 0; i < 5; i++) {
            bank_fiq_[i] = cpu.r[8 + i];
            cpu.r[8 + i] = fiq_usr_[i];
        }
    u32* ob = bank(old_mode);
    ob[0] = cpu.r[13];
    ob[1] = cpu.r[14];
    u32* nb = bank(new_mode);
    cpu.r[13] = nb[0];
    cpu.r[14] = nb[1];
    if (new_mode == 0x11)
        for (int i = 0; i < 5; i++) {
            fiq_usr_[i] = cpu.r[8 + i];
            cpu.r[8 + i] = bank_fiq_[i];
        }
}

void Arm7Core::set_cpsr(u32 value, u32 mask) {
    const u32 old = cpsr();
    const u32 nv = (old & ~mask) | (value & mask);
    cpu.n = nv >> 31;
    cpu.z = (nv >> 30) & 1;
    cpu.c = (nv >> 29) & 1;
    cpu.v = (nv >> 28) & 1;
    cpu.q = 0;
    swap_banks(old & 0x1F, nv & 0x1F);
    cpu.cpsr_ctrl = nv & 0xFF;
    if ((old & 0x80) && !(nv & 0x80)) cpu.next_event = 0;
}

u32* Arm7Core::spsr_slot() {
    static u32 dummy;
    switch (cpu.cpsr_ctrl & 0x1F) {
    case 0x11: return &bank_fiq_[7];
    case 0x12: return &bank_irq_[2];
    case 0x13: return &bank_svc_[2];
    case 0x17: return &bank_abt_[2];
    case 0x1B: return &bank_und_[2];
    default: dummy = cpsr(); return &dummy;
    }
}

u32 Arm7Core::user_reg(u32 r) {
    const u32 mode = cpu.cpsr_ctrl & 0x1F;
    if (mode == 0x10 || mode == 0x1F) return cpu.r[r];
    if (r >= 13 && r <= 14) return bank_usr_[r - 13];
    if (mode == 0x11 && r >= 8 && r <= 12) return fiq_usr_[r - 8];
    return cpu.r[r];
}

void Arm7Core::set_user_reg(u32 r, u32 v) {
    const u32 mode = cpu.cpsr_ctrl & 0x1F;
    if (mode == 0x10 || mode == 0x1F) cpu.r[r] = v;
    else if (r >= 13 && r <= 14) bank_usr_[r - 13] = v;
    else if (mode == 0x11 && r >= 8 && r <= 12) fiq_usr_[r - 8] = v;
    else cpu.r[r] = v;
}

void Arm7Core::exception_return(u32 target) { die("exception return is not supported", target, cpsr()); }

// melonDS keeps the current mode's registers in R and swaps a bank in on a mode change (ARM::UpdateMode): while in a
// banked mode M, R_M holds the user registers. Here the banks hold every mode but the current one.
void Arm7Core::from_melon() {
    melonDS::ARMv4& a = nds_.ARM7;
    for (int i = 0; i < 15; i++) cpu.r[i] = a.R[i];
    const u32 cpsr = a.CPSR, mode = cpsr & 0x1F;
    cpu.n = cpsr >> 31;
    cpu.z = (cpsr >> 30) & 1;
    cpu.c = (cpsr >> 29) & 1;
    cpu.v = (cpsr >> 28) & 1;
    cpu.q = 0;
    cpu.cpsr_ctrl = cpsr & 0xFF;
    if (mode == 0x11) {
        for (int i = 0; i < 5; i++) fiq_usr_[i] = a.R_FIQ[i];
        bank_usr_[0] = a.R_FIQ[5];
        bank_usr_[1] = a.R_FIQ[6];
    } else {
        for (int i = 0; i < 7; i++) bank_fiq_[i] = a.R_FIQ[i];
    }
    bank_fiq_[7] = a.R_FIQ[7];
    struct B { u32 mode; u32* ours; u32* theirs; } banks[] = {
        {0x12, bank_irq_, a.R_IRQ}, {0x13, bank_svc_, a.R_SVC}, {0x17, bank_abt_, a.R_ABT}, {0x1B, bank_und_, a.R_UND}};
    for (B& b : banks) {
        if (mode == b.mode) {
            bank_usr_[0] = b.theirs[0];
            bank_usr_[1] = b.theirs[1];
        } else {
            b.ours[0] = b.theirs[0];
            b.ours[1] = b.theirs[1];
        }
        b.ours[2] = b.theirs[2];
    }
}

void Arm7Core::to_melon() {
    melonDS::ARMv4& a = nds_.ARM7;
    for (int i = 0; i < 15; i++) a.R[i] = cpu.r[i];
    const u32 c = cpsr(), mode = c & 0x1F;
    a.CPSR = c;
    if (mode == 0x11) {
        for (int i = 0; i < 5; i++) a.R_FIQ[i] = fiq_usr_[i];
        a.R_FIQ[5] = bank_usr_[0];
        a.R_FIQ[6] = bank_usr_[1];
    } else {
        for (int i = 0; i < 7; i++) a.R_FIQ[i] = bank_fiq_[i];
    }
    a.R_FIQ[7] = bank_fiq_[7];
    struct B { u32 mode; u32* ours; u32* theirs; } banks[] = {
        {0x12, bank_irq_, a.R_IRQ}, {0x13, bank_svc_, a.R_SVC}, {0x17, bank_abt_, a.R_ABT}, {0x1B, bank_und_, a.R_UND}};
    for (B& b : banks) {
        if (mode == b.mode) {
            b.theirs[0] = bank_usr_[0];
            b.theirs[1] = bank_usr_[1];
        } else {
            b.theirs[0] = b.ours[0];
            b.theirs[1] = b.ours[1];
        }
        b.theirs[2] = b.ours[2];
    }
}

// ---- calls ----

const NtrFuncEntry* Arm7Core::lookup(u32 target) const {
    // Debug: NTR_ARM7_INTERP=lo-hi[,lo-hi...] runs the recompiled functions in those ranges on the interpreter
    // (for bisecting a recompiler bug).
    static const std::vector<std::pair<u32, u32>> interp_ranges = [] {
        std::vector<std::pair<u32, u32>> v;
        if (const char* e = std::getenv("NTR_ARM7_INTERP")) {
            for (const char* p = e; *p;) {
                char* end;
                const u32 lo = u32(std::strtoul(p, &end, 16));
                if (*end != '-') break;
                const u32 hi = u32(std::strtoul(end + 1, &end, 16));
                v.push_back({lo, hi});
                p = *end == ',' ? end + 1 : end;
            }
        }
        return v;
    }();
    for (auto [lo, hi] : interp_ranges)
        if ((target & ~1u) >= lo && (target & ~1u) < hi) return nullptr;
    auto it = functions_.find(target);
    return it == functions_.end() || it->second.empty() ? nullptr : it->second[0];
}

void Arm7Core::call(u32 target) {
    if (is_token(target & ~1u)) die("call to a suspended-thread token", target, cpu.r[14]);
    if (const NtrFuncEntry* e = lookup(target)) {
        e->fn(&cpu);
        return;
    }
    if (target == kBiosIrqReturn || target == kHleCallReturn) die("unbalanced return", target, cpu.r[13]);
    interpret(target, cpu.r[14]);
}

void Arm7Core::jump(u32 target, u32 from, u32 entry_lr) {
    if (lookup(target)) {
        cpu.tail_lr = entry_lr;
        call(target);
        cpu.tail_lr = 0;
        return;
    }
    (void)from;
    interpret(target, entry_lr);
}

// Guest code without a recompiled function, on melonDS's ARMv4 interpreter, until it returns to `stop` (with the stack
// unwound). IRQs stay masked in there; they are taken at the polls in between, as for the ARM9.
void Arm7Core::interpret(u32 target, u32 stop) {
    melonDS::ARMv4& a = nds_.ARM7;
    const u32 a_target = target & ~1u;
    if (!(a_target < 0x00010000u || (a_target >= 0x02000000u && a_target < 0x04000000u)) || is_token(a_target))
        die("no code at this address", target, stop);
    const bool quiet = std::getenv("NTR_INTERP_QUIET") != nullptr;
    // Boot trampolines: excluded by address range (they are the same instructions every boot).
    const u32 ta = target & ~1u;
    const bool boot_trampoline = (ta >= 0x03800000u && ta <= 0x03800024u) ||
                                  (ta >= 0x0380fb78u && ta <= 0x0380fb7cu);
    if (interp_seen_[target]++ == 0 && !quiet && !boot_trampoline)
        log("interpreter fallback: ARM7 pc=0x%08x (no recompiled code at this address)\n", target);
    interp_entries_++;
    const u32 ctrl = cpu.cpsr_ctrl, stop_sp = cpu.r[13];
    stop &= ~1u;
    // The interpreter sees the real I/F bits (code here may read or change them: OS_DisableInterrupts and the like),
    // but never takes an IRQ itself (a.IRQ is cleared around each step); IRQs are taken at the polls in between.
    auto load = [&](u32 pc) {
        to_melon();
        a.CPSR = cpsr() & ~0x20u;  // (JumpTo sets Thumb from bit 0)
        nds_.ARM7Timestamp = u64(cpu.cycles);
        a.JumpTo(pc);
    };
    auto store = [&] {
        const u32 flags = a.CPSR & 0xC0u;
        from_melon();
        cpu.cpsr_ctrl = (ctrl & ~0xC0u) | flags;
        cpu.cycles = int64_t(nds_.ARM7Timestamp);
    };
    auto pc_of = [&] { return a.R[15] - ((a.CPSR & 0x20) ? 2 : 4); };
    load(target);
    u32 expect = ~0u;  // where execution goes without a branch (only a branch can reach a function's entry)
    u32 ring_pc[32], ring_lr[32], ring_n = 0;  // (for the report if this code leaves guest code)
    for (;;) {
        const u32 pc = pc_of();
        ring_pc[ring_n & 31] = pc | ((a.CPSR >> 5) & 1);
        ring_lr[ring_n++ & 31] = a.R[14];
        if (pc < 0x02000000u || pc >= 0x04000000u) {
            store();
            for (u32 i = ring_n > 32 ? ring_n - 32 : 0; i < ring_n; i++) log("  interpreted %08x (lr %08x)\n", ring_pc[i & 31], ring_lr[i & 31]);
            die("interpreted code left guest code", pc, target);
        }
        if (pc == stop && a.R[13] >= stop_sp) break;
        // Reached a recompiled function (the boot stub jumps to the main program through code it puts on the stack;
        // interpreted code can call recompiled functions): run it natively. It returns to LR, where interpretation
        // goes on (or stops).
        if (pc != expect && pc != (target & ~1u)) {
            const u32 thumb_bit = (a.CPSR >> 5) & 1;
            const u32 key = lookup(pc | thumb_bit) ? (pc | thumb_bit) : lookup(pc) ? pc : ~0u;
            if (key != ~0u) {
                store();
                const u32 ret = cpu.r[14];
                call(key);
                if ((ret & ~1u) == stop && cpu.r[13] >= stop_sp) return;
                load(ret);
                expect = ~0u;
                continue;
            }
        }
        // A BIOS call: done here, as from recompiled code, instead of letting the interpreter enter the BIOS.
        {
            const bool thumb = a.CPSR & 0x20;
            int number = -1;
            if (thumb) {
                const u32 op = ntr_rd16(&cpu, pc);
                if ((op & 0xFF00u) == 0xDF00u) number = int(op & 0xFF);
            } else {
                const u32 op = ntr_rd32(&cpu, pc);
                if ((op & 0xFF000000u) == 0xEF000000u) number = int((op >> 16) & 0xFF);
                else if ((op & 0x0F000000u) == 0x0F000000u) die("conditional SWI in interpreted ARM7 code", pc, op);
            }
            if (number >= 0) {
                store();
                // (store() gives back the caller's CPSR; the BIOS needs this code's state: Thumb or not, for the
                // return address and for finding the SWI number from SPSR.)
                cpu.cpsr_ctrl = (ctrl & ~0x20u) | (thumb ? 0x20u : 0u);
                swi(u32(number), pc);
                cpu.cpsr_ctrl = (cpu.cpsr_ctrl & ~0x20u) | (ctrl & 0x20u);
                load((pc + (thumb ? 2 : 4)) | (thumb ? 1u : 0u));
                expect = pc + (thumb ? 2 : 4);
                continue;
            }
        }
        if ((a.CPSR & 0x1F) != (ctrl & 0x1F)) {
            store();
            die("interpreted code changed mode", pc, a.CPSR);
        }
        const u64 saved = nds_.ARM7Target;
        nds_.ARM7Target = nds_.ARM7Timestamp + 1;
        // (What an IRQ entry by melonDS would overwrite, to undo it below.)
        const u32 old_r14 = a.R[14], old_irq[3] = {a.R_IRQ[0], a.R_IRQ[1], a.R_IRQ[2]};
        const bool was_irq_mode = (a.CPSR & 0x1F) == 0x12;
        if (nds_.InterpreterCensus.ctx)
            a.Execute<melonDS::CPUExecuteMode::Interpreter, true>();
        else
            a.Execute<melonDS::CPUExecuteMode::Interpreter>();
        nds_.ARM7Target = saved;
        if ((a.CPSR & 0x1F) == 0x12 && pc_of() == 0x18 && !(a.CPSR & 0x20)) {
            // melonDS took an IRQ after the step (IRQs enabled here, maybe nested in an IRQ handler): undo the
            // exception entry, and take it as recompiled code does, at the poll.
            const u32 ret = a.R[14] - 4;
            a.JumpTo(ret, true);
            if (was_irq_mode) a.R[14] = old_r14;
            for (int i = 0; i < 3; i++) a.R_IRQ[i] = old_irq[i];
            const u32 resume = pc_of() | ((a.CPSR >> 5) & 1);
            store();
            poll();
            load(resume);
            expect = ~0u;
            continue;
        }
        expect = pc + ((a.CPSR & 0x20) ? 2 : 4);
        if (a.Halted || int64_t(nds_.ARM7Timestamp) >= cpu.next_event || (nds_.CPUStop & melonDS::CPUStop_DMA7)) {
            const u32 resume = pc_of() | ((a.CPSR >> 5) & 1);
            store();
            poll();
            load(resume);
        }
    }
    store();
}

// ---- BIOS calls ----

void Arm7Core::swi(u32 number, u32 pc) {
    NtrCpu* c = &cpu;
    switch (number) {
    case 0x03:  // WaitByLoop: "subs r0, #1; bgt" in the BIOS, 3 cycles a loop as on melonDS's BIOS. (This matters: the
                // ARM9's side of the PXI handshake gives up after a fixed count of reads, which an overclocked ARM9
                // gets through in less time, so a slower wait here stalls the boot.)
        cpu.cycles += int64_t(cpu.r[0]) * 3;
        // Let the other CPU catch up before the code goes on: a wait is usually followed by a look at what the ARM9
        // did meanwhile (the PXI handshake reads IPCSYNC right after), which it must see.
        if (cpu.cycles >= cpu.next_event) poll();
        return;
    case 0x04:    // IntrWait(discard, flags)
    case 0x05: {  // VBlankIntrWait
        const u32 discard = number == 0x05 ? 1 : cpu.r[0], flags = number == 0x05 ? 1 : cpu.r[1];
        bus_write32(0x04000208, 1);  // IME = 1 (the BIOS forces it)
        if (discard) ntr_wr32(c, kIntrCheck7, ntr_rd32(c, kIntrCheck7) & ~flags);
        for (;;) {
            const u32 v = ntr_rd32(c, kIntrCheck7);
            if (v & flags) {
                ntr_wr32(c, kIntrCheck7, v & ~(v & flags));
                return;
            }
            nds_.ARM7.Halt(1);
            while (nds_.ARM7.Halted || cpu.cycles >= int64_t(target_)) yield();
            // The BIOS waits with IRQs enabled, so the game's handler runs (and sets the flags) inside.
            if (nds_.ARM7.IRQ) {
                const u32 saved = cpu.cpsr_ctrl;
                cpu.cpsr_ctrl &= ~0x80u;
                take_irq();
                cpu.cpsr_ctrl = (cpu.cpsr_ctrl & ~0x80u) | (saved & 0x80u);
            }
        }
    }
    case 0x06:  // Halt
        halt();
        return;
    case 0x0F:  // IsDebugger
        cpu.r[0] = 0;
        return;
    default:
        bios_swi(number, pc);
        return;
    }
}

// The rest on melonDS's interpreter, through FreeBIOS's own SWI handler: SVC mode, LR = return address, from 0x08
// until it returns there.
void Arm7Core::bios_swi(u32 number, u32 pc) {
    melonDS::ARMv4& a = nds_.ARM7;
    if ((number == 0x0Eu || number == 0x1Cu) && nds_.ConsoleType == 1 && arm7_swi_hle_enabled(number)) {
        static const bool swi_verify = [] {
            const char* v = std::getenv("NTR_SWI_VERIFY");
            return v && v[0] && std::string(v) != "0";
        }();
        static bool verified_0e = false;
        static bool verified_1c = false;
        bool& already_verified = (number == 0x0Eu) ? verified_0e : verified_1c;

        // Decode Thumb vs ARM caller state once (shared by differential check and SWI 0x0E stack writes).
        const u32 w = ntr_rd32(&cpu, pc & ~3u);
        const bool arm = !(pc & 3) && (w & 0x0F000000u) == 0x0F000000u && ((w >> 16) & 0xFFu) == number;
        const bool thumb = !arm;
        const u32 old = (cpsr() & ~0x20u) | (thumb ? 0x20u : 0u);
        const u32 ret = pc + (thumb ? 2 : 4);
        const u32 mode = old & 0x1Fu;
        const u32 sp_svc = (mode == 0x13u) ? cpu.r[13] : bank_svc_[0];
        const u32 sp_sys = (mode == 0x1Fu || mode == 0x10u) ? cpu.r[13] : bank_svc_[0];
        const u32 lr_sys = (mode == 0x1Fu || mode == 0x10u) ? cpu.r[14] : 0u;

        // Optional one-shot differential verification against the real FreeBIOS interpreter.
        if (swi_verify && !already_verified) {
            already_verified = true;
            const u32 saved_r[16] = {
                cpu.r[0], cpu.r[1], cpu.r[2], cpu.r[3], cpu.r[4], cpu.r[5], cpu.r[6], cpu.r[7],
                cpu.r[8], cpu.r[9], cpu.r[10], cpu.r[11], cpu.r[12], cpu.r[13], cpu.r[14], cpu.r[15]
            };
            const u32 saved_ctrl = cpu.cpsr_ctrl;
            const u32 saved_n = cpu.n, saved_z = cpu.z, saved_c = cpu.c, saved_v = cpu.v;
            const int64_t saved_cycles = cpu.cycles;
            const u32 saved_bank_svc[3] = {bank_svc_[0], bank_svc_[1], bank_svc_[2]};
            const u32 saved_bank_irq[3] = {bank_irq_[0], bank_irq_[1], bank_irq_[2]};
            const u32 saved_bank_usr[2] = {bank_usr_[0], bank_usr_[1]};
            const u32 saved_arm_cpsr = a.CPSR;
            const int32_t saved_arm_cycles = a.Cycles;
            const u8 saved_arm_irq = a.IRQ;
            const u8 saved_arm_halted = a.Halted;
            u32 saved_arm_r[16];
            for (int i = 0; i < 16; ++i) saved_arm_r[i] = a.R[i];
            const u64 saved_ts = nds_.ARM7Timestamp;
            const u64 saved_target = nds_.ARM7Target;

            u32 saved_svc_mem[16], saved_sys_mem[16];
            for (u32 i = 0; i < 16; ++i) {
                saved_svc_mem[i] = ntr_rd32(&cpu, sp_svc - (i + 1) * 4);
                saved_sys_mem[i] = ntr_rd32(&cpu, sp_sys - (i + 1) * 4);
            }

            // 1. Run real FreeBIOS interpreter on a saved context.
            set_cpsr((old & ~0xFFu) | 0x93, 0xFFu);
            bank_svc_[2] = old;
            cpu.r[14] = ret;
            to_melon();
            a.CPSR = (old & ~0xFFu) | 0x93;
            nds_.ARM7Timestamp = u64(saved_cycles);
            a.JumpTo(0x00000008);
            auto pc_of = [&] { return a.R[15] - ((a.CPSR & 0x20) ? 2 : 4); };
            u64 steps = 0;
            while (!(pc_of() == ret && (a.CPSR & 0x1F) == mode)) {
                const u64 st = nds_.ARM7Target;
                nds_.ARM7Target = nds_.ARM7Timestamp + 1;
                const u8 irq = a.IRQ;
                a.IRQ = 0;
                a.Execute<melonDS::CPUExecuteMode::Interpreter>();
                a.IRQ = irq;
                nds_.ARM7Target = st;
                if (++steps > 50000000) die("SWI verify: BIOS call does not return", number, pc);
                if (a.Halted) die("SWI verify: BIOS call halted the CPU", number, pc);
            }
            const u32 interp_r[4] = {a.R[0], a.R[1], a.R[2], a.R[3]};
            const int64_t interp_cycles = int64_t(nds_.ARM7Timestamp) - saved_cycles;
            u32 interp_svc_mem[16], interp_sys_mem[16];
            for (u32 i = 0; i < 16; ++i) {
                interp_svc_mem[i] = ntr_rd32(&cpu, sp_svc - (i + 1) * 4);
                interp_sys_mem[i] = ntr_rd32(&cpu, sp_sys - (i + 1) * 4);
            }

            // 2. Restore original context + stack windows.
            for (int i = 0; i < 16; ++i) cpu.r[i] = saved_r[i];
            cpu.cpsr_ctrl = saved_ctrl;
            cpu.n = saved_n; cpu.z = saved_z; cpu.c = saved_c; cpu.v = saved_v;
            cpu.cycles = saved_cycles;
            for (int i = 0; i < 3; ++i) { bank_svc_[i] = saved_bank_svc[i]; bank_irq_[i] = saved_bank_irq[i]; }
            for (int i = 0; i < 2; ++i) bank_usr_[i] = saved_bank_usr[i];
            for (int i = 0; i < 16; ++i) a.R[i] = saved_arm_r[i];
            a.CPSR = saved_arm_cpsr;
            a.Cycles = saved_arm_cycles;
            a.IRQ = saved_arm_irq;
            a.Halted = saved_arm_halted;
            nds_.ARM7Timestamp = saved_ts;
            nds_.ARM7Target = saved_target;
            for (u32 i = 0; i < 16; ++i) {
                ntr_wr32(&cpu, sp_svc - (i + 1) * 4, saved_svc_mem[i]);
                ntr_wr32(&cpu, sp_sys - (i + 1) * 4, saved_sys_mem[i]);
            }

            // 3. Compute HLE result on the restored context.
            u32 hle_r[4] = {saved_r[0], saved_r[1], saved_r[2], saved_r[3]};
            nds_.ARM7Timestamp = u64(saved_cycles);
            const bool ok = arm7_hle_swi(nds_, number, hle_r);
            int64_t hle_cycles = 0;
            bool match = ok;
            char reason[256] = {};
            if (number == 0x1Cu) {
                hle_cycles = 49;
            } else {
                const u32 halfwords = saved_r[2] >> 1;
                hle_cycles = (halfwords > 0) ? int64_t(55u + 50u * halfwords) : 0;
            }
            if (!ok) {
                std::snprintf(reason, sizeof(reason), "HLE declined SWI");
            } else {
                for (int i = 0; i < 4; ++i) {
                    if (hle_r[i] != interp_r[i]) {
                        match = false;
                        std::snprintf(reason, sizeof(reason), "r%d hle=%08x interp=%08x", i, hle_r[i], interp_r[i]);
                        break;
                    }
                }
                if (match && hle_cycles != interp_cycles) {
                    match = false;
                    std::snprintf(reason, sizeof(reason), "cycles hle=%lld interp=%lld",
                                  (long long)hle_cycles, (long long)interp_cycles);
                }
                if (match && number == 0x0Eu) {
                    // Verify the 6 dead stack words reproduced for SWI 0x0E.
                    const u32 exp_svc[4] = {ret, saved_r[12], saved_r[4], old};
                    for (int i = 0; i < 4; ++i) {
                        if (exp_svc[i] != interp_svc_mem[i]) {
                            match = false;
                            std::snprintf(reason, sizeof(reason), "stack_svc[-%d] hle=%08x interp=%08x",
                                          (i + 1) * 4, exp_svc[i], interp_svc_mem[i]);
                            break;
                        }
                    }
                    if (match && (mode == 0x1Fu || mode == 0x10u)) {
                        if (lr_sys != interp_sys_mem[0] || saved_r[5] != interp_sys_mem[1]) {
                            match = false;
                            std::snprintf(reason, sizeof(reason), "stack_sys hle=(%08x,%08x) interp=(%08x,%08x)",
                                          lr_sys, saved_r[5], interp_sys_mem[0], interp_sys_mem[1]);
                        }
                    }
                }
            }
            if (!match) {
                arm7_swi_hle_disable(number, reason);
            } else {
                log("SWI verify: SWI 0x%02X PASS (r0..r3 match, cycles=%lld, %s)\n",
                    number, (long long)interp_cycles,
                    (number == 0x0Eu) ? "6 stack words match" : "table lookup");
            }
        }

        if (arm7_swi_hle_enabled(number)) {
            u32 r[4] = {cpu.r[0], cpu.r[1], cpu.r[2], cpu.r[3]};
            nds_.ARM7Timestamp = u64(cpu.cycles);
            if (arm7_hle_swi(nds_, number, r)) {
                const u32 orig_len = cpu.r[2];
                for (int i = 0; i < 4; i++) cpu.r[i] = r[i];
                if (number == 0x1Cu) {
                    // FreeBIOS TWL ARM7 SWI 0x1C executes 22 instructions (49 ARM7 cycles);
                    // keep exact cycle accounting so sound-driver timing stays byte-identical.
                    cpu.cycles += 49;
                    if (cpu.cycles >= cpu.next_event) poll();
                } else {
                    // Reproduce FreeBIOS TWL ARM7 SWI dispatcher (0x1080..0x109c) and SWI 0x0E (0x13a4)
                    // dead stack writes so ARM7WRAM below SP stays byte-identical to melonDS.
                    ntr_wr32(&cpu, sp_svc - 4, ret);
                    ntr_wr32(&cpu, sp_svc - 8, cpu.r[12]);
                    ntr_wr32(&cpu, sp_svc - 12, cpu.r[4]);
                    ntr_wr32(&cpu, sp_svc - 16, old);
                    if (mode == 0x1Fu || mode == 0x10u) {
                        ntr_wr32(&cpu, sp_sys - 4, lr_sys);
                        ntr_wr32(&cpu, sp_sys - 8, cpu.r[5]);
                    }
                    // FreeBIOS TWL ARM7 SWI 0x0E (GetCRC16): measured exact 2855 cycles for 56 halfwords
                    // (112 bytes) = 55 + 50 * halfwords. Exact for all observed calls.
                    const u32 halfwords = orig_len >> 1;
                    if (halfwords > 0) {
                        cpu.cycles += int64_t(55u + 50u * halfwords);
                        if (cpu.cycles >= cpu.next_event) poll();
                    }
                }
                return;
            }
        }
    } else {
        u32 r[4] = {cpu.r[0], cpu.r[1], cpu.r[2], cpu.r[3]};
        nds_.ARM7Timestamp = u64(cpu.cycles);
        if (arm7_hle_swi(nds_, number, r)) {
            for (int i = 0; i < 4; i++) cpu.r[i] = r[i];
            return;
        }
    }
    // Thumb or ARM from the instruction itself (recompiled code doesn't keep CPSR.T): the BIOS finds the SWI number
    // through SPSR.T and the return address.
    const u32 w = ntr_rd32(&cpu, pc & ~3u);
    const bool arm = !(pc & 3) && (w & 0x0F000000u) == 0x0F000000u && ((w >> 16) & 0xFFu) == number;
    const bool thumb = !arm;
    const u32 caller_t = cpsr() & 0x20u;
    const u32 old = (cpsr() & ~0x20u) | (thumb ? 0x20u : 0u);
    const u32 ret = pc + (thumb ? 2 : 4);
    set_cpsr((old & ~0xFFu) | 0x93, 0xFFu);
    bank_svc_[2] = old;
    cpu.r[14] = ret;  // (the BIOS reads the SWI instruction before it; SPSR gives the mode back)
    to_melon();
    a.CPSR = (old & ~0xFFu) | 0x93;
    nds_.ARM7Timestamp = u64(cpu.cycles);
    a.JumpTo(0x00000008);
    auto pc_of = [&] { return a.R[15] - ((a.CPSR & 0x20) ? 2 : 4); };
    u64 steps = 0;
    while (!(pc_of() == ret && (a.CPSR & 0x1F) == (old & 0x1F))) {
        const u64 saved = nds_.ARM7Target;
        nds_.ARM7Target = nds_.ARM7Timestamp + 1;
        const u8 irq = a.IRQ;
        a.IRQ = 0;
        if (nds_.InterpreterCensus.ctx)
            a.Execute<melonDS::CPUExecuteMode::Interpreter, true>();
        else
            a.Execute<melonDS::CPUExecuteMode::Interpreter>();
        a.IRQ = irq;
        nds_.ARM7Target = saved;
        if (++steps > 50000000) die("BIOS call does not return", number, pc);
        if (a.Halted) die("BIOS call halted the CPU (not handled yet)", number, pc);
    }
    from_melon();
    cpu.cpsr_ctrl = (cpu.cpsr_ctrl & ~0x20u) | caller_t;
    cpu.cycles = int64_t(nds_.ARM7Timestamp);
    if (cpu.cycles >= cpu.next_event) poll();
}

// ---- guest threads ----

void Arm7Core::resume_at(u32 pc) {
    u32 k;
    if (is_token(pc & ~1u)) {
        k = ((pc & ~1u) - kFiberToken7Base) / 4;
        if (k == current_fiber_) {
            fibers_[k].saved = false;
            return;
        }
        if (k >= fibers_.size() || !fibers_[k].alive) die("resume of a dead guest thread", pc, k);
    } else {
        k = u32(fibers_.size());
        fibers_.push_back({fiber_create(1u << 20, &Arm7Core::fiber_main, this), pc, true, false});
    }
    const u32 prev = current_fiber_;
    if (!fibers_[prev].saved) fibers_[prev].alive = false;
    current_fiber_ = k;
    fibers_[k].saved = false;
    enter_fiber_lr_ring(prev, k);
    fiber_switch(fibers_[prev].fiber, fibers_[k].fiber);
    rt_.cleanup_dead_fibers(fibers_);
}

void Arm7Core::enter_fiber_lr_ring(u32 prev, u32 k) {
    if (cpu.unwind_to) die("guest thread switch during an early return", cpu.unwind_to, 0);
    if (prev != k) fibers_[prev].lr_depth = cpu.lr_depth;
    GuestFiber& f = fibers_[k];
    if (!f.lr_ring) f.lr_ring.reset(new u32[NTR_LR_RING]());
    cpu.lr_ring = f.lr_ring.get();
    cpu.lr_depth = f.lr_depth;
}

void Arm7Core::discard_token(u32 pc) {
    if (!is_token(pc & ~1u)) return;
    const u32 k = ((pc & ~1u) - kFiberToken7Base) / 4;
    if (k < fibers_.size() && k != current_fiber_) fibers_[k].alive = false;
    rt_.cleanup_dead_fibers(fibers_);
}

// OS_IrqHandler (see the header). Same register values at the handler as the original.
void Arm7Core::irq_dispatch(u32 table, u32 table2, u32 save_area, u32 thread_switch) {
    NtrCpu* c = &cpu;
    const u32 entry_lr = cpu.r[14];
    cpu.r[13] -= 4;
    ntr_wr32(c, cpu.r[13], entry_lr);  // stmdb sp!, {lr}
    u32 ip = 0x04000210;
    if (!ntr_rd32(c, 0x04000208)) {
        cpu.r[13] += 4;  // ldmeq sp!, {pc}
        return;
    }
    u32 pending = ntr_rd32(c, 0x04000210) & ntr_rd32(c, 0x04000214), tbl = table;
    if (!pending) {
        ip = 0x04000218;
        pending = ntr_rd32(c, 0x04000218) & ntr_rd32(c, 0x0400021C);
        tbl = table2;
        if (!pending) {
            cpu.r[13] += 4;
            return;
        }
    }
    u32 index = 0;
    while (!((pending >> index) & 1)) index++;
    ntr_wr32(c, ip + 4, 1u << index);
    const u32 handler = ntr_rd32(c, tbl + index * 4);
    for (int i = 4; i <= 11; i++) ntr_wr32(c, save_area + u32(i - 4) * 4, cpu.r[i]);
    ntr_wr32(c, save_area + 32, cpu.r[13]);
    cpu.r[0] = handler;
    cpu.r[1] = tbl;
    cpu.r[2] = save_area;
    cpu.r[3] = 1;
    cpu.r[12] = ip;
    cpu.r[14] = thread_switch;
    call(handler);
    cpu.r[14] = entry_lr;  // the handler "returned" to the thread switch, which pops the BIOS return address
    call(thread_switch);
}

// ---- rollback ----

void Arm7Core::save(Saved& s) const {
    s.started = started_;
    s.cpu = cpu;
    std::memcpy(s.bank_usr, bank_usr_, sizeof bank_usr_);
    std::memcpy(s.bank_fiq, bank_fiq_, sizeof bank_fiq_);
    std::memcpy(s.bank_svc, bank_svc_, sizeof bank_svc_);
    std::memcpy(s.bank_abt, bank_abt_, sizeof bank_abt_);
    std::memcpy(s.bank_irq, bank_irq_, sizeof bank_irq_);
    std::memcpy(s.bank_und, bank_und_, sizeof bank_und_);
    std::memcpy(s.fiq_usr, fiq_usr_, sizeof fiq_usr_);
    s.fibers.resize(fibers_.size());
    for (size_t i = 0; i < fibers_.size(); i++) {
        const GuestFiber& f = fibers_[i];
        Saved::FiberState& o = s.fibers[i];
        o.fiber = f.fiber;
        o.start_pc = f.start_pc;
        o.alive = f.alive;
        o.saved = f.saved;
        o.lr_depth = f.lr_depth;
        if (f.lr_ring) o.lr_ring.assign(f.lr_ring.get(), f.lr_ring.get() + NTR_LR_RING);
        else o.lr_ring.clear();
        if (f.fiber) fiber_save(f.fiber, o.image);
        else o.image = {};
    }
    s.current_fiber = current_fiber_;
}

void Arm7Core::load(const Saved& s) {
    started_ = s.started;
    cpu = s.cpu;
    cpu.runtime = static_cast<GuestCore*>(this);
    cpu.read_pages = read_pages_.data();
    cpu.write_pages = write_pages_.data();
    std::memcpy(bank_usr_, s.bank_usr, sizeof bank_usr_);
    std::memcpy(bank_fiq_, s.bank_fiq, sizeof bank_fiq_);
    std::memcpy(bank_svc_, s.bank_svc, sizeof bank_svc_);
    std::memcpy(bank_abt_, s.bank_abt, sizeof bank_abt_);
    std::memcpy(bank_irq_, s.bank_irq, sizeof bank_irq_);
    std::memcpy(bank_und_, s.bank_und, sizeof bank_und_);
    std::memcpy(fiq_usr_, s.fiq_usr, sizeof fiq_usr_);
    rt_.restore_fibers(fibers_, s.fibers);
    std::vector<GuestFiber> keep;
    keep.reserve(s.fibers.size());
    for (size_t i = 0; i < s.fibers.size(); i++) {
        const Saved::FiberState& o = s.fibers[i];
        GuestFiber f;
        f.fiber = o.fiber;
        f.start_pc = o.start_pc;
        f.alive = o.alive;
        f.saved = o.saved;
        f.lr_depth = o.lr_depth;
        if (!o.lr_ring.empty()) {
            f.lr_ring.reset(new u32[NTR_LR_RING]);
            std::memcpy(f.lr_ring.get(), o.lr_ring.data(), NTR_LR_RING * sizeof(u32));
        }
        if (o.fiber) fiber_load(o.fiber, o.image);
        keep.push_back(std::move(f));
    }
    fibers_.swap(keep);
    current_fiber_ = s.current_fiber;
    cpu.lr_ring = fibers_[current_fiber_].lr_ring ? fibers_[current_fiber_].lr_ring.get() : cpu.lr_ring;
    // map_pages() compares what it depends on and returns early when nothing moved; most loads
    // restore the same mapping, and a forced rebuild here cost ~0.9 ms per load.
    map_pages();
}

}  // namespace ntr

// ---- hooks on the ARM7 SDK's OS functions (kq9e/config/hooks.txt) ----

using ntr::Arm7Core;

namespace {
Arm7Core& a7(NtrCpu* c) { return static_cast<Arm7Core&>(ntr::core(c)); }
constexpr uint32_t kCtxCpsr = 0x00, kCtxR0 = 0x04, kCtxPcPlus4 = 0x40, kCtxSpSvc = 0x44;
}  // namespace

extern "C" {

// OS_SaveContext (ARM7): as the ARM9's (runtime/src/nitro.cpp), without the divider unit.
void ntr_arm7_save_context(NtrCpu* c) {
    Arm7Core& r = a7(c);
    const uint32_t ctx = c->r[0];
    ntr_wr32(c, ctx + kCtxCpsr, r.cpsr() & ~0x20u);
    const bool svc = (c->cpsr_ctrl & 0x1F) == 0x13;
    uint32_t sp_svc = svc ? c->r[13] : 0;
    if (!svc) {
        const uint32_t saved = r.cpsr();
        r.set_cpsr(0xD3, 0xFF);
        sp_svc = c->r[13];
        r.set_cpsr(saved, 0xFF);
    }
    ntr_wr32(c, ctx + kCtxSpSvc, sp_svc);
    ntr_wr32(c, ctx + kCtxR0, 1);
    for (uint32_t i = 1; i < 15; i++) ntr_wr32(c, ctx + kCtxR0 + i * 4, c->r[i]);
    ntr_wr32(c, ctx + kCtxPcPlus4, r.current_token() + 4);
    c->r[0] = 0;
    r.mark_saved();
}

// OS_LoadContext (ARM7).
void ntr_arm7_load_context(NtrCpu* c) {
    Arm7Core& r = a7(c);
    const uint32_t ctx = c->r[0];
    const uint32_t cpsr = ntr_rd32(c, ctx + kCtxCpsr);
    r.set_cpsr((r.cpsr() & ~0x1Fu) | 0xD3, 0xFF);
    *r.spsr_slot() = cpsr;
    c->r[13] = ntr_rd32(c, ctx + kCtxSpSvc);
    c->r[14] = ntr_rd32(c, ctx + kCtxPcPlus4);
    const uint32_t pc = c->r[14] - 4;
    for (uint32_t i = 0; i < 15; i++) r.set_user_reg(i, ntr_rd32(c, ctx + kCtxR0 + i * 4));
    r.set_cpsr(cpsr, 0xFFFFFFFF);
    r.resume_at(pc | ((cpsr >> 5) & 1));
}

// OS_InitContext (ARM7): as the ARM9's.
void ntr_arm7_init_context(NtrCpu* c) {
    Arm7Core& r = a7(c);
    const uint32_t ctx = c->r[0], pc = c->r[1], stack = c->r[2];
    r.discard_token(ntr_rd32(c, ctx + kCtxPcPlus4) - 4);
    ntr_wr32(c, ctx + kCtxPcPlus4, pc + 4);
    ntr_wr32(c, ctx + kCtxSpSvc, stack);
    uint32_t sp = stack - 0x40;
    if (sp & 4) sp -= 4;
    ntr_wr32(c, ctx + 0x38, sp);
    ntr_wr32(c, ctx + kCtxCpsr, (pc & 1) ? 0x3F : 0x1F);
    for (uint32_t i = 0; i < 13; i++) ntr_wr32(c, ctx + kCtxR0 + i * 4, 0);
    ntr_wr32(c, ctx + 0x3C, 0);
    c->r[1] = (pc & 1) ? 0x3F : 0x1F;
    c->r[2] = sp;
}

}  // extern "C"

namespace ntr::arm7 {
void irq_dispatch(NtrCpu* c, uint32_t table, uint32_t table2, uint32_t save_area, uint32_t thread_switch) {
    a7(c).irq_dispatch(table, table2, save_area, thread_switch);
}
}  // namespace ntr::arm7

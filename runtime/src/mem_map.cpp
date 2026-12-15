#include "mem_map.hpp"

#include "diag.hpp"

#include <algorithm>
#include <cstring>

namespace ntr {

namespace {

// Part geometry, matching melonDS: NWRAM A is four 64 KiB parts, B and C eight 32 KiB parts.
struct BankGeom {
    Bank bank;
    uint32_t parts;
    uint32_t part_size;
    uint32_t addr_shift;  // the address bits that select a part inside a window
    uint32_t mbk_base;    // first MBK word holding this bank's part settings
};

constexpr BankGeom kGeom[3] = {
    {kBankNwramA, 4, 0x10000, 16, 0},
    {kBankNwramB, 8, 0x08000, 15, 1},
    {kBankNwramC, 8, 0x08000, 15, 3},
};

}  // namespace

const char* bank_name(Bank b) {
    switch (b) {
    case kBankNone: return "none";
    case kBankMainRam: return "main_ram";
    case kBankSharedWram: return "shared_wram";
    case kBankArm7Wram: return "arm7_wram";
    case kBankNwramA: return "nwram_a";
    case kBankNwramB: return "nwram_b";
    case kBankNwramC: return "nwram_c";
    case kBankItcm: return "itcm";
    case kBankDtcm: return "dtcm";
    default: return "?";
    }
}

bool MapInputs::operator==(const MapInputs& o) const {
    return dsi == o.dsi && wramcnt == o.wramcnt && std::memcmp(mbk, o.mbk, sizeof(mbk)) == 0 &&
           scfg_ext[0] == o.scfg_ext[0] && scfg_ext[1] == o.scfg_ext[1] &&
           cp15_control == o.cp15_control && dtcm_setting == o.dtcm_setting &&
           itcm_setting == o.itcm_setting && main_ram_mask == o.main_ram_mask &&
           itcm_physical == o.itcm_physical && dtcm_physical == o.dtcm_physical &&
           arm7_wram_size == o.arm7_wram_size && shared_wram_size == o.shared_wram_size &&
           nwram_size == o.nwram_size;
}

MemMap::MemMap() {
    for (auto& v : pages_) v.assign(kNumPages, PageTarget::none());
}

void MemMap::rebuild(const MapInputs& in) {
    // These are facts about the host's storage, not guesses: a zero would silently turn a mirroring
    // mask into 0xFFFFFFFF and produce offsets outside the bank, so refuse rather than derive.
    if (!in.main_ram_mask || !in.itcm_physical || !in.dtcm_physical || !in.arm7_wram_size ||
        !in.shared_wram_size)
        fatal("MemMap::rebuild: incomplete MapInputs (main_ram_mask=%08x itcm=%u dtcm=%u arm7_wram=%u "
              "shared_wram=%u) -- the caller did not fill the physical store sizes",
              in.main_ram_mask, in.itcm_physical, in.dtcm_physical, in.arm7_wram_size,
              in.shared_wram_size);
    in_ = in;
    rebuilds_++;
    derive_swram();
    derive_nwram();
    derive_tcm();
    build_cpu(0);
    build_cpu(1);
}

// WRAMCNT bits 0-1 split the 32 KiB shared WRAM between the CPUs. Four configurations, one of
// which leaves a CPU with nothing (and the two CPUs disagree about what that means: the ARM9 reads
// zero, the ARM7 sees its own WRAM instead -- handled in build_cpu).
void MemMap::derive_swram() {
    SwramView& a9 = swram_[0];
    SwramView& a7 = swram_[1];
    a9 = SwramView {};
    a7 = SwramView {};
    switch (in_.wramcnt & 0x3) {
    case 0:
        a9 = {true, 0x0000, 0x7FFF};
        break;
    case 1:
        a9 = {true, 0x4000, 0x3FFF};
        a7 = {true, 0x0000, 0x3FFF};
        break;
    case 2:
        a9 = {true, 0x0000, 0x3FFF};
        a7 = {true, 0x4000, 0x3FFF};
        break;
    case 3:
        a7 = {true, 0x0000, 0x7FFF};
        break;
    }
}

// The DSi's NWRAM: three banks of eight (A: four) parts, each part independently assigned to a CPU
// slot and a position, plus a per-CPU address window per bank. Derived from the MBK registers in
// the same fixed part order melonDS walks, so the result does not depend on the write order.
void MemMap::derive_nwram() {
    for (auto& cpu_map : nwram_map_)
        for (auto& bank_map : cpu_map) bank_map.fill(PageTarget::none());
    for (auto& cpu_win : nwram_)
        for (auto& w : cpu_win) w = NwramWindow {};
    if (!in_.dsi) return;

    // Part assignment comes from MBK[0] for both CPU slots: MapNWRAM_* mirrors the written value
    // into MBK[1] and rebuilds every slot from MBK[0].
    for (uint32_t b = 0; b < 3; b++) {
        const BankGeom& g = kGeom[b];
        for (int part = int(g.parts) - 1; part >= 0; part--) {
            uint8_t mval = uint8_t((in_.mbk[0][g.mbk_base + (uint32_t(part) >> 2)] >> ((uint32_t(part) & 3) * 8)) & 0xFF);
            if (b == 0) {
                mval &= 0xFD;  // bank A cannot be assigned to the DSP
            } else if (mval & 0x02) {
                mval &= 0xFE;  // the DSP slot (2) takes priority over the CPU bit
            }
            if (!(mval & 0x80)) continue;  // part not mapped anywhere
            const uint32_t slot = mval & 0x03;
            const uint32_t pos = (mval >> 2) & (g.parts - 1);
            if (slot >= kNumCpus) continue;  // slot 2 is the DSP's view, not a CPU map
            nwram_map_[slot][b][pos] = PageTarget::make(g.bank, uint32_t(part) * g.part_size);
        }
    }

    // The windows. Bank A is addressed in 64 KiB steps, B and C in 32 KiB steps, and the size field
    // selects how many parts the window repeats over.
    for (uint32_t cpu = 0; cpu < kNumCpus; cpu++) {
        for (uint32_t n = 0; n < 3; n++) {
            const uint32_t val = in_.mbk[cpu][5 + n];
            NwramWindow& w = nwram_[cpu][n];
            if (n == 0) {
                w.start = 0x03000000 + (((val >> 4) & 0xFF) << 16);
                w.end = 0x03000000 + (((val >> 20) & 0x1FF) << 16);
                switch ((val >> 12) & 0x3) {
                case 0:
                case 1: w.mask = 0x0; break;
                case 2: w.mask = 0x1; break;
                case 3: w.mask = 0x3; break;
                }
            } else {
                w.start = 0x03000000 + (((val >> 3) & 0x1FF) << 15);
                w.end = 0x03000000 + (((val >> 19) & 0x3FF) << 15);
                switch ((val >> 12) & 0x3) {
                case 0: w.mask = 0x0; break;
                case 1: w.mask = 0x1; break;
                case 2: w.mask = 0x3; break;
                case 3: w.mask = 0x7; break;
                }
            }
        }
    }
}

// CP15: ITCM always sits at 0 and covers [0, size); DTCM is placed by DTCMSetting and matched by
// mask. Both mirror within their physical size, which is smaller than the window can be.
void MemMap::derive_tcm() {
    if (in_.cp15_control & (1u << 16)) {
        uint32_t size = 0x200u << ((in_.dtcm_setting >> 1) & 0x1F);
        if (size < 0x1000) size = 0x1000;
        dtcm_mask_ = 0xFFFFF000u & ~(size - 1);
        dtcm_base_ = in_.dtcm_setting & dtcm_mask_;
        dtcm_size_ = (~dtcm_mask_) + 1;
    } else {
        dtcm_base_ = 0xFFFFFFFF;
        dtcm_mask_ = 0;
        dtcm_size_ = 0;
    }
    itcm_size_ = (in_.cp15_control & (1u << 18)) ? (0x200u << ((in_.itcm_setting >> 1) & 0x1F)) : 0;
}

PageTarget MemMap::nwram_part(uint32_t cpu, uint32_t bank, uint32_t part) const {
    if (cpu >= kNumCpus || bank >= 3 || part >= kMaxWriteFanout) return PageTarget::none();
    return nwram_map_[cpu][bank][part];
}

// What a READ at this address resolves to inside the NWRAM windows: the highest-priority part, or
// an explicitly absent target when the window claims the address but no part is mapped there --
// melonDS returns zero in that case rather than falling through to shared WRAM.
PageTarget MemMap::nwram_read_target(uint32_t cpu, uint32_t addr) const {
    for (uint32_t n = 0; n < 3; n++) {
        const NwramWindow& w = nwram_[cpu][n];
        if (addr < w.start || addr >= w.end) continue;
        const BankGeom& g = kGeom[n];
        const PageTarget part = nwram_map_[cpu][n][(addr >> g.addr_shift) & w.mask];
        if (part.absent()) return PageTarget::none();
        return PageTarget::make(g.bank, part.offset() + (addr & (g.part_size - 1) & ~(kPageSize - 1)));
    }
    return PageTarget::none();
}

uint32_t MemMap::write_fanout(uint32_t cpu, uint32_t addr, PageTarget out[kMaxWriteFanout]) const {
    cpu &= 1u;
    const bool nwram_on = in_.dsi && (in_.scfg_ext[cpu] & (1u << 25));
    if (nwram_on) {
        for (uint32_t n = 0; n < 3; n++) {
            const NwramWindow& w = nwram_[cpu][n];
            if (addr < w.start || addr >= w.end) continue;
            // A write reaches every part mapped at this slot and position, not just the one a read
            // sees: http://melonds.kuribo64.net/board/thread.php?pid=3974#3974
            const BankGeom& g = kGeom[n];
            const uint32_t want = ((addr >> (g.addr_shift - 2)) & (w.mask << 2)) | 0x80u | cpu;
            uint32_t count = 0;
            for (uint32_t part = 0; part < g.parts; part++) {
                const uint32_t info = (in_.mbk[cpu][g.mbk_base + (part >> 2)] >> ((part & 3) * 8)) & 0xFF;
                if (info != want) continue;
                out[count++] = PageTarget::make(
                    g.bank, part * g.part_size + (addr & (g.part_size - 1) & ~(kPageSize - 1)));
            }
            return count;  // zero is correct: the window claims the address but nothing is mapped
        }
    }
    const PageTarget t = read_page(cpu, addr >> kPageShift);
    if (t.absent()) return 0;
    out[0] = t;
    return 1;
}

void MemMap::build_cpu(uint32_t cpu) {
    std::vector<PageTarget>& pages = pages_[cpu];
    std::fill(pages.begin(), pages.end(), PageTarget::none());

    // Main RAM, mirrored by its mask across 0x02000000-0x02FFFFFF (four times on a 4 MiB DS, exactly
    // once on a 16 MiB DSi) and again at 0x0C000000 on the DSi.
    for (uint32_t page = 0x02000; page < 0x03000; page++)
        pages[page] = PageTarget::make(kBankMainRam, (page << kPageShift) & in_.main_ram_mask);
    if (in_.dsi) {
        for (uint32_t page = 0x0C000; page < 0x0D000; page++)
            pages[page] = PageTarget::make(kBankMainRam, (page << kPageShift) & in_.main_ram_mask);
    }

    // 0x03000000-0x03FFFFFF: the NWRAM windows first (DSi, and only while SCFG_EXT enables them),
    // then the shared WRAM, then -- on the ARM7 only -- its own WRAM.
    const bool nwram_on = in_.dsi && (in_.scfg_ext[cpu] & (1u << 25));
    const SwramView& sw = swram_[cpu];
    for (uint32_t page = 0x03000; page < 0x04000; page++) {
        const uint32_t addr = page << kPageShift;
        bool claimed = false;
        if (nwram_on) {
            for (uint32_t n = 0; n < 3 && !claimed; n++) {
                const NwramWindow& w = nwram_[cpu][n];
                if (addr >= w.start && addr < w.end) {
                    claimed = true;
                    pages[page] = nwram_read_target(cpu, addr);
                }
            }
        }
        if (claimed) continue;
        if (sw.mapped) {
            pages[page] = PageTarget::make(kBankSharedWram, sw.offset + (addr & sw.mask & ~(kPageSize - 1)));
        } else if (cpu == 1) {
            // With no shared WRAM assigned the ARM7 sees its own 64 KiB WRAM across the whole
            // region; the ARM9 sees nothing at all and reads zero.
            pages[page] = PageTarget::make(kBankArm7Wram, addr & (in_.arm7_wram_size - 1) & ~(kPageSize - 1));
        }
        // The ARM7's own WRAM is always at 0x03800000 regardless of the shared-WRAM split.
        if (cpu == 1 && addr >= 0x03800000)
            pages[page] = PageTarget::make(kBankArm7Wram, addr & (in_.arm7_wram_size - 1) & ~(kPageSize - 1));
    }

    if (cpu != 0) return;

    // The ARM9's TCMs sit in front of the bus (ARMv5::DataRead*: ITCM is tested first, then DTCM),
    // so they are written last and ITCM last of all.
    if (dtcm_size_) {
        for (uint64_t off = 0; off < dtcm_size_; off += kPageSize) {
            const uint64_t addr = uint64_t(dtcm_base_) + off;
            if (addr >= 0x100000000ull) break;
            pages[uint32_t(addr >> kPageShift)] =
                PageTarget::make(kBankDtcm, uint32_t(off & (in_.dtcm_physical - 1)));
        }
    }
    for (uint64_t addr = 0; addr < itcm_size_ && addr < 0x100000000ull; addr += kPageSize)
        pages[uint32_t(addr >> kPageShift)] =
            PageTarget::make(kBankItcm, uint32_t(addr & (in_.itcm_physical - 1)));
}

}  // namespace ntr

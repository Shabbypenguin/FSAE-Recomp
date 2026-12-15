// Native memory views over borrowed storage (bus Stage B).
//
// ntr::MemMap derives what each CPU sees at each 4 KiB page from the raw mapping registers --
// WRAMCNT, the DSi MBK bank and window registers, SCFG_EXT, and the ARM9's CP15 TCM settings. It
// owns no memory: a page names a BANK and a byte OFFSET inside it, never a host pointer, so two
// independent derivations can be compared and a wrong page can be printed. The backing storage
// stays melonDS's.
//
// Why a table at all: the bus census measured every mapping surface as static for the life of a
// session (shared WRAM written once at boot, 40 MBK writes all at boot, CP15 TCM set at frame 0 and
// never moved), so the map can be built once and rebuilt only when a register actually changes.
//
// This header is pure: no melonDS, no allocation beyond the tables, ROM-free testable.

#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace ntr {

// The banks a page can name. Values are stable: they are printed in mismatch reports and packed
// into PageTarget.
enum Bank : uint8_t {
    kBankNone = 0,  // nothing is mapped here (an absent bank, or not RAM in this view)
    kBankMainRam,
    kBankSharedWram,
    kBankArm7Wram,
    kBankNwramA,
    kBankNwramB,
    kBankNwramC,
    kBankItcm,
    kBankDtcm,
    kBankCount
};

const char* bank_name(Bank b);

// A page target: bank plus the byte offset of the page inside that bank's physical store. Packed
// into 32 bits because the tables hold one per 4 KiB page per CPU; the largest bank is DSi main RAM
// at 16 MiB, so 24 bits of offset is exact rather than generous.
struct PageTarget {
    uint32_t raw = 0;

    static PageTarget make(Bank b, uint32_t offset) {
        PageTarget t;
        t.raw = (uint32_t(b) << 24) | (offset & 0x00FFFFFFu);
        return t;
    }
    static PageTarget none() { return PageTarget {}; }

    Bank bank() const { return Bank((raw >> 24) & 0xFF); }
    uint32_t offset() const { return raw & 0x00FFFFFFu; }
    bool absent() const { return bank() == kBankNone; }
    bool operator==(const PageTarget& o) const { return raw == o.raw; }
    bool operator!=(const PageTarget& o) const { return raw != o.raw; }
};

// The shared physical-store view: how big each bank is on this console. Sizes come from the host
// (melonDS's allocations) rather than being invented here, because they are what the offsets are
// bounded by. A size of 0 means the console has no such bank.
struct PhysicalStore {
    std::array<uint32_t, kBankCount> size {};

    uint32_t bank_size(Bank b) const { return size[b]; }
    // Every offset a page names must land inside its bank; the comparator checks this, which is
    // what makes "bank + offset" safe to hand to a decoder later.
    bool contains(PageTarget t) const {
        return t.absent() || (uint64_t(t.offset()) + 4096u) <= size[t.bank()];
    }
};

// Everything the mapping depends on, as the hardware registers hold it. Nothing derived.
struct MapInputs {
    bool dsi = false;            // ConsoleType == 1: NWRAM and the 0x0C main-RAM window exist
    uint8_t wramcnt = 0;         // WRAMCNT, bits 0-1 select the shared-WRAM split
    uint32_t mbk[2][9] {};       // [cpu][0..4] bank settings (ARM9-owned), [cpu][5..7] windows, [8] protect
    uint32_t scfg_ext[2] {};     // bit 25 enables the NWRAM windows for that CPU
    uint32_t cp15_control = 0;   // bit 16 enables DTCM, bit 18 ITCM
    uint32_t dtcm_setting = 0;
    uint32_t itcm_setting = 0;
    uint32_t main_ram_mask = 0;  // 0xFFFFFF on DSi, 0x3FFFFF on DS
    uint32_t itcm_physical = 0;  // physical TCM sizes: the virtual window mirrors within these
    uint32_t dtcm_physical = 0;
    uint32_t arm7_wram_size = 0;
    uint32_t shared_wram_size = 0;
    uint32_t nwram_size = 0;     // per bank (A, B and C are equal)

    bool operator==(const MapInputs& o) const;
    bool operator!=(const MapInputs& o) const { return !(*this == o); }
};

class MemMap {
public:
    static constexpr uint32_t kPageShift = 12;
    static constexpr uint32_t kPageSize = 1u << kPageShift;
    static constexpr uint32_t kNumPages = 1u << (32 - kPageShift);
    static constexpr uint32_t kNumCpus = 2;
    static constexpr uint32_t kMaxWriteFanout = 8;  // NWRAM B and C have 8 parts

    // Derived shared-WRAM assignment for one CPU, kept so the comparator can check it against
    // melonDS's SWRAM_ARM9/SWRAM_ARM7 before the page expansion hides a mistake.
    struct SwramView {
        bool mapped = false;
        uint32_t offset = 0;  // byte offset into the shared WRAM bank
        uint32_t mask = 0;    // melonDS's SWRAM_*.Mask
    };

    // Derived NWRAM window for one CPU and one bank (0 = A, 1 = B, 2 = C).
    struct NwramWindow {
        uint32_t start = 0;
        uint32_t end = 0;
        uint32_t mask = 0;
    };

    MemMap();

    // Build both CPU maps from the registers. Cheap enough to call on every real change and no
    // more often: the census says that is a few dozen times per session, all during boot.
    void rebuild(const MapInputs& in);

    const MapInputs& inputs() const { return in_; }
    uint64_t rebuilds() const { return rebuilds_; }

    PageTarget read_page(uint32_t cpu, uint32_t page) const { return pages_[cpu & 1u][page]; }
    PageTarget read_addr(uint32_t cpu, uint32_t addr) const { return read_page(cpu, addr >> kPageShift); }

    // A write to an NWRAM window reaches EVERY part mapped at that slot, not just the highest
    // priority one that a read sees. Derived on demand from the stored inputs rather than stored
    // per page: the fan-out exists only inside the three NWRAM windows.
    uint32_t write_fanout(uint32_t cpu, uint32_t addr, PageTarget out[kMaxWriteFanout]) const;

    const SwramView& swram(uint32_t cpu) const { return swram_[cpu & 1u]; }
    const NwramWindow& nwram_window(uint32_t cpu, uint32_t bank) const { return nwram_[cpu & 1u][bank]; }
    // The part a read resolves to, i.e. melonDS's NWRAMMap_X[cpu][part]. Absent when unmapped.
    PageTarget nwram_part(uint32_t cpu, uint32_t bank, uint32_t part) const;

    uint32_t dtcm_base() const { return dtcm_base_; }
    uint32_t dtcm_mask() const { return dtcm_mask_; }
    uint32_t dtcm_size() const { return dtcm_size_; }
    uint32_t itcm_size() const { return itcm_size_; }

private:
    void derive_swram();
    void derive_nwram();
    void derive_tcm();
    void build_cpu(uint32_t cpu);
    PageTarget nwram_read_target(uint32_t cpu, uint32_t addr) const;

    MapInputs in_ {};
    uint64_t rebuilds_ = 0;

    std::array<SwramView, kNumCpus> swram_ {};
    std::array<std::array<NwramWindow, 3>, kNumCpus> nwram_ {};
    // The winning part per (cpu, bank, part index), mirroring melonDS's NWRAMMap_* arrays.
    std::array<std::array<std::array<PageTarget, kMaxWriteFanout>, 3>, kNumCpus> nwram_map_ {};
    uint32_t dtcm_base_ = 0xFFFFFFFF, dtcm_mask_ = 0, dtcm_size_ = 0, itcm_size_ = 0;

    std::array<std::vector<PageTarget>, kNumCpus> pages_ {};
};

}  // namespace ntr

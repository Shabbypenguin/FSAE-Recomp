// NTR_MEMMAP=compare: prove ntr::MemMap's derived page maps against melonDS's live mapping.
//
// Two things are checked at every rebuild, and a rebuild happens whenever a mapping register
// actually changes:
//
//   1. The derived intermediates -- the shared-WRAM assignment, the NWRAM part table and windows,
//      and the TCM base/size -- against melonDS's own SWRAM_ARM9/7, NWRAMMap_*, NWRAMStart/End/Mask
//      and ARM9.DTCMBase/DTCMMask/ITCMSize. Our side derives these from the raw registers
//      (WRAMCNT, MBK, SCFG_EXT, CP15Control/DTCMSetting/ITCMSetting); melonDS derived its own from
//      the same registers in its own code. Comparing them catches a wrong derivation.
//   2. Every one of the 2 x 1,048,576 pages, as a bank id and a byte offset. The live side reduces
//      melonDS's host pointers to the same (bank, offset) pair through the physical store table,
//      so the comparison never depends on an address space layout.
//
// What this does NOT prove: the address-decode rules themselves (which region wins at which
// address) are written the same way on both sides, because they have to be -- melonDS's read
// functions are the specification. What is independently derived is the content of the mapping
// tables and their expansion to pages.

#pragma once

#include <array>
#include <cstdint>

#include "mem_map.hpp"

namespace melonDS {
class NDS;
}

namespace ntr {

class MemMapShadow {
public:
    explicit MemMapShadow(class RecompNDS* nds, const uint64_t* frames);

    static void on_changed(void* ctx, uint32_t surface, uint32_t cpu);

    // Called once per frame: catches a mapping change that no tap reported, which would mean the
    // tap set is incomplete. Cheap -- it compares a register snapshot, nothing else.
    void poll();
    // A savestate load replaces every mapping surface at once.
    void after_load();
    int finish_compare();

    const MemMap& map() const { return map_; }
    uint64_t mismatches() const { return mismatches_; }
    uint64_t comparisons() const { return comparisons_; }

private:
    MapInputs collect() const;
    void refresh_store();
    void rebuild_and_compare(uint32_t surface, uint32_t cpu);
    void compare_intermediates();
    void compare_pages();
    PageTarget live_page(uint32_t cpu, uint32_t page) const;
    PageTarget resolve(const void* ptr, uint32_t add_offset = 0) const;
    void fail(const char* what, uint32_t cpu, uint32_t page, PageTarget ours, PageTarget live);
    void fail_entry(const char* what, uint32_t cpu, uint32_t index, PageTarget ours, PageTarget live);
    void fail_value(const char* what, uint32_t cpu, uint32_t index, uint64_t ours, uint64_t live);

    class RecompNDS* nds_ = nullptr;
    const uint64_t* frames_ = nullptr;
    MemMap map_;
    PhysicalStore store_ {};
    std::array<const uint8_t*, kBankCount> base_ {};  // bank -> melonDS's allocation (compare only)
    MapInputs last_ {};
    bool have_last_ = false;

    uint64_t comparisons_ = 0;
    uint64_t page_comparisons_ = 0;
    uint64_t mismatches_ = 0;
    uint64_t reported_ = 0;
    uint64_t untapped_ = 0;
    std::array<uint64_t, 6> surface_rebuilds_ {};
    uint64_t fanout_pages_ = 0;      // pages whose write fan-out reaches more than one part
    uint64_t absent_pages_[2] {};    // pages that nothing is mapped at, per CPU
};

}  // namespace ntr

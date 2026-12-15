#include "mem_map_shadow.hpp"

#include "DSi.h"
#include "MemConstants.h"
#include "NDS.h"
#include "diag.hpp"
#include "runtime_internal.hpp"

namespace ntr {

namespace {

constexpr uint32_t kMaxReports = 8;  // enough to see the pattern, not enough to flood a 9,000-frame log

const char* surface_name(uint32_t s) {
    switch (s) {
    case melonDS::NtrMapSurface_SharedWram: return "shared_wram";
    case melonDS::NtrMapSurface_NwramBank: return "nwram_bank";
    case melonDS::NtrMapSurface_NwramRange: return "nwram_range";
    case melonDS::NtrMapSurface_Dtcm: return "dtcm";
    case melonDS::NtrMapSurface_Itcm: return "itcm";
    case melonDS::NtrMapSurface_Restore: return "restore";
    default: return "?";
    }
}

}  // namespace

MemMapShadow::MemMapShadow(RecompNDS* nds, const uint64_t* frames) : nds_(nds), frames_(frames) {}

// The physical store: melonDS's allocations, named. The base pointers exist only so the live side
// of the comparison can reduce a melonDS pointer to the same (bank, offset) our side derives; they
// never enter a page target.
void MemMapShadow::refresh_store() {
    melonDS::DSi& d = *nds_;
    base_.fill(nullptr);
    store_.size.fill(0);

    base_[kBankMainRam] = d.MainRAM;
    store_.size[kBankMainRam] = d.MainRAMMask + 1;
    base_[kBankSharedWram] = d.SharedWRAM;
    store_.size[kBankSharedWram] = d.SharedWRAMSize;
    base_[kBankArm7Wram] = d.ARM7WRAM;
    store_.size[kBankArm7Wram] = d.ARM7WRAMSize;
    base_[kBankItcm] = d.ARM9.ITCM;
    store_.size[kBankItcm] = melonDS::ITCMPhysicalSize;
    base_[kBankDtcm] = d.ARM9.DTCM;
    store_.size[kBankDtcm] = melonDS::DTCMPhysicalSize;
    if (d.ConsoleType == 1) {
        base_[kBankNwramA] = d.NWRAM_A;
        base_[kBankNwramB] = d.NWRAM_B;
        base_[kBankNwramC] = d.NWRAM_C;
        store_.size[kBankNwramA] = d.NWRAMSize;
        store_.size[kBankNwramB] = d.NWRAMSize;
        store_.size[kBankNwramC] = d.NWRAMSize;
    }
}

MapInputs MemMapShadow::collect() const {
    melonDS::DSi& d = *nds_;
    MapInputs in;
    in.dsi = (d.ConsoleType == 1);
    in.wramcnt = nds_->wramcnt();
    for (uint32_t c = 0; c < 2; c++) {
        for (uint32_t i = 0; i < 9; i++) in.mbk[c][i] = d.MBK[c][i];
        in.scfg_ext[c] = d.SCFG_EXT[c];
    }
    in.cp15_control = d.ARM9.CP15Control;
    in.dtcm_setting = d.ARM9.DTCMSetting;
    in.itcm_setting = d.ARM9.ITCMSetting;
    in.main_ram_mask = d.MainRAMMask;
    in.itcm_physical = melonDS::ITCMPhysicalSize;
    in.dtcm_physical = melonDS::DTCMPhysicalSize;
    in.arm7_wram_size = d.ARM7WRAMSize;
    in.shared_wram_size = d.SharedWRAMSize;
    in.nwram_size = in.dsi ? d.NWRAMSize : 0;
    return in;
}

PageTarget MemMapShadow::resolve(const void* ptr, uint32_t add_offset) const {
    if (!ptr) return PageTarget::none();
    const uint8_t* p = static_cast<const uint8_t*>(ptr) + add_offset;
    for (uint32_t b = 1; b < kBankCount; b++) {
        const uint8_t* base = base_[b];
        if (!base || !store_.size[b]) continue;
        if (p >= base && p < base + store_.size[b])
            return PageTarget::make(Bank(b), uint32_t(p - base));
    }
    // A pointer into none of the known stores means the physical store view is incomplete, which
    // would silently weaken every comparison below.
    fatal("MemMapShadow: melonDS mapped a page to %p, which is in none of the known physical stores",
          (const void*)p);
}

// melonDS's live view of one page, read from its own mapping structures and reduced to a bank and
// an offset. The region dispatch mirrors NDS::ARM9Read8 / NDS::ARM7Read8 / DSi::ARM9Read8 /
// DSi::ARM7Read8 and ARMv5::DataRead8 -- those functions are the specification.
PageTarget MemMapShadow::live_page(uint32_t cpu, uint32_t page) const {
    melonDS::DSi& d = *nds_;
    const uint32_t addr = page << MemMap::kPageShift;
    const bool dsi = (d.ConsoleType == 1);

    if (cpu == 0) {
        // ARMv5::DataRead*: ITCM is tested first, then DTCM, then the bus.
        if (addr < d.ARM9.ITCMSize)
            return resolve(d.ARM9.ITCM, addr & (melonDS::ITCMPhysicalSize - 1));
        if ((addr & d.ARM9.DTCMMask) == d.ARM9.DTCMBase)
            return resolve(d.ARM9.DTCM, addr & (melonDS::DTCMPhysicalSize - 1));

        if (dsi && (addr & 0xFF000000) == 0x03000000 && (d.SCFG_EXT[0] & (1 << 25))) {
            if (addr >= d.NWRAMStart[0][0] && addr < d.NWRAMEnd[0][0])
                return resolve(d.NWRAMMap_A[0][(addr >> 16) & d.NWRAMMask[0][0]], addr & 0xF000);
            if (addr >= d.NWRAMStart[0][1] && addr < d.NWRAMEnd[0][1])
                return resolve(d.NWRAMMap_B[0][(addr >> 15) & d.NWRAMMask[0][1]], addr & 0x7000);
            if (addr >= d.NWRAMStart[0][2] && addr < d.NWRAMEnd[0][2])
                return resolve(d.NWRAMMap_C[0][(addr >> 15) & d.NWRAMMask[0][2]], addr & 0x7000);
        }
        switch (addr & 0xFF000000) {
        case 0x02000000:
            return resolve(d.MainRAM, addr & d.MainRAMMask);
        case 0x03000000:
            return resolve(d.SWRAM_ARM9.Mem, addr & d.SWRAM_ARM9.Mask & ~0xFFFu);
        case 0x0C000000:
            if (dsi) return resolve(d.MainRAM, addr & d.MainRAMMask);
            return PageTarget::none();
        default:
            return PageTarget::none();
        }
    }

    if (dsi && (addr & 0xFF000000) == 0x03000000 && (d.SCFG_EXT[1] & (1 << 25))) {
        if (addr >= d.NWRAMStart[1][0] && addr < d.NWRAMEnd[1][0])
            return resolve(d.NWRAMMap_A[1][(addr >> 16) & d.NWRAMMask[1][0]], addr & 0xF000);
        if (addr >= d.NWRAMStart[1][1] && addr < d.NWRAMEnd[1][1])
            return resolve(d.NWRAMMap_B[1][(addr >> 15) & d.NWRAMMask[1][1]], addr & 0x7000);
        if (addr >= d.NWRAMStart[1][2] && addr < d.NWRAMEnd[1][2])
            return resolve(d.NWRAMMap_C[1][(addr >> 15) & d.NWRAMMask[1][2]], addr & 0x7000);
    }
    switch (addr & 0xFF800000) {
    case 0x02000000:
    case 0x02800000:
        return resolve(d.MainRAM, addr & d.MainRAMMask);
    case 0x03000000:
        // The one place the two CPUs disagree about an absent bank: with no shared WRAM assigned
        // the ARM7 sees its own WRAM here, while the ARM9 sees nothing.
        if (d.SWRAM_ARM7.Mem) return resolve(d.SWRAM_ARM7.Mem, addr & d.SWRAM_ARM7.Mask & ~0xFFFu);
        return resolve(d.ARM7WRAM, addr & (d.ARM7WRAMSize - 1) & ~0xFFFu);
    case 0x03800000:
        return resolve(d.ARM7WRAM, addr & (d.ARM7WRAMSize - 1) & ~0xFFFu);
    case 0x0C000000:
    case 0x0C800000:
        if (dsi) return resolve(d.MainRAM, addr & d.MainRAMMask);
        return PageTarget::none();
    default:
        return PageTarget::none();
    }
}

void MemMapShadow::fail(const char* what, uint32_t cpu, uint32_t page, PageTarget ours, PageTarget live) {
    mismatches_++;
    if (reported_++ >= kMaxReports) return;
    ntr::log("MEMMAP MISMATCH (%s): frame %llu cpu%u page %05x (addr %08x): ours=%s+%06x "
             "live=%s+%06x\n",
             what, (unsigned long long)(frames_ ? *frames_ : 0), cpu, page,
             page << MemMap::kPageShift, bank_name(ours.bank()), ours.offset(),
             bank_name(live.bank()), live.offset());
}

// The same, for a mapping-table entry rather than a page: the index is a part or bank number, so
// printing it as an address would be a lie.
void MemMapShadow::fail_entry(const char* what, uint32_t cpu, uint32_t index, PageTarget ours,
                              PageTarget live) {
    mismatches_++;
    if (reported_++ >= kMaxReports) return;
    ntr::log("MEMMAP MISMATCH (%s): frame %llu cpu%u index %u: ours=%s+%06x live=%s+%06x\n", what,
             (unsigned long long)(frames_ ? *frames_ : 0), cpu, index, bank_name(ours.bank()),
             ours.offset(), bank_name(live.bank()), live.offset());
}

void MemMapShadow::fail_value(const char* what, uint32_t cpu, uint32_t index, uint64_t ours, uint64_t live) {
    mismatches_++;
    if (reported_++ >= kMaxReports) return;
    ntr::log("MEMMAP MISMATCH (%s): frame %llu cpu%u index %u: ours=%08llx live=%08llx\n", what,
             (unsigned long long)(frames_ ? *frames_ : 0), cpu, index, (unsigned long long)ours,
             (unsigned long long)live);
}

// The derived mapping tables against melonDS's own, before the page expansion can hide a mistake.
void MemMapShadow::compare_intermediates() {
    melonDS::DSi& d = *nds_;
    const bool dsi = (d.ConsoleType == 1);

    for (uint32_t cpu = 0; cpu < 2; cpu++) {
        const melonDS::MemRegion& live = cpu ? d.SWRAM_ARM7 : d.SWRAM_ARM9;
        const MemMap::SwramView& ours = map_.swram(cpu);
        const PageTarget live_t = resolve(live.Mem);
        const PageTarget our_t =
            ours.mapped ? PageTarget::make(kBankSharedWram, ours.offset) : PageTarget::none();
        comparisons_ += 2;
        if (our_t != live_t) fail_entry("swram_base", cpu, 0, our_t, live_t);
        if (ours.mask != (live.Mem ? live.Mask : 0u))
            fail_value("swram_mask", cpu, 0, ours.mask, live.Mem ? live.Mask : 0u);
    }

    comparisons_ += 3;
    if (map_.dtcm_base() != d.ARM9.DTCMBase)
        fail_value("dtcm_base", 0, 0, map_.dtcm_base(), d.ARM9.DTCMBase);
    if (map_.dtcm_mask() != d.ARM9.DTCMMask)
        fail_value("dtcm_mask", 0, 0, map_.dtcm_mask(), d.ARM9.DTCMMask);
    if (map_.itcm_size() != d.ARM9.ITCMSize)
        fail_value("itcm_size", 0, 0, map_.itcm_size(), d.ARM9.ITCMSize);

    if (!dsi) return;
    for (uint32_t cpu = 0; cpu < 2; cpu++) {
        for (uint32_t n = 0; n < 3; n++) {
            const MemMap::NwramWindow& w = map_.nwram_window(cpu, n);
            // An empty window covers nothing wherever its degenerate start sits, and melonDS leaves
            // the pair at 0/0 until MapNWRAMRange runs at least once, while the same register value
            // read as a window puts both ends at 0x03000000. Compare what is covered, not the
            // encoding of emptiness.
            const bool ours_empty = w.start >= w.end;
            const bool live_empty = d.NWRAMStart[cpu][n] >= d.NWRAMEnd[cpu][n];
            comparisons_ += 3;
            if (ours_empty || live_empty) {
                if (ours_empty != live_empty)
                    fail_value("nwram_window_empty", cpu, n, ours_empty ? 0 : 1, live_empty ? 0 : 1);
                continue;
            }
            if (w.start != d.NWRAMStart[cpu][n])
                fail_value("nwram_start", cpu, n, w.start, d.NWRAMStart[cpu][n]);
            if (w.end != d.NWRAMEnd[cpu][n]) fail_value("nwram_end", cpu, n, w.end, d.NWRAMEnd[cpu][n]);
            if (w.mask != d.NWRAMMask[cpu][n])
                fail_value("nwram_mask", cpu, n, w.mask, d.NWRAMMask[cpu][n]);
        }
        for (uint32_t part = 0; part < 4; part++) {
            comparisons_++;
            const PageTarget live_t = resolve(d.NWRAMMap_A[cpu][part]);
            if (map_.nwram_part(cpu, 0, part) != live_t)
                fail_entry("nwram_part_a", cpu, part, map_.nwram_part(cpu, 0, part), live_t);
        }
        for (uint32_t part = 0; part < 8; part++) {
            comparisons_ += 2;
            const PageTarget live_b = resolve(d.NWRAMMap_B[cpu][part]);
            if (map_.nwram_part(cpu, 1, part) != live_b)
                fail_entry("nwram_part_b", cpu, part, map_.nwram_part(cpu, 1, part), live_b);
            const PageTarget live_c = resolve(d.NWRAMMap_C[cpu][part]);
            if (map_.nwram_part(cpu, 2, part) != live_c)
                fail_entry("nwram_part_c", cpu, part, map_.nwram_part(cpu, 2, part), live_c);
        }
    }
}

void MemMapShadow::compare_pages() {
    PageTarget fanout[MemMap::kMaxWriteFanout];
    for (uint32_t cpu = 0; cpu < 2; cpu++) {
        absent_pages_[cpu] = 0;
        for (uint32_t page = 0; page < MemMap::kNumPages; page++) {
            const PageTarget ours = map_.read_page(cpu, page);
            const PageTarget live = live_page(cpu, page);
            comparisons_++;
            page_comparisons_++;
            if (ours != live) {
                fail("page", cpu, page, ours, live);
                continue;
            }
            if (ours.absent()) {
                absent_pages_[cpu]++;
                continue;
            }
            // An offset outside its bank would be a live bug the moment a decoder used it.
            if (!store_.contains(ours)) {
                mismatches_++;
                if (reported_++ < kMaxReports)
                    ntr::log("MEMMAP OUT OF BOUNDS: cpu%u page %05x -> %s+%06x (bank size %u)\n", cpu,
                             page, bank_name(ours.bank()), ours.offset(), store_.bank_size(ours.bank()));
                continue;
            }
            const uint32_t n = map_.write_fanout(cpu, page << MemMap::kPageShift, fanout);
            if (n > 1) fanout_pages_++;
        }
    }
}

void MemMapShadow::rebuild_and_compare(uint32_t surface, uint32_t cpu) {
    refresh_store();
    const MapInputs in = collect();
    map_.rebuild(in);
    last_ = in;
    have_last_ = true;
    if (surface < surface_rebuilds_.size()) surface_rebuilds_[surface]++;
    // One line per rebuild is affordable because rebuilds are rare by measurement, and it is the
    // record of WHEN the map moved -- the thing the census claimed is boot-only.
    ntr::log("memmap rebuild %llu: %s (cpu%u) at frame %llu: wramcnt=%02x scfg_ext=%08x/%08x "
             "itcm=%08x dtcm=%08x/%08x\n",
             (unsigned long long)map_.rebuilds(), surface_name(surface), cpu,
             (unsigned long long)(frames_ ? *frames_ : 0), in.wramcnt, in.scfg_ext[0], in.scfg_ext[1],
             map_.itcm_size(), map_.dtcm_base(), map_.dtcm_mask());
    compare_intermediates();
    compare_pages();
}

void MemMapShadow::on_changed(void* ctx, uint32_t surface, uint32_t cpu) {
    static_cast<MemMapShadow*>(ctx)->rebuild_and_compare(surface, cpu);
}

void MemMapShadow::poll() {
    const MapInputs in = collect();
    if (have_last_ && in == last_) return;
    // Either the very first build, or a mapping register moved without any tapped function running
    // -- which means the tap set does not cover every writer and the map could have gone stale.
    if (have_last_) untapped_++;
    rebuild_and_compare(melonDS::NtrMapSurface_Restore, 0);
}

void MemMapShadow::after_load() {
    rebuild_and_compare(melonDS::NtrMapSurface_Restore, 0);
}

int MemMapShadow::finish_compare() {
    ntr::log("memmap compare: %llu comparisons (%llu page, %llu rebuilds: swram=%llu nwram_bank=%llu "
             "nwram_range=%llu dtcm=%llu itcm=%llu restore=%llu, %llu untapped), %llu mismatches\n",
             (unsigned long long)comparisons_, (unsigned long long)page_comparisons_,
             (unsigned long long)map_.rebuilds(), (unsigned long long)surface_rebuilds_[0],
             (unsigned long long)surface_rebuilds_[1], (unsigned long long)surface_rebuilds_[2],
             (unsigned long long)surface_rebuilds_[3], (unsigned long long)surface_rebuilds_[4],
             (unsigned long long)surface_rebuilds_[5], (unsigned long long)untapped_,
             (unsigned long long)mismatches_);
    ntr::log("  final map: swram9=%s+%04x/%04x swram7=%s+%04x/%04x dtcm=%08x..%08x itcm=0..%08x | "
             "unmapped pages cpu0=%llu cpu7=%llu | nwram fan-out pages=%llu\n",
             map_.swram(0).mapped ? "shared_wram" : "none", map_.swram(0).offset, map_.swram(0).mask,
             map_.swram(1).mapped ? "shared_wram" : "none", map_.swram(1).offset, map_.swram(1).mask,
             map_.dtcm_base(), map_.dtcm_base() + map_.dtcm_size(), map_.itcm_size(),
             (unsigned long long)absent_pages_[0], (unsigned long long)absent_pages_[1],
             (unsigned long long)fanout_pages_);
    // What the map actually looks like for this game, per CPU: how much of each bank each one sees,
    // and which NWRAM windows ended up live. This is the measurement, not just the verdict.
    for (uint32_t cpu = 0; cpu < 2; cpu++) {
        std::array<uint64_t, kBankCount> hist {};
        for (uint32_t page = 0; page < MemMap::kNumPages; page++) hist[map_.read_page(cpu, page).bank()]++;
        ntr::log("  cpu%u pages: main_ram=%llu shared_wram=%llu arm7_wram=%llu nwram_a=%llu "
                 "nwram_b=%llu nwram_c=%llu itcm=%llu dtcm=%llu unmapped=%llu\n",
                 cpu ? 7u : 0u, (unsigned long long)hist[kBankMainRam],
                 (unsigned long long)hist[kBankSharedWram], (unsigned long long)hist[kBankArm7Wram],
                 (unsigned long long)hist[kBankNwramA], (unsigned long long)hist[kBankNwramB],
                 (unsigned long long)hist[kBankNwramC], (unsigned long long)hist[kBankItcm],
                 (unsigned long long)hist[kBankDtcm], (unsigned long long)hist[kBankNone]);
        if (!map_.inputs().dsi) continue;
        for (uint32_t n = 0; n < 3; n++) {
            const MemMap::NwramWindow& w = map_.nwram_window(cpu, n);
            uint32_t mapped_parts = 0;
            for (uint32_t p = 0; p < MemMap::kMaxWriteFanout; p++)
                if (!map_.nwram_part(cpu, n, p).absent()) mapped_parts++;
            ntr::log("    nwram_%c: window %08x..%08x mask %u, %u part(s) mapped to cpu%u%s\n",
                     'a' + n, w.start, w.end, w.mask, mapped_parts, cpu ? 7u : 0u,
                     (map_.inputs().scfg_ext[cpu] & (1u << 25)) ? "" : " (SCFG_EXT bit 25 clear: not visible)");
        }
    }
    if (comparisons_ == 0) {
        ntr::log("MEMMAP compare: FAIL: zero comparisons -- the map was never built, so nothing was "
                 "proven\n");
        return 1;
    }
    if (mismatches_) {
        ntr::log("MEMMAP compare: FAIL: %llu mismatches\n", (unsigned long long)mismatches_);
        return 1;
    }
    ntr::log("MEMMAP compare: PASS\n");
    return 0;
}

}  // namespace ntr

#include "lcd_native.hpp"

#include <cstdio>

namespace ntr {

namespace {

// GPU.cpp:38-39 and GPU.cpp:44-46. Neither the cycle counts nor the funcid enum are exported, and
// both are part of the contract the ledger compares, so they are pinned here rather than guessed.
constexpr int32_t kLineCycles = 355 * 6;          // LINE_CYCLES
constexpr int32_t kHBlankCycles = 48 + (256 * 6); // HBLANK_CYCLES
constexpr uint32_t kFuncStartHBlank = 0;          // LCD_StartHBlank
constexpr uint32_t kFuncStartScanline = 1;        // LCD_StartScanline
constexpr uint32_t kFuncFinishFrame = 2;          // LCD_FinishFrame

}  // namespace

LcdNative::LcdNative(melonDS::NDS& nds, melonDS::GPU& gpu, Sched& sched)
    : nds_(nds), gpu_(gpu), sched_(sched) {
    // The whole boot model: a documented power-on reset, plus the DSi's LCD init flag. No copy out
    // of melonDS. boot_state_matches() is what proves this is the same thing melonDS arrived at.
    state_.reset();
    if (nds_.ConsoleType == 1) state_.set_lcd_init_flag();
}

LcdNative::~LcdNative() {
    detach();
}

bool LcdNative::boot_state_matches() const {
    return gpu_.NtrVerifyLcd(state_.dispstat(0), state_.dispstat(1), state_.vcount(),
                             state_.vmatch(0), state_.vmatch(1), state_.next_vcount(),
                             state_.vcount_override());
}

void LcdNative::describe_boot_mismatch(char* out, size_t len) const {
    melonDS::u16 ds0 = 0, ds1 = 0, vc = 0, vm0 = 0, vm1 = 0, nvc = 0;
    bool ovr = false;
    gpu_.NtrReadLcd(ds0, ds1, vc, vm0, vm1, nvc, ovr);
    std::snprintf(out, len,
                  "ours ds0=%04x ds1=%04x vc=%u vm0=%u vm1=%u / melonDS ds0=%04x ds1=%04x vc=%u "
                  "vm0=%u vm1=%u",
                  state_.dispstat(0), state_.dispstat(1), state_.vcount(), state_.vmatch(0),
                  state_.vmatch(1), ds0, ds1, vc, vm0, vm1);
}

void LcdNative::attach() {
    melonDS::NtrLcdTap& tap = melonDS::NtrLcd;
    tap.own_ctx = this;
    tap.own_set_dispstat = &LcdNative::on_own_set_dispstat;
    tap.own_set_vcount = &LcdNative::on_own_set_vcount;
    tap.own_lcd_init_flag = &LcdNative::on_own_lcd_init_flag;

    const Sched::EventFn fns[Sched::kMaxFuncs] = {
        &LcdNative::body_start_hblank,
        &LcdNative::body_start_scanline,
        &LcdNative::body_finish_frame,
    };
    sched_.register_funcs(melonDS::Event_LCD, this, fns, Sched::kMaxFuncs);

    attached_ = true;
    publish();
}

void LcdNative::detach() {
    if (!attached_) return;
    attached_ = false;
    melonDS::NtrLcdTap& tap = melonDS::NtrLcd;
    if (tap.own_ctx == this) {
        tap.own_ctx = nullptr;
        tap.own_set_dispstat = nullptr;
        tap.own_set_vcount = nullptr;
        tap.own_lcd_init_flag = nullptr;
    }
}

bool LcdNative::bodies_installed() const {
    return sched_.body(melonDS::Event_LCD, 0) == &LcdNative::body_start_hblank
        && sched_.body(melonDS::Event_LCD, 1) == &LcdNative::body_start_scanline
        && sched_.body(melonDS::Event_LCD, 2) == &LcdNative::body_finish_frame
        && sched_.body_ctx(melonDS::Event_LCD) == this;
}

void LcdNative::pull_mirror() {
    melonDS::u16 ds0 = 0, ds1 = 0, vc = 0, vm0 = 0, vm1 = 0, nvc = 0;
    bool ovr = false;
    gpu_.NtrReadLcd(ds0, ds1, vc, vm0, vm1, nvc, ovr);
    state_.load_state(ds0, ds1, vc, vm0, vm1, nvc, ovr);
    published_ = false;  // the state we are tracking against just changed under us
    publish();
}

void LcdNative::publish_vcount(uint16_t vcount) {
    // Stray-writer check: between two publishes nothing but us may touch these registers.
    if (published_ && !gpu_.NtrVerifyLcd(last_ds0_, last_ds1_, last_vc_, last_vm0_, last_vm1_,
                                         last_nvc_, last_ovr_)) {
        if (mirror_violations_++ == 0) {
            melonDS::u16 ds0 = 0, ds1 = 0, vc = 0, vm0 = 0, vm1 = 0, nvc = 0;
            bool ovr = false;
            gpu_.NtrReadLcd(ds0, ds1, vc, vm0, vm1, nvc, ovr);
            std::fprintf(stderr,
                         "lcd native: MIRROR VIOLATION -- something wrote the LCD registers behind "
                         "the mirror. published ds0=%04x ds1=%04x vc=%u vm0=%u vm1=%u nvc=%u ovr=%d, "
                         "found ds0=%04x ds1=%04x vc=%u vm0=%u vm1=%u nvc=%u ovr=%d\n",
                         last_ds0_, last_ds1_, last_vc_, last_vm0_, last_vm1_, last_nvc_,
                         int(last_ovr_), ds0, ds1, vc, vm0, vm1, nvc, int(ovr));
        }
    }

    gpu_.NtrPublishLcd(state_.dispstat(0), state_.dispstat(1), vcount, state_.vmatch(0),
                       state_.vmatch(1), state_.next_vcount(), state_.vcount_override());
    last_ds0_ = state_.dispstat(0);
    last_ds1_ = state_.dispstat(1);
    last_vc_ = vcount;
    last_vm0_ = state_.vmatch(0);
    last_vm1_ = state_.vmatch(1);
    last_nvc_ = state_.next_vcount();
    last_ovr_ = state_.vcount_override();
    published_ = true;
}

void LcdNative::raise_irqs(uint32_t which) {
    for (const LcdState::IrqEvent& e : step_.irqs) {
        if (e.irq != which) continue;
        nds_.SetIRQ(e.cpu, e.irq);
        if (melonDS::NtrLcd.irq_raise)
            melonDS::NtrLcd.irq_raise(melonDS::NtrLcd.ctx, e.cpu, e.irq, e.vcount, e.timestamp);
    }
}

void LcdNative::poke_dma(const LcdState::DmaEvent& p) {
    const bool active = nds_.DMAsInMode(p.cpu, p.mode);
    if (melonDS::NtrLcd.dma_start && active)
        melonDS::NtrLcd.dma_start(melonDS::NtrLcd.ctx, p.cpu, p.mode, p.vcount, p.timestamp);
    if (melonDS::NtrLcd.dma_check)
        melonDS::NtrLcd.dma_check(melonDS::NtrLcd.ctx, p.cpu, p.mode, p.vcount, p.timestamp, active);
    nds_.CheckDMAs(p.cpu, p.mode);
}

void LcdNative::stop_dma(uint32_t cpu, uint32_t mode, uint16_t vcount, uint64_t timestamp) {
    if (melonDS::NtrLcd.dma_stop)
        melonDS::NtrLcd.dma_stop(melonDS::NtrLcd.ctx, cpu, mode, vcount, timestamp);
    nds_.StopDMAs(cpu, mode);
}

// ---------------------------------------------------------------------------------------------
// The Event_LCD bodies. Each follows melonDS's order line for line; the comments give the lines in
// third_party/melonDS/src/GPU.cpp that each step came from, because the acceptance gate is the
// ledger being byte-identical and that is an ordering property.

void LcdNative::start_frame() {
    gpu_.NtrFrameBegin();  // GPU.cpp StartFrame, minus the StartScanline(0) below
    start_scanline(0);
}

void LcdNative::start_scanline(uint32_t line) {
    const uint64_t ts = nds_.GetSysTimestamp();

    if (line == 0 && melonDS::NtrLcd.start_frame)  // GPU.cpp:1287
        melonDS::NtrLcd.start_frame(melonDS::NtrLcd.ctx, ts);

    // Every register decision for this scanline, including the delayed VCOUNT write and the VMatch
    // check. Only the IRQ and DMA *effects* are left for us.
    state_.start_scanline(line, ts, step_);

    // Everything below branches on VCount as it stood before the delayed write was applied, which
    // is what melonDS does: the override lands at GPU.cpp:1394, after all of this.
    const uint16_t vc = state_.step_vcount();

    // The mirror has to be current before any render call: GPU_Soft.cpp reads GPU.VCount inside
    // DrawScanline and GPU2D latches it for the mosaic registers.
    publish_vcount(vc);
    gpu_.NtrScanlineWindows(vc);  // GPU.cpp:1305-1307

    for (const LcdState::DmaEvent& p : step_.dma_pokes)  // GPU.cpp:1311-1315
        if (p.mode == LcdState::kDmaDisplay) poke_dma(p);
    if (step_.stop_dma_03)  // GPU.cpp:1319-1321
        stop_dma(0, LcdState::kDmaDisplay, vc, ts);

    if (vc < 192 && gpu_.NtrRunFifo())  // GPU.cpp:1324-1325
        nds_.ScheduleEvent(melonDS::Event_DisplayFIFO, false, 32, 0, 0);

    if (vc == 0) {
        gpu_.NtrCaptureStart();  // GPU.cpp:1327-1334
    } else if (vc == 192) {
        raise_irqs(LcdState::kIrqVBlank);  // GPU.cpp:1339-1340
        gpu_.NtrVBlankBeforeFlags();       // GPU.cpp:1342-1354
        publish_vcount(vc);                // the VBlank flag LcdState set, GPU.cpp:1356-1357
        if (step_.stop_dma_04)             // GPU.cpp:1359-1361
            stop_dma(0, LcdState::kDmaDispFifo, vc, ts);
        for (const LcdState::DmaEvent& p : step_.dma_pokes)  // GPU.cpp:1363-1372
            if (p.mode == LcdState::kDmaVBlank9 || p.mode == LcdState::kDmaVBlank7) poke_dma(p);
        gpu_.NtrVBlankAfterDma();  // GPU.cpp:1374-1382
    }

    // The applied override and the VMatch results.
    publish();
    raise_irqs(LcdState::kIrqVMatch);  // GPU.cpp:1402-1410

    if (melonDS::NtrLcd.start_scanline)  // GPU.cpp:1412-1413
        melonDS::NtrLcd.start_scanline(melonDS::NtrLcd.ctx, line, state_.vcount(),
                                       state_.dispstat(0), state_.dispstat(1), state_.vmatch(0),
                                       state_.vmatch(1), ts);

    // periodic: the next deadline is measured from this one, not from now. A one-shot here would
    // make the LCD drift by however late this dispatch was (the clamp means that is usually
    // non-zero) and the ledger would diverge on the first frame.
    nds_.ScheduleEvent(melonDS::Event_LCD, true, kHBlankCycles, kFuncStartHBlank, line);
    scanlines_++;
}

void LcdNative::start_hblank(uint32_t line) {
    const uint64_t ts = nds_.GetSysTimestamp();

    state_.start_hblank(line, ts, step_);
    const uint16_t vc = state_.vcount();

    publish();  // the HBlank flag, GPU.cpp:1174-1175

    const bool resetregs = (vc == 262);                 // GPU.cpp:1177
    gpu_.NtrHBlankPreDraw(resetregs);                   // GPU.cpp:1180-1182
    gpu_.NtrHBlankDraw(line, vc);                       // GPU.cpp:1184-1207
    for (const LcdState::DmaEvent& p : step_.dma_pokes) // GPU.cpp:1193-1197
        poke_dma(p);
    gpu_.NtrHBlankPostDraw(resetregs);                  // GPU.cpp:1209-1211

    // The enable bits are read here, after the DMA poke, because that is where melonDS reads them.
    // A DMA that wrote DISPSTAT would therefore be seen by the check, as it would be by melonDS.
    state_.hblank_irqs(ts, step_);
    raise_irqs(LcdState::kIrqHBlank);  // GPU.cpp:1213-1222

    if (melonDS::NtrLcd.start_hblank)  // GPU.cpp:1224-1225
        melonDS::NtrLcd.start_hblank(melonDS::NtrLcd.ctx, line, vc, state_.dispstat(0),
                                     state_.dispstat(1), ts);

    if (vc == 262 || vc == 511)  // GPU.cpp:1227-1230
        nds_.ScheduleEvent(melonDS::Event_LCD, true, kLineCycles - kHBlankCycles, kFuncFinishFrame,
                           line + 1);
    else
        nds_.ScheduleEvent(melonDS::Event_LCD, true, kLineCycles - kHBlankCycles,
                           kFuncStartScanline, line + 1);
}

void LcdNative::finish_frame(uint32_t lines) {
    // NtrFrameEnd swaps the buffers, sets GPU::TotalScanlines -- which is what ends the frame in
    // RuntimeImpl::advance, so omitting it hangs the emulator -- and fires the finish_frame tap,
    // which reads the mirror.
    publish();
    gpu_.NtrFrameEnd(lines);
    frames_++;
}

// ---------------------------------------------------------------------------------------------
// Thunks.

void LcdNative::body_start_hblank(void* that, uint32_t param) {
    static_cast<LcdNative*>(that)->start_hblank(param);
}

void LcdNative::body_start_scanline(void* that, uint32_t param) {
    static_cast<LcdNative*>(that)->start_scanline(param);
}

void LcdNative::body_finish_frame(void* that, uint32_t param) {
    static_cast<LcdNative*>(that)->finish_frame(param);
}

void LcdNative::on_own_set_dispstat(void* ctx, uint32_t cpu, uint16_t val, uint16_t mask) {
    auto* self = static_cast<LcdNative*>(ctx);
    self->state_.set_dispstat(cpu, val, mask);
    self->publish();
}

void LcdNative::on_own_set_vcount(void* ctx, uint16_t val, uint16_t mask) {
    auto* self = static_cast<LcdNative*>(ctx);
    self->state_.set_vcount(val, mask);
    self->publish();
}

void LcdNative::on_own_lcd_init_flag(void* ctx) {
    auto* self = static_cast<LcdNative*>(ctx);
    self->state_.set_lcd_init_flag();
    self->publish();
}

}  // namespace ntr

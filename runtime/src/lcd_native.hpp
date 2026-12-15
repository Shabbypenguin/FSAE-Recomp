#pragma once

#include <cstdint>

#include "NDS.h"
#include "lcd_state.hpp"
#include "sched.hpp"

namespace ntr {

// NTR_LCD=native: ntr::LcdState owns the LCD timing, and this is the body that executes its
// decisions (L1 of the LCD plan).
//
// What moved here: the Event_LCD bodies. The three entries in ntr::Sched's mirrored function
// table are substituted, so melonDS's GPU::StartScanline / StartHBlank / FinishFrame become dead
// code rather than being half-intercepted, and the funcid contract (0 = StartHBlank,
// 1 = StartScanline, 2 = FinishFrame, GPU.cpp:44-46) is preserved so the ledger stays comparable.
//
// What did NOT move: rendering. Every renderer, GPU2D and capture call goes through the narrow
// GPU::Ntr* entry points, each lifted verbatim from the body it came out of. Event_DisplayFIFO is
// also still melonDS's -- see the note on display_fifo() below.
//
// Registers: DISPSTAT, VCOUNT and VMATCH are owned by LcdState, and GPU::DispStat / VCount /
// VMatch hold a one-way mirror written only by publish(). Nothing else may write them; a stray
// writer is caught by the verify in publish(), which compares what is there now against what was
// last published and is cheap enough to stay in Release.
//
// Requires NTR_SCHED=native: the substitution lands in ntr::Sched's table, which melonDS's own
// scheduler does not read.
class LcdNative {
public:
    LcdNative(melonDS::NDS& nds, melonDS::GPU& gpu, Sched& sched);
    ~LcdNative();
    LcdNative(const LcdNative&) = delete;
    LcdNative& operator=(const LcdNative&) = delete;

    // The seed() replacement: our power-on reset plus the explicit DSi init-flag call must
    // reproduce melonDS's post-boot register state. Called once, before we take ownership, while
    // melonDS is still the one maintaining those registers -- which is what gives it content.
    // False: the boot model is wrong, and the caller must say so rather than paper over it.
    bool boot_state_matches() const;
    void describe_boot_mismatch(char* out, size_t len) const;

    // Takes ownership: installs the register hooks and the Event_LCD bodies, and publishes.
    void attach();
    void detach();

    // Asserted at Start(): nothing re-registered over our Event_LCD bodies.
    bool bodies_installed() const;

    // The replacement for GPU::StartFrame. Frame 1's StartScanline(0) does not come from an event
    // -- the runtime calls StartFrame directly -- so without this melonDS's body would run line 0
    // of every frame, fight our chain over the single Event_LCD slot, and lose half its arms to the
    // already-scheduled drop rule.
    void start_frame();

    // Savestate, through the mirror (melonDS's GPU savestate carries all five registers plus the
    // delayed write, GPU.cpp DoSavestate).
    void push_mirror() { publish(); }
    void pull_mirror();

    uint64_t mirror_violations() const { return mirror_violations_; }
    uint64_t scanlines() const { return scanlines_; }
    uint64_t frames() const { return frames_; }
    LcdState& state() { return state_; }

private:
    // Event_LCD bodies, in funcid order.
    static void body_start_hblank(void* that, uint32_t param);    // funcid 0
    static void body_start_scanline(void* that, uint32_t param);  // funcid 1
    static void body_finish_frame(void* that, uint32_t param);    // funcid 2

    // melonDS::NtrLcd ownership hooks (the writes that do not arrive through an event).
    static void on_own_set_dispstat(void* ctx, uint32_t cpu, uint16_t val, uint16_t mask);
    static void on_own_set_vcount(void* ctx, uint16_t val, uint16_t mask);
    static void on_own_lcd_init_flag(void* ctx);

    void start_scanline(uint32_t line);
    void start_hblank(uint32_t line);
    void finish_frame(uint32_t lines);

    void publish() { publish_vcount(state_.vcount()); }
    void publish_vcount(uint16_t vcount);
    void raise_irqs(uint32_t which);
    void poke_dma(const LcdState::DmaEvent& p);
    void stop_dma(uint32_t cpu, uint32_t mode, uint16_t vcount, uint64_t timestamp);

    melonDS::NDS& nds_;
    melonDS::GPU& gpu_;
    Sched& sched_;
    LcdState state_;
    LcdState::StepOutput step_;

    bool attached_ = false;
    // Last published values, for the stray-writer check.
    bool published_ = false;
    uint16_t last_ds0_ = 0, last_ds1_ = 0, last_vc_ = 0, last_vm0_ = 0, last_vm1_ = 0;
    uint16_t last_nvc_ = 0;
    bool last_ovr_ = false;
    uint64_t mirror_violations_ = 0;
    uint64_t scanlines_ = 0, frames_ = 0;
};

}  // namespace ntr

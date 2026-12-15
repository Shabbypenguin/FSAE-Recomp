// Native 2D renderer: draws the DS's two 2D engines (BG layers, sprites, colour effects, master brightness) in place of
// melonDS's software renderer, which melonDS still drives (it calls DrawScanline/DrawSprites at each line's HBlank).
//
// Lines are drawn late: each call only records the registers the line uses, and the lines are drawn at VBlank, or
// earlier when the ARM9 is about to change palette, VRAM or OAM (melonDS::NtrVideoWriteHook): every line is drawn with
// the memory it would have seen. Frames that rollback runs again (set_skip_draw) are not drawn at all.
//
// Layers are decoded on their own (per-line BG and sprite planes), then composited; the composite follows melonDS's
// rules exactly (checked pixel by pixel with NTR_FRAME_HASHES against its software renderer).
//
// Supported: BG mode 0 (four text BGs, 16 or 256 colours, extended palettes, both screen sizes), regular sprites (16 or
// 256 colours, extended palettes, flips, 1D/2D tile mapping, semi-transparent), rotated/scaled (affine) sprites
// (16 or 256 colours, 1D/2D tile mapping, semi-transparent), WIN0/WIN1, OBJ windows, bitmap sprites (mode 3),
// BLDCNT alpha/brighten/darken, master brightness, screen swap, engines off, forced blank.
// NOT supported (set unsupported()): other BG modes; affine OBJ windows; affine bitmap sprites; 3D layer;
// display capture; VRAM/FIFO display. On any unsupported feature the runtime falls back to melonDS's renderer
// for the rest of the run.
#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string>

#include "GPU.h"

namespace ntr {

// Standalone native 2D renderer: no melonDS::Renderer base. It owns its own back-buffer index and SwapBuffers.
// The melonDS::Renderer lifecycle is provided by the Native2DRenderer adapter (see below), which drives this
// object and an optional SoftRenderer reference checker.
class Native2D final {
public:
    // Native 2D renderer: draws the DS's two 2D engines (BG layers, sprites, colour effects, master brightness) using
    // its own 2D register, latch, window, and colour-math state (fed by melonDS::NtrGpu2D).
    explicit Native2D(melonDS::GPU& gpu);
    ~Native2D();

    void Reset();
    // Assumes savestates are taken/loaded at a frame boundary (after line 262's DrawSprites(0) and before line 0's
    // DrawScanline(0)), because it resets the per-line queues. Also invoked on save by melonDS::GPU::DoSavestate.
    void PostSavestate();

    void DrawScanline(melonDS::u32 line);
    void DrawSprites(melonDS::u32 line);

    void VBlank() { flush(); }

    bool GetFramebuffers(void** top, void** bottom);

    void SwapBuffers() { back_buffer_ ^= 1; }

    void set_skip_draw(bool skip) { skip_draw_ = skip; }
    bool skip_draw() const { return skip_draw_; }
    // A feature this renderer does not draw was used (the first one, for the log); empty if none.
    const std::string& unsupported() const { return unsupported_; }

    // State accessors for NTR_PROBE_2D on the native path.
    melonDS::u32 probe_dispcnt(int eng) const { return regs_[eng].dispcnt; }
    const melonDS::u16* probe_bgcnt(int eng) const { return regs_[eng].bgcnt; }
    melonDS::u16 probe_blendcnt(int eng) const { return regs_[eng].blendcnt; }
    const melonDS::u8* probe_oam() const { return oam_; }
    melonDS::u16 probe_master(int eng) const { return regs_[eng].master; }

    // Draws every line recorded so far (also from the write hook).
    void flush();

    // Register / timing tap handlers (called via melonDS::NtrGpu2D).
    void on_set_power_cnt(melonDS::u32 val);
    void on_start_frame(bool screens_on);
    void on_start_scanline(melonDS::u16 vcount);
    void on_pre_draw(bool reset);
    void on_post_draw(bool reset);
    void on_write_master(melonDS::u32 eng, melonDS::u32 addr, melonDS::u32 size, melonDS::u32 val);
    void on_write2d(melonDS::u32 eng, melonDS::u32 addr, melonDS::u32 size, melonDS::u32 val);
    void on_map_vram(melonDS::u32 bank, melonDS::u8 cnt);
    void on_write_palette(melonDS::u32 addr, melonDS::u32 size, melonDS::u32 val);
    void on_write_oam(melonDS::u32 addr, melonDS::u32 size, melonDS::u32 val);
    void on_write_vram(melonDS::u32 region, melonDS::u32 addr, melonDS::u32 size, melonDS::u32 val);

private:
    using u8 = melonDS::u8;
    using u16 = melonDS::u16;
    using u32 = melonDS::u32;
    using s16 = melonDS::s16;
    using s32 = melonDS::s32;

    struct Regs {  // native 2D engine register & scanline latch state
        bool enabled = false;
        u32 dispcnt = 0;
        u32 dispcnt_latch[3]{};
        u8 layer_enable = 0, obj_enable = 0, forced_blank = 0;
        u16 bgcnt[4]{}, bgx[4]{}, bgy[4]{};
        s32 bgxref[2]{}, bgyref[2]{}, bgxref_int[2]{}, bgyref_int[2]{}, bgxref_reload[2]{}, bgyref_reload[2]{};
        s16 bgrota[2]{}, bgrotb[2]{}, bgrotc[2]{}, bgrotd[2]{};
        u8 win0[4]{}, win1[4]{}, wincnt[4]{};
        u8 win0_active = 0, win1_active = 0;
        u8 bg_mosaic_size[2]{}, obj_mosaic_size[2]{};
        u8 bg_mosaic_y = 0, bg_mosaic_ymax = 0, obj_mosaic_y = 0;
        bool bg_mosaic_latch = true, obj_mosaic_latch = true;
        u32 bg_mosaic_line = 0, obj_mosaic_line = 0;
        u16 blendcnt = 0, blendalpha = 0;
        u8 eva = 16, evb = 0, evy = 0;
        u16 master = 0;
    };
    struct Engine {  // one 2D engine's registers for one line
        bool enabled = false;
        u8 forced_blank = 0, layer_enable = 0;
        u32 dispcnt = 0;
        u16 bgcnt[4]{}, bgx[4]{}, bgy[4]{};
        u16 blendcnt = 0;
        u8 eva = 0, evb = 0, evy = 0;
        u16 master = 0;
        u8 win0[4]{}, win1[4]{}, wincnt[4]{};  // WIN0H/V, WIN1H/V (melonDS order), WININ/WINOUT
        u8 win0v = 0, win1v = 0;                // inside the window's lines (Win0Active/Win1Active bit 0)
        u8 bg_mosaic_x = 0;
    };
    struct Line {
        Engine e[2];
        bool swap = false, screens_on = true;
        u32 vcount = 0;
    };
    struct ObjState {  // what DrawSprites saw (one line ahead)
        bool enabled = false;
        u8 obj_enable = 0;
        u32 dispcnt = 0;
        u32 obj_mosaic_line = 0;      // latched OBJ mosaic line for Y mosaic (melonDS OBJMosaicLine)
        u8 obj_mosaic_x_size = 0;     // OBJ mosaic X size for X mosaic pass (melonDS OBJMosaicSize[0])
    };
    struct ObjLine {
        std::array<u32, 256> px{};
        std::array<u8, 256> obj_window{};
        int count = 0;
    };

    // Option (a) (current): re-sync all native state from the melonDS GPU on Reset/PostSavestate (exact but costly).
    // Option (b) (future, ~660 KB single savestate): serialise Native2D state directly (regs + 2KB palette + 2KB OAM
    // + 656KB nine VRAM banks), rebuild maps/ptrs and re-take line 0 sprites on load; replaces (not duplicates)
    // sync_from_gpu() once the melonDS GPU is removed. Not implemented yet.
    void sync_from_gpu();
    void reset_vram_map();
    u8* unique_bank_ptr(u32 mask, u32 offset);
    template <typename T> T read_vram(const u32* map, u8* const* ptr, u32 slot_mask, u32 addr) const;
    u16 read_bg_extpal(int eng, u32 slot, u32 pal, u32 idx) const;
    u16 read_obj_extpal(int eng, u32 idx) const;

    void note(const char* what);
    void check_line(const Line& l);
    void draw_sprites(int eng, int line, const ObjState& st, ObjLine& out);
    void apply_sprite_mosaic_x(u8 mosw, ObjLine& out);
    void draw_line(int line);
    void draw_engine(int eng, const Line& l, const ObjLine& obj, u32* out);
    void window_mask(int eng, const Engine& e, const u8* obj_window, u8* mask);
    void advance_windows(const Line& l);
    void draw_bg_text(int eng, const Engine& e, u32 line, int bg, u32* bgobj, const u8* mask);
    void interleave_sprites(int eng, const Engine& e, const ObjLine& obj, u32 prio, u32* bgobj, const u8* mask);
    void draw_sprite_affine(int eng, int line, int num, const u16* a, const ObjState& st,
                            ObjLine& out, s32 width, s32 height, s32 boundw, s32 boundh,
                            s32 xpos, s32 ypos);
    void draw_sprite_obj_window(int eng, int line, int num, const u16* a, const ObjState& st,
                                ObjLine& out, s32 width, s32 height, s32 boundw, s32 boundh,
                                s32 xpos, s32 ypos);
    void draw_sprite_affine_obj_window(int eng, int line, int num, const u16* a, const ObjState& st,
                                       ObjLine& out, s32 width, s32 height, s32 boundw, s32 boundh,
                                       s32 xpos, s32 ypos);
    void draw_sprite_bitmap(int eng, int line, int num, const u16* a, const ObjState& st,
                            ObjLine& out, s32 width, s32 height, s32 boundw, s32 boundh,
                            s32 xpos, s32 ypos);
    void draw_sprite_affine_bitmap(int eng, int line, int num, const u16* a, const ObjState& st,
                                   ObjLine& out, s32 width, s32 height, s32 boundw, s32 boundh,
                                   s32 xpos, s32 ypos);
    u32 composite(const Engine& e, u32 val1, u32 val2, u8 mask) const;

    melonDS::GPU& gpu_;
    int back_buffer_ = 0;
    Regs regs_[2]{};
    bool screens_on_ = false;
    bool screen_swap_ = false;
    u16 vcount_ = 0;

    // Native video memory & VRAM bank mapping (mirrors melonDS::GPU via NtrGpu2D taps).
    alignas(8) u8 palette_[2 * 1024]{};
    alignas(8) u8 oam_[2 * 1024]{};
    alignas(8) u8 vram_a_[128 * 1024]{};
    alignas(8) u8 vram_b_[128 * 1024]{};
    alignas(8) u8 vram_c_[128 * 1024]{};
    alignas(8) u8 vram_d_[128 * 1024]{};
    alignas(8) u8 vram_e_[64 * 1024]{};
    alignas(8) u8 vram_f_[16 * 1024]{};
    alignas(8) u8 vram_g_[16 * 1024]{};
    alignas(8) u8 vram_h_[32 * 1024]{};
    alignas(8) u8 vram_i_[16 * 1024]{};
    u8* const vram_[9] = {vram_a_, vram_b_, vram_c_, vram_d_, vram_e_, vram_f_, vram_g_, vram_h_, vram_i_};
    u8 vram_cnt_[9]{};
    u32 map_lcdc_ = 0;
    u32 map_abg_[0x20]{};
    u32 map_aobj_[0x10]{};
    u32 map_bbg_[0x8]{};
    u32 map_bobj_[0x8]{};
    u8* ptr_abg_[0x20]{};
    u8* ptr_aobj_[0x10]{};
    u8* ptr_bbg_[0x8]{};
    u8* ptr_bobj_[0x8]{};
    u32 map_abg_extpal_[4]{};
    u32 map_bbg_extpal_[4]{};
    u32 map_aobj_extpal_ = 0;
    u32 map_bobj_extpal_ = 0;
    u32 map_arm7_[2]{};
    std::array<Line, 192> lines_{};
    std::array<std::array<ObjState, 192>, 2> obj_state_{};
    std::array<std::array<ObjLine, 192>, 2> obj_lines_{};
    int bg_next_ = 0, bg_due_ = 0;  // lines [bg_next_, bg_due_) recorded but not drawn
    int obj_next_ = 0, obj_due_ = 0;
    bool skip_draw_ = false, flushing_ = false;
    std::string unsupported_;

    alignas(8) u32 fb_[2][2][256 * 192]{};  // [buffer][screen: 0 top, 1 bottom]
};

// Renderer adapter: a thin melonDS::Renderer implementation that drives Native2D and an optional SoftRenderer
// reference checker. This is the only melonDS::Renderer-facing object for the native path; Native2D itself is
// standalone. In check mode (soft_ present) software is what GetFramebuffers() returns for display, and the two
// are compared in SwapBuffers(); skipped (rollback replay) frames are not compared.
class Native2DRenderer final : public melonDS::Renderer {
public:
    explicit Native2DRenderer(melonDS::NDS& nds, bool check = false);
    bool Init() override { return !soft_ || soft_->Init(); }
    void Reset() override { if (soft_) soft_->Reset(); native_->Reset(); }
    void Stop() override { if (soft_) soft_->Stop(); }
    void PreSavestate() override { if (soft_) soft_->PreSavestate(); }
    void PostSavestate() override { if (soft_) soft_->PostSavestate(); native_->PostSavestate(); }
    void SetRenderSettings(melonDS::RendererSettings& s) override { if (soft_) soft_->SetRenderSettings(s); }
    void DrawScanline(melonDS::u32 line) override { native_->DrawScanline(line); if (soft_) soft_->DrawScanline(line); }
    void DrawSprites(melonDS::u32 line) override { native_->DrawSprites(line); if (soft_) soft_->DrawSprites(line); }
    void Start3DRendering() override { if (soft_) soft_->Start3DRendering(); }
    void Finish3DRendering() override { if (soft_) soft_->Finish3DRendering(); }
    void Restart3DRendering() override { if (soft_) soft_->Restart3DRendering(); }
    void VBlank() override { if (soft_) soft_->VBlank(); native_->VBlank(); }
    void VBlankEnd() override { if (soft_) soft_->VBlankEnd(); }
    void AllocCapture(melonDS::u32 b, melonDS::u32 s, melonDS::u32 l) override { if (soft_) soft_->AllocCapture(b, s, l); }
    void SyncVRAMCapture(melonDS::u32 b, melonDS::u32 s, melonDS::u32 l, bool c) override {
        if (soft_) soft_->SyncVRAMCapture(b, s, l, c);
    }
    bool GetFramebuffers(void** top, void** bottom) override {
        if (soft_) return soft_->GetFramebuffers(top, bottom);
        return native_->GetFramebuffers(top, bottom);
    }
    void SwapBuffers() override;

    Native2D* native() const { return native_.get(); }

private:
    std::unique_ptr<melonDS::Renderer> soft_;
    std::unique_ptr<Native2D> native_;
    uint64_t frames_ = 0, bad_ = 0;
};

}  // namespace ntr

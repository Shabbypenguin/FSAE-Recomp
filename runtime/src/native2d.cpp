// Native 2D renderer (see native2d.hpp). The drawing rules follow melonDS's software renderer (GPU2D_Soft.cpp,
// GPU_Soft.cpp) for the features listed in the header, so that frames come out identical.
#include "native2d.hpp"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cstdlib>
#include <cstring>

#include "GPU2D.h"
#include "GPU_Soft.h"
#include "NDS.h"

namespace ntr {

void log(const char* fmt, ...);  // runtime.cpp

using melonDS::u8;
using melonDS::u16;
using melonDS::u32;
using melonDS::s32;

namespace {
// Sprite pixel attributes (as melonDS's OBJLine).
constexpr uint32_t kObjStandardPal = 1u << 12;
constexpr uint32_t kObjDirectColor = 1u << 15;
constexpr uint32_t kObjBGPrioMask = 3u << 16;
constexpr uint32_t kObjIsOpaque = 1u << 18;
constexpr uint32_t kObjOpaPrioMask = kObjBGPrioMask | kObjIsOpaque;
constexpr uint32_t kObjIsSprite = 1u << 19;
constexpr uint32_t kObjMosaic = 1u << 20;

constexpr uint32_t color_blend4(uint32_t val1, uint32_t val2, uint32_t eva, uint32_t evb) noexcept {
    uint32_t r = (((val1 & 0x00003Fu) * eva) + ((val2 & 0x00003Fu) * evb) + 0x000008u) >> 4;
    uint32_t g = ((((val1 & 0x003F00u) * eva) + ((val2 & 0x003F00u) * evb) + 0x000800u) >> 4) & 0x007F00u;
    uint32_t b = ((((val1 & 0x3F0000u) * eva) + ((val2 & 0x3F0000u) * evb) + 0x080000u) >> 4) & 0x7F0000u;
    if (r > 0x00003Fu) r = 0x00003Fu;
    if (g > 0x003F00u) g = 0x003F00u;
    if (b > 0x3F0000u) b = 0x3F0000u;
    return r | g | b | 0xFF000000u;
}

constexpr uint32_t color_blend5(uint32_t val1, uint32_t val2) noexcept {
    const uint32_t eva = ((val1 >> 24) & 0x1Fu) + 1u;
    const uint32_t evb = 32u - eva;
    if (eva == 32u) return val1;
    uint32_t r = (((val1 & 0x00003Fu) * eva) + ((val2 & 0x00003Fu) * evb) + 0x000010u) >> 5;
    uint32_t g = ((((val1 & 0x003F00u) * eva) + ((val2 & 0x003F00u) * evb) + 0x001000u) >> 5) & 0x007F00u;
    uint32_t b = ((((val1 & 0x3F0000u) * eva) + ((val2 & 0x3F0000u) * evb) + 0x100000u) >> 5) & 0x7F0000u;
    if (r > 0x00003Fu) r = 0x00003Fu;
    if (g > 0x003F00u) g = 0x003F00u;
    if (b > 0x3F0000u) b = 0x3F0000u;
    return r | g | b | 0xFF000000u;
}

constexpr uint32_t color_brightness_up(uint32_t val, uint32_t factor, uint32_t bias) noexcept {
    uint32_t rb = val & 0x3F003Fu;
    uint32_t g = val & 0x003F00u;
    rb += (((((0x3F003Fu - rb) * factor) + (bias * 0x010001u)) >> 4) & 0x3F003Fu);
    g += (((((0x003F00u - g) * factor) + (bias * 0x000100u)) >> 4) & 0x003F00u);
    return rb | g | 0xFF000000u;
}

constexpr uint32_t color_brightness_down(uint32_t val, uint32_t factor, uint32_t bias) noexcept {
    uint32_t rb = val & 0x3F003Fu;
    uint32_t g = val & 0x003F00u;
    rb -= ((((rb * factor) + (bias * 0x010001u)) >> 4) & 0x3F003Fu);
    g -= ((((g * factor) + (bias * 0x000100u)) >> 4) & 0x003F00u);
    return rb | g | 0xFF000000u;
}

void hook(void* self) { static_cast<Native2D*>(self)->flush(); }
void tap_set_power_cnt(void* self, u32 val) { static_cast<Native2D*>(self)->on_set_power_cnt(val); }
void tap_start_frame(void* self, bool on) { static_cast<Native2D*>(self)->on_start_frame(on); }
void tap_start_scanline(void* self, u16 vc) { static_cast<Native2D*>(self)->on_start_scanline(vc); }
void tap_pre_draw(void* self, bool rst) { static_cast<Native2D*>(self)->on_pre_draw(rst); }
void tap_post_draw(void* self, bool rst) { static_cast<Native2D*>(self)->on_post_draw(rst); }
void tap_write_master(void* self, u32 e, u32 a, u32 s, u32 v) { static_cast<Native2D*>(self)->on_write_master(e, a, s, v); }
void tap_write2d(void* self, u32 e, u32 a, u32 s, u32 v) { static_cast<Native2D*>(self)->on_write2d(e, a, s, v); }
void tap_map_vram(void* self, u32 b, u8 c) { static_cast<Native2D*>(self)->on_map_vram(b, c); }
void tap_write_palette(void* self, u32 a, u32 s, u32 v) { static_cast<Native2D*>(self)->on_write_palette(a, s, v); }
void tap_write_oam(void* self, u32 a, u32 s, u32 v) { static_cast<Native2D*>(self)->on_write_oam(a, s, v); }
void tap_write_vram(void* self, u32 r, u32 a, u32 s, u32 v) { static_cast<Native2D*>(self)->on_write_vram(r, a, s, v); }

constexpr u32 kVramMask[9] = {0x1FFFFu, 0x1FFFFu, 0x1FFFFu, 0x1FFFFu, 0xFFFFu, 0x3FFFu, 0x3FFFu, 0x7FFFu, 0x3FFFu};
constexpr size_t kVramSize[9] = {128 * 1024, 128 * 1024, 128 * 1024, 128 * 1024, 64 * 1024,
                                 16 * 1024,  16 * 1024,  32 * 1024,  16 * 1024};

inline uint32_t rgb6(uint16_t color) {
    const uint32_t r = (color & 0x001F) << 1;
    const uint32_t g = ((color & 0x03E0) >> 4) | ((color & 0x8000) >> 15);
    const uint32_t b = (color & 0x7C00) >> 9;
    return r | (g << 8) | (b << 16);
}

// A BG/sprite pixel over what is there (the pixel below moves to the second plane, for blending).
inline void put(uint32_t* dst, uint16_t color, uint32_t flag) {
    dst[256] = dst[0];
    dst[0] = rgb6(color) | flag;
}
}  // namespace

Native2D::Native2D(melonDS::GPU& gpu) : gpu_(gpu) {
    sync_from_gpu();
    melonDS::NtrVideoWriteCtx = this;
    melonDS::NtrVideoWriteHook = &hook;
    melonDS::NtrGpu2D = {
        this,
        &tap_set_power_cnt,
        &tap_start_frame,
        &tap_start_scanline,
        &tap_pre_draw,
        &tap_post_draw,
        &tap_write_master,
        &tap_write2d,
        &tap_map_vram,
        &tap_write_palette,
        &tap_write_oam,
        &tap_write_vram,
    };
}

Native2D::~Native2D() {
    if (melonDS::NtrVideoWriteCtx == this) {
        melonDS::NtrVideoWriteHook = nullptr;
        melonDS::NtrVideoWriteCtx = nullptr;
    }
    if (melonDS::NtrGpu2D.ctx == this) melonDS::NtrGpu2D = {};
}

void Native2D::Reset() {
    regs_[0] = Regs{};
    regs_[1] = Regs{};
    screens_on_ = false;
    screen_swap_ = false;
    vcount_ = 0;
    bg_next_ = bg_due_ = obj_next_ = obj_due_ = 0;
    for (auto& e : obj_lines_)
        for (ObjLine& l : e) l = ObjLine{};
    std::memset(fb_, 0, sizeof fb_);
    // Re-sync memory and the VRAM map from GPU rather than zeroing them: SetRenderer() calls Init() then Reset()
    // after the constructor already synced, and a mid-run renderer swap must not drop the live VRAM/palette/OAM.
    sync_from_gpu();
}

// Future savestate work (see option (b) by the sync_from_gpu() declaration in native2d.hpp): serialise Native2D
// state directly (~660 KB single savestate: regs + 2KB palette + 2KB OAM + 656KB nine VRAM banks), rebuild
// maps/ptrs and re-take line 0 sprites on load; replaces (not duplicates) this re-sync once the melonDS GPU is
// removed. Not implemented yet.
void Native2D::sync_from_gpu() {
    screens_on_ = gpu_.ScreensEnabled;
    // Derive engine enable / screen swap from PowerControl9 (already loaded in NDS::DoSavestate before GPU::DoSavestate;
    // GPU::SetPowerCnt runs afterwards, so GPU2D::Enabled is stale during PostSavestate).
    const u16 powcnt = gpu_.NDS.PowerControl9;
    regs_[0].enabled = (powcnt & (1u << 1)) != 0;
    regs_[1].enabled = (powcnt & (1u << 9)) != 0;
    screen_swap_ = (powcnt & (1u << 15)) != 0;
    vcount_ = gpu_.VCount;
    for (int eng = 0; eng < 2; eng++) {
        const melonDS::GPU2D& g = eng ? gpu_.GPU2D_B : gpu_.GPU2D_A;
        Regs& r = regs_[eng];
        r.dispcnt = g.DispCnt;
        std::memcpy(r.dispcnt_latch, g.DispCntLatch, sizeof r.dispcnt_latch);
        r.layer_enable = g.LayerEnable;
        r.obj_enable = g.OBJEnable;
        r.forced_blank = g.ForcedBlank;
        for (int i = 0; i < 4; i++) {
            r.bgcnt[i] = g.BGCnt[i];
            r.bgx[i] = g.BGXPos[i];
            r.bgy[i] = g.BGYPos[i];
        }
        for (int i = 0; i < 2; i++) {
            r.bgxref[i] = g.BGXRef[i];
            r.bgyref[i] = g.BGYRef[i];
            r.bgxref_int[i] = g.BGXRefInternal[i];
            r.bgyref_int[i] = g.BGYRefInternal[i];
            r.bgxref_reload[i] = g.BGXRefReload[i];
            r.bgyref_reload[i] = g.BGYRefReload[i];
            r.bgrota[i] = g.BGRotA[i];
            r.bgrotb[i] = g.BGRotB[i];
            r.bgrotc[i] = g.BGRotC[i];
            r.bgrotd[i] = g.BGRotD[i];
            r.bg_mosaic_size[i] = g.BGMosaicSize[i];
            r.obj_mosaic_size[i] = g.OBJMosaicSize[i];
        }
        std::memcpy(r.win0, g.Win0Coords, 4);
        std::memcpy(r.win1, g.Win1Coords, 4);
        std::memcpy(r.wincnt, g.WinCnt, 4);
        r.win0_active = g.Win0Active;
        r.win1_active = g.Win1Active;
        r.bg_mosaic_y = g.BGMosaicY;
        r.bg_mosaic_ymax = g.BGMosaicYMax;
        r.obj_mosaic_y = g.OBJMosaicY;
        r.bg_mosaic_latch = g.BGMosaicLatch;
        r.obj_mosaic_latch = g.OBJMosaicLatch;
        r.bg_mosaic_line = g.BGMosaicLine;
        r.obj_mosaic_line = g.OBJMosaicLine;
        r.blendcnt = g.BlendCnt;
        r.blendalpha = g.BlendAlpha;
        r.eva = g.EVA;
        r.evb = g.EVB;
        r.evy = g.EVY;
        r.master = eng ? gpu_.MasterBrightnessB : gpu_.MasterBrightnessA;
    }
    std::memcpy(palette_, gpu_.Palette, sizeof palette_);
    std::memcpy(oam_, gpu_.OAM, sizeof oam_);
    for (int b = 0; b < 9; b++) std::memcpy(vram_[b], gpu_.VRAM[b], kVramSize[b]);
    reset_vram_map();
    for (u32 b = 0; b < 9; b++) on_map_vram(b, gpu_.VRAMCNT[b]);
}

void Native2D::PostSavestate() {
    // Frame-boundary assumption: callers (RuntimeImpl::save_state/load_state for rollback and NTR_STATE_TEST) only
    // save/load at frame boundaries, so resetting the per-line queues and re-taking line 0 sprites is sound.
    // Note: melonDS::GPU::DoSavestate calls PostSavestate() on both save and load. melonDS's SoftRenderer::PostSavestate()
    // only re-enables the 3D thread and does not re-take DrawSprites(0), so after a load SoftRenderer's line 0 of the
    // first replayed frame can carry stale sprites from before the load; Native2D re-takes DrawSprites(0) and is exact.
    sync_from_gpu();
    bg_next_ = bg_due_ = 0;
    obj_next_ = obj_due_ = 0;
    DrawSprites(0);
}

void Native2D::on_set_power_cnt(u32 val) {
    regs_[0].enabled = (val & (1u << 1)) != 0;
    regs_[1].enabled = (val & (1u << 9)) != 0;
    screen_swap_ = (val & (1u << 15)) != 0;
}

void Native2D::on_start_frame(bool screens_on) {
    screens_on_ = screens_on;
}

void Native2D::on_start_scanline(u16 vcount) {
    vcount_ = vcount;
    const u32 line = vcount & 0xFFu;
    for (Regs& r : regs_) {
        if (!r.enabled) continue;
        if (line == r.win0[3]) r.win0_active &= u8(~1);
        else if (line == r.win0[2]) r.win0_active |= 1;
        if (line == r.win1[3]) r.win1_active &= u8(~1);
        else if (line == r.win1[2]) r.win1_active |= 1;
    }
}

void Native2D::on_pre_draw(bool reset) {
    for (Regs& r : regs_) {
        if (!r.enabled) continue;
        r.dispcnt_latch[2] = r.dispcnt_latch[1];
        r.dispcnt_latch[1] = r.dispcnt_latch[0];
        r.dispcnt_latch[0] = r.dispcnt;
        r.layer_enable = u8(((r.dispcnt_latch[2] & r.dispcnt) >> 8) & 0x1Fu);
        r.obj_enable = u8(((r.dispcnt_latch[1] & r.dispcnt) >> 12) & 0x1u);
        r.forced_blank = u8(((r.dispcnt_latch[2] | r.dispcnt) >> 7) & 0x1u);

        if (r.bg_mosaic_latch) r.bg_mosaic_line = vcount_;
        for (int i = 0; i < 2; i++) {
            if (!(r.bgcnt[2 + i] & (1u << 6)) || r.bg_mosaic_latch) {
                r.bgxref_int[i] = r.bgxref[i];
                r.bgyref_int[i] = r.bgyref[i];
            }
        }
        if (r.dispcnt & (1u << 12)) {
            if (reset || (r.obj_mosaic_y == r.obj_mosaic_size[1])) {
                r.obj_mosaic_y = 0;
                r.obj_mosaic_latch = true;
            } else {
                r.obj_mosaic_y = u8((r.obj_mosaic_y + 1) & 0xF);
                r.obj_mosaic_latch = false;
            }
        }
        if (r.obj_mosaic_latch) r.obj_mosaic_line = reset ? 0u : u32(vcount_ + 1);
    }
}

void Native2D::on_post_draw(bool reset) {
    for (Regs& r : regs_) {
        if (!r.enabled) continue;
        if (reset) {
            r.bg_mosaic_ymax = r.bg_mosaic_size[1];
            r.bg_mosaic_y = 0;
            r.bg_mosaic_latch = true;
        } else if (r.bg_mosaic_y == r.bg_mosaic_ymax) {
            r.bg_mosaic_ymax = r.bg_mosaic_size[1];
            r.bg_mosaic_y = 0;
            r.bg_mosaic_latch = true;
        } else {
            r.bg_mosaic_y = u8((r.bg_mosaic_y + 1) & 0xF);
            r.bg_mosaic_latch = false;
        }
        for (int i = 0; i < 2; i++) {
            if (!(r.layer_enable & (4u << i))) continue;
            if (reset) {
                r.bgxref[i] = r.bgxref_reload[i];
                r.bgyref[i] = r.bgyref_reload[i];
            } else {
                r.bgxref[i] += r.bgrotb[i];
                r.bgyref[i] += r.bgrotd[i];
            }
        }
    }
}

void Native2D::on_write_master(u32 eng, u32 addr, u32 size, u32 val) {
    u16& m = regs_[eng & 1].master;
    if (size == 1) {
        if (addr & 1) m = u16((m & 0x00FFu) | ((val & 0xC0u) << 8));
        else m = u16((m & 0xFF00u) | (val & 0x1Fu));
    } else {
        m = u16(val & 0xC01Fu);
    }
}

void Native2D::on_write2d(u32 eng, u32 addr, u32 size, u32 val) {
    Regs& r = regs_[eng & 1];
    const u32 off = addr & 0xFFFu;
    if (size == 4) {
        switch (off) {
        case 0x000:
            r.dispcnt = val;
            if (eng) r.dispcnt &= 0xC0B1FFF7u;
            return;
        case 0x028:
            if (!r.enabled) return;
            if (val & 0x08000000u) val |= 0xF0000000u;
            r.bgxref[0] = r.bgxref_reload[0] = s32(val);
            return;
        case 0x02C:
            if (!r.enabled) return;
            if (val & 0x08000000u) val |= 0xF0000000u;
            r.bgyref[0] = r.bgyref_reload[0] = s32(val);
            return;
        case 0x038:
            if (!r.enabled) return;
            if (val & 0x08000000u) val |= 0xF0000000u;
            r.bgxref[1] = r.bgxref_reload[1] = s32(val);
            return;
        case 0x03C:
            if (!r.enabled) return;
            if (val & 0x08000000u) val |= 0xF0000000u;
            r.bgyref[1] = r.bgyref_reload[1] = s32(val);
            return;
        }
        return;
    }
    if (size == 1) {
        switch (off) {
        case 0x000: r.dispcnt = (r.dispcnt & 0xFFFFFF00u) | (val & 0xFFu); if (eng) r.dispcnt &= 0xC0B1FFF7u; return;
        case 0x001: r.dispcnt = (r.dispcnt & 0xFFFF00FFu) | ((val & 0xFFu) << 8); if (eng) r.dispcnt &= 0xC0B1FFF7u; return;
        case 0x002: r.dispcnt = (r.dispcnt & 0xFF00FFFFu) | ((val & 0xFFu) << 16); if (eng) r.dispcnt &= 0xC0B1FFF7u; return;
        case 0x003: r.dispcnt = (r.dispcnt & 0x00FFFFFFu) | ((val & 0xFFu) << 24); if (eng) r.dispcnt &= 0xC0B1FFF7u; return;
        }
        if (!r.enabled) return;
        switch (off) {
        case 0x008: case 0x00A: case 0x00C: case 0x00E:
            r.bgcnt[(off - 0x008) >> 1] = u16((r.bgcnt[(off - 0x008) >> 1] & 0xFF00u) | (val & 0xFFu)); return;
        case 0x009: case 0x00B: case 0x00D: case 0x00F:
            r.bgcnt[(off - 0x009) >> 1] = u16((r.bgcnt[(off - 0x009) >> 1] & 0x00FFu) | ((val & 0xFFu) << 8)); return;
        case 0x010: case 0x014: case 0x018: case 0x01C:
            r.bgx[(off - 0x010) >> 2] = u16((r.bgx[(off - 0x010) >> 2] & 0xFF00u) | (val & 0xFFu)); return;
        case 0x011: case 0x015: case 0x019: case 0x01D:
            r.bgx[(off - 0x011) >> 2] = u16((r.bgx[(off - 0x011) >> 2] & 0x00FFu) | ((val & 0xFFu) << 8)); return;
        case 0x012: case 0x016: case 0x01A: case 0x01E:
            r.bgy[(off - 0x012) >> 2] = u16((r.bgy[(off - 0x012) >> 2] & 0xFF00u) | (val & 0xFFu)); return;
        case 0x013: case 0x017: case 0x01B: case 0x01F:
            r.bgy[(off - 0x013) >> 2] = u16((r.bgy[(off - 0x013) >> 2] & 0x00FFu) | ((val & 0xFFu) << 8)); return;
        case 0x040: r.win0[1] = u8(val); return;
        case 0x041: r.win0[0] = u8(val); return;
        case 0x042: r.win1[1] = u8(val); return;
        case 0x043: r.win1[0] = u8(val); return;
        case 0x044: r.win0[3] = u8(val); return;
        case 0x045: r.win0[2] = u8(val); return;
        case 0x046: r.win1[3] = u8(val); return;
        case 0x047: r.win1[2] = u8(val); return;
        case 0x048: case 0x049: case 0x04A: case 0x04B: r.wincnt[off - 0x048] = u8(val); return;
        case 0x04C: r.bg_mosaic_size[0] = u8(val & 0xF); r.bg_mosaic_size[1] = u8((val >> 4) & 0xF); return;
        case 0x04D: r.obj_mosaic_size[0] = u8(val & 0xF); r.obj_mosaic_size[1] = u8((val >> 4) & 0xF); return;
        case 0x050: r.blendcnt = u16((r.blendcnt & 0x3F00u) | (val & 0xFFu)); return;
        case 0x051: r.blendcnt = u16((r.blendcnt & 0x00FFu) | ((val & 0xFFu) << 8)); return;
        case 0x052:
            r.blendalpha = u16((r.blendalpha & 0x1F00u) | (val & 0x1Fu));
            r.eva = u8(std::min<u32>(val & 0x1Fu, 16u));
            return;
        case 0x053:
            r.blendalpha = u16((r.blendalpha & 0x001Fu) | ((val & 0x1Fu) << 8));
            r.evb = u8(std::min<u32>(val & 0x1Fu, 16u));
            return;
        case 0x054: r.evy = u8(std::min<u32>(val & 0x1Fu, 16u)); return;
        }
        return;
    }
    // size == 2
    switch (off) {
    case 0x000: r.dispcnt = (r.dispcnt & 0xFFFF0000u) | (val & 0xFFFFu); if (eng) r.dispcnt &= 0xC0B1FFF7u; return;
    case 0x002: r.dispcnt = (r.dispcnt & 0x0000FFFFu) | (val << 16); if (eng) r.dispcnt &= 0xC0B1FFF7u; return;
    }
    if (!r.enabled) return;
    switch (off) {
    case 0x008: case 0x00A: case 0x00C: case 0x00E: r.bgcnt[(off - 0x008) >> 1] = u16(val); return;
    case 0x010: case 0x014: case 0x018: case 0x01C: r.bgx[(off - 0x010) >> 2] = u16(val); return;
    case 0x012: case 0x016: case 0x01A: case 0x01E: r.bgy[(off - 0x012) >> 2] = u16(val); return;
    case 0x020: r.bgrota[0] = melonDS::s16(val); return;
    case 0x022: r.bgrotb[0] = melonDS::s16(val); return;
    case 0x024: r.bgrotc[0] = melonDS::s16(val); return;
    case 0x026: r.bgrotd[0] = melonDS::s16(val); return;
    case 0x028: r.bgxref[0] = r.bgxref_reload[0] = s32((u32(r.bgxref[0]) & 0xFFFF0000u) | (val & 0xFFFFu)); return;
    case 0x02A: {
        u32 v = val & 0xFFFFu;
        if (v & 0x0800u) v |= 0xF000u;
        r.bgxref[0] = r.bgxref_reload[0] = s32((u32(r.bgxref[0]) & 0xFFFFu) | (v << 16));
        return;
    }
    case 0x02C: r.bgyref[0] = r.bgyref_reload[0] = s32((u32(r.bgyref[0]) & 0xFFFF0000u) | (val & 0xFFFFu)); return;
    case 0x02E: {
        u32 v = val & 0xFFFFu;
        if (v & 0x0800u) v |= 0xF000u;
        r.bgyref[0] = r.bgyref_reload[0] = s32((u32(r.bgyref[0]) & 0xFFFFu) | (v << 16));
        return;
    }
    case 0x030: r.bgrota[1] = melonDS::s16(val); return;
    case 0x032: r.bgrotb[1] = melonDS::s16(val); return;
    case 0x034: r.bgrotc[1] = melonDS::s16(val); return;
    case 0x036: r.bgrotd[1] = melonDS::s16(val); return;
    case 0x038: r.bgxref[1] = r.bgxref_reload[1] = s32((u32(r.bgxref[1]) & 0xFFFF0000u) | (val & 0xFFFFu)); return;
    case 0x03A: {
        u32 v = val & 0xFFFFu;
        if (v & 0x0800u) v |= 0xF000u;
        r.bgxref[1] = r.bgxref_reload[1] = s32((u32(r.bgxref[1]) & 0xFFFFu) | (v << 16));
        return;
    }
    case 0x03C: r.bgyref[1] = r.bgyref_reload[1] = s32((u32(r.bgyref[1]) & 0xFFFF0000u) | (val & 0xFFFFu)); return;
    case 0x03E: {
        u32 v = val & 0xFFFFu;
        if (v & 0x0800u) v |= 0xF000u;
        r.bgyref[1] = r.bgyref_reload[1] = s32((u32(r.bgyref[1]) & 0xFFFFu) | (v << 16));
        return;
    }
    case 0x040: r.win0[1] = u8(val); r.win0[0] = u8(val >> 8); return;
    case 0x042: r.win1[1] = u8(val); r.win1[0] = u8(val >> 8); return;
    case 0x044: r.win0[3] = u8(val); r.win0[2] = u8(val >> 8); return;
    case 0x046: r.win1[3] = u8(val); r.win1[2] = u8(val >> 8); return;
    case 0x048: r.wincnt[0] = u8(val); r.wincnt[1] = u8(val >> 8); return;
    case 0x04A: r.wincnt[2] = u8(val); r.wincnt[3] = u8(val >> 8); return;
    case 0x04C:
        r.bg_mosaic_size[0] = u8(val & 0xF);
        r.bg_mosaic_size[1] = u8((val >> 4) & 0xF);
        r.obj_mosaic_size[0] = u8((val >> 8) & 0xF);
        r.obj_mosaic_size[1] = u8((val >> 12) & 0xF);
        return;
    case 0x050: r.blendcnt = u16(val & 0x3FFFu); return;
    case 0x052:
        r.blendalpha = u16(val & 0x1F1Fu);
        r.eva = u8(std::min<u32>(val & 0x1Fu, 16u));
        r.evb = u8(std::min<u32>((val >> 8) & 0x1Fu, 16u));
        return;
    case 0x054: r.evy = u8(std::min<u32>(val & 0x1Fu, 16u)); return;
    }
}

void Native2D::note(const char* what) {
    if (!unsupported_.empty()) return;
    unsupported_ = what;
    log("native 2D renderer: %s is not supported\n", what);
}

void Native2D::check_line(const Line& l) {
    for (int eng = 0; eng < 2; eng++) {
        const Engine& e = l.e[eng];
        if (!e.enabled || e.forced_blank) continue;
        if (e.dispcnt & 0x7) note("a BG mode other than 0");
        if (eng == 0 && (e.dispcnt & 0x8) && (e.layer_enable & 1)) note("the 3D layer");
        const u32 mode = (e.dispcnt >> 16) & (eng ? 1 : 3);
        if (mode >= 2) note("VRAM or FIFO display");
        for (int bg = 0; bg < 4; bg++)
            if ((e.layer_enable & (1 << bg)) && (e.bgcnt[bg] & 0x40) && e.bg_mosaic_x > 0)
                note("BG mosaic");
    }
    if (gpu_.CaptureEnable) note("display capture");
}

void Native2D::DrawScanline(u32 line) {
    if (line >= 192) return;
    Line& l = lines_[line];
    for (int eng = 0; eng < 2; eng++) {
        const Regs& r = regs_[eng];
        Engine& e = l.e[eng];
        e.enabled = r.enabled;
        e.forced_blank = r.forced_blank;
        e.layer_enable = r.layer_enable;
        e.dispcnt = r.dispcnt;
        for (int i = 0; i < 4; i++) {
            e.bgcnt[i] = r.bgcnt[i];
            e.bgx[i] = r.bgx[i];
            e.bgy[i] = r.bgy[i];
        }
        e.blendcnt = r.blendcnt;
        e.eva = r.eva;
        e.evb = r.evb;
        e.evy = r.evy;
        e.master = r.master;
        std::memcpy(e.win0, r.win0, 4);
        std::memcpy(e.win1, r.win1, 4);
        std::memcpy(e.wincnt, r.wincnt, 4);
        e.win0v = r.win0_active & 1;
        e.win1v = r.win1_active & 1;
        e.bg_mosaic_x = r.bg_mosaic_size[0];
    }
    l.swap = screen_swap_;
    l.screens_on = screens_on_;
    l.vcount = gpu_.VCount;  // VCOUNT/DISPSTAT remain melonDS's (VCountOverride applies after start_scanline tap)
    check_line(l);
    if (line == 0) bg_next_ = 0;
    bg_due_ = int(line) + 1;
}

void Native2D::DrawSprites(u32 line) {
    if (line >= 192) return;
    for (int eng = 0; eng < 2; eng++) {
        const Regs& r = regs_[eng];
        ObjState& s = obj_state_[size_t(eng)][line];
        s.enabled = r.enabled;
        s.obj_enable = r.obj_enable;
        s.dispcnt = r.dispcnt;
        s.obj_mosaic_line = r.obj_mosaic_line;
        s.obj_mosaic_x_size = r.obj_mosaic_size[0];
    }
    if (line == 0) obj_next_ = 0;
    obj_due_ = int(line) + 1;
}

void Native2D::reset_vram_map() {
    std::memset(vram_cnt_, 0, sizeof vram_cnt_);
    map_lcdc_ = 0;
    std::memset(map_abg_, 0, sizeof map_abg_);
    std::memset(map_aobj_, 0, sizeof map_aobj_);
    std::memset(map_bbg_, 0, sizeof map_bbg_);
    std::memset(map_bobj_, 0, sizeof map_bobj_);
    std::memset(ptr_abg_, 0, sizeof ptr_abg_);
    std::memset(ptr_aobj_, 0, sizeof ptr_aobj_);
    std::memset(ptr_bbg_, 0, sizeof ptr_bbg_);
    std::memset(ptr_bobj_, 0, sizeof ptr_bobj_);
    std::memset(map_abg_extpal_, 0, sizeof map_abg_extpal_);
    std::memset(map_bbg_extpal_, 0, sizeof map_bbg_extpal_);
    map_aobj_extpal_ = 0;
    map_bobj_extpal_ = 0;
    map_arm7_[0] = map_arm7_[1] = 0;
}

Native2D::u8* Native2D::unique_bank_ptr(u32 mask, u32 offset) {
    if (!mask || (mask & (mask - 1))) return nullptr;
    const unsigned bank = unsigned(std::countr_zero(mask));
    return &vram_[bank][offset & kVramMask[bank]];
}

void Native2D::on_map_vram(u32 bank, u8 cnt) {
    if (bank >= 9) return;
    static constexpr u8 kMask[9] = {0x9B, 0x9B, 0x9F, 0x9F, 0x87, 0x9F, 0x9F, 0x83, 0x83};
    cnt &= kMask[bank];
    const u8 oldcnt = vram_cnt_[bank];
    vram_cnt_[bank] = cnt;
    if (oldcnt == cnt) return;

    const u32 bankmask = 1u << bank;
    auto unmap_range = [&](u32* map, u8** ptr, u32 base, u32 n) {
        for (u32 i = 0; i < n; i++) {
            map[base + i] &= ~bankmask;
            if (ptr) ptr[base + i] = unique_bank_ptr(map[base + i], (base + i) << 14);
        }
    };
    auto map_range = [&](u32* map, u8** ptr, u32 base, u32 n) {
        for (u32 i = 0; i < n; i++) {
            map[base + i] |= bankmask;
            if (ptr) ptr[base + i] = unique_bank_ptr(map[base + i], (base + i) << 14);
        }
    };
    auto update_slot = [&](u32* map, u8** ptr, u32 slot, bool add) {
        if (add) map[slot] |= bankmask;
        else map[slot] &= ~bankmask;
        ptr[slot] = unique_bank_ptr(map[slot], slot << 14);
    };

    if (bank <= 1) {  // A, B
        const u8 oldofs = (oldcnt >> 3) & 3u, ofs = (cnt >> 3) & 3u;
        if (oldcnt & 0x80) {
            switch (oldcnt & 3u) {
            case 0: map_lcdc_ &= ~bankmask; break;
            case 1: unmap_range(map_abg_, ptr_abg_, u32(oldofs) << 3, 8); break;
            case 2: unmap_range(map_aobj_, ptr_aobj_, u32(oldofs & 1u) << 3, 8); break;
            }
        }
        if (cnt & 0x80) {
            switch (cnt & 3u) {
            case 0: map_lcdc_ |= bankmask; break;
            case 1: map_range(map_abg_, ptr_abg_, u32(ofs) << 3, 8); break;
            case 2: map_range(map_aobj_, ptr_aobj_, u32(ofs & 1u) << 3, 8); break;
            }
        }
    } else if (bank <= 3) {  // C, D
        const u8 oldofs = (oldcnt >> 3) & 7u, ofs = (cnt >> 3) & 7u;
        if (oldcnt & 0x80) {
            switch (oldcnt & 7u) {
            case 0: map_lcdc_ &= ~bankmask; break;
            case 1: unmap_range(map_abg_, ptr_abg_, u32(oldofs) << 3, 8); break;
            case 2: map_arm7_[oldofs & 1u] &= ~bankmask; break;
            case 4:
                if (bank == 2) unmap_range(map_bbg_, ptr_bbg_, 0, 8);
                else unmap_range(map_bobj_, ptr_bobj_, 0, 8);
                break;
            }
        }
        if (cnt & 0x80) {
            switch (cnt & 7u) {
            case 0: map_lcdc_ |= bankmask; break;
            case 1: map_range(map_abg_, ptr_abg_, u32(ofs) << 3, 8); break;
            case 2: map_arm7_[ofs & 1u] |= bankmask; break;
            case 4:
                if (bank == 2) map_range(map_bbg_, ptr_bbg_, 0, 8);
                else map_range(map_bobj_, ptr_bobj_, 0, 8);
                break;
            }
        }
    } else if (bank == 4) {  // E
        if (oldcnt & 0x80) {
            switch (oldcnt & 7u) {
            case 0: map_lcdc_ &= ~bankmask; break;
            case 1: unmap_range(map_abg_, ptr_abg_, 0, 4); break;
            case 2: unmap_range(map_aobj_, ptr_aobj_, 0, 4); break;
            case 4: unmap_range(map_abg_extpal_, nullptr, 0, 4); break;
            }
        }
        if (cnt & 0x80) {
            switch (cnt & 7u) {
            case 0: map_lcdc_ |= bankmask; break;
            case 1: map_range(map_abg_, ptr_abg_, 0, 4); break;
            case 2: map_range(map_aobj_, ptr_aobj_, 0, 4); break;
            case 4: map_range(map_abg_extpal_, nullptr, 0, 4); break;
            }
        }
    } else if (bank <= 6) {  // F, G
        const u8 oldofs = (oldcnt >> 3) & 7u, ofs = (cnt >> 3) & 7u;
        if (oldcnt & 0x80) {
            switch (oldcnt & 7u) {
            case 0: map_lcdc_ &= ~bankmask; break;
            case 1: {
                const u32 base = (oldofs & 1u) + ((oldofs & 2u) << 1);
                update_slot(map_abg_, ptr_abg_, base, false);
                update_slot(map_abg_, ptr_abg_, base + 2, false);
                break;
            }
            case 2: {
                const u32 base = (oldofs & 1u) + ((oldofs & 2u) << 1);
                update_slot(map_aobj_, ptr_aobj_, base, false);
                update_slot(map_aobj_, ptr_aobj_, base + 2, false);
                break;
            }
            case 4:
                map_abg_extpal_[(oldofs & 1u) << 1] &= ~bankmask;
                map_abg_extpal_[((oldofs & 1u) << 1) + 1] &= ~bankmask;
                break;
            case 5: map_aobj_extpal_ &= ~bankmask; break;
            }
        }
        if (cnt & 0x80) {
            switch (cnt & 7u) {
            case 0: map_lcdc_ |= bankmask; break;
            case 1: {
                const u32 base = (ofs & 1u) + ((ofs & 2u) << 1);
                update_slot(map_abg_, ptr_abg_, base, true);
                update_slot(map_abg_, ptr_abg_, base + 2, true);
                break;
            }
            case 2: {
                const u32 base = (ofs & 1u) + ((ofs & 2u) << 1);
                update_slot(map_aobj_, ptr_aobj_, base, true);
                update_slot(map_aobj_, ptr_aobj_, base + 2, true);
                break;
            }
            case 4:
                map_abg_extpal_[(ofs & 1u) << 1] |= bankmask;
                map_abg_extpal_[((ofs & 1u) << 1) + 1] |= bankmask;
                break;
            case 5: map_aobj_extpal_ |= bankmask; break;
            }
        }
    } else if (bank == 7) {  // H
        if (oldcnt & 0x80) {
            switch (oldcnt & 3u) {
            case 0: map_lcdc_ &= ~bankmask; break;
            case 1:
                for (u32 i : {0u, 1u, 4u, 5u}) update_slot(map_bbg_, ptr_bbg_, i, false);
                break;
            case 2: unmap_range(map_bbg_extpal_, nullptr, 0, 4); break;
            }
        }
        if (cnt & 0x80) {
            switch (cnt & 3u) {
            case 0: map_lcdc_ |= bankmask; break;
            case 1:
                for (u32 i : {0u, 1u, 4u, 5u}) update_slot(map_bbg_, ptr_bbg_, i, true);
                break;
            case 2: map_range(map_bbg_extpal_, nullptr, 0, 4); break;
            }
        }
    } else {  // I
        if (oldcnt & 0x80) {
            switch (oldcnt & 3u) {
            case 0: map_lcdc_ &= ~bankmask; break;
            case 1:
                for (u32 i : {2u, 3u, 6u, 7u}) update_slot(map_bbg_, ptr_bbg_, i, false);
                break;
            case 2: unmap_range(map_bobj_, ptr_bobj_, 0, 8); break;
            case 3: map_bobj_extpal_ &= ~bankmask; break;
            }
        }
        if (cnt & 0x80) {
            switch (cnt & 3u) {
            case 0: map_lcdc_ |= bankmask; break;
            case 1:
                for (u32 i : {2u, 3u, 6u, 7u}) update_slot(map_bbg_, ptr_bbg_, i, true);
                break;
            case 2: map_range(map_bobj_, ptr_bobj_, 0, 8); break;
            case 3: map_bobj_extpal_ |= bankmask; break;
            }
        }
    }
}

void Native2D::on_write_palette(u32 addr, u32 size, u32 val) {
    addr &= 0x7FFu;
    if (size == 4) std::memcpy(&palette_[addr], &val, 4);
    else if (size == 2) {
        const u16 v = u16(val);
        std::memcpy(&palette_[addr], &v, 2);
    }
}

void Native2D::on_write_oam(u32 addr, u32 size, u32 val) {
    addr &= 0x7FFu;
    if (size == 4) std::memcpy(&oam_[addr], &val, 4);
    else if (size == 2) {
        const u16 v = u16(val);
        std::memcpy(&oam_[addr], &v, 2);
    }
}

void Native2D::on_write_vram(u32 region, u32 addr, u32 size, u32 val) {
    auto write_bank = [&](u32 b) {
        u8* dst = &vram_[b][addr & kVramMask[b]];
        if (size == 4) std::memcpy(dst, &val, 4);
        else if (size == 2) {
            const u16 v = u16(val);
            std::memcpy(dst, &v, 2);
        } else {
            *dst = u8(val);
        }
    };
    u32 mask = 0;
    switch (region) {
    case 0: mask = map_abg_[(addr >> 14) & 0x1Fu] & 0x7Fu; break;   // ABG: A..G
    case 1: mask = map_bbg_[(addr >> 14) & 0x7u] & 0x184u; break;   // BBG: C, H, I
    case 2: mask = map_aobj_[(addr >> 14) & 0xFu] & 0x73u; break;   // AOBJ: A, B, E, F, G
    case 3: mask = map_bobj_[(addr >> 14) & 0x7u] & 0x108u; break;  // BOBJ: D, I
    case 4: {                                                       // LCDC: bank encoded in bits 17..20
        const u32 bank = (addr >> 17) & 0xFu;
        if (bank < 9 && (map_lcdc_ & (1u << bank))) write_bank(bank);
        return;
    }
    case 5: mask = map_arm7_[(addr >> 17) & 1u] & 0xCu; break;  // ARM7: C, D
    }
    while (mask) {
        const u32 b = u32(std::countr_zero(mask));
        mask &= mask - 1;
        write_bank(b);
    }
}

template <typename T>
T Native2D::read_vram(const u32* map, u8* const* ptr, u32 slot_mask, u32 addr) const {
    const u32 slot = (addr >> 14) & slot_mask;
    if (const u8* p = ptr[slot]) {
        T val;
        std::memcpy(&val, &p[addr & 0x3FFFu], sizeof(T));
        return val;
    }
    u32 mask = map[slot];
    if (!mask) return 0;
    T ret = 0;
    while (mask) {
        const u32 b = u32(std::countr_zero(mask));
        mask &= mask - 1;
        T v;
        std::memcpy(&v, &vram_[b][addr & kVramMask[b]], sizeof(T));
        ret |= v;
    }
    return ret;
}

Native2D::u16 Native2D::read_bg_extpal(int eng, u32 slot, u32 pal, u32 idx) const {
    const u32 addr = (slot << 13) | (pal << 9) | (idx << 1);
    if (eng) {
        if (map_bbg_extpal_[slot & 3u] & (1u << 7)) {
            u16 v;
            std::memcpy(&v, &vram_h_[addr & 0x7FFFu], 2);
            return v;
        }
        return 0;
    }
    const u32 mask = map_abg_extpal_[slot & 3u];
    u16 ret = 0;
    if (mask & (1u << 4)) { u16 v; std::memcpy(&v, &vram_e_[addr & 0x7FFFu], 2); ret |= v; }
    if (mask & (1u << 5)) { u16 v; std::memcpy(&v, &vram_f_[addr & 0x3FFFu], 2); ret |= v; }
    if (mask & (1u << 6)) { u16 v; std::memcpy(&v, &vram_g_[addr & 0x3FFFu], 2); ret |= v; }
    return ret;
}

Native2D::u16 Native2D::read_obj_extpal(int eng, u32 idx) const {
    const u32 addr = (idx & 0xFFFu) << 1;
    if (eng) {
        if (map_bobj_extpal_ & (1u << 8)) {
            u16 v;
            std::memcpy(&v, &vram_i_[addr & 0x1FFFu], 2);
            return v;
        }
        return 0;
    }
    const u32 mask = map_aobj_extpal_;
    u16 ret = 0;
    if (mask & (1u << 5)) { u16 v; std::memcpy(&v, &vram_f_[addr & 0x1FFFu], 2); ret |= v; }
    if (mask & (1u << 6)) { u16 v; std::memcpy(&v, &vram_g_[addr & 0x1FFFu], 2); ret |= v; }
    return ret;
}

void Native2D::flush() {
    if (flushing_ || (obj_next_ >= obj_due_ && bg_next_ >= bg_due_)) return;
    flushing_ = true;
    if (skip_draw_) {
        obj_next_ = obj_due_;
        for (; bg_next_ < bg_due_; bg_next_++) advance_windows(lines_[size_t(bg_next_)]);
        flushing_ = false;
        return;
    }
    static const bool prof = std::getenv("NTR_PROF_SPLIT") != nullptr;
    const auto t0 = prof ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    for (; obj_next_ < obj_due_; obj_next_++)
        for (int eng = 0; eng < 2; eng++) {
            const ObjState& st = obj_state_[size_t(eng)][size_t(obj_next_)];
            ObjLine& out = obj_lines_[size_t(eng)][size_t(obj_next_)];
            // A disabled engine does not update its sprite buffer: the line before is used again (as melonDS).
            if (!st.enabled) out = obj_lines_[size_t(eng)][size_t(obj_next_ ? obj_next_ - 1 : 191)];
            else {
                out.obj_window.fill(0);  // clear OBJ window for this line (melonDS clears OBJWindow in DrawSprites)
                draw_sprites(eng, obj_next_, st, out);
            }
            // Apply X mosaic after all sprites for this line are drawn (melonDS ApplySpriteMosaicX)
            apply_sprite_mosaic_x(st.obj_mosaic_x_size, out);
        }
    const auto t1 = prof ? std::chrono::steady_clock::now() : t0;
    for (; bg_next_ < bg_due_; bg_next_++) draw_line(bg_next_);
    if (prof) {
        static double objs = 0, bgs = 0;
        static int flushes = 0, frames = 0;
        const auto t2 = std::chrono::steady_clock::now();
        objs += std::chrono::duration<double, std::milli>(t1 - t0).count();
        bgs += std::chrono::duration<double, std::milli>(t2 - t1).count();
        flushes++;
        if (bg_next_ == 192 && ++frames == 300) {
            log("native 2D: %.3f ms/frame sprites + VRAM sync, %.3f ms/frame BGs + composite, %.1f flushes/frame\n",
                objs / 300, bgs / 300, flushes / 300.0);
            objs = bgs = 0;
            flushes = frames = 0;
        }
    }
    flushing_ = false;
}

bool Native2D::GetFramebuffers(void** top, void** bottom) {
    const int front = back_buffer_ ^ 1;
    *top = fb_[front][0];
    *bottom = fb_[front][1];
    return true;
}

// ---- sprites (melonDS SoftRenderer2D::DrawSprites / DrawSprite_Normal / DrawSpritePixel) ----

// Affine (rotated/scaled) sprite drawing, matching melonDS SoftRenderer2D::DrawSprite_Rotscale.
void Native2D::draw_sprite_affine(int eng, int line, int num, const u16* a, const ObjState& st,
                                  ObjLine& out, s32 width, s32 height, s32 boundw, s32 boundh,
                                  s32 xpos, s32 ypos) {
    const u16* oam = reinterpret_cast<const u16*>(&oam_[eng ? 0x400 : 0]);
    const u32* obj_map = eng ? map_bobj_ : map_aobj_;
    u8* const* obj_ptr = eng ? ptr_bobj_ : ptr_aobj_;
    const u32 obj_slot_mask = eng ? 0x7u : 0xFu;
    const u32 objmask = eng ? 0x1FFFFu : 0x3FFFFu;

    // Affine parameter index from OAM attribute 1 bits 9-13 (5 bits = 0-31)
    const u32 affine_idx = (a[1] >> 9) & 0x1Fu;
    // Affine parameters are at OAM[affine_idx * 16 + 3] (each param set is 16 halfwords)
    const u16* rotparams = &oam[affine_idx * 16 + 3];

    u32 pixelattr = ((a[2] & 0x0C00u) << 6) | kObjIsSprite | kObjIsOpaque;
    const u32 tilenum = a[2] & 0x03FF;
    const u32 spritemode = (a[0] >> 10) & 3;

    // Affine sprite mode checks (match normal sprite path)
    if (spritemode == 2) {
        // OBJ window affine sprite: write to obj_window buffer (melonDS DrawSprite_Rotscale<true>)
        draw_sprite_affine_obj_window(eng, line, num, a, st, out, width, height, boundw, boundh, xpos, ypos);
        return;
    }
    if (spritemode == 3) {
        // Bitmap affine sprite (mode 3): 16-bit color with alpha (melonDS GPU2D_Soft.cpp:1196-1248)
        draw_sprite_affine_bitmap(eng, line, num, a, st, out, width, height, boundw, boundh, xpos, ypos);
        return;
    }

    // Y mosaic: adjust ypos using the latched mosaic line (melonDS GPU2D_Soft.cpp:1096-1106, 1164-1168)
    // Sprite mosaic does not apply to OBJ-window sprites (mode 2, handled above).
    bool mosaic_y = (a[0] & (1 << 12)) != 0;
    s32 ypos_line;
    if (mosaic_y) {
        // ypos = (OBJMosaicLine - sprite_ypos) & 0xFF, clamped to boundh
        s32 mosaic_ypos = s32((st.obj_mosaic_line - u32(ypos)) & 0xFF);
        if (mosaic_ypos >= boundh) mosaic_ypos = 0;
        ypos_line = mosaic_ypos;
    } else {
        ypos_line = (line - ypos) & 0xFF;
    }

    // Set mosaic flag in pixelattr for X mosaic pass (melonDS GPU2D_Soft.cpp:1167, 1340)
    if (mosaic_y) pixelattr |= kObjMosaic;

    // Affine parameters: PA, PB, PC, PD at offsets 0, 4, 8, 12
    const s16 rotA = s16(rotparams[0]);
    const s16 rotB = s16(rotparams[4]);
    const s16 rotC = s16(rotparams[8]);
    const s16 rotD = s16(rotparams[12]);

    // Center of the bounding box — computed BEFORE clipping, matching melonDS GPU2D_Soft.cpp:1161-1162
    const s32 centerX = boundw >> 1;
    const s32 centerY = boundh >> 1;

    // X clipping against screen edges
    u32 xoff = 0;
    s32 xpos_clipped = xpos;
    u32 boundw_clipped = boundw;
    if (xpos >= 0) {
        if (u32(xpos) + u32(boundw) > 256) boundw_clipped = 256 - u32(xpos);
    } else {
        xoff = u32(-xpos);
        xpos_clipped = 0;
    }

    // Initial rotated coordinates (fixed-point 8.8)
    s32 rotX = ((s32(xoff) - centerX) * rotA) + ((ypos_line - centerY) * rotB) + (width << 7);
    s32 rotY = ((s32(xoff) - centerX) * rotC) + ((ypos_line - centerY) * rotD) + (height << 7);

    const s32 width_fp = width << 8;
    const s32 height_fp = height << 8;

    // VRAM base address for this sprite
    u32 pixelsaddr = tilenum;
    u32 ytilefactor;
    if (st.dispcnt & (1u << 4)) {  // 1D mapping
        pixelsaddr <<= ((st.dispcnt >> 20) & 3);
        ytilefactor = (width_fp >> 11) << ((a[0] & 0x2000) ? 1 : 0);
    } else {  // 2D mapping
        ytilefactor = 0x20;
    }

    ytilefactor <<= 5;
    pixelsaddr <<= 5;

    // Palette attributes
    if (spritemode == 1) pixelattr |= 0x80000000u;  // semi-transparent
    else                 pixelattr |= 0x10000000u;  // opaque

    if (a[0] & (1u << 13)) {  // 256-color mode
        if (!(st.dispcnt & (1u << 31))) pixelattr |= kObjStandardPal;
        else pixelattr |= (a[2] & 0xF000u) >> 4;

        for (; xoff < boundw_clipped;) {
            if ((u32(rotX) < u32(width_fp)) && (u32(rotY) < u32(height_fp))) {
                // Sample from VRAM: ((rotY>>11)*ytilefactor) + ((rotY&0x700)>>5) + ((rotX>>11)*64) + ((rotX&0x700)>>8)
                const u32 addr = pixelsaddr +
                                 ((rotY >> 11) * ytilefactor) +
                                 ((rotY & 0x700) >> 5) +
                                 ((rotX >> 11) * 64) +
                                 ((rotX & 0x700) >> 8);
                const u8 color = read_vram<u8>(obj_map, obj_ptr, obj_slot_mask, addr & objmask);
                const u32 final_color = color ? color : -1;
                // DrawSpritePixel equivalent
                u32& old = out.px[xpos_clipped];
                const bool old_opaque = old & kObjIsOpaque;
                const bool new_opaque = final_color != u32(-1);
                const bool prio = (pixelattr & kObjBGPrioMask) < (old & kObjBGPrioMask);
                if (new_opaque && (!old_opaque || prio)) {
                    old = final_color | pixelattr;
                } else if (!new_opaque && !old_opaque) {
                    old &= ~(kObjMosaic | kObjBGPrioMask);
                    old |= pixelattr & (kObjIsSprite | kObjMosaic | kObjBGPrioMask);
                }
            }
            rotX += rotA;
            rotY += rotC;
            xoff++;
            xpos_clipped++;
        }
    } else {  // 16-color mode
        pixelattr |= kObjStandardPal | ((a[2] & 0xF000u) >> 8);

        for (; xoff < boundw_clipped;) {
            if ((u32(rotX) < u32(width_fp)) && (u32(rotY) < u32(height_fp))) {
                // Sample from VRAM: ((rotY>>11)*ytilefactor) + ((rotY&0x700)>>6) + ((rotX>>11)*32) + ((rotX&0x700)>>9)
                const u32 addr = pixelsaddr +
                                 ((rotY >> 11) * ytilefactor) +
                                 ((rotY & 0x700) >> 6) +
                                 ((rotX >> 11) * 32) +
                                 ((rotX & 0x700) >> 9);
                u8 color = read_vram<u8>(obj_map, obj_ptr, obj_slot_mask, addr & objmask);
                if (rotX & 0x100) color >>= 4;
                else color &= 0x0F;
                const u32 final_color = color ? color : -1;
                // DrawSpritePixel equivalent
                u32& old = out.px[xpos_clipped];
                const bool old_opaque = old & kObjIsOpaque;
                const bool new_opaque = final_color != u32(-1);
                const bool prio = (pixelattr & kObjBGPrioMask) < (old & kObjBGPrioMask);
                if (new_opaque && (!old_opaque || prio)) {
                    old = final_color | pixelattr;
                } else if (!new_opaque && !old_opaque) {
                    old &= ~(kObjMosaic | kObjBGPrioMask);
                    old |= pixelattr & (kObjIsSprite | kObjMosaic | kObjBGPrioMask);
                }
            }
            rotX += rotA;
            rotY += rotC;
            xoff++;
            xpos_clipped++;
        }
    }
}

// OBJ window sprite drawing (normal sprites, mode 2) - writes to obj_window buffer (melonDS DrawSprite_Normal<true>).
void Native2D::draw_sprite_obj_window(int eng, int line, int num, const u16* a, const ObjState& st,
                                      ObjLine& out, s32 width, s32 height, s32 boundw, s32 boundh,
                                      s32 xpos, s32 ypos) {
    const u16* oam = reinterpret_cast<const u16*>(&oam_[eng ? 0x400 : 0]);
    const u32* obj_map = eng ? map_bobj_ : map_aobj_;
    u8* const* obj_ptr = eng ? ptr_bobj_ : ptr_aobj_;
    const u32 obj_slot_mask = eng ? 0x7u : 0xFu;
    const u32 objmask = eng ? 0x1FFFFu : 0x3FFFFu;

    const u32 tilenum = a[2] & 0x03FF;

    // OBJ-window sprites ignore mosaic even when attribute 0 sets its bit
    // (melonDS GPU2D_Soft.cpp:1096-1106).
    ypos = s32((u32(line) - u32(ypos)) & 0xFF);

    // Vertical flip
    if (a[1] & (1 << 13)) ypos = height - 1 - ypos;

    u32 xoff, xend = u32(width);
    if (xpos >= 0) {
        xoff = 0;
        if (u32(xpos) + xend > 256) xend = 256 - u32(xpos);
    } else {
        xoff = u32(-xpos);
        xpos = 0;
    }
    const u32 wmask = u32(width) - 8;

    u32 addr = tilenum;
    if (st.dispcnt & (1 << 4)) {  // 1D mapping
        addr <<= ((st.dispcnt >> 20) & 3);
        addr += (u32(ypos >> 3) * u32(width >> 3)) << ((a[0] & 0x2000) ? 1 : 0);
    } else {
        addr += u32(ypos >> 3) * 0x20;
    }

    auto pixel = [&](int color, u32 x) {
        if (color != -1) out.obj_window[x] = 1;
    };

    if (a[0] & (1 << 13)) {  // 256 colours
        addr <<= 5;
        addr += u32(ypos & 7) << 3;
        s32 stride;
        if (a[1] & (1 << 12)) {  // horizontal flip
            addr += ((u32(width - 1) & wmask) << 3) + (u32(width - 1) & 7);
            addr -= ((xoff & wmask) << 3) + (xoff & 7);
            stride = -1;
        } else {
            addr += ((xoff & wmask) << 3) + (xoff & 7);
            stride = 1;
        }
        for (u32 x = u32(xpos); xoff < xend;) {
            const u8 c = read_vram<u8>(obj_map, obj_ptr, obj_slot_mask, addr & objmask);
            addr += u32(stride);
            pixel(c ? c : -1, x);
            xoff++;
            x++;
            if (!(xoff & 7)) addr += u32(56 * stride);
        }
    } else {  // 16 colours
        addr <<= 5;
        addr += u32(ypos & 7) << 2;
        const bool flip = a[1] & (1 << 12);
        if (flip) {
            addr += ((u32(width - 1) & wmask) << 2) + ((u32(width - 1) & 7) >> 1);
            addr -= ((xoff & wmask) << 2) + ((xoff & 7) >> 1);
        } else {
            addr += ((xoff & wmask) << 2) + ((xoff & 7) >> 1);
        }
        for (u32 x = u32(xpos); xoff < xend;) {
            const u8 byte = read_vram<u8>(obj_map, obj_ptr, obj_slot_mask, addr & objmask);
            u8 c;
            if (flip) {
                if (xoff & 1) {
                    c = byte & 0x0F;
                    addr--;
                } else {
                    c = byte >> 4;
                }
            } else {
                if (xoff & 1) {
                    c = byte >> 4;
                    addr++;
                } else {
                    c = byte & 0x0F;
                }
            }
            pixel(c ? c : -1, x);
            xoff++;
            x++;
            if (!(xoff & 7)) addr += flip ? u32(-28) : 28u;
        }
    }
}

// OBJ window sprite drawing (affine/rotated/scaled sprites, mode 2) - writes to obj_window buffer (melonDS DrawSprite_Rotscale<true>).
void Native2D::draw_sprite_affine_obj_window(int eng, int line, int num, const u16* a, const ObjState& st,
                                             ObjLine& out, s32 width, s32 height, s32 boundw, s32 boundh,
                                             s32 xpos, s32 ypos) {
    const u16* oam = reinterpret_cast<const u16*>(&oam_[eng ? 0x400 : 0]);
    const u32* obj_map = eng ? map_bobj_ : map_aobj_;
    u8* const* obj_ptr = eng ? ptr_bobj_ : ptr_aobj_;
    const u32 obj_slot_mask = eng ? 0x7u : 0xFu;
    const u32 objmask = eng ? 0x1FFFFu : 0x3FFFFu;

    // Affine parameter index from OAM attribute 1 bits 9-13 (5 bits = 0-31)
    const u32 affine_idx = (a[1] >> 9) & 0x1Fu;
    // Affine parameters are at OAM[affine_idx * 16 + 3] (each param set is 16 halfwords)
    const u16* rotparams = &oam[affine_idx * 16 + 3];

    const u32 tilenum = a[2] & 0x03FF;

    // OBJ-window sprites ignore mosaic even when attribute 0 sets its bit
    // (melonDS GPU2D_Soft.cpp:1096-1106, 1164).
    const s32 ypos_line = (line - ypos) & 0xFF;

    // Affine parameters: PA, PB, PC, PD at offsets 0, 4, 8, 12
    const s16 rotA = s16(rotparams[0]);
    const s16 rotB = s16(rotparams[4]);
    const s16 rotC = s16(rotparams[8]);
    const s16 rotD = s16(rotparams[12]);

    // Center of the bounding box — computed BEFORE clipping, matching melonDS GPU2D_Soft.cpp:1161-1162
    const s32 centerX = boundw >> 1;
    const s32 centerY = boundh >> 1;

    // X clipping against screen edges
    u32 xoff = 0;
    s32 xpos_clipped = xpos;
    u32 boundw_clipped = boundw;
    if (xpos >= 0) {
        if (u32(xpos) + u32(boundw) > 256) boundw_clipped = 256 - u32(xpos);
    } else {
        xoff = u32(-xpos);
        xpos_clipped = 0;
    }

    // Initial rotated coordinates (fixed-point 8.8)
    s32 rotX = ((s32(xoff) - centerX) * rotA) + ((ypos_line - centerY) * rotB) + (width << 7);
    s32 rotY = ((s32(xoff) - centerX) * rotC) + ((ypos_line - centerY) * rotD) + (height << 7);

    const s32 width_fp = width << 8;
    const s32 height_fp = height << 8;

    // VRAM base address for this sprite
    u32 pixelsaddr = tilenum;
    u32 ytilefactor;
    if (st.dispcnt & (1u << 4)) {  // 1D mapping
        pixelsaddr <<= ((st.dispcnt >> 20) & 3);
        ytilefactor = (width_fp >> 11) << ((a[0] & 0x2000) ? 1 : 0);
    } else {  // 2D mapping
        ytilefactor = 0x20;
    }

    ytilefactor <<= 5;
    pixelsaddr <<= 5;

    auto pixel = [&](int color, u32 x) {
        if (color != -1) out.obj_window[x] = 1;
    };

    if (a[0] & (1u << 13)) {  // 256-color mode
        for (; xoff < boundw_clipped;) {
            if ((u32(rotX) < u32(width_fp)) && (u32(rotY) < u32(height_fp))) {
                // Sample from VRAM: ((rotY>>11)*ytilefactor) + ((rotY&0x700)>>5) + ((rotX>>11)*64) + ((rotX&0x700)>>8)
                const u32 addr = pixelsaddr +
                                 ((rotY >> 11) * ytilefactor) +
                                 ((rotY & 0x700) >> 5) +
                                 ((rotX >> 11) * 64) +
                                 ((rotX & 0x700) >> 8);
                const u8 color = read_vram<u8>(obj_map, obj_ptr, obj_slot_mask, addr & objmask);
                pixel(color ? color : -1, xpos_clipped);
            }
            rotX += rotA;
            rotY += rotC;
            xoff++;
            xpos_clipped++;
        }
    } else {  // 16-color mode
        for (; xoff < boundw_clipped;) {
            if ((u32(rotX) < u32(width_fp)) && (u32(rotY) < u32(height_fp))) {
                // Sample from VRAM: ((rotY>>11)*ytilefactor) + ((rotY&0x700)>>6) + ((rotX>>11)*32) + ((rotX&0x700)>>9)
                const u32 addr = pixelsaddr +
                                 ((rotY >> 11) * ytilefactor) +
                                 ((rotY & 0x700) >> 6) +
                                 ((rotX >> 11) * 32) +
                                 ((rotX & 0x700) >> 9);
                u8 color = read_vram<u8>(obj_map, obj_ptr, obj_slot_mask, addr & objmask);
                if (rotX & 0x100) color >>= 4;
                else color &= 0x0F;
                pixel(color ? color : -1, xpos_clipped);
            }
            rotX += rotA;
            rotY += rotC;
            xoff++;
            xpos_clipped++;
        }
    }
}

// Apply X mosaic to a completed sprite line (melonDS SoftRenderer2D::ApplySpriteMosaicX).
void Native2D::apply_sprite_mosaic_x(u8 mosw, ObjLine& out) {
    if (mosw == 0) return;

    u8 mosx = 0;
    u32 latchcolor = 0;
    for (int i = 0; i < 256; i++) {
        u32 curcolor = out.px[i];
        bool latch = false;

        if (mosx == 0)
            latch = true;
        else if (!(curcolor & kObjMosaic))
            latch = true;
        else if (!(latchcolor & kObjMosaic))
            latch = true;
        else if ((curcolor & kObjBGPrioMask) < (latchcolor & kObjBGPrioMask))
            latch = true;

        if (latch)
            latchcolor = curcolor;

        out.px[i] = latchcolor;

        if (mosx == mosw)
            mosx = 0;
        else
            mosx++;
    }
}

// Bitmap sprite drawing (normal sprites, mode 3) - 16-bit color with alpha (melonDS GPU2D_Soft.cpp:1368-1432).
void Native2D::draw_sprite_bitmap(int eng, int line, int num, const u16* a, const ObjState& st,
                                  ObjLine& out, s32 width, s32 height, s32 boundw, s32 boundh,
                                  s32 xpos, s32 ypos) {
    const u16* oam = reinterpret_cast<const u16*>(&oam_[eng ? 0x400 : 0]);
    const u32* obj_map = eng ? map_bobj_ : map_aobj_;
    u8* const* obj_ptr = eng ? ptr_bobj_ : ptr_aobj_;
    const u32 obj_slot_mask = eng ? 0x7u : 0xFu;
    const u32 objmask = eng ? 0x1FFFFu : 0x3FFFFu;

    const u32 tilenum = a[2] & 0x03FF;

    // Alpha from attribute 2 bits 12-15 (melonDS GPU2D_Soft.cpp:1372-1374)
    u32 alpha = (a[2] >> 12) & 0xF;
    if (alpha == 0) return;  // fully transparent
    alpha++;  // EVA = alpha+1, EVB = 16-EVA

    // Pixelattr with alpha blending flags (melonDS: 0xC0000000 | (alpha << 24))
    u32 pixelattr = ((a[2] & 0x0C00u) << 6) | kObjIsSprite | kObjIsOpaque | 0xC0000000u | (alpha << 24);
    if (a[0] & (1 << 12)) pixelattr |= kObjMosaic;

    // Select the latched mosaic row before vertical flip and bitmap sampling
    // (melonDS DrawSprites / DrawSprite_Normal ordering).
    if (a[0] & (1 << 12)) {
        ypos = s32((st.obj_mosaic_line - u32(ypos)) & 0xFF);
        if (ypos >= boundh) ypos = 0;
    } else {
        ypos = s32((u32(line) - u32(ypos)) & 0xFF);
    }
    if (ypos >= boundh) return;
    if (a[1] & (1 << 13)) ypos = height - 1 - ypos;

    // X clipping
    u32 xoff, xend = u32(width);
    if (xpos >= 0) {
        xoff = 0;
        if (u32(xpos) + xend > 256) xend = 256 - u32(xpos);
    } else {
        xoff = u32(-xpos);
        xpos = 0;
    }

    // VRAM address calculation for bitmap sprites (melonDS GPU2D_Soft.cpp:1378-1406)
    u32 pixelsaddr = tilenum;
    if (st.dispcnt & 0x40) {  // DISPCNT bit 6 (0x40)
        if (st.dispcnt & 0x20) {  // DISPCNT bit 5 (0x20) - reserved, draws nothing
            return;
        } else {
            pixelsaddr <<= (7 + ((st.dispcnt >> 22) & 0x1));
            pixelsaddr += (u32(ypos) * u32(width) * 2);
        }
    } else {
        if (st.dispcnt & 0x20) {
            pixelsaddr = ((tilenum & 0x01F) << 4) + ((tilenum & 0x3E0) << 7);
            pixelsaddr += (u32(ypos) * 256 * 2);
        } else {
            pixelsaddr = ((tilenum & 0x00F) << 4) + ((tilenum & 0x3F0) << 7);
            pixelsaddr += (u32(ypos) * 128 * 2);
        }
    }

    // Horizontal flip handling
    s32 pixelstride;
    if (a[1] & (1 << 12)) {  // xflip
        pixelsaddr += ((width - 1) << 1);
        pixelsaddr -= (xoff << 1);
        pixelstride = -2;
    } else {
        pixelsaddr += (xoff << 1);
        pixelstride = 2;
    }

    auto pixel = [&](int color, u32 x) {
        u32& old = out.px[x];
        const bool old_opaque = old & kObjIsOpaque;
        const bool new_opaque = color != -1;
        const bool prio = (pixelattr & kObjBGPrioMask) < (old & kObjBGPrioMask);
        if (new_opaque && (!old_opaque || prio)) {
            old = u32(color) | pixelattr;
        } else if (!new_opaque && !old_opaque) {
            old &= ~(kObjMosaic | kObjBGPrioMask);
            old |= pixelattr & (kObjIsSprite | kObjMosaic | kObjBGPrioMask);
        }
    };

    for (u32 x = u32(xpos); xoff < xend;) {
        const u16 color = read_vram<u16>(obj_map, obj_ptr, obj_slot_mask, pixelsaddr & objmask);
        pixelsaddr += pixelstride;
        // Bitmap sprite: bit 15 is alpha (0=transparent, 1=opaque)
        pixel((color & 0x8000) ? color : -1, x);
        xoff++;
        x++;
    }
}

// Bitmap affine sprite drawing (rotated/scaled, mode 3) - 16-bit color with alpha (melonDS GPU2D_Soft.cpp:1196-1248).
void Native2D::draw_sprite_affine_bitmap(int eng, int line, int num, const u16* a, const ObjState& st,
                                         ObjLine& out, s32 width, s32 height, s32 boundw, s32 boundh,
                                         s32 xpos, s32 ypos) {
    const u16* oam = reinterpret_cast<const u16*>(&oam_[eng ? 0x400 : 0]);
    const u32* obj_map = eng ? map_bobj_ : map_aobj_;
    u8* const* obj_ptr = eng ? ptr_bobj_ : ptr_aobj_;
    const u32 obj_slot_mask = eng ? 0x7u : 0xFu;
    const u32 objmask = eng ? 0x1FFFFu : 0x3FFFFu;

    // Affine parameter index from OAM attribute 1 bits 9-13 (5 bits = 0-31)
    const u32 affine_idx = (a[1] >> 9) & 0x1Fu;
    // Affine parameters are at OAM[affine_idx * 16 + 3] (each param set is 16 halfwords)
    const u16* rotparams = &oam[affine_idx * 16 + 3];

    const u32 tilenum = a[2] & 0x03FF;

    // Alpha from attribute 2 bits 12-15 (melonDS GPU2D_Soft.cpp:1198-1200)
    u32 alpha = (a[2] >> 12) & 0xF;
    if (alpha == 0) return;  // fully transparent
    alpha++;  // EVA = alpha+1, EVB = 16-EVA

    // Pixelattr with alpha blending flags (melonDS: 0xC0000000 | (alpha << 24))
    u32 pixelattr = ((a[2] & 0x0C00u) << 6) | kObjIsSprite | kObjIsOpaque | 0xC0000000u | (alpha << 24);
    if (a[0] & (1 << 12)) pixelattr |= kObjMosaic;

    // Select the latched mosaic row before affine sampling, as melonDS does
    // before DrawSprite_Rotscale's mode-3 branch.
    s32 ypos_line;
    if (a[0] & (1 << 12)) {
        ypos_line = s32((st.obj_mosaic_line - u32(ypos)) & 0xFF);
        if (ypos_line >= boundh) ypos_line = 0;
    } else {
        ypos_line = (line - ypos) & 0xFF;
    }
    if (ypos_line >= boundh) return;

    // Affine parameters: PA, PB, PC, PD at offsets 0, 4, 8, 12
    const s16 rotA = s16(rotparams[0]);
    const s16 rotB = s16(rotparams[4]);
    const s16 rotC = s16(rotparams[8]);
    const s16 rotD = s16(rotparams[12]);

    // Center of the bounding box
    const s32 centerX = boundw >> 1;
    const s32 centerY = boundh >> 1;

    // X clipping against screen edges
    u32 xoff = 0;
    s32 xpos_clipped = xpos;
    u32 boundw_clipped = boundw;
    if (xpos >= 0) {
        if (u32(xpos) + u32(boundw) > 256) boundw_clipped = 256 - u32(xpos);
    } else {
        xoff = u32(-xpos);
        xpos_clipped = 0;
    }

    // Initial rotated coordinates (fixed-point 8.8)
    s32 rotX = ((s32(xoff) - centerX) * rotA) + ((ypos_line - centerY) * rotB) + (width << 7);
    s32 rotY = ((s32(xoff) - centerX) * rotC) + ((ypos_line - centerY) * rotD) + (height << 7);

    const s32 width_fp = width << 8;
    const s32 height_fp = height << 8;

    // VRAM base address for bitmap affine sprites (melonDS GPU2D_Soft.cpp:1204-1232)
    u32 pixelsaddr;
    u32 ytilefactor;
    if (st.dispcnt & 0x40) {  // DISPCNT bit 6
        if (st.dispcnt & 0x20) {  // DISPCNT bit 5 - reserved
            return;
        } else {
            pixelsaddr = tilenum << (7 + ((st.dispcnt >> 22) & 0x1));
            ytilefactor = ((width_fp >> 8) * 2);
        }
    } else {
        if (st.dispcnt & 0x20) {
            pixelsaddr = ((tilenum & 0x01F) << 4) + ((tilenum & 0x3E0) << 7);
            ytilefactor = (256 * 2);
        } else {
            pixelsaddr = ((tilenum & 0x00F) << 4) + ((tilenum & 0x3F0) << 7);
            ytilefactor = (128 * 2);
        }
    }

    auto pixel = [&](int color, u32 x) {
        u32& old = out.px[x];
        const bool old_opaque = old & kObjIsOpaque;
        const bool new_opaque = color != -1;
        const bool prio = (pixelattr & kObjBGPrioMask) < (old & kObjBGPrioMask);
        if (new_opaque && (!old_opaque || prio)) {
            old = u32(color) | pixelattr;
        } else if (!new_opaque && !old_opaque) {
            old &= ~(kObjMosaic | kObjBGPrioMask);
            old |= pixelattr & (kObjIsSprite | kObjMosaic | kObjBGPrioMask);
        }
    };

    for (; xoff < boundw_clipped;) {
        if ((u32(rotX) < u32(width_fp)) && (u32(rotY) < u32(height_fp))) {
            // Sample from VRAM: (pixelsaddr + ((rotY >> 8) * ytilefactor) + ((rotX >> 8) << 1))
            const u32 addr = pixelsaddr + ((rotY >> 8) * ytilefactor) + ((rotX >> 8) << 1);
            const u16 color = read_vram<u16>(obj_map, obj_ptr, obj_slot_mask, addr & objmask);
            // Bitmap sprite: bit 15 is alpha (0=transparent, 1=opaque)
            pixel((color & 0x8000) ? color : -1, xpos_clipped);
        }
        rotX += rotA;
        rotY += rotC;
        xoff++;
        xpos_clipped++;
    }
}

void Native2D::draw_sprites(int eng, int line, const ObjState& st, ObjLine& out) {
    out.px.fill(0);
    out.count = 0;
    if (!st.obj_enable) return;
    const u16* oam = reinterpret_cast<const u16*>(&oam_[eng ? 0x400 : 0]);
    static constexpr s32 kWidth[16] = {8, 16, 8, 8, 16, 32, 8, 8, 32, 32, 16, 8, 64, 64, 32, 8};
    static constexpr s32 kHeight[16] = {8, 8, 16, 8, 16, 8, 32, 8, 32, 16, 32, 8, 64, 32, 64, 8};
    const u32* obj_map = eng ? map_bobj_ : map_aobj_;
    u8* const* obj_ptr = eng ? ptr_bobj_ : ptr_aobj_;
    const u32 obj_slot_mask = eng ? 0x7u : 0xFu;
    const u32 objmask = eng ? 0x1FFFFu : 0x3FFFFu;

    for (int num = 0; num < 128; num++) {
        const u16* a = &oam[num * 4];
        const u32 type = (a[0] >> 8) & 3;
        if (type == 2) continue;  // hidden
        const u32 mode = (a[0] >> 10) & 3;
        const u32 size = (a[0] >> 14) | ((a[1] & 0xC000) >> 12);
        const s32 width = kWidth[size], height = kHeight[size];
        s32 boundw = width, boundh = height;
        if (type == 3) {
            boundw <<= 1;
            boundh <<= 1;
        }
        s32 ypos = a[0] & 0xFF;
        if (((u32(line) - u32(ypos)) & 0xFF) >= u32(boundh)) continue;
        s32 xpos = s32(u32(a[1]) << 23) >> 23;
        if (xpos <= -boundw) continue;
        if (type & 1) {
            draw_sprite_affine(eng, line, num, a, st, out, width, height, boundw, boundh, xpos, ypos);
            out.count++;
            continue;
        }
        if (mode == 2) {
            // OBJ window sprite: write to obj_window buffer instead of px buffer (melonDS DrawSpritePixel<true>)
            draw_sprite_obj_window(eng, line, num, a, st, out, width, height, boundw, boundh, xpos, ypos);
            out.count++;
            continue;
        }
        if (mode == 3) {
            // Bitmap sprite (mode 3): 16-bit color with alpha (melonDS GPU2D_Soft.cpp:1368-1432)
            draw_sprite_bitmap(eng, line, num, a, st, out, width, height, boundw, boundh, xpos, ypos);
            out.count++;
            continue;
        }

        // Y mosaic: adjust ypos using the latched mosaic line (melonDS GPU2D_Soft.cpp:1096-1106)
        // Sprite mosaic does not apply to OBJ-window sprites (mode 2, handled above).
        bool mosaic_y = (a[0] & (1 << 12)) != 0;
        if (mosaic_y) {
            // ypos = (OBJMosaicLine - sprite_ypos) & 0xFF, clamped to boundh
            s32 mosaic_ypos = s32((st.obj_mosaic_line - u32(ypos)) & 0xFF);
            if (mosaic_ypos >= boundh) mosaic_ypos = 0;
            ypos = mosaic_ypos;
        } else {
            ypos = s32((u32(line) - u32(ypos)) & 0xFF);
        }

        u32 attr = ((a[2] & 0x0C00u) << 6) | kObjIsSprite | kObjIsOpaque;
        const u32 tilenum = a[2] & 0x03FF;
        if (a[0] & (1 << 12)) attr |= kObjMosaic;
        if (a[1] & (1 << 13)) ypos = height - 1 - ypos;  // vertical flip

        u32 xoff, xend = u32(width);
        if (xpos >= 0) {
            xoff = 0;
            if (u32(xpos) + xend > 256) xend = 256 - u32(xpos);
        } else {
            xoff = u32(-xpos);
            xpos = 0;
        }
        const u32 wmask = u32(width) - 8;

        u32 addr = tilenum;
        if (st.dispcnt & (1 << 4)) {  // 1D mapping
            addr <<= ((st.dispcnt >> 20) & 3);
            addr += (u32(ypos >> 3) * u32(width >> 3)) << ((a[0] & 0x2000) ? 1 : 0);
        } else {
            addr += u32(ypos >> 3) * 0x20;
        }
        attr |= mode == 1 ? 0x80000000u : 0x10000000u;

        auto pixel = [&](int color, u32 x) {  // DrawSpritePixel
            u32& old = out.px[x];
            const bool old_opaque = old & kObjIsOpaque;
            const bool new_opaque = color != -1;
            const bool prio = (attr & kObjBGPrioMask) < (old & kObjBGPrioMask);
            if (new_opaque && (!old_opaque || prio)) {
                old = u32(color) | attr;
            } else if (!new_opaque && !old_opaque) {
                old &= ~(kObjMosaic | kObjBGPrioMask);
                old |= attr & (kObjIsSprite | kObjMosaic | kObjBGPrioMask);
            }
        };

        if (a[0] & (1 << 13)) {  // 256 colours
            addr <<= 5;
            addr += u32(ypos & 7) << 3;
            if (!(st.dispcnt & (1u << 31))) attr |= kObjStandardPal;
            else attr |= (a[2] & 0xF000u) >> 4;
            s32 stride;
            if (a[1] & (1 << 12)) {  // horizontal flip
                addr += ((u32(width - 1) & wmask) << 3) + (u32(width - 1) & 7);
                addr -= ((xoff & wmask) << 3) + (xoff & 7);
                stride = -1;
            } else {
                addr += ((xoff & wmask) << 3) + (xoff & 7);
                stride = 1;
            }
            for (u32 x = u32(xpos); xoff < xend;) {
                const u8 c = read_vram<u8>(obj_map, obj_ptr, obj_slot_mask, addr & objmask);
                addr += u32(stride);
                pixel(c ? c : -1, x);
                xoff++;
                x++;
                if (!(xoff & 7)) addr += u32(56 * stride);
            }
        } else {  // 16 colours
            addr <<= 5;
            addr += u32(ypos & 7) << 2;
            attr |= kObjStandardPal | ((a[2] & 0xF000u) >> 8);
            const bool flip = a[1] & (1 << 12);
            if (flip) {
                addr += ((u32(width - 1) & wmask) << 2) + ((u32(width - 1) & 7) >> 1);
                addr -= ((xoff & wmask) << 2) + ((xoff & 7) >> 1);
            } else {
                addr += ((xoff & wmask) << 2) + ((xoff & 7) >> 1);
            }
            for (u32 x = u32(xpos); xoff < xend;) {
                const u8 byte = read_vram<u8>(obj_map, obj_ptr, obj_slot_mask, addr & objmask);
                u8 c;
                if (flip) {
                    if (xoff & 1) {
                        c = byte & 0x0F;
                        addr--;
                    } else {
                        c = byte >> 4;
                    }
                } else {
                    if (xoff & 1) {
                        c = byte >> 4;
                        addr++;
                    } else {
                        c = byte & 0x0F;
                    }
                }
                pixel(c ? c : -1, x);
                xoff++;
                x++;
                if (!(xoff & 7)) addr += flip ? u32(-28) : 28u;
            }
        }
        out.count++;
    }
}

// ---- windows (melonDS GPU2D::CalculateWindowMask) ----
//
// A window's "inside its columns" state (win0_active/win1_active bit 1) carries from one line to the next.
// Across a line it is set at the left edge and cleared at the right one, so a line ends with it set when left > right.

void Native2D::window_mask(int eng, const Engine& e, const u8* obj_window, u8* mask) {
    std::memset(mask, e.wincnt[2], 256);  // outside every window (melonDS WinCnt[2])

    // OBJ window (melonDS GPU2D::CalculateWindowMask): if OBJ window enabled (DispCnt bit 15),
    // pixels covered by OBJ window sprites use WinCnt[3]
    if (e.dispcnt & (1u << 15)) {
        for (int i = 0; i < 256; i++) {
            if (obj_window[i]) mask[i] = e.wincnt[3];
        }
    }

    for (int w = 1; w >= 0; w--) {        // window 1, then window 0 on top
        if (!(e.dispcnt & (1u << (13 + w)))) continue;
        const u8* c = w ? e.win1 : e.win0;
        u8& active = w ? regs_[eng].win1_active : regs_[eng].win0_active;
        u8 st = u8((active & 2) | (w ? e.win1v : e.win0v));
        const u8 x1 = c[0], x2 = c[1], inside = e.wincnt[w];
        for (int i = 0; i < 256; i++) {
            if (i == x2) st &= u8(~2);
            else if (i == x1) st |= 2;
            if (st == 3) mask[i] = inside;
        }
        active = u8((active & 1) | (st & 2));
    }
}

void Native2D::advance_windows(const Line& l) {  // a line that is not drawn (rollback): the carried state only
    if (l.vcount >= 192) return;
    for (int eng = 0; eng < 2; eng++) {
        const Engine& e = l.e[eng];
        if (!e.enabled || e.forced_blank) continue;
        if (e.dispcnt & (1u << 14))
            regs_[eng].win1_active = u8((regs_[eng].win1_active & 1) | (e.win1[0] > e.win1[1] ? 2 : 0));
        if (e.dispcnt & (1u << 13))
            regs_[eng].win0_active = u8((regs_[eng].win0_active & 1) | (e.win0[0] > e.win0[1] ? 2 : 0));
    }
}

// ---- BG layers and compositing (melonDS SoftRenderer2D) ----

void Native2D::draw_bg_text(int eng, const Engine& e, u32 line, int bg, u32* bgobj, const u8* mask) {
    const u16 bgcnt = e.bgcnt[bg];
    u16 xoff = e.bgx[bg];
    const u16 yoff = u16(e.bgy[bg] + line);
    const u32 widexmask = (bgcnt & (1 << 14)) ? 0x100 : 0;
    const bool extpal = e.dispcnt & (1u << 30);
    const u32 extslot = ((bg < 2) && (bgcnt & 0x2000)) ? u32(2 + bg) : u32(bg);

    const u32* bg_map = eng ? map_bbg_ : map_abg_;
    u8* const* bg_ptr = eng ? ptr_bbg_ : ptr_abg_;
    const u32 slot_mask = eng ? 0x7u : 0x1Fu;
    const u32 vmask = eng ? 0x1FFFFu : 0x7FFFFu;
    u32 tileset, tilemap;
    const u16* pal;
    if (eng) {
        tileset = (bgcnt & 0x003Cu) << 12;
        tilemap = (bgcnt & 0x1F00u) << 3;
        pal = reinterpret_cast<const u16*>(&palette_[0x400]);
    } else {
        tileset = ((e.dispcnt & 0x07000000u) >> 8) + ((bgcnt & 0x003Cu) << 12);
        tilemap = ((e.dispcnt & 0x38000000u) >> 11) + ((bgcnt & 0x1F00u) << 3);
        pal = reinterpret_cast<const u16*>(&palette_[0]);
    }
    if (bgcnt & (1 << 15)) {
        tilemap += (yoff & 0x1F8u) << 3;
        if (bgcnt & (1 << 14)) tilemap += (yoff & 0x100u) << 3;
    } else {
        tilemap += (yoff & 0xF8u) << 3;
    }
    const u32 flag = 0x01000000u << bg;
    const u8 bit = u8(1u << bg);
    const u32 yrow = yoff & 7;

    // A tile row at a time: 8 pixels from one 32-bit (16 colours) or 64-bit (256 colours) read; a row with no pixels
    // (index 0 everywhere, common: most BG layers are mostly empty) is skipped.
    const bool c256 = bgcnt & (1 << 7);
    u32 x = xoff;
    for (int i = 0; i < 256;) {
        const u16 tile = read_vram<u16>(bg_map, bg_ptr, slot_mask, (tilemap + ((x & 0xF8) >> 2) + ((x & widexmask) << 3)) & vmask);
        const u32 row = (tile & (1 << 11)) ? 7 - yrow : yrow;
        const u32 start = x & 7;
        const int n = std::min<int>(int(8 - start), 256 - i);
        const bool hflip = tile & (1 << 10);
        if (c256) {
            const uint64_t bits =
                read_vram<uint64_t>(bg_map, bg_ptr, slot_mask, (tileset + ((tile & 0x03FFu) << 6) + (row << 3)) & vmask);
            if (bits) {
                const u32 tpal_idx = tile >> 12;
                for (int k = 0; k < n; k++) {
                    const u32 tx = start + u32(k);
                    const u8 c = u8(bits >> ((hflip ? 7 - tx : tx) * 8));
                    if (c && (mask[i + k] & bit)) {
                        const u16 color = extpal ? read_bg_extpal(eng, extslot, tpal_idx, c) : pal[c];
                        put(&bgobj[i + k], color, flag);
                    }
                }
            }
        } else {
            const u32 bits =
                read_vram<u32>(bg_map, bg_ptr, slot_mask, (tileset + ((tile & 0x03FFu) << 5) + (row << 2)) & vmask);
            if (bits) {
                const u16* tpal = pal + ((tile & 0xF000) >> 8);
                for (int k = 0; k < n; k++) {
                    const u32 tx = start + u32(k);
                    const u8 c = (bits >> ((hflip ? 7 - tx : tx) * 4)) & 0xF;
                    if (c && (mask[i + k] & bit)) put(&bgobj[i + k], tpal[c], flag);
                }
            }
        }
        i += n;
        x += u32(n);
    }
    (void)xoff;
}

void Native2D::interleave_sprites(int eng, const Engine&, const ObjLine& obj, u32 prio, u32* bgobj, const u8* mask) {
    const u32 want = (prio << 16) | kObjIsOpaque;
    const u16* pal = reinterpret_cast<const u16*>(&palette_[eng ? 0x600 : 0x200]);
    for (u32 i = 0; i < 256; i++) {
        const u32 p = obj.px[i];
        if ((p & kObjOpaPrioMask) != want || !(mask[i] & 0x10)) continue;
        u16 color;
        if (p & kObjDirectColor) color = u16(p & 0x7FFF);
        else if (p & kObjStandardPal) color = pal[p & 0xFF];
        else color = read_obj_extpal(eng, p);
        put(&bgobj[i], color, p & 0xFF000000u);
    }
}

Native2D::u32 Native2D::composite(const Engine& e, u32 val1, u32 val2, u8 mask) const {
    u32 effect = 0, eva = 0, evb = 0;
    u32 flag1 = val1 >> 24;
    const u32 flag2 = val2 >> 24;
    const u32 blend = e.blendcnt;
    u32 target2;
    if (flag2 & 0x80) target2 = 0x1000;
    else if (flag2 & 0x40) target2 = 0x0100;
    else target2 = flag2 << 8;

    if ((flag1 & 0x80) && (blend & target2)) {  // semi-transparent sprite
        effect = 1;
        if (flag1 & 0x40) {
            eva = flag1 & 0x1F;
            evb = 16 - eva;
        } else {
            eva = e.eva;
            evb = e.evb;
        }
    } else if ((flag1 & 0x40) && (blend & target2)) {
        effect = 4;  // 3D layer (not drawn here)
    } else {
        if (flag1 & 0x80) flag1 = 0x10;
        else if (flag1 & 0x40) flag1 = 0x01;
        if ((blend & flag1) && (mask & 0x20)) {
            effect = (blend >> 6) & 3;
            if (effect == 1) {
                if (blend & target2) {
                    eva = e.eva;
                    evb = e.evb;
                } else {
                    effect = 0;
                }
            }
        }
    }
    switch (effect) {
    case 1: return color_blend4(val1, val2, eva, evb);
    case 2: return color_brightness_up(val1, e.evy, 0x8);
    case 3: return color_brightness_down(val1, e.evy, 0x7);
    case 4: return color_blend5(val1, val2);
    default: return val1;
    }
}

void Native2D::draw_engine(int eng, const Line& l, const ObjLine& obj, u32* out) {
    const Engine& e = l.e[eng];
    if (!e.enabled) {
        const u32 fill = eng == 0 ? 0xFF000000u : 0xFF3F3F3Fu;
        for (int i = 0; i < 256; i++) out[i] = fill;
        return;
    }
    if (e.forced_blank) {
        for (int i = 0; i < 256; i++) out[i] = 0xFF3F3F3Fu;
        return;
    }
    alignas(8) u32 bgobj[512];
    const u16 backdrop = *reinterpret_cast<const u16*>(&palette_[eng ? 0x400 : 0]);
    const u32 bd = rgb6(backdrop) | 0x20000000u;
    for (int i = 0; i < 256; i++) bgobj[i] = bd;
    for (int i = 256; i < 512; i++) bgobj[i] = 0;

    alignas(8) u8 mask[256];
    if (e.dispcnt & 0xE000) window_mask(eng, e, obj.obj_window.data(), mask);
    else std::memset(mask, 0xFF, sizeof mask);

    const u32 line = l.vcount;
    for (int prio = 3; prio >= 0; prio--) {
        for (int bg = 3; bg >= 0; bg--) {
            if ((e.bgcnt[bg] & 3) != u32(prio) || !(e.layer_enable & (1 << bg))) continue;
            if (bg == 0 && eng == 0 && (e.dispcnt & 0x8)) continue;  // 3D layer (unsupported, noted)
            draw_bg_text(eng, e, line, bg, bgobj, mask);
        }
        if ((e.layer_enable & 0x10) && obj.count) interleave_sprites(eng, e, obj, u32(prio), bgobj, mask);
    }
    // Nothing to blend on this line (no colour effect, no semi-transparent sprite): the top pixels as they are.
    bool semi = false;
    for (int i = 0; i < 256 && !semi; i++) semi = bgobj[i] & 0x80000000u;
    if (!((e.blendcnt >> 6) & 3) && !semi) {
        std::memcpy(out, bgobj, 256 * sizeof(u32));
        return;
    }
    for (int i = 0; i < 256; i++) out[i] = composite(e, bgobj[i], bgobj[256 + i], mask[i]);
}

void Native2D::draw_line(int n) {
    const Line& l = lines_[size_t(n)];
    u32* top = &fb_[back_buffer_][0][256 * n];
    u32* bottom = &fb_[back_buffer_][1][256 * n];
    u32* dst_a = l.swap ? top : bottom;
    u32* dst_b = l.swap ? bottom : top;

    if (l.vcount >= 192) {
        for (int i = 0; i < 256; i++) dst_a[i] = dst_b[i] = 0x3F3F3F;
    } else {
        // The sprites shown on a line were taken for it one line earlier (by line, as melonDS).
        const ObjLine& obj_a = obj_lines_[0][size_t(n)];
        const ObjLine& obj_b = obj_lines_[1][size_t(n)];
        alignas(8) u32 out_a[256], out_b[256];
        draw_engine(0, l, obj_a, out_a);
        draw_engine(1, l, obj_b, out_b);

        auto master = [](u16 reg, u32* dst) {
            const u16 mode = reg >> 14;
            u32 factor = reg & 0x1F;
            if (factor > 16) factor = 16;
            if (mode == 1)
                for (int i = 0; i < 256; i++) dst[i] = color_brightness_up(dst[i], factor, 0x0);
            else if (mode == 2)
                for (int i = 0; i < 256; i++) dst[i] = color_brightness_down(dst[i], factor, 0xF);
        };
        switch ((l.e[0].dispcnt >> 16) & 3) {
        case 0:
            for (int i = 0; i < 256; i++) dst_a[i] = 0x3F3F3F;
            break;
        case 1:
            std::memcpy(dst_a, out_a, sizeof out_a);
            master(l.e[0].master, dst_a);
            break;
        default:  // VRAM / FIFO display (unsupported, noted)
            std::memset(dst_a, 0, 256 * sizeof(u32));
            master(l.e[0].master, dst_a);
            break;
        }
        if ((l.e[1].dispcnt >> 16) & 1) {
            std::memcpy(dst_b, out_b, sizeof out_b);
            master(l.e[1].master, dst_b);
        } else {
            for (int i = 0; i < 256; i++) dst_b[i] = 0xFF3F3F3Fu;
        }
    }

    for (u32* dst : {dst_a, dst_b}) {
        if (!l.screens_on) {
            for (int i = 0; i < 256; i++) dst[i] = 0xFF000000u;
            continue;
        }
        for (int i = 0; i < 256; i += 2) {  // 6-bit to 8-bit BGRA (as melonDS's ExpandColor)
            uint64_t c;
            std::memcpy(&c, &dst[i], 8);
            const uint64_t r = (c << 18) & 0xFC000000FC0000ull;
            const uint64_t g = (c << 2) & 0xFC000000FC00ull;
            const uint64_t b = (c >> 14) & 0xFC000000FCull;
            c = r | g | b;
            c = c | ((c & 0x00C0C0C000C0C0C0ull) >> 6) | 0xFF000000FF000000ull;
            std::memcpy(&dst[i], &c, 8);
        }
    }
}

Native2DRenderer::Native2DRenderer(melonDS::NDS& nds, bool check)
    : melonDS::Renderer(nds.GPU),
      soft_(check ? std::make_unique<melonDS::SoftRenderer>(nds) : nullptr),
      native_(std::make_unique<Native2D>(nds.GPU)) {}

void Native2DRenderer::SwapBuffers() {
    if (soft_) soft_->SwapBuffers();
    native_->SwapBuffers();
    if (!soft_) return;
    if (native_->skip_draw()) return;  // skipped (rollback replay) frames are not compared
    frames_++;
    void *st, *sb, *nt, *nb;
    soft_->GetFramebuffers(&st, &sb);
    native_->GetFramebuffers(&nt, &nb);
    for (int scr = 0; scr < 2; scr++) {
        const uint32_t* a = static_cast<const uint32_t*>(scr ? sb : st);
        const uint32_t* b = static_cast<const uint32_t*>(scr ? nb : nt);
        for (int i = 0; i < 256 * 192; i++)
            if ((a[i] & 0xFFFFFF) != (b[i] & 0xFFFFFF)) {
                if (bad_++ < 20)
                    log("render check: frame %llu differs (%s screen, first at x %d y %d: melonDS %06x, native %06x)\n",
                        (unsigned long long)frames_, scr ? "bottom" : "top", i % 256, i / 256, a[i] & 0xFFFFFF,
                        b[i] & 0xFFFFFF);
                return;
            }
    }
    if (frames_ % 600 == 0) log("render check: %llu frames, %llu differ\n", (unsigned long long)frames_, (unsigned long long)bad_);
}

}  // namespace ntr

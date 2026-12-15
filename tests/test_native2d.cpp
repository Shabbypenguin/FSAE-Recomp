// ROM-free golden-pixel tests for the native 2D renderer.
//
// Colours below are hand-derived from BGR555 and melonDS's 6-to-8-bit expansion:
// 0x7c00 -> blue 0xff0000fb, 0x001f -> red 0xfffb0000,
// 0x03e0 -> green 0xff00fb00, 0x7fff -> white 0xfffbfbfb.
// Direct bitmap bit 15 is opacity and is stripped before expansion, so
// 0xffff -> 0xfffbfbfb too.
// The OAM and tile bytes are synthetic, not game data.

#include <array>
#include <cstdint>
#include <cstdio>
#include <memory>

#include "NDS.h"
#include "native2d.hpp"

namespace {

constexpr uint32_t kBlue = 0xFF0000FBu;
constexpr uint32_t kRed = 0xFFFB0000u;
constexpr uint32_t kGreen = 0xFF00FB00u;
constexpr uint32_t kWhite = 0xFFFBFBFBu;

constexpr uint32_t kDisplay = 1u << 16;
constexpr uint32_t kObj = 1u << 12;
constexpr uint32_t kObj1D = 1u << 4;
constexpr uint32_t kObjWindowEnable = 1u << 15;
constexpr uint32_t kBitmap1D = 1u << 6;

enum class Outcome { Pass, Fail, Skip };

struct Fixture {
    std::unique_ptr<melonDS::NDS> nds = std::make_unique<melonDS::NDS>();
    std::unique_ptr<ntr::Native2D> native;

    Fixture() {
        // NDS construction installs no ROM. Reset only GPU state; do not reset
        // or run the CPUs. Native2D's constructor reads PowerControl9.
        nds->PowerControl9 = 0;
        nds->GPU.Reset();
        native = std::make_unique<ntr::Native2D>(nds->GPU);

        // VRAM bank A -> engine A OBJ, offset 0 (VRAMCNT_A = 0x82).
        native->on_map_vram(0, 0x82);
        native->on_write_palette(0x000, 2, 0x7C00);  // engine A backdrop: blue
        native->on_write_palette(0x202, 2, 0x001F);  // OBJ palette index 1: red
        native->on_write_palette(0x204, 2, 0x03E0);  // index 2: green
        native->on_write_palette(0x206, 2, 0x7FFF);  // index 3: white
        for (uint32_t i = 0; i < 128; i++) native->on_write_oam(i * 8, 2, 0x0200);

        native->on_set_power_cnt((1u << 1) | (1u << 9));
        native->on_start_frame(true);
        native->on_write2d(0, 0x000, 4, kDisplay | kObj | kObj1D);
    }

    void sprite(uint32_t n, uint16_t a0, uint16_t a1, uint16_t a2) {
        native->on_write_oam(n * 8 + 0, 2, a0);
        native->on_write_oam(n * 8 + 2, 2, a1);
        native->on_write_oam(n * 8 + 4, 2, a2);
    }

    void affine(uint32_t n, uint16_t pa, uint16_t pb, uint16_t pc, uint16_t pd) {
        // Parameter set n lives in attr3 of OAM entries 4*n .. 4*n+3.
        native->on_write_oam((n * 4 + 0) * 8 + 6, 2, pa);
        native->on_write_oam((n * 4 + 1) * 8 + 6, 2, pb);
        native->on_write_oam((n * 4 + 2) * 8 + 6, 2, pc);
        native->on_write_oam((n * 4 + 3) * 8 + 6, 2, pd);
    }

    void tile_row16(uint32_t tile, uint32_t y, const std::array<uint8_t, 4>& bytes) {
        const uint32_t value = uint32_t(bytes[0]) | (uint32_t(bytes[1]) << 8) |
                               (uint32_t(bytes[2]) << 16) | (uint32_t(bytes[3]) << 24);
        native->on_write_vram(2, tile * 32 + y * 4, 4, value);
    }

    void solid_tile16(uint32_t tile, const std::array<uint8_t, 8>& indices) {
        for (uint32_t y = 0; y < 8; y++) {
            const uint8_t p = uint8_t(indices[y] | (indices[y] << 4));
            tile_row16(tile, y, {p, p, p, p});
        }
    }

    void bitmap_pixel(uint32_t tile, uint32_t x, uint32_t y, uint16_t colour) {
        // These cases use DISPCNT bitmap 1D mode, boundary bit 22 = 0.
        native->on_write_vram(2, tile * 128 + (y * 8 + x) * 2, 2, colour);
    }

    void mosaic(uint8_t obj_x_minus_1, uint8_t obj_y_minus_1) {
        native->on_write2d(0, 0x04C, 2,
                           uint32_t(obj_x_minus_1) << 8 | uint32_t(obj_y_minus_1) << 12);
    }

    void render(uint32_t lines) {
        // GPU::StartHBlank calls DrawSprites(line+1): sprite zero is taken at
        // the frame reset, then each following line is taken one line ahead.
        nds->GPU.VCount = 262;
        native->on_start_scanline(262);
        native->on_pre_draw(true);  // three calls flush the DISPCNT enable latches
        native->on_pre_draw(true);
        native->on_pre_draw(true);
        native->DrawSprites(0);
        for (uint32_t line = 0; line < lines; line++) {
            nds->GPU.VCount = uint16_t(line);
            native->on_start_scanline(uint16_t(line));
            native->on_pre_draw(false);
            native->DrawScanline(line);
            if (line < 191) native->DrawSprites(line + 1);
            native->flush();
        }
        native->SwapBuffers();  // present the buffer just drawn
    }

    const uint32_t* bottom() const {
        void* top = nullptr;
        void* bottom = nullptr;
        if (!native->GetFramebuffers(&top, &bottom)) return nullptr;
        return static_cast<const uint32_t*>(bottom);  // engine A without screen swap
    }
};

bool pixel(Fixture& f, const char* test, uint32_t x, uint32_t y, uint32_t want) {
    const uint32_t* fb = f.bottom();
    const uint32_t got = fb ? fb[y * 256 + x] : 0;
    if (got == want) return true;
    std::fprintf(stderr, "FAIL %-24s (%u,%u): got %08x, want %08x\n", test, x, y, got, want);
    return false;
}

Outcome unsupported(Fixture& f, const char* feature, const char* test) {
    if (feature[0] && f.native->unsupported() == feature) {
        std::printf("SKIP %-24s (%s falls back on this build)\n", test, feature);
        return Outcome::Skip;
    }
    if (!f.native->unsupported().empty()) {
        std::fprintf(stderr, "FAIL %-24s unexpected fallback: %s\n", test,
                     f.native->unsupported().c_str());
        return Outcome::Fail;
    }
    return Outcome::Pass;
}

Outcome test_normal() {
    constexpr const char* name = "normal_16_colour";
    Fixture f;
    // Eight pixels: indices 1,2,3,1,2,3,1,2 (low nibble first).
    f.tile_row16(1, 0, {0x21, 0x13, 0x32, 0x21});
    f.sprite(0, 0, 16, 1);
    f.render(1);
    if (Outcome o = unsupported(f, "", name); o != Outcome::Pass) return o;

    bool ok = true;
    const std::array<uint32_t, 8> want = {kRed, kGreen, kWhite, kRed, kGreen, kWhite, kRed, kGreen};
    for (uint32_t x = 0; x < want.size(); x++) ok &= pixel(f, name, 16 + x, 0, want[x]);
    ok &= pixel(f, name, 15, 0, kBlue);
    ok &= pixel(f, name, 24, 0, kBlue);
    return ok ? Outcome::Pass : Outcome::Fail;
}

Outcome test_affine() {
    constexpr const char* name = "affine_scale_2x";
    Fixture f;
    f.tile_row16(1, 2, {0x21, 0x13, 0x32, 0x21});
    // PA=PD=0.5, PB=PC=0. At y=0 the source y coordinate is 2.
    // Source x = (output_x - 4)/2 + 4 = output_x/2 + 2, so the
    // eight output pixels duplicate source indices 2,3,4,5 in pairs.
    f.affine(31, 0x0080, 0, 0, 0x0080);
    f.sprite(0, 0x0100, uint16_t(16 | (31u << 9)), 1);
    f.render(1);
    if (Outcome o = unsupported(f, "", name); o != Outcome::Pass) return o;

    bool ok = true;
    const std::array<uint32_t, 8> want = {kWhite, kWhite, kRed, kRed, kGreen, kGreen, kWhite, kWhite};
    for (uint32_t x = 0; x < want.size(); x++) ok &= pixel(f, name, 16 + x, 0, want[x]);
    ok &= pixel(f, name, 15, 0, kBlue);
    ok &= pixel(f, name, 24, 0, kBlue);
    return ok ? Outcome::Pass : Outcome::Fail;
}

Outcome test_mosaic_x() {
    constexpr const char* name = "mosaic_x_2px";
    Fixture f;
    f.tile_row16(1, 0, {0x21, 0x13, 0x32, 0x21});
    f.sprite(0, 1u << 12, 16, 1);
    f.mosaic(1, 0);  // two-pixel X mosaic: repeat indices 1,3,2,1 in pairs
    f.render(1);
    if (Outcome o = unsupported(f, "sprite mosaic", name); o != Outcome::Pass) return o;

    bool ok = true;
    const std::array<uint32_t, 8> want = {kRed, kRed, kWhite, kWhite, kGreen, kGreen, kRed, kRed};
    for (uint32_t x = 0; x < want.size(); x++) ok &= pixel(f, name, 16 + x, 0, want[x]);
    return ok ? Outcome::Pass : Outcome::Fail;
}

Outcome test_mosaic_y() {
    constexpr const char* name = "mosaic_y_2px";
    Fixture f;
    f.solid_tile16(1, {1, 2, 3, 1, 2, 3, 1, 2});
    f.sprite(0, 1u << 12, 16, 1);
    f.mosaic(0, 1);  // lines 0/1 sample row 0; lines 2/3 sample row 2
    f.render(4);
    if (Outcome o = unsupported(f, "sprite mosaic", name); o != Outcome::Pass) return o;

    bool ok = true;
    const std::array<uint32_t, 4> want = {kRed, kRed, kWhite, kWhite};
    for (uint32_t y = 0; y < want.size(); y++) ok &= pixel(f, name, 16, y, want[y]);
    return ok ? Outcome::Pass : Outcome::Fail;
}

Outcome test_obj_window() {
    constexpr const char* name = "obj_window_y_mosaic";
    Fixture f;
    f.solid_tile16(1, {1, 1, 1, 1, 1, 1, 1, 1});  // visible red sprite
    f.solid_tile16(2, {0, 1, 1, 1, 1, 1, 1, 1});  // window row 0 empty, row 1 solid
    f.sprite(0, 0, 16, 1);
    f.sprite(1, uint16_t((2u << 10) | (1u << 12)), 16, 2);
    // Outside OBJ-window: no OBJ. Inside: OBJ enabled. Backdrop is unaffected.
    f.native->on_write2d(0, 0x04A, 2, 0x1000);
    f.native->on_write2d(0, 0x000, 4, kDisplay | kObj | kObj1D | kObjWindowEnable);
    f.mosaic(0, 1);
    f.render(2);
    if (Outcome o = unsupported(f, "OBJ windows", name); o != Outcome::Pass) return o;

    bool ok = true;
    // Mosaic must not apply to OBJ-window sprites: line 1 uses their row 1,
    // opening the window and revealing the normal red sprite underneath.
    ok &= pixel(f, name, 16, 0, kBlue);
    ok &= pixel(f, name, 16, 1, kRed);
    ok &= pixel(f, name, 23, 1, kRed);
    ok &= pixel(f, name, 15, 1, kBlue);
    ok &= pixel(f, name, 24, 1, kBlue);
    return ok ? Outcome::Pass : Outcome::Fail;
}

Outcome test_bitmap() {
    constexpr const char* name = "bitmap_direct_colour";
    Fixture f;
    f.bitmap_pixel(1, 0, 0, 0x801F);
    f.bitmap_pixel(1, 1, 0, 0x83E0);
    f.sprite(0, 3u << 10, 16, 0xF001);  // opaque red/green direct colours
    f.native->on_write2d(0, 0x000, 4, kDisplay | kObj | kObj1D | kBitmap1D);
    f.render(1);
    if (Outcome o = unsupported(f, "bitmap sprites", name); o != Outcome::Pass) return o;

    bool ok = true;
    ok &= pixel(f, name, 16, 0, kRed);
    ok &= pixel(f, name, 17, 0, kGreen);
    ok &= pixel(f, name, 18, 0, kBlue);
    return ok ? Outcome::Pass : Outcome::Fail;
}

Outcome test_bitmap_yflip() {
    constexpr const char* name = "bitmap_yflip";
    Fixture f;
    f.bitmap_pixel(1, 0, 0, 0x801F);
    f.bitmap_pixel(1, 0, 7, 0xFFFF);
    f.sprite(0, 3u << 10, uint16_t(16 | (1u << 13)), 0xF001);
    f.native->on_write2d(0, 0x000, 4, kDisplay | kObj | kObj1D | kBitmap1D);
    f.render(1);
    if (Outcome o = unsupported(f, "bitmap sprites", name); o != Outcome::Pass) return o;
    return pixel(f, name, 16, 0, kWhite) ? Outcome::Pass : Outcome::Fail;
}

Outcome test_bitmap_mosaic_x() {
    constexpr const char* name = "bitmap_mosaic_x";
    Fixture f;
    for (uint32_t x = 0; x < 8; x++) {
        const uint16_t colour = x % 3 == 0 ? 0x801F : (x % 3 == 1 ? 0x83E0 : 0xFFFF);
        f.bitmap_pixel(1, x, 0, colour);
    }
    f.sprite(0, uint16_t((3u << 10) | (1u << 12)), 16, 0xF001);
    f.native->on_write2d(0, 0x000, 4, kDisplay | kObj | kObj1D | kBitmap1D);
    f.mosaic(1, 0);
    f.render(1);
    if (Outcome o = unsupported(f, "bitmap sprites", name); o != Outcome::Pass) return o;

    bool ok = true;
    const std::array<uint32_t, 8> want = {kRed, kRed, kWhite, kWhite, kGreen, kGreen, kRed, kRed};
    for (uint32_t x = 0; x < want.size(); x++) ok &= pixel(f, name, 16 + x, 0, want[x]);
    return ok ? Outcome::Pass : Outcome::Fail;
}

Outcome test_bitmap_mosaic_y() {
    constexpr const char* name = "bitmap_mosaic_y";
    Fixture f;
    f.bitmap_pixel(1, 0, 0, 0x801F);
    f.bitmap_pixel(1, 0, 1, 0x83E0);
    f.sprite(0, uint16_t((3u << 10) | (1u << 12)), 16, 0xF001);
    f.native->on_write2d(0, 0x000, 4, kDisplay | kObj | kObj1D | kBitmap1D);
    f.mosaic(0, 1);
    f.render(2);
    if (Outcome o = unsupported(f, "bitmap sprites", name); o != Outcome::Pass) return o;

    bool ok = true;
    ok &= pixel(f, name, 16, 0, kRed);
    ok &= pixel(f, name, 16, 1, kRed);  // not row 1's green
    return ok ? Outcome::Pass : Outcome::Fail;
}

Outcome test_arm7_vram_write_flush() {
    constexpr const char* name = "arm7_vram_write_flush";
    Fixture f;
    // Map VRAM bank C to ARM7 WRAM (VRAMCNT_C = 0x82) in both GPU and Native2D.
    f.nds->GPU.MapVRAM_CD(2, 0x82);
    // Solid red sprite at (16, 0..1).
    f.solid_tile16(1, {1, 1, 1, 1, 1, 1, 1, 1});
    f.sprite(0, 0, 16, 1);

    // 1. Verify flush hook fires BEFORE GPU.VRAM_C is updated for 8/16/32-bit writes (0x06000000 and 0x06800000).
    struct Probe {
        melonDS::GPU* gpu = nullptr;
        void (*orig_hook)(void*) = nullptr;
        void* orig_ctx = nullptr;
        int calls = 0;
        uint32_t seen_before = 0;
    };
    Probe p{&f.nds->GPU, melonDS::NtrVideoWriteHook, melonDS::NtrVideoWriteCtx, 0, 0};
    auto probe_fn = [](void* raw) {
        auto* pr = static_cast<Probe*>(raw);
        pr->calls++;
        pr->seen_before = pr->gpu->ReadVRAM_ARM7<uint32_t>(0x06000000u);
        if (pr->orig_hook) pr->orig_hook(pr->orig_ctx);
    };
    melonDS::NtrVideoWriteCtx = &p;
    melonDS::NtrVideoWriteHook = probe_fn;

    bool ok = true;
    auto check_write = [&](const char* label, uint32_t addr, uint32_t old_val, auto do_write, uint32_t want_after) {
        p.calls = 0;
        p.seen_before = 0xDEADBEEFu;
        do_write();
        if (p.calls != 1) {
            std::fprintf(stderr, "FAIL %-24s %s: expected 1 flush call, got %d\n", name, label, p.calls);
            ok = false;
        } else if (p.seen_before != old_val) {
            std::fprintf(stderr, "FAIL %-24s %s: flush saw %08x, want old %08x\n", name, label, p.seen_before, old_val);
            ok = false;
        }
        const uint32_t after = f.nds->GPU.ReadVRAM_ARM7<uint32_t>(0x06000000u);
        if (after != want_after) {
            std::fprintf(stderr, "FAIL %-24s %s: after write got %08x, want %08x\n", name, label, after, want_after);
            ok = false;
        }
    };

    check_write("wr32_0600", 0x06000000u, 0x00000000u, [&] { f.nds->ARM7Write32(0x06000000u, 0x11223344u); }, 0x11223344u);
    check_write("wr16_0600", 0x06000000u, 0x11223344u, [&] { f.nds->ARM7Write16(0x06000000u, 0xAABB); }, 0x1122AABBu);
    check_write("wr8_0600",  0x06000000u, 0x1122AABBu, [&] { f.nds->ARM7Write8(0x06000000u, 0xFF); }, 0x1122AAFFu);
    check_write("wr32_0680", 0x06800000u, 0x1122AAFFu, [&] { f.nds->ARM7Write32(0x06800000u, 0x55667788u); }, 0x55667788u);

    melonDS::NtrVideoWriteHook = p.orig_hook;
    melonDS::NtrVideoWriteCtx = p.orig_ctx;

    // 2. Verify pending scanline 0 is actually flushed by ARM7Write32 before a subsequent un-flushed tile overwrite.
    //    If ARM7Write32 did not call NtrVideoWriteHook, line 0 would be drawn with the new green tile instead of red.
    f.nds->GPU.VCount = 262;
    f.native->on_start_scanline(262);
    f.native->on_pre_draw(true);
    f.native->on_pre_draw(true);
    f.native->on_pre_draw(true);
    f.native->DrawSprites(0);
    f.nds->GPU.VCount = 0;
    f.native->on_start_scanline(0);
    f.native->on_pre_draw(false);
    f.native->DrawScanline(0);  // queued, NOT flushed yet

    f.nds->ARM7Write32(0x06000000u, 0xCAFEBABEu);  // MUST flush scanline 0 (red)
    f.solid_tile16(1, {2, 2, 2, 2, 2, 2, 2, 2});   // un-flushed direct mutation to green

    f.nds->GPU.VCount = 1;
    f.native->on_start_scanline(1);
    f.native->on_pre_draw(false);
    f.native->DrawSprites(1);
    f.native->DrawScanline(1);
    f.native->flush();
    f.native->SwapBuffers();

    if (Outcome o = unsupported(f, "", name); o != Outcome::Pass) return o;
    ok &= pixel(f, name, 16, 0, kRed);    // flushed before mutation
    ok &= pixel(f, name, 16, 1, kGreen);  // drawn after mutation
    return ok ? Outcome::Pass : Outcome::Fail;
}

struct Test {
    const char* name;
    Outcome (*run)();
};

}  // namespace

int main() {
    const Test tests[] = {
        {"normal_16_colour", test_normal},
        {"affine_scale_2x", test_affine},
        {"mosaic_x_2px", test_mosaic_x},
        {"mosaic_y_2px", test_mosaic_y},
        {"obj_window_y_mosaic", test_obj_window},
        {"bitmap_direct_colour", test_bitmap},
        {"bitmap_yflip", test_bitmap_yflip},
        {"bitmap_mosaic_x", test_bitmap_mosaic_x},
        {"bitmap_mosaic_y", test_bitmap_mosaic_y},
        {"arm7_vram_write_flush", test_arm7_vram_write_flush},
    };
    int failures = 0;
    int skips = 0;
    for (const Test& test : tests) {
        const Outcome result = test.run();
        if (result == Outcome::Fail) {
            failures++;
            std::fprintf(stderr, "[FAILED] %s\n", test.name);
        } else if (result == Outcome::Skip) {
            skips++;
        } else {
            std::printf("[PASS] %s\n", test.name);
        }
    }
    std::printf("native2d: %d failed, %d skipped, %d passed\n", failures, skips,
                int(std::size(tests)) - failures - skips);
    return failures ? 1 : 0;
}

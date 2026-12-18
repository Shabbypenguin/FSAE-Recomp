// Four Swords Recomp: shared "Sanctuary Stone" UI theme and draw-list ornaments.
#include "ui_theme.hpp"
#include "ui_assets.hpp"
#include <algorithm>
#include <string>
#include <cstdio>

#include <cmath>
#include <cctype>
#include <cstdint>
#include <filesystem>

namespace kq9e {

namespace {
constexpr ImU32 col(int r, int g, int b, int a = 255) {
    return (ImU32)((a << 24) | (b << 16) | (g << 8) | r);
}
constexpr ImU32 kGreen  = col(0x38, 0xA8, 0x56);
constexpr ImU32 kRed    = col(0xCF, 0x44, 0x3C);
constexpr ImU32 kBlue   = col(0x3C, 0x78, 0xD0);
constexpr ImU32 kViolet = col(0x8C, 0x52, 0xC4);
constexpr ImU32 kGold   = col(0xE0, 0xC0, 0x68);
constexpr ImU32 kGemGold = col(0xE2, 0xC1, 0x63);

ImVec4 V(int r, int g, int b) {
    return ImVec4(r / 255.f, g / 255.f, b / 255.f, 1.f);
}
}  // namespace

namespace {
// Glyph range: Basic Latin + Latin-1 Supplement + U+2010..U+2027 (general
// punctuation, includes em dash and bullet). Static so it outlives the atlas.
const ImWchar kGlyphRanges[] = {
    0x0020, 0x007F,
    0x00A0, 0x00FF,
    0x2010, 0x2027,
    0
};

ImFont* g_font_body = nullptr;
ImFont* g_font_heading = nullptr;
ImFont* g_font_title = nullptr;
ImFont* g_font_heading_small = nullptr;
ImFont* g_font_mono = nullptr;
ImFont* g_font_body_small = nullptr;
ImFont* g_font_mono_small = nullptr;
static float g_ui_scale = 1.f;
}  // namespace

void apply_theme() {
    ImGuiStyle& s = ImGui::GetStyle();
    ImVec4* c = s.Colors;

    s.WindowRounding = s.FrameRounding = s.TabRounding = s.ChildRounding =
        s.PopupRounding = s.ScrollbarRounding = s.GrabRounding = 0.f;
    s.WindowBorderSize = 1.f;
    s.FrameBorderSize = 1.f;
    s.TabBarOverlineSize = 2.f;
    s.GrabMinSize = 10.f;

    c[ImGuiCol_WindowBg]        = V(0x17, 0x1C, 0x26);
    c[ImGuiCol_ChildBg]         = V(0x12, 0x16, 0x1F);
    c[ImGuiCol_PopupBg]         = V(0x1B, 0x21, 0x2D);
    c[ImGuiCol_TitleBgActive]   = V(0x1E, 0x25, 0x33);
    c[ImGuiCol_MenuBarBg]       = V(0x14, 0x19, 0x23);
    c[ImGuiCol_FrameBg]         = V(0x0E, 0x12, 0x19);
    c[ImGuiCol_FrameBgHovered]  = V(0x23, 0x2C, 0x3D);
    c[ImGuiCol_FrameBgActive]   = V(0x2C, 0x37, 0x4B);
    c[ImGuiCol_Button]          = V(0x22, 0x2A, 0x3A);
    c[ImGuiCol_ButtonHovered]   = V(0x2F, 0x3B, 0x52);
    c[ImGuiCol_ButtonActive]    = V(0x3B, 0x4A, 0x66);
    c[ImGuiCol_Border]          = V(0x4A, 0x41, 0x2A);
    c[ImGuiCol_Separator]       = V(0x38, 0x33, 0x25);
    c[ImGuiCol_Text]            = V(0xEC, 0xE6, 0xD3);
    c[ImGuiCol_TextDisabled]    = V(0x93, 0x8D, 0x7A);
    c[ImGuiCol_SliderGrab]      = V(0xD4, 0xAF, 0x48);
    c[ImGuiCol_SliderGrabActive] = V(0xE0, 0xC0, 0x68);
    c[ImGuiCol_CheckMark]       = V(0x38, 0xA8, 0x56);

    c[ImGuiCol_Tab]                    = V(0x17, 0x1C, 0x26);
    c[ImGuiCol_TabHovered]             = V(0x2F, 0x3B, 0x52);
    c[ImGuiCol_TabSelected]            = V(0x22, 0x2A, 0x3A);
    c[ImGuiCol_TabSelectedOverline]    = V(0xB8, 0x96, 0x44);
    c[ImGuiCol_TabDimmed]              = V(0x14, 0x19, 0x23);
    c[ImGuiCol_TabDimmedSelected]      = V(0x1B, 0x21, 0x2D);
    c[ImGuiCol_TabDimmedSelectedOverline] = V(0xB8, 0x96, 0x44);
}

void draw_four_colour_rule(ImDrawList* dl, ImVec2 min, float width, float thickness) {
    if (!dl) return;
    const float q = width / 4.f;
    const ImU32 cols[4] = { kGreen, kRed, kBlue, kViolet };
    for (int i = 0; i < 4; i++) {
        ImVec2 a(min.x + q * i, min.y);
        ImVec2 b(min.x + q * (i + 1), min.y + thickness);
        dl->AddRectFilled(a, b, cols[i]);
    }
}

void draw_corner_brackets(ImDrawList* dl, ImVec2 min, ImVec2 max, ImU32 colour) {
    if (!dl) return;
    const float ui = ImGui::GetFontSize() / 13.f;
    const float arm = 12.f * ui;
    const float t = 2.f * ui;
    const ImU32 c = colour;
    // top-left
    dl->AddLine(min, ImVec2(min.x + arm, min.y), c, t);
    dl->AddLine(min, ImVec2(min.x, min.y + arm), c, t);
    // top-right
    dl->AddLine(ImVec2(max.x, min.y), ImVec2(max.x - arm, min.y), c, t);
    dl->AddLine(ImVec2(max.x, min.y), ImVec2(max.x, min.y + arm), c, t);
    // bottom-left
    dl->AddLine(ImVec2(min.x, max.y), ImVec2(min.x + arm, max.y), c, t);
    dl->AddLine(ImVec2(min.x, max.y), ImVec2(min.x, max.y - arm), c, t);
    // bottom-right
    dl->AddLine(max, ImVec2(max.x - arm, max.y), c, t);
    dl->AddLine(max, ImVec2(max.x, max.y - arm), c, t);
}

void draw_compass_emblem(ImDrawList* dl, ImVec2 centre, float size) {
    if (!dl) return;
    // First <svg> in design/preferences-comp.html: 16x16 viewBox.
    const float s = size / 16.f;
    const float ox = centre.x - size * 0.5f;
    const float oy = centre.y - size * 0.5f;
    auto P = [&](float x, float y) { return ImVec2(ox + x * s, oy + y * s); };

    dl->AddQuadFilled(P(8, 1), P(11, 6), P(8, 8), P(5, 6), kGreen);
    dl->AddQuadFilled(P(15, 8), P(10, 11), P(8, 8), P(10, 5), kRed);
    dl->AddQuadFilled(P(8, 15), P(5, 10), P(8, 8), P(11, 10), kBlue);
    dl->AddQuadFilled(P(1, 8), P(6, 5), P(8, 8), P(6, 11), kViolet);
    // Restore the cyclic winner in each shared wedge (precomputed from the
    // same convex intersections used by tools/make_icon.py).
    const ImVec2 green[] = {P(5.375f, 5.375f), P(6, 5), P(8, 8), P(5, 6)};
    const ImVec2 red[] = {P(10.625f, 5.375f), P(11, 6), P(8, 8), P(10, 5)};
    const ImVec2 blue[] = {P(10.625f, 10.625f), P(10, 11), P(8, 8), P(11, 10)};
    const ImVec2 violet[] = {P(5.375f, 10.625f), P(5, 10), P(8, 8), P(6, 11)};
    dl->AddConvexPolyFilled(green, 4, kGreen);
    dl->AddConvexPolyFilled(red, 4, kRed);
    dl->AddConvexPolyFilled(blue, 4, kBlue);
    dl->AddConvexPolyFilled(violet, 4, kViolet);
    dl->AddQuadFilled(P(8, 6), P(10, 8), P(8, 10), P(6, 8), kGemGold);
}

void draw_gem(ImDrawList* dl, ImVec2 centre, float r, ImU32 colour) {
    if (!dl) return;
    dl->AddQuadFilled(
        ImVec2(centre.x, centre.y - r),
        ImVec2(centre.x + r, centre.y),
        ImVec2(centre.x, centre.y + r),
        ImVec2(centre.x - r, centre.y),
        colour);
}

void init_fonts(float ui_scale, const std::filesystem::path& base_dir) {
    g_ui_scale = ui_scale;
    ImGuiIO& io = ImGui::GetIO();
    namespace fs = std::filesystem;
    const fs::path fonts_dir = base_dir / "fonts";
    const fs::path body_path = fonts_dir / "selawk.ttf";
    const fs::path heading_path = fonts_dir / "KQ9EPagella-Bold.ttf";
    const fs::path mono_path = fonts_dir / "Inconsolata-Regular.ttf";

    auto load_font = [&](const fs::path& p, float size) -> ImFont* {
        std::error_code ec;
        if (fs::exists(p, ec)) {
            ImFont* f = io.Fonts->AddFontFromFileTTF(p.string().c_str(), size, nullptr, kGlyphRanges);
            if (!f) std::fprintf(stderr, "[ui] font failed to load: %s (falling back to ImGui default)\n", p.string().c_str());
            return f;
        }
        const std::string asset_path = "fonts/" + p.filename().generic_string();
        if (const ui::Asset* a = ui::find_asset(asset_path)) {
            ImFontConfig cfg;
            cfg.FontDataOwnedByAtlas = false;
            ImFont* f = io.Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(a->data), int(a->size), size, &cfg, kGlyphRanges);
            if (f) return f;
            std::fprintf(stderr, "[ui] embedded font failed to load: %s (falling back to ImGui default)\n", asset_path.c_str());
            return nullptr;
        }
        std::fprintf(stderr, "[ui] font missing: %s (falling back to ImGui default)\n", p.string().c_str());
        return nullptr;
    };

    // Pass 1: load at the base sizes so we can measure the calibration string
    // against the reference width (217 px at scale 1). ImGui's font size is the
    // line height, so a 13 px font renders smaller than 13 px of CSS.
    const float ss = kFontSupersample;
    auto load_pass = [&](float factor, bool set_default) {
        if (ImFont* f = load_font(body_path, std::round(13.f * ui_scale * factor * ss))) {
            g_font_body = f;
            if (set_default) io.FontDefault = f;
        }
        if (!g_font_body && set_default) {
            if (io.Fonts->Fonts.empty()) io.Fonts->AddFontDefault();
            g_font_body = io.Fonts->Fonts.empty() ? nullptr : io.Fonts->Fonts[0];
            if (!g_font_body) {
                io.Fonts->AddFontDefault();
                g_font_body = io.Fonts->Fonts.empty() ? nullptr : io.Fonts->Fonts.back();
            }
            if (g_font_body) io.FontDefault = g_font_body;
        }
        g_font_heading = g_font_body;
        g_font_heading_small = g_font_body;
        g_font_title = g_font_body;
        g_font_mono = g_font_body;
        g_font_body_small = g_font_body;
        g_font_mono_small = g_font_body;

        if (ImFont* f = load_font(heading_path, std::round(13.f * ui_scale * factor * ss * 0.80f)))
            g_font_heading = f;
        if (ImFont* f = load_font(heading_path, std::round(13.f * ui_scale * factor * ss * 0.64f)))
            g_font_heading_small = f;
        else
            g_font_heading_small = g_font_heading;
        if (ImFont* f = load_font(heading_path, std::round(13.f * ui_scale * factor * ss)))
            g_font_title = f;
        else
            g_font_title = g_font_heading;

        if (ImFont* f = load_font(mono_path, std::round(12.f * ui_scale * factor * ss)))
            g_font_mono = f;
        if (ImFont* f = load_font(mono_path, std::round(12.f * ui_scale * factor * ss * 0.85f)))
            g_font_mono_small = f;
        else
            g_font_mono_small = g_font_mono;

        if (ImFont* f = load_font(body_path, std::round(13.f * ui_scale * factor * ss * 0.92f)))
            g_font_body_small = f;
        else
            g_font_body_small = g_font_body;

        if (!g_font_heading) g_font_heading = g_font_body;
        if (!g_font_heading_small) g_font_heading_small = g_font_heading;
        if (!g_font_title) g_font_title = g_font_heading ? g_font_heading : g_font_body;
        if (!g_font_body_small) g_font_body_small = g_font_body;
        if (!g_font_mono) g_font_mono = g_font_body;
        if (!g_font_mono_small) g_font_mono_small = g_font_mono;
        if (set_default && !io.FontDefault) io.FontDefault = g_font_body;
    };

    load_pass(1.f, true);
    io.Fonts->Build();

    float factor = 1.f;
    if (g_font_body) {
        const char* ref_str = "Whole-number scaling only (sharpest)";
        float measured = g_font_body->CalcTextSizeA(g_font_body->FontSize, FLT_MAX, 0.0f, ref_str).x;
        float target = 217.f * ui_scale * ss;
        if (measured > 0.f) {
            factor = target / measured;
            if (factor < 1.15f) factor = 1.15f;
            if (factor > 1.45f) factor = 1.45f;
        }
    }

    // Pass 2: rebuild at the calibrated sizes.
    io.Fonts->Clear();
    g_font_body = nullptr;
    g_font_heading = nullptr;
    g_font_heading_small = nullptr;
    g_font_title = nullptr;
    g_font_mono = nullptr;
    g_font_body_small = nullptr;
    g_font_mono_small = nullptr;
    io.FontDefault = nullptr;
    load_pass(factor, true);
    io.Fonts->Build();
}

ImFont* font_body() { return g_font_body ? g_font_body : ImGui::GetIO().Fonts->Fonts[0]; }
ImFont* font_heading() { return g_font_heading ? g_font_heading : font_body(); }
ImFont* font_title() { return g_font_title ? g_font_title : font_heading(); }
ImFont* font_heading_small() { return g_font_heading_small ? g_font_heading_small : font_heading(); }
ImFont* font_mono() { return g_font_mono ? g_font_mono : font_body(); }
ImFont* font_body_small() { return g_font_body_small ? g_font_body_small : font_body(); }
ImFont* font_mono_small() { return g_font_mono_small ? g_font_mono_small : font_mono(); }
float ui_scale() { return g_ui_scale; }
float font_supersample() { return kFontSupersample; }

void heading_small_caps(const char* text, bool title) {
    if (!text) return;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* full = title ? font_title() : font_heading();
    ImFont* small = title ? font_heading() : font_heading_small();
    const float full_size = full->FontSize;
    (void)small;
    const float ui = full_size / 14.f;
    ImVec2 pos = ImGui::GetCursorScreenPos();
    float x = pos.x;
    const float y = pos.y;
    for (const char* p = text; *p; ) {
        // Decode one UTF-8 codepoint.
        unsigned char b0 = static_cast<unsigned char>(*p);
        uint32_t cp = b0;
        int len = 1;
        if (b0 < 0x80) {
            cp = b0; len = 1;
        } else if ((b0 & 0xE0) == 0xC0 && (static_cast<unsigned char>(p[1]) & 0xC0) == 0x80) {
            cp = (b0 & 0x1F);
            cp = (cp << 6) | (static_cast<unsigned char>(p[1]) & 0x3F);
            len = 2;
        } else if ((b0 & 0xF0) == 0xE0 && (static_cast<unsigned char>(p[1]) & 0xC0) == 0x80 &&
                   (static_cast<unsigned char>(p[2]) & 0xC0) == 0x80) {
            cp = (b0 & 0x0F);
            cp = (cp << 6) | (static_cast<unsigned char>(p[1]) & 0x3F);
            cp = (cp << 6) | (static_cast<unsigned char>(p[2]) & 0x3F);
            len = 3;
        } else if ((b0 & 0xF8) == 0xF0 && (static_cast<unsigned char>(p[1]) & 0xC0) == 0x80 &&
                   (static_cast<unsigned char>(p[2]) & 0xC0) == 0x80 && (static_cast<unsigned char>(p[3]) & 0xC0) == 0x80) {
            cp = (b0 & 0x07);
            cp = (cp << 6) | (static_cast<unsigned char>(p[1]) & 0x3F);
            cp = (cp << 6) | (static_cast<unsigned char>(p[2]) & 0x3F);
            cp = (cp << 6) | (static_cast<unsigned char>(p[3]) & 0x3F);
            len = 4;
        } else {
            cp = b0; len = 1;
        }

        if (cp == 0x20) {  // space
            x += full_size * 0.35f;
            p += len;
            continue;
        }

        // Decide whether this is a lowercase letter that becomes small caps, and the codepoint
        // to actually render (uppercase counterpart for lowercase letters).
        bool lower = false;
        uint32_t render_cp = cp;
        if (cp >= 'a' && cp <= 'z') {
            lower = true; render_cp = cp - 32;
        } else if (cp >= 0x00E0 && cp <= 0x00FF && cp != 0x00F7) {
            if (cp == 0x00DF) {  // ß: no simple uppercase; render as-is in the full font
                lower = false; render_cp = cp;
            } else {
                lower = true; render_cp = cp - 0x20;
            }
        }
        // everything else (ASCII uppercase, Latin-1 uppercase, symbols, ß, ×, ÷) renders as-is in full font

        ImFont* f = lower ? small : full;
        const float size = f->FontSize;

        // Encode render_cp as UTF-8 into buf.
        char buf[8];
        int n = 0;
        if (render_cp < 0x80) {
            buf[n++] = static_cast<char>(render_cp);
        } else if (render_cp < 0x800) {
            buf[n++] = static_cast<char>(0xC0 | (render_cp >> 6));
            buf[n++] = static_cast<char>(0x80 | (render_cp & 0x3F));
        } else if (render_cp < 0x10000) {
            buf[n++] = static_cast<char>(0xE0 | (render_cp >> 12));
            buf[n++] = static_cast<char>(0x80 | ((render_cp >> 6) & 0x3F));
            buf[n++] = static_cast<char>(0x80 | (render_cp & 0x3F));
        } else {
            buf[n++] = static_cast<char>(0xF0 | (render_cp >> 18));
            buf[n++] = static_cast<char>(0x80 | ((render_cp >> 12) & 0x3F));
            buf[n++] = static_cast<char>(0x80 | ((render_cp >> 6) & 0x3F));
            buf[n++] = static_cast<char>(0x80 | (render_cp & 0x3F));
        }
        buf[n] = 0;

        ImVec2 ts = f->CalcTextSizeA(size, FLT_MAX, 0.0f, buf);
        const float ypos = lower ? y + (full_size - size) : y;
        dl->AddText(f, size, ImVec2(x, ypos), IM_COL32(0xE2, 0xC1, 0x63, 255), buf);
        x += ts.x;
        p += len;
    }
    const float rule_start = x + 8.f * ui;
    const float rule_end = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    const float rule_y = y + full_size * 0.5f;
    if (rule_end > rule_start)
        dl->AddLine(ImVec2(rule_start, rule_y), ImVec2(rule_end, rule_y), IM_COL32(0x38, 0x33, 0x25, 255), 1.f * ui);
    ImGui::Dummy(ImVec2(0.f, full_size + 4.f * ui));
}



bool begin_themed_window(const char* id, const char* title, bool* open,
                         ImVec2 default_size, ImGuiWindowFlags extra,
                         const char* title_tag,
                         ImGuiCond size_cond) {
    if (default_size.x > 0.f || default_size.y > 0.f) {
        if (default_size.x <= 0.f) default_size.x = ImGui::GetFontSize() * 44.f;
        if (default_size.y <= 0.f) default_size.y = 0.f;
        ImGui::SetNextWindowSize(default_size, size_cond);
    }
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const float max_w = std::max(1.f, vp->WorkSize.x - 16.f);
    const float max_h = std::max(1.f, vp->WorkSize.y - 16.f);
    ImGui::SetNextWindowSizeConstraints(ImVec2(std::min(default_size.x * 0.8f, max_w), std::min(200.f, max_h)),
                                       ImVec2(std::min(default_size.x * 1.2f, max_w), max_h));
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoTitleBar | extra;
    if (!ImGui::Begin(id, open, flags)) {
        ImGui::End();
        return false;
    }
    const float em = ImGui::GetFontSize();
    const float ui = em / 13.f;
    ImVec2 wpos = ImGui::GetWindowPos();
    ImVec2 wsz = ImGui::GetWindowSize();
    const ImVec2 min_pos = vp->WorkPos;
    const ImVec2 max_pos(vp->WorkPos.x + std::max(0.f, vp->WorkSize.x - wsz.x),
                         vp->WorkPos.y + std::max(0.f, vp->WorkSize.y - wsz.y));
    const ImVec2 clamped_pos(std::clamp(wpos.x, min_pos.x, max_pos.x),
                             std::clamp(wpos.y, min_pos.y, max_pos.y));
    if (clamped_pos.x != wpos.x || clamped_pos.y != wpos.y) {
        ImGui::SetWindowPos(clamped_pos, ImGuiCond_Always);
        wpos = clamped_pos;
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImDrawList* fg = ImGui::GetForegroundDrawList();
    const float title_h = em * 2.46f;
    dl->AddRectFilled(wpos, ImVec2(wpos.x + wsz.x, wpos.y + title_h), IM_COL32(0x1E, 0x25, 0x33, 255));

    const float close_sz = std::max(24.f * ui, 24.f);
    ImGui::SetCursorPos(ImVec2(0.f, 0.f));
    ImGui::InvisibleButton("##titlebar", ImVec2(wsz.x - close_sz, title_h));
    if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left))
        ImGui::SetWindowPos(ImVec2(ImGui::GetWindowPos().x + ImGui::GetIO().MouseDelta.x,
                                  ImGui::GetWindowPos().y + ImGui::GetIO().MouseDelta.y));

    ImGui::SetCursorPos(ImVec2(wsz.x - close_sz, (title_h - close_sz) * 0.5f));
    if (open) {
        ImGui::InvisibleButton("##close", ImVec2(close_sz, close_sz));
        const bool hovered = ImGui::IsItemHovered();
        if (hovered) {
            ImDrawList* dl2 = ImGui::GetWindowDrawList();
            ImVec2 rmin = ImGui::GetItemRectMin();
            ImVec2 rmax = ImGui::GetItemRectMax();
            dl2->AddRectFilled(rmin, rmax, IM_COL32(0x2F, 0x3B, 0x52, 255));
        }
        ImVec2 cmin = ImGui::GetItemRectMin();
        ImVec2 cmax = ImGui::GetItemRectMax();
        ImDrawList* dl2 = ImGui::GetWindowDrawList();
        const ImU32 xcol = hovered ? IM_COL32(0xE2, 0xC1, 0x63, 255) : IM_COL32(0x93, 0x8D, 0x7A, 255);
        dl2->AddText(nullptr, em, ImVec2(cmin.x + (close_sz - em) * 0.5f, cmin.y + (close_sz - em) * 0.5f), xcol, "x");
        if (ImGui::IsItemClicked() || (hovered && ImGui::IsMouseReleased(0))) {
            *open = false;
        }
    }

    const float title_font_size = kq9e::font_title()->FontSize;
    const float title_y = wpos.y + (title_h - title_font_size) * 0.5f;
    dl->AddText(kq9e::font_title(), title_font_size, ImVec2(wpos.x + 34.f * ui, title_y),
                IM_COL32(0xE2, 0xC1, 0x63, 255), title);
    if (title_tag) {
        float title_w = kq9e::font_title()->CalcTextSizeA(title_font_size, FLT_MAX, 0.0f, title).x;
        const float tag_font_size = kq9e::font_mono()->FontSize;
        const float tag_w = kq9e::font_mono()->CalcTextSizeA(tag_font_size, FLT_MAX, 0.0f, title_tag).x;
        const float tag_x = wpos.x + 34.f * ui + title_w + 8.f * ui;
        // Only render the tag when it fits before the close button, so long translations
        // don't clip it into the title bar.
        if (tag_x + tag_w <= wpos.x + wsz.x - close_sz - 4.f * ui) {
            const float tag_y = wpos.y + (title_h - tag_font_size) * 0.5f;
            dl->AddText(kq9e::font_mono(), tag_font_size, ImVec2(tag_x, tag_y),
                        IM_COL32(0x93, 0x8D, 0x7A, 255), title_tag);
        }
    }
    ImGui::SetCursorPos(ImVec2(ImGui::GetStyle().WindowPadding.x, title_h + ImGui::GetStyle().WindowPadding.y));

    kq9e::draw_compass_emblem(fg, ImVec2(wpos.x + 14.f * ui, wpos.y + title_h * 0.5f), 16.f * ui);
    kq9e::draw_four_colour_rule(fg, ImVec2(wpos.x, wpos.y + title_h), wsz.x, 2.f * ui);
    kq9e::draw_corner_brackets(fg, wpos, ImVec2(wpos.x + wsz.x, wpos.y + wsz.y));
    return true;
}

void end_themed_window() {
    ImGui::End();
}

void begin_section(const char* small_caps_title, bool fill) {
    const float em = ImGui::GetFontSize();
    const float ui = em / 13.f;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.f * ui, 8.f * ui));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8.f * ui, 6.f * ui));
    ImGui::PushID(small_caps_title ? small_caps_title : "section");
    const ImGuiChildFlags flags = ImGuiChildFlags_Borders |
                                  (fill ? ImGuiChildFlags_None : ImGuiChildFlags_AutoResizeY);
    if (ImGui::BeginChild("##section", ImVec2(0, 0), flags)) {
        kq9e::heading_small_caps(small_caps_title ? small_caps_title : "");
    }
}

void end_section() {
    ImGui::EndChild();
    ImGui::PopID();
    ImGui::PopStyleVar(2);
}

bool primary_button(const char* label, ImVec2 size) {
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0x1F / 255.f, 0x38 / 255.f, 0x26 / 255.f, 1.f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0x2B / 255.f, 0x4F / 255.f, 0x35 / 255.f, 1.f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0x3B / 255.f, 0x4A / 255.f, 0x66 / 255.f, 1.f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0xE0 / 255.f, 0xC0 / 255.f, 0x68 / 255.f, 1.f));
    bool r = ImGui::Button(label, size);
    ImGui::PopStyleColor(4);
    return r;
}

bool danger_button(const char* label, ImVec2 size) {
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0x26 / 255.f, 0x15 / 255.f, 0x18 / 255.f, 1.f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0x3A / 255.f, 0x1F / 255.f, 0x22 / 255.f, 1.f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0x4A / 255.f, 0x26 / 255.f, 0x2A / 255.f, 1.f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0xCF / 255.f, 0x44 / 255.f, 0x3C / 255.f, 1.f));
    bool r = ImGui::Button(label, size);
    ImGui::PopStyleColor(4);
    return r;
}

}  // namespace kq9e

// Four Swords Recomp: shared "Sanctuary Stone" UI theme and draw-list ornaments.
// Central source of truth for ImGui colours and the recurring Four-Swords
// decorative primitives (four-colour rule, corner brackets, compass emblem, gem).
#pragma once

#include <filesystem>

#include "imgui.h"

namespace kq9e {

// Apply the Sanctuary Stone palette and rounding to the current ImGui context.
void apply_theme();

// Load the bundled UI fonts (Selawik body, KQ9E Pagella Bold headings,
// Inconsolata mono) from fonts/ next to the executable into the current ImGui
// font atlas at `ui_scale` times their base pixel sizes. Falls back to
// ImGui's default font (and logs a clear message) when a file is missing.
// Call once after ImGui::CreateContext.
void init_fonts(float ui_scale, const std::filesystem::path& base_dir);
float ui_scale();

// Supersample factor for the font atlas (bake glyphs at 2x, display at 1x).
constexpr float kFontSupersample = 2.0f;
float font_supersample();

// Accessors for the loaded fonts (never null: fall back to the default font).
ImFont* font_body();
ImFont* font_heading();
ImFont* font_title();
ImFont* font_heading_small();
ImFont* font_mono();
ImFont* font_body_small();
ImFont* font_mono_small();

// Section/title heading in small caps: uppercase letters at full heading size,
// the original lowercase letters as uppercase at ~80% size, followed by a
// hairline rule to the end of the row.
void heading_small_caps(const char* text, bool title = false);

// Horizontal four-colour rule (green, red, blue, violet), equal quarters.
void draw_four_colour_rule(ImDrawList* dl, ImVec2 min, float width, float thickness);

// Gold L-shaped brackets at each corner of the given rectangle.
void draw_corner_brackets(ImDrawList* dl, ImVec2 min, ImVec2 max, ImU32 colour = IM_COL32(0xE0,0xC0,0x68,255));

// Five-quad compass emblem, centred at `centre`, fitting in a `size` square.
void draw_compass_emblem(ImDrawList* dl, ImVec2 centre, float size);

// Small rotated diamond (gem) centred at `centre` with radius `r`.
void draw_gem(ImDrawList* dl, ImVec2 centre, float r, ImU32 colour);


// Shared window chrome: title bar with compass emblem + small-caps title, close
// button, four-colour rule, gold border and corner brackets. Returns false when
// the window is collapsed/closed (same contract as ImGui::Begin).
bool begin_themed_window(const char* id, const char* title, bool* open,
                         ImVec2 default_size, ImGuiWindowFlags extra = 0,
                         const char* title_tag = nullptr,
                         ImGuiCond size_cond = ImGuiCond_FirstUseEver);
void end_themed_window();

// Bordered child section with a small-caps heading and a trailing hairline rule.
void begin_section(const char* small_caps_title, bool fill = false);
void end_section();

// Button styles used by the dialogs and list rows.
bool primary_button(const char* label, ImVec2 size = ImVec2(0, 0));
bool danger_button(const char* label, ImVec2 size = ImVec2(0, 0));

// Smaller monospace font for dense readouts (~0.78x of font_mono()). Never null.
ImFont* font_mono_small();
}  // namespace kq9e

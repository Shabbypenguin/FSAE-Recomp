#pragma once

#include <string_view>
#include <vector>
#include <array>
#include <string>
#include "imgui.h"
#include "online_ui.hpp"
#include "console_ui_logic.hpp"

namespace kq9e::console_ui {

struct LayoutStats { int overlaps = 0, text_outside = 0, outside_safe = 0; };
enum class PrefTab : int { Video = 0, Audio, Controls, General, Count };
enum class PrefRowType : int { Toggle, Choice, Slider, Text, Button, Info };
struct PrefRow {
    PrefRowType type = PrefRowType::Info;
    std::string label;
    std::string value;
    int percent = 0;
    std::string help;
};
struct PrefScreenState { int tab = int(PrefTab::General); int selection = 0; int scroll = 0; };
struct PrefInput {
    int tab_delta = 0;
    int move = 0;
    int adjust = 0;
    bool confirm = false;
    bool back = false;
};
struct PrefEvents {
    int activate_row = -1;
    int adjust_row = -1;
    int adjust_delta = 0;
    bool back = false;
};
void set_input_hints(InputSource source, ControllerFamily family,
                     const std::array<std::string, kq9e::BtnCount>& keyboard_keys);
std::string screen_swap_hint(std::string_view keyboard_binding);
void draw_backdrop(ImDrawList* dl, ImVec2 origin, ImVec2 size, float scale);
void draw_setup_hints(ImDrawList* dl, ImVec2 origin, ImVec2 size, float scale, bool building);
bool quit_card_mouse_down(int selection);
enum class OnlineDialog { None, Relays, RelayForm, CreateRoom, Password, LeaveRoom, DeleteRelay };
struct OnlineDialogState {
    OnlineDialog dialog = OnlineDialog::None;
    int selection = 0, focus = 0, applied_focus = -1, edit_index = -1;
    std::array<char, 48> relay_name{};
    std::array<char, 128> relay_host{};
    std::array<char, 6> relay_port{"27400"};
    std::array<char, 17> room_name{};
    std::array<char, 33> password{};
    std::string error;
    std::string prior_notice;
    bool request_sent = false;
    uint32_t request_started_ms = 0;
    bool field_active = false;
    std::array<char, 201> chat{};
    int chat_scroll = 0;
    bool chat_editing = false;
};

Action draw(int& selection, float quit_progress, std::string_view update_notice = {},
            std::string_view update_url = {});
LayoutStats last_layout_stats();
// Effective ImGui window font scale / line height for console pages whose layout sizes scale with
// `layout_scale` = min(viewport.x/1280, viewport.y/800). The default ImGui font is already baked at
// ui_scale(), so the window scale is divided by ui_scale() to avoid scaling twice at 4K.
float widget_font_scale(float layout_scale);
float widget_line_height(float layout_scale);
PrefEvents draw_preferences(PrefScreenState& state, const PrefInput& in,
                           const std::vector<PrefRow>& rows,
                           std::string_view update_notice, std::string_view update_url,
                           float bottom_inset = 0.f);
void draw_online(const OnlineSnapshot& snapshot, int& selection);
LayoutStats draw_online_room(const OnlineSnapshot& snapshot, OnlineDialogState& state,
                             std::string_view chat_text, float bottom_inset = 0.f);
LayoutStats draw_online_dialog(const OnlineSnapshot& snapshot, OnlineDialogState& state,
                               float bottom_inset = 0.f);

}  // namespace kq9e::console_ui

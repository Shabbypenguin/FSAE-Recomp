#pragma once

#include <string_view>
#include <array>
#include <string>
#include "online_ui.hpp"
#include "console_ui_logic.hpp"

namespace kq9e::console_ui {

struct LayoutStats { int overlaps = 0, text_outside = 0; };
void set_input_hints(InputSource source, ControllerFamily family,
                     const std::array<std::string, kq9e::BtnCount>& keyboard_keys);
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
void draw_online(const OnlineSnapshot& snapshot, int& selection);
LayoutStats draw_online_room(const OnlineSnapshot& snapshot, OnlineDialogState& state,
                             std::string_view chat_text);
LayoutStats draw_online_dialog(const OnlineSnapshot& snapshot, OnlineDialogState& state);

}  // namespace kq9e::console_ui

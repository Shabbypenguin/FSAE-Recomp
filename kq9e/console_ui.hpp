#pragma once

#include <string_view>
#include <array>
#include "online_ui.hpp"

namespace kq9e::console_ui {

enum class Action { None, Play, Online, Preferences, Quit };
struct LayoutStats { int overlaps = 0, text_outside = 0; };
enum class OnlineDialog { None, Relays, RelayForm, CreateRoom, Password };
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
    bool field_active = false;
};

Action draw(int& selection, float quit_progress, std::string_view update_notice = {},
            std::string_view update_url = {});
LayoutStats last_layout_stats();
void draw_online(const OnlineSnapshot& snapshot, int& selection);
LayoutStats draw_online_dialog(const OnlineSnapshot& snapshot, OnlineDialogState& state);

}  // namespace kq9e::console_ui

#pragma once

#include <string_view>
#include "online_ui.hpp"

namespace kq9e::console_ui {

enum class Action { None, Play, Online, Preferences, Quit };
struct LayoutStats { int overlaps = 0, text_outside = 0; };

Action draw(int& selection, float quit_progress, std::string_view update_notice = {},
            std::string_view update_url = {});
LayoutStats last_layout_stats();
void draw_online(const OnlineSnapshot& snapshot, int& selection);

}  // namespace kq9e::console_ui

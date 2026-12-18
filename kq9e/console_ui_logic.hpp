#pragma once

#include <array>
#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace kq9e::console_ui {

enum class Action { None, Play, Online, Preferences, Quit };
enum class Item : int { Play, Online, Preferences, Quit, Count };
constexpr Action action_for_item(int item) {
    switch(item) {
    case 0: return Action::Play;
    case 1: return Action::Online;
    case 2: return Action::Preferences;
    case 3: return Action::Quit;
    default: return Action::None;
    }
}
constexpr float card_height(float height, bool) { return height; }
constexpr float card_y(float top, int row, float height, float gap, bool) {
    return top+row*(height+gap);
}

enum class ControllerFamily { Generic, Xbox, PlayStation, Nintendo };
enum class ControllerKind { Xbox360, XboxOne, Ps3, Ps4, Ps5, SwitchPro,
                            SwitchJoyconLeft, SwitchJoyconRight, SwitchJoyconPair, Unknown };
enum class FacePosition { South, East, West, North };
enum class ConsoleButton { Confirm, Back, X, Y };
enum class InputSource { Keyboard, Mouse, Gamepad };
enum class RelayState { Unreachable, Connecting, Connected };
constexpr RelayState relay_state(bool socket_open, bool open_failed, bool heard_reply,
                                 uint64_t silent_ms, uint64_t timeout_ms = 5000) {
    if (!socket_open || open_failed || silent_ms > timeout_ms) return RelayState::Unreachable;
    return heard_reply ? RelayState::Connected : RelayState::Connecting;
}
constexpr std::string_view refresh_hint(InputSource source) {
    return source == InputSource::Gamepad ? "Select" : "R";
}
constexpr ControllerFamily classify_controller(ControllerKind kind) {
    switch(kind) {
    case ControllerKind::Xbox360: case ControllerKind::XboxOne: return ControllerFamily::Xbox;
    case ControllerKind::Ps3: case ControllerKind::Ps4: case ControllerKind::Ps5: return ControllerFamily::PlayStation;
    case ControllerKind::SwitchPro: case ControllerKind::SwitchJoyconLeft:
    case ControllerKind::SwitchJoyconRight: case ControllerKind::SwitchJoyconPair: return ControllerFamily::Nintendo;
    default: return ControllerFamily::Generic;
    }
}
constexpr ConsoleButton console_button_for_face(ControllerFamily family, FacePosition face) {
    if(family==ControllerFamily::Nintendo) {
        switch(face) {
        case FacePosition::East: return ConsoleButton::Confirm;
        case FacePosition::South: return ConsoleButton::Back;
        case FacePosition::North: return ConsoleButton::X;
        case FacePosition::West: return ConsoleButton::Y;
        }
    } else {
        switch(face) {
        case FacePosition::South: return ConsoleButton::Confirm;
        case FacePosition::East: return ConsoleButton::Back;
        case FacePosition::West: return ConsoleButton::X;
        case FacePosition::North: return ConsoleButton::Y;
        }
    }
    return ConsoleButton::Confirm;
}
constexpr std::string_view button_label(ControllerFamily family, ConsoleButton button) {
    if(family==ControllerFamily::PlayStation) {
        switch(button) {
        case ConsoleButton::Confirm: return "Cross";
        case ConsoleButton::Back: return "Circle";
        case ConsoleButton::X: return "Square";
        case ConsoleButton::Y: return "Triangle";
        }
    }
    switch(button) {
    case ConsoleButton::Confirm: return "A";
    case ConsoleButton::Back: return "B";
    case ConsoleButton::X: return "X";
    case ConsoleButton::Y: return "Y";
    }
    return "?";
}

constexpr uint32_t kCaptureCancelHoldMs = 2500;
struct CaptureCancelHold {
    uint32_t started_ms = 0;
    bool down = false;
    bool update(bool is_down, uint32_t now_ms) {
        if (!is_down) {
            down = false;
            started_ms = 0;
            return false;
        }
        if (!down) {
            down = true;
            started_ms = now_ms;
            return false;
        }
        return uint32_t(now_ms - started_ms) >= kCaptureCancelHoldMs;
    }
    float progress(uint32_t now_ms) const {
        return down ? std::clamp(float(uint32_t(now_ms - started_ms)) /
                                 float(kCaptureCancelHoldMs), 0.f, 1.f) : 0.f;
    }
};

struct LinkColour {
    uint8_t r, g, b;
};

inline constexpr std::array<LinkColour, int(Item::Count)> kLinkColours{{
    {0x38, 0xA8, 0x56}, {0xCF, 0x44, 0x3C}, {0x3C, 0x78, 0xD0}, {0x8C, 0x52, 0xC4}}};
constexpr LinkColour chat_speaker_colour(std::string_view who,
                                         const std::array<std::string, 4>& seat_names) {
    for (size_t seat = 0; seat < seat_names.size(); ++seat) {
        if (!who.empty() && who == seat_names[seat]) {
            const LinkColour c = kLinkColours[seat];
            return c;
        }
    }
    return {86, 67, 37};
}
constexpr int wrap_selection(int value) {
    const int count = int(Item::Count);
    return (value % count + count) % count;
}
constexpr int clamp_room_selection(int value, int count) {
    return count <= 0 ? 0 : (value < 0 ? 0 : (value >= count ? count - 1 : value));
}
constexpr int wrap_dialog_selection(int value, int count) {
    return count <= 0 ? 0 : (value % count + count) % count;
}
constexpr int step_dialog_field(int value, int delta, int count) {
    return count <= 1 ? 0 : wrap_dialog_selection(value + delta, count);
}
constexpr int step_dialog_selection(int value, int delta, int count) {
    return wrap_dialog_selection(value + delta, count);
}
constexpr int step_clamped_selection(int value, int delta, int count) {
    return clamp_room_selection(value + delta, count);
}
constexpr int step_prefs_tab(int tab, int delta) {
    return wrap_dialog_selection(tab + delta, 4);
}
constexpr int step_prefs_selection(int selection, int delta, int count) {
    return step_clamped_selection(selection, delta, count);
}
constexpr int prefs_scroll(int scroll, int selection, int count, int visible) {
    visible = std::max(1, visible);
    scroll = std::clamp(scroll, 0, std::max(0, count - visible));
    if (selection < scroll) scroll = selection;
    else if (selection >= scroll + visible) scroll = selection - visible + 1;
    return std::clamp(scroll, 0, std::max(0, count - visible));
}
constexpr int step_prefs_slider(int value, int delta, int minimum, int maximum) {
    return std::clamp(value + delta * 5, minimum, maximum);
}
constexpr int step_prefs_option(int value, int delta, int count) {
    return step_dialog_field(value, delta, count);
}
constexpr bool relay_delete_needs_confirmation(int relay_count) {
    return relay_count > 1;
}
// Shown when the player tries to edit or delete a relay that came from the project's relay list.
constexpr const char* kOfficialRelayNotice = "Official relays are updated automatically.";
enum class RequestProgress { Pending, Succeeded, Failed, TimedOut };
constexpr RequestProgress request_progress(bool in_room, std::string_view notice,
                                           std::string_view prior_notice,
                                           uint32_t now_ms, uint32_t started_ms,
                                           uint32_t timeout_ms = 3000) {
    if (in_room) return RequestProgress::Succeeded;
    if (!notice.empty() && notice != prior_notice) return RequestProgress::Failed;
    return uint32_t(now_ms - started_ms) >= timeout_ms
        ? RequestProgress::TimedOut : RequestProgress::Pending;
}
constexpr bool has_non_space(std::string_view value) {
    for (char c : value) if (c != ' ' && c != '\t' && c != '\r' && c != '\n') return true;
    return false;
}
constexpr bool valid_relay_form(std::string_view name, std::string_view host, int port) {
    return has_non_space(name) && has_non_space(host) && port >= 1 && port <= 65535;
}
inline std::vector<std::string> wrap_chat_text(std::string_view text, size_t columns) {
    columns = std::max<size_t>(1, columns);
    std::vector<std::string> lines;
    std::string line, word;
    const auto flush_word = [&] {
        while (!word.empty()) {
            const size_t room = line.empty() ? columns : columns - line.size() - 1;
            if (!line.empty() && room == 0) {
                lines.push_back(std::move(line));
                line.clear();
                continue;
            }
            if (word.size() <= room) {
                if (!line.empty()) line.push_back(' ');
                line += word;
                word.clear();
            } else if (!line.empty()) {
                lines.push_back(std::move(line));
                line.clear();
            } else {
                lines.push_back(word.substr(0, columns));
                word.erase(0, columns);
            }
        }
    };
    for (char c : text) {
        if (c == '\n') {
            flush_word();
            lines.push_back(std::move(line));
            line.clear();
        } else if (c == ' ' || c == '\t') {
            flush_word();
        } else {
            word.push_back(c);
        }
    }
    flush_word();
    if (!line.empty() || lines.empty()) lines.push_back(std::move(line));
    return lines;
}
constexpr int clamp_chat_scroll(int scroll_from_bottom, int total, int visible) {
    return std::clamp(scroll_from_bottom, 0, std::max(0, total - visible));
}
constexpr int chat_slice_start(int total, int visible, int scroll_from_bottom) {
    const int back = clamp_chat_scroll(scroll_from_bottom, total, visible);
    return std::max(0, total - std::max(0, visible) - back);
}
constexpr bool console_online_blocks_game(bool console_ui_enabled, bool online_page_open) {
    return console_ui_enabled && online_page_open;
}

enum class RoomButton { A, X, Y, B, Enter, Escape, PageUp, PageDown };
enum class RoomAction { None, Launch, StartChat, SendChat, CancelChat, AskLeave, ConfirmLeave,
                        CancelLeave, Home, ScrollChatUp, ScrollChatDown };
struct RoomControlState { bool chat_editing = false, leave_confirm = false; };
constexpr RoomAction room_button(RoomControlState& state, RoomButton button) {
    if (state.leave_confirm) {
        if (button == RoomButton::A || button == RoomButton::Enter) {
            state.leave_confirm = false;
            return RoomAction::ConfirmLeave;
        }
        if (button == RoomButton::B || button == RoomButton::Escape) {
            state.leave_confirm = false;
            return RoomAction::CancelLeave;
        }
        return RoomAction::None;
    }
    if (state.chat_editing) {
        if (button == RoomButton::A || button == RoomButton::Enter) {
            state.chat_editing = false;
            return RoomAction::SendChat;
        }
        if (button == RoomButton::B || button == RoomButton::Escape) {
            state.chat_editing = false;
            return RoomAction::CancelChat;
        }
        return RoomAction::None;
    }
    switch (button) {
    case RoomButton::A: return RoomAction::Launch;
    case RoomButton::X: state.chat_editing = true; return RoomAction::StartChat;
    case RoomButton::Y: state.leave_confirm = true; return RoomAction::AskLeave;
    case RoomButton::B: return RoomAction::Home;
    case RoomButton::PageUp: return RoomAction::ScrollChatUp;
    case RoomButton::PageDown: return RoomAction::ScrollChatDown;
    default: return RoomAction::None;
    }
}

struct ChordEvents {
    bool online = false;
    bool flip_screen = false;
    bool return_home = false;
    bool quit = false;
    float quit_progress = 0.f;
};

struct ChordState {
    bool r3_was_down = false;
    bool triggers_was_down = false;
    bool start_select_fired = false;
    bool quit_fired = false;
    uint64_t r3_last_event_ns = 0;
    uint64_t start_select_since = 0;

    ChordEvents update(bool r3, bool left_trigger, bool right_trigger, bool start, bool select,
                       bool quit_confirm, uint64_t now_ns) {
        ChordEvents events;
        events.online = r3 && !r3_was_down &&
                        (!r3_last_event_ns || now_ns - r3_last_event_ns >= 100'000'000ull);
        if (events.online) r3_last_event_ns = now_ns ? now_ns : 1;
        r3_was_down = r3;

        const bool triggers = left_trigger && right_trigger;
        events.flip_screen = triggers && !triggers_was_down;
        triggers_was_down = triggers;

        const bool menu_chord = start && select;
        if (!menu_chord) {
            start_select_since = 0;
            start_select_fired = false;
        } else if (!start_select_since) {
            start_select_since = now_ns ? now_ns : 1;
        } else if (!start_select_fired && now_ns - start_select_since >= 500'000'000ull) {
            start_select_fired = true;
            events.return_home = true;
        }

        if (!quit_confirm) {
            quit_fired = false;
            quit_started_ns = 0;
        } else if (!quit_started_ns) {
            quit_started_ns = now_ns ? now_ns : 1;
        } else {
            const uint64_t held_ns = now_ns - quit_started_ns;
            events.quit_progress = std::clamp(float(double(held_ns) / 1'200'000'000.0), 0.f, 1.f);
            if (!quit_fired && held_ns >= 1'200'000'000ull) {
                quit_fired = true;
                events.quit = true;
            }
        }
        return events;
    }

private:
    uint64_t quit_started_ns = 0;
};

}  // namespace kq9e::console_ui

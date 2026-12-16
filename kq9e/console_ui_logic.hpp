#pragma once

#include <array>
#include <algorithm>
#include <cstdint>
#include <string_view>

namespace kq9e::console_ui {

enum class Item : int { Play, Online, Preferences, Quit, Count };

struct LinkColour {
    uint8_t r, g, b;
};

inline constexpr std::array<LinkColour, int(Item::Count)> kLinkColours{{
    {0x38, 0xA8, 0x56}, {0xCF, 0x44, 0x3C}, {0x3C, 0x78, 0xD0}, {0x8C, 0x52, 0xC4}}};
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
constexpr bool has_non_space(std::string_view value) {
    for (char c : value) if (c != ' ' && c != '\t' && c != '\r' && c != '\n') return true;
    return false;
}
constexpr bool valid_relay_form(std::string_view name, std::string_view host, int port) {
    return has_non_space(name) && has_non_space(host) && port >= 1 && port <= 65535;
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
    bool start_select_fired = false;
    bool quit_fired = false;
    uint64_t r3_last_event_ns = 0;
    uint64_t triggers_since = 0;
    uint64_t start_select_since = 0;

    ChordEvents update(bool r3, bool left_trigger, bool right_trigger, bool start, bool select,
                       bool quit_confirm, uint64_t now_ns) {
        ChordEvents events;
        events.online = r3 && !r3_was_down &&
                        (!r3_last_event_ns || now_ns - r3_last_event_ns >= 100'000'000ull);
        if (events.online) r3_last_event_ns = now_ns ? now_ns : 1;
        r3_was_down = r3;

        const bool triggers = left_trigger && right_trigger;
        if (!triggers) triggers_since = 0;
        else if (!triggers_since) triggers_since = now_ns ? now_ns : 1;
        events.flip_screen = triggers && now_ns >= triggers_since && now_ns - triggers_since >= 150'000'000ull;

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

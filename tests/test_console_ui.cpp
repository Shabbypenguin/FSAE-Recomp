#include "console_ui_logic.hpp"

#include <cstdio>

int main() {
    using namespace kq9e::console_ui;
    int failures = 0;
    const auto check = [&](bool value, const char* what) {
        if (!value) {
            std::fprintf(stderr, "test_console_ui: failed: %s\n", what);
            ++failures;
        }
    };
    check(wrap_selection(-1) == 3 && wrap_selection(4) == 0, "selection wraps");
    check(clamp_room_selection(-1, 3) == 0 && clamp_room_selection(4, 3) == 2 &&
              clamp_room_selection(1, 0) == 0,
          "room selection clamps and handles empty list");
    check(wrap_dialog_selection(-1, 3) == 2 && wrap_dialog_selection(3, 3) == 0 &&
              wrap_dialog_selection(0, 0) == 0, "dialog selection wraps safely");
    check(valid_relay_form("Relay", "host.example", 1) &&
              valid_relay_form("Relay", "host.example", 65535) &&
              !valid_relay_form("", "host.example", 1234) &&
              !valid_relay_form("   ", "host.example", 1234) &&
              !valid_relay_form("Relay", "", 1234) &&
              !valid_relay_form("Relay", "  ", 1234) &&
              !valid_relay_form("Relay", "host.example", 0) &&
              !valid_relay_form("Relay", "host.example", 65536), "relay form validation");
    check(kLinkColours[0].r == 0x38 && kLinkColours[0].g == 0xA8 && kLinkColours[0].b == 0x56 &&
              kLinkColours[1].r == 0xCF && kLinkColours[1].g == 0x44 && kLinkColours[1].b == 0x3C &&
              kLinkColours[2].r == 0x3C && kLinkColours[2].g == 0x78 && kLinkColours[2].b == 0xD0 &&
              kLinkColours[3].r == 0x8C && kLinkColours[3].g == 0x52 && kLinkColours[3].b == 0xC4,
          "Link colour table");

    ChordState state;
    auto event = state.update(true, false, false, false, false, false, 10);
    check(event.online, "R3 press emits online once");
    check(!state.update(true, false, false, false, false, false, 20).online, "R3 held does not repeat");
    state.update(false, false, false, false, false, false, 30);
    check(!state.update(true, false, false, false, false, false, 50).online, "R3 bounce is debounced");
    state.update(false, false, false, false, false, false, 60);
    check(state.update(true, false, false, false, false, false, 100'000'010).online,
          "R3 press accepted after debounce");
    state.update(false, false, false, false, false, false, 100'000'020);

    state.update(false, true, true, false, false, false, 100);
    check(!state.update(false, true, true, false, false, false, 149'999'999).flip_screen, "trigger debounce");
    check(state.update(false, true, true, false, false, false, 150'000'100).flip_screen, "trigger chord activates");
    check(!state.update(false, true, false, false, false, false, 160'000'000).flip_screen, "trigger release restores");

    state.update(false, false, false, true, true, false, 200'000'000);
    check(!state.update(false, false, false, true, true, false, 699'999'999).return_home, "home chord hold threshold");
    check(state.update(false, false, false, true, true, false, 700'000'100).return_home, "home chord fires");
    check(!state.update(false, false, false, true, true, false, 800'000'000).return_home, "home chord fires once");

    state.update(false, false, false, false, false, true, 1'000'000'000);
    event = state.update(false, false, false, false, false, true, 2'199'999'999);
    check(!event.quit, "quit ring before threshold");
    event = state.update(false, false, false, false, false, true, 2'200'000'000);
    check(event.quit && event.quit_progress == 1.f, "quit completes at threshold");
    check(!state.update(false, false, false, false, false, true, 2'300'000'000).quit, "quit emits once");
    state.update(false, false, false, false, false, false, 2'400'000'000);
    check(state.update(false, false, false, false, false, true, 3'000'000'000).quit_progress == 0.f, "early release resets ring");
    return failures ? 1 : 0;
}

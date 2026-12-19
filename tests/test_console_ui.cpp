#include "console_ui_logic.hpp"
#include "../kq9e/stall_watchdog.hpp"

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
    kq9e::StallTracker stall;
    check(stall.poll(9000) == kq9e::StallTracker::Event::None,
          "disarmed stall tracker does not report stalls");
    stall.arm(1000);
    check(stall.poll(100000) == kq9e::StallTracker::Event::Stall &&
              stall.poll(106000) == kq9e::StallTracker::Event::None,
          "armed tracker reports one stall after five seconds");
    stall.frame(106100);
    check(stall.poll(106100) == kq9e::StallTracker::Event::Resumed,
          "frame after stall reports resumed");
    stall.disarm();
    stall.arm(200000);
    check(stall.poll(200001) == kq9e::StallTracker::Event::None &&
              stall.poll(199000) == kq9e::StallTracker::Event::None &&
              stall.poll(205000) == kq9e::StallTracker::Event::Stall,
          "rearm resets deadline and backwards clock cannot stall");
    CaptureCancelHold hold;
    check(!hold.update(true, 100) && !hold.update(true, 2599) &&
              hold.update(true, 2600) && hold.progress(1350) > 0.49f,
          "cancel requires continuous 2500 ms hold");
    check(!hold.update(false, 2601) && !hold.update(true, 3000),
          "release resets cancel hold");
    check(wrap_selection(-1) == 3 && wrap_selection(4) == 0, "selection wraps");
    check(step_prefs_tab(0, -1) == 3 && step_prefs_tab(3, 1) == 0,
          "preferences tabs cycle");
    check(step_prefs_selection(0, -1, 4) == 0 &&
              step_prefs_selection(2, 1, 4) == 3 &&
              step_prefs_selection(3, 1, 0) == 0,
          "preferences row selection clamps and handles empty rows");
    check(prefs_scroll(0, 0, 28, 6) == 0 &&
              prefs_scroll(0, 8, 28, 6) == 3 &&
              prefs_scroll(99, 27, 28, 6) == 22 &&
              prefs_scroll(5, 2, 4, 8) == 0,
          "preferences scroll keeps selection visible and clamps bounds");
    check(clamp_room_selection(-3, 29) == 0 && clamp_room_selection(40, 29) == 28,
          "long preference selection stays within available rows");
    check(step_prefs_slider(50, -1, 0, 100) == 45 &&
              step_prefs_slider(98, 1, 0, 100) == 100 &&
              step_prefs_slider(2, -1, 0, 100) == 0,
          "preferences slider steps and clamps");
    check(step_prefs_option(0, -1, 3) == 2 && step_prefs_option(2, 1, 3) == 0,
          "preferences option cycles");
    check(action_for_item(0)==Action::Play && action_for_item(1)==Action::Online &&
              action_for_item(2)==Action::Preferences && action_for_item(3)==Action::Quit &&
              action_for_item(-1)==Action::None && action_for_item(4)==Action::None,
          "card actions map explicitly");
    check(card_height(310.f,false)==card_height(310.f,true) &&
              card_y(120.f,2,310.f,20.f,false)==card_y(120.f,2,310.f,20.f,true) &&
              card_y(120.f,2,310.f,20.f,true)==780.f,
          "card geometry does not depend on selection");
    check(classify_controller(ControllerKind::XboxOne)==ControllerFamily::Xbox &&
              classify_controller(ControllerKind::Ps5)==ControllerFamily::PlayStation &&
              classify_controller(ControllerKind::SwitchJoyconPair)==ControllerFamily::Nintendo &&
              classify_controller(ControllerKind::Unknown)==ControllerFamily::Generic,
          "SDL controller kinds classify by family");
    check(console_button_for_face(ControllerFamily::Xbox,FacePosition::South)==ConsoleButton::Confirm &&
              console_button_for_face(ControllerFamily::Nintendo,FacePosition::East)==ConsoleButton::Confirm &&
              console_button_for_face(ControllerFamily::Nintendo,FacePosition::South)==ConsoleButton::Back,
          "controller face positions map to console actions");
    check(button_label(ControllerFamily::PlayStation,ConsoleButton::Confirm)=="Cross" &&
              button_label(ControllerFamily::PlayStation,ConsoleButton::Back)=="Circle" &&
              button_label(ControllerFamily::PlayStation,ConsoleButton::X)=="Square" &&
              button_label(ControllerFamily::PlayStation,ConsoleButton::Y)=="Triangle" &&
              button_label(ControllerFamily::Nintendo,ConsoleButton::Confirm)=="A",
          "controller-specific action labels");
    check(relay_state(false,false,false,0)==RelayState::Unreachable &&
              relay_state(true,true,false,0)==RelayState::Unreachable &&
              relay_state(true,false,false,5000)==RelayState::Connecting &&
              relay_state(true,false,false,5001)==RelayState::Unreachable &&
              relay_state(true,false,true,5000)==RelayState::Connected &&
              relay_state(true,false,true,5001)==RelayState::Unreachable,
          "relay status requires a recent reply from the active relay");
    check(refresh_hint(InputSource::Gamepad)=="Select" &&
              refresh_hint(InputSource::Keyboard)=="R" &&
              refresh_hint(InputSource::Mouse)=="R",
          "refresh uses Select on controllers and R on keyboard or mouse");
    check(clamp_room_selection(-1, 3) == 0 && clamp_room_selection(4, 3) == 2 &&
              clamp_room_selection(1, 0) == 0,
          "room selection clamps and handles empty list");
    check(wrap_dialog_selection(-1, 3) == 2 && wrap_dialog_selection(3, 3) == 0 &&
              wrap_dialog_selection(0, 0) == 0, "dialog selection wraps safely");
    check(relay_delete_needs_confirmation(2) && !relay_delete_needs_confirmation(1) &&
              !relay_delete_needs_confirmation(0), "relay deletion confirms only when another relay remains");
    check(step_dialog_field(0,-1,3)==2 && step_dialog_field(2,1,3)==0 &&
              step_dialog_field(1,-1,3)==0 && step_dialog_field(0,1,1)==0,
          "form focus follows direction and wraps");
    check(step_dialog_selection(0,-1,3)==2 && step_dialog_selection(2,1,3)==0 &&
              step_clamped_selection(1,-1,3)==0 && step_clamped_selection(1,1,3)==2,
          "dialog lists move in the pressed direction");
    check(request_progress(false,"","",999,0)==RequestProgress::Pending &&
              request_progress(true,"","",4000,0)==RequestProgress::Succeeded &&
              request_progress(false,"room full","old",100,0)==RequestProgress::Failed &&
              request_progress(false,"","",3000,0)==RequestProgress::TimedOut &&
              request_progress(false,"","",1499,UINT32_MAX-1499)==RequestProgress::Pending,
          "room requests resolve, fail, timeout and handle tick wrap");
    check(valid_relay_form("Relay", "host.example", 1) &&
              valid_relay_form("Relay", "host.example", 65535) &&
              !valid_relay_form("", "host.example", 1234) &&
              !valid_relay_form("   ", "host.example", 1234) &&
              !valid_relay_form("Relay", "", 1234) &&
              !valid_relay_form("Relay", "  ", 1234) &&
              !valid_relay_form("Relay", "host.example", 0) &&
              !valid_relay_form("Relay", "host.example", 65536), "relay form validation");
    const auto wrapped = wrap_chat_text("one two three four", 10);
    check(wrapped.size() == 2 && wrapped[0] == "one two" && wrapped[1] == "three four",
          "chat wraps at word boundaries");
    check(chat_slice_start(10, 4, 0) == 6 && chat_slice_start(10, 4, 2) == 4 &&
              chat_slice_start(2, 4, 99) == 0, "chat slice follows bottom with bounded history");
    check(clamp_chat_scroll(3, 10, 4) == 3 && clamp_chat_scroll(99, 10, 4) == 6 &&
              clamp_chat_scroll(-2, 2, 4) == 0, "chat scroll clamps to available history");
    RoomControlState room_controls;
    check(room_button(room_controls, RoomButton::X) == RoomAction::StartChat &&
              room_controls.chat_editing, "X opens chat editing");
    check(room_button(room_controls, RoomButton::B) == RoomAction::CancelChat &&
              !room_controls.chat_editing, "B cancels chat editing");
    check(room_button(room_controls, RoomButton::Y) == RoomAction::AskLeave &&
              room_controls.leave_confirm, "Y opens leave confirmation");
    check(room_button(room_controls, RoomButton::B) == RoomAction::CancelLeave &&
              !room_controls.leave_confirm, "B cancels leave confirmation");
    check(room_button(room_controls, RoomButton::Y) == RoomAction::AskLeave &&
              room_button(room_controls, RoomButton::A) == RoomAction::ConfirmLeave &&
              !room_controls.leave_confirm, "A confirms leave");
    check(room_button(room_controls, RoomButton::A) == RoomAction::Launch,
          "A launches while not editing");
    check(console_online_blocks_game(true, true) && !console_online_blocks_game(true, false) &&
              !console_online_blocks_game(false, true), "console online page blocks gameplay only in console mode");
    check(kLinkColours[0].r == 0x38 && kLinkColours[0].g == 0xA8 && kLinkColours[0].b == 0x56 &&
              kLinkColours[1].r == 0xCF && kLinkColours[1].g == 0x44 && kLinkColours[1].b == 0x3C &&
              kLinkColours[2].r == 0x3C && kLinkColours[2].g == 0x78 && kLinkColours[2].b == 0xD0 &&
              kLinkColours[3].r == 0x8C && kLinkColours[3].g == 0x52 && kLinkColours[3].b == 0xC4,
           "Link colour table");
    const std::array<std::string, 4> chat_players{"Hero", "Link", "Zelda", "Ganondorf"};
    const std::array<LinkColour, 4> expected_chat_colours{{
        {56, 168, 86}, {207, 68, 60}, {60, 120, 208}, {140, 82, 196}}};
    bool player_chat_colours_match = true;
    for (size_t i = 0; i < expected_chat_colours.size(); ++i) {
        const auto actual = chat_speaker_colour(chat_players[i], chat_players);
        player_chat_colours_match &= actual.r == expected_chat_colours[i].r &&
                                    actual.g == expected_chat_colours[i].g &&
                                    actual.b == expected_chat_colours[i].b;
    }
    const auto unknown_chat = chat_speaker_colour("Guest", chat_players);
    check(player_chat_colours_match && unknown_chat.r == 86 && unknown_chat.g == 67 &&
              unknown_chat.b == 37,
          "chat speaker maps each player to their Link tint and unknown speakers to fallback");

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

    check(state.update(false, true, true, false, false, false, 100).flip_screen,
          "trigger chord press toggles screen immediately");
    check(!state.update(false, true, true, false, false, false, 150'000'100).flip_screen,
          "held trigger chord does not repeat");
    check(!state.update(false, true, false, false, false, false, 160'000'000).flip_screen,
          "partial trigger release emits no toggle");
    check(!state.update(false, false, false, false, false, false, 170'000'000).flip_screen,
          "trigger chord release emits no toggle");
    check(state.update(false, true, true, false, false, false, 180'000'000).flip_screen,
          "trigger chord press toggles again after release");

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

#include "app_settings.hpp"

#include <algorithm>
#include <fstream>
#include <map>

#include "i18n_common.hpp"  // also registers the shared table whose keys this file translates
#include "ntr/runtime.hpp"
#include "screen_filter.hpp"

namespace kq9e {

namespace {

const ButtonInfo kButtons[BtnCount] = {
    {"A", ntr::KeyA},         {"B", ntr::KeyB},           {"X", ntr::KeyX},        {"Y", ntr::KeyY},
    {"L", ntr::KeyL},         {"R", ntr::KeyR},           {"Start", ntr::KeyStart}, {"Select", ntr::KeySelect},
    {"Up", ntr::KeyUp},       {"Down", ntr::KeyDown},     {"Left", ntr::KeyLeft},  {"Right", ntr::KeyRight},
};

const SDL_Keycode kDefaultKeys[BtnCount] = {SDLK_X, SDLK_Z, SDLK_S, SDLK_A, SDLK_Q, SDLK_W,
                                            SDLK_RETURN, SDLK_RSHIFT, SDLK_UP, SDLK_DOWN, SDLK_LEFT, SDLK_RIGHT};

// Nintendo positions: the DS A button is on the right of the diamond, B at the bottom.
const PadInput kDefaultPad[BtnCount] = {
    {PadInput::Button, SDL_GAMEPAD_BUTTON_EAST},          {PadInput::Button, SDL_GAMEPAD_BUTTON_SOUTH},
    {PadInput::Button, SDL_GAMEPAD_BUTTON_NORTH},         {PadInput::Button, SDL_GAMEPAD_BUTTON_WEST},
    {PadInput::Button, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER}, {PadInput::Button, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER},
    {PadInput::Button, SDL_GAMEPAD_BUTTON_START},         {PadInput::Button, SDL_GAMEPAD_BUTTON_BACK},
    {PadInput::Button, SDL_GAMEPAD_BUTTON_DPAD_UP},       {PadInput::Button, SDL_GAMEPAD_BUTTON_DPAD_DOWN},
    {PadInput::Button, SDL_GAMEPAD_BUTTON_DPAD_LEFT},     {PadInput::Button, SDL_GAMEPAD_BUTTON_DPAD_RIGHT},
};

std::string trim(std::string s) {
    while (!s.empty() && (s.back() == '\r' || s.back() == ' ' || s.back() == '\t')) s.pop_back();
    size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) i++;
    return s.substr(i);
}

int to_int(const std::string& s, int def, int lo, int hi) {
    try {
        size_t consumed = 0;
        const int v = std::stoi(s, &consumed);
        if (consumed != s.size()) return def;
        return v < lo ? lo : v > hi ? hi : v;
    } catch (...) {
        return def;
    }
}

bool valid_utf8(const std::string& s) {
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        const size_t n = c < 0x80 ? 1 : (c >= 0xC2 && c <= 0xDF) ? 2 :
                         (c >= 0xE0 && c <= 0xEF) ? 3 : (c >= 0xF0 && c <= 0xF4) ? 4 : 0;
        if (!n || i + n > s.size()) return false;
        for (size_t j = 1; j < n; ++j)
            if ((static_cast<unsigned char>(s[i + j]) & 0xC0) != 0x80) return false;
        if ((n == 3 && c == 0xE0 && static_cast<unsigned char>(s[i + 1]) < 0xA0) ||
            (n == 3 && c == 0xED && static_cast<unsigned char>(s[i + 1]) >= 0xA0) ||
            (n == 4 && c == 0xF0 && static_cast<unsigned char>(s[i + 1]) < 0x90) ||
            (n == 4 && c == 0xF4 && static_cast<unsigned char>(s[i + 1]) >= 0x90)) return false;
        i += n;
    }
    return true;
}

bool to_bool(const std::string& s, bool def) {
    if (s == "1" || s == "true" || s == "yes" || s == "on") return true;
    if (s == "0" || s == "false" || s == "no" || s == "off") return false;
    return def;
}

}  // namespace

bool is_reserved_global_key(SDL_Keycode key) {
    return key == SDLK_F1 || key == SDLK_F2 || key == SDLK_F11;
}

bool is_reserved_global_pad(PadInput input) {
    return input.kind == PadInput::Button && input.index == SDL_GAMEPAD_BUTTON_TOUCHPAD;
}

std::string truncate_utf8(const std::string& s, size_t max_bytes) {
    size_t end = std::min(s.size(), max_bytes);
    while (end && end < s.size() && (static_cast<unsigned char>(s[end]) & 0xC0) == 0x80) --end;
    return s.substr(0, end);
}

const ButtonInfo& button_info(int b) { return kButtons[b]; }

const char* layout_name(Layout l) {
    switch (l) {
    case Layout::SideBySide: return tr("Side by side");
    case Layout::Single: return tr("Single screen");
    case Layout::LargeSmall: return tr("Large + small");
    default: return tr("Stacked");
    }
}

namespace {
const char* layout_key(Layout l) {
    switch (l) {
    case Layout::SideBySide: return "side-by-side";
    case Layout::Single: return "single";
    case Layout::LargeSmall: return "large-small";
    default: return "stacked";
    }
}
}  // namespace

std::string pad_input_name(PadInput p) {
    const char* s = nullptr;
    if (p.kind == PadInput::Button) s = SDL_GetGamepadStringForButton(SDL_GamepadButton(p.index));
    if (p.kind == PadInput::Trigger) s = SDL_GetGamepadStringForAxis(SDL_GamepadAxis(p.index));
    return s ? s : "none";
}

PadInput pad_input_from_name(const std::string& s) {
    if (SDL_GamepadButton b = SDL_GetGamepadButtonFromString(s.c_str()); b != SDL_GAMEPAD_BUTTON_INVALID)
        return {PadInput::Button, b};
    if (SDL_GamepadAxis a = SDL_GetGamepadAxisFromString(s.c_str());
        a == SDL_GAMEPAD_AXIS_LEFT_TRIGGER || a == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER)
        return {PadInput::Trigger, a};
    return {};
}

PadFamily pad_family(SDL_GamepadType t) {
    switch (t) {
    case SDL_GAMEPAD_TYPE_XBOX360:
    case SDL_GAMEPAD_TYPE_XBOXONE: return PadFamily::Xbox;
    case SDL_GAMEPAD_TYPE_PS3:
    case SDL_GAMEPAD_TYPE_PS4:
    case SDL_GAMEPAD_TYPE_PS5: return PadFamily::PlayStation;
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR: return PadFamily::Switch;
    default: return PadFamily::Generic;
    }
}

// Brand names, also used in a diagnostic log line: not translated.
const char* pad_family_name(PadFamily f) {
    switch (f) {
    case PadFamily::Xbox: return "Xbox";
    case PadFamily::PlayStation: return "PlayStation";
    case PadFamily::Switch: return "Switch";
    default: return "Generic";
    }
}

namespace {

// Face buttons: SDL knows which letter or symbol sits where for each controller type (Switch has A on the right).
const char* face_label(PadFamily f, int button) {
    SDL_GamepadType t = f == PadFamily::Xbox          ? SDL_GAMEPAD_TYPE_XBOXONE
                        : f == PadFamily::PlayStation ? SDL_GAMEPAD_TYPE_PS5
                                                      : SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO;
    switch (SDL_GetGamepadButtonLabelForType(t, SDL_GamepadButton(button))) {
    case SDL_GAMEPAD_BUTTON_LABEL_A: return "A";
    case SDL_GAMEPAD_BUTTON_LABEL_B: return "B";
    case SDL_GAMEPAD_BUTTON_LABEL_X: return "X";
    case SDL_GAMEPAD_BUTTON_LABEL_Y: return "Y";
    case SDL_GAMEPAD_BUTTON_LABEL_CROSS: return "Cross";
    case SDL_GAMEPAD_BUTTON_LABEL_CIRCLE: return "Circle";
    case SDL_GAMEPAD_BUTTON_LABEL_SQUARE: return "Square";
    case SDL_GAMEPAD_BUTTON_LABEL_TRIANGLE: return "Triangle";
    default: return nullptr;
    }
}

// Names per family; Generic falls back to positions. Order: back, start, guide, L3, R3, LB, RB, LT, RT, misc1, touchpad.
struct FamilyNames {
    const char *back, *start, *guide, *ls, *rs, *lb, *rb, *lt, *rt, *misc1, *touchpad;
};
#ifdef __PROSPERO__
constexpr const char* kPlayStationBackName = "Touchpad press";
#else
constexpr const char* kPlayStationBackName = "Create";
#endif
constexpr FamilyNames kNames[] = {
    {"Back / Select", "Start", "Guide", "L3 (left stick press)", "R3 (right stick press)", "Left Shoulder",
     "Right Shoulder", "Left Trigger", "Right Trigger", "Misc button", "Touchpad press"},
    {"View", "Menu", "Xbox button", "LS (left stick press)", "RS (right stick press)", "LB", "RB", "LT", "RT", "Share",
     "Touchpad press"},
    {kPlayStationBackName, "Options", "PS button", "L3 (left stick press)", "R3 (right stick press)", "L1", "R1", "L2", "R2",
     "Mute button", "Touchpad press"},
    {"Minus (-)", "Plus (+)", "Home", "Left stick press", "Right stick press", "L", "R", "ZL", "ZR", "Capture",
     "Touchpad press"},
};

}  // namespace

// Shown on the Controls page, so translated at use time. Names printed on the hardware (Start,
// Options, View, Menu, Share, Capture, LB, L1, ZL, Home, PS button, ...) have no table entry and come
// back unchanged; the descriptive ones (triggers, stick presses, face positions, D-pad) are in
// i18n_common.hpp. pad_input_name() is an SDL settings.ini token and stays English.
std::string pad_input_label(PadInput p, PadFamily f) {
    const FamilyNames& n = kNames[int(f)];
    if (p.kind == PadInput::Trigger) return tr(p.index == SDL_GAMEPAD_AXIS_LEFT_TRIGGER ? n.lt : n.rt);
    if (p.kind != PadInput::Button) return tr("(none)");
    switch (p.index) {
    case SDL_GAMEPAD_BUTTON_SOUTH:
    case SDL_GAMEPAD_BUTTON_EAST:
    case SDL_GAMEPAD_BUTTON_WEST:
    case SDL_GAMEPAD_BUTTON_NORTH:
        if (f != PadFamily::Generic)
            if (const char* l = face_label(f, p.index)) return tr(l);
        return tr(p.index == SDL_GAMEPAD_BUTTON_SOUTH  ? "Bottom face button"
                  : p.index == SDL_GAMEPAD_BUTTON_EAST ? "Right face button"
                  : p.index == SDL_GAMEPAD_BUTTON_WEST ? "Left face button"
                                                       : "Top face button");
    case SDL_GAMEPAD_BUTTON_BACK: return tr(n.back);
    case SDL_GAMEPAD_BUTTON_GUIDE: return n.guide;  // Guide / Xbox button / PS button / Home
    case SDL_GAMEPAD_BUTTON_START: return tr(n.start);
    case SDL_GAMEPAD_BUTTON_LEFT_STICK: return tr(n.ls);
    case SDL_GAMEPAD_BUTTON_RIGHT_STICK: return tr(n.rs);
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return tr(n.lb);
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return tr(n.rb);
    case SDL_GAMEPAD_BUTTON_MISC1: return tr(n.misc1);
    case SDL_GAMEPAD_BUTTON_TOUCHPAD: return tr(n.touchpad);
    case SDL_GAMEPAD_BUTTON_DPAD_UP: return tr("D-pad Up");
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return tr("D-pad Down");
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return tr("D-pad Left");
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return tr("D-pad Right");
    default: return pad_input_name(p);
    }
}

Settings::Settings() {
    reset_keys();
    reset_pad();
    // The project's public relay is the default; the boot-time relay list replaces it with whatever
    // the repository publishes. Players can add local or other relays in the Multiplayer window;
    // the list is saved to settings.ini.
    relays = {
        {"Four Swords relay", "shabbyflix.xyz", 27400, true},
    };
}

void Settings::reset_keys() {
    for (int i = 0; i < BtnCount; i++) keys[i] = kDefaultKeys[i];
    swap_key = SDLK_F3;
}

void Settings::reset_pad() {
    for (int i = 0; i < BtnCount; i++) pad[i] = kDefaultPad[i];
    swap_pad = {PadInput::Button, SDL_GAMEPAD_BUTTON_RIGHT_STICK};
}

Settings load_settings(const std::filesystem::path& path, uint8_t default_language) {
    Settings s;
    s.language = default_language >= 1 && default_language <= 5 ? default_language : 1;
    bool relays_read = false;  // the file's relay list replaces the defaults
    std::ifstream in(path);
    std::string line, section;
    while (std::getline(in, line)) {
        line = trim(line);
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        if (line.front() == '[') {
            section = line.substr(1, line.find(']') - 1);
            continue;
        }
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = trim(line.substr(0, eq)), val = trim(line.substr(eq + 1));
        if (section == "video") {
            if (key == "renderer") {
                static const std::array<const char*, 6> valid{"auto", "vulkan", "direct3d12", "direct3d11", "opengl", "software"};
                s.renderer = "auto";
                for (const char* name : valid) if (val == name) s.renderer = name;
            } else if (key == "gpu_low_power") s.gpu_low_power = to_bool(val, s.gpu_low_power);
            else if (key == "layout") {
                s.layout = Layout::Stacked;
                for (int i = 0; i < kLayoutCount; i++)
                    if (val == layout_key(Layout(i))) s.layout = Layout(i);
            } else if (key == "swap_screens") s.swap_screens = to_bool(val, s.swap_screens);
            else if (key == "integer_scale") s.integer_scale = to_bool(val, s.integer_scale);
            else if (key == "smooth") s.smooth = to_bool(val, s.smooth);
            else if (key == "filter") s.filter = to_int(val, s.filter, 0, int(ScreenFilter::Count) - 1);
            else if (key == "filter_strength") s.filter_strength = to_int(val, s.filter_strength, 0, 100);
            else if (key == "fullscreen") s.fullscreen = to_bool(val, s.fullscreen);
            else if (key == "screen_gap") s.screen_gap = to_int(val, s.screen_gap, 0, 96);
            else if (key == "window_w") s.window_w = to_int(val, s.window_w, 0, 8192);
            else if (key == "window_h") s.window_h = to_int(val, s.window_h, 0, 8192);
        } else if (section == "audio") {
            if (key == "volume") s.volume = to_int(val, s.volume, 0, 100);
            else if (key == "music_volume") s.music_volume = to_int(val, s.music_volume, 0, 100);
            else if (key == "sfx_volume") s.sfx_volume = to_int(val, s.sfx_volume, 0, 100);
            else if (key == "low_health_volume") s.low_health_volume = to_int(val, s.low_health_volume, 0, 100);
            else if (key == "mute") s.mute = to_bool(val, s.mute);
        } else if (section == "keyboard" || section == "gamepad") {
            for (int b = 0; b < BtnCount; b++) {
                if (key != kButtons[b].name) continue;
                if (section == "keyboard") {
                    const SDL_Keycode k = val == "none" ? SDLK_UNKNOWN : SDL_GetKeyFromName(val.c_str());
                    if (k != SDLK_UNKNOWN || val == "none") s.keys[b] = k;
                } else {
                    s.pad[b] = pad_input_from_name(val);
                }
            }
            if (section == "gamepad" && key == "stick_moves") s.stick_moves = to_bool(val, s.stick_moves);
            if (key == "SwapScreens") {
                if (section == "keyboard") {
                    const SDL_Keycode k = val == "none" ? SDLK_UNKNOWN : SDL_GetKeyFromName(val.c_str());
                    if (k != SDLK_UNKNOWN || val == "none") s.swap_key = k;
                } else {
                    s.swap_pad = pad_input_from_name(val);
                }
            }
        } else if (section == "general") {
            if (key == "pause_in_menus") s.pause_in_menus = to_bool(val, s.pause_in_menus);
            else if (key == "console_ui") s.console_ui = to_bool(val, s.console_ui);
            else if (key == "language") s.language = uint8_t(to_int(val, s.language, 1, 5));
        } else if (section == "achievements") {
            if (key == "enabled") s.ra_enabled = to_bool(val, s.ra_enabled);
        } else if (section == "online") {
            // relay = name | host | port   (one line per saved relay)
            if (key == "name" && valid_utf8(val)) s.player_name = truncate_utf8(val, 16);
            else if (key == "relay_index") s.relay_index = to_int(val, 0, 0, 63);
            else if (key == "direct") s.direct = val == "on" || val == "1";
            else if (key == "rollback") s.rollback = false;  // retired desktop setting; ignore legacy values
            else if (key == "relay" || key == "official_relay") {
                if (!relays_read) s.relays.clear();
                relays_read = true;
                Settings::Relay r;
                r.official = key == "official_relay";
                const size_t a = val.find('|'), b = a == std::string::npos ? a : val.find('|', a + 1);
                r.name = trim(val.substr(0, a));
                if (a != std::string::npos) r.host = trim(val.substr(a + 1, b == std::string::npos ? b : b - a - 1));
                if (b != std::string::npos) r.port = uint16_t(to_int(trim(val.substr(b + 1)), 27400, 1, 65535));
                if (!r.host.empty()) s.relays.push_back(r);
            }
        }
    }
    s.relays.erase(std::remove_if(s.relays.begin(), s.relays.end(), [](const Settings::Relay& relay) {
        return (relay.host == "127.0.0.1" || relay.host == "localhost") && relay.port == 27400 &&
               (relay.name == "This PC (kq9e-relay)" || relay.name == "This PC (fsr-relay)");
    }), s.relays.end());
    const Settings defaults;
    if (s.relays.empty()) s.relays = defaults.relays;
    if (s.relay_index < 0 || s.relay_index >= int(s.relays.size())) s.relay_index = 0;
    for (int b = 0; b < BtnCount; ++b) {
        if (is_reserved_global_key(s.keys[b])) s.keys[b] = defaults.keys[b];
        if (is_reserved_global_pad(s.pad[b])) s.pad[b] = defaults.pad[b];
    }
    if (is_reserved_global_key(s.swap_key)) s.swap_key = defaults.swap_key;
    if (is_reserved_global_pad(s.swap_pad)) s.swap_pad = defaults.swap_pad;
    return s;
}

bool save_settings(const std::filesystem::path& path, const Settings& s) {
    std::filesystem::path tmp = path;
    tmp += ".tmp";
    {
        std::ofstream out(tmp);
        if (!out) return false;
        out << "# Four Swords Recomp preferences (also editable in the program: Preferences menu)\n\n";
        out << "[general]\npause_in_menus = " << s.pause_in_menus << "\nconsole_ui = " << s.console_ui
            << "\nlanguage = " << int(s.language) << "\n\n";
         out << "[achievements]\nenabled = " << (s.ra_enabled ? "true" : "false") << "\n\n";
        // Official relays (from the project's relay list) are written first and read back read-only;
        // relay_index counts through the file's entries in that order.
        std::vector<const Settings::Relay*> ordered;
        ordered.reserve(s.relays.size());
        for (const auto& r : s.relays) if (r.official) ordered.push_back(&r);
        for (const auto& r : s.relays) if (!r.official) ordered.push_back(&r);
        int saved_index = s.relay_index;
        if (!s.relays.empty()) {
            const Settings::Relay* chosen = &s.relays[size_t(std::clamp(s.relay_index, 0, int(s.relays.size()) - 1))];
            for (size_t i = 0; i < ordered.size(); ++i)
                if (ordered[i] == chosen) { saved_index = int(i); break; }
        }
        out << "# Online play. relay = name | host | port (one line per saved relay); official_relay lines\n"
               "# come from the project's relay list and are replaced on every start.\n[online]\nname = "
            << s.player_name
            << "\nrelay_index = " << saved_index << "\nrollback = off\ndirect = " << (s.direct ? "on" : "off") << "\n";
        for (const auto* r : ordered)
            out << (r->official ? "official_relay = " : "relay = ") << r->name << " | " << r->host << " | " << r->port
                << "\n";
        out << "\n";
        out << "[video]\nlayout = " << layout_key(s.layout) << "\nswap_screens = " << s.swap_screens
            << "\nrenderer = " << s.renderer << "\ngpu_low_power = " << s.gpu_low_power
            << "\ninteger_scale = " << s.integer_scale << "\nsmooth = " << s.smooth << "\nfilter = " << s.filter
            << "\nfilter_strength = " << s.filter_strength << "\nfullscreen = " << s.fullscreen
            << "\nscreen_gap = " << s.screen_gap << "\nwindow_w = " << s.window_w << "\nwindow_h = " << s.window_h
            << "\n\n";
        out << "[audio]\nvolume = " << s.volume << "\nmusic_volume = " << s.music_volume << "\nsfx_volume = "
            << s.sfx_volume << "\nlow_health_volume = " << s.low_health_volume << "\nmute = " << s.mute << "\n\n";
        out << "# Key names as SDL spells them (Return, Left Shift, X, ...), or none\n[keyboard]\n";
        for (int b = 0; b < BtnCount; b++)
            out << kButtons[b].name << " = " << (s.keys[b] == SDLK_UNKNOWN ? "none" : SDL_GetKeyName(s.keys[b])) << "\n";
        out << "SwapScreens = " << (s.swap_key == SDLK_UNKNOWN ? "none" : SDL_GetKeyName(s.swap_key)) << "\n";
        out << "\n# SDL gamepad names (a = bottom face button, b = right, x = left, y = top; lefttrigger, ...), or none\n[gamepad]\n";
        for (int b = 0; b < BtnCount; b++) out << kButtons[b].name << " = " << pad_input_name(s.pad[b]) << "\n";
        out << "SwapScreens = " << pad_input_name(s.swap_pad) << "\n";
        out << "stick_moves = " << s.stick_moves << "\n";
        if (!out) return false;
    }
    std::error_code ec;
    std::filesystem::rename(tmp, path, ec);
    return !ec;
}

std::optional<bool> parse_console_ui_env(const char* value) {
    if (!value) return std::nullopt;
    const std::string v = trim(value);
    if (v == "1" || v == "true" || v == "on") return true;
    if (v == "0" || v == "false" || v == "off") return false;
    return std::nullopt;
}

std::optional<uint8_t> parse_ui_language_env(const char* value) {
    if (!value) return std::nullopt;
    std::string v = trim(value);
    for (char& c : v) c = char(c | 0x20);  // ASCII tags only
    if (v == "en" || v == "1") return uint8_t(1);
    if (v == "fr" || v == "2") return uint8_t(2);
    if (v == "de" || v == "3") return uint8_t(3);
    if (v == "it" || v == "4") return uint8_t(4);
    if (v == "es" || v == "5") return uint8_t(5);
    return std::nullopt;
}

}  // namespace kq9e

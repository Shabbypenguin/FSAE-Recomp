// Four Swords Recomp preferences: settings.ini in the data folder (beside the program by default).
#pragma once

#include <SDL3/SDL.h>

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#ifndef KQ9E_CONSOLE_UI_DEFAULT
#define KQ9E_CONSOLE_UI_DEFAULT 1
#endif

namespace kq9e {

// The DS buttons, in the order the Controls page lists them.
enum Button { BtnA, BtnB, BtnX, BtnY, BtnL, BtnR, BtnStart, BtnSelect, BtnUp, BtnDown, BtnLeft, BtnRight, BtnCount };

struct ButtonInfo {
    const char* name;  // also the settings.ini key
    uint32_t mask;     // ntr::Key*
};
const ButtonInfo& button_info(int b);

// A gamepad input: a button, or a trigger pulled past halfway.
struct PadInput {
    enum Kind : uint8_t { None, Button, Trigger } kind = None;
    int index = 0;  // SDL_GamepadButton, or SDL_GamepadAxis for a trigger
    bool operator==(const PadInput&) const = default;
};
std::string pad_input_name(PadInput p);         // for settings.ini ("a", "lefttrigger", ...)
PadInput pad_input_from_name(const std::string& s);
bool is_reserved_global_key(SDL_Keycode key);
bool is_reserved_global_pad(PadInput input);
// Controller families, for button names the player recognises (Circle on PlayStation, B on Xbox, ...).
enum class PadFamily { Generic, Xbox, PlayStation, Switch };
PadFamily pad_family(SDL_GamepadType t);
const char* pad_family_name(PadFamily f);
std::string pad_input_label(PadInput p, PadFamily f = PadFamily::Generic);  // for the Controls page

// Single: only the focused screen. LargeSmall: the focused screen big, the other small beside it.
enum class Layout { Stacked, SideBySide, Single, LargeSmall };
constexpr int kLayoutCount = 4;
const char* layout_name(Layout l);  // for the menus

struct Settings {
    // Video
    Layout layout = Layout::Stacked;
    bool integer_scale = false;  // only whole-number scaling (sharpest, may leave borders)
    bool smooth = false;         // linear filtering instead of sharp pixels
    int filter = 0;              // screen filter (kq9e::ScreenFilter enum index: None..DsColour)
    int filter_strength = 100;   // percent
    bool fullscreen = false;
    std::string renderer = "auto";
    bool gpu_low_power = false;
    int screen_gap = 0;          // pixels (at 1x) between the two screens
    int window_w = 0, window_h = 0;  // last windowed size incl. menu bar; 0 = default
    bool swap_screens = false;   // bottom screen first / focused instead of the top one
    // Audio
    int volume = 100;            // 0..100
    int music_volume = 100;       // 0..100
    int sfx_volume = 100;         // 0..100
    int low_health_volume = 100;  // 0..100
    bool mute = false;
    // Controls
    std::array<SDL_Keycode, BtnCount> keys{};
    std::array<PadInput, BtnCount> pad{};
    bool stick_moves = true;     // left stick also works as the D-pad
    SDL_Keycode swap_key = SDLK_F3;  // "Swap screens" (focus the other screen)
    PadInput swap_pad{PadInput::Button, SDL_GAMEPAD_BUTTON_RIGHT_STICK};
    // Behaviour
    bool pause_in_menus = true;  // the game waits while Preferences or a dialog is open
    bool console_ui = KQ9E_CONSOLE_UI_DEFAULT != 0;
    uint8_t language = 1;        // firmware language id (1 English, 2 French, 3 German, 4 Italian, 5 Spanish)
    // RetroAchievements (casual/softcore only)
    bool ra_enabled = true;      // takes effect at next launch
    // Online play
    std::string player_name;     // shown to others in rooms (empty: "Player")
    struct Relay {
        std::string name, host;
        uint16_t port = 27400;
        bool official = false;   // from the project's relay list: shown read-only, updated automatically
    };
    std::vector<Relay> relays;   // official relays first, then the player's own
    int relay_index = 0;         // the one last used
    bool direct = false;         // online: direct connections (shares this player's address with others who allow them)
    bool rollback = false;       // online rollback remains available but is disabled in the desktop app

    Settings();                  // defaults
    void reset_keys();
    void reset_pad();
};

// default_language applies when the file has no language line (clamped to 1..5).
Settings load_settings(const std::filesystem::path& path, uint8_t default_language = 1);
bool save_settings(const std::filesystem::path& path, const Settings& s);
std::optional<bool> parse_console_ui_env(const char* value);
// KQ9E_UI_LANGUAGE: "en"/"fr"/"de"/"it"/"es" or "1".."5" (for screenshots and tests; never saved).
std::optional<uint8_t> parse_ui_language_env(const char* value);
std::string truncate_utf8(const std::string& text, size_t max_bytes);

}  // namespace kq9e

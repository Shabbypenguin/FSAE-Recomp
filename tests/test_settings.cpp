#include "app_settings.hpp"
#include "log_redaction.hpp"
#include "log_retention.hpp"
#include "paths.hpp"
#include "screen_filter.hpp"

#include <cstdio>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

static int failures = 0;
#define CHECK(cond)                                                       \
    do {                                                                  \
        if (!(cond)) {                                                    \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                   \
        }                                                                 \
    } while (0)

static bool write_text(const fs::path& p, const std::string& s) {
    std::ofstream out(p, std::ios::binary);
    out << s;
    return (bool)out;
}

int main() {
    const fs::path dir = fs::temp_directory_path() / "kq9e_test_settings";
    fs::create_directories(dir);
    const fs::path path = dir / "settings.ini";

    const kq9e::Settings defaults;
    CHECK(defaults.music_volume == 100);
    CHECK(defaults.sfx_volume == 100);
    CHECK(defaults.low_health_volume == 100);
    CHECK(!defaults.console_ui);
    CHECK(!defaults.rollback);
    CHECK(defaults.relays.size() == 1);
    CHECK(defaults.relays[0].host == "shabbyflix.xyz");
    {
        write_text(path,
                   "[online]\nrelay_index = 2\n"
                   "relay = Four Swords relay | shabbyflix.xyz | 27400\n"
                   "relay = This PC (kq9e-relay) | 127.0.0.1 | 27400\n"
                   "relay = This PC (fsr-relay) | localhost | 27400\n"
                   "relay = Custom | example.org | 27401\n");
        const kq9e::Settings migrated = kq9e::load_settings(path);
        CHECK(migrated.relays.size() == 2);
        CHECK(migrated.relays[0].host == "shabbyflix.xyz");
        CHECK(migrated.relays[1].name == "Custom");
        CHECK(migrated.relay_index >= 0 && migrated.relay_index < int(migrated.relays.size()));
    }
    for (const char* value : {"auto", "1", "on", "off", "0"}) {
        write_text(path, std::string("[online]\nrollback = ") + value + "\n");
        CHECK(!kq9e::load_settings(path).rollback);
    }
    {
        kq9e::Settings legacy;
        legacy.rollback = true;
        CHECK(kq9e::save_settings(path, legacy));
        std::ifstream saved(path);
        const std::string contents((std::istreambuf_iterator<char>(saved)), {});
        CHECK(contents.find("rollback = off") != std::string::npos);
    }
    for (const auto& [value, expected] : {std::pair{"1", true}, std::pair{"true", true}, std::pair{"on", true},
                                          std::pair{"0", false}, std::pair{"false", false}, std::pair{"off", false}})
        CHECK(kq9e::parse_console_ui_env(value) == expected);
    CHECK(!kq9e::parse_console_ui_env(nullptr).has_value());
    CHECK(!kq9e::parse_console_ui_env("enabled").has_value());

    // Round-trip every valid filter index.
    for (int i = 0; i < int(kq9e::ScreenFilter::Count); ++i) {
        kq9e::Settings s;
        s.filter = i;
        s.filter_strength = 42;
        s.volume = 77;
        s.music_volume = 63;
        s.sfx_volume = 11;
        s.low_health_volume = 37;
        s.console_ui = (i % 2) == 0;
        s.swap_screens = (i % 2) == 0;
        s.language = uint8_t(1 + (i % 5));
        CHECK(kq9e::save_settings(path, s));
        const kq9e::Settings loaded = kq9e::load_settings(path);
        CHECK(loaded.filter == i);
        CHECK(loaded.filter_strength == 42);
        CHECK(loaded.volume == 77);
        CHECK(loaded.music_volume == 63);
        CHECK(loaded.sfx_volume == 11);
        CHECK(loaded.low_health_volume == 37);
        CHECK(loaded.swap_screens == s.swap_screens);
        CHECK(loaded.language == s.language);
        CHECK(loaded.console_ui == s.console_ui);
    }

    // Audio channel volumes clamp to the supported 0..100 range.
    for (const auto& [key, expected] : {std::pair{"music_volume", 0}, std::pair{"sfx_volume", 100},
                                        std::pair{"low_health_volume", 0}, std::pair{"low_health_volume", 100}}) {
        const std::string value = expected == 0 ? "-1" : "101";
        write_text(path, "[audio]\n" + std::string(key) + " = " + value + "\n");
        const kq9e::Settings loaded = kq9e::load_settings(path);
        const int actual = key == std::string("music_volume") ? loaded.music_volume
                           : key == std::string("sfx_volume") ? loaded.sfx_volume
                                                              : loaded.low_health_volume;
        CHECK(actual == expected);
    }

    // Numeric settings reject valid prefixes followed by junk instead of accepting the prefix.
    write_text(path, "[audio]\nvolume = 12abc\n[online]\nrelay_index = 3junk\n");
    const kq9e::Settings malformed_numeric = kq9e::load_settings(path);
    CHECK(malformed_numeric.volume == defaults.volume);
    CHECK(malformed_numeric.relay_index == defaults.relay_index);

    // Player-name limits count UTF-8 bytes but never retain an incomplete multibyte code point.
    write_text(path, "[online]\nname = 123456789012345é\n");
    const kq9e::Settings utf8_name = kq9e::load_settings(path);
    CHECK(utf8_name.player_name == "123456789012345");
    write_text(path, std::string("[online]\nname = ") + "123456789012345" + char(0xC3) + "\n");
    CHECK(kq9e::load_settings(path).player_name == defaults.player_name);
    const std::string unicode_path = "C:\\Users\\Éowyn\\Four Swords\\save.sav";
    CHECK(kq9e::path_to_utf8(kq9e::path_from_utf8(unicode_path)) == unicode_path);
    CHECK(kq9e::truncate_utf8("éclair", 1).empty());
    CHECK(kq9e::truncate_utf8("éclair", 2) == "é");
    CHECK(kq9e::truncate_utf8("éclair", 3) == "éc");
    CHECK(kq9e::is_reserved_global_key(SDLK_F1));
    CHECK(kq9e::is_reserved_global_key(SDLK_F2));
    CHECK(kq9e::is_reserved_global_key(SDLK_F11));
    CHECK(!kq9e::is_reserved_global_key(SDLK_A));
    CHECK(kq9e::is_reserved_global_pad({kq9e::PadInput::Button, SDL_GAMEPAD_BUTTON_TOUCHPAD}));
    CHECK(kq9e::redact_log_line("relay password=hunter2 connected") == "relay password=<redacted> connected");
    CHECK(kq9e::redact_log_line("cannot read C:\\Users\\Alice\\rom.nds") == "cannot read <path>");
    CHECK(kq9e::redact_log_line("See https://example.com/docs") == "See https://example.com/docs");
    CHECK(kq9e::redact_log_line("ordinary diagnostic") == "ordinary diagnostic");
    {
        using Clock = std::filesystem::file_time_type;
        const Clock base_time{};
        const std::vector<kq9e::logs::TimedLogFile> files{
            {"log-00.txt", base_time + std::chrono::hours(0)},
            {"log-01.txt", base_time + std::chrono::hours(1)},
            {"log-02.txt", base_time + std::chrono::hours(2)},
            {"log-03.txt", base_time + std::chrono::hours(3)},
            {"log-04.txt", base_time + std::chrono::hours(4)},
            {"log-05.txt", base_time + std::chrono::hours(5)},
            {"log-06.txt", base_time + std::chrono::hours(6)},
            {"log-07.txt", base_time + std::chrono::hours(7)},
            {"log-08.txt", base_time + std::chrono::hours(8)},
            {"log-09.txt", base_time + std::chrono::hours(9)},
            {"log-10.txt", base_time + std::chrono::hours(10)},
            {"log-11.txt", base_time + std::chrono::hours(11)},
            {"ntr-fatal.log", base_time + std::chrono::hours(12)},
        };
        CHECK(kq9e::logs::select_log_files_to_prune(files, "log-00.txt") ==
              std::vector<std::string>{"log-01.txt"});
        const std::vector<kq9e::logs::TimedLogFile> tied{
            {"log-b.txt", base_time}, {"log-c.txt", base_time}, {"log-a.txt", base_time}};
        CHECK(kq9e::logs::select_log_files_to_prune(tied, "log-c.txt", 1) ==
              std::vector<std::string>{"log-b.txt"});
    }
    write_text(path, "[keyboard]\nA = F1\n[gamepad]\nB = touchpad\n");
    const kq9e::Settings reserved_bindings = kq9e::load_settings(path);
    CHECK(reserved_bindings.keys[kq9e::BtnA] == defaults.keys[kq9e::BtnA]);
    CHECK(reserved_bindings.pad[kq9e::BtnB] == defaults.pad[kq9e::BtnB]);

    // Out-of-range values clamp into [0, Count-1].
    const int max_filter = int(kq9e::ScreenFilter::Count) - 1;
    const int bad_values[] = {-1, int(kq9e::ScreenFilter::Count), 999};
    for (int bad : bad_values) {
        write_text(path, "[video]\nfilter = " + std::to_string(bad) + "\n");
        const kq9e::Settings loaded = kq9e::load_settings(path);
        CHECK(loaded.filter >= 0);
        CHECK(loaded.filter <= max_filter);
        if (bad < 0) CHECK(loaded.filter == 0);
        if (bad > max_filter) CHECK(loaded.filter == max_filter);
    }

    // Also round-trip the max valid index explicitly and a mid value.
    {
        kq9e::Settings s;
        s.filter = max_filter;
        s.language = 5;
        CHECK(kq9e::save_settings(path, s));
        const kq9e::Settings loaded = kq9e::load_settings(path);
        CHECK(loaded.filter == max_filter);
        CHECK(loaded.language == 5);
    }

    // A missing setting uses the caller's preferred locale, while malformed values clamp to firmware ids 1..5.
    write_text(path, "[general]\npause_in_menus = 1\n");
    CHECK(kq9e::load_settings(path, 4).language == 4);
    for (const auto& [value, expected] : {std::pair{-1, 1}, std::pair{0, 1},
                                          std::pair{6, 5}, std::pair{999, 5}}) {
        write_text(path, "[general]\nlanguage = " + std::to_string(value) + "\n");
        CHECK(kq9e::load_settings(path).language == expected);
    }

    // The interface language: its own key, its own default, and the same 1..5 clamp.
    CHECK(defaults.ui_language == 1);
    {
        kq9e::Settings s;
        s.language = 2;
        s.ui_language = 4;
        CHECK(kq9e::save_settings(path, s));
        const kq9e::Settings loaded = kq9e::load_settings(path);
        CHECK(loaded.language == 2);
        CHECK(loaded.ui_language == 4);
    }
    write_text(path, "[general]\npause_in_menus = 1\n");
    CHECK(kq9e::load_settings(path).ui_language == 1);
    CHECK(kq9e::load_settings(path, 1, 3).ui_language == 3);
    CHECK(kq9e::load_settings(path, 1, 9).ui_language == 1);   // out of range -> English
    CHECK(kq9e::load_settings(path, 5).language == 5);         // the game language is independent
    CHECK(kq9e::load_settings(path, 5).ui_language == 1);
    for (const auto& [value, expected] : {std::pair{-1, 1}, std::pair{0, 1},
                                          std::pair{6, 5}, std::pair{999, 5}}) {
        write_text(path, "[general]\nui_language = " + std::to_string(value) + "\n");
        CHECK(kq9e::load_settings(path).ui_language == expected);
    }

    // KQ9E_UI_LANGUAGE: language tags and firmware ids, anything else ignored.
    CHECK(kq9e::parse_ui_language_env(nullptr) == std::nullopt);
    CHECK(kq9e::parse_ui_language_env("") == std::nullopt);
    CHECK(kq9e::parse_ui_language_env("ja") == std::nullopt);
    CHECK(kq9e::parse_ui_language_env("6") == std::nullopt);
    CHECK(kq9e::parse_ui_language_env("en") == 1);
    CHECK(kq9e::parse_ui_language_env("FR") == 2);
    CHECK(kq9e::parse_ui_language_env(" de ") == 3);
    CHECK(kq9e::parse_ui_language_env("it") == 4);
    CHECK(kq9e::parse_ui_language_env("es") == 5);
    for (uint8_t id = 1; id <= 5; ++id)
        CHECK(kq9e::parse_ui_language_env(std::to_string(id).c_str()) == id);

    std::error_code ec;
    fs::remove_all(dir, ec);

    if (failures == 0) {
        std::fprintf(stderr, "test_settings: ok\n");
        return 0;
    }
    std::fprintf(stderr, "test_settings: %d failure(s)\n", failures);
    return 1;
}

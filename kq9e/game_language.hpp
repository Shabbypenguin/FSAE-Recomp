#pragma once

#include "rom_region.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <string_view>

namespace kq9e {

struct GameLanguage {
    uint8_t id;  // firmware language id
    const char* name;
};

struct LanguageResolution {
    uint8_t id;
    bool fell_back;
};

inline constexpr std::array<GameLanguage, 5> kAllGameLanguages{{
    {1, "English"}, {2, "Français"}, {3, "Deutsch"}, {4, "Italiano"}, {5, "Español"},
}};
inline constexpr std::array<GameLanguage, 3> kUsaGameLanguages{{
    {1, "English"}, {2, "Français"}, {5, "Español"},
}};
inline constexpr std::array<GameLanguage, 5> kEuropeGameLanguages = kAllGameLanguages;

inline const RomRegion* region_for_game_code(std::string_view game_code) {
    for (const RomRegion& region : kRomRegions)
        if (game_code == region.game_code) return &region;
    return nullptr;
}

inline std::span<const GameLanguage> languages_for_region(const RomRegion& region) {
    if (std::string_view(region.game_code) == "KQ9V") return kEuropeGameLanguages;
    if (std::string_view(region.game_code) == "KQ9E") return kUsaGameLanguages;
    return {};
}

inline LanguageResolution resolve_language(const RomRegion& region, uint8_t requested) {
    const auto languages = languages_for_region(region);
    for (const GameLanguage& language : languages)
        if (language.id == requested) return {requested, false};
    return {1, true};
}

// SDL locale tags use language-first BCP-47 strings such as "fr-FR" or "es".
inline uint8_t language_id_for_locale(std::string_view locale) {
    const size_t end = locale.find_first_of("-_");
    const std::string_view code = locale.substr(0, end);
    if (code.size() != 2) return 1;
    const char a = char(code[0] | 0x20), b = char(code[1] | 0x20);
    if (a == 'e' && b == 'n') return 1;
    if (a == 'f' && b == 'r') return 2;
    if (a == 'd' && b == 'e') return 3;
    if (a == 'i' && b == 't') return 4;
    if (a == 'e' && b == 's') return 5;
    return 1;
}

inline const char* game_language_name(uint8_t id) {
    for (const GameLanguage& language : kAllGameLanguages)
        if (language.id == id) return language.name;
    return "English";
}

}  // namespace kq9e

#include "game_language.hpp"

#include <cstdio>
#include <string>

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); failures++; } } while (0)

int main() {
    using namespace kq9e;
    const auto& usa = kRomRegions[0];
    const auto& europe = kRomRegions[1];

    const auto usa_languages = languages_for_region(usa);
    CHECK(usa_languages.size() == 3);
    CHECK(usa_languages[0].id == 1 && std::string(usa_languages[0].name) == "English");
    CHECK(usa_languages[1].id == 2 && std::string(usa_languages[1].name) == "Français");
    CHECK(usa_languages[2].id == 5 && std::string(usa_languages[2].name) == "Español");

    const auto eu_languages = languages_for_region(europe);
    CHECK(eu_languages.size() == 5);
    CHECK(eu_languages[0].id == 1 && std::string(eu_languages[0].name) == "English");
    CHECK(eu_languages[1].id == 2 && std::string(eu_languages[1].name) == "Français");
    CHECK(eu_languages[2].id == 3 && std::string(eu_languages[2].name) == "Deutsch");
    CHECK(eu_languages[3].id == 4 && std::string(eu_languages[3].name) == "Italiano");
    CHECK(eu_languages[4].id == 5 && std::string(eu_languages[4].name) == "Español");

    for (const auto& option : usa_languages) {
        const auto result = resolve_language(usa, option.id);
        CHECK(result.id == option.id);
        CHECK(!result.fell_back);
    }
    for (const auto& option : eu_languages) {
        const auto result = resolve_language(europe, option.id);
        CHECK(result.id == option.id);
        CHECK(!result.fell_back);
    }
    for (uint8_t unsupported : {uint8_t(0), uint8_t(3), uint8_t(4), uint8_t(6), uint8_t(255)}) {
        const auto result = resolve_language(usa, unsupported);
        CHECK(result.id == 1);
        CHECK(result.fell_back);
    }
    const auto invalid_eu = resolve_language(europe, 255);
    CHECK(invalid_eu.id == 1 && invalid_eu.fell_back);
    CHECK(language_id_for_locale("en-US") == 1);
    CHECK(language_id_for_locale("FR_fr") == 2);
    CHECK(language_id_for_locale("de-DE") == 3);
    CHECK(language_id_for_locale("it") == 4);
    CHECK(language_id_for_locale("es-ES") == 5);
    CHECK(language_id_for_locale("ja-JP") == 1);

    if (failures) return 1;
    std::puts("test_game_language: ok");
    return 0;
}

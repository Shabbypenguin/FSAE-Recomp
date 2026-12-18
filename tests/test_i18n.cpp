// UI translations: lookup behaviour, and a sanity pass over every registered table.
#include "i18n.hpp"

#include "i18n_common.hpp"   // registers the shared table
#include "i18n_console.hpp"  // registers the console UI table
#include "i18n_app.hpp"      // registers the desktop app table
#include "i18n_online.hpp"   // registers the online UI table
#include "i18n_ra.hpp"       // registers the RetroAchievements table

#include <algorithm>
#include <cstdio>
#include <map>
#include <string>
#include <string_view>
#include <vector>

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); failures++; } } while (0)

namespace {

// The printf specifiers in a UI string, in the order they appear ("%s", "%d", "%02x", "%%", ...).
std::vector<std::string> specifiers(std::string_view text) {
    std::vector<std::string> found;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '%') continue;
        size_t end = i + 1;
        constexpr std::string_view kConversions = "diouxXeEfFgGaAcspn%";
        while (end < text.size() && kConversions.find(text[end]) == std::string_view::npos) ++end;
        if (end < text.size()) found.emplace_back(text.substr(i, end - i + 1));
        i = end;
    }
    return found;
}

std::string join(const std::vector<std::string>& values) {
    std::string out;
    for (const std::string& value : values) {
        if (!out.empty()) out += " ";
        out += value;
    }
    return out;
}

}  // namespace

int main() {
    using namespace kq9e;

    // Only the tables the i18n_*.hpp headers registered: the synthetic one below is added later.
    const size_t shipped_tables = translation_table_count();
    CHECK(shipped_tables >= 2);

    // Every shipped entry: five columns filled, and the same specifiers in every language.
    size_t entries = 0;
    std::map<std::string, int> keys;
    for (size_t t = 0; t < shipped_tables; ++t) {
        size_t count = 0;
        const Translation* table = translation_table(t, count);
        CHECK(table != nullptr);
        if (!table) continue;
        entries += count;
        for (size_t i = 0; i < count; ++i) {
            const Translation& e = table[i];
            if (!e.key || !*e.key) {
                std::fprintf(stderr, "table %zu entry %zu: empty key\n", t, i);
                ++failures;
                continue;
            }
            ++keys[e.key];
            const char* columns[4] = {e.fr, e.de, e.it, e.es};
            const char* names[4] = {"fr", "de", "it", "es"};
            const std::vector<std::string> want = specifiers(e.key);
            for (int c = 0; c < 4; ++c) {
                if (!columns[c] || !*columns[c]) {
                    std::fprintf(stderr, "\"%s\": empty %s translation\n", e.key, names[c]);
                    ++failures;
                    continue;
                }
                const std::vector<std::string> got = specifiers(columns[c]);
                std::vector<std::string> sorted_want = want, sorted_got = got;
                std::sort(sorted_want.begin(), sorted_want.end());
                std::sort(sorted_got.begin(), sorted_got.end());
                if (sorted_want != sorted_got) {
                    std::fprintf(stderr, "\"%s\": %s has specifiers [%s], the key has [%s]\n", e.key, names[c],
                                 join(got).c_str(), join(want).c_str());
                    ++failures;
                }
            }
        }
    }
    CHECK(entries > 0);
    for (const auto& [key, count] : keys)
        if (count > 1) {
            std::fprintf(stderr, "duplicate key registered %d times: \"%s\"\n", count, key.c_str());
            ++failures;
        }

    // English (and any id outside 1..5) returns the key itself.
    CHECK(ui_language() == 1);
    for (uint8_t id : {uint8_t(1), uint8_t(0), uint8_t(6), uint8_t(255)}) {
        set_ui_language(id);
        CHECK(ui_language() == 1);
        CHECK(std::string(tr("PLAY")) == "PLAY");
        CHECK(std::string(tr("UI language")) == "UI language");
    }

    set_ui_language(2);
    CHECK(ui_language() == 2);
    CHECK(std::string(tr("PLAY")) == "JOUER");
    CHECK(std::string(tr("Back")) == "Retour");
    CHECK(std::string(tr("Cross")) == "Croix");
    set_ui_language(3);
    CHECK(std::string(tr("PLAY")) == "SPIELEN");
    CHECK(std::string(tr("Back")) == "Zurück");
    set_ui_language(4);
    CHECK(std::string(tr("PLAY")) == "GIOCA");
    CHECK(std::string(tr("Back")) == "Indietro");
    set_ui_language(5);
    CHECK(std::string(tr("PLAY")) == "JUGAR");
    CHECK(std::string(tr("Back")) == "Atrás");

    // An unknown key comes back unchanged in every language.
    for (uint8_t id = 1; id <= 5; ++id) {
        set_ui_language(id);
        CHECK(std::string(tr("no such string in any table")) == "no such string in any table");
    }

    // A missing or empty translation falls back to English.
    static const Translation synthetic[] = {
        {"synthetic: full", "fr", "de", "it", "es"},
        {"synthetic: empty columns", "", "", "", ""},
        {"synthetic: null columns", nullptr, nullptr, nullptr, nullptr},
    };
    register_translations(synthetic, sizeof(synthetic) / sizeof(synthetic[0]));
    CHECK(translation_table_count() == shipped_tables + 1);
    for (uint8_t id = 2; id <= 5; ++id) {
        set_ui_language(id);
        CHECK(std::string(tr("synthetic: empty columns")) == "synthetic: empty columns");
        CHECK(std::string(tr("synthetic: null columns")) == "synthetic: null columns");
    }
    set_ui_language(2);
    CHECK(std::string(tr("synthetic: full")) == "fr");  // a table registered after the first tr() is visible
    set_ui_language(5);
    CHECK(std::string(tr("synthetic: full")) == "es");
    set_ui_language(1);
    CHECK(std::string(tr("synthetic: full")) == "synthetic: full");

    // tr(nullptr) is a no-op rather than a crash.
    set_ui_language(2);
    CHECK(tr(nullptr) == nullptr);
    register_translations(nullptr, 7);
    register_translations(synthetic, 0);
    CHECK(translation_table_count() == shipped_tables + 1);

    set_ui_language(1);
    if (failures) return 1;
    std::fprintf(stderr, "test_i18n: ok (%zu tables, %zu entries)\n", shipped_tables, entries);
    std::puts("test_i18n: ok");
    return 0;
}

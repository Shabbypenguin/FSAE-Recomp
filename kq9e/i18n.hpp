// UI translations: the app's own interface in the five game languages.
//
// How it fits together
//   * Every module owns a header `i18n_<module>.hpp` holding one `Translation` table and an `inline`
//     registration variable, so the table registers itself exactly once before main() even when the
//     header is included by several translation units (see i18n_console.hpp for the pattern).
//   * A module translates at *use* time: `tr("PLAY")`. Never in a static/global initialiser and never
//     into a cached `static` local - the player can change the language while the app is running.
//   * Lookup is by the exact English UI string, so any module may `tr()` a key another module
//     registered. Keys are global: registering the same key twice is a bug (tests/test_i18n.cpp fails
//     on duplicates). Shared wording (common words, pad labels, menu names) lives in i18n_common.hpp.
//
// What not to translate: ImGui IDs ("##..."), settings.ini keys, log lines, CLI output, debug/env
// strings, and technical tokens that tools grep for.
//
// Not thread safe: call from the UI thread only.
#pragma once

#include <cstddef>
#include <cstdint>

namespace kq9e {

struct Translation {
    const char* key;  // exact English UI source string (the tr("...") argument)
    const char* fr;   // 2 Français
    const char* de;   // 3 Deutsch
    const char* it;   // 4 Italiano
    const char* es;   // 5 Español
};

// Adds a table to the global lookup. `table` must outlive the process (static storage) and its
// strings must be literals: tr() hands the pointers straight back to callers.
void register_translations(const Translation* table, size_t count);

// Firmware language ids, as in Settings::language: 1 English, 2 French, 3 German, 4 Italian,
// 5 Spanish. Anything else selects English.
void set_ui_language(uint8_t language_id);
uint8_t ui_language();

// The translation of `english` for the current UI language. Returns `english` unchanged for English,
// for an unknown key, and for an entry whose translation is empty. The result is valid for as long
// as `english` is: pass string literals, or use the result before the argument goes away.
const char* tr(const char* english);

// For tests/introspection: the registered tables, in registration order.
size_t translation_table_count();
const Translation* translation_table(size_t index, size_t& count);

}  // namespace kq9e

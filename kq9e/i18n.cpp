#include "i18n.hpp"

#include <string_view>
#include <unordered_map>
#include <vector>

namespace kq9e {

namespace {

struct Table {
    const Translation* entries;
    size_t count;
};

// Function-local statics: tables register from the dynamic initialisers of inline variables in other
// translation units, which can run before any namespace-scope object in this one is constructed.
std::vector<Table>& tables() {
    static std::vector<Table> t;
    return t;
}

std::unordered_map<std::string_view, const Translation*>& index_map() {
    static std::unordered_map<std::string_view, const Translation*> m;
    return m;
}

bool g_index_built = false;
uint8_t g_language = 1;

void build_index() {
    auto& map = index_map();
    map.clear();
    for (const Table& table : tables())
        for (size_t i = 0; i < table.count; ++i)
            if (table.entries[i].key) map.emplace(std::string_view(table.entries[i].key), &table.entries[i]);
    g_index_built = true;
}

}  // namespace

void register_translations(const Translation* table, size_t count) {
    if (!table || !count) return;
    tables().push_back({table, count});
    g_index_built = false;  // rebuilt lazily on the next tr()
}

void set_ui_language(uint8_t language_id) {
    g_language = language_id >= 1 && language_id <= 5 ? language_id : 1;
}

uint8_t ui_language() { return g_language; }

const char* tr(const char* english) {
    if (!english || g_language == 1) return english;
    if (!g_index_built) build_index();
    const auto& map = index_map();
    const auto it = map.find(std::string_view(english));
    if (it == map.end()) return english;
    const Translation& e = *it->second;
    const char* translated = g_language == 2   ? e.fr
                             : g_language == 3 ? e.de
                             : g_language == 4 ? e.it
                             : g_language == 5 ? e.es
                                               : nullptr;
    return translated && *translated ? translated : english;
}

size_t translation_table_count() { return tables().size(); }

const Translation* translation_table(size_t index, size_t& count) {
    if (index >= tables().size()) {
        count = 0;
        return nullptr;
    }
    const Table& table = tables()[index];
    count = table.count;
    return table.entries;
}

}  // namespace kq9e

#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace kq9e {

inline std::filesystem::path path_from_utf8(std::string_view text) {
    std::u8string encoded;
    encoded.reserve(text.size());
    for (unsigned char c : text) encoded.push_back(static_cast<char8_t>(c));
    return std::filesystem::path(encoded);
}

inline std::string path_to_utf8(const std::filesystem::path& path) {
    const auto text = path.u8string();
    return {reinterpret_cast<const char*>(text.data()), text.size()};
}

struct AppPaths {
    std::filesystem::path module;
    std::filesystem::path rom;
    std::filesystem::path save;
    std::filesystem::path settings;
};

// Derive the on-disk paths the program uses, from a base directory. Pure: no
// filesystem access, no globals. Mirrors the layout documented at the top of app.cpp.
AppPaths app_paths(const std::filesystem::path& base);

// The writable root: --data option, else RECOMPLAUNCHER_DATA, else the program folder. Returned absolute.
std::filesystem::path resolve_data_dir(const std::filesystem::path& install_base,
                                       const std::filesystem::path* cli_data,
                                       const std::string& env_value);

}  // namespace kq9e

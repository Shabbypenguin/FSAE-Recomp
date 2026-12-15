// Recompiler configuration text and the module header, embedded for the built-in setup by cmake/EmbedFiles.cmake.
#pragma once

#include <cstddef>
#include <string_view>

namespace ui {

struct Asset {
    const char* path;  // relative to the embed base directory, e.g. "recomp.h"
    const unsigned char* data;
    size_t size;
};

extern const Asset kAssets[];
extern const size_t kAssetCount;

inline const Asset* find_asset(std::string_view path) {
    for (size_t i = 0; i < kAssetCount; i++)
        if (path == kAssets[i].path) return &kAssets[i];
    return nullptr;
}

}  // namespace ui

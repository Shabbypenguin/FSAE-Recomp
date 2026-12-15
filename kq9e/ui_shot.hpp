#pragma once

#include <SDL3/SDL.h>
#include <functional>
#include <string>

namespace kq9e {

namespace ui_shot {

// Write the renderer's current framebuffer to a PNG file. Returns true on success.
bool write_png(SDL_Renderer* renderer, const std::string& path);

// Run `frames` frames, calling draw_frame() to issue ImGui calls each frame, presenting,
// then write the final framebuffer to path. Returns true on success.
bool capture(SDL_Window* window, SDL_Renderer* renderer, const std::string& path, int frames,
             const std::function<void()>& draw_frame);

}  // namespace ui_shot

}  // namespace kq9e
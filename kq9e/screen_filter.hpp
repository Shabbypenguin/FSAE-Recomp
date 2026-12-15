// Screen filters: fragment shaders that draw the game screens onto the window (sharp bilinear, smooth edges, CRT).
// They run through SDL's GPU renderer (SDL_GPURenderState), on a device that takes SPIR-V (Vulkan); with any other
// renderer available() is false and the screens are drawn as before.
#pragma once

#include <SDL3/SDL.h>

namespace kq9e {

enum class ScreenFilter { None, Sharp, Smooth, Crt, Scanlines, LcdGrid, HandheldColor, LcdGridHandheldColor, CrtPlus, EdgeSmoothing, DsColour, Count };

const char* filter_name(ScreenFilter f);
const char* filter_help(ScreenFilter f);

class ScreenFilters {
public:
    // For this renderer: false (and nothing made) unless it is SDL's GPU renderer on a SPIR-V device.
    bool init(SDL_Renderer* renderer);
    void shutdown();
    bool available() const { return renderer_ != nullptr; }

    // Before drawing screen `screen` (0 top, 1 bottom) from `tex` into a `dst_w` x `dst_h` window rectangle: sets the
    // texture's sampling and the filter. strength is 0..1. Call end() after the draw when it returns true.
    bool begin(ScreenFilter f, int screen, SDL_Texture* tex, float dst_w, float dst_h, float strength);
    void end();

private:
    SDL_Renderer* renderer_ = nullptr;
    SDL_GPUShader* shaders_[int(ScreenFilter::Count)]{};
    SDL_GPURenderState* states_[int(ScreenFilter::Count)][2]{};  // one per screen: uniforms are read when drawing
};

}  // namespace kq9e

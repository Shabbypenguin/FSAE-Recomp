// filter_preview IN.ppm OUT_PREFIX [SCALE]: draws a 256x384 frame (top screen above bottom, as kq9e-headless writes
// them) through every screen filter with SDL's offscreen GPU renderer, at SCALE times the size (default 3), and
// writes OUT_PREFIX_<filter>.ppm. For checking filters without a window (Vulkan: lavapipe works).
#include <SDL3/SDL.h>

#include <cstdio>
#include <string>
#include <vector>

#include "../screen_filter.hpp"

static bool read_ppm(const char* path, std::vector<uint8_t>& rgb, int& w, int& h) {
    FILE* f = std::fopen(path, "rb");
    if (!f) return false;
    int maxv = 0;
    if (std::fscanf(f, "P6 %d %d %d", &w, &h, &maxv) != 3) return std::fclose(f), false;
    std::fgetc(f);
    rgb.resize(size_t(w) * h * 3);
    const bool ok = std::fread(rgb.data(), 1, rgb.size(), f) == rgb.size();
    std::fclose(f);
    return ok;
}

int main(int argc, char** argv) {
    if (argc < 3) return std::fprintf(stderr, "usage: filter_preview IN.ppm OUT_PREFIX [SCALE]\n"), 2;
    const float scale = argc > 3 ? float(std::atof(argv[3])) : 3.f;
    std::vector<uint8_t> rgb;
    int w = 0, h = 0;
    if (!read_ppm(argv[1], rgb, w, h) || w != 256 || h != 384) return std::fprintf(stderr, "need a 256x384 PPM\n"), 1;
    SDL_SetHint(SDL_HINT_GPU_DRIVER, "vulkan");
    if (!SDL_Init(SDL_INIT_VIDEO)) return std::fprintf(stderr, "SDL_Init: %s\n", SDL_GetError()), 1;
    SDL_Renderer* r = SDL_CreateGPURenderer(nullptr, nullptr);
    if (!r) return std::fprintf(stderr, "renderer: %s\n", SDL_GetError()), 1;
    kq9e::ScreenFilters filters;
    if (!filters.init(r)) return std::fprintf(stderr, "filters did not start\n"), 1;

    SDL_Texture* tex[2];
    for (int s = 0; s < 2; s++) {
        tex[s] = SDL_CreateTexture(r, SDL_PIXELFORMAT_RGB24, SDL_TEXTUREACCESS_STATIC, 256, 192);
        SDL_UpdateTexture(tex[s], nullptr, rgb.data() + size_t(s) * 256 * 192 * 3, 256 * 3);
    }
    const int ow = int(256 * scale), oh = int(192 * scale);
    SDL_Texture* target = SDL_CreateTexture(r, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_TARGET, ow, oh * 2);
    for (int f = 0; f < int(kq9e::ScreenFilter::Count); f++) {
        SDL_SetRenderTarget(r, target);
        SDL_SetRenderDrawColor(r, 0, 0, 0, 255);
        SDL_RenderClear(r);
        for (int s = 0; s < 2; s++) {
            SDL_FRect dst{0, float(s * oh), float(ow), float(oh)};
            SDL_SetTextureScaleMode(tex[s], SDL_SCALEMODE_NEAREST);
            const bool on = filters.begin(kq9e::ScreenFilter(f), s, tex[s], dst.w, dst.h, 1.f);
            SDL_RenderTexture(r, tex[s], nullptr, &dst);
            if (on) filters.end();
        }
        SDL_Surface* shot = SDL_RenderReadPixels(r, nullptr);
        SDL_RenderPresent(r);
        if (!shot) return std::fprintf(stderr, "read: %s\n", SDL_GetError()), 1;
        SDL_Surface* conv = SDL_ConvertSurface(shot, SDL_PIXELFORMAT_RGB24);
        std::string name = std::string(argv[2]) + "_" + std::to_string(f) + ".ppm";
        FILE* o = std::fopen(name.c_str(), "wb");
        std::fprintf(o, "P6 %d %d 255\n", conv->w, conv->h);
        for (int y = 0; y < conv->h; y++) std::fwrite(static_cast<uint8_t*>(conv->pixels) + y * conv->pitch, 1, size_t(conv->w) * 3, o);
        std::fclose(o);
        std::printf("%s: %s\n", kq9e::filter_name(kq9e::ScreenFilter(f)), name.c_str());
        SDL_DestroySurface(conv);
        SDL_DestroySurface(shot);
    }
    filters.shutdown();
    SDL_DestroyRenderer(r);
    SDL_Quit();
    return 0;
}

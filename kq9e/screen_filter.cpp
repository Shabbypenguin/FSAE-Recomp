#include "screen_filter.hpp"
#include "i18n.hpp"
#include "i18n_app.hpp"

#include <cstring>
#include <cstdio>

#ifdef __PROSPERO__
// ps5/sdl3_shim/sdl3_shim_render.cpp: the same filters as GL 3.3 programs, drawn by the shim's renderer.
extern "C" bool kq9e_ps5_filter_available(void);
extern "C" bool kq9e_ps5_filter_begin(int filter, SDL_Texture* tex, float dst_w, float dst_h, float strength);
extern "C" void kq9e_ps5_filter_end(void);
#endif

namespace kq9e {

namespace {
#include "shaders/crt.spv.h"
#include "shaders/crtplus.spv.h"
#include "shaders/edgesmoothing.spv.h"
#include "shaders/dscolour.spv.h"
#include "shaders/handheld.spv.h"
#include "shaders/lcdgrid.spv.h"
#include "shaders/lcdhandheld.spv.h"
#include "shaders/scanlines.spv.h"
#include "shaders/sharp.spv.h"
#include "shaders/smooth.spv.h"

struct Params {  // the shaders' uniform block (std140: three vec4)
    float src[4];
    float dst[4];
    float opts[4];
};

const unsigned char* code(ScreenFilter f, size_t& len) {
    switch (f) {
    case ScreenFilter::Sharp: len = kShader_sharp_len; return kShader_sharp;
    case ScreenFilter::Smooth: len = kShader_smooth_len; return kShader_smooth;
    case ScreenFilter::Crt: len = kShader_crt_len; return kShader_crt;
    case ScreenFilter::Scanlines: len = kShader_scanlines_len; return kShader_scanlines;
    case ScreenFilter::LcdGrid: len = kShader_lcdgrid_len; return kShader_lcdgrid;
    case ScreenFilter::HandheldColor: len = kShader_handheld_len; return kShader_handheld;
    case ScreenFilter::LcdGridHandheldColor: len = kShader_lcdhandheld_len; return kShader_lcdhandheld;
    case ScreenFilter::CrtPlus: len = kShader_crtplus_len; return kShader_crtplus;
    case ScreenFilter::EdgeSmoothing: len = kShader_edgesmoothing_len; return kShader_edgesmoothing;
    case ScreenFilter::DsColour: len = kShader_dscolour_len; return kShader_dscolour;
    default: len = 0; return nullptr;
    }
}
}  // namespace

const char* filter_name(ScreenFilter f) {
    switch (f) {
    case ScreenFilter::None: return tr("None");
    case ScreenFilter::Sharp: return tr("Sharp pixels");
    case ScreenFilter::Smooth: return tr("Smooth edges");
    case ScreenFilter::Crt: return tr("CRT");
    case ScreenFilter::Scanlines: return tr("Scanlines (240p)");
    case ScreenFilter::LcdGrid: return tr("LCD Grid (DSi Subpixel)");
    case ScreenFilter::HandheldColor: return tr("Handheld Color (GBA LUT)");
    case ScreenFilter::LcdGridHandheldColor: return tr("LCD Grid + Handheld Color");
    case ScreenFilter::CrtPlus: return tr("CRT Plus");
    case ScreenFilter::EdgeSmoothing: return tr("Edge Smoothing");
    case ScreenFilter::DsColour: return tr("DS Colour");
    default: return "?";
    }
}

const char* filter_help(ScreenFilter f) {
    switch (f) {
    case ScreenFilter::None: return tr("The screens as drawn (or plain bilinear with \"Smooth scaling\").");
    case ScreenFilter::Sharp: return tr("Every pixel the same size at any window size, with clean edges.");
    case ScreenFilter::Smooth: return tr("Rounds the stair-steps on diagonal edges (xBR-style); flat areas stay as drawn.");
    case ScreenFilter::Crt: return tr("Scanlines and a red/green/blue mask, like a tube TV (best at 3x size and up).");
    case ScreenFilter::Scanlines: return tr("Clean horizontal scanlines per source pixel row; strength controls line darkness.");
    case ScreenFilter::LcdGrid: return tr("A DSi-style LCD subpixel grid with subtle gaps; strength controls grid visibility.");
    case ScreenFilter::HandheldColor: return tr("Washed, warm gamma like early-2000s handheld LCDs; strength blends to the curve.");
    case ScreenFilter::LcdGridHandheldColor: return tr("The LCD subpixel grid and the handheld colour curve in one pass.");
    case ScreenFilter::CrtPlus: return tr("Upgraded CRT: curvature, phosphor mask, beam scanlines, bloom and vignette.");
    case ScreenFilter::EdgeSmoothing: return tr("Edge-aware smoothing for pixel art (diagonal-aware; not xBR/ScaleFX).");
    case ScreenFilter::DsColour: return tr("Original DS/DSi LCD look: lifted blacks, cool washed gamma.");
    default: return "";
    }
}

bool ScreenFilters::init(SDL_Renderer* renderer) {
    shutdown();
    if (!renderer) return false;
    const char* name = SDL_GetRendererName(renderer);
#ifdef __PROSPERO__
    if (name && std::strcmp(name, "ps5gl") == 0) {
        if (!kq9e_ps5_filter_available()) return false;
        renderer_ = renderer;
        gl_mode_ = true;
        return true;
    }
#endif
    if (!name || std::strcmp(name, "gpu") != 0) return false;
    SDL_GPUDevice* dev = SDL_GetGPURendererDevice(renderer);
    if (!dev || !(SDL_GetGPUShaderFormats(dev) & SDL_GPU_SHADERFORMAT_SPIRV)) return false;
    renderer_ = renderer;
    for (int i = 1; i < int(ScreenFilter::Count); i++) {
        SDL_GPUShaderCreateInfo info{};
        size_t len = 0;
        info.code = code(ScreenFilter(i), len);
        info.code_size = len;
        info.entrypoint = "main";
        info.format = SDL_GPU_SHADERFORMAT_SPIRV;
        info.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;
        info.num_samplers = 1;
        info.num_uniform_buffers = 1;
        shaders_[i] = SDL_CreateGPUShader(dev, &info);
        if (!shaders_[i]) {
            SDL_Log("screen filters: shader %s did not load: %s", filter_name(ScreenFilter(i)), SDL_GetError());
            shutdown();
            return false;
        }
        for (int s = 0; s < 2; s++) {
            SDL_GPURenderStateCreateInfo st{};
            st.fragment_shader = shaders_[i];
            states_[i][s] = SDL_CreateGPURenderState(renderer, &st);
            if (!states_[i][s]) {
                SDL_Log("screen filters: %s", SDL_GetError());
                shutdown();
                return false;
            }
        }
    }
    renderer_ = renderer;
    return true;
}

void ScreenFilters::shutdown() {
    if (gl_mode_) {  // PS5 only: nothing of SDL's GPU renderer was made
#ifdef __PROSPERO__
        kq9e_ps5_filter_end();
#endif
        gl_mode_ = false;
        renderer_ = nullptr;
        return;
    }
    SDL_GPUDevice* dev = renderer_ ? SDL_GetGPURendererDevice(renderer_) : nullptr;
    for (int i = 0; i < int(ScreenFilter::Count); i++) {
        for (auto& st : states_[i])
            if (st) {
                SDL_DestroyGPURenderState(st);
                st = nullptr;
            }
        if (shaders_[i]) {
            if (dev) SDL_ReleaseGPUShader(dev, shaders_[i]);
            shaders_[i] = nullptr;
        }
    }
    renderer_ = nullptr;
}

bool ScreenFilters::begin(ScreenFilter f, int screen, SDL_Texture* tex, float dst_w, float dst_h, float strength) {
    if (!renderer_ || f == ScreenFilter::None || int(f) >= int(ScreenFilter::Count) ||
        screen < 0 || screen > 1 || !tex || (strength <= 0.f && f != ScreenFilter::Sharp))
        return false;
    if (gl_mode_) {  // PS5: the shim's GL renderer applies the filter to the next draw of this texture
        SDL_SetTextureScaleMode(tex, (f == ScreenFilter::Smooth || f == ScreenFilter::Crt) ? SDL_SCALEMODE_NEAREST : SDL_SCALEMODE_LINEAR);
#ifdef __PROSPERO__
        return kq9e_ps5_filter_begin(int(f), tex, dst_w, dst_h, strength);
#else
        return false;
#endif
    }
    SDL_GPURenderState* st = states_[int(f)][screen];
    if (!st) return false;
    float w = 0, h = 0;
    SDL_GetTextureSize(tex, &w, &h);
    Params p{{w, h, 1.f / w, 1.f / h}, {dst_w, dst_h, 1.f / dst_w, 1.f / dst_h}, {strength, 0, 0, 0}};
    SDL_SetGPURenderStateFragmentUniforms(st, 0, &p, sizeof p);
    SDL_SetTextureScaleMode(tex, (f == ScreenFilter::Smooth || f == ScreenFilter::Crt) ? SDL_SCALEMODE_NEAREST : SDL_SCALEMODE_LINEAR);
    SDL_SetGPURenderState(renderer_, st);
    return true;
}

void ScreenFilters::end() {
    if (gl_mode_) {
#ifdef __PROSPERO__
        kq9e_ps5_filter_end();
#endif
        return;
    }
    if (renderer_) SDL_SetGPURenderState(renderer_, nullptr);
}

}  // namespace kq9e

// SPDX-License-Identifier: GPL-3.0-or-later
//
// ps5/sdl3_shim/sdl3_shim_render.cpp
//
// Renderer half of the PS5 SDL3 compatibility layer. The kq9e frontend (SDL3
// 3.4.18) and ImGui's SDL3/SDLRenderer3 backend link against these symbols on a
// PS5 native title that provides EGL + OpenGL 3.3 core via ps5-opengl.
//
// EGL display/surface/context bootstrap adapted (with thanks) from
// PokeMMO-Prospero loader/src/linux_sdl.c (sdlGlCreateContext and friends),
// Copyright (c) its authors, used under its licence. The PS5-specific details
// (native window 0, fixed 1920x1080 surface, GL 3.3 core) are preserved.
//
// Only this file contains GL/EGL includes for the renderer shim.

#ifndef GL_GLEXT_PROTOTYPES
#define GL_GLEXT_PROTOTYPES 1
#endif

#include <SDL3/SDL.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GL/gl.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

// The screen filters as GLSL 330 core (generated from kq9e/shaders by build_gl.py; staged beside this file by
// ps5/build-title.sh). Index = kq9e::ScreenFilter; 0 (None) is null.
#include "screen_filter_glsl.h"

struct SDL_Renderer {
    SDL_Window* window = nullptr;
    int output_w = 1920;
    int output_h = 1080;

    // GL program + buffers
    GLuint program = 0;
    GLint u_screen = -1;
    GLint u_scale = -1;
    GLint u_tex = -1;
    GLint u_has_tex = -1;
    GLuint vbo = 0;
    GLuint ibo = 0;
    GLuint vao = 0;

    // state
    float sx = 1.0f;
    float sy = 1.0f;
    Uint8 draw_r = 0;
    Uint8 draw_g = 0;
    Uint8 draw_b = 0;
    Uint8 draw_a = 255;
    SDL_BlendMode draw_blend = SDL_BLENDMODE_NONE;

    // viewport
    SDL_Rect viewport{0, 0, 1920, 1080};
    bool viewport_explicit = false;

    // clip
    SDL_Rect clip{0, 0, 0, 0};
    bool clip_enabled = false;

    int vsync = 0;
};

namespace {

struct Vertex {
    float x, y;
    float u, v;
    float r, g, b, a;
};

struct TextureImpl {
    SDL_Texture base;
    SDL_Renderer* renderer = nullptr;
    int w = 0;
    int h = 0;
    SDL_PixelFormat format = SDL_PIXELFORMAT_UNKNOWN;
    SDL_TextureAccess access = SDL_TEXTUREACCESS_STATIC;
    GLuint gl_tex = 0;
    GLenum gl_format = GL_RGBA;
    SDL_BlendMode blend = SDL_BLENDMODE_BLEND;
    SDL_ScaleMode scale_mode = SDL_SCALEMODE_LINEAR;
    unsigned char* pixels = nullptr;
    size_t pixel_bytes = 0;
    bool locked = false;
    SDL_Rect locked_rect{0, 0, 0, 0};
};

// --- EGL / GL globals (one context per process) ---
static EGLDisplay g_egl_display = EGL_NO_DISPLAY;
static EGLSurface g_egl_surface = EGL_NO_SURFACE;
static EGLContext g_egl_context = EGL_NO_CONTEXT;
static bool g_egl_ready = false;
static int g_surface_w = 1920;
static int g_surface_h = 1080;
static bool g_display_logged = false;

static GLuint g_program = 0;
static GLint g_u_screen = -1;
static GLint g_u_scale = -1;
static GLint g_u_tex = -1;
static GLint g_u_has_tex = -1;
static GLuint g_vbo = 0;
static GLuint g_ibo = 0;
static GLuint g_white_tex = 0;

static bool g_gl_ready = false;

// --- screen filters (kq9e/screen_filter.cpp drives these through kq9e_ps5_filter_*) ---

// kq9e::ScreenFilter::Sharp (1) .. ::DsColour (10); index 0 (None) has no program.
static const int kFilterCount = 10;

struct FilterProgram {
    GLuint program = 0;
    GLint u_screen = -1;
    GLint u_scale = -1;
    GLint u_tex = -1;
    GLint p_src = -1;
    GLint p_dst = -1;
    GLint p_opts = -1;
};

static FilterProgram g_filters[kFilterCount + 1];
static int g_filter_ok = 0;

// The filter chosen for the next draw of g_filter_tex (one SDL_RenderTexture between begin() and end()).
static int g_filter_active = 0;
static SDL_Texture* g_filter_tex = nullptr;
static float g_filter_strength = 0.0f;
static float g_filter_dst_w = 0.0f;
static float g_filter_dst_h = 0.0f;

} // namespace

// ---------- helpers ----------

static void set_gl_blend(SDL_BlendMode mode) {
    if (mode == SDL_BLENDMODE_NONE) {
        glDisable(GL_BLEND);
        return;
    }
    glEnable(GL_BLEND);
    switch (mode) {
        case SDL_BLENDMODE_BLEND:
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            break;
        case SDL_BLENDMODE_BLEND_PREMULTIPLIED:
            glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
            break;
        case SDL_BLENDMODE_ADD:
            glBlendFunc(GL_SRC_ALPHA, GL_ONE);
            break;
        case SDL_BLENDMODE_ADD_PREMULTIPLIED:
            glBlendFunc(GL_ONE, GL_ONE);
            break;
        case SDL_BLENDMODE_MOD:
            glBlendFunc(GL_ZERO, GL_SRC_COLOR);
            break;
        case SDL_BLENDMODE_MUL:
            glBlendFunc(GL_DST_COLOR, GL_ONE_MINUS_SRC_ALPHA);
            break;
        default:
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            break;
    }
}

static GLuint compile_shader(GLenum type, const char* src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024];
        glGetShaderInfoLog(s, sizeof(log), nullptr, log);
        fprintf(stderr, "sdl3_shim: shader compile failed: %s\n", log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

static bool init_gl() {
    if (g_gl_ready) return true;

    static const char* vs_src =
        "#version 330 core\n"
        "layout(location=0) in vec2 aPos;\n"
        "layout(location=1) in vec2 aUV;\n"
        "layout(location=2) in vec4 aColor;\n"
        "uniform vec2 uScreen;\n"
        "uniform vec2 uScale;\n"
        "out vec2 vUV;\n"
        "out vec4 vColor;\n"
        "void main() {\n"
        "  vec2 p = aPos * uScale;\n"
        "  vec2 ndc = vec2(p.x / uScreen.x * 2.0 - 1.0, 1.0 - p.y / uScreen.y * 2.0);\n"
        "  gl_Position = vec4(ndc, 0.0, 1.0);\n"
        "  vUV = aUV;\n"
        "  vColor = aColor;\n"
        "}\n";
    static const char* fs_src =
        "#version 330 core\n"
        "in vec2 vUV;\n"
        "in vec4 vColor;\n"
        "uniform sampler2D uTex;\n"
        "uniform int uHasTex;\n"
        "out vec4 fragColor;\n"
        "void main() {\n"
        "  vec4 t = (uHasTex == 1) ? texture(uTex, vUV) : vec4(1.0);\n"
        "  fragColor = t * vColor;\n"
        "}\n";

    GLuint vs = compile_shader(GL_VERTEX_SHADER, vs_src);
    GLuint fs = compile_shader(GL_FRAGMENT_SHADER, fs_src);
    if (!vs || !fs) return false;

    g_program = glCreateProgram();
    glAttachShader(g_program, vs);
    glAttachShader(g_program, fs);
    glLinkProgram(g_program);
    GLint ok = 0;
    glGetProgramiv(g_program, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[1024];
        glGetProgramInfoLog(g_program, sizeof(log), nullptr, log);
        fprintf(stderr, "sdl3_shim: program link failed: %s\n", log);
        glDeleteProgram(g_program);
        g_program = 0;
        glDeleteShader(vs);
        glDeleteShader(fs);
        return false;
    }
    glDeleteShader(vs);
    glDeleteShader(fs);

    g_u_screen = glGetUniformLocation(g_program, "uScreen");
    g_u_scale = glGetUniformLocation(g_program, "uScale");
    g_u_tex = glGetUniformLocation(g_program, "uTex");
    g_u_has_tex = glGetUniformLocation(g_program, "uHasTex");

    glGenBuffers(1, &g_vbo);
    glGenBuffers(1, &g_ibo);

    // 1x1 white texture for textureless geometry
    glGenTextures(1, &g_white_tex);
    glBindTexture(GL_TEXTURE_2D, g_white_tex);
    unsigned char white[4] = {255, 255, 255, 255};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, white);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindTexture(GL_TEXTURE_2D, 0);

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    // Screen filters: one program per filter, same vertex stage as above but with the varying names the generated
    // fragment shaders use. A filter that does not build is simply unavailable; the rest (and the app) carry on.
    static const char* filter_vs_src =
        "#version 330 core\n"
        "layout(location=0) in vec2 aPos;\n"
        "layout(location=1) in vec2 aUV;\n"
        "layout(location=2) in vec4 aColor;\n"
        "uniform vec2 uScreen;\n"
        "uniform vec2 uScale;\n"
        "out vec2 v_uv;\n"
        "out vec4 v_color;\n"
        "void main() {\n"
        "  vec2 p = aPos * uScale;\n"
        "  vec2 ndc = vec2(p.x / uScreen.x * 2.0 - 1.0, 1.0 - p.y / uScreen.y * 2.0);\n"
        "  gl_Position = vec4(ndc, 0.0, 1.0);\n"
        "  v_uv = aUV;\n"
        "  v_color = aColor;\n"
        "}\n";

    g_filter_ok = 0;
    for (int i = 1; i <= kFilterCount; i++) {
        g_filters[i] = FilterProgram{};
        const char* fs_filter = kScreenFilterGlsl[i];
        if (!fs_filter) {
            fprintf(stderr, "sdl3_shim: screen filter %d: no GLSL source\n", i);
            continue;
        }
        GLuint fvs = compile_shader(GL_VERTEX_SHADER, filter_vs_src);
        GLuint ffs = compile_shader(GL_FRAGMENT_SHADER, fs_filter);
        if (!fvs || !ffs) {
            fprintf(stderr, "sdl3_shim: screen filter %d: shader compile failed\n", i);
            if (fvs) glDeleteShader(fvs);
            if (ffs) glDeleteShader(ffs);
            continue;
        }
        GLuint prog = glCreateProgram();
        glAttachShader(prog, fvs);
        glAttachShader(prog, ffs);
        glLinkProgram(prog);
        GLint linked = 0;
        glGetProgramiv(prog, GL_LINK_STATUS, &linked);
        glDeleteShader(fvs);
        glDeleteShader(ffs);
        if (!linked) {
            char log[1024];
            glGetProgramInfoLog(prog, sizeof(log), nullptr, log);
            fprintf(stderr, "sdl3_shim: screen filter %d: program link failed: %s\n", i, log);
            glDeleteProgram(prog);
            continue;
        }
        g_filters[i].program = prog;
        g_filters[i].u_screen = glGetUniformLocation(prog, "uScreen");
        g_filters[i].u_scale = glGetUniformLocation(prog, "uScale");
        g_filters[i].u_tex = glGetUniformLocation(prog, "u_texture");
        g_filters[i].p_src = glGetUniformLocation(prog, "P.src");
        g_filters[i].p_dst = glGetUniformLocation(prog, "P.dst");
        g_filters[i].p_opts = glGetUniformLocation(prog, "P.opts");
        g_filter_ok++;
    }
    fprintf(stderr, "sdl3_shim: screen filters: %d/%d GL programs compiled\n", g_filter_ok, kFilterCount);

    g_gl_ready = true;
    return true;
}

static bool format_gl(SDL_PixelFormat fmt, GLenum* out) {
    if (fmt == SDL_PIXELFORMAT_ARGB8888 || fmt == SDL_PIXELFORMAT_ARGB32 ||
        fmt == SDL_PIXELFORMAT_BGRA32) {
        *out = GL_BGRA;
        return true;
    }
    if (fmt == SDL_PIXELFORMAT_RGBA32 || fmt == SDL_PIXELFORMAT_ABGR8888 ||
        fmt == SDL_PIXELFORMAT_ABGR32) {
        *out = GL_RGBA;
        return true;
    }
    return false;
}

static void apply_viewport(SDL_Renderer* r) {
    if (r->viewport_explicit) {
        glViewport(r->viewport.x, r->output_h - (r->viewport.y + r->viewport.h),
                   r->viewport.w, r->viewport.h);
    } else {
        glViewport(0, 0, r->output_w, r->output_h);
    }
}

static void apply_scissor(SDL_Renderer* r) {
    int vp_x = 0, vp_y = 0, vp_w = r->output_w, vp_h = r->output_h;
    if (r->viewport_explicit) {
        vp_x = r->viewport.x;
        vp_y = r->viewport.y;
        vp_w = r->viewport.w;
        vp_h = r->viewport.h;
    }
    if (!r->clip_enabled) {
        glDisable(GL_SCISSOR_TEST);
        return;
    }
    int cx, cy_bottom, cw, ch;
    if (r->viewport_explicit) {
        cx = vp_x + r->clip.x;
        cy_bottom = r->output_h - (vp_y + r->clip.y + r->clip.h);
        cw = r->clip.w;
        ch = r->clip.h;
    } else {
        cx = r->clip.x;
        cy_bottom = r->output_h - (r->clip.y + r->clip.h);
        cw = r->clip.w;
        ch = r->clip.h;
    }
    int vp_bottom = r->output_h - (vp_y + vp_h);
    int x1 = (cx > vp_x) ? cx : vp_x;
    int y1 = (cy_bottom > vp_bottom) ? cy_bottom : vp_bottom;
    int x2 = (cx + cw < vp_x + vp_w) ? (cx + cw) : (vp_x + vp_w);
    int y2 = (cy_bottom + ch < vp_bottom + vp_h) ? (cy_bottom + ch) : (vp_bottom + vp_h);
    cw = x2 - x1;
    ch = y2 - y1;
    if (cw <= 0 || ch <= 0) {
        glEnable(GL_SCISSOR_TEST);
        glScissor(x1, y1, 0, 0);
        return;
    }
    glEnable(GL_SCISSOR_TEST);
    glScissor(x1, y1, cw, ch);
}

// ---------- EGL bootstrap helper ----------

static void egl_teardown_partial() {
    if (g_egl_display != EGL_NO_DISPLAY) {
        if (g_egl_context != EGL_NO_CONTEXT) {
            eglDestroyContext(g_egl_display, g_egl_context);
        }
        if (g_egl_surface != EGL_NO_SURFACE) {
            eglDestroySurface(g_egl_display, g_egl_surface);
        }
        eglTerminate(g_egl_display);
    }
    g_egl_context = EGL_NO_CONTEXT;
    g_egl_surface = EGL_NO_SURFACE;
    g_egl_display = EGL_NO_DISPLAY;
    g_egl_ready = false;
}

static bool egl_bootstrap() {
    if (g_egl_ready) return true;

    // clean any partial state from a previous failed attempt
    if (g_egl_display != EGL_NO_DISPLAY) {
        egl_teardown_partial();
    }

    g_egl_display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    // Optional 4K display mode request (ps5-opengl SDK). Best-effort: never fail boot.
    {
        typedef EGLBoolean (*set_mode_fn)(EGLDisplay, EGLint, EGLint);
        typedef EGLBoolean (*set_refresh_fn)(EGLDisplay, EGLint);
        set_mode_fn set_mode = (set_mode_fn)eglGetProcAddress("eglSetDisplayModePS5");
        set_refresh_fn set_refresh = (set_refresh_fn)eglGetProcAddress("eglSetDisplayRefreshPS5");
        if (set_mode && set_refresh) {
            EGLBoolean ok1 = set_mode(g_egl_display, 3840, 2160);
            EGLBoolean ok2 = set_refresh(g_egl_display, 60);
            fprintf(stderr, "[display] request 3840x2160@60 -> %s\n", (ok1 && ok2) ? "ok" : "failed");
        } else {
            fprintf(stderr, "[display] eglSetDisplayModePS5 unavailable; staying default\n");
        }
    }
    if (g_egl_display == EGL_NO_DISPLAY || !eglInitialize(g_egl_display, nullptr, nullptr)) {
        fprintf(stderr, "sdl3_shim: EGL initialize failed (0x%x)\n", eglGetError());
        egl_teardown_partial();
        return false;
    }
    if (!eglBindAPI(EGL_OPENGL_API)) {
        fprintf(stderr, "sdl3_shim: eglBindAPI failed (0x%x)\n", eglGetError());
        egl_teardown_partial();
        return false;
    }
    const EGLint config_attributes[] = {
        EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT,
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
        EGL_RED_SIZE, 8,
        EGL_GREEN_SIZE, 8,
        EGL_BLUE_SIZE, 8,
        EGL_ALPHA_SIZE, 8,
        EGL_DEPTH_SIZE, 16,
        EGL_NONE
    };
    EGLConfig config = nullptr;
    EGLint count = 0;
    if (!eglChooseConfig(g_egl_display, config_attributes, &config, 1, &count) || count < 1) {
        fprintf(stderr, "sdl3_shim: eglChooseConfig failed (0x%x)\n", eglGetError());
        egl_teardown_partial();
        return false;
    }
    g_egl_surface = eglCreateWindowSurface(g_egl_display, config, (EGLNativeWindowType)0, nullptr);
    if (g_egl_surface == EGL_NO_SURFACE) {
        fprintf(stderr, "sdl3_shim: eglCreateWindowSurface failed (0x%x)\n", eglGetError());
        egl_teardown_partial();
        return false;
    }
    const EGLint context_attributes[] = {
        EGL_CONTEXT_MAJOR_VERSION_KHR, 3,
        EGL_CONTEXT_MINOR_VERSION_KHR, 3,
        EGL_NONE
    };
    g_egl_context = eglCreateContext(g_egl_display, config, EGL_NO_CONTEXT, context_attributes);
    if (g_egl_context == EGL_NO_CONTEXT) {
        fprintf(stderr, "sdl3_shim: eglCreateContext failed (0x%x)\n", eglGetError());
        egl_teardown_partial();
        return false;
    }
    if (!eglMakeCurrent(g_egl_display, g_egl_surface, g_egl_surface, g_egl_context)) {
        fprintf(stderr, "sdl3_shim: eglMakeCurrent failed (0x%x)\n", eglGetError());
        egl_teardown_partial();
        return false;
    }
    eglSwapInterval(g_egl_display, 1);
    g_egl_ready = true;
    return true;
}

// ---------- extern "C" implementations ----------

extern "C" {

extern "C" void kq9e_ps5_set_window_size(int w, int h);

// Defined at the end of this file (see "screen filters"), declared here for SDL_DestroyRenderer.
bool kq9e_ps5_filter_available(void);
bool kq9e_ps5_filter_begin(int filter, SDL_Texture* tex, float dst_w, float dst_h, float strength);
void kq9e_ps5_filter_end(void);

SDL_Renderer* SDL_CreateRenderer(SDL_Window* window, const char* name) {
    if (name && name[0] != '\0') {
        // Accept a small set of "default-ish" names; reject "gpu", "vulkan", and
        // anything unknown (screen_filter probes "gpu" and expects failure).
        if (std::strcmp(name, "opengl") != 0 && std::strcmp(name, "software") != 0 &&
            std::strcmp(name, "null") != 0) {
            SDL_SetError("renderer '%s' not available on PS5", name);
            fprintf(stderr, "sdl3_shim: renderer '%s' not available on PS5\n", name);
            return nullptr;
        }
    }

    if (!egl_bootstrap() || !g_egl_ready) {
        SDL_SetError("EGL bootstrap failed");
        return nullptr;
    }
    if (!eglMakeCurrent(g_egl_display, g_egl_surface, g_egl_surface, g_egl_context)) {
        SDL_SetError("eglMakeCurrent failed");
        return nullptr;
    }

    if (!init_gl()) {
        SDL_SetError("GL init failed");
        return nullptr;
    }

    SDL_Renderer* r = (SDL_Renderer*)std::calloc(1, sizeof(SDL_Renderer));
    if (!r) return nullptr;
    r->window = window;

    EGLint w = 0, h = 0;
    if (g_egl_surface != EGL_NO_SURFACE) {
        if (eglQuerySurface(g_egl_display, g_egl_surface, EGL_WIDTH, &w) && w > 0) r->output_w = w;
        if (eglQuerySurface(g_egl_display, g_egl_surface, EGL_HEIGHT, &h) && h > 0) r->output_h = h;
    }
    if (r->output_w <= 0) r->output_w = 1920;
    if (r->output_h <= 0) r->output_h = 1080;
    g_surface_w = r->output_w;
    g_surface_h = r->output_h;
    if (!g_display_logged) {
        fprintf(stderr, "[display] output %dx%d\n", g_surface_w, g_surface_h);
        g_display_logged = true;
    }
    kq9e_ps5_set_window_size(g_surface_w, g_surface_h);
    r->viewport.x = 0; r->viewport.y = 0;
    r->viewport.w = r->output_w; r->viewport.h = r->output_h;
    r->sx = 1.0f; r->sy = 1.0f;
    r->draw_a = 255;
    r->draw_blend = SDL_BLENDMODE_NONE;

    // share GL objects
    r->program = g_program;
    r->u_screen = g_u_screen;
    r->u_scale = g_u_scale;
    r->u_tex = g_u_tex;
    r->u_has_tex = g_u_has_tex;
    r->vbo = g_vbo;
    r->ibo = g_ibo;

    glGenVertexArrays(1, &r->vao);
    glBindVertexArray(r->vao);

    return r;
}

SDL_Renderer* SDL_CreateRendererWithProperties(SDL_PropertiesID props) {
    (void)props;
    SDL_SetError("not implemented");
    return nullptr;
}

SDL_GPUDevice* SDL_GetGPURendererDevice(SDL_Renderer* renderer) {
    (void)renderer;
    return nullptr;
}

SDL_Renderer* SDL_CreateSoftwareRenderer(SDL_Surface* surface) {
    (void)surface;
    SDL_SetError("not implemented");
    return nullptr;
}

SDL_Renderer* SDL_GetRenderer(SDL_Window* window) {
    (void)window;
    return nullptr;
}

SDL_Window* SDL_GetRenderWindow(SDL_Renderer* renderer) {
    return renderer ? renderer->window : nullptr;
}

const char* SDL_GetRendererName(SDL_Renderer* renderer) {
    (void)renderer;
    return "ps5gl";
}

SDL_PropertiesID SDL_GetRendererProperties(SDL_Renderer* renderer) {
    (void)renderer;
    return 0;
}

bool SDL_GetRenderOutputSize(SDL_Renderer* renderer, int* w, int* h) {
    if (!renderer) return false;
    if (w) *w = renderer->output_w;
    if (h) *h = renderer->output_h;
    return true;
}

bool SDL_GetCurrentRenderOutputSize(SDL_Renderer* renderer, int* w, int* h) {
    return SDL_GetRenderOutputSize(renderer, w, h);
}

SDL_Texture* SDL_CreateTexture(SDL_Renderer* renderer, SDL_PixelFormat format,
                              SDL_TextureAccess access, int w, int h) {
    if (!renderer) {
        SDL_SetError("invalid renderer");
        return nullptr;
    }
    GLenum glfmt = GL_RGBA;
    if (!format_gl(format, &glfmt)) {
        SDL_SetError("unsupported pixel format");
        return nullptr;
    }
    if (w <= 0 || h <= 0) {
        SDL_SetError("invalid texture size");
        return nullptr;
    }
    TextureImpl* ti = (TextureImpl*)std::calloc(1, sizeof(TextureImpl));
    if (!ti) return nullptr;
    ti->base.format = format;
    ti->base.w = w;
    ti->base.h = h;
    ti->base.refcount = 1;
    SDL_Texture* t = &ti->base;
    ((TextureImpl*)t)->renderer = renderer;
    ((TextureImpl*)t)->w = w;
    ((TextureImpl*)t)->h = h;
    ((TextureImpl*)t)->format = format;
    ((TextureImpl*)t)->access = access;
    ((TextureImpl*)t)->gl_format = glfmt;
    ((TextureImpl*)t)->blend = SDL_BLENDMODE_BLEND; // alpha formats (all supported here) default to BLEND
    ((TextureImpl*)t)->scale_mode = SDL_SCALEMODE_LINEAR;

    glGenTextures(1, &((TextureImpl*)t)->gl_tex);
    glBindTexture(GL_TEXTURE_2D, ((TextureImpl*)t)->gl_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, glfmt, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);

    if (access == SDL_TEXTUREACCESS_STREAMING) {
        ((TextureImpl*)t)->pixels = (unsigned char*)std::calloc((size_t)w * h * 4, 1);
        ((TextureImpl*)t)->pixel_bytes = (size_t)w * h * 4;
    }
    return t;
}

SDL_Texture* SDL_CreateTextureFromSurface(SDL_Renderer* renderer, SDL_Surface* surface) {
    (void)renderer; (void)surface;
    SDL_SetError("not implemented");
    return nullptr;
}

SDL_Texture* SDL_CreateTextureWithProperties(SDL_Renderer* renderer, SDL_PropertiesID props) {
    (void)renderer; (void)props;
    SDL_SetError("not implemented");
    return nullptr;
}

SDL_Renderer* SDL_GetRendererFromTexture(SDL_Texture* texture) {
    return texture ? ((TextureImpl*)texture)->renderer : nullptr;
}

bool SDL_GetTextureSize(SDL_Texture* texture, float* w, float* h) {
    if (!texture) return false;
    if (w) *w = (float)((TextureImpl*)texture)->w;
    if (h) *h = (float)((TextureImpl*)texture)->h;
    return true;
}

bool SDL_SetTexturePalette(SDL_Texture* texture, SDL_Palette* palette) {
    (void)texture; (void)palette;
    return false;
}

SDL_Palette* SDL_GetTexturePalette(SDL_Texture* texture) {
    (void)texture;
    return nullptr;
}

bool SDL_SetTextureColorMod(SDL_Texture* texture, Uint8 r, Uint8 g, Uint8 b) {
    (void)texture; (void)r; (void)g; (void)b;
    return true;
}

bool SDL_SetTextureColorModFloat(SDL_Texture* texture, float r, float g, float b) {
    (void)texture; (void)r; (void)g; (void)b;
    return true;
}

bool SDL_GetTextureColorMod(SDL_Texture* texture, Uint8* r, Uint8* g, Uint8* b) {
    if (r) *r = 255; if (g) *g = 255; if (b) *b = 255;
    (void)texture;
    return true;
}

bool SDL_GetTextureColorModFloat(SDL_Texture* texture, float* r, float* g, float* b) {
    if (r) *r = 1.0f; if (g) *g = 1.0f; if (b) *b = 1.0f;
    (void)texture;
    return true;
}

bool SDL_SetTextureAlphaMod(SDL_Texture* texture, Uint8 alpha) {
    (void)texture; (void)alpha;
    return true;
}

bool SDL_SetTextureAlphaModFloat(SDL_Texture* texture, float alpha) {
    (void)texture; (void)alpha;
    return true;
}

bool SDL_GetTextureAlphaMod(SDL_Texture* texture, Uint8* alpha) {
    if (alpha) *alpha = 255;
    (void)texture;
    return true;
}

bool SDL_GetTextureAlphaModFloat(SDL_Texture* texture, float* alpha) {
    if (alpha) *alpha = 1.0f;
    (void)texture;
    return true;
}

bool SDL_SetTextureBlendMode(SDL_Texture* texture, SDL_BlendMode blendMode) {
    if (!texture) return false;
    ((TextureImpl*)texture)->blend = blendMode;
    return true;
}

bool SDL_GetTextureBlendMode(SDL_Texture* texture, SDL_BlendMode* blendMode) {
    if (!texture || !blendMode) return false;
    *blendMode = ((TextureImpl*)texture)->blend;
    return true;
}

bool SDL_SetTextureScaleMode(SDL_Texture* texture, SDL_ScaleMode scaleMode) {
    if (!texture) return false;
    ((TextureImpl*)texture)->scale_mode = scaleMode;
    GLenum f = (scaleMode == SDL_SCALEMODE_NEAREST || scaleMode == SDL_SCALEMODE_PIXELART)
                   ? GL_NEAREST : GL_LINEAR;
    glBindTexture(GL_TEXTURE_2D, ((TextureImpl*)texture)->gl_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, f);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, f);
    glBindTexture(GL_TEXTURE_2D, 0);
    return true;
}

bool SDL_GetTextureScaleMode(SDL_Texture* texture, SDL_ScaleMode* scaleMode) {
    if (!texture || !scaleMode) return false;
    *scaleMode = ((TextureImpl*)texture)->scale_mode;
    return true;
}

bool SDL_UpdateTexture(SDL_Texture* texture, const SDL_Rect* rect, const void* pixels, int pitch) {
    if (!texture || !pixels) {
        SDL_SetError("invalid params");
        return false;
    }
    if (rect) {
        if (rect->x < 0 || rect->y < 0 || rect->w < 0 || rect->h < 0 ||
            rect->x + rect->w > ((TextureImpl*)texture)->w ||
            rect->y + rect->h > ((TextureImpl*)texture)->h) {
            SDL_SetError("invalid rect");
            return false;
        }
    }
    int x = 0, y = 0, w = ((TextureImpl*)texture)->w, h = ((TextureImpl*)texture)->h;
    if (rect) { x = rect->x; y = rect->y; w = rect->w; h = rect->h; }
    if (w <= 0 || h <= 0) return true;

    glBindTexture(GL_TEXTURE_2D, ((TextureImpl*)texture)->gl_tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, pitch / 4);
    glTexSubImage2D(GL_TEXTURE_2D, 0, x, y, w, h, ((TextureImpl*)texture)->gl_format, GL_UNSIGNED_BYTE, pixels);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glBindTexture(GL_TEXTURE_2D, 0);
    return true;
}

bool SDL_UpdateYUVTexture(SDL_Texture* texture, const SDL_Rect* rect,
                          const Uint8* Yplane, int Ypitch,
                          const Uint8* Uplane, int Upitch,
                          const Uint8* Vplane, int Vpitch) {
    (void)texture; (void)rect; (void)Yplane; (void)Ypitch;
    (void)Uplane; (void)Upitch; (void)Vplane; (void)Vpitch;
    SDL_SetError("not supported");
    return false;
}

bool SDL_UpdateNVTexture(SDL_Texture* texture, const SDL_Rect* rect,
                         const Uint8* Yplane, int Ypitch,
                         const Uint8* UVplane, int UVpitch) {
    (void)texture; (void)rect; (void)Yplane; (void)Ypitch;
    (void)UVplane; (void)UVpitch;
    SDL_SetError("not supported");
    return false;
}

bool SDL_LockTexture(SDL_Texture* texture, const SDL_Rect* rect, void** pixels, int* pitch) {
    if (!texture) return false;
    if (((TextureImpl*)texture)->access != SDL_TEXTUREACCESS_STREAMING) {
        SDL_SetError("texture must be streaming");
        return false;
    }
    if (rect) {
        if (rect->x < 0 || rect->y < 0 || rect->w < 0 || rect->h < 0 ||
            rect->x + rect->w > ((TextureImpl*)texture)->w ||
            rect->y + rect->h > ((TextureImpl*)texture)->h) {
            SDL_SetError("invalid rect");
            return false;
        }
    }
    if (!((TextureImpl*)texture)->pixels) {
        ((TextureImpl*)texture)->pixels = (unsigned char*)std::calloc((size_t)((TextureImpl*)texture)->w * ((TextureImpl*)texture)->h * 4, 1);
        ((TextureImpl*)texture)->pixel_bytes = (size_t)((TextureImpl*)texture)->w * ((TextureImpl*)texture)->h * 4;
    }
    int x = 0, y = 0, w = ((TextureImpl*)texture)->w, h = ((TextureImpl*)texture)->h;
    if (rect) { x = rect->x; y = rect->y; w = rect->w; h = rect->h; }
    ((TextureImpl*)texture)->locked = true;
    if (rect) ((TextureImpl*)texture)->locked_rect = *rect;
    else ((TextureImpl*)texture)->locked_rect = SDL_Rect{0, 0, ((TextureImpl*)texture)->w, ((TextureImpl*)texture)->h};

    if (pixels) *pixels = ((TextureImpl*)texture)->pixels + (size_t)(y * ((TextureImpl*)texture)->w + x) * 4;
    if (pitch) *pitch = ((TextureImpl*)texture)->w * 4;
    return true;
}

bool SDL_LockTextureToSurface(SDL_Texture* texture, const SDL_Rect* rect, SDL_Surface** surface) {
    (void)texture; (void)rect; (void)surface;
    SDL_SetError("not supported");
    return false;
}

void SDL_UnlockTexture(SDL_Texture* texture) {
    if (!texture || !((TextureImpl*)texture)->locked) return;
    SDL_Rect r = ((TextureImpl*)texture)->locked_rect;
    const void* ptr = ((TextureImpl*)texture)->pixels + (size_t)(r.y * ((TextureImpl*)texture)->w + r.x) * 4;
    SDL_UpdateTexture(texture, &r, ptr, ((TextureImpl*)texture)->w * 4);
    ((TextureImpl*)texture)->locked = false;
}

bool SDL_SetRenderTarget(SDL_Renderer* renderer, SDL_Texture* texture) {
    (void)renderer; (void)texture;
    SDL_SetError("render targets not supported");
    return false;
}

SDL_Texture* SDL_GetRenderTarget(SDL_Renderer* renderer) {
    (void)renderer;
    return nullptr;
}

// Logical presentation / coords
bool SDL_SetRenderLogicalPresentation(SDL_Renderer* renderer, int w, int h, SDL_RendererLogicalPresentation mode) {
    (void)renderer; (void)w; (void)h; (void)mode;
    return true;
}

bool SDL_GetRenderLogicalPresentation(SDL_Renderer* renderer, int* w, int* h, SDL_RendererLogicalPresentation* mode) {
    if (w) *w = 0; if (h) *h = 0; if (mode) *mode = SDL_LOGICAL_PRESENTATION_DISABLED;
    (void)renderer;
    return true;
}

bool SDL_GetRenderLogicalPresentationRect(SDL_Renderer* renderer, SDL_FRect* rect) {
    if (rect) *rect = SDL_FRect{0, 0, 0, 0};
    (void)renderer;
    return true;
}

bool SDL_RenderCoordinatesFromWindow(SDL_Renderer* renderer, float window_x, float window_y, float* x, float* y) {
    if (!renderer) return false;
    if (x) *x = window_x / renderer->sx;
    if (y) *y = window_y / renderer->sy;
    return true;
}

bool SDL_RenderCoordinatesToWindow(SDL_Renderer* renderer, float x, float y, float* window_x, float* window_y) {
    if (!renderer) return false;
    if (window_x) *window_x = x * renderer->sx;
    if (window_y) *window_y = y * renderer->sy;
    return true;
}

bool SDL_ConvertEventToRenderCoordinates(SDL_Renderer* renderer, SDL_Event* event) {
    (void)renderer; (void)event;
    return true;
}

// Viewport / clip / scale
bool SDL_SetRenderViewport(SDL_Renderer* renderer, const SDL_Rect* rect) {
    if (!renderer) return false;
    if (rect) {
        renderer->viewport = *rect;
        renderer->viewport_explicit = true;
    } else {
        renderer->viewport.x = 0; renderer->viewport.y = 0;
        renderer->viewport.w = renderer->output_w;
        renderer->viewport.h = renderer->output_h;
        renderer->viewport_explicit = false;
    }
    apply_viewport(renderer);
    return true;
}

bool SDL_GetRenderViewport(SDL_Renderer* renderer, SDL_Rect* rect) {
    if (!renderer || !rect) return false;
    if (renderer->viewport_explicit) {
        *rect = renderer->viewport;
    } else {
        rect->x = 0; rect->y = 0;
        rect->w = renderer->output_w;
        rect->h = renderer->output_h;
    }
    return true;
}

bool SDL_RenderViewportSet(SDL_Renderer* renderer) {
    if (!renderer) return false;
    return renderer->viewport_explicit;
}

bool SDL_GetRenderSafeArea(SDL_Renderer* renderer, SDL_Rect* rect) {
    if (!renderer || !rect) return false;
    rect->x = 0; rect->y = 0;
    rect->w = renderer->output_w;
    rect->h = renderer->output_h;
    return true;
}

bool SDL_SetRenderClipRect(SDL_Renderer* renderer, const SDL_Rect* rect) {
    if (!renderer) return false;
    if (rect) {
        renderer->clip = *rect;
        renderer->clip_enabled = true;
    } else {
        renderer->clip.x = 0; renderer->clip.y = 0;
        renderer->clip.w = 0; renderer->clip.h = 0;
        renderer->clip_enabled = false;
    }
    return true;
}

bool SDL_GetRenderClipRect(SDL_Renderer* renderer, SDL_Rect* rect) {
    if (!renderer || !rect) return false;
    *rect = renderer->clip;
    return true;
}

bool SDL_RenderClipEnabled(SDL_Renderer* renderer) {
    if (!renderer) return false;
    return renderer->clip_enabled;
}

bool SDL_SetRenderScale(SDL_Renderer* renderer, float scaleX, float scaleY) {
    if (!renderer) return false;
    renderer->sx = (scaleX == 0.0f) ? 1.0f : scaleX;
    renderer->sy = (scaleY == 0.0f) ? 1.0f : scaleY;
    return true;
}

bool SDL_GetRenderScale(SDL_Renderer* renderer, float* scaleX, float* scaleY) {
    if (!renderer) return false;
    if (scaleX) *scaleX = renderer->sx;
    if (scaleY) *scaleY = renderer->sy;
    return true;
}

bool SDL_SetRenderDrawColor(SDL_Renderer* renderer, Uint8 r, Uint8 g, Uint8 b, Uint8 a) {
    if (!renderer) return false;
    renderer->draw_r = r;
    renderer->draw_g = g;
    renderer->draw_b = b;
    renderer->draw_a = a;
    return true;
}

bool SDL_SetRenderDrawColorFloat(SDL_Renderer* renderer, float r, float g, float b, float a) {
    if (!renderer) return false;
    renderer->draw_r = (Uint8)(r * 255.0f);
    renderer->draw_g = (Uint8)(g * 255.0f);
    renderer->draw_b = (Uint8)(b * 255.0f);
    renderer->draw_a = (Uint8)(a * 255.0f);
    return true;
}

bool SDL_GetRenderDrawColor(SDL_Renderer* renderer, Uint8* r, Uint8* g, Uint8* b, Uint8* a) {
    if (!renderer) return false;
    if (r) *r = renderer->draw_r;
    if (g) *g = renderer->draw_g;
    if (b) *b = renderer->draw_b;
    if (a) *a = renderer->draw_a;
    return true;
}

bool SDL_GetRenderDrawColorFloat(SDL_Renderer* renderer, float* r, float* g, float* b, float* a) {
    if (!renderer) return false;
    if (r) *r = renderer->draw_r / 255.0f;
    if (g) *g = renderer->draw_g / 255.0f;
    if (b) *b = renderer->draw_b / 255.0f;
    if (a) *a = renderer->draw_a / 255.0f;
    return true;
}

bool SDL_SetRenderColorScale(SDL_Renderer* renderer, float scale) {
    (void)renderer; (void)scale;
    return true;
}

bool SDL_GetRenderColorScale(SDL_Renderer* renderer, float* scale) {
    if (scale) *scale = 1.0f;
    (void)renderer;
    return true;
}

bool SDL_SetRenderDrawBlendMode(SDL_Renderer* renderer, SDL_BlendMode blendMode) {
    if (!renderer) return false;
    renderer->draw_blend = blendMode;
    return true;
}

bool SDL_GetRenderDrawBlendMode(SDL_Renderer* renderer, SDL_BlendMode* blendMode) {
    if (!renderer || !blendMode) return false;
    *blendMode = renderer->draw_blend;
    return true;
}

bool SDL_RenderClear(SDL_Renderer* renderer) {
    if (!renderer) return false;
    glDisable(GL_SCISSOR_TEST);
    glViewport(0, 0, renderer->output_w, renderer->output_h);
    glClearColor(renderer->draw_r / 255.0f, renderer->draw_g / 255.0f,
                renderer->draw_b / 255.0f, renderer->draw_a / 255.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    return true;
}

bool SDL_RenderFillRect(SDL_Renderer* renderer, const SDL_FRect* rect) {
    if (!renderer) return false;
    if (renderer->clip_enabled && (renderer->clip.w <= 0 || renderer->clip.h <= 0)) return true;

    SDL_FRect r;
    if (rect) {
        r = *rect;
    } else {
        r.x = 0.0f;
        r.y = 0.0f;
        r.w = (float)renderer->output_w / renderer->sx;
        r.h = (float)renderer->output_h / renderer->sy;
    }

    float xy[8] = { r.x, r.y, r.x + r.w, r.y, r.x, r.y + r.h, r.x + r.w, r.y + r.h };
    SDL_FColor col = { renderer->draw_r / 255.0f, renderer->draw_g / 255.0f,
                       renderer->draw_b / 255.0f, renderer->draw_a / 255.0f };
    SDL_FColor colors[4] = { col, col, col, col };
    float uv[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
    static const int idx[6] = { 0, 1, 2, 1, 3, 2 };
    return SDL_RenderGeometryRaw(renderer, nullptr, xy, 2 * (int)sizeof(float),
                                 colors, (int)sizeof(SDL_FColor), uv, 2 * (int)sizeof(float),
                                 4, idx, 6, 4);
}

bool SDL_RenderTexture(SDL_Renderer* renderer, SDL_Texture* texture,
                       const SDL_FRect* srcrect, const SDL_FRect* dstrect) {
    if (!renderer || !texture) {
        SDL_SetError("invalid params");
        return false;
    }
    if (renderer->clip_enabled && (renderer->clip.w <= 0 || renderer->clip.h <= 0)) return true;

    float sx1 = 0.0f, sy1 = 0.0f, sx2 = (float)((TextureImpl*)texture)->w, sy2 = (float)((TextureImpl*)texture)->h;
    if (srcrect) {
        sx1 = srcrect->x;
        sy1 = srcrect->y;
        sx2 = srcrect->x + srcrect->w;
        sy2 = srcrect->y + srcrect->h;
    }
    float dx1 = 0.0f, dy1 = 0.0f, dx2 = (float)renderer->output_w, dy2 = (float)renderer->output_h;
    if (dstrect) {
        dx1 = dstrect->x;
        dy1 = dstrect->y;
        dx2 = dstrect->x + dstrect->w;
        dy2 = dstrect->y + dstrect->h;
    }

    float xy[8] = { dx1, dy1, dx2, dy1, dx1, dy2, dx2, dy2 };
    float uv[8] = { sx1 / (float)((TextureImpl*)texture)->w, sy1 / (float)((TextureImpl*)texture)->h,
                    sx2 / (float)((TextureImpl*)texture)->w, sy1 / (float)((TextureImpl*)texture)->h,
                    sx1 / (float)((TextureImpl*)texture)->w, sy2 / (float)((TextureImpl*)texture)->h,
                    sx2 / (float)((TextureImpl*)texture)->w, sy2 / (float)((TextureImpl*)texture)->h };
    SDL_FColor col = { 1.0f, 1.0f, 1.0f, 1.0f };
    SDL_FColor colors[4] = { col, col, col, col };
    static const int idx[6] = { 0, 1, 2, 1, 3, 2 };
    return SDL_RenderGeometryRaw(renderer, texture, xy, 2 * (int)sizeof(float),
                                 colors, (int)sizeof(SDL_FColor), uv, 2 * (int)sizeof(float),
                                 4, idx, 6, 4);
}

bool SDL_RenderGeometryRaw(SDL_Renderer* renderer, SDL_Texture* texture,
                          const float* xy, int xy_stride,
                          const SDL_FColor* color, int color_stride,
                          const float* uv, int uv_stride,
                          int num_vertices,
                          const void* indices, int num_indices, int size_indices) {
    if (!renderer) return false;
    if (!xy || !color) {
        SDL_SetError("invalid params");
        return false;
    }
    if (texture) {
        if (((TextureImpl*)texture)->renderer != renderer) {
            SDL_SetError("texture mismatch");
            return false;
        }
        if (!uv) {
            SDL_SetError("uv required for textured geometry");
            return false;
        }
    }
    if (num_vertices < 3) {
        SDL_SetError("num_vertices < 3");
        return false;
    }

    int count = indices ? num_indices : num_vertices;
    if (indices) {
        if (size_indices != 1 && size_indices != 2 && size_indices != 4) {
            SDL_SetError("bad size_indices");
            return false;
        }
        // validate every index < num_vertices
        for (int i = 0; i < num_indices; i++) {
            unsigned int idx = 0;
            if (size_indices == 1) idx = ((const unsigned char*)indices)[i];
            else if (size_indices == 2) idx = ((const unsigned short*)indices)[i];
            else idx = ((const unsigned int*)indices)[i];
            if ((int)idx >= num_vertices) {
                SDL_SetError("index out of range");
                return false;
            }
        }
    }
    if (count % 3 != 0) {
        SDL_SetError("vertex count not multiple of 3");
        return false;
    }

    if (renderer->clip_enabled && (renderer->clip.w <= 0 || renderer->clip.h <= 0)) return true;

    std::vector<Vertex> verts((size_t)num_vertices);
    for (int i = 0; i < num_vertices; i++) {
        const float* pxy = (const float*)((const char*)xy + (size_t)i * xy_stride);
        const SDL_FColor* pc = (const SDL_FColor*)((const char*)color + (size_t)i * color_stride);
        verts[i].x = pxy[0];
        verts[i].y = pxy[1];
        if (uv) {
            const float* puv = (const float*)((const char*)uv + (size_t)i * uv_stride);
            verts[i].u = puv[0];
            verts[i].v = puv[1];
        } else {
            verts[i].u = 0.0f;
            verts[i].v = 0.0f;
        }
        verts[i].r = pc->r;
        verts[i].g = pc->g;
        verts[i].b = pc->b;
        verts[i].a = pc->a;
    }

    SDL_BlendMode blend = texture ? ((TextureImpl*)texture)->blend : renderer->draw_blend;

    apply_viewport(renderer);
    apply_scissor(renderer);
    set_gl_blend(blend);

    glBindVertexArray(renderer->vao);

    float vw = renderer->viewport_explicit ? (float)renderer->viewport.w : (float)renderer->output_w;
    float vh = renderer->viewport_explicit ? (float)renderer->viewport.h : (float)renderer->output_h;
    if (vw <= 0.0f) vw = 1.0f;
    if (vh <= 0.0f) vh = 1.0f;

    // A screen filter applies to the one draw of the texture it was begun for; everything else takes the default
    // program. Same uniforms for the shared vertex stage, plus the filter's Params block.
    const bool use_filter = (g_filter_active >= 1 && g_filter_active <= kFilterCount && texture &&
                             texture == g_filter_tex && g_filters[g_filter_active].program != 0);
    if (use_filter) {
        const FilterProgram& fp = g_filters[g_filter_active];
        glUseProgram(fp.program);
        if (fp.u_screen >= 0)
            glUniform2f(fp.u_screen, vw, vh);
        if (fp.u_scale >= 0)
            glUniform2f(fp.u_scale, renderer->sx, renderer->sy);
        if (fp.u_tex >= 0)
            glUniform1i(fp.u_tex, 0);
        const float tw = (float)((TextureImpl*)texture)->w;
        const float th = (float)((TextureImpl*)texture)->h;
        if (fp.p_src >= 0 && tw > 0.0f && th > 0.0f)
            glUniform4f(fp.p_src, tw, th, 1.0f / tw, 1.0f / th);
        if (fp.p_dst >= 0)
            glUniform4f(fp.p_dst, g_filter_dst_w, g_filter_dst_h, 1.0f / g_filter_dst_w, 1.0f / g_filter_dst_h);
        if (fp.p_opts >= 0)
            glUniform4f(fp.p_opts, g_filter_strength, 0.0f, 0.0f, 0.0f);
    } else {
        glUseProgram(renderer->program);
        if (renderer->u_screen >= 0)
            glUniform2f(renderer->u_screen, vw, vh);
        if (renderer->u_scale >= 0)
            glUniform2f(renderer->u_scale, renderer->sx, renderer->sy);
        if (renderer->u_has_tex >= 0)
            glUniform1i(renderer->u_has_tex, texture ? 1 : 0);
        if (renderer->u_tex >= 0)
            glUniform1i(renderer->u_tex, 0);
    }

    glActiveTexture(GL_TEXTURE0);
    GLuint tex = texture ? ((TextureImpl*)texture)->gl_tex : g_white_tex;
    glBindTexture(GL_TEXTURE_2D, tex);

    glBindBuffer(GL_ARRAY_BUFFER, renderer->vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(verts.size() * sizeof(Vertex)), verts.data(), GL_DYNAMIC_DRAW);

    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)offsetof(Vertex, x));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)offsetof(Vertex, u));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)offsetof(Vertex, r));

    if (indices) {
        size_t idx_bytes = (size_t)num_indices * (size_t)size_indices;
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, renderer->ibo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)idx_bytes, indices, GL_DYNAMIC_DRAW);
        GLenum type = (size_indices == 1) ? GL_UNSIGNED_BYTE :
                      (size_indices == 2) ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT;
        glDrawElements(GL_TRIANGLES, num_indices, type, nullptr);
    } else {
        glDrawArrays(GL_TRIANGLES, 0, num_vertices);
    }

    glDisableVertexAttribArray(0);
    glDisableVertexAttribArray(1);
    glDisableVertexAttribArray(2);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    glBindTexture(GL_TEXTURE_2D, 0);

    return true;
}

SDL_Surface* SDL_RenderReadPixels(SDL_Renderer* renderer, const SDL_Rect* rect) {
    (void)renderer; (void)rect;
    fprintf(stderr, "sdl3_shim: SDL_RenderReadPixels not supported on PS5\n");
    SDL_SetError("not supported on PS5");
    return nullptr;
}

bool SDL_RenderPresent(SDL_Renderer* renderer) {
    (void)renderer;
    glFlush();
    if (g_egl_display != EGL_NO_DISPLAY && g_egl_surface != EGL_NO_SURFACE) {
        eglSwapBuffers(g_egl_display, g_egl_surface);
    }
    return true;
}

bool SDL_FlushRenderer(SDL_Renderer* renderer) {
    (void)renderer;
    glFlush();
    return true;
}

void SDL_DestroyTexture(SDL_Texture* texture) {
    if (!texture) return;
    if (((TextureImpl*)texture)->gl_tex) glDeleteTextures(1, &((TextureImpl*)texture)->gl_tex);
    std::free(((TextureImpl*)texture)->pixels);
    std::free(texture);
}

void SDL_DestroyRenderer(SDL_Renderer* renderer) {
    if (!renderer) return;
    kq9e_ps5_filter_end();
    if (renderer->vao) {
        glDeleteVertexArrays(1, &renderer->vao);
        renderer->vao = 0;
    }
    std::free(renderer);

    // tear down EGL/GL so a subsequent SDL_CreateRenderer cleanly re-inits
    if (g_egl_ready) {
        if (g_egl_display != EGL_NO_DISPLAY) {
            eglMakeCurrent(g_egl_display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
            if (g_egl_context != EGL_NO_CONTEXT) {
                eglDestroyContext(g_egl_display, g_egl_context);
            }
            if (g_egl_surface != EGL_NO_SURFACE) {
                eglDestroySurface(g_egl_display, g_egl_surface);
            }
            eglTerminate(g_egl_display);
        }
        g_egl_context = EGL_NO_CONTEXT;
        g_egl_surface = EGL_NO_SURFACE;
        g_egl_display = EGL_NO_DISPLAY;
        g_egl_ready = false;
        g_gl_ready = false;
        g_program = 0;
        g_vbo = 0;
        g_ibo = 0;
        g_white_tex = 0;
        g_u_screen = -1;
        g_u_scale = -1;
        g_u_tex = -1;
        g_u_has_tex = -1;
        // The GL objects died with the context; init_gl() rebuilds the filter programs on the next renderer.
        for (FilterProgram& fp : g_filters) fp = FilterProgram{};
        g_filter_ok = 0;
    }
}

// VSync
bool SDL_SetRenderVSync(SDL_Renderer* renderer, int vsync) {
    if (!renderer) return false;
    int interval = 0;
    if (vsync != 0) interval = 1; // accept -1, 1, etc. as "on"
    if (g_egl_display != EGL_NO_DISPLAY) {
        eglSwapInterval(g_egl_display, interval);
    }
    renderer->vsync = vsync;
    return true;
}

bool SDL_GetRenderVSync(SDL_Renderer* renderer, int* vsync) {
    if (!renderer || !vsync) return false;
    *vsync = renderer->vsync;
    return true;
}

// GPU stubs
SDL_GPURenderState* SDL_CreateGPURenderState(SDL_Renderer* renderer, const SDL_GPURenderStateCreateInfo* createinfo) {
    (void)renderer; (void)createinfo;
    return nullptr;
}

void SDL_DestroyGPURenderState(SDL_GPURenderState* state) {
    (void)state;
}

bool SDL_SetGPURenderStateFragmentUniforms(SDL_GPURenderState* state, Uint32 slot_index, const void* data, Uint32 length) {
    (void)state; (void)slot_index; (void)data; (void)length;
    return false;
}

bool SDL_SetGPURenderState(SDL_Renderer* renderer, SDL_GPURenderState* state) {
    (void)renderer; (void)state;
    return false;
}

SDL_GPUShaderFormat SDL_GetGPUShaderFormats(SDL_GPUDevice* device) {
    (void)device;
    return 0;
}

SDL_GPUShader* SDL_CreateGPUShader(SDL_GPUDevice* device, const SDL_GPUShaderCreateInfo* createinfo) {
    (void)device; (void)createinfo;
    return nullptr;
}

void SDL_ReleaseGPUShader(SDL_GPUDevice* device, SDL_GPUShader* shader) {
    (void)device; (void)shader;
}

// Misc stubs that may be referenced
bool SDL_SetDefaultTextureScaleMode(SDL_Renderer* renderer, SDL_ScaleMode scale_mode) {
    (void)renderer; (void)scale_mode;
    return true;
}

bool SDL_GetDefaultTextureScaleMode(SDL_Renderer* renderer, SDL_ScaleMode* scale_mode) {
    if (scale_mode) *scale_mode = SDL_SCALEMODE_LINEAR;
    (void)renderer;
    return true;
}

bool SDL_SetRenderTextureAddressMode(SDL_Renderer* renderer, SDL_TextureAddressMode u_mode, SDL_TextureAddressMode v_mode) {
    (void)renderer; (void)u_mode; (void)v_mode;
    return true;
}

bool SDL_GetRenderTextureAddressMode(SDL_Renderer* renderer, SDL_TextureAddressMode* u_mode, SDL_TextureAddressMode* v_mode) {
    if (u_mode) *u_mode = SDL_TEXTURE_ADDRESS_CLAMP;
    if (v_mode) *v_mode = SDL_TEXTURE_ADDRESS_CLAMP;
    (void)renderer;
    return true;
}

extern "C" void kq9e_ps5_surface_size(int* w, int* h) {
    if (w) *w = g_surface_w;
    if (h) *h = g_surface_h;
}

// ---------- screen filters (called by kq9e/screen_filter.cpp) ----------

// True once the GL renderer is up and at least one filter program built.
bool kq9e_ps5_filter_available(void) {
    return g_gl_ready && g_filter_ok > 0;
}

// Select `filter` (kq9e::ScreenFilter, 1..10) for the next draw of `tex` into a dst_w x dst_h window rectangle.
bool kq9e_ps5_filter_begin(int filter, SDL_Texture* tex, float dst_w, float dst_h, float strength) {
    if (!g_gl_ready || filter < 1 || filter > kFilterCount || !tex) return false;
    if (!g_filters[filter].program) return false;
    if (!(dst_w > 0.0f) || !(dst_h > 0.0f)) return false;  // the shaders divide by both
    g_filter_active = filter;
    g_filter_tex = tex;
    g_filter_strength = strength;
    g_filter_dst_w = dst_w;
    g_filter_dst_h = dst_h;
    return true;
}

void kq9e_ps5_filter_end(void) {
    g_filter_active = 0;
    g_filter_tex = nullptr;
    g_filter_strength = 0.0f;
    g_filter_dst_w = 0.0f;
    g_filter_dst_h = 0.0f;
}

} // extern "C"

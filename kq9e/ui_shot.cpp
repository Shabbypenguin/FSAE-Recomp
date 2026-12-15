#include "ui_shot.hpp"

#include <SDL3/SDL.h>

#include "imgui.h"
#include "backends/imgui_impl_sdl3.h"
#include "backends/imgui_impl_sdlrenderer3.h"

namespace kq9e {

namespace ui_shot {

bool write_png(SDL_Renderer* renderer, const std::string& path) {
    SDL_Surface* surf = SDL_RenderReadPixels(renderer, nullptr);
    if (!surf) return false;
    const bool ok = SDL_SavePNG(surf, path.c_str());
    SDL_DestroySurface(surf);
    return ok;
}

bool capture(SDL_Window* window, SDL_Renderer* renderer, const std::string& path, int frames,
             const std::function<void()>& draw_frame) {
    (void)window;
    for (int i = 0; i < frames; i++) {
        ImGui_ImplSDLRenderer3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();
        if (draw_frame) draw_frame();
        ImGui::Render();
        SDL_SetRenderDrawColor(renderer, 0x11, 0x16, 0x1F, 255);
        SDL_RenderClear(renderer);
        ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), renderer);
        SDL_RenderPresent(renderer);
        SDL_Delay(16);
    }
    return write_png(renderer, path);
}

}  // namespace ui_shot

}  // namespace kq9e
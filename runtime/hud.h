// The game profile's HUD (runtime/profile.h), drawn over the top screen with the game's own icons.
#pragma once
#include <SDL3/SDL.h>

#include "rt.h"

namespace hud {
void draw(SDL_Renderer *r, const SDL_FRect &top, SDL_Texture *bottom = nullptr);  // top: where the top screen is, in render coordinates
void bottom_image(const u32 *img, int w, int h, int pitch);  // extracts the MM3D map layer with transparent background
// interactive layout editor for the MM3D top-screen HUD
void set_editing(bool on);
bool editing();
void reset_layout();
bool handle_event(const SDL_Event &ev, const SDL_FRect &top, SDL_Window *win, SDL_Renderer *ren);
}

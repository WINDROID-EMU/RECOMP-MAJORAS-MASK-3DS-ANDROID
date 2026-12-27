// The game profile's HUD (runtime/profile.h), drawn over the top screen with the game's own icons.
#pragma once
#include <SDL3/SDL.h>

#include "rt.h"

namespace hud {
void draw(SDL_Renderer *r, const SDL_FRect &top, SDL_Texture *bottom = nullptr);  // top: where the top screen is, in render coordinates
void bottom_image(const u32 *img, int w, int h, int pitch);  // extracts the MM3D map layer with transparent background
// interactive layout editor for the MM3D top-screen HUD
void set_mm3d_top_overlay(bool on);  // the extra HUD is shown over the top screen this frame
bool mm3d_minimap_target(float &x, float &y, float &w, float &h, float &opacity);  // 400x240 top-screen units
void set_editing(bool on);
bool editing();
// MM3D in-game ocarina tablature: consumes D-pad left/right to cycle the learned songs while the
// ocarina is out in free play, and tracks the played notes (L/R/Y/X/A) to advance the tablature.
u32 mm3d_ocarina_input(u32 buttons);
// Draws the selected song's tablature over the top screen while that guide is active.
void draw_mm3d_ocarina(SDL_Renderer *r, const SDL_FRect &top);
void reset_layout();
bool handle_event(const SDL_Event &ev, const SDL_FRect &top, SDL_Window *win, SDL_Renderer *ren);
}

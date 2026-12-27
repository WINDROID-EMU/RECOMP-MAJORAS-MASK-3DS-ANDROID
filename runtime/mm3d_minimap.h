// MM3D native minimap on the top screen: hooks the game's own bottom-screen minimap draw
// (runtime/mm3d_minimap.cpp + the calls inserted in generated/mm3d/code_00087.c) and places
// it where the HUD editor wants it. The minimap is rendered by the game, not copied from pixels.
#pragma once

// True when the last gameplay frame moved the native minimap to the top screen.
bool mm3d_minimap_native_active();

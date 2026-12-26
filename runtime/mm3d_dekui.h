// Port of mm3d-dekui (Project Kafei) native HUD and menu layout hooks for MM3D (0004000000125600).
#pragma once

namespace mm3d_dekui {

// Installs rt_add_dispatch_hook hooks on MM3D's LayoutDrawMgr (0x00126810, 0x001262bc)
// and applies Project Kafei's presentation defaults to the game's native widgets.
void init();

}  // namespace mm3d_dekui

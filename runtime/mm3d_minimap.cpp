// MM3D native minimap interception for the top-screen HUD.
//
// The game normally draws the minimap into the bottom-screen layout queue. With the
// NativeMinimap hook (third_party/mm3d_dekui/mm3d/native_minimap.h) the drawables created
// by the gameplay map routine (0x0059b280) are moved to the top-screen layout queue and
// their geometry is scaled/translated into the rectangle chosen in the HUD editor
// (runtime/hud.cpp: mm3d_minimap_target). The generated code of 0x0059b280 calls
// mm3d_minimap_before() right before the native map draw call (0x002a326c, at 0x0059b344)
// and mm3d_minimap_after() right after it (0x0059b34c) - the same points the original
// mm3d-dekui patches with SVC trampolines.
#include "cpu.h"

#include <atomic>
#include <mutex>
#include <optional>

#include "hud.h"
#include "mm3d/native_minimap.h"
#include "mm3d_minimap.h"
#include "rt.h"
#include "settings.h"

namespace {

// Guest memory adapter for the template-based dekui hook.
struct Mem {
    static bool valid(u32 at, size_t n) { return at >= 0x00100000u && at < 0x20000000u && n <= (0x20000000u - at); }
    std::optional<u32> Read(u32 at) const {
        if ((at & 3u) != 0 || !valid(at, 4)) return std::nullopt;
        return r32(at);
    }
    void Write(u32 at, u32 v) const {
        if ((at & 3u) != 0 || !valid(at, 4)) return;
        w32(at, v);
    }
};

std::mutex g_mm_mutex;
MM3D::NativeMinimap::Hook g_hook;
bool g_checked = false;
bool g_installed = false;
bool g_enabled_last = false;
bool g_pending = false;  // before ran and the native map draw call is returning
float g_opacity_last = 1.f;
std::atomic<bool> g_moved{false};

}  // namespace

bool mm3d_minimap_native_active() { return g_moved.load(std::memory_order_relaxed); }

extern "C" void mm3d_minimap_before(CPU *c) {
    std::lock_guard<std::mutex> lk(g_mm_mutex);
    Mem m;
    if (!g_checked) {
        g_checked = true;
        g_installed = MM3D::NativeMinimap::CodeMatches(m);
        LOG("[minimap] native hook %s\n", g_installed ? "enabled" : "unavailable (ROM code mismatch)");
    }
    bool enabled = false;
    float x = 0, y = 0, w = 0, h = 0, op = 1;
    if (g_installed && g_settings.hud_map && hud::mm3d_minimap_target(x, y, w, h, op)) {
        enabled = true;
        g_hook.target = true;
        g_hook.target_x = x;
        g_hook.target_y = y;
        g_hook.target_w = w;
        g_hook.target_h = h;
        g_opacity_last = op;
    } else {
        g_hook.target = false;
    }
    g_enabled_last = enabled;
    g_pending = true;
    g_moved.store(false, std::memory_order_relaxed);
    // r4 = layout/screen object, r5 = gameplay (Play) pointer at this point of 0x0059b280.
    g_hook.Begin(m, c->r[4], enabled, c->r[5], false);
}

extern "C" void mm3d_minimap_after(CPU *c) {
    std::lock_guard<std::mutex> lk(g_mm_mutex);
    if (!g_pending) {  // the routine skipped the map draw (jumped straight to 0x0059b34c)
        g_moved.store(false, std::memory_order_relaxed);
        return;
    }
    g_pending = false;
    Mem m;
    g_hook.End(m, c->r[4], g_enabled_last, 1.f, g_opacity_last, 400.f);
    g_moved.store(g_enabled_last && MM3D::NativeMinimap::status.load(std::memory_order_relaxed) == 2,
                  std::memory_order_relaxed);
}

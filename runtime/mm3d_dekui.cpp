// Port of mm3d-dekui (Project Kafei) native HUD and menu layout hooks for MM3D (0004000000125600).
// Hooks LayoutDrawMgr::DrawPass (0x00126810) and LayoutDrawMgr::DrawLayout (0x001262bc) via
// rt_add_dispatch_hook() to reposition/scale the game's own Widget matrices in guest memory.
#include "mm3d_dekui.h"

#include <chrono>
#include <cstring>
#include <mutex>
#include <optional>

#include "mm3d/hud_buttons.h"
#include "mm3d/native_inventory.h"
#include "mm3d/native_minimap.h"
#include "mm3d/player_hud.h"
#include "rt.h"
#include "settings.h"

namespace mm3d_dekui {
namespace {

// Guest memory adapter matching the template interface expected by mm3d-dekui headers.
struct DekuiMem {
    static bool valid_range(u32 at, size_t n) {
        return at >= 0x00100000u && at < 0x20000000u && n <= (0x20000000u - at);
    }
    void ReadBlock(u32 at, void *dst, size_t n) const {
        if (!valid_range(at, n)) {
            std::memset(dst, 0, n);
            return;
        }
        std::memcpy(dst, gptr(at), n);
    }
    void WriteBlock(u32 at, const void *src, size_t n) const {
        if (!valid_range(at, n)) return;
        std::memcpy(gptr(at), src, n);
    }
    bool HasNameOutline(u32) const { return false; }
    std::optional<u32> Read(u32 at) const {
        if ((at & 3u) != 0 || !valid_range(at, 4)) return std::nullopt;
        return r32(at);
    }
    void Write(u32 at, u32 value) const {
        if ((at & 3u) != 0 || !valid_range(at, 4)) return;
        w32(at, value);
    }
};

std::mutex g_hook_mutex;
MM3D::NativeInventory::Hook g_inventory_hook;
MM3D::PlayerHud::Hook g_player_hud_hook;
MM3D::HudButtons::Hook g_hud_buttons_hook;

std::int64_t now_us() {
    using namespace std::chrono;
    return duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
}

// Hook for LayoutDrawMgr::DrawPass(mgr=r0, pass=r1) at 0x00126810.
void hook_draw_pass(CPU *c) {
    const u32 mgr = c->r[0];
    const u32 pass = c->r[1];
    {
        std::lock_guard<std::mutex> lk(g_hook_mutex);
        DekuiMem mem;
        g_inventory_hook.Pass(mem, mgr, pass);
    }
    const u32 ret = rt_guest_call(c, 0x00126810u, mgr, pass, c->r[2], c->r[3]);
    c->r[0] = ret;
    c->pc = c->r[14];
}

// Hook for LayoutDrawMgr::DrawLayout(mgr=r0, layout=r1) at 0x001262bc.
void hook_draw_layout(CPU *c) {
    const u32 mgr = c->r[0];
    const u32 layout = c->r[1];
    const bool ws = g_widescreen_x_scale.load(std::memory_order_relaxed) < 0.99f;
    {
        std::lock_guard<std::mutex> lk(g_hook_mutex);
        DekuiMem mem;
        const std::int64_t t = now_us();
        g_inventory_hook.Begin(mem, layout, ws);
        g_player_hud_hook.Begin(mem, layout, t);
        g_hud_buttons_hook.Begin(mem, layout);
    }
    const u32 ret = rt_guest_call(c, 0x001262bcu, mgr, layout, c->r[2], c->r[3]);
    {
        std::lock_guard<std::mutex> lk(g_hook_mutex);
        DekuiMem mem;
        g_hud_buttons_hook.End(mem);
        g_player_hud_hook.End(mem);
        g_inventory_hook.End(mem);
    }
    c->r[0] = ret;
    c->pc = c->r[14];
}

}  // namespace

void init() {
    static bool initialized = false;
    if (initialized) return;
    initialized = true;

    // Apply Project Kafei presentation defaults to mm3d-dekui atomics.
    MM3D::PlayerHud::ApplyDpadPosition(0.0f, 11.6f);
    MM3D::HudButtons::Options btn_opts;
    MM3D::HudButtons::Apply(btn_opts);

    rt_add_dispatch_hook(0x00126810u, hook_draw_pass);
    rt_add_dispatch_hook(0x001262bcu, hook_draw_layout);
    LOG("[mm3d_dekui] initialized native layout hooks (0x00126810, 0x001262bc)\n");
}

}  // namespace mm3d_dekui

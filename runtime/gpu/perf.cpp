// Fragment-pipeline shortcuts for low-power GPUs. These change only the DrawState that the rasterizer and
// the shader generators see: the PICA registers and the guest's memory stay untouched, so the game is unaffected.
#include "gpu/perf.h"

#include <algorithm>
#include <cstdlib>

#include "rt.h"
#include "settings.h"

namespace gpu {
int perf_level() {
    // An explicit launch-time override wins; otherwise follow the setting so the in-game menu works at once.
    static const int env = [] {
        const char *e = getenv("RECOMP_GPU_PERF");
        return e && *e ? std::clamp(atoi(e), 0, 3) : -1;
    }();
    return env >= 0 ? env : std::clamp(g_settings.gpu_perf, 0, 3);
}

void perf_apply(DrawState &ds) {
    const int l = perf_level();
    if (!l || !ds.need_shade) return;  // depth-only draws already have a trivial shader

    if (l >= 1) {
        // Fog and fragment lighting are the two biggest pieces of generated shader code: each adds LUT
        // bindings, uniform blocks and per-fragment loops, and lighting adds interpolated quat/view attributes.
        const bool was_lit = ds.lighting;
        ds.fog = false;
        ds.lighting = false;
        // When lighting is disabled, fsgen leaves fpc (src 1) at 0, which turns texture * fpc draws black.
        // Flipping mod bit 0 (x <-> 255 - x) on src 1 makes fpc evaluate to 255 (full-bright) instead of 0.
        if (was_lit && l == 1) {
            for (u32 i = 0; i < 6; i++) {
                TevStageState &t = ds.tev[i];
                for (int k = 0; k < 3; k++) {
                    if (t.csrc[k] == 1) t.cmod[k] ^= 1u;
                    if (t.asrc[k] == 1) t.amod[k] ^= 1u;
                }
            }
            tev_prepare(ds);
        }
        // An alpha test forces a discard in the shader and disables early-Z. Depth/stencil still hide what is
        // behind opaque geometry; only cutouts (grass, fences, etc.) change appearance.
        ds.alpha_test = false;
        ds.early_z = true;
        // An alpha-test-only draw becomes depth-only, which gets the trivial shader and may be skipped entirely.
        ds.need_shade = ds.shadow_mode || ds.color_write || ds.alpha_test;
        ds.skip = ds.gas || (!ds.need_shade && !ds.depth_write && !ds.stencil) || ds.rt.w == 0;
        if (!ds.need_shade) {
            ds.attr_groups = 0;
            return;
        }
    }

    if (l >= 2) {
        // No samplers, no texture cache binds, no UV interpolation. One combiner passes the vertex colour
        // through: every shaded draw now generates the same, tiny fragment shader.
        for (u32 i = 0; i < 3; i++) ds.tex[i] = TexUnitState{};
        for (u32 i = 0; i < 4; i++) ds.need_tex[i] = false;
        ds.proctex = ProcTexState{};
        TevStageState &t = ds.tev[0];
        t = TevStageState{};
        t.csrc[0] = t.asrc[0] = 0;  // "prim": the interpolated vertex colour
        t.cmod[0] = t.amod[0] = 0;
        t.cop = t.aop = 0;
        t.cmul = t.amul = 1;
        for (u32 i = 1; i < 6; i++) {  // pass-through stages: tev_prepare folds them away
            TevStageState &s = ds.tev[i];
            s = TevStageState{};
            s.csrc[0] = s.asrc[0] = 15;
            s.cmul = s.amul = 1;
        }
        tev_prepare(ds);  // rebuild the software tables, tev_n, tev_count and the initial combiner colour
    }

    if (l >= 3) {
        // Fixed-function copy instead of programmable blending (which reads the destination image), and one
        // colour mask so fs_key() no longer varies with the game's per-channel writes.
        ds.blend = false;
        ds.logic_op = 3;  // copy: hw_blend() is only true for an unblended logic op of 3
        ds.wbuffer = false;  // no gl_FragDepth / per-fragment W-buffer divide
        if (ds.color_write) ds.color_mask = 0xffffffffu;
        // Leave shadow_mode/gas alone: the Vulkan backend already skips those draws.
    }

    // build_draw_state computed the interpolators before we changed the state: bring them back in sync.
    u32 ag = 0;
    if (ds.need_shade) {
        ag |= AG_COLOR;
        auto coord = [&](u32 c) { ag |= c == 2 ? AG_TC2W : AG_TC01; };
        for (u32 i = 0; i < 3; i++)
            if (ds.need_tex[i]) coord(ds.tex[i].coord);
        if (ds.need_tex[0] && ds.tex[0].type != 0) ag |= AG_TC2W;
        if (ds.need_tex[3]) coord(ds.proctex.coord);
        if (ds.lighting) ag |= AG_QUAT | AG_VIEW;
    }
    ds.attr_groups = ag;
}

}  // namespace gpu

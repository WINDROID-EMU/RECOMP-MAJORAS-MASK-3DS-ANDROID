// Optional shortcuts in the fragment pipeline for low-power GPUs (RECOMP_GPU_PERF, settings.ini gpu_perf).
// 0: off (default), 1: no fog/lighting/alpha test, 2: also no textures and one pass-through combiner,
// 3: also no blending and a single colour mask. perf_apply runs at the end of build_draw_state, so the
// simplified state is what fs_key()/gen_fs() and the software rasterizer both see.
#pragma once
#include "gpu/pica.h"

namespace gpu {
int perf_level();
void perf_apply(DrawState &ds);
}  // namespace gpu

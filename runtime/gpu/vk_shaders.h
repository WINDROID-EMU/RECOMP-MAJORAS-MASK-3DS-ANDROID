// GLSL (Vulkan) versions of metal.mm's fixed shaders, for runtime/gpu/vulkan.cpp: the vertex shader every pipeline
// shares, the MSAA restores and the compute kernels. They do what the MSL ones do, bit for bit where integers are
// involved; Metal's round() (halves away from zero) is round_away here, since GLSL leaves halves to the driver.
#pragma once

namespace gpu {

// helpers every shader below starts with (after its #version and extensions)
#define VK_GLSL_ROUND                                                                                                  \
    "float round_away(float x) { const float a = abs(x); float r = floor(a); r += a - r >= 0.5 ? 1.0 : 0.0; "          \
    "return x < 0.0 ? -r : r; }\n"                                                                                     \
    "vec4 round_away(vec4 x) { const vec4 a = abs(x); vec4 r = floor(a); r += vec4(greaterThanEqual(a - r, "           \
    "vec4(0.5))); return mix(r, -r, lessThan(x, vec4(0.0))); }\n"

// The vertex shader of all pipelines (kVertexMSL): vertices in the OutVertex layout (24 floats: shaded by the CPU, or
// by a compute kernel), pulled through the index buffer; PICA clipping as clip distances, snapping to 1/16 pixel,
// quaternions flipped toward the triangle's first vertex. Bindings 15-17 of the pipelines' set, VsDraw as push
// constants. Outputs at the locations fsgen.h's fragment shaders read.
static const char *const kVkVertexGLSL = "#version 450\n" VK_GLSL_ROUND R"(
layout(std430, set = 0, binding = 15) readonly buffer GV { float gv[]; };
layout(std430, set = 0, binding = 16) readonly buffer CV { float cv[]; };
layout(std430, set = 0, binding = 17) readonly buffer IX { uint idx[]; };
layout(push_constant) uniform VsDraw {
    vec4 rt;    // w, h, depth scale, depth offset
    vec4 vp;    // viewport half width, half height, x, y
    vec4 clip;  // user clip plane
    uvec4 flags;  // x: user clip plane enabled, y: float bits of 3D FOV scale (0 = 1.0), z: widescreen X scale (0 = 1.0)
} D;
layout(location = 0) out vec4 v_color;
layout(location = 1) out vec4 v_tc01;
layout(location = 2) out vec4 v_tc2w;
layout(location = 3) out vec4 v_quat;
layout(location = 4) out vec4 v_view;
layout(location = 5) out vec2 v_zw;
out gl_PerVertex { vec4 gl_Position; float gl_ClipDistance[4]; };
float V(uint i, uint k) { return (i & 0x80000000u) != 0u ? cv[(i & 0x7fffffffu) * 24u + k] : gv[i * 24u + k]; }
void main() {
    const uint vid = uint(gl_VertexIndex);
    const uint i = idx[vid];
    float x = V(i, 0u), y = V(i, 1u);
    const float z = V(i, 2u), w = V(i, 3u);
    if (abs(w - 1.0) > 0.05) {
        if (D.flags.y != 0u) {
            const float fs = uintBitsToFloat(D.flags.y);
            x *= fs;
            y *= fs;
        }
        if (D.flags.z != 0u) {
            x *= uintBitsToFloat(D.flags.z);
        }
    }
    vec4 pos;
    float px, py;
    if (w > 0.0) {
        const float iw = 1.0 / w;
        px = (x * iw + 1.0) * D.vp.x + D.vp.z;
        py = (y * iw + 1.0) * D.vp.y + D.vp.w;
        if (abs(px) < 8192.0 && abs(py) < 8192.0) {
            px = round_away(px * 16.0) / 16.0;
            py = round_away(py * 16.0) / 16.0;
        }
        pos.x = (px / D.rt.x * 2.0 - 1.0) * w;
        pos.y = (py / D.rt.y * 2.0 - 1.0) * w;
    } else {
        pos.x = ((x + w) * D.vp.x + D.vp.z * w) / D.rt.x * 2.0 - w;
        pos.y = ((y + w) * D.vp.y + D.vp.w * w) / D.rt.y * 2.0 - w;
    }
    pos.z = z * D.rt.z + D.rt.w * w;
    pos.w = w;
    gl_Position = pos;
    const float eps = 0.00000001;
    gl_ClipDistance[0] = eps - z;
    gl_ClipDistance[1] = z + w + eps;
    gl_ClipDistance[2] = w - 0.00001 + eps;
    gl_ClipDistance[3] = D.flags.x != 0u ? x * D.clip.x + y * D.clip.y + z * D.clip.z + w * D.clip.w + eps : 1.0;
    vec4 q = vec4(V(i, 4u), V(i, 5u), V(i, 6u), V(i, 7u));
    const uint first = vid - vid % 3u;
    if (vid != first) {
        const uint i0 = idx[first];
        const vec4 q0 = vec4(V(i0, 4u), V(i0, 5u), V(i0, 6u), V(i0, 7u));
        if (q.x * q0.x + q.y * q0.y + q.z * q0.z + q.w * q0.w < 0.0) q = -q;
    }
    v_quat = q;
    v_color = vec4(V(i, 8u), V(i, 9u), V(i, 10u), V(i, 11u));
    v_tc01 = vec4(V(i, 12u), V(i, 13u), V(i, 14u), V(i, 15u));
    v_tc2w = vec4(V(i, 22u), V(i, 23u), V(i, 16u), 0.0);
    v_view = vec4(V(i, 18u), V(i, 19u), V(i, 20u), 0.0);
    v_zw = vec2(z, w);
}
)";

// What vertex program kernels (shader.cpp's shader_glsl / shader_glsl_spec) start with (kVsCommonMSL): one thread per
// vertex of all the draws a kernel shades in a batch; vertex arrays as bytes (0), vertex ids (1), the draws' parameter
// blocks (2, VsParamsG in pica.h), the output vertices (3, OutVertex layout), each thread's draw (4); NT threads (a push
// constant). P is the thread's parameter block; the helpers take the MSL ones' arguments. Multiplications are
// precise: the CPU interpreter and Metal never fuse them into the additions that follow.
static const char *const kVkVsCommonGLSL = R"(#version 450
layout(local_size_x = 64) in;
#define float2 vec2
#define float3 vec3
#define float4 vec4
#define int2 ivec2
#define int3 ivec3
#define int4 ivec4
#define uint2 uvec2
#define uint3 uvec3
#define uint4 uvec4
struct VsAttr { int offset; uint stride, fmt, elems; };
struct VsParams {
    vec4 f[96];
    vec4 defaults[16];
    VsAttr attr[16];
    int reg_attr[16];
    int slot_src[24];
    uvec4 iu[4];
    uint b, nverts, out_base, first;
};
layout(std430, set = 0, binding = 0) readonly buffer VD { uint vd[]; };
uint vd_rd8(uint o) { return (vd[o >> 2] >> ((o & 3u) << 3)) & 255u; }
layout(std430, set = 0, binding = 1) readonly buffer VI { uint vids[]; };
layout(std430, set = 0, binding = 2) readonly buffer PSB { VsParams PS[]; };
layout(std430, set = 0, binding = 3) writeonly buffer OV { float outv[]; };
layout(std430, set = 0, binding = 4) readonly buffer TJ { uint tj[]; };
layout(push_constant) uniform PC { uint NT; };
uint pidx;
#define P PS[pidx]
struct VsFlow {
    uint ie[8], iend[8], nif;
    uint ce[4], cr[4], ncall;
    uint le[4], lend[4], lc[4], li[4], lp[4], nloop;
    int aL;
};
float vs_rdf(int a) {
    const uint u = uint(a);
    if ((u & 3u) == 0u) return uintBitsToFloat(vd[u >> 2]);
    return uintBitsToFloat(vd_rd8(u) | (vd_rd8(u + 1u) << 8) | (vd_rd8(u + 2u) << 16) | (vd_rd8(u + 3u) << 24));
}
vec4 vs_input_(uint r, uint vid) {
    const int a = P.reg_attr[r];
    if (a < 0) return vec4(0.0);
    const VsAttr A = P.attr[a];
    if (A.elems == 5u) return P.defaults[a];
    vec4 v = vec4(0.0, 0.0, 0.0, 1.0);
    if (A.elems == 0u) return v;
    const int base = A.offset + int(A.stride * vid);
    for (uint c = 0u; c < A.elems; c++) {
        switch (A.fmt) {
        case 0u: v[c] = float((int(vd_rd8(uint(base + int(c)))) << 24) >> 24); break;
        case 1u: v[c] = float(vd_rd8(uint(base + int(c)))); break;
        case 2u: v[c] = float((int(vd_rd8(uint(base + int(2u * c))) | (vd_rd8(uint(base + int(2u * c) + 1)) << 8)) << 16) >> 16); break;
        default: v[c] = vs_rdf(base + int(4u * c)); break;
        }
    }
    return v;
}
#define vs_input(D_, P_, r, vid) vs_input_(r, vid)
// PICA multiplication: 0 * inf = 0
vec4 vs_mul(vec4 a, vec4 b) {
    precise const vec4 r = a * b;
    bvec4 z;
    for (int i = 0; i < 4; i++) z[i] = isnan(r[i]) && !isnan(a[i]) && !isnan(b[i]);
    return mix(r, vec4(0.0), z);
}
vec4 vs_dp3(vec4 a, vec4 b) { const vec4 p = vs_mul(a, b); precise float d = 0.0; d += p.x; d += p.y; d += p.z; return vec4(d); }
vec4 vs_dp4(vec4 a, vec4 b) { const vec4 p = vs_mul(a, b); precise float d = 0.0; d += p.x; d += p.y; d += p.z; d += p.w; return vec4(d); }
vec4 vs_dph(vec4 a, vec4 b) { a.w = 1.0; return vs_dp4(a, b); }
vec4 vs_dst(vec4 a, vec4 b) { return vec4(1.0, vs_mul(a, b).y, a.z, b.w); }
vec4 vs_max(vec4 a, vec4 b) { return mix(b, a, greaterThan(a, b)); }
vec4 vs_min(vec4 a, vec4 b) { return mix(b, a, lessThan(a, b)); }
int vs_s32(float f) {
    if (isnan(f)) return 0;
    if (f >= 2147483647.0) return 0x7fffffff;
    if (f <= -2147483648.0) return int(0x80000000u);
    return int(f);
}
vec4 vs_rel_(int base, int off) {
    if (off < -128 || off > 127) off = 0;
    const uint u = uint(base + off) & 0x7fu;
    return u >= 96u ? vec4(1.0) : P.f[u];
}
#define vs_rel(P_, base, off) vs_rel_(base, off)
void vs_push_if(inout VsFlow S, uint e, uint end) {
    if (S.nif == 8u) { for (int i = 0; i < 7; i++) { S.ie[i] = S.ie[i + 1]; S.iend[i] = S.iend[i + 1]; } S.nif = 7u; }
    S.ie[S.nif] = e; S.iend[S.nif] = end; S.nif++;
}
void vs_push_call(inout VsFlow S, uint end, uint ret) {
    if (S.ncall == 4u) { for (int i = 0; i < 3; i++) { S.ce[i] = S.ce[i + 1]; S.cr[i] = S.cr[i + 1]; } S.ncall = 3u; }
    S.ce[S.ncall] = end; S.cr[S.ncall] = ret; S.ncall++;
}
void vs_push_loop(inout VsFlow S, uint entry, uint end, uint cnt, uint inc, uint prev) {
    if (S.nloop == 4u) {
        for (int i = 0; i < 3; i++) { S.le[i] = S.le[i + 1]; S.lend[i] = S.lend[i + 1]; S.lc[i] = S.lc[i + 1]; S.li[i] = S.li[i + 1]; S.lp[i] = S.lp[i + 1]; }
        S.nloop = 3u;
    }
    S.le[S.nloop] = entry; S.lend[S.nloop] = end; S.lc[S.nloop] = cnt & 255u; S.li[S.nloop] = inc & 255u; S.lp[S.nloop] = prev & 255u;
    S.nloop++;
}
uint vs_flow(inout VsFlow S, uint old, uint pc, bool brk) {
    if ((S.ncall | S.nif | S.nloop) == 0u) return pc;
    uint next = old + 1u;
    for (uint i = 0u; i < 4u; i++) {
        if (S.ncall == 0u || S.ce[S.ncall - 1u] != next) break;
        if (i < 3u) { pc = S.cr[S.ncall - 1u]; next = pc; }
        S.ncall--;
    }
    if (S.nif != 0u && S.ie[S.nif - 1u] == old + 1u) { pc = S.iend[S.nif - 1u]; S.nif--; }
    if (S.nloop != 0u && (S.lend[S.nloop - 1u] == old + 1u || brk)) {
        const uint k = S.nloop - 1u;
        S.aL += int(S.li[k]);
        const uint c = S.lc[k];
        S.lc[k] = (c - 1u) & 255u;
        if (!brk && c != 0u) {
            pc = S.le[k];
        } else {
            pc = S.lend[k];
            if (S.nloop > 1u) S.aL = int(S.lp[k]);
            S.nloop--;
        }
    }
    return pc;
}
void vs_output_(vec4 o[16], uint tid) {
    const uint d = (P.out_base + tid) * 24u;
    for (int i = 0; i < 24; i++) {
        const int s = P.slot_src[i];
        float v = s >= 0 ? o[s >> 2][s & 3] : 1.0;
        if (i >= 8 && i < 12) v = min(abs(v), 1.0);
        outv[d + uint(i)] = v;
    }
}
#define vs_output(P_, O_, OV_, LI_) vs_output_(O_, LI_)
)";

// MSAA: a full-screen triangle filling a multisampled target from its resolved copy, every sample alike
static const char *const kVkFullGLSL = R"(#version 450
void main() {
    const vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)";
static const char *const kVkRestoreColorGLSL = R"(#version 450
#extension GL_EXT_samplerless_texture_functions : require
layout(set = 0, binding = 3) uniform texture2D t;
layout(location = 0) out vec4 o;
void main() { o = texelFetch(t, ivec2(gl_FragCoord.xy), 0); }
)";
static const char *const kVkRestoreDepthGLSL = R"(#version 450
#extension GL_EXT_samplerless_texture_functions : require
#extension GL_ARB_shader_stencil_export : require
layout(set = 0, binding = 3) uniform texture2D d;
layout(set = 0, binding = 4) uniform utexture2D s;
void main() {
    gl_FragDepth = texelFetch(d, ivec2(gl_FragCoord.xy), 0).r;
    gl_FragStencilRefARB = int(texelFetch(s, ivec2(gl_FragCoord.xy), 0).r);
}
)";

// Without stencil export (NVIDIA): depth alone (stencil zeroed by the pipeline's state), then the stencil one bit
// at a time, each pass keeping the pixels whose bit is set (the bit index a push constant)
static const char *const kVkRestoreDepthOnlyGLSL = R"(#version 450
#extension GL_EXT_samplerless_texture_functions : require
layout(set = 0, binding = 3) uniform texture2D d;
void main() { gl_FragDepth = texelFetch(d, ivec2(gl_FragCoord.xy), 0).r; }
)";
static const char *const kVkRestoreStencilBitGLSL = R"(#version 450
#extension GL_EXT_samplerless_texture_functions : require
layout(set = 0, binding = 4) uniform utexture2D s;
layout(push_constant) uniform PC { layout(offset = 64) uint bit; };
void main() {
    if (((texelFetch(s, ivec2(gl_FragCoord.xy), 0).r >> bit) & 1u) == 0u) discard;
}
)";

// The compute kernels (kKernelsMSL), each kVkKernelHead + its own source: storage buffers at bindings 0-3 (bytes where Metal had `device uchar *`),
// storage images at 4 and 5, parameters p and q as push constants; 16x16 work groups, each kernel checking its own
// bounds. Guest memory formats as gpu.cpp and transfer.cpp handle them: pixel formats 0 RGBA8, 1 RGB8, 2 RGB565,
// 3 RGB5A1, 4 RGBA4; depth formats 0 D16, 2 D24, 3 D24S8; tiled images in 8x8 tiles, Morton order.
static const char *const kVkKernelHead =
    "#version 450\n"
    "layout(local_size_x = 16, local_size_y = 16) in;\n"
    "layout(push_constant) uniform PC { uvec4 p; uvec4 q; };\n" VK_GLSL_ROUND R"(
#define G_RD8(B, o) ((B[(o) >> 2] >> (((o) & 3u) << 3)) & 255u)
#define G_WR8(B, o, v) { const uint _wo = (o); const uint _wsh = (_wo & 3u) << 3; \
    atomicAnd(B[_wo >> 2], ~(255u << _wsh)); atomicOr(B[_wo >> 2], ((v) & 255u) << _wsh); }
uint g_bpp(uint f) { return f == 0u ? 4u : f == 1u ? 3u : 2u; }
uint g_dbpp(uint f) { return f == 0u ? 2u : f == 2u ? 3u : 4u; }
uint g_tiled(uint x, uint y, uint w, uint bpp) {
    const uint m = (x & 1u) | ((y & 1u) << 1) | ((x & 2u) << 1) | ((y & 2u) << 2) | ((x & 4u) << 2) | ((y & 4u) << 3);
    return ((y & ~7u) * w + (x & ~7u) * 8u + m) * bpp;
}
uint c5to8(uint v) { return (v << 3) | (v >> 2); }
uint c6to8(uint v) { return (v << 2) | (v >> 4); }
uint c4to8(uint v) { return (v << 4) | v; }
uvec4 g_decode_bytes(uint f, uint p0, uint p1, uint p2, uint p3) {
    const uint v = p0 | (p1 << 8);
    switch (f) {
    case 0u: return uvec4(p3, p2, p1, p0);
    case 1u: return uvec4(p2, p1, p0, 255u);
    case 2u: return uvec4(c5to8(v >> 11), c6to8((v >> 5) & 63u), c5to8(v & 31u), 255u);
    case 3u: return uvec4(c5to8(v >> 11), c5to8((v >> 6) & 31u), c5to8((v >> 1) & 31u), (v & 1u) * 255u);
    default: return uvec4(c4to8(v >> 12), c4to8((v >> 8) & 15u), c4to8((v >> 4) & 15u), c4to8(v & 15u));
    }
}
// decode from / encode into a 32-bit-packed byte buffer (B: its uint array) at byte offset o
// Fast aligned paths avoid expensive atomic RMW loops on mobile Mali/Adreno SSBOs.
#define G_DECODE(B, f, o) (((f) == 0u && (((o) & 3u) == 0u)) \
    ? g_decode_bytes(0u, B[(o) >> 2] & 255u, (B[(o) >> 2] >> 8) & 255u, (B[(o) >> 2] >> 16) & 255u, B[(o) >> 2] >> 24) \
    : g_decode_bytes(f, G_RD8(B, o), G_RD8(B, (o) + 1u), \
        g_bpp(f) > 2u ? G_RD8(B, (o) + 2u) : 0u, g_bpp(f) > 3u ? G_RD8(B, (o) + 3u) : 0u))
#define G_ENCODE(B, f, c, o) { const uint ff = f; const uvec4 cc = c; const uint oo = o; \
    if (ff == 0u) { \
        if ((oo & 3u) == 0u) { B[oo >> 2] = cc.a | (cc.b << 8) | (cc.g << 16) | (cc.r << 24); } \
        else { G_WR8(B, oo, cc.a); G_WR8(B, oo + 1u, cc.b); G_WR8(B, oo + 2u, cc.g); G_WR8(B, oo + 3u, cc.r); } \
    } else if (ff == 1u) { G_WR8(B, oo, cc.b); G_WR8(B, oo + 1u, cc.g); G_WR8(B, oo + 2u, cc.r); } \
    else { uint v; \
        if (ff == 2u) v = ((cc.r >> 3) << 11) | ((cc.g >> 2) << 5) | (cc.b >> 3); \
        else if (ff == 3u) v = ((cc.r >> 3) << 11) | ((cc.g >> 3) << 6) | ((cc.b >> 3) << 1) | (cc.a >> 7); \
        else v = ((cc.r >> 4) << 12) | ((cc.g >> 4) << 8) | ((cc.b >> 4) << 4) | (cc.a >> 4); \
        if ((oo & 1u) == 0u) { const uint _sh = (oo & 2u) << 3; atomicAnd(B[oo >> 2], ~(65535u << _sh)); atomicOr(B[oo >> 2], v << _sh); } \
        else { G_WR8(B, oo, v & 255u); G_WR8(B, oo + 1u, (v >> 8) & 255u); } } }
)";

// upright display image: p = texture width, rows used, flags (bit 0: flip, bit 1: black key, bit 2: CAS sharpen, bit 3: OLED vibrance), first row
static const char *const kVkRotGLSL = R"(
layout(set = 0, binding = 4, rgba8) uniform readonly image2D src;
layout(std430, set = 0, binding = 0) writeonly buffer B0 { uint dst[]; };
shared uint cas_tile[18 * 18];
void main() {
    const uvec2 gid = gl_GlobalInvocationID.xy;
    const bool use_cas = (p.z & 4u) != 0u;
    if (use_cas) {
        // Load 18x18 source tile (16x16 + 1px halo) into shared memory before any out-of-bounds return
        // so all 256 invocations participate and barrier() is reached uniformly.
        const ivec2 sz = imageSize(src) - ivec2(1);
        const int col_base = int(p.x) - int(gl_WorkGroupID.y * 16u);
        const int r_dir = (p.z & 1u) != 0u ? -1 : 1;
        const int row_base = ((p.z & 1u) != 0u ? int(p.y) - 1 - int(gl_WorkGroupID.x * 16u) : int(gl_WorkGroupID.x * 16u)) + int(p.w);
        for (uint i = gl_LocalInvocationIndex; i < 18u * 18u; i += 256u) {
            const uint tx = i % 18u;
            const uint ty = i / 18u;
            const ivec2 sp = clamp(ivec2(col_base - int(ty), row_base + r_dir * (int(tx) - 1)), ivec2(0), sz);
            cas_tile[i] = packUnorm4x8(clamp(imageLoad(src, sp), 0.0, 1.0));
        }
        barrier();
    }
    if (gid.x >= p.y || gid.y >= p.x) return;
    vec4 px;
    if (use_cas) {
        // Single-pass FidelityFX CAS-inspired contrast-adaptive sharpening (mediump FP16 math)
        const uint cidx = (gl_LocalInvocationID.y + 1u) * 18u + (gl_LocalInvocationID.x + 1u);
        const mediump vec4 c0 = unpackUnorm4x8(cas_tile[cidx]);
        const mediump vec3 cN = unpackUnorm4x8(cas_tile[cidx - 1u]).rgb;
        const mediump vec3 cS = unpackUnorm4x8(cas_tile[cidx + 1u]).rgb;
        const mediump vec3 cW = unpackUnorm4x8(cas_tile[cidx - 18u]).rgb;
        const mediump vec3 cE = unpackUnorm4x8(cas_tile[cidx + 18u]).rgb;
        const mediump vec3 mn = min(c0.rgb, min(min(cN, cS), min(cW, cE)));
        const mediump vec3 mx = max(c0.rgb, max(max(cN, cS), max(cW, cE)));
        const mediump vec3 amp = clamp(min(mn, 1.0 - mx) / max(mx, vec3(1e-4)), 0.0, 1.0);
        const mediump vec3 w = sqrt(amp) * (-0.14);
        px = vec4(clamp((c0.rgb + (cN + cS + cW + cE) * w) / (1.0 + 4.0 * w), 0.0, 1.0), c0.a);
    } else {
        const uint row = ((p.z & 1u) != 0u ? p.y - 1u - gid.x : gid.x) + p.w;
        const uint col = p.x - 1u - gid.y;
        px = clamp(imageLoad(src, ivec2(col, row)), 0.0, 1.0);
    }
    if ((p.z & 8u) != 0u) {
        // Subtle OLED contrast + midtone vibrance
        const float luma = dot(px.rgb, vec3(0.2126, 0.7152, 0.0722));
        const float sat = max(px.r, max(px.g, px.b)) - min(px.r, min(px.g, px.b));
        const float vib = 1.0 + 0.14 * (1.0 - sat);
        vec3 col3 = mix(vec3(luma), px.rgb, vib);
        col3 = clamp((col3 - 0.5) * 1.06 + 0.5, 0.0, 1.0);
        px.rgb = col3;
    }
    const uvec4 b = uvec4(round_away(px * 255.0));
    uint a = b.a;
    if ((p.z & 2u) != 0u) {
        a = min(255u, a * 17u / 10u);
        a = min(a, uint(clamp((int(max(b.r, max(b.g, b.b))) - 3) * 64, 0, 255)));
    }
    dst[gid.y * p.y + gid.x] = b.r | (b.g << 8) | (b.b << 16) | (a << 24);
}
)";

// a colour target's GPU copy as guest memory (box-filtered to 1x): p = w, h (1x), scale, pixel format
static const char *const kVkEncGLSL = R"(
layout(set = 0, binding = 4, rgba8) uniform readonly image2D src;
layout(std430, set = 0, binding = 0) buffer B0 { uint dst[]; };
void main() {
    const uvec2 gid = gl_GlobalInvocationID.xy;
    if (gid.x >= p.x || gid.y >= p.y) return;
    const uint s = p.z;
    uvec4 acc = uvec4(0u);
    for (uint j = 0u; j < s; j++)
        for (uint i = 0u; i < s; i++) acc += uvec4(round_away(imageLoad(src, ivec2(gid.x * s + i, gid.y * s + j)) * 255.0));
    const uint n = s * s;
    G_ENCODE(dst, p.w, (acc + n / 2u) / n, g_tiled(gid.x, gid.y, p.x, g_bpp(p.w)));
}
)";

// guest memory into a colour target's GPU copy (each pixel scale x scale times): p = w, h (1x), scale, pixel format
static const char *const kVkDecGLSL = R"(
layout(std430, set = 0, binding = 0) readonly buffer B0 { uint src[]; };
layout(set = 0, binding = 5, rgba8) uniform writeonly image2D dst;
void main() {
    const uvec2 gid = gl_GlobalInvocationID.xy;
    if (gid.x >= p.x * p.z || gid.y >= p.y * p.z) return;
    const uvec4 c = G_DECODE(src, p.w, g_tiled(gid.x / p.z, gid.y / p.z, p.x, g_bpp(p.w)));
    imageStore(dst, ivec2(gid), vec4(c) / 255.0);
}
)";

// guest depth / stencil memory as scaled rows of depth and stencil values: p = w, h (1x), scale, depth format; q.x = 1 if X8_D24_UNORM_PACK32
static const char *const kVkDecDepthGLSL = R"(
layout(std430, set = 0, binding = 0) readonly buffer B0 { uint src[]; };
layout(std430, set = 0, binding = 1) writeonly buffer B1 { uint dz[]; };
layout(std430, set = 0, binding = 2) buffer B2 { uint dsn[]; };
void main() {
    const uvec2 gid = gl_GlobalInvocationID.xy;
    const uint W = p.x * p.z;
    if (gid.x >= W || gid.y >= p.y * p.z) return;
    const uint o = g_tiled(gid.x / p.z, gid.y / p.z, p.x, g_dbpp(p.w));
    const uint z = p.w == 0u ? (G_RD8(src, o) | (G_RD8(src, o + 1u) << 8))
                             : (G_RD8(src, o) | (G_RD8(src, o + 1u) << 8) | (G_RD8(src, o + 2u) << 16));
    dz[gid.y * W + gid.x] = q.x != 0u
        ? (p.w == 0u ? (z << 8) & 0xffffffu : (z & 0xffffffu))
        : floatBitsToUint(float(z) * (p.w == 0u ? 1.0 / 65536.0 : 1.0 / 16777216.0));
    G_WR8(dsn, gid.y * W + gid.x, p.w == 3u ? G_RD8(src, o + 3u) : 0u);
}
)";

// scaled rows of depth and stencil values (the top-left sample of each pixel) as guest memory: p, q as k_dec_depth
static const char *const kVkEncDepthGLSL = R"(
layout(std430, set = 0, binding = 0) readonly buffer B0 { uint dz[]; };
layout(std430, set = 0, binding = 1) readonly buffer B1 { uint dsn[]; };
layout(std430, set = 0, binding = 2) buffer B2 { uint dst[]; };
void main() {
    const uvec2 gid = gl_GlobalInvocationID.xy;
    if (gid.x >= p.x || gid.y >= p.y) return;
    const uint i = gid.y * p.z * (p.x * p.z) + gid.x * p.z;
    const uint z = q.x != 0u
        ? (p.w == 0u ? ((dz[i] & 0xffffffu) >> 8) : (dz[i] & 0xffffffu))
        : uint(uintBitsToFloat(dz[i]) * (p.w == 0u ? 65536.0 : 16777216.0));
    const uint o = g_tiled(gid.x, gid.y, p.x, g_dbpp(p.w));
    if (p.w == 3u) {
        dst[o >> 2] = (z & 0xffffffu) | (G_RD8(dsn, i) << 24);
    } else {
        G_WR8(dst, o, z & 255u);
        G_WR8(dst, o + 1u, (z >> 8) & 255u);
        if (p.w != 0u) G_WR8(dst, o + 2u, (z >> 16) & 255u);
    }
}
)";

// a display transfer's conversion (transfer_convert in transfer.cpp) from a tiled image in guest format: p = input
// width, output width and rows (after downscaling), flags; q.x = first input byte
static const char *const kVkTconvGLSL = R"(
layout(std430, set = 0, binding = 0) readonly buffer B0 { uint src[]; };
layout(std430, set = 0, binding = 1) buffer B1 { uint dst[]; };
void main() {
    const uvec2 gid = gl_GlobalInvocationID.xy;
    const uint out_w = p.y, out_h = p.z, flags = p.w;
    if (gid.x >= out_w || gid.y >= out_h) return;
    const bool flip = (flags & 1u) != 0u, in_linear = ((flags >> 1) & 1u) != 0u, dont_swizzle = ((flags >> 5) & 1u) != 0u;
    const uint in_fmt = (flags >> 8) & 7u, out_fmt = (flags >> 12) & 7u, scaling = (flags >> 24) & 3u;
    const uint ibpp = g_bpp(in_fmt), obpp = g_bpp(out_fmt);
    const uint hs = scaling != 0u ? 1u : 0u, vs = scaling == 2u ? 1u : 0u;
    const uint x = gid.x, y = gid.y, ix = x << hs, iy = y << vs, oy = flip ? out_h - 1u - y : y;
    uint so, doff;
    if (in_linear) {
        so = (ix + iy * p.x) * ibpp;
        doff = dont_swizzle ? (x + oy * out_w) * obpp : g_tiled(x, oy, out_w, obpp);
    } else {
        so = g_tiled(ix, iy, p.x, ibpp);
        doff = dont_swizzle ? g_tiled(x, oy, out_w, obpp) : (x + oy * out_w) * obpp;
    }
    const uint sp = q.x + so;
    uvec4 c = G_DECODE(src, in_fmt, sp);
    if (scaling == 1u) c = (c + G_DECODE(src, in_fmt, sp + ibpp)) / 2u;
    else if (scaling == 2u)
        c = (c + G_DECODE(src, in_fmt, sp + ibpp) + G_DECODE(src, in_fmt, sp + 2u * ibpp) + G_DECODE(src, in_fmt, sp + 3u * ibpp)) / 4u;
    G_ENCODE(dst, out_fmt, c, doff);
}
)";

// tiled-to-tiled display transfer between GPU copies of guest images: p = output width, rows (scaled), first source
// row (scaled); q = horizontal and vertical downscale shifts, flip, source without alpha
static const char *const kVkXferGLSL = R"(
layout(set = 0, binding = 4, rgba8) uniform readonly image2D src;
layout(set = 0, binding = 5, rgba8) uniform writeonly image2D dst;
void main() {
    const uvec2 gid = gl_GlobalInvocationID.xy;
    if (gid.x >= p.x || gid.y >= p.y) return;
    const uint y = q.z != 0u ? p.y - 1u - gid.y : gid.y;
    const uint fx = 1u << q.x, fy = 1u << q.y;
    vec4 acc = vec4(0.0);
    for (uint j = 0u; j < fy; j++)
        for (uint i = 0u; i < fx; i++) acc += imageLoad(src, ivec2(gid.x * fx + i, p.z + y * fy + j));
    acc /= float(fx * fy);
    if (q.w != 0u) acc.a = 1.0;
    imageStore(dst, ivec2(gid), acc);
}
)";

// a GPU copy of a guest image as a texture: rows upside down (the order of decoded textures), alpha opaque for formats
// without one; p = width, rows (scaled), opaque
static const char *const kVkSnapGLSL = R"(
layout(set = 0, binding = 4, rgba8) uniform readonly image2D src;
layout(set = 0, binding = 5, rgba8) uniform writeonly image2D dst;
void main() {
    const uvec2 gid = gl_GlobalInvocationID.xy;
    if (gid.x >= p.x || gid.y >= p.y) return;
    vec4 c = imageLoad(src, ivec2(gid.x, p.y - 1u - gid.y));
    if (p.z != 0u) c.a = 1.0;
    imageStore(dst, ivec2(gid), c);
}
)";

}  // namespace gpu

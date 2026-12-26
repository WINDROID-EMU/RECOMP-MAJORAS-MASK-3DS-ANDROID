// The game profile's HUD: icons decoded from the game's own files (BCLIM textures, in SARC archives that may be
// or DARC, Yaz0-compressed or not; or glyph sheets of BCFNT fonts; MTXT/CTPK .bctex) and numbers drawn in the system font (text.h), placed in top-screen pixels and scaled with the screen.
#include "hud.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "loader.h"
#include "profile.h"
#include "rt.h"
#include "settings.h"
#include "text.h"

namespace kernel {
std::vector<u8> romfs_file(const std::string &path);  // (kernel.h clashes with MacTypes.h)
}
namespace gpu {
void texture_decode(const u8 *src, u32 w, u32 h, u32 fmt, u32 *out);
}

namespace hud {
namespace {

struct Tex {
    SDL_Texture *t = nullptr;
    float w = 0, h = 0;  // in top-screen pixels
};

u16 le16(const u8 *p) { return (u16)(p[0] | p[1] << 8); }
u32 le32(const u8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }

std::vector<u8> yaz0(const std::vector<u8> &in) {
    if (in.size() < 16 || memcmp(in.data(), "Yaz0", 4)) return in;
    const u32 n = (u32)in[4] << 24 | in[5] << 16 | in[6] << 8 | in[7];
    std::vector<u8> out;
    out.reserve(n);
    size_t i = 16;
    while (out.size() < n && i < in.size()) {
        const u8 code = in[i++];
        for (int b = 7; b >= 0 && out.size() < n && i < in.size(); b--) {
            if (code >> b & 1) {
                out.push_back(in[i++]);
                continue;
            }
            if (i + 1 >= in.size()) return {};
            const u32 b1 = in[i++], b2 = in[i++];
            const u32 dist = ((b1 & 15) << 8 | b2) + 1;
            u32 len = b1 >> 4;
            if (!len) {
                if (i >= in.size()) return {};
                len = in[i++] + 0x12;
            } else {
                len += 2;
            }
            if (dist > out.size()) return {};
            for (u32 k = 0; k < len && out.size() < n; k++) out.push_back(out[out.size() - dist]);
        }
    }
    return out;
}

// a file inside a SARC archive (little-endian), empty if it is not there
std::vector<u8> sarc_file(const std::vector<u8> &a, const std::string &name) {
    if (a.size() < 0x20 || memcmp(a.data(), "SARC", 4) || memcmp(a.data() + 0x14, "SFAT", 4)) return {};
    const u32 data = le32(&a[0x0C]);
    const u32 n = le16(&a[0x1A]);
    const size_t nodes = 0x20, names = nodes + n * 16 + 8;
    if (names > a.size()) return {};
    for (u32 i = 0; i < n; i++) {
        const u8 *nd = &a[nodes + i * 16];
        const u32 attr = le32(nd + 4);
        if (!(attr >> 24)) continue;
        const size_t at = names + (attr & 0xffffff) * 4;
        if (at >= a.size() || strncmp((const char *)&a[at], name.c_str(), a.size() - at) != 0) continue;
        const u32 s = data + le32(nd + 8), e = data + le32(nd + 12);
        if (s > e || e > a.size()) return {};
        return {a.begin() + s, a.begin() + e};
    }
    return {};
}

// a file inside a NARC archive by its path ("timg/coin.bclim"), empty if it is not there
std::vector<u8> narc_file(const std::vector<u8> &a, const std::string &name) {
    if (a.size() < 0x1C || memcmp(a.data(), "NARC", 4)) return {};
    size_t at = le16(&a[0x0C]);
    size_t fat = 0, fnt = 0, img = 0;
    for (int i = 0; i < 3 && at + 8 <= a.size(); i++) {
        if (!memcmp(&a[at], "BTAF", 4)) fat = at;
        if (!memcmp(&a[at], "BTNF", 4)) fnt = at;
        if (!memcmp(&a[at], "GMIF", 4)) img = at;
        at += le32(&a[at + 4]);
    }
    if (!fat || !fnt || !img) return {};
    const u32 nfiles = le16(&a[fat + 8]);
    const size_t dirs = fnt + 8;
    // walk a directory's name table: files are numbered from the directory's first id, in order
    std::function<int(u32, const std::string &)> walk = [&](u32 dir, const std::string &prefix) -> int {
        const size_t de = dirs + dir * 8;
        if (de + 8 > a.size()) return -1;
        size_t p = dirs + le32(&a[de]);
        u32 id = le16(&a[de + 4]);
        while (p < a.size() && a[p]) {
            const u8 len = a[p] & 0x7f;
            const bool sub = a[p] & 0x80;
            if (p + 1 + len > a.size()) return -1;
            const std::string n = prefix + std::string((const char *)&a[p + 1], len);
            p += 1 + len;
            if (sub) {
                const u32 sd = le16(&a[p]) & 0xfff;
                p += 2;
                if (int r = walk(sd, n + "/"); r >= 0) return r;
            } else {
                if (n == name) return (int)id;
                id++;
            }
        }
        return -1;
    };
    const int id = walk(0, "");
    if (id < 0 || (u32)id >= nfiles) return {};
    const size_t e = fat + 12 + id * 8, base = img + 8;
    const u32 s0 = le32(&a[e]), s1 = le32(&a[e + 4]);
    if (s0 > s1 || base + s1 > a.size()) return {};
    return {a.begin() + base + s0, a.begin() + base + s1};
}

// a file inside a DARC archive (NSMB2's layouts) by its path ("timg/x.bclim"), empty if it is not there
std::vector<u8> darc_file(const std::vector<u8> &a, const std::string &name) {
    if (a.size() < 0x1C || memcmp(a.data(), "darc", 4)) return {};
    const u32 table = le32(&a[0x10]);
    if (table + 12 > a.size()) return {};
    const u32 n = le32(&a[table + 8]);  // the root entry's end index: the number of entries
    const size_t names = table + (size_t)n * 12;
    if (names > a.size()) return {};
    auto entry_name = [&](u32 off) {
        std::string s;
        for (size_t p = names + off; p + 1 < a.size() && (a[p] || a[p + 1]); p += 2) s += (char)a[p];
        return s;
    };
    std::vector<std::pair<std::string, u32>> dirs;  // open directories: path so far, end index
    for (u32 i = 1; i < n; i++) {
        while (!dirs.empty() && i >= dirs.back().second) dirs.pop_back();
        const u8 *e = &a[table + i * 12];
        const u32 no = le32(e);
        const std::string nm = entry_name(no & 0xffffff), at = dirs.empty() ? "" : dirs.back().first;
        if (no >> 24 & 1) {
            dirs.push_back({nm == "." || nm.empty() ? at : at + nm + "/", le32(e + 8)});
        } else if (at + nm == name) {
            const u32 off = le32(e + 4), size = le32(e + 8);
            if ((u64)off + size > a.size()) return {};
            return {a.begin() + off, a.begin() + off + size};
        }
    }
    return {};
}

std::vector<u8> archive_file(const std::vector<u8> &a, const std::string &name) {
    if (a.size() >= 4 && !memcmp(a.data(), "NARC", 4)) return narc_file(a, name);
    if (a.size() >= 4 && !memcmp(a.data(), "darc", 4)) return darc_file(a, name);
    return sarc_file(a, name);
}

// a texture's pixels as top-down rows: layout textures and font sheets store their top row first, while
// texture_decode (made for 3D textures) puts the first stored row at the bottom
void decode_top_down(const u8 *src, int w, int h, int fmt, u32 *out) {
    std::vector<u32> t((size_t)w * h);
    gpu::texture_decode(src, w, h, fmt, t.data());
    for (int y = 0; y < h; y++) memcpy(&out[(size_t)y * w], &t[(size_t)(h - 1 - y) * w], w * 4);
}

// a BCLIM texture as top-down RGBA rows (R in the low byte)
bool bclim(const std::vector<u8> &f, std::vector<u32> &px, int &w, int &h) {
    if (f.size() < 0x28) return false;
    const u8 *ft = &f[f.size() - 0x28];
    if (memcmp(ft, "CLIM", 4) || memcmp(ft + 0x14, "imag", 4)) return false;
    w = le16(ft + 0x1C);
    h = le16(ft + 0x1E);
    const u32 cf = le32(ft + 0x20) & 0xff;
    // BCLIM format numbers -> PICA texture formats
    static const int pica[] = {7, 8, 9, 5, 6, 3, 1, 2, 4, 0, 12, 13, 10, 11};
    static const int bits[] = {32, 24, 16, 16, 16, 16, 16, 8, 8, 8, 4, 4, 4, 8};  // per PICA format
    if (cf >= 14 || !w || !h) return false;
    const int fmt = pica[cf];
    auto pow2 = [](int v) {
        int p = 8;
        while (p < v) p <<= 1;
        return p;
    };
    const int pw = pow2(w), ph = pow2(h);
    if ((size_t)pw * ph * bits[fmt] / 8 > f.size() - 0x28) return false;
    std::vector<u32> full((size_t)pw * ph);
    decode_top_down(f.data(), pw, ph, fmt, full.data());
    px.resize((size_t)w * h);  // (stored padded to powers of two)
    for (int y = 0; y < h; y++) memcpy(&px[(size_t)y * w], &full[(size_t)y * pw], w * 4);
    return true;
}

// a BCFNT font's glyph sheets, stacked top to bottom into one image (icons are rects in it)
bool bcfnt(const std::vector<u8> &f, std::vector<u32> &px, int &w, int &h) {
    if (f.size() < 0x30 || memcmp(f.data(), "CFNT", 4)) return false;
    const u32 finf = le16(&f[6]);  // the FINF block follows the header
    if (finf + 0x18 > f.size() || memcmp(&f[finf], "FINF", 4)) return false;
    const u32 tglp = le32(&f[finf + 0x10]) - 8;  // (offsets point past block headers)
    if (tglp + 0x20 > f.size() || memcmp(&f[tglp], "TGLP", 4)) return false;
    const u32 sheet_size = le32(&f[tglp + 0x0C]);
    const u32 sheets = le16(&f[tglp + 0x10]), fmt = le16(&f[tglp + 0x12]) & 0x7fff;
    const int sw = le16(&f[tglp + 0x18]), sh = le16(&f[tglp + 0x1A]);
    const u32 data = le32(&f[tglp + 0x1C]);
    if (fmt >= 14 || !sheets || !sw || !sh || data + (u64)sheets * sheet_size > f.size()) return false;
    w = sw;
    h = sh * (int)sheets;
    px.resize((size_t)w * h);
    for (u32 i = 0; i < sheets; i++) decode_top_down(&f[data + i * sheet_size], sw, sh, fmt, &px[(size_t)i * sw * sh]);
    return true;
}

// a Metroid: Samus Returns .bctex: an MTXT header around a CTPK package; its first texture's level 0
bool bctex(const std::vector<u8> &f, std::vector<u32> &px, int &w, int &h) {
    if (f.size() < 0x80 || memcmp(f.data(), "MTXT", 4)) return false;
    const size_t c = le32(&f[0x1C]);
    if (c + 0x40 > f.size() || memcmp(&f[c], "CTPK", 4) || !le16(&f[c + 6])) return false;
    const u8 *e = &f[c + 0x20];
    const size_t data = c + le32(&f[c + 8]) + le32(e + 8);
    const u32 fmt = le32(e + 0x0C);
    w = le16(e + 0x10);
    h = le16(e + 0x12);
    static const int bits[] = {32, 24, 16, 16, 16, 16, 16, 8, 8, 8, 4, 4, 4, 8};
    if (fmt >= 14 || w < 8 || h < 8 || (w & 7) || (h & 7) || data + (size_t)w * h * bits[fmt] / 8 > f.size()) return false;
    px.resize((size_t)w * h);
    decode_top_down(&f[data], w, h, fmt, px.data());
    return true;
}

std::map<std::string, Tex> icon_cache;

const Tex *icon(SDL_Renderer *r, const std::string &name) {
    auto it = icon_cache.find(name);
    if (it != icon_cache.end()) return it->second.t ? &it->second : nullptr;
    Tex &t = icon_cache[name];
    const profile::Icon *ic = nullptr;
    for (auto &i : profile::icons())
        if (i.name == name) ic = &i;
    if (!ic) {
        LOG("[hud] no icon named %s\n", name.c_str());
        return nullptr;
    }
    std::vector<u8> f = yaz0(kernel::romfs_file(ic->file));
    if (!ic->inner.empty()) f = archive_file(f, ic->inner);
    std::vector<u32> px;
    int w, h;
    f = yaz0(f);
    if (f.empty() || !(bclim(f, px, w, h) || bcfnt(f, px, w, h) || bctex(f, px, w, h))) {
        LOG("[hud] icon %s: cannot read %s%s%s\n", name.c_str(), ic->file.c_str(), ic->inner.empty() ? "" : ":",
            ic->inner.c_str());
        return nullptr;
    }
    int x0 = 0, y0 = 0, cw = w, ch = h;
    if (ic->rw > 0 && ic->rh > 0) {
        x0 = std::clamp(ic->rx, 0, w - 1);
        y0 = std::clamp(ic->ry, 0, h - 1);
        cw = std::min(ic->rw, w - x0);
        ch = std::min(ic->rh, h - y0);
    }
    std::vector<u32> part((size_t)cw * ch);
    for (int y = 0; y < ch; y++) memcpy(&part[(size_t)y * cw], &px[(size_t)(y0 + y) * w + x0], cw * 4);
    t.t = SDL_CreateTexture(r, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, cw, ch);
    SDL_UpdateTexture(t.t, nullptr, part.data(), cw * 4);
    SDL_SetTextureBlendMode(t.t, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(t.t, SDL_SCALEMODE_LINEAR);
    t.w = cw * ic->scale;
    t.h = ch * ic->scale;
    return &t;
}

// white digits with a dark outline, rasterised at the size they are shown (px: render pixels per top-screen pixel)
std::map<std::string, Tex> text_cache;

const Tex &text(SDL_Renderer *r, const std::string &s, float size, float px) {
    char key[48];
    snprintf(key, sizeof key, "|%.1f|%.2f", size, px);
    auto it = text_cache.find(s + key);
    if (it != text_cache.end()) return it->second;
    if (text_cache.size() > 200) {
        for (auto &[k, t] : text_cache) SDL_DestroyTexture(t.t);
        text_cache.clear();
    }
    const float pt = size * px;
    const int pad = (int)std::ceil(pt * 0.12f) + 1;
    const text::Texture tt = text::render_outlined(r, s, pt, pad);
    Tex t;
    t.t = tt.tex;
    t.w = tt.w / px;
    t.h = tt.h / px;
    return text_cache[s + key] = t;
}

// Built-in MM3D (0004000000125600 / Project Restoration) hearts and magic meter overlay.
// Reads game::CommonData (0x7751D8) -> save (0x7751E0) -> player (0x7752FC):
//   health_max (+0x1A, u16), health_current (+0x1C, u16), magic_size_type (+0x1E, u8), magic (+0x1F, u8)
void draw_mm3d_heart(SDL_Renderer *r, float cx, float cy, float size, int quarters, float ho) {
    // Parametric heart outline sampled into a smooth polygon
    constexpr int kN = 28;
    auto heart_pt = [&](int i, float s) -> SDL_FPoint {
        const float t = (float)i * (2.0f * (float)M_PI / kN);
        const float st = std::sin(t);
        const float x = 16.0f * st * st * st;
        const float y = -(13.0f * std::cos(t) - 5.0f * std::cos(2.0f * t) - 2.0f * std::cos(3.0f * t) - std::cos(4.0f * t));
        return {cx + x * s, cy + y * s};
    };
    auto draw_fan = [&](float s, SDL_FColor c, int clip_q) {
        std::vector<SDL_Vertex> v;
        std::vector<int> idx;
        v.push_back({{cx, cy}, c, {}});
        for (int i = 0; i < kN; i++) v.push_back({heart_pt(i, s), c, {}});
        for (int i = 0; i < kN; i++) {
            const int i1 = 1 + i, i2 = 1 + (i + 1) % kN;
            if (clip_q < 4) {
                const float mx = (v[i1].position.x + v[i2].position.x) * 0.5f;
                const float my = (v[i1].position.y + v[i2].position.y) * 0.5f;
                const bool left = mx <= cx, top = my <= cy;
                const bool keep = (clip_q == 1 && left && top) ||
                                  (clip_q == 2 && left) ||
                                  (clip_q == 3 && (left || !top));
                if (!keep) continue;
            }
            idx.insert(idx.end(), {0, i1, i2});
        }
        if (!idx.empty()) SDL_RenderGeometry(r, nullptr, v.data(), (int)v.size(), idx.data(), (int)idx.size());
    };
    const float s_outer = size / 32.0f;
    const float s_inner = s_outer * 0.80f;
    draw_fan(s_outer, {0.08f, 0.04f, 0.04f, 0.82f * ho}, 4);  // dark outline
    draw_fan(s_inner, {0.16f, 0.14f, 0.14f, 0.65f * ho}, 4);  // empty heart background
    if (quarters > 0) draw_fan(s_inner, {0.92f, 0.14f, 0.16f, 0.96f * ho}, std::min(quarters, 4));
    if (quarters >= 2) {
        // Subtle specular highlight on top-left lobe
        const SDL_FColor hi{1.0f, 0.62f, 0.64f, 0.55f * ho};
        const float hs = s_inner * 0.35f;
        const SDL_FRect dot{cx - 7.0f * s_inner - hs, cy - 7.5f * s_inner - hs, hs * 2.4f, hs * 1.8f};
        SDL_SetRenderDrawColorFloat(r, hi.r, hi.g, hi.b, hi.a);
        SDL_RenderFillRect(r, &dot);
    }
}

void draw_mm3d_rupee(SDL_Renderer *r, float cx, float cy, float h, float ho) {
    const float w = h * 0.68f, hh = h * 0.5f, hw = w * 0.5f, bevel = h * 0.22f;
    auto poly = [&](const std::vector<SDL_FPoint> &pts, SDL_FColor c) {
        std::vector<SDL_Vertex> v{{{cx, cy}, c, {}}};
        for (const auto &p : pts) v.push_back({p, c, {}});
        std::vector<int> idx;
        const int n = (int)pts.size();
        for (int i = 0; i < n; i++) idx.insert(idx.end(), {0, 1 + i, 1 + (i + 1) % n});
        SDL_RenderGeometry(r, nullptr, v.data(), (int)v.size(), idx.data(), (int)idx.size());
    };
    auto shape = [&](float s) -> std::vector<SDL_FPoint> {
        return {
            {cx, cy - hh * s},
            {cx + hw * s, cy - (hh - bevel) * s},
            {cx + hw * s, cy + (hh - bevel) * s},
            {cx, cy + hh * s},
            {cx - hw * s, cy + (hh - bevel) * s},
            {cx - hw * s, cy - (hh - bevel) * s},
        };
    };
    poly(shape(1.16f), {0.04f, 0.08f, 0.04f, 0.85f * ho});  // dark outline
    poly(shape(0.95f), {0.14f, 0.78f, 0.26f, 0.98f * ho});  // green rupee body
    poly({{cx, cy - hh * 0.92f}, {cx, cy + hh * 0.92f},
          {cx - hw * 0.92f, cy + (hh - bevel) * 0.92f},
          {cx - hw * 0.92f, cy - (hh - bevel) * 0.92f}},
         {0.46f, 0.98f, 0.54f, 0.45f * ho});  // left facet highlight
    poly(shape(0.46f), {0.72f, 1.0f, 0.78f, 0.42f * ho});   // center gem facet
}

bool decode_etc1a4(const u8 *d, size_t size, int w, int h, std::vector<u32> &out) {
    if (size < (size_t)w * h) return false;
    static const int mods[8][2] = {{2, 8}, {5, 17}, {9, 29}, {13, 42}, {18, 60}, {24, 80}, {33, 106}, {47, 183}};
    auto get64 = [](const u8 *p) {
        u64 v = 0;
        for (int i = 7; i >= 0; i--) v = v << 8 | p[i];
        return v;
    };
    out.assign((size_t)w * h, 0);
    const u8 *p = d;
    for (int ty = 0; ty < h; ty += 8)
        for (int tx = 0; tx < w; tx += 8)
            for (int b = 0; b < 4; b++, p += 16) {
                const int bx = tx + (b & 1) * 4, by = ty + (b >> 1) * 4;
                const u64 alpha = get64(p), c = get64(p + 8);
                const u32 hi = (u32)(c >> 32), lo = (u32)c;
                const bool diff = (hi >> 1) & 1, flip = hi & 1;
                int base[2][3];
                for (int ch = 0; ch < 3; ch++) {
                    const int sh = 27 - 8 * ch;
                    if (diff) {
                        const int v = (hi >> sh) & 31;
                        int dv = (hi >> (sh - 3)) & 7;
                        if (dv > 3) dv -= 8;
                        base[0][ch] = (v << 3) | (v >> 2);
                        base[1][ch] = ((v + dv) << 3) | ((v + dv) >> 2);
                    } else {
                        base[0][ch] = ((hi >> (sh + 1)) & 15) * 17;
                        base[1][ch] = ((hi >> (sh - 3)) & 15) * 17;
                    }
                }
                const int table[2] = {(int)((hi >> 5) & 7), (int)((hi >> 2) & 7)};
                for (int x = 0; x < 4; x++)
                    for (int y = 0; y < 4; y++) {
                        const int i = x * 4 + y, idx = (((lo >> (16 + i)) & 1) << 1) | ((lo >> i) & 1);
                        const int sub = flip ? y >= 2 : x >= 2;
                        const int m = mods[table[sub]][idx & 1] * (idx & 2 ? -1 : 1);
                        u32 px = 0;
                        for (int ch = 0; ch < 3; ch++) px |= (u32)std::clamp(base[sub][ch] + m, 0, 255) << (8 * ch);
                        const u32 a = (u32)((alpha >> (4 * i)) & 15) * 17;
                        out[(size_t)(by + y) * w + bx + x] = px | (a << 24);
                    }
            }
    return true;
}

struct Mm3dDpadIcons {
    SDL_Texture *goron = nullptr;
    SDL_Texture *zora = nullptr;
    SDL_Texture *deku = nullptr;
    SDL_Texture *ocarina = nullptr;
    float w[4] = {1, 1, 1, 1};
    float h[4] = {1, 1, 1, 1};
    bool tried = false;
};

// Crop a single sprite into its own texture so bilinear filtering never bleeds neighboring atlas cells.
SDL_Texture *crop_icon_tex(SDL_Renderer *r, const std::vector<u32> &atlas, int aw, int x0, int y0, int cw, int ch) {
    std::vector<u32> sub((size_t)cw * ch, 0);
    for (int y = 0; y < ch; y++)
        for (int x = 0; x < cw; x++)
            sub[(size_t)y * cw + x] = atlas[(size_t)(y0 + y) * aw + (x0 + x)];
    SDL_Texture *t = SDL_CreateTexture(r, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, cw, ch);
    if (!t) return nullptr;
    SDL_UpdateTexture(t, nullptr, sub.data(), cw * 4);
    SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR);
    return t;
}

const Mm3dDpadIcons &mm3d_dpad_icons(SDL_Renderer *r) {
    static Mm3dDpadIcons icons;
    if (icons.tried) return icons;
    icons.tried = true;
    const std::vector<u8> gar = kernel::romfs_file("/layout/Joker.Main.gar");
    if (gar.size() < 0x40050) return icons;
    // Find the 512x512 ETC1A4 icon_item_menu00.ctxb chunk (size 262216 = 0x48 header + 0x40000 data)
    for (size_t i = 0xD000; i + 0x40048 <= gar.size(); i += 4) {
        if (memcmp(&gar[i], "ctxb", 4) != 0) continue;
        const u32 sz = le32(&gar[i + 4]);
        const u16 w = le16(&gar[i + 0x2C]);
        const u16 h = le16(&gar[i + 0x2E]);
        if (sz == 262216 && w == 512 && h == 512) {
            std::vector<u32> rgba;
            if (!decode_etc1a4(&gar[i + 0x48], 512 * 512, 512, 512, rgba)) return icons;
            // Exact 12x12 grid cells (512/12 ~= 42.67 px), trimmed at edges to remove neighbor bleed
            icons.goron = crop_icon_tex(r, rgba, 512, 43, 171, 41, 38);   // row 4, col 1
            icons.zora = crop_icon_tex(r, rgba, 512, 86, 171, 41, 39);    // row 4, col 2
            icons.deku = crop_icon_tex(r, rgba, 512, 1, 171, 41, 39);     // row 4, col 0
            icons.ocarina = crop_icon_tex(r, rgba, 512, 1, 2, 40, 40);    // row 0, col 0
            return icons;
        }
    }
    return icons;
}

void draw_mm3d_dpad_hud(SDL_Renderer *r, float cx, float cy, float k, float px, float ho,
                        bool has_goron, bool has_zora, bool has_deku, bool has_ocarina) {
    const Mm3dDpadIcons &icons = mm3d_dpad_icons(r);
    struct Slot {
        float dx, dy;
        SDL_Texture *tex;
        const char *fallback;
        bool owned;
    };
    const float off = 17.5f * k;
    const float box = 18.0f * k;
    const Slot slots[4] = {
        {0.0f, -off, icons.goron, "G", has_goron},     // Up: Goron Mask
        {-off, 0.0f, icons.zora, "Z", has_zora},       // Left: Zora Mask
        {0.0f, off, icons.deku, "D", has_deku},        // Down: Deku Mask
        {off, 0.0f, icons.ocarina, "O", has_ocarina},  // Right: Ocarina of Time
    };

    // Match the user-provided 4-arrow D-Pad style: four separate beveled pentagons pointing to the center
    auto fill_poly = [&](const std::vector<SDL_FPoint> &pts, SDL_FColor c) {
        if (pts.size() < 3) return;
        float mx = 0, my = 0;
        for (const auto &p : pts) mx += p.x, my += p.y;
        mx /= (float)pts.size();
        my /= (float)pts.size();
        std::vector<SDL_Vertex> v{{{mx, my}, c, {}}};
        for (const auto &p : pts) v.push_back({p, c, {}});
        std::vector<int> idx;
        const int n = (int)pts.size();
        for (int i = 0; i < n; i++) idx.insert(idx.end(), {0, 1 + i, 1 + (i + 1) % n});
        SDL_RenderGeometry(r, nullptr, v.data(), (int)v.size(), idx.data(), (int)idx.size());
    };
    auto draw_arrow_btn = [&](int dir, float scale, SDL_FColor c) {
        // Local coordinates for the UP arrow (tip near center, flat beveled base outward)
        const float tip = 2.6f * k * scale;
        const float shoulder = 7.4f * k * scale;
        const float outer = 16.0f * k * scale;
        const float hw = 5.4f * k * scale;
        const float bv = 1.6f * k * scale;
        const SDL_FPoint local[7] = {
            {0.0f, -tip},
            {hw, -shoulder},
            {hw, -(outer - bv)},
            {hw - bv, -outer},
            {-(hw - bv), -outer},
            {-hw, -(outer - bv)},
            {-hw, -shoulder},
        };
        std::vector<SDL_FPoint> pts;
        pts.reserve(7);
        for (const auto &p : local) {
            // dir: 0 up, 1 right, 2 down, 3 left
            if (dir == 0) pts.push_back({cx + p.x, cy + p.y});
            else if (dir == 1) pts.push_back({cx - p.y, cy + p.x});
            else if (dir == 2) pts.push_back({cx - p.x, cy - p.y});
            else pts.push_back({cx + p.y, cy - p.x});
        }
        fill_poly(pts, c);
    };

    for (int d = 0; d < 4; d++) {
        // Subtle dark drop/border + light silver-gray beveled face (matching reference image)
        draw_arrow_btn(d, 1.07f, {0.42f, 0.44f, 0.48f, 0.78f * ho});
        draw_arrow_btn(d, 0.96f, {0.74f, 0.76f, 0.80f, 0.90f * ho});
        draw_arrow_btn(d, 0.72f, {0.82f, 0.84f, 0.88f, 0.35f * ho});
    }

    // Official game icons attached to each D-Pad direction (isolated textures: zero neighbor bleed)
    for (const Slot &s : slots) {
        const float sx = cx + s.dx, sy = cy + s.dy;
        const SDL_FRect dst{sx - box * 0.5f, sy - box * 0.5f, box, box};
        if (s.tex) {
            if (s.owned) {
                SDL_SetTextureColorMod(s.tex, 255, 255, 255);
                SDL_SetTextureAlphaModFloat(s.tex, 1.0f * ho);
            } else {
                SDL_SetTextureColorMod(s.tex, 150, 150, 150);
                SDL_SetTextureAlphaModFloat(s.tex, 0.28f * ho);
            }
            SDL_RenderTexture(r, s.tex, nullptr, &dst);
            SDL_SetTextureAlphaModFloat(s.tex, 1.0f);
        } else {
            const Tex &lt = text(r, s.fallback, 8.5f, px);
            if (lt.t) {
                const float ta = (s.owned ? 1.0f : 0.35f) * ho;
                const Uint8 ch = (Uint8)std::lround(255.0f * ta);
                SDL_SetTextureColorMod(lt.t, ch, ch, ch);
                SDL_SetTextureAlphaModFloat(lt.t, ta);
                const SDL_FRect ld{sx - lt.w * k * 0.5f, sy - lt.h * k * 0.5f, lt.w * k, lt.h * k};
                SDL_RenderTexture(r, lt.t, nullptr, &ld);
                SDL_SetTextureColorMod(lt.t, 255, 255, 255);
                SDL_SetTextureAlphaModFloat(lt.t, 1.0f);
            }
        }
    }
}

bool hud_edit_mode;
int hud_drag_id = -1;     // 0 hearts, 1 magic, 2 rupees, 3 dpad, 4 map, 5 clock, 6 slots, 100 size slider, 101 opacity slider
SDL_FingerID hud_drag_finger = 0;
float hud_drag_ox, hud_drag_oy;
SDL_FRect hud_elem_r[7];  // last drawn bounding boxes in render units
SDL_FRect hud_size_bar, hud_op_bar, hud_reset_btn, hud_done_btn;  // editor controls in render units

const char *mm3d_item_label(u8 id) {
    switch (id) {
    case 0x00: case 0x05: return "Ocar";
    case 0x01: return "Bow";
    case 0x02: case 0x4a: return "Fire";
    case 0x03: case 0x4b: return "Ice";
    case 0x04: case 0x4c: return "Lght";
    case 0x06: return "Bomb";
    case 0x07: return "BChu";
    case 0x08: return "Stck";
    case 0x09: return "Nut";
    case 0x0a: return "Bean";
    case 0x0c: return "Keg";
    case 0x0d: return "Pic";
    case 0x0e: return "Lens";
    case 0x0f: return "Hook";
    case 0x10: return "GFSw";
    case 0x12: return "Btl";
    case 0x13: return "RedP";
    case 0x14: return "GrnP";
    case 0x15: return "BluP";
    case 0x16: return "Fary";
    case 0x17: return "Prnc";
    case 0x18: case 0x19: return "Milk";
    case 0x1a: return "Fish";
    case 0x1b: return "Bug";
    case 0x1c: return "BluF";
    case 0x1d: case 0x1e: return "Poe";
    case 0x1f: case 0x20: return "Wtr";
    case 0x21: return "Egg";
    case 0x22: return "Dust";
    case 0x23: return "Shrm";
    case 0x24: return "SeaH";
    case 0x25: return "Chau";
    case 0x26: case 0x27: return "MMlk";
    case 0x28: return "Tear";
    case 0x29: case 0x2a: case 0x2b: case 0x2c: return "Deed";
    case 0x2d: return "Key";
    case 0x2e: case 0x2f: return "Ltr";
    case 0x30: return "Pend";
    case 0x32: return "Deku";
    case 0x33: return "Gorn";
    case 0x34: return "Zora";
    case 0x35: return "FDty";
    case 0x36: return "Trth";
    case 0x37: return "Kafe";
    case 0x38: return "AllN";
    case 0x39: return "Bnny";
    case 0x3a: return "Keat";
    case 0x3b: return "Garo";
    case 0x3c: return "Roma";
    case 0x3d: return "Trup";
    case 0x3e: return "Post";
    case 0x3f: return "Cpl";
    case 0x40: return "GFry";
    case 0x41: return "Gibd";
    case 0x42: return "DonG";
    case 0x43: return "Kamr";
    case 0x44: return "Capt";
    case 0x45: return "Stne";
    case 0x46: return "Brmn";
    case 0x47: return "Blst";
    case 0x48: return "Scnt";
    case 0x49: return "Gnt";
    case 0xff: case 0xfe: return "---";
    default: return "Item";
    }
}

// MM3D transparent map layer extracted from bottom-screen pixels (320x240 reference)
constexpr int kMapSrcX = 56, kMapSrcY = 44, kMapSrcW = 208, kMapSrcH = 156;
std::mutex map_tex_mutex;
std::vector<u32> map_px_buf;
bool map_px_dirty = false;
bool map_has_pixels = false;
SDL_Texture *mm3d_map_tex = nullptr;

// Keep only the map layer (teal/cyan terrain, white outline, Link arrow, colorful markers)
// and discard the brown/parchment background & compass artwork.
inline bool is_mm3d_map_terrain(u32 r, u32 g, u32 b) {
    // Teal / cyan / blue-gray map terrain (e.g. #5a8b8a, #6c8889, #537f82).
    // Require noticeable green/cyan dominance over red so neutral gray/brown fades never match.
    return b >= 58 && g >= 62 && g >= r + 8 && b + 4 >= r;
}

inline bool is_mm3d_map_pixel(u32 r, u32 g, u32 b) {
    // 1. Teal / cyan / blue-gray map terrain
    if (is_mm3d_map_terrain(r, g, b)) return true;
    // 2. White / bright silver map border & labels (e.g. #d9d8d8, #9dbcb4)
    if (r >= 165 && g >= 165 && b >= 160) return true;
    // 3. Link's bright yellow arrow
    if (r >= 170 && g >= 140 && b <= 110) return true;
    // 4. Colorful markers (entrances, chests, owl statues, boss icon)
    if (g >= 120 && g >= r + 25 && g >= b + 25) return true;
    if (r >= 140 && r >= g + 45 && r >= b + 45) return true;
    if (b >= 110 && b >= r + 20) return true;
    return false;
}

void draw_mm3d_hud(SDL_Renderer *r, const SDL_FRect &top, SDL_Texture *bottom) {
    const bool ed = hud_edit_mode;
    u16 health_max = 48, health_cur = 48, rupees = 0, game_time = 0x4000;
    s32 game_day = 1, extra_time_speed = 0;
    u8 magic_type = 1, magic_cur = 48;
    u8 eq_x = 0xff, eq_y = 0xff, eq_i = 0xff, eq_ii = 0xff;
    bool has_ocarina = true, has_deku = true, has_goron = true, has_zora = true;
    if (!ed) {
        // Only draw once the game has started and the main HUD screen is active on the bottom screen.
        // game::ui::ScreenContext is at 0x72F5BC (active_screen +0x08, new_screen +0x0C);
        // ScreenType::Main pointer is at 0x656B04.
        const u32 main_screen = r32(0x00656B04u);
        const u32 active_screen = r32(0x0072F5BCu + 0x08u);
        const u32 new_screen = r32(0x0072F5BCu + 0x0Cu);
        if (!main_screen || active_screen != main_screen || new_screen != 0) return;

        // SaveData starts at CommonData (0x7751D8)
        extra_time_speed = (s32)r32(0x007751D8u + 0x08u);
        game_day = (s32)r32(0x007751D8u + 0x0Cu);
        game_time = r16(0x007751D8u + 0x18u);

        // CommonData (0x7751D8): save.player starts at +0x120 (verified against save0.bin: "Link" at +0x128)
        constexpr u32 kPlayer = 0x007751D8u + 0x0120u;
        health_max = r16(kPlayer + 0x1Au);
        health_cur = r16(kPlayer + 0x1Cu);
        magic_type = r8(kPlayer + 0x1Eu);
        magic_cur = r8(kPlayer + 0x1Fu);
        rupees = r16(kPlayer + 0x20u);

        if (health_max < 48 || health_max > 320 || (health_max & 15) != 0 || health_cur > health_max) return;

        // EquipmentData starts at CommonData + 0x152 (+0x15..+0x18: Y, X, I, II)
        constexpr u32 kEquip = 0x007751D8u + 0x0152u;
        eq_y = r8(kEquip + 0x15u);
        eq_x = r8(kEquip + 0x16u);
        eq_i = r8(kEquip + 0x17u);
        eq_ii = r8(kEquip + 0x18u);

        // InventoryData starts after player (0x32) + equipment (0x2A) at CommonData + 0x17C
        constexpr u32 kItems = 0x007751D8u + 0x017Cu;
        constexpr u32 kMasks = kItems + 24;
        has_ocarina = has_deku = has_goron = has_zora = false;
        for (int i = 0; i < 24; i++) {
            if (r8(kItems + i) == 0x00) has_ocarina = true;
            const u8 m = r8(kMasks + i);
            if (m == 0x32) has_deku = true;
            else if (m == 0x33) has_goron = true;
            else if (m == 0x34) has_zora = true;
        }
    }

    const float hs = std::clamp(g_settings.hud_scale, 50, 180) / 100.0f;
    const float ho = std::clamp(g_settings.hud_opacity, 15, 100) / 100.0f;
    const float k = (top.w / 400.0f) * hs;  // scaled render units per top-screen pixel
    const float bk = top.w / 400.0f;        // unscaled render units per top-screen pixel
    float sx = 1, sy = 1;
    SDL_GetRenderScale(r, &sx, &sy);
    int ow = 0, oh = 0, lw = 0, lh = 0;
    SDL_GetCurrentRenderOutputSize(r, &ow, &oh);
    SDL_RendererLogicalPresentation mode;
    if (SDL_GetRenderLogicalPresentation(r, &lw, &lh, &mode) && lw > 0) sx *= std::min((float)ow / lw, (float)oh / lh);
    const float px = k * sx;

    auto anchor = [&](int id, float def_x, float def_y) -> SDL_FPoint {
        if (g_settings.hud_custom && (g_settings.hud_pos[id][0] > 0 || g_settings.hud_pos[id][1] > 0))
            return {top.x + g_settings.hud_pos[id][0] * top.w / 1000.0f,
                    top.y + g_settings.hud_pos[id][1] * top.h / 1000.0f};
        return {def_x, def_y};
    };

    SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);

    // 0: Hearts (up to 10 per row)
    const int total_hearts = health_max / 16;
    const int rows = (total_hearts + 9) / 10;
    const float h_size = 11.5f * k;
    const float h_step = 11.2f * k;
    const SDL_FPoint hp0 = anchor(0, top.x + 12.0f * bk, top.y + 10.0f * bk);
    for (int i = 0; i < total_hearts; i++) {
        const int row = i / 10, col = i % 10;
        const int hp = (int)health_cur - i * 16;
        const int q = hp >= 16 ? 4 : hp >= 12 ? 3 : hp >= 8 ? 2 : hp >= 4 ? 1 : 0;
        draw_mm3d_heart(r, hp0.x + col * h_step + h_size * 0.5f, hp0.y + row * (h_size + 1.5f * k) + h_size * 0.5f, h_size, q, ho);
    }
    const int h_cols = std::min(total_hearts, 10);
    hud_elem_r[0] = {hp0.x, hp0.y, h_cols * h_step, rows * (h_size + 1.5f * k)};

    // 1: Magic meter
    hud_elem_r[1] = {};
    if (magic_type > 0 && magic_type <= 2) {
        const float m_max = magic_type >= 2 ? 96.0f : 48.0f;
        const float frac = std::clamp((float)magic_cur / m_max, 0.0f, 1.0f);
        const float bw = (magic_type >= 2 ? 104.0f : 56.0f) * k;
        const float bh = 7.5f * k;
        const SDL_FPoint mp = anchor(1, top.x + 12.0f * bk, hp0.y + rows * (h_size + 1.5f * k) + 2.5f * k);
        const float pad = 1.2f * k;

        SDL_SetRenderDrawColorFloat(r, 0.05f, 0.05f, 0.05f, 0.85f * ho);
        const SDL_FRect outer{mp.x - pad, mp.y - pad, bw + 2 * pad, bh + 2 * pad};
        SDL_RenderFillRect(r, &outer);
        SDL_SetRenderDrawColorFloat(r, 0.86f, 0.84f, 0.72f, 0.9f * ho);
        SDL_RenderRect(r, &outer);

        SDL_SetRenderDrawColorFloat(r, 0.08f, 0.14f, 0.08f, 0.8f * ho);
        const SDL_FRect track{mp.x, mp.y, bw, bh};
        SDL_RenderFillRect(r, &track);

        if (frac > 0.0f) {
            const SDL_FRect fill_r{mp.x, mp.y, bw * frac, bh};
            SDL_SetRenderDrawColorFloat(r, 0.16f, 0.78f, 0.24f, 0.95f * ho);
            SDL_RenderFillRect(r, &fill_r);
            const SDL_FRect hi_r{mp.x, mp.y, bw * frac, bh * 0.35f};
            SDL_SetRenderDrawColorFloat(r, 0.56f, 0.96f, 0.58f, 0.55f * ho);
            SDL_RenderFillRect(r, &hi_r);
        }
        hud_elem_r[1] = outer;
    }

    // 2: Rupee counter
    const float r_h = 11.5f * k;
    const SDL_FPoint rp = anchor(2, top.x + 12.0f * bk, top.y + top.h - 20.0f * bk);
    const float r_cx = rp.x + 4.5f * k;
    const float r_cy = rp.y + r_h * 0.5f;
    draw_mm3d_rupee(r, r_cx, r_cy, r_h, ho);
    char num[16];
    snprintf(num, sizeof num, "%03u", (unsigned)rupees);
    const Tex &nt = text(r, num, 11.5f, px);
    float rw = 36.0f * k;
    if (nt.t) {
        const Uint8 ch = (Uint8)std::lround(255.0f * ho);
        SDL_SetTextureColorMod(nt.t, ch, ch, ch);
        SDL_SetTextureAlphaModFloat(nt.t, ho);
        const SDL_FRect nd{rp.x + 11.0f * k, r_cy - nt.h * k * 0.5f, nt.w * k, nt.h * k};
        SDL_RenderTexture(r, nt.t, nullptr, &nd);
        SDL_SetTextureColorMod(nt.t, 255, 255, 255);
        SDL_SetTextureAlphaModFloat(nt.t, 1.0f);
        rw = 11.0f * k + nt.w * k;
    }
    hud_elem_r[2] = {rp.x, rp.y, rw, r_h};

    // 3: Project Restoration D-Pad quick-item HUD
    const SDL_FPoint dp = anchor(3, top.x + top.w - 34.0f * bk, top.y + 34.0f * bk);
    draw_mm3d_dpad_hud(r, dp.x, dp.y, k, px, ho, has_goron, has_zora, has_deku, has_ocarina);
    const float dr = 27.0f * k;
    hud_elem_r[3] = {dp.x - dr, dp.y - dr, dr * 2.0f, dr * 2.0f};

    // 4: Transparent MM3D map layer extracted from bottom-screen pixels
    hud_elem_r[4] = {};
    if (g_settings.hud_map || ed) {
        const float map_w = 96.0f * k;
        const float map_h = map_w * ((float)kMapSrcH / (float)kMapSrcW);
        const SDL_FPoint mp = anchor(4, top.x + top.w - map_w - 8.0f * bk, top.y + top.h - map_h - 8.0f * bk);
        const SDL_FRect dst{mp.x, mp.y, map_w, map_h};

        bool has_tex = false;
        {
            std::lock_guard<std::mutex> lock(map_tex_mutex);
            if (map_px_dirty && map_px_buf.size() == (size_t)kMapSrcW * kMapSrcH) {
                if (!mm3d_map_tex) {
                    mm3d_map_tex = SDL_CreateTexture(r, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, kMapSrcW, kMapSrcH);
                    if (mm3d_map_tex) {
                        SDL_SetTextureBlendMode(mm3d_map_tex, SDL_BLENDMODE_BLEND);
                        SDL_SetTextureScaleMode(mm3d_map_tex, SDL_SCALEMODE_LINEAR);
                    }
                }
                if (mm3d_map_tex) SDL_UpdateTexture(mm3d_map_tex, nullptr, map_px_buf.data(), kMapSrcW * 4);
                map_px_dirty = false;
            }
            has_tex = mm3d_map_tex && map_has_pixels;
        }

        if (has_tex) {
            SDL_SetTextureAlphaModFloat(mm3d_map_tex, ho);
            SDL_RenderTexture(r, mm3d_map_tex, nullptr, &dst);
            SDL_SetTextureAlphaModFloat(mm3d_map_tex, 1.0f);
        } else if (ed) {
            SDL_SetRenderDrawColorFloat(r, 0.05f, 0.05f, 0.07f, 0.45f * ho);
            SDL_RenderFillRect(r, &dst);
            const Tex &mt = text(r, "MAP", 9.0f, px);
            if (mt.t) {
                const SDL_FRect ld{mp.x + (map_w - mt.w * k) * 0.5f, mp.y + (map_h - mt.h * k) * 0.5f, mt.w * k, mt.h * k};
                SDL_RenderTexture(r, mt.t, nullptr, &ld);
            }
        }
        (void)bottom;
        hud_elem_r[4] = dst;
    }

    // 5: 3-Day Clock (Day + Sun/Moon + HH:MM + Inverted Song of Time indicator)
    {
        const float cw = 64.0f * k, ch = 14.0f * k;
        const SDL_FPoint cp = anchor(5, top.x + (top.w - cw) * 0.5f, top.y + top.h - ch - 6.0f * bk);
        const SDL_FRect cr{cp.x, cp.y, cw, ch};
        SDL_SetRenderDrawColorFloat(r, 0.06f, 0.06f, 0.09f, 0.72f * ho);
        SDL_RenderFillRect(r, &cr);
        SDL_SetRenderDrawColorFloat(r, 0.75f, 0.72f, 0.55f, 0.75f * ho);
        SDL_RenderRect(r, &cr);

        const u32 mins = ((u32)game_time * 1440u) >> 16;
        const int hh = (int)(mins / 60u), mm = (int)(mins % 60u);
        const bool is_day = hh >= 6 && hh < 18;
        const int d_num = std::clamp((int)game_day, 1, 3);
        const SDL_FRect dot{cp.x + 3.5f * k, cp.y + (ch - 5.0f * k) * 0.5f, 5.0f * k, 5.0f * k};
        if (is_day) SDL_SetRenderDrawColorFloat(r, 0.98f, 0.80f, 0.20f, 0.95f * ho);
        else SDL_SetRenderDrawColorFloat(r, 0.45f, 0.68f, 0.98f, 0.95f * ho);
        SDL_RenderFillRect(r, &dot);

        char clk[32];
        snprintf(clk, sizeof clk, "%sD%d %02d:%02d", extra_time_speed < 0 ? "<<" : "", d_num, hh, mm);
        const Tex &ct = text(r, clk, 7.6f, px);
        if (ct.t) {
            const Uint8 ch_col = (Uint8)std::lround(255.0f * ho);
            SDL_SetTextureColorMod(ct.t, extra_time_speed < 0 ? (Uint8)std::lround(140.0f * ho) : ch_col, ch_col, ch_col);
            SDL_SetTextureAlphaModFloat(ct.t, ho);
            const SDL_FRect td{cp.x + 11.0f * k, cp.y + (ch - ct.h * k) * 0.5f, ct.w * k, ct.h * k};
            SDL_RenderTexture(r, ct.t, nullptr, &td);
            SDL_SetTextureColorMod(ct.t, 255, 255, 255);
            SDL_SetTextureAlphaModFloat(ct.t, 1.0f);
        }
        hud_elem_r[5] = cr;
    }

    // 6: Equipped Action/Item Slots (X, Y, I/ZL, II/ZR)
    {
        const float sw = 28.0f * k, sh = 12.0f * k, gap = 2.0f * k;
        const float total_w = sw * 2.0f + gap, total_h = sh * 2.0f + gap;
        const SDL_FPoint sp = anchor(6, top.x + top.w - total_w - 66.0f * bk, top.y + 8.0f * bk);
        const struct { const char *btn; u8 item; float dx, dy; float r, g, b; } slots[4] = {
            {"X",  eq_x,  0.0f,       0.0f,      0.22f, 0.56f, 0.88f},
            {"Y",  eq_y,  sw + gap,   0.0f,      0.20f, 0.72f, 0.42f},
            {"I",  eq_i,  0.0f,       sh + gap,  0.82f, 0.58f, 0.18f},
            {"II", eq_ii, sw + gap,   sh + gap,  0.76f, 0.34f, 0.34f},
        };
        for (const auto &sl : slots) {
            const bool used = sl.item != 0xff && sl.item != 0xfe;
            const float a = (used ? 0.85f : 0.38f) * ho;
            const SDL_FRect br{sp.x + sl.dx, sp.y + sl.dy, sw, sh};
            SDL_SetRenderDrawColorFloat(r, 0.06f, 0.06f, 0.09f, a);
            SDL_RenderFillRect(r, &br);
            SDL_SetRenderDrawColorFloat(r, sl.r, sl.g, sl.b, a);
            SDL_RenderRect(r, &br);
            char lbl[24];
            snprintf(lbl, sizeof lbl, "%s:%s", sl.btn, mm3d_item_label(sl.item));
            const Tex &lt = text(r, lbl, 6.0f, px);
            if (lt.t) {
                const Uint8 ch_col = (Uint8)std::lround(255.0f * (used ? ho : 0.45f * ho));
                SDL_SetTextureColorMod(lt.t, ch_col, ch_col, ch_col);
                SDL_SetTextureAlphaModFloat(lt.t, used ? ho : 0.45f * ho);
                const float tw = std::min(lt.w * k, sw - 2.0f * k);
                const SDL_FRect td{br.x + (sw - tw) * 0.5f, br.y + (sh - lt.h * k) * 0.5f, tw, lt.h * k};
                SDL_RenderTexture(r, lt.t, nullptr, &td);
                SDL_SetTextureColorMod(lt.t, 255, 255, 255);
                SDL_SetTextureAlphaModFloat(lt.t, 1.0f);
            }
        }
        hud_elem_r[6] = {sp.x, sp.y, total_w, total_h};
    }

    if (ed) {
        const SDL_FColor hl{1.0f, 0.84f, 0.0f, 0.90f}, hf{1.0f, 0.84f, 0.0f, 0.14f};
        for (int i = 0; i < 7; i++) {
            const SDL_FRect &er = hud_elem_r[i];
            if (er.w <= 0) continue;
            const SDL_FRect pad_r{er.x - 2.0f * bk, er.y - 2.0f * bk, er.w + 4.0f * bk, er.h + 4.0f * bk};
            SDL_SetRenderDrawColorFloat(r, hf.r, hf.g, hf.b, hf.a);
            SDL_RenderFillRect(r, &pad_r);
            SDL_SetRenderDrawColorFloat(r, hl.r, hl.g, hl.b, hl.a);
            SDL_RenderRect(r, &pad_r);
        }
        // Compact editor panel with two seekbars (Size & Opacity) + Reset / Done
        const float pw = std::min(top.w - 20.0f * bk, 130.0f * bk), ph = 52.0f * bk;
        const float px0 = top.x + (top.w - pw) * 0.5f, py0 = top.y + 8.0f * bk;
        const SDL_FRect panel{px0, py0, pw, ph};
        SDL_SetRenderDrawColorFloat(r, 0.06f, 0.06f, 0.08f, 0.88f);
        SDL_RenderFillRect(r, &panel);
        SDL_SetRenderDrawColorFloat(r, hl.r, hl.g, hl.b, hl.a);
        SDL_RenderRect(r, &panel);

        auto draw_seekbar = [&](const SDL_FRect &bar, float frac, const char *txt) {
            const Tex &tl = text(r, txt, 6.8f, bk * sx);
            if (tl.t) {
                const SDL_FRect ld{bar.x, bar.y - tl.h * bk - 1.5f * bk, tl.w * bk, tl.h * bk};
                SDL_RenderTexture(r, tl.t, nullptr, &ld);
            }
            SDL_SetRenderDrawColorFloat(r, 0.25f, 0.26f, 0.30f, 0.95f);
            SDL_RenderFillRect(r, &bar);
            const SDL_FRect fl{bar.x, bar.y, std::max(bar.h, bar.w * frac), bar.h};
            SDL_SetRenderDrawColorFloat(r, 1.0f, 0.84f, 0.0f, 0.95f);
            SDL_RenderFillRect(r, &fl);
            const float kr = 4.6f * bk;
            const SDL_FRect kn{bar.x + bar.w * frac - kr, bar.y + bar.h * 0.5f - kr, kr * 2.0f, kr * 2.0f};
            SDL_SetRenderDrawColorFloat(r, 1.0f, 1.0f, 1.0f, 1.0f);
            SDL_RenderFillRect(r, &kn);
            SDL_SetRenderDrawColorFloat(r, hl.r, hl.g, hl.b, hl.a);
            SDL_RenderRect(r, &kn);
        };

        const float bw = pw - 62.0f * bk, bh = 4.0f * bk;
        hud_size_bar = {px0 + 8.0f * bk, py0 + 16.0f * bk, bw, bh};
        hud_op_bar = {px0 + 8.0f * bk, py0 + 28.0f * bk, bw, bh};
        char s_txt[32], o_txt[32];
        snprintf(s_txt, sizeof s_txt, "Size: %d%%", g_settings.hud_scale);
        snprintf(o_txt, sizeof o_txt, "Opacity: %d%%", g_settings.hud_opacity);
        draw_seekbar(hud_size_bar, (g_settings.hud_scale - 50.0f) / 130.0f, s_txt);
        draw_seekbar(hud_op_bar, (g_settings.hud_opacity - 15.0f) / 85.0f, o_txt);

        hud_reset_btn = {px0 + pw - 46.0f * bk, py0 + 36.0f * bk, 19.0f * bk, 8.0f * bk};
        hud_done_btn = {px0 + pw - 46.0f * bk, py0 + 44.0f * bk, 19.0f * bk, 8.0f * bk};
        auto draw_btn = [&](const SDL_FRect &b, float rr, float gg, float bb, const char *txt) {
            SDL_SetRenderDrawColorFloat(r, rr, gg, bb, 0.95f);
            SDL_RenderFillRect(r, &b);
            SDL_SetRenderDrawColorFloat(r, hl.r, hl.g, hl.b, hl.a);
            SDL_RenderRect(r, &b);
            const Tex &lt = text(r, txt, 7.2f, bk * sx);
            if (lt.t) {
                const SDL_FRect ld{b.x + (b.w - lt.w * bk) * 0.5f, b.y + (b.h - lt.h * bk) * 0.5f, lt.w * bk, lt.h * bk};
                SDL_RenderTexture(r, lt.t, nullptr, &ld);
            }
        };
        draw_btn(hud_reset_btn, 0.22f, 0.22f, 0.26f, "Reset");
        draw_btn(hud_done_btn, 0.18f, 0.62f, 0.28f, "Done");
    }
}

}  // namespace

void set_editing(bool on) {
    if (hud_edit_mode == on) return;
    hud_edit_mode = on;
    hud_drag_id = -1;
    if (!on) settings_save();
}

bool editing() { return hud_edit_mode; }

void reset_layout() {
    g_settings.hud_scale = 100;
    g_settings.hud_opacity = 100;
    g_settings.hud_map = true;
    g_settings.hud_custom = false;
    memset(g_settings.hud_pos, 0, sizeof g_settings.hud_pos);
    settings_save();
}

bool handle_event(const SDL_Event &ev, const SDL_FRect &top, SDL_Window *win, SDL_Renderer *ren) {
    if (!hud_edit_mode || top.w <= 0 || top.h <= 0) return false;
    int ww = 0, wh = 0;
    SDL_GetWindowSize(win, &ww, &wh);
    float wx = 0, wy = 0, lx = 0, ly = 0;
    bool down = false, move = false, up = false;
    SDL_FingerID id = 0;
    if (ev.type == SDL_EVENT_FINGER_DOWN || ev.type == SDL_EVENT_FINGER_MOTION ||
        ev.type == SDL_EVENT_FINGER_UP || ev.type == SDL_EVENT_FINGER_CANCELED) {
        wx = ev.tfinger.x * ww;
        wy = ev.tfinger.y * wh;
        id = ev.tfinger.fingerID;
        down = ev.type == SDL_EVENT_FINGER_DOWN;
        move = ev.type == SDL_EVENT_FINGER_MOTION;
        up = ev.type == SDL_EVENT_FINGER_UP || ev.type == SDL_EVENT_FINGER_CANCELED;
    } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN && ev.button.button == SDL_BUTTON_LEFT) {
        wx = ev.button.x; wy = ev.button.y; down = true; id = 1;
    } else if (ev.type == SDL_EVENT_MOUSE_MOTION && (ev.motion.state & SDL_BUTTON_LMASK)) {
        wx = ev.motion.x; wy = ev.motion.y; move = true; id = 1;
    } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_UP && ev.button.button == SDL_BUTTON_LEFT) {
        wx = ev.button.x; wy = ev.button.y; up = true; id = 1;
    } else {
        return false;
    }
    SDL_RenderCoordinatesFromWindow(ren, wx, wy, &lx, &ly);
    auto in = [&](const SDL_FRect &b) { return b.w > 0 && lx >= b.x && lx < b.x + b.w && ly >= b.y && ly < b.y + b.h; };
    auto apply_slider = [&](int which, float px) {
        const SDL_FRect &b = which == 100 ? hud_size_bar : hud_op_bar;
        const float t = std::clamp((px - b.x) / std::max(b.w, 1.0f), 0.0f, 1.0f);
        if (which == 100) g_settings.hud_scale = (int)std::lround(50.0f + t * 130.0f);
        else g_settings.hud_opacity = (int)std::lround(15.0f + t * 85.0f);
    };
    if (down) {
        if (in(hud_done_btn)) { set_editing(false); return true; }
        if (in(hud_reset_btn)) { reset_layout(); return true; }
        const float bk = top.w / 400.0f;
        SDL_FRect sb{hud_size_bar.x - 5.0f * bk, hud_size_bar.y - 6.0f * bk, hud_size_bar.w + 10.0f * bk, hud_size_bar.h + 12.0f * bk};
        SDL_FRect ob{hud_op_bar.x - 5.0f * bk, hud_op_bar.y - 6.0f * bk, hud_op_bar.w + 10.0f * bk, hud_op_bar.h + 12.0f * bk};
        if (in(sb)) { hud_drag_id = 100; hud_drag_finger = id; apply_slider(100, lx); return true; }
        if (in(ob)) { hud_drag_id = 101; hud_drag_finger = id; apply_slider(101, lx); return true; }
        for (int i = 6; i >= 0; i--) {
            if (in(hud_elem_r[i])) {
                hud_drag_id = i;
                hud_drag_finger = id;
                const float ax = i == 3 ? hud_elem_r[i].x + hud_elem_r[i].w * 0.5f : hud_elem_r[i].x;
                const float ay = i == 3 ? hud_elem_r[i].y + hud_elem_r[i].h * 0.5f : hud_elem_r[i].y;
                hud_drag_ox = ax - lx;
                hud_drag_oy = ay - ly;
                return true;
            }
        }
        return true;
    }
    if (move && hud_drag_id >= 0 && id == hud_drag_finger) {
        if (hud_drag_id == 100 || hud_drag_id == 101) {
            apply_slider(hud_drag_id, lx);
            return true;
        }
        const float nx = std::clamp((lx + hud_drag_ox - top.x) * 1000.0f / top.w, 1.0f, 999.0f);
        const float ny = std::clamp((ly + hud_drag_oy - top.y) * 1000.0f / top.h, 1.0f, 999.0f);
        g_settings.hud_custom = true;
        g_settings.hud_pos[hud_drag_id][0] = (int)std::lround(nx);
        g_settings.hud_pos[hud_drag_id][1] = (int)std::lround(ny);
        return true;
    }
    if (up && id == hud_drag_finger) {
        hud_drag_id = -1;
        return true;
    }
    return true;
}

void bottom_image(const u32 *img, int w, int h, int pitch) {
    if (!img || w <= 0 || h <= 0 || pitch < w) return;
    static std::vector<u32> tmp;
    static std::vector<u8> mask;
    tmp.assign((size_t)kMapSrcW * kMapSrcH, 0);
    mask.assign((size_t)kMapSrcW * kMapSrcH, 0);

    int kept = 0;
    int terrain = 0;
    for (int y = 0; y < kMapSrcH; y++) {
        const int sy = std::clamp((kMapSrcY + y) * h / 240, 0, h - 1);
        const u32 *row = img + (size_t)sy * pitch;
        for (int x = 0; x < kMapSrcW; x++) {
            const int sx = std::clamp((kMapSrcX + x) * w / 320, 0, w - 1);
            const u32 p = row[sx];
            const u32 rr = p & 255, gg = (p >> 8) & 255, bb = (p >> 16) & 255;
            if (is_mm3d_map_terrain(rr, gg, bb)) terrain++;
            if (is_mm3d_map_pixel(rr, gg, bb)) {
                const size_t idx = (size_t)y * kMapSrcW + x;
                tmp[idx] = (p & 0x00FFFFFFu) | 0xFF000000u;
                mask[idx] = 1;
                kept++;
            }
        }
    }
    // Reject transition / fade frames (too dark/empty or full-screen white/bright wipe) so no chromakey
    // artifacts of the bottom screen background flash on the top screen during area changes.
    constexpr int kTotalMapPx = kMapSrcW * kMapSrcH;
    const bool valid_map = terrain >= 150 && kept >= 250 && kept <= (kTotalMapPx * 55 / 100);
    if (!valid_map) {
        std::lock_guard<std::mutex> lock(map_tex_mutex);
        map_has_pixels = false;
        return;
    }
    // Add a subtle 1px dark outline around the extracted map silhouette so it stays crisp over bright scenes
    for (int y = 1; y < kMapSrcH - 1; y++) {
        for (int x = 1; x < kMapSrcW - 1; x++) {
            const size_t idx = (size_t)y * kMapSrcW + x;
            if (mask[idx]) continue;
            if (mask[idx - 1] || mask[idx + 1] || mask[idx - kMapSrcW] || mask[idx + kMapSrcW])
                tmp[idx] = 0xA0000000u;
        }
    }
    std::lock_guard<std::mutex> lock(map_tex_mutex);
    map_px_buf.swap(tmp);
    map_has_pixels = true;
    map_px_dirty = true;
}

void draw(SDL_Renderer *r, const SDL_FRect &top, SDL_Texture *bottom) {
    if (top.w <= 0) return;
    if (g_game.program_id == 0x0004000000125600ull) {
        draw_mm3d_hud(r, top, bottom);
        return;
    }
    if (!profile::has_hud() || !profile::hud_visible()) return;
    const float k = top.w / 400.0f;  // render units per top-screen pixel
    // render pixels per render unit (Retina, logical presentation), so text is rasterised sharp
    float sx = 1, sy = 1;
    SDL_GetRenderScale(r, &sx, &sy);
    int ow = 0, oh = 0, lw = 0, lh = 0;
    SDL_GetCurrentRenderOutputSize(r, &ow, &oh);
    SDL_RendererLogicalPresentation mode;
    if (SDL_GetRenderLogicalPresentation(r, &lw, &lh, &mode) && lw > 0) sx *= std::min((float)ow / lw, (float)oh / lh);
    const float px = k * sx;
    auto put = [&](const Tex &t, float x, float y) {
        const SDL_FRect d{top.x + x * k, top.y + y * k, t.w * k, t.h * k};
        SDL_RenderTexture(r, t.t, nullptr, &d);
    };
    for (const auto &e : profile::elements()) {
        if (!profile::cond(e.cond)) continue;
        // lay the element out at x = 0, then place it (a negative x / y counts from the right / bottom edge)
        std::vector<std::pair<const Tex *, float>> parts;  // texture, x offset
        float w = 0, h = 0;
        auto add = [&](const Tex *t, float gap) {
            if (!t) return;
            if (!parts.empty()) w += gap;
            parts.push_back({t, w});
            w += t->w;
            h = std::max(h, t->h);
        };
        s64 v = 0;
        const bool have = profile::value(e.value, v);
        switch (e.kind) {
        case profile::Element::ICON: add(icon(r, e.icon), 0); break;
        case profile::Element::COUNTER: {
            if (!have) continue;
            const Tex *ic = icon(r, e.icon);
            add(ic, 0);
            char num[32];
            snprintf(num, sizeof num, "×%0*lld", e.digits, (long long)v);
            add(&text(r, num, ic ? std::clamp(ic->h * 0.8f, 12.0f, 18.0f) : 13.0f, px), 1);  // (even sizes across icons)
            break;
        }
        case profile::Element::PIPS:
            if (!have) continue;
            for (int i = 0; i < e.count; i++) add(icon(r, (v >> i & 1) ? e.icon : e.icon_off), 2);
            break;
        case profile::Element::PICK:
            if (!have) continue;
            for (auto &[n, name] : e.picks)
                if (n == v) add(icon(r, name), 0);
            break;
        }
        if (parts.empty()) continue;
        const float x = e.x >= 0 ? e.x : 400 + e.x - w, y = e.y >= 0 ? e.y : 240 + e.y - h;
        for (auto &[t, dx] : parts) put(*t, x + dx, y + (h - t->h) / 2);
    }
}

}  // namespace hud

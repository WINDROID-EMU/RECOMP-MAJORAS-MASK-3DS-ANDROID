// On-screen controls for touch screens (touch.h). Their places follow the window's shape: under the screens when
// the window is taller than wide, in a column on each side otherwise. Sizes are in points (a button is about a
// fingertip wide), so they stay the same physical size on a phone and on a tablet.
#include "touch.h"

#include "platform.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

#include "frontend.h"
#include "settings.h"
#include "text.h"

namespace touch {
namespace {

SDL_Window *win;
SDL_Renderer *ren;
bool (*bottom_at)(float, float, int &, int &);
int (*pip_at)(float, float);
void (*pip_gesture)(int, int, float, float, float, float);

enum Kind { NONE, PAD, PAD2, BUTTON, MENU, SWAP, SCREEN, PIP_MOVE, PIP_SIZE, PIP_PINCH };
struct Control {
    Kind kind;
    uint32_t bit;       // BUTTON: the 3DS button
    const char *label;  // BUTTON
    SDL_FRect r;        // in window points
    bool round;         // a circle (else a rounded rectangle)
};
std::vector<Control> controls;
float unit;                  // a face button's diameter, in points
float pad_x, pad_y, pad_r;   // the circle pad
float pad2_x, pad2_y, pad2_r;  // the right analog stick (C-Stick / free camera)
float dpad_x, dpad_y, dpad_r;  // Windroid D-Pad centre and base radius (200 * sf)
float abxy_x, abxy_y, abxy_r;  // ABXY diamond centre and outer radius
float wf_scale;                // Windroid reference scaleFactor (min(sw/2400, sh/1080))
bool wf_landscape;             // true when using Windroid landscape overlay style
int laid_w, laid_h;          // the window size the controls were laid out for
SDL_Rect laid_safe;
bool laid_swap, swap_shown, hidden, menu_tapped, swap_tapped;
int laid_touch_scale = -1;
bool edit_mode;
int drag_slot = -1;            // 0..12 in g_settings.touch_pos, or 100 = size slider, 101 = opacity slider
int selected_slot = -1;        // 0..12 selected control for individual size editing
SDL_FingerID drag_finger = 0;
float drag_ox, drag_oy;
float guide_x = -1.0f, guide_y = -1.0f;  // active magnetic alignment guides while dragging in edit_mode
SDL_FRect ed_size_bar, ed_op_bar, ed_done_btn, ed_reset_btn, ed_close_btn;  // editor panel controls in points

float slot_scale(int slot) {
    if (slot < 0 || slot >= 13) return 1.0f;
    return std::clamp(g_settings.touch_size[slot], 60, 160) / 100.0f;
}

const char *slot_name(int slot) {
    static const char *const kNames[13] = {
        "A / B / X / Y", "A / B / X / Y", "A / B / X / Y", "A / B / X / Y",
        "L", "ZL", "R", "ZR", "START", "SELECT", "CIRCLE_PAD", "C_STICK", "DPAD"
    };
    return (slot >= 0 && slot < 13) ? kNames[slot] : "selecione um controle";
}

int edit_group_slot(int slot) { return (slot >= 0 && slot <= 3) ? 0 : slot; }

// Map a Control to its saved slot index (0..12), or -1 if not draggable
int control_slot(const Control &c) {
    if (c.kind == PAD) return 10;
    if (c.kind == PAD2) return 11;
    if (c.kind != BUTTON) return -1;
    switch (c.bit) {
    case BTN_A: return 0;
    case BTN_B: return 1;
    case BTN_X: return 2;
    case BTN_Y: return 3;
    case BTN_L: return 4;
    case BTN_ZL: return 5;
    case BTN_R: return 6;
    case BTN_ZR: return 7;
    case BTN_START: return 8;
    case BTN_SELECT: return 9;
    case BTN_UP:
    case BTN_DOWN:
    case BTN_LEFT:
    case BTN_RIGHT: return 12;
    default: return -1;
    }
}

void move_slot_to(int slot, float cx, float cy) {
    const float sx = laid_safe.x, sy = laid_safe.y, sw = laid_safe.w, sh = laid_safe.h;
    slot = edit_group_slot(slot);
    float hw = 12.0f, hh = 12.0f;
    if (slot == 12) {
        hw = hh = std::max(12.0f, dpad_r * 0.85f);
    } else if (slot == 0) {
        hw = hh = std::max(12.0f, abxy_r);
    } else {
        for (const Control &c : controls)
            if (control_slot(c) == slot) {
                hw = std::max(12.0f, c.r.w * 0.5f);
                hh = std::max(12.0f, c.r.h * 0.5f);
                break;
            }
    }
    cx = std::clamp(cx, sx + hw, sx + std::max(hw, sw - hw));
    cy = std::clamp(cy, sy + hh, sy + std::max(hh, sh - hh));
    if (slot == 12) {
        const float dx = cx - dpad_x, dy = cy - dpad_y;
        dpad_x = cx;
        dpad_y = cy;
        for (Control &c : controls)
            if (control_slot(c) == 12) {
                c.r.x += dx;
                c.r.y += dy;
            }
    } else if (slot == 0) {
        const float dx = cx - abxy_x, dy = cy - abxy_y;
        abxy_x = cx;
        abxy_y = cy;
        for (Control &c : controls) {
            const int cs = control_slot(c);
            if (cs >= 0 && cs <= 3) {
                c.r.x += dx;
                c.r.y += dy;
                if (sw > 0 && sh > 0) {
                    const float bcx = c.r.x + c.r.w * 0.5f;
                    const float bcy = c.r.y + c.r.h * 0.5f;
                    g_settings.touch_custom = true;
                    g_settings.touch_pos[cs][0] = (int)std::lround((bcx - sx) * 1000.0f / sw);
                    g_settings.touch_pos[cs][1] = (int)std::lround((bcy - sy) * 1000.0f / sh);
                }
            }
        }
        return;
    } else {
        for (Control &c : controls)
            if (control_slot(c) == slot) {
                c.r.x = cx - c.r.w * 0.5f;
                c.r.y = cy - c.r.h * 0.5f;
                if (slot == 10) { pad_x = cx; pad_y = cy; }
                if (slot == 11) { pad2_x = cx; pad2_y = cy; }
            }
    }
    if (sw > 0 && sh > 0 && slot >= 0 && slot < 13) {
        g_settings.touch_custom = true;
        g_settings.touch_pos[slot][0] = (int)std::lround((cx - sx) * 1000.0f / sw);
        g_settings.touch_pos[slot][1] = (int)std::lround((cy - sy) * 1000.0f / sh);
    }
}

void apply_saved_positions() {
    if (!g_settings.touch_custom) return;
    const float sx = laid_safe.x, sy = laid_safe.y, sw = laid_safe.w, sh = laid_safe.h;
    float sum_x = 0.0f, sum_y = 0.0f;
    int abxy_cnt = 0;
    for (int slot = 0; slot < 4; slot++) {
        const int nx = g_settings.touch_pos[slot][0], ny = g_settings.touch_pos[slot][1];
        if (nx > 0 || ny > 0) {
            sum_x += sx + nx * sw / 1000.0f;
            sum_y += sy + ny * sh / 1000.0f;
            abxy_cnt++;
        }
    }
    if (abxy_cnt > 0) move_slot_to(0, sum_x / abxy_cnt, sum_y / abxy_cnt);
    for (int slot = 4; slot < 13; slot++) {
        const int nx = g_settings.touch_pos[slot][0], ny = g_settings.touch_pos[slot][1];
        if (nx > 0 || ny > 0)
            move_slot_to(slot, sx + nx * sw / 1000.0f, sy + ny * sh / 1000.0f);
    }
}
SDL_FRect area;              // what the screens get

struct Finger {
    Kind kind = NONE;
    int control = -1;   // the control it went down on
    float x = 0, y = 0;  // window points
    uint32_t bits = 0;   // BUTTON: the buttons under it
    int tx = 0, ty = 0;  // SCREEN: bottom-screen pixels
    bool on_pip = false;  // SCREEN: went down on the corner screen's picture (a second finger there pinches it)
};
std::map<SDL_FingerID, Finger> fingers;

// the corner screen's gesture from where its fingers are now
void pip_update(int phase) {
    const Finger *f[2] = {};
    int n = 0, mode = 0;
    for (const auto &[id, g] : fingers)
        if (g.kind == PIP_MOVE || g.kind == PIP_SIZE || g.kind == PIP_PINCH) {
            if (n < 2) f[n++] = &g;
            mode = g.kind == PIP_MOVE ? 1 : g.kind == PIP_SIZE ? 2 : 3;
        }
    if (!n || !pip_gesture) return;
    pip_gesture(mode, phase, f[0]->x, f[0]->y, f[n - 1]->x, f[n - 1]->y);
}

// two fingers on the corner screen: a pinch (the ones moving it, resizing it or touching its picture stop)
void start_pinch() {
    pip_update(2);  // (the one-finger gesture ends where it is)
    for (auto &[id, g] : fingers)
        if (g.kind == PIP_MOVE || g.kind == PIP_SIZE || (g.kind == SCREEN && g.on_pip)) g.kind = PIP_PINCH;
    pip_update(0);
}

// how far a point is outside a control (negative inside)
float distance(const Control &c, float x, float y) {
    const float cx = c.r.x + c.r.w / 2, cy = c.r.y + c.r.h / 2;
    if (c.round) return std::hypot(x - cx, y - cy) - c.r.w / 2;
    const float rad = c.r.h / 2;  // a pill: a segment's distance minus the radius
    const float px = std::clamp(x, c.r.x + rad, c.r.x + c.r.w - rad);
    return std::hypot(x - px, y - cy) - rad;
}

void lay_out() {
    int W = 0, H = 0;
    SDL_GetWindowSize(win, &W, &H);
    SDL_Rect safe;
    if (!SDL_GetWindowSafeArea(win, &safe) || safe.w <= 0) safe = {0, 0, W, H};
    if (W == laid_w && H == laid_h && SDL_RectsEqual(&safe, &laid_safe) && swap_shown == laid_swap &&
        g_settings.touch_scale == laid_touch_scale) return;
    laid_w = W;
    laid_h = H;
    laid_safe = safe;
    laid_swap = swap_shown;
    laid_touch_scale = g_settings.touch_scale;
    const float ts = std::clamp(g_settings.touch_scale, 50, 180) / 100.0f;
    const float u = unit = std::clamp(std::min(W, H) * 0.11f, 38.0f, 64.0f) * ts;
    const float sx = safe.x, sy = safe.y, sw = safe.w, sh = safe.h;
    controls.clear();
    auto circle = [&](Kind k, uint32_t bit, const char *label, float x, float y, float d) {
        controls.push_back({k, bit, label, {x - d / 2, y - d / 2, d, d}, true});
    };
    auto pill = [&](uint32_t bit, const char *label, float x, float y, float w, float h) {
        controls.push_back({BUTTON, bit, label, {x - w / 2, y - h / 2, w, h}, false});
    };
    float lx, rx, cy, top, bottom;  // the pad's and A B X Y's middles; the shoulder and Start / Select rows
    if (H > W) {  // the controls under the screens (Azahar portrait layout)
        wf_landscape = false;
        const float hc = std::clamp(sh - sw * 1.2f, 5.6f * u, sh * 0.5f), y0 = sy + sh - hc;
        area = {sx, sy, sw, sh - hc};
        lx = sx + std::max(2.0f * u, sw * 0.22f);
        rx = sx + sw - (lx - sx);
        cy = y0 + hc * 0.52f;
        top = y0 + 0.55f * u;
        bottom = sy + sh - 0.45f * u;
        const float mid = sx + sw / 2;
        circle(MENU, 0, nullptr, swap_shown ? mid - 0.6f * u : mid, top, 0.8f * u);
        if (swap_shown) circle(SWAP, 0, nullptr, mid + 0.6f * u, top, 0.8f * u);
        pill(BTN_SELECT, "SELECT", mid - 1.0f * u, bottom, 1.6f * u, 0.6f * u);
        pill(BTN_START, "START", mid + 1.0f * u, bottom, 1.6f * u, 0.6f * u);
        pill(BTN_L, "L", lx, top, 2.2f * u, 0.85f * u);
        pill(BTN_R, "R", rx, top, 2.2f * u, 0.85f * u);
        pad_x = lx;
        pad_y = cy;
        pad_r = 1.25f * u;
        circle(PAD, 0, nullptr, lx, cy, 2 * pad_r);
        abxy_x = rx;
        abxy_y = cy;
        abxy_r = u * 1.5f * slot_scale(0);
        const float ab_d = u * slot_scale(0);
        const float ab_off = u * slot_scale(0);
        circle(BUTTON, BTN_A, "A", rx + ab_off, cy, ab_d);
        circle(BUTTON, BTN_B, "B", rx, cy + ab_off, ab_d);
        circle(BUTTON, BTN_X, "X", rx, cy - ab_off, ab_d);
        circle(BUTTON, BTN_Y, "Y", rx - ab_off, cy, ab_d);
    } else {
        // New Nintendo 3DS clean translucent overlay (glass style + authentic ABXY colors)
        wf_landscape = true;
        const float min_dim = std::min(sw, sh);
        const float sf = (min_dim / 540.0f) * ts;
        wf_scale = sf;
        auto wx = [&](float fx) { return sx + fx * sw; };
        auto wy = [&](float fy) { return sy + fy * sh; };

        area = {sx, sy, sw, sh};

        // 1. Left shoulders: L (wider) + ZL (smaller) side-by-side at top-left
        const float l_s = slot_scale(4), zl_s = slot_scale(5);
        const float l_w = 112.0f * sf * l_s, l_h = 46.0f * sf * l_s;
        const float zl_w = 78.0f * sf * zl_s, zl_h = 42.0f * sf * zl_s;
        const float sh_gap = 12.0f * sf;
        const float sh_y = wy(0.05f) + 46.0f * sf * 0.5f;
        const float l_x = wx(0.03f) + 112.0f * sf * 0.5f;
        pill(BTN_L, "L", l_x, sh_y, l_w, l_h);
        pill(BTN_ZL, "ZL", l_x + 112.0f * sf * 0.5f + sh_gap + 78.0f * sf * 0.5f, sh_y, zl_w, zl_h);

        // 2. Right shoulders: ZR (smaller) + R (wider) side-by-side at top-right
        const float r_s = slot_scale(6), zr_s = slot_scale(7);
        const float r_w = 112.0f * sf * r_s, r_h = 46.0f * sf * r_s;
        const float zr_w = 78.0f * sf * zr_s, zr_h = 42.0f * sf * zr_s;
        const float r_x = wx(0.97f) - 112.0f * sf * 0.5f;
        pill(BTN_R, "R", r_x, sh_y, r_w, r_h);
        pill(BTN_ZR, "ZR", r_x - 112.0f * sf * 0.5f - sh_gap - 78.0f * sf * 0.5f, sh_y, zr_w, zr_h);

        // 3. Circle Pad (left analog) above D-Pad
        pad_r = 76.0f * sf * slot_scale(10);
        pad_x = wx(0.05f) + 76.0f * sf;
        pad_y = wy(0.28f) + 76.0f * sf;
        circle(PAD, 0, nullptr, pad_x, pad_y, 2.0f * pad_r);

        // 4. D-Pad (unified 3DS cross) below Circle Pad
        dpad_r = 68.0f * sf * slot_scale(12);
        dpad_x = wx(0.065f) + 68.0f * sf;
        dpad_y = wy(0.65f) + 68.0f * sf;
        const float d_off = dpad_r * 0.62f;
        const float d_hit = dpad_r * 0.62f;
        circle(BUTTON, BTN_UP, nullptr, dpad_x, dpad_y - d_off, d_hit);
        circle(BUTTON, BTN_DOWN, nullptr, dpad_x, dpad_y + d_off, d_hit);
        circle(BUTTON, BTN_LEFT, nullptr, dpad_x - d_off, dpad_y, d_hit);
        circle(BUTTON, BTN_RIGHT, nullptr, dpad_x + d_off, dpad_y, d_hit);

        // 5. C-Stick (New 3DS gray nub) above ABXY on right
        pad2_r = 38.0f * sf * slot_scale(11);
        pad2_x = wx(0.84f);
        pad2_y = wy(0.32f);
        circle(PAD2, 0, nullptr, pad2_x, pad2_y, 2.0f * pad2_r);

        // 6. A / B / X / Y diamond (New 3DS colors: X blue, Y green, A red, B yellow)
        const float abxy_s = slot_scale(0);
        const float fd = 56.0f * sf * abxy_s;
        abxy_x = wx(0.855f);
        abxy_y = wy(0.68f);
        const float abxy_off = 56.0f * sf * abxy_s;
        abxy_r = abxy_off + fd * 0.55f;
        circle(BUTTON, BTN_X, "X", abxy_x, abxy_y - abxy_off, fd);
        circle(BUTTON, BTN_Y, "Y", abxy_x - abxy_off, abxy_y, fd);
        circle(BUTTON, BTN_A, "A", abxy_x + abxy_off, abxy_y, fd);
        circle(BUTTON, BTN_B, "B", abxy_x, abxy_y + abxy_off, fd);

        // 7. SELECT / START pills at bottom center
        const float sys_w = 88.0f * sf, sys_h = 30.0f * sf, sys_gap = 18.0f * sf;
        const float sys_y = wy(0.92f);
        const float mid = sx + sw * 0.5f;
        const float sel_s = slot_scale(9), sta_s = slot_scale(8);
        pill(BTN_SELECT, "SELECT", mid - sys_gap * 0.5f - sys_w * 0.5f, sys_y, sys_w * sel_s, sys_h * sel_s);
        pill(BTN_START, "START", mid + sys_gap * 0.5f + sys_w * 0.5f, sys_y, sys_w * sta_s, sys_h * sta_s);
    }
    apply_saved_positions();
}

// the control a finger going down at a point takes (-1: none), allowing a little slack around each
int hit(float x, float y) {
    int best = -1;
    float best_d = 0;
    for (int i = 0; i < (int)controls.size(); i++) {
        const float d = distance(controls[i], x, y),
                    slack = (controls[i].kind == PAD || controls[i].kind == PAD2) ? 0.5f * unit : 0.2f * unit;
        if (d < slack && (best < 0 || d < best_d)) {
            best = i;
            best_d = d;
        }
    }
    return best;
}

// the buttons under a finger that went down on a button: a round one can press its neighbour too when the
// finger is between them (A+B, ...); a pill only its own
uint32_t buttons_under(const Finger &f) {
    const Control &c = controls[f.control];
    if (!c.round) return distance(c, f.x, f.y) < 0.4f * unit ? c.bit : 0;
    uint32_t bits = 0;
    for (const Control &o : controls)
        if (o.kind == BUTTON && o.round && distance(o, f.x, f.y) < 0.25f * unit) bits |= o.bit;
    return bits;
}

// an analog stick's position for a finger, -1..1 on each axis (y down)
void pad_vector_at(const Finger &f, float px, float py, float pr, float &vx, float &vy) {
    if (pr <= 0) {
        vx = vy = 0;
        return;
    }
    vx = (f.x - px) / (pr * 0.8f);
    vy = (f.y - py) / (pr * 0.8f);
    const float len = std::hypot(vx, vy);
    if (len > 1) {
        vx /= len;
        vy /= len;
    }
}
void pad_vector(const Finger &f, float &vx, float &vy) { pad_vector_at(f, pad_x, pad_y, pad_r, vx, vy); }

// ---- drawing (window pixels)
std::map<std::string, text::Texture> labels;

const text::Texture &label(const char *s, float px) {
    char key[96];
    snprintf(key, sizeof key, "%s|%.0f", s, px);
    auto it = labels.find(key);
    if (it != labels.end()) return it->second;
    return labels[key] = text::render(ren, s, px, {255, 255, 255, 255}, true);
}

// the outline of a rounded rectangle (a circle when the radius is half its size), inset by `in`
std::vector<SDL_FPoint> outline(SDL_FRect r, float rad, float in) {
    r = {r.x + in, r.y + in, r.w - 2 * in, r.h - 2 * in};
    rad = std::max(0.0f, rad - in);
    const float cxs[4] = {r.x + r.w - rad, r.x + rad, r.x + rad, r.x + r.w - rad};
    const float cys[4] = {r.y + rad, r.y + rad, r.y + r.h - rad, r.y + r.h - rad};
    constexpr int kSteps = 10;  // per quarter circle
    std::vector<SDL_FPoint> p;
    for (int q = 0; q < 4; q++)
        for (int i = 0; i <= kSteps; i++) {
            const float a = (float)M_PI / 2 * (q + (float)i / kSteps);
            p.push_back({cxs[q] + rad * std::cos(a), cys[q] - rad * std::sin(a)});
        }
    return p;
}

void fill(const SDL_FRect &r, float rad, SDL_FColor c) {
    const std::vector<SDL_FPoint> p = outline(r, rad, 0);
    std::vector<SDL_Vertex> v{{{r.x + r.w / 2, r.y + r.h / 2}, c, {}}};
    for (const auto &q : p) v.push_back({q, c, {}});
    std::vector<int> idx;
    for (int i = 0; i < (int)p.size(); i++) idx.insert(idx.end(), {0, 1 + i, 1 + (i + 1) % (int)p.size()});
    SDL_RenderGeometry(ren, nullptr, v.data(), (int)v.size(), idx.data(), (int)idx.size());
}

void stroke(const SDL_FRect &r, float rad, float t, SDL_FColor c) {
    const std::vector<SDL_FPoint> o = outline(r, rad, 0), in = outline(r, rad, t);
    std::vector<SDL_Vertex> v;
    for (size_t i = 0; i < o.size(); i++) {
        v.push_back({o[i], c, {}});
        v.push_back({in[i], c, {}});
    }
    std::vector<int> idx;
    const int n = (int)o.size();
    for (int i = 0; i < n; i++) {
        const int a = 2 * i, b = 2 * ((i + 1) % n);
        idx.insert(idx.end(), {a, a + 1, b, b, a + 1, b + 1});
    }
    SDL_RenderGeometry(ren, nullptr, v.data(), (int)v.size(), idx.data(), (int)idx.size());
}

void fill_poly(const std::vector<SDL_FPoint> &p, SDL_FColor c) {
    if (p.size() < 3) return;
    float cx = 0, cy = 0;
    for (const auto &q : p) cx += q.x, cy += q.y;
    cx /= (float)p.size();
    cy /= (float)p.size();
    std::vector<SDL_Vertex> v{{{cx, cy}, c, {}}};
    for (const auto &q : p) v.push_back({q, c, {}});
    std::vector<int> idx;
    const int n = (int)p.size();
    for (int i = 0; i < n; i++) idx.insert(idx.end(), {0, 1 + i, 1 + (i + 1) % n});
    SDL_RenderGeometry(ren, nullptr, v.data(), (int)v.size(), idx.data(), (int)idx.size());
}

void draw_seg(SDL_FPoint a, SDL_FPoint b, float t, SDL_FColor c) {
    const float dx = b.x - a.x, dy = b.y - a.y, len = std::hypot(dx, dy);
    if (len < 0.001f) return;
    const float nx = -dy / len * (t * 0.5f), ny = dx / len * (t * 0.5f);
    const SDL_Vertex v[4] = {
        {{a.x + nx, a.y + ny}, c, {}},
        {{b.x + nx, b.y + ny}, c, {}},
        {{b.x - nx, b.y - ny}, c, {}},
        {{a.x - nx, a.y - ny}, c, {}},
    };
    const int idx[6] = {0, 1, 2, 0, 2, 3};
    SDL_RenderGeometry(ren, nullptr, v, 4, idx, 6);
}

void stroke_poly(const std::vector<SDL_FPoint> &p, float t, SDL_FColor c, bool closed = true) {
    if (p.size() < 2) return;
    const int n = (int)p.size(), count = closed ? n : n - 1;
    for (int i = 0; i < count; i++) draw_seg(p[i], p[(i + 1) % n], t, c);
}

void draw_3ds_dpad(float d, uint32_t held, float sf, float opa) {
    const float px = dpad_x * d, py = dpad_y * d;
    const float r = dpad_r * d;
    const float arm = r * 0.296f;   // 16 / 54 ratio from SVG viewBox 0..120
    const float edge_w = std::max(1.2f, 1.5f * sf * d);
    const SDL_FColor body_fill{20.0f / 255.0f, 22.0f / 255.0f, 28.0f / 255.0f, 0.62f * opa};
    const SDL_FColor body_edge{1.0f, 1.0f, 1.0f, 0.18f * opa};
    const SDL_FColor recess_fill{0.0f, 0.0f, 0.0f, 0.28f * opa};
    const SDL_FColor recess_edge{1.0f, 1.0f, 1.0f, 0.08f * opa};
    const SDL_FColor arm_lit{1.0f, 1.0f, 1.0f, 0.24f * opa};
    const SDL_FColor arrow_dim{1.0f, 1.0f, 1.0f, 0.65f * opa};
    const SDL_FColor arrow_lit{1.0f, 1.0f, 1.0f, 1.0f * opa};

    // Unified cross body (12-vertex cross polygon)
    const std::vector<SDL_FPoint> cross = {
        {px - arm, py - r}, {px + arm, py - r}, {px + arm, py - arm},
        {px + r, py - arm}, {px + r, py + arm}, {px + arm, py + arm},
        {px + arm, py + r}, {px - arm, py + r}, {px - arm, py + arm},
        {px - r, py + arm}, {px - r, py - arm}, {px - arm, py - arm},
    };
    fill_poly(cross, body_fill);
    stroke_poly(cross, edge_w, body_edge, true);

    // Individual pressed arm highlights
    if (held & BTN_UP)
        fill_poly({{px - arm, py - r}, {px + arm, py - r}, {px + arm, py - arm}, {px - arm, py - arm}}, arm_lit);
    if (held & BTN_DOWN)
        fill_poly({{px - arm, py + arm}, {px + arm, py + arm}, {px + arm, py + r}, {px - arm, py + r}}, arm_lit);
    if (held & BTN_LEFT)
        fill_poly({{px - r, py - arm}, {px - arm, py - arm}, {px - arm, py + arm}, {px - r, py + arm}}, arm_lit);
    if (held & BTN_RIGHT)
        fill_poly({{px + arm, py - arm}, {px + r, py - arm}, {px + r, py + arm}, {px + arm, py + arm}}, arm_lit);

    // Recessed center circle
    const float rr = r * 0.20f;
    const SDL_FRect rec{px - rr, py - rr, rr * 2.0f, rr * 2.0f};
    fill(rec, rr, recess_fill);
    stroke(rec, rr, std::max(1.0f, 1.0f * sf * d), recess_edge);

    // Directional triangle arrows (matching the SVG paths)
    const float aw = r * 0.11f, a_tip = r * 0.78f, a_base = r * 0.59f;
    fill_poly({{px, py - a_tip}, {px + aw, py - a_base}, {px - aw, py - a_base}},
              (held & BTN_UP) ? arrow_lit : arrow_dim);
    fill_poly({{px, py + a_tip}, {px - aw, py + a_base}, {px + aw, py + a_base}},
              (held & BTN_DOWN) ? arrow_lit : arrow_dim);
    fill_poly({{px - a_tip, py}, {px - a_base, py - aw}, {px - a_base, py + aw}},
              (held & BTN_LEFT) ? arrow_lit : arrow_dim);
    fill_poly({{px + a_tip, py}, {px + a_base, py + aw}, {px + a_base, py - aw}},
              (held & BTN_RIGHT) ? arrow_lit : arrow_dim);
}

void draw_slanted_trigger(const SDL_FRect &r, float skew_dir, bool on, float sf, float opa) {
    // skewX(-10deg) for L/ZL, skewX(+10deg) for R/ZR
    const float skew = skew_dir * 0.1763f * r.h * 0.5f;
    const std::vector<SDL_FPoint> q = {
        {r.x + skew, r.y},
        {r.x + r.w + skew, r.y},
        {r.x + r.w - skew, r.y + r.h},
        {r.x - skew, r.y + r.h},
    };
    const SDL_FColor bg = on ? SDL_FColor{45.0f / 255.0f, 50.0f / 255.0f, 62.0f / 255.0f, 0.85f * opa}
                             : SDL_FColor{20.0f / 255.0f, 22.0f / 255.0f, 28.0f / 255.0f, 0.58f * opa};
    const SDL_FColor bd = on ? SDL_FColor{1.0f, 1.0f, 1.0f, 0.48f * opa}
                             : SDL_FColor{1.0f, 1.0f, 1.0f, 0.16f * opa};
    fill_poly(q, bg);
    stroke_poly(q, std::max(1.2f, 1.6f * sf), bd, true);
}

}  // namespace

bool enabled() {
#if TARGET_OS_IOS || defined(__ANDROID__)
    return true;
#else
    static const bool on = getenv("RECOMP_TOUCH") != nullptr;
    return on;
#endif
}

void init(SDL_Window *window, SDL_Renderer *renderer) {
    win = window;
    ren = renderer;
}

SDL_FRect screen_area() {
    lay_out();
    return area;
}

void set_bottom_screen_mapper(bool (*map)(float, float, int &, int &)) { bottom_at = map; }
void set_pip_hooks(int (*at)(float, float), void (*gesture)(int, int, float, float, float, float)) {
    pip_at = at;
    pip_gesture = gesture;
}
void gamepad(bool in_use) {
    hidden = in_use;
    if (in_use) fingers.clear();
}
void set_swap_shown(bool on) { swap_shown = on; }
void reset() {
    pip_update(2);
    fingers.clear();
}

bool take_menu() {
    const bool t = menu_tapped;
    menu_tapped = false;
    return t;
}

bool take_swap() {
    const bool t = swap_tapped;
    swap_tapped = false;
    return t;
}

void set_editing(bool on) {
    if (edit_mode == on) return;
    edit_mode = on;
    drag_slot = -1;
    fingers.clear();
    if (!on) settings_save();
}

bool editing() { return edit_mode; }

void invalidate_layout() { laid_touch_scale = -1; }

void reset_layout() {
    g_settings.touch_scale = 100;
    g_settings.touch_opacity = 78;
    g_settings.touch_custom = false;
    memset(g_settings.touch_pos, 0, sizeof g_settings.touch_pos);
    for (int i = 0; i < 13; i++) g_settings.touch_size[i] = 100;
    selected_slot = -1;
    laid_touch_scale = -1;
    settings_save();
}

bool handle_event(const SDL_Event &ev) {
    if (ev.type != SDL_EVENT_FINGER_DOWN && ev.type != SDL_EVENT_FINGER_MOTION && ev.type != SDL_EVENT_FINGER_UP &&
        ev.type != SDL_EVENT_FINGER_CANCELED)
        return false;
    lay_out();
    const float x = ev.tfinger.x * laid_w, y = ev.tfinger.y * laid_h;
    const SDL_FingerID id = ev.tfinger.fingerID;
    if (edit_mode) {
        auto in = [&](const SDL_FRect &b) { return b.w > 0 && x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h; };
        auto apply_slider = [&](int which, float px) {
            const SDL_FRect &b = which == 100 ? ed_size_bar : ed_op_bar;
            const float t = std::clamp((px - b.x) / std::max(b.w, 1.0f), 0.0f, 1.0f);
            if (which == 100) {
                if (selected_slot >= 0 && selected_slot < 13) {
                    const int val = (int)std::lround(60.0f + t * 100.0f);
                    if (edit_group_slot(selected_slot) == 0) {
                        for (int i = 0; i < 4; i++) g_settings.touch_size[i] = val;
                    } else {
                        g_settings.touch_size[selected_slot] = val;
                    }
                    laid_touch_scale = -1;
                }
            } else {
                g_settings.touch_opacity = (int)std::lround(20.0f + t * 80.0f);
            }
        };
        if (ev.type == SDL_EVENT_FINGER_DOWN) {
            if (in(ed_close_btn) || in(ed_done_btn)) { set_editing(false); return true; }
            if (in(ed_reset_btn)) { reset_layout(); return true; }
            // Expand vertical touch target slightly on seekbars for easy dragging
            SDL_FRect sb{ed_size_bar.x - 10, ed_size_bar.y - 14, ed_size_bar.w + 20, ed_size_bar.h + 28};
            SDL_FRect ob{ed_op_bar.x - 10, ed_op_bar.y - 14, ed_op_bar.w + 20, ed_op_bar.h + 28};
            if (in(sb)) {
                if (selected_slot >= 0) { drag_slot = 100; drag_finger = id; apply_slider(100, x); }
                return true;
            }
            if (in(ob)) { drag_slot = 101; drag_finger = id; apply_slider(101, x); return true; }
            // Hit-test D-Pad and ABXY clusters first when in Windroid landscape
            if (wf_landscape && std::hypot(x - dpad_x, y - dpad_y) <= dpad_r * 0.9f) {
                selected_slot = 12;
                drag_slot = 12;
                drag_finger = id;
                drag_ox = dpad_x - x;
                drag_oy = dpad_y - y;
                return true;
            }
            if (wf_landscape && std::hypot(x - abxy_x, y - abxy_y) <= abxy_r) {
                selected_slot = 0;
                drag_slot = 0;
                drag_finger = id;
                drag_ox = abxy_x - x;
                drag_oy = abxy_y - y;
                return true;
            }
            const int ci = hit(x, y);
            if (ci >= 0) {
                const int raw_slot = control_slot(controls[ci]);
                const int slot = edit_group_slot(raw_slot);
                if (slot >= 0) {
                    selected_slot = slot;
                    drag_slot = slot;
                    drag_finger = id;
                    if (slot == 12) {
                        drag_ox = dpad_x - x;
                        drag_oy = dpad_y - y;
                    } else if (slot == 0) {
                        drag_ox = abxy_x - x;
                        drag_oy = abxy_y - y;
                    } else {
                        drag_ox = controls[ci].r.x + controls[ci].r.w * 0.5f - x;
                        drag_oy = controls[ci].r.y + controls[ci].r.h * 0.5f - y;
                    }
                }
            }
            return true;
        }
        if (ev.type == SDL_EVENT_FINGER_MOTION && drag_slot >= 0 && id == drag_finger) {
            if (drag_slot == 100 || drag_slot == 101) {
                apply_slider(drag_slot, x);
            } else {
                const float sx = laid_safe.x, sy = laid_safe.y, sw = laid_safe.w, sh = laid_safe.h;
                float nx = x + drag_ox, ny = y + drag_oy;
                // Snap gently to the 20x10 alignment grid
                const float gx = sw / 20.0f, gy = sh / 10.0f;
                const float snap_x = sx + std::round((nx - sx) / gx) * gx;
                const float snap_y = sy + std::round((ny - sy) / gy) * gy;
                const float grid_tol = 6.0f;
                guide_x = -1.0f;
                guide_y = -1.0f;
                if (std::fabs(nx - snap_x) <= grid_tol) { nx = snap_x; guide_x = snap_x; }
                if (std::fabs(ny - snap_y) <= grid_tol) { ny = snap_y; guide_y = snap_y; }
                // Magnetic alignment with other controls & screen center
                const float align_tol = 10.0f;
                const float mid_x = sx + sw * 0.5f, mid_y = sy + sh * 0.5f;
                if (std::fabs(nx - mid_x) <= align_tol) { nx = mid_x; guide_x = mid_x; }
                if (std::fabs(ny - mid_y) <= align_tol) { ny = mid_y; guide_y = mid_y; }
                for (const Control &o : controls) {
                    const int os = edit_group_slot(control_slot(o));
                    if (os < 0 || os == drag_slot) continue;
                    const float ox = (os == 12) ? dpad_x : (os == 0) ? abxy_x : (o.r.x + o.r.w * 0.5f);
                    const float oy = (os == 12) ? dpad_y : (os == 0) ? abxy_y : (o.r.y + o.r.h * 0.5f);
                    if (std::fabs(nx - ox) <= align_tol) { nx = ox; guide_x = ox; }
                    if (std::fabs(ny - oy) <= align_tol) { ny = oy; guide_y = oy; }
                }
                move_slot_to(drag_slot, nx, ny);
            }
            return true;
        }
        if ((ev.type == SDL_EVENT_FINGER_UP || ev.type == SDL_EVENT_FINGER_CANCELED) && id == drag_finger) {
            drag_slot = -1;
            guide_x = -1.0f;
            guide_y = -1.0f;
            return true;
        }
        return true;
    }
    if (ev.type == SDL_EVENT_FINGER_DOWN) {
        if (hidden) {
            // Keep virtual controls hidden while a physical/Bluetooth gamepad is connected,
            // but still pass touches through to the bottom screen.
            int tx = 0, ty = 0;
            if (bottom_at && bottom_at(x, y, tx, ty)) {
                Finger f;
                f.x = x;
                f.y = y;
                f.kind = SCREEN;
                f.tx = tx;
                f.ty = ty;
                fingers[id] = f;
            }
            return true;
        }
        Finger f;
        f.x = x;
        f.y = y;
        f.control = hit(x, y);
        const int pip = f.control < 0 && pip_at ? pip_at(x, y) : 0;
        const bool pip_busy = std::any_of(fingers.begin(), fingers.end(), [](const auto &g) {
            return g.second.kind == PIP_MOVE || g.second.kind == PIP_SIZE || g.second.kind == PIP_PINCH;
        });
        const bool second_on_pip = pip == 1 && std::any_of(fingers.begin(), fingers.end(), [](const auto &g) {
            return g.second.kind == SCREEN && g.second.on_pip;
        });
        if (f.control >= 0) {
            f.kind = controls[f.control].kind;
            if (f.kind == BUTTON) f.bits = buttons_under(f);
        } else if (pip_busy || second_on_pip) {  // another finger on the corner screen: a pinch
            f.kind = PIP_PINCH;
            fingers[id] = f;
            start_pinch();
            return true;
        } else if (pip == 2 || pip == 3) {
            f.kind = pip == 2 ? PIP_MOVE : PIP_SIZE;
            fingers[id] = f;
            pip_update(0);
            return true;
        } else if (bottom_at && bottom_at(x, y, f.tx, f.ty)) {
            f.kind = SCREEN;
            f.on_pip = pip == 1;
        }
        fingers[id] = f;
        return true;
    }
    auto it = fingers.find(id);
    if (it == fingers.end()) return true;
    Finger &f = it->second;
    f.x = x;
    f.y = y;
    if (ev.type == SDL_EVENT_FINGER_MOTION) {
        if (f.kind == PIP_MOVE || f.kind == PIP_SIZE || f.kind == PIP_PINCH) pip_update(1);
        if (f.kind == BUTTON) f.bits = buttons_under(f);
        if (f.kind == SCREEN) {
            int tx, ty;
            if (bottom_at && bottom_at(x, y, tx, ty)) {  // (off the screen: where it left)
                f.tx = tx;
                f.ty = ty;
            }
        }
        return true;
    }
    // lifted: the menu and swap buttons act when the finger comes up on them
    if (ev.type == SDL_EVENT_FINGER_UP && (f.kind == MENU || f.kind == SWAP) &&
        distance(controls[f.control], x, y) < 0.4f * unit)
        (f.kind == MENU ? menu_tapped : swap_tapped) = true;
    if (f.kind == PIP_MOVE || f.kind == PIP_SIZE || f.kind == PIP_PINCH) {
        pip_update(2);  // the gesture ends; a pinch's other finger does nothing more until it lifts
        for (auto &[gid, g] : fingers)
            if (g.kind == PIP_PINCH) g.kind = NONE;
    }
    fingers.erase(id);
    return true;
}

void poll(uint32_t &buttons, int16_t &cx, int16_t &cy, bool &touched, uint16_t &tx, uint16_t &ty) {
    for (const auto &[id, f] : fingers) {
        if (f.kind == BUTTON) buttons |= f.bits;
        if (f.kind == PAD) {
            float vx, vy;
            pad_vector(f, vx, vy);
            if (std::hypot(vx, vy) > 0.12f) {  // a small dead zone around the middle
                cx = (int16_t)std::lround(vx * 155);
                cy = (int16_t)std::lround(-vy * 155);
            }
        }
        if (f.kind == SCREEN && !touched) {
            touched = true;
            tx = (uint16_t)std::clamp(f.tx, 0, 319);
            ty = (uint16_t)std::clamp(f.ty, 0, 239);
        }
    }
}

void cstick(float &rsx, float &rsy) {
    rsx = rsy = 0;
    for (const auto &[id, f] : fingers)
        if (f.kind == PAD2) {
            float vx, vy;
            pad_vector_at(f, pad2_x, pad2_y, pad2_r, vx, vy);
            if (std::hypot(vx, vy) > 0.12f) {
                rsx = vx;
                rsy = -vy;  // up positive
            }
        }
}

void draw() {
    if (hidden && !edit_mode) return;
    lay_out();
    int lw, lh;
    SDL_RendererLogicalPresentation mode;
    SDL_GetRenderLogicalPresentation(ren, &lw, &lh, &mode);
    SDL_SetRenderLogicalPresentation(ren, 0, 0, SDL_LOGICAL_PRESENTATION_DISABLED);
    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
    const float d = SDL_GetWindowPixelDensity(win), u = unit * d;
    const float sf = wf_scale;
    const float opa = std::clamp(g_settings.touch_opacity, 15, 100) / 100.0f;
    const float line = wf_landscape ? std::max(1.2f, 1.5f * sf * d) : std::max(1.0f, 0.045f * u);
    uint32_t held = 0;
    const Finger *pad_finger = nullptr, *pad2_finger = nullptr;
    for (const auto &[id, f] : fingers) {
        if (f.kind == BUTTON) held |= f.bits;
        if (f.kind == PAD) pad_finger = &f;
        if (f.kind == PAD2) pad2_finger = &f;
    }
    const SDL_FColor edge = wf_landscape ? SDL_FColor{1, 1, 1, 0.16f * opa} : SDL_FColor{1, 1, 1, 0.42f * opa};
    const SDL_FColor face = wf_landscape ? SDL_FColor{20.0f / 255.0f, 22.0f / 255.0f, 28.0f / 255.0f, 0.58f * opa} : SDL_FColor{1, 1, 1, 0.1f * opa};
    const SDL_FColor lit = wf_landscape ? SDL_FColor{45.0f / 255.0f, 50.0f / 255.0f, 62.0f / 255.0f, 0.85f * opa} : SDL_FColor{1, 1, 1, 0.42f * opa};
    const SDL_FColor edge_lit = {1, 1, 1, 0.48f * opa};
    for (const Control &c : controls) {
        if (wf_landscape && c.kind == BUTTON && (c.bit == BTN_UP || c.bit == BTN_DOWN || c.bit == BTN_LEFT || c.bit == BTN_RIGHT))
            continue;  // drawn as unified 3DS cross D-Pad below
        const SDL_FRect r{c.r.x * d, c.r.y * d, c.r.w * d, c.r.h * d};
        const float rad = c.round ? r.w / 2 : r.h / 2;
        if (c.kind == PAD || c.kind == PAD2) {  // Circle Pad & C-Stick (New 3DS translucent glass style)
            const bool right = c.kind == PAD2;
            const Finger *pf = right ? pad2_finger : pad_finger;
            const SDL_FColor base_fill{12.0f / 255.0f, 14.0f / 255.0f, 18.0f / 255.0f, 0.48f * opa};
            const SDL_FColor base_edge{1, 1, 1, 0.14f * opa};
            fill(r, rad, base_fill);
            stroke(r, rad, line, base_edge);
            if (!right) {
                // Concentric guide ring inside Circle Pad
                const float inset = r.w * 0.125f;
                const SDL_FRect gr{r.x + inset, r.y + inset, r.w - inset * 2.0f, r.h - inset * 2.0f};
                stroke(gr, gr.w * 0.5f, std::max(1.0f, 1.0f * sf * d), {1, 1, 1, 0.10f * opa});
            }
            float vx = 0, vy = 0;
            if (pf) {
                if (right) pad_vector_at(*pf, pad2_x, pad2_y, pad2_r, vx, vy);
                else pad_vector(*pf, vx, vy);
            }
            const float kr = right ? (r.w * 0.28f) : (r.w * 0.24f);
            const float travel = right ? (r.w * 0.30f) : (r.w * 0.34f);
            const SDL_FRect k{r.x + r.w / 2 + vx * travel - kr, r.y + r.h / 2 + vy * travel - kr, 2 * kr, 2 * kr};
            const SDL_FColor kf = right
                                      ? SDL_FColor{118.0f / 255.0f, 124.0f / 255.0f, 134.0f / 255.0f, (pf ? 1.0f : 0.95f) * opa}
                                      : SDL_FColor{68.0f / 255.0f, 72.0f / 255.0f, 82.0f / 255.0f, (pf ? 1.0f : 0.94f) * opa};
            const SDL_FColor ke = pf ? SDL_FColor{1, 1, 1, (right ? 0.80f : 0.65f) * opa}
                                     : SDL_FColor{1, 1, 1, (right ? 0.30f : 0.25f) * opa};
            fill(k, kr, kf);
            stroke(k, kr, line, ke);
            // Inner decorative ring on thumb
            const float ir = kr * (right ? 0.45f : 0.72f);
            const SDL_FRect ik{k.x + kr - ir, k.y + kr - ir, ir * 2.0f, ir * 2.0f};
            stroke(ik, ir, std::max(1.0f, 1.0f * sf * d),
                   right ? SDL_FColor{0, 0, 0, 0.22f * opa} : SDL_FColor{1, 1, 1, 0.15f * opa});
            continue;
        }
        const bool on = (c.kind == BUTTON && (held & c.bit)) ||
                        std::any_of(fingers.begin(), fingers.end(), [&](const auto &f) {
                            return f.second.kind == c.kind && (c.kind == MENU || c.kind == SWAP);
                        });
        const bool is_menu = wf_landscape && c.kind == MENU;
        const bool is_l_trig = wf_landscape && c.kind == BUTTON && (c.bit == BTN_L || c.bit == BTN_ZL);
        const bool is_r_trig = wf_landscape && c.kind == BUTTON && (c.bit == BTN_R || c.bit == BTN_ZR);
        SDL_FColor active_edge = edge_lit;
        SDL_FColor text_col{244.0f / 255.0f, 244.0f / 255.0f, 245.0f / 255.0f, opa};
        if (wf_landscape && c.kind == BUTTON) {
            if (c.bit == BTN_A) {
                text_col = {248.0f / 255.0f, 113.0f / 255.0f, 113.0f / 255.0f, opa};  // Red
                active_edge = {248.0f / 255.0f, 113.0f / 255.0f, 113.0f / 255.0f, 0.85f * opa};
            } else if (c.bit == BTN_B) {
                text_col = {250.0f / 255.0f, 204.0f / 255.0f, 21.0f / 255.0f, opa};   // Yellow
                active_edge = {250.0f / 255.0f, 204.0f / 255.0f, 21.0f / 255.0f, 0.85f * opa};
            } else if (c.bit == BTN_X) {
                text_col = {96.0f / 255.0f, 165.0f / 255.0f, 250.0f / 255.0f, opa};   // Blue
                active_edge = {96.0f / 255.0f, 165.0f / 255.0f, 250.0f / 255.0f, 0.85f * opa};
            } else if (c.bit == BTN_Y) {
                text_col = {74.0f / 255.0f, 222.0f / 255.0f, 128.0f / 255.0f, opa};   // Green
                active_edge = {74.0f / 255.0f, 222.0f / 255.0f, 128.0f / 255.0f, 0.85f * opa};
            } else if (c.bit == BTN_ZL || c.bit == BTN_ZR) {
                text_col = {212.0f / 255.0f, 212.0f / 255.0f, 216.0f / 255.0f, opa};
            }
        }
        if (is_menu) {
            fill(r, rad, {20.0f / 255.0f, 16.0f / 255.0f, 5.0f / 255.0f, on ? 0.9f : 0.7f});
            stroke(r, rad, std::max(1.2f, 2.0f * sf * d), {1.0f, 215.0f / 255.0f, 0.0f, 0.9f});
        } else if (is_l_trig) {
            draw_slanted_trigger(r, -1.0f, on, sf * d, opa);
        } else if (is_r_trig) {
            draw_slanted_trigger(r, 1.0f, on, sf * d, opa);
        } else {
            fill(r, rad, on ? lit : face);
            stroke(r, rad, line, on ? active_edge : edge);
        }
        const float mx = r.x + r.w / 2, my = r.y + r.h / 2;
        const SDL_FColor fg = is_menu ? SDL_FColor{1.0f, 215.0f / 255.0f, 0.0f, 0.95f * opa} : text_col;
        if (c.kind == MENU) {  // three bars
            const float bt = is_menu ? std::max(1.2f, 2.5f * sf * d) : 2 * line;
            for (int i = -1; i <= 1; i++) {
                const SDL_FRect bar{mx - r.w * 0.24f, my + i * r.h * 0.17f - bt * 0.5f, r.w * 0.48f, bt};
                fill(bar, bt * 0.5f, fg);
            }
        } else if (c.kind == SWAP) {  // two screens, one over the other
            const float sw_line = line;
            const float w = r.w * 0.42f, h = r.h * 0.26f;
            stroke({mx - w / 2, my - h - r.h * 0.03f, w, h}, sw_line, sw_line, fg);
            stroke({mx - w * 0.4f, my + r.h * 0.03f, w * 0.8f, h}, sw_line, sw_line, fg);
        } else if (c.label) {
            float px;
            if (wf_landscape) {
                if (c.bit == BTN_SELECT || c.bit == BTN_START) px = r.h * 0.44f;
                else if (c.bit == BTN_ZL || c.bit == BTN_ZR) px = r.h * 0.42f;
                else if (c.bit == BTN_L || c.bit == BTN_R) px = r.h * 0.46f;
                else px = r.w * 0.44f;
            } else {
                px = !c.round ? (c.label[1] ? 0.26f : 0.42f) * u : 0.46f * u;
            }
            const text::Texture &t = label(c.label, std::round(px));
            SDL_SetTextureColorMod(t.tex,
                                   (Uint8)std::lround(text_col.r * 255.0f),
                                   (Uint8)std::lround(text_col.g * 255.0f),
                                   (Uint8)std::lround(text_col.b * 255.0f));
            SDL_SetTextureAlphaModFloat(t.tex, text_col.a);
            const SDL_FRect at{std::round(mx - t.w / 2.0f), std::round(my - t.h / 2.0f), (float)t.w, (float)t.h};
            SDL_RenderTexture(ren, t.tex, nullptr, &at);
            SDL_SetTextureColorMod(t.tex, 255, 255, 255);
            SDL_SetTextureAlphaModFloat(t.tex, 1.0f);
        }
    }
    if (wf_landscape) draw_3ds_dpad(d, held, sf, opa);
    if (edit_mode) {
        // Subtle white alignment grid (matching the HTML overlay editor)
        const float gx0 = laid_safe.x * d, gy0 = laid_safe.y * d, gw = laid_safe.w * d, gh = laid_safe.h * d;
        const SDL_FColor grid_col{1.0f, 1.0f, 1.0f, 0.08f}, center_col{0.22f, 0.74f, 0.97f, 0.35f};
        SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
        for (int i = 1; i < 20; i++) {
            const float x = gx0 + gw * (i / 20.0f);
            const bool is_mid = (i == 10);
            const SDL_FColor c = is_mid ? center_col : grid_col;
            SDL_SetRenderDrawColorFloat(ren, c.r, c.g, c.b, c.a);
            SDL_RenderLine(ren, x, gy0, x, gy0 + gh);
        }
        for (int i = 1; i < 10; i++) {
            const float y = gy0 + gh * (i / 10.0f);
            const bool is_mid = (i == 5);
            const SDL_FColor c = is_mid ? center_col : grid_col;
            SDL_SetRenderDrawColorFloat(ren, c.r, c.g, c.b, c.a);
            SDL_RenderLine(ren, gx0, y, gx0 + gw, y);
        }
        // Highlighted magnetic alignment guide lines while dragging
        if (guide_x >= 0.0f) {
            SDL_SetRenderDrawColorFloat(ren, 0.22f, 0.85f, 1.0f, 0.95f);
            SDL_RenderLine(ren, guide_x * d, gy0, guide_x * d, gy0 + gh);
        }
        if (guide_y >= 0.0f) {
            SDL_SetRenderDrawColorFloat(ren, 0.22f, 0.85f, 1.0f, 0.95f);
            SDL_RenderLine(ren, gx0, guide_y * d, gx0 + gw, guide_y * d);
        }
        const SDL_FColor hl{56.0f / 255.0f, 189.0f / 255.0f, 248.0f / 255.0f, 0.95f};
        const SDL_FColor hl_fill{56.0f / 255.0f, 189.0f / 255.0f, 248.0f / 255.0f, 0.12f};
        const SDL_FColor idle_edge{1.0f, 1.0f, 1.0f, 0.45f};
        const SDL_FColor idle_fill{1.0f, 1.0f, 1.0f, 0.04f};
        for (const Control &c : controls) {
            const int slot = edit_group_slot(control_slot(c));
            if (slot < 0 || (wf_landscape && (slot == 12 || slot == 0))) continue;
            const bool is_sel = (slot == selected_slot);
            const SDL_FRect r{c.r.x * d, c.r.y * d, c.r.w * d, c.r.h * d};
            const float rad = c.round ? r.w * 0.5f : std::min(r.h * 0.5f, 32.0f * sf * d);
            fill(r, rad, is_sel ? hl_fill : idle_fill);
            stroke(r, rad, std::max(1.2f, (is_sel ? 2.4f : 1.3f) * d), is_sel ? hl : idle_edge);
        }
        if (wf_landscape) {
            const bool d_sel = (selected_slot == 12);
            const float dr = dpad_r * 0.85f;
            const SDL_FRect r{(dpad_x - dr) * d, (dpad_y - dr) * d, dr * 2.0f * d, dr * 2.0f * d};
            fill(r, dr * d, d_sel ? hl_fill : idle_fill);
            stroke(r, dr * d, std::max(1.2f, (d_sel ? 2.4f : 1.3f) * d), d_sel ? hl : idle_edge);

            const bool a_sel = (selected_slot == 0);
            const SDL_FRect ar{(abxy_x - abxy_r) * d, (abxy_y - abxy_r) * d, abxy_r * 2.0f * d, abxy_r * 2.0f * d};
            fill(ar, abxy_r * d, a_sel ? hl_fill : idle_fill);
            stroke(ar, abxy_r * d, std::max(1.2f, (a_sel ? 2.4f : 1.3f) * d), a_sel ? hl : idle_edge);
        }

        // Modern floating dark card editor (2x scaled for high-DPI mobile screens)
        const float sx = laid_safe.x, sy = laid_safe.y, sw = laid_safe.w, sh = laid_safe.h;
        const float es = std::max(1.0f, std::min({2.0f, (sw - 32.0f) / 380.0f, (sh - 24.0f) / 196.0f}));
        const float pw = 380.0f * es, ph = 196.0f * es;
        const float px0 = sx + (sw - pw) * 0.5f, py0 = sy + 12.0f * es;
        const SDL_FRect panel{px0 * d, py0 * d, pw * d, ph * d};
        fill(panel, 16.0f * es * d, {0.04f, 0.045f, 0.06f, 0.95f});
        stroke(panel, 16.0f * es * d, std::max(1.0f, 1.3f * es * d), {1.0f, 1.0f, 1.0f, 0.16f});

        // Top-right circular close button (×)
        ed_close_btn = {px0 + pw - 42.0f * es, py0 + 12.0f * es, 28.0f * es, 28.0f * es};
        {
            const SDL_FRect cb{ed_close_btn.x * d, ed_close_btn.y * d, ed_close_btn.w * d, ed_close_btn.h * d};
            fill(cb, cb.h * 0.5f, {0.16f, 0.165f, 0.19f, 0.96f});
            stroke(cb, cb.h * 0.5f, std::max(1.0f, 1.2f * es * d), {1.0f, 1.0f, 1.0f, 0.18f});
            const text::Texture &xt = label("x", std::round(13.0f * es * d));
            if (xt.tex) {
                const SDL_FRect at{std::round(cb.x + (cb.w - xt.w) * 0.5f), std::round(cb.y + (cb.h - xt.h) * 0.5f - 1.0f * es * d),
                                   (float)xt.w, (float)xt.h};
                SDL_RenderTexture(ren, xt.tex, nullptr, &at);
            }
        }

        // Helper for blue-filled range slider matching screenshot
        auto draw_range = [&](const SDL_FRect &bar_pt, float frac, bool enabled_s,
                              const char *lbl_left, const char *lbl_accent, const char *lbl_pct) {
            const float ty = (bar_pt.y - 20.0f * es) * d;
            float cx = bar_pt.x * d;
            const text::Texture &tl = label(lbl_left, std::round(12.0f * es * d));
            if (tl.tex) {
                SDL_SetTextureColorMod(tl.tex, 212, 212, 216);
                const SDL_FRect at{std::round(cx), std::round(ty), (float)tl.w, (float)tl.h};
                SDL_RenderTexture(ren, tl.tex, nullptr, &at);
                SDL_SetTextureColorMod(tl.tex, 255, 255, 255);
                cx += (float)tl.w;
            }
            if (lbl_accent && lbl_accent[0]) {
                const text::Texture &ta = label(lbl_accent, std::round(12.0f * es * d));
                if (ta.tex) {
                    SDL_SetTextureColorMod(ta.tex, enabled_s ? 56 : 120, enabled_s ? 189 : 130, enabled_s ? 248 : 145);
                    const SDL_FRect at{std::round(cx), std::round(ty), (float)ta.w, (float)ta.h};
                    SDL_RenderTexture(ren, ta.tex, nullptr, &at);
                    SDL_SetTextureColorMod(ta.tex, 255, 255, 255);
                }
            }
            const text::Texture &tp = label(lbl_pct, std::round(12.0f * es * d));
            if (tp.tex) {
                const SDL_FRect at{std::round((bar_pt.x + bar_pt.w) * d - tp.w), std::round(ty), (float)tp.w, (float)tp.h};
                SDL_RenderTexture(ren, tp.tex, nullptr, &at);
            }
            const float tr_h = 6.0f * es * d;
            const SDL_FRect tr{bar_pt.x * d, (bar_pt.y + (bar_pt.h - 6.0f * es) * 0.5f) * d, bar_pt.w * d, tr_h};
            fill(tr, tr_h * 0.5f, enabled_s ? SDL_FColor{0.92f, 0.93f, 0.95f, 0.92f} : SDL_FColor{0.35f, 0.36f, 0.40f, 0.55f});
            const float fill_w = std::max(tr_h, tr.w * std::clamp(frac, 0.0f, 1.0f));
            const SDL_FRect fl{tr.x, tr.y, fill_w, tr_h};
            fill(fl, tr_h * 0.5f, enabled_s ? SDL_FColor{56.0f / 255.0f, 189.0f / 255.0f, 248.0f / 255.0f, 1.0f}
                                            : SDL_FColor{0.40f, 0.42f, 0.46f, 0.65f});
            const float kr = 9.0f * es * d;
            const SDL_FRect kn{tr.x + tr.w * std::clamp(frac, 0.0f, 1.0f) - kr, tr.y + tr_h * 0.5f - kr, kr * 2.0f, kr * 2.0f};
            fill(kn, kr, enabled_s ? SDL_FColor{0.39f, 0.41f, 0.46f, 1.0f} : SDL_FColor{0.30f, 0.31f, 0.35f, 0.90f});
            stroke(kn, kr, std::max(1.2f, 1.6f * es * d), {1.0f, 1.0f, 1.0f, enabled_s ? 0.95f : 0.45f});
        };

        const float bar_w = pw - 36.0f * es;
        ed_size_bar = {px0 + 18.0f * es, py0 + 68.0f * es, bar_w, 16.0f * es};
        ed_op_bar = {px0 + 18.0f * es, py0 + 114.0f * es, bar_w, 16.0f * es};

        const bool has_sel = (selected_slot >= 0 && selected_slot < 13);
        const int cur_sz = has_sel ? std::clamp(g_settings.touch_size[selected_slot], 60, 160) : 100;
        char sz_pct[16], op_pct[16];
        snprintf(sz_pct, sizeof sz_pct, "%d%%", cur_sz);
        snprintf(op_pct, sizeof op_pct, "%d%%", g_settings.touch_opacity);
        draw_range(ed_size_bar, (cur_sz - 60.0f) / 100.0f, has_sel, "Tamanho: ", slot_name(selected_slot), sz_pct);
        draw_range(ed_op_bar, (g_settings.touch_opacity - 20.0f) / 80.0f, true, "Opacidade global", nullptr, op_pct);

        // Subtle divider above footer buttons
        SDL_SetRenderDrawColorFloat(ren, 1.0f, 1.0f, 1.0f, 0.12f);
        SDL_RenderLine(ren, (px0 + 18.0f * es) * d, (py0 + 138.0f * es) * d, (px0 + pw - 18.0f * es) * d, (py0 + 138.0f * es) * d);

        // Footer buttons: Restaurar Padrão (dark) & Salvar (white)
        const float btn_gap = 10.0f * es;
        const float btn_w = (pw - 36.0f * es - btn_gap) * 0.5f, btn_h = 36.0f * es;
        ed_reset_btn = {px0 + 18.0f * es, py0 + 148.0f * es, btn_w, btn_h};
        ed_done_btn = {px0 + 18.0f * es + btn_w + btn_gap, py0 + 148.0f * es, btn_w, btn_h};

        auto draw_action_btn = [&](const SDL_FRect &b_pt, SDL_FColor bg, SDL_FColor fg, const char *txt) {
            const SDL_FRect br{b_pt.x * d, b_pt.y * d, b_pt.w * d, b_pt.h * d};
            fill(br, 10.0f * es * d, bg);
            const text::Texture &t = label(txt, std::round(12.5f * es * d));
            if (t.tex) {
                SDL_SetTextureColorMod(t.tex, (Uint8)std::lround(fg.r * 255.0f), (Uint8)std::lround(fg.g * 255.0f),
                                       (Uint8)std::lround(fg.b * 255.0f));
                const SDL_FRect at{std::round(br.x + (br.w - t.w) * 0.5f), std::round(br.y + (br.h - t.h) * 0.5f),
                                   (float)t.w, (float)t.h};
                SDL_RenderTexture(ren, t.tex, nullptr, &at);
                SDL_SetTextureColorMod(t.tex, 255, 255, 255);
            }
        };
        draw_action_btn(ed_reset_btn, {0.16f, 0.165f, 0.19f, 1.0f}, {0.94f, 0.94f, 0.96f, 1.0f}, "Restaurar Padrão");
        draw_action_btn(ed_done_btn, {0.96f, 0.96f, 0.97f, 1.0f}, {0.04f, 0.04f, 0.05f, 1.0f}, "Salvar");
    }
    SDL_SetRenderLogicalPresentation(ren, lw, lh, mode);
}

}  // namespace touch

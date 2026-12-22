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
float wf_scale;                // Windroid reference scaleFactor (min(sw/2400, sh/1080))
bool wf_landscape;             // true when using Windroid landscape overlay style
int laid_w, laid_h;          // the window size the controls were laid out for
SDL_Rect laid_safe;
bool laid_swap, swap_shown, hidden, menu_tapped, swap_tapped;
int laid_touch_scale = -1;
bool edit_mode;
int drag_slot = -1;            // 0..12 in g_settings.touch_pos, or 100 = size slider, 101 = opacity slider
SDL_FingerID drag_finger = 0;
float drag_ox, drag_oy;
float guide_x = -1.0f, guide_y = -1.0f;  // active magnetic alignment guides while dragging in edit_mode
SDL_FRect ed_size_bar, ed_op_bar, ed_done_btn, ed_reset_btn;  // editor panel controls in points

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
    float hw = 12.0f, hh = 12.0f;
    if (slot == 12) {
        hw = hh = std::max(12.0f, dpad_r * 0.85f);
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
    for (int slot = 0; slot < 13; slot++) {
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
        circle(BUTTON, BTN_A, "A", rx + u, cy, u);
        circle(BUTTON, BTN_B, "B", rx, cy + u, u);
        circle(BUTTON, BTN_X, "X", rx, cy - u, u);
        circle(BUTTON, BTN_Y, "Y", rx - u, cy, u);
    } else {
        // Exact WindroidVirtualControllerView layout on 2400x1080 reference canvas
        // (from RECOMP-ZELDA-3DS-ANDROID/ports/android/controls/.../WindroidVirtualControllerView.java)
        wf_landscape = true;
        constexpr float BW = 2400.0f, BH = 1080.0f;
        const float scx = sw / BW, scy = sh / BH;
        const float sf = std::min(scx, scy) * ts;
        wf_scale = sf;
        auto wx = [&](float x) { return sx + x * scx; };
        auto wy = [&](float y) { return sy + y * scy; };

        area = {sx, sy, sw, sh};

        // Triggers: LT (ZL) above LB (L) on left; RT (ZR) above RB (R) on right
        const float trig_w = 260.0f * sf, trig_h = 130.0f * sf;
        pill(BTN_ZL, "ZL", wx(280.0f), wy(140.0f), trig_w, trig_h);
        pill(BTN_L, "L", wx(280.0f), wy(300.0f), trig_w, trig_h);
        pill(BTN_ZR, "ZR", wx(2065.0f), wy(140.0f), trig_w, trig_h);
        pill(BTN_R, "R", wx(2065.0f), wy(300.0f), trig_w, trig_h);

        // Left analog (Circle Pad) @ (280, 840), baseRadius = 275 (outer diameter)
        pad_x = wx(280.0f);
        pad_y = wy(840.0f);
        pad_r = 137.5f * sf;
        circle(PAD, 0, nullptr, pad_x, pad_y, 2.0f * pad_r);

        // Right analog (C-Stick / Free Camera) @ (1750, 480), baseRadius = 275 (outer diameter)
        pad2_x = wx(1750.0f);
        pad2_y = wy(480.0f);
        pad2_r = 137.5f * sf;
        circle(PAD2, 0, nullptr, pad2_x, pad2_y, 2.0f * pad2_r);

        // D-Pad @ (640, 480), baseRadius = 200 (exact Windroid pentagon arrow hitboxes)
        dpad_x = wx(640.0f);
        dpad_y = wy(480.0f);
        dpad_r = 200.0f * sf;
        const float d_off = 20.0f * sf + dpad_r * 0.5f;
        const float d_hit = dpad_r * 0.55f;
        circle(BUTTON, BTN_UP, nullptr, dpad_x, dpad_y - d_off, d_hit);
        circle(BUTTON, BTN_DOWN, nullptr, dpad_x, dpad_y + d_off, d_hit);
        circle(BUTTON, BTN_LEFT, nullptr, dpad_x - d_off, dpad_y, d_hit);
        circle(BUTTON, BTN_RIGHT, nullptr, dpad_x + d_off, dpad_y, d_hit);

        // Right face buttons: X (2065,560) | Y (1925,735) | B (2205,735) | A (2065,910), baseRadius = 180
        const float fd = 180.0f * sf;
        circle(BUTTON, BTN_X, "X", wx(2065.0f), wy(560.0f), fd);
        circle(BUTTON, BTN_Y, "Y", wx(1925.0f), wy(735.0f), fd);
        circle(BUTTON, BTN_B, "B", wx(2205.0f), wy(735.0f), fd);
        circle(BUTTON, BTN_A, "A", wx(2065.0f), wy(910.0f), fd);

        // SELECT (1120, 980) & START (1330, 980), baseRadius = 130 (circles with vector icons)
        const float sd = 130.0f * sf;
        circle(BUTTON, BTN_SELECT, nullptr, wx(1120.0f), wy(980.0f), sd);
        circle(BUTTON, BTN_START, nullptr, wx(1330.0f), wy(980.0f), sd);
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

void draw_windroid_dpad(float d, uint32_t held, float sf, float opa) {
    const float px = dpad_x * d, py = dpad_y * d;
    const float dr = dpad_r * d, off = 20.0f * sf * d, r4 = dr * 0.25f, r2 = dr * 0.5f;
    const float sw = std::max(1.5f, 16.0f * sf * d);
    const SDL_FColor edge{1, 1, 1, (220.0f / 255.0f) * opa}, lit{1, 1, 1, (240.0f / 255.0f) * opa};
    auto draw_arrow = [&](uint32_t bit, const std::vector<SDL_FPoint> &pts) {
        const bool on = (held & bit) != 0;
        if (on) fill_poly(pts, lit);
        stroke_poly(pts, sw, on ? lit : edge, true);
    };
    // Exact Windroid-emu D-Pad vector glyphs pointing toward the center
    draw_arrow(BTN_LEFT, {{px - off, py},
                          {px - off - r4, py - r4},
                          {px - off - r4 - r2, py - r4},
                          {px - off - r4 - r2, py - r4 + r2},
                          {px - off - r4, py - r4 + r2}});
    draw_arrow(BTN_RIGHT, {{px + off, py},
                           {px + off + r4, py - r4},
                           {px + off + r4 + r2, py - r4},
                           {px + off + r4 + r2, py - r4 + r2},
                           {px + off + r4, py - r4 + r2}});
    draw_arrow(BTN_UP, {{px, py - off},
                        {px - r4, py - off - r4},
                        {px - r4, py - off - r4 - r2},
                        {px - r4 + r2, py - off - r4 - r2},
                        {px - r4 + r2, py - off - r4}});
    draw_arrow(BTN_DOWN, {{px, py + off},
                          {px - r4, py + off + r4},
                          {px - r4, py + off + r4 + r2},
                          {px - r4 + r2, py + off + r4 + r2},
                          {px - r4 + r2, py + off + r4}});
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
    g_settings.touch_opacity = 85;
    g_settings.touch_custom = false;
    memset(g_settings.touch_pos, 0, sizeof g_settings.touch_pos);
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
                g_settings.touch_scale = (int)std::lround(50.0f + t * 130.0f);
                laid_touch_scale = -1;
            } else {
                g_settings.touch_opacity = (int)std::lround(15.0f + t * 85.0f);
            }
        };
        if (ev.type == SDL_EVENT_FINGER_DOWN) {
            if (in(ed_done_btn)) { set_editing(false); return true; }
            if (in(ed_reset_btn)) { reset_layout(); return true; }
            // Expand vertical touch target slightly on seekbars for easy dragging
            SDL_FRect sb{ed_size_bar.x - 10, ed_size_bar.y - 12, ed_size_bar.w + 20, ed_size_bar.h + 24};
            SDL_FRect ob{ed_op_bar.x - 10, ed_op_bar.y - 12, ed_op_bar.w + 20, ed_op_bar.h + 24};
            if (in(sb)) { drag_slot = 100; drag_finger = id; apply_slider(100, x); return true; }
            if (in(ob)) { drag_slot = 101; drag_finger = id; apply_slider(101, x); return true; }
            // Hit-test D-Pad cluster first when in Windroid landscape
            if (wf_landscape && std::hypot(x - dpad_x, y - dpad_y) <= dpad_r * 0.9f) {
                drag_slot = 12;
                drag_finger = id;
                drag_ox = dpad_x - x;
                drag_oy = dpad_y - y;
                return true;
            }
            const int ci = hit(x, y);
            if (ci >= 0) {
                const int slot = control_slot(controls[ci]);
                if (slot >= 0) {
                    drag_slot = slot;
                    drag_finger = id;
                    if (slot == 12) {
                        drag_ox = dpad_x - x;
                        drag_oy = dpad_y - y;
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
                    const int os = control_slot(o);
                    if (os < 0 || os == drag_slot) continue;
                    const float ox = (os == 12) ? dpad_x : (o.r.x + o.r.w * 0.5f);
                    const float oy = (os == 12) ? dpad_y : (o.r.y + o.r.h * 0.5f);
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
    const float line = wf_landscape ? std::max(1.5f, 16.0f * sf * d) : std::max(1.0f, 0.045f * u);
    uint32_t held = 0;
    const Finger *pad_finger = nullptr, *pad2_finger = nullptr;
    for (const auto &[id, f] : fingers) {
        if (f.kind == BUTTON) held |= f.bits;
        if (f.kind == PAD) pad_finger = &f;
        if (f.kind == PAD2) pad2_finger = &f;
    }
    const SDL_FColor edge = wf_landscape ? SDL_FColor{1, 1, 1, (220.0f / 255.0f) * opa} : SDL_FColor{1, 1, 1, 0.42f * opa};
    const SDL_FColor face = wf_landscape ? SDL_FColor{1, 1, 1, 0.0f} : SDL_FColor{1, 1, 1, 0.1f * opa};
    const SDL_FColor lit = wf_landscape ? SDL_FColor{1, 1, 1, (240.0f / 255.0f) * opa} : SDL_FColor{1, 1, 1, 0.42f * opa};
    const SDL_FColor stick_fill = wf_landscape ? SDL_FColor{1, 1, 1, (130.0f / 255.0f) * opa} : SDL_FColor{1, 1, 1, 0.22f * opa};
    for (const Control &c : controls) {
        if (wf_landscape && c.kind == BUTTON && (c.bit == BTN_UP || c.bit == BTN_DOWN || c.bit == BTN_LEFT || c.bit == BTN_RIGHT))
            continue;  // drawn as Windroid vector D-Pad below
        const SDL_FRect r{c.r.x * d, c.r.y * d, c.r.w * d, c.r.h * d};
        const float rad = c.round ? r.w / 2 : (wf_landscape ? std::min(r.h / 2, 32.0f * sf * d) : r.h / 2);
        if (c.kind == PAD || c.kind == PAD2) {  // the base, and the knob where the finger holds it
            const bool right = c.kind == PAD2;
            const Finger *pf = right ? pad2_finger : pad_finger;
            const float stick_line = wf_landscape ? std::max(1.5f, (right ? 14.0f : 16.0f) * sf * d) : line;
            if (!wf_landscape) fill(r, rad, {1, 1, 1, 0.06f});
            stroke(r, rad, stick_line, edge);
            float vx = 0, vy = 0;
            if (pf) {
                if (right) pad_vector_at(*pf, pad2_x, pad2_y, pad2_r, vx, vy);
                else pad_vector(*pf, vx, vy);
            }
            const float kr = wf_landscape ? (r.w * 0.5f) * 0.44f : (right ? 0.36f : 0.55f) * u;
            const float travel = wf_landscape ? (r.w * 0.5f) * 0.65f : r.w / 2 - kr;
            const SDL_FRect k{r.x + r.w / 2 + vx * travel - kr, r.y + r.h / 2 + vy * travel - kr, 2 * kr, 2 * kr};
            const SDL_FColor kf = pf ? SDL_FColor{1, 1, 1, (right ? 210.0f / 255.0f : 230.0f / 255.0f) * opa} : stick_fill;
            fill(k, kr, kf);
            stroke(k, kr, stick_line, pf ? SDL_FColor{1, 1, 1, (right ? 240.0f / 255.0f : 1.0f) * opa} : edge);
            if (!wf_landscape && right && c.label) {
                const text::Texture &t = label(c.label, std::round(0.32f * u));
                const float ta = 0.85f * opa;
                const Uint8 ch = (Uint8)std::lround(255.0f * ta);
                SDL_SetTextureColorMod(t.tex, ch, ch, ch);
                SDL_SetTextureAlphaModFloat(t.tex, ta);
                const float kmx = k.x + k.w / 2, kmy = k.y + k.h / 2;
                const SDL_FRect at{std::round(kmx - t.w / 2.0f), std::round(kmy - t.h / 2.0f), (float)t.w, (float)t.h};
                SDL_RenderTexture(ren, t.tex, nullptr, &at);
                SDL_SetTextureColorMod(t.tex, 255, 255, 255);
                SDL_SetTextureAlphaModFloat(t.tex, 1.0f);
            }
            continue;
        }
        const bool on = (c.kind == BUTTON && (held & c.bit)) ||
                        std::any_of(fingers.begin(), fingers.end(), [&](const auto &f) {
                            return f.second.kind == c.kind && (c.kind == MENU || c.kind == SWAP);
                        });
        const bool is_menu = wf_landscape && c.kind == MENU;
        if (is_menu) {
            fill(r, rad, {20.0f / 255.0f, 16.0f / 255.0f, 5.0f / 255.0f, on ? 0.9f : 0.7f});
            stroke(r, rad, std::max(1.2f, 5.0f * sf * d), {1.0f, 215.0f / 255.0f, 0.0f, 0.9f});
        } else {
            if (on || !wf_landscape) fill(r, rad, on ? lit : face);
            stroke(r, rad, line, on ? lit : edge);
        }
        const float mx = r.x + r.w / 2, my = r.y + r.h / 2;
        const SDL_FColor fg = (wf_landscape && on && !is_menu)
                                  ? SDL_FColor{0, 0, 0, opa}
                                  : SDL_FColor{1, 1, 1, (wf_landscape ? 220.0f / 255.0f : 0.8f) * opa};
        if (c.kind == MENU) {  // three bars
            const SDL_FColor mc = is_menu ? SDL_FColor{1.0f, 215.0f / 255.0f, 0.0f, 0.95f * opa} : fg;
            const float bt = is_menu ? std::max(1.2f, 5.0f * sf * d) : 2 * line;
            for (int i = -1; i <= 1; i++) {
                const SDL_FRect bar{mx - r.w * 0.24f, my + i * r.h * 0.17f - bt * 0.5f, r.w * 0.48f, bt};
                fill(bar, bt * 0.5f, mc);
            }
        } else if (c.kind == SWAP) {  // two screens, one over the other
            const float sw_line = wf_landscape ? std::max(1.2f, 5.0f * sf * d) : line;
            const float w = r.w * 0.42f, h = r.h * 0.26f;
            stroke({mx - w / 2, my - h - r.h * 0.03f, w, h}, sw_line, sw_line, fg);
            stroke({mx - w * 0.4f, my + r.h * 0.03f, w * 0.8f, h}, sw_line, sw_line, fg);
        } else if (wf_landscape && c.kind == BUTTON && c.bit == BTN_START) {
            // Exact Windroid START icon: three horizontal bars
            const float w3 = r.w / 3.0f, h8 = r.w / 8.0f, bt = std::max(1.5f, 12.0f * sf * d);
            for (int i = -1; i <= 1; i++)
                draw_seg({mx - w3, my + i * h8}, {mx + w3, my + i * h8}, bt, fg);
        } else if (wf_landscape && c.kind == BUTTON && c.bit == BTN_SELECT) {
            // Exact Windroid SELECT icon: two overlapping squares
            const float s4 = r.w * 0.25f, k = sf * d, bt = std::max(1.5f, 12.0f * sf * d);
            const float x0 = mx - s4 + 4.0f * d, y0 = my - s4;
            stroke_poly({{x0, y0 + 40.0f * k}, {x0, y0}, {x0 + 40.0f * k, y0}, {x0 + 40.0f * k, y0 + 20.0f * k}}, bt, fg, false);
            const float qx = mx - s4 + 20.0f * k, qy = my - s4 + 30.0f * k;
            stroke_poly({{qx, qy}, {qx + 40.0f * k, qy}, {qx + 40.0f * k, qy + 40.0f * k}, {qx, qy + 40.0f * k}}, bt, fg, true);
        } else if (c.label) {
            const float px = wf_landscape ? (c.round ? r.w * 0.42f : r.h * 0.56f)
                                          : (!c.round ? (c.label[1] ? 0.26f : 0.42f) * u : 0.46f * u);
            const text::Texture &t = label(c.label, std::round(px));
            const float ta = (wf_landscape ? (on ? 1.0f : 220.0f / 255.0f) : 0.85f) * opa;
            const Uint8 ch = (wf_landscape && on) ? 0 : (Uint8)std::lround(255.0f * ta);
            SDL_SetTextureColorMod(t.tex, ch, ch, ch);
            SDL_SetTextureAlphaModFloat(t.tex, ta);
            const SDL_FRect at{std::round(mx - t.w / 2.0f), std::round(my - t.h / 2.0f), (float)t.w, (float)t.h};
            SDL_RenderTexture(ren, t.tex, nullptr, &at);
            SDL_SetTextureColorMod(t.tex, 255, 255, 255);
            SDL_SetTextureAlphaModFloat(t.tex, 1.0f);
        }
    }
    if (wf_landscape) draw_windroid_dpad(d, held, sf, opa);
    if (edit_mode) {
        // Subtle alignment grid over the game screen so Windroid controls are easy to line up
        const float gx0 = laid_safe.x * d, gy0 = laid_safe.y * d, gw = laid_safe.w * d, gh = laid_safe.h * d;
        const SDL_FColor grid_col{0.22f, 0.74f, 0.97f, 0.20f}, center_col{0.22f, 0.74f, 0.97f, 0.45f};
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
        const SDL_FColor hl{1.0f, 0.84f, 0.0f, 0.85f}, hl_fill{1.0f, 0.84f, 0.0f, 0.12f};
        for (const Control &c : controls) {
            const int slot = control_slot(c);
            if (slot < 0 || (wf_landscape && slot == 12)) continue;
            const SDL_FRect r{c.r.x * d, c.r.y * d, c.r.w * d, c.r.h * d};
            const float rad = c.round ? r.w * 0.5f : std::min(r.h * 0.5f, 32.0f * sf * d);
            fill(r, rad, hl_fill);
            stroke(r, rad, std::max(1.5f, 2.2f * d), hl);
        }
        if (wf_landscape) {
            const float dr = dpad_r * 0.82f;
            const SDL_FRect r{(dpad_x - dr) * d, (dpad_y - dr) * d, dr * 2.0f * d, dr * 2.0f * d};
            fill(r, dr * d, hl_fill);
            stroke(r, dr * d, std::max(1.5f, 2.2f * d), hl);
        }
        // Compact editor panel with two seekbars (Size & Opacity) + Reset / Done
        const float sx = laid_safe.x, sy = laid_safe.y, sw = laid_safe.w;
        const float pw = std::min(sw - 32.0f, 360.0f), ph = 112.0f;
        const float px0 = sx + (sw - pw) * 0.5f, py0 = sy + 10.0f;
        const SDL_FRect panel{px0 * d, py0 * d, pw * d, ph * d};
        fill(panel, 10.0f * d, {0.06f, 0.06f, 0.08f, 0.90f});
        stroke(panel, 10.0f * d, std::max(1.2f, 1.8f * d), hl);

        auto draw_seekbar = [&](const SDL_FRect &bar_pt, float frac, const char *txt) {
            const text::Texture &tl = label(txt, std::round(11.0f * d));
            if (tl.tex) {
                const SDL_FRect at{std::round(bar_pt.x * d), std::round((bar_pt.y - 16.0f) * d), (float)tl.w, (float)tl.h};
                SDL_RenderTexture(ren, tl.tex, nullptr, &at);
            }
            const SDL_FRect tr{bar_pt.x * d, bar_pt.y * d, bar_pt.w * d, bar_pt.h * d};
            fill(tr, tr.h * 0.5f, {0.25f, 0.26f, 0.30f, 0.95f});
            const SDL_FRect fl{tr.x, tr.y, std::max(tr.h, tr.w * frac), tr.h};
            fill(fl, tr.h * 0.5f, {1.0f, 0.84f, 0.0f, 0.95f});
            const float kr = 9.0f * d;
            const SDL_FRect kn{tr.x + tr.w * frac - kr, tr.y + tr.h * 0.5f - kr, kr * 2.0f, kr * 2.0f};
            fill(kn, kr, {1, 1, 1, 1});
            stroke(kn, kr, std::max(1.2f, 1.6f * d), hl);
        };

        const float bar_w = pw - 118.0f, bar_h = 16.0f;
        ed_size_bar = {px0 + 16.0f, py0 + 28.0f, bar_w, bar_h};
        ed_op_bar = {px0 + 16.0f, py0 + 76.0f, bar_w, bar_h};
        char s_txt[32], o_txt[32];
        snprintf(s_txt, sizeof s_txt, "Size: %d%%", g_settings.touch_scale);
        snprintf(o_txt, sizeof o_txt, "Opacity: %d%%", g_settings.touch_opacity);
        draw_seekbar(ed_size_bar, (g_settings.touch_scale - 50.0f) / 130.0f, s_txt);
        draw_seekbar(ed_op_bar, (g_settings.touch_opacity - 15.0f) / 85.0f, o_txt);

        ed_reset_btn = {px0 + pw - 90.0f, py0 + 16.0f, 76.0f, 34.0f};
        ed_done_btn = {px0 + pw - 90.0f, py0 + 60.0f, 76.0f, 34.0f};
        auto draw_btn = [&](const SDL_FRect &b_pt, SDL_FColor bg, const char *txt) {
            const SDL_FRect br{b_pt.x * d, b_pt.y * d, b_pt.w * d, b_pt.h * d};
            fill(br, br.h * 0.5f, bg);
            stroke(br, br.h * 0.5f, std::max(1.2f, 1.6f * d), hl);
            const text::Texture &t = label(txt, std::round(13.0f * d));
            if (t.tex) {
                const SDL_FRect at{std::round(br.x + (br.w - t.w) * 0.5f), std::round(br.y + (br.h - t.h) * 0.5f), (float)t.w, (float)t.h};
                SDL_RenderTexture(ren, t.tex, nullptr, &at);
            }
        };
        draw_btn(ed_reset_btn, {0.22f, 0.22f, 0.26f, 0.94f}, "Reset");
        draw_btn(ed_done_btn, {0.18f, 0.62f, 0.28f, 0.96f}, "Done");
    }
    SDL_SetRenderLogicalPresentation(ren, lw, lh, mode);
}

}  // namespace touch

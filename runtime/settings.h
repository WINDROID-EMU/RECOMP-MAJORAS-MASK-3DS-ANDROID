// Per-game user settings (<save dir>/<title id>/settings.ini), changed from the in-game menu (runtime/menu.mm).
// Environment variables given at launch (GPU_MSAA, GPU_ANISO, ...) take precedence over the file.
#pragma once
#include <atomic>
#include <string>
#include <vector>

#include "platform.h"

#include "rt.h"

enum FogColorMode : int {
    FOG_COLOR_GAME = 0,  // use the game's FOG_COLOR register
    FOG_COLOR_WHITE,
    FOG_COLOR_GRAY,
    FOG_COLOR_BLACK,
    FOG_COLOR_BLUE,
    FOG_COLOR_DUSK,
    FOG_COLOR_CUSTOM,    // use fog_r / fog_g / fog_b
    FOG_COLOR_COUNT,
};

struct Settings {
    int scale = 0;          // internal resolution: 0 auto (from the window), 1-4
#if defined(__ANDROID__)
    int msaa = 1;           // TBDR mobile GPUs: MSAA resolves and anisotropy cost bandwidth
    int aniso = 1;
#else
    int msaa = 4;           // samples per pixel: 1 (off), 2, 4, 8 (applies at launch)
    int aniso = 16;         // max anisotropy: 1 (off), 2, 4, 8, 16 (applies at launch)
#endif
    int gpu_perf = 0;       // fragment-pipeline shortcuts: 0 off, 1 no fog/lighting/alpha test, 2 no textures,
                            // 3 no blending (see runtime/gpu/perf.cpp; takes effect on the next draw)
#if TARGET_OS_IOS || defined(__ANDROID__)
    int layout = 6;  // the layout table in frontend.cpp (0 stacked, 1 top screen only, ... 6 touch)
#else
    int layout = 0;  // the layout table in frontend.cpp (0 stacked, 1 top screen only, ... 6 touch)
#endif
    bool fullscreen = false;
    bool split = false;        // separate windows: the top screen in the main one, the bottom screen in a second
    bool fullscreen2 = false;  // the bottom screen's window
    int geom[4] = {}, geom2[4] = {};  // window positions and sizes (x, y, w, h; w 0: not saved yet)
    int speed = 100;        // game speed in percent of the 3DS's (VBlank and audio clocks)
    bool unlock_fps = false; // MM3D: experimental 60 FPS unlock (off by default; can race queue f_001dd0d4)
    int volume = 100;       // percent
    u32 cheats = 0;         // MM3D cheats, one bit each (cheats.h)
    bool show_fps = false;  // frame rate counter in the corner
    int aim_speed = 100;    // percent: aiming with the right stick and the mouse (games with an "aim" profile)
    s64 clock_offset = 0;   // seconds added to the Mac's clock for the 3DS clock
    bool auto_backup = true;  // copy the save into backups/ at each launch (the last 5 are kept)
    bool forgive_unsaved = true;  // clear the profile's "unsaved" marks at launch (no scolding after a crash)
    // single-screen layouts
#if TARGET_OS_IOS || defined(__ANDROID__)
    int pip = 0;              // off by default on mobile: clean single-screen play (use SWAP to open the bottom screen)
    bool fill_screen = true;  // stretch top screen edge-to-edge (no black side borders)
#else
    int pip = 1;              // the other screen in a corner: 0 off, 1 while it changes, 2 always
    bool fill_screen = false;
#endif
    int pip_corner = 0;       // 0 top right, 1 top left, 2 bottom right, 3 bottom left
    int pip_x = -1, pip_y = -1;  // where it was dragged: its top left in thousandths of the window (-1: the corner)
    int pip_size = 38;        // its height in percent of the window's
    bool auto_focus = true;   // the game's profile picks the screen (e.g. the bottom one on world maps)
    int hud = 1;              // the profile's HUD over the top screen: 0 off, 1 when the bottom screen is hidden, 2 always
    int tex_filter = 0;       // texture upscaling (gpu::texture_filter_name)
    std::string tex_pack;     // custom texture pack folder name under <save base>/textures/ (empty: off)
    bool stack_items = true;   // stacks in the pockets, for games whose profile has them (runtime/stacks.cpp)
    bool free_camera = true;       // the right stick turns the camera, for games whose profile has it (freecam.cpp)
    bool camera_invert_y = false;  // ...pushed up, it looks down
    int fov = 100;                 // field of view scale in percent (70..200; 100 = game default)
    // virtual touch controls customization
    int touch_scale = 100;         // percent (50..180)
    int touch_opacity = 78;        // percent (20..100)
    bool touch_custom = false;     // true when any control was dragged in the editor
    int touch_pos[13][2] = {};     // normalized (0..1000) centers: A,B,X,Y,L,ZL,R,ZR,START,SELECT,PAD,PAD2,DPAD
    int touch_size[13] = {100, 100, 100, 100, 100, 100, 100, 100, 100, 100, 100, 100, 100};  // percent (60..160)
    // top-screen HUD customization (MM3D)
    int hud_scale = 100;           // percent (50..180)
    int hud_opacity = 100;         // percent (15..100)
    bool hud_map = true;           // show cropped bottom-screen map on top screen
    bool hud_custom = false;       // true when any HUD element was dragged in the editor
    int hud_pos[7][2] = {};        // normalized (0..1000) anchors: hearts, magic, rupees, dpad, map, clock, slots
    int language = 0;              // MM3D language: 0 EN, 1 PT-BR, 2 FR, 3 DE, 4 IT, 5 ES
    std::string language_pack;     // path to a translated dir or gmsg (empty: auto)
    bool widescreen = true;        // true 3D widescreen when fill_screen is enabled (16:9 / 20:9 without stretching UI)
    int post_fx = 1;               // 0 off, 1 CAS sharpening, 2 CAS + OLED vibrance/contrast
    bool smooth_alpha = true;      // MSAA alpha-to-coverage for alpha-tested 3D geometry
    // shared GPU draw-state overrides (MM3D / fog + fragment lighting)
    int fog_density = 100;         // percent (0..300): scales the fog LUT; 0 disables fog
    int fog_color_mode = FOG_COLOR_GAME;  // FogColorMode
    int fog_r = 255, fog_g = 255, fog_b = 255;  // custom fog color (0..255 each)
    int light_brightness = 100;    // percent (50..200): direct (diffuse + specular) light multiplier
    int light_ambient = 100;       // percent (0..300): ambient light multiplier
    // experimental MM3D time-of-day override (writes CommonData through the guest memory)
    bool time_override = false;
    int time_of_day = 12 * 60;     // minutes since midnight (0..1439)
};

extern Settings g_settings;
extern std::atomic<float> g_widescreen_x_scale;
extern std::atomic<u32> g_graphics_revision;  // incremented when draw-state overrides change

void settings_load();  // also exports the launch-time settings to the GPU backend's environment variables
void settings_save();

// Save management (the menu's Saves page): the game's save data is <save root>/savedata and extdata/.
struct SaveBackup {
    std::string name, path;  // name: "2026-10-27 19.42.03" (+ " auto" / " before restore" / " before delete")
    u64 bytes;
};
std::vector<SaveBackup> save_backups();  // newest first
bool save_exists();
std::string save_summary();               // "18 KB, written 27 Oct 19:04" or "no save yet"
bool save_backup_now(const std::string &suffix = "");
bool save_restore(const SaveBackup &b);   // backs up the current save first; the game must be restarted
bool save_delete_current();               // backs it up first; the game must be restarted
bool save_delete_backup(const SaveBackup &b);
void save_auto_backup();                  // at launch, if enabled
void save_forgive_unsaved();              // at launch, if enabled: clears the profile's "unsaved" marks

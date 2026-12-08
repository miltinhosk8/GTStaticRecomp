#include <cmath>
#include <cstdlib>
// SDL2 frontend: window/video, audio, input, pacing, and startup.
#include <SDL.h>
#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#include "pgxp.h"
#include "psx.h"
#include "recomp.h"
#include "third_party/stb_image.h"
#include "state.h"

// screens.cpp: whole still screens replaced by high-quality pictures
bool screens_draw(SDL_Renderer* r, int ww, int wh);
std::string screens_capture(const char* tag);
void screens_reload();
void screens_renderer_reset();
float screens_take_hold();
static std::string after_shot_msg;  // notice to show once the window picture is saved
static std::string view_shot_path;  // PrintScreen: also save the picture as shown in the window
// Delete (translation): tela/NN_frame/ with the window picture and every 2D texture of this screen
// (buttons, titles, texts in pictures) to translate. GT_TELA_AT="f1,f2,..." does it at those frames
// (testing, with --keys).
static void tela_capture_now();

extern "C" FILE* g_trace_file;
extern "C" long long g_break_cycles;

namespace psx {

bool g_quit = false;
std::string g_data_dir = ".";
void bios_flush_cards();

static SDL_Window* window = nullptr;
static SDL_Renderer* renderer = nullptr;
static SDL_Texture* texture = nullptr;
static int tex_w = 0, tex_h = 0;
static SDL_AudioDeviceID audio_dev = 0;
// every connected controller is read and their inputs combined: devices SDL has a mapping
// for use the standard layout, others (e.g. vJoy, DirectInput pads without a mapping) a
// generic one
static std::vector<SDL_GameController*> gamepads;
static std::vector<SDL_Joystick*> joysticks;
static std::vector<uint32_t> frame(1024 * 512);
static uint64_t frame_counter = 0;
static double next_frame_time = 0;
static bool fast_forward = false;
static bool paused = false;
static uint64_t exit_after_frames = 0;
// Internal resolution chosen by the user (F10, --scale, gt.cfg). 480-line (interlaced) modes,
// such as Simulation Mode's menus, are rendered at half of it: the same output height as a
// 240-line mode at the full scale, for a quarter of the rendering work.
// 0 = automatic: the smallest whole multiple of 240 lines that covers the monitor's height.
static int user_scale = 4;
static bool want_gl = false;    // OpenGL renderer (Insert, gl= in gt.cfg)
// SDL driver that shows the finished picture in the window (F1 menu PRESENT, present= in gt.cfg):
// "auto", "direct3d" (D3D9), "direct3d11", "direct3d12" or "opengl"
static std::string present_driver = "auto";
static bool osd_on_cfg = false;  // performance overlay (Home), kept in gt.cfg
// VSYNC: frames are shown on the monitor's refresh and paced by it (60.00 Hz on a 60 Hz monitor
// instead of the PS1's 59.826: 0.3% faster, smooth, no tearing); vsync= in gt.cfg
static bool vsync_on = true;
static bool vsync_paced = false;  // the presentation really waits for the refresh (monitor ~60 Hz)
static bool start_fullscreen = true;  // open in full screen (F11 / Alt+Enter remembers; fullscreen= in gt.cfg)
// full-screen resolution (F1 menu SCREEN, screen=WxH in gt.cfg): 0 x 0 = the desktop's (borderless)
static int screen_w = 0, screen_h = 0;
static int state_slot = 1;      // save state slot (F2/F3)
static uint64_t save_at_frame = 0;  // --save-state-at N slot / --load-state slot (tests)
static int save_at_slot = 0, load_at_start = 0;
static uint64_t load_at_frame = 0;
static int load_at_slot = 0;
static int display_index = -1;  // monitor to open the window on (--display / display= in gt.cfg)

// ---- internal resolution -------------------------------------------------------------------------
// OpenGL: any whole multiple of the PS1's 240 lines up to 18x (720p = 3x, 1080p = 5x, 1440p = 6x,
// 4K = 9x, 5K = 12x, 8K = 18x); software: 1x, 2x or 4x.
static int max_scale() { return gpu_max_scale(); }
static int auto_scale() {
    int di = window ? SDL_GetWindowDisplayIndex(window) : display_index;
    SDL_DisplayMode m;
    int h = SDL_GetDesktopDisplayMode(di < 0 ? 0 : di, &m) == 0 ? m.h : 960;
    return (h + 239) / 240;
}
static int resolved_scale() {
    int s = std::clamp(user_scale <= 0 ? auto_scale() : user_scale, 1, max_scale());
    if (!gpu_gl()) {  // the software renderer needs a power of two
        int p = 1;
        while (p * 2 <= s) p *= 2;
        s = p;
    }
    return s;
}
// 480-line (interlaced) modes, such as Simulation Mode's menus, are rendered at half the scale:
// the same output height as a 240-line mode at the full scale, for a quarter of the work
static int effective_scale(const DisplayInfo& d) {
    int s = resolved_scale();
    return d.h > 256 ? std::max(1, (s + 1) / 2) : s;
}
// F10 / F1 menu cycle (0 = automatic)
static const int kScalesGL[] = {1, 2, 3, 4, 5, 6, 8, 9, 12, 18, 0};
static const int kScalesCPU[] = {1, 2, 4, 0};
static int next_scale(int dir, int from) {
    const int* list = gpu_gl() ? kScalesGL : kScalesCPU;
    int n = gpu_gl() ? (int)(sizeof kScalesGL / sizeof *kScalesGL) : (int)(sizeof kScalesCPU / sizeof *kScalesCPU);
    int cur = -1;
    for (int i = 0; i < n; i++)
        if (list[i] == from) cur = i;
    if (cur < 0)  // e.g. 8x saved, now on the software renderer: start from the nearest below
        for (int i = 0; i < n; i++)
            if (list[i] && list[i] <= from) cur = i;
    if (cur < 0) cur = 0;
    for (int k = 0; k < n; k++) {
        cur = (cur + (dir > 0 ? 1 : n - 1)) % n;
        if (list[cur] <= max_scale()) break;  // skip what this GPU cannot do
    }
    return list[cur];
}
static const char* scale_name(int s) {
    switch (s) {
    case 3: return "720P";
    case 5: return "1080P";
    case 6: return "1440P";
    case 9: return "4K";
    case 12: return "5K";
    case 18: return "8K";
    default: return nullptr;
    }
}
static int next_scale(int dir) { return next_scale(dir, user_scale); }
static void scale_label(char* b, size_t n) {
    int r = resolved_scale();
    const char* nm = scale_name(r);
    if (user_scale <= 0) snprintf(b, n, "AUTO %s(%dX)", nm ? (std::string(nm) + " ").c_str() : "", r);
    else if (nm) snprintf(b, n, "%s (%dX)", nm, r);
    else snprintf(b, n, "%dX", r);
}

// --keys "frame:button[+button]:duration,..." scripted input for automated tests
struct KeyEvent { uint64_t frame, until; uint16_t mask; };
static std::vector<KeyEvent> key_script;
static uint16_t button_bit(const std::string& n) {
    static const char* names[16] = {"select", "l3", "r3", "start", "up", "right", "down", "left",
                                    "l2", "r2", "l1", "r1", "triangle", "circle", "cross", "square"};
    for (int i = 0; i < 16; i++) if (n == names[i]) return (uint16_t)(1u << i);
    return 0;
}
static void parse_keys(const std::string& spec) {
    size_t pos = 0;
    while (pos < spec.size()) {
        size_t end = spec.find(',', pos);
        std::string item = spec.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
        pos = end == std::string::npos ? spec.size() : end + 1;
        size_t a = item.find(':'), b = item.rfind(':');
        if (a == std::string::npos) continue;
        KeyEvent e{};
        e.frame = strtoull(item.c_str(), nullptr, 10);
        std::string btns = item.substr(a + 1, (b > a ? b : item.size()) - a - 1);
        uint64_t dur = b > a ? strtoull(item.c_str() + b + 1, nullptr, 10) : 6;
        e.until = e.frame + (dur ? dur : 6);
        size_t p2 = 0;
        while (p2 <= btns.size()) {
            size_t q = btns.find('+', p2);
            e.mask |= button_bit(btns.substr(p2, q == std::string::npos ? std::string::npos : q - p2));
            if (q == std::string::npos) break;
            p2 = q + 1;
        }
        key_script.push_back(e);
    }
}
static uint64_t shot_frame = 0;
static uint64_t shot_every = 0;
static std::string shot_dir;
static std::string shot_path;

static int frame_w = 0, frame_h = 0;

static void save_screenshot(const std::string& path) {
    SDL_Surface* s = SDL_CreateRGBSurfaceWithFormatFrom(frame.data(), frame_w, frame_h, 32, frame_w * 4, SDL_PIXELFORMAT_ARGB8888);
    if (s) {
        SDL_SaveBMP(s, path.c_str());
        SDL_FreeSurface(s);
    }
}

// GT_GL_COMPARE=1: with the OpenGL renderer on, every screenshot also saves the software
// renderer's native (1x) picture of the same frame as <name>_cpu.bmp (testing)
static void save_native_screenshot(const std::string& path) {
    DisplayInfo d = gpu_display();
    if (d.rgb24) return;
    gpu_sync();
    std::vector<uint32_t> img((size_t)d.w * d.h);
    for (int y = 0; y < d.h; y++)
        for (int x = 0; x < d.w; x++) {
            uint16_t p = gpu_vram_native((d.x + x) & 1023, (d.y + y) & 511);
            uint32_t r = (p & 31) << 3, g = ((p >> 5) & 31) << 3, b = ((p >> 10) & 31) << 3;
            img[(size_t)y * d.w + x] = 0xFF000000u | ((r | r >> 5) << 16) | ((g | g >> 5) << 8) | (b | b >> 5);
        }
    SDL_Surface* s = SDL_CreateRGBSurfaceWithFormatFrom(img.data(), d.w, d.h, 32, d.w * 4, SDL_PIXELFORMAT_ARGB8888);
    if (s) {
        SDL_SaveBMP(s, path.c_str());
        SDL_FreeSurface(s);
    }
}

static double now_seconds() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

// size of the displayed picture (internal resolution; 24-bit video mode stays native)
static void display_size(int& w, int& h) {
    DisplayInfo d = gpu_display();
    int sc = d.rgb24 ? 1 : gpu_scale();
    w = d.w * sc;
    h = d.h * sc;
}

static void exit_menu_patch(uint32_t* dst, int pitch, int w, int h);

// displayed area -> ARGB rows at dst (pitch in pixels)
static void convert_display(uint32_t* dst, int pitch, int w, int h) {
    DisplayInfo d = gpu_display();
    if (!d.enabled) {
        for (int y = 0; y < h; y++) memset(dst + (size_t)y * pitch, 0, (size_t)w * 4);
        return;
    }
    if (!d.rgb24) {
        gpu_convert_display_out(dst, pitch, d.x, d.y, d.w, d.h, w, h);
        return;
    }
    gpu_sync();
    for (int y = 0; y < h; y++) {
        int vy = (d.y + y) & 511;
        auto byte = [&](int bx) {
            uint16_t p = gpu_vram_native((bx >> 1) & 1023, vy);
            return (uint8_t)(bx & 1 ? p >> 8 : p);
        };
        for (int x = 0; x < w; x++) {
            int bx = (d.x * 2 + x * 3) % 2048;
            uint8_t r = byte(bx), g = byte((bx + 1) % 2048), b = byte((bx + 2) % 2048);
            dst[(size_t)y * pitch + x] = 0xFF000000u | (r << 16) | (g << 8) | b;
        }
    }
    exit_menu_patch(dst, pitch, w, h);
}

// persistent user settings (gt.cfg next to the game)
static void load_settings() {
    FILE* f = fopen("gt.cfg", "r");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof line, f)) {
        int v;
        if (sscanf(line, "widescreen=%d", &v) == 1) set_widescreen(v != 0);
        if (sscanf(line, "scale=%d", &v) == 1) user_scale = v;
        if (sscanf(line, "pgxp=%d", &v) == 1) g_pgxp = v != 0;
        if (sscanf(line, "dither=%d", &v) == 1) gpu_set_dither(v != 0);
        if (sscanf(line, "display=%d", &v) == 1) display_index = v;
        if (sscanf(line, "gl=%d", &v) == 1) want_gl = v != 0;
        char name[32];
        if (sscanf(line, "present=%31s", name) == 1) present_driver = name;
        if (sscanf(line, "osd=%d", &v) == 1) osd_on_cfg = v != 0;
        if (sscanf(line, "vsync=%d", &v) == 1) vsync_on = v != 0;
        if (sscanf(line, "carshine=%d", &v) == 1) gpu_set_car_shine(v != 0);
        if (!strncmp(line, "idioma=en", 9)) cd_set_english(true);
        if (!strncmp(line, "idioma=pt", 9)) cd_set_english(false);
        if (sscanf(line, "fullscreen=%d", &v) == 1) start_fullscreen = v != 0;
        int sw, sh;
        if (sscanf(line, "screen=%dx%d", &sw, &sh) == 2) { screen_w = sw; screen_h = sh; }
        if (sscanf(line, "texfilter=%d", &v) == 1) gpu_set_texture_filter(v, gpu_texture_filter_sprites());
        if (sscanf(line, "texfilter_sprites=%d", &v) == 1) gpu_set_texture_filter(gpu_texture_filter(), v != 0);
        if (sscanf(line, "hudfix=%d", &v) == 1) gpu_set_hud_mode(v);
    }
    fclose(f);
}

static void save_settings() {
    FILE* f = fopen("gt.cfg", "w");
    if (!f) return;
    fprintf(f, "widescreen=%d\n", widescreen() ? 1 : 0);
    fprintf(f, "scale=%d\n", user_scale);
    fprintf(f, "pgxp=%d\n", g_pgxp ? 1 : 0);
    fprintf(f, "dither=%d\n", gpu_dither() ? 1 : 0);
    if (display_index >= 0) fprintf(f, "display=%d\n", display_index);
    fprintf(f, "gl=%d\n", want_gl ? 1 : 0);
    fprintf(f, "present=%s\n", present_driver.c_str());
    fprintf(f, "osd=%d\n", osd_on_cfg ? 1 : 0);
    fprintf(f, "vsync=%d\n", vsync_on ? 1 : 0);
    fprintf(f, "carshine=%d\n", gpu_car_shine() ? 1 : 0);
    fprintf(f, "idioma=%s\n", cd_english() ? "en" : "pt");
    fprintf(f, "fullscreen=%d\n", start_fullscreen ? 1 : 0);
    fprintf(f, "screen=%dx%d\n", screen_w, screen_h);
    fprintf(f, "texfilter=%d\n", gpu_texture_filter());
    fprintf(f, "texfilter_sprites=%d\n", gpu_texture_filter_sprites() ? 1 : 0);
    fprintf(f, "hudfix=%d\n", gpu_hud_mode());
    fclose(f);
}

static void update_pad() {
    const uint8_t* k = SDL_GetKeyboardState(nullptr);
    uint16_t b = 0xFFFF;
    auto press = [&](int bit) { b &= ~(1u << bit); };
    // keyboard
    if (k[SDL_SCANCODE_SPACE]) press(0);
    if (k[SDL_SCANCODE_RETURN]) press(3);
    if (k[SDL_SCANCODE_UP]) press(4);
    if (k[SDL_SCANCODE_RIGHT]) press(5);
    if (k[SDL_SCANCODE_DOWN]) press(6);
    if (k[SDL_SCANCODE_LEFT]) press(7);
    if (k[SDL_SCANCODE_LCTRL]) press(8);
    if (k[SDL_SCANCODE_RCTRL]) press(9);
    if (k[SDL_SCANCODE_LSHIFT]) press(10);
    if (k[SDL_SCANCODE_RSHIFT]) press(11);
    if (k[SDL_SCANCODE_Z]) press(12);
    if (k[SDL_SCANCODE_V]) press(13);
    if (k[SDL_SCANCODE_C]) press(14);
    if (k[SDL_SCANCODE_X]) press(15);
    if (k[SDL_SCANCODE_LEFTBRACKET]) press(1);
    if (k[SDL_SCANCODE_RIGHTBRACKET]) press(2);
    for (SDL_GameController* gamepad : gamepads) {
        auto btn = [&](SDL_GameControllerButton sb, int bit) { if (SDL_GameControllerGetButton(gamepad, sb)) press(bit); };
        btn(SDL_CONTROLLER_BUTTON_BACK, 0);
        btn(SDL_CONTROLLER_BUTTON_LEFTSTICK, 1);
        btn(SDL_CONTROLLER_BUTTON_RIGHTSTICK, 2);
        btn(SDL_CONTROLLER_BUTTON_START, 3);
        btn(SDL_CONTROLLER_BUTTON_DPAD_UP, 4);
        btn(SDL_CONTROLLER_BUTTON_DPAD_RIGHT, 5);
        btn(SDL_CONTROLLER_BUTTON_DPAD_DOWN, 6);
        btn(SDL_CONTROLLER_BUTTON_DPAD_LEFT, 7);
        btn(SDL_CONTROLLER_BUTTON_LEFTSHOULDER, 10);
        btn(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, 11);
        btn(SDL_CONTROLLER_BUTTON_Y, 12);
        btn(SDL_CONTROLLER_BUTTON_B, 13);
        btn(SDL_CONTROLLER_BUTTON_A, 14);
        btn(SDL_CONTROLLER_BUTTON_X, 15);
        if (SDL_GameControllerGetAxis(gamepad, SDL_CONTROLLER_AXIS_TRIGGERLEFT) > 12000) press(8);
        if (SDL_GameControllerGetAxis(gamepad, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) > 12000) press(9);
        int lx = SDL_GameControllerGetAxis(gamepad, SDL_CONTROLLER_AXIS_LEFTX);
        int ly = SDL_GameControllerGetAxis(gamepad, SDL_CONTROLLER_AXIS_LEFTY);
        if (lx < -12000) press(7);
        if (lx > 12000) press(5);
        if (ly < -12000) press(4);
        if (ly > 12000) press(6);
    }
    for (SDL_Joystick* joystick : joysticks) {
        // generic layout: 0 X/Cross, 1 Circle, 2 Square, 3 Triangle, 4 L1, 5 R1, 6 L2, 7 R2, 8 Select, 9 Start
        static const int map[10] = {14, 13, 15, 12, 10, 11, 8, 9, 0, 3};
        int nb = std::min(SDL_JoystickNumButtons(joystick), 10);
        for (int i = 0; i < nb; i++) if (SDL_JoystickGetButton(joystick, i)) press(map[i]);
        if (SDL_JoystickNumHats(joystick) > 0) {
            Uint8 h = SDL_JoystickGetHat(joystick, 0);
            if (h & SDL_HAT_UP) press(4);
            if (h & SDL_HAT_RIGHT) press(5);
            if (h & SDL_HAT_DOWN) press(6);
            if (h & SDL_HAT_LEFT) press(7);
        }
        if (SDL_JoystickNumAxes(joystick) >= 2) {
            int x = SDL_JoystickGetAxis(joystick, 0), y = SDL_JoystickGetAxis(joystick, 1);
            if (x < -12000) press(7);
            if (x > 12000) press(5);
            if (y < -12000) press(4);
            if (y > 12000) press(6);
        }
    }
    for (const KeyEvent& e : key_script)
        if (frame_counter >= e.frame && frame_counter < e.until) b &= ~e.mask;
    if (b != g_pads[0].buttons) LOGD("pad: %04x", (uint16_t)~b);
    g_pads[0].buttons = b;
}

static bool device_open(SDL_JoystickID id) {
    for (SDL_GameController* g : gamepads)
        if (SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(g)) == id) return true;
    for (SDL_Joystick* j : joysticks)
        if (SDL_JoystickInstanceID(j) == id) return true;
    return false;
}

static void open_device(int index) {
    if (device_open(SDL_JoystickGetDeviceInstanceID(index))) return;
    char guid[64];
    SDL_JoystickGetGUIDString(SDL_JoystickGetDeviceGUID(index), guid, sizeof guid);
    if (SDL_IsGameController(index)) {
        if (SDL_GameController* g = SDL_GameControllerOpen(index)) {
            gamepads.push_back(g);
            LOGI("controller connected: '%s' (standard layout, guid %s)", SDL_GameControllerName(g), guid);
        }
        return;
    }
    if (SDL_Joystick* j = SDL_JoystickOpen(index)) {
        joysticks.push_back(j);
        LOGI("joystick connected: '%s' (generic layout: %d buttons, %d axes, %d hats, guid %s)", SDL_JoystickName(j),
             SDL_JoystickNumButtons(j), SDL_JoystickNumAxes(j), SDL_JoystickNumHats(j), guid);
    }
}

static void close_device(SDL_JoystickID id) {
    for (size_t i = 0; i < gamepads.size(); i++)
        if (SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(gamepads[i])) == id) {
            LOGI("controller disconnected: '%s'", SDL_GameControllerName(gamepads[i]));
            SDL_GameControllerClose(gamepads[i]);
            gamepads.erase(gamepads.begin() + i);
            return;
        }
    for (size_t i = 0; i < joysticks.size(); i++)
        if (SDL_JoystickInstanceID(joysticks[i]) == id) {
            LOGI("joystick disconnected: '%s'", SDL_JoystickName(joysticks[i]));
            SDL_JoystickClose(joysticks[i]);
            joysticks.erase(joysticks.begin() + i);
            return;
        }
}

// GT overlay menu - SDL2 only; no external font dependency.
static bool gt_menu_open = false;
static int gt_menu_selected = 0;
static const char* gt_backend = "unknown";

// (re)create the SDL renderer with the chosen presentation driver; falls back to SDL's choice
static bool create_renderer() {
    if (texture) {
        SDL_DestroyTexture(texture);
        texture = nullptr;
        tex_w = tex_h = 0;
    }
    if (renderer) {
        SDL_DestroyRenderer(renderer);
        renderer = nullptr;
    }
    screens_renderer_reset();  // screen replacements keep textures of the renderer being replaced
    SDL_GL_ResetAttributes();  // OpenGL presentation: SDL's default (double-buffered) context
    if (present_driver == "auto") SDL_ResetHint(SDL_HINT_RENDER_DRIVER);
    else SDL_SetHint(SDL_HINT_RENDER_DRIVER, present_driver.c_str());
    Uint32 rflags = SDL_RENDERER_ACCELERATED | (vsync_on ? SDL_RENDERER_PRESENTVSYNC : 0);
    renderer = SDL_CreateRenderer(window, -1, rflags);
    bool ok = renderer != nullptr;
    if (!renderer) {
        LOGW("present: cannot use '%s' (%s), using SDL's choice", present_driver.c_str(), SDL_GetError());
        SDL_ResetHint(SDL_HINT_RENDER_DRIVER);
        renderer = SDL_CreateRenderer(window, -1, rflags);
    }
    // paced by the refresh only when it is close to 60 Hz (a 75 or 144 Hz monitor keeps the clock)
    vsync_paced = false;
    if (renderer && vsync_on) {
        SDL_RendererInfo ri{};
        SDL_DisplayMode dm{};
        int di = SDL_GetWindowDisplayIndex(window);
        if (SDL_GetRendererInfo(renderer, &ri) == 0 && (ri.flags & SDL_RENDERER_PRESENTVSYNC) &&
            SDL_GetCurrentDisplayMode(di < 0 ? 0 : di, &dm) == 0 && dm.refresh_rate >= 59 && dm.refresh_rate <= 61)
            vsync_paced = true;
        LOGI("vsync: %s (monitor %d Hz)", vsync_paced ? "paced by the monitor" : "on, paced by the clock", dm.refresh_rate);
    }
    SDL_RendererInfo info{};
    if (renderer && SDL_GetRendererInfo(renderer, &info) == 0) {
        gt_backend = info.name;
        LOGI("SDL renderer backend: %s (asked: %s)", gt_backend, present_driver.c_str());
    }
    return ok;
}

static const char* present_label(const std::string& d) {
    if (d == "auto") return "AUTO";
    if (d == "direct3d") return "D3D9";
    if (d == "direct3d11") return "D3D11";
    if (d == "direct3d12") return "D3D12";
    if (d == "opengl") return "OPENGL";
    if (d == "opengles2") return "GLES2";
    return d.c_str();
}

// next presentation driver among the ones this SDL build has
static std::string next_present(const std::string& from, int dir) {
    std::vector<std::string> list{"auto"};
    for (int i = 0; i < SDL_GetNumRenderDrivers(); i++) {
        SDL_RendererInfo ri{};
        if (SDL_GetRenderDriverInfo(i, &ri) == 0 && strcmp(ri.name, "software") != 0) list.push_back(ri.name);
    }
    size_t cur = 0;
    for (size_t i = 0; i < list.size(); i++)
        if (list[i] == from) cur = i;
    cur = (cur + list.size() + (dir > 0 ? 1 : list.size() - 1)) % list.size();
    return list[cur];
}
static const unsigned short gt_font[95 * 14] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 8, 8, 8, 8, 8, 8, 0, 8, 8, 0, 0, 0, 0, 0, 20, 20, 20, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 40, 36, 126, 20, 20, 63, 18, 10, 0, 0, 0, 0, 0, 8, 28, 42, 10, 14, 56, 40, 42, 28, 8, 8, 0, 0, 0, 6, 9, 9, 38, 24, 54, 72, 72, 48, 0, 0, 0, 0, 0, 56, 4, 4, 12, 12, 82, 114, 38, 92, 0, 0, 0, 0, 0, 8, 8, 8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 48, 16, 16, 8, 8, 8, 8, 8, 16, 16, 48, 0, 0, 0, 12, 8, 8, 16, 16, 16, 16, 16, 8, 8, 12, 0, 0, 0, 0, 8, 42, 28, 28, 42, 8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 8, 8, 8, 127, 8, 8, 8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 8, 8, 4, 0, 0, 0, 0, 0, 0, 0, 0, 0, 28, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 8, 8, 0, 0, 0, 0, 0, 64, 32, 32, 16, 16, 8, 8, 4, 4, 2, 0, 0, 0, 0, 60, 36, 66, 66, 82, 66, 66, 36, 60, 0, 0, 0, 0, 0, 14, 8, 8, 8, 8, 8, 8, 8, 62, 0, 0, 0, 0, 0, 60, 66, 64, 64, 32, 16, 8, 4, 126, 0, 0, 0, 0, 0, 60, 66, 64, 64, 56, 64, 64, 66, 60, 0, 0, 0, 0, 0, 48, 48, 40, 44, 36, 34, 126, 32, 32, 0, 0, 0, 0, 0, 62, 2, 2, 62, 96, 64, 64, 98, 60, 0, 0, 0, 0, 0, 56, 68, 2, 58, 102, 66, 66, 100, 60, 0, 0, 0, 0, 0, 126, 96, 32, 32, 16, 16, 8, 8, 4, 0, 0, 0, 0, 0, 60, 66, 66, 66, 60, 66, 66, 66, 60, 0, 0, 0, 0, 0, 60, 38, 66, 66, 98, 92, 64, 34, 28, 0, 0, 0, 0, 0, 0, 0, 0, 8, 8, 0, 0, 8, 8, 0, 0, 0, 0, 0, 0, 0, 0, 8, 8, 0, 0, 8, 8, 4, 0, 0, 0, 0, 0, 0, 64, 56, 6, 6, 56, 64, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 126, 0, 126, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 28, 96, 96, 28, 2, 0, 0, 0, 0, 0, 0, 56, 68, 64, 48, 24, 8, 0, 8, 8, 0, 0, 0, 0, 0, 0, 56, 100, 66, 114, 74, 74, 114, 6, 4, 56, 0, 0, 0, 24, 24, 24, 36, 36, 36, 60, 66, 66, 0, 0, 0, 0, 0, 62, 66, 66, 66, 62, 66, 66, 66, 62, 0, 0, 0, 0, 0, 56, 68, 2, 2, 2, 2, 2, 68, 56, 0, 0, 0, 0, 0, 30, 34, 66, 66, 66, 66, 66, 34, 30, 0, 0, 0, 0, 0, 126, 2, 2, 2, 126, 2, 2, 2, 126, 0, 0, 0, 0, 0, 126, 2, 2, 2, 126, 2, 2, 2, 2, 0, 0, 0, 0, 0, 56, 68, 2, 2, 98, 66, 66, 68, 56, 0, 0, 0, 0, 0, 66, 66, 66, 66, 126, 66, 66, 66, 66, 0, 0, 0, 0, 0, 62, 8, 8, 8, 8, 8, 8, 8, 62, 0, 0, 0, 0, 0, 56, 32, 32, 32, 32, 32, 32, 34, 28, 0, 0, 0, 0, 0, 66, 34, 18, 10, 14, 18, 50, 34, 66, 0, 0, 0, 0, 0, 2, 2, 2, 2, 2, 2, 2, 2, 126, 0, 0, 0, 0, 0, 66, 102, 102, 90, 90, 90, 66, 66, 66, 0, 0, 0, 0, 0, 70, 70, 74, 74, 90, 82, 82, 98, 98, 0, 0, 0, 0, 0, 60, 36, 66, 66, 66, 66, 66, 36, 60, 0, 0, 0, 0, 0, 62, 66, 66, 66, 62, 2, 2, 2, 2, 0, 0, 0, 0, 0, 60, 36, 66, 66, 66, 66, 66, 100, 60, 32, 32, 0, 0, 0, 62, 66, 66, 66, 62, 34, 66, 66, 130, 0, 0, 0, 0, 0, 60, 66, 2, 6, 60, 64, 64, 66, 60, 0, 0, 0, 0, 0, 127, 8, 8, 8, 8, 8, 8, 8, 8, 0, 0, 0, 0, 0, 66, 66, 66, 66, 66, 66, 66, 66, 60, 0, 0, 0, 0, 0, 66, 66, 36, 36, 36, 36, 24, 24, 24, 0, 0, 0, 0, 0, 65, 73, 73, 85, 85, 85, 54, 34, 34, 0, 0, 0, 0, 0, 66, 36, 36, 24, 24, 24, 36, 36, 66, 0, 0, 0, 0, 0, 65, 34, 20, 20, 8, 8, 8, 8, 8, 0, 0, 0, 0, 0, 126, 96, 32, 16, 24, 8, 4, 6, 126, 0, 0, 0, 0, 24, 8, 8, 8, 8, 8, 8, 8, 8, 8, 24, 0, 0, 0, 0, 2, 4, 4, 8, 8, 16, 16, 32, 32, 64, 0, 0, 0, 12, 8, 8, 8, 8, 8, 8, 8, 8, 8, 12, 0, 0, 0, 0, 12, 18, 33, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 127, 0, 8, 16, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 28, 34, 32, 60, 34, 34, 60, 0, 0, 0, 0, 2, 2, 2, 30, 34, 34, 34, 34, 34, 30, 0, 0, 0, 0, 0, 0, 0, 28, 38, 2, 2, 2, 6, 60, 0, 0, 0, 0, 32, 32, 32, 60, 34, 34, 34, 34, 34, 60, 0, 0, 0, 0, 0, 0, 0, 28, 38, 34, 62, 2, 34, 28, 0, 0, 0, 0, 48, 8, 8, 62, 8, 8, 8, 8, 8, 8, 0, 0, 0, 0, 0, 0, 0, 60, 34, 34, 34, 34, 34, 60, 32, 36, 24, 0, 2, 2, 2, 26, 38, 34, 34, 34, 34, 34, 0, 0, 0, 0, 8, 0, 0, 14, 8, 8, 8, 8, 8, 62, 0, 0, 0, 0, 16, 0, 0, 28, 16, 16, 16, 16, 16, 16, 16, 16, 12, 0, 2, 2, 2, 34, 18, 10, 6, 10, 18, 34, 0, 0, 0, 0, 14, 8, 8, 8, 8, 8, 8, 8, 8, 48, 0, 0, 0, 0, 0, 0, 0, 62, 42, 42, 42, 42, 42, 42, 0, 0, 0, 0, 0, 0, 0, 26, 38, 34, 34, 34, 34, 34, 0, 0, 0, 0, 0, 0, 0, 28, 34, 34, 34, 34, 34, 28, 0, 0, 0, 0, 0, 0, 0, 30, 34, 34, 34, 34, 34, 30, 2, 2, 2, 0, 0, 0, 0, 60, 34, 34, 34, 34, 34, 60, 32, 32, 32, 0, 0, 0, 0, 60, 76, 4, 4, 4, 4, 4, 0, 0, 0, 0, 0, 0, 0, 28, 34, 2, 28, 32, 34, 28, 0, 0, 0, 0, 0, 8, 8, 62, 8, 8, 8, 8, 8, 56, 0, 0, 0, 0, 0, 0, 0, 34, 34, 34, 34, 34, 34, 60, 0, 0, 0, 0, 0, 0, 0, 34, 34, 20, 20, 20, 8, 8, 0, 0, 0, 0, 0, 0, 0, 65, 65, 42, 42, 54, 20, 20, 0, 0, 0, 0, 0, 0, 0, 34, 20, 20, 8, 20, 20, 34, 0, 0, 0, 0, 0, 0, 0, 34, 34, 20, 20, 20, 12, 8, 8, 4, 6, 0, 0, 0, 0, 62, 32, 16, 8, 4, 2, 62, 0, 0, 0, 0, 56, 8, 8, 8, 8, 6, 8, 8, 8, 8, 56, 0, 0, 0, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 0, 0, 14, 8, 8, 8, 8, 48, 8, 8, 8, 8, 14, 0, 0, 0, 0, 0, 0, 0, 0, 14, 112, 0, 0, 0, 0, 0, 0};
static void gt_menu_text(int x, int y, const char* s, int scale, SDL_Color color) {
    SDL_SetRenderDrawColor(renderer, color.r, color.g, color.b, 255);
    for (; *s; ++s, x += 10 * scale) {
        unsigned char c = (unsigned char)*s;
        if (c < 32 || c > 126) continue;
        const unsigned short* glyph = gt_font + (c - 32) * 14;
        for (int yy = 0; yy < 14; ++yy)
            for (int xx = 0; xx < 10; ++xx)
                if (glyph[yy] & (1u << xx)) {
                    SDL_Rect pixel{x + xx * scale, y + yy * scale, scale, scale};
                    SDL_RenderFillRect(renderer, &pixel);
                }
    }
}
// GT notifications overlay v1
static char gt_notice[100] = {};
static Uint32 gt_notice_until = 0;
static void gt_notify(const char* label) {
    snprintf(gt_notice, sizeof gt_notice, "%s", label);
    gt_notice_until = SDL_GetTicks() + 2200;
}
static void gt_notify_scale() {
    char lab[40], msg[80];
    scale_label(lab, sizeof lab);
    snprintf(msg, sizeof msg, "RESOLUTION: %s", lab);
    gt_notify(msg);
}
static void gt_notice_draw() {
    if (!renderer || !gt_notice[0] || SDL_TICKS_PASSED(SDL_GetTicks(), gt_notice_until)) return;
    int w = 0, h = 0;
    SDL_GetRendererOutputSize(renderer, &w, &h);
    if (w < 320 || h < 200) return;
    int scale = (w >= 1200 && h >= 700) ? 2 : 1;
    int chars = (int)strlen(gt_notice);
    int bw = (chars * 10 + 30) * scale;
    int bh = 38 * scale;
    int x = std::max(8, w - bw - 20 * scale);
    int y = 18 * scale;
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(renderer, 12, 22, 35, 215);
    SDL_Rect rect{x, y, bw, bh};
    SDL_RenderFillRect(renderer, &rect);
    SDL_SetRenderDrawColor(renderer, 88, 165, 230, 255);
    SDL_RenderDrawRect(renderer, &rect);
    SDL_Color white{235, 245, 255, 255};
    gt_menu_text(x + 15 * scale, y + 11 * scale, gt_notice, scale, white);
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
}


// ---- performance overlay (Home / F1 menu OVERLAY / osd= in gt.cfg), like MSI Afterburner -------
// FPS and frame time; CPU use of the whole PC and of the game; GPU use, temperature, clock and video
// memory from the NVIDIA driver (nvml.dll, loaded only if present).
static bool& osd_on = osd_on_cfg;
static struct {
    double fps = 0, frame_ms = 0, cpu_total = -1, cpu_game = -1;
    int gpu_util = -1, gpu_temp = -1, gpu_mhz = -1;
    double vram_used_mb = -1, vram_total_mb = -1;
    char gpu_name[64] = "";
} osd;

typedef int (*nvmlInit_t)();
typedef int (*nvmlDeviceGetHandleByIndex_t)(unsigned, void**);
struct nvmlUtil { unsigned gpu, memory; };
struct nvmlMem { unsigned long long total, free, used; };
typedef int (*nvmlDeviceGetUtilizationRates_t)(void*, nvmlUtil*);
typedef int (*nvmlDeviceGetTemperature_t)(void*, int, unsigned*);
typedef int (*nvmlDeviceGetMemoryInfo_t)(void*, nvmlMem*);
typedef int (*nvmlDeviceGetClockInfo_t)(void*, int, unsigned*);
typedef int (*nvmlDeviceGetName_t)(void*, char*, unsigned);
static struct {
    bool tried = false, ok = false;
    void* dev = nullptr;
    nvmlDeviceGetUtilizationRates_t util;
    nvmlDeviceGetTemperature_t temp;
    nvmlDeviceGetMemoryInfo_t mem;
    nvmlDeviceGetClockInfo_t clock;
} nvml;

static void nvml_open() {
    nvml.tried = true;
    HMODULE m = LoadLibraryA("nvml.dll");
    if (!m) m = LoadLibraryA("C:\\Program Files\\NVIDIA Corporation\\NVSMI\\nvml.dll");
    if (!m) {
        LOGI("overlay: nvml.dll not found (no GPU numbers)");
        return;
    }
    auto init = (nvmlInit_t)(void*)GetProcAddress(m, "nvmlInit_v2");
    auto handle = (nvmlDeviceGetHandleByIndex_t)(void*)GetProcAddress(m, "nvmlDeviceGetHandleByIndex_v2");
    auto name = (nvmlDeviceGetName_t)(void*)GetProcAddress(m, "nvmlDeviceGetName");
    nvml.util = (nvmlDeviceGetUtilizationRates_t)(void*)GetProcAddress(m, "nvmlDeviceGetUtilizationRates");
    nvml.temp = (nvmlDeviceGetTemperature_t)(void*)GetProcAddress(m, "nvmlDeviceGetTemperature");
    nvml.mem = (nvmlDeviceGetMemoryInfo_t)(void*)GetProcAddress(m, "nvmlDeviceGetMemoryInfo");
    nvml.clock = (nvmlDeviceGetClockInfo_t)(void*)GetProcAddress(m, "nvmlDeviceGetClockInfo");
    if (!init || !handle || !nvml.util || init() != 0 || handle(0, &nvml.dev) != 0) {
        LOGI("overlay: NVML unavailable");
        return;
    }
    if (name) name(nvml.dev, osd.gpu_name, sizeof osd.gpu_name);
    nvml.ok = true;
    LOGI("overlay: NVML ready (%s)", osd.gpu_name);
}

static uint64_t ft_u64(const FILETIME& f) { return ((uint64_t)f.dwHighDateTime << 32) | f.dwLowDateTime; }

// called every frame; numbers refresh twice a second
static void osd_update() {
    static double t0 = 0;
    static uint64_t frames0 = 0, sys_idle0 = 0, sys_busy0 = 0, proc0 = 0;
    double t = now_seconds();
    if (t0 == 0) t0 = t;
    if (t - t0 < 0.5) return;
    double dt = t - t0;
    uint64_t frames = frame_counter;
    osd.fps = (frames - frames0) / dt;
    osd.frame_ms = frames > frames0 ? dt * 1000.0 / (frames - frames0) : 0;
    FILETIME idle, kern, user, c, e, pk, pu;
    if (GetSystemTimes(&idle, &kern, &user)) {
        uint64_t i = ft_u64(idle), busy = ft_u64(kern) + ft_u64(user);  // kernel time includes idle
        if (sys_busy0 && busy > sys_busy0)
            osd.cpu_total = 100.0 * (1.0 - (double)(i - sys_idle0) / (double)(busy - sys_busy0));
        sys_idle0 = i;
        sys_busy0 = busy;
    }
    if (GetProcessTimes(GetCurrentProcess(), &c, &e, &pk, &pu)) {
        uint64_t pt = ft_u64(pk) + ft_u64(pu);
        static int ncpu = [] { SYSTEM_INFO si; GetSystemInfo(&si); return (int)si.dwNumberOfProcessors; }();
        if (proc0) osd.cpu_game = 100.0 * (double)(pt - proc0) / (dt * 1e7 * ncpu);
        proc0 = pt;
    }
    if (!nvml.tried) nvml_open();
    if (nvml.ok) {
        nvmlUtil u{};
        if (nvml.util(nvml.dev, &u) == 0) osd.gpu_util = (int)u.gpu;
        unsigned v = 0;
        if (nvml.temp && nvml.temp(nvml.dev, 0, &v) == 0) osd.gpu_temp = (int)v;
        if (nvml.clock && nvml.clock(nvml.dev, 0, &v) == 0) osd.gpu_mhz = (int)v;
        nvmlMem m{};
        if (nvml.mem && nvml.mem(nvml.dev, &m) == 0) {
            osd.vram_used_mb = m.used / 1048576.0;
            osd.vram_total_mb = m.total / 1048576.0;
        }
    }
    t0 = t;
    frames0 = frames;
}

static void osd_draw() {
    if (!osd_on || !renderer) return;
    osd_update();
    int w = 0, h = 0;
    SDL_GetRendererOutputSize(renderer, &w, &h);
    int s = (w >= 1600 && h >= 900) ? 2 : 1;
    char lines[6][64];
    int n = 0;
    snprintf(lines[n++], 64, "FPS  %5.1f  %5.1f MS", osd.fps, osd.frame_ms);
    if (osd.cpu_total >= 0) snprintf(lines[n++], 64, "CPU  %3.0f%%  JOGO %3.0f%%", osd.cpu_total, osd.cpu_game);
    else snprintf(lines[n++], 64, "CPU  ...");
    if (nvml.ok) {
        snprintf(lines[n++], 64, "GPU  %3d%%  %dC  %d MHZ", osd.gpu_util, osd.gpu_temp, osd.gpu_mhz);
        snprintf(lines[n++], 64, "VRAM %.0f / %.0f MB", osd.vram_used_mb, osd.vram_total_mb);
    } else {
        snprintf(lines[n++], 64, "GPU  N/D");
    }
    snprintf(lines[n++], 64, "%s %dX / %s", gpu_gl() ? "OPENGL" : "CPU", gpu_scale(), present_label(present_driver));
    if (osd.gpu_name[0]) snprintf(lines[n++], 64, "%.40s", osd.gpu_name);
    int maxc = 0;
    for (int i = 0; i < n; i++) maxc = std::max(maxc, (int)strlen(lines[i]));
    int bw = (maxc * 10 + 16) * s, bh = (n * 17 + 10) * s;
    int x = 8 * s, y = 8 * s;
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 170);
    SDL_Rect r{x, y, bw, bh};
    SDL_RenderFillRect(renderer, &r);
    // MSI-style colours: orange label, white values
    SDL_Color label{255, 150, 40, 255}, value{240, 240, 240, 255};
    for (int i = 0; i < n; i++) {
        int ly = y + (6 + i * 17) * s;
        bool has_label = i < n - (osd.gpu_name[0] ? 2 : 1);
        if (has_label) {
            char lab[6] = {};
            memcpy(lab, lines[i], 4);
            gt_menu_text(x + 8 * s, ly, lab, s, label);
            gt_menu_text(x + 8 * s + 50 * s, ly, lines[i] + 5, s, value);
        } else {
            gt_menu_text(x + 8 * s, ly, lines[i], s, value);
        }
    }
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
}

// F1 menu items (in order on screen)
enum MenuItem {
    MI_RES, MI_WIDE, MI_PGXP, MI_DITHER, MI_RENDERER, MI_PRESENT, MI_OSD, MI_HUD, MI_TEX, MI_SPRITES, MI_VSYNC,
    MI_SHINE, MI_SCREEN, MI_QUIT, MI_COUNT
};

// F1 menu choices waiting for confirmation (see gt_menu_change)
static int pend_item = -1;  // item with a value chosen but not applied
static int pend_scale = 0;
static bool pend_gl = false;
static std::string pend_present;
static int pend_sw = 0, pend_sh = 0;
static bool quit_ask = false;
static void pending_label(int i, char* b, size_t n);

static void gt_menu_draw() {
    if (!gt_menu_open || !renderer) return;
    int w = 0, h = 0;
    SDL_GetRendererOutputSize(renderer, &w, &h);
    if (w < 480 || h < 340) return;
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 185);
    SDL_Rect shade{0, 0, w, h}; SDL_RenderFillRect(renderer, &shade);
    // panel: header 48, a row per item (32), footer 70; the large version only when it fits
    const int ph1 = 48 + 32 * MI_COUNT + 70;
    int scale = (w >= 1200 && h >= ph1 * 2 + 40) ? 2 : 1;
    // a small window: show the rows that fit, scrolled to the selected one
    int rows = std::max(4, std::min((int)MI_COUNT, (h / scale - 20 - 48 - 70) / 32));
    static int first = 0;
    if (gt_menu_selected < first) first = gt_menu_selected;
    if (gt_menu_selected >= first + rows) first = gt_menu_selected - rows + 1;
    first = std::clamp(first, 0, std::max(0, (int)MI_COUNT - rows));
    int pw = 370 * scale, ph = (48 + 32 * rows + 70) * scale;
    int x = (w - pw) / 2, y = (h - ph) / 2;
    SDL_SetRenderDrawColor(renderer, 18, 25, 38, 245);
    SDL_Rect panel{x, y, pw, ph}; SDL_RenderFillRect(renderer, &panel);
    SDL_SetRenderDrawColor(renderer, 70, 130, 200, 255);
    SDL_RenderDrawRect(renderer, &panel);
    SDL_Color title{160, 210, 255, 255}, normal{235, 240, 245, 255};
    gt_menu_text(x + 14 * scale, y + 12 * scale, "GRAN TURISMO - VIDEO", scale, title);
    const char* names[MI_COUNT] = {"RESOLUTION", "WIDESCREEN", "PGXP",    "DITHER", "RENDERER",
                                   "PRESENT",    "OVERLAY",    "HUD WIDE", "TEXTURE", "SPRITES",
                                   "VSYNC",      "CAR SHINE",  "SCREEN",   "SAIR DO JOGO"};
    char values[MI_COUNT][24];
    scale_label(values[0], sizeof values[0]);
    snprintf(values[1], sizeof values[1], "%s", widescreen() ? "ON" : "OFF");
    snprintf(values[2], sizeof values[2], "%s", g_pgxp ? "ON" : "OFF");
    snprintf(values[3], sizeof values[3], "%s", gpu_dither() ? "ON" : "OFF");
    snprintf(values[4], sizeof values[4], "%s", gpu_gl() ? "GPU" : "CPU");
    snprintf(values[5], sizeof values[5], "%s", present_label(present_driver));
    snprintf(values[6], sizeof values[6], "%s", osd_on ? "ON" : "OFF");
    snprintf(values[7], sizeof values[7], "%s", gpu_hud_mode() == 2 ? "CANTOS" : gpu_hud_mode() == 1 ? "4:3" : "ESTICADO");
    static const char* kFilters[4] = {"NEAREST", "BILINEAR", "JINC2", "XBR"};
    snprintf(values[8], sizeof values[8], "%s", kFilters[std::clamp(gpu_texture_filter(), 0, 3)]);
    snprintf(values[9], sizeof values[9], "%s", gpu_texture_filter_sprites() ? "ON" : "OFF");
    snprintf(values[MI_VSYNC], sizeof values[0], "%s", vsync_on ? (vsync_paced ? "ON (60)" : "ON") : "OFF");
    snprintf(values[MI_SHINE], sizeof values[0], "%s", gpu_car_shine() ? "ON" : "OFF");
    if (screen_w > 0) snprintf(values[MI_SCREEN], sizeof values[0], "%dx%d", screen_w, screen_h);
    else snprintf(values[MI_SCREEN], sizeof values[0], "DESKTOP");
    snprintf(values[MI_QUIT], sizeof values[0], "X / ENTER");
    if (pend_item >= 0) {
        char b[24];
        pending_label(pend_item, b, sizeof b);
        snprintf(values[pend_item], sizeof values[pend_item], "> %s", b);
    }
    if (quit_ask) snprintf(values[MI_QUIT], sizeof values[0], "CONFIRMAR?");
    for (int i = first; i < first + rows && i < MI_COUNT; ++i) {
        int yy = y + (48 + 32 * (i - first)) * scale;
        if (i == gt_menu_selected) {
            SDL_SetRenderDrawColor(renderer, 39, 74, 116, 255);
            SDL_Rect selected{x + 8 * scale, yy - 5 * scale, pw - 16 * scale, 26 * scale};
            SDL_RenderFillRect(renderer, &selected);
        }
        gt_menu_text(x + 16 * scale, yy, names[i], scale, normal);
        SDL_Color pend_col{255, 200, 80, 255};
        gt_menu_text(x + 215 * scale, yy, values[i], scale, (i == pend_item || (i == MI_QUIT && quit_ask)) ? pend_col : title);
    }
    char backend[64]; snprintf(backend, sizeof backend, "SDL: %.40s", gt_backend);
    if (first > 0) gt_menu_text(x + pw - 30 * scale, y + 30 * scale, "^", scale, title);
    if (first + rows < MI_COUNT) gt_menu_text(x + pw - 30 * scale, y + (48 + 32 * rows - 8) * scale, "v", scale, title);
    int fy = 48 + 32 * rows;
    gt_menu_text(x + 14 * scale, y + (fy + 18) * scale, backend, scale, title);
    if (pend_item >= 0)
        gt_menu_text(x + 14 * scale, y + (fy + 41) * scale, "X/ENTER APLICAR   O/ESC CANCELAR", scale, normal);
    else if (quit_ask)
        gt_menu_text(x + 14 * scale, y + (fy + 41) * scale, "SAIR? X/ENTER SIM   O/ESC NAO", scale, normal);
    else
        gt_menu_text(x + 14 * scale, y + (fy + 41) * scale, "UP/DOWN LEFT/RIGHT  F1/SELECT CLOSE", scale, normal);
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
}
// Insert / menu: software renderer (CPU) <-> OpenGL renderer (GPU)
static void toggle_renderer() {
    bool want = !gpu_gl();
    bool on = gpu_set_gl(want, effective_scale(gpu_display()));
    want_gl = on;
    save_settings();
    gt_notify(on ? "INS RENDERIZADOR: GPU (OPENGL)" : want ? "INS GPU INDISPONIVEL (VER GT.LOG)" : "INS RENDERIZADOR: CPU");
}

// full-screen resolutions the monitor reports (each size once, largest first)
static std::vector<SDL_DisplayMode> screen_modes() {
    std::vector<SDL_DisplayMode> out;
    int d = window ? SDL_GetWindowDisplayIndex(window) : 0;
    if (d < 0) d = 0;
    for (int i = 0; i < SDL_GetNumDisplayModes(d); i++) {
        SDL_DisplayMode m{};
        if (SDL_GetDisplayMode(d, i, &m) != 0 || m.w < 640 || m.h < 480) continue;
        bool seen = false;
        for (auto& o : out) seen |= o.w == m.w && o.h == m.h;
        if (!seen) out.push_back(m);  // SDL lists the highest refresh rate first
    }
    return out;
}

// full screen at the chosen resolution (exclusive), or the desktop's (borderless)
static void apply_screen_mode() {
    if (!window) return;
    if (!(SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) && !start_fullscreen) return;
    if (screen_w > 0) {
        SDL_DisplayMode want{}, got{};
        want.w = screen_w;
        want.h = screen_h;
        int d = SDL_GetWindowDisplayIndex(window);
        if (SDL_GetClosestDisplayMode(d < 0 ? 0 : d, &want, &got)) {
            SDL_SetWindowFullscreen(window, 0);
            SDL_SetWindowDisplayMode(window, &got);
            if (SDL_SetWindowFullscreen(window, SDL_WINDOW_FULLSCREEN) == 0) {
                LOGI("screen: full screen %dx%d @ %d Hz", got.w, got.h, got.refresh_rate);
                return;
            }
        }
        LOGW("screen: %dx%d unavailable (%s), using the desktop's", screen_w, screen_h, SDL_GetError());
    }
    SDL_SetWindowFullscreen(window, SDL_WINDOW_FULLSCREEN_DESKTOP);
}

static void next_screen_mode(int& w, int& h, int direction) {
    std::vector<SDL_DisplayMode> modes = screen_modes();
    // position 0 = DESKTOP, then the modes
    int cur = 0;
    for (size_t i = 0; i < modes.size(); i++)
        if (modes[i].w == w && modes[i].h == h) cur = (int)i + 1;
    int n = (int)modes.size() + 1;
    cur = (cur + (direction > 0 ? 1 : n - 1)) % n;
    if (cur == 0) { w = h = 0; }
    else { w = modes[cur - 1].w; h = modes[cur - 1].h; }
}

// ---- F1 menu: options that take effect only when confirmed -----------------------------------
// RESOLUTION, RENDERER, PRESENT and SCREEN can take a moment (or blank the screen): left/right
// only choose, X / Enter applies, O / Esc (or moving to another item) drops the choice.
// SAIR DO JOGO asks once more.

static bool menu_confirmed_item(int i) { return i == MI_RES || i == MI_RENDERER || i == MI_PRESENT || i == MI_SCREEN; }

static void menu_drop_pending() {
    pend_item = -1;
    quit_ask = false;
}

// value label of a pending choice
static void pending_label(int i, char* b, size_t n) {
    if (i == 0) {
        int keep = user_scale;
        user_scale = pend_scale;
        scale_label(b, n);
        user_scale = keep;
    } else if (i == 4) snprintf(b, n, "%s", pend_gl ? "GPU" : "CPU");
    else if (i == 5) snprintf(b, n, "%s", present_label(pend_present));
    else if (i == MI_SCREEN) {
        if (pend_sw > 0) snprintf(b, n, "%dx%d", pend_sw, pend_sh);
        else snprintf(b, n, "DESKTOP");
    }
}

// left/right on the selected item
static void gt_menu_apply(int direction);
static void gt_menu_change(int direction) {
    int i = gt_menu_selected;
    if (i == MI_QUIT) return;  // quit: only X / Enter
    if (menu_confirmed_item(i)) {
        if (pend_item != i) {  // start from the current value
            pend_item = i;
            pend_scale = user_scale;
            pend_gl = gpu_gl();
            pend_present = present_driver;
            pend_sw = screen_w;
            pend_sh = screen_h;
        }
        if (i == 0) pend_scale = next_scale(direction, pend_scale);
        else if (i == 4) pend_gl = !pend_gl;
        else if (i == 5) pend_present = next_present(pend_present, direction);
        else if (i == MI_SCREEN) next_screen_mode(pend_sw, pend_sh, direction);
        // back on the current value: nothing to apply
        if ((i == 0 && pend_scale == user_scale) || (i == 4 && pend_gl == gpu_gl()) ||
            (i == 5 && pend_present == present_driver) || (i == MI_SCREEN && pend_sw == screen_w && pend_sh == screen_h))
            pend_item = -1;
        return;
    }
    gt_menu_apply(direction);
}

// X / Enter: apply the pending choice, confirm quitting, or change a quick option
static void gt_menu_confirm() {
    int i = gt_menu_selected;
    if (i == MI_QUIT) {  // quit (memory cards are written on the way out)
        if (quit_ask) g_quit = true;
        quit_ask = true;
        return;
    }
    if (menu_confirmed_item(i)) {
        if (pend_item != i) return;  // nothing chosen
        pend_item = -1;
        if (i == 0) {
            user_scale = pend_scale;
            save_settings();
            gt_notify_scale();
        } else if (i == 4) {
            if (pend_gl != gpu_gl()) toggle_renderer();
        } else if (i == 5) {
            present_driver = pend_present;
            if (!create_renderer()) present_driver = "auto";
            save_settings();
            char msg[64];
            snprintf(msg, sizeof msg, "PRESENT: %s (%s)", present_label(present_driver), gt_backend);
            gt_notify(msg);
        } else if (i == MI_SCREEN) {
            screen_w = pend_sw;
            screen_h = pend_sh;
            start_fullscreen = true;
            apply_screen_mode();
            save_settings();
            char msg[64];
            if (screen_w > 0) snprintf(msg, sizeof msg, "TELA: %dx%d", screen_w, screen_h);
            else snprintf(msg, sizeof msg, "TELA: DESKTOP");
            gt_notify(msg);
        }
        return;
    }
    gt_menu_apply(1);
}

// O / Esc: drop a pending choice or the quit question; otherwise close the menu
static void gt_menu_back() {
    if (pend_item >= 0 || quit_ask) menu_drop_pending();
    else gt_menu_open = false;
}

// quick options (applied at once)
static void gt_menu_apply(int direction) {
    if (gt_menu_selected == MI_SHINE) {  // car paint shine
        gpu_set_car_shine(!gpu_car_shine());
        save_settings();
        gt_notify(gpu_car_shine() ? "CAR SHINE: ON" : "CAR SHINE: OFF");
        return;
    }
    if (gt_menu_selected == MI_VSYNC) {  // VSYNC: the renderer is created again with or without it
        (void)direction;
        vsync_on = !vsync_on;
        create_renderer();
        save_settings();
        gt_notify(vsync_on ? (vsync_paced ? "VSYNC: ON (60 HZ)" : "VSYNC: ON") : "VSYNC: OFF");
        return;
    }
    if (gt_menu_selected == MI_TEX) {  // texture filter
        int m = (gpu_texture_filter() + (direction > 0 ? 1 : 3)) % 4;
        gpu_set_texture_filter(m, gpu_texture_filter_sprites());
        save_settings();
        static const char* kNames[4] = {"TEXTURA: NEAREST (PS1)", "TEXTURA: BILINEAR", "TEXTURA: JINC2", "TEXTURA: XBR"};
        gt_notify(kNames[m]);
        return;
    }
    if (gt_menu_selected == MI_SPRITES) {  // filter sprites too (HUD, text, menus)
        gpu_set_texture_filter(gpu_texture_filter(), !gpu_texture_filter_sprites());
        save_settings();
        gt_notify(gpu_texture_filter_sprites() ? "FILTRO NOS SPRITES: ON" : "FILTRO NOS SPRITES: OFF");
        return;
    }
    if (gt_menu_selected == 7) {
        gpu_set_hud_mode((gpu_hud_mode() + (direction > 0 ? 2 : 1)) % 3);
        save_settings();
        gt_notify(gpu_hud_mode() == 2 ? "HUD WIDESCREEN: CANTOS" : gpu_hud_mode() == 1 ? "HUD WIDESCREEN: 4:3" : "HUD WIDESCREEN: ESTICADO");
        return;
    }
    if (gt_menu_selected == 6) {
        osd_on = !osd_on;
        save_settings();
        return;
    }
    if (gt_menu_selected == 1) set_widescreen(!widescreen());
    else if (gt_menu_selected == 2) g_pgxp = !g_pgxp;
    else if (gt_menu_selected == 3) gpu_set_dither(!gpu_dither());
    save_settings();
    if (gt_menu_selected == 1) gt_notify(widescreen() ? "WIDESCREEN: ON" : "WIDESCREEN: OFF");
    else if (gt_menu_selected == 2) gt_notify(g_pgxp ? "PGXP: ON" : "PGXP: OFF");
    else if (gt_menu_selected == 3) gt_notify(gpu_dither() ? "DITHER: ON" : "DITHER: OFF");
}

// ---- EXIT button on the main menu (Arcade / Simulation / Replay / Options) ---------------------
// Same look as the EXIT ring of Simulation Mode's map. Select (Space, Back on the controller), Esc
// or a mouse click on it asks "SAIR DO JOGO?"; Cross / Start / Enter closes the game, Circle /
// Triangle / Select / Esc goes back to the menu.
static bool exit_confirm = false;
static bool exit_selected = false;  // the controller cursor is on EXIT (Right from Options)
static bool lang_selected = false;  // the cursor is on the language (Down from Simulation / Options)
static bool exit_blink_dim = false; // the game's blink is in its grey phase (EXIT blinks with it)
// main menu cursor in GTOS.EXE: 0 Arcade Mode, 1 Replay Theater, 2 Simulation Mode, 3 Options
static constexpr uint32_t kMenuCursor = 0x4DACC;
static bool on_start_screen();
// main menu cursor for the replaced title screen (screens.cpp): 0 Arcade, 1 Replay Theater,
// 2 Simulation, 3 Options, 4 our Exit; -1 elsewhere
int main_menu_selection() {
    if (!on_start_screen()) return -1;
    if (exit_selected || exit_confirm) return 4;
    if (lang_selected) return 5;
    return g_ram[kMenuCursor] & 3;
}

static bool on_start_screen() {
    if (strcmp(g_cur_exe, "GTOS.EXE") != 0) return false;  // GTOS runs the main menu (and the intro)
    // the main menu is a 640x480 24-bit picture; the intro video is 24-bit too, but 240 lines
    DisplayInfo d = gpu_display();
    return d.enabled && d.rgb24 && d.h > 256;
}

// where the game picture is drawn in the window (same as frontend_vblank)
static SDL_Rect picture_rect() {
    int ww = 0, wh = 0;
    SDL_GetRendererOutputSize(renderer, &ww, &wh);
    int ax = widescreen_now() ? 16 : 4, ay = widescreen_now() ? 9 : 3;
    int dw = ww, dh = ww * ay / ax;
    if (dh > wh) { dh = wh; dw = wh * ax / ay; }
    return SDL_Rect{(ww - dw) / 2, (wh - dh) / 2, dw, dh};
}

// Size of the picture handed to SDL. With the OpenGL renderer, the internal-resolution picture
// is reduced on the GPU to the size it is shown at in the window (supersampling anti-aliasing;
// GT_GL_FULLRES=1 keeps the full internal resolution, e.g. for screenshots).
static void output_size(int& w, int& h) {
    display_size(w, h);
    DisplayInfo d = gpu_display();
    static bool fullres = getenv("GT_GL_FULLRES") != nullptr;
    if (!gpu_gl() || d.rgb24 || fullres || !renderer || w <= 0 || h <= 0) return;
    SDL_Rect p = picture_rect();
    double k = std::min(1.0, std::min((double)p.w / w, (double)p.h / h));
    if (k >= 1.0) return;
    w = std::max(1, (int)(w * k + 0.5));
    h = std::max(1, (int)(h * k + 0.5));
}

// The "Exit" item: blue flag + "Exit" in the menu's style, drawn into the 640x480 menu picture to
// the right of "Options" (ui/exit_item.png: top half normal, bottom half selected/grey).
static constexpr int kExitX = 494, kExitY = 384;  // top-left of the flag, same row as Options
static std::vector<uint32_t> exit_img;            // RGBA, both halves
static int exit_img_w = 0, exit_img_h = 0;        // size of one half

static bool exit_item_load() {
    static bool tried = false;
    if (tried) return !exit_img.empty();
    tried = true;
    int w, h, n;
    unsigned char* p = stbi_load("ui/exit_item.png", &w, &h, &n, 4);
    if (!p) {
        LOGW("EXIT: cannot load ui/exit_item.png");
        return false;
    }
    exit_img.resize((size_t)w * h);
    memcpy(exit_img.data(), p, (size_t)w * h * 4);
    stbi_image_free(p);
    exit_img_w = w;
    exit_img_h = h / 2;
    return true;
}

static void exit_button_draw() {
    if (!renderer || !on_start_screen()) {
        exit_confirm = exit_selected = false;
        return;
    }
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    SDL_Color orange{222, 140, 16, 255};
    if (exit_confirm) {
        int w = 0, h = 0;
        SDL_GetRendererOutputSize(renderer, &w, &h);
        int s = (w >= 1200 && h >= 700) ? 2 : 1;
        int pw = 330 * s, ph = 96 * s;
        int x = (w - pw) / 2, y = (h - ph) / 2;
        SDL_SetRenderDrawColor(renderer, 0, 0, 0, 150);
        SDL_Rect shade{0, 0, w, h};
        SDL_RenderFillRect(renderer, &shade);
        SDL_SetRenderDrawColor(renderer, 18, 18, 18, 245);
        SDL_Rect panel{x, y, pw, ph};
        SDL_RenderFillRect(renderer, &panel);
        SDL_SetRenderDrawColor(renderer, orange.r, orange.g, orange.b, 255);
        for (int i = 0; i < 2 * s; i++) {
            SDL_Rect b{x + i, y + i, pw - 2 * i, ph - 2 * i};
            SDL_RenderDrawRect(renderer, &b);
        }
        SDL_Color white{240, 240, 240, 255};
        SDL_Color title{222, 140, 16, 255};
        gt_menu_text(x + (pw - 13 * 10 * s) / 2, y + 16 * s, "SAIR DO JOGO?", s, title);
        gt_menu_text(x + 18 * s, y + 48 * s, "X/ENTER  SIM", s, white);
        gt_menu_text(x + 18 * s, y + 70 * s, "O/ESC    NAO", s, white);
    }
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
}

// The game shows its selected item by blinking it grey. While EXIT is selected the game's cursor
// is still on Options: draw Options with its normal (brightest seen) look instead, and let EXIT
// blink in the game's rhythm. Area of "Options" in the 640x480 main menu picture:
static constexpr int kOptX0 = 340, kOptY0 = 378, kOptX1 = 472, kOptY1 = 408;
static void exit_menu_patch(uint32_t* dst, int pitch, int w, int h) {
    static std::vector<uint32_t> best;  // brightest look of the Options area on this visit
    static uint64_t best_sum = 0;
    if (!on_start_screen() || w < kOptX1 || h < kOptY1) {
        best.clear();
        best_sum = 0;
        exit_blink_dim = false;
        return;
    }
    const int rw = kOptX1 - kOptX0, rh = kOptY1 - kOptY0;
    uint64_t sum = 0;
    for (int y = kOptY0; y < kOptY1; y++)
        for (int x = kOptX0; x < kOptX1; x++) {
            uint32_t c = dst[(size_t)y * pitch + x];
            sum += ((c >> 16) & 255) + ((c >> 8) & 255) + (c & 255);
        }
    if (sum > best_sum) {
        best_sum = sum;
        best.resize((size_t)rw * rh);
        for (int y = 0; y < rh; y++)
            memcpy(&best[(size_t)y * rw], &dst[(size_t)(kOptY0 + y) * pitch + kOptX0], (size_t)rw * 4);
    }
    exit_blink_dim = sum * 10 < best_sum * 9;
    if ((exit_selected || exit_confirm) && !best.empty())
        for (int y = 0; y < rh; y++)
            memcpy(&dst[(size_t)(kOptY0 + y) * pitch + kOptX0], &best[(size_t)y * rw], (size_t)rw * 4);
    // the Exit item, grey while selected and the game's blink is in its grey phase
    if (!exit_item_load() || w < kExitX + exit_img_w || h < kExitY + exit_img_h) return;
    bool grey = exit_confirm || (exit_selected && exit_blink_dim);
    const uint32_t* src = exit_img.data() + (grey ? (size_t)exit_img_w * exit_img_h : 0);
    for (int y = 0; y < exit_img_h; y++)
        for (int x = 0; x < exit_img_w; x++) {
            uint32_t s = src[(size_t)y * exit_img_w + x];  // R G B A bytes
            uint32_t a = s >> 24;
            if (!a) continue;
            uint32_t& d = dst[(size_t)(kExitY + y) * pitch + kExitX + x];  // ARGB
            uint32_t sr = s & 255, sg = (s >> 8) & 255, sb = (s >> 16) & 255;
            uint32_t dr = (d >> 16) & 255, dg = (d >> 8) & 255, db = d & 255;
            dr = (sr * a + dr * (255 - a)) / 255;
            dg = (sg * a + dg * (255 - a)) / 255;
            db = (sb * a + db * (255 - a)) / 255;
            d = 0xFF000000u | (dr << 16) | (dg << 8) | db;
        }
}

// window position -> on the Exit item?
static bool exit_button_hit(int mx, int my) {
    if (!exit_item_load()) return false;
    SDL_Rect p = picture_rect();
    DisplayInfo d = gpu_display();
    if (d.w <= 0 || d.h <= 0) return false;
    int x = (mx - p.x) * d.w / std::max(1, p.w), y = (my - p.y) * d.h / std::max(1, p.h);
    return x >= kExitX && x < kExitX + exit_img_w && y >= kExitY && y < kExitY + exit_img_h;
}

// controller / keyboard: Select opens the question, Cross or Start confirms, Circle, Triangle or
// Select cancels (pad bits are active low)
// GT_MENU_PROBE=<dir>: testing aid. Once the main menu has been on screen for 2 seconds, press
// Right, Down, Left, Up, Right, Right (one every second; GT_MENU_PROBE_SEQ="6,5,14" sets other pad
// bits), saving RAM and the picture before the first press and after each one
// (<dir>/probe_N.ram / .bmp), then close the game.
static void menu_probe() {
    static const char* dir = getenv("GT_MENU_PROBE");
    static uint64_t seen = 0, t0 = 0;
    static int dumped = -1;
    if (!dir) return;
    if (!on_start_screen()) {
        seen = 0;
        // the intro video only goes to the main menu with Start (else the demo runs): tap it
        if (!t0 && !strcmp(g_cur_exe, "GTOS.EXE") && frame_counter > 600 && frame_counter % 60 < 6)
            g_pads[0].buttons &= (uint16_t)~(1u << 3);
        return;
    }
    if (!seen) seen = frame_counter;
    if (!t0 && frame_counter - seen >= 120) {
        t0 = frame_counter;
        if (const char* c = getenv("GT_MENU_PROBE_CURSOR")) g_ram[0x4DACC] = (uint8_t)atoi(c);
    }
    if (!t0) return;
    static std::vector<int> presses = [] {
        std::vector<int> v;
        const char* q = getenv("GT_MENU_PROBE_SEQ");
        if (!q) return std::vector<int>{5, 6, 7, 4, 5, 5};  // right down left up right right
        while (*q) {
            v.push_back(atoi(q));
            while (*q && *q != ',') q++;
            if (*q) q++;
        }
        return v;
    }();
    const int n = (int)presses.size();
    uint64_t t = frame_counter - t0;
    int step = (int)(t / 60);
    if (step > n) { g_quit = true; return; }
    if (step > dumped && t % 60 >= 50) {  // settled: dump this step
        dumped = step;
        char path[512];
        snprintf(path, sizeof path, "%s/probe_%d.ram", dir, step);
        if (FILE* f = fopen(path, "wb")) {
            fwrite(g_ram, 1, sizeof g_ram, f);
            fclose(f);
        }
        output_size(frame_w, frame_h);
        if (frame.size() < (size_t)frame_w * frame_h) frame.resize((size_t)frame_w * frame_h);
        convert_display(frame.data(), frame_w, frame_w, frame_h);
        snprintf(path, sizeof path, "%s/probe_%d.bmp", dir, step);
        save_screenshot(path);
        LOGI("menu probe: step %d saved", step);
    }
    if (step >= 1 && step <= n && t % 60 < 6) g_pads[0].buttons &= ~(uint16_t)(1u << presses[step - 1]);
}

// The game's cursor sound: the voices it starts when its menu cursor moves are recorded (and
// kept in exit_sfx.bin for the next session), then replayed when moving onto or off EXIT,
// moves the game itself never sees.
static SpuKeyOn move_sfx[4];
static int move_sfx_n = -1;  // -1: not loaded yet

static void move_sfx_load() {
    move_sfx_n = 0;
    if (FILE* f = fopen("exit_sfx.bin", "rb")) {
        int n = 0;
        if (fread(&n, sizeof n, 1, f) == 1 && n > 0 && n <= 4 && fread(move_sfx, sizeof(SpuKeyOn), n, f) == (size_t)n)
            move_sfx_n = n;
        fclose(f);
    }
}

static void move_sfx_track(int cursor) {
    static int last = -1;
    static int64_t changed = -1;
    if (cursor < 0) { last = -1; changed = -1; return; }  // not on the main menu
    if (last >= 0 && cursor != last) changed = frame_count();
    last = cursor;
    if (changed >= 0 && frame_count() >= changed + 3) {
        SpuKeyOn k[4];
        int n = spu_keyons_since(changed - 1, k, 4);
        changed = -1;
        if (n <= 0) return;
        bool same = n == move_sfx_n && !memcmp(k, move_sfx, sizeof(SpuKeyOn) * n);
        memcpy(move_sfx, k, sizeof(SpuKeyOn) * n);
        move_sfx_n = n;
        if (same) return;
        LOGI("EXIT: cursor sound recorded (%d voice(s), first voice %d)", n, k[0].voice);
        if (FILE* f = fopen("exit_sfx.bin", "wb")) {
            fwrite(&n, sizeof n, 1, f);
            fwrite(move_sfx, sizeof(SpuKeyOn), n, f);
            fclose(f);
        }
    }
}

static void move_sfx_play() {
    if (move_sfx_n < 0) move_sfx_load();
    for (int i = 0; i < move_sfx_n; i++) spu_replay_keyon(move_sfx[i]);
    LOGI("EXIT: cursor sound played (%d voice(s))", move_sfx_n);
}

static void tela_capture_now() {
    std::error_code ec;
    std::filesystem::create_directories("tela", ec);
    int n = 1;
    for (auto& de : std::filesystem::directory_iterator("tela", ec))
        if (de.is_directory()) n++;
    char dir[64];
    snprintf(dir, sizeof dir, "tela/%02d_%06llu", n, (unsigned long long)frame_counter);
    std::filesystem::create_directories(dir, ec);
    gpu_tela_capture(dir);
    view_shot_path = std::string(dir) + "/print.bmp";
    after_shot_msg = std::string("TRADUCAO: TELA SALVA EM ") + dir;
}

static void exit_button_input() {
    menu_probe();
    if (move_sfx_n < 0) move_sfx_load();
    static uint16_t prev = 0xFFFF;
    uint16_t b = g_pads[0].buttons;
    auto pressed = [&](int bit) { return !(b & (1u << bit)) && (prev & (1u << bit)); };
    if (!on_start_screen() || gt_menu_open) {
        exit_confirm = exit_selected = lang_selected = false;
        move_sfx_track(-1);
        prev = b;
        return;
    }
    uint8_t cursor = g_ram[kMenuCursor];
    move_sfx_track(cursor);
    auto ask = [&] {
        exit_confirm = true;
        LOGI("EXIT: asking to close the game (frame %llu)", (unsigned long long)frame_counter);
    };
    bool swallow = false;  // keep this frame's buttons from the game
    if (exit_confirm) {
        if (pressed(14) || pressed(3)) {
            LOGI("EXIT: closing the game");
            g_quit = true;
        } else if (pressed(13) || pressed(12) || pressed(0)) {
            exit_confirm = false;
        }
        swallow = true;
    } else if (lang_selected) {
        // on the language: Left / Right change it (saved in gt.cfg); Up / Cross / Start / Circle /
        // Triangle go back to the menu
        if (pressed(7) || pressed(5)) {
            cd_set_english(!cd_english());
            gpu_language_changed();
            save_settings();
            move_sfx_play();
            LOGI("language: %s", cd_english() ? "English" : "Portuguese");
        } else if (pressed(4) || pressed(14) || pressed(3) || pressed(13) || pressed(12)) {
            lang_selected = false;
            move_sfx_play();
        }
        swallow = true;
    } else if (exit_selected) {
        // on EXIT: Cross / Start asks, Left / Up / Circle / Triangle go back to Options; Down: language
        if (pressed(14) || pressed(3)) ask();
        else if (pressed(6)) {
            exit_selected = false;
            lang_selected = true;
            move_sfx_play();
        } else if (pressed(7) || pressed(4) || pressed(13) || pressed(12)) {
            exit_selected = false;
            move_sfx_play();
        }
        else if (pressed(0)) ask();
        swallow = true;
    } else if ((cursor & 3) >= 2 && pressed(6)) {  // Down on Simulation / Options: the language
        lang_selected = true;
        move_sfx_play();
        swallow = true;
    } else if (cursor == 3 && pressed(5)) {  // Right on Options
        exit_selected = true;
        move_sfx_play();
        swallow = true;
    } else if (pressed(0)) {
        ask();
        swallow = true;
    }
    prev = b;
    // buttons used here stay hidden from the game until released: otherwise a held Left that
    // left EXIT would reach the game on the next frame as a new press (moving to Simulation)
    static uint16_t blocked = 0;  // bits set = hidden from the game
    blocked &= (uint16_t)~b;      // released buttons are free again
    if (swallow || exit_confirm || exit_selected || lang_selected) {
        blocked |= (uint16_t)~b;
        g_pads[0].buttons = 0xFFFF;
    } else {
        g_pads[0].buttons = b | blocked;
    }
}

// ---- F1 menu on the controller ---------------------------------------------------------------
// Select opens the menu (the game no longer sees Select). In the menu: up/down choose, left/right or Cross
// change, Circle / Start / Select close. Buttons used by the menu stay hidden from the game until
// released, so the one that closed it does not act in the game.
static void pad_menu() {
    static int sel_frames = 0, sel_pulse = 0;
    static uint16_t prev = 0xFFFF, blocked = 0;
    uint16_t b = g_pads[0].buttons;
    auto pressed = [&](int bit) { return !(b & (1u << bit)) && (prev & (1u << bit)); };
    bool sel = !(b & 1);
    if (gt_menu_open) {
        if (pressed(4)) { gt_menu_selected = (gt_menu_selected + MI_COUNT - 1) % MI_COUNT; menu_drop_pending(); }
        if (pressed(6)) { gt_menu_selected = (gt_menu_selected + 1) % MI_COUNT; menu_drop_pending(); }
        if (pressed(7)) gt_menu_change(-1);
        if (pressed(5)) gt_menu_change(1);
        if (pressed(14)) gt_menu_confirm();
        if (pressed(13)) gt_menu_back();
        if (pressed(3) || pressed(0)) gt_menu_open = false;
        if (!gt_menu_open) menu_drop_pending();
        if (!gt_menu_open) blocked = (uint16_t)~b;  // keep the closing button from the game
        prev = b;
        sel_frames = 0;
        return;
    }
    prev = b;
    blocked &= (uint16_t)~b;  // released buttons are free again
    g_pads[0].buttons |= blocked;
    // Select opens the menu (and never reaches the game)
    if (sel && !(blocked & 1)) {
        gt_menu_open = true;
        blocked |= 1;
    }
    g_pads[0].buttons |= 1;
    (void)sel_frames;
    (void)sel_pulse;
}

// Every session writes the buttons the game received to controle_gravado.txt, in the --keys
// format (frame:button:frames held), so a path through the menus can be replayed in tests.
static void record_input() {
    static FILE* f = nullptr;
    static bool tried = false;
    static uint64_t start[16] = {};
    static uint16_t prev = 0xFFFF;
    if (!tried) {
        tried = true;
        if (key_script.empty() && !exit_after_frames) f = fopen("controle_gravado.txt", "w");  // not in test runs
    }
    if (!f) return;
    static const char* names[16] = {"select", "l3", "r3", "start", "up", "right", "down", "left",
                                    "l2", "r2", "l1", "r1", "triangle", "circle", "cross", "square"};
    uint16_t b = g_pads[0].buttons;
    for (int i = 0; i < 16; i++) {
        bool was = !(prev & (1u << i)), now = !(b & (1u << i));
        if (now && !was) start[i] = frame_counter;
        if (!now && was) {
            fprintf(f, "%llu:%s:%llu,\n", (unsigned long long)start[i], names[i],
                    (unsigned long long)(frame_counter - start[i]));
            fflush(f);
        }
    }
    prev = b;
}

void frontend_poll_input() {
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        switch (e.type) {
        case SDL_QUIT: g_quit = true; break;
        case SDL_WINDOWEVENT:
            // the OpenGL renderer's hidden window keeps SDL from sending SDL_QUIT when the game
            // window is closed (X button, Alt+F4, the launcher): close on the game window itself
            if (e.window.event == SDL_WINDOWEVENT_CLOSE && window && e.window.windowID == SDL_GetWindowID(window))
                g_quit = true;
            break;
        case SDL_JOYDEVICEADDED: open_device(e.jdevice.which); break;
        case SDL_JOYDEVICEREMOVED: close_device(e.jdevice.which); break;
        case SDL_KEYDOWN:
            if (e.key.repeat) break;
            if (e.key.keysym.scancode == SDL_SCANCODE_F1) {
                gt_menu_open = !gt_menu_open;
                menu_drop_pending();
                break;
            }
            if (gt_menu_open) {
                switch (e.key.keysym.scancode) {
                case SDL_SCANCODE_ESCAPE:
                case SDL_SCANCODE_BACKSPACE: gt_menu_back(); break;
                case SDL_SCANCODE_UP: gt_menu_selected = (gt_menu_selected + MI_COUNT - 1) % MI_COUNT; menu_drop_pending(); break;
                case SDL_SCANCODE_DOWN: gt_menu_selected = (gt_menu_selected + 1) % MI_COUNT; menu_drop_pending(); break;
                case SDL_SCANCODE_LEFT: gt_menu_change(-1); break;
                case SDL_SCANCODE_RIGHT: gt_menu_change(1); break;
                case SDL_SCANCODE_RETURN:
                case SDL_SCANCODE_KP_ENTER: gt_menu_confirm(); break;
                default: break;
                }
                break;
            }
            if (e.key.keysym.scancode == SDL_SCANCODE_ESCAPE && on_start_screen()) {
                if (exit_confirm) exit_confirm = false;
                else exit_confirm = exit_selected = true;
            }
            LOGD("key down: scancode %d (%s)", e.key.keysym.scancode, SDL_GetScancodeName(e.key.keysym.scancode));
            if (e.key.keysym.scancode == SDL_SCANCODE_F11 ||
                (e.key.keysym.scancode == SDL_SCANCODE_RETURN && (e.key.keysym.mod & KMOD_ALT))) {
                bool fs = SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN;
                start_fullscreen = !fs;  // the next start opens the same way
                if (fs) SDL_SetWindowFullscreen(window, 0);
                else apply_screen_mode();
                save_settings();
            }
            if (e.key.keysym.scancode == SDL_SCANCODE_F10) {  // internal resolution 1x -> 2x -> 4x (-> 8x)
                user_scale = next_scale(1);
                save_settings();
                gt_notify_scale();
            }
            if (e.key.keysym.scancode == SDL_SCANCODE_F8) {
                g_pgxp = !g_pgxp;
                save_settings();
                gt_notify(g_pgxp ? "F8 PGXP: ON" : "F8 PGXP: OFF");
            }
            if (e.key.keysym.scancode == SDL_SCANCODE_F7) {
                gpu_set_dither(!gpu_dither());
                save_settings();
                gt_notify(gpu_dither() ? "F7 DITHER: ON" : "F7 DITHER: OFF");
            }
            if (e.key.keysym.scancode == SDL_SCANCODE_F9) {
                set_widescreen(!widescreen());
                save_settings();
                gt_notify(widescreen() ? "F9 WIDESCREEN: ON" : "F9 WIDESCREEN: OFF");
            }
            if (e.key.keysym.scancode == SDL_SCANCODE_INSERT) toggle_renderer();
            if (e.key.keysym.scancode == SDL_SCANCODE_HOME) {
                osd_on = !osd_on;
                save_settings();
            }
            if (e.key.keysym.scancode == SDL_SCANCODE_F4) gt_notify(gpu_texdump_cycle());
            if (e.key.keysym.scancode == SDL_SCANCODE_F12) {
                int n = gpu_texrep_toggle();
                char msg[64];
                if (n < 0) snprintf(msg, sizeof msg, "F12 TEXTURAS NOVAS: OFF");
                else snprintf(msg, sizeof msg, "F12 TEXTURAS NOVAS: ON (%d)", n);
                gt_notify(msg);
            }
            if (e.key.keysym.scancode == SDL_SCANCODE_F5) state_request_save(state_slot);
            if (e.key.keysym.scancode == SDL_SCANCODE_F6) state_request_load(state_slot);
            if (e.key.keysym.scancode == SDL_SCANCODE_F2) state_slot = state_slot > 1 ? state_slot - 1 : 9;
            if (e.key.keysym.scancode == SDL_SCANCODE_F3) state_slot = state_slot < 9 ? state_slot + 1 : 1;
            if (e.key.keysym.scancode == SDL_SCANCODE_TAB) fast_forward = true;
            if (e.key.keysym.scancode == SDL_SCANCODE_PAUSE) paused = !paused;
            break;
        case SDL_MOUSEBUTTONDOWN:
            if (e.button.button == SDL_BUTTON_LEFT && !gt_menu_open && on_start_screen() &&
                exit_button_hit(e.button.x, e.button.y))
                exit_confirm = exit_selected = true;
            break;
        case SDL_KEYUP:
            if (e.key.keysym.scancode == SDL_SCANCODE_TAB) fast_forward = false;
            if (e.key.keysym.scancode == SDL_SCANCODE_DELETE) tela_capture_now();
            // Windows delivers PrintScreen only on release
            if (e.key.keysym.scancode == SDL_SCANCODE_PRINTSCREEN ||
                (e.key.keysym.scancode == SDL_SCANCODE_P && (e.key.keysym.mod & KMOD_CTRL))) {  // capture for screen replacement
                char tag[32];
                snprintf(tag, sizeof tag, "tela_%06llu", (unsigned long long)frame_counter);
                std::string p = screens_capture(tag);
                view_shot_path = std::string("screens/capturas/") + tag + "_janela.bmp";
                screens_reload();
                char msg[300];
                snprintf(msg, sizeof msg, "TELA SALVA: %s", p.c_str());
                gt_notify(msg);
            }
            break;
        default: break;
        }
    }
    update_pad();
    pad_menu();
    exit_button_input();
    if (gt_menu_open) g_pads[0].buttons = 0xFFFF;
    record_input();
}

extern uint64_t g_gpu_stalls, g_gpu_stall_why[4], g_gpu_copies;
extern double g_gpu_wait_s, g_gpu_full_s;
static bool profile = getenv("GT_PROFILE") != nullptr;
static double g_prof_max_frame = 0;          // longest frame (profiling)
static uint32_t g_prof_min_queue = 1u << 30; // lowest queued audio, bytes (profiling)
static int g_prof_underruns = 0;              // audio cushion refills (profiling)

// the game stands still (F1 menu open, Pause key): show its last picture again, with the menu
// and any change made in it (resolution, widescreen, presentation)
static bool still_fresh = true;  // the next still redraw must rebuild the picture
static void redraw_still_reset() { still_fresh = true; }
static void redraw_still() {
    int want = effective_scale(gpu_display());
    if (want != gpu_scale()) gpu_set_scale(want);
    gpu_sync();
    output_size(frame_w, frame_h);
    if (!texture || frame_w > tex_w || frame_h > tex_h) {
        if (texture) SDL_DestroyTexture(texture);
        tex_w = std::max(frame_w, 1024);
        tex_h = std::max(frame_h, 512);
        texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, tex_w, tex_h);
        if (texture) SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_NONE);
    }
    if (!texture) return;
    SDL_Rect src = {0, 0, frame_w, frame_h};
    // the picture only changes with a setting (resolution, widescreen, presentation): rebuild it then
    static SDL_Texture* last_tex = nullptr;
    static int last_w = 0, last_h = 0, last_scale = 0;
    static bool last_ws = false;
    if (still_fresh || texture != last_tex || frame_w != last_w || frame_h != last_h || gpu_scale() != last_scale ||
        widescreen_now() != last_ws) {
        void* pixels;
        int pitch;
        if (SDL_LockTexture(texture, &src, &pixels, &pitch) == 0) {
            convert_display((uint32_t*)pixels, pitch / 4, frame_w, frame_h);
            SDL_UnlockTexture(texture);
        }
        still_fresh = false;
        last_tex = texture; last_w = frame_w; last_h = frame_h; last_scale = gpu_scale(); last_ws = widescreen_now();
    }
    int ww, wh;
    SDL_GetRendererOutputSize(renderer, &ww, &wh);
    int ax = widescreen_now() ? 16 : 4, ay = widescreen_now() ? 9 : 3;
    int dw = ww, dh = ww * ay / ax;
    if (dh > wh) { dh = wh; dw = wh * ax / ay; }
    SDL_Rect dst = {(ww - dw) / 2, (wh - dh) / 2, dw, dh};
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
    SDL_RenderClear(renderer);
    SDL_RenderCopy(renderer, texture, &src, &dst);
    screens_draw(renderer, ww, wh);
    exit_button_draw();
    gt_menu_draw();
    osd_draw();
    {  // testing: GT_STILL_SHOT=n saves the window picture on the n-th paused redraw
        static int n = 0;
        static int at = getenv("GT_STILL_SHOT") ? atoi(getenv("GT_STILL_SHOT")) : 0;
        if (at > 0 && ++n == at)
            if (SDL_Surface* sf = SDL_CreateRGBSurfaceWithFormat(0, ww, wh, 32, SDL_PIXELFORMAT_ARGB8888)) {
                if (SDL_RenderReadPixels(renderer, nullptr, SDL_PIXELFORMAT_ARGB8888, sf->pixels, sf->pitch) == 0)
                    SDL_SaveBMP(sf, "screens/capturas/janela_teste.bmp");
                SDL_FreeSurface(sf);
            }
    }
    SDL_RenderPresent(renderer);
}

void frontend_vblank() {
    frame_counter++;
    {
        static DisplayInfo last{};
        DisplayInfo d = gpu_display();
        if (d.w != last.w || d.h != last.h || d.rgb24 != last.rgb24)
            LOGI("display %dx%d%s (%s, frame %llu)", d.w, d.h, d.rgb24 ? " 24-bit" : "", g_cur_exe,
                 (unsigned long long)frame_counter);
        last = d;
    }
    // follow display mode changes (a resample only happens when the scale actually changes)
    int want = effective_scale(gpu_display());
    if (want != gpu_scale()) {
        LOGI("internal resolution %dx for a %d-line display", want, gpu_display().h);
        gpu_set_scale(want);
    }
    if (save_at_frame && frame_counter == save_at_frame) state_request_save(save_at_slot);
    if (load_at_frame && frame_counter == load_at_frame) state_request_load(load_at_slot);
    static double p_last = 0, p_sync = 0, p_conv = 0, p_present = 0;
    double t0 = now_seconds();
    gpu_sync();
    double t1 = now_seconds();
    output_size(frame_w, frame_h);
    if (!texture || frame_w > tex_w || frame_h > tex_h) {
        if (texture) SDL_DestroyTexture(texture);
        tex_w = std::max(frame_w, 1024);
        tex_h = std::max(frame_h, 512);
        texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, tex_w, tex_h);
        // the OpenGL renderer leaves VRAM bit 15 in alpha: never blend the picture
        if (texture) SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_NONE);
    }
    SDL_Rect src = {0, 0, frame_w, frame_h};
    bool shot_now = (shot_frame && frame_counter == shot_frame) || (shot_every && frame_counter % shot_every == 0);
    void* pixels;
    int pitch;
    if (!shot_now && SDL_LockTexture(texture, &src, &pixels, &pitch) == 0) {
        convert_display((uint32_t*)pixels, pitch / 4, frame_w, frame_h);
        SDL_UnlockTexture(texture);
    } else {
        // screenshots keep a copy of the frame
        if (frame.size() < (size_t)frame_w * frame_h) frame.resize((size_t)frame_w * frame_h);
        convert_display(frame.data(), frame_w, frame_w, frame_h);
        SDL_UpdateTexture(texture, &src, frame.data(), frame_w * 4);
    }
    double t2 = now_seconds();
    int ww, wh;
    SDL_GetRendererOutputSize(renderer, &ww, &wh);
    // the picture fills a 4:3 screen; widescreen renders a 16:9 field of view into the same
    // buffer (runtime/gte.cpp), shown stretched to 16:9
    int ax = widescreen_now() ? 16 : 4, ay = widescreen_now() ? 9 : 3;
    int dw = ww, dh = ww * ay / ax;
    if (dh > wh) { dh = wh; dw = wh * ax / ay; }
    SDL_Rect dst = {(ww - dw) / 2, (wh - dh) / 2, dw, dh};
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
    SDL_RenderClear(renderer);
    SDL_RenderCopy(renderer, texture, &src, &dst);
    screens_draw(renderer, ww, wh);
    {
        // testing: GT_SCREEN_SHOTS=N saves the native screen every N frames
        static int every = getenv("GT_SCREEN_SHOTS") ? atoi(getenv("GT_SCREEN_SHOTS")) : 0;
        if (every > 0 && frame_counter % every == 0) {
            char tag[32];
            snprintf(tag, sizeof tag, "f%06llu", (unsigned long long)frame_counter);
            screens_capture(tag);
        }
    }
    exit_button_draw();
    gt_menu_draw();
    if (!gt_menu_open) gt_notice_draw();
    osd_draw();
    if (const char* e = getenv("GT_VIEW_SHOT_AT")) {  // testing: GT_VIEW_SHOT_AT=frame saves the window picture
        static uint64_t at = strtoull(e, nullptr, 10);
        if (frame_counter == at) view_shot_path = "screens/capturas/janela_teste.bmp";
    }
    if (const char* e = getenv("GT_TELA_AT")) {  // testing: Delete capture at these frames
        static std::vector<uint64_t> at = [e] {
            std::vector<uint64_t> v;
            for (const char* q = e; *q;) {
                v.push_back(strtoull(q, nullptr, 10));
                while (*q && *q != ',') q++;
                if (*q) q++;
            }
            return v;
        }();
        for (uint64_t f : at)
            if (frame_counter == f) tela_capture_now();
    }
    if (const char* e = getenv("GT_VIEW_SHOT_EVERY")) {  // testing: window picture every N frames
        static uint64_t every = strtoull(e, nullptr, 10);
        if (every && frame_counter % every == 0) {
            char path[96];
            snprintf(path, sizeof path, "screens/capturas/janela_%06llu.bmp", (unsigned long long)frame_counter);
            view_shot_path = path;
        }
    }
    if (!view_shot_path.empty()) {
        if (SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, ww, wh, 32, SDL_PIXELFORMAT_ARGB8888)) {
            if (SDL_RenderReadPixels(renderer, nullptr, SDL_PIXELFORMAT_ARGB8888, s->pixels, s->pitch) == 0)
                SDL_SaveBMP(s, view_shot_path.c_str());
            SDL_FreeSurface(s);
        }
        view_shot_path.clear();
        if (!after_shot_msg.empty()) {  // shown only after the picture, so it is not in it
            gt_notify(after_shot_msg.c_str());
            after_shot_msg.clear();
        }
    }
    SDL_RenderPresent(renderer);
    if (float hold = screens_take_hold(); hold > 0) {
        // a replaced screen asked to stay longer: keep showing it with the game paused
        double until = now_seconds() + hold;
        while (now_seconds() < until && !g_quit) {
            SDL_PumpEvents();
            SDL_RenderClear(renderer);
            SDL_RenderCopy(renderer, texture, &src, &dst);
            screens_draw(renderer, ww, wh);
            SDL_RenderPresent(renderer);
            SDL_Delay(5);
        }
    }
    if (profile) {
        double t3 = now_seconds();
        p_sync += t1 - t0; p_conv += t2 - t1; p_present += t3 - t2;
        static double prev_t3 = 0;
        if (prev_t3) g_prof_max_frame = std::max(g_prof_max_frame, t3 - prev_t3);
        prev_t3 = t3;
        if (frame_counter % 300 == 0) {
            LOGI("profile: worst frame %.1f ms, lowest audio queue %.1f ms, audio refills %d", g_prof_max_frame * 1000,
                 g_prof_min_queue / 4.0 / 44.1, g_prof_underruns);
            g_prof_underruns = 0;
            g_prof_max_frame = 0;
            g_prof_min_queue = 1u << 30;
            double total = t3 - p_last;
            LOGI("profile: %.2f ms/frame: emu %.2f, gpu wait %.2f, convert %.2f, present %.2f, stalls %.1f/frame (tex %llu upload %llu download %llu)",
                 total * 1000 / 300, (total - p_sync - p_conv - p_present) * 1000 / 300, p_sync * 1000 / 300,
                 p_conv * 1000 / 300, p_present * 1000 / 300, g_gpu_stalls / 300.0, (unsigned long long)g_gpu_stall_why[1],
                 (unsigned long long)g_gpu_stall_why[2], (unsigned long long)g_gpu_stall_why[3]);
            memset(g_gpu_stall_why, 0, sizeof g_gpu_stall_why);
            LOGI("profile: gpu sync wait %.2f ms/frame (incl. vblank), queue full %.2f ms/frame, vram copies %.1f/frame",
                 g_gpu_wait_s * 1000 / 300, g_gpu_full_s * 1000 / 300, g_gpu_copies / 300.0);
            g_gpu_wait_s = g_gpu_full_s = 0;
            g_gpu_copies = 0;
            p_last = t3; p_sync = p_conv = p_present = 0; g_gpu_stalls = 0;
        }
    }
    if (shot_frame && frame_counter == shot_frame) save_screenshot(shot_path);
    if (shot_every && frame_counter % shot_every == 0) {
        char name[64];
        snprintf(name, sizeof name, "/shot_%06llu.bmp", (unsigned long long)frame_counter);
        save_screenshot(shot_dir + name);
        if (gpu_gl() && getenv("GT_GL_COMPARE")) {
            snprintf(name, sizeof name, "/shot_%06llu_cpu.bmp", (unsigned long long)frame_counter);
            save_native_screenshot(shot_dir + name);
        }
    }
    if (exit_after_frames && frame_counter >= exit_after_frames) g_quit = true;

    // the game is paused while the F1 menu is open (and with the Pause key), sound included
    bool still = false, was_still = false;
    do {
        frontend_poll_input();
        if (g_quit) {
            bios_flush_cards();
            gpu_texdump_flush();
            SDL_Quit();
            fflush(stderr);
            fflush(stdout);
            _Exit(0);
        }
        still = paused || (gt_menu_open && !exit_after_frames);
        if (still != was_still && audio_dev) SDL_PauseAudioDevice(audio_dev, still ? 1 : 0);
        if (still && !was_still) redraw_still_reset();
        was_still = still;
        if (still) {
            double ts = now_seconds();
            redraw_still();
            static int nlog = 0;
            if (getenv("GT_STILL_LOG")) {  // testing: timing, and quit after a while
                if (nlog % 30 == 0)
                    LOGI("still: redraw %.1f ms (menu %d paused %d)", (now_seconds() - ts) * 1000, (int)gt_menu_open,
                         (int)paused);
                if (++nlog > 200) g_quit = true;
            }
            SDL_Delay(16);
        }
    } while (still);

    // pace to NTSC field rate
    const double period = 1.0 / 59.826;
    double t = now_seconds();
    if (next_frame_time == 0 || t - next_frame_time > 0.25) next_frame_time = t;
    next_frame_time += period;
    if (vsync_paced && !fast_forward) {
        next_frame_time = 0;  // SDL_RenderPresent waited for the refresh: that is the pace
    } else if (!fast_forward) {
        double wait = next_frame_time - now_seconds();
        if (wait > 0.002) std::this_thread::sleep_for(std::chrono::duration<double>(wait - 0.001));
        while (now_seconds() < next_frame_time) {}
    }

    static double fps_t = 0;
    static uint64_t fps_n = 0;
    static double fps = 0;
    static std::string last_title;
    if (fps_t == 0) fps_t = t;
    if (t - fps_t >= 1.0) {
        fps = (frame_counter - fps_n) / (t - fps_t);
        fps_t = t;
        fps_n = frame_counter;
    }
    char title[256];
    const char* msg = state_message();
    snprintf(title, sizeof title, "Gran Turismo (static recomp) - %.1f fps%s - %s %dx%s - slot %d%s%s", fps,
             widescreen() ? " - 16:9" : "", gpu_gl() ? "GPU" : "CPU", gpu_scale(), g_pgxp ? " PGXP" : "", state_slot,
             *msg ? " - " : "", msg);
    if (last_title != title) {
        SDL_SetWindowTitle(window, title);
        last_title = title;
    }
}

// a save state was just loaded: drop audio from before it and restart frame pacing
void frontend_after_load() {
    if (audio_dev) SDL_ClearQueuedAudio(audio_dev);
    next_frame_time = 0;
}

void frontend_audio(const int16_t* stereo, int frames) {
    if (!audio_dev || fast_forward) return;
    static uint64_t total = 0;
    static int peak = 0;
    for (int i = 0; i < frames * 2; i++) peak = std::max(peak, std::abs((int)stereo[i]));
    total += frames;
    if (profile && total >= 44100 * 5) {
        LOGI("audio: %llu frames queued in the last 5 s, peak %d", (unsigned long long)total, peak);
        total = 0;
        peak = 0;
    }
    uint32_t queued = SDL_GetQueuedAudioSize(audio_dev);
    g_prof_min_queue = std::min(g_prof_min_queue, queued);
    if (queued > 44100 * 4 / 5) return;  // > 200 ms behind: drop
    if (vsync_paced && queued > 44100 * 4 * 70 / 1000 && frames > 400)
        frames -= std::min(8, frames / 100);  // paced at 60.00 Hz: a few samples per frame, inaudible
    // Keep a cushion of queued audio so a slow frame doesn't run the device dry. Without one
    // the queue level is whatever happened at startup, often ~0: every frame over 16.7 ms is
    // then an audible gap. Below ~12 ms, pad back up to 50 ms with silence (one short gap).
    const uint32_t low = 44100 * 4 * 12 / 1000, target = 44100 * 4 * 50 / 1000;
    if (queued < low) {
        static std::vector<int16_t> silence;
        silence.assign((target - queued) / 2 & ~1u, 0);
        SDL_QueueAudio(audio_dev, silence.data(), (uint32_t)silence.size() * 2);
        if (queued) g_prof_underruns++;
    }
    SDL_QueueAudio(audio_dev, stereo, frames * 4);
}

static std::string find_disc(int argc, char** argv) {
    if (argc > 1 && argv[1][0] != '-') return argv[1];
    const char* env = getenv("GT_DISC");
    if (env) return env;
    FILE* f = fopen("gt_disc.txt", "r");
    if (f) {
        char line[1024] = {};
        if (fgets(line, sizeof line, f)) {
            fclose(f);
            std::string s = line;
            while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
            return s;
        }
        fclose(f);
    }
    return "";
}

}  // namespace psx

using namespace psx;

int main(int argc, char** argv) {
#ifdef _WIN32
    // GUI build: no console, so keep the log in a file next to the game
    if (_fileno(stderr) < 0) freopen("gt.log", "w", stderr);
#endif
    std::string disc = find_disc(argc, argv);
    if (disc.empty()) {
        fprintf(stderr, "usage: %s <Gran Turismo (USA).cue|.bin>\n  (or put the path in gt_disc.txt)\n", argv[0]);
        return 1;
    }
    // defaults: 4x internal resolution with sub-pixel vertices (gt.cfg / options override)
    user_scale = 4;
    g_pgxp = true;
    load_settings();
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-v")) g_log_level = LOG_DEBUG;
        else if (!strcmp(argv[i], "--widescreen")) set_widescreen(true);
        else if (!strcmp(argv[i], "--no-widescreen")) set_widescreen(false);
        else if (!strcmp(argv[i], "--scale") && i + 1 < argc) user_scale = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--pgxp")) g_pgxp = true;
        else if (!strcmp(argv[i], "--no-pgxp")) g_pgxp = false;
        else if (!strcmp(argv[i], "--dither")) gpu_set_dither(true);
        else if (!strcmp(argv[i], "--no-dither")) gpu_set_dither(false);
        else if (!strcmp(argv[i], "--frames") && i + 1 < argc) exit_after_frames = strtoull(argv[++i], nullptr, 10);
        else if (!strcmp(argv[i], "--shot") && i + 2 < argc) {
            shot_frame = strtoull(argv[++i], nullptr, 10);
            shot_path = argv[++i];
        } else if (!strcmp(argv[i], "--shot-every") && i + 2 < argc) {
            shot_every = strtoull(argv[++i], nullptr, 10);
            shot_dir = argv[++i];
        } else if (!strcmp(argv[i], "--turbo")) fast_forward = true;
        else if (!strcmp(argv[i], "--display") && i + 1 < argc) display_index = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--osd")) osd_on_cfg = true;
        else if (!strcmp(argv[i], "--fullscreen")) start_fullscreen = true;
        else if (!strcmp(argv[i], "--windowed")) start_fullscreen = false;
        else if (!strcmp(argv[i], "--present") && i + 1 < argc) present_driver = argv[++i];
        else if (!strcmp(argv[i], "--gl")) want_gl = true;
        else if (!strcmp(argv[i], "--no-gl")) want_gl = false;
        else if (!strcmp(argv[i], "--save-state-at") && i + 2 < argc) {
            save_at_frame = strtoull(argv[++i], nullptr, 10);
            save_at_slot = atoi(argv[++i]);
        } else if (!strcmp(argv[i], "--load-state-at") && i + 2 < argc) {
            load_at_frame = strtoull(argv[++i], nullptr, 10);
            load_at_slot = atoi(argv[++i]);
        } else if (!strcmp(argv[i], "--load-state") && i + 1 < argc) load_at_start = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--interp")) g_pure_interp = true;
        else if (!strcmp(argv[i], "--verify")) g_verify = true;
        else if (!strcmp(argv[i], "--check-sregs")) g_check_sregs = true;
        else if (!strcmp(argv[i], "--prim-log")) g_prim_log = true;
        else if (!strcmp(argv[i], "--keys") && i + 1 < argc) parse_keys(argv[++i]);
        else if (!strcmp(argv[i], "--hash-log") && i + 1 < argc) g_hash_log = fopen(argv[++i], "w");
        else if (!strcmp(argv[i], "--break-cycles") && i + 1 < argc) g_break_cycles = strtoll(argv[++i], nullptr, 10);
        else if (!strcmp(argv[i], "--trace") && i + 3 < argc) {
            g_trace_start = strtoll(argv[++i], nullptr, 10);
            g_trace_end = strtoll(argv[++i], nullptr, 10);
            g_trace_file = fopen(argv[++i], "w");
        }
        else if (!strcmp(argv[i], "--dump-at") && i + 2 < argc) {
            g_dump_frame = strtoll(argv[++i], nullptr, 10);
            g_dump_path = argv[++i];
        }
        else if (!strcmp(argv[i], "--watch-value") && i + 1 < argc) g_watch_value = strtoul(argv[++i], nullptr, 16);
        else if (!strcmp(argv[i], "--watch-addr") && i + 1 < argc) g_watch_addr = strtoul(argv[++i], nullptr, 16) & 0x1FFFFC;
    }
    if (!cd_open(disc)) {
        fprintf(stderr, "cannot open disc image %s\n", disc.c_str());
        return 1;
    }

    // controllers keep working when the window is not focused
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER) != 0) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    int ndisp = SDL_GetNumVideoDisplays();
    for (int d = 0; d < ndisp; d++) {
        SDL_Rect r;
        SDL_GetDisplayBounds(d, &r);
        LOGI("display %d: %dx%d at %d,%d%s", d, r.w, r.h, r.x, r.y, d == display_index ? " (used)" : "");
    }
    int disp = display_index >= 0 && display_index < ndisp ? display_index : 0;
    // windowed size: 4:3 (16:9 in widescreen), at most 960 lines and 90% of the monitor's usable area
    int win_h = 960;
    SDL_Rect ub;
    if (SDL_GetDisplayUsableBounds(disp, &ub) == 0) win_h = std::min(win_h, ub.h * 90 / 100);
    int win_w = widescreen() ? win_h * 16 / 9 : win_h * 4 / 3;
    if (SDL_GetDisplayUsableBounds(disp, &ub) == 0 && win_w > ub.w * 95 / 100) {
        win_w = ub.w * 95 / 100;
        win_h = widescreen() ? win_w * 9 / 16 : win_w * 3 / 4;
    }
    // scripted test runs (--frames) always use a window
    bool fs = start_fullscreen && !exit_after_frames;
    window = SDL_CreateWindow("Gran Turismo (static recomp)", SDL_WINDOWPOS_CENTERED_DISPLAY(disp),
                              SDL_WINDOWPOS_CENTERED_DISPLAY(disp), win_w, win_h,
                              SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI | (fs ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0));
    {
        std::string list;
        for (auto& m : screen_modes()) list += " " + std::to_string(m.w) + "x" + std::to_string(m.h);
        LOGI("screen: full-screen resolutions:%s", list.c_str());
    }
    if (const char* e = getenv("GT_CARSHINE")) gpu_set_car_shine(atoi(e) != 0);  // testing
    if (const char* e = getenv("GT_TEXFILTER"))  // testing: GT_TEXFILTER=mode or mode,sprites
        gpu_set_texture_filter(atoi(e), strchr(e, ',') && atoi(strchr(e, ',') + 1) != 0);
    if (fs && screen_w > 0) apply_screen_mode();  // full screen at the resolution chosen in the F1 menu
    if (!exit_after_frames) {  // scripted test runs leave the keyboard focus alone
        SDL_RaiseWindow(window);
        SDL_SetWindowInputFocus(window);
    }
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1");
    for (int i = 0; i < SDL_GetNumRenderDrivers(); i++) {
        SDL_RendererInfo ri{};
        if (SDL_GetRenderDriverInfo(i, &ri) == 0) LOGI("SDL render driver available: %s", ri.name);
    }
    create_renderer();
    SDL_AudioSpec want{}, have{};
    want.freq = 44100;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 1024;
    audio_dev = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
    if (audio_dev) {
        SDL_PauseAudioDevice(audio_dev, 0);
        LOGI("audio: default device via %s, %d Hz", SDL_GetCurrentAudioDriver(), have.freq);
    } else {
        LOGW("audio: cannot open device: %s", SDL_GetError());
    }
    for (int i = 0; i < SDL_NumJoysticks(); i++) open_device(i);

    hw_init();
    cpu_init();
    gpu_init();
    gpu_set_scale(resolved_scale());
    if (want_gl && !gpu_set_gl(true, resolved_scale())) want_gl = false;
    spu_init();
    cd_init();
    sio_init();
    mdec_init();
    bios_init();
    char exe_path[MAX_PATH];
    GetModuleFileNameA(nullptr, exe_path, sizeof exe_path);
    state_init(exe_path);
    if (load_at_start) state_request_load(load_at_start);  // handled at the first vblank
    // the game runs on a fixed-address stack so save states can capture it (state.cpp)
    state_run([] { bios_boot(&g_cpu); });
    bios_flush_cards();
    SDL_Quit();
    return 0;
}


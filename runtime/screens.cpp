// Screen replacement: whole still screens of the game (Sony presents, the notice, title...)
// shown as a high-quality picture instead.
//
//   screens/<name>.ref.png        the game's own screen at native resolution (a capture: PrintScreen
//                                 saves one to screens/capturas)
//   screens/<name>.png/.jpg/.jfif the picture shown instead (any size; drawn with its own shape,
//                                 as large as the window allows)
//   screens/<name>.txt            options: hold=2 (seconds more on screen); menu=main (the main
//                                 menu: items from screens/<name>/<item>.png and <item>_sel.png
//                                 drawn over the picture, following the game's cursor;
//                                 item=<item>,x,y moves one, in the picture's pixels)
//
// Each frame the displayed picture is reduced to a small grid of brightness values and compared
// with every reference. Fades are followed: the game darkens the same screen, so a frame that is
// the reference times a factor still matches, and the picture is drawn darkened by that factor.
#include <SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include "psx.h"
#include "recomp.h"
#include "third_party/stb_image.h"
#include "third_party/stb_image_write.h"

using namespace psx;

namespace {

constexpr int GW = 32, GH = 24;  // signature grid

struct Screen {
    std::string name, hd_path;
    float sig[GW * GH];
    float norm = 0;  // sum of squares
    // fades (the game cross-fades from the screen before and into the one after)
    bool active = false;    // fully matched, still on screen (fading out)
    int chain = 0;          // frames in a row getting closer: fading in
    float prev_e = 1e9f;
    float base[GW * GH];    // the screen it fades in from
    float hold_s = 0;       // keep it on screen this much longer (screens/<name>.txt: hold=2)
    int steady = 0;         // frames shown unchanged
    bool held = false;
    SDL_Texture* tex = nullptr;
    SDL_Renderer* owner = nullptr;
    int w = 0, h = 0;
    bool failed = false;
    bool main_menu = false;
};

// an image file shown with SDL (loaded on first use, again after the renderer changes)
struct Img {
    std::string path;
    SDL_Texture* tex = nullptr;
    int w = 0, h = 0;
    bool failed = false;
    SDL_Texture* get(SDL_Renderer* r) {
        if (tex || failed) return tex;
        int c;
        uint8_t* px = stbi_load(path.c_str(), &w, &h, &c, 4);
        if (!px) { failed = true; LOGI("screens: cannot read %s", path.c_str()); return nullptr; }
        tex = SDL_CreateTexture(r, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, w, h);
        if (tex) {
            SDL_UpdateTexture(tex, nullptr, px, w * 4);
            SDL_SetTextureScaleMode(tex, SDL_ScaleModeBest);
            SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
        } else failed = true;
        stbi_image_free(px);
        return tex;
    }
};

// main menu items: game cursor 0 Arcade, 1 Replay Theater, 2 Simulation, 3 Options; 4 = our Exit
struct MenuItem { std::string key; int cursor; int x, y; Img img, sel; };
std::vector<MenuItem> menu_items;
std::string menu_dir;

std::vector<Screen> screens;
bool loaded = false;
float hold_request = 0;

// native displayed picture as RGB (0..255)
void read_native(std::vector<uint8_t>& rgb, int& w, int& h) {
    DisplayInfo d = gpu_display();
    w = d.w;
    h = d.h;
    rgb.assign((size_t)w * h * 3, 0);
    if (!d.enabled || w <= 0 || h <= 0) return;
    gpu_sync();
    for (int y = 0; y < h; y++) {
        int vy = (d.y + y) & 511;
        uint8_t* o = &rgb[(size_t)y * w * 3];
        if (d.rgb24) {
            auto byte = [&](int bx) {
                uint16_t p = gpu_vram_native((bx >> 1) & 1023, vy);
                return (uint8_t)(bx & 1 ? p >> 8 : p);
            };
            for (int x = 0; x < w; x++) {
                int bx = (d.x * 2 + x * 3) % 2048;
                o[x * 3] = byte(bx);
                o[x * 3 + 1] = byte((bx + 1) % 2048);
                o[x * 3 + 2] = byte((bx + 2) % 2048);
            }
        } else {
            for (int x = 0; x < w; x++) {
                uint16_t p = gpu_vram_native((d.x + x) & 1023, vy);
                o[x * 3] = (uint8_t)((p & 31) * 255 / 31);
                o[x * 3 + 1] = (uint8_t)(((p >> 5) & 31) * 255 / 31);
                o[x * 3 + 2] = (uint8_t)(((p >> 10) & 31) * 255 / 31);
            }
        }
    }
}

void signature(const uint8_t* rgb, int w, int h, int comps, float* sig) {
    for (int gy = 0; gy < GH; gy++)
        for (int gx = 0; gx < GW; gx++) {
            int x0 = gx * w / GW, x1 = std::max(x0 + 1, (gx + 1) * w / GW);
            int y0 = gy * h / GH, y1 = std::max(y0 + 1, (gy + 1) * h / GH);
            double s = 0;
            int n = 0;
            for (int y = y0; y < y1; y++)
                for (int x = x0; x < x1; x++) {
                    const uint8_t* p = rgb + ((size_t)y * w + x) * comps;
                    s += 0.299 * p[0] + 0.587 * p[1] + 0.114 * p[2];
                    n++;
                }
            sig[gy * GW + gx] = (float)(s / n);
        }
}

void load() {
    loaded = true;
    screens.clear();
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::create_directories("screens/capturas", ec);
    for (auto& e : fs::directory_iterator("screens", ec)) {
        if (!e.is_regular_file()) continue;
        std::string fn = e.path().filename().string();
        const std::string suffix = ".ref.png";
        if (fn.size() <= suffix.size() || fn.compare(fn.size() - suffix.size(), suffix.size(), suffix) != 0) continue;
        std::string name = fn.substr(0, fn.size() - suffix.size());
        Screen s;
        s.name = name;
        for (const char* ext : {".png", ".jpg", ".jpeg", ".jfif"}) {
            fs::path p = fs::path("screens") / (name + ext);
            if (fs::exists(p, ec)) {
                s.hd_path = p.string();
                break;
            }
        }
        if (s.hd_path.empty()) {
            LOGI("screens: %s has no picture (screens/%s.png or .jpg)", fn.c_str(), name.c_str());
            continue;
        }
        int w, h, c;
        uint8_t* px = stbi_load(e.path().string().c_str(), &w, &h, &c, 3);
        if (!px) continue;
        signature(px, w, h, 3, s.sig);
        stbi_image_free(px);
        for (float v : s.sig) s.norm += v * v;
        if (s.norm < 1) continue;
        std::vector<std::pair<std::string, std::pair<int, int>>> moved;
        if (FILE* f = fopen(("screens/" + name + ".txt").c_str(), "r")) {
            char line[128];
            while (fgets(line, sizeof line, f)) {
                sscanf(line, "hold=%f", &s.hold_s);
                if (!strncmp(line, "menu=main", 9)) s.main_menu = true;
                char key[32];
                int x, y;
                if (sscanf(line, "item=%31[^,],%d,%d", key, &x, &y) == 3) moved.push_back({key, {x, y}});
            }
            fclose(f);
        }
        if (s.main_menu) {
            // default layout for a 1376x768 picture: two rows under the logo, Exit next to Options
            menu_dir = "screens/" + name + "/";
            menu_items.clear();
            const struct { const char* key; int cursor, x, y; } def[] = {
                {"arcade", 0, 137, 478}, {"replay", 1, 675, 478}, {"simulation", 2, 137, 545},
                {"options", 3, 675, 545}, {"exit", 4, 1029, 545},
                // language at the bottom: flag + name, only the chosen one (cursor 10 Portuguese, 11 English)
                {"idioma_pt", 10, 0, 700}, {"idioma_en", 11, 0, 700}};
            for (auto& d : def) {
                MenuItem m;
                m.key = d.key; m.cursor = d.cursor; m.x = d.x; m.y = d.y;
                for (auto& mv : moved)
                    if (mv.first == m.key) { m.x = mv.second.first; m.y = mv.second.second; }
                m.img.path = menu_dir + m.key + ".png";
                m.sel.path = menu_dir + m.key + "_sel.png";
                if (m.cursor >= 10) m.sel.failed = true;  // one picture, dimmed when not chosen
                menu_items.push_back(std::move(m));
            }
        }
        screens.push_back(std::move(s));
    }
    LOGI("screens: %d replacement screens", (int)screens.size());
}

bool make_texture(Screen& s, SDL_Renderer* r) {
    if (s.tex && s.owner == r) return true;
    if (s.failed) return false;
    if (s.tex && s.owner != r) s.tex = nullptr;  // the old renderer (and its textures) is gone
    int c;
    uint8_t* px = stbi_load(s.hd_path.c_str(), &s.w, &s.h, &c, 4);
    if (!px) {
        LOGI("screens: cannot read %s", s.hd_path.c_str());
        s.failed = true;
        return false;
    }
    s.tex = SDL_CreateTexture(r, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, s.w, s.h);
    if (s.tex) {
        SDL_UpdateTexture(s.tex, nullptr, px, s.w * 4);
        SDL_SetTextureScaleMode(s.tex, SDL_ScaleModeBest);
        SDL_SetTextureBlendMode(s.tex, SDL_BLENDMODE_NONE);
    }
    stbi_image_free(px);
    s.owner = r;
    if (!s.tex) s.failed = true;
    return s.tex != nullptr;
}

}  // namespace

void screens_reload() { load(); }

// the SDL renderer was recreated (F1 menu, PRESENT): its textures are gone
void screens_renderer_reset() {
    for (auto& s : screens) { s.tex = nullptr; s.owner = nullptr; s.failed = false; }
    for (auto& m : menu_items) { m.img.tex = m.sel.tex = nullptr; m.img.failed = m.sel.failed = false; }
}

// main menu cursor (main.cpp): 0..3 the game's items, 4 Exit, 5 the language flags, -1 not on
// the main menu
namespace psx {
int main_menu_selection();
}

// draws the replacement for the screen now displayed (window size ww x wh); false if none matches
bool screens_draw(SDL_Renderer* r, int ww, int wh) {
    static bool off = getenv("GT_NO_SCREENS") != nullptr;
    static bool log = getenv("GT_SCREENS_LOG") != nullptr;
    if (off) return false;
    if (!loaded) load();
    if (screens.empty()) return false;
    std::vector<uint8_t> rgb;
    int w, h;
    read_native(rgb, w, h);
    if (w <= 0 || h <= 0) return false;
    float cur[GW * GH];
    signature(rgb.data(), w, h, 3, cur);
    constexpr int N = GW * GH;
    for (auto& s : screens) {
        // fades darken the screen by a factor and/or subtract a level: fit cur = a * ref + b, then
        // measure what is left against the contrast of the screen at that brightness
        double mr = 0, mc = 0;
        for (int i = 0; i < N; i++) mr += s.sig[i], mc += cur[i];
        mr /= N;
        mc /= N;
        double cov = 0, var = 0, spread = 0;
        for (int i = 0; i < N; i++) {
            double dr = s.sig[i] - mr;
            cov += dr * (cur[i] - mc);
            var += dr * dr;
            spread += std::fabs(dr);
        }
        double a = var > 1 ? cov / var : 0;
        float e = 1e9f;
        if (a >= 0.04 && a <= 1.3) {
            double err = 0;
            for (int i = 0; i < N; i++) err += std::fabs(cur[i] - (a * s.sig[i] + mc - a * mr));
            e = (float)(err / (a * spread));
        }
        float k = (float)std::clamp(mc / std::max(mr, 1.0), 0.0, 1.0);
        // full: replaces the picture (darkened by k); blend: drawn over the game's frame with weight t
        bool full = false, blend = false;
        float t = 0;
        // fading in from the screen before: frames getting closer to it, cur = base + t * (ref - base)
        if (e < s.prev_e - 0.005f && e < 1.6f) {
            s.chain++;
        } else {
            s.chain = 0;
            memcpy(s.base, cur, sizeof cur);
        }
        if (s.chain >= 2) {
            double num = 0, den = 0;
            for (int i = 0; i < N; i++) {
                double d = s.sig[i] - s.base[i];
                num += (cur[i] - s.base[i]) * d;
                den += d * d;
            }
            t = den > 1 ? (float)std::clamp(num / den, 0.0, 1.0) : 0.f;
        }
        if (e < 0.12f) s.active = true;
        else if (!s.active || e >= 0.6f) s.active = false;  // (below 0.6 while active: fading out)
        if (s.chain >= 2 && t < 0.97f) blend = t > 0.02f;
        else full = s.active;
        s.prev_e = e;
        // longer on screen: once it has been shown steadily for a second, pause the game
        s.steady = e < 0.01f ? s.steady + 1 : 0;
        if (!s.active && s.chain == 0) s.held = false;
        if (s.steady == 60 && !s.held && s.hold_s > 0) {
            s.held = true;
            hold_request = s.hold_s;
        }
        if (log && e < 2) LOGI("screens: %s err %.3f k %.2f%s%s t %.2f", s.name.c_str(), e, k, full ? " full" : "",
                               blend ? " blend" : "", t);
        if (!full && !blend) continue;
        if (!make_texture(s, r)) return false;
        int dw = ww, dh = (int)((long long)ww * s.h / s.w);
        if (dh > wh) {
            dh = wh;
            dw = (int)((long long)wh * s.w / s.h);
        }
        SDL_Rect dst = {(ww - dw) / 2, (wh - dh) / 2, dw, dh};
        if (full) {
            uint8_t m = (uint8_t)std::min(255.0f, k * 255.0f + 0.5f);
            SDL_SetTextureColorMod(s.tex, m, m, m);
            SDL_SetTextureBlendMode(s.tex, SDL_BLENDMODE_NONE);
            SDL_SetRenderDrawColor(r, 0, 0, 0, 255);
            SDL_RenderClear(r);
        } else {
            SDL_SetTextureColorMod(s.tex, 255, 255, 255);
            SDL_SetTextureBlendMode(s.tex, SDL_BLENDMODE_BLEND);
            SDL_SetTextureAlphaMod(s.tex, (uint8_t)(t * 255 + 0.5f));
        }
        SDL_RenderCopy(r, s.tex, nullptr, &dst);
        if (s.main_menu) {
            // the menu over the picture: the selected item pulses like the game's blink
            int sel = main_menu_selection();
            float k2 = (float)dw / (float)s.w;
            double ph = (double)SDL_GetTicks() / 1000.0;
            uint8_t pulse = (uint8_t)(200 + 55 * (0.5 + 0.5 * std::cos(ph * 6.2831853 * 1.2)));
            for (auto& m : menu_items) {
                if (m.cursor >= 10) {
                    // flags: the chosen language bright, the other dimmed; pulses while the
                    // cursor is on the flags
                    SDL_Texture* tx = m.img.get(r);
                    if (!tx) continue;
                    bool cur = (m.cursor == 11) == psx::cd_english();
                    if (!cur) continue;
                    // pictures made at 2x (tools/menu_inicial/bandeiras.py); x 0 = centred
                    int iw = (int)(m.img.w * k2 / 2), ih = (int)(m.img.h * k2 / 2);
                    int ix = m.x ? dst.x + (int)(m.x * k2) : dst.x + (dw - iw) / 2;
                    SDL_Rect rr = {ix, dst.y + (int)(m.y * k2), iw, ih};
                    float kk = full ? k : 1.f;
                    uint8_t c = (uint8_t)std::min(255.0f, 255.f * kk + 0.5f);
                    SDL_SetTextureColorMod(tx, c, c, c);
                    uint8_t a = full ? 255 : (uint8_t)(t * 255 + 0.5f);
                    if (cur && sel == 5) a = (uint8_t)(a * pulse / 255);
                    SDL_SetTextureAlphaMod(tx, a);
                    SDL_RenderCopy(r, tx, nullptr, &rr);
                    if (false) {
                        SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
                        SDL_SetRenderDrawColor(r, 255, 255, 255, a);
                        SDL_Rect o = {rr.x - 3, rr.y - 3, rr.w + 6, rr.h + 6};
                        SDL_RenderDrawRect(r, &o);
                        SDL_Rect o2 = {rr.x - 2, rr.y - 2, rr.w + 4, rr.h + 4};
                        SDL_RenderDrawRect(r, &o2);
                    }
                    continue;
                }
                bool on = m.cursor == sel;
                SDL_Texture* tx = on ? m.sel.get(r) : m.img.get(r);
                if (!tx) tx = m.img.get(r);
                if (!tx) continue;
                Img& im = (on && m.sel.tex) ? m.sel : m.img;
                SDL_Rect rr = {dst.x + (int)(m.x * k2), dst.y + (int)(m.y * k2), (int)(im.w * k2), (int)(im.h * k2)};
                uint8_t c = full ? (uint8_t)std::min(255.0f, k * 255.0f + 0.5f) : 255;
                SDL_SetTextureColorMod(tx, c, c, c);
                uint8_t a = full ? 255 : (uint8_t)(t * 255 + 0.5f);
                if (on) a = (uint8_t)(a * pulse / 255);
                SDL_SetTextureAlphaMod(tx, a);
                SDL_RenderCopy(r, tx, nullptr, &rr);
            }
        }
        return true;
    }
    return false;
}

// seconds the game should pause now with the replacement on screen (then cleared)
float screens_take_hold() {
    float h = hold_request;
    hold_request = 0;
    return h;
}

// saves the displayed screen at native resolution to screens/capturas; returns the file name
std::string screens_capture(const char* tag) {
    std::vector<uint8_t> rgb;
    int w, h;
    read_native(rgb, w, h);
    if (w <= 0 || h <= 0) return {};
    std::error_code ec;
    std::filesystem::create_directories("screens/capturas", ec);
    char path[256];
    snprintf(path, sizeof path, "screens/capturas/%s.ref.png", tag);
    stbi_write_png(path, w, h, 3, rgb.data(), w * 3);
    return path;
}

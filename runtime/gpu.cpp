// PS1 GPU: command processing and a software rasterizer.
//
// VRAM is stored at an internal resolution scale S (1, 2, 4 or 8): every native VRAM pixel
// is an SxS block. CPU uploads write whole blocks; CPU downloads, texture and CLUT fetches
// read the top-left sample of a block, so the emulated machine sees exactly the native
// 1024x512 VRAM. Polygons, rectangles and lines are rasterized at the full internal
// resolution, with sub-pixel vertex positions from the GTE when PGXP is enabled.
// At S=1 without PGXP the output is identical to a native-resolution renderer.
#include <immintrin.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "third_party/stb_image.h"
#include "third_party/stb_image_write.h"

#include "gpu_gl.h"
#include "pgxp.h"
#include "psx.h"
#include "state.h"

namespace psx {

static int sh = 0;                    // log2(scale)
static int VW = 1024, VH = 512;       // internal VRAM size
static std::vector<uint16_t> vram(1024 * 512);
static int dither_mode = 1;           // 0 off, 1 native pattern (scaled up)
static bool gl_on = false;
static const bool g_wide_log = getenv("GT_WIDE_LOG") != nullptr;  // testing: wide menu pieces
static int tex_filter_mode = 0;          // OpenGL texture filter (gpu_set_texture_filter)
static bool car_shine = true;            // shine on the car paint (gpu_set_car_shine)
static bool tex_filter_sprites = false;            // OpenGL renderer shows the picture (software runs at 1x)

// ---- state -----------------------------------------------------------------------
static uint32_t stat_texpage = 0;   // GP0 E1 bits 0..10 (+ texture disable bit 11)
static bool tex_disable = false;
static bool allow_tex_disable = false;  // GP1(09h): texture disable only works when allowed
static bool dither = false;
static bool draw_to_display = false;
static bool mask_set = false, mask_check = false;
static uint32_t tw_mask_x, tw_mask_y, tw_off_x, tw_off_y;
static int da_x1, da_y1, da_x2, da_y2;  // drawing area (inclusive)
static int off_x, off_y;
static bool display_disabled = true;
static int dma_dir = 0;
static int disp_x = 0, disp_y = 0;
static int h_start = 0x200, h_end = 0xC00, v_start = 0x10, v_end = 0x100;
static uint32_t disp_mode = 0;
static bool irq_flag = false;
static bool vblank_now = false;

// command FIFO
static uint32_t cmd[64];
static int cmd_len = 0, cmd_need = 0;
static bool polyline = false;
static struct {
    uint32_t op, prev_v, prev_c, cur_c;
    bool gour, have_prev, want_color;
} pl;

// VRAM transfers
static struct {
    bool active = false;
    int x, y, w, h, cx, cy;
} upload, download;

// ---- VRAM access -------------------------------------------------------------------
// internal-resolution pixel
static inline uint16_t& hpx(int x, int y) {
    return vram[((size_t)((unsigned)y & (unsigned)(VH - 1)) << (10 + sh)) | ((unsigned)x & (unsigned)(VW - 1))];
}
// native pixel (top-left sample of its block)
static inline uint16_t& px(int x, int y) { return hpx((int)((unsigned)x << sh), (int)((unsigned)y << sh)); }
// write a whole native pixel block
static inline void px_fill(int x, int y, uint16_t v) {
    int s = 1 << sh;
    for (int j = 0; j < s; j++) {
        uint16_t* row = &hpx((int)((unsigned)x << sh), (int)((unsigned)y << sh) + j);
        for (int i = 0; i < s; i++) row[i] = v;
    }
}

constexpr int SUB = 8;  // sub-pixel bits of vertex positions (internal-resolution pixels)

// Replacement image for one texture page + CLUT (see "texture replacement" below).
struct TexRepl {
    int w = 0, h = 0;            // original texture size times a whole number
    std::vector<uint32_t> rgba;  // R | G<<8 | B<<16 | A<<24
    bool traducao = false;       // under a "traducao" folder: Portuguese only
};

struct Vertex {
    int32_t x, y;  // internal-resolution position, SUB fractional bits
    int nx, ny;    // native integer position (for the GPU's size limits)
    int r, g, b;
    int u, v;
    float vx = 0, vy = 0, vz = 0;  // view space (PGXP), vz 0 = unknown
};

// Everything a primitive needs, captured when it is queued (workers render it later).
struct DrawCtx {
    bool textured, raw, semi, gouraud;
    int semi_mode;
    int tp_x, tp_y, tp_depth;  // texpage base (pixels) and depth 0=4bit 1=8bit 2=15bit
    int clut_x, clut_y;
    bool do_dither;
    bool mask_set, mask_check;
    uint8_t tw_mask_x, tw_mask_y, tw_off_x, tw_off_y;
    int16_t da_x1, da_y1, da_x2, da_y2;
    const TexRepl* rep;  // replacement for this texture, or null
    int16_t rep_u0, rep_v0, rep_w, rep_h;  // page texels the replacement covers
    uint64_t tkey;       // texture key (0 when not computed)
};

// Rows of the internal-resolution VRAM are split into bands of 8 lines, dealt round-robin
// to the render workers; a worker only touches its own rows, so every pixel still sees
// its primitives in submission order.
struct Band {
    int id, n;
    bool mine(int y) const { return n == 1 || ((unsigned)(y >> 3) % (unsigned)n) == (unsigned)id; }
};

static const int dither_tab[4][4] = {{-4, 0, -3, 1}, {2, -2, 3, -1}, {-3, 1, -4, 0}, {3, -1, 2, -2}};

static inline uint16_t sample_tex(const DrawCtx& d, int u, int v) {
    u &= 0xFF;
    v &= 0xFF;
    u = (u & ~(d.tw_mask_x * 8)) | ((d.tw_off_x & d.tw_mask_x) * 8);
    v = (v & ~(d.tw_mask_y * 8)) | ((d.tw_off_y & d.tw_mask_y) * 8);
    switch (d.tp_depth) {
    case 0: {
        uint16_t w = px(d.tp_x + (u >> 2), d.tp_y + v);
        int idx = (w >> ((u & 3) * 4)) & 0xF;
        return px(d.clut_x + idx, d.clut_y);
    }
    case 1: {
        uint16_t w = px(d.tp_x + (u >> 1), d.tp_y + v);
        int idx = (w >> ((u & 1) * 8)) & 0xFF;
        return px(d.clut_x + idx, d.clut_y);
    }
    default:
        return px(d.tp_x + u, d.tp_y + v);
    }
}

// replacement texel at texture coordinate (u, v) plus sub-texel fraction (uf, vf: 0..255)
// false when (u, v) lies outside the replaced texture (then the original texel is used)
static inline bool sample_repl(const DrawCtx& d, int u, int v, int uf, int vf, uint32_t& out) {
    u &= 0xFF;
    v &= 0xFF;
    u = (u & ~(d.tw_mask_x * 8)) | ((d.tw_off_x & d.tw_mask_x) * 8);
    v = (v & ~(d.tw_mask_y * 8)) | ((d.tw_off_y & d.tw_mask_y) * 8);
    u -= d.rep_u0;
    v -= d.rep_v0;
    if ((unsigned)u >= (unsigned)d.rep_w || (unsigned)v >= (unsigned)d.rep_h) return false;
    const TexRepl& r = *d.rep;
    int X = (int)(((int64_t)((u << 8) | uf) * r.w) / ((int64_t)d.rep_w << 8));
    int Y = (int)(((int64_t)((v << 8) | vf) * r.h) / ((int64_t)d.rep_h << 8));
    out = r.rgba[(size_t)std::min(Y, r.h - 1) * r.w + std::min(X, r.w - 1)];
    return true;
}

// x, y: internal-resolution destination
static inline void plot(const DrawCtx& d, int x, int y, int r, int g, int b, int u, int v, int uf = 0, int vf = 0) {
    uint16_t& dst = hpx(x, y);
    if (d.mask_check && (dst & 0x8000)) return;
    uint16_t out;
    bool semi_px = d.semi;
    if (d.textured) {
        uint16_t t = sample_tex(d, u, v);
        uint32_t c;
        if (d.rep && sample_repl(d, u, v, uf, vf, c)) {
            if ((c >> 24) < 128) return;
            // colour from the replacement, semi-transparency bit from the original texel
            t = (uint16_t)(((c & 0xFF) >> 3) | ((((c >> 8) & 0xFF) >> 3) << 5) | ((((c >> 16) & 0xFF) >> 3) << 10) |
                           (t & 0x8000));
        } else if (t == 0) return;
        semi_px = d.semi && (t & 0x8000);
        int tr = t & 31, tg = (t >> 5) & 31, tb = (t >> 10) & 31;
        if (!d.raw) {
            if (d.do_dither) {
                int dt = dither_tab[(y >> sh) & 3][(x >> sh) & 3];
                int rr = std::clamp(((tr << 3) * r >> 7) + dt, 0, 255);
                int gg = std::clamp(((tg << 3) * g >> 7) + dt, 0, 255);
                int bb = std::clamp(((tb << 3) * b >> 7) + dt, 0, 255);
                tr = rr >> 3; tg = gg >> 3; tb = bb >> 3;
            } else {
                tr = std::min(31, tr * r >> 7);
                tg = std::min(31, tg * g >> 7);
                tb = std::min(31, tb * b >> 7);
            }
        }
        out = (uint16_t)(tr | (tg << 5) | (tb << 10) | (t & 0x8000));
    } else {
        if (d.do_dither) {
            int dt = dither_tab[(y >> sh) & 3][(x >> sh) & 3];
            r = std::clamp(r + dt, 0, 255);
            g = std::clamp(g + dt, 0, 255);
            b = std::clamp(b + dt, 0, 255);
        }
        out = (uint16_t)((r >> 3) | ((g >> 3) << 5) | ((b >> 3) << 10));
    }
    if (semi_px) {
        int br = dst & 31, bg = (dst >> 5) & 31, bb = (dst >> 10) & 31;
        int fr = out & 31, fg = (out >> 5) & 31, fb = (out >> 10) & 31;
        switch (d.semi_mode) {
        case 0: fr = (br + fr) >> 1; fg = (bg + fg) >> 1; fb = (bb + fb) >> 1; break;
        case 1: fr = std::min(31, br + fr); fg = std::min(31, bg + fg); fb = std::min(31, bb + fb); break;
        case 2: fr = std::max(0, br - fr); fg = std::max(0, bg - fg); fb = std::max(0, bb - fb); break;
        default: fr = std::min(31, br + (fr >> 2)); fg = std::min(31, bg + (fg >> 2)); fb = std::min(31, bb + (fb >> 2)); break;
        }
        out = (uint16_t)(fr | (fg << 5) | (fb << 10) | (out & 0x8000));
    }
    if (d.mask_set) out |= 0x8000;
    dst = out;
}

static DrawCtx make_ctx(uint32_t op, uint32_t texpage_word, uint32_t clut_word, bool textured) {
    DrawCtx d{};
    d.textured = textured && !tex_disable;
    d.raw = d.textured && (op & 1);
    d.semi = op & 2;
    uint32_t tp = textured ? texpage_word : stat_texpage;
    d.semi_mode = (tp >> 5) & 3;
    d.tp_x = (tp & 0xF) * 64;
    d.tp_y = ((tp >> 4) & 1) * 256;
    d.tp_depth = std::min<int>((tp >> 7) & 3, 2);
    d.clut_x = (clut_word & 0x3F) * 16;
    d.clut_y = (clut_word >> 6) & 0x1FF;
    d.mask_set = mask_set;
    d.mask_check = mask_check;
    d.tw_mask_x = (uint8_t)tw_mask_x; d.tw_mask_y = (uint8_t)tw_mask_y;
    d.tw_off_x = (uint8_t)tw_off_x; d.tw_off_y = (uint8_t)tw_off_y;
    d.da_x1 = (int16_t)da_x1; d.da_y1 = (int16_t)da_y1; d.da_x2 = (int16_t)da_x2; d.da_y2 = (int16_t)da_y2;
    return d;
}

// ---- OpenGL renderer bridge ---------------------------------------------------------------
static gl::PrimState gl_state(const DrawCtx& d) {
    gl::PrimState s;
    s.textured = d.textured; s.raw = d.raw; s.semi = d.semi; s.dither = d.do_dither;
    s.mask_set = d.mask_set; s.mask_check = d.mask_check;
    s.semi_mode = d.semi_mode;
    s.tp_x = d.tp_x; s.tp_y = d.tp_y; s.tp_depth = d.tp_depth;
    s.clut_x = d.clut_x; s.clut_y = d.clut_y;
    s.tw_mask_x = d.tw_mask_x; s.tw_mask_y = d.tw_mask_y; s.tw_off_x = d.tw_off_x; s.tw_off_y = d.tw_off_y;
    s.da_x1 = d.da_x1; s.da_y1 = d.da_y1; s.da_x2 = d.da_x2; s.da_y2 = d.da_y2;
    if (d.textured && d.rep) {
        s.rep_id = d.rep;
        s.rep_rgba = d.rep->rgba.data();
        s.rep_px_w = d.rep->w; s.rep_px_h = d.rep->h;
        s.rep_u0 = d.rep_u0; s.rep_v0 = d.rep_v0; s.rep_tw = d.rep_w; s.rep_th = d.rep_h;
    }
    return s;
}

// vertex in native pixels (the software renderer runs at 1x while the OpenGL one is on)
static gl::Vtx gl_vtx(const Vertex& v) {
    gl::Vtx o;
    o.x = (float)v.x / (float)(1 << (sh + SUB));
    o.y = (float)v.y / (float)(1 << (sh + SUB));
    o.r = v.r; o.g = v.g; o.b = v.b;
    o.u = v.u; o.v = v.v;
    o.vx = v.vx; o.vy = v.vy; o.vz = v.vz;
    return o;
}

// ---- HUD in widescreen (OpenGL renderer) ------------------------------------------------------
// In widescreen the 3D scene is projected 3/4 narrower (gte.cpp) and the whole picture is shown
// stretched to 16:9, so the race HUD (times, position, rev counter, track name) comes out 33% too
// wide. The game draws the scene first and the HUD on top: the HUD starts at the first 2D
// primitive from the HUD's texture pages (320,0: game font; 384,0: gauges) after a 3D scene and
// lasts until the next frame. Only primitives drawn with those pages are touched (including the
// untextured boxes and the rev counter's GTE-rotated ticks and needle, which keep the HUD page as
// their texpage); the car, dust, smoke and reflections drawn after the HUD keep their place.
// Each HUD element is squeezed to 3/4 around a pivot:
//   mode 2 (corners): left third of the screen -> left edge, right third -> right edge, middle ->
//          centre; the letters of one text (drawn one by one, right to left) share the pivot
//   mode 1 (4:3): everything around the centre
//   mode 0: off (stretched)
static int hud_mode = 2;
static const bool menu_blocks = false;  // menus: false = whole menu 4:3 at the centre, true = each block in place
static bool cur_prim_solid3d = false;  // polygon with two or more GTE vertices: surely 3D (menu rule)
// the same counting only vertices the GTE projected in the last few frames: a 2D menu drawn after
// the 3D is gone can meet old entries by chance (the race HUD's rev counter ticks, projected once,
// stay old: they are counted with the flags above)
static bool cur_prim_fresh3d = false, cur_prim_fresh_solid3d = false;
static bool in_hud = false;
static int scene3d = 0;  // 3D scene primitives since the frame started

static bool hud_page(const DrawCtx& d) { return d.tp_y == 0 && (d.tp_x == 320 || d.tp_x == 384); }

// letters of one text: same CLUT and row, each next to the previous one
static struct {
    int clut = -1, y = 0;
    float x0 = 0, pivot = 0;
    float ext0 = 0, ext1 = 0;  // whole text so far (native x)
    gl::Mark mark{};           // where its letters start in the OpenGL batch
} hud_text;

// GT_HUD_LOG=1 (testing): per frame, HUD-page 2D primitives seen after the scene vs squeezed
static int hud_seen = 0, hud_done = 0;
// The corners layout is for the race HUD only, recognised by the rev counter's GTE-rotated
// ticks (untextured 3D primitives on a HUD page). Other screens drawn over the race (results,
// countdown...) are laid out by the game as a whole and are squeezed around the centre. Decided
// from the previous HUD, since the ticks come in the middle of it.
static int dial_seen = 0;
static int dbg_tex2d = 0, dbg_unt3d = 0, sh_dial = 0, sh_scene = 0, menu2d = 0;
static bool sh_in = false;  // GT_HUD_LOG: HUD-page textured 2D / untextured 3D primitives
static bool race_hud = false;
static bool menu_ui = false;  // menus: the menu (on top of the background) has started this frame
static void prim_frame_log(const char* kind, bool is3d, const DrawCtx& d, int x0, int y0, int x1, int y1);
// whole: a new frame (buffer swap, screen clear); false: only the HUD restarts (a long run of
// scenery after it, inside the same frame): the layout is decided once per frame
static void hud_frame_start(bool whole = true) {
    prim_frame_log(whole ? "FRAME_START" : "HUD_RESTART", false, DrawCtx{}, 0, 0, 0, 0);
    if (!whole) {
        in_hud = false;
        hud_text.clut = -1;
        return;
    }
    static bool log = getenv("GT_HUD_LOG") != nullptr;
    if (log && hud_seen) LOGI("hud frame %lld: hud prims %d squeezed %d", (long long)frame_count(), hud_seen, hud_done);
    // only a whole HUD (about 180 primitives) decides the layout: a false start inside the scene
    // (a few primitives) must not switch it, or the HUD would jump between corners and centre
    // race HUD while the rev counter was seen in the last few frames
    static long long last_dial = -1000;
    // A menu drawn over a 3D scene (license test intro and results, replays behind a menu) can
    // have a few rev-counter look-alikes in the scene; but menus put their own text and pictures
    // (2D, textured, not from the HUD pages) on top of the scene, which the race HUD does not.
    static const int dial_min = 5;
    static const int menu_min = getenv("GT_MENU2D_MIN") ? atoi(getenv("GT_MENU2D_MIN")) : 40;
    if (menu2d >= menu_min) {
        last_dial = -1000;
        dial_seen = 0;
    }
    if (log) LOGI("hud frame %lld: dial prims %d tex2d %d unt3d %d shdial %d shscene %d menu2d %d race %d", (long long)frame_count(),
                  dial_seen, dbg_tex2d, dbg_unt3d, sh_dial, sh_scene, menu2d, (int)race_hud);
    // ... and only with the race HUD's amount of HUD-font text (in races 0-100 letters): the
    // results screen after a race (the car turning, "Novo recorde!", times) has over 120, and its
    // turning car puts 4-5 rev-counter look-alikes in the corner now and then, which switched the
    // layout to the race HUD's for a few frames (the screen flickered)
    if (dial_seen >= dial_min && dbg_tex2d <= 100) last_dial = frame_count();
    // once recognised, the race HUD lasts while its text is on screen (about 48 letters and
    // digits from the HUD font: times, speed, gear), even when fewer rev-counter ticks show
    // (camera fly-around before the start); menus have none, or well over 100
    static bool latched = false;
    bool hud_text_on = dbg_tex2d >= 40 && dbg_tex2d <= 100 && menu2d < menu_min;
    race_hud = frame_count() - last_dial <= 4 || (latched && hud_text_on);
    latched = race_hud;
    dbg_tex2d = dbg_unt3d = sh_dial = sh_scene = menu2d = 0;
    sh_in = false;
    if (log && hud_seen && hud_seen < 20) LOGI("hud frame %lld: false start (%d prims)", (long long)frame_count(), hud_seen);
    dial_seen = 0;
    menu_ui = false;
    hud_seen = hud_done = 0;
    in_hud = false;
    scene3d = 0;
    hud_text.clut = -1;
}

// should this primitive (native screen box x0..x1, top y0) be squeezed? pivot: the x it is
// squeezed towards. is_text: a textured rectangle (a letter, a digit, a gauge part)
// ---- menus in widescreen, "proportions" mode -------------------------------------------------
// The stretched picture keeps the original layout; each block of the menu (pieces that touch or
// overlap: a word, an icon, a list with its lines and text, a button) is squeezed to the right
// proportion around its own centre, so it stays where it is in the stretched picture and its parts
// stay together. Blocks are measured on the previous frame (menus are still), in coordinates
// relative to the frame being drawn (double buffering moves the drawing offset).
// (HUD WIDE "corners", hud_mode 2; with "4:3" the whole menu is squeezed around the centre)
static bool col_screen_cur = false, col_screen_prev = false;
// these screens are shown whole in 4:3 at the centre (true), or cut in three columns (false: the
// bars across the screen come apart)
static const bool col_as_43 = true;
// lit texels per screen column of the dark picture (this frame / the one before), to cut the
// columns where the picture is empty instead of through a title
static std::vector<int> col_prof_cur(1024, 0), col_prof_prev(1024, 0);
// dark samples of the large textured tiles of this frame / the one before, and which tiles they were
static int pic_dark_cur = 0, pic_n_cur = 0, pic_dark_prev = 0, pic_n_prev = 0;
static std::vector<uint64_t> pic_keys_cur, pic_keys_prev;
static float col_cut_lo = 0, col_cut_hi = 0;  // cuts chosen from the frame before (0: thirds)
// the gaps between the squeezed columns, within a tile's rows: black (the game does not clear
// what its picture covers, so the screen before would show through)
static void col_ranges(float L, float R, float a[3], float b[3], float p[3]);
static void col_gaps(float L, float R, int y0, int y1) {
    if (y1 <= y0) return;
    float a[3], b[3], p[3];
    col_ranges(L, R, a, b, p);
    float e0 = p[0] + (b[0] - p[0]) * 0.75f, s1 = p[1] + (a[1] - p[1]) * 0.75f;
    float e1 = p[1] + (b[1] - p[1]) * 0.75f, s2 = p[2] + (a[2] - p[2]) * 0.75f;
    if (s1 > e0) gl::fill_span(e0, y0, s1 - e0, y1 - y0, 0);
    if (s2 > e1) gl::fill_span(e1, y0, s2 - e1, y1 - y0, 0);
    if (col_as_43) {  // black bars at the sides of the 4:3 picture
        float l = p[0] + (L - p[0]) * 0.75f, r = p[2] + (R - p[2]) * 0.75f;
        gl::fill_span(L, y0, l - L, y1 - y0, 0);
        gl::fill_span(r, y0, R - r, y1 - y0, 0);
    }
}
static void col_cuts(float L, float R, float& c1, float& c2);
static float col_pivot(float L, float R, float xc) {
    float c1, c2;
    col_cuts(L, R, c1, c2);
    if (col_as_43) return (L + R) * 0.5f;
    return xc < c1 ? L : xc > c2 ? R : (L + R) * 0.5f;
}
// the screen is a page shown whole in 4:3 (see hud_squeeze_impl)
static bool page_screen() { return col_as_43 && (col_screen_cur || col_screen_prev); }
struct MBox { float x0, y0, x1, y1; };
static std::vector<MBox> mg_cur, mg_prev;
static void menu_groups_flip() {
    // union of overlapping or touching boxes (a margin of a few pixels joins letters and words)
    const float m = 5.0f;
    std::vector<MBox> b = std::move(mg_cur);
    mg_cur.clear();
    if (b.size() > 3000) b.resize(3000);
    std::vector<int> par(b.size());
    for (size_t i = 0; i < b.size(); i++) par[i] = (int)i;
    auto find = [&](int i) { while (par[i] != i) i = par[i] = par[par[i]]; return i; };
    for (size_t i = 0; i < b.size(); i++)
        for (size_t j = i + 1; j < b.size(); j++)
        {
            // pieces on the same line (overlapping rows) join across a word space too: about one
            // letter height, so the words of a text keep their spacing
            float hi = b[i].y1 - b[i].y0, hj = b[j].y1 - b[j].y0;
            bool same_line = b[i].y0 <= b[j].y1 && b[j].y0 <= b[i].y1;
            float mx = same_line ? std::max(m, std::min(hi, hj) * 2.0f) : m;  // "Save Replay ..."
            if (b[i].x0 - mx <= b[j].x1 && b[j].x0 - mx <= b[i].x1 && b[i].y0 - m <= b[j].y1 && b[j].y0 - m <= b[i].y1)
                par[find((int)i)] = find((int)j);
        }
    std::vector<MBox> g;
    std::vector<int> idx(b.size(), -1);
    for (size_t i = 0; i < b.size(); i++) {
        int r = find((int)i);
        if (idx[r] < 0) { idx[r] = (int)g.size(); g.push_back(b[i]); }
        MBox& o = g[idx[r]];
        o.x0 = std::min(o.x0, b[i].x0); o.y0 = std::min(o.y0, b[i].y0);
        o.x1 = std::max(o.x1, b[i].x1); o.y1 = std::max(o.y1, b[i].y1);
    }
    if (!g.empty() || !b.empty()) mg_prev = std::move(g);
    col_screen_prev = col_screen_cur;
    col_screen_cur = false;
    if (pic_n_cur > 0 || pic_n_prev > 0) {  // the picture's tiles, judged together (col_tile)
        pic_dark_prev = pic_dark_cur;
        pic_n_prev = pic_n_cur;
        pic_keys_prev.swap(pic_keys_cur);
        pic_dark_cur = pic_n_cur = 0;
        pic_keys_cur.clear();
    }
    // cuts: the emptiest column near 1/3 and 2/3 of the screen (thin horizontal lines, a few lit
    // texels, do not count); ties go to the column closest to the third
    col_cut_lo = col_cut_hi = 0;
    if (col_screen_prev) {
        DisplayInfo dsp = gpu_display();
        int w = std::min(dsp.w, 1024);
        auto pick = [&](int from, int to, int target) {
            int best = -1, bv = 1 << 30;
            for (int x = from; x < to; x++) {
                int v = std::max(0, col_prof_cur[x] - 4) * 1000 + std::abs(x - target);
                if (v < bv) { bv = v; best = x; }
            }
            return best;
        };
        if (w >= 256) {
            col_cut_lo = (float)pick(w / 8, w / 2, w / 3);
            col_cut_hi = (float)pick(w / 2, w * 7 / 8, w * 2 / 3);
        }
    }
    col_prof_prev.swap(col_prof_cur);
    std::fill(col_prof_cur.begin(), col_prof_cur.end(), 0);
}
DisplayInfo gpu_display();
// pivot for a menu piece (screen coordinates): the centre of its block, or its own. false: the
// block covers more than half of the screen (the Simulation map, drawn in 4-bit pieces): it is the
// background and stays stretched
static bool menu_group_pivot(float x0, float y0, float x1, float y1, bool textured, float& pivot) {
    // a large piece on its own is part of a picture and stays stretched, joining no block, so what
    // is drawn on top of it (the map's icons and names) keeps its own blocks: anything over 10% of
    // the screen, and textured tiles over 1% at least 48 pixels each way (the Simulation map is
    // made of 4-bit tiles; names are low and wide, icons small)
    DisplayInfo dsp = gpu_display();
    float scr = (float)dsp.w * (float)dsp.h;
    float pa = (x1 - x0) * (y1 - y0);
    if (scr > 0 && pa > 0.10f * scr) return false;
    if (scr > 0 && textured && pa > 0.01f * scr && x1 - x0 >= 48 && y1 - y0 >= 48) return false;
    float ox = (float)off_x, oy = (float)off_y;
    mg_cur.push_back(MBox{x0 - ox, y0 - oy, x1 - ox, y1 - oy});
    float cx = (x0 + x1) * 0.5f - ox, cy = (y0 + y1) * 0.5f - oy;
    // the largest block around it that is not the background (a list's text follows the list);
    // inside only background blocks (over 60% of the screen) it is background itself
    const MBox* best = nullptr;
    bool in_bg = false;
    for (auto& g : mg_prev) {
        if (cx < g.x0 || cx > g.x1 || cy < g.y0 || cy > g.y1) continue;
        float a = (g.x1 - g.x0) * (g.y1 - g.y0);
        if (scr > 0 && a > 0.6f * scr) { in_bg = true; continue; }
        if (!best || a > (best->x1 - best->x0) * (best->y1 - best->y0)) best = &g;
    }
    if (best) {
        // lists keep their alignment: blocks starting (or ending) at the same x as another block
        // are squeezed from that edge, not around their centres (left-aligned menu items)
        int same_left = 0, same_right = 0;
        for (auto& g : mg_prev) {
            if (&g == best || g.y1 < best->y0 - 60 || g.y0 > best->y1 + 60) continue;
            if (std::fabs(g.x0 - best->x0) <= 3) same_left++;
            if (std::fabs(g.x1 - best->x1) <= 3) same_right++;
        }
        if (same_left > 0 && same_right > 0) pivot = (best->x0 + best->x1) * 0.5f + ox;  // a centred stack
        else if (same_left > 0) pivot = best->x0 + ox;
        else if (same_right > 0) pivot = best->x1 + ox;
        else pivot = (best->x0 + best->x1) * 0.5f + ox;
    } else if (in_bg) return false;
    else pivot = (x0 + x1) * 0.5f;
    if (col_screen_prev) {  // a column screen: the block follows its column
        float L, R;
        DisplayInfo d2 = gpu_display();
        L = (float)d2.x;
        R = (float)(d2.x + d2.w);
        pivot = col_pivot(L, R, pivot);
    }
    return true;
}

// ---- menus in widescreen, "columns" for full-screen dark pictures ------------------------------
// Some menus (the garage, My Home, Load & Save) are one full-screen picture (icons, title, bars)
// with the list and the cursor drawn on top. In CANTOS mode such a picture is drawn in three
// columns: the left third squeezed to 4:3 against the left edge, the middle around the centre, the
// right third against the right edge; pieces on top follow the column of their block's centre.
// Only dark pictures (mostly black, like those menus) and 4-bit full-screen menu pages (see
// col_tile): the Simulation map and other photos stay stretched.

// is this piece a tile of a dark full-screen picture to be drawn in columns?
static bool col_tile(const DrawCtx& d, float x0, float y0, float x1, float y1, int u0, int v0, int u1, int v1) {
    if (hud_mode != 2 || !widescreen() || !d.textured || strcmp(g_cur_exe, "GTMAIN.EXE") == 0) return false;
    DisplayInfo di = gpu_display();
    float scr = (float)di.w * (float)di.h;
    if (g_wide_log && d.textured && x1 - x0 >= 48 && y1 - y0 >= 48) {
        static int nq = 0;
        if (nq++ < 40) LOGI("col check: box %.0f,%.0f-%.0f,%.0f scr %.0f", x0, y0, x1, y1, scr);
    }
    if (scr <= 0 || (x1 - x0) * (y1 - y0) <= 0.01f * scr || x1 - x0 < 48 || y1 - y0 < 48) return false;
    // dark: most texels transparent or nearly black (measured once per texture and position)
    // (cached: dark samples out of 144)
    static std::unordered_map<uint64_t, int> dark_cache;
    uint64_t ck = d.tkey ^ ((uint64_t)(uint32_t)((int)x0 | ((int)y0 << 12)) << 20) ^ (uint64_t)d.clut_x * 31 ^
                  (uint64_t)d.clut_y * 1009 ^ (uint64_t)d.tp_x * 7919 ^ (uint64_t)d.tp_y * 104729;
    if (dark_cache.size() > 4096) dark_cache.clear();
    const int n = 144;
    int dark = 0;
    if (auto it = dark_cache.find(ck); it != dark_cache.end() && d.tkey) {
        dark = it->second;
    } else {
        for (int j = 0; j < 12; j++)
            for (int i = 0; i < 12; i++) {
                int u = u0 + (u1 - u0) * i / 11, v = v0 + (v1 - v0) * j / 11;
                uint16_t t = sample_tex(d, u, v);
                int lum = (t & 31) + ((t >> 5) & 31) + ((t >> 10) & 31);
                if (lum <= 6) dark++;
            }
        if (d.tkey) dark_cache[ck] = dark;
        if (g_wide_log) {
            static int nl2 = 0;
            if (nl2++ < 400)
                LOGI("col tile: frame %lld box %.0f,%.0f-%.0f,%.0f uv %d,%d-%d,%d dark %d/%d da %d-%d", (long long)frame_count(), x0, y0,
                     x1, y1, u0, v0, u1, v1, dark, n, d.da_x1, d.da_x2);
        }
    }
    // Menu pages drawn as one 4-bit full-screen picture in 256x256 tiles (the Simulation pages:
    // car dealers and their New/Used/Special sub-screens, car details, tune-up parts, My Home,
    // License lists, event and track entry pages; the boot screens) are shown whole in 4:3 like the
    // garage, whatever their colours (a dealer's car photo, the orange rows of a License list).
    // Judged tile by tile on darkness, part of such a screen was squeezed and part stretched, so
    // rows, buttons and titles came apart (and the screen before showed through the gap). Only the
    // Simulation map, the same kind of picture, stays stretched: it is recognised by its palette.
    // GT_WIDE_LOG prints each tile's palette ("pal").
    uint32_t pal = 2166136261u;
    if (d.tp_depth == 0)
        for (int i = 0; i < 16; i++) pal = (pal ^ px(d.clut_x + i, d.clut_y)) * 16777619u;
    static const uint32_t sim_map_pal = 0xa8b12598u;  // the map's 16 colours (USA v1.1)
    bool page_tile = d.tp_depth == 0 && x1 - x0 >= 128 && y1 - y0 >= 128;
    if (g_wide_log && page_tile) {
        static uint32_t last_pal = 1;
        if (pal != last_pal) LOGI("col page tile: frame %lld box %.0f,%.0f-%.0f,%.0f pal %08x", (long long)frame_count(), x0, y0, x1, y1, pal);
        last_pal = pal;
    }
    if (page_tile && pal == sim_map_pal) return false;
    // Other pictures: the tiles of one picture are judged together, as measured on the frame
    // before (menus are drawn again every frame) when this tile was in it, over 45% dark; a tile
    // new to the screen is judged alone (70%) for that one frame.
    pic_dark_cur += dark;
    pic_n_cur += n;
    if (pic_keys_cur.size() < 512) pic_keys_cur.push_back(ck);
    bool is_dark = page_tile || dark * 100 >= n * 70;
    if (!page_tile && pic_n_prev > 0 && std::find(pic_keys_prev.begin(), pic_keys_prev.end(), ck) != pic_keys_prev.end())
        is_dark = pic_dark_prev * 100 >= pic_n_prev * 45;
    if (!is_dark) return false;
    col_screen_cur = true;
    // lit texels per column (every other row), relative to the screen's left edge: only for the
    // three-column layout (where to cut); the 4:3 layout does not need it
    if (!col_as_43) {
        float L, R;
        DisplayInfo dsp = gpu_display();
        L = (float)dsp.x;
        R = (float)(dsp.x + dsp.w);
        (void)R;
        int xa = std::max((int)x0, (int)L), xb = std::min((int)x1, (int)L + 1023);
        for (int x = xa; x < xb; x++) {
            int u = u0 + (int)((float)(x - x0) * (float)(u1 - u0 + 1) / std::max(1.0f, x1 - x0));
            int lit = 0;
            for (int y = (int)y0; y < (int)y1; y += 2) {
                int v = v0 + (int)((float)(y - y0) * (float)(v1 - v0 + 1) / std::max(1.0f, y1 - y0));
                uint16_t t = sample_tex(d, u, v);
                if ((t & 31) + ((t >> 5) & 31) + ((t >> 10) & 31) > 6) lit++;
            }
            col_prof_cur[x - (int)L] += lit;
        }
    }
    return true;
}
// columns of the screen: source range a..b and the pivot it is squeezed to
static void col_cuts(float L, float R, float& c1, float& c2) {
    float aw = R - L;
    c1 = col_cut_lo > 0 ? L + col_cut_lo : L + aw / 3;
    c2 = col_cut_hi > 0 ? L + col_cut_hi : R - aw / 3;
}
static void col_ranges(float L, float R, float a[3], float b[3], float p[3]) {
    float c1, c2;
    col_cuts(L, R, c1, c2);
    float c = (L + R) * 0.5f;
    a[0] = L;  b[0] = c1; p[0] = col_as_43 ? c : L;
    a[1] = c1; b[1] = c2; p[1] = c;
    a[2] = c2; b[2] = R;  p[2] = col_as_43 ? c : R;
}

// horizontal span of the screen a menu primitive belongs to: its drawing area, or the displayed
// picture's columns when the game clips to a smaller box inside it (the garage list draws its
// rows with the list's own area: "wide" and the centre must still be the screen's)
DisplayInfo gpu_display();
static void menu_span(int da_x1, int da_x2, float& L, float& R) {
    L = (float)da_x1;
    R = (float)(da_x2 + 1);
    DisplayInfo di = gpu_display();
    if (di.w >= 256 && R - L < di.w * 0.9f && da_x1 >= di.x && da_x2 < di.x + di.w) {
        L = (float)di.x;
        R = (float)(di.x + di.w);
    }
}
static bool hud_squeeze_impl(const DrawCtx& d, bool is3d, float x0, float x1, float y0, float y1, bool is_text, float& pivot);
// GT_PRIM_FRAMES also lists each squeeze decision ("  sq" squeezed, "  --" kept); fresh: recent 3D
static bool hud_squeeze(const DrawCtx& d, bool is3d, float x0, float x1, float y0, float y1, bool is_text, float& pivot) {
    bool r = hud_squeeze_impl(d, is3d, x0, x1, y0, y1, is_text, pivot);
    prim_frame_log(r ? (cur_prim_fresh3d && is3d ? "  sq-fresh3d" : "  sq") : (cur_prim_fresh3d && is3d ? "  ---fresh3d" : "  --"),
                   is3d, d, (int)x0, (int)y0, (int)x1, (int)y1);
    return r;
}
static bool hud_squeeze_impl(const DrawCtx& d, bool is3d, float x0, float x1, float y0, float y1, bool is_text, float& pivot) {
    if (hud_page(d) && d.textured && !is3d) dbg_tex2d++;
    if (hud_page(d) && !d.textured && is3d) dbg_unt3d++;
    if (!hud_page(d)) {
        if (is3d && !sh_in) sh_scene++;
        if (!is3d && d.textured && sh_scene >= 100) menu2d++;
    } else {
        if (!sh_in && !is3d && !d.semi && sh_scene >= 100) sh_in = true;
        if (sh_in && is3d && !d.textured) sh_dial++;
    }
    if (!hud_mode || !widescreen()) {
        in_hud = false;
        return false;
    }
    // menus, and screens in GTMAIN without the race HUD (license test intro and results,
    // race results): menu rule
    if (strcmp(g_cur_exe, "GTMAIN.EXE") != 0 || (!race_hud && !(in_hud && is3d && !d.textured && hud_page(d)))) {
        // a rev counter appearing: only in its corner (lower right). The car's front seen head-on
        // (license test intro) also has untextured GTE polygons that keep a HUD texpage; menus
        // can meet old PGXP entries with their wide underlines. The ticks are small, and may have
        // been projected well before the race starts (so their PGXP entries can be old).
        if (is3d && !d.textured && hud_page(d) && x1 - x0 <= 40 && y1 - y0 <= 40 && (x0 + x1) * 0.5f > d.da_x1 + (d.da_x2 + 1 - d.da_x1) * (2.0f / 3) &&
            y0 > (d.da_y1 + d.da_y2) * 0.5f)
            dial_seen++;
        // menus: text, logos, icons and small boxes keep their shape, laid out 4:3 in the centre;
        // pictures (backgrounds, photos, wide bars) stretch to fill 16:9; the 3D car is already
        // projected for 16:9
        // The game paints the background first (in pieces of any size: 8/15-bit pictures) and the
        // menu on top: everything from the first menu element (a 4-bit or untextured primitive)
        // to the end of the frame keeps its shape (text, squares and their shadows, selection
        // bars, logos); the background before it stretches whole.
        in_hud = false;
        float L, R;
        menu_span(d.da_x1, d.da_x2, L, R);
        float aw = R - L, w = x1 - x0;
        // text drawn with polygons over a 3D scene can share a corner with it by chance: only
        // polygons with two or more GTE vertices are 3D here
        bool f3d = is3d && cur_prim_fresh3d;
        // wide pieces: what covers (almost) the whole width stays stretched (full-screen boxes, header
        // bars), and so do wide pictures; wide lines, rows and frames of the menu itself (a list in
        // the garage) keep their shape with the rest, or they would cover the icons beside them
        bool wide = w > aw * 0.6f, full = w > aw * 0.9f;
        if (wide) {  // GT_WIDE_LOG (testing): wide menu pieces and what happens to them
            static bool wl = g_wide_log;
            static int nw = 0;
            if (wl && nw++ < 400)
                LOGI("wide: tex %d depth %d semi %d 3d %d box %.0f,%.0f-%.0f,%.0f aw %.0f menu_ui %d full %d", (int)d.textured,
                     d.tp_depth, (int)d.semi, (int)is3d, x0, y0, x1, y1, aw, (int)menu_ui, (int)full);
        }
        {  // GT_WIDE_LOG (testing): also the medium and large pieces of a menu (maps, pictures)
            static bool wl = g_wide_log;
            static int nm = 0;
            DisplayInfo dd = gpu_display();
            if (wl && (x1 - x0) * (y1 - y0) > 0.01f * dd.w * dd.h && nm++ < 600)
                LOGI("piece: tex %d depth %d tp %d,%d box %.0f,%.0f-%.0f,%.0f menu_ui %d", (int)d.textured, d.tp_depth,
                     d.tp_x, d.tp_y, x0, y0, x1, y1, (int)menu_ui);
        }
        if (aw < 64 || (f3d && (cur_prim_fresh_solid3d || !hud_page(d))) || full) return false;
        // on a page shown whole in 4:3 (col_tile: a dark picture or a 4-bit menu page, this frame
        // or the one before) everything drawn on top belongs to the page: squeezed around the
        // centre, without the background and block tests below. While a list scrolls (Used Car
        // line-up) its rows, separator lines and highlight bar join into one block taller than the
        // screen, which those tests took for a background: the list came out stretched.
        if (page_screen()) {
            menu_ui = true;
            pivot = (L + R) * 0.5f;
            return true;
        }
        if (!menu_ui) {
            if (d.textured && d.tp_depth >= 1) return false;  // still the background
            menu_ui = true;
        }
        if (wide && d.textured && d.tp_depth >= 1) return false;
        // menus are laid out 4:3 at the centre as a whole (menu_blocks: each block in its place);
        // large picture pieces (the Simulation map) still stay stretched
        if (hud_mode == 2 && !menu_group_pivot(x0, y0, x1, y1, d.textured, pivot)) return false;
        if (!menu_blocks || hud_mode != 2) pivot = (L + R) * 0.5f;
        return true;
    }
    static int scene_run = 0;  // scene primitives in a row while the HUD state is on
    // untextured primitives keep whatever texpage was set last: a 2D box inside the HUD (the
    // gear box) can carry a scene page, depending on what the scene drew before
    // a flat box can share a corner with a PGXP entry by chance (an old one, or one of the
    // thousands the scene projects every frame): here it is 3D only with two or more recent ones
    bool flat = !(is3d && cur_prim_fresh_solid3d);
    // ... and it may be the first HUD element of the frame, right after the scene (the gear box,
    // when the camera puts a long run of scenery after the first HUD parts): a small solid flat
    // box after the scene starts the HUD too
    bool hud_box = flat && !d.textured &&
                   (in_hud || (!d.semi && scene3d >= 100 && x1 - x0 <= 40 && y1 - y0 <= 40));
    if (!hud_page(d) && !hud_box) {  // the scene, before and after the HUD
        if (in_hud && is3d && ++scene_run >= 40) {
            // a long run of scene drawing: a new frame began without the buffer swap being seen
            // (otherwise its untextured parts, which keep the HUD's texpage from the frame before,
            // would be squeezed: a stretched "ghost" of the car). Dust and sparks are only a few.
            hud_frame_start(false);
            scene3d = std::max(scene_run, 100);  // a whole scene run: what follows can be the HUD
            scene_run = 0;
        } else if (is3d && !in_hud) {
            scene3d++;
        }
        return false;
    }
    scene_run = 0;
    // the HUD starts with an opaque 2D primitive: dust, smoke and glows drawn inside the scene
    // with a HUD page are semi-transparent (and the player's car uses page 384 for 3D parts)
    if (!in_hud && flat && !d.semi && scene3d >= 100) in_hud = true;
    bool counted = !is3d && scene3d >= 100 && (in_hud || !d.semi);
    if (counted) hud_seen++;
    if (!in_hud) return false;
    float L = (float)d.da_x1, R = (float)(d.da_x2 + 1), aw = R - L;
    if (aw < 64) return false;
    if (counted) hud_done++;
    if (is3d && !d.textured) dial_seen++;
    float c = (L + R) * 0.5f;
    if (hud_mode == 1 || !race_hud) {
        pivot = c;
        return true;
    }
    auto zone = [&](float xc) { return xc < L + aw / 3 ? L : xc > R - aw / 3 ? R : c; };
    int clut = d.clut_x | (d.clut_y << 16);
    // texts are drawn one letter at a time, right to left; the gap between words of the big font
    // is wider than between letters
    bool same_text = is_text && d.textured && hud_text.clut == clut && std::abs((int)y0 - hud_text.y) <= 4 &&
                     std::fabs(x1 - hud_text.x0) <= 40;
    if (same_text) {
        // the corner follows the whole text drawn so far (a centred title starts with letters in
        // the right third); letters already placed move along when it changes
        hud_text.ext0 = std::min(hud_text.ext0, x0);
        hud_text.ext1 = std::max(hud_text.ext1, x1);
        float np = zone((hud_text.ext0 + hud_text.ext1) * 0.5f);
        if (np != hud_text.pivot) {
            gl::shift_x(hud_text.mark, (np - hud_text.pivot) * 0.25f);
            hud_text.pivot = np;
        }
        pivot = np;
        hud_text.x0 = x0;
        return true;
    }
    pivot = zone((x0 + x1) * 0.5f);
    if (is_text && d.textured) {
        hud_text.clut = clut;
        hud_text.y = (int)y0;
        hud_text.x0 = x0;
        hud_text.ext0 = x0;
        hud_text.ext1 = x1;
        hud_text.pivot = pivot;
        hud_text.mark = gl::batch_mark();
    } else {
        hud_text.clut = -1;
    }
    return true;
}
static inline float hud_x(float x, float pivot) { return pivot + (x - pivot) * 0.75f; }

void gpu_set_hud_mode(int m) { hud_mode = std::clamp(m, 0, 2); }
int gpu_hud_mode() { return hud_mode; }

// ---- triangles ------------------------------------------------------------------------
static inline int64_t edge(const Vertex& a, const Vertex& b, int64_t x, int64_t y) {
    return (int64_t)(b.x - a.x) * (y - a.y) - (int64_t)(b.y - a.y) * (x - a.x);
}

static inline int ceil_sub(int32_t v) { return (int)((v + (1 << SUB) - 1) >> SUB); }

static void draw_triangle(const DrawCtx& d, Vertex v0, Vertex v1, Vertex v2, Band band) {
    int64_t area = edge(v0, v1, v2.x, v2.y);
    if (area == 0) return;
    if (area < 0) { std::swap(v1, v2); area = -area; }
    // sample points are integer internal-resolution coordinates
    int minx = ceil_sub(std::min({v0.x, v1.x, v2.x})), maxx = ceil_sub(std::max({v0.x, v1.x, v2.x}));
    int miny = ceil_sub(std::min({v0.y, v1.y, v2.y})), maxy = ceil_sub(std::max({v0.y, v1.y, v2.y}));
    minx = std::max(minx, d.da_x1 << sh); maxx = std::min(maxx, (d.da_x2 + 1) << sh);
    miny = std::max(miny, d.da_y1 << sh); maxy = std::min(maxy, (d.da_y2 + 1) << sh);
    if (minx >= maxx || miny >= maxy) return;

    // attribute gradients per internal pixel (fixed 16.16)
    const int64_t lim = (int64_t)1 << 40;
    auto grad = [&](int a0, int a1, int a2, int64_t& ddx, int64_t& ddy) {
        int64_t dx1 = v1.x - v0.x, dy1 = v1.y - v0.y, dx2 = v2.x - v0.x, dy2 = v2.y - v0.y;
        int64_t da1 = a1 - a0, da2 = a2 - a0;
        int64_t den = dx1 * dy2 - dx2 * dy1;
        ddx = std::clamp(((da1 * dy2 - da2 * dy1) << (16 + SUB)) / den, -lim, lim);
        ddy = std::clamp(((da2 * dx1 - da1 * dx2) << (16 + SUB)) / den, -lim, lim);
    };
    int64_t rdx = 0, rdy = 0, gdx = 0, gdy = 0, bdx = 0, bdy = 0, udx = 0, udy = 0, vdx = 0, vdy = 0;
    if (d.gouraud) {
        grad(v0.r, v1.r, v2.r, rdx, rdy);
        grad(v0.g, v1.g, v2.g, gdx, gdy);
        grad(v0.b, v1.b, v2.b, bdx, bdy);
    }
    if (d.textured) {
        grad(v0.u, v1.u, v2.u, udx, udy);
        grad(v0.v, v1.v, v2.v, vdx, vdy);
    }
    // top-left rule: an edge is "top" or "left" if ... (with CCW positive area in y-down space)
    auto is_tl = [](const Vertex& a, const Vertex& b) {
        int dy = b.y - a.y, dx = b.x - a.x;
        return dy < 0 || (dy == 0 && dx > 0);
    };
    int bias0 = is_tl(v1, v2) ? 0 : -1;
    int bias1 = is_tl(v2, v0) ? 0 : -1;
    int bias2 = is_tl(v0, v1) ? 0 : -1;
    const int64_t one = 1 << SUB;
    int64_t s0 = -(int64_t)(v2.y - v1.y) * one, s1 = -(int64_t)(v0.y - v2.y) * one, s2 = -(int64_t)(v1.y - v0.y) * one;

    // attribute value at (x, y) = a0 + (ddx * (x - x0) + ddy * (y - y0)), positions in SUB units
    auto start = [&](int a0, int64_t ddx, int64_t ddy, int64_t fx, int64_t fy) {
        return ((int64_t)a0 << 16) + ((ddx * fx + ddy * fy) >> SUB) + 0x8000;
    };
    for (int y = miny; y < maxy; y++) {
        if (!band.mine(y)) continue;
        int64_t sx = (int64_t)minx << SUB, sy = (int64_t)y << SUB;
        int64_t w0 = edge(v1, v2, sx, sy), w1 = edge(v2, v0, sx, sy), w2 = edge(v0, v1, sx, sy);
        // skip the empty span left of the triangle on this row
        int x = minx;
        auto first_inside = [&](int64_t w, int64_t s, int bias) -> int64_t {
            if (w + bias >= 0) return 0;
            if (s <= 0) return INT64_MAX;
            return (-(w + bias) + s - 1) / s;
        };
        int64_t skip = std::max({first_inside(w0, s0, bias0), first_inside(w1, s1, bias1), first_inside(w2, s2, bias2)});
        if (skip >= maxx - minx) continue;
        x += (int)skip;
        w0 += s0 * skip; w1 += s1 * skip; w2 += s2 * skip;
        int64_t fx = ((int64_t)x << SUB) - v0.x, fy = sy - v0.y;
        int64_t ra = 0, ga = 0, ba = 0, ua = 0, va = 0;
        if (d.gouraud) {
            ra = start(v0.r, rdx, rdy, fx, fy);
            ga = start(v0.g, gdx, gdy, fx, fy);
            ba = start(v0.b, bdx, bdy, fx, fy);
        }
        if (d.textured) {
            ua = start(v0.u, udx, udy, fx, fy);
            va = start(v0.v, vdx, vdy, fx, fy);
        }
        for (; x < maxx; x++, w0 += s0, w1 += s1, w2 += s2, ra += rdx, ga += gdx, ba += bdx, ua += udx, va += vdx) {
            if (w0 + bias0 < 0 || w1 + bias1 < 0 || w2 + bias2 < 0) {
                // convex: once inside, leaving means the span is done
                if (x > minx + skip) break;
                continue;
            }
            int r = v0.r, g = v0.g, b = v0.b, u = 0, v = 0, uf = 0, vf = 0;
            if (d.gouraud) {
                r = std::clamp((int)(ra >> 16), 0, 255);
                g = std::clamp((int)(ga >> 16), 0, 255);
                b = std::clamp((int)(ba >> 16), 0, 255);
            }
            if (d.textured) {
                u = std::clamp((int)(ua >> 16), 0, 255);
                v = std::clamp((int)(va >> 16), 0, 255);
                if (d.rep) {
                    uf = (int)((ua >> 8) & 0xFF);
                    vf = (int)((va >> 8) & 0xFF);
                }
            }
            plot(d, x, y, r, g, b, u, v, uf, vf);
        }
    }
}

// ---- rectangles / lines / fills ---------------------------------------------------------
static void draw_rect(const DrawCtx& d, int x, int y, int w, int h, int r, int g, int b, int u0, int v0, Band band) {
    int s = 1 << sh;
    int x0 = std::max(x, (int)d.da_x1) * s, y0 = std::max(y, (int)d.da_y1) * s;
    int x1 = std::min(x + w, d.da_x2 + 1) * s, y1 = std::min(y + h, d.da_y2 + 1) * s;
    DrawCtx dd = d;
    dd.do_dither = false;  // rectangles are never dithered
    for (int yy = y0; yy < y1; yy++) {
        if (!band.mine(yy)) continue;
        for (int xx = x0; xx < x1; xx++)
            plot(dd, xx, yy, r, g, b, u0 + ((xx - x * s) >> sh), v0 + ((yy - y * s) >> sh),
                 ((xx - x * s) & (s - 1)) << (8 - sh), ((yy - y * s) & (s - 1)) << (8 - sh));
    }
}

static void draw_line(const DrawCtx& d, Vertex a, Vertex b, Band band) {
    int dx = b.nx - a.nx, dy = b.ny - a.ny;
    if (std::abs(dx) >= 1024 || std::abs(dy) >= 512) return;
    int n = std::max(std::abs(dx), std::abs(dy));
    int s = 1 << sh;
    for (int i = 0; i <= n; i++) {
        int x = n ? a.nx + dx * i / n : a.nx;
        int y = n ? a.ny + dy * i / n : a.ny;
        if (x < d.da_x1 || x > d.da_x2 || y < d.da_y1 || y > d.da_y2) continue;
        int r = a.r, g = a.g, bb = a.b;
        if (d.gouraud && n) {
            r = a.r + (b.r - a.r) * i / n;
            g = a.g + (b.g - a.g) * i / n;
            bb = a.b + (b.b - a.b) * i / n;
        }
        for (int j = 0; j < s; j++) {
            if (!band.mine(y * s + j)) continue;
            for (int k = 0; k < s; k++) plot(d, x * s + k, y * s + j, r, g, bb, 0, 0);
        }
    }
}

static void do_fill(int x, int y, int w, int h, uint16_t col, Band band) {
    int s = 1 << sh;
    for (int yy = 0; yy < h * s; yy++) {
        int hy = (y * s + yy) & (VH - 1);
        if (!band.mine(hy)) continue;
        for (int xx = 0; xx < w * s; xx++) hpx(x * s + xx, hy) = col;
    }
}

// ---- render queue -------------------------------------------------------------------------
// At internal scales above 1x primitives are queued and rasterized by worker threads while
// the emulated CPU keeps running. The queue is drained (gpu_sync) before anything reads
// VRAM on the emulation thread, and before queuing a primitive whose texture/CLUT area may
// have been written by primitives still in the queue (render-to-texture).
enum JobKind : uint8_t { JOB_TRI, JOB_RECT, JOB_LINE, JOB_FILL, JOB_CONVERT, JOB_COPY };
struct Job {
    JobKind kind;
    DrawCtx d;
    Vertex v[3];  // triangle / line vertices; rect: v[0].nx/ny pos, v[1].nx/ny size, v[0].u/v
    uint32_t* dst;  // JOB_CONVERT: ARGB output (v[0] = internal-res origin, v[1] = size)
    int pitch;      // JOB_COPY: v[0] = src, v[1] = dst, v[2] = size (native, nx/ny)
};

static void do_copy(const Job& j, Band band) {
    int sx = j.v[0].nx, sy = j.v[0].ny, dx = j.v[1].nx, dy = j.v[1].ny, w = j.v[2].nx, h = j.v[2].ny;
    int s = 1 << sh;
    for (int yy = 0; yy < h * s; yy++) {
        if (!band.mine((dy * s + yy) & (VH - 1))) continue;
        for (int xx = 0; xx < w * s; xx++) {
            uint16_t src = hpx(sx * s + xx, sy * s + yy);
            uint16_t& d = hpx(dx * s + xx, dy * s + yy);
            if (j.d.mask_check && (d & 0x8000)) continue;
            d = src | (j.d.mask_set ? 0x8000 : 0);
        }
    }
}

// 15-bit VRAM pixel -> ARGB8888
static uint32_t rgb_lut[32768];
static struct LutInit {
    LutInit() {
        for (uint32_t p = 0; p < 32768; p++) {
            uint32_t r = (p & 31) << 3, g = ((p >> 5) & 31) << 3, b = ((p >> 10) & 31) << 3;
            r |= r >> 5; g |= g >> 5; b |= b >> 5;
            rgb_lut[p] = 0xFF000000u | (r << 16) | (g << 8) | b;
        }
    }
} lut_init;

static void do_convert(const Job& j, Band band) {
    int x0 = j.v[0].nx, y0 = j.v[0].ny, w = j.v[1].nx, h = j.v[1].ny;
    for (int y = 0; y < h; y++) {
        int vy = (y0 + y) & (VH - 1);
        if (!band.mine(vy)) continue;
        const uint16_t* row = &vram[(size_t)vy << (10 + sh)];
        uint32_t* out = j.dst + (size_t)y * j.pitch;
        if (x0 + w <= VW) {
            row += x0;
            for (int x = 0; x < w; x++) out[x] = rgb_lut[row[x] & 0x7FFF];
        } else {
            for (int x = 0; x < w; x++) out[x] = rgb_lut[row[(x0 + x) & (VW - 1)] & 0x7FFF];
        }
    }
}

static constexpr int kQueueSize = 1 << 14;
static Job queue[kQueueSize];
static std::atomic<uint64_t> q_head{0};  // jobs published
static int n_workers = 0;
struct alignas(64) WorkerState {
    std::atomic<uint64_t> done{0};
    std::thread th;
};
static WorkerState* workers = nullptr;
static std::atomic<bool> workers_quit{false};
static std::mutex q_mutex;
static std::condition_variable q_cv;
static std::atomic<int> q_sleepers{0};
static bool threaded = false;  // queue in use (scale > 1 and workers available)

// Hazard tracking between the emulation thread and the workers: VRAM areas written and read
// by queued jobs since the last sync, in 16x8 native-pixel tiles (8 rows, so a framebuffer
// ending at line 215 does not overlap textures stored from line 216). A job is queued only if
// it reads nothing pending to be written and writes nothing pending to be read; otherwise
// the queue is drained first. Coordinates wrap around VRAM like the hardware does.
struct Rgn { int x0, y0, x1, y1; };  // native, exclusive end
struct TileMap {
    uint64_t bits[64];
    bool any;
    static void norm(Rgn& r) {
        if (r.x1 - r.x0 >= 1024) { r.x0 = 0; r.x1 = 1024; }
        if (r.y1 - r.y0 >= 512) { r.y0 = 0; r.y1 = 512; }
    }
    void mark(Rgn r) {
        norm(r);
        if (r.x1 <= r.x0 || r.y1 <= r.y0) return;
        for (int ty = r.y0 >> 3; ty <= (r.y1 - 1) >> 3; ty++)
            for (int tx = r.x0 >> 4; tx <= (r.x1 - 1) >> 4; tx++) bits[ty & 63] |= 1ull << (tx & 63);
        any = true;
    }
    bool test(Rgn r) const {
        if (!any) return false;
        norm(r);
        if (r.x1 <= r.x0 || r.y1 <= r.y0) return false;
        for (int ty = r.y0 >> 3; ty <= (r.y1 - 1) >> 3; ty++)
            for (int tx = r.x0 >> 4; tx <= (r.x1 - 1) >> 4; tx++)
                if (bits[ty & 63] & (1ull << (tx & 63))) return true;
        return false;
    }
    void clear() { memset(bits, 0, sizeof bits); any = false; }
};
static TileMap pend_write, pend_read;

static void run_job(const Job& j, Band band) {
    switch (j.kind) {
    case JOB_TRI: draw_triangle(j.d, j.v[0], j.v[1], j.v[2], band); break;
    case JOB_RECT:
        draw_rect(j.d, j.v[0].nx, j.v[0].ny, j.v[1].nx, j.v[1].ny, j.v[0].r, j.v[0].g, j.v[0].b, j.v[0].u, j.v[0].v, band);
        break;
    case JOB_LINE: draw_line(j.d, j.v[0], j.v[1], band); break;
    case JOB_FILL: do_fill(j.v[0].nx, j.v[0].ny, j.v[1].nx, j.v[1].ny, (uint16_t)j.v[0].r, band); break;
    case JOB_CONVERT: do_convert(j, band); break;
    case JOB_COPY: do_copy(j, band); break;
    }
}

static void worker_main(int id) {
    WorkerState& me = workers[id];
    Band band{id, n_workers};
    for (;;) {
        uint64_t done = me.done.load(std::memory_order_relaxed);
        uint64_t head = q_head.load(std::memory_order_acquire);
        if (done < head) {
            run_job(queue[done % kQueueSize], band);
            me.done.store(done + 1, std::memory_order_release);
            continue;
        }
        if (workers_quit.load()) return;
        // brief spin, then sleep until new work is published
        bool got = false;
        for (int i = 0; i < 4000 && !got; i++) {
            _mm_pause();
            got = q_head.load(std::memory_order_acquire) > done;
        }
        if (got) continue;
        std::unique_lock<std::mutex> lk(q_mutex);
        q_sleepers++;
        q_cv.wait_for(lk, std::chrono::milliseconds(2),
                      [&] { return q_head.load(std::memory_order_acquire) > done || workers_quit.load(); });
        q_sleepers--;
    }
}

static uint64_t min_done() {
    uint64_t m = UINT64_MAX;
    for (int i = 0; i < n_workers; i++) m = std::min(m, workers[i].done.load(std::memory_order_acquire));
    return m;
}

static void wake_workers() {
    if (q_sleepers.load(std::memory_order_relaxed) > 0) {
        std::lock_guard<std::mutex> lk(q_mutex);
        q_cv.notify_all();
    }
}

// wait until every queued primitive has been rendered
uint64_t g_gpu_stalls = 0;  // syncs that had to wait (profiling)
double g_gpu_wait_s = 0, g_gpu_full_s = 0;
static double wall() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
uint64_t g_gpu_stall_why[4];  // 0 other, 1 texture hazard, 2 upload, 3 download

static void gpu_sync_why(int why) {
    if (threaded && min_done() < q_head.load(std::memory_order_relaxed)) g_gpu_stall_why[why]++;
    gpu_sync();
}

void gpu_sync() {
    if (!threaded) return;
    uint64_t head = q_head.load(std::memory_order_relaxed);
    if (min_done() < head) {
        g_gpu_stalls++;
        double t = wall();
        wake_workers();
        while (min_done() < head) _mm_pause();
        g_gpu_wait_s += wall() - t;
    }
    pend_write.clear();
    pend_read.clear();
}

static void submit(const Job& j) {
    if (!threaded) {
        run_job(j, Band{0, 1});
        return;
    }
    uint64_t head = q_head.load(std::memory_order_relaxed);
    if (head - min_done() >= kQueueSize) {
        double t = wall();
        wake_workers();
        while (head - min_done() >= kQueueSize) _mm_pause();
        g_gpu_full_s += wall() - t;
    }
    queue[head % kQueueSize] = j;
    q_head.store(head + 1, std::memory_order_release);
    if ((head & 31) == 0) wake_workers();
}

// native area a job writes (for hazard tracking)
static int job_writes(const Job& j, Rgn* out) {
    auto clip = [&](int x0, int y0, int x1, int y1) {
        return Rgn{std::max(x0, (int)j.d.da_x1), std::max(y0, (int)j.d.da_y1), std::min(x1, j.d.da_x2 + 1),
                   std::min(y1, j.d.da_y2 + 1)};
    };
    switch (j.kind) {
    case JOB_TRI:
        // sub-pixel (PGXP) vertices can lie up to 2 native pixels from the integer ones
        out[0] = clip(std::min({j.v[0].nx, j.v[1].nx, j.v[2].nx}) - 2, std::min({j.v[0].ny, j.v[1].ny, j.v[2].ny}) - 2,
                      std::max({j.v[0].nx, j.v[1].nx, j.v[2].nx}) + 2, std::max({j.v[0].ny, j.v[1].ny, j.v[2].ny}) + 2);
        return 1;
    case JOB_LINE:
        out[0] = clip(std::min(j.v[0].nx, j.v[1].nx), std::min(j.v[0].ny, j.v[1].ny), std::max(j.v[0].nx, j.v[1].nx) + 1,
                      std::max(j.v[0].ny, j.v[1].ny) + 1);
        return 1;
    case JOB_RECT:
        out[0] = clip(j.v[0].nx, j.v[0].ny, j.v[0].nx + j.v[1].nx, j.v[0].ny + j.v[1].ny);
        return 1;
    case JOB_FILL:
        out[0] = Rgn{j.v[0].nx, j.v[0].ny, j.v[0].nx + j.v[1].nx, j.v[0].ny + j.v[1].ny};
        return 1;
    case JOB_COPY:
        out[0] = Rgn{j.v[1].nx, j.v[1].ny, j.v[1].nx + j.v[2].nx, j.v[1].ny + j.v[2].ny};
        return 1;
    case JOB_CONVERT: return 0;
    }
    return 0;
}

// texture page and CLUT area a textured primitive reads
static int texture_reads(const DrawCtx& d, int umin, int umax, int vmin, int vmax, Rgn* out) {
    if (!d.textured) return 0;
    int shift = d.tp_depth == 0 ? 2 : d.tp_depth == 1 ? 1 : 0;
    if (d.tw_mask_x || umin < 0 || umax > 255) { umin = 0; umax = 255; }
    if (d.tw_mask_y || vmin < 0 || vmax > 255) { vmin = 0; vmax = 255; }
    out[0] = Rgn{d.tp_x + (umin >> shift), d.tp_y + vmin, d.tp_x + (umax >> shift) + 1, d.tp_y + vmax + 1};
    if (d.tp_depth == 2) return 1;
    out[1] = Rgn{d.clut_x, d.clut_y, d.clut_x + (d.tp_depth == 0 ? 16 : 256), d.clut_y + 1};
    return 2;
}

static void gen_bump(Rgn r);

static void queue_job(const Job& j, const Rgn* reads = nullptr, int nreads = 0) {
    {
        Rgn w[1];
        if (job_writes(j, w)) {
            gen_bump(w[0]);
            if (gl_on) gl::mark_native(gl::Rect{w[0].x0, w[0].y0, w[0].x1, w[0].y1});
        }
    }
    if (threaded) {
        Rgn w[1];
        int nw = job_writes(j, w);
        bool hz = false;
        for (int i = 0; i < nreads && !hz; i++) hz = pend_write.test(reads[i]);  // read after write
        bool raw = hz;
        for (int i = 0; i < nw && !hz; i++) hz = pend_read.test(w[i]);  // write after read
        if (hz) {
            static int logged = 0;
            if (logged < 40 && getenv("GT_HAZARD_LOG")) {
                logged++;
                LOGI("hazard (%s) job %d: write %d,%d-%d,%d read %d,%d-%d,%d", raw ? "RAW" : "WAR", j.kind, nw ? w[0].x0 : 0,
                     nw ? w[0].y0 : 0, nw ? w[0].x1 : 0, nw ? w[0].y1 : 0, nreads ? reads[0].x0 : 0, nreads ? reads[0].y0 : 0,
                     nreads ? reads[0].x1 : 0, nreads ? reads[0].y1 : 0);
            }
            gpu_sync_why(1);
        }
        for (int i = 0; i < nw; i++) pend_write.mark(w[i]);
        for (int i = 0; i < nreads; i++) pend_read.mark(reads[i]);
    }
    submit(j);
}

// ---- texture dump / replacement ------------------------------------------------------------
// A texture is the CPU upload (VRAM transfer) holding the primitive's UVs, clipped to its
// texture page, plus its CLUT -- e.g. one car's skin. Areas never uploaded by the CPU fall back
// to the whole 256x256 page. The key hashes the content (not the VRAM position) and is cached
// until one of the 64x32 VRAM tiles it covers is written again (upload, draw, fill or copy).
//   F4  cycles capture: OFF -> CARRO -> PISTA -> MENUS -> OFF. While capturing, each texture
//       drawn for the first time is saved at its original size to
//       textures/GranTurismo/<mode>_NN/<key>.png, with catalog.json / catalog.csv.
//   F12 reloads textures/replace/**.png (named <key>.png) and turns replacement on/off.
// A replacement must be the original size times a whole number (2x, 4x...); alpha < 128 is
// transparent. The semi-transparency bit still comes from the original texel.
static uint32_t tile_gen[16 * 16];
static uint32_t gen_counter = 1;
// CD sectors read just before the last CPU upload into each tile ("probable origin")
static int tile_cd_start[16 * 16], tile_cd_end[16 * 16];

static void gen_bump(Rgn r) {
    TileMap::norm(r);
    if (r.x1 <= r.x0 || r.y1 <= r.y0) return;
    uint32_t g = ++gen_counter;
    for (int ty = r.y0 >> 5; ty <= (r.y1 - 1) >> 5; ty++)
        for (int tx = r.x0 >> 6; tx <= (r.x1 - 1) >> 6; tx++) tile_gen[(ty & 15) * 16 + (tx & 15)] = g;
}

static void note_upload_origin(Rgn r) {
    TileMap::norm(r);
    if (r.x1 <= r.x0 || r.y1 <= r.y0) return;
    for (int ty = r.y0 >> 5; ty <= (r.y1 - 1) >> 5; ty++)
        for (int tx = r.x0 >> 6; tx <= (r.x1 - 1) >> 6; tx++) {
            tile_cd_start[(ty & 15) * 16 + (tx & 15)] = g_cd_run_start;
            tile_cd_end[(ty & 15) * 16 + (tx & 15)] = g_cd_last_lba;
        }
}

static uint64_t gen_sig(Rgn r) {
    TileMap::norm(r);
    uint64_t h = 1469598103934665603ull;
    for (int ty = r.y0 >> 5; ty <= (r.y1 - 1) >> 5; ty++)
        for (int tx = r.x0 >> 6; tx <= (r.x1 - 1) >> 6; tx++) h = (h ^ tile_gen[(ty & 15) * 16 + (tx & 15)]) * 1099511628211ull;
    return h;
}

static const char* const kDumpModes[4] = {"OFF", "CARRO", "PISTA", "MENUS"};
static int dump_mode = 0;
static std::string dump_dir;
struct SeenTex {
    int order, depth, tp_x, tp_y, clut_x, clut_y;
    int umin, umax, vmin, vmax;  // UVs used, in page texels
    int tu0, tv0, tw, th;        // texture region inside the page (texels)
    int vx, vy, vw, vh;          // texture region in VRAM (native pixels)
    bool from_upload;
    bool dynamic;                // content of this area changes continually
    uint64_t image_key;          // hash of the texels without the palette
    uint64_t draws, draws_3d, draws_2d, draws_semi;
    int64_t first_frame;
    int cd_start, cd_end;
};
static bool cur_prim_3d = false;  // polygon whose vertices all come from the GTE (PGXP knows them)
static int pgxp_hits = 0;          // vertices of the current polygon PGXP knows
static int pgxp_fresh = 0;         // ... stored by the GTE in the last few frames
static bool cur_prim_rect = false;
static int64_t dump_last_flush = 0;
static std::unordered_map<uint64_t, SeenTex> dump_seen;
struct DumpSlot { uint64_t first_key = 0; int versions = 0; };
static std::unordered_map<uint64_t, DumpSlot> dump_slots;  // VRAM area + palette -> versions seen
static bool repl_enabled = getenv("GT_NO_TEXREP") == nullptr;  // GT_NO_TEXREP=1: start with replacement off (testing)
static std::unordered_map<uint64_t, std::unique_ptr<TexRepl>> repl_map;
// Translation reuse: a translated texture can keep its original next to it (<key>.orig.png). A
// texture with no replacement that is almost the same picture as one of those originals (the same
// tuning-shop page of another make: only the make's name or a lit button differs) gets the
// translation, with the pixels that differ taken from its own original (scaled up).
struct TransRef {
    int w, h;
    std::vector<uint32_t> orig;  // original texels (R | G<<8 | B<<16 | A<<24, alpha 0 = transparent)
    const TexRepl* rep;
    // blocks the translation changed (texts), numbered 1..nblk per texel; 0 = left as the original.
    // A block with any texel that differs on the other page shows that page's own picture.
    std::vector<uint16_t> blk;
    int nblk = 0;
};
// text boxes from the mask (white = replaced text), joined into connected blocks
static void trans_mask_blocks(TransRef& tr, const unsigned char* m) {
    const int w = tr.w, h = tr.h;
    tr.blk.assign((size_t)w * h, 0);
    tr.nblk = 0;
    std::vector<int> st;
    for (int i = 0; i < w * h; i++) {
        if (m[i] < 128 || tr.blk[i]) continue;
        if (tr.nblk == 65535) break;
        uint16_t id = (uint16_t)++tr.nblk;
        st.assign(1, i);
        tr.blk[i] = id;
        while (!st.empty()) {
            int k = st.back();
            st.pop_back();
            int u = k % w, v = k / w;
            const int nb[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
            for (auto& d : nb) {
                int x = u + d[0], y = v + d[1];
                if (x < 0 || y < 0 || x >= w || y >= h) continue;
                int j = y * w + x;
                if (m[j] >= 128 && !tr.blk[j]) { tr.blk[j] = id; st.push_back(j); }
            }
        }
    }
}

// the translation's edited blocks: texels whose translation (averaged down) differs from the
// original, grown by 6 texels and joined into connected blocks
static void trans_blocks(TransRef& tr) {
    const int w = tr.w, h = tr.h, s = tr.rep->w / w;
    std::vector<uint8_t> ed((size_t)w * h, 0), grown((size_t)w * h, 0);
    for (int v = 0; v < h; v++)
        for (int u = 0; u < w; u++) {
            int acc[4] = {0, 0, 0, 0};
            for (int y = 0; y < s; y++)
                for (int x = 0; x < s; x++) {
                    uint32_t p = tr.rep->rgba[(size_t)(v * s + y) * tr.rep->w + u * s + x];
                    for (int c = 0; c < 4; c++) acc[c] += (p >> (8 * c)) & 255;
                }
            uint32_t o = tr.orig[(size_t)v * w + u];
            for (int c = 0; c < 3; c++)
                if (std::abs(acc[c] / (s * s) - (int)((o >> (8 * c)) & 255)) > 40) ed[(size_t)v * w + u] = 1;
        }
    const int G = 6;
    for (int v = 0; v < h; v++)
        for (int u = 0; u < w; u++) {
            if (!ed[(size_t)v * w + u]) continue;
            for (int y = std::max(0, v - G); y <= std::min(h - 1, v + G); y++)
                for (int x = std::max(0, u - G); x <= std::min(w - 1, u + G); x++) grown[(size_t)y * w + x] = 1;
        }
    tr.blk.assign((size_t)w * h, 0);
    tr.nblk = 0;
    std::vector<int> st;
    for (int i = 0; i < w * h; i++) {
        if (!grown[i] || tr.blk[i]) continue;
        if (tr.nblk == 65535) break;
        uint16_t id = (uint16_t)++tr.nblk;
        st.assign(1, i);
        tr.blk[i] = id;
        while (!st.empty()) {
            int k = st.back();
            st.pop_back();
            int u = k % w, v = k / w;
            const int nb[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
            for (auto& d : nb) {
                int x = u + d[0], y = v + d[1];
                if (x < 0 || y < 0 || x >= w || y >= h) continue;
                int j = y * w + x;
                if (grown[j] && !tr.blk[j]) { tr.blk[j] = id; st.push_back(j); }
            }
        }
    }
}
static std::vector<TransRef> trans_refs;
static std::unordered_map<uint64_t, bool> trans_tried;  // keys already compared (no match = false)
struct CacheEnt { uint64_t sig, key; };
static std::unordered_map<uint64_t, CacheEnt> key_cache;

// background file writer (PNG encoding must not stall the game)
struct WriteItem { std::string path; int w = 0, h = 0; std::vector<uint32_t> rgba; std::string text; };
static std::mutex wr_mutex;
static std::condition_variable wr_cv;
static std::vector<WriteItem> wr_queue;
static bool wr_started = false;
static std::atomic<int> wr_pending{0};

static void writer_main() {
    for (;;) {
        std::vector<WriteItem> items;
        {
            std::unique_lock<std::mutex> lk(wr_mutex);
            wr_cv.wait(lk, [] { return !wr_queue.empty(); });
            items.swap(wr_queue);
        }
        for (auto& it : items) {
            if (it.w) {
                if (!stbi_write_png(it.path.c_str(), it.w, it.h, 4, it.rgba.data(), it.w * 4))
                    LOGW("texdump: could not write %s", it.path.c_str());
            } else if (FILE* f = fopen(it.path.c_str(), "wb")) {
                fwrite(it.text.data(), 1, it.text.size(), f);
                fclose(f);
            }
            wr_pending--;
        }
    }
}

static void write_async(WriteItem&& it) {
    std::lock_guard<std::mutex> lk(wr_mutex);
    if (!wr_started) {
        std::thread(writer_main).detach();
        wr_started = true;
    }
    wr_pending++;
    wr_queue.push_back(std::move(it));
    wr_cv.notify_one();
}

static int page_width(int depth) { return depth == 0 ? 64 : depth == 1 ? 128 : 256; }

// ---- uploads: each CPU -> VRAM transfer is one texture "file" (e.g. one car's skin) ----
struct Upl {
    int x0, y0, x1, y1;  // native, exclusive end
    int cd0, cd1;        // CD sectors read just before it
};
static std::vector<Upl> uploads;  // oldest first

static void note_upload(int x, int y, int w, int h) {
    Upl u{x, y, std::min(x + w, 1024), std::min(y + h, 512), g_cd_run_start, g_cd_last_lba};
    // an upload fully covering older ones replaces them
    uploads.erase(std::remove_if(uploads.begin(), uploads.end(),
                                 [&](const Upl& o) { return o.x0 >= u.x0 && o.y0 >= u.y0 && o.x1 <= u.x1 && o.y1 <= u.y1; }),
                  uploads.end());
    uploads.push_back(u);
    if (uploads.size() > 2048) uploads.erase(uploads.begin(), uploads.begin() + 512);
}

static bool find_upload(int nx, int ny, Upl& out) {
    for (auto it = uploads.rbegin(); it != uploads.rend(); ++it)
        if (nx >= it->x0 && nx < it->x1 && ny >= it->y0 && ny < it->y1) {
            out = *it;
            return true;
        }
    return false;
}

// The texture a primitive uses: the upload that holds the centre of its UVs, clipped to the
// texture page (or the whole page when the area was not uploaded by the CPU).
struct TexRegion {
    Rgn r;             // native VRAM area
    int tu0, tv0;      // its position inside the page, in texels
    int tw, th;        // its size in texels (= the original texture's resolution)
    int cd0, cd1;
    bool from_upload;
};

static TexRegion tex_region(const DrawCtx& d, int uc, int vc) {
    int shift = d.tp_depth == 0 ? 2 : d.tp_depth == 1 ? 1 : 0;
    Rgn page{d.tp_x, d.tp_y, d.tp_x + page_width(d.tp_depth), d.tp_y + 256};
    TexRegion t{page, 0, 0, 256, 256, -1, -1, false};
    if (page.x1 > 1024 || page.y1 > 512) return t;  // wrapping page: keep it whole
    Upl u;
    if (!find_upload(d.tp_x + (uc >> shift), d.tp_y + vc, u)) return t;
    Rgn r{std::max(u.x0, page.x0), std::max(u.y0, page.y0), std::min(u.x1, page.x1), std::min(u.y1, page.y1)};
    if (r.x1 <= r.x0 || r.y1 <= r.y0) return t;
    t.r = r;
    t.tu0 = (r.x0 - page.x0) << shift;
    t.tv0 = r.y0 - page.y0;
    t.tw = std::min(256 - t.tu0, (r.x1 - r.x0) << shift);
    t.th = r.y1 - r.y0;
    t.cd0 = u.cd0;
    t.cd1 = u.cd1;
    t.from_upload = true;
    return t;
}

static uint64_t texture_key(const DrawCtx& d, const TexRegion& t, uint64_t* slot = nullptr) {
    bool has_clut = d.tp_depth != 2;
    Rgn clut{d.clut_x, d.clut_y, d.clut_x + (d.tp_depth == 0 ? 16 : 256), d.clut_y + 1};
    uint64_t id = 1469598103934665603ull;
    for (int v : {t.r.x0, t.r.y0, t.r.x1, t.r.y1, d.tp_depth, has_clut ? d.clut_x : -1, has_clut ? d.clut_y : -1})
        id = (id ^ (uint64_t)(uint32_t)v) * 1099511628211ull;
    if (slot) *slot = id;
    uint64_t sig = gen_sig(t.r) ^ (has_clut ? gen_sig(clut) * 31 : 0);
    auto it = key_cache.find(id);
    if (it != key_cache.end() && it->second.sig == sig) return it->second.key;
    if (threaded && (pend_write.test(t.r) || (has_clut && pend_write.test(clut)))) gpu_sync_why(1);
    // content only (not the VRAM position), so the same texture keeps its key wherever it loads
    uint64_t h = 1469598103934665603ull ^ (uint64_t)(d.tp_depth + 1);
    h = (h ^ (uint64_t)((t.r.x1 - t.r.x0) | ((t.r.y1 - t.r.y0) << 16))) * 1099511628211ull;
    for (int y = t.r.y0; y < t.r.y1; y++)
        for (int x = t.r.x0; x < t.r.x1; x++) h = (h ^ px(x, y)) * 1099511628211ull;
    if (has_clut) {
        int n = d.tp_depth == 0 ? 16 : 256;
        for (int i = 0; i < n; i++) h = (h ^ ((uint64_t)px(d.clut_x + i, d.clut_y) << 16)) * 1099511628211ull;
    }
    if (h == 0) h = 1;
    key_cache[id] = CacheEnt{sig, h};
    return h;
}

// catalog.json + catalog.csv of the capture in progress
static void write_dump_index() {
    if (dump_dir.empty()) return;
    std::vector<std::pair<uint64_t, const SeenTex*>> v;
    for (auto& [k, s] : dump_seen) v.push_back({k, &s});
    std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.second->order < b.second->order; });
    static const int bits[3] = {4, 8, 15};
    static const char* fmt[3] = {"CLUT4", "CLUT8", "RGB15"};
    std::string capture = dump_dir.substr(dump_dir.find_last_of('/') + 1);
    std::string js = "{\n \"game\": \"Gran Turismo (USA)\",\n \"version\": 2,\n \"capture\": \"" + capture +
                     "\",\n \"mode\": \"" + kDumpModes[dump_mode] + "\",\n \"textures\": [\n";
    std::string csv =
        "key,file,format,bits,w,h,used_u,used_v,used_w,used_h,vram_x,vram_y,vram_w,vram_h,texpage_x,texpage_y,"
        "page_u,page_v,clut_x,clut_y,source,draws,draws_3d,draws_2d,draws_semi,kind,first_frame,cd_lba_start,cd_lba_end\n";
    for (size_t i = 0; i < v.size(); i++) {
        uint64_t k = v[i].first;
        const SeenTex& s = *v[i].second;
        const char* kind = s.draws_3d > s.draws_2d ? "3D" : s.draws_3d ? "2D+3D" : "2D";
        int uu = std::clamp(s.umin - s.tu0, 0, s.tw - 1), vv = std::clamp(s.vmin - s.tv0, 0, s.th - 1);
        int uw = std::clamp(s.umax - s.tu0, 0, s.tw - 1) - uu + 1, vh = std::clamp(s.vmax - s.tv0, 0, s.th - 1) - vv + 1;
        char key[20];
        snprintf(key, sizeof key, "%016llx", (unsigned long long)k);
        std::string clut = s.depth == 2 ? "null"
                                        : "{\"x\":" + std::to_string(s.clut_x) + ",\"y\":" + std::to_string(s.clut_y) + "}";
        char line[900];
        snprintf(line, sizeof line,
                 "  {\"key\":\"%s\",\"file\":\"%s.png\",\"format\":\"%s\",\"bits\":%d,\"w\":%d,\"h\":%d,"
                 "\"used\":{\"u\":%d,\"v\":%d,\"w\":%d,\"h\":%d},\"vram\":{\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d},"
                 "\"texpage\":{\"x\":%d,\"y\":%d},\"page_uv\":{\"u\":%d,\"v\":%d},\"clut\":%s,\"source\":\"%s\","
                 "\"draws\":%llu,\"draws_3d\":%llu,\"draws_2d\":%llu,\"draws_semi\":%llu,"
                 "\"kind\":\"%s\",\"dynamic\":%s,\"image_key\":\"%016llx\",\"first_frame\":%lld,\"cd_lba\":[%d,%d]}%s\n",
                 key, key, fmt[s.depth], bits[s.depth], s.tw, s.th, uu, vv, uw, vh, s.vx, s.vy, s.vw, s.vh, s.tp_x,
                 s.tp_y, s.tu0, s.tv0, clut.c_str(), s.from_upload ? "upload" : "page", (unsigned long long)s.draws,
                 (unsigned long long)s.draws_3d, (unsigned long long)s.draws_2d, (unsigned long long)s.draws_semi, kind,
                 s.dynamic ? "true" : "false", (unsigned long long)s.image_key, (long long)s.first_frame, s.cd_start, s.cd_end, i + 1 < v.size() ? "," : "");
        js += line;
        snprintf(line, sizeof line,
                 "%s,%s.png,%s,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%s,%llu,%llu,%llu,%llu,%s,%lld,%d,%d\n", key,
                 key, fmt[s.depth], bits[s.depth], s.tw, s.th, uu, vv, uw, vh, s.vx, s.vy, s.vw, s.vh, s.tp_x, s.tp_y, s.tu0,
                 s.tv0, s.depth == 2 ? -1 : s.clut_x, s.depth == 2 ? -1 : s.clut_y, s.from_upload ? "upload" : "page",
                 (unsigned long long)s.draws, (unsigned long long)s.draws_3d, (unsigned long long)s.draws_2d,
                 (unsigned long long)s.draws_semi, kind, (long long)s.first_frame, s.cd_start, s.cd_end);
        csv += line;
    }
    js += " ]\n}\n";
    WriteItem a;
    a.path = dump_dir + "/catalog.json";
    a.text = std::move(js);
    write_async(std::move(a));
    WriteItem b;
    b.path = dump_dir + "/catalog.csv";
    b.text = std::move(csv);
    write_async(std::move(b));
    dump_last_flush = frame_count();
}

// called on exit: write the catalog and wait (up to 5 s) for pending files
void gpu_texdump_flush() {
    if (dump_mode) write_dump_index();
    for (int i = 0; i < 500 && wr_pending.load() > 0; i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
}

// Delete key (translation): every 2D texture drawn in the next frames goes to tela/<NN_frame>/
static int64_t tela_until = -1;
static std::string tela_dir;
static std::unordered_map<uint64_t, int> tela_keys;

// save the texture at its original resolution (texels of the region, decoded with the CLUT)
static void dump_texture(const DrawCtx& d, const TexRegion& t, uint64_t key, const std::string* dir = nullptr) {
    DrawCtx c = d;
    c.tw_mask_x = c.tw_mask_y = c.tw_off_x = c.tw_off_y = 0;
    WriteItem it;
    char name[40];
    snprintf(name, sizeof name, "/%016llx.png", (unsigned long long)key);
    it.path = (dir ? *dir : dump_dir) + name;
    it.w = t.tw;
    it.h = t.th;
    it.rgba.resize((size_t)t.tw * t.th);
    for (int v = 0; v < t.th; v++)
        for (int u = 0; u < t.tw; u++) {
            uint16_t p = sample_tex(c, t.tu0 + u, t.tv0 + v);
            uint32_t r = (p & 31) << 3, g = ((p >> 5) & 31) << 3, b = ((p >> 10) & 31) << 3;
            r |= r >> 5; g |= g >> 5; b |= b >> 5;
            it.rgba[(size_t)v * t.tw + u] = p ? (0xFF000000u | (b << 16) | (g << 8) | r) : 0;
        }
    write_async(std::move(it));
}

// texture with no replacement: the closest translated original of the same size; when almost the
// same picture (under 1/4 of its drawn texels differ), a new replacement = that translation with the
// differing texels taken from this texture
static void trans_reuse(const DrawCtx& d, const TexRegion& t, uint64_t key) {
    trans_tried[key] = false;
    DrawCtx c = d;
    c.tw_mask_x = c.tw_mask_y = c.tw_off_x = c.tw_off_y = 0;
    const int n = t.tw * t.th;
    std::vector<uint32_t> cur((size_t)n);
    for (int v = 0; v < t.th; v++)
        for (int u = 0; u < t.tw; u++) {
            uint16_t p = sample_tex(c, t.tu0 + u, t.tv0 + v);
            uint32_t r = (p & 31) << 3, g = ((p >> 5) & 31) << 3, b = ((p >> 10) & 31) << 3;
            r |= r >> 5; g |= g >> 5; b |= b >> 5;
            cur[(size_t)v * t.tw + u] = p ? (0xFF000000u | (b << 16) | (g << 8) | r) : 0;
        }
    // each make's page has its own 16-colour palette, so the soft edges of the letters come out in
    // slightly different greys all over the page: only strong differences count (> 64 in a
    // channel, or transparency), and only in clusters (3+ in the 3x3 around the texel)
    auto differs = [](uint32_t a, uint32_t b) {
        if ((a >> 24) != (b >> 24)) return true;
        for (int s = 0; s < 24; s += 8)
            if (std::abs((int)((a >> s) & 255) - (int)((b >> s) & 255)) > 64) return true;
        return false;
    };
    auto strong = [&](const std::vector<uint32_t>& ref, std::vector<uint8_t>& out) {
        std::vector<uint8_t> raw((size_t)n);
        for (int i = 0; i < n; i++) raw[i] = differs(cur[i], ref[i]);
        out.assign((size_t)n, 0);
        int cnt = 0;
        for (int v = 0; v < t.th; v++)
            for (int u = 0; u < t.tw; u++) {
                if (!raw[(size_t)v * t.tw + u]) continue;
                int k = 0;
                for (int y = std::max(0, v - 1); y <= std::min(t.th - 1, v + 1); y++)
                    for (int x = std::max(0, u - 1); x <= std::min(t.tw - 1, u + 1); x++) k += raw[(size_t)y * t.tw + x];
                if (k >= 3) { out[(size_t)v * t.tw + u] = 1; cnt++; }
            }
        return cnt;
    };
    // compared over the drawn part (texts, drawings): pages are mostly black, and two different
    // pages agree on the black. Same page of another make: a few % differs; another page: 50%+
    auto ink = [](uint32_t p) { return (p >> 24) && ((p & 255) > 40 || ((p >> 8) & 255) > 40 || ((p >> 16) & 255) > 40); };
    const TransRef* best = nullptr;
    int best_d = 0;
    double best_ratio = 0.12;  // same rules as tools/traducao/marcas.py
    std::vector<uint8_t> dm, best_dm;
    for (auto& tr : trans_refs) {
        if (tr.w != t.tw || tr.h != t.th) continue;
        // quick look first (every 8th texel in both directions): most textures (cars, tracks) are
        // nothing like a menu page, and the full comparison of every reference would stall loading
        {
            int qi = 0, qd = 0;
            for (int v = t.th == 256 ? 48 : 0; v < t.th; v += 8)
                for (int u = 0; u < t.tw; u += 8) {
                    size_t i = (size_t)v * t.tw + u;
                    bool k = ink(cur[i]) || ink(tr.orig[i]);
                    qi += k;
                    qd += k && differs(cur[i], tr.orig[i]);
                }
            if (qi < 4 || qd * 2 > qi) continue;
        }
        // the header band of a top piece (make name, "NISMO/BRAKE") is left out of the comparison
        const int skip = t.th == 256 ? 48 * t.tw : 0;
        int icount = 0;
        for (int i = skip; i < n; i++) icount += ink(cur[i]) || ink(tr.orig[i]);
        if (icount < 64) continue;
        strong(tr.orig, dm);
        int dcount = 0;
        for (int i = skip; i < n; i++) dcount += dm[i];
        double ratio = (double)dcount / icount;
        if (ratio < best_ratio) { best_ratio = ratio; best_d = dcount; best = &tr; best_dm.swap(dm); }
    }
    if (!best) return;
    const TexRepl* src = best->rep;
    const int s = src->w / t.tw;
    if (s < 1 || src->h / t.th != s) return;
    auto r = std::make_unique<TexRepl>();
    r->w = src->w; r->h = src->h; r->traducao = true;
    r->rgba = src->rgba;
    // a translated text block with differences here (another part's text, another make's name)
    // shows this page's own picture whole; other differences (a lit button) get a 4-texel margin
    std::vector<uint8_t> near((size_t)n, 0);
    std::vector<int> bad((size_t)best->nblk + 1, 0);
    for (int i = 0; i < n; i++)
        if (best->blk[i] && best_dm[i]) bad[best->blk[i]]++;
    // a big translated block (a description, a long label) that does not match means the text is
    // laid out differently on this page (another make's own shop): a mix of both would be
    // unreadable, so this texture keeps its original
    {
        // a few differing texels in a big text block are the other page's palette (letter edges in
        // other greys); another text has about half of its drawn texels different
        std::vector<int> area((size_t)best->nblk + 1, 0), inkb((size_t)best->nblk + 1, 0);
        for (int i = 0; i < n; i++) {
            area[best->blk[i]]++;
            inkb[best->blk[i]] += ink(cur[i]) || ink(best->orig[i]);
        }
        for (int b = 1; b <= best->nblk; b++)
            if (bad[b] <= std::max(8, inkb[b] / 20)) bad[b] = 0;
        // the top band (make name and header, "NISMO/BRAKE" in place of "TUNE UP/BRAKE") may differ
        // (a header block lies wholly in the top band; a title just under it is text)
        std::vector<int> vmax((size_t)best->nblk + 1, -1);
        for (int i = 0; i < n; i++)
            if (best->blk[i]) vmax[best->blk[i]] = std::max(vmax[best->blk[i]], i / t.tw);
        for (int b = 1; b <= best->nblk; b++)
            if (bad[b] > 4 && !(t.th == 256 && vmax[b] < 52)) {
                LOGI("texrep: %016llx looks like a translated page but its text differs", (unsigned long long)key);
                return;
            }
    }
    {
        auto gray = [](uint32_t p) {
            int r = p & 255, g = (p >> 8) & 255, b = (p >> 16) & 255;
            int mx = std::max(r, std::max(g, b)), mn = std::min(r, std::min(g, b));
            return (p >> 24) && mx > 60 && mx - mn < 40;
        };
        int stray = 0;
        const int R = 12;
        for (int v = (t.th == 256 ? 48 : 0); v < t.th; v++)
            for (int u = 0; u < t.tw; u++) {
                size_t i = (size_t)v * t.tw + u;
                if (!best_dm[i] || best->blk[i] || !gray(cur[i])) continue;
                bool close = false;
                for (int y = std::max(0, v - R); y <= std::min(t.th - 1, v + R) && !close; y += 3)
                    for (int x = std::max(0, u - R); x <= std::min(t.tw - 1, u + R); x += 3)
                        if (best->blk[(size_t)y * t.tw + x]) { close = true; break; }
                stray += close;
            }
        if (stray > 20) {
            LOGI("texrep: %016llx has text outside the translated boxes", (unsigned long long)key);
            return;
        }
    }
    for (int i = 0; i < n; i++)
        if (best->blk[i] && bad[best->blk[i]] > 4) near[i] = 1;
    const int M = 4;
    for (int v = 0; v < t.th; v++)
        for (int u = 0; u < t.tw; u++) {
            if (!best_dm[(size_t)v * t.tw + u]) continue;
            // inside a translated block that matched, the difference is only palette: keep the translation
            if (best->blk[(size_t)v * t.tw + u] && !bad[best->blk[(size_t)v * t.tw + u]]) continue;
            for (int y = std::max(0, v - M); y <= std::min(t.th - 1, v + M); y++)
                for (int x = std::max(0, u - M); x <= std::min(t.tw - 1, u + M); x++) near[(size_t)y * t.tw + x] = 1;
        }
    for (int v = 0; v < t.th; v++)
        for (int u = 0; u < t.tw; u++) {
            if (!near[(size_t)v * t.tw + u]) continue;
            uint32_t p = cur[(size_t)v * t.tw + u];
            for (int y = 0; y < s; y++)
                for (int x = 0; x < s; x++) r->rgba[(size_t)(v * s + y) * r->w + u * s + x] = p;
        }
    repl_map[key] = std::move(r);
    trans_tried[key] = true;
    LOGI("texrep: %016llx reuses a translation (%d of %d texels differ)", (unsigned long long)key, best_d, n);
}

// look up (and, while capturing, record) the texture a primitive uses
static void texrep_attach(DrawCtx& d, int umin, int umax, int vmin, int vmax) {
    if (!d.textured) return;
    bool use_repl = repl_enabled && !repl_map.empty();
    bool tela_on = frame_count() <= tela_until;
    if (!use_repl && !dump_mode && !tela_on) return;
    umin = std::clamp(umin, 0, 255); umax = std::clamp(umax, 0, 255);
    vmin = std::clamp(vmin, 0, 255); vmax = std::clamp(vmax, 0, 255);
    TexRegion t = tex_region(d, (umin + umax) >> 1, (vmin + vmax) >> 1);
    uint64_t slot = 0;
    uint64_t key = texture_key(d, t, &slot);
    static bool dbg = getenv("GT_TEXDEBUG") != nullptr;
    if (dbg) {
        static std::unordered_map<uint64_t, int> seen_dbg;
        if (seen_dbg[key]++ == 0)
            LOGI("texdbg f%lld tp %d,%d d%d clut %d,%d uv %d-%d,%d-%d -> rgn %d,%d-%d,%d up=%d key %016llx",
                 (long long)frame_count(), d.tp_x, d.tp_y, d.tp_depth, d.clut_x, d.clut_y, umin, umax, vmin, vmax, t.r.x0,
                 t.r.y0, t.r.x1, t.r.y1, t.from_upload, (unsigned long long)key);
    }
    d.tkey = key;
    if (tela_on && (!cur_prim_3d || cur_prim_rect) && !tela_keys.count(key)) {
        tela_keys[key] = 1;
        dump_texture(d, t, key, &tela_dir);
        if (FILE* f = fopen((tela_dir + "/texturas.txt").c_str(), "a")) {
            fprintf(f, "%016llx | %dx%d | %d bits%s\n", (unsigned long long)key, t.tw, t.th, d.tp_depth == 0 ? 4 : d.tp_depth == 1 ? 8 : 15,
                    repl_map.count(key) ? " | ja tem substituta" : "");
            fclose(f);
        }
    }
    // pages without their own translation borrow the closest translated one (strict rules, the same
    // as tools/traducao/marcas.py). Off by default: it decides each of a page's 6 pieces on its own,
    // so a page came out half translated with the two languages over each other at the seams.
    // Pages are translated whole on the PC instead (tools/traducao/auto.py). GT_TRANS_REUSE=1: on.
    static const bool reuse_on = getenv("GT_TRANS_REUSE") != nullptr;
    if (reuse_on && use_repl && !trans_refs.empty() && !cd_english() && t.tw >= 64 && t.th >= 64 && !repl_map.count(key) &&
        !trans_tried.count(key))
        trans_reuse(d, t, key);
    if (use_repl) {
        auto it = repl_map.find(key);
        if (it != repl_map.end() && !(it->second->traducao && cd_english())) {
            const TexRepl* r = it->second.get();
            // the replacement must be the original size times a whole number
            if (r->w % t.tw == 0 && r->h % t.th == 0) {
                d.rep = r;
                d.rep_u0 = (int16_t)t.tu0; d.rep_v0 = (int16_t)t.tv0;
                d.rep_w = (int16_t)t.tw; d.rep_h = (int16_t)t.th;
            } else {
                static int warned = 0;
                if (warned++ < 20)
                    LOGW("texrep: %016llx is %dx%d but the original is %dx%d (use a whole multiple)",
                         (unsigned long long)key, r->w, r->h, t.tw, t.th);
            }
        }
    }
    if (dump_mode) {
        auto it = dump_seen.find(key);
        if (it == dump_seen.end()) {
            // the same VRAM area + palette keeps changing (drawn by the game every frame, e.g.
            // the rear-view or a gauge): keep only its first versions instead of hundreds of files
            auto sv = dump_slots.find(slot);
            if (sv != dump_slots.end() && sv->second.versions >= 3) {
                sv->second.versions++;
                it = dump_seen.find(sv->second.first_key);
                if (it != dump_seen.end()) it->second.dynamic = true;
            }
        }
        if (it == dump_seen.end()) {
            DumpSlot& ds = dump_slots[slot];
            if (!ds.versions++) ds.first_key = key;
            SeenTex s{};
            s.order = (int)dump_seen.size();
            s.depth = d.tp_depth; s.tp_x = d.tp_x; s.tp_y = d.tp_y; s.clut_x = d.clut_x; s.clut_y = d.clut_y;
            s.umin = umin; s.umax = umax; s.vmin = vmin; s.vmax = vmax;
            s.tu0 = t.tu0; s.tv0 = t.tv0; s.tw = t.tw; s.th = t.th;
            s.vx = t.r.x0; s.vy = t.r.y0; s.vw = t.r.x1 - t.r.x0; s.vh = t.r.y1 - t.r.y0;
            s.from_upload = t.from_upload;
            s.first_frame = frame_count();
            // image without palette: same value = same picture (e.g. one car's skin) in another palette
            uint64_t ih = 1469598103934665603ull ^ (uint64_t)(d.tp_depth + 1);
            for (int y = t.r.y0; y < t.r.y1; y++)
                for (int x = t.r.x0; x < t.r.x1; x++) ih = (ih ^ px(x, y)) * 1099511628211ull;
            s.image_key = ih;
            if (t.from_upload) {
                s.cd_start = t.cd0; s.cd_end = t.cd1;
            } else {
                int c = ((d.tp_y >> 5) & 15) * 16 + ((d.tp_x >> 6) & 15);
                s.cd_start = tile_cd_start[c]; s.cd_end = tile_cd_end[c];
            }
            it = dump_seen.emplace(key, s).first;
            dump_texture(d, t, key);
        } else {
            SeenTex& s = it->second;
            s.umin = std::min(s.umin, umin); s.umax = std::max(s.umax, umax);
            s.vmin = std::min(s.vmin, vmin); s.vmax = std::max(s.vmax, vmax);
        }
        SeenTex& s = it->second;
        s.draws++;
        if (cur_prim_3d && !cur_prim_rect) s.draws_3d++; else s.draws_2d++;
        if (d.semi) s.draws_semi++;
        // keep the catalog on disk current (about once a second)
        if (frame_count() - dump_last_flush >= 60) write_dump_index();
    }
}

// Delete key: start saving this screen's 2D textures into dir (the next 3 frames)
void gpu_tela_capture(const std::string& dir) {
    tela_dir = dir;
    tela_keys.clear();
    tela_until = frame_count() + 3;
    if (FILE* f = fopen((dir + "/texturas.txt").c_str(), "w")) {
        fprintf(f, "# texturas 2D desta tela: chave | tamanho original | cores\n"
                   "# traduzir: textures/replace/traducao/<tela>/<nome>_<chave>.png (mesmo tamanho ou 2x, 4x...)\n");
        fclose(f);
    }
    LOGI("tela: capturing 2D textures into %s", dir.c_str());
}

const char* gpu_texdump_cycle() {
    if (dump_mode) write_dump_index();
    dump_mode = (dump_mode + 1) % 4;
    dump_seen.clear();
    dump_slots.clear();
    if (!dump_mode) {
        LOGI("texdump: off");
        return "F4 CAPTURA: OFF";
    }
    std::string mode = kDumpModes[dump_mode];
    for (char& c : mode) c = (char)tolower((unsigned char)c);
    std::string base = "textures/GranTurismo/" + mode;
    std::error_code ec;
    for (int n = 1; n < 1000; n++) {
        char suf[8];
        snprintf(suf, sizeof suf, "_%02d", n);
        if (!std::filesystem::exists(base + suf, ec)) {
            dump_dir = base + suf;
            break;
        }
    }
    std::filesystem::create_directories(dump_dir, ec);
    LOGI("texdump: capturing %s into %s", kDumpModes[dump_mode], dump_dir.c_str());
    static char msg[64];
    snprintf(msg, sizeof msg, "F4 CAPTURA: %s", kDumpModes[dump_mode]);
    return msg;
}

int gpu_texrep_reload() {
    gpu_sync();  // no queued primitive may still point at an old image
    if (gl_on) gl::repl_reset();
    repl_map.clear();
    trans_refs.clear();
    trans_tried.clear();
    std::error_code ec;
    std::filesystem::create_directories("textures/replace", ec);
    // the same texture may have several files (a page translated by hand in oficina/, the same
    // piece rebuilt for another make in marcas/ or auto/): only one is loaded, the hand-made one
    // first. Two loaded under one key would free the first while a TransRef still points at it.
    auto rank = [](const std::string& p) {
        if (p.find("/traducao/auto/") != std::string::npos) return 1;
        if (p.find("/traducao/marcas/") != std::string::npos) return 2;
        return 3;
    };
    struct Item { std::filesystem::path path; uint64_t key; std::string stem; int rank; };
    std::unordered_map<uint64_t, Item> pick;
    for (auto it = std::filesystem::recursive_directory_iterator("textures/replace", ec);
         !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        std::string ext = it->path().extension().string();
        for (char& c : ext) c = (char)tolower((unsigned char)c);
        if (ext != ".png") continue;
        std::string stem = it->path().stem().string();
        // a name may come before the code: "roxo_01_1cd5a8ab4f402b64.png" (the last 16 characters)
        if (stem.size() > 16 && stem[stem.size() - 17] == '_') stem = stem.substr(stem.size() - 16);
        char* end = nullptr;
        unsigned long long key = strtoull(stem.c_str(), &end, 16);
        if (stem.size() != 16 || !end || *end) continue;
        int rk = rank(it->path().generic_string());
        auto f = pick.find((uint64_t)key);
        if (f != pick.end() && (f->second.rank > rk || (f->second.rank == rk && f->second.path < it->path()))) continue;
        pick[(uint64_t)key] = Item{it->path(), (uint64_t)key, stem, rk};
    }
    std::vector<Item> items;
    items.reserve(pick.size());
    for (auto& [k, v] : pick) items.push_back(std::move(v));
    // decoding the PNGs (4x pages) is the slow part of starting: done on several threads
    struct Loaded { std::unique_ptr<TexRepl> r; bool has_ref = false; TransRef tr{}; };
    std::vector<Loaded> out(items.size());
    std::atomic<size_t> next{0};
    auto work = [&]() {
        for (size_t i; (i = next.fetch_add(1)) < items.size();) {
            const Item& itm = items[i];
            int w, h, n;
            unsigned char* data = stbi_load(itm.path.string().c_str(), &w, &h, &n, 4);
            if (!data) { LOGW("texrep: cannot read %s", itm.path.string().c_str()); continue; }
            auto r = std::make_unique<TexRepl>();
            r->w = w; r->h = h;
            r->traducao = itm.path.generic_string().find("/traducao/") != std::string::npos;
            r->rgba.resize((size_t)w * h);
            memcpy(r->rgba.data(), data, (size_t)w * h * 4);
            stbi_image_free(data);
            Loaded& L = out[i];
            // translation with its original beside it: reference for the other makes' pages
            if (r->traducao) {
                std::string op = (itm.path.parent_path() / (itm.stem + ".orig.png")).string();
                int ow, oh, on;
                if (unsigned char* od = stbi_load(op.c_str(), &ow, &oh, &on, 4)) {
                    if (ow > 0 && oh > 0 && w % ow == 0 && h % oh == 0) {
                        L.tr = TransRef{ow, oh, std::vector<uint32_t>((size_t)ow * oh), r.get()};
                        for (int k = 0; k < ow * oh; k++) {
                            uint32_t p;
                            memcpy(&p, od + 4 * k, 4);
                            L.tr.orig[k] = (p >> 24) < 128 ? 0 : p | 0xFF000000u;
                        }
                        // <key>.mask.png: the boxes where the text was replaced (tools/traducao/pagina.py);
                        // without it, blocks are guessed from where the picture changed
                        std::string mp = (itm.path.parent_path() / (itm.stem + ".mask.png")).string();
                        int mw, mh, mn;
                        unsigned char* md = stbi_load(mp.c_str(), &mw, &mh, &mn, 1);
                        if (md && mw == ow && mh == oh) trans_mask_blocks(L.tr, md);
                        else trans_blocks(L.tr);
                        if (md) stbi_image_free(md);
                        L.has_ref = true;
                    }
                    stbi_image_free(od);
                }
            }
            L.r = std::move(r);
        }
    };
    {
        unsigned nt = std::clamp(std::thread::hardware_concurrency(), 1u, 12u);
        std::vector<std::thread> th;
        for (unsigned i = 1; i < nt; i++) th.emplace_back(work);
        work();
        for (auto& t : th) t.join();
    }
    for (size_t i = 0; i < items.size(); i++) {
        if (!out[i].r) continue;
        if (out[i].has_ref) trans_refs.push_back(std::move(out[i].tr));
        repl_map[items[i].key] = std::move(out[i].r);
    }
    LOGI("texrep: %d replacement textures loaded (%d translations reusable)", (int)repl_map.size(), (int)trans_refs.size());
    return (int)repl_map.size();
}

// the language changed: images placed for the other language must go
void gpu_language_changed() {
    gpu_sync();
    if (gl_on) gl::repl_reset();
}

// F12: reload from disk and switch on, or switch off
int gpu_texrep_toggle() {
    if (repl_enabled) {
        repl_enabled = false;
        gpu_sync();
        if (gl_on) gl::repl_reset();
        return -1;
    }
    repl_enabled = true;
    return gpu_texrep_reload();
}

static void draw_triangle_q(const DrawCtx& d, const Vertex& a, const Vertex& b, const Vertex& c) {
    // the GPU rejects polygons larger than 1023x511 (native)
    if (std::max({a.nx, b.nx, c.nx}) - std::min({a.nx, b.nx, c.nx}) >= 1024 ||
        std::max({a.ny, b.ny, c.ny}) - std::min({a.ny, b.ny, c.ny}) >= 512)
        return;
    Rgn rd[2];
    int nr = texture_reads(d, std::min({a.u, b.u, c.u}), std::max({a.u, b.u, c.u}), std::min({a.v, b.v, c.v}),
                           std::max({a.v, b.v, c.v}), rd);
    if (gl_on && col_tile(d, (float)std::min({a.nx, b.nx, c.nx}), (float)std::min({a.ny, b.ny, c.ny}),
                          (float)std::max({a.nx, b.nx, c.nx}), (float)std::max({a.ny, b.ny, c.ny}),
                          std::min({a.u, b.u, c.u}), std::min({a.v, b.v, c.v}), std::max({a.u, b.u, c.u}),
                          std::max({a.v, b.v, c.v}))) {
        gl::Rect gr[2];
        for (int i = 0; i < nr; i++) gr[i] = gl::Rect{rd[i].x0, rd[i].y0, rd[i].x1, rd[i].y1};
        float L, R, ca[3], cb[3], cp[3];
        menu_span(d.da_x1, d.da_x2, L, R);
        col_ranges(L, R, ca, cb, cp);
        col_gaps(L, R, std::min({a.ny, b.ny, c.ny}), std::max({a.ny, b.ny, c.ny}));
        for (int k = 0; k < 3; k++) {
            gl::Vtx gv[3] = {gl_vtx(a), gl_vtx(b), gl_vtx(c)};
            float lo = std::min({gv[0].x, gv[1].x, gv[2].x}), hi = std::max({gv[0].x, gv[1].x, gv[2].x});
            if (hi <= ca[k] || lo >= cb[k]) continue;
            for (auto& v : gv) v.x = hud_x(v.x, cp[k]);
            gl::PrimState st = gl_state(d);
            st.da_x1 = std::max(st.da_x1, (int)std::floor(hud_x(ca[k], cp[k]) + 0.5f));
            st.da_x2 = std::min(st.da_x2, (int)std::floor(hud_x(cb[k], cp[k]) + 0.5f) - 1);
            if (st.da_x2 >= st.da_x1) gl::triangle(st, gv, gr, nr);
        }
    } else if (gl_on) {
        gl::Vtx gv[3] = {gl_vtx(a), gl_vtx(b), gl_vtx(c)};
        float cx;
        if (hud_squeeze(d, cur_prim_3d, std::min({gv[0].x, gv[1].x, gv[2].x}), std::max({gv[0].x, gv[1].x, gv[2].x}),
                        std::min({gv[0].y, gv[1].y, gv[2].y}), std::max({gv[0].y, gv[1].y, gv[2].y}), false, cx))
            for (auto& v : gv) v.x = hud_x(v.x, cx);
        gl::Rect gr[2];
        for (int i = 0; i < nr; i++) gr[i] = gl::Rect{rd[i].x0, rd[i].y0, rd[i].x1, rd[i].y1};
        gl::PrimState st = gl_state(d);
        // car shine: textured 3D polygons on the car screens (dealer, description, car choice: the
        // menus, where the car is the only 3D model)
        st.shine = car_shine && d.textured && cur_prim_fresh_solid3d && strcmp(g_cur_exe, "GTMAIN.EXE") != 0;
        gl::triangle(st, gv, gr, nr);
    }
    Job j;
    j.kind = JOB_TRI;
    j.d = d;
    j.v[0] = a; j.v[1] = b; j.v[2] = c;
    queue_job(j, rd, nr);
}

// ---- command decoding ------------------------------------------------------------------
static inline int sx11(uint32_t v) { return ((int32_t)(v << 21)) >> 21; }

static Vertex read_vertex(const uint32_t* w, uint32_t color, bool precise = false) {
    Vertex v;
    v.nx = sx11(w[0] & 0xFFFF) + off_x;
    v.ny = sx11(w[0] >> 16) + off_y;
    float fx, fy;
    bool known = precise && pgxp_lookup(w[0], &fx, &fy, nullptr);
    if (known) {
        pgxp_hits++;  // 3D or 2D (widescreen HUD), with PGXP on or off
        if (pgxp_age(w[0]) <= 8) pgxp_fresh++;
    }
    if (known && g_pgxp) {
        float k = (float)(1 << (sh + SUB));
        v.x = (int32_t)std::lround((fx - (int16_t)(w[0] & 0xFFFF) + v.nx) * k);
        v.y = (int32_t)std::lround((fy - (int16_t)(w[0] >> 16) + v.ny) * k);
    } else {
        v.x = v.nx * (1 << (sh + SUB));
        v.y = v.ny * (1 << (sh + SUB));
    }
    v.r = color & 0xFF;
    v.g = (color >> 8) & 0xFF;
    v.b = (color >> 16) & 0xFF;
    v.u = v.v = 0;
    if (known) pgxp_lookup_view(w[0], &v.vx, &v.vy, &v.vz);
    return v;
}

static int poly_words(uint32_t op) {
    bool quad = op & 8, tex = op & 4, gour = op & 0x10;
    int n = quad ? 4 : 3;
    return 1 + n * (1 + (tex ? 1 : 0) + (gour ? 1 : 0)) - (gour ? 1 : 0);
}

// GT_GLYPH_LOG=<file>: testing aid. Every primitive textured from the font page (GAMEFONT.DAT,
// VRAM 320,0) is written as "frame kind x y w h u v uw vh clut_x clut_y" (screen position and
// size, texture rectangle), to map the game's alphabet.
static void glyph_log(const char* kind, int x, int y, int w, int h, int u, int v, int uw, int vh, const DrawCtx& d) {
    static FILE* f = [] { const char* p = getenv("GT_GLYPH_LOG"); return p ? fopen(p, "w") : (FILE*)nullptr; }();
    static bool all = getenv("GT_GLYPH_LOG_ALL") != nullptr;  // every page, glyph-sized rectangles
    if (!f || !d.textured) return;
    if (all ? (uw > 32 || vh > 32) : (d.tp_x != 320 || d.tp_y != 0)) return;
    fprintf(f, "%lld %s %d %d %d %d %d %d %d %d %d %d %d %d %d\n", (long long)frame_count(), kind, x, y, w, h, u, v, uw,
            vh, d.clut_x, d.clut_y, d.tp_x, d.tp_y, d.tp_depth);
    fflush(f);  // the game exits with _Exit
}

// GT_PRIM_FRAMES="14000,14001": testing aid. Every primitive of those frames is written to
// prims_<frame>.txt: order, kind, 3D (GTE-projected) or 2D, texpage, CLUT, screen box.
static void prim_frame_log(const char* kind, bool is3d, const DrawCtx& d, int x0, int y0, int x1, int y1) {
    static std::vector<long long> frames = [] {
        std::vector<long long> v;
        if (const char* e = getenv("GT_PRIM_FRAMES"))
            for (const char* p = e; *p;) {
                v.push_back(atoll(p));
                while (*p && *p != ',') p++;
                if (*p) p++;
            }
        return v;
    }();
    if (frames.empty()) return;
    static FILE* f = nullptr;
    static long long cur = -1;
    static int order = 0;
    long long fr = frame_count();
    if (std::find(frames.begin(), frames.end(), fr) == frames.end()) {
        if (f) { fclose(f); f = nullptr; }
        return;
    }
    if (fr != cur) {
        if (f) fclose(f);
        char name[64];
        snprintf(name, sizeof name, "prims_%lld.txt", fr);
        f = fopen(name, "w");
        cur = fr;
        order = 0;
    }
    if (f)
        fprintf(f, "%d %s %s tex=%d tp=%d,%d d=%d clut=%d,%d box=%d,%d-%d,%d semi=%d\n", order++, kind, is3d ? "3D" : "2D",
                d.textured, d.tp_x, d.tp_y, d.tp_depth, d.clut_x, d.clut_y, x0, y0, x1, y1, d.semi);
}

static void exec_polygon() {
    uint32_t op = cmd[0] >> 24;
    bool quad = op & 8, tex = op & 4, gour = op & 0x10;
    int n = quad ? 4 : 3;
    Vertex v[4];
    uint32_t clut = 0, tpage = 0;
    int i = 0;
    uint32_t color = cmd[0] & 0xFFFFFF;
    cur_prim_3d = false;
    cur_prim_rect = false;
    pgxp_hits = 0;
    pgxp_fresh = 0;
    for (int k = 0; k < n; k++) {
        if (gour && k > 0) color = cmd[i] & 0xFFFFFF;
        if (k == 0 || gour) i++;
        v[k] = read_vertex(&cmd[i++], color, true);
        if (tex) {
            uint32_t t = cmd[i++];
            v[k].u = t & 0xFF;
            v[k].v = (t >> 8) & 0xFF;
            if (k == 0) clut = t >> 16;
            if (k == 1) tpage = t >> 16;
        }
    }
    // menus: 3D when at least two vertices come from the GTE: a 2D menu bar can share one corner with a
    // point of the 3D car by chance (that made the Max Speed gauge come and go in widescreen)
    cur_prim_solid3d = pgxp_hits >= 2;
    cur_prim_fresh_solid3d = pgxp_fresh >= 2;
    cur_prim_fresh3d = strcmp(g_cur_exe, "GTMAIN.EXE") == 0 ? pgxp_fresh > 0 : cur_prim_fresh_solid3d;
    cur_prim_3d = strcmp(g_cur_exe, "GTMAIN.EXE") == 0 ? pgxp_hits > 0 : cur_prim_solid3d;
    DrawCtx d = make_ctx(op, tpage, clut, tex);
    d.gouraud = gour;
    d.do_dither = dither_mode && dither && (gour || (d.textured && !d.raw));
    if (tex) {
        // polygon texpage updates the global texpage (bits 0-8, 11)
        stat_texpage = (stat_texpage & ~0x9FFu) | (tpage & 0x9FF);
    }
    if (!gour) for (int k = 1; k < n; k++) { v[k].r = v[0].r; v[k].g = v[0].g; v[k].b = v[0].b; }
    if (d.raw) for (int k = 0; k < n; k++) v[k].r = v[k].g = v[k].b = 128;
    if (d.textured) {
        int umin = 255, umax = 0, vmin = 255, vmax = 0;
        for (int k = 0; k < n; k++) {
            umin = std::min(umin, v[k].u); umax = std::max(umax, v[k].u);
            vmin = std::min(vmin, v[k].v); vmax = std::max(vmax, v[k].v);
        }
        texrep_attach(d, umin, umax, vmin, vmax);
        {
            int xmin = v[0].nx, xmax = v[0].nx, ymin = v[0].ny, ymax = v[0].ny;
            for (int k = 1; k < n; k++) {
                xmin = std::min(xmin, v[k].nx); xmax = std::max(xmax, v[k].nx);
                ymin = std::min(ymin, v[k].ny); ymax = std::max(ymax, v[k].ny);
            }
            glyph_log("poly", xmin, ymin, xmax - xmin, ymax - ymin, umin, vmin, umax - umin, vmax - vmin, d);
        }
    }
    {
        int xmin = v[0].nx, xmax = v[0].nx, ymin = v[0].ny, ymax = v[0].ny;
        for (int k = 1; k < n; k++) {
            xmin = std::min(xmin, v[k].nx); xmax = std::max(xmax, v[k].nx);
            ymin = std::min(ymin, v[k].ny); ymax = std::max(ymax, v[k].ny);
        }
        prim_frame_log(quad ? "quad" : "tri", cur_prim_3d, d, xmin, ymin, xmax, ymax);
    }
    draw_triangle_q(d, v[0], v[1], v[2]);
    if (quad) draw_triangle_q(d, v[1], v[2], v[3]);
}

static void exec_rect() {
    uint32_t op = cmd[0] >> 24;
    bool tex = op & 4;
    int size = (op >> 3) & 3;
    uint32_t color = cmd[0] & 0xFFFFFF;
    int i = 1;
    Vertex p = read_vertex(&cmd[i++], color);
    int u = 0, v = 0;
    uint32_t clut = 0;
    if (tex) {
        uint32_t t = cmd[i++];
        u = t & 0xFF;
        v = (t >> 8) & 0xFF;
        clut = t >> 16;
    }
    int w, h;
    if (size == 0) { w = cmd[i] & 0x3FF; h = (cmd[i] >> 16) & 0x1FF; }
    else if (size == 1) w = h = 1;
    else if (size == 2) w = h = 8;
    else w = h = 16;
    DrawCtx d = make_ctx(op, stat_texpage, clut, tex);
    d.gouraud = false;
    cur_prim_3d = false;
    cur_prim_rect = true;
    texrep_attach(d, u, u + w - 1, v, v + h - 1);
    glyph_log("rect", p.nx, p.ny, w, h, u, v, w, h, d);
    prim_frame_log("rect", false, d, p.nx, p.ny, p.nx + w, p.ny + h);
    Rgn rd[2];
    int nr = texture_reads(d, u, u + w - 1, v, v + h - 1, rd);
    if (gl_on) {
        gl::PrimState st = gl_state(d);
        st.dither = false;  // rectangles are never dithered
        gl::Rect gr[2];
        for (int i = 0; i < nr; i++) gr[i] = gl::Rect{rd[i].x0, rd[i].y0, rd[i].x1, rd[i].y1};
        int cr = d.raw ? 128 : p.r, cg = d.raw ? 128 : p.g, cb = d.raw ? 128 : p.b;
        float rx = (float)p.nx, rw = (float)w, cx;
        if (col_tile(d, rx, (float)p.ny, rx + rw, (float)(p.ny + h), u, v, u + w - 1, v + h - 1)) {
            float L, R, ca[3], cbk[3], cp[3];
            menu_span(d.da_x1, d.da_x2, L, R);
            col_ranges(L, R, ca, cbk, cp);
            col_gaps(L, R, p.ny, p.ny + h);
            for (int k = 0; k < 3; k++) {
                if (rx + rw <= ca[k] || rx >= cbk[k]) continue;
                gl::PrimState sk = st;
                sk.da_x1 = std::max(sk.da_x1, (int)std::floor(hud_x(ca[k], cp[k]) + 0.5f));
                sk.da_x2 = std::min(sk.da_x2, (int)std::floor(hud_x(cbk[k], cp[k]) + 0.5f) - 1);
                if (sk.da_x2 >= sk.da_x1)
                    gl::rect(sk, hud_x(rx, cp[k]), (float)p.ny, rw * 0.75f, (float)h, cr, cg, cb, u, v, w, h, gr, nr);
            }
        } else {
            if (hud_squeeze(d, false, rx, rx + rw, (float)p.ny, (float)(p.ny + h), true, cx)) {
                rx = hud_x(rx, cx);
                rw *= 0.75f;
            }
            gl::rect(st, rx, (float)p.ny, rw, (float)h, cr, cg, cb, u, v, w, h, gr, nr);
        }
    }
    Job j;
    j.kind = JOB_RECT;
    j.d = d;
    j.v[0] = p;
    j.v[0].u = u;
    j.v[0].v = v;
    if (d.raw) j.v[0].r = j.v[0].g = j.v[0].b = 128;
    j.v[1].nx = w;
    j.v[1].ny = h;
    queue_job(j, rd, nr);
}

static void exec_line_segment(const uint32_t* w0, uint32_t c0, const uint32_t* w1, uint32_t c1, uint32_t op) {
    DrawCtx d = make_ctx(op, stat_texpage, 0, false);
    d.gouraud = op & 0x10;
    d.do_dither = dither_mode && dither && d.gouraud;
    Job j;
    j.kind = JOB_LINE;
    j.d = d;
    j.v[0] = read_vertex(w0, c0);
    j.v[1] = read_vertex(w1, c1);
    if (gl_on && std::abs(j.v[1].nx - j.v[0].nx) < 1024 && std::abs(j.v[1].ny - j.v[0].ny) < 512) {
        gl::Vtx a{(float)j.v[0].nx, (float)j.v[0].ny, j.v[0].r, j.v[0].g, j.v[0].b, 0, 0};
        gl::Vtx b{(float)j.v[1].nx, (float)j.v[1].ny, j.v[1].r, j.v[1].g, j.v[1].b, 0, 0};
        if (!d.gouraud) { b.r = a.r; b.g = a.g; b.b = a.b; }
        float cx;
        if (hud_squeeze(d, false, std::min(a.x, b.x), std::max(a.x, b.x), std::min(a.y, b.y), std::max(a.y, b.y), false, cx)) {
            a.x = hud_x(a.x, cx);
            b.x = hud_x(b.x, cx);
        }
        gl::line(gl_state(d), a, b);
    }
    queue_job(j);
}

static void fill_rect() {
    uint32_t c = cmd[0];
    Job j;
    j.kind = JOB_FILL;
    j.d = DrawCtx{};
    j.v[0].nx = cmd[1] & 0x3F0;
    j.v[0].ny = (cmd[1] >> 16) & 0x1FF;
    j.v[1].nx = ((cmd[2] & 0x3FF) + 0xF) & ~0xF;
    j.v[1].ny = (cmd[2] >> 16) & 0x1FF;
    j.v[0].r = (int)(((c >> 3) & 31) | (((c >> 11) & 31) << 5) | (((c >> 19) & 31) << 10));
    if (gl_on) {
        // menus in widescreen: solid boxes drawn with fills (e.g. the AT/MT selection bar) keep
        // their shape like the rest of the menu; wide fills (clearing the screen) stretch
        int fx = j.v[0].nx, fy = j.v[0].ny, fw = j.v[1].nx, fh = j.v[1].ny;
        float L, R;
        menu_span(da_x1, da_x2, L, R);
        float aw = R - L;
        // (also before the menu's first primitive: list rows and their separator lines are fills drawn
        // first; full-screen clears, over 90% of the width, stay as they are)
        if (hud_mode && widescreen() && strcmp(g_cur_exe, "GTMAIN.EXE") != 0 && aw >= 64 && fw <= aw * 0.9f &&
            fx + fw <= 1024 && fy + fh <= 512) {
            float c = (L + R) * 0.5f;
            bool keep = hud_mode != 2 || page_screen() ||
                        menu_group_pivot((float)fx, (float)fy, (float)(fx + fw), (float)(fy + fh), false, c);
            if (!menu_blocks) c = (L + R) * 0.5f;
            if (keep)
                gl::fill_span(hud_x((float)fx, c), fy, fw * 0.75f, fh, (uint16_t)j.v[0].r);
            else
                gl::fill(fx, fy, fw, fh, (uint16_t)j.v[0].r);
        } else {
            gl::fill(fx, fy, fw, fh, (uint16_t)j.v[0].r);
        }
    }
    prim_frame_log("fill", false, j.d, j.v[0].nx, j.v[0].ny, j.v[0].nx + j.v[1].nx, j.v[0].ny + j.v[1].ny);
    if (g_wide_log && j.v[1].nx >= 160) {
        static int nf = 0;
        if (nf++ < 200) LOGI("wide fill: %d,%d %dx%d", j.v[0].nx, j.v[0].ny, j.v[1].nx, j.v[1].ny);
    }
    if (j.v[1].nx >= 256) hud_frame_start();  // clearing the screen: a new frame
    queue_job(j);
}

uint64_t g_gpu_copies = 0;
static void vram_copy() {
    g_gpu_copies++;
    Job j;
    j.kind = JOB_COPY;
    j.d = DrawCtx{};
    j.d.mask_set = mask_set;
    j.d.mask_check = mask_check;
    j.v[0].nx = cmd[1] & 0x3FF; j.v[0].ny = (cmd[1] >> 16) & 0x1FF;
    j.v[1].nx = cmd[2] & 0x3FF; j.v[1].ny = (cmd[2] >> 16) & 0x1FF;
    j.v[2].nx = cmd[3] & 0x3FF; j.v[2].ny = (cmd[3] >> 16) & 0x1FF;
    if (!j.v[2].nx) j.v[2].nx = 0x400;
    if (!j.v[2].ny) j.v[2].ny = 0x200;
    if (g_wide_log && j.v[2].nx >= 100) {
        static int nc = 0;
        if (nc++ < 300) LOGI("wide copy: %d,%d -> %d,%d %dx%d", j.v[0].nx, j.v[0].ny, j.v[1].nx, j.v[1].ny, j.v[2].nx, j.v[2].ny);
    }
    if (gl_on) gl::copy(j.v[0].nx, j.v[0].ny, j.v[1].nx, j.v[1].ny, j.v[2].nx, j.v[2].ny);
    if (j.v[0].ny == j.v[1].ny) {
        // source and destination rows are the same: one worker does each row in order
        queue_job(j);
        return;
    }
    Rgn src{j.v[0].nx, j.v[0].ny, j.v[0].nx + j.v[2].nx, j.v[0].ny + j.v[2].ny};
    Rgn dst{j.v[1].nx, j.v[1].ny, j.v[1].nx + j.v[2].nx, j.v[1].ny + j.v[2].ny};
    TileMap t{};
    t.mark(src);
    if (t.test(dst)) {
        // a copy between different but overlapping rows depends on row order: do it here
        gen_bump(dst);
        if (gl_on) gl::mark_native(gl::Rect{dst.x0, dst.y0, dst.x1, dst.y1});
        gpu_sync();
        run_job(j, Band{0, 1});
        return;
    }
    queue_job(j, &src, 1);
}

static void start_workers() {
    unsigned hc = std::thread::hardware_concurrency();
    n_workers = (int)std::clamp<unsigned>(hc > 2 ? hc - 2 : 1, 1, 12);
    if (const char* e = getenv("GT_GPU_THREADS")) n_workers = std::clamp(atoi(e), 1, 32);
    workers = new WorkerState[n_workers];
    for (int i = 0; i < n_workers; i++) workers[i].th = std::thread(worker_main, i);
    LOGI("GPU: %d render threads", n_workers);
}

static int command_length(uint32_t w) {
    uint32_t op = w >> 24;
    switch (op >> 5) {
    case 1: return poly_words(op);
    case 2: return (op & 8) ? -1 : ((op & 0x10) ? 4 : 3);  // polyline: variable
    case 3: {
        int n = 2;
        if (op & 4) n++;
        if (((op >> 3) & 3) == 0) n++;
        return n;
    }
    case 4: return 4;
    case 5: case 6: return 3;
    default: return op == 0x02 ? 3 : 1;
    }
}

static void exec_command() {
    uint32_t op = cmd[0] >> 24;
    switch (op >> 5) {
    case 1: exec_polygon(); return;
    case 2: {
        bool gour = op & 0x10;
        uint32_t c0 = cmd[0] & 0xFFFFFF, c1 = gour ? cmd[2] & 0xFFFFFF : c0;
        exec_line_segment(&cmd[1], c0, gour ? &cmd[3] : &cmd[2], c1, op);
        return;
    }
    case 3: exec_rect(); return;
    case 4: vram_copy(); return;
    case 5: {
        gpu_sync_why(2);  // uploads are written directly by the emulation thread
        upload.active = true;
        upload.x = cmd[1] & 0x3FF; upload.y = (cmd[1] >> 16) & 0x1FF;
        upload.w = ((cmd[2] & 0xFFFF) - 1) % 1024 + 1; upload.h = (((cmd[2] >> 16) & 0xFFFF) - 1) % 512 + 1;
        upload.cx = upload.cy = 0;
        gen_bump(Rgn{upload.x, upload.y, upload.x + upload.w, upload.y + upload.h});
        note_upload_origin(Rgn{upload.x, upload.y, upload.x + upload.w, upload.y + upload.h});
        note_upload(upload.x, upload.y, upload.w, upload.h);
        if (gl_on) gl::mark_native(gl::Rect{upload.x, upload.y, upload.x + upload.w, upload.y + upload.h});
        return;
    }
    case 6: {
        gpu_sync_why(3);
        download.active = true;
        download.x = cmd[1] & 0x3FF; download.y = (cmd[1] >> 16) & 0x1FF;
        download.w = ((cmd[2] & 0xFFFF) - 1) % 1024 + 1; download.h = (((cmd[2] >> 16) & 0xFFFF) - 1) % 512 + 1;
        download.cx = download.cy = 0;
        return;
    }
    default: break;
    }
    uint32_t v = cmd[0];
    switch (op) {
    case 0x02: fill_rect(); break;
    case 0x1F: irq_flag = true; irq_raise(IRQ_GPU); break;
    case 0xE1:
        stat_texpage = v & 0x9FF;
        tex_disable = allow_tex_disable && (v & 0x800);
        dither = v & 0x200;
        draw_to_display = v & 0x400;
        break;
    case 0xE2:
        tw_mask_x = v & 31; tw_mask_y = (v >> 5) & 31;
        tw_off_x = (v >> 10) & 31; tw_off_y = (v >> 15) & 31;
        break;
    case 0xE3: da_x1 = v & 0x3FF; da_y1 = (v >> 10) & 0x3FF; break;
    case 0xE4: da_x2 = v & 0x3FF; da_y2 = (v >> 10) & 0x3FF; break;
    case 0xE5: {
        int ny = sx11((v >> 11) & 0x7FF);
        // double buffering: the drawing offset moves to the other buffer when a frame starts
        if (std::abs(ny - off_y) >= 200) hud_frame_start();
        off_x = sx11(v & 0x7FF);
        off_y = ny;
        break;
    }
    case 0xE6: mask_set = v & 1; mask_check = v & 2; break;
    default: break;
    }
}

static void upload_word(uint32_t w) {
    for (int k = 0; k < 2 && upload.active; k++) {
        uint16_t p = (uint16_t)(k ? w >> 16 : w);
        int x = upload.x + upload.cx, y = upload.y + upload.cy;
        if (!(mask_check && (px(x, y) & 0x8000))) px_fill(x, y, p | (mask_set ? 0x8000 : 0));
        if (++upload.cx >= upload.w) {
            upload.cx = 0;
            if (++upload.cy >= upload.h) {
                upload.active = false;
                if (g_wide_log && upload.w >= 100) {
                    static int nu = 0;
                    if (nu++ < 300) LOGI("wide upload: %d,%d %dx%d", upload.x, upload.y, upload.w, upload.h);
                }
                if (gl_on) gl::upload(upload.x, upload.y, upload.w, upload.h);
            }
        }
    }
}

void gpu_write_gp0(uint32_t w) {
    if (upload.active) { upload_word(w); return; }
    if (polyline) {
        if ((w & 0xF000F000u) == 0x50005000u && pl.have_prev) { polyline = false; return; }
        if (pl.gour && pl.want_color) { pl.cur_c = w & 0xFFFFFF; pl.want_color = false; return; }
        if (pl.have_prev) exec_line_segment(&pl.prev_v, pl.prev_c, &w, pl.cur_c, pl.op);
        pl.prev_v = w;
        pl.prev_c = pl.cur_c;
        pl.have_prev = true;
        pl.want_color = pl.gour;
        return;
    }
    if (cmd_len == 0) {
        int n = command_length(w);
        uint32_t op = w >> 24;
        if (n < 0) {  // polyline
            polyline = true;
            pl.op = op;
            pl.gour = op & 0x10;
            pl.cur_c = w & 0xFFFFFF;
            pl.have_prev = false;
            pl.want_color = false;
            return;
        }
        (void)op;
        cmd_need = n;
    }
    cmd[cmd_len++] = w;
    if (cmd_len >= cmd_need) {
        exec_command();
        cmd_len = 0;
    }
}

void gpu_write_gp1(uint32_t v) {
    switch (v >> 24) {
    case 0x00:
        cmd_len = 0; polyline = false; upload.active = download.active = false;
        display_disabled = true; dma_dir = 0; irq_flag = false;
        stat_texpage = 0; tex_disable = dither = draw_to_display = false;
        mask_set = mask_check = false;
        tw_mask_x = tw_mask_y = tw_off_x = tw_off_y = 0;
        da_x1 = da_y1 = 0; da_x2 = da_y2 = 0; off_x = off_y = 0;
        disp_x = disp_y = 0; disp_mode = 0;
        break;
    case 0x01: cmd_len = 0; polyline = false; upload.active = false; break;
    case 0x02: irq_flag = false; break;
    case 0x03: display_disabled = v & 1; break;
    case 0x04: dma_dir = v & 3; break;
    case 0x05: disp_x = v & 0x3FE; disp_y = (v >> 10) & 0x1FF; menu_groups_flip(); break;
    case 0x06: h_start = v & 0xFFF; h_end = (v >> 12) & 0xFFF; break;
    case 0x07: v_start = v & 0x3FF; v_end = (v >> 10) & 0x3FF; break;
    case 0x08: disp_mode = v & 0xFF; break;
    case 0x09: allow_tex_disable = v & 1; break;
    case 0x10: {
        uint32_t r = 0;
        switch (v & 7) {
        case 2: r = tw_mask_x | (tw_mask_y << 5) | (tw_off_x << 10) | (tw_off_y << 15); break;
        case 3: r = da_x1 | (da_y1 << 10); break;
        case 4: r = da_x2 | (da_y2 << 10); break;
        case 5: r = (off_x & 0x7FF) | ((off_y & 0x7FF) << 11); break;
        case 7: r = 2; break;
        }
        download.active = false;
        extern uint32_t gpu_info_latch;
        gpu_info_latch = r;
        break;
    }
    default: break;
    }
}

uint32_t gpu_info_latch = 0;

uint32_t gpu_read() {
    if (!download.active) return gpu_info_latch;
    uint32_t out = 0;
    for (int k = 0; k < 2 && download.active; k++) {
        out |= (uint32_t)px(download.x + download.cx, download.y + download.cy) << (16 * k);
        if (++download.cx >= download.w) {
            download.cx = 0;
            if (++download.cy >= download.h) download.active = false;
        }
    }
    return out;
}

uint32_t gpu_stat() {
    uint32_t s = stat_texpage & 0x7FF;
    if (mask_set) s |= 1u << 11;
    if (mask_check) s |= 1u << 12;
    if (tex_disable) s |= 1u << 15;
    s |= ((disp_mode >> 6) & 1) << 16;   // hres2
    s |= (disp_mode & 3) << 17;          // hres1
    s |= ((disp_mode >> 2) & 1) << 19;   // vres
    s |= ((disp_mode >> 3) & 1) << 20;   // PAL
    s |= ((disp_mode >> 4) & 1) << 21;   // 24-bit
    s |= ((disp_mode >> 5) & 1) << 22;   // interlace
    if (display_disabled) s |= 1u << 23;
    if (irq_flag) s |= 1u << 24;
    s |= 1u << 26;                       // ready for command
    if (download.active) s |= 1u << 27;  // ready to send VRAM to CPU
    s |= 1u << 28;                       // ready for DMA block
    s |= (uint32_t)dma_dir << 29;
    switch (dma_dir) {
    case 1: case 2: s |= 1u << 25; break;
    case 3: if (download.active) s |= 1u << 25; break;
    default: break;
    }
    // odd/even line
    if (!vblank_now) {
        bool interlace = disp_mode & 0x20;
        if (interlace) s |= (uint32_t)(frame_count() & 1) << 31;
        else s |= (uint32_t)(hblank_count(now()) & 1) << 31;
    }
    if (disp_mode & 0x20) s |= (uint32_t)(frame_count() & 1) << 13;
    return s;
}

void gpu_vblank(bool in_vblank) { vblank_now = in_vblank; }

DisplayInfo gpu_display() {
    static const int hres[8] = {256, 320, 512, 640, 368, 368, 368, 368};
    DisplayInfo d;
    int idx = (disp_mode & 3) | ((disp_mode >> 4) & 4);
    d.w = (disp_mode & 0x40) ? 368 : hres[disp_mode & 3];
    (void)idx;
    int lines = v_end - v_start;
    if (lines <= 0 || lines > 256) lines = 240;
    d.h = (disp_mode & 0x24) == 0x24 ? lines * 2 : lines;
    d.x = disp_x;
    d.y = disp_y;
    d.rgb24 = disp_mode & 0x10;
    d.enabled = !display_disabled;
    return d;
}

const uint16_t* gpu_vram() { return vram.data(); }

// Convert the displayed 15-bit area (native x, y, w, h) at internal resolution to ARGB,
// on the render threads after all queued drawing. Returns when done.
void gpu_convert_display(uint32_t* dst, int pitch_px, int x, int y, int w, int h) {
    if (gl_on) {
        gl::read_display(dst, pitch_px, x, y, w, h);
        return;
    }
    Job j;
    j.kind = JOB_CONVERT;
    j.v[0].nx = x << sh;
    j.v[0].ny = y << sh;
    j.v[1].nx = w << sh;
    j.v[1].ny = h << sh;
    j.dst = dst;
    j.pitch = pitch_px;
    submit(j);
    gpu_sync();
}
uint16_t gpu_vram_native(int x, int y) { return px(x, y); }
int gpu_scale() { return gl_on ? gl::scale() : 1 << sh; }

// software renderer internal resolution: 1 << nsh
static void soft_set_shift(int nsh) {
    gpu_sync();
    threaded = nsh > 0 || gl_on;
    if (threaded && !workers) start_workers();
    if (nsh == sh) return;
    // resample the current contents so a change while running keeps the picture
    std::vector<uint16_t> old;
    old.swap(vram);
    int osh = sh;
    sh = nsh;
    VW = 1024 << sh;
    VH = 512 << sh;
    vram.assign((size_t)VW * VH, 0);
    for (int y = 0; y < VH; y++)
        for (int x = 0; x < VW; x++) {
            int ox = osh >= sh ? x << (osh - sh) : x >> (sh - osh);
            int oy = osh >= sh ? y << (osh - sh) : y >> (sh - osh);
            vram[((size_t)y << (10 + sh)) | x] = old[((size_t)oy << (10 + osh)) | ox];
        }
}

void gpu_set_scale(int scale) {
    if (gl_on) {  // OpenGL: any whole number (720p = 3x, 4K = 9x, 8K = 18x...)
        soft_set_shift(0);
        gl::set_scale(std::max(1, scale));
        return;
    }
    int nsh = 0;  // software: 1x, 2x, 4x or 8x
    while (nsh < 3 && (2 << nsh) <= scale) nsh++;
    soft_set_shift(nsh);
}
int gpu_max_scale() { return gl_on ? gl::max_scale() : 4; }

// switch between the software renderer and the OpenGL one; returns whether OpenGL is on
bool gpu_set_gl(bool on, int scale) {
    if (on == gl_on) return gl_on;
    gpu_sync();
    if (on) {
        if (!gl::init()) {
            LOGW("gl: OpenGL renderer unavailable, staying on the software renderer");
            return false;
        }
        gl_on = true;
        soft_set_shift(0);  // native VRAM for everything the machine reads
        gl::set_scale(scale);
        gl::set_truecolor(dither_mode == 0);
        gl::set_texture_filter(tex_filter_mode, tex_filter_sprites);
        gl::resync();
        LOGI("renderer: OpenGL (%dx)", gl::scale());
    } else {
        gl_on = false;
        gpu_set_scale(scale);
        LOGI("renderer: software (%dx)", 1 << sh);
    }
    return gl_on;
}
bool gpu_gl() { return gl_on; }

// texture filter of the OpenGL renderer (kept for when it is switched on)
void gpu_set_texture_filter(int mode, bool sprites) {
    tex_filter_mode = mode;
    tex_filter_sprites = sprites;
    if (gl_on) gl::set_texture_filter(mode, sprites);
}
int gpu_texture_filter() { return tex_filter_mode; }
void gpu_set_car_shine(bool on) { car_shine = on; }
bool gpu_car_shine() { return car_shine; }
bool gpu_texture_filter_sprites() { return tex_filter_sprites; }

void gpu_set_dither(bool on) {
    dither_mode = on ? 1 : 0;
    // OpenGL renderer: without dithering, keep colours in 24 bits (no 15-bit banding)
    if (gl_on) gl::set_truecolor(!on);
}

// displayed area -> out_w x out_h ARGB. The OpenGL renderer reduces its internal-resolution
// picture on the GPU (supersampling); the software one needs out = area x scale.
void gpu_convert_display_out(uint32_t* dst, int pitch_px, int x, int y, int w, int h, int out_w, int out_h) {
    if (gl_on) {
        gl::read_display_scaled(dst, pitch_px, x, y, w, h, out_w, out_h);
        return;
    }
    gpu_convert_display(dst, pitch_px, x, y, w, h);
}
bool gpu_dither() { return dither_mode != 0; }

void gpu_init() {
    gpu_sync();
    std::fill(vram.begin(), vram.end(), 0);
    gpu_write_gp1(0);
    gen_bump(Rgn{0, 0, 1024, 512});
    gpu_texrep_reload();
    // GT_TEXDUMP=carro|pista|menus starts a capture right at boot (testing)
    if (const char* e = getenv("GT_TEXDUMP")) {
        int want = !strcmp(e, "carro") ? 1 : !strcmp(e, "pista") ? 2 : !strcmp(e, "menus") ? 3 : 0;
        if (want) {
            dump_mode = want - 1;
            gpu_texdump_cycle();
        }
    }
}

void gpu_state(StateIO& s) {
    s.section(0x47505501);
    gpu_sync();
    s.io(stat_texpage);
    s.io(tex_disable);
    s.io(allow_tex_disable);
    s.io(dither);
    s.io(draw_to_display);
    s.io(mask_set);
    s.io(mask_check);
    s.io(tw_mask_x);
    s.io(tw_mask_y);
    s.io(tw_off_x);
    s.io(tw_off_y);
    s.io(da_x1);
    s.io(da_y1);
    s.io(da_x2);
    s.io(da_y2);
    s.io(off_x);
    s.io(off_y);
    s.io(display_disabled);
    s.io(dma_dir);
    s.io(disp_x);
    s.io(disp_y);
    s.io(h_start);
    s.io(h_end);
    s.io(v_start);
    s.io(v_end);
    s.io(disp_mode);
    s.io(irq_flag);
    s.io(vblank_now);
    s.io(cmd);
    s.io(cmd_len);
    s.io(cmd_need);
    s.io(polyline);
    s.io(pl);
    s.io(upload);
    s.io(download);
    // VRAM at the internal resolution it was saved with; converted if that differs now
    int saved_sh = sh;
    s.io(saved_sh);
    if (!s.loading) {
        s.vec(vram);
        return;
    }
    std::vector<uint16_t> img;
    s.vec(img);
    if (!s.ok) return;
    gen_bump(Rgn{0, 0, 1024, 512});
    if (saved_sh == sh && img.size() == vram.size()) {
        vram.swap(img);
        if (gl_on) gl::resync();
        return;
    }
    int ssh = saved_sh;
    for (int y = 0; y < 512; y++)
        for (int x = 0; x < 1024; x++) {
            size_t si = ((size_t)(y << ssh) << (10 + ssh)) | (size_t)(x << ssh);
            px_fill(x, y, si < img.size() ? img[si] : 0);
        }
    if (gl_on) gl::resync();
}

}  // namespace psx

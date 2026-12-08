// OpenGL renderer (GPU path).
//
// The software renderer in gpu.cpp keeps running at native resolution (1x) and stays the
// authority for everything the emulated machine can see: CPU reads of VRAM, texture hashing,
// save states, 24-bit (FMV) display. This module redraws the same commands with OpenGL at the
// internal resolution scale, only for what is shown on screen. Textures and CLUTs are sampled
// from a copy of the native VRAM, exactly like the software renderer does at any scale (it
// reads the top-left sample of each native pixel), so the picture matches it.
#pragma once
#include <cstdint>

namespace psx::gl {

// Everything a primitive needs, filled in by gpu.cpp from its draw context.
struct PrimState {
    bool textured, raw, semi, dither, mask_set, mask_check;
    int semi_mode;               // 0 B/2+F/2, 1 B+F, 2 B-F, 3 B+F/4
    int tp_x, tp_y, tp_depth;    // texpage base (native pixels), depth 0=4bit 1=8bit 2=15bit
    int clut_x, clut_y;
    int tw_mask_x, tw_mask_y, tw_off_x, tw_off_y;
    int da_x1, da_y1, da_x2, da_y2;  // drawing area, native, inclusive
    // texture replacement (textures/replace): an image rep_px_w x rep_px_h (RGBA bytes) that covers
    // the page texels rep_u0..+rep_tw, rep_v0..+rep_th; null when the texture is not replaced
    const void* rep_id = nullptr;  // identity of the image (stays valid until repl_reset)
    const uint32_t* rep_rgba = nullptr;
    int rep_px_w = 0, rep_px_h = 0;
    int rep_u0 = 0, rep_v0 = 0, rep_tw = 0, rep_th = 0;
    bool shine = false;  // car paint: specular highlight and sky reflection (needs view positions)
};

struct Vtx {
    float x, y;    // native pixels (sub-pixel with PGXP)
    int r, g, b;   // 0..255
    int u, v;      // texel coordinates
    float vx = 0, vy = 0, vz = 0;  // view-space position (car shine), vz 0 = unknown
};

struct Rect { int x0, y0, x1, y1; };  // native, exclusive end

bool init();          // creates the OpenGL context; false if unavailable
bool ready();
void set_scale(int s);  // any whole number up to max_scale() (falls back if video memory runs out)
int scale();
int max_scale();

void mark_native(Rect r);  // the software VRAM changed in r (the copy for sampling is stale)
void triangle(const PrimState& s, const Vtx v[3], const Rect* reads, int nreads);
// screen box x, y, w, h (native pixels, may be fractional: the widescreen HUD is squeezed), texture
// area u0, v0, tw x th texels
void rect(const PrimState& s, float x, float y, float w, float h, int r, int g, int b, int u0, int v0, int tw, int th,
          const Rect* reads, int nreads);
void line(const PrimState& s, const Vtx& a, const Vtx& b);
// widescreen HUD: mark where a text starts in the pending batch, and move what was added since
// sideways (dx in native pixels) if the batch has not been drawn in between
struct Mark { size_t index; uint64_t gen; };
Mark batch_mark();
void shift_x(const Mark& m, float dx);
void fill(int x, int y, int w, int h, uint16_t col);
void fill_span(float x, int y, float w, int h, uint16_t col);  // fractional x / width, no wrapping
void copy(int sx, int sy, int dx, int dy, int w, int h);
void upload(int x, int y, int w, int h);  // CPU upload finished: take it from the software VRAM
void resync();                            // redraw the whole VRAM from the software copy
// displayed area (native x, y, w, h) at internal resolution -> ARGB rows (pitch in pixels)
void read_display(uint32_t* dst, int pitch_px, int x, int y, int w, int h);
// the same area reduced on the GPU to out_w x out_h (area average of every internal pixel each
// output pixel covers: supersampling anti-aliasing), so only the window-sized picture is read back
void read_display_scaled(uint32_t* dst, int pitch_px, int x, int y, int w, int h, int out_w, int out_h);
// 24-bit colour: no 15-bit quantization of shaded / textured colours (used when dithering is off)
void set_truecolor(bool on);
// the replacement images were reloaded or dropped: forget the copies on the GPU
void repl_reset();
// texture filter: 0 nearest (PS1), 1 bilinear, 2 JINC2, 3 xBR (light); rects: also sprites (HUD, text)
void set_texture_filter(int mode, bool rects);

}  // namespace psx::gl

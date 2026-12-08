// OpenGL renderer (see gpu_gl.h).
//
// Layout: VRAM row y is texture row y (no flip), so gl_FragCoord is the internal-resolution VRAM
// position plus 0.5. Vertices are shifted by half an internal pixel: the software rasterizer
// samples coverage and attributes at integer positions, OpenGL at pixel centres.
//
// Colour target: RGBA8, RGB = 5-bit channel / 31, A = bit 15 (mask / semi-transparency bit).
// Semi-transparency uses dual-source blending, so opaque and semi-transparent texels of one
// primitive, and every blend mode except B-F, share one blend state:
//     result = src0 + dst * src1
// B-F needs a subtracting blend equation: those primitives draw in two passes (opaque texels,
// then semi-transparent texels).
// Not emulated yet: the mask-check bit (drawing over pixels with bit 15 set).
#include "gpu_gl.h"

#include <SDL.h>
#include <SDL_opengl.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>
#include <vector>

#include "psx.h"

#ifndef GL_SRC1_COLOR
#define GL_SRC1_COLOR 0x88F9
#endif
#ifndef GL_R16UI
#define GL_R16UI 0x8234
#endif
#ifndef GL_RED_INTEGER
#define GL_RED_INTEGER 0x8D94
#endif

#ifndef APIENTRY
#define APIENTRY
#endif

namespace psx::gl {

// ---- function loading (everything through SDL_GL_GetProcAddress, nothing linked) ----------
#define GL_FUNCS(X)                                                                                         \
    X(void, Viewport, (GLint, GLint, GLsizei, GLsizei))                                                    \
    X(void, Scissor, (GLint, GLint, GLsizei, GLsizei))                                                     \
    X(void, Enable, (GLenum))                                                                              \
    X(void, Disable, (GLenum))                                                                             \
    X(void, Clear, (GLbitfield))                                                                           \
    X(void, ClearColor, (GLfloat, GLfloat, GLfloat, GLfloat))                                              \
    X(void, BlendFuncSeparate, (GLenum, GLenum, GLenum, GLenum))                                           \
    X(void, BlendEquationSeparate, (GLenum, GLenum))                                                       \
    X(void, GenTextures, (GLsizei, GLuint*))                                                               \
    X(void, DeleteTextures, (GLsizei, const GLuint*))                                                      \
    X(void, BindTexture, (GLenum, GLuint))                                                                 \
    X(void, ActiveTexture, (GLenum))                                                                       \
    X(void, TexImage2D, (GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*))      \
    X(void, TexSubImage2D, (GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void*))   \
    X(void, TexParameteri, (GLenum, GLenum, GLint))                                                        \
    X(void, PixelStorei, (GLenum, GLint))                                                                  \
    X(void, ReadPixels, (GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*))                           \
    X(GLenum, GetError, (void))                                                                            \
    X(void, GetIntegerv, (GLenum, GLint*))                                                                 \
    X(const GLubyte*, GetString, (GLenum))                                                                 \
    X(void, GenBuffers, (GLsizei, GLuint*))                                                                \
    X(void, BindBuffer, (GLenum, GLuint))                                                                  \
    X(void, BufferData, (GLenum, GLsizeiptr, const void*, GLenum))                                         \
    X(void, GenVertexArrays, (GLsizei, GLuint*))                                                           \
    X(void, BindVertexArray, (GLuint))                                                                     \
    X(void, EnableVertexAttribArray, (GLuint))                                                             \
    X(void, VertexAttribPointer, (GLuint, GLint, GLenum, GLboolean, GLsizei, const void*))                 \
    X(void, VertexAttribIPointer, (GLuint, GLint, GLenum, GLsizei, const void*))                           \
    X(GLuint, CreateShader, (GLenum))                                                                      \
    X(void, ShaderSource, (GLuint, GLsizei, const GLchar* const*, const GLint*))                           \
    X(void, CompileShader, (GLuint))                                                                       \
    X(void, GetShaderiv, (GLuint, GLenum, GLint*))                                                         \
    X(void, GetShaderInfoLog, (GLuint, GLsizei, GLsizei*, GLchar*))                                        \
    X(GLuint, CreateProgram, (void))                                                                       \
    X(void, AttachShader, (GLuint, GLuint))                                                                \
    X(void, LinkProgram, (GLuint))                                                                         \
    X(void, GetProgramiv, (GLuint, GLenum, GLint*))                                                        \
    X(void, GetProgramInfoLog, (GLuint, GLsizei, GLsizei*, GLchar*))                                       \
    X(void, UseProgram, (GLuint))                                                                          \
    X(GLint, GetUniformLocation, (GLuint, const GLchar*))                                                  \
    X(void, Uniform1i, (GLint, GLint))                                                                     \
    X(void, Uniform2f, (GLint, GLfloat, GLfloat))                                                          \
    X(void, Uniform4f, (GLint, GLfloat, GLfloat, GLfloat, GLfloat))                                        \
    X(void, BindAttribLocation, (GLuint, GLuint, const GLchar*))                                           \
    X(void, BindFragDataLocationIndexed, (GLuint, GLuint, GLuint, const GLchar*))                          \
    X(void, GenFramebuffers, (GLsizei, GLuint*))                                                           \
    X(void, DeleteFramebuffers, (GLsizei, const GLuint*))                                                  \
    X(void, BindFramebuffer, (GLenum, GLuint))                                                             \
    X(void, FramebufferTexture2D, (GLenum, GLenum, GLenum, GLuint, GLint))                                 \
    X(GLenum, CheckFramebufferStatus, (GLenum))                                                            \
    X(void, BlitFramebuffer, (GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum)) \
    X(void, DrawArrays, (GLenum, GLint, GLsizei))

namespace f {
#define X(ret, name, args) typedef ret(APIENTRY* T_##name) args; static T_##name name = nullptr;
GL_FUNCS(X)
#undef X
}  // namespace f

static SDL_Window* win = nullptr;
static SDL_GLContext ctx = nullptr;
static bool ok = false;
static int S = 1;  // internal resolution scale
static int TW = 1024, TH = 512;

static GLint u_draw_filter = -1, u_draw_filter_rect = -1;
static int tex_filter = 0;           // see set_texture_filter
static bool tex_filter_rect = false;
static GLuint tex_atlas = 0;            // RGBA8 replacement images (texture replacement)
static GLuint tex_native = 0;           // R16UI 1024x512 copy of the software VRAM (for sampling)
static GLuint tex_target = 0, fbo = 0;  // RGBA8 internal-resolution VRAM (what is shown)
static GLuint tex_temp = 0, fbo_temp = 0;  // scratch for VRAM copies
static GLuint tex_out = 0, fbo_out = 0;    // window-sized picture (supersampled)
static int out_w = 0, out_h = 0;
static GLuint vao = 0, vbo = 0;
static GLuint prog_draw = 0, prog_blit = 0, prog_down = 0;
static GLint u_draw_size = -1, u_draw_scale = -1, u_draw_pass = -1, u_draw_true = -1, u_blit_size = -1,
             u_blit_scale = -1, u_down_size = -1, u_down_rect = -1;
static bool truecolor = false;

static inline void cur() {
    if (SDL_GL_GetCurrentContext() != ctx) SDL_GL_MakeCurrent(win, ctx);
}

// ---- native VRAM copy: stale tiles (16x8 native pixels) ----------------------------------
static uint64_t stale[64];
static bool any_stale = true;

void mark_native(Rect r) {
    if (r.x1 - r.x0 >= 1024) { r.x0 = 0; r.x1 = 1024; }
    if (r.y1 - r.y0 >= 512) { r.y0 = 0; r.y1 = 512; }
    if (r.x1 <= r.x0 || r.y1 <= r.y0) return;
    for (int ty = r.y0 >> 3; ty <= (r.y1 - 1) >> 3; ty++)
        for (int tx = r.x0 >> 4; tx <= (r.x1 - 1) >> 4; tx++) stale[ty & 63] |= 1ull << (tx & 63);
    any_stale = true;
}

static bool is_stale(Rect r) {
    if (!any_stale) return false;
    if (r.x1 - r.x0 >= 1024) { r.x0 = 0; r.x1 = 1024; }
    if (r.y1 - r.y0 >= 512) { r.y0 = 0; r.y1 = 512; }
    if (r.x1 <= r.x0 || r.y1 <= r.y0) return false;
    for (int ty = r.y0 >> 3; ty <= (r.y1 - 1) >> 3; ty++)
        for (int tx = r.x0 >> 4; tx <= (r.x1 - 1) >> 4; tx++)
            if (stale[ty & 63] & (1ull << (tx & 63))) return true;
    return false;
}

// bring the native copy up to date (rows holding stale tiles)
static void sync_native() {
    if (!any_stale) return;
    gpu_sync();
    const uint16_t* v = gpu_vram();  // the software renderer runs at 1x while this one is active
    f::BindTexture(GL_TEXTURE_2D, tex_native);
    f::PixelStorei(GL_UNPACK_ALIGNMENT, 2);
    f::PixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    int y = 0;
    while (y < 64) {
        if (!stale[y]) { y++; continue; }
        int y0 = y;
        while (y < 64 && stale[y]) y++;
        f::TexSubImage2D(GL_TEXTURE_2D, 0, 0, y0 * 8, 1024, (y - y0) * 8, GL_RED_INTEGER, GL_UNSIGNED_SHORT,
                         v + (size_t)y0 * 8 * 1024);
    }
    memset(stale, 0, sizeof stale);
    any_stale = false;
}

// ---- shaders ---------------------------------------------------------------------------------
static const char* kDrawVS = R"(#version 330 core
layout(location = 0) in vec2 a_pos;
layout(location = 1) in vec4 a_col;
layout(location = 2) in vec2 a_uv;
layout(location = 3) in uvec4 a_info;
layout(location = 4) in uvec3 a_rep;
layout(location = 5) in uint a_lim;
layout(location = 6) in vec3 a_nrm;
uniform vec2 u_size;
noperspective out vec4 v_col;
noperspective out vec2 v_uv;
flat out uvec4 v_info;
flat out uvec3 v_rep;
flat out uint v_lim;
flat out vec3 v_nrm;
void main() {
    v_lim = a_lim;
    v_nrm = a_nrm;
    v_col = a_col;
    v_uv = a_uv;
    v_info = a_info;
    v_rep = a_rep;
    gl_Position = vec4((a_pos + 0.5) / u_size * 2.0 - 1.0, 0.0, 1.0);
}
)";

// info.x = clut x | y << 16, info.y = texpage x | y << 16, info.z = texture window,
// info.w = flags: 1 textured, 2 raw, 4 semi, 8-16 semi mode, 32 dither, 64 mask set, 128 rect,
//          256-512 texture depth, 1024 replaced texture
// rep.x = atlas x | y << 16, rep.y = atlas w | h << 16 (the replacement image),
// rep.z = page texels it covers: u0 | v0 << 8 | (w - 1) << 16 | (h - 1) << 24
static const char* kDrawFS = R"(#version 330 core
uniform usampler2D u_vram;
uniform sampler2D u_atlas;
uniform int u_scale;
uniform int u_pass;  // 0 all texels, 1 opaque texels only, 2 semi-transparent texels only
uniform int u_true;  // 1: 24-bit colour (no 15-bit quantization of shading)
uniform int u_filter;       // texture filter: 0 nearest, 1 bilinear, 2 JINC2, 3 xBR (light)
uniform int u_filter_rect;  // 1: also filter rectangles (sprites: HUD, text, menus)
flat in uint v_lim;         // texels the primitive uses: u0 | v0 << 8 | u1 << 16 | v1 << 24
flat in vec3 v_nrm;         // car shine: surface normal in view space (flag 2048)
noperspective in vec4 v_col;
noperspective in vec2 v_uv;
flat in uvec4 v_info;
flat in uvec3 v_rep;
layout(location = 0, index = 0) out vec4 o_col;
layout(location = 0, index = 1) out vec4 o_fac;
const int dtab[16] = int[16](-4, 0, -3, 1, 2, -2, 3, -1, -3, 1, -4, 0, 3, -1, 2, -2);
uint vram(int x, int y) { return texelFetch(u_vram, ivec2(x & 1023, y & 511), 0).r; }

// texture of the current primitive (set in main)
int g_tpx, g_tpy, g_cx, g_cy, g_depth, g_mx, g_my, g_ox, g_oy;
ivec4 g_lim;  // u0, v0, u1, v1
uint fetch(ivec2 p) {
    // stay inside the texels this primitive uses: no bleeding from a neighbouring letter or picture
    int u = clamp(p.x, g_lim.x, g_lim.z) & 255, v = clamp(p.y, g_lim.y, g_lim.w) & 255;
    u = (u & ~(g_mx * 8)) | ((g_ox & g_mx) * 8);
    v = (v & ~(g_my * 8)) | ((g_oy & g_my) * 8);
    if (g_depth == 0) {
        uint w = vram(g_tpx + (u >> 2), g_tpy + v);
        return vram(g_cx + int((w >> uint((u & 3) * 4)) & 15u), g_cy);
    } else if (g_depth == 1) {
        uint w = vram(g_tpx + (u >> 1), g_tpy + v);
        return vram(g_cx + int((w >> uint((u & 1) * 8)) & 255u), g_cy);
    }
    return vram(g_tpx + u, g_tpy + v);
}
// colour 0..1 and coverage (texel 0 is transparent)
vec4 tcol(uint t) {
    if (t == 0u) return vec4(0.0);
    return vec4(float(t & 31u), float((t >> 5) & 31u), float((t >> 10) & 31u), 31.0) / 31.0;
}
// sums of colour weighted by coverage: transparent texels never darken the edges
struct Acc { vec3 c; float a; float w; };
void add(inout Acc s, vec4 c, float w) { s.c += c.rgb * c.a * w; s.a += c.a * w; s.w += w; }
vec4 done(Acc s) { return vec4(s.c / max(s.a, 1e-4), s.a / max(s.w, 1e-4)); }

// q: position in texels, texel i covering [i, i + 1)
vec4 f_bilinear(vec2 q) {
    vec2 b = q - 0.5, fl = floor(b), fr = b - fl;
    ivec2 i = ivec2(fl);
    Acc s = Acc(vec3(0.0), 0.0, 0.0);
    add(s, tcol(fetch(i)), (1.0 - fr.x) * (1.0 - fr.y));
    add(s, tcol(fetch(i + ivec2(1, 0))), fr.x * (1.0 - fr.y));
    add(s, tcol(fetch(i + ivec2(0, 1))), (1.0 - fr.x) * fr.y);
    add(s, tcol(fetch(i + ivec2(1, 1))), fr.x * fr.y);
    return done(s);
}
// windowed jinc (sinc approximation) over 4x4 texels, clamped to the 2x2 nearest (no ringing)
vec4 f_jinc2(vec2 q) {
    const float PI = 3.14159265, WA = 0.44 * PI, WB = 0.82 * PI;
    vec2 b = q - 0.5, fl = floor(b), fr = b - fl;
    ivec2 i = ivec2(fl);
    Acc s = Acc(vec3(0.0), 0.0, 0.0);
    vec3 lo = vec3(1.0), hi = vec3(0.0);
    for (int y = -1; y <= 2; y++)
        for (int x = -1; x <= 2; x++) {
            vec4 c = tcol(fetch(i + ivec2(x, y)));
            float d = length(vec2(x, y) - fr);
            float w = d < 1e-3 ? WA * WB : sin(d * WA) * sin(d * WB) / (d * d);
            add(s, c, w);
            if (x >= 0 && x <= 1 && y >= 0 && y <= 1 && c.a > 0.0) { lo = min(lo, c.rgb); hi = max(hi, c.rgb); }
        }
    vec4 r = done(s);
    r.rgb = clamp(r.rgb, lo, hi);
    r.a = f_bilinear(q).a;  // edges as smooth as bilinear
    return r;
}
// xBR-style (light): inside each texel, a diagonal edge between the two neighbours towards that
// corner is drawn as a smooth line instead of a stair step (Scale2x rule, continuous boundary)
bool same(vec4 a, vec4 b) {
    if ((a.a < 0.5) != (b.a < 0.5)) return false;
    if (a.a < 0.5) return true;
    vec3 d = a.rgb - b.rgb;
    float y = dot(d, vec3(0.299, 0.587, 0.114));
    return abs(y) < 0.08 && length(d) < 0.15;
}
vec4 f_xbr(vec2 q) {
    ivec2 e = ivec2(floor(q));
    vec2 fp = q - floor(q);
    ivec2 dir = ivec2(fp.x < 0.5 ? -1 : 1, fp.y < 0.5 ? -1 : 1);
    vec4 E = tcol(fetch(e));
    vec4 PX = tcol(fetch(e + ivec2(dir.x, 0))), PY = tcol(fetch(e + ivec2(0, dir.y)));
    vec4 OX = tcol(fetch(e - ivec2(dir.x, 0))), OY = tcol(fetch(e - ivec2(0, dir.y)));
    if (same(PX, PY) && !same(E, PX) && !same(PX, OX) && !same(PY, OY)) {
        // distance from the texel's centre towards the corner: 0 centre .. 2 corner, edge at 1
        float k = abs(fp.x - 0.5) * 2.0 + abs(fp.y - 0.5) * 2.0;
        float t = clamp((k - 1.0) * 4.0 + 0.5, 0.0, 1.0);
        vec4 n = mix(PX, PY, 0.5);
        vec3 rgb = E.a < 0.5 ? n.rgb : n.a < 0.5 ? E.rgb : mix(E.rgb, n.rgb, t);
        return vec4(rgb, mix(E.a, n.a, t));
    }
    return E;
}

void main() {
    uint f = v_info.w;
    bool textured = (f & 1u) != 0u, raw = (f & 2u) != 0u, semi = (f & 4u) != 0u;
    bool dith = (f & 32u) != 0u, mset = (f & 64u) != 0u, is_rect = (f & 128u) != 0u;
    int mode = int((f >> 3) & 3u), depth = int((f >> 8) & 3u);
    ivec2 ip = ivec2(gl_FragCoord.xy);
    int dt = dtab[((ip.y / u_scale) & 3) * 4 + ((ip.x / u_scale) & 3)];
    int r = clamp(int(floor(v_col.r + 0.5)), 0, 255);
    int g = clamp(int(floor(v_col.g + 0.5)), 0, 255);
    int b = clamp(int(floor(v_col.b + 0.5)), 0, 255);
    int r5, g5, b5;
    uint hi = 0u;
    bool semi_px = semi;
    vec3 tc = vec3(0.0);  // texel colour 0..1 (24-bit colour mode)
    if (textured) {
        int u, v;
        if (is_rect) {
            u = int(floor(v_uv.x + 0.001));
            v = int(floor(v_uv.y + 0.001));
        } else {
            u = clamp(int(floor(v_uv.x + 0.5)), 0, 255);
            v = clamp(int(floor(v_uv.y + 0.5)), 0, 255);
        }
        u &= 255;
        v &= 255;
        int mx = int(v_info.z & 31u), my = int((v_info.z >> 5) & 31u);
        int ox = int((v_info.z >> 10) & 31u), oy = int((v_info.z >> 15) & 31u);
        u = (u & ~(mx * 8)) | ((ox & mx) * 8);
        v = (v & ~(my * 8)) | ((oy & my) * 8);
        int tpx = int(v_info.y & 0xFFFFu), tpy = int(v_info.y >> 16);
        int cx = int(v_info.x & 0xFFFFu), cy = int(v_info.x >> 16);
        g_tpx = tpx; g_tpy = tpy; g_cx = cx; g_cy = cy; g_depth = depth;
        g_mx = mx; g_my = my; g_ox = ox; g_oy = oy;
        g_lim = ivec4(int(v_lim & 255u), int((v_lim >> 8) & 255u), int((v_lim >> 16) & 255u), int(v_lim >> 24));
        uint t;
        if (depth == 0) {
            uint w = vram(tpx + (u >> 2), tpy + v);
            t = vram(cx + int((w >> uint((u & 3) * 4)) & 15u), cy);
        } else if (depth == 1) {
            uint w = vram(tpx + (u >> 1), tpy + v);
            t = vram(cx + int((w >> uint((u & 1) * 8)) & 255u), cy);
        } else {
            t = vram(tpx + u, tpy + v);
        }
        // replaced texture: the high-quality image, sampled inside the texel too (its detail)
        bool replaced = false;
        vec4 rc = vec4(0.0);
        if ((f & 1024u) != 0u) {
            int lu = u - int(v_rep.z & 255u), lv = v - int((v_rep.z >> 8) & 255u);
            int rw = int((v_rep.z >> 16) & 255u) + 1, rh = int(v_rep.z >> 24) + 1;
            if (lu >= 0 && lu < rw && lv >= 0 && lv < rh) {
                float fu = is_rect ? v_uv.x - floor(v_uv.x + 0.001) : v_uv.x + 0.5 - floor(v_uv.x + 0.5);
                float fv = is_rect ? v_uv.y - floor(v_uv.y + 0.001) : v_uv.y + 0.5 - floor(v_uv.y + 0.5);
                fu = clamp(fu, 0.0, 0.999);
                fv = clamp(fv, 0.0, 0.999);
                int aw = int(v_rep.y & 0xFFFFu), ah = int(v_rep.y >> 16);
                int X = min(int((float(lu) + fu) * float(aw) / float(rw)), aw - 1);
                int Y = min(int((float(lv) + fv) * float(ah) / float(rh)), ah - 1);
                rc = texelFetch(u_atlas, ivec2(int(v_rep.x & 0xFFFFu) + X, int(v_rep.x >> 16) + Y), 0);
                replaced = true;
            }
        }
        if (replaced) {
            if (rc.a < 0.5) discard;
            // colour from the replacement, semi-transparency bit from the original texel
            r5 = int(rc.r * 255.0 + 0.5) >> 3;
            g5 = int(rc.g * 255.0 + 0.5) >> 3;
            b5 = int(rc.b * 255.0 + 0.5) >> 3;
            t = (t & 0x8000u) | uint(r5) | (uint(g5) << 5) | (uint(b5) << 10);
            tc = rc.rgb;
        } else if (u_filter != 0 && (!is_rect || u_filter_rect != 0)) {
            // filtered: colour and coverage from the neighbours, semi-transparency bit from the texel
            vec2 q = is_rect ? v_uv : v_uv + 0.5;
            vec4 fc = u_filter == 1 ? f_bilinear(q) : u_filter == 2 ? f_jinc2(q) : f_xbr(q);
            if (fc.a < 0.5) discard;
            tc = clamp(fc.rgb, 0.0, 1.0);
            r5 = int(tc.r * 31.0 + 0.5);
            g5 = int(tc.g * 31.0 + 0.5);
            b5 = int(tc.b * 31.0 + 0.5);
            t = (t & 0x8000u) | uint(r5) | (uint(g5) << 5) | (uint(b5) << 10);
        } else {
            if (t == 0u) discard;
            r5 = int(t & 31u);
            g5 = int((t >> 5) & 31u);
            b5 = int((t >> 10) & 31u);
            tc = vec3(r5, g5, b5) / 31.0;
        }
        semi_px = semi && (t & 0x8000u) != 0u;
        if (!raw) {
            if (dith) {
                r5 = clamp((((r5 << 3) * r) >> 7) + dt, 0, 255) >> 3;
                g5 = clamp((((g5 << 3) * g) >> 7) + dt, 0, 255) >> 3;
                b5 = clamp((((b5 << 3) * b) >> 7) + dt, 0, 255) >> 3;
            } else {
                r5 = min(31, (r5 * r) >> 7);
                g5 = min(31, (g5 * g) >> 7);
                b5 = min(31, (b5 * b) >> 7);
            }
        }
        hi = t >> 15;
    } else {
        if (dith) {
            r = clamp(r + dt, 0, 255);
            g = clamp(g + dt, 0, 255);
            b = clamp(b + dt, 0, 255);
        }
        r5 = r >> 3;
        g5 = g >> 3;
        b5 = b >> 3;
    }
    if (u_pass == 1 && semi_px) discard;
    if (u_pass == 2 && !semi_px) discard;
    if (mset) hi = 1u;
    vec3 c = vec3(r5, g5, b5) / 31.0;
    if (u_true == 1) {
        // same maths without dropping to 5 bits per channel: smooth gradients, no banding
        if (textured) c = raw ? tc : min(tc * v_col.rgb / 128.0, vec3(1.0));
        else c = clamp(v_col.rgb / 255.0, 0.0, 1.0);
    }
    if ((f & 2048u) != 0u && !semi_px) {
        // car paint: a sharp highlight from a light above and in front, and a little sky at grazing
        // angles (Fresnel); view space: x right, y down, the camera looks along +z
        vec3 N = normalize(v_nrm);
        vec3 V = vec3(0.0, 0.0, -1.0);
        if (dot(N, V) < 0.0) N = -N;
        vec3 L = normalize(vec3(0.35, -0.85, -0.45));
        float spec = pow(max(dot(reflect(-L, N), V), 0.0), 18.0) * 0.75;
        float fres = pow(1.0 - max(dot(N, V), 0.0), 2.5) * 0.42;
        vec3 sky = mix(vec3(0.62, 0.70, 0.80), vec3(0.18, 0.18, 0.20), clamp(N.y * 0.5 + 0.5, 0.0, 1.0));
        c = clamp(c + vec3(spec) + sky * fres, 0.0, 1.0);
    }
    float a = float(hi);
    if (!semi_px) { o_col = vec4(c, a); o_fac = vec4(0.0); }
    else if (mode == 0) { o_col = vec4(c * 0.5, a); o_fac = vec4(0.5); }
    else if (mode == 3) { o_col = vec4(c * 0.25, a); o_fac = vec4(1.0); }
    else { o_col = vec4(c, a); o_fac = vec4(1.0); }  // B+F, and B-F (subtracting blend state)
}
)";

static const char* kBlitVS = R"(#version 330 core
layout(location = 0) in vec2 a_pos;
uniform vec2 u_size;
void main() { gl_Position = vec4(a_pos / u_size * 2.0 - 1.0, 0.0, 1.0); }
)";

// native VRAM -> internal resolution (each native pixel becomes an SxS block)
static const char* kBlitFS = R"(#version 330 core
uniform usampler2D u_vram;
uniform int u_scale;
out vec4 o_col;
void main() {
    ivec2 n = ivec2(gl_FragCoord.xy) / u_scale;
    uint t = texelFetch(u_vram, ivec2(n.x & 1023, n.y & 511), 0).r;
    o_col = vec4(float(t & 31u), float((t >> 5) & 31u), float((t >> 10) & 31u), 0.0) / 31.0;
    o_col.a = float(t >> 15);
}
)";

// internal-resolution picture -> output size: each output pixel is the area-weighted average of
// every internal pixel it covers (supersampling anti-aliasing; exact box filter for any ratio)
static const char* kDownFS = R"(#version 330 core
uniform sampler2D u_src;
uniform vec4 u_rect;  // source area in internal pixels: x, y, w, h
uniform vec2 u_size;  // output size
out vec4 o_col;
void main() {
    vec2 scale = u_rect.zw / u_size;
    vec2 s0 = u_rect.xy + (gl_FragCoord.xy - 0.5) * scale, s1 = s0 + scale;
    ivec2 i0 = ivec2(floor(s0)), i1 = ivec2(ceil(s1)) - 1;
    vec3 acc = vec3(0.0);
    float wsum = 0.0;
    for (int y = i0.y; y <= i1.y; y++) {
        float wy = min(float(y + 1), s1.y) - max(float(y), s0.y);
        for (int x = i0.x; x <= i1.x; x++) {
            float w = max(min(float(x + 1), s1.x) - max(float(x), s0.x), 0.0) * max(wy, 0.0);
            acc += texelFetch(u_src, ivec2(x, y), 0).rgb * w;
            wsum += w;
        }
    }
    o_col = vec4(acc / max(wsum, 1e-6), 1.0);
}
)";

static GLuint compile(GLenum type, const char* src) {
    GLuint s = f::CreateShader(type);
    f::ShaderSource(s, 1, &src, nullptr);
    f::CompileShader(s);
    GLint okc = 0;
    f::GetShaderiv(s, GL_COMPILE_STATUS, &okc);
    if (!okc) {
        char log[2048] = {};
        f::GetShaderInfoLog(s, sizeof log, nullptr, log);
        LOGE("gl: shader compile failed: %s", log);
        return 0;
    }
    return s;
}

static GLuint link(const char* vs, const char* fs, bool dual) {
    GLuint v = compile(GL_VERTEX_SHADER, vs), fr = compile(GL_FRAGMENT_SHADER, fs);
    if (!v || !fr) return 0;
    GLuint p = f::CreateProgram();
    f::AttachShader(p, v);
    f::AttachShader(p, fr);
    if (dual) {
        f::BindFragDataLocationIndexed(p, 0, 0, "o_col");
        f::BindFragDataLocationIndexed(p, 0, 1, "o_fac");
    }
    f::LinkProgram(p);
    GLint okl = 0;
    f::GetProgramiv(p, GL_LINK_STATUS, &okl);
    if (!okl) {
        char log[2048] = {};
        f::GetProgramInfoLog(p, sizeof log, nullptr, log);
        LOGE("gl: program link failed: %s", log);
        return 0;
    }
    return p;
}

// ---- batching ----------------------------------------------------------------------------------
struct GVert {
    float x, y;        // internal-resolution pixels
    uint8_t c[4];
    float u, v;
    uint32_t info[4];
    uint32_t rep[3];   // texture replacement (see the fragment shader)
    uint32_t lim;      // texels the primitive uses (texture filters stay inside)
    float nrm[3];      // car shine: surface normal (view space)
};
static_assert(sizeof(GVert) == 64, "vertex layout");
static std::vector<GVert> batch;
static int b_sx = 0, b_sy = 0, b_sw = 0, b_sh = 0;  // scissor of the batch (internal pixels)
static bool b_sub = false;                          // batch of B-F primitives (two passes)

static void set_normal_blend() {
    f::Enable(GL_BLEND);
    f::BlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
    f::BlendFuncSeparate(GL_ONE, GL_SRC1_COLOR, GL_ONE, GL_ZERO);
}

static void bind_target() {
    f::BindFramebuffer(GL_FRAMEBUFFER, fbo);
    f::Viewport(0, 0, TW, TH);
}

static uint64_t batch_gen = 0;  // bumped whenever the pending batch is drawn or dropped

Mark batch_mark() { return Mark{batch.size(), batch_gen}; }

void shift_x(const Mark& m, float dx) {
    if (m.gen != batch_gen || m.index > batch.size()) return;  // already drawn: too late
    for (size_t i = m.index; i < batch.size(); i++) batch[i].x += dx * S;
}

static void flush() {
    batch_gen++;
    if (batch.empty()) return;
    cur();
    bind_target();
    f::UseProgram(prog_draw);
    f::ActiveTexture(GL_TEXTURE1);
    f::BindTexture(GL_TEXTURE_2D, tex_atlas);
    f::ActiveTexture(GL_TEXTURE0);
    f::BindTexture(GL_TEXTURE_2D, tex_native);
    f::Uniform2f(u_draw_size, (float)TW, (float)TH);
    f::Uniform1i(u_draw_scale, S);
    f::Uniform1i(u_draw_true, truecolor ? 1 : 0);
    f::Uniform1i(u_draw_filter, tex_filter);
    f::Uniform1i(u_draw_filter_rect, tex_filter_rect ? 1 : 0);
    f::BindVertexArray(vao);
    f::BindBuffer(GL_ARRAY_BUFFER, vbo);
    f::BufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(batch.size() * sizeof(GVert)), batch.data(), GL_STREAM_DRAW);
    f::Enable(GL_SCISSOR_TEST);
    f::Scissor(b_sx, b_sy, b_sw, b_sh);
    set_normal_blend();
    if (!b_sub) {
        f::Uniform1i(u_draw_pass, 0);
        f::DrawArrays(GL_TRIANGLES, 0, (GLsizei)batch.size());
    } else {
        f::Uniform1i(u_draw_pass, 1);
        f::DrawArrays(GL_TRIANGLES, 0, (GLsizei)batch.size());
        f::BlendEquationSeparate(GL_FUNC_REVERSE_SUBTRACT, GL_FUNC_ADD);
        f::BlendFuncSeparate(GL_ONE, GL_ONE, GL_ONE, GL_ZERO);
        f::Uniform1i(u_draw_pass, 2);
        f::DrawArrays(GL_TRIANGLES, 0, (GLsizei)batch.size());
    }
    f::Disable(GL_SCISSOR_TEST);
    f::Disable(GL_BLEND);
    batch.clear();
}

// start (or continue) a batch for a primitive with this state; false if nothing can be drawn
static bool begin(const PrimState& s, const Rect* reads, int nreads) {
    if (!ok) return false;
    int sx = s.da_x1 * S, sy = s.da_y1 * S, sw = (s.da_x2 + 1 - s.da_x1) * S, shh = (s.da_y2 + 1 - s.da_y1) * S;
    if (sw <= 0 || shh <= 0) return false;
    if (s.mask_check) {
        static int warned = 0;
        if (!warned++) LOGW("gl: mask check (GP0 E6 bit 1) used; not emulated by the OpenGL renderer yet");
    }
    bool sub = s.semi && s.semi_mode == 2;
    if (!batch.empty() && (sx != b_sx || sy != b_sy || sw != b_sw || shh != b_sh || sub != b_sub)) flush();
    // the texture or CLUT changed in the software VRAM since the copy: draw what is queued
    // with the old copy, then refresh it
    bool need = false;
    for (int i = 0; i < nreads && !need; i++) need = is_stale(reads[i]);
    if (need) {
        flush();
        cur();
        sync_native();
    }
    b_sx = sx; b_sy = sy; b_sw = sw; b_sh = shh;
    b_sub = sub;
    return true;
}

// ---- texture replacement atlas: replacement images are copied into one big texture the first
// time they are drawn (rows of images, "shelves"); when it is full it starts over
static int atlas_size = 0;
static int shelf_x = 0, shelf_y = 0, shelf_h = 0;
struct AtlasPos { int x, y; };
static std::unordered_map<const void*, AtlasPos> atlas_map;

void set_texture_filter(int mode, bool rects) {
    mode = std::clamp(mode, 0, 3);
    if (mode == tex_filter && rects == tex_filter_rect) return;
    flush();  // what is queued keeps the old filter
    tex_filter = mode;
    tex_filter_rect = rects;
}

void repl_reset() {
    flush();  // queued primitives may point at the old images
    atlas_map.clear();
    shelf_x = shelf_y = shelf_h = 0;
}

static bool atlas_place(const PrimState& s, AtlasPos& out) {
    auto it = atlas_map.find(s.rep_id);
    if (it != atlas_map.end()) { out = it->second; return true; }
    int w = s.rep_px_w, h = s.rep_px_h;
    if (!tex_atlas || w <= 0 || h <= 0 || w > atlas_size || h > atlas_size || w > 65535 || h > 65535) return false;
    if (shelf_x + w > atlas_size) { shelf_x = 0; shelf_y += shelf_h; shelf_h = 0; }
    if (shelf_y + h > atlas_size) {
        repl_reset();  // full: start over (only images still in use come back)
        LOGI("gl: replacement atlas full, starting over");
    }
    out = AtlasPos{shelf_x, shelf_y};
    shelf_x += w;
    shelf_h = std::max(shelf_h, h);
    cur();
    f::ActiveTexture(GL_TEXTURE1);
    f::BindTexture(GL_TEXTURE_2D, tex_atlas);
    f::PixelStorei(GL_UNPACK_ALIGNMENT, 4);
    f::PixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    f::TexSubImage2D(GL_TEXTURE_2D, 0, out.x, out.y, w, h, GL_RGBA, GL_UNSIGNED_BYTE, s.rep_rgba);
    f::ActiveTexture(GL_TEXTURE0);
    atlas_map[s.rep_id] = out;
    LOGI("gl: replacement image %dx%d for page texels %d,%d %dx%d at atlas %d,%d", w, h, s.rep_u0, s.rep_v0, s.rep_tw,
         s.rep_th, out.x, out.y);
    return true;
}

static void rep_of(const PrimState& s, uint32_t info[4], uint32_t rep[3]) {
    rep[0] = rep[1] = rep[2] = 0;
    if (!s.textured || !s.rep_id || s.rep_tw <= 0 || s.rep_th <= 0 || s.rep_tw > 256 || s.rep_th > 256) return;
    AtlasPos a;
    if (!atlas_place(s, a)) return;
    rep[0] = (uint32_t)a.x | ((uint32_t)a.y << 16);
    rep[1] = (uint32_t)s.rep_px_w | ((uint32_t)s.rep_px_h << 16);
    rep[2] = (uint32_t)(s.rep_u0 & 255) | ((uint32_t)(s.rep_v0 & 255) << 8) | ((uint32_t)(s.rep_tw - 1) << 16) |
             ((uint32_t)(s.rep_th - 1) << 24);
    info[3] |= 1024;
}

static void info_of(const PrimState& s, bool is_rect, uint32_t out[4]) {
    out[0] = (uint32_t)s.clut_x | ((uint32_t)s.clut_y << 16);
    out[1] = (uint32_t)s.tp_x | ((uint32_t)s.tp_y << 16);
    out[2] = (uint32_t)s.tw_mask_x | ((uint32_t)s.tw_mask_y << 5) | ((uint32_t)s.tw_off_x << 10) |
             ((uint32_t)s.tw_off_y << 15);
    uint32_t fl = 0;
    if (s.textured) fl |= 1;
    if (s.raw) fl |= 2;
    if (s.semi) fl |= 4;
    fl |= (uint32_t)(s.semi_mode & 3) << 3;
    if (s.dither) fl |= 32;
    if (s.mask_set) fl |= 64;
    if (is_rect) fl |= 128;
    fl |= (uint32_t)(s.tp_depth & 3) << 8;
    out[3] = fl;
}

static const uint32_t no_rep[3] = {0, 0, 0};
static uint32_t uv_lim(int u0, int v0, int u1, int v1) {
    u0 = std::clamp(u0, 0, 255); v0 = std::clamp(v0, 0, 255);
    u1 = std::clamp(u1, u0, 255); v1 = std::clamp(v1, v0, 255);
    return (uint32_t)u0 | ((uint32_t)v0 << 8) | ((uint32_t)u1 << 16) | ((uint32_t)v1 << 24);
}
static GVert gv(float x, float y, int r, int g, int b, float u, float v, const uint32_t info[4],
                const uint32_t rep[3] = no_rep, uint32_t lim = 0xFFFF0000u) {
    GVert o;
    o.lim = lim;
    o.nrm[0] = o.nrm[1] = o.nrm[2] = 0;
    memcpy(o.rep, rep, sizeof o.rep);
    o.x = x;
    o.y = y;
    o.c[0] = (uint8_t)r; o.c[1] = (uint8_t)g; o.c[2] = (uint8_t)b; o.c[3] = 0;
    o.u = u;
    o.v = v;
    memcpy(o.info, info, sizeof o.info);
    return o;
}

void triangle(const PrimState& s, const Vtx v[3], const Rect* reads, int nreads) {
    uint32_t info[4], rep[3];
    info_of(s, false, info);
    rep_of(s, info, rep);  // (placing a new image may draw the pending batch first)
    if (!begin(s, reads, nreads)) return;
    uint32_t lim = uv_lim(std::min({v[0].u, v[1].u, v[2].u}), std::min({v[0].v, v[1].v, v[2].v}),
                          std::max({v[0].u, v[1].u, v[2].u}), std::max({v[0].v, v[1].v, v[2].v}));
    // car shine: face normal from the view-space positions (all three must be known)
    float nrm[3] = {0, 0, 0};
    if (s.shine && v[0].vz > 0 && v[1].vz > 0 && v[2].vz > 0) {
        float ax = v[1].vx - v[0].vx, ay = v[1].vy - v[0].vy, az = v[1].vz - v[0].vz;
        float bx = v[2].vx - v[0].vx, by = v[2].vy - v[0].vy, bz = v[2].vz - v[0].vz;
        float nx = ay * bz - az * by, ny = az * bx - ax * bz, nz = ax * by - ay * bx;
        float len = std::sqrt(nx * nx + ny * ny + nz * nz);
        if (len > 1e-6f) {
            nrm[0] = nx / len; nrm[1] = ny / len; nrm[2] = nz / len;
            info[3] |= 2048;
        }
    }
    for (int i = 0; i < 3; i++) {
        batch.push_back(
            gv(v[i].x * S, v[i].y * S, v[i].r, v[i].g, v[i].b, (float)v[i].u, (float)v[i].v, info, rep, lim));
        memcpy(batch.back().nrm, nrm, sizeof nrm);
    }
}

void rect(const PrimState& s, float x, float y, float w, float h, int r, int g, int b, int u0, int v0, int tw, int th,
          const Rect* reads, int nreads) {
    if (w <= 0 || h <= 0) return;
    uint32_t info[4], rep[3];
    info_of(s, true, info);
    rep_of(s, info, rep);  // (placing a new image may draw the pending batch first)
    if (!begin(s, reads, nreads)) return;
    float X0 = x * S, Y0 = y * S, X1 = (x + w) * S, Y1 = (y + h) * S;
    float U0 = (float)u0, V0 = (float)v0, U1 = (float)(u0 + tw), V1 = (float)(v0 + th);
    uint32_t lim = uv_lim(u0, v0, u0 + tw - 1, v0 + th - 1);
    GVert a = gv(X0, Y0, r, g, b, U0, V0, info, rep, lim), bb = gv(X1, Y0, r, g, b, U1, V0, info, rep, lim);
    GVert c = gv(X0, Y1, r, g, b, U0, V1, info, rep, lim), d = gv(X1, Y1, r, g, b, U1, V1, info, rep, lim);
    batch.push_back(a); batch.push_back(bb); batch.push_back(c);
    batch.push_back(bb); batch.push_back(d); batch.push_back(c);
}

void line(const PrimState& s, const Vtx& a, const Vtx& b) {
    if (!begin(s, nullptr, 0)) return;
    uint32_t info[4];
    info_of(s, false, info);
    // one native pixel wide, covering the end points' pixels
    float ax = ((float)a.x + 0.5f) * S - 0.5f, ay = ((float)a.y + 0.5f) * S - 0.5f;
    float bx = ((float)b.x + 0.5f) * S - 0.5f, by = ((float)b.y + 0.5f) * S - 0.5f;
    float dx = bx - ax, dy = by - ay;
    float len = std::sqrt(dx * dx + dy * dy);
    float h = 0.5f * S;
    float ux, uy;
    if (len < 1e-3f) { ux = 1; uy = 0; } else { ux = dx / len; uy = dy / len; }
    // square pen: extend along the line and to both sides by half a native pixel
    float ex = ux * h, ey = uy * h, nx = -uy * h, ny = ux * h;
    GVert p0 = gv(ax - ex + nx, ay - ey + ny, a.r, a.g, a.b, 0, 0, info);
    GVert p1 = gv(ax - ex - nx, ay - ey - ny, a.r, a.g, a.b, 0, 0, info);
    GVert p2 = gv(bx + ex + nx, by + ey + ny, b.r, b.g, b.b, 0, 0, info);
    GVert p3 = gv(bx + ex - nx, by + ey - ny, b.r, b.g, b.b, 0, 0, info);
    batch.push_back(p0); batch.push_back(p1); batch.push_back(p2);
    batch.push_back(p1); batch.push_back(p3); batch.push_back(p2);
}

// split a native rectangle that wraps around VRAM into up to four pieces
template <class F>
static void split_wrap(int x, int y, int w, int h, F&& fn) {
    w = std::min(w, 1024);
    h = std::min(h, 512);
    x &= 1023;
    y &= 511;
    int w0 = std::min(w, 1024 - x), h0 = std::min(h, 512 - y);
    fn(x, y, w0, h0);
    if (w > w0) fn(0, y, w - w0, h0);
    if (h > h0) fn(x, 0, w0, h - h0);
    if (w > w0 && h > h0) fn(0, 0, w - w0, h - h0);
}

void fill(int x, int y, int w, int h, uint16_t col) {
    if (!ok || w <= 0 || h <= 0) return;
    flush();
    cur();
    bind_target();
    f::ClearColor((col & 31) / 31.0f, ((col >> 5) & 31) / 31.0f, ((col >> 10) & 31) / 31.0f, (col >> 15) ? 1.0f : 0.0f);
    f::Enable(GL_SCISSOR_TEST);
    split_wrap(x, y, w, h, [](int px, int py, int pw, int ph) {
        f::Scissor(px * S, py * S, pw * S, ph * S);
        f::Clear(GL_COLOR_BUFFER_BIT);
    });
    f::Disable(GL_SCISSOR_TEST);
}

// fill at a fractional native x / width (menus in widescreen: boxes kept in shape); no wrapping
void fill_span(float x, int y, float w, int h, uint16_t col) {
    if (!ok || w <= 0 || h <= 0) return;
    flush();
    cur();
    bind_target();
    f::ClearColor((col & 31) / 31.0f, ((col >> 5) & 31) / 31.0f, ((col >> 10) & 31) / 31.0f, (col >> 15) ? 1.0f : 0.0f);
    f::Enable(GL_SCISSOR_TEST);
    int X0 = std::max(0, (int)std::lround(x * S)), X1 = std::min(TW, (int)std::lround((x + w) * S));
    int Y0 = (y & 511) * S, H = std::min(h * S, TH - Y0);
    if (X1 > X0 && H > 0) {
        f::Scissor(X0, Y0, X1 - X0, H);
        f::Clear(GL_COLOR_BUFFER_BIT);
    }
    f::Disable(GL_SCISSOR_TEST);
}

void copy(int sx, int sy, int dx, int dy, int w, int h) {
    if (!ok || w <= 0 || h <= 0) return;
    flush();
    cur();
    // through a scratch texture: source and destination may overlap
    w = std::min({w, 1024 - sx, 1024 - dx});
    h = std::min({h, 512 - sy, 512 - dy});
    if (w <= 0 || h <= 0) return;
    f::BindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
    f::BindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo_temp);
    f::BlitFramebuffer(sx * S, sy * S, (sx + w) * S, (sy + h) * S, 0, 0, w * S, h * S, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    f::BindFramebuffer(GL_READ_FRAMEBUFFER, fbo_temp);
    f::BindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo);
    f::BlitFramebuffer(0, 0, w * S, h * S, dx * S, dy * S, (dx + w) * S, (dy + h) * S, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    f::BindFramebuffer(GL_FRAMEBUFFER, fbo);
}

// redraw native area(s) from the native copy
static void blit_native(int x, int y, int w, int h) {
    bind_target();
    f::UseProgram(prog_blit);
    f::ActiveTexture(GL_TEXTURE0);
    f::BindTexture(GL_TEXTURE_2D, tex_native);
    f::Uniform2f(u_blit_size, (float)TW, (float)TH);
    f::Uniform1i(u_blit_scale, S);
    f::BindVertexArray(vao);
    f::BindBuffer(GL_ARRAY_BUFFER, vbo);
    std::vector<GVert> q;
    uint32_t info[4] = {};
    split_wrap(x, y, w, h, [&](int px, int py, int pw, int ph) {
        float X0 = (float)(px * S), Y0 = (float)(py * S), X1 = (float)((px + pw) * S), Y1 = (float)((py + ph) * S);
        GVert a = gv(X0, Y0, 0, 0, 0, 0, 0, info), b = gv(X1, Y0, 0, 0, 0, 0, 0, info);
        GVert c = gv(X0, Y1, 0, 0, 0, 0, 0, info), d = gv(X1, Y1, 0, 0, 0, 0, 0, info);
        q.push_back(a); q.push_back(b); q.push_back(c);
        q.push_back(b); q.push_back(d); q.push_back(c);
    });
    f::BufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(q.size() * sizeof(GVert)), q.data(), GL_STREAM_DRAW);
    f::Disable(GL_BLEND);
    f::DrawArrays(GL_TRIANGLES, 0, (GLsizei)q.size());
}

void upload(int x, int y, int w, int h) {
    if (!ok || w <= 0 || h <= 0) return;
    flush();
    cur();
    mark_native(Rect{x, y, x + w, y + h});
    sync_native();
    blit_native(x, y, w, h);
}

void resync() {
    if (!ok) return;
    batch.clear();
    cur();
    memset(stale, 0xFF, sizeof stale);
    any_stale = true;
    sync_native();
    blit_native(0, 0, 1024, 512);
}

void read_display(uint32_t* dst, int pitch_px, int x, int y, int w, int h) {
    int W = w * S, H = h * S;
    if (!ok) {
        for (int r = 0; r < H; r++) memset(dst + (size_t)r * pitch_px, 0, (size_t)W * 4);
        return;
    }
    flush();
    cur();
    f::BindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
    f::PixelStorei(GL_PACK_ALIGNMENT, 4);
    f::PixelStorei(GL_PACK_ROW_LENGTH, pitch_px);
    int X = (x & 1023) * S, Y = (y & 511) * S;
    int cw = std::min(W, TW - X), ch = std::min(H, TH - Y);
    f::ReadPixels(X, Y, cw, ch, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, dst);
    f::PixelStorei(GL_PACK_ROW_LENGTH, 0);
    // a display area running past the bottom of VRAM continues at its top
    if (ch < H) {
        f::PixelStorei(GL_PACK_ROW_LENGTH, pitch_px);
        f::ReadPixels(X, 0, cw, H - ch, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, dst + (size_t)ch * pitch_px);
        f::PixelStorei(GL_PACK_ROW_LENGTH, 0);
    }
    f::BindFramebuffer(GL_FRAMEBUFFER, fbo);
}

static GLuint make_tex(GLint ifmt, int w, int h, GLenum fmt, GLenum type);

void set_truecolor(bool on) {
    if (on == truecolor) return;
    flush();  // what is queued keeps the mode it was drawn with
    truecolor = on;
}

void read_display_scaled(uint32_t* dst, int pitch_px, int x, int y, int w, int h, int ow, int oh) {
    if (!ok || ow <= 0 || oh <= 0) return;
    if (ow == w * S && oh == h * S) {  // no reduction needed
        read_display(dst, pitch_px, x, y, w, h);
        return;
    }
    flush();
    cur();
    if (ow != out_w || oh != out_h || !tex_out) {
        if (tex_out) { f::DeleteTextures(1, &tex_out); f::DeleteFramebuffers(1, &fbo_out); }
        tex_out = make_tex(GL_RGBA8, ow, oh, GL_RGBA, GL_UNSIGNED_BYTE);
        f::GenFramebuffers(1, &fbo_out);
        f::BindFramebuffer(GL_FRAMEBUFFER, fbo_out);
        f::FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex_out, 0);
        out_w = ow;
        out_h = oh;
    }
    // source: the displayed area, clipped to VRAM
    int X = (x & 1023) * S, Y = (y & 511) * S;
    int sw = std::min(w * S, TW - X), sh = std::min(h * S, TH - Y);
    f::BindFramebuffer(GL_FRAMEBUFFER, fbo_out);
    f::Viewport(0, 0, ow, oh);
    f::Disable(GL_BLEND);
    f::Disable(GL_SCISSOR_TEST);
    f::UseProgram(prog_down);
    f::ActiveTexture(GL_TEXTURE0);
    f::BindTexture(GL_TEXTURE_2D, tex_target);
    f::Uniform4f(u_down_rect, (float)X, (float)Y, (float)sw, (float)sh);
    f::Uniform2f(u_down_size, (float)ow, (float)oh);
    // full-screen quad (the blit vertex shader maps 0..size to the viewport)
    GVert q[6];
    uint32_t info[4] = {};
    float W = (float)ow, H = (float)oh;
    q[0] = gv(0, 0, 0, 0, 0, 0, 0, info); q[1] = gv(W, 0, 0, 0, 0, 0, 0, info); q[2] = gv(0, H, 0, 0, 0, 0, 0, info);
    q[3] = q[1]; q[4] = gv(W, H, 0, 0, 0, 0, 0, info); q[5] = q[2];
    f::BindVertexArray(vao);
    f::BindBuffer(GL_ARRAY_BUFFER, vbo);
    f::BufferData(GL_ARRAY_BUFFER, sizeof q, q, GL_STREAM_DRAW);
    f::DrawArrays(GL_TRIANGLES, 0, 6);
    f::BindFramebuffer(GL_READ_FRAMEBUFFER, fbo_out);
    f::PixelStorei(GL_PACK_ALIGNMENT, 4);
    f::PixelStorei(GL_PACK_ROW_LENGTH, pitch_px);
    f::ReadPixels(0, 0, ow, oh, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, dst);
    f::PixelStorei(GL_PACK_ROW_LENGTH, 0);
    f::BindFramebuffer(GL_FRAMEBUFFER, fbo);
}

// ---- setup ---------------------------------------------------------------------------------------
static GLuint make_tex(GLint ifmt, int w, int h, GLenum fmt, GLenum type) {
    GLuint t;
    f::GenTextures(1, &t);
    f::BindTexture(GL_TEXTURE_2D, t);
    f::TexImage2D(GL_TEXTURE_2D, 0, ifmt, w, h, 0, fmt, type, nullptr);
    f::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    f::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    f::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    f::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return t;
}

static bool make_targets() {
    if (fbo) { f::DeleteFramebuffers(1, &fbo); f::DeleteFramebuffers(1, &fbo_temp); }
    if (tex_target) { f::DeleteTextures(1, &tex_target); f::DeleteTextures(1, &tex_temp); }
    TW = 1024 * S;
    TH = 512 * S;
    while (f::GetError() != GL_NO_ERROR) {}
    tex_target = make_tex(GL_RGBA8, TW, TH, GL_RGBA, GL_UNSIGNED_BYTE);
    tex_temp = make_tex(GL_RGBA8, TW, TH, GL_RGBA, GL_UNSIGNED_BYTE);
    if (GLenum e = f::GetError(); e != GL_NO_ERROR) {  // e.g. out of video memory
        LOGW("gl: cannot allocate a %dx%d target (error 0x%x)", TW, TH, e);
        return false;
    }
    f::GenFramebuffers(1, &fbo);
    f::BindFramebuffer(GL_FRAMEBUFFER, fbo);
    f::FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex_target, 0);
    if (f::CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        LOGE("gl: framebuffer %dx%d incomplete", TW, TH);
        return false;
    }
    f::GenFramebuffers(1, &fbo_temp);
    f::BindFramebuffer(GL_FRAMEBUFFER, fbo_temp);
    f::FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex_temp, 0);
    f::BindFramebuffer(GL_FRAMEBUFFER, fbo);
    return true;
}

bool ready() { return ok; }
int scale() { return S; }

// largest internal scale: 18x (8K, 4320 lines) and what the GPU's texture size allows
int max_scale() {
    int m = 18;
    if (ok) {
        GLint mt = 0;
        cur();
        f::GetIntegerv(GL_MAX_TEXTURE_SIZE, &mt);
        if (mt > 0) m = std::min(m, (int)(mt / 1024));
    }
    return std::max(m, 1);
}

void set_scale(int s) {
    s = std::clamp(s, 1, max_scale());
    if (ok && s == S) return;
    S = s;
    if (!ok) return;
    batch.clear();
    cur();
    // not enough video memory: take the largest scale that fits
    while (!make_targets()) {
        if (S == 1) { ok = false; return; }
        S = S > 8 ? 8 : S - 1;
        LOGW("gl: trying %dx", S);
    }
    LOGI("gl: internal resolution %dx (%dx%d VRAM target)", S, TW, TH);
    resync();
}

bool init() {
    if (ok) return true;
    if (win) return false;  // an earlier attempt failed
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 0);
    win = SDL_CreateWindow("gt-gl", 0, 0, 16, 16, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    if (!win) { LOGE("gl: cannot create window: %s", SDL_GetError()); return false; }
    ctx = SDL_GL_CreateContext(win);
    // the attributes are global in SDL: put the defaults back, or an OpenGL presentation renderer
    // created later (F1 menu, PRESENT) would get a single-buffered core context (flicker)
    SDL_GL_ResetAttributes();
    if (!ctx) { LOGE("gl: cannot create an OpenGL 3.3 context: %s", SDL_GetError()); return false; }
    SDL_GL_MakeCurrent(win, ctx);
    bool all = true;
#define X(ret, name, args)                                                     \
    f::name = (f::T_##name)SDL_GL_GetProcAddress("gl" #name);                  \
    if (!f::name) { LOGE("gl: missing function gl%s", #name); all = false; }
    GL_FUNCS(X)
#undef X
    if (!all) return false;
    LOGI("gl: %s / %s / OpenGL %s", (const char*)f::GetString(GL_VENDOR), (const char*)f::GetString(GL_RENDERER),
         (const char*)f::GetString(GL_VERSION));
    prog_draw = link(kDrawVS, kDrawFS, true);
    prog_blit = link(kBlitVS, kBlitFS, false);
    prog_down = link(kBlitVS, kDownFS, false);
    if (!prog_draw || !prog_blit || !prog_down) return false;
    f::UseProgram(prog_down);
    f::Uniform1i(f::GetUniformLocation(prog_down, "u_src"), 0);
    u_down_size = f::GetUniformLocation(prog_down, "u_size");
    u_down_rect = f::GetUniformLocation(prog_down, "u_rect");
    f::UseProgram(prog_draw);
    f::Uniform1i(f::GetUniformLocation(prog_draw, "u_vram"), 0);
    f::Uniform1i(f::GetUniformLocation(prog_draw, "u_atlas"), 1);
    u_draw_size = f::GetUniformLocation(prog_draw, "u_size");
    u_draw_scale = f::GetUniformLocation(prog_draw, "u_scale");
    u_draw_pass = f::GetUniformLocation(prog_draw, "u_pass");
    u_draw_true = f::GetUniformLocation(prog_draw, "u_true");
    u_draw_filter = f::GetUniformLocation(prog_draw, "u_filter");
    u_draw_filter_rect = f::GetUniformLocation(prog_draw, "u_filter_rect");
    f::UseProgram(prog_blit);
    f::Uniform1i(f::GetUniformLocation(prog_blit, "u_vram"), 0);
    u_blit_size = f::GetUniformLocation(prog_blit, "u_size");
    u_blit_scale = f::GetUniformLocation(prog_blit, "u_scale");

    tex_native = make_tex(GL_R16UI, 1024, 512, GL_RED_INTEGER, GL_UNSIGNED_SHORT);
    {
        GLint mt = 0;
        f::GetIntegerv(GL_MAX_TEXTURE_SIZE, &mt);
        // 8192 holds 64 images of 1024x1024 (4x a 256x256 page): a screen uses many at once, and
        // an atlas that keeps filling up re-uploads them every frame. 4096 if 8192 is refused.
        f::GetError();
        for (int want : {8192, 4096}) {
            atlas_size = std::min(want, (int)mt);
            tex_atlas = make_tex(GL_RGBA8, atlas_size, atlas_size, GL_RGBA, GL_UNSIGNED_BYTE);
            if (f::GetError() == GL_NO_ERROR) break;
            f::DeleteTextures(1, &tex_atlas);
            tex_atlas = 0;
        }
        LOGI("gl: replacement atlas %dx%d", atlas_size, atlas_size);
    }
    if (!make_targets()) return false;

    f::GenVertexArrays(1, &vao);
    f::BindVertexArray(vao);
    f::GenBuffers(1, &vbo);
    f::BindBuffer(GL_ARRAY_BUFFER, vbo);
    f::EnableVertexAttribArray(0);
    f::VertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(GVert), (void*)offsetof(GVert, x));
    f::EnableVertexAttribArray(1);
    f::VertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_FALSE, sizeof(GVert), (void*)offsetof(GVert, c));
    f::EnableVertexAttribArray(2);
    f::VertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(GVert), (void*)offsetof(GVert, u));
    f::EnableVertexAttribArray(3);
    f::VertexAttribIPointer(3, 4, GL_UNSIGNED_INT, sizeof(GVert), (void*)offsetof(GVert, info));
    f::EnableVertexAttribArray(4);
    f::VertexAttribIPointer(4, 3, GL_UNSIGNED_INT, sizeof(GVert), (void*)offsetof(GVert, rep));
    f::EnableVertexAttribArray(5);
    f::VertexAttribIPointer(5, 1, GL_UNSIGNED_INT, sizeof(GVert), (void*)offsetof(GVert, lim));
    f::EnableVertexAttribArray(6);
    f::VertexAttribPointer(6, 3, GL_FLOAT, GL_FALSE, sizeof(GVert), (void*)offsetof(GVert, nrm));
    GLenum e = f::GetError();
    if (e != GL_NO_ERROR) { LOGE("gl: setup error 0x%x", e); return false; }
    ok = true;
    LOGI("gl: renderer ready (%dx internal resolution)", S);
    return true;
}

}  // namespace psx::gl

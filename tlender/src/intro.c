#include "intro.h"

#if !defined(_WIN32) && !defined(__ANDROID__)
void intro_start(void) {}
bool intro_formed(void) { return true; }
void intro_shutdown(void) {}
void intro_skip(void) {}
#else

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dwmapi.h>
#undef small // rpcndr.h
#else
// Tlender Mobile: the same drawing, shown by a full-screen window of the activity over the app (TlenderActivity.introShow)
#include <time.h>
#include "tl_android.h"
typedef int LONG;
#define InterlockedExchange(p, v) __atomic_exchange_n((p), (v), __ATOMIC_SEQ_CST)
#endif

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "appstate.h"
#include "branding.h"
#include "i18n.h"
#include "image.h"
#include "platform.h"
#include "prefs.h"

#ifdef _WIN32
#pragma comment(lib, "dwmapi.lib")
#endif

// The mark cut out of the user's art (data/branding/logo.png, made by "tlender_tests branding"), 640 x 640. Every
// position below is in its pixels ("L units": y down), measured on it.
static const unsigned char k_logo_png[] = {
#include "logo.png.inc"
};
#define LS 640.0f

#define PI_F 3.14159265f
// The stages (s), each with time to be read and its name under the mark:
//   simulation  0.0 - 1.45  particles spiral in and land as the vertices
//   modeling    1.2 - 2.3   edges join them, the wireframe turns to the front
//   texturing   1.9 - 4.0   clay rises, then the brush paints the T in strokes: the color shows where it passes
//   animation   3.5 - 4.8   the ring drawn along its path with keyframes and a timeline playhead
//   it closes   4.8         a burst, a shine and the glow; held until T_FORM, then the fade
#define T_FORM 5.45f // the mark has formed (and held a moment)
#define T_FADE 0.45f // the fade-out once the program is ready
#define T_CLAY 1.85f  // the clay starts rising
#define T_PAINT 2.30f // the brush starts its strokes
#define D_PAINT 1.70f // the strokes
#define T_RING 3.65f  // the ring starts (the brush finishing the stem)
#define D_RING 1.15f
#define T_CLOSE (T_RING + D_RING)

typedef struct V2 {
    float x, y;
} V2;

static V2 v2(float x, float y) { return (V2){ x, y }; }
static float clampf(float v, float a, float b) { return v < a ? a : v > b ? b : v; }
static float sat(float v) { return clampf(v, 0, 1); }
static float smooth(float a, float b, float v) {
    float t = sat((v - a) / (b - a));
    return t * t * (3 - 2 * t);
}
static float ease_out(float t) {
    t = sat(t);
    float u = 1 - t;
    return 1 - u * u * u;
}
static float ease_inout(float t) {
    t = sat(t);
    return t < 0.5f ? 4 * t * t * t : 1 - powf(-2 * t + 2, 3) / 2;
}
static uint32_t hash32(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352dU;
    x ^= x >> 15;
    x *= 0x846ca68bU;
    x ^= x >> 16;
    return x;
}
static float rnd(uint32_t* s) {
    *s = hash32(*s + 0x9e3779b9U);
    return (float)(*s >> 8) / 16777216.0f;
}

// --- The ring: a tilted ellipse around the T, drawn from its tail (back, left of the stem) round the front to its tip
//     (top right). s in 0..1 along it.
static const V2 k_ring_c = { 320, 297 };
static const V2 k_ring_u = { 0.9686f, -0.2487f }; // the long axis (rising to the right)
static const V2 k_ring_n = { 0.2487f, 0.9686f };  // the short one, down (the front)
#define RING_A 290.0f
#define RING_B 80.0f
#define RING_T0 250.0f
#define RING_SWEEP 292.0f

static V2 ring_point(float s) {
    float th = (RING_T0 - RING_SWEEP * s) * PI_F / 180.0f;
    float ca = cosf(th) * RING_A, sb = sinf(th) * RING_B;
    return v2(k_ring_c.x + k_ring_u.x * ca + k_ring_n.x * sb, k_ring_c.y + k_ring_u.y * ca + k_ring_n.y * sb);
}
static V2 ring_normal(float s) { // pointing out of the ellipse
    V2 a = ring_point(s - 0.002f), b = ring_point(s + 0.002f);
    float tx = b.x - a.x, ty = b.y - a.y, l = sqrtf(tx * tx + ty * ty) + 1e-6f;
    // the path goes clockwise on screen (y down): out is to the left of the motion
    return v2(ty / l, -tx / l);
}
static float ring_half(float s) { return 1.5f + 19.0f * powf(sat(sinf(PI_F * sat(s))), 0.75f) * (1 - 0.3f * s); }

// Where a point of the mark is along the ring (0..1), from its angle on the ellipse
static float ring_s_of(float x, float y, float* r_out) {
    float dx = x - k_ring_c.x, dy = y - k_ring_c.y;
    float qx = (dx * k_ring_u.x + dy * k_ring_u.y) / RING_A, qy = (dx * k_ring_n.x + dy * k_ring_n.y) / RING_B;
    *r_out = sqrtf(qx * qx + qy * qy);
    float t = atan2f(qy, qx) * 180.0f / PI_F; // (-180, 180]
    if (t <= -110) t += 360;
    else if (t < -42) t = t > -76 ? -42.0f : 250.0f; // the back, hidden behind the T: the nearer end
    return sat((RING_T0 - t) / RING_SWEEP);
}

// --- The T
static const V2 k_tpoly[] = { { 117, 104 }, { 562, 104 }, { 491, 178 }, { 368, 178 }, { 368, 452 },
                              { 252, 540 }, { 252, 178 }, { 38, 178 } };
#define TPOLY_N 8

static bool in_t(float x, float y) {
    bool in = false;
    for (int i = 0, j = TPOLY_N - 1; i < TPOLY_N; j = i++) {
        V2 a = k_tpoly[i], b = k_tpoly[j];
        if ((a.y > y) != (b.y > y) && x < (b.x - a.x) * (y - a.y) / (b.y - a.y) + a.x) in = !in;
    }
    return in;
}
static float seg_dist(V2 p, V2 a, V2 b) {
    float vx = b.x - a.x, vy = b.y - a.y, wx = p.x - a.x, wy = p.y - a.y;
    float t = sat((wx * vx + wy * vy) / (vx * vx + vy * vy + 1e-9f));
    float dx = wx - vx * t, dy = wy - vy * t;
    return sqrtf(dx * dx + dy * dy);
}
static float t_dist(float x, float y) {
    float d = 1e9f;
    for (int i = 0, j = TPOLY_N - 1; i < TPOLY_N; j = i++) {
        float e = seg_dist(v2(x, y), k_tpoly[j], k_tpoly[i]);
        if (e < d) d = e;
    }
    return d;
}

// The shine runs along this diagonal (0 at the top left of the T, 1 at the bottom right)
static float wipe_of(float x, float y) { return ((x - 30) * 0.75f + (y - 100) * 0.66f) / 740.4f; }

// --- The brush's strokes: across the bar, then down the stem in a zigzag. Its footprint (BRUSH_R, the circle drawn,
//     like Blender's brush cursor) paints the T where it passes; each stroke eases in and out like a hand.
#define BRUSH_R 48.0f
static const V2 k_brush[] = { { 55, 143 },  { 540, 131 }, { 352, 212 }, { 268, 258 }, { 352, 304 }, { 268, 350 },
                              { 352, 396 }, { 268, 442 }, { 345, 470 }, { 270, 515 } };
#define BRUSH_N ((int)(sizeof k_brush / sizeof k_brush[0]))

static float brush_seg_len(int k) {
    float dx = k_brush[k + 1].x - k_brush[k].x, dy = k_brush[k + 1].y - k_brush[k].y;
    return sqrtf(dx * dx + dy * dy);
}
// How far along the path (L units) the brush is at u in 0..1 of the painting; each stroke gets a time by its length
static float brush_along(float u) {
    float wsum = 0, w[BRUSH_N];
    for (int k = 0; k + 1 < BRUSH_N; k++) wsum += w[k] = powf(brush_seg_len(k), 0.8f);
    float at = sat(u) * wsum, s = 0;
    for (int k = 0; k + 1 < BRUSH_N; k++) {
        float len = brush_seg_len(k);
        if (at <= w[k] || k + 2 == BRUSH_N) {
            float v = sat(at / w[k]);
            return s + len * (0.35f * v + 0.65f * ease_inout(v));
        }
        at -= w[k], s += len;
    }
    return s;
}
static V2 brush_point(float s) {
    for (int k = 0; k + 1 < BRUSH_N; k++) {
        float len = brush_seg_len(k);
        if (s <= len || k + 2 == BRUSH_N) {
            float f = sat(s / len);
            return v2(k_brush[k].x + (k_brush[k + 1].x - k_brush[k].x) * f, k_brush[k].y + (k_brush[k + 1].y - k_brush[k].y) * f);
        }
        s -= len;
    }
    return k_brush[BRUSH_N - 1];
}

// --- The wireframe: polylines on the T (its outline and a few edge loops, like a modeled mesh) and on the ring
#define MAX_VERTS 256
#define MAX_EDGES 512
typedef struct Wire {
    V2 vert[MAX_VERTS];
    float arrive[MAX_VERTS]; // when the particles reach it
    float ring_s[MAX_VERTS]; // -1 on the T
    float col[MAX_VERTS][3];
    int nv;
    int edge[MAX_EDGES][2];
    int ne;
} Wire;

static int wire_vert(Wire* w, V2 p, float ring_s) {
    for (int i = 0; i < w->nv; i++)
        if (fabsf(w->vert[i].x - p.x) < 1.5f && fabsf(w->vert[i].y - p.y) < 1.5f) return i;
    if (w->nv >= MAX_VERTS) return w->nv - 1;
    w->vert[w->nv] = p;
    w->ring_s[w->nv] = ring_s;
    return w->nv++;
}
static void wire_poly(Wire* w, const V2* p, int n, float ring_s) {
    int prev = wire_vert(w, p[0], ring_s);
    for (int i = 1; i < n; i++) {
        int v = wire_vert(w, p[i], ring_s);
        if (w->ne < MAX_EDGES && v != prev) {
            w->edge[w->ne][0] = prev;
            w->edge[w->ne][1] = v;
            w->ne++;
        }
        prev = v;
    }
}

static void build_wire(Wire* w) {
    memset(w, 0, sizeof *w);
#define POLY(...)                                                                                                       \
    do {                                                                                                                \
        V2 p_[] = { __VA_ARGS__ };                                                                                      \
        wire_poly(w, p_, (int)(sizeof p_ / sizeof p_[0]), -1);                                                          \
    } while (0)
    POLY({ 117, 104 }, { 200, 104 }, { 290, 104 }, { 433, 104 });
    POLY({ 465, 104 }, { 515, 104 }, { 562, 104 });
    POLY({ 117, 104 }, { 77, 141 }, { 38, 178 });
    POLY({ 562, 104 }, { 526, 141 }, { 491, 178 });
    POLY({ 38, 178 }, { 126, 178 }, { 216, 178 }, { 252, 178 });
    POLY({ 252, 178 }, { 310, 178 }, { 368, 178 });
    POLY({ 368, 178 }, { 441, 178 }, { 491, 178 });
    POLY({ 200, 104 }, { 163, 141 }, { 126, 178 });
    POLY({ 290, 104 }, { 253, 141 }, { 216, 178 });
    POLY({ 515, 104 }, { 478, 141 }, { 441, 178 });
    POLY({ 77, 141 }, { 163, 141 }, { 253, 141 }, { 392, 141 });
    POLY({ 418, 141 }, { 478, 141 }, { 526, 141 });
    POLY({ 433, 104 }, { 392, 141 }, { 336, 206 });
    POLY({ 465, 104 }, { 418, 141 }, { 336, 206 });
    POLY({ 252, 178 }, { 252, 240 }, { 252, 300 }, { 252, 360 }, { 252, 420 }, { 252, 540 });
    POLY({ 368, 178 }, { 368, 240 }, { 368, 300 }, { 368, 360 }, { 368, 420 }, { 368, 452 });
    POLY({ 368, 452 }, { 310, 496 }, { 252, 540 });
    POLY({ 310, 178 }, { 310, 240 }, { 310, 300 }, { 310, 360 }, { 310, 420 }, { 310, 496 });
    for (int y = 240; y <= 420; y += 60) POLY({ 252, (float)y }, { 310, (float)y }, { 368, (float)y });
#undef POLY
    int t_verts = w->nv;
    // the ring: its two sides and rungs, 24 stations
    enum { ST = 24 };
    int outer[ST + 1], inner[ST + 1];
    for (int i = 0; i <= ST; i++) {
        float s = (float)i / ST, h = ring_half(s);
        V2 c = ring_point(s), n = ring_normal(s);
        outer[i] = wire_vert(w, v2(c.x + n.x * h, c.y + n.y * h), s);
        inner[i] = h > 3 ? wire_vert(w, v2(c.x - n.x * h, c.y - n.y * h), s) : outer[i];
    }
    for (int i = 0; i < ST && w->ne + 3 < MAX_EDGES; i++) {
        w->edge[w->ne][0] = outer[i], w->edge[w->ne][1] = outer[i + 1], w->ne++;
        if (inner[i] != outer[i] || inner[i + 1] != outer[i + 1])
            w->edge[w->ne][0] = inner[i], w->edge[w->ne][1] = inner[i + 1], w->ne++;
        if (i > 0 && inner[i] != outer[i]) w->edge[w->ne][0] = outer[i], w->edge[w->ne][1] = inner[i], w->ne++;
    }
    // When the particles get there: the T sweeps from its top left, the ring follows along its path
    for (int i = 0; i < w->nv; i++) {
        V2 p = w->vert[i];
        if (i < t_verts) w->arrive[i] = 0.62f + 0.55f * sat((p.y - 104) / 436 * 0.6f + p.x / 640 * 0.4f);
        else w->arrive[i] = 0.90f + 0.50f * w->ring_s[i];
    }
}

// --- The animation's state
typedef struct Spark {
    V2 p, v; // L units, L units / s
    float life, age, size;
    float col[3];
    bool puff; // a cloud of paint (slow, soft, no gravity)
} Spark;
#define MAX_SPARKS 2400
#define FLY_PER_VERT 3

typedef struct Intro {
#ifdef _WIN32
    HWND hwnd;
    HDC mem_dc;
    HBITMAP dib;
#endif
    uint32_t* bgra;
    bool rgba;     // the bytes R, G, B, A (Android's bitmaps) instead of Windows' B, G, R, A
    int W, H;      // the window (px)
    float ds;      // DPI scale
    int D;         // the mark's size on screen (px)
    float cy;      // its center row
    float* buf;    // premultiplied RGBA floats, W x H
    float* layer;  // the mark composed, D x D
    // the mark at D x D: real color (premultiplied), its parts and parameters
    float* logo;   // RGBA premultiplied
    uint8_t* kind; // 0 nothing, 1 the T, 2 the ring
    float* ring_s;
    float* wipe;   // the shine's diagonal (noisy)
    float* cloud;  // 0..1 clouds: the ragged edge of the paint
    float* painted; // where the brush has painted the T (0..1, it only grows)
    float brush_s; // how far along its strokes the brush has painted (L units)
    float* rise;   // the clay fill (0 at the bottom)
    int GD;        // the glow / shadow grids (D / 4)
    float* glow;   // the mark blurred (premultiplied RGBA)
    float* shade;  // its alpha blurred (the soft shadow)
    float logo_l[640 * 640 * 4]; // the mark in L units (color lookups for particles)
    Wire wire;
    Spark spark[MAX_SPARKS];
    int nspark;
    V2 edge_pts[2048]; // points on the mark's edge (the burst)
    int nedge;
    uint32_t seed;
    bool burst_done;
    float last_head;
    int caption_w, caption_h;            // the stages' names, rendered once (coverage 0..1)
    float* caption[4];
    float* caption_shadow[4];
} Intro;

// The four stages (when their names show) and those names (msgids: the user's language from userpref.ini)
#define INTRO_STAGES 4
static const float k_stage[INTRO_STAGES][2] = { { 0.10f, 1.45f }, { 1.30f, 2.35f }, { 2.10f, 4.00f }, { 3.70f, 4.95f } };
static const char* const k_stage_name[INTRO_STAGES] = { N_("Simulação"), N_("Modelagem"), N_("Texturização"),
                                                        N_("Animação") };

static Intro* g_in;
static TlThread* g_thread;
static volatile LONG g_close;     // the program is ready: fade out
static volatile LONG g_skip;      // a click
static volatile LONG g_failed;    // the window could not be made
#ifdef _WIN32
static HANDLE g_formed;           // set when the mark has formed (or was skipped)
static void formed_signal(void) { SetEvent(g_formed); }
static bool formed_is_set(void) { return WaitForSingleObject(g_formed, 0) == WAIT_OBJECT_0; }
#else
static volatile LONG g_formed_flag;
static void formed_signal(void) { InterlockedExchange(&g_formed_flag, 1); }
static bool formed_is_set(void) { return __atomic_load_n(&g_formed_flag, __ATOMIC_SEQ_CST) != 0; }
#endif

static void logo_color(const Intro* in, float x, float y, float out[3]) {
    if (!(x == x) || !(y == y)) x = y = 0; // NaN
    int ix = (int)clampf(x, 0, 639), iy = (int)clampf(y, 0, 639);
    const float* p = in->logo_l + ((size_t)iy * 640 + ix) * 4;
    if (p[3] > 0.3f) {
        for (int c = 0; c < 3; c++) out[c] = p[c] / p[3];
        return;
    }
    // off the mark: the gradient blue to orange across it
    float t = sat((x - 150) / 360);
    out[0] = 0.12f + 0.86f * t, out[1] = 0.55f + 0.03f * t, out[2] = 1.0f - 0.82f * t;
}

// value noise (the paint's ragged edge)
static float vnoise(float x, float y) {
    int ix = (int)floorf(x), iy = (int)floorf(y);
    float fx = x - ix, fy = y - iy;
    fx = fx * fx * (3 - 2 * fx), fy = fy * fy * (3 - 2 * fy);
    float a = (hash32((uint32_t)ix * 73856093U ^ (uint32_t)iy * 19349663U) & 0xffff) / 65535.0f;
    float b = (hash32((uint32_t)(ix + 1) * 73856093U ^ (uint32_t)iy * 19349663U) & 0xffff) / 65535.0f;
    float c = (hash32((uint32_t)ix * 73856093U ^ (uint32_t)(iy + 1) * 19349663U) & 0xffff) / 65535.0f;
    float d = (hash32((uint32_t)(ix + 1) * 73856093U ^ (uint32_t)(iy + 1) * 19349663U) & 0xffff) / 65535.0f;
    return (a + (b - a) * fx) + ((c + (d - c) * fx) - (a + (b - a) * fx)) * fy;
}

static void box_blur(float* img, int w, int h, int ch, int r) {
    float* tmp = malloc((size_t)w * h * ch * sizeof(float));
    if (!tmp) return;
    for (int pass = 0; pass < 3; pass++) {
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
                for (int c = 0; c < ch; c++) {
                    float s = 0;
                    for (int k = -r; k <= r; k++) {
                        int xx = x + k;
                        if (xx >= 0 && xx < w) s += img[((size_t)y * w + xx) * ch + c];
                    }
                    tmp[((size_t)y * w + x) * ch + c] = s / (2 * r + 1);
                }
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
                for (int c = 0; c < ch; c++) {
                    float s = 0;
                    for (int k = -r; k <= r; k++) {
                        int yy = y + k;
                        if (yy >= 0 && yy < h) s += tmp[((size_t)yy * w + x) * ch + c];
                    }
                    img[((size_t)y * w + x) * ch + c] = s / (2 * r + 1);
                }
    }
    free(tmp);
}

// The interface language saved in userpref.ini (the program reads its preferences later), and a msgid in it
static int saved_language(void) {
    char path[1100], line[256];
    if (!prefs_default_path(path, sizeof path)) return LANG_PT_BR;
    FILE* f = tl_fopen(path, "rb");
    if (!f) return LANG_PT_BR;
    int lang = LANG_PT_BR;
    while (fgets(line, sizeof line, f)) {
        char code[32];
        if (sscanf(line, " language = %31s", code) == 1) {
            int l = i18n_language_from_code(code);
            if (l >= 0) lang = l;
            break;
        }
    }
    fclose(f);
    return lang;
}
static const char* text_in(const char* msgid, int lang) {
    if (lang <= LANG_PT_BR || lang >= LANG_COUNT) return msgid;
    int n = 0;
    const I18nEntry* e = i18n_table(&n);
    for (int i = 0; i < n; i++)
        if (!strcmp(e[i].msgid, msgid)) return e[i].text[lang - 1] && e[i].text[lang - 1][0] ? e[i].text[lang - 1] : msgid;
    return msgid;
}

#ifndef _WIN32
// The stages' names as coverage masks (Android's text, letter-spaced capitals), with a soft shadow each
static void prepare_captions(Intro* in) {
    int CW = in->W, CH = (int)lroundf(30 * in->ds);
    int lang = saved_language();
    for (int k = 0; k < INTRO_STAGES; k++) {
        in->caption[k] = malloc((size_t)CW * CH * sizeof(float));
        in->caption_shadow[k] = malloc((size_t)CW * CH * sizeof(float));
        if (!in->caption[k] || !in->caption_shadow[k] ||
            !tl_android_intro_caption(text_in(k_stage_name[k], lang), CW, CH, 14 * in->ds, 3 * in->ds, in->caption[k])) {
            free(in->caption[k]), free(in->caption_shadow[k]);
            in->caption[k] = in->caption_shadow[k] = NULL;
            continue;
        }
        memcpy(in->caption_shadow[k], in->caption[k], (size_t)CW * CH * sizeof(float));
        box_blur(in->caption_shadow[k], CW, CH, 1, (int)lroundf(2 * in->ds));
        for (size_t i = 0; i < (size_t)CW * CH; i++) in->caption_shadow[k][i] = sat(in->caption_shadow[k][i] * 2.2f);
    }
    in->caption_w = CW, in->caption_h = CH;
}
#else
// The stages' names as coverage masks (GDI text, letter-spaced capitals), with a soft shadow each
static void prepare_captions(Intro* in) {
    int CW = in->W, CH = (int)lroundf(30 * in->ds);
    BITMAPINFO bi = { 0 };
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = CW;
    bi.bmiHeader.biHeight = -CH;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void* bits = NULL;
    HDC dc = CreateCompatibleDC(NULL);
    HBITMAP bmp = dc ? CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0) : NULL;
    HFONT font = CreateFontW(-(int)lroundf(14 * in->ds), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                             CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    if (!bmp || !bits || !font) goto out;
    HGDIOBJ old_bmp = SelectObject(dc, bmp), old_font = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));
    SetTextCharacterExtra(dc, (int)lroundf(3 * in->ds));
    int lang = saved_language();
    for (int k = 0; k < INTRO_STAGES; k++) {
        wchar_t w[64];
        if (!MultiByteToWideChar(CP_UTF8, 0, text_in(k_stage_name[k], lang), -1, w, 64)) continue;
        CharUpperW(w);
        memset(bits, 0, (size_t)CW * CH * 4);
        RECT r = { 0, 0, CW, CH };
        DrawTextW(dc, w, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        GdiFlush();
        in->caption[k] = malloc((size_t)CW * CH * sizeof(float));
        in->caption_shadow[k] = malloc((size_t)CW * CH * sizeof(float));
        if (!in->caption[k] || !in->caption_shadow[k]) continue;
        const uint32_t* p = bits;
        for (size_t i = 0; i < (size_t)CW * CH; i++) in->caption[k][i] = ((p[i] >> 8) & 255) / 255.0f;
        memcpy(in->caption_shadow[k], in->caption[k], (size_t)CW * CH * sizeof(float));
        box_blur(in->caption_shadow[k], CW, CH, 1, (int)lroundf(2 * in->ds));
        for (size_t i = 0; i < (size_t)CW * CH; i++) in->caption_shadow[k][i] = sat(in->caption_shadow[k][i] * 2.2f);
    }
    in->caption_w = CW, in->caption_h = CH;
    SelectObject(dc, old_font);
    SelectObject(dc, old_bmp);
out:
    if (font) DeleteObject(font);
    if (bmp) DeleteObject(bmp);
    if (dc) DeleteDC(dc);
}
#endif

static bool prepare(Intro* in) {
    int w = 0, h = 0;
    char err[160];
    uint8_t* rgba = sizeof k_logo_png > 8 ? png_decode_rgba(k_logo_png, sizeof k_logo_png - 1, &w, &h, err, sizeof err) : NULL;
    if (!rgba || w != 640 || h != 640) {
        free(rgba);
        return false;
    }
    for (size_t i = 0; i < (size_t)640 * 640; i++) {
        float a = rgba[i * 4 + 3] / 255.0f;
        for (int c = 0; c < 3; c++) {
            float v = rgba[i * 4 + c] / 255.0f;
            in->logo_l[i * 4 + c] = v * a; // premultiplied
        }
        in->logo_l[i * 4 + 3] = a;
    }
    int D = in->D;
    uint8_t* small = branding_resample(rgba, 640, 640, D, D);
    free(rgba);
    if (!small) return false;
    size_t n = (size_t)D * D;
    in->logo = malloc(n * 4 * sizeof(float));
    in->layer = malloc(n * 4 * sizeof(float));
    in->kind = malloc(n);
    in->ring_s = malloc(n * sizeof(float));
    in->wipe = malloc(n * sizeof(float));
    in->rise = malloc(n * sizeof(float));
    in->cloud = malloc(n * sizeof(float));
    in->painted = calloc(n, sizeof(float));
    if (!in->logo || !in->layer || !in->kind || !in->ring_s || !in->wipe || !in->rise || !in->cloud || !in->painted) {
        free(small);
        return false;
    }
    float k = LS / D;
    for (int y = 0; y < D; y++)
        for (int x = 0; x < D; x++) {
            size_t i = (size_t)y * D + x;
            float a = small[i * 4 + 3] / 255.0f;
            for (int c = 0; c < 3; c++) in->logo[i * 4 + c] = small[i * 4 + c] / 255.0f * a;
            in->logo[i * 4 + 3] = a;
            float lx = (x + 0.5f) * k, ly = (y + 0.5f) * k;
            float r;
            float s = ring_s_of(lx, ly, &r);
            bool band = fabsf(r - 1) < 0.34f;
            bool t_in = in_t(lx, ly) || t_dist(lx, ly) < 4;
            uint8_t kd = 0;
            if (a > 0.003f) {
                if (t_in) {
                    // the ring passes in front of the stem at the bottom (its front half)
                    float th = (RING_T0 - RING_SWEEP * s);
                    bool front = th < 180 && th > 0 && fabsf(r - 1) < 0.24f;
                    kd = front ? 2 : 1;
                } else kd = band ? 2 : 1;
            }
            in->kind[i] = kd;
            in->ring_s[i] = s;
            // the paint's front: soft clouds (two octaves) rather than a straight line
            float nz = vnoise(lx / 74, ly / 74) * 0.62f + vnoise(lx / 31 + 3, ly / 31) * 0.38f;
            in->wipe[i] = wipe_of(lx, ly) + (nz - 0.5f) * 0.18f;
            in->cloud[i] = nz;
            in->rise[i] = (540 - ly) / 436 + (vnoise(lx / 22 + 7, ly / 22) - 0.5f) * 0.03f;
        }
    free(small);
    // the glow and the soft shadow at a quarter of the size
    int G = D / 4 < 8 ? 8 : D / 4;
    in->GD = G;
    in->glow = calloc((size_t)G * G * 4, sizeof(float));
    in->shade = calloc((size_t)G * G, sizeof(float));
    if (!in->glow || !in->shade) return false;
    for (int y = 0; y < G; y++)
        for (int x = 0; x < G; x++) {
            float acc[4] = { 0, 0, 0, 0 };
            int x0 = x * D / G, x1 = (x + 1) * D / G, y0 = y * D / G, y1 = (y + 1) * D / G, cnt = 0;
            for (int yy = y0; yy < y1; yy++)
                for (int xx = x0; xx < x1; xx++, cnt++)
                    for (int c = 0; c < 4; c++) acc[c] += in->logo[((size_t)yy * D + xx) * 4 + c];
            for (int c = 0; c < 4; c++) in->glow[((size_t)y * G + x) * 4 + c] = cnt ? acc[c] / cnt : 0;
            in->shade[(size_t)y * G + x] = cnt ? acc[3] / cnt : 0;
        }
    box_blur(in->glow, G, G, 4, G / 18 + 2);
    box_blur(in->shade, G, G, 1, G / 40 + 1);
    // points on the edge of the mark (the burst)
    uint32_t sd = 1234;
    for (int tries = 0; tries < 200000 && in->nedge < (int)(sizeof in->edge_pts / sizeof in->edge_pts[0]); tries++) {
        int x = (int)(rnd(&sd) * 638) + 1, y = (int)(rnd(&sd) * 638) + 1;
        float a = in->logo_l[((size_t)y * 640 + x) * 4 + 3];
        float ax = in->logo_l[((size_t)y * 640 + x + 1) * 4 + 3], ay = in->logo_l[((size_t)(y + 1) * 640 + x) * 4 + 3];
        if (a > 0.5f && (ax < 0.5f || ay < 0.5f)) in->edge_pts[in->nedge++] = v2((float)x, (float)y);
    }
    build_wire(&in->wire);
    for (int i = 0; i < in->wire.nv; i++) logo_color(in, in->wire.vert[i].x, in->wire.vert[i].y, in->wire.col[i]);
    prepare_captions(in);
    return true;
}

// --- Drawing into the premultiplied float buffer
static inline void px_over(Intro* in, int x, int y, const float c[3], float a) {
    if (x < 0 || y < 0 || x >= in->W || y >= in->H || a <= 0) return;
    float* d = in->buf + ((size_t)y * in->W + x) * 4;
    float k = 1 - a;
    d[0] = c[0] * a + d[0] * k, d[1] = c[1] * a + d[1] * k, d[2] = c[2] * a + d[2] * k, d[3] = a + d[3] * k;
}
static inline void px_add(Intro* in, int x, int y, const float c[3], float a) {
    if (x < 0 || y < 0 || x >= in->W || y >= in->H || a <= 0) return;
    float* d = in->buf + ((size_t)y * in->W + x) * 4;
    d[0] += c[0] * a, d[1] += c[1] * a, d[2] += c[2] * a, d[3] += a * 0.75f;
}

static void draw_line(Intro* in, V2 a, V2 b, float width, const float c[3], float alpha, bool add) {
    if (alpha <= 0.003f) return;
    float hw = width * 0.5f;
    int x0 = (int)floorf(fminf(a.x, b.x) - hw - 1), x1 = (int)ceilf(fmaxf(a.x, b.x) + hw + 1);
    int y0 = (int)floorf(fminf(a.y, b.y) - hw - 1), y1 = (int)ceilf(fmaxf(a.y, b.y) + hw + 1);
    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++) {
            float d = seg_dist(v2(x + 0.5f, y + 0.5f), a, b);
            float cov = sat(hw + 0.5f - d);
            if (cov <= 0) continue;
            if (add) px_add(in, x, y, c, cov * alpha);
            else px_over(in, x, y, c, cov * alpha);
        }
}
// A soft dot: a solid core of radius r and a glow of radius g (gaussian), added
static void draw_glow(Intro* in, V2 p, float r, float g, const float c[3], float alpha) {
    if (alpha <= 0.003f) return;
    float R = r + g * 2.5f;
    for (int y = (int)floorf(p.y - R); y <= (int)ceilf(p.y + R); y++)
        for (int x = (int)floorf(p.x - R); x <= (int)ceilf(p.x + R); x++) {
            float dx = x + 0.5f - p.x, dy = y + 0.5f - p.y, d = sqrtf(dx * dx + dy * dy);
            float cov = sat(r + 0.5f - d) + (g > 0 ? expf(-(d * d) / (2 * g * g)) * 0.55f : 0);
            if (cov > 0.002f) px_add(in, x, y, c, sat(cov) * alpha);
        }
}
static void draw_disc(Intro* in, V2 p, float r, const float c[3], float alpha) {
    for (int y = (int)floorf(p.y - r - 1); y <= (int)ceilf(p.y + r + 1); y++)
        for (int x = (int)floorf(p.x - r - 1); x <= (int)ceilf(p.x + r + 1); x++) {
            float dx = x + 0.5f - p.x, dy = y + 0.5f - p.y;
            px_over(in, x, y, c, sat(r + 0.5f - sqrtf(dx * dx + dy * dy)) * alpha);
        }
}
static void draw_circle(Intro* in, V2 p, float r, float width, const float c[3], float alpha) {
    float R = r + width + 1;
    for (int y = (int)floorf(p.y - R); y <= (int)ceilf(p.y + R); y++)
        for (int x = (int)floorf(p.x - R); x <= (int)ceilf(p.x + R); x++) {
            float dx = x + 0.5f - p.x, dy = y + 0.5f - p.y, d = fabsf(sqrtf(dx * dx + dy * dy) - r);
            px_over(in, x, y, c, sat(width * 0.5f + 0.5f - d) * alpha);
        }
}
// A keyframe diamond: filled with fill (outline in white)
static void draw_diamond(Intro* in, V2 p, float r, const float fill[3], float fill_a, float alpha) {
    static const float white[3] = { 1, 1, 1 };
    float R = r + 2;
    for (int y = (int)floorf(p.y - R); y <= (int)ceilf(p.y + R); y++)
        for (int x = (int)floorf(p.x - R); x <= (int)ceilf(p.x + R); x++) {
            float d = fabsf(x + 0.5f - p.x) + fabsf(y + 0.5f - p.y);
            float out = sat(r + 0.5f - d) * alpha, ins = sat(r - 1.6f * in->ds + 0.5f - d) * alpha;
            px_over(in, x, y, white, out);
            px_over(in, x, y, fill, ins * fill_a);
        }
}

// L units -> window pixels, with the turntable (sx) and the overall scale
typedef struct View {
    float cx, cy, sx, sy; // center, scale x (cos of the turn) and y, in window px per L unit
} View;
static V2 to_win(const View* v, V2 p) { return v2(v->cx + (p.x - 320) * v->sx, v->cy + (p.y - 320) * v->sy); }

// --- One frame
static void spawn(Intro* in, V2 p, V2 vel, float life, float size, const float col[3]) {
    if (in->nspark >= MAX_SPARKS) return;
    Spark* s = &in->spark[in->nspark++];
    s->p = p, s->v = vel, s->life = life, s->age = 0, s->size = size, s->puff = false;
    memcpy(s->col, col, sizeof s->col);
}

// The brush's footprint at c (L units): the T under it painted, its edge ragged by the clouds
static void brush_stamp(Intro* in, V2 c) {
    int D = in->D;
    float k = (float)D / LS, reach = BRUSH_R * 1.3f;
    int x0 = (int)floorf((c.x - reach) * k), x1 = (int)ceilf((c.x + reach) * k);
    int y0 = (int)floorf((c.y - reach) * k), y1 = (int)ceilf((c.y + reach) * k);
    for (int y = y0 < 0 ? 0 : y0; y <= y1 && y < D; y++)
        for (int x = x0 < 0 ? 0 : x0; x <= x1 && x < D; x++) {
            size_t i = (size_t)y * D + x;
            if (in->kind[i] != 1) continue;
            float dx = (x + 0.5f) / k - c.x, dy = (y + 0.5f) / k - c.y, d = sqrtf(dx * dx + dy * dy);
            float r = BRUSH_R * (1 + (in->cloud[i] - 0.5f) * 0.6f);
            float cov = 1 - smooth(r - 14, r, d);
            if (cov > in->painted[i]) in->painted[i] = cov;
        }
}

static void render(Intro* in, float t, float dt, float opacity, float exit_zoom) {
    int W = in->W, H = in->H, D = in->D;
    memset(in->buf, 0, (size_t)W * H * 4 * sizeof(float));
    const float ds = in->ds;
    float phi = 62.0f * PI_F / 180 * (1 - ease_out(t / 2.0f)); // the turntable: the wireframe turns to the front
    float pulse = t > T_CLOSE ? 1 + 0.035f * expf(-(t - T_CLOSE) * 5.0f) * sinf((t - T_CLOSE) * 14.0f) : 1;
    float scale = pulse * exit_zoom;
    float px_per_l = (float)D / LS;
    View view = { W * 0.5f, in->cy, px_per_l * scale * cosf(phi), px_per_l * scale };

    // timings
    float fill = ease_out((t - T_CLAY) / 0.55f) * 1.15f;                    // clay rising
    // the brush along its strokes; the T under its footprint is painted since the last frame (stamps 3 L units apart:
    // no gap however long the frame), and what a corner missed fills in as it lifts
    float brush_s = brush_along((t - T_PAINT) / D_PAINT);
    if (t >= T_PAINT && brush_s > in->brush_s) {
        for (float s = in->brush_s;; s += 3.0f) {
            if (s > brush_s) s = brush_s;
            brush_stamp(in, brush_point(s));
            if (s >= brush_s) break;
        }
        in->brush_s = brush_s;
    }
    float paint_rest = smooth(T_PAINT + D_PAINT - 0.05f, T_PAINT + D_PAINT + 0.35f, t);
    bool painting = t > T_PAINT - 0.3f && t < T_PAINT + D_PAINT + 0.4f;
    float head = ease_inout((t - T_RING) / D_RING);                         // along the ring
    float t_shine = T_CLOSE + 0.05f;
    float shine_p = -0.25f + 1.5f * sat((t - t_shine) / 0.6f), shine_a = 0.32f * (t > t_shine && t < t_shine + 0.6f ? 1 : 0);
    if (t > T_FORM) { // waiting for the program: a slow shine now and then
        float u = fmodf((t - T_FORM) / 2.2f, 1.0f);
        shine_p = -0.3f + 1.7f * u, shine_a = 0.22f;
    }
    float glow_i = 0.28f * smooth(T_CLOSE - 0.5f, T_CLOSE + 0.25f, t) + 0.18f * expf(-powf((t - t_shine) / 0.15f, 2));
    float wire_a = 1 - smooth(2.1f, 2.8f, t);
    if (in->last_head < 1 && head >= 1) head = 1;

    // 1. the soft shadow and the glow under the mark
    {
        int G = in->GD;
        float sh_a = 0.38f * smooth(1.8f, 4.2f, t);
        float off = 0.035f * D;
        float half_w = D * 0.5f * view.sx / px_per_l, half_h = D * 0.5f * view.sy / px_per_l;
        int x0 = (int)(view.cx - half_w * 1.2f), x1 = (int)(view.cx + half_w * 1.2f);
        int y0 = (int)(view.cy - half_h * 1.2f), y1 = (int)(view.cy + half_h * 1.2f + off);
        for (int y = y0 < 0 ? 0 : y0; y <= y1 && y < H; y++)
            for (int x = x0 < 0 ? 0 : x0; x <= x1 && x < W; x++) {
                // the grid position under this pixel (the shadow a little lower)
                float gx = ((x + 0.5f - view.cx) / (half_w * 2) + 0.5f) * G - 0.5f;
                float gy = ((y + 0.5f - view.cy) / (half_h * 2) + 0.5f) * G - 0.5f;
                float gys = ((y + 0.5f - view.cy - off) / (half_h * 2) + 0.5f) * G - 0.5f;
                int ix = (int)floorf(gx), iy = (int)floorf(gy), iys = (int)floorf(gys);
                float fx = gx - ix, fy = gy - iy, fys = gys - iys;
                float sha = 0, gl[4] = { 0, 0, 0, 0 };
                for (int j = 0; j < 4; j++) {
                    int xx = ix + (j & 1), yy = iy + (j >> 1), yys = iys + (j >> 1);
                    float wx = (j & 1) ? fx : 1 - fx;
                    if (xx < 0 || xx >= G) continue;
                    if (yys >= 0 && yys < G) sha += in->shade[(size_t)yys * G + xx] * wx * ((j >> 1) ? fys : 1 - fys);
                    if (yy >= 0 && yy < G) {
                        float wv = wx * ((j >> 1) ? fy : 1 - fy);
                        for (int c = 0; c < 4; c++) gl[c] += in->glow[((size_t)yy * G + xx) * 4 + c] * wv;
                    }
                }
                float* d = in->buf + ((size_t)y * W + x) * 4;
                float a = sha * sh_a;
                d[0] *= 1 - a, d[1] *= 1 - a, d[2] *= 1 - a, d[3] = a + d[3] * (1 - a);
                if (glow_i > 0.001f) {
                    d[0] += gl[0] * glow_i * 1.4f, d[1] += gl[1] * glow_i * 1.4f, d[2] += gl[2] * glow_i * 1.4f;
                    d[3] += gl[3] * glow_i * 0.8f;
                }
            }
    }

    // 2. the mark composed (clay, paint, the ring along its path, the shine)
    for (int y = 0; y < D; y++)
        for (int x = 0; x < D; x++) {
            size_t i = (size_t)y * D + x;
            float* o = in->layer + i * 4;
            const float* L = in->logo + i * 4;
            float a = L[3];
            if (a <= 0.003f || !in->kind[i]) {
                o[0] = o[1] = o[2] = o[3] = 0;
                continue;
            }
            float col[3] = { L[0] / a, L[1] / a, L[2] / a }, cov, add = 0;
            if (in->kind[i] == 1) {
                cov = 1 - smooth(fill - 0.05f, fill + 0.02f, in->rise[i]);
                float pa = fmaxf(in->painted[i], paint_rest);
                float lum = col[0] * 0.3f + col[1] * 0.59f + col[2] * 0.11f;
                float shade = 0.80f + 0.30f * lum + 0.12f * (1 - (float)y / D);
                float clay[3] = { 0.56f * shade, 0.57f * shade, 0.61f * shade };
                for (int c = 0; c < 3; c++) col[c] = clay[c] + (col[c] - clay[c]) * pa;
                if (painting) add += 0.35f * pa * (1 - pa); // the wet edge of the paint clouds
                float edge2 = fill - in->rise[i];
                add += 0.2f * expf(-edge2 * edge2 / (2 * 0.02f * 0.02f)) * (fill > 0 && fill < 1.12f ? 1 : 0);
            } else {
                float back = head - in->ring_s[i];
                cov = smooth(-0.004f, 0.012f, back);
                if (head < 1.0f) add += 0.9f * expf(-fmaxf(back, 0) / 0.06f) * cov;
                else add += 0.9f * expf(-(t - T_CLOSE) * 8) * expf(-(1 - in->ring_s[i]) / 0.06f);
            }
            if (shine_a > 0) {
                float e = in->wipe[i] - shine_p;
                add += shine_a * expf(-e * e / (2 * 0.03f * 0.03f));
            }
            float aa = a * cov;
            for (int c = 0; c < 3; c++) o[c] = (col[c] + add) * aa;
            o[3] = aa;
        }
    // into the window, scaled (bilinear)
    {
        float half_w = D * 0.5f * view.sx / px_per_l, half_h = D * 0.5f * view.sy / px_per_l;
        int x0 = (int)floorf(view.cx - half_w) - 1, x1 = (int)ceilf(view.cx + half_w) + 1;
        int y0 = (int)floorf(view.cy - half_h) - 1, y1 = (int)ceilf(view.cy + half_h) + 1;
        for (int y = y0 < 0 ? 0 : y0; y <= y1 && y < H; y++)
            for (int x = x0 < 0 ? 0 : x0; x <= x1 && x < W; x++) {
                float lx = (x + 0.5f - view.cx) / (half_w * 2) * D + D * 0.5f - 0.5f;
                float ly = (y + 0.5f - view.cy) / (half_h * 2) * D + D * 0.5f - 0.5f;
                int ix = (int)floorf(lx), iy = (int)floorf(ly);
                float fx = lx - ix, fy = ly - iy, s[4] = { 0, 0, 0, 0 };
                for (int j = 0; j < 4; j++) {
                    int xx = ix + (j & 1), yy = iy + (j >> 1);
                    if (xx < 0 || yy < 0 || xx >= D || yy >= D) continue;
                    float wv = ((j & 1) ? fx : 1 - fx) * ((j >> 1) ? fy : 1 - fy);
                    const float* p = in->layer + ((size_t)yy * D + xx) * 4;
                    for (int c = 0; c < 4; c++) s[c] += p[c] * wv;
                }
                if (s[3] <= 0.0005f) continue;
                float* d = in->buf + ((size_t)y * W + x) * 4;
                float k = 1 - sat(s[3]);
                for (int c = 0; c < 4; c++) d[c] = s[c] + d[c] * k;
            }
    }

    // 3. the wireframe (edges grow from the vertices the particles reached), its vertices
    static const float wire_col[3] = { 0.78f, 0.90f, 1.0f };
    const Wire* w = &in->wire;
    for (int e = 0; e < w->ne; e++) {
        int a = w->edge[e][0], b = w->edge[e][1];
        float t0 = fmaxf(w->arrive[a], w->arrive[b]) + 0.05f, u = ease_out((t - t0) / 0.28f);
        if (u <= 0) continue;
        float al = 0.85f;
        if (w->ring_s[a] >= 0) al *= 1 - smooth(-0.02f, 0.06f, head - w->ring_s[a]) * 0.9f; // the ring's wire goes as it is drawn
        else al *= wire_a;
        if (t > T_CLOSE) al *= 1 - smooth(T_CLOSE, T_CLOSE + 0.3f, t);
        V2 pa = to_win(&view, w->vert[a]), pb = to_win(&view, w->vert[b]);
        pb = v2(pa.x + (pb.x - pa.x) * u, pa.y + (pb.y - pa.y) * u);
        draw_line(in, pa, pb, 1.25f * ds, wire_col, al, false);
    }
    for (int i = 0; i < w->nv; i++) {
        float since = t - w->arrive[i];
        if (since < 0) continue;
        float al = w->ring_s[i] >= 0 ? 1 - smooth(-0.02f, 0.06f, head - w->ring_s[i]) * 0.95f : wire_a;
        if (t > T_CLOSE) al *= 1 - smooth(T_CLOSE, T_CLOSE + 0.3f, t);
        if (al <= 0.01f) continue;
        V2 p = to_win(&view, w->vert[i]);
        float pop = 1 + 1.2f * expf(-since * 12);
        draw_glow(in, p, 1.6f * ds * pop, 2.2f * ds * pop, w->col[i], al * (0.65f + 0.35f * expf(-since * 6)));
        static const float white[3] = { 1, 1, 1 };
        draw_disc(in, p, 1.15f * ds, white, al * 0.95f);
    }

    // 4. the particles that become the vertices (simulation -> modeling)
    for (int i = 0; i < w->nv; i++)
        for (int k = 0; k < FLY_PER_VERT; k++) {
            uint32_t s = (uint32_t)(i * 7919 + k * 104729 + 17);
            float flight = 0.55f + 0.25f * rnd(&s), start = w->arrive[i] - flight;
            float u = (t - start) / flight;
            if (u <= 0 || u >= 1) continue;
            float ang = rnd(&s) * 2 * PI_F, rad = (0.55f + 0.35f * rnd(&s)) * (float)W / view.sy * 0.5f;
            float swirl = (rnd(&s) < 0.5f ? -1 : 1) * (1.4f + 1.2f * rnd(&s));
            V2 tg = w->vert[i];
            V2 st = v2(320 + cosf(ang) * rad, 320 + sinf(ang) * rad);
            float pos_at[2][2];
            for (int q = 0; q < 2; q++) {
                float uu = sat(u - q * 0.06f), e = ease_out(uu), r = swirl * (1 - e);
                float ox = st.x - tg.x, oy = st.y - tg.y;
                float rx = ox * cosf(r) - oy * sinf(r), ry = ox * sinf(r) + oy * cosf(r);
                pos_at[q][0] = tg.x + rx * (1 - e), pos_at[q][1] = tg.y + ry * (1 - e);
            }
            float al = smooth(0, 0.2f, u) * (1 - smooth(0.9f, 1.0f, u));
            V2 p0 = to_win(&view, v2(pos_at[1][0], pos_at[1][1])), p1 = to_win(&view, v2(pos_at[0][0], pos_at[0][1]));
            draw_line(in, p0, p1, 1.1f * ds, w->col[i], al * 0.55f, true);
            draw_glow(in, p1, 1.0f * ds, 1.8f * ds, w->col[i], al * 0.9f);
        }

    // 5. the brush (texturing)
    //    Its circle is its footprint: the T takes its colors right under it, stroke after stroke, and clouds of paint
    //    puff from it as it moves (more when it moves faster).
    if (t > T_PAINT - 0.3f && t < T_PAINT + D_PAINT + 0.3f) {
        V2 b = brush_point(brush_s);
        float al = smooth(T_PAINT - 0.3f, T_PAINT - 0.05f, t) * (1 - smooth(T_PAINT + D_PAINT, T_PAINT + D_PAINT + 0.3f, t));
        float speed = dt > 0 ? (brush_s - brush_along((t - dt - T_PAINT) / D_PAINT)) / dt : 0; // L units / s
        float col[3];
        logo_color(in, b.x, b.y, col);
        float rate = (10 + 0.06f * speed) * dt * al, n = floorf(rate + rnd(&in->seed));
        for (int k = 0; k < (int)n && in->nspark < MAX_SPARKS; k++) {
            float ang = rnd(&in->seed) * 2 * PI_F, r = 0.7f * BRUSH_R * rnd(&in->seed);
            V2 p = v2(b.x + cosf(ang) * r, b.y + sinf(ang) * r);
            float pc[3];
            logo_color(in, p.x, p.y, pc);
            spawn(in, p, v2(cosf(ang) * 22, sinf(ang) * 22 - 6), 0.45f + 0.3f * rnd(&in->seed), 16 + 12 * rnd(&in->seed), pc);
            in->spark[in->nspark - 1].puff = true;
        }
        static const float white[3] = { 1, 1, 1 };
        V2 bw = to_win(&view, b);
        draw_glow(in, bw, 0, 16 * view.sy, col, al * 0.25f);
        draw_circle(in, bw, BRUSH_R * view.sy, 1.5f * ds, white, al * 0.9f);
        draw_disc(in, bw, 1.6f * ds, white, al);
    }

    // 6. the ring's keyframes and the timeline (animation)
    float tl_a = smooth(T_RING - 0.2f, T_RING + 0.05f, t) * (1 - smooth(T_CLOSE + 0.15f, T_CLOSE + 0.45f, t));
    static const float key_s[5] = { 0, 0.25f, 0.5f, 0.75f, 1 };
    if (tl_a > 0.01f) {
        static const float grey[3] = { 0.62f, 0.64f, 0.70f }, white[3] = { 1, 1, 1 };
        float y = view.cy + 0.47f * D, left = W * 0.5f - 0.31f * D, right = W * 0.5f + 0.31f * D;
        draw_line(in, v2(left, y), v2(right, y), 1.3f * ds, grey, tl_a * 0.55f, false);
        for (int k = 0; k <= 12; k++) {
            float x = left + (right - left) * k / 12;
            draw_line(in, v2(x, y - 3 * ds), v2(x, y + 3 * ds), 1.0f * ds, grey, tl_a * 0.35f, false);
        }
        for (int k = 0; k < 5; k++) {
            float x = left + (right - left) * key_s[k], since = head >= key_s[k] ? (head - key_s[k]) * 0.85f : -1;
            float col[3];
            logo_color(in, ring_point(key_s[k]).x, ring_point(key_s[k]).y, col);
            float pop = since >= 0 ? 1 + 0.6f * expf(-since * 30) : 1;
            draw_diamond(in, v2(x, y), 5.0f * ds * pop, col, since >= 0 ? 1.0f : 0.0f, tl_a);
        }
        float hx = left + (right - left) * head;
        draw_line(in, v2(hx, y - 11 * ds), v2(hx, y + 8 * ds), 1.6f * ds, white, tl_a * 0.95f, false);
        draw_disc(in, v2(hx, y - 12 * ds), 3.0f * ds, white, tl_a);
        // the keyframes on the ring itself
        for (int k = 0; k < 5; k++) {
            if (head < key_s[k]) continue;
            float since = (head - key_s[k]) * 0.85f;
            float col[3];
            V2 rp = ring_point(key_s[k]);
            logo_color(in, rp.x, rp.y, col);
            draw_diamond(in, to_win(&view, rp), 6.5f * ds * (1 + 0.7f * expf(-since * 25)), col, 1, tl_a);
        }
    }

    // 7. sparks from the ring's head, the burst when it closes (simulation)
    if (head > 0 && head < 1 && t < T_CLOSE + 0.05f) {
        float rate = 240 * dt, n = floorf(rate + rnd(&in->seed));
        V2 hp = ring_point(head), nr = ring_normal(head);
        float col[3];
        logo_color(in, hp.x, hp.y, col);
        for (int k = 0; k < (int)n; k++) {
            float sp = 50 + 170 * rnd(&in->seed), side = rnd(&in->seed) - 0.5f;
            V2 v = v2(nr.x * sp + nr.y * side * 120, nr.y * sp - nr.x * side * 120);
            float c[3] = { col[0] * 0.7f + 0.3f, col[1] * 0.7f + 0.3f, col[2] * 0.7f + 0.3f };
            spawn(in, hp, v, 0.35f + 0.45f * rnd(&in->seed), 1.0f + rnd(&in->seed) * 0.8f, c);
        }
        V2 hw = to_win(&view, hp);
        static const float white[3] = { 1, 1, 1 };
        draw_glow(in, hw, 3.2f * ds, 9.0f * ds, col, 0.9f);
        draw_glow(in, hw, 2.0f * ds, 0, white, 1.0f);
    }
    if (!in->burst_done && t >= T_CLOSE) {
        in->burst_done = true;
        for (int k = 0; k < 260 && in->nedge > 0; k++) {
            V2 p = in->edge_pts[hash32((uint32_t)k * 2654435761U) % (uint32_t)in->nedge];
            float dx = p.x - 320, dy = p.y - 320, l = sqrtf(dx * dx + dy * dy) + 1e-3f, sp = 70 + 230 * rnd(&in->seed);
            float col[3];
            logo_color(in, p.x, p.y, col);
            spawn(in, p, v2(dx / l * sp + (rnd(&in->seed) - 0.5f) * 60, dy / l * sp + (rnd(&in->seed) - 0.5f) * 60),
                  0.5f + 0.55f * rnd(&in->seed), 0.9f + 0.9f * rnd(&in->seed), col);
        }
    }
    for (int i = 0; i < in->nspark;) {
        Spark* s = &in->spark[i];
        s->age += dt;
        if (s->age >= s->life) {
            *s = in->spark[--in->nspark];
            continue;
        }
        if (s->puff) { // a cloud of paint: drifts, swells and thins out
            float drag = expf(-3.0f * dt), u = s->age / s->life;
            s->v.x *= drag, s->v.y *= drag;
            s->p.x += s->v.x * dt, s->p.y += s->v.y * dt;
            float al = smooth(0, 0.15f, u) * (1 - smooth(0.35f, 1, u));
            draw_glow(in, to_win(&view, s->p), 0, s->size * view.sy * (0.55f + 0.7f * u), s->col, al * 0.20f);
            i++;
            continue;
        }
        float drag = expf(-2.2f * dt);
        V2 prev = s->p;
        s->v.x *= drag, s->v.y = s->v.y * drag + 260 * dt;
        s->p.x += s->v.x * dt, s->p.y += s->v.y * dt;
        float al = 1 - s->age / s->life;
        al *= al;
        V2 a = to_win(&view, prev), b = to_win(&view, s->p);
        draw_line(in, a, b, s->size * ds, s->col, al * 0.8f, true);
        draw_glow(in, b, 0.6f * s->size * ds, 1.4f * ds, s->col, al * 0.7f);
        i++;
    }
    if (head >= 1) in->last_head = 1;

    // 8. the stage's name under the mark (they cross-fade) and four dots for where it is
    if (in->caption_w > 0) {
        int CW = in->caption_w, CH = in->caption_h;
        float base_y = view.cy + 0.60f * D;
        int lit = -1;
        for (int k = 0; k < INTRO_STAGES; k++) {
            float a = smooth(k_stage[k][0], k_stage[k][0] + 0.3f, t) * (1 - smooth(k_stage[k][1] - 0.3f, k_stage[k][1], t));
            if (a > 0.5f) lit = k;
            if (a <= 0.003f || !in->caption[k]) continue;
            int ox = (W - CW) / 2, oy = (int)lroundf(base_y - CH * 0.5f + (1 - a) * 6 * ds);
            static const float ink[3] = { 0.93f, 0.95f, 1.0f }, black[3] = { 0, 0, 0 };
            for (int y = 0; y < CH; y++)
                for (int x = 0; x < CW; x++) {
                    float sh = in->caption_shadow[k][(size_t)y * CW + x], cv = in->caption[k][(size_t)y * CW + x];
                    if (sh > 0.004f) px_over(in, ox + x, oy + y, black, sh * 0.55f * a); // readable on a light desktop
                    if (cv > 0.004f) px_over(in, ox + x, oy + y, ink, cv * a);
                }
        }
        float dots_a = smooth(0.0f, 0.3f, t) * (1 - smooth(T_CLOSE - 0.1f, T_CLOSE + 0.3f, t));
        if (dots_a > 0.01f) {
            static const float dim[3] = { 0.55f, 0.58f, 0.66f }, on[3] = { 1, 1, 1 }, black[3] = { 0, 0, 0 };
            for (int k = 0; k < INTRO_STAGES; k++) {
                V2 p = v2(W * 0.5f + (k - 1.5f) * 14 * ds, base_y + CH * 0.5f + 7 * ds);
                draw_disc(in, p, 3.6f * ds, black, dots_a * 0.35f);
                draw_disc(in, p, (k == lit ? 2.6f : 1.8f) * ds, k == lit ? on : dim, dots_a * (k <= lit ? 1.0f : 0.6f));
            }
        }
    }

    // 9. out: premultiplied BGRA, the color never above its alpha
    for (size_t i = 0, n = (size_t)W * H; i < n; i++) {
        const float* s = in->buf + i * 4;
        float a = sat(s[3]) * opacity;
        uint32_t A = (uint32_t)(a * 255 + 0.5f), px = 0;
        if (A) {
            float r = sat(s[0] * opacity), g = sat(s[1] * opacity), b = sat(s[2] * opacity);
            uint32_t R = (uint32_t)(r * 255 + 0.5f), G = (uint32_t)(g * 255 + 0.5f), B = (uint32_t)(b * 255 + 0.5f);
            if (R > A) R = A;
            if (G > A) G = A;
            if (B > A) B = A;
            px = in->rgba ? (A << 24) | (B << 16) | (G << 8) | R : (A << 24) | (R << 16) | (G << 8) | B;
        }
        in->bgra[i] = px;
    }
}

// --- The window and its thread
#ifndef _WIN32
static double now_s(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + ts.tv_nsec * 1e-9;
}

// Tlender Mobile: the frames go to TlenderActivity (introShow, introFrame with the background's opacity, introHide):
// a full-screen window of the activity over the app, the mark scaled up to the screen; a touch skips (intro_skip)
static void run_android(Intro* in) {
    bool attached;
    JNIEnv* env = tl_android_thread_env(&attached);
    jobject act = tl_android_activity();
    if (!env || !act) {
        InterlockedExchange(&g_failed, 1);
        tl_android_thread_env_end(attached);
        return;
    }
    jclass cls = (*env)->GetObjectClass(env, act);
    jmethodID show = (*env)->GetMethodID(env, cls, "introShow", "(IIF)V");
    jmethodID frame = (*env)->GetMethodID(env, cls, "introFrame", "(Ljava/nio/ByteBuffer;F)V");
    jmethodID hide = (*env)->GetMethodID(env, cls, "introHide", "()V");
    in->bgra = malloc((size_t)in->W * in->H * 4);
    jobject pixels = in->bgra ? (*env)->NewDirectByteBuffer(env, in->bgra, (jlong)in->W * in->H * 4) : NULL;
    if (!show || !frame || !hide || !pixels) {
        (*env)->ExceptionClear(env);
        InterlockedExchange(&g_failed, 1);
        free(in->bgra);
        in->bgra = NULL;
        (*env)->DeleteLocalRef(env, cls);
        tl_android_thread_env_end(attached);
        return;
    }
    in->rgba = true;
    render(in, 0, 0, 1, 1);
    (*env)->CallVoidMethod(env, act, show, (jint)in->W, (jint)in->H, (jfloat)in->ds);
    (*env)->CallVoidMethod(env, act, frame, pixels, (jfloat)1);
    double t0 = now_s(), prev = t0, fade0 = -1;
    float t_shift = 0;
    bool formed = false;
    for (;;) {
        double nw = now_s();
        float dt = (float)(nw - prev);
        prev = nw;
        if (dt > 1.0f / 20) dt = 1.0f / 20;
        if (g_skip && (float)(nw - t0) + t_shift < T_FORM) t_shift = T_FORM - (float)(nw - t0), in->burst_done = true;
        float t = (float)(nw - t0) + t_shift;
        if (!formed && t >= T_FORM) {
            formed = true;
            formed_signal();
        }
        if (fade0 < 0 && ((g_close && formed) || t > 30)) fade0 = nw;
        float opacity = 1, zoom = 1;
        if (fade0 >= 0) {
            float f = (float)(nw - fade0) / T_FADE;
            if (f >= 1) break;
            opacity = 1 - ease_out(f);
            zoom = 1 + 0.07f * f * f;
        }
        render(in, t, dt, opacity, zoom);
        (*env)->CallVoidMethod(env, act, frame, pixels, (jfloat)opacity);
        if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
        double spent = now_s() - nw;
        if (spent < 1.0 / 60) tl_sleep_seconds(1.0 / 60 - spent);
    }
    if (!formed) formed_signal();
    (*env)->CallVoidMethod(env, act, hide);
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    (*env)->DeleteLocalRef(env, pixels);
    (*env)->DeleteLocalRef(env, cls);
    tl_android_thread_env_end(attached); // Java copied the last frame: the pixels can go
    free(in->bgra);
    in->bgra = NULL;
}
#else
static LRESULT CALLBACK wnd_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    // a click or a key skips to the formed mark
    if (msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN || msg == WM_MBUTTONDOWN || msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) {
        InterlockedExchange(&g_skip, 1);
        return 0;
    }
    if (msg == WM_SETCURSOR) {
        SetCursor(LoadCursor(NULL, IDC_APPSTARTING));
        return TRUE;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

static void present(Intro* in, POINT pos) {
    SIZE size = { in->W, in->H };
    POINT zero = { 0, 0 };
    BLENDFUNCTION bf = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    HDC screen = GetDC(NULL);
    UpdateLayeredWindow(in->hwnd, screen, &pos, &size, in->mem_dc, &zero, 0, &bf, ULW_ALPHA);
    ReleaseDC(NULL, screen);
}

static double now_s(void) {
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)f.QuadPart;
}
#endif

static int intro_thread(void* arg) {
    (void)arg;
#ifdef _WIN32
    // per-monitor DPI for this thread (the process's awareness is set later by GLFW)
    typedef void*(WINAPI * SetCtx)(void*);
    typedef UINT(WINAPI * GetDpi)(void);
    HMODULE u32 = GetModuleHandleW(L"user32.dll");
    SetCtx set_ctx = u32 ? (SetCtx)(void*)GetProcAddress(u32, "SetThreadDpiAwarenessContext") : NULL;
    GetDpi get_dpi = u32 ? (GetDpi)(void*)GetProcAddress(u32, "GetDpiForSystem") : NULL;
    if (set_ctx) set_ctx((void*)(intptr_t)-4); // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
    float ds = get_dpi ? get_dpi() / 96.0f : 1.0f;
#else
    // drawn on the CPU each frame: at most 1.5x (Java scales the bitmap up to the screen's density, smoothly)
    float ds = tl_android_density() > 0 ? tl_android_density() : 1.0f;
    if (ds > 1.5f) ds = 1.5f;
#endif
    Intro* in = calloc(1, sizeof *in);
    if (!in) goto fail;
    g_in = in;
    in->ds = ds;
    in->D = (int)lroundf(360 * ds);
    in->W = (int)lroundf(in->D * 1.62f);
    in->H = (int)lroundf(in->D * 1.62f);
    in->cy = in->H * 0.45f;
    in->seed = (uint32_t)(now_s() * 1000.0);
    in->last_head = 0;
    double prep0 = now_s();
    in->buf = malloc((size_t)in->W * in->H * 4 * sizeof(float));
    if (!in->buf || !prepare(in)) goto fail;
    if (getenv("TLENDER_STARTUP_PROFILE")) printf("[abertura] (animação) preparo %.1f ms\n", (now_s() - prep0) * 1000);

    // TLENDER_INTRO_VIDEO=<folder>: every frame at 60 fps (with the fade-out half a second after it formed) over a dark
    // background, frame_0001.png ..., for a video of it; no window
    const char* video = getenv("TLENDER_INTRO_VIDEO");
    if (video && video[0]) {
        in->bgra = malloc((size_t)in->W * in->H * 4);
        uint8_t* rgba = malloc((size_t)in->W * in->H * 4);
        float fade_at = T_FORM, end = fade_at + T_FADE;
        for (int f = 0; in->bgra && rgba && f / 60.0f <= end; f++) {
            float t = f / 60.0f, op = 1, zoom = 1;
            if (t > fade_at) {
                float u = (t - fade_at) / T_FADE;
                op = 1 - ease_out(u), zoom = 1 + 0.07f * u * u;
            }
            render(in, t, 1 / 60.0f, op, zoom);
            for (size_t i = 0, n = (size_t)in->W * in->H; i < n; i++) {
                uint32_t p = in->bgra[i];
                float a = (p >> 24) / 255.0f, back = 0.08f * 255;
                rgba[i * 4 + 0] = (uint8_t)fminf(255, ((p >> 16) & 255) + back * (1 - a));
                rgba[i * 4 + 1] = (uint8_t)fminf(255, ((p >> 8) & 255) + back * (1 - a));
                rgba[i * 4 + 2] = (uint8_t)fminf(255, (p & 255) + back * (1 - a));
                rgba[i * 4 + 3] = 255;
            }
            char path[1200];
            snprintf(path, sizeof path, "%s/frame_%04d.png", video, f + 1);
            png_write_rgba(path, rgba, in->W, in->H);
        }
        free(rgba);
        free(in->bgra);
        in->bgra = NULL;
        formed_signal();
        goto done;
    }
    // TLENDER_INTRO_DUMP=<folder>: the frames at fixed times as PNG over grey and dark (checking the look), no window
    const char* dump = getenv("TLENDER_INTRO_DUMP");
    if (dump && dump[0]) {
        in->bgra = malloc((size_t)in->W * in->H * 4);
        uint8_t* rgba = malloc((size_t)in->W * in->H * 4);
        static const float shots[] = { 0.3f, 1.0f, 1.8f, 2.5f, 2.8f, 3.1f, 3.4f, 3.7f, 4.0f, 4.4f, 4.9f, 5.4f };
        int next = 0;
        for (int f = 0; in->bgra && rgba && next < (int)(sizeof shots / sizeof shots[0]); f++) {
            float t = f / 60.0f;
            render(in, t, 1 / 60.0f, 1, 1);
            if (t + 1e-4f < shots[next]) continue;
            for (int bg = 0; bg < 2; bg++) {
                float back = bg ? 0.08f : 0.55f;
                for (size_t i = 0, n = (size_t)in->W * in->H; i < n; i++) {
                    uint32_t p = in->bgra[i];
                    float a = (p >> 24) / 255.0f;
                    rgba[i * 4 + 0] = (uint8_t)fminf(255, ((p >> 16) & 255) + back * 255 * (1 - a));
                    rgba[i * 4 + 1] = (uint8_t)fminf(255, ((p >> 8) & 255) + back * 255 * (1 - a));
                    rgba[i * 4 + 2] = (uint8_t)fminf(255, (p & 255) + back * 255 * (1 - a));
                    rgba[i * 4 + 3] = 255;
                }
                char path[1200];
                snprintf(path, sizeof path, "%s/intro_%s_%04d.png", dump, bg ? "dark" : "grey", (int)lroundf(shots[next] * 1000));
                png_write_rgba(path, rgba, in->W, in->H);
            }
            next++;
        }
        free(rgba);
        free(in->bgra);
        in->bgra = NULL;
        formed_signal();
        goto done;
    }
#ifndef _WIN32
    run_android(in);
    goto done;
#else
    HINSTANCE inst = GetModuleHandleW(NULL);
    WNDCLASSEXW wc = { sizeof wc };
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = inst;
    wc.lpszClassName = L"TlenderIntro";
    wc.hCursor = LoadCursor(NULL, IDC_APPSTARTING);
    wc.hIcon = LoadIconW(inst, L"GLFW_ICON");
    RegisterClassExW(&wc);
    MONITORINFO mi = { sizeof mi };
    GetMonitorInfoW(MonitorFromPoint((POINT){ 0, 0 }, MONITOR_DEFAULTTOPRIMARY), &mi);
    POINT pos = { (mi.rcWork.left + mi.rcWork.right - in->W) / 2, (mi.rcWork.top + mi.rcWork.bottom - in->H) / 2 };
    in->hwnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST, L"TlenderIntro", L"Tlender", WS_POPUP, pos.x,
                               pos.y, in->W, in->H, NULL, NULL, inst, NULL);
    if (!in->hwnd) goto fail;
    BITMAPINFO bi = { 0 };
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = in->W;
    bi.bmiHeader.biHeight = -in->H;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void* bits = NULL;
    HDC screen = GetDC(NULL);
    in->mem_dc = CreateCompatibleDC(screen);
    in->dib = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    ReleaseDC(NULL, screen);
    if (!in->dib || !bits) goto fail;
    in->bgra = bits;
    SelectObject(in->mem_dc, in->dib);
    render(in, 0, 0, 1, 1);
    present(in, pos);
    ShowWindow(in->hwnd, SW_SHOW);
    SetForegroundWindow(in->hwnd); // its keys skip it (the main window takes the focus when it shows)

    double t0 = now_s(), prev = t0, fade0 = -1;
    float t_shift = 0;
    bool formed = false;
    for (;;) {
        MSG m;
        while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        double nw = now_s();
        float dt = (float)(nw - prev);
        prev = nw;
        if (dt > 1.0f / 20) dt = 1.0f / 20;
        if (g_skip && (float)(nw - t0) + t_shift < T_FORM) t_shift = T_FORM - (float)(nw - t0), in->burst_done = true;
        float t = (float)(nw - t0) + t_shift;
        if (!formed && t >= T_FORM) {
            formed = true;
            formed_signal();
        }
        if (fade0 < 0 && ((g_close && formed) || t > 30)) fade0 = nw;
        float opacity = 1, zoom = 1;
        if (fade0 >= 0) {
            float f = (float)(nw - fade0) / T_FADE;
            if (f >= 1) break;
            opacity = 1 - ease_out(f);
            zoom = 1 + 0.07f * f * f;
        }
        render(in, t, dt, opacity, zoom);
        present(in, pos);
        DwmFlush(); // one frame per refresh
    }
    if (!formed) formed_signal();
    DestroyWindow(in->hwnd);
    DeleteDC(in->mem_dc);
    DeleteObject(in->dib);
    UnregisterClassW(L"TlenderIntro", inst);
    goto done;
#endif
fail:
    InterlockedExchange(&g_failed, 1);
    formed_signal();
#ifdef _WIN32
    if (in && in->hwnd) DestroyWindow(in->hwnd);
#endif
done:
    if (in) {
        free(in->buf), free(in->layer), free(in->logo), free(in->kind), free(in->ring_s), free(in->wipe), free(in->rise);
        free(in->cloud), free(in->painted);
        free(in->glow), free(in->shade);
        for (int k = 0; k < INTRO_STAGES; k++) free(in->caption[k]), free(in->caption_shadow[k]);
        free(in);
    }
    g_in = NULL;
    return 0;
}

void intro_start(void) {
    if (g_thread) return;
    const char* off = getenv("TLENDER_NO_INTRO");
    if (off && off[0] && strcmp(off, "0")) return;
    AppState st;
    char path[1100];
    if (appstate_path(path, sizeof path)) {
        appstate_load(&st, path);
        if (!st.show_intro) return;
    }
#ifdef _WIN32
    g_formed = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!g_formed) return;
#endif
    g_thread = tl_thread_start(intro_thread, NULL);
}

bool intro_formed(void) {
    if (!g_thread) return true;
    if (!formed_is_set()) return false;
    InterlockedExchange(&g_close, 1); // fades out over the window that shows now
    return true;
}

void intro_shutdown(void) {
    if (!g_thread) return;
    InterlockedExchange(&g_skip, 1);
    InterlockedExchange(&g_close, 1);
    tl_thread_join(g_thread);
    g_thread = NULL;
#ifdef _WIN32
    CloseHandle(g_formed);
    g_formed = NULL;
#endif
}

// A touch on the animation's window (Tlender Mobile: TlenderActivity.nativeIntroSkip): the mark forms at once
void intro_skip(void) { InterlockedExchange(&g_skip, 1); }

#endif

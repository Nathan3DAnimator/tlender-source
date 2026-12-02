// The video editor's picture (seq_render.h): Blender's sequencer render on the CPU, rows in parallel.
#include "seq_render.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audio.h"
#include "i18n.h"
#include "image.h"
#include "platform.h"
#include "scene.h"
#include "sequencer.h"
#include "video_in.h"

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "../external/cimgui/imgui/imstb_truetype.h"

// A picture: premultiplied RGBA floats (sRGB values), top row first. px NULL: empty (transparent).
typedef struct SImg {
    int w, h;
    float* px;
} SImg;

static SImg img_new(int w, int h) {
    SImg m = { w, h, calloc((size_t)w * h * 4, sizeof(float)) };
    return m;
}
static void img_free(SImg* m) {
    free(m->px);
    m->px = NULL;
}

typedef struct Ctx {
    const Scene* s;
    const Sequencer* q;
    double fps;
    int W, H;     // the frame being made
    int RW, RH;   // the scene's resolution (what the strips' pixels and transforms refer to)
    float scale;  // W / RW
    bool wait;
    bool complete;
    int depth;    // effects of effects, adjustment layers inside adjustment layers
} Ctx;

void seq_render_size(const Scene* s, int* w, int* h) {
    const RenderSettings* r = &s->render;
    int pct = r->res_percent > 0 ? r->res_percent : 100;
    *w = r->res_x * pct / 100;
    *h = r->res_y * pct / 100;
    if (*w < 1) *w = 1;
    if (*h < 1) *h = 1;
}

bool seq_has_picture(const Sequencer* q) {
    for (int i = 0; q && i < q->strip_count; i++)
        if (seq_type_is_visual(q->strips[i].type)) return true;
    return false;
}

// Strips of this scene through a camera are the scene's own render with that camera (the cut: the importer made them
// shots, shots.h): an edit of only those renders as the scene does (F12 with the cut), not through the composition.
static bool seq_has_composite(const Sequencer* q) {
    for (int i = 0; q && i < q->strip_count; i++) {
        const SeqStrip* t = &q->strips[i];
        if (!seq_type_is_visual(t->type) || t->mute) continue;
        if (t->type == SEQ_TYPE_SCENE && !t->vis.scene[0] && t->vis.scene_input == 0) continue;
        return true;
    }
    return false;
}

bool seq_render_active(const Scene* s) { return s->use_sequencer && seq_has_composite(s->seq); }

static float srgb_to_lin(float c) { return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f); }
static float clampf01(float x) { return x < 0.0f ? 0.0f : x > 1.0f ? 1.0f : x; }

void seq_frame_flatten(const float* px, int w, int h, unsigned char* rgba, float* rgb) {
    for (size_t i = 0; i < (size_t)w * h; i++) {
        const float* p = px + i * 4;
        for (int c = 0; c < 3; c++) { // over black: the premultiplied color itself
            float v = clampf01(p[c]);
            if (rgba) rgba[i * 4 + c] = (unsigned char)(v * 255.0f + 0.5f);
            if (rgb) rgb[i * 3 + c] = v;
        }
        if (rgba) rgba[i * 4 + 3] = 255;
    }
}

// --- The strips at a frame ----------------------------------------------------------------------------------------------

static bool shown_at(const Sequencer* q, const SeqStrip* t, double frame) {
    return seq_type_is_visual(t->type) && !t->mute && t->channel >= 1 && t->channel <= SEQ_MAX_CHANNELS &&
           !q->channels[t->channel].mute && frame >= seq_strip_left(t) && frame < seq_strip_right(t);
}

static bool is_input_of(const SeqStrip* e, int i) { return e->vis.input1 == i || e->vis.input2 == i; }

// Blender's must_render_strip: strips under a Replace strip, and effects' inputs under their effect, are not rendered.
static bool must_render(const Sequencer* q, const int* shown, int n, int i) {
    const SeqStrip* t = &q->strips[i];
    bool effect_above = false;
    for (int k = 0; k < n; k++) {
        const SeqStrip* o = &q->strips[shown[k]];
        if (shown[k] == i) continue;
        if (o->vis.blend == SEQ_BLEND_REPLACE && t->channel < o->channel) return false;
        if (seq_type_is_effect(o->type) && is_input_of(o, i)) {
            if (t->channel >= o->channel) return true;
            effect_above = true;
        }
    }
    if (seq_type_is_effect(t->type) && seq_type_inputs(t->type) != 0) return true;
    return !effect_above;
}

// The content frame of a strip at a scene frame (0 .. len-1), reversed when asked
static double content_frame(const SeqStrip* t, double frame) {
    double i = floor(frame - t->start + 1e-6) + t->content_start;
    double last = t->content_start + t->len - 1.0;
    if (i < 0.0) i = 0.0;
    if (i > last) i = last;
    if (t->vis.reverse) i = last - (i - t->content_start);
    return i;
}

// --- Media --------------------------------------------------------------------------------------------------------------

// A movie's or an image sequence's frame for the strip, through an image cache entry of its own ("seq:<name>"): two
// strips of the same file show their own frames.
static const TlImage* strip_media(Ctx* c, const SeqStrip* t, double frame) {
    const SeqVisual* v = &t->vis;
    if (!v->path[0]) return NULL;
    if (t->type == SEQ_TYPE_IMAGE && v->media_kind != VIDEO_SEQUENCE) return image_cache_get(v->path);
    int kind = t->type == SEQ_TYPE_MOVIE ? VIDEO_MOVIE : VIDEO_SEQUENCE;
    double i = content_frame(t, frame);
    int number;
    if (kind == VIDEO_MOVIE) {
        double rate = v->media_fps > 0.0 && c->fps > 0.0 ? v->media_fps / c->fps : 1.0;
        number = v->media_first + (int)floor(i * rate + 1e-6);
    } else {
        number = v->media_first + (int)i;
    }
    char key[SEQ_NAME_LEN + 16];
    snprintf(key, sizeof key, "seq:%s", t->name);
    TlImage* e = image_cache_animated_entry(key, kind);
    if (!e) return NULL;
    if (!video_in_show(v->path, kind, number, c->wait, e) && e->anim_frame != number) c->complete = false;
    return e->texels ? e : NULL;
}

// An image's texels (bottom row first, straight sRGB 8-bit) as a premultiplied picture, top row first
static SImg image_picture(const TlImage* im) {
    SImg m = { 0, 0, NULL };
    if (!im || !im->texels || im->width < 1 || im->height < 1) return m;
    m = img_new(im->width, im->height);
    if (!m.px) return m;
    for (int y = 0; y < im->height; y++) {
        const uint32_t* row = im->texels + (size_t)(im->height - 1 - y) * im->width;
        float* o = m.px + (size_t)y * im->width * 4;
        for (int x = 0; x < im->width; x++) {
            uint32_t p = row[x];
            float a = (float)(p >> 24) / 255.0f;
            o[x * 4 + 0] = (float)(p & 255) / 255.0f * a;
            o[x * 4 + 1] = (float)((p >> 8) & 255) / 255.0f * a;
            o[x * 4 + 2] = (float)((p >> 16) & 255) / 255.0f * a;
            o[x * 4 + 3] = a;
        }
    }
    return m;
}

// --- Text (Blender's text strip: stb_truetype with the system's font) --------------------------------------------------

static stbtt_fontinfo g_font;
static unsigned char* g_font_data;
static int g_font_state; // 0 not tried, 1 loaded, -1 none

static bool font_ready(void) {
    if (g_font_state) return g_font_state > 0;
    g_font_state = -1;
    static const char* const paths[] = { "C:\\Windows\\Fonts\\segoeui.ttf", "C:\\Windows\\Fonts\\arial.ttf",
                                         "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf" };
    for (size_t i = 0; i < sizeof paths / sizeof paths[0] && g_font_state < 0; i++) {
        FILE* f = tl_fopen(paths[i], "rb");
        if (!f) continue;
        fseek(f, 0, SEEK_END);
        long n = ftell(f);
        fseek(f, 0, SEEK_SET);
        unsigned char* d = n > 0 ? malloc((size_t)n) : NULL;
        bool ok = d && fread(d, 1, (size_t)n, f) == (size_t)n;
        fclose(f);
        if (ok && stbtt_InitFont(&g_font, d, stbtt_GetFontOffsetForIndex(d, 0))) {
            g_font_data = d;
            g_font_state = 1;
        } else {
            free(d);
        }
    }
    return g_font_state > 0;
}

static int utf8_next(const char** p) {
    const unsigned char* s = (const unsigned char*)*p;
    int c = *s++, extra = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    if (extra) c &= 0x3F >> extra;
    for (int k = 0; k < extra && (*s & 0xC0) == 0x80; k++) c = (c << 6) | (*s++ & 0x3F);
    *p = (const char*)s;
    return c;
}

static float text_width(const char* a, const char* b, float fs) {
    float w = 0.0f;
    int prev = 0;
    for (const char* p = a; p < b;) {
        int c = utf8_next(&p);
        int adv, lsb;
        stbtt_GetCodepointHMetrics(&g_font, c, &adv, &lsb);
        if (prev) w += fs * (float)stbtt_GetCodepointKernAdvance(&g_font, prev, c);
        w += fs * (float)adv;
        prev = c;
    }
    return w;
}

// The lines of a text: by its newlines, then wrapped at spaces to wrap_px (0: no wrapping)
typedef struct TLine {
    const char *a, *b;
} TLine;
static int text_lines(const char* text, float fs, float wrap_px, TLine* out, int cap) {
    int n = 0;
    const char* p = text;
    while (n < cap) {
        const char* e = strchr(p, '\n');
        if (!e) e = p + strlen(p);
        const char* a = p;
        while (wrap_px > 0.0f && a < e && n < cap - 1 && text_width(a, e, fs) > wrap_px) {
            const char* cut = NULL; // the last space that keeps the line in
            for (const char* s = a; s < e; s++)
                if (*s == ' ' && text_width(a, s, fs) <= wrap_px) cut = s;
            if (!cut) break;
            out[n].a = a;
            out[n++].b = cut;
            a = cut + 1;
        }
        out[n].a = a;
        out[n++].b = e;
        if (!*e) break;
        p = e + 1;
    }
    return n;
}

float* seq_text_mask(const char* text, float size, float wrap_px, int* w, int* h) {
    *w = *h = 0;
    if (!text || !text[0] || size < 1.0f || !font_ready()) return NULL;
    float fs = stbtt_ScaleForPixelHeight(&g_font, size);
    int asc, desc, gap;
    stbtt_GetFontVMetrics(&g_font, &asc, &desc, &gap);
    float line_h = fs * (float)(asc - desc + gap);
    TLine lines[64];
    int nl = text_lines(text, fs, wrap_px, lines, 64);
    float bw = 1.0f;
    for (int i = 0; i < nl; i++) bw = fmaxf(bw, text_width(lines[i].a, lines[i].b, fs));
    int W = (int)ceilf(bw) + 2, H = (int)ceilf(line_h * (float)nl) + 2;
    float* m = calloc((size_t)W * H, sizeof(float));
    if (!m) return NULL;
    for (int i = 0; i < nl; i++) {
        float lw = text_width(lines[i].a, lines[i].b, fs);
        float x = 1.0f + (bw - lw) * 0.5f; // each line centered in the block (Blender's alignment follows the anchor)
        float base = 1.0f + line_h * (float)i + fs * (float)asc;
        int prev = 0;
        for (const char* p = lines[i].a; p < lines[i].b;) {
            int c = utf8_next(&p);
            if (prev) x += fs * (float)stbtt_GetCodepointKernAdvance(&g_font, prev, c);
            int adv, lsb, x0, y0, x1, y1;
            stbtt_GetCodepointHMetrics(&g_font, c, &adv, &lsb);
            float sx = x - floorf(x);
            stbtt_GetCodepointBitmapBoxSubpixel(&g_font, c, fs, fs, sx, 0.0f, &x0, &y0, &x1, &y1);
            int gw = x1 - x0, gh = y1 - y0;
            if (gw > 0 && gh > 0) {
                unsigned char* g = malloc((size_t)gw * gh);
                if (g) {
                    stbtt_MakeCodepointBitmapSubpixel(&g_font, g, gw, gh, gw, fs, fs, sx, 0.0f, c);
                    int ox = (int)floorf(x) + x0, oy = (int)floorf(base) + y0;
                    for (int yy = 0; yy < gh; yy++)
                        for (int xx = 0; xx < gw; xx++) {
                            int X = ox + xx, Y = oy + yy;
                            if (X < 0 || Y < 0 || X >= W || Y >= H) continue;
                            float v = (float)g[yy * gw + xx] / 255.0f;
                            float* d = &m[(size_t)Y * W + X];
                            *d = *d + v - *d * v; // overlapping glyphs: union
                        }
                    free(g);
                }
            }
            x += fs * (float)adv;
            prev = c;
        }
    }
    *w = W;
    *h = H;
    return m;
}

// "over" of a premultiplied color with coverage cov into d
static void put_over(float* d, const float col[4], float cov) {
    float a = col[3] * cov;
    for (int k = 0; k < 3; k++) d[k] = col[k] * a + d[k] * (1.0f - a);
    d[3] = a + d[3] * (1.0f - a);
}

// The text strip's picture at frame size: box, shadow, text, at its location by its anchor
static SImg text_picture(Ctx* c, const SeqVisual* v) {
    SImg m = img_new(c->W, c->H);
    int tw, th;
    float size = v->font_size * c->scale;
    float* mask = m.px ? seq_text_mask(v->text, size, v->wrap_width * (float)c->W, &tw, &th) : NULL;
    if (!mask) return m;
    float px = v->location[0] * (float)c->W, py = (1.0f - v->location[1]) * (float)c->H; // y down
    float x0 = v->anchor_x == SEQ_ANCHOR_START ? px : v->anchor_x == SEQ_ANCHOR_END ? px - (float)tw : px - (float)tw * 0.5f;
    float y0 = v->anchor_y == SEQ_ANCHOR_START ? py : v->anchor_y == SEQ_ANCHOR_END ? py - (float)th : py - (float)th * 0.5f;
    int X0 = (int)floorf(x0 + 0.5f), Y0 = (int)floorf(y0 + 0.5f);
    if (v->box) {
        int mg = (int)(v->box_margin * (float)c->W + 0.5f);
        for (int y = Y0 - mg; y < Y0 + th + mg; y++)
            for (int x = X0 - mg; x < X0 + tw + mg; x++)
                if (x >= 0 && y >= 0 && x < c->W && y < c->H) put_over(&m.px[((size_t)y * c->W + x) * 4], v->box_color, 1.0f);
    }
    int pass_n = v->shadow ? 2 : 1;
    for (int pass = 0; pass < pass_n; pass++) {
        bool shadow = v->shadow && pass == 0;
        int dx = shadow ? (int)roundf(size * 0.04f) : 0, dy = shadow ? (int)roundf(size * 0.06f) : 0;
        const float* col = shadow ? v->shadow_color : v->color;
        for (int y = 0; y < th; y++)
            for (int x = 0; x < tw; x++) {
                float cov = mask[(size_t)y * tw + x];
                int X = X0 + x + dx, Y = Y0 + y + dy;
                if (cov <= 0.0f || X < 0 || Y < 0 || X >= c->W || Y >= c->H) continue;
                put_over(&m.px[((size_t)Y * c->W + X) * 4], col, cov);
            }
    }
    free(mask);
    return m;
}

// --- Transform (crop, fit, offset / scale / rotation around the origin, mirror) -----------------------------------------

typedef struct XformJob {
    const SImg* src;
    SImg* dst;
    double m[4], cx, cy, px, py, u0, v0; // frame (y up, from the middle) -> source: m (mirror(X - c) - p) + (u0, v0)
    int crop[4];
    bool flip_x, flip_y;
} XformJob;

static void sample(const SImg* s, double x, double y, const int crop[4], float out[4]) {
    // x, y in source pixels (top row 0); bilinear, transparent outside the cropped picture
    double fx = x - 0.5, fy = y - 0.5;
    int x0 = (int)floor(fx), y0 = (int)floor(fy);
    float tx = (float)(fx - x0), ty = (float)(fy - y0);
    out[0] = out[1] = out[2] = out[3] = 0.0f;
    for (int k = 0; k < 4; k++) {
        int xi = x0 + (k & 1), yi = y0 + (k >> 1);
        if (xi < crop[0] || xi >= s->w - crop[1] || yi < crop[2] || yi >= s->h - crop[3]) continue;
        float w = ((k & 1) ? tx : 1.0f - tx) * ((k >> 1) ? ty : 1.0f - ty);
        const float* p = s->px + ((size_t)yi * s->w + xi) * 4;
        for (int c = 0; c < 4; c++) out[c] += p[c] * w;
    }
}

static void xform_row(void* arg, int y) {
    XformJob* j = arg;
    const SImg* s = j->src;
    float* o = j->dst->px + (size_t)y * j->dst->w * 4;
    double Y0 = (double)j->dst->h * 0.5 - (y + 0.5);
    for (int x = 0; x < j->dst->w; x++) {
        double X = (x + 0.5) - (double)j->dst->w * 0.5, Y = Y0;
        if (j->flip_x) X = -X; // Blender mirrors the placed picture around the frame's middle (after the transform)
        if (j->flip_y) Y = -Y;
        X -= j->cx + j->px;
        Y -= j->cy + j->py;
        double u = j->m[0] * X + j->m[1] * Y + j->u0, v = j->m[2] * X + j->m[3] * Y + j->v0; // from its middle, y up
        sample(s, u + s->w * 0.5, s->h * 0.5 - v, j->crop, o + x * 4);
    }
}

// The strip's picture placed in the frame (Blender's image_transform): X = M(C + P + R S (L - P)) with L the
// picture's point from its middle (frame pixels, y up), P the origin from the middle, C the offset and M the mirror around
// the frame's middle (measured: Blender mirrors after the transform); inverted here per frame pixel. generated: made at frame size already (colors, text, effects, adjustment layers): fit 1.
static SImg place(Ctx* c, const SeqVisual* v, SImg* src, bool generated) {
    SImg out = { 0, 0, NULL };
    if (!src->px) return out;
    // source pixels -> frame pixels: a media's pixel is a pixel of the scene's resolution (the fit chosen when it was added
    // is in its scale, seq_fit_scale)
    double kx = generated ? 1.0 : c->scale, ky = kx;
    bool identity = kx == 1.0 && ky == 1.0 && v->offset[0] == 0.0f && v->offset[1] == 0.0f && v->scale[0] == 1.0f &&
                    v->scale[1] == 1.0f && v->rotation == 0.0f && !v->flip_x && !v->flip_y && !v->crop[0] && !v->crop[1] &&
                    !v->crop[2] && !v->crop[3] && src->w == c->W && src->h == c->H;
    if (identity) {
        out = *src;
        src->px = NULL;
        return out;
    }
    out = img_new(c->W, c->H);
    if (!out.px) return out;
    double sx = v->scale[0] != 0.0f ? v->scale[0] : 1e-6, sy = v->scale[1] != 0.0f ? v->scale[1] : 1e-6;
    double a = v->rotation * 3.14159265358979 / 180.0, ca = cos(a), sa = sin(a); // counter-clockwise
    double px = (v->origin[0] - 0.5) * src->w * kx, py = (v->origin[1] - 0.5) * src->h * ky;
    XformJob j;
    j.src = src;
    j.dst = &out;
    j.cx = v->offset[0] * c->scale; // X - C, mirrored, - P
    j.cy = v->offset[1] * c->scale;
    j.px = px;
    j.py = py;
    j.m[0] = ca / (sx * kx); // S^-1 R^-1, then to source pixels
    j.m[1] = sa / (sx * kx);
    j.m[2] = -sa / (sy * ky);
    j.m[3] = ca / (sy * ky);
    j.u0 = px / kx; // + P
    j.v0 = py / ky;
    memcpy(j.crop, v->crop, sizeof j.crop);
    j.flip_x = v->flip_x;
    j.flip_y = v->flip_y;
    tl_parallel_for(out.h, xform_row, &j);
    return out;
}

// Saturation and multiply (Blender's color settings), on the premultiplied colors
static void rgb_to_hsv3(const float* c, float* h, float* s, float* v);
static void hsv_to_rgb3(float h, float s, float v, float* c);

// (Blender's IMB_saturation: the HSV saturation scaled, on the straight colors; then the multiplier)
static void color_settings(SImg* m, const SeqVisual* v) {
    if (!m->px || (v->saturation == 1.0f && v->multiply == 1.0f)) return;
    for (size_t i = 0; i < (size_t)m->w * m->h; i++) {
        float* p = m->px + i * 4;
        if (p[3] <= 0.0f) continue;
        float s[3] = { p[0] / p[3], p[1] / p[3], p[2] / p[3] }, h, sat, val;
        if (v->saturation != 1.0f) {
            rgb_to_hsv3(s, &h, &sat, &val);
            hsv_to_rgb3(h, clampf01(sat * v->saturation), val, s);
        }
        for (int c = 0; c < 3; c++) p[c] = s[c] * v->multiply * p[3];
    }
}

// --- Blend modes (Blender's IMB_blend_color_float on straight colors: bg a, fg b) ---------------------------------------

static void rgb_to_hsv3(const float* c, float* h, float* s, float* v) {
    float mx = fmaxf(c[0], fmaxf(c[1], c[2])), mn = fminf(c[0], fminf(c[1], c[2])), d = mx - mn;
    *v = mx;
    *s = mx > 0.0f ? d / mx : 0.0f;
    if (d <= 0.0f) {
        *h = 0.0f;
        return;
    }
    float hh = mx == c[0] ? (c[1] - c[2]) / d : mx == c[1] ? 2.0f + (c[2] - c[0]) / d : 4.0f + (c[0] - c[1]) / d;
    hh /= 6.0f;
    *h = hh < 0.0f ? hh + 1.0f : hh;
}
static void hsv_to_rgb3(float h, float s, float v, float* c) {
    float hh = (h - floorf(h)) * 6.0f;
    int i = (int)hh;
    float f = hh - (float)i, p = v * (1.0f - s), q = v * (1.0f - s * f), t = v * (1.0f - s * (1.0f - f));
    float r[6][3] = { { v, t, p }, { q, v, p }, { p, v, t }, { p, q, v }, { t, p, v }, { v, p, q } };
    memcpy(c, r[i % 6], sizeof r[0]);
}

static void blend_rgb(int mode, const float* a, const float* b, float* r) {
    if (mode >= SEQ_BLEND_HUE && mode <= SEQ_BLEND_VALUE) {
        float ha, sa, va, hb, sb, vb;
        rgb_to_hsv3(a, &ha, &sa, &va);
        rgb_to_hsv3(b, &hb, &sb, &vb);
        if (mode == SEQ_BLEND_HUE && sb > 0.0f) hsv_to_rgb3(hb, sa, va, r);
        else if (mode == SEQ_BLEND_SATURATION && sa > 0.0f) hsv_to_rgb3(ha, sb, va, r);
        else if (mode == SEQ_BLEND_COLOR && sb > 0.0f) hsv_to_rgb3(hb, sb, va, r);
        else if (mode == SEQ_BLEND_VALUE) hsv_to_rgb3(ha, sa, vb, r);
        else memcpy(r, a, sizeof(float) * 3);
        return;
    }
    for (int c = 0; c < 3; c++) {
        float x = a[c], y = b[c], o;
        switch (mode) {
        case SEQ_BLEND_DARKEN: o = fminf(x, y); break;
        case SEQ_BLEND_MULTIPLY: o = x * y; break;
        case SEQ_BLEND_BURN: o = y <= 0.0f ? 0.0f : fmaxf(1.0f - (1.0f - x) / y, 0.0f); break;
        case SEQ_BLEND_LINEAR_BURN: o = fmaxf(x + y - 1.0f, 0.0f); break;
        case SEQ_BLEND_LIGHTEN: o = fmaxf(x, y); break;
        case SEQ_BLEND_SCREEN: o = 1.0f - (1.0f - x) * (1.0f - y); break;
        case SEQ_BLEND_DODGE: o = y >= 1.0f ? 1.0f : fminf(x / (1.0f - y), 1.0f); break;
        case SEQ_BLEND_ADD: o = x + y; break;
        case SEQ_BLEND_OVERLAY: o = x > 0.5f ? 1.0f - (1.0f - 2.0f * (x - 0.5f)) * (1.0f - y) : 2.0f * x * y; break;
        case SEQ_BLEND_SOFT_LIGHT: o = (1.0f - x) * x * y + x * (1.0f - (1.0f - x) * (1.0f - y)); break;
        case SEQ_BLEND_HARD_LIGHT: o = y > 0.5f ? 1.0f - (1.0f - 2.0f * (y - 0.5f)) * (1.0f - x) : 2.0f * x * y; break;
        case SEQ_BLEND_VIVID_LIGHT:
            if (y >= 1.0f) o = x > 0.0f ? 1.0f : 0.0f;
            else if (y <= 0.0f) o = x < 1.0f ? 0.0f : 1.0f;
            else if (y > 0.5f) o = fminf(x / (2.0f * (1.0f - y)), 1.0f);
            else o = fmaxf(1.0f - (1.0f - x) / (2.0f * y), 0.0f);
            break;
        case SEQ_BLEND_LINEAR_LIGHT: o = clampf01(x + 2.0f * y - 1.0f); break;
        case SEQ_BLEND_PIN_LIGHT: o = y > 0.5f ? fmaxf(x, 2.0f * (y - 0.5f)) : fminf(x, 2.0f * y); break;
        case SEQ_BLEND_DIFFERENCE: o = fabsf(x - y); break;
        case SEQ_BLEND_EXCLUSION: o = x + y - 2.0f * x * y; break;
        case SEQ_BLEND_SUBTRACT: o = fmaxf(x - y, 0.0f); break;
        default: o = y; break;
        }
        r[c] = o;
    }
}

typedef struct BlendJob {
    float* bg;
    const float* fg;
    int w, mode;
    float op;
} BlendJob;

// Straight <-> premultiplied (Blender mixes 8-bit pictures, the usual movies and images, on straight colors: a cross
// over a transparent part keeps the color and fades the alpha)
static void unpremul(const float* p, float* s) {
    float inv = p[3] > 0.0f ? 1.0f / p[3] : 0.0f;
    s[0] = p[0] * inv, s[1] = p[1] * inv, s[2] = p[2] * inv, s[3] = p[3];
}
static void premul(const float* s, float* p) { p[0] = s[0] * s[3], p[1] = s[1] * s[3], p[2] = s[2] * s[3], p[3] = s[3]; }

// Blender's cross (every channel straight) and gamma cross (gamma 2 on the premultiplied channels:
// ((1 - f) sqrt(a) + f sqrt(b))^2), both measured against its render
static void cross_px(float* d, const float* f, float fac, bool gamma) {
    if (gamma) {
        for (int c = 0; c < 4; c++) {
            float x = (1.0f - fac) * sqrtf(fmaxf(d[c], 0.0f)) + fac * sqrtf(fmaxf(f[c], 0.0f));
            d[c] = x * x;
        }
        return;
    }
    float a[4], b[4], r[4];
    unpremul(d, a);
    unpremul(f, b);
    for (int c = 0; c < 4; c++) r[c] = a[c] * (1.0f - fac) + b[c] * fac;
    premul(r, d);
}

static void blend_px(int mode, float* d, const float* f, float op) {
    switch (mode) {
    case SEQ_BLEND_REPLACE:
    case SEQ_BLEND_CROSS:
        cross_px(d, f, op, false);
        return;
    case SEQ_BLEND_ALPHA_OVER: {
        float k = 1.0f - f[3] * op;
        for (int c = 0; c < 4; c++) d[c] = f[c] * op + d[c] * k;
        return;
    }
    case SEQ_BLEND_ALPHA_UNDER: {
        float k = (1.0f - d[3]) * op;
        for (int c = 0; c < 4; c++) d[c] = d[c] + f[c] * k;
        return;
    }
    case SEQ_BLEND_GAMMA_CROSS:
        cross_px(d, f, op, true);
        return;
    default: {
        // the color blends: on straight colors, by the strip's alpha times its opacity; the alpha stays the one below
        float t = f[3] * op;
        if (t <= 0.0f || d[3] <= 0.0f) return;
        float a[3], b[3], r[3];
        for (int c = 0; c < 3; c++) {
            a[c] = d[c] / d[3];
            b[c] = f[3] > 0.0f ? f[c] / f[3] : 0.0f;
        }
        blend_rgb(mode, a, b, r);
        for (int c = 0; c < 3; c++) d[c] = (a[c] * (1.0f - t) + r[c] * t) * d[3];
        return;
    }
    }
}

static void blend_row(void* arg, int y) {
    BlendJob* j = arg;
    float* d = j->bg + (size_t)y * j->w * 4;
    const float* f = j->fg + (size_t)y * j->w * 4;
    for (int x = 0; x < j->w; x++) blend_px(j->mode, d + x * 4, f + x * 4, j->op);
}

static void blend_into(SImg* bg, const SImg* fg, int mode, float op) {
    if (!fg->px || op <= 0.0f) {
        if (mode == SEQ_BLEND_REPLACE && op > 0.0f) memset(bg->px, 0, (size_t)bg->w * bg->h * 4 * sizeof(float));
        return;
    }
    BlendJob j = { bg->px, fg->px, bg->w, mode, clampf01(op) };
    tl_parallel_for(bg->h, blend_row, &j);
}

// --- Effects --------------------------------------------------------------------------------------------------------------

static SImg render_stack(Ctx* c, double frame, int below_channel);
static SImg render_strip(Ctx* c, int i, double frame);

// Blender's seq_effect_fader_calc: 0 -> 1 over the strip (use_default_fade), else the strip's factor
static float effect_fac(const SeqStrip* e, double frame) {
    if (!e->vis.default_fade) return e->vis.effect_fac;
    double len = seq_strip_right(e) - seq_strip_left(e);
    return len > 0.0 ? clampf01((float)((frame - seq_strip_left(e)) / len)) : 1.0f;
}

static void gauss_blur(SImg* m, float sigma_x, float sigma_y) {
    for (int axis = 0; axis < 2; axis++) {
        float sg = axis ? sigma_y : sigma_x;
        if (sg < 0.3f) continue;
        int r = (int)ceilf(sg * 3.0f);
        float* k = malloc(sizeof(float) * (size_t)(2 * r + 1));
        float* tmp = malloc(sizeof(float) * (size_t)m->w * m->h * 4);
        if (!k || !tmp) {
            free(k);
            free(tmp);
            return;
        }
        float sum = 0.0f;
        for (int i = -r; i <= r; i++) sum += k[i + r] = expf(-(float)(i * i) / (2.0f * sg * sg));
        for (int i = 0; i <= 2 * r; i++) k[i] /= sum;
        for (int y = 0; y < m->h; y++)
            for (int x = 0; x < m->w; x++) {
                float acc[4] = { 0, 0, 0, 0 };
                for (int i = -r; i <= r; i++) {
                    int xx = axis ? x : x + i, yy = axis ? y + i : y;
                    if (xx < 0 || yy < 0 || xx >= m->w || yy >= m->h) continue; // transparent outside (Blender's)
                    const float* p = m->px + ((size_t)yy * m->w + xx) * 4;
                    for (int c = 0; c < 4; c++) acc[c] += p[c] * k[i + r];
                }
                memcpy(tmp + ((size_t)y * m->w + x) * 4, acc, sizeof acc);
            }
        free(m->px);
        m->px = tmp;
        free(k);
    }
}

// The wipe's mask at a pixel (0: input 1, 1: input 2): Blender's wipe types (measured against its render: Single at
// angle 0 comes down from the top, Double opens a band from the middle line, Iris a circle from the middle, Clock
// sweeps counter-clockwise from 3 o'clock), the blur as a soft edge
static float wipe_mask(const SeqVisual* v, float fac, float x, float y, int W, int H) {
    const float pi = 3.14159265f;
    float nx = (x / (float)W - 0.5f) * (float)W / (float)H, ny = 0.5f - y / (float)H, aspect = (float)W / (float)H;
    float a = v->wipe_angle * pi / 180.0f;
    float blur = fmaxf(v->wipe_blur, 1e-4f), pos;
    switch (v->wipe_type) {
    case SEQ_WIPE_DOUBLE: // 0 on the middle line, 1 at the frame's edge
        pos = fabsf(ny * cosf(a) - nx * sinf(a)) / (0.5f * (fabsf(cosf(a)) + fabsf(sinf(a)) * aspect));
        break;
    case SEQ_WIPE_IRIS:
        pos = sqrtf(nx * nx + ny * ny) / sqrtf(0.25f * aspect * aspect + 0.25f);
        break;
    case SEQ_WIPE_CLOCK: {
        float ang = atan2f(ny, nx) - a;
        ang = fmodf(ang, 2.0f * pi);
        if (ang < 0.0f) ang += 2.0f * pi;
        pos = ang / (2.0f * pi);
        break;
    }
    default: { // 0 at the top edge (angle 0), 1 at the bottom one
        float ext = 0.5f * (fabsf(cosf(a)) + fabsf(sinf(a)) * aspect);
        pos = (ext - (ny * cosf(a) - nx * sinf(a))) / (2.0f * ext);
        break;
    }
    }
    float t = v->wipe_out ? 1.0f - fac : fac; // Out: the other way
    float edge = t * (1.0f + blur) - blur * 0.5f; // the edge sweeps from -blur/2 to 1 + blur/2
    float m = clampf01((edge - pos) / blur + 0.5f);
    return v->wipe_out ? 1.0f - m : m;
}

static SImg effect_picture(Ctx* c, int i, double frame) {
    const SeqStrip* e = &c->q->strips[i];
    const SeqVisual* v = &e->vis;
    float fac = effect_fac(e, frame);
    if (e->type == SEQ_TYPE_MULTICAM) {
        int src = v->multicam_source;
        if (src < 1 || src >= e->channel) return img_new(c->W, c->H);
        return render_stack(c, frame, src + 1);
    }
    if (e->type == SEQ_TYPE_SPEED) { // the input at its own time: from its start, at the speed
        if (v->input1 < 0) return img_new(c->W, c->H);
        const SeqStrip* in = &c->q->strips[v->input1];
        double f = seq_strip_left(in) + (frame - seq_strip_left(e)) * v->speed_factor;
        return render_strip(c, v->input1, f);
    }
    SImg A = v->input1 >= 0 ? render_strip(c, v->input1, frame) : img_new(c->W, c->H);
    if (!A.px) A = img_new(c->W, c->H);
    if (e->type == SEQ_TYPE_BLUR) {
        gauss_blur(&A, v->blur_size[0] * c->scale / 3.0f, v->blur_size[1] * c->scale / 3.0f);
        return A;
    }
    if (e->type == SEQ_TYPE_GLOW) {
        SImg g = img_new(c->W, c->H);
        if (!g.px) return A;
        for (size_t p = 0; p < (size_t)c->W * c->H; p++)
            for (int k = 0; k < 3; k++) {
                float x = (A.px[p * 4 + k] - v->glow_threshold) * v->glow_boost;
                g.px[p * 4 + k] = x > 0.0f ? fminf(x, v->glow_clamp) : 0.0f;
            }
        for (size_t p = 0; p < (size_t)c->W * c->H; p++) g.px[p * 4 + 3] = fmaxf(g.px[p * 4], fmaxf(g.px[p * 4 + 1], g.px[p * 4 + 2]));
        float sigma = v->glow_size * (float)c->W / 100.0f / 3.0f;
        gauss_blur(&g, sigma, sigma);
        if (v->glow_only) {
            img_free(&A);
            return g;
        }
        for (size_t p = 0; p < (size_t)c->W * c->H * 4; p++) A.px[p] += g.px[p];
        for (size_t p = 0; p < (size_t)c->W * c->H; p++) A.px[p * 4 + 3] = clampf01(A.px[p * 4 + 3]);
        img_free(&g);
        return A;
    }
    SImg B = v->input2 >= 0 ? render_strip(c, v->input2, frame) : img_new(c->W, c->H);
    if (!B.px) B = img_new(c->W, c->H);
    if (!A.px || !B.px) {
        img_free(&B);
        return A;
    }
    size_t n = (size_t)c->W * c->H;
    for (size_t p = 0; p < n; p++) {
        float* a = A.px + p * 4;
        const float* b = B.px + p * 4;
        float sa[4], sb[4]; // straight (Blender's byte effects)
        switch (e->type) {
        case SEQ_TYPE_CROSS: cross_px(a, b, fac, false); break;
        case SEQ_TYPE_GAMMA_CROSS: cross_px(a, b, fac, true); break;
        case SEQ_TYPE_WIPE: cross_px(a, b, wipe_mask(v, fac, (float)(p % c->W) + 0.5f, (float)(p / c->W) + 0.5f, c->W, c->H), false); break;
        case SEQ_TYPE_ADD: // input 1 + input 2 by its alpha and the factor; the alpha of input 1
        case SEQ_TYPE_SUBTRACT:
        case SEQ_TYPE_MULTIPLY:
            unpremul(a, sa);
            unpremul(b, sb);
            for (int k = 0; k < 3; k++)
                sa[k] = e->type == SEQ_TYPE_ADD        ? sa[k] + fac * sb[3] * sb[k]
                        : e->type == SEQ_TYPE_SUBTRACT ? fmaxf(sa[k] - fac * sb[3] * sb[k], 0.0f)
                                                       : sa[k] * (1.0f + fac * (sb[k] - 1.0f));
            if (e->type == SEQ_TYPE_MULTIPLY) sa[3] *= 1.0f + fac * (sb[3] - 1.0f);
            premul(sa, a);
            break;
        case SEQ_TYPE_ALPHA_OVER: { // input 1 over input 2, input 1 by the factor (Blender's)
            float kk = 1.0f - a[3] * fac;
            for (int k = 0; k < 4; k++) a[k] = a[k] * fac + b[k] * kk;
            break;
        }
        case SEQ_TYPE_ALPHA_UNDER: { // input 1 under input 2
            float kk = (1.0f - b[3]) * fac;
            for (int k = 0; k < 4; k++) a[k] = b[k] + a[k] * kk;
            break;
        }
        case SEQ_TYPE_COLOR_MIX: blend_px(v->mix_blend, a, b, v->mix_factor * fac); break;
        default: break;
        }
    }
    img_free(&B);
    return A;
}

// --- Strips and the stack -----------------------------------------------------------------------------------------------

// A strip's picture in the frame at `frame`: its content, placed, with its color settings (no blend yet)
static SImg render_strip(Ctx* c, int i, double frame) {
    SImg none = { 0, 0, NULL };
    if (i < 0 || i >= c->q->strip_count || c->depth > 16) return none;
    const SeqStrip* t = &c->q->strips[i];
    const SeqVisual* v = &t->vis;
    c->depth++;
    SImg src = none;
    bool generated = true;
    switch (t->type) {
    case SEQ_TYPE_MOVIE:
    case SEQ_TYPE_IMAGE:
        src = image_picture(strip_media(c, t, frame));
        generated = false;
        break;
    case SEQ_TYPE_COLOR:
        src = img_new(c->W, c->H);
        for (size_t p = 0; src.px && p < (size_t)c->W * c->H; p++) {
            float a = v->color[3];
            src.px[p * 4 + 0] = v->color[0] * a;
            src.px[p * 4 + 1] = v->color[1] * a;
            src.px[p * 4 + 2] = v->color[2] * a;
            src.px[p * 4 + 3] = a;
        }
        break;
    case SEQ_TYPE_TEXT: src = text_picture(c, v); break;
    case SEQ_TYPE_ADJUSTMENT: src = render_stack(c, frame, t->channel); break;
    case SEQ_TYPE_META: // what its strips make, at their frame (they move with the meta)
        if (t->meta) {
            const Sequencer* outer = c->q;
            c->q = t->meta;
            src = render_stack(c, frame - seq_meta_shift(t), SEQ_MAX_CHANNELS + 1);
            c->q = outer;
        }
        break;
    default:
        if (seq_type_is_effect(t->type)) src = effect_picture(c, i, frame);
        break;
    }
    SImg out = place(c, v, &src, generated);
    img_free(&src);
    color_settings(&out, v);
    c->depth--;
    return out;
}

static int by_channel(const void* a, const void* b, void* q) {
    const Sequencer* s = q;
    return s->strips[*(const int*)a].channel - s->strips[*(const int*)b].channel;
}

// What the channels under `below_channel` make at a frame (SEQ_MAX_CHANNELS + 1: everything)
static SImg render_stack(Ctx* c, double frame, int below_channel) {
    SImg out = img_new(c->W, c->H);
    if (!out.px) return out;
    const Sequencer* q = c->q;
    int* shown = malloc(sizeof(int) * (size_t)(q->strip_count ? q->strip_count : 1));
    int n = 0;
    for (int i = 0; shown && i < q->strip_count; i++)
        if (q->strips[i].channel < below_channel && shown_at(q, &q->strips[i], frame)) shown[n++] = i;
    // by channel (a handful of strips: insertion sort)
    for (int a = 1; a < n; a++)
        for (int b = a; b > 0 && by_channel(&shown[b - 1], &shown[b], (void*)q) > 0; b--) {
            int t = shown[b];
            shown[b] = shown[b - 1];
            shown[b - 1] = t;
        }
    for (int k = 0; k < n; k++) {
        int i = shown[k];
        if (!must_render(q, shown, n, i)) continue;
        const SeqStrip* t = &q->strips[i];
        SImg m = render_strip(c, i, frame);
        float op = seq_strip_opacity_at(t, frame);
        if (t->vis.blend == SEQ_BLEND_REPLACE && op < 1.0f) // nothing under it is rendered: it fades over opaque black
            for (size_t p = 0; p < (size_t)c->W * c->H; p++) out.px[p * 4 + 0] = out.px[p * 4 + 1] = out.px[p * 4 + 2] = 0.0f, out.px[p * 4 + 3] = 1.0f;
        blend_into(&out, &m, t->vis.blend, op);
        img_free(&m);
    }
    free(shown);
    return out;
}

bool seq_render_frame(const Scene* s, double frame, const SeqRenderOptions* o, float* out) {
    memset(out, 0, (size_t)o->width * o->height * 4 * sizeof(float));
    if (!s->seq) return true;
    Ctx c;
    memset(&c, 0, sizeof c);
    c.s = s;
    c.q = s->seq;
    c.fps = s->fps > 0.0f ? s->fps : 24.0;
    c.W = o->width;
    c.H = o->height;
    seq_render_size(s, &c.RW, &c.RH);
    c.scale = o->scale > 0.0f ? o->scale : (float)c.W / (float)c.RW;
    c.wait = o->wait;
    c.complete = true;
    SImg m = render_stack(&c, frame, SEQ_MAX_CHANNELS + 1);
    if (m.px) memcpy(out, m.px, (size_t)c.W * c.H * 4 * sizeof(float));
    img_free(&m);
    return c.complete;
}

// --- Adding media ----------------------------------------------------------------------------------------------------------

static const char* base_name(const char* path) {
    const char* a = strrchr(path, '/');
    const char* b = strrchr(path, '\\');
    if (b > a) a = b;
    return a ? a + 1 : path;
}

void seq_fit_scale(const Scene* s, int fit, int w, int h, float scale[2]) {
    int RW, RH;
    seq_render_size(s, &RW, &RH);
    float fx = w > 0 ? (float)RW / (float)w : 1.0f, fy = h > 0 ? (float)RH / (float)h : 1.0f;
    switch (fit) {
    case SEQ_FIT_FILL: scale[0] = scale[1] = fmaxf(fx, fy); break;
    case SEQ_FIT_STRETCH: scale[0] = fx, scale[1] = fy; break;
    case SEQ_FIT_ORIGINAL: scale[0] = scale[1] = 1.0f; break;
    default: scale[0] = scale[1] = fminf(fx, fy); break;
    }
}

int seq_add_movie(Scene* s, const char* path, int channel, double start, bool sound, int fit, char* err, size_t err_cap) {
    Sequencer* q = scene_sequencer(s);
    const VideoInfo* in = video_info(path, VIDEO_MOVIE);
    if (!q || !in || in->kind != VIDEO_MOVIE || in->frame_count < 1) {
        snprintf(err, err_cap, "%s", in && in->error[0] ? in->error : N_("Não foi possível abrir o vídeo"));
        return -1;
    }
    double fps = s->fps > 0.0f ? s->fps : 24.0;
    double len = in->fps > 0.0 ? in->frame_count * fps / in->fps : in->frame_count;
    int i = seq_strip_add_visual(q, SEQ_TYPE_MOVIE, channel, start, fmax(len, 1.0), base_name(path));
    if (i < 0) {
        snprintf(err, err_cap, "%s", N_("Sem canal livre para a strip"));
        return -1;
    }
    SeqVisual* v = &q->strips[i].vis;
    snprintf(v->path, sizeof v->path, "%s", path);
    v->media_kind = VIDEO_MOVIE;
    v->media_fps = in->fps;
    v->media_first = 1;
    seq_fit_scale(s, fit, in->width, in->height, v->scale);
    if (sound && audio_file_has_audio(path)) { // Blender's "Sound": the movie's audio on the channel above
        int snd = seq_sound_add(q, path);
        int j = snd >= 0 ? seq_strip_add(q, snd, q->strips[i].channel + 1, start, fmax(len, 1.0), NULL) : -1;
        if (j >= 0) {
            q->strips[j].len_pending = true; // its length from the sound once it loads (the same frames)
            q->strips[i].select = true;      // both selected, the movie active (Blender's)
            q->active = i;
        }
    }
    seq_touch(q);
    return i;
}

int seq_add_image(Scene* s, const char* path, int channel, double start, bool sequence, int fit, char* err, size_t err_cap) {
    Sequencer* q = scene_sequencer(s);
    if (!q) return -1;
    int first = 0, last = 0, count = 0, digits = 0;
    bool seqn = sequence && video_sequence_scan(path, &first, &last, &count, &digits) && last > first;
    int w = 0, h = 0;
    if (seqn) {
        const VideoInfo* in = video_info(path, VIDEO_SEQUENCE);
        if (in) w = in->width, h = in->height;
    } else {
        const TlImage* im = image_cache_get(path);
        if (!im || !im->texels) {
            snprintf(err, err_cap, "%s", im && im->error[0] ? im->error : N_("Não foi possível abrir a imagem"));
            return -1;
        }
        w = im->width, h = im->height;
    }
    double len = seqn ? (double)(last - first + 1) : 25.0;
    int i = seq_strip_add_visual(q, SEQ_TYPE_IMAGE, channel, start, len, base_name(path));
    if (i < 0) {
        snprintf(err, err_cap, "%s", N_("Sem canal livre para a strip"));
        return -1;
    }
    SeqVisual* v = &q->strips[i].vis;
    snprintf(v->path, sizeof v->path, "%s", path);
    v->media_kind = seqn ? VIDEO_SEQUENCE : 0;
    v->media_first = seqn ? first : 1;
    seq_fit_scale(s, fit, w, h, v->scale);
    seq_touch(q);
    return i;
}

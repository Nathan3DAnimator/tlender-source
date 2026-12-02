// The compositor's engine: values and domains, realization, the per-node cache and the pixel-wise nodes.
#include "compositor.h"

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "comp_internal.h"
#include "i18n.h"
#include "platform.h"

#include "comp_kernel.h"
#include "cryptomatte.h"
#include "mask.h"

#define LUMA_R 0.2126729f // Blender's scene linear (Rec.709) luminance coefficients
#define LUMA_G 0.7151522f
#define LUMA_B 0.0721750f

// ---------------------------------------------------------------------------------------------------------------------
// Buffers and values
// ---------------------------------------------------------------------------------------------------------------------

static CompBuf* cb_new(size_t floats) {
    CompBuf* b = malloc(sizeof *b);
    if (!b) return NULL;
    b->refs = 1;
    b->floats = floats;
    b->data = malloc((floats ? floats : 1) * sizeof(float));
    if (!b->data) {
        free(b);
        return NULL;
    }
    return b;
}

static void cb_unref(CompBuf* b) {
    if (!b) return;
    if (--b->refs > 0) return;
    free(b->data);
    free(b);
}

void cv_single(CompVal* v, int kind, float a, float b, float c, float d) {
    memset(v, 0, sizeof *v);
    v->kind = (uint8_t)kind;
    v->v[0] = a, v->v[1] = b, v->v[2] = c, v->v[3] = d;
    xf_identity(v->xf);
    v->interp = CMP_INTERP_BILINEAR;
}

bool cv_alloc(CompCtx* x, CompVal* v, int kind, int w, int h, const float* xf) {
    memset(v, 0, sizeof *v);
    v->kind = (uint8_t)kind;
    v->image = true;
    v->w = w < 1 ? 1 : w;
    v->h = h < 1 ? 1 : h;
    if (xf) memcpy(v->xf, xf, sizeof v->xf);
    else xf_identity(v->xf);
    v->interp = CMP_INTERP_BILINEAR;
    v->buf = cb_new((size_t)v->w * v->h * cv_channels(kind));
    if (!v->buf) {
        comp_fail(x, TR("Memória insuficiente para a composição"));
        v->image = false;
        return false;
    }
    return true;
}

bool cv_alloc_like(CompCtx* x, CompVal* v, int kind, const CompVal* domain) {
    if (!cv_alloc(x, v, kind, domain->w, domain->h, domain->xf)) return false;
    v->interp = domain->interp;
    v->ext_x = domain->ext_x;
    v->ext_y = domain->ext_y;
    return true;
}

void cv_release(CompVal* v) {
    cb_unref(v->buf);
    v->buf = NULL;
    v->image = false;
}

void cv_share(CompVal* dst, const CompVal* src) {
    *dst = *src;
    if (dst->buf) dst->buf->refs++;
}

bool comp_cancelled(const CompCtx* x) { return x->in->cancel && *x->in->cancel; }

void comp_fail(CompCtx* x, const char* msg) {
    if (!x->failed && x->err && x->err_cap) snprintf(x->err, x->err_cap, "%s", msg);
    x->failed = true;
}

// --- Parallel rows ---------------------------------------------------------------------------------------------------

typedef struct RowsJob {
    void (*fn)(void* arg, int y0, int y1);
    void* arg;
    int h, chunk;
} RowsJob;

static void rows_item(void* arg, int i) {
    RowsJob* j = arg;
    int y0 = i * j->chunk, y1 = y0 + j->chunk;
    if (y1 > j->h) y1 = j->h;
    if (y0 < y1) j->fn(j->arg, y0, y1);
}

void comp_parallel_rows(int h, void (*fn)(void* arg, int y0, int y1), void* arg) {
    if (h <= 0) return;
    int threads = tl_cpu_count();
    int chunk = h / (threads * 4);
    if (chunk < 4) chunk = 4;
    RowsJob j = { fn, arg, h, chunk };
    tl_parallel_for((h + chunk - 1) / chunk, rows_item, &j);
}

// --- Conversions -------------------------------------------------------------------------------------------------------

static void convert_px(int from, int to, const float* in, float* out) {
    if (from == to) {
        out[0] = in[0], out[1] = in[1], out[2] = in[2], out[3] = in[3];
        return;
    }
    if (to == CV_FLOAT) {
        out[0] = from == CV_COLOR ? in[0] * LUMA_R + in[1] * LUMA_G + in[2] * LUMA_B : (in[0] + in[1] + in[2]) / 3.0f;
        out[1] = out[2] = out[0];
        out[3] = 1.0f;
    } else if (from == CV_FLOAT) {
        out[0] = out[1] = out[2] = in[0];
        out[3] = to == CV_COLOR ? 1.0f : 0.0f;
    } else if (to == CV_COLOR) { // vector -> color
        out[0] = in[0], out[1] = in[1], out[2] = in[2], out[3] = 1.0f;
    } else { // color -> vector (Float3: the alpha goes)
        out[0] = in[0], out[1] = in[1], out[2] = in[2], out[3] = 0.0f;
    }
}

typedef struct ConvJob {
    const CompVal* src;
    CompVal* dst;
} ConvJob;

static void conv_rows(void* arg, int y0, int y1) {
    ConvJob* j = arg;
    int w = j->src->w, sc = cv_channels(j->src->kind), dc = cv_channels(j->dst->kind);
    const float* s = cv_data(j->src);
    float* d = cv_data(j->dst);
    for (int y = y0; y < y1; y++)
        for (int x = 0; x < w; x++) {
            size_t p = (size_t)y * w + x;
            float a[4], b[4];
            if (sc == 1) a[0] = a[1] = a[2] = s[p], a[3] = 1.0f;
            else memcpy(a, s + p * 4, sizeof a);
            convert_px(j->src->kind, j->dst->kind, a, b);
            if (dc == 1) d[p] = b[0];
            else memcpy(d + p * 4, b, sizeof b);
        }
}

bool cv_convert(CompCtx* x, const CompVal* src, int kind, CompVal* dst) {
    if (src->kind == kind) {
        cv_share(dst, src);
        return true;
    }
    if (!src->image) {
        float o[4];
        convert_px(src->kind, kind, src->v, o);
        cv_single(dst, kind, o[0], o[1], o[2], o[3]);
        return true;
    }
    if (!cv_alloc_like(x, dst, kind, src)) return false;
    ConvJob j = { src, dst };
    comp_parallel_rows(src->h, conv_rows, &j);
    return true;
}

// --- Loads and sampling --------------------------------------------------------------------------------------------------

static inline void load_px(const CompVal* v, int x, int y, float out[4]) {
    const float* d = cv_data(v);
    size_t p = (size_t)y * v->w + x;
    if (v->kind == CV_FLOAT) {
        out[0] = out[1] = out[2] = d[p];
        out[3] = 1.0f;
    } else {
        memcpy(out, d + p * 4, 4 * sizeof(float));
    }
}

void cv_load_zero(const CompVal* v, int x, int y, float out[4]) {
    if (!v->image) {
        memcpy(out, v->v, sizeof v->v);
        return;
    }
    if (x < 0 || y < 0 || x >= v->w || y >= v->h) {
        out[0] = out[1] = out[2] = out[3] = 0.0f;
        return;
    }
    load_px(v, x, y, out);
}

void cv_load_extended(const CompVal* v, int x, int y, float out[4]) {
    if (!v->image) {
        memcpy(out, v->v, sizeof v->v);
        return;
    }
    x = x < 0 ? 0 : (x >= v->w ? v->w - 1 : x);
    y = y < 0 ? 0 : (y >= v->h ? v->h - 1 : y);
    load_px(v, x, y, out);
}

// BLI_math_interp's wrap_coord: Extend clamps, Repeat wraps, Clip (Border) gives -1.
static inline int wrap_coord(float u, int size, int ext) {
    if (u >= 0.0f) {
        if (u < (float)size) return (int)u;
        if (ext == CMP_EXT_REPEAT) return (int)((uint32_t)u % (uint32_t)size);
        return ext == CMP_EXT_CLIP ? -1 : size - 1;
    }
    if (ext == CMP_EXT_REPEAT) {
        int k = (int)((uint32_t)(-floorf(u)) % (uint32_t)size);
        return k ? size - k : 0;
    }
    return ext == CMP_EXT_CLIP ? -1 : 0;
}

static inline void bspline_weights(float t, float w[4]) {
    float t2 = t * t, t3 = t2 * t;
    w[0] = (1.0f - 3.0f * t + 3.0f * t2 - t3) / 6.0f;
    w[1] = (4.0f - 6.0f * t2 + 3.0f * t3) / 6.0f;
    w[2] = (1.0f + 3.0f * t + 3.0f * t2 - 3.0f * t3) / 6.0f;
    w[3] = t3 / 6.0f;
}

void cv_sample(const CompVal* v, float u, float w, int interp, int ext_x, int ext_y, float out[4]) {
    if (!v->image) {
        memcpy(out, v->v, sizeof v->v);
        return;
    }
    float tx = u * (float)v->w, ty = w * (float)v->h;
    int ch = cv_channels(v->kind);
    const float* d = cv_data(v);
    float acc[4] = { 0, 0, 0, 0 };
    if (interp == CMP_INTERP_NEAREST) {
        int x = wrap_coord(tx, v->w, ext_x), y = wrap_coord(ty, v->h, ext_y);
        if (x < 0 || y < 0) {
            out[0] = out[1] = out[2] = out[3] = 0.0f;
            if (ch == 1) out[3] = 1.0f;
            return;
        }
        load_px(v, x, y, out);
        return;
    }
    if (interp == CMP_INTERP_BILINEAR) {
        float uu = tx - 0.5f, vv = ty - 0.5f;
        int x1 = wrap_coord(uu, v->w, ext_x), x2 = wrap_coord(uu + 1.0f, v->w, ext_x);
        int y1 = wrap_coord(vv, v->h, ext_y), y2 = wrap_coord(vv + 1.0f, v->h, ext_y);
        float a = uu - floorf(uu), b = vv - floorf(vv);
        float wgt[4] = { (1 - a) * (1 - b), (1 - a) * b, a * (1 - b), a * b };
        int xs[4] = { x1, x1, x2, x2 }, ys[4] = { y1, y2, y1, y2 };
        for (int k = 0; k < 4; k++) {
            if (xs[k] < 0 || ys[k] < 0) continue;
            const float* p = d + ((size_t)ys[k] * v->w + xs[k]) * ch;
            for (int c = 0; c < ch; c++) acc[c] += wgt[k] * p[c];
        }
    } else { // bicubic (B-spline), also for anisotropic
        float uu = tx - 0.5f, vv = ty - 0.5f;
        float wx[4], wy[4];
        bspline_weights(uu - floorf(uu), wx);
        bspline_weights(vv - floorf(vv), wy);
        for (int n = 0; n < 4; n++) {
            int y1 = wrap_coord(vv - 1.0f + (float)n, v->h, ext_y);
            if (y1 < 0) continue;
            for (int m = 0; m < 4; m++) {
                int x1 = wrap_coord(uu - 1.0f + (float)m, v->w, ext_x);
                if (x1 < 0) continue;
                const float* p = d + ((size_t)y1 * v->w + x1) * ch;
                for (int c = 0; c < ch; c++) acc[c] += wx[m] * wy[n] * p[c];
            }
        }
    }
    if (ch == 1) {
        out[0] = out[1] = out[2] = acc[0];
        out[3] = 1.0f;
    } else {
        memcpy(out, acc, sizeof acc);
    }
}

// --- Realization -----------------------------------------------------------------------------------------------------

// 2x3 affine matrices: m = [a b c; d e f]
static void aff_mul(const float* a, const float* b, float* r) { // r = a * b
    float t[6];
    t[0] = a[0] * b[0] + a[1] * b[3];
    t[1] = a[0] * b[1] + a[1] * b[4];
    t[2] = a[0] * b[2] + a[1] * b[5] + a[2];
    t[3] = a[3] * b[0] + a[4] * b[3];
    t[4] = a[3] * b[1] + a[4] * b[4];
    t[5] = a[3] * b[2] + a[4] * b[5] + a[5];
    memcpy(r, t, sizeof t);
}

static bool aff_invert(const float* m, float* r) {
    float det = m[0] * m[4] - m[1] * m[3];
    if (fabsf(det) < 1e-20f) return false;
    float id = 1.0f / det;
    float t[6];
    t[0] = m[4] * id;
    t[1] = -m[1] * id;
    t[3] = -m[3] * id;
    t[4] = m[0] * id;
    t[2] = -(t[0] * m[2] + t[1] * m[5]);
    t[5] = -(t[3] * m[2] + t[4] * m[5]);
    memcpy(r, t, sizeof t);
    return true;
}

// m * translation(tx, ty) (math::translate: the translation applied first)
static void aff_translate(const float* m, float tx, float ty, float* r) {
    float t[6] = { 1, 0, tx, 0, 1, ty };
    aff_mul(m, t, r);
}

typedef struct RealizeJob {
    const CompVal* src;
    CompVal* dst;
    float inv[6]; // output texel space -> input texel space
} RealizeJob;

static void realize_rows(void* arg, int y0, int y1) {
    RealizeJob* j = arg;
    const CompVal* s = j->src;
    CompVal* d = j->dst;
    int ch = cv_channels(d->kind);
    float* o = cv_data(d);
    float iw = 1.0f / (float)s->w, ih = 1.0f / (float)s->h;
    for (int y = y0; y < y1; y++)
        for (int x = 0; x < d->w; x++) {
            float px = (float)x + 0.5f, py = (float)y + 0.5f;
            float tx = j->inv[0] * px + j->inv[1] * py + j->inv[2];
            float ty = j->inv[3] * px + j->inv[4] * py + j->inv[5];
            float c[4];
            cv_sample(s, tx * iw, ty * ih, s->interp, s->ext_x, s->ext_y, c);
            size_t p = (size_t)y * d->w + x;
            if (ch == 1) o[p] = c[0];
            else memcpy(o + p * 4, c, sizeof c);
        }
}

bool cv_realize(CompCtx* x, const CompVal* src, int w, int h, const float* xf, CompVal* dst) {
    if (!src->image) {
        *dst = *src;
        return true;
    }
    float ident[6];
    xf_identity(ident);
    if (!xf) xf = ident;
    // Already on that domain: shared
    if (src->w == w && src->h == h) {
        bool same = true;
        for (int k = 0; k < 6; k++) same = same && fabsf(src->xf[k] - xf[k]) <= 1e-5f;
        if (same) {
            cv_share(dst, src);
            return true;
        }
    }
    // Corrective translation (Blender's): nearest gets a bias; odd / even sizes align their pixels.
    float cx = 0.0f, cy = 0.0f;
    if (src->interp == CMP_INTERP_NEAREST) {
        cx = cy = FLT_EPSILON * 10e3f;
    } else {
        cx = ((src->w ^ w) & 1) ? -0.5f : 0.0f;
        cy = ((src->h ^ h) & 1) ? -0.5f : 0.0f;
    }
    float in_tr[6], out_tr[6], inv_in[6];
    aff_translate(src->xf, -(float)src->w / 2.0f + cx, -(float)src->h / 2.0f + cy, in_tr);
    aff_translate(xf, -(float)w / 2.0f, -(float)h / 2.0f, out_tr);
    if (!aff_invert(in_tr, inv_in)) {
        cv_single(dst, src->kind, 0, 0, 0, 0);
        return true;
    }
    RealizeJob j;
    j.src = src;
    aff_mul(inv_in, out_tr, j.inv);
    if (!cv_alloc(x, dst, src->kind, w, h, xf)) return false;
    dst->interp = src->interp;
    dst->ext_x = src->ext_x;
    dst->ext_y = src->ext_y;
    j.dst = dst;
    comp_parallel_rows(h, realize_rows, &j);
    return true;
}

bool cv_realize_rotation_scale(CompCtx* x, const CompVal* src, CompVal* dst) {
    if (!src->image || (fabsf(src->xf[0] - 1) <= 1e-5f && fabsf(src->xf[1]) <= 1e-5f && fabsf(src->xf[3]) <= 1e-5f &&
                        fabsf(src->xf[4] - 1) <= 1e-5f)) {
        cv_share(dst, src);
        return true;
    }
    // The bounding box of the transformed corners (Blender's compute_realized_transformation_domain)
    float lo[2] = { FLT_MAX, FLT_MAX }, hi[2] = { -FLT_MAX, -FLT_MAX };
    for (int k = 0; k < 4; k++) {
        float px = ((k & 1) ? (float)src->w : 0.0f) - (float)src->w / 2.0f;
        float py = ((k & 2) ? (float)src->h : 0.0f) - (float)src->h / 2.0f;
        float tx = src->xf[0] * px + src->xf[1] * py, ty = src->xf[3] * px + src->xf[4] * py;
        lo[0] = fminf(lo[0], tx), lo[1] = fminf(lo[1], ty);
        hi[0] = fmaxf(hi[0], tx), hi[1] = fmaxf(hi[1], ty);
    }
    int w = (int)ceilf(hi[0]) - (int)floorf(lo[0]), h = (int)ceilf(hi[1]) - (int)floorf(lo[1]);
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    if (w > 65536) w = 65536;
    if (h > 65536) h = 65536;
    float xf[6] = { 1, 0, src->xf[2], 0, 1, src->xf[5] };
    return cv_realize(x, src, w, h, xf, dst);
}

// --- HSV -------------------------------------------------------------------------------------------------------------

void comp_rgb_to_hsv(const float* rgb, float* hsv) { // BLI rgb_to_hsv
    float r = rgb[0], g = rgb[1], b = rgb[2], k = 0.0f;
    if (g < b) {
        float t = g;
        g = b, b = t;
        k = -1.0f;
    }
    float min_gb = b;
    if (r < g) {
        float t = r;
        r = g, g = t;
        k = -2.0f / 6.0f - k;
        min_gb = fminf(g, b);
    }
    float chroma = r - min_gb;
    hsv[0] = fabsf(k + (g - b) / (6.0f * chroma + 1e-20f));
    hsv[1] = chroma / (r + 1e-20f);
    hsv[2] = r;
}

void comp_hsv_to_rgb(const float* hsv, float* rgb) { // BLI hsv_to_rgb
    float h = hsv[0], s = hsv[1], v = hsv[2];
    float nr = fabsf(h * 6.0f - 3.0f) - 1.0f, ng = 2.0f - fabsf(h * 6.0f - 2.0f), nb = 2.0f - fabsf(h * 6.0f - 4.0f);
    nr = clampf(nr, 0.0f, 1.0f), ng = clampf(ng, 0.0f, 1.0f), nb = clampf(nb, 0.0f, 1.0f);
    rgb[0] = ((nr - 1.0f) * s + 1.0f) * v;
    rgb[1] = ((ng - 1.0f) * s + 1.0f) * v;
    rgb[2] = ((nb - 1.0f) * s + 1.0f) * v;
}

static void rgb_to_hsl3(const float* c, float* o) { // BLI rgb_to_hsl
    float cmax = fmaxf(c[0], fmaxf(c[1], c[2])), cmin = fminf(c[0], fminf(c[1], c[2]));
    float h, s, l = fminf(1.0f, (cmax + cmin) / 2.0f);
    if (cmax == cmin) {
        h = s = 0.0f;
    } else {
        float d = cmax - cmin;
        s = l > 0.5f ? d / (2.0f - cmax - cmin) : d / (cmax + cmin);
        if (cmax == c[0]) h = (c[1] - c[2]) / d + (c[1] < c[2] ? 6.0f : 0.0f);
        else if (cmax == c[1]) h = (c[2] - c[0]) / d + 2.0f;
        else h = (c[0] - c[1]) / d + 4.0f;
    }
    h /= 6.0f;
    o[0] = h, o[1] = s, o[2] = l;
}

static void hsl_to_rgb3(const float* c, float* o) { // BLI hsl_to_rgb
    float h = c[0], s = c[1], l = c[2];
    float nr = clampf(fabsf(h * 6.0f - 3.0f) - 1.0f, 0, 1), ng = clampf(2.0f - fabsf(h * 6.0f - 2.0f), 0, 1),
          nb = clampf(2.0f - fabsf(h * 6.0f - 4.0f), 0, 1);
    float chroma = (1.0f - fabsf(2.0f * l - 1.0f)) * s;
    o[0] = (nr - 0.5f) * chroma + l;
    o[1] = (ng - 0.5f) * chroma + l;
    o[2] = (nb - 0.5f) * chroma + l;
}

// BLI rgb_to_ycc / ycc_to_rgb (values 0..255 in Blender: the compositor divides by 255)
static void rgb_to_ycc3(const float* c, float* o, int mode) {
    float r = 255.0f * c[0], g = 255.0f * c[1], b = 255.0f * c[2], y, cr, cb;
    if (mode == CMP_YCC_ITU601) {
        y = (0.257f * r) + (0.504f * g) + (0.098f * b) + 16.0f;
        cb = (-0.148f * r) - (0.291f * g) + (0.439f * b) + 128.0f;
        cr = (0.439f * r) - (0.368f * g) - (0.071f * b) + 128.0f;
    } else if (mode == CMP_YCC_ITU709) {
        y = (0.183f * r) + (0.614f * g) + (0.062f * b) + 16.0f;
        cb = (-0.101f * r) - (0.338f * g) + (0.439f * b) + 128.0f;
        cr = (0.439f * r) - (0.399f * g) - (0.040f * b) + 128.0f;
    } else {
        y = (0.299f * r) + (0.587f * g) + (0.114f * b);
        cb = (-0.16874f * r) - (0.33126f * g) + (0.5f * b) + 128.0f;
        cr = (0.5f * r) - (0.41869f * g) - (0.08131f * b) + 128.0f;
    }
    o[0] = y / 255.0f, o[1] = cb / 255.0f, o[2] = cr / 255.0f;
}

static void ycc_to_rgb3(const float* c, float* o, int mode) {
    float y = 255.0f * c[0], cb = 255.0f * c[1], cr = 255.0f * c[2], r, g, b;
    if (mode == CMP_YCC_ITU601) {
        r = 1.164f * (y - 16.0f) + 1.596f * (cr - 128.0f);
        g = 1.164f * (y - 16.0f) - 0.813f * (cr - 128.0f) - 0.392f * (cb - 128.0f);
        b = 1.164f * (y - 16.0f) + 2.017f * (cb - 128.0f);
    } else if (mode == CMP_YCC_ITU709) {
        r = 1.164f * (y - 16.0f) + 1.793f * (cr - 128.0f);
        g = 1.164f * (y - 16.0f) - 0.534f * (cr - 128.0f) - 0.213f * (cb - 128.0f);
        b = 1.164f * (y - 16.0f) + 2.115f * (cb - 128.0f);
    } else {
        r = y + 1.402f * cr - 179.456f;
        g = y - 0.34414f * cb - 0.71414f * cr + 135.45984f;
        b = y + 1.772f * cb - 226.816f;
    }
    o[0] = r / 255.0f, o[1] = g / 255.0f, o[2] = b / 255.0f;
}

static void rgb_to_yuv3(const float* c, float* o) { // BLI rgb_to_yuv, Rec.709
    float r = c[0], g = c[1], b = c[2];
    float y = 0.2126f * r + 0.7152f * g + 0.0722f * b;
    o[0] = y;
    o[1] = -0.09991f * r - 0.33609f * g + 0.436f * b;
    o[2] = 0.615f * r - 0.55861f * g - 0.05639f * b;
}

static void yuv_to_rgb3(const float* c, float* o) {
    float y = c[0], u = c[1], v = c[2];
    o[0] = y + 1.28033f * v;
    o[1] = y - 0.21482f * u - 0.38059f * v;
    o[2] = y + 2.12798f * u;
}

// ---------------------------------------------------------------------------------------------------------------------
// Pixel-wise nodes
// ---------------------------------------------------------------------------------------------------------------------

typedef struct PixelNode {
    const Node* n;
    int nin, nout;
    int kind_out[NODE_MAX_OUT];
    float wp[9]; // Color Balance: the white point matrix (scene linear)
    float bw_mul[3];
    bool curves_identity;
} PixelNode;

typedef float Px[4];

static float lerpf(float a, float b, float t) { return a + (b - a) * t; }

static void color_balance_px(const PixelNode* p, const Px* in, float* o) {
    const Node* n = p->n;
    const float* c = in[0];
    float fac = in[1][0];
    int type = cmp_menu(n, 2);
    float r[3];
    if (type == CMP_BALANCE_LGG) {
        for (int k = 0; k < 3; k++) {
            float lift = in[3][0] + in[4][k];
            float lift_bal = ((c[k] - 1.0f) * (2.0f - lift)) + 1.0f;
            float gain = in[7][0] * in[8][k];
            float gain_bal = fmaxf(0.0f, lift_bal * gain);
            float gamma = in[5][0] * in[6][k];
            r[k] = powf(gain_bal, 1.0f / fmaxf(gamma, 1e-6f));
        }
    } else if (type == CMP_BALANCE_CDL) {
        for (int k = 0; k < 3; k++) {
            float slope = in[13][0] * in[14][k];
            float offset = in[9][0] + in[10][k];
            float power = in[11][0] * in[12][k];
            r[k] = powf(fmaxf(c[k] * slope + offset, 0.0f), power);
        }
    } else {
        for (int k = 0; k < 3; k++) r[k] = p->wp[k * 3] * c[0] + p->wp[k * 3 + 1] * c[1] + p->wp[k * 3 + 2] * c[2];
    }
    float f = fminf(fac, 1.0f);
    for (int k = 0; k < 3; k++) o[k] = lerpf(c[k], r[k], f);
    o[3] = c[3];
}

// Blender's whitepoint_from_temp_tint (Planckian locus table) and the Bradford adaptation.
static void whitepoint_from_temp_tint(float temperature, float tint, float* xyz) {
    static const float itemp[31] = { 0, 10, 20, 30, 40, 50, 60, 70, 80, 90, 100, 125, 150, 175, 200, 225,
                                     250, 275, 300, 325, 350, 375, 400, 425, 450, 475, 500, 525, 550, 575, 600 };
    static const float uv[31][2] = {
        { 0.18006f, 0.26352f }, { 0.18066f, 0.26589f }, { 0.18133f, 0.26846f }, { 0.18208f, 0.27119f },
        { 0.18293f, 0.27407f }, { 0.18388f, 0.27709f }, { 0.18494f, 0.28021f }, { 0.18611f, 0.28342f },
        { 0.18740f, 0.28668f }, { 0.18880f, 0.28997f }, { 0.19032f, 0.29326f }, { 0.19462f, 0.30141f },
        { 0.19962f, 0.30921f }, { 0.20525f, 0.31647f }, { 0.21142f, 0.32312f }, { 0.21807f, 0.32909f },
        { 0.22511f, 0.33439f }, { 0.23247f, 0.33904f }, { 0.24010f, 0.34308f }, { 0.24792f, 0.34655f },
        { 0.25591f, 0.34951f }, { 0.26400f, 0.35200f }, { 0.27218f, 0.35407f }, { 0.28039f, 0.35577f },
        { 0.28863f, 0.35714f }, { 0.29685f, 0.35823f }, { 0.30505f, 0.35907f }, { 0.31320f, 0.35968f },
        { 0.32129f, 0.36011f }, { 0.32931f, 0.36038f }, { 0.33724f, 0.36051f }
    };
    static const float iso[31] = { -0.24341f, -0.25479f, -0.26876f, -0.28539f, -0.30470f, -0.32675f, -0.35156f,
                                   -0.37915f, -0.40955f, -0.44278f, -0.47888f, -0.58204f, -0.70471f, -0.84901f,
                                   -1.0182f,  -1.2168f,  -1.4512f,  -1.7298f,  -2.0637f,  -2.4681f,  -2.9641f,
                                   -3.5814f,  -4.3633f,  -5.3762f,  -6.7262f,  -8.5955f,  -11.324f,  -15.628f,
                                   -23.325f,  -40.770f,  -116.45f };
    float it = clampf(1e6f / fmaxf(1e-6f, temperature), 0.0f, 600.0f - 1e-6f);
    int i = it < 100.0f ? (int)it / 10 : (int)(it - 100.0f) / 25 + 10;
    float t = (it - itemp[i]) / (itemp[i + 1] - itemp[i]);
    float u = lerpf(uv[i][0], uv[i + 1][0], t), v = lerpf(uv[i][1], uv[i + 1][1], t);
    float l0 = 1.0f / sqrtf(1.0f + iso[i] * iso[i]), l1 = 1.0f / sqrtf(1.0f + iso[i + 1] * iso[i + 1]);
    float ix = lerpf(l0, l1, t), iy = lerpf(iso[i] * l0, iso[i + 1] * l1, t);
    float il = 1.0f / sqrtf(ix * ix + iy * iy);
    ix *= il, iy *= il;
    u -= ix * tint / 3000.0f;
    v -= iy * tint / 3000.0f;
    float den = 2.0f * u - 8.0f * v + 4.0f;
    float x = 3.0f * u / den, y = 2.0f * v / den;
    xyz[0] = x / y, xyz[1] = 1.0f, xyz[2] = (1.0f - x - y) / y;
}

static void comp_mat3_mul(const float* a, const float* b, float* r) { // row-major
    float t[9];
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) t[i * 3 + j] = a[i * 3] * b[j] + a[i * 3 + 1] * b[3 + j] + a[i * 3 + 2] * b[6 + j];
    memcpy(r, t, sizeof t);
}

static bool mat3_inv(const float* m, float* r) {
    float det = m[0] * (m[4] * m[8] - m[5] * m[7]) - m[1] * (m[3] * m[8] - m[5] * m[6]) + m[2] * (m[3] * m[7] - m[4] * m[6]);
    if (fabsf(det) < 1e-30f) return false;
    float id = 1.0f / det;
    float t[9] = { (m[4] * m[8] - m[5] * m[7]) * id, (m[2] * m[7] - m[1] * m[8]) * id, (m[1] * m[5] - m[2] * m[4]) * id,
                   (m[5] * m[6] - m[3] * m[8]) * id, (m[0] * m[8] - m[2] * m[6]) * id, (m[2] * m[3] - m[0] * m[5]) * id,
                   (m[3] * m[7] - m[4] * m[6]) * id, (m[1] * m[6] - m[0] * m[7]) * id, (m[0] * m[4] - m[1] * m[3]) * id };
    memcpy(r, t, sizeof t);
    return true;
}

static void white_point_matrix(float t_in, float tint_in, float t_out, float tint_out, float* out) {
    float from[3], to[3];
    whitepoint_from_temp_tint(t_in, tint_in, from);
    whitepoint_from_temp_tint(t_out, tint_out, to);
    // Bradford (XYZ -> LMS), row-major (Blender's is column-major)
    static const float B[9] = { 0.8951f, 0.2664f, -0.1614f, -0.7502f, 1.7135f, 0.0367f, 0.0389f, -0.0685f, 1.0296f };
    float Bi[9];
    mat3_inv(B, Bi);
    float fl[3], tl[3];
    for (int i = 0; i < 3; i++) {
        fl[i] = (B[i * 3] * from[0] + B[i * 3 + 1] * from[1] + B[i * 3 + 2] * from[2]) / from[1];
        tl[i] = (B[i * 3] * to[0] + B[i * 3 + 1] * to[1] + B[i * 3 + 2] * to[2]) / to[1];
    }
    float S[9] = { tl[0] / fl[0], 0, 0, 0, tl[1] / fl[1], 0, 0, 0, tl[2] / fl[2] };
    float adapt[9];
    comp_mat3_mul(S, B, adapt);
    comp_mat3_mul(Bi, adapt, adapt);
    // Scene linear (Rec.709) <-> XYZ (D65)
    static const float to_xyz[9] = { 0.4123908f, 0.3575843f, 0.1804808f, 0.2126390f, 0.7151687f,
                                     0.0721923f, 0.0193308f, 0.1191948f, 0.9505322f };
    float from_xyz[9];
    mat3_inv(to_xyz, from_xyz);
    comp_mat3_mul(adapt, to_xyz, out);
    comp_mat3_mul(from_xyz, out, out);
}

static float sat01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

static void alpha_over_px(const Px* in, int type, bool straight, float* o) {
    const float* bg = in[0];
    const float* fg = in[1];
    float fac = in[2][0];
    float fa = sat01(fg[3]);
    float fc[4];
    if (straight) fc[0] = fg[0] * fa, fc[1] = fg[1] * fa, fc[2] = fg[2] * fa, fc[3] = fa;
    else memcpy(fc, fg, sizeof fc);
    float mix[4];
    if (type == CMP_ALPHAOVER_DISJOINT) {
        float ba = sat01(bg[3]);
        if (fa + ba < 1.0f) {
            for (int k = 0; k < 4; k++) mix[k] = fc[k] + bg[k];
        } else {
            for (int k = 0; k < 4; k++) mix[k] = fc[k] + (ba != 0.0f ? bg[k] / ba : 0.0f) * (1.0f - fa);
        }
    } else if (type == CMP_ALPHAOVER_CONJOINT) {
        float ba = sat01(bg[3]);
        if (fa > ba) {
            memcpy(mix, fc, sizeof mix);
        } else {
            float ratio = ba != 0.0f ? fa / ba : 0.0f;
            for (int k = 0; k < 4; k++) mix[k] = fc[k] + bg[k] * (1.0f - ratio);
        }
    } else {
        for (int k = 0; k < 4; k++) mix[k] = fc[k] + bg[k] * (1.0f - fa);
    }
    for (int k = 0; k < 4; k++) o[k] = lerpf(bg[k], mix[k], fac);
}

static void pixel_eval(const PixelNode* p, const Px* in, Px* out) {
    const Node* n = p->n;
    switch (n->type) {
    case CMP_NODE_EXPOSURE: {
        float m = exp2f(in[1][0]);
        out[0][0] = in[0][0] * m, out[0][1] = in[0][1] * m, out[0][2] = in[0][2] * m, out[0][3] = in[0][3];
        break;
    }
    case CMP_NODE_BRIGHT_CONTRAST:
    case NODE_BRIGHT_CONTRAST: {
        float br = in[1][0], co = in[2][0];
        float mul, off;
        if (n->type == CMP_NODE_BRIGHT_CONTRAST) {
            float sb = br / 100.0f, delta = co / 200.0f;
            if (co > 0.0f) {
                mul = 1.0f / fmaxf(1.0f - delta * 2.0f, FLT_EPSILON);
                off = mul * (sb - delta);
            } else {
                delta = -delta;
                mul = fmaxf(1.0f - delta * 2.0f, 0.0f);
                off = mul * sb + delta;
            }
        } else { // the shader's: a = 1 + contrast, b = bright - contrast / 2
            mul = 1.0f + co;
            off = br - co * 0.5f;
        }
        for (int k = 0; k < 3; k++) out[0][k] = in[0][k] * mul + off;
        if (n->type == NODE_BRIGHT_CONTRAST)
            for (int k = 0; k < 3; k++) out[0][k] = fmaxf(out[0][k], 0.0f);
        out[0][3] = in[0][3];
        break;
    }
    case CMP_NODE_COLOR_BALANCE: color_balance_px(p, in, out[0]); break;
    case CMP_NODE_HUE_SAT: {
        float hsv[3], rgb[3];
        comp_rgb_to_hsv(in[0], hsv);
        hsv[0] = kfract(hsv[0] + in[1][0] + 0.5f);
        hsv[1] *= in[2][0];
        hsv[2] *= in[3][0];
        comp_hsv_to_rgb(hsv, rgb);
        float f = in[4][0];
        for (int k = 0; k < 3; k++) out[0][k] = lerpf(in[0][k], fmaxf(rgb[k], 0.0f), f);
        out[0][3] = lerpf(in[0][3], in[0][3], f);
        break;
    }
    case CMP_NODE_INVERT: {
        float r[4];
        memcpy(r, in[0], sizeof r);
        if (cmp_bool(n, 2)) r[0] = 1.0f - r[0], r[1] = 1.0f - r[1], r[2] = 1.0f - r[2];
        if (cmp_bool(n, 3)) r[3] = 1.0f - r[3];
        for (int k = 0; k < 4; k++) out[0][k] = lerpf(in[0][k], r[k], in[1][0]);
        break;
    }
    case NODE_INVERT: { // the shader's: Fac, Color
        for (int k = 0; k < 3; k++) out[0][k] = lerpf(in[1][k], 1.0f - in[1][k], in[0][0]);
        out[0][3] = in[1][3];
        break;
    }
    case CMP_NODE_RGB_TO_BW:
    case NODE_RGB_TO_BW: out[0][0] = in[0][0] * LUMA_R + in[0][1] * LUMA_G + in[0][2] * LUMA_B; break;
    case CMP_NODE_POSTERIZE: {
        float st = clampf(in[1][0], 2.0f, 1024.0f);
        for (int k = 0; k < 3; k++) out[0][k] = floorf(in[0][k] * st) / st;
        out[0][3] = in[0][3];
        break;
    }
    case CMP_NODE_SET_ALPHA: {
        float a = in[1][0];
        if (cmp_menu(n, 2) == CMP_SETALPHA_REPLACE) {
            memcpy(out[0], in[0], 3 * sizeof(float));
            out[0][3] = a;
        } else {
            for (int k = 0; k < 4; k++) out[0][k] = in[0][k] * a;
        }
        break;
    }
    case CMP_NODE_ALPHA_OVER: alpha_over_px(in, cmp_menu(n, 3), cmp_bool(n, 4), out[0]); break;
    case CMP_NODE_CURVE_RGB: {
        const float* c = in[0];
        float r[3];
        for (int k = 0; k < 3; k++) {
            float v = (c[k] - in[2][k]) * p->bw_mul[k];
            r[k] = node_curve_eval_channel(n, 3, node_curve_eval_channel(n, k, v)); // channel, then combined
        }
        float f = clampf(in[1][0], 0.0f, 1.0f);
        for (int k = 0; k < 3; k++) out[0][k] = lerpf(c[k], r[k], f);
        out[0][3] = c[3];
        break;
    }
    case NODE_RGB_CURVE: { // the shader's: Fac, Color (combined first, as the node_curve_eval convention)
        float f = in[0][0];
        for (int k = 0; k < 3; k++) out[0][k] = lerpf(in[1][k], node_curve_eval(n, k, in[1][k]), f);
        out[0][3] = in[1][3];
        break;
    }
    case CMP_NODE_SEPARATE_COLOR: {
        const float* c = in[0];
        float o[3];
        switch (n->prop[0]) {
        case CMP_COLOR_HSV: comp_rgb_to_hsv(c, o); break;
        case CMP_COLOR_HSL: rgb_to_hsl3(c, o); break;
        case CMP_COLOR_YCC: rgb_to_ycc3(c, o, n->prop[1]); break;
        case CMP_COLOR_YUV: rgb_to_yuv3(c, o); break;
        default: memcpy(o, c, sizeof o); break;
        }
        out[0][0] = o[0], out[1][0] = o[1], out[2][0] = o[2], out[3][0] = c[3];
        break;
    }
    case CMP_NODE_COMBINE_COLOR: {
        float c[3] = { in[0][0], in[1][0], in[2][0] }, o[3];
        switch (n->prop[0]) {
        case CMP_COLOR_HSV: comp_hsv_to_rgb(c, o); break;
        case CMP_COLOR_HSL: hsl_to_rgb3(c, o); break;
        case CMP_COLOR_YCC: ycc_to_rgb3(c, o, n->prop[1]); break;
        case CMP_COLOR_YUV: yuv_to_rgb3(c, o); break;
        default: memcpy(o, c, sizeof o); break;
        }
        out[0][0] = o[0], out[0][1] = o[1], out[0][2] = o[2], out[0][3] = in[3][0];
        break;
    }
    case NODE_MATH: {
        float v = svm_math(n->prop[0], in[0][0], in[1][0], in[2][0]);
        if (n->prop[1]) v = clampf(v, 0.0f, 1.0f);
        out[0][0] = v;
        break;
    }
    case NODE_VECTOR_MATH: {
        VMathResult m = svm_vector_math(n->prop[0], v3(in[0][0], in[0][1], in[0][2]), v3(in[1][0], in[1][1], in[1][2]),
                                        v3(in[2][0], in[2][1], in[2][2]), in[3][0]);
        out[0][0] = m.v.x, out[0][1] = m.v.y, out[0][2] = m.v.z, out[0][3] = 0.0f;
        out[1][0] = m.f;
        break;
    }
    case NODE_MIX: {
        int dt = n->prop[0];
        float f = in[0][0];
        if (n->prop[2]) f = clampf(f, 0.0f, 1.0f);
        if (dt == 0) {
            out[0][0] = lerpf(in[1][0], in[2][0], f);
        } else if (dt == 1) {
            for (int k = 0; k < 3; k++) out[1][k] = lerpf(in[3][k], in[4][k], f);
            out[1][3] = 0.0f;
        } else {
            vec3 r = svm_mix_color(n->prop[1], f, v3(in[5][0], in[5][1], in[5][2]), v3(in[6][0], in[6][1], in[6][2]));
            out[2][0] = r.x, out[2][1] = r.y, out[2][2] = r.z, out[2][3] = in[5][3];
            if (n->prop[3])
                for (int k = 0; k < 4; k++) out[2][k] = clampf(out[2][k], 0.0f, 1.0f);
        }
        break;
    }
    case NODE_COLOR_RAMP: {
        float c[4];
        node_ramp_eval(n, in[0][0], c);
        memcpy(out[0], c, sizeof c);
        out[1][0] = c[3];
        break;
    }
    case NODE_GAMMA: {
        for (int k = 0; k < 3; k++) out[0][k] = safe_powf(in[0][k], in[1][0]);
        out[0][3] = in[0][3];
        break;
    }
    case NODE_MAP_RANGE: {
        out[0][0] = svm_map_range(n->prop[0], n->prop[1] != 0, in[0][0], in[1][0], in[2][0], in[3][0], in[4][0], in[5][0]);
        break;
    }
    case NODE_CLAMP: {
        float a = in[1][0], b = in[2][0], v = in[0][0];
        if (n->prop[0] == 1 && a > b) out[0][0] = clampf(v, b, a); // Range
        else out[0][0] = clampf(v, a, b);
        break;
    }
    case NODE_SEPARATE_XYZ:
        out[0][0] = in[0][0], out[1][0] = in[0][1], out[2][0] = in[0][2];
        break;
    case NODE_COMBINE_XYZ:
        out[0][0] = in[0][0], out[0][1] = in[1][0], out[0][2] = in[2][0], out[0][3] = 0.0f;
        break;
    default:
        for (int o = 0; o < p->nout; o++) out[o][0] = out[o][1] = out[o][2] = 0.0f, out[o][3] = 1.0f;
        break;
    }
}

bool comp_is_pixel_node(int type) {
    switch (type) {
    case CMP_NODE_EXPOSURE:
    case CMP_NODE_BRIGHT_CONTRAST:
    case NODE_BRIGHT_CONTRAST:
    case CMP_NODE_COLOR_BALANCE:
    case CMP_NODE_HUE_SAT:
    case CMP_NODE_INVERT:
    case NODE_INVERT:
    case CMP_NODE_RGB_TO_BW:
    case NODE_RGB_TO_BW:
    case CMP_NODE_POSTERIZE:
    case CMP_NODE_SET_ALPHA:
    case CMP_NODE_ALPHA_OVER:
    case CMP_NODE_CURVE_RGB:
    case NODE_RGB_CURVE:
    case CMP_NODE_SEPARATE_COLOR:
    case CMP_NODE_COMBINE_COLOR:
    case NODE_MATH:
    case NODE_VECTOR_MATH:
    case NODE_MIX:
    case NODE_COLOR_RAMP:
    case NODE_GAMMA:
    case NODE_MAP_RANGE:
    case NODE_CLAMP:
    case NODE_SEPARATE_XYZ:
    case NODE_COMBINE_XYZ: return true;
    default: return false;
    }
}

typedef struct PixelJob {
    const PixelNode* p;
    CompVal* in;   // realized onto the domain (or single)
    CompVal* out;
    int w;
} PixelJob;

static void pixel_rows(void* arg, int y0, int y1) {
    PixelJob* j = arg;
    const PixelNode* p = j->p;
    Px in[NODE_MAX_IN], out[NODE_MAX_OUT];
    for (int i = 0; i < p->nin; i++) cv_get(&j->in[i], 0, in[i]); // single values stay
    for (int y = y0; y < y1; y++)
        for (int x = 0; x < j->w; x++) {
            int px = y * j->w + x;
            for (int i = 0; i < p->nin; i++)
                if (j->in[i].image) cv_get(&j->in[i], px, in[i]);
            pixel_eval(p, in, out);
            for (int o = 0; o < p->nout; o++) {
                if (!j->out[o].image) continue;
                float* d = cv_data(&j->out[o]);
                if (j->out[o].kind == CV_FLOAT) d[px] = out[o][0];
                else memcpy(d + (size_t)px * 4, out[o], 4 * sizeof(float));
            }
        }
}

// The input whose domain the node takes (Blender's domain priority): the first image in priority order.
static int domain_input(const Node* n, const CompVal* in, int nin) {
    static const int mix_order[] = { 5, 6, 3, 4, 1, 2, 0 }; // A, B (color, vector, float), then the factor
    if (n->type == NODE_MIX) {
        for (int k = 0; k < 7; k++)
            if (mix_order[k] < nin && in[mix_order[k]].image) return mix_order[k];
        return -1;
    }
    if (n->type == NODE_INVERT || n->type == NODE_RGB_CURVE) { // the shader's: Color after Fac
        if (nin > 1 && in[1].image) return 1;
    }
    for (int i = 0; i < nin; i++)
        if (in[i].image) return i;
    return -1;
}

bool comp_exec_pixel(CompCtx* x, const Node* n, CompVal* in, CompVal* out) {
    const NodeDef* d = node_def(n->type);
    PixelNode p;
    memset(&p, 0, sizeof p);
    p.n = n;
    p.nin = d->nin;
    p.nout = d->nout;
    if (n->type == CMP_NODE_COLOR_BALANCE)
        white_point_matrix(n->in[15][0], n->in[16][0], n->in[17][0], n->in[18][0], p.wp);
    int dom = domain_input(n, in, d->nin);
    if (n->type == CMP_NODE_CURVE_RGB) {
        // black / white levels: per pixel when linked; the multiplier is computed from the single values
        for (int k = 0; k < 3; k++) p.bw_mul[k] = 1.0f / fmaxf(in[3].v[k] - in[2].v[k], 1e-5f);
    }
    if (dom < 0) { // single values in, single values out
        Px pin[NODE_MAX_IN], pout[NODE_MAX_OUT];
        for (int i = 0; i < d->nin; i++) memcpy(pin[i], in[i].v, sizeof pin[i]);
        pixel_eval(&p, pin, pout);
        for (int o = 0; o < d->nout; o++)
            cv_single(&out[o], out[o].kind, pout[o][0], pout[o][1], pout[o][2], pout[o][3]);
        return true;
    }
    // Realize the other images onto the domain
    const CompVal* dv = &in[dom];
    CompVal real[NODE_MAX_IN];
    bool ok = true;
    for (int i = 0; i < d->nin && ok; i++) ok = cv_realize(x, &in[i], dv->w, dv->h, dv->xf, &real[i]);
    for (int o = 0; o < d->nout && ok; o++) {
        if (n->type == NODE_MIX && o != n->prop[0]) {
            cv_single(&out[o], out[o].kind, 0, 0, 0, 0);
            continue;
        }
        ok = cv_alloc_like(x, &out[o], out[o].kind, dv);
    }
    if (ok) {
        PixelJob j = { &p, real, out, dv->w };
        comp_parallel_rows(dv->h, pixel_rows, &j);
    }
    for (int i = 0; i < d->nin; i++)
        if (real[i].image) cv_release(&real[i]);
    return ok;
}

// ---------------------------------------------------------------------------------------------------------------------
// Filter kernels (BLI_math_filter)
// ---------------------------------------------------------------------------------------------------------------------

static float filt_quadratic(float x) {
    if (x < 0.0f) x = -x;
    if (x < 0.5f) return 0.75f - (x * x);
    if (x < 1.5f) return 0.50f * (x - 1.5f) * (x - 1.5f);
    return 0.0f;
}
static float filt_cubic(float x) {
    float x2 = x * x;
    if (x < 0.0f) x = -x;
    if (x < 1.0f) return 0.5f * x * x2 - x2 + 2.0f / 3.0f;
    if (x < 2.0f) return (2.0f - x) * (2.0f - x) * (2.0f - x) / 6.0f;
    return 0.0f;
}
static float filt_catrom(float x) {
    float x2 = x * x;
    if (x < 0.0f) x = -x;
    if (x < 1.0f) return 1.5f * x2 * x - 2.5f * x2 + 1.0f;
    if (x < 2.0f) return -0.5f * x2 * x + 2.5f * x2 - 4.0f * x + 2.0f;
    return 0.0f;
}
static float filt_mitchell(float x) {
    float b = 1.0f / 3.0f, c = 1.0f / 3.0f;
    float p0 = (6.0f - 2.0f * b) / 6.0f, p2 = (-18.0f + 12.0f * b + 6.0f * c) / 6.0f, p3 = (12.0f - 9.0f * b - 6.0f * c) / 6.0f;
    float q0 = (8.0f * b + 24.0f * c) / 6.0f, q1 = (-12.0f * b - 48.0f * c) / 6.0f, q2 = (6.0f * b + 30.0f * c) / 6.0f,
          q3 = (-b - 6.0f * c) / 6.0f;
    if (x < -2.0f) return 0.0f;
    if (x < -1.0f) return (q0 - x * (q1 - x * (q2 - x * q3)));
    if (x < 0.0f) return (p0 + x * x * (p2 - x * p3));
    if (x < 1.0f) return (p0 + x * x * (p2 + x * p3));
    if (x < 2.0f) return (q0 + x * (q1 + x * (q2 + x * q3)));
    return 0.0f;
}

float comp_filter_kernel(int type, float x) {
    const float scale = 1.6f;
    x = fabsf(x);
    switch (type) {
    case CMP_BLUR_BOX: return x > 1.0f ? 0.0f : 1.0f;
    case CMP_BLUR_TENT: return x > 1.0f ? 0.0f : 1.0f - x;
    case CMP_BLUR_QUAD: return filt_quadratic(x * scale);
    case CMP_BLUR_CUBIC: return filt_cubic(x * scale);
    case CMP_BLUR_CATROM: return filt_catrom(x * scale);
    case CMP_BLUR_MITCH: return filt_mitchell(x * scale);
    default: { // Gauss and Fast Gauss
        const float two_scale2 = 2.0f * scale * scale;
        x *= 3.0f * scale;
        return 1.0f / sqrtf(3.14159265358979f * two_scale2) * expf(-x * x / two_scale2);
    }
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// The tree: hashes, cache and evaluation
// ---------------------------------------------------------------------------------------------------------------------

#define CACHE_SLOTS 1024

typedef struct CacheEntry {
    uint64_t hash; // 0: free
    int nout;
    CompVal out[NODE_MAX_OUT];
    size_t bytes;
    double cost_ms;
    uint64_t used; // evaluation counter of the last use
} CacheEntry;

struct Compositor {
    CacheEntry cache[CACHE_SLOTS];
    uint64_t counter;
    // The render passes as images (flipped to bottom-up, premultiplied RGBA), remade when the revision changes
    uint64_t pass_rev;
    int pass_w, pass_h;
    bool pass_valid;
    CompVal pass[CMP_RL_COUNT];
    CompStats stats;
};

Compositor* comp_create(void) {
    Compositor* c = calloc(1, sizeof *c);
    return c;
}

static void entry_free(CacheEntry* e) {
    for (int o = 0; o < e->nout; o++) cv_release(&e->out[o]);
    memset(e, 0, sizeof *e);
}

void comp_clear_cache(Compositor* c) {
    if (!c) return;
    for (int i = 0; i < CACHE_SLOTS; i++)
        if (c->cache[i].hash) entry_free(&c->cache[i]);
    for (int k = 0; k < CMP_RL_COUNT; k++) cv_release(&c->pass[k]);
    c->pass_valid = false;
}

void comp_free(Compositor* c) {
    if (!c) return;
    comp_clear_cache(c);
    free(c);
}

const CompStats* comp_stats(const Compositor* c) { return &c->stats; }

static CacheEntry* cache_find(Compositor* c, uint64_t h) {
    for (int k = 0; k < CACHE_SLOTS; k++) {
        CacheEntry* e = &c->cache[(h + (uint64_t)k) % CACHE_SLOTS];
        if (e->hash == h) return e;
        if (!e->hash) return NULL;
    }
    return NULL;
}

static void cache_rehash_remove(Compositor* c, int slot) { // linear probing: re-insert the run after a removal
    entry_free(&c->cache[slot]);
    for (int k = 1; k < CACHE_SLOTS; k++) {
        int i = (slot + k) % CACHE_SLOTS;
        if (!c->cache[i].hash) break;
        CacheEntry e = c->cache[i];
        memset(&c->cache[i], 0, sizeof c->cache[i]);
        for (int m = 0; m < CACHE_SLOTS; m++) {
            CacheEntry* t = &c->cache[(e.hash + (uint64_t)m) % CACHE_SLOTS];
            if (!t->hash) {
                *t = e;
                break;
            }
        }
    }
}

static CacheEntry* cache_insert(Compositor* c, uint64_t h) {
    for (int k = 0; k < CACHE_SLOTS; k++) {
        CacheEntry* e = &c->cache[(h + (uint64_t)k) % CACHE_SLOTS];
        if (!e->hash) {
            e->hash = h;
            return e;
        }
    }
    // Full: drop the least recently used
    int lru = 0;
    for (int i = 1; i < CACHE_SLOTS; i++)
        if (c->cache[i].used < c->cache[lru].used) lru = i;
    cache_rehash_remove(c, lru);
    return cache_insert(c, h);
}

static size_t val_bytes(const CompVal* v) { return v->image && v->buf ? v->buf->floats * sizeof(float) : 0; }

static uint64_t fnv(uint64_t h, const void* data, size_t n) {
    const unsigned char* p = data;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

// What a node's own settings contribute to its hash (not its position, selection or label).
static uint64_t node_own_hash(const Node* n) {
    const NodeDef* d = node_def(n->type);
    uint64_t h = 1469598103934665603ull;
    h = fnv(h, &n->type, sizeof n->type);
    h = fnv(h, n->prop, sizeof n->prop);
    if (d) h = fnv(h, n->in, sizeof n->in[0] * (size_t)d->nin);
    h = fnv(h, n->value, sizeof n->value);
    h = fnv(h, &n->ramp_count, sizeof n->ramp_count);
    if (n->ramp_count > 0 && n->ramp_count <= RAMP_MAX_STOPS) h = fnv(h, n->ramp, sizeof n->ramp[0] * (size_t)n->ramp_count);
    h = fnv(h, n->image, strlen(n->image));
    return h;
}

uint64_t comp_tree_hash(const NodeTree* t) {
    uint64_t h = 1469598103934665603ull;
    h = fnv(h, &t->node_count, sizeof t->node_count);
    h = fnv(h, &t->active, sizeof t->active);
    for (int i = 0; i < t->node_count; i++) {
        uint64_t nh = node_own_hash(&t->nodes[i]);
        h = fnv(h, &nh, sizeof nh);
    }
    h = fnv(h, &t->link_count, sizeof t->link_count);
    h = fnv(h, t->links, sizeof t->links[0] * (size_t)t->link_count);
    return h;
}

int comp_active_viewer(const NodeTree* t) {
    if (t->active >= 0 && t->active < t->node_count && t->nodes[t->active].type == CMP_NODE_VIEWER) return t->active;
    for (int i = 0; i < t->node_count; i++)
        if (t->nodes[i].type == CMP_NODE_VIEWER) return i;
    return -1;
}

int comp_output_node(const NodeTree* t) {
    for (int i = 0; i < t->node_count; i++)
        if (t->nodes[i].type == CMP_NODE_GROUP_OUTPUT) return i;
    for (int i = 0; i < t->node_count; i++)
        if (t->nodes[i].type == CMP_NODE_COMPOSITE) return i;
    return -1;
}

void comp_tree_default(NodeTree* t) {
    nodetree_init(t);
    int rl = nodetree_add_node(t, CMP_NODE_RLAYERS, -300.0f, -80.0f);
    int go = nodetree_add_node(t, CMP_NODE_GROUP_OUTPUT, 100.0f, -80.0f);
    int vw = nodetree_add_node(t, CMP_NODE_VIEWER, 100.0f, 60.0f);
    nodetree_link(t, rl, CMP_RL_IMAGE, go, 0);
    nodetree_link(t, rl, CMP_RL_IMAGE, vw, 0);
    t->active = vw;
    t->view_x = -380.0f;
    t->view_y = -160.0f;
}

// --- Render passes ---------------------------------------------------------------------------------------------------

typedef struct PassJob {
    const float* src;
    int sch;   // source channels
    float* dst; // 1 or 4 channels, bottom-up
    int dch;
    int w, h;
    const float* alpha; // premultiply the color by it
    float fill_a;       // alpha when the source has 3 channels and no alpha buffer
} PassJob;

static void pass_rows(void* arg, int y0, int y1) {
    PassJob* j = arg;
    for (int y = y0; y < y1; y++) {
        const float* s = j->src + (size_t)(j->h - 1 - y) * j->w * j->sch;
        const float* a = j->alpha ? j->alpha + (size_t)(j->h - 1 - y) * j->w : NULL;
        float* d = j->dst + (size_t)y * j->w * j->dch;
        for (int x = 0; x < j->w; x++) {
            if (j->dch == 1) {
                d[x] = s[(size_t)x * j->sch];
                continue;
            }
            float* o = d + (size_t)x * 4;
            const float* p = s + (size_t)x * j->sch;
            o[0] = p[0], o[1] = j->sch > 1 ? p[1] : p[0], o[2] = j->sch > 2 ? p[2] : p[0];
            o[3] = j->sch > 3 ? p[3] : (a ? a[x] : j->fill_a);
        }
    }
}

static bool import_pass(CompCtx* x, const float* src, int sch, int kind, const float* alpha, float fill_a, CompVal* v) {
    Compositor* c = x->c;
    if (!cv_alloc(x, v, kind, c->pass_w, c->pass_h, NULL)) return false;
    PassJob j = { src, sch, cv_data(v), cv_channels(kind), c->pass_w, c->pass_h, alpha, fill_a };
    comp_parallel_rows(c->pass_h, pass_rows, &j);
    return true;
}

static bool load_passes(CompCtx* x) {
    Compositor* c = x->c;
    const CompPasses* p = x->in->passes;
    if (!p || !p->combined || p->width <= 0 || p->height <= 0) {
        for (int k = 0; k < CMP_RL_COUNT; k++) cv_release(&c->pass[k]);
        c->pass_valid = false;
        return true;
    }
    if (c->pass_valid && c->pass_rev == p->revision && c->pass_w == p->width && c->pass_h == p->height) return true;
    for (int k = 0; k < CMP_RL_COUNT; k++) cv_release(&c->pass[k]);
    c->pass_w = p->width;
    c->pass_h = p->height;
    bool ok = import_pass(x, p->combined, 3, CV_COLOR, p->alpha, 1.0f, &c->pass[CMP_RL_IMAGE]);
    if (ok && p->alpha) ok = import_pass(x, p->alpha, 1, CV_FLOAT, NULL, 1, &c->pass[CMP_RL_ALPHA]);
    else cv_single(&c->pass[CMP_RL_ALPHA], CV_FLOAT, 1, 1, 1, 1);
    if (ok && p->depth) ok = import_pass(x, p->depth, 1, CV_FLOAT, NULL, 1, &c->pass[CMP_RL_DEPTH]);
    else cv_single(&c->pass[CMP_RL_DEPTH], CV_FLOAT, 1e10f, 0, 0, 1);
    if (ok && p->normal) ok = import_pass(x, p->normal, 3, CV_VECTOR, NULL, 0, &c->pass[CMP_RL_NORMAL]);
    else cv_single(&c->pass[CMP_RL_NORMAL], CV_VECTOR, 0, 0, 0, 0);
    if (ok && p->albedo) ok = import_pass(x, p->albedo, 3, CV_COLOR, NULL, 1, &c->pass[CMP_RL_DIFFCOL]);
    else cv_single(&c->pass[CMP_RL_DIFFCOL], CV_COLOR, 0, 0, 0, 1);
    if (ok && p->noisy) ok = import_pass(x, p->noisy, 3, CV_COLOR, p->alpha, 1, &c->pass[CMP_RL_NOISY]);
    else if (ok) cv_share(&c->pass[CMP_RL_NOISY], &c->pass[CMP_RL_IMAGE]);
    if (ok && p->vector) ok = import_pass(x, p->vector, 4, CV_VECTOR, NULL, 0, &c->pass[CMP_RL_VECTOR]);
    else cv_single(&c->pass[CMP_RL_VECTOR], CV_VECTOR, 0, 0, 0, 0);
    if (ok && p->ao) ok = import_pass(x, p->ao, 1, CV_FLOAT, NULL, 1, &c->pass[CMP_RL_AO]);
    else cv_single(&c->pass[CMP_RL_AO], CV_FLOAT, 1, 1, 1, 1);
    if (ok && p->shadow) ok = import_pass(x, p->shadow, 1, CV_FLOAT, NULL, 1, &c->pass[CMP_RL_SHADOW]);
    else cv_single(&c->pass[CMP_RL_SHADOW], CV_FLOAT, 1, 1, 1, 1);
    if (ok && p->object_matte) ok = import_pass(x, p->object_matte, 1, CV_FLOAT, NULL, 1, &c->pass[CMP_RL_OBJECT_MATTE]);
    else cv_single(&c->pass[CMP_RL_OBJECT_MATTE], CV_FLOAT, 1, 1, 1, 1);
    if (ok && p->catcher_matte)
        ok = import_pass(x, p->catcher_matte, 1, CV_FLOAT, NULL, 1, &c->pass[CMP_RL_CATCHER_MATTE]);
    else cv_single(&c->pass[CMP_RL_CATCHER_MATTE], CV_FLOAT, 0, 0, 0, 1);
    if (ok && p->volume) ok = import_pass(x, p->volume, 3, CV_COLOR, NULL, 1.0f, &c->pass[CMP_RL_VOLUME]);
    else cv_single(&c->pass[CMP_RL_VOLUME], CV_COLOR, 0, 0, 0, 1);
    if (ok) {
        cv_share(&c->pass[CMP_RL_DENOISE_NORMAL], &c->pass[CMP_RL_NORMAL]);
        cv_share(&c->pass[CMP_RL_DENOISE_ALBEDO], &c->pass[CMP_RL_DIFFCOL]);
    }
    c->pass_valid = ok;
    c->pass_rev = p->revision;
    return ok;
}

// --- Evaluation --------------------------------------------------------------------------------------------------------

typedef struct EvalState {
    CompCtx* x;
    const NodeTree* t;
    int link_of[NT_MAX_NODES][NODE_MAX_IN]; // link index feeding each input, -1
    uint64_t hash[NT_MAX_NODES];
    bool hashed[NT_MAX_NODES], visiting[NT_MAX_NODES];
    CacheEntry* entry[NT_MAX_NODES]; // the node's outputs this evaluation
    uint64_t ctx_hash;
} EvalState;

static int sock_kind(int type) { return type == SOCK_FLOAT ? CV_FLOAT : type == SOCK_VECTOR ? CV_VECTOR : CV_COLOR; }

static uint64_t node_hash(EvalState* s, int ni) {
    if (s->hashed[ni]) return s->hash[ni];
    if (s->visiting[ni]) return 0; // a cycle (nodetree_link refuses them)
    s->visiting[ni] = true;
    const Node* n = &s->t->nodes[ni];
    const NodeDef* d = node_def(n->type);
    uint64_t h = node_own_hash(n);
    h = fnv(h, &s->ctx_hash, sizeof s->ctx_hash);
    for (int i = 0; d && i < d->nin; i++) {
        int l = s->link_of[ni][i];
        if (l < 0) continue;
        const NodeLink* k = &s->t->links[l];
        uint64_t uh = node_hash(s, k->from);
        h = fnv(h, &i, sizeof i);
        h = fnv(h, &uh, sizeof uh);
        h = fnv(h, &k->from_sock, sizeof k->from_sock);
    }
    if (n->type == CMP_NODE_RLAYERS || n->type == CMP_NODE_CRYPTOMATTE) { // the render's passes (the ID passes follow it)
        const CompPasses* p = s->x->in->passes;
        uint64_t r = p ? p->revision : 0;
        h = fnv(h, &r, sizeof r);
    }
    if ((n->type == CMP_NODE_MOVIECLIP || n->type == CMP_NODE_MOVIE_DISTORTION || n->type == CMP_NODE_STABILIZE ||
         n->type == CMP_NODE_TRACK_COMPOSITE) &&
        s->x->in->clip) {
        const CompClip* cl = n->image[0] ? s->x->in->clip(s->x->in->clip_user, n->image, s->x->in->frame) : NULL;
        uint64_t r = cl ? cl->revision + 1 : 0;
        h = fnv(h, &r, sizeof r);
        h = fnv(h, &s->x->in->frame, sizeof s->x->in->frame);
    }
    if (n->type == CMP_NODE_MASK && n->image[0] && s->x->in->mask) {
        const struct Mask* m = s->x->in->mask(s->x->in->mask_user, n->image);
        uint64_t r = m ? mask_hash(m, (float)s->x->in->frame) : 0;
        h = fnv(h, &r, sizeof r);
        int rs[2] = { s->x->render_w, s->x->render_h };
        h = fnv(h, rs, sizeof rs);
    }
    if (n->type == CMP_NODE_IMAGE && n->image[0] && s->x->in->image) {
        const CompImagePixels* im = s->x->in->image(s->x->in->image_user, n->image);
        uint64_t r = im ? im->revision + 1 : 0;
        h = fnv(h, &r, sizeof r);
    }
    if (h == 0) h = 1;
    s->visiting[ni] = false;
    s->hashed[ni] = true;
    s->hash[ni] = h;
    return h;
}

static bool eval_node(EvalState* s, int ni);

// The value at node ni's input i: the linked output converted to the socket's kind, or the unlinked value.
static bool input_value(EvalState* s, int ni, int i, CompVal* v) {
    const Node* n = &s->t->nodes[ni];
    const SocketDef* sd = &node_def(n->type)->in[i];
    int kind = sock_kind(sd->type);
    int l = s->link_of[ni][i];
    if (l >= 0) {
        const NodeLink* k = &s->t->links[l];
        if (!eval_node(s, k->from)) return false;
        CacheEntry* e = s->entry[k->from];
        if (k->from_sock < e->nout) return cv_convert(s->x, &e->out[k->from_sock], kind, v);
    }
    const float* u = n->in[i];
    if (kind == CV_FLOAT) cv_single(v, kind, u[0], u[0], u[0], 1.0f);
    else if (kind == CV_VECTOR) cv_single(v, kind, u[0], u[1], (sd->flags & SOCKF_VEC2) ? 0.0f : u[2], 0.0f);
    else cv_single(v, kind, u[0], u[1], u[2], u[3]);
    return true;
}

static bool exec_inputs(CompCtx* x, const Node* n, CompVal* out) {
    Compositor* c = x->c;
    switch (n->type) {
    case CMP_NODE_RLAYERS:
        for (int o = 0; o < CMP_RL_COUNT; o++) {
            if (c->pass_valid) cv_share(&out[o], &c->pass[o]);
            else if (o == CMP_RL_DEPTH) cv_single(&out[o], CV_FLOAT, 1e10f, 0, 0, 1);
            else {
                bool one = o == CMP_RL_IMAGE || o == CMP_RL_ALPHA || o == CMP_RL_AO || o == CMP_RL_SHADOW || o == CMP_RL_OBJECT_MATTE;
                float v = one ? 1.0f : 0.0f;
                cv_single(&out[o], out[o].kind, v, v, v, o == CMP_RL_IMAGE || o == CMP_RL_ALPHA ? 1.0f : v);
            }
        }
        return true;
    case CMP_NODE_IMAGE: {
        const CompImagePixels* im = n->image[0] && x->in->image ? x->in->image(x->in->image_user, n->image) : NULL;
        if (!im || !im->rgba || im->width <= 0 || im->height <= 0) {
            cv_single(&out[0], CV_COLOR, 0, 0, 0, 0);
            cv_single(&out[1], CV_FLOAT, 0, 0, 0, 1);
            return true;
        }
        if (!cv_alloc(x, &out[0], CV_COLOR, im->width, im->height, NULL)) return false;
        memcpy(cv_data(&out[0]), im->rgba, (size_t)im->width * im->height * 4 * sizeof(float));
        if (!cv_alloc(x, &out[1], CV_FLOAT, im->width, im->height, NULL)) return false;
        float* a = cv_data(&out[1]);
        for (size_t p = 0; p < (size_t)im->width * im->height; p++) a[p] = im->rgba[p * 4 + 3];
        return true;
    }
    case CMP_NODE_RGB: cv_single(&out[0], CV_COLOR, n->value[0], n->value[1], n->value[2], n->value[3]); return true;
    case NODE_VALUE: cv_single(&out[0], CV_FLOAT, n->value[0], 0, 0, 1); return true;
    case NODE_RGB: cv_single(&out[0], CV_COLOR, n->value[0], n->value[1], n->value[2], 1); return true;
    default: return false;
    }
}

// Mask: the mask datablock rasterized at the scene's size or a fixed one (Blender's CompositorNodeMask).
static bool exec_mask_node(CompCtx* x, const Node* n, CompVal* out) {
    const struct Mask* m = n->image[0] && x->in->mask ? x->in->mask(x->in->mask_user, n->image) : NULL;
    if (!m) {
        cv_single(&out[0], CV_FLOAT, 0, 0, 0, 1);
        return true;
    }
    int w = x->render_w, h = x->render_h;
    if (cmp_menu(n, 0) != CMP_MASK_SIZE_SCENE) w = (int)lrintf(n->in[1][0]), h = (int)lrintf(n->in[2][0]);
    if (w < 1 || h < 1) {
        cv_single(&out[0], CV_FLOAT, 0, 0, 0, 1);
        return true;
    }
    if (!cv_alloc(x, &out[0], CV_FLOAT, w, h, NULL)) return false;
    MaskRasterOptions o;
    mask_raster_options_default(&o, w, h, (float)x->in->frame);
    o.feather = cmp_bool(n, 3);
    o.motion_blur = cmp_bool(n, 4);
    o.samples = (int)lrintf(n->in[5][0]);
    o.shutter = n->in[6][0];
    o.render = true;
    if (!mask_rasterize(m, &o, cv_data(&out[0]))) {
        comp_fail(x, TR("Memória insuficiente."));
        return false;
    }
    return true;
}

// Cryptomatte: the matte of the node's names from the render's ID pass; the image times the matte; and the Pick
// image the eyedropper reads (the id in red, two hues of its bits in green and blue, as the specification's preview).
static bool exec_cryptomatte(CompCtx* x, const Node* n, CompVal* in, CompVal* out) {
    int kind = cmp_menu(n, 1);
    const CryptoPass* p = x->in->crypto ? x->in->crypto(x->in->crypto_user, kind < 0 || kind >= CRYPTO_KIND_COUNT ? 0 : kind) : NULL;
    if (!p || !p->ranks || p->w <= 0 || p->h <= 0) {
        cv_single(&out[0], CV_COLOR, 0, 0, 0, 0);
        cv_single(&out[1], CV_FLOAT, 0, 0, 0, 1);
        cv_single(&out[2], CV_COLOR, 0, 0, 0, 1);
        return true;
    }
    int w = p->w, h = p->h;
    size_t np = (size_t)w * h;
    float ids[64];
    int nids = crypto_parse_ids(n->image, ids, 64);
    float* top = malloc(np * sizeof(float));
    if (!top) {
        comp_fail(x, TR("Memória insuficiente."));
        return false;
    }
    crypto_matte(p, ids, nids, top); // top row first; the compositor's images have row 0 at the bottom
    CompVal img;
    memset(&img, 0, sizeof img);
    bool ok = cv_alloc(x, &out[1], CV_FLOAT, w, h, NULL) && cv_alloc(x, &out[2], CV_COLOR, w, h, NULL) && cv_alloc(x, &out[0], CV_COLOR, w, h, NULL) &&
              cv_realize(x, &in[0], w, h, out[0].xf, &img);
    if (ok) {
        float* m = cv_data(&out[1]);
        float* pick = cv_data(&out[2]);
        float* o = cv_data(&out[0]);
        for (int y = 0; y < h; y++)
            for (int xx = 0; xx < w; xx++) {
                size_t d = (size_t)y * w + xx, s = (size_t)(h - 1 - y) * w + xx;
                m[d] = top[s];
                float id = p->ranks[s * p->levels * 2 + 1] > 0.0f ? p->ranks[s * p->levels * 2] : 0.0f;
                uint32_t bits;
                memcpy(&bits, &id, 4);
                pick[d * 4] = id;
                pick[d * 4 + 1] = (float)(bits << 8) / 4294967295.0f;
                pick[d * 4 + 2] = (float)(bits << 16) / 4294967295.0f;
                pick[d * 4 + 3] = 1.0f;
                float c[4];
                cv_get(&img, (int)d, c);
                for (int k = 0; k < 4; k++) o[d * 4 + k] = c[k] * top[s]; // premultiplied: the alpha goes with it
            }
    }
    if (img.image) cv_release(&img);
    free(top);
    return ok;
}

static bool exec_node(CompCtx* x, const Node* n, CompVal* in, CompVal* out) {
    if (comp_is_pixel_node(n->type)) return comp_exec_pixel(x, n, in, out);
    switch (n->type) {
    case CMP_NODE_RLAYERS:
    case CMP_NODE_IMAGE:
    case CMP_NODE_RGB:
    case NODE_VALUE:
    case NODE_RGB: return exec_inputs(x, n, out);
    case CMP_NODE_GROUP_INPUT: return true;
    case CMP_NODE_MASK: return exec_mask_node(x, n, out);
    case CMP_NODE_CRYPTOMATTE: return exec_cryptomatte(x, n, in, out);
    case CMP_NODE_BLUR:
    case CMP_NODE_BOKEH_BLUR:
    case CMP_NODE_BOKEH_IMAGE:
    case CMP_NODE_FILTER:
    case CMP_NODE_DILATE_ERODE:
    case CMP_NODE_KUWAHARA:
    case CMP_NODE_PIXELATE:
    case CMP_NODE_DENOISE:
    case CMP_NODE_VECTOR_BLUR: return comp_exec_filter(x, n, in, out);
    case CMP_NODE_GLARE: return comp_exec_glare(x, n, in, out);
    case CMP_NODE_DEFOCUS: return comp_exec_defocus(x, n, in, out);
    case CMP_NODE_TRANSFORM:
    case CMP_NODE_SCALE:
    case CMP_NODE_TRANSLATE:
    case CMP_NODE_ROTATE:
    case CMP_NODE_CROP:
    case CMP_NODE_FLIP:
    case CMP_NODE_LENS_DIST: return comp_exec_transform(x, n, in, out);
    case CMP_NODE_KEYING:
    case CMP_NODE_CHROMA_MATTE:
    case CMP_NODE_ELLIPSE_MASK:
    case CMP_NODE_BOX_MASK:
    case CMP_NODE_Z_COMBINE:
    case CMP_NODE_SWITCH:
    case CMP_NODE_SPLIT:
    case CMP_NODE_NORMALIZE:
    case CMP_NODE_TONEMAP: return comp_exec_matte(x, n, in, out);
    case CMP_NODE_MOVIECLIP:
    case CMP_NODE_MOVIE_DISTORTION:
    case CMP_NODE_STABILIZE:
    case CMP_NODE_TRACK_COMPOSITE: return comp_exec_tracking(x, n, in, out);
    default: // an unknown / unsupported type: its outputs are zero
        return true;
    }
}

static bool eval_node(EvalState* s, int ni) {
    if (s->entry[ni]) return true;
    CompCtx* x = s->x;
    if (comp_cancelled(x)) return false;
    const Node* n = &s->t->nodes[ni];
    const NodeDef* d = node_def(n->type);
    if (!d) return false;
    uint64_t h = node_hash(s, ni);
    Compositor* c = x->c;
    CacheEntry* e = cache_find(c, h);
    if (e) {
        e->used = c->counter;
        s->entry[ni] = e;
        c->stats.nodes_cached++;
        return true;
    }
    CompVal in[NODE_MAX_IN];
    memset(in, 0, sizeof in);
    bool ok = true;
    int got = 0;
    for (int i = 0; i < d->nin && ok; i++, got++) ok = input_value(s, ni, i, &in[i]);
    if (!ok) {
        for (int i = 0; i < got; i++) cv_release(&in[i]);
        return false;
    }
    CompVal out[NODE_MAX_OUT];
    memset(out, 0, sizeof out);
    for (int o = 0; o < d->nout; o++) cv_single(&out[o], sock_kind(d->out[o].type), 0, 0, 0, 1);
    double t0 = tl_time_seconds();
    ok = exec_node(x, n, in, out) && !x->failed;
    double ms = (tl_time_seconds() - t0) * 1000.0;
    for (int i = 0; i < d->nin; i++) cv_release(&in[i]);
    if (!ok || comp_cancelled(x)) {
        for (int o = 0; o < d->nout; o++) cv_release(&out[o]);
        return false;
    }
    e = cache_insert(c, h);
    e->nout = d->nout;
    memcpy(e->out, out, sizeof out[0] * (size_t)d->nout);
    e->bytes = 0;
    for (int o = 0; o < d->nout; o++) e->bytes += val_bytes(&out[o]);
    e->cost_ms = ms;
    e->used = c->counter;
    s->entry[ni] = e;
    c->stats.nodes_run++;
    c->stats.node_ms[ni] = ms;
    return true;
}

// Copies a value realized on a domain into an RGBA result.
static bool to_result(CompCtx* x, const CompVal* v, int w, int h, const float* xf, CompImage* r) {
    CompVal real, col;
    if (!cv_convert(x, v, CV_COLOR, &col)) return false;
    bool ok = true;
    if (!col.image) {

        r->width = w, r->height = h;
        r->rgba = malloc((size_t)w * h * 4 * sizeof(float));
        if (!r->rgba) ok = false;
        for (size_t p = 0; ok && p < (size_t)w * h; p++) memcpy(r->rgba + p * 4, col.v, 4 * sizeof(float));
        cv_release(&col);
        return ok;
    }
    if (!xf) {
        ok = cv_realize_rotation_scale(x, &col, &real);
        w = real.w, h = real.h;
    } else {
        ok = cv_realize(x, &col, w, h, xf, &real);
    }
    cv_release(&col);
    if (!ok) return false;
    free(r->rgba);
    r->width = w, r->height = h;
    r->rgba = malloc((size_t)w * h * 4 * sizeof(float));
    if (r->rgba) memcpy(r->rgba, cv_data(&real), (size_t)w * h * 4 * sizeof(float));
    else ok = false;
    cv_release(&real);
    if (!ok) comp_fail(x, TR("Memória insuficiente para a composição"));
    return ok;
}

bool comp_write_file_output(CompCtx* x, const Node* n, const CompImage* img); // comp_matte.c

static void evict(Compositor* c, size_t budget) {
    size_t total = 0;
    for (int i = 0; i < CACHE_SLOTS; i++) total += c->cache[i].hash ? c->cache[i].bytes : 0;
    while (total > budget) {
        // the entry not used now, or the cheapest to recompute per byte
        int best = -1;
        double best_score = 1e300;
        for (int i = 0; i < CACHE_SLOTS; i++) {
            CacheEntry* e = &c->cache[i];
            if (!e->hash || !e->bytes) continue;
            double score = (e->used == c->counter ? 1e6 : 0.0) + e->cost_ms / (double)e->bytes * 1e6;
            if (score < best_score) best_score = score, best = i;
        }
        if (best < 0) break;
        total -= c->cache[best].bytes;
        cache_rehash_remove(c, best);
    }
    c->stats.cache_bytes = total;
}

bool comp_evaluate(Compositor* c, const NodeTree* t, const CompInput* in, CompImage* composite, CompImage* viewer,
                   char* err, size_t err_cap) {
    if (err && err_cap) err[0] = '\0';
    CompCtx x = { c, in, t, in->render_w, in->render_h, err, err_cap, false };
    if (x.render_w <= 0 || x.render_h <= 0) {
        x.render_w = in->passes && in->passes->width > 0 ? in->passes->width : 1920;
        x.render_h = in->passes && in->passes->height > 0 ? in->passes->height : 1080;
    }
    double t0 = tl_time_seconds();
    c->counter++;
    memset(&c->stats, 0, sizeof c->stats);
    EvalState* s = calloc(1, sizeof *s);
    if (!s) {
        comp_fail(&x, TR("Memória insuficiente para a composição"));
        return false;
    }
    s->x = &x;
    s->t = t;
    for (int i = 0; i < NT_MAX_NODES; i++)
        for (int k = 0; k < NODE_MAX_IN; k++) s->link_of[i][k] = -1;
    for (int l = 0; l < t->link_count; l++) {
        const NodeLink* k = &t->links[l];
        if (k->to >= 0 && k->to < t->node_count && k->to_sock >= 0 && k->to_sock < NODE_MAX_IN && k->from >= 0 &&
            k->from < t->node_count)
            s->link_of[k->to][k->to_sock] = l;
    }
    s->ctx_hash = fnv(1469598103934665603ull, &x.render_w, sizeof x.render_w);
    s->ctx_hash = fnv(s->ctx_hash, &x.render_h, sizeof x.render_h);
    bool ok = load_passes(&x);
    float ident[6];
    xf_identity(ident);
    // The composite output
    int on = comp_output_node(t);
    if (composite) memset(composite, 0, sizeof *composite);
    if (ok && on >= 0 && composite) {
        CompVal v;
        ok = input_value(s, on, 0, &v);
        if (ok) {
            ok = to_result(&x, &v, x.render_w, x.render_h, ident, composite);
            cv_release(&v);
        }
    }
    int vn = comp_active_viewer(t);
    if (viewer) memset(viewer, 0, sizeof *viewer);
    if (ok && vn >= 0 && viewer) {
        CompVal v;
        ok = input_value(s, vn, 0, &v);
        if (ok) {
            if (v.image) ok = to_result(&x, &v, 0, 0, NULL, viewer);
            else ok = to_result(&x, &v, x.render_w, x.render_h, ident, viewer);
            cv_release(&v);
        }
    }
    // File Outputs
    for (int i = 0; ok && in->write_files && i < t->node_count; i++) {
        if (t->nodes[i].type != CMP_NODE_FILE_OUTPUT || nodetree_input_link(t, i, 0) < 0) continue;
        CompVal v;
        CompImage img = { 0 };
        ok = input_value(s, i, 0, &v);
        if (ok) {
            ok = to_result(&x, &v, x.render_w, x.render_h, ident, &img);
            cv_release(&v);
        }
        if (ok && comp_write_file_output(&x, &t->nodes[i], &img)) c->stats.files_written++;
        free(img.rgba);
    }
    free(s);
    evict(c, in->cache_budget ? in->cache_budget : (size_t)2 << 30);
    c->stats.ms = (tl_time_seconds() - t0) * 1000.0;
    if (!ok && !x.failed && comp_cancelled(&x) && err && err_cap) snprintf(err, err_cap, "%s", TR("Composição cancelada"));
    return ok && !x.failed;
}

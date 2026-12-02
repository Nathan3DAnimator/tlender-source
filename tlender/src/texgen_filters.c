// The filters of the texture layers (image -> image), on the thread pool. Edges wrap around: layer textures tile, so
// a blur conserves the mean exactly and a tileable input stays tileable.
//
// - Blur: 3 box passes (running sums, O(1) per pixel at any radius) approximate a gaussian of sigma = radius / 2.
// - Normal from height: central differences, n = normalize(-s dh/du, -s dh/dv, 1) with s = strength * 0.02 (a height of
//   1 is 2% of the UV square), OpenGL (DirectX flips green). Height from normal inverts it: the Poisson equation
//   lap(h) = div(g) with periodic edges, solved coarse to fine (red-black Gauss-Seidel on an image pyramid), then
//   centered at 0.5 and normalized by its largest deviation.
// - Combine normals: Reoriented Normal Mapping (Barre-Brisebois and Hill) of the layer's normal over the baked one.
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "kernel/texgen_kernel.h"
#include "platform.h"
#include "texgen_internal.h"

#define FMIN(a, b) ((a) < (b) ? (a) : (b))
#define FMAX(a, b) ((a) > (b) ? (a) : (b))

static inline int wrapi(int i, int n) {
    if ((unsigned)i < (unsigned)n) return i;
    i %= n;
    return i < 0 ? i + n : i;
}

// --- Box blur -------------------------------------------------------------------------------------------------------

typedef struct BoxJob {
    float* data;
    int W, H, ch, r, strip;
} BoxJob;

// One row: the row extended by r on both sides (wrapping), then a running sum over all channels at once.
static void box_rows(void* arg, int y) {
    BoxJob* j = arg;
    int W = j->W, ch = j->ch, r = j->r, n = W + 2 * r + 1;
    float* row = j->data + (size_t)y * W * ch;
    float* ext = malloc(sizeof(float) * (size_t)n * ch);
    if (!ext) return;
    for (int i = 0; i < n; i++) memcpy(ext + (size_t)i * ch, row + (size_t)wrapi(i - r, W) * ch, sizeof(float) * ch);
    double s[4] = { 0, 0, 0, 0 };
    float inv = 1.0f / (float)(2 * r + 1);
    for (int k = 0; k <= 2 * r; k++)
        for (int c = 0; c < ch; c++) s[c] += ext[(size_t)k * ch + c];
    for (int x = 0; x < W; x++) {
        for (int c = 0; c < ch; c++) {
            row[(size_t)x * ch + c] = (float)(s[c] * inv);
            s[c] += ext[(size_t)(x + 2 * r + 1) * ch + c] - ext[(size_t)x * ch + c];
        }
    }
    free(ext);
}

// A strip of columns: running sums down the rows, each row read as one contiguous run (cache friendly).
static void box_cols(void* arg, int blk) {
    BoxJob* j = arg;
    int W = j->W, H = j->H, ch = j->ch, r = j->r;
    int x0 = blk * j->strip, x1 = FMIN(x0 + j->strip, W), m = (x1 - x0) * ch;
    float* out = malloc(sizeof(float) * (size_t)H * m);
    double* s = malloc(sizeof(double) * (size_t)m);
    if (!out || !s) {
        free(out), free(s);
        return;
    }
    float inv = 1.0f / (float)(2 * r + 1);
    for (int k = 0; k < m; k++) s[k] = 0.0;
    for (int dy = -r; dy <= r; dy++) {
        const float* row = j->data + ((size_t)wrapi(dy, H) * W + x0) * ch;
        for (int k = 0; k < m; k++) s[k] += row[k];
    }
    for (int y = 0; y < H; y++) {
        float* o = out + (size_t)y * m;
        for (int k = 0; k < m; k++) o[k] = (float)(s[k] * inv);
        const float* add = j->data + ((size_t)wrapi(y + r + 1, H) * W + x0) * ch;
        const float* sub = j->data + ((size_t)wrapi(y - r, H) * W + x0) * ch;
        for (int k = 0; k < m; k++) s[k] += add[k] - sub[k];
    }
    for (int y = 0; y < H; y++) memcpy(j->data + ((size_t)y * W + x0) * ch, out + (size_t)y * m, sizeof(float) * m);
    free(out), free(s);
}

void tg_blur_image(float* data, int W, int H, int ch, float sigma) {
    if (!(sigma >= 0.3f)) return;
    // 3 boxes of width w approximate the gaussian: w = sqrt(12 sigma^2 / 3 + 1)
    float wi = sqrtf(4.0f * sigma * sigma + 1.0f);
    int r = (int)tg_floor((wi - 1.0f) * 0.5f + 0.5f);
    if (r < 1) r = 1;
    int rx = FMIN(r, (W - 1) / 2), ry = FMIN(r, (H - 1) / 2);
    for (int pass = 0; pass < 3; pass++) {
        if (rx > 0) {
            BoxJob j = { data, W, H, ch, rx, 0 };
            tg_parallel_for(H, box_rows, &j);
        }
        if (ry > 0) {
            BoxJob j = { data, W, H, ch, ry, 32 };
            tg_parallel_for((W + 31) / 32, box_cols, &j);
        }
    }
}

// --- Helpers --------------------------------------------------------------------------------------------------------

static void sample_wrap(const TexImage* im, float x, float y, float* out) { // pixel coordinates, centers at i + 0.5
    int W = im->width, H = im->height, ch = im->channels;
    x -= 0.5f, y -= 0.5f;
    int x0 = (int)tg_floor(x), y0 = (int)tg_floor(y);
    float fx = x - (float)x0, fy = y - (float)y0;
    int xa = wrapi(x0, W), xb = wrapi(x0 + 1, W), ya = wrapi(y0, H), yb = wrapi(y0 + 1, H);
    const float* a = im->data + ((size_t)ya * W + xa) * ch;
    const float* b = im->data + ((size_t)ya * W + xb) * ch;
    const float* c = im->data + ((size_t)yb * W + xa) * ch;
    const float* d = im->data + ((size_t)yb * W + xb) * ch;
    for (int k = 0; k < ch; k++) out[k] = (a[k] + (b[k] - a[k]) * fx) * (1 - fy) + (c[k] + (d[k] - c[k]) * fx) * fy;
}

static float luminance(const float* p, int ch) {
    return ch >= 3 ? 0.2126f * p[0] + 0.7152f * p[1] + 0.0722f * p[2] : p[0];
}

// Color channels (alpha stays out of the color operations)
static int color_ch(int ch) { return ch == 4 ? 3 : (ch == 2 ? 1 : ch); }

static float curvature_term(float curv, int mode, float gain) {
    float c = (curv - 0.5f) * 2.0f * (1.0f + gain * 9.0f);
    if (mode == 0) return tg_saturate(c);
    if (mode == 1) return tg_saturate(-c);
    return tg_saturate(fabsf(c));
}

static float map_at(const TgEval* e, MeshMapType t, int x, int y, float def) {
    const TexImage* im = e->map[t];
    if (!im) return def;
    if (im->width == e->W && im->height == e->H) return im->data[((size_t)y * e->W + x) * im->channels];
    float o[4];
    tg_map_sample(im, ((float)x + 0.5f) / e->W, ((float)y + 0.5f) / e->H, o);
    return o[0];
}

static void rgb_to_hsl_(float r, float g, float b, float* h, float* s, float* l) {
    float mx = FMAX(r, FMAX(g, b)), mn = FMIN(r, FMIN(g, b));
    *l = (mx + mn) * 0.5f;
    if (mx - mn < 1e-7f) {
        *h = *s = 0.0f;
        return;
    }
    float d = mx - mn;
    *s = *l > 0.5f ? d / (2.0f - mx - mn) : d / (mx + mn);
    float hh;
    if (mx == r) hh = (g - b) / d + (g < b ? 6.0f : 0.0f);
    else if (mx == g) hh = (b - r) / d + 2.0f;
    else hh = (r - g) / d + 4.0f;
    *h = hh / 6.0f;
}
static float hue2rgb(float p, float q, float t) {
    t -= tg_floor(t);
    if (t < 1.0f / 6.0f) return p + (q - p) * 6.0f * t;
    if (t < 0.5f) return q;
    if (t < 2.0f / 3.0f) return p + (q - p) * (2.0f / 3.0f - t) * 6.0f;
    return p;
}
static void hsl_to_rgb_(float h, float s, float l, float* r, float* g, float* b) {
    if (s <= 0.0f) {
        *r = *g = *b = l;
        return;
    }
    float q = l < 0.5f ? l * (1.0f + s) : l + s - l * s, p = 2.0f * l - q;
    *r = hue2rgb(p, q, h + 1.0f / 3.0f);
    *g = hue2rgb(p, q, h);
    *b = hue2rgb(p, q, h - 1.0f / 3.0f);
}

// Monotone cubic (Fritsch-Carlson) through (0,0), the 3 points (sorted by x) and (1,1), tabulated.
#define CURVE_LUT 1024
static void curves_lut(const TgEval* e, float* lut) {
    float px[5] = { 0, e->p[0], e->p[4], e->p[8], 1 }, py[5] = { 0, e->p[1], e->p[5], e->p[9], 1 };
    for (int i = 1; i < 4; i++) // insertion sort of the middle points
        for (int k = i; k > 1 && px[k] < px[k - 1]; k--) {
            float t = px[k];
            px[k] = px[k - 1], px[k - 1] = t;
            t = py[k], py[k] = py[k - 1], py[k - 1] = t;
        }
    float d[4], m[5];
    for (int i = 0; i < 4; i++) d[i] = px[i + 1] - px[i] > 1e-6f ? (py[i + 1] - py[i]) / (px[i + 1] - px[i]) : 0.0f;
    m[0] = d[0], m[4] = d[3];
    for (int i = 1; i < 4; i++) m[i] = d[i - 1] * d[i] <= 0.0f ? 0.0f : (d[i - 1] + d[i]) * 0.5f;
    for (int i = 0; i < 4; i++) {
        if (d[i] == 0.0f) {
            m[i] = m[i + 1] = 0.0f;
            continue;
        }
        float a = m[i] / d[i], b = m[i + 1] / d[i], s = a * a + b * b;
        if (s > 9.0f) {
            float t = 3.0f / sqrtf(s);
            m[i] = t * a * d[i], m[i + 1] = t * b * d[i];
        }
    }
    for (int k = 0; k < CURVE_LUT; k++) {
        float x = (float)k / (CURVE_LUT - 1);
        int i = 0;
        while (i < 3 && x > px[i + 1]) i++;
        float h = px[i + 1] - px[i];
        if (h < 1e-6f) {
            lut[k] = py[i + 1];
            continue;
        }
        float t = (x - px[i]) / h, t2 = t * t, t3 = t2 * t;
        float v = (2 * t3 - 3 * t2 + 1) * py[i] + (t3 - 2 * t2 + t) * h * m[i] + (-2 * t3 + 3 * t2) * py[i + 1] +
                  (t3 - t2) * h * m[i + 1];
        lut[k] = tg_saturate(v);
    }
}

void tg_curves_table(const float* params, float* lut) {
    TgEval e;
    memset(&e, 0, sizeof e);
    e.p = params;
    curves_lut(&e, lut);
}

// --- Per-pixel filters ----------------------------------------------------------------------------------------------

typedef struct PixJob {
    TgEval* e;
    const TexImage* src;
    const float* aux;  // a second image (blurred copy, slope field...) when the filter needs one
    const float* aux2;
    float lut[CURVE_LUT];
} PixJob;

static void pix_row(void* arg, int y) {
    PixJob* j = arg;
    TgEval* e = j->e;
    int W = e->W, ch = e->out->channels, sch = j->src->channels, cc = color_ch(ch);
    const float* in = j->src->data + (size_t)y * W * sch;
    float* o = e->out->data + (size_t)y * W * ch;
    int f = e->impl; // TgFilterImpl
    for (int x = 0; x < W; x++) {
        const float* s = in + (size_t)x * sch;
        float* d = o + (size_t)x * ch;
        if (ch == sch) memcpy(d, s, sizeof(float) * ch);
        switch (f) {
        case TGF_SHARPEN: {
            const float* b = j->aux + ((size_t)y * W + x) * ch;
            for (int c = 0; c < cc; c++) d[c] = s[c] + TGF(e, 0) * (s[c] - b[c]);
            break;
        }
        case TGF_HSL:
            if (cc >= 3) {
                float h, sat, l, r, g, b;
                rgb_to_hsl_(tg_saturate(s[0]), tg_saturate(s[1]), tg_saturate(s[2]), &h, &sat, &l);
                h += TGF(e, 0);
                sat = tg_saturate(sat * (1.0f + TGF(e, 1)));
                float lt = TGF(e, 2);
                l = lt >= 0 ? l + (1.0f - l) * lt : l * (1.0f + lt);
                hsl_to_rgb_(h, sat, l, &r, &g, &b);
                d[0] = r, d[1] = g, d[2] = b;
            } else {
                float lt = TGF(e, 2);
                d[0] = lt >= 0 ? s[0] + (1.0f - s[0]) * lt : s[0] * (1.0f + lt);
            }
            break;
        case TGF_LEVELS: {
            float lo = TGF(e, 0), hi = TGF(e, 1), g = TGF(e, 2) > 0.01f ? TGF(e, 2) : 0.01f, olo = TGF(e, 3), ohi = TGF(e, 4);
            for (int c = 0; c < cc; c++) {
                float t = hi - lo > 1e-6f ? tg_saturate((s[c] - lo) / (hi - lo)) : (s[c] >= lo ? 1.0f : 0.0f);
                d[c] = olo + (ohi - olo) * powf(t, 1.0f / g);
            }
            break;
        }
        case TGF_CURVES:
            for (int c = 0; c < cc; c++) d[c] = j->lut[(int)(tg_saturate(s[c]) * (CURVE_LUT - 1) + 0.5f)];
            break;
        case TGF_INVERT:
            for (int c = 0; c < cc; c++) d[c] = 1.0f - s[c];
            break;
        case TGF_CLAMP:
            for (int c = 0; c < ch; c++) d[c] = FMIN(FMAX(s[c], TGF(e, 0)), TGF(e, 1));
            break;
        case TGF_POSTERIZE: {
            int n = TGI(e, 0) < 2 ? 2 : TGI(e, 0);
            for (int c = 0; c < cc; c++) d[c] = tg_min(tg_floor(tg_saturate(s[c]) * (float)n), (float)(n - 1)) / (float)(n - 1);
            break;
        }
        case TGF_MATFX_EDGE: {
            float edge = curvature_term(map_at(e, MESHMAP_CURVATURE, x, y, 0.5f), 0, TGF(e, 1)) * TGF(e, 0);
            for (int c = 0; c < cc; c++) d[c] = s[c] + (1.0f - s[c]) * edge;
            break;
        }
        case TGF_MATFX_CAVITY: {
            float ao = map_at(e, MESHMAP_AO, x, y, 1.0f);
            float cav = FMAX(1.0f - ao, curvature_term(map_at(e, MESHMAP_CURVATURE, x, y, 0.5f), 1, TGF(e, 1)));
            for (int c = 0; c < cc; c++) d[c] = s[c] * (1.0f - TGF(e, 0) * cav);
            break;
        }
        case TGF_GRAYSCALE: d[0] = luminance(s, sch); break;
        case TGF_THRESHOLD: {
            float l = TGF(e, 0), w = TGF(e, 1) * 0.5f + 1e-5f;
            for (int c = 0; c < cc; c++) d[c] = tg_smooth(l - w, l + w, s[c]);
            break;
        }
        case TGF_MASK_BLUR: {
            int src_map = TGI(e, 1);
            float m;
            if (src_map == 0) m = 1.0f - map_at(e, MESHMAP_AO, x, y, 1.0f);
            else if (src_map == 1) m = fabsf(map_at(e, MESHMAP_CURVATURE, x, y, 0.5f) - 0.5f) * 2.0f;
            else if (src_map == 2) m = 1.0f - map_at(e, MESHMAP_THICKNESS, x, y, 1.0f);
            else m = fabsf(map_at(e, MESHMAP_HEIGHT, x, y, 0.5f) - 0.5f) * 2.0f;
            m = tg_saturate(m);
            if (TGB(e, 2)) m = 1.0f - m;
            const float* b = j->aux + ((size_t)y * W + x) * ch;
            for (int c = 0; c < ch; c++) d[c] = s[c] + (b[c] - s[c]) * m;
            break;
        }
        case TGF_DIRBLUR: {
            float a = TGF(e, 0) * 0.01745329f, len = TGF(e, 1), ca = cosf(a), sa = sinf(a);
            int n = (int)FMIN(64.0f, FMAX(1.0f, len)) + 1;
            float acc[4] = { 0, 0, 0, 0 }, t[4];
            for (int k = 0; k < n; k++) {
                float off = n > 1 ? ((float)k / (n - 1) - 0.5f) * len : 0.0f;
                sample_wrap(j->src, (float)x + 0.5f + ca * off, (float)y + 0.5f + sa * off, t);
                for (int c = 0; c < sch; c++) acc[c] += t[c];
            }
            for (int c = 0; c < ch; c++) d[c] = acc[c] / (float)n;
            break;
        }
        case TGF_WARP: {
            const float* g = j->aux + ((size_t)y * W + x) * 2;
            float t[4];
            sample_wrap(j->src, (float)x + 0.5f + g[0], (float)y + 0.5f + g[1], t);
            for (int c = 0; c < ch; c++) d[c] = t[c];
            break;
        }
        case TGF_SLOPE_BLUR: {
            // walk downhill along the slope field's gradient (aux: gx, gy per pixel), averaging / taking min / max
            int n = TGI(e, 1) < 1 ? 1 : TGI(e, 1), mode = TGI(e, 4);
            float step = TGF(e, 0) / (float)n, px = (float)x + 0.5f, py = (float)y + 0.5f;
            float acc[4], t[4];
            int taken = 1;
            for (int c = 0; c < sch; c++) acc[c] = s[c];
            for (int k = 0; k < n; k++, taken++) {
                int ix = wrapi((int)tg_floor(px), W), iy = wrapi((int)tg_floor(py), e->H);
                const float* g = j->aux + ((size_t)iy * W + ix) * 2;
                float gl = sqrtf(g[0] * g[0] + g[1] * g[1]);
                if (gl < 1e-9f) break;
                px -= g[0] / gl * step, py -= g[1] / gl * step;
                sample_wrap(j->src, px, py, t);
                for (int c = 0; c < sch; c++)
                    acc[c] = mode == 1 ? FMIN(acc[c], t[c]) : (mode == 2 ? FMAX(acc[c], t[c]) : acc[c] + t[c]);
            }
            for (int c = 0; c < ch; c++) d[c] = mode == 0 ? acc[c] / (float)taken : acc[c];
            break;
        }
        case TGF_NORMAL_FROM_HEIGHT: {
            int H = e->H;
            float hl = luminance(j->src->data + ((size_t)y * W + wrapi(x - 1, W)) * sch, sch);
            float hr = luminance(j->src->data + ((size_t)y * W + wrapi(x + 1, W)) * sch, sch);
            float hd = luminance(j->src->data + ((size_t)wrapi(y - 1, H) * W + x) * sch, sch);
            float hu = luminance(j->src->data + ((size_t)wrapi(y + 1, H) * W + x) * sch, sch);
            float s2 = TGF(e, 0) * 0.02f;
            float dhdu = (hr - hl) * 0.5f * (float)W, dhdv = (hu - hd) * 0.5f * (float)H;
            float nx = -s2 * dhdu, ny = -s2 * dhdv, nz = 1.0f;
            if (TGB(e, 1)) ny = -ny;
            float l = 1.0f / sqrtf(nx * nx + ny * ny + nz * nz);
            d[0] = nx * l * 0.5f + 0.5f, d[1] = ny * l * 0.5f + 0.5f, d[2] = nz * l * 0.5f + 0.5f;
            break;
        }
        case TGF_COMBINE_NORMALS: {
            float bx = 0.5f, by = 0.5f, bz = 1.0f;
            if (e->map[MESHMAP_NORMAL]) {
                const TexImage* nm = e->map[MESHMAP_NORMAL];
                float t[4];
                if (nm->width == W && nm->height == e->H) memcpy(t, nm->data + ((size_t)y * W + x) * nm->channels, sizeof(float) * 3);
                else tg_map_sample(nm, ((float)x + 0.5f) / W, ((float)y + 0.5f) / e->H, t);
                bx = t[0], by = t[1], bz = t[2];
            }
            float dx = (sch >= 3 ? s[0] : 0.5f) * 2 - 1, dy = (sch >= 3 ? s[1] : 0.5f) * 2 - 1, dz = (sch >= 3 ? s[2] : 1.0f) * 2 - 1;
            float k = TGF(e, 0); // the detail's strength: toward flat
            dx *= k, dy *= k, dz = 1.0f + (dz - 1.0f) * k;
            float dl = sqrtf(dx * dx + dy * dy + dz * dz);
            if (dl > 1e-6f) dx /= dl, dy /= dl, dz /= dl;
            // RNM: t = base + (0, 0, 1), u = detail * (-1, -1, 1); r = t * dot(t, u) / t.z - u
            float tx = bx * 2 - 1, ty = by * 2 - 1, tz = bz * 2 - 1 + 1.0f;
            float ux = -dx, uy = -dy, uz = dz;
            float tu = tx * ux + ty * uy + tz * uz, tzs = tz > 1e-6f ? tz : 1e-6f;
            float rx = tx * tu / tzs - ux, ry = ty * tu / tzs - uy, rz = tz * tu / tzs - uz;
            float rl = sqrtf(rx * rx + ry * ry + rz * rz);
            if (rl < 1e-9f) rx = 0, ry = 0, rz = 1, rl = 1;
            d[0] = rx / rl * 0.5f + 0.5f, d[1] = ry / rl * 0.5f + 0.5f, d[2] = rz / rl * 0.5f + 0.5f;
            break;
        }
        default: break;
        }
    }
}

// --- Height from normal: Poisson on a pyramid ------------------------------------------------------------------------

typedef struct GsJob {
    float* h;
    const float* f; // right side: lap(h) = f (grid units)
    int W, H, color;
} GsJob;

static void gs_row(void* arg, int y) {
    GsJob* j = arg;
    int W = j->W, H = j->H;
    const float* up = j->h + (size_t)wrapi(y + 1, H) * W;
    const float* dn = j->h + (size_t)wrapi(y - 1, H) * W;
    float* row = j->h + (size_t)y * W;
    const float* f = j->f + (size_t)y * W;
    for (int x = (y + j->color) & 1; x < W; x += 2)
        row[x] = (row[wrapi(x - 1, W)] + row[wrapi(x + 1, W)] + up[x] + dn[x] - f[x]) * 0.25f;
}

static void poisson_solve(float* h, const float* f, int W, int H, int iters) {
    for (int it = 0; it < iters; it++)
        for (int color = 0; color < 2; color++) {
            GsJob j = { h, f, W, H, color };
            tg_parallel_for(H, gs_row, &j);
        }
}

// Solves lap(h) = f on W x H (periodic): f halved down to <= 32 pixels, solved there, upsampled and smoothed at every
// level. False without memory.
static bool poisson_pyramid(float* h, const float* f, int W, int H) {
    if (W <= 32 || H <= 32 || (W & 1) || (H & 1)) {
        memset(h, 0, sizeof(float) * (size_t)W * H);
        poisson_solve(h, f, W, H, W <= 32 && H <= 32 ? 400 : 200);
        return true;
    }
    int w2 = W / 2, h2 = H / 2;
    float* f2 = malloc(sizeof(float) * (size_t)w2 * h2);
    float* c = malloc(sizeof(float) * (size_t)w2 * h2);
    if (!f2 || !c) {
        free(f2), free(c);
        return false;
    }
    // the coarse grid has spacing 2: lap2(h) = 4 * average(f)
    for (int y = 0; y < h2; y++)
        for (int x = 0; x < w2; x++) {
            const float* a = f + (size_t)(2 * y) * W + 2 * x;
            f2[(size_t)y * w2 + x] = (a[0] + a[1] + a[W] + a[W + 1]);
        }
    bool ok = poisson_pyramid(c, f2, w2, h2);
    if (ok)
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) { // bilinear upsampling (coarse centers at 2i + 0.5)
                float cx = ((float)x - 0.5f) * 0.5f, cy = ((float)y - 0.5f) * 0.5f;
                int x0 = (int)tg_floor(cx), y0 = (int)tg_floor(cy);
                float fx = cx - (float)x0, fy = cy - (float)y0;
                int xa = wrapi(x0, w2), xb = wrapi(x0 + 1, w2), ya = wrapi(y0, h2), yb = wrapi(y0 + 1, h2);
                float v = (c[(size_t)ya * w2 + xa] * (1 - fx) + c[(size_t)ya * w2 + xb] * fx) * (1 - fy) +
                          (c[(size_t)yb * w2 + xa] * (1 - fx) + c[(size_t)yb * w2 + xb] * fx) * fy;
                h[(size_t)y * W + x] = v;
            }
    free(f2), free(c);
    if (ok) poisson_solve(h, f, W, H, W * H > (1 << 20) ? 8 : 16);
    return ok;
}

static bool height_from_normal(TgEval* e, const TexImage* src) {
    int W = e->W, H = e->H, sch = src->channels;
    float s2 = 0.02f; // the convention of normal_from_height (strength 1)
    float* g = malloc(sizeof(float) * (size_t)W * H * 2);
    float* f = malloc(sizeof(float) * (size_t)W * H);
    float* h = malloc(sizeof(float) * (size_t)W * H);
    if (!g || !f || !h) {
        free(g), free(f), free(h);
        return false;
    }
    bool dx_ = TGB(e, 1);
    for (size_t p = 0; p < (size_t)W * H; p++) { // the slopes per pixel: dh/dx = -nx / (s nz) / W
        const float* s = src->data + p * sch;
        float nx = (sch >= 3 ? s[0] : 0.5f) * 2 - 1, ny = (sch >= 3 ? s[1] : 0.5f) * 2 - 1, nz = (sch >= 3 ? s[2] : 1.0f) * 2 - 1;
        if (dx_) ny = -ny;
        if (nz < 0.05f) nz = 0.05f;
        g[2 * p] = -nx / (nz * s2) / (float)W;
        g[2 * p + 1] = -ny / (nz * s2) / (float)H;
    }
    // divergence by central differences of the per-pixel slopes (matching normal_from_height's differences)
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            size_t p = (size_t)y * W + x;
            float gxr = g[2 * ((size_t)y * W + wrapi(x + 1, W))], gxl = g[2 * ((size_t)y * W + wrapi(x - 1, W))];
            float gyu = g[2 * ((size_t)wrapi(y + 1, H) * W + x) + 1], gyd = g[2 * ((size_t)wrapi(y - 1, H) * W + x) + 1];
            f[p] = (gxr - gxl) * 0.5f + (gyu - gyd) * 0.5f;
        }
    bool ok = poisson_pyramid(h, f, W, H);
    if (ok) {
        double mean = 0.0;
        for (size_t p = 0; p < (size_t)W * H; p++) mean += h[p];
        mean /= (double)W * H;
        float mx = 1e-9f;
        for (size_t p = 0; p < (size_t)W * H; p++) mx = FMAX(mx, fabsf(h[p] - (float)mean));
        float k = TGF(e, 0) * 0.5f / mx;
        for (size_t p = 0; p < (size_t)W * H; p++) e->out->data[p] = tg_saturate(0.5f + (h[p] - (float)mean) * k);
    }
    free(g), free(f), free(h);
    return ok;
}

// --- Fields for warp / slope blur ----------------------------------------------------------------------------------

typedef struct FieldJob {
    TgEval* e;
    const TexImage* src;
    float* out; // 2 per pixel
    float* fld; // the slope field (1 per pixel) when it comes from the image
    int kind;   // 0 warp offsets, 1 slope gradient of noise, 2 slope gradient of fld
} FieldJob;

static void field_row(void* arg, int y) {
    FieldJob* j = arg;
    TgEval* e = j->e;
    int W = e->W, H = e->H;
    float us = e->in->uv_scale > 0 ? e->in->uv_scale : 1.0f;
    int n = (int)tg_floor((j->kind == 0 ? TGF(e, 1) : TGF(e, 2)) * us + 0.5f);
    if (n < 1) n = 1;
    float v = ((float)y + 0.5f) / H;
    for (int x = 0; x < W; x++) {
        float u = ((float)x + 0.5f) / W;
        float* o = j->out + ((size_t)y * W + x) * 2;
        if (j->kind == 0) {
            int oct = TGI(e, 2) < 1 ? 1 : TGI(e, 2);
            o[0] = TGF(e, 0) * tg_fbm2(u * n, v * n, n, n, oct, 0.5f, e->seed);
            o[1] = TGF(e, 0) * tg_fbm2(u * n + 31.7f, v * n + 11.3f, n, n, oct, 0.5f, e->seed ^ 0x5bd1e995u);
        } else if (j->kind == 1) {
            float du = 0.5f / W, dv = 0.5f / H;
            float a = tg_fbm2((u + du) * n, v * n, n, n, 5, 0.5f, e->seed), b = tg_fbm2((u - du) * n, v * n, n, n, 5, 0.5f, e->seed);
            float c = tg_fbm2(u * n, (v + dv) * n, n, n, 5, 0.5f, e->seed), d = tg_fbm2(u * n, (v - dv) * n, n, n, 5, 0.5f, e->seed);
            o[0] = a - b, o[1] = c - d;
        } else {
            const float* f = j->fld;
            o[0] = f[(size_t)y * W + wrapi(x + 1, W)] - f[(size_t)y * W + wrapi(x - 1, W)];
            o[1] = f[(size_t)wrapi(y + 1, H) * W + x] - f[(size_t)wrapi(y - 1, H) * W + x];
        }
    }
}

// --- Entry ----------------------------------------------------------------------------------------------------------

static bool ferr(char* err, size_t cap, const char* msgid) {
    if (err && cap) {
        const char* t = TR(msgid);
        size_t n = strlen(t);
        if (n >= cap) n = cap - 1;
        memcpy(err, t, n);
        err[n] = 0;
    }
    return false;
}

bool tg_filter_eval(TgEval* e, char* err, size_t err_cap) {
    const TexImage* src0 = e->in->src;
    int W = e->W, H = e->H, ch = e->out->channels;
    // a source of another size (or the output itself) goes through a copy at the output's size
    TexImage tmp = { 0 };
    const TexImage* src = src0;
    if (src0->width != W || src0->height != H || src0 == e->out || src0->data == e->out->data) {
        if (!teximage_alloc(&tmp, W, H, src0->channels)) return ferr(err, err_cap, N_("Memória insuficiente."));
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++)
                tg_map_sample(src0, ((float)x + 0.5f) / W, ((float)y + 0.5f) / H, tmp.data + ((size_t)y * W + x) * tmp.channels);
        src = &tmp;
    }
    bool ok = true;
    PixJob pj;
    memset(&pj, 0, sizeof pj);
    pj.e = e, pj.src = src;
    float* aux = NULL;
    switch (e->impl) {
    case TGF_BLUR:
        memcpy(e->out->data, src->data, sizeof(float) * (size_t)W * H * ch);
        tg_blur_image(e->out->data, W, H, ch, TGF(e, 0) * 0.5f);
        break;
    case TGF_SHARPEN:
    case TGF_MASK_BLUR:
        aux = malloc(sizeof(float) * (size_t)W * H * ch);
        if (!aux) {
            ok = false;
            break;
        }
        memcpy(aux, src->data, sizeof(float) * (size_t)W * H * ch);
        tg_blur_image(aux, W, H, ch, (e->impl == TGF_SHARPEN ? TGF(e, 1) : TGF(e, 0)) * 0.5f);
        pj.aux = aux;
        tg_parallel_for(H, pix_row, &pj);
        break;
    case TGF_WARP:
    case TGF_SLOPE_BLUR: {
        aux = malloc(sizeof(float) * (size_t)W * H * 2);
        if (!aux) {
            ok = false;
            break;
        }
        FieldJob fj = { e, src, aux, NULL, e->impl == TGF_WARP ? 0 : (TGI(e, 3) == 0 ? 1 : 2) };
        float* fld = NULL;
        if (fj.kind == 2) { // the image's own luminance, slightly blurred, is the slope
            fld = malloc(sizeof(float) * (size_t)W * H);
            if (!fld) {
                ok = false;
                break;
            }
            for (size_t p = 0; p < (size_t)W * H; p++) fld[p] = luminance(src->data + p * src->channels, src->channels);
            tg_blur_image(fld, W, H, 1, 1.0f);
            fj.fld = fld;
        }
        tg_parallel_for(H, field_row, &fj);
        free(fld);
        pj.aux = aux;
        tg_parallel_for(H, pix_row, &pj);
        break;
    }
    case TGF_HEIGHT_FROM_NORMAL: ok = height_from_normal(e, src); break;
    case TGF_CURVES:
        curves_lut(e, pj.lut);
        tg_parallel_for(H, pix_row, &pj);
        break;
    default: tg_parallel_for(H, pix_row, &pj); break;
    }
    free(aux);
    teximage_free(&tmp);
    if (!ok) return ferr(err, err_cap, N_("Memória insuficiente."));
    return true;
}

// The key's cutout (roto_cutout.h): the foreground color (Germer et al. 2020), the screen's chroma help and despill,
// the temporal stabilization and the RGBA writer.
#include "roto_cutout.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "imageout.h"
#include "roto_matte.h"

static inline float clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

void roto_cutout_params_default(RotoCutoutParams* p) {
    memset(p, 0, sizeof *p);
    p->screen = ROTO_SCREEN_NONE;
    p->screen_rgb[0] = -1.0f;
    p->despill = 1.0f;
}

// --- Foreground estimation -------------------------------------------------------------------------------------------

// Nearest resize of c channels (the method resizes so on each level of its pyramid).
static void resize_nearest(const float* src, int w, int h, int c, float* dst, int w2, int h2) {
    for (int y = 0; y < h2; y++) {
        int sy = (int)((float)y * (float)h / (float)h2);
        if (sy > h - 1) sy = h - 1;
        for (int x = 0; x < w2; x++) {
            int sx = (int)((float)x * (float)w / (float)w2);
            if (sx > w - 1) sx = w - 1;
            memcpy(dst + ((size_t)y * w2 + x) * c, src + ((size_t)sy * w + sx) * c, sizeof(float) * c);
        }
    }
}

bool roto_foreground(const RotoRGB* img, const float* alpha, float* fg, float* bg) {
    const float reg = 1e-5f, gw = 1.0f; // the paper's regularization and gradient weight
    const int small = 32, it_small = 10, it_big = 2;
    int w0 = img->w, h0 = img->h;
    size_t n0 = (size_t)w0 * h0;
    float* I = malloc(sizeof(float) * n0 * 3);
    float* A = malloc(sizeof(float) * n0);
    float* F = malloc(sizeof(float) * n0 * 3);
    float* B = malloc(sizeof(float) * n0 * 3);
    float* Fp = malloc(sizeof(float) * n0 * 3);
    float* Bp = malloc(sizeof(float) * n0 * 3);
    if (!I || !A || !F || !B || !Fp || !Bp) {
        free(I), free(A), free(F), free(B), free(Fp), free(Bp);
        return false;
    }
    // the 1 x 1 start: the mean colors of the sure object and of the sure background
    double sf[3] = { 0 }, sb[3] = { 0 };
    long cf = 0, cb = 0;
    for (size_t i = 0; i < n0; i++) {
        const float* c = img->p + i * 3;
        if (alpha[i] > 0.9f) sf[0] += c[0], sf[1] += c[1], sf[2] += c[2], cf++;
        if (alpha[i] < 0.1f) sb[0] += c[0], sb[1] += c[1], sb[2] += c[2], cb++;
    }
    for (int k = 0; k < 3; k++) Fp[k] = cf ? (float)(sf[k] / cf) : 0.5f, Bp[k] = cb ? (float)(sb[k] / cb) : 0.5f;
    int pw = 1, ph = 1;
    int L = w0 > h0 ? w0 : h0;
    int levels = (int)ceil(log2((double)(L > 1 ? L : 2)));
    for (int lv = 0; lv <= levels; lv++) {
        int w = (int)lround(pow((double)w0, (double)lv / levels)), h = (int)lround(pow((double)h0, (double)lv / levels));
        if (w < 1) w = 1;
        if (h < 1) h = 1;
        if (lv == levels) w = w0, h = h0;
        size_t n = (size_t)w * h;
        if (w == w0 && h == h0) {
            memcpy(I, img->p, sizeof(float) * n * 3);
            memcpy(A, alpha, sizeof(float) * n);
        } else {
            resize_nearest(img->p, w0, h0, 3, I, w, h);
            resize_nearest(alpha, w0, h0, 1, A, w, h);
        }
        resize_nearest(Fp, pw, ph, 3, F, w, h);
        resize_nearest(Bp, pw, ph, 3, B, w, h);
        int iters = w <= small && h <= small ? it_small : it_big;
        for (int it = 0; it < iters; it++)
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++) {
                    size_t i = (size_t)y * w + x;
                    float a0 = clamp01(A[i]), a1 = 1.0f - a0;
                    float a00 = a0 * a0, a01 = a0 * a1, a11 = a1 * a1;
                    const float* c = I + i * 3;
                    float b0[3] = { a0 * c[0], a0 * c[1], a0 * c[2] }, b1[3] = { a1 * c[0], a1 * c[1], a1 * c[2] };
                    static const int dx[4] = { -1, 1, 0, 0 }, dy[4] = { 0, 0, -1, 1 };
                    for (int d = 0; d < 4; d++) {
                        int x2 = x + dx[d], y2 = y + dy[d];
                        if (x2 < 0) x2 = 0;
                        if (x2 > w - 1) x2 = w - 1;
                        if (y2 < 0) y2 = 0;
                        if (y2 > h - 1) y2 = h - 1;
                        size_t j = (size_t)y2 * w + x2;
                        float da = reg + gw * fabsf(a0 - clamp01(A[j]));
                        a00 += da, a11 += da;
                        for (int k = 0; k < 3; k++) b0[k] += da * F[j * 3 + k], b1[k] += da * B[j * 3 + k];
                    }
                    float det = a00 * a11 - a01 * a01;
                    float inv = det != 0.0f ? 1.0f / det : 0.0f;
                    for (int k = 0; k < 3; k++) {
                        F[i * 3 + k] = clamp01(inv * (a11 * b0[k] - a01 * b1[k]));
                        B[i * 3 + k] = clamp01(inv * (a00 * b1[k] - a01 * b0[k]));
                    }
                }
        memcpy(Fp, F, sizeof(float) * n * 3);
        memcpy(Bp, B, sizeof(float) * n * 3);
        pw = w, ph = h;
    }
    memcpy(fg, F, sizeof(float) * n0 * 3);
    if (bg) memcpy(bg, B, sizeof(float) * n0 * 3);
    free(I), free(A), free(F), free(B), free(Fp), free(Bp);
    return true;
}

// --- Screen ----------------------------------------------------------------------------------------------------------

static int screen_channel(int screen) { return screen == ROTO_SCREEN_BLUE ? 2 : 1; }

bool roto_screen_color(const RotoRGB* img, const float* alpha, int screen, float rgb[3]) {
    int s = screen_channel(screen), o1 = 0, o2 = s == 1 ? 2 : 1;
    static unsigned hist[3][256];
    memset(hist, 0, sizeof hist);
    size_t n = (size_t)img->w * img->h, cnt = 0;
    for (size_t i = 0; i < n; i++) {
        if (alpha && alpha[i] >= 0.02f) continue;
        const float* c = img->p + i * 3;
        if (c[s] <= c[o1] + 0.04f || c[s] <= c[o2] + 0.04f) continue;
        for (int k = 0; k < 3; k++) hist[k][(int)(clamp01(c[k]) * 255.0f + 0.5f)]++;
        cnt++;
    }
    if (cnt < 64) {
        rgb[0] = 0.1f, rgb[1] = s == 1 ? 0.7f : 0.25f, rgb[2] = s == 2 ? 0.8f : 0.2f;
        return false;
    }
    for (int k = 0; k < 3; k++) {
        size_t acc = 0;
        int v = 0;
        for (; v < 255; v++)
            if ((acc += hist[k][v]) * 2 >= cnt) break;
        rgb[k] = (float)v / 255.0f;
    }
    return true;
}

// How far the screen channel stands above the other two (the keyer's "screen difference").
static inline float screen_diff(const float* c, int s) {
    int o1 = 0, o2 = s == 1 ? 2 : 1;
    return c[s] - fmaxf(c[o1], c[o2]);
}

void roto_screen_alpha(const RotoRGB* img, const uint8_t* trimap, const float* bg, int screen, const float screen_rgb[3],
                       float weight, float* alpha) {
    if (screen == ROTO_SCREEN_NONE || weight <= 0.0f) return;
    int s = screen_channel(screen);
    float ks0 = screen_diff(screen_rgb, s);
    size_t n = (size_t)img->w * img->h;
    for (size_t i = 0; i < n; i++) {
        if (trimap[i] != ROTO_TRI_UNKNOWN) continue;
        float ks = ks0;
        if (bg) { // the local screen where the estimated background is the screen (uneven light)
            float kb = screen_diff(bg + i * 3, s);
            if (kb > 0.5f * ks0) ks = kb;
        }
        if (ks <= 0.02f) continue;
        float ac = 1.0f - clamp01(screen_diff(img->p + i * 3, s) / ks);
        float conf = clamp01(ks / 0.25f);
        alpha[i] += weight * conf * (ac - alpha[i]);
    }
}

void roto_despill(float* fg, size_t n, int screen, float strength) {
    if (screen == ROTO_SCREEN_NONE || strength <= 0.0f) return;
    int s = screen_channel(screen), o1 = 0, o2 = s == 1 ? 2 : 1;
    for (size_t i = 0; i < n; i++) {
        float* c = fg + i * 3;
        float lim = 0.5f * (c[o1] + c[o2]);
        if (c[s] > lim) c[s] -= strength * (c[s] - lim);
    }
}

bool roto_cutout(const RotoRGB* img, const float* alpha, const RotoCutoutParams* p, float* fg) {
    RotoCutoutParams def;
    if (!p) roto_cutout_params_default(&def), p = &def;
    if (!roto_foreground(img, alpha, fg, NULL)) return false;
    if (p->screen != ROTO_SCREEN_NONE) roto_despill(fg, (size_t)img->w * img->h, p->screen, p->despill);
    return true;
}

// --- Temporal --------------------------------------------------------------------------------------------------------

static float bilin(const float* a, int w, int h, int c, int k, float x, float y) {
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x > w - 1) x = (float)(w - 1);
    if (y > h - 1) y = (float)(h - 1);
    int x0 = (int)x, y0 = (int)y, x1 = x0 + 1 < w ? x0 + 1 : x0, y1 = y0 + 1 < h ? y0 + 1 : y0;
    float fx = x - x0, fy = y - y0;
    float v00 = a[((size_t)y0 * w + x0) * c + k], v10 = a[((size_t)y0 * w + x1) * c + k];
    float v01 = a[((size_t)y1 * w + x0) * c + k], v11 = a[((size_t)y1 * w + x1) * c + k];
    return (v00 * (1 - fx) + v10 * fx) * (1 - fy) + (v01 * (1 - fx) + v11 * fx) * fy;
}

static bool to_gray(const RotoRGB* c, RotoGray* g) {
    size_t n = (size_t)c->w * c->h;
    g->w = c->w, g->h = c->h;
    g->p = malloc(sizeof(float) * n);
    if (!g->p) return false;
    for (size_t i = 0; i < n; i++) g->p[i] = 0.2126f * c->p[i * 3] + 0.7152f * c->p[i * 3 + 1] + 0.0722f * c->p[i * 3 + 2];
    return true;
}

// The mean absolute color difference of the (2r+1)^2 patch of cur at (x, y) and of prev at (px, py) (bilinear).
static float patch_diff(const RotoRGB* prev, const RotoRGB* cur, int x, int y, float px, float py, int r) {
    int w = cur->w, h = cur->h;
    float dc = 0;
    int cnt = 0;
    for (int dy = -r; dy <= r; dy++)
        for (int dx = -r; dx <= r; dx++) {
            int qx = x + dx, qy = y + dy;
            if (qx < 0 || qy < 0 || qx >= w || qy >= h) continue;
            size_t q = (size_t)qy * w + qx;
            for (int k = 0; k < 3; k++) dc += fabsf(bilin(prev->p, w, h, 3, k, px + dx, py + dy) - cur->p[q * 3 + k]);
            cnt += 3;
        }
    return dc / (float)(cnt ? cnt : 1);
}

bool roto_matte_temporal(const RotoRGB* prev, const float* prev_alpha, const RotoRGB* cur, const uint8_t* trimap,
                         float strength, int flow_side, float* alpha) {
    if (strength <= 0.0f) return true;
    if (!prev || !prev->p || prev->w != cur->w || prev->h != cur->h) return true;
    int w = cur->w, h = cur->h;
    size_t n = (size_t)w * h;
    RotoGray ga = { 0 }, gb = { 0 };
    float* fx = malloc(sizeof(float) * n);
    float* fy = malloc(sizeof(float) * n);
    bool ok = fx && fy && to_gray(prev, &ga) && to_gray(cur, &gb);
    ok = ok && roto_flow_limited(&ga, &gb, flow_side > 0 ? flow_side : 640, fx, fy);
    float* out = ok ? malloc(sizeof(float) * n) : NULL;
    if (out) {
        if (strength > 1.0f) strength = 1.0f;
        // Tuned on the synthetic walking video (test_key_a2.c): a stricter gate than the per-pixel color (a misaligned
        // hair or soft edge passes a 1-pixel test, not a 3 x 3 one) keeps the moving edge where the matting put it;
        // subtracting the clip's noise from the difference let misaligned edges through (worse SAD).
        const float sig_c = 0.01f; // the patch's mean color difference where the flow is no longer trusted
        const float dmax = 0.25f;  // an alpha change this large is a real one
        memcpy(out, alpha, sizeof(float) * n);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                size_t i = (size_t)y * w + x;
                bool band = trimap ? trimap[i] == ROTO_TRI_UNKNOWN : (alpha[i] > 0.0f && alpha[i] < 1.0f);
                if (!band) continue;
                float px = (float)x + fx[i], py = (float)y + fy[i];
                if (px < -0.5f || py < -0.5f || px > w - 0.5f || py > h - 0.5f) continue;
                float ap = bilin(prev_alpha, w, h, 1, 0, px, py);
                float dc = patch_diff(prev, cur, x, y, px, py, 1); // the patch moved by this pixel's flow
                float wc = expf(-(dc / sig_c) * (dc / sig_c));
                float wa = clamp01(1.0f - fabsf(ap - alpha[i]) / dmax);
                float k = strength * wc * wa * wa;
                out[i] = alpha[i] + k * (ap - alpha[i]);
            }
        memcpy(alpha, out, sizeof(float) * n);
    } else {
        ok = false;
    }
    free(out);
    free(fx), free(fy), free(ga.p), free(gb.p);
    return ok;
}

double roto_matte_dtssd(const float* a0, const float* a1, const float* t0, const float* t1, int w, int h,
                        const uint8_t* mask) {
    double s = 0;
    long c = 0;
    for (size_t i = 0; i < (size_t)w * h; i++) {
        if (mask && !mask[i]) continue;
        double d = (double)(a1[i] - a0[i]) - (double)(t1[i] - t0[i]);
        s += d * d, c++;
    }
    return c ? sqrt(s / c) * 100.0 : 0.0;
}

double roto_fg_error(const float* fg, const float* truth_fg, const float* alpha, int w, int h) {
    double s = 0, ws = 0;
    for (size_t i = 0; i < (size_t)w * h; i++) {
        float a = alpha[i];
        if (a <= 0.0f || a >= 1.0f) continue;
        for (int k = 0; k < 3; k++) {
            double d = fg[i * 3 + k] - truth_fg[i * 3 + k];
            s += a * d * d;
        }
        ws += a * 3.0;
    }
    return ws > 0 ? s / ws : 0.0;
}

// --- Writer ----------------------------------------------------------------------------------------------------------

static inline float srgb_to_lin(float c) {
    return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f);
}

bool roto_cutout_write(const char* path, const float* fg, const float* alpha, int w, int h, int format, char* err,
                       size_t err_cap) {
    OutputSettings o;
    output_settings_default(&o);
    bool exr = format == IMF_OPEN_EXR;
    o.file_format = exr ? IMF_OPEN_EXR : IMF_PNG;
    o.color_mode = IMC_RGBA;
    o.color_depth = 16;
    output_settings_validate(&o);
    o.color_mode = IMC_RGBA;
    size_t n = (size_t)w * h;
    float* rgb = malloc(sizeof(float) * n * 3);
    float* a = malloc(sizeof(float) * n);
    if (!rgb || !a) {
        free(rgb), free(a);
        snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
        return false;
    }
    for (int y = 0; y < h; y++) // top row first
        for (int x = 0; x < w; x++) {
            size_t s = (size_t)(h - 1 - y) * w + x, d = (size_t)y * w + x;
            float al = clamp01(alpha[s]);
            a[d] = al;
            for (int k = 0; k < 3; k++) {
                float c = clamp01(fg[s * 3 + k]);
                rgb[d * 3 + k] = exr ? srgb_to_lin(c) * al : c; // EXR: associated alpha, linear; PNG: straight
            }
        }
    OutImage im = { w, h, rgb, rgb, a, "ViewLayer" };
    bool ok = image_write(path, &im, &o, err, err_cap);
    free(rgb), free(a);
    return ok;
}

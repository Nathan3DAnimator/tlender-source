// Planar tracking (roto_track.h).
#include "roto_track.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "platform.h"
#include "tasks.h"

void roto_gray_free(RotoGray* g) {
    free(g->p);
    g->p = NULL;
    g->w = g->h = 0;
}

bool roto_gray_from_rgba(RotoGray* g, const uint8_t* rgba, int w, int h) {
    g->p = malloc(sizeof(float) * (size_t)w * h);
    if (!g->p) return false;
    g->w = w, g->h = h;
    for (int y = 0; y < h; y++) {
        const uint8_t* src = rgba + (size_t)(h - 1 - y) * w * 4;
        float* d = g->p + (size_t)y * w;
        for (int x = 0; x < w; x++)
            d[x] = (0.2126f * src[x * 4] + 0.7152f * src[x * 4 + 1] + 0.0722f * src[x * 4 + 2]) * (1.0f / 255.0f);
    }
    return true;
}

void roto_track_options_default(RotoTrackOptions* o) {
    memset(o, 0, sizeof *o);
    o->iterations = 30;
    o->max_samples = 12000;
    o->photometric = true;
    o->refine_ref = true;
    o->search = 6.0f;
}

// --- Pyramid ------------------------------------------------------------------------------------------------------------

#define MAX_LEVELS 7

typedef struct Level {
    int w, h;
    float *p, *gx, *gy;
} Level;

static void level_free(Level* l) {
    free(l->p), free(l->gx), free(l->gy);
    memset(l, 0, sizeof *l);
}

// Row jobs on the pool (only for large images: waking the pool costs more than a small one).
typedef struct RowJob {
    void (*fn)(struct RowJob* j, int y);
    const float* src;
    float *dst, *dst2;
    int w, h, sw, sh;
} RowJob;

static void row_block(void* arg, int b) {
    RowJob* j = arg;
    int y1 = (b + 1) * 16 < j->h ? (b + 1) * 16 : j->h;
    for (int y = b * 16; y < y1; y++) j->fn(j, y);
}

static void rows_run(RowJob* j) {
    if ((long)j->w * j->h < 300000) {
        for (int y = 0; y < j->h; y++) j->fn(j, y);
        return;
    }
    tl_parallel_for((j->h + 15) / 16, row_block, j);
}

static void grad_row(RowJob* j, int y) {
    int w = j->w, h = j->h;
    const float* p = j->src;
    const float* r = p + (size_t)y * w;
    const float* ra = p + (size_t)(y > 0 ? y - 1 : y) * w;
    const float* rb = p + (size_t)(y < h - 1 ? y + 1 : y) * w;
    float ky = (y > 0 && y < h - 1) ? 0.5f : 1.0f;
    float* gx = j->dst + (size_t)y * w;
    float* gy = j->dst2 + (size_t)y * w;
    gx[0] = w > 1 ? r[1] - r[0] : 0;
    for (int x = 1; x < w - 1; x++) gx[x] = 0.5f * (r[x + 1] - r[x - 1]);
    if (w > 1) gx[w - 1] = r[w - 1] - r[w - 2];
    for (int x = 0; x < w; x++) gy[x] = ky * (rb[x] - ra[x]);
}

static bool level_grads(Level* l) {
    size_t n = (size_t)l->w * l->h;
    l->gx = malloc(sizeof(float) * n);
    l->gy = malloc(sizeof(float) * n);
    if (!l->gx || !l->gy) return false;
    RowJob j = { grad_row, l->p, l->gx, l->gy, l->w, l->h, 0, 0 };
    rows_run(&j);
    return true;
}

// [1 2 1] / 4 horizontally (rows of src into dst), then vertically (dst into dst2)
static void blur_h_row(RowJob* j, int y) {
    int w = j->w;
    const float* s = j->src + (size_t)y * w;
    float* d = j->dst + (size_t)y * w;
    if (w == 1) {
        d[0] = s[0];
        return;
    }
    d[0] = 0.75f * s[0] + 0.25f * s[1];
    for (int x = 1; x < w - 1; x++) d[x] = 0.25f * (s[x - 1] + s[x + 1]) + 0.5f * s[x];
    d[w - 1] = 0.75f * s[w - 1] + 0.25f * s[w - 2];
}

static void blur_v_row(RowJob* j, int y) {
    int w = j->w, h = j->h;
    const float* a = j->dst + (size_t)(y > 0 ? y - 1 : y) * w;
    const float* c = j->dst + (size_t)y * w;
    const float* b = j->dst + (size_t)(y < h - 1 ? y + 1 : y) * w;
    float* o = j->dst2 + (size_t)y * w;
    for (int x = 0; x < w; x++) o[x] = 0.25f * (a[x] + b[x]) + 0.5f * c[x];
}

// The next level: 2x2 means of the (blurred) level above
static void half_row(RowJob* j, int y) {
    int sw = j->sw, sh = j->sh, w = j->w;
    const float* r0 = j->src + (size_t)(2 * y) * sw;
    const float* r1 = j->src + (size_t)(2 * y + 1 < sh ? 2 * y + 1 : 2 * y) * sw;
    float* d = j->dst + (size_t)y * w;
    for (int x = 0; x < w; x++) {
        int x0 = 2 * x, x1 = 2 * x + 1 < sw ? 2 * x + 1 : 2 * x;
        d[x] = 0.25f * (r0[x0] + r0[x1] + r1[x0] + r1[x1]);
    }
}

// Level 0 is a lightly blurred copy (gradients without aliasing), the next ones blurred and halved.
static int pyramid_build(const RotoGray* g, Level* lv, int levels) {
    memset(lv, 0, sizeof(Level) * MAX_LEVELS);
    size_t n = (size_t)g->w * g->h;
    float* tmp = malloc(sizeof(float) * n);
    lv[0].w = g->w, lv[0].h = g->h;
    lv[0].p = malloc(sizeof(float) * n);
    if (!tmp || !lv[0].p) {
        free(tmp);
        return 0;
    }
    RowJob j = { blur_h_row, g->p, tmp, lv[0].p, g->w, g->h, 0, 0 };
    rows_run(&j);
    j.fn = blur_v_row;
    rows_run(&j);
    if (!level_grads(&lv[0])) {
        free(tmp);
        return 0;
    }
    int nl = 1;
    while (nl < levels && nl < MAX_LEVELS) {
        Level* a = &lv[nl - 1];
        if (a->w < 32 || a->h < 32) break;
        Level* b = &lv[nl];
        // blur the level above (into tmp), then halve
        RowJob bj = { blur_h_row, a->p, tmp, NULL, a->w, a->h, 0, 0 };
        float* t2 = malloc(sizeof(float) * (size_t)a->w * a->h);
        if (!t2) break;
        bj.dst2 = t2;
        rows_run(&bj);
        bj.fn = blur_v_row;
        rows_run(&bj);
        b->w = (a->w + 1) / 2, b->h = (a->h + 1) / 2;
        b->p = malloc(sizeof(float) * (size_t)b->w * b->h);
        if (!b->p) {
            free(t2);
            break;
        }
        RowJob hj = { half_row, t2, b->p, NULL, b->w, b->h, a->w, a->h };
        rows_run(&hj);
        free(t2);
        if (!level_grads(b)) {
            level_free(b);
            break;
        }
        nl++;
    }
    free(tmp);
    return nl;
}

static inline bool bilin3(const Level* l, float x, float y, float* v, float* gx, float* gy) {
    if (x < 0 || y < 0 || x > (float)(l->w - 1) || y > (float)(l->h - 1)) return false;
    int x0 = (int)x, y0 = (int)y;
    if (x0 >= l->w - 1) x0 = l->w - 2;
    if (y0 >= l->h - 1) y0 = l->h - 2;
    if (x0 < 0 || y0 < 0) return false;
    float fx = x - (float)x0, fy = y - (float)y0;
    size_t i = (size_t)y0 * l->w + x0;
    float w00 = (1 - fx) * (1 - fy), w10 = fx * (1 - fy), w01 = (1 - fx) * fy, w11 = fx * fy;
    *v = l->p[i] * w00 + l->p[i + 1] * w10 + l->p[i + l->w] * w01 + l->p[i + l->w + 1] * w11;
    if (gx) {
        *gx = l->gx[i] * w00 + l->gx[i + 1] * w10 + l->gx[i + l->w] * w01 + l->gx[i + l->w + 1] * w11;
        *gy = l->gy[i] * w00 + l->gy[i + 1] * w10 + l->gy[i + l->w] * w01 + l->gy[i + l->w + 1] * w11;
    }
    return true;
}

// Full-resolution pixel <-> level pixel (centers: x_L = (x + 0.5) / 2^L - 0.5)
static inline float to_level(float x, int L) { return (x + 0.5f) / (float)(1 << L) - 0.5f; }
static inline float from_level(float x, int L) { return (x + 0.5f) * (float)(1 << L) - 0.5f; }

static bool inside_poly(const float* poly, int n, float x, float y) {
    bool in = false;
    for (int i = 0, j = n - 1; i < n; j = i++) {
        float xi = poly[i * 2], yi = poly[i * 2 + 1], xj = poly[j * 2], yj = poly[j * 2 + 1];
        if (((yi > y) != (yj > y)) && (x < (xj - xi) * (y - yi) / (yj - yi + 1e-30f) + xi)) in = !in;
    }
    return in;
}

// --- Solver ---------------------------------------------------------------------------------------------------------------

// Solves the n x n system A x = b (Cholesky with a small damping), false when singular.
static bool solve_spd(double* A, double* b, int n) {
    for (int i = 0; i < n; i++) A[i * n + i] *= 1.0 + 1e-6, A[i * n + i] += 1e-12;
    for (int j = 0; j < n; j++) {
        double s = A[j * n + j];
        for (int k = 0; k < j; k++) s -= A[j * n + k] * A[j * n + k];
        if (s <= 0) return false;
        double d = sqrt(s);
        A[j * n + j] = d;
        for (int i = j + 1; i < n; i++) {
            double t = A[i * n + j];
            for (int k = 0; k < j; k++) t -= A[i * n + k] * A[j * n + k];
            A[i * n + j] = t / d;
        }
    }
    for (int i = 0; i < n; i++) {
        double t = b[i];
        for (int k = 0; k < i; k++) t -= A[i * n + k] * b[k];
        b[i] = t / A[i * n + i];
    }
    for (int i = n - 1; i >= 0; i--) {
        double t = b[i];
        for (int k = i + 1; k < n; k++) t -= A[k * n + i] * b[k];
        b[i] = t / A[i * n + i];
    }
    return true;
}

typedef struct Sample {
    float x, y; // template, full-resolution pixels
    float t;    // template value at this level
} Sample;

// The template samples of a level: pixels inside the polygon (strided to max), with enough gradient.
static int collect_samples(const Level* tl, int L, const float* poly, int npoly, int max, Sample** out) {
    float bx0 = 1e30f, by0 = 1e30f, bx1 = -1e30f, by1 = -1e30f;
    for (int i = 0; i < npoly; i++) {
        bx0 = fminf(bx0, poly[i * 2]), bx1 = fmaxf(bx1, poly[i * 2]);
        by0 = fminf(by0, poly[i * 2 + 1]), by1 = fmaxf(by1, poly[i * 2 + 1]);
    }
    int x0 = (int)floorf(to_level(bx0, L)), x1 = (int)ceilf(to_level(bx1, L));
    int y0 = (int)floorf(to_level(by0, L)), y1 = (int)ceilf(to_level(by1, L));
    if (x0 < 1) x0 = 1;
    if (y0 < 1) y0 = 1;
    if (x1 > tl->w - 2) x1 = tl->w - 2;
    if (y1 > tl->h - 2) y1 = tl->h - 2;
    if (x1 < x0 || y1 < y0) return 0;
    long area = (long)(x1 - x0 + 1) * (y1 - y0 + 1);
    int stride = 1;
    while (area / ((long)stride * stride) > (long)max * 2) stride++;
    int cap = (int)(area / ((long)stride * stride)) + 16;
    Sample* s = malloc(sizeof *s * (size_t)cap);
    if (!s) return 0;
    int n = 0;
    for (int y = y0; y <= y1; y += stride)
        for (int x = x0; x <= x1 && n < cap; x += stride) {
            float fx = from_level((float)x, L), fy = from_level((float)y, L);
            if (!inside_poly(poly, npoly, fx, fy)) continue;
            size_t i = (size_t)y * tl->w + x;
            float g = fabsf(tl->gx[i]) + fabsf(tl->gy[i]);
            if (g < 1e-4f) continue; // flat: no information
            s[n].x = fx, s[n].y = fy, s[n].t = tl->p[i];
            n++;
        }
    *out = s;
    return n;
}

// The Tukey window from absolute residuals: 4.685 sigma with sigma = 1.4826 x median (the MAD of a zero-centred
// residual), kept between 0.04 (noise of a good match) and 0.15 grey (a covered region keeps a wide median: the cap
// still leaves the occluder out). Reorders a (quickselect).
static double robust_window(float* a, int n) {
    if (n <= 0) return 0.15;
    int lo = 0, hi = n - 1, k = n / 2;
    while (lo < hi) {
        float pv = a[(lo + hi) / 2];
        int i = lo, j = hi;
        while (i <= j) {
            while (a[i] < pv) i++;
            while (a[j] > pv) j--;
            if (i <= j) {
                float t = a[i];
                a[i] = a[j], a[j] = t;
                i++, j--;
            }
        }
        if (k <= j) hi = j;
        else if (k >= i) lo = i;
        else break;
    }
    double w = 4.685 * 1.4826 * a[k];
    return w < 0.04 ? 0.04 : (w > 0.15 ? 0.15 : w);
}

// Gauss-Newton on one level. p: the homography in normalized coordinates (xn = (x - c) / sc), photometric gain and
// bias. Returns the RMS of the residuals, < 0 when it could not be computed. Huber at first; with `tukey`, from the 3rd
// iteration on a Tukey biweight whose width comes from the median residual (MAD, kept between 0.04 and 0.15 grey):
// pixels of something passing in front (an occlusion) get weight 0 instead of pulling the plane. *inliers: the match
// quality at the end, the smaller of the fraction of the samples inside that window and the normalized correlation of the
// template with the aligned image (both low when the region is covered or the solve slid off; the correlation also
// catches a low-contrast cover that fits inside the window).
static double align_level(const Level* il, int L, const Sample* s, int ns, double cx, double cy, double sc, double* p,
                          double* gain, double* bias, int iters, bool photometric, bool tukey, double* inliers) {
    int np = photometric ? 10 : 8;
    double rms = -1.0;
    double huber = 0.1, tc = 0;
    if (inliers) *inliers = 1.0;
    // |residual| of each sample (the robust scale), then the template and image values (the correlation)
    float* ares = malloc(sizeof(float) * 3 * (size_t)(ns > 0 ? ns : 1));
    float *at = ares ? ares + ns : NULL, *ai = ares ? ares + 2 * ns : NULL;
    int nres = 0;
    for (int it = 0; it < iters; it++) {
        bool tk = tukey && it >= 2 && rms > 0 && ares;
        if (tk && tc == 0) tc = robust_window(ares, nres); // fixed once (re-estimating it every iteration shrinks it)
        nres = 0;
        double A[100], b[10];
        memset(A, 0, sizeof A), memset(b, 0, sizeof b);
        double err2 = 0, wsum = 0;
        int used = 0;
        double H00 = 1 + p[0], H01 = p[1], H02 = p[2], H10 = p[3], H11 = 1 + p[4], H12 = p[5], H20 = p[6], H21 = p[7];
        for (int k = 0; k < ns; k++) {
            double xn = (s[k].x - cx) / sc, yn = (s[k].y - cy) / sc;
            double a = H00 * xn + H01 * yn + H02, d = H10 * xn + H11 * yn + H12, c = H20 * xn + H21 * yn + 1.0;
            if (c < 1e-6) continue;
            double u = a / c, v = d / c;
            float ix = to_level((float)(u * sc + cx), L), iy = to_level((float)(v * sc + cy), L);
            float iv, igx, igy;
            if (!bilin3(il, ix, iy, &iv, &igx, &igy)) continue;
            double r = (*gain) * iv + (*bias) - s[k].t;
            double ar = fabs(r);
            if (ares) at[nres] = s[k].t, ai[nres] = iv, ares[nres++] = (float)ar;
            double w;
            if (tk) {
                if (ar >= tc) continue; // outlier: out of the solve and of the RMS
                double q = 1.0 - (ar / tc) * (ar / tc);
                w = q * q;
            } else {
                w = ar <= huber ? 1.0 : huber / ar;
            }
            // gradient in normalized units: d(level px)/d(xn) = sc / 2^L
            double gxn = (*gain) * igx * sc / (double)(1 << L), gyn = (*gain) * igy * sc / (double)(1 << L);
            double J[10];
            double ic = 1.0 / c;
            J[0] = gxn * xn * ic, J[1] = gxn * yn * ic, J[2] = gxn * ic;
            J[3] = gyn * xn * ic, J[4] = gyn * yn * ic, J[5] = gyn * ic;
            J[6] = -(gxn * u + gyn * v) * xn * ic, J[7] = -(gxn * u + gyn * v) * yn * ic;
            J[8] = iv, J[9] = 1.0;
            for (int i = 0; i < np; i++) {
                double wj = w * J[i];
                b[i] -= wj * r;
                for (int j = 0; j <= i; j++) A[i * np + j] += wj * J[j];
            }
            err2 += w * r * r;
            wsum += w;
            used++;
        }
        if (used < 12) break;
        for (int i = 0; i < np; i++)
            for (int j = 0; j < i; j++) A[j * np + i] = A[i * np + j];
        // Tukey: the weighted RMS (weights < 1 shrink the sum); Huber as before
        rms = sqrt(err2 / (tk && wsum > 0 ? wsum : (double)used));
        if (!solve_spd(A, b, np)) break;
        double step = 0;
        for (int i = 0; i < 8; i++) {
            p[i] += b[i];
            step += b[i] * b[i];
        }
        if (photometric) {
            *gain += b[8], *bias += b[9];
            if (*gain < 0.2) *gain = 0.2;
            if (*gain > 5) *gain = 5;
        }
        if (step < 1e-12) break;
    }
    if (inliers && ares && nres > 0) { // the last residuals against the window (samples that left the image count as out)
        if (tc == 0) tc = robust_window(ares, nres);
        int in = 0;
        for (int k = 0; k < nres; k++) in += ares[k] < tc;
        double q = (double)in / (double)ns;
        double mt = 0, mi = 0, stt = 0, sii = 0, sti = 0;
        for (int k = 0; k < nres; k++) mt += at[k], mi += ai[k];
        mt /= nres, mi /= nres;
        for (int k = 0; k < nres; k++) {
            double dt = at[k] - mt, di = ai[k] - mi;
            stt += dt * dt, sii += di * di, sti += dt * di;
        }
        double ncc = stt > 1e-12 && sii > 1e-12 ? sti / sqrt(stt * sii) : 0.0;
        *inliers = q < ncc ? q : ncc;
    }
    free(ares);
    return rms;
}

static void params_to_h(const double* p, double cx, double cy, double sc, float H[9]) {
    // H_pix = N^-1 * Hn * N, N = [1/sc 0 -cx/sc; 0 1/sc -cy/sc; 0 0 1]
    float Hn[9] = { (float)(1 + p[0]), (float)p[1], (float)p[2], (float)p[3], (float)(1 + p[4]), (float)p[5],
                    (float)p[6], (float)p[7], 1.0f };
    float N[9] = { (float)(1 / sc), 0, (float)(-cx / sc), 0, (float)(1 / sc), (float)(-cy / sc), 0, 0, 1 };
    float Ni[9] = { (float)sc, 0, (float)cx, 0, (float)sc, (float)cy, 0, 0, 1 };
    float t[9];
    mat3_mul(Hn, N, t);
    mat3_mul(Ni, t, H);
}

static void h_to_params(const float H[9], double cx, double cy, double sc, double* p) {
    float N[9] = { (float)(1 / sc), 0, (float)(-cx / sc), 0, (float)(1 / sc), (float)(-cy / sc), 0, 0, 1 };
    float Ni[9] = { (float)sc, 0, (float)cx, 0, (float)sc, (float)cy, 0, 0, 1 };
    float t[9], Hn[9];
    mat3_mul(H, Ni, t);
    mat3_mul(N, t, Hn);
    double k = fabs(Hn[8]) > 1e-12 ? 1.0 / Hn[8] : 1.0;
    p[0] = Hn[0] * k - 1, p[1] = Hn[1] * k, p[2] = Hn[2] * k, p[3] = Hn[3] * k, p[4] = Hn[4] * k - 1, p[5] = Hn[5] * k;
    p[6] = Hn[6] * k, p[7] = Hn[7] * k;
}

static float align_pyr(Level* tp, int tn, Level* ip, int in, const float* poly, int npoly, float H[9],
                       const RotoTrackOptions* o, float* inliers) {
    if (inliers) *inliers = 1.0f;
    int levels = tn < in ? tn : in;
    if (o->levels > 0 && o->levels < levels) levels = o->levels;
    // the region's size limits the levels (at least ~12 pixels across at the top)
    float bx0 = 1e30f, by0 = 1e30f, bx1 = -1e30f, by1 = -1e30f, cx = 0, cy = 0;
    for (int i = 0; i < npoly; i++) {
        bx0 = fminf(bx0, poly[i * 2]), bx1 = fmaxf(bx1, poly[i * 2]);
        by0 = fminf(by0, poly[i * 2 + 1]), by1 = fmaxf(by1, poly[i * 2 + 1]);
    }
    cx = 0.5f * (bx0 + bx1), cy = 0.5f * (by0 + by1);
    float size = fminf(bx1 - bx0, by1 - by0);
    while (levels > 1 && size / (float)(1 << (levels - 1)) < 12.0f) levels--;
    double sc = fmax(0.5 * fmax(bx1 - bx0, by1 - by0), 1.0);
    double p[8], gain = 1.0, bias = 0.0;
    h_to_params(H, cx, cy, sc, p);
    double rms = -1;
    for (int L = levels - 1; L >= 0; L--) {
        Sample* s = NULL;
        // the fine levels only polish what the coarse ones found: fewer samples and iterations there
        int ns = collect_samples(&tp[L], L, poly, npoly, L == 0 && levels > 1 ? o->max_samples / 2 : o->max_samples, &s);
        if (ns < 12) {
            free(s);
            continue;
        }
        if (L == levels - 1 && o->search > 0) { // coarse translation search around the guess
            int R = (int)ceilf(o->search);
            double best = 1e300, bdx = 0, bdy = 0;
            double step = (double)(1 << L) / sc; // one level pixel in normalized units
            int stride = ns > 2000 ? ns / 2000 : 1;
            for (int dy = -R; dy <= R; dy++)
                for (int dx = -R; dx <= R; dx++) {
                    double q[8];
                    memcpy(q, p, sizeof q);
                    q[2] += dx * step, q[5] += dy * step; // translation in normalized units (approximate)
                    double e = 0, mt = 0, mi = 0;
                    int cnt = 0;
                    for (int k = 0; k < ns; k += stride) {
                        double xn = (s[k].x - cx) / sc, yn = (s[k].y - cy) / sc;
                        double a = (1 + q[0]) * xn + q[1] * yn + q[2], d = q[3] * xn + (1 + q[4]) * yn + q[5],
                               c = q[6] * xn + q[7] * yn + 1;
                        if (c < 1e-6) continue;
                        float iv;
                        if (!bilin3(&ip[L], to_level((float)(a / c * sc + cx), L), to_level((float)(d / c * sc + cy), L),
                                    &iv, NULL, NULL))
                            continue;
                        mt += s[k].t, mi += iv;
                        e += (iv - s[k].t) * (iv - s[k].t);
                        cnt++;
                    }
                    if (cnt < ns / stride / 2) continue;
                    // mean-removed SSD (robust to a brightness change)
                    double dm = (mi - mt) / cnt;
                    e = e / cnt - dm * dm;
                    if (e < best) best = e, bdx = dx, bdy = dy;
                }
            p[2] += bdx * step, p[5] += bdy * step;
        }
        int it = L == 0 && levels > 1 ? (o->iterations < 8 ? o->iterations : 8) : (L == 1 && levels > 2 ? (o->iterations < 15 ? o->iterations : 15) : o->iterations);
        double inl = 1.0;
        double r = align_level(&ip[L], L, s, ns, cx, cy, sc, p, &gain, &bias, it, o->photometric, true, &inl);
        if (r >= 0) {
            rms = r;
            if (inliers) *inliers = (float)inl;
        }
        free(s);
    }
    if (rms < 0) return -1.0f;
    for (int i = 0; i < 8; i++)
        if (!isfinite(p[i])) return -1.0f;
    params_to_h(p, cx, cy, sc, H);
    return (float)rms;
}

float roto_track_align(const RotoGray* tmpl, const RotoGray* img, const float* poly, int npoly, float H[9],
                       const RotoTrackOptions* o) {
    return roto_track_align_ex(tmpl, img, poly, npoly, H, o, NULL);
}

float roto_track_align_ex(const RotoGray* tmpl, const RotoGray* img, const float* poly, int npoly, float H[9],
                          const RotoTrackOptions* o, float* inliers) {
    if (inliers) *inliers = 1.0f;
    RotoTrackOptions def;
    if (!o) {
        roto_track_options_default(&def);
        o = &def;
    }
    if (npoly < 3) return -1.0f;
    // Crops around the region (template) and around where the guess puts it (image), with a margin for the motion: the
    // pyramids cost what the region does, not the frame.
    float bx0 = 1e30f, by0 = 1e30f, bx1 = -1e30f, by1 = -1e30f, ix0 = 1e30f, iy0 = 1e30f, ix1 = -1e30f, iy1 = -1e30f;
    for (int i = 0; i < npoly; i++) {
        float x = poly[i * 2], y = poly[i * 2 + 1], u, v;
        bx0 = fminf(bx0, x), bx1 = fmaxf(bx1, x), by0 = fminf(by0, y), by1 = fmaxf(by1, y);
        mat3_apply(H, x, y, &u, &v);
        ix0 = fminf(ix0, u), ix1 = fmaxf(ix1, u), iy0 = fminf(iy0, v), iy1 = fmaxf(iy1, v);
    }
    // the prediction (constant velocity) is already in H: the margin covers what is left of the motion and the top
    // level's search
    float margin = 0.12f * fmaxf(fmaxf(bx1 - bx0, by1 - by0), fmaxf(ix1 - ix0, iy1 - iy0)) + 128.0f;
    int tx0 = (int)floorf(bx0 - 16), ty0 = (int)floorf(by0 - 16), tx1 = (int)ceilf(bx1 + 16), ty1 = (int)ceilf(by1 + 16);
    int qx0 = (int)floorf(ix0 - margin), qy0 = (int)floorf(iy0 - margin), qx1 = (int)ceilf(ix1 + margin),
        qy1 = (int)ceilf(iy1 + margin);
    tx0 = tx0 < 0 ? 0 : tx0, ty0 = ty0 < 0 ? 0 : ty0, qx0 = qx0 < 0 ? 0 : qx0, qy0 = qy0 < 0 ? 0 : qy0;
    if (tx1 > tmpl->w) tx1 = tmpl->w;
    if (ty1 > tmpl->h) ty1 = tmpl->h;
    if (qx1 > img->w) qx1 = img->w;
    if (qy1 > img->h) qy1 = img->h;
    if (tx1 - tx0 < 8 || ty1 - ty0 < 8 || qx1 - qx0 < 8 || qy1 - qy0 < 8) return -1.0f;
    RotoGray tc = { tx1 - tx0, ty1 - ty0, malloc(sizeof(float) * (size_t)(tx1 - tx0) * (ty1 - ty0)) };
    RotoGray ic = { qx1 - qx0, qy1 - qy0, malloc(sizeof(float) * (size_t)(qx1 - qx0) * (qy1 - qy0)) };
    float* lp = malloc(sizeof(float) * 2 * (size_t)npoly);
    float r = -1.0f;
    if (tc.p && ic.p && lp) {
        for (int y = 0; y < tc.h; y++) memcpy(tc.p + (size_t)y * tc.w, tmpl->p + (size_t)(y + ty0) * tmpl->w + tx0, sizeof(float) * tc.w);
        for (int y = 0; y < ic.h; y++) memcpy(ic.p + (size_t)y * ic.w, img->p + (size_t)(y + qy0) * img->w + qx0, sizeof(float) * ic.w);
        for (int i = 0; i < npoly; i++) lp[i * 2] = poly[i * 2] - (float)tx0, lp[i * 2 + 1] = poly[i * 2 + 1] - (float)ty0;
        // H in the crops: T_img^-1 * H * T_tmpl
        float Tt[9] = { 1, 0, (float)tx0, 0, 1, (float)ty0, 0, 0, 1 }, Ti[9] = { 1, 0, (float)-qx0, 0, 1, (float)-qy0, 0, 0, 1 };
        float h[9], t[9];
        mat3_mul(H, Tt, t);
        mat3_mul(Ti, t, h);
        Level tp[MAX_LEVELS], ip[MAX_LEVELS];
        int want = o->levels > 0 ? o->levels : MAX_LEVELS;
        double tb0 = tl_time_seconds();
        int tn = pyramid_build(&tc, tp, want), in = pyramid_build(&ic, ip, want);
        if (getenv("ROTO_PROF")) printf("      [pirâmides %dx%d + %dx%d: %.1f ms]\n", tc.w, tc.h, ic.w, ic.h, (tl_time_seconds() - tb0) * 1000);
        if (tn && in) {
            r = align_pyr(tp, tn, ip, in, lp, npoly, h, o, inliers);
            if (r >= 0) { // back to the full frames: T_img * h * T_tmpl^-1
                float Tti[9] = { 1, 0, (float)-tx0, 0, 1, (float)-ty0, 0, 0, 1 }, Tq[9] = { 1, 0, (float)qx0, 0, 1, (float)qy0, 0, 0, 1 };
                mat3_mul(h, Tti, t);
                mat3_mul(Tq, t, H);
            }
        }
        for (int i = 0; i < MAX_LEVELS; i++) level_free(&tp[i]), level_free(&ip[i]);
    }
    free(tc.p), free(ic.p), free(lp);
    return r;
}

// --- Layers -----------------------------------------------------------------------------------------------------------------

// The union region of the layer's closed splines at a frame, as one polygon (the largest) in clip pixels; with
// several splines their convex hull. Returns points (malloc'd).
static int region_polygon(const Mask* m, const MaskLayer* l, float frame, float** out) {
    float* all = NULL;
    int n = 0, cap = 0;
    for (int s = 0; s < l->spline_count; s++) {
        float *xy, *fe;
        int k = mask_spline_flatten(m, l, &l->splines[s], frame, 1.0f, &xy, &fe);
        free(fe);
        if (k <= 0) continue;
        if (n + k > cap) {
            cap = (n + k) * 2;
            float* na = realloc(all, sizeof(float) * 2 * (size_t)cap);
            if (!na) {
                free(xy);
                break;
            }
            all = na;
        }
        memcpy(all + n * 2, xy, sizeof(float) * 2 * (size_t)k);
        n += k;
        free(xy);
    }
    int splines = 0;
    for (int s = 0; s < l->spline_count; s++) splines += l->splines[s].point_count > 0;
    if (splines > 1 && n > 2) { // convex hull (monotone chain)
        // sort by x then y
        for (int i = 1; i < n; i++) {
            float x = all[i * 2], y = all[i * 2 + 1];
            int j = i - 1;
            while (j >= 0 && (all[j * 2] > x || (all[j * 2] == x && all[j * 2 + 1] > y))) {
                all[(j + 1) * 2] = all[j * 2], all[(j + 1) * 2 + 1] = all[j * 2 + 1];
                j--;
            }
            all[(j + 1) * 2] = x, all[(j + 1) * 2 + 1] = y;
        }
        float* hull = malloc(sizeof(float) * 4 * (size_t)n);
        if (hull) {
            int k = 0;
            for (int pass = 0; pass < 2; pass++) {
                int start = k;
                for (int ii = 0; ii < n; ii++) {
                    int i = pass ? n - 1 - ii : ii;
                    float x = all[i * 2], y = all[i * 2 + 1];
                    while (k >= start + 2) {
                        float ax = hull[(k - 2) * 2], ay = hull[(k - 2) * 2 + 1], bx = hull[(k - 1) * 2], by = hull[(k - 1) * 2 + 1];
                        if ((bx - ax) * (y - ay) - (by - ay) * (x - ax) > 0) break;
                        k--;
                    }
                    hull[k * 2] = x, hull[k * 2 + 1] = y;
                    k++;
                }
                k--;
            }
            free(all);
            *out = hull;
            return k;
        }
    }
    *out = all;
    return n;
}

void roto_track_rebase(Mask* m, int layer, int ref) {
    if (layer < 0 || layer >= m->layer_count) return;
    MaskLayer* l = &m->layers[layer];
    float H[9], Hi[9];
    if (!mask_track_get(&l->track, ref, H) || !mat3_inverse(H, Hi)) {
        l->track.ref_frame = ref;
        return;
    }
    for (int s = 0; s < l->spline_count; s++)
        for (int i = 0; i < l->splines[s].point_count; i++) {
            MaskPoint* p = &l->splines[s].points[i];
            MaskPointValue* vals[1 + 4096];
            int nv = 0;
            vals[nv++] = &p->v;
            for (int k = 0; k < p->key_count && nv < 4097; k++) vals[nv++] = &p->keys[k].v;
            for (int k = 0; k < nv; k++) {
                float* xy[3] = { vals[k]->co, vals[k]->h1, vals[k]->h2 };
                for (int j = 0; j < 3; j++) {
                    float px, py;
                    mask_to_pixels(m, xy[j][0], xy[j][1], &px, &py);
                    mat3_apply(H, px, py, &px, &py);
                    mask_from_pixels(m, px, py, &xy[j][0], &xy[j][1]);
                }
            }
        }
    for (int i = 0; i < l->track.count; i++)
        if (l->track.valid[i]) mat3_mul(l->track.h[i], Hi, l->track.h[i]);
    l->track.ref_frame = ref;
    mask_touch(m);
}

// A frame-to-frame motion a real plane can make: the region's box stays convex with the same orientation (no fold) and
// its area changes by less than 1.6x either way in one frame (a collapse or blow-up means the solve slid off).
static bool motion_sane(const float D[9], const float* poly, int npoly) {
    float bx0 = 1e30f, by0 = 1e30f, bx1 = -1e30f, by1 = -1e30f;
    for (int i = 0; i < npoly; i++) {
        bx0 = fminf(bx0, poly[i * 2]), bx1 = fmaxf(bx1, poly[i * 2]);
        by0 = fminf(by0, poly[i * 2 + 1]), by1 = fmaxf(by1, poly[i * 2 + 1]);
    }
    float c[4][2] = { { bx0, by0 }, { bx1, by0 }, { bx1, by1 }, { bx0, by1 } }, q[4][2];
    for (int i = 0; i < 4; i++) {
        float w = D[6] * c[i][0] + D[7] * c[i][1] + D[8];
        if (w <= 1e-6f) return false; // behind the camera
        mat3_apply(D, c[i][0], c[i][1], &q[i][0], &q[i][1]);
        if (!isfinite(q[i][0]) || !isfinite(q[i][1])) return false;
    }
    double area = 0;
    for (int i = 0; i < 4; i++) {
        const float *a = q[i], *b = q[(i + 1) & 3], *n = q[(i + 2) & 3];
        double cr = (double)(b[0] - a[0]) * (n[1] - b[1]) - (double)(b[1] - a[1]) * (n[0] - b[0]);
        if (cr <= 0) return false; // folded or reversed (the box is counter-clockwise)
        area += (double)a[0] * b[1] - (double)b[0] * a[1];
    }
    area *= 0.5;
    double area0 = (double)(bx1 - bx0) * (by1 - by0);
    if (area0 <= 0) return false;
    double ratio = area / area0;
    return ratio > 1.0 / 1.6 && ratio < 1.6;
}

int roto_track_layer(Mask* m, int layer, int from, int to, RotoFrameFn get, void* user, const RotoTrackOptions* o,
                     char* err, size_t err_cap) {
    if (err_cap) err[0] = 0;
    if (layer < 0 || layer >= m->layer_count) {
        snprintf(err, err_cap, "%s", TR("Nenhuma camada para rastrear."));
        return -1;
    }
    MaskLayer* l = &m->layers[layer];
    RotoTrackOptions def;
    if (!o) {
        roto_track_options_default(&def);
        o = &def;
    }
    // the starting frame's homography: tracked, else the held one; a layer without a track starts its reference here
    float Hcur[9];
    if (l->track.count == 0 || !l->track.enabled) {
        if (l->track.count == 0) l->track.ref_frame = from;
        mask_track_eval(&l->track, (float)from, Hcur); // identity when disabled or empty
        if (l->track.count && !l->track.enabled) mask_track_get(&l->track, from, Hcur);
        l->track.enabled = true;
    } else {
        mask_track_eval(&l->track, (float)from, Hcur);
    }
    mask_track_set(&l->track, from, Hcur);
    float* poly = NULL;
    int npoly = region_polygon(m, l, (float)from, &poly);
    if (npoly < 3) {
        free(poly);
        snprintf(err, err_cap, "%s", TR("Desenhe uma forma fechada na camada para rastrear a região dentro dela."));
        return -1;
    }
    // the reference frame's region (the stored points: the track's identity)
    float* rpoly = NULL;
    int nrpoly = 0;
    {
        MaskLayer tmp = *l;
        tmp.track.enabled = false;
        nrpoly = region_polygon(m, &tmp, (float)l->track.ref_frame, &rpoly);
    }
    RotoGray ref = { 0 }, a = { 0 }, b = { 0 };
    bool have_ref = o->refine_ref && nrpoly >= 3 && get(user, l->track.ref_frame, &ref);
    if (!get(user, from, &a)) {
        free(poly), free(rpoly), roto_gray_free(&ref);
        snprintf(err, err_cap, "%s", TR("Não foi possível ler o quadro do clipe."));
        return -1;
    }
    int step = to >= from ? 1 : -1;
    int total = abs(to - from), done = 0;
    float D[9]; // last frame-to-frame motion (prediction)
    mat3_identity(D);
    int id = task_busy_id();
    for (int f = from; f != to; f += step) {
        if (id && task_cancel_requested(id)) break;
        int g = f + step;
        double tq0 = tl_time_seconds();
        if (!get(user, g, &b)) break;
        // frame f's region: the reference polygon through H_f
        float* pf = malloc(sizeof(float) * 2 * (size_t)npoly);
        if (!pf) break;
        float Hf[9];
        mask_track_eval(&l->track, (float)f, Hf);
        for (int i = 0; i < npoly; i++) pf[i * 2] = poly[i * 2], pf[i * 2 + 1] = poly[i * 2 + 1];
        if (f != from) { // poly is the region at `from`: move it with the track since
            float Hfrom[9], Hfi[9], T[9];
            mask_track_get(&l->track, from, Hfrom);
            if (mat3_inverse(Hfrom, Hfi)) {
                mat3_mul(Hf, Hfi, T);
                for (int i = 0; i < npoly; i++) mat3_apply(T, poly[i * 2], poly[i * 2 + 1], &pf[i * 2], &pf[i * 2 + 1]);
            }
        }
        float Dg[9];
        memcpy(Dg, D, sizeof Dg);
        double tq1 = tl_time_seconds();
        float inl = 1.0f;
        float r = roto_track_align_ex(&a, &b, pf, npoly, Dg, o, &inl);
        double tq2 = tl_time_seconds();
        bool sane = r >= 0 && inl >= 0.4f && motion_sane(Dg, pf, npoly);
        if (getenv("ROTO_PROF")) printf("    [rastreio] quadro %d: rms %.4f, inliers %.3f, %s\n", g, r, inl, sane ? "ok" : "perdido");
        free(pf);
        if (!sane) { // lost: the user corrects the shape (or excludes what covers it) and tracks on from there
            snprintf(err, err_cap, TR("Rastreio perdido no quadro %d (a região foi coberta ou mudou de repente): os quadros anteriores ficaram."), g);
            break;
        }
        float Hg[9];
        mat3_mul(Dg, Hf, Hg);
        if (have_ref) { // against the reference frame: no drift
            float Hr[9];
            memcpy(Hr, Hg, sizeof Hr);
            RotoTrackOptions ro = *o;
            ro.search = 0;
            ro.levels = 2;
            float rinl = 1.0f;
            float rr = roto_track_align_ex(&ref, &b, rpoly, nrpoly, Hr, &ro, &rinl);
            if (rr >= 0 && rinl < 0.9f) { // partly covered: polish at full resolution with all the iterations
                float Hp[9], pinl = 1.0f;
                memcpy(Hp, Hr, sizeof Hp);
                ro.levels = 1;
                float rp = roto_track_align_ex(&ref, &b, rpoly, nrpoly, Hp, &ro, &pinl);
                if (rp >= 0 && pinl >= rinl - 0.02f) memcpy(Hr, Hp, sizeof Hr), rr = rp, rinl = pinl;
            }
            // The reference is the clean plane: something moving in front matches itself from one frame to the next and
            // pulls the frame-to-frame solve (high quality there, wrong plane), while against the reference it is an
            // outlier. So the reference wins whenever it matched enough of the region, not only when it beats the
            // frame-to-frame quality.
            if (rr >= 0 && rr <= r * 3.0f + 0.02f && rinl >= 0.35f) memcpy(Hg, Hr, sizeof Hg);
            if (getenv("ROTO_PROF")) printf("    [rastreio] referência: rms %.4f, qualidade %.3f\n", rr, rinl);
        }
        if (getenv("ROTO_PROF")) printf("    [rastreio] ler %.1f ms, quadro a quadro %.1f ms, referência %.1f ms\n", (tq1 - tq0) * 1000, (tq2 - tq1) * 1000, (tl_time_seconds() - tq2) * 1000);
        mask_track_set(&l->track, g, Hg);
        // the motion for the next prediction
        float Hfi[9];
        if (mat3_inverse(Hf, Hfi)) mat3_mul(Hg, Hfi, D);
        roto_gray_free(&a);
        a = b;
        memset(&b, 0, sizeof b);
        done++;
        if (total) task_step((float)done / (float)total);
    }
    roto_gray_free(&a), roto_gray_free(&b), roto_gray_free(&ref);
    free(poly), free(rpoly);
    mask_touch(m);
    return done;
}

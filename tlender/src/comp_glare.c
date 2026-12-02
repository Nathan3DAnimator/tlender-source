// The Glare node (Blender 5.1's CPU code): highlights with a smooth clamp, then Bloom, Fog Glow (an FFT convolution
// with Spencer et al.'s glare kernel), Streaks, Ghosts, Simple Star or Sun Beams, mixed with the input.
#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "comp_internal.h"
#include "i18n.h"
#include "platform.h"

#define MAX_GLARE_ITERATIONS 5

typedef struct Glare {
    CompCtx* x;
    const Node* n;
    int type, quality;
    float threshold, smoothness, max_bright;
    bool clamp;
    float strength, saturation, tint[3], size;
    int streaks, iterations;
    float streaks_angle, fade, color_mod;
    bool diagonal;
    float sun[2];
} Glare;

static float glare_clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }

// --- Highlights ---------------------------------------------------------------------------------------------------------

static float smooth_min(float a, float b, float k) {
    if (k == 0.0f) return fminf(a, b);
    float h = fmaxf(k - fabsf(a - b), 0.0f) / k;
    return fminf(a, b) - h * h * k * (1.0f / 4.0f);
}
static float smooth_max(float a, float b, float k) { return -smooth_min(-a, -b, k); }

static float adaptive_smooth_clamp(float x, float lo, float hi, float k) {
    float range = fabsf(lo - hi);
    float min_k = fminf(k, fminf(fabsf(lo), range)), max_k = fminf(k, fminf(fabsf(hi), range));
    return smooth_min(hi, smooth_max(lo, x, min_k), max_k);
}

typedef struct HiJob {
    const Glare* g;
    const CompVal* in;
    CompVal* out;
} HiJob;

static void highlights_rows(void* arg, int y0, int y1) {
    HiJob* j = arg;
    const Glare* g = j->g;
    int w = j->out->w, iw = j->in->w, ih = j->in->h;
    for (int y = y0; y < y1; y++)
        for (int x = 0; x < w; x++) {
            float c[4] = { 0, 0, 0, 0 };
            if (g->quality == CMP_GLARE_QUALITY_HIGH) {
                cv_load_zero(j->in, x, y, c);
            } else if (g->quality == CMP_GLARE_QUALITY_MEDIUM) {
                cv_sample_bilinear_extended(j->in, ((float)x * 2.0f + 1.0f) / (float)iw, ((float)y * 2.0f + 1.0f) / (float)ih, c);
            } else {
                float s[4][4];
                cv_sample_bilinear_extended(j->in, ((float)x * 4 + 1) / (float)iw, ((float)y * 4 + 1) / (float)ih, s[0]);
                cv_sample_bilinear_extended(j->in, ((float)x * 4 + 3) / (float)iw, ((float)y * 4 + 1) / (float)ih, s[1]);
                cv_sample_bilinear_extended(j->in, ((float)x * 4 + 1) / (float)iw, ((float)y * 4 + 3) / (float)ih, s[2]);
                cv_sample_bilinear_extended(j->in, ((float)x * 4 + 3) / (float)iw, ((float)y * 4 + 3) / (float)ih, s[3]);
                for (int k = 0; k < 4; k++) c[k] = (s[0][k] + s[1][k] + s[2][k] + s[3][k]) / 4.0f;
            }
            float hsv[3], rgb[3];
            comp_rgb_to_hsv(c, hsv);
            hsv[2] = adaptive_smooth_clamp(hsv[2], g->threshold, g->max_bright, g->smoothness) - g->threshold;
            comp_hsv_to_rgb(hsv, rgb);
            float* o = cv_data(j->out) + ((size_t)y * w + x) * 4;
            o[0] = rgb[0], o[1] = rgb[1], o[2] = rgb[2], o[3] = 1.0f;
        }
}

// --- Simple Star -----------------------------------------------------------------------------------------------------

typedef struct StarJob {
    const Glare* g;
    float* img; // RGBA w x h, filtered in place
    const float* add; // the other pass, added at the end (NULL: none)
    int w, h;
    int dx, dy; // line direction
} StarJob;

static inline float* px_at(float* img, int w, int h, int x, int y) {
    return (x < 0 || y < 0 || x >= w || y >= h) ? NULL : img + ((size_t)y * w + x) * 4;
}

// Causal and non causal recursive filter along one line of pixels (start, direction, length).
static void star_line(const StarJob* j, int sx, int sy, int len) {
    int w = j->w, h = j->h, dx = j->dx, dy = j->dy;
    float fade = j->g->fade;
    static const float zero[4] = { 0, 0, 0, 0 };
    int ex = sx + (len - 1) * dx, ey = sy + (len - 1) * dy;
    for (int i = 0; i < j->g->iterations; i++) {
        for (int k = 0; k < len; k++) {
            int x = sx + k * dx, y = sy + k * dy;
            float* c = px_at(j->img, w, h, x, y);
            const float* p = px_at(j->img, w, h, x - i * dx, y - i * dy);
            const float* nn = px_at(j->img, w, h, x + i * dx, y + i * dy);
            if (!p) p = zero;
            if (!nn) nn = zero;
            float avg[4];
            for (int q = 0; q < 4; q++) avg[q] = (p[q] + nn[q]) / 2.0f;
            for (int q = 0; q < 4; q++) c[q] = c[q] + (avg[q] - c[q]) * fade;
        }
        for (int k = 0; k < len; k++) {
            int x = ex - k * dx, y = ey - k * dy;
            float* c = px_at(j->img, w, h, x, y);
            const float* p = px_at(j->img, w, h, x + i * dx, y + i * dy);
            const float* nn = px_at(j->img, w, h, x - i * dx, y - i * dy);
            if (!p) p = zero;
            if (!nn) nn = zero;
            float avg[4];
            for (int q = 0; q < 4; q++) avg[q] = (p[q] + nn[q]) / 2.0f;
            for (int q = 0; q < 4; q++) c[q] = c[q] + (avg[q] - c[q]) * fade;
        }
    }
    if (j->add)
        for (int k = 0; k < len; k++) {
            int x = sx + k * dx, y = sy + k * dy;
            float* c = px_at(j->img, w, h, x, y);
            const float* a = j->add + ((size_t)y * w + x) * 4;
            c[0] += a[0], c[1] += a[1], c[2] += a[2], c[3] = 1.0f;
        }
}

static void star_axis_item(void* arg, int i) { // rows (dx 1) or columns (dy 1)
    StarJob* j = arg;
    if (j->dx) star_line(j, 0, i, j->w);
    else star_line(j, i, 0, j->h);
}

static int diag_len(int w, int h, int i) {
    int longest = w < h ? w : h, a = i + 1, b = w + h - 1 - i;
    int m = a < b ? a : b;
    return m < longest ? m : longest;
}

static void star_diag_item(void* arg, int i) {
    StarJob* j = arg;
    int w = j->w, h = j->h, len = diag_len(w, h, i);
    if (j->dx == 1) { // diagonal (1, 1)
        int sx = i - (h - 1) > 0 ? i - (h - 1) : 0, sy = (h - 1) - i > 0 ? (h - 1) - i : 0;
        star_line(j, sx, sy, len);
    } else { // anti-diagonal (-1, 1)
        int sx = i < w - 1 ? i : w - 1, sy = i - (w - 1) > 0 ? i - (w - 1) : 0;
        star_line(j, sx, sy, len);
    }
}

static bool glare_simple_star(Glare* g, const CompVal* hi, CompVal* out) {
    CompCtx* x = g->x;
    int w = hi->w, h = hi->h;
    size_t bytes = sizeof(float) * (size_t)w * h * 4;
    CompVal first;
    if (!cv_alloc_like(x, &first, CV_COLOR, hi) || !cv_alloc_like(x, out, CV_COLOR, hi)) return false;
    memcpy(cv_data(&first), cv_data(hi), bytes);
    memcpy(cv_data(out), cv_data(hi), bytes);
    StarJob a = { g, cv_data(&first), NULL, w, h, 1, g->diagonal ? 1 : 0 };
    StarJob b = { g, cv_data(out), cv_data(&first), w, h, g->diagonal ? -1 : 0, 1 };
    if (g->diagonal) {
        tl_parallel_for(w + h - 1, star_diag_item, &a);
        tl_parallel_for(w + h - 1, star_diag_item, &b);
    } else {
        tl_parallel_for(h, star_axis_item, &a);
        tl_parallel_for(w, star_axis_item, &b);
    }
    cv_release(&first);
    return true;
}

// --- Streaks ---------------------------------------------------------------------------------------------------------

typedef struct StreakJob {
    const CompVal* in;
    CompVal* out;
    float vx, vy, cm, fade[3];
} StreakJob;

static void streak_rows(void* arg, int y0, int y1) {
    StreakJob* j = arg;
    int w = j->out->w, h = j->out->h;
    for (int y = y0; y < y1; y++)
        for (int x = 0; x < w; x++) {
            float u = ((float)x + 0.5f) / (float)w, v = ((float)y + 0.5f) / (float)h;
            float vx = j->vx / (float)w, vy = j->vy / (float)h;
            float n[3][4], c[4];
            cv_sample_bilinear_zero(j->in, u + vx, v + vy, n[0]);
            cv_sample_bilinear_zero(j->in, u + vx * 2.0f, v + vy * 2.0f, n[1]);
            cv_sample_bilinear_zero(j->in, u + vx * 3.0f, v + vy * 3.0f, n[2]);
            n[0][1] *= j->cm, n[0][2] *= j->cm;
            n[1][0] *= j->cm, n[1][1] *= j->cm;
            n[2][0] *= j->cm, n[2][2] *= j->cm;
            cv_sample_bilinear_zero(j->in, u, v, c);
            float* o = cv_data(j->out) + ((size_t)y * w + x) * 4;
            for (int k = 0; k < 4; k++) o[k] = (c[k] + j->fade[0] * n[0][k] + j->fade[1] * n[1][k] + j->fade[2] * n[2][k]) / 2.0f;
        }
}

static bool glare_streaks(Glare* g, const CompVal* hi, CompVal* out) {
    CompCtx* x = g->x;
    size_t n = (size_t)hi->w * hi->h * 4;
    if (!cv_alloc_like(x, out, CV_COLOR, hi)) return false;
    memset(cv_data(out), 0, n * sizeof(float));
    CompVal a, b;
    if (!cv_alloc_like(x, &a, CV_COLOR, hi) || !cv_alloc_like(x, &b, CV_COLOR, hi)) return false;
    float atten = 1.0f / (float)(MAX_GLARE_ITERATIONS + 1 - g->iterations);
    for (int s = 0; s < g->streaks; s++) {
        float ang = g->streaks_angle + ((float)s / (float)g->streaks) * 6.28318530718f;
        float dx = cosf(ang), dy = sinf(ang);
        memcpy(cv_data(&a), cv_data(hi), n * sizeof(float));
        for (int it = 0; it < g->iterations; it++) {
            float cm = 1.0f - powf(g->color_mod, (float)(it + 1));
            float mag = powf(4.0f, (float)it);
            float f = powf(g->fade, mag);
            StreakJob j = { &a, &b, dx * mag, dy * mag, cm, { f, f * f, f * f * f } };
            comp_parallel_rows(hi->h, streak_rows, &j);
            if (it != g->iterations - 1) memcpy(cv_data(&a), cv_data(&b), n * sizeof(float));
            if (comp_cancelled(x)) break;
        }
        float* o = cv_data(out);
        const float* r = cv_data(&b);
        for (size_t p = 0; p < n; p += 4) {
            o[p] += r[p] * atten, o[p + 1] += r[p + 1] * atten, o[p + 2] += r[p + 2] * atten;
            o[p + 3] = 1.0f;
        }
    }
    cv_release(&a), cv_release(&b);
    return true;
}

// --- Ghosts -----------------------------------------------------------------------------------------------------------

typedef struct GhostJob {
    const CompVal *a, *b;
    CompVal* out;
    float scales[4], mods[4][4];
    bool base;
} GhostJob;

static void ghost_rows(void* arg, int y0, int y1) {
    GhostJob* j = arg;
    int w = j->out->w, h = j->out->h;
    for (int y = y0; y < y1; y++)
        for (int x = 0; x < w; x++) {
            float u = ((float)x + 0.5f) / (float)w, v = ((float)y + 0.5f) / (float)h;
            float dist = sqrtf((u - 0.5f) * (u - 0.5f) + (v - 0.5f) * (v - 0.5f)) * 2.0f;
            float* o = cv_data(j->out) + ((size_t)y * w + x) * 4;
            if (j->base) {
                float s[4], bg[4];
                cv_sample_bilinear_zero(j->a, (u - 0.5f) * 2.13f + 0.5f, (v - 0.5f) * 2.13f + 0.5f, s);
                cv_sample_bilinear_zero(j->b, (u - 0.5f) * -0.97f + 0.5f, (v - 0.5f) * -0.97f + 0.5f, bg);
                float sa = fmaxf(0.0f, 1.0f - dist * 2.13f), ba = fmaxf(0.0f, 1.0f - dist * 0.97f);
                for (int k = 0; k < 4; k++) o[k] = s[k] * sa + bg[k] * ba;
                continue;
            }
            float acc[4] = { 0, 0, 0, 0 };
            for (int i = 0; i < 4; i++) {
                float sc = j->scales[i], c[4];
                cv_sample_bilinear_zero(j->a, (u - 0.5f) * sc + 0.5f, (v - 0.5f) * sc + 0.5f, c);
                float att = fmaxf(0.0f, 1.0f - dist * fabsf(sc)) / 4.0f;
                for (int k = 0; k < 4; k++) acc[k] += c[k] * att * j->mods[i][k];
            }
            o[0] += acc[0], o[1] += acc[1], o[2] += acc[2], o[3] = 1.0f;
        }
}

static bool glare_ghosts(Glare* g, const CompVal* hi, CompVal* out) {
    CompCtx* x = g->x;
    float qf = (float)(1 << g->quality);
    float small_r = 16.0f / qf, big_r = small_r * 2.0f;
    CompVal sm, bg, base, input;
    size_t n = (size_t)hi->w * hi->h * 4;
    if (!cv_alloc_like(x, &sm, CV_COLOR, hi) || !cv_alloc_like(x, &bg, CV_COLOR, hi)) return false;
    memcpy(cv_data(&sm), cv_data(hi), n * sizeof(float));
    memcpy(cv_data(&bg), cv_data(hi), n * sizeof(float));
    if (!comp_blur_separable(x, &sm, small_r, small_r, CMP_BLUR_GAUSS) ||
        !comp_blur_separable(x, &bg, big_r, big_r, CMP_BLUR_GAUSS) || !cv_alloc_like(x, &base, CV_COLOR, hi))
        return false;
    GhostJob jb = { &sm, &bg, &base, { 0 }, { { 0 } }, true };
    comp_parallel_rows(hi->h, ghost_rows, &jb);
    cv_release(&sm), cv_release(&bg);
    if (!cv_alloc_like(x, out, CV_COLOR, hi) || !cv_alloc_like(x, &input, CV_COLOR, hi)) return false;
    memset(cv_data(out), 0, n * sizeof(float));
    memcpy(cv_data(&input), cv_data(&base), n * sizeof(float));
    float cmf = 1.0f - g->color_mod;
    GhostJob j;
    memset(&j, 0, sizeof j);
    j.a = &input, j.out = out;
    float mods[4][4] = { { 1, 1, 1, 1 }, { 1, cmf, cmf, 1 }, { cmf, cmf, 1, 1 }, { cmf, 1, cmf, 1 } };
    memcpy(j.mods, mods, sizeof mods);
    float offset = (g->iterations % 2 == 1) ? 0.5f : 0.0f;
    for (int it = 1; it < g->iterations; it++) {
        for (int i = 0; i < 4; i++) {
            int gi = it * 4 + i;
            float prog = ((float)gi + offset) / (float)(g->iterations * 4);
            j.scales[i] = 2.1f * (1.0f - prog);
            if (i % 2 == 1) j.scales[i] = -0.99f / j.scales[i];
        }
        comp_parallel_rows(hi->h, ghost_rows, &j);
        if (it != g->iterations - 1) memcpy(cv_data(&input), cv_data(out), n * sizeof(float));
    }
    cv_release(&input), cv_release(&base);
    return true;
}

// --- Bloom -------------------------------------------------------------------------------------------------------------

static void karis(const float* c1, const float* c2, const float* c3, const float* c4, float* o) {
    float w1 = 1.0f / (fmaxf(c1[0], fmaxf(c1[1], c1[2])) + 1.0f), w2 = 1.0f / (fmaxf(c2[0], fmaxf(c2[1], c2[2])) + 1.0f);
    float w3 = 1.0f / (fmaxf(c3[0], fmaxf(c3[1], c3[2])) + 1.0f), w4 = 1.0f / (fmaxf(c4[0], fmaxf(c4[1], c4[2])) + 1.0f);
    float s = w1 + w2 + w3 + w4, r = s != 0.0f ? 1.0f / s : 0.0f;
    for (int k = 0; k < 4; k++) o[k] = (c1[k] * w1 + c2[k] * w2 + c3[k] * w3 + c4[k] * w4) * r;
}

typedef struct BloomJob {
    const CompVal* in;
    CompVal* out;
    bool karis;
} BloomJob;

static void bloom_down_rows(void* arg, int y0, int y1) {
    BloomJob* j = arg;
    int w = j->out->w, h = j->out->h;
    float pw = 1.0f / (float)j->in->w, ph = 1.0f / (float)j->in->h;
    for (int y = y0; y < y1; y++)
        for (int x = 0; x < w; x++) {
            float u = ((float)x + 0.5f) / (float)w, v = ((float)y + 0.5f) / (float)h;
            float c[4], uln[4], urn[4], lln[4], lrn[4], lf[4], rf[4], uf[4], dfar[4], ulf[4], urf[4], llf[4], lrf[4];
            cv_sample_bilinear_extended(j->in, u, v, c);
            cv_sample_bilinear_extended(j->in, u - pw, v + ph, uln);
            cv_sample_bilinear_extended(j->in, u + pw, v + ph, urn);
            cv_sample_bilinear_extended(j->in, u - pw, v - ph, lln);
            cv_sample_bilinear_extended(j->in, u + pw, v - ph, lrn);
            cv_sample_bilinear_extended(j->in, u - 2 * pw, v, lf);
            cv_sample_bilinear_extended(j->in, u + 2 * pw, v, rf);
            cv_sample_bilinear_extended(j->in, u, v + 2 * ph, uf);
            cv_sample_bilinear_extended(j->in, u, v - 2 * ph, dfar);
            cv_sample_bilinear_extended(j->in, u - 2 * pw, v + 2 * ph, ulf);
            cv_sample_bilinear_extended(j->in, u + 2 * pw, v + 2 * ph, urf);
            cv_sample_bilinear_extended(j->in, u - 2 * pw, v - 2 * ph, llf);
            cv_sample_bilinear_extended(j->in, u + 2 * pw, v - 2 * ph, lrf);
            float* o = cv_data(j->out) + ((size_t)y * w + x) * 4;
            if (!j->karis) {
                for (int k = 0; k < 4; k++)
                    o[k] = (4.0f / 32.0f) * c[k] + (4.0f / 32.0f) * (uln[k] + urn[k] + lln[k] + lrn[k]) +
                           (2.0f / 32.0f) * (lf[k] + rf[k] + uf[k] + dfar[k]) + (1.0f / 32.0f) * (ulf[k] + urf[k] + llf[k] + lrf[k]);
            } else {
                float cs[4], ul[4], ur[4], lr[4], ll[4];
                karis(uln, urn, lrn, lln, cs);
                karis(ulf, uf, c, lf, ul);
                karis(uf, urf, rf, c, ur);
                karis(c, rf, lrf, dfar, lr);
                karis(lf, c, dfar, llf, ll);
                for (int k = 0; k < 4; k++) o[k] = (4.0f / 8.0f) * cs[k] + (1.0f / 8.0f) * (ul[k] + ur[k] + ll[k] + lr[k]);
            }
        }
}

static void bloom_up_rows(void* arg, int y0, int y1) {
    BloomJob* j = arg;
    int w = j->out->w, h = j->out->h;
    float pw = 1.0f / (float)w, ph = 1.0f / (float)h;
    static const float off[9][3] = { { 0, 0, 4 }, { -1, 0, 2 }, { 0, 1, 2 }, { 1, 0, 2 }, { 0, -1, 2 },
                                     { -1, -1, 1 }, { -1, 1, 1 }, { 1, -1, 1 }, { 1, 1, 1 } };
    for (int y = y0; y < y1; y++)
        for (int x = 0; x < w; x++) {
            float u = ((float)x + 0.5f) / (float)w, v = ((float)y + 0.5f) / (float)h;
            float up[4] = { 0, 0, 0, 0 }, c[4];
            for (int k = 0; k < 9; k++) {
                cv_sample_bilinear_extended(j->in, u + pw * off[k][0], v + ph * off[k][1], c);
                for (int q = 0; q < 4; q++) up[q] += (off[k][2] / 16.0f) * c[q];
            }
            float* o = cv_data(j->out) + ((size_t)y * w + x) * 4;
            o[0] += up[0], o[1] += up[1], o[2] += up[2], o[3] = 1.0f;
        }
}

static int bloom_chain_length(const Glare* g, int w, int h) {
    int smaller = w < h ? w : h;
    float scaled = (float)smaller * g->size;
    return (int)log2f(fmaxf(1.0f, scaled));
}

static bool glare_bloom(Glare* g, const CompVal* hi, CompVal* out) {
    CompCtx* x = g->x;
    int chain = bloom_chain_length(g, hi->w, hi->h);
    if (chain < 2) {
        if (!cv_alloc_like(x, out, CV_COLOR, hi)) return false;
        memcpy(cv_data(out), cv_data(hi), sizeof(float) * (size_t)hi->w * hi->h * 4);
        return true;
    }
    CompVal* ch = calloc((size_t)chain, sizeof(CompVal));
    if (!ch) {
        comp_fail(x, TR("Memória insuficiente para a composição"));
        return false;
    }
    bool ok = cv_alloc_like(x, &ch[0], CV_COLOR, hi);
    if (ok) memcpy(cv_data(&ch[0]), cv_data(hi), sizeof(float) * (size_t)hi->w * hi->h * 4);
    for (int i = 0; ok && i < chain - 1; i++) {
        ok = cv_alloc(x, &ch[i + 1], CV_COLOR, ch[i].w / 2, ch[i].h / 2, NULL);
        if (!ok) break;
        BloomJob j = { &ch[i], &ch[i + 1], i == 0 };
        comp_parallel_rows(ch[i + 1].h, bloom_down_rows, &j);
    }
    for (int i = chain - 1; ok && i >= 1; i--) {
        BloomJob j = { &ch[i], &ch[i - 1], false };
        comp_parallel_rows(ch[i - 1].h, bloom_up_rows, &j);
        cv_release(&ch[i]);
    }
    if (ok) *out = ch[0];
    else
        for (int i = 0; i < chain; i++) cv_release(&ch[i]);
    free(ch);
    return ok;
}

// --- Fog Glow: FFT convolution ------------------------------------------------------------------------------------------

typedef struct Cpx {
    float re, im;
} Cpx;

// Blender's optimal real transform size: the next even number whose factors are 2, 3, 5 and 7.
static bool is_humble(int n) {
    while (n > 1 && n % 2 == 0) n /= 2;
    while (n > 1 && n % 3 == 0) n /= 3;
    while (n > 1 && n % 5 == 0) n /= 5;
    while (n > 1 && n % 7 == 0) n /= 7;
    return n <= 1;
}
static int optimal_size(int n) {
    if (n % 2) n++;
    while (!is_humble(n)) n += 2;
    return n;
}

// A mixed radix (2, 3, 5, 7) complex FFT of length n with stride, recursive decimation in time.
typedef struct FftPlan {
    int n;
    int factors[32], nf;
    Cpx* tw; // e^{-2 pi i k / n}
} FftPlan;

static bool fft_plan(FftPlan* p, int n) {
    p->n = n;
    p->nf = 0;
    int m = n;
    static const int primes[4] = { 2, 3, 5, 7 };
    for (int i = 0; i < 4; i++)
        while (m % primes[i] == 0) {
            p->factors[p->nf++] = primes[i];
            m /= primes[i];
        }
    if (m != 1) return false;
    p->tw = malloc(sizeof(Cpx) * (size_t)n);
    if (!p->tw) return false;
    for (int k = 0; k < n; k++) {
        double a = -2.0 * 3.14159265358979323846 * (double)k / (double)n;
        p->tw[k].re = (float)cos(a), p->tw[k].im = (float)sin(a);
    }
    return true;
}

// out[k * os] = DFT of in[i * is] over n points; factor index f; tws: twiddle stride into the full table.
static void fft_rec(const FftPlan* p, const Cpx* in, int is, Cpx* out, int n, int f, int tws, bool inv) {
    if (n == 1) {
        out[0] = in[0];
        return;
    }
    int r = p->factors[f], m = n / r;
    for (int q = 0; q < r; q++) fft_rec(p, in + (size_t)q * is, is * r, out + (size_t)q * m, m, f + 1, tws * r, inv);
    // butterflies: out holds r sub-DFTs of length m, contiguous; combine in place through a small buffer
    Cpx tmp[7];
    for (int k = 0; k < m; k++) {
        Cpx v[7];
        for (int q = 0; q < r; q++) {
            Cpx a = out[(size_t)q * m + k];
            int ti = (q * k * tws) % p->n;
            Cpx t = p->tw[ti];
            if (inv) t.im = -t.im;
            v[q].re = a.re * t.re - a.im * t.im;
            v[q].im = a.re * t.im + a.im * t.re;
        }
        for (int s = 0; s < r; s++) {
            float sr = 0, si = 0;
            for (int q = 0; q < r; q++) {
                int ti = ((q * s) % r) * (p->n / r);
                Cpx t = p->tw[ti];
                if (inv) t.im = -t.im;
                sr += v[q].re * t.re - v[q].im * t.im;
                si += v[q].re * t.im + v[q].im * t.re;
            }
            tmp[s].re = sr, tmp[s].im = si;
        }
        for (int s = 0; s < r; s++) out[(size_t)s * m + k] = tmp[s];
    }
}

typedef struct Fft2Job {
    const FftPlan* p;
    Cpx* data;
    int w, h, nch;
    bool rows, inv;
} Fft2Job;

static void fft2_item(void* arg, int i) {
    Fft2Job* j = arg;
    int len = j->rows ? j->w : j->h;
    Cpx* in = malloc(sizeof(Cpx) * (size_t)len * 2);
    if (!in) return;
    Cpx* out = in + len;
    int lines = j->rows ? j->h : j->w;
    int ch = i / lines, line = i % lines;
    Cpx* base = j->data + (size_t)ch * j->w * j->h;
    for (int k = 0; k < len; k++) in[k] = j->rows ? base[(size_t)line * j->w + k] : base[(size_t)k * j->w + line];
    fft_rec(j->p, in, 1, out, len, 0, 1, j->inv);
    for (int k = 0; k < len; k++) {
        if (j->rows) base[(size_t)line * j->w + k] = out[k];
        else base[(size_t)k * j->w + line] = out[k];
    }
    free(in);
}

static void fft2(const FftPlan* pw, const FftPlan* ph, Cpx* data, int w, int h, int nch, bool inv) {
    Fft2Job a = { pw, data, w, h, nch, true, inv };
    tl_parallel_for(h * nch, fft2_item, &a);
    Fft2Job b = { ph, data, w, h, nch, false, inv };
    tl_parallel_for(w * nch, fft2_item, &b);
}

static float fog_kernel_value(int x, int y, float fov_per_px_deg) {
    float theta = sqrtf((float)x * (float)x + (float)y * (float)y) * fov_per_px_deg;
    float f0 = 2.61f * 1e6f * expf(-(theta / 0.02f) * (theta / 0.02f));
    float t = theta + 0.02f;
    float f1 = 20.91f / (t * t * t), f2 = 72.37f / (t * t);
    return 0.384f * f0 + 0.478f * f1 + 0.138f * f2;
}

static bool glare_fog(Glare* g, const CompVal* hi, CompVal* out) {
    CompCtx* x = g->x;
    int iw = hi->w, ih = hi->h;
    int ks = iw > ih ? iw : ih;
    int sw = optimal_size(iw + ks - 1), sh = optimal_size(ih + ks - 1);
    FftPlan pw = { 0 }, ph = { 0 };
    // Two complex planes: R + iG and B + i*0, then the kernel (real)
    Cpx* img = calloc((size_t)sw * sh * 3, sizeof(Cpx));
    if (!img || !fft_plan(&pw, sw) || !fft_plan(&ph, sh) || !cv_alloc_like(x, out, CV_COLOR, hi)) {
        free(img), free(pw.tw), free(ph.tw);
        comp_fail(x, TR("Memória insuficiente para a composição"));
        return false;
    }
    Cpx* rg = img;
    Cpx* bk = img + (size_t)sw * sh;
    Cpx* ker = bk + (size_t)sw * sh;
    const float* d = cv_data(hi);
    for (int y = 0; y < ih; y++)
        for (int xx = 0; xx < iw; xx++) {
            const float* c = d + ((size_t)y * iw + xx) * 4;
            rg[(size_t)y * sw + xx].re = c[0], rg[(size_t)y * sw + xx].im = c[1];
            bk[(size_t)y * sw + xx].re = c[2];
        }
    float fov = 180.0f + (10.0f - 180.0f) * powf(g->size, 1.0f / 3.0f);
    float fpp = fov / (float)ks;
    double sum = 0.0;
    int cx = sw / 2, cy = sh / 2;
    for (int y = 0; y < sh; y++)
        for (int xx = 0; xx < sw; xx++) {
            int kx = xx - cx, ky = y - cy;
            float v = fog_kernel_value(kx, ky, fpp);
            sum += v;
            int ox = ((kx % sw) + sw) % sw, oy = ((ky % sh) + sh) % sh;
            ker[(size_t)oy * sw + ox].re = v;
        }
    fft2(&pw, &ph, img, sw, sh, 3, false);
    // Convolution: the kernel is real and even-symmetric... in general: multiply both images by its transform.
    float norm = (float)((double)sw * sh * sum);
    for (size_t p = 0; p < (size_t)sw * sh; p++) {
        Cpx k = ker[p];
        k.re /= norm, k.im /= norm;
        Cpx a = rg[p], b = bk[p];
        rg[p].re = a.re * k.re - a.im * k.im, rg[p].im = a.re * k.im + a.im * k.re;
        bk[p].re = b.re * k.re - b.im * k.im, bk[p].im = b.re * k.im + b.im * k.re;
    }
    fft2(&pw, &ph, img, sw, sh, 2, true);
    float* o = cv_data(out);
    for (int y = 0; y < ih; y++)
        for (int xx = 0; xx < iw; xx++) {
            float* c = o + ((size_t)y * iw + xx) * 4;
            c[0] = rg[(size_t)y * sw + xx].re, c[1] = rg[(size_t)y * sw + xx].im, c[2] = bk[(size_t)y * sw + xx].re;
            c[3] = d[((size_t)y * iw + xx) * 4 + 3];
        }
    free(img), free(pw.tw), free(ph.tw);
    return true;
}

// --- Sun beams -----------------------------------------------------------------------------------------------------------

typedef struct SunJob {
    const CompVal* in;
    CompVal* out;
    float sx, sy;
    int max_steps;
    float jitter;
} SunJob;

static void sun_rows(void* arg, int y0, int y1) {
    SunJob* j = arg;
    int w = j->out->w, h = j->out->h;
    for (int y = y0; y < y1; y++)
        for (int x = 0; x < w; x++) {
            float cx = (float)x + 0.5f, cy = (float)y + 0.5f;
            float spx = j->sx * (float)w, spy = j->sy * (float)h;
            float dx = spx - cx, dy = spy - cy;
            float len = sqrtf(dx * dx + dy * dy);
            int steps = (int)fminf(len, (float)j->max_steps);
            float acc[4] = { 0, 0, 0, 0 }, wsum = 0.0f;
            float* o = cv_data(j->out) + ((size_t)y * w + x) * 4;
            if (steps <= 0) {
                cv_load_zero(j->in, x, y, o);
                continue;
            }
            float ux = dx / len, uy = dy / len;
            for (int i = 0; i < steps; i++) {
                float t = (float)i;
                float c[4];
                cv_sample_bilinear_zero(j->in, (cx + ux * t) / (float)w, (cy + uy * t) / (float)h, c);
                float wt = 1.0f - t / (float)steps;
                for (int k = 0; k < 4; k++) acc[k] += c[k] * wt;
                wsum += wt;
            }
            for (int k = 0; k < 4; k++) o[k] = wsum > 0 ? acc[k] / wsum : 0.0f;
            o[3] = 1.0f;
        }
}

static bool glare_sun_beams(Glare* g, const CompVal* hi, CompVal* out) {
    int max_steps = (int)(g->size * sqrtf((float)hi->w * hi->w + (float)hi->h * hi->h));
    if (!cv_alloc_like(g->x, out, CV_COLOR, hi)) return false;
    if (max_steps == 0) {
        memcpy(cv_data(out), cv_data(hi), sizeof(float) * (size_t)hi->w * hi->h * 4);
        return true;
    }
    SunJob j = { hi, out, g->sun[0], g->sun[1], max_steps, 0.0f };
    comp_parallel_rows(hi->h, sun_rows, &j);
    return true;
}

// --- Mix -------------------------------------------------------------------------------------------------------------------

typedef struct MixJob {
    const CompVal *in, *glare;
    CompVal *image, *glare_out;
    float sat, tint[3];
} MixJob;

static void mix_rows(void* arg, int y0, int y1) {
    MixJob* j = arg;
    int w = j->in->w, h = j->in->h;
    for (int y = y0; y < y1; y++)
        for (int x = 0; x < w; x++) {
            float u = ((float)x + 0.5f) / (float)w, v = ((float)y + 0.5f) / (float)h;
            float g[4], hsv[3], rgb[3], c[4];
            cv_sample_bilinear_extended(j->glare, u, v, g);
            comp_rgb_to_hsv(g, hsv);
            hsv[1] = glare_clampf(hsv[1] * j->sat, 0.0f, 1.0f);
            comp_hsv_to_rgb(hsv, rgb);
            size_t p = ((size_t)y * w + x) * 4;
            if (j->image) {
                cv_load_zero(j->in, x, y, c);
                float* o = cv_data(j->image) + p;
                for (int k = 0; k < 3; k++) o[k] = fmaxf(0.0f, c[k]) + rgb[k] * j->tint[k];
                o[3] = fmaxf(0.0f, c[3]);
            }
            if (j->glare_out) {
                float* o = cv_data(j->glare_out) + p;
                for (int k = 0; k < 3; k++) o[k] = rgb[k] * j->tint[k];
                o[3] = 1.0f;
            }
        }
}

static void upsample_rows(void* arg, int y0, int y1) {
    MixJob* j = arg; // glare -> glare_out (bilinear), the Highlights output
    int w = j->glare_out->w, h = j->glare_out->h;
    for (int y = y0; y < y1; y++)
        for (int x = 0; x < w; x++)
            cv_sample_bilinear_extended(j->glare, ((float)x + 0.5f) / (float)w, ((float)y + 0.5f) / (float)h,
                                        cv_data(j->glare_out) + ((size_t)y * w + x) * 4);
}

bool comp_exec_glare(CompCtx* x, const Node* n, CompVal* in, CompVal* out) {
    CompVal img;
    if (!cv_realize_rotation_scale(x, &in[0], &img)) return false;
    if (!img.image) {
        out[0] = img;
        return true;
    }
    Glare g;
    memset(&g, 0, sizeof g);
    g.x = x, g.n = n;
    g.type = cmp_menu(n, 1);
    g.quality = cmp_menu(n, 2);
    if (g.quality < 0 || g.quality > 2) g.quality = 1;
    g.threshold = fmaxf(0.0f, n->in[3][0]);
    g.smoothness = fmaxf(0.0f, n->in[4][0]);
    g.clamp = cmp_bool(n, 5);
    g.max_bright = g.clamp ? g.threshold + fmaxf(0.0f, n->in[6][0]) : FLT_MAX;
    g.strength = fmaxf(0.0f, n->in[7][0]);
    g.saturation = fmaxf(0.0f, n->in[8][0]);
    for (int k = 0; k < 3; k++) g.tint[k] = n->in[9][k];
    g.size = glare_clampf(n->in[10][0], 0.0f, 1.0f);
    g.streaks = (int)glare_clampf((float)lrintf(n->in[11][0]), 1, 16);
    g.streaks_angle = n->in[12][0];
    g.iterations = (int)glare_clampf((float)lrintf(n->in[13][0]), 2, 5);
    g.fade = glare_clampf(n->in[14][0], 0.75f, 1.0f);
    g.color_mod = glare_clampf(n->in[15][0], 0.0f, 1.0f);
    g.diagonal = cmp_bool(n, 16);
    g.sun[0] = n->in[17][0], g.sun[1] = n->in[17][1];
    int qf = 1 << g.quality;
    CompVal hi;
    bool ok = cv_alloc(x, &hi, CV_COLOR, (img.w + qf - 1) / qf, (img.h + qf - 1) / qf, NULL);
    if (ok) {
        HiJob hj = { &g, &img, &hi };
        comp_parallel_rows(hi.h, highlights_rows, &hj);
    }
    CompVal glare = { 0 };
    if (ok) {
        switch (g.type) {
        case CMP_GLARE_SIMPLE_STAR: ok = glare_simple_star(&g, &hi, &glare); break;
        case CMP_GLARE_FOG_GLOW: ok = glare_fog(&g, &hi, &glare); break;
        case CMP_GLARE_STREAKS: ok = glare_streaks(&g, &hi, &glare); break;
        case CMP_GLARE_GHOST: ok = glare_ghosts(&g, &hi, &glare); break;
        case CMP_GLARE_BLOOM: ok = glare_bloom(&g, &hi, &glare); break;
        case CMP_GLARE_SUN_BEAMS: ok = glare_sun_beams(&g, &hi, &glare); break;
        default: ok = glare_simple_star(&g, &hi, &glare); break;
        }
    }
    float norm = g.type == CMP_GLARE_BLOOM ? (float)(bloom_chain_length(&g, hi.w, hi.h) > 1 ? bloom_chain_length(&g, hi.w, hi.h) : 1) : 1.0f;
    MixJob mj;
    memset(&mj, 0, sizeof mj);
    if (ok) {
        mj.in = &img, mj.glare = &glare, mj.sat = g.saturation;
        for (int k = 0; k < 3; k++) mj.tint[k] = g.tint[k] * g.strength / norm;
        ok = cv_alloc_like(x, &out[0], CV_COLOR, &img) && cv_alloc_like(x, &out[1], CV_COLOR, &img);
        mj.image = &out[0], mj.glare_out = &out[1];
        if (ok) comp_parallel_rows(img.h, mix_rows, &mj);
    }
    if (ok) { // the highlights at the input's size
        if (hi.w == img.w && hi.h == img.h) {
            out[2] = hi;
            hi.buf = NULL;
        } else {
            ok = cv_alloc_like(x, &out[2], CV_COLOR, &img);
            MixJob uj = { 0 };
            uj.glare = &hi, uj.glare_out = &out[2];
            if (ok) comp_parallel_rows(img.h, upsample_rows, &uj);
        }
    }
    cv_release(&glare);
    if (hi.buf) cv_release(&hi);
    cv_release(&img);
    return ok;
}

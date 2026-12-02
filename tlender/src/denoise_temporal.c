// Temporal denoise of the path tracers' animations (denoise_temporal.h).
#include "denoise_temporal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"

void tden_reset(TemporalDenoise* t) {
    if (t) t->valid = false;
}

void tden_free(TemporalDenoise* t) {
    if (!t) return;
    free(t->hist);
    free(t->albedo);
    free(t->normal);
    free(t->count);
    free(t->input);
    memset(t, 0, sizeof *t);
}

static bool tden_size(TemporalDenoise* t, int w, int h) {
    if (t->w == w && t->h == h && t->hist) return true;
    tden_free(t);
    size_t n = (size_t)w * h;
    t->hist = malloc(n * 12);
    t->albedo = malloc(n * 12);
    t->normal = malloc(n * 12);
    t->count = malloc(n * 4);
    t->input = malloc(n * 12);
    if (!t->hist || !t->albedo || !t->normal || !t->count || !t->input) {
        tden_free(t);
        return false;
    }
    t->w = w, t->h = h;
    t->valid = false;
    return true;
}

// The clip box lives in a compressed space (x / (1 + x)): a firefly doesn't open it for its neighbors
static inline float squash(float x) { return x > 0.0f ? x / (1.0f + x) : 0.0f; }
static inline float unsquash(float y) { return y < 0.999f ? y / (1.0f - y) : 999.0f; }

typedef struct TdenJob {
    const TemporalDenoise* t;
    const float *color, *albedo, *normal, *vec;
    float *out, *count;
    int w, h;
    bool post;    // the denoised frame (a tight box: its 3x3 range and a margin) instead of the noisy one (2 sigma)
    float margin, margin_rel, speed_px, reject; // TDEN_MARGIN, TDEN_MARGIN_REL, TDEN_SPEED (TLENDER_TDEN_* to measure others)
    long* reused; // per row
} TdenJob;

// The same surface in the last frame: the guides agree (a sky pixel has no normal: both empty)
static bool same_surface(const float* a0, const float* n0, const float* a1, const float* n1) {
    float l0 = n0[0] * n0[0] + n0[1] * n0[1] + n0[2] * n0[2], l1 = n1[0] * n1[0] + n1[1] * n1[1] + n1[2] * n1[2];
    if (l0 < 1e-6f || l1 < 1e-6f) return l0 < 1e-6f && l1 < 1e-6f;
    float d = (n0[0] * n1[0] + n0[1] * n1[1] + n0[2] * n1[2]) / sqrtf(l0 * l1);
    if (d < 0.9f) return false;
    for (int c = 0; c < 3; c++) {
        float m = fmaxf(a0[c], a1[c]);
        if (fabsf(a0[c] - a1[c]) > 0.06f + 0.25f * m) return false;
    }
    return true;
}

static void tden_row(void* arg, int y) {
    TdenJob* j = arg;
    const TemporalDenoise* t = j->t;
    int w = j->w, h = j->h;
    long reused = 0;
    for (int x = 0; x < w; x++) {
        size_t p = (size_t)y * w + x;
        const float* c = j->color + p * 3;
        float* o = j->out + p * 3;
        o[0] = c[0], o[1] = c[1], o[2] = c[2];
        j->count[p] = 1.0f;
        if (!t->valid) continue;
        // where this pixel's surface was in the last frame (pixel centers; the pass has y up, the image rows go down)
        float px = (float)x + 0.5f + (j->vec ? j->vec[p * 4] : 0.0f), py = (float)y + 0.5f - (j->vec ? j->vec[p * 4 + 1] : 0.0f);
        if (!(px >= 0.0f && py >= 0.0f && px <= (float)w && py <= (float)h)) continue;
        float fx = px - 0.5f, fy = py - 0.5f;
        int x0 = (int)floorf(fx), y0 = (int)floorf(fy);
        float ax = fx - (float)x0, ay = fy - (float)y0;
        float hc[3] = { 0, 0, 0 }, hi_[3] = { 0, 0, 0 }, hn = 0.0f, ws = 0.0f;
        for (int k = 0; k < 4; k++) {
            int qx = x0 + (k & 1), qy = y0 + (k >> 1);
            if (qx < 0 || qy < 0 || qx >= w || qy >= h) continue;
            float wt = ((k & 1) ? ax : 1.0f - ax) * ((k >> 1) ? ay : 1.0f - ay);
            if (wt <= 0.0f) continue;
            size_t q = (size_t)qy * w + qx;
            if (!same_surface(j->albedo + p * 3, j->normal + p * 3, t->albedo + q * 3, t->normal + q * 3)) continue;
            for (int ch = 0; ch < 3; ch++) hc[ch] += wt * t->hist[q * 3 + ch], hi_[ch] += wt * t->input[q * 3 + ch];
            hn += wt * t->count[q];
            ws += wt;
        }
        if (ws < 0.5f) continue; // mostly another surface: a disocclusion
        // the box of this frame's neighborhood (3x3, the same surface), in the compressed space: the noisy colors' mean
        // and 2 sigma, or (post) the denoised colors' range and a margin (what blinks passes, a moved shadow doesn't)
        float m1[3] = { 0, 0, 0 }, m2[3] = { 0, 0, 0 }, mn[3] = { 1e9f, 1e9f, 1e9f }, mx[3] = { -1e9f, -1e9f, -1e9f };
        int n = 0;
        for (int dy = -1; dy <= 1; dy++)
            for (int dx = -1; dx <= 1; dx++) {
                int qx = x + dx, qy = y + dy;
                if (qx < 0 || qy < 0 || qx >= w || qy >= h) continue;
                size_t q = (size_t)qy * w + qx;
                if (q != p && !same_surface(j->albedo + p * 3, j->normal + p * 3, j->albedo + q * 3, j->normal + q * 3)) continue;
                for (int ch = 0; ch < 3; ch++) {
                    float v = squash(j->color[q * 3 + ch]);
                    m1[ch] += v, m2[ch] += v * v;
                    mn[ch] = fminf(mn[ch], v), mx[ch] = fmaxf(mx[ch], v);
                }
                n++;
            }
        float nf = hn / ws;
        float a = 1.0f / fminf(nf + 1.0f, (float)TDEN_FRAMES);
        // what moves takes little history: its surface carries the history, but the light on it stays where the lights are
        // (a sphere walking under a lamp: the highlight lags behind); from TDEN_SPEED pixels a frame, none
        float speed = j->vec ? sqrtf(j->vec[p * 4] * j->vec[p * 4] + j->vec[p * 4 + 1] * j->vec[p * 4 + 1]) : 0.0f;
        if (speed > 0.25f && j->speed_px > 0.0f) a = fmaxf(a, fminf(1.0f, speed / j->speed_px));
        // post: the denoised image itself changed there by more than the blinking (a shadow that moved, a light): no history
        if (j->post && j->reject > 0.0f) {
            float d = 0.0f;
            for (int ch = 0; ch < 3; ch++) d = fmaxf(d, fabsf(squash(hi_[ch] / ws) - squash(c[ch])));
            if (d > 0.5f * j->reject) a = fmaxf(a, fminf(1.0f, (d - 0.5f * j->reject) / (0.5f * j->reject)));
        }
        if (a >= 1.0f) continue;
        for (int ch = 0; ch < 3; ch++) {
            float lo, hi;
            if (j->post) {
                float mid = 0.5f * (mn[ch] + mx[ch]), margin = j->margin + j->margin_rel * mid;
                lo = mn[ch] - margin, hi = mx[ch] + margin;
            } else {
                float mean = m1[ch] / (float)n, sd = sqrtf(fmaxf(m2[ch] / (float)n - mean * mean, 0.0f));
                lo = mean - 2.0f * sd - 0.01f, hi = mean + 2.0f * sd + 0.01f;
            }
            float hv = squash(hc[ch] / ws);
            hv = hv < lo ? lo : hv > hi ? hi : hv;
            o[ch] = unsquash(hv) * (1.0f - a) + c[ch] * a;
        }
        j->count[p] = fminf(nf + 1.0f, (float)TDEN_FRAMES);
        reused++;
    }
    j->reused[y] = reused;
}

static long tden_run(TemporalDenoise* t, const float* color, const float* albedo, const float* normal, const float* vec4,
                     int w, int h, float* out, bool post) {
    size_t n = (size_t)w * h;
    bool had = t->valid && t->w == w && t->h == h;
    long* rows = calloc((size_t)(h > 0 ? h : 1), sizeof *rows);
    float* count = malloc(n * 4);
    if (!rows || !count || !albedo || !normal || !tden_size(t, w, h)) {
        free(rows);
        free(count);
        memcpy(out, color, n * 12);
        if (t) t->valid = false;
        return -1;
    }
    t->valid = had;
    TdenJob j = { t, color, albedo, normal, vec4, out, count, w, h, post, TDEN_MARGIN, TDEN_MARGIN_REL, TDEN_SPEED, TDEN_REJECT, rows };
    if (getenv("TLENDER_TDEN_MARGIN")) j.margin = (float)atof(getenv("TLENDER_TDEN_MARGIN"));
    if (getenv("TLENDER_TDEN_MARGIN_REL")) j.margin_rel = (float)atof(getenv("TLENDER_TDEN_MARGIN_REL"));
    if (getenv("TLENDER_TDEN_REJECT")) j.reject = (float)atof(getenv("TLENDER_TDEN_REJECT")); // 0: off
    if (getenv("TLENDER_TDEN_SPEED")) j.speed_px = (float)atof(getenv("TLENDER_TDEN_SPEED")); // 0: no limit
    tl_parallel_for(h, tden_row, &j);
    long reused = 0;
    for (int y = 0; y < h; y++) reused += rows[y];
    // this frame is the history now
    memcpy(t->hist, out, n * 12);
    memcpy(t->albedo, albedo, n * 12);
    memcpy(t->normal, normal, n * 12);
    memcpy(t->count, count, n * 4);
    memcpy(t->input, color, n * 12);
    t->valid = true;
    free(rows);
    free(count);
    return reused;
}

long tden_accumulate(TemporalDenoise* t, const float* color, const float* albedo, const float* normal, const float* vec4,
                     int w, int h, float* out) {
    return tden_run(t, color, albedo, normal, vec4, w, h, out, false);
}

long tden_stabilize(TemporalDenoise* t, const float* denoised, const float* albedo, const float* normal, const float* vec4,
                    int w, int h, float* out) {
    return tden_run(t, denoised, albedo, normal, vec4, w, h, out, true);
}

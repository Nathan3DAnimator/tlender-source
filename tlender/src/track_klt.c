// The 2D trackers: pyramidal Lucas-Kanade of a homography family, brute force prepass, NCC check (tracking.h).
#include <float.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"
#include "tasks.h"
#include "tracking.h"

#define TK_LEVELS 6
#define TK_MAX_PARAMS 8

float track_sample(const float* img, int w, int h, float x, float y) {
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x > (float)(w - 1)) x = (float)(w - 1);
    if (y > (float)(h - 1)) y = (float)(h - 1);
    int x0 = (int)x, y0 = (int)y;
    int x1 = x0 + 1 < w ? x0 + 1 : x0, y1 = y0 + 1 < h ? y0 + 1 : y0;
    float fx = x - (float)x0, fy = y - (float)y0;
    const float* r0 = img + (size_t)y0 * w;
    const float* r1 = img + (size_t)y1 * w;
    float a = r0[x0] + (r0[x1] - r0[x0]) * fx;
    float b = r1[x0] + (r1[x1] - r1[x0]) * fx;
    return a + (b - a) * fy;
}

int track_gray_first(const ClipGray* g) {
    int L = 0;
    while (L + 1 < g->levels && !g->px[L]) L++;
    return L;
}

// --- A run's frames: the reduced gray proxy, each frame decoded once ------------------------------------------------

#define TF_PYRS 16

typedef struct TfPyr {
    ClipGray g;
    int pins;
    uint64_t used;
    bool valid;
} TfPyr;

struct TrackFrames {
    MovieClip* c;
    int first;          // the proxy's pyramid level
    int levels;         // pyramid levels (the clip cache's rule: halving down to 24 pixels, at most 8)
    int lw[8], lh[8];   // level sizes
    int frames;
    float** base;       // per clip frame (index frame - 1): the proxy level (float: 16 bit changed the matches); NULL
                        // until decoded
    uint64_t* base_used;
    size_t base_bytes, bytes, budget;
    int decoded;
    TfPyr pyr[TF_PYRS];
    uint64_t use;
    volatile int32_t lock;
};

typedef struct TfRows {
    const uint8_t* rgba;
    const float* src;
    float* dst;
    int sw, sh, dw, dh;
} TfRows;

static void tf_luma_rows(void* arg, int y) {
    TfRows* j = arg;
    const uint8_t* p = j->rgba + (size_t)y * j->sw * 4;
    float* d = j->dst + (size_t)y * j->sw;
    for (int x = 0; x < j->sw; x++, p += 4) d[x] = (0.2126f * p[0] + 0.7152f * p[1] + 0.0722f * p[2]) * (1.0f / 255.0f);
}

// The clip cache's 2x2 box (movieclip_cache.c), so the proxy is that pyramid's level exactly.
static void tf_half_rows(void* arg, int y) {
    TfRows* j = arg;
    int y0 = y * 2, y1 = y0 + 1 < j->sh ? y0 + 1 : y0;
    const float* r0 = j->src + (size_t)y0 * j->sw;
    const float* r1 = j->src + (size_t)y1 * j->sw;
    float* d = j->dst + (size_t)y * j->dw;
    for (int x = 0; x < j->dw; x++) {
        int x0 = x * 2, x1 = x0 + 1 < j->sw ? x0 + 1 : x0;
        d[x] = 0.25f * (r0[x0] + r0[x1] + r1[x0] + r1[x1]);
    }
}

TrackFrames* track_frames_new(MovieClip* c, int max_side) {
    if (!c || c->width <= 0 || c->height <= 0 || c->frames <= 0) return NULL;
    TrackFrames* fr = calloc(1, sizeof *fr);
    if (!fr) return NULL;
    fr->c = c;
    fr->frames = c->frames;
    fr->base = calloc((size_t)c->frames, sizeof *fr->base);
    fr->base_used = calloc((size_t)c->frames, sizeof *fr->base_used);
    if (!fr->base || !fr->base_used) {
        track_frames_free(fr);
        return NULL;
    }
    fr->lw[0] = c->width, fr->lh[0] = c->height, fr->levels = 1;
    while (fr->levels < 8) {
        int L = fr->levels, pw = fr->lw[L - 1], ph = fr->lh[L - 1];
        if (pw < 24 || ph < 24) break;
        fr->lw[L] = (pw + 1) / 2, fr->lh[L] = (ph + 1) / 2;
        fr->levels++;
    }
    if (max_side < 64) max_side = 64;
    // keep 3 levels above the proxy (the trackers' coarse search)
    while (fr->first + 3 < fr->levels && (fr->lw[fr->first] > max_side || fr->lh[fr->first] > max_side)) fr->first++;
    // memory: half of what is free (a 4K clip of 411 frames at 1920 holds 3.4 GB), within limits per platform
    double free_gb = tl_free_memory_gb();
#ifdef __ANDROID__
    double lo_gb = 0.25, hi_gb = 1.5, part = 0.35;
#else
    double lo_gb = 0.5, hi_gb = 12.0, part = 0.5;
#endif
    double gb = free_gb > 0 ? free_gb * part : 2.0;
    if (gb < lo_gb) gb = lo_gb;
    if (gb > hi_gb) gb = hi_gb;
    fr->budget = (size_t)(gb * 1073741824.0);
    fr->base_bytes = sizeof(float) * (size_t)fr->lw[fr->first] * fr->lh[fr->first];
    return fr;
}

void track_frames_free(TrackFrames* fr) {
    if (!fr) return;
    for (int i = 0; fr->base && i < fr->frames; i++) free(fr->base[i]);
    free(fr->base);
    free(fr->base_used);
    for (int k = 0; k < TF_PYRS; k++)
        for (int L = 0; L < 8; L++) free(fr->pyr[k].g.px[L]);
    free(fr);
}

int track_frames_level(const TrackFrames* fr) { return fr ? fr->first : 0; }
void track_frames_set_budget(TrackFrames* fr, size_t bytes) {
    if (fr && bytes) fr->budget = bytes;
}
int track_frames_decoded(const TrackFrames* fr) { return fr ? fr->decoded : 0; }

static void tf_lock(TrackFrames* fr) {
    int n = 0;
    while (!tl_atomic_cas(&fr->lock, 0, 1)) {
        if (++n < 64) tl_cpu_relax();
        else tl_yield();
    }
}

// Decodes a frame into its proxy level (NULL when unreadable).
static float* tf_make_base(TrackFrames* fr, int frame) {
    int w = 0, h = 0;
    uint8_t* px = clip_frame_rgba(fr->c, frame, &w, &h);
    if (!px) return NULL;
    if (w != fr->lw[0] || h != fr->lh[0]) {
        free(px);
        return NULL;
    }
    float* a = malloc(sizeof(float) * (size_t)w * h);
    if (!a) {
        free(px);
        return NULL;
    }
    TfRows j = { .rgba = px, .sw = w, .sh = h, .dst = a };
    tl_parallel_for(h, tf_luma_rows, &j);
    free(px);
    for (int L = 1; L <= fr->first; L++) {
        int sw = fr->lw[L - 1], sh = fr->lh[L - 1], dw = fr->lw[L], dh = fr->lh[L];
        float* b = malloc(sizeof(float) * (size_t)dw * dh);
        if (!b) {
            free(a);
            return NULL;
        }
        TfRows k = { .src = a, .dst = b, .sw = sw, .sh = sh, .dw = dw, .dh = dh };
        tl_parallel_for(dh, tf_half_rows, &k);
        free(a);
        a = b;
    }
    return a;
}

// Drops the least recently used proxies above the budget (never `keep`).
static void tf_budget(TrackFrames* fr, int keep) {
    while (fr->bytes > fr->budget) {
        int best = -1;
        for (int i = 0; i < fr->frames; i++)
            if (fr->base[i] && i != keep && (best < 0 || fr->base_used[i] < fr->base_used[best])) best = i;
        if (best < 0) return;
        free(fr->base[best]); // a pyramid made from it stays valid
        fr->base[best] = NULL;
        fr->bytes -= fr->base_bytes;
    }
}

const ClipGray* track_frames_acquire(TrackFrames* fr, int frame) {
    if (!fr) return NULL;
    if (frame < 1) frame = 1;
    if (frame > fr->frames) frame = fr->frames;
    tf_lock(fr);
    fr->use++;
    for (int k = 0; k < TF_PYRS; k++) {
        TfPyr* p = &fr->pyr[k];
        if (p->valid && p->g.frame == frame) {
            p->pins++;
            p->used = fr->use;
            fr->base_used[frame - 1] = fr->use;
            tl_atomic_store(&fr->lock, 0);
            return &p->g;
        }
    }
    int i = frame - 1;
    if (!fr->base[i]) {
        fr->base[i] = tf_make_base(fr, frame);
        if (!fr->base[i]) {
            tl_atomic_store(&fr->lock, 0);
            return NULL;
        }
        fr->bytes += fr->base_bytes;
        fr->decoded++;
        tf_budget(fr, i);
    }
    fr->base_used[i] = fr->use;
    TfPyr* p = NULL;
    for (int k = 0; k < TF_PYRS; k++) {
        TfPyr* q = &fr->pyr[k];
        if (q->pins == 0 && (!p || !q->valid || (p->valid && q->used < p->used))) p = q;
        if (p && !p->valid) break;
    }
    if (!p) {
        tl_atomic_store(&fr->lock, 0);
        return NULL;
    }
    ClipGray* g = &p->g;
    g->levels = fr->levels;
    g->frame = frame;
    bool ok = true;
    for (int L = 0; L < fr->levels; L++) {
        g->w[L] = fr->lw[L], g->h[L] = fr->lh[L];
        if (L < fr->first) continue;
        if (!g->px[L]) g->px[L] = malloc(sizeof(float) * (size_t)fr->lw[L] * fr->lh[L]);
        if (!g->px[L]) {
            ok = false;
            break;
        }
        if (L == fr->first) {
            memcpy(g->px[L], fr->base[i], fr->base_bytes);
        } else {
            TfRows q = { .src = g->px[L - 1], .dst = g->px[L], .sw = fr->lw[L - 1], .sh = fr->lh[L - 1],
                         .dw = fr->lw[L], .dh = fr->lh[L] };
            tl_parallel_for(q.dh, tf_half_rows, &q);
        }
    }
    p->valid = ok;
    if (!ok) {
        tl_atomic_store(&fr->lock, 0);
        return NULL;
    }
    p->pins = 1;
    p->used = fr->use;
    tl_atomic_store(&fr->lock, 0);
    return g;
}

void track_frames_release(TrackFrames* fr, const ClipGray* g) {
    if (!fr || !g) return;
    tf_lock(fr);
    for (int k = 0; k < TF_PYRS; k++)
        if (&fr->pyr[k].g == g && fr->pyr[k].pins > 0) fr->pyr[k].pins--;
    tl_atomic_store(&fr->lock, 0);
}

static const ClipGray* src_acquire(MovieClip* c, TrackFrames* fr, int frame) {
    return fr ? track_frames_acquire(fr, frame) : clip_gray_acquire(c, frame);
}
static void src_release(MovieClip* c, TrackFrames* fr, const ClipGray* g) {
    if (fr) track_frames_release(fr, g);
    else clip_gray_release(c, g);
}

// --- Homographies (row-major 3x3, double) ----------------------------------------------------------------------------

static void h_apply(const double* H, double u, double v, double* x, double* y) {
    double z = H[6] * u + H[7] * v + H[8];
    if (fabs(z) < 1e-12) z = 1e-12;
    *x = (H[0] * u + H[1] * v + H[2]) / z;
    *y = (H[3] * u + H[4] * v + H[5]) / z;
}

static void h_mul(const double* a, const double* b, double* r) {
    double t[9];
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) t[i * 3 + j] = a[i * 3] * b[j] + a[i * 3 + 1] * b[3 + j] + a[i * 3 + 2] * b[6 + j];
    memcpy(r, t, sizeof t);
}

static void h_normalize(double* H) {
    double s = H[8];
    if (fabs(s) < 1e-15) return;
    for (int i = 0; i < 9; i++) H[i] /= s;
}

// Solves A x = b (n x n, row-major, destroyed) by Gaussian elimination with partial pivoting. False when singular.
static bool solve_dense(double* A, double* b, int n) {
    for (int c = 0; c < n; c++) {
        int p = c;
        for (int r = c + 1; r < n; r++)
            if (fabs(A[r * n + c]) > fabs(A[p * n + c])) p = r;
        if (fabs(A[p * n + c]) < 1e-14) return false;
        if (p != c) {
            for (int k = 0; k < n; k++) {
                double t = A[c * n + k];
                A[c * n + k] = A[p * n + k];
                A[p * n + k] = t;
            }
            double t = b[c];
            b[c] = b[p];
            b[p] = t;
        }
        for (int r = c + 1; r < n; r++) {
            double f = A[r * n + c] / A[c * n + c];
            if (f == 0) continue;
            for (int k = c; k < n; k++) A[r * n + k] -= f * A[c * n + k];
            b[r] -= f * b[c];
        }
    }
    for (int r = n - 1; r >= 0; r--) {
        double s = b[r];
        for (int k = r + 1; k < n; k++) s -= A[r * n + k] * b[k];
        b[r] = s / A[r * n + r];
    }
    return true;
}

// Homography mapping 4 source points to 4 destination points.
static bool h_from_points(const double* src, const double* dst, double* H) {
    double A[64], b[8];
    for (int i = 0; i < 4; i++) {
        double u = src[i * 2], v = src[i * 2 + 1], x = dst[i * 2], y = dst[i * 2 + 1];
        double* r0 = A + (i * 2) * 8;
        double* r1 = A + (i * 2 + 1) * 8;
        r0[0] = u, r0[1] = v, r0[2] = 1, r0[3] = 0, r0[4] = 0, r0[5] = 0, r0[6] = -u * x, r0[7] = -v * x;
        r1[0] = 0, r1[1] = 0, r1[2] = 0, r1[3] = u, r1[4] = v, r1[5] = 1, r1[6] = -u * y, r1[7] = -v * y;
        b[i * 2] = x, b[i * 2 + 1] = y;
    }
    if (!solve_dense(A, b, 8)) return false;
    for (int i = 0; i < 8; i++) H[i] = b[i];
    H[8] = 1;
    return true;
}

// --- Track state ----------------------------------------------------------------------------------------------------

typedef struct Template {
    int n;
    int cap;     // allocated samples (the previous frame's patterns, reused)
    float* uv;   // 2 per sample, template coordinates (pixels around the center)
    float* val;  // the keyframe's values
} Template;

typedef struct TrackState {
    int index;
    bool active;
    double hp;           // the template square's half size (pixels)
    double H[9];         // template -> current frame (level 0 pixels)
    double Hprev[9];
    bool has_prev;
    int kf_frame;
    Template tpl[TK_LEVELS];
    int levels;
    int model;
    float search_half;   // pixels
    float min_corr;
    bool prepass, rekey;
    // results of the step
    bool ok;
    float corr;
    double Hout[9];
    bool rekey_now;
} TrackState;

static int model_params(int model) {
    switch (model) {
    case TRACK_MOTION_LOC: return 2;
    case TRACK_MOTION_LOC_SCALE:
    case TRACK_MOTION_LOC_ROT: return 3;
    case TRACK_MOTION_LOC_ROT_SCALE: return 4;
    case TRACK_MOTION_AFFINE: return 6;
    default: return 8;
    }
}

// The update homography of a model's parameters (exact for rotations).
static void delta_h(int model, const double* d, double* D) {
    memset(D, 0, sizeof(double) * 9);
    D[0] = D[4] = D[8] = 1;
    D[2] = d[0], D[5] = d[1];
    switch (model) {
    case TRACK_MOTION_LOC_SCALE: D[0] = D[4] = 1 + d[2]; break;
    case TRACK_MOTION_LOC_ROT: D[0] = D[4] = cos(d[2]), D[1] = -sin(d[2]), D[3] = sin(d[2]); break;
    case TRACK_MOTION_LOC_ROT_SCALE: {
        double s = 1 + d[2];
        D[0] = D[4] = s * cos(d[3]), D[1] = -s * sin(d[3]), D[3] = s * sin(d[3]);
        break;
    }
    case TRACK_MOTION_AFFINE: D[0] = 1 + d[2], D[1] = d[3], D[3] = d[4], D[4] = 1 + d[5]; break;
    case TRACK_MOTION_PERSPECTIVE:
        D[0] = 1 + d[2], D[1] = d[3], D[3] = d[4], D[4] = 1 + d[5], D[6] = d[6], D[7] = d[7];
        break;
    default: break;
    }
}

// d(Delta x)/d(params) at the template point (u, v): out[k] = (du, dv) of parameter k.
static void delta_jac(int model, double u, double v, double out[][2]) {
    out[0][0] = 1, out[0][1] = 0;
    out[1][0] = 0, out[1][1] = 1;
    switch (model) {
    case TRACK_MOTION_LOC_SCALE: out[2][0] = u, out[2][1] = v; break;
    case TRACK_MOTION_LOC_ROT: out[2][0] = -v, out[2][1] = u; break;
    case TRACK_MOTION_LOC_ROT_SCALE: out[2][0] = u, out[2][1] = v, out[3][0] = -v, out[3][1] = u; break;
    case TRACK_MOTION_AFFINE:
        out[2][0] = u, out[2][1] = 0, out[3][0] = v, out[3][1] = 0;
        out[4][0] = 0, out[4][1] = u, out[5][0] = 0, out[5][1] = v;
        break;
    case TRACK_MOTION_PERSPECTIVE:
        out[2][0] = u, out[2][1] = 0, out[3][0] = v, out[3][1] = 0;
        out[4][0] = 0, out[4][1] = u, out[5][0] = 0, out[5][1] = v;
        out[6][0] = -u * u, out[6][1] = -u * v;
        out[7][0] = -u * v, out[7][1] = -v * v;
        break;
    default: break;
    }
}

static void tpl_free(TrackState* s) {
    for (int l = 0; l < TK_LEVELS; l++) {
        free(s->tpl[l].uv);
        free(s->tpl[l].val);
        s->tpl[l].uv = s->tpl[l].val = NULL;
        s->tpl[l].n = 0;
    }
}

// Samples the template of a frame through H at every pyramid level used.
static bool tpl_extract(TrackState* s, const ClipGray* g, const double* H) {
    tpl_free(s);
    double hp = s->hp;
    for (int L = 0; L < s->levels && L < g->levels; L++) {
        if (!g->px[L]) continue; // below a proxy
        double scale = (double)(1 << L);
        double step = scale;
        if (2 * hp / step < 6) step = 2 * hp / 6; // at least 7x7 samples at the coarse levels
        if (step < 1) step = 1;
        int side = (int)floor(2 * hp / step) + 1;
        if (side > 64) side = 64;
        double st = side > 1 ? 2 * hp / (side - 1) : 0;
        int n = side * side;
        Template* t = &s->tpl[L];
        t->uv = malloc(sizeof(float) * 2 * (size_t)n);
        t->val = malloc(sizeof(float) * (size_t)n);
        if (!t->uv || !t->val) return false;
        t->n = n;
        for (int j = 0; j < side; j++)
            for (int i = 0; i < side; i++) {
                int k = j * side + i;
                double u = -hp + i * st, v = -hp + j * st;
                double x, y;
                h_apply(H, u, v, &x, &y);
                t->uv[k * 2] = (float)u, t->uv[k * 2 + 1] = (float)v;
                t->val[k] = track_sample(g->px[L], g->w[L], g->h[L], (float)(x / scale - 0.5), (float)(y / scale - 0.5));
            }
    }
    return true;
}

static void mean_std(const float* v, int n, double* m, double* sd) {
    double s = 0, s2 = 0;
    for (int i = 0; i < n; i++) s += v[i], s2 += (double)v[i] * v[i];
    *m = s / n;
    double var = s2 / n - *m * *m;
    *sd = var > 1e-12 ? sqrt(var) : 1e-6;
}

// NCC between the template of level L and the frame through H.
static float ncc_at(const Template* t, const ClipGray* g, int L, const double* H, float* buf) {
    double scale = (double)(1 << L);
    for (int k = 0; k < t->n; k++) {
        double x, y;
        h_apply(H, t->uv[k * 2], t->uv[k * 2 + 1], &x, &y);
        buf[k] = track_sample(g->px[L], g->w[L], g->h[L], (float)(x / scale - 0.5), (float)(y / scale - 0.5));
    }
    double ma, sa, mb, sb;
    mean_std(t->val, t->n, &ma, &sa);
    mean_std(buf, t->n, &mb, &sb);
    double c = 0;
    for (int k = 0; k < t->n; k++) c += (t->val[k] - ma) * (buf[k] - mb);
    return (float)(c / (t->n * sa * sb));
}

// Normalized SSD cost and (optionally) the Gauss-Newton system of a model at level L.
static double lk_system(const Template* t, const ClipGray* g, int L, const double* H, int model, double* JtJ,
                        double* Jtr, float* buf) {
    int np = model_params(model);
    double scale = (double)(1 << L);
    int w = g->w[L], h = g->h[L];
    const float* img = g->px[L];
    double tm, ts;
    mean_std(t->val, t->n, &tm, &ts);
    // warped values first (their mean / std normalize the residuals)
    for (int k = 0; k < t->n; k++) {
        double x, y;
        h_apply(H, t->uv[k * 2], t->uv[k * 2 + 1], &x, &y);
        buf[k] = track_sample(img, w, h, (float)(x / scale - 0.5), (float)(y / scale - 0.5));
    }
    double im, is;
    mean_std(buf, t->n, &im, &is);
    double cost = 0;
    if (JtJ) {
        memset(JtJ, 0, sizeof(double) * np * np);
        memset(Jtr, 0, sizeof(double) * np);
    }
    for (int k = 0; k < t->n; k++) {
        double r = (buf[k] - im) / is - (t->val[k] - tm) / ts;
        cost += r * r;
        if (!JtJ) continue;
        double u = t->uv[k * 2], v = t->uv[k * 2 + 1];
        double a = H[0] * u + H[1] * v + H[2], b = H[3] * u + H[4] * v + H[5], z = H[6] * u + H[7] * v + H[8];
        if (fabs(z) < 1e-12) continue;
        double x = a / z, y = b / z;
        float sx = (float)(x / scale - 0.5), sy = (float)(y / scale - 0.5);
        double gx = 0.5 * (track_sample(img, w, h, sx + 1, sy) - track_sample(img, w, h, sx - 1, sy)) / scale;
        double gy = 0.5 * (track_sample(img, w, h, sx, sy + 1) - track_sample(img, w, h, sx, sy - 1)) / scale;
        gx /= is, gy /= is;
        // d(x, y) / d(u, v) of H
        double z2 = z * z;
        double dxu = (H[0] * z - a * H[6]) / z2, dyu = (H[3] * z - b * H[6]) / z2;
        double dxv = (H[1] * z - a * H[7]) / z2, dyv = (H[4] * z - b * H[7]) / z2;
        double dd[TK_MAX_PARAMS][2];
        delta_jac(model, u, v, dd);
        double J[TK_MAX_PARAMS];
        for (int p = 0; p < np; p++) {
            double du = dd[p][0], dv = dd[p][1];
            J[p] = gx * (dxu * du + dxv * dv) + gy * (dyu * du + dyv * dv);
        }
        for (int p = 0; p < np; p++) {
            Jtr[p] += J[p] * r;
            for (int q = 0; q <= p; q++) JtJ[p * np + q] += J[p] * J[q];
        }
    }
    if (JtJ)
        for (int p = 0; p < np; p++)
            for (int q = p + 1; q < np; q++) JtJ[p * np + q] = JtJ[q * np + p];
    return cost;
}

// Lucas-Kanade at one level: refines H in place. Returns the final cost.
static double lk_level(const Template* t, const ClipGray* g, int L, double* H, int model, int iterations, float* buf) {
    int np = model_params(model);
    double JtJ[64], Jtr[8], A[64], b[8];
    double lambda = 1e-3;
    double cost = lk_system(t, g, L, H, model, JtJ, Jtr, buf);
    for (int it = 0; it < iterations; it++) {
        bool improved = false;
        for (int tries = 0; tries < 4; tries++) {
            memcpy(A, JtJ, sizeof(double) * np * np);
            for (int p = 0; p < np; p++) {
                A[p * np + p] *= 1 + lambda;
                A[p * np + p] += 1e-9;
                b[p] = -Jtr[p];
            }
            if (!solve_dense(A, b, np)) {
                lambda *= 10;
                continue;
            }
            double D[9], Hn[9];
            delta_h(model, b, D);
            h_mul(H, D, Hn);
            h_normalize(Hn);
            double nc = lk_system(t, g, L, Hn, model, NULL, NULL, buf);
            if (nc < cost) {
                memcpy(H, Hn, sizeof Hn);
                cost = nc;
                lambda = lambda * 0.3 > 1e-6 ? lambda * 0.3 : 1e-6;
                improved = true;
                double step = fabs(b[0]) + fabs(b[1]);
                if (step < 0.002 * (1 << L)) it = iterations; // converged
                break;
            }
            lambda *= 10;
        }
        if (!improved) break;
        lk_system(t, g, L, H, model, JtJ, Jtr, buf);
    }
    return cost;
}

// Brute force translation search at level L over +- r level pixels around H (left translation in the image).
static void prepass(const Template* t, const ClipGray* g, int L, double* H, int r, float* buf) {
    double scale = (double)(1 << L);
    double best = DBL_MAX;
    int bx = 0, by = 0;
    double tm, ts;
    mean_std(t->val, t->n, &tm, &ts);
    // the template's own positions once, then shifted
    double* xy = malloc(sizeof(double) * 2 * (size_t)t->n);
    if (!xy) return;
    for (int k = 0; k < t->n; k++) h_apply(H, t->uv[k * 2], t->uv[k * 2 + 1], &xy[k * 2], &xy[k * 2 + 1]);
    for (int dy = -r; dy <= r; dy++)
        for (int dx = -r; dx <= r; dx++) {
            for (int k = 0; k < t->n; k++)
                buf[k] = track_sample(g->px[L], g->w[L], g->h[L], (float)(xy[k * 2] / scale - 0.5 + dx),
                                      (float)(xy[k * 2 + 1] / scale - 0.5 + dy));
            double im, is;
            mean_std(buf, t->n, &im, &is);
            double c = 0;
            for (int k = 0; k < t->n; k++) {
                double d = (buf[k] - im) / is - (t->val[k] - tm) / ts;
                c += d * d;
            }
            c *= 1.0 + 0.002 * (dx * dx + dy * dy); // ties go to the prediction
            if (c < best) best = c, bx = dx, by = dy;
        }
    free(xy);
    double T[9] = { 1, 0, bx * scale, 0, 1, by * scale, 0, 0, 1 };
    h_mul(T, H, H);
}

// One tracking step of a state against the target frame: fills s->ok, s->corr, s->Hout.
static void state_step(TrackState* s, const ClipGray* g, const ClipGray* gprev, const Template* prev_tpl, int W,
                       int Hh) {
    s->ok = false;
    s->rekey_now = false;
    float* buf = malloc(sizeof(float) * 4096);
    if (!buf) return;
    double H[9];
    memcpy(H, s->H, sizeof H);
    if (s->has_prev) { // constant velocity prediction of the center
        double cx, cy, px, py;
        h_apply(s->H, 0, 0, &cx, &cy);
        h_apply(s->Hprev, 0, 0, &px, &py);
        double T[9] = { 1, 0, cx - px, 0, 1, cy - py, 0, 0, 1 };
        h_mul(T, H, H);
    }
    double pred_x, pred_y;
    h_apply(H, 0, 0, &pred_x, &pred_y);
    int top = s->levels - 1;
    if (top >= g->levels) top = g->levels - 1;
    // the coarsest level whose template is made
    while (top > 0 && s->tpl[top].n == 0) top--;
    if (s->prepass && s->tpl[top].n > 0) {
        int r = (int)ceil((s->search_half - s->hp) / (double)(1 << top));
        if (r < 1) r = 1;
        if (r > 12) r = 12;
        prepass(&s->tpl[top], g, top, H, r, buf);
    }
    int lo = track_gray_first(g); // the finest level with pixels (0, or a proxy's)
    if (top < lo) top = lo;
    for (int L = top; L >= lo; L--) {
        int rel = L - lo;
        int model = rel >= 2 ? TRACK_MOTION_LOC
                  : (rel == 1 && s->model <= TRACK_MOTION_AFFINE ? TRACK_MOTION_AFFINE : s->model);
        if (model_params(model) > model_params(s->model)) model = s->model;
        if (s->tpl[L].n == 0) continue;
        lk_level(&s->tpl[L], g, L, H, model, L == lo ? 20 : 12, buf);
    }
    double cx, cy;
    h_apply(H, 0, 0, &cx, &cy);
    bool inside = cx >= 0 && cy >= 0 && cx < W && cy < Hh &&
                  fabs(cx - pred_x) <= s->search_half && fabs(cy - pred_y) <= s->search_half;
    float corr = inside && s->tpl[lo].n ? ncc_at(&s->tpl[lo], g, lo, H, buf) : -1.0f;
    if (inside && corr < s->min_corr && s->rekey && prev_tpl && prev_tpl->n == s->tpl[lo].n) {
        // the keyframe's pattern changed too much: match the previous frame's instead, take a new keyframe if good
        double H2[9];
        memcpy(H2, H, sizeof H2);
        lk_level(prev_tpl, g, lo, H2, s->model, 20, buf);
        float c2 = ncc_at(prev_tpl, g, lo, H2, buf);
        double x2, y2;
        h_apply(H2, 0, 0, &x2, &y2);
        if (c2 >= (s->min_corr > 0.9f ? s->min_corr : 0.9f) && fabs(x2 - pred_x) <= s->search_half &&
            fabs(y2 - pred_y) <= s->search_half && x2 >= 0 && y2 >= 0 && x2 < W && y2 < Hh) {
            memcpy(H, H2, sizeof H2);
            corr = c2;
            s->rekey_now = true;
        }
    }
    (void)gprev;
    free(buf);
    if (!inside || corr < s->min_corr) {
        s->corr = corr;
        return;
    }
    // degenerate warps (collapsed or flipped pattern) are a loss too
    double c0x, c0y, c1x, c1y, c2x, c2y;
    h_apply(H, -s->hp, -s->hp, &c0x, &c0y);
    h_apply(H, s->hp, -s->hp, &c1x, &c1y);
    h_apply(H, -s->hp, s->hp, &c2x, &c2y);
    double area = (c1x - c0x) * (c2y - c0y) - (c1y - c0y) * (c2x - c0x);
    double a0 = 4 * s->hp * s->hp;
    if (area < 0.1 * a0 || area > 10 * a0) {
        s->corr = corr;
        return;
    }
    s->ok = true;
    s->corr = corr;
    memcpy(s->Hout, H, sizeof H);
}

// --- Markers <-> homographies -------------------------------------------------------------------------------------

static void marker_corners_px(const MovieClip* c, const TrackMarker* m, double* out) {
    for (int i = 0; i < 4; i++) {
        float n[2] = { m->pos[0] + m->corners[i][0], m->pos[1] + m->corners[i][1] };
        out[i * 2] = n[0] * c->width;
        out[i * 2 + 1] = (1.0 - n[1]) * c->height;
    }
}

static double marker_half_size(const double* px) {
    double s = 0;
    for (int i = 0; i < 4; i++) {
        int j = (i + 1) % 4;
        s += hypot(px[j * 2] - px[i * 2], px[j * 2 + 1] - px[i * 2 + 1]);
    }
    return s / 8.0; // mean side / 2
}

static bool marker_h(const MovieClip* c, const TrackMarker* m, double hp, double* H) {
    double dst[8], src[8] = { -hp, hp, hp, hp, hp, -hp, -hp, -hp }; // bottom-left, bottom-right, top-right, top-left
    marker_corners_px(c, m, dst);
    return h_from_points(src, dst, H);
}

static void h_to_marker(const MovieClip* c, const double* H, double hp, TrackMarker* m) {
    double cx, cy;
    h_apply(H, 0, 0, &cx, &cy);
    m->pos[0] = (float)(cx / c->width);
    m->pos[1] = (float)(1.0 - cy / c->height);
    double src[8] = { -hp, hp, hp, hp, hp, -hp, -hp, -hp };
    for (int i = 0; i < 4; i++) {
        double x, y;
        h_apply(H, src[i * 2], src[i * 2 + 1], &x, &y);
        m->corners[i][0] = (float)(x / c->width) - m->pos[0];
        m->corners[i][1] = (float)(1.0 - y / c->height) - m->pos[1];
    }
}

// The keyframe marker of a track for tracking from `frame` in dir: the nearest user-placed marker at or before (in
// the tracking direction), else the first marker on the way.
static const TrackMarker* keyframe_of(const MovieTrack* t, int frame, int dir) {
    const TrackMarker* best = NULL;
    for (int i = 0; i < t->marker_count; i++) {
        const TrackMarker* m = &t->markers[i];
        if (m->flags & MARKER_DISABLED) continue;
        bool behind = dir > 0 ? m->frame <= frame : m->frame >= frame;
        if (!behind) continue;
        if (!(m->flags & MARKER_TRACKED)) {
            if (!best || (best->flags & MARKER_TRACKED) || abs(m->frame - frame) < abs(best->frame - frame)) best = m;
        } else if (!best) {
            best = m;
        }
    }
    return best;
}

static int pyramid_levels_for(const ClipGray* g, float search_half) {
    int L = 1;
    while (L < TK_LEVELS && L < g->levels && search_half / (float)(1 << L) > 3.0f) L++;
    int lo = track_gray_first(g); // a proxy: at least two levels from it
    if (lo > 0 && L < lo + 2) L = lo + 2 < g->levels ? lo + 2 : g->levels;
    if (L > TK_LEVELS) L = TK_LEVELS;
    return L;
}

static bool state_init(MovieClip* c, TrackFrames* fr, TrackState* s, int ti, int frame, int dir, const ClipGray* g_frame,
                       const ClipGray** kf_cache, int* kf_frame_cache) {
    MovieTrack* t = &c->tracks[ti];
    const TrackMarker* cur = clip_track_marker_c(t, frame);
    if (!cur || (cur->flags & MARKER_DISABLED)) return false;
    const TrackMarker* kf = t->match == TRACK_MATCH_PREVIOUS ? cur : keyframe_of(t, frame, dir);
    if (!kf) kf = cur;
    memset(s, 0, sizeof *s);
    s->index = ti;
    double px[8];
    marker_corners_px(c, kf, px);
    s->hp = marker_half_size(px);
    if (s->hp < 2) s->hp = 2;
    s->model = t->motion;
    s->search_half = 0.5f * t->search_px;
    if (s->search_half < (float)s->hp + 2) s->search_half = (float)s->hp + 2;
    s->min_corr = t->min_correlation;
    s->prepass = (t->flags & TRACK_PREPASS) != 0;
    s->rekey = (t->flags & TRACK_AUTO) != 0 && t->match == TRACK_MATCH_KEYFRAME;
    s->levels = pyramid_levels_for(g_frame, s->search_half);
    double Hk[9];
    if (!marker_h(c, kf, s->hp, Hk) || !marker_h(c, cur, s->hp, s->H)) return false;
    const ClipGray* gk = g_frame;
    if (kf->frame != frame) {
        if (*kf_frame_cache != kf->frame) {
            if (*kf_cache) src_release(c, fr, *kf_cache);
            *kf_cache = src_acquire(c, fr, kf->frame);
            *kf_frame_cache = kf->frame;
        }
        gk = *kf_cache;
        if (!gk) return false;
    }
    s->kf_frame = kf->frame;
    if (!tpl_extract(s, gk, Hk)) return false;
    // the previous marker (velocity)
    const TrackMarker* pm = clip_track_marker_c(t, frame - dir);
    if (pm && !(pm->flags & MARKER_DISABLED) && marker_h(c, pm, s->hp, s->Hprev)) s->has_prev = true;
    s->active = true;
    return true;
}

typedef struct StepJob {
    MovieClip* c;
    TrackState* st;
    int n;
    const ClipGray* g;
    const ClipGray* gprev;
    Template* prev_tpls; // per state: the previous frame's pattern (automatic re-keying)
} StepJob;

static void step_item(void* arg, int i) {
    StepJob* j = arg;
    TrackState* s = &j->st[i];
    if (!s->active) return;
    state_step(s, j->g, j->gprev, j->prev_tpls[i].n ? &j->prev_tpls[i] : NULL, j->c->width, j->c->height);
}

typedef struct PrevJob {
    TrackState* st;
    Template* prev;
    const ClipGray* g;
} PrevJob;

// The previous frame's pattern at level 0 (re-keying)
static void prev_item(void* arg, int i) {
    PrevJob* j = arg;
    TrackState* s = &j->st[i];
    Template* p = &j->prev[i];
    p->n = 0;
    if (!s->active || !s->rekey) return;
    int lo = track_gray_first(j->g);
    const Template* t0 = &s->tpl[lo];
    if (t0->n <= 0) return;
    if (p->cap < t0->n) {
        free(p->uv), free(p->val);
        p->uv = malloc(sizeof(float) * 2 * (size_t)t0->n);
        p->val = malloc(sizeof(float) * (size_t)t0->n);
        p->cap = p->uv && p->val ? t0->n : 0;
        if (!p->cap) return;
    }
    memcpy(p->uv, t0->uv, sizeof(float) * 2 * (size_t)t0->n);
    double scale = (double)(1 << lo);
    for (int k = 0; k < t0->n; k++) {
        double x, y;
        h_apply(s->H, t0->uv[k * 2], t0->uv[k * 2 + 1], &x, &y);
        p->val[k] = track_sample(j->g->px[lo], j->g->w[lo], j->g->h[lo], (float)(x / scale - 0.5),
                                 (float)(y / scale - 0.5));
    }
    p->n = t0->n;
}

int track_run(MovieClip* c, const int* tracks, int n, int frame, int dir, int max_frames, volatile int* cancel,
              TrackRunStats* stats) {
    if (c->frames_limit > 0 && (max_frames <= 0 || c->frames_limit < max_frames)) max_frames = c->frames_limit;
    return track_run_ex(c, NULL, tracks, NULL, n, frame, dir, max_frames, NULL, NULL, 0, cancel, stats);
}

// Grows the run's arrays to hold `need` tracks.
static bool run_grow(TrackState** st, Template** prev, int** idx, int** start, int* cap, int need) {
    if (need <= *cap) return true;
    int nc = *cap * 2 > need ? *cap * 2 : need;
    TrackState* a = realloc(*st, sizeof **st * (size_t)nc);
    if (!a) return false;
    *st = a;
    Template* b = realloc(*prev, sizeof **prev * (size_t)nc);
    if (!b) return false;
    *prev = b;
    int* d = realloc(*idx, sizeof(int) * (size_t)nc);
    if (!d) return false;
    *idx = d;
    int* e = realloc(*start, sizeof(int) * (size_t)nc);
    if (!e) return false;
    *start = e;
    memset(*st + *cap, 0, sizeof **st * (size_t)(nc - *cap));
    memset(*prev + *cap, 0, sizeof **prev * (size_t)(nc - *cap));
    *cap = nc;
    return true;
}

#define RUN_STARTED (-2147483647 - 1)

int track_run_ex(MovieClip* c, TrackFrames* fr, const int* tracks, const int* starts, int n, int frame, int dir,
                 int max_frames, TrackRefillFn refill, void* refill_user, int refill_every, volatile int* cancel,
                 TrackRunStats* stats) {
    double t0 = tl_time_seconds();
    TrackRunStats local;
    memset(&local, 0, sizeof local);
    if (!stats) stats = &local;
    memset(stats, 0, sizeof *stats);
    if (c->width <= 0 || c->height <= 0 || c->frames <= 0) return 0;
    dir = dir < 0 ? -1 : 1;
    if (refill_every < 1) refill_every = 1;
    int* list = NULL;
    if ((!tracks || n <= 0) && !refill) {
        list = malloc(sizeof(int) * (size_t)(c->track_count + 1));
        if (!list) return 0;
        n = 0;
        for (int i = 0; i < c->track_count; i++)
            if ((c->tracks[i].flags & TRACK_SELECTED) && !(c->tracks[i].flags & (TRACK_HIDDEN | TRACK_LOCKED)) &&
                c->tracks[i].object == c->active_object)
                list[n++] = i;
        tracks = list;
    }
    if (!tracks) n = 0;
    int last = dir > 0 ? c->frames : 1;
    int limit = abs(last - frame);
    if (max_frames > 0 && max_frames < limit) limit = max_frames;
    int cap = n > 0 ? n : 16, count = n;
    TrackState* st = calloc((size_t)cap, sizeof *st);
    Template* prev = calloc((size_t)cap, sizeof *prev);
    int* idx = malloc(sizeof(int) * (size_t)cap);
    int* start = malloc(sizeof(int) * (size_t)cap);
    const ClipGray* g = src_acquire(c, fr, frame);
    int done = 0;
    if (st && prev && idx && start && g && (n > 0 || refill)) {
        int alive = 0, pending = 0;
        const ClipGray* kf = NULL;
        int kf_frame = -1;
        for (int k = 0; k < n; k++) {
            idx[k] = tracks[k];
            start[k] = starts ? starts[k] : frame;
            if (start[k] == frame) {
                alive += state_init(c, fr, &st[k], idx[k], frame, dir, g, &kf, &kf_frame);
                start[k] = RUN_STARTED;
            } else if ((start[k] - frame) * dir > 0 && abs(start[k] - frame) <= limit) {
                pending++;
            } else {
                start[k] = RUN_STARTED; // never on the way
            }
        }
        int f = frame;
        for (int step = 0; step < limit; step++) {
            if (track_cancelled(cancel)) break;
            if (refill && step % refill_every == 0) {
                // the live tracks restart from their markers (as the runs of refill_every frames did before one
                // sweep: the same tracks, marker for marker)
                for (int k = 0; step > 0 && k < count; k++) {
                    if (!st[k].active) continue;
                    tpl_free(&st[k]);
                    alive--;
                    alive += state_init(c, fr, &st[k], idx[k], f, dir, g, &kf, &kf_frame);
                }
                int* add = NULL;
                int na = refill(refill_user, f, alive, &add);
                if (na > 0 && add && run_grow(&st, &prev, &idx, &start, &cap, count + na)) {
                    for (int a = 0; a < na; a++) {
                        int k = count++;
                        idx[k] = add[a];
                        start[k] = RUN_STARTED;
                        alive += state_init(c, fr, &st[k], idx[k], f, dir, g, &kf, &kf_frame);
                    }
                }
                free(add);
            }
            if (alive == 0 && pending == 0) break;
            int nf = f + dir;
            const ClipGray* gn = src_acquire(c, fr, nf);
            if (!gn) break;
            if (alive > 0) {
                PrevJob pj = { st, prev, g };
                tl_parallel_for(count, prev_item, &pj);
                StepJob j = { c, st, count, gn, g, prev };
                tl_parallel_for(count, step_item, &j);
            }
            alive = 0;
            for (int k = 0; k < count; k++) {
                TrackState* s = &st[k];
                if (!s->active) continue;
                MovieTrack* t = &c->tracks[s->index];
                TrackMarker m;
                memset(&m, 0, sizeof m);
                m.frame = nf;
                if (!s->ok) {
                    // a lost track: a disabled marker after the last good one (Blender's), unless a marker is there
                    const TrackMarker* have = clip_track_marker_c(t, nf);
                    if (!have) {
                        const TrackMarker* last_m = clip_track_marker_c(t, f);
                        if (last_m) {
                            m = *last_m;
                            m.frame = nf;
                        }
                        m.flags = MARKER_DISABLED | MARKER_TRACKED;
                        m.correlation = s->corr;
                        clip_track_set_marker(t, &m);
                    }
                    s->active = false;
                    tpl_free(s);
                    stats->lost++;
                    continue;
                }
                const TrackMarker* have = clip_track_marker_c(t, nf);
                if (have && !(have->flags & MARKER_TRACKED) && !(have->flags & MARKER_DISABLED)) {
                    // a user keyframe ahead: stop there (keep it)
                    s->active = false;
                    tpl_free(s);
                    continue;
                }
                h_to_marker(c, s->Hout, s->hp, &m);
                m.flags = s->rekey_now ? 0 : MARKER_TRACKED;
                m.correlation = s->corr;
                clip_track_set_marker(t, &m);
                stats->tracked++;
                memcpy(s->Hprev, s->H, sizeof s->H);
                memcpy(s->H, s->Hout, sizeof s->H);
                s->has_prev = true;
                if (s->rekey_now || t->match == TRACK_MATCH_PREVIOUS) {
                    if (s->rekey_now) stats->rekeyed++;
                    tpl_extract(s, gn, s->H);
                }
                alive++;
            }
            src_release(c, fr, g);
            g = gn;
            f = nf;
            // the tracks that start here join
            for (int k = 0; pending > 0 && k < count; k++) {
                if (start[k] != f) continue;
                start[k] = RUN_STARTED;
                pending--;
                alive += state_init(c, fr, &st[k], idx[k], f, dir, g, &kf, &kf_frame);
            }
            done = step + 1;
            stats->frames = done;
            task_step((float)done / (float)(limit > 0 ? limit : 1));
        }
        if (kf) src_release(c, fr, kf);
    }
    if (g) src_release(c, fr, g);
    for (int k = 0; st && k < count; k++) tpl_free(&st[k]);
    for (int k = 0; prev && k < count; k++) free(prev[k].uv), free(prev[k].val);
    free(st);
    free(prev);
    free(idx);
    free(start);
    free(list);
    if (done) c->revision++;
    stats->seconds = tl_time_seconds() - t0;
    return done;
}

bool track_step(MovieClip* c, int t, int from, int to, float* correlation) {
    int dir = to > from ? 1 : -1;
    TrackRunStats st;
    int idx = t;
    int done = track_run(c, &idx, 1, from, dir, 1, NULL, &st);
    const TrackMarker* m = clip_track_marker_c(&c->tracks[t], to);
    if (correlation) *correlation = m ? m->correlation : 0.0f;
    return done == 1 && m && !(m->flags & MARKER_DISABLED);
}

// Dense automatic tracking (B3, tracking.h: AutoTrackSettings.dense): thousands of translation-only points on a grid,
// tracked frame to frame by a pyramidal Lucas-Kanade with a forward-backward check and an anchor against drift.
// Adapted from the RealScan's KLT (its core/rs_klt.c, same author; copied and adapted, no code included): Shi-Tomasi
// corners, the best one per empty cell of a grid; each live point goes forward by LK, comes back by LK and is dropped
// when it lands more than fb_max pixels from where it started; then it is refined against its anchor (the pattern of
// an earlier frame, brightness and contrast normalized) and the anchor is renewed when the match got poor, jumped or
// aged; points that converged onto the same corner keep the oldest; new corners are detected every detect_every
// frames where the grid is empty. It works on the run's frames (TrackFrames: each frame decoded once, at the proxy),
// in parallel over the points, and the tracks it made become MovieTracks (TRACK_AUTO) at the end.
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"
#include "tasks.h"
#include "tracking.h"

#define TD_MAXL 7
#define TD_MAXWIN 12
#define TD_PW (2 * TD_MAXWIN + 1)
// The RealScan's thresholds are on 0..255 gray levels; the pyramids here are 0..1
#define TD_I2 (1.0f / (255.0f * 255.0f))
#define TD_I1 (1.0f / 255.0f)

typedef struct TdLevels {
    const float* img[TD_MAXL];
    int w[TD_MAXL], h[TD_MAXL], n;
} TdLevels;

// The levels with pixels of a proxy pyramid: from its first level (the proxy) up to `levels`, stopping at 24 pixels
static void td_levels(const ClipGray* g, int levels, TdLevels* o) {
    memset(o, 0, sizeof *o);
    int L0 = track_gray_first(g);
    for (int L = L0; L < g->levels && o->n < levels && o->n < TD_MAXL; L++) {
        if (!g->px[L] || g->w[L] < 24 || g->h[L] < 24) break;
        o->img[o->n] = g->px[L], o->w[o->n] = g->w[L], o->h[o->n] = g->h[L];
        o->n++;
    }
}

// Bilinear, pixel centers at +0.5 (the RealScan's convention: a point at x covers sample x - 0.5)
static inline float td_samp(const float* im, int w, int h, float x, float y) {
    x = fminf(fmaxf(x, 0), (float)w - 1.001f);
    y = fminf(fmaxf(y, 0), (float)h - 1.001f);
    int ix = (int)x, iy = (int)y;
    float fx = x - (float)ix, fy = y - (float)iy;
    const float* p = im + (size_t)iy * w + ix;
    return (p[0] * (1 - fx) + p[1] * fx) * (1 - fy) + (p[w] * (1 - fx) + p[w + 1] * fx) * fy;
}

// Pyramidal LK from A (point p) to B, from the guess g. The position in B and the mean absolute residual.
static bool td_lk(const TdLevels* A, const TdLevels* B, int r, float px0, float py0, float gx0, float gy0, float* ox,
                  float* oy, float* resid) {
    int L = A->n < B->n ? A->n : B->n;
    if (L < 1) return false;
    float sc = 1.0f / (float)(1 << (L - 1));
    float dx = (gx0 - px0) * sc, dy = (gy0 - py0) * sc;
    float T[TD_PW * TD_PW], GX[TD_PW * TD_PW], GY[TD_PW * TD_PW];
    for (int l = L - 1; l >= 0; l--) {
        float s = 1.0f / (float)(1 << l);
        float px = px0 * s - 0.5f, py = py0 * s - 0.5f;
        int w = A->w[l], h = A->h[l];
        const float *I = A->img[l], *J = B->img[l];
        float gxx = 0, gxy = 0, gyy = 0;
        int k = 0;
        for (int v = -r; v <= r; v++)
            for (int u = -r; u <= r; u++, k++) {
                float x = px + (float)u, y = py + (float)v;
                T[k] = td_samp(I, w, h, x, y);
                GX[k] = 0.5f * (td_samp(I, w, h, x + 1, y) - td_samp(I, w, h, x - 1, y));
                GY[k] = 0.5f * (td_samp(I, w, h, x, y + 1) - td_samp(I, w, h, x, y - 1));
                gxx += GX[k] * GX[k], gxy += GX[k] * GY[k], gyy += GY[k] * GY[k];
            }
        float det = gxx * gyy - gxy * gxy, N = (float)k;
        float mineig = 0.5f * (gxx + gyy - sqrtf((gxx - gyy) * (gxx - gyy) + 4 * gxy * gxy)) / N;
        if (det <= 1e-20f || mineig < (l == 0 ? 1.5f : 0.3f) * TD_I2) return false;
        float ixx = gyy / det, ixy = -gxy / det, iyy = gxx / det;
        int bw = B->w[l], bh = B->h[l];
        for (int it = 0; it < 24; it++) {
            float bx = 0, by = 0;
            k = 0;
            for (int v = -r; v <= r; v++)
                for (int u = -r; u <= r; u++, k++) {
                    float e = T[k] - td_samp(J, bw, bh, px + dx + (float)u, py + dy + (float)v);
                    bx += e * GX[k], by += e * GY[k];
                }
            float ddx = ixx * bx + ixy * by, ddy = ixy * bx + iyy * by;
            dx += ddx, dy += ddy;
            if (fabsf(dx) > (float)bw || fabsf(dy) > (float)bh) return false;
            if (ddx * ddx + ddy * ddy < 1e-5f) break;
        }
        if (l == 0) {
            float e = 0;
            k = 0;
            for (int v = -r; v <= r; v++)
                for (int u = -r; u <= r; u++, k++)
                    e += fabsf(T[k] - td_samp(J, bw, bh, px + dx + (float)u, py + dy + (float)v));
            *resid = e / N;
            float qx = px0 + dx, qy = py0 + dy;
            if (qx < (float)(r + 1) || qy < (float)(r + 1) || qx > (float)(bw - r - 1) || qy > (float)(bh - r - 1))
                return false;
            *ox = qx, *oy = qy;
        } else {
            dx *= 2, dy *= 2;
        }
    }
    return true;
}

typedef struct TdObs {
    int frame;
    float x, y;
} TdObs;

typedef struct TdPoint {
    float x, y, vx, vy; // position (proxy pixels) and last step (the next guess)
    TdObs* o;
    int n, cap;
    float A[TD_PW * TD_PW]; // anchor pattern (mean 0, deviation 1)
    float AX[TD_PW * TD_PW], AY[TD_PW * TD_PW];
    int anchor_frame;
    bool alive;
} TdPoint;

typedef struct TdTrack {
    TdObs* o;
    int n;
} TdTrack;

typedef struct Td {
    DenseTrackSettings o;
    int w, h;          // proxy size
    int frame;         // the clip frame being processed
    TdPoint* pt;
    int npt, cap_pt;
    TdTrack* res;
    int nres, cap_res;
    float *nx, *ny;
    uint8_t *ok, *flag; // 1 LK failed, 2 forward-backward, 3 anchor renewed
    const TdLevels *A, *B;
    int min_len;
} Td;

static void td_anchor_set(Td* k, TdPoint* a, const TdLevels* P) {
    int r = k->o.win;
    const float* I = P->img[0];
    int w = P->w[0], h = P->h[0];
    float px = a->x - 0.5f, py = a->y - 0.5f;
    double s = 0, s2 = 0;
    int n = 0;
    for (int v = -r; v <= r; v++)
        for (int u = -r; u <= r; u++, n++) {
            float t = td_samp(I, w, h, px + (float)u, py + (float)v);
            a->A[n] = t;
            a->AX[n] = 0.5f * (td_samp(I, w, h, px + (float)u + 1, py + (float)v) - td_samp(I, w, h, px + (float)u - 1, py + (float)v));
            a->AY[n] = 0.5f * (td_samp(I, w, h, px + (float)u, py + (float)v + 1) - td_samp(I, w, h, px + (float)u, py + (float)v - 1));
            s += t, s2 += (double)t * t;
        }
    float m = (float)(s / n), sd = (float)sqrt(fmax(s2 / n - (s / n) * (s / n), 1e-12));
    for (int i = 0; i < n; i++) a->A[i] = (a->A[i] - m) / sd, a->AX[i] /= sd, a->AY[i] /= sd;
    a->anchor_frame = k->frame;
}

// Refines (x, y) on the current frame against the anchor (translation, gain and bias free); the final correlation.
static float td_anchor_refine(const Td* k, const TdPoint* a, const TdLevels* P, float* x, float* y) {
    int r = k->o.win, N = (2 * r + 1) * (2 * r + 1);
    const float* J = P->img[0];
    int w = P->w[0], h = P->h[0];
    float hxx = 0, hxy = 0, hyy = 0;
    for (int i = 0; i < N; i++) hxx += a->AX[i] * a->AX[i], hxy += a->AX[i] * a->AY[i], hyy += a->AY[i] * a->AY[i];
    float det = hxx * hyy - hxy * hxy;
    if (det <= 1e-9f) return 0;
    float ixx = hyy / det, ixy = -hxy / det, iyy = hxx / det;
    float qx = *x, qy = *y, ncc = 0;
    float Jp[TD_PW * TD_PW];
    for (int it = 0; it < 10; it++) {
        float px = qx - 0.5f, py = qy - 0.5f;
        double s = 0, s2 = 0;
        int n = 0;
        for (int v = -r; v <= r; v++)
            for (int u = -r; u <= r; u++, n++) {
                float t = td_samp(J, w, h, px + (float)u, py + (float)v);
                Jp[n] = t, s += t, s2 += (double)t * t;
            }
        float m = (float)(s / N), sd = (float)sqrt(fmax(s2 / N - (s / N) * (s / N), 1e-12));
        float bx = 0, by = 0, cc = 0;
        for (int i = 0; i < N; i++) {
            float jn = (Jp[i] - m) / sd;
            float e = a->A[i] - jn;
            bx += e * a->AX[i], by += e * a->AY[i];
            cc += a->A[i] * jn;
        }
        ncc = cc / (float)N;
        float dx = ixx * bx + ixy * by, dy = ixy * bx + iyy * by;
        qx += dx, qy += dy;
        if (fabsf(qx - *x) > 3 || fabsf(qy - *y) > 3) return 0;
        if (dx * dx + dy * dy < 1e-6f) break;
    }
    *x = qx, *y = qy;
    return ncc;
}

static void td_lk_chunk(void* user, int c) {
    Td* k = user;
    int a0 = c * 32, a1 = a0 + 32 < k->npt ? a0 + 32 : k->npt;
    int r = k->o.win;
    for (int i = a0; i < a1; i++) {
        TdPoint* a = &k->pt[i];
        k->ok[i] = 0, k->flag[i] = 0;
        if (!a->alive) continue;
        float qx, qy, bx, by, r1, r2;
        float gx = a->x + a->vx, gy = a->y + a->vy;
        if (!td_lk(k->A, k->B, r, a->x, a->y, gx, gy, &qx, &qy, &r1) || r1 > 30.0f * TD_I1) {
            k->flag[i] = 1;
            continue;
        }
        if (!td_lk(k->B, k->A, r, qx, qy, a->x, a->y, &bx, &by, &r2)) {
            k->flag[i] = 2;
            continue;
        }
        float ex = bx - a->x, ey = by - a->y;
        if (ex * ex + ey * ey > k->o.fb_max * k->o.fb_max) {
            k->flag[i] = 2;
            continue;
        }
        // the anchor takes the drift out; a pattern that changed too much (scale, perspective, light) renews it
        float rx = qx, ry = qy;
        float ncc = td_anchor_refine(k, a, k->B, &rx, &ry);
        bool renew = ncc < k->o.ncc_min ||
                     (rx - qx) * (rx - qx) + (ry - qy) * (ry - qy) > k->o.anchor_jump * k->o.anchor_jump ||
                     k->frame - a->anchor_frame > k->o.anchor_max_age;
        if (!renew) qx = rx, qy = ry;
        else k->flag[i] = 3;
        k->nx[i] = qx, k->ny[i] = qy;
        k->ok[i] = 1;
    }
}

static bool td_obs_push(TdPoint* a, int frame, float x, float y) {
    if (a->n == a->cap) {
        int nc = a->cap ? a->cap * 2 : 16;
        TdObs* no = realloc(a->o, sizeof *no * (size_t)nc);
        if (!no) return false;
        a->o = no, a->cap = nc;
    }
    a->o[a->n].frame = frame, a->o[a->n].x = x, a->o[a->n].y = y;
    a->n++;
    return true;
}

static void td_close(Td* k, TdPoint* a) {
    if (a->n >= k->min_len) {
        if (k->nres == k->cap_res) {
            int nc = k->cap_res ? k->cap_res * 2 : 1024;
            TdTrack* nr = realloc(k->res, sizeof *nr * (size_t)nc);
            if (nr) k->res = nr, k->cap_res = nc;
        }
        if (k->nres < k->cap_res) {
            k->res[k->nres].o = a->o, k->res[k->nres].n = a->n;
            k->nres++;
            a->o = NULL;
        }
    }
    free(a->o);
    a->o = NULL, a->n = a->cap = 0;
    a->alive = false;
}

// Shi-Tomasi on the empty cells of a grid (the best per cell)
typedef struct TdDet {
    const Td* k;
    const float* I;
    int w, h, cell, gw, gh;
    const uint8_t* occ;
    float *best, *bx, *by;
} TdDet;

static void td_det_row(void* user, int cy) {
    TdDet* d = user;
    int m = d->k->o.border;
    int y0 = cy * d->cell > m ? cy * d->cell : m;
    int y1 = (cy + 1) * d->cell < d->h - m ? (cy + 1) * d->cell : d->h - m;
    for (int cx = 0; cx < d->gw; cx++) {
        size_t ci = (size_t)cy * d->gw + cx;
        d->best[ci] = 0;
        if (d->occ[ci]) continue;
        int x0 = cx * d->cell > m ? cx * d->cell : m;
        int x1 = (cx + 1) * d->cell < d->w - m ? (cx + 1) * d->cell : d->w - m;
        float best = 0, bx = 0, by = 0;
        for (int y = y0; y < y1; y += 2)
            for (int x = x0; x < x1; x += 2) {
                float a = 0, b = 0, c = 0;
                for (int v = -2; v <= 2; v++) {
                    const float* p = d->I + (size_t)(y + v) * d->w + x;
                    for (int u = -2; u <= 2; u++) {
                        float gx = 0.5f * (p[u + 1] - p[u - 1]), gy = 0.5f * (p[u + d->w] - p[u - d->w]);
                        a += gx * gx, b += gx * gy, c += gy * gy;
                    }
                }
                float l = 0.5f * (a + c - sqrtf((a - c) * (a - c) + 4 * b * b)) / 25.0f;
                if (l > best) best = l, bx = (float)x + 0.5f, by = (float)y + 0.5f;
            }
        d->best[ci] = best, d->bx[ci] = bx, d->by[ci] = by;
    }
}

static int td_detect(Td* k, const TdLevels* P, const uint8_t* mask) {
    int cell = k->o.min_dist > 8 ? (int)k->o.min_dist : 8;
    int w = P->w[0], h = P->h[0], gw = (w + cell - 1) / cell, gh = (h + cell - 1) / cell;
    size_t nc = (size_t)gw * gh;
    uint8_t* occ = calloc(nc, 1);
    float* best = calloc(nc, sizeof(float));
    float* bx = malloc(nc * sizeof(float));
    float* by = malloc(nc * sizeof(float));
    int* idx = malloc(nc * sizeof(int));
    int born = 0;
    if (!occ || !best || !bx || !by || !idx) goto out;
    if (mask) memcpy(occ, mask, nc);
    for (int i = 0; i < k->npt; i++) {
        if (!k->pt[i].alive) continue;
        int cx = (int)(k->pt[i].x / (float)cell), cy = (int)(k->pt[i].y / (float)cell);
        for (int y = cy - 1; y <= cy + 1; y++)
            for (int x = cx - 1; x <= cx + 1; x++) {
                if (x < 0 || y < 0 || x >= gw || y >= gh) continue;
                float ccx = ((float)x + 0.5f) * (float)cell, ccy = ((float)y + 0.5f) * (float)cell;
                if (fabsf(ccx - k->pt[i].x) < (float)cell * 0.9f && fabsf(ccy - k->pt[i].y) < (float)cell * 0.9f)
                    occ[(size_t)y * gw + x] = 1;
            }
    }
    TdDet d = { k, P->img[0], w, h, cell, gw, gh, occ, best, bx, by };
    tl_parallel_for(gh, td_det_row, &d);
    float gmax = 0;
    for (size_t i = 0; i < nc; i++) gmax = fmaxf(gmax, best[i]);
    int alive = 0;
    for (int i = 0; i < k->npt; i++) alive += k->pt[i].alive;
    int want = k->o.max_points > alive ? k->o.max_points - alive : 0;
    int ncand = 0;
    float thr = fmaxf(gmax * k->o.min_quality, 6.0f * TD_I2);
    for (size_t i = 0; i < nc; i++)
        if (!occ[i] && best[i] > thr) idx[ncand++] = (int)i;
    // strongest first (partial selection; ties by index: deterministic)
    for (int a = 0; a < ncand && a < want; a++) {
        int m = a;
        for (int b = a + 1; b < ncand; b++)
            if (best[idx[b]] > best[idx[m]]) m = b;
        int t = idx[a];
        idx[a] = idx[m], idx[m] = t;
    }
    for (int a = 0; a < ncand && born < want; a++) {
        int ci = idx[a];
        int cx = ci % gw, cy = ci / gw;
        if (occ[ci]) continue;
        // the neighbours chosen in this pass take their cells too
        for (int y = cy - 1; y <= cy + 1; y++)
            for (int x = cx - 1; x <= cx + 1; x++)
                if (x >= 0 && y >= 0 && x < gw && y < gh) {
                    size_t cj = (size_t)y * gw + x;
                    if ((int)cj != ci && fabsf(bx[cj] - bx[ci]) < (float)cell && fabsf(by[cj] - by[ci]) < (float)cell)
                        occ[cj] = 1;
                }
        occ[ci] = 1;
        int slot = k->npt;
        for (int i = 0; i < k->npt; i++)
            if (!k->pt[i].alive && !k->pt[i].o) {
                slot = i;
                break;
            }
        if (slot == k->npt) {
            if (k->npt == k->cap_pt) {
                int ncap = k->cap_pt ? k->cap_pt * 2 : 2048;
                TdPoint* np = realloc(k->pt, sizeof *np * (size_t)ncap);
                if (!np) break;
                k->pt = np, k->cap_pt = ncap;
            }
            k->npt++;
        }
        TdPoint* t = &k->pt[slot];
        memset(t, 0, sizeof *t);
        t->x = bx[ci], t->y = by[ci];
        t->alive = true;
        if (!td_obs_push(t, k->frame, t->x, t->y)) {
            t->alive = false;
            continue;
        }
        td_anchor_set(k, t, P);
        born++;
    }
out:
    free(idx);
    free(occ);
    free(best);
    free(bx);
    free(by);
    return born;
}

// Points that converged onto the same corner: the older stays
static void td_dedupe(Td* k) {
    int cell = (int)(k->o.min_dist / 3);
    if (cell < 3) cell = 3;
    int gw = (k->w + cell - 1) / cell, gh = (k->h + cell - 1) / cell;
    int* grid = malloc(sizeof(int) * (size_t)gw * gh);
    if (!grid) return;
    for (size_t i = 0; i < (size_t)gw * gh; i++) grid[i] = -1;
    for (int i = 0; i < k->npt; i++) {
        TdPoint* a = &k->pt[i];
        if (!a->alive) continue;
        int cx = (int)(a->x / (float)cell), cy = (int)(a->y / (float)cell);
        if (cx < 0) cx = 0;
        if (cy < 0) cy = 0;
        if (cx >= gw) cx = gw - 1;
        if (cy >= gh) cy = gh - 1;
        int* g = &grid[(size_t)cy * gw + cx];
        if (*g < 0) {
            *g = i;
            continue;
        }
        TdPoint* b = &k->pt[*g];
        if (b->n >= a->n) td_close(k, a);
        else {
            td_close(k, b);
            *g = i;
        }
    }
    free(grid);
}

void dense_track_defaults(DenseTrackSettings* o) {
    memset(o, 0, sizeof *o);
    o->max_points = 1500;
    o->min_dist = 18;
    o->win = 7;
    o->levels = 5;
    o->fb_max = 0.35f;
    o->ncc_min = 0.88f;
    o->anchor_jump = 0.8f;
    o->anchor_max_age = 40;
    o->detect_every = 2;
    o->min_quality = 0.02f;
    o->border = 12;
}

// The run (track_auto with dense on): the tracks go to the clip (object), TRACK_AUTO, selected; returns how many.
int track_dense(MovieClip* c, TrackFrames* fr, int object, int f0, int f1, const DenseTrackSettings* set,
                int min_length, float pattern_px, float search_px, int motion, volatile int* cancel,
                TrackRunStats* stats) {
    Td k;
    memset(&k, 0, sizeof k);
    if (set) k.o = *set;
    else dense_track_defaults(&k.o);
    if (k.o.win < 2) k.o.win = 2;
    if (k.o.win > TD_MAXWIN) k.o.win = TD_MAXWIN;
    if (k.o.max_points < 1) k.o.max_points = 1;
    k.min_len = min_length > 2 ? min_length : 2;
    if (!fr || f1 <= f0) return 0;
    int scale = 1 << track_frames_level(fr); // proxy pixels -> clip pixels
    double t0 = tl_time_seconds();
    TrackRunStats st;
    memset(&st, 0, sizeof st);
    const ClipGray *gp = NULL, *gc = NULL;
    TdLevels P[2];
    int cur = 0;
    for (int f = f0; f <= f1; f++) {
        if (track_cancelled(cancel)) break;
        gc = track_frames_acquire(fr, f);
        if (!gc) break;
        td_levels(gc, k.o.levels, &P[cur]);
        if (P[cur].n < 1) {
            track_frames_release(fr, gc);
            break;
        }
        k.w = P[cur].w[0], k.h = P[cur].h[0];
        k.frame = f;
        if (gp && k.npt) {
            uint8_t* ok = realloc(k.ok, (size_t)k.npt);
            uint8_t* fl = realloc(k.flag, (size_t)k.npt);
            if (ok) k.ok = ok;
            if (fl) k.flag = fl;
            float* nx = realloc(k.nx, sizeof(float) * (size_t)k.npt);
            if (nx) k.nx = nx;
            float* ny = realloc(k.ny, sizeof(float) * (size_t)k.npt);
            if (ny) k.ny = ny;
            if (!ok || !fl || !nx || !ny) break;
            k.A = &P[1 - cur], k.B = &P[cur];
            tl_parallel_for((k.npt + 31) / 32, td_lk_chunk, &k);
            for (int i = 0; i < k.npt; i++) {
                TdPoint* a = &k.pt[i];
                if (!a->alive) continue;
                if (!k.ok[i]) {
                    st.lost++;
                    td_close(&k, a);
                    continue;
                }
                a->vx = k.nx[i] - a->x, a->vy = k.ny[i] - a->y;
                a->x = k.nx[i], a->y = k.ny[i];
                if (!td_obs_push(a, f, a->x, a->y)) {
                    td_close(&k, a);
                    continue;
                }
                if (k.flag[i] == 3) {
                    td_anchor_set(&k, a, &P[cur]);
                    st.rekeyed++;
                }
            }
        }
        if (k.npt > 1) td_dedupe(&k);
        if ((f - f0) % (k.o.detect_every > 0 ? k.o.detect_every : 1) == 0) td_detect(&k, &P[cur], NULL);
        if (gp) track_frames_release(fr, gp);
        gp = gc;
        cur = 1 - cur;
        st.frames++;
        task_step((float)(f - f0 + 1) / (float)(f1 - f0 + 1));
    }
    if (gp) track_frames_release(fr, gp);
    for (int i = 0; i < k.npt; i++)
        if (k.pt[i].alive) td_close(&k, &k.pt[i]);
    // The tracks become the clip's trackers: a keyframe on the first frame, tracked markers after, a disabled one
    // after the end (the marker is not "estimated" past the last frame)
    int made = 0;
    for (int i = 0; i < k.nres; i++) {
        TdTrack* r = &k.res[i];
        if (r->n < k.min_len) continue;
        float pos[2];
        clip_px_to_norm(c, r->o[0].x * (float)scale, r->o[0].y * (float)scale, pos);
        int ti = clip_track_add(c, object, pos, r->o[0].frame);
        if (ti < 0) break;
        MovieTrack* t = &c->tracks[ti];
        t->flags |= TRACK_SELECTED | TRACK_AUTO;
        t->motion = (uint8_t)motion;
        t->pattern_px = pattern_px;
        if (search_px > 0) t->search_px = search_px;
        clip_marker_square_corners(c, &t->markers[0], pattern_px);
        TrackMarker m = t->markers[0];
        for (int j = 1; j < r->n; j++) {
            m.frame = r->o[j].frame;
            clip_px_to_norm(c, r->o[j].x * (float)scale, r->o[j].y * (float)scale, m.pos);
            m.flags = MARKER_TRACKED;
            m.correlation = 1.0f;
            clip_track_set_marker(t, &m);
        }
        st.tracked += r->n - 1;
        int last = r->o[r->n - 1].frame;
        if (last < f1) {
            m.frame = last + 1;
            m.flags = MARKER_TRACKED | MARKER_DISABLED;
            clip_track_set_marker(t, &m);
        }
        made++;
    }
    for (int i = 0; i < k.nres; i++) free(k.res[i].o);
    for (int i = 0; i < k.npt; i++) free(k.pt[i].o);
    free(k.res);
    free(k.pt);
    free(k.nx);
    free(k.ny);
    free(k.ok);
    free(k.flag);
    st.seconds = tl_time_seconds() - t0;
    if (stats) *stats = st;
    return made;
}

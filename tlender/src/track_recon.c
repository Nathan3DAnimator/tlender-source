// Reconstruction of the tracked scene: plane sweep stereo with semi-global aggregation, multi-view consistency, TSDF
// fusion with hole filling, surface nets, cleanup, colors blended from the views (track_recon.h).
#include "track_recon.h"

#include "artake.h"
#include "artake_scene.h"

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "material.h"
#include "mesh.h"
#include "mesh_attr.h"
#include "nodes.h"
#include "kernel/kernel_svm_types.h"
#include "platform.h"
#include "scene.h"
#include "tasks.h"
#include "track_internal.h"
#include "track_scene.h"

void recon_settings_quality(ReconSettings* s, int quality) {
    static const struct {
        int keyframes, width, planes, neighbors, grid;
    } q[RECON_QUALITY_COUNT] = {
        { 10, 320, 64, 4, 128 },  // draft
        { 16, 400, 96, 5, 200 },  // medium
        { 24, 512, 128, 6, 280 }, // high
        { 36, 640, 160, 8, 360 }, // maximum
    };
    if (quality < 0) quality = 0;
    if (quality >= RECON_QUALITY_COUNT) quality = RECON_QUALITY_COUNT - 1;
    s->quality = quality;
    s->keyframes = q[quality].keyframes;
    s->width = q[quality].width;
    s->depth_planes = q[quality].planes;
    s->neighbors = q[quality].neighbors;
    s->grid = q[quality].grid;
}

void recon_settings_default(ReconSettings* s) {
    memset(s, 0, sizeof *s);
    recon_settings_quality(s, RECON_MEDIUM);
    s->min_ncc = 0.2f;
    s->smooth = 2;
    s->fill_holes = 2;
    s->clean = 1.0f;
    s->min_views = 2;
    s->colors = true;
    s->catcher = true;
    s->arcore_depth = true;
}

// --- Views: undistorted, reduced frames with their cameras ---------------------------------------------------------

typedef struct View {
    int frame;
    int w, h;
    double f, cx, cy;      // pinhole of the reduced, undistorted image
    double R[9];
    dvec3 t, C;
    float* gray;           // w * h
    float* rgb;            // w * h * 3 (linear)
} View;

static void view_free(View* v) {
    free(v->gray);
    free(v->rgb);
    memset(v, 0, sizeof *v);
}

typedef struct ViewJob {
    MovieClip* c;
    View* v;
    const float* lin;
    int lw, lh;
    float f, cx, cy;   // full resolution lens
} ViewJob;

static void bilinear3(const float* img, int w, int h, float x, float y, float* out) {
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x > (float)(w - 1)) x = (float)(w - 1);
    if (y > (float)(h - 1)) y = (float)(h - 1);
    int x0 = (int)x, y0 = (int)y;
    int x1 = x0 + 1 < w ? x0 + 1 : x0, y1 = y0 + 1 < h ? y0 + 1 : y0;
    float fx = x - (float)x0, fy = y - (float)y0;
    const float* a = img + ((size_t)y0 * w + x0) * 3;
    const float* b = img + ((size_t)y0 * w + x1) * 3;
    const float* c = img + ((size_t)y1 * w + x0) * 3;
    const float* d = img + ((size_t)y1 * w + x1) * 3;
    for (int k = 0; k < 3; k++) {
        float top = a[k] + (b[k] - a[k]) * fx, bot = c[k] + (d[k] - c[k]) * fx;
        out[k] = top + (bot - top) * fy;
    }
}

static void view_row(void* arg, int y) {
    ViewJob* j = arg;
    View* v = j->v;
    for (int x = 0; x < v->w; x++) {
        float acc[3] = { 0, 0, 0 };
        // 2x2 supersamples of the pixel's footprint (the frame is reduced several times)
        for (int sy = 0; sy < 2; sy++)
            for (int sx = 0; sx < 2; sx++) {
                double ox = (x + 0.25 + 0.5 * sx), oy = (y + 0.25 + 0.5 * sy);
                float xn = (float)((ox - v->cx) / v->f), yn = (float)((oy - v->cy) / v->f);
                float px, py;
                clip_distort(&j->c->camera, j->f, j->cx, j->cy, xn, yn, &px, &py);
                float s[3];
                bilinear3(j->lin, j->lw, j->lh, px - 0.5f, py - 0.5f, s);
                acc[0] += s[0], acc[1] += s[1], acc[2] += s[2];
            }
        float* o = v->rgb + ((size_t)y * v->w + x) * 3;
        o[0] = acc[0] * 0.25f, o[1] = acc[1] * 0.25f, o[2] = acc[2] * 0.25f;
        v->gray[(size_t)y * v->w + x] = sqrtf(fmaxf(0.0f, 0.2126f * o[0] + 0.7152f * o[1] + 0.0722f * o[2]));
    }
}

static bool view_make(MovieClip* c, int frame, int width, View* v) {
    memset(v, 0, sizeof *v);
    const ReconCamera* rc = clip_object_camera(&c->objects[0], frame);
    if (!rc) return false;
    int lw, lh;
    const float* lin = clip_linear_acquire(c, frame, &lw, &lh);
    if (!lin) return false;
    float scale = (float)width / (float)lw;
    if (scale > 1) scale = 1;
    v->frame = frame;
    v->w = (int)(lw * scale + 0.5f);
    v->h = (int)(lh * scale + 0.5f);
    float f = clip_focal_px(c), cx, cy;
    clip_principal(c, &cx, &cy);
    v->f = f * scale;
    v->cx = cx * scale, v->cy = cy * scale;
    for (int k = 0; k < 9; k++) v->R[k] = rc->R[k];
    v->t = dv3(rc->t.x, rc->t.y, rc->t.z);
    v->C = dv3_scale(m3t_mul_v(v->R, v->t), -1);
    v->gray = malloc(sizeof(float) * (size_t)v->w * v->h);
    v->rgb = malloc(sizeof(float) * 3 * (size_t)v->w * v->h);
    if (!v->gray || !v->rgb) {
        clip_linear_release(c, lin);
        view_free(v);
        return false;
    }
    ViewJob j = { c, v, lin, lw, lh, f, cx, cy };
    tl_parallel_for(v->h, view_row, &j);
    clip_linear_release(c, lin);
    return true;
}

static inline float sample1(const float* img, int w, int h, float x, float y, bool* ok) {
    if (x < 0 || y < 0 || x > (float)(w - 1) || y > (float)(h - 1)) {
        *ok = false;
        return 0;
    }
    int x0 = (int)x, y0 = (int)y;
    int x1 = x0 + 1 < w ? x0 + 1 : x0, y1 = y0 + 1 < h ? y0 + 1 : y0;
    float fx = x - (float)x0, fy = y - (float)y0;
    const float* r0 = img + (size_t)y0 * w;
    const float* r1 = img + (size_t)y1 * w;
    float a = r0[x0] + (r0[x1] - r0[x0]) * fx, b = r1[x0] + (r1[x1] - r1[x0]) * fx;
    *ok = true;
    return a + (b - a) * fy;
}

// The views of the solved frames, made when first asked (the references and the neighbors they pick).
typedef struct ViewSet {
    MovieClip* c;
    int n;          // the camera object's solved frames
    View* v;        // n, w 0 until made
    bool* tried;
    int width;
} ViewSet;

static const View* viewset_get(ViewSet* vs, int i) {
    if (i < 0 || i >= vs->n) return NULL;
    if (!vs->tried[i]) {
        vs->tried[i] = true;
        view_make(vs->c, vs->c->objects[0].cams[i].frame, vs->width, &vs->v[i]);
    }
    return vs->v[i].gray ? &vs->v[i] : NULL;
}

static dvec3 cam_center_of(const ReconCamera* rc) {
    double R[9];
    for (int k = 0; k < 9; k++) R[k] = rc->R[k];
    return dv3_scale(m3t_mul_v(R, dv3(rc->t.x, rc->t.y, rc->t.z)), -1);
}

// --- Plane sweep with semi-global aggregation -------------------------------------------------------------------

#define NCC_R 3 // 7x7 window
#define MAX_PLANES 256

typedef struct Sweep {
    const View* ref;
    const View* const* nb;
    int nnb, keep;            // neighbors, and how many of the best costs are averaged (occlusions)
    int D;
    double inv_near, inv_far; // inverse depths of the first and last planes
    float* cost;              // P x D (pixel-major)
    float* isum;              // ref box sums: I, I^2 (P each)
    float* isq;
    int P;
} Sweep;

// Box sum of radius NCC_R (separable, clamped at the border) of src into dst (tmp: scratch).
static void box(const float* src, float* dst, float* tmp, int w, int h) {
    for (int y = 0; y < h; y++) {
        const float* s = src + (size_t)y * w;
        float* t = tmp + (size_t)y * w;
        float acc = 0;
        for (int x = -NCC_R; x <= NCC_R; x++) acc += s[x < 0 ? 0 : (x >= w ? w - 1 : x)];
        for (int x = 0; x < w; x++) {
            t[x] = acc;
            int xo = x - NCC_R, xi = x + NCC_R + 1;
            acc += s[xi >= w ? w - 1 : xi] - s[xo < 0 ? 0 : xo];
        }
    }
    for (int x = 0; x < w; x++) {
        float acc = 0;
        for (int y = -NCC_R; y <= NCC_R; y++) acc += tmp[(size_t)(y < 0 ? 0 : (y >= h ? h - 1 : y)) * w + x];
        for (int y = 0; y < h; y++) {
            dst[(size_t)y * w + x] = acc;
            int yo = y - NCC_R, yi = y + NCC_R + 1;
            acc += tmp[(size_t)(yi >= h ? h - 1 : yi) * w + x] - tmp[(size_t)(yo < 0 ? 0 : yo) * w + x];
        }
    }
}

// One plane: the ZNCC cost (1 - ncc, 0..2) against each neighbor, the mean of the best `keep` per pixel.
static void sweep_plane(void* arg, int d) {
    Sweep* S = arg;
    const View* r = S->ref;
    int w = r->w, h = r->h, P = S->P;
    float* buf = malloc(sizeof(float) * (size_t)P * 9);
    float* best = malloc(sizeof(float) * (size_t)P * 4); // the 4 lowest costs per pixel, sorted
    if (!buf || !best) {
        for (int p = 0; p < P; p++) S->cost[(size_t)p * S->D + d] = 2;
        free(buf), free(best);
        return;
    }
    float *W = buf, *W2 = buf + P, *IW = buf + 2 * P, *M = buf + 3 * P;
    float *sW = buf + 4 * P, *sW2 = buf + 5 * P, *sIW = buf + 6 * P, *sM = buf + 7 * P, *tmp = buf + 8 * P;
    double u = (double)d / (S->D - 1);
    double inv = S->inv_near + (S->inv_far - S->inv_near) * u;
    double depth = 1.0 / inv;
    for (size_t p = 0; p < (size_t)P * 4; p++) best[p] = 2;
    const float area = (float)((2 * NCC_R + 1) * (2 * NCC_R + 1));
    for (int k = 0; k < S->nnb; k++) {
        const View* n = S->nb[k];
        double Rrel[9], Rt[9];
        m3_transpose(r->R, Rt);
        m3_mul(n->R, Rt, Rrel);
        dvec3 trel = dv3_sub(n->t, m3_mul_v(Rrel, r->t));
        for (int y = 0; y < h; y++) {
            double yn = (y + 0.5 - r->cy) / r->f;
            for (int x = 0; x < w; x++) {
                double xn = (x + 0.5 - r->cx) / r->f;
                dvec3 X = dv3(xn * depth, yn * depth, depth);
                dvec3 Xn = dv3_add(m3_mul_v(Rrel, X), trel);
                size_t p = (size_t)y * w + x;
                float val = 0;
                bool ok = Xn.z > 1e-6;
                if (ok)
                    val = sample1(n->gray, n->w, n->h, (float)(n->f * Xn.x / Xn.z + n->cx - 0.5),
                                  (float)(n->f * Xn.y / Xn.z + n->cy - 0.5), &ok);
                float I = r->gray[p];
                W[p] = ok ? val : 0;
                W2[p] = ok ? val * val : 0;
                IW[p] = ok ? I * val : 0;
                M[p] = ok ? 1.0f : 0.0f;
            }
        }
        box(W, sW, tmp, w, h);
        box(W2, sW2, tmp, w, h);
        box(IW, sIW, tmp, w, h);
        box(M, sM, tmp, w, h);
        for (int p = 0; p < P; p++) {
            float c = 2;
            float n = sM[p];
            if (n > 0.8f * area) {
                // the reference sums over the same window (all valid: the reference covers itself)
                float sI = S->isum[p] * (n / area), sI2 = S->isq[p] * (n / area); // approximate on partial windows
                float vi = sI2 - sI * sI / n, vw = sW2[p] - sW[p] * sW[p] / n;
                float cov = sIW[p] - sI * sW[p] / n;
                if (vi > 1e-6f && vw > 1e-6f) c = 1.0f - cov / sqrtf(vi * vw);
            }
            float* b = best + (size_t)p * 4;
            for (int q = 0; q < 4; q++)
                if (c < b[q]) {
                    for (int z = 3; z > q; z--) b[z] = b[z - 1];
                    b[q] = c;
                    break;
                }
        }
    }
    int keep = S->keep < 1 ? 1 : S->keep > 4 ? 4 : S->keep;
    for (int p = 0; p < P; p++) {
        float s = 0;
        for (int q = 0; q < keep; q++) s += best[(size_t)p * 4 + q];
        S->cost[(size_t)p * S->D + d] = s / (float)keep;
    }
    free(best);
    free(buf);
}

// Semi-global matching (Hirschmüller): the costs summed along 8 directions with a small penalty for a one-plane step
// and a larger one (lower across an image edge) for a jump; textureless areas take the depth of their surroundings.
typedef struct Sgm {
    const float* C;
    float* S;
    const float* gray;
    int w, h, D;
    float P1, P2;
    int dx, dy;  // the family's direction
} Sgm;

static void sgm_walk(Sgm* g, int x, int y, int dx, int dy) {
    float La[MAX_PLANES], Lb[MAX_PLANES];
    float *Lp = La, *Lc = Lb;
    int D = g->D;
    size_t p = (size_t)y * g->w + x;
    const float* c = g->C + p * D;
    float* s = g->S + p * D;
    float mprev = FLT_MAX;
    for (int d = 0; d < D; d++) Lp[d] = c[d], s[d] += c[d], mprev = fminf(mprev, c[d]);
    float gprev = g->gray[p];
    for (x += dx, y += dy; x >= 0 && y >= 0 && x < g->w && y < g->h; x += dx, y += dy) {
        p = (size_t)y * g->w + x;
        c = g->C + p * D;
        s = g->S + p * D;
        float gi = g->gray[p];
        float P2 = g->P2 / (1.0f + 12.0f * fabsf(gi - gprev));
        if (P2 < g->P1 * 1.5f) P2 = g->P1 * 1.5f;
        gprev = gi;
        float jump = mprev + P2, m = FLT_MAX;
        for (int d = 0; d < D; d++) {
            float v = Lp[d];
            if (d > 0 && Lp[d - 1] + g->P1 < v) v = Lp[d - 1] + g->P1;
            if (d + 1 < D && Lp[d + 1] + g->P1 < v) v = Lp[d + 1] + g->P1;
            if (jump < v) v = jump;
            v = c[d] + v - mprev;
            Lc[d] = v;
            s[d] += v;
            if (v < m) m = v;
        }
        mprev = m;
        float* t = Lp;
        Lp = Lc, Lc = t;
    }
}

// One line of a family, walked both ways: line i starts on the top row (x = i) or on the side column.
static void sgm_line(void* arg, int i) {
    Sgm* g = arg;
    int w = g->w, h = g->h, dx = g->dx, dy = g->dy;
    int x, y;
    if (dy == 0) x = 0, y = i;                                   // rows
    else if (dx == 0) x = i, y = 0;                              // columns
    else if (i < w) x = i, y = 0;                                // diagonals from the top row
    else x = dx > 0 ? 0 : w - 1, y = i - w + 1;                  // ... and from the side
    int ex = x, ey = y;
    while (ex + dx >= 0 && ex + dx < w && ey + dy >= 0 && ey + dy < h) ex += dx, ey += dy;
    sgm_walk(g, x, y, dx, dy);
    sgm_walk(g, ex, ey, -dx, -dy);
}

static void sgm(const float* C, float* S, const float* gray, int w, int h, int D) {
    memset(S, 0, sizeof(float) * (size_t)w * h * D);
    static const int dirs[4][2] = { { 1, 0 }, { 0, 1 }, { 1, 1 }, { -1, 1 } };
    for (int k = 0; k < 4; k++) {
        Sgm g = { C, S, gray, w, h, D, 0.04f, 0.45f, dirs[k][0], dirs[k][1] };
        int lines = dirs[k][1] == 0 ? h : dirs[k][0] == 0 ? w : w + h - 1;
        tl_parallel_for(lines, sgm_line, &g);
    }
}

// Removes the small islands of a depth map (4-connected regions of depths within 3% of their neighbor's).
static void remove_speckles(float* depth, int w, int h, int min_size) {
    int P = w * h;
    int* label = calloc((size_t)P, sizeof(int));
    int* stack = malloc(sizeof(int) * (size_t)P);
    int* region = malloc(sizeof(int) * (size_t)P);
    if (!label || !stack || !region) {
        free(label), free(stack), free(region);
        return;
    }
    for (int s = 0; s < P; s++) {
        if (label[s] || depth[s] <= 0) continue;
        int top = 0, n = 0;
        stack[top++] = s;
        label[s] = 1;
        while (top) {
            int p = stack[--top];
            region[n++] = p;
            int x = p % w, y = p / w;
            int nb[4] = { x > 0 ? p - 1 : -1, x + 1 < w ? p + 1 : -1, y > 0 ? p - w : -1, y + 1 < h ? p + w : -1 };
            for (int k = 0; k < 4; k++) {
                int q = nb[k];
                if (q < 0 || label[q] || depth[q] <= 0) continue;
                if (fabsf(depth[q] - depth[p]) > 0.03f * depth[p]) continue;
                label[q] = 1;
                stack[top++] = q;
            }
        }
        if (n < min_size)
            for (int i = 0; i < n; i++) depth[region[i]] = 0;
    }
    free(label), free(stack), free(region);
}

// Depth map of a reference (0 = unknown), w x h of the view.
static bool depth_from_sweep(const View* ref, const View* const* nb, int nnb, int D, double dnear, double dfar,
                             float min_ncc, float* depth) {
    int P = ref->w * ref->h;
    if (D > MAX_PLANES) D = MAX_PLANES;
    if (D < 8) D = 8;
    Sweep S = { ref, nb, nnb, (nnb + 1) / 2, D, 1.0 / dnear, 1.0 / dfar, NULL, NULL, NULL, P };
    S.cost = malloc(sizeof(float) * (size_t)D * P);
    float* agg = malloc(sizeof(float) * (size_t)D * P);
    S.isum = malloc(sizeof(float) * (size_t)P);
    S.isq = malloc(sizeof(float) * (size_t)P);
    float* tmp = malloc(sizeof(float) * (size_t)P);
    float* sq = malloc(sizeof(float) * (size_t)P);
    bool ok = S.cost && agg && S.isum && S.isq && tmp && sq;
    if (ok) {
        box(ref->gray, S.isum, tmp, ref->w, ref->h);
        for (int p = 0; p < P; p++) sq[p] = ref->gray[p] * ref->gray[p];
        box(sq, S.isq, tmp, ref->w, ref->h);
        tl_parallel_for(D, sweep_plane, &S);
        sgm(S.cost, agg, ref->gray, ref->w, ref->h, D);
        const float area = (float)((2 * NCC_R + 1) * (2 * NCC_R + 1));
        for (int p = 0; p < P; p++) {
            const float* a = agg + (size_t)p * D;
            int b = 0;
            for (int d = 1; d < D; d++)
                if (a[d] < a[b]) b = d;
            float second = FLT_MAX;
            for (int d = 0; d < D; d++)
                if (abs(d - b) > 1 && a[d] < second) second = a[d];
            float var = S.isq[p] / area - (S.isum[p] / area) * (S.isum[p] / area);
            float raw = S.cost[(size_t)p * D + b];
            // a match good enough on its own, a clear winner after the aggregation, inside the range, some texture
            bool good = 1.0f - raw >= min_ncc && a[b] < second * 0.97f && b > 0 && b < D - 1 && var > 4e-5f;
            if (!good) {
                depth[p] = 0;
                continue;
            }
            float cm = a[b - 1], cp = a[b + 1], bc = a[b];
            float den = cm - 2 * bc + cp;
            float off = den > 1e-9f ? 0.5f * (cm - cp) / den : 0;
            if (off > 0.5f) off = 0.5f;
            if (off < -0.5f) off = -0.5f;
            double u = ((double)b + off) / (D - 1);
            double inv = S.inv_near + (S.inv_far - S.inv_near) * u;
            depth[p] = inv > 1e-12 ? (float)(1.0 / inv) : 0;
        }
        int min_size = P / 600 > 24 ? P / 600 : 24;
        remove_speckles(depth, ref->w, ref->h, min_size);
    }
    free(S.cost), free(agg), free(S.isum), free(S.isq), free(tmp), free(sq);
    return ok;
}

// The depths of the bundles a view sees (inside its frame): near and far planes (percentiles, widened).
static bool depth_range(const MovieClip* c, const View* v, double* dnear, double* dfar) {
    float* d = malloc(sizeof(float) * (size_t)(c->track_count + 1));
    int n = 0;
    for (int pass = 0; d && pass < 2 && n < 8; pass++) {
        n = 0;
        for (int i = 0; i < c->track_count; i++) {
            const MovieTrack* t = &c->tracks[i];
            if (t->object != 0 || !(t->flags & TRACK_HAS_BUNDLE)) continue;
            dvec3 Xc = dv3_add(m3_mul_v(v->R, dv3(t->bundle.x, t->bundle.y, t->bundle.z)), v->t);
            if (Xc.z <= 0) continue;
            if (pass == 0) { // first the ones in the frame (with a margin)
                double px = v->f * Xc.x / Xc.z + v->cx, py = v->f * Xc.y / Xc.z + v->cy;
                if (px < -0.1 * v->w || py < -0.1 * v->h || px > 1.1 * v->w || py > 1.1 * v->h) continue;
            }
            d[n++] = (float)Xc.z;
        }
    }
    if (n < 4) {
        free(d);
        return false;
    }
    for (int i = 1; i < n; i++) {
        float x = d[i];
        int k = i - 1;
        while (k >= 0 && d[k] > x) d[k + 1] = d[k], k--;
        d[k + 1] = x;
    }
    *dnear = d[n / 50] * 0.6;
    *dfar = d[n - 1 - n / 50] * 1.6;
    free(d);
    return *dfar > *dnear;
}

static double median_depth(const MovieClip* c, const View* v) {
    double dn, df;
    if (!depth_range(c, v, &dn, &df)) return 1;
    return sqrt(dn / 0.6 * df / 1.6);
}

// The neighbors of a reference among every solved frame: a baseline near 7 degrees at the scene's depth (at least 1),
// looking the same way, spread (two neighbors at least 1.5 degrees apart). Indices into the camera list.
static int pick_neighbors(const MovieClip* c, int ref, const View* rv, double depth, int want, int* out) {
    const TrackObject* o = &c->objects[0];
    dvec3 fr = dv3(rv->R[6], rv->R[7], rv->R[8]);
    int n = o->cam_count;
    double* score = malloc(sizeof(double) * (size_t)(n + 1));
    int* idx = malloc(sizeof(int) * (size_t)(n + 1));
    dvec3* cen = malloc(sizeof(dvec3) * (size_t)(n + 1));
    int m = 0;
    for (int i = 0; score && idx && cen && i < n; i++) {
        if (i == ref) continue;
        const ReconCamera* rc = &o->cams[i];
        dvec3 fi = dv3(rc->R[6], rc->R[7], rc->R[8]);
        double cosv = dv3_dot(fr, fi);
        if (cosv < 0.75) continue;
        dvec3 C = cam_center_of(rc);
        double base = dv3_len(dv3_sub(C, rv->C)) / depth * 180.0 / M_PI; // degrees
        if (base < 1.0) continue;
        score[m] = fabs(base - 7.0) + (1 - cosv) * 30.0, idx[m] = i, cen[i] = C;
        m++;
    }
    // best first (insertion: a few hundred at most)
    for (int a = 1; a < m; a++) {
        double s = score[a];
        int k = idx[a], b = a - 1;
        while (b >= 0 && score[b] > s) score[b + 1] = score[b], idx[b + 1] = idx[b], b--;
        score[b + 1] = s, idx[b + 1] = k;
    }
    int got = 0;
    for (int pass = 0; pass < 2 && got < want; pass++)
        for (int a = 0; a < m && got < want; a++) {
            bool close = false, dup = false;
            for (int g = 0; g < got; g++) {
                dup |= out[g] == idx[a];
                close |= dv3_len(dv3_sub(cen[idx[a]], cen[out[g]])) / depth * 180.0 / M_PI < 1.5;
            }
            if (dup || (close && pass == 0)) continue; // the second pass fills up with the close ones
            out[got++] = idx[a];
        }
    free(score), free(idx), free(cen);
    return got;
}

// --- Multi-view consistency ----------------------------------------------------------------------------------------

typedef struct Consist {
    const View* const* refs;
    float* const* depths;   // in
    float** kept;           // out
    const double* inv_step; // per reference: the planes' inverse depth step
    int nr, min_views;
    int* rows;              // prefix sums of the references' rows
} Consist;

// A depth stays when enough other depth maps see the same point (their depth there within the planes' precision).
static void consist_row(void* arg, int item) {
    Consist* K = arg;
    int r = 0;
    while (r + 1 < K->nr && K->rows[r + 1] <= item) r++;
    int y = item - K->rows[r];
    const View* V = K->refs[r];
    const float* dm = K->depths[r];
    float* out = K->kept[r];
    if (!dm || !out) return;
    for (int x = 0; x < V->w; x++) {
        size_t p = (size_t)y * V->w + x;
        float d = dm[p];
        out[p] = 0;
        if (d <= 0) continue;
        dvec3 Xc = dv3((x + 0.5 - V->cx) / V->f * d, (y + 0.5 - V->cy) / V->f * d, d);
        dvec3 X = m3t_mul_v(V->R, dv3_sub(Xc, V->t));
        int agree = 0;
        for (int j = 0; j < K->nr && agree < K->min_views; j++) {
            if (j == r || !K->depths[j]) continue;
            const View* U = K->refs[j];
            dvec3 Y = dv3_add(m3_mul_v(U->R, X), U->t);
            if (Y.z <= 1e-6) continue;
            int px = (int)(U->f * Y.x / Y.z + U->cx), py = (int)(U->f * Y.y / Y.z + U->cy);
            if (px < 0 || py < 0 || px >= U->w || py >= U->h) continue;
            float dj = K->depths[j][(size_t)py * U->w + px];
            if (dj <= 0) continue;
            double tol = fmax(0.01, 2.0 * Y.z * K->inv_step[j]);
            agree += fabs(Y.z - dj) < tol * dj;
        }
        if (agree >= K->min_views) out[p] = d;
    }
}

// --- TSDF and surface nets --------------------------------------------------------------------------------------

typedef struct Tsdf {
    int nx, ny, nz;
    double org[3], vox;
    float* d;   // signed distance / trunc
    float* w;   // views that saw it (0: unknown)
    double trunc;
    const View* const* views;
    float* const* depths;
    int nv;
} Tsdf;

static void tsdf_slice(void* arg, int k) {
    Tsdf* T = arg;
    for (int j = 0; j < T->ny; j++)
        for (int i = 0; i < T->nx; i++) {
            size_t id = ((size_t)k * T->ny + j) * T->nx + i;
            dvec3 X = dv3(T->org[0] + (i + 0.5) * T->vox, T->org[1] + (j + 0.5) * T->vox, T->org[2] + (k + 0.5) * T->vox);
            double sum = 0;
            int cnt = 0;
            for (int v = 0; v < T->nv; v++) {
                const View* V = T->views[v];
                if (!T->depths[v]) continue;
                dvec3 Xc = dv3_add(m3_mul_v(V->R, X), V->t);
                if (Xc.z <= 1e-6) continue;
                int px = (int)(V->f * Xc.x / Xc.z + V->cx), py = (int)(V->f * Xc.y / Xc.z + V->cy);
                if (px < 0 || py < 0 || px >= V->w || py >= V->h) continue;
                float dm = T->depths[v][(size_t)py * V->w + px];
                if (dm <= 0) continue;
                double sdf = dm - Xc.z;
                if (sdf < -T->trunc) continue; // behind the surface this view saw: no evidence
                double val = sdf / T->trunc;
                if (val > 1) val = 1;
                sum += val;
                cnt++;
            }
            T->d[id] = cnt ? (float)(sum / cnt) : 1.0f;
            T->w[id] = (float)cnt;
        }
}

// Closes small holes: an unknown voxel next to known ones (at least 3 of its 6 neighbors) takes their mean distance,
// one voxel per pass (min_w: the weight it gets, enough for the surface).
static void tsdf_fill(Tsdf* T, int passes, float min_w) {
    size_t n = (size_t)T->nx * T->ny * T->nz;
    float* nd = malloc(sizeof(float) * n);
    float* nw = malloc(sizeof(float) * n);
    for (int pass = 0; nd && nw && pass < passes; pass++) {
        memcpy(nd, T->d, sizeof(float) * n);
        memcpy(nw, T->w, sizeof(float) * n);
        int filled = 0;
        for (int k = 1; k < T->nz - 1; k++)
            for (int j = 1; j < T->ny - 1; j++)
                for (int i = 1; i < T->nx - 1; i++) {
                    size_t id = ((size_t)k * T->ny + j) * T->nx + i;
                    if (T->w[id] >= min_w) continue;
                    size_t nb[6] = { id - 1, id + 1, id - T->nx, id + T->nx, id - (size_t)T->nx * T->ny,
                                     id + (size_t)T->nx * T->ny };
                    float s = 0;
                    int c = 0;
                    bool band = false;
                    for (int q = 0; q < 6; q++)
                        if (T->w[nb[q]] >= min_w) s += T->d[nb[q]], c++, band |= T->d[nb[q]] < 0.999f;
                    if (c < 3 || !band) continue;
                    nd[id] = s / (float)c;
                    nw[id] = min_w;
                    filled++;
                }
        memcpy(T->d, nd, sizeof(float) * n);
        memcpy(T->w, nw, sizeof(float) * n);
        if (!filled) break;
    }
    free(nd), free(nw);
}

typedef struct MeshBuf {
    double* p;  // 3 per vertex
    int nv, cap;
    int* q;     // 4 per quad
    int nq, qcap;
} MeshBuf;

static bool mb_vert(MeshBuf* m, double x, double y, double z) {
    if (m->nv == m->cap) {
        int nc = m->cap ? m->cap * 2 : 4096;
        double* np = realloc(m->p, sizeof(double) * 3 * (size_t)nc);
        if (!np) return false;
        m->p = np;
        m->cap = nc;
    }
    m->p[m->nv * 3] = x, m->p[m->nv * 3 + 1] = y, m->p[m->nv * 3 + 2] = z;
    m->nv++;
    return true;
}

static bool mb_quad(MeshBuf* m, int a, int b, int c, int d) {
    if (m->nq == m->qcap) {
        int nc = m->qcap ? m->qcap * 2 : 4096;
        int* nq = realloc(m->q, sizeof(int) * 4 * (size_t)nc);
        if (!nq) return false;
        m->q = nq;
        m->qcap = nc;
    }
    m->q[m->nq * 4] = a, m->q[m->nq * 4 + 1] = b, m->q[m->nq * 4 + 2] = c, m->q[m->nq * 4 + 3] = d;
    m->nq++;
    return true;
}

static bool surface_nets(const Tsdf* T, float min_w, MeshBuf* out) {
    int nx = T->nx, ny = T->ny, nz = T->nz;
    size_t ncell = (size_t)(nx - 1) * (ny - 1) * (nz - 1);
    int* cv = malloc(sizeof(int) * ncell);
    if (!cv) return false;
#define V(i, j, k) (((size_t)(k) * ny + (j)) * nx + (i))
#define CELL(i, j, k) (((size_t)(k) * (ny - 1) + (j)) * (nx - 1) + (i))
    for (int k = 0; k < nz - 1; k++)
        for (int j = 0; j < ny - 1; j++)
            for (int i = 0; i < nx - 1; i++) {
                size_t c = CELL(i, j, k);
                cv[c] = -1;
                float val[8];
                bool ok = true;
                int neg = 0;
                for (int q = 0; q < 8; q++) {
                    size_t id = V(i + (q & 1), j + ((q >> 1) & 1), k + ((q >> 2) & 1));
                    if (T->w[id] < min_w) ok = false;
                    val[q] = T->d[id];
                    neg += val[q] < 0;
                }
                if (!ok || neg == 0 || neg == 8) continue;
                // mean of the edge crossings
                static const int E[12][2] = { { 0, 1 }, { 2, 3 }, { 4, 5 }, { 6, 7 }, { 0, 2 }, { 1, 3 },
                                              { 4, 6 }, { 5, 7 }, { 0, 4 }, { 1, 5 }, { 2, 6 }, { 3, 7 } };
                double sx = 0, sy = 0, sz = 0;
                int m = 0;
                for (int e = 0; e < 12; e++) {
                    float a = val[E[e][0]], b = val[E[e][1]];
                    if ((a < 0) == (b < 0)) continue;
                    double t = a / (a - b);
                    int qa = E[e][0], qb = E[e][1];
                    double ax = qa & 1, ay = (qa >> 1) & 1, az = (qa >> 2) & 1;
                    double bx = qb & 1, by = (qb >> 1) & 1, bz = (qb >> 2) & 1;
                    sx += ax + (bx - ax) * t, sy += ay + (by - ay) * t, sz += az + (bz - az) * t;
                    m++;
                }
                cv[c] = out->nv;
                if (!mb_vert(out, T->org[0] + (i + 0.5 + sx / m) * T->vox, T->org[1] + (j + 0.5 + sy / m) * T->vox,
                             T->org[2] + (k + 0.5 + sz / m) * T->vox)) {
                    free(cv);
                    return false;
                }
            }
    // quads across the sign-changing grid edges
    for (int k = 1; k < nz - 1; k++)
        for (int j = 1; j < ny - 1; j++)
            for (int i = 1; i < nx - 1; i++) {
                size_t id = V(i, j, k);
                if (T->w[id] < min_w) continue;
                bool s0 = T->d[id] < 0;
                // +x edge: cells (i, j-1..j, k-1..k)
                if (i + 1 < nx && T->w[V(i + 1, j, k)] >= min_w && (T->d[V(i + 1, j, k)] < 0) != s0) {
                    int a = cv[CELL(i, j - 1, k - 1)], b = cv[CELL(i, j, k - 1)], c = cv[CELL(i, j, k)],
                        d = cv[CELL(i, j - 1, k)];
                    if (a >= 0 && b >= 0 && c >= 0 && d >= 0) s0 ? mb_quad(out, a, b, c, d) : mb_quad(out, d, c, b, a);
                }
                if (j + 1 < ny && T->w[V(i, j + 1, k)] >= min_w && (T->d[V(i, j + 1, k)] < 0) != s0) {
                    int a = cv[CELL(i - 1, j, k - 1)], b = cv[CELL(i - 1, j, k)], c = cv[CELL(i, j, k)],
                        d = cv[CELL(i, j, k - 1)];
                    if (a >= 0 && b >= 0 && c >= 0 && d >= 0) s0 ? mb_quad(out, a, b, c, d) : mb_quad(out, d, c, b, a);
                }
                if (k + 1 < nz && T->w[V(i, j, k + 1)] >= min_w && (T->d[V(i, j, k + 1)] < 0) != s0) {
                    int a = cv[CELL(i - 1, j - 1, k)], b = cv[CELL(i, j - 1, k)], c = cv[CELL(i, j, k)],
                        d = cv[CELL(i - 1, j, k)];
                    if (a >= 0 && b >= 0 && c >= 0 && d >= 0) s0 ? mb_quad(out, a, b, c, d) : mb_quad(out, d, c, b, a);
                }
            }
#undef V
#undef CELL
    free(cv);
    return true;
}

// Taubin smoothing over the quads' edges
static void taubin(MeshBuf* m, int passes) {
    if (passes <= 0 || m->nv == 0) return;
    int* deg = calloc((size_t)m->nv, sizeof(int));
    double* acc = malloc(sizeof(double) * 3 * (size_t)m->nv);
    if (!deg || !acc) {
        free(deg), free(acc);
        return;
    }
    for (int p = 0; p < passes * 2; p++) {
        double lam = (p & 1) ? -0.53 : 0.5;
        memset(acc, 0, sizeof(double) * 3 * (size_t)m->nv);
        memset(deg, 0, sizeof(int) * (size_t)m->nv);
        for (int q = 0; q < m->nq; q++)
            for (int e = 0; e < 4; e++) {
                int a = m->q[q * 4 + e], b = m->q[q * 4 + (e + 1) % 4];
                for (int k = 0; k < 3; k++) acc[a * 3 + k] += m->p[b * 3 + k], acc[b * 3 + k] += m->p[a * 3 + k];
                deg[a]++, deg[b]++;
            }
        for (int v = 0; v < m->nv; v++) {
            if (!deg[v]) continue;
            for (int k = 0; k < 3; k++) {
                double mean = acc[v * 3 + k] / deg[v];
                m->p[v * 3 + k] += lam * (mean - m->p[v * 3 + k]);
            }
        }
    }
    free(deg), free(acc);
}

static int uf_find(int* par, int a) {
    while (par[a] != a) a = par[a] = par[par[a]];
    return a;
}

// Noise cleanup: the connected pieces with fewer faces than `percent` of the mesh's (and than 24) are removed, then
// the vertices no face uses. Returns the faces removed.
static int remove_small_pieces(MeshBuf* m, float percent) {
    if (m->nq == 0) return 0;
    int* par = malloc(sizeof(int) * (size_t)m->nv);
    int* size = calloc((size_t)m->nv, sizeof(int));
    int* remap = malloc(sizeof(int) * (size_t)m->nv);
    if (!par || !size || !remap) {
        free(par), free(size), free(remap);
        return 0;
    }
    for (int v = 0; v < m->nv; v++) par[v] = v;
    for (int q = 0; q < m->nq; q++)
        for (int e = 1; e < 4; e++) {
            int a = uf_find(par, m->q[q * 4]), b = uf_find(par, m->q[q * 4 + e]);
            if (a != b) par[a] = b;
        }
    for (int q = 0; q < m->nq; q++) size[uf_find(par, m->q[q * 4])]++;
    int limit = (int)(percent * 0.01f * (float)m->nq);
    if (limit < 24) limit = 24;
    int nq = 0, removed = 0;
    for (int q = 0; q < m->nq; q++) {
        if (size[uf_find(par, m->q[q * 4])] < limit) {
            removed++;
            continue;
        }
        memmove(&m->q[nq * 4], &m->q[q * 4], sizeof(int) * 4);
        nq++;
    }
    if (nq == 0) { // everything small: keep it all rather than nothing
        free(par), free(size), free(remap);
        return 0;
    }
    m->nq = nq;
    for (int v = 0; v < m->nv; v++) remap[v] = -1;
    for (int q = 0; q < m->nq * 4; q++) remap[m->q[q]] = 0;
    int nv = 0;
    for (int v = 0; v < m->nv; v++) {
        if (remap[v] < 0) continue;
        remap[v] = nv;
        memmove(&m->p[nv * 3], &m->p[v * 3], sizeof(double) * 3);
        nv++;
    }
    m->nv = nv;
    for (int q = 0; q < m->nq * 4; q++) m->q[q] = remap[m->q[q]];
    free(par), free(size), free(remap);
    return removed;
}

// --- The pipeline ----------------------------------------------------------------------------------------------------

// The reference views: evenly over the solved frames.
static int pick_references(const MovieClip* c, int want, int* out) {
    const TrackObject* o = &c->objects[0];
    int n = want > 2 ? want : 3;
    if (n > o->cam_count) n = o->cam_count;
    if (n > 128) n = 128;
    for (int i = 0; i < n; i++) out[i] = n > 1 ? (int)((double)i * (o->cam_count - 1) / (n - 1) + 0.5) : 0;
    return n;
}

typedef struct ColorJob {
    const MeshBuf* mb;
    const double* nrm;
    const View* const* views;
    float* const* depths;
    int nv;
    float* col;
} ColorJob;

// A vertex's color: the views that see it (in front of what they saw), weighted by how frontal they are.
static void color_vertex(void* arg, int v) {
    ColorJob* j = arg;
    const MeshBuf* mb = j->mb;
    dvec3 X = dv3(mb->p[v * 3], mb->p[v * 3 + 1], mb->p[v * 3 + 2]);
    dvec3 n = dv3_norm(dv3(j->nrm[v * 3], j->nrm[v * 3 + 1], j->nrm[v * 3 + 2]));
    double acc[3] = { 0, 0, 0 }, wsum = 0;
    double best_w = -1;
    float best_rgb[3] = { 0.5f, 0.5f, 0.5f };
    for (int i = 0; i < j->nv; i++) {
        const View* V = j->views[i];
        dvec3 Xc = dv3_add(m3_mul_v(V->R, X), V->t);
        if (Xc.z <= 1e-6) continue;
        double px = V->f * Xc.x / Xc.z + V->cx, py = V->f * Xc.y / Xc.z + V->cy;
        if (px < 0 || py < 0 || px >= V->w || py >= V->h) continue;
        double vis = 1;
        if (j->depths[i]) { // visible: in front of what the view saw
            float dm = j->depths[i][(size_t)py * V->w + (size_t)px];
            if (dm > 0 && Xc.z > dm * 1.04) continue;
            if (dm <= 0) vis = 0.25;
        }
        double cs = fabs(dv3_dot(n, dv3_norm(dv3_sub(V->C, X))));
        double w = cs * cs * cs * cs * vis;
        float rgb[3];
        bilinear3(V->rgb, V->w, V->h, (float)(px - 0.5), (float)(py - 0.5), rgb);
        if (w > best_w) best_w = w, memcpy(best_rgb, rgb, sizeof best_rgb);
        acc[0] += w * rgb[0], acc[1] += w * rgb[1], acc[2] += w * rgb[2];
        wsum += w;
    }
    float* o = j->col + (size_t)v * 4;
    for (int k = 0; k < 3; k++) o[k] = wsum > 1e-9 ? (float)(acc[k] / wsum) : best_rgb[k];
    o[3] = 1;
}

// The box around a cloud (3 floats per point): the 0.5th and 99.5th percentiles per axis, widened 5%
static void cloud_box(const float* px, int np, double lo[3], double hi[3]) {
    for (int a = 0; np > 0 && a < 3; a++) {
        // the 0.5th and 99.5th percentiles from a histogram of 4096 bins between min and max
        float mn = FLT_MAX, mx = -FLT_MAX;
        for (int i = 0; i < np; i++) mn = fminf(mn, px[i * 3 + a]), mx = fmaxf(mx, px[i * 3 + a]);
        int* hist = calloc(4096, sizeof(int));
        if (!hist) break;
        for (int i = 0; i < np; i++) hist[(int)((px[i * 3 + a] - mn) / (mx - mn + 1e-12f) * 4095.0f)]++;
        int acc = 0, blo = 0, bhi = 4095;
        for (int b = 0; b < 4096; b++) {
            acc += hist[b];
            if (acc < np / 200) blo = b;
            if (acc < np - np / 200) bhi = b;
        }
        free(hist);
        double span = mx - mn;
        lo[a] = mn + span * blo / 4095.0;
        hi[a] = mn + span * (bhi + 1) / 4095.0;
        double pad = (hi[a] - lo[a]) * 0.05;
        lo[a] -= pad, hi[a] += pad;
    }
}

// The fused surface into the mesh: its vertices to the world (the camera's orientation), the quads, the vertex colors
// from the views (cd: what each one saw, NULL when unknown).
static void emit_mesh(const MovieClip* c, bool colors, const MeshBuf* mb, const View* const* cv, float* const* cd, int ncv,
                      Mesh* out, ReconReport* r) {
    const mat4* orient = &c->objects[0].orient;
    mesh_reset(out);
    // vertex normals (quads)
    double* nrm = calloc((size_t)mb->nv * 3, sizeof(double));
    for (int q = 0; nrm && q < mb->nq; q++) {
        const int* f = &mb->q[q * 4];
        dvec3 a = dv3(mb->p[f[0] * 3], mb->p[f[0] * 3 + 1], mb->p[f[0] * 3 + 2]);
        dvec3 b = dv3(mb->p[f[1] * 3], mb->p[f[1] * 3 + 1], mb->p[f[1] * 3 + 2]);
        dvec3 cc = dv3(mb->p[f[2] * 3], mb->p[f[2] * 3 + 1], mb->p[f[2] * 3 + 2]);
        dvec3 d = dv3(mb->p[f[3] * 3], mb->p[f[3] * 3 + 1], mb->p[f[3] * 3 + 2]);
        dvec3 n = dv3_cross(dv3_sub(cc, a), dv3_sub(d, b));
        for (int e = 0; e < 4; e++)
            nrm[f[e] * 3] += n.x, nrm[f[e] * 3 + 1] += n.y, nrm[f[e] * 3 + 2] += n.z;
    }
    for (int v = 0; v < mb->nv; v++) {
        vec3 p = v3((float)mb->p[v * 3], (float)mb->p[v * 3 + 1], (float)mb->p[v * 3 + 2]);
        mesh_add_vert(out, mat4_mul_point(*orient, p));
    }
    for (int q = 0; q < mb->nq; q++) {
        uint32_t f[4] = { (uint32_t)mb->q[q * 4], (uint32_t)mb->q[q * 4 + 1], (uint32_t)mb->q[q * 4 + 2],
                          (uint32_t)mb->q[q * 4 + 3] };
        mesh_add_face(out, f, 4);
    }
    if (colors && nrm) { // gray where no view sees it
        float* col = mesh_attr_ensure(out, "Col", MESH_ATTR_POINT, 4, true);
        ColorJob cj = { mb, nrm, cv, cd, ncv, col };
        if (col) tl_parallel_for(mb->nv, color_vertex, &cj);
        mesh_attr_changed(out, "Col");
    }
    free(nrm);
    mesh_set_smooth(out, true);
    mesh_rebuild(out);
    r->vertices = (int)out->vert_count;
    r->faces = (int)out->face_count;
}

// --- The ARCore take's depth (B5) --------------------------------------------------------------------------------
// The RealScan's rs_fuse (core/rs_fuse.c, copied and adapted): per pixel weights, a TSDF whose truncation follows the
// depth's noise and that keeps the free space the maps saw, on each map's camera in the reconstruction space
// (artake_depth_camera: the solved camera of its frame and ARCore's motion to the map). Units: the reconstruction's
// (s per meter, the alignment's scale); the noise model and the limits are in meters.

#define ARD_MIN_DEPTH 0.05 // m
#define ARD_MAX_DEPTH 4.0  // m (ARCore's depth beyond is mostly noise; the RealScan's)
#define ARD_SIGMA0 0.002   // sigma(z) = SIGMA0 + SIGMA2 z^2 (m)
#define ARD_SIGMA2 0.006
#define ARD_TRUNC_K 2.5
#define ARD_FREE_WEIGHT 0.3
// A surface needs this much evidence on its 8 corners (the RealScan's PC value, on the evidence: the sum of the
// pixels' weights, not of the noise-weighted ones; measured on the synthetic room of tests/test_artake_b5.c, 45 maps:
// 0.5 covers 99% of what the cameras see at 0.7 cm of mean error, 1 covers 95% at 0.6 cm, 2 only 64%)
#define ARD_MIN_WEIGHT 0.5f

typedef struct DFrame {
    int frame;           // the video frame (0..)
    int w, h;
    double fx, fy, cx, cy;
    double R[9], t[3];   // reconstruction -> the map's camera (reconstruction units)
    dvec3 C;
    float* z;            // reconstruction units, 0 unknown
    float* wt;
    uint8_t* edge;
    const uint8_t* conf;
} DFrame;

static inline dvec3 dframe_unproj(const DFrame* F, double x, double y, double z) {
    return dv3((x + 0.5 - F->cx) / F->fx * z, (y + 0.5 - F->cy) / F->fy * z, z);
}

static inline dvec3 dframe_world(const DFrame* F, double x, double y, double z) {
    return m3t_mul_v(F->R, dv3_sub(dframe_unproj(F, x, y, z), dv3(F->t[0], F->t[1], F->t[2])));
}

typedef struct DwJob {
    DFrame* f;
    int n, nb;
    double s;
} DwJob;

// The weight of every depth (the RealScan's dw_one): ARCore's confidence, how frontal the surface is, the depth edges
// (they do not carve free space), and whether the neighbor maps agree or see through it (a flying pixel, noise, or
// something that moved).
static void dframe_weights(void* arg, int i) {
    DwJob* J = arg;
    DFrame* F = &J->f[i];
    int w = F->w, h = F->h;
    double s = J->s;
    int nbr[32], nn = 0;
    for (int d = 1; d <= J->nb && nn < 32; d++)
        for (int sg = -1; sg <= 1 && nn < 32; sg += 2) {
            int j = i + sg * d;
            if (j < 0 || j >= J->n || !J->f[j].z) continue;
            if (dv3_len(dv3_sub(J->f[j].C, F->C)) > 1.0 * s) continue;
            nbr[nn++] = j;
        }
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            size_t k = (size_t)y * w + x;
            float z = F->z[k];
            F->wt[k] = 0;
            F->edge[k] = 0;
            if (!(z > 0)) continue;
            float cf = F->conf ? F->conf[k] / 255.0f : 0.5f;
            float wc = 0.25f + 0.75f * cf;
            float zl = x > 0 ? F->z[k - 1] : 0, zr = x < w - 1 ? F->z[k + 1] : 0;
            float zu = y > 0 ? F->z[k - w] : 0, zd = y < h - 1 ? F->z[k + w] : 0;
            float lim = (float)(0.03 * z + 0.008 * s);
            bool all = zl > 0 && zr > 0 && zu > 0 && zd > 0;
            bool edge = !all || fabsf(zl - z) > lim || fabsf(zr - z) > lim || fabsf(zu - z) > lim || fabsf(zd - z) > lim;
            float wa = 0.5f;
            if (all) {
                dvec3 t1 = dv3_sub(dframe_unproj(F, x + 1.0, y, zr), dframe_unproj(F, x - 1.0, y, zl));
                dvec3 t2 = dv3_sub(dframe_unproj(F, x, y + 1.0, zd), dframe_unproj(F, x, y - 1.0, zu));
                dvec3 nr = dv3_norm(dv3_cross(t1, t2)), ray = dv3_norm(dframe_unproj(F, x, y, z));
                wa = fmaxf(0.15f, (float)fabs(dv3_dot(nr, ray)));
            }
            dvec3 Xw = dframe_world(F, x, y, z);
            int agree = 0, viol = 0;
            for (int q = 0; q < nn; q++) {
                const DFrame* G = &J->f[nbr[q]];
                dvec3 g = dv3_add(m3_mul_v(G->R, Xw), dv3(G->t[0], G->t[1], G->t[2]));
                if (g.z < 0.05 * s) continue;
                int u = (int)floor(G->fx * g.x / g.z + G->cx), v = (int)floor(G->fy * g.y / g.z + G->cy);
                if (u < 0 || v < 0 || u >= G->w || v >= G->h) continue;
                float zj = G->z[(size_t)v * G->w + u];
                if (!(zj > 0)) continue;
                double tol = 0.012 * s + 0.02 * g.z;
                if (fabs(zj - g.z) < tol) agree++;
                else if (zj > g.z + tol) viol++;
            }
            int chk = agree + viol;
            float wv = chk >= 2 ? 0.15f + 0.85f * (float)agree / chk : chk == 1 ? (agree ? 1.0f : 0.45f) : 0.7f;
            F->edge[k] = edge;
            F->wt[k] = wc * wa * wv * (edge ? 0.35f : 1.0f);
        }
}

typedef struct DFuseJob {
    Tsdf* T;
    const DFrame* f;
    int n;
    double s, tmax; // tmax: the stored distance's normalization (reconstruction units)
} DFuseJob;

// One z slice of the TSDF (the RealScan's fuse_slice): each map's depth along the voxel's ray, a weighted mean of the
// truncated distances; past the truncation in front of the surface, the free space it saw (with less weight)
static void dfuse_slice(void* arg, int k) {
    DFuseJob* J = arg;
    Tsdf* T = J->T;
    double s = J->s, tmin = 3.0 * T->vox;
    for (int j = 0; j < T->ny; j++)
        for (int i = 0; i < T->nx; i++) {
            size_t id = ((size_t)k * T->ny + j) * T->nx + i;
            dvec3 X = dv3(T->org[0] + (i + 0.5) * T->vox, T->org[1] + (j + 0.5) * T->vox, T->org[2] + (k + 0.5) * T->vox);
            double sd = 0, sw = 0, ev = 0;
            for (int fi = 0; fi < J->n; fi++) {
                const DFrame* F = &J->f[fi];
                if (!F->z || !F->wt) continue;
                const double* R = F->R;
                double qz = R[6] * X.x + R[7] * X.y + R[8] * X.z + F->t[2];
                if (qz < ARD_MIN_DEPTH * 0.5 * s) continue;
                double qx = R[0] * X.x + R[1] * X.y + R[2] * X.z + F->t[0];
                double qy = R[3] * X.x + R[4] * X.y + R[5] * X.z + F->t[1];
                int u = (int)floor(F->fx * qx / qz + F->cx), v = (int)floor(F->fy * qy / qz + F->cy);
                if (u < 0 || v < 0 || u >= F->w || v >= F->h) continue;
                size_t p = (size_t)v * F->w + u;
                double d = F->z[p], wp = F->wt[p];
                if (!(d > ARD_MIN_DEPTH * s) || d > ARD_MAX_DEPTH * s || wp <= 0) continue;
                double sdf = d - qz, dm = d / s;
                double sig_m = ARD_SIGMA0 + ARD_SIGMA2 * dm * dm, sig = sig_m * s;
                double trs = ARD_TRUNC_K * sig;
                trs = trs < tmin ? tmin : trs > J->tmax ? J->tmax : trs;
                if (sdf < -trs) continue; // behind what this map saw: no evidence
                double r = sig_m / 0.01, wi = wp / (1.0 + r * r), ts, free_k = 1;
                if (sdf > trs) {
                    if (F->edge[p]) continue;
                    ts = sdf / J->tmax < 1 ? sdf / J->tmax : 1;
                    free_k = ARD_FREE_WEIGHT * (sdf < 3.0 * trs ? 0.35 : 1.0);
                    wi *= free_k;
                    if (wi <= 1e-6) continue;
                } else ts = sdf / J->tmax;
                sd += ts * wi, sw += wi;
                ev += wp * free_k;
            }
            // the distance: the mean weighted by the precision (the RealScan's); the weight the surface needs: the
            // evidence (how many good observations), which the far, noisier depths also give
            T->d[id] = sw > 0 ? (float)(sd / sw) : 1.0f;
            T->w[id] = (float)(ev < 1000 ? ev : 1000);
        }
}

// What a color view saw: the nearest depth map (3 frames at most) splatted into its grid (a z-buffer), NULL without
// one
static float* view_depth_from_maps(const View* V, const DFrame* f, int n) {
    int best = -1, bd = 4;
    for (int i = 0; i < n; i++) {
        int d = abs(f[i].frame + 1 - V->frame);
        if (f[i].z && d < bd) bd = d, best = i;
    }
    if (best < 0) return NULL;
    const DFrame* F = &f[best];
    float* dm = calloc((size_t)V->w * V->h, sizeof(float));
    if (!dm) return NULL;
    int rad = 1 + (int)(V->w / (2.0 * F->w)); // a map pixel covers about this many view pixels
    for (int y = 0; y < F->h; y++)
        for (int x = 0; x < F->w; x++) {
            float z = F->z[(size_t)y * F->w + x];
            if (!(z > 0)) continue;
            dvec3 Xc = dv3_add(m3_mul_v(V->R, dframe_world(F, x, y, z)), V->t);
            if (Xc.z <= 1e-6) continue;
            int px = (int)(V->f * Xc.x / Xc.z + V->cx), py = (int)(V->f * Xc.y / Xc.z + V->cy);
            for (int yy = py - rad; yy <= py + rad; yy++)
                for (int xx = px - rad; xx <= px + rad; xx++) {
                    if (xx < 0 || yy < 0 || xx >= V->w || yy >= V->h) continue;
                    float* o = &dm[(size_t)yy * V->w + xx];
                    if (*o <= 0 || Xc.z < *o) *o = (float)Xc.z;
                }
        }
    return dm;
}

// The mesh from the take's depth maps; false when there are too few or nothing came out
static bool reconstruct_arcore(MovieClip* c, const ReconSettings* s, const ArTake* tk, Mesh* out, volatile int* cancel,
                               ReconReport* r, double t0) {
    ArTakeAlign al;
    if (!artake_align(tk, c, &al)) return false;
    double sc = al.s;
    int want = s->keyframes * 8;
    want = want < 24 ? 24 : want > 240 ? 240 : want;
    ArTakeDepthMap* maps = NULL;
    int nm = artake_read_depths(tk->dir, want, &maps);
    DFrame* F = nm > 0 ? calloc((size_t)nm, sizeof *F) : NULL;
    int nf = 0;
    for (int i = 0; F && i < nm; i++) {
        const ArTakeDepthMap* m = &maps[i];
        DFrame* q = &F[nf];
        q->frame = (int)m->h.frame;
        q->w = m->h.w, q->h = m->h.h;
        q->fx = m->h.fx, q->fy = m->h.fy, q->cx = m->h.cx, q->cy = m->h.cy;
        if (q->fx <= 0 || q->fy <= 0) continue;
        artake_depth_camera(tk, c, &al, &m->h, q->R, q->t);
        q->C = dv3_scale(m3t_mul_v(q->R, dv3(q->t[0], q->t[1], q->t[2])), -1);
        size_t px = (size_t)q->w * q->h;
        q->z = malloc(sizeof(float) * px);
        q->wt = malloc(sizeof(float) * px);
        q->edge = malloc(px);
        if (!q->z || !q->wt || !q->edge) {
            free(q->z), free(q->wt), free(q->edge);
            memset(q, 0, sizeof *q);
            continue;
        }
        for (size_t p = 0; p < px; p++) {
            float zm = m->z[p];
            q->z[p] = zm > ARD_MIN_DEPTH && zm <= ARD_MAX_DEPTH ? (float)(zm * sc) : 0.0f;
            r->points += q->z[p] > 0;
        }
        q->conf = m->conf;
        nf++;
    }
    bool made = false;
    MeshBuf mb;
    memset(&mb, 0, sizeof mb);
    if (nf >= 3 && !track_cancelled(cancel)) {
        task_step(0.1f);
        DwJob dj = { F, nf, 3, sc };
        tl_parallel_for(nf, dframe_weights, &dj);
        task_step(0.25f);
        // the box around the depths (a sample of up to 300 000 points)
        int cap = 300000, np = 0, stride = r->points / cap + 1, cnt = 0;
        float* px = malloc(sizeof(float) * 3 * (size_t)cap);
        for (int i = 0; px && i < nf; i++)
            for (int y = 0; y < F[i].h; y++)
                for (int x = 0; x < F[i].w; x++) {
                    size_t k = (size_t)y * F[i].w + x;
                    float z = F[i].z[k];
                    if (!(z > 0) || F[i].wt[k] <= 0) continue;
                    r->dense_points++;
                    if ((cnt++ % stride) || np >= cap) continue;
                    dvec3 X = dframe_world(&F[i], x, y, z);
                    px[np * 3] = (float)X.x, px[np * 3 + 1] = (float)X.y, px[np * 3 + 2] = (float)X.z;
                    np++;
                }
        double lo[3] = { 0, 0, 0 }, hi[3] = { 1, 1, 1 };
        if (px && np > 100) cloud_box(px, np, lo, hi);
        free(px);
        double ext = fmax(hi[0] - lo[0], fmax(hi[1] - lo[1], hi[2] - lo[2]));
        int G = s->grid > 16 ? s->grid : 16;
        Tsdf T;
        memset(&T, 0, sizeof T);
        // the voxel: the grid's, between 1 and 10 cm
        T.vox = ext / G;
        if (T.vox < 0.01 * sc) T.vox = 0.01 * sc;
        if (T.vox > 0.10 * sc) T.vox = 0.10 * sc;
        for (int it = 0; it < 40; it++) { // at most ~48 M voxels
            T.nx = (int)ceil((hi[0] - lo[0]) / T.vox) + 1;
            T.ny = (int)ceil((hi[1] - lo[1]) / T.vox) + 1;
            T.nz = (int)ceil((hi[2] - lo[2]) / T.vox) + 1;
            if ((double)T.nx * T.ny * T.nz <= 48e6) break;
            T.vox *= 1.15;
        }
        for (int a = 0; a < 3; a++) T.org[a] = lo[a];
        double tmax = fmax(4.0 * T.vox, 0.03 * sc);
        T.trunc = tmax;
        size_t nvox = (size_t)T.nx * T.ny * T.nz;
        T.d = np > 100 ? malloc(sizeof(float) * nvox) : NULL;
        T.w = np > 100 ? malloc(sizeof(float) * nvox) : NULL;
        if (T.d && T.w && !track_cancelled(cancel)) {
            DFuseJob fj = { &T, F, nf, sc, tmax };
            tl_parallel_for(T.nz, dfuse_slice, &fj);
            task_step(0.75f);
            tsdf_fill(&T, s->fill_holes, ARD_MIN_WEIGHT);
            surface_nets(&T, ARD_MIN_WEIGHT, &mb);
            r->removed_faces = s->clean > 0 ? remove_small_pieces(&mb, s->clean) : 0;
            taubin(&mb, s->smooth);
        }
        free(T.d), free(T.w);
    }
    task_step(0.85f);
    if (mb.nq > 0 && !track_cancelled(cancel)) {
        // the colors from the references' footage; what each one saw: the nearest depth map
        const TrackObject* co = &c->objects[0];
        ViewSet vs = { c, co->cam_count, calloc((size_t)co->cam_count, sizeof(View)),
                       calloc((size_t)co->cam_count, sizeof(bool)), s->width >= 64 ? s->width : 64 };
        int refs_idx[128];
        int nr = vs.v && vs.tried && s->colors ? pick_references(c, s->keyframes, refs_idx) : 0;
        const View* cv[128];
        float* cd[128];
        int ncv = 0;
        for (int i = 0; i < nr; i++) {
            const View* v = viewset_get(&vs, refs_idx[i]);
            if (!v) continue;
            cv[ncv] = v, cd[ncv] = view_depth_from_maps(v, F, nf), ncv++;
        }
        emit_mesh(c, s->colors, &mb, cv, cd, ncv, out, r);
        for (int i = 0; i < ncv; i++) free(cd[i]);
        for (int i = 0; vs.v && i < vs.n; i++) view_free(&vs.v[i]);
        free(vs.v), free(vs.tried);
        made = r->faces > 0;
    }
    free(mb.p), free(mb.q);
    r->depth_maps = nf;
    r->arcore = true;
    for (int i = 0; F && i < nf; i++) free(F[i].z), free(F[i].wt), free(F[i].edge);
    free(F);
    artake_depths_free(maps, nm);
    r->seconds = tl_time_seconds() - t0;
    if (made)
        snprintf(r->message, sizeof r->message,
                 TR("Reconstrução pela profundidade do ARCore: %d mapas, %d faces em %.1f s."), r->depth_maps, r->faces,
                 r->seconds);
    return made;
}

bool track_reconstruct(MovieClip* c, const ReconSettings* set, Mesh* out, volatile int* cancel, ReconReport* r) {
    ReconReport local;
    if (!r) r = &local;
    memset(r, 0, sizeof *r);
    ReconSettings s;
    if (set) s = *set;
    else recon_settings_default(&s);
    double t0 = tl_time_seconds();
    const TrackObject* co = &c->objects[0];
    if (co->cam_count < 2) {
        snprintf(r->message, sizeof r->message, "%s", TR("Resolva a câmera (com movimento) antes de reconstruir."));
        return false;
    }
    // B5: the take's depth when the clip came from ARCore with depth maps (the MVS when that fails)
    if (s.arcore_depth && c->artake) {
        ArTake tk;
        if (artake_of_clip(c, &tk)) {
            bool done = tk.depth_count >= 3 && reconstruct_arcore(c, &s, &tk, out, cancel, r, t0);
            artake_free(&tk);
            if (done) {
                task_step(1.0f);
                return true;
            }
            if (track_cancelled(cancel)) {
                snprintf(r->message, sizeof r->message, "%s", TR("Cancelado."));
                return false;
            }
            memset(r, 0, sizeof *r);
        }
    }
    ViewSet vs = { c, co->cam_count, calloc((size_t)co->cam_count, sizeof(View)),
                   calloc((size_t)co->cam_count, sizeof(bool)), s.width >= 64 ? s.width : 64 };
    int refs_idx[128];
    int nr = pick_references(c, s.keyframes, refs_idx);
    const View** refs = calloc((size_t)nr + 1, sizeof(View*));
    float** depths = calloc((size_t)nr + 1, sizeof(float*));
    float** kept = calloc((size_t)nr + 1, sizeof(float*));
    double* inv_step = calloc((size_t)nr + 1, sizeof(double));
    bool ok = vs.v && vs.tried && refs && depths && kept && inv_step;
    int D = s.depth_planes > 8 ? s.depth_planes : 8;
    if (D > MAX_PLANES) D = MAX_PLANES;
    // Depth maps: each reference against its neighbors among all the solved frames
    for (int i = 0; ok && i < nr; i++) {
        if (track_cancelled(cancel)) {
            ok = false;
            break;
        }
        const View* rv = viewset_get(&vs, refs_idx[i]);
        refs[i] = rv;
        task_step(0.7f * (float)i / (float)nr);
        if (!rv) continue;
        double dn, df;
        if (!depth_range(c, rv, &dn, &df)) continue;
        int nbi[16];
        int nn = pick_neighbors(c, refs_idx[i], rv, median_depth(c, rv), s.neighbors > 16 ? 16 : s.neighbors, nbi);
        const View* nb[16];
        int m = 0;
        for (int k = 0; k < nn; k++) {
            const View* v = viewset_get(&vs, nbi[k]);
            if (v) nb[m++] = v;
        }
        if (m < 1) continue;
        // the cost volume's size: fewer planes on big maps
        int Di = D;
        while (Di > 32 && (size_t)Di * rv->w * rv->h > (size_t)40 << 20) Di -= 16;
        depths[i] = calloc((size_t)rv->w * rv->h, sizeof(float));
        if (!depths[i]) continue;
        if (!depth_from_sweep(rv, nb, m, Di, dn, df, s.min_ncc, depths[i])) {
            free(depths[i]);
            depths[i] = NULL;
            continue;
        }
        inv_step[i] = (1.0 / dn - 1.0 / df) / (Di - 1);
        r->depth_maps++;
        for (int p = 0; p < rv->w * rv->h; p++) r->points += depths[i][p] > 0;
    }
    task_step(0.7f);
    // The dense cloud: the depths that other maps confirm
    if (ok && r->depth_maps >= 2) {
        int* rows = calloc((size_t)nr + 1, sizeof(int));
        for (int i = 0; rows && i < nr; i++) {
            rows[i + 1] = rows[i] + (refs[i] && depths[i] ? refs[i]->h : 0);
            if (depths[i]) kept[i] = calloc((size_t)refs[i]->w * refs[i]->h, sizeof(float));
        }
        int mv = s.min_views > 0 ? s.min_views : 1;
        if (mv > r->depth_maps - 1) mv = r->depth_maps - 1;
        Consist K = { refs, depths, kept, inv_step, nr, mv, rows };
        if (rows) tl_parallel_for(rows[nr], consist_row, &K);
        free(rows);
        for (int i = 0; i < nr; i++) {
            if (!depths[i]) continue;
            free(depths[i]);
            depths[i] = kept[i];
            kept[i] = NULL;
            if (!depths[i]) continue;
            remove_speckles(depths[i], refs[i]->w, refs[i]->h, 12);
            for (int p = 0; p < refs[i]->w * refs[i]->h; p++) r->dense_points += depths[i][p] > 0;
        }
    } else if (ok) {
        r->dense_points = r->points;
    }
    task_step(0.75f);
    // The grid around the dense points (percentiles)
    MeshBuf mb;
    memset(&mb, 0, sizeof mb);
    if (ok && r->dense_points > 100 && !track_cancelled(cancel)) {
        int cap = 300000;
        float* px = malloc(sizeof(float) * 3 * (size_t)cap);
        int np = 0;
        int stride = r->dense_points / cap + 1, cnt = 0;
        for (int i = 0; px && i < nr; i++) {
            if (!depths[i]) continue;
            const View* V = refs[i];
            for (int y = 0; y < V->h; y++)
                for (int x = 0; x < V->w; x++) {
                    float d = depths[i][(size_t)y * V->w + x];
                    if (d <= 0 || (cnt++ % stride) || np >= cap) continue;
                    dvec3 Xc = dv3((x + 0.5 - V->cx) / V->f * d, (y + 0.5 - V->cy) / V->f * d, d);
                    dvec3 X = m3t_mul_v(V->R, dv3_sub(Xc, V->t));
                    px[np * 3] = (float)X.x, px[np * 3 + 1] = (float)X.y, px[np * 3 + 2] = (float)X.z;
                    np++;
                }
        }
        double lo[3] = { 0, 0, 0 }, hi[3] = { 1, 1, 1 };
        if (px) cloud_box(px, np, lo, hi);
        free(px);
        double ext = fmax(hi[0] - lo[0], fmax(hi[1] - lo[1], hi[2] - lo[2]));
        int G = s.grid > 16 ? s.grid : 16;
        Tsdf T;
        memset(&T, 0, sizeof T);
        T.vox = ext / G;
        for (int it = 0; it < 8; it++) { // at most ~48 M voxels
            T.nx = (int)ceil((hi[0] - lo[0]) / T.vox) + 1;
            T.ny = (int)ceil((hi[1] - lo[1]) / T.vox) + 1;
            T.nz = (int)ceil((hi[2] - lo[2]) / T.vox) + 1;
            if ((double)T.nx * T.ny * T.nz <= 48e6) break;
            T.vox *= 1.15;
        }
        for (int a = 0; a < 3; a++) T.org[a] = lo[a];
        T.trunc = T.vox * 3;
        T.views = refs, T.depths = depths, T.nv = nr;
        size_t nvox = (size_t)T.nx * T.ny * T.nz;
        T.d = malloc(sizeof(float) * nvox);
        T.w = malloc(sizeof(float) * nvox);
        if (T.d && T.w && !track_cancelled(cancel)) {
            tl_parallel_for(T.nz, tsdf_slice, &T);
            task_step(0.85f);
            float minw = r->depth_maps >= 6 ? 2.0f : 1.0f;
            tsdf_fill(&T, s.fill_holes, minw);
            surface_nets(&T, minw, &mb);
            r->removed_faces = s.clean > 0 ? remove_small_pieces(&mb, s.clean) : 0;
            taubin(&mb, s.smooth);
        }
        free(T.d), free(T.w);
    }
    task_step(0.9f);
    // The mesh: vertices to the world, quads, colors
    if (ok && mb.nq > 0 && !track_cancelled(cancel)) {
        // the colors from the views with a depth map (they know what they see), else from all the references
        const View* cv[128];
        float* cd[128];
        int ncv = 0;
        for (int i = 0; i < nr; i++)
            if (refs[i]) cv[ncv] = refs[i], cd[ncv] = depths[i], ncv++;
        emit_mesh(c, s.colors, &mb, cv, cd, ncv, out, r);
    }
    free(mb.p), free(mb.q);
    for (int i = 0; depths && i < nr; i++) free(depths[i]);
    for (int i = 0; kept && i < nr; i++) free(kept[i]);
    free(depths), free(kept), free(refs), free(inv_step);
    for (int i = 0; vs.v && i < vs.n; i++) view_free(&vs.v[i]);
    free(vs.v), free(vs.tried);
    r->seconds = tl_time_seconds() - t0;
    bool made = ok && r->faces > 0;
    if (made)
        snprintf(r->message, sizeof r->message,
                 TR("Reconstrução: %d mapas de profundidade, %d pontos densos, %d faces em %.1f s."), r->depth_maps,
                 r->dense_points, r->faces, r->seconds);
    else
        snprintf(r->message, sizeof r->message, "%s",
                 track_cancelled(cancel) ? TR("Cancelado.")
                                         : TR("A reconstrução não achou superfícies (pouca textura ou pouco movimento)."));
    task_step(1.0f);
    return made;
}

bool track_depth_map(MovieClip* c, int frame, const ReconSettings* set, float* depth, int* w, int* h) {
    ReconSettings s;
    if (set) s = *set;
    else recon_settings_default(&s);
    const TrackObject* co = &c->objects[0];
    int ri = -1;
    for (int i = 0; i < co->cam_count; i++)
        if (co->cams[i].frame == frame) ri = i;
    if (ri < 0) return false;
    ViewSet vs = { c, co->cam_count, calloc((size_t)co->cam_count, sizeof(View)),
                   calloc((size_t)co->cam_count, sizeof(bool)), s.width >= 64 ? s.width : 64 };
    bool ok = vs.v && vs.tried;
    const View* rv = ok ? viewset_get(&vs, ri) : NULL;
    double dn, df;
    ok = rv && depth_range(c, rv, &dn, &df);
    if (ok) {
        int nbi[16];
        int nn = pick_neighbors(c, ri, rv, median_depth(c, rv), s.neighbors > 16 ? 16 : s.neighbors, nbi);
        const View* nb[16];
        int m = 0;
        for (int k = 0; k < nn; k++) {
            const View* v = viewset_get(&vs, nbi[k]);
            if (v) nb[m++] = v;
        }
        ok = m > 0 && depth_from_sweep(rv, nb, m, s.depth_planes, dn, df, s.min_ncc, depth);
        *w = rv->w, *h = rv->h;
    }
    for (int i = 0; vs.v && i < vs.n; i++) view_free(&vs.v[i]);
    free(vs.v), free(vs.tried);
    return ok;
}

// --- Scene objects ----------------------------------------------------------------------------------------------------

static int add_mesh_object(Scene* s, const char* name, Mesh* m) {
    if (!scene_reserve_objects(s, s->object_count + 1)) {
        mesh_free(m);
        return -1;
    }
    int mi = scene_alloc_mesh(s);
    if (mi < 0) {
        mesh_free(m);
        return -1;
    }
    s->meshes[mi] = *m;
    s->meshes[mi].used = true;
    s->meshes[mi].refcount = 1;
    memset(m, 0, sizeof *m);
    Object* o = scene_new_object(s, OBJ_MESH, name, v3(0, 0, 0));
    if (!o) return -1;
    o->mesh = mi;
    return (int)(o - s->objects);
}

static int principled_of(const NodeTree* t) {
    for (int i = 0; t && i < t->node_count; i++)
        if (t->nodes[i].type == NODE_BSDF_PRINCIPLED) return i;
    return -1;
}

int track_recon_add_object(Scene* s, Mesh* m, bool catcher) {
    int oi = add_mesh_object(s, TR("Reconstrução"), m);
    if (oi < 0) return -1;
    Object* o = &s->objects[oi];
    o->is_shadow_catcher = catcher;
    int mat = scene_add_material(s, TR("Reconstrução"));
    if (mat >= 0) {
        NodeTree* t = s->materials[mat].tree;
        int p = principled_of(t);
        int ca = t ? nodetree_add_node(t, NODE_COLOR_ATTRIBUTE, -300, 0) : -1;
        if (p >= 0 && ca >= 0) {
            snprintf(t->nodes[ca].image, sizeof t->nodes[ca].image, "%s", "Col");
            nodetree_link(t, ca, 0, p, 0);
        }
        o->mat_slots[0] = mat;
        if (o->slot_count < 1) o->slot_count = 1;
    }
    return oi;
}

int track_reconstruct_object(Scene* s, int clip_index, const ReconSettings* set, volatile int* cancel, ReconReport* r) {
    TrackingData* td = s->tracking;
    if (!td || clip_index < 0 || clip_index >= td->clip_count) return -1;
    Mesh m;
    memset(&m, 0, sizeof m);
    mesh_reset(&m);
    ReconSettings st;
    if (set) st = *set;
    else recon_settings_default(&st);
    if (!track_reconstruct(&td->clips[clip_index], &st, &m, cancel, r)) {
        mesh_free(&m);
        return -1;
    }
    return track_recon_add_object(s, &m, st.catcher);
}

bool track_ground_mesh(const MovieClip* c, Mesh* m) {
    const mat4* orient = &c->objects[0].orient;
    float lo[2] = { FLT_MAX, FLT_MAX }, hi[2] = { -FLT_MAX, -FLT_MAX };
    int n = 0;
    for (int i = 0; i < c->track_count; i++) {
        const MovieTrack* t = &c->tracks[i];
        if (t->object != 0 || !(t->flags & TRACK_HAS_BUNDLE)) continue;
        vec3 p = mat4_mul_point(*orient, t->bundle);
        lo[0] = fminf(lo[0], p.x), lo[1] = fminf(lo[1], p.y);
        hi[0] = fmaxf(hi[0], p.x), hi[1] = fmaxf(hi[1], p.y);
        n++;
    }
    if (n == 0) lo[0] = lo[1] = -5, hi[0] = hi[1] = 5;
    float cx = 0.5f * (lo[0] + hi[0]), cy = 0.5f * (lo[1] + hi[1]);
    float half = 0.65f * fmaxf(hi[0] - lo[0], hi[1] - lo[1]);
    if (half < 1) half = 1;
    mesh_reset(m);
    // a grid of 16 x 16 quads (the reconstruction's lighting and the shadow pass sample it)
    const int N = 16;
    for (int j = 0; j <= N; j++)
        for (int i = 0; i <= N; i++) mesh_add_vert(m, v3(cx - half + 2 * half * i / N, cy - half + 2 * half * j / N, 0));
    for (int j = 0; j < N; j++)
        for (int i = 0; i < N; i++) {
            uint32_t f[4] = { (uint32_t)(j * (N + 1) + i), (uint32_t)(j * (N + 1) + i + 1),
                              (uint32_t)((j + 1) * (N + 1) + i + 1), (uint32_t)((j + 1) * (N + 1) + i) };
            mesh_add_face(m, f, 4);
        }
    mesh_rebuild(m);
    return true;
}

int track_ground_add_object(Scene* s, Mesh* m) {
    int oi = add_mesh_object(s, TR("Chão do tracking"), m);
    if (oi >= 0) s->objects[oi].is_shadow_catcher = true;
    return oi;
}

int track_ground_plane(Scene* s, int clip_index) {
    TrackingData* td = s->tracking;
    if (!td || clip_index < 0 || clip_index >= td->clip_count) return -1;
    Mesh m;
    memset(&m, 0, sizeof m);
    track_ground_mesh(&td->clips[clip_index], &m);
    return track_ground_add_object(s, &m);
}

int track_bundles_object(Scene* s, int clip_index) {
    TrackingData* td = s->tracking;
    if (!td || clip_index < 0 || clip_index >= td->clip_count) return -1;
    MovieClip* c = &td->clips[clip_index];
    Mesh m;
    memset(&m, 0, sizeof m);
    mesh_reset(&m);
    // the cross size: 1% of the bundles' spread
    vec3 lo = v3(FLT_MAX, FLT_MAX, FLT_MAX), hi = v3(-FLT_MAX, -FLT_MAX, -FLT_MAX);
    int n = 0;
    for (int i = 0; i < c->track_count; i++) {
        const MovieTrack* t = &c->tracks[i];
        if (!(t->flags & TRACK_HAS_BUNDLE)) continue;
        vec3 p = track_bundle_world(c, t, (float)c->objects[0].keyframe_a);
        lo = v3_min(lo, p), hi = v3_max(hi, p);
        n++;
    }
    if (!n) {
        mesh_free(&m);
        return -1;
    }
    float r = 0.01f * v3_len(v3_sub(hi, lo));
    for (int i = 0; i < c->track_count; i++) {
        const MovieTrack* t = &c->tracks[i];
        if (!(t->flags & TRACK_HAS_BUNDLE)) continue;
        vec3 p = track_bundle_world(c, t, (float)c->objects[0].keyframe_a);
        for (int a = 0; a < 3; a++) {
            vec3 d = v3(a == 0 ? r : 0, a == 1 ? r : 0, a == 2 ? r : 0);
            uint32_t v0 = mesh_add_vert(&m, v3_sub(p, d)), v1 = mesh_add_vert(&m, v3_add(p, d));
            mesh_add_loose_edge(&m, v0, v1);
        }
    }
    mesh_rebuild(&m);
    int oi = add_mesh_object(s, TR("Pontos do tracking"), &m);
    if (oi >= 0) s->objects[oi].hide_render = true;
    return oi;
}

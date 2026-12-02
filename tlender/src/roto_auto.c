// Automatic rotoscoping (roto_auto.h): GrabCut, a narrow-band refinement at full resolution, guided-filter matting,
// optical flow propagation and mattes to animated splines.
#include "roto_auto.h"

#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "image.h"
#include "imageout.h"
#include "platform.h"
#include "platform_files.h"
#include "roto_cutout.h"
#include "roto_matte.h"
#include "roto_sam.h"
#include "tasks.h"
#include "video_in.h"

void roto_rgb_free(RotoRGB* c) {
    free(c->p);
    c->p = NULL;
    c->w = c->h = 0;
}

bool roto_rgb_from_rgba(RotoRGB* c, const uint8_t* rgba, int w, int h) {
    c->p = malloc(sizeof(float) * 3 * (size_t)w * h);
    if (!c->p) return false;
    c->w = w, c->h = h;
    for (int y = 0; y < h; y++) {
        const uint8_t* s = rgba + (size_t)(h - 1 - y) * w * 4;
        float* d = c->p + (size_t)y * w * 3;
        for (int x = 0; x < w; x++)
            d[x * 3] = s[x * 4] / 255.0f, d[x * 3 + 1] = s[x * 4 + 1] / 255.0f, d[x * 3 + 2] = s[x * 4 + 2] / 255.0f;
    }
    return true;
}

void roto_auto_params_default(RotoAutoParams* p) {
    memset(p, 0, sizeof *p);
    p->work_size = 640;
    p->iterations = 4;
    p->smoothness = 50.0f;
    p->prior = 1.0f;
    p->band = 10;
    p->refine_band = 6;
    p->matting_radius = 4;
    p->matting = ROTO_MATTING_AUTO;
    p->key_band = 0.004f;
    p->key_detail = 20.0f;
    p->key_hq = true;
    p->key_temporal = 0.85f;
    p->key_screen = 0;
    p->key_screen_rgb[0] = -1.0f;
    p->key_screen_weight = 0.7f;
    p->key_despill = 1.0f;
    p->matting_eps = 1e-3f;
}

// --- Gaussian mixtures (GrabCut's, 5 components of full covariance) ----------------------------------------------------

#define GMM_K 5

typedef struct Gauss {
    double w, mean[3], icov[9], logdet_term; // logdet_term: log(w) - 0.5 log det
} Gauss;

typedef struct Gmm {
    Gauss g[GMM_K];
    int k; // components used
} Gmm;

struct RotoModel {
    Gmm fg, bg;
    bool valid;
};

RotoModel* roto_model_create(void) { return calloc(1, sizeof(RotoModel)); }
void roto_model_free(RotoModel* m) { free(m); }

static double gmm_logp(const Gmm* m, const float* c) {
    double best = -1e300, sum = 0;
    double lp[GMM_K];
    for (int k = 0; k < m->k; k++) {
        const Gauss* g = &m->g[k];
        double d0 = c[0] - g->mean[0], d1 = c[1] - g->mean[1], d2 = c[2] - g->mean[2];
        const double* ic = g->icov;
        double q = d0 * (ic[0] * d0 + ic[1] * d1 + ic[2] * d2) + d1 * (ic[3] * d0 + ic[4] * d1 + ic[5] * d2) +
                   d2 * (ic[6] * d0 + ic[7] * d1 + ic[8] * d2);
        lp[k] = g->logdet_term - 0.5 * q;
        if (lp[k] > best) best = lp[k];
    }
    if (m->k == 0) return -30.0;
    for (int k = 0; k < m->k; k++) sum += exp(lp[k] - best);
    return best + log(sum);
}

static int gmm_component(const Gmm* m, const float* c) {
    int bk = 0;
    double best = -1e300;
    for (int k = 0; k < m->k; k++) {
        const Gauss* g = &m->g[k];
        double d0 = c[0] - g->mean[0], d1 = c[1] - g->mean[1], d2 = c[2] - g->mean[2];
        const double* ic = g->icov;
        double q = d0 * (ic[0] * d0 + ic[1] * d1 + ic[2] * d2) + d1 * (ic[3] * d0 + ic[4] * d1 + ic[5] * d2) +
                   d2 * (ic[6] * d0 + ic[7] * d1 + ic[8] * d2);
        double l = g->logdet_term - 0.5 * q;
        if (l > best) best = l, bk = k;
    }
    return bk;
}

// Fits from samples (n colors) with labels (component of each; NULL: k-means first).
static void gmm_fit(Gmm* m, const float* col, int n, int* label) {
    memset(m, 0, sizeof *m);
    if (n <= 0) return;
    int K = n < GMM_K * 8 ? (n >= 8 ? 1 : 0) : GMM_K;
    if (K == 0) {
        // a single tiny component around the mean
        K = 1;
    }
    bool own = !label;
    if (own) {
        label = malloc(sizeof(int) * (size_t)n);
        if (!label) return;
        // k-means: farthest-point initial centers, 6 iterations
        double cen[GMM_K][3];
        for (int c = 0; c < 3; c++) cen[0][c] = col[c];
        double mean[3] = { 0, 0, 0 };
        for (int i = 0; i < n; i++)
            for (int c = 0; c < 3; c++) mean[c] += col[i * 3 + c];
        for (int c = 0; c < 3; c++) cen[0][c] = mean[c] / n;
        for (int k = 1; k < K; k++) {
            double bd = -1;
            int bi = 0;
            int stride = n > 4000 ? n / 4000 : 1;
            for (int i = 0; i < n; i += stride) {
                double dmin = 1e300;
                for (int j = 0; j < k; j++) {
                    double d = 0;
                    for (int c = 0; c < 3; c++) d += (col[i * 3 + c] - cen[j][c]) * (col[i * 3 + c] - cen[j][c]);
                    if (d < dmin) dmin = d;
                }
                if (dmin > bd) bd = dmin, bi = i;
            }
            for (int c = 0; c < 3; c++) cen[k][c] = col[bi * 3 + c];
        }
        for (int it = 0; it < 6; it++) {
            double sum[GMM_K][3];
            int cnt[GMM_K];
            memset(sum, 0, sizeof sum), memset(cnt, 0, sizeof cnt);
            for (int i = 0; i < n; i++) {
                int bk = 0;
                double bd = 1e300;
                for (int k = 0; k < K; k++) {
                    double d = 0;
                    for (int c = 0; c < 3; c++) d += (col[i * 3 + c] - cen[k][c]) * (col[i * 3 + c] - cen[k][c]);
                    if (d < bd) bd = d, bk = k;
                }
                label[i] = bk;
                cnt[bk]++;
                for (int c = 0; c < 3; c++) sum[bk][c] += col[i * 3 + c];
            }
            for (int k = 0; k < K; k++)
                if (cnt[k])
                    for (int c = 0; c < 3; c++) cen[k][c] = sum[k][c] / cnt[k];
        }
    }
    double s1[GMM_K][3], s2[GMM_K][9];
    int cnt[GMM_K];
    memset(s1, 0, sizeof s1), memset(s2, 0, sizeof s2), memset(cnt, 0, sizeof cnt);
    for (int i = 0; i < n; i++) {
        int k = label[i];
        if (k < 0 || k >= K) k = 0;
        const float* c = col + i * 3;
        cnt[k]++;
        for (int a = 0; a < 3; a++) {
            s1[k][a] += c[a];
            for (int b = 0; b < 3; b++) s2[k][a * 3 + b] += (double)c[a] * c[b];
        }
    }
    if (own) free(label);
    m->k = 0;
    for (int k = 0; k < K; k++) {
        if (cnt[k] == 0) continue;
        Gauss* g = &m->g[m->k++];
        g->w = (double)cnt[k] / n;
        double cov[9];
        for (int a = 0; a < 3; a++) g->mean[a] = s1[k][a] / cnt[k];
        for (int a = 0; a < 3; a++)
            for (int b = 0; b < 3; b++) cov[a * 3 + b] = s2[k][a * 3 + b] / cnt[k] - g->mean[a] * g->mean[b];
        for (int a = 0; a < 3; a++) cov[a * 4] += 1e-4; // regularization (flat colors)
        double det = cov[0] * (cov[4] * cov[8] - cov[5] * cov[7]) - cov[1] * (cov[3] * cov[8] - cov[5] * cov[6]) +
                     cov[2] * (cov[3] * cov[7] - cov[4] * cov[6]);
        if (det < 1e-15) det = 1e-15;
        double id = 1.0 / det;
        g->icov[0] = (cov[4] * cov[8] - cov[5] * cov[7]) * id;
        g->icov[1] = (cov[2] * cov[7] - cov[1] * cov[8]) * id;
        g->icov[2] = (cov[1] * cov[5] - cov[2] * cov[4]) * id;
        g->icov[3] = (cov[5] * cov[6] - cov[3] * cov[8]) * id;
        g->icov[4] = (cov[0] * cov[8] - cov[2] * cov[6]) * id;
        g->icov[5] = (cov[2] * cov[3] - cov[0] * cov[5]) * id;
        g->icov[6] = (cov[3] * cov[7] - cov[4] * cov[6]) * id;
        g->icov[7] = (cov[1] * cov[6] - cov[0] * cov[7]) * id;
        g->icov[8] = (cov[0] * cov[4] - cov[1] * cov[3]) * id;
        g->logdet_term = log(g->w) - 0.5 * log(det);
    }
}

// Refits a model from the pixels with a given label (a subsample of at most 30000), GrabCut's component assignment
// with the previous model when it has one.
static void gmm_refit(Gmm* m, const float* img, const uint8_t* lab, int n, uint8_t want, bool reassign) {
    int cnt = 0;
    for (int i = 0; i < n; i++) cnt += lab[i] == want;
    if (cnt == 0) return;
    int stride = cnt > 30000 ? cnt / 30000 + 1 : 1;
    int ns = cnt / stride + 1;
    float* col = malloc(sizeof(float) * 3 * (size_t)ns);
    int* lb = reassign && m->k ? malloc(sizeof(int) * (size_t)ns) : NULL;
    if (!col) {
        free(lb);
        return;
    }
    int k = 0, seen = 0;
    for (int i = 0; i < n && k < ns; i++) {
        if (lab[i] != want) continue;
        if (seen++ % stride) continue;
        memcpy(col + k * 3, img + (size_t)i * 3, sizeof(float) * 3);
        if (lb) lb[k] = gmm_component(m, col + k * 3);
        k++;
    }
    gmm_fit(m, col, k, lb);
    free(col), free(lb);
}

// --- Max-flow (Boykov-Kolmogorov) ----------------------------------------------------------------------------------------

#define BK_NONE (-1)
#define BK_TERMINAL (-2)
#define BK_ORPHAN (-3)

typedef struct BkArc {
    int head, next, sister;
    float r_cap;
} BkArc;

typedef struct BkNode {
    int first, parent, next, ts, dist;
    float tr_cap;
    uint8_t is_sink;
} BkNode;

typedef struct Bk {
    BkNode* n;
    BkArc* a;
    int nn, na, acap;
    int qf[2], ql[2];
    int* orph;
    int of, ol, ocap; // ring buffer
    int time;
    double flow;
} Bk;

static bool bk_init(Bk* g, int nodes, int arcs) {
    memset(g, 0, sizeof *g);
    g->n = calloc((size_t)(nodes > 0 ? nodes : 1), sizeof *g->n);
    g->a = malloc(sizeof *g->a * (size_t)(arcs > 0 ? arcs : 1));
    g->orph = malloc(sizeof(int) * (size_t)(nodes + 1));
    if (!g->n || !g->a || !g->orph) return false;
    g->nn = nodes, g->acap = arcs, g->ocap = nodes + 1;
    for (int i = 0; i < nodes; i++) g->n[i].first = -1, g->n[i].next = -1, g->n[i].parent = BK_NONE;
    return true;
}

static void bk_free(Bk* g) {
    free(g->n), free(g->a), free(g->orph);
    memset(g, 0, sizeof *g);
}

static void bk_tweights(Bk* g, int i, float src, float snk) {
    float d = g->n[i].tr_cap;
    if (d > 0) src += d;
    else snk -= d;
    g->flow += src < snk ? src : snk;
    g->n[i].tr_cap = src - snk;
}

static void bk_edge(Bk* g, int i, int j, float cap, float rev) {
    if (g->na + 2 > g->acap) return;
    int a = g->na++, b = g->na++;
    g->a[a].head = j, g->a[a].sister = b, g->a[a].r_cap = cap, g->a[a].next = g->n[i].first;
    g->n[i].first = a;
    g->a[b].head = i, g->a[b].sister = a, g->a[b].r_cap = rev, g->a[b].next = g->n[j].first;
    g->n[j].first = b;
}

static void bk_set_active(Bk* g, int i) {
    if (g->n[i].next >= 0) return;
    if (g->ql[1] >= 0) g->n[g->ql[1]].next = i;
    else g->qf[1] = i;
    g->ql[1] = i;
    g->n[i].next = i;
}

static int bk_next_active(Bk* g) {
    for (;;) {
        int i = g->qf[0];
        if (i < 0) {
            g->qf[0] = i = g->qf[1];
            g->ql[0] = g->ql[1];
            g->qf[1] = g->ql[1] = -1;
            if (i < 0) return -1;
        }
        if (g->n[i].next == i) g->qf[0] = g->ql[0] = -1;
        else g->qf[0] = g->n[i].next;
        g->n[i].next = -1;
        if (g->n[i].parent != BK_NONE) return i;
    }
}

static void orphan_front(Bk* g, int i) {
    g->n[i].parent = BK_ORPHAN;
    g->of = (g->of - 1 + g->ocap) % g->ocap;
    g->orph[g->of] = i;
}

static void orphan_rear(Bk* g, int i) {
    g->n[i].parent = BK_ORPHAN;
    g->orph[g->ol] = i;
    g->ol = (g->ol + 1) % g->ocap;
}

static void bk_augment(Bk* g, int middle) {
    BkArc* A = g->a;
    BkNode* N = g->n;
    float bott = A[middle].r_cap;
    int i, a;
    for (i = A[A[middle].sister].head;;) {
        a = N[i].parent;
        if (a == BK_TERMINAL) break;
        if (A[A[a].sister].r_cap < bott) bott = A[A[a].sister].r_cap;
        i = A[a].head;
    }
    if (N[i].tr_cap < bott) bott = N[i].tr_cap;
    for (i = A[middle].head;;) {
        a = N[i].parent;
        if (a == BK_TERMINAL) break;
        if (A[a].r_cap < bott) bott = A[a].r_cap;
        i = A[a].head;
    }
    if (-N[i].tr_cap < bott) bott = -N[i].tr_cap;
    A[A[middle].sister].r_cap += bott;
    A[middle].r_cap -= bott;
    for (i = A[A[middle].sister].head;;) {
        a = N[i].parent;
        if (a == BK_TERMINAL) break;
        A[a].r_cap += bott;
        A[A[a].sister].r_cap -= bott;
        if (A[A[a].sister].r_cap <= 0) orphan_front(g, i);
        i = A[a].head;
    }
    N[i].tr_cap -= bott;
    if (N[i].tr_cap <= 0) orphan_front(g, i);
    for (i = A[middle].head;;) {
        a = N[i].parent;
        if (a == BK_TERMINAL) break;
        A[A[a].sister].r_cap += bott;
        A[a].r_cap -= bott;
        if (A[a].r_cap <= 0) orphan_front(g, i);
        i = A[a].head;
    }
    N[i].tr_cap += bott;
    if (N[i].tr_cap >= 0) orphan_front(g, i);
    g->flow += bott;
}

#define BK_INF_D 1000000000

static void bk_process_orphan(Bk* g, int i, bool sink) {
    BkArc* A = g->a;
    BkNode* N = g->n;
    int a0_min = -1, d_min = BK_INF_D;
    for (int a0 = N[i].first; a0 >= 0; a0 = A[a0].next) {
        float cap = sink ? A[a0].r_cap : A[A[a0].sister].r_cap;
        if (cap <= 0) continue;
        int j = A[a0].head;
        int a = N[j].parent;
        if ((N[j].is_sink != 0) != sink || a == BK_NONE) continue;
        int d = 0;
        for (;;) {
            if (N[j].ts == g->time) {
                d += N[j].dist;
                break;
            }
            a = N[j].parent;
            d++;
            if (a == BK_TERMINAL) {
                N[j].ts = g->time;
                N[j].dist = 1;
                break;
            }
            if (a == BK_ORPHAN) {
                d = BK_INF_D;
                break;
            }
            j = A[a].head;
        }
        if (d < BK_INF_D) {
            if (d < d_min) a0_min = a0, d_min = d;
            for (j = A[a0].head; N[j].ts != g->time; j = A[N[j].parent].head) {
                N[j].ts = g->time;
                N[j].dist = d--;
            }
        }
    }
    N[i].parent = a0_min >= 0 ? a0_min : BK_NONE;
    if (a0_min >= 0) {
        N[i].ts = g->time;
        N[i].dist = d_min + 1;
        return;
    }
    for (int a0 = N[i].first; a0 >= 0; a0 = A[a0].next) {
        int j = A[a0].head;
        int a = N[j].parent;
        if ((N[j].is_sink != 0) != sink || a == BK_NONE) continue;
        float cap = sink ? A[a0].r_cap : A[A[a0].sister].r_cap;
        if (cap > 0) bk_set_active(g, j);
        if (a != BK_TERMINAL && a != BK_ORPHAN && A[a].head == i) orphan_rear(g, j);
    }
}

static void bk_maxflow(Bk* g) {
    BkArc* A = g->a;
    BkNode* N = g->n;
    g->qf[0] = g->qf[1] = g->ql[0] = g->ql[1] = -1;
    g->of = g->ol = 0;
    g->time = 0;
    for (int i = 0; i < g->nn; i++) {
        N[i].next = -1;
        N[i].ts = 0;
        if (N[i].tr_cap > 0) {
            N[i].is_sink = 0, N[i].parent = BK_TERMINAL, N[i].dist = 1;
            bk_set_active(g, i);
        } else if (N[i].tr_cap < 0) {
            N[i].is_sink = 1, N[i].parent = BK_TERMINAL, N[i].dist = 1;
            bk_set_active(g, i);
        } else {
            N[i].parent = BK_NONE;
        }
    }
    int cur = -1;
    for (;;) {
        int i = cur;
        if (i >= 0) {
            N[i].next = -1;
            if (N[i].parent == BK_NONE) i = -1;
        }
        if (i < 0 && (i = bk_next_active(g)) < 0) break;
        int a = -1;
        if (!N[i].is_sink) {
            for (a = N[i].first; a >= 0; a = A[a].next) {
                if (A[a].r_cap <= 0) continue;
                int j = A[a].head;
                if (N[j].parent == BK_NONE) {
                    N[j].is_sink = 0, N[j].parent = A[a].sister, N[j].ts = N[i].ts, N[j].dist = N[i].dist + 1;
                    bk_set_active(g, j);
                } else if (N[j].is_sink) {
                    break;
                } else if (N[j].ts <= N[i].ts && N[j].dist > N[i].dist) {
                    N[j].parent = A[a].sister, N[j].ts = N[i].ts, N[j].dist = N[i].dist + 1;
                }
            }
        } else {
            for (a = N[i].first; a >= 0; a = A[a].next) {
                if (A[A[a].sister].r_cap <= 0) continue;
                int j = A[a].head;
                if (N[j].parent == BK_NONE) {
                    N[j].is_sink = 1, N[j].parent = A[a].sister, N[j].ts = N[i].ts, N[j].dist = N[i].dist + 1;
                    bk_set_active(g, j);
                } else if (!N[j].is_sink) {
                    a = A[a].sister;
                    break;
                } else if (N[j].ts <= N[i].ts && N[j].dist > N[i].dist) {
                    N[j].parent = A[a].sister, N[j].ts = N[i].ts, N[j].dist = N[i].dist + 1;
                }
            }
        }
        g->time++;
        if (a >= 0) {
            N[i].next = i;
            cur = i;
            bk_augment(g, a);
            while (g->of != g->ol) {
                int o = g->orph[g->of];
                g->of = (g->of + 1) % g->ocap;
                bk_process_orphan(g, o, N[o].is_sink != 0);
            }
        } else {
            cur = -1;
        }
    }
}

static bool bk_is_source(const Bk* g, int i) { return g->n[i].parent != BK_NONE && !g->n[i].is_sink; }

// --- Images ------------------------------------------------------------------------------------------------------------------

// Area downscale of a color image to (w2, h2).
static bool rgb_resize(const RotoRGB* s, int w2, int h2, RotoRGB* d) {
    d->p = malloc(sizeof(float) * 3 * (size_t)w2 * h2);
    if (!d->p) return false;
    d->w = w2, d->h = h2;
    float sx = (float)s->w / w2, sy = (float)s->h / h2;
    for (int y = 0; y < h2; y++) {
        int y0 = (int)floorf(y * sy), y1 = (int)ceilf((y + 1) * sy);
        if (y1 <= y0) y1 = y0 + 1;
        if (y1 > s->h) y1 = s->h;
        for (int x = 0; x < w2; x++) {
            int x0 = (int)floorf(x * sx), x1 = (int)ceilf((x + 1) * sx);
            if (x1 <= x0) x1 = x0 + 1;
            if (x1 > s->w) x1 = s->w;
            double a[3] = { 0, 0, 0 };
            int c = 0;
            for (int yy = y0; yy < y1; yy++)
                for (int xx = x0; xx < x1; xx++, c++)
                    for (int k = 0; k < 3; k++) a[k] += s->p[((size_t)yy * s->w + xx) * 3 + k];
            for (int k = 0; k < 3; k++) d->p[((size_t)y * w2 + x) * 3 + k] = (float)(a[k] / (c ? c : 1));
        }
    }
    return true;
}

static void work_size(int w, int h, int target, int* ww, int* wh) {
    float s = (float)target / (float)(w > h ? w : h);
    if (s > 1.0f) s = 1.0f;
    *ww = (int)lrintf(w * s), *wh = (int)lrintf(h * s);
    if (*ww < 1) *ww = 1;
    if (*wh < 1) *wh = 1;
}

static bool rgb_to_gray(const RotoRGB* c, RotoGray* g) {
    g->p = malloc(sizeof(float) * (size_t)c->w * c->h);
    if (!g->p) return false;
    g->w = c->w, g->h = c->h;
    for (size_t i = 0; i < (size_t)c->w * c->h; i++)
        g->p[i] = 0.2126f * c->p[i * 3] + 0.7152f * c->p[i * 3 + 1] + 0.0722f * c->p[i * 3 + 2];
    return true;
}

// Chamfer (3-4) distance to the nearest pixel of the other label, in pixels (signed: + inside, - outside).
static void signed_distance(const uint8_t* lab, int w, int h, float* d) {
    const float INF = 1e9f;
    for (int pass = 0; pass < 2; pass++) {
        uint8_t want = pass ? 0 : 1; // distance of `want` pixels to the others
        float* t = d;
        // first: distance for each pixel of the label `want` to the nearest non-want pixel
        float* buf = malloc(sizeof(float) * (size_t)w * h);
        if (!buf) return;
        for (int i = 0; i < w * h; i++) buf[i] = (lab[i] != 0) == (want != 0) ? INF : 0.0f;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                float* p = &buf[(size_t)y * w + x];
                if (*p == 0) continue;
                if (x > 0) *p = fminf(*p, buf[(size_t)y * w + x - 1] + 3);
                if (y > 0) {
                    *p = fminf(*p, buf[(size_t)(y - 1) * w + x] + 3);
                    if (x > 0) *p = fminf(*p, buf[(size_t)(y - 1) * w + x - 1] + 4);
                    if (x < w - 1) *p = fminf(*p, buf[(size_t)(y - 1) * w + x + 1] + 4);
                }
            }
        for (int y = h - 1; y >= 0; y--)
            for (int x = w - 1; x >= 0; x--) {
                float* p = &buf[(size_t)y * w + x];
                if (*p == 0) continue;
                if (x < w - 1) *p = fminf(*p, buf[(size_t)y * w + x + 1] + 3);
                if (y < h - 1) {
                    *p = fminf(*p, buf[(size_t)(y + 1) * w + x] + 3);
                    if (x < w - 1) *p = fminf(*p, buf[(size_t)(y + 1) * w + x + 1] + 4);
                    if (x > 0) *p = fminf(*p, buf[(size_t)(y + 1) * w + x - 1] + 4);
                }
            }
        for (int i = 0; i < w * h; i++)
            if ((lab[i] != 0) == (want != 0)) t[i] = (want ? 1.0f : -1.0f) * buf[i] / 3.0f;
        free(buf);
    }
}

// Removes foreground islands that are small (below `min_frac` of the largest) and fills small background holes.
static void clean_islands(uint8_t* lab, int w, int h, float min_frac) {
    int n = w * h;
    int* comp = malloc(sizeof(int) * (size_t)n);
    int* stack = malloc(sizeof(int) * (size_t)n);
    if (!comp || !stack) {
        free(comp), free(stack);
        return;
    }
    for (int pass = 0; pass < 2; pass++) {
        uint8_t want = pass == 0 ? 1 : 0;
        for (int i = 0; i < n; i++) comp[i] = -1;
        int nc = 0;
        int* sizes = NULL;
        int scap = 0;
        bool* border = NULL;
        for (int i = 0; i < n; i++) {
            if (comp[i] >= 0 || (lab[i] != 0) != (want != 0)) continue;
            if (nc >= scap) {
                scap = scap ? scap * 2 : 64;
                int* ns = realloc(sizes, sizeof(int) * (size_t)scap);
                bool* nb = realloc(border, sizeof(bool) * (size_t)scap);
                if (!ns || !nb) {
                    free(ns ? ns : sizes), free(nb ? nb : border);
                    free(comp), free(stack);
                    return;
                }
                sizes = ns, border = nb;
            }
            int sp = 0, sz = 0;
            bool bd = false;
            stack[sp++] = i;
            comp[i] = nc;
            while (sp) {
                int p = stack[--sp];
                sz++;
                int x = p % w, y = p / w;
                if (x == 0 || y == 0 || x == w - 1 || y == h - 1) bd = true;
                int nb4[4] = { x > 0 ? p - 1 : -1, x < w - 1 ? p + 1 : -1, y > 0 ? p - w : -1, y < h - 1 ? p + w : -1 };
                for (int k = 0; k < 4; k++) {
                    int q = nb4[k];
                    if (q < 0 || comp[q] >= 0 || (lab[q] != 0) != (want != 0)) continue;
                    comp[q] = nc;
                    stack[sp++] = q;
                }
            }
            sizes[nc] = sz, border[nc] = bd;
            nc++;
        }
        int largest = 0;
        for (int c = 0; c < nc; c++)
            if (sizes[c] > largest) largest = sizes[c];
        for (int i = 0; i < n; i++) {
            int c = comp[i];
            if (c < 0) continue;
            bool drop = pass == 0 ? sizes[c] < largest * min_frac
                                  : (!border[c] && sizes[c] < (int)(n * 0.0005f) + 4); // holes: only tiny ones
            if (drop) lab[i] = (uint8_t)(1 - want);
        }
        free(sizes), free(border);
    }
    free(comp), free(stack);
}

// --- Graph cut over a set of pixels ------------------------------------------------------------------------------------------

// lab: 0 background, 1 foreground (hard), 2 free (in the cut), out: the cut's labels of the free pixels (0/1).
// prior (NULL or 0..1 per pixel): the probability of foreground from the previous frame.
static bool graph_cut(const RotoRGB* img, const uint8_t* lab, const Gmm* fg, const Gmm* bg, const float* prior,
                      float prior_w, float gamma, uint8_t* out) {
    int w = img->w, h = img->h, n = w * h;
    int* idx = malloc(sizeof(int) * (size_t)n);
    if (!idx) return false;
    int nn = 0;
    for (int i = 0; i < n; i++) idx[i] = lab[i] == 2 ? nn++ : -1;
    if (nn == 0) {
        free(idx);
        for (int i = 0; i < n; i++) out[i] = lab[i] == 1;
        return true;
    }
    // beta from the mean squared color difference of the free pixels' neighbors
    double sum = 0;
    long cnt = 0;
    static const int dx[4] = { 1, 0, 1, -1 }, dy[4] = { 0, 1, 1, 1 };
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            int i = y * w + x;
            if (idx[i] < 0) continue;
            for (int k = 0; k < 4; k++) {
                int xx = x + dx[k], yy = y + dy[k];
                if (xx < 0 || yy < 0 || xx >= w || yy >= h) continue;
                const float *a = img->p + (size_t)i * 3, *b = img->p + ((size_t)yy * w + xx) * 3;
                sum += (a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2]);
                cnt++;
            }
        }
    double beta = cnt && sum > 0 ? 1.0 / (2.0 * sum / cnt) : 0.0;
    Bk g;
    if (!bk_init(&g, nn, nn * 8 + 8)) {
        bk_free(&g);
        free(idx);
        return false;
    }
    const float K = 1e6f;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            int i = y * w + x, v = idx[i];
            if (v < 0) continue;
            const float* c = img->p + (size_t)i * 3;
            double lf = gmm_logp(fg, c), lb = gmm_logp(bg, c);
            double cs = -lb, ct = -lf; // source = foreground: cutting the source edge costs -log p(bg)
            if (prior) {
                float pr = prior[i];
                pr = pr < 0.02f ? 0.02f : (pr > 0.98f ? 0.98f : pr);
                cs += -prior_w * log(1.0 - pr) * 3.0;
                ct += -prior_w * log(pr) * 3.0;
            }
            float src = (float)(ct > cs ? 0 : 0); // normalized below
            double m = cs < ct ? cs : ct;
            src = (float)(cs - m);
            float snk = (float)(ct - m);
            // edges to hard neighbors: their terminal
            for (int k = 0; k < 8; k++) {
                static const int ex[8] = { 1, -1, 0, 0, 1, 1, -1, -1 }, ey[8] = { 0, 0, 1, -1, 1, -1, 1, -1 };
                int xx = x + ex[k], yy = y + ey[k];
                if (xx < 0 || yy < 0 || xx >= w || yy >= h) continue;
                int j = yy * w + xx;
                const float* b = img->p + (size_t)j * 3;
                double d2 = (c[0] - b[0]) * (c[0] - b[0]) + (c[1] - b[1]) * (c[1] - b[1]) + (c[2] - b[2]) * (c[2] - b[2]);
                float wgt = (float)(gamma * exp(-beta * d2) / (k < 4 ? 1.0 : 1.41421356));
                if (idx[j] >= 0) {
                    if (k == 0 || k == 2 || k == 4 || k == 5) bk_edge(&g, v, idx[j], wgt, wgt); // each pair once
                } else if (lab[j] == 1) {
                    src += wgt;
                } else {
                    snk += wgt;
                }
            }
            bk_tweights(&g, v, src, snk);
        }
    (void)K;
    bk_maxflow(&g);
    for (int i = 0; i < n; i++) out[i] = idx[i] >= 0 ? (bk_is_source(&g, idx[i]) ? 1 : 0) : (lab[i] == 1);
    bk_free(&g);
    free(idx);
    return true;
}

// --- Matting: a color guided filter on the boundary band ---------------------------------------------------------------------

// Box mean over (2r+1)^2 windows clipped at the borders, in place on n channels (interleaved by planes: c * w*h).
typedef struct BoxJob {
    float* data;
    float* tmp;
    int w, h, r;
} BoxJob;

static void box_rows(void* arg, int y) {
    BoxJob* j = arg;
    const float* in = j->data + (size_t)y * j->w;
    float* out = j->tmp + (size_t)y * j->w;
    double s = 0;
    int r = j->r, w = j->w;
    for (int x = 0; x <= r && x < w; x++) s += in[x];
    for (int x = 0; x < w; x++) {
        int a = x - r, b = x + r;
        int c = (b < w ? b : w - 1) - (a > 0 ? a : 0) + 1;
        out[x] = (float)(s / c);
        if (b + 1 < w) s += in[b + 1];
        if (a >= 0) s -= in[a];
    }
}

static void box_cols(void* arg, int x) {
    BoxJob* j = arg;
    double s = 0;
    int r = j->r, h = j->h, w = j->w;
    for (int y = 0; y <= r && y < h; y++) s += j->tmp[(size_t)y * w + x];
    for (int y = 0; y < h; y++) {
        int a = y - r, b = y + r;
        int c = (b < h ? b : h - 1) - (a > 0 ? a : 0) + 1;
        j->data[(size_t)y * w + x] = (float)(s / c);
        if (b + 1 < h) s += j->tmp[(size_t)(b + 1) * w + x];
        if (a >= 0) s -= j->tmp[(size_t)a * w + x];
    }
}

// Runs fn over [0, n) in blocks of `block` on the pool, or here when the work is small (waking the pool costs more
// than a small image, and on a busy machine the workers can come late).
typedef struct BlockJob {
    void (*fn)(void* arg, int i);
    void* arg;
    int n, block;
} BlockJob;

static void block_run(void* arg, int b) {
    BlockJob* j = arg;
    int e = (b + 1) * j->block < j->n ? (b + 1) * j->block : j->n;
    for (int i = b * j->block; i < e; i++) j->fn(j->arg, i);
}

static void par_blocks(int n, int block, long work, void (*fn)(void* arg, int i), void* arg) {
    if (work < 400000 || n <= block) {
        for (int i = 0; i < n; i++) fn(arg, i);
        return;
    }
    BlockJob j = { fn, arg, n, block };
    tl_parallel_for((n + block - 1) / block, block_run, &j);
}

static void box_mean(float* plane, float* tmp, int w, int h, int r) {
    BoxJob j = { plane, tmp, w, h, r };
    par_blocks(h, 16, (long)w * h, box_rows, &j);
    par_blocks(w, 16, (long)w * h, box_cols, &j);
}

static bool guided_filter(const RotoRGB* img, int x0, int y0, int w, int h, float* p, int r, float eps);
bool roto_guided_filter(const RotoRGB* img, int x0, int y0, int w, int h, float* p, int r, float eps) {
    return guided_filter(img, x0, y0, w, h, p, r, eps);
}

// alpha (float 0..1, w * h of the crop) refined by the guide (crop of the image), in place.
static bool guided_filter(const RotoRGB* img, int x0, int y0, int w, int h, float* p, int r, float eps) {
    size_t n = (size_t)w * h;
    float* ch = malloc(sizeof(float) * n * 14);
    if (!ch) return false;
    float *I0 = ch, *I1 = ch + n, *I2 = ch + 2 * n, *P = ch + 3 * n, *IP0 = ch + 4 * n, *IP1 = ch + 5 * n,
          *IP2 = ch + 6 * n, *II00 = ch + 7 * n, *II01 = ch + 8 * n, *II02 = ch + 9 * n, *II11 = ch + 10 * n,
          *II12 = ch + 11 * n, *II22 = ch + 12 * n, *tmp = ch + 13 * n;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            size_t i = (size_t)y * w + x;
            const float* c = img->p + ((size_t)(y + y0) * img->w + (x + x0)) * 3;
            I0[i] = c[0], I1[i] = c[1], I2[i] = c[2], P[i] = p[i];
            IP0[i] = c[0] * p[i], IP1[i] = c[1] * p[i], IP2[i] = c[2] * p[i];
            II00[i] = c[0] * c[0], II01[i] = c[0] * c[1], II02[i] = c[0] * c[2];
            II11[i] = c[1] * c[1], II12[i] = c[1] * c[2], II22[i] = c[2] * c[2];
        }
    for (int k = 0; k < 13; k++) box_mean(ch + (size_t)k * n, tmp, w, h, r);
    // a (3) and b per pixel into IP0..2 and P
    for (size_t i = 0; i < n; i++) {
        double m0 = I0[i], m1 = I1[i], m2 = I2[i], mp = P[i];
        double c0 = IP0[i] - m0 * mp, c1 = IP1[i] - m1 * mp, c2 = IP2[i] - m2 * mp;
        double s00 = II00[i] - m0 * m0 + eps, s01 = II01[i] - m0 * m1, s02 = II02[i] - m0 * m2;
        double s11 = II11[i] - m1 * m1 + eps, s12 = II12[i] - m1 * m2, s22 = II22[i] - m2 * m2 + eps;
        double i00 = s11 * s22 - s12 * s12, i01 = s02 * s12 - s01 * s22, i02 = s01 * s12 - s02 * s11;
        double i11 = s00 * s22 - s02 * s02, i12 = s02 * s01 - s00 * s12, i22 = s00 * s11 - s01 * s01;
        double det = s00 * i00 + s01 * i01 + s02 * i02;
        if (fabs(det) < 1e-20) det = 1e-20;
        double a0 = (i00 * c0 + i01 * c1 + i02 * c2) / det, a1 = (i01 * c0 + i11 * c1 + i12 * c2) / det,
               a2 = (i02 * c0 + i12 * c1 + i22 * c2) / det;
        IP0[i] = (float)a0, IP1[i] = (float)a1, IP2[i] = (float)a2;
        P[i] = (float)(mp - a0 * m0 - a1 * m1 - a2 * m2);
    }
    box_mean(IP0, tmp, w, h, r), box_mean(IP1, tmp, w, h, r), box_mean(IP2, tmp, w, h, r), box_mean(P, tmp, w, h, r);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            size_t i = (size_t)y * w + x;
            const float* c = img->p + ((size_t)(y + y0) * img->w + (x + x0)) * 3;
            float q = IP0[i] * c[0] + IP1[i] * c[1] + IP2[i] * c[2] + P[i];
            p[i] = q < 0 ? 0 : (q > 1 ? 1 : q);
        }
    free(ch);
    return true;
}

// The full-resolution matte from a working-resolution label: upsampled, cut again in a band around the boundary with
// the color models, then the band softened by the guided filter.
static bool finish_crop(const RotoRGB* img, int ox, int oy, int fw, int fh, const uint8_t* wlab, int ww, int wh,
                        const Gmm* fg, const Gmm* bg, const RotoAutoParams* p, uint8_t* alpha) {
    int w = img->w, h = img->h, n = w * h;
    uint8_t* lab = malloc((size_t)n);
    float* dist = malloc(sizeof(float) * (size_t)n);
    if (!lab || !dist) {
        free(lab), free(dist);
        return false;
    }
    // bilinear upsampling of the 0/1 label, threshold 0.5
    for (int y = 0; y < h; y++) {
        float sy = ((float)(y + oy) + 0.5f) * (float)wh / (float)fh - 0.5f;
        int y0 = (int)floorf(sy);
        float fy = sy - (float)y0;
        int ya = y0 < 0 ? 0 : (y0 >= wh ? wh - 1 : y0), yb = y0 + 1 >= wh ? wh - 1 : (y0 + 1 < 0 ? 0 : y0 + 1);
        for (int x = 0; x < w; x++) {
            float sx = ((float)(x + ox) + 0.5f) * (float)ww / (float)fw - 0.5f;
            int x0 = (int)floorf(sx);
            float fx = sx - (float)x0;
            int xa = x0 < 0 ? 0 : (x0 >= ww ? ww - 1 : x0), xb = x0 + 1 >= ww ? ww - 1 : (x0 + 1 < 0 ? 0 : x0 + 1);
            float v = (wlab[ya * ww + xa] * (1 - fx) + wlab[ya * ww + xb] * fx) * (1 - fy) +
                      (wlab[yb * ww + xa] * (1 - fx) + wlab[yb * ww + xb] * fx) * fy;
            lab[(size_t)y * w + x] = v >= 0.5f;
        }
    }
    bool full = ww == fw && wh == fh;
    float scale = (float)fw / (float)ww;
    int band = p->refine_band + (int)ceilf(scale);
    signed_distance(lab, w, h, dist);
    if (!full && fg->k && bg->k) { // the second cut in the band
        uint8_t* tri = malloc((size_t)n);
        uint8_t* out = malloc((size_t)n);
        if (tri && out) {
            for (int i = 0; i < n; i++) tri[i] = fabsf(dist[i]) <= (float)band ? 2 : lab[i];
            if (graph_cut(img, tri, fg, bg, NULL, 0.0f, p->smoothness, out)) {
                memcpy(lab, out, (size_t)n);
                clean_islands(lab, w, h, 0.002f);
                signed_distance(lab, w, h, dist);
            }
        }
        free(tri), free(out);
    }
    // matting in the band's bounding box
    int r = p->matting_radius;
    int bx0 = w, by0 = h, bx1 = -1, by1 = -1;
    int mband = r > 0 ? r + 1 : 0;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            if (fabsf(dist[(size_t)y * w + x]) <= (float)mband) {
                if (x < bx0) bx0 = x;
                if (x > bx1) bx1 = x;
                if (y < by0) by0 = y;
                if (y > by1) by1 = y;
            }
    for (int i = 0; i < n; i++) alpha[i] = lab[i] ? 255 : 0;
    if (r > 0 && bx1 >= bx0) {
        bx0 = bx0 - r > 0 ? bx0 - r : 0, by0 = by0 - r > 0 ? by0 - r : 0;
        bx1 = bx1 + r < w - 1 ? bx1 + r : w - 1, by1 = by1 + r < h - 1 ? by1 + r : h - 1;
        int cw = bx1 - bx0 + 1, chh = by1 - by0 + 1;
        float* pa = malloc(sizeof(float) * (size_t)cw * chh);
        if (pa) {
            for (int y = 0; y < chh; y++)
                for (int x = 0; x < cw; x++) pa[(size_t)y * cw + x] = lab[(size_t)(y + by0) * w + x + bx0];
            if (guided_filter(img, bx0, by0, cw, chh, pa, r, p->matting_eps))
                for (int y = 0; y < chh; y++)
                    for (int x = 0; x < cw; x++) {
                        size_t i = (size_t)(y + by0) * w + x + bx0;
                        if (fabsf(dist[i]) <= (float)mband) alpha[i] = (uint8_t)lrintf(pa[(size_t)y * cw + x] * 255.0f);
                    }
            free(pa);
        }
    }
    free(lab), free(dist);
    return true;
}

// The full-resolution matte: only a crop around the working label's boundary is refined (the rest is uniform: the
// label, nearest), so the cost follows the object's outline, not the frame.
static bool finish_full(const RotoRGB* img, const uint8_t* wlab, int ww, int wh, const Gmm* fg, const Gmm* bg,
                        const RotoAutoParams* p, uint8_t* alpha) {
    int w = img->w, h = img->h;
    int bx0 = ww, by0 = wh, bx1 = -1, by1 = -1;
    for (int y = 0; y < wh; y++)
        for (int x = 0; x < ww; x++) {
            uint8_t v = wlab[y * ww + x];
            if ((x + 1 < ww && wlab[y * ww + x + 1] != v) || (y + 1 < wh && wlab[(y + 1) * ww + x] != v)) {
                if (x < bx0) bx0 = x;
                if (x + 1 > bx1) bx1 = x + 1;
                if (y < by0) by0 = y;
                if (y + 1 > by1) by1 = y + 1;
            }
        }
    // everything at the nearest working label first
    for (int y = 0; y < h; y++) {
        int sy = (int)((float)y * (float)wh / (float)h);
        if (sy >= wh) sy = wh - 1;
        for (int x = 0; x < w; x++) {
            int sx = (int)((float)x * (float)ww / (float)w);
            if (sx >= ww) sx = ww - 1;
            alpha[(size_t)y * w + x] = wlab[sy * ww + sx] ? 255 : 0;
        }
    }
    if (bx1 < 0) return true; // no boundary
    float sc = (float)w / (float)ww;
    int margin = (int)ceilf((float)(p->refine_band + p->matting_radius + 4) + 3.0f * sc);
    int x0 = (int)floorf(bx0 * sc) - margin, y0 = (int)floorf(by0 * sc) - margin;
    int x1 = (int)ceilf(bx1 * sc) + margin, y1 = (int)ceilf(by1 * sc) + margin;
    x0 = x0 < 0 ? 0 : x0, y0 = y0 < 0 ? 0 : y0, x1 = x1 > w ? w : x1, y1 = y1 > h ? h : y1;
    int cw = x1 - x0, chh = y1 - y0;
    RotoRGB crop = { cw, chh, malloc(sizeof(float) * 3 * (size_t)cw * chh) };
    uint8_t* ca = malloc((size_t)cw * chh);
    bool ok = crop.p && ca;
    if (ok) {
        for (int y = 0; y < chh; y++) memcpy(crop.p + (size_t)y * cw * 3, img->p + ((size_t)(y + y0) * w + x0) * 3, sizeof(float) * 3 * cw);
        ok = finish_crop(&crop, x0, y0, w, h, wlab, ww, wh, fg, bg, p, ca);
        if (ok)
            for (int y = 0; y < chh; y++) memcpy(alpha + (size_t)(y + y0) * w + x0, ca + (size_t)y * cw, (size_t)cw);
    }
    free(crop.p), free(ca);
    return ok;
}

// --- Segmentation -----------------------------------------------------------------------------------------------------------

bool roto_auto_segment(const RotoRGB* img, const RotoSeedPx* seed, const RotoAutoParams* pp, RotoModel* model,
                       uint8_t* alpha) {
    RotoAutoParams def;
    if (!pp) {
        roto_auto_params_default(&def);
        pp = &def;
    }
    int ww, wh;
    work_size(img->w, img->h, pp->work_size, &ww, &wh);
    float s = (float)ww / (float)img->w;
    RotoRGB wi = { 0 };
    bool scaled = ww != img->w || wh != img->h;
    if (scaled) {
        if (!rgb_resize(img, ww, wh, &wi)) return false;
    } else {
        wi = *img;
    }
    int n = ww * wh;
    uint8_t* tri = malloc((size_t)n); // 0 bg hard, 1 fg hard, 2 free
    uint8_t* cur = malloc((size_t)n); // the current labels (0 / 1)
    uint8_t* out = malloc((size_t)n);
    bool ok = tri && cur && out;
    float box[4];
    bool has_box = seed && seed->box[2] > seed->box[0] && seed->box[3] > seed->box[1];
    if (ok) {
        if (has_box) {
            for (int k = 0; k < 4; k++) box[k] = seed->box[k] * s;
        } else { // the positive clicks' box, grown
            float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
            int np = 0;
            for (int k = 0; seed && k < seed->count; k++)
                if (seed->pts[k][2] > 0.5f) {
                    x0 = fminf(x0, seed->pts[k][0] * s), x1 = fmaxf(x1, seed->pts[k][0] * s);
                    y0 = fminf(y0, seed->pts[k][1] * s), y1 = fmaxf(y1, seed->pts[k][1] * s);
                    np++;
                }
            if (np == 0) ok = false;
            float gw = fmaxf(x1 - x0, (float)ww * 0.15f), gh = fmaxf(y1 - y0, (float)wh * 0.15f);
            box[0] = x0 - gw, box[1] = y0 - gh, box[2] = x1 + gw, box[3] = y1 + gh;
        }
    }
    if (ok) {
        for (int y = 0; y < wh; y++)
            for (int x = 0; x < ww; x++) {
                bool in = x + 0.5f >= box[0] && x + 0.5f <= box[2] && y + 0.5f >= box[1] && y + 0.5f <= box[3];
                // without a box every pixel is free and the start is the area around the clicks (GrabCut then
                // grows or shrinks it by the colors)
                tri[y * ww + x] = in || !has_box ? 2 : 0;
                cur[y * ww + x] = in;
            }
        float rad0 = (seed && seed->radius > 0 ? seed->radius : 6.0f) * s;
        for (int k = 0; seed && k < seed->count; k++) {
            float rad = seed->radii && seed->radii[k] > 0 ? seed->radii[k] * s : rad0;
            if (rad < 1.5f) rad = 1.5f;
            float cx = seed->pts[k][0] * s, cy = seed->pts[k][1] * s;
            uint8_t v = seed->pts[k][2] > 0.5f ? 1 : 0;
            for (int y = (int)(cy - rad); y <= (int)(cy + rad); y++)
                for (int x = (int)(cx - rad); x <= (int)(cx + rad); x++) {
                    if (x < 0 || y < 0 || x >= ww || y >= wh) continue;
                    if ((x + 0.5f - cx) * (x + 0.5f - cx) + (y + 0.5f - cy) * (y + 0.5f - cy) > rad * rad) continue;
                    tri[y * ww + x] = v;
                    cur[y * ww + x] = v;
                }
        }
        // a box that covers the whole frame has no background: its border ring is the background's sample
        int nbg = 0;
        for (int i = 0; i < n; i++) nbg += tri[i] == 0;
        uint8_t* fitlab = malloc((size_t)n);
        ok = fitlab != NULL;
        Gmm fg, bg;
        memset(&fg, 0, sizeof fg), memset(&bg, 0, sizeof bg);
        for (int it = 0; ok && it < (pp->iterations > 0 ? pp->iterations : 1); it++) {
            for (int i = 0; i < n; i++) fitlab[i] = tri[i] == 0 ? 0 : (tri[i] == 1 ? 1 : cur[i]);
            if (nbg == 0) {
                for (int y = 0; y < wh; y++)
                    for (int x = 0; x < ww; x++)
                        if (x < 2 || y < 2 || x >= ww - 2 || y >= wh - 2) fitlab[y * ww + x] = 0;
            }
            gmm_refit(&fg, wi.p, fitlab, n, 1, it > 0);
            gmm_refit(&bg, wi.p, fitlab, n, 0, it > 0);
            if (!graph_cut(&wi, tri, &fg, &bg, NULL, 0, pp->smoothness, out)) {
                ok = false;
                break;
            }
            bool same = memcmp(out, cur, (size_t)n) == 0;
            memcpy(cur, out, (size_t)n);
            if (same && it > 0) break;
        }
        free(fitlab);
        if (ok) {
            clean_islands(cur, ww, wh, 0.01f);
            if (model) model->fg = fg, model->bg = bg, model->valid = true;
            ok = finish_full(img, cur, ww, wh, &fg, &bg, pp, alpha);
        }
    }
    free(tri), free(cur), free(out);
    if (scaled) roto_rgb_free(&wi);
    return ok;
}

// --- Optical flow (DIS-like) -------------------------------------------------------------------------------------------------

typedef struct FlowLevel {
    int w, h;
    float *a, *b, *bx, *by; // a, b and b's gradients
    float *u, *v;
} FlowLevel;

static float* half(const float* s, int w, int h, int* w2, int* h2) {
    *w2 = (w + 1) / 2, *h2 = (h + 1) / 2;
    float* d = malloc(sizeof(float) * (size_t)*w2 * *h2);
    if (!d) return NULL;
    for (int y = 0; y < *h2; y++)
        for (int x = 0; x < *w2; x++) {
            float a = 0;
            int c = 0;
            for (int dy = 0; dy < 2; dy++)
                for (int dx = 0; dx < 2; dx++) {
                    int xx = 2 * x + dx, yy = 2 * y + dy;
                    if (xx < w && yy < h) a += s[(size_t)yy * w + xx], c++;
                }
            d[(size_t)y * *w2 + x] = a / c;
        }
    return d;
}

static inline float samp(const float* p, int w, int h, float x, float y) {
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x > w - 1) x = (float)(w - 1);
    if (y > h - 1) y = (float)(h - 1);
    int x0 = (int)x, y0 = (int)y;
    int x1 = x0 + 1 < w ? x0 + 1 : x0, y1 = y0 + 1 < h ? y0 + 1 : y0;
    float fx = x - x0, fy = y - y0;
    return (p[(size_t)y0 * w + x0] * (1 - fx) + p[(size_t)y0 * w + x1] * fx) * (1 - fy) +
           (p[(size_t)y1 * w + x0] * (1 - fx) + p[(size_t)y1 * w + x1] * fx) * fy;
}

#define FP 8 // patch size
#define FS 4 // stride

typedef struct PatchJob {
    FlowLevel* L;
    const float *u0, *v0; // the initial flow (upsampled), w * h
    int nx, ny;
    float *pu, *pv;       // per patch
} PatchJob;

static void patch_row(void* arg, int py) {
    PatchJob* j = arg;
    FlowLevel* L = j->L;
    int w = L->w, h = L->h;
    for (int px = 0; px < j->nx; px++) {
        int x0 = px * FS, y0 = py * FS;
        if (x0 > w - FP) x0 = w - FP;
        if (y0 > h - FP) y0 = h - FP;
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        int cx = x0 + FP / 2 < w ? x0 + FP / 2 : w - 1, cy = y0 + FP / 2 < h ? y0 + FP / 2 : h - 1;
        float u = j->u0[(size_t)cy * w + cx], v = j->v0[(size_t)cy * w + cx];
        double H00 = 0, H01 = 0, H11 = 0, mb = 0;
        int pw = FP < w ? FP : w, ph = FP < h ? FP : h;
        for (int y = 0; y < ph; y++)
            for (int x = 0; x < pw; x++) {
                size_t i = (size_t)(y0 + y) * w + x0 + x;
                H00 += L->bx[i] * L->bx[i], H01 += L->bx[i] * L->by[i], H11 += L->by[i] * L->by[i];
                mb += L->b[i];
            }
        mb /= pw * ph;
        double det = H00 * H11 - H01 * H01;
        float bu = u, bv = v;
        if (det > 1e-10) {
            // one pass per iteration: the patch's samples of a, their mean removed analytically
            double sbx = 0, sby = 0, sbxb = 0, sbyb = 0, sbb = 0;
            for (int y = 0; y < ph; y++)
                for (int x = 0; x < pw; x++) {
                    size_t i = (size_t)(y0 + y) * w + x0 + x;
                    double bd = L->b[i] - mb;
                    sbx += L->bx[i], sby += L->by[i], sbxb += L->bx[i] * bd, sbyb += L->by[i] * bd, sbb += bd * bd;
                }
            double N = (double)(pw * ph), e0 = -1, e = 0;
            for (int it = 0; it <= 8; it++) {
                double sa = 0, saa = 0, sab = 0, sbxa = 0, sbya = 0;
                for (int y = 0; y < ph; y++) {
                    size_t i = (size_t)(y0 + y) * w + x0;
                    for (int x = 0; x < pw; x++, i++) {
                        double a = samp(L->a, w, h, (float)(x0 + x) + u, (float)(y0 + y) + v);
                        sa += a, saa += a * a, sab += a * (L->b[i] - mb), sbxa += L->bx[i] * a, sbya += L->by[i] * a;
                    }
                }
                double ma = sa / N;
                e = saa - N * ma * ma - 2 * sab + sbb;
                if (it == 0) e0 = e;
                if (it == 8) break; // the last pass only measured the result
                double gx = sbxa - ma * sbx - sbxb, gy = sbya - ma * sby - sbyb;
                double du = (H11 * gx - H01 * gy) / det, dv = (H00 * gy - H01 * gx) / det;
                u -= (float)du, v -= (float)dv;
                if (du * du + dv * dv < 1e-4) {
                    it = 7; // measure once more, then stop
                }
            }
            // keep the result only when it explains the patch better
            if (e <= e0 && isfinite(u) && isfinite(v)) bu = u, bv = v;
        }
        j->pu[(size_t)py * j->nx + px] = bu, j->pv[(size_t)py * j->nx + px] = bv;
    }
}

static void median3(float* f, int w, int h) {
    float* t = malloc(sizeof(float) * (size_t)w * h);
    if (!t) return;
    memcpy(t, f, sizeof(float) * (size_t)w * h);
    for (int y = 1; y < h - 1; y++)
        for (int x = 1; x < w - 1; x++) {
            float v[9];
            int k = 0;
            for (int dy = -1; dy <= 1; dy++)
                for (int dx = -1; dx <= 1; dx++) v[k++] = t[(size_t)(y + dy) * w + x + dx];
            for (int a = 1; a < 9; a++) { // insertion sort
                float x2 = v[a];
                int b = a - 1;
                while (b >= 0 && v[b] > x2) v[b + 1] = v[b], b--;
                v[b + 1] = x2;
            }
            f[(size_t)y * w + x] = v[4];
        }
    free(t);
}

bool roto_flow(const RotoGray* ga, const RotoGray* gb, float* fx, float* fy) {
    FlowLevel lv[10];
    memset(lv, 0, sizeof lv);
    int nl = 0;
    lv[0].w = ga->w, lv[0].h = ga->h;
    lv[0].a = malloc(sizeof(float) * (size_t)ga->w * ga->h);
    lv[0].b = malloc(sizeof(float) * (size_t)ga->w * ga->h);
    bool ok = lv[0].a && lv[0].b;
    if (ok) {
        memcpy(lv[0].a, ga->p, sizeof(float) * (size_t)ga->w * ga->h);
        memcpy(lv[0].b, gb->p, sizeof(float) * (size_t)ga->w * ga->h);
        nl = 1;
        while (nl < 10 && lv[nl - 1].w >= 2 * FP * 2 && lv[nl - 1].h >= 2 * FP * 2) {
            FlowLevel* p = &lv[nl - 1];
            FlowLevel* q = &lv[nl];
            q->a = half(p->a, p->w, p->h, &q->w, &q->h);
            int w2, h2;
            q->b = half(p->b, p->w, p->h, &w2, &h2);
            if (!q->a || !q->b) {
                free(q->a), free(q->b);
                memset(q, 0, sizeof *q);
                break;
            }
            nl++;
        }
    }
    float *pu = NULL, *pv = NULL, *u0 = NULL, *v0 = NULL;
    for (int L = nl - 1; ok && L >= 0; L--) {
        FlowLevel* l = &lv[L];
        int w = l->w, h = l->h;
        size_t n = (size_t)w * h;
        l->bx = malloc(sizeof(float) * n), l->by = malloc(sizeof(float) * n);
        l->u = malloc(sizeof(float) * n), l->v = malloc(sizeof(float) * n);
        free(u0), free(v0);
        u0 = malloc(sizeof(float) * n), v0 = malloc(sizeof(float) * n);
        if (!l->bx || !l->by || !l->u || !l->v || !u0 || !v0) {
            ok = false;
            break;
        }
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                int xa = x > 0 ? x - 1 : x, xb = x < w - 1 ? x + 1 : x, ya = y > 0 ? y - 1 : y, yb = y < h - 1 ? y + 1 : y;
                l->bx[(size_t)y * w + x] = (l->b[(size_t)y * w + xb] - l->b[(size_t)y * w + xa]) / (float)(xb - xa ? xb - xa : 1);
                l->by[(size_t)y * w + x] = (l->b[(size_t)yb * w + x] - l->b[(size_t)ya * w + x]) / (float)(yb - ya ? yb - ya : 1);
            }
        // initial flow: the coarser level's, doubled
        if (L == nl - 1) {
            memset(u0, 0, sizeof(float) * n), memset(v0, 0, sizeof(float) * n);
        } else {
            FlowLevel* c = &lv[L + 1];
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++) {
                    float sx = ((float)x + 0.5f) * 0.5f - 0.5f, sy = ((float)y + 0.5f) * 0.5f - 0.5f;
                    u0[(size_t)y * w + x] = 2.0f * samp(c->u, c->w, c->h, sx, sy);
                    v0[(size_t)y * w + x] = 2.0f * samp(c->v, c->w, c->h, sx, sy);
                }
        }
        int nx = (w - FP) / FS + 2, ny = (h - FP) / FS + 2;
        if (nx < 1) nx = 1;
        if (ny < 1) ny = 1;
        free(pu), free(pv);
        pu = malloc(sizeof(float) * (size_t)nx * ny), pv = malloc(sizeof(float) * (size_t)nx * ny);
        if (!pu || !pv) {
            ok = false;
            break;
        }
        PatchJob pj = { l, u0, v0, nx, ny, pu, pv };
        par_blocks(ny, 4, (long)nx * ny * 600, patch_row, &pj);
        // densification: patches covering a pixel, weighted by how well each explains it
        float* ws = calloc(n, sizeof(float));
        if (!ws) {
            ok = false;
            break;
        }
        memset(l->u, 0, sizeof(float) * n), memset(l->v, 0, sizeof(float) * n);
        for (int py = 0; py < ny; py++)
            for (int px = 0; px < nx; px++) {
                int x0 = px * FS, y0 = py * FS;
                if (x0 > w - FP) x0 = w - FP;
                if (y0 > h - FP) y0 = h - FP;
                if (x0 < 0) x0 = 0;
                if (y0 < 0) y0 = 0;
                float u = pu[(size_t)py * nx + px], v = pv[(size_t)py * nx + px];
                int pw = FP < w ? FP : w, ph = FP < h ? FP : h;
                for (int y = 0; y < ph; y++)
                    for (int x = 0; x < pw; x++) {
                        size_t i = (size_t)(y0 + y) * w + x0 + x;
                        float d = samp(l->a, w, h, (float)(x0 + x) + u, (float)(y0 + y) + v) - l->b[i];
                        float wt = 1.0f / fmaxf(fabsf(d) * 255.0f, 1.0f);
                        l->u[i] += wt * u, l->v[i] += wt * v, ws[i] += wt;
                    }
            }
        for (size_t i = 0; i < n; i++)
            if (ws[i] > 0) l->u[i] /= ws[i], l->v[i] /= ws[i];
            else l->u[i] = u0[i], l->v[i] = v0[i];
        free(ws);
        median3(l->u, w, h), median3(l->v, w, h);
    }
    if (ok) {
        memcpy(fx, lv[0].u, sizeof(float) * (size_t)ga->w * ga->h);
        memcpy(fy, lv[0].v, sizeof(float) * (size_t)ga->w * ga->h);
    }
    free(pu), free(pv), free(u0), free(v0);
    for (int i = 0; i < 10; i++) free(lv[i].a), free(lv[i].b), free(lv[i].bx), free(lv[i].by), free(lv[i].u), free(lv[i].v);
    return ok;
}

// The flow at most ~side pixels wide, upsampled.
bool roto_flow_limited(const RotoGray* a, const RotoGray* b, int side, float* fx, float* fy) {
    if ((a->w > a->h ? a->w : a->h) <= side) return roto_flow(a, b, fx, fy);
    int w2, h2;
    RotoGray a2 = { 0 }, b2 = { 0 };
    a2.p = half(a->p, a->w, a->h, &w2, &h2);
    b2.p = half(b->p, b->w, b->h, &w2, &h2);
    a2.w = b2.w = w2, a2.h = b2.h = h2;
    float* u = malloc(sizeof(float) * (size_t)w2 * h2);
    float* v = malloc(sizeof(float) * (size_t)w2 * h2);
    bool ok = a2.p && b2.p && u && v && roto_flow_limited(&a2, &b2, side, u, v);
    if (ok)
        for (int y = 0; y < a->h; y++)
            for (int x = 0; x < a->w; x++) {
                float sx = ((float)x + 0.5f) * 0.5f - 0.5f, sy = ((float)y + 0.5f) * 0.5f - 0.5f;
                fx[(size_t)y * a->w + x] = 2.0f * samp(u, w2, h2, sx, sy);
                fy[(size_t)y * a->w + x] = 2.0f * samp(v, w2, h2, sx, sy);
            }
    free(a2.p), free(b2.p), free(u), free(v);
    return ok;
}
// At most ~400 pixels wide: enough to carry the matte (the band's cut finds the edge).
static bool flow_fast(const RotoGray* a, const RotoGray* b, float* fx, float* fy) { return roto_flow_limited(a, b, 400, fx, fy); }

// --- Propagation -------------------------------------------------------------------------------------------------------------

static bool alpha_resize(const uint8_t* a, int w, int h, int w2, int h2, float* out) {
    float sx = (float)w / w2, sy = (float)h / h2;
    for (int y = 0; y < h2; y++) {
        int y0 = (int)floorf(y * sy), y1 = (int)ceilf((y + 1) * sy);
        if (y1 <= y0) y1 = y0 + 1;
        if (y1 > h) y1 = h;
        for (int x = 0; x < w2; x++) {
            int x0 = (int)floorf(x * sx), x1 = (int)ceilf((x + 1) * sx);
            if (x1 <= x0) x1 = x0 + 1;
            if (x1 > w) x1 = w;
            double s = 0;
            int c = 0;
            for (int yy = y0; yy < y1; yy++)
                for (int xx = x0; xx < x1; xx++, c++) s += a[(size_t)yy * w + xx];
            out[(size_t)y * w2 + x] = (float)(s / (c ? c : 1) / 255.0);
        }
    }
    return true;
}

bool roto_auto_propagate(const RotoRGB* prev, const uint8_t* prev_alpha, const RotoRGB* next, const RotoAutoParams* pp,
                         RotoModel* model, uint8_t* next_alpha) {
    RotoAutoParams def;
    if (!pp) {
        roto_auto_params_default(&def);
        pp = &def;
    }
    int ww, wh;
    work_size(next->w, next->h, pp->work_size, &ww, &wh);
    bool scaled = ww != next->w || wh != next->h;
    RotoRGB pw = { 0 }, nw = { 0 };
    RotoGray ga = { 0 }, gb = { 0 };
    int n = ww * wh;
    float* pa = malloc(sizeof(float) * (size_t)n);
    float* prior = malloc(sizeof(float) * (size_t)n);
    float* fx = malloc(sizeof(float) * (size_t)n);
    float* fy = malloc(sizeof(float) * (size_t)n);
    uint8_t* lab = malloc((size_t)n);
    uint8_t* tri = malloc((size_t)n);
    uint8_t* out = malloc((size_t)n);
    float* dist = malloc(sizeof(float) * (size_t)n);
    bool ok = pa && prior && fx && fy && lab && tri && out && dist;
    if (ok && scaled) ok = rgb_resize(prev, ww, wh, &pw) && rgb_resize(next, ww, wh, &nw);
    else if (ok) pw = *prev, nw = *next;
    ok = ok && rgb_to_gray(&pw, &ga) && rgb_to_gray(&nw, &gb);
    ok = ok && alpha_resize(prev_alpha, prev->w, prev->h, ww, wh, pa);
    double tp0 = tl_time_seconds();
    ok = ok && flow_fast(&ga, &gb, fx, fy);
    double tp1 = tl_time_seconds();
    if (ok) {
        // the previous matte moved to this frame
        float maxf = 0;
        for (int y = 0; y < wh; y++)
            for (int x = 0; x < ww; x++) {
                size_t i = (size_t)y * ww + x;
                prior[i] = samp(pa, ww, wh, (float)x + fx[i], (float)y + fy[i]);
                float m = fabsf(fx[i]) + fabsf(fy[i]);
                if (m > maxf) maxf = m;
            }
        // the color models from the previous frame's confident pixels
        Gmm fg = model && model->valid ? model->fg : (Gmm){ 0 }, bg = model && model->valid ? model->bg : (Gmm){ 0 };
        for (int i = 0; i < n; i++) lab[i] = pa[i] > 0.9f ? 1 : (pa[i] < 0.1f ? 0 : 2);
        gmm_refit(&fg, pw.p, lab, n, 1, true);
        gmm_refit(&bg, pw.p, lab, n, 0, true);
        for (int i = 0; i < n; i++) lab[i] = prior[i] >= 0.5f;
        signed_distance(lab, ww, wh, dist);
        int band = pp->band + (int)ceilf(fminf(maxf * 0.25f, 16.0f));
        for (int i = 0; i < n; i++) tri[i] = fabsf(dist[i]) <= (float)band ? 2 : lab[i];
        double tg0 = tl_time_seconds();
        ok = graph_cut(&nw, tri, &fg, &bg, prior, pp->prior, pp->smoothness, out);
        double tg1 = tl_time_seconds();
        if (ok) {
            clean_islands(out, ww, wh, 0.01f);
            if (model) model->fg = fg, model->bg = bg, model->valid = true;
            double tf0 = tl_time_seconds();
            ok = finish_full(next, out, ww, wh, &fg, &bg, pp, next_alpha);
            if (getenv("ROTO_PROF")) printf("    [roto] fluxo %.1f ms, corte %.1f ms, final %.1f ms\n", (tp1 - tp0) * 1000, (tg1 - tg0) * 1000, (tl_time_seconds() - tf0) * 1000);
        }
    }
    if (scaled) roto_rgb_free(&pw), roto_rgb_free(&nw);
    roto_gray_free(&ga), roto_gray_free(&gb);
    free(pa), free(prior), free(fx), free(fy), free(lab), free(tri), free(out), free(dist);
    return ok;
}

// --- The layer's run ---------------------------------------------------------------------------------------------------------

void roto_seed_apply_pins(const RotoSeedPx* pins, int w, int h, uint8_t* alpha) {
    for (int k = 0; pins && k < pins->count; k++) {
        float r = pins->radii && pins->radii[k] > 0 ? pins->radii[k] : pins->radius;
        if (r < 1.0f) r = 1.0f;
        float cx = pins->pts[k][0], cy = pins->pts[k][1];
        uint8_t v = pins->pts[k][2] > 0.5f ? 255 : 0;
        int ya = (int)floorf(cy - r), yb = (int)ceilf(cy + r), xa = (int)floorf(cx - r), xb = (int)ceilf(cx + r);
        for (int y = ya < 0 ? 0 : ya; y <= yb && y < h; y++)
            for (int x = xa < 0 ? 0 : xa; x <= xb && x < w; x++) {
                float dx = (float)x + 0.5f - cx, dy = (float)y + 0.5f - cy;
                if (dx * dx + dy * dy <= r * r) alpha[(size_t)y * w + x] = v;
            }
    }
}

static RotoAutoReport s_report;

const RotoAutoReport* roto_auto_last_report(void) { return &s_report; }

bool roto_auto_soften(const RotoRGB* img, const RotoAutoParams* p, uint8_t* alpha) {
    RotoAutoParams def;
    if (!p) {
        roto_auto_params_default(&def);
        p = &def;
    }
    if (p->matting_radius <= 0) return true;
    size_t n = (size_t)img->w * img->h;
    uint8_t* lab = malloc(n);
    if (!lab) return false;
    for (size_t i = 0; i < n; i++) lab[i] = alpha[i] >= 128;
    Gmm none;
    memset(&none, 0, sizeof none); // no color models: only the matting in the band
    bool ok = finish_full(img, lab, img->w, img->h, &none, &none, p, alpha);
    free(lab);
    return ok;
}

// The seed of a frame in pixels (pts and the pins' radii malloc'd into *pts, *radii); false without one.
static bool seed_px(const MaskLayer* l, int frame, int w, int h, RotoSeedPx* sp, float (**pts)[3], float** radii) {
    const MaskSeed* sd = mask_seed_get(l, frame);
    *pts = NULL, *radii = NULL;
    if (!sd || (sd->count == 0 && !(sd->box[2] > sd->box[0]))) return false;
    float L = (float)(w > h ? w : h);
    *pts = sd->count ? malloc(sizeof **pts * (size_t)sd->count) : NULL;
    *radii = sd->count ? malloc(sizeof **radii * (size_t)sd->count) : NULL;
    if (!*radii) free(*pts), *pts = NULL;
    for (int k = 0; *pts && k < sd->count; k++) {
        (*pts)[k][0] = sd->pts[k][0] * w, (*pts)[k][1] = sd->pts[k][1] * h, (*pts)[k][2] = sd->pts[k][2];
        (*radii)[k] = mask_seed_radius(sd, k) * L;
    }
    RotoSeedPx s = { { sd->box[0] * w, sd->box[1] * h, sd->box[2] * w, sd->box[3] * h }, *pts ? sd->count : 0,
                     (const float(*)[3]) * pts, MASK_PIN_RADIUS_DEFAULT * L, *radii };
    *sp = s;
    return true;
}

static void matte_params(const RotoAutoParams* p, RotoMatteParams* mp) {
    roto_matte_params_default(mp);
    mp->matting = p->matting;
    if (p->key_band > 0) mp->band = p->key_band;
    if (p->key_detail > 0) mp->detail = p->key_detail;
    mp->high_quality = p->key_hq;
    mp->screen = p->key_screen;
    for (int k = 0; k < 3; k++) mp->screen_rgb[k] = p->key_screen_rgb[k];
    mp->screen_weight = p->key_screen_weight;
}

// The temporal stabilization's memory: the last stored frame's image and steady alpha (A2, roto_cutout.h).
static RotoRGB s_tprev;
static float* s_tprev_a;
static int s_tprev_frame;
static void temporal_reset(void) {
    roto_rgb_free(&s_tprev);
    free(s_tprev_a);
    s_tprev_a = NULL;
    s_tprev_frame = -1000000000;
}
// The stored 16-bit alpha of frame f steadied against the previous frame's (when it was f -/+ 1) and kept for the next.
static void temporal_step(int f, const RotoRGB* img, const RotoAutoParams* p, uint16_t* out) {
    int w = img->w, h = img->h;
    size_t n = (size_t)w * h;
    if (p->key_temporal <= 0.0f) {
        temporal_reset();
        return;
    }
    float* a = malloc(sizeof(float) * n);
    if (!a) {
        temporal_reset();
        return;
    }
    for (size_t i = 0; i < n; i++) a[i] = (float)out[i] / 65535.0f;
    int tw = 0, th = 0;
    const uint8_t* tri = roto_matte_last_trimap(&tw, &th);
    if (tw != w || th != h) tri = NULL;
    if (s_tprev_a && abs(f - s_tprev_frame) == 1 && s_tprev.w == w && s_tprev.h == h &&
        roto_matte_temporal(&s_tprev, s_tprev_a, img, tri, p->key_temporal, 0, a))
        for (size_t i = 0; i < n; i++) {
            float v = a[i] < 0 ? 0 : (a[i] > 1 ? 1 : a[i]);
            out[i] = (uint16_t)lrintf(v * 65535.0f);
        }
    if (s_tprev.w != w || s_tprev.h != h) {
        roto_rgb_free(&s_tprev);
        s_tprev.p = malloc(sizeof(float) * n * 3);
        s_tprev.w = s_tprev.p ? w : 0, s_tprev.h = s_tprev.p ? h : 0;
    }
    if (s_tprev.p) {
        memcpy(s_tprev.p, img->p, sizeof(float) * n * 3);
        free(s_tprev_a);
        s_tprev_a = a;
        s_tprev_frame = f;
    } else {
        free(a);
        temporal_reset();
    }
}

// The fine matte of a frame from its segmentation (alpha 8 bits, its soft edge already there or not), stored in the
// layer: 16 bits through roto_matte_frame, or the segmentation as it is (8 bits) with the matting off (edge) or when
// it found nothing (an absent object). tri_in: the trimap made ahead (the job's fine pass), NULL: made here. The report
// adds the seconds and says who matted. False with err.
static bool store_matte(MaskLayer* l, int f, const RotoRGB* img, const uint8_t* a, const float* prob,
                        const RotoSeedPx* pins, const RotoAutoParams* p, const uint8_t* tri_in, char* err,
                        size_t err_cap) {
    int w = img->w, h = img->h;
    size_t n = (size_t)w * h;
    bool any = false;
    for (size_t i = 0; i < n && !any; i++) any = a[i] != 0;
    if (p->matting == ROTO_MATTING_EDGE || !any) {
        temporal_reset();
        return mask_matte_set(l, f, a, w, h);
    }
    RotoMatteParams mp;
    matte_params(p, &mp);
    uint16_t* out = malloc(sizeof *out * n);
    if (!out) {
        snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
        return false;
    }
    bool ok = roto_matte_frame_tri(img, a, prob, pins, &mp, p, tri_in, out, err, err_cap);
    if (ok) temporal_step(f, img, p, out);
    if (ok) ok = mask_matte_set16(l, f, out, w, h);
    free(out);
    const RotoMatteReport* r = roto_matte_last_report();
    s_report.matting = r->matting;
    s_report.t_matte += r->t_trimap + r->t_matting;
    if (r->device[0]) snprintf(s_report.matte_device, sizeof s_report.matte_device, "%s", r->device);
    if (r->note[0]) snprintf(s_report.matte_note, sizeof s_report.matte_note, "%s", r->note);
    return ok;
}

// --- The run's control: the job thread's run (roto_job_*); NULL is the synchronous run of before ---------------------------

// A frame read ahead on a thread of its own while the GPU works on the one before (the job's frames come from
// roto_clip_color: video_in.h and a still file are readable from any thread).
typedef struct Fetch {
    RotoColorFn get;
    void* user;
    int frame;
    bool ok;
    RotoRGB img;
    TlThread* t;
} Fetch;

static int fetch_fn(void* arg) {
    Fetch* f = arg;
    f->ok = f->get(f->user, f->frame, &f->img);
    return 0;
}

static void fetch_start(Fetch* f, RotoColorFn get, void* user, int frame) {
    memset(f, 0, sizeof *f);
    f->get = get, f->user = user, f->frame = frame;
    f->t = tl_thread_start(fetch_fn, f);
    if (!f->t) fetch_fn(f);
}

// The frame read ahead into out (false: unreadable, out untouched).
static bool fetch_take(Fetch* f, RotoRGB* out) {
    if (f->t) tl_thread_join(f->t);
    f->t = NULL;
    bool ok = f->ok && f->img.p;
    if (ok) *out = f->img;
    else roto_rgb_free(&f->img);
    memset(&f->img, 0, sizeof f->img);
    return ok;
}

// The preview pass's SAM output per frame, for the fine pass: the logits (ROTO_SAM_LOW^2) * 1024 in 16 bits (+-32: the
// mask and the probability come out the same to 1e-4), the object score.
typedef struct KeptFrame {
    int frame;
    float score;
    int16_t* lg;
} KeptFrame;
typedef struct Kept {
    KeptFrame* f;
    int n, cap;
} Kept;

static void kept_free(Kept* k) {
    for (int i = 0; i < k->n; i++) free(k->f[i].lg);
    free(k->f);
    memset(k, 0, sizeof *k);
}

static bool kept_add(Kept* k, int frame, float score, const float* lg) {
    if (k->n == k->cap) {
        int nc = k->cap ? k->cap * 2 : 64;
        KeptFrame* nf = realloc(k->f, sizeof *nf * (size_t)nc);
        if (!nf) return false;
        k->f = nf, k->cap = nc;
    }
    int16_t* q = malloc(sizeof *q * ROTO_SAM_LOW * ROTO_SAM_LOW);
    if (!q) return false;
    for (int i = 0; i < ROTO_SAM_LOW * ROTO_SAM_LOW; i++) {
        float v = lg[i] * 1024.0f;
        q[i] = (int16_t)(v > 32767.0f ? 32767 : (v < -32767.0f ? -32767 : lrintf(v)));
    }
    k->f[k->n].frame = frame, k->f[k->n].score = score, k->f[k->n].lg = q;
    k->n++;
    return true;
}

// The signatures of what the job left in a layer (the early stop of a repropagation): per frame, SAM's mask at low
// resolution (one bit a pixel, 8 KB) and the quality of the matte stored there. The last SIG_LAYERS layers run (the one
// used least recently goes), owned by the job thread.
#define SIG_BYTES (ROTO_SAM_LOW * ROTO_SAM_LOW / 8)
#define SIG_LAYERS 4
typedef struct SigCache {
    uint64_t key, stamp;
    int first, count;
    uint8_t** bits;
    uint8_t* quality; // RotoQuality + 1, 0: nothing known
} SigCache;
static SigCache g_sigs[SIG_LAYERS];
static uint64_t g_sig_stamp;

static void sig_free(SigCache* c) {
    for (int i = 0; i < c->count; i++) free(c->bits[i]);
    free(c->bits), free(c->quality);
    memset(c, 0, sizeof *c);
}

static void sig_clear(void) {
    for (int i = 0; i < SIG_LAYERS; i++) sig_free(&g_sigs[i]);
}

// The layer's signatures (make: a new entry in place of the least recently used one), NULL without them.
static SigCache* sig_layer(uint64_t key, bool make) {
    for (int i = 0; i < SIG_LAYERS; i++)
        if (g_sigs[i].key == key) {
            g_sigs[i].stamp = ++g_sig_stamp;
            return &g_sigs[i];
        }
    if (!make) return NULL;
    SigCache* c = &g_sigs[0];
    for (int i = 1; i < SIG_LAYERS; i++)
        if (g_sigs[i].stamp < c->stamp) c = &g_sigs[i];
    sig_free(c);
    c->key = key, c->stamp = ++g_sig_stamp;
    return c;
}

static void sig_bits(const float* lg, uint8_t* bits) {
    memset(bits, 0, SIG_BYTES);
    for (int i = 0; i < ROTO_SAM_LOW * ROTO_SAM_LOW; i++)
        if (lg[i] > 0) bits[i >> 3] |= (uint8_t)(1u << (i & 7));
}

// The bits kept at frame when the matte stored there has quality q, else NULL.
static const uint8_t* sig_get(uint64_t key, int frame, int q) {
    const SigCache* c = sig_layer(key, false);
    if (!c || frame < c->first || frame >= c->first + c->count) return NULL;
    int i = frame - c->first;
    return c->quality[i] == q + 1 ? c->bits[i] : NULL;
}

static void sig_put(uint64_t key, int frame, const uint8_t* bits, int q) {
    SigCache* c = sig_layer(key, bits != NULL);
    if (!c) return;
    if (c->count == 0 || frame < c->first || frame >= c->first + c->count) {
        int nf = c->count ? (frame < c->first ? frame : c->first) : frame;
        int nl = c->count ? (frame >= c->first + c->count ? frame : c->first + c->count - 1) : frame;
        int nc = nl - nf + 1;
        uint8_t** nb = calloc((size_t)nc, sizeof *nb);
        uint8_t* nq = calloc((size_t)nc, 1);
        if (!nb || !nq) {
            free(nb), free(nq);
            return;
        }
        if (c->count) {
            memcpy(nb + (c->first - nf), c->bits, sizeof *nb * (size_t)c->count);
            memcpy(nq + (c->first - nf), c->quality, (size_t)c->count);
        }
        free(c->bits), free(c->quality);
        c->bits = nb, c->quality = nq, c->first = nf, c->count = nc;
    }
    int i = frame - c->first;
    if (!bits && !c->bits[i]) return; // the quality of a frame whose mask is not known: nothing to keep
    if (!c->bits[i]) c->bits[i] = malloc(SIG_BYTES);
    if (!c->bits[i]) return;
    if (bits) memcpy(c->bits[i], bits, SIG_BYTES);
    c->quality[i] = (uint8_t)(q + 1);
}

static int popcount8(uint8_t v) {
    int c = 0;
    for (; v; v &= (uint8_t)(v - 1)) c++;
    return c;
}

static double sig_iou(const uint8_t* a, const uint8_t* b) {
    long in = 0, un = 0;
    for (int i = 0; i < SIG_BYTES; i++) in += popcount8(a[i] & b[i]), un += popcount8(a[i] | b[i]);
    return un ? (double)in / (double)un : 1.0;
}

// How a repropagation stops early: SAM's new mask against the one stored by the run before, this IoU on this many frames
// in a row (the correction's effect has faded; the frames after keep their mattes). The reference video (26/11/2026):
// the same frame repropagated gives 0.9951-0.9955 at this resolution (0.9994 at full), 4% of the head cut at the
// corrected frame stays at 0.97-0.98 to the end (it must go on).
#define STOP_IOU 0.993
#define STOP_RUN 5

typedef struct RunCtl {
    volatile int32_t* cancel; // nonzero: stop at the next frame
    bool preview;             // SAM: the preview pass (segmentation + soft edge, 8 bits), each frame's logits into kept
    Kept* kept;
    int quality;              // RotoQuality this run leaves (the signatures)
    uint64_t sig_key;         // the layer's signatures (0: none)
    bool stop_early;          // a repropagation: stop where it meets what the run before left
    int stopped_at;           // out: the last frame done before the early stop (INT_MIN: none)
    double fine_delay;        // seconds without a newer request before the fine matte (a pin: the preview at once)
    // a frame was stored in the layer (pass 1 the preview / the only one, 2 the fine matte): the job moves it out
    void (*emit)(void* u, MaskLayer* l, int frame, int pass);
    void* u;
} RunCtl;

static bool ctl_cancelled(const RunCtl* c) { return c && c->cancel && tl_atomic_load(c->cancel) != 0; }

// Waits `seconds` unless cancelled before.
static void ctl_wait(const RunCtl* c, double seconds) {
    for (double t0 = tl_time_seconds(); seconds > 0 && !ctl_cancelled(c) && tl_time_seconds() - t0 < seconds;)
        tl_sleep_seconds(0.01);
}

// SAM 2's run: the first frame from its matte (when kept) or its seed, the next ones tracked from the memory (or, with a
// seed of their own, conditioning frames again), each mask softened at the edge.
static int run_sam(RotoSam* sam, Mask* m, MaskLayer* l, int from, int to, bool resegment, RotoColorFn get, void* user,
                   const RotoAutoParams* p, RotoRGB* cur, RunCtl* ctl, char* err, size_t err_cap) {
    int w = cur->w, h = cur->h;
    int num = m->frame_end - m->frame_start + 1;
    if (num < 2) num = abs(to - from) + 1;
    bool preview = ctl && ctl->preview;
    RotoSamVideo* v = roto_sam_video_begin(sam, w, h, num, to < from);
    float* lg = malloc(sizeof(float) * ROTO_SAM_LOW * ROTO_SAM_LOW);
    uint8_t* a = malloc((size_t)w * h);
    float* prob = p->matting != ROTO_MATTING_EDGE && !preview ? malloc(sizeof(float) * (size_t)w * h) : NULL;
    uint8_t* sig = ctl && ctl->sig_key ? malloc(SIG_BYTES) : NULL;
    if (!v || !lg || !a) {
        roto_sam_video_end(v), free(lg), free(a), free(prob), free(sig);
        snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
        return -1;
    }
    int made = 0, step = to >= from ? 1 : -1, total = abs(to - from) + 1;
    int id = ctl ? 0 : task_busy_id();
    RotoRGB img = *cur, nxt = { 0 };
    Fetch fe;
    bool fetching = false;
    int streak = 0;
    bool ok = true;
    for (int f = from;; f += step) {
        if (f != from) {
            if (id && task_cancel_requested(id)) break;
            if (ctl_cancelled(ctl)) break;
            bool got = fetching ? fetch_take(&fe, &nxt) : get(user, f, &nxt);
            fetching = false;
            if (!got || nxt.w != w || nxt.h != h) break;
            roto_rgb_free(&img);
            img = nxt;
            memset(&nxt, 0, sizeof nxt);
        }
        if (ctl && f != to) { // the next frame read while SAM runs on this one
            fetch_start(&fe, get, user, f + step);
            fetching = true;
        }
        RotoSeedPx sp;
        float(*pts)[3] = NULL;
        float* radii = NULL;
        float score = 0;
        uint8_t* kept = NULL;
        int kw = 0, kh = 0;
        bool use_seed = f != from || resegment || !mask_matte_has(l, f); // the first frame keeps its matte when there is one
        bool own_seed = use_seed && seed_px(l, f, w, h, &sp, &pts, &radii);
        // a repropagation meets a later frame with pins of its own whose matte this quality left: what follows came
        // from those pins, it stays
        if (ctl && ctl->stop_early && f != from && own_seed && mask_matte_has(l, f) &&
            sig_get(ctl->sig_key, f, ctl->quality)) {
            free(pts), free(radii);
            ctl->stopped_at = f - step;
            break;
        }
        if (f == from && !own_seed) kept = mask_matte_get(l, f, &kw, &kh);
        if (kept && (kw != w || kh != h)) free(kept), kept = NULL;
        if (f == from && kept) { // continue from the kept matte: a conditioning frame from it
            ok = roto_sam_video_mask(v, f, &img, kept, err, err_cap);
            free(kept);
            if (!ok) break;
        } else {
            if (f == from && !own_seed) {
                snprintf(err, err_cap, "%s", TR("Marque o objeto neste quadro: arraste uma caixa em volta dele ou clique nele."));
                ok = false;
                break;
            }
            ok = own_seed ? roto_sam_video_prompt(v, f, &img, &sp, lg, &score, err, err_cap)
                          : roto_sam_video_track(v, f, &img, lg, &score, err, err_cap);
            if (!ok) {
                free(pts), free(radii);
                break;
            }
            bool converged = false;
            if (sig) {
                sig_bits(lg, sig);
                if (ctl->stop_early && f != from && mask_matte_has(l, f)) {
                    const uint8_t* old = sig_get(ctl->sig_key, f, ctl->quality);
                    streak = old && sig_iou(old, sig) >= STOP_IOU ? streak + 1 : 0;
                    converged = streak >= STOP_RUN;
                }
            }
            roto_sam_logits_to_mask(lg, w, h, a);
            if (score > 0 && own_seed) roto_seed_apply_pins(&sp, w, h, a); // the circles are what the user said
            if (preview && ctl->kept && !kept_add(ctl->kept, f, score, lg)) {
                snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
                ok = false;
            } else if (p->matting == ROTO_MATTING_EDGE || score <= 0 || preview) {
                if (score > 0) roto_auto_soften(&img, p, a);
                ok = mask_matte_set(l, f, a, w, h);
            } else {
                if (prob) roto_sam_logits_to_prob(lg, w, h, prob);
                ok = store_matte(l, f, &img, a, prob, own_seed ? &sp : NULL, p, NULL, err, err_cap);
            }
            free(pts), free(radii);
            if (!ok) break;
            made++;
            if (sig) sig_put(ctl->sig_key, f, sig, preview ? ROTO_QUALITY_FAST : ctl->quality);
            if (ctl && ctl->emit) ctl->emit(ctl->u, l, f, 1);
            if (converged) {
                ctl->stopped_at = f;
                break;
            }
        }
        task_step((float)(abs(f - from) + 1) / (float)total);
        if (f == to) break;
    }
    if (fetching) {
        RotoRGB t = { 0 };
        if (fetch_take(&fe, &t)) roto_rgb_free(&t);
    }
    roto_sam_video_times(v, s_report.times);
    s_report.frames = made;
    roto_sam_video_end(v);
    roto_rgb_free(&img), roto_rgb_free(&nxt);
    *cur = (RotoRGB){ 0 };
    free(lg), free(a), free(prob), free(sig);
    if (!ok && made == 0) return -1;
    if (m->width <= 0 || m->height <= 0) m->width = w, m->height = h;
    mask_touch(m);
    return made;
}

// The fine pass over the frames the preview kept, in order (the steadiness reads the frame before): each frame's
// trimap and matting, the next frame's reading, mask and trimap made on a thread of its own while the network runs on
// this one (the CPU and the GPU at the same time). The same mattes as the single pass of before.
typedef struct Prep {
    // in
    int frame, w, h;
    float score;
    const int16_t* lg;
    RotoColorFn get;
    void* user;
    const RotoMatteParams* mp;
    bool vit, own_seed;
    RotoSeedPx sp;
    float (*pts)[3];
    float* radii;
    // out
    bool ok;
    RotoRGB img;
    uint8_t *a, *tri;
    float* prob;
    TlThread* t;
} Prep;

static int prep_fn(void* arg) {
    Prep* q = arg;
    q->ok = false;
    if (!q->get(q->user, q->frame, &q->img) || q->img.w != q->w || q->img.h != q->h) return 0;
    size_t n = (size_t)q->w * q->h;
    float* lg = malloc(sizeof(float) * ROTO_SAM_LOW * ROTO_SAM_LOW);
    q->a = malloc(n);
    q->prob = malloc(sizeof(float) * n);
    if (!lg || !q->a || !q->prob) {
        free(lg);
        return 0;
    }
    for (int i = 0; i < ROTO_SAM_LOW * ROTO_SAM_LOW; i++) lg[i] = (float)q->lg[i] / 1024.0f;
    roto_sam_logits_to_mask(lg, q->w, q->h, q->a);
    if (q->own_seed) roto_seed_apply_pins(&q->sp, q->w, q->h, q->a);
    roto_sam_logits_to_prob(lg, q->w, q->h, q->prob);
    free(lg);
    if (q->vit) {
        q->tri = malloc(n);
        if (q->tri && !roto_trimap(&q->img, q->a, q->prob, q->own_seed ? &q->sp : NULL, q->mp, q->tri)) {
            free(q->tri);
            q->tri = NULL;
        }
    }
    q->ok = true;
    return 0;
}

static void prep_free(Prep* q) {
    if (q->t) tl_thread_join(q->t);
    q->t = NULL;
    roto_rgb_free(&q->img);
    free(q->a), free(q->tri), free(q->prob), free(q->pts), free(q->radii);
    memset(q, 0, sizeof *q);
}

// The prep of kept frame k on its thread (the seeds read here, on the job's thread, from its own layer).
static void prep_start(Prep* q, const KeptFrame* k, const MaskLayer* l, RotoColorFn get, void* user, int w, int h,
                       const RotoMatteParams* mp, bool vit) {
    memset(q, 0, sizeof *q);
    q->frame = k->frame, q->w = w, q->h = h, q->score = k->score, q->lg = k->lg;
    q->get = get, q->user = user, q->mp = mp, q->vit = vit;
    q->own_seed = seed_px(l, k->frame, w, h, &q->sp, &q->pts, &q->radii);
    q->t = tl_thread_start(prep_fn, q);
    if (!q->t) prep_fn(q);
}

static int refine_pass(MaskLayer* l, const Kept* k, RotoColorFn get, void* user, int w, int h, const RotoAutoParams* p,
                       RunCtl* ctl, char* err, size_t err_cap) {
    RotoMatteParams mp;
    matte_params(p, &mp);
    char why[512];
    bool vit = mp.matting != ROTO_MATTING_OWN && roto_matte_available(mp.high_quality, why, sizeof why);
    temporal_reset();
    int made = 0, i = 0;
    while (i < k->n && k->f[i].score <= 0) i++; // an absent object: the preview's (empty) mask is the matte
    // two preps that swap (never copied: the thread of one writes into it until joined)
    Prep slots[2];
    memset(slots, 0, sizeof slots);
    Prep *cur = &slots[0], *nxt = &slots[1];
    if (i < k->n) prep_start(cur, &k->f[i], l, get, user, w, h, &mp, vit);
    while (i < k->n) {
        if (cur->t) tl_thread_join(cur->t);
        cur->t = NULL;
        int j = i + 1;
        while (j < k->n && k->f[j].score <= 0) j++;
        if (j < k->n && !ctl_cancelled(ctl)) prep_start(nxt, &k->f[j], l, get, user, w, h, &mp, vit);
        bool ok = cur->ok && !ctl_cancelled(ctl);
        if (ok)
            ok = store_matte(l, cur->frame, &cur->img, cur->a, cur->prob, cur->own_seed ? &cur->sp : NULL, p, cur->tri, err,
                             err_cap);
        if (ok) {
            made++;
            if (ctl->sig_key) sig_put(ctl->sig_key, cur->frame, NULL, ctl->quality);
            if (ctl->emit) ctl->emit(ctl->u, l, cur->frame, 2);
        }
        prep_free(cur);
        Prep* t = cur;
        cur = nxt, nxt = t;
        i = j;
        if (!ok) break;
    }
    prep_free(cur), prep_free(nxt);
    temporal_reset();
    return made;
}

static int run_engines(Mask* m, MaskLayer* l, int from, int to, bool resegment, RotoColorFn get, void* user,
                       const RotoAutoParams* p, RotoRGB* curp, RunCtl* ctl, char* err, size_t err_cap);

// The engine lock: one run at a time (the sessions, the report and the steadiness's memory are this module's), the
// job thread's or a synchronous one's.
static volatile int32_t g_engine;
static void engine_lock(void) {
    while (!tl_atomic_cas(&g_engine, 0, 1)) tl_sleep_seconds(0.002);
}
static void engine_unlock(void) { tl_atomic_store(&g_engine, 0); }

int roto_auto_run(Mask* m, int layer, int from, int to, bool resegment, RotoColorFn get, void* user,
                  const RotoAutoParams* p, char* err, size_t err_cap) {
    if (layer < 0 || layer >= m->layer_count) {
        snprintf(err, err_cap, "%s", TR("Nenhuma camada automática."));
        return -1;
    }
    RotoAutoParams def;
    if (!p) {
        roto_auto_params_default(&def);
        p = &def;
    }
    MaskLayer* l = &m->layers[layer];
    RotoRGB cur = { 0 };
    if (!get(user, from, &cur)) {
        snprintf(err, err_cap, "%s", TR("Não foi possível ler o quadro do clipe."));
        return -1;
    }
    engine_lock();
    memset(&s_report, 0, sizeof s_report);
    s_report.matting = -1;
    temporal_reset();
    int made = run_engines(m, l, from, to, resegment, get, user, p, &cur, NULL, err, err_cap);
    temporal_reset();
    engine_unlock();
    return made;
}

static int run_engines(Mask* m, MaskLayer* l, int from, int to, bool resegment, RotoColorFn get, void* user,
                       const RotoAutoParams* p, RotoRGB* curp, RunCtl* ctl, char* err, size_t err_cap) {
    RotoRGB cur = *curp, nxt = { 0 };
    if (p->engine != ROTO_ENGINE_OWN) {
        char why[512] = "";
        RotoSam* sam = roto_sam_available(why, sizeof why) ? roto_sam_get(why, sizeof why) : NULL;
        if (sam) {
            s_report.sam = true;
            snprintf(s_report.device, sizeof s_report.device, "%s", roto_sam_device(sam));
            // the job: the preview first (SAM + soft edge on every frame), then the fine matte frame by frame
            Kept kept = { 0 };
            bool two = ctl && p->matting != ROTO_MATTING_EDGE;
            if (ctl) ctl->preview = two, ctl->kept = two ? &kept : NULL;
            int fw = cur.w, fh = cur.h; // the frames' size (run_sam takes cur)
            int made = run_sam(sam, m, l, from, to, resegment, get, user, p, &cur, ctl, err, err_cap);
            if (two && made > 0 && kept.n > 0) {
                ctl_wait(ctl, ctl->fine_delay);
                int nf = 0;
                for (int i = 0; i < kept.n; i++) nf += kept.f[i].score > 0;
                if (!ctl_cancelled(ctl) && nf > 0) {
                    if (ctl->emit) ctl->emit(ctl->u, NULL, nf, 0); // the fine pass starts (nf frames)
                    char e2[256] = "";
                    refine_pass(l, &kept, get, user, fw, fh, p, ctl, e2, sizeof e2);
                    if (e2[0] && !err[0]) snprintf(err, err_cap, "%s", e2);
                }
            }
            kept_free(&kept);
            return made;
        }
        if (p->engine == ROTO_ENGINE_SAM) {
            roto_rgb_free(&cur);
            snprintf(err, err_cap, "%s", why);
            return -1;
        }
        snprintf(s_report.note, sizeof s_report.note, "%s", why); // auto: the own path, and why
    }
    int w = cur.w, h = cur.h;
    uint8_t* a = NULL;
    int aw = 0, ah = 0;
    RotoModel* model = roto_model_create();
    int made = 0;
    int id = ctl ? 0 : task_busy_id();
    if (!resegment) a = mask_matte_get(l, from, &aw, &ah);
    if (a && (aw != w || ah != h)) {
        free(a);
        a = NULL;
    }
    if (!a) {
        const MaskSeed* sd = mask_seed_get(l, from);
        if (!sd || (sd->count == 0 && !(sd->box[2] > sd->box[0]))) {
            roto_rgb_free(&cur), roto_model_free(model);
            snprintf(err, err_cap, "%s", TR("Marque o objeto neste quadro: arraste uma caixa em volta dele ou clique nele."));
            return -1;
        }
        float(*pts)[3] = NULL;
        float* radii = NULL;
        RotoSeedPx sp;
        seed_px(l, from, w, h, &sp, &pts, &radii);
        a = malloc((size_t)w * h);
        bool ok = a && roto_auto_segment(&cur, &sp, p, model, a);
        if (!ok) {
            free(pts), free(radii);
            free(a), roto_rgb_free(&cur), roto_model_free(model);
            snprintf(err, err_cap, "%s", TR("A segmentação falhou (memória insuficiente?)."));
            return -1;
        }
        roto_seed_apply_pins(&sp, w, h, a);
        bool fine2 = ctl && ctl->emit && ctl->fine_delay > 0 && p->matting != ROTO_MATTING_EDGE;
        if (fine2 && mask_matte_set(l, from, a, w, h)) {
            ctl->emit(ctl->u, l, from, 1); // the pin: the segmentation at once, its fine matte after
            ctl_wait(ctl, ctl->fine_delay);
            if (ctl_cancelled(ctl)) {
                free(pts), free(radii);
                free(a), roto_rgb_free(&cur), roto_model_free(model);
                return 1;
            }
            ctl->emit(ctl->u, NULL, 1, 0);
        }
        ok = store_matte(l, from, &cur, a, NULL, &sp, p, NULL, err, err_cap);
        free(pts), free(radii);
        if (!ok) {
            free(a), roto_rgb_free(&cur), roto_model_free(model);
            return -1;
        }
        made++;
        if (ctl && ctl->emit) ctl->emit(ctl->u, l, from, fine2 ? 2 : 1);
    }
    int step = to >= from ? 1 : -1, total = abs(to - from) + 1;
    task_step(1.0f / (float)total);
    uint8_t* b = malloc((size_t)w * h);
    for (int f = from; b && f != to; f += step) {
        if (id && task_cancel_requested(id)) break;
        if (ctl_cancelled(ctl)) break;
        if (!get(user, f + step, &nxt) || nxt.w != w || nxt.h != h) break;
        if (!roto_auto_propagate(&cur, a, &nxt, p, model, b)) break;
        if (!store_matte(l, f + step, &nxt, b, NULL, NULL, p, NULL, err, err_cap)) break;
        made++;
        if (ctl && ctl->emit) ctl->emit(ctl->u, l, f + step, 1);
        uint8_t* t = a;
        a = b, b = t;
        roto_rgb_free(&cur);
        cur = nxt;
        memset(&nxt, 0, sizeof nxt);
        task_step((float)(abs(f + step - from) + 1) / (float)total);
    }
    free(a), free(b);
    roto_rgb_free(&cur), roto_rgb_free(&nxt);
    roto_model_free(model);
    if (m->width <= 0 || m->height <= 0) m->width = w, m->height = h;
    mask_touch(m);
    return made;
}

// --- Quality presets and the clip from any thread -------------------------------------------------------------------------

void roto_auto_params_quality(RotoAutoParams* p, RotoQuality q) {
    if (q == ROTO_QUALITY_FAST) {
        p->matting = ROTO_MATTING_EDGE;
        return;
    }
    if (p->matting == ROTO_MATTING_EDGE) p->matting = ROTO_MATTING_AUTO;
    p->key_hq = q == ROTO_QUALITY_MAX;
}

RotoQuality roto_auto_params_quality_of(const RotoAutoParams* p) {
    if (p->matting == ROTO_MATTING_EDGE) return ROTO_QUALITY_FAST;
    return p->key_hq ? ROTO_QUALITY_MAX : ROTO_QUALITY_GOOD;
}

// A movie's or a sequence's frame into out, waiting for the decoder in short steps: each step asks for the frame again
// (at the front of the source's wish list) and looks at the cancel. The interface replaces that list every frame with
// the playhead's (app_video_tick -> video_in_prefetch): a reader that asked once and waited for good (video_in_read_rgba)
// lost its frame and never got it, the fine pass stuck at a frame with Esc doing nothing (smoke test of 26/11/2026).
static bool clip_movie_color(const RotoClip* c, int frame, RotoRGB* out) {
    TlImage im;
    memset(&im, 0, sizeof im);
    im.anim_frame = -1;
    int n = image_user_frame(&c->user, frame);
    bool ok = false;
    for (;;) {
        if (video_in_show_within(c->path, c->kind, n, 0.005, &im)) {
            ok = im.texels && im.width > 0 && im.height > 0;
            break;
        }
        if (im.error[0] || (c->cancel && tl_atomic_load(c->cancel))) break; // unreadable, or the job cancelled
    }
    if (ok) {
        int w = im.width, h = im.height;
        out->p = malloc(sizeof(float) * 3 * (size_t)w * h);
        ok = out->p != NULL;
        if (ok) {
            out->w = w, out->h = h;
            for (int y = 0; y < h; y++) { // both bottom row first; the texels premultiplied unless raw (as read_rgba)
                const uint32_t* s = (im.raw ? im.raw : im.texels) + (size_t)y * w;
                float* d = out->p + (size_t)y * w * 3;
                for (int x = 0; x < w; x++) {
                    uint32_t px = s[x], a = px >> 24;
                    for (int k = 0; k < 3; k++) {
                        uint32_t v = (px >> (8 * k)) & 0xff;
                        if (a != 255 && !im.raw) {
                            if (a) v = (v * 255 + a / 2) / a;
                            if (v > 255) v = 255;
                        }
                        d[x * 3 + k] = (float)v / 255.0f;
                    }
                }
            }
        }
    }
    image_data_free(&im);
    return ok;
}

bool roto_clip_color(void* user, int frame, RotoRGB* out) {
    const RotoClip* c = user;
    if (c->kind == VIDEO_MOVIE || c->kind == VIDEO_SEQUENCE) return clip_movie_color(c, frame, out);
    int w = 0, h = 0;
    uint8_t* px = NULL;
    {
        TlImage im;
        memset(&im, 0, sizeof im);
        if (image_load_file(&im, c->path) && im.texels) {
            px = malloc((size_t)im.width * im.height * 4);
            if (px)
                for (int y = 0; y < im.height; y++) // texels bottom row first
                    memcpy(px + (size_t)y * im.width * 4, im.texels + (size_t)(im.height - 1 - y) * im.width, (size_t)im.width * 4);
            w = im.width, h = im.height;
        }
        image_data_free(&im);
    }
    if (!px) return false;
    bool ok = roto_rgb_from_rgba(out, px, w, h);
    free(px);
    return ok;
}

// --- The job: the automatic roto on a thread of its own -----------------------------------------------------------------------
// Who owns what: the main thread makes a request (a copy of the layer: its seeds and its mattes, shared by reference,
// the parameters, the clip) and moves the finished frames into the real layer (roto_job_poll); the job thread runs the
// engines on its copy only (never the scene), takes each finished frame out of it and hands it over through the
// outbox. g_lock guards the request slot, the outbox and the progress; the cancel flag is atomic.

typedef struct JobReq {
    int id, kind, from, to;
    bool resegment;
    Mask* target; // where the frames go (checked against the scene's masks before each move)
    int layer;
    char lname[MASK_NAME_LEN];
    Mask pm;       // the mask's frame range and size (no layers)
    MaskLayer own; // the layer's copy the engines run on
    RotoClip clip;
    RotoAutoParams p;
    uint64_t sig_key;
} JobReq;

typedef struct OutFrame {
    int job;
    Mask* target;
    int layer;
    char lname[MASK_NAME_LEN];
    int frame, w, h;
    MaskMatteFrame* f;
} OutFrame;

#define OUTBOX_MAX 256 // frames waiting for the main thread (compressed; the job waits beyond)

static volatile int32_t g_lock, g_cancel, g_quit;
static TlThread* g_thread;
static JobReq* g_pending;
static JobReq* g_running;
static OutFrame* g_out;
static int g_out_n, g_out_cap;
static RotoJobInfo g_info; // the progress (the finished part goes out once)
static int g_job_id;

static void lock(void) {
    while (!tl_atomic_cas(&g_lock, 0, 1)) tl_cpu_relax();
}
static void unlock(void) { tl_atomic_store(&g_lock, 0); }

static void job_free(JobReq* rq) {
    if (!rq) return;
    mask_layer_free(&rq->own);
    free(rq);
}

static void job_stage(const JobReq* rq, const char* s) {
    lock();
    if (g_info.job == rq->id) snprintf(g_info.stage, sizeof g_info.stage, "%s", s);
    unlock();
}

// RunCtl.emit: a frame done in the job's layer goes to the outbox (pass 0: the fine pass starts with `frame` frames)
static void job_emit(void* u, MaskLayer* l, int frame, int pass) {
    JobReq* rq = u;
    if (pass == 0) {
        lock();
        if (g_info.job == rq->id) {
            g_info.pass = 2, g_info.done = 0, g_info.total = frame;
            snprintf(g_info.stage, sizeof g_info.stage, "%s", TR("Recorte fino"));
        }
        unlock();
        return;
    }
    MaskMatteFrame* f = mask_matte_take(l, frame);
    if (!f) return;
    for (;;) { // the main thread is not taking them (the editor hidden): wait, unless cancelled
        lock();
        if (g_out_n < OUTBOX_MAX || tl_atomic_load(&g_cancel) || tl_atomic_load(&g_quit)) break;
        unlock();
        tl_sleep_seconds(0.02);
    }
    if (g_out_n == g_out_cap) {
        int nc = g_out_cap ? g_out_cap * 2 : 64;
        OutFrame* no = realloc(g_out, sizeof *no * (size_t)nc);
        if (!no) {
            unlock();
            mask_matte_frame_release(f);
            return;
        }
        g_out = no, g_out_cap = nc;
    }
    OutFrame* o = &g_out[g_out_n++];
    o->job = rq->id, o->target = rq->target, o->layer = rq->layer, o->frame = frame, o->f = f;
    o->w = rq->pm.width, o->h = rq->pm.height;
    memcpy(o->lname, rq->lname, sizeof o->lname);
    if (g_info.job == rq->id) {
        if (g_info.pass == 1 && g_info.done == 0) snprintf(g_info.stage, sizeof g_info.stage, "%s", TR("Prévia"));
        g_info.done++;
        g_info.frame = frame;
    }
    unlock();
}

static void job_run(JobReq* rq) {
    char err[256] = "", why[512];
    RotoAutoParams* p = &rq->p;
    RotoRGB cur = { 0 };
    int made = -1, stopped = INT_MIN;
    engine_lock();
    memset(&s_report, 0, sizeof s_report);
    s_report.matting = -1;
    temporal_reset();
    if (rq->kind == ROTO_JOB_PRELOAD) { // the models into memory before the first pin
        if (p->engine != ROTO_ENGINE_OWN && !roto_sam_loaded() && roto_sam_available(why, sizeof why)) {
            job_stage(rq, TR("Carregando..."));
            roto_sam_get(why, sizeof why);
        }
        if (p->matting != ROTO_MATTING_EDGE && p->matting != ROTO_MATTING_OWN && !roto_matte_loaded() &&
            roto_matte_available(p->key_hq, why, sizeof why)) {
            job_stage(rq, TR("Carregando..."));
            roto_matte_get(p->key_hq, why, sizeof why);
        }
        made = 0;
    } else if (!roto_clip_color(&rq->clip, rq->from, &cur)) {
        snprintf(err, sizeof err, "%s", TR("Não foi possível ler o quadro do clipe."));
    } else {
        if (rq->pm.width <= 0 || rq->pm.height <= 0) rq->pm.width = cur.w, rq->pm.height = cur.h;
        if (p->engine != ROTO_ENGINE_OWN && !roto_sam_loaded() && roto_sam_available(why, sizeof why))
            job_stage(rq, TR("Carregando..."));
        else
            job_stage(rq, TR("Prévia"));
        RunCtl c;
        memset(&c, 0, sizeof c);
        c.cancel = &g_cancel;
        c.quality = roto_auto_params_quality_of(p);
        c.sig_key = rq->sig_key;
        c.stop_early = rq->kind == ROTO_JOB_PROPAGATE && !rq->resegment;
        c.stopped_at = INT_MIN;
        c.fine_delay = rq->kind == ROTO_JOB_SEGMENT ? 0.35 : 0.0; // a pin: the fine matte when no other came meanwhile
        c.emit = job_emit, c.u = rq;
        made = run_engines(&rq->pm, &rq->own, rq->from, rq->to, rq->resegment, roto_clip_color, &rq->clip, p, &cur, &c,
                           err, sizeof err);
        cur = (RotoRGB){ 0 }; // run_engines owned it (and freed it)
        stopped = c.stopped_at;
    }
    roto_rgb_free(&cur);
    temporal_reset();
    RotoAutoReport rep = s_report;
    engine_unlock();
    lock();
    if (g_info.job == rq->id) {
        g_info.finished = true;
        g_info.cancelled = tl_atomic_load(&g_cancel) != 0;
        g_info.made = made;
        g_info.stopped_at = stopped;
        snprintf(g_info.err, sizeof g_info.err, "%s", made < 0 && !g_info.cancelled ? err : ""); // a cancel is no error
        g_info.report = rep;
        g_info.seconds = tl_time_seconds() - g_info.t0;
    }
    unlock();
}

static int job_thread(void* arg) {
    (void)arg;
    for (;;) {
        lock();
        if (tl_atomic_load(&g_quit)) {
            unlock();
            break;
        }
        JobReq* rq = g_pending;
        if (rq) {
            g_pending = NULL;
            g_running = rq;
            tl_atomic_store(&g_cancel, 0);
        }
        unlock();
        if (!rq) {
            tl_sleep_seconds(0.01);
            continue;
        }
        job_run(rq);
        lock();
        g_running = NULL;
        unlock();
        job_free(rq);
    }
    return 0;
}

static void job_shutdown(void) {
    if (!g_thread) return;
    lock();
    tl_atomic_store(&g_quit, 1);
    tl_atomic_store(&g_cancel, 1);
    unlock();
    tl_thread_join(g_thread);
    g_thread = NULL;
    job_free(g_pending);
    g_pending = NULL;
    for (int i = 0; i < g_out_n; i++) mask_matte_frame_release(g_out[i].f);
    free(g_out);
    g_out = NULL, g_out_n = g_out_cap = 0;
    sig_clear();
}

// The job thread, started on the first request (main thread), stopped at exit (it waits for the model running).
static bool job_thread_ensure(void) {
    static bool registered;
    if (g_thread) return true;
    tl_atomic_store(&g_quit, 0);
    g_thread = tl_thread_start(job_thread, NULL);
    if (g_thread && !registered) atexit(job_shutdown), registered = true;
    return g_thread != NULL;
}

static uint64_t fnv64(uint64_t h, const void* p, size_t n) {
    const uint8_t* b = p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 0x100000001B3ull;
    return h;
}

bool roto_job_start(Mask* m, int layer, int kind, int from, int to, bool resegment, const RotoClip* clip,
                    const RotoAutoParams* p, char* err, size_t err_cap) {
    if (!m || layer < 0 || layer >= m->layer_count || m->layers[layer].kind != MASK_LAYER_MATTE) {
        snprintf(err, err_cap, "%s", TR("Nenhuma camada automática."));
        return false;
    }
    JobReq* rq = calloc(1, sizeof *rq);
    if (!rq || !mask_layer_copy(&rq->own, &m->layers[layer])) {
        if (rq) mask_layer_free(&rq->own);
        free(rq);
        snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
        return false;
    }
    rq->kind = kind, rq->from = from, rq->to = kind == ROTO_JOB_SEGMENT ? from : to;
    rq->resegment = kind == ROTO_JOB_SEGMENT ? true : resegment;
    rq->target = m, rq->layer = layer;
    snprintf(rq->lname, sizeof rq->lname, "%s", m->layers[layer].name);
    rq->pm.width = m->width, rq->pm.height = m->height;
    rq->pm.frame_start = m->frame_start, rq->pm.frame_end = m->frame_end;
    rq->clip = *clip;
    rq->clip.cancel = &g_cancel; // a frame the decoder has not given yet is not waited for after a cancel
    if (p) rq->p = *p;
    else roto_auto_params_default(&rq->p);
    uintptr_t mp = (uintptr_t)m;
    uint64_t k = fnv64(1469598103934665603ull, &mp, sizeof mp);
    k = fnv64(k, rq->lname, strlen(rq->lname));
    k = fnv64(k, clip->path, strlen(clip->path));
    k = fnv64(k, &m->width, sizeof m->width);
    k = fnv64(k, &m->height, sizeof m->height);
    // the parameters that change the mattes (not the quality: kept per frame)
    const RotoAutoParams* q = &rq->p;
    const float pf[11] = { q->smoothness, q->prior, q->matting_eps, q->key_band, q->key_detail, q->key_temporal,
                           q->key_screen_rgb[0], q->key_screen_rgb[1], q->key_screen_rgb[2], q->key_screen_weight,
                           q->key_despill };
    const int pi[8] = { q->work_size, q->iterations, q->band, q->refine_band, q->matting_radius, q->engine, q->key_screen,
                        q->matting == ROTO_MATTING_OWN };
    k = fnv64(k, pf, sizeof pf);
    k = fnv64(k, pi, sizeof pi);
    rq->sig_key = k ? k : 1;
    if (!job_thread_ensure()) {
        job_free(rq);
        snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
        return false;
    }
    lock();
    job_free(g_pending); // a request not started yet: this one replaces it
    rq->id = ++g_job_id;
    g_pending = rq;
    if (g_running) tl_atomic_store(&g_cancel, 1); // what it already made stays
    memset(&g_info, 0, sizeof g_info);
    g_info.running = true, g_info.job = rq->id, g_info.kind = kind, g_info.pass = 1;
    g_info.total = abs(rq->to - rq->from) + 1, g_info.frame = from, g_info.stopped_at = INT_MIN;
    g_info.t0 = tl_time_seconds();
    unlock();
    return true;
}

void roto_job_cancel(void) {
    lock();
    job_free(g_pending);
    g_pending = NULL;
    if (g_running) tl_atomic_store(&g_cancel, 1);
    unlock();
}

bool roto_job_running(void) {
    lock();
    bool r = g_pending || g_running;
    unlock();
    return r;
}

static bool target_ok(const MaskSet* set, const OutFrame* o) {
    if (!set || !o->target || o->target < set->masks || o->target >= set->masks + set->count) return false;
    const Mask* m = o->target;
    return o->layer < m->layer_count && m->layers[o->layer].kind == MASK_LAYER_MATTE &&
           strcmp(m->layers[o->layer].name, o->lname) == 0;
}

int roto_job_poll(MaskSet* set, RotoJobInfo* info) {
    lock();
    OutFrame* out = g_out;
    int n = g_out_n;
    g_out = NULL, g_out_n = g_out_cap = 0;
    RotoJobInfo snap = g_info;
    snap.running = g_pending || g_running;
    g_info.finished = false; // the end goes out once
    g_info.running = snap.running;
    unlock();
    int applied = 0;
    bool lost = false;
    Mask* touched = NULL;
    for (int i = 0; i < n; i++) {
        OutFrame* o = &out[i];
        if (target_ok(set, o)) {
            Mask* m = o->target;
            if (mask_matte_put(&m->layers[o->layer], o->frame, o->f)) applied++;
            if (m->width <= 0 || m->height <= 0) m->width = o->w, m->height = o->h;
            if (touched && touched != m) mask_touch(touched);
            touched = m;
        } else {
            mask_matte_frame_release(o->f);
            lost = true;
        }
    }
    if (touched) mask_touch(touched);
    free(out);
    if (lost && snap.running) roto_job_cancel(); // the layer went (deleted, renamed, undone): nothing more for it
    if (snap.running || !snap.finished) snap.seconds = snap.t0 > 0 ? tl_time_seconds() - snap.t0 : 0;
    if (info) *info = snap;
    return applied;
}

void roto_job_wait(MaskSet* set, RotoJobInfo* info) {
    RotoJobInfo last;
    memset(&last, 0, sizeof last);
    for (;;) {
        RotoJobInfo i;
        roto_job_poll(set, &i);
        if (i.finished) last = i;
        if (!i.running) {
            roto_job_poll(set, &i); // the frames handed over at the very end
            if (info) *info = last.finished ? last : i;
            return;
        }
        tl_sleep_seconds(0.005);
    }
}

void roto_job_preload(const RotoAutoParams* p) {
    lock();
    bool busy = g_pending || g_running;
    unlock();
    if (busy || (roto_sam_loaded() && (!p || p->matting == ROTO_MATTING_EDGE || roto_matte_loaded()))) return;
    JobReq* rq = calloc(1, sizeof *rq);
    if (!rq) return;
    rq->kind = ROTO_JOB_PRELOAD;
    if (p) rq->p = *p;
    else roto_auto_params_default(&rq->p);
    if (!job_thread_ensure()) {
        free(rq);
        return;
    }
    lock();
    if (g_pending || g_running) { // a run came first
        unlock();
        free(rq);
        return;
    }
    rq->id = ++g_job_id;
    g_pending = rq;
    memset(&g_info, 0, sizeof g_info);
    g_info.running = true, g_info.job = rq->id, g_info.kind = ROTO_JOB_PRELOAD, g_info.stopped_at = INT_MIN;
    g_info.t0 = tl_time_seconds();
    unlock();
}
// --- The guided cut --------------------------------------------------------------------------------------------------------
// Before (smoke test of 26/11/2026): the canvas said "Passo N de 4" against the tab's five steps and the Qualidade step
// was never done.

void roto_guide(bool clip, int seeds, int frames, bool quality_ready, bool used, RotoGuide* g) {
    memset(g, 0, sizeof *g);
    g->done[1] = clip;
    g->done[2] = clip && (seeds > 0 || frames > 0);
    g->done[3] = g->done[2] && frames > seeds;
    g->done[4] = quality_ready;
    g->done[5] = g->done[3] && used;
    g->next = ROTO_GUIDE_STEPS;
    for (int i = 1; i <= ROTO_GUIDE_STEPS; i++)
        if (!g->done[i]) {
            g->next = i;
            break;
        }
}

// The splash closes on a click outside it; the same click reached the pins' canvas, a pin nobody wanted (smoke test of
// 26/11/2026).
bool roto_click_gate(bool* was, bool open_now) {
    bool pass = !open_now && !*was;
    *was = open_now;
    return pass;
}

// --- The export ----------------------------------------------------------------------------------------------------------------
// Before (smoke test of 26/11/2026): the editor exported on the main thread, the interface stopped for ~6 min on the
// reference video, without progress or cancel, and the range was the mask's (250 frames for a clip of 243). Now the
// main thread copies the mask and polls; a boss thread starts a few workers: each takes the next frame and reads it from
// the clip in its turn (the decoder in order: a movie read out of order seeks back), then rasterizes, cuts and writes it
// while the next one reads.

bool roto_export_range(const Mask* m, const RotoClip* clip, int* first, int* last) {
    int a = m->frame_start, b = m->frame_end;
    if (clip && (clip->kind == VIDEO_MOVIE || clip->kind == VIDEO_SEQUENCE) && !clip->user.cyclic) {
        const VideoInfo* vi = video_info(clip->path, clip->kind);
        int frames = clip->user.frames;
        if (vi && vi->kind != VIDEO_NONE && vi->frame_count > 0 && (frames <= 0 || frames > vi->frame_count))
            frames = vi->frame_count;
        if (frames > 0) { // scene frames start .. start + frames - 1 show the clip's own frames (image_user_frame)
            if (a < clip->user.start) a = clip->user.start;
            if (b > clip->user.start + frames - 1) b = clip->user.start + frames - 1;
        }
    }
    *first = a, *last = b;
    return a <= b;
}

int roto_export_uncut(const Mask* m, int first, int last) {
    bool any = false;
    for (int li = 0; li < m->layer_count; li++) any |= m->layers[li].kind == MASK_LAYER_MATTE && !m->layers[li].hide_render;
    if (!any) return 0;
    int n = 0;
    for (int f = first; f <= last; f++) {
        bool has = false;
        for (int li = 0; li < m->layer_count && !has; li++) {
            const MaskLayer* l = &m->layers[li];
            has = l->kind == MASK_LAYER_MATTE && !l->hide_render && mask_matte_has(l, f);
        }
        n += !has;
    }
    return n;
}

#define EXPORT_THREADS_MAX 6

typedef struct ExportJob {
    Mask m;
    RotoClip clip;
    RotoCutoutParams cp;
    char path[1100];
    int format, first, last, threads;
    volatile int32_t next, done, written, failed, read_turn, err_lock;
    char err[256];
    TlThread* t[EXPORT_THREADS_MAX];
} ExportJob;

static volatile int32_t g_xlock, g_xcancel;
static TlThread* g_xboss;
static ExportJob* g_xjob;
static RotoExportInfo g_xinfo;

static void xlock(volatile int32_t* l) {
    while (!tl_atomic_cas(l, 0, 1)) tl_sleep_seconds(0.0005);
}
static void xunlock(volatile int32_t* l) { tl_atomic_store(l, 0); }

static void export_fail(ExportJob* j, const char* msg) {
    xlock(&j->err_lock);
    if (!j->err[0]) snprintf(j->err, sizeof j->err, "%s", msg);
    xunlock(&j->err_lock);
    tl_atomic_store(&j->failed, 1);
}

// The file of frame fr: the path's '#' (mask_frame_path), the format's extension when it has none (as the alpha's).
static void export_file(const ExportJob* j, int fr, char* file, size_t cap) {
    mask_frame_path(j->path, fr, file, cap);
    const char* ext = j->format == ROTO_EXPORT_ALPHA_EXR || j->format == ROTO_EXPORT_RGBA_EXR ? ".exr" : ".png";
    size_t fl = strlen(file), el = strlen(ext);
    bool has = fl >= el;
    for (size_t i = 0; has && i < el; i++) {
        char c = file[fl - el + i];
        has = (c >= 'A' && c <= 'Z' ? c + 32 : c) == ext[i];
    }
    if (!has) snprintf(file + fl, cap - fl, "%s", ext);
}

static int export_worker(void* arg) {
    ExportJob* j = arg;
    int w = j->m.width, h = j->m.height;
    size_t n = (size_t)w * h;
    bool rgba = j->format == ROTO_EXPORT_RGBA16 || j->format == ROTO_EXPORT_RGBA_EXR;
    float* a = rgba ? malloc(sizeof(float) * n) : NULL;
    float* fg = rgba ? malloc(sizeof(float) * n * 3) : NULL;
    if (rgba && (!a || !fg)) export_fail(j, TR("Memória insuficiente."));
    while (!tl_atomic_load(&g_xcancel) && !tl_atomic_load(&j->failed)) {
        char e[256] = "";
        int fr;
        if (rgba) {
            RotoRGB img = { 0 };
            xlock(&j->read_turn); // the frames out of the decoder in order
            fr = j->first + tl_atomic_add(&j->next, 1) - 1;
            bool ok = fr <= j->last && roto_clip_color(&j->clip, fr, &img);
            xunlock(&j->read_turn);
            if (fr > j->last) break;
            if (!ok) {
                if (!tl_atomic_load(&g_xcancel)) export_fail(j, TR("Não foi possível ler o quadro do clipe."));
                break;
            }
            if (img.w != w || img.h != h) {
                roto_rgb_free(&img);
                export_fail(j, TR("O tamanho do clipe não bate com o da máscara."));
                break;
            }
            MaskRasterOptions o;
            mask_raster_options_default(&o, w, h, (float)fr);
            o.render = true;
            o.frame = (float)fr;
            ok = mask_rasterize(&j->m, &o, a) && roto_cutout(&img, a, &j->cp, fg);
            roto_rgb_free(&img);
            if (!ok) {
                export_fail(j, TR("Memória insuficiente."));
                break;
            }
            char file[1200], dir[1200];
            export_file(j, fr, file, sizeof file);
            snprintf(dir, sizeof dir, "%s", file);
            char* sl = strrchr(dir, '/');
            char* bs = strrchr(dir, '\\');
            if (bs && (!sl || bs > sl)) sl = bs;
            if (sl) *sl = '\0', tl_make_dirs(dir);
            if (!roto_cutout_write(file, fg, a, w, h, j->format == ROTO_EXPORT_RGBA_EXR ? IMF_OPEN_EXR : IMF_PNG, e, sizeof e)) {
                export_fail(j, e);
                break;
            }
        } else {
            fr = j->first + tl_atomic_add(&j->next, 1) - 1;
            if (fr > j->last) break;
            MaskRasterOptions o;
            mask_raster_options_default(&o, w, h, (float)fr);
            o.render = true;
            int depth = j->format == ROTO_EXPORT_ALPHA8 ? 8 : j->format == ROTO_EXPORT_ALPHA16 ? 16 : 32;
            if (mask_export_images(&j->m, &o, fr, fr, j->path, j->format == ROTO_EXPORT_ALPHA_EXR ? IMF_OPEN_EXR : IMF_PNG,
                                   depth, e, sizeof e) < 0) {
                export_fail(j, e);
                break;
            }
        }
        tl_atomic_add(&j->written, 1);
        int d = tl_atomic_add(&j->done, 1);
        xlock(&g_xlock);
        if (g_xjob == j) g_xinfo.done = d;
        xunlock(&g_xlock);
    }
    free(a), free(fg);
    return 0;
}

static int export_boss(void* arg) {
    ExportJob* j = arg;
    double t0 = tl_time_seconds();
    int started = 0;
    for (int i = 0; i < j->threads; i++)
        if ((j->t[i] = tl_thread_start(export_worker, j)) != NULL) started++;
    if (!started) export_worker(j);
    for (int i = 0; i < j->threads; i++)
        if (j->t[i]) tl_thread_join(j->t[i]);
    xlock(&g_xlock);
    g_xinfo.running = false, g_xinfo.finished = true;
    g_xinfo.cancelled = tl_atomic_load(&g_xcancel) != 0;
    g_xinfo.done = j->done;
    g_xinfo.written = j->failed ? -1 : j->written;
    snprintf(g_xinfo.err, sizeof g_xinfo.err, "%s", j->failed ? j->err : "");
    export_file(j, j->first, g_xinfo.file, sizeof g_xinfo.file);
    g_xinfo.seconds = tl_time_seconds() - t0;
    g_xjob = NULL;
    xunlock(&g_xlock);
    mask_free(&j->m);
    free(j);
    return 0;
}

static void export_join(void) { // the boss of the export before (ended or cancelled)
    if (!g_xboss) return;
    tl_thread_join(g_xboss);
    g_xboss = NULL;
}

static void export_shutdown(void) {
    tl_atomic_store(&g_xcancel, 1);
    export_join();
}

bool roto_export_start(const Mask* m, const RotoClip* clip, int first, int last, const char* path, int format,
                       const RotoCutoutParams* cp, char* err, size_t err_cap) {
    static bool registered;
    if (!m || m->width <= 0 || m->height <= 0 || !path || !path[0] || first > last || format < 0 ||
        format >= ROTO_EXPORT_COUNT) {
        snprintf(err, err_cap, "%s", TR("Nada para exportar."));
        return false;
    }
    bool rgba = format == ROTO_EXPORT_RGBA16 || format == ROTO_EXPORT_RGBA_EXR;
    if (rgba && (!clip || !clip->path[0])) {
        snprintf(err, err_cap, "%s", TR("Escolha o clipe da máscara (um vídeo, uma sequência ou uma imagem) no cabeçalho."));
        return false;
    }
    tl_atomic_store(&g_xcancel, 1); // one at a time: the one before stops (its files stay)
    export_join();
    ExportJob* j = calloc(1, sizeof *j);
    if (!j || !mask_copy(&j->m, m)) { // mask_copy frees what it made
        free(j);
        snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
        return false;
    }
    if (clip) j->clip = *clip;
    j->clip.cancel = &g_xcancel;
    if (cp) j->cp = *cp;
    else roto_cutout_params_default(&j->cp);
    snprintf(j->path, sizeof j->path, "%s", path);
    j->format = format, j->first = first, j->last = last;
    // the cut: ~60 MB of buffers a thread at 1080p; the reading in turn keeps more than a few from paying off
    int t = tl_cpu_count() / 2;
    j->threads = t < 1 ? 1 : t > EXPORT_THREADS_MAX ? EXPORT_THREADS_MAX : t;
    xlock(&g_xlock);
    memset(&g_xinfo, 0, sizeof g_xinfo);
    g_xinfo.running = true;
    g_xinfo.total = last - first + 1;
    g_xinfo.first = first, g_xinfo.last = last;
    g_xinfo.uncut = roto_export_uncut(m, first, last);
    export_file(j, first, g_xinfo.file, sizeof g_xinfo.file);
    g_xjob = j;
    xunlock(&g_xlock);
    tl_atomic_store(&g_xcancel, 0);
    g_xboss = tl_thread_start(export_boss, j);
    if (!g_xboss) export_boss(j); // no thread: here (still ends)
    if (!registered) atexit(export_shutdown), registered = true;
    return true;
}

void roto_export_cancel(void) { tl_atomic_store(&g_xcancel, 1); }

void roto_export_poll(RotoExportInfo* info) {
    xlock(&g_xlock);
    RotoExportInfo snap = g_xinfo;
    g_xinfo.finished = false; // the end goes out once
    xunlock(&g_xlock);
    if (snap.finished) export_join();
    if (info) *info = snap;
}

void roto_export_wait(RotoExportInfo* info) {
    RotoExportInfo last;
    memset(&last, 0, sizeof last);
    for (;;) {
        RotoExportInfo i;
        roto_export_poll(&i);
        if (i.finished) last = i;
        if (!i.running) {
            if (info) *info = last.finished ? last : i;
            return;
        }
        tl_sleep_seconds(0.005);
    }
}

// --- Outlines and splines ----------------------------------------------------------------------------------------------------

double roto_iou(const uint8_t* a, const uint8_t* b, int w, int h) {
    long in = 0, un = 0;
    for (size_t i = 0; i < (size_t)w * h; i++) {
        bool x = a[i] >= 128, y = b[i] >= 128;
        in += x && y, un += x || y;
    }
    return un ? (double)in / (double)un : 1.0;
}

// Marching squares at 128 over the alpha padded with zeros: closed loops; the one of the largest area.
int roto_alpha_outline(const uint8_t* alpha, int w, int h, float** xy) {
    *xy = NULL;
    int W = w + 2, H = h + 2; // padded grid of samples (sample (i, j) = pixel (i - 1, j - 1)'s center)
#define AV(i, j) ((i) <= 0 || (j) <= 0 || (i) > w || (j) > h ? 0.0f : (float)alpha[(size_t)((j) - 1) * w + (i) - 1])
    // edge points: horizontal edges (i, j)-(i+1, j): id j * W + i; vertical (i, j)-(i, j+1): W * H + j * W + i
    size_t ne = (size_t)W * H * 2;
    int* link = malloc(sizeof(int) * ne * 2); // the two segments' other ends of each edge point
    if (!link) return 0;
    for (size_t i = 0; i < ne * 2; i++) link[i] = -1;
    for (int j = 0; j < H - 1; j++)
        for (int i = 0; i < W - 1; i++) {
            float v00 = AV(i, j), v10 = AV(i + 1, j), v01 = AV(i, j + 1), v11 = AV(i + 1, j + 1);
            int code = (v00 >= 128) | ((v10 >= 128) << 1) | ((v11 >= 128) << 2) | ((v01 >= 128) << 3);
            if (code == 0 || code == 15) continue;
            int eb = j * W + i, et = (j + 1) * W + i, el = W * H + j * W + i, er = W * H + j * W + i + 1;
            int segs[4];
            int ns = 0;
            switch (code) {
            case 1: case 14: segs[0] = el, segs[1] = eb, ns = 2; break;
            case 2: case 13: segs[0] = eb, segs[1] = er, ns = 2; break;
            case 3: case 12: segs[0] = el, segs[1] = er, ns = 2; break;
            case 4: case 11: segs[0] = er, segs[1] = et, ns = 2; break;
            case 6: case 9: segs[0] = eb, segs[1] = et, ns = 2; break;
            case 7: case 8: segs[0] = el, segs[1] = et, ns = 2; break;
            case 5: segs[0] = el, segs[1] = eb, segs[2] = er, segs[3] = et, ns = 4; break;
            case 10: segs[0] = eb, segs[1] = er, segs[2] = et, segs[3] = el, ns = 4; break;
            }
            for (int s = 0; s < ns; s += 2) {
                int a = segs[s], b = segs[s + 1];
                if (link[a * 2] < 0) link[a * 2] = b;
                else link[a * 2 + 1] = b;
                if (link[b * 2] < 0) link[b * 2] = a;
                else link[b * 2 + 1] = a;
            }
        }
    uint8_t* seen = calloc(ne, 1);
    float* best = NULL;
    int bestn = 0;
    double besta = 0;
    float* cur = NULL;
    int ccap = 0;
    for (size_t e0 = 0; seen && e0 < ne; e0++) {
        if (seen[e0] || link[e0 * 2] < 0) continue;
        int n = 0, prev = -1, e = (int)e0;
        while (e >= 0 && !seen[e]) {
            seen[e] = 1;
            if (n >= ccap) {
                ccap = ccap ? ccap * 2 : 1024;
                float* nc = realloc(cur, sizeof(float) * 2 * (size_t)ccap);
                if (!nc) break;
                cur = nc;
            }
            // the point on the edge where the alpha crosses 128
            int i, j;
            float px, py;
            if (e < W * H) {
                j = e / W, i = e % W;
                float a = AV(i, j), b = AV(i + 1, j), t = fabsf(b - a) > 1e-6f ? (128.0f - a) / (b - a) : 0.5f;
                px = (float)i + t, py = (float)j;
            } else {
                int k = e - W * H;
                j = k / W, i = k % W;
                float a = AV(i, j), b = AV(i, j + 1), t = fabsf(b - a) > 1e-6f ? (128.0f - a) / (b - a) : 0.5f;
                px = (float)i, py = (float)j + t;
            }
            cur[n * 2] = px - 0.5f, cur[n * 2 + 1] = py - 0.5f; // padded sample (i, j) = pixel center (i - 0.5, j - 0.5)
            n++;
            int nx = link[e * 2] != prev ? link[e * 2] : link[e * 2 + 1];
            if (nx == prev && link[e * 2] == link[e * 2 + 1]) nx = -1;
            prev = e;
            e = nx;
        }
        if (n < 3) continue;
        double area = 0;
        for (int k = 0; k < n; k++) {
            int q = (k + 1) % n;
            area += (double)cur[k * 2] * cur[q * 2 + 1] - (double)cur[q * 2] * cur[k * 2 + 1];
        }
        if (fabs(area) > besta) {
            besta = fabs(area);
            free(best);
            best = malloc(sizeof(float) * 2 * (size_t)n);
            if (best) {
                memcpy(best, cur, sizeof(float) * 2 * (size_t)n);
                bestn = n;
                if (area < 0) // counter-clockwise (y up)
                    for (int k = 0; k < n / 2; k++) {
                        float tx = best[k * 2], ty = best[k * 2 + 1];
                        best[k * 2] = best[(n - 1 - k) * 2], best[k * 2 + 1] = best[(n - 1 - k) * 2 + 1];
                        best[(n - 1 - k) * 2] = tx, best[(n - 1 - k) * 2 + 1] = ty;
                    }
            }
        }
    }
#undef AV
    free(cur), free(seen), free(link);
    *xy = best;
    return best ? bestn : 0;
}

// Resamples a closed polyline to n points equally spaced along it.
static void resample_closed(const float* xy, int n, int out_n, float* out) {
    double total = 0;
    for (int i = 0; i < n; i++) {
        int k = (i + 1) % n;
        total += hypot(xy[k * 2] - xy[i * 2], xy[k * 2 + 1] - xy[i * 2 + 1]);
    }
    double step = total / out_n, acc = 0;
    int seg = 0;
    double seg_len = hypot(xy[2] - xy[0], xy[3] - xy[1]), pos = 0;
    for (int o = 0; o < out_n; o++) {
        double target = o * step;
        while (acc + seg_len < target && seg < n) {
            acc += seg_len;
            seg++;
            int a = seg % n, b = (seg + 1) % n;
            seg_len = hypot(xy[b * 2] - xy[a * 2], xy[b * 2 + 1] - xy[a * 2 + 1]);
        }
        int a = seg % n, b = (seg + 1) % n;
        double t = seg_len > 1e-12 ? (target - acc) / seg_len : 0;
        out[o * 2] = (float)(xy[a * 2] + (xy[b * 2] - xy[a * 2]) * t);
        out[o * 2 + 1] = (float)(xy[a * 2 + 1] + (xy[b * 2 + 1] - xy[a * 2 + 1]) * t);
    }
    (void)pos;
}

int roto_auto_to_spline(Mask* m, int layer, int first, int last, int target, int points, char* err, size_t err_cap) {
    if (layer < 0 || layer >= m->layer_count || points < 4) {
        snprintf(err, err_cap, "%s", TR("Nenhuma camada automática."));
        return -1;
    }
    if (target < 0) {
        char name[MASK_NAME_LEN];
        snprintf(name, sizeof name, "%.50s.formas", m->layers[layer].name);
        target = mask_add_layer(m, name, MASK_LAYER_SPLINES);
        if (target < 0) {
            snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
            return -1;
        }
    }
    MaskLayer* src = &m->layers[layer];
    MaskLayer* dst = &m->layers[target];
    int si = mask_layer_add_spline(dst, MASK_SPLINE_BEZIER);
    if (si < 0) return -1;
    MaskSpline* sp = &dst->splines[si];
    sp->cyclic = true;
    float* prev = malloc(sizeof(float) * 2 * (size_t)points);
    float* res = malloc(sizeof(float) * 2 * (size_t)points);
    float* best = malloc(sizeof(float) * 2 * (size_t)points);
    MaskPointValue* vals = malloc(sizeof *vals * (size_t)points);
    uint8_t* handles = malloc((size_t)points);
    bool have_prev = false, ok = prev && res && best && vals && handles;
    for (int i = 0; ok && i < points; i++) {
        MaskPointValue v;
        memset(&v, 0, sizeof v);
        if (mask_spline_add_point(sp, -1, &v, MASK_HANDLE_AUTO) < 0) ok = false;
        handles[i] = MASK_HANDLE_AUTO;
    }
    int keyed = 0;
    for (int f = first; ok && f <= last; f++) {
        int w, h;
        uint8_t* a = mask_matte_get(src, f, &w, &h);
        if (!a) continue;
        if (m->width <= 0 || m->height <= 0) m->width = w, m->height = h;
        float* xy = NULL;
        int n = roto_alpha_outline(a, w, h, &xy);
        free(a);
        if (n < 3) {
            free(xy);
            continue;
        }
        resample_closed(xy, n, points, res);
        free(xy);
        if (have_prev) { // the cyclic shift closest to the previous frame's points
            double bd = 1e300;
            int bs = 0;
            for (int s = 0; s < points; s++) {
                double d = 0;
                for (int i = 0; i < points && d < bd; i++) {
                    int k = (i + s) % points;
                    d += (res[k * 2] - prev[i * 2]) * (res[k * 2] - prev[i * 2]) +
                         (res[k * 2 + 1] - prev[i * 2 + 1]) * (res[k * 2 + 1] - prev[i * 2 + 1]);
                }
                if (d < bd) bd = d, bs = s;
            }
            for (int i = 0; i < points; i++)
                best[i * 2] = res[((i + bs) % points) * 2], best[i * 2 + 1] = res[((i + bs) % points) * 2 + 1];
            memcpy(res, best, sizeof(float) * 2 * (size_t)points);
        }
        memcpy(prev, res, sizeof(float) * 2 * (size_t)points);
        have_prev = true;
        float sx = 1.0f / (float)(m->width > 0 ? m->width : w), sy = 1.0f / (float)(m->height > 0 ? m->height : h);
        // matte pixels -> mask pixels (the matte may be at another size)
        float kx = (float)(m->width > 0 ? m->width : w) / (float)w, ky = (float)(m->height > 0 ? m->height : h) / (float)h;
        for (int i = 0; i < points; i++) {
            memset(&vals[i], 0, sizeof vals[i]);
            vals[i].co[0] = res[i * 2] * kx * sx, vals[i].co[1] = res[i * 2 + 1] * ky * sy;
        }
        mask_values_calc_handles(vals, handles, points, true);
        for (int i = 0; i < points; i++) {
            MaskPoint* p = &sp->points[i];
            p->v = vals[i];
            mask_point_key(p, f, MASK_INTERP_LINEAR);
        }
        keyed++;
    }
    free(prev), free(res), free(best), free(vals), free(handles);
    if (!ok || keyed == 0) {
        mask_layer_remove_spline(dst, si);
        snprintf(err, err_cap, "%s", ok ? TR("A camada automática não tem máscaras nesses quadros.") : TR("Memória insuficiente."));
        return -1;
    }
    mask_touch(m);
    return target;
}

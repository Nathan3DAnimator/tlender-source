// Real-time engine: the cluster LOD hierarchy (rt_internal.h, "Nanite" in CLAUDE.md). Big mesh objects get, besides
// their own triangles (cut into spatially compact clusters, the leaves), coarser versions of them in clusters: groups of
// neighboring clusters are merged, simplified to half their triangles with the group's border locked (so a group never
// opens a crack against its neighbors, whatever level they show) and cut into clusters again; the groups of the next
// level are made of the new clusters, so the old borders get simplified there. Every cluster keeps the error and the
// bounding sphere of the simplification that made it (its own) and of the one that removed it (its parent's); the GPU
// draws a cluster when its own error projects under the threshold on screen and its parent's over it: the same test on
// every cluster, with values its siblings share, gives a consistent cut (no hierarchy walk, no cracks).
//
// The simplification is a half-edge collapse (a vertex goes into a neighbor that exists), driven by quadrics
// (Garland-Heckbert): the coarse triangles only use the object's own corners, so their positions, normals and UVs are
// copies of the leaves' and a deformed object (armature, shape keys) deforms them with the same corners (rt_dyn.comp).
// Vertices on attribute seams (normals, UVs, materials) and on borders are locked.
#include "rt_internal.h"

#include <float.h>
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"

#include "kernel/kernel_types.h"

#define LOD_GROUP 8      // clusters simplified together
#define LOD_MAX_LEVELS 24
#define LOD_FAIL_RATIO 0.82f // a group that keeps more than this of its triangles stops there (its clusters are roots)

typedef struct Sphere {
    float c[3], r;
} Sphere;

typedef struct LTri {
    uint32_t v[3];  // welded vertices
    uint32_t cr[3]; // corner references: local corner index (triangle * 3 + slot) of the reordered object
    uint32_t orig;  // the leaf triangle it comes from (its material, object)
} LTri;

typedef struct LCluster {
    uint32_t first, count; // in the object's pool
    int level;
    Sphere s, ps;
    float err, perr;
} LCluster;

typedef struct LodObj {
    int k;
    uint32_t first, n;
    float* pos; // welded positions
    uint8_t* freev;
    uint32_t nv;
    LTri* tris;
    uint32_t ntris, tcap;
    LCluster* cl;
    uint32_t ncl, clcap;
    uint32_t* perm;
    bool ok, permuted;
} LodObj;

// --- helpers --------------------------------------------------------------------------

static float sq(float x) { return x * x; }

static Sphere sphere_union(Sphere a, Sphere b) {
    float d[3] = { b.c[0] - a.c[0], b.c[1] - a.c[1], b.c[2] - a.c[2] };
    float l = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (l + b.r <= a.r) return a;
    if (l + a.r <= b.r) return b;
    Sphere s;
    s.r = 0.5f * (l + a.r + b.r);
    float t = l > 0.0f ? (s.r - a.r) / l : 0.0f;
    for (int k = 0; k < 3; k++) s.c[k] = a.c[k] + d[k] * t;
    s.r = s.r * 1.0001f + 1e-7f; // rounding: it must contain both
    return s;
}

// nth_element on idx[0..n) by key[idx * 3 + axis]: the first m have the smallest keys.
static void select_nth(uint32_t* idx, uint32_t n, uint32_t m, const float* key, int axis) {
    uint32_t lo = 0, hi = n - 1;
    while (lo < hi) {
        float pv = key[(size_t)idx[(lo + hi) / 2] * 3 + axis];
        uint32_t i = lo, j = hi;
        while (i <= j) {
            while (key[(size_t)idx[i] * 3 + axis] < pv) i++;
            while (key[(size_t)idx[j] * 3 + axis] > pv) j--;
            if (i <= j) {
                uint32_t t = idx[i];
                idx[i] = idx[j];
                idx[j] = t;
                i++;
                if (j == 0) break;
                j--;
            }
        }
        if (m <= j) hi = j;
        else if (m >= i) lo = i;
        else return;
    }
}

// Spatial partition of items (their centers) into runs of at most `max`, full ones where it can (median splits along the
// largest extent): reorders idx, appends the run sizes.
static void partition(const float* cen, uint32_t* idx, uint32_t n, uint32_t max, uint32_t* sizes, uint32_t* nsizes) {
    if (n <= max) {
        sizes[(*nsizes)++] = n;
        return;
    }
    float lo[3] = { FLT_MAX, FLT_MAX, FLT_MAX }, hi[3] = { -FLT_MAX, -FLT_MAX, -FLT_MAX };
    for (uint32_t i = 0; i < n; i++)
        for (int a = 0; a < 3; a++) {
            float v = cen[(size_t)idx[i] * 3 + a];
            if (v < lo[a]) lo[a] = v;
            if (v > hi[a]) hi[a] = v;
        }
    int axis = 0;
    for (int a = 1; a < 3; a++)
        if (hi[a] - lo[a] > hi[axis] - lo[axis]) axis = a;
    uint32_t parts = (n + max - 1) / max;
    uint32_t m = (parts + 1) / 2 * max;
    if (m >= n) m = n / 2;
    select_nth(idx, n, m, cen, axis);
    partition(cen, idx, m, max, sizes, nsizes);
    partition(cen, idx + m, n - m, max, sizes, nsizes);
}

static uint64_t hash64(uint64_t x) {
    x ^= x >> 33;
    x *= 0xff51afd7ed558ccdull;
    x ^= x >> 33;
    x *= 0xc4ceb9fe1a85ec53ull;
    x ^= x >> 33;
    return x;
}

// --- per object setup: leaves, welding, attribute seams ---------------------------------

static const float* tri_pos(const RtCpuScene* c, uint32_t t, int slot) { return c->verts + (size_t)t * 9 + slot * 3; }
static const float* tri_attr(const RtCpuScene* c, uint32_t t) { return c->attr + (size_t)t * RENDER_TRI_ATTR; }

// The object's triangles reordered into compact clusters (perm: new -> old), the leaf clusters.
static bool leaves(RtCpuScene* c, LodObj* o) {
    uint32_t n = o->n;
    float* cen = malloc(sizeof(float) * 3 * n);
    uint32_t* idx = malloc(sizeof(uint32_t) * n);
    uint32_t* sizes = malloc(sizeof(uint32_t) * (n / 64 + 4));
    if (!cen || !idx || !sizes) {
        free(cen), free(idx), free(sizes);
        return false;
    }
    for (uint32_t i = 0; i < n; i++) {
        const float* p = tri_pos(c, o->first + i, 0);
        for (int a = 0; a < 3; a++) cen[i * 3 + a] = (p[a] + p[3 + a] + p[6 + a]) * (1.0f / 3.0f);
        idx[i] = i;
    }
    uint32_t ns = 0;
    partition(cen, idx, n, RT_CLUSTER_TRIS, sizes, &ns);
    free(cen);
    o->perm = idx;
    o->clcap = ns * 2 + 16;
    o->cl = calloc(o->clcap, sizeof(LCluster));
    if (!o->cl) {
        free(sizes);
        return false;
    }
    uint32_t at = 0;
    for (uint32_t i = 0; i < ns; i++) {
        LCluster* k = &o->cl[o->ncl++];
        k->first = at;
        k->count = sizes[i];
        k->level = 0;
        k->err = 0.0f;
        k->perr = 1e30f;
        at += sizes[i];
    }
    free(sizes);
    return true;
}

// Reorders the object's triangles in c (and its corner table) by perm.
static bool apply_perm(RtCpuScene* c, LodObj* o) {
    uint32_t n = o->n;
    float* tv = malloc(sizeof(float) * 9 * n);
    float* ta = malloc(sizeof(float) * RENDER_TRI_ATTR * n);
    if (!tv || !ta) {
        free(tv), free(ta);
        return false;
    }
    memcpy(tv, c->verts + (size_t)o->first * 9, sizeof(float) * 9 * n);
    memcpy(ta, c->attr + (size_t)o->first * RENDER_TRI_ATTR, sizeof(float) * RENDER_TRI_ATTR * n);
    for (uint32_t i = 0; i < n; i++) {
        memcpy(c->verts + ((size_t)o->first + i) * 9, tv + (size_t)o->perm[i] * 9, sizeof(float) * 9);
        memcpy(c->attr + ((size_t)o->first + i) * RENDER_TRI_ATTR, ta + (size_t)o->perm[i] * RENDER_TRI_ATTR,
               sizeof(float) * RENDER_TRI_ATTR);
    }
    free(tv);
    free(ta);
    RtObj* ob = &c->obj[o->k];
    if (ob->corners) rt_lod_permute_corners(ob->corners, o->perm, n);
    return true;
}

// Welded vertices (exact positions) and which of them may go: their corners agree on normal and UV and their triangles
// on the material.
static bool weld(const RtCpuScene* c, LodObj* o) {
    uint32_t n = o->n;
    uint32_t hcap = 1;
    while (hcap < n * 3u) hcap <<= 1;
    hcap <<= 1;
    uint32_t* table = malloc(sizeof(uint32_t) * hcap);
    o->pos = malloc(sizeof(float) * 3 * (size_t)n * 3);
    uint32_t* first_corner = malloc(sizeof(uint32_t) * (size_t)n * 3);
    o->tcap = n * 2 + 1024;
    o->tris = malloc(sizeof(LTri) * o->tcap);
    if (!table || !o->pos || !first_corner || !o->tris) {
        free(table), free(first_corner);
        return false;
    }
    memset(table, 0xff, sizeof(uint32_t) * hcap);
    o->freev = NULL;
    uint32_t nv = 0;
    for (uint32_t t = 0; t < n; t++) {
        LTri* lt = &o->tris[t];
        lt->orig = t;
        for (int s = 0; s < 3; s++) {
            const float* p = tri_pos(c, o->first + t, s);
            uint32_t b[3];
            memcpy(b, p, sizeof b);
            uint64_t h = hash64(((uint64_t)b[0] << 32 | b[1]) ^ hash64(b[2]));
            uint32_t at = (uint32_t)h & (hcap - 1);
            uint32_t vid;
            for (;;) {
                vid = table[at];
                if (vid == UINT32_MAX) {
                    vid = nv++;
                    table[at] = vid;
                    memcpy(&o->pos[vid * 3], p, sizeof(float) * 3);
                    first_corner[vid] = t * 3 + s;
                    break;
                }
                if (memcmp(&o->pos[vid * 3], p, sizeof(float) * 3) == 0) break;
                at = (at + 1) & (hcap - 1);
            }
            lt->v[s] = vid;
            lt->cr[s] = t * 3 + s;
        }
    }
    free(table);
    o->nv = nv;
    o->ntris = n;
    o->freev = malloc(nv);
    if (!o->freev) {
        free(first_corner);
        return false;
    }
    memset(o->freev, 1, nv);
    for (uint32_t t = 0; t < n; t++) {
        const float* a = tri_attr(c, o->first + t);
        for (int s = 0; s < 3; s++) {
            uint32_t vid = o->tris[t].v[s], fc = first_corner[vid];
            if (!o->freev[vid]) continue;
            const float* b = tri_attr(c, o->first + fc / 3);
            int fs = (int)(fc % 3);
            bool same = memcmp(&a[15], &b[15], sizeof(float)) == 0;
            for (int q = 0; q < 3 && same; q++) same = fabsf(a[s * 3 + q] - b[fs * 3 + q]) < 1e-4f;
            for (int q = 0; q < 2 && same; q++) same = fabsf(a[9 + s * 2 + q] - b[9 + fs * 2 + q]) < 1e-6f;
            if (!same) o->freev[vid] = 0;
        }
    }
    free(first_corner);
    return true;
}

static void cluster_bounds(LodObj* o, LCluster* k) {
    float lo[3] = { FLT_MAX, FLT_MAX, FLT_MAX }, hi[3] = { -FLT_MAX, -FLT_MAX, -FLT_MAX };
    for (uint32_t t = k->first; t < k->first + k->count; t++)
        for (int s = 0; s < 3; s++) {
            const float* p = &o->pos[(size_t)o->tris[t].v[s] * 3];
            for (int a = 0; a < 3; a++) {
                if (p[a] < lo[a]) lo[a] = p[a];
                if (p[a] > hi[a]) hi[a] = p[a];
            }
        }
    Sphere s;
    for (int a = 0; a < 3; a++) s.c[a] = 0.5f * (lo[a] + hi[a]);
    float r2 = 0.0f;
    for (uint32_t t = k->first; t < k->first + k->count; t++)
        for (int q = 0; q < 3; q++) {
            const float* p = &o->pos[(size_t)o->tris[t].v[q] * 3];
            float d = sq(p[0] - s.c[0]) + sq(p[1] - s.c[1]) + sq(p[2] - s.c[2]);
            if (d > r2) r2 = d;
        }
    s.r = sqrtf(r2) * 1.0001f + 1e-7f;
    k->s = s;
}

// --- one group's simplification ---------------------------------------------------------

typedef struct Vec {
    uint32_t* d;
    uint32_t n, cap;
} Vec;

static bool vec_push(Vec* v, uint32_t x) {
    if (v->n == v->cap) {
        uint32_t nc = v->cap ? v->cap * 2 : 8;
        uint32_t* g = realloc(v->d, sizeof(uint32_t) * nc);
        if (!g) return false;
        v->d = g;
        v->cap = nc;
    }
    v->d[v->n++] = x;
    return true;
}

typedef struct HeapE {
    float cost;
    uint32_t u, v, ver;
} HeapE;

typedef struct Heap {
    HeapE* e;
    uint32_t n, cap;
} Heap;

static bool heap_push(Heap* h, HeapE x) {
    if (h->n == h->cap) {
        uint32_t nc = h->cap ? h->cap * 2 : 1024;
        HeapE* g = realloc(h->e, sizeof(HeapE) * nc);
        if (!g) return false;
        h->e = g;
        h->cap = nc;
    }
    uint32_t i = h->n++;
    while (i > 0) {
        uint32_t p = (i - 1) / 2;
        if (h->e[p].cost <= x.cost) break;
        h->e[i] = h->e[p];
        i = p;
    }
    h->e[i] = x;
    return true;
}

static HeapE heap_pop(Heap* h) {
    HeapE top = h->e[0], last = h->e[--h->n];
    uint32_t i = 0;
    for (;;) {
        uint32_t l = i * 2 + 1, r = l + 1, m = i;
        float mc = last.cost;
        if (l < h->n && h->e[l].cost < mc) m = l, mc = h->e[l].cost;
        if (r < h->n && h->e[r].cost < mc) m = r;
        if (m == i) break;
        h->e[i] = h->e[m];
        i = m;
    }
    if (h->n) h->e[i] = last;
    return top;
}

typedef struct GroupJob {
    LodObj* o;
    uint32_t* cls; // its clusters
    uint32_t ncls;
    // out
    LTri* out;
    uint32_t nout;
    uint32_t* sizes;
    uint32_t nsizes;
    float err;
    Sphere s;
    bool ok;
} GroupJob;

typedef struct LV {
    uint32_t gid;
    double q[10];
    uint32_t ver;
    bool locked, alive;
    Vec tris;
} LV;

static void quad_add_plane(double* q, double a, double b, double c, double d) {
    q[0] += a * a, q[1] += a * b, q[2] += a * c, q[3] += a * d;
    q[4] += b * b, q[5] += b * c, q[6] += b * d;
    q[7] += c * c, q[8] += c * d;
    q[9] += d * d;
}

static double quad_eval(const double* q, const double* r, const float* p) {
    double x = p[0], y = p[1], z = p[2];
    double s[10];
    for (int k = 0; k < 10; k++) s[k] = q[k] + r[k];
    return s[0] * x * x + 2 * s[1] * x * y + 2 * s[2] * x * z + 2 * s[3] * x + s[4] * y * y + 2 * s[5] * y * z + 2 * s[6] * y +
           s[7] * z * z + 2 * s[8] * z + s[9];
}

static void tri_normal(const float* a, const float* b, const float* c, double* n) {
    double e1[3] = { b[0] - a[0], b[1] - a[1], b[2] - a[2] }, e2[3] = { c[0] - a[0], c[1] - a[1], c[2] - a[2] };
    n[0] = e1[1] * e2[2] - e1[2] * e2[1];
    n[1] = e1[2] * e2[0] - e1[0] * e2[2];
    n[2] = e1[0] * e2[1] - e1[1] * e2[0];
}

static void simplify_group(void* arg, int gi) {
    GroupJob* j = &((GroupJob*)arg)[gi];
    LodObj* o = j->o;
    j->ok = false;
    // gather
    uint32_t nt = 0;
    for (uint32_t i = 0; i < j->ncls; i++) nt += o->cl[j->cls[i]].count;
    LTri* t = malloc(sizeof(LTri) * (nt ? nt : 1));
    uint8_t* tal = malloc(nt ? nt : 1);
    uint32_t hcap = 64;
    while (hcap < nt * 2u) hcap <<= 1;
    uint32_t* map = malloc(sizeof(uint32_t) * hcap);
    LV* lv = calloc((size_t)nt * 3 + 1, sizeof(LV));
    uint32_t ecap = 64;
    while (ecap < nt * 4u) ecap <<= 1;
    uint64_t* ekey = malloc(sizeof(uint64_t) * ecap);
    uint32_t* ecnt = calloc(ecap, sizeof(uint32_t));
    uint32_t* mark = calloc((size_t)nt * 3 + 1, sizeof(uint32_t));
    Heap heap = { 0 };
    uint32_t nlv = 0;
    bool fine = t && tal && map && lv && ekey && ecnt && mark;
    if (!fine) goto done;
    memset(map, 0xff, sizeof(uint32_t) * hcap);
    memset(ekey, 0xff, sizeof(uint64_t) * ecap);
    nt = 0;
    for (uint32_t i = 0; i < j->ncls; i++) {
        const LCluster* k = &o->cl[j->cls[i]];
        memcpy(t + nt, o->tris + k->first, sizeof(LTri) * k->count);
        nt += k->count;
    }
    for (uint32_t i = 0; i < nt; i++) {
        tal[i] = 1;
        for (int s = 0; s < 3; s++) {
            uint32_t g = t[i].v[s];
            uint32_t at = (uint32_t)hash64(g) & (hcap - 1);
            while (map[at] != UINT32_MAX && lv[map[at]].gid != g) at = (at + 1) & (hcap - 1);
            if (map[at] == UINT32_MAX) {
                map[at] = nlv;
                lv[nlv].gid = g;
                lv[nlv].alive = true;
                lv[nlv].locked = !o->freev[g];
                nlv++;
            }
            t[i].v[s] = map[at];
        }
    }
    // edges: borders lock their vertices
    for (uint32_t i = 0; i < nt; i++)
        for (int s = 0; s < 3; s++) {
            uint32_t a = t[i].v[s], b = t[i].v[(s + 1) % 3];
            uint64_t key = a < b ? ((uint64_t)a << 32 | b) : ((uint64_t)b << 32 | a);
            uint32_t at = (uint32_t)hash64(key) & (ecap - 1);
            while (ekey[at] != UINT64_MAX && ekey[at] != key) at = (at + 1) & (ecap - 1);
            ekey[at] = key;
            ecnt[at]++;
        }
    for (uint32_t at = 0; at < ecap; at++)
        if (ekey[at] != UINT64_MAX && ecnt[at] != 2) {
            lv[ekey[at] >> 32].locked = true;
            lv[ekey[at] & 0xffffffffu].locked = true;
        }
    // quadrics and adjacency
    for (uint32_t i = 0; i < nt; i++) {
        const float* p0 = &o->pos[(size_t)lv[t[i].v[0]].gid * 3];
        const float* p1 = &o->pos[(size_t)lv[t[i].v[1]].gid * 3];
        const float* p2 = &o->pos[(size_t)lv[t[i].v[2]].gid * 3];
        double nrm[3];
        tri_normal(p0, p1, p2, nrm);
        double l = sqrt(nrm[0] * nrm[0] + nrm[1] * nrm[1] + nrm[2] * nrm[2]);
        if (l > 0.0) {
            nrm[0] /= l, nrm[1] /= l, nrm[2] /= l;
            double d = -(nrm[0] * p0[0] + nrm[1] * p0[1] + nrm[2] * p0[2]);
            for (int s = 0; s < 3; s++) quad_add_plane(lv[t[i].v[s]].q, nrm[0], nrm[1], nrm[2], d);
        }
        for (int s = 0; s < 3; s++)
            if (!vec_push(&lv[t[i].v[s]].tris, i)) goto done;
    }
    // candidate collapses u -> v (u removable)
    for (uint32_t at = 0; at < ecap; at++) {
        if (ekey[at] == UINT64_MAX || ecnt[at] != 2) continue;
        uint32_t a = (uint32_t)(ekey[at] >> 32), b = (uint32_t)(ekey[at] & 0xffffffffu);
        for (int dir = 0; dir < 2; dir++) {
            uint32_t u = dir ? b : a, v = dir ? a : b;
            if (lv[u].locked) continue;
            HeapE e = { (float)quad_eval(lv[u].q, lv[v].q, &o->pos[(size_t)lv[v].gid * 3]), u, v, 0 };
            if (!heap_push(&heap, e)) goto done;
        }
    }
    uint32_t alive = nt, target = nt / 2, stamp = 0;
    double maxcost = 0.0;
    while (alive > target && heap.n > 0) {
        HeapE e = heap_pop(&heap);
        LV* U = &lv[e.u];
        LV* V = &lv[e.v];
        if (!U->alive || !V->alive || e.ver != (U->ver ^ (V->ver << 16))) continue;
        // link condition: the common neighbors of u and v are the two opposite corners of the edge's triangles
        stamp++;
        uint32_t edge_tris = 0, removed_cr = UINT32_MAX;
        for (uint32_t q = 0; q < U->tris.n; q++) {
            uint32_t ti = U->tris.d[q];
            if (!tal[ti]) continue;
            for (int s = 0; s < 3; s++) mark[t[ti].v[s]] = stamp;
        }
        uint32_t common = 0;
        stamp++;
        for (uint32_t q = 0; q < V->tris.n; q++) {
            uint32_t ti = V->tris.d[q];
            if (!tal[ti]) continue;
            bool has_u = false;
            for (int s = 0; s < 3; s++) has_u = has_u || t[ti].v[s] == e.u;
            if (has_u) {
                edge_tris++;
                if (removed_cr == UINT32_MAX)
                    for (int s = 0; s < 3; s++)
                        if (t[ti].v[s] == e.v) removed_cr = t[ti].cr[s];
            }
            for (int s = 0; s < 3; s++) {
                uint32_t w = t[ti].v[s];
                if (w == e.u || w == e.v) continue;
                if (mark[w] == stamp - 1) {
                    mark[w] = stamp; // counted once
                    common++;
                }
            }
        }
        if (edge_tris != 2 || common != 2) continue;
        // no flipped or degenerate triangle
        const float* pv = &o->pos[(size_t)V->gid * 3];
        bool flip = false;
        for (uint32_t q = 0; q < U->tris.n && !flip; q++) {
            uint32_t ti = U->tris.d[q];
            if (!tal[ti]) continue;
            int su = -1;
            bool has_v = false;
            for (int s = 0; s < 3; s++) {
                if (t[ti].v[s] == e.u) su = s;
                if (t[ti].v[s] == e.v) has_v = true;
            }
            if (has_v || su < 0) continue;
            const float* p[3];
            for (int s = 0; s < 3; s++) p[s] = &o->pos[(size_t)lv[t[ti].v[s]].gid * 3];
            double n0[3], n1[3];
            tri_normal(p[0], p[1], p[2], n0);
            p[su] = pv;
            tri_normal(p[0], p[1], p[2], n1);
            double d = n0[0] * n1[0] + n0[1] * n1[1] + n0[2] * n1[2];
            double l0 = sqrt(n0[0] * n0[0] + n0[1] * n0[1] + n0[2] * n0[2]), l1 = sqrt(n1[0] * n1[0] + n1[1] * n1[1] + n1[2] * n1[2]);
            if (l1 <= 1e-12 * (l0 + 1e-30) || d < 0.3 * l0 * l1) flip = true;
        }
        if (flip || removed_cr == UINT32_MAX) continue;
        // collapse
        for (uint32_t q = 0; q < U->tris.n; q++) {
            uint32_t ti = U->tris.d[q];
            if (!tal[ti]) continue;
            bool has_v = false;
            for (int s = 0; s < 3; s++) has_v = has_v || t[ti].v[s] == e.v;
            if (has_v) {
                tal[ti] = 0;
                alive--;
                continue;
            }
            for (int s = 0; s < 3; s++)
                if (t[ti].v[s] == e.u) {
                    t[ti].v[s] = e.v;
                    t[ti].cr[s] = removed_cr;
                }
            if (!vec_push(&V->tris, ti)) goto done;
        }
        for (int k = 0; k < 10; k++) V->q[k] += U->q[k];
        U->alive = false;
        V->ver++;
        if (e.cost > maxcost) maxcost = e.cost;
        // V's edges anew
        stamp++;
        for (uint32_t q = 0; q < V->tris.n; q++) {
            uint32_t ti = V->tris.d[q];
            if (!tal[ti]) continue;
            for (int s = 0; s < 3; s++) {
                uint32_t w = t[ti].v[s];
                if (w == e.v || mark[w] == stamp) continue;
                mark[w] = stamp;
                LV* W = &lv[w];
                if (!V->locked) {
                    HeapE x = { (float)quad_eval(V->q, W->q, &o->pos[(size_t)W->gid * 3]), e.v, w, V->ver ^ (W->ver << 16) };
                    if (!heap_push(&heap, x)) goto done;
                }
                if (!W->locked) {
                    HeapE x = { (float)quad_eval(W->q, V->q, pv), w, e.v, W->ver ^ (V->ver << 16) };
                    if (!heap_push(&heap, x)) goto done;
                }
            }
        }
    }
    if ((float)alive > LOD_FAIL_RATIO * (float)nt || alive == 0) goto done; // little gained: this group stops here
    // the survivors, cut into clusters
    j->out = malloc(sizeof(LTri) * alive);
    float* cen = malloc(sizeof(float) * 3 * alive);
    uint32_t* idx = malloc(sizeof(uint32_t) * alive);
    j->sizes = malloc(sizeof(uint32_t) * (alive / 64 + 4));
    if (!j->out || !cen || !idx || !j->sizes) {
        free(cen), free(idx);
        goto done;
    }
    LTri* tmp = malloc(sizeof(LTri) * alive);
    if (!tmp) {
        free(cen), free(idx);
        goto done;
    }
    uint32_t na = 0;
    for (uint32_t i = 0; i < nt; i++) {
        if (!tal[i]) continue;
        LTri x = t[i];
        for (int s = 0; s < 3; s++) x.v[s] = lv[x.v[s]].gid;
        tmp[na] = x;
        for (int a = 0; a < 3; a++)
            cen[na * 3 + a] = (o->pos[(size_t)x.v[0] * 3 + a] + o->pos[(size_t)x.v[1] * 3 + a] + o->pos[(size_t)x.v[2] * 3 + a]) * (1.0f / 3.0f);
        idx[na] = na;
        na++;
    }
    j->nsizes = 0;
    partition(cen, idx, na, RT_CLUSTER_TRIS, j->sizes, &j->nsizes);
    for (uint32_t i = 0; i < na; i++) j->out[i] = tmp[idx[i]];
    j->nout = na;
    free(tmp);
    free(cen);
    free(idx);
    // its error and sphere: at least its children's (the cut must be monotonic)
    float err = (float)sqrt(maxcost > 0.0 ? maxcost : 0.0);
    Sphere s = o->cl[j->cls[0]].s;
    for (uint32_t i = 0; i < j->ncls; i++) {
        const LCluster* k = &o->cl[j->cls[i]];
        if (k->err > err) err = k->err;
        s = sphere_union(s, k->s);
    }
    j->err = err;
    j->s = s;
    j->ok = true;
done:
    if (!j->ok) {
        free(j->out);
        free(j->sizes);
        j->out = NULL;
        j->sizes = NULL;
    }
    for (uint32_t i = 0; lv && i < nlv; i++) free(lv[i].tris.d);
    free(t), free(tal), free(map), free(lv), free(ekey), free(ecnt), free(mark), free(heap.e);
}

// --- the scene --------------------------------------------------------------------------

void rt_lod_permute_corners(uint32_t* corners, const uint32_t* perm, uint32_t n) {
    uint32_t* old = malloc(sizeof(uint32_t) * 3 * n);
    if (!old) return;
    memcpy(old, corners, sizeof(uint32_t) * 3 * n);
    for (uint32_t i = 0; i < n; i++)
        for (int q = 0; q < 3; q++) corners[i * 3 + q] = old[(size_t)perm[i] * 3 + q];
    free(old);
}

static bool eligible(const RtCpuScene* c, const RtObj* ob, uint32_t min_tris) {
    return ob->kind == RTO_MESH && ob->count >= min_tris && !ob->emissive && !c->attrs;
}

typedef struct SetupArgs {
    RtCpuScene* c;
    LodObj* objs;
} SetupArgs;

static void setup_object(void* arg, int i) {
    SetupArgs* a = arg;
    LodObj* o = &a->objs[i];
    o->ok = leaves(a->c, o);
    if (o->ok) {
        o->permuted = apply_perm(a->c, o);
        o->ok = o->permuted && weld(a->c, o);
    }
    for (uint32_t k = 0; o->ok && k < o->ncl; k++) cluster_bounds(o, &o->cl[k]);
}

static bool pool_room(LodObj* o, uint32_t more) {
    if (o->ntris + more <= o->tcap) return true;
    uint32_t nc = o->tcap * 2 > o->ntris + more ? o->tcap * 2 : o->ntris + more + 1024;
    LTri* g = realloc(o->tris, sizeof(LTri) * nc);
    if (!g) return false;
    o->tris = g;
    o->tcap = nc;
    return true;
}

static bool cl_room(LodObj* o, uint32_t more) {
    if (o->ncl + more <= o->clcap) return true;
    uint32_t nc = o->clcap * 2 > o->ncl + more ? o->clcap * 2 : o->ncl + more + 64;
    LCluster* g = realloc(o->cl, sizeof(LCluster) * nc);
    if (!g) return false;
    o->cl = g;
    o->clcap = nc;
    return true;
}

bool rt_lod_build(RtCpuScene* c, uint32_t min_tris) {
    double t0 = tl_time_seconds();
    c->lod_first = c->ntris;
    c->nlod = 0;
    int no = 0;
    for (int k = 0; k < c->obj_cap; k++)
        if (eligible(c, &c->obj[k], min_tris)) no++;
    if (no == 0) return true;
    LodObj* objs = calloc((size_t)no, sizeof(LodObj));
    if (!objs) return false;
    no = 0;
    for (int k = 0; k < c->obj_cap; k++) {
        const RtObj* ob = &c->obj[k];
        if (!eligible(c, ob, min_tris)) continue;
        objs[no].k = k;
        objs[no].first = ob->first;
        objs[no].n = ob->count;
        no++;
    }
    SetupArgs sa = { c, objs };
    bool prof = getenv("TLENDER_RT_LOD_PROFILE") != NULL;
    tl_parallel_for(no, setup_object, &sa);
    if (prof) printf("  [rt_lod: %d objetos, folhas e solda %.1f ms]\n", no, (tl_time_seconds() - t0) * 1000.0);
    for (int i = 0; i < no; i++) // a reordered object keeps its order (its corner tables are made in the old one)
        if (objs[i].permuted) {
            c->obj[objs[i].k].perm = objs[i].perm;
            objs[i].perm = NULL;
        }
    // levels: every object's current clusters grouped, all the groups of a level in parallel
    uint32_t** cur = calloc((size_t)no, sizeof(uint32_t*));
    uint32_t* ncur = calloc((size_t)no, sizeof(uint32_t));
    bool ok = cur && ncur;
    for (int i = 0; ok && i < no; i++) {
        LodObj* o = &objs[i];
        if (!o->ok) continue;
        cur[i] = malloc(sizeof(uint32_t) * o->ncl);
        if (!cur[i]) {
            ok = false;
            break;
        }
        for (uint32_t k = 0; k < o->ncl; k++) cur[i][k] = k;
        ncur[i] = o->ncl;
    }
    for (int level = 1; ok && level <= LOD_MAX_LEVELS; level++) {
        // the groups
        uint32_t ngroups = 0;
        for (int i = 0; i < no; i++)
            if (objs[i].ok && ncur[i] > 1) ngroups += ncur[i] / 2 + 2;
        if (ngroups == 0) break;
        GroupJob* jobs = calloc(ngroups, sizeof(GroupJob));
        uint32_t nj = 0;
        if (!jobs) {
            ok = false;
            break;
        }
        for (int i = 0; i < no && ok; i++) {
            LodObj* o = &objs[i];
            if (!o->ok || ncur[i] <= 1) {
                if (o->ok && ncur[i] == 1) ncur[i] = 0; // a single cluster left: the root
                continue;
            }
            float* cen = malloc(sizeof(float) * 3 * o->ncl);
            uint32_t* sizes = malloc(sizeof(uint32_t) * (ncur[i] + 2));
            if (!cen || !sizes) {
                free(cen), free(sizes);
                ok = false;
                break;
            }
            for (uint32_t q = 0; q < ncur[i]; q++) memcpy(&cen[(size_t)cur[i][q] * 3], o->cl[cur[i][q]].s.c, sizeof(float) * 3);
            uint32_t ns = 0;
            partition(cen, cur[i], ncur[i], LOD_GROUP, sizes, &ns);
            uint32_t at = 0;
            for (uint32_t g = 0; g < ns; g++) {
                jobs[nj].o = o;
                jobs[nj].cls = cur[i] + at;
                jobs[nj].ncls = sizes[g];
                at += sizes[g];
                nj++;
            }
            free(cen);
            free(sizes);
        }
        double tg = tl_time_seconds();
        if (ok) tl_parallel_for((int)nj, simplify_group, jobs);
        if (prof) printf("  [rt_lod: nível %d, %u grupos em %.1f ms]\n", level, nj, (tl_time_seconds() - tg) * 1000.0);
        // the new clusters (serial: pools grow)
        uint32_t** next = calloc((size_t)no, sizeof(uint32_t*));
        uint32_t* nnext = calloc((size_t)no, sizeof(uint32_t));
        uint32_t* nextcap = calloc((size_t)no, sizeof(uint32_t));
        if (!next || !nnext || !nextcap) ok = false;
        for (uint32_t q = 0; q < nj && ok; q++) {
            GroupJob* j = &jobs[q];
            LodObj* o = j->o;
            int oi = (int)(o - objs);
            if (!j->ok) continue; // its clusters are roots
            if (!pool_room(o, j->nout) || !cl_room(o, j->nsizes)) {
                ok = false;
                break;
            }
            uint32_t base = o->ntris;
            memcpy(o->tris + base, j->out, sizeof(LTri) * j->nout);
            o->ntris += j->nout;
            for (uint32_t i = 0; i < j->ncls; i++) {
                LCluster* k = &o->cl[j->cls[i]];
                k->ps = j->s;
                k->perr = j->err;
            }
            if (nnext[oi] + j->nsizes > nextcap[oi]) {
                uint32_t nc = (nnext[oi] + j->nsizes) * 2 + 16;
                uint32_t* g = realloc(next[oi], sizeof(uint32_t) * nc);
                if (!g) {
                    ok = false;
                    break;
                }
                next[oi] = g;
                nextcap[oi] = nc;
            }
            uint32_t at = base;
            for (uint32_t g = 0; g < j->nsizes; g++) {
                LCluster* k = &o->cl[o->ncl];
                memset(k, 0, sizeof *k);
                k->first = at;
                k->count = j->sizes[g];
                k->level = level;
                k->perr = 1e30f;
                at += j->sizes[g];
                k->s = j->s; // the lod sphere: the group's (its siblings share it), its own box for the culling
                k->err = j->err;
                next[oi][nnext[oi]++] = o->ncl++;
            }
        }
        for (uint32_t q = 0; q < nj; q++) {
            free(jobs[q].out);
            free(jobs[q].sizes);
        }
        free(jobs);
        for (int i = 0; i < no; i++) {
            free(cur[i]);
            cur[i] = next ? next[i] : NULL;
            ncur[i] = nnext ? nnext[i] : 0;
        }
        free(next);
        free(nnext);
        free(nextcap);
    }
    for (int i = 0; cur && i < no; i++) free(cur[i]);
    free(cur);
    free(ncur);
    // the scene: the coarse triangles after the converted ones (before the free slots and the spheres), the clusters
    uint32_t nlod = 0;
    for (int i = 0; ok && i < no; i++)
        if (objs[i].ok) nlod += objs[i].ntris - objs[i].n;
    float *nv = NULL, *na = NULL;
    uint32_t lf = c->ntris, old_cap = c->tri_cap, ncap = c->tri_cap + nlod;
    if (ok && nlod > 0) {
        size_t nt = (size_t)ncap + c->nsph;
        nv = malloc(sizeof(float) * 9 * nt);
        na = malloc(sizeof(float) * RENDER_TRI_ATTR * nt);
        ok = nv && na;
        if (ok) {
            memcpy(nv, c->verts, sizeof(float) * 9 * lf);
            memcpy(na, c->attr, sizeof(float) * RENDER_TRI_ATTR * lf);
            memcpy(nv + ((size_t)lf + nlod) * 9, c->verts + (size_t)lf * 9, sizeof(float) * 9 * (old_cap - lf));
            memcpy(na + ((size_t)lf + nlod) * RENDER_TRI_ATTR, c->attr + (size_t)lf * RENDER_TRI_ATTR,
                   sizeof(float) * RENDER_TRI_ATTR * (old_cap - lf));
            if (c->nsph) {
                memcpy(nv + (size_t)ncap * 9, c->verts + (size_t)old_cap * 9, sizeof(float) * 9 * c->nsph);
                memcpy(na + (size_t)ncap * RENDER_TRI_ATTR, c->attr + (size_t)old_cap * RENDER_TRI_ATTR,
                       sizeof(float) * RENDER_TRI_ATTR * c->nsph);
            }
        }
    }
    const float* vsrc = nv ? nv : c->verts;
    float* asrc = na ? na : c->attr;
    uint32_t at = lf;
    for (int i = 0; ok && i < no; i++) {
        LodObj* o = &objs[i];
        RtObj* ob = &c->obj[o->k];
        if (!o->ok) continue;
        uint32_t nl = o->ntris - o->n;
        ob->lod_first = at;
        ob->lod_count = nl;
        ob->lod_src = nl ? malloc(sizeof(uint32_t) * 3 * nl) : NULL;
        ob->lod_ncl = o->ncl;
        ob->lod_cl = malloc(sizeof(uint32_t) * 8 * o->ncl);
        ob->lod_info = malloc(sizeof(float) * RT_LOD_INFO * o->ncl);
        if ((nl && !ob->lod_src) || !ob->lod_cl || !ob->lod_info) {
            ok = false;
            break;
        }
        for (uint32_t q = 0; q < nl; q++) {
            const LTri* x = &o->tris[o->n + q];
            float* pv = nv + ((size_t)at + q) * 9;
            float* pa = na + ((size_t)at + q) * RENDER_TRI_ATTR;
            memcpy(pa, na + ((size_t)o->first + x->orig) * RENDER_TRI_ATTR, sizeof(float) * RENDER_TRI_ATTR);
            for (int s = 0; s < 3; s++) {
                uint32_t src = o->first + x->cr[s] / 3, sl = x->cr[s] % 3;
                memcpy(pv + s * 3, nv + (size_t)src * 9 + sl * 3, sizeof(float) * 3);
                memcpy(pa + s * 3, na + (size_t)src * RENDER_TRI_ATTR + sl * 3, sizeof(float) * 3);
                memcpy(pa + 9 + s * 2, na + (size_t)src * RENDER_TRI_ATTR + 9 + sl * 2, sizeof(float) * 2);
                ob->lod_src[q * 3 + s] = x->cr[s];
            }
        }
        for (uint32_t q = 0; q < o->ncl; q++) {
            const LCluster* k = &o->cl[q];
            uint32_t f = k->level == 0 ? o->first + k->first : at + (k->first - o->n);
            float lo[3] = { FLT_MAX, FLT_MAX, FLT_MAX }, hi[3] = { -FLT_MAX, -FLT_MAX, -FLT_MAX };
            for (uint32_t tt = f; tt < f + k->count; tt++)
                for (int s = 0; s < 9; s++) {
                    float v = vsrc[(size_t)tt * 9 + s];
                    if (v < lo[s % 3]) lo[s % 3] = v;
                    if (v > hi[s % 3]) hi[s % 3] = v;
                }
            uint32_t* e = ob->lod_cl + (size_t)q * 8;
            memcpy(e, lo, sizeof lo);
            memcpy(e + 3, hi, sizeof hi);
            e[6] = f;
            e[7] = k->count;
            float* in = ob->lod_info + (size_t)q * RT_LOD_INFO;
            memcpy(in, k->s.c, sizeof(float) * 3);
            in[3] = k->s.r;
            in[4] = k->err;
            memcpy(in + 5, k->ps.c, sizeof(float) * 3);
            in[8] = k->ps.r;
            in[9] = k->perr;
            in[10] = (float)k->level;
            in[11] = 0.0f;
            if (k->level + 1 > ob->lod_levels) ob->lod_levels = k->level + 1;
        }
        at += nl;
    }
    (void)asrc;
    if (ok && nv) {
        free(c->verts);
        free(c->attr);
        c->verts = nv;
        c->attr = na;
        c->tri_cap = ncap;
        c->ntris = lf + nlod;
        c->nlod = nlod;
        int nk = (int)c->tri_cap;
        memcpy(&c->kf[KD_OFFSET + KD_NUM_TRIS], &nk, sizeof nk);
    } else {
        free(nv);
        free(na);
    }
    for (int i = 0; i < no; i++) {
        free(objs[i].pos);
        free(objs[i].freev);
        free(objs[i].tris);
        free(objs[i].cl);
        free(objs[i].perm);
    }
    free(objs);
    c->lod_ms = (tl_time_seconds() - t0) * 1000.0;
    return ok;
}

void rt_lod_default_info(float* in) {
    memset(in, 0, sizeof(float) * RT_LOD_INFO);
    in[9] = 1e30f; // no parent: drawn at any distance
}

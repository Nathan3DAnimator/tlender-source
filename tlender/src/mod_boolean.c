// Boolean: Difference / Union / Intersect of the object's mesh (A) with the operand (B, already in A's space).
// Exact solver: every topological decision is an exact predicate on the input vertices (orient3d / orient2d with a
// floating filter and an expansion-arithmetic fallback, Shewchuk's), so the cut is watertight however the meshes
// touch: coplanar faces, a vertex on a face, edges crossing edges. The steps:
//   1. both meshes as triangles (the faces' n-gons split by ear clipping), one edge list;
//   2. the pairs of triangles whose boxes overlap (a BVH of B), tested in threads: the segment where they cross has
//      endpoints named symbolically (an edge of one crossing a triangle of the other, two edges crossing, or a
//      vertex), so both meshes and the neighbors of each triangle get the very same points;
//   3. each cut triangle is triangulated with its edge points, inner points and the segments as constraints;
//   4. the pieces between intersection curves (patches) are classified once each: inside / outside the other mesh
//      (ray winding numbers, several rays), or on a coplanar face of it with the same or the opposite normal;
//   5. the kept pieces of each original face are merged back into polygons (faces with holes split in two, like
//      Blender's), the untouched faces stay as they were.
// Fast: the same steps with the floating predicates only and without the coplanar handling.
#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mod_mesh.h"
#include "mod_ops.h"
#include "platform.h"

typedef struct d3 {
    double x, y, z;
} d3;

static inline d3 d3v(double x, double y, double z) { d3 r = { x, y, z }; return r; }
static inline d3 d3_sub(d3 a, d3 b) { return d3v(a.x - b.x, a.y - b.y, a.z - b.z); }
static inline d3 d3_add(d3 a, d3 b) { return d3v(a.x + b.x, a.y + b.y, a.z + b.z); }
static inline d3 d3_scale(d3 a, double s) { return d3v(a.x * s, a.y * s, a.z * s); }
static inline double d3_dot(d3 a, d3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline d3 d3_cross(d3 a, d3 b) { return d3v(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
static inline double d3_get(d3 a, int i) { return i == 0 ? a.x : (i == 1 ? a.y : a.z); }

// ---------------------------------------------------------------------------
// Exact predicates (expansion arithmetic)
// ---------------------------------------------------------------------------

static inline void two_sum(double a, double b, double* x, double* y) {
    *x = a + b;
    double bv = *x - a, av = *x - bv;
    *y = (a - av) + (b - bv);
}
static inline void two_prod(double a, double b, double* x, double* y) {
    *x = a * b;
    *y = fma(a, b, -*x);
}

// h = e + f (zero elimination); returns the length
static int exp_sum(int elen, const double* e, int flen, const double* f, double* h) {
    // Simple merge of components then compression by repeated two_sum (not the fastest, exact)
    int n = 0;
    double q = 0.0;
    int i = 0, j = 0;
    double tmp[256];
    int m = 0;
    while (i < elen || j < flen) {
        if (j >= flen || (i < elen && fabs(e[i]) < fabs(f[j]))) tmp[m++] = e[i++];
        else tmp[m++] = f[j++];
    }
    if (m == 0) {
        h[0] = 0.0;
        return 1;
    }
    q = tmp[0];
    for (int k = 1; k < m; k++) {
        double s, err;
        two_sum(q, tmp[k], &s, &err);
        if (err != 0.0) h[n++] = err;
        q = s;
    }
    if (q != 0.0 || n == 0) h[n++] = q;
    return n;
}

// h = e * b
static int exp_scale(int elen, const double* e, double b, double* h) {
    double parts[256];
    int m = 0;
    for (int i = 0; i < elen; i++) {
        double p, err;
        two_prod(e[i], b, &p, &err);
        parts[m++] = err;
        parts[m++] = p;
    }
    double z[1] = { 0.0 };
    return exp_sum(m, parts, 0, z, h);
}

static int exp_mul(int alen, const double* a, int blen, const double* b, double* h) {
    double acc[256], t[256], u[256];
    int n = 1;
    acc[0] = 0.0;
    for (int i = 0; i < blen; i++) {
        int tl = exp_scale(alen, a, b[i], t);
        n = exp_sum(n, acc, tl, t, u);
        memcpy(acc, u, sizeof(double) * (size_t)n);
    }
    memcpy(h, acc, sizeof(double) * (size_t)n);
    return n;
}

static double exp_sign_value(int n, const double* e) { return e[n - 1]; }

static double orient3d_exact(d3 a, d3 b, d3 c, d3 d) {
    double ax[2], ay[2], az[2], bx[2], by[2], bz[2], cx[2], cy[2], cz[2];
    two_sum(a.x, -d.x, &ax[1], &ax[0]);
    two_sum(a.y, -d.y, &ay[1], &ay[0]);
    two_sum(a.z, -d.z, &az[1], &az[0]);
    two_sum(b.x, -d.x, &bx[1], &bx[0]);
    two_sum(b.y, -d.y, &by[1], &by[0]);
    two_sum(b.z, -d.z, &bz[1], &bz[0]);
    two_sum(c.x, -d.x, &cx[1], &cx[0]);
    two_sum(c.y, -d.y, &cy[1], &cy[0]);
    two_sum(c.z, -d.z, &cz[1], &cz[0]);
    double t1[16], t2[16], m1[64], m2[64], m3[64], s1[128], r1[256], r2[256];
    int n1, n2, k1, k2, k3, ns;
    // bdy*cdz - bdz*cdy
    n1 = exp_mul(2, by, 2, cz, t1);
    n2 = exp_mul(2, bz, 2, cy, t2);
    for (int i = 0; i < n2; i++) t2[i] = -t2[i];
    ns = exp_sum(n1, t1, n2, t2, s1);
    k1 = exp_mul(2, ax, ns, s1, m1);
    // cdy*adz - cdz*ady
    n1 = exp_mul(2, cy, 2, az, t1);
    n2 = exp_mul(2, cz, 2, ay, t2);
    for (int i = 0; i < n2; i++) t2[i] = -t2[i];
    ns = exp_sum(n1, t1, n2, t2, s1);
    k2 = exp_mul(2, bx, ns, s1, m2);
    // ady*bdz - adz*bdy
    n1 = exp_mul(2, ay, 2, bz, t1);
    n2 = exp_mul(2, az, 2, by, t2);
    for (int i = 0; i < n2; i++) t2[i] = -t2[i];
    ns = exp_sum(n1, t1, n2, t2, s1);
    k3 = exp_mul(2, cx, ns, s1, m3);
    int r = exp_sum(k1, m1, k2, m2, r1);
    r = exp_sum(r, r1, k3, m3, r2);
    return exp_sign_value(r, r2);
}

static bool g_exact = true; // per evaluation (the Fast solver turns it off); set before the threads start

// Sign-correct orient3d: > 0 when d is below the plane of a, b, c (counter-clockwise seen from above)
static double orient3d(d3 a, d3 b, d3 c, d3 d) {
    double adx = a.x - d.x, bdx = b.x - d.x, cdx = c.x - d.x;
    double ady = a.y - d.y, bdy = b.y - d.y, cdy = c.y - d.y;
    double adz = a.z - d.z, bdz = b.z - d.z, cdz = c.z - d.z;
    double bdxcdy = bdx * cdy, cdxbdy = cdx * bdy, cdxady = cdx * ady, adxcdy = adx * cdy, adxbdy = adx * bdy, bdxady = bdx * ady;
    double det = adz * (bdxcdy - cdxbdy) + bdz * (cdxady - adxcdy) + cdz * (adxbdy - bdxady);
    if (!g_exact) return det;
    double perm = (fabs(bdxcdy) + fabs(cdxbdy)) * fabs(adz) + (fabs(cdxady) + fabs(adxcdy)) * fabs(bdz) +
                  (fabs(adxbdy) + fabs(bdxady)) * fabs(cdz);
    double bound = 7.7715611723761027e-16 * perm; // Shewchuk's o3derrboundA
    if (det > bound || -det > bound) return det;
    return orient3d_exact(a, b, c, d);
}

static double orient2d_exact(double ax, double ay, double bx, double by, double cx, double cy) {
    double acx[2], acy[2], bcx[2], bcy[2], t1[8], t2[8], h[16];
    two_sum(ax, -cx, &acx[1], &acx[0]);
    two_sum(ay, -cy, &acy[1], &acy[0]);
    two_sum(bx, -cx, &bcx[1], &bcx[0]);
    two_sum(by, -cy, &bcy[1], &bcy[0]);
    int n1 = exp_mul(2, acx, 2, bcy, t1);
    int n2 = exp_mul(2, acy, 2, bcx, t2);
    for (int i = 0; i < n2; i++) t2[i] = -t2[i];
    int n = exp_sum(n1, t1, n2, t2, h);
    return exp_sign_value(n, h);
}

// > 0 when a, b, c turn counter-clockwise
static double orient2d(double ax, double ay, double bx, double by, double cx, double cy) {
    double detl = (ax - cx) * (by - cy), detr = (ay - cy) * (bx - cx), det = detl - detr;
    if (!g_exact) return det;
    double bound = 3.3306690738754716e-16 * (fabs(detl) + fabs(detr)); // ccwerrboundA
    if (det > bound || -det > bound) return det;
    return orient2d_exact(ax, ay, bx, by, cx, cy);
}

static inline int sgn(double v) { return (v > 0.0) - (v < 0.0); }

// ---------------------------------------------------------------------------
// Input triangles and edges
// ---------------------------------------------------------------------------

typedef struct BTri {
    uint32_t v[3];    // global vertex ids (A's, then B's)
    uint32_t e[3];    // e[k]: the edge v[k] -> v[(k + 1) % 3]
    uint32_t face;    // the face of its mesh
    uint8_t mesh;     // 0: A, 1: B
    int8_t ax;        // the dropped axis of its plane (dominant normal), 2D projection
    bool flip2d;      // the projection mirrors it
    uint8_t real;     // bit k: e[k] is an edge of the original face (not a triangulation diagonal)
} BTri;

typedef struct EMap {
    uint64_t* k;
    uint32_t* v;
    uint32_t mask;
} EMap;

static bool em_init(EMap* m, uint64_t n) {
    uint64_t c = 16;
    while (c < n * 2 + 2) c *= 2;
    m->k = malloc(sizeof *m->k * c);
    m->v = malloc(sizeof *m->v * c);
    m->mask = (uint32_t)(c - 1);
    if (!m->k || !m->v) {
        free(m->k);
        free(m->v);
        m->k = NULL;
        m->v = NULL;
        return false;
    }
    memset(m->k, 0xff, sizeof *m->k * c);
    return true;
}
static void em_free(EMap* m) {
    free(m->k);
    free(m->v);
    m->k = NULL;
    m->v = NULL;
}
static inline uint32_t em_hash(uint64_t key, uint32_t mask) { return (uint32_t)((key * 0x9E3779B97F4A7C15ull) >> 35) & mask; }
// Inserts key with value *val if absent; returns true when it was there (*val then holds the existing value)
static bool em_get_or_put(EMap* m, uint64_t key, uint32_t* val) {
    uint32_t i = em_hash(key, m->mask);
    while (m->k[i] != UINT64_MAX) {
        if (m->k[i] == key) {
            *val = m->v[i];
            return true;
        }
        i = (i + 1) & m->mask;
    }
    m->k[i] = key;
    m->v[i] = *val;
    return false;
}
static uint32_t em_get(const EMap* m, uint64_t key) {
    uint32_t i = em_hash(key, m->mask);
    while (m->k[i] != UINT64_MAX) {
        if (m->k[i] == key) return m->v[i];
        i = (i + 1) & m->mask;
    }
    return UINT32_MAX;
}
static inline uint64_t pair_key(uint32_t a, uint32_t b) { return a < b ? ((uint64_t)a << 32 | b) : ((uint64_t)b << 32 | a); }

// ---------------------------------------------------------------------------
// Points (vertices and the intersections), by symbolic key
// ---------------------------------------------------------------------------

enum { K_VERT = 1, K_EDGE_TRI = 2, K_EDGE_EDGE = 3, K_EXTRA = 0 };
static inline uint64_t key_make(int type, uint32_t a, uint32_t b) {
    return ((uint64_t)type << 62) | ((uint64_t)(a & 0x7fffffffu) << 31) | (uint64_t)(b & 0x7fffffffu);
}

typedef struct PEvent { // a point found by a pair test
    uint64_t key;
    d3 pos;
    uint32_t edge[2];  // the edges it lies on (UINT32_MAX: none)
    double t[2];       // its parameter along each
    uint32_t tri;      // the triangle it lies inside (K_EDGE_TRI: the triangle; else UINT32_MAX)
} PEvent;

typedef struct SEvent { // a constraint segment of a triangle
    uint32_t tri;
    uint64_t p, q;
} SEvent;

typedef struct CoEvent { // a coplanar pair
    uint32_t a, b;
    bool same;           // same normal direction
} CoEvent;

typedef struct EvBuf {
    PEvent* p;
    uint32_t np, cp;
    SEvent* s;
    uint32_t ns, cs;
    CoEvent* c;
    uint32_t nc, cc;
    bool failed;
} EvBuf;

static void* grow_buf(void* p, uint32_t* cap, uint32_t need, size_t elem, bool* failed) {
    if (need <= *cap) return p;
    uint32_t n = *cap ? *cap * 2 : 64;
    while (n < need) n *= 2;
    void* q = realloc(p, elem * n);
    if (!q) {
        *failed = true;
        return p;
    }
    *cap = n;
    return q;
}

static void ev_point(EvBuf* b, PEvent e) {
    b->p = grow_buf(b->p, &b->cp, b->np + 1, sizeof *b->p, &b->failed);
    if (b->np < b->cp) b->p[b->np++] = e;
}
static void ev_seg(EvBuf* b, uint32_t tri, uint64_t p, uint64_t q) {
    if (p == q) return;
    b->s = grow_buf(b->s, &b->cs, b->ns + 1, sizeof *b->s, &b->failed);
    if (b->ns < b->cs) b->s[b->ns++] = (SEvent){ tri, p, q };
}
static void ev_co(EvBuf* b, uint32_t a, uint32_t c, bool same) {
    b->c = grow_buf(b->c, &b->cc, b->nc + 1, sizeof *b->c, &b->failed);
    if (b->nc < b->cc) b->c[b->nc++] = (CoEvent){ a, c, same };
}

typedef struct BoolCtx {
    d3* P;           // input vertices (A then B)
    uint32_t nva, nv;
    BTri* tris;
    uint32_t ntri, ntri_a;
    uint32_t (*edges)[2];
    uint32_t ne;
    // BVH of B's triangles
    struct BNode* nodes;
    uint32_t* order;
    uint32_t nnodes;
    d3* tlo;         // per triangle box
    d3* thi;
} BoolCtx;

static d3 tri_normal(const BoolCtx* c, uint32_t t) {
    const BTri* T = &c->tris[t];
    return d3_cross(d3_sub(c->P[T->v[1]], c->P[T->v[0]]), d3_sub(c->P[T->v[2]], c->P[T->v[0]]));
}

static void proj(const BoolCtx* c, const BTri* T, d3 p, double* x, double* y) {
    int ax = T->ax, i0 = (ax + 1) % 3, i1 = (ax + 2) % 3;
    *x = d3_get(p, i0);
    *y = T->flip2d ? -d3_get(p, i1) : d3_get(p, i1);
    (void)c;
}

// Point p (on the plane of T) against T in its projection: 0 outside, 1 inside, 2 on edge *e (local), 3 on vertex *v
static int in_tri2d(const BoolCtx* c, const BTri* T, d3 p, int* ek, int* vk) {
    double px, py, x[3], y[3];
    proj(c, T, p, &px, &py);
    for (int k = 0; k < 3; k++) proj(c, T, c->P[T->v[k]], &x[k], &y[k]);
    int s[3];
    for (int k = 0; k < 3; k++) s[k] = sgn(orient2d(x[k], y[k], x[(k + 1) % 3], y[(k + 1) % 3], px, py));
    if (s[0] < 0 || s[1] < 0 || s[2] < 0) return 0;
    int z = (s[0] == 0) + (s[1] == 0) + (s[2] == 0);
    if (z == 0) return 1;
    if (z == 1) {
        *ek = s[0] == 0 ? 0 : (s[1] == 0 ? 1 : 2);
        return 2;
    }
    // two zeros: the vertex shared by both edges (edge k runs from v[k] to v[k + 1])
    if (s[0] == 0 && s[1] == 0) *vk = 1;
    else if (s[1] == 0 && s[2] == 0) *vk = 2;
    else *vk = 0;
    return 3;
}

static double edge_param(const BoolCtx* c, uint32_t e, d3 p) {
    d3 a = c->P[c->edges[e][0]], b = c->P[c->edges[e][1]];
    d3 d = d3_sub(b, a);
    double l2 = d3_dot(d, d);
    return l2 > 0 ? d3_dot(d3_sub(p, a), d) / l2 : 0.0;
}

static PEvent pe_vert(const BoolCtx* c, uint32_t v, uint32_t on_edge) {
    PEvent e = { key_make(K_VERT, v, 0), c->P[v], { on_edge, UINT32_MAX }, { 0, 0 }, UINT32_MAX };
    if (on_edge != UINT32_MAX) e.t[0] = edge_param(c, on_edge, c->P[v]);
    return e;
}

// Crossing of edge e (from mesh of tri `owner`) with the plane of triangle t; on: the edge of t it lands on
// (UINT32_MAX inside), on_vert: the vertex of t (UINT32_MAX)
static PEvent pe_cross(const BoolCtx* c, uint32_t e, uint32_t t, uint32_t on, uint32_t on_vert) {
    if (on_vert != UINT32_MAX) return pe_vert(c, on_vert, e);
    const BTri* T = &c->tris[t];
    d3 p = c->P[c->edges[e][0]], q = c->P[c->edges[e][1]];
    double op = orient3d(c->P[T->v[0]], c->P[T->v[1]], c->P[T->v[2]], p);
    double oq = orient3d(c->P[T->v[0]], c->P[T->v[1]], c->P[T->v[2]], q);
    double s = op != oq ? op / (op - oq) : 0.5;
    if (s < 0) s = 0;
    if (s > 1) s = 1;
    PEvent ev;
    ev.pos = d3_add(p, d3_scale(d3_sub(q, p), s));
    ev.edge[0] = e;
    ev.t[0] = s;
    ev.edge[1] = UINT32_MAX;
    ev.t[1] = 0;
    ev.tri = UINT32_MAX;
    if (on == UINT32_MAX) {
        ev.key = key_make(K_EDGE_TRI, e, t);
        ev.tri = t;
    } else {
        uint32_t lo = e < on ? e : on, hi = e < on ? on : e;
        ev.key = key_make(K_EDGE_EDGE, lo, hi);
        ev.edge[1] = on;
        ev.t[1] = edge_param(c, on, ev.pos);
    }
    return ev;
}

// Edge-edge crossing in a plane (coplanar triangles): the point on e1 where it meets e2
static PEvent pe_ee(const BoolCtx* c, uint32_t e1, uint32_t e2) {
    d3 p = c->P[c->edges[e1][0]], q = c->P[c->edges[e1][1]], r = c->P[c->edges[e2][0]], s = c->P[c->edges[e2][1]];
    d3 d1 = d3_sub(q, p), d2 = d3_sub(s, r), w = d3_sub(p, r);
    double a = d3_dot(d1, d1), b = d3_dot(d1, d2), cc = d3_dot(d2, d2), d = d3_dot(d1, w), e = d3_dot(d2, w);
    double den = a * cc - b * b;
    double t = den != 0 ? (b * e - cc * d) / den : 0.5;
    if (t < 0) t = 0;
    if (t > 1) t = 1;
    PEvent ev;
    ev.pos = d3_add(p, d3_scale(d1, t));
    uint32_t lo = e1 < e2 ? e1 : e2, hi = e1 < e2 ? e2 : e1;
    ev.key = key_make(K_EDGE_EDGE, lo, hi);
    ev.edge[0] = e1;
    ev.t[0] = t;
    ev.edge[1] = e2;
    ev.t[1] = edge_param(c, e2, ev.pos);
    ev.tri = UINT32_MAX;
    return ev;
}

// The crossings of triangle X's boundary with the plane of triangle Y that lie inside Y (closed). o: the signs of
// X's vertices against Y's plane.
static int boundary_in(const BoolCtx* c, uint32_t x, uint32_t y, const int* o, PEvent* out) {
    const BTri* X = &c->tris[x];
    const BTri* Y = &c->tris[y];
    int n = 0;
    for (int k = 0; k < 3; k++) {
        int i = k, j = (k + 1) % 3;
        if (o[i] * o[j] < 0) {
            d3 p = c->P[X->v[i]], q = c->P[X->v[j]];
            int s[3];
            for (int m = 0; m < 3; m++) s[m] = sgn(orient3d(p, q, c->P[Y->v[m]], c->P[Y->v[(m + 1) % 3]]));
            bool pos = s[0] >= 0 && s[1] >= 0 && s[2] >= 0, neg = s[0] <= 0 && s[1] <= 0 && s[2] <= 0;
            if (!pos && !neg) continue;
            int z = (s[0] == 0) + (s[1] == 0) + (s[2] == 0);
            uint32_t on = UINT32_MAX, onv = UINT32_MAX;
            if (z == 1) on = Y->e[s[0] == 0 ? 0 : (s[1] == 0 ? 1 : 2)];
            else if (z >= 2) onv = Y->v[(s[0] == 0 && s[1] == 0) ? 1 : ((s[1] == 0 && s[2] == 0) ? 2 : 0)];
            out[n++] = pe_cross(c, X->e[k], y, on, onv);
        }
    }
    for (int k = 0; k < 3; k++) {
        if (o[k] != 0) continue;
        int ek = -1, vk = -1;
        int r = in_tri2d(c, Y, c->P[X->v[k]], &ek, &vk);
        if (r == 0) continue;
        out[n++] = pe_vert(c, X->v[k], r == 2 ? Y->e[ek] : UINT32_MAX);
        if (r == 1) out[n - 1].tri = y;
    }
    return n;
}

// The parts of edge e (of triangle X, coplanar with Y) inside Y: points (Y's edge crossings, X's endpoints inside Y)
// and the segments between them that lie inside Y, as constraints of Y.
static void coplanar_edge_in(const BoolCtx* c, EvBuf* b, uint32_t x, int k, uint32_t y) {
    const BTri* X = &c->tris[x];
    const BTri* Y = &c->tris[y];
    uint32_t e = X->e[k];
    uint32_t p = X->v[k], q = X->v[(k + 1) % 3];
    double px, py, qx, qy, yx[3], yy[3];
    proj(c, Y, c->P[p], &px, &py);
    proj(c, Y, c->P[q], &qx, &qy);
    for (int m = 0; m < 3; m++) proj(c, Y, c->P[Y->v[m]], &yx[m], &yy[m]);
    PEvent pts[8];
    double tt[8];
    int n = 0;
    int ek, vk;
    if (in_tri2d(c, Y, c->P[p], &ek, &vk)) {
        pts[n] = pe_vert(c, p, UINT32_MAX);
        tt[n++] = 0.0;
    }
    if (in_tri2d(c, Y, c->P[q], &ek, &vk)) {
        pts[n] = pe_vert(c, q, UINT32_MAX);
        tt[n++] = 1.0;
    }
    for (int m = 0; m < 3; m++) {
        int a = m, d = (m + 1) % 3;
        int s1 = sgn(orient2d(px, py, qx, qy, yx[a], yy[a])), s2 = sgn(orient2d(px, py, qx, qy, yx[d], yy[d]));
        int s3 = sgn(orient2d(yx[a], yy[a], yx[d], yy[d], px, py)), s4 = sgn(orient2d(yx[a], yy[a], yx[d], yy[d], qx, qy));
        if (s1 == 0 && s2 == 0) continue; // collinear: the endpoints inside are found above
        if (s1 * s2 > 0 || s3 * s4 > 0) continue;
        if (s1 * s2 < 0 && s3 * s4 < 0) { // proper crossing
            pts[n] = pe_ee(c, e, Y->e[m]);
            tt[n] = pts[n].t[0];
            n++;
        } else if (s1 == 0 && s3 * s4 < 0) { // Y's vertex a on the edge
            pts[n] = pe_vert(c, Y->v[a], e);
            tt[n] = pts[n].t[0];
            n++;
        } else if (s2 == 0 && s3 * s4 < 0) {
            pts[n] = pe_vert(c, Y->v[d], e);
            tt[n] = pts[n].t[0];
            n++;
        }
        if (n >= 7) break;
    }
    // sort along the edge, drop repeats, keep the pieces whose middle is inside Y
    for (int i = 1; i < n; i++)
        for (int j = i; j > 0 && tt[j] < tt[j - 1]; j--) {
            double t = tt[j];
            tt[j] = tt[j - 1];
            tt[j - 1] = t;
            PEvent pe = pts[j];
            pts[j] = pts[j - 1];
            pts[j - 1] = pe;
        }
    int m = 0;
    for (int i = 0; i < n; i++)
        if (!m || pts[m - 1].key != pts[i].key) pts[m] = pts[i], tt[m++] = tt[i];
    for (int i = 0; i < m; i++) ev_point(b, pts[i]);
    for (int i = 0; i + 1 < m; i++) {
        d3 mid = d3_scale(d3_add(pts[i].pos, pts[i + 1].pos), 0.5);
        double mx, my;
        proj(c, Y, mid, &mx, &my);
        bool inside = true;
        for (int s = 0; s < 3 && inside; s++) inside = orient2d(yx[s], yy[s], yx[(s + 1) % 3], yy[(s + 1) % 3], mx, my) > 0;
        if (inside) ev_seg(b, y, pts[i].key, pts[i + 1].key);
    }
}

static void tri_pair(const BoolCtx* c, EvBuf* b, uint32_t ta, uint32_t tb, bool coplanar_ok) {
    const BTri* A = &c->tris[ta];
    const BTri* B = &c->tris[tb];
    int oB[3], oA[3];
    for (int k = 0; k < 3; k++) oB[k] = sgn(orient3d(c->P[A->v[0]], c->P[A->v[1]], c->P[A->v[2]], c->P[B->v[k]]));
    if ((oB[0] > 0 && oB[1] > 0 && oB[2] > 0) || (oB[0] < 0 && oB[1] < 0 && oB[2] < 0)) return;
    for (int k = 0; k < 3; k++) oA[k] = sgn(orient3d(c->P[B->v[0]], c->P[B->v[1]], c->P[B->v[2]], c->P[A->v[k]]));
    if ((oA[0] > 0 && oA[1] > 0 && oA[2] > 0) || (oA[0] < 0 && oA[1] < 0 && oA[2] < 0)) return;
    if (oB[0] == 0 && oB[1] == 0 && oB[2] == 0) {
        if (!coplanar_ok) return;
        // overlapping coplanar triangles: each one's edges inside the other become constraints
        bool any = false;
        for (int k = 0; k < 3; k++) {
            uint32_t before = b->ns + b->np;
            coplanar_edge_in(c, b, ta, k, tb);
            coplanar_edge_in(c, b, tb, k, ta);
            any |= b->ns + b->np != before;
        }
        // overlap without crossing (one inside the other) still counts
        int ek, vk;
        if (!any) {
            d3 ca = d3_scale(d3_add(d3_add(c->P[A->v[0]], c->P[A->v[1]]), c->P[A->v[2]]), 1.0 / 3.0);
            d3 cb = d3_scale(d3_add(d3_add(c->P[B->v[0]], c->P[B->v[1]]), c->P[B->v[2]]), 1.0 / 3.0);
            any = in_tri2d(c, B, ca, &ek, &vk) == 1 || in_tri2d(c, A, cb, &ek, &vk) == 1;
        }
        if (any) ev_co(b, ta, tb, d3_dot(tri_normal(c, ta), tri_normal(c, tb)) > 0);
        return;
    }
    PEvent pts[12];
    int n = boundary_in(c, ta, tb, oA, pts);
    n += boundary_in(c, tb, ta, oB, pts + n);
    // distinct keys
    int m = 0;
    for (int i = 0; i < n; i++) {
        bool dup = false;
        for (int j = 0; j < m && !dup; j++) dup = pts[j].key == pts[i].key;
        if (!dup) pts[m++] = pts[i];
    }
    if (m < 2) return; // touching at a point (or not at all)
    if (m > 2) {       // degenerate: the two extremes along the intersection line
        d3 dir = d3_cross(tri_normal(c, ta), tri_normal(c, tb));
        int lo = 0, hi = 0;
        for (int i = 1; i < m; i++) {
            if (d3_dot(pts[i].pos, dir) < d3_dot(pts[lo].pos, dir)) lo = i;
            if (d3_dot(pts[i].pos, dir) > d3_dot(pts[hi].pos, dir)) hi = i;
        }
        PEvent a = pts[lo], z = pts[hi];
        pts[0] = a;
        pts[1] = z;
        m = 2;
    }
    if (pts[0].key == pts[1].key) return;
    ev_point(b, pts[0]);
    ev_point(b, pts[1]);
    ev_seg(b, ta, pts[0].key, pts[1].key);
    ev_seg(b, tb, pts[0].key, pts[1].key);
}

// ---------------------------------------------------------------------------
// BVH of B's triangles
// ---------------------------------------------------------------------------

typedef struct BNode {
    d3 lo, hi;
    uint32_t first, count; // leaf: order[first .. first + count); inner: count 0, children first and first + 1
} BNode;

static void tri_box(const BoolCtx* c, uint32_t t, d3* lo, d3* hi) {
    const BTri* T = &c->tris[t];
    d3 a = c->P[T->v[0]], b = c->P[T->v[1]], d = c->P[T->v[2]];
    *lo = d3v(fmin(a.x, fmin(b.x, d.x)), fmin(a.y, fmin(b.y, d.y)), fmin(a.z, fmin(b.z, d.z)));
    *hi = d3v(fmax(a.x, fmax(b.x, d.x)), fmax(a.y, fmax(b.y, d.y)), fmax(a.z, fmax(b.z, d.z)));
}

// ---------------------------------------------------------------------------
// The pairs (threads)
// ---------------------------------------------------------------------------

typedef struct PairJob {
    BoolCtx* c;
    EvBuf* bufs;
    uint32_t* right;     // right child of each inner node
    int chunks;
    bool coplanar;
    double eps;
} PairJob;

#define PAIR_CHUNK 2048

static void job_pairs(void* arg, int ci) {
    PairJob* j = arg;
    BoolCtx* c = j->c;
    EvBuf* b = &j->bufs[ci];
    uint32_t a0 = (uint32_t)ci * PAIR_CHUNK, a1 = a0 + PAIR_CHUNK < c->ntri_a ? a0 + PAIR_CHUNK : c->ntri_a;
    uint32_t stack[128];
    for (uint32_t ta = a0; ta < a1; ta++) {
        d3 lo = d3_sub(c->tlo[ta], d3v(j->eps, j->eps, j->eps)), hi = d3_add(c->thi[ta], d3v(j->eps, j->eps, j->eps));
        int sp = 0;
        if (!c->nnodes) continue;
        stack[sp++] = 0;
        while (sp) {
            const BNode* n = &c->nodes[stack[--sp]];
            if (n->lo.x > hi.x || n->hi.x < lo.x || n->lo.y > hi.y || n->hi.y < lo.y || n->lo.z > hi.z || n->hi.z < lo.z) continue;
            if (n->count) {
                for (uint32_t i = n->first; i < n->first + n->count; i++) {
                    uint32_t tb = c->order[i];
                    if (c->tlo[tb].x > hi.x || c->thi[tb].x < lo.x || c->tlo[tb].y > hi.y || c->thi[tb].y < lo.y ||
                        c->tlo[tb].z > hi.z || c->thi[tb].z < lo.z)
                        continue;
                    tri_pair(c, b, ta, tb, j->coplanar);
                }
            } else if (sp + 2 < 128) {
                stack[sp++] = n->first;
                stack[sp++] = j->right[n - c->nodes];
            }
        }
    }
}

// ---------------------------------------------------------------------------
// Triangulating a cut triangle (2D, constrained)
// ---------------------------------------------------------------------------

typedef struct CdtTri {
    uint32_t v[3];   // local point indices
} CdtTri;

typedef struct Cdt {
    const double (*xy)[2]; // local points
    uint32_t np;
    CdtTri* t;
    uint32_t nt, ct;
    uint64_t* cons;  // constrained local pairs (sorted keys)
    uint32_t ncons, ccons;
    bool failed;
} Cdt;

static double cdt_orient(const Cdt* d, uint32_t a, uint32_t b, uint32_t c) {
    return orient2d(d->xy[a][0], d->xy[a][1], d->xy[b][0], d->xy[b][1], d->xy[c][0], d->xy[c][1]);
}

static void cdt_add(Cdt* d, uint32_t a, uint32_t b, uint32_t c) {
    d->t = grow_buf(d->t, &d->ct, d->nt + 1, sizeof *d->t, &d->failed);
    if (d->nt < d->ct) d->t[d->nt++] = (CdtTri){ { a, b, c } };
}

static void cdt_constrain(Cdt* d, uint32_t a, uint32_t b) {
    d->cons = grow_buf(d->cons, &d->ccons, d->ncons + 1, sizeof *d->cons, &d->failed);
    if (d->ncons < d->ccons) d->cons[d->ncons++] = pair_key(a, b);
}

static bool cdt_is_constrained(const Cdt* d, uint32_t a, uint32_t b) {
    uint64_t k = pair_key(a, b);
    for (uint32_t i = 0; i < d->ncons; i++)
        if (d->cons[i] == k) return true;
    return false;
}

// Ear clipping of a simple polygon (local indices, counter-clockwise) into the triangulation
static void cdt_fill_polygon(Cdt* d, uint32_t* poly, uint32_t n) {
    uint32_t guard = 0;
    while (n > 3 && guard++ < 4 * n * n + 16) {
        bool clipped = false;
        for (uint32_t i = 0; i < n && !clipped; i++) {
            uint32_t a = poly[(i + n - 1) % n], b = poly[i], c = poly[(i + 1) % n];
            if (cdt_orient(d, a, b, c) <= 0) continue;
            bool ear = true;
            for (uint32_t k = 0; k < n && ear; k++) {
                uint32_t q = poly[k];
                if (q == a || q == b || q == c) continue;
                if (cdt_orient(d, a, b, q) >= 0 && cdt_orient(d, b, c, q) >= 0 && cdt_orient(d, c, a, q) >= 0) ear = false;
            }
            if (!ear) continue;
            cdt_add(d, a, b, c);
            memmove(&poly[i], &poly[i + 1], sizeof *poly * (n - i - 1));
            n--;
            clipped = true;
        }
        if (!clipped) { // numerically flat polygon: take the best corner
            uint32_t best = 0;
            double bo = -DBL_MAX;
            for (uint32_t i = 0; i < n; i++) {
                double o = cdt_orient(d, poly[(i + n - 1) % n], poly[i], poly[(i + 1) % n]);
                if (o > bo) bo = o, best = i;
            }
            cdt_add(d, poly[(best + n - 1) % n], poly[best], poly[(best + 1) % n]);
            memmove(&poly[best], &poly[best + 1], sizeof *poly * (n - best - 1));
            n--;
        }
    }
    if (n == 3) cdt_add(d, poly[0], poly[1], poly[2]);
}

// Splits the triangles that have edge (a, b) at point p (p on that edge)
static void cdt_split_edge(Cdt* d, uint32_t a, uint32_t b, uint32_t p) {
    uint32_t nt = d->nt;
    for (uint32_t i = 0; i < nt; i++) {
        CdtTri* t = &d->t[i];
        for (int k = 0; k < 3; k++) {
            uint32_t u = t->v[k], v = t->v[(k + 1) % 3], w = t->v[(k + 2) % 3];
            if (!((u == a && v == b) || (u == b && v == a))) continue;
            t->v[0] = u, t->v[1] = p, t->v[2] = w;
            cdt_add(d, p, v, w);
            t = &d->t[i];
            break;
        }
    }
    if (cdt_is_constrained(d, a, b)) {
        cdt_constrain(d, a, p);
        cdt_constrain(d, p, b);
    }
}

static void cdt_insert_point(Cdt* d, uint32_t p) {
    for (uint32_t i = 0; i < d->nt; i++) {
        CdtTri t = d->t[i];
        double o0 = cdt_orient(d, t.v[0], t.v[1], p), o1 = cdt_orient(d, t.v[1], t.v[2], p), o2 = cdt_orient(d, t.v[2], t.v[0], p);
        if (o0 < 0 || o1 < 0 || o2 < 0) continue;
        if (o0 == 0) {
            cdt_split_edge(d, t.v[0], t.v[1], p);
            return;
        }
        if (o1 == 0) {
            cdt_split_edge(d, t.v[1], t.v[2], p);
            return;
        }
        if (o2 == 0) {
            cdt_split_edge(d, t.v[2], t.v[0], p);
            return;
        }
        d->t[i].v[2] = p;
        cdt_add(d, t.v[1], t.v[2], p);
        cdt_add(d, t.v[2], t.v[0], p);
        return;
    }
    // Rounding put it just outside every triangle: into the closest one (by the worst orientation)
    uint32_t best = UINT32_MAX;
    double bv = -DBL_MAX;
    for (uint32_t i = 0; i < d->nt; i++) {
        CdtTri t = d->t[i];
        double o = fmin(cdt_orient(d, t.v[0], t.v[1], p), fmin(cdt_orient(d, t.v[1], t.v[2], p), cdt_orient(d, t.v[2], t.v[0], p)));
        if (o > bv) bv = o, best = i;
    }
    if (best == UINT32_MAX) return;
    CdtTri t = d->t[best];
    d->t[best].v[2] = p;
    cdt_add(d, t.v[1], t.v[2], p);
    cdt_add(d, t.v[2], t.v[0], p);
}

static bool cdt_has_edge(const Cdt* d, uint32_t a, uint32_t b) {
    for (uint32_t i = 0; i < d->nt; i++)
        for (int k = 0; k < 3; k++) {
            uint32_t u = d->t[i].v[k], v = d->t[i].v[(k + 1) % 3];
            if ((u == a && v == b) || (u == b && v == a)) return true;
        }
    return false;
}

// Do segments (a, b) and (c, e) cross in their interiors?
static bool cdt_cross(const Cdt* d, uint32_t a, uint32_t b, uint32_t c, uint32_t e) {
    if (a == c || a == e || b == c || b == e) return false;
    double o1 = cdt_orient(d, a, b, c), o2 = cdt_orient(d, a, b, e), o3 = cdt_orient(d, c, e, a), o4 = cdt_orient(d, c, e, b);
    return ((o1 > 0 && o2 < 0) || (o1 < 0 && o2 > 0)) && ((o3 > 0 && o4 < 0) || (o3 < 0 && o4 > 0));
}

static void cdt_insert_segment(Cdt* d, uint32_t a, uint32_t b, int depth) {
    if (a == b || depth > 32) return;
    if (cdt_has_edge(d, a, b)) {
        cdt_constrain(d, a, b);
        return;
    }
    // A point exactly on the segment splits it
    for (uint32_t i = 0; i < d->nt; i++)
        for (int k = 0; k < 3; k++) {
            uint32_t r = d->t[i].v[k];
            if (r == a || r == b || cdt_orient(d, a, b, r) != 0) continue;
            double dx = d->xy[b][0] - d->xy[a][0], dy = d->xy[b][1] - d->xy[a][1];
            double t = ((d->xy[r][0] - d->xy[a][0]) * dx + (d->xy[r][1] - d->xy[a][1]) * dy) / (dx * dx + dy * dy);
            if (t <= 0 || t >= 1) continue;
            cdt_insert_segment(d, a, r, depth + 1);
            cdt_insert_segment(d, r, b, depth + 1);
            return;
        }
    // The triangles the segment crosses: removed, the two sides filled again
    uint8_t* hit = calloc(d->nt ? d->nt : 1, 1);
    if (!hit) {
        d->failed = true;
        return;
    }
    uint32_t nh = 0;
    for (uint32_t i = 0; i < d->nt; i++) {
        CdtTri t = d->t[i];
        bool h = false;
        for (int k = 0; k < 3 && !h; k++) h = cdt_cross(d, a, b, t.v[k], t.v[(k + 1) % 3]);
        if (h) hit[i] = 1, nh++;
    }
    // a triangle with a or b as corner whose opposite edge is crossed is in; check the corners' triangles too
    if (!nh) {
        free(hit);
        return;
    }
    // boundary of the union: directed edges without their twin
    uint32_t ne = 0;
    uint32_t (*be)[2] = malloc(sizeof *be * 3 * nh);
    if (!be) {
        free(hit);
        d->failed = true;
        return;
    }
    for (uint32_t i = 0; i < d->nt; i++) {
        if (!hit[i]) continue;
        for (int k = 0; k < 3; k++) {
            uint32_t u = d->t[i].v[k], v = d->t[i].v[(k + 1) % 3];
            bool twin = false;
            for (uint32_t j = 0; j < d->nt && !twin; j++) {
                if (!hit[j] || j == i) continue;
                for (int m = 0; m < 3 && !twin; m++) twin = d->t[j].v[m] == v && d->t[j].v[(m + 1) % 3] == u;
            }
            if (!twin) be[ne][0] = u, be[ne][1] = v, ne++;
        }
    }
    // chain from a
    uint32_t* loop = malloc(sizeof *loop * (ne + 1));
    uint32_t nloop = 0;
    if (loop && ne) {
        uint32_t start = be[0][0];
        for (uint32_t i = 0; i < ne; i++)
            if (be[i][0] == a) start = a;
        uint32_t cur = start;
        for (uint32_t guard = 0; guard <= ne; guard++) {
            loop[nloop++] = cur;
            uint32_t nx = UINT32_MAX;
            for (uint32_t i = 0; i < ne; i++)
                if (be[i][0] == cur) nx = be[i][1];
            if (nx == UINT32_MAX || nx == start) break;
            cur = nx;
        }
    }
    int ia = -1, ib = -1;
    for (uint32_t i = 0; i < nloop; i++) {
        if (loop[i] == a) ia = (int)i;
        if (loop[i] == b) ib = (int)i;
    }
    if (ia < 0 || ib < 0 || nloop != ne) { // not a simple cavity (a crossed constraint, a hole): leave it
        free(loop);
        free(be);
        free(hit);
        return;
    }
    // remove the hit triangles
    uint32_t w = 0;
    for (uint32_t i = 0; i < d->nt; i++)
        if (!hit[i]) d->t[w++] = d->t[i];
    d->nt = w;
    // left: a .. b along the loop, right: b .. a
    uint32_t* side = malloc(sizeof *side * (nloop + 1));
    if (side) {
        uint32_t n = 0;
        for (int i = ia;; i = (i + 1) % (int)nloop) {
            side[n++] = loop[i];
            if (i == ib) break;
        }
        cdt_fill_polygon(d, side, n);
        n = 0;
        for (int i = ib;; i = (i + 1) % (int)nloop) {
            side[n++] = loop[i];
            if (i == ia) break;
        }
        cdt_fill_polygon(d, side, n);
    }
    cdt_constrain(d, a, b);
    free(side);
    free(loop);
    free(be);
    free(hit);
}

// ---------------------------------------------------------------------------
// The whole operation
// ---------------------------------------------------------------------------

typedef struct TriWork { // per triangle: what cuts it
    uint32_t seg_first, seg_count;   // into the sorted segments
    bool cut;
} TriWork;

typedef struct Piece {   // an output triangle
    uint32_t v[3];       // point ids
    uint32_t tri;        // the input triangle it came from
} Piece;

typedef struct EdgePt {
    uint32_t edge;
    double t;
    uint32_t pt;
} EdgePt;

static int cmp_edgept(const void* a, const void* b) {
    const EdgePt* x = a;
    const EdgePt* y = b;
    if (x->edge != y->edge) return x->edge < y->edge ? -1 : 1;
    if (x->t != y->t) return x->t < y->t ? -1 : 1;
    return (x->pt > y->pt) - (x->pt < y->pt);
}

static int cmp_seg(const void* a, const void* b) {
    const SEvent* x = a;
    const SEvent* y = b;
    return (x->tri > y->tri) - (x->tri < y->tri);
}

typedef struct CutJob {
    BoolCtx* c;
    d3* pts;            // every point by id (input vertices first)
    EMap* key2pt;
    EdgePt* eps;        // sorted by edge then t
    uint32_t* ep_first; // [ne + 1]
    SEvent* segs;       // sorted by tri
    TriWork* tw;
    uint32_t* cut_list;
    uint32_t ncut;
    Piece** out;        // per cut triangle: its pieces
    uint32_t* out_n;
    uint64_t** out_cons; // per cut triangle: its constrained edges as point pairs
    uint32_t* out_ncons;
    uint32_t* inner_first; // points inside each triangle: [ntri + 1] into inner
    uint32_t* inner;
} CutJob;

static void cut_one(CutJob* j, uint32_t ci) {
    BoolCtx* c = j->c;
    uint32_t t = j->cut_list[ci];
    const BTri* T = &c->tris[t];
    // local points: corners, edge points in order, inner points, segment endpoints
    uint32_t cap = 16, np = 0;
    uint32_t* ids = malloc(sizeof *ids * cap);
    uint32_t* poly = malloc(sizeof *poly * cap);
    uint32_t npoly = 0;
    if (!ids || !poly) goto fail;
#define ADD_LOCAL(pid, out_local)                                                   \
    do {                                                                            \
        uint32_t _f = UINT32_MAX;                                                   \
        for (uint32_t _i = 0; _i < np; _i++)                                        \
            if (ids[_i] == (pid)) _f = _i;                                          \
        if (_f == UINT32_MAX) {                                                     \
            if (np + 1 > cap) {                                                     \
                cap *= 2;                                                           \
                uint32_t* _n = realloc(ids, sizeof *ids * cap);                     \
                uint32_t* _p = realloc(poly, sizeof *poly * cap);                   \
                if (!_n || !_p) {                                                   \
                    if (_n) ids = _n;                                               \
                    if (_p) poly = _p;                                              \
                    goto fail;                                                      \
                }                                                                   \
                ids = _n;                                                           \
                poly = _p;                                                          \
            }                                                                       \
            ids[np] = (pid);                                                        \
            _f = np++;                                                              \
        }                                                                           \
        (out_local) = _f;                                                           \
    } while (0)
    for (int k = 0; k < 3; k++) {
        uint32_t lv;
        ADD_LOCAL(T->v[k], lv);
        poly[npoly++] = lv;
        uint32_t e = T->e[k];
        bool fwd = c->edges[e][0] == T->v[k];
        uint32_t f0 = j->ep_first[e], f1 = j->ep_first[e + 1];
        for (uint32_t i = 0; i < f1 - f0; i++) {
            uint32_t pid = j->eps[fwd ? f0 + i : f1 - 1 - i].pt;
            if (pid == T->v[0] || pid == T->v[1] || pid == T->v[2]) continue;
            uint32_t lp;
            ADD_LOCAL(pid, lp);
            if (npoly + 1 > cap) {
                cap *= 2;
                uint32_t* _n = realloc(ids, sizeof *ids * cap);
                uint32_t* _p = realloc(poly, sizeof *poly * cap);
                if (!_n || !_p) {
                    if (_n) ids = _n;
                    if (_p) poly = _p;
                    goto fail;
                }
                ids = _n;
                poly = _p;
            }
            if (!npoly || poly[npoly - 1] != lp) poly[npoly++] = lp;
        }
    }
    uint32_t nb = np;
    for (uint32_t i = j->inner_first[t]; i < j->inner_first[t + 1]; i++) {
        uint32_t lp;
        ADD_LOCAL(j->inner[i], lp);
        (void)lp;
    }
    const SEvent* sg = &j->segs[j->tw[t].seg_first];
    uint32_t ns = j->tw[t].seg_count;
    for (uint32_t i = 0; i < ns; i++) {
        uint32_t lp;
        ADD_LOCAL(em_get(j->key2pt, sg[i].p), lp);
        ADD_LOCAL(em_get(j->key2pt, sg[i].q), lp);
        (void)lp;
    }
#undef ADD_LOCAL
    {
        double (*xy)[2] = malloc(sizeof *xy * np);
        if (!xy) goto fail;
        for (uint32_t i = 0; i < np; i++) proj(c, T, j->pts[ids[i]], &xy[i][0], &xy[i][1]);
        Cdt d = { (const double(*)[2])xy, np, NULL, 0, 0, NULL, 0, 0, false };
        // The polygon may wind clockwise in the projection only through a degenerate triangle: then reverse it
        double area = 0;
        for (uint32_t i = 0; i < npoly; i++) {
            uint32_t a = poly[i], b = poly[(i + 1) % npoly];
            area += xy[a][0] * xy[b][1] - xy[b][0] * xy[a][1];
        }
        if (area < 0)
            for (uint32_t i = 0; i < npoly / 2; i++) {
                uint32_t tmp = poly[i];
                poly[i] = poly[npoly - 1 - i];
                poly[npoly - 1 - i] = tmp;
            }
        cdt_fill_polygon(&d, poly, npoly);
        for (uint32_t i = nb; i < np; i++) {
            bool in_tri = false;
            for (uint32_t k = 0; k < d.nt && !in_tri; k++)
                for (int m = 0; m < 3; m++) in_tri |= d.t[k].v[m] == i;
            if (!in_tri) cdt_insert_point(&d, i);
        }
        for (uint32_t i = 0; i < ns; i++) {
            uint32_t pa = em_get(j->key2pt, sg[i].p), pb = em_get(j->key2pt, sg[i].q), la = 0, lb = 0;
            for (uint32_t k = 0; k < np; k++) {
                if (ids[k] == pa) la = k;
                if (ids[k] == pb) lb = k;
            }
            cdt_insert_segment(&d, la, lb, 0);
        }
        Piece* out = malloc(sizeof *out * (d.nt ? d.nt : 1));
        uint64_t* cons = malloc(sizeof *cons * (d.ncons ? d.ncons : 1));
        if (out && cons && !d.failed) {
            for (uint32_t k = 0; k < d.nt; k++) {
                out[k].tri = t;
                for (int m = 0; m < 3; m++) out[k].v[m] = ids[d.t[k].v[m]];
            }
            for (uint32_t k = 0; k < d.ncons; k++) {
                uint32_t a = (uint32_t)(d.cons[k] >> 32), b = (uint32_t)d.cons[k];
                cons[k] = pair_key(ids[a], ids[b]);
            }
            j->out[ci] = out;
            j->out_n[ci] = d.nt;
            j->out_cons[ci] = cons;
            j->out_ncons[ci] = d.ncons;
        } else {
            free(out);
            free(cons);
        }
        free(d.t);
        free(d.cons);
        free(xy);
    }
fail:
    free(ids);
    free(poly);
}

static void job_cut(void* arg, int k) {
    CutJob* j = arg;
    uint32_t a = (uint32_t)k * 64, b = a + 64 < j->ncut ? a + 64 : j->ncut;
    for (uint32_t i = a; i < b; i++) cut_one(j, i);
}

// Winding number of point p against mesh `mesh` (its triangles), by rays; true when inside.
typedef struct RayCtx {
    const BoolCtx* c;
    const BNode* nodes;
    const uint32_t* order;
    const uint32_t* right;
    uint32_t nnodes;
    uint32_t first_tri, ntris; // the mesh's triangles (A: [0, ntri_a); B: through the BVH)
} RayCtx;

static int ray_winding(const RayCtx* r, d3 o, d3 dir, bool* ambiguous) {
    const BoolCtx* c = r->c;
    int w = 0;
    uint32_t stack[128];
    int sp = 0;
    d3 inv = d3v(1.0 / dir.x, 1.0 / dir.y, 1.0 / dir.z);
    if (r->nnodes) stack[sp++] = 0;
    uint32_t brute = r->nnodes ? 0 : r->ntris;
    for (uint32_t i = 0; i < brute; i++) {
        uint32_t t = r->first_tri + i;
        const BTri* T = &c->tris[t];
        d3 a = c->P[T->v[0]], b = c->P[T->v[1]], cc = c->P[T->v[2]];
        d3 e1 = d3_sub(b, a), e2 = d3_sub(cc, a), pv = d3_cross(dir, e2);
        double det = d3_dot(e1, pv);
        if (fabs(det) < 1e-300) continue;
        double id = 1.0 / det;
        d3 tv = d3_sub(o, a);
        double u = d3_dot(tv, pv) * id;
        if (u < -1e-12 || u > 1 + 1e-12) continue;
        d3 qv = d3_cross(tv, e1);
        double v = d3_dot(dir, qv) * id;
        if (v < -1e-12 || u + v > 1 + 1e-12) continue;
        double tt = d3_dot(e2, qv) * id;
        if (tt <= 0) continue;
        if (u < 1e-9 || v < 1e-9 || u + v > 1 - 1e-9 || fabs(tt) < 1e-12) *ambiguous = true;
        w += det > 0 ? 1 : -1;
    }
    while (sp) {
        uint32_t ni = stack[--sp];
        const BNode* n = &r->nodes[ni];
        // slab test
        double t0 = 0, t1 = DBL_MAX;
        for (int a = 0; a < 3; a++) {
            double oa = d3_get(o, a), ia = d3_get(inv, a);
            double lo = (d3_get(n->lo, a) - oa) * ia, hi = (d3_get(n->hi, a) - oa) * ia;
            if (lo > hi) {
                double tmp = lo;
                lo = hi;
                hi = tmp;
            }
            if (lo > t0) t0 = lo;
            if (hi < t1) t1 = hi;
        }
        if (t0 > t1 * (1 + 1e-12) + 1e-12) continue;
        if (n->count) {
            for (uint32_t i = n->first; i < n->first + n->count; i++) {
                uint32_t t = r->order[i];
                const BTri* T = &c->tris[t];
                d3 a = c->P[T->v[0]], b = c->P[T->v[1]], cc = c->P[T->v[2]];
                d3 e1 = d3_sub(b, a), e2 = d3_sub(cc, a), pv = d3_cross(dir, e2);
                double det = d3_dot(e1, pv);
                if (fabs(det) < 1e-300) continue;
                double id = 1.0 / det;
                d3 tv = d3_sub(o, a);
                double u = d3_dot(tv, pv) * id;
                if (u < -1e-12 || u > 1 + 1e-12) continue;
                d3 qv = d3_cross(tv, e1);
                double v = d3_dot(dir, qv) * id;
                if (v < -1e-12 || u + v > 1 + 1e-12) continue;
                double tt = d3_dot(e2, qv) * id;
                if (tt <= 0) continue;
                if (u < 1e-9 || v < 1e-9 || u + v > 1 - 1e-9 || fabs(tt) < 1e-12) *ambiguous = true;
                w += det > 0 ? 1 : -1;
            }
        } else if (sp + 2 < 128) {
            stack[sp++] = n->first;
            stack[sp++] = r->right[ni];
        }
    }
    return w;
}

static bool point_inside(const RayCtx* r, d3 p, uint32_t seed) {
    static const double dirs[7][3] = { { 0.5773, 0.5774, 0.5775 }, { -0.31, 0.83, 0.47 }, { 0.71, -0.21, -0.67 },
                                       { -0.43, -0.61, 0.66 }, { 0.12, 0.35, -0.93 }, { -0.88, 0.17, -0.44 },
                                       { 0.29, -0.95, 0.11 } };
    int votes = 0, total = 0;
    for (int k = 0; k < 7 && total < 3; k++) {
        const double* d = dirs[(k + seed) % 7];
        bool amb = false;
        int w = ray_winding(r, p, d3v(d[0], d[1], d[2]), &amb);
        if (amb) continue;
        votes += w != 0;
        total++;
    }
    if (!total) { // every ray grazed an edge: take the first
        bool amb = false;
        return ray_winding(r, p, d3v(dirs[0][0], dirs[0][1], dirs[0][2]), &amb) != 0;
    }
    return votes * 2 > total;
}

typedef struct UF {
    uint32_t* p;
} UF;
static uint32_t uf_find(uint32_t* p, uint32_t x) {
    while (p[x] != x) {
        p[x] = p[p[x]];
        x = p[x];
    }
    return x;
}

enum { CL_OUT = 0, CL_IN = 1, CL_ON_SAME = 2, CL_ON_OPP = 3 };

static bool keep_piece(int mesh, int cls, int op) {
    if (op == BOOL_DIFFERENCE) {
        if (mesh == 0) return cls == CL_OUT || cls == CL_ON_OPP;
        return cls == CL_IN;
    }
    if (op == BOOL_UNION) {
        if (mesh == 0) return cls == CL_OUT || cls == CL_ON_SAME;
        return cls == CL_OUT;
    }
    if (mesh == 0) return cls == CL_IN || cls == CL_ON_SAME;
    return cls == CL_IN;
}

// The kept pieces of one original face merged into simple polygons (greedy: a triangle joins when it shares a run of
// the boundary and doesn't close a hole); each polygon as a list of point ids, separated by UINT32_MAX.
static uint32_t merge_face(const Piece* pc, const uint32_t* ids, uint32_t n, uint32_t* out, uint32_t cap) {
    uint8_t* used = calloc(n ? n : 1, 1);
    uint32_t* ring = malloc(sizeof *ring * (n + 3));
    uint32_t w = 0;
    if (!used || !ring) {
        free(used);
        free(ring);
        return 0;
    }
    for (uint32_t seed = 0; seed < n; seed++) {
        if (used[seed]) continue;
        used[seed] = 1;
        const Piece* s = &pc[ids[seed]];
        uint32_t rn = 3;
        ring[0] = s->v[0], ring[1] = s->v[1], ring[2] = s->v[2];
        bool grew = true;
        while (grew) {
            grew = false;
            for (uint32_t i = 0; i < n; i++) {
                if (used[i]) continue;
                const Piece* t = &pc[ids[i]];
                // an edge of the ring (a -> b) that the triangle has reversed (b -> a)
                for (uint32_t r = 0; r < rn && !used[i]; r++) {
                    uint32_t a = ring[r], b = ring[(r + 1) % rn];
                    for (int k = 0; k < 3; k++) {
                        if (t->v[k] != b || t->v[(k + 1) % 3] != a) continue;
                        uint32_t c3 = t->v[(k + 2) % 3];
                        // c3 already on the ring: it joins only if it is the neighbor of a or b (no hole)
                        int at = -1;
                        for (uint32_t q = 0; q < rn; q++)
                            if (ring[q] == c3) at = (int)q;
                        if (at < 0) {
                            memmove(&ring[r + 2], &ring[r + 1], sizeof *ring * (rn - r - 1));
                            ring[r + 1] = c3;
                            rn++;
                        } else if ((uint32_t)at == (r + 2) % rn) { // a b c3: b leaves
                            memmove(&ring[(r + 1) % rn], &ring[(r + 1) % rn + 1], sizeof *ring * (rn - (r + 1) % rn - 1));
                            rn--;
                        } else if ((uint32_t)at == (r + rn - 1) % rn) { // c3 a b: a leaves
                            memmove(&ring[r], &ring[r + 1], sizeof *ring * (rn - r - 1));
                            rn--;
                        } else {
                            break; // would enclose a hole
                        }
                        used[i] = 1;
                        grew = true;
                        break;
                    }
                }
            }
        }
        if (w + rn + 1 > cap) break;
        memcpy(out + w, ring, sizeof *ring * rn);
        w += rn;
        out[w++] = UINT32_MAX;
    }
    free(used);
    free(ring);
    return w;
}

// A piece's center over one of its triangle's coplanar partners: on the other mesh's surface, with the same or the
// opposite normal; -1 when it is off them.
static int coplanar_class(const BoolCtx* c, const uint32_t* first, const uint32_t* list, const bool* same, uint32_t t, d3 p) {
    for (uint32_t i = first[t]; i < first[t + 1]; i++) {
        int ek, vk;
        if (in_tri2d(c, &c->tris[list[i]], p, &ek, &vk) == 1) return same[i] ? CL_ON_SAME : CL_ON_OPP;
    }
    return -1;
}

// Segments (p, q) and (r, s) cross or touch in 2D (shared endpoints excepted)
static bool seg2_hits(const double* p, const double* q, const double* r, const double* s) {
    double o1 = orient2d(p[0], p[1], q[0], q[1], r[0], r[1]), o2 = orient2d(p[0], p[1], q[0], q[1], s[0], s[1]);
    double o3 = orient2d(r[0], r[1], s[0], s[1], p[0], p[1]), o4 = orient2d(r[0], r[1], s[0], s[1], q[0], q[1]);
    return ((o1 > 0 && o2 < 0) || (o1 < 0 && o2 > 0)) && ((o3 > 0 && o4 < 0) || (o3 < 0 && o4 > 0));
}

// The kept pieces of one original face as polygons (point ids, each polygon ended by UINT32_MAX): the boundary loops of
// the region, without the points only the triangulation made (straight between their neighbors); a region with holes
// is bridged into one outline, triangulated and merged back into hole-free polygons (two for one hole, as Blender).
static uint32_t face_polygons(const Piece* pc, const uint32_t* ids, uint32_t n, const uint32_t* alias,
                              const uint8_t* removable, const uint8_t* avoid, const d3* pts, uint32_t* out,
                              uint32_t cap) {
    uint32_t ne = 0;
    uint32_t (*he)[2] = malloc(sizeof *he * 3 * (size_t)n);
    uint8_t* gone = calloc(3 * (size_t)n, 1);
    if (!he || !gone) {
        free(he);
        free(gone);
        return 0;
    }
    for (uint32_t i = 0; i < n; i++)
        for (int k = 0; k < 3; k++) {
            he[ne][0] = alias[pc[ids[i]].v[k]];
            he[ne][1] = alias[pc[ids[i]].v[(k + 1) % 3]];
            if (he[ne][0] != he[ne][1]) ne++;
        }
    // twins cancel (an edge inside the region); by hash
    EMap m;
    if (!em_init(&m, ne + 1)) {
        free(he);
        free(gone);
        return 0;
    }
    for (uint32_t i = 0; i < ne; i++) {
        uint64_t key = (uint64_t)he[i][0] << 32 | he[i][1];
        uint32_t id = i;
        em_get_or_put(&m, key, &id);
    }
    for (uint32_t i = 0; i < ne; i++) {
        uint32_t t = em_get(&m, (uint64_t)he[i][1] << 32 | he[i][0]);
        if (t != UINT32_MAX) gone[i] = 1;
    }
    em_free(&m);
    // Loops: follow the remaining half-edges (start vertex -> list)
    uint32_t nb = 0;
    for (uint32_t i = 0; i < ne; i++) nb += !gone[i];
    uint32_t* loopv = malloc(sizeof *loopv * (nb + 1));
    uint32_t* loop_start = malloc(sizeof *loop_start * (nb + 2));
    uint8_t* taken = calloc(ne + 1, 1);
    uint32_t nl = 0, nlv = 0;
    if (!loopv || !loop_start || !taken) goto fail;
    for (uint32_t s0 = 0; s0 < ne; s0++) {
        if (gone[s0] || taken[s0]) continue;
        loop_start[nl] = nlv;
        uint32_t cur = s0;
        for (uint32_t guard = 0; guard <= nb; guard++) {
            taken[cur] = 1;
            loopv[nlv++] = he[cur][0];
            uint32_t to = he[cur][1], next = UINT32_MAX;
            for (uint32_t j = 0; j < ne && next == UINT32_MAX; j++)
                if (!gone[j] && !taken[j] && he[j][0] == to) next = j;
            if (next == UINT32_MAX) break;
            cur = next;
        }
        nl++;
    }
    loop_start[nl] = nlv;
    // Project on the face's plane
    d3 nrm = d3v(0, 0, 0);
    for (uint32_t i = 0; i < n; i++) {
        const Piece* p = &pc[ids[i]];
        nrm = d3_add(nrm, d3_cross(d3_sub(pts[p->v[1]], pts[p->v[0]]), d3_sub(pts[p->v[2]], pts[p->v[0]])));
    }
    int ax = fabs(nrm.x) > fabs(nrm.y) ? (fabs(nrm.x) > fabs(nrm.z) ? 0 : 2) : (fabs(nrm.y) > fabs(nrm.z) ? 1 : 2);
    bool flip2 = d3_get(nrm, ax) < 0;
    int i0 = (ax + 1) % 3, i1 = (ax + 2) % 3;
#define PX(v) (d3_get(pts[v], i0))
#define PY(v) (flip2 ? -d3_get(pts[v], i1) : d3_get(pts[v], i1))
    // Dissolve the straight triangulation-only points of every loop
    uint32_t w = 0;
    uint32_t* clean = malloc(sizeof *clean * (nlv + 1));
    uint32_t* cstart = malloc(sizeof *cstart * (nl + 2));
    double* area = malloc(sizeof *area * (nl + 1));
    if (!clean || !cstart || !area) {
        free(clean);
        free(cstart);
        free(area);
        goto fail;
    }
    uint32_t nc = 0, ncl = 0;
    for (uint32_t L = 0; L < nl; L++) {
        uint32_t s = loop_start[L], k = loop_start[L + 1] - s;
        uint32_t* v = &loopv[s];
        for (bool again = true; again && k > 3;) {
            again = false;
            for (uint32_t a = 0; a < k && k > 3; a++) {
                if (!removable || !removable[v[a]]) continue;
                d3 pa = pts[v[(a + k - 1) % k]], pb = pts[v[a]], pn = pts[v[(a + 1) % k]];
                d3 u = d3_sub(pb, pa), u2 = d3_sub(pn, pb), cr = d3_cross(u, u2);
                if (d3_dot(cr, cr) > 1e-10 * d3_dot(u, u) * d3_dot(u2, u2) || d3_dot(u, u2) <= 0) continue;
                memmove(&v[a], &v[a + 1], sizeof *v * (k - a - 1));
                k--;
                a--;
                again = true;
            }
        }
        if (k < 3) continue;
        cstart[ncl] = nc;
        double ar = 0;
        for (uint32_t a = 0; a < k; a++) {
            clean[nc + a] = v[a];
            uint32_t b = v[(a + 1) % k];
            ar += PX(v[a]) * PY(b) - PX(b) * PY(v[a]);
        }
        area[ncl] = ar;
        nc += k;
        ncl++;
    }
    cstart[ncl] = nc;
    int nouter = 0;
    for (uint32_t L = 0; L < ncl; L++) nouter += area[L] > 0;
    if (getenv("TLENDER_BOOL_DEBUG")) {
        printf("face: %u pieces, %u loops (n %.2f %.2f %.2f):", n, ncl, nrm.x, nrm.y, nrm.z);
        for (uint32_t L = 0; L < ncl; L++) printf(" %u/%.3f", cstart[L + 1] - cstart[L], area[L]);
        printf("\n");
    }
    if (ncl == nouter) { // no holes: each loop is a polygon
        for (uint32_t L = 0; L < ncl; L++) {
            uint32_t k = cstart[L + 1] - cstart[L];
            if (w + k + 1 > cap) break;
            memcpy(out + w, &clean[cstart[L]], sizeof *out * k);
            w += k;
            out[w++] = UINT32_MAX;
        }
    } else {
        // Each outer loop with the holes inside it: bridged into one outline (the hole's rightmost vertex to the
        // closest outline vertex it sees), ear clipped, merged back
        for (uint32_t L = 0; L < ncl; L++) {
            if (area[L] <= 0) continue;
            uint32_t ocap = nc * 2 + 8, on = cstart[L + 1] - cstart[L];
            uint32_t* outl = malloc(sizeof *outl * ocap);
            if (!outl) break;
            memcpy(outl, &clean[cstart[L]], sizeof *outl * on);
            for (uint32_t H = 0; H < ncl; H++) {
                if (area[H] > 0) continue;
                uint32_t hs = cstart[H], hk = cstart[H + 1] - hs;
                // inside this outline? (its first vertex, crossing count)
                double hx = PX(clean[hs]), hy = PY(clean[hs]);
                bool inside = false;
                for (uint32_t a = 0, b = on - 1; a < on; b = a++) {
                    double ay = PY(outl[a]), by = PY(outl[b]), axx = PX(outl[a]), bxx = PX(outl[b]);
                    if ((ay > hy) != (by > hy) && hx < (bxx - axx) * (hy - ay) / (by - ay) + axx) inside = !inside;
                }
                if (!inside) continue;
                // the hole's rightmost vertex, a real one (not a point only a triangulation diagonal made) if any
                uint32_t hm = UINT32_MAX;
                for (uint32_t a = 0; a < hk; a++) {
                    if (avoid && avoid[clean[hs + a]]) continue;
                    if (hm == UINT32_MAX || PX(clean[hs + a]) > PX(clean[hs + hm])) hm = a;
                }
                if (hm == UINT32_MAX) hm = 0;
                uint32_t hv = clean[hs + hm];
                double hp[2] = { PX(hv), PY(hv) };
                int best = -1;
                double bd = DBL_MAX;
                for (uint32_t a = 0; a < on; a++) {
                    double op[2] = { PX(outl[a]), PY(outl[a]) };
                    double d = (op[0] - hp[0]) * (op[0] - hp[0]) + (op[1] - hp[1]) * (op[1] - hp[1]);
                    if (d >= bd || (avoid && avoid[outl[a]])) continue;
                    bool blocked = false;
                    for (uint32_t b = 0; b < on && !blocked; b++) {
                        double e0[2] = { PX(outl[b]), PY(outl[b]) }, e1[2] = { PX(outl[(b + 1) % on]), PY(outl[(b + 1) % on]) };
                        blocked = seg2_hits(hp, op, e0, e1);
                    }
                    for (uint32_t b = 0; b < ncl && !blocked; b++) {
                        if (area[b] > 0) continue;
                        uint32_t bs = cstart[b], bk = cstart[b + 1] - bs;
                        for (uint32_t c = 0; c < bk && !blocked; c++) {
                            double e0[2] = { PX(clean[bs + c]), PY(clean[bs + c]) },
                                   e1[2] = { PX(clean[bs + (c + 1) % bk]), PY(clean[bs + (c + 1) % bk]) };
                            blocked = seg2_hits(hp, op, e0, e1);
                        }
                    }
                    if (!blocked) bd = d, best = (int)a;
                }
                if (best < 0 || on + hk + 2 > ocap) continue;
                // outline: .. O, H(hm), H(hm+1) ... H(hm-1), H(hm), O, ..
                uint32_t* tmp = malloc(sizeof *tmp * ocap);
                if (!tmp) continue;
                uint32_t tn = 0;
                for (uint32_t a = 0; a <= (uint32_t)best; a++) tmp[tn++] = outl[a];
                for (uint32_t a = 0; a <= hk; a++) tmp[tn++] = clean[hs + (hm + a) % hk];
                tmp[tn++] = outl[best];
                for (uint32_t a = (uint32_t)best + 1; a < on; a++) tmp[tn++] = outl[a];
                free(outl);
                outl = tmp;
                on = tn;
            }
            // ear clip the outline (2D, the bridged copies share points) and merge the triangles
            vec3* p3 = malloc(sizeof *p3 * on);
            uint32_t* tri = malloc(sizeof *tri * 3 * on);
            Piece* tp = malloc(sizeof *tp * on);
            uint32_t* tid = malloc(sizeof *tid * on);
            if (p3 && tri && tp && tid) {
                for (uint32_t a = 0; a < on; a++) p3[a] = v3((float)pts[outl[a]].x, (float)pts[outl[a]].y, (float)pts[outl[a]].z);
                uint32_t nt = mod_polyfill(p3, on, tri), ntp = 0;
                for (uint32_t t = 0; t < nt; t++) {
                    Piece* q = &tp[ntp];
                    for (int k = 0; k < 3; k++) q->v[k] = outl[tri[3 * t + k]];
                    if (q->v[0] == q->v[1] || q->v[1] == q->v[2] || q->v[2] == q->v[0]) continue;
                    q->tri = 0;
                    tid[ntp] = ntp;
                    ntp++;
                }
                w += merge_face(tp, tid, ntp, out + w, cap - w);
            }
            free(p3);
            free(tri);
            free(tp);
            free(tid);
            free(outl);
        }
    }
#undef PX
#undef PY
    free(clean);
    free(cstart);
    free(area);
    free(loopv);
    free(loop_start);
    free(taken);
    free(he);
    free(gone);
    return w;
fail:
    free(loopv);
    free(loop_start);
    free(taken);
    free(he);
    free(gone);
    return 0;
}

// Signed crossings of the segment p -> q with triangle (a, b, c); *amb when it passes too close to an edge
static int seg_tri(d3 p, d3 q, d3 a, d3 b, d3 cc, bool* amb) {
    d3 dir = d3_sub(q, p);
    d3 e1 = d3_sub(b, a), e2 = d3_sub(cc, a), pv = d3_cross(dir, e2);
    double det = d3_dot(e1, pv);
    if (fabs(det) < 1e-300) return 0;
    double id = 1.0 / det;
    d3 tv = d3_sub(p, a);
    double u = d3_dot(tv, pv) * id;
    if (u < -1e-12 || u > 1 + 1e-12) return 0;
    d3 qv = d3_cross(tv, e1);
    double v = d3_dot(dir, qv) * id;
    if (v < -1e-12 || u + v > 1 + 1e-12) return 0;
    double t = d3_dot(e2, qv) * id;
    if (t < -1e-12 || t > 1 + 1e-12) return 0;
    if (u < 1e-9 || v < 1e-9 || u + v > 1 - 1e-9 || t < 1e-9 || t > 1 - 1e-9) *amb = true;
    return det > 0 ? 1 : -1;
}

// Inside A for a point of B: inside(Q) and the parity of the crossings of p -> Q with A's near triangles (the segment
// stays in B's box, which only near faces reach); Q (inside B's box) was tested against the whole of A once.
typedef struct NearRef {
    d3 q[3];
    int8_t qin[3]; // -1: not tested yet (tested on first use)
    int nq;
    const Mesh* in;
    const uint8_t* near_face;
} NearRef;

static bool full_inside(const BoolCtx* c, const Mesh* in, const uint8_t* near_face, d3 p);

static bool b_point_inside(const BoolCtx* c, NearRef* nr, d3 p) {
    for (int k = 0; k < nr->nq; k++) {
        bool amb = false;
        int w = 0;
        for (uint32_t t = 0; t < c->ntri_a && !amb; t++) {
            const BTri* T = &c->tris[t];
            w += seg_tri(p, nr->q[k], c->P[T->v[0]], c->P[T->v[1]], c->P[T->v[2]], &amb);
        }
        if (amb) continue;
        if (nr->qin[k] < 0) nr->qin[k] = (int8_t)full_inside(c, nr->in, nr->near_face, nr->q[k]);
        return (nr->qin[k] != 0) != (w != 0);
    }
    if (nr->qin[0] < 0) nr->qin[0] = (int8_t)full_inside(c, nr->in, nr->near_face, nr->q[0]);
    return nr->qin[0] != 0;
}

// Q against the whole of A: the near triangles and the far faces (fans), rays in several directions
static bool full_inside(const BoolCtx* c, const Mesh* in, const uint8_t* near_face, d3 p) {
    static const double dirs[5][3] = { { 0.5773, 0.5774, 0.5775 }, { -0.31, 0.83, 0.47 }, { 0.71, -0.21, -0.67 },
                                       { -0.43, -0.61, 0.66 }, { 0.12, 0.35, -0.93 } };
    int votes = 0, total = 0;
    for (int k = 0; k < 5 && total < 1; k++) {
        d3 far = d3_add(p, d3_scale(d3v(dirs[k][0], dirs[k][1], dirs[k][2]), 1e7));
        bool amb = false;
        int w = 0;
        for (uint32_t t = 0; t < c->ntri_a && !amb; t++) {
            const BTri* T = &c->tris[t];
            w += seg_tri(p, far, c->P[T->v[0]], c->P[T->v[1]], c->P[T->v[2]], &amb);
        }
        for (uint32_t f = 0; f < in->face_count && !amb; f++) {
            if (near_face[f]) continue;
            uint32_t s = in->face_start[f], n = in->face_size[f];
            for (uint32_t i = 1; i + 1 < n; i++)
                w += seg_tri(p, far, c->P[in->loops[s]], c->P[in->loops[s + i]], c->P[in->loops[s + i + 1]], &amb);
        }
        if (amb) continue;
        votes += w != 0;
        total++;
    }
    return total ? votes * 2 > total : false;
}

// I27: per output face, where it comes from (grown as the faces are made)
typedef struct FaceSrc {
    uint8_t* a;
    uint32_t cap;
    bool failed;
} FaceSrc;

static void face_src_mark(FaceSrc* fs, uint32_t face, bool from_b) {
    if (face >= fs->cap) {
        uint32_t n = fs->cap ? fs->cap * 2 : 1024;
        while (n <= face) n *= 2;
        uint8_t* a = realloc(fs->a, n);
        if (!a) {
            fs->failed = true;
            return;
        }
        fs->a = a;
        fs->cap = n;
    }
    fs->a[face] = from_b ? 1 : 0;
}

bool mod_boolean(const Mesh* in, Mesh* out, const BooleanSettings* bs, const Mesh* operand, mat4 operand_frame,
                 bool keep_groups) {
    return mod_boolean_ex(in, out, bs, operand, operand_frame, keep_groups, NULL);
}

bool mod_boolean_ex(const Mesh* in, Mesh* out, const BooleanSettings* bs, const Mesh* operand, mat4 operand_frame,
                    bool keep_groups, uint8_t** face_from_b) {
    if (face_from_b) *face_from_b = NULL;
    FaceSrc fsrc = { 0 };
    if (!in->face_count && bs->op != BOOL_UNION) return false;
    if (!operand || !operand->face_count) return false;
    g_exact = bs->solver == BOOL_EXACT;
    bool ok = false;
    BoolCtx c;
    memset(&c, 0, sizeof c);
    c.nva = in->vert_count;
    c.nv = in->vert_count + operand->vert_count;
    c.P = malloc(sizeof *c.P * (c.nv ? c.nv : 1));
    if (!c.P) return false;
    for (uint32_t v = 0; v < in->vert_count; v++) c.P[v] = d3v(in->co[v].x, in->co[v].y, in->co[v].z);
    for (uint32_t v = 0; v < operand->vert_count; v++) {
        vec3 p = mat4_mul_point(operand_frame, operand->co[v]);
        c.P[c.nva + v] = d3v(p.x, p.y, p.z);
    }
    bool flipB = mat4_det3(operand_frame) < 0.0f; // a mirrored operand turns inside out
    // Only A's faces near B (their box touches B's) go through the cut; the far ones are classified per connected
    // piece by one ray: a small cutter on a mesh of millions of triangles costs what its neighborhood costs
    uint8_t* near_face = calloc(in->face_count ? in->face_count : 1, 1);
    uint8_t* near_v = calloc(c.nva ? c.nva : 1, 1);
    if (!near_face || !near_v) {
        free(near_face);
        free(near_v);
        free(c.P);
        return false;
    }
    {
        d3 blo = d3v(DBL_MAX, DBL_MAX, DBL_MAX), bhi = d3v(-DBL_MAX, -DBL_MAX, -DBL_MAX);
        for (uint32_t v = c.nva; v < c.nv; v++) {
            blo = d3v(fmin(blo.x, c.P[v].x), fmin(blo.y, c.P[v].y), fmin(blo.z, c.P[v].z));
            bhi = d3v(fmax(bhi.x, c.P[v].x), fmax(bhi.y, c.P[v].y), fmax(bhi.z, c.P[v].z));
        }
        double pad = 1e-9 * (fabs(bhi.x - blo.x) + fabs(bhi.y - blo.y) + fabs(bhi.z - blo.z)) + 1e-12;
        blo = d3_sub(blo, d3v(pad, pad, pad));
        bhi = d3_add(bhi, d3v(pad, pad, pad));
        for (uint32_t f = 0; f < in->face_count; f++) {
            uint32_t s = in->face_start[f], n = in->face_size[f];
            d3 lo = d3v(DBL_MAX, DBL_MAX, DBL_MAX), hi = d3v(-DBL_MAX, -DBL_MAX, -DBL_MAX);
            for (uint32_t i = 0; i < n; i++) {
                d3 p = c.P[in->loops[s + i]];
                lo = d3v(fmin(lo.x, p.x), fmin(lo.y, p.y), fmin(lo.z, p.z));
                hi = d3v(fmax(hi.x, p.x), fmax(hi.y, p.y), fmax(hi.z, p.z));
            }
            if (lo.x > bhi.x || hi.x < blo.x || lo.y > bhi.y || hi.y < blo.y || lo.z > bhi.z || hi.z < blo.z) continue;
            near_face[f] = 1;
            for (uint32_t i = 0; i < n; i++) near_v[in->loops[s + i]] = 1;
        }
    }
    // B's vertices at the very place of one of A's are A's (shared edges, touching faces: one set of points)
    uint32_t* vremap = malloc(sizeof *vremap * (c.nv ? c.nv : 1));
    if (!vremap) {
        free(c.P);
        return false;
    }
    for (uint32_t v = 0; v < c.nv; v++) vremap[v] = v;
    {
        EMap at;
        if (em_init(&at, c.nva + 1)) {
            for (uint32_t v = 0; v < c.nv; v++) {
                uint64_t bits[3];
                memcpy(bits, &c.P[v], sizeof bits);
                uint64_t h = 1469598103934665603ull;
                for (int k = 0; k < 3; k++) h = (h ^ bits[k]) * 1099511628211ull;
                h &= 0x3fffffffffffffffull;
                for (uint64_t probe = h;; probe = (probe + 0x9E3779B97F4A7C15ull) & 0x3fffffffffffffffull) {
                    uint32_t id = v;
                    if (v < c.nva && !near_v[v]) break;
                    if (v >= c.nva) { // B: look up only
                        uint32_t f = em_get(&at, probe);
                        if (f == UINT32_MAX) break;
                        if (c.P[f].x == c.P[v].x && c.P[f].y == c.P[v].y && c.P[f].z == c.P[v].z) {
                            vremap[v] = f;
                            break;
                        }
                        continue;
                    }
                    if (!em_get_or_put(&at, probe, &id)) break;
                    if (c.P[id].x == c.P[v].x && c.P[id].y == c.P[v].y && c.P[id].z == c.P[v].z) break;
                }
            }
            em_free(&at);
        }
    }
    // Triangles (and each one's loops, for the UVs)
    uint32_t cap = in->loop_count + operand->loop_count;
    c.tris = malloc(sizeof *c.tris * (cap ? cap : 1));
    uint32_t (*tloop)[3] = malloc(sizeof *tloop * (cap ? cap : 1));
    if (!c.tris || !tloop) goto done;
    for (int mi = 0; mi < 2; mi++) {
        const Mesh* m = mi ? operand : in;
        uint32_t base = mi ? c.nva : 0;
        uint32_t tbuf[3 * 256];
        vec3 pbuf[256];
        for (uint32_t f = 0; f < m->face_count; f++) {
            uint32_t s = m->face_start[f], n = m->face_size[f];
            if (n < 3 || n > 256 || (!mi && !near_face[f])) continue;
            uint32_t nt;
            if (n == 3) tbuf[0] = 0, tbuf[1] = 1, tbuf[2] = 2, nt = 1;
            else {
                for (uint32_t i = 0; i < n; i++) pbuf[i] = m->co[m->loops[s + i]];
                if (mi) for (uint32_t i = 0; i < n; i++) pbuf[i] = mat4_mul_point(operand_frame, pbuf[i]);
                nt = mod_polyfill(pbuf, n, tbuf);
            }
            for (uint32_t t = 0; t < nt; t++) {
                BTri* T = &c.tris[c.ntri];
                uint32_t k0 = tbuf[3 * t], k1 = tbuf[3 * t + 1], k2 = tbuf[3 * t + 2];
                if (mi && flipB) {
                    uint32_t tmp = k1;
                    k1 = k2;
                    k2 = tmp;
                }
                T->v[0] = vremap[base + m->loops[s + k0]];
                T->v[1] = vremap[base + m->loops[s + k1]];
                T->v[2] = vremap[base + m->loops[s + k2]];
                if (T->v[0] == T->v[1] || T->v[1] == T->v[2] || T->v[2] == T->v[0]) continue;
                tloop[c.ntri][0] = s + k0;
                tloop[c.ntri][1] = s + k1;
                tloop[c.ntri][2] = s + k2;
                T->face = f;
                T->mesh = (uint8_t)mi;
                uint32_t kk[3] = { k0, k1, k2 };
                T->real = 0;
                for (int q = 0; q < 3; q++) {
                    uint32_t d = kk[q] > kk[(q + 1) % 3] ? kk[q] - kk[(q + 1) % 3] : kk[(q + 1) % 3] - kk[q];
                    if (d == 1 || d == n - 1) T->real |= (uint8_t)(1 << q);
                }
                c.ntri++;
            }
        }
        if (!mi) c.ntri_a = c.ntri;
    }
    // Edges and the projection of each triangle
    EMap emap;
    if (!em_init(&emap, (uint64_t)c.ntri * 3)) goto done;
    c.edges = malloc(sizeof *c.edges * ((size_t)c.ntri * 3 + 1));
    c.tlo = malloc(sizeof *c.tlo * (c.ntri ? c.ntri : 1));
    c.thi = malloc(sizeof *c.thi * (c.ntri ? c.ntri : 1));
    if (!c.edges || !c.tlo || !c.thi) {
        em_free(&emap);
        goto done;
    }
    for (uint32_t t = 0; t < c.ntri; t++) {
        BTri* T = &c.tris[t];
        for (int k = 0; k < 3; k++) {
            uint32_t a = T->v[k], b = T->v[(k + 1) % 3], id = c.ne;
            if (!em_get_or_put(&emap, pair_key(a, b), &id)) {
                c.edges[c.ne][0] = a < b ? a : b;
                c.edges[c.ne][1] = a < b ? b : a;
                c.ne++;
            }
            T->e[k] = id;
        }
        d3 nr = tri_normal(&c, t);
        double ax = fabs(nr.x), ay = fabs(nr.y), az = fabs(nr.z);
        T->ax = (int8_t)(ax > ay ? (ax > az ? 0 : 2) : (ay > az ? 1 : 2));
        T->flip2d = d3_get(nr, T->ax) < 0;
        tri_box(&c, t, &c.tlo[t], &c.thi[t]);
    }
    em_free(&emap);
    uint8_t* edge_real = calloc((size_t)c.ne + 1, 1);
    if (!edge_real) goto done;
    for (uint32_t t = 0; t < c.ntri; t++)
        for (int k = 0; k < 3; k++)
            if (c.tris[t].real & (1 << k)) edge_real[c.tris[t].e[k]] = 1;
    // BVH of B
    uint32_t ntb = c.ntri - c.ntri_a;
    c.order = malloc(sizeof *c.order * (ntb ? ntb : 1));
    c.nodes = malloc(sizeof *c.nodes * (2 * (size_t)ntb + 1));
    uint32_t* right = malloc(sizeof *right * (2 * (size_t)ntb + 1));
    if (!c.order || !c.nodes || !right) {
        free(right);
        goto done;
    }
    for (uint32_t i = 0; i < ntb; i++) c.order[i] = c.ntri_a + i;
    // iterative build (explicit right children)
    {
        typedef struct { uint32_t first, count, node; } Job;
        Job* st = malloc(sizeof *st * (2 * (size_t)ntb + 2));
        uint32_t sp = 0, next = 0;
        if (!st) {
            free(right);
            goto done;
        }
        if (ntb) {
            st[sp++] = (Job){ 0, ntb, next++ };
        }
        while (sp) {
            Job jb = st[--sp];
            BNode* n = &c.nodes[jb.node];
            d3 lo = d3v(DBL_MAX, DBL_MAX, DBL_MAX), hi = d3v(-DBL_MAX, -DBL_MAX, -DBL_MAX), clo = lo, chi = hi;
            for (uint32_t i = jb.first; i < jb.first + jb.count; i++) {
                uint32_t t = c.order[i];
                lo = d3v(fmin(lo.x, c.tlo[t].x), fmin(lo.y, c.tlo[t].y), fmin(lo.z, c.tlo[t].z));
                hi = d3v(fmax(hi.x, c.thi[t].x), fmax(hi.y, c.thi[t].y), fmax(hi.z, c.thi[t].z));
                d3 m = d3_scale(d3_add(c.tlo[t], c.thi[t]), 0.5);
                clo = d3v(fmin(clo.x, m.x), fmin(clo.y, m.y), fmin(clo.z, m.z));
                chi = d3v(fmax(chi.x, m.x), fmax(chi.y, m.y), fmax(chi.z, m.z));
            }
            n->lo = lo;
            n->hi = hi;
            if (jb.count <= 4) {
                n->first = jb.first;
                n->count = jb.count;
                continue;
            }
            d3 ext = d3_sub(chi, clo);
            int axis = ext.x > ext.y ? (ext.x > ext.z ? 0 : 2) : (ext.y > ext.z ? 1 : 2);
            double split = 0.5 * (d3_get(clo, axis) + d3_get(chi, axis));
            uint32_t i = jb.first, k = jb.first + jb.count;
            while (i < k) {
                uint32_t t = c.order[i];
                double m = 0.5 * (d3_get(c.tlo[t], axis) + d3_get(c.thi[t], axis));
                if (m < split) i++;
                else {
                    k--;
                    c.order[i] = c.order[k];
                    c.order[k] = t;
                }
            }
            uint32_t left = i - jb.first;
            if (left == 0 || left == jb.count) left = jb.count / 2;
            uint32_t l = next++, r = next++;
            n->first = l;
            n->count = 0;
            right[jb.node] = r;
            st[sp++] = (Job){ jb.first, left, l };
            st[sp++] = (Job){ jb.first + left, jb.count - left, r };
        }
        c.nnodes = next;
        free(st);
    }
    // Pairs, in threads
    int chunks = (int)((c.ntri_a + PAIR_CHUNK - 1) / PAIR_CHUNK);
    EvBuf* bufs = calloc((size_t)(chunks ? chunks : 1), sizeof *bufs);
    if (!bufs) {
        free(right);
        goto done;
    }
    {
        d3 lo = d3v(DBL_MAX, DBL_MAX, DBL_MAX), hi = d3v(-DBL_MAX, -DBL_MAX, -DBL_MAX);
        for (uint32_t v = 0; v < c.nv; v++) {
            lo = d3v(fmin(lo.x, c.P[v].x), fmin(lo.y, c.P[v].y), fmin(lo.z, c.P[v].z));
            hi = d3v(fmax(hi.x, c.P[v].x), fmax(hi.y, c.P[v].y), fmax(hi.z, c.P[v].z));
        }
        double diag = sqrt(d3_dot(d3_sub(hi, lo), d3_sub(hi, lo)));
        PairJob pj = { &c, bufs, right, chunks, bs->solver == BOOL_EXACT, diag * 1e-12 };
        if (chunks > 1) tl_parallel_for(chunks, job_pairs, &pj);
        else if (chunks == 1) job_pairs(&pj, 0);
    }
    // Gather: points by key, edge points, segments by triangle, coplanar partners
    uint32_t np_total = 0, ns_total = 0, nc_total = 0;
    bool failed = false;
    for (int i = 0; i < chunks; i++) {
        np_total += bufs[i].np;
        ns_total += bufs[i].ns;
        nc_total += bufs[i].nc;
        failed |= bufs[i].failed;
    }
    EMap key2pt;
    bool have_map = !failed && em_init(&key2pt, (uint64_t)np_total + c.nv);
    d3* pts = malloc(sizeof *pts * ((size_t)c.nv + np_total + 1));
    uint8_t* removable = calloc((size_t)c.nv + np_total + 1, 1);
    EdgePt* eps = malloc(sizeof *eps * (2 * (size_t)np_total + 1));
    SEvent* segs = malloc(sizeof *segs * ((size_t)ns_total + 1));
    uint32_t* ep_first = calloc((size_t)c.ne + 2, sizeof *ep_first);
    TriWork* tw = calloc((size_t)c.ntri + 1, sizeof *tw);
    uint32_t* inner_first = calloc((size_t)c.ntri + 2, sizeof *inner_first);
    uint32_t* inner = malloc(sizeof *inner * ((size_t)np_total + 1));
    uint32_t* co_first = calloc((size_t)c.ntri + 2, sizeof *co_first); // coplanar partners of each triangle
    uint32_t* co_list = malloc(sizeof *co_list * (2 * (size_t)nc_total + 1));
    bool* co_same = malloc(sizeof *co_same * (2 * (size_t)nc_total + 1));
    if (!have_map || !removable || !pts || !eps || !segs || !ep_first || !tw || !inner_first || !inner || !co_first || !co_list || !co_same) {
        if (have_map) em_free(&key2pt);
        free(pts);
        free(removable);
        free(eps);
        free(segs);
        free(ep_first);
        free(tw);
        free(inner_first);
        free(inner);
        free(co_first);
        free(co_list);
        free(co_same);
        for (int i = 0; i < chunks; i++) free(bufs[i].p), free(bufs[i].s), free(bufs[i].c);
        free(bufs);
        free(right);
        goto done;
    }
    memcpy(pts, c.P, sizeof *pts * c.nv);
    uint32_t npts = c.nv, neps = 0, nsegs = 0, ninner = 0;
    for (uint32_t v = 0; v < c.nv; v++) {
        if (v < c.nva && !near_v[v]) continue;
        uint32_t id = v;
        em_get_or_put(&key2pt, key_make(K_VERT, v, 0), &id);
    }
    // per triangle inner points: count first
    uint32_t (*inner_pairs)[2] = malloc(sizeof *inner_pairs * ((size_t)np_total + 1));
    uint32_t ninp = 0;
    for (int i = 0; i < chunks; i++)
        for (uint32_t k = 0; k < bufs[i].np; k++) {
            const PEvent* e = &bufs[i].p[k];
            uint32_t id = npts;
            bool had = em_get_or_put(&key2pt, e->key, &id);
            if (!had) {
                // a point on no edge of the original faces (on triangulation diagonals only) may leave the output
                removable[npts] = (e->edge[0] != UINT32_MAX && !edge_real[e->edge[0]]) ||
                                  (e->edge[1] != UINT32_MAX && !edge_real[e->edge[1]]);
                pts[npts++] = e->pos;
            }
            for (int s = 0; s < 2; s++)
                if (e->edge[s] != UINT32_MAX) eps[neps++] = (EdgePt){ e->edge[s], e->t[s], id };
            if (e->tri != UINT32_MAX && inner_pairs) inner_pairs[ninp][0] = e->tri, inner_pairs[ninp][1] = id, ninp++;
        }
    for (int i = 0; i < chunks; i++) {
        memcpy(segs + nsegs, bufs[i].s, sizeof *segs * bufs[i].ns);
        nsegs += bufs[i].ns;
    }
    for (int i = 0; i < chunks; i++)
        for (uint32_t k = 0; k < bufs[i].nc; k++) {
            co_first[bufs[i].c[k].a + 1]++;
            co_first[bufs[i].c[k].b + 1]++;
        }
    for (uint32_t t = 0; t < c.ntri; t++) co_first[t + 1] += co_first[t];
    {
        uint32_t* fill = malloc(sizeof *fill * ((size_t)c.ntri + 1));
        if (fill) {
            memcpy(fill, co_first, sizeof *fill * c.ntri);
            for (int i = 0; i < chunks; i++)
                for (uint32_t k = 0; k < bufs[i].nc; k++) {
                    const CoEvent* e = &bufs[i].c[k];
                    co_same[fill[e->a]] = e->same;
                    co_list[fill[e->a]++] = e->b;
                    co_same[fill[e->b]] = e->same;
                    co_list[fill[e->b]++] = e->a;
                }
            free(fill);
        } else {
            memset(co_first, 0, sizeof *co_first * ((size_t)c.ntri + 1));
        }
    }
    for (int i = 0; i < chunks; i++) free(bufs[i].p), free(bufs[i].s), free(bufs[i].c);
    free(bufs);
    // edge points sorted, deduplicated per edge
    qsort(eps, neps, sizeof *eps, cmp_edgept);
    {
        uint32_t w = 0;
        for (uint32_t i = 0; i < neps; i++) {
            if (w && eps[w - 1].edge == eps[i].edge && eps[w - 1].pt == eps[i].pt) continue;
            // a point that is an endpoint of the edge (a vertex key) is not an edge point
            if (eps[i].pt == c.edges[eps[i].edge][0] || eps[i].pt == c.edges[eps[i].edge][1]) continue;
            eps[w++] = eps[i];
        }
        neps = w;
    }
    for (uint32_t i = 0; i < neps; i++) ep_first[eps[i].edge + 1]++;
    for (uint32_t e = 0; e < c.ne; e++) ep_first[e + 1] += ep_first[e];
    qsort(segs, nsegs, sizeof *segs, cmp_seg);
    for (uint32_t i = 0; i < nsegs; i++) {
        TriWork* w = &tw[segs[i].tri];
        if (!w->seg_count) w->seg_first = i;
        w->seg_count++;
        w->cut = true;
    }
    if (inner_pairs) {
        for (uint32_t i = 0; i < ninp; i++) inner_first[inner_pairs[i][0] + 1]++;
        for (uint32_t t = 0; t < c.ntri; t++) inner_first[t + 1] += inner_first[t];
        uint32_t* fill = malloc(sizeof *fill * ((size_t)c.ntri + 1));
        if (fill) {
            memcpy(fill, inner_first, sizeof *fill * c.ntri);
            for (uint32_t i = 0; i < ninp; i++) inner[fill[inner_pairs[i][0]]++] = inner_pairs[i][1];
            free(fill);
        }
        ninner = ninp;
        free(inner_pairs);
    }
    for (uint32_t t = 0; t < c.ntri; t++) {
        const BTri* T = &c.tris[t];
        bool edge_pts = false;
        for (int k = 0; k < 3 && !edge_pts; k++) edge_pts = ep_first[T->e[k] + 1] > ep_first[T->e[k]];
        if (edge_pts || inner_first[t + 1] > inner_first[t]) tw[t].cut = true;
    }
    (void)ninner;
    // Cut triangles: constrained triangulation in threads
    uint32_t ncut = 0;
    for (uint32_t t = 0; t < c.ntri; t++) ncut += tw[t].cut;
    uint32_t* cut_list = malloc(sizeof *cut_list * (ncut ? ncut : 1));
    Piece** cut_out = calloc(ncut ? ncut : 1, sizeof *cut_out);
    uint32_t* cut_n = calloc(ncut ? ncut : 1, sizeof *cut_n);
    uint64_t** cut_cons = calloc(ncut ? ncut : 1, sizeof *cut_cons);
    uint32_t* cut_ncons = calloc(ncut ? ncut : 1, sizeof *cut_ncons);
    uint32_t* cut_of = malloc(sizeof *cut_of * ((size_t)c.ntri + 1));
    bool all_ok = cut_list && cut_out && cut_n && cut_cons && cut_ncons && cut_of;
    if (all_ok) {
        uint32_t k = 0;
        for (uint32_t t = 0; t < c.ntri; t++) {
            cut_of[t] = tw[t].cut ? k : UINT32_MAX;
            if (tw[t].cut) cut_list[k++] = t;
        }
        CutJob cj = { &c, pts, &key2pt, eps, ep_first, segs, tw, cut_list, ncut, cut_out, cut_n, cut_cons, cut_ncons,
                      inner_first, inner };
        int cc = (int)((ncut + 63) / 64);
        if (cc > 1) tl_parallel_for(cc, job_cut, &cj);
        else for (int i = 0; i < cc; i++) job_cut(&cj, i);
        for (uint32_t i = 0; i < ncut; i++) all_ok &= cut_out[i] != NULL;
    }
    // Pieces: the untouched triangles and the cut ones' pieces
    Piece* pc = NULL;
    uint32_t npc = 0;
    EMap consmap = { 0 };
    bool have_cons = false;
    if (all_ok) {
        uint64_t total = 0, ncons = 0;
        for (uint32_t t = 0; t < c.ntri; t++) total += tw[t].cut ? cut_n[cut_of[t]] : 1;
        for (uint32_t i = 0; i < ncut; i++) ncons += cut_ncons[i];
        pc = malloc(sizeof *pc * (total ? total : 1));
        have_cons = em_init(&consmap, ncons + 1);
        all_ok = pc && have_cons;
        for (uint32_t t = 0; all_ok && t < c.ntri; t++) {
            if (!tw[t].cut) {
                pc[npc].tri = t;
                memcpy(pc[npc].v, c.tris[t].v, sizeof pc[npc].v);
                npc++;
            } else {
                uint32_t ci = cut_of[t];
                memcpy(pc + npc, cut_out[ci], sizeof *pc * cut_n[ci]);
                npc += cut_n[ci];
                for (uint32_t k = 0; k < cut_ncons[ci]; k++) {
                    uint32_t one = 1;
                    em_get_or_put(&consmap, cut_cons[ci][k], &one);
                }
            }
        }
    }
    for (uint32_t i = 0; i < ncut && cut_out; i++) free(cut_out[i]);
    for (uint32_t i = 0; i < ncut && cut_cons; i++) free(cut_cons[i]);
    free(cut_out);
    free(cut_n);
    free(cut_cons);
    free(cut_ncons);
    free(cut_list);
    if (all_ok) {
        // Patches: pieces of the same mesh joined across edges that are not intersection edges
        uint32_t* par = malloc(sizeof *par * (npc ? npc : 1));
        EMap emp;
        bool have_emp = em_init(&emp, (uint64_t)npc * 3);
        int8_t* pcls = malloc(npc ? npc : 1);
        if (par && have_emp && pcls) {
            for (uint32_t i = 0; i < npc; i++) par[i] = i;
            for (uint32_t i = 0; i < npc; i++)
                for (int k = 0; k < 3; k++) {
                    uint32_t a = pc[i].v[k], b = pc[i].v[(k + 1) % 3];
                    uint64_t key = pair_key(a, b) ^ ((uint64_t)c.tris[pc[i].tri].mesh << 63);
                    if (em_get(&consmap, pair_key(a, b)) != UINT32_MAX) continue;
                    uint32_t other = i;
                    if (em_get_or_put(&emp, key, &other)) {
                        uint32_t ra = uf_find(par, i), rb = uf_find(par, other);
                        if (ra != rb) par[ra < rb ? rb : ra] = ra < rb ? ra : rb;
                    }
                }
            // Classify each patch once: the largest piece's center against the other mesh
            RayCtx ra = { &c, c.nodes, c.order, right, c.nnodes, c.ntri_a, ntb };
            NearRef nref;
            {
                d3 blo = d3v(DBL_MAX, DBL_MAX, DBL_MAX), bhi = d3v(-DBL_MAX, -DBL_MAX, -DBL_MAX);
                for (uint32_t v = c.nva; v < c.nv; v++) {
                    blo = d3v(fmin(blo.x, c.P[v].x), fmin(blo.y, c.P[v].y), fmin(blo.z, c.P[v].z));
                    bhi = d3v(fmax(bhi.x, c.P[v].x), fmax(bhi.y, c.P[v].y), fmax(bhi.z, c.P[v].z));
                }
                d3 ext = d3_sub(bhi, blo), mid = d3_scale(d3_add(blo, bhi), 0.5);
                static const double jit[3][3] = { { 0.1234, 0.2345, 0.3456 }, { -0.2718, 0.1414, -0.1732 }, { 0.3141, -0.2236, 0.0577 } };
                nref.nq = 3;
                nref.in = in;
                nref.near_face = near_face;
                for (int k = 0; k < 3; k++) {
                    nref.q[k] = d3_add(mid, d3v(ext.x * jit[k][0], ext.y * jit[k][1], ext.z * jit[k][2]));
                    nref.qin[k] = -1;
                }
            }
            for (uint32_t i = 0; i < npc; i++) pcls[i] = -1;
            double* best_area = malloc(sizeof *best_area * (npc ? npc : 1));
            uint32_t* rep = malloc(sizeof *rep * (npc ? npc : 1));
            if (best_area && rep) {
                for (uint32_t i = 0; i < npc; i++) best_area[i] = -1, rep[i] = UINT32_MAX;
                for (uint32_t i = 0; i < npc; i++) {
                    uint32_t r = uf_find(par, i);
                    d3 a = pts[pc[i].v[0]], b = pts[pc[i].v[1]], d = pts[pc[i].v[2]];
                    d3 cr = d3_cross(d3_sub(b, a), d3_sub(d, a));
                    double ar = d3_dot(cr, cr);
                    if (ar > best_area[r]) best_area[r] = ar, rep[r] = i;
                }
                for (uint32_t r = 0; r < npc; r++) {
                    if (rep[r] == UINT32_MAX) continue;
                    const Piece* p = &pc[rep[r]];
                    uint32_t t = p->tri;
                    d3 cen = d3_scale(d3_add(d3_add(pts[p->v[0]], pts[p->v[1]]), pts[p->v[2]]), 1.0 / 3.0);
                    int cls = coplanar_class(&c, co_first, co_list, co_same, t, cen);
                    if (cls < 0)
                        cls = (c.tris[t].mesh ? b_point_inside(&c, &nref, cen) : point_inside(&ra, cen, r)) ? CL_IN : CL_OUT;
                    pcls[r] = (int8_t)cls;
                }
                // a coplanar partner found on another triangle of the same patch counts too
                for (uint32_t i = 0; i < npc; i++) pcls[i] = pcls[uf_find(par, i)];
                // Pieces whose own triangle overlaps a coplanar partner are classified by it (the patch can mix)
                for (uint32_t i = 0; i < npc; i++) {
                    uint32_t t = pc[i].tri;
                    if (co_first[t + 1] == co_first[t]) continue;
                    d3 cen = d3_scale(d3_add(d3_add(pts[pc[i].v[0]], pts[pc[i].v[1]]), pts[pc[i].v[2]]), 1.0 / 3.0);
                    int cls = coplanar_class(&c, co_first, co_list, co_same, t, cen);
                    if (cls >= 0) pcls[i] = (int8_t)cls;
                }
            }
            free(best_area);
            free(rep);
            // Output: kept pieces grouped by original face
            uint8_t* keep = malloc(npc ? npc : 1);
            uint32_t* vmap = malloc(sizeof *vmap * (npts ? npts : 1));
            uint32_t* alias = malloc(sizeof *alias * (npts ? npts : 1));
            for (uint32_t v = 0; alias && v < npts; v++) alias[v] = v < c.nv ? vremap[v] : v;
            if (keep && vmap && alias) {
                for (uint32_t i = 0; i < npc; i++) keep[i] = (uint8_t)keep_piece(c.tris[pc[i].tri].mesh, pcls[i], bs->op);
                // which original faces are untouched and kept whole
                uint32_t nfa = in->face_count, nfb = operand->face_count;
                uint8_t* fstate = calloc((size_t)nfa + nfb + 1, 1); // bit 1: some piece kept, bit 2: some dropped, 4: cut
                for (uint32_t i = 0; fstate && i < npc; i++) {
                    const BTri* T = &c.tris[pc[i].tri];
                    uint32_t fi = T->mesh ? nfa + T->face : T->face;
                    fstate[fi] |= keep[i] ? 1 : 2;
                    if (tw[pc[i].tri].cut) fstate[fi] |= 4;
                }
                MeshBuild mb;
                mb_init(&mb, in, keep_groups, npts, in->face_count + operand->face_count, in->loop_count + operand->loop_count);
                for (uint32_t v = 0; v < npts; v++) vmap[v] = UINT32_MAX;
                // Points named differently but at the very same place (a vertex of A on a vertex of B) are one vertex
                {
                    EMap at;
                    if (em_init(&at, npts)) {
                        for (uint32_t v = 0; v < npts; v++) {
                            if (v < c.nva && !near_v[v]) continue;
                            uint64_t bits[3];
                            memcpy(bits, &pts[v], sizeof bits);
                            uint64_t h = 1469598103934665603ull;
                            for (int k = 0; k < 3; k++) h = (h ^ bits[k]) * 1099511628211ull;
                            h &= 0x3fffffffffffffffull;
                            for (uint64_t probe = h;; probe = (probe + 0x9E3779B97F4A7C15ull) & 0x3fffffffffffffffull) {
                                uint32_t id = v;
                                if (!em_get_or_put(&at, probe, &id)) break;
                                if (pts[id].x == pts[v].x && pts[id].y == pts[v].y && pts[id].z == pts[v].z) {
                                    alias[v] = id;
                                    break;
                                }
                            }
                        }
                        em_free(&at);
                    }
                }
                // pieces of each face (by face id)
                uint32_t* fp_first = calloc((size_t)nfa + nfb + 2, sizeof *fp_first);
                uint32_t* fp = malloc(sizeof *fp * (npc ? npc : 1));
                if (fstate && fp_first && fp) {
                    for (uint32_t i = 0; i < npc; i++) {
                        if (!keep[i]) continue;
                        const BTri* T = &c.tris[pc[i].tri];
                        fp_first[(T->mesh ? nfa + T->face : T->face) + 1]++;
                    }
                    for (uint32_t f = 0; f < nfa + nfb; f++) fp_first[f + 1] += fp_first[f];
                    uint32_t* fill = malloc(sizeof *fill * ((size_t)nfa + nfb + 1));
                    if (fill) {
                        memcpy(fill, fp_first, sizeof *fill * (nfa + nfb));
                        for (uint32_t i = 0; i < npc; i++) {
                            if (!keep[i]) continue;
                            const BTri* T = &c.tris[pc[i].tri];
                            fp[fill[T->mesh ? nfa + T->face : T->face]++] = i;
                        }
                        free(fill);
                    }
                    // Every cut face's polygons first, then the points only a triangulation diagonal made leave where
                    // they are straight between their neighbors in every polygon that has them (Blender dissolves them)
                    uint32_t* face_off = calloc((size_t)nfa + nfb + 1, sizeof *face_off);
                    uint32_t* face_len = calloc((size_t)nfa + nfb + 1, sizeof *face_len);
                    uint8_t* dissolve = calloc(npts ? npts : 1, 1);
                    uint32_t stored_n = 0, stored_cap = 4096;
                    uint32_t* stored = malloc(sizeof *stored * stored_cap);
                    for (uint32_t fi = 0; face_off && face_len && stored && fi < nfa + nfb; fi++) {
                        uint32_t n = fp_first[fi + 1] - fp_first[fi];
                        if (!n || !(fstate[fi] & 6)) continue;
                        uint32_t need = n * 8 + 16;
                        if (stored_n + need > stored_cap) {
                            while (stored_n + need > stored_cap) stored_cap *= 2;
                            uint32_t* ns = realloc(stored, sizeof *stored * stored_cap);
                            if (!ns) break;
                            stored = ns;
                        }
                        face_off[fi] = stored_n;
                        face_len[fi] = face_polygons(pc, &fp[fp_first[fi]], n, alias, removable, removable, pts, stored + stored_n, need);
                        stored_n += face_len[fi];
                    }
                    if (dissolve && stored) {
                        for (uint32_t v = 0; v < npts; v++) dissolve[v] = removable[v];
                        for (uint32_t s0 = 0; s0 < stored_n;) {
                            uint32_t e0 = s0;
                            while (e0 < stored_n && stored[e0] != UINT32_MAX) e0++;
                            uint32_t k = e0 - s0;
                            for (uint32_t a = 0; a < k; a++) {
                                uint32_t v = alias[stored[s0 + a]];
                                if (!dissolve[v]) continue;
                                d3 pa = pts[alias[stored[s0 + (a + k - 1) % k]]], pb = pts[v], pn = pts[alias[stored[s0 + (a + 1) % k]]];
                                d3 u = d3_sub(pb, pa), u2 = d3_sub(pn, pb), cr = d3_cross(u, u2);
                                if (k <= 3 || d3_dot(cr, cr) > 1e-10 * d3_dot(u, u) * d3_dot(u2, u2) || d3_dot(u, u2) <= 0) {
                                    dissolve[v] = 0;
                                    if (getenv("TLENDER_BOOL_DEBUG"))
                                        printf("kept %u (%.4f %.4f %.4f) k %u sin2 %.3g\n", v, pb.x, pb.y, pb.z, k,
                                               d3_dot(cr, cr) / (d3_dot(u, u) * d3_dot(u2, u2) + 1e-300));
                                }
                            }
                            s0 = e0 + 1;
                        }
                    }
                    uint32_t polycap = 1024;
                    uint32_t* poly = malloc(sizeof *poly * polycap);
                    if (!dissolve || !stored || !face_off || !face_len) {
                        free(poly);
                        poly = NULL;
                    }
                    uint32_t vbuf[512];
                    float ubuf[512][2];
                    // far faces: connected pieces (by shared vertices) classified by one ray each
                    int8_t* far_cls = malloc(nfa ? nfa : 1);
                    uint32_t* vpar = malloc(sizeof *vpar * (c.nva ? c.nva : 1));
                    if (far_cls && vpar) {
                        for (uint32_t v = 0; v < c.nva; v++) vpar[v] = v;
                        for (uint32_t f = 0; f < nfa; f++) {
                            if (near_face[f]) continue;
                            uint32_t s = in->face_start[f], k = in->face_size[f];
                            uint32_t r0 = uf_find(vpar, in->loops[s]);
                            for (uint32_t i = 1; i < k; i++) {
                                uint32_t r1 = uf_find(vpar, in->loops[s + i]);
                                if (r1 != r0) vpar[r1 > r0 ? r1 : r0] = r1 > r0 ? r0 : r1, r0 = r1 > r0 ? r0 : r1;
                            }
                        }
                        int8_t* comp = malloc(c.nva ? c.nva : 1);
                        if (comp) memset(comp, -1, c.nva ? c.nva : 1);
                        RayCtx rfar = { &c, c.nodes, c.order, right, c.nnodes, c.ntri_a, ntb };
                        for (uint32_t f = 0; comp && f < nfa; f++) {
                            if (near_face[f]) continue;
                            uint32_t r0 = uf_find(vpar, in->loops[in->face_start[f]]);
                            if (comp[r0] < 0) {
                                d3 cen = d3v(0, 0, 0);
                                uint32_t s = in->face_start[f], k = in->face_size[f];
                                for (uint32_t i = 0; i < k; i++) cen = d3_add(cen, c.P[in->loops[s + i]]);
                                cen = d3_scale(cen, 1.0 / k);
                                comp[r0] = (int8_t)(point_inside(&rfar, cen, f) ? CL_IN : CL_OUT);
                            }
                            far_cls[f] = comp[r0];
                        }
                        free(comp);
                    }
                    for (uint32_t fi = 0; poly && fi < nfa + nfb; fi++) {
                        uint32_t n = fp_first[fi + 1] - fp_first[fi];
                        bool far = fi < nfa && !near_face[fi];
                        if (far && (!far_cls || !vpar || !keep_piece(0, far_cls[fi], bs->op))) continue;
                        if (!n && !far) continue;
                        bool isb = fi >= nfa;
                        const Mesh* m = isb ? operand : in;
                        uint32_t f = isb ? fi - nfa : fi;
                        bool flip = isb && (bs->op == BOOL_DIFFERENCE); // the pieces already carry flipB
                        bool flip_whole = isb && ((bs->op == BOOL_DIFFERENCE) != flipB);
                        uint16_t mat = m->face_mat ? m->face_mat[f] : 0;
                        uint8_t fl = m->fflag ? m->fflag[f] : 0;
                        uint32_t base = isb ? c.nva : 0;
                        if (far || !(fstate[fi] & 6)) { // untouched and kept whole: the original polygon
                            uint32_t s = m->face_start[f], k = m->face_size[f];
                            if (k > 512) continue;
                            for (uint32_t i = 0; i < k; i++) {
                                uint32_t l = flip_whole ? s + (k - i) % k : s + i;
                                uint32_t pid = alias[base + m->loops[l]];
                                if (vmap[pid] == UINT32_MAX) {
                                    vmap[pid] = mb_vert(&mb, v3((float)pts[pid].x, (float)pts[pid].y, (float)pts[pid].z));
                                    if (!isb) mb_weights_copy(&mb, vmap[pid], in, pid);
                                }
                                vbuf[i] = vmap[pid];
                                ubuf[i][0] = m->uv ? m->uv[l][0] : 0.0f;
                                ubuf[i][1] = m->uv ? m->uv[l][1] : 0.0f;
                            }
                            uint32_t nf0 = mb.nf;
                            mb_face(&mb, vbuf, (const float(*)[2])ubuf, k, mat, fl);
                            if (face_from_b && mb.nf > nf0) face_src_mark(&fsrc, nf0, isb);
                            continue;
                        }
                        if (n * 8 + 16 > polycap) {
                            polycap = n * 8 + 16;
                            uint32_t* np2 = realloc(poly, sizeof *poly * polycap);
                            if (!np2) break;
                            poly = np2;
                        }
                        uint32_t w = face_len[fi];
                        if (w + 1 > polycap) {
                            polycap = w + 16;
                            uint32_t* np2 = realloc(poly, sizeof *poly * polycap);
                            if (!np2) break;
                            poly = np2;
                        }
                        memcpy(poly, stored + face_off[fi], sizeof *poly * w);
                        uint32_t k = 0;
                        for (uint32_t i = 0; i < w; i++) {
                            if (poly[i] != UINT32_MAX) {
                                if (k < 512) vbuf[k++] = poly[i];
                                continue;
                            }
                            // one polygon: drop repeats, map the points, UVs from the original face
                            uint32_t q = 0;
                            for (uint32_t a = 0; a < k; a++)
                                if (!q || vbuf[q - 1] != vbuf[a]) vbuf[q++] = vbuf[a];
                            while (q > 1 && vbuf[q - 1] == vbuf[0]) q--;
                            // Blender dissolves the vertices the triangulation alone made: a point on diagonals only,
                            // straight between its neighbors
                            // (straight in every face that has them: the global pass above)
                            {
                                uint32_t q2 = 0;
                                for (uint32_t a = 0; a < q; a++)
                                    if (!dissolve[alias[vbuf[a]]]) vbuf[q2++] = vbuf[a];
                                if (q2 >= 3) q = q2;
                            }
                            if (q >= 3) {
                                uint32_t ov[512];
                                float ou[512][2];
                                for (uint32_t a = 0; a < q; a++) {
                                    uint32_t src = alias[flip ? vbuf[(q - a) % q] : vbuf[a]];
                                    if (vmap[src] == UINT32_MAX) {
                                        vmap[src] = mb_vert(&mb, v3((float)pts[src].x, (float)pts[src].y, (float)pts[src].z));
                                        if (src < c.nva) mb_weights_copy(&mb, vmap[src], in, src);
                                    }
                                    ov[a] = vmap[src];
                                    vec3 p = v3((float)pts[src].x, (float)pts[src].y, (float)pts[src].z);
                                    if (isb) {
                                        mat4 inv;
                                        if (mat4_inverse(operand_frame, &inv)) p = mat4_mul_point(inv, p);
                                    }
                                    mod_face_uv_at(m, f, p, ou[a]);
                                }
                                uint32_t nf0 = mb.nf;
                                mb_face(&mb, ov, (const float(*)[2])ou, q, mat, fl);
                                if (face_from_b && mb.nf > nf0) face_src_mark(&fsrc, nf0, isb);
                            }
                            k = 0;
                        }
                    }
                    free(poly);
                    free(far_cls);
                    free(vpar);
                    free(face_off);
                    free(face_len);
                    free(dissolve);
                    free(stored);
                }
                // A's edge attributes where both ends survive
                uint32_t* amap = malloc(sizeof *amap * (in->vert_count ? in->vert_count : 1));
                if (amap) {
                    for (uint32_t v = 0; v < in->vert_count; v++) amap[v] = vmap[v];
                    mb_edge_attrs_from(&mb, in, amap);
                    free(amap);
                }
                free(fstate);
                free(fp_first);
                free(fp);
                ok = mb_finish(&mb, out);
                if (ok && face_from_b && !fsrc.failed && (fsrc.cap >= out->face_count || !out->face_count)) {
                    *face_from_b = fsrc.a; // the caller's
                    fsrc.a = NULL;
                }
            }
            free(keep);
            free(vmap);
            free(alias);
        }
        free(par);
        if (have_emp) em_free(&emp);
        free(pcls);
    }
    if (have_cons) em_free(&consmap);
    free(pc);
    free(cut_of);
    em_free(&key2pt);
    free(pts);
    free(removable);
    free(eps);
    free(segs);
    free(ep_first);
    free(tw);
    free(inner_first);
    free(inner);
    free(co_first);
    free(co_list);
    free(edge_real);
    free(co_same);
    free(right);
done:
    free(near_face);
    free(near_v);
    free(tloop);
    free(vremap);
    free(c.P);
    free(c.tris);
    free(c.edges);
    free(c.tlo);
    free(c.thi);
    free(c.order);
    free(c.nodes);
    g_exact = true;
    free(fsrc.a);
    if (face_from_b && !*face_from_b && ok) *face_from_b = calloc(out->face_count ? out->face_count : 1, 1);
    return ok;
}

uint32_t mod_boolean_seam(const Mesh* m, const uint8_t* face_from_b, uint8_t** emask) {
    *emask = NULL;
    if (!face_from_b || !m->edge_count) return 0;
    EdgeFaces t;
    if (!mod_edge_faces(m, &t)) return 0;
    uint8_t* e = calloc(m->edge_count, 1);
    uint32_t n = 0;
    for (uint32_t k = 0; e && k < m->edge_count; k++) {
        if (t.uses[k] != 2) continue;
        if (face_from_b[t.ef[k][0]] != face_from_b[t.ef[k][1]]) e[k] = 1, n++;
    }
    mod_edge_faces_free(&t);
    *emask = e;
    return e ? n : 0;
}

// The seam made clean for the bevel: the seam edges shorter than tol collapse (their two ends become one vertex at the
// middle; a chain of short ones becomes one vertex), as the cut leaves slivers where the seam passes near the meshes'
// own vertices and edges, which a bevel would turn into faces of no area. The faces that fall under 3 corners go;
// face_from_b follows the faces. False when there was nothing to collapse (out untouched) or without memory.
static uint32_t uf_root(uint32_t* p, uint32_t x) {
    while (p[x] != x) x = p[x] = p[p[x]];
    return x;
}

static bool seam_cleanup(const Mesh* in, const uint8_t* from_b, const uint8_t* seam, float tol, bool keep_groups, Mesh* out,
                         uint8_t** from_b_out) {
    uint32_t nv = in->vert_count;
    uint32_t* par = malloc(sizeof *par * (nv ? nv : 1));
    if (!par) return false;
    for (uint32_t v = 0; v < nv; v++) par[v] = v;
    bool any = false;
    for (uint32_t e = 0; e < in->edge_count; e++) {
        if (!seam[e]) continue;
        uint32_t a = in->edges[e][0], b = in->edges[e][1];
        if (v3_len(v3_sub(in->co[a], in->co[b])) >= tol) continue;
        uint32_t ra = uf_root(par, a), rb = uf_root(par, b);
        if (ra != rb) par[ra > rb ? ra : rb] = ra > rb ? rb : ra, any = true;
    }
    if (!any) {
        free(par);
        return false;
    }
    vec3* sum = calloc(nv ? nv : 1, sizeof *sum);
    uint32_t* cnt = calloc(nv ? nv : 1, sizeof *cnt);
    uint32_t* map = malloc(sizeof *map * (nv ? nv : 1));
    uint8_t* fb = malloc(in->face_count ? in->face_count : 1);
    bool ok = sum && cnt && map && fb;
    MeshBuild mb;
    if (ok) {
        for (uint32_t v = 0; v < nv; v++) {
            uint32_t r = uf_root(par, v);
            sum[r] = v3_add(sum[r], in->co[v]);
            cnt[r]++;
        }
        mb_init(&mb, in, keep_groups, nv, in->face_count, in->loop_count);
        for (uint32_t v = 0; v < nv; v++) map[v] = UINT32_MAX;
        for (uint32_t v = 0; v < nv; v++) {
            uint32_t r = uf_root(par, v);
            if (map[r] == UINT32_MAX) {
                map[r] = mb_vert(&mb, v3_scale(sum[r], 1.0f / (float)cnt[r]));
                mb_weights_copy(&mb, map[r], in, r);
            }
            map[v] = map[r];
        }
        uint32_t vb[512];
        float ub[512][2];
        uint32_t nf = 0;
        for (uint32_t f = 0; f < in->face_count; f++) {
            uint32_t s = in->face_start[f], n = in->face_size[f], k = 0;
            if (n > 512) continue;
            for (uint32_t i = 0; i < n; i++) {
                uint32_t v = map[in->loops[s + i]];
                if (k && vb[k - 1] == v) continue;
                vb[k] = v;
                ub[k][0] = in->uv ? in->uv[s + i][0] : 0.0f;
                ub[k][1] = in->uv ? in->uv[s + i][1] : 0.0f;
                k++;
            }
            while (k > 1 && vb[k - 1] == vb[0]) k--;
            if (k < 3) continue;
            uint32_t nf0 = mb.nf;
            mb_face(&mb, vb, (const float(*)[2])ub, k, in->face_mat ? in->face_mat[f] : 0, in->fflag ? in->fflag[f] : 0);
            if (mb.nf > nf0) fb[nf++] = from_b[f];
        }
        mb_edge_attrs_from(&mb, in, map);
        ok = mb_finish(&mb, out);
    }
    free(par), free(sum), free(cnt), free(map);
    if (!ok) {
        free(fb);
        return false;
    }
    *from_b_out = fb;
    return true;
}

bool mod_boolean_smart(const Mesh* in, Mesh* out, const BooleanSettings* bs, const Mesh* operand, mat4 operand_frame,
                       bool keep_groups) {
    if (bs->bevel_width <= 0.0f) return mod_boolean(in, out, bs, operand, operand_frame, keep_groups);
    Mesh cut;
    memset(&cut, 0, sizeof cut);
    uint8_t* from_b = NULL;
    if (!mod_boolean_ex(in, &cut, bs, operand, operand_frame, keep_groups, &from_b)) return false;
    uint8_t* seam = NULL;
    uint32_t n = mod_boolean_seam(&cut, from_b, &seam);
    if (n) { // the slivers along the seam first (shorter than half the width)
        Mesh clean;
        memset(&clean, 0, sizeof clean);
        uint8_t* fb2 = NULL;
        if (seam_cleanup(&cut, from_b, seam, 0.5f * bs->bevel_width, keep_groups, &clean, &fb2)) {
            mesh_free(&cut);
            cut = clean;
            free(from_b);
            from_b = fb2;
            free(seam);
            seam = NULL;
            n = mod_boolean_seam(&cut, from_b, &seam);
        }
    }
    bool ok = false;
    if (n) {
        BevelSettings b;
        memset(&b, 0, sizeof b);
        b.width = bs->bevel_width;
        b.segments = bs->bevel_segments < 1 ? 1 : bs->bevel_segments > 100 ? 100 : bs->bevel_segments;
        b.limit = BEVEL_LIMIT_NONE;
        b.offset_type = BEVEL_OFFSET;
        b.profile = bs->bevel_profile;
        b.clamp = true; // the seam often runs near the cut's other edges: no strip may turn around
        b.harden = bs->bevel_harden;
        b.material = -1;
        ok = mod_bevel_ex(&cut, out, &b, keep_groups, NULL, seam);
    }
    if (!ok) { // nothing to bevel (or it failed): the cut as it is
        mesh_free(out);
        *out = cut;
        memset(&cut, 0, sizeof cut);
        ok = true;
    }
    mesh_free(&cut);
    free(seam);
    free(from_b);
    return ok;
}

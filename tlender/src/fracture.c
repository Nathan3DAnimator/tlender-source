// Voronoi fracture (fracture.h): cells, clipping, interior faces, patterns, recursion and the glue contacts.
#include "fracture.h"

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "mod_mesh.h"
#include "platform.h"
#include "retopo.h"
#include "tasks.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

// --- Small helpers ----------------------------------------------------------------------------------------------

typedef struct dv3 {
    double x, y, z;
} dv3;

static inline dv3 d3(double x, double y, double z) { dv3 r = { x, y, z }; return r; }
static inline dv3 d3_add(dv3 a, dv3 b) { return d3(a.x + b.x, a.y + b.y, a.z + b.z); }
static inline dv3 d3_sub(dv3 a, dv3 b) { return d3(a.x - b.x, a.y - b.y, a.z - b.z); }
static inline dv3 d3_scale(dv3 a, double s) { return d3(a.x * s, a.y * s, a.z * s); }
static inline double d3_dot(dv3 a, dv3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline dv3 d3_cross(dv3 a, dv3 b) { return d3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
static inline double d3_len(dv3 a) { return sqrt(d3_dot(a, a)); }
static inline dv3 d3_norm(dv3 a) {
    double l = d3_len(a);
    return l > 0.0 ? d3_scale(a, 1.0 / l) : d3(0, 0, 1);
}
static inline dv3 d3_min(dv3 a, dv3 b) { return d3(a.x < b.x ? a.x : b.x, a.y < b.y ? a.y : b.y, a.z < b.z ? a.z : b.z); }
static inline dv3 d3_max(dv3 a, dv3 b) { return d3(a.x > b.x ? a.x : b.x, a.y > b.y ? a.y : b.y, a.z > b.z ? a.z : b.z); }
static inline dv3 d3_lerp(dv3 a, dv3 b, double t) { return d3(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t); }
static inline dv3 d3_from(vec3 v) { return d3(v.x, v.y, v.z); }
static inline vec3 v3_from(dv3 v) { return v3((float)v.x, (float)v.y, (float)v.z); }
static inline double d3_get(dv3 a, int i) { return i == 0 ? a.x : (i == 1 ? a.y : a.z); }

// A 3x3 linear map (the cells' anisotropy: wood grain, Blender's cell scale)
typedef struct dm3 {
    double m[3][3];
} dm3;
static dv3 dm3_mul(const dm3* a, dv3 v) {
    return d3(a->m[0][0] * v.x + a->m[0][1] * v.y + a->m[0][2] * v.z, a->m[1][0] * v.x + a->m[1][1] * v.y + a->m[1][2] * v.z,
              a->m[2][0] * v.x + a->m[2][1] * v.y + a->m[2][2] * v.z);
}

static uint64_t rng_next(uint64_t* s) { // splitmix64
    uint64_t z = (*s += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}
static double rng_f(uint64_t* s) { return (double)(rng_next(s) >> 11) * (1.0 / 9007199254740992.0); }

static uint32_t hash3i(int x, int y, int z, uint32_t seed) {
    uint32_t h = (uint32_t)x * 73856093u ^ (uint32_t)y * 19349663u ^ (uint32_t)z * 83492791u ^ seed * 2654435761u;
    h ^= h >> 13;
    h *= 0x5bd1e995u;
    h ^= h >> 15;
    return h;
}

// Gradient noise in -1..1 (Perlin's, with hashed gradients): a function of the position only, so the two pieces on
// either side of an interior face get the same surface.
static double grad_dot(int x, int y, int z, uint32_t seed, double fx, double fy, double fz) {
    uint32_t h = hash3i(x, y, z, seed);
    static const signed char g[12][3] = { { 1, 1, 0 }, { -1, 1, 0 }, { 1, -1, 0 }, { -1, -1, 0 }, { 1, 0, 1 }, { -1, 0, 1 },
                                          { 1, 0, -1 }, { -1, 0, -1 }, { 0, 1, 1 }, { 0, -1, 1 }, { 0, 1, -1 }, { 0, -1, -1 } };
    const signed char* v = g[h % 12u];
    return v[0] * fx + v[1] * fy + v[2] * fz;
}
static double fade(double t) { return t * t * t * (t * (t * 6.0 - 15.0) + 10.0); }
static double noise3(dv3 p, uint32_t seed) {
    int x = (int)floor(p.x), y = (int)floor(p.y), z = (int)floor(p.z);
    double fx = p.x - x, fy = p.y - y, fz = p.z - z;
    double u = fade(fx), v = fade(fy), w = fade(fz);
    double a = grad_dot(x, y, z, seed, fx, fy, fz), b = grad_dot(x + 1, y, z, seed, fx - 1, fy, fz);
    double c = grad_dot(x, y + 1, z, seed, fx, fy - 1, fz), d = grad_dot(x + 1, y + 1, z, seed, fx - 1, fy - 1, fz);
    double e = grad_dot(x, y, z + 1, seed, fx, fy, fz - 1), f = grad_dot(x + 1, y, z + 1, seed, fx - 1, fy, fz - 1);
    double g = grad_dot(x, y + 1, z + 1, seed, fx, fy - 1, fz - 1), h = grad_dot(x + 1, y + 1, z + 1, seed, fx - 1, fy - 1, fz - 1);
    double ab = a + (b - a) * u, cd = c + (d - c) * u, ef = e + (f - e) * u, gh = g + (h - g) * u;
    double abcd = ab + (cd - ab) * v, efgh = ef + (gh - ef) * v;
    return (abcd + (efgh - abcd) * w) * 0.9;
}
static double fbm3(dv3 p, uint32_t seed) { return noise3(p, seed) * 0.7 + noise3(d3_scale(p, 2.13), seed + 17u) * 0.3; }

// --- The working mesh (double positions, per-face plane tags) ---------------------------------------------------

typedef struct FPoly {
    uint32_t start, n;
    uint16_t mat;
    uint8_t flag;
    uint64_t tag; // interior face: the key of the plane that made it (0: the input's surface)
} FPoly;

typedef struct FMesh {
    dv3* v;
    uint32_t nv, cv;
    uint32_t* loop;
    float (*uv)[2];
    uint32_t nl, cl, cuv;
    FPoly* poly;
    uint32_t np, cp;
    bool failed;
} FMesh;

static void fm_free(FMesh* m) {
    free(m->v);
    free(m->loop);
    free(m->uv);
    free(m->poly);
    memset(m, 0, sizeof *m);
}

static bool grow(void** p, uint32_t* cap, uint32_t need, size_t elem) {
    if (need <= *cap) return true;
    uint32_t c = *cap ? *cap : 16;
    while (c < need) c *= 2;
    void* n = realloc(*p, (size_t)c * elem);
    if (!n) return false;
    *p = n;
    *cap = c;
    return true;
}

static uint32_t fm_vert(FMesh* m, dv3 p) {
    if (!grow((void**)&m->v, &m->cv, m->nv + 1, sizeof *m->v)) {
        m->failed = true;
        return 0;
    }
    m->v[m->nv] = p;
    return m->nv++;
}

static void fm_poly(FMesh* m, const uint32_t* vi, const float (*uv)[2], uint32_t n, uint16_t mat, uint8_t flag, uint64_t tag) {
    if (n < 3) return;
    if (!grow((void**)&m->loop, &m->cl, m->nl + n, sizeof *m->loop) || !grow((void**)&m->uv, &m->cuv, m->nl + n, sizeof *m->uv)) {
        m->failed = true;
        return;
    }
    if (!grow((void**)&m->poly, &m->cp, m->np + 1, sizeof *m->poly)) {
        m->failed = true;
        return;
    }
    FPoly* p = &m->poly[m->np++];
    p->start = m->nl;
    p->n = n;
    p->mat = mat;
    p->flag = flag;
    p->tag = tag;
    for (uint32_t i = 0; i < n; i++) {
        m->loop[m->nl + i] = vi[i];
        m->uv[m->nl + i][0] = uv ? uv[i][0] : 0.0f;
        m->uv[m->nl + i][1] = uv ? uv[i][1] : 0.0f;
    }
    m->nl += n;
}

static void fm_from_mesh(FMesh* f, const Mesh* m) {
    memset(f, 0, sizeof *f);
    for (uint32_t i = 0; i < m->vert_count; i++) fm_vert(f, d3_from(m->co[i]));
    for (uint32_t fi = 0; fi < m->face_count; fi++) {
        uint32_t s = m->face_start[fi], n = m->face_size[fi];
        fm_poly(f, &m->loops[s], m->uv ? &m->uv[s] : NULL, n, m->face_mat ? m->face_mat[fi] : 0, m->fflag ? m->fflag[fi] : 0, 0);
    }
}

static dv3 fm_poly_normal(const FMesh* m, const FPoly* p) { // Newell
    dv3 n = d3(0, 0, 0);
    for (uint32_t i = 0; i < p->n; i++) {
        dv3 a = m->v[m->loop[p->start + i]], b = m->v[m->loop[p->start + (i + 1) % p->n]];
        n.x += (a.y - b.y) * (a.z + b.z);
        n.y += (a.z - b.z) * (a.x + b.x);
        n.z += (a.x - b.x) * (a.y + b.y);
    }
    return n; // twice the area times the unit normal
}

static double fm_volume(const FMesh* m, dv3* centroid) {
    double vol = 0.0;
    dv3 c = d3(0, 0, 0);
    for (uint32_t pi = 0; pi < m->np; pi++) {
        const FPoly* p = &m->poly[pi];
        dv3 a = m->v[m->loop[p->start]];
        for (uint32_t i = 1; i + 1 < p->n; i++) {
            dv3 b = m->v[m->loop[p->start + i]], cc = m->v[m->loop[p->start + i + 1]];
            double v6 = d3_dot(a, d3_cross(b, cc));
            vol += v6;
            c = d3_add(c, d3_scale(d3_add(d3_add(a, b), cc), v6));
        }
    }
    vol /= 6.0;
    if (centroid) *centroid = fabs(vol) > 1e-300 ? d3_scale(c, 1.0 / (24.0 * vol)) : d3(0, 0, 0);
    return vol;
}

static void fm_bounds(const FMesh* m, dv3* lo, dv3* hi) {
    *lo = d3(DBL_MAX, DBL_MAX, DBL_MAX);
    *hi = d3(-DBL_MAX, -DBL_MAX, -DBL_MAX);
    for (uint32_t i = 0; i < m->nv; i++) {
        *lo = d3_min(*lo, m->v[i]);
        *hi = d3_max(*hi, m->v[i]);
    }
    if (!m->nv) *lo = *hi = d3(0, 0, 0);
}

// --- Hash of directed edges (a << 32 | b) -> value -----------------------------------------------------------------

typedef struct EMap {
    uint64_t* key;
    uint32_t* val;
    uint32_t cap, count;
    uint32_t* used; // the slots filled since the last clear (clearing a big, mostly empty map touches only them)
    uint32_t nused, cused;
} EMap;

static void emap_mark(EMap* e, uint32_t s) {
    if (e->nused == e->cused) {
        uint32_t c = e->cused ? e->cused * 2 : 64;
        uint32_t* n = realloc(e->used, (size_t)c * sizeof *n);
        if (!n) {
            e->nused = UINT32_MAX; // lost track: the next clear clears everything
            return;
        }
        e->used = n;
        e->cused = c;
    }
    if (e->nused != UINT32_MAX) e->used[e->nused++] = s;
}

static bool emap_init(EMap* e, uint32_t n) {
    uint32_t cap = 16;
    while (cap < n * 2u + 8u) cap *= 2;
    e->key = malloc((size_t)cap * sizeof *e->key);
    e->val = malloc((size_t)cap * sizeof *e->val);
    if (!e->key || !e->val) {
        free(e->key);
        free(e->val);
        memset(e, 0, sizeof *e);
        return false;
    }
    memset(e->key, 0xff, (size_t)cap * sizeof *e->key);
    e->cap = cap;
    e->count = 0;
    e->used = NULL;
    e->nused = e->cused = 0;
    return true;
}
static void emap_free(EMap* e) {
    free(e->key);
    free(e->val);
    free(e->used);
    memset(e, 0, sizeof *e);
}
static inline uint32_t emap_slot(const EMap* e, uint64_t k) {
    uint64_t h = k * 0x9E3779B97F4A7C15ull;
    return (uint32_t)(h >> 32) & (e->cap - 1);
}
// Returns a pointer to the value (inserted with `init` when missing; *found says).
static uint32_t* emap_get(EMap* e, uint64_t k, uint32_t init, bool* found) {
    if ((e->count + 1) * 2 > e->cap) { // grow
        EMap n;
        if (!emap_init(&n, e->cap)) {
            if (found) *found = false;
            return NULL;
        }
        for (uint32_t i = 0; i < e->cap; i++)
            if (e->key[i] != UINT64_MAX) {
                uint32_t s = emap_slot(&n, e->key[i]);
                while (n.key[s] != UINT64_MAX) s = (s + 1) & (n.cap - 1);
                n.key[s] = e->key[i];
                n.val[s] = e->val[i];
                n.count++;
                emap_mark(&n, s);
            }
        emap_free(e);
        *e = n;
    }
    uint32_t s = emap_slot(e, k);
    while (e->key[s] != UINT64_MAX) {
        if (e->key[s] == k) {
            if (found) *found = true;
            return &e->val[s];
        }
        s = (s + 1) & (e->cap - 1);
    }
    e->key[s] = k;
    e->val[s] = init;
    e->count++;
    emap_mark(e, s);
    if (found) *found = false;
    return &e->val[s];
}
static const uint32_t* emap_find(const EMap* e, uint64_t k) {
    if (!e->cap) return NULL;
    uint32_t s = emap_slot(e, k);
    while (e->key[s] != UINT64_MAX) {
        if (e->key[s] == k) return &e->val[s];
        s = (s + 1) & (e->cap - 1);
    }
    return NULL;
}
static void emap_clear(EMap* e) {
    if (e->nused != UINT32_MAX && e->nused * 4u < e->cap)
        for (uint32_t i = 0; i < e->nused; i++) e->key[e->used[i]] = UINT64_MAX;
    else if (e->cap) memset(e->key, 0xff, (size_t)e->cap * sizeof *e->key);
    e->count = 0;
    e->nused = 0;
}

// --- Closing open meshes ---------------------------------------------------------------------------------------

// Boundary loops (edges used once) filled, or the sheet solidified when filling leaves no volume.
// LSD radix sort of 64-bit keys (16 bits a pass); tmp has n entries.
static void radix64(uint64_t* a, uint64_t* tmp, size_t n) {
    uint32_t* cnt = malloc(65536 * sizeof *cnt);
    if (!cnt) return;
    for (int pass = 0; pass < 4; pass++) {
        int sh = pass * 16;
        memset(cnt, 0, 65536 * sizeof *cnt);
        for (size_t i = 0; i < n; i++) cnt[(a[i] >> sh) & 0xffff]++;
        uint32_t sum = 0;
        for (int d = 0; d < 65536; d++) {
            uint32_t c = cnt[d];
            cnt[d] = sum;
            sum += c;
        }
        for (size_t i = 0; i < n; i++) tmp[cnt[(a[i] >> sh) & 0xffff]++] = a[i];
        uint64_t* t = a;
        a = tmp;
        tmp = t;
    }
    free(cnt); // four passes: the result is back in the caller's a
}

// Every edge used by exactly two faces (the usual case, decided fast by sorting the edges).
static bool fm_closed_fast(const FMesh* m) {
    size_t n = m->nl;
    uint64_t* k = malloc((n ? n : 1) * sizeof *k);
    uint64_t* t = malloc((n ? n : 1) * sizeof *t);
    if (!k || !t) {
        free(k);
        free(t);
        return false;
    }
    size_t w = 0;
    for (uint32_t pi = 0; pi < m->np; pi++) {
        const FPoly* p = &m->poly[pi];
        for (uint32_t i = 0; i < p->n; i++) {
            uint32_t a = m->loop[p->start + i], b = m->loop[p->start + (i + 1) % p->n];
            k[w++] = a < b ? (uint64_t)a << 32 | b : (uint64_t)b << 32 | a;
        }
    }
    radix64(k, t, w);
    bool closed = true;
    for (size_t i = 0; i < w && closed;) {
        size_t j = i;
        while (j < w && k[j] == k[i]) j++;
        closed = j - i == 2;
        i = j;
    }
    free(k);
    free(t);
    return closed;
}

static void fm_close(FMesh* m, double thickness, bool* was_closed) {
    *was_closed = true;
    if (fm_closed_fast(m)) return;
    EMap e;
    if (!emap_init(&e, m->nl)) return;
    for (uint32_t pi = 0; pi < m->np; pi++) {
        const FPoly* p = &m->poly[pi];
        for (uint32_t i = 0; i < p->n; i++) {
            uint32_t a = m->loop[p->start + i], b = m->loop[p->start + (i + 1) % p->n];
            uint32_t* c = emap_get(&e, (uint64_t)a << 32 | b, 0, NULL);
            if (c) (*c)++;
        }
    }
    // boundary half-edges a->b without b->a: the hole's loop runs b->a
    uint32_t* next = malloc((size_t)(m->nv ? m->nv : 1) * sizeof *next);
    uint16_t* mat = malloc((size_t)(m->nv ? m->nv : 1) * sizeof *mat);
    if (!next || !mat) {
        free(next);
        free(mat);
        emap_free(&e);
        return;
    }
    for (uint32_t i = 0; i < m->nv; i++) next[i] = UINT32_MAX;
    int boundary = 0;
    for (uint32_t pi = 0; pi < m->np; pi++) {
        const FPoly* p = &m->poly[pi];
        for (uint32_t i = 0; i < p->n; i++) {
            uint32_t a = m->loop[p->start + i], b = m->loop[p->start + (i + 1) % p->n];
            if (emap_find(&e, (uint64_t)b << 32 | a)) continue;
            next[b] = a;
            mat[b] = p->mat;
            boundary++;
        }
    }
    emap_free(&e);
    if (!boundary) {
        free(next);
        free(mat);
        return;
    }
    *was_closed = false;
    // try the fill (undone below for a sheet)
    uint32_t np0 = m->np, nl0 = m->nl;
    uint8_t* seen = calloc(m->nv ? m->nv : 1, 1);
    uint32_t* loopv = malloc((size_t)(m->nv ? m->nv : 1) * sizeof *loopv);
    if (seen && loopv) {
        for (uint32_t s = 0; s < m->nv; s++) {
            if (next[s] == UINT32_MAX || seen[s]) continue;
            uint32_t n = 0, v = s;
            while (v != UINT32_MAX && !seen[v] && n < m->nv) {
                seen[v] = 1;
                loopv[n++] = v;
                v = next[v];
            }
            if (n >= 3 && v == s) fm_poly(m, loopv, NULL, n, mat[s], 0, 0);
        }
    }
    free(seen);
    free(loopv);
    dv3 lo, hi;
    fm_bounds(m, &lo, &hi);
    dv3 ext = d3_sub(hi, lo);
    double box = (ext.x + 1e-9) * (ext.y + 1e-9) * (ext.z + 1e-9);
    double vol = fm_volume(m, NULL);
    if (fabs(vol) > 1e-3 * box) {
        free(next);
        free(mat);
        return;
    }
    // A sheet: undo the fill, solidify (the copy pushed back along the vertex normals, the rim joining them)
    m->np = np0;
    m->nl = nl0;
    uint32_t nv = m->nv;
    dv3* vn = calloc(nv ? nv : 1, sizeof *vn);
    if (!vn) {
        free(next);
        free(mat);
        return;
    }
    for (uint32_t pi = 0; pi < m->np; pi++) {
        dv3 n = d3_norm(fm_poly_normal(m, &m->poly[pi]));
        for (uint32_t i = 0; i < m->poly[pi].n; i++) {
            uint32_t v = m->loop[m->poly[pi].start + i];
            vn[v] = d3_add(vn[v], n);
        }
    }
    if (thickness <= 0.0) thickness = d3_len(ext) * 0.01;
    for (uint32_t i = 0; i < nv; i++) fm_vert(m, d3_sub(m->v[i], d3_scale(d3_norm(vn[i]), thickness)));
    uint32_t np = m->np;
    uint32_t tmp[64];
    float tuv[64][2];
    for (uint32_t pi = 0; pi < np; pi++) {
        FPoly p = m->poly[pi];
        uint32_t n = p.n;
        uint32_t* vv = n <= 64 ? tmp : malloc(n * sizeof *vv);
        float(*uu)[2] = n <= 64 ? tuv : malloc(n * sizeof *uu);
        if (!vv || !uu) break;
        for (uint32_t i = 0; i < n; i++) { // reversed
            vv[i] = m->loop[p.start + n - 1 - i] + nv;
            uu[i][0] = m->uv[p.start + n - 1 - i][0];
            uu[i][1] = m->uv[p.start + n - 1 - i][1];
        }
        fm_poly(m, vv, (const float(*)[2])uu, n, p.mat, p.flag, 0);
        if (vv != tmp) free(vv);
        if (uu != tuv) free(uu);
    }
    for (uint32_t b = 0; b < nv; b++) {
        if (next[b] == UINT32_MAX) continue;
        // next[b] = a: the surface's boundary half-edge a -> b; the rim runs b -> a on top, a' -> b' below
        uint32_t a = next[b];
        uint32_t rq[4] = { b, a, a + nv, b + nv };
        fm_poly(m, rq, NULL, 4, mat[b], 0, 0);
    }
    free(vn);
    free(next);
    free(mat);
}

// --- Inside test --------------------------------------------------------------------------------------------------

typedef struct Inside {
    RetopoSurface s;
    bool ok;
} Inside;

static bool inside_build(Inside* in, const FMesh* m) {
    memset(in, 0, sizeof *in);
    uint32_t nt = 0;
    for (uint32_t pi = 0; pi < m->np; pi++) nt += m->poly[pi].n - 2;
    vec3* p = malloc((size_t)(m->nv ? m->nv : 1) * sizeof *p);
    uint32_t(*t)[3] = malloc((size_t)(nt ? nt : 1) * sizeof *t);
    if (!p || !t) {
        free(p);
        free(t);
        return false;
    }
    for (uint32_t i = 0; i < m->nv; i++) p[i] = v3_from(m->v[i]);
    uint32_t k = 0;
    for (uint32_t pi = 0; pi < m->np; pi++) {
        const FPoly* q = &m->poly[pi];
        for (uint32_t i = 1; i + 1 < q->n; i++) {
            t[k][0] = m->loop[q->start];
            t[k][1] = m->loop[q->start + i];
            t[k][2] = m->loop[q->start + i + 1];
            k++;
        }
    }
    in->ok = retopo_surface_build_raw(&in->s, p, m->nv, (const uint32_t(*)[3])t, nt);
    free(p);
    free(t);
    return in->ok;
}

static void inside_free(Inside* in) {
    if (in->ok) retopo_surface_free(&in->s);
    in->ok = false;
}

// Inside a closed mesh: the first surface hit along three skewed rays is a back face (majority).
static bool inside_test(const Inside* in, dv3 p) {
    if (!in->ok) return false;
    static const float dirs[3][3] = { { 0.0123f, 0.0371f, 0.9992f }, { 0.9991f, 0.0219f, -0.0347f }, { -0.0293f, 0.9989f, 0.0361f } };
    int votes = 0;
    vec3 o = v3_from(p);
    for (int k = 0; k < 3; k++) {
        vec3 d = v3(dirs[k][0], dirs[k][1], dirs[k][2]), hit, n;
        uint32_t tri;
        float t = retopo_surface_ray(&in->s, o, d, &hit, &n, &tri);
        if (t >= 0.0f && v3_dot(n, d) > 0.0f) votes++;
        if (votes >= 2 || (k == 1 && votes == 0)) break;
    }
    return votes >= 2;
}

// --- Convex polytopes (the cells) -----------------------------------------------------------------------------------

typedef struct CFace {
    int start, n;     // into idx
    dv3 normal;       // outward, unit
    double d;         // normal . x <= d inside
    int site;         // the neighbour site (-1: the box)
    uint64_t tag;     // plane key (0: box)
} CFace;

typedef struct Cell {
    dv3* v;
    int nv, cv;
    int* idx;
    int ni, ci;
    CFace* f;
    int nf, cf;
} Cell;

static void cell_free(Cell* c) {
    free(c->v);
    free(c->idx);
    free(c->f);
    memset(c, 0, sizeof *c);
}

static bool cgrow(void** p, int* cap, int need, size_t elem) {
    if (need <= *cap) return true;
    int c = *cap ? *cap : 16;
    while (c < need) c *= 2;
    void* n = realloc(*p, (size_t)c * elem);
    if (!n) return false;
    *p = n;
    *cap = c;
    return true;
}

static void cell_box(Cell* c, dv3 lo, dv3 hi) {
    c->nv = c->ni = c->nf = 0;
    cgrow((void**)&c->v, &c->cv, 8, sizeof *c->v);
    cgrow((void**)&c->idx, &c->ci, 24, sizeof *c->idx);
    cgrow((void**)&c->f, &c->cf, 6, sizeof *c->f);
    for (int i = 0; i < 8; i++) c->v[i] = d3(i & 1 ? hi.x : lo.x, i & 2 ? hi.y : lo.y, i & 4 ? hi.z : lo.z);
    c->nv = 8;
    // faces CCW seen from outside
    static const int F[6][4] = { { 0, 4, 6, 2 }, { 1, 3, 7, 5 }, { 0, 1, 5, 4 }, { 2, 6, 7, 3 }, { 0, 2, 3, 1 }, { 4, 5, 7, 6 } };
    static const double N[6][3] = { { -1, 0, 0 }, { 1, 0, 0 }, { 0, -1, 0 }, { 0, 1, 0 }, { 0, 0, -1 }, { 0, 0, 1 } };
    for (int f = 0; f < 6; f++) {
        CFace* cf = &c->f[f];
        cf->start = c->ni;
        cf->n = 4;
        for (int k = 0; k < 4; k++) c->idx[c->ni++] = F[f][k];
        cf->normal = d3(N[f][0], N[f][1], N[f][2]);
        cf->d = d3_dot(cf->normal, c->v[F[f][0]]);
        cf->site = -1;
        cf->tag = 0;
    }
    c->nf = 6;
}

// Clips the cell by normal . x <= d (the new face gets site / tag). Scratch buffers come from s.
typedef struct ClipScratch {
    double* dist;
    int* remap;
    int cap;
    Cell tmp;
    int* newpts;
    int npts, cpts;
    int (*ekey)[3];
    int ne, ce;
} ClipScratch;

static void clip_scratch_free(ClipScratch* s) {
    free(s->dist);
    free(s->remap);
    cell_free(&s->tmp);
    free(s->newpts);
    free(s->ekey);
    memset(s, 0, sizeof *s);
}

static int edge_point(ClipScratch* s, Cell* out, const Cell* c, int a, int b) {
    int lo = a < b ? a : b, hi = a < b ? b : a;
    for (int i = 0; i < s->ne; i++)
        if (s->ekey[i][0] == lo && s->ekey[i][1] == hi) return s->ekey[i][2];
    double da = s->dist[a], db = s->dist[b];
    double t = da / (da - db);
    dv3 p = d3_lerp(c->v[a], c->v[b], t);
    if (!cgrow((void**)&out->v, &out->cv, out->nv + 1, sizeof *out->v)) return -1;
    int id = out->nv++;
    out->v[id] = p;
    if (!cgrow((void**)&s->ekey, &s->ce, s->ne + 1, sizeof *s->ekey)) return id;
    s->ekey[s->ne][0] = lo;
    s->ekey[s->ne][1] = hi;
    s->ekey[s->ne][2] = id;
    s->ne++;
    if (cgrow((void**)&s->newpts, &s->cpts, s->npts + 1, sizeof *s->newpts)) s->newpts[s->npts++] = id;
    return id;
}

// false: the cell became empty
static bool cell_clip(Cell* c, dv3 n, double d, int site, uint64_t tag, double eps, ClipScratch* s) {
    if (c->nv > s->cap) {
        int cap = s->cap ? s->cap : 64;
        while (cap < c->nv) cap *= 2;
        double* nd = realloc(s->dist, (size_t)cap * sizeof *nd);
        if (nd) s->dist = nd;
        int* nr = realloc(s->remap, (size_t)cap * sizeof *nr);
        if (nr) s->remap = nr;
        if (!nd || !nr) return true;
        s->cap = cap;
    }
    int out = 0, in = 0;
    for (int i = 0; i < c->nv; i++) {
        s->dist[i] = d3_dot(n, c->v[i]) - d;
        if (s->dist[i] > eps) out++;
        else in++;
    }
    if (!out) return true;
    if (!in) {
        c->nv = c->ni = c->nf = 0;
        return false;
    }
    Cell* o = &s->tmp;
    o->nv = o->ni = o->nf = 0;
    s->ne = 0;
    s->npts = 0;
    // kept vertices first (same order)
    for (int i = 0; i < c->nv; i++) {
        if (s->dist[i] > eps) {
            s->remap[i] = -1;
            continue;
        }
        cgrow((void**)&o->v, &o->cv, o->nv + 1, sizeof *o->v);
        s->remap[i] = o->nv;
        o->v[o->nv++] = c->v[i];
        if (s->dist[i] >= -eps && cgrow((void**)&s->newpts, &s->cpts, s->npts + 1, sizeof *s->newpts)) s->newpts[s->npts++] = s->remap[i];
    }
    // the new vertices index the old cell; edge_point writes into o (positions from c)
    for (int f = 0; f < c->nf; f++) {
        const CFace* cf = &c->f[f];
        int start = o->ni;
        for (int k = 0; k < cf->n; k++) {
            int a = c->idx[cf->start + k], b = c->idx[cf->start + (k + 1) % cf->n];
            bool ain = s->dist[a] <= eps, bin = s->dist[b] <= eps;
            if (ain) {
                cgrow((void**)&o->idx, &o->ci, o->ni + 1, sizeof *o->idx);
                o->idx[o->ni++] = s->remap[a];
            }
            if (ain != bin) {
                // a vertex on the plane is its own crossing
                int p;
                if (ain && s->dist[a] >= -eps) continue;
                if (bin && s->dist[b] >= -eps) continue;
                p = edge_point(s, o, c, a, b);
                if (p < 0) return true;
                cgrow((void**)&o->idx, &o->ci, o->ni + 1, sizeof *o->idx);
                o->idx[o->ni++] = p;
            }
        }
        int cnt = o->ni - start;
        if (cnt >= 3) {
            cgrow((void**)&o->f, &o->cf, o->nf + 1, sizeof *o->f);
            CFace* nf = &o->f[o->nf++];
            *nf = *cf;
            nf->start = start;
            nf->n = cnt;
        } else {
            o->ni = start;
        }
    }
    // the new face: its points around their centroid (convex)
    if (s->npts >= 3) {
        // dedupe
        int m = 0;
        for (int i = 0; i < s->npts; i++) {
            bool dup = false;
            for (int j = 0; j < m; j++) dup |= s->newpts[j] == s->newpts[i];
            if (!dup) s->newpts[m++] = s->newpts[i];
        }
        s->npts = m;
    }
    if (s->npts >= 3) {
        dv3 cen = d3(0, 0, 0);
        for (int i = 0; i < s->npts; i++) cen = d3_add(cen, o->v[s->newpts[i]]);
        cen = d3_scale(cen, 1.0 / s->npts);
        dv3 u = fabs(n.x) < 0.9 ? d3_norm(d3_cross(n, d3(1, 0, 0))) : d3_norm(d3_cross(n, d3(0, 1, 0)));
        dv3 w = d3_cross(n, u);
        double ang[512];
        int np = s->npts < 512 ? s->npts : 512;
        for (int i = 0; i < np; i++) {
            dv3 q = d3_sub(o->v[s->newpts[i]], cen);
            ang[i] = atan2(d3_dot(q, w), d3_dot(q, u));
        }
        for (int i = 1; i < np; i++) { // insertion sort
            double a = ang[i];
            int p = s->newpts[i], j = i - 1;
            while (j >= 0 && ang[j] > a) {
                ang[j + 1] = ang[j];
                s->newpts[j + 1] = s->newpts[j];
                j--;
            }
            ang[j + 1] = a;
            s->newpts[j + 1] = p;
        }
        cgrow((void**)&o->f, &o->cf, o->nf + 1, sizeof *o->f);
        cgrow((void**)&o->idx, &o->ci, o->ni + np, sizeof *o->idx);
        CFace* nf = &o->f[o->nf++];
        nf->start = o->ni;
        nf->n = np;
        for (int i = 0; i < np; i++) o->idx[o->ni++] = s->newpts[i];
        nf->normal = n;
        nf->d = d;
        nf->site = site;
        nf->tag = tag;
    }
    // swap
    Cell t = *c;
    *c = *o;
    *o = t;
    return c->nf >= 4;
}

// --- Sites grid -------------------------------------------------------------------------------------------------

typedef struct SiteGrid {
    dv3 lo;
    double cs;
    int nx, ny, nz;
    int* start; // nx*ny*nz + 1
    int* items;
} SiteGrid;

static bool sitegrid_build(SiteGrid* g, const dv3* p, int n, dv3 lo, dv3 hi) {
    memset(g, 0, sizeof *g);
    dv3 ext = d3_sub(hi, lo);
    double vol = (ext.x + 1e-12) * (ext.y + 1e-12) * (ext.z + 1e-12);
    g->cs = cbrt(vol / (n > 0 ? n : 1)) * 1.2;
    if (g->cs <= 0.0) g->cs = 1.0;
    g->lo = lo;
    g->nx = (int)(ext.x / g->cs) + 1;
    g->ny = (int)(ext.y / g->cs) + 1;
    g->nz = (int)(ext.z / g->cs) + 1;
    while ((double)g->nx * g->ny * g->nz > 8.0 * n + 64) {
        g->cs *= 1.25;
        g->nx = (int)(ext.x / g->cs) + 1;
        g->ny = (int)(ext.y / g->cs) + 1;
        g->nz = (int)(ext.z / g->cs) + 1;
    }
    size_t cells = (size_t)g->nx * g->ny * g->nz;
    g->start = calloc(cells + 1, sizeof *g->start);
    g->items = malloc((size_t)(n ? n : 1) * sizeof *g->items);
    int* cellof = malloc((size_t)(n ? n : 1) * sizeof *cellof);
    if (!g->start || !g->items || !cellof) {
        free(cellof);
        return false;
    }
    for (int i = 0; i < n; i++) {
        int x = (int)((p[i].x - lo.x) / g->cs), y = (int)((p[i].y - lo.y) / g->cs), z = (int)((p[i].z - lo.z) / g->cs);
        x = x < 0 ? 0 : (x >= g->nx ? g->nx - 1 : x);
        y = y < 0 ? 0 : (y >= g->ny ? g->ny - 1 : y);
        z = z < 0 ? 0 : (z >= g->nz ? g->nz - 1 : z);
        cellof[i] = (z * g->ny + y) * g->nx + x;
        g->start[cellof[i] + 1]++;
    }
    for (size_t c = 0; c < cells; c++) g->start[c + 1] += g->start[c];
    int* fill = malloc((cells + 1) * sizeof *fill);
    if (!fill) {
        free(cellof);
        return false;
    }
    memcpy(fill, g->start, (cells + 1) * sizeof *fill);
    for (int i = 0; i < n; i++) g->items[fill[cellof[i]]++] = i;
    free(fill);
    free(cellof);
    return true;
}

static void sitegrid_free(SiteGrid* g) {
    free(g->start);
    free(g->items);
    memset(g, 0, sizeof *g);
}

// --- Polygon grid (the input's faces by their bounds) -------------------------------------------------------------

typedef struct PolyGrid {
    dv3 lo;
    double cs;
    int nx, ny, nz;
    uint32_t* start;
    uint32_t* items;
    dv3 *plo, *phi;
} PolyGrid;

static void polygrid_free(PolyGrid* g) {
    free(g->start);
    free(g->items);
    free(g->plo);
    free(g->phi);
    memset(g, 0, sizeof *g);
}

static bool polygrid_build(PolyGrid* g, const FMesh* m, double cell_size) {
    memset(g, 0, sizeof *g);
    dv3 lo, hi;
    fm_bounds(m, &lo, &hi);
    g->lo = lo;
    dv3 ext = d3_sub(hi, lo);
    g->cs = cell_size > 0 ? cell_size : 1.0;
    for (;;) {
        g->nx = (int)(ext.x / g->cs) + 1;
        g->ny = (int)(ext.y / g->cs) + 1;
        g->nz = (int)(ext.z / g->cs) + 1;
        if ((double)g->nx * g->ny * g->nz <= 4.0 * m->np + 4096) break;
        g->cs *= 1.3;
    }
    size_t cells = (size_t)g->nx * g->ny * g->nz;
    g->plo = malloc((size_t)(m->np ? m->np : 1) * sizeof *g->plo);
    g->phi = malloc((size_t)(m->np ? m->np : 1) * sizeof *g->phi);
    g->start = calloc(cells + 1, sizeof *g->start);
    if (!g->plo || !g->phi || !g->start) return false;
    size_t total = 0;
    for (uint32_t pi = 0; pi < m->np; pi++) {
        const FPoly* p = &m->poly[pi];
        dv3 a = d3(DBL_MAX, DBL_MAX, DBL_MAX), b = d3(-DBL_MAX, -DBL_MAX, -DBL_MAX);
        for (uint32_t i = 0; i < p->n; i++) {
            a = d3_min(a, m->v[m->loop[p->start + i]]);
            b = d3_max(b, m->v[m->loop[p->start + i]]);
        }
        g->plo[pi] = a;
        g->phi[pi] = b;
        int x0 = (int)((a.x - lo.x) / g->cs), x1 = (int)((b.x - lo.x) / g->cs);
        int y0 = (int)((a.y - lo.y) / g->cs), y1 = (int)((b.y - lo.y) / g->cs);
        int z0 = (int)((a.z - lo.z) / g->cs), z1 = (int)((b.z - lo.z) / g->cs);
        if (x1 >= g->nx) x1 = g->nx - 1;
        if (y1 >= g->ny) y1 = g->ny - 1;
        if (z1 >= g->nz) z1 = g->nz - 1;
        for (int z = z0; z <= z1; z++)
            for (int y = y0; y <= y1; y++)
                for (int x = x0; x <= x1; x++) {
                    g->start[(size_t)(z * g->ny + y) * g->nx + x + 1]++;
                    total++;
                }
    }
    for (size_t c = 0; c < cells; c++) g->start[c + 1] += g->start[c];
    g->items = malloc((total ? total : 1) * sizeof *g->items);
    uint32_t* fill = malloc((cells + 1) * sizeof *fill);
    if (!g->items || !fill) {
        free(fill);
        return false;
    }
    memcpy(fill, g->start, (cells + 1) * sizeof *fill);
    for (uint32_t pi = 0; pi < m->np; pi++) {
        dv3 a = g->plo[pi], b = g->phi[pi];
        int x0 = (int)((a.x - lo.x) / g->cs), x1 = (int)((b.x - lo.x) / g->cs);
        int y0 = (int)((a.y - lo.y) / g->cs), y1 = (int)((b.y - lo.y) / g->cs);
        int z0 = (int)((a.z - lo.z) / g->cs), z1 = (int)((b.z - lo.z) / g->cs);
        if (x1 >= g->nx) x1 = g->nx - 1;
        if (y1 >= g->ny) y1 = g->ny - 1;
        if (z1 >= g->nz) z1 = g->nz - 1;
        for (int z = z0; z <= z1; z++)
            for (int y = y0; y <= y1; y++)
                for (int x = x0; x <= x1; x++) g->items[fill[(size_t)(z * g->ny + y) * g->nx + x]++] = pi;
    }
    free(fill);
    return true;
}

// --- 2D polygon triangulation with holes ---------------------------------------------------------------------------

typedef struct P2 {
    double x, y;
} P2;

static double area2(const P2* p, const int* idx, int n) {
    double a = 0.0;
    for (int i = 0; i < n; i++) {
        P2 u = p[idx[i]], v = p[idx[(i + 1) % n]];
        a += u.x * v.y - v.x * u.y;
    }
    return a * 0.5;
}

static bool point_in_poly2(const P2* p, const int* idx, int n, P2 q) {
    bool in = false;
    for (int i = 0, j = n - 1; i < n; j = i++) {
        P2 a = p[idx[i]], b = p[idx[j]];
        if ((a.y > q.y) != (b.y > q.y) && q.x < (b.x - a.x) * (q.y - a.y) / (b.y - a.y) + a.x) in = !in;
    }
    return in;
}

static inline double cross2(P2 a, P2 b, P2 c) { return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x); }

static bool in_tri2(P2 a, P2 b, P2 c, P2 p) {
    return cross2(a, b, p) >= 0 && cross2(b, c, p) >= 0 && cross2(c, a, p) >= 0;
}

// Merges the holes into the outer loop through bridges (Eberly), in place: *ring (malloc'd) becomes one polygon.
static int bridge_holes(const P2* p, int** ring, int n, int** holes, const int* hn, int nh) {
    int* r = *ring;
    // holes by their rightmost x, largest first
    int order[256];
    int count = nh < 256 ? nh : 256;
    double maxx[256];
    for (int h = 0; h < count; h++) {
        order[h] = h;
        maxx[h] = -DBL_MAX;
        for (int i = 0; i < hn[h]; i++)
            if (p[holes[h][i]].x > maxx[h]) maxx[h] = p[holes[h][i]].x;
    }
    for (int i = 1; i < count; i++) {
        int o = order[i];
        int j = i - 1;
        while (j >= 0 && maxx[order[j]] < maxx[o]) {
            order[j + 1] = order[j];
            j--;
        }
        order[j + 1] = o;
    }
    for (int k = 0; k < count; k++) {
        int h = order[k];
        int m = 0;
        for (int i = 1; i < hn[h]; i++)
            if (p[holes[h][i]].x > p[holes[h][m]].x) m = i;
        P2 M = p[holes[h][m]];
        // nearest edge hit by the ray +x from M
        double best = DBL_MAX;
        int bi = -1;
        for (int i = 0; i < n; i++) {
            P2 a = p[r[i]], b = p[r[(i + 1) % n]];
            if (a.y == b.y) continue;
            double t = (M.y - a.y) / (b.y - a.y);
            if (t < 0 || t > 1) continue;
            double x = a.x + t * (b.x - a.x);
            if (x >= M.x && x - M.x < best) {
                best = x - M.x;
                bi = a.x > b.x ? i : (i + 1) % n; // the edge's endpoint farther right
            }
        }
        if (bi < 0) { // no edge to the right: the nearest vertex
            double bd = DBL_MAX;
            for (int i = 0; i < n; i++) {
                double dx = p[r[i]].x - M.x, dy = p[r[i]].y - M.y, dd = dx * dx + dy * dy;
                if (dd < bd) {
                    bd = dd;
                    bi = i;
                }
            }
        } else {
            // a reflex vertex inside the triangle (M, I, P) is a better (visible) candidate: the one closest in angle
            P2 I = { M.x + best, M.y };
            P2 P = p[r[bi]];
            double bestang = DBL_MAX;
            int cand = bi;
            for (int i = 0; i < n; i++) {
                P2 q = p[r[i]];
                if (r[i] == r[bi]) continue;
                P2 prev = p[r[(i + n - 1) % n]], next = p[r[(i + 1) % n]];
                if (cross2(prev, q, next) > 0) continue; // convex (CCW outer)
                bool inside = P.y > M.y ? in_tri2(M, I, P, q) : in_tri2(M, P, I, q);
                if (!inside) continue;
                double ang = fabs(atan2(q.y - M.y, q.x - M.x));
                if (ang < bestang) {
                    bestang = ang;
                    cand = i;
                }
            }
            bi = cand;
        }
        // splice: ... r[bi], hole[m], hole[m+1] ... hole[m], r[bi], ...
        int hn2 = hn[h];
        int* nr = malloc((size_t)(n + hn2 + 2) * sizeof *nr);
        if (!nr) return n;
        int w = 0;
        for (int i = 0; i <= bi; i++) nr[w++] = r[i];
        for (int i = 0; i <= hn2; i++) nr[w++] = holes[h][(m + i) % hn2];
        nr[w++] = r[bi];
        for (int i = bi + 1; i < n; i++) nr[w++] = r[i];
        free(r);
        r = nr;
        n = w;
    }
    *ring = r;
    return n;
}

// Ear clipping of a CCW polygon (indices into p): triangles appended to tris (3 per), returns the count.
static int ear_clip(const P2* p, int* ring, int n, int* tris) {
    int nt = 0;
    int guard = 0;
    while (n > 3 && guard < 100000) {
        guard++;
        bool cut = false;
        // ears with a real corner first: a tip on a straight run (the interior edges' points) would leave a flat
        // triangle and a diagonal along the edge, which the face on the other side of it does not have
        for (int flat = 0; flat < 2 && !cut; flat++)
        for (int i = 0; i < n && !cut; i++) {
            int ia = ring[(i + n - 1) % n], ib = ring[i], ic = ring[(i + 1) % n];
            P2 a = p[ia], b = p[ib], c = p[ic];
            double cr = cross2(a, b, c);
            if (cr <= 0) continue;
            if (!flat) {
                double la = hypot(b.x - a.x, b.y - a.y), lc = hypot(c.x - b.x, c.y - b.y);
                if (cr <= 1e-5 * la * lc) continue;
            }
            bool ear = true;
            for (int k = 0; k < n && ear; k++) {
                int iv = ring[k];
                if (iv == ia || iv == ib || iv == ic) continue;
                P2 q = p[iv];
                if ((q.x == a.x && q.y == a.y) || (q.x == b.x && q.y == b.y) || (q.x == c.x && q.y == c.y)) continue;
                if (in_tri2(a, b, c, q)) ear = false;
            }
            if (!ear) continue;
            tris[nt * 3] = ia;
            tris[nt * 3 + 1] = ib;
            tris[nt * 3 + 2] = ic;
            nt++;
            memmove(&ring[i], &ring[i + 1], (size_t)(n - i - 1) * sizeof *ring);
            n--;
            cut = true;
        }
        if (!cut) { // degenerate: clip the most convex corner anyway
            int bi = 0;
            double bc = -DBL_MAX;
            for (int i = 0; i < n; i++) {
                double c = cross2(p[ring[(i + n - 1) % n]], p[ring[i]], p[ring[(i + 1) % n]]);
                if (c > bc) {
                    bc = c;
                    bi = i;
                }
            }
            { // even a flat one: the ring stays closed
                tris[nt * 3] = ring[(bi + n - 1) % n];
                tris[nt * 3 + 1] = ring[bi];
                tris[nt * 3 + 2] = ring[(bi + 1) % n];
                nt++;
            }
            memmove(&ring[bi], &ring[bi + 1], (size_t)(n - bi - 1) * sizeof *ring);
            n--;
        }
    }
    if (n == 3) {
        tris[nt * 3] = ring[0];
        tris[nt * 3 + 1] = ring[1];
        tris[nt * 3 + 2] = ring[2];
        nt++;
    }
    return nt;
}

// --- Per cell ------------------------------------------------------------------------------------------------------

typedef struct LVert {
    dv3 p;
    int t0, t1;      // cell faces the vertex lies on (-1)
    int corner;      // cell vertex it is (-1)
    uint8_t moved;   // 1: displaced by the edge noise, 2: interior noise
} LVert;

typedef struct LPoly {
    int start, n;
    uint16_t mat;
    uint8_t flag;
    uint64_t tag;
} LPoly;

typedef struct LCorner {
    int v;
    float uv[2];
} LCorner;

typedef struct Ctx Ctx;

typedef struct Work {
    // local mesh
    LVert* v;
    uint32_t nv, cv;
    LPoly* p;
    uint32_t np, cp;
    LCorner* c;
    uint32_t nc, cc;
    LPoly* p2;
    uint32_t cp2;
    LCorner* c2;
    uint32_t cc2;
    int* map;        // input vertex -> local (stamped)
    uint32_t* stamp;
    uint32_t stamp_cur;
    uint32_t* pstamp; // polygons seen in the grid query
    EMap em;
    ClipScratch cs;
    Cell cell;
    // caps
    int* cornerv;    // cell vertex -> local vertex
    int ccorner;
    int8_t* cinside; // cell vertex inside (-1 unknown)
    int cci;
    double* dist;    // clip_local
    uint32_t cdist;
    uint8_t* vin;     // vertex inside every plane of the cell
    uint32_t cvin;
    LPoly* kp;        // polygons kept out of the clipping
    uint32_t ckp;
    LCorner* kc;
    uint32_t ckc;
    volatile int32_t busy; // taken by a running job
} Work;

struct Ctx {
    const FMesh* in;
    const FractureSettings* fs;
    const dv3* sites;
    int nsites;
    SiteGrid sg;
    PolyGrid pg;
    Inside inside;
    dv3 lo, hi;     // the box of the cells
    double size;    // mean piece size
    double eps;
    uint16_t interior;
    uint64_t pass;  // plane keys of this fracture
    uint32_t seed;
    double noise_amp, edge_amp, noise_freq, detail;
    float uv_scale;
    FMesh* out;     // pieces per site: out[site * MAXI + island]... gathered after
    // per cell results
    FMesh** cell_pieces;
    int* cell_piece_count;
    int failed_faces;
    int task_id;
    volatile int32_t done;
    Work* works;   // one per thread slot
    int nworks;
    volatile int32_t next_work;
};

static void work_free(Work* w) {
    free(w->v);
    free(w->p);
    free(w->c);
    free(w->p2);
    free(w->c2);
    free(w->map);
    free(w->stamp);
    free(w->pstamp);
    emap_free(&w->em);
    clip_scratch_free(&w->cs);
    cell_free(&w->cell);
    free(w->cornerv);
    free(w->cinside);
    free(w->dist);
    free(w->vin);
    free(w->kp);
    free(w->kc);
    memset(w, 0, sizeof *w);
}

static uint64_t plane_key(uint64_t pass, int a, int b) {
    int lo = a < b ? a : b, hi = a < b ? b : a;
    return pass << 40 | (uint64_t)lo << 20 | (uint64_t)hi;
}

// The cell of site i into w->cell. False when empty.
static bool build_cell(Ctx* c, Work* w, int i) {
    cell_box(&w->cell, c->lo, c->hi);
    dv3 p = c->sites[i];
    const SiteGrid* g = &c->sg;
    int cx = (int)((p.x - g->lo.x) / g->cs), cy = (int)((p.y - g->lo.y) / g->cs), cz = (int)((p.z - g->lo.z) / g->cs);
    double half_margin = c->fs->margin * 0.5;
    int maxr = g->nx > g->ny ? g->nx : g->ny;
    if (g->nz > maxr) maxr = g->nz;
    int buf_cap = 0, nb = 0;
    int* buf = NULL;
    double* bd = NULL;
    for (int r = 0; r <= maxr; r++) {
        nb = 0;
        for (int z = cz - r; z <= cz + r; z++) {
            if (z < 0 || z >= g->nz) continue;
            for (int y = cy - r; y <= cy + r; y++) {
                if (y < 0 || y >= g->ny) continue;
                for (int x = cx - r; x <= cx + r; x++) {
                    if (x < 0 || x >= g->nx) continue;
                    if (abs(x - cx) != r && abs(y - cy) != r && abs(z - cz) != r) continue;
                    int cell = (z * g->ny + y) * g->nx + x;
                    for (int k = g->start[cell]; k < g->start[cell + 1]; k++) {
                        int j = g->items[k];
                        if (j == i) continue;
                        if (nb >= buf_cap) {
                            buf_cap = buf_cap ? buf_cap * 2 : 64;
                            buf = realloc(buf, (size_t)buf_cap * sizeof *buf);
                            bd = realloc(bd, (size_t)buf_cap * sizeof *bd);
                        }
                        buf[nb] = j;
                        dv3 q = d3_sub(c->sites[j], p);
                        bd[nb] = d3_dot(q, q);
                        nb++;
                    }
                }
            }
        }
        // nearest first
        for (int a = 1; a < nb; a++) {
            int bj = buf[a];
            double dd = bd[a];
            int k = a - 1;
            while (k >= 0 && bd[k] > dd) {
                buf[k + 1] = buf[k];
                bd[k + 1] = bd[k];
                k--;
            }
            buf[k + 1] = bj;
            bd[k + 1] = dd;
        }
        for (int a = 0; a < nb; a++) {
            int j = buf[a];
            // the bisector, computed from the lower site so both cells get the same plane
            int lo = i < j ? i : j, hi = i < j ? j : i;
            dv3 n0 = d3_norm(d3_sub(c->sites[hi], c->sites[lo]));
            double d0 = d3_dot(n0, d3_scale(d3_add(c->sites[lo], c->sites[hi]), 0.5));
            dv3 n = i == lo ? n0 : d3_scale(n0, -1.0);
            double d = (i == lo ? d0 : -d0) - half_margin;
            if (!cell_clip(&w->cell, n, d, j, plane_key(c->pass, i, j), c->eps, &w->cs)) {
                free(buf);
                free(bd);
                return false;
            }
        }
        // security radius: every site closer than r * cs was seen
        double maxd = 0.0;
        for (int k = 0; k < w->cell.nv; k++) {
            dv3 q = d3_sub(w->cell.v[k], p);
            double dd = d3_dot(q, q);
            if (dd > maxd) maxd = dd;
        }
        double covered = r * g->cs;
        if (4.0 * maxd <= covered * covered) break;
    }
    free(buf);
    free(bd);
    return w->cell.nf >= 4;
}

static int lv_add(Work* w, dv3 p, int t0, int t1) {
    if (!grow((void**)&w->v, &w->cv, w->nv + 1, sizeof *w->v)) return -1;
    LVert* v = &w->v[w->nv];
    v->p = p;
    v->t0 = t0;
    v->t1 = t1;
    v->corner = -1;
    v->moved = 0;
    return (int)w->nv++;
}

static inline bool lv_has(const LVert* v, int t) { return t >= 0 && (v->t0 == t || v->t1 == t); }

// Clips the local mesh by cell face k (normal . x <= d).
static bool clip_local(Ctx* c, Work* w, int k) {
    const CFace* f = &w->cell.f[k];
    dv3 n = f->normal;
    double d = f->d;
    if (!grow((void**)&w->dist, &w->cdist, w->nv + 1, sizeof *w->dist)) return false;
    double* dist = w->dist; // the vertices made below are not read in this pass
    bool any_out = false;
    for (uint32_t i = 0; i < w->nv; i++) {
        dist[i] = d3_dot(n, w->v[i].p) - d;
        any_out |= dist[i] >= 0.0;
    }
    if (!any_out) {
        return true;
    }
    emap_clear(&w->em);
    uint32_t np2 = 0, nc2 = 0;
    for (uint32_t pi = 0; pi < w->np; pi++) {
        const LPoly* p = &w->p[pi];
        int ins = 0;
        for (int i = 0; i < p->n; i++) ins += dist[w->c[p->start + i].v] < 0.0;
        if (ins == 0) continue;
        if (!grow((void**)&w->p2, &w->cp2, np2 + 1, sizeof *w->p2) ||
            !grow((void**)&w->c2, &w->cc2, nc2 + (uint32_t)p->n * 2 + 2, sizeof *w->c2)) {
                        return false;
        }
        LPoly* q = &w->p2[np2];
        *q = *p;
        q->start = (int)nc2;
        if (ins == p->n) {
            memcpy(&w->c2[nc2], &w->c[p->start], (size_t)p->n * sizeof *w->c2);
            nc2 += (uint32_t)p->n;
            np2++;
            continue;
        }
        int cnt = 0;
        for (int i = 0; i < p->n; i++) {
            LCorner a = w->c[p->start + i], b = w->c[p->start + (i + 1) % p->n];
            double da = dist[a.v], db = dist[b.v];
            bool ain = da < 0.0, bin = db < 0.0;
            if (ain) w->c2[nc2 + cnt++] = a;
            if (ain != bin) {
                int lo = a.v < b.v ? a.v : b.v, hi = a.v < b.v ? b.v : a.v;
                bool found;
                uint32_t* slot = emap_get(&w->em, (uint64_t)(uint32_t)lo << 32 | (uint32_t)hi, 0, &found);
                if (!slot) {
                    return false;
                }
                double t = da / (da - db);
                if (!found) {
                    const LVert* va = &w->v[a.v];
                    const LVert* vb = &w->v[b.v];
                    int common = lv_has(vb, va->t0) ? va->t0 : (lv_has(vb, va->t1) ? va->t1 : -1);
                    int nv = lv_add(w, d3_lerp(va->p, vb->p, t), k, common);
                    if (nv < 0) {
                        return false;
                    }
                    *slot = (uint32_t)nv;
                }
                LCorner x;
                x.v = (int)*slot;
                x.uv[0] = a.uv[0] + (b.uv[0] - a.uv[0]) * (float)t;
                x.uv[1] = a.uv[1] + (b.uv[1] - a.uv[1]) * (float)t;
                w->c2[nc2 + cnt++] = x;
            }
        }
        if (cnt >= 3) {
            q->n = cnt;
            nc2 += (uint32_t)cnt;
            np2++;
        }
    }
    // swap
    LPoly* tp = w->p;
    uint32_t tcp = w->cp;
    w->p = w->p2;
    w->cp = w->cp2;
    w->p2 = tp;
    w->cp2 = tcp;
    LCorner* tc = w->c;
    uint32_t tcc = w->cc;
    w->c = w->c2;
    w->cc = w->cc2;
    w->c2 = tc;
    w->cc2 = tcc;
    w->np = np2;
    w->nc = nc2;
    return true;
}

static void emit_poly(Work* w, const int* vi, const float (*uv)[2], int n, uint16_t mat, uint8_t flag, uint64_t tag) {
    if (!grow((void**)&w->p, &w->cp, w->np + 1, sizeof *w->p) || !grow((void**)&w->c, &w->cc, w->nc + (uint32_t)n, sizeof *w->c))
        return;
    LPoly* p = &w->p[w->np++];
    p->start = (int)w->nc;
    p->n = n;
    p->mat = mat;
    p->flag = flag;
    p->tag = tag;
    for (int i = 0; i < n; i++) {
        w->c[w->nc].v = vi[i];
        w->c[w->nc].uv[0] = uv ? uv[i][0] : 0.0f;
        w->c[w->nc].uv[1] = uv ? uv[i][1] : 0.0f;
        w->nc++;
    }
}

static int corner_vert(Ctx* c, Work* w, int cv) {
    if (w->cornerv[cv] >= 0) return w->cornerv[cv];
    int v = lv_add(w, w->cell.v[cv], -1, -1);
    if (v >= 0) w->v[v].corner = cv;
    w->cornerv[cv] = v;
    (void)c;
    return v;
}

static bool corner_inside(Ctx* c, Work* w, int cv) {
    if (w->cinside[cv] < 0) w->cinside[cv] = inside_test(&c->inside, w->cell.v[cv]) ? 1 : 0;
    return w->cinside[cv] == 1;
}

// Interior points along a cell edge between two local vertices (shared by the two faces of the piece using it).
typedef struct EdgeSplits {
    EMap map;   // (min, max) -> first index into pts
    EMap seg;   // the directed boundary segments along the cell's edges (only those get points)
    int* pts;   // per entry: count, then the vertices from min to max
    int np, cp;
} EdgeSplits;

static void edge_splits_path(Ctx* c, Work* w, EdgeSplits* es, int a, int b, int* out, int* nout, int cap) {
    *nout = 0;
    if (c->edge_amp <= 0.0 || a == b) return;
    int lo = a < b ? a : b, hi = a < b ? b : a;
    bool found;
    uint32_t* slot = emap_get(&es->map, (uint64_t)(uint32_t)lo << 32 | (uint32_t)hi, 0, &found);
    if (!slot) return;
    if (!found) {
        dv3 pa = w->v[lo].p, pb = w->v[hi].p;
        double len = d3_len(d3_sub(pb, pa));
        int k = (int)(len / c->detail);
        if (k > 64) k = 64;
        if (!cgrow((void**)&es->pts, &es->cp, es->np + k + 1, sizeof *es->pts)) return;
        *slot = (uint32_t)es->np;
        es->pts[es->np++] = k;
        for (int i = 1; i <= k; i++) {
            int t0 = w->v[lo].t0 >= 0 && lv_has(&w->v[hi], w->v[lo].t0) ? w->v[lo].t0 : -1;
            int v = lv_add(w, d3_lerp(pa, pb, (double)i / (k + 1)), t0, -1);
            es->pts[es->np++] = v;
            if (v >= 0) w->v[v].moved = 1;
        }
    }
    int base = (int)*slot, k = es->pts[base];
    for (int i = 0; i < k && *nout < cap; i++) out[(*nout)++] = es->pts[base + 1 + (lo == a ? i : k - 1 - i)];
}

// The interior faces on cell face k: chains of the cut + the face's boundary between them.
typedef struct CapEdge {
    int face, from, to;
} CapEdge;

static int capedge_cmp(const void* a, const void* b) {
    const CapEdge *x = a, *y = b;
    if (x->face != y->face) return x->face < y->face ? -1 : 1;
    if (x->from != y->from) return x->from < y->from ? -1 : 1;
    return (x->to > y->to) - (x->to < y->to);
}

typedef struct Ring {
    int* v;   // local vertices
    int n, cap;
    double area;
} Ring;

static void ring_push(Ring* r, int v) {
    if (r->n >= r->cap) {
        int c = r->cap ? r->cap * 2 : 32;
        int* nv = realloc(r->v, (size_t)c * sizeof *nv);
        if (!nv) return;
        r->v = nv;
        r->cap = c;
    }
    r->v[r->n++] = v;
}

// The points between two consecutive boundary vertices of a cap (edge noise), then b.
static void ring_step(Ctx* c, Work* w, EdgeSplits* es, Ring* r, int a, int b) {
    (void)w; // the edge noise points come after the triangulation (insert_edge_points)
    if (c->edge_amp > 0.0) emap_get(&es->seg, (uint64_t)(uint32_t)a << 32 | (uint32_t)b, 1, NULL);
    ring_push(r, b);
}

// Refines (edges longer than the detail, boundary edges kept) and displaces a triangulated cap along its normal,
// fading to nothing at its boundary. Takes and returns tris (malloc'd, 3 per triangle).
static int* cap_noise(Ctx* c, Work* w, int* tris, int* ntp, dv3 normal, const Ring* rings, int nrings) {
    int nt = *ntp;
    if (c->noise_amp <= 0.0) return tris;
    EMap bnd, mid;
    if (!emap_init(&bnd, 64)) return tris;
    if (!emap_init(&mid, 64)) {
        emap_free(&bnd);
        return tris;
    }
    for (int r = 0; r < nrings; r++)
        for (int i = 0; i < rings[r].n; i++) {
            int a = rings[r].v[i], b = rings[r].v[(i + 1) % rings[r].n];
            int lo = a < b ? a : b, hi = a < b ? b : a;
            emap_get(&bnd, (uint64_t)(uint32_t)lo << 32 | (uint32_t)hi, 1, NULL);
        }
    double L = c->detail;
    int first_new = (int)w->nv;
    for (int round = 0; round < 6; round++) {
        emap_clear(&mid);
        int marked = 0;
        for (int t = 0; t < nt; t++)
            for (int e = 0; e < 3; e++) {
                int a = tris[t * 3 + e], b = tris[t * 3 + (e + 1) % 3];
                int lo = a < b ? a : b, hi = a < b ? b : a;
                uint64_t key = (uint64_t)(uint32_t)lo << 32 | (uint32_t)hi;
                if (emap_find(&bnd, key) || emap_find(&mid, key)) continue;
                dv3 pa = w->v[a].p, pb = w->v[b].p;
                if (d3_len(d3_sub(pa, pb)) <= L) continue;
                int v = lv_add(w, d3_scale(d3_add(pa, pb), 0.5), -1, -1);
                if (v < 0) continue;
                w->v[v].moved = 2;
                emap_get(&mid, key, (uint32_t)v, NULL);
                marked++;
            }
        if (!marked) break;
        int* out = malloc((size_t)nt * 4 * 3 * sizeof *out);
        if (!out) break;
        int k = 0;
#define T3(a, b, cc) (out[k * 3] = (a), out[k * 3 + 1] = (b), out[k * 3 + 2] = (cc), k++)
        for (int t = 0; t < nt; t++) {
            int vv[3] = { tris[t * 3], tris[t * 3 + 1], tris[t * 3 + 2] }, m[3], cnt = 0;
            for (int e = 0; e < 3; e++) {
                int a = vv[e], b = vv[(e + 1) % 3];
                int lo = a < b ? a : b, hi = a < b ? b : a;
                const uint32_t* s = emap_find(&mid, (uint64_t)(uint32_t)lo << 32 | (uint32_t)hi);
                m[e] = s ? (int)*s : -1;
                cnt += s != NULL;
            }
            if (cnt == 0) T3(vv[0], vv[1], vv[2]);
            else if (cnt == 3) {
                T3(vv[0], m[0], m[2]);
                T3(m[0], vv[1], m[1]);
                T3(m[2], m[1], vv[2]);
                T3(m[0], m[1], m[2]);
            } else if (cnt == 1) {
                int e = m[0] >= 0 ? 0 : (m[1] >= 0 ? 1 : 2);
                T3(vv[e], m[e], vv[(e + 2) % 3]);
                T3(m[e], vv[(e + 1) % 3], vv[(e + 2) % 3]);
            } else {
                int e = m[0] < 0 ? 0 : (m[1] < 0 ? 1 : 2); // the edge left whole: a -> b
                int a = vv[e], b = vv[(e + 1) % 3], cc = vv[(e + 2) % 3];
                int mb = m[(e + 1) % 3], mc = m[(e + 2) % 3]; // on b-c and on c-a
                T3(mb, cc, mc);
                T3(a, b, mb);
                T3(a, mb, mc);
            }
        }
#undef T3
        free(tris);
        tris = out;
        nt = k;
    }
    // distance to the boundary along the refined triangles (a few relaxations: the fade is short)
    double fadew = c->size * 0.25;
    int nnew = (int)w->nv - first_new;
    double* dist = nnew > 0 ? malloc((size_t)nnew * sizeof *dist) : NULL;
    if (dist) {
        for (int v = 0; v < nnew; v++) dist[v] = DBL_MAX;
        for (int pass = 0; pass < 6; pass++)
            for (int t = 0; t < nt; t++)
                for (int e = 0; e < 3; e++) {
                    int a = tris[t * 3 + e], b = tris[t * 3 + (e + 1) % 3];
                    double da = a >= first_new ? dist[a - first_new] : 0.0, db = b >= first_new ? dist[b - first_new] : 0.0;
                    double l = d3_len(d3_sub(w->v[a].p, w->v[b].p));
                    if (b >= first_new && da + l < db) dist[b - first_new] = da + l;
                    if (a >= first_new && db + l < da) dist[a - first_new] = db + l;
                }
        for (int v = first_new; v < (int)w->nv; v++) {
            if (w->v[v].moved != 2) continue;
            dv3 p = w->v[v].p;
            double f = dist[v - first_new] / fadew;
            f = f >= 1.0 ? 1.0 : f * f * (3.0 - 2.0 * f);
            double nv = fbm3(d3_scale(p, c->noise_freq), c->seed);
            w->v[v].p = d3_add(p, d3_scale(normal, nv * c->noise_amp * f));
        }
        free(dist);
    }
    emap_free(&mid);
    emap_free(&bnd);
    *ntp = nt;
    return tris;
}

typedef struct Chain {
    int first, n;   // into the chain vertex list
    int s, e;       // first and last vertex
    double ps, pe;  // their parameters along the face's boundary (edge index + t)
    int es, ee;     // their boundary edges
    bool closed, visited;
} Chain;

// The parameter of a chain end x on face f's boundary (corners fc, m of them, neighbour faces nb). False when x
// is not on the boundary (an open input's chain ending inside the face).
static bool boundary_param(Ctx* c, const Work* w, int f, const int* fc, int m, const int* nb, int x, int* edge, double* param) {
    const LVert* lv = &w->v[x];
    const Cell* cell = &w->cell;
    int other = lv->t0 == f ? lv->t1 : lv->t0;
    int ei = -1;
    for (int q = 0; q < m && ei < 0; q++)
        if (other >= 0 && nb[q] == other) ei = q;
    bool ok = true;
    if (ei < 0) {
        double bd = DBL_MAX;
        for (int q = 0; q < m; q++) {
            dv3 a = cell->v[fc[q]], b = cell->v[fc[(q + 1) % m]], ab = d3_sub(b, a);
            double t = d3_dot(d3_sub(lv->p, a), ab) / (d3_dot(ab, ab) + 1e-300);
            t = t < 0 ? 0 : (t > 1 ? 1 : t);
            double dd = d3_len(d3_sub(lv->p, d3_lerp(a, b, t)));
            if (dd < bd) {
                bd = dd;
                ei = q;
            }
        }
        ok = bd <= c->size * 1e-4;
    }
    dv3 a = cell->v[fc[ei]], b = cell->v[fc[(ei + 1) % m]], ab = d3_sub(b, a);
    double t = d3_dot(d3_sub(lv->p, a), ab) / (d3_dot(ab, ab) + 1e-300);
    t = t < 0 ? 0 : (t > 1 ? 1 : t);
    *edge = ei;
    *param = ei + t;
    return ok;
}

// The whole face as a ring (its corners, and the edge noise points between).
static void face_ring(Ctx* c, Work* w, EdgeSplits* es, const int* fc, int m, Ring* r) {
    int first = corner_vert(c, w, fc[0]);
    ring_push(r, first);
    int last = first;
    for (int k = 1; k < m; k++) {
        int lv = corner_vert(c, w, fc[k]);
        ring_step(c, w, es, r, last, lv);
        last = lv;
    }
    if (c->edge_amp > 0.0) emap_get(&es->seg, (uint64_t)(uint32_t)last << 32 | (uint32_t)first, 1, NULL);
}

// The edge noise points go in after the triangulation (collinear points would make flat ears): each triangle with a
// boundary edge that has them becomes a fan from its opposite corner, or from a new centre point when several of its
// edges have them. The rings get the points too (the boundary cap_noise must not split). Takes and returns tris.
static int* insert_edge_points(Ctx* c, Work* w, EdgeSplits* es, int* tris, int* ntp, Ring* rings, int nrings) {
    if (c->edge_amp <= 0.0) return tris;
    EMap re;
    if (!emap_init(&re, 64)) return tris;
    for (int r = 0; r < nrings; r++)
        for (int i = 0; i < rings[r].n; i++) {
            int a = rings[r].v[i], b = rings[r].v[(i + 1) % rings[r].n];
            emap_get(&re, (uint64_t)(uint32_t)a << 32 | (uint32_t)b, 1, NULL);
        }
    int nt = *ntp, cap = nt * 3 + 64, k = 0;
    int* out = malloc((size_t)cap * 3 * sizeof *out);
    if (!out) {
        emap_free(&re);
        return tris;
    }
    for (int t = 0; t < nt; t++) {
        int v[3] = { tris[t * 3], tris[t * 3 + 1], tris[t * 3 + 2] };
        int sp[3][64], ns[3] = { 0, 0, 0 }, with = 0;
        for (int e = 0; e < 3; e++) {
            int a = v[e], b = v[(e + 1) % 3];
            if (emap_find(&re, (uint64_t)(uint32_t)a << 32 | (uint32_t)b) && emap_find(&es->seg, (uint64_t)(uint32_t)a << 32 | (uint32_t)b))
                edge_splits_path(c, w, es, a, b, sp[e], &ns[e], 64);
            with += ns[e] > 0;
        }
        int need = k + 3 * 64 + 8;
        if (need > cap) {
            cap = need * 2;
            int* no = realloc(out, (size_t)cap * 3 * sizeof *no);
            if (!no) break;
            out = no;
        }
#define T3(a, b, cc) (out[k * 3] = (a), out[k * 3 + 1] = (b), out[k * 3 + 2] = (cc), k++)
        if (!with) T3(v[0], v[1], v[2]);
        else if (with == 1) {
            int e = ns[0] ? 0 : (ns[1] ? 1 : 2);
            int a = v[e], b = v[(e + 1) % 3], o = v[(e + 2) % 3], prev = a;
            for (int q = 0; q < ns[e]; q++) {
                T3(prev, sp[e][q], o);
                prev = sp[e][q];
            }
            T3(prev, b, o);
        } else {
            dv3 cen = d3_scale(d3_add(d3_add(w->v[v[0]].p, w->v[v[1]].p), w->v[v[2]].p), 1.0 / 3.0);
            int cv = lv_add(w, cen, -1, -1);
            if (cv < 0) break;
            for (int e = 0; e < 3; e++) {
                int prev = v[e];
                for (int q = 0; q < ns[e]; q++) {
                    T3(prev, sp[e][q], cv);
                    prev = sp[e][q];
                }
                T3(prev, v[(e + 1) % 3], cv);
            }
        }
#undef T3
    }
    // the rings with their points
    for (int r = 0; r < nrings; r++) {
        Ring nr;
        memset(&nr, 0, sizeof nr);
        for (int i = 0; i < rings[r].n; i++) {
            int a = rings[r].v[i], b = rings[r].v[(i + 1) % rings[r].n], sp[64], ns;
            ring_push(&nr, a);
            ns = 0;
            if (emap_find(&es->seg, (uint64_t)(uint32_t)a << 32 | (uint32_t)b)) edge_splits_path(c, w, es, a, b, sp, &ns, 64);
            for (int q = 0; q < ns; q++) ring_push(&nr, sp[q]);
        }
        nr.area = rings[r].area;
        rings[r] = nr; // the caller frees the copies (sub rings), the originals stay with the face's rings
    }
    emap_free(&re);
    free(tris);
    *ntp = k;
    return out;
}

static void build_caps(Ctx* c, Work* w, int site) {
    const Cell* cell = &w->cell;
    // the clipped surface's directed edges on a cell face (both ends on its plane); one without its twin is a cut
    emap_clear(&w->em);
    for (uint32_t pi = 0; pi < w->np; pi++) {
        const LPoly* p = &w->p[pi];
        for (int i = 0; i < p->n; i++) {
            int a = w->c[p->start + i].v, b = w->c[p->start + (i + 1) % p->n].v;
            const LVert *va = &w->v[a], *vb = &w->v[b];
            if (va->t0 < 0 || !(lv_has(vb, va->t0) || lv_has(vb, va->t1))) continue;
            emap_get(&w->em, (uint64_t)(uint32_t)a << 32 | (uint32_t)b, 1, NULL);
        }
    }
    CapEdge* ce = NULL;
    int nce = 0, cce = 0;
    for (uint32_t pi = 0; pi < w->np; pi++) {
        const LPoly* p = &w->p[pi];
        for (int i = 0; i < p->n; i++) {
            int a = w->c[p->start + i].v, b = w->c[p->start + (i + 1) % p->n].v;
            const LVert *va = &w->v[a], *vb = &w->v[b];
            int face = lv_has(vb, va->t0) ? va->t0 : (lv_has(vb, va->t1) ? va->t1 : -1);
            if (face < 0) continue; // not on a cell face (or the input's own boundary: an open mesh)
            if (emap_find(&w->em, (uint64_t)(uint32_t)b << 32 | (uint32_t)a)) continue;
            if (!cgrow((void**)&ce, &cce, nce + 1, sizeof *ce)) break;
            ce[nce].face = face;
            ce[nce].from = b; // the cap runs opposite to the surface
            ce[nce].to = a;
            nce++;
        }
    }
    if (nce > 1) qsort(ce, (size_t)nce, sizeof *ce, capedge_cmp);
    if (!cgrow((void**)&w->cornerv, &w->ccorner, cell->nv, sizeof *w->cornerv) ||
        !cgrow((void**)&w->cinside, &w->cci, cell->nv, sizeof *w->cinside)) {
        free(ce);
        return;
    }
    for (int i = 0; i < cell->nv; i++) {
        w->cornerv[i] = -1;
        w->cinside[i] = -1;
    }
    // the face across each cell edge (by the vertex pair)
    EMap fe;
    if (!emap_init(&fe, (uint32_t)cell->ni)) {
        free(ce);
        return;
    }
    for (int f = 0; f < cell->nf; f++)
        for (int k = 0; k < cell->f[f].n; k++) {
            int a = cell->idx[cell->f[f].start + k], b = cell->idx[cell->f[f].start + (k + 1) % cell->f[f].n];
            emap_get(&fe, (uint64_t)(uint32_t)a << 32 | (uint32_t)b, (uint32_t)f, NULL);
        }
    EdgeSplits es;
    memset(&es, 0, sizeof es);
    emap_init(&es.map, 64);
    emap_init(&es.seg, 64);
    bool surface_empty = w->np == 0;
    if (surface_empty) { // nothing of the surface in the cell: all of it inside or outside (one test, at its site)
        int8_t in = inside_test(&c->inside, c->sites[site]) ? 1 : 0;
        for (int i = 0; i < cell->nv; i++) w->cinside[i] = in;
    }
    uint8_t* used = NULL;
    int cused = 0;
    int* by_to = NULL;
    int cby = 0;
    Chain* ch = NULL;
    int cch = 0;
    int* cvl = NULL;
    int ccv = 0;
    Ring* rings = NULL;
    int cr = 0;
    // The faces the surface cuts first: the corners their walks reach are inside and the others outside, so the uncut
    // faces after them seldom need an inside test (rays) of their own.
    int* fe0 = malloc((size_t)(cell->nf + 1) * sizeof *fe0);
    uint8_t* fok = calloc((size_t)cell->nf + 1, 1);
    if (!fe0 || !fok) {
        free(fe0);
        free(fok);
        free(ce);
        emap_free(&fe);
        emap_free(&es.map);
        emap_free(&es.seg);
        return;
    }
    for (int f = 0, e = 0; f < cell->nf; f++) {
        fe0[f] = e;
        while (e < nce && ce[e].face == f) e++;
    }
    fe0[cell->nf] = nce;
    for (int pass = 0; pass < 2; pass++) {
    if (pass == 1)
        for (int f = 0; f < cell->nf; f++) {
            if (!fok[f]) continue;
            const CFace* cf = &cell->f[f];
            for (int k = 0; k < cf->n; k++) {
                int cv = cell->idx[cf->start + k];
                if (w->cinside[cv] < 0) w->cinside[cv] = w->cornerv[cv] >= 0 ? 1 : 0;
            }
        }
    for (int f = 0; f < cell->nf; f++) {
        const CFace* cf = &cell->f[f];
        int ne = fe0[f + 1] - fe0[f];
        if ((ne > 0) != (pass == 0)) continue;
        const CapEdge* E = &ce[fe0[f]];
        if (ne > 0) fok[f] = 1;
        dv3 n = cf->normal;
        dv3 u = fabs(n.x) < 0.9 ? d3_norm(d3_cross(d3(1, 0, 0), n)) : d3_norm(d3_cross(d3(0, 1, 0), n));
        dv3 vv = d3_cross(n, u); // (u, vv, n) right-handed: CCW in 2D = CCW around n
        int m = cf->n;
        if (m > 512) continue;
        const int* fc = &cell->idx[cf->start];
        int nb[512];
        for (int k = 0; k < m; k++) {
            const uint32_t* o = emap_find(&fe, (uint64_t)(uint32_t)fc[(k + 1) % m] << 32 | (uint32_t)fc[k]);
            nb[k] = o ? (int)*o : -1;
        }
        int nr = 0;
        if (ne > 0) {
            if (!cgrow((void**)&used, &cused, ne, 1) || !cgrow((void**)&by_to, &cby, ne, sizeof *by_to)) break;
            memset(used, 0, (size_t)ne);
            for (int i = 0; i < ne; i++) by_to[i] = E[i].to;
            for (int i = 1; i < ne; i++) {
                int x = by_to[i], j = i - 1;
                while (j >= 0 && by_to[j] > x) {
                    by_to[j + 1] = by_to[j];
                    j--;
                }
                by_to[j + 1] = x;
            }
            int nch = 0, ncv = 0;
            for (int pass = 0; pass < 2; pass++)
                for (int i = 0; i < ne; i++) {
                    if (used[i]) continue;
                    int fr = E[i].from;
                    bool has_in = false;
                    for (int lo = 0, hi = ne - 1; lo <= hi;) {
                        int md = (lo + hi) / 2;
                        if (by_to[md] < fr) lo = md + 1;
                        else if (by_to[md] > fr) hi = md - 1;
                        else {
                            has_in = true;
                            break;
                        }
                    }
                    if (pass == 0 && has_in) continue; // open chains first, from their starts
                    if (!cgrow((void**)&ch, &cch, nch + 1, sizeof *ch)) break;
                    Chain* C = &ch[nch++];
                    memset(C, 0, sizeof *C);
                    C->first = ncv;
                    if (!cgrow((void**)&cvl, &ccv, ncv + 1, sizeof *cvl)) break;
                    cvl[ncv++] = fr;
                    int cur = i;
                    while (cur >= 0) {
                        used[cur] = 1;
                        int t = E[cur].to;
                        if (pass == 1 && t == fr) {
                            C->closed = true;
                            break;
                        }
                        if (!cgrow((void**)&cvl, &ccv, ncv + 1, sizeof *cvl)) break;
                        cvl[ncv++] = t;
                        // the next unused edge from t (E is sorted by face, then from)
                        int lo = 0, hi = ne - 1;
                        while (lo <= hi) {
                            int md = (lo + hi) / 2;
                            if (E[md].from < t) lo = md + 1;
                            else hi = md - 1;
                        }
                        cur = -1;
                        for (int q = lo; q < ne && E[q].from == t; q++)
                            if (!used[q]) {
                                cur = q;
                                break;
                            }
                    }
                    C->n = ncv - C->first;
                    C->s = cvl[C->first];
                    C->e = cvl[ncv - 1];
                }
            int nopen = 0;
            bool fail = false;
            for (int k = 0; k < nch; k++) {
                Chain* C = &ch[k];
                if (C->closed) continue;
                nopen++;
                fail |= !boundary_param(c, w, f, fc, m, nb, C->s, &C->es, &C->ps);
                fail |= !boundary_param(c, w, f, fc, m, nb, C->e, &C->ee, &C->pe);
            }
            if (fail) {
                c->failed_faces++;
                fok[f] = 0;
                continue;
            }
            // Weiler-Atherton: chain, the face's boundary (CCW) to the next chain start, ... until back
            for (int k = 0; k < nch; k++) {
                if (ch[k].closed || ch[k].visited) continue;
                if (!cgrow((void**)&rings, &cr, nr + 1, sizeof *rings)) break;
                Ring* R = &rings[nr];
                memset(R, 0, sizeof *R);
                int cur = k, guard = 0;
                bool ok = true;
                for (;;) {
                    if (guard++ > nch + 1) {
                        ok = false;
                        break;
                    }
                    Chain* C = &ch[cur];
                    C->visited = true;
                    for (int q = 0; q < C->n; q++) {
                        if (q == 0 && R->n > 0) continue; // already pushed by the boundary walk
                        ring_push(R, cvl[C->first + q]);
                    }
                    int best = -1;
                    double bestd = DBL_MAX;
                    for (int q = 0; q < nch; q++) {
                        if (ch[q].closed) continue;
                        double dlt = ch[q].ps - C->pe;
                        if (dlt < 0) dlt += m;
                        if (dlt < bestd) {
                            bestd = dlt;
                            best = q;
                        }
                    }
                    if (best < 0) {
                        ok = false;
                        break;
                    }
                    int ecur = C->ee, last = C->e;
                    double pcur = C->pe;
                    for (int steps = 0; steps <= m; steps++) {
                        if (ch[best].es == ecur && ch[best].ps >= pcur) break;
                        int lv = corner_vert(c, w, fc[(ecur + 1) % m]);
                        if (lv < 0) break;
                        ring_step(c, w, &es, R, last, lv);
                        last = lv;
                        ecur = (ecur + 1) % m;
                        pcur = ecur;
                    }
                    if (ch[best].s != last) ring_step(c, w, &es, R, last, ch[best].s);
                    if (best == k) {
                        if (R->n > 1 && R->v[R->n - 1] == R->v[0]) R->n--; // the first vertex again
                        break;
                    }
                    cur = best;
                }
                if (ok && R->n >= 3) nr++;
                else free(R->v);
            }
            for (int k = 0; k < nch; k++) {
                if (!ch[k].closed || ch[k].n < 3) continue;
                if (!cgrow((void**)&rings, &cr, nr + 1, sizeof *rings)) break;
                Ring* R = &rings[nr++];
                memset(R, 0, sizeof *R);
                for (int q = 0; q < ch[k].n; q++) ring_push(R, cvl[ch[k].first + q]);
            }
            // only closed loops: the face's own boundary is all inside (an outer ring around the holes) or outside
            if (nopen == 0 && corner_inside(c, w, fc[0]) && cgrow((void**)&rings, &cr, nr + 1, sizeof *rings)) {
                memset(&rings[nr], 0, sizeof rings[nr]);
                face_ring(c, w, &es, fc, m, &rings[nr]);
                nr++;
            }
        } else {
            // nothing cut this face: all of it inside (a cap) or outside
            if (cf->tag == 0 && !surface_empty) continue; // the box lies outside the mesh
            if (!corner_inside(c, w, fc[0])) continue;
            if (!cgrow((void**)&rings, &cr, nr + 1, sizeof *rings)) break;
            memset(&rings[nr], 0, sizeof rings[nr]);
            face_ring(c, w, &es, fc, m, &rings[nr]);
            nr++;
        }
        if (!nr) continue;
        // 2D: outer rings (CCW) and holes (CW, in the smallest outer containing them)
        P2* p2 = malloc((size_t)(w->nv + 1) * sizeof *p2);
        if (p2) {
            for (int r = 0; r < nr; r++)
                for (int i = 0; i < rings[r].n; i++) {
                    dv3 q = w->v[rings[r].v[i]].p;
                    p2[rings[r].v[i]].x = d3_dot(q, u);
                    p2[rings[r].v[i]].y = d3_dot(q, vv);
                }
            for (int r = 0; r < nr; r++) rings[r].area = area2(p2, rings[r].v, rings[r].n);
            int* owner = malloc((size_t)nr * sizeof *owner);
            for (int h = 0; h < nr && owner; h++) {
                owner[h] = -1;
                if (rings[h].area >= 0) continue;
                double ba = DBL_MAX;
                P2 q = p2[rings[h].v[0]];
                for (int o = 0; o < nr; o++)
                    if (rings[o].area > 0 && rings[o].area < ba && point_in_poly2(p2, rings[o].v, rings[o].n, q)) {
                        ba = rings[o].area;
                        owner[h] = o;
                    }
            }
            for (int r = 0; r < nr && owner; r++) {
                if (rings[r].area <= 0) continue;
                int* hp[256];
                int hn[256];
                Ring sub[257];
                int nh = 0, ns = 0, total = rings[r].n;
                sub[ns++] = rings[r];
                for (int h = 0; h < nr && nh < 256; h++) {
                    if (owner[h] != r) continue;
                    hp[nh] = rings[h].v;
                    hn[nh] = rings[h].n;
                    total += rings[h].n + 2;
                    sub[ns++] = rings[h];
                    nh++;
                }
                int* ring = malloc((size_t)total * sizeof *ring);
                if (!ring) continue;
                memcpy(ring, rings[r].v, (size_t)rings[r].n * sizeof *ring);
                int cnt = rings[r].n;
                if (nh) cnt = bridge_holes(p2, &ring, cnt, hp, hn, nh);
                int* tris = malloc((size_t)(cnt > 3 ? cnt : 3) * 3 * sizeof *tris);
                if (!tris) {
                    free(ring);
                    continue;
                }
                int nt = ear_clip(p2, ring, cnt, tris);
                free(ring);
                tris = insert_edge_points(c, w, &es, tris, &nt, sub, c->edge_amp > 0.0 ? ns : 0);
                tris = cap_noise(c, w, tris, &nt, n, sub, ns);
                if (c->edge_amp > 0.0)
                    for (int q = 0; q < ns; q++) free(sub[q].v);
                uint64_t tag = cf->tag ? cf->tag : plane_key(c->pass, site, site);
                for (int t = 0; t < nt; t++) {
                    int vi[3] = { tris[t * 3], tris[t * 3 + 1], tris[t * 3 + 2] };
                    if (vi[0] == vi[1] || vi[1] == vi[2] || vi[0] == vi[2]) continue; // a bridge folded on itself
                    float uv[3][2];
                    for (int q = 0; q < 3; q++) {
                        dv3 pp = w->v[vi[q]].p;
                        uv[q][0] = (float)(d3_dot(pp, u) * c->uv_scale);
                        uv[q][1] = (float)(d3_dot(pp, vv) * c->uv_scale);
                    }
                    emit_poly(w, vi, (const float(*)[2])uv, 3, c->interior, 0, tag);
                }
                free(tris);
            }
            free(owner);
            free(p2);
        }
        for (int r = 0; r < nr; r++) free(rings[r].v);
    }
    }
    free(fe0);
    free(fok);
    // edge noise on the corners and the edge points (a function of the position: the neighbours agree)
    if (c->edge_amp > 0.0)
        for (uint32_t i = 0; i < w->nv; i++) {
            if (w->v[i].moved != 1 && w->v[i].corner < 0) continue;
            dv3 p = w->v[i].p, q = d3_scale(p, c->noise_freq * 1.7);
            dv3 dsp = d3(fbm3(q, c->seed + 101u), fbm3(q, c->seed + 202u), fbm3(q, c->seed + 303u));
            w->v[i].p = d3_add(p, d3_scale(dsp, c->edge_amp));
        }
    free(rings);
    free(ch);
    free(cvl);
    free(by_to);
    free(used);
    free(ce);
    emap_free(&fe);
    emap_free(&es.map);
    emap_free(&es.seg);
    free(es.pts);
}

// The pieces of one cell (islands), appended to out.
static volatile int32_t g_prof[6]; // microseconds per phase (TLENDER_FRACTURE_PROFILE)
#define PROF_MARK(i)                                                                                                        \
    do {                                                                                                                    \
        double t_ = tl_time_seconds();                                                                                      \
        tl_atomic_add(&g_prof[i], (int32_t)((t_ - prof_t) * 1e6));                                                          \
        prof_t = t_;                                                                                                        \
    } while (0)
static void cell_pieces(Ctx* c, Work* w, int site) {
    c->cell_pieces[site] = NULL;
    c->cell_piece_count[site] = 0;
    double prof_t = tl_time_seconds();
    if (!build_cell(c, w, site)) return;
    PROF_MARK(0);
    const Cell* cell = &w->cell;
    dv3 lo = d3(DBL_MAX, DBL_MAX, DBL_MAX), hi = d3(-DBL_MAX, -DBL_MAX, -DBL_MAX);
    for (int i = 0; i < cell->nv; i++) {
        lo = d3_min(lo, cell->v[i]);
        hi = d3_max(hi, cell->v[i]);
    }
    // the input faces whose bounds touch the cell's
    w->nv = w->np = w->nc = 0;
    w->stamp_cur++;
    if (w->stamp_cur == 0) {
        memset(w->stamp, 0, (size_t)c->in->nv * sizeof *w->stamp);
        memset(w->pstamp, 0, (size_t)c->in->np * sizeof *w->pstamp);
        w->stamp_cur = 1;
    }
    const PolyGrid* g = &c->pg;
    int x0 = (int)floor((lo.x - g->lo.x) / g->cs), x1 = (int)floor((hi.x - g->lo.x) / g->cs);
    int y0 = (int)floor((lo.y - g->lo.y) / g->cs), y1 = (int)floor((hi.y - g->lo.y) / g->cs);
    int z0 = (int)floor((lo.z - g->lo.z) / g->cs), z1 = (int)floor((hi.z - g->lo.z) / g->cs);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (z0 < 0) z0 = 0;
    if (x1 >= g->nx) x1 = g->nx - 1;
    if (y1 >= g->ny) y1 = g->ny - 1;
    if (z1 >= g->nz) z1 = g->nz - 1;
    const FMesh* in = c->in;
    for (int z = z0; z <= z1; z++)
        for (int y = y0; y <= y1; y++)
            for (int x = x0; x <= x1; x++) {
                size_t gc = (size_t)(z * g->ny + y) * g->nx + x;
                for (uint32_t k = g->start[gc]; k < g->start[gc + 1]; k++) {
                    uint32_t pi = g->items[k];
                    if (w->pstamp[pi] == w->stamp_cur) continue;
                    w->pstamp[pi] = w->stamp_cur;
                    dv3 a = g->plo[pi], b = g->phi[pi];
                    if (a.x > hi.x || b.x < lo.x || a.y > hi.y || b.y < lo.y || a.z > hi.z || b.z < lo.z) continue;
                    {   // entirely outside one of the planes: not in the cell
                        dv3 bc = d3_scale(d3_add(a, b), 0.5), be = d3_scale(d3_sub(b, a), 0.5);
                        bool out = false;
                        for (int k = 0; k < cell->nf && !out; k++) {
                            dv3 n = cell->f[k].normal;
                            out = d3_dot(n, bc) - fabs(n.x) * be.x - fabs(n.y) * be.y - fabs(n.z) * be.z - cell->f[k].d >= 0.0;
                        }
                        if (out) continue;
                    }
                    const FPoly* p = &in->poly[pi];
                    int vi[256];
                    float uv[256][2];
                    if (p->n > 256) continue;
                    for (uint32_t i = 0; i < p->n; i++) {
                        uint32_t iv = in->loop[p->start + i];
                        if (w->stamp[iv] != w->stamp_cur) {
                            w->stamp[iv] = w->stamp_cur;
                            w->map[iv] = lv_add(w, in->v[iv], -1, -1);
                        }
                        vi[i] = w->map[iv];
                        uv[i][0] = in->uv[p->start + i][0];
                        uv[i][1] = in->uv[p->start + i][1];
                    }
                    emit_poly(w, vi, (const float(*)[2])uv, (int)p->n, p->mat, p->flag, p->tag);
                }
            }
    PROF_MARK(1);
    // polygons whose vertices are inside every plane skip the clipping (most of them in a big piece)
    uint32_t nkeep = 0, nkeepc = 0;
    if (grow((void**)&w->vin, &w->cvin, w->nv + 1, 1)) {
        for (uint32_t v = 0; v < w->nv; v++) {
            uint8_t in = 1;
            for (int k = 0; k < cell->nf && in; k++) in = d3_dot(cell->f[k].normal, w->v[v].p) - cell->f[k].d < 0.0;
            w->vin[v] = in;
        }
        uint32_t np = 0, nc = 0;
        for (uint32_t pi = 0; pi < w->np; pi++) {
            LPoly p = w->p[pi];
            bool all = true;
            for (int i = 0; i < p.n && all; i++) all = w->vin[w->c[p.start + i].v] != 0;
            if (all && grow((void**)&w->kp, &w->ckp, nkeep + 1, sizeof *w->kp) &&
                grow((void**)&w->kc, &w->ckc, nkeepc + (uint32_t)p.n, sizeof *w->kc)) {
                memcpy(&w->kc[nkeepc], &w->c[p.start], (size_t)p.n * sizeof *w->kc);
                p.start = (int)nkeepc;
                w->kp[nkeep++] = p;
                nkeepc += (uint32_t)p.n;
                continue;
            }
            memmove(&w->c[nc], &w->c[p.start], (size_t)p.n * sizeof *w->c);
            p.start = (int)nc;
            w->p[np++] = p;
            nc += (uint32_t)p.n;
        }
        w->np = np;
        w->nc = nc;
    }
    PROF_MARK(2);
    for (int k = 0; k < cell->nf; k++)
        if (!clip_local(c, w, k)) return;
    for (uint32_t i = 0; i < nkeep; i++) { // back with the clipped ones
        const LPoly* p = &w->kp[i];
        if (!grow((void**)&w->p, &w->cp, w->np + 1, sizeof *w->p) || !grow((void**)&w->c, &w->cc, w->nc + (uint32_t)p->n, sizeof *w->c))
            return;
        LPoly q = *p;
        q.start = (int)w->nc;
        memcpy(&w->c[w->nc], &w->kc[p->start], (size_t)p->n * sizeof *w->c);
        w->nc += (uint32_t)p->n;
        w->p[w->np++] = q;
    }
    PROF_MARK(3);
    build_caps(c, w, site);
    if (!w->np) return;
    PROF_MARK(4);
    // islands: polygons sharing vertices
    int* parent = malloc((size_t)w->nv * sizeof *parent);
    if (!parent) return;
    for (uint32_t i = 0; i < w->nv; i++) parent[i] = (int)i;
#define FIND(x)                                                                                                             \
    ({                                                                                                                      \
        int r_ = (x);                                                                                                       \
        while (parent[r_] != r_) r_ = parent[r_] = parent[parent[r_]];                                                      \
        r_;                                                                                                                 \
    })
    for (uint32_t pi = 0; pi < w->np; pi++) {
        const LPoly* p = &w->p[pi];
        int r0 = w->c[p->start].v;
        while (parent[r0] != r0) r0 = parent[r0] = parent[parent[r0]];
        for (int i = 1; i < p->n; i++) {
            int r1 = w->c[p->start + i].v;
            while (parent[r1] != r1) r1 = parent[r1] = parent[parent[r1]];
            if (r1 != r0) {
                if (r1 < r0) {
                    parent[r0] = r1;
                    r0 = r1;
                } else parent[r1] = r0;
            }
        }
    }
#undef FIND
    int* island = malloc((size_t)w->nv * sizeof *island);
    int* vmap = malloc((size_t)w->nv * sizeof *vmap);
    if (!island || !vmap) {
        free(parent);
        free(island);
        free(vmap);
        return;
    }
    int nisl = 0;
    for (uint32_t i = 0; i < w->nv; i++) island[i] = -1;
    int* poly_isl = malloc((size_t)w->np * sizeof *poly_isl);
    for (uint32_t pi = 0; pi < w->np; pi++) {
        int r = w->c[w->p[pi].start].v;
        while (parent[r] != r) r = parent[r];
        if (!c->fs->split_islands) r = 0;
        if (island[r] < 0) island[r] = nisl++;
        poly_isl[pi] = island[r];
    }
    FMesh* pieces = calloc((size_t)nisl, sizeof *pieces);
    if (pieces && poly_isl) {
        for (int is = 0; is < nisl; is++) {
            FMesh* fm = &pieces[is];
            for (uint32_t i = 0; i < w->nv; i++) vmap[i] = -1;
            for (uint32_t pi = 0; pi < w->np; pi++) {
                if (poly_isl[pi] != is) continue;
                const LPoly* p = &w->p[pi];
                uint32_t vi[512];
                float uv[512][2];
                if (p->n > 512) continue;
                for (int i = 0; i < p->n; i++) {
                    int lv = w->c[p->start + i].v;
                    if (vmap[lv] < 0) vmap[lv] = (int)fm_vert(fm, w->v[lv].p);
                    vi[i] = (uint32_t)vmap[lv];
                    uv[i][0] = w->c[p->start + i].uv[0];
                    uv[i][1] = w->c[p->start + i].uv[1];
                }
                fm_poly(fm, vi, (const float(*)[2])uv, (uint32_t)p->n, p->mat, p->flag, p->tag);
            }
        }
        c->cell_pieces[site] = pieces;
        c->cell_piece_count[site] = nisl;
    } else free(pieces);
    PROF_MARK(5);
    free(poly_isl);
    free(parent);
    free(island);
    free(vmap);
}

static void cell_job(void* arg, int index) {
    Ctx* c = arg;
    if (c->task_id && task_cancel_requested(c->task_id)) return;
    // a free work buffer (there are more than running jobs)
    Work* w = NULL;
    for (int k = 0; k < c->nworks && !w; k++)
        if (tl_atomic_cas(&c->works[k].busy, 0, 1)) w = &c->works[k];
    if (!w) return;
    cell_pieces(c, w, index);
    tl_atomic_store(&w->busy, 0);
    int done = tl_atomic_add(&c->done, 1);
    if (c->task_id && (done & 15) == 0) task_set_progress(c->task_id, 0.05f + 0.85f * (float)done / (float)c->nsites);
}

// One fracture pass of a closed mesh with the sites: pieces in *out (count *nout), malloc'd.
static bool fracture_pass(const FMesh* in, const FractureSettings* fs, const dv3* sites, int nsites, uint64_t pass, double size,
                          int task_id, FMesh** out, int* nout, int* failed) {
    *out = NULL;
    *nout = 0;
    Ctx c;
    memset(&c, 0, sizeof c);
    c.in = in;
    c.fs = fs;
    c.sites = sites;
    c.nsites = nsites;
    c.pass = pass;
    c.task_id = task_id;
    c.size = size;
    c.seed = (uint32_t)fs->seed * 7919u + 1u;
    c.interior = (uint16_t)fs->interior_slot;
    c.noise_amp = fs->noise * size;
    c.edge_amp = fs->edge_noise * size;
    c.noise_freq = (fs->noise_scale > 0 ? fs->noise_scale : 2.0f) / size;
    c.detail = (fs->detail > 0.01f ? fs->detail : 0.15f) * size;
    c.uv_scale = fs->uv_scale > 0 ? fs->uv_scale : 1.0f;
    dv3 lo, hi;
    fm_bounds(in, &lo, &hi);
    dv3 ext = d3_sub(hi, lo);
    double pad = d3_len(ext) * 0.02 + 1e-6;
    for (int i = 0; i < nsites; i++) {
        lo = d3_min(lo, sites[i]);
        hi = d3_max(hi, sites[i]);
    }
    c.lo = d3_sub(lo, d3(pad, pad, pad));
    c.hi = d3_add(hi, d3(pad, pad, pad));
    c.eps = d3_len(d3_sub(c.hi, c.lo)) * 1e-12;
    if (!sitegrid_build(&c.sg, sites, nsites, c.lo, c.hi) || !polygrid_build(&c.pg, in, size * 0.5) || !inside_build(&c.inside, in)) {
        sitegrid_free(&c.sg);
        polygrid_free(&c.pg);
        inside_free(&c.inside);
        return false;
    }
    c.cell_pieces = calloc((size_t)nsites, sizeof *c.cell_pieces);
    c.cell_piece_count = calloc((size_t)nsites, sizeof *c.cell_piece_count);
    c.nworks = tl_pool_threads() + 2;
    c.works = calloc((size_t)c.nworks, sizeof *c.works);
    bool ok = c.cell_pieces && c.cell_piece_count && c.works;
    for (int k = 0; ok && k < c.nworks; k++) {
        Work* w = &c.works[k];
        w->map = malloc((size_t)(in->nv ? in->nv : 1) * sizeof *w->map);
        w->stamp = calloc(in->nv ? in->nv : 1, sizeof *w->stamp);
        w->pstamp = calloc(in->np ? in->np : 1, sizeof *w->pstamp);
        ok = w->map && w->stamp && w->pstamp && emap_init(&w->em, 1024);
    }
    if (ok) {
        if (nsites >= 4) tl_parallel_for(nsites, cell_job, &c);
        else {
            Work* w = &c.works[0];
            for (int i = 0; i < nsites; i++) cell_pieces(&c, w, i);
        }
    }
    int total = 0;
    for (int i = 0; ok && i < nsites; i++) total += c.cell_piece_count[i];
    FMesh* res = ok ? malloc((size_t)(total ? total : 1) * sizeof *res) : NULL;
    int k = 0;
    for (int i = 0; i < nsites && c.cell_pieces; i++) {
        for (int j = 0; j < c.cell_piece_count[i]; j++) {
            if (res) res[k++] = c.cell_pieces[i][j];
            else fm_free(&c.cell_pieces[i][j]);
        }
        free(c.cell_pieces[i]);
    }
    for (int w = 0; w < c.nworks && c.works; w++) work_free(&c.works[w]);
    free(c.works);
    free(c.cell_pieces);
    free(c.cell_piece_count);
    sitegrid_free(&c.sg);
    polygrid_free(&c.pg);
    inside_free(&c.inside);
    if (failed) *failed += c.failed_faces;
    if (!res) return false;
    *out = res;
    *nout = k;
    return true;
}

// --- Settings ------------------------------------------------------------------------------------------------------

void fracture_settings_defaults(FractureSettings* fs) {
    memset(fs, 0, sizeof *fs);
    fs->source = FRAC_SRC_VOLUME;
    fs->pattern = FRAC_PAT_STONE;
    fs->count = 100;
    fs->cell_scale = v3(1, 1, 1);
    fs->margin = 0.001f;
    fs->split_islands = true;
    fs->impact_normal = v3(0, 0, 1);
    fs->impact_power = 2.0f;
    fs->noise = 0.06f;
    fs->noise_scale = 2.0f;
    fs->edge_noise = 0.03f;
    fs->detail = 0.3f;
    fs->uv_scale = 1.0f;
    fs->interior_slot = -1;
    fs->grain = v3(0, 0, 1);
    fs->grain_stretch = 5.0f;
    fs->glass_rays = 12;
    fs->glass_rings = 5;
    fs->dent_depth = 0.05f;
    fs->recursion_count = 8;
    fs->recursion_chance = 0.25f;
    fs->recursion_select = FRAC_REC_BIG;
    fs->recursion_clamp = 1000;
}

void fracture_settings_pattern(FractureSettings* fs, int pattern) {
    fs->pattern = (uint8_t)pattern;
    switch (pattern) {
    case FRAC_PAT_STONE:
        fs->count = 60;
        fs->noise = 0.06f;
        fs->noise_scale = 2.0f;
        fs->edge_noise = 0.03f;
        break;
    case FRAC_PAT_GLASS:
        fs->noise = 0.0f;
        fs->edge_noise = 0.0f;
        fs->use_impact = true;
        fs->glass_rays = 12;
        fs->glass_rings = 5;
        break;
    case FRAC_PAT_WOOD:
        fs->count = 40;
        fs->grain_stretch = 5.0f;
        fs->noise = 0.05f;
        fs->noise_scale = 3.0f;
        fs->edge_noise = 0.02f;
        break;
    case FRAC_PAT_METAL:
        fs->count = 6;
        fs->noise = 0.02f;
        fs->noise_scale = 6.0f;
        fs->edge_noise = 0.01f;
        fs->dent_depth = 0.05f;
        fs->use_impact = true;
        break;
    default:
        fs->count = 100;
        fs->noise = 0.0f;
        fs->edge_noise = 0.0f;
        break;
    }
}

const char* fracture_pattern_name(int pattern) {
    static const char* const n[FRAC_PAT_COUNT] = { N_("Pedra / concreto"), N_("Vidro"), N_("Madeira"), N_("Metal"), N_("Simples") };
    return pattern >= 0 && pattern < FRAC_PAT_COUNT ? n[pattern] : "";
}

const char* fracture_source_name(int source) {
    static const char* const n[FRAC_SRC_COUNT] = { N_("Volume"), N_("Caixa delimitadora"), N_("Vértices"), N_("Impacto"),
                                                   N_("Pontos dados") };
    return source >= 0 && source < FRAC_SRC_COUNT ? n[source] : "";
}

typedef struct FParam {
    const char* name;
    char type; // f float, i int, b bool, u uint8, v vec3
    size_t off;
} FParam;

#define FP(n, t, f) { n, t, offsetof(FractureSettings, f) }
static const FParam FPARAMS[] = {
    FP("source", 'u', source), FP("pattern", 'u', pattern), FP("count", 'i', count), FP("seed", 'i', seed),
    FP("noise_points", 'f', point_noise), FP("cell_scale", 'v', cell_scale), FP("margin", 'f', margin),
    FP("split_islands", 'b', split_islands), FP("use_impact", 'b', use_impact), FP("impact", 'v', impact),
    FP("impact_normal", 'v', impact_normal), FP("impact_radius", 'f', impact_radius), FP("impact_power", 'f', impact_power),
    FP("noise", 'f', noise), FP("noise_scale", 'f', noise_scale), FP("edge_noise", 'f', edge_noise), FP("detail", 'f', detail),
    FP("uv_scale", 'f', uv_scale), FP("interior_slot", 'i', interior_slot), FP("grain", 'v', grain),
    FP("grain_stretch", 'f', grain_stretch), FP("glass_rays", 'i', glass_rays), FP("glass_rings", 'i', glass_rings),
    FP("dent_depth", 'f', dent_depth), FP("recursion", 'i', recursion), FP("recursion_count", 'i', recursion_count),
    FP("recursion_chance", 'f', recursion_chance), FP("recursion_select", 'u', recursion_select),
    FP("recursion_clamp", 'i', recursion_clamp), FP("sheet_thickness", 'f', sheet_thickness),
};
#undef FP

int fracture_settings_params(const FractureSettings* fs, char* out, int cap) {
    int w = 0;
    if (cap > 0) out[0] = 0;
    for (size_t i = 0; i < sizeof FPARAMS / sizeof *FPARAMS; i++) {
        const FParam* p = &FPARAMS[i];
        const char* b = (const char*)fs + p->off;
        char val[96];
        switch (p->type) {
        case 'f': snprintf(val, sizeof val, "%.9g", *(const float*)b); break;
        case 'i': snprintf(val, sizeof val, "%d", *(const int*)b); break;
        case 'b': snprintf(val, sizeof val, "%d", *(const bool*)b ? 1 : 0); break;
        case 'u': snprintf(val, sizeof val, "%d", *(const uint8_t*)b); break;
        default: {
            const vec3* v = (const vec3*)b;
            snprintf(val, sizeof val, "%.9g,%.9g,%.9g", v->x, v->y, v->z);
        }
        }
        int k = snprintf(out + w, cap > w ? (size_t)(cap - w) : 0, "%s%s=%s", w ? ";" : "", p->name, val);
        if (k > 0) w += k;
    }
    return w;
}

void fracture_settings_set_params(FractureSettings* fs, const char* list) {
    const char* s = list;
    while (s && *s) {
        const char* e = strchr(s, ';');
        size_t len = e ? (size_t)(e - s) : strlen(s);
        char item[160];
        if (len >= sizeof item) len = sizeof item - 1;
        memcpy(item, s, len);
        item[len] = 0;
        char* eq = strchr(item, '=');
        if (eq) {
            *eq = 0;
            const char* val = eq + 1;
            for (size_t i = 0; i < sizeof FPARAMS / sizeof *FPARAMS; i++) {
                const FParam* p = &FPARAMS[i];
                if (strcmp(p->name, item) != 0) continue;
                char* b = (char*)fs + p->off;
                switch (p->type) {
                case 'f': *(float*)b = (float)atof(val); break;
                case 'i': *(int*)b = atoi(val); break;
                case 'b': *(bool*)b = atoi(val) != 0; break;
                case 'u': *(uint8_t*)b = (uint8_t)atoi(val); break;
                default: {
                    vec3* v = (vec3*)b;
                    float x = 0, y = 0, z = 0;
                    if (sscanf(val, "%f,%f,%f", &x, &y, &z) == 3) *v = v3(x, y, z);
                }
                }
            }
        }
        s = e ? e + 1 : NULL;
    }
}

// --- Points -------------------------------------------------------------------------------------------------------

typedef struct Prep {
    FMesh fm;       // the input, closed, in the cells' space (the anisotropy applied)
    bool closed;
    dm3 G, Ginv;    // mesh space -> cell space and back
    dv3 lo, hi;     // bounds (mesh space)
    double volume;  // mesh space
    Inside inside;  // of fm (cell space)
} Prep;

static void prep_free(Prep* p) {
    fm_free(&p->fm);
    inside_free(&p->inside);
}

// The cells' space: Blender's cell scale and the wood grain compressed (cells longer along it).
static void cell_space(const FractureSettings* fs, dm3* G, dm3* Ginv) {
    dv3 sc = d3(fs->cell_scale.x > 1e-3f ? fs->cell_scale.x : 1e-3, fs->cell_scale.y > 1e-3f ? fs->cell_scale.y : 1e-3,
                fs->cell_scale.z > 1e-3f ? fs->cell_scale.z : 1e-3);
    double s = fs->pattern == FRAC_PAT_WOOD && fs->grain_stretch > 1e-3f ? fs->grain_stretch : 1.0;
    dv3 g = d3_norm(d3_from(fs->grain));
    // G = diag(1/sc) * (I + (1/s - 1) g g^T); Ginv = (I + (s - 1) g g^T) * diag(sc)
    dm3 A, B;
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) {
            double gg = d3_get(g, i) * d3_get(g, j);
            A.m[i][j] = (i == j) + (1.0 / s - 1.0) * gg;
            B.m[i][j] = (i == j) + (s - 1.0) * gg;
        }
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) {
            G->m[i][j] = A.m[i][j] / d3_get(sc, i);
            Ginv->m[i][j] = B.m[i][j] * d3_get(sc, j);
        }
}

static bool prep_build(Prep* p, const Mesh* m, const FractureSettings* fs) {
    memset(p, 0, sizeof *p);
    double t0 = tl_time_seconds();
    fm_from_mesh(&p->fm, m);
    double t1 = tl_time_seconds();
    if (p->fm.failed || !p->fm.np) return false;
    // metal: the dent at the impact before cutting (the pieces fit each other)
    if (fs->pattern == FRAC_PAT_METAL && fs->use_impact && fs->dent_depth > 0.0f) {
        dv3 lo, hi;
        fm_bounds(&p->fm, &lo, &hi);
        double R = fs->impact_radius > 0 ? fs->impact_radius : d3_len(d3_sub(hi, lo)) * 0.25;
        dv3 c = d3_from(fs->impact), dir = d3_scale(d3_norm(d3_from(fs->impact_normal)), -1.0);
        for (uint32_t i = 0; i < p->fm.nv; i++) {
            double r = d3_len(d3_sub(p->fm.v[i], c)) / R;
            if (r >= 1.0) continue;
            double f = (1.0 - r * r) * (1.0 - r * r);
            p->fm.v[i] = d3_add(p->fm.v[i], d3_scale(dir, fs->dent_depth * f));
        }
    }
    fm_close(&p->fm, fs->sheet_thickness, &p->closed);
    double t2 = tl_time_seconds();
    fm_bounds(&p->fm, &p->lo, &p->hi);
    p->volume = fabs(fm_volume(&p->fm, NULL));
    cell_space(fs, &p->G, &p->Ginv);
    for (uint32_t i = 0; i < p->fm.nv; i++) p->fm.v[i] = dm3_mul(&p->G, p->fm.v[i]);
    bool ok = inside_build(&p->inside, &p->fm);
    if (getenv("TLENDER_FRACTURE_PROFILE"))
        printf("    preparo: copiar %.1f ms, fechar %.1f ms, interior %.1f ms\n", (t1 - t0) * 1e3, (t2 - t1) * 1e3,
               (tl_time_seconds() - t2) * 1e3);
    return ok;
}

// Points in mesh space; returns the count.
static int make_points(const Prep* p, const Mesh* m, const FractureSettings* fs, dv3* out, int cap) {
    uint64_t rs = (uint64_t)fs->seed * 0x9E3779B97F4A7C15ull + 12345u;
    dv3 lo = p->lo, hi = p->hi, ext = d3_sub(hi, lo);
    int count = fs->count > 0 ? fs->count : 1;
    if (count > cap) count = cap;
    int n = 0;
    double size = cbrt((p->volume > 1e-12 ? p->volume : (ext.x + 1e-6) * (ext.y + 1e-6) * (ext.z + 1e-6)) / count);
    dv3 impact = fs->use_impact ? d3_from(fs->impact) : d3_scale(d3_add(lo, hi), 0.5);
    if (fs->pattern == FRAC_PAT_GLASS) {
        // radial shards and rings in the plane through the impact across its normal
        dv3 nrm = d3_norm(d3_from(fs->impact_normal));
        dv3 u = fabs(nrm.x) < 0.9 ? d3_norm(d3_cross(d3(1, 0, 0), nrm)) : d3_norm(d3_cross(d3(0, 1, 0), nrm));
        dv3 v = d3_cross(nrm, u);
        double R = 0.0; // the farthest corner of the bounds from the impact, in the plane
        for (int k = 0; k < 8; k++) {
            dv3 q = d3(k & 1 ? hi.x : lo.x, k & 2 ? hi.y : lo.y, k & 4 ? hi.z : lo.z);
            dv3 dq = d3_sub(q, impact);
            double r = sqrt(pow(d3_dot(dq, u), 2) + pow(d3_dot(dq, v), 2));
            if (r > R) R = r;
        }
        int rays = fs->glass_rays > 3 ? fs->glass_rays : 3, rings = fs->glass_rings > 1 ? fs->glass_rings : 1;
        for (int k = 0; k < 3 && n < cap; k++) { // the small shards at the impact
            double a = 2.0 * M_PI * (k + rng_f(&rs) * 0.5) / 3.0, r = R * 0.02 * (1.0 + rng_f(&rs));
            out[n++] = d3_add(impact, d3_add(d3_scale(u, cos(a) * r), d3_scale(v, sin(a) * r)));
        }
        for (int ring = 0; ring < rings; ring++) {
            double r = R * pow((ring + 0.6) / rings, 1.6);
            double off = rng_f(&rs) * 0.5;
            for (int k = 0; k < rays && n < cap; k++) {
                double a = 2.0 * M_PI * (k + off + (rng_f(&rs) - 0.5) * 0.35) / rays;
                double rr = r * (1.0 + (rng_f(&rs) - 0.5) * 0.25);
                out[n++] = d3_add(impact, d3_add(d3_scale(u, cos(a) * rr), d3_scale(v, sin(a) * rr)));
            }
        }
        return n;
    }
    switch (fs->source) {
    case FRAC_SRC_VERTS: {
        uint32_t nv = m->vert_count;
        if (!nv) return 0;
        uint32_t step = nv / (uint32_t)count > 0 ? nv / (uint32_t)count : 1;
        uint32_t start = (uint32_t)(rng_next(&rs) % nv);
        for (uint32_t i = 0; i < nv && n < count; i += step) out[n++] = d3_from(m->co[(start + i) % nv]);
        break;
    }
    case FRAC_SRC_BOUNDS:
        for (int i = 0; i < count; i++)
            out[n++] = d3(lo.x + rng_f(&rs) * ext.x, lo.y + rng_f(&rs) * ext.y, lo.z + rng_f(&rs) * ext.z);
        break;
    default: { // Volume and Impact: inside the mesh
        double R = fs->impact_radius > 0 ? fs->impact_radius : d3_len(ext) * 0.25;
        double Rmax = d3_len(ext);
        int tries = 0;
        while (n < count && tries < count * 200) {
            tries++;
            dv3 q;
            if (fs->source == FRAC_SRC_IMPACT) {
                // density falling with the distance: r = 2 R u^power
                double z = rng_f(&rs) * 2.0 - 1.0, a = rng_f(&rs) * 2.0 * M_PI, s = sqrt(1.0 - z * z);
                double r = 2.0 * R * pow(rng_f(&rs), fs->impact_power > 0.1f ? fs->impact_power : 0.1);
                if (r > Rmax) r = Rmax * rng_f(&rs);
                q = d3_add(impact, d3(s * cos(a) * r, s * sin(a) * r, z * r));
            } else {
                q = d3(lo.x + rng_f(&rs) * ext.x, lo.y + rng_f(&rs) * ext.y, lo.z + rng_f(&rs) * ext.z);
            }
            if (!inside_test(&p->inside, dm3_mul(&p->G, q))) continue;
            out[n++] = q;
        }
        break;
    }
    }
    if (fs->point_noise > 0.0f)
        for (int i = 0; i < n; i++) {
            double z = rng_f(&rs) * 2.0 - 1.0, a = rng_f(&rs) * 2.0 * M_PI, s = sqrt(1.0 - z * z);
            double r = fs->point_noise * size * rng_f(&rs);
            out[i] = d3_add(out[i], d3(s * cos(a) * r, s * sin(a) * r, z * r));
        }
    return n;
}

int fracture_points(const Mesh* m, const FractureSettings* fs, vec3* out, int cap) {
    if (!m || fs->source == FRAC_SRC_POINTS || cap <= 0) return 0;
    Prep p;
    if (!prep_build(&p, m, fs)) {
        prep_free(&p);
        return 0;
    }
    dv3* tmp = malloc((size_t)cap * sizeof *tmp);
    int n = tmp ? make_points(&p, m, fs, tmp, cap) : 0;
    for (int i = 0; i < n; i++) out[i] = v3_from(tmp[i]);
    free(tmp);
    prep_free(&p);
    return n;
}

// Sites closer than tol merged away (a bisector needs two distinct points).
static int dedupe_sites(dv3* s, int n, double tol) {
    if (n < 2) return n;
    SiteGrid g;
    dv3 lo = s[0], hi = s[0];
    for (int i = 1; i < n; i++) {
        lo = d3_min(lo, s[i]);
        hi = d3_max(hi, s[i]);
    }
    if (!sitegrid_build(&g, s, n, lo, hi)) {
        sitegrid_free(&g);
        return n;
    }
    uint8_t* dead = calloc((size_t)n, 1);
    if (!dead) {
        sitegrid_free(&g);
        return n;
    }
    for (int i = 0; i < n; i++) {
        if (dead[i]) continue;
        int cx = (int)((s[i].x - g.lo.x) / g.cs), cy = (int)((s[i].y - g.lo.y) / g.cs), cz = (int)((s[i].z - g.lo.z) / g.cs);
        for (int z = cz - 1; z <= cz + 1; z++)
            for (int y = cy - 1; y <= cy + 1; y++)
                for (int x = cx - 1; x <= cx + 1; x++) {
                    if (x < 0 || y < 0 || z < 0 || x >= g.nx || y >= g.ny || z >= g.nz) continue;
                    int cell = (z * g.ny + y) * g.nx + x;
                    for (int k = g.start[cell]; k < g.start[cell + 1]; k++) {
                        int j = g.items[k];
                        if (j <= i || dead[j]) continue;
                        if (d3_len(d3_sub(s[i], s[j])) < tol) dead[j] = 1;
                    }
                }
    }
    int w = 0;
    for (int i = 0; i < n; i++)
        if (!dead[i]) s[w++] = s[i];
    free(dead);
    sitegrid_free(&g);
    return w;
}

// --- Contacts ------------------------------------------------------------------------------------------------------

typedef struct CapRef {
    uint64_t tag;
    int piece;
    uint32_t poly;
} CapRef;

static int capref_cmp(const void* a, const void* b) {
    const CapRef *x = a, *y = b;
    if (x->tag != y->tag) return x->tag < y->tag ? -1 : 1;
    if (x->piece != y->piece) return x->piece < y->piece ? -1 : 1;
    return (x->poly > y->poly) - (x->poly < y->poly);
}

static int contact_cmp(const void* a, const void* b) {
    const FractureContact *x = a, *y = b;
    if (x->a != y->a) return x->a < y->a ? -1 : 1;
    return (x->b > y->b) - (x->b < y->b);
}

// The glue between the pieces: interior faces made by the same plane, on its two sides, overlapping.
// The faces of one plane group projected once: centroid, area, 2D bounds and vertices.
typedef struct GroupFace {
    double cx, cy, area;
    double x0, y0, x1, y1;
    int first, n;   // into the group's 2D points
    double side;    // the face's normal along the plane's
    dv3 c3;         // 3D centroid
} GroupFace;

static bool gface_contains(const GroupFace* f, const double (*pts)[2], double x, double y) {
    if (x < f->x0 || x > f->x1 || y < f->y0 || y > f->y1) return false;
    bool in = false;
    for (int i = 0, j = f->n - 1; i < f->n; j = i++) {
        const double *a = pts[f->first + i], *b = pts[f->first + j];
        if ((a[1] > y) != (b[1] > y) && x < (b[0] - a[0]) * (y - a[1]) / (b[1] - a[1]) + a[0]) in = !in;
    }
    return in;
}

// The glue between the pieces: interior faces made by the same plane, on its two sides, overlapping.
static void find_contacts(const FMesh* pieces, int count, const int* pass_level, int npass, FractureResult* out) {
    CapRef* refs = NULL;
    size_t nref = 0, cref = 0;
    for (int i = 0; i < count; i++)
        for (uint32_t pi = 0; pi < pieces[i].np; pi++) {
            uint64_t t = pieces[i].poly[pi].tag;
            if (!t) continue;
            if (nref == cref) {
                cref = cref ? cref * 2 : 1024;
                CapRef* nr = realloc(refs, cref * sizeof *nr);
                if (!nr) {
                    free(refs);
                    return;
                }
                refs = nr;
            }
            refs[nref].tag = t;
            refs[nref].piece = i;
            refs[nref].poly = pi;
            nref++;
        }
    if (nref > 1) qsort(refs, nref, sizeof *refs, capref_cmp);
    FractureContact* cs = NULL;
    int nc = 0, cc = 0;
    GroupFace* gf = NULL;
    size_t cgf = 0;
    double(*pts)[2] = NULL;
    size_t cpts = 0;
    size_t g0 = 0;
    while (g0 < nref) {
        size_t g1 = g0;
        while (g1 < nref && refs[g1].tag == refs[g0].tag) g1++;
        size_t gn = g1 - g0;
        // the plane's normal from its first face
        const FMesh* m0 = &pieces[refs[g0].piece];
        dv3 n = d3_norm(fm_poly_normal(m0, &m0->poly[refs[g0].poly]));
        dv3 u = fabs(n.x) < 0.9 ? d3_norm(d3_cross(d3(1, 0, 0), n)) : d3_norm(d3_cross(d3(0, 1, 0), n)), v = d3_cross(n, u);
        if (gn > cgf) {
            cgf = gn * 2;
            GroupFace* ng = realloc(gf, cgf * sizeof *ng);
            if (!ng) break;
            gf = ng;
        }
        size_t np = 0;
        for (size_t k = 0; k < gn; k++) np += pieces[refs[g0 + k].piece].poly[refs[g0 + k].poly].n;
        if (np > cpts) {
            cpts = np * 2;
            double(*npt)[2] = realloc(pts, cpts * sizeof *npt);
            if (!npt) break;
            pts = npt;
        }
        size_t w2 = 0;
        bool sides[2] = { false, false };
        for (size_t k = 0; k < gn; k++) {
            const FMesh* P = &pieces[refs[g0 + k].piece];
            const FPoly* pp = &P->poly[refs[g0 + k].poly];
            GroupFace* f = &gf[k];
            f->first = (int)w2;
            f->n = (int)pp->n;
            f->x0 = f->y0 = DBL_MAX;
            f->x1 = f->y1 = -DBL_MAX;
            dv3 c = d3(0, 0, 0);
            for (uint32_t i = 0; i < pp->n; i++) {
                dv3 q = P->v[P->loop[pp->start + i]];
                c = d3_add(c, q);
                double x = d3_dot(q, u), y = d3_dot(q, v);
                pts[w2][0] = x;
                pts[w2][1] = y;
                w2++;
                if (x < f->x0) f->x0 = x;
                if (x > f->x1) f->x1 = x;
                if (y < f->y0) f->y0 = y;
                if (y > f->y1) f->y1 = y;
            }
            f->c3 = d3_scale(c, 1.0 / pp->n);
            f->cx = d3_dot(f->c3, u);
            f->cy = d3_dot(f->c3, v);
            dv3 nn = fm_poly_normal(P, pp);
            f->area = d3_len(nn) * 0.5;
            f->side = d3_dot(nn, n);
            sides[f->side > 0] = true;
        }
        if (!sides[0] || !sides[1]) { // one side only: nothing glued across this plane
            g0 = g1;
            continue;
        }
        for (size_t a0 = 0; a0 < gn;) {
            size_t a1 = a0;
            while (a1 < gn && refs[g0 + a1].piece == refs[g0 + a0].piece) a1++;
            for (size_t b0 = a1; b0 < gn;) {
                size_t b1 = b0;
                while (b1 < gn && refs[g0 + b1].piece == refs[g0 + b0].piece) b1++;
                if ((gf[a0].side > 0) != (gf[b0].side > 0)) {
                    double area[2] = { 0, 0 };
                    dv3 cen = d3(0, 0, 0);
                    for (int sd = 0; sd < 2; sd++) {
                        size_t p0 = sd ? b0 : a0, p1 = sd ? b1 : a1, q0 = sd ? a0 : b0, q1 = sd ? a1 : b1;
                        for (size_t k = p0; k < p1; k++) {
                            const GroupFace* f = &gf[k];
                            bool hit = false;
                            for (size_t q = q0; q < q1 && !hit; q++) hit = gface_contains(&gf[q], (const double(*)[2])pts, f->cx, f->cy);
                            if (!hit) continue;
                            area[sd] += f->area;
                            if (!sd) cen = d3_add(cen, d3_scale(f->c3, f->area));
                        }
                    }
                    double ar = (area[0] + area[1]) * 0.5;
                    if (ar > 0.0 && area[0] > 0.0) {
                        if (nc == cc) {
                            cc = cc ? cc * 2 : 256;
                            FractureContact* ncs = realloc(cs, (size_t)cc * sizeof *ncs);
                            if (!ncs) break;
                            cs = ncs;
                        }
                        FractureContact* fc = &cs[nc++];
                        int pa = refs[g0 + a0].piece, pb = refs[g0 + b0].piece;
                        fc->a = pa < pb ? pa : pb;
                        fc->b = pa < pb ? pb : pa;
                        fc->area = (float)ar;
                        fc->point = v3_from(d3_scale(cen, 1.0 / area[0]));
                        dv3 nab = gf[a0].side > 0 ? n : d3_scale(n, -1.0); // A's outward normal: toward B
                        if (fc->a != pa) nab = d3_scale(nab, -1.0);
                        fc->normal = v3_from(nab);
                        uint64_t pass = refs[g0].tag >> 40;
                        fc->level = pass < (uint64_t)npass ? pass_level[pass] : 0;
                    }
                }
                b0 = b1;
            }
            a0 = a1;
        }
        g0 = g1;
    }
    free(gf);
    free(pts);
    free(refs);
    // a pair cut by several planes (recursion, islands): one contact, the areas summed
    if (nc > 1) qsort(cs, (size_t)nc, sizeof *cs, contact_cmp);
    int w = 0;
    for (int i = 0; i < nc; i++) {
        if (w && cs[w - 1].a == cs[i].a && cs[w - 1].b == cs[i].b) {
            FractureContact* d = &cs[w - 1];
            float t = d->area + cs[i].area;
            d->point = v3_add(v3_scale(d->point, d->area / t), v3_scale(cs[i].point, cs[i].area / t));
            d->normal = v3_norm(v3_add(v3_scale(d->normal, d->area), v3_scale(cs[i].normal, cs[i].area)));
            d->level = d->level < cs[i].level ? d->level : cs[i].level;
            d->area = t;
        } else cs[w++] = cs[i];
    }
    out->contacts = cs;
    out->contact_count = w;
}

// --- The whole fracture ----------------------------------------------------------------------------------------------

typedef struct RecJob {
    const FMesh* piece;
    const FractureSettings* fs;
    uint64_t pass;
    double size;
    uint64_t seed;
    FMesh* out;
    int nout;
    int failed;
} RecJob;

static void rec_job(void* arg, int i) {
    RecJob* j = &((RecJob*)arg)[i];
    // points inside the piece (its own inside test)
    Inside in;
    if (!inside_build(&in, j->piece)) return;
    dv3 lo, hi;
    fm_bounds(j->piece, &lo, &hi);
    dv3 ext = d3_sub(hi, lo);
    int want = j->fs->recursion_count > 1 ? j->fs->recursion_count : 2;
    dv3* pts = malloc((size_t)want * sizeof *pts);
    int n = 0;
    uint64_t rs = j->seed;
    for (int t = 0; pts && n < want && t < want * 200; t++) {
        dv3 q = d3(lo.x + rng_f(&rs) * ext.x, lo.y + rng_f(&rs) * ext.y, lo.z + rng_f(&rs) * ext.z);
        if (inside_test(&in, q)) pts[n++] = q;
    }
    inside_free(&in);
    if (n >= 2) fracture_pass(j->piece, j->fs, pts, n, j->pass, j->size, 0, &j->out, &j->nout, &j->failed);
    free(pts);
}

// A piece's Mesh (recentred on its centre of mass) from its working mesh.
typedef struct PieceJob {
    const Mesh* like;
    FMesh* fm;
    FracturePiece* out;
    const int* level;
    const int* parent;
} PieceJob;

static void piece_job(void* arg, int i) {
    PieceJob* j = arg;
    FMesh* fm = &j->fm[i];
    FracturePiece* pc = &j->out[i];
    dv3 cen;
    double vol = fm_volume(fm, &cen);
    pc->center = v3_from(cen);
    pc->volume = fabs(vol);
    dv3 lo, hi;
    fm_bounds(fm, &lo, &hi);
    pc->size = (float)d3_len(d3_sub(hi, lo));
    pc->cell = i;
    pc->level = j->level[i];
    pc->parent = j->parent[i];
    MeshBuild b;
    mb_init(&b, j->like, false, fm->nv, fm->np, fm->nl);
    for (uint32_t k = 0; k < fm->nv; k++) mb_vert(&b, v3_from(d3_sub(fm->v[k], cen)));
    for (uint32_t pi = 0; pi < fm->np; pi++) {
        const FPoly* pp = &fm->poly[pi];
        mb_face(&b, &fm->loop[pp->start], (const float(*)[2])&fm->uv[pp->start], pp->n, pp->mat, pp->flag);
    }
    mb_finish(&b, &pc->mesh);
}

#define FRAC_MAX_PASSES 4096

bool fracture_mesh(const Mesh* m, const FractureSettings* fs_in, const vec3* points, int npoints, FractureResult* out, int task_id,
                   char* err, int cap) {
    double t0 = tl_time_seconds();
    memset(out, 0, sizeof *out);
    if (err && cap > 0) err[0] = 0;
    FractureSettings fs = *fs_in;
    if (!m || !m->face_count) {
        if (err) snprintf(err, (size_t)cap, "%s", N_("A malha não tem faces"));
        return false;
    }
    int max_slot = 0;
    for (uint32_t f = 0; f < m->face_count; f++)
        if (m->face_mat && m->face_mat[f] > max_slot) max_slot = m->face_mat[f];
    if (fs.interior_slot < 0) fs.interior_slot = max_slot + 1;
    out->interior_slot = fs.interior_slot;
    Prep p;
    if (!prep_build(&p, m, &fs)) {
        prep_free(&p);
        if (err) snprintf(err, (size_t)cap, "%s", N_("Sem memória"));
        return false;
    }
    out->closed_input = p.closed;
    out->input_volume = p.volume;
    if (task_id) task_set_progress(task_id, 0.02f);
    // the sites (mesh space) -> cell space
    int ns = 0;
    dv3* sites = NULL;
    if (points) {
        sites = malloc((size_t)(npoints > 0 ? npoints : 1) * sizeof *sites);
        for (int i = 0; sites && i < npoints; i++) sites[i] = d3_from(points[i]);
        ns = sites ? npoints : 0;
    } else {
        int capn = (fs.pattern == FRAC_PAT_GLASS ? fs.glass_rays * fs.glass_rings + 8 : fs.count) + 8;
        sites = malloc((size_t)capn * sizeof *sites);
        ns = sites ? make_points(&p, m, &fs, sites, capn) : 0;
    }
    for (int i = 0; i < ns; i++) sites[i] = dm3_mul(&p.G, sites[i]);
    ns = dedupe_sites(sites, ns, d3_len(d3_sub(p.hi, p.lo)) * 1e-6);
    if (ns < 1) {
        free(sites);
        prep_free(&p);
        if (err) snprintf(err, (size_t)cap, "%s", N_("Nenhum ponto para fraturar"));
        return false;
    }
    // the mean piece size in the cells' space
    dv3 glo, ghi;
    fm_bounds(&p.fm, &glo, &ghi);
    double gvol = fabs(fm_volume(&p.fm, NULL));
    dv3 gext = d3_sub(ghi, glo);
    if (gvol < 1e-12) gvol = (gext.x + 1e-6) * (gext.y + 1e-6) * (gext.z + 1e-6);
    double size = cbrt(gvol / ns);
    FMesh* pieces = NULL;
    int count = 0, failed = 0;
    static int pass_level_init[2] = { 0, 0 };
    int* pass_level = malloc(FRAC_MAX_PASSES * sizeof *pass_level);
    if (!pass_level) pass_level = pass_level_init;
    pass_level[0] = pass_level[1] = 0;
    int npass = 2;
    double tp0 = tl_time_seconds();
    bool ok = fracture_pass(&p.fm, &fs, sites, ns, 1, size, task_id, &pieces, &count, &failed);
    double tp1 = tl_time_seconds();
    free(sites);
    if (!ok || (task_id && task_cancel_requested(task_id))) {
        for (int i = 0; i < count; i++) fm_free(&pieces[i]);
        free(pieces);
        prep_free(&p);
        if (pass_level != pass_level_init) free(pass_level);
        if (err) snprintf(err, (size_t)cap, "%s", ok ? N_("Cancelado") : N_("Sem memória"));
        return false;
    }
    int* level = calloc((size_t)(count ? count : 1), sizeof *level);
    int* parent = malloc((size_t)(count ? count : 1) * sizeof *parent);
    for (int i = 0; parent && i < count; i++) parent[i] = -1;
    // recursion: some pieces broken again (Blender's Recursion)
    uint64_t rs = (uint64_t)fs.seed * 0x2545F4914F6CDD1Dull + 99u;
    for (int lv = 1; lv <= fs.recursion && level && parent && pass_level != pass_level_init; lv++) {
        int clamp = fs.recursion_clamp > 0 ? fs.recursion_clamp : INT32_MAX;
        int* cand = malloc((size_t)(count ? count : 1) * sizeof *cand);
        double* key = malloc((size_t)(count ? count : 1) * sizeof *key);
        int nc = 0;
        for (int i = 0; cand && key && i < count; i++) {
            if (level[i] != lv - 1) continue;
            dv3 cen;
            double vol = fabs(fm_volume(&pieces[i], &cen));
            double k;
            switch (fs.recursion_select) {
            case FRAC_REC_BIG: k = -vol; break;
            case FRAC_REC_SMALL: k = vol; break;
            case FRAC_REC_IMPACT: k = d3_len(d3_sub(cen, dm3_mul(&p.G, d3_from(fs.impact)))); break;
            default: k = rng_f(&rs); break;
            }
            cand[nc] = i;
            key[nc] = k;
            nc++;
        }
        for (int a = 1; a < nc; a++) { // stable: equal keys keep the piece order
            int ci = cand[a];
            double kk = key[a];
            int b = a - 1;
            while (b >= 0 && key[b] > kk) {
                cand[b + 1] = cand[b];
                key[b + 1] = key[b];
                b--;
            }
            cand[b + 1] = ci;
            key[b + 1] = kk;
        }
        free(key);
        int take = (int)ceil(nc * (fs.recursion_chance > 0 ? fs.recursion_chance : 0.25));
        if (take > nc) take = nc;
        int room = (clamp - count) / (fs.recursion_count > 1 ? fs.recursion_count - 1 : 1);
        if (take > room) take = room;
        if (npass + take >= FRAC_MAX_PASSES) take = FRAC_MAX_PASSES - npass - 1;
        RecJob* jobs = take > 0 ? calloc((size_t)take, sizeof *jobs) : NULL;
        if (!jobs) {
            free(cand);
            break;
        }
        for (int k = 0; k < take; k++) {
            jobs[k].piece = &pieces[cand[k]];
            jobs[k].fs = &fs;
            jobs[k].pass = (uint64_t)npass;
            pass_level[npass++] = lv;
            double pv = fabs(fm_volume(&pieces[cand[k]], NULL));
            jobs[k].size = cbrt((pv > 1e-15 ? pv : 1e-15) / (fs.recursion_count > 1 ? fs.recursion_count : 2));
            jobs[k].seed = rng_next(&rs);
        }
        tl_parallel_for(take, rec_job, jobs);
        int add = 0;
        for (int k = 0; k < take; k++) add += jobs[k].nout;
        FMesh* np2 = realloc(pieces, (size_t)(count + add + 1) * sizeof *np2);
        if (np2) pieces = np2;
        int* nl2 = realloc(level, (size_t)(count + add + 1) * sizeof *nl2);
        if (nl2) level = nl2;
        int* npar = realloc(parent, (size_t)(count + add + 1) * sizeof *npar);
        if (npar) parent = npar;
        for (int k = 0; k < take; k++) {
            if (!np2 || !nl2 || !npar) {
                for (int q = 0; q < jobs[k].nout; q++) fm_free(&jobs[k].out[q]);
            } else if (jobs[k].nout > 0) {
                int pi = cand[k];
                for (int q = 0; q < jobs[k].nout; q++) {
                    pieces[count] = jobs[k].out[q];
                    level[count] = lv;
                    parent[count] = pi;
                    count++;
                }
                failed += jobs[k].failed;
                level[pi] = -1 - lv; // broken: its children replace it
            }
            free(jobs[k].out);
        }
        free(jobs);
        free(cand);
        if (!np2 || !nl2 || !npar) break;
    }
    // the cluster of each piece: the first level piece it came from (its index among the kept pieces)
    int* newidx = malloc((size_t)(count ? count : 1) * sizeof *newidx);
    int* top = malloc((size_t)(count ? count : 1) * sizeof *top);
    for (int i = 0; newidx && top && i < count; i++) {
        int t = i;
        while (parent && parent[t] >= 0) t = parent[t];
        top[i] = t;
    }
    // back to mesh space, slivers dropped
    double vol_eps = p.volume * 1e-9;
    FMesh* final = malloc((size_t)(count ? count : 1) * sizeof *final);
    int* flevel = malloc((size_t)(count ? count : 1) * sizeof *flevel);
    int* fparent = malloc((size_t)(count ? count : 1) * sizeof *fparent);
    int nf = 0;
    for (int i = 0; i < count; i++) {
        FMesh* fm = &pieces[i];
        bool keep = final && flevel && fparent && newidx && top && level && level[i] >= 0;
        if (keep) {
            for (uint32_t k = 0; k < fm->nv; k++) fm->v[k] = dm3_mul(&p.Ginv, fm->v[k]);
            keep = fabs(fm_volume(fm, NULL)) > vol_eps && fm->np >= 4;
        }
        if (!keep) {
            if (level && level[i] >= 0) {
                out->dropped++;
                out->dropped_volume += fabs(fm_volume(fm, NULL));
            }
            fm_free(fm);
            continue;
        }
        final[nf] = *fm;
        flevel[nf] = level[i];
        fparent[nf] = parent && parent[i] >= 0 ? top[i] : -1; // remapped to the cluster id below
        nf++;
    }
    free(pieces);
    free(top);
    free(newidx);
    free(level);
    free(parent);
    if (task_id) task_set_progress(task_id, 0.92f);
    double tc0 = tl_time_seconds();
    find_contacts(final, nf, pass_level, npass, out);
    double tc1 = tl_time_seconds();
    if (pass_level != pass_level_init) free(pass_level);
    out->pieces = calloc((size_t)(nf ? nf : 1), sizeof *out->pieces);
    out->failed_faces = failed;
    if (out->pieces) {
        PieceJob pj = { m, final, out->pieces, flevel, fparent };
        if (nf > 1) tl_parallel_for(nf, piece_job, &pj);
        else if (nf == 1) piece_job(&pj, 0);
    }
    for (int i = 0; i < nf; i++) fm_free(&final[i]);
    out->count = out->pieces ? nf : 0;
    free(final);
    free(flevel);
    free(fparent);
    prep_free(&p);
    out->ms = (tl_time_seconds() - t0) * 1000.0;
    if (getenv("TLENDER_FRACTURE_PROFILE"))
        printf("    fratura: preparo %.1f ms, células %.1f ms, contatos %.1f ms, malhas %.1f ms\n", (tp0 - t0) * 1e3,
               (tp1 - tp0) * 1e3, (tc1 - tc0) * 1e3, (tl_time_seconds() - tc1) * 1e3);
    if (getenv("TLENDER_FRACTURE_PROFILE")) {
        printf("    células (CPU, todas as threads): célula %.1f, juntar %.1f, dentro %.1f, recortar %.1f, faces internas %.1f, ilhas %.1f ms\n",
               g_prof[0] / 1e3, g_prof[1] / 1e3, g_prof[2] / 1e3, g_prof[3] / 1e3, g_prof[4] / 1e3, g_prof[5] / 1e3);
        for (int i = 0; i < 6; i++) g_prof[i] = 0;
    }
    if (task_id) task_set_progress(task_id, 1.0f);
    if (!out->count && err) snprintf(err, (size_t)cap, "%s", N_("A fratura não gerou peças"));
    return out->count > 0;
}

void fracture_result_free(FractureResult* r) {
    for (int i = 0; i < r->count; i++) mesh_free(&r->pieces[i].mesh);
    free(r->pieces);
    free(r->contacts);
    memset(r, 0, sizeof *r);
}

double fracture_mesh_volume(const Mesh* m, vec3* centroid) {
    double vol = 0.0, cx = 0, cy = 0, cz = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s = m->face_start[f], n = m->face_size[f];
        dv3 a = d3_from(m->co[m->loops[s]]);
        for (uint32_t i = 1; i + 1 < n; i++) {
            dv3 b = d3_from(m->co[m->loops[s + i]]), c = d3_from(m->co[m->loops[s + i + 1]]);
            double v6 = d3_dot(a, d3_cross(b, c));
            vol += v6;
            cx += (a.x + b.x + c.x) * v6;
            cy += (a.y + b.y + c.y) * v6;
            cz += (a.z + b.z + c.z) * v6;
        }
    }
    if (centroid)
        *centroid = fabs(vol) > 1e-300 ? v3((float)(cx / (4 * vol)), (float)(cy / (4 * vol)), (float)(cz / (4 * vol))) : v3(0, 0, 0);
    return vol / 6.0;
}

void fracture_mesh_open_edges(const Mesh* m, int* boundary, int* nonmanifold) {
    *boundary = *nonmanifold = 0;
    EMap e;
    if (!emap_init(&e, m->loop_count)) return;
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s = m->face_start[f], n = m->face_size[f];
        for (uint32_t i = 0; i < n; i++) {
            uint32_t a = m->loops[s + i], b = m->loops[s + (i + 1) % n];
            uint32_t lo = a < b ? a : b, hi = a < b ? b : a;
            uint32_t* c = emap_get(&e, (uint64_t)lo << 32 | hi, 0, NULL);
            if (c) (*c)++;
        }
    }
    for (uint32_t i = 0; i < e.cap; i++) {
        if (e.key[i] == UINT64_MAX) continue;
        if (e.val[i] == 1) (*boundary)++;
        else if (e.val[i] > 2) (*nonmanifold)++;
    }
    emap_free(&e);
}

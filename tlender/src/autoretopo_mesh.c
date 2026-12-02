// Automatic retopology, the mesh side (autoretopo_internal.h): the quad graph extracted from the position field, its
// faces, the cleanup, the Catmull-Clark split, the relaxation on the surface and the mirror.
#include "autoretopo_internal.h"

#include <float.h>
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"

static vec3 tproj(vec3 v, vec3 n) { return v3_sub(v, v3_scale(n, v3_dot(n, v))); }

static vec3 nrmz(vec3 v, vec3 f) {
    float l = v3_len(v);
    return l > 1e-20f ? v3_scale(v, 1.0f / l) : f;
}

static vec3 any_tan(vec3 n) {
    vec3 a = fabsf(n.x) < 0.9f ? v3(1, 0, 0) : v3(0, 1, 0);
    return nrmz(tproj(a, n), v3(1, 0, 0));
}

static uint64_t ek(uint32_t a, uint32_t b) { return a < b ? ((uint64_t)a << 32) | b : ((uint64_t)b << 32) | a; }

// ---------------------------------------------------------------------------
// ArMesh
// ---------------------------------------------------------------------------

void ar_mesh_free(ArMesh* m) {
    free(m->p);
    free(m->kind);
    free(m->fstart);
    free(m->fv);
    memset(m, 0, sizeof *m);
}

static bool am_vert(ArMesh* m, vec3 p, uint8_t kind) {
    if (m->nv == m->nv_cap) {
        uint32_t cap = m->nv_cap ? m->nv_cap * 2 : 1024;
        void* a = realloc(m->p, sizeof *m->p * cap);
        if (!a) return false;
        m->p = a;
        void* b = realloc(m->kind, cap);
        if (!b) return false;
        m->kind = b;
        m->nv_cap = cap;
    }
    m->p[m->nv] = p;
    m->kind[m->nv++] = kind;
    return true;
}

static bool am_face(ArMesh* m, const uint32_t* v, uint32_t n) {
    if (!m->fstart) {
        m->fstart = malloc(sizeof *m->fstart * 1024);
        if (!m->fstart) return false;
        m->fstart[0] = 0;
        m->nf_cap = 1023;
    }
    if (m->nf == m->nf_cap) {
        uint32_t cap = m->nf_cap * 2;
        void* a = realloc(m->fstart, sizeof *m->fstart * (cap + 1));
        if (!a) return false;
        m->fstart = a;
        m->nf_cap = cap;
    }
    uint32_t at = m->fstart[m->nf];
    if (at + n > m->nfv_cap) {
        uint32_t cap = m->nfv_cap ? m->nfv_cap * 2 : 4096;
        while (cap < at + n) cap *= 2;
        void* a = realloc(m->fv, sizeof *m->fv * cap);
        if (!a) return false;
        m->fv = a;
        m->nfv_cap = cap;
    }
    memcpy(m->fv + at, v, sizeof *v * n);
    m->nf++;
    m->fstart[m->nf] = at + n;
    return true;
}

static inline uint32_t fsize(const ArMesh* m, uint32_t f) { return m->fstart[f + 1] - m->fstart[f]; }

// Directed half-edges of the faces sorted by key, to find each face edge's twin.
typedef struct HalfEdges {
    uint64_t* key;   // (a << 32 | b) of the directed edge a -> b
    uint32_t* val;   // face << 4 | corner (corners up to 15 per face are enough; larger faces never twin-search)
    uint32_t n;
} HalfEdges;

static void he_free(HalfEdges* h) {
    free(h->key);
    free(h->val);
    memset(h, 0, sizeof *h);
}

static bool he_build(HalfEdges* h, const ArMesh* m) {
    memset(h, 0, sizeof *h);
    uint32_t n = m->fstart ? m->fstart[m->nf] : 0;
    h->key = malloc(sizeof *h->key * (n + 1));
    h->val = malloc(sizeof *h->val * (n + 1));
    if (!h->key || !h->val) return false;
    for (uint32_t f = 0; f < m->nf; f++) {
        uint32_t s = m->fstart[f], k = fsize(m, f);
        for (uint32_t i = 0; i < k; i++) {
            uint32_t a = m->fv[s + i], b = m->fv[s + (i + 1) % k];
            h->key[h->n] = ((uint64_t)a << 32) | b;
            h->val[h->n++] = (f << 4) | (i < 15 ? i : 15);
        }
    }
    ar_sort_kv_public(h->key, h->val, h->n);
    return true;
}

static uint32_t he_find(const HalfEdges* h, uint32_t a, uint32_t b) {
    uint64_t k = ((uint64_t)a << 32) | b;
    uint32_t lo = 0, hi = h->n;
    while (lo < hi) {
        uint32_t mid = (lo + hi) / 2;
        if (h->key[mid] < k) lo = mid + 1;
        else hi = mid;
    }
    return lo < h->n && h->key[lo] == k ? h->val[lo] >> 4 : UINT32_MAX;
}

// Removes faces marked dead and vertices no face uses.
static bool am_compact(ArMesh* m, const uint8_t* dead) {
    uint32_t* remap = malloc(sizeof *remap * (m->nv + 1));
    if (!remap) return false;
    for (uint32_t v = 0; v < m->nv; v++) remap[v] = UINT32_MAX;
    uint32_t nf = 0, at = 0;
    for (uint32_t f = 0; f < m->nf; f++) {
        if (dead && dead[f]) continue;
        uint32_t s = m->fstart[f], k = fsize(m, f);
        for (uint32_t i = 0; i < k; i++) {
            uint32_t v = m->fv[s + i];
            if (remap[v] == UINT32_MAX) remap[v] = 0;
        }
        memmove(m->fv + at, m->fv + s, sizeof *m->fv * k);
        m->fstart[nf] = at;
        at += k;
        nf++;
    }
    m->fstart[nf] = at;
    m->nf = nf;
    uint32_t nv = 0;
    for (uint32_t v = 0; v < m->nv; v++) {
        if (remap[v] == UINT32_MAX) continue;
        remap[v] = nv;
        m->p[nv] = m->p[v];
        m->kind[nv] = m->kind[v];
        nv++;
    }
    m->nv = nv;
    for (uint32_t i = 0; i < at; i++) m->fv[i] = remap[m->fv[i]];
    free(remap);
    return true;
}

// ---------------------------------------------------------------------------
// Features (the final snapping)
// ---------------------------------------------------------------------------

void ar_features_free(ArFeatures* f) {
    free(f->seg);
    free(f->corner);
    free(f->bstart);
    free(f->items);
    memset(f, 0, sizeof *f);
}

static uint32_t cell_hash(int x, int y, int z, uint32_t size) {
    uint32_t h = (uint32_t)x * 73856093u ^ (uint32_t)y * 19349663u ^ (uint32_t)z * 83492791u;
    return h & (size - 1);
}

bool ar_features_build(ArContext* c) {
    ArFeatures* f = &c->feat;
    ar_features_free(f);
    ArLevel* l = &c->lv[0];
    uint32_t ns = 0, nc = 0;
    for (uint32_t e = 0; e < c->ne; e++) ns += c->eflag[e] & 1;
    for (uint32_t v = 0; v < l->n; v++) nc += l->ctype[v] == AR_CORNER;
    f->seg = malloc(sizeof *f->seg * (ns + 1));
    f->corner = malloc(sizeof *f->corner * (nc + 1));
    if (!f->seg || !f->corner) return false;
    for (uint32_t e = 0; e < c->ne; e++)
        if (c->eflag[e] & 1) {
            f->seg[f->seg_count][0] = c->p[(uint32_t)(c->ekeys[e] >> 32)];
            f->seg[f->seg_count++][1] = c->p[(uint32_t)c->ekeys[e]];
        }
    for (uint32_t v = 0; v < l->n; v++)
        if (l->ctype[v] == AR_CORNER) f->corner[f->corner_count++] = l->p[v];
    f->cell = c->h;
    uint32_t size = 1024;
    while (size < (ns + nc) * 2 && size < (1u << 26)) size <<= 1;
    f->grid_size = size;
    f->bstart = calloc(size + 2, sizeof *f->bstart);
    if (!f->bstart) return false;
    // two passes: count and fill (a segment in every cell its box touches)
    for (int pass = 0; pass < 2; pass++) {
        uint32_t* at = NULL;
        if (pass) {
            for (uint32_t b = 0; b < size; b++) f->bstart[b + 1] += f->bstart[b];
            f->items = malloc(sizeof *f->items * (f->bstart[size] + 1));
            at = malloc(sizeof *at * (size + 1));
            if (!f->items || !at) {
                free(at);
                return false;
            }
            memcpy(at, f->bstart, sizeof *at * size);
        }
        for (uint32_t s = 0; s < f->seg_count + f->corner_count; s++) {
            vec3 a, b;
            if (s < f->seg_count) {
                a = v3_min(f->seg[s][0], f->seg[s][1]);
                b = v3_max(f->seg[s][0], f->seg[s][1]);
            } else {
                a = b = f->corner[s - f->seg_count];
            }
            int x0 = (int)floorf(a.x / f->cell), y0 = (int)floorf(a.y / f->cell), z0 = (int)floorf(a.z / f->cell);
            int x1 = (int)floorf(b.x / f->cell), y1 = (int)floorf(b.y / f->cell), z1 = (int)floorf(b.z / f->cell);
            if (x1 - x0 > 8) x1 = x0 + 8;
            if (y1 - y0 > 8) y1 = y0 + 8;
            if (z1 - z0 > 8) z1 = z0 + 8;
            for (int z = z0; z <= z1; z++)
                for (int y = y0; y <= y1; y++)
                    for (int x = x0; x <= x1; x++) {
                        uint32_t h = cell_hash(x, y, z, size);
                        if (!pass) f->bstart[h + 1]++;
                        else f->items[at[h]++] = s < f->seg_count ? s : ((s - f->seg_count) | 0x80000000u);
                    }
        }
        free(at);
    }
    return true;
}

bool ar_feature_snap(const ArContext* c, vec3 p, float radius, bool corners_only, vec3* out) {
    const ArFeatures* f = &c->feat;
    if (!f->bstart || (!f->seg_count && !f->corner_count)) return false;
    int x0 = (int)floorf((p.x - radius) / f->cell), x1 = (int)floorf((p.x + radius) / f->cell);
    int y0 = (int)floorf((p.y - radius) / f->cell), y1 = (int)floorf((p.y + radius) / f->cell);
    int z0 = (int)floorf((p.z - radius) / f->cell), z1 = (int)floorf((p.z + radius) / f->cell);
    float best = radius * radius, bestc = best;
    vec3 bp = p, bc = p;
    bool found = false, foundc = false;
    for (int z = z0; z <= z1; z++)
        for (int y = y0; y <= y1; y++)
            for (int x = x0; x <= x1; x++) {
                uint32_t h = cell_hash(x, y, z, f->grid_size);
                for (uint32_t k = f->bstart[h]; k < f->bstart[h + 1]; k++) {
                    uint32_t it = f->items[k];
                    if (it & 0x80000000u) {
                        vec3 q = f->corner[it & 0x7fffffffu];
                        vec3 d = v3_sub(q, p);
                        float d2 = v3_dot(d, d);
                        if (d2 < bestc) {
                            bestc = d2;
                            bc = q;
                            foundc = true;
                        }
                        continue;
                    }
                    if (corners_only) continue;
                    vec3 a = f->seg[it][0], ab = v3_sub(f->seg[it][1], a);
                    float L2 = v3_dot(ab, ab);
                    float t = L2 > 0.0f ? clampf(v3_dot(v3_sub(p, a), ab) / L2, 0.0f, 1.0f) : 0.0f;
                    vec3 q = v3_add(a, v3_scale(ab, t));
                    vec3 d = v3_sub(q, p);
                    float d2 = v3_dot(d, d);
                    if (d2 < best) {
                        best = d2;
                        bp = q;
                        found = true;
                    }
                }
            }
    if (foundc) {
        *out = bc;
        return true;
    }
    if (found) *out = bp;
    return found;
}

// ---------------------------------------------------------------------------
// Extraction
// ---------------------------------------------------------------------------

static uint32_t uf_find(uint32_t* parent, uint32_t x) {
    while (parent[x] != x) {
        parent[x] = parent[parent[x]];
        x = parent[x];
    }
    return x;
}

// Lattice coordinates (frame rotated k quarter turns): the frame (q, t) -> (t, -q) per turn.
// ---------------------------------------------------------------------------
// Lattice consistency (QuadriFlow's idea): every edge of the extraction level carries the integer step T between its
// two lattice nodes (in its first vertex's frame) and the quarter turns k between the frames. Around a triangle the
// steps must add up to zero; where they don't (a position singularity, the "dislocation" Instant Meshes leaves) the
// sum D is a small integer vector. The charges are cancelled in pairs (or sent into an orientation singularity or a
// border) by changing T along the cheapest path between them in the dual graph, so the extraction meets fewer
// triangle / pentagon pairs. QuadriFlow solves it as one min-cost flow; here a greedy nearest-partner search, which on
// the test shapes is about neutral (better on the torus and blobs, worse on the sphere): off unless TLR_FIX is set.
// ---------------------------------------------------------------------------

static void rot_vec(int k, const int in[2], int out[2]) { // R^k, R(u, v) = (-v, u)
    int u = in[0], v = in[1];
    switch (k & 3) {
    case 0: out[0] = u, out[1] = v; break;
    case 1: out[0] = -v, out[1] = u; break;
    case 2: out[0] = -u, out[1] = -v; break;
    default: out[0] = v, out[1] = -u; break;
    }
}

typedef struct LTri {
    uint32_t v[3];   // level vertices, the winding of the input
    uint32_t e[3];   // edge ids of (v0 v1), (v1 v2), (v2 v0)
    int8_t sgn[3];   // +1: the edge is stored from this triangle's corner (v[i] < v[i+1]), -1 the other way
    int8_t rot[3];   // the frame of corner i relative to corner 0 (quarter turns)
    int8_t index;    // orientation index (0 regular)
    int8_t sink;     // absorbs charges (orientation singular, by a border or a non-manifold edge)
    int D[2];        // the steps' sum in corner 0's frame
} LTri;

static uint32_t edge_find(const uint64_t* keys, uint32_t ne, uint32_t a, uint32_t b) {
    uint64_t k = a < b ? ((uint64_t)a << 32) | b : ((uint64_t)b << 32) | a;
    uint32_t lo = 0, hi = ne;
    while (lo < hi) {
        uint32_t mid = (lo + hi) / 2;
        if (keys[mid] < k) lo = mid + 1;
        else hi = mid;
    }
    return lo < ne && keys[lo] == k ? lo : UINT32_MAX;
}

// The step of corner i to corner i + 1 in corner i's frame, and the turns from corner i + 1's frame to corner i's.
static void tri_edge(const LTri* t, int i, const uint64_t* keys, int32_t (*T)[2], const int8_t* kk, int out[2], int* k) {
    uint32_t e = t->e[i];
    if (t->sgn[i] > 0) {
        out[0] = T[e][0];
        out[1] = T[e][1];
        *k = kk[e];
    } else { // stored from the other end: T_ab = -R^(k_ab) T_ba, k_ab = -k_ba
        int kab = (-kk[e]) & 3, tmp[2] = { T[e][0], T[e][1] };
        rot_vec(kab, tmp, out);
        out[0] = -out[0];
        out[1] = -out[1];
        *k = kab;
    }
    (void)keys;
}

static void tri_update(LTri* t, const uint64_t* keys, int32_t (*T)[2], const int8_t* kk) {
    int acc = 0, D[2] = { 0, 0 };
    for (int i = 0; i < 3; i++) {
        int s[2], k, r[2];
        tri_edge(t, i, keys, T, kk, s, &k);
        t->rot[i] = (int8_t)(acc & 3);
        rot_vec(acc, s, r);
        D[0] += r[0];
        D[1] += r[1];
        acc += k;
    }
    t->index = (int8_t)(acc & 3);
    t->D[0] = D[0];
    t->D[1] = D[1];
}

// How triangle t's sum depends on edge e's stored step: D += s R^p T_e.
static bool tri_coeff(const LTri* t, uint32_t e, const int8_t* kk, int* s, int* p) {
    for (int i = 0; i < 3; i++) {
        if (t->e[i] != e) continue;
        if (t->sgn[i] > 0) {
            *s = 1;
            *p = t->rot[i];
        } else {
            *s = -1;
            *p = (t->rot[i] - kk[e]) & 3; // R^(rot_i) R^(k_ab) with k_ab = -k_e
        }
        return true;
    }
    return false;
}

static bool fix_lattice(ArContext* c, int L, const uint64_t* keys, uint32_t ne, int32_t (*T)[2], const int8_t* kk,
                        const float (*g)[2]) {
    const ArLevel* l = &c->lv[L];
    // the input's triangles on the level's vertices (vertex clustering), each once
    uint64_t* tk = malloc(sizeof *tk * (c->nt + 1));
    uint32_t* tv = malloc(sizeof *tv * (c->nt + 1));
    if (!tk || !tv) {
        free(tk);
        free(tv);
        return false;
    }
    uint32_t nt = 0;
    bool big = l->n >= (1u << 21);
    for (uint32_t t = 0; t < c->nt && !big; t++) {
        uint32_t v[3];
        for (int k = 0; k < 3; k++) {
            uint32_t x = c->tri[t][k];
            for (int li = 0; li < L; li++) x = c->lv[li].up[x];
            v[k] = x;
        }
        if (v[0] == v[1] || v[1] == v[2] || v[0] == v[2]) continue;
        uint32_t a = v[0], b = v[1], d = v[2];
        uint32_t lo = a < b ? (a < d ? a : d) : (b < d ? b : d), hi = a > b ? (a > d ? a : d) : (b > d ? b : d);
        uint32_t mid = a + b + d - lo - hi;
        tk[nt] = ((uint64_t)lo << 42) | ((uint64_t)mid << 21) | hi;
        tv[nt++] = t;
    }
    if (big) { // more vertices than the keys hold: no fix (the extraction as Instant Meshes does it)
        free(tk);
        free(tv);
        return true;
    }
    ar_sort_kv_public(tk, tv, nt);
    LTri* tris = malloc(sizeof *tris * (nt + 1));
    if (!tris) {
        free(tk);
        free(tv);
        return false;
    }
    uint32_t n = 0;
    for (uint32_t i = 0; i < nt; i++) {
        if (i && tk[i] == tk[i - 1]) continue;
        uint32_t t = tv[i];
        LTri* q = &tris[n];
        memset(q, 0, sizeof *q);
        for (int k = 0; k < 3; k++) {
            uint32_t x = c->tri[t][k];
            for (int li = 0; li < L; li++) x = c->lv[li].up[x];
            q->v[k] = x;
        }
        bool ok = true;
        for (int k = 0; k < 3 && ok; k++) {
            uint32_t a = q->v[k], b = q->v[(k + 1) % 3];
            q->e[k] = edge_find(keys, ne, a, b);
            q->sgn[k] = a < b ? 1 : -1;
            ok = q->e[k] != UINT32_MAX;
        }
        if (!ok) continue;
        tri_update(q, keys, T, kk);
        n++;
    }
    free(tk);
    free(tv);
    // dual graph: per edge its triangles (more than 2, or 1: the triangles are sinks)
    uint32_t* et = malloc(sizeof *et * 2 * (ne + 1));
    uint8_t* ecount = calloc(ne + 1, 1);
    if (!et || !ecount) {
        free(et);
        free(ecount);
        free(tris);
        return false;
    }
    for (uint32_t t = 0; t < n; t++)
        for (int k = 0; k < 3; k++) {
            uint32_t e = tris[t].e[k];
            if (ecount[e] < 2) et[e * 2 + ecount[e]] = t;
            if (ecount[e] < 255) ecount[e]++;
        }
    for (uint32_t t = 0; t < n; t++) {
        LTri* q = &tris[t];
        q->sink = q->index != 0;
        for (int k = 0; k < 3; k++) q->sink |= ecount[q->e[k]] != 2;
        for (int k = 0; k < 3; k++) q->sink |= (l->ctype[q->v[k]] == AR_CORNER); // corners pin the lattice
    }
    // charges cancelled one unit at a time, along the cheapest path: a step changed away from the real offset between
    // its nodes costs (its error grows), one that was ambiguous costs little (QuadriFlow's flow costs)
    uint32_t* heap = malloc(sizeof *heap * (n + 1));
    float* dist = malloc(sizeof *dist * (n + 1));
    uint32_t* par = malloc(sizeof *par * (n + 1));
    uint32_t* pedge = malloc(sizeof *pedge * (n + 1));
    int (*tu)[2] = malloc(sizeof *tu * (n + 1)); // the unit transported into each reached triangle's frame
    uint32_t* stamp = calloc(n + 1, sizeof *stamp);
    uint8_t* done = calloc(n + 1, 1);
    if (!heap || !dist || !par || !pedge || !tu || !stamp || !done) {
        free(heap);
        free(dist);
        free(par);
        free(pedge);
        free(tu);
        free(stamp);
        free(done);
        free(et);
        free(ecount);
        free(tris);
        return false;
    }
    uint32_t round = 0, moved = 0, left = 0;
    const uint32_t max_visit = 20000;
    const float max_cost = getenv("TLR_MAXCOST") ? (float)atof(getenv("TLR_MAXCOST")) : 3.0f;
    for (uint32_t t0 = 0; t0 < n; t0++) {
        for (int guard = 0; guard < 8; guard++) {
            LTri* src = &tris[t0];
            if (src->sink || (src->D[0] == 0 && src->D[1] == 0)) break;
            int u[2] = { 0, 0 };
            if (src->D[0]) u[0] = src->D[0] > 0 ? 1 : -1;
            else u[1] = src->D[1] > 0 ? 1 : -1;
            round++;
            uint32_t hn = 0, visited = 0, found = UINT32_MAX;
#define HLESS(x, y) (dist[heap[x]] < dist[heap[y]])
#define HSWAP(x, y)              \
    do {                         \
        uint32_t tmp_ = heap[x]; \
        heap[x] = heap[y];       \
        heap[y] = tmp_;          \
    } while (0)
            stamp[t0] = round;
            dist[t0] = 0.0f;
            par[t0] = UINT32_MAX;
            tu[t0][0] = u[0];
            tu[t0][1] = u[1];
            done[t0] = 0;
            heap[hn++] = t0;
            while (hn && found == UINT32_MAX && visited < max_visit) {
                uint32_t a = heap[0];
                heap[0] = heap[--hn];
                for (uint32_t i = 0;;) { // sift down
                    uint32_t l2 = 2 * i + 1, r2 = l2 + 1, m2 = i;
                    if (l2 < hn && HLESS(l2, m2)) m2 = l2;
                    if (r2 < hn && HLESS(r2, m2)) m2 = r2;
                    if (m2 == i) break;
                    HSWAP(i, m2);
                    i = m2;
                }
                if (done[a] && stamp[a] == round) continue;
                done[a] = 1;
                visited++;
                if (dist[a] > max_cost) break;
                if (a != t0 && (tris[a].sink || tris[a].D[0] * tu[a][0] + tris[a].D[1] * tu[a][1] < 0)) {
                    found = a;
                    break;
                }
                for (int k = 0; k < 3; k++) {
                    uint32_t e = tris[a].e[k];
                    if (ecount[e] != 2) continue;
                    uint32_t b = et[e * 2] == a ? et[e * 2 + 1] : et[e * 2];
                    if (stamp[b] == round && done[b]) continue;
                    int sa, pa, sb, pb;
                    if (!tri_coeff(&tris[a], e, kk, &sa, &pa) || !tri_coeff(&tris[b], e, kk, &sb, &pb)) continue;
                    int delta[2], tmp[2] = { -tu[a][0] * sa, -tu[a][1] * sa }, ub[2];
                    rot_vec(-pa, tmp, delta); // s_a R^pa delta = -u_a
                    float e0x = (float)T[e][0] - g[e][0], e0y = (float)T[e][1] - g[e][1];
                    float e1x = e0x + (float)delta[0], e1y = e0y + (float)delta[1];
                    float cost = fmaxf(0.0f, (e1x * e1x + e1y * e1y) - (e0x * e0x + e0y * e0y)) + 0.02f;
                    float nd = dist[a] + cost;
                    if (stamp[b] == round && nd >= dist[b]) continue;
                    rot_vec(pb, delta, ub);
                    stamp[b] = round;
                    done[b] = 0;
                    dist[b] = nd;
                    par[b] = a;
                    pedge[b] = e;
                    tu[b][0] = ub[0] * sb;
                    tu[b][1] = ub[1] * sb;
                    if (hn < n) { // push (duplicates are skipped when popped)
                        heap[hn] = b;
                        for (uint32_t i = hn++; i > 0;) {
                            uint32_t p2 = (i - 1) / 2;
                            if (!HLESS(i, p2)) break;
                            HSWAP(i, p2);
                            i = p2;
                        }
                    }
                }
            }
#undef HLESS
#undef HSWAP
            if (found == UINT32_MAX) {
                left++;
                break;
            }
            // the steps along the path change by the transported unit
            for (uint32_t b = found; par[b] != UINT32_MAX; b = par[b]) {
                uint32_t a = par[b], e = pedge[b];
                int sa, pa;
                tri_coeff(&tris[a], e, kk, &sa, &pa);
                int delta[2], tmp[2] = { -tu[a][0] * sa, -tu[a][1] * sa };
                rot_vec(-pa, tmp, delta);
                T[e][0] += delta[0];
                T[e][1] += delta[1];
                for (int s = 0; s < 2; s++) tri_update(&tris[et[e * 2 + s]], keys, T, kk);
            }
            moved++;
        }
    }
    if (getenv("TLENDER_RETOPO_DEBUG")) {
        uint32_t charged = 0, sinks = 0;
        for (uint32_t t = 0; t < n; t++) {
            charged += !tris[t].sink && (tris[t].D[0] || tris[t].D[1]);
            sinks += tris[t].sink;
        }
        printf("    [rede] %u triângulos (%u sumidouros), %u unidades movidas, %u cargas ficaram\n", n, sinks, moved, charged);
    }
    (void)left;
    free(heap);
    free(dist);
    free(done);
    free(par);
    free(pedge);
    free(tu);
    free(stamp);
    free(et);
    free(ecount);
    free(tris);
    return true;
}

static void rot_coords(int k, const int in[2], int out[2]) {
    k &= 3;
    int u = in[0], v = in[1];
    switch (k) {
    case 0: out[0] = u, out[1] = v; break;
    case 1: out[0] = v, out[1] = -u; break;
    case 2: out[0] = -u, out[1] = -v; break;
    default: out[0] = -v, out[1] = u; break;
    }
}

typedef struct ClassJob {
    const ArLevel* l;
    const uint64_t* keys;
    int8_t* cls; // 0 none, 1 collapse, 2 adjacent
    float* err;  // distance between the matched lattice points
    int32_t (*T)[2]; // the step between the two nodes (in the first vertex's frame)
    int8_t* kk;      // quarter turns from the second vertex's frame to the first's
    float (*g)[2];    // the continuous offset between the two nodes (lattice units, first vertex's frame)
    uint32_t ne, chunk;
} ClassJob;

static void class_job(void* arg, int k) {
    ClassJob* j = arg;
    const ArLevel* l = j->l;
    uint32_t e0 = (uint32_t)k * j->chunk, e1 = e0 + j->chunk < j->ne ? e0 + j->chunk : j->ne;
    for (uint32_t e = e0; e < e1; e++) {
        uint32_t a = (uint32_t)(j->keys[e] >> 32), b = (uint32_t)j->keys[e];
        int r0, r1;
        ar_compat_orient_index(l->q[a], l->nrm[a], l->q[b], l->nrm[b], &r0, &r1);
        int s0[2], s1[2], c0[2], c1[2];
        float err;
        float s = 0.5f * (l->scale[a] + l->scale[b]);
        ar_compat_position_index(l->p[a], l->nrm[a], l->q[a], l->o[a], l->p[b], l->nrm[b], l->q[b], l->o[b], s, s0, s1, &err);
        rot_coords(r0, s0, c0);
        rot_coords(r1, s1, c1);
        int dx = abs(c0[0] - c1[0]), dy = abs(c0[1] - c1[1]);
        j->cls[e] = (dx == 0 && dy == 0) ? 1 : ((dx + dy == 1) ? 2 : 0);
        int kk = (r0 - r1) & 3, rs[2];
        rot_vec(kk, s1, rs);
        j->T[e][0] = s0[0] - rs[0];
        j->T[e][1] = s0[1] - rs[1];
        j->kk[e] = (int8_t)kk;
        vec3 d = v3_sub(l->o[b], l->o[a]);
        j->g[e][0] = v3_dot(d, l->q[a]) / s;
        j->g[e][1] = v3_dot(d, v3_cross(l->nrm[a], l->q[a])) / s;
        j->err[e] = err / s;
    }
}

typedef struct Cluster {
    vec3 p, n, q;
    float w, qw;
    uint8_t kind; // AR_* | plane bits << 4 | 8 open boundary
} Cluster;

bool ar_extract(ArContext* c, ArMesh* out) {
    memset(out, 0, sizeof *out);
    int L = c->extract_level;
    ArLevel* l = &c->lv[L];
    // flags of the extraction level's vertices: symmetry planes and open boundaries of the level 0 vertices they hold
    uint8_t* fl = calloc(l->n + 1, 1);
    uint8_t* f0 = calloc(c->lv[0].n + 1, 1);
    if (!fl || !f0) {
        free(fl);
        free(f0);
        return false;
    }
    for (uint32_t e = 0; e < c->ne; e++)
        if (c->eflag[e] & 2) f0[(uint32_t)(c->ekeys[e] >> 32)] = f0[(uint32_t)c->ekeys[e]] = 8;
    for (uint32_t v = 0; v < c->lv[0].n; v++) {
        uint8_t b = (uint8_t)(f0[v] | (c->vplane[v] << 4));
        uint32_t x = v;
        for (int li = 0; li < L; li++) x = c->lv[li].up[x];
        fl[x] |= b;
    }
    free(f0);
    // edges of the level, classified
    uint32_t ne = 0;
    for (uint32_t i = 0; i < l->n; i++)
        for (uint32_t k = l->adj_start[i]; k < l->adj_start[i + 1]; k++) ne += l->adj[k] > i;
    uint64_t* keys = malloc(sizeof *keys * (ne + 1));
    int8_t* cls = malloc(ne + 1);
    uint32_t* parent = malloc(sizeof *parent * (l->n + 1));
    if (!keys || !cls || !parent) {
        free(fl);
        free(keys);
        free(cls);
        free(parent);
        return false;
    }
    uint32_t e = 0;
    for (uint32_t i = 0; i < l->n; i++)
        for (uint32_t k = l->adj_start[i]; k < l->adj_start[i + 1]; k++)
            if (l->adj[k] > i) keys[e++] = ((uint64_t)i << 32) | l->adj[k];
    float* errs = malloc(sizeof *errs * (ne + 1));
    int32_t (*steps)[2] = malloc(sizeof *steps * (ne + 1));
    int8_t* turns = malloc(ne + 1);
    float (*goff)[2] = malloc(sizeof *goff * (ne + 1));
    if (!errs || !steps || !turns || !goff) {
        free(goff);
        free(errs);
        free(steps);
        free(turns);
        free(fl);
        free(keys);
        free(cls);
        free(parent);
        return false;
    }
    ar_sort_u64(keys, ne); // edge_find searches them
    ClassJob cj = { l, keys, cls, errs, steps, turns, goff, ne, 32768 };
    tl_parallel_for((int)((ne + cj.chunk - 1) / cj.chunk), class_job, &cj);
    // the steps made consistent around the triangles, then the classes read from them
    if (getenv("TLR_FIX") && fix_lattice(c, L, keys, ne, steps, turns, (const float(*)[2])goff))
        for (uint32_t k = 0; k < ne; k++) {
            int dx = abs(steps[k][0]), dy = abs(steps[k][1]);
            cls[k] = (int8_t)((dx == 0 && dy == 0) ? 1 : ((dx + dy == 1) ? 2 : 0));
        }
    free(steps);
    free(turns);
    free(goff);
    for (uint32_t i = 0; i < l->n; i++) parent[i] = i;
    // Collapses in order of error (the surest first), never between two nodes another edge says are neighbors
    // (Instant Meshes' extract_graph): per root the raw neighbors of its members, merged smaller into larger.
    {
        uint32_t* ns = calloc(l->n + 2, sizeof *ns);
        uint32_t ncol = 0;
        for (uint32_t k = 0; k < ne; k++) {
            if (cls[k] == 2) {
                ns[(uint32_t)(keys[k] >> 32) + 1]++;
                ns[(uint32_t)keys[k] + 1]++;
            }
            ncol += cls[k] == 1;
        }
        uint64_t* order = malloc(sizeof *order * (ncol + 1));
        uint32_t** lst = calloc(l->n + 1, sizeof *lst);
        uint32_t* lcnt = calloc(l->n + 1, sizeof *lcnt);
        uint32_t* lcap = calloc(l->n + 1, sizeof *lcap);
        bool mem = ns && order && lst && lcnt && lcap;
        for (uint32_t i = 0; mem && i < l->n; i++) lcap[i] = ns[i + 1];
        for (uint32_t i = 0; mem && i < l->n; i++) {
            if (!lcap[i]) continue;
            lst[i] = malloc(sizeof **lst * lcap[i]);
            if (!lst[i]) mem = false;
        }
        for (uint32_t k = 0; mem && k < ne; k++)
            if (cls[k] == 2) {
                uint32_t a = (uint32_t)(keys[k] >> 32), b = (uint32_t)keys[k];
                lst[a][lcnt[a]++] = b;
                lst[b][lcnt[b]++] = a;
            }
        uint32_t no = 0;
        for (uint32_t k = 0; mem && k < ne; k++)
            if (cls[k] == 1) {
                uint32_t bits;
                float e = errs[k];
                memcpy(&bits, &e, 4);
                order[no++] = ((uint64_t)bits << 32) | k; // errors are >= 0: the bits sort like the floats
            }
        if (mem) ar_sort_u64(order, no);
        for (uint32_t x = 0; mem && x < no; x++) {
            uint32_t k = (uint32_t)order[x];
            uint32_t a = uf_find(parent, (uint32_t)(keys[k] >> 32)), b = uf_find(parent, (uint32_t)keys[k]);
            if (a == b) continue;
            uint32_t small = lcnt[a] < lcnt[b] ? a : b, big = small == a ? b : a;
            bool adjacent = false;
            for (uint32_t i = 0; i < lcnt[small] && !adjacent; i++) adjacent = uf_find(parent, lst[small][i]) == big;
            if (adjacent) continue;
            if (lcnt[big] + lcnt[small] > lcap[big]) {
                uint32_t nc = (lcnt[big] + lcnt[small]) * 2 + 4;
                void* nb = realloc(lst[big], sizeof **lst * nc);
                if (!nb) {
                    mem = false;
                    break;
                }
                lst[big] = nb;
                lcap[big] = nc;
            }
            if (lcnt[small]) memcpy(lst[big] + lcnt[big], lst[small], sizeof **lst * lcnt[small]);
            lcnt[big] += lcnt[small];
            free(lst[small]);
            lst[small] = NULL;
            lcnt[small] = lcap[small] = 0;
            parent[small] = big;
        }
        if (!mem) { // without memory: the plain union of every collapse edge
            for (uint32_t k = 0; k < ne; k++)
                if (cls[k] == 1) {
                    uint32_t a = uf_find(parent, (uint32_t)(keys[k] >> 32)), b = uf_find(parent, (uint32_t)keys[k]);
                    if (a != b) parent[a < b ? b : a] = a < b ? a : b;
                }
        }
        for (uint32_t i = 0; lst && i < l->n; i++) free(lst[i]);
        free(lst);
        free(lcnt);
        free(lcap);
        free(order);
        free(ns);
    }
    free(errs);
    // clusters
    uint32_t* cid = malloc(sizeof *cid * (l->n + 1));
    if (!cid) {
        free(fl);
        free(keys);
        free(cls);
        free(parent);
        return false;
    }
    uint32_t ncl = 0;
    for (uint32_t i = 0; i < l->n; i++) cid[i] = UINT32_MAX;
    for (uint32_t i = 0; i < l->n; i++) {
        uint32_t r = uf_find(parent, i);
        if (cid[r] == UINT32_MAX) cid[r] = ncl++;
        cid[i] = cid[r];
    }
    Cluster* cl = calloc(ncl + 1, sizeof *cl);
    if (!cl) {
        free(fl);
        free(keys);
        free(cls);
        free(parent);
        free(cid);
        return false;
    }
    for (uint32_t i = 0; i < l->n; i++) {
        Cluster* k = &cl[cid[i]];
        float w = l->area[i];
        k->p = v3_add(k->p, v3_scale(l->o[i], w));
        k->n = v3_add(k->n, v3_scale(l->nrm[i], w));
        k->w += w;
        if (w > k->qw) {
            k->qw = w;
            k->q = l->q[i];
        }
        uint8_t kind = l->ctype[i];
        if (kind > (k->kind & 3)) k->kind = (uint8_t)((k->kind & ~3) | kind);
        k->kind |= fl[i] & 0xf8;
    }
    // corner clusters sit on their corner; line clusters stay on the lattice line
    for (uint32_t i = 0; i < l->n; i++)
        if (l->ctype[i] == AR_CORNER) {
            Cluster* k = &cl[cid[i]];
            k->p = v3_scale(l->cpt[i], k->w);
        }
    for (uint32_t k = 0; k < ncl; k++) {
        cl[k].p = v3_scale(cl[k].p, cl[k].w > 0.0f ? 1.0f / cl[k].w : 1.0f);
        cl[k].n = nrmz(cl[k].n, v3(0, 0, 1));
        cl[k].q = nrmz(tproj(cl[k].q, cl[k].n), any_tan(cl[k].n));
    }
    free(fl);
    free(parent);
    // cluster edges with their votes
    uint32_t nk = 0;
    for (uint32_t k = 0; k < ne; k++)
        if (cls[k] == 2) {
            uint32_t a = cid[(uint32_t)(keys[k] >> 32)], b = cid[(uint32_t)keys[k]];
            if (a != b) keys[nk++] = ek(a, b);
        }
    free(cls);
    free(cid);
    ar_sort_u64(keys, nk);
    uint32_t nu = 0;
    uint32_t* votes = malloc(sizeof *votes * (nk + 1));
    if (!votes) {
        free(keys);
        free(cl);
        return false;
    }
    for (uint32_t k = 0; k < nk; k++) {
        if (nu && keys[nu - 1] == keys[k]) {
            votes[nu - 1]++;
            continue;
        }
        keys[nu] = keys[k];
        votes[nu++] = 1;
    }
    // per cluster its edges (CSR of edge ids), sorted by angle around the normal
    uint8_t* dead = calloc(nu + 1, 1);
    uint32_t* vs = calloc(ncl + 2, sizeof *vs);
    uint32_t* ve = malloc(sizeof *ve * (2 * nu + 1));
    float* va = malloc(sizeof *va * (2 * nu + 1));
    if (!dead || !vs || !ve || !va) {
        free(dead);
        free(vs);
        free(ve);
        free(va);
        free(votes);
        free(keys);
        free(cl);
        return false;
    }
    bool ok = true;
    for (int round = 0; round < 3 && ok; round++) {
        memset(vs, 0, sizeof *vs * (ncl + 2));
        for (uint32_t k = 0; k < nu; k++)
            if (!dead[k]) {
                vs[(uint32_t)(keys[k] >> 32) + 1]++;
                vs[(uint32_t)keys[k] + 1]++;
            }
        for (uint32_t v = 0; v < ncl; v++) vs[v + 1] += vs[v];
        uint32_t* at = malloc(sizeof *at * (ncl + 1));
        if (!at) {
            ok = false;
            break;
        }
        memcpy(at, vs, sizeof *at * ncl);
        for (uint32_t k = 0; k < nu; k++)
            if (!dead[k]) {
                ve[at[(uint32_t)(keys[k] >> 32)]++] = k;
                ve[at[(uint32_t)keys[k]]++] = k;
            }
        free(at);
        // sort each cluster's edges by angle
        for (uint32_t v = 0; v < ncl; v++) {
            vec3 n = cl[v].n, u = cl[v].q, w = v3_cross(n, u);
            for (uint32_t s = vs[v]; s < vs[v + 1]; s++) {
                uint32_t k = ve[s], o = (uint32_t)(keys[k] >> 32) == v ? (uint32_t)keys[k] : (uint32_t)(keys[k] >> 32);
                vec3 d = v3_sub(cl[o].p, cl[v].p);
                va[s] = atan2f(v3_dot(d, w), v3_dot(d, u));
            }
            for (uint32_t s = vs[v] + 1; s < vs[v + 1]; s++) { // insertion sort (few per cluster)
                float a = va[s];
                uint32_t x = ve[s], t = s;
                while (t > vs[v] && va[t - 1] > a) {
                    va[t] = va[t - 1];
                    ve[t] = ve[t - 1];
                    t--;
                }
                va[t] = a;
                ve[t] = x;
            }
        }
        if (round == 2) break;
        // dangling clusters (one edge) lose it; two edges closer than 50 degrees: the weaker goes (diagonals of a quad,
        // duplicates where two lattice nodes should have been one)
        bool changed = false;
        for (uint32_t v = 0; v < ncl; v++) {
            uint32_t s = vs[v], cnt = vs[v + 1] - s;
            if (cnt == 1 && !(cl[v].kind & 8)) {
                dead[ve[s]] = 1;
                changed = true;
                continue;
            }
            if (cnt < 2) continue;
            for (uint32_t i = 0; i < cnt; i++) {
                uint32_t i2 = (i + 1) % cnt;
                float gap = va[s + i2] - va[s + i];
                if (i2 == 0) gap += 6.2831853f;
                if (gap >= 0.8727f) continue; // 50 degrees
                uint32_t ka = ve[s + i], kb = ve[s + i2];
                if (dead[ka] || dead[kb]) continue;
                float la = v3_len(v3_sub(cl[(uint32_t)(keys[ka] >> 32)].p, cl[(uint32_t)keys[ka]].p));
                float lb = v3_len(v3_sub(cl[(uint32_t)(keys[kb] >> 32)].p, cl[(uint32_t)keys[kb]].p));
                float sa = (float)votes[ka] / (la + 1e-12f), sb = (float)votes[kb] / (lb + 1e-12f);
                dead[sa < sb ? ka : kb] = 1;
                changed = true;
            }
        }
        if (!changed) round = 1; // one more pass only to rebuild the lists
    }
    if (!ok) {
        free(dead);
        free(vs);
        free(ve);
        free(va);
        free(votes);
        free(keys);
        free(cl);
        return false;
    }
    // vertices
    for (uint32_t v = 0; v < ncl && ok; v++) ok = am_vert(out, cl[v].p, cl[v].kind);
    // faces: from each directed edge a -> b, at b the neighbor just clockwise of a (the face on the left)
    uint32_t tot = vs[ncl];
    uint8_t* used = calloc(tot + 1, 1);
    if (!used) ok = false;
    const uint32_t maxf = c->prm->pure_quads ? 6 : 6;
#define OTHER(k, v) ((uint32_t)(keys[k] >> 32) == (v) ? (uint32_t)keys[k] : (uint32_t)(keys[k] >> 32))
    for (int hole_pass = 0; hole_pass < 2 && ok; hole_pass++) {
        uint32_t lim = hole_pass ? 24 : maxf;
        for (uint32_t a = 0; a < ncl && ok; a++)
            for (uint32_t s = vs[a]; s < vs[a + 1] && ok; s++) {
                if (used[s]) continue;
                uint32_t cnt = 0, cur = a, slot = s;
                bool closed = false;
                uint32_t big[32], bigs[32];
                while (cnt < lim) {
                    big[cnt] = cur;
                    bigs[cnt] = slot;
                    cnt++;
                    uint32_t k = ve[slot], b = OTHER(k, cur);
                    // the slot of edge k at b, then the previous one (clockwise)
                    uint32_t bs = vs[b], bc = vs[b + 1] - bs, pos = UINT32_MAX;
                    for (uint32_t i = 0; i < bc; i++)
                        if (ve[bs + i] == k) pos = i;
                    if (pos == UINT32_MAX) break;
                    uint32_t ns = bs + (pos + bc - 1) % bc;
                    if (b == a && ns == s) {
                        closed = true;
                        break;
                    }
                    if (used[ns]) break;
                    cur = b;
                    slot = ns;
                }
                if (!closed || cnt < 3) continue;
                bool rep = false;
                for (uint32_t i = 0; i < cnt && !rep; i++)
                    for (uint32_t j = i + 1; j < cnt; j++) rep |= big[i] == big[j];
                if (rep) continue;
                if (hole_pass) { // a hole: filled unless it is an open boundary of the input
                    uint32_t open = 0;
                    for (uint32_t i = 0; i < cnt; i++) open += (cl[big[i]].kind & (8 | 0x70)) ? 1 : 0;
                    if (open * 2 >= cnt && open >= 2) continue;
                }
                for (uint32_t i = 0; i < cnt; i++) used[bigs[i]] = 1;
                if (cnt <= maxf || !hole_pass) {
                    ok = am_face(out, big, cnt);
                } else { // a ladder of quads across the hole (one triangle when odd)
                    uint32_t h = cnt / 2;
                    for (uint32_t i = 0; i + 1 < h && ok; i++) {
                        uint32_t q[4] = { big[i], big[i + 1], big[cnt - 2 - i], big[cnt - 1 - i] };
                        ok = am_face(out, q, 4);
                    }
                    if (cnt % 2 && ok) {
                        uint32_t t[3] = { big[h - 1], big[h], big[h + 1] };
                        ok = am_face(out, t, 3);
                    }
                }
            }
    }
#undef OTHER
    free(used);
    free(dead);
    free(vs);
    free(ve);
    free(va);
    free(votes);
    free(keys);
    free(cl);
    if (!ok) return false;
    return am_compact(out, NULL) && out->nf > 0;
}

// ---------------------------------------------------------------------------
// Cleanup
// ---------------------------------------------------------------------------

static float corner_dev(vec3 a, vec3 b, vec3 cc) { // |angle at b - 90| in degrees
    vec3 x = v3_sub(a, b), y = v3_sub(cc, b);
    float lx = v3_len(x), ly = v3_len(y);
    if (lx <= 0.0f || ly <= 0.0f) return 90.0f;
    return fabsf(acosf(clampf(v3_dot(x, y) / (lx * ly), -1.0f, 1.0f)) * 57.29578f - 90.0f);
}

static float quad_score(const ArMesh* m, const uint32_t q[4]) {
    float worst = 0.0f;
    for (int i = 0; i < 4; i++) worst = fmaxf(worst, corner_dev(m->p[q[(i + 3) % 4]], m->p[q[i]], m->p[q[(i + 1) % 4]]));
    // a fold (the two halves facing away) is out
    vec3 n0 = v3_cross(v3_sub(m->p[q[1]], m->p[q[0]]), v3_sub(m->p[q[2]], m->p[q[0]]));
    vec3 n1 = v3_cross(v3_sub(m->p[q[2]], m->p[q[0]]), v3_sub(m->p[q[3]], m->p[q[0]]));
    if (v3_dot(n0, n1) <= 0.0f) return 1e9f;
    return worst;
}

typedef struct PairCand {
    float score;
    uint32_t f0, f1;
    uint32_t q[4];
} PairCand;

static int cmp_pair(const void* a, const void* b) {
    float x = ((const PairCand*)a)->score, y = ((const PairCand*)b)->score;
    return x < y ? -1 : (x > y);
}

// Triangles paired into quads, the best first (Blender's Tris to Quads idea).
static bool tris_to_quads(ArMesh* m, float max_dev) {
    HalfEdges he;
    if (!he_build(&he, m)) {
        he_free(&he);
        return false;
    }
    PairCand* cand = NULL;
    uint32_t nc = 0, cap = 0;
    for (uint32_t f = 0; f < m->nf; f++) {
        if (fsize(m, f) != 3) continue;
        uint32_t s = m->fstart[f];
        for (int i = 0; i < 3; i++) {
            uint32_t a = m->fv[s + i], b = m->fv[s + (i + 1) % 3], cc = m->fv[s + (i + 2) % 3];
            uint32_t g = he_find(&he, b, a);
            if (g == UINT32_MAX || g <= f || fsize(m, g) != 3) continue;
            uint32_t gst = m->fstart[g], gs = m->fv[gst];
            for (int k = 0; k < 3; k++)
                if (m->fv[gst + k] != a && m->fv[gst + k] != b) gs = m->fv[gst + k];
            PairCand pc;
            pc.f0 = f;
            pc.f1 = g;
            pc.q[0] = cc, pc.q[1] = a, pc.q[2] = gs, pc.q[3] = b; // cc -> a (f), a -> gs, gs -> b (g), b -> cc (f)
            pc.score = quad_score(m, pc.q);
            if (pc.score > max_dev) continue;
            if (nc == cap) {
                cap = cap ? cap * 2 : 256;
                void* nb = realloc(cand, sizeof *cand * cap);
                if (!nb) {
                    free(cand);
                    he_free(&he);
                    return false;
                }
                cand = nb;
            }
            cand[nc++] = pc;
        }
    }
    he_free(&he);
    if (!nc) return true;
    qsort(cand, nc, sizeof *cand, cmp_pair);
    uint32_t nf0 = m->nf;
    uint8_t* dead = calloc((size_t)nf0 + nc + 1, 1); // the quads appended past nf0 stay alive
    if (!dead) {
        free(cand);
        return false;
    }
    bool ok = true;
    for (uint32_t k = 0; k < nc && ok; k++) {
        if (dead[cand[k].f0] || dead[cand[k].f1]) continue;
        dead[cand[k].f0] = dead[cand[k].f1] = 1;
        ok = am_face(m, cand[k].q, 4);
    }
    free(cand);
    ok = ok && am_compact(m, dead);
    free(dead);
    return ok;
}

// Doublets: an inside vertex with two faces (and two edges) goes, the two faces become one.
static bool remove_doublets(ArMesh* m) {
    uint32_t* deg = calloc(m->nv + 1, sizeof *deg);
    if (!deg) return false;
    for (uint32_t i = 0; i < m->fstart[m->nf]; i++) deg[m->fv[i]]++;
    HalfEdges he;
    if (!he_build(&he, m)) {
        free(deg);
        he_free(&he);
        return false;
    }
    uint8_t* dead = calloc(m->nf + 1, 1);
    uint32_t nf0 = m->nf;
    bool ok = dead != NULL;
    for (uint32_t f = 0; f < nf0 && ok; f++) {
        if (dead[f]) continue;
        uint32_t s = m->fstart[f], k = fsize(m, f);
        for (uint32_t i = 0; i < k; i++) {
            uint32_t v = m->fv[s + i];
            if (deg[v] != 2 || (m->kind[v] & 3)) continue;
            uint32_t nx = m->fv[s + (i + 1) % k], pv = m->fv[s + (i + k - 1) % k];
            uint32_t g = he_find(&he, nx, v);
            uint32_t g2 = he_find(&he, v, pv);
            if (g == UINT32_MAX || g != g2 || g == f || dead[g]) continue;
            // the merged polygon: f from after v round to before v, then g from after v round to before v
            uint32_t buf[64], nb = 0;
            for (uint32_t j = 1; j < k && nb < 60; j++) buf[nb++] = m->fv[s + (i + j) % k];
            uint32_t gsrt = m->fstart[g], gk = fsize(m, g), gi = 0;
            for (uint32_t j = 0; j < gk; j++)
                if (m->fv[gsrt + j] == v) gi = j;
            for (uint32_t j = 2; j + 1 < gk && nb < 62; j++) buf[nb++] = m->fv[gsrt + (gi + j) % gk];
            if (nb < 3) continue;
            dead[f] = dead[g] = 1;
            deg[v] = 0;
            ok = am_face(m, buf, nb);
            break;
        }
    }
    he_free(&he);
    free(deg);
    if (!ok) {
        free(dead);
        return false;
    }
    uint8_t* d2 = realloc(dead, m->nf + 1);
    if (!d2) {
        free(dead);
        return false;
    }
    memset(d2 + nf0, 0, m->nf + 1 - nf0);
    ok = am_compact(m, d2);
    free(d2);
    return ok;
}

// Faces of more than 4 sides split into quads (and a triangle when odd), the best diagonal first (quad dominant).
static bool split_ngons(ArMesh* m) {
    uint32_t nf0 = m->nf;
    uint8_t* dead = calloc(nf0 + 1, 1);
    if (!dead) return false;
    bool ok = true;
    for (uint32_t f = 0; f < nf0 && ok; f++) {
        uint32_t k = fsize(m, f);
        if (k <= 4) continue;
        uint32_t v[64];
        if (k > 64) continue;
        memcpy(v, m->fv + m->fstart[f], sizeof *v * k);
        dead[f] = 1;
        // the rotation whose ladder has the best quads
        uint32_t best_r = 0;
        float best = FLT_MAX;
        for (uint32_t r = 0; r < k; r++) {
            float worst = 0.0f;
            uint32_t h = k / 2;
            for (uint32_t i = 0; i + 1 < h; i++) {
                uint32_t q[4] = { v[(r + i) % k], v[(r + i + 1) % k], v[(r + k - 2 - i) % k], v[(r + k - 1 - i) % k] };
                worst = fmaxf(worst, quad_score(m, q));
            }
            if (worst < best) {
                best = worst;
                best_r = r;
            }
        }
        uint32_t h = k / 2;
        for (uint32_t i = 0; i + 1 < h && ok; i++) {
            uint32_t q[4] = { v[(best_r + i) % k], v[(best_r + i + 1) % k], v[(best_r + k - 2 - i) % k],
                              v[(best_r + k - 1 - i) % k] };
            ok = am_face(m, q, 4);
        }
        if (k % 2 && ok) {
            uint32_t t[3] = { v[(best_r + h - 1) % k], v[(best_r + h) % k], v[(best_r + h + 1) % k] };
            ok = am_face(m, t, 3);
        }
    }
    if (!ok) {
        free(dead);
        return false;
    }
    uint8_t* d2 = realloc(dead, m->nf + 1);
    if (!d2) {
        free(dead);
        return false;
    }
    memset(d2 + nf0, 0, m->nf + 1 - nf0);
    ok = am_compact(m, d2);
    free(d2);
    return ok;
}

// ---------------------------------------------------------------------------
// Topology optimization of the coarse mesh: what Instant Meshes leaves (the singularities of its position field come
// out as triangle / pentagon pairs and valence 3 / 5 pairs) is paired off locally, as the flow of QuadriFlow does
// globally: odd faces joined through short face strips and re-quadrangulated, then diagonal collapses and edge
// rotations that lower the valence energy (Tarini et al., Practical quad mesh simplification).
// ---------------------------------------------------------------------------

typedef struct ATopo {
    HalfEdges he;
    uint32_t* vfs; // faces of each vertex (CSR)
    uint32_t* vf;
    uint8_t* bnd;  // on a boundary of the mesh
    int* val;      // valence (edges)
} ATopo;

static void atopo_free(ATopo* t) {
    he_free(&t->he);
    free(t->vfs);
    free(t->vf);
    free(t->bnd);
    free(t->val);
    memset(t, 0, sizeof *t);
}

static bool atopo_build(ATopo* t, const ArMesh* m) {
    memset(t, 0, sizeof *t);
    if (!he_build(&t->he, m)) return false;
    t->vfs = calloc(m->nv + 2, sizeof *t->vfs);
    t->bnd = calloc(m->nv + 1, 1);
    t->val = calloc(m->nv + 1, sizeof *t->val);
    uint32_t nl = m->fstart[m->nf];
    t->vf = malloc(sizeof *t->vf * (nl + 1));
    if (!t->vfs || !t->bnd || !t->val || !t->vf) return false;
    for (uint32_t i = 0; i < nl; i++) t->vfs[m->fv[i] + 1]++;
    for (uint32_t v = 0; v < m->nv; v++) t->vfs[v + 1] += t->vfs[v];
    uint32_t* at = malloc(sizeof *at * (m->nv + 1));
    if (!at) return false;
    memcpy(at, t->vfs, sizeof *at * m->nv);
    for (uint32_t f = 0; f < m->nf; f++)
        for (uint32_t i = m->fstart[f]; i < m->fstart[f + 1]; i++) t->vf[at[m->fv[i]]++] = f;
    free(at);
    for (uint32_t f = 0; f < m->nf; f++) {
        uint32_t s = m->fstart[f], k = fsize(m, f);
        for (uint32_t i = 0; i < k; i++) {
            uint32_t a = m->fv[s + i], b = m->fv[s + (i + 1) % k];
            if (he_find(&t->he, b, a) == UINT32_MAX) t->bnd[a] = t->bnd[b] = 1;
        }
    }
    for (uint32_t v = 0; v < m->nv; v++) t->val[v] = (int)(t->vfs[v + 1] - t->vfs[v]) + (t->bnd[v] ? 1 : 0);
    return true;
}

static float val_energy(const ArMesh* m, const ATopo* t, uint32_t v, int val) {
    if ((m->kind[v] & 3) == AR_CORNER) return 0.0f;
    int d = val - (t->bnd[v] ? 3 : 4);
    return (float)(d * d);
}

// The ladder of quads of an even polygon at its best rotation; worst quad score (degrees), 1e9 when none fits.
static float ladder_best(const ArMesh* m, const uint32_t* poly, uint32_t n, uint32_t* out_rot) {
    float best = 1e9f;
    for (uint32_t r = 0; r < n; r++) {
        float worst = 0.0f;
        for (uint32_t i = 0; i + 1 < n / 2 && worst < best; i++) {
            uint32_t q[4] = { poly[(r + i) % n], poly[(r + i + 1) % n], poly[(r + n - 2 - i) % n], poly[(r + n - 1 - i) % n] };
            worst = fmaxf(worst, quad_score(m, q));
        }
        if (worst < best) {
            best = worst;
            *out_rot = r;
        }
    }
    return best;
}

static bool add_ladder(ArMesh* m, const uint32_t* poly, uint32_t n, uint32_t r) {
    for (uint32_t i = 0; i + 1 < n / 2; i++) {
        uint32_t q[4] = { poly[(r + i) % n], poly[(r + i + 1) % n], poly[(r + n - 2 - i) % n], poly[(r + n - 1 - i) % n] };
        if (!am_face(m, q, 4)) return false;
    }
    return true;
}

// Merges polygon b into a (they share exactly the edge u -> v of a, v -> u of b). False when they share more.
static bool poly_merge(uint32_t* a, uint32_t* na, const uint32_t* b, uint32_t nb, uint32_t cap) {
    int ia = -1, shared = 0;
    for (uint32_t i = 0; i < *na; i++) {
        uint32_t u = a[i], v = a[(i + 1) % *na];
        for (uint32_t j = 0; j < nb; j++)
            if (b[j] == v && b[(j + 1) % nb] == u) {
                ia = (int)i;
                shared++;
            }
    }
    if (shared != 1 || *na + nb - 2 > cap) return false;
    uint32_t u = a[ia];
    uint32_t tmp[128], n = 0;
    for (uint32_t i = 0; i < *na; i++) tmp[n++] = a[(ia + 1 + i) % *na]; // v ... u
    uint32_t jb = 0;
    for (uint32_t j = 0; j < nb; j++)
        if (b[j] == u) jb = j; // b: u -> ... -> v
    for (uint32_t j = 1; j + 1 < nb; j++) tmp[n++] = b[(jb + j) % nb];
    for (uint32_t i = 0; i < n; i++)
        for (uint32_t k = i + 1; k < n; k++)
            if (tmp[i] == tmp[k]) return false;
    memcpy(a, tmp, sizeof *tmp * n);
    *na = n;
    return true;
}

static uint32_t face_across(const ArMesh* m, const ATopo* t, uint32_t f, uint32_t i) {
    uint32_t s = m->fstart[f], k = fsize(m, f);
    return he_find(&t->he, m->fv[s + (i + 1) % k], m->fv[s + i]);
}

// Odd faces paired through strips of up to `max_depth` quads between them; even n-gons split. False without memory.
static bool pair_odd_faces(ArMesh* m, int max_depth, float max_score) {
    for (int pass = 0; pass < 12; pass++) {
        ATopo t;
        if (!atopo_build(&t, m)) {
            atopo_free(&t);
            return false;
        }
        uint32_t nf0 = m->nf;
        uint8_t* dead = calloc((size_t)nf0 * 2 + 16, 1);
        uint32_t* par = malloc(sizeof *par * (nf0 + 1));
        uint8_t* seen = calloc(nf0 + 1, 1);
        uint32_t* queue = malloc(sizeof *queue * (nf0 + 1));
        uint32_t* seen_list = malloc(sizeof *seen_list * (nf0 + 1));
        if (!dead || !par || !seen || !queue || !seen_list) {
            free(dead);
            free(par);
            free(seen);
            free(queue);
            free(seen_list);
            atopo_free(&t);
            return false;
        }
        uint32_t ops = 0;
        bool ok = true;
        for (uint32_t f = 0; f < nf0 && ok; f++) {
            uint32_t k = fsize(m, f);
            if (dead[f] || k == 4) continue;
            if (k % 2 == 0) { // an even n-gon: its own ladder
                uint32_t poly[64], r = 0;
                if (k > 64) continue;
                memcpy(poly, m->fv + m->fstart[f], sizeof *poly * k);
                if (ladder_best(m, poly, k, &r) < max_score) {
                    dead[f] = 1;
                    ok = add_ladder(m, poly, k, r);
                    ops++;
                }
                continue;
            }
            // breadth-first over the faces for the nearest odd face (the strip between them through quads)
            uint32_t qh = 0, qt = 0, ns = 0, found = UINT32_MAX;
            queue[qt++] = f;
            seen[f] = 1;
            seen_list[ns++] = f;
            par[f] = UINT32_MAX;
            int depth = 0;
            uint32_t level_end = qt;
            float best_score = 1e9f;
            uint32_t best_poly[128], best_n = 0, best_r = 0, best_faces[8], best_nf = 0;
            while (qh < qt && depth <= max_depth) {
                uint32_t g = queue[qh++];
                uint32_t gk = fsize(m, g);
                for (uint32_t i = 0; i < gk; i++) {
                    uint32_t h = face_across(m, &t, g, i);
                    if (h == UINT32_MAX || h >= nf0 || seen[h] || dead[h]) continue;
                    seen[h] = 1;
                    seen_list[ns++] = h;
                    par[h] = g;
                    uint32_t hk = fsize(m, h);
                    if (hk % 2 == 1) { // an odd face: the strip f ... h
                        uint32_t chain[8], nc = 0;
                        for (uint32_t x = h; x != UINT32_MAX && nc < 8; x = par[x]) chain[nc++] = x;
                        uint32_t poly[128], pn = fsize(m, chain[nc - 1]);
                        if (pn > 120) continue;
                        memcpy(poly, m->fv + m->fstart[chain[nc - 1]], sizeof *poly * pn);
                        bool good = true;
                        for (int x = (int)nc - 2; x >= 0 && good; x--)
                            good = poly_merge(poly, &pn, m->fv + m->fstart[chain[x]], fsize(m, chain[x]), 120);
                        if (good && pn % 2 == 0) {
                            uint32_t r = 0;
                            float sc = ladder_best(m, poly, pn, &r);
                            if (sc < best_score) {
                                best_score = sc;
                                memcpy(best_poly, poly, sizeof *poly * pn);
                                best_n = pn;
                                best_r = r;
                                memcpy(best_faces, chain, sizeof *chain * nc);
                                best_nf = nc;
                                found = h;
                            }
                        }
                        continue;
                    }
                    if (hk == 4 && qt < nf0) queue[qt++] = h; // the strip goes on through quads only
                }
                if (qh == level_end) {
                    depth++;
                    level_end = qt;
                    if (found != UINT32_MAX && best_score < max_score) break; // the nearest level wins
                }
            }
            for (uint32_t x = 0; x < ns; x++) seen[seen_list[x]] = 0;
            if (found == UINT32_MAX || best_score > max_score) continue;
            for (uint32_t x = 0; x < best_nf; x++) dead[best_faces[x]] = 1;
            ok = add_ladder(m, best_poly, best_n, best_r);
            ops++;
        }
        free(par);
        free(seen);
        free(queue);
        free(seen_list);
        atopo_free(&t);
        if (ok) ok = am_compact(m, dead);
        free(dead);
        if (!ok) return false;
        if (!ops) break;
    }
    return true;
}

typedef struct ValOp {
    float de, geo;
    uint8_t kind;        // 0 diagonal collapse, 1 edge rotation
    uint32_t f, g;       // faces
    uint32_t a, b, c, d; // collapse: c goes into a, b and d lose an edge; rotation: edge a-b, the new diagonal c-d
    uint32_t q0[4], q1[4];
} ValOp;

static int cmp_valop(const void* x, const void* y) {
    const ValOp* a = x;
    const ValOp* b = y;
    if (a->de != b->de) return a->de < b->de ? -1 : 1;
    return a->geo < b->geo ? -1 : (a->geo > b->geo);
}

// Another face than `except` holds both a and c.
static bool face_has_both(const ArMesh* m, const ATopo* t, uint32_t a, uint32_t c, uint32_t except) {
    for (uint32_t i = t->vfs[a]; i < t->vfs[a + 1]; i++) {
        uint32_t f = t->vf[i];
        if (f == except) continue;
        for (uint32_t j = m->fstart[f]; j < m->fstart[f + 1]; j++)
            if (m->fv[j] == c) return true;
    }
    return false;
}

// The link condition of a diagonal collapse a <- c: their only common neighbors (along face edges) are b and d.
static bool link_ok(const ArMesh* m, const ATopo* t, uint32_t a, uint32_t c, uint32_t b, uint32_t d) {
    for (uint32_t i = t->vfs[a]; i < t->vfs[a + 1]; i++) {
        uint32_t f = t->vf[i], s = m->fstart[f], k = fsize(m, f);
        for (uint32_t j = 0; j < k; j++) {
            if (m->fv[s + j] != a) continue;
            uint32_t na[2] = { m->fv[s + (j + 1) % k], m->fv[s + (j + k - 1) % k] };
            for (int q = 0; q < 2; q++) {
                uint32_t x = na[q];
                if (x == b || x == d || x == c) continue;
                // x a neighbor of c too?
                for (uint32_t i2 = t->vfs[c]; i2 < t->vfs[c + 1]; i2++) {
                    uint32_t g = t->vf[i2], s2 = m->fstart[g], k2 = fsize(m, g);
                    for (uint32_t j2 = 0; j2 < k2; j2++)
                        if (m->fv[s2 + j2] == c &&
                            (m->fv[s2 + (j2 + 1) % k2] == x || m->fv[s2 + (j2 + k2 - 1) % k2] == x))
                            return false;
                }
            }
        }
    }
    return true;
}

static bool push_op(ValOp** ops, uint32_t* n, uint32_t* cap, const ValOp* op) {
    if (*n == *cap) {
        uint32_t nc = *cap ? *cap * 2 : 256;
        void* nb = realloc(*ops, sizeof **ops * nc);
        if (!nb) return false;
        *ops = nb;
        *cap = nc;
    }
    (*ops)[(*n)++] = *op;
    return true;
}

// Valence 3 / 5 pairs cancelled by diagonal collapses and edge rotations (the energy sum((val - 4)^2) must drop).
static bool optimize_valences(ArMesh* m, float max_score) {
    for (int pass = 0; pass < 24; pass++) {
        ATopo t;
        if (!atopo_build(&t, m)) {
            atopo_free(&t);
            return false;
        }
        ValOp* ops = NULL;
        uint32_t no = 0, cap = 0;
        bool ok = true;
        for (uint32_t f = 0; f < m->nf && ok; f++) {
            if (fsize(m, f) != 4) continue;
            const uint32_t* v = m->fv + m->fstart[f];
            // diagonal collapses
            for (int dg = 0; dg < 2 && ok; dg++) {
                uint32_t a = v[dg], b = v[dg + 1], c = v[dg + 2], d = v[(dg + 3) % 4];
                if (t.bnd[a] || t.bnd[c] || t.bnd[b] || t.bnd[d]) continue;
                if ((m->kind[a] & 3) == AR_CORNER || (m->kind[c] & 3) == AR_CORNER) continue;
                if ((m->kind[a] & 3) && (m->kind[c] & 3)) continue;
                if ((m->kind[a] | m->kind[c]) & 0x70) continue;
                int va = t.val[a], vc = t.val[c], vb = t.val[b], vd = t.val[d];
                if (vb - 1 < 3 || vd - 1 < 3) continue;
                if (face_has_both(m, &t, a, c, f) || !link_ok(m, &t, a, c, b, d)) continue;
                float before = val_energy(m, &t, a, va) + val_energy(m, &t, c, vc) + val_energy(m, &t, b, vb) +
                               val_energy(m, &t, d, vd);
                uint32_t keep = (m->kind[c] & 3) ? c : a, gone = keep == a ? c : a;
                float after =
                    val_energy(m, &t, keep, va + vc - 2) + val_energy(m, &t, b, vb - 1) + val_energy(m, &t, d, vd - 1);
                if (after >= before) continue;
                ValOp op;
                memset(&op, 0, sizeof op);
                op.de = after - before;
                op.geo = 0.0f;
                op.kind = 0;
                op.f = f;
                op.a = keep;
                op.c = gone;
                op.b = b;
                op.d = d;
                ok = push_op(&ops, &no, &cap, &op);
            }
            // edge rotations (each interior edge once)
            for (int i = 0; i < 4 && ok; i++) {
                uint32_t a = v[i], b = v[(i + 1) % 4];
                uint32_t g = he_find(&t.he, b, a);
                if (g == UINT32_MAX || g < f || fsize(m, g) != 4) continue;
                if ((m->kind[a] & 3) && (m->kind[b] & 3)) continue; // an edge along a feature stays
                // the hexagon: f from b round to a, then g after a round to before b
                uint32_t hx[6], n = 0;
                for (int k = 1; k <= 4; k++) hx[n++] = v[(i + k) % 4]; // b, c, d, a
                const uint32_t* w = m->fv + m->fstart[g];
                int ga = 0;
                for (int k = 0; k < 4; k++)
                    if (w[k] == a) ga = k;
                hx[n++] = w[(ga + 1) % 4];
                hx[n++] = w[(ga + 2) % 4];
                bool rep = false;
                for (int x = 0; x < 6; x++)
                    for (int y = x + 1; y < 6; y++) rep |= hx[x] == hx[y];
                if (rep) continue;
                int vaa = t.val[a], vbb = t.val[b];
                if ((!t.bnd[a] && vaa - 1 < 3) || (!t.bnd[b] && vbb - 1 < 3)) continue;
                for (int opt = 0; opt < 2 && ok; opt++) {
                    uint32_t x = opt ? hx[2] : hx[1], y = opt ? hx[5] : hx[4];
                    uint32_t q0[4], q1[4];
                    if (!opt) {
                        uint32_t A[4] = { hx[1], hx[2], hx[3], hx[4] }, B[4] = { hx[4], hx[5], hx[0], hx[1] };
                        memcpy(q0, A, sizeof A);
                        memcpy(q1, B, sizeof B);
                    } else {
                        uint32_t A[4] = { hx[2], hx[3], hx[4], hx[5] }, B[4] = { hx[5], hx[0], hx[1], hx[2] };
                        memcpy(q0, A, sizeof A);
                        memcpy(q1, B, sizeof B);
                    }
                    if (face_has_both(m, &t, x, y, UINT32_MAX)) continue;
                    float before = val_energy(m, &t, a, vaa) + val_energy(m, &t, b, vbb) + val_energy(m, &t, x, t.val[x]) +
                                   val_energy(m, &t, y, t.val[y]);
                    float after = val_energy(m, &t, a, vaa - 1) + val_energy(m, &t, b, vbb - 1) +
                                  val_energy(m, &t, x, t.val[x] + 1) + val_energy(m, &t, y, t.val[y] + 1);
                    if (after >= before) continue;
                    float geo = fmaxf(quad_score(m, q0), quad_score(m, q1));
                    if (geo > max_score) continue;
                    ValOp op;
                    memset(&op, 0, sizeof op);
                    op.de = after - before;
                    op.geo = geo;
                    op.kind = 1;
                    op.f = f;
                    op.g = g;
                    op.a = a;
                    op.b = b;
                    op.c = x;
                    op.d = y;
                    memcpy(op.q0, q0, sizeof q0);
                    memcpy(op.q1, q1, sizeof q1);
                    ok = push_op(&ops, &no, &cap, &op);
                }
            }
        }
        if (!ok || !no) {
            free(ops);
            atopo_free(&t);
            if (!ok) return false;
            break;
        }
        qsort(ops, no, sizeof *ops, cmp_valop);
        uint32_t nf0 = m->nf;
        uint8_t* vt = calloc(m->nv + 1, 1);
        uint8_t* dead = calloc((size_t)nf0 + 2 * no + 2, 1);
        uint32_t* remap = malloc(sizeof *remap * (m->nv + 1));
        if (!vt || !dead || !remap) {
            free(vt);
            free(dead);
            free(remap);
            free(ops);
            atopo_free(&t);
            return false;
        }
        for (uint32_t v = 0; v < m->nv; v++) remap[v] = v;
        uint32_t applied = 0;
        for (uint32_t k = 0; k < no && ok; k++) {
            ValOp* op = &ops[k];
            // the vertices of every face it rewrites must be untouched by the ops applied before in this pass
            uint32_t faces[64], nfc = 0;
            if (op->kind == 0) {
                for (int s = 0; s < 2; s++) {
                    uint32_t x = s ? op->c : op->a;
                    for (uint32_t i = t.vfs[x]; i < t.vfs[x + 1] && nfc < 64; i++) faces[nfc++] = t.vf[i];
                }
            } else {
                faces[nfc++] = op->f;
                faces[nfc++] = op->g;
            }
            bool untouched = true;
            for (uint32_t i = 0; i < nfc && untouched; i++)
                for (uint32_t j = m->fstart[faces[i]]; j < m->fstart[faces[i] + 1] && untouched; j++)
                    untouched = !vt[m->fv[j]];
            if (!untouched) continue;
            for (uint32_t i = 0; i < nfc; i++)
                for (uint32_t j = m->fstart[faces[i]]; j < m->fstart[faces[i] + 1]; j++) vt[m->fv[j]] = 1;
            if (op->kind == 0) {
                if (!(m->kind[op->a] & 3)) m->p[op->a] = v3_scale(v3_add(m->p[op->a], m->p[op->c]), 0.5f);
                remap[op->c] = op->a;
                dead[op->f] = 1;
            } else {
                dead[op->f] = dead[op->g] = 1;
                ok = am_face(m, op->q0, 4) && am_face(m, op->q1, 4);
            }
            applied++;
        }
        free(ops);
        free(vt);
        atopo_free(&t);
        if (ok) {
            for (uint32_t i = 0; i < m->fstart[m->nf]; i++) m->fv[i] = remap[m->fv[i]];
            ok = am_compact(m, dead);
        }
        free(dead);
        free(remap);
        if (!ok) return false;
        if (!applied) break;
    }
    return true;
}

// Holes the extraction left (loops of border edges up to max_len long that aren't a border of the input): filled with
// quads (a ladder at its best rotation, a triangle when odd).
static bool fill_small_holes(ArMesh* m, uint32_t max_len) {
    HalfEdges he;
    if (!he_build(&he, m)) {
        he_free(&he);
        return false;
    }
    uint32_t* succ = malloc(sizeof *succ * (m->nv + 1));
    uint8_t* multi = calloc(m->nv + 1, 1);
    uint8_t* seen = calloc(m->nv + 1, 1);
    if (!succ || !multi || !seen) {
        free(succ);
        free(multi);
        free(seen);
        he_free(&he);
        return false;
    }
    for (uint32_t v = 0; v < m->nv; v++) succ[v] = UINT32_MAX;
    for (uint32_t i = 0; i < he.n; i++) {
        uint32_t a = (uint32_t)(he.key[i] >> 32), b = (uint32_t)he.key[i];
        if (he_find(&he, b, a) != UINT32_MAX) continue;
        if (succ[a] != UINT32_MAX) multi[a] = 1;
        succ[a] = b;
    }
    he_free(&he);
    bool ok = true;
    uint32_t loop[256];
    for (uint32_t s = 0; s < m->nv && ok; s++) {
        if (succ[s] == UINT32_MAX || seen[s] || multi[s]) continue;
        uint32_t n = 0, v = s;
        bool good = true;
        while (n < 256) {
            if (seen[v] || multi[v] || succ[v] == UINT32_MAX) {
                good = v == s && n > 0;
                break;
            }
            seen[v] = 1;
            loop[n++] = v;
            v = succ[v];
            if (v == s) break;
        }
        if (!good || v != s || n < 3 || n > max_len) continue;
        uint32_t open = 0;
        for (uint32_t i = 0; i < n; i++) open += (m->kind[loop[i]] & (8 | 0x70)) ? 1 : 0;
        if (open * 2 >= n && open >= 2) continue; // a border of the input
        uint32_t poly[256];
        for (uint32_t i = 0; i < n; i++) poly[i] = loop[n - 1 - i]; // the hole goes the other way
        if (n <= 4) {
            ok = am_face(m, poly, n);
            continue;
        }
        if (n % 2 == 0) {
            uint32_t r = 0;
            ladder_best(m, poly, n, &r);
            ok = add_ladder(m, poly, n, r);
        } else { // the ladder of n - 1 corners and the triangle at its end
            uint32_t r = 0, h = n / 2;
            ladder_best(m, poly, n, &r);
            for (uint32_t i = 0; i + 1 < h && ok; i++) {
                uint32_t q[4] = { poly[(r + i) % n], poly[(r + i + 1) % n], poly[(r + n - 2 - i) % n], poly[(r + n - 1 - i) % n] };
                ok = am_face(m, q, 4);
            }
            uint32_t t[3] = { poly[(r + h - 1) % n], poly[(r + h) % n], poly[(r + h + 1) % n] };
            if (ok) ok = am_face(m, t, 3);
        }
    }
    free(succ);
    free(multi);
    free(seen);
    return ok;
}

// Dipoles (a valence 3 next to a valence 5) can't be removed by one operation: they move by edge rotations that don't
// change the energy until they meet another one and cancel. A small beam search on the quads around each irregular
// vertex (sequences of up to LR_DEPTH rotations / diagonal collapses, the energy allowed to stay the same on the way)
// finds those sequences when the partner is near.
#define LR_MAXF 64
#define LR_MAXV 128
static int LR_DEPTH = 5;
#define LR_BEAM_MAX 64
static int LR_BEAM = 12;

typedef struct LState {
    int nf, nv;
    uint8_t f[LR_MAXF][4];  // local vertex ids (quads)
    int8_t val[LR_MAXV];
    uint8_t alive[LR_MAXV]; // 0: collapsed into another
    vec3 p[LR_MAXV];
    float energy, geo;
    int ops;
} LState;

typedef struct LRegion {
    uint32_t gv[LR_MAXV];   // global vertex ids
    uint32_t gf[LR_MAXF];   // the region's global faces
    uint8_t interior[LR_MAXV]; // every global face of the vertex is in the region
    uint8_t bnd[LR_MAXV], kind[LR_MAXV];
    int nf0, nv;
    LState start;
} LRegion;

static float lr_energy(const LRegion* R, const LState* s) {
    float e = 0.0f;
    for (int v = 0; v < s->nv; v++) {
        if (!s->alive[v] || (R->kind[v] & 3) == AR_CORNER) continue;
        int d = s->val[v] - (R->bnd[v] ? 3 : 4);
        e += (float)(d * d);
    }
    return e;
}

static bool lr_irregular(const LRegion* R, const LState* s, int v) {
    if (!s->alive[v] || (R->kind[v] & 3) == AR_CORNER) return false;
    return s->val[v] != (R->bnd[v] ? 3 : 4);
}

static float lr_quad_score(const LState* s, const uint8_t q[4]) {
    float worst = 0.0f;
    for (int i = 0; i < 4; i++) worst = fmaxf(worst, corner_dev(s->p[q[(i + 3) % 4]], s->p[q[i]], s->p[q[(i + 1) % 4]]));
    vec3 n0 = v3_cross(v3_sub(s->p[q[1]], s->p[q[0]]), v3_sub(s->p[q[2]], s->p[q[0]]));
    vec3 n1 = v3_cross(v3_sub(s->p[q[2]], s->p[q[0]]), v3_sub(s->p[q[3]], s->p[q[0]]));
    return v3_dot(n0, n1) <= 0.0f ? 1e9f : worst;
}

// Two local vertices joined by an edge of the local faces.
static bool lr_adjacent(const LState* s, int x, int y) {
    for (int i = 0; i < s->nf; i++)
        for (int k = 0; k < 4; k++) {
            int a = s->f[i][k], b = s->f[i][(k + 1) % 4];
            if ((a == x && b == y) || (a == y && b == x)) return true;
        }
    return false;
}

// The face holding the directed edge b -> a, -1.
static int lr_twin(const LState* s, int a, int b) {
    for (int i = 0; i < s->nf; i++)
        for (int k = 0; k < 4; k++)
            if (s->f[i][k] == b && s->f[i][(k + 1) % 4] == a) return i;
    return -1;
}

// Every successor of s (rotations / collapses touching an irregular vertex) into out, returns the count.
static int lr_expand(const ArMesh* m, const ATopo* t, const LRegion* R, const LState* s, LState* out, int cap, float max_score) {
    int n = 0;
    for (int i = 0; i < s->nf && n < cap; i++) {
        bool touches = false;
        for (int k = 0; k < 4; k++) touches |= lr_irregular(R, s, s->f[i][k]);
        if (!touches) continue;
        // edge rotations of this face's edges
        for (int k = 0; k < 4 && n < cap; k++) {
            int a = s->f[i][k], b = s->f[i][(k + 1) % 4];
            int j = lr_twin(s, a, b);
            if (j < 0 || j < i) continue;
            if ((R->kind[a] & 3) && (R->kind[b] & 3)) continue;
            if ((!R->bnd[a] && s->val[a] - 1 < 3) || (!R->bnd[b] && s->val[b] - 1 < 3)) continue;
            int hx[6], h = 0;
            for (int q = 1; q <= 4; q++) hx[h++] = s->f[i][(k + q) % 4]; // b, c, d, a
            int ga = 0;
            for (int q = 0; q < 4; q++)
                if (s->f[j][q] == a) ga = q;
            hx[h++] = s->f[j][(ga + 1) % 4];
            hx[h++] = s->f[j][(ga + 2) % 4];
            bool rep = false;
            for (int x = 0; x < 6; x++)
                for (int y = x + 1; y < 6; y++) rep |= hx[x] == hx[y];
            if (rep) continue;
            for (int opt = 0; opt < 2 && n < cap; opt++) {
                int x = opt ? hx[2] : hx[1], y = opt ? hx[5] : hx[4];
                if (lr_adjacent(s, x, y)) continue;
                if ((!R->interior[x] || !R->interior[y]) && face_has_both(m, t, R->gv[x], R->gv[y], UINT32_MAX)) continue;
                uint8_t q0[4], q1[4];
                if (!opt) {
                    uint8_t A[4] = { (uint8_t)hx[1], (uint8_t)hx[2], (uint8_t)hx[3], (uint8_t)hx[4] };
                    uint8_t B[4] = { (uint8_t)hx[4], (uint8_t)hx[5], (uint8_t)hx[0], (uint8_t)hx[1] };
                    memcpy(q0, A, 4);
                    memcpy(q1, B, 4);
                } else {
                    uint8_t A[4] = { (uint8_t)hx[2], (uint8_t)hx[3], (uint8_t)hx[4], (uint8_t)hx[5] };
                    uint8_t B[4] = { (uint8_t)hx[5], (uint8_t)hx[0], (uint8_t)hx[1], (uint8_t)hx[2] };
                    memcpy(q0, A, 4);
                    memcpy(q1, B, 4);
                }
                float g = fmaxf(lr_quad_score(s, q0), lr_quad_score(s, q1));
                if (g > max_score) continue;
                LState* o = &out[n];
                *o = *s;
                memcpy(o->f[i], q0, 4);
                memcpy(o->f[j], q1, 4);
                o->val[a]--;
                o->val[b]--;
                o->val[x]++;
                o->val[y]++;
                o->energy = lr_energy(R, o);
                o->geo = fmaxf(s->geo, g);
                o->ops = s->ops + 1;
                n++;
            }
        }
        // diagonal collapses of this face
        for (int dg = 0; dg < 2 && n < cap; dg++) {
            int a = s->f[i][dg], b = s->f[i][dg + 1], c = s->f[i][dg + 2], d = s->f[i][(dg + 3) % 4];
            if (!R->interior[a] || !R->interior[c] || R->bnd[a] || R->bnd[c] || R->bnd[b] || R->bnd[d]) continue;
            if ((R->kind[a] & 3) == AR_CORNER || (R->kind[c] & 3) == AR_CORNER) continue;
            if ((R->kind[a] & 3) && (R->kind[c] & 3)) continue;
            if ((R->kind[a] | R->kind[c]) & 0x70) continue;
            if (s->val[b] - 1 < 3 || s->val[d] - 1 < 3) continue;
            // the link condition: a and c share only b and d
            bool bad = false;
            for (int x = 0; x < s->nv && !bad; x++) {
                if (x == b || x == d || x == a || x == c || !s->alive[x]) continue;
                bad = lr_adjacent(s, a, x) && lr_adjacent(s, c, x);
            }
            if (bad) continue;
            int keep = (R->kind[c] & 3) ? c : a, gone = keep == a ? c : a;
            LState* o = &out[n];
            *o = *s;
            // drop face i, rename gone -> keep
            for (int q = i; q + 1 < o->nf; q++) memcpy(o->f[q], o->f[q + 1], 4);
            o->nf--;
            for (int q = 0; q < o->nf; q++)
                for (int r = 0; r < 4; r++)
                    if (o->f[q][r] == gone) o->f[q][r] = (uint8_t)keep;
            o->val[keep] = (int8_t)(s->val[a] + s->val[c] - 2);
            o->val[b]--;
            o->val[d]--;
            o->alive[gone] = 0;
            if (!(R->kind[keep] & 3)) o->p[keep] = v3_scale(v3_add(s->p[a], s->p[c]), 0.5f);
            float g = 0.0f;
            for (int q = 0; q < o->nf; q++) {
                bool has = false;
                for (int r = 0; r < 4; r++) has |= o->f[q][r] == keep;
                if (has) g = fmaxf(g, lr_quad_score(o, o->f[q]));
            }
            if (g > max_score) continue;
            o->energy = lr_energy(R, o);
            o->geo = fmaxf(s->geo, g);
            o->ops = s->ops + 1;
            n++;
        }
    }
    return n;
}

static int cmp_lstate(const void* x, const void* y) {
    const LState* a = x;
    const LState* b = y;
    if (a->energy != b->energy) return a->energy < b->energy ? -1 : 1;
    if (a->ops != b->ops) return a->ops - b->ops;
    return a->geo < b->geo ? -1 : (a->geo > b->geo);
}

// The region around vertex v: its faces and their neighbors' faces (2 rings), quads only.
static bool lr_build(const ArMesh* m, const ATopo* t, uint32_t v, const uint8_t* touched, LRegion* R) {
    memset(R, 0, sizeof *R);
    uint32_t faces[LR_MAXF];
    int nf = 0;
    for (uint32_t i = t->vfs[v]; i < t->vfs[v + 1]; i++) {
        if (nf >= LR_MAXF) return false;
        faces[nf++] = t->vf[i];
    }
    int ring1 = nf;
    for (int r = 0; r < ring1; r++) {
        uint32_t f = faces[r];
        for (uint32_t j = m->fstart[f]; j < m->fstart[f + 1]; j++) {
            uint32_t w = m->fv[j];
            for (uint32_t i = t->vfs[w]; i < t->vfs[w + 1]; i++) {
                uint32_t g = t->vf[i];
                bool have = false;
                for (int k = 0; k < nf && !have; k++) have = faces[k] == g;
                if (have) continue;
                if (nf >= LR_MAXF) return false;
                faces[nf++] = g;
            }
        }
    }
    LState* s = &R->start;
    for (int k = 0; k < nf; k++) {
        uint32_t f = faces[k];
        if (fsize(m, f) != 4) return false;
        for (int q = 0; q < 4; q++) {
            uint32_t g = m->fv[m->fstart[f] + q];
            if (touched[g]) return false;
            int lv = -1;
            for (int x = 0; x < R->nv && lv < 0; x++)
                if (R->gv[x] == g) lv = x;
            if (lv < 0) {
                if (R->nv >= LR_MAXV) return false;
                lv = R->nv++;
                R->gv[lv] = g;
            }
            s->f[k][q] = (uint8_t)lv;
        }
        R->gf[k] = f;
    }
    s->nf = nf;
    s->nv = R->nv;
    R->nf0 = nf;
    for (int x = 0; x < R->nv; x++) {
        uint32_t g = R->gv[x];
        bool all = true;
        for (uint32_t i = t->vfs[g]; i < t->vfs[g + 1] && all; i++) {
            bool in = false;
            for (int k = 0; k < nf && !in; k++) in = faces[k] == t->vf[i];
            all = in;
        }
        R->interior[x] = all;
        R->bnd[x] = t->bnd[g];
        R->kind[x] = m->kind[g];
        s->val[x] = (int8_t)t->val[g];
        s->alive[x] = 1;
        s->p[x] = m->p[g];
    }
    s->energy = lr_energy(R, s);
    s->geo = 0.0f;
    s->ops = 0;
    return true;
}

static bool cancel_dipoles(ArMesh* m, float max_score) {
    if (getenv("TLR_LRD")) LR_DEPTH = atoi(getenv("TLR_LRD"));
    if (getenv("TLR_LRB")) LR_BEAM = atoi(getenv("TLR_LRB"));
    if (LR_BEAM > LR_BEAM_MAX) LR_BEAM = LR_BEAM_MAX;
    LState* beam = malloc(sizeof *beam * LR_BEAM_MAX);
    LState* next = malloc(sizeof *next * LR_BEAM_MAX * 160);
    LRegion* R = malloc(sizeof *R);
    if (!beam || !next || !R) {
        free(beam);
        free(next);
        free(R);
        return false;
    }
    bool ok = true;
    for (int pass = 0; pass < 6 && ok; pass++) {
        ATopo t;
        if (!atopo_build(&t, m)) {
            atopo_free(&t);
            ok = false;
            break;
        }
        uint32_t nf0 = m->nf;
        uint8_t* touched = calloc(m->nv + 1, 1);
        uint8_t* dead = calloc((size_t)nf0 * 2 + 16, 1);
        uint32_t* remap = malloc(sizeof *remap * (m->nv + 1));
        if (!touched || !dead || !remap) {
            free(touched);
            free(dead);
            free(remap);
            atopo_free(&t);
            ok = false;
            break;
        }
        for (uint32_t v = 0; v < m->nv; v++) remap[v] = v;
        uint32_t applied = 0;
        for (uint32_t v = 0; v < m->nv && ok; v++) {
            if (touched[v] || t.bnd[v] || (m->kind[v] & 3) == AR_CORNER || t.val[v] == 4) continue;
            if (!lr_build(m, &t, v, touched, R)) continue;
            float e0 = R->start.energy;
            int nb = 1;
            beam[0] = R->start;
            LState best = R->start;
            for (int depth = 0; depth < LR_DEPTH && nb; depth++) {
                int nn = 0;
                for (int b = 0; b < nb && nn < LR_BEAM * 150; b++)
                    nn += lr_expand(m, &t, R, &beam[b], next + nn, LR_BEAM * 150 - nn, max_score);
                if (!nn) break;
                qsort(next, (size_t)nn, sizeof *next, cmp_lstate);
                if (next[0].energy < best.energy - 0.5f) best = next[0];
                // the beam: the best distinct energies first (states equal in energy and faces are skipped)
                nb = 0;
                for (int k = 0; k < nn && nb < LR_BEAM; k++) {
                    if (next[k].energy > e0 + 2.5f) break; // a step may cost a little on the way
                    beam[nb++] = next[k];
                }
            }
            if (best.energy >= e0 - 0.5f) continue;
            // apply: the region's faces replaced, collapsed vertices renamed
            for (int k = 0; k < R->nf0; k++) dead[R->gf[k]] = 1;
            for (int k = 0; k < best.nf && ok; k++) {
                uint32_t q[4];
                for (int r = 0; r < 4; r++) q[r] = R->gv[best.f[k][r]];
                ok = am_face(m, q, 4);
            }
            for (int x = 0; x < R->nv; x++) {
                touched[R->gv[x]] = 1;
                m->p[R->gv[x]] = best.p[x];
                if (!best.alive[x]) { // merged into the vertex that now has its corners
                    for (int y = 0; y < R->nv; y++)
                        if (best.alive[y]) {
                            bool in_face = false;
                            for (int k = 0; k < best.nf && !in_face; k++)
                                for (int r = 0; r < 4; r++) in_face |= best.f[k][r] == y;
                            (void)in_face;
                        }
                }
            }
            applied++;
        }
        atopo_free(&t);
        free(touched);
        if (ok) ok = am_compact(m, dead);
        free(dead);
        free(remap);
        if (!applied) break;
    }
    free(beam);
    free(next);
    free(R);
    return ok;
}

bool ar_cleanup(ArContext* c, ArMesh* m) {
    if (!fill_small_holes(m, 32)) return false;
    if (!remove_doublets(m)) return false;
    float geo = getenv("TLR_GEO") ? (float)atof(getenv("TLR_GEO")) : 85.0f;
    int depth = getenv("TLR_DEPTH") ? atoi(getenv("TLR_DEPTH")) : 8;
    // odd faces paired through strips (a triangle next to a pentagon: two quads), even n-gons split
    if (!getenv("TLR_NOPAIR") && !pair_odd_faces(m, depth, geo)) return false;
    if (!c->prm->pure_quads && !split_ngons(m)) return false;
    // the triangles left in pairs: with pure quads each one left adds a valence 3 point when split
    if (!tris_to_quads(m, c->prm->pure_quads ? 55.0f : 40.0f)) return false;
    if (!remove_doublets(m)) return false;
    if (!getenv("TLR_NOVAL") && !optimize_valences(m, geo)) return false;
    if (!getenv("TLR_NOBEAM") && !cancel_dipoles(m, geo)) return false;
    if (!remove_doublets(m)) return false;
    return m->nf > 0;
}

// ---------------------------------------------------------------------------
// Catmull-Clark split
// ---------------------------------------------------------------------------

bool ar_subdivide(ArContext* c, ArMesh* m) {
    (void)c;
    uint32_t nv0 = m->nv, nf0 = m->nf, nl = m->fstart[m->nf];
    uint64_t* keys = malloc(sizeof *keys * (nl + 1));
    uint32_t* vals = malloc(sizeof *vals * (nl + 1));
    if (!keys || !vals) {
        free(keys);
        free(vals);
        return false;
    }
    for (uint32_t f = 0; f < nf0; f++) {
        uint32_t s = m->fstart[f], k = fsize(m, f);
        for (uint32_t i = 0; i < k; i++) {
            keys[s + i] = ek(m->fv[s + i], m->fv[s + (i + 1) % k]);
            vals[s + i] = s + i;
        }
    }
    ar_sort_kv_public(keys, vals, nl);
    uint32_t* emid = malloc(sizeof *emid * (nl + 1)); // per corner: the midpoint vertex of the edge after it
    if (!emid) {
        free(keys);
        free(vals);
        return false;
    }
    bool ok = true;
    for (uint32_t i = 0; i < nl && ok;) {
        uint32_t j = i;
        while (j < nl && keys[j] == keys[i]) j++;
        uint32_t a = (uint32_t)(keys[i] >> 32), b = (uint32_t)keys[i];
        uint8_t ka = m->kind[a], kb = m->kind[b];
        uint8_t kind = (uint8_t)((ka & kb & 0x70) | (((ka & 3) && (kb & 3)) ? AR_LINE : AR_FREE) |
                                 ((j - i == 1) ? 8 : 0));
        ok = am_vert(m, v3_scale(v3_add(m->p[a], m->p[b]), 0.5f), kind);
        for (uint32_t x = i; x < j; x++) emid[vals[x]] = m->nv - 1;
        i = j;
    }
    free(keys);
    free(vals);
    uint32_t* fc = malloc(sizeof *fc * (nf0 + 1));
    if (!ok || !fc) {
        free(emid);
        free(fc);
        return false;
    }
    for (uint32_t f = 0; f < nf0 && ok; f++) {
        uint32_t s = m->fstart[f], k = fsize(m, f);
        vec3 cen = v3(0, 0, 0);
        for (uint32_t i = 0; i < k; i++) cen = v3_add(cen, m->p[m->fv[s + i]]);
        ok = am_vert(m, v3_scale(cen, 1.0f / (float)k), AR_FREE);
        fc[f] = m->nv - 1;
    }
    // the new faces after the old ones, then the old dropped
    uint8_t* dead = NULL;
    for (uint32_t f = 0; f < nf0 && ok; f++) {
        uint32_t s = m->fstart[f], k = fsize(m, f);
        for (uint32_t i = 0; i < k && ok; i++) {
            uint32_t q[4] = { m->fv[s + i], emid[s + i], fc[f], emid[s + (i + k - 1) % k] };
            ok = am_face(m, q, 4);
        }
    }
    free(emid);
    free(fc);
    if (ok) {
        dead = calloc(m->nf + 1, 1);
        if (!dead) ok = false;
        else memset(dead, 1, nf0);
    }
    ok = ok && am_compact(m, dead);
    free(dead);
    (void)nv0;
    return ok;
}

// ---------------------------------------------------------------------------
// Relaxation on the surface
// ---------------------------------------------------------------------------

typedef struct RelaxCtx {
    ArContext* c;
    ArMesh* m;
    uint32_t* start;
    uint32_t* nb;
    uint8_t* bnd;  // per vertex: on a boundary of the result
    vec3* in;
    vec3* out;
    float snap_r;
    bool smooth;   // false: only project (the first pass)
    uint32_t chunk;
    uint32_t* vfs; // faces of each vertex (CSR), NULL: the neighbors' mean for every vertex
    uint32_t* vf;
    vec3* fc;      // face centers of the current pass
} RelaxCtx;

static vec3 place(RelaxCtx* r, uint32_t v, vec3 p) {
    ArContext* c = r->c;
    uint8_t kind = r->m->kind[v];
    vec3 q = p, n;
    if (!retopo_surface_nearest(&c->surf, p, 2.0f * c->h, &q, &n, NULL)) // near first (the BVH prunes almost everything)
        retopo_surface_nearest(&c->surf, p, FLT_MAX, &q, &n, NULL);
    if (kind & 3) {
        vec3 f;
        if (ar_feature_snap(c, q, r->snap_r, (kind & 3) == AR_CORNER, &f)) q = f;
        else if ((kind & 3) == AR_CORNER && ar_feature_snap(c, q, r->snap_r, false, &f)) q = f;
    }
    for (int ax = 0; ax < 3; ax++)
        if (kind & (0x10 << ax)) v3_set(&q, ax, 0.0f);
    return q;
}

static void relax_job(void* arg, int k) {
    RelaxCtx* r = arg;
    ArMesh* m = r->m;
    uint32_t v0 = (uint32_t)k * r->chunk, v1 = v0 + r->chunk < m->nv ? v0 + r->chunk : m->nv;
    for (uint32_t v = v0; v < v1; v++) {
        vec3 p = r->in[v];
        uint8_t kind = m->kind[v];
        if (r->smooth && r->vfs && !(kind & 3) && !r->bnd[v] && r->vfs[v + 1] - r->vfs[v] >= 3) {
            vec3 avg = v3(0, 0, 0);
            for (uint32_t i = r->vfs[v]; i < r->vfs[v + 1]; i++) avg = v3_add(avg, r->fc[r->vf[i]]);
            avg = v3_scale(avg, 1.0f / (float)(r->vfs[v + 1] - r->vfs[v]));
            // the mean of the face centers sits inside the ring: pulled out by the neighbors' mean (Taubin-like)
            vec3 nmean = v3(0, 0, 0);
            for (uint32_t i = r->start[v]; i < r->start[v + 1]; i++) nmean = v3_add(nmean, r->in[r->nb[i]]);
            nmean = v3_scale(nmean, 1.0f / (float)(r->start[v + 1] - r->start[v] ? r->start[v + 1] - r->start[v] : 1));
            vec3 target = v3_add(v3_scale(avg, 0.5f), v3_scale(nmean, 0.5f));
            p = v3_add(p, v3_scale(v3_sub(target, p), 0.7f));
        } else if (r->smooth && (kind & 3) != AR_CORNER) {
            uint32_t a = r->start[v], b = r->start[v + 1];
            if (b - a >= 2) {
                vec3 avg = v3(0, 0, 0);
                uint32_t cnt = 0;
                for (uint32_t i = a; i < b; i++) {
                    uint32_t w = r->nb[i];
                    // feature and boundary vertices average only along their own kind (they slide along it)
                    if (((kind & 3) || r->bnd[v]) && !((m->kind[w] & 3) || r->bnd[w])) continue;
                    avg = v3_add(avg, r->in[w]);
                    cnt++;
                }
                if (cnt >= 2 || (cnt >= 1 && !(kind & 3) && !r->bnd[v])) {
                    avg = v3_scale(avg, 1.0f / (float)cnt);
                    p = v3_add(p, v3_scale(v3_sub(avg, p), 0.5f));
                }
            }
        }
        r->out[v] = place(r, v, p);
    }
}

void ar_relax(ArContext* c, ArMesh* m, int iterations) {
    if (!m->nv) return;
    // vertex neighbors through the faces' edges (each undirected edge once per side)
    uint32_t nl = m->fstart[m->nf];
    uint32_t* start = calloc(m->nv + 2, sizeof *start);
    uint64_t* keys = malloc(sizeof *keys * (nl + 1));
    uint8_t* bnd = calloc(m->nv + 1, 1);
    vec3* tmp = malloc(sizeof *tmp * (m->nv + 1));
    if (!start || !keys || !bnd || !tmp) {
        free(start);
        free(keys);
        free(bnd);
        free(tmp);
        return;
    }
    for (uint32_t f = 0; f < m->nf; f++) {
        uint32_t s = m->fstart[f], k = fsize(m, f);
        for (uint32_t i = 0; i < k; i++) keys[s + i] = ek(m->fv[s + i], m->fv[s + (i + 1) % k]);
    }
    ar_sort_u64(keys, nl);
    uint32_t nu = 0;
    for (uint32_t i = 0; i < nl;) {
        uint32_t j = i;
        while (j < nl && keys[j] == keys[i]) j++;
        if (j - i == 1) bnd[(uint32_t)(keys[i] >> 32)] = bnd[(uint32_t)keys[i]] = 1;
        keys[nu++] = keys[i];
        i = j;
    }
    for (uint32_t k = 0; k < nu; k++) {
        start[(uint32_t)(keys[k] >> 32) + 1]++;
        start[(uint32_t)keys[k] + 1]++;
    }
    for (uint32_t v = 0; v < m->nv; v++) start[v + 1] += start[v];
    uint32_t* nb = malloc(sizeof *nb * (start[m->nv] + 1));
    uint32_t* at = malloc(sizeof *at * (m->nv + 1));
    if (!nb || !at) {
        free(start);
        free(keys);
        free(bnd);
        free(tmp);
        free(nb);
        free(at);
        return;
    }
    memcpy(at, start, sizeof *at * m->nv);
    for (uint32_t k = 0; k < nu; k++) {
        uint32_t a = (uint32_t)(keys[k] >> 32), b = (uint32_t)keys[k];
        nb[at[a]++] = b;
        nb[at[b]++] = a;
    }
    free(at);
    free(keys);
    // faces of each vertex (the free vertices go to the mean of their faces' centers: square quads)
    uint32_t* vfs = calloc(m->nv + 2, sizeof *vfs);
    uint32_t* vf = malloc(sizeof *vf * (nl + 1));
    vec3* fc = malloc(sizeof *fc * (m->nf + 1));
    if (vfs && vf && fc) {
        for (uint32_t i = 0; i < nl; i++) vfs[m->fv[i] + 1]++;
        for (uint32_t v = 0; v < m->nv; v++) vfs[v + 1] += vfs[v];
        uint32_t* at2 = malloc(sizeof *at2 * (m->nv + 1));
        if (at2) {
            memcpy(at2, vfs, sizeof *at2 * m->nv);
            for (uint32_t f = 0; f < m->nf; f++)
                for (uint32_t i = m->fstart[f]; i < m->fstart[f + 1]; i++) vf[at2[m->fv[i]]++] = f;
            free(at2);
        } else {
            free(vfs);
            vfs = NULL;
        }
    } else {
        free(vfs);
        vfs = NULL;
    }
    RelaxCtx r = { c, m, start, nb, bnd, m->p, tmp, 0.75f * c->h, false, 2048, vfs, vf, fc };
    int chunks = (int)((m->nv + r.chunk - 1) / r.chunk);
    for (int it = 0; it <= iterations; it++) {
        r.smooth = it > 0;
        r.in = m->p;
        r.out = tmp;
        if (r.vfs)
            for (uint32_t f = 0; f < m->nf; f++) {
                vec3 s = v3(0, 0, 0);
                for (uint32_t i = m->fstart[f]; i < m->fstart[f + 1]; i++) s = v3_add(s, m->p[m->fv[i]]);
                fc[f] = v3_scale(s, 1.0f / (float)fsize(m, f));
            }
        tl_parallel_for(chunks, relax_job, &r);
        memcpy(m->p, tmp, sizeof *tmp * m->nv);
        if (!ar_progress(c, (float)(it + 1) / (float)(iterations + 1))) break;
    }
    free(vfs);
    free(vf);
    free(fc);
    free(start);
    free(nb);
    free(bnd);
    free(tmp);
}

// ---------------------------------------------------------------------------
// Mirror and output
// ---------------------------------------------------------------------------

bool ar_mirror(ArContext* c, ArMesh* m) {
    for (int ax = 0; ax < 3; ax++) {
        if (!(c->prm->symmetry & (1 << ax))) continue;
        uint8_t bit = (uint8_t)(0x10 << ax);
        uint32_t nv0 = m->nv, nf0 = m->nf;
        uint32_t* twin = malloc(sizeof *twin * (nv0 + 1));
        if (!twin) return false;
        float eps = 0.05f * c->h;
        // the half's border vertices near the plane are on it too (the seam)
        uint8_t* onb = calloc(nv0 + 1, 1);
        HalfEdges he;
        if (onb && he_build(&he, m)) {
            for (uint32_t i = 0; i < he.n; i++) {
                uint32_t a = (uint32_t)(he.key[i] >> 32), b = (uint32_t)he.key[i];
                if (he_find(&he, b, a) == UINT32_MAX) onb[a] = onb[b] = 1;
            }
        }
        he_free(&he);
        for (uint32_t v = 0; v < nv0; v++) {
            float x = v3_get(m->p[v], ax);
            if ((m->kind[v] & bit) || fabsf(x) < eps * 0.1f || (onb && onb[v] && fabsf(x) < 0.5f * c->h)) {
                v3_set(&m->p[v], ax, 0.0f);
                twin[v] = v;
                continue;
            }
            vec3 q = m->p[v];
            v3_set(&q, ax, -x);
            if (!am_vert(m, q, m->kind[v])) {
                free(twin);
                return false;
            }
            twin[v] = m->nv - 1;
        }
        for (uint32_t f = 0; f < nf0; f++) {
            uint32_t s = m->fstart[f], k = fsize(m, f), buf[64];
            if (k > 64) continue;
            for (uint32_t i = 0; i < k; i++) buf[i] = twin[m->fv[s + k - 1 - i]];
            if (!am_face(m, buf, k)) {
                free(twin);
                return false;
            }
        }
        free(twin);
        free(onb);
    }
    return true;
}

bool ar_to_mesh(const ArMesh* a, Mesh* out) {
    mesh_reset(out);
    out->refcount = 0;
    for (uint32_t v = 0; v < a->nv; v++) {
        mesh_add_vert(out, a->p[v]);
        out->vsel[v] = false;
    }
    if (out->vert_count != a->nv) return false;
    for (uint32_t f = 0; f < a->nf; f++) mesh_add_face(out, a->fv + a->fstart[f], a->fstart[f + 1] - a->fstart[f]);
    if (out->face_count != a->nf) return false;
    mesh_rebuild(out);
    return true;
}

// TLENDER_RETOPO_DEBUG: face sizes and vertex valences of a stage.
void ar_debug_mesh(const char* what, const ArMesh* m) {
    uint32_t hist[9] = { 0 };
    {
        HalfEdges he;
        if (he_build(&he, m)) {
            uint32_t open = 0, dup = 0;
            for (uint32_t i = 0; i < he.n; i++) {
                if (i + 1 < he.n && he.key[i] == he.key[i + 1]) dup++;
                uint64_t k = he.key[i];
                if (he_find(&he, (uint32_t)k, (uint32_t)(k >> 32)) == UINT32_MAX) open++;
            }
            printf("    [%s] arestas sem par %u, repetidas %u\n", what, open, dup);
        }
        he_free(&he);
    }
    for (uint32_t f = 0; f < m->nf; f++) {
        uint32_t k = fsize(m, f);
        hist[k < 8 ? k : 8]++;
    }
    uint32_t* deg = calloc(m->nv + 1, sizeof *deg);
    uint32_t vh[9] = { 0 };
    if (deg) {
        for (uint32_t i = 0; i < m->fstart[m->nf]; i++) deg[m->fv[i]]++;
        for (uint32_t v = 0; v < m->nv; v++) vh[deg[v] < 8 ? deg[v] : 8]++;
        free(deg);
    }
    printf("    [%s] %u verts, %u faces: tri %u quad %u pent %u hex %u 7+ %u | faces/vert 1:%u 2:%u 3:%u 4:%u 5:%u 6:%u 7+:%u\n",
           what, m->nv, m->nf, hist[3], hist[4], hist[5], hist[6], hist[7] + hist[8], vh[1], vh[2], vh[3], vh[4], vh[5], vh[6],
           vh[7] + vh[8]);
}

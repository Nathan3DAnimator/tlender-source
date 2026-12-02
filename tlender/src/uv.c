#include "uv.h"

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"

// Islands are flattened as "charts": the faces of an island with one vertex per UV corner group (corners of a mesh
// vertex joined across the island's uncut edges), triangulated, each triangle with its rest shape in its own plane.
// Conformal maps solve Lévy's least squares conformal maps (LSCM) with two pinned vertices; Minimum Stretch then runs
// as-rigid-as-possible iterations (local rotations, global cotangent Laplacian). Both systems are sparse, 2x2 blocks per
// vertex pair, factored by a supernodal sparse Cholesky (conjugate gradients when too big to factor).

void uv_unwrap_defaults(UvUnwrapOptions* o) {
    memset(o, 0, sizeof *o);
    o->method = UV_MIN_STRETCH;
    o->iterations = 10;
    o->margin = 0.001f;
    o->pack = true;
    o->rotate = true;
}

void uv_auto_defaults(UvAutoOptions* o) {
    memset(o, 0, sizeof *o);
    o->sharp_angle = 60.0f;
    o->max_distortion = 0.08f;
    o->margin = 0.005f;
    o->keep_seams = true;
    o->straighten = true;
}

// ---------------------------------------------------------------------------------------------------------------------
// Small tools: union-find, a 64-bit hash set/map, a binary heap
// ---------------------------------------------------------------------------------------------------------------------

static uint32_t uf_find(uint32_t* p, uint32_t x) {
    while (p[x] != x) {
        p[x] = p[p[x]];
        x = p[x];
    }
    return x;
}

static void uf_union(uint32_t* p, uint32_t a, uint32_t b) {
    a = uf_find(p, a);
    b = uf_find(p, b);
    if (a == b) return;
    if (a < b) p[b] = a;
    else p[a] = b;
}

typedef struct Map64 {
    uint64_t* keys; // UINT64_MAX = empty
    uint32_t* vals;
    uint32_t cap, count;
} Map64;

static bool map_init(Map64* h, uint32_t expected) {
    uint32_t cap = 16;
    while (cap < expected * 2 + 2) cap *= 2;
    h->keys = malloc(sizeof *h->keys * cap);
    h->vals = malloc(sizeof *h->vals * cap);
    h->cap = cap;
    h->count = 0;
    if (!h->keys || !h->vals) return false;
    for (uint32_t i = 0; i < cap; i++) h->keys[i] = UINT64_MAX;
    return true;
}

static void map_free(Map64* h) {
    free(h->keys);
    free(h->vals);
    memset(h, 0, sizeof *h);
}

static uint32_t map_slot(const Map64* h, uint64_t key) {
    uint64_t x = key * 0x9E3779B97F4A7C15ull;
    uint32_t i = (uint32_t)(x >> 32) & (h->cap - 1);
    while (h->keys[i] != UINT64_MAX && h->keys[i] != key) i = (i + 1) & (h->cap - 1);
    return i;
}

static bool map_grow(Map64* h) {
    Map64 n;
    if (!map_init(&n, h->cap)) {
        map_free(&n);
        return false;
    }
    for (uint32_t i = 0; i < h->cap; i++)
        if (h->keys[i] != UINT64_MAX) {
            uint32_t s = map_slot(&n, h->keys[i]);
            n.keys[s] = h->keys[i];
            n.vals[s] = h->vals[i];
            n.count++;
        }
    map_free(h);
    *h = n;
    return true;
}

// Pointer to the value of key (added with *added = true and value 0 when new), NULL without memory.
static uint32_t* map_get_or_add(Map64* h, uint64_t key, bool* added) {
    if ((h->count + 1) * 2 > h->cap && !map_grow(h)) return NULL;
    uint32_t s = map_slot(h, key);
    *added = h->keys[s] != key;
    if (*added) {
        h->keys[s] = key;
        h->vals[s] = 0;
        h->count++;
    }
    return &h->vals[s];
}

static const uint32_t* map_get(const Map64* h, uint64_t key) {
    if (!h->cap) return NULL;
    uint32_t s = map_slot(h, key);
    return h->keys[s] == key ? &h->vals[s] : NULL;
}

static uint64_t pair_key(uint32_t a, uint32_t b) {
    return a < b ? ((uint64_t)a << 32) | b : ((uint64_t)b << 32) | a;
}

typedef struct HeapItem {
    double d;
    uint32_t v;
} HeapItem;

typedef struct Heap {
    HeapItem* a;
    uint32_t n, cap;
} Heap;

static bool heap_push(Heap* h, double d, uint32_t v) {
    if (h->n + 1 > h->cap) {
        uint32_t cap = h->cap ? h->cap * 2 : 64;
        HeapItem* a = realloc(h->a, sizeof *a * cap);
        if (!a) return false;
        h->a = a;
        h->cap = cap;
    }
    uint32_t i = h->n++;
    while (i > 0) {
        uint32_t p = (i - 1) / 2;
        if (h->a[p].d <= d) break;
        h->a[i] = h->a[p];
        i = p;
    }
    h->a[i].d = d;
    h->a[i].v = v;
    return true;
}

static HeapItem heap_pop(Heap* h) {
    HeapItem top = h->a[0], last = h->a[--h->n];
    uint32_t i = 0;
    for (;;) {
        uint32_t c = i * 2 + 1;
        if (c >= h->n) break;
        if (c + 1 < h->n && h->a[c + 1].d < h->a[c].d) c++;
        if (h->a[c].d >= last.d) break;
        h->a[i] = h->a[c];
        i = c;
    }
    if (h->n) h->a[i] = last;
    return top;
}

// ---------------------------------------------------------------------------------------------------------------------
// Mesh topology for unwrapping: edge of each loop, loops of each edge, face normals and areas
// ---------------------------------------------------------------------------------------------------------------------

typedef struct Topo {
    const Mesh* m;
    uint32_t* loop_edge;  // per loop
    uint32_t* loop_face;  // per loop
    uint32_t* edge_start; // edge -> its loops (edge_count + 1)
    uint32_t* edge_loops;
    vec3* fn;             // face normals (unit)
    float* fa;            // face areas
    // Chart building scratch (stamped, never cleared)
    uint32_t* uf;         // per loop
    uint32_t* fmark;      // per face
    uint32_t* vmark;      // per loop (as a union-find root)
    uint32_t* vid;        // per loop: chart vertex of that root
    uint32_t stamp;
} Topo;

static void topo_free(Topo* t) {
    free(t->loop_edge);
    free(t->loop_face);
    free(t->edge_start);
    free(t->edge_loops);
    free(t->fn);
    free(t->fa);
    free(t->uf);
    free(t->fmark);
    free(t->vmark);
    free(t->vid);
    memset(t, 0, sizeof *t);
}

static bool topo_init(Topo* t, const Mesh* m) {
    memset(t, 0, sizeof *t);
    t->m = m;
    uint32_t nl = m->loop_count ? m->loop_count : 1, nf = m->face_count ? m->face_count : 1;
    t->loop_edge = mesh_loop_edges(m);
    t->loop_face = mesh_loop_faces(m);
    t->edge_start = calloc((size_t)m->edge_count + 1, sizeof *t->edge_start);
    t->edge_loops = malloc(sizeof *t->edge_loops * nl);
    t->fn = malloc(sizeof *t->fn * nf);
    t->fa = malloc(sizeof *t->fa * nf);
    t->uf = malloc(sizeof *t->uf * nl);
    t->fmark = calloc(nf, sizeof *t->fmark);
    t->vmark = calloc(nl, sizeof *t->vmark);
    t->vid = malloc(sizeof *t->vid * nl);
    if (!t->loop_edge || !t->loop_face || !t->edge_start || !t->edge_loops || !t->fn || !t->fa || !t->uf || !t->fmark ||
        !t->vmark || !t->vid) {
        topo_free(t);
        return false;
    }
    for (uint32_t l = 0; l < m->loop_count; l++) t->edge_start[t->loop_edge[l] + 1]++;
    for (uint32_t e = 0; e < m->edge_count; e++) t->edge_start[e + 1] += t->edge_start[e];
    uint32_t* fill = malloc(sizeof *fill * (m->edge_count ? m->edge_count : 1));
    if (!fill) {
        topo_free(t);
        return false;
    }
    memcpy(fill, t->edge_start, sizeof *fill * m->edge_count);
    for (uint32_t l = 0; l < m->loop_count; l++) t->edge_loops[fill[t->loop_edge[l]]++] = l;
    free(fill);
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s = m->face_start[f], n = m->face_size[f];
        vec3 nrm = v3(0, 0, 0);
        for (uint32_t i = 0; i < n; i++) { // Newell
            vec3 c = m->co[m->loops[s + i]], d = m->co[m->loops[s + (i + 1) % n]];
            nrm.x += (c.y - d.y) * (c.z + d.z);
            nrm.y += (c.z - d.z) * (c.x + d.x);
            nrm.z += (c.x - d.x) * (c.y + d.y);
        }
        t->fa[f] = 0.5f * v3_len(nrm);
        t->fn[f] = v3_norm(nrm);
    }
    return true;
}

static uint32_t topo_next_stamp(Topo* t) {
    if (++t->stamp == 0) { // wrapped: clear the marks once
        memset(t->fmark, 0, sizeof *t->fmark * (t->m->face_count ? t->m->face_count : 1));
        memset(t->vmark, 0, sizeof *t->vmark * (t->m->loop_count ? t->m->loop_count : 1));
        t->stamp = 1;
    }
    return t->stamp;
}

// The other loop of a manifold edge (two faces), UINT32_MAX otherwise.
static uint32_t edge_other(const Topo* t, uint32_t e, uint32_t l) {
    if (e == UINT32_MAX || t->edge_start[e + 1] - t->edge_start[e] != 2) return UINT32_MAX;
    uint32_t a = t->edge_loops[t->edge_start[e]], b = t->edge_loops[t->edge_start[e] + 1];
    return a == l ? b : a;
}

static float edge_length(const Mesh* m, uint32_t e) { return v3_len(v3_sub(m->co[m->edges[e][0]], m->co[m->edges[e][1]])); }

// Loops l1, l2 run along the same edge in two faces: the corners at each end of the edge, in each face.
static void edge_corners(const Topo* t, uint32_t l1, uint32_t l2, uint32_t c1[2], uint32_t c2[2]) {
    const Mesh* m = t->m;
    uint32_t n1 = mesh_loop_next(m, t->loop_face[l1], l1), n2 = mesh_loop_next(m, t->loop_face[l2], l2);
    c1[0] = l1;
    c1[1] = n1;
    if (m->loops[l1] == m->loops[l2]) {
        c2[0] = l2;
        c2[1] = n2;
    } else { // opposite winding (the usual case)
        c2[0] = n2;
        c2[1] = l2;
    }
}

static bool uv_equal(const float* a, const float* b) { return fabsf(a[0] - b[0]) < 1e-5f && fabsf(a[1] - b[1]) < 1e-5f; }

// ---------------------------------------------------------------------------------------------------------------------
// Charts
// ---------------------------------------------------------------------------------------------------------------------

typedef struct Chart {
    uint32_t nf, nv, nt, nl;
    uint32_t* faces;
    uint32_t* loop;      // nl: the chart's loops
    uint32_t* loop_v;    // nl: their chart vertex
    uint32_t* vmesh;     // nv: mesh vertex
    vec3* pos;           // nv
    double (*uv)[2];     // nv
    uint8_t* pin;        // nv: pinned (uv holds the pin)
    uint32_t (*tri)[3];  // nt
    double (*q)[6];      // nt: rest shape in the triangle's plane (x0 y0 x1 y1 x2 y2)
    double* ta;          // nt: 3D area (0: degenerate, ignored)
    double area3d;
    uint32_t* nd;        // its nested dissection order (kept for the next factorization), NULL until then
    int threads;         // factorizations may use this many threads (0: one)
} Chart;

static void chart_free(Chart* c) {
    free(c->faces);
    free(c->loop);
    free(c->loop_v);
    free(c->vmesh);
    free(c->pos);
    free(c->uv);
    free(c->pin);
    free(c->tri);
    free(c->q);
    free(c->ta);
    free(c->nd);
    memset(c, 0, sizeof *c);
}

// Builds the chart of the given faces: corners of a vertex are one chart vertex when the faces around it are joined
// by edges that are manifold, inside the chart and not cut (in cut or cut2, either may be NULL). use_pins: pinned loops
// pin their vertex at their UV.
static bool chart_build(Topo* t, const uint32_t* faces, uint32_t nf, const uint8_t* cut, const uint8_t* cut2, bool use_pins,
                        Chart* c) {
    const Mesh* m = t->m;
    memset(c, 0, sizeof *c);
    uint32_t stamp = topo_next_stamp(t);
    uint32_t nl = 0, nt = 0;
    for (uint32_t i = 0; i < nf; i++) {
        uint32_t f = faces[i], s = m->face_start[f], n = m->face_size[f];
        t->fmark[f] = stamp;
        for (uint32_t k = 0; k < n; k++) t->uf[s + k] = s + k;
        nl += n;
        nt += n - 2;
    }
    for (uint32_t i = 0; i < nf; i++) {
        uint32_t f = faces[i], s = m->face_start[f], n = m->face_size[f];
        for (uint32_t k = 0; k < n; k++) {
            uint32_t l = s + k, e = t->loop_edge[l];
            if ((cut && cut[e]) || (cut2 && cut2[e])) continue;
            uint32_t o = edge_other(t, e, l);
            if (o == UINT32_MAX || o < l) continue; // each pair once
            uint32_t g = t->loop_face[o];
            if (g == f || t->fmark[g] != stamp) continue;
            uint32_t c1[2], c2[2];
            edge_corners(t, l, o, c1, c2);
            uf_union(t->uf, c1[0], c2[0]);
            uf_union(t->uf, c1[1], c2[1]);
        }
    }
    c->nf = nf;
    c->nl = nl;
    c->nt = nt;
    c->faces = malloc(sizeof *c->faces * (nf ? nf : 1));
    c->loop = malloc(sizeof *c->loop * (nl ? nl : 1));
    c->loop_v = malloc(sizeof *c->loop_v * (nl ? nl : 1));
    c->tri = malloc(sizeof *c->tri * (nt ? nt : 1));
    c->q = malloc(sizeof *c->q * (nt ? nt : 1));
    c->ta = malloc(sizeof *c->ta * (nt ? nt : 1));
    if (!c->faces || !c->loop || !c->loop_v || !c->tri || !c->q || !c->ta) {
        chart_free(c);
        return false;
    }
    memcpy(c->faces, faces, sizeof *faces * nf);
    uint32_t nv = 0, li = 0;
    for (uint32_t i = 0; i < nf; i++) {
        uint32_t f = faces[i], s = m->face_start[f], n = m->face_size[f];
        for (uint32_t k = 0; k < n; k++) {
            uint32_t r = uf_find(t->uf, s + k);
            if (t->vmark[r] != stamp) {
                t->vmark[r] = stamp;
                t->vid[r] = nv++;
            }
            c->loop[li] = s + k;
            c->loop_v[li++] = t->vid[r];
        }
    }
    c->nv = nv;
    c->vmesh = malloc(sizeof *c->vmesh * (nv ? nv : 1));
    c->pos = malloc(sizeof *c->pos * (nv ? nv : 1));
    c->uv = calloc(nv ? nv : 1, sizeof *c->uv);
    c->pin = calloc(nv ? nv : 1, sizeof *c->pin);
    if (!c->vmesh || !c->pos || !c->uv || !c->pin) {
        chart_free(c);
        return false;
    }
    for (uint32_t i = 0; i < nl; i++) {
        uint32_t l = c->loop[i], v = c->loop_v[i];
        c->vmesh[v] = m->loops[l];
        c->pos[v] = m->co[m->loops[l]];
        if (use_pins && (m->lflag[l] & MESH_LOOP_UV_PIN)) {
            c->pin[v] = 1;
            c->uv[v][0] = m->uv[l][0];
            c->uv[v][1] = m->uv[l][1];
        }
    }
    // Triangles: quads split along the shorter diagonal, other polygons as a fan.
    uint32_t ti = 0;
    li = 0;
    c->area3d = 0.0;
    for (uint32_t i = 0; i < nf; i++) {
        uint32_t n = m->face_size[faces[i]];
        const uint32_t* lv = c->loop_v + li;
        uint32_t corner[64][3], ntri = 0;
        if (n == 4) {
            float d02 = v3_len(v3_sub(c->pos[lv[0]], c->pos[lv[2]])), d13 = v3_len(v3_sub(c->pos[lv[1]], c->pos[lv[3]]));
            static const uint32_t a[2][3] = { { 0, 1, 2 }, { 0, 2, 3 } }, b[2][3] = { { 0, 1, 3 }, { 1, 2, 3 } };
            for (int k = 0; k < 2; k++)
                for (int j = 0; j < 3; j++) corner[k][j] = d02 <= d13 ? a[k][j] : b[k][j];
            ntri = 2;
        }
        for (uint32_t k = 1; n != 4 && k + 1 < n; k++) {
            if (ntri < 64) {
                corner[ntri][0] = 0;
                corner[ntri][1] = k;
                corner[ntri][2] = k + 1;
                ntri++;
            } else { // very large polygons: the rest of the fan directly
                uint32_t* tr = c->tri[ti];
                tr[0] = lv[0];
                tr[1] = lv[k];
                tr[2] = lv[k + 1];
                ti++;
            }
        }
        for (uint32_t k = 0; k < ntri; k++) {
            uint32_t* tr = c->tri[ti++];
            for (int j = 0; j < 3; j++) tr[j] = lv[corner[k][j]];
        }
        li += n;
    }
    c->nt = ti;
    for (uint32_t i = 0; i < c->nt; i++) {
        vec3 p0 = c->pos[c->tri[i][0]], p1 = c->pos[c->tri[i][1]], p2 = c->pos[c->tri[i][2]];
        vec3 e1 = v3_sub(p1, p0), e2 = v3_sub(p2, p0), n = v3_cross(e1, e2);
        double area = 0.5 * v3_len(n), l1 = v3_len(e1);
        double* q = c->q[i];
        memset(q, 0, sizeof c->q[i]);
        if (area < 1e-14 || l1 < 1e-9) {
            c->ta[i] = 0.0;
            continue;
        }
        vec3 x = v3_scale(e1, (float)(1.0 / l1)), y = v3_cross(v3_norm(n), x);
        q[2] = l1;
        q[4] = v3_dot(e2, x);
        q[5] = v3_dot(e2, y);
        c->ta[i] = area;
        c->area3d += area;
    }
    return true;
}

static void chart_write(Mesh* m, const Chart* c) {
    for (uint32_t i = 0; i < c->nl; i++) {
        m->uv[c->loop[i]][0] = (float)c->uv[c->loop_v[i]][0];
        m->uv[c->loop[i]][1] = (float)c->uv[c->loop_v[i]][1];
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Sparse systems in 2x2 blocks (one block row per vertex), block-Jacobi preconditioned conjugate gradients
// ---------------------------------------------------------------------------------------------------------------------

typedef struct BlockSys {
    uint32_t n;
    uint32_t* rs;   // n + 1
    uint32_t* col;
    double (*b)[4]; // row-major 2x2 blocks
} BlockSys;

static void bsys_free(BlockSys* s) {
    free(s->rs);
    free(s->col);
    free(s->b);
    memset(s, 0, sizeof *s);
}

// Pattern: every vertex with itself and its triangle neighbors; values zero.
static bool bsys_init(BlockSys* s, uint32_t n, const uint32_t (*tri)[3], uint32_t nt) {
    memset(s, 0, sizeof *s);
    s->n = n;
    s->rs = calloc((size_t)n + 1, sizeof *s->rs);
    if (!s->rs) return false;
    for (uint32_t t = 0; t < nt; t++)
        for (int k = 0; k < 3; k++) s->rs[tri[t][k] + 1] += 2;
    for (uint32_t i = 0; i < n; i++) s->rs[i + 1] += s->rs[i] + 1; // + itself
    uint32_t total = s->rs[n];
    uint32_t* tmp = malloc(sizeof *tmp * (total ? total : 1));
    uint32_t* fill = malloc(sizeof *fill * (n ? n : 1));
    if (!tmp || !fill) {
        free(tmp);
        free(fill);
        bsys_free(s);
        return false;
    }
    for (uint32_t i = 0; i < n; i++) {
        fill[i] = s->rs[i];
        tmp[fill[i]++] = i;
    }
    for (uint32_t t = 0; t < nt; t++)
        for (int k = 0; k < 3; k++) {
            uint32_t a = tri[t][k];
            tmp[fill[a]++] = tri[t][(k + 1) % 3];
            tmp[fill[a]++] = tri[t][(k + 2) % 3];
        }
    // Sort and unique each row, compacting in place.
    uint32_t w = 0;
    uint32_t start = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t a = start, b = s->rs[i + 1];
        start = b;
        for (uint32_t x = a + 1; x < b; x++) { // insertion sort (rows are short)
            uint32_t v = tmp[x], y = x;
            while (y > a && tmp[y - 1] > v) {
                tmp[y] = tmp[y - 1];
                y--;
            }
            tmp[y] = v;
        }
        uint32_t row_start = w;
        for (uint32_t x = a; x < b; x++)
            if (x == a || tmp[x] != tmp[x - 1]) tmp[w++] = tmp[x];
        s->rs[i] = row_start;
    }
    s->rs[n] = w;
    free(fill);
    s->col = realloc(tmp, sizeof *tmp * (w ? w : 1));
    if (!s->col) s->col = tmp;
    s->b = calloc(w ? w : 1, sizeof *s->b);
    if (!s->b) {
        bsys_free(s);
        return false;
    }
    return true;
}

static double* bsys_at(BlockSys* s, uint32_t r, uint32_t c) {
    for (uint32_t k = s->rs[r]; k < s->rs[r + 1]; k++)
        if (s->col[k] == c) return s->b[k];
    return NULL;
}

static void bsys_add(BlockSys* s, uint32_t r, uint32_t c, double b00, double b01, double b10, double b11) {
    double* b = bsys_at(s, r, c);
    if (!b) return;
    b[0] += b00;
    b[1] += b01;
    b[2] += b10;
    b[3] += b11;
}

// Fixes the vertices in `fixed` at x: their rows become the identity and their columns move to the right-hand side.
static void bsys_fix(BlockSys* s, const uint8_t* fixed, const double (*x)[2], double (*rhs)[2]) {
    for (uint32_t r = 0; r < s->n; r++) {
        for (uint32_t k = s->rs[r]; k < s->rs[r + 1]; k++) {
            uint32_t c = s->col[k];
            double* b = s->b[k];
            if (fixed[r]) {
                b[0] = b[3] = c == r ? 1.0 : 0.0;
                b[1] = b[2] = 0.0;
            } else if (fixed[c]) {
                rhs[r][0] -= b[0] * x[c][0] + b[1] * x[c][1];
                rhs[r][1] -= b[2] * x[c][0] + b[3] * x[c][1];
                b[0] = b[1] = b[2] = b[3] = 0.0;
            }
        }
        if (fixed[r]) {
            rhs[r][0] = x[r][0];
            rhs[r][1] = x[r][1];
        }
    }
}

static void bsys_mul(const BlockSys* s, const double (*x)[2], double (*y)[2]) {
    for (uint32_t r = 0; r < s->n; r++) {
        double a = 0.0, b = 0.0;
        for (uint32_t k = s->rs[r]; k < s->rs[r + 1]; k++) {
            const double* m = s->b[k];
            const double* v = x[s->col[k]];
            a += m[0] * v[0] + m[1] * v[1];
            b += m[2] * v[0] + m[3] * v[1];
        }
        y[r][0] = a;
        y[r][1] = b;
    }
}

typedef struct Chol Chol;
static void chol_solve(const Chol* ch, const double (*rhs)[2], double (*x)[2]);

// Conjugate gradients from x (warm start) to a relative residual of tol, preconditioned by the diagonal blocks or by a
// factored nearby system (pc). Returns the iterations, -1 without memory.
static int bsys_solve_pc(const BlockSys* s, const double (*rhs)[2], double (*x)[2], int max_iter, double tol,
                         const Chol* pc) {
    uint32_t n = s->n;
    double(*r)[2] = malloc(sizeof *r * n);
    double(*z)[2] = malloc(sizeof *z * n);
    double(*p)[2] = malloc(sizeof *p * n);
    double(*ap)[2] = malloc(sizeof *ap * n);
    double(*pre)[4] = malloc(sizeof *pre * n);
    if (!r || !z || !p || !ap || !pre) {
        free(r);
        free(z);
        free(p);
        free(ap);
        free(pre);
        return -1;
    }
    for (uint32_t i = 0; i < n; i++) { // inverse diagonal blocks
        double* d = NULL;
        for (uint32_t k = s->rs[i]; k < s->rs[i + 1]; k++)
            if (s->col[k] == i) d = s->b[k];
        double det = d ? d[0] * d[3] - d[1] * d[2] : 0.0;
        if (d && fabs(det) > 1e-300) {
            pre[i][0] = d[3] / det;
            pre[i][1] = -d[1] / det;
            pre[i][2] = -d[2] / det;
            pre[i][3] = d[0] / det;
        } else {
            pre[i][0] = pre[i][3] = 1.0;
            pre[i][1] = pre[i][2] = 0.0;
        }
    }
    bsys_mul(s, x, ap);
    double bn = 0.0, rz = 0.0;
    for (uint32_t i = 0; i < n; i++)
        for (int k = 0; k < 2; k++) {
            r[i][k] = rhs[i][k] - ap[i][k];
            bn += rhs[i][k] * rhs[i][k];
        }
    if (pc) chol_solve(pc, (const double(*)[2])r, z);
    for (uint32_t i = 0; i < n; i++) {
        if (!pc) {
            z[i][0] = pre[i][0] * r[i][0] + pre[i][1] * r[i][1];
            z[i][1] = pre[i][2] * r[i][0] + pre[i][3] * r[i][1];
        }
        p[i][0] = z[i][0];
        p[i][1] = z[i][1];
        rz += r[i][0] * z[i][0] + r[i][1] * z[i][1];
    }
    double stop = tol * tol * (bn > 1e-300 ? bn : 1.0);
    int it = 0;
    for (; it < max_iter; it++) {
        double rr = 0.0;
        for (uint32_t i = 0; i < n; i++) rr += r[i][0] * r[i][0] + r[i][1] * r[i][1];
        if (rr <= stop) break;
        bsys_mul(s, (const double(*)[2])p, ap);
        double pap = 0.0;
        for (uint32_t i = 0; i < n; i++) pap += p[i][0] * ap[i][0] + p[i][1] * ap[i][1];
        if (fabs(pap) < 1e-300) break;
        double alpha = rz / pap, rz_new = 0.0;
        for (uint32_t i = 0; i < n; i++)
            for (int k = 0; k < 2; k++) {
                x[i][k] += alpha * p[i][k];
                r[i][k] -= alpha * ap[i][k];
            }
        if (pc) chol_solve(pc, (const double(*)[2])r, z);
        for (uint32_t i = 0; i < n; i++) {
            if (!pc) {
                z[i][0] = pre[i][0] * r[i][0] + pre[i][1] * r[i][1];
                z[i][1] = pre[i][2] * r[i][0] + pre[i][3] * r[i][1];
            }
            rz_new += r[i][0] * z[i][0] + r[i][1] * z[i][1];
        }
        double beta = rz_new / (rz > 1e-300 ? rz : 1e-300);
        rz = rz_new;
        for (uint32_t i = 0; i < n; i++)
            for (int k = 0; k < 2; k++) p[i][k] = z[i][k] + beta * p[i][k];
    }
    free(r);
    free(z);
    free(p);
    free(ap);
    free(pre);
    return it;
}

static int bsys_solve(const BlockSys* s, const double (*rhs)[2], double (*x)[2], int max_iter, double tol) {
    return bsys_solve_pc(s, rhs, x, max_iter, tol, NULL);
}

// ---------------------------------------------------------------------------------------------------------------------
// Sparse Cholesky, supernodal and multifrontal, with a geometric nested dissection ordering: charts are surfaces, so
// splitting the vertices at the median of their longest axis and ordering each separator last keeps the factor's fill
// near n log n. Columns with the same structure are factored together as one dense front (a supernode: the separators
// become dense blocks), so most of the work runs in dense loops over contiguous memory. Factor once, then every solve
// is two triangular sweeps (ARAP's iterations reuse it). LSCM's 2x2 blocks [[a, c], [-c, a]] are the complex number
// a - ic: its system is Hermitian with one complex unknown u + iv per vertex, half the work of the real 2n system.
// ---------------------------------------------------------------------------------------------------------------------

typedef enum CholMode { CHOL_SCALAR = 1, CHOL_COMPLEX = 3 } CholMode;

typedef struct Chol {
    int n;          // unknowns
    int mode;       // CholMode. SCALAR: blocks a * I, the same system solved for u and for v (ARAP)
    int* perm;      // new -> old unknown
    int nsn;        // supernodes, in order: each a range of columns
    int* sn_first;  // nsn + 1
    int* sn_rstart; // nsn + 1: its rows below its columns, in sn_rows
    int* sn_rows;
    size_t* sn_lx;  // nsn + 1: its block in Lx, (columns + rows) x columns, column-major ((re, im) pairs: COMPLEX)
    double* Lx;
    double* tmp;    // 2 n
} Chol;

static void chol_free(Chol* c) {
    free(c->perm);
    free(c->sn_first);
    free(c->sn_rstart);
    free(c->sn_rows);
    free(c->sn_lx);
    free(c->Lx);
    free(c->tmp);
    memset(c, 0, sizeof *c);
}

typedef struct KeyIdx {
    float k;
    uint32_t v;
} KeyIdx;

static int cmp_keyidx(const void* a, const void* b) {
    const KeyIdx* x = a;
    const KeyIdx* y = b;
    if (x->k != y->k) return x->k < y->k ? -1 : 1;
    return x->v < y->v ? -1 : (x->v > y->v ? 1 : 0);
}

// Sorts idx[0..n-1] by coordinate `axis` of pos[idx] (ties by index; no globals, so threads may sort at once). Left as
// it is without memory.
static void sort_by_axis(uint32_t* idx, uint32_t n, const vec3* pos, int axis) {
    KeyIdx* t = malloc(sizeof *t * (n ? n : 1));
    if (!t) return;
    for (uint32_t i = 0; i < n; i++) t[i] = (KeyIdx){ v3_get(pos[idx[i]], axis), idx[i] };
    qsort(t, n, sizeof *t, cmp_keyidx);
    for (uint32_t i = 0; i < n; i++) idx[i] = t[i].v;
    free(t);
}

static bool keyidx_less(KeyIdx a, KeyIdx b) { return a.k < b.k || (a.k == b.k && a.v < b.v); }

// Reorders idx[0..n-1] so that its `half` first are the lowest along `axis` (ties by index), in linear time
// (quickselect: nested dissection only needs the median split). Left as it is without memory.
static void split_by_axis(uint32_t* idx, uint32_t n, const vec3* pos, int axis, uint32_t half) {
    KeyIdx* t = malloc(sizeof *t * (n ? n : 1));
    if (!t) return;
    for (uint32_t i = 0; i < n; i++) t[i] = (KeyIdx){ v3_get(pos[idx[i]], axis), idx[i] };
    long long lo = 0, hi = (long long)n - 1;
    while (lo < hi) {
        KeyIdx a = t[lo], b = t[(lo + hi) / 2], c = t[hi], p; // pivot: median of three
        if (keyidx_less(a, b)) p = keyidx_less(b, c) ? b : (keyidx_less(a, c) ? c : a);
        else p = keyidx_less(a, c) ? a : (keyidx_less(b, c) ? c : b);
        long long i = lo, j = hi;
        while (i <= j) {
            while (keyidx_less(t[i], p)) i++;
            while (keyidx_less(p, t[j])) j--;
            if (i <= j) {
                KeyIdx x = t[i];
                t[i++] = t[j];
                t[j--] = x;
            }
        }
        if ((long long)half <= j) hi = j;
        else if ((long long)half >= i) lo = i;
        else break;
    }
    for (uint32_t i = 0; i < n; i++) idx[i] = t[i].v;
    free(t);
}

// Appends the vertices of set (in place, reordered) to out in nested dissection order.
static void nd_order(const BlockSys* s, const vec3* pos, uint32_t* set, uint32_t n, uint32_t* mark, uint32_t* stamp,
                     uint32_t* out, uint32_t* out_n, uint32_t* tmp) {
    if (n <= 48) {
        memcpy(out + *out_n, set, sizeof *set * n);
        *out_n += n;
        return;
    }
    vec3 lo = pos[set[0]], hi = pos[set[0]];
    for (uint32_t i = 1; i < n; i++) {
        lo = v3_min(lo, pos[set[i]]);
        hi = v3_max(hi, pos[set[i]]);
    }
    vec3 ext = v3_sub(hi, lo);
    uint32_t half = n / 2;
    split_by_axis(set, n, pos, ext.x >= ext.y && ext.x >= ext.z ? 0 : (ext.y >= ext.z ? 1 : 2), half);
    uint32_t st = ++*stamp;
    for (uint32_t i = half; i < n; i++) mark[set[i]] = st; // the upper half
    // Separator: lower-half vertices with a neighbor in the upper half. Lower half without it goes first.
    uint32_t na = 0, ns = 0;
    for (uint32_t i = 0; i < half; i++) {
        uint32_t v = set[i];
        bool sep = false;
        for (uint32_t k = s->rs[v]; k < s->rs[v + 1] && !sep; k++) sep = mark[s->col[k]] == st && s->col[k] != v;
        if (sep) tmp[ns++] = v;
        else set[na++] = v;
    }
    uint32_t* sep = malloc(sizeof *sep * (ns ? ns : 1));
    if (!sep) { // no memory: plain order
        memcpy(out + *out_n, set, sizeof *set * na);
        *out_n += na;
        memcpy(out + *out_n, tmp, sizeof *tmp * ns);
        *out_n += ns;
        memcpy(out + *out_n, set + half, sizeof *set * (n - half));
        *out_n += n - half;
        return;
    }
    memcpy(sep, tmp, sizeof *sep * ns);
    nd_order(s, pos, set, na, mark, stamp, out, out_n, tmp);
    nd_order(s, pos, set + half, n - half, mark, stamp, out, out_n, tmp);
    memcpy(out + *out_n, sep, sizeof *sep * ns);
    *out_n += ns;
    free(sep);
}

#define CS_FLIP(i) (-(i) - 2)
#define CS_MARKED(w, j) ((w)[j] < 0)
#define CS_MARK(w, j) ((w)[j] = CS_FLIP((w)[j]))

// Nonzero pattern of row k of L (CSparse's cs_ereach): s[top..n-1]. Upper part of column k of C only.
static int chol_ereach(const int* Cp, const int* Ci, int k, const int* parent, int* s, int* w, int n) {
    int top = n;
    CS_MARK(w, k);
    for (int p = Cp[k]; p < Cp[k + 1]; p++) {
        int i = Ci[p];
        if (i > k) continue;
        int len = 0;
        for (; !CS_MARKED(w, i); i = parent[i]) {
            s[len++] = i;
            CS_MARK(w, i);
        }
        while (len > 0) s[--top] = s[--len];
    }
    for (int p = top; p < n; p++) CS_MARK(w, s[p]);
    CS_MARK(w, k);
    return top;
}

// Upper triangle pattern of C = P A P' by columns (iperm: old -> new). Cp has n + 1 entries.
static bool chol_upper_pattern(const BlockSys* s, const int* iperm, int** Cp_out, int** Ci_out) {
    int n = (int)s->n;
    int* Cp = calloc((size_t)n + 1, sizeof *Cp);
    if (!Cp) return false;
    for (uint32_t r = 0; r < s->n; r++)
        for (uint32_t k = s->rs[r]; k < s->rs[r + 1]; k++) {
            int I = iperm[r], J = iperm[s->col[k]];
            if (I <= J) Cp[J + 1]++;
        }
    for (int j = 0; j < n; j++) Cp[j + 1] += Cp[j];
    int* Ci = malloc(sizeof *Ci * (size_t)(Cp[n] ? Cp[n] : 1));
    int* fill = malloc(sizeof *fill * (size_t)(n ? n : 1));
    if (!Ci || !fill) {
        free(Cp);
        free(Ci);
        free(fill);
        return false;
    }
    memcpy(fill, Cp, sizeof *fill * (size_t)n);
    for (uint32_t r = 0; r < s->n; r++)
        for (uint32_t k = s->rs[r]; k < s->rs[r + 1]; k++) {
            int I = iperm[r], J = iperm[s->col[k]];
            if (I <= J) Ci[fill[J]++] = I;
        }
    free(fill);
    *Cp_out = Cp;
    *Ci_out = Ci;
    return true;
}

// Elimination tree of the upper pattern (CSparse's cs_etree); ancestor is scratch.
static void chol_etree(const int* Cp, const int* Ci, int n, int* parent, int* ancestor) {
    for (int k = 0; k < n; k++) {
        parent[k] = ancestor[k] = -1;
        for (int p = Cp[k]; p < Cp[k + 1]; p++) {
            int inext;
            for (int i = Ci[p]; i != -1 && i < k; i = inext) {
                inext = ancestor[i];
                ancestor[i] = k;
                if (inext == -1) parent[i] = k;
            }
        }
    }
}

// Postorder of a forest (CSparse's cs_post): post[k] = the node at position k. head, next, stack: scratch of n.
static void chol_postorder(const int* parent, int n, int* post, int* head, int* next, int* stack) {
    for (int j = 0; j < n; j++) head[j] = -1;
    for (int j = n - 1; j >= 0; j--)
        if (parent[j] != -1) {
            next[j] = head[parent[j]];
            head[parent[j]] = j;
        }
    int k = 0;
    for (int j = 0; j < n; j++) {
        if (parent[j] != -1) continue;
        int top = 0;
        stack[0] = j;
        while (top >= 0) {
            int p = stack[top], i = head[p];
            if (i == -1) {
                top--;
                post[k++] = p;
            } else {
                head[p] = next[i];
                stack[++top] = i;
            }
        }
    }
}

// Dense front kernels. A front is an n x n matrix, column-major, of which the lower triangle is used; a complex front
// keeps its real parts in a first n x n plane and its imaginary parts in a second one (so the loops run over
// contiguous doubles). front_factor gives its first k columns their Cholesky factor (L11 and L21 in place) and its
// trailing part the Schur complement A22 - L21 L21^H, in panels of FRONT_NB columns; the columns after a panel take
// its update four columns by four panel columns at a time (each loaded value is used four times). False when it is
// not positive definite.
#define FRONT_NB 32
#ifdef _MSC_VER
#define TL_RESTRICT __restrict
#else
#define TL_RESTRICT restrict
#endif

// Columns q0 <= q < q1 (rows i >= q) -= panel columns p0 <= p < p1 times conj(their rows q).
static void front_update(double* F, int n, int p0, int p1, int q0, int q1, bool cplx) {
    size_t nn = (size_t)n * n;
    for (int q = q0; q < q1; q += 4) {
        int nq = q1 - q < 4 ? q1 - q : 4;
        for (int p = p0; p < p1; p += 4) {
            int np = p1 - p < 4 ? p1 - p : 4;
            double lr[4][4] = { { 0 } }, li[4][4] = { { 0 } }; // [panel column][trailing column]
            const double* ar[4];
            const double* ai[4];
            for (int t = 0; t < 4; t++) {
                int pt = p + (t < np ? t : 0);
                ar[t] = F + (size_t)pt * n;
                ai[t] = cplx ? ar[t] + nn : ar[t];
                for (int j = 0; j < nq && t < np; j++) {
                    lr[t][j] = ar[t][q + j];
                    li[t][j] = cplx ? ai[t][q + j] : 0.0;
                }
            }
            // The triangle at the top of the trailing columns, one by one
            for (int j = 0; j < nq; j++) {
                double* cr = F + (size_t)(q + j) * n;
                double* ci = cplx ? cr + nn : cr;
                for (int i = q + j; i < q + nq && i < n; i++)
                    for (int t = 0; t < np; t++) {
                        cr[i] -= ar[t][i] * lr[t][j] + (cplx ? ai[t][i] * li[t][j] : 0.0);
                        if (cplx) ci[i] -= ai[t][i] * lr[t][j] - ar[t][i] * li[t][j];
                    }
            }
            // The rows below it: four columns by four panel columns (unused ones have zero factors)
            int i0 = q + nq;
            if (nq < 4) { // fewer columns: one at a time
                for (int j = 0; j < nq; j++) {
                    double* TL_RESTRICT cr = F + (size_t)(q + j) * n;
                    double* TL_RESTRICT ci = cplx ? cr + nn : cr;
                    double l0 = lr[0][j], l1 = lr[1][j], l2 = lr[2][j], l3 = lr[3][j];
                    double m0 = li[0][j], m1 = li[1][j], m2 = li[2][j], m3 = li[3][j];
                    const double *a0 = ar[0], *a1 = ar[1], *a2 = ar[2], *a3 = ar[3];
                    const double *b0 = ai[0], *b1 = ai[1], *b2 = ai[2], *b3 = ai[3];
                    if (cplx)
                        for (int i = i0; i < n; i++) {
                            cr[i] -= a0[i] * l0 + a1[i] * l1 + a2[i] * l2 + a3[i] * l3 + b0[i] * m0 + b1[i] * m1 +
                                     b2[i] * m2 + b3[i] * m3;
                            ci[i] -= b0[i] * l0 + b1[i] * l1 + b2[i] * l2 + b3[i] * l3 - a0[i] * m0 - a1[i] * m1 -
                                     a2[i] * m2 - a3[i] * m3;
                        }
                    else
                        for (int i = i0; i < n; i++) cr[i] -= a0[i] * l0 + a1[i] * l1 + a2[i] * l2 + a3[i] * l3;
                }
                continue;
            }
            double* TL_RESTRICT c0 = F + (size_t)q * n;
            double* TL_RESTRICT c1 = c0 + n;
            double* TL_RESTRICT c2 = c1 + n;
            double* TL_RESTRICT c3 = c2 + n;
            const double *TL_RESTRICT a0 = ar[0], *TL_RESTRICT a1 = ar[1], *TL_RESTRICT a2 = ar[2],
                         *TL_RESTRICT a3 = ar[3];
            if (!cplx) {
                for (int i = i0; i < n; i++) {
                    double x0 = a0[i], x1 = a1[i], x2 = a2[i], x3 = a3[i];
                    c0[i] -= x0 * lr[0][0] + x1 * lr[1][0] + x2 * lr[2][0] + x3 * lr[3][0];
                    c1[i] -= x0 * lr[0][1] + x1 * lr[1][1] + x2 * lr[2][1] + x3 * lr[3][1];
                    c2[i] -= x0 * lr[0][2] + x1 * lr[1][2] + x2 * lr[2][2] + x3 * lr[3][2];
                    c3[i] -= x0 * lr[0][3] + x1 * lr[1][3] + x2 * lr[2][3] + x3 * lr[3][3];
                }
                continue;
            }
            const double *TL_RESTRICT b0 = ai[0], *TL_RESTRICT b1 = ai[1], *TL_RESTRICT b2 = ai[2],
                         *TL_RESTRICT b3 = ai[3];
            double* TL_RESTRICT d0 = c0 + nn;
            double* TL_RESTRICT d1 = c1 + nn;
            double* TL_RESTRICT d2 = c2 + nn;
            double* TL_RESTRICT d3 = c3 + nn;
            for (int i = i0; i < n; i++) { // (x + iy) * (l - im): re = x l + y m, im = y l - x m
                double x0 = a0[i], x1 = a1[i], x2 = a2[i], x3 = a3[i];
                double y0 = b0[i], y1 = b1[i], y2 = b2[i], y3 = b3[i];
                c0[i] -= x0 * lr[0][0] + x1 * lr[1][0] + x2 * lr[2][0] + x3 * lr[3][0] + y0 * li[0][0] + y1 * li[1][0] +
                         y2 * li[2][0] + y3 * li[3][0];
                d0[i] -= y0 * lr[0][0] + y1 * lr[1][0] + y2 * lr[2][0] + y3 * lr[3][0] - x0 * li[0][0] - x1 * li[1][0] -
                         x2 * li[2][0] - x3 * li[3][0];
                c1[i] -= x0 * lr[0][1] + x1 * lr[1][1] + x2 * lr[2][1] + x3 * lr[3][1] + y0 * li[0][1] + y1 * li[1][1] +
                         y2 * li[2][1] + y3 * li[3][1];
                d1[i] -= y0 * lr[0][1] + y1 * lr[1][1] + y2 * lr[2][1] + y3 * lr[3][1] - x0 * li[0][1] - x1 * li[1][1] -
                         x2 * li[2][1] - x3 * li[3][1];
                c2[i] -= x0 * lr[0][2] + x1 * lr[1][2] + x2 * lr[2][2] + x3 * lr[3][2] + y0 * li[0][2] + y1 * li[1][2] +
                         y2 * li[2][2] + y3 * li[3][2];
                d2[i] -= y0 * lr[0][2] + y1 * lr[1][2] + y2 * lr[2][2] + y3 * lr[3][2] - x0 * li[0][2] - x1 * li[1][2] -
                         x2 * li[2][2] - x3 * li[3][2];
                c3[i] -= x0 * lr[0][3] + x1 * lr[1][3] + x2 * lr[2][3] + x3 * lr[3][3] + y0 * li[0][3] + y1 * li[1][3] +
                         y2 * li[2][3] + y3 * li[3][3];
                d3[i] -= y0 * lr[0][3] + y1 * lr[1][3] + y2 * lr[2][3] + y3 * lr[3][3] - x0 * li[0][3] - x1 * li[1][3] -
                         x2 * li[2][3] - x3 * li[3][3];
            }
        }
    }
}

static bool front_factor(double* F, int n, int k, bool cplx) {
    size_t nn = (size_t)n * n;
    for (int p0 = 0; p0 < k; p0 += FRONT_NB) {
        int p1 = p0 + FRONT_NB < k ? p0 + FRONT_NB : k;
        for (int p = p0; p < p1; p++) { // the panel itself, column by column
            double* cr = F + (size_t)p * n;
            double* ci = cplx ? cr + nn : cr;
            double d = cr[p];
            if (!(d > 1e-300)) return false;
            d = sqrt(d);
            double inv = 1.0 / d;
            cr[p] = d;
            if (cplx) ci[p] = 0.0;
            for (int i = p + 1; i < n; i++) cr[i] *= inv;
            if (cplx)
                for (int i = p + 1; i < n; i++) ci[i] *= inv;
            if (p + 1 < p1) front_update(F, n, p, p + 1, p + 1, p1, cplx);
        }
        if (p1 < n) front_update(F, n, p0, p1, p1, n, cplx); // the columns after it
    }
    return true;
}

static int cmp_int(const void* a, const void* b) {
    int x = *(const int*)a, y = *(const int*)b;
    return x < y ? -1 : (x > y ? 1 : 0);
}
// The numeric factorization, shared by the threads: each takes whole subtrees of supernodes (independent until they
// reach a common ancestor); the supernodes above them run afterwards on one thread.
typedef struct CholNum {
    Chol* ch;
    const int *Lp, *Li;    // the lower triangle of C, by columns
    const double* Lv;      // its values ((re, im) pairs: COMPLEX)
    const int *child_start, *sn_child;
    double** root_update;  // per supernode: the update of a subtree's root, left for its parent (else NULL)
    const int* sub_lo;     // the subtrees: supernodes sub_lo[i]..sub_hi[i], by decreasing work
    const int* sub_hi;
    int nsub;
    volatile int32_t next; // next subtree to take
    volatile int32_t fail;
} CholNum;

typedef struct CholWork {  // one thread's workspace
    CholNum* N;
    double *front, *stack;
    size_t front_cap, stack_cap, stack_top;
    size_t* stack_off;     // where each pending update starts (nsn)
    int nstack;
    int* relpos;           // per column: its place in the current front (n)
} CholWork;

// Factors supernodes lo..hi (in order): each front gets its entries of C and its children's updates (a subtree root's
// from root_update, the others popped from this workspace's stack: in postorder they are on top), is factored, keeps
// its columns and pushes its own update (with to_root, hi's goes to root_update instead). False when not positive
// definite or without memory.
static bool chol_numeric(CholWork* W, int lo, int hi, bool to_root) {
    CholNum* N = W->N;
    Chol* ch = N->ch;
    bool cplx = ch->mode == CHOL_COMPLEX;
    int w = cplx ? 2 : 1;
    for (int i = lo; i <= hi; i++) {
        int f = ch->sn_first[i], l = ch->sn_first[i + 1] - 1, k = l - f + 1;
        const int* rows = ch->sn_rows + ch->sn_rstart[i];
        int r = ch->sn_rstart[i + 1] - ch->sn_rstart[i], F = k + r;
        size_t fsz = (size_t)F * F * w, FF = (size_t)F * F;
        if (fsz > W->front_cap) {
            free(W->front);
            W->front_cap = fsz;
            W->front = malloc(sizeof *W->front * fsz);
            if (!W->front) {
                W->front_cap = 0;
                return false;
            }
        }
        double* front = W->front;
        memset(front, 0, sizeof *front * fsz);
        for (int c = 0; c < k; c++) W->relpos[f + c] = c;
        for (int t = 0; t < r; t++) W->relpos[rows[t]] = k + t;
        for (int j = f; j <= l; j++)
            for (int p = N->Lp[j]; p < N->Lp[j + 1]; p++) { // (complex: the real plane, then the imaginary one)
                size_t at = (size_t)W->relpos[j] * F + W->relpos[N->Li[p]];
                front[at] += N->Lv[(size_t)p * w];
                if (cplx) front[FF + at] += N->Lv[(size_t)p * w + 1];
            }
        for (int x = N->child_start[i + 1] - 1; x >= N->child_start[i]; x--) { // last child first
            int c = N->sn_child[x], rc = ch->sn_rstart[c + 1] - ch->sn_rstart[c];
            if (!rc) continue;
            const double* U;
            if (N->root_update[c]) {
                U = N->root_update[c];
            } else {
                W->nstack--;
                W->stack_top = W->stack_off[W->nstack];
                U = W->stack + W->stack_top;
            }
            const int* crow = ch->sn_rows + ch->sn_rstart[c];
            for (int plane = 0; plane < w; plane++)
                for (int b = 0; b < rc; b++) {
                    double* col = front + plane * FF + (size_t)W->relpos[crow[b]] * F;
                    const double* ucol = U + (size_t)plane * rc * rc + (size_t)b * rc;
                    for (int a = b; a < rc; a++) col[W->relpos[crow[a]]] += ucol[a];
                }
            if (N->root_update[c]) {
                free(N->root_update[c]);
                N->root_update[c] = NULL;
            }
        }
        if (!front_factor(front, F, k, cplx)) return false;
        for (int plane = 0; plane < w; plane++) // its columns: F x k per plane
            memcpy(ch->Lx + ch->sn_lx[i] + (size_t)plane * F * k, front + plane * FF, sizeof *front * (size_t)F * k);
        if (!r) continue;
        size_t usz = (size_t)r * r * w;
        double* dst;
        if (to_root && i == hi) {
            dst = malloc(sizeof *dst * usz);
            if (!dst) return false;
            N->root_update[i] = dst;
        } else {
            if (W->stack_top + usz > W->stack_cap) {
                size_t cap = W->stack_cap ? W->stack_cap : 1 << 16;
                while (cap < W->stack_top + usz) cap *= 2;
                double* ns = realloc(W->stack, sizeof *ns * cap);
                if (!ns) return false;
                W->stack = ns;
                W->stack_cap = cap;
            }
            dst = W->stack + W->stack_top;
            W->stack_off[W->nstack++] = W->stack_top;
            W->stack_top += usz;
        }
        for (int plane = 0; plane < w; plane++)
            for (int b = 0; b < r; b++)
                memcpy(dst + (size_t)plane * r * r + (size_t)b * r, front + plane * FF + (size_t)(k + b) * F + k,
                       sizeof *front * (size_t)r);
    }
    return true;
}

static int chol_worker(void* arg) {
    CholWork* W = arg;
    CholNum* N = W->N;
    for (;;) {
        int s = tl_atomic_add(&N->next, 1) - 1;
        if (s >= N->nsub || tl_atomic_load(&N->fail)) break;
        if (!chol_numeric(W, N->sub_lo[s], N->sub_hi[s], true)) tl_atomic_store(&N->fail, 1);
    }
    return 0;
}

static void chol_work_free(CholWork* W) {
    free(W->front);
    free(W->stack);
    free(W->stack_off);
    free(W->relpos);
}


// Factors the (pinned) system. nd_cache (optional) keeps the nested dissection order between factorizations of the
// same pattern; up to `threads` threads factor independent subtrees. False when it is not positive definite, too big
// or without memory: the caller falls back to conjugate gradients.
static bool chol_factor(const BlockSys* s, const vec3* pos, int mode, Chol* ch, uint32_t** nd_cache, int threads) {
    memset(ch, 0, sizeof *ch);
    int n = (int)s->n;
    bool cplx = mode == CHOL_COMPLEX;
    int w = cplx ? 2 : 1;
    ch->n = n;
    ch->mode = mode;
    size_t nn = (size_t)(n ? n : 1);
    uint32_t* set = malloc(sizeof *set * nn);
    uint32_t* order = malloc(sizeof *order * nn);
    uint32_t* mark = calloc(nn, sizeof *mark);
    uint32_t* utmp = malloc(sizeof *utmp * nn);
    int* iperm = malloc(sizeof *iperm * nn);
    int* parent = malloc(sizeof *parent * nn);
    int* post = malloc(sizeof *post * nn);
    int* t1 = malloc(sizeof *t1 * nn);
    int* t2 = malloc(sizeof *t2 * nn);
    int* t3 = malloc(sizeof *t3 * nn);
    int* cc = calloc(nn, sizeof *cc);
    int *Cp = NULL, *Ci = NULL, *Lp = NULL, *Li = NULL, *sn_of = NULL, *sn_child = NULL, *child_start = NULL;
    double* Lv = NULL;
    double** root_update = NULL;
    double* subwork = NULL;
    int *sub_lo = NULL, *sub_hi = NULL;
    uint8_t* top = NULL;
    bool ok = false;
    ch->perm = malloc(sizeof *ch->perm * nn);
    if (!set || !order || !mark || !utmp || !iperm || !parent || !post || !t1 || !t2 || !t3 || !cc || !ch->perm) goto out;
    // 1. Nested dissection, then a postorder of its elimination tree (the same fill, and supernodes are contiguous).
    if (nd_cache && *nd_cache) { // the chart was ordered before (LSCM, then ARAP: the same pattern)
        memcpy(order, *nd_cache, sizeof *order * nn);
    } else {
        for (uint32_t v = 0; v < s->n; v++) set[v] = v;
        uint32_t on = 0, stamp = 0;
        nd_order(s, pos, set, s->n, mark, &stamp, order, &on, utmp);
        if (nd_cache && (*nd_cache = malloc(sizeof **nd_cache * nn)) != NULL) memcpy(*nd_cache, order, sizeof *order * nn);
    }
    for (int i = 0; i < n; i++) iperm[order[i]] = i;
    if (!chol_upper_pattern(s, iperm, &Cp, &Ci)) goto out;
    chol_etree(Cp, Ci, n, parent, t1);
    chol_postorder(parent, n, post, t1, t2, t3);
    for (int k = 0; k < n; k++) {
        ch->perm[k] = (int)order[post[k]];
        iperm[ch->perm[k]] = k;
    }
    free(Cp);
    free(Ci);
    Cp = Ci = NULL;
    if (!chol_upper_pattern(s, iperm, &Cp, &Ci)) goto out;
    chol_etree(Cp, Ci, n, parent, t1);
    // 2. Column counts of L (the row patterns, one symbolic pass) and the supernodes: a column joins the previous one's
    // when it is its only child and has the same structure below; then small neighbors are merged while they add few
    // zeros (relaxed supernodes: fewer, bigger fronts).
    for (int k = 0; k < n; k++) t1[k] = 0; // marks for chol_ereach
    for (int k = 0; k < n; k++) {
        int top = chol_ereach(Cp, Ci, k, parent, t2, t1, n);
        for (int p = top; p < n; p++) cc[t2[p]]++;
        cc[k]++;
    }
    for (int k = 0; k < n; k++) t3[k] = 0; // children per column
    for (int k = 0; k < n; k++)
        if (parent[k] >= 0) t3[parent[k]]++;
    ch->sn_first = malloc(sizeof *ch->sn_first * (nn + 1));
    sn_of = malloc(sizeof *sn_of * nn);
    if (!ch->sn_first || !sn_of) goto out;
    int nsn = 0;
    for (int j = 0; j < n; j++) {
        bool join = j > 0 && parent[j - 1] == j && t3[j] == 1 && cc[j - 1] == cc[j] + 1;
        if (!join) ch->sn_first[nsn++] = j;
    }
    ch->sn_first[nsn] = n;
    {
        // Relaxed: a supernode merges into the next one when that one holds its parent column (it is the last child),
        // as long as the merged block adds few zeros. t1 = new first columns.
        int out_n = 0;
        int cur_f = 0, cur_l = -1;
        double cur_stored = 0.0;
        for (int i = 0; i < nsn; i++) {
            int f = ch->sn_first[i], l = ch->sn_first[i + 1] - 1, k = l - f + 1, r = cc[f] - k;
            double stored = (double)(k + r) * k;
            if (cur_l >= 0 && parent[cur_l] == f) {
                int nk = l - cur_f + 1;
                double after = (double)(nk + r) * nk, zeros = (after - cur_stored - stored) / after;
                if (nk <= 4 || (nk <= 16 && zeros <= 0.5) || (nk <= 48 && zeros <= 0.1)) {
                    cur_l = l;
                    cur_stored = after;
                    continue;
                }
            }
            if (cur_l >= 0) t1[out_n++] = cur_f;
            cur_f = f;
            cur_l = l;
            cur_stored = stored;
        }
        if (cur_l >= 0) t1[out_n++] = cur_f;
        nsn = out_n;
        memcpy(ch->sn_first, t1, sizeof *t1 * (size_t)nsn);
        ch->sn_first[nsn] = n;
    }
    ch->nsn = nsn;
    for (int i = 0; i < nsn; i++)
        for (int j = ch->sn_first[i]; j < ch->sn_first[i + 1]; j++) sn_of[j] = i;
    // 3. Lower triangle of C with its values, by columns.
    Lp = calloc(nn + 1, sizeof *Lp);
    if (!Lp) goto out;
    for (uint32_t r = 0; r < s->n; r++)
        for (uint32_t k = s->rs[r]; k < s->rs[r + 1]; k++) {
            int I = iperm[r], J = iperm[s->col[k]];
            const double* b = s->b[k];
            if (I >= J && (I == J || b[0] != 0.0 || (cplx && b[1] != 0.0))) Lp[J + 1]++;
        }
    for (int j = 0; j < n; j++) Lp[j + 1] += Lp[j];
    Li = malloc(sizeof *Li * (size_t)(Lp[n] ? Lp[n] : 1));
    Lv = malloc(sizeof *Lv * (size_t)(Lp[n] ? Lp[n] : 1) * w);
    if (!Li || !Lv) goto out;
    memcpy(t1, Lp, sizeof *t1 * nn);
    for (uint32_t r = 0; r < s->n; r++)
        for (uint32_t k = s->rs[r]; k < s->rs[r + 1]; k++) {
            int I = iperm[r], J = iperm[s->col[k]];
            const double* b = s->b[k];
            if (!(I >= J && (I == J || b[0] != 0.0 || (cplx && b[1] != 0.0)))) continue;
            int p = t1[J]++;
            Li[p] = I;
            Lv[(size_t)p * w] = b[0];
            if (cplx) Lv[(size_t)p * w + 1] = -b[1]; // block (r, col) is the complex number a - ic
        }
    // 4. Rows of each supernode below its columns: its own entries there and its children's rows (bottom up).
    child_start = calloc((size_t)nsn + 1, sizeof *child_start);
    sn_child = malloc(sizeof *sn_child * (size_t)(nsn ? nsn : 1));
    ch->sn_rstart = malloc(sizeof *ch->sn_rstart * ((size_t)nsn + 1));
    ch->sn_lx = malloc(sizeof *ch->sn_lx * ((size_t)nsn + 1));
    if (!child_start || !sn_child || !ch->sn_rstart || !ch->sn_lx) goto out;
    for (int i = 0; i < nsn; i++) {
        int l = ch->sn_first[i + 1] - 1;
        if (parent[l] >= 0) child_start[sn_of[parent[l]] + 1]++;
    }
    for (int i = 0; i < nsn; i++) child_start[i + 1] += child_start[i];
    memcpy(t1, child_start, sizeof *t1 * (size_t)nsn);
    for (int i = 0; i < nsn; i++) { // children in increasing order (as the postorder pushes them)
        int l = ch->sn_first[i + 1] - 1;
        if (parent[l] >= 0) sn_child[t1[sn_of[parent[l]]]++] = i;
    }
    size_t rcap = nn * 4 + 16, rn = 0, lx = 0;
    ch->sn_rows = malloc(sizeof *ch->sn_rows * rcap);
    if (!ch->sn_rows) goto out;
    for (int k = 0; k < n; k++) t2[k] = -1; // marks: the supernode that took the row
    for (int i = 0; i < nsn; i++) {
        int f = ch->sn_first[i], l = ch->sn_first[i + 1] - 1;
        size_t start = rn;
        ch->sn_rstart[i] = (int)rn;
        for (int pass = 0; pass < 2; pass++) {
            int lo = pass ? child_start[i] : f, hi = pass ? child_start[i + 1] : l + 1;
            for (int x = lo; x < hi; x++) {
                const int *rows, *end;
                if (pass) {
                    int c = sn_child[x];
                    rows = ch->sn_rows + ch->sn_rstart[c];
                    end = ch->sn_rows + ch->sn_rstart[c + 1];
                } else {
                    rows = Li + Lp[x];
                    end = Li + Lp[x + 1];
                }
                for (; rows < end; rows++) {
                    int r = *rows;
                    if (r <= l || t2[r] == i) continue;
                    t2[r] = i;
                    if (rn + 1 > rcap) {
                        rcap *= 2;
                        int* nr = realloc(ch->sn_rows, sizeof *nr * rcap);
                        if (!nr) goto out;
                        ch->sn_rows = nr;
                    }
                    ch->sn_rows[rn++] = r;
                }
            }
        }
        qsort(ch->sn_rows + start, rn - start, sizeof *ch->sn_rows, cmp_int);
        ch->sn_rstart[i + 1] = (int)rn;
        int k = l - f + 1, F = k + (int)(rn - start);
        ch->sn_lx[i] = lx;
        lx += (size_t)F * k * w;
        if (lx > 100000000u) goto out; // ~800 MB of factor: conjugate gradients instead
    }
    ch->sn_lx[nsn] = lx;
    // 5. Numeric: independent subtrees on threads (the heaviest one is split at its root while it holds more than its
    // share of the work), then the supernodes above them on this thread. The arithmetic is the same either way.
    ch->Lx = malloc(sizeof *ch->Lx * (lx ? lx : 1));
    ch->tmp = calloc(nn * 2, sizeof *ch->tmp);
    root_update = calloc((size_t)(nsn ? nsn : 1), sizeof *root_update);
    subwork = malloc(sizeof *subwork * (size_t)(nsn ? nsn : 1));
    sub_lo = malloc(sizeof *sub_lo * (size_t)(nsn ? nsn : 1));
    sub_hi = malloc(sizeof *sub_hi * (size_t)(nsn ? nsn : 1));
    top = calloc((size_t)(nsn ? nsn : 1), 1);
    if (!ch->Lx || !ch->tmp || !root_update || !subwork || !sub_lo || !sub_hi || !top) goto out;
    int nth = threads < 1 ? 1 : (threads > 16 ? 16 : threads);
    if (n < 20000) nth = 1;
    int nsub = 0;
    if (nth > 1) {
        int* desc = t1; // first supernode of each one's subtree (postorder: a contiguous range)
        for (int i = 0; i < nsn; i++) {
            int k = ch->sn_first[i + 1] - ch->sn_first[i], F = k + ch->sn_rstart[i + 1] - ch->sn_rstart[i];
            subwork[i] = (double)F * F * k;
            desc[i] = i;
        }
        double total = 0.0;
        for (int i = 0; i < nsn; i++) {
            int pc = parent[ch->sn_first[i + 1] - 1];
            if (pc < 0) {
                total += subwork[i];
                sub_hi[nsub++] = i;
                continue;
            }
            int p = sn_of[pc];
            subwork[p] += subwork[i];
            if (desc[i] < desc[p]) desc[p] = desc[i];
        }
        while (nsub < nth * 8) {
            int best = 0;
            for (int j = 1; j < nsub; j++)
                if (subwork[sub_hi[j]] > subwork[sub_hi[best]]) best = j;
            int c = sub_hi[best];
            if (subwork[c] <= total / (2.0 * nth) || child_start[c + 1] == child_start[c]) break;
            top[c] = 1;
            sub_hi[best] = sub_hi[--nsub];
            for (int x = child_start[c]; x < child_start[c + 1]; x++) sub_hi[nsub++] = sn_child[x];
        }
        for (int j = 1; j < nsub; j++) { // heaviest first (insertion sort: few)
            int c = sub_hi[j], y = j;
            while (y > 0 && subwork[sub_hi[y - 1]] < subwork[c]) {
                sub_hi[y] = sub_hi[y - 1];
                y--;
            }
            sub_hi[y] = c;
        }
        for (int j = 0; j < nsub; j++) sub_lo[j] = desc[sub_hi[j]];
    }
    {
        CholNum N = { ch, Lp, Li, Lv, child_start, sn_child, root_update, sub_lo, sub_hi, nsub, 0, 0 };
        CholWork W[16];
        TlThread* th[16];
        memset(W, 0, sizeof W);
        int nw = nsub > 1 ? (nth < nsub ? nth : nsub) : 1;
        bool mem = true;
        for (int t = 0; t < nw; t++) {
            W[t].N = &N;
            W[t].stack_off = malloc(sizeof *W[t].stack_off * (size_t)(nsn ? nsn : 1));
            W[t].relpos = malloc(sizeof *W[t].relpos * nn);
            mem = mem && W[t].stack_off && W[t].relpos;
        }
        bool good = mem;
        if (good && nsub > 1) {
            for (int t = 1; t < nw; t++) th[t] = tl_thread_start(chol_worker, &W[t]);
            chol_worker(&W[0]); // also takes the share of a thread that did not start
            for (int t = 1; t < nw; t++)
                if (th[t]) tl_thread_join(th[t]);
            good = !N.fail;
            for (int i = 0; good && i < nsn; i++)
                if (top[i]) good = chol_numeric(&W[0], i, i, false);
        } else if (good) {
            good = chol_numeric(&W[0], 0, nsn - 1, false);
        }
        for (int t = 0; t < nw; t++) chol_work_free(&W[t]);
        if (!good) goto out;
    }
    ok = true;
out:
    free(set);
    free(order);
    free(mark);
    free(utmp);
    free(iperm);
    free(parent);
    free(post);
    free(t1);
    free(t2);
    free(t3);
    free(cc);
    free(Cp);
    free(Ci);
    free(Lp);
    free(Li);
    free(Lv);
    free(sn_of);
    free(sn_child);
    free(child_start);
    if (root_update)
        for (int i = 0; i < ch->nsn; i++) free(root_update[i]); // (left by a failed factorization)
    free(root_update);
    free(subwork);
    free(sub_lo);
    free(sub_hi);
    free(top);
    if (!ok) chol_free(ch);
    return ok;
}

// x = A^-1 rhs, both components at once (SCALAR: u and v with the same real factor; COMPLEX: u + iv).
static void chol_solve(const Chol* ch, const double (*rhs)[2], double (*x)[2]) {
    int n = ch->n;
    bool cplx = ch->mode == CHOL_COMPLEX;
    double* y = ch->tmp;
    for (int i = 0; i < n; i++) {
        y[2 * i] = rhs[ch->perm[i]][0];
        y[2 * i + 1] = rhs[ch->perm[i]][1];
    }
    for (int s = 0; s < ch->nsn; s++) { // L y = b
        int f = ch->sn_first[s], k = ch->sn_first[s + 1] - f;
        const int* rows = ch->sn_rows + ch->sn_rstart[s];
        int F = k + ch->sn_rstart[s + 1] - ch->sn_rstart[s];
        const double* B = ch->Lx + ch->sn_lx[s];
        for (int c = 0; c < k; c++) {
            const double* col = B + (size_t)c * F;
            const double* coli = col + (size_t)F * k; // imaginary parts (COMPLEX)
            double* yc = y + 2 * (f + c);
            double d = col[c];
            yc[0] /= d;
            yc[1] /= d;
            double y0 = yc[0], y1 = yc[1];
            for (int i = c + 1; i < F; i++) {
                double* yg = y + 2 * (i < k ? f + i : rows[i - k]);
                if (cplx) {
                    double br = col[i], bi = coli[i];
                    yg[0] -= br * y0 - bi * y1;
                    yg[1] -= br * y1 + bi * y0;
                } else {
                    yg[0] -= col[i] * y0;
                    yg[1] -= col[i] * y1;
                }
            }
        }
    }
    for (int s = ch->nsn - 1; s >= 0; s--) { // L^H x = y
        int f = ch->sn_first[s], k = ch->sn_first[s + 1] - f;
        const int* rows = ch->sn_rows + ch->sn_rstart[s];
        int F = k + ch->sn_rstart[s + 1] - ch->sn_rstart[s];
        const double* B = ch->Lx + ch->sn_lx[s];
        for (int c = k - 1; c >= 0; c--) {
            const double* col = B + (size_t)c * F;
            const double* coli = col + (size_t)F * k;
            double s0 = y[2 * (f + c)], s1 = y[2 * (f + c) + 1];
            for (int i = c + 1; i < F; i++) {
                const double* yg = y + 2 * (i < k ? f + i : rows[i - k]);
                if (cplx) {
                    double br = col[i], bi = coli[i];
                    s0 -= br * yg[0] + bi * yg[1];
                    s1 -= br * yg[1] - bi * yg[0];
                } else {
                    s0 -= col[i] * yg[0];
                    s1 -= col[i] * yg[1];
                }
            }
            double d = col[c];
            y[2 * (f + c)] = s0 / d;
            y[2 * (f + c) + 1] = s1 / d;
        }
    }
    for (int i = 0; i < n; i++) {
        x[ch->perm[i]][0] = y[2 * i];
        x[ch->perm[i]][1] = y[2 * i + 1];
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Flattening a chart
// ---------------------------------------------------------------------------------------------------------------------

// Plane of the chart (area-weighted normal) and two axes in it, right-handed with the faces' winding.
static void chart_plane(const Chart* c, vec3* ax, vec3* ay) {
    vec3 n = v3(0, 0, 0);
    double best = -1.0;
    vec3 big = v3(0, 0, 1);
    for (uint32_t t = 0; t < c->nt; t++) {
        vec3 p0 = c->pos[c->tri[t][0]];
        vec3 cr = v3_cross(v3_sub(c->pos[c->tri[t][1]], p0), v3_sub(c->pos[c->tri[t][2]], p0));
        n = v3_add(n, cr);
        if (c->ta[t] > best) {
            best = c->ta[t];
            big = cr;
        }
    }
    if (v3_len(n) < 1e-6f * (float)(c->area3d > 0 ? c->area3d : 1.0)) n = big; // closed-ish: the biggest face
    n = v3_norm(n);
    if (v3_len(n) < 0.5f) n = v3(0, 0, 1);
    vec3 helper = fabsf(n.z) < 0.9f ? v3(0, 0, 1) : v3(1, 0, 0);
    *ax = v3_norm(v3_cross(helper, n));
    *ay = v3_cross(n, *ax);
}

static void chart_project(Chart* c) {
    vec3 ax, ay;
    chart_plane(c, &ax, &ay);
    for (uint32_t v = 0; v < c->nv; v++) {
        if (c->pin[v]) continue;
        c->uv[v][0] = v3_dot(c->pos[v], ax);
        c->uv[v][1] = v3_dot(c->pos[v], ay);
    }
}

// Two vertices to pin when the user pinned fewer: the extremes along the chart's longest direction (Blender's choice),
// at their projected positions (so the result keeps the 3D scale).
static void chart_auto_pins(const Chart* c, uint8_t* fixed, double (*x)[2]) {
    uint32_t user = 0, first = UINT32_MAX;
    for (uint32_t v = 0; v < c->nv; v++)
        if (c->pin[v]) {
            fixed[v] = 1;
            user++;
            if (first == UINT32_MAX) first = v;
        }
    if (user >= 2) return;
    // Principal direction of the projected points
    double mx = 0, my = 0;
    for (uint32_t v = 0; v < c->nv; v++) {
        mx += x[v][0];
        my += x[v][1];
    }
    mx /= c->nv;
    my /= c->nv;
    double sxx = 0, sxy = 0, syy = 0;
    for (uint32_t v = 0; v < c->nv; v++) {
        double dx = x[v][0] - mx, dy = x[v][1] - my;
        sxx += dx * dx;
        sxy += dx * dy;
        syy += dy * dy;
    }
    double ang = 0.5 * atan2(2.0 * sxy, sxx - syy), dx = cos(ang), dy = sin(ang);
    uint32_t lo = 0, hi = 0;
    double dlo = DBL_MAX, dhi = -DBL_MAX;
    for (uint32_t v = 0; v < c->nv; v++) {
        double d = x[v][0] * dx + x[v][1] * dy;
        if (d < dlo) {
            dlo = d;
            lo = v;
        }
        if (d > dhi) {
            dhi = d;
            hi = v;
        }
    }
    if (user == 1) { // keep the user's pin, add the vertex farthest from it
        uint32_t far = first;
        double best = -1.0;
        for (uint32_t v = 0; v < c->nv; v++) {
            double d = (double)v3_len(v3_sub(c->pos[v], c->pos[first]));
            if (d > best) {
                best = d;
                far = v;
            }
        }
        if (far != first) {
            // Its pin keeps the projected offset from the user's pin.
            double ox = x[far][0] - x[first][0], oy = x[far][1] - x[first][1];
            x[far][0] = c->uv[first][0] + ox;
            x[far][1] = c->uv[first][1] + oy;
            fixed[far] = 1;
        }
        return;
    }
    if (lo == hi) hi = (lo + 1) % c->nv;
    fixed[lo] = fixed[hi] = 1;
}

// Cotangent Laplacian of the rest shape into s (blocks w * I), scaled; w (optional) gets each corner's weight of the
// opposite edge. Weights are clamped positive: the system stays positive definite (obtuse triangles count a little).
static void chart_cot_laplacian(const Chart* c, BlockSys* s, double (*w)[3], double scale) {
    for (uint32_t t = 0; t < c->nt; t++) {
        const double* q = c->q[t];
        for (int k = 0; k < 3; k++) {
            if (w) w[t][k] = 0.0;
            if (c->ta[t] <= 0.0) continue;
            int a = (k + 1) % 3, b = (k + 2) % 3;
            double ux = q[a * 2] - q[k * 2], uy = q[a * 2 + 1] - q[k * 2 + 1];
            double vx = q[b * 2] - q[k * 2], vy = q[b * 2 + 1] - q[k * 2 + 1];
            double cot = (ux * vx + uy * vy) / fmax(fabs(ux * vy - uy * vx), 1e-300);
            double x = 0.5 * fmin(fmax(cot, 1e-3), 1e3);
            if (w) w[t][k] = x;
            x *= scale;
            uint32_t i = c->tri[t][a], j = c->tri[t][b];
            bsys_add(s, i, i, x, 0, 0, x);
            bsys_add(s, j, j, x, 0, 0, x);
            bsys_add(s, i, j, -x, 0, 0, -x);
            bsys_add(s, j, i, -x, 0, 0, -x);
        }
    }
}

// Least squares conformal map. On return c->uv holds the result.
static bool chart_lscm(Chart* c) {
    if (c->nv < 3 || c->area3d <= 0.0) {
        chart_project(c);
        return c->nv > 0;
    }
    uint32_t n = c->nv;
    BlockSys s;
    if (!bsys_init(&s, n, (const uint32_t(*)[3])c->tri, c->nt)) return false;
    for (uint32_t t = 0; t < c->nt; t++) {
        if (c->ta[t] <= 0.0) continue;
        const double* q = c->q[t];
        double ex[3], ey[3];
        for (int j = 0; j < 3; j++) { // edge opposite vertex j, counterclockwise
            int a = (j + 1) % 3, b = (j + 2) % 3;
            ex[j] = q[b * 2] - q[a * 2];
            ey[j] = q[b * 2 + 1] - q[a * 2 + 1];
        }
        double w = 1.0 / (16.0 * c->ta[t]);
        for (int j = 0; j < 3; j++)
            for (int k = 0; k < 3; k++) {
                double a = (ex[j] * ex[k] + ey[j] * ey[k]) * w, cc = (ey[j] * ex[k] - ex[j] * ey[k]) * w;
                bsys_add(&s, c->tri[t][j], c->tri[t][k], a, cc, -cc, a);
            }
    }
    chart_project(c); // the warm start, and the auto pins' positions
    uint8_t* fixed = calloc(n, 1);
    double(*rhs)[2] = calloc(n, sizeof *rhs);
    if (!fixed || !rhs) {
        free(fixed);
        free(rhs);
        bsys_free(&s);
        return false;
    }
    chart_auto_pins(c, fixed, c->uv);
    bsys_fix(&s, fixed, (const double(*)[2])c->uv, rhs);
    Chol ch;
    bool ok = true;
    if (chol_factor(&s, c->pos, CHOL_COMPLEX, &ch, &c->nd, c->threads)) {
        chol_solve(&ch, (const double(*)[2])rhs, c->uv);
        chol_free(&ch);
    } else {
        // Too big to factor: conjugate gradients. LSCM = Dirichlet energy minus the UV area, which lives on the
        // boundary only, so the factored scalar cotangent Laplacian is a good preconditioner (else block Jacobi).
        BlockSys lap;
        Chol pc;
        bool have_pc = false;
        if (bsys_init(&lap, n, (const uint32_t(*)[3])c->tri, c->nt)) {
            chart_cot_laplacian(c, &lap, NULL, 0.25);
            double(*scratch)[2] = calloc(n, sizeof *scratch);
            if (scratch) {
                bsys_fix(&lap, fixed, (const double(*)[2])c->uv, scratch);
                have_pc = chol_factor(&lap, c->pos, CHOL_SCALAR, &pc, &c->nd, c->threads);
                free(scratch);
            }
            bsys_free(&lap);
        }
        int max_iter = 400 + (int)(20.0 * sqrt((double)n));
        ok = bsys_solve_pc(&s, (const double(*)[2])rhs, c->uv, max_iter, 1e-9, have_pc ? &pc : NULL) >= 0;
        if (have_pc) chol_free(&pc);
    }
    free(fixed);
    free(rhs);
    bsys_free(&s);
    return ok;
}

// As-rigid-as-possible relaxation from the current c->uv (pinned vertices stay; without pins one vertex anchors).
static bool chart_arap(Chart* c, int iterations) {
    if (iterations <= 0 || c->nv < 3 || c->area3d <= 0.0) return true;
    uint32_t n = c->nv;
    BlockSys s;
    if (!bsys_init(&s, n, (const uint32_t(*)[3])c->tri, c->nt)) return false;
    double(*w)[3] = malloc(sizeof *w * c->nt); // cotangent weight of the edge opposite each corner
    double(*rhs)[2] = malloc(sizeof *rhs * n);
    uint8_t* fixed = calloc(n, 1);
    if (!w || !rhs || !fixed) {
        free(w);
        free(rhs);
        free(fixed);
        bsys_free(&s);
        return false;
    }
    chart_cot_laplacian(c, &s, w, 1.0);
    bool any_pin = false;
    for (uint32_t v = 0; v < n; v++)
        if (c->pin[v]) {
            fixed[v] = 1;
            any_pin = true;
        }
    if (!any_pin) fixed[0] = 1;
    double(*zero)[2] = calloc(n, sizeof *zero);
    if (!zero) {
        free(w);
        free(rhs);
        free(fixed);
        bsys_free(&s);
        return false;
    }
    bsys_fix(&s, fixed, (const double(*)[2])c->uv, zero); // the fixed columns' share, constant through the iterations
    // The fixed vertices' share moved to the right side uses their current position, which stays.
    int max_iter = 200 + (int)(10.0 * sqrt((double)n));
    Chol ch;
    bool direct = chol_factor(&s, c->pos, CHOL_SCALAR, &ch, &c->nd, c->threads); // the Laplacian stays: factor once
    bool ok = true;
    for (int it = 0; it < iterations && ok; it++) {
        memcpy(rhs, zero, sizeof *rhs * n);
        for (uint32_t t = 0; t < c->nt; t++) {
            if (c->ta[t] <= 0.0) continue;
            const double* q = c->q[t];
            double s00 = 0, s01 = 0, s10 = 0, s11 = 0;
            for (int k = 0; k < 3; k++) {
                int a = (k + 1) % 3, b = (k + 2) % 3;
                const double* ua = c->uv[c->tri[t][a]];
                const double* ub = c->uv[c->tri[t][b]];
                double du = ua[0] - ub[0], dv = ua[1] - ub[1];
                double dx = q[a * 2] - q[b * 2], dy = q[a * 2 + 1] - q[b * 2 + 1];
                s00 += w[t][k] * du * dx;
                s01 += w[t][k] * du * dy;
                s10 += w[t][k] * dv * dx;
                s11 += w[t][k] * dv * dy;
            }
            double ang = atan2(s10 - s01, s00 + s11), cr = cos(ang), sr = sin(ang);
            for (int k = 0; k < 3; k++) {
                int a = (k + 1) % 3, b = (k + 2) % 3;
                uint32_t i = c->tri[t][a], j = c->tri[t][b];
                double dx = q[a * 2] - q[b * 2], dy = q[a * 2 + 1] - q[b * 2 + 1];
                double rx = (cr * dx - sr * dy) * w[t][k], ry = (sr * dx + cr * dy) * w[t][k];
                if (!fixed[i]) {
                    rhs[i][0] += rx;
                    rhs[i][1] += ry;
                }
                if (!fixed[j]) {
                    rhs[j][0] -= rx;
                    rhs[j][1] -= ry;
                }
            }
        }
        for (uint32_t v = 0; v < n; v++)
            if (fixed[v]) {
                rhs[v][0] = c->uv[v][0];
                rhs[v][1] = c->uv[v][1];
            }
        if (direct) chol_solve(&ch, (const double(*)[2])rhs, c->uv);
        else ok = bsys_solve(&s, (const double(*)[2])rhs, c->uv, max_iter, 1e-7) >= 0;
    }
    if (direct) chol_free(&ch);
    free(zero);
    free(w);
    free(rhs);
    free(fixed);
    bsys_free(&s);
    return ok;
}

// Singular values of the 3D -> UV map of a triangle (UV scaled by k), and whether it is mirrored.
static void tri_sigmas(const double* q, const double* u0, const double* u1, const double* u2, double k, double* s1,
                       double* s2, bool* flip) {
    // J = [u1-u0 u2-u0] * inverse([q1-q0 q2-q0]); q0 = (0, 0), q1 = (q[2], 0)
    double a11 = q[2], a12 = q[4], a22 = q[5];
    double b11 = (u1[0] - u0[0]) * k, b12 = (u2[0] - u0[0]) * k, b21 = (u1[1] - u0[1]) * k, b22 = (u2[1] - u0[1]) * k;
    double det = a11 * a22;
    // inverse of [[a11 a12] [0 a22]] = [[a22, -a12], [0, a11]] / det
    double j11 = b11 * a22 / det, j12 = (-b11 * a12 + b12 * a11) / det;
    double j21 = b21 * a22 / det, j22 = (-b21 * a12 + b22 * a11) / det;
    double e = (j11 + j22) * 0.5, f = (j11 - j22) * 0.5, g = (j21 + j12) * 0.5, h = (j21 - j12) * 0.5;
    double qq = sqrt(e * e + h * h), rr = sqrt(f * f + g * g);
    *s1 = qq + rr;
    *s2 = fabs(qq - rr);
    *flip = j11 * j22 - j12 * j21 <= 0.0;
}

// Area-weighted symmetric Dirichlet energy above isometry (0 = the chart keeps its shape), after scaling the UVs to
// the chart's 3D area. Mirrored triangles are counted (and cost a lot).
static double chart_distortion(const Chart* c, int* flips) {
    double uv_area = 0.0;
    for (uint32_t t = 0; t < c->nt; t++) {
        const double *a = c->uv[c->tri[t][0]], *b = c->uv[c->tri[t][1]], *d = c->uv[c->tri[t][2]];
        uv_area += 0.5 * ((b[0] - a[0]) * (d[1] - a[1]) - (b[1] - a[1]) * (d[0] - a[0]));
    }
    int fl = 0;
    if (c->area3d <= 0.0 || fabs(uv_area) < 1e-300) {
        if (flips) *flips = 0;
        return 0.0;
    }
    double k = sqrt(c->area3d / fabs(uv_area)), sum = 0.0;
    for (uint32_t t = 0; t < c->nt; t++) {
        if (c->ta[t] <= 0.0) continue;
        double s1, s2;
        bool flip;
        tri_sigmas(c->q[t], c->uv[c->tri[t][0]], c->uv[c->tri[t][1]], c->uv[c->tri[t][2]], k, &s1, &s2, &flip);
        if (flip) {
            fl++;
            sum += c->ta[t] * 10.0;
            continue;
        }
        s1 = fmax(s1, 1e-4);
        s2 = fmax(s2, 1e-4);
        double d = (s1 * s1 + s2 * s2 + 1.0 / (s1 * s1) + 1.0 / (s2 * s2)) * 0.25 - 1.0;
        sum += c->ta[t] * fmin(d, 10.0);
    }
    if (flips) *flips = fl;
    return sum / c->area3d;
}

// 2D triangles a and b overlap (not just touch): no separating axis among their edges.
static bool tri_overlap(const double* a[3], const double* b[3], double eps) {
    for (int pass = 0; pass < 2; pass++) {
        const double** t = pass == 0 ? a : b;
        const double** o = pass == 0 ? b : a;
        double area = (t[1][0] - t[0][0]) * (t[2][1] - t[0][1]) - (t[1][1] - t[0][1]) * (t[2][0] - t[0][0]);
        double sgn = area >= 0.0 ? 1.0 : -1.0;
        for (int e = 0; e < 3; e++) {
            const double* p = t[e];
            const double* q = t[(e + 1) % 3];
            double nx = -(q[1] - p[1]) * sgn, ny = (q[0] - p[0]) * sgn; // inward normal
            double len = sqrt(nx * nx + ny * ny);
            if (len < 1e-300) continue;
            bool all_out = true;
            for (int k = 0; k < 3 && all_out; k++)
                all_out = ((o[k][0] - p[0]) * nx + (o[k][1] - p[1]) * ny) / len <= eps;
            if (all_out) return false;
        }
    }
    return true;
}

// The flattened chart folds over itself somewhere (triangles sharing no vertex overlap).
static bool chart_overlaps(const Chart* c) {
    if (c->nt < 2) return false;
    double lo[2] = { DBL_MAX, DBL_MAX }, hi[2] = { -DBL_MAX, -DBL_MAX }, area = 0.0;
    for (uint32_t v = 0; v < c->nv; v++)
        for (int k = 0; k < 2; k++) {
            lo[k] = fmin(lo[k], c->uv[v][k]);
            hi[k] = fmax(hi[k], c->uv[v][k]);
        }
    for (uint32_t t = 0; t < c->nt; t++) {
        const double *a = c->uv[c->tri[t][0]], *b = c->uv[c->tri[t][1]], *d = c->uv[c->tri[t][2]];
        area += fabs(0.5 * ((b[0] - a[0]) * (d[1] - a[1]) - (b[1] - a[1]) * (d[0] - a[0])));
    }
    double w = hi[0] - lo[0], h = hi[1] - lo[1];
    if (w <= 0.0 || h <= 0.0 || area <= 0.0) return false;
    double cell = sqrt(area / c->nt) * 2.0;
    int gx = (int)fmin(fmax(w / cell, 1.0), 1024.0), gy = (int)fmin(fmax(h / cell, 1.0), 1024.0);
    uint32_t cells = (uint32_t)gx * (uint32_t)gy;
    uint32_t* count = calloc((size_t)cells + 1, sizeof *count);
    if (!count) return false;
    double sx = gx / w, sy = gy / h;
    int(*box)[4] = malloc(sizeof *box * c->nt);
    if (!box) {
        free(count);
        return false;
    }
    for (uint32_t t = 0; t < c->nt; t++) {
        double tl[2] = { DBL_MAX, DBL_MAX }, th[2] = { -DBL_MAX, -DBL_MAX };
        for (int k = 0; k < 3; k++)
            for (int j = 0; j < 2; j++) {
                tl[j] = fmin(tl[j], c->uv[c->tri[t][k]][j]);
                th[j] = fmax(th[j], c->uv[c->tri[t][k]][j]);
            }
        box[t][0] = (int)fmin((tl[0] - lo[0]) * sx, gx - 1);
        box[t][1] = (int)fmin((tl[1] - lo[1]) * sy, gy - 1);
        box[t][2] = (int)fmin((th[0] - lo[0]) * sx, gx - 1);
        box[t][3] = (int)fmin((th[1] - lo[1]) * sy, gy - 1);
        for (int y = box[t][1]; y <= box[t][3]; y++)
            for (int x = box[t][0]; x <= box[t][2]; x++) count[(uint32_t)y * gx + x + 1]++;
    }
    for (uint32_t i = 0; i < cells; i++) count[i + 1] += count[i];
    uint32_t total = count[cells];
    uint32_t* items = malloc(sizeof *items * (total ? total : 1));
    uint32_t* fill = malloc(sizeof *fill * cells);
    bool hit = false;
    if (items && fill) {
        memcpy(fill, count, sizeof *fill * cells);
        for (uint32_t t = 0; t < c->nt; t++)
            for (int y = box[t][1]; y <= box[t][3]; y++)
                for (int x = box[t][0]; x <= box[t][2]; x++) items[fill[(uint32_t)y * gx + x]++] = t;
        double eps = cell * 1e-4;
        uint64_t tests = 0;
        for (uint32_t cl = 0; cl < cells && !hit && tests < 20000000ull; cl++)
            for (uint32_t i = count[cl]; i < count[cl + 1] && !hit; i++)
                for (uint32_t j = i + 1; j < count[cl + 1] && !hit; j++) {
                    uint32_t ta = items[i], tb = items[j];
                    if (c->ta[ta] <= 0.0 || c->ta[tb] <= 0.0) continue;
                    bool shared = false;
                    for (int x = 0; x < 3 && !shared; x++)
                        for (int y = 0; y < 3 && !shared; y++) shared = c->tri[ta][x] == c->tri[tb][y];
                    if (shared) continue;
                    const double* pa[3] = { c->uv[c->tri[ta][0]], c->uv[c->tri[ta][1]], c->uv[c->tri[ta][2]] };
                    const double* pb[3] = { c->uv[c->tri[tb][0]], c->uv[c->tri[tb][1]], c->uv[c->tri[tb][2]] };
                    tests++;
                    hit = tri_overlap(pa, pb, eps);
                }
    }
    free(items);
    free(fill);
    free(box);
    free(count);
    return hit;
}

// Flattens a chart: conformal, then relaxed. Returns false without memory.
static bool chart_flatten(Chart* c, int method, int iterations) {
    if (!chart_lscm(c)) return false;
    if (method == UV_MIN_STRETCH && iterations > 0) {
        // Keep the conformal map if the relaxation folds it (rare: very curved charts).
        double(*keep)[2] = malloc(sizeof *keep * c->nv);
        if (!keep) return chart_arap(c, iterations);
        memcpy(keep, c->uv, sizeof *keep * c->nv);
        int f0 = 0, f1 = 0;
        chart_distortion(c, &f0);
        if (!chart_arap(c, iterations)) {
            free(keep);
            return false;
        }
        chart_distortion(c, &f1);
        if (f1 > f0) memcpy(c->uv, keep, sizeof *keep * c->nv);
        free(keep);
    }
    return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// Islands of faces, scale and packing
// ---------------------------------------------------------------------------------------------------------------------

typedef struct Islands {
    int n;
    uint32_t* start; // n + 1
    uint32_t* faces;
    bool* fixed;     // stays where it is (pinned UVs)
} Islands;

static void islands_free(Islands* is) {
    free(is->start);
    free(is->faces);
    free(is->fixed);
    memset(is, 0, sizeof *is);
}

// Groups faces by island id (-1: none).
static bool islands_from_ids(const Mesh* m, const int* id, int n, Islands* is) {
    memset(is, 0, sizeof *is);
    is->n = n;
    is->start = calloc((size_t)n + 1, sizeof *is->start);
    is->fixed = calloc(n ? (size_t)n : 1, sizeof *is->fixed);
    uint32_t total = 0;
    for (uint32_t f = 0; f < m->face_count; f++)
        if (id[f] >= 0) total++;
    is->faces = malloc(sizeof *is->faces * (total ? total : 1));
    if (!is->start || !is->fixed || !is->faces) {
        islands_free(is);
        return false;
    }
    for (uint32_t f = 0; f < m->face_count; f++)
        if (id[f] >= 0) is->start[id[f] + 1]++;
    for (int i = 0; i < n; i++) is->start[i + 1] += is->start[i];
    uint32_t* fill = malloc(sizeof *fill * (n ? (size_t)n : 1));
    if (!fill) {
        islands_free(is);
        return false;
    }
    memcpy(fill, is->start, sizeof *fill * (size_t)n);
    for (uint32_t f = 0; f < m->face_count; f++)
        if (id[f] >= 0) is->faces[fill[id[f]]++] = f;
    free(fill);
    return true;
}

static double face_uv_area(const Mesh* m, uint32_t f) {
    uint32_t s = m->face_start[f], n = m->face_size[f];
    double a = 0.0;
    for (uint32_t i = 0; i < n; i++) {
        const float* p = m->uv[s + i];
        const float* q = m->uv[s + (i + 1) % n];
        a += (double)p[0] * q[1] - (double)q[0] * p[1];
    }
    return 0.5 * a;
}

static double face_area3d(const Mesh* m, uint32_t f) {
    uint32_t s = m->face_start[f], n = m->face_size[f];
    vec3 nrm = v3(0, 0, 0);
    for (uint32_t i = 0; i < n; i++) {
        vec3 c = m->co[m->loops[s + i]], d = m->co[m->loops[s + (i + 1) % n]];
        nrm.x += (c.y - d.y) * (c.z + d.z);
        nrm.y += (c.z - d.z) * (c.x + d.x);
        nrm.z += (c.x - d.x) * (c.y + d.y);
    }
    return 0.5 * v3_len(nrm);
}

// Every island gets the same UV area per 3D area (Blender's Average Islands Scale), around its own center.
static void islands_average_scale(Mesh* m, const Islands* is) {
    double sum3 = 0.0, sumuv = 0.0;
    double* a3 = malloc(sizeof *a3 * (is->n ? (size_t)is->n : 1));
    double* auv = malloc(sizeof *auv * (is->n ? (size_t)is->n : 1));
    if (!a3 || !auv) {
        free(a3);
        free(auv);
        return;
    }
    for (int i = 0; i < is->n; i++) {
        a3[i] = auv[i] = 0.0;
        if (is->fixed[i]) continue;
        for (uint32_t k = is->start[i]; k < is->start[i + 1]; k++) {
            a3[i] += face_area3d(m, is->faces[k]);
            auv[i] += fabs(face_uv_area(m, is->faces[k]));
        }
        if (a3[i] > 0.0 && auv[i] > 0.0) {
            sum3 += a3[i];
            sumuv += auv[i];
        }
    }
    double ratio = sum3 > 0.0 ? sumuv / sum3 : 1.0;
    for (int i = 0; i < is->n; i++) {
        if (is->fixed[i] || a3[i] <= 0.0 || auv[i] <= 0.0) continue;
        float s = (float)sqrt(ratio * a3[i] / auv[i]);
        double cx = 0.0, cy = 0.0;
        uint32_t cnt = 0;
        for (uint32_t k = is->start[i]; k < is->start[i + 1]; k++) {
            uint32_t f = is->faces[k];
            for (uint32_t j = 0; j < m->face_size[f]; j++) {
                cx += m->uv[m->face_start[f] + j][0];
                cy += m->uv[m->face_start[f] + j][1];
                cnt++;
            }
        }
        if (!cnt) continue;
        cx /= cnt;
        cy /= cnt;
        for (uint32_t k = is->start[i]; k < is->start[i + 1]; k++) {
            uint32_t f = is->faces[k];
            for (uint32_t j = 0; j < m->face_size[f]; j++) {
                float* uv = m->uv[m->face_start[f] + j];
                uv[0] = (float)(cx + (uv[0] - cx) * s);
                uv[1] = (float)(cy + (uv[1] - cy) * s);
            }
        }
    }
    free(a3);
    free(auv);
}

static int cmp_point(const void* a, const void* b) {
    const double* p = a;
    const double* q = b;
    if (p[0] != q[0]) return p[0] < q[0] ? -1 : 1;
    return p[1] < q[1] ? -1 : (p[1] > q[1] ? 1 : 0);
}

static double cross2(const double* o, const double* a, const double* b) {
    return (a[0] - o[0]) * (b[1] - o[1]) - (a[1] - o[1]) * (b[0] - o[0]);
}

// Convex hull (Andrew's monotone chain) of p (sorted in place), counterclockwise in out (n + 1 entries): its size.
static uint32_t convex_hull(double (*p)[2], uint32_t n, double (*out)[2]) {
    if (n < 3) {
        memcpy(out, p, sizeof *p * n);
        return n;
    }
    qsort(p, n, sizeof *p, cmp_point);
    uint32_t k = 0;
    for (uint32_t i = 0; i < n; i++) {
        while (k >= 2 && cross2(out[k - 2], out[k - 1], p[i]) <= 0.0) k--;
        out[k][0] = p[i][0];
        out[k][1] = p[i][1];
        k++;
    }
    for (uint32_t i = n - 1, t = k + 1; i-- > 0;) {
        while (k >= t && cross2(out[k - 2], out[k - 1], p[i]) <= 0.0) k--;
        out[k][0] = p[i][0];
        out[k][1] = p[i][1];
        k++;
    }
    return k > 1 ? k - 1 : k;
}

typedef struct PackRect {
    double w, h; // island size (padding included)
    double x, y; // placement
    bool rot;    // turned 90 degrees
} PackRect;

typedef struct SkySeg {
    double x, y, w;
} SkySeg;

// Skyline bottom-left packing of the rects (in order) into a strip of width W. Returns the height used, and in *used_w
// the width; DBL_MAX when a rect does not fit.
static double skyline_pack(PackRect* r, const int* order, int n, double W, bool rotate, double* used_w, SkySeg* sk,
                           SkySeg* tmp) {
    int ns = 1;
    sk[0].x = 0.0;
    sk[0].y = 0.0;
    sk[0].w = W;
    double top = 0.0, maxx = 0.0;
    for (int oi = 0; oi < n; oi++) {
        PackRect* pr = &r[order[oi]];
        double by = DBL_MAX, bx = 0, bw = 0, bh = 0;
        bool brot = false;
        for (int o = 0; o < (rotate ? 2 : 1); o++) {
            double w = o ? pr->h : pr->w, h = o ? pr->w : pr->h;
            if (w > W * (1.0 + 1e-9)) continue;
            for (int s = 0; s < ns; s++) {
                double x = sk[s].x;
                if (x + w > W * (1.0 + 1e-9)) break;
                double y = 0.0, reach = x + w;
                for (int t = s; t < ns && sk[t].x < reach - 1e-12; t++) y = fmax(y, sk[t].y);
                if (y + h < by - 1e-12 || (fabs(y + h - by) <= 1e-12 && x < bx)) {
                    by = y + h;
                    bx = x;
                    bw = w;
                    bh = h;
                    brot = o == 1;
                }
            }
        }
        if (by == DBL_MAX) return DBL_MAX;
        pr->x = bx;
        pr->y = by - bh;
        pr->rot = brot;
        top = fmax(top, by);
        maxx = fmax(maxx, bx + bw);
        // New skyline: what lies left of bx, the placed top, what lies right of bx + bw.
        int nt = 0;
        double end = bx + bw;
        for (int s = 0; s < ns; s++) {
            double s0 = sk[s].x, s1 = sk[s].x + sk[s].w;
            if (s1 <= bx + 1e-12) tmp[nt++] = sk[s];
            else if (s0 < bx) {
                tmp[nt] = sk[s];
                tmp[nt++].w = bx - s0;
            }
        }
        tmp[nt].x = bx;
        tmp[nt].y = by;
        tmp[nt++].w = bw;
        for (int s = 0; s < ns; s++) {
            double s0 = sk[s].x, s1 = sk[s].x + sk[s].w;
            if (s0 >= end - 1e-12) tmp[nt++] = sk[s];
            else if (s1 > end) {
                tmp[nt].x = end;
                tmp[nt].y = sk[s].y;
                tmp[nt++].w = s1 - end;
            }
        }
        ns = 0;
        for (int s = 0; s < nt; s++) { // merge equal heights
            if (ns && fabs(sk[ns - 1].y - tmp[s].y) < 1e-12) sk[ns - 1].w += tmp[s].w;
            else sk[ns++] = tmp[s];
        }
    }
    *used_w = maxx;
    return top;
}

static const PackRect* g_sort_rects;
static int cmp_rect(const void* a, const void* b) {
    const PackRect* p = &g_sort_rects[*(const int*)a];
    const PackRect* q = &g_sort_rects[*(const int*)b];
    double pm = fmax(p->w, p->h), qm = fmax(q->w, q->h);
    if (pm != qm) return pm > qm ? -1 : 1;
    double pa = p->w * p->h, qa = q->w * q->h;
    return pa > qa ? -1 : (pa < qa ? 1 : 0);
}

// Finds the rect layout with the smallest bounding square. Returns its side (0 when nothing to place).
static double pack_rects(PackRect* r, int n, bool rotate) {
    if (n == 0) return 0.0;
    int* order = malloc(sizeof *order * (size_t)n);
    SkySeg* sk = malloc(sizeof *sk * (size_t)(2 * n + 4));
    SkySeg* tmp = malloc(sizeof *tmp * (size_t)(2 * n + 4));
    PackRect* best = malloc(sizeof *best * (size_t)n);
    if (!order || !sk || !tmp || !best) {
        free(order);
        free(sk);
        free(tmp);
        free(best);
        return 0.0;
    }
    double area = 0.0, min_w = 0.0, max_w = 0.0;
    for (int i = 0; i < n; i++) {
        order[i] = i;
        area += r[i].w * r[i].h;
        min_w = fmax(min_w, rotate ? fmin(r[i].w, r[i].h) : r[i].w);
        max_w = fmax(max_w, fmax(r[i].w, r[i].h));
    }
    g_sort_rects = r;
    qsort(order, (size_t)n, sizeof *order, cmp_rect);
    double base = sqrt(area), best_side = DBL_MAX;
    for (int k = 0; k <= 24; k++) {
        double W = fmax(min_w, base * (0.9 + 0.035 * k));
        if (k == 24) W = fmax(min_w, max_w); // a single column of the widest rect
        double used = 0.0, H = skyline_pack(r, order, n, W, rotate, &used, sk, tmp);
        if (H == DBL_MAX) continue;
        double side = fmax(used, H);
        if (side < best_side) {
            best_side = side;
            memcpy(best, r, sizeof *r * (size_t)n);
        }
    }
    if (best_side < DBL_MAX) memcpy(r, best, sizeof *r * (size_t)n);
    free(order);
    free(sk);
    free(tmp);
    free(best);
    return best_side < DBL_MAX ? best_side : 0.0;
}

// Packs the islands (not the fixed ones) into [0, 1]: each turned to its tightest box (when rotate), then placed
// without overlaps, margin apart (UV units), keeping their relative sizes.
static void islands_pack(Mesh* m, const Islands* is, float margin, bool rotate) {
    int n = 0;
    for (int i = 0; i < is->n; i++) n += is->fixed[i] ? 0 : 1;
    if (!n) return;
    int* idx = malloc(sizeof *idx * (size_t)n);
    PackRect* r = calloc((size_t)n, sizeof *r);
    double(*lo)[2] = malloc(sizeof *lo * (size_t)n); // island box before packing (after its rotation)
    double* size = malloc(sizeof *size * (size_t)n * 2);
    uint32_t maxpts = 0;
    for (int i = 0; i < is->n; i++) {
        uint32_t pts = 0;
        for (uint32_t k = is->start[i]; k < is->start[i + 1]; k++) pts += m->face_size[is->faces[k]];
        maxpts = pts > maxpts ? pts : maxpts;
    }
    double(*pts)[2] = malloc(sizeof *pts * (maxpts ? maxpts : 1));
    double(*hull)[2] = malloc(sizeof *hull * (maxpts + 2));
    if (!idx || !r || !lo || !size || !pts || !hull) goto done;
    n = 0;
    for (int i = 0; i < is->n; i++) {
        if (is->fixed[i]) continue;
        idx[n] = i;
        uint32_t np = 0;
        for (uint32_t k = is->start[i]; k < is->start[i + 1]; k++) {
            uint32_t f = is->faces[k];
            for (uint32_t j = 0; j < m->face_size[f]; j++) {
                pts[np][0] = m->uv[m->face_start[f] + j][0];
                pts[np][1] = m->uv[m->face_start[f] + j][1];
                np++;
            }
        }
        double ang = 0.0;
        if (rotate && np >= 3) { // smallest-area box: one of its sides lies along a hull edge
            uint32_t nh = convex_hull(pts, np, hull);
            double best = DBL_MAX;
            for (uint32_t e = 0; e < nh; e++) {
                double dx = hull[(e + 1) % nh][0] - hull[e][0], dy = hull[(e + 1) % nh][1] - hull[e][1];
                double len = sqrt(dx * dx + dy * dy);
                if (len < 1e-12) continue;
                double c = dx / len, s = dy / len, x0 = DBL_MAX, x1 = -DBL_MAX, y0 = DBL_MAX, y1 = -DBL_MAX;
                for (uint32_t h = 0; h < nh; h++) {
                    double x = hull[h][0] * c + hull[h][1] * s, y = -hull[h][0] * s + hull[h][1] * c;
                    x0 = fmin(x0, x);
                    x1 = fmax(x1, x);
                    y0 = fmin(y0, y);
                    y1 = fmax(y1, y);
                }
                double a = (x1 - x0) * (y1 - y0);
                if (a < best * (1.0 - 1e-9)) {
                    best = a;
                    ang = atan2(s, c);
                }
            }
            // Edges along U and V read better than the last bit of space: when the island's main edge direction
            // (length-weighted, modulo 90 degrees) costs at most 20% more box, it wins.
            enum { BINS = 90 };
            double hist[BINS] = { 0 };
            for (uint32_t k = is->start[i]; k < is->start[i + 1]; k++) {
                uint32_t f = is->faces[k], fs = m->face_start[f], fnn = m->face_size[f];
                for (uint32_t j = 0; j < fnn; j++) {
                    const float* p = m->uv[fs + j];
                    const float* q = m->uv[fs + (j + 1) % fnn];
                    double dx = q[0] - p[0], dy = q[1] - p[1], len = sqrt(dx * dx + dy * dy);
                    if (len < 1e-12) continue;
                    double t = fmod(atan2(dy, dx) + 4.0 * TL_PI, TL_PI * 0.5);
                    hist[(int)(t / (TL_PI * 0.5) * BINS) % BINS] += len;
                }
            }
            int peak = 0;
            for (int bi = 1; bi < BINS; bi++)
                if (hist[bi] > hist[peak]) peak = bi;
            double dom = (peak + 0.5) / BINS * TL_PI * 0.5, sw = 0.0, sa = 0.0; // refine: mean angle near the peak
            for (uint32_t k = is->start[i]; k < is->start[i + 1]; k++) {
                uint32_t f = is->faces[k], fs = m->face_start[f], fnn = m->face_size[f];
                for (uint32_t j = 0; j < fnn; j++) {
                    const float* p = m->uv[fs + j];
                    const float* q = m->uv[fs + (j + 1) % fnn];
                    double dx = q[0] - p[0], dy = q[1] - p[1], len = sqrt(dx * dx + dy * dy);
                    if (len < 1e-12) continue;
                    double t = fmod(atan2(dy, dx) + 4.0 * TL_PI, TL_PI * 0.5), dt = t - dom;
                    if (dt > TL_PI * 0.25) dt -= TL_PI * 0.5;
                    if (dt < -TL_PI * 0.25) dt += TL_PI * 0.5;
                    if (fabs(dt) < 1.5 * TL_PI * 0.5 / BINS) {
                        sw += len;
                        sa += dt * len;
                    }
                }
            }
            if (sw > 0.0) dom += sa / sw;
            if (nh >= 3 && best < DBL_MAX) {
                double c = cos(dom), s = sin(dom), x0 = DBL_MAX, x1 = -DBL_MAX, y0 = DBL_MAX, y1 = -DBL_MAX;
                for (uint32_t h = 0; h < nh; h++) {
                    double x = hull[h][0] * c + hull[h][1] * s, y = -hull[h][0] * s + hull[h][1] * c;
                    x0 = fmin(x0, x);
                    x1 = fmax(x1, x);
                    y0 = fmin(y0, y);
                    y1 = fmax(y1, y);
                }
                if ((x1 - x0) * (y1 - y0) <= best * 1.2) ang = dom;
            }
        }
        double c = cos(ang), s = sin(ang), x0 = DBL_MAX, x1 = -DBL_MAX, y0 = DBL_MAX, y1 = -DBL_MAX;
        for (uint32_t k = is->start[i]; k < is->start[i + 1]; k++) { // turn the island itself
            uint32_t f = is->faces[k];
            for (uint32_t j = 0; j < m->face_size[f]; j++) {
                float* uv = m->uv[m->face_start[f] + j];
                double x = uv[0] * c + uv[1] * s, y = -uv[0] * s + uv[1] * c;
                uv[0] = (float)x;
                uv[1] = (float)y;
                x0 = fmin(x0, x);
                x1 = fmax(x1, x);
                y0 = fmin(y0, y);
                y1 = fmax(y1, y);
            }
        }
        lo[n][0] = x0;
        lo[n][1] = y0;
        size[n * 2] = fmax(x1 - x0, 1e-9);
        size[n * 2 + 1] = fmax(y1 - y0, 1e-9);
        n++;
    }
    // The margin is in final UV units: pack, see the scale, pack again with the padding at that scale.
    double side = 0.0, pad = 0.0;
    for (int pass = 0; pass < 3; pass++) {
        for (int i = 0; i < n; i++) {
            r[i].w = size[i * 2] + pad;
            r[i].h = size[i * 2 + 1] + pad;
        }
        side = pack_rects(r, n, rotate);
        if (side <= 0.0 || margin <= 0.0) break;
        double new_pad = margin * side;
        if (pass > 0 && fabs(new_pad - pad) < 1e-6 * side) break;
        pad = new_pad;
    }
    if (side <= 0.0) goto done;
    double k = 1.0 / side;
    for (int ii = 0; ii < n; ii++) {
        int i = idx[ii];
        double h = size[ii * 2 + 1];
        for (uint32_t q = is->start[i]; q < is->start[i + 1]; q++) {
            uint32_t f = is->faces[q];
            for (uint32_t j = 0; j < m->face_size[f]; j++) {
                float* uv = m->uv[m->face_start[f] + j];
                double x = uv[0] - lo[ii][0], y = uv[1] - lo[ii][1];
                if (r[ii].rot) { // 90 degrees counterclockwise, back into the box
                    double t = x;
                    x = h - y;
                    y = t;
                }
                uv[0] = (float)((r[ii].x + pad * 0.5 + x) * k);
                uv[1] = (float)((r[ii].y + pad * 0.5 + y) * k);
            }
        }
    }
done:
    free(idx);
    free(r);
    free(lo);
    free(size);
    free(pts);
    free(hull);
}

// Faces joined across manifold, uncut edges where both are in the mask: island id per face (-1 outside).
static int face_islands(const Topo* t, const uint8_t* mask, const uint8_t* cut, int* id) {
    const Mesh* m = t->m;
    uint32_t* p = malloc(sizeof *p * (m->face_count ? m->face_count : 1));
    if (!p) return -1;
    for (uint32_t f = 0; f < m->face_count; f++) p[f] = f;
    for (uint32_t e = 0; e < m->edge_count; e++) {
        if (cut && cut[e]) continue;
        if (t->edge_start[e + 1] - t->edge_start[e] != 2) continue;
        uint32_t a = t->loop_face[t->edge_loops[t->edge_start[e]]], b = t->loop_face[t->edge_loops[t->edge_start[e] + 1]];
        if (mask[a] && mask[b]) uf_union(p, a, b);
    }
    int n = 0;
    for (uint32_t f = 0; f < m->face_count; f++) id[f] = -1;
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (!mask[f]) continue;
        uint32_t r = uf_find(p, f);
        if (id[r] < 0) id[r] = n++;
        id[f] = id[r];
    }
    free(p);
    return n;
}

static uint8_t* face_mask(const Mesh* m, bool selected_only) {
    uint8_t* mask = malloc(m->face_count ? m->face_count : 1);
    if (!mask) return NULL;
    for (uint32_t f = 0; f < m->face_count; f++) mask[f] = !selected_only || mesh_face_selected(m, f);
    return mask;
}

static uint8_t* seam_cuts(const Mesh* m) {
    uint8_t* cut = malloc(m->edge_count ? m->edge_count : 1);
    if (!cut) return NULL;
    for (uint32_t e = 0; e < m->edge_count; e++) cut[e] = mesh_edge_seam(m, e) ? 1 : 0;
    return cut;
}

// ---------------------------------------------------------------------------------------------------------------------
// Unwrap
// ---------------------------------------------------------------------------------------------------------------------

static void finish_result(const Mesh* m, const uint8_t* mask, UvResult* r, double t0) {
    if (!r) return;
    bool* fm = malloc(sizeof *fm * (m->face_count ? m->face_count : 1));
    if (fm) {
        for (uint32_t f = 0; f < m->face_count; f++) fm[f] = mask[f] != 0;
        r->distortion = uv_distortion(m, fm, &r->flipped);
        free(fm);
    }
    r->seconds = tl_time_seconds() - t0;
}

bool uv_unwrap(Mesh* m, const UvUnwrapOptions* o, UvResult* r) {
    double t0 = tl_time_seconds();
    if (r) memset(r, 0, sizeof *r);
    Topo t;
    if (!m->face_count || !topo_init(&t, m)) return false;
    uint8_t* mask = face_mask(m, o->selected_only);
    uint8_t* cut = seam_cuts(m);
    int* id = malloc(sizeof *id * m->face_count);
    Islands is = { 0 };
    bool ok = false;
    if (!mask || !cut || !id) goto done;
    int n = face_islands(&t, mask, cut, id);
    if (n <= 0 || !islands_from_ids(m, id, n, &is)) goto done;
    for (int i = 0; i < n; i++) {
        Chart c;
        if (!chart_build(&t, is.faces + is.start[i], is.start[i + 1] - is.start[i], cut, NULL, true, &c)) goto done;
        c.threads = tl_cpu_count();
        uint32_t pins = 0;
        for (uint32_t v = 0; v < c.nv; v++) pins += c.pin[v];
        is.fixed[i] = pins > 0; // pinned islands stay where the pins are
        if (!chart_flatten(&c, o->method, o->iterations)) {
            chart_free(&c);
            goto done;
        }
        chart_write(m, &c);
        if (r) r->faces += c.nf;
        chart_free(&c);
    }
    if (o->pack) {
        islands_average_scale(m, &is);
        islands_pack(m, &is, o->margin, o->rotate);
    }
    if (r) r->islands = n;
    mesh_uv_changed(m);
    finish_result(m, mask, r, t0);
    ok = true;
done:
    islands_free(&is);
    free(mask);
    free(cut);
    free(id);
    topo_free(&t);
    return ok;
}

// ---------------------------------------------------------------------------------------------------------------------
// Projections
// ---------------------------------------------------------------------------------------------------------------------

void uv_project_cube(Mesh* m, float size, bool selected_only) {
    float k = size > 1e-6f ? 1.0f / size : 1.0f;
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (selected_only && !mesh_face_selected(m, f)) continue;
        vec3 n = mesh_face_normal(m, f);
        int ax = fabsf(n.x) >= fabsf(n.y) && fabsf(n.x) >= fabsf(n.z) ? 0 : (fabsf(n.y) >= fabsf(n.z) ? 1 : 2);
        float sign = v3_get(n, ax) >= 0.0f ? 1.0f : -1.0f;
        for (uint32_t i = 0; i < m->face_size[f]; i++) {
            uint32_t l = m->face_start[f] + i;
            vec3 p = m->co[m->loops[l]];
            float u, v; // seen from outside each side: no mirrored faces
            if (ax == 0) {
                u = sign * p.y;
                v = p.z;
            } else if (ax == 1) {
                u = -sign * p.x;
                v = p.z;
            } else {
                u = sign * p.x;
                v = p.y;
            }
            m->uv[l][0] = u * k + 0.5f;
            m->uv[l][1] = v * k + 0.5f;
        }
    }
    mesh_uv_changed(m);
}

static bool masked_bounds(const Mesh* m, bool selected_only, vec3* lo, vec3* hi) {
    bool any = false;
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (selected_only && !mesh_face_selected(m, f)) continue;
        for (uint32_t i = 0; i < m->face_size[f]; i++) {
            vec3 p = m->co[m->loops[m->face_start[f] + i]];
            *lo = any ? v3_min(*lo, p) : p;
            *hi = any ? v3_max(*hi, p) : p;
            any = true;
        }
    }
    return any;
}

// Around the Z axis through the faces' center: u from the angle, v from the height (cylinder) or latitude (sphere).
// A face across the back keeps its corners together (some go past 1 or below 0), as Blender's wrap correction does.
static void project_round(Mesh* m, bool sphere, bool selected_only) {
    vec3 lo, hi;
    if (!masked_bounds(m, selected_only, &lo, &hi)) return;
    vec3 c = v3_scale(v3_add(lo, hi), 0.5f);
    float hz = fmaxf(hi.z - lo.z, 1e-6f);
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (selected_only && !mesh_face_selected(m, f)) continue;
        uint32_t s = m->face_start[f], n = m->face_size[f];
        vec3 fc = v3_sub(mesh_face_center(m, f), c);
        float fu = atan2f(fc.y, fc.x) / (2.0f * TL_PI) + 0.5f;
        for (uint32_t i = 0; i < n; i++) {
            vec3 p = v3_sub(m->co[m->loops[s + i]], c);
            float r = sqrtf(p.x * p.x + p.y * p.y);
            float u = r > 1e-7f ? atan2f(p.y, p.x) / (2.0f * TL_PI) + 0.5f : fu;
            if (u - fu > 0.5f) u -= 1.0f;
            if (fu - u > 0.5f) u += 1.0f;
            float v = sphere ? atan2f(p.z, r) / TL_PI + 0.5f : (p.z + c.z - lo.z) / hz;
            m->uv[s + i][0] = u;
            m->uv[s + i][1] = v;
        }
    }
    mesh_uv_changed(m);
}

void uv_project_cylinder(Mesh* m, bool selected_only) { project_round(m, false, selected_only); }
void uv_project_sphere(Mesh* m, bool selected_only) { project_round(m, true, selected_only); }

void uv_project_view(Mesh* m, mat4 obj_to_clip, float aspect, bool to_bounds, bool selected_only) {
    float lo[2] = { FLT_MAX, FLT_MAX }, hi[2] = { -FLT_MAX, -FLT_MAX };
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (selected_only && !mesh_face_selected(m, f)) continue;
        for (uint32_t i = 0; i < m->face_size[f]; i++) {
            uint32_t l = m->face_start[f] + i;
            vec3 p = m->co[m->loops[l]];
            vec4 c = mat4_mul_v4(obj_to_clip, (vec4){ p.x, p.y, p.z, 1.0f });
            float w = fabsf(c.w) > 1e-8f ? c.w : 1e-8f;
            m->uv[l][0] = c.x / w * aspect;
            m->uv[l][1] = -c.y / w; // clip y points down the screen
            for (int k = 0; k < 2; k++) {
                lo[k] = fminf(lo[k], m->uv[l][k]);
                hi[k] = fmaxf(hi[k], m->uv[l][k]);
            }
        }
    }
    if (lo[0] > hi[0]) return;
    float s, ox, oy;
    if (to_bounds) {
        s = 1.0f / fmaxf(fmaxf(hi[0] - lo[0], hi[1] - lo[1]), 1e-8f);
        ox = -lo[0] * s;
        oy = -lo[1] * s;
    } else { // the view's height spans [0, 1], centered
        s = 0.5f;
        ox = oy = 0.5f;
    }
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (selected_only && !mesh_face_selected(m, f)) continue;
        for (uint32_t i = 0; i < m->face_size[f]; i++) {
            float* uv = m->uv[m->face_start[f] + i];
            uv[0] = uv[0] * s + ox;
            uv[1] = uv[1] * s + oy;
        }
    }
    mesh_uv_changed(m);
}

void uv_reset(Mesh* m, bool selected_only) {
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (selected_only && !mesh_face_selected(m, f)) continue;
        uint32_t s = m->face_start[f], n = m->face_size[f];
        for (uint32_t i = 0; i < n; i++) {
            if (n == 4) {
                static const float sq[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
                m->uv[s + i][0] = sq[i][0];
                m->uv[s + i][1] = sq[i][1];
            } else {
                float a = 2.0f * TL_PI * (float)i / (float)n - TL_PI * 0.75f;
                m->uv[s + i][0] = 0.5f + 0.5f * cosf(a);
                m->uv[s + i][1] = 0.5f + 0.5f * sinf(a);
            }
        }
    }
    mesh_uv_changed(m);
}

// ---------------------------------------------------------------------------------------------------------------------
// UV-space islands and the UV Editor's island tools
// ---------------------------------------------------------------------------------------------------------------------

// Per edge: the UV map is cut there (manifold edge, both faces in the mask, different UVs on the two sides).
static uint8_t* uv_cuts(const Topo* t, const uint8_t* mask) {
    const Mesh* m = t->m;
    uint8_t* cut = calloc(m->edge_count ? m->edge_count : 1, 1);
    if (!cut) return NULL;
    for (uint32_t e = 0; e < m->edge_count; e++) {
        if (t->edge_start[e + 1] - t->edge_start[e] != 2) continue;
        uint32_t l1 = t->edge_loops[t->edge_start[e]], l2 = t->edge_loops[t->edge_start[e] + 1];
        if (!mask[t->loop_face[l1]] || !mask[t->loop_face[l2]]) continue;
        uint32_t c1[2], c2[2];
        edge_corners(t, l1, l2, c1, c2);
        cut[e] = !uv_equal(m->uv[c1[0]], m->uv[c2[0]]) || !uv_equal(m->uv[c1[1]], m->uv[c2[1]]);
    }
    return cut;
}

static uint8_t* mask_from_bools(const Mesh* m, const bool* face_mask_in) {
    uint8_t* mask = malloc(m->face_count ? m->face_count : 1);
    if (!mask) return NULL;
    for (uint32_t f = 0; f < m->face_count; f++) mask[f] = face_mask_in ? face_mask_in[f] : 1;
    return mask;
}

int uv_islands(const Mesh* m, const bool* face_mask_in, int* face_island) {
    Topo t;
    if (!topo_init(&t, m)) return 0;
    uint8_t* mask = mask_from_bools(m, face_mask_in);
    uint8_t* cut = mask ? uv_cuts(&t, mask) : NULL;
    int n = mask && cut ? face_islands(&t, mask, cut, face_island) : 0;
    free(mask);
    free(cut);
    topo_free(&t);
    return n < 0 ? 0 : n;
}

// Islands of the masked faces; with only_selected_uv, those without a selected UV are dropped.
static bool editor_islands(const Mesh* m, const bool* face_mask_in, bool only_selected_uv, Islands* is) {
    int* id = malloc(sizeof *id * (m->face_count ? m->face_count : 1));
    if (!id) return false;
    int n = uv_islands(m, face_mask_in, id);
    if (only_selected_uv && n > 0) {
        bool* keep = calloc((size_t)n, sizeof *keep);
        int* remap = malloc(sizeof *remap * (size_t)n);
        if (!keep || !remap) {
            free(keep);
            free(remap);
            free(id);
            return false;
        }
        for (uint32_t f = 0; f < m->face_count; f++) {
            if (id[f] < 0) continue;
            for (uint32_t i = 0; i < m->face_size[f]; i++)
                if (m->lflag[m->face_start[f] + i] & MESH_LOOP_UV_SELECT) keep[id[f]] = true;
        }
        int k = 0;
        for (int i = 0; i < n; i++) remap[i] = keep[i] ? k++ : -1;
        for (uint32_t f = 0; f < m->face_count; f++)
            if (id[f] >= 0) id[f] = remap[id[f]];
        n = k;
        free(keep);
        free(remap);
    }
    bool ok = islands_from_ids(m, id, n, is);
    free(id);
    return ok;
}

void uv_pack(Mesh* m, const bool* face_mask_in, bool only_selected_uv, float margin, bool rotate) {
    uv_pack_tile(m, face_mask_in, only_selected_uv, margin, rotate, 0, 0);
}

void uv_pack_tile(Mesh* m, const bool* face_mask_in, bool only_selected_uv, float margin, bool rotate, int tx, int ty) {
    Islands is;
    if (!editor_islands(m, face_mask_in, only_selected_uv, &is)) return;
    islands_pack(m, &is, margin, rotate);
    if (tx || ty) // into the tile: the packed islands move by whole tiles (the pinned ones stayed where they were)
        for (int i = 0; i < is.n; i++) {
            if (is.fixed && is.fixed[i]) continue;
            for (uint32_t k = is.start[i]; k < is.start[i + 1]; k++) {
                uint32_t f = is.faces[k];
                for (uint32_t c = 0; c < m->face_size[f]; c++) {
                    m->uv[m->face_start[f] + c][0] += (float)tx;
                    m->uv[m->face_start[f] + c][1] += (float)ty;
                }
            }
        }
    islands_free(&is);
    mesh_uv_changed(m);
}

int uv_closest_tile(const Mesh* m, const bool* face_mask_in, bool only_selected_uv, const int* tiles, int count, int grid_x,
                    int grid_y) {
    Islands is;
    if (!m->uv || !editor_islands(m, face_mask_in, only_selected_uv, &is)) return 1001;
    float lo[2] = { 1e30f, 1e30f }, hi[2] = { -1e30f, -1e30f };
    for (uint32_t k = 0; k < is.start[is.n]; k++) {
        uint32_t f = is.faces[k];
        for (uint32_t c = 0; c < m->face_size[f]; c++)
            for (int a = 0; a < 2; a++) {
                float v = m->uv[m->face_start[f] + c][a];
                if (v < lo[a]) lo[a] = v;
                if (v > hi[a]) hi[a] = v;
            }
    }
    islands_free(&is);
    if (lo[0] > hi[0]) return 1001;
    float cx = 0.5f * (lo[0] + hi[0]), cy = 0.5f * (lo[1] + hi[1]);
    int best = 1001;
    float best_d = 1e30f;
    int n = count > 0 && tiles ? count : (grid_x < 1 ? 1 : grid_x) * (grid_y < 1 ? 1 : grid_y);
    for (int i = 0; i < n; i++) {
        int gx = grid_x < 1 ? 1 : (grid_x > 10 ? 10 : grid_x);
        int tile = count > 0 && tiles ? tiles[i] : 1001 + i % gx + 10 * (i / gx);
        if (tile < 1001 || tile > 2000) continue;
        float dx = cx - ((float)((tile - 1001) % 10) + 0.5f), dy = cy - ((float)((tile - 1001) / 10) + 0.5f);
        float d = dx * dx + dy * dy;
        if (d < best_d) {
            best_d = d;
            best = tile;
        }
    }
    return best;
}

void uv_average_scale(Mesh* m, const bool* face_mask_in, bool only_selected_uv) {
    Islands is;
    if (!editor_islands(m, face_mask_in, only_selected_uv, &is)) return;
    islands_average_scale(m, &is);
    islands_free(&is);
    mesh_uv_changed(m);
}

int uv_live_unwrap(Mesh* m, const bool* face_mask_in, const uint32_t* moved, uint32_t n_moved, int method, int iterations) {
    Topo t;
    if (!m->face_count || !m->uv || !m->lflag || !topo_init(&t, m)) return 0;
    uint8_t* mask = mask_from_bools(m, face_mask_in);
    uint8_t* seams = seam_cuts(m);
    uint8_t* cut = mask ? uv_cuts(&t, mask) : NULL;
    int* id = malloc(sizeof *id * m->face_count);
    uint8_t* want = NULL;
    Islands is = { 0 };
    int redone = 0;
    if (!mask || !seams || !cut || !id) goto done;
    for (uint32_t e = 0; e < m->edge_count; e++) cut[e] = (uint8_t)(cut[e] || seams[e]);
    int n = face_islands(&t, mask, cut, id);
    if (n <= 0 || !islands_from_ids(m, id, n, &is)) goto done;
    want = calloc((size_t)n, 1);
    if (!want) goto done;
    for (uint32_t i = 0; moved && i < n_moved; i++) {
        uint32_t l = moved[i];
        if (l >= m->loop_count || !(m->lflag[l] & MESH_LOOP_UV_PIN)) continue;
        int isl = id[t.loop_face[l]];
        if (isl >= 0) want[isl] = 1;
    }
    for (int i = 0; i < n; i++) {
        if (moved && !want[i]) continue;
        Chart c;
        if (!chart_build(&t, is.faces + is.start[i], is.start[i + 1] - is.start[i], cut, NULL, true, &c)) break;
        uint32_t pins = 0;
        for (uint32_t v = 0; v < c.nv; v++) pins += c.pin[v];
        c.threads = tl_cpu_count();
        if (pins && chart_flatten(&c, method, iterations)) {
            chart_write(m, &c);
            redone++;
        }
        chart_free(&c);
    }
    if (redone) mesh_uv_changed(m);
done:
    islands_free(&is);
    free(want);
    free(mask);
    free(seams);
    free(cut);
    free(id);
    topo_free(&t);
    return redone;
}

void uv_minimize_stretch(Mesh* m, const bool* face_mask_in, int iterations) {
    Topo t;
    if (!topo_init(&t, m)) return;
    Islands is = { 0 };
    uint8_t* mask = mask_from_bools(m, face_mask_in);
    uint8_t* cut = mask ? uv_cuts(&t, mask) : NULL;
    if (!cut || !editor_islands(m, face_mask_in, true, &is)) goto done;
    for (int i = 0; i < is.n; i++) {
        Chart c;
        if (!chart_build(&t, is.faces + is.start[i], is.start[i + 1] - is.start[i], cut, NULL, true, &c)) break;
        c.threads = tl_cpu_count();
        double before_area = 0.0, after_area = 0.0, cx0 = 0, cy0 = 0, cx1 = 0, cy1 = 0;
        bool pinned = false;
        for (uint32_t k = 0; k < c.nl; k++) { // start from the current UVs
            c.uv[c.loop_v[k]][0] = m->uv[c.loop[k]][0];
            c.uv[c.loop_v[k]][1] = m->uv[c.loop[k]][1];
        }
        for (uint32_t v = 0; v < c.nv; v++) {
            pinned |= c.pin[v] != 0;
            cx0 += c.uv[v][0];
            cy0 += c.uv[v][1];
        }
        for (uint32_t f = 0; f < c.nf; f++) before_area += fabs(face_uv_area(m, c.faces[f]));
        chart_arap(&c, iterations);
        if (!pinned && c.nv) { // same size and place as before: only the shape relaxes
            for (uint32_t tt = 0; tt < c.nt; tt++) {
                const double *a = c.uv[c.tri[tt][0]], *b = c.uv[c.tri[tt][1]], *d = c.uv[c.tri[tt][2]];
                after_area += fabs(0.5 * ((b[0] - a[0]) * (d[1] - a[1]) - (b[1] - a[1]) * (d[0] - a[0])));
            }
            for (uint32_t v = 0; v < c.nv; v++) {
                cx1 += c.uv[v][0];
                cy1 += c.uv[v][1];
            }
            double s = after_area > 0.0 ? sqrt(before_area / after_area) : 1.0;
            cx0 /= c.nv;
            cy0 /= c.nv;
            cx1 /= c.nv;
            cy1 /= c.nv;
            for (uint32_t v = 0; v < c.nv; v++) {
                c.uv[v][0] = cx0 + (c.uv[v][0] - cx1) * s;
                c.uv[v][1] = cy0 + (c.uv[v][1] - cy1) * s;
            }
        }
        chart_write(m, &c);
        chart_free(&c);
    }
    mesh_uv_changed(m);
done:
    islands_free(&is);
    free(mask);
    free(cut);
    topo_free(&t);
}

uint32_t uv_seams_from_islands(Mesh* m, bool selected_only) {
    Topo t;
    if (!topo_init(&t, m)) return 0;
    uint8_t* mask = face_mask(m, selected_only);
    uint8_t* cut = mask ? uv_cuts(&t, mask) : NULL;
    uint32_t n = 0;
    for (uint32_t e = 0; cut && e < m->edge_count; e++)
        if (cut[e] && !mesh_edge_seam(m, e)) {
            m->eflag[e] |= MESH_EDGE_SEAM;
            n++;
        }
    if (n) m->overlay_dirty = true;
    free(mask);
    free(cut);
    topo_free(&t);
    return n;
}

// ---------------------------------------------------------------------------------------------------------------------
// Stretch display and quality
// ---------------------------------------------------------------------------------------------------------------------

static float corner_angle3(vec3 a, vec3 b, vec3 c) { // at b
    vec3 u = v3_norm(v3_sub(a, b)), v = v3_norm(v3_sub(c, b));
    return acosf(clampf(v3_dot(u, v), -1.0f, 1.0f));
}

static float corner_angle2(const float* a, const float* b, const float* c) {
    float ux = a[0] - b[0], uy = a[1] - b[1], vx = c[0] - b[0], vy = c[1] - b[1];
    float lu = sqrtf(ux * ux + uy * uy), lv = sqrtf(vx * vx + vy * vy);
    if (lu < 1e-12f || lv < 1e-12f) return 0.0f;
    return acosf(clampf((ux * vx + uy * vy) / (lu * lv), -1.0f, 1.0f));
}

void uv_face_stretch(const Mesh* m, bool area, float* out) {
    double sum3 = 0.0, sumuv = 0.0;
    if (area)
        for (uint32_t f = 0; f < m->face_count; f++) {
            sum3 += face_area3d(m, f);
            sumuv += fabs(face_uv_area(m, f));
        }
    double ratio = sum3 > 0.0 && sumuv > 0.0 ? sumuv / sum3 : 1.0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s = m->face_start[f], n = m->face_size[f];
        if (area) {
            double a3 = face_area3d(m, f), auv = fabs(face_uv_area(m, f));
            if (a3 <= 1e-20) {
                out[f] = 0.0f;
                continue;
            }
            double r = auv / (a3 * ratio);
            out[f] = r <= 1e-12 ? 1.0f : (float)(1.0 - (r < 1.0 ? r : 1.0 / r));
        } else {
            float d = 0.0f;
            for (uint32_t i = 0; i < n; i++) {
                uint32_t a = s + (i + n - 1) % n, b = s + i, c = s + (i + 1) % n;
                float a3 = corner_angle3(m->co[m->loops[a]], m->co[m->loops[b]], m->co[m->loops[c]]);
                float a2 = corner_angle2(m->uv[a], m->uv[b], m->uv[c]);
                d += fabsf(a3 - a2);
            }
            out[f] = clampf(d / (float)n / (TL_PI * 0.5f), 0.0f, 1.0f);
        }
    }
}

float uv_distortion(const Mesh* m, const bool* mask, int* flipped) {
    double sum3 = 0.0, sumuv = 0.0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (mask && !mask[f]) continue;
        sum3 += face_area3d(m, f);
        sumuv += fabs(face_uv_area(m, f));
    }
    int flips = 0;
    if (sum3 <= 0.0 || sumuv <= 0.0) {
        if (flipped) *flipped = 0;
        return 0.0f;
    }
    double k = sqrt(sum3 / sumuv), total = 0.0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (mask && !mask[f]) continue;
        uint32_t s = m->face_start[f], n = m->face_size[f];
        for (uint32_t i = 1; i + 1 < n; i++) {
            uint32_t ls[3] = { s, s + i, s + i + 1 };
            vec3 p0 = m->co[m->loops[ls[0]]], p1 = m->co[m->loops[ls[1]]], p2 = m->co[m->loops[ls[2]]];
            vec3 e1 = v3_sub(p1, p0), e2 = v3_sub(p2, p0), nn = v3_cross(e1, e2);
            double a = 0.5 * v3_len(nn), l1 = v3_len(e1);
            if (a < 1e-14 || l1 < 1e-9) continue;
            vec3 x = v3_scale(e1, (float)(1.0 / l1)), y = v3_cross(v3_norm(nn), x);
            double q[6] = { 0, 0, l1, 0, v3_dot(e2, x), v3_dot(e2, y) };
            double u[3][2];
            for (int j = 0; j < 3; j++) {
                u[j][0] = m->uv[ls[j]][0];
                u[j][1] = m->uv[ls[j]][1];
            }
            double s1, s2;
            bool flip;
            tri_sigmas(q, u[0], u[1], u[2], k, &s1, &s2, &flip);
            if (flip) {
                flips++;
                continue;
            }
            s1 = fmax(s1, 1e-4);
            s2 = fmax(s2, 1e-4);
            total += a * fmin((s1 * s1 + s2 * s2 + 1.0 / (s1 * s1) + 1.0 / (s2 * s2)) * 0.25 - 1.0, 10.0);
        }
    }
    if (flipped) *flipped = flips;
    return (float)(total / sum3);
}

// ---------------------------------------------------------------------------------------------------------------------
// Smart UV Project
// ---------------------------------------------------------------------------------------------------------------------

typedef struct AreaIdx {
    float a;
    uint32_t f;
} AreaIdx;

static int cmp_area_desc(const void* x, const void* y) {
    const AreaIdx* a = x;
    const AreaIdx* b = y;
    return a->a > b->a ? -1 : (a->a < b->a ? 1 : (a->f < b->f ? -1 : (a->f > b->f ? 1 : 0)));
}

static void plane_axes(vec3 n, vec3* ax, vec3* ay) {
    vec3 helper = fabsf(n.z) < 0.9f ? v3(0, 0, 1) : v3(1, 0, 0);
    *ax = v3_norm(v3_cross(helper, n));
    *ay = v3_cross(n, *ax);
}

bool uv_smart_project(Mesh* m, float angle_limit, float margin, bool selected_only, UvResult* r) {
    double t0 = tl_time_seconds();
    if (r) memset(r, 0, sizeof *r);
    Topo t;
    if (!m->face_count || !topo_init(&t, m)) return false;
    uint8_t* mask = face_mask(m, selected_only);
    AreaIdx* order = malloc(sizeof *order * m->face_count);
    int* best = malloc(sizeof *best * m->face_count);
    int* id = malloc(sizeof *id * m->face_count);
    uint8_t* same = malloc(m->edge_count ? m->edge_count : 1); // per edge: both faces project the same way
    enum { MAX_DIRS = 256 };
    vec3 dirs[MAX_DIRS];
    int nd = 0;
    Islands is = { 0 };
    bool ok = false;
    if (!mask || !order || !best || !id || !same) goto done;
    uint32_t nf = 0;
    for (uint32_t f = 0; f < m->face_count; f++)
        if (mask[f] && t.fa[f] > 0.0f) order[nf++] = (AreaIdx){ t.fa[f], f };
    if (!nf) goto done;
    qsort(order, nf, sizeof *order, cmp_area_desc);
    // Directions: start with the biggest face, add the face least covered until every face is within the limit.
    float cos_limit = cosf(TL_DEG2RAD(clampf(angle_limit, 1.0f, 89.0f)));
    dirs[nd++] = t.fn[order[0].f];
    for (;;) {
        float worst = 2.0f;
        uint32_t wf = 0;
        for (uint32_t i = 0; i < nf; i++) {
            vec3 n = t.fn[order[i].f];
            float b = -2.0f;
            for (int d = 0; d < nd; d++) b = fmaxf(b, v3_dot(n, dirs[d]));
            if (b < worst) {
                worst = b;
                wf = order[i].f;
            }
        }
        if (worst >= cos_limit || nd >= MAX_DIRS) break;
        dirs[nd++] = t.fn[wf];
    }
    // A few rounds of averaging each direction over its faces (area-weighted), like k-means.
    for (int round = 0; round < 3; round++) {
        vec3 sum[MAX_DIRS];
        for (int d = 0; d < nd; d++) sum[d] = v3(0, 0, 0);
        for (uint32_t i = 0; i < nf; i++) {
            uint32_t f = order[i].f;
            int b = 0;
            for (int d = 1; d < nd; d++)
                if (v3_dot(t.fn[f], dirs[d]) > v3_dot(t.fn[f], dirs[b])) b = d;
            sum[b] = v3_add(sum[b], v3_scale(t.fn[f], t.fa[f]));
        }
        for (int d = 0; d < nd; d++)
            if (v3_len(sum[d]) > 1e-12f) dirs[d] = v3_norm(sum[d]);
    }
    for (uint32_t f = 0; f < m->face_count; f++) {
        best[f] = -1;
        if (!mask[f]) continue;
        int b = 0;
        for (int d = 1; d < nd; d++)
            if (v3_dot(t.fn[f], dirs[d]) > v3_dot(t.fn[f], dirs[b])) b = d;
        best[f] = b;
    }
    for (uint32_t e = 0; e < m->edge_count; e++) {
        same[e] = 0;
        if (t.edge_start[e + 1] - t.edge_start[e] != 2) continue;
        uint32_t a = t.loop_face[t.edge_loops[t.edge_start[e]]], b = t.loop_face[t.edge_loops[t.edge_start[e] + 1]];
        same[e] = best[a] >= 0 && best[a] == best[b];
    }
    for (uint32_t e = 0; e < m->edge_count; e++) same[e] = !same[e]; // as cuts
    int n = face_islands(&t, mask, same, id);
    if (n <= 0 || !islands_from_ids(m, id, n, &is)) goto done;
    for (int i = 0; i < n; i++) {
        vec3 ax, ay;
        plane_axes(dirs[best[is.faces[is.start[i]]]], &ax, &ay);
        for (uint32_t k = is.start[i]; k < is.start[i + 1]; k++) {
            uint32_t f = is.faces[k];
            for (uint32_t j = 0; j < m->face_size[f]; j++) {
                uint32_t l = m->face_start[f] + j;
                m->uv[l][0] = v3_dot(m->co[m->loops[l]], ax);
                m->uv[l][1] = v3_dot(m->co[m->loops[l]], ay);
            }
        }
    }
    islands_pack(m, &is, margin, true);
    mesh_uv_changed(m);
    if (r) {
        r->islands = n;
        for (uint32_t f = 0; f < m->face_count; f++) r->faces += mask[f] ? 1 : 0;
    }
    finish_result(m, mask, r, t0);
    ok = true;
done:
    islands_free(&is);
    free(mask);
    free(order);
    free(best);
    free(id);
    free(same);
    topo_free(&t);
    return ok;
}

// ---------------------------------------------------------------------------------------------------------------------
// Straightening: an island of quads laid out as rectangles (Blender's Follow Active Quads, Length Average)
// ---------------------------------------------------------------------------------------------------------------------

// Lays the chart's quads out from its biggest one: across each edge the next quad continues the rectangle, its side as
// long as the average of the edge ring it belongs to. False when the chart has other polygons or is disconnected.
static bool chart_follow_quads(const Topo* t, Chart* c, const uint8_t* cut) {
    const Mesh* m = t->m;
    for (uint32_t i = 0; i < c->nf; i++)
        if (m->face_size[c->faces[i]] != 4) return false;
    if (c->nf == 0) return false;
    Map64 fidx = { 0 }, eidx = { 0 };
    uint32_t* ring = malloc(sizeof *ring * c->nf * 4);
    double* ring_len = calloc((size_t)c->nf * 4, sizeof *ring_len);
    uint32_t* ring_cnt = calloc((size_t)c->nf * 4, sizeof *ring_cnt);
    uint8_t* placed = calloc(c->nv, 1);
    uint8_t* done = calloc(c->nf, 1);
    uint32_t* queue = malloc(sizeof *queue * c->nf);
    bool ok = false;
    if (!ring || !ring_len || !ring_cnt || !placed || !done || !queue || !map_init(&fidx, c->nf) ||
        !map_init(&eidx, c->nf * 4))
        goto out;
    uint32_t ne = 0;
    for (uint32_t i = 0; i < c->nf; i++) {
        bool added;
        uint32_t* v = map_get_or_add(&fidx, c->faces[i], &added);
        if (!v) goto out;
        *v = i;
        for (int k = 0; k < 4; k++) {
            uint32_t e = t->loop_edge[m->face_start[c->faces[i]] + k];
            uint32_t* x = map_get_or_add(&eidx, e, &added);
            if (!x) goto out;
            if (added) {
                *x = ne;
                ring[ne] = ne;
                ne++;
            }
        }
    }
    for (uint32_t i = 0; i < c->nf; i++) { // opposite sides of a quad are in one ring
        uint32_t s = m->face_start[c->faces[i]];
        for (int k = 0; k < 2; k++) {
            uint32_t a = *map_get(&eidx, t->loop_edge[s + k]), b = *map_get(&eidx, t->loop_edge[s + k + 2]);
            uf_union(ring, a, b);
        }
    }
    for (uint32_t i = 0; i < c->nf; i++) {
        uint32_t s = m->face_start[c->faces[i]];
        for (int k = 0; k < 4; k++) {
            uint32_t e = t->loop_edge[s + k], le = *map_get(&eidx, e), root = uf_find(ring, le);
            ring_len[root] += edge_length(m, e) * 0.5; // each edge is seen from both of its quads (or once)
            ring_cnt[root]++;
        }
    }
    // Chart loop offset of each face: faces are in order, 4 loops each.
    uint32_t seed = 0;
    double big = -1.0;
    for (uint32_t i = 0; i < c->nf; i++)
        if (t->fa[c->faces[i]] > big) {
            big = t->fa[c->faces[i]];
            seed = i;
        }
#define RING_LEN(e) (ring_len[uf_find(ring, *map_get(&eidx, (e)))] * 2.0 / ring_cnt[uf_find(ring, *map_get(&eidx, (e)))])
    {
        const uint32_t* lv = c->loop_v + seed * 4;
        uint32_t s = m->face_start[c->faces[seed]];
        double w = RING_LEN(t->loop_edge[s]), h = RING_LEN(t->loop_edge[s + 1]);
        double pos[4][2] = { { 0, 0 }, { w, 0 }, { w, h }, { 0, h } };
        for (int k = 0; k < 4; k++) {
            c->uv[lv[k]][0] = pos[k][0];
            c->uv[lv[k]][1] = pos[k][1];
            placed[lv[k]] = 1;
        }
    }
    uint32_t qh = 0, qt = 0;
    queue[qt++] = seed;
    done[seed] = 1;
    while (qh < qt) {
        uint32_t fi = queue[qh++], f = c->faces[fi], s = m->face_start[f];
        const uint32_t* lv = c->loop_v + fi * 4;
        double cx = 0, cy = 0;
        for (int k = 0; k < 4; k++) {
            cx += c->uv[lv[k]][0] * 0.25;
            cy += c->uv[lv[k]][1] * 0.25;
        }
        for (int k = 0; k < 4; k++) {
            uint32_t l = s + k, e = t->loop_edge[l];
            if (cut && cut[e]) continue;
            uint32_t o = edge_other(t, e, l);
            if (o == UINT32_MAX) continue;
            const uint32_t* gi = map_get(&fidx, t->loop_face[o]);
            if (!gi || done[*gi]) continue;
            uint32_t g = *gi, gs = m->face_start[c->faces[g]];
            const uint32_t* gv = c->loop_v + g * 4;
            uint32_t A = lv[k], B = lv[(k + 1) % 4];
            int pa = -1, pb = -1;
            for (int j = 0; j < 4; j++) {
                if (gv[j] == A) pa = j;
                if (gv[j] == B) pb = j;
            }
            if (pa < 0 || pb < 0) continue; // the corners are not shared: leave it to another path
            uint32_t D, C, ead;
            if (pb == (pa + 1) % 4) {
                D = gv[(pa + 3) % 4];
                C = gv[(pb + 1) % 4];
                ead = t->loop_edge[gs + (pa + 3) % 4];
            } else if (pa == (pb + 1) % 4) {
                D = gv[(pa + 1) % 4];
                C = gv[(pb + 3) % 4];
                ead = t->loop_edge[gs + pa];
            } else {
                continue;
            }
            double ex = c->uv[B][0] - c->uv[A][0], ey = c->uv[B][1] - c->uv[A][1], el = sqrt(ex * ex + ey * ey);
            if (el < 1e-12) continue;
            double px = -ey / el, py = ex / el;
            if (px * (cx - c->uv[A][0]) + py * (cy - c->uv[A][1]) > 0.0) {
                px = -px;
                py = -py;
            }
            double L = RING_LEN(ead);
            if (!placed[D]) {
                c->uv[D][0] = c->uv[A][0] + px * L;
                c->uv[D][1] = c->uv[A][1] + py * L;
                placed[D] = 1;
            }
            if (!placed[C]) {
                c->uv[C][0] = c->uv[B][0] + px * L;
                c->uv[C][1] = c->uv[B][1] + py * L;
                placed[C] = 1;
            }
            done[g] = 1;
            queue[qt++] = g;
        }
    }
#undef RING_LEN
    ok = qt == c->nf;
    for (uint32_t v = 0; ok && v < c->nv; v++) ok = placed[v] != 0;
out:
    map_free(&fidx);
    map_free(&eidx);
    free(ring);
    free(ring_len);
    free(ring_cnt);
    free(placed);
    free(done);
    free(queue);
    return ok;
}

// Replaces the chart's UVs by the straightened layout when it is clean and stretches it at most a little more.
static bool chart_try_straighten(const Topo* t, Chart* c, const uint8_t* cut) {
    double(*keep)[2] = malloc(sizeof *keep * (c->nv ? c->nv : 1));
    if (!keep) return false;
    memcpy(keep, c->uv, sizeof *keep * c->nv);
    int f0 = 0, f1 = 0;
    double d0 = chart_distortion(c, &f0);
    bool use = false;
    if (chart_follow_quads(t, c, cut)) {
        double d1 = chart_distortion(c, &f1);
        use = f1 == 0 && d1 <= d0 * 1.25 + 0.02 && !chart_overlaps(c);
    }
    if (!use) memcpy(c->uv, keep, sizeof *keep * c->nv);
    free(keep);
    return use;
}

// ---------------------------------------------------------------------------------------------------------------------
// Automatic unwrap: where to cut
// ---------------------------------------------------------------------------------------------------------------------

typedef struct AutoChart {
    uint32_t* f;
    uint32_t nf, cap;
    uint32_t ver;  // bumped when it grows (failed merges are remembered per version)
    bool alive;
    double area;
    double dist;   // stretch of its last flattening
} AutoChart;

typedef struct Eval Eval;

typedef struct Auto {
    Mesh* m;
    Topo t;
    const UvAutoOptions* o;
    uint8_t* in;    // per face: being unwrapped
    uint8_t* lock;  // per edge: kept seam (always a cut, never merged across)
    uint8_t* sharp; // per edge: crease sharper than the option
    uint8_t* cut;   // per edge: cut inside a chart (locked seams, and the cuts that open closed parts and tubes)
    float* cost;    // per edge: price of cutting there (length, cheaper in creases and out of sight)
    int* chart_of;  // per face
    AutoChart* ch;
    int nch, cap;
    Eval* ev;       // evaluators: [0] for this thread, the rest for the worker threads
    int nev, maxev; // initialized, at most (threads)
} Auto;

// One evaluation of a chart at a time (auto_eval), on any thread: it reads the shared state (Auto, its cuts) and
// keeps what it adds to itself, a cut overlay its caller commits (eval_commit) or drops.
struct Eval {
    const Auto* A;
    Topo t;          // the mesh's topology with this evaluator's own chart-building scratch
    uint8_t* cut;    // per edge: cuts added by the evaluation (on top of A->cut)
    uint32_t* added; // their list
    uint32_t nadded, added_cap;
    int threads;     // its factorizations may use this many threads
};

static bool eval_init(Eval* E, const Auto* A) {
    memset(E, 0, sizeof *E);
    E->A = A;
    E->t = A->t;
    const Mesh* m = A->m;
    uint32_t nl = m->loop_count ? m->loop_count : 1, nf = m->face_count ? m->face_count : 1;
    E->t.uf = malloc(sizeof *E->t.uf * nl);
    E->t.fmark = calloc(nf, sizeof *E->t.fmark);
    E->t.vmark = calloc(nl, sizeof *E->t.vmark);
    E->t.vid = malloc(sizeof *E->t.vid * nl);
    E->t.stamp = 0;
    E->threads = 1;
    E->cut = calloc(m->edge_count ? m->edge_count : 1, 1);
    return E->t.uf && E->t.fmark && E->t.vmark && E->t.vid && E->cut;
}

static void eval_free(Eval* E) {
    free(E->t.uf);
    free(E->t.fmark);
    free(E->t.vmark);
    free(E->t.vid);
    free(E->cut);
    free(E->added);
    memset(E, 0, sizeof *E);
}

static bool eval_add_cut(Eval* E, uint32_t e) {
    if (E->A->cut[e] || E->cut[e]) return true;
    if (E->nadded + 1 > E->added_cap) {
        uint32_t cap = E->added_cap ? E->added_cap * 2 : 64;
        uint32_t* a = realloc(E->added, sizeof *a * cap);
        if (!a) return false;
        E->added = a;
        E->added_cap = cap;
    }
    E->added[E->nadded++] = e;
    E->cut[e] = 1;
    return true;
}

// Drops the evaluation's cuts.
static void eval_discard(Eval* E) {
    for (uint32_t i = 0; i < E->nadded; i++) E->cut[E->added[i]] = 0;
    E->nadded = 0;
}

// Makes the evaluation's cuts the chart's (A->cut); the list stays readable until the next evaluation.
static void eval_commit(Eval* E, Auto* A) {
    for (uint32_t i = 0; i < E->nadded; i++) {
        A->cut[E->added[i]] = 1;
        E->cut[E->added[i]] = 0;
    }
}

static int auto_new_chart(Auto* A) {
    if (A->nch + 1 > A->cap) {
        int cap = A->cap ? A->cap * 2 : 64;
        AutoChart* c = realloc(A->ch, sizeof *c * (size_t)cap);
        if (!c) return -1;
        A->ch = c;
        A->cap = cap;
    }
    memset(&A->ch[A->nch], 0, sizeof A->ch[A->nch]);
    A->ch[A->nch].alive = true;
    return A->nch++;
}

static bool auto_chart_add(Auto* A, int c, uint32_t f) {
    AutoChart* ch = &A->ch[c];
    if (ch->nf + 1 > ch->cap) {
        uint32_t cap = ch->cap ? ch->cap * 2 : 16;
        uint32_t* nf = realloc(ch->f, sizeof *nf * cap);
        if (!nf) return false;
        ch->f = nf;
        ch->cap = cap;
    }
    ch->f[ch->nf++] = f;
    ch->area += A->t.fa[f];
    A->chart_of[f] = c;
    return true;
}

// Chart topology: its polygon edges between chart vertices, the boundary loops, and per vertex its loop (-1 inside).
typedef struct ChartTopo {
    uint32_t ne;           // unique edges
    uint32_t nb;           // boundary loops
    int chi;               // Euler characteristic V - E + F
    int* vloop;            // per chart vertex
    // Adjacency for shortest paths (both directions of every edge)
    uint32_t* adj_start;   // nv + 1
    uint32_t* adj_v;
    uint32_t* adj_e;       // mesh edge
    uint8_t* adj_border;   // the edge is on the chart's boundary
} ChartTopo;

static void ctopo_free(ChartTopo* ct) {
    free(ct->vloop);
    free(ct->adj_start);
    free(ct->adj_v);
    free(ct->adj_e);
    free(ct->adj_border);
    memset(ct, 0, sizeof *ct);
}

static bool chart_topology(const Auto* A, const Chart* c, ChartTopo* ct) {
    const Mesh* m = A->m;
    memset(ct, 0, sizeof *ct);
    Map64 h;
    if (!map_init(&h, c->nl)) return false;
    uint32_t* ue_a = malloc(sizeof *ue_a * c->nl); // unique edges: ends, count, mesh edge, a boundary direction
    uint32_t* ue_b = malloc(sizeof *ue_b * c->nl);
    uint32_t* ue_n = calloc(c->nl, sizeof *ue_n);
    uint32_t* ue_e = malloc(sizeof *ue_e * c->nl);
    uint32_t* succ = malloc(sizeof *succ * c->nv);
    ct->vloop = malloc(sizeof *ct->vloop * c->nv);
    ct->adj_start = calloc((size_t)c->nv + 1, sizeof *ct->adj_start);
    bool ok = false;
    if (!ue_a || !ue_b || !ue_n || !ue_e || !succ || !ct->vloop || !ct->adj_start) goto out;
    uint32_t li = 0;
    for (uint32_t i = 0; i < c->nf; i++) {
        uint32_t n = m->face_size[c->faces[i]];
        for (uint32_t k = 0; k < n; k++) {
            uint32_t a = c->loop_v[li + k], b = c->loop_v[li + (k + 1) % n];
            bool added;
            uint32_t* slot = map_get_or_add(&h, pair_key(a, b), &added);
            if (!slot) goto out;
            if (added) {
                *slot = ct->ne;
                ue_a[ct->ne] = a; // direction of the first face (the boundary's, when it stays alone)
                ue_b[ct->ne] = b;
                ue_e[ct->ne] = A->t.loop_edge[c->loop[li + k]];
                ct->ne++;
            }
            ue_n[*slot]++;
        }
        li += n;
    }
    for (uint32_t v = 0; v < c->nv; v++) {
        succ[v] = UINT32_MAX;
        ct->vloop[v] = -1;
    }
    for (uint32_t e = 0; e < ct->ne; e++)
        if (ue_n[e] == 1) succ[ue_a[e]] = ue_b[e];
    for (uint32_t v = 0; v < c->nv; v++) { // follow each boundary loop once
        if (succ[v] == UINT32_MAX || ct->vloop[v] >= 0) continue;
        uint32_t x = v, guard = 0;
        while (x != UINT32_MAX && ct->vloop[x] < 0 && guard++ <= c->nv) {
            ct->vloop[x] = (int)ct->nb;
            x = succ[x];
        }
        ct->nb++;
    }
    ct->chi = (int)c->nv - (int)ct->ne + (int)c->nf;
    for (uint32_t e = 0; e < ct->ne; e++) {
        ct->adj_start[ue_a[e] + 1]++;
        ct->adj_start[ue_b[e] + 1]++;
    }
    for (uint32_t v = 0; v < c->nv; v++) ct->adj_start[v + 1] += ct->adj_start[v];
    uint32_t total = ct->adj_start[c->nv];
    ct->adj_v = malloc(sizeof *ct->adj_v * (total ? total : 1));
    ct->adj_e = malloc(sizeof *ct->adj_e * (total ? total : 1));
    ct->adj_border = malloc(total ? total : 1);
    uint32_t* fill = malloc(sizeof *fill * (c->nv ? c->nv : 1));
    if (!ct->adj_v || !ct->adj_e || !ct->adj_border || !fill) {
        free(fill);
        goto out;
    }
    memcpy(fill, ct->adj_start, sizeof *fill * c->nv);
    for (uint32_t e = 0; e < ct->ne; e++)
        for (int d = 0; d < 2; d++) {
            uint32_t from = d ? ue_b[e] : ue_a[e], to = d ? ue_a[e] : ue_b[e], k = fill[from]++;
            ct->adj_v[k] = to;
            ct->adj_e[k] = ue_e[e];
            ct->adj_border[k] = ue_n[e] == 1;
        }
    free(fill);
    ok = true;
out:
    map_free(&h);
    free(ue_a);
    free(ue_b);
    free(ue_n);
    free(ue_e);
    free(succ);
    if (!ok) ctopo_free(ct);
    return ok;
}

// Price of turning at a vertex, coming along unit direction a and leaving along b: nothing straight ahead (along an
// edge loop of a quad grid), most for a sharp turn. Paths priced this way follow edge loops instead of making steps.
static double turn_price(vec3 a, vec3 b) { return 1.0 - (double)v3_dot(a, b); }

// Dijkstra over the chart's inner edges (cutting along its boundary changes nothing) from the sources, over the
// directed edges so that turns cost (TURN_WEIGHT times the chart's mean edge price per right angle). With
// to_other_loop it stops at the first boundary vertex of another loop and returns it; otherwise it returns the
// farthest vertex. dist (per vertex) gets the price of the best path there; prev_v / prev_e: the path back.
#define TURN_WEIGHT 4.0
static uint32_t chart_dijkstra(const Auto* A, const Chart* c, const ChartTopo* ct, const uint8_t* source, int src_loop,
                               bool to_other_loop, double* dist, uint32_t* prev_v, uint32_t* prev_e) {
    uint32_t ns = ct->adj_start[c->nv]; // states: directed edges (adjacency slots)
    double* sd = malloc(sizeof *sd * (ns ? ns : 1));
    uint32_t* sprev = malloc(sizeof *sprev * (ns ? ns : 1));
    uint32_t* sfrom = malloc(sizeof *sfrom * (ns ? ns : 1)); // tail vertex of each slot
    vec3* dir = malloc(sizeof *dir * (ns ? ns : 1));
    uint32_t* vbest = malloc(sizeof *vbest * (c->nv ? c->nv : 1)); // best slot arriving at each vertex
    Heap h = { 0 };
    uint32_t found = UINT32_MAX;
    if (!sd || !sprev || !sfrom || !dir || !vbest) goto out;
    double mean = 0.0;
    uint32_t inner = 0;
    for (uint32_t v = 0; v < c->nv; v++) {
        dist[v] = DBL_MAX;
        prev_v[v] = prev_e[v] = vbest[v] = UINT32_MAX;
        for (uint32_t k = ct->adj_start[v]; k < ct->adj_start[v + 1]; k++) {
            sd[k] = DBL_MAX;
            sprev[k] = UINT32_MAX;
            sfrom[k] = v;
            dir[k] = v3_norm(v3_sub(c->pos[ct->adj_v[k]], c->pos[v]));
            if (!ct->adj_border[k]) {
                mean += A->cost[ct->adj_e[k]];
                inner++;
            }
        }
    }
    double turn = TURN_WEIGHT * (inner ? mean / inner : 1.0);
    for (uint32_t v = 0; v < c->nv; v++) {
        if (!source[v]) continue;
        dist[v] = 0.0;
        for (uint32_t k = ct->adj_start[v]; k < ct->adj_start[v + 1]; k++) {
            if (ct->adj_border[k]) continue;
            double d = A->cost[ct->adj_e[k]];
            if (d < sd[k]) {
                sd[k] = d;
                if (!heap_push(&h, d, k)) goto out;
            }
        }
    }
    while (h.n) {
        HeapItem it = heap_pop(&h);
        uint32_t k = it.v, w = ct->adj_v[k];
        if (it.d > sd[k]) continue;
        if (it.d < dist[w]) {
            dist[w] = it.d;
            vbest[w] = k;
        }
        if (source[w]) continue;
        if (to_other_loop && ct->vloop[w] >= 0 && ct->vloop[w] != src_loop) {
            found = w;
            break;
        }
        for (uint32_t k2 = ct->adj_start[w]; k2 < ct->adj_start[w + 1]; k2++) {
            if (ct->adj_border[k2] || ct->adj_v[k2] == sfrom[k]) continue;
            double nd = it.d + A->cost[ct->adj_e[k2]] + turn * turn_price(dir[k], dir[k2]);
            if (nd < sd[k2]) {
                sd[k2] = nd;
                sprev[k2] = k;
                if (!heap_push(&h, nd, k2)) goto out;
            }
        }
    }
    if (!to_other_loop) {
        double far = -1.0;
        for (uint32_t v = 0; v < c->nv; v++)
            if (dist[v] < DBL_MAX && dist[v] > far) {
                far = dist[v];
                found = v;
            }
    }
    if (found != UINT32_MAX && vbest[found] != UINT32_MAX) { // the path back, as vertices and mesh edges
        uint32_t k = vbest[found];
        for (uint32_t guard = 0; k != UINT32_MAX && guard < ns; guard++) {
            uint32_t w = ct->adj_v[k];
            prev_v[w] = sfrom[k];
            prev_e[w] = ct->adj_e[k];
            k = sprev[k];
        }
    }
out:
    free(h.a);
    free(sd);
    free(sprev);
    free(sfrom);
    free(dir);
    free(vbest);
    return found;
}

static bool cut_path(Eval* E, const uint32_t* prev_v, const uint32_t* prev_e, uint32_t to) {
    for (uint32_t guard = 0; to != UINT32_MAX && prev_v[to] != UINT32_MAX && guard < 100000000u; guard++) {
        if (!eval_add_cut(E, prev_e[to])) return false;
        to = prev_v[to];
    }
    return true;
}

// Opens the chart into a disk (cuts closed parts between their two farthest points, joins extra boundary loops to the
// first one along the cheapest path), then flattens it and checks it: no mirrored triangles, no folds, stretch within
// the limit. Returns 1 when it passes (keeping its new cuts), 0 when not (undoing them), -1 without memory.
static int auto_eval(Eval* E, const uint32_t* faces, uint32_t nf, int iters, double target, double* dist_out) {
    const Auto* A = E->A;
    E->nadded = 0;
    Chart c = { 0 };
    ChartTopo ct = { 0 };
    double* dist = NULL;
    uint32_t *prev_v = NULL, *prev_e = NULL;
    uint8_t* src = NULL;
    int result = 0;
    bool disk = false;
    for (int attempt = 0; attempt < 16; attempt++) {
        chart_free(&c);
        ctopo_free(&ct);
        if (!chart_build(&E->t, faces, nf, A->cut, E->cut, false, &c) || !chart_topology(A, &c, &ct)) {
            result = -1;
            goto out;
        }
        c.threads = E->threads;
        if (ct.nb == 1 && ct.chi == 1) {
            disk = true;
            break;
        }
        if (ct.nb == 1) break; // a handle (genus): splitting the chart is simpler than finding its cut graph
        free(dist);
        free(prev_v);
        free(prev_e);
        free(src);
        dist = malloc(sizeof *dist * c.nv);
        prev_v = malloc(sizeof *prev_v * c.nv);
        prev_e = malloc(sizeof *prev_e * c.nv);
        src = calloc(c.nv, 1);
        if (!dist || !prev_v || !prev_e || !src) {
            result = -1;
            goto out;
        }
        uint32_t to;
        if (ct.nb == 0) { // closed: from the farthest point of a vertex, to the farthest point of that one
            src[0] = 1;
            uint32_t u = chart_dijkstra(A, &c, &ct, src, -1, false, dist, prev_v, prev_e);
            if (u == UINT32_MAX) break;
            memset(src, 0, c.nv);
            src[u] = 1;
            to = chart_dijkstra(A, &c, &ct, src, -1, false, dist, prev_v, prev_e);
            if (to == UINT32_MAX || to == u) break;
        } else { // more than one boundary loop: join the first to the nearest other one
            for (uint32_t v = 0; v < c.nv; v++) src[v] = ct.vloop[v] == 0;
            to = chart_dijkstra(A, &c, &ct, src, 0, true, dist, prev_v, prev_e);
            if (to == UINT32_MAX) break;
        }
        if (!cut_path(E, prev_v, prev_e, to)) {
            result = -1;
            goto out;
        }
    }
    if (!disk) goto out;
    // Too stretched: relief cuts from the most curved inner vertex (a cube's corner, a cone's tip) to the boundary,
    // along the cheapest path, a few times.
    int reliefs = nf < 2000 ? 6 : 3;
    for (int attempt = 0;; attempt++) {
        // Conformal first: when that already passes, the relaxation is not needed to decide (the final flattening
        // relaxes anyway); else relaxed, keeping the conformal map if relaxing mirrors more triangles (as
        // chart_flatten).
        if (!chart_lscm(&c)) {
            result = -1;
            goto out;
        }
        int flips = 0;
        double d = chart_distortion(&c, &flips);
        result = flips == 0 && d <= target && !chart_overlaps(&c) ? 1 : 0;
        if (!result && iters > 0) {
            double(*keep)[2] = malloc(sizeof *keep * c.nv);
            if (keep) memcpy(keep, c.uv, sizeof *keep * c.nv);
            if (!keep || !chart_arap(&c, iters)) {
                free(keep);
                result = -1;
                goto out;
            }
            int f1 = 0;
            double d1 = chart_distortion(&c, &f1);
            if (f1 <= flips) {
                flips = f1;
                d = d1;
                result = flips == 0 && d <= target && !chart_overlaps(&c) ? 1 : 0;
            } else {
                memcpy(c.uv, keep, sizeof *keep * c.nv);
            }
            free(keep);
        }
        if (dist_out) *dist_out = d;
        if (result || attempt >= reliefs) break;
        double* sum = calloc(c.nv, sizeof *sum);
        if (!sum) {
            result = -1;
            goto out;
        }
        for (uint32_t t = 0; t < c.nt; t++) {
            if (c.ta[t] <= 0.0) continue;
            const double* q = c.q[t];
            for (int k = 0; k < 3; k++) {
                int a = (k + 1) % 3, b = (k + 2) % 3;
                double ux = q[a * 2] - q[k * 2], uy = q[a * 2 + 1] - q[k * 2 + 1];
                double vx = q[b * 2] - q[k * 2], vy = q[b * 2 + 1] - q[k * 2 + 1];
                sum[c.tri[t][k]] += atan2(fabs(ux * vy - uy * vx), ux * vx + uy * vy);
            }
        }
        uint32_t worst = UINT32_MAX;
        double deficit = 0.2; // radians (~11 degrees): flatter vertices are left alone
        for (uint32_t v = 0; v < c.nv; v++)
            if (ct.vloop[v] < 0 && fabs(2.0 * TL_PI - sum[v]) > deficit) {
                deficit = fabs(2.0 * TL_PI - sum[v]);
                worst = v;
            }
        free(sum);
        if (worst == UINT32_MAX) break;
        free(dist);
        free(prev_v);
        free(prev_e);
        free(src);
        dist = malloc(sizeof *dist * c.nv);
        prev_v = malloc(sizeof *prev_v * c.nv);
        prev_e = malloc(sizeof *prev_e * c.nv);
        src = calloc(c.nv, 1);
        if (!dist || !prev_v || !prev_e || !src) {
            result = -1;
            goto out;
        }
        src[worst] = 1;
        uint32_t to = chart_dijkstra(A, &c, &ct, src, -1, true, dist, prev_v, prev_e);
        if (to == UINT32_MAX) break;
        if (!cut_path(E, prev_v, prev_e, to)) {
            result = -1;
            goto out;
        }
        chart_free(&c);
        ctopo_free(&ct);
        if (!chart_build(&E->t, faces, nf, A->cut, E->cut, false, &c) || !chart_topology(A, &c, &ct)) {
            result = -1;
            goto out;
        }
        c.threads = E->threads;
        if (ct.nb != 1 || ct.chi != 1) break; // should not happen: a cut to the boundary keeps a disk
    }
out:
    if (result != 1) eval_discard(E); // on success the caller commits the new cuts (or drops them)
    chart_free(&c);
    ctopo_free(&ct);
    free(dist);
    free(prev_v);
    free(prev_e);
    free(src);
    return result;
}

typedef struct FaceList {
    uint32_t* f;
    uint32_t n;
} FaceList;

typedef struct FaceLists {
    FaceList* l;
    int n, cap;
} FaceLists;

static bool lists_push(FaceLists* ls, uint32_t* f, uint32_t n) {
    if (ls->n + 1 > ls->cap) {
        int cap = ls->cap ? ls->cap * 2 : 16;
        FaceList* l = realloc(ls->l, sizeof *l * (size_t)cap);
        if (!l) return false;
        ls->l = l;
        ls->cap = cap;
    }
    ls->l[ls->n].f = f;
    ls->l[ls->n].n = n;
    ls->n++;
    return true;
}

// Splits a chart that does not flatten well in two by face direction (2-means on the normals), or by position when
// its faces all face the same way, then into connected pieces. The pieces go to out (malloc'd lists).
static bool auto_split(Auto* A, const uint32_t* faces, uint32_t nf, int* label, FaceLists* out) {
    const Mesh* m = A->m;
    const vec3* fn = A->t.fn;
    const float* fa = A->t.fa;
    vec3 mean = v3(0, 0, 0);
    for (uint32_t i = 0; i < nf; i++) mean = v3_add(mean, v3_scale(fn[faces[i]], fa[faces[i]]));
    mean = v3_norm(mean);
    uint32_t a = faces[0], b = faces[0];
    float lo = 2.0f;
    for (uint32_t i = 0; i < nf; i++) {
        float d = v3_dot(fn[faces[i]], mean);
        if (d < lo) {
            lo = d;
            a = faces[i];
        }
    }
    lo = 2.0f;
    for (uint32_t i = 0; i < nf; i++) {
        float d = v3_dot(fn[faces[i]], fn[a]);
        if (d < lo) {
            lo = d;
            b = faces[i];
        }
    }
    vec3 ca = fn[a], cb = fn[b];
    bool by_normal = v3_dot(ca, cb) < 0.995f;
    for (int it = 0; by_normal && it < 8; it++) {
        vec3 sa = v3(0, 0, 0), sb = v3(0, 0, 0);
        uint32_t na = 0, nb = 0;
        for (uint32_t i = 0; i < nf; i++) {
            uint32_t f = faces[i];
            bool to_a = v3_dot(fn[f], ca) >= v3_dot(fn[f], cb);
            label[f] = to_a ? 0 : 1;
            if (to_a) {
                sa = v3_add(sa, v3_scale(fn[f], fa[f]));
                na++;
            } else {
                sb = v3_add(sb, v3_scale(fn[f], fa[f]));
                nb++;
            }
        }
        if (!na || !nb) {
            by_normal = false;
            break;
        }
        if (v3_len(sa) > 1e-12f) ca = v3_norm(sa);
        if (v3_len(sb) > 1e-12f) cb = v3_norm(sb);
    }
    if (!by_normal) { // halves along the longest side of the face centers' box
        vec3* cen = malloc(sizeof *cen * m->face_count);
        uint32_t* ord = malloc(sizeof *ord * nf);
        if (!cen || !ord) {
            free(cen);
            free(ord);
            return false;
        }
        vec3 bl = v3(FLT_MAX, FLT_MAX, FLT_MAX), bh = v3(-FLT_MAX, -FLT_MAX, -FLT_MAX);
        for (uint32_t i = 0; i < nf; i++) {
            cen[faces[i]] = mesh_face_center(m, faces[i]);
            bl = v3_min(bl, cen[faces[i]]);
            bh = v3_max(bh, cen[faces[i]]);
            ord[i] = faces[i];
        }
        vec3 ext = v3_sub(bh, bl);
        sort_by_axis(ord, nf, cen, ext.x >= ext.y && ext.x >= ext.z ? 0 : (ext.y >= ext.z ? 1 : 2));
        for (uint32_t i = 0; i < nf; i++) label[ord[i]] = i < nf / 2 ? 0 : 1;
        free(cen);
        free(ord);
    }
    // Connected pieces of each side
    uint32_t* queue = malloc(sizeof *queue * nf);
    if (!queue) return false;
    for (uint32_t i = 0; i < nf; i++) {
        uint32_t f0 = faces[i];
        if (label[f0] < 0) continue;
        int lab = label[f0];
        uint32_t* part = malloc(sizeof *part * nf);
        if (!part) {
            free(queue);
            return false;
        }
        uint32_t np = 0, qh = 0, qt = 0;
        queue[qt++] = f0;
        label[f0] = -1;
        while (qh < qt) {
            uint32_t f = queue[qh++];
            part[np++] = f;
            for (uint32_t k = 0; k < m->face_size[f]; k++) {
                uint32_t l = m->face_start[f] + k, e = A->t.loop_edge[l];
                if (A->lock[e]) continue;
                uint32_t o = edge_other(&A->t, e, l);
                if (o == UINT32_MAX) continue;
                uint32_t g = A->t.loop_face[o];
                if (label[g] != lab) continue;
                label[g] = -1;
                queue[qt++] = g;
            }
        }
        if (!lists_push(out, part, np)) {
            free(part);
            free(queue);
            return false;
        }
    }
    free(queue);
    return true;
}

// Accepts a piece as a chart, splitting it until every part flattens within the limit (single faces always pass).
static bool auto_settle(Auto* A, uint32_t* faces, uint32_t nf, int* label) {
    FaceLists work = { 0 };
    bool ok = lists_push(&work, faces, nf);
    if (!ok) free(faces);
    while (ok && work.n) {
        FaceList it = work.l[--work.n];
        double dist = 0.0;
        int r = it.n <= 1 ? 1 : auto_eval(&A->ev[0], it.f, it.n, 4, A->o->max_distortion, &dist);
        if (r == 1) eval_commit(&A->ev[0], A);
        if (r < 0) {
            free(it.f);
            ok = false;
            break;
        }
        if (r == 0) {
            for (uint32_t i = 0; i < it.n; i++) label[it.f[i]] = 0; // auto_split reads labels from scratch
            int before = work.n;
            ok = auto_split(A, it.f, it.n, label, &work);
            for (uint32_t i = 0; i < it.n; i++) label[it.f[i]] = -1;
            if (ok && work.n - before >= 2) {
                free(it.f);
                continue;
            }
            // Could not split it (or it came back whole): keep it as it is.
            for (int k = before; k < work.n; k++) free(work.l[k].f);
            work.n = before;
        }
        int c = auto_new_chart(A);
        if (c < 0) {
            free(it.f);
            ok = false;
            break;
        }
        A->ch[c].dist = dist;
        for (uint32_t i = 0; i < it.n && ok; i++) ok = auto_chart_add(A, c, it.f[i]);
        free(it.f);
    }
    for (int k = 0; k < work.n; k++) free(work.l[k].f);
    free(work.l);
    return ok;
}

// ---------------------------------------------------------------------------------------------------------------------
// Evaluations on threads: independent charts (the merge candidates of a round, the two sides of a border, ...) are
// flattened at once, each by its own evaluator; their outcomes are then applied in the order a single thread would
// have tried them, so the result does not depend on the threads.
// ---------------------------------------------------------------------------------------------------------------------

#define EVAL_FACES_AT_ONCE 400000u // faces evaluated at the same time (each chart and its factor stay in memory)

typedef struct EvalJob {
    const uint32_t* faces; // the chart (the caller's)
    uint32_t nf;
    double target;
    int a, b;              // merges: the two charts (to measure how much of their joint was cut open again)
    int r;                 // auto_eval's result
    double dist, reopened;
    uint32_t* cuts;        // the cuts it added (r == 1), to commit
    uint32_t ncuts;
} EvalJob;

typedef struct EvalRun {
    Auto* A;
    EvalJob* jobs;
    int n;
    volatile int32_t next;
} EvalRun;

typedef struct EvalWorker {
    EvalRun* run;
    int ev;
} EvalWorker;

static void eval_job_run(Auto* A, Eval* E, EvalJob* j) {
    j->cuts = NULL;
    j->ncuts = 0;
    j->reopened = 0.0;
    j->dist = 0.0;
    j->r = j->nf <= 1 ? 1 : auto_eval(E, j->faces, j->nf, 4, j->target, &j->dist);
    if (j->r == 1 && E->nadded) {
        for (uint32_t k = 0; k < E->nadded && j->a >= 0; k++) {
            uint32_t e = E->added[k];
            if (A->t.edge_start[e + 1] - A->t.edge_start[e] != 2) continue;
            int ca = A->chart_of[A->t.loop_face[A->t.edge_loops[A->t.edge_start[e]]]];
            int cb = A->chart_of[A->t.loop_face[A->t.edge_loops[A->t.edge_start[e] + 1]]];
            if ((ca == j->a && cb == j->b) || (ca == j->b && cb == j->a)) j->reopened += edge_length(A->m, e);
        }
        j->cuts = malloc(sizeof *j->cuts * E->nadded);
        if (j->cuts) {
            memcpy(j->cuts, E->added, sizeof *j->cuts * E->nadded);
            j->ncuts = E->nadded;
        } else {
            j->r = -1;
        }
    }
    eval_discard(E);
}

static int eval_worker(void* arg) {
    EvalWorker* w = arg;
    EvalRun* run = w->run;
    for (;;) {
        int i = tl_atomic_add(&run->next, 1) - 1;
        if (i >= run->n) break;
        eval_job_run(run->A, &run->A->ev[w->ev], &run->jobs[i]);
    }
    return 0;
}

// The jobs are worth running on threads (several, not too small: else threads cost more than they save).
static bool eval_jobs_threaded(const Auto* A, const EvalJob* jobs, int n) {
    uint64_t total = 0;
    for (int i = 0; i < n; i++) total += jobs[i].nf;
    return n > 1 && A->maxev > 1 && total >= 4000;
}

// Runs the jobs, on threads when it is worth it. False without memory for the evaluators.
static bool eval_jobs(Auto* A, EvalJob* jobs, int n) {
    int want = n < A->maxev ? n : A->maxev;
    if (!eval_jobs_threaded(A, jobs, n)) want = 1;
    while (A->nev < want && eval_init(&A->ev[A->nev], A)) A->nev++;
    if (A->nev < want) want = A->nev;
    if (want <= 1) {
        for (int i = 0; i < n; i++) eval_job_run(A, &A->ev[0], &jobs[i]);
        return true;
    }
    EvalRun run = { A, jobs, n, 0 };
    EvalWorker w[16];
    TlThread* th[16];
    for (int t = 0; t < want; t++) {
        w[t].run = &run;
        w[t].ev = t;
        A->ev[t].threads = A->maxev / want; // the threads shared between the jobs
        th[t] = t ? tl_thread_start(eval_worker, &w[t]) : NULL;
    }
    eval_worker(&w[0]); // also takes the share of a thread that did not start
    for (int t = 1; t < want; t++)
        if (th[t]) tl_thread_join(th[t]);
    A->ev[0].threads = A->maxev;
    return true;
}

static void eval_commit_cuts(Auto* A, const EvalJob* j) {
    for (uint32_t k = 0; k < j->ncuts; k++) A->cut[j->cuts[k]] = 1;
}

typedef struct MergePair {
    int a, b;
    double w, score;
    double len; // shared border length
} MergePair;

static int cmp_pair(const void* x, const void* y) {
    const MergePair* a = x;
    const MergePair* b = y;
    return a->score > b->score ? -1 : (a->score < b->score ? 1 : 0);
}

static uint64_t fail_key(int a, uint32_t va, int b, uint32_t vb) {
    uint64_t h = 1469598103934665603ull;
    uint64_t parts[4] = { (uint64_t)a, va, (uint64_t)b, vb };
    for (int i = 0; i < 4; i++) h = (h ^ parts[i]) * 1099511628211ull;
    return h == UINT64_MAX ? 0 : h;
}

// Grows charts by merging neighbors, the longest shared borders first (creases count less), while the merged chart
// still flattens cleanly: fewer islands and seams, kept out of sight where possible.
static bool auto_merge(Auto* A) {
    const Mesh* m = A->m;
    Map64 fails = { 0 };
    if (!map_init(&fails, 256)) return false;
    bool ok = true;
    for (int round = 0; round < 256 && ok; round++) {
        Map64 pk = { 0 };
        MergePair* pairs = NULL;
        uint32_t np = 0, pcap = 0;
        if (!map_init(&pk, 256)) {
            ok = false;
            break;
        }
        for (uint32_t e = 0; e < m->edge_count; e++) {
            if (A->lock[e] || A->t.edge_start[e + 1] - A->t.edge_start[e] != 2) continue;
            uint32_t f1 = A->t.loop_face[A->t.edge_loops[A->t.edge_start[e]]];
            uint32_t f2 = A->t.loop_face[A->t.edge_loops[A->t.edge_start[e] + 1]];
            int a = A->chart_of[f1], b = A->chart_of[f2];
            if (a < 0 || b < 0 || a == b) continue;
            bool added;
            uint32_t* slot = map_get_or_add(&pk, pair_key((uint32_t)a, (uint32_t)b), &added);
            if (!slot) {
                ok = false;
                break;
            }
            if (added) {
                if (np + 1 > pcap) {
                    pcap = pcap ? pcap * 2 : 256;
                    MergePair* p = realloc(pairs, sizeof *p * pcap);
                    if (!p) {
                        ok = false;
                        break;
                    }
                    pairs = p;
                }
                *slot = np;
                pairs[np].a = a < b ? a : b;
                pairs[np].b = a < b ? b : a;
                pairs[np].w = pairs[np].len = 0.0;
                np++;
            }
            pairs[*slot].w += edge_length(m, e) * (A->sharp[e] ? 0.3 : 1.0);
            pairs[*slot].len += edge_length(m, e);
        }
        map_free(&pk);
        if (!ok) {
            free(pairs);
            break;
        }
        for (uint32_t i = 0; i < np; i++) {
            double small = fmin(A->ch[pairs[i].a].area, A->ch[pairs[i].b].area);
            pairs[i].score = pairs[i].w / sqrt(fmax(small, 1e-12));
        }
        qsort(pairs, np, sizeof *pairs, cmp_pair);
        uint8_t* changed = calloc((size_t)A->nch, 1);
        bool merged = false;
        if (!changed) {
            free(pairs);
            ok = false;
            break;
        }
        // Candidates in batches evaluated at once; each outcome is applied in order, and dropped when an earlier one
        // merged one of its charts (as when they are tried one after the other).
        EvalJob* jobs = malloc(sizeof *jobs * (size_t)A->maxev);
        uint32_t* job_pair = malloc(sizeof *job_pair * (size_t)A->maxev);
        if (!jobs || !job_pair) ok = false;
        for (uint32_t i = 0; i < np && ok;) {
            int nj = 0;
            uint64_t at_once = 0;
            for (; i < np && nj < A->maxev; i++) {
                int a = pairs[i].a, b = pairs[i].b;
                if (changed[a] || changed[b] || !A->ch[a].alive || !A->ch[b].alive) continue;
                if (map_get(&fails, fail_key(a, A->ch[a].ver, b, A->ch[b].ver))) continue;
                uint32_t n = A->ch[a].nf + A->ch[b].nf;
                if (nj && at_once + n > EVAL_FACES_AT_ONCE) break;
                uint32_t* both = malloc(sizeof *both * n);
                if (!both) {
                    ok = false;
                    break;
                }
                memcpy(both, A->ch[a].f, sizeof *both * A->ch[a].nf);
                memcpy(both + A->ch[a].nf, A->ch[b].f, sizeof *both * A->ch[b].nf);
                // Merging must not make the parts much worse: two exact pieces stay exact (a cube's sides, a cone's
                // base), curved ones may give a little more.
                EvalJob* j = &jobs[nj];
                memset(j, 0, sizeof *j);
                j->faces = both;
                j->nf = n;
                j->target = fmin(A->o->max_distortion, fmax(A->ch[a].dist, A->ch[b].dist) * 1.5 + 0.004);
                j->a = a;
                j->b = b;
                job_pair[nj++] = i;
                at_once += n;
            }
            bool upfront = eval_jobs_threaded(A, jobs, nj); // else one by one below (nothing evaluated in vain)
            if (ok && upfront && !eval_jobs(A, jobs, nj)) ok = false;
            for (int k = 0; k < nj; k++) {
                EvalJob* j = &jobs[k];
                int a = j->a, b = j->b;
                if (!ok || changed[a] || changed[b]) continue;
                if (!upfront) eval_job_run(A, &A->ev[0], j);
                if (j->r < 0) {
                    ok = false;
                    continue;
                }
                // A merge that had to cut most of the joint open again is no merge (a cylinder's cap).
                if (j->r == 1 && j->reopened <= 0.5 * pairs[job_pair[k]].len) {
                    eval_commit_cuts(A, j);
                    for (uint32_t f = 0; f < A->ch[b].nf && ok; f++) ok = auto_chart_add(A, a, A->ch[b].f[f]);
                    A->ch[b].alive = false;
                    A->ch[b].nf = 0;
                    A->ch[a].ver++;
                    A->ch[a].dist = j->dist;
                    changed[a] = changed[b] = 1;
                    merged = true;
                } else {
                    bool added;
                    if (!map_get_or_add(&fails, fail_key(a, A->ch[a].ver, b, A->ch[b].ver), &added)) ok = false;
                }
            }
            for (int k = 0; k < nj; k++) {
                free((void*)jobs[k].faces);
                free(jobs[k].cuts);
            }
        }
        free(jobs);
        free(job_pair);
        free(changed);
        free(pairs);
        if (!merged) break;
    }
    map_free(&fails);
    return ok;
}

// Rebuilds every chart's face list from chart_of.
static bool auto_rebuild_lists(Auto* A) {
    for (int c = 0; c < A->nch; c++) {
        A->ch[c].nf = 0;
        A->ch[c].area = 0.0;
    }
    for (uint32_t f = 0; f < A->m->face_count; f++) {
        int c = A->chart_of[f];
        if (c >= 0 && !auto_chart_add(A, c, f)) return false;
    }
    for (int c = 0; c < A->nch; c++) A->ch[c].alive = A->ch[c].nf > 0;
    return true;
}

// Cleaner seams after merging: a face whose smooth neighbors are mostly in another chart moves there (the one-face
// teeth along chart borders), as long as both charts still flatten as well as before.
static bool auto_smooth(Auto* A, int* label) {
    const Mesh* m = A->m;
    int* from = malloc(sizeof *from * m->face_count);
    uint8_t* frozen = calloc(m->face_count, 1);
    uint8_t* touched = malloc(A->nch ? (size_t)A->nch : 1);
    bool ok = from && frozen && touched;
    for (int pass = 0; ok && pass < 3; pass++) {
        uint32_t moved = 0;
        for (uint32_t f = 0; f < m->face_count; f++) from[f] = -1;
        for (uint32_t f = 0; f < m->face_count; f++) {
            if (!A->in[f] || frozen[f] || A->chart_of[f] < 0) continue;
            int pc[8], cnt[8], np = 0, own = 0, sides = 0;
            for (uint32_t k = 0; k < m->face_size[f] && np < 8; k++) {
                uint32_t l = m->face_start[f] + k, e = A->t.loop_edge[l];
                if (A->lock[e]) continue;
                uint32_t oth = edge_other(&A->t, e, l);
                if (oth == UINT32_MAX) continue;
                int p = A->chart_of[A->t.loop_face[oth]];
                sides++;
                if (p == A->chart_of[f]) {
                    own++;
                    continue;
                }
                int j = 0;
                while (j < np && pc[j] != p) j++;
                if (j == np) {
                    pc[np] = p;
                    cnt[np++] = 0;
                }
                cnt[j]++;
            }
            int best = -1, bc = 0;
            for (int j = 0; j < np; j++)
                if (cnt[j] > bc) {
                    bc = cnt[j];
                    best = pc[j];
                }
            if (best >= 0 && bc > own && bc * 2 > sides && A->ch[A->chart_of[f]].nf > 1) from[f] = best;
        }
        memset(touched, 0, (size_t)A->nch);
        for (uint32_t f = 0; f < m->face_count; f++)
            if (from[f] >= 0) {
                int was = A->chart_of[f];
                touched[was] = touched[from[f]] = 1;
                A->chart_of[f] = from[f];
                from[f] = was; // remember where it came from
                moved++;
            }
        if (!moved || !(ok = auto_rebuild_lists(A))) break;
        // Check the charts that changed; a failing one gets its faces back (and they stay put from now on).
        bool reverted = false;
        for (int c = 0; ok && c < A->nch; c++) {
            if (!touched[c] || !A->ch[c].alive) continue;
            double target = fmin(A->o->max_distortion, A->ch[c].dist * 1.5 + 0.004), dist = 0.0;
            int r = auto_eval(&A->ev[0], A->ch[c].f, A->ch[c].nf, 4, target, &dist);
            if (r < 0) ok = false;
            else if (r == 1) {
                eval_commit(&A->ev[0], A);
                A->ch[c].dist = dist;
            }
            else {
                for (uint32_t f = 0; f < m->face_count; f++)
                    if (from[f] >= 0 && (A->chart_of[f] == c || from[f] == c)) {
                        A->chart_of[f] = from[f];
                        from[f] = -1;
                        frozen[f] = 1;
                        reverted = true;
                    }
            }
        }
        if (ok && reverted) ok = auto_rebuild_lists(A);
        // Giving faces back changed charts that had passed: check them again, else undo the whole pass.
        bool bad = false;
        for (int c = 0; ok && reverted && !bad && c < A->nch; c++) {
            if (!touched[c] || !A->ch[c].alive) continue;
            double dist = 0.0;
            int r = auto_eval(&A->ev[0], A->ch[c].f, A->ch[c].nf, 4, A->o->max_distortion, &dist);
            if (r < 0) ok = false;
            else if (r == 0) bad = true;
            else {
                eval_commit(&A->ev[0], A);
                A->ch[c].dist = dist;
            }
        }
        if (ok && bad) {
            for (uint32_t f = 0; f < m->face_count; f++)
                if (from[f] >= 0) {
                    A->chart_of[f] = from[f];
                    frozen[f] = 1;
                }
            ok = auto_rebuild_lists(A);
            break;
        }
    }
    free(from);
    free(frozen);
    free(touched);
    (void)label;
    return ok;
}

// Straight borders: each border between two charts, from junction to junction (where three charts meet, or a kept
// seam or the mesh's boundary), is replaced by the cheapest path between the same ends through the two charts, priced
// like the cuts (turns cost): borders then run along edge loops instead of in steps. Closed borders are taken in two
// halves. A change is kept when the charts keep their pieces and both still flatten about as well as before.
typedef struct Straighten {
    Auto* A;
    uint32_t* vstart; // vertex -> incident edges (CSR)
    uint32_t* vedge;
    uint8_t* bord;    // per edge: border between two charts
    uint8_t* bdeg;    // per vertex: border edges (saturated)
    uint8_t* vbad;    // per vertex: touches a locked edge, a face left out, or more than two charts
    int (*vch)[2];    // per vertex: the charts around it (when not bad)
    uint32_t* emark;  // per edge: stamp of the chain being straightened
    uint32_t* vmark;  // per vertex: on that chain
    uint32_t* fmark;  // per face: flood fill
    int* fcomp;       // per face: component of the flood fill
    uint32_t* queue;  // faces
    uint32_t stamp, fstamp; // chain being straightened, flood fills
    double* sd;       // per directed edge (2e + direction)
    uint32_t* sprev;
    uint32_t* sstamp;
    uint8_t* path;    // per edge: on the new path
    uint32_t* cmark;  // per vertex: in the corridor around the chain (the chain's stamp)
    uint32_t* vqueue;
    float* len;       // per edge: length (straight borders are priced by length and turns, not by visibility)
    uint8_t* role;    // per vertex (when rmark is the stamp): 1 the new border may start there, 2 end there
    uint32_t* rmark;
    uint8_t *hop, *hop2; // per vertex: edges from the chain's end (search, and of the role)
    uint32_t *starts, *cand; // the start vertices; candidates for both roles
    uint32_t nstarts, ncand;
} Straighten;

static uint32_t edge_head(const Mesh* m, uint32_t s) { return m->edges[s >> 1][(s & 1) ? 0 : 1]; }
static uint32_t edge_tail(const Mesh* m, uint32_t s) { return m->edges[s >> 1][(s & 1) ? 1 : 0]; }

static bool str_edge_inside(const Straighten* S, uint32_t e, int a, int b) {
    const Auto* A = S->A;
    if (A->lock[e] || A->t.edge_start[e + 1] - A->t.edge_start[e] != 2) return false;
    int c1 = A->chart_of[A->t.loop_face[A->t.edge_loops[A->t.edge_start[e]]]];
    int c2 = A->chart_of[A->t.loop_face[A->t.edge_loops[A->t.edge_start[e] + 1]]];
    if ((c1 != a && c1 != b) || (c2 != a && c2 != b)) return false;
    return !S->bord[e] || S->emark[e] == S->stamp; // other borders between a and b stay
}

static bool str_vert_inside(const Straighten* S, uint32_t v, int a, int b) {
    if (S->vbad[v]) return false;
    if (S->bdeg[v] && S->vmark[v] != S->stamp) return false; // on another border
    for (int k = 0; k < 2; k++)
        if (S->vch[v][k] >= 0 && S->vch[v][k] != a && S->vch[v][k] != b) return false;
    return true;
}

// The corridor the new path may use: vertices up to `width` edges away from the chain, through the two charts (so a
// border is straightened where it is, not replaced by a shortcut across a chart).
static void str_corridor(Straighten* S, int a, int b, const uint32_t* se, uint32_t n, uint32_t width) {
    const Mesh* m = S->A->m;
    uint32_t st = S->stamp, qt = 0;
    for (uint32_t i = 0; i <= n; i++) {
        uint32_t v = i < n ? edge_tail(m, se[i]) : edge_head(m, se[n - 1]);
        if (S->cmark[v] == st) continue;
        S->cmark[v] = st;
        S->vqueue[qt++] = v;
    }
    for (uint32_t ring = 0, qh = 0; ring < width; ring++) {
        uint32_t end = qt;
        for (; qh < end; qh++) {
            uint32_t v = S->vqueue[qh];
            if (!str_vert_inside(S, v, a, b)) continue; // the chain's ends (junctions) do not spread
            for (uint32_t k = S->vstart[v]; k < S->vstart[v + 1]; k++) {
                uint32_t e = S->vedge[k], w = m->edges[e][0] == v ? m->edges[e][1] : m->edges[e][0];
                if (S->cmark[w] == st || !str_edge_inside(S, e, a, b)) continue;
                S->cmark[w] = st;
                S->vqueue[qt++] = w;
            }
        }
    }
}

// The vertex touches something outside charts a and b: a third chart, a locked edge, a face left out.
static bool str_touches_out(const Straighten* S, uint32_t v, int a, int b) {
    if (S->vbad[v]) return true;
    for (int k = 0; k < 2; k++)
        if (S->vch[v][k] >= 0 && S->vch[v][k] != a && S->vch[v][k] != b) return true;
    return false;
}

// Where the new border may end, near one end v of the chain: v itself, and the vertices up to `width` edges away from
// it that touch another chart or a locked edge (the junction slides along the borders that meet there). role 1 marks
// the starts, 2 the ends; a vertex near both ends keeps the nearer one.
static void str_ends(Straighten* S, int a, int b, uint32_t v, uint8_t role, uint32_t width) {
    const Mesh* m = S->A->m;
    uint32_t st = S->stamp, qh = 0, qt = 0;
    S->vqueue[qt++] = v;
    S->hop[v] = 0;
    if (S->rmark[v] != st || S->hop2[v] > 0) {
        S->rmark[v] = st;
        S->role[v] = role;
        S->cand[S->ncand++] = v;
        S->hop2[v] = 0;
    }
    uint32_t start = v;
    while (qh < qt) {
        uint32_t u = S->vqueue[qh++];
        if (S->hop[u] >= width || (u != start && !str_vert_inside(S, u, a, b))) continue;
        for (uint32_t k = S->vstart[u]; k < S->vstart[u + 1]; k++) {
            uint32_t e = S->vedge[k], w = m->edges[e][0] == u ? m->edges[e][1] : m->edges[e][0];
            if (!str_edge_inside(S, e, a, b) || w == start) continue;
            bool seen = false;
            for (uint32_t i = 0; i < qt && !seen; i++) seen = S->vqueue[i] == w;
            if (seen) continue;
            S->hop[w] = S->hop[u] + 1;
            S->vqueue[qt++] = w;
            if (!str_touches_out(S, w, a, b)) continue;
            if (S->rmark[w] != st || S->hop[w] < S->hop2[w]) {
                S->rmark[w] = st;
                S->role[w] = role;
                S->cand[S->ncand++] = w;
                S->hop2[w] = S->hop[w];
            }
        }
    }
}

// Cheapest path from a start to an end (str_ends) through charts a and b and the corridor, turns priced. Its directed
// edges go to out (at most cap); returns the count (0: none) and its price.
static uint32_t str_find_path(Straighten* S, int a, int b, double turn, uint32_t* out, uint32_t cap, double* price) {
    Auto* A = S->A;
    const Mesh* m = A->m;
    Heap h = { 0 };
    uint32_t st = S->stamp, found = UINT32_MAX;
#define STR_ROLE(v) (S->rmark[v] == st ? S->role[v] : 0)
    for (uint32_t i = 0; i < S->nstarts; i++) {
        uint32_t from = S->starts[i];
        for (uint32_t k = S->vstart[from]; k < S->vstart[from + 1]; k++) {
            uint32_t e = S->vedge[k], s = e * 2 + (m->edges[e][0] == from ? 0 : 1);
            if (!str_edge_inside(S, e, a, b)) continue;
            S->sd[s] = S->len[e];
            S->sprev[s] = UINT32_MAX;
            S->sstamp[s] = st;
            if (!heap_push(&h, S->sd[s], s)) goto out;
        }
    }
    while (h.n) {
        HeapItem it = heap_pop(&h);
        uint32_t s = it.v, w = edge_head(m, s);
        if (it.d > S->sd[s]) continue;
        if (STR_ROLE(w) == 2) {
            found = s;
            break;
        }
        if (STR_ROLE(w) == 1 || S->cmark[w] != st || !str_vert_inside(S, w, a, b)) continue;
        vec3 d0 = v3_norm(v3_sub(m->co[w], m->co[edge_tail(m, s)]));
        for (uint32_t k = S->vstart[w]; k < S->vstart[w + 1]; k++) {
            uint32_t e = S->vedge[k];
            if (e == (s >> 1) || !str_edge_inside(S, e, a, b)) continue;
            uint32_t s2 = e * 2 + (m->edges[e][0] == w ? 0 : 1);
            vec3 d1 = v3_norm(v3_sub(m->co[edge_head(m, s2)], m->co[w]));
            double nd = it.d + S->len[e] + turn * turn_price(d0, d1);
            if (S->sstamp[s2] != st || nd < S->sd[s2]) {
                S->sstamp[s2] = st;
                S->sd[s2] = nd;
                S->sprev[s2] = s;
                if (!heap_push(&h, nd, s2)) goto out;
            }
        }
    }
#undef STR_ROLE
out:
    free(h.a);
    if (found == UINT32_MAX) return 0;
    *price = S->sd[found];
    uint32_t n = 0;
    for (uint32_t s = found; s != UINT32_MAX && n < cap; s = S->sprev[s]) out[n++] = s;
    if (n >= cap) return 0;
    for (uint32_t i = 0; i < n / 2; i++) { // start to end
        uint32_t x = out[i];
        out[i] = out[n - 1 - i];
        out[n - 1 - i] = x;
    }
    return n;
}

// Connected pieces of the faces of charts a and b, not crossing locked edges and borders (with use_path: the new path
// S->path and the borders other than the chain being replaced). fcomp gets the piece of each face; returns the count.
static int str_components(Straighten* S, int a, int b, bool use_path) {
    Auto* A = S->A;
    const Mesh* m = A->m;
    uint32_t st = ++S->fstamp;
    int n = 0;
    for (int side = 0; side < 2; side++) {
        const AutoChart* ch = &A->ch[side ? b : a];
        for (uint32_t i = 0; i < ch->nf; i++) {
            uint32_t f0 = ch->f[i];
            if (S->fmark[f0] == st) continue;
            uint32_t qh = 0, qt = 0;
            S->queue[qt++] = f0;
            S->fmark[f0] = st;
            while (qh < qt) {
                uint32_t f = S->queue[qh++];
                S->fcomp[f] = n;
                for (uint32_t k = 0; k < m->face_size[f]; k++) {
                    uint32_t l = m->face_start[f] + k, e = A->t.loop_edge[l];
                    if (A->lock[e]) continue;
                    if (use_path ? S->path[e] || (S->bord[e] && S->emark[e] != S->stamp) : S->bord[e]) continue;
                    uint32_t o = edge_other(&A->t, e, l);
                    if (o == UINT32_MAX) continue;
                    uint32_t g = A->t.loop_face[o];
                    int cg = A->chart_of[g];
                    if ((cg != a && cg != b) || S->fmark[g] == st) continue;
                    S->fmark[g] = st;
                    S->queue[qt++] = g;
                }
            }
            n++;
        }
    }
    return n;
}

static bool str_rebuild_chart(Auto* A, int c, const uint32_t* faces, uint32_t nf) {
    A->ch[c].nf = 0;
    A->ch[c].area = 0.0;
    for (uint32_t i = 0; i < nf; i++)
        if (A->chart_of[faces[i]] == c && !auto_chart_add(A, c, faces[i])) return false;
    A->ch[c].ver++;
    return true;
}

// Marks the chain being replaced (directed edges se[0..n-1]) with a new stamp; returns its mean edge length.
static double str_mark_chain(Straighten* S, const uint32_t* se, uint32_t n) {
    const Mesh* m = S->A->m;
    uint32_t st = ++S->stamp;
    double sum = 0.0;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t e = se[i] >> 1;
        S->emark[e] = st;
        S->vmark[m->edges[e][0]] = S->vmark[m->edges[e][1]] = st;
        sum += S->len[e];
    }
    return n ? sum / n : 0.0;
}

// Length and turns (sum of turn_price) of a path of directed edges; closed: also the turn from the last to the first.
static void str_measure(const Straighten* S, const uint32_t* se, uint32_t n, bool closed, double* len, double* turns) {
    const Mesh* m = S->A->m;
    *len = *turns = 0.0;
    for (uint32_t i = 0; i < n; i++) {
        *len += S->len[se[i] >> 1];
        if (i || closed) {
            uint32_t p = i ? se[i - 1] : se[n - 1];
            vec3 d0 = v3_norm(v3_sub(m->co[edge_head(m, p)], m->co[edge_tail(m, p)]));
            vec3 d1 = v3_norm(v3_sub(m->co[edge_head(m, se[i])], m->co[edge_tail(m, se[i])]));
            *turns += turn_price(d0, d1);
        }
    }
}

// Tries a new border np[0..nn-1] in place of the marked chain between charts a and b: the two charts must keep their
// pieces (as many per chart), at most half of the smaller one may change sides, and with apply both must still
// flatten about as well as before (else everything goes back). *moved gets the area that changes sides. Returns 1
// when it is (or, without apply, would be) taken, 0 when not, -1 without memory.
static int str_try(Straighten* S, int a, int b, const uint32_t* np, uint32_t nn, bool apply, double* moved) {
    Auto* A = S->A;
    const Mesh* m = A->m;
    uint32_t nf_all = A->ch[a].nf + A->ch[b].nf, cap = nf_all * 4 + 8;
    uint32_t* faces = malloc(sizeof *faces * nf_all);
    int* old_chart = malloc(sizeof *old_chart * nf_all);
    uint32_t* old_cuts = malloc(sizeof *old_cuts * cap);
    double* votes = NULL;
    int* newlab = NULL;
    uint8_t* seen = NULL;
    uint32_t ncuts = 0;
    int result = -1;
    *moved = 0.0;
    if (!faces || !old_chart || !old_cuts) goto out;
    memcpy(faces, A->ch[a].f, sizeof *faces * A->ch[a].nf);
    memcpy(faces + A->ch[a].nf, A->ch[b].f, sizeof *faces * A->ch[b].nf);
    for (uint32_t i = 0; i < nf_all; i++) old_chart[i] = A->chart_of[faces[i]];
    int before = str_components(S, a, b, false);
    int count_old[2] = { 0, 0 }, count_new[2] = { 0, 0 };
    seen = calloc((size_t)before, 1);
    if (!seen) goto out;
    for (uint32_t i = 0; i < nf_all; i++)
        if (!seen[S->fcomp[faces[i]]]) {
            seen[S->fcomp[faces[i]]] = 1;
            count_old[old_chart[i] == b]++;
        }
    for (uint32_t i = 0; i < nn; i++) S->path[np[i] >> 1] = 1;
    int after = str_components(S, a, b, true);
    for (uint32_t i = 0; i < nn; i++) S->path[np[i] >> 1] = 0;
    result = 0;
    if (after != before) goto out;
    votes = calloc((size_t)after * 2, sizeof *votes); // each new piece takes the chart most of its area was in
    newlab = malloc(sizeof *newlab * (size_t)after);
    if (!votes || !newlab) {
        result = -1;
        goto out;
    }
    for (uint32_t i = 0; i < nf_all; i++) votes[S->fcomp[faces[i]] * 2 + (old_chart[i] == b)] += A->t.fa[faces[i]];
    for (int c = 0; c < after; c++) {
        newlab[c] = votes[c * 2 + 1] > votes[c * 2] ? b : a;
        count_new[newlab[c] == b]++;
    }
    if (count_new[0] != count_old[0] || count_new[1] != count_old[1]) goto out;
    for (uint32_t i = 0; i < nf_all; i++)
        if (newlab[S->fcomp[faces[i]]] != old_chart[i]) *moved += A->t.fa[faces[i]];
    if (*moved <= 0.0 || *moved > 0.5 * fmin(A->ch[a].area, A->ch[b].area)) goto out;
    if (!apply) {
        result = 1;
        goto out;
    }
    // Apply: new charts, without the cuts inside them (they were placed for the old shapes); then check both.
    result = -1;
    for (uint32_t i = 0; i < nf_all; i++) {
        uint32_t f = faces[i];
        A->chart_of[f] = newlab[S->fcomp[f]];
        for (uint32_t k = 0; k < m->face_size[f]; k++) {
            uint32_t e = A->t.loop_edge[m->face_start[f] + k];
            if (A->cut[e] && !A->lock[e] && ncuts < cap) {
                A->cut[e] = 0;
                old_cuts[ncuts++] = e;
            }
        }
    }
    double dist_a = A->ch[a].dist, dist_b = A->ch[b].dist;
    if (!str_rebuild_chart(A, a, faces, nf_all) || !str_rebuild_chart(A, b, faces, nf_all)) goto out;
    double da = 0.0, db = 0.0;
    double ta = fmin(A->o->max_distortion, dist_a * 2.0 + 0.01), tb = fmin(A->o->max_distortion, dist_b * 2.0 + 0.01);
    // Both charts at once (threads when they are big); their cuts are kept only when both pass.
    EvalJob jobs[2];
    memset(jobs, 0, sizeof jobs);
    for (int k = 0; k < 2; k++) {
        int c = k ? b : a;
        jobs[k].faces = A->ch[c].f;
        jobs[k].nf = A->ch[c].nf;
        jobs[k].target = k ? tb : ta;
        jobs[k].a = jobs[k].b = -1;
    }
    if (!eval_jobs(A, jobs, 2)) jobs[0].r = -1;
    int ra = jobs[0].r, rb = jobs[1].r;
    da = jobs[0].dist;
    db = jobs[1].dist;
    if (ra == 1 && rb == 1)
        for (int k = 0; k < 2; k++) eval_commit_cuts(A, &jobs[k]);
    free(jobs[0].cuts);
    free(jobs[1].cuts);
    if (ra < 0 || rb < 0) goto out;
    if (ra == 1 && rb == 1) {
        A->ch[a].dist = da;
        A->ch[b].dist = db;
        result = 1;
        goto out;
    }
    for (uint32_t i = 0; i < ncuts; i++) A->cut[old_cuts[i]] = 1; // back as it was
    for (uint32_t i = 0; i < nf_all; i++) A->chart_of[faces[i]] = old_chart[i];
    if (str_rebuild_chart(A, a, faces, nf_all) && str_rebuild_chart(A, b, faces, nf_all)) result = 0;
out:
    free(faces);
    free(old_chart);
    free(old_cuts);
    free(votes);
    free(newlab);
    free(seen);
    return result;
}

// A chain from junction to junction (directed edges se[0..n-1]): the straightest path between its ends near it.
// Returns 1 when it changed, 0 when not, -1 without memory.
static int str_chain(Straighten* S, int a, int b, const uint32_t* se, uint32_t n) {
    const Mesh* m = S->A->m;
    double turn = TURN_WEIGHT * str_mark_chain(S, se, n), old_len, old_turns;
    str_measure(S, se, n, false, &old_len, &old_turns);
    uint32_t cap = (S->A->ch[a].nf + S->A->ch[b].nf) * 4 + 8;
    uint32_t* np = malloc(sizeof *np * cap);
    if (!np) return -1;
    str_corridor(S, a, b, se, n, n / 8 < 2 ? 2 : (n / 8 > 4 ? 4 : n / 8));
    double price = 0.0, len, turns, moved;
    uint32_t width = n >= 16 ? 4 : (n >= 8 ? 3 : (n >= 4 ? 1 : 0)); // how far its ends may slide
    S->ncand = S->nstarts = 0;
    str_ends(S, a, b, edge_tail(m, se[0]), 1, width);
    str_ends(S, a, b, edge_head(m, se[n - 1]), 2, width);
    for (uint32_t i = 0; i < S->ncand; i++) {
        uint32_t v = S->cand[i];
        bool dup = S->role[v] != 1;
        for (uint32_t k = 0; k < S->nstarts && !dup; k++) dup = S->starts[k] == v;
        if (!dup) S->starts[S->nstarts++] = v;
    }
    uint32_t nn = str_find_path(S, a, b, turn, np, cap, &price);
    int r = 0;
    if (nn) {
        str_measure(S, np, nn, false, &len, &turns);
        if (turns <= old_turns - 0.5 && len <= old_len * 1.15 + 1e-9) r = str_try(S, a, b, np, nn, true, &moved);
    }
    free(np);
    return r;
}

// The closed edge loop through directed edge s (straight on through vertices with four edges, as Blender's loop
// select); its directed edges go to out. Returns the count, 0 when it does not close.
static uint32_t str_edge_loop(const Straighten* S, uint32_t s, uint32_t* out, uint32_t cap) {
    const Auto* A = S->A;
    const Mesh* m = A->m;
    uint32_t n = 0, cur = s;
    for (;;) {
        if (n >= cap) return 0;
        out[n++] = cur;
        uint32_t v = edge_head(m, cur), e = cur >> 1;
        if (S->vstart[v + 1] - S->vstart[v] != 4) return 0;
        uint32_t next = UINT32_MAX; // the edge at v that shares no face with e
        for (uint32_t k = S->vstart[v]; k < S->vstart[v + 1]; k++) {
            uint32_t e2 = S->vedge[k];
            if (e2 == e) continue;
            bool share = false;
            for (uint32_t i = A->t.edge_start[e]; i < A->t.edge_start[e + 1] && !share; i++)
                for (uint32_t j = A->t.edge_start[e2]; j < A->t.edge_start[e2 + 1] && !share; j++)
                    share = A->t.loop_face[A->t.edge_loops[i]] == A->t.loop_face[A->t.edge_loops[j]];
            if (!share) {
                if (next != UINT32_MAX) return 0; // not a plain grid vertex
                next = e2;
            }
        }
        if (next == UINT32_MAX) return 0;
        cur = next * 2 + (m->edges[next][0] == v ? 0 : 1);
        if (cur == s) return n;
        if ((cur >> 1) == (s >> 1)) return 0;
    }
}

// A closed border (no junction): first the whole edge loops through its edges (the one moving the least area), then
// its two halves between its farthest points as chains. Returns 1 when it changed, 0 when not, -1 without memory.
static int str_closed(Straighten* S, int a, int b, uint32_t* se, uint32_t n) {
    Auto* A = S->A;
    const Mesh* m = A->m;
    str_mark_chain(S, se, n);
    double old_len, old_turns;
    str_measure(S, se, n, true, &old_len, &old_turns);
    uint32_t cap = (A->ch[a].nf + A->ch[b].nf) * 4 + 8;
    uint32_t* lp = malloc(sizeof *lp * cap);
    uint32_t* best = malloc(sizeof *best * cap);
    if (!lp || !best) {
        free(lp);
        free(best);
        return -1;
    }
    uint32_t nbest = 0, tried[8];
    double best_moved = DBL_MAX;
    int ntried = 0;
    for (uint32_t i = 0; i < n && ntried < 8 && old_turns > 0.5; i++) {
        uint32_t nl = str_edge_loop(S, se[i], lp, cap);
        if (!nl) continue;
        uint32_t key = UINT32_MAX; // the loop's lowest edge names it
        for (uint32_t k = 0; k < nl; k++)
            if ((lp[k] >> 1) < key) key = lp[k] >> 1;
        bool dup = false;
        for (int k = 0; k < ntried && !dup; k++) dup = tried[k] == key;
        if (dup) continue;
        tried[ntried++] = key;
        bool inside = true;
        for (uint32_t k = 0; k < nl && inside; k++)
            inside = str_edge_inside(S, lp[k] >> 1, a, b) && str_vert_inside(S, edge_head(m, lp[k]), a, b);
        double len, turns, moved = 0.0;
        if (!inside) continue;
        str_measure(S, lp, nl, true, &len, &turns);
        if (turns > old_turns - 0.5 || len > old_len * 1.15 + 1e-9) continue;
        int r = str_try(S, a, b, lp, nl, false, &moved);
        if (r < 0) {
            free(lp);
            free(best);
            return -1;
        }
        if (r == 1 && moved < best_moved) {
            best_moved = moved;
            nbest = nl;
            memcpy(best, lp, sizeof *best * nl);
        }
    }
    int r = 0;
    if (nbest) r = str_try(S, a, b, best, nbest, true, &best_moved);
    free(lp);
    free(best);
    if (r != 0) return r;
    // Two halves between the farthest points, each as a chain (the second when the first gives nothing).
    uint32_t i0 = 0, i1 = n / 2;
    float far = -1.0f;
    for (uint32_t i = 0; i < n && n <= 4096; i++)
        for (uint32_t j = i + 1; j < n; j++) {
            float d = v3_len(v3_sub(m->co[edge_tail(m, se[i])], m->co[edge_tail(m, se[j])]));
            if (d > far) {
                far = d;
                i0 = i;
                i1 = j;
            }
        }
    for (uint32_t k = 0; k < i0; k++) { // rotate so that the chain starts at i0
        uint32_t x = se[0];
        memmove(se, se + 1, sizeof *se * (n - 1));
        se[n - 1] = x;
    }
    r = str_chain(S, a, b, se, i1 - i0);
    if (r == 0) r = str_chain(S, a, b, se + (i1 - i0), n - (i1 - i0));
    return r;
}

static bool auto_straighten(Auto* A) {
    Mesh* m = A->m;
    uint32_t nv = m->vert_count, ne = m->edge_count, nfc = m->face_count;
    Straighten S;
    memset(&S, 0, sizeof S);
    S.A = A;
    S.vstart = calloc((size_t)nv + 1, sizeof *S.vstart);
    S.vedge = malloc(sizeof *S.vedge * (ne ? ne * 2 : 1));
    S.bord = calloc(ne ? ne : 1, 1);
    S.bdeg = calloc(nv ? nv : 1, 1);
    S.vbad = calloc(nv ? nv : 1, 1);
    S.vch = malloc(sizeof *S.vch * (nv ? nv : 1));
    S.emark = calloc(ne ? ne : 1, sizeof *S.emark);
    S.vmark = calloc(nv ? nv : 1, sizeof *S.vmark);
    S.fmark = calloc(nfc, sizeof *S.fmark);
    S.fcomp = malloc(sizeof *S.fcomp * nfc);
    S.queue = malloc(sizeof *S.queue * nfc);
    S.sd = malloc(sizeof *S.sd * (ne ? ne * 2 : 1));
    S.sprev = malloc(sizeof *S.sprev * (ne ? ne * 2 : 1));
    S.sstamp = calloc(ne ? ne * 2 : 1, sizeof *S.sstamp);
    S.path = calloc(ne ? ne : 1, 1);
    S.cmark = calloc(nv ? nv : 1, sizeof *S.cmark);
    S.vqueue = malloc(sizeof *S.vqueue * (nv ? nv : 1));
    S.len = malloc(sizeof *S.len * (ne ? ne : 1));
    S.role = malloc(nv ? nv : 1);
    S.rmark = calloc(nv ? nv : 1, sizeof *S.rmark);
    S.hop = malloc(nv ? nv : 1);
    S.hop2 = malloc(nv ? nv : 1);
    S.starts = malloc(sizeof *S.starts * (nv ? nv : 1));
    S.cand = malloc(sizeof *S.cand * (nv ? nv : 1));
    uint32_t* chain = malloc(sizeof *chain * (ne ? ne : 1));
    uint8_t* done = malloc(ne ? ne : 1);
    uint8_t* touched = malloc(A->nch ? (size_t)A->nch : 1);
    bool ok = S.vstart && S.vedge && S.bord && S.bdeg && S.vbad && S.vch && S.emark && S.vmark && S.fmark &&
              S.fcomp && S.queue && S.sd && S.sprev && S.sstamp && S.path && S.cmark && S.vqueue && S.len && S.role && S.rmark && S.hop && S.hop2 && S.starts && S.cand && chain && done && touched;
    if (ok) {
        for (uint32_t e = 0; e < ne; e++) {
            S.vstart[m->edges[e][0] + 1]++;
            S.vstart[m->edges[e][1] + 1]++;
        }
        for (uint32_t v = 0; v < nv; v++) S.vstart[v + 1] += S.vstart[v];
        uint32_t* fill = malloc(sizeof *fill * (nv ? nv : 1));
        ok = fill != NULL;
        if (ok) {
            memcpy(fill, S.vstart, sizeof *fill * nv);
            for (uint32_t e = 0; e < ne; e++) {
                S.vedge[fill[m->edges[e][0]]++] = e;
                S.vedge[fill[m->edges[e][1]]++] = e;
            }
            free(fill);
            for (uint32_t e = 0; e < ne; e++) S.len[e] = edge_length(m, e);
        }
    }
    for (int pass = 0; ok && pass < 4; pass++) {
        // Borders, vertex states
        for (uint32_t v = 0; v < nv; v++) {
            S.bdeg[v] = 0;
            S.vbad[v] = 0;
            S.vch[v][0] = S.vch[v][1] = -1;
        }
        for (uint32_t e = 0; e < ne; e++) {
            S.bord[e] = 0;
            uint32_t nl = A->t.edge_start[e + 1] - A->t.edge_start[e];
            bool bad = A->lock[e] || nl != 2;
            for (uint32_t k = A->t.edge_start[e]; k < A->t.edge_start[e + 1]; k++) {
                uint32_t f = A->t.loop_face[A->t.edge_loops[k]];
                int c = A->in[f] ? A->chart_of[f] : -1;
                if (c < 0) {
                    bad = true;
                    continue;
                }
                for (int j = 0; j < 2; j++) {
                    uint32_t v = m->edges[e][j];
                    if (S.vch[v][0] == c || S.vch[v][1] == c) continue;
                    if (S.vch[v][0] < 0) S.vch[v][0] = c;
                    else if (S.vch[v][1] < 0) S.vch[v][1] = c;
                    else S.vbad[v] = 1; // a third chart
                }
            }
            if (bad) {
                S.vbad[m->edges[e][0]] = S.vbad[m->edges[e][1]] = 1;
                continue;
            }
            uint32_t f1 = A->t.loop_face[A->t.edge_loops[A->t.edge_start[e]]];
            uint32_t f2 = A->t.loop_face[A->t.edge_loops[A->t.edge_start[e] + 1]];
            if (A->chart_of[f1] != A->chart_of[f2]) {
                S.bord[e] = 1;
                for (int j = 0; j < 2; j++)
                    if (S.bdeg[m->edges[e][j]] < 255) S.bdeg[m->edges[e][j]]++;
            }
        }
        memset(done, 0, ne ? ne : 1);
        memset(touched, 0, (size_t)A->nch);
        bool changed = false;
        for (uint32_t e0 = 0; ok && e0 < ne; e0++) {
            if (!S.bord[e0] || done[e0]) continue;
            uint32_t f1 = A->t.loop_face[A->t.edge_loops[A->t.edge_start[e0]]];
            uint32_t f2 = A->t.loop_face[A->t.edge_loops[A->t.edge_start[e0] + 1]];
            int a = A->chart_of[f1], b = A->chart_of[f2];
            if (a > b) {
                int x = a;
                a = b;
                b = x;
            }
            // Walk back from e0 to the chain's start (a junction), or around a closed border.
            uint32_t s = e0 * 2, guard = 0;
#define STR_JUNCTION(v) (S.vbad[v] || S.bdeg[v] != 2)
            for (;;) {
                uint32_t v = edge_tail(m, s);
                if (STR_JUNCTION(v) || guard++ > ne) break;
                uint32_t prev = UINT32_MAX;
                for (uint32_t k = S.vstart[v]; k < S.vstart[v + 1]; k++)
                    if (S.bord[S.vedge[k]] && S.vedge[k] != (s >> 1)) prev = S.vedge[k];
                if (prev == UINT32_MAX || prev == e0) break;
                s = prev * 2 + (m->edges[prev][1] == v ? 0 : 1); // arrives at v
            }
            uint32_t n = 0;
            for (;;) { // forward to the next junction (or back to the start)
                if (n >= ne || done[s >> 1]) break;
                chain[n++] = s;
                done[s >> 1] = 1;
                uint32_t v = edge_head(m, s);
                if (STR_JUNCTION(v)) break;
                uint32_t next = UINT32_MAX;
                for (uint32_t k = S.vstart[v]; k < S.vstart[v + 1]; k++)
                    if (S.bord[S.vedge[k]] && S.vedge[k] != (s >> 1)) next = S.vedge[k];
                if (next == UINT32_MAX) break;
                s = next * 2 + (m->edges[next][0] == v ? 0 : 1);
            }
#undef STR_JUNCTION
            if (n < 3 || touched[a] || touched[b]) continue;
            int r = edge_tail(m, chain[0]) == edge_head(m, chain[n - 1]) ? str_closed(&S, a, b, chain, n)
                                                                         : str_chain(&S, a, b, chain, n);
            if (r < 0) ok = false;
            else if (r == 1) {
                touched[a] = touched[b] = 1;
                changed = true;
            }
        }
        if (!changed) break;
    }
    free(S.vstart);
    free(S.vedge);
    free(S.bord);
    free(S.bdeg);
    free(S.vbad);
    free(S.vch);
    free(S.emark);
    free(S.vmark);
    free(S.fmark);
    free(S.fcomp);
    free(S.queue);
    free(S.sd);
    free(S.sprev);
    free(S.sstamp);
    free(S.path);
    free(S.cmark);
    free(S.vqueue);
    free(S.len);
    free(S.role);
    free(S.rmark);
    free(S.hop);
    free(S.hop2);
    free(S.starts);
    free(S.cand);
    free(chain);
    free(done);
    free(touched);
    return ok;
}

// A starting piece grown from a quad as a rectangle of the quad grid: a whole row or column at a time, while every
// face of it is a quad reached over a smooth edge and keeps facing about the same way as the piece. Its borders run
// along edge loops (pieces grown face by face end in steps wherever the cone cuts the grid). Each face of a side is
// kept with r, its edge toward +i (its next edges point to +j, -i, -j: neighboring quads keep the winding).
typedef struct RectSide {
    uint32_t* f;
    uint8_t* r;
    uint32_t n, cap;
} RectSide;

static bool rect_side_put(RectSide* s, uint32_t f, uint8_t r, bool front) {
    if (s->n + 1 > s->cap) {
        uint32_t cap = s->cap ? s->cap * 2 : 16;
        uint32_t* nf = realloc(s->f, sizeof *nf * cap);
        if (!nf) return false;
        s->f = nf;
        uint8_t* nr = realloc(s->r, cap);
        if (!nr) return false;
        s->r = nr;
        s->cap = cap;
    }
    if (front) {
        memmove(s->f + 1, s->f, sizeof *s->f * s->n);
        memmove(s->r + 1, s->r, s->n);
        s->f[0] = f;
        s->r[0] = r;
    } else {
        s->f[s->n] = f;
        s->r[s->n] = r;
    }
    s->n++;
    return true;
}

static bool auto_grow_rect(Auto* A, uint32_t seed, int piece, int* grown, float cos_cone, vec3* dir) {
    const Mesh* m = A->m;
    RectSide side[4] = { { 0 } }, row = { 0 };
    bool ok = true;
    for (int d = 0; d < 4 && ok; d++) ok = rect_side_put(&side[d], seed, 0, false);
    grown[seed] = piece;
    for (int idle = 0; ok && idle < 4;) {
        for (int d = 0; d < 4 && ok; d++) {
            RectSide* s = &side[d];
            row.n = 0;
            vec3 dn = v3_norm(*dir);
            bool grow = true;
            for (uint32_t t = 0; t < s->n && grow && ok; t++) {
                uint32_t f = s->f[t], l = m->face_start[f] + ((s->r[t] + d) & 3), e = A->t.loop_edge[l];
                uint32_t o = A->lock[e] || A->sharp[e] ? UINT32_MAX : edge_other(&A->t, e, l);
                uint32_t g = o == UINT32_MAX ? 0 : A->t.loop_face[o];
                grow = o != UINT32_MAX && A->in[g] && grown[g] < 0 && m->face_size[g] == 4 &&
                       v3_dot(A->t.fn[g], dn) >= cos_cone;
                if (!grow) break;
                grown[g] = piece; // for now (also catches a face reached twice)
                ok = rect_side_put(&row, g, (uint8_t)((o - m->face_start[g] + 8 - d - 2) & 3), false);
            }
            // The new faces must form a row of the grid: each next to the following one along the side.
            uint32_t along = (d & 1) ? 0 : 1;
            for (uint32_t t = 0; grow && t + 1 < row.n; t++) {
                uint32_t g = row.f[t], l = m->face_start[g] + ((row.r[t] + along) & 3), e = A->t.loop_edge[l];
                uint32_t o = edge_other(&A->t, e, l);
                grow = o != UINT32_MAX && A->t.loop_face[o] == row.f[t + 1];
            }
            if (!grow || row.n != s->n) {
                for (uint32_t t = 0; t < row.n; t++) grown[row.f[t]] = -1;
                idle++;
                if (idle >= 4) break;
                continue;
            }
            idle = 0;
            for (uint32_t t = 0; t < row.n; t++) *dir = v3_add(*dir, v3_scale(A->t.fn[row.f[t]], A->t.fa[row.f[t]] + 1e-12f));
            // The row becomes the side; its ends join the two sides across (+i and -i rows are ordered along +j,
            // +j and -j rows along +i).
            int lo = (d & 1) ? 2 : 3, hi = (d & 1) ? 0 : 1;
            bool front = d >= 2;
            ok = rect_side_put(&side[hi], row.f[row.n - 1], row.r[row.n - 1], front) &&
                 rect_side_put(&side[lo], row.f[0], row.r[0], front);
            RectSide x = *s;
            *s = row;
            row = x;
        }
    }
    for (int d = 0; d < 4; d++) {
        free(side[d].f);
        free(side[d].r);
    }
    free(row.f);
    free(row.r);
    return ok;
}

bool uv_auto_unwrap(Mesh* m, const UvAutoOptions* o, UvResult* r) {
    double t0 = tl_time_seconds();
    if (r) memset(r, 0, sizeof *r);
    if (!m->face_count) return false;
    Auto A;
    memset(&A, 0, sizeof A);
    A.m = m;
    A.o = o;
    if (!topo_init(&A.t, m)) return false;
    A.maxev = tl_cpu_count();
    A.maxev = A.maxev < 1 ? 1 : (A.maxev > 16 ? 16 : A.maxev);
    A.ev = calloc((size_t)A.maxev, sizeof *A.ev);
    uint32_t ne = m->edge_count ? m->edge_count : 1, nfc = m->face_count;
    A.in = face_mask(m, o->selected_only);
    A.lock = calloc(ne, 1);
    A.sharp = calloc(ne, 1);
    A.cut = calloc(ne, 1);
    A.cost = malloc(sizeof *A.cost * ne);
    A.chart_of = malloc(sizeof *A.chart_of * nfc);
    int* label = malloc(sizeof *label * nfc);
    uint32_t* queue = malloc(sizeof *queue * nfc);
    AreaIdx* order = malloc(sizeof *order * nfc);
    uint8_t* seam = calloc(ne, 1);
    int* island = malloc(sizeof *island * nfc);
    Islands is = { 0 };
    bool ok = false;
    if (!A.in || !A.lock || !A.sharp || !A.cut || !A.cost || !A.chart_of || !label || !queue || !order || !seam ||
        !island || !A.ev || !eval_init(&A.ev[0], &A))
        goto done;
    A.nev = 1;
    A.ev[0].threads = A.maxev; // alone, an evaluation factors on every thread
    for (uint32_t f = 0; f < nfc; f++) {
        A.chart_of[f] = -1;
        label[f] = -1;
    }
    // Edges: what may be crossed, creases, and what a cut there costs.
    float cos_sharp = cosf(TL_DEG2RAD(clampf(o->sharp_angle, 1.0f, 179.0f)));
    for (uint32_t e = 0; e < m->edge_count; e++) {
        float len = edge_length(m, e);
        A.cost[e] = len + 1e-6f;
        if (A.t.edge_start[e + 1] - A.t.edge_start[e] != 2) {
            A.lock[e] = 1; // boundary or non-manifold
            continue;
        }
        uint32_t f1 = A.t.loop_face[A.t.edge_loops[A.t.edge_start[e]]];
        uint32_t f2 = A.t.loop_face[A.t.edge_loops[A.t.edge_start[e] + 1]];
        if (!A.in[f1] || !A.in[f2]) {
            A.lock[e] = 1;
            continue;
        }
        if (o->keep_seams && mesh_edge_seam(m, e)) A.lock[e] = A.cut[e] = 1;
        vec3 n1 = A.t.fn[f1], n2 = A.t.fn[f2];
        float d = clampf(v3_dot(n1, n2), -1.0f, 1.0f), ang = acosf(d);
        A.sharp[e] = d < cos_sharp;
        bool concave = v3_dot(v3_sub(mesh_face_center(m, f2), mesh_face_center(m, f1)), n1) > 1e-6f * len;
        float w = 1.0f;
        if (concave) w /= 1.0f + 3.0f * sinf(fminf(ang, TL_PI * 0.5f)); // hidden in the crease
        else if (A.sharp[e]) w *= 0.7f;                                  // along a hard edge
        vec3 na = v3_norm(v3_add(n1, n2));
        float front = fmaxf(0.0f, -na.y), top = fmaxf(0.0f, na.z), bottom = fmaxf(0.0f, -na.z);
        w *= (1.0f + 0.8f * front + 0.4f * top) * (1.0f - 0.35f * bottom); // out of sight: behind and below
        A.cost[e] = len * w + 1e-6f;
    }
    // 1. Starting pieces: grown from the biggest faces over smooth edges while the faces keep facing about the same way.
    uint32_t nin = 0;
    for (uint32_t f = 0; f < nfc; f++)
        if (A.in[f]) order[nin++] = (AreaIdx){ A.t.fa[f], f };
    if (!nin) goto done;
    qsort(order, nin, sizeof *order, cmp_area_desc);
    const float cos_cone = cosf(TL_DEG2RAD(50.0f));
    int* grown = island; // scratch: piece of each face
    for (uint32_t f = 0; f < nfc; f++) grown[f] = -1;
    int npieces = 0;
    for (uint32_t i = 0; i < nin; i++) {
        uint32_t seed = order[i].f;
        if (grown[seed] >= 0) continue;
        int piece = npieces++;
        vec3 dir = v3_scale(A.t.fn[seed], A.t.fa[seed] + 1e-12f);
        if (m->face_size[seed] == 4) {
            if (!auto_grow_rect(&A, seed, piece, grown, cos_cone, &dir)) goto done;
            continue;
        }
        uint32_t qh = 0, qt = 0;
        queue[qt++] = seed;
        grown[seed] = piece;
        while (qh < qt) {
            uint32_t f = queue[qh++];
            vec3 dn = v3_norm(dir);
            for (uint32_t k = 0; k < m->face_size[f]; k++) {
                uint32_t l = m->face_start[f] + k, e = A.t.loop_edge[l];
                if (A.lock[e] || A.sharp[e]) continue;
                uint32_t oth = edge_other(&A.t, e, l);
                if (oth == UINT32_MAX) continue;
                uint32_t g = A.t.loop_face[oth];
                if (grown[g] >= 0 || !A.in[g] || v3_dot(A.t.fn[g], dn) < cos_cone) continue;
                grown[g] = piece;
                dir = v3_add(dir, v3_scale(A.t.fn[g], A.t.fa[g] + 1e-12f));
                queue[qt++] = g;
            }
        }
    }
    // Smoother borders: a face with most of its smooth neighbors in another piece joins it (no teeth along the
    // seams, which then follow the edge loops).
    for (int pass = 0; pass < 4; pass++) {
        uint32_t moved = 0;
        for (uint32_t f = 0; f < nfc; f++) {
            if (!A.in[f]) continue;
            int pc[8], cnt[8], np = 0, own = 0, sides = 0;
            for (uint32_t k = 0; k < m->face_size[f] && np < 8; k++) {
                uint32_t l = m->face_start[f] + k, e = A.t.loop_edge[l];
                if (A.lock[e] || A.sharp[e]) continue;
                uint32_t oth = edge_other(&A.t, e, l);
                if (oth == UINT32_MAX) continue;
                int p = grown[A.t.loop_face[oth]];
                sides++;
                if (p == grown[f]) {
                    own++;
                    continue;
                }
                int j = 0;
                while (j < np && pc[j] != p) j++;
                if (j == np) {
                    pc[np] = p;
                    cnt[np++] = 0;
                }
                cnt[j]++;
            }
            int best = -1, bc = 0;
            for (int j = 0; j < np; j++)
                if (cnt[j] > bc) {
                    bc = cnt[j];
                    best = pc[j];
                }
            if (best >= 0 && bc > own && bc * 2 > sides) {
                grown[f] = best;
                moved++;
            }
        }
        if (!moved) break;
    }
    // 2. Each connected part of a piece becomes one or more charts that flatten cleanly.
    for (uint32_t f = 0; f < nfc; f++) label[f] = -1;
    for (uint32_t i = 0; i < nin; i++) {
        uint32_t seed = order[i].f;
        if (label[seed] == -2) continue;
        int piece = grown[seed];
        uint32_t qh = 0, qt = 0;
        queue[qt++] = seed;
        label[seed] = -2;
        while (qh < qt) {
            uint32_t f = queue[qh++];
            for (uint32_t k = 0; k < m->face_size[f]; k++) {
                uint32_t l = m->face_start[f] + k, e = A.t.loop_edge[l];
                if (A.lock[e]) continue;
                uint32_t oth = edge_other(&A.t, e, l);
                if (oth == UINT32_MAX) continue;
                uint32_t g = A.t.loop_face[oth];
                if (label[g] == -2 || grown[g] != piece) continue;
                label[g] = -2;
                queue[qt++] = g;
            }
        }
        uint32_t* faces = malloc(sizeof *faces * qt);
        if (!faces) goto done;
        memcpy(faces, queue, sizeof *faces * qt);
        for (uint32_t k = 0; k < qt; k++) label[faces[k]] = -1; // auto_settle's scratch
        if (!auto_settle(&A, faces, qt, label)) goto done;
        for (uint32_t k = 0; k < qt; k++) label[queue[k]] = -2;
    }
    // 3. Merge neighbors while they stay clean, then clean and straighten the borders.
    if (!auto_merge(&A) || !auto_smooth(&A, label) || !auto_straighten(&A)) goto done;
    // 4. Seams: between charts, and the cuts inside them. Seams outside the unwrapped faces stay as they were.
    uint32_t nseams = 0;
    for (uint32_t e = 0; e < m->edge_count; e++) {
        seam[e] = mesh_edge_seam(m, e);
        if (A.t.edge_start[e + 1] - A.t.edge_start[e] != 2) continue;
        uint32_t f1 = A.t.loop_face[A.t.edge_loops[A.t.edge_start[e]]];
        uint32_t f2 = A.t.loop_face[A.t.edge_loops[A.t.edge_start[e] + 1]];
        if (!A.in[f1] || !A.in[f2]) continue;
        seam[e] = A.chart_of[f1] != A.chart_of[f2] || A.cut[e];
        m->eflag[e] = (uint8_t)(seam[e] ? m->eflag[e] | MESH_EDGE_SEAM : m->eflag[e] & ~MESH_EDGE_SEAM);
        nseams += seam[e];
    }
    m->overlay_dirty = true;
    // 5. Final flattening of each chart, straightened when it is a clean grid of quads.
    int nisl = 0;
    for (uint32_t f = 0; f < nfc; f++) island[f] = -1;
    for (int c = 0; c < A.nch; c++) {
        if (!A.ch[c].alive || !A.ch[c].nf) continue;
        Chart ch;
        if (!chart_build(&A.t, A.ch[c].f, A.ch[c].nf, seam, NULL, false, &ch)) goto done;
        ch.threads = A.maxev;
        if (!chart_flatten(&ch, UV_MIN_STRETCH, 10)) {
            chart_free(&ch);
            goto done;
        }
        int flips = 0;
        chart_distortion(&ch, &flips);
        if (flips > 0 || chart_overlaps(&ch)) { // rare: the conformal map alone
            chart_flatten(&ch, UV_CONFORMAL, 0);
        }
        if (o->straighten && chart_try_straighten(&A.t, &ch, seam) && r) r->straightened++;
        chart_write(m, &ch);
        chart_free(&ch);
        for (uint32_t k = 0; k < A.ch[c].nf; k++) island[A.ch[c].f[k]] = nisl;
        nisl++;
    }
    // 6. Same texel density everywhere, packed.
    if (!islands_from_ids(m, island, nisl, &is)) goto done;
    islands_average_scale(m, &is);
    islands_pack(m, &is, o->margin, true);
    mesh_uv_changed(m);
    if (r) {
        r->islands = nisl;
        r->seams = nseams;
        r->faces = nin;
    }
    finish_result(m, A.in, r, t0);
    ok = true;
done:
    islands_free(&is);
    for (int c = 0; c < A.nch; c++) free(A.ch[c].f);
    free(A.ch);
    for (int i = 0; A.ev && i < A.maxev; i++) eval_free(&A.ev[i]); // (partly initialized ones too)
    free(A.ev);
    free(A.in);
    free(A.lock);
    free(A.sharp);
    free(A.cut);
    free(A.cost);
    free(A.chart_of);
    free(label);
    free(queue);
    free(order);
    free(seam);
    free(island);
    topo_free(&A.t);
    return ok;
}

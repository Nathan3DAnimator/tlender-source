// Multires (Blender's Multiresolution modifier, ZBrush's subdivision levels). The mesh holds the current level; the
// Multires keeps the base level's topology and attributes, the positions of the levels below the current one and the
// displacements of the levels above it, each in the local frame (normal, tangent) of the smooth surface of the level
// below. Going up a level: subdivide the current positions and add that level's displacement back; going down: fit
// the lower level to the sculpted surface (so the next subdivision lands on it) and keep the rest as displacement.
// A Multires is never changed in place: every operation makes a new one sharing the unchanged arrays (refcounted),
// so undo steps can hold them. Levels follow the Catmull-Clark numbering of mod_subsurf.c: a child level's vertices
// are the parent's vertices, then one per edge, then one per face; its faces one per parent corner.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "mesh_topo.h"
#include "platform.h"
#include "sculpt.h"
#include "sculpt_intern.h"

#define MR_MAX 12
#define MR_CHUNK 8192

// --- refcounted arrays ---

typedef struct MrArr {
    volatile int32_t refs;
    size_t bytes;
    uint8_t data[];
} MrArr;

static MrArr* arr_new(size_t bytes) {
    MrArr* a = malloc(sizeof *a + (bytes ? bytes : 1));
    if (!a) return NULL;
    a->refs = 1;
    a->bytes = bytes;
    return a;
}

static MrArr* arr_from(const void* p, size_t bytes) {
    if (!p) return NULL;
    MrArr* a = arr_new(bytes);
    if (a) memcpy(a->data, p, bytes);
    return a;
}

static MrArr* arr_ref(MrArr* a) {
    if (a) tl_atomic_add(&a->refs, 1);
    return a;
}

static void arr_unref(MrArr* a) {
    if (a && tl_atomic_add(&a->refs, -1) == 0) free(a);
}

#define ARR(a, T) ((T*)((a)->data))

// --- levels ---

// A level's topology and its per-corner / per-face data
typedef struct MrTopo {
    uint32_t nv, nf, nl, ne;
    uint32_t *fstart, *fsize, *loops;
    uint32_t (*edges)[2];
    uint32_t* ledge;   // per loop: the edge from its vertex to the next corner's
    uint32_t* lface;   // per loop: its face
    uint32_t* efc;     // per edge: its faces (count)
    uint32_t (*ef)[2]; // its first two faces
    uint32_t* vstart;  // per vertex: its loops (CSR)
    uint32_t* vloops;
    uint32_t* ve_start; // per vertex: its edges (CSR)
    uint32_t* ve;
} MrTopo;

struct Multires {
    volatile int32_t refcount;
    int top, cur;
    uint8_t mode[MR_MAX];
    uint32_t nv[MR_MAX], nf[MR_MAX];
    // the base level: topology and attributes as it was subdivided
    MrArr *b_fstart, *b_fsize, *b_loops, *b_uv, *b_fmat, *b_fflag;
    bool b_has_uv;
    MrArr* P[MR_MAX];     // positions of the levels below the current one (vec3)
    MrArr* D[MR_MAX];     // displacements of the levels above it (vec3, tangent / bitangent / normal)
    MrArr* mask[MR_MAX];  // the mask and face sets of the levels above as they were left (NULL: from below)
    MrArr* fset[MR_MAX];
    MrArr* surf;          // the smooth surface of the level below on the current level's vertices (vec3)
};

static void topo_free(MrTopo* t) {
    free(t->fstart), free(t->fsize), free(t->loops), free(t->edges), free(t->ledge), free(t->lface), free(t->efc);
    free(t->ef), free(t->vstart), free(t->vloops), free(t->ve_start), free(t->ve);
    memset(t, 0, sizeof *t);
}

static int cmp_key(const void* a, const void* b) {
    uint64_t x = *(const uint64_t*)a, y = *(const uint64_t*)b;
    return x < y ? -1 : (x > y);
}

// Edges of a base topology: the unique vertex pairs sorted (deterministic)
static bool topo_edges_sorted(MrTopo* t) {
    uint64_t* k = malloc(sizeof *k * (t->nl ? t->nl : 1));
    if (!k) return false;
    for (uint32_t f = 0; f < t->nf; f++)
        for (uint32_t i = 0; i < t->fsize[f]; i++) {
            uint32_t l = t->fstart[f] + i, a = t->loops[l], b = t->loops[t->fstart[f] + (i + 1) % t->fsize[f]];
            k[l] = a < b ? ((uint64_t)a << 32) | b : ((uint64_t)b << 32) | a;
        }
    uint64_t* s = malloc(sizeof *s * (t->nl ? t->nl : 1));
    if (!s) {
        free(k);
        return false;
    }
    memcpy(s, k, sizeof *s * t->nl);
    qsort(s, t->nl, sizeof *s, cmp_key);
    uint32_t ne = 0;
    for (uint32_t i = 0; i < t->nl; i++)
        if (!ne || s[ne - 1] != s[i]) s[ne++] = s[i];
    t->ne = ne;
    t->edges = malloc(sizeof *t->edges * (ne ? ne : 1));
    t->ledge = malloc(sizeof *t->ledge * (t->nl ? t->nl : 1));
    bool ok = t->edges && t->ledge;
    for (uint32_t e = 0; ok && e < ne; e++) t->edges[e][0] = (uint32_t)(s[e] >> 32), t->edges[e][1] = (uint32_t)s[e];
    for (uint32_t l = 0; ok && l < t->nl; l++) { // binary search of each loop's key
        uint32_t lo = 0, hi = ne;
        while (lo < hi) {
            uint32_t mid = (lo + hi) / 2;
            if (s[mid] < k[l]) lo = mid + 1;
            else hi = mid;
        }
        t->ledge[l] = lo;
    }
    free(k);
    free(s);
    return ok;
}

// The adjacency the subdivision rules need
static bool topo_adjacency(MrTopo* t) {
    t->lface = malloc(sizeof *t->lface * (t->nl ? t->nl : 1));
    t->efc = calloc(t->ne ? t->ne : 1, sizeof *t->efc);
    t->ef = malloc(sizeof *t->ef * (t->ne ? t->ne : 1));
    t->vstart = calloc((size_t)t->nv + 1, sizeof *t->vstart);
    t->vloops = malloc(sizeof *t->vloops * (t->nl ? t->nl : 1));
    t->ve_start = calloc((size_t)t->nv + 1, sizeof *t->ve_start);
    t->ve = malloc(sizeof *t->ve * (2 * (size_t)t->ne + 1));
    uint32_t* fill = malloc(sizeof *fill * ((size_t)t->nv + 1));
    if (!t->lface || !t->efc || !t->ef || !t->vstart || !t->vloops || !t->ve_start || !t->ve || !fill) {
        free(fill);
        return false;
    }
    for (uint32_t f = 0; f < t->nf; f++)
        for (uint32_t l = t->fstart[f]; l < t->fstart[f] + t->fsize[f]; l++) t->lface[l] = f;
    for (uint32_t e = 0; e < t->ne; e++) t->ef[e][0] = t->ef[e][1] = UINT32_MAX;
    for (uint32_t l = 0; l < t->nl; l++) {
        uint32_t e = t->ledge[l];
        if (t->efc[e] < 2) t->ef[e][t->efc[e]] = t->lface[l];
        t->efc[e]++;
        t->vstart[t->loops[l] + 1]++;
    }
    for (uint32_t v = 0; v < t->nv; v++) t->vstart[v + 1] += t->vstart[v];
    memcpy(fill, t->vstart, sizeof *fill * t->nv);
    for (uint32_t l = 0; l < t->nl; l++) t->vloops[fill[t->loops[l]]++] = l;
    for (uint32_t e = 0; e < t->ne; e++) t->ve_start[t->edges[e][0] + 1]++, t->ve_start[t->edges[e][1] + 1]++;
    for (uint32_t v = 0; v < t->nv; v++) t->ve_start[v + 1] += t->ve_start[v];
    memcpy(fill, t->ve_start, sizeof *fill * t->nv);
    for (uint32_t e = 0; e < t->ne; e++) t->ve[fill[t->edges[e][0]]++] = e, t->ve[fill[t->edges[e][1]]++] = e;
    free(fill);
    return true;
}

// The child topology (mod_subsurf.c's numbering): faces one per parent loop, edges 2e / 2e + 1 and one per loop
static bool topo_child(const MrTopo* L, MrTopo* C) {
    memset(C, 0, sizeof *C);
    C->nv = L->nv + L->ne + L->nf;
    C->nf = L->nl;
    C->nl = 4 * L->nl;
    C->ne = 2 * L->ne + L->nl;
    C->fstart = malloc(sizeof *C->fstart * (C->nf ? C->nf : 1));
    C->fsize = malloc(sizeof *C->fsize * (C->nf ? C->nf : 1));
    C->loops = malloc(sizeof *C->loops * (C->nl ? C->nl : 1));
    C->ledge = malloc(sizeof *C->ledge * (C->nl ? C->nl : 1));
    C->edges = malloc(sizeof *C->edges * (C->ne ? C->ne : 1));
    if (!C->fstart || !C->fsize || !C->loops || !C->ledge || !C->edges) return false;
    for (uint32_t l = 0; l < L->nl; l++) {
        uint32_t f = L->lface[l], s = L->fstart[f], n = L->fsize[f];
        uint32_t lp = l > s ? l - 1 : s + n - 1;
        uint32_t v = L->loops[l], en = L->ledge[l], ep = L->ledge[lp];
        uint32_t cl = 4 * l;
        C->fstart[l] = cl;
        C->fsize[l] = 4;
        C->loops[cl + 0] = v;
        C->loops[cl + 1] = L->nv + en;
        C->loops[cl + 2] = L->nv + L->ne + f;
        C->loops[cl + 3] = L->nv + ep;
        C->ledge[cl + 0] = L->edges[en][0] == v ? 2 * en : 2 * en + 1;
        C->ledge[cl + 1] = 2 * L->ne + l;
        C->ledge[cl + 2] = 2 * L->ne + lp;
        C->ledge[cl + 3] = L->edges[ep][0] == v ? 2 * ep : 2 * ep + 1;
        C->edges[2 * L->ne + l][0] = L->nv + en;
        C->edges[2 * L->ne + l][1] = L->nv + L->ne + f;
    }
    for (uint32_t e = 0; e < L->ne; e++) {
        C->edges[2 * e][0] = L->edges[e][0];
        C->edges[2 * e][1] = L->nv + e;
        C->edges[2 * e + 1][0] = L->nv + e;
        C->edges[2 * e + 1][1] = L->edges[e][1];
    }
    return topo_adjacency(C);
}

typedef struct SubJob {
    const MrTopo* L;
    const vec3* P;
    vec3* out;
    const vec3* F; // face points
    int mode;
} SubJob;

static void sub_faces(void* arg, int c) {
    SubJob* j = arg;
    const MrTopo* L = j->L;
    uint32_t a = (uint32_t)c * MR_CHUNK, b = a + MR_CHUNK < L->nf ? a + MR_CHUNK : L->nf;
    for (uint32_t f = a; f < b; f++) {
        vec3 s = v3(0, 0, 0);
        for (uint32_t l = L->fstart[f]; l < L->fstart[f] + L->fsize[f]; l++) s = v3_add(s, j->P[L->loops[l]]);
        j->out[L->nv + L->ne + f] = v3_scale(s, 1.0f / (float)L->fsize[f]);
    }
}

static void sub_edges(void* arg, int c) {
    SubJob* j = arg;
    const MrTopo* L = j->L;
    uint32_t a = (uint32_t)c * MR_CHUNK, b = a + MR_CHUNK < L->ne ? a + MR_CHUNK : L->ne;
    for (uint32_t e = a; e < b; e++) {
        vec3 p0 = j->P[L->edges[e][0]], p1 = j->P[L->edges[e][1]];
        vec3 mid = v3_scale(v3_add(p0, p1), 0.5f);
        if (j->mode == MULTIRES_CATMULL_CLARK && L->efc[e] == 2)
            mid = v3_scale(v3_add(v3_add(p0, p1), v3_add(j->F[L->nv + L->ne + L->ef[e][0]], j->F[L->nv + L->ne + L->ef[e][1]])), 0.25f);
        j->out[L->nv + e] = mid;
    }
}

static void sub_verts(void* arg, int c) {
    SubJob* j = arg;
    const MrTopo* L = j->L;
    uint32_t a = (uint32_t)c * MR_CHUNK, b = a + MR_CHUNK < L->nv ? a + MR_CHUNK : L->nv;
    for (uint32_t v = a; v < b; v++) {
        vec3 p = j->P[v];
        if (j->mode != MULTIRES_CATMULL_CLARK) {
            j->out[v] = p;
            continue;
        }
        uint32_t e0 = L->ve_start[v], e1 = L->ve_start[v + 1], n = e1 - e0;
        uint32_t nf = L->vstart[v + 1] - L->vstart[v];
        int nb = 0;
        uint32_t bn[2] = { v, v };
        for (uint32_t i = e0; i < e1; i++) {
            uint32_t e = L->ve[i];
            if (L->efc[e] != 2) {
                if (nb < 2) bn[nb] = L->edges[e][0] == v ? L->edges[e][1] : L->edges[e][0];
                nb++;
            }
        }
        if (nb >= 2) { // boundary: the crease rule (corners stay)
            j->out[v] = nb == 2 && nf > 1 ? v3_scale(v3_add(v3_add(j->P[bn[0]], j->P[bn[1]]), v3_scale(p, 6.0f)), 0.125f) : p;
            if (nb == 2 && nf == 1) j->out[v] = p;
            continue;
        }
        if (!n || !nf) {
            j->out[v] = p;
            continue;
        }
        vec3 Q = v3(0, 0, 0), R = v3(0, 0, 0);
        for (uint32_t i = L->vstart[v]; i < L->vstart[v + 1]; i++) Q = v3_add(Q, j->F[L->nv + L->ne + L->lface[L->vloops[i]]]);
        for (uint32_t i = e0; i < e1; i++) {
            uint32_t e = L->ve[i];
            R = v3_add(R, v3_scale(v3_add(p, j->P[L->edges[e][0] == v ? L->edges[e][1] : L->edges[e][0]]), 0.5f));
        }
        float fn = (float)n;
        j->out[v] = v3_scale(v3_add(v3_add(v3_scale(Q, 1.0f / (float)nf), v3_scale(R, 2.0f / fn)), v3_scale(p, fn - 3.0f)), 1.0f / fn);
    }
}

// The positions of the child level of L from P
static bool subdivide_positions(const MrTopo* L, const vec3* P, vec3* out, int mode) {
    SubJob j = { L, P, out, out, mode };
    int fc = (int)((L->nf + MR_CHUNK - 1) / MR_CHUNK), ec = (int)((L->ne + MR_CHUNK - 1) / MR_CHUNK);
    int vc = (int)((L->nv + MR_CHUNK - 1) / MR_CHUNK);
#define RUN(n, fn) do { if ((n) > 1) tl_parallel_for((n), (fn), &j); else if (n) (fn)(&j, 0); } while (0)
    RUN(fc, sub_faces);
    RUN(ec, sub_edges);
    RUN(vc, sub_verts);
#undef RUN
    return true;
}

// The frames of a level's vertices on positions S: the normal (area-weighted, the level's faces), the tangent toward
// the vertex's first corner's next vertex
typedef struct FrameJob {
    const MrTopo* T;
    const vec3* S;
    vec3* n;   // out
    vec3* t;
} FrameJob;

static void frames_chunk(void* arg, int c) {
    FrameJob* j = arg;
    const MrTopo* T = j->T;
    uint32_t a = (uint32_t)c * MR_CHUNK, b = a + MR_CHUNK < T->nv ? a + MR_CHUNK : T->nv;
    for (uint32_t v = a; v < b; v++) {
        vec3 n = v3(0, 0, 0);
        uint32_t first = UINT32_MAX;
        for (uint32_t i = T->vstart[v]; i < T->vstart[v + 1]; i++) {
            uint32_t l = T->vloops[i], f = T->lface[l], s = T->fstart[f], k = T->fsize[f];
            uint32_t ln = l + 1 < s + k ? l + 1 : s, lp = l > s ? l - 1 : s + k - 1;
            n = v3_add(n, v3_cross(v3_sub(j->S[T->loops[ln]], j->S[v]), v3_sub(j->S[T->loops[lp]], j->S[v])));
            if (first == UINT32_MAX || l < first) first = l;
        }
        float ln = v3_len(n);
        n = ln > 1e-30f ? v3_scale(n, 1.0f / ln) : v3(0, 0, 1);
        vec3 t = v3(1, 0, 0);
        if (first != UINT32_MAX) {
            uint32_t f = T->lface[first], s = T->fstart[f], k = T->fsize[f];
            uint32_t nx = first + 1 < s + k ? first + 1 : s;
            t = v3_sub(j->S[T->loops[nx]], j->S[v]);
        }
        t = v3_sub(t, v3_scale(n, v3_dot(t, n)));
        float lt = v3_len(t);
        t = lt > 1e-30f ? v3_scale(t, 1.0f / lt) : sculpt_perp(n);
        j->n[v] = n;
        j->t[v] = t;
    }
}

static bool frames(const MrTopo* T, const vec3* S, vec3** n, vec3** t) {
    *n = malloc(sizeof **n * (T->nv ? T->nv : 1));
    *t = malloc(sizeof **t * (T->nv ? T->nv : 1));
    if (!*n || !*t) return false;
    FrameJob j = { T, S, *n, *t };
    int vc = (int)((T->nv + MR_CHUNK - 1) / MR_CHUNK);
    if (vc > 1) tl_parallel_for(vc, frames_chunk, &j);
    else if (vc) frames_chunk(&j, 0);
    return true;
}

// --- the Multires object ---

void multires_free(struct Multires* mr) {
    if (!mr || tl_atomic_add(&mr->refcount, -1) != 0) return;
    arr_unref(mr->b_fstart), arr_unref(mr->b_fsize), arr_unref(mr->b_loops), arr_unref(mr->b_uv), arr_unref(mr->b_fmat);
    arr_unref(mr->b_fflag);
    for (int l = 0; l < MR_MAX; l++) arr_unref(mr->P[l]), arr_unref(mr->D[l]), arr_unref(mr->mask[l]), arr_unref(mr->fset[l]);
    arr_unref(mr->surf);
    free(mr);
}

struct Multires* multires_ref(struct Multires* mr) {
    if (mr) tl_atomic_add(&mr->refcount, 1);
    return mr;
}

// A copy sharing every array (one more reference each)
static struct Multires* mr_clone(const struct Multires* src) {
    struct Multires* mr = malloc(sizeof *mr);
    if (!mr) return NULL;
    *mr = *src;
    mr->refcount = 1;
    arr_ref(mr->b_fstart), arr_ref(mr->b_fsize), arr_ref(mr->b_loops), arr_ref(mr->b_uv), arr_ref(mr->b_fmat), arr_ref(mr->b_fflag);
    for (int l = 0; l < MR_MAX; l++) arr_ref(mr->P[l]), arr_ref(mr->D[l]), arr_ref(mr->mask[l]), arr_ref(mr->fset[l]);
    arr_ref(mr->surf);
    return mr;
}

static struct Multires* mr_get(const Mesh* m) { return m->sd ? m->sd->mr : NULL; }

static void mr_set(Mesh* m, struct Multires* mr) {
    MeshSculptData* sd = sculpt_data_get(m);
    if (!sd) {
        multires_free(mr);
        return;
    }
    multires_free(sd->mr);
    sd->mr = mr;
    sd->revision++;
}

int multires_levels(const Mesh* m) {
    const struct Multires* mr = mr_get(m);
    return mr ? mr->top + 1 : 0;
}

int multires_level(const Mesh* m) {
    const struct Multires* mr = mr_get(m);
    return mr ? mr->cur : 0;
}

bool multires_valid(const Mesh* m) {
    const struct Multires* mr = mr_get(m);
    return mr && m->vert_count == mr->nv[mr->cur] && m->face_count == mr->nf[mr->cur];
}

// The base level's topology
static bool base_topo(const struct Multires* mr, MrTopo* t) {
    memset(t, 0, sizeof *t);
    t->nv = mr->nv[0];
    t->nf = mr->nf[0];
    t->nl = (uint32_t)(mr->b_loops->bytes / sizeof(uint32_t));
    t->fstart = malloc(mr->b_fstart->bytes + 4);
    t->fsize = malloc(mr->b_fsize->bytes + 4);
    t->loops = malloc(mr->b_loops->bytes + 4);
    if (!t->fstart || !t->fsize || !t->loops) return false;
    memcpy(t->fstart, mr->b_fstart->data, mr->b_fstart->bytes);
    memcpy(t->fsize, mr->b_fsize->data, mr->b_fsize->bytes);
    memcpy(t->loops, mr->b_loops->data, mr->b_loops->bytes);
    return topo_edges_sorted(t) && topo_adjacency(t);
}

// The topology of a level (the base subdivided `level` times)
static bool level_topo(const struct Multires* mr, int level, MrTopo* t) {
    if (!base_topo(mr, t)) return false;
    for (int l = 1; l <= level; l++) {
        MrTopo c;
        if (!topo_child(t, &c)) {
            topo_free(&c);
            return false;
        }
        topo_free(t);
        *t = c;
    }
    return true;
}

// Per-corner UVs and face attributes of a level from the base's (the corners' interpolation of mod_subsurf.c)
typedef struct LevelAttrs {
    float (*uv)[2];
    uint16_t* fmat;
    uint8_t* fflag;
} LevelAttrs;

static bool level_attrs(const struct Multires* mr, int level, LevelAttrs* a) {
    MrTopo t;
    if (!base_topo(mr, &t)) {
        topo_free(&t);
        return false;
    }
    uint32_t nl = t.nl, nf = t.nf;
    float(*uv)[2] = malloc(sizeof *uv * (nl ? nl : 1));
    uint16_t* fmat = malloc(sizeof *fmat * (nf ? nf : 1));
    uint8_t* fflag = malloc(nf ? nf : 1);
    if (!uv || !fmat || !fflag) {
        free(uv), free(fmat), free(fflag);
        topo_free(&t);
        return false;
    }
    if (mr->b_uv) memcpy(uv, mr->b_uv->data, sizeof *uv * nl);
    else memset(uv, 0, sizeof *uv * nl);
    memcpy(fmat, mr->b_fmat->data, sizeof *fmat * nf);
    memcpy(fflag, mr->b_fflag->data, nf);
    for (int l = 1; l <= level; l++) {
        MrTopo c;
        if (!topo_child(&t, &c)) {
            topo_free(&c);
            topo_free(&t);
            free(uv), free(fmat), free(fflag);
            return false;
        }
        float(*cuv)[2] = malloc(sizeof *cuv * (c.nl ? c.nl : 1));
        uint16_t* cmat = malloc(sizeof *cmat * (c.nf ? c.nf : 1));
        uint8_t* cfl = malloc(c.nf ? c.nf : 1);
        if (!cuv || !cmat || !cfl) {
            free(cuv), free(cmat), free(cfl);
            topo_free(&c);
            topo_free(&t);
            free(uv), free(fmat), free(fflag);
            return false;
        }
        for (uint32_t q = 0; q < t.nl; q++) {
            uint32_t f = t.lface[q], s = t.fstart[f], n = t.fsize[f];
            uint32_t qn = q + 1 < s + n ? q + 1 : s, qp = q > s ? q - 1 : s + n - 1;
            float fu = 0, fv = 0;
            for (uint32_t k = s; k < s + n; k++) fu += uv[k][0], fv += uv[k][1];
            fu /= (float)n, fv /= (float)n;
            uint32_t cl = 4 * q;
            cuv[cl][0] = uv[q][0], cuv[cl][1] = uv[q][1];
            cuv[cl + 1][0] = 0.5f * (uv[q][0] + uv[qn][0]), cuv[cl + 1][1] = 0.5f * (uv[q][1] + uv[qn][1]);
            cuv[cl + 2][0] = fu, cuv[cl + 2][1] = fv;
            cuv[cl + 3][0] = 0.5f * (uv[qp][0] + uv[q][0]), cuv[cl + 3][1] = 0.5f * (uv[qp][1] + uv[q][1]);
            cmat[q] = fmat[f];
            cfl[q] = fflag[f];
        }
        free(uv), free(fmat), free(fflag);
        uv = cuv, fmat = cmat, fflag = cfl;
        topo_free(&t);
        t = c;
    }
    topo_free(&t);
    a->uv = uv;
    a->fmat = fmat;
    a->fflag = fflag;
    return true;
}

// The mesh becomes level `level` with these positions (the sculpt data kept: mask / face sets given)
static bool mesh_set_level(Mesh* m, const struct Multires* mr, int level, const MrTopo* t, vec3* co, float* mask,
                           int32_t* fset, float** weights) {
    LevelAttrs a;
    if (!level_attrs(mr, level, &a)) return false;
    Mesh out;
    mesh_reset(&out);
    out.co = co;
    out.vert_count = out.vert_cap = t->nv;
    out.vsel = calloc(t->nv ? t->nv : 1, sizeof *out.vsel);
    out.loops = malloc(sizeof *out.loops * (t->nl ? t->nl : 1));
    out.lflag = calloc(t->nl ? t->nl : 1, 1);
    out.face_start = malloc(sizeof *out.face_start * (t->nf ? t->nf : 1));
    out.face_size = malloc(sizeof *out.face_size * (t->nf ? t->nf : 1));
    out.face_pick = calloc(t->nf ? t->nf : 1, sizeof *out.face_pick);
    if (!out.vsel || !out.loops || !out.lflag || !out.face_start || !out.face_size || !out.face_pick) {
        out.co = NULL;
        mesh_free(&out);
        free(a.uv), free(a.fmat), free(a.fflag);
        return false;
    }
    memcpy(out.loops, t->loops, sizeof *out.loops * t->nl);
    memcpy(out.face_start, t->fstart, sizeof *out.face_start * t->nf);
    memcpy(out.face_size, t->fsize, sizeof *out.face_size * t->nf);
    out.uv = a.uv;
    out.face_mat = a.fmat;
    out.fflag = a.fflag;
    out.loop_count = out.loop_cap = t->nl;
    out.face_count = out.face_cap = t->nf;
    out.no_uv = m->no_uv || !mr->b_has_uv;
    memcpy(out.uv_name, m->uv_name, sizeof out.uv_name);
    out.auto_smooth = m->auto_smooth;
    out.auto_smooth_angle = m->auto_smooth_angle;
    out.wn = m->wn;
    // vertex groups by name with the weights given
    for (int g = 0; g < m->vgroup_count; g++) {
        int dg = mesh_vgroup_add(&out, m->vgroups[g].name);
        if (dg >= 0 && weights && weights[g]) memcpy(out.vgroups[dg].w, weights[g], sizeof(float) * t->nv);
    }
    out.vgroup_active = m->vgroup_active;
    mesh_rebuild(&out);
    MeshSculptData* sd = m->sd;
    m->sd = NULL; // the replace frees the old geometry: keep the sculpt data (and this Multires) out of it
    mesh_replace_geometry(m, &out);
    mesh_free(&out);
    m->sd = sd;
    if (sd) {
        free(sd->mask);
        sd->mask = mask;
        sd->mask_n = sd->mask_cap = mask ? t->nv : 0;
        free(sd->fset);
        sd->fset = fset;
        sd->fset_n = sd->fset_cap = fset ? t->nf : 0;
        free(sd->hide);
        sd->hide = NULL;
        sd->hide_n = sd->hide_cap = 0;
        sd->revision++;
    } else {
        free(mask);
        free(fset);
    }
    return true;
}

// Child level attributes: mask and weights interpolated (vertex, edge mean, face mean), face sets per parent face
static float* child_scalar(const MrTopo* L, const float* x) {
    if (!x) return NULL;
    uint32_t nv = L->nv + L->ne + L->nf;
    float* o = malloc(sizeof *o * (nv ? nv : 1));
    if (!o) return NULL;
    memcpy(o, x, sizeof *o * L->nv);
    for (uint32_t e = 0; e < L->ne; e++) o[L->nv + e] = 0.5f * (x[L->edges[e][0]] + x[L->edges[e][1]]);
    for (uint32_t f = 0; f < L->nf; f++) {
        float s = 0.0f;
        for (uint32_t l = L->fstart[f]; l < L->fstart[f] + L->fsize[f]; l++) s += x[L->loops[l]];
        o[L->nv + L->ne + f] = s / (float)L->fsize[f];
    }
    return o;
}

static int32_t* child_fsets(const MrTopo* L, const int32_t* fs) {
    if (!fs) return NULL;
    int32_t* o = malloc(sizeof *o * (L->nl ? L->nl : 1));
    for (uint32_t l = 0; o && l < L->nl; l++) o[l] = fs[L->lface[l]];
    return o;
}

static float* parent_scalar(const float* x, uint32_t nv) {
    if (!x) return NULL;
    float* o = malloc(sizeof *o * (nv ? nv : 1));
    if (o) memcpy(o, x, sizeof *o * nv);
    return o;
}

static int32_t* parent_fsets(const MrTopo* P, const int32_t* fs) { // a parent face takes its first child's
    if (!fs) return NULL;
    int32_t* o = malloc(sizeof *o * (P->nf ? P->nf : 1));
    for (uint32_t f = 0; o && f < P->nf; f++) o[f] = fs[P->fstart[f]];
    return o;
}

// The level below fitted to the positions of level `child` (the parent's vertices are its first ones): Jacobi steps
// that move the parent until its subdivision lands on them.
static void fit_parent(const MrTopo* P, vec3* pp, const vec3* target, int mode, int iterations) {
    uint32_t cnv = P->nv + P->ne + P->nf;
    vec3* sub = malloc(sizeof *sub * (cnv ? cnv : 1));
    if (!sub) return;
    for (int it = 0; it < iterations; it++) {
        subdivide_positions(P, pp, sub, mode);
        for (uint32_t v = 0; v < P->nv; v++) pp[v] = v3_add(pp[v], v3_sub(target[v], sub[v]));
    }
    free(sub);
}

// The displacement of positions X on level T over the smooth surface S, in S's frames
static vec3* displacements(const MrTopo* T, const vec3* S, const vec3* X) {
    vec3 *n, *t;
    if (!frames(T, S, &n, &t)) {
        free(n), free(t);
        return NULL;
    }
    vec3* d = malloc(sizeof *d * (T->nv ? T->nv : 1));
    for (uint32_t v = 0; d && v < T->nv; v++) {
        vec3 b = v3_cross(n[v], t[v]), x = v3_sub(X[v], S[v]);
        d[v] = v3(v3_dot(x, t[v]), v3_dot(x, b), v3_dot(x, n[v]));
    }
    free(n), free(t);
    return d;
}

static void apply_displacements(const MrTopo* T, const vec3* S, const vec3* d, vec3* out) {
    vec3 *n, *t;
    if (!frames(T, S, &n, &t)) {
        free(n), free(t);
        memcpy(out, S, sizeof *out * T->nv);
        return;
    }
    for (uint32_t v = 0; v < T->nv; v++) {
        vec3 b = v3_cross(n[v], t[v]);
        out[v] = v3_add(S[v], v3_add(v3_add(v3_scale(t[v], d[v].x), v3_scale(b, d[v].y)), v3_scale(n[v], d[v].z)));
    }
    free(n), free(t);
}

static float** mesh_weights_copy(const Mesh* m) {
    if (!m->vgroup_count) return NULL;
    float** w = calloc((size_t)m->vgroup_count, sizeof *w);
    for (int g = 0; w && g < m->vgroup_count; g++) w[g] = parent_scalar(m->vgroups[g].w, m->vert_count);
    return w;
}

static void weights_free(float** w, int n) {
    for (int g = 0; w && g < n; g++) free(w[g]);
    free(w);
}

// --- operations ---

static struct Multires* mr_start(const Mesh* m) {
    struct Multires* mr = calloc(1, sizeof *mr);
    if (!mr) return NULL;
    mr->refcount = 1;
    mr->nv[0] = m->vert_count;
    mr->nf[0] = m->face_count;
    mr->b_fstart = arr_from(m->face_start, sizeof(uint32_t) * m->face_count);
    mr->b_fsize = arr_from(m->face_size, sizeof(uint32_t) * m->face_count);
    mr->b_loops = arr_from(m->loops, sizeof(uint32_t) * m->loop_count);
    mr->b_has_uv = mesh_has_uv(m);
    mr->b_uv = mr->b_has_uv ? arr_from(m->uv, sizeof(float) * 2 * m->loop_count) : NULL;
    mr->b_fmat = m->face_mat ? arr_from(m->face_mat, sizeof(uint16_t) * m->face_count) : arr_new(sizeof(uint16_t) * m->face_count);
    mr->b_fflag = m->fflag ? arr_from(m->fflag, m->face_count) : arr_new(m->face_count);
    if (!mr->b_fstart || !mr->b_fsize || !mr->b_loops || !mr->b_fmat || !mr->b_fflag) {
        multires_free(mr);
        return NULL;
    }
    if (!m->face_mat) memset(mr->b_fmat->data, 0, mr->b_fmat->bytes);
    if (!m->fflag) memset(mr->b_fflag->data, 0, mr->b_fflag->bytes);
    // the base's faces packed (loops in face order)
    uint32_t sum = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        ARR(mr->b_fstart, uint32_t)[f] = sum;
        sum += m->face_size[f];
    }
    if (sum != m->loop_count) { // not packed: loops copied in face order
        uint32_t* lp = ARR(mr->b_loops, uint32_t);
        float(*uv)[2] = mr->b_uv ? (float(*)[2])mr->b_uv->data : NULL;
        for (uint32_t f = 0, o = 0; f < m->face_count; f++)
            for (uint32_t k = 0; k < m->face_size[f]; k++, o++) {
                lp[o] = m->loops[m->face_start[f] + k];
                if (uv) uv[o][0] = m->uv[m->face_start[f] + k][0], uv[o][1] = m->uv[m->face_start[f] + k][1];
            }
    }
    return mr;
}

// The current level's positions of mesh m as an array (copy)
static vec3* copy_co(const Mesh* m) {
    vec3* p = malloc(sizeof *p * (m->vert_count ? m->vert_count : 1));
    if (p) memcpy(p, m->co, sizeof *p * m->vert_count);
    return p;
}

bool multires_subdivide(Mesh* m, int mode, char* err, int err_cap) {
    if (err && err_cap) err[0] = '\0';
    if (m->sk) {
        snprintf(err, (size_t)err_cap, "%s", TR("Remova as shape keys antes de subdividir o multires"));
        return false;
    }
    struct Multires* old = mr_get(m);
    if (old && !multires_valid(m)) {
        snprintf(err, (size_t)err_cap, "%s", TR("A malha mudou de topologia: o multires foi descartado"));
        mr_set(m, NULL);
        old = NULL;
    }
    if (old && old->top + 1 >= MR_MAX) {
        snprintf(err, (size_t)err_cap, "%s", TR("Número máximo de níveis atingido"));
        return false;
    }
    // the levels above the current one are reached first (subdividing adds a level at the top)
    if (old && old->cur < old->top && !multires_set_level(m, old->top, err, err_cap)) return false;
    old = mr_get(m);
    struct Multires* mr = old ? mr_clone(old) : mr_start(m);
    if (!mr) return false;
    int cur = mr->cur;
    MrTopo t;
    if (!level_topo(mr, cur, &t)) {
        topo_free(&t);
        multires_free(mr);
        return false;
    }
    MrTopo c;
    if (!topo_child(&t, &c)) {
        topo_free(&t), topo_free(&c);
        multires_free(mr);
        return false;
    }
    vec3* co = malloc(sizeof *co * (c.nv ? c.nv : 1));
    if (!co || !subdivide_positions(&t, m->co, co, mode)) {
        free(co);
        topo_free(&t), topo_free(&c);
        multires_free(mr);
        return false;
    }
    // the current level's positions are kept below; the new top has no displacement yet
    arr_unref(mr->P[cur]);
    mr->P[cur] = arr_from(m->co, sizeof(vec3) * m->vert_count);
    mr->top = mr->cur = cur + 1;
    mr->mode[cur + 1] = (uint8_t)mode;
    mr->nv[cur + 1] = c.nv;
    mr->nf[cur + 1] = c.nf;
    arr_unref(mr->surf);
    mr->surf = arr_from(co, sizeof(vec3) * c.nv); // the smooth surface is the subdivision itself
    float* mask = child_scalar(&t, sculpt_mask(m));
    int32_t* fs = child_fsets(&t, sculpt_fsets(m));
    float** w = NULL;
    if (m->vgroup_count) {
        w = calloc((size_t)m->vgroup_count, sizeof *w);
        for (int g = 0; w && g < m->vgroup_count; g++) w[g] = child_scalar(&t, m->vgroups[g].w);
    }
    int ng = m->vgroup_count;
    MeshSculptData* sd = sculpt_data_get(m);
    if (!sd) {
        free(co), free(mask), free(fs);
        weights_free(w, ng);
        topo_free(&t), topo_free(&c);
        multires_free(mr);
        return false;
    }
    multires_free(sd->mr);
    sd->mr = mr;
    bool ok = mesh_set_level(m, mr, cur + 1, &c, co, mask, fs, w);
    if (!ok) free(co);
    weights_free(w, ng);
    topo_free(&t), topo_free(&c);
    return ok;
}

bool multires_set_level(Mesh* m, int level, char* err, int err_cap) {
    if (err && err_cap) err[0] = '\0';
    struct Multires* old = mr_get(m);
    if (!old) return false;
    if (!multires_valid(m)) {
        snprintf(err, (size_t)err_cap, "%s", TR("A malha mudou de topologia: o multires foi descartado"));
        mr_set(m, NULL);
        return false;
    }
    if (level < 0) level = 0;
    if (level > old->top) level = old->top;
    if (level == old->cur) return true;
    struct Multires* mr = mr_clone(old);
    if (!mr) return false;
    int cur = mr->cur;
    MrTopo t;
    if (!level_topo(mr, cur, &t)) {
        topo_free(&t);
        multires_free(mr);
        return false;
    }
    vec3* X = copy_co(m); // the current level's positions
    float* mask = parent_scalar(sculpt_mask(m), m->vert_count);
    int32_t* fs = sculpt_fsets(m) ? malloc(sizeof(int32_t) * m->face_count) : NULL;
    if (fs) memcpy(fs, sculpt_fsets(m), sizeof(int32_t) * m->face_count);
    float** w = mesh_weights_copy(m);
    int ng = m->vgroup_count;
    bool ok = X != NULL;
    while (ok && cur > level) { // down: fit the parent, keep the displacement
        MrTopo p;
        ok = level_topo(mr, cur - 1, &p);
        vec3* pp = ok ? malloc(sizeof *pp * p.nv) : NULL;
        ok = pp != NULL;
        if (ok) {
            memcpy(pp, ARR(mr->P[cur - 1], vec3), sizeof *pp * p.nv);
            fit_parent(&p, pp, X, mr->mode[cur], 6);
            vec3* S = malloc(sizeof *S * t.nv);
            ok = S && subdivide_positions(&p, pp, S, mr->mode[cur]);
            vec3* d = ok ? displacements(&t, S, X) : NULL;
            ok = d != NULL;
            if (ok) {
                arr_unref(mr->D[cur]);
                mr->D[cur] = arr_from(d, sizeof(vec3) * t.nv);
                arr_unref(mr->mask[cur]);
                mr->mask[cur] = mask ? arr_from(mask, sizeof(float) * t.nv) : NULL;
                arr_unref(mr->fset[cur]);
                mr->fset[cur] = fs ? arr_from(fs, sizeof(int32_t) * t.nf) : NULL;
                arr_unref(mr->P[cur - 1]);
                mr->P[cur - 1] = NULL;
                // the parent's attributes
                float* pm = parent_scalar(mask, p.nv);
                int32_t* pf = parent_fsets(&p, fs);
                free(mask), free(fs);
                mask = pm, fs = pf;
                for (int g = 0; w && g < ng; g++) {
                    float* pw = parent_scalar(w[g], p.nv);
                    free(w[g]);
                    w[g] = pw;
                }
                free(X);
                X = pp;
                pp = NULL;
            }
            free(S);
            free(d);
        }
        free(pp);
        topo_free(&t);
        t = p;
        cur--;
    }
    while (ok && cur < level) { // up: subdivide, add the displacement back
        MrTopo c;
        ok = topo_child(&t, &c);
        vec3* S = ok ? malloc(sizeof *S * c.nv) : NULL;
        vec3* Y = ok ? malloc(sizeof *Y * c.nv) : NULL;
        ok = S && Y && subdivide_positions(&t, X, S, mr->mode[cur + 1]);
        if (ok) {
            if (mr->D[cur + 1]) apply_displacements(&c, S, ARR(mr->D[cur + 1], vec3), Y);
            else memcpy(Y, S, sizeof *Y * c.nv);
            arr_unref(mr->P[cur]);
            mr->P[cur] = arr_from(X, sizeof(vec3) * t.nv);
            arr_unref(mr->D[cur + 1]);
            mr->D[cur + 1] = NULL;
            arr_unref(mr->surf);
            mr->surf = arr_from(S, sizeof(vec3) * c.nv);
            float* cm = mr->mask[cur + 1] ? parent_scalar(ARR(mr->mask[cur + 1], float), c.nv) : child_scalar(&t, mask);
            int32_t* cf = NULL;
            if (mr->fset[cur + 1]) {
                cf = malloc(sizeof *cf * c.nf);
                if (cf) memcpy(cf, mr->fset[cur + 1]->data, sizeof *cf * c.nf);
            } else {
                cf = child_fsets(&t, fs);
            }
            arr_unref(mr->mask[cur + 1]), arr_unref(mr->fset[cur + 1]);
            mr->mask[cur + 1] = mr->fset[cur + 1] = NULL;
            free(mask), free(fs);
            mask = cm, fs = cf;
            for (int g = 0; w && g < ng; g++) {
                float* cw = child_scalar(&t, w[g]);
                free(w[g]);
                w[g] = cw;
            }
            free(X);
            X = Y;
            Y = NULL;
        }
        free(S);
        free(Y);
        topo_free(&t);
        t = c;
        cur++;
    }
    if (ok) {
        if (cur == 0) {
            arr_unref(mr->surf);
            mr->surf = NULL;
        } else if (cur < old->cur) { // going down: the surface below the new level
            MrTopo p;
            if (level_topo(mr, cur - 1, &p)) {
                vec3* S = malloc(sizeof *S * t.nv);
                if (S && subdivide_positions(&p, ARR(mr->P[cur - 1], vec3), S, mr->mode[cur])) {
                    arr_unref(mr->surf);
                    mr->surf = arr_from(S, sizeof(vec3) * t.nv);
                }
                free(S);
            }
            topo_free(&p);
        }
        mr->cur = cur;
        MeshSculptData* sd = sculpt_data_get(m);
        if (sd) {
            multires_free(sd->mr);
            sd->mr = mr;
            mr = NULL;
            ok = mesh_set_level(m, sd->mr, cur, &t, X, mask, fs, w);
            if (ok) X = NULL, mask = NULL, fs = NULL;
        } else {
            ok = false;
        }
    }
    multires_free(mr);
    free(X), free(mask), free(fs);
    weights_free(w, ng);
    topo_free(&t);
    return ok;
}

bool multires_apply_base(Mesh* m) {
    struct Multires* mr = mr_get(m);
    if (!mr || !multires_valid(m)) return false;
    int cur = mr->cur;
    char err[64];
    if (cur == 0) return true;
    return multires_set_level(m, 0, err, sizeof err) && multires_set_level(m, cur, err, sizeof err);
}

bool multires_delete_higher(Mesh* m) {
    struct Multires* old = mr_get(m);
    if (!old || old->cur == old->top) return false;
    struct Multires* mr = mr_clone(old);
    if (!mr) return false;
    for (int l = mr->cur + 1; l <= mr->top; l++) {
        arr_unref(mr->D[l]), arr_unref(mr->mask[l]), arr_unref(mr->fset[l]);
        mr->D[l] = mr->mask[l] = mr->fset[l] = NULL;
    }
    mr->top = mr->cur;
    if (mr->top == 0) {
        multires_free(mr);
        mr_set(m, NULL);
        return true;
    }
    mr_set(m, mr);
    return true;
}

bool multires_delete_lower(Mesh* m) {
    struct Multires* old = mr_get(m);
    if (!old || old->cur == 0 || !multires_valid(m)) return false;
    // the current level becomes the base (its displacements above stay, renumbered)
    struct Multires* mr = mr_start(m);
    if (!mr) return false;
    int shift = old->cur;
    mr->top = old->top - shift;
    for (int l = 1; l <= mr->top; l++) {
        mr->mode[l] = old->mode[l + shift];
        mr->nv[l] = old->nv[l + shift];
        mr->nf[l] = old->nf[l + shift];
        mr->D[l] = arr_ref(old->D[l + shift]);
        mr->mask[l] = arr_ref(old->mask[l + shift]);
        mr->fset[l] = arr_ref(old->fset[l + shift]);
    }
    if (mr->top == 0) {
        multires_free(mr);
        mr_set(m, NULL);
        return true;
    }
    mr_set(m, mr);
    return true;
}

bool multires_apply(Mesh* m) {
    if (!mr_get(m)) return false;
    mr_set(m, NULL);
    return true;
}

const vec3* multires_base_surface(Mesh* m) {
    struct Multires* mr = mr_get(m);
    if (!mr || mr->cur == 0 || !mr->surf || !multires_valid(m)) return NULL;
    if (mr->surf->bytes != sizeof(vec3) * m->vert_count) return NULL;
    return ARR(mr->surf, vec3);
}

// --- Rebuild Subdivisions (unsubdivide) ---

// Classifies the vertices of an all-quad mesh as the parent's vertices (0), edge points (1) and face points (2):
// in every quad the corners go V, E, F, E. Fails when the mesh isn't a subdivision.
static bool classify(const Mesh* m, uint8_t* cls) {
    uint32_t nv = m->vert_count;
    for (uint32_t f = 0; f < m->face_count; f++)
        if (m->face_size[f] != 4) return false;
    memset(cls, 255, nv);
    const MeshAdjacency* adj = mesh_adjacency((Mesh*)m);
    if (!adj) return false;
    uint32_t* q = malloc(sizeof *q * (nv ? nv : 1));
    if (!q) return false;
    bool ok = true;
    for (uint32_t seed = 0; seed < nv && ok; seed++) {
        if (cls[seed] != 255 || adj->start[seed] == adj->start[seed + 1]) continue;
        // a component: start from a vertex whose valence isn't 4 (an original vertex) when there is one
        uint32_t s = seed;
        uint32_t head = 0, tail = 0;
        // find the component's vertices first (flood), then pick the start
        q[tail++] = seed;
        cls[seed] = 254;
        while (head < tail) {
            uint32_t v = q[head++];
            for (uint32_t i = adj->start[v]; i < adj->start[v + 1]; i++) {
                uint32_t f = adj->face[i];
                for (uint32_t l = m->face_start[f]; l < m->face_start[f] + 4; l++)
                    if (cls[m->loops[l]] == 255) cls[m->loops[l]] = 254, q[tail++] = m->loops[l];
            }
        }
        for (uint32_t i = 0; i < tail; i++) {
            uint32_t v = q[i], val = adj->start[v + 1] - adj->start[v];
            if (val != 4) {
                s = v;
                break;
            }
        }
        for (uint32_t i = 0; i < tail; i++) cls[q[i]] = 255;
        // propagate the classes face by face
        head = tail = 0;
        cls[s] = 0;
        q[tail++] = s;
        while (head < tail && ok) {
            uint32_t v = q[head++];
            for (uint32_t i = adj->start[v]; i < adj->start[v + 1] && ok; i++) {
                uint32_t f = adj->face[i], st = m->face_start[f], k = 0;
                while (k < 4 && m->loops[st + k] != v) k++;
                if (k == 4) continue;
                // v's class gives the others': V and F opposite, E between them
                uint8_t c = cls[v];
                uint8_t want[4];
                if (c == 1) { // an edge point: its opposite is an edge point; its neighbors are a V and an F
                    uint8_t a = cls[m->loops[st + (k + 1) % 4]], b = cls[m->loops[st + (k + 3) % 4]];
                    uint8_t first = a != 255 ? (a == 0 ? 0 : 2) : (b != 255 ? (b == 0 ? 2 : 0) : 255);
                    if (first == 255) continue; // later, from another side
                    want[k] = 1, want[(k + 2) % 4] = 1, want[(k + 1) % 4] = first, want[(k + 3) % 4] = (uint8_t)(2 - first);
                } else {
                    want[k] = c, want[(k + 2) % 4] = (uint8_t)(2 - c), want[(k + 1) % 4] = 1, want[(k + 3) % 4] = 1;
                }
                for (int j = 0; j < 4 && ok; j++) {
                    uint32_t w = m->loops[st + j];
                    if (cls[w] == 255) {
                        cls[w] = want[j];
                        q[tail++] = w;
                    } else if (cls[w] != want[j]) {
                        ok = false;
                    }
                }
            }
        }
    }
    free(q);
    for (uint32_t v = 0; v < nv && ok; v++) ok = cls[v] != 255 || adj->start[v] == adj->start[v + 1];
    return ok;
}

// One level down of a subdivided mesh: the parent's faces around each face point (in the order of the face points),
// its vertices the V class in order, its UVs from the quads' V corners. fp_face: per vertex, the parent face of a
// face point (UINT32_MAX otherwise).
static bool unsubdivide(const Mesh* m, Mesh* out, uint8_t* cls, uint32_t* fp_face) {
    if (!classify(m, cls)) return false;
    uint32_t nv = m->vert_count;
    uint32_t* vmap = malloc(sizeof *vmap * (nv ? nv : 1));
    if (!vmap) return false;
    uint32_t pv = 0;
    for (uint32_t v = 0; v < nv; v++) vmap[v] = cls[v] == 0 ? pv++ : UINT32_MAX;
    mesh_reset(out);
    for (uint32_t v = 0; v < nv; v++)
        if (cls[v] == 0) mesh_add_vert(out, m->co[v]);
    const MeshAdjacency* adj = mesh_adjacency((Mesh*)m);
    uint32_t corners[64];
    float uvs[64][2];
    bool ok = adj != NULL;
    for (uint32_t v = 0; v < nv; v++) fp_face[v] = UINT32_MAX;
    for (uint32_t fp = 0; ok && fp < nv; fp++) {
        if (cls[fp] != 2) continue;
        uint32_t n = adj->start[fp + 1] - adj->start[fp];
        if (n < 3 || n > 64) {
            ok = false;
            break;
        }
        // around the face point: each quad's V corner, the next quad through the edge point after the face point
        uint32_t f = adj->face[adj->start[fp]], count = 0;
        for (uint32_t step = 0; step < n && ok; step++) {
            uint32_t st = m->face_start[f], k = 0;
            while (k < 4 && m->loops[st + k] != fp) k++;
            uint32_t vl = st + (k + 2) % 4;
            corners[count] = vmap[m->loops[vl]];
            uvs[count][0] = m->uv ? m->uv[vl][0] : 0.0f;
            uvs[count][1] = m->uv ? m->uv[vl][1] : 0.0f;
            count++;
            uint32_t enext = m->loops[st + (k + 1) % 4], nextf = UINT32_MAX;
            for (uint32_t i = adj->start[fp]; i < adj->start[fp + 1]; i++) {
                uint32_t g = adj->face[i];
                if (g == f) continue;
                for (uint32_t j = 0; j < 4; j++)
                    if (m->loops[m->face_start[g] + j] == enext) nextf = g;
            }
            if (nextf == UINT32_MAX) break;
            f = nextf;
        }
        if (count != n) {
            ok = false;
            break;
        }
        // the walk goes against the faces' winding: reversed
        for (uint32_t i = 0; i < count / 2; i++) {
            uint32_t t = corners[i];
            corners[i] = corners[count - 1 - i];
            corners[count - 1 - i] = t;
            float tu = uvs[i][0], tv = uvs[i][1];
            uvs[i][0] = uvs[count - 1 - i][0], uvs[i][1] = uvs[count - 1 - i][1];
            uvs[count - 1 - i][0] = tu, uvs[count - 1 - i][1] = tv;
        }
        fp_face[fp] = out->face_count;
        mesh_add_face_uv(out, corners, (const float(*)[2])uvs, count);
        out->face_mat[out->face_count - 1] = m->face_mat ? m->face_mat[adj->face[adj->start[fp]]] : 0;
        out->fflag[out->face_count - 1] = m->fflag ? m->fflag[adj->face[adj->start[fp]]] : 0;
    }
    out->no_uv = m->no_uv;
    free(vmap);
    if (ok) mesh_rebuild(out);
    return ok;
}

static int cmp_u64_pair(const void* a, const void* b) {
    uint64_t x = *(const uint64_t*)a, y = *(const uint64_t*)b;
    return x < y ? -1 : (x > y);
}

// The fine mesh's vertices and faces in the numbering of the generated child of G: fvert / fface out. cvert / cface
// map the coarse mesh (the fine mesh's unsubdivision) into G.
static bool map_level(const Mesh* fine, const uint8_t* cls, const uint32_t* fp_face, const MrTopo* G,
                      const uint32_t* cvert, const uint32_t* cface, uint32_t* fvert, uint32_t* fface) {
    uint32_t nv = fine->vert_count;
    // G's edges by vertex pair (sorted keys with their index)
    uint64_t* ek = malloc(sizeof *ek * 2 * (G->ne ? G->ne : 1));
    uint32_t* rank = malloc(sizeof *rank * (nv ? nv : 1));
    const MeshAdjacency* adj = mesh_adjacency((Mesh*)fine);
    if (!ek || !rank || !adj) {
        free(ek), free(rank);
        return false;
    }
    for (uint32_t e = 0; e < G->ne; e++) {
        uint32_t a = G->edges[e][0], b = G->edges[e][1];
        uint64_t key = a < b ? ((uint64_t)a << 32) | b : ((uint64_t)b << 32) | a;
        ek[2 * e] = key;
        ek[2 * e + 1] = e;
    }
    qsort(ek, G->ne, sizeof(uint64_t) * 2, cmp_u64_pair);
    uint32_t r = 0;
    for (uint32_t v = 0; v < nv; v++) rank[v] = cls[v] == 0 ? r++ : UINT32_MAX;
    bool ok = true;
    for (uint32_t v = 0; v < nv && ok; v++) {
        if (cls[v] == 0) {
            fvert[v] = cvert[rank[v]];
        } else if (cls[v] == 2) {
            fvert[v] = G->nv + G->ne + cface[fp_face[v]];
        } else { // an edge point: the coarse edge between its two V neighbors
            uint32_t vn[2] = { 0, 0 }, k = 0;
            for (uint32_t i = adj->start[v]; i < adj->start[v + 1] && k < 2; i++) {
                uint32_t f = adj->face[i], st = fine->face_start[f], c = 0;
                while (c < 4 && fine->loops[st + c] != v) c++;
                uint32_t a = fine->loops[st + (c + 1) % 4], b = fine->loops[st + (c + 3) % 4];
                uint32_t w = cls[a] == 0 ? a : (cls[b] == 0 ? b : UINT32_MAX);
                if (w != UINT32_MAX && (k == 0 || vn[0] != w)) vn[k++] = w;
            }
            if (k < 2) {
                ok = false;
                break;
            }
            uint32_t ga = cvert[rank[vn[0]]], gb = cvert[rank[vn[1]]];
            uint64_t key = ga < gb ? ((uint64_t)ga << 32) | gb : ((uint64_t)gb << 32) | ga;
            uint32_t lo = 0, hi = G->ne;
            while (lo < hi) {
                uint32_t mid = (lo + hi) / 2;
                if (ek[2 * mid] < key) lo = mid + 1;
                else hi = mid;
            }
            if (lo >= G->ne || ek[2 * lo] != key) {
                ok = false;
                break;
            }
            fvert[v] = G->nv + (uint32_t)ek[2 * lo + 1];
        }
    }
    // a fine quad is the child of G's face (its face point's) at the corner of its V vertex: that loop's index
    for (uint32_t f = 0; f < fine->face_count && ok; f++) {
        uint32_t st = fine->face_start[f], vv = UINT32_MAX, ff = UINT32_MAX;
        for (uint32_t c = 0; c < 4; c++) {
            uint32_t w = fine->loops[st + c];
            if (cls[w] == 0) vv = cvert[rank[w]];
            if (cls[w] == 2) ff = cface[fp_face[w]];
        }
        if (vv == UINT32_MAX || ff == UINT32_MAX) {
            ok = false;
            break;
        }
        uint32_t l = G->fstart[ff], e = l + G->fsize[ff];
        while (l < e && G->loops[l] != vv) l++;
        if (l == e) {
            ok = false;
            break;
        }
        fface[f] = l;
    }
    free(ek), free(rank);
    return ok;
}

bool multires_rebuild(Mesh* m, char* err, int err_cap) {
    if (err && err_cap) err[0] = '\0';
    if (mr_get(m)) {
        snprintf(err, (size_t)err_cap, "%s", TR("A malha já tem níveis de multires"));
        return false;
    }
    if (m->sk) {
        snprintf(err, (size_t)err_cap, "%s", TR("Remova as shape keys antes de subdividir o multires"));
        return false;
    }
    // the levels down to the coarsest one found
    Mesh levels[MR_MAX];
    int n = 0;
    const Mesh* cur = m;
    while (n < MR_MAX - 1) {
        uint8_t* cls = malloc(cur->vert_count ? cur->vert_count : 1);
        uint32_t* fp = malloc(sizeof *fp * (cur->vert_count ? cur->vert_count : 1));
        memset(&levels[n], 0, sizeof levels[n]);
        bool found = cls && fp && unsubdivide(cur, &levels[n], cls, fp);
        free(cls), free(fp);
        if (!found) {
            mesh_free(&levels[n]);
            break;
        }
        if (levels[n].vert_count + levels[n].edge_count + levels[n].face_count != cur->vert_count ||
            levels[n].loop_count != cur->face_count || levels[n].face_count < 1) {
            mesh_free(&levels[n]);
            break;
        }
        cur = &levels[n];
        n++;
    }
    if (n == 0) {
        snprintf(err, (size_t)err_cap, "%s", TR("A malha não é uma subdivisão (nenhum nível encontrado)"));
        return false;
    }
    const Mesh* base = &levels[n - 1];
    struct Multires* mr = mr_start(base);
    bool ok = mr != NULL;
    MrTopo G;
    memset(&G, 0, sizeof G);
    uint32_t *cvert = NULL, *cface = NULL;
    vec3* top = NULL;
    float* top_mask = NULL;
    int32_t* top_fs = NULL;
    float** top_w = NULL;
    if (ok) {
        mr->top = n;
        ok = level_topo(mr, 0, &G);
        cvert = malloc(sizeof *cvert * (G.nv ? G.nv : 1));
        cface = malloc(sizeof *cface * (G.nf ? G.nf : 1));
        ok = ok && cvert && cface;
        for (uint32_t v = 0; ok && v < G.nv; v++) cvert[v] = v;
        for (uint32_t f = 0; ok && f < G.nf; f++) cface[f] = f;
        mr->P[0] = ok ? arr_from(base->co, sizeof(vec3) * G.nv) : NULL;
    }
    // from the coarsest up: each finer mesh mapped into the generated numbering
    for (int i = n - 1; ok && i >= 0; i--) {
        const Mesh* fine = i ? &levels[i - 1] : m;
        int lvl = n - i;
        uint8_t* cls = malloc(fine->vert_count ? fine->vert_count : 1);
        uint32_t* fp = malloc(sizeof *fp * (fine->vert_count ? fine->vert_count : 1));
        Mesh tmp;
        memset(&tmp, 0, sizeof tmp);
        ok = cls && fp && unsubdivide(fine, &tmp, cls, fp); // the same classification (deterministic)
        mesh_free(&tmp);
        uint32_t* fvert = ok ? malloc(sizeof *fvert * (fine->vert_count ? fine->vert_count : 1)) : NULL;
        uint32_t* fface = ok ? malloc(sizeof *fface * (fine->face_count ? fine->face_count : 1)) : NULL;
        ok = fvert && fface && map_level(fine, cls, fp, &G, cvert, cface, fvert, fface);
        MrTopo C;
        memset(&C, 0, sizeof C);
        if (ok) ok = topo_child(&G, &C) && C.nv == fine->vert_count && C.nf == fine->face_count;
        vec3* P = ok ? malloc(sizeof *P * C.nv) : NULL;
        ok = ok && P;
        for (uint32_t v = 0; ok && v < fine->vert_count; v++) P[fvert[v]] = fine->co[v];
        if (ok) {
            mr->mode[lvl] = MULTIRES_CATMULL_CLARK;
            mr->nv[lvl] = C.nv;
            mr->nf[lvl] = C.nf;
            if (lvl < n) {
                mr->P[lvl] = arr_from(P, sizeof(vec3) * C.nv);
                free(P);
            } else {
                top = P;
                // the mesh's own data in the new numbering
                const float* mk = sculpt_mask(m);
                const int32_t* fs = sculpt_fsets(m);
                if (mk && (top_mask = malloc(sizeof *top_mask * C.nv)))
                    for (uint32_t v = 0; v < C.nv; v++) top_mask[fvert[v]] = mk[v];
                if (fs && (top_fs = malloc(sizeof *top_fs * C.nf)))
                    for (uint32_t f = 0; f < C.nf; f++) top_fs[fface[f]] = fs[f];
                if (m->vgroup_count && (top_w = calloc((size_t)m->vgroup_count, sizeof *top_w)))
                    for (int g = 0; g < m->vgroup_count; g++)
                        if ((top_w[g] = malloc(sizeof(float) * C.nv)))
                            for (uint32_t v = 0; v < C.nv; v++) top_w[g][fvert[v]] = m->vgroups[g].w[v];
            }
        } else {
            free(P);
        }
        free(cls), free(fp);
        free(cvert), free(cface);
        cvert = fvert;
        cface = fface;
        topo_free(&G);
        G = C;
    }
    for (int i = 0; i < n; i++) mesh_free(&levels[i]);
    free(cvert), free(cface);
    int ng = m->vgroup_count;
    MeshSculptData* sd = ok ? sculpt_data_get(m) : NULL;
    if (!ok || !sd || !top) {
        multires_free(mr);
        free(top), free(top_mask), free(top_fs);
        weights_free(top_w, ng);
        topo_free(&G);
        snprintf(err, (size_t)err_cap, "%s", TR("Não foi possível reconstruir as subdivisões"));
        return false;
    }
    // the mesh is the top level now, in the levels' numbering (the same shape)
    mr->cur = n;
    // the smooth surface under the top: the level below subdivided
    MrTopo p;
    if (level_topo(mr, n - 1, &p)) {
        vec3* S = malloc(sizeof *S * G.nv);
        if (S && subdivide_positions(&p, ARR(mr->P[n - 1], vec3), S, MULTIRES_CATMULL_CLARK)) mr->surf = arr_from(S, sizeof(vec3) * G.nv);
        free(S);
    }
    topo_free(&p);
    multires_free(sd->mr);
    sd->mr = mr;
    bool done = mesh_set_level(m, mr, n, &G, top, top_mask, top_fs, top_w);
    if (!done) free(top), free(top_mask), free(top_fs);
    weights_free(top_w, ng);
    topo_free(&G);
    return done;
}

// --- files ---

static void write_arr(FILE* f, const char* tag, int level, const MrArr* a) {
    if (!a) return;
    fprintf(f, "mra %s %d %zu\n", tag, level, a->bytes);
    // hex in lines of 64 bytes
    static const char hex[] = "0123456789abcdef";
    char line[130];
    for (size_t i = 0; i < a->bytes; i += 64) {
        size_t n = a->bytes - i < 64 ? a->bytes - i : 64, k = 0;
        for (size_t j = 0; j < n; j++) {
            line[k++] = hex[a->data[i + j] >> 4];
            line[k++] = hex[a->data[i + j] & 15];
        }
        line[k] = '\0';
        fprintf(f, "%s\n", line);
    }
}

void multires_write_text(const struct Multires* mr, void* file) {
    FILE* f = file;
    if (!mr) return;
    fprintf(f, "mres %d %d %d\n", mr->top, mr->cur, mr->b_has_uv ? 1 : 0);
    for (int l = 0; l <= mr->top; l++) fprintf(f, "mrl %d %d %u %u\n", l, mr->mode[l], mr->nv[l], mr->nf[l]);
    write_arr(f, "fstart", 0, mr->b_fstart);
    write_arr(f, "fsize", 0, mr->b_fsize);
    write_arr(f, "loops", 0, mr->b_loops);
    write_arr(f, "uv", 0, mr->b_uv);
    write_arr(f, "fmat", 0, mr->b_fmat);
    write_arr(f, "fflag", 0, mr->b_fflag);
    for (int l = 0; l < MR_MAX; l++) {
        write_arr(f, "P", l, mr->P[l]);
        write_arr(f, "D", l, mr->D[l]);
        write_arr(f, "mask", l, mr->mask[l]);
        write_arr(f, "fset", l, mr->fset[l]);
    }
    write_arr(f, "surf", 0, mr->surf);
    fprintf(f, "mrend\n");
}

static int hexv(char c) { return c >= '0' && c <= '9' ? c - '0' : (c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1); }

struct Multires* multires_read_text(const char* header, void* file, char* err, int err_cap) {
    FILE* f = file;
    struct Multires* mr = calloc(1, sizeof *mr);
    if (!mr) return NULL;
    mr->refcount = 1;
    char line[512];
    int has_uv = 0;
    if (sscanf(header, "mres %d %d %d", &mr->top, &mr->cur, &has_uv) != 3 ||
        mr->top < 0 || mr->top >= MR_MAX || mr->cur < 0 || mr->cur > mr->top) {
        snprintf(err, (size_t)err_cap, "multires");
        multires_free(mr);
        return NULL;
    }
    mr->b_has_uv = has_uv != 0;
    while (fgets(line, sizeof line, f)) {
        if (strncmp(line, "mrend", 5) == 0) return mr;
        int l, mode;
        unsigned nv, nf;
        char tag[16];
        size_t bytes;
        if (sscanf(line, "mrl %d %d %u %u", &l, &mode, &nv, &nf) == 4 && l >= 0 && l < MR_MAX) {
            mr->mode[l] = (uint8_t)mode;
            mr->nv[l] = nv;
            mr->nf[l] = nf;
        } else if (sscanf(line, "mra %15s %d %zu", tag, &l, &bytes) == 3 && l >= 0 && l < MR_MAX && bytes < ((size_t)1 << 34)) {
            MrArr* a = arr_new(bytes);
            if (!a) break;
            size_t got = 0;
            char hl[160];
            while (got < bytes && fgets(hl, sizeof hl, f))
                for (int i = 0; hl[i] && hl[i + 1] && got < bytes; i += 2) {
                    int hi = hexv(hl[i]), lo = hexv(hl[i + 1]);
                    if (hi < 0 || lo < 0) break;
                    a->data[got++] = (uint8_t)(hi * 16 + lo);
                }
            MrArr** slot = strcmp(tag, "fstart") == 0 ? &mr->b_fstart : strcmp(tag, "fsize") == 0 ? &mr->b_fsize
                         : strcmp(tag, "loops") == 0  ? &mr->b_loops  : strcmp(tag, "uv") == 0      ? &mr->b_uv
                         : strcmp(tag, "fmat") == 0   ? &mr->b_fmat   : strcmp(tag, "fflag") == 0   ? &mr->b_fflag
                         : strcmp(tag, "P") == 0      ? &mr->P[l]     : strcmp(tag, "D") == 0       ? &mr->D[l]
                         : strcmp(tag, "mask") == 0   ? &mr->mask[l]  : strcmp(tag, "fset") == 0    ? &mr->fset[l]
                         : strcmp(tag, "surf") == 0   ? &mr->surf     : NULL;
            if (slot) {
                arr_unref(*slot);
                *slot = a;
            } else {
                arr_unref(a);
            }
        }
    }
    if (!mr->b_fstart || !mr->b_fsize || !mr->b_loops || !mr->b_fmat || !mr->b_fflag) {
        snprintf(err, (size_t)err_cap, "multires");
        multires_free(mr);
        return NULL;
    }
    return mr;
}

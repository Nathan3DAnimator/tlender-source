// The cloth / soft body solver on the CPU and its collision detection (cloth_solver.h; the method is in
// kernel/cloth_kernel.h).
//
// A frame: the external accelerations (gravity, force fields on the faces, pressure) and the contact candidates are
// found once at the frame's start (the colliders' triangles near each vertex over the frame's sweep, the self contact
// pairs closer than a radius that covers the frame's relative motion); then each substep interpolates the pins and the
// colliders, takes VBD's inertia target and adaptive initial guess, the conservative bounds of the self contacts, and
// runs the iterations color by color. The contact distances are measured again in every iteration from the current
// positions (the records are only candidates), so one detection per frame is enough while the bounds keep the self
// contacts from crossing.
#include "cloth_internal.h"

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "kernel/kernel_compat.h"
#include "physics.h"
#include "platform.h"

typedef struct CkGlobals {
    const vec4* x;
    const vec4* xt;
    const vec4* y;
    const vec4* tgt;
    const vec4* smg;
    const float* fd;
    const uint32_t* ix;
    const uint32_t* sg; // the self collision grid
    const uint32_t* sv;
} CkGlobals;
#define CK_ARG const CkGlobals* ck
static inline vec3 ck_x(CK_ARG, int i) { return v3(ck->x[i].x, ck->x[i].y, ck->x[i].z); }
static inline vec4 ck_xt(CK_ARG, int i) { return ck->xt[i]; }
static inline vec4 ck_y(CK_ARG, int i) { return ck->y[i]; }
static inline vec4 ck_tgt(CK_ARG, int i) { return ck->tgt[i]; }
static inline vec4 ck_smg(CK_ARG, int i) { return ck->smg[i]; }
static inline float ck_f(CK_ARG, int i) { return ck->fd[i]; }
static inline vec4 ck_f4(CK_ARG, int i) {
    vec4 r;
    memcpy(&r, ck->fd + i, sizeof r);
    return r;
}
static inline kuint ck_u(CK_ARG, int i) { return ck->ix[i]; }
static inline kuint ck_sg(CK_ARG, int i) { return ck->sg[i]; }
static inline kuint ck_sv(CK_ARG, int i) { return ck->sv[i]; }
#include "kernel/cloth_kernel.h"

#define CLOTH_CONTACT_KAPPA 64.0f // contact stiffness: kappa * m / h^2 (a vertex resting on a collider sinks g h^2 / kappa)
#define CLOTH_MAX_CONTACTS 4      // collider contacts kept per vertex (the nearest)
#define CLOTH_CHUNK 1024          // detection work items (fixed: the result does not depend on the thread count)
#define CLOTH_CHEBYSHEV_RHO 0.0f  // Chebyshev acceleration off: with small steps the real spectral radius is much smaller
                                  // and an overestimated one diverges (measured: 10 x 2 and 20 x 2 blew up at 0.9)
// A hinge stiffer than this many times m / h^2 over its angle gradient makes the inexact Gauss-Seidel diverge (measured on
// the cantilever strips: stable at 14 000, divergent at 24 000); it is held there (only far beyond Blender's Leather).
#define CLOTH_HINGE_STABLE 12000.0f

static inline vec4 v4(float x, float y, float z, float w) {
    vec4 r = { x, y, z, w };
    return r;
}
static inline vec3 v4_xyz(vec4 a) { return v3(a.x, a.y, a.z); }
static inline int f_as_i(float f) { return kfloat_as_int(f); }
static inline float i_as_f(int i) { return kint_as_float(i); }
static inline float u_as_f(uint32_t u) { return kint_as_float((int)u); }

static void run_items(int count, void (*fn)(void*, int), void* arg);

static bool grow(void** p, int* cap, int need, size_t elem) {
    if (need <= *cap) return true;
    int nc = *cap ? *cap : 64;
    while (nc < need) nc = nc > (1 << 29) ? need : nc * 2;
    void* q = realloc(*p, elem * (size_t)nc);
    if (!q) return false;
    *p = q;
    *cap = nc;
    return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// Colliders
// ---------------------------------------------------------------------------------------------------------------------

void cloth_colliders_clear(ClothColliders* c) {
    c->tri_count = 0;
    c->outer_max = 0.0f;
}

void cloth_colliders_free(ClothColliders* c) {
    free(c->p0);
    free(c->p1);
    free(c->outer);
    free(c->inner);
    free(c->friction);
    free(c->single);
    memset(c, 0, sizeof *c);
}

bool cloth_colliders_add(ClothColliders* c, const vec3* p0, const vec3* p1, const uint32_t (*tris)[3], int tri_count,
                         float outer, float inner, float friction, bool single) {
    if (tri_count <= 0) return true;
    int need = c->tri_count + tri_count, cap = c->tri_cap;
    if (need > cap) {
        int nc = cap ? cap : 256;
        while (nc < need) nc *= 2;
        void* a = realloc(c->p0, sizeof *c->p0 * (size_t)nc);
        if (a) c->p0 = a;
        void* b = realloc(c->p1, sizeof *c->p1 * (size_t)nc);
        if (b) c->p1 = b;
        void* o = realloc(c->outer, sizeof *c->outer * (size_t)nc);
        if (o) c->outer = o;
        void* in = realloc(c->inner, sizeof *c->inner * (size_t)nc);
        if (in) c->inner = in;
        void* f = realloc(c->friction, sizeof *c->friction * (size_t)nc);
        if (f) c->friction = f;
        void* s = realloc(c->single, (size_t)nc);
        if (s) c->single = s;
        if (!a || !b || !o || !in || !f || !s) return false;
        c->tri_cap = nc;
    }
    if (!p1) p1 = p0;
    for (int t = 0; t < tri_count; t++) {
        int k = c->tri_count + t;
        for (int j = 0; j < 3; j++) {
            c->p0[k][j] = p0[tris[t][j]];
            c->p1[k][j] = p1[tris[t][j]];
        }
        c->outer[k] = outer;
        c->inner[k] = inner;
        c->friction[k] = friction;
        c->single[k] = single ? 1 : 0;
    }
    if (outer > c->outer_max) c->outer_max = outer;
    c->tri_count = need;
    return true;
}

// The colliders need no structure of their own: each frame's detection puts them in a hash grid (detect below).
void cloth_colliders_build(ClothColliders* c) { (void)c; }

// ---------------------------------------------------------------------------------------------------------------------
// Building
// ---------------------------------------------------------------------------------------------------------------------

typedef struct EdgeRef {
    uint32_t a, b; // a < b
    int tri, local; // the triangle and the corner opposite the edge
} EdgeRef;

static int cmp_edge(const void* pa, const void* pb) {
    const EdgeRef *a = pa, *b = pb;
    if (a->a != b->a) return a->a < b->a ? -1 : 1;
    if (a->b != b->b) return a->b < b->b ? -1 : 1;
    return a->tri - b->tri;
}

// The two triangles of a quad (its inner diagonal: no hinge)
static bool quad_diagonal(const uint32_t* tface, int a, int b, const int* face_tris) {
    return tface && face_tris && tface[a] == tface[b] && face_tris[tface[a]] == 2;
}

static float tri_area3(vec3 a, vec3 b, vec3 c) { return 0.5f * v3_len(v3_cross(v3_sub(b, a), v3_sub(c, a))); }

static void sim_free_arrays(ClothSim* s) {
    free(s->x);
    free(s->xt);
    free(s->y);
    free(s->tgt);
    free(s->smg);
    free(s->fd);
    free(s->ix);
    free(s->pos);
    free(s->vel);
    free(s->a_prev);
    free(s->rest);
    free(s->rest_shrunk);
    free(s->mass);
    free(s->pin);
    free(s->vflag);
    free(s->pin_k);
    free(s->tri);
    free(s->edge);
    free(s->v_edge_start);
    free(s->v_edge);
    free(s->v_tri_start);
    free(s->v_tri);
    free(s->color_start);
    free(s->color_vert);
    free(s->cl);
    free(s->cl_members);
    free(s->cl_rest);
    free(s->cl_weight_sum);
    free(s->sg_start);
    free(s->sg_vert);
    free(s->sg_key);
    free(s->a_ext);
    free(s->vcl_start);
    free(s->vcl);
    free(s->cl_q);
    free(s->xnew);
    free(s->xk);
    free(s->xk1);
    free(s->hinge_k);
    free(s->hinge_kmax);
    free(s->strain_lmax);
}

void cloth_sim_free(ClothSim* s) {
    if (!s) return;
    cloth_gpu_release(s);
    sim_free_arrays(s);
    free(s);
}

// CSR of per-vertex items: counts in start[1..n], then prefix sums
static uint32_t* csr_alloc(int n) { return calloc((size_t)n + 1, sizeof(uint32_t)); }
static void csr_prefix(uint32_t* start, int n) {
    for (int i = 0; i < n; i++) start[i + 1] += start[i];
}

static bool fd_reserve(ClothSim* s, int need) { return grow((void**)&s->fd, &s->fd_cap, need, sizeof *s->fd); }
static bool ix_reserve(ClothSim* s, int need) { return grow((void**)&s->ix, &s->ix_cap, need, sizeof *s->ix); }

// Greedy coloring of the free vertices over the graph of the elements (vertex order: deterministic).
static bool sim_color(ClothSim* s) {
    int n = s->n;
    int* color = malloc(sizeof *color * (size_t)n);
    int* used = calloc((size_t)n + 1, sizeof *used);
    if (!color || !used) {
        free(color);
        free(used);
        return false;
    }
    int vt = (int)s->fd[CKP_VT], vh = (int)s->fd[CKP_VH], vs = (int)s->fd[CKP_VS];
    int ncol = 0;
    for (int v = 0; v < n; v++) color[v] = -1;
    for (int v = 0; v < n; v++) {
        if (s->vflag[v] & CVF_FIXED) continue;
        int stamp = v + 1;
        // neighbors through triangles
        for (uint32_t k = s->ix[vt + v]; k < s->ix[vt + v + 1]; k++) {
            int t = (int)(s->ix[vt + n + 1 + k] >> 2);
            for (int j = 0; j < 3; j++) {
                int u = (int)s->tri[t][j];
                if (u != v && color[u] >= 0) used[color[u]] = stamp;
            }
        }
        for (uint32_t k = s->ix[vh + v]; k < s->ix[vh + v + 1]; k++) {
            int h = (int)(s->ix[vh + n + 1 + k] >> 2);
            int o = (int)s->fd[CKP_HINGE] + h * CKH_SIZE;
            for (int j = 0; j < 4; j++) {
                int u = f_as_i(s->fd[o + j]);
                if (u != v && color[u] >= 0) used[color[u]] = stamp;
            }
        }
        for (uint32_t k = s->ix[vs + v]; k < s->ix[vs + v + 1]; k++) {
            int sp = (int)(s->ix[vs + n + 1 + k] >> 2);
            int o = (int)s->fd[CKP_SPRING] + sp * CKS_SIZE;
            for (int j = 0; j < 3; j++) { // the ends, and the middle of a rope's bending
                int u = f_as_i(s->fd[o + (j == 2 ? 6 : j)]);
                if (u >= 0 && u != v && color[u] >= 0) used[color[u]] = stamp;
            }
        }
        int c = 0;
        while (used[c] == stamp) c++;
        color[v] = c;
        if (c + 1 > ncol) ncol = c + 1;
    }
    free(used);
    s->color_count = ncol;
    s->color_start = calloc((size_t)ncol + 1, sizeof *s->color_start);
    s->color_vert = malloc(sizeof *s->color_vert * (size_t)(n ? n : 1));
    if (!s->color_start || !s->color_vert) {
        free(color);
        return false;
    }
    for (int v = 0; v < n; v++)
        if (color[v] >= 0) s->color_start[color[v] + 1]++;
    for (int c = 0; c < ncol; c++) s->color_start[c + 1] += s->color_start[c];
    int* fill = malloc(sizeof *fill * (size_t)(ncol ? ncol : 1));
    if (!fill) {
        free(color);
        return false;
    }
    for (int c = 0; c < ncol; c++) fill[c] = s->color_start[c];
    for (int v = 0; v < n; v++)
        if (color[v] >= 0) s->color_vert[fill[color[v]]++] = v;
    free(fill);
    free(color);
    return true;
}

// The rotation of a cluster from the current positions (Mueller et al. 2016's iterative method, warm started).
static void polar_rotation(const float A[3][3], float q[4], int iters) {
    for (int it = 0; it < iters; it++) {
        mat4 R = mat4_from_quat(q);
        vec3 r[3] = { v3(R.m[0], R.m[1], R.m[2]), v3(R.m[4], R.m[5], R.m[6]), v3(R.m[8], R.m[9], R.m[10]) };
        vec3 a[3] = { v3(A[0][0], A[1][0], A[2][0]), v3(A[0][1], A[1][1], A[2][1]), v3(A[0][2], A[1][2], A[2][2]) };
        vec3 om = v3_add(v3_add(v3_cross(r[0], a[0]), v3_cross(r[1], a[1])), v3_cross(r[2], a[2]));
        float den = fabsf(v3_dot(r[0], a[0]) + v3_dot(r[1], a[1]) + v3_dot(r[2], a[2])) + 1e-9f;
        om = v3_scale(om, 1.0f / den);
        float w = v3_len(om);
        if (w < 1e-9f) break;
        float dq[4], nq[4];
        quat_from_axis_angle(v3_scale(om, 1.0f / w), w, dq);
        quat_mul(dq, q, nq);
        quat_normalize(nq);
        memcpy(q, nq, sizeof nq);
    }
}

// Soft body clusters: centers taken greedily in vertex order at least radius / 2 apart; each takes the vertices within
// the radius (through the volume: the opposite side of a thin part belongs to the same cluster).
static bool sim_clusters(ClothSim* s) {
    float r = s->mat.cluster_radius;
    int n = s->n;
    if (s->mat.shape_stiffness <= 0.0f || r <= 0.0f || n < 4) return true;
    // a grid of cell r for the members
    float cell = r;
    vec3 lo = s->rest[0];
    for (int i = 1; i < n; i++) lo = v3_min(lo, s->rest[i]);
    int hash = 1;
    while (hash < 2 * n) hash <<= 1;
    uint32_t* start = calloc((size_t)hash + 1, sizeof *start);
    int* item = malloc(sizeof *item * (size_t)n);
    uint32_t* cellh = malloc(sizeof *cellh * (size_t)n);
    if (!start || !item || !cellh) {
        free(start);
        free(item);
        free(cellh);
        return false;
    }
#define CELL_HASH(ix, iy, iz) ((((uint32_t)(ix)) * 73856093u ^ ((uint32_t)(iy)) * 19349663u ^ ((uint32_t)(iz)) * 83492791u) & (uint32_t)(hash - 1))
    for (int i = 0; i < n; i++) {
        vec3 p = v3_sub(s->rest[i], lo);
        cellh[i] = CELL_HASH((int)floorf(p.x / cell), (int)floorf(p.y / cell), (int)floorf(p.z / cell));
        start[cellh[i] + 1]++;
    }
    for (int k = 0; k < hash; k++) start[k + 1] += start[k];
    uint32_t* fill = malloc(sizeof *fill * (size_t)hash);
    if (!fill) {
        free(start);
        free(item);
        free(cellh);
        return false;
    }
    memcpy(fill, start, sizeof *fill * (size_t)hash);
    for (int i = 0; i < n; i++) item[fill[cellh[i]]++] = i;
    free(fill);
    int* centers = malloc(sizeof *centers * (size_t)n);
    int nc = 0;
    uint8_t* covered = calloc((size_t)n, 1);
    int mcap = 0, mcount = 0;
    int* members = NULL;
    vec3* rests = NULL;
    ClothCluster* cl = NULL;
    int clcap = 0;
    bool ok = centers && covered;
    for (int i = 0; ok && i < n; i++) {
        if (covered[i]) continue;
        // members: every vertex within r; the ones within r / 2 no longer start a cluster
        vec3 p = v3_sub(s->rest[i], lo);
        int cx = (int)floorf(p.x / cell), cy = (int)floorf(p.y / cell), cz = (int)floorf(p.z / cell);
        int first = mcount;
        float msum = 0.0f;
        vec3 csum = v3(0, 0, 0);
        for (int dz = -1; dz <= 1 && ok; dz++)
            for (int dy = -1; dy <= 1 && ok; dy++)
                for (int dx = -1; dx <= 1 && ok; dx++) {
                    uint32_t hh = CELL_HASH(cx + dx, cy + dy, cz + dz);
                    for (uint32_t k = start[hh]; k < start[hh + 1]; k++) {
                        int j = item[k];
                        float d = v3_len(v3_sub(s->rest[j], s->rest[i]));
                        if (d > r) continue;
                        bool dup = false; // the same vertex through a hash collision of two cells
                        for (int q = first; q < mcount && !dup; q++) dup = members[q] == j;
                        if (dup) continue;
                        if (!grow((void**)&members, &mcap, mcount + 1, sizeof *members)) { ok = false; break; }
                        members[mcount++] = j;
                        if (d <= 0.5f * r) covered[j] = 1;
                        float m = s->mass[j] > 0.0f ? s->mass[j] : s->mass_avg;
                        msum += m;
                        csum = v3_add(csum, v3_scale(s->rest[j], m));
                    }
                }
        covered[i] = 1;
        if (!ok) break;
        if (mcount - first < 4) {
            mcount = first;
            continue;
        }
        if (!grow((void**)&cl, &clcap, nc + 1, sizeof *cl)) { ok = false; break; }
        cl[nc].start = first;
        cl[nc].count = mcount - first;
        cl[nc].mass = msum;
        centers[nc] = i;
        nc++;
        vec3 c0 = v3_scale(csum, 1.0f / msum);
        void* rr = realloc(rests, sizeof *rests * (size_t)(mcap ? mcap : 1));
        if (!rr) { ok = false; break; }
        rests = rr;
        for (int q = first; q < mcount; q++) rests[q] = v3_sub(s->rest[members[q]], c0);
    }
#undef CELL_HASH
    free(start);
    free(item);
    free(cellh);
    free(centers);
    free(covered);
    if (!ok) {
        free(members);
        free(rests);
        free(cl);
        return false;
    }
    s->cl = cl;
    s->cl_count = nc;
    s->cl_members = members;
    s->cl_rest = rests;
    s->cl_q = malloc(sizeof *s->cl_q * (size_t)(nc ? nc : 1));
    s->cl_frame = malloc(sizeof *s->cl_frame * (size_t)(nc ? nc : 1));
    // vertex -> its (cluster member) entries
    s->vcl_start = csr_alloc(n);
    s->vcl = malloc(sizeof *s->vcl * (size_t)(mcount ? mcount : 1));
    s->cl_weight_sum = calloc((size_t)n, sizeof *s->cl_weight_sum);
    if (!s->cl_q || !s->cl_frame || !s->vcl_start || !s->vcl || !s->cl_weight_sum) return false;
    for (int c = 0; c < nc; c++) {
        quat_identity(s->cl_q[c]);
        for (int q = cl[c].start; q < cl[c].start + cl[c].count; q++) s->vcl_start[members[q] + 1]++;
    }
    csr_prefix(s->vcl_start, n);
    uint32_t* f2 = malloc(sizeof *f2 * (size_t)n);
    if (!f2) return false;
    memcpy(f2, s->vcl_start, sizeof *f2 * (size_t)n);
    for (int c = 0; c < nc; c++)
        for (int q = cl[c].start; q < cl[c].start + cl[c].count; q++) s->vcl[f2[members[q]]++] = (uint32_t)q;
    free(f2);
    return true;
}

// The cluster each member entry belongs to (binary search on the starts)
static int member_cluster(const ClothSim* s, int q) {
    int lo = 0, hi = s->cl_count - 1;
    while (lo < hi) {
        int mid = (lo + hi + 1) / 2;
        if (s->cl[mid].start <= q) lo = mid;
        else hi = mid - 1;
    }
    return lo;
}

// Long range attachments: each free vertex's nearest pinned vertex by the rest geodesic distance (Dijkstra over the
// edges from every fixed vertex at once), the tether as long as that distance times 1 + slack.
static bool sim_tethers(ClothSim* s, int fd_tether) {
    int n = s->n;
    for (int i = 0; i < n; i++) {
        s->fd[fd_tether + i * 2] = i_as_f(-1);
        s->fd[fd_tether + i * 2 + 1] = 0.0f;
    }
    if (!s->mat.tethers) return true;
    float* dist = malloc(sizeof *dist * (size_t)n);
    int* anchor = malloc(sizeof *anchor * (size_t)n);
    int* heap = malloc(sizeof *heap * (size_t)(n + 1));
    int* where = malloc(sizeof *where * (size_t)n); // position in the heap, -1 out, -2 done
    if (!dist || !anchor || !heap || !where) {
        free(dist);
        free(anchor);
        free(heap);
        free(where);
        return false;
    }
    int hn = 0, fixed = 0;
#define HLESS(a, b) (dist[a] < dist[b] || (dist[a] == dist[b] && (a) < (b)))
#define HSWAP(i, j) do { int t_ = heap[i]; heap[i] = heap[j]; heap[j] = t_; where[heap[i]] = i; where[heap[j]] = j; } while (0)
    for (int i = 0; i < n; i++) {
        dist[i] = FLT_MAX;
        anchor[i] = -1;
        where[i] = -1;
        if (s->vflag[i] & CVF_FIXED) {
            dist[i] = 0.0f;
            anchor[i] = i;
            heap[hn] = i;
            where[i] = hn++;
            fixed++;
        }
    }
    // the initial heap is all zeros: already a heap (ties by index)
    for (int k = hn / 2 - 1; k >= 0; k--) {
        int c = k;
        for (;;) {
            int l = 2 * c + 1, r = l + 1, m = c;
            if (l < hn && HLESS(heap[l], heap[m])) m = l;
            if (r < hn && HLESS(heap[r], heap[m])) m = r;
            if (m == c) break;
            HSWAP(c, m);
            c = m;
        }
    }
    while (hn > 0) {
        int u = heap[0];
        where[u] = -2;
        hn--;
        if (hn > 0) {
            heap[0] = heap[hn];
            where[heap[0]] = 0;
            int c = 0;
            for (;;) {
                int l = 2 * c + 1, r = l + 1, m = c;
                if (l < hn && HLESS(heap[l], heap[m])) m = l;
                if (r < hn && HLESS(heap[r], heap[m])) m = r;
                if (m == c) break;
                HSWAP(c, m);
                c = m;
            }
        }
        // the neighbors: the strain limit's graph (the triangles' edges and a rope's stretch springs), else the edges
        int so = (int)s->fd[CKP_STRAIN];
        uint32_t k0 = so > 0 ? s->ix[so + u] : s->v_edge_start[u], k1 = so > 0 ? s->ix[so + u + 1] : s->v_edge_start[u + 1];
        for (uint32_t k = k0; k < k1; k++) {
            int w;
            if (so > 0) w = (int)s->ix[so + n + 1 + k];
            else {
                int e = (int)s->v_edge[k];
                w = (int)(s->edge[e][0] == (uint32_t)u ? s->edge[e][1] : s->edge[e][0]);
            }
            if (where[w] == -2) continue;
            float nd = dist[u] + v3_len(v3_sub(s->rest[u], s->rest[w]));
            if (nd >= dist[w]) continue;
            dist[w] = nd;
            anchor[w] = anchor[u];
            if (where[w] < 0) {
                heap[hn] = w;
                where[w] = hn++;
            }
            int c = where[w];
            while (c > 0) {
                int p = (c - 1) / 2;
                if (!HLESS(heap[c], heap[p])) break;
                HSWAP(c, p);
                c = p;
            }
        }
    }
#undef HLESS
#undef HSWAP
    for (int i = 0; i < n && fixed; i++)
        if (!(s->vflag[i] & CVF_FIXED) && anchor[i] >= 0) {
            s->fd[fd_tether + i * 2] = i_as_f(anchor[i]);
            s->fd[fd_tether + i * 2 + 1] = dist[i] * (1.0f + s->mat.tether_slack);
        }
    if (fixed) s->fd[CKP_TETHER] = (float)fd_tether;
    free(dist);
    free(anchor);
    free(heap);
    free(where);
    return true;
}

ClothSim* cloth_sim_create(const ClothSimDesc* d) {
    int n = d->vert_count;
    if (n <= 0 || !d->rest) return NULL;
    ClothSim* s = calloc(1, sizeof *s);
    if (!s) return NULL;
    s->n = n;
    s->mat = d->mat;
    size_t nv = (size_t)n;
    s->x = calloc(nv, sizeof *s->x);
    s->xt = calloc(nv, sizeof *s->xt);
    s->y = calloc(nv, sizeof *s->y);
    s->tgt = calloc(nv, sizeof *s->tgt);
    s->smg = calloc(nv, sizeof *s->smg);
    s->xnew = calloc(nv, sizeof *s->xnew);
    s->xk = calloc(nv, sizeof *s->xk);
    s->xk1 = calloc(nv, sizeof *s->xk1);
    s->pos = calloc(nv, sizeof *s->pos);
    s->vel = calloc(nv, sizeof *s->vel);
    s->a_prev = calloc(nv, sizeof *s->a_prev);
    s->a_ext = calloc(nv, sizeof *s->a_ext);
    s->rest = malloc(sizeof *s->rest * nv);
    s->rest_shrunk = malloc(sizeof *s->rest_shrunk * nv);
    s->mass = malloc(sizeof *s->mass * nv);
    s->pin = calloc(nv, sizeof *s->pin);
    s->pin_k = calloc(nv, sizeof *s->pin_k);
    s->vflag = calloc(nv, 1);
    s->sg_buckets = 1024;
    while (s->sg_buckets < nv) s->sg_buckets <<= 1;
    s->sg_start = calloc((size_t)s->sg_buckets + 1, sizeof *s->sg_start);
    s->sg_vert = calloc(nv, sizeof *s->sg_vert);
    s->sg_key = calloc(nv, sizeof *s->sg_key);
    s->tri = malloc(sizeof *s->tri * (size_t)(d->tri_count ? d->tri_count : 1));
    if (!s->x || !s->xt || !s->y || !s->tgt || !s->smg || !s->xnew || !s->xk || !s->xk1 || !s->pos || !s->vel || !s->a_prev || !s->a_ext ||
        !s->rest || !s->rest_shrunk || !s->mass || !s->pin || !s->pin_k || !s->vflag || !s->sg_start || !s->sg_vert || !s->sg_key || !s->tri)
        goto fail;
    memcpy(s->rest, d->rest, sizeof *s->rest * nv);
    memcpy(s->pos, d->rest, sizeof *s->pos * nv);
    double msum = 0.0;
    for (int i = 0; i < n; i++) {
        s->mass[i] = d->mass ? d->mass[i] : 0.3f;
        if (!(s->mass[i] > 0.0f)) s->mass[i] = 1e-4f;
        msum += s->mass[i];
        float pw = d->pin ? d->pin[i] : 0.0f;
        s->pin[i] = pw;
        if (pw >= 0.999f) s->vflag[i] |= CVF_FIXED;
        else if (pw > 0.0f) s->pin_k[i] = d->mat.pin_stiffness * pw;
        if (d->no_self && d->no_self[i]) s->vflag[i] |= CVF_NO_SELF;
        if (d->no_objects && d->no_objects[i]) s->vflag[i] |= CVF_NO_OBJ;
        s->x[i] = v4(d->rest[i].x, d->rest[i].y, d->rest[i].z, 0.0f);
    }
    s->mass_avg = (float)(msum / n);

    // Triangles (the degenerate ones are left out)
    int nt = 0;
    uint32_t* tface = d->tri_face ? malloc(sizeof *tface * (size_t)(d->tri_count ? d->tri_count : 1)) : NULL;
    int* face_tris = NULL;
    for (int t = 0; t < d->tri_count; t++) {
        const uint32_t* tr = d->tris[t];
        if (tr[0] >= (uint32_t)n || tr[1] >= (uint32_t)n || tr[2] >= (uint32_t)n || tr[0] == tr[1] || tr[1] == tr[2] ||
            tr[0] == tr[2])
            continue;
        if (tri_area3(d->rest[tr[0]], d->rest[tr[1]], d->rest[tr[2]]) < 1e-14f) continue;
        s->tri[nt][0] = tr[0];
        s->tri[nt][1] = tr[1];
        s->tri[nt][2] = tr[2];
        if (tface) tface[nt] = d->tri_face[t];
        nt++;
    }
    s->tri_count = nt;
    if (tface) { // the kept triangles of each face
        uint32_t maxf = 0;
        for (int t = 0; t < nt; t++) maxf = tface[t] > maxf ? tface[t] : maxf;
        face_tris = calloc((size_t)maxf + 1, sizeof *face_tris);
        if (face_tris)
            for (int t = 0; t < nt; t++) face_tris[tface[t]]++;
        else {
            free(tface);
            tface = NULL;
        }
    }
    // the rest shape with the shrink (each vertex moves toward its triangles' centers by its shrink: used for the
    // self collision's rest distance test only; the frames below take the shrink per triangle)
    memcpy(s->rest_shrunk, d->rest, sizeof *s->rest_shrunk * nv);

    // Edges and hinges
    EdgeRef* er = malloc(sizeof *er * (size_t)(nt ? nt * 3 : 1));
    if (!er) goto fail;
    for (int t = 0; t < nt; t++)
        for (int j = 0; j < 3; j++) {
            uint32_t a = s->tri[t][j], b = s->tri[t][(j + 1) % 3];
            EdgeRef* e = &er[t * 3 + j];
            e->a = a < b ? a : b;
            e->b = a < b ? b : a;
            e->tri = t;
            e->local = (j + 2) % 3;
        }
    qsort(er, (size_t)nt * 3, sizeof *er, cmp_edge);
    int ne = 0, nh = 0;
    for (int k = 0; k < nt * 3;) {
        int q = k + 1;
        while (q < nt * 3 && er[q].a == er[k].a && er[q].b == er[k].b) q++;
        ne++;
        if (q - k == 2 && !quad_diagonal(tface, er[k].tri, er[k + 1].tri, face_tris)) nh++;
        k = q;
    }
    s->edge = malloc(sizeof *s->edge * (size_t)(ne ? ne : 1));
    if (!s->edge) {
        free(er);
        goto fail;
    }
    s->edge_count = ne;
    int ns = d->sew_count + d->spring_count;
    int fd_tri = CKP_COUNT, fd_hin = fd_tri + nt * CKT_SIZE, fd_spr = fd_hin + nh * CKH_SIZE;
    int fd_bound = fd_spr + ns * CKS_SIZE, fd_tether = fd_bound + n, fd_step = fd_tether + 2 * n;
    int fd_contact = (fd_step + n + 3) & ~3, fd_vflag = fd_contact + n * CKC_SLOTS * CKC_SIZE, fd_vkc = fd_vflag + n;
    int fd_sslot = (fd_vkc + n + 3) & ~3, fd_rest = fd_sslot + n * CKV_SLOTS * CKV_SIZE;
    int nlim = 2 * ne; // the strain limit's items: both ends of every edge and of the limited springs
    for (int k = 0; d->spring_limit && k < d->spring_count; k++) nlim += d->spring_limit[k] ? 2 : 0;
    int fd_strain = fd_rest + n * 4;
    s->fd_static = (fd_strain + nlim + 3) & ~3; // the frame's records after it start aligned (vec4 reads)
    s->fd_bound_at = fd_bound;
    if (!fd_reserve(s, s->fd_static + 64)) {
        free(er);
        goto fail;
    }
    s->fd_count = s->fd_static;
    memset(s->fd, 0, sizeof *s->fd * (size_t)s->fd_static);
    s->fd[CKP_TRI] = (float)fd_tri;
    s->fd[CKP_HINGE] = (float)fd_hin;
    s->fd[CKP_SPRING] = (float)fd_spr;
    s->fd[CKP_BOUND] = 0.0f; // set when there are self contacts
    s->fd[CKP_N] = (float)n;
    s->fd[CKP_CONTACT] = (float)fd_contact;
    s->fd[CKP_VFLAG] = (float)fd_vflag;
    s->fd[CKP_VKC] = (float)fd_vkc;
    s->fd[CKP_REST] = (float)fd_rest;
    s->self_active = s->mat.self_collide && nt > 0;
    s->fd[CKP_SSLOT] = s->self_active ? (float)fd_sslot : 0.0f;
    s->fd[CKP_SMASK] = u_as_f(s->sg_buckets - 1);
    s->fd[CKP_SRAD] = s->mat.self_distance;
    s->fd[CKP_SFRIC] = s->mat.self_friction;
    for (int i = 0; i < n; i++) {
        s->fd[fd_vflag + i] = i_as_f((int)s->vflag[i]);
        for (int k = 0; k < CKC_SLOTS; k++) s->fd[fd_contact + (i * CKC_SLOTS + k) * CKC_SIZE] = i_as_f(-1);
        for (int k = 0; k < CKV_SLOTS; k++) s->fd[fd_sslot + (i * CKV_SLOTS + k) * CKV_SIZE] = i_as_f(-1);
        s->fd[fd_rest + i * 4] = s->rest_shrunk[i].x;
        s->fd[fd_rest + i * 4 + 1] = s->rest_shrunk[i].y;
        s->fd[fd_rest + i * 4 + 2] = s->rest_shrunk[i].z;
    }
    double elen = 0.0;
    ne = 0;
    nh = 0;
    for (int k = 0; k < nt * 3;) {
        int q = k + 1;
        while (q < nt * 3 && er[q].a == er[k].a && er[q].b == er[k].b) q++;
        s->edge[ne][0] = er[k].a;
        s->edge[ne][1] = er[k].b;
        elen += v3_len(v3_sub(d->rest[er[k].a], d->rest[er[k].b]));
        ne++;
        if (q - k == 2 && !quad_diagonal(tface, er[k].tri, er[k + 1].tri, face_tris)) {
            int t1 = er[k].tri, t2 = er[k + 1].tri;
            // the edge as the first triangle runs it, its opposite corners
            int l1 = er[k].local, l2 = er[k + 1].local;
            uint32_t v0 = s->tri[t1][(l1 + 1) % 3], v1 = s->tri[t1][(l1 + 2) % 3];
            uint32_t v2 = s->tri[t1][l1], v3i = s->tri[t2][l2];
            float* h = &s->fd[fd_hin + nh * CKH_SIZE];
            h[0] = i_as_f((int)v0);
            h[1] = i_as_f((int)v1);
            h[2] = i_as_f((int)v2);
            h[3] = i_as_f((int)v3i);
            CkHinge g = ck_hinge_angle(d->rest[v0], d->rest[v1], d->rest[v2], d->rest[v3i]);
            h[4] = g.ok ? g.theta : 0.0f;
            float el = v3_len(v3_sub(d->rest[v1], d->rest[v0]));
            float a1 = tri_area3(d->rest[v0], d->rest[v1], d->rest[v2]), a2 = tri_area3(d->rest[v0], d->rest[v1], d->rest[v3i]);
            float bs = 1.0f;
            if (d->bend_scale)
                bs = 0.25f * (d->bend_scale[v0] + d->bend_scale[v1] + d->bend_scale[v2] + d->bend_scale[v3i]);
            h[5] = d->mat.bend * bs * 3.0f * el * el / fmaxf(a1 + a2, 1e-12f);
            h[6] = d->mat.damp_bend;
            nh++;
        }
        k = q;
    }
    free(er);
    free(tface);
    free(face_tris);
    s->hinge_count = nh;
    s->hinge_k = malloc(sizeof *s->hinge_k * (size_t)(nh ? nh : 1));
    s->hinge_kmax = malloc(sizeof *s->hinge_kmax * (size_t)(nh ? nh : 1));
    if (!s->hinge_k || !s->hinge_kmax) goto fail;
    for (int k = 0; k < nh; k++) {
        float* h = &s->fd[fd_hin + k * CKH_SIZE];
        int v[4] = { f_as_i(h[0]), f_as_i(h[1]), f_as_i(h[2]), f_as_i(h[3]) };
        CkHinge g = ck_hinge_angle(d->rest[v[0]], d->rest[v[1]], d->rest[v[2]], d->rest[v[3]]);
        float g2 = g.ok ? v3_dot(g.g0, g.g0) + v3_dot(g.g1, g.g1) + v3_dot(g.g2, g.g2) + v3_dot(g.g3, g.g3) : 0.0f;
        float mmin = FLT_MAX;
        for (int j = 0; j < 4; j++) mmin = fminf(mmin, d->mass ? d->mass[v[j]] : 0.3f);
        s->hinge_k[k] = h[5];
        s->hinge_kmax[k] = g2 > 0.0f ? CLOTH_HINGE_STABLE * mmin / g2 : FLT_MAX;
    }
    s->avg_edge = ne ? (float)(elen / ne) : 0.01f;
    // the self collision's search radius: the largest contact reach (3.25 radii) plus the longest edge, stretched a bit
    // (a triangle within reach of a vertex has a corner within it)
    float emax = 0.0f;
    for (int e = 0; e < s->edge_count; e++) emax = fmaxf(emax, v3_len(v3_sub(d->rest[s->edge[e][0]], d->rest[s->edge[e][1]])));
    s->fd[CKP_SCELL] = s->self_active ? 3.25f * s->mat.self_distance + 1.25f * emax : 0.0f;

    // Triangle frames
    float* kstiff = calloc(nv, sizeof *kstiff);
    if (!kstiff) goto fail;
    for (int t = 0; t < nt; t++) {
        uint32_t ia = s->tri[t][0], ib = s->tri[t][1], ic = s->tri[t][2];
        vec3 X0 = d->rest[ia], e1 = v3_sub(d->rest[ib], X0), e2 = v3_sub(d->rest[ic], X0);
        vec3 N = v3_norm(v3_cross(e1, e2));
        vec3 T = v3_norm(e1);
        if (d->tri_uv) { // warp along the UV map's u
            const float(*uv)[2] = d->tri_uv[t];
            float du1 = uv[1][0] - uv[0][0], dv1 = uv[1][1] - uv[0][1], du2 = uv[2][0] - uv[0][0], dv2 = uv[2][1] - uv[0][1];
            float det = du1 * dv2 - du2 * dv1;
            if (fabsf(det) > 1e-12f) {
                vec3 tu = v3_scale(v3_sub(v3_scale(e1, dv2), v3_scale(e2, dv1)), 1.0f / det);
                tu = v3_sub(tu, v3_scale(N, v3_dot(tu, N)));
                if (v3_dot(tu, tu) > 1e-20f) T = v3_norm(tu);
            }
        }
        vec3 B = v3_cross(N, T);
        float shrink = d->shrink ? (d->shrink[ia] + d->shrink[ib] + d->shrink[ic]) / 3.0f : 0.0f;
        float sc = 1.0f - shrink;
        if (sc < 0.05f) sc = 0.05f;
        float p1x = v3_dot(e1, T) * sc, p1y = v3_dot(e1, B) * sc, p2x = v3_dot(e2, T) * sc, p2y = v3_dot(e2, B) * sc;
        float det = p1x * p2y - p2x * p1y;
        float* r = &s->fd[fd_tri + t * CKT_SIZE];
        r[0] = i_as_f((int)ia);
        r[1] = i_as_f((int)ib);
        r[2] = i_as_f((int)ic);
        r[3] = 0.5f * fabsf(det);
        float id = 1.0f / det;
        r[4] = p2y * id;  // D = Dm^-1, Dm = [[p1x p2x] [p1y p2y]]
        r[5] = -p2x * id;
        r[6] = -p1y * id;
        r[7] = p1x * id;
        float ss = 1.0f;
        if (d->stiff_scale) ss = (d->stiff_scale[ia] + d->stiff_scale[ib] + d->stiff_scale[ic]) / 3.0f;
        r[8] = d->mat.tension * ss;
        r[9] = d->mat.compression * ss;
        r[10] = d->mat.weft_tension * ss;
        r[11] = d->mat.weft_compression * ss;
        r[12] = d->mat.shear * ss;
        r[13] = d->mat.damp_stretch;
        // the corners' stiffness (the Gauss-Newton block's size at rest strain): the substeps the cloth needs
        float bu[3] = { -(r[4] + r[6]), r[4], r[6] }, bv[3] = { -(r[5] + r[7]), r[5], r[7] };
        for (int k = 0; k < 3; k++) {
            float kc = r[3] * (r[8] * bu[k] * bu[k] + r[10] * bv[k] * bv[k] + r[12] * (bu[k] * bu[k] + bv[k] * bv[k]));
            kstiff[s->tri[t][k]] += kc;
        }
    }
    for (int k = 0; k < d->spring_count; k++) { // the rest length springs count in the vertices' stiffness (substeps)
        uint32_t a = d->springs[k][0], b = d->springs[k][1];
        if (a >= (uint32_t)n || b >= (uint32_t)n) continue;
        kstiff[a] += d->spring_k[k];
        kstiff[b] += d->spring_k[k];
        int mid = d->spring_mid ? d->spring_mid[k] : -1;
        if (mid >= 0 && mid < n) kstiff[mid] += 4.0f * d->spring_k[k]; // (ck_line_bend: c = -2)
    }
    for (int i = 0; i < n; i++) {
        if (!(s->vflag[i] & CVF_FIXED)) s->stiff_per_mass = fmaxf(s->stiff_per_mass, kstiff[i] / s->mass[i]);
        s->fd[fd_vkc + i] = 10.0f * kstiff[i];
        s->kstiff_avg += kstiff[i] / (float)n;
    }
    free(kstiff);
    // Springs (sewing)
    s->fd_spr_at = fd_spr;
    int ns_ok = 0;
    for (int k = 0; k < d->sew_count; k++) {
        uint32_t a = d->sew[k][0], b = d->sew[k][1];
        if (a >= (uint32_t)n || b >= (uint32_t)n || a == b) continue;
        float* r = &s->fd[fd_spr + ns_ok * CKS_SIZE];
        r[0] = i_as_f((int)a);
        r[1] = i_as_f((int)b);
        r[2] = 0.0f;
        r[3] = d->mat.sew_stiffness;
        r[4] = d->mat.damp_stretch;
        r[5] = d->mat.sew_force_max;
        for (int q = 6; q < CKS_SIZE; q++) r[q] = 0.0f;
        r[6] = i_as_f(-1);
        ns_ok++;
    }
    s->sew_count = ns_ok;
    for (int k = 0; k < d->spring_count; k++) {
        uint32_t a = d->springs[k][0], b = d->springs[k][1];
        if (a >= (uint32_t)n || b >= (uint32_t)n || a == b) continue;
        float* r = &s->fd[fd_spr + ns_ok * CKS_SIZE];
        r[0] = i_as_f((int)a);
        r[1] = i_as_f((int)b);
        r[2] = v3_len(v3_sub(d->rest[a], d->rest[b]));
        r[3] = d->spring_k[k];
        r[4] = d->mat.damp_stretch;
        r[5] = 0.0f;
        for (int q = 6; q < CKS_SIZE; q++) r[q] = 0.0f;
        int mid = d->spring_mid ? d->spring_mid[k] : -1;
        if (mid >= 0 && mid < n && (uint32_t)mid != a && (uint32_t)mid != b) { // a rope's bending: the rest shape's parts (ck_line_bend)
            vec3 L = v3_add(v3_sub(d->rest[a], v3_scale(d->rest[mid], 2.0f)), d->rest[b]);
            vec3 t = v3_norm(v3_sub(d->rest[b], d->rest[a]));
            float lt = v3_dot(L, t);
            r[7] = v3_len(v3_sub(L, v3_scale(t, lt)));
            r[8] = lt;
            r[4] = d->mat.damp_bend;
        } else mid = -1;
        r[6] = i_as_f(mid);
        ns_ok++;
    }
    s->spring_count = ns_ok;
    int nse = 0; // the springs' list entries: their ends, and the middle of a rope's bending
    for (int k = 0; k < ns_ok; k++) nse += f_as_i(s->fd[fd_spr + k * CKS_SIZE + 6]) >= 0 ? 3 : 2;

    // Per-vertex lists: triangles, hinges, springs (entry = spring * 4 + side; side 2: the middle vertex)
    {
        int ix_vt = 0, ix_vh = ix_vt + n + 1 + nt * 3, ix_vs = ix_vh + n + 1 + nh * 4;
        int ix_sl = ix_vs + n + 1 + nse;
        s->ix_static = ix_sl + n + 1 + nlim;
        if (!ix_reserve(s, s->ix_static + 2 * (n + 1) + 64)) goto fail;
        s->ix_count = s->ix_static;
        memset(s->ix, 0, sizeof *s->ix * (size_t)s->ix_static);
        s->fd[CKP_VT] = (float)ix_vt;
        s->fd[CKP_VH] = (float)ix_vh;
        s->fd[CKP_VS] = (float)ix_vs;
        uint32_t* st = s->ix + ix_vt;
        for (int t = 0; t < nt; t++)
            for (int j = 0; j < 3; j++) st[s->tri[t][j] + 1]++;
        csr_prefix(st, n);
        uint32_t* fill = malloc(sizeof *fill * nv);
        if (!fill) goto fail;
        memcpy(fill, st, sizeof *fill * nv);
        for (int t = 0; t < nt; t++)
            for (int j = 0; j < 3; j++) s->ix[ix_vt + n + 1 + fill[s->tri[t][j]]++] = (uint32_t)(t * 4 + j);
        st = s->ix + ix_vh;
        for (int h = 0; h < nh; h++)
            for (int j = 0; j < 4; j++) st[f_as_i(s->fd[fd_hin + h * CKH_SIZE + j]) + 1]++;
        csr_prefix(st, n);
        memcpy(fill, st, sizeof *fill * nv);
        for (int h = 0; h < nh; h++)
            for (int j = 0; j < 4; j++) {
                int v = f_as_i(s->fd[fd_hin + h * CKH_SIZE + j]);
                s->ix[ix_vh + n + 1 + fill[v]++] = (uint32_t)(h * 4 + j);
            }
        st = s->ix + ix_vs;
        for (int k = 0; k < ns_ok; k++)
            for (int j = 0; j < 3; j++) {
                int v = f_as_i(s->fd[fd_spr + k * CKS_SIZE + (j == 2 ? 6 : j)]);
                if (v >= 0) st[v + 1]++;
            }
        csr_prefix(st, n);
        memcpy(fill, st, sizeof *fill * nv);
        for (int k = 0; k < ns_ok; k++)
            for (int j = 0; j < 3; j++) {
                int v = f_as_i(s->fd[fd_spr + k * CKS_SIZE + (j == 2 ? 6 : j)]);
                if (v >= 0) s->ix[ix_vs + n + 1 + fill[v]++] = (uint32_t)(k * 4 + j);
            }
        // the strain limit: per vertex the other ends of its limited edges, their longest lengths (ck_strain_vertex)
        st = s->ix + ix_sl;
        for (int e = 0; e < ne; e++) st[s->edge[e][0] + 1]++, st[s->edge[e][1] + 1]++;
        for (int k = 0; d->spring_limit && k < d->spring_count; k++) {
            uint32_t a = d->springs[k][0], b = d->springs[k][1];
            if (!d->spring_limit[k] || a >= (uint32_t)n || b >= (uint32_t)n || a == b) continue;
            st[a + 1]++, st[b + 1]++;
        }
        csr_prefix(st, n);
        memcpy(fill, st, sizeof *fill * nv);
        int used = 0;
        for (int e = 0; e < ne + (d->spring_limit ? d->spring_count : 0); e++) {
            uint32_t a, b;
            if (e < ne) a = s->edge[e][0], b = s->edge[e][1];
            else {
                int k = e - ne;
                a = d->springs[k][0], b = d->springs[k][1];
                if (!d->spring_limit[k] || a >= (uint32_t)n || b >= (uint32_t)n || a == b) continue;
            }
            float lmax = (e < ne ? CLOTH_STRAIN_MAX : CLOTH_STRAIN_MAX_ROPE) * v3_len(v3_sub(d->rest[a], d->rest[b]));
            uint32_t qa = fill[a]++, qb = fill[b]++;
            s->ix[ix_sl + n + 1 + qa] = b;
            s->ix[ix_sl + n + 1 + qb] = a;
            s->fd[fd_strain + qa] = lmax;
            s->fd[fd_strain + qb] = lmax;
            used += 2;
        }
        s->fd[CKP_STRAIN] = used > 0 ? (float)ix_sl : 0.0f;
        s->strain_items = used;
        s->strain_lmax = malloc(sizeof *s->strain_lmax * (size_t)(used ? used : 1));
        if (!s->strain_lmax) {
            free(fill);
            goto fail;
        }
        memcpy(s->strain_lmax, s->fd + fd_strain, sizeof *s->strain_lmax * (size_t)used);
        s->fd[CKP_STRAINLEN] = (float)fd_strain;
        free(fill);
    }
    // vertex -> triangles and edges (the self collision's adjacency tests)
    s->v_tri_start = csr_alloc(n);
    s->v_tri = malloc(sizeof *s->v_tri * (size_t)(nt ? nt * 3 : 1));
    s->v_edge_start = csr_alloc(n);
    s->v_edge = malloc(sizeof *s->v_edge * (size_t)(ne ? ne * 2 : 1));
    if (!s->v_tri_start || !s->v_tri || !s->v_edge_start || !s->v_edge) goto fail;
    {
        uint32_t* fill = malloc(sizeof *fill * nv);
        if (!fill) goto fail;
        for (int t = 0; t < nt; t++)
            for (int j = 0; j < 3; j++) s->v_tri_start[s->tri[t][j] + 1]++;
        csr_prefix(s->v_tri_start, n);
        memcpy(fill, s->v_tri_start, sizeof *fill * nv);
        for (int t = 0; t < nt; t++)
            for (int j = 0; j < 3; j++) s->v_tri[fill[s->tri[t][j]]++] = (uint32_t)t;
        for (int e = 0; e < ne; e++)
            for (int j = 0; j < 2; j++) s->v_edge_start[s->edge[e][j] + 1]++;
        csr_prefix(s->v_edge_start, n);
        memcpy(fill, s->v_edge_start, sizeof *fill * nv);
        for (int e = 0; e < ne; e++)
            for (int j = 0; j < 2; j++) s->v_edge[fill[s->edge[e][j]]++] = (uint32_t)e;
        free(fill);
    }
    if (!sim_color(s)) goto fail;
    if (!sim_tethers(s, fd_tether)) goto fail;
    // the trust region: 0.4 of the shortest edge at the vertex (or of its shortest spring: a rope has no triangles)
    float* espr = malloc(sizeof *espr * nv);
    if (!espr) goto fail;
    for (int i = 0; i < n; i++) espr[i] = FLT_MAX;
    for (int k = 0; k < d->spring_count; k++) {
        uint32_t a = d->springs[k][0], b = d->springs[k][1];
        if (a >= (uint32_t)n || b >= (uint32_t)n || a == b) continue;
        float l = v3_len(v3_sub(d->rest[a], d->rest[b]));
        espr[a] = fminf(espr[a], l);
        espr[b] = fminf(espr[b], l);
    }
    for (int i = 0; i < n; i++) {
        float e = FLT_MAX;
        for (uint32_t k = s->v_edge_start[i]; k < s->v_edge_start[i + 1]; k++) {
            const uint32_t* ed = s->edge[s->v_edge[k]];
            e = fminf(e, v3_len(v3_sub(d->rest[ed[0]], d->rest[ed[1]])));
        }
        if (e == FLT_MAX) e = espr[i];
        s->fd[fd_step + i] = 0.4f * (e < FLT_MAX ? e : s->avg_edge);
    }
    free(espr);
    s->fd[CKP_STEP] = (float)fd_step;
    // the rest volume (pressure)
    double vol = 0.0;
    for (int t = 0; t < nt; t++)
        vol += v3_dot(d->rest[s->tri[t][0]], v3_cross(d->rest[s->tri[t][1]], d->rest[s->tri[t][2]])) / 6.0;
    s->rest_volume = (float)fabs(vol);
    // the volume gradient's squared norm at rest (the pressure's stable gain: the mode where the whole body swells)
    {
        vec3* g = calloc(nv, sizeof *g);
        if (!g) goto fail;
        for (int t = 0; t < nt; t++) {
            vec3 a = d->rest[s->tri[t][0]], b = d->rest[s->tri[t][1]], c = d->rest[s->tri[t][2]];
            g[s->tri[t][0]] = v3_add(g[s->tri[t][0]], v3_scale(v3_cross(b, c), 1.0f / 6.0f));
            g[s->tri[t][1]] = v3_add(g[s->tri[t][1]], v3_scale(v3_cross(c, a), 1.0f / 6.0f));
            g[s->tri[t][2]] = v3_add(g[s->tri[t][2]], v3_scale(v3_cross(a, b), 1.0f / 6.0f));
        }
        double G = 0.0;
        for (int i = 0; i < n; i++) G += v3_dot(g[i], g[i]) / (s->mass[i] > 0.0f ? s->mass[i] : s->mass_avg);
        s->press_G = (float)G;
        free(g);
    }
    if (!sim_clusters(s)) goto fail;
    cloth_sim_reset(s, d->rest);
    return s;
fail:
    cloth_sim_free(s);
    return NULL;
}

int cloth_sim_vert_count(const ClothSim* s) { return s ? s->n : 0; }
const vec3* cloth_sim_positions(const ClothSim* s) { return s->pos; }
const vec3* cloth_sim_velocities(const ClothSim* s) { return s->vel; }
int cloth_sim_color_count(const ClothSim* s) { return s->color_count; }

int cloth_sim_sew_count(const ClothSim* s) { return s ? s->sew_count : 0; }

bool cloth_sim_sew_enabled(const ClothSim* s, int i) {
    return s && i >= 0 && i < s->sew_count && s->fd[s->fd_spr_at + i * CKS_SIZE + 3] > 0.0f;
}

void cloth_sim_sew_enable(ClothSim* s, int i, bool on) {
    if (!s || i < 0 || i >= s->sew_count) return;
    float k = on ? s->mat.sew_stiffness : 0.0f;
    float* r = &s->fd[s->fd_spr_at + i * CKS_SIZE];
    if (r[3] == k) return;
    r[3] = k;
    s->static_dirty = true;
}

void cloth_sim_reset(ClothSim* s, const vec3* pos) {
    for (int i = 0; i < s->n; i++) {
        s->pos[i] = pos[i];
        s->x[i] = v4(pos[i].x, pos[i].y, pos[i].z, 0.0f);
        s->vel[i] = v3(0, 0, 0);
        s->a_prev[i] = v3(0, 0, 0);
    }
    for (int c = 0; c < s->cl_count; c++) quat_identity(s->cl_q[c]);
    s->gpu_state_valid = false;
    s->first_frame = true;
}

void cloth_sim_set_state(ClothSim* s, const vec3* pos, const vec3* vel) {
    for (int i = 0; i < s->n; i++) {
        s->pos[i] = pos[i];
        s->x[i] = v4(pos[i].x, pos[i].y, pos[i].z, 0.0f);
        s->vel[i] = vel ? vel[i] : v3(0, 0, 0);
        s->a_prev[i] = v3(0, 0, 0);
    }
    s->gpu_state_valid = false;
    s->first_frame = true;
}

int cloth_sim_extra_count(const ClothSim* s) { return s ? 1 + 3 * s->n + 4 * s->cl_count : 0; }

void cloth_sim_extra_get(const ClothSim* s, float* out) {
    out[0] = s->first_frame ? 1.0f : 0.0f;
    memcpy(out + 1, s->a_prev, sizeof(float) * 3 * (size_t)s->n);
    for (int c = 0; c < s->cl_count; c++) memcpy(out + 1 + 3 * s->n + 4 * c, s->cl_q[c], sizeof(float) * 4);
}

void cloth_sim_extra_set(ClothSim* s, const float* in) {
    s->first_frame = in[0] != 0.0f;
    memcpy(s->a_prev, in + 1, sizeof(float) * 3 * (size_t)s->n);
    for (int c = 0; c < s->cl_count; c++) memcpy(s->cl_q[c], in + 1 + 3 * s->n + 4 * c, sizeof(float) * 4);
    s->gpu_state_valid = false;
}

size_t cloth_sim_memory(const ClothSim* s) {
    if (!s) return 0;
    size_t n = (size_t)s->n;
    return sizeof *s + n * (6 * sizeof(vec4) + 5 * sizeof(vec3) + 4 * sizeof(float) + 1) + (size_t)s->fd_cap * sizeof(float) +
           (size_t)s->ix_cap * sizeof(uint32_t) + (size_t)s->tri_count * 12 * 3 + (size_t)s->edge_count * 16;
}

// ---------------------------------------------------------------------------------------------------------------------
// The step
// ---------------------------------------------------------------------------------------------------------------------

// The area-weighted vertex normals of the current positions (the fields push on the faces) and the volume gradient
static void vertex_normals(const ClothSim* s, vec3* nrm) {
    memset(nrm, 0, sizeof *nrm * (size_t)s->n);
    for (int t = 0; t < s->tri_count; t++) {
        vec3 a = s->pos[s->tri[t][0]], b = s->pos[s->tri[t][1]], c = s->pos[s->tri[t][2]];
        vec3 cr = v3_scale(v3_cross(v3_sub(b, a), v3_sub(c, a)), 1.0f / 6.0f); // area / 3 along the normal
        for (int j = 0; j < 3; j++) nrm[s->tri[t][j]] = v3_add(nrm[s->tri[t][j]], cr);
    }
}

static float mesh_volume(const ClothSim* s) {
    double v = 0.0;
    for (int t = 0; t < s->tri_count; t++)
        v += v3_dot(s->pos[s->tri[t][0]], v3_cross(s->pos[s->tri[t][1]], s->pos[s->tri[t][2]])) / 6.0;
    return (float)v;
}

typedef struct ExtJob {
    ClothSim* s;
    const ClothStepInput* in;
    const vec3* nrm;
    float dp; // pressure (Pa)
} ExtJob;

static void ext_chunk(void* arg, int c) {
    ExtJob* j = arg;
    ClothSim* s = j->s;
    int a = c * CLOTH_CHUNK, b = a + CLOTH_CHUNK > s->n ? s->n : a + CLOTH_CHUNK;
    for (int i = a; i < b; i++) {
        vec3 acc = j->in->gravity;
        float m = s->mass[i];
        if (j->dp != 0.0f) acc = v3_add(acc, v3_scale(j->nrm[i], j->dp / m));
        if (j->in->world && j->in->world->fields > 0 && s->mat.wind_factor > 0.0f) {
            // the fields as wind on the faces (Blender's cloth): only what pushes along the normal, by the area
            vec3 f = phys_world_force(j->in->world, j->in->weights, s->pos[i], s->vel[i], s->avg_edge, 0.0f, i, j->in->step_index);
            vec3 nr = j->nrm[i];
            float a3 = v3_len(nr); // area / 3
            if (a3 > 1e-12f) {
                vec3 nn = v3_scale(nr, 1.0f / a3);
                float area = 3.0f * a3;
                acc = v3_add(acc, v3_scale(nn, v3_dot(f, nn) * s->mat.wind_factor * area / m));
            }
        }
        s->a_ext[i] = acc;
    }
}

// --- Self contacts (once per frame) ---

typedef struct SelfGrid {
    float cell;
    vec3 lo;
    uint32_t mask;
    uint32_t* start; // buckets + 1
    uint32_t* item;
} SelfGrid;

static inline uint32_t cell_hash(int x, int y, int z, uint32_t mask) {
    return ((uint32_t)x * 73856093u ^ (uint32_t)y * 19349663u ^ (uint32_t)z * 83492791u) & mask;
}
static inline int cell_of(float v, float lo, float cell) { return (int)floorf((v - lo) / cell); }

// Puts each primitive's box (inflated by r) in the cells it covers; box(i) gives the box.
typedef struct GridJob {
    const vec3 *lo_box, *hi_box;
    float r, cell;
    vec3 lo;
    int count;
    uint32_t mask;
    uint32_t* cnt;   // cells per item, then their offsets
    uint32_t* hk;    // the entries' buckets, in item order
} GridJob;

#define GRID_CHUNK 4096

static void grid_count_chunk(void* arg, int c) {
    GridJob* j = arg;
    int a = c * GRID_CHUNK, b = a + GRID_CHUNK > j->count ? j->count : a + GRID_CHUNK;
    for (int i = a; i < b; i++) {
        int x0 = cell_of(j->lo_box[i].x - j->r, j->lo.x, j->cell), x1 = cell_of(j->hi_box[i].x + j->r, j->lo.x, j->cell);
        int y0 = cell_of(j->lo_box[i].y - j->r, j->lo.y, j->cell), y1 = cell_of(j->hi_box[i].y + j->r, j->lo.y, j->cell);
        int z0 = cell_of(j->lo_box[i].z - j->r, j->lo.z, j->cell), z1 = cell_of(j->hi_box[i].z + j->r, j->lo.z, j->cell);
        long long e = (long long)(x1 - x0 + 1) * (y1 - y0 + 1) * (z1 - z0 + 1);
        j->cnt[i] = e > (1 << 20) ? (1u << 20) : (uint32_t)e;
    }
}

static void grid_hash_chunk(void* arg, int c) {
    GridJob* j = arg;
    int a = c * GRID_CHUNK, b = a + GRID_CHUNK > j->count ? j->count : a + GRID_CHUNK;
    for (int i = a; i < b; i++) {
        int x0 = cell_of(j->lo_box[i].x - j->r, j->lo.x, j->cell), x1 = cell_of(j->hi_box[i].x + j->r, j->lo.x, j->cell);
        int y0 = cell_of(j->lo_box[i].y - j->r, j->lo.y, j->cell), y1 = cell_of(j->hi_box[i].y + j->r, j->lo.y, j->cell);
        int z0 = cell_of(j->lo_box[i].z - j->r, j->lo.z, j->cell), z1 = cell_of(j->hi_box[i].z + j->r, j->lo.z, j->cell);
        uint32_t k = j->cnt[i], end = j->cnt[i + 1];
        for (int z = z0; z <= z1 && k < end; z++)
            for (int y = y0; y <= y1 && k < end; y++)
                for (int x = x0; x <= x1 && k < end; x++) j->hk[k++] = cell_hash(x, y, z, j->mask);
    }
}

// The items' boxes (grown by r) in a hashed grid of cells: the items of a bucket in increasing order. The cells and
// hashes are found in parallel; the counting sort by bucket is one pass over the entries.
static bool grid_build(SelfGrid* g, int count, const vec3* lo_box, const vec3* hi_box, float r, float cell, vec3 lo) {
    g->cell = cell;
    g->lo = lo;
    GridJob j = { lo_box, hi_box, r, cell, lo, count, 0, NULL, NULL };
    j.cnt = malloc(sizeof *j.cnt * ((size_t)count + 1));
    if (!j.cnt) return false;
    int chunks = (count + GRID_CHUNK - 1) / GRID_CHUNK;
    tl_parallel_for(chunks, grid_count_chunk, &j);
    long long entries = 0;
    for (int i = 0; i < count; i++) {
        uint32_t c = j.cnt[i];
        j.cnt[i] = (uint32_t)entries;
        entries += c;
        if (entries > (1ll << 28)) {
            free(j.cnt);
            return false;
        }
    }
    j.cnt[count] = (uint32_t)entries;
    uint32_t buckets = 1024;
    while (buckets < (uint32_t)(entries * 2) && buckets < (1u << 28)) buckets <<= 1;
    g->mask = j.mask = buckets - 1;
    g->start = calloc((size_t)buckets + 1, sizeof *g->start);
    g->item = malloc(sizeof *g->item * (size_t)(entries ? entries : 1));
    j.hk = malloc(sizeof *j.hk * (size_t)(entries ? entries : 1));
    bool ok = g->start && g->item && j.hk;
    if (ok) {
        tl_parallel_for(chunks, grid_hash_chunk, &j);
        for (long long k = 0; k < entries; k++) g->start[j.hk[k] + 1]++;
        for (uint32_t k = 0; k < buckets; k++) g->start[k + 1] += g->start[k];
        uint32_t* fill = malloc(sizeof *fill * buckets);
        ok = fill != NULL;
        if (ok) {
            memcpy(fill, g->start, sizeof *fill * buckets);
            for (int i = 0; i < count; i++)
                for (uint32_t k = j.cnt[i]; k < j.cnt[i + 1]; k++) g->item[fill[j.hk[k]]++] = (uint32_t)i;
        }
        free(fill);
    }
    free(j.hk);
    free(j.cnt);
    return ok;
}
static void grid_free(SelfGrid* g) {
    free(g->start);
    free(g->item);
    memset(g, 0, sizeof *g);
}

static bool tri_has(const ClothSim* s, int t, uint32_t v) { return s->tri[t][0] == v || s->tri[t][1] == v || s->tri[t][2] == v; }

// The frame's collider grid after the static data (fd: the collider triangles and the grid's header; ix: its buckets
// and items): the kernel finds each substep's contacts in it.
static bool detect(ClothSim* s, const ClothStepInput* in, ClothStepStats* st) {
    int n = s->n;
    int fd_at = s->fd_static, ix_at = s->ix_static;
    const ClothColliders* cc = in->colliders;
    int chunks = (n + CLOTH_CHUNK - 1) / CLOTH_CHUNK;
    s->contact_count = 0;
    s->self_count = 0;
    // collider triangles (corners at the frame's start and end, and their settings)
    int ntc = cc && s->mat.collide_objects ? cc->tri_count : 0;
    if (!fd_reserve(s, fd_at + ntc * CKL_SIZE + CKG_SIZE + 64)) return false;
    s->fd[CKP_COLL] = (float)fd_at;
    s->fd[CKP_CGRID] = 0.0f;
    float tri_ext = 0.0f, cmove = 0.0f;
    for (int t = 0; t < ntc; t++) {
        float* r = s->fd + fd_at + t * CKL_SIZE;
        for (int j = 0; j < 3; j++) {
            r[j * 4] = cc->p0[t][j].x;
            r[j * 4 + 1] = cc->p0[t][j].y;
            r[j * 4 + 2] = cc->p0[t][j].z;
            r[j * 4 + 3] = 0.0f;
            r[12 + j * 4] = cc->p1[t][j].x;
            r[12 + j * 4 + 1] = cc->p1[t][j].y;
            r[12 + j * 4 + 2] = cc->p1[t][j].z;
            r[12 + j * 4 + 3] = 0.0f;
            cmove = fmaxf(cmove, v3_len(v3_sub(cc->p1[t][j], cc->p0[t][j])));
        }
        r[24] = cc->outer[t];
        r[25] = cc->inner[t];
        r[26] = 0.5f * (s->mat.friction + cc->friction[t]);
        r[27] = cc->single[t] ? 1.0f : 0.0f;
        tri_ext += v3_len(v3_sub(cc->p0[t][1], cc->p0[t][0]));
    }
    fd_at += ntc * CKL_SIZE;
    if (ntc > 0) {
        // the hash grid: each triangle's swept box grown by the largest reach of a vertex's search in a substep
        int S = in->substeps < 1 ? 1 : in->substeps;
        float h = in->dt / (float)S, vmax = 0.0f;
        for (int i = 0; i < n; i++) vmax = fmaxf(vmax, v3_len(s->vel[i]));
        float creach = s->mat.collide_distance + cc->outer_max + 2.0f * vmax * h + v3_len(in->gravity) * h * h + cmove / (float)S + 0.005f;
        float cell = fmaxf(2.0f * creach, tri_ext / (float)ntc);
        vec3 lo = cc->p0[0][0];
        vec3* blo = malloc(sizeof *blo * (size_t)ntc);
        vec3* bhi = malloc(sizeof *bhi * (size_t)ntc);
        if (!blo || !bhi) {
            free(blo);
            free(bhi);
            return false;
        }
        for (int t = 0; t < ntc; t++) {
            vec3 a = cc->p0[t][0], b = a;
            for (int j = 0; j < 3; j++) {
                a = v3_min(a, v3_min(cc->p0[t][j], cc->p1[t][j]));
                b = v3_max(b, v3_max(cc->p0[t][j], cc->p1[t][j]));
            }
            blo[t] = a;
            bhi[t] = b;
            lo = v3_min(lo, a);
        }
        lo = v3_sub(lo, v3_splat(creach + cell));
        SelfGrid g;
        memset(&g, 0, sizeof g);
        bool ok = grid_build(&g, ntc, blo, bhi, creach, cell, lo);
        free(blo);
        free(bhi);
        uint32_t buckets = g.mask + 1;
        uint32_t entries = ok ? g.start[buckets] : 0;
        if (ok && !ix_reserve(s, ix_at + (int)buckets + 1 + (int)entries + 16)) ok = false;
        if (!ok) {
            grid_free(&g);
            return false;
        }
        memcpy(s->ix + ix_at, g.start, sizeof *g.start * ((size_t)buckets + 1));
        memcpy(s->ix + ix_at + buckets + 1, g.item, sizeof *g.item * (size_t)entries);
        float* gh = s->fd + fd_at;
        gh[0] = lo.x;
        gh[1] = lo.y;
        gh[2] = lo.z;
        gh[3] = cell;
        memcpy(&gh[4], &g.mask, sizeof g.mask);
        gh[5] = i_as_f(ix_at);
        gh[6] = i_as_f(ix_at + (int)buckets + 1);
        gh[7] = 0.0f;
        s->fd[CKP_CGRID] = (float)fd_at;
        s->fd[CKP_CREACH] = creach;
        fd_at += CKG_SIZE;
        ix_at += (int)buckets + 1 + (int)entries;
        grid_free(&g);
    }
    s->fd[CKP_BOUND] = s->self_active ? (float)s->fd_bound_at : 0.0f; // the self contacts' bounds (found per substep)
    s->fd_count = fd_at;
    s->ix_count = ix_at;
    if (st) {
        st->contacts = s->contact_count;
        st->self_contacts = s->self_count;
    }
    return true;
}

// --- Iterations ---

typedef struct SolveJob {
    ClothSim* s;
    CkGlobals g;
    int first, count; // the color's vertices in color_vert
    bool inplace;     // no self contacts: nothing couples a color's vertices, the results go straight to x
} SolveJob;

#define SOLVE_CHUNK 64

static void solve_chunk(void* arg, int c) {
    SolveJob* j = arg;
    int a = c * SOLVE_CHUNK, b = a + SOLVE_CHUNK > j->count ? j->count : a + SOLVE_CHUNK;
    for (int k = a; k < b; k++) {
        int v = j->s->color_vert[j->first + k];
        vec3 p = ck_solve_vertex(&j->g, v);
        if (j->inplace) j->s->x[v] = v4(p.x, p.y, p.z, 0.0f);
        else j->s->xnew[v] = v4(p.x, p.y, p.z, 0.0f);
    }
}

static void bound_chunk(void* arg, int c) {
    SolveJob* j = arg;
    ClothSim* s = j->s;
    int a = c * CLOTH_CHUNK, b = a + CLOTH_CHUNK > s->n ? s->n : a + CLOTH_CHUNK;
    int bo = (int)s->fd[CKP_BOUND];
    for (int i = a; i < b; i++) s->fd[bo + i] = ck_vertex_bound(&j->g, i);
}

// The collider contacts of each vertex at the substep's start (the kernel's detection, as the GPU does it)
static void detect_chunk(void* arg, int c) {
    SolveJob* j = arg;
    ClothSim* s = j->s;
    int a = c * CLOTH_CHUNK, b = a + CLOTH_CHUNK > s->n ? s->n : a + CLOTH_CHUNK;
    int co = (int)s->fd[CKP_CONTACT];
    float kappa = s->fd[CKP_KAPPA];
    int found = 0;
    for (int i = a; i < b; i++) {
        CkDetect d = ck_detect_vertex(&j->g, i);
        int tr[3] = { d.t0, d.t1, d.t2 };
        float sd[3] = { d.s0, d.s1, d.s2 }, dd[3] = { d.d0, d.d1, d.d2 };
        for (int k = 0; k < CKC_SLOTS; k++) {
            float* r = s->fd + co + (i * CKC_SLOTS + k) * CKC_SIZE;
            r[0] = i_as_f(tr[k]);
            if (tr[k] < 0) continue;
            int l = (int)s->fd[CKP_COLL] + tr[k] * CKL_SIZE;
            r[1] = sd[k];
            r[2] = s->mat.collide_distance + s->fd[l + 24];
            r[3] = s->fd[l + 26];
            r[4] = kappa * s->xt[i].w + s->fd[(int)s->fd[CKP_VKC] + i];
            r[5] = dd[k];
            found++;
        }
    }
    tl_atomic_add(&s->contacts_found, found);
}

// The soft body clusters' goals from the current positions
typedef struct ClusterJob {
    ClothSim* s;
} ClusterJob;

static void cluster_chunk(void* arg, int c) {
    ClothSim* s = ((ClusterJob*)arg)->s;
    const ClothCluster* cl = &s->cl[c];
    vec3 cm = v3(0, 0, 0);
    for (int q = cl->start; q < cl->start + cl->count; q++) {
        int v = s->cl_members[q];
        cm = v3_add(cm, v3_scale(v4_xyz(s->x[v]), s->mass[v]));
    }
    cm = v3_scale(cm, 1.0f / cl->mass);
    float A[3][3] = { { 0 } };
    for (int q = cl->start; q < cl->start + cl->count; q++) {
        int v = s->cl_members[q];
        vec3 p = v3_scale(v3_sub(v4_xyz(s->x[v]), cm), s->mass[v]);
        vec3 r = s->cl_rest[q];
        A[0][0] += p.x * r.x; A[0][1] += p.x * r.y; A[0][2] += p.x * r.z;
        A[1][0] += p.y * r.x; A[1][1] += p.y * r.y; A[1][2] += p.y * r.z;
        A[2][0] += p.z * r.x; A[2][1] += p.z * r.y; A[2][2] += p.z * r.z;
    }
    polar_rotation(A, s->cl_q[c], 4);
    mat4 R = mat4_from_quat(s->cl_q[c]);
    R.m[12] = cm.x;
    R.m[13] = cm.y;
    R.m[14] = cm.z;
    s->cl_frame[c] = R;
}

static void cluster_goal_chunk(void* arg, int c) {
    ClothSim* s = ((ClusterJob*)arg)->s;
    int a = c * CLOTH_CHUNK, b = a + CLOTH_CHUNK > s->n ? s->n : a + CLOTH_CHUNK;
    for (int i = a; i < b; i++) {
        uint32_t k0 = s->vcl_start[i], k1 = s->vcl_start[i + 1];
        if (k1 <= k0) {
            s->smg[i].w = 0.0f;
            continue;
        }
        vec3 g = v3(0, 0, 0);
        for (uint32_t k = k0; k < k1; k++) {
            int q = (int)s->vcl[k];
            g = v3_add(g, mat4_mul_point(s->cl_frame[member_cluster(s, q)], s->cl_rest[q]));
        }
        g = v3_scale(g, 1.0f / (float)(k1 - k0));
        s->smg[i] = v4(g.x, g.y, g.z, s->mat.shape_stiffness / (s->fd[CKP_H] * s->fd[CKP_H]) * s->mass[i]);
    }
}

static void update_clusters(ClothSim* s) {
    if (!s->cl_count) return;
    ClusterJob j = { s };
    run_items(s->cl_count, cluster_chunk, &j);
    run_items((s->n + CLOTH_CHUNK - 1) / CLOTH_CHUNK, cluster_goal_chunk, &j);
}

float cloth_cheb_rho(void) {
    static float rho = -1.0f;
    if (rho < 0.0f) {
        const char* e = getenv("TLENDER_CLOTH_RHO"); // experiments
        rho = e ? (float)atof(e) : CLOTH_CHEBYSHEV_RHO;
    }
    return rho;
}

// Runs fn over count items: inline when there is only one (waking the pool costs more than a small color)
static void run_items(int count, void (*fn)(void*, int), void* arg) {
    if (count <= 0) return;
    if (count == 1) fn(arg, 0);
    else tl_parallel_for(count, fn, arg);
}

// Chebyshev acceleration of the iterations (Wang 2015, as VBD uses it): x <- w (x_new - x_{k-1}) + x_{k-1}
typedef struct ChebJob {
    ClothSim* s;
    float w;
} ChebJob;
static void cheb_chunk(void* arg, int c) {
    ChebJob* j = arg;
    ClothSim* s = j->s;
    int a = c * CLOTH_CHUNK, b = a + CLOTH_CHUNK > s->n ? s->n : a + CLOTH_CHUNK;
    int bo = (int)s->fd[CKP_BOUND];
    for (int i = a; i < b; i++) {
        vec4 xn = s->x[i];
        if (!(s->vflag[i] & CVF_FIXED) && j->w != 1.0f) {
            vec4 p = s->xk1[i];
            vec3 r = v3(p.x + j->w * (xn.x - p.x), p.y + j->w * (xn.y - p.y), p.z + j->w * (xn.z - p.z));
            // the extrapolation stays inside the trust region of the step (an overestimated spectral radius diverges)
            int so = (int)s->fd[CKP_STEP];
            if (so > 0) {
                vec3 e = v3_sub(r, v4_xyz(xn));
                float el = v3_len(e), lim = s->fd[so + i];
                if (el > lim) r = v3_add(v4_xyz(xn), v3_scale(e, lim / el));
            }
            if (bo > 0 && s->fd[bo + i] > 0.0f) { // the bound still holds
                vec3 d = v3_sub(r, v4_xyz(s->xt[i]));
                float l = v3_len(d), bd = s->fd[bo + i];
                if (l > bd) r = v3_add(v4_xyz(s->xt[i]), v3_scale(d, bd / l));
            }
            s->x[i] = v4(r.x, r.y, r.z, 0.0f);
        }
        s->xk1[i] = s->xk[i];
        s->xk[i] = s->x[i];
    }
}

// The self collision's grid of the substep: the vertices by the bucket of their position at its start (a counting
// sort; the GPU fills its own with atomics: the order inside a bucket does not change what the detection keeps)
static void self_key_chunk(void* arg, int c) {
    SolveJob* j = arg;
    ClothSim* s = j->s;
    int a = c * CLOTH_CHUNK, b = a + CLOTH_CHUNK > s->n ? s->n : a + CLOTH_CHUNK;
    for (int i = a; i < b; i++) s->sg_key[i] = ck_self_bucket(&j->g, v4_xyz(s->xt[i]));
}

static void self_grid_build(SolveJob* j) {
    ClothSim* s = j->s;
    uint32_t B = s->sg_buckets;
    run_items((s->n + CLOTH_CHUNK - 1) / CLOTH_CHUNK, self_key_chunk, j);
    memset(s->sg_start, 0, sizeof *s->sg_start * ((size_t)B + 1));
    for (int i = 0; i < s->n; i++) s->sg_start[s->sg_key[i] + 1]++;
    for (uint32_t h = 0; h < B; h++) s->sg_start[h + 1] += s->sg_start[h];
    for (int i = 0; i < s->n; i++) s->sg_vert[s->sg_start[s->sg_key[i]]++] = (uint32_t)i;
    for (uint32_t h = B; h > 0; h--) s->sg_start[h] = s->sg_start[h - 1]; // the scatter moved each start to the next
    s->sg_start[0] = 0;
}

// The self contacts of each vertex at the substep's start (the kernel's detection, as the GPU does it)
static void self_detect_chunk(void* arg, int c) {
    SolveJob* j = arg;
    ClothSim* s = j->s;
    int a = c * CLOTH_CHUNK, b = a + CLOTH_CHUNK > s->n ? s->n : a + CLOTH_CHUNK;
    int so = (int)s->fd[CKP_SSLOT], vkc = (int)s->fd[CKP_VKC];
    float kappa = s->fd[CKP_KAPPA];
    int found = 0;
    for (int i = a; i < b; i++) {
        CkSelfDetect d = ck_detect_self(&j->g, i);
        int dt[CKV_SLOTS] = { d.t0, d.t1, d.t2, d.t3 };
        float dd[CKV_SLOTS] = { d.d0, d.d1, d.d2, d.d3 }, ds[CKV_SLOTS] = { d.s0, d.s1, d.s2, d.s3 };
        for (int k = 0; k < CKV_SLOTS; k++) {
            float* r = s->fd + so + (i * CKV_SLOTS + k) * CKV_SIZE;
            r[0] = i_as_f(dt[k]);
            if (dt[k] < 0) continue;
            r[1] = kappa * s->xt[i].w + s->fd[vkc + i];
            r[2] = ds[k];
            r[3] = dd[k];
            found++;
        }
    }
    tl_atomic_add(&s->self_found, found);
}

static void iterate_cpu(ClothSim* s, int iterations, bool frame_start) {
    SolveJob j;
    j.s = s;
    j.g.x = s->x;
    j.g.xt = s->xt;
    j.g.y = s->y;
    j.g.tgt = s->tgt;
    j.g.smg = s->smg;
    j.g.fd = s->fd;
    j.g.ix = s->ix;
    j.g.sg = s->sg_start;
    j.g.sv = s->sg_vert;
    j.inplace = !s->self_active; // self contacts read the other vertices of a color: Jacobi inside it (deterministic)
    int chunks = (s->n + CLOTH_CHUNK - 1) / CLOTH_CHUNK;
    if (s->fd[CKP_CGRID] > 0.0f) {
        s->contacts_found = 0;
        run_items(chunks, detect_chunk, &j);
        s->contact_count = s->contacts_found;
    }
    if (s->self_active) {
        if (frame_start) { // the self contacts of the frame (each substep evaluates them where the vertices are)
            self_grid_build(&j);
            s->self_found = 0;
            run_items(chunks, self_detect_chunk, &j);
            s->self_count = s->self_found;
        }
        run_items(chunks, bound_chunk, &j);
    }
    memcpy(s->xk, s->x, sizeof *s->xk * (size_t)s->n);
    memcpy(s->xk1, s->x, sizeof *s->xk1 * (size_t)s->n);
    float rho = cloth_cheb_rho();
    float w = 1.0f, rho2 = rho * rho;
    for (int it = 0; it < iterations; it++) {
        update_clusters(s);
        for (int c = 0; c < s->color_count; c++) {
            j.first = s->color_start[c];
            j.count = s->color_start[c + 1] - j.first;
            if (!j.count) continue;
            run_items((j.count + SOLVE_CHUNK - 1) / SOLVE_CHUNK, solve_chunk, &j);
            for (int k = 0; !j.inplace && k < j.count; k++) { // commit the color (Jacobi inside it: the result is deterministic)
                int v = s->color_vert[j.first + k];
                s->x[v] = s->xnew[v];
            }
        }
        if (rho > 0.0f) { // (off by default: the step would only shift the iterates)
            w = it == 0 ? 1.0f : (it == 1 ? 2.0f / (2.0f - rho2) : 4.0f / (4.0f - rho2 * w));
            ChebJob cj = { s, w };
            run_items(chunks, cheb_chunk, &cj);
        }
    }
}

// The strain limits of a substep: the edges at a hinge near the stable maximum (a quarter of it or more: a strip far stiffer
// than leather; cloth is at 1e-5 to 1e-3 of it) are not limited (ck_strain_vertex)
static void strain_limits_for(ClothSim* s, float h) {
    int so = (int)s->fd[CKP_STRAIN], lo = (int)s->fd[CKP_STRAINLEN], n = s->n;
    if (so <= 0 || !s->strain_lmax) return;
    uint8_t* stiff = calloc((size_t)n, 1);
    if (!stiff) return;
    int ho = (int)s->fd[CKP_HINGE];
    for (int k = 0; k < s->hinge_count; k++)
        if (s->hinge_k[k] >= CLOTH_STRAIN_STIFF_HINGE * s->hinge_kmax[k] / (h * h))
            for (int j = 0; j < 4; j++) stiff[f_as_i(s->fd[ho + k * CKH_SIZE + j])] = 1;
    for (int v = 0; v < n; v++)
        for (uint32_t k = s->ix[so + v]; k < s->ix[so + v + 1]; k++) {
            uint32_t w = s->ix[so + n + 1 + k];
            s->fd[lo + k] = stiff[v] || stiff[w] ? FLT_MAX : s->strain_lmax[k];
        }
    free(stiff);
}

// The strain limit's passes (ck_strain_vertex): Gauss-Seidel over the vertex colors (no two vertices of a color share
// an edge: each color is updated in place, the result does not depend on the threads)
typedef struct StrainJob {
    ClothSim* s;
    CkGlobals g;
    int first, count;
} StrainJob;
static void strain_chunk(void* arg, int c) {
    StrainJob* j = arg;
    int a = c * SOLVE_CHUNK, b = a + SOLVE_CHUNK > j->count ? j->count : a + SOLVE_CHUNK;
    for (int k = a; k < b; k++) {
        int v = j->s->color_vert[j->first + k];
        vec3 p = ck_strain_vertex(&j->g, v);
        j->s->x[v] = v4(p.x, p.y, p.z, 0.0f);
    }
}
int cloth_strain_passes(const ClothSim* s) {
    if (!(s->fd[CKP_STRAIN] > 0.0f)) return 0;
    return s->tri_count ? CLOTH_STRAIN_PASSES : CLOTH_STRAIN_PASSES_LINES;
}
typedef struct StrainCheck {
    ClothSim* s;
    CkGlobals g;
    volatile int32_t any;
} StrainCheck;
static void strain_check_chunk(void* arg, int c) {
    StrainCheck* j = arg;
    int a = c * CLOTH_CHUNK, b = a + CLOTH_CHUNK > j->s->n ? j->s->n : a + CLOTH_CHUNK;
    for (int i = a; i < b && !j->any; i++)
        if (ck_strain_violated(&j->g, i)) tl_atomic_add(&j->any, 1);
}
// The passes only when some edge is over its limit (most substeps of a cloth have none: they cost a pass's reads)
static void strain_limit_cpu(ClothSim* s, int passes) {
    if (passes <= 0) return;
    StrainCheck chk = { s, { s->x, s->xt, s->y, s->tgt, s->smg, s->fd, s->ix }, 0 };
    run_items((s->n + CLOTH_CHUNK - 1) / CLOTH_CHUNK, strain_check_chunk, &chk);
    if (!chk.any) return;
    StrainJob j = { s, { s->x, s->xt, s->y, s->tgt, s->smg, s->fd, s->ix }, 0, 0 };
    for (int p = 0; p < passes; p++)
        for (int c = 0; c < s->color_count; c++) {
            j.first = s->color_start[c];
            j.count = s->color_start[c + 1] - j.first;
            run_items((j.count + SOLVE_CHUNK - 1) / SOLVE_CHUNK, strain_chunk, &j);
        }
}

// The per-substep stiffnesses of the contact records (kappa m / h^2)
static void set_contact_stiffness(ClothSim* s, float h) {
    float inv = CLOTH_CONTACT_KAPPA / (h * h);
    s->fd[CKP_KAPPA] = inv; // the collider contacts take it times their vertex's mass when they are found
    s->fd[CKP_CDIST] = s->mat.collide_distance;
    s->fd[CKP_CDAMP] = s->mat.collide_damping;
}

bool cloth_sim_step(ClothSim* s, const ClothStepInput* in, ClothStepStats* st) {
    double t0 = tl_time_seconds();
    if (st) memset(st, 0, sizeof *st);
    int n = s->n;
    int S = in->substeps < 1 ? 1 : in->substeps;
    int iters = in->iterations < 1 ? 1 : in->iterations;
    float h = in->dt / (float)S;
    int chunks = (n + CLOTH_CHUNK - 1) / CLOTH_CHUNK;
    // External accelerations of the frame
    vec3* nrm = malloc(sizeof *nrm * (size_t)n);
    if (!nrm) return false;
    vertex_normals(s, nrm);
    float vol = (s->mat.use_pressure || (st != NULL)) ? mesh_volume(s) : 0.0f;
    if (st) st->volume = vol;
    // the pressure (per substep, in the kernel): its gain at most the stable one of the mode where the whole body swells
    // (gain G h^2 / V0 <= 0.5, G = sum |dV/dx|^2 / m), so the volume term cannot blow up even when asked to be stiff
    s->fd[CKP_PON] = s->mat.use_pressure && s->tri_count ? 1.0f : 0.0f;
    s->fd[CKP_PRESS] = 0.0f;
    if (s->mat.use_pressure) {
        float v0 = s->mat.use_pressure_volume && s->mat.target_volume > 0.0f ? s->mat.target_volume : s->rest_volume;
        float gain = s->mat.pressure_factor * 1000.0f;
        if (s->press_G > 0.0f) gain = fminf(gain, 0.5f * v0 / (s->press_G * h * h));
        s->fd[CKP_P0] = s->mat.pressure;
        s->fd[CKP_PGAIN] = gain;
        s->fd[CKP_V0] = v0;
    }
    float dp = 0.0f;
    ExtJob ej = { s, in, nrm, dp };
    tl_parallel_for(chunks, ext_chunk, &ej);
    if (s->first_frame) // no acceleration measured yet: the initial guess takes the external one whole
        for (int i = 0; i < n; i++) s->a_prev[i] = s->a_ext[i];
    free(nrm);
    double td = tl_time_seconds();
    if (!detect(s, in, st)) return false;
    if (st) st->ms_detect = (tl_time_seconds() - td) * 1000.0;
    s->fd[CKP_H] = h;
    s->fd[CKP_FRICTION_EPS] = 1e-3f * h; // 1 mm/s
    s->fd[CKP_TETHER_K] = 16.0f / (h * h);
    {
        int fl = CKF_LINE_SEARCH;
        const char* e = getenv("TLENDER_CLOTH_FLAGS"); // experiments: the CKF_* bits
        if (e) fl = atoi(e);
        s->fd[CKP_FLAGS] = i_as_f(fl);
    }
    if (s->hinge_h != h) { // the hinges as stiff as asked, at most the stable maximum of this substep
        s->hinge_h = h;
        int ho = (int)s->fd[CKP_HINGE];
        for (int k = 0; k < s->hinge_count; k++) s->fd[ho + k * CKH_SIZE + 5] = fminf(s->hinge_k[k], s->hinge_kmax[k] / (h * h));
        strain_limits_for(s, h);
    }
    set_contact_stiffness(s, h);
    s->fd[CKP_SMOVE] = (float)S; // the self contacts are found once per frame: their reach covers its motion
    double ts = tl_time_seconds();
    if (getenv("TLENDER_CLOTH_PROF"))
        fprintf(stderr, "cloth: preparo %.2f ms, detecção %.2f ms, rigidez %.2f ms\n", (td - t0) * 1000.0, st ? st->ms_detect : 0.0,
                (ts - td) * 1000.0 - (st ? st->ms_detect : 0.0));
    bool gpu_done = false;
    if (in->gpu && !s->gpu_failed) gpu_done = cloth_gpu_frame(s, in, S, iters);
    if (!gpu_done) {
        for (int k = 0; k < S; k++) {
            float ta = (float)k / (float)S, tb = (float)(k + 1) / (float)S;
            s->fd[CKP_T0] = ta;
            s->fd[CKP_T1] = tb;
            for (int i = 0; i < n; i++) {
                vec3 xi = v4_xyz(s->x[i]);
                vec3 tg = s->rest[i];
                if (s->pin[i] > 0.0f || (s->vflag[i] & CVF_FIXED)) {
                    vec3 a = in->target0 ? in->target0[i] : s->rest[i];
                    vec3 b = in->target1 ? in->target1[i] : s->rest[i];
                    tg = v3_add(a, v3_scale(v3_sub(b, a), tb));
                }
                if (s->vflag[i] & CVF_FIXED) {
                    s->xt[i] = v4(xi.x, xi.y, xi.z, 0.0f);
                    s->x[i] = v4(tg.x, tg.y, tg.z, 0.0f);
                    s->y[i] = s->x[i];
                    s->tgt[i] = v4(0, 0, 0, 0);
                    continue;
                }
                s->tgt[i] = v4(tg.x, tg.y, tg.z, s->pin_k[i]);
                vec3 v = s->vel[i], a = s->a_ext[i];
                s->xt[i] = v4(xi.x, xi.y, xi.z, s->mass[i]);
                vec3 y = v3_add(v3_add(xi, v3_scale(v, h)), v3_scale(a, h * h));
                s->y[i] = v4(y.x, y.y, y.z, s->mat.air);
                // VBD's adaptive initialization: the external acceleration only as far as the last one went along it
                float al = v3_len(a);
                float f = 0.0f;
                if (al > 1e-9f) f = clampf(v3_dot(s->a_prev[i], a) / (al * al), 0.0f, 1.0f);
                vec3 x0 = v3_add(v3_add(xi, v3_scale(v, h)), v3_scale(a, h * h * f));
                s->x[i] = v4(x0.x, x0.y, x0.z, 0.0f);
            }
            if (s->fd[CKP_PON] > 0.5f) { // the substep's pressure from its starting volume (the GPU reduces it the same)
                double v = 0.0;
                for (int t = 0; t < s->tri_count; t++)
                    v += ck_tri_volume(v4_xyz(s->xt[s->tri[t][0]]), v4_xyz(s->xt[s->tri[t][1]]), v4_xyz(s->xt[s->tri[t][2]]));
                s->fd[CKP_PRESS] = ck_pressure_dp((float)v, s->fd[CKP_P0], s->fd[CKP_PGAIN], s->fd[CKP_V0]);
            }
            iterate_cpu(s, iters, k == 0);
            strain_limit_cpu(s, cloth_strain_passes(s));
            CkGlobals eg = { s->x, s->xt, s->y, s->tgt, s->smg, s->fd, s->ix };
            for (int i = 0; i < n; i++) {
                vec3 xi = v4_xyz(s->x[i]), x0 = v4_xyz(s->xt[i]);
                vec3 v = v3_scale(v3_sub(xi, x0), 1.0f / h);
                float vl = v3_len(v);
                if (vl > 200.0f) v = v3_scale(v, 200.0f / vl);
                if (s->fd[CKP_CGRID] > 0.0f && !(s->vflag[i] & CVF_FIXED))
                    v = ck_contact_velocity(&eg, i, xi, v, v3_add(s->vel[i], v3_scale(s->a_ext[i], h)), h, s->fd[CKP_CDAMP]);
                if (!(s->vflag[i] & CVF_FIXED)) s->a_prev[i] = v3_scale(v3_sub(v, s->vel[i]), 1.0f / h);
                s->vel[i] = v;
            }
        }
        s->gpu_state_valid = false;
    }
    for (int i = 0; i < n; i++) s->pos[i] = v4_xyz(s->x[i]);
    s->first_frame = false;
    if (st) {
        st->ms_solve = (tl_time_seconds() - ts) * 1000.0;
        st->ms_total = (tl_time_seconds() - t0) * 1000.0;
        st->gpu = gpu_done;
        st->ms_gpu = gpu_done ? s->last_gpu_ms : 0.0;
        st->contacts = s->contact_count;
        st->self_contacts = gpu_done ? 0 : s->self_count; // (the GPU keeps its own: not read back)
    }
    return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// Tests
// ---------------------------------------------------------------------------------------------------------------------

double g_cloth_energy_parts[3];
double cloth_sim_elastic_energy(const ClothSim* s);
double cloth_sim_elastic_energy(const ClothSim* s) {
    double e = 0.0;
    g_cloth_energy_parts[0] = g_cloth_energy_parts[1] = g_cloth_energy_parts[2] = 0.0;
    const float* fd = s->fd;
    int to = (int)fd[CKP_TRI];
    for (int t = 0; t < s->tri_count; t++) {
        const float* r = fd + to + t * CKT_SIZE;
        vec3 x0 = s->pos[f_as_i(r[0])], x1 = s->pos[f_as_i(r[1])], x2 = s->pos[f_as_i(r[2])];
        vec3 e1 = v3_sub(x1, x0), e2 = v3_sub(x2, x0);
        vec3 fu = v3_add(v3_scale(e1, r[4]), v3_scale(e2, r[6]));
        vec3 fv = v3_add(v3_scale(e1, r[5]), v3_scale(e2, r[7]));
        float euu = 0.5f * (v3_dot(fu, fu) - 1.0f), evv = 0.5f * (v3_dot(fv, fv) - 1.0f), euv = 0.5f * v3_dot(fu, fv);
        float yu = euu >= 0.0f ? r[8] : r[9], yv = evv >= 0.0f ? r[10] : r[11];
        e += r[3] * (0.5 * yu * euu * euu + 0.5 * yv * evv * evv + 2.0 * r[12] * euv * euv);
        g_cloth_energy_parts[0] += r[3] * (0.5 * yu * euu * euu + 0.5 * yv * evv * evv + 2.0 * r[12] * euv * euv);
    }
    int ho = (int)fd[CKP_HINGE];
    for (int k = 0; k < s->hinge_count; k++) {
        const float* r = fd + ho + k * CKH_SIZE;
        CkHinge g = ck_hinge_angle(s->pos[f_as_i(r[0])], s->pos[f_as_i(r[1])], s->pos[f_as_i(r[2])], s->pos[f_as_i(r[3])]);
        if (!g.ok) continue;
        float d = g.theta - r[4];
        if (d > K_PI) d -= K_2PI;
        if (d < -K_PI) d += K_2PI;
        e += 0.5 * r[5] * d * d;
        g_cloth_energy_parts[1] += 0.5 * r[5] * d * d;
    }
    int so = (int)fd[CKP_SPRING];
    for (int k = 0; k < s->spring_count; k++) {
        const float* r = fd + so + k * CKS_SIZE;
        if (f_as_i(r[6]) >= 0) {
            CkLineBend b = ck_line_bend_parts(s->pos[f_as_i(r[0])], s->pos[f_as_i(r[6])], s->pos[f_as_i(r[1])], r[7], r[8]);
            e += 0.5 * r[3] * (b.dp * b.dp + b.dt * b.dt);
            continue;
        }
        float l = v3_len(v3_sub(s->pos[f_as_i(r[0])], s->pos[f_as_i(r[1])]));
        e += 0.5 * r[3] * (l - r[2]) * (l - r[2]);
    }
    return e;
}

float cloth_sim_min_self_distance(const ClothSim* s, float radius) {
    float best = radius;
    for (int v = 0; v < s->n; v++)
        for (int t = 0; t < s->tri_count; t++) {
            if (tri_has(s, t, (uint32_t)v)) continue;
            const uint32_t* tr = s->tri[t];
            vec3 bc = ck_closest_tri(s->pos[v], s->pos[tr[0]], s->pos[tr[1]], s->pos[tr[2]]);
            vec3 q = v3_add(v3_add(v3_scale(s->pos[tr[0]], bc.x), v3_scale(s->pos[tr[1]], bc.y)), v3_scale(s->pos[tr[2]], bc.z));
            float dn = v3_len(v3_sub(s->pos[v], q));
            vec3 bcr = ck_closest_tri(s->rest[v], s->rest[tr[0]], s->rest[tr[1]], s->rest[tr[2]]);
            vec3 qr = v3_add(v3_add(v3_scale(s->rest[tr[0]], bcr.x), v3_scale(s->rest[tr[1]], bcr.y)), v3_scale(s->rest[tr[2]], bcr.z));
            if (v3_len(v3_sub(s->rest[v], qr)) < 2.0f * radius) continue; // neighbors at rest
            if (dn < best) best = dn;
        }
    return best;
}

float cloth_hinge_angle_grad(vec3 xa, vec3 xb, vec3 p, vec3 q, vec3 grad[4]) {
    CkHinge g = ck_hinge_angle(xa, xb, p, q);
    grad[0] = g.g0;
    grad[1] = g.g1;
    grad[2] = g.g2;
    grad[3] = g.g3;
    return g.ok ? g.theta : 1e30f;
}

int cloth_sim_auto_substeps(const ClothSim* s, float dt, int min_substeps) {
    int sub = min_substeps < 1 ? 1 : min_substeps;
    if (!s || !(s->stiff_per_mass > 0.0f)) return sub;
    static float target = -1.0f;
    if (target < 0.0f) target = getenv("TLENDER_CLOTH_RTARGET") ? (float)atof(getenv("TLENDER_CLOTH_RTARGET")) : 4000.0f;
    int need = (int)ceilf(dt * sqrtf(s->stiff_per_mass / target));
    if (need > 64) need = 64;
    return need > sub ? need : sub;
}

// Debug (TLENDER_CLOTH_DBGV=vertex): the vertex's collider slots (distance, radius, stiffness, normal force) and the
// elastic force on it, after a frame
void cloth_sim_debug_vertex(const ClothSim* s, int v);
void cloth_sim_debug_vertex(const ClothSim* s, int v) {
    if (v < 0 || v >= s->n) return;
    CkGlobals g = { s->x, s->xt, s->y, s->tgt, s->smg, s->fd, s->ix };
    vec3 x = v4_xyz(s->x[v]);
    int co = (int)s->fd[CKP_CONTACT] + v * CKC_SLOTS * CKC_SIZE;
    for (int k = 0; k < CKC_SLOTS; k++) {
        const float* r = s->fd + co + k * CKC_SIZE;
        int t = f_as_i(r[0]);
        if (t < 0) break;
        int l = (int)s->fd[CKP_COLL] + t * CKL_SIZE;
        CkCollGeo cg = ck_coll_geo(&g, l, r[1], x, s->fd[CKP_T1]);
        printf("        slot %d: tri %d d %.4f rad %.4f k %.3g lambda %.3g mu %.2f dir (%.2f %.2f %.2f) cp (%.3f %.3f %.3f)\n", k, t, cg.d, r[2],
               r[4], r[4] * fmaxf(r[2] - cg.d, 0.0f), r[3], cg.dir.x, cg.dir.y, cg.dir.z, cg.cp.x, cg.cp.y, cg.cp.z);
    }
    vec3 fe = v3(0, 0, 0);
    int vt = (int)s->fd[CKP_VT], n = s->n;
    for (uint32_t q = s->ix[vt + v]; q < s->ix[vt + v + 1]; q++) {
        uint32_t it = s->ix[vt + n + 1 + q];
        CkFH e = ck_tri(&g, (int)(it >> 2), (int)(it & 3u));
        fe = v3_add(fe, e.f);
    }
    printf("        força elástica %.3g N, peso %.3g N\n", v3_len(fe), 9.81f * s->mass[v]);
}

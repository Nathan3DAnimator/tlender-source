#include "render.h"
#include "shgroup.h"
#include "shots.h"
#include "takes.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "crowd.h"
#include "image.h"
#include "material.h"
#include "imagelib.h"
#include "i18n.h"
#include "platform.h"
#include "tasks.h"
#include "render_tables.h"
#include "svm_compile.h"
#include "modifier_eval.h"
#include "granular.h"
#include "hair_render.h"
#include "smoke_sim.h"
#include "grass_render.h"
#include "liquid.h"
#include "particles.h"
#include "render_attr.h"
#include "surface_layers.h"
#include "mesh_attr.h"
#include "render_light.h"
#include "render_lighttree.h"
#include "render_fog.h"
#include "render_volume.h"
#include "render_motion.h"
#include "sky.h"
#include "rain.h"
#include "kernel/kernel_rain_types.h"

// Object-render particles become world-space triangles: at most this many (the rest of the instances is left out).
#define RENDER_MAX_INSTANCED_TRIS 16000000ull

#define TILE 32

bool render_force_svm = false;

// Geometry for intersection, in BVH leaf order; attributes are looked up through prim.
typedef struct RTri {
    vec3 v0, e1, e2;
    int prim; // index in RenderScene's triangle arrays
} RTri;

// A sphere for intersection (particles), in its BVH's leaf order.
typedef struct RSphere { // (S35: vel, m/s: the center at the path's time is c + vel * mb_vel_seconds)
    vec3 c;
    float r;
    int prim; // its primitive (after the triangles)
    vec3 vel;
} RSphere;

// 32 bytes. Siblings are stored next to each other, so a pair shares one 64-byte cache line.
typedef struct BvhNode {
    vec3 bmin;
    int left_first; // inner node: left child (the right one follows it); leaf: first triangle
    vec3 bmax;
    int count;      // triangles in the leaf, 0 for an inner node
} BvhNode;

#include "kernel/kernel_types.h"

// What the shared kernel reads (kernel/kernel_globals.h).
struct KernelGlobals {
    const float* f;     // kfloats
    const float* verts; // 9 per triangle
    const float* attr;  // RENDER_TRI_ATTR per triangle
    const uint32_t* tex; // image texels
    const RTri* tris;
    const BvhNode* nodes;
    int nnodes;
    const RSphere* spheres; // particles: a BVH of their own, traced after the triangles
    const BvhNode* snodes;
    int nsnodes;
    const int32_t* cache;        // Render X: the finished irradiance cache (RX_CACHE_STRIDE uints per entry), or NULL
    volatile int32_t* cache_build; // and the table being built (kernel_globals.h)
    // Motion blur (kernel_motion.h): the moving triangles' BVH of each time segment, and the path's time (each thread
    // works on its own copy of this struct)
    const struct MbBvh* mb;
    int mb_segments;
    const struct ObjBvh* mb_objs; // and the rigid motion objects' (their triangles in their space; by motion object)
    float time;
    unsigned node_groups; // the node groups of the scene's programs (KERNEL_NODE_GROUPS: the other cases stop the program)
};

struct RenderJob {
    int w, h, samples;
    KernelGlobals kg;
    RenderScene rs; // owns kfloats and the triangle arrays

    RTri* tris;      // in BVH leaf order
    uint32_t ntris;  // scene triangles (the leaf order may repeat a split triangle)
    BvhNode* nodes;  // 64-byte aligned inside nodes_mem
    void* nodes_mem;
    int nnodes;
    RSphere* spheres; // in their BVH's leaf order
    struct MbBvh* mb; // motion blur: the moving triangles' BVH of each time segment (rs.mb_segments)
    struct ObjBvh* mb_objs; // and each rigid motion object's (rs.mb_nobj)
    BvhNode* snodes;
    int nsnodes;

    float* accum; // linear RGB sums, w * h * 3
    float* aux;   // first-hit albedo, normal and motion sums, w * h * AUX_FLOATS (denoiser guides, Vector pass)
    int tiles_x, tiles_y, ntiles;
    volatile int32_t* tile_count;
    volatile int32_t* tile_lock;
    volatile int32_t next_item, completed_items, cancel, active_workers, finished;
    // Render X. Work items 0 .. cache_items - 1 are the cache prepass (cache_passes iterations over the tiles), then
    // come the samples. Adaptive sampling: even (sums of the even passes, w * h * 3), tile_even (even passes in each
    // tile) and conv (pixel converged: its passes repeat its mean, which keeps one count per tile).
    int32_t* cache; // finished cache, then the table being built (RX_CACHE_BYTES each)
    int cache_items;
    volatile int32_t cache_done, cache_published; // prepass items done, iterations published
    bool adaptive;
    int min_samples;
    float threshold;
    float* even;
    int32_t* tile_even;
    volatile int32_t* conv;
    // Light channels (light groups, the light mixer): their sums after the image, nlg x w x h x 3 (KD_LG_COUNT)
    int nlg;
    float* lg;
    LightAovMap aov; // what the channels hold (render_light.c)
    int nthreads;
    TlThread** threads;
    double t_start, t_end;
};


// ---------------------------------------------------------------------------
// BVH: binned SAH over triangle references. Triangles much larger than the typical one
// (a ground plane under small objects) are first cut into pieces with tight bounds, so
// they do not inflate the boxes around them; each piece references the same triangle.
// ---------------------------------------------------------------------------

#define BVH_BINS 16
#define BVH_MAX_LEAF 8
#define BVH_MAX_DEPTH 60     // the traversal stack holds 64 entries
#define BVH_COST_TRAV 1.0f   // cost of visiting a node, relative to one triangle test
#define BVH_SPLIT_FACTOR 16.0f // presplit triangles larger than this times the median size

static inline float minf(float a, float b) { return a < b ? a : b; }
static inline float maxf(float a, float b) { return a > b ? a : b; }
static inline vec3 vmin(vec3 a, vec3 b) { return v3(minf(a.x, b.x), minf(a.y, b.y), minf(a.z, b.z)); }
static inline vec3 vmax(vec3 a, vec3 b) { return v3(maxf(a.x, b.x), maxf(a.y, b.y), maxf(a.z, b.z)); }
static inline float half_area(vec3 lo, vec3 hi) {
    vec3 e = v3_sub(hi, lo);
    return e.x * e.y + e.y * e.z + e.z * e.x;
}
static inline int longest_axis(vec3 e) { return e.x > e.y ? (e.x > e.z ? 0 : 2) : (e.y > e.z ? 1 : 2); }

typedef struct BuildCtx {
    BvhNode* nodes;
    int nnodes;
    uint32_t* idx;        // reference ids, partitioned in place
    uint32_t* rtri;       // triangle of each reference
    vec3 *rlo, *rhi, *rc; // bounds and centroid of each reference
    uint32_t nrefs, cap;
    int budget;           // references the presplit may still add
} BuildCtx;

static void add_ref(BuildCtx* b, uint32_t tri, vec3 lo, vec3 hi) {
    if (b->nrefs == b->cap) {
        b->cap *= 2;
        b->rtri = realloc(b->rtri, sizeof *b->rtri * b->cap);
        b->rlo = realloc(b->rlo, sizeof *b->rlo * b->cap);
        b->rhi = realloc(b->rhi, sizeof *b->rhi * b->cap);
        b->rc = realloc(b->rc, sizeof *b->rc * b->cap);
    }
    uint32_t r = b->nrefs++;
    b->rtri[r] = tri;
    b->rlo[r] = lo;
    b->rhi[r] = hi;
    b->rc[r] = v3_scale(v3_add(lo, hi), 0.5f);
}

typedef struct Poly {
    vec3 v[16];
    int n;
} Poly;

// Cuts a convex polygon by the plane axis = pos into its lower and upper parts.
static void poly_split(const Poly* p, int axis, float pos, Poly* lower, Poly* upper) {
    lower->n = upper->n = 0;
    for (int i = 0; i < p->n; i++) {
        vec3 a = p->v[i], c = p->v[(i + 1) % p->n];
        float da = v3_get(a, axis) - pos, dc = v3_get(c, axis) - pos;
        if (da <= 0.0f && lower->n < 16) lower->v[lower->n++] = a;
        if (da >= 0.0f && upper->n < 16) upper->v[upper->n++] = a;
        if ((da < 0.0f && dc > 0.0f) || (da > 0.0f && dc < 0.0f)) {
            vec3 m = v3_add(a, v3_scale(v3_sub(c, a), da / (da - dc)));
            v3_set(&m, axis, pos);
            if (lower->n < 16) lower->v[lower->n++] = m;
            if (upper->n < 16) upper->v[upper->n++] = m;
        }
    }
}

// Halves the piece p (bounds lo..hi) of triangle tri until it is no longer than limit.
static void presplit(BuildCtx* b, uint32_t tri, const Poly* p, vec3 lo, vec3 hi, vec3 tlo, vec3 thi, float limit) {
    vec3 e = v3_sub(hi, lo);
    int axis = longest_axis(e);
    if (v3_get(e, axis) > limit && b->budget > 0) {
        Poly part[2];
        poly_split(p, axis, v3_get(lo, axis) + 0.5f * v3_get(e, axis), &part[0], &part[1]);
        if (part[0].n >= 3 || part[1].n >= 3) {
            b->budget--;
            for (int s = 0; s < 2; s++) {
                if (part[s].n < 3) continue;
                vec3 plo = part[s].v[0], phi = plo;
                for (int i = 1; i < part[s].n; i++) {
                    plo = vmin(plo, part[s].v[i]);
                    phi = vmax(phi, part[s].v[i]);
                }
                presplit(b, tri, &part[s], plo, phi, tlo, thi, limit);
            }
            return;
        }
    }
    // Small margin against rounding in the clipping, kept inside the triangle's own box.
    vec3 pad = v3_scale(v3_sub(thi, tlo), 1e-5f);
    add_ref(b, tri, vmax(v3_sub(lo, pad), tlo), vmin(v3_add(hi, pad), thi));
}

static int cmp_float(const void* a, const void* b) {
    float x = *(const float*)a, y = *(const float*)b;
    return (x > y) - (x < y);
}

typedef struct Bin {
    vec3 lo, hi;
    int n;
} Bin;

static inline int bin_of(float c, float cmin, float scale) {
    int k = (int)((c - cmin) * scale);
    return k < 0 ? 0 : (k > BVH_BINS - 1 ? BVH_BINS - 1 : k);
}

static void bvh_build(BuildCtx* b, int ni, int first, int count, int depth) {
    vec3 lo = v3(1e30f, 1e30f, 1e30f), hi = v3(-1e30f, -1e30f, -1e30f);
    vec3 clo = lo, chi = hi;
    for (int i = first; i < first + count; i++) {
        uint32_t r = b->idx[i];
        lo = vmin(lo, b->rlo[r]);
        hi = vmax(hi, b->rhi[r]);
        clo = vmin(clo, b->rc[r]);
        chi = vmax(chi, b->rc[r]);
    }
    BvhNode* node = &b->nodes[ni];
    node->bmin = lo;
    node->bmax = hi;
    node->left_first = first;
    node->count = count;
    if (count == 1 || depth >= BVH_MAX_DEPTH) return;

    // SAH cost (without the constant factors) of the best bin boundary on each axis.
    float best = 1e30f, best_cmin = 0.0f, best_scale = 0.0f;
    int best_axis = -1, best_split = 0;
    for (int axis = 0; axis < 3; axis++) {
        float cmin = v3_get(clo, axis), ext = v3_get(chi, axis) - cmin;
        if (!(ext > 1e-9f)) continue;
        float scale = (float)BVH_BINS / ext;
        Bin bins[BVH_BINS];
        for (int k = 0; k < BVH_BINS; k++) {
            bins[k].lo = v3(1e30f, 1e30f, 1e30f);
            bins[k].hi = v3(-1e30f, -1e30f, -1e30f);
            bins[k].n = 0;
        }
        for (int i = first; i < first + count; i++) {
            uint32_t r = b->idx[i];
            Bin* bn = &bins[bin_of(v3_get(b->rc[r], axis), cmin, scale)];
            bn->n++;
            bn->lo = vmin(bn->lo, b->rlo[r]);
            bn->hi = vmax(bn->hi, b->rhi[r]);
        }
        float right_cost[BVH_BINS];
        vec3 rlo = v3(1e30f, 1e30f, 1e30f), rhi = v3(-1e30f, -1e30f, -1e30f);
        int rn = 0;
        for (int s = BVH_BINS - 1; s > 0; s--) {
            rn += bins[s].n;
            rlo = vmin(rlo, bins[s].lo);
            rhi = vmax(rhi, bins[s].hi);
            right_cost[s] = rn ? (float)rn * half_area(rlo, rhi) : 0.0f;
        }
        vec3 llo = v3(1e30f, 1e30f, 1e30f), lhi = v3(-1e30f, -1e30f, -1e30f);
        int ln = 0;
        for (int s = 1; s < BVH_BINS; s++) {
            ln += bins[s - 1].n;
            llo = vmin(llo, bins[s - 1].lo);
            lhi = vmax(lhi, bins[s - 1].hi);
            if (ln == 0 || ln == count) continue;
            float cost = (float)ln * half_area(llo, lhi) + right_cost[s];
            if (cost < best) {
                best = cost;
                best_axis = axis;
                best_split = s;
                best_cmin = cmin;
                best_scale = scale;
            }
        }
    }

    int mid;
    if (best_axis < 0) {
        if (count <= BVH_MAX_LEAF) return;
        mid = first + count / 2; // every centroid coincides: halve the range
    } else {
        float split_cost = BVH_COST_TRAV + best / maxf(half_area(lo, hi), 1e-30f);
        if (split_cost >= (float)count && count <= BVH_MAX_LEAF) return;
        int i = first, j = first + count - 1;
        while (i <= j) {
            if (bin_of(v3_get(b->rc[b->idx[i]], best_axis), best_cmin, best_scale) < best_split) {
                i++;
            } else {
                uint32_t t = b->idx[i];
                b->idx[i] = b->idx[j];
                b->idx[j--] = t;
            }
        }
        mid = i;
        if (mid == first || mid == first + count) mid = first + count / 2;
    }
    int l = b->nnodes;
    b->nnodes += 2;
    node->left_first = l;
    node->count = 0;
    bvh_build(b, l, first, mid - first, depth + 1);
    bvh_build(b, l + 1, mid, first + count - mid, depth + 1);
}

// The spheres' BVH (particles): the same binned SAH over their boxes.
static void sphere_bvh_create(RenderJob* job) {
    const RenderScene* rs = &job->rs;
    uint32_t n = rs->nspheres;
    job->nsnodes = 0;
    if (n == 0) return;
    BuildCtx b;
    memset(&b, 0, sizeof b);
    b.cap = n;
    b.rtri = malloc(sizeof *b.rtri * n);
    b.rlo = malloc(sizeof *b.rlo * n);
    b.rhi = malloc(sizeof *b.rhi * n);
    b.rc = malloc(sizeof *b.rc * n);
    b.idx = malloc(sizeof *b.idx * n);
    job->snodes = malloc(sizeof *job->snodes * (2 * (size_t)n + 2));
    job->spheres = malloc(sizeof *job->spheres * n);
    if (!b.rtri || !b.rlo || !b.rhi || !b.rc || !b.idx || !job->snodes || !job->spheres) {
        free(job->snodes);
        free(job->spheres);
        job->snodes = NULL;
        job->spheres = NULL;
    } else {
        for (uint32_t i = 0; i < n; i++) {
            const float* p = rs->verts + ((size_t)rs->ntris + i) * 9;
            vec3 c = v3(p[0], p[1], p[2]), r = v3(p[3], p[3], p[3]);
            // S35: a moving sphere's box holds it over the whole shutter (the ends of its straight path)
            vec3 c0 = v3_madd(c, v3(p[4], p[5], p[6]), rs->mb_vel_base), c1 = v3_madd(c0, v3(p[4], p[5], p[6]), rs->mb_vel_span);
            add_ref(&b, i, v3_sub(vmin(c0, c1), r), v3_add(vmax(c0, c1), r));
            b.idx[i] = i;
        }
        b.nodes = job->snodes;
        b.nnodes = 2;
        bvh_build(&b, 0, 0, (int)n, 0);
        job->nsnodes = b.nnodes;
        for (uint32_t i = 0; i < n; i++) {
            uint32_t k = b.rtri[b.idx[i]];
            const float* p = rs->verts + ((size_t)rs->ntris + k) * 9;
            job->spheres[i].c = v3(p[0], p[1], p[2]);
            job->spheres[i].r = p[3];
            job->spheres[i].vel = v3(p[4], p[5], p[6]);
            job->spheres[i].prim = (int)(rs->ntris + k);
        }
    }
    free(b.rtri);
    free(b.rlo);
    free(b.rhi);
    free(b.rc);
    free(b.idx);
}


// Moving triangles (motion blur, kernel_motion.h): one BVH per time segment, built by the same binned SAH over the boxes of
// its items across the segment; each node also keeps its bounds at the segment's start and end, and a ray at time a of the
// segment tests their interpolation (Embree's linear bounds). The items are the triangles of deforming objects
// (RenderScene.mb_bounds) and the rigid objects (mb_obj_bounds): a rigid object's leaf takes the ray into the object's
// space at its time and traces the object's own BVH there (ObjBvh), as Cycles' object motion.
typedef struct MbBounds {
    vec3 lo0, hi0, lo1, hi1;
} MbBounds;

typedef struct MbBvh {
    BvhNode* nodes; // topology (the union boxes)
    MbBounds* lb;   // linear bounds of each node
    int nnodes;
    int* prims;     // leaf order: each item, a triangle (>= 0) or a rigid object mo (-(mo + 1))
} MbBvh;

// A rigid motion object's triangles in its space (KMT_POS), in a static BVH.
typedef struct ObjBvh {
    BvhNode* nodes;
    RTri* tris;
    int nnodes;
} ObjBvh;

static bool mb_finite(const float* q) { return q[0] == q[0]; }

static void motion_bvh_create(MbBvh* out, const RenderScene* rs, int seg) {
    memset(out, 0, sizeof *out);
    uint32_t nt = rs->mb_count, no = (uint32_t)rs->mb_nobj;
    const float* bt = rs->mb_bounds + (size_t)seg * nt * 12;
    const float* bo = rs->mb_obj_bounds ? rs->mb_obj_bounds + (size_t)seg * no * 12 : NULL;
    uint32_t n = 0;
    for (uint32_t i = 0; i < nt; i++) n += mb_finite(bt + (size_t)i * 12);
    for (uint32_t i = 0; bo && i < no; i++) n += mb_finite(bo + (size_t)i * 12);
    if (n == 0) return;
    BuildCtx b;
    memset(&b, 0, sizeof b);
    b.cap = n;
    b.rtri = malloc(sizeof *b.rtri * n);
    b.rlo = malloc(sizeof *b.rlo * n);
    b.rhi = malloc(sizeof *b.rhi * n);
    b.rc = malloc(sizeof *b.rc * n);
    b.idx = malloc(sizeof *b.idx * n);
    int* item = malloc(sizeof *item * n);              // the item of each ref
    const float** ib = malloc(sizeof *ib * n);         // and its bounds
    out->nodes = malloc(sizeof *out->nodes * (2 * (size_t)n + 2));
    out->lb = malloc(sizeof *out->lb * (2 * (size_t)n + 2));
    out->prims = malloc(sizeof *out->prims * n);
    if (b.rtri && b.rlo && b.rhi && b.rc && b.idx && item && ib && out->nodes && out->lb && out->prims) {
        uint32_t k = 0;
        for (uint32_t i = 0; i < nt + (bo ? no : 0); i++) {
            const float* q = i < nt ? bt + (size_t)i * 12 : bo + (size_t)(i - nt) * 12;
            if (!mb_finite(q)) continue;
            item[k] = i < nt ? (int)(rs->mb_first + i) : -(int)(i - nt) - 1;
            ib[k] = q;
            add_ref(&b, k, v3(minf(q[0], q[6]), minf(q[1], q[7]), minf(q[2], q[8])),
                    v3(maxf(q[3], q[9]), maxf(q[4], q[10]), maxf(q[5], q[11])));
            b.idx[k] = k;
            k++;
        }
        b.nodes = out->nodes;
        b.nnodes = 2;
        bvh_build(&b, 0, 0, (int)n, 0);
        out->nnodes = b.nnodes;
        for (uint32_t i = 0; i < n; i++) out->prims[i] = item[b.rtri[b.idx[i]]];
        // Children come after their parent: from the last node back, every node's children are done.
        for (int ni = out->nnodes - 1; ni >= 0; ni--) {
            if (ni == 1) continue; // the unused slot after the root
            const BvhNode* nd = &out->nodes[ni];
            MbBounds m = { v3(1e30f, 1e30f, 1e30f), v3(-1e30f, -1e30f, -1e30f), v3(1e30f, 1e30f, 1e30f), v3(-1e30f, -1e30f, -1e30f) };
            if (nd->count > 0) {
                for (int e = nd->left_first; e < nd->left_first + nd->count; e++) {
                    const float* q = ib[b.rtri[b.idx[e]]];
                    m.lo0 = vmin(m.lo0, v3(q[0], q[1], q[2]));
                    m.hi0 = vmax(m.hi0, v3(q[3], q[4], q[5]));
                    m.lo1 = vmin(m.lo1, v3(q[6], q[7], q[8]));
                    m.hi1 = vmax(m.hi1, v3(q[9], q[10], q[11]));
                }
            } else {
                for (int c = 0; c < 2; c++) {
                    const MbBounds* cb = &out->lb[nd->left_first + c];
                    m.lo0 = vmin(m.lo0, cb->lo0);
                    m.hi0 = vmax(m.hi0, cb->hi0);
                    m.lo1 = vmin(m.lo1, cb->lo1);
                    m.hi1 = vmax(m.hi1, cb->hi1);
                }
            }
            out->lb[ni] = m;
        }
    } else {
        free(out->nodes);
        free(out->lb);
        free(out->prims);
        memset(out, 0, sizeof *out);
    }
    free(item);
    free(ib);
    free(b.rtri);
    free(b.rlo);
    free(b.rhi);
    free(b.rc);
    free(b.idx);
}

static void motion_bvh_free(MbBvh* m) {
    free(m->nodes);
    free(m->lb);
    free(m->prims);
    memset(m, 0, sizeof *m);
}

// Rigid motion object mo's BVH: its triangles as recorded (KMT_POS, the object's space).
static void object_bvh_create(ObjBvh* out, const RenderScene* rs, int mo) {
    memset(out, 0, sizeof *out);
    const float* kf = rs->kfloats + KD_OFFSET;
    int K, obj_off, tri_off, stride, first_prim;
    memcpy(&K, &kf[KD_MB_STEPS], sizeof K);
    memcpy(&obj_off, &kf[KD_MB_OBJ_OFFSET], sizeof obj_off);
    memcpy(&tri_off, &kf[KD_MB_TRI_OFFSET], sizeof tri_off);
    memcpy(&stride, &kf[KD_MB_TRI_STRIDE], sizeof stride);
    memcpy(&first_prim, &kf[KD_MB_FIRST], sizeof first_prim);
    const float* rec = rs->kfloats + obj_off + (size_t)mo * K * KMO_SIZE;
    int first, n;
    memcpy(&first, &rec[KMO_FIRST], sizeof first);
    memcpy(&n, &rec[KMO_COUNT], sizeof n);
    if (n <= 0) return;
    BuildCtx b;
    memset(&b, 0, sizeof b);
    b.cap = (uint32_t)n;
    b.rtri = malloc(sizeof *b.rtri * n);
    b.rlo = malloc(sizeof *b.rlo * n);
    b.rhi = malloc(sizeof *b.rhi * n);
    b.rc = malloc(sizeof *b.rc * n);
    b.idx = malloc(sizeof *b.idx * n);
    out->nodes = malloc(sizeof *out->nodes * (2 * (size_t)n + 2));
    out->tris = malloc(sizeof *out->tris * n);
    vec3* p = malloc(sizeof *p * 3 * (size_t)n);
    if (b.rtri && b.rlo && b.rhi && b.rc && b.idx && out->nodes && out->tris && p) {
        for (int i = 0; i < n; i++) {
            const float* r = rs->kfloats + tri_off + (size_t)(first + i - first_prim) * stride + KMT_POS;
            for (int c = 0; c < 3; c++) p[i * 3 + c] = v3(r[c * 3], r[c * 3 + 1], r[c * 3 + 2]);
            add_ref(&b, (uint32_t)i, vmin(p[i * 3], vmin(p[i * 3 + 1], p[i * 3 + 2])),
                    vmax(p[i * 3], vmax(p[i * 3 + 1], p[i * 3 + 2])));
            b.idx[i] = (uint32_t)i;
        }
        b.nodes = out->nodes;
        b.nnodes = 2;
        bvh_build(&b, 0, 0, n, 0);
        out->nnodes = b.nnodes;
        for (int i = 0; i < n; i++) {
            uint32_t t = b.rtri[b.idx[i]];
            out->tris[i].v0 = p[t * 3];
            out->tris[i].e1 = v3_sub(p[t * 3 + 1], p[t * 3]);
            out->tris[i].e2 = v3_sub(p[t * 3 + 2], p[t * 3]);
            out->tris[i].prim = first + (int)t;
        }
    } else {
        free(out->nodes);
        free(out->tris);
        memset(out, 0, sizeof *out);
    }
    free(p);
    free(b.rtri);
    free(b.rlo);
    free(b.rhi);
    free(b.rc);
    free(b.idx);
}

static void object_bvh_free(ObjBvh* o) {
    free(o->nodes);
    free(o->tris);
    memset(o, 0, sizeof *o);
}

static void bvh_create(RenderJob* job) {
    uint32_t n = job->ntris;
    job->nnodes = 0;
    if (n == 0) return;
    BuildCtx b;
    memset(&b, 0, sizeof b);
    b.cap = n + n / 8 + 64;
    b.rtri = malloc(sizeof *b.rtri * b.cap);
    b.rlo = malloc(sizeof *b.rlo * b.cap);
    b.rhi = malloc(sizeof *b.rhi * b.cap);
    b.rc = malloc(sizeof *b.rc * b.cap);
    b.budget = (int)(n / 2 + 4096);

    // Median triangle size (longest box side) from an evenly spaced sample.
    enum { SAMPLE = 4096 };
    float* sizes = malloc(sizeof *sizes * SAMPLE);
    uint32_t ns = n < SAMPLE ? n : SAMPLE;
    for (uint32_t s = 0; s < ns; s++) {
        const RTri* t = &job->tris[(uint64_t)s * n / ns];
        vec3 p1 = v3_add(t->v0, t->e1), p2 = v3_add(t->v0, t->e2);
        vec3 e = v3_sub(vmax(t->v0, vmax(p1, p2)), vmin(t->v0, vmin(p1, p2)));
        sizes[s] = maxf(e.x, maxf(e.y, e.z));
    }
    qsort(sizes, ns, sizeof *sizes, cmp_float);
    float limit = BVH_SPLIT_FACTOR * sizes[ns / 2];
    free(sizes);

    for (uint32_t i = 0; i < n; i++) {
        const RTri* t = &job->tris[i];
        Poly p;
        p.n = 3;
        p.v[0] = t->v0;
        p.v[1] = v3_add(t->v0, t->e1);
        p.v[2] = v3_add(t->v0, t->e2);
        vec3 lo = vmin(p.v[0], vmin(p.v[1], p.v[2])), hi = vmax(p.v[0], vmax(p.v[1], p.v[2]));
        vec3 e = v3_sub(hi, lo);
        if (maxf(e.x, maxf(e.y, e.z)) > limit) presplit(&b, i, &p, lo, hi, lo, hi, limit);
        else add_ref(&b, i, lo, hi);
    }

    uint32_t nr = b.nrefs;
    b.idx = malloc(sizeof *b.idx * nr);
    for (uint32_t i = 0; i < nr; i++) b.idx[i] = i;
    // The root sits alone at 0 and sibling pairs start at 2, keeping each pair in one cache line.
    size_t cap_nodes = 2 * (size_t)nr + 2;
    job->nodes_mem = malloc(sizeof *job->nodes * cap_nodes + 64);
    job->nodes = (BvhNode*)(((uintptr_t)job->nodes_mem + 63) & ~(uintptr_t)63);
    b.nodes = job->nodes;
    b.nnodes = 2;
    bvh_build(&b, 0, 0, (int)nr, 0);
    job->nnodes = b.nnodes;

    // Triangles in leaf order, so each leaf references a contiguous range.
    RTri* sorted = malloc(sizeof *sorted * nr);
    for (uint32_t i = 0; i < nr; i++) sorted[i] = job->tris[b.rtri[b.idx[i]]];
    free(job->tris);
    job->tris = sorted;
    free(b.idx);
    free(b.rtri);
    free(b.rlo);
    free(b.rhi);
    free(b.rc);
}


// Distance at which the ray enters the box, or 1e30 when it misses it within (0, tmax).
static inline float box_enter(const BvhNode* n, vec3 o, vec3 inv, float tmax) {
    float tx1 = (n->bmin.x - o.x) * inv.x, tx2 = (n->bmax.x - o.x) * inv.x;
    float ty1 = (n->bmin.y - o.y) * inv.y, ty2 = (n->bmax.y - o.y) * inv.y;
    float tz1 = (n->bmin.z - o.z) * inv.z, tz2 = (n->bmax.z - o.z) * inv.z;
    float tnear = maxf(maxf(minf(tx1, tx2), minf(ty1, ty2)), maxf(minf(tz1, tz2), 0.0f));
    float tfar = minf(minf(maxf(tx1, tx2), maxf(ty1, ty2)), minf(maxf(tz1, tz2), tmax));
    return tnear <= tfar ? tnear : 1e30f;
}

static bool tri_hit(const RTri* t, vec3 o, vec3 d, float tmax, float* out_t, float* out_u, float* out_v) {
    vec3 p = v3_cross(d, t->e2);
    float det = v3_dot(t->e1, p);
    if (fabsf(det) < 1e-12f) return false;
    float inv = 1.0f / det;
    vec3 s = v3_sub(o, t->v0);
    float u = v3_dot(s, p) * inv;
    if (u < 0.0f || u > 1.0f) return false;
    vec3 q = v3_cross(s, t->e1);
    float v = v3_dot(d, q) * inv;
    if (v < 0.0f || u + v > 1.0f) return false;
    float tt = v3_dot(t->e2, q) * inv;
    if (tt <= 0.0f || tt >= tmax) return false;
    *out_t = tt;
    *out_u = u;
    *out_v = v;
    return true;
}

static inline float safe_inv(float x) { return 1.0f / (fabsf(x) > 1e-20f ? x : copysignf(1e-20f, x)); }

// Closest hit (any_hit=false) or shadow test (any_hit=true) below tmax. Front to back: the
// nearer child is visited first and the other waits on the stack with its entry distance.
// A BVH of triangles (the scene's static one, or a rigid motion object's in its space).
static bool trace_bvh(const BvhNode* nodes, int nnodes, const RTri* tris, vec3 o, vec3 d, float tmax, Hit* hit, bool any_hit) {
    if (nnodes == 0) return false;
    vec3 inv = v3(safe_inv(d.x), safe_inv(d.y), safe_inv(d.z)); // finite, so no 0 * inf
    float best = tmax;
    if (box_enter(&nodes[0], o, inv, best) >= 1e30f) return false;
    const BvhNode* stack_node[64];
    float stack_t[64];
    int sp = 0;
    const BvhNode* n = &nodes[0];
    bool found = false;
    for (;;) {
        if (n->count > 0) {
            for (int i = n->left_first, end = n->left_first + n->count; i < end; i++) {
                float t, u, v;
                if (tri_hit(&tris[i], o, d, best, &t, &u, &v)) {
                    if (any_hit) return true;
                    best = t;
                    hit->t = t;
                    hit->prim = tris[i].prim;
                    hit->u = u;
                    hit->v = v;
                    found = true;
                }
            }
        } else {
            const BvhNode* a = &nodes[n->left_first];
            const BvhNode* c = a + 1;
            float ta = box_enter(a, o, inv, best), tc = box_enter(c, o, inv, best);
            if (tc < ta) {
                const BvhNode* sw = a;
                a = c;
                c = sw;
                float st = ta;
                ta = tc;
                tc = st;
            }
            if (ta < 1e30f) {
                if (tc < 1e30f) { // stack depth never exceeds the tree depth (BVH_MAX_DEPTH)
                    stack_node[sp] = c;
                    stack_t[sp++] = tc;
                }
                n = a;
                continue;
            }
        }
        // Next waiting node that is still nearer than the closest hit.
        for (;;) {
            if (sp == 0) return found;
            sp--;
            if (stack_t[sp] < best) break;
        }
        n = stack_node[sp];
    }
}

static inline bool trace(const KernelGlobals* kg, vec3 o, vec3 d, float tmax, Hit* hit, bool any_hit) {
    return trace_bvh(kg->nodes, kg->nnodes, kg->tris, o, d, tmax, hit, any_hit);
}

// ---------------------------------------------------------------------------
// Shared kernel (src/kernel/): the CPU side of its data access
// ---------------------------------------------------------------------------

static inline float kfetch(const KernelGlobals* kg, int i) { return kg->f[i]; }
static inline kuint ktex_fetch(const KernelGlobals* kg, int i) { return kg->tex[i]; }
// The node groups the scene's programs use (kernel_svm_types.h): the GPU drops the other cases from the pipeline, the CPU
// stops a program that reaches one, so a group missing from the scene's mask shows in the CPU tests too.
#define KERNEL_NODE_GROUPS (kg->node_groups)
// The path's time (motion blur): in the thread's own KernelGlobals (render_tile, cache_tile)
static inline float ktime(const KernelGlobals* kg) { return kg->time; }
static inline void kset_time(const KernelGlobals* kg, float t) { ((KernelGlobals*)kg)->time = t; }

#include "kernel/kernel_motion.h"

static inline KTriangle fetch_triangle(const KernelGlobals* kg, int prim) {
    const float* p = kg->verts + (size_t)prim * 9;
    const float* a = kg->attr + (size_t)prim * RENDER_TRI_ATTR;
    KTriangle t;
    t.p0 = v3(p[0], p[1], p[2]);
    t.p1 = v3(p[3], p[4], p[5]);
    t.p2 = v3(p[6], p[7], p[8]);
    t.n0 = v3(a[0], a[1], a[2]);
    t.n1 = v3(a[3], a[4], a[5]);
    t.n2 = v3(a[6], a[7], a[8]);
    t.uv0 = make_float2(a[9], a[10]);
    t.uv1 = make_float2(a[11], a[12]);
    t.uv2 = make_float2(a[13], a[14]);
    t.mat = kfloat_as_int(a[15]);
    t.object = kfloat_as_int(a[16]);
    t.light = kfloat_as_int(a[17]);
    t.info = kfloat_as_int(a[18]);
    t.kind = kfloat_as_int(a[19]);
    if (mb_moving(kg, prim)) t = mb_triangle(kg, t, prim, kg->time); // motion blur: at the path's time
    return t;
}

// The spheres (particles): their own BVH, walked like the triangles' one.
static bool trace_spheres(const KernelGlobals* kg, vec3 o, vec3 d, float tmax, Hit* hit, bool any_hit) {
    if (kg->nsnodes == 0) return false;
    const BvhNode* nodes = kg->snodes;
    vec3 inv = v3(safe_inv(d.x), safe_inv(d.y), safe_inv(d.z));
    float best = tmax;
    if (box_enter(&nodes[0], o, inv, best) >= 1e30f) return false;
    const BvhNode* stack_node[64];
    float stack_t[64];
    int sp = 0;
    const BvhNode* n = &nodes[0];
    bool found = false;
    for (;;) {
        if (n->count > 0) {
            for (int i = n->left_first, end = n->left_first + n->count; i < end; i++) {
                const RSphere* s = &kg->spheres[i];
                float t = ksphere_intersect(o, d, mb_sphere_center(kg, s->c, s->vel), s->r, 0.0f, best);
                if (t > 0.0f) {
                    if (any_hit) return true;
                    best = t;
                    hit->t = t;
                    hit->prim = s->prim;
                    hit->u = hit->v = 0.0f;
                    found = true;
                }
            }
        } else {
            const BvhNode* a = &nodes[n->left_first];
            const BvhNode* c = a + 1;
            float ta = box_enter(a, o, inv, best), tc = box_enter(c, o, inv, best);
            if (tc < ta) {
                const BvhNode* sw = a;
                a = c;
                c = sw;
                float st = ta;
                ta = tc;
                tc = st;
            }
            if (ta < 1e30f) {
                if (tc < 1e30f) {
                    stack_node[sp] = c;
                    stack_t[sp++] = tc;
                }
                n = a;
                continue;
            }
        }
        for (;;) {
            if (sp == 0) return found;
            sp--;
            if (stack_t[sp] < best) break;
        }
        n = stack_node[sp];
    }
}


// The moving triangles (motion blur): the BVH of the time segment of the path's time, with the node bounds interpolated
// to the time.
static bool trace_motion(const KernelGlobals* kg, vec3 o, vec3 d, float tmax, Hit* hit, bool any_hit) {
    if (kg->mb_segments == 0) return false;
    MbSeg g = mb_segment(kg, kg->time);
    const MbBvh* b = &kg->mb[g.s];
    if (b->nnodes == 0) return false;
    vec3 inv = v3(safe_inv(d.x), safe_inv(d.y), safe_inv(d.z));
    float a = g.a, best = tmax;
    int stack[64];
    int sp = 0, ni = 0;
    bool found = false;
    for (;;) {
        const MbBounds* m = &b->lb[ni];
        vec3 lo = v3_mix(m->lo0, m->lo1, a), hi = v3_mix(m->hi0, m->hi1, a);
        vec3 t0 = v3_mul(v3_sub(lo, o), inv), t1 = v3_mul(v3_sub(hi, o), inv);
        float tn = maxf(maxf(minf(t0.x, t1.x), minf(t0.y, t1.y)), maxf(minf(t0.z, t1.z), 0.0f));
        float tf = minf(minf(maxf(t0.x, t1.x), maxf(t0.y, t1.y)), minf(maxf(t0.z, t1.z), best));
        if (tn <= tf) {
            const BvhNode* nd = &b->nodes[ni];
            if (nd->count > 0) {
                for (int k = nd->left_first; k < nd->left_first + nd->count; k++) {
                    int item = b->prims[k];
                    if (item < 0) { // a rigid object: its triangles in its space, the ray taken there at its time
                        int mo = -item - 1;
                        MbObjRay r = mb_object_ray(kg, mo, kg->time, o, d, best);
                        const ObjBvh* ob = &kg->mb_objs[mo];
                        Hit oh;
                        memset(&oh, 0, sizeof oh);
                        if (r.tn > r.tf || !trace_bvh(ob->nodes, ob->nnodes, ob->tris, r.o, r.d, best, &oh, any_hit)) continue;
                        if (any_hit) return true;
                        best = oh.t;
                        *hit = oh;
                        found = true;
                        continue;
                    }
                    MbHit mh = mb_intersect(kg, item, kg->time, o, d, best);
                    if (!mh.hit) continue;
                    if (any_hit) return true;
                    best = mh.t;
                    hit->t = mh.t;
                    hit->prim = item;
                    hit->u = mh.u;
                    hit->v = mh.v;
                    found = true;
                }
            } else if (sp < 63) {
                stack[sp++] = nd->left_first + 1;
                ni = nd->left_first;
                continue;
            }
        }
        if (sp == 0) return found;
        ni = stack[--sp];
    }
}

static inline Hit scene_intersect(const KernelGlobals* kg, vec3 o, vec3 d, float tmax) {
    Hit h;
    memset(&h, 0, sizeof h);
    h.hit = trace(kg, o, d, tmax, &h, false);
    if (kg->nsnodes && trace_spheres(kg, o, d, h.hit ? h.t : tmax, &h, false)) h.hit = true;
    if (kg->mb_segments && trace_motion(kg, o, d, h.hit ? h.t : tmax, &h, false)) h.hit = true;
    return h;
}

static inline bool scene_occluded(const KernelGlobals* kg, vec3 o, vec3 d, float tmax) {
    return trace(kg, o, d, tmax, NULL, true) || (kg->nsnodes && trace_spheres(kg, o, d, tmax, NULL, true)) ||
           (kg->mb_segments && trace_motion(kg, o, d, tmax, NULL, true));
}

// Render X cache (kernel_globals.h). The finished cache doesn't change while the threads read it.
static inline kuint kcache_load(const KernelGlobals* kg, int i) { return (kuint)kg->cache[i]; }
static inline kuint kcache_wload(const KernelGlobals* kg, int i) { return (kuint)tl_atomic_load(&kg->cache_build[i]); }
static inline kuint kcache_cas(const KernelGlobals* kg, int i, kuint expected, kuint desired) {
    if (tl_atomic_cas(&kg->cache_build[i], (int32_t)expected, (int32_t)desired)) return expected;
    return (kuint)tl_atomic_load(&kg->cache_build[i]);
}
static inline kuint kcache_add(const KernelGlobals* kg, int i, kuint v) {
    return (kuint)tl_atomic_add(&kg->cache_build[i], (int32_t)v) - v; // tl_atomic_add returns the new value
}

// Light channels (kernel_integrator.h): the channel sums of the pixel a worker traces (render_tile), NULL without them.
#ifdef _MSC_VER
static __declspec(thread) float* tl_lg_dst;
#else
static _Thread_local float* tl_lg_dst;
#endif
#define KERNEL_LIGHTGROUPS_IMPL
static inline void kernel_lightgroup_add(const KernelGlobals* kg, int channel, vec3 c) {
    (void)kg;
    if (channel < 0 || !tl_lg_dst) return;
    float* d = tl_lg_dst + channel * 3;
    d[0] += c.x;
    d[1] += c.y;
    d[2] += c.z;
}

#include "kernel/kernel_integrator.h"

// ---------------------------------------------------------------------------
// The World's importance map (kernel_world.h): the World's program evaluated on the CPU over an equirectangular grid,
// 2 x 2 directions per cell, with Cycles' importance map flags (no Light Path flag set).
// ---------------------------------------------------------------------------

typedef struct WorldMapJob {
    KernelGlobals kg;
    float* f;
    uint32_t off;
    int w, h;
    double* row_sum; // per row: the weights' sum (luminance x solid angle) and the radiance sum (for the average)
    double* row_lum;
} WorldMapJob;

static void world_map_row(void* arg, int y) {
    WorldMapJob* j = arg;
    int W = j->w, H = j->h;
    float* rgb = j->f + j->off + (H + 1) + (size_t)H * (W + 1) + (size_t)3 * W * y;
    float* cond = j->f + j->off + (H + 1) + (size_t)(W + 1) * y;
    double acc = 0.0, lum = 0.0;
    float cos_e = cosf(TL_PI * (((float)y + 0.5f) / (float)H - 0.5f));
    cond[0] = 0.0f;
    for (int x = 0; x < W; x++) {
        vec3 sum = v3(0, 0, 0);
        for (int k = 0; k < 4; k++) {
            float u = ((float)x + 0.25f + 0.5f * (float)(k & 1)) / (float)W, v = ((float)y + 0.25f + 0.5f * (float)(k >> 1)) / (float)H;
            ShadingData sd = shading_setup_background(&j->kg, equirectangular_to_direction(u, v));
            Closure c = shader_eval_surface(&j->kg, sd, false);
            if (v3_is_finite(c.emission)) sum = v3_add(sum, v3_clamp_min(c.emission, 0.0f));
        }
        sum = v3_scale(sum, 0.25f);
        rgb[x * 3] = sum.x;
        rgb[x * 3 + 1] = sum.y;
        rgb[x * 3 + 2] = sum.z;
        double wgt = (double)fmaxf(v3_lum(sum), 0.0f) * cos_e;
        acc += wgt;
        lum += (double)v3_lum(sum) * cos_e;
        cond[x + 1] = (float)acc;
    }
    j->row_sum[y] = acc;
    j->row_lum[y] = lum;
}

// Fills the map at kfloats + off; returns the World's average luminance over the sphere.
static double world_map_build(RenderScene* rs, uint32_t off, int W, int H) {
    WorldMapJob j;
    memset(&j, 0, sizeof j);
    j.kg.f = rs->kfloats;
    j.kg.verts = rs->verts;
    j.kg.attr = rs->tri_attr;
    j.kg.tex = rs->tex;
    j.kg.node_groups = SVMG_ALL; // the World's program (and anything else in kfloats)
    j.f = rs->kfloats;
    j.off = off;
    j.w = W;
    j.h = H;
    j.row_sum = calloc((size_t)H, sizeof(double));
    j.row_lum = calloc((size_t)H, sizeof(double));
    float* marg = rs->kfloats + off;
    if (!j.row_sum || !j.row_lum) { // a uniform map
        for (int y = 0; y <= H; y++) marg[y] = (float)y / (float)H;
        for (int y = 0; y < H; y++)
            for (int x = 0; x <= W; x++) marg[H + 1 + (size_t)y * (W + 1) + x] = (float)x / (float)W;
        free(j.row_sum);
        free(j.row_lum);
        return 0.0;
    }
    tl_parallel_for(H, world_map_row, &j);
    double total = 0.0, lum = 0.0;
    marg[0] = 0.0f;
    for (int y = 0; y < H; y++) {
        float* cond = marg + (H + 1) + (size_t)(W + 1) * y;
        double s = j.row_sum[y];
        for (int x = 1; x <= W; x++) cond[x] = s > 0.0 ? (float)(cond[x] / s) : (float)x / (float)W;
        cond[W] = 1.0f;
        total += s;
        lum += j.row_lum[y];
        marg[y + 1] = (float)total;
    }
    for (int y = 1; y <= H; y++) marg[y] = total > 0.0 ? (float)(marg[y] / total) : (float)y / (float)H;
    marg[H] = 1.0f;
    // average over the sphere: sum of L cos(e) over the cells, times the cell's solid angle, over 4 pi
    double avg = lum * (2.0 * TL_PI / W) * (TL_PI / H) / (4.0 * TL_PI);
    free(j.row_sum);
    free(j.row_lum);
    return avg;
}

// ---------------------------------------------------------------------------
// Path tracing
// ---------------------------------------------------------------------------

static void tile_bounds(const RenderJob* job, int tile, int* x0, int* y0, int* x1, int* y1) {
    int tx = tile % job->tiles_x, ty = tile / job->tiles_x;
    *x0 = tx * TILE;
    *y0 = ty * TILE;
    *x1 = *x0 + TILE < job->w ? *x0 + TILE : job->w;
    *y1 = *y0 + TILE < job->h ? *y0 + TILE : job->h;
}

// A converged pixel (Render X) skips its pass; the NaN tells the accumulation to repeat its mean instead.
#define PIXEL_CONVERGED NAN
#define PIXEL_FLOATS 12 // one pass of a pixel: color, albedo, normal, motion (the Vector pass), alpha (Film > Transparent)
#define AUX_FLOATS 9    // sums of the albedo, normal, motion and alpha

static void render_tile(RenderJob* job, int tile, int pass, float* local, float* lg_local) {
    int x0, y0, x1, y1;
    tile_bounds(job, tile, &x0, &y0, &x1, &y1);
    KernelGlobals kgl = job->kg; // this thread's: the path's time (motion blur) is written in it
    KernelGlobals* kg = &kgl;
    for (int y = y0; y < y1; y++) {
        for (int x = x0; x < x1; x++) {
            float* dst = &local[((y - y0) * TILE + (x - x0)) * PIXEL_FLOATS];
            if (job->adaptive && tl_atomic_load(&job->conv[(size_t)y * job->w + x])) {
                dst[0] = PIXEL_CONVERGED;
                continue;
            }
            RngStart rs0 = rng_start(x, y, job->w, pass, kd_int(kg, KD_BLUE_NOISE)); // the same start as pt.comp
            kuint seed = rs0.seed;
            if (lg_local) {
                tl_lg_dst = &lg_local[(size_t)((y - y0) * TILE + (x - x0)) * job->nlg * 3];
                memset(tl_lg_dst, 0, sizeof(float) * 3 * job->nlg);
            }
            // the camera (pixel filter, lens, shutter time) keeps the pixel's own sequence: the anti-aliasing as before
            Ray ray = camera_ray(kg, x, y, hash_u32((kuint)(y * job->w + x)), pass);
            PathResult pr = integrate_path(kg, ray, seed, rs0.index);
            dst[0] = pr.L.x;
            dst[1] = pr.L.y;
            dst[2] = pr.L.z;
            dst[3] = pr.albedo.x;
            dst[4] = pr.albedo.y;
            dst[5] = pr.albedo.z;
            dst[6] = pr.normal.x;
            dst[7] = pr.normal.y;
            dst[8] = pr.normal.z;
            dst[9] = pr.motion.x;
            dst[10] = pr.motion.y;
            dst[11] = pr.alpha;
        }
        tl_lg_dst = NULL;
        if (tl_atomic_load(&job->cancel)) return;
    }
}

// Render X cache prepass: one path per stride x stride block whose corner lies in the tile.
static void cache_tile(RenderJob* job, int tile, int iteration) {
    int x0, y0, x1, y1;
    tile_bounds(job, tile, &x0, &y0, &x1, &y1);
    int s = kd_int(&job->kg, KD_X_CACHE_STRIDE);
    KernelGlobals kgl = job->kg; // this thread's (motion blur: the path's time)
    for (int by = (y0 + s - 1) / s; by * s < y1; by++) {
        for (int bx = (x0 + s - 1) / s; bx * s < x1; bx++) {
            int j = rx_block_pixel(bx, by, iteration, s);
            int px = bx * s + j % s, py = by * s + j / s;
            if (px < job->w && py < job->h) rx_cache_update_path(&kgl, px, py, iteration);
        }
        if (tl_atomic_load(&job->cancel)) return;
    }
}

// Render X adaptive sampling, under the tile lock after a pass: marks the tile's pixels whose noise (and their
// neighbors' inside the tile) is under the threshold, as the GPU's adaptive_check does.
static void adaptive_check_tile(RenderJob* job, int tile) {
    int count = job->tile_count[tile], even = job->tile_even[tile];
    if (count < job->min_samples) return;
    int x0, y0, x1, y1;
    tile_bounds(job, tile, &x0, &y0, &x1, &y1);
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) {
            size_t p = (size_t)y * job->w + x;
            if (job->conv[p]) continue;
            float err = 0.0f;
            for (int qy = y > y0 ? y - 1 : y; qy <= y + 1 && qy < y1; qy++)
                for (int qx = x > x0 ? x - 1 : x; qx <= x + 1 && qx < x1; qx++) {
                    size_t q = (size_t)qy * job->w + qx;
                    vec3 sum = v3(job->accum[q * 3], job->accum[q * 3 + 1], job->accum[q * 3 + 2]);
                    vec3 es = v3(job->even[q * 3], job->even[q * 3 + 1], job->even[q * 3 + 2]);
                    float e = rx_pixel_error(sum, (float)count, es, (float)even);
                    if (e > err) err = e;
                }
            if (err < job->threshold) tl_atomic_store(&job->conv[p], 1);
        }
}

static void lock_tile(RenderJob* job, int tile) {
    while (!tl_atomic_cas(&job->tile_lock[tile], 0, 1)) tl_yield();
}

static void unlock_tile(RenderJob* job, int tile) {
    tl_atomic_store(&job->tile_lock[tile], 0);
}

// Waits until `iterations` prepass iterations are published (each one reads the cache the previous ones built).
static bool wait_cache(RenderJob* job, int iterations) {
    while (tl_atomic_load(&job->cache_published) < iterations) {
        if (tl_atomic_load(&job->cancel)) return false;
        tl_yield();
    }
    return true;
}

static int worker(void* arg) {
    RenderJob* job = arg;
    float* local = malloc(sizeof(float) * TILE * TILE * PIXEL_FLOATS);
    float* lg_local = job->nlg ? malloc(sizeof(float) * TILE * TILE * 3 * (size_t)job->nlg) : NULL;
    int passes = job->ntiles ? job->cache_items / job->ntiles : 0;
    for (;;) {
        if (tl_atomic_load(&job->cancel)) break;
        int item = tl_atomic_add(&job->next_item, 1) - 1;
        if (item < job->cache_items) {
            int iteration = item / job->ntiles;
            if (!wait_cache(job, iteration)) break;
            cache_tile(job, item % job->ntiles, iteration);
            // The thread that finishes an iteration publishes it: the table being built becomes the finished cache.
            if (tl_atomic_add(&job->cache_done, 1) == (iteration + 1) * job->ntiles) {
                memcpy(job->cache, (const void*)job->kg.cache_build, RX_CACHE_BYTES);
                tl_atomic_store(&job->cache_published, iteration + 1);
            }
            continue;
        }
        if (!wait_cache(job, passes)) break;
        item -= job->cache_items;
        int pass = item / job->ntiles, tile = item % job->ntiles;
        if (pass >= job->samples) break;
        render_tile(job, tile, pass, local, lg_local);
        if (tl_atomic_load(&job->cancel)) break; // a partial tile would bias the average
        int x0, y0, x1, y1;
        tile_bounds(job, tile, &x0, &y0, &x1, &y1);
        lock_tile(job, tile);
        int count = job->tile_count[tile];
        bool even = job->adaptive && (pass & 1) == 0;
        for (int y = y0; y < y1; y++)
            for (int x = x0; x < x1; x++) {
                size_t p = (size_t)y * job->w + x;
                float* acc = &job->accum[p * 3];
                float* aux = &job->aux[p * AUX_FLOATS];
                const float* src = &local[((y - y0) * TILE + (x - x0)) * PIXEL_FLOATS];
                if (isnan(src[0])) { // converged: one more copy of the means (the noise estimate stays put too)
                    float inv = count > 0 ? 1.0f / (float)count : 0.0f;
                    for (int k = 0; k < 3; k++) acc[k] += acc[k] * inv;
                    for (int c = 0; c < job->nlg; c++)
                        for (int k = 0; k < 3; k++) job->lg[((size_t)c * job->w * job->h + p) * 3 + k] *= 1.0f + inv;
                    for (int k = 0; k < AUX_FLOATS; k++) aux[k] += aux[k] * inv;
                    if (even && job->tile_even[tile] > 0)
                        for (int k = 0; k < 3; k++) job->even[p * 3 + k] += job->even[p * 3 + k] / (float)job->tile_even[tile];
                    continue;
                }
                for (int k = 0; k < 3; k++) acc[k] += src[k];
                if (job->nlg) {
                    const float* ls = &lg_local[(size_t)((y - y0) * TILE + (x - x0)) * job->nlg * 3];
                    for (int c = 0; c < job->nlg; c++)
                        for (int k = 0; k < 3; k++) job->lg[((size_t)c * job->w * job->h + p) * 3 + k] += ls[c * 3 + k];
                }
                for (int k = 0; k < AUX_FLOATS; k++) aux[k] += src[3 + k];
                if (even)
                    for (int k = 0; k < 3; k++) job->even[p * 3 + k] += src[k];
            }
        tl_atomic_add(&job->tile_count[tile], 1);
        if (even) job->tile_even[tile]++;
        if (job->adaptive && (count + 1) % 4 == 0) adaptive_check_tile(job, tile);
        unlock_tile(job, tile);
        tl_atomic_add(&job->completed_items, 1);
    }
    free(lg_local);
    free(local);
    if (tl_atomic_add(&job->active_workers, -1) == 0) {
        job->t_end = tl_time_seconds();
        tl_atomic_store(&job->finished, 1);
    }
    return 0;
}

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

int render_find_camera(const Scene* s) {
    int cut = shots_camera_at(s, s->frame_current); // P4: the camera of the shot at this frame, when the scene has shots
    if (cut >= 0) return cut;
    int marker = markers_camera_at(s, s->frame_current); // the camera markers (Blender's Ctrl+B): the cut of the timeline
    if (marker >= 0) return marker;
    int take = takes_camera(s); // I37: the camera of the take applied to the scene
    if (take >= 0) return take;
    int own = scene_camera_object(s); // the scene's camera (Blender's scene.camera): the selection does not swap it (#166)
    if (own >= 0) return own;
    if (s->active >= 0 && s->active < s->object_count && s->objects[s->active].type == OBJ_CAMERA) return s->active;
    for (int i = 0; i < s->object_count; i++)
        if (s->objects[i].type == OBJ_CAMERA) return i;
    return -1;
}

void render_camera_fov(float lens_mm, float aspect, float* hfov, float* vfov) {
    const float sensor = 36.0f; // Blender's default sensor width, "Auto" fit
    float lens = lens_mm > 0.1f ? lens_mm : 0.1f;
    float half = (sensor * 0.5f) / lens;
    if (aspect >= 1.0f) {
        *hfov = 2.0f * atanf(half);
        *vfov = 2.0f * atanf(half / aspect);
    } else {
        *vfov = 2.0f * atanf(half);
        *hfov = 2.0f * atanf(half * aspect);
    }
}

static void set_err(char* err, size_t cap, const char* msg) {
    if (err && cap) snprintf(err, cap, "%s", msg);
}


// --- Scene conversion ---------------------------------------------------------------

static void kput3(float* f, int at, vec3 v) {
    f[at] = v.x;
    f[at + 1] = v.y;
    f[at + 2] = v.z;
}
static void kput_int(float* f, int at, int v) { memcpy(&f[at], &v, sizeof v); }
static int kget_int(const float* f, int at) {
    int v;
    memcpy(&v, &f[at], sizeof v);
    return v;
}

// Rows of the 3 x 4 affine part of a (column-major) mat4.
static void kput_rows(float* f, mat4 m) {
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 4; c++) f[r * 4 + c] = m.m[c * 4 + r];
}

void render_camera_from_scene(const Scene* s, int cam, int w, int h, RenderCamera* out) {
    if (cam < 0 || cam >= s->object_count) { // no camera: Blender's default view (5 m back, 50 mm), never objects[-1]
        float hfov, vfov;
        render_camera_fov(50.0f, (float)w / (float)(h > 0 ? h : 1), &hfov, &vfov);
        *out = (RenderCamera){ v3(0, -5, 0), v3(0, 1, 0), v3(1, 0, 0), v3(0, 0, 1), tanf(hfov * 0.5f), tanf(vfov * 0.5f), false, w, h };
        return;
    }
    const Object* co = &s->objects[cam];
    memset(out, 0, sizeof *out);
    mat4 cm = object_matrix(co);
    out->pos = object_world_pos(co);
    out->right = v3_norm(v3(cm.m[0], cm.m[1], cm.m[2]));
    out->up = v3_norm(v3(cm.m[4], cm.m[5], cm.m[6]));
    out->fwd = v3_scale(v3_norm(v3(cm.m[8], cm.m[9], cm.m[10])), -1.0f); // looks down its local -Z
    CameraView cv;
    camera_view_params(&co->cam, co->cam_lens_mm, w, h, &cv);
    render_camera_apply_view(out, &cv);
    const CameraSettings* c = &co->cam;
    out->aperture = camera_aperture_radius(c, co->cam_lens_mm);
    out->focus = scene_camera_focus(s, co);
    out->blades = c->blades;
    out->blade_rot = c->blade_rotation;
    out->aperture_ratio = c->aperture_ratio;
    out->width = w;
    out->height = h;
}

void render_camera_apply_view(RenderCamera* out, const CameraView* cv) {
    out->half_w = cv->half_w;
    out->half_h = cv->half_h;
    out->off_x = cv->off_x;
    out->off_y = cv->off_y;
    out->ortho = cv->type == CAM_ORTHO;
    out->pano = cv->type == CAM_PANO ? cv->pano + 1 : 0;
    out->fisheye_fov = cv->fisheye_fov;
    out->fisheye_lens = cv->fisheye_lens;
    memcpy(out->poly_k, cv->poly_k, sizeof out->poly_k);
    out->cyl_radius = cv->cyl_radius;
    out->clip_start = cv->clip_start;
    out->clip_end = cv->clip_end;
}

void render_pack_camera(float* kd, const RenderCamera* cam) {
    kput3(kd, KD_CAM_POS, cam->pos);
    kput3(kd, KD_CAM_RIGHT, cam->right);
    kput3(kd, KD_CAM_UP, cam->up);
    kput3(kd, KD_CAM_FWD, cam->fwd);
    kd[KD_CAM_HALF_W] = cam->half_w;
    kd[KD_CAM_HALF_H] = cam->half_h;
    kd[KD_CAM_OFF_X] = cam->off_x;
    kd[KD_CAM_OFF_Y] = cam->off_y;
    kput_int(kd, KD_CAM_ORTHO, cam->pano > 0 ? 2 : cam->ortho ? 1 : 0);
    kput_int(kd, KD_CAM_PANO, cam->pano > 0 ? cam->pano - 1 : 0);
    kd[KD_CAM_APERTURE] = cam->aperture > 0.0f ? cam->aperture : 0.0f;
    kd[KD_CAM_FOCUS] = cam->focus > 0.0f ? cam->focus : 10.0f;
    kput_int(kd, KD_CAM_BLADES, cam->blades >= 3 ? cam->blades : 0);
    kd[KD_CAM_BLADE_ROT] = cam->blade_rot;
    kd[KD_CAM_INV_RATIO] = cam->aperture_ratio > 1e-6f ? 1.0f / cam->aperture_ratio : 1.0f;
    kd[KD_CAM_CLIP_NEAR] = cam->clip_start > 0.0f ? cam->clip_start : 0.0f;
    kd[KD_CAM_CLIP_LEN] = cam->clip_end > 0.0f ? fmaxf(cam->clip_end - fmaxf(cam->clip_start, 0.0f), 1e-6f) : 0.0f;
    kd[KD_CAM_FISH_FOV] = cam->fisheye_fov;
    kd[KD_CAM_FISH_LENS] = cam->fisheye_lens;
    for (int i = 0; i < 5; i++) kd[KD_CAM_POLY_K + i] = cam->poly_k[i];
    kd[KD_CAM_CYL_RADIUS] = cam->cyl_radius > 1e-6f || cam->cyl_radius < -1e-6f ? cam->cyl_radius : 1.0f;
    kd[KD_PIXEL_SPREAD] = cam->ortho && !cam->pano ? 0.0f : 2.0f * fabsf(cam->half_w) / (float)cam->width;
    kd[KD_PIXEL_BASE] = cam->ortho && !cam->pano ? 2.0f * cam->half_w / (float)cam->width : 0.0f;
    kput_int(kd, KD_WIDTH, cam->width);
    kput_int(kd, KD_HEIGHT, cam->height);
}

bool render_scene_build(const Scene* s, RenderScene* out, char* err, size_t err_cap) {
    return render_scene_build_ex(s, NULL, 0, out, err, err_cap);
}


// Blender's texture space (BKE_mesh_texspace_calc): the bounds' center and half size, none below 1e-5. A flat axis
// (half size 0) has half size 1 in Blender, so its Generated coordinate is exactly 0.5 on the mesh; it is written as a
// constant row here (from the hit position it jittered around 0.5, and a Checker of even scale flips there).
// Generated = rows · (inverse object matrix · P).
static void texspace_rows(float* g, const mat4* inv, vec3 bmin, vec3 bmax) {
    float lo[3] = { bmin.x, bmin.y, bmin.z }, hi[3] = { bmax.x, bmax.y, bmax.z };
    for (int r = 0; r < 3; r++) {
        float c = 0.5f * (lo[r] + hi[r]), half = 0.5f * (hi[r] - lo[r]);
        if (!(half > 0.0f)) {
            for (int k = 0; k < 3; k++) g[r * 4 + k] = 0.0f;
            g[r * 4 + 3] = 0.5f;
            continue;
        }
        if (half < 1e-5f) half = 1e-5f;
        float sc = 0.5f / half, bm = c - half;
        for (int k = 0; k < 3; k++) g[r * 4 + k] = inv->m[k * 4 + r] * sc;
        g[r * 4 + 3] = (inv->m[12 + r] - bm) * sc;
    }
}

static void build_fail(RenderScene* out, SvmCompiled* comp, int ncomp, float* kmats, bool* used, char* err,
                       size_t cap, const char* msg) {
    for (int i = 0; i < ncomp; i++) svm_compiled_free(&comp[i]);
    free(comp);
    free(kmats);
    free(used);
    render_scene_free(out);
    set_err(err, cap, msg);
}

// render_next_build_live: the next build on this thread renders a channel per light (the live mix).
#ifdef _MSC_VER
static __declspec(thread) bool tl_next_live;
#else
static _Thread_local bool tl_next_live;
#endif
void render_next_build_live(bool live) { tl_next_live = live; }

// render_next_build_patchable: the next build on this thread keeps what render_patch_apply needs (RenderScene.patch).
#ifdef _MSC_VER
static __declspec(thread) bool tl_next_patch;
#else
static _Thread_local bool tl_next_patch;
#endif
void render_next_build_patchable(bool on) { tl_next_patch = on; }

// render_next_build_view: asked for the next build; during it, tl_view.
typedef struct RenderViewAsked {
    bool set, windowed;
    int camera;
    int region[4];
} RenderViewAsked;
#ifdef _MSC_VER
static __declspec(thread) RenderViewAsked tl_next_view, tl_view;
#else
static _Thread_local RenderViewAsked tl_next_view, tl_view;
#endif
void render_next_build_view(int camera, const int* region) {
    memset(&tl_next_view, 0, sizeof tl_next_view);
    tl_next_view.set = true;
    tl_next_view.camera = camera;
    if (region) {
        tl_next_view.windowed = true;
        memcpy(tl_next_view.region, region, sizeof tl_next_view.region);
    }
}

static int final_camera(const Scene* s) {
    if (tl_view.set && tl_view.camera >= 0 && tl_view.camera < s->object_count) return tl_view.camera;
    return render_find_camera(s);
}

// The camera of the full image narrowed to the asked window: the same pixels (kernel_camera.h's linear mapping from the
// pixel to the half sizes and offsets, whatever the projection).
static void final_window(RenderCamera* c) {
    if (!tl_view.set || !tl_view.windowed || c->width < 1 || c->height < 1) return;
    float w = (float)c->width, h = (float)c->height;
    float x = (float)tl_view.region[0], y = (float)tl_view.region[1];
    float rw = (float)tl_view.region[2], rh = (float)tl_view.region[3];
    c->off_x += c->half_w * ((2.0f * x + rw) / w - 1.0f);
    c->off_y += c->half_h * (1.0f - (2.0f * y + rh) / h);
    c->half_w *= rw / w;
    c->half_h *= rh / h;
    c->width = tl_view.region[2];
    c->height = tl_view.region[3];
}

// Images used by the scene's Image Texture nodes, in the order their kernel records are written.
#define RENDER_MAX_IMAGES 256
typedef struct ImageTable {
    const TlImage* img[RENDER_MAX_IMAGES];
    int kind[RENDER_MAX_IMAGES]; // ImageTexels
    int n;
} ImageTable;

// Render X constants (Redshift's defaults where it has one; see CLAUDE.md).

#define RX_DIRECT_CUTOFF 0.01f   // Redshift's "Direct Lighting" cut-off
#define RX_CACHE_PIXEL_STRIDE 4  // the cache prepass traces one path per 4 x 4 pixels and iteration

// Inverse CDF of the pixel filter (one axis; the filter is separable), node-centered over [0, 1]: offsets in pixels.
// Cycles' filter_table: Box over the width; Gaussian over 3 x the width, exp(-2 (6 x / (3 w))^2); Blackman-Harris
// over 2 x the width (the window's 4 terms). Measured against Cycles 5.1 with a slanted edge (tests/test_camera.c).
void render_pixel_filter_table(float* table, int type, float width) {
    enum { STEPS = 4096 };
    double cdf[STEPS + 1];
    double w = width > 0.01f ? width : 0.01f;
    if (type == PIXEL_FILTER_GAUSSIAN) w *= 3.0;
    else if (type == PIXEL_FILTER_BLACKMAN_HARRIS) w *= 2.0;
    double r = w * 0.5;
    cdf[0] = 0.0;
    for (int i = 1; i <= STEPS; i++) {
        double x = -r + 2.0 * r * (i - 0.5) / STEPS, f = 1.0;
        if (type == PIXEL_FILTER_GAUSSIAN) {
            double v = x * 6.0 / w;
            f = exp(-2.0 * v * v);
        } else if (type == PIXEL_FILTER_BLACKMAN_HARRIS) {
            double v = 2.0 * 3.14159265358979323846 * (x / w + 0.5);
            f = 0.35875 - 0.48829 * cos(v) + 0.14128 * cos(2.0 * v) - 0.01168 * cos(3.0 * v);
        }
        cdf[i] = cdf[i - 1] + (f > 0.0 ? f : 0.0);
    }
    int k = 0;
    for (int i = 0; i < FILTER_TABLE_SIZE; i++) {
        double u = (double)i / (FILTER_TABLE_SIZE - 1) * cdf[STEPS];
        while (k < STEPS && cdf[k + 1] < u) k++;
        double span = cdf[k + 1] - cdf[k], t = span > 0.0 ? (u - cdf[k]) / span : 0.0;
        if (t > 1.0) t = 1.0;
        table[i] = (float)(-r + 2.0 * r * (k + t) / STEPS);
    }
}

static int image_table_id(void* user, const char* path, int kind) {
    ImageTable* t = user;
    const TlImage* im = image_cache_get(path);
    bool any_tile = false; // a UDIM image with no readable tile reads magenta, like a missing file
    for (int k = 0; im && k < im->tile_count && !any_tile; k++) any_tile = im->tile[k] && im->tile[k]->texels;
    if (!im || (!im->texels && !any_tile)) return -1;
    for (int i = 0; i < t->n; i++)
        if (t->img[i] == im && t->kind[i] == kind) return i;
    if (t->n == RENDER_MAX_IMAGES) return -1;
    t->img[t->n] = im;
    t->kind[t->n] = kind;
    return t->n++;
}

// Material of a hair object's strands or of an instanced object's slot (hair_render.c): the slot's, or the object's
// default (the hair's color for its strands).
typedef struct HairMatCtx {
    const Scene* s;
    float* kmats;
    bool* mat_used;
    int nobj;
    ImageTable* images;
    // The surface color variants (svm_compile_material_surface_color), materials material_count + nobj + v: the scene
    // material each one is made from (-1: the default diffuse)
    int* var_src;
    SvmCompiled* var;
    int nvar, var_cap;
} HairMatCtx;

static int hair_material(void* user, int object, int slot, bool surface_color) {
    HairMatCtx* c = user;
    const Scene* s = c->s;
    const Object* o = &s->objects[object];
    if (surface_color) {
        int m = o->slot_count > 0 ? object_material(o, slot) : -1;
        if (m < 0 || m >= s->material_count) m = -1;
        for (int v = 0; v < c->nvar; v++)
            if (c->var_src[v] == m) return s->material_count + c->nobj + v;
        if (c->nvar == c->var_cap) {
            int cap = c->var_cap ? c->var_cap * 2 : 8;
            int* src = realloc(c->var_src, sizeof *src * (size_t)cap);
            if (src) c->var_src = src;
            SvmCompiled* var = realloc(c->var, sizeof *var * (size_t)cap);
            if (var) c->var = var;
            if (!src || !var) return hair_material(user, object, slot, false);
            c->var_cap = cap;
        }
        int v = c->nvar++;
        c->var_src[v] = m;
        svm_compile_material_surface_color(m >= 0 ? s->materials[m].tree : NULL, &c->var[v], image_table_id, c->images);
        return s->material_count + c->nobj + v;
    }
    int kmat = o->slot_count > 0 ? object_material(o, slot) : -1;
    if (kmat < 0 || kmat >= s->material_count) {
        kmat = s->material_count + object;
        const Hair* h = object_hair_c(s, o);
        if (!c->mat_used[kmat]) svm_default_surface(h ? h->color : o->color, c->kmats + kmat * KMAT_SIZE);
    }
    c->mat_used[kmat] = true;
    return kmat;
}

// Linear bounds (lo0, hi0, lo1, hi1: 12 floats) holding boxes lo[q]..hi[q] sampled at sub + 1 even times of a segment: the
// end boxes widened by the most the samples stick out of their interpolation, and by a quarter of the largest step
// between samples (the arc between them).
static void motion_linear_bounds(const vec3* lo, const vec3* hi, int sub, float* out) {
    vec3 l0 = lo[0], h0 = hi[0], l1 = lo[sub], h1 = hi[sub];
    float pad = 0.0f;
    for (int q = 1; q <= sub; q++) {
        pad = maxf(pad, 0.25f * v3_len(v3_sub(lo[q], lo[q - 1])));
        pad = maxf(pad, 0.25f * v3_len(v3_sub(hi[q], hi[q - 1])));
    }
    vec3 dl = v3(0, 0, 0), dh = v3(0, 0, 0);
    for (int q = 1; q < sub; q++) {
        float u = (float)q / (float)sub;
        dl = vmin(dl, v3_sub(lo[q], v3_mix(l0, l1, u)));
        dh = vmax(dh, v3_sub(hi[q], v3_mix(h0, h1, u)));
    }
    vec3 pl = v3_sub(dl, v3(pad, pad, pad)), ph = v3_add(dh, v3(pad, pad, pad));
    kput3(out, 0, v3_add(l0, pl));
    kput3(out, 3, v3_add(h0, ph));
    kput3(out, 6, v3_add(l1, pl));
    kput3(out, 9, v3_add(h1, ph));
}

// What the triangles of the objects are written with (scene_build). Moving objects (motion blur) also get a record per
// triangle (KMT_*: their positions in the object's space) in mb_rec.
typedef struct EmitCtx {
    const Scene* s;
    RenderScene* out;
    RenderAttrs* attrs;
    SvmCompiled* comp;
    float* kmats;
    bool* mat_used;
    int nlamps;
    int ntri_lights;
    bool any_smooth;
    const RenderMotion* mot;
    float* mb_rec;
    size_t mb_rec_n, mb_rec_cap;
    int mb_stride;
    // the instance being written (particles: its Particle Info record, KPRIM_PART_MESH; no material: the particle
    // color variant pvar) and the materials read by particle primitives
    const ParticleInstance* pin;
    int info_rec, pvar;
    SvmCompiled* pcol;
    bool* mat_part;
    // the layered variants (surface_layers.h: the Burnt / Wet Layer nodes over the materials of an object with the Burn
    // or Wet Layer modifier) go in hm's variants, after the hair's surface color ones are made
    HairMatCtx* hm;
    const bool* layered; // per object
    int nmats;
    // S35: the motion object is an instance (it only moves: never the instanced object's own deformation); the
    // Real-Time engine's sub-frame (render_motion_subframe: simulated surfaces along their "velocity" attribute)
    bool rigid_only;
    float sub_tau;
} EmitCtx;

// The layered variant of material kmat (a scene material, or material_count + i: the object's default surface) for
// object i: compiled once, kept in hm's variants (key -2 - ...: hair_material never matches a negative key).
static int layer_material(EmitCtx* e, int i, int kmat) {
    const Scene* s = e->s;
    HairMatCtx* c = e->hm;
    int m = kmat >= 0 && kmat < s->material_count ? kmat : -1;
    int key = -2 - (i * (s->material_count + 1) + (m + 1));
    for (int v = 0; v < c->nvar; v++)
        if (c->var_src[v] == key) return s->material_count + c->nobj + v;
    NodeTree* t = malloc(sizeof *t);
    if (!t || !surface_layers_tree(s, i, m, t)) {
        free(t);
        return kmat;
    }
    if (c->nvar == c->var_cap) {
        int cap = c->var_cap ? c->var_cap * 2 : 8;
        int* src = realloc(c->var_src, sizeof *src * (size_t)cap);
        if (src) c->var_src = src;
        SvmCompiled* var = realloc(c->var, sizeof *var * (size_t)cap);
        if (var) c->var = var;
        if (!src || !var) {
            free(t);
            return kmat;
        }
        c->var_cap = cap;
    }
    int v = c->nvar++;
    c->var_src[v] = key;
    svm_compile_material_ex(t, &c->var[v], render_force_svm, image_table_id, c->images);
    free(t);
    return s->material_count + c->nobj + v;
}

// A crowd agent's variant of scene material kmat (crowd.h): its shaders' colors times Particle Info's Color over the
// slot's own color (svm_compile_material_tinted), compiled once, kept in hm's variants.
static int tint_material(EmitCtx* e, int kmat) {
    const Scene* s = e->s;
    HairMatCtx* c = e->hm;
    int key = INT32_MIN + 1 + kmat;
    for (int v = 0; v < c->nvar; v++)
        if (c->var_src[v] == key) return s->material_count + c->nobj + v;
    if (c->nvar == c->var_cap) {
        int cap = c->var_cap ? c->var_cap * 2 : 8;
        int* src = realloc(c->var_src, sizeof *src * (size_t)cap);
        if (src) c->var_src = src;
        SvmCompiled* var = realloc(c->var, sizeof *var * (size_t)cap);
        if (var) c->var = var;
        if (!src || !var) return kmat;
        c->var_cap = cap;
    }
    int v = c->nvar++;
    c->var_src[v] = key;
    float base[3];
    material_viewport_color(&s->materials[kmat], base);
    svm_compile_material_tinted(s->materials[kmat].tree, base, &c->var[v], image_table_id, c->images);
    return s->material_count + c->nobj + v;
}

// Object i's mesh m (or an instance of it) at model; mo >= 0: it moves, as motion object mo.
static void emit_mesh(EmitCtx* e, int i, const Mesh* m, mat4 model, int mo) {
    const Scene* s = e->s;
    RenderScene* out = e->out;
    const Object* o = &s->objects[i];
    const RenderMotion* mot = e->mot;
    bool deform = mo >= 0 && !e->rigid_only && (mot->kind[i] & MOT_DEFORM) && mot->co[i] && mot->vcount[i] == m->vert_count;
    bool layers = !e->pin && e->hm && e->layered && e->layered[i];
    const MeshAttr* sub_vel = e->sub_tau != 0.0f && mo < 0 && !e->pin ? mesh_attr_find(m, "velocity") : NULL;
    if (sub_vel && (sub_vel->domain != MESH_ATTR_POINT || sub_vel->comps != 3 || sub_vel->count != m->vert_count)) sub_vel = NULL;
    if (layers) // its layered variants first: their attribute names are known before the mesh's sources are looked up
        for (uint32_t fi = 0; fi < m->face_count; fi++) {
            int km = object_material(o, m->face_mat ? m->face_mat[fi] : 0);
            layer_material(e, i, km >= 0 && km < s->material_count ? km : s->material_count + i);
        }
    const MeshAttr* ember_attr = layers ? mesh_attr_find(m, "ember") : NULL; // the burning triangles are the lights
    if (ember_attr && (ember_attr->domain != MESH_ATTR_POINT || ember_attr->count != m->vert_count)) ember_attr = NULL;
    render_attrs_object(e->attrs, m, o->mesh >= 0 && o->mesh < s->mesh_cap ? &s->meshes[o->mesh] : NULL);
    mat4 inv, normal_m;
    if (!mat4_inverse(model, &inv)) inv = mat4_identity();
    for (int r = 0; r < 4; r++) // inverse transpose: normals
        for (int c = 0; c < 4; c++) normal_m.m[c * 4 + r] = inv.m[r * 4 + c];
    bool smooth = m->normals_domain != MESH_NORMALS_FACE && m->rvert_count == m->loop_count;
    bool custom = m->wn.on && m->rvert_count == m->loop_count; // Weighted Normal: every corner has its normal
    for (uint32_t fi = 0, rb = 0; fi < m->face_count; rb += m->face_size[fi], fi++) {
        uint32_t fs = m->face_start[fi], n = m->face_size[fi];
        if (e->pin && e->pin->slot_mask) { // a crowd agent's part split by its colors: only its slots (as crowd_type_build groups them)
            int sl = m->face_mat ? m->face_mat[fi] : 0, ns = o->slot_count > 1 ? o->slot_count : 1;
            if (ns > 8) ns = 8;
            if (sl >= ns) sl = ns - 1;
            if (sl < 0) sl = 0;
            if (!(e->pin->slot_mask >> sl & 1u)) continue;
        }
        bool face_smooth = custom || (smooth && mesh_face_smooth(m, fi));
        e->any_smooth = e->any_smooth || face_smooth;
        int kmat = object_material(o, m->face_mat ? m->face_mat[fi] : 0);
        if ((kmat < 0 || kmat >= s->material_count) && e->pin && e->pin->particle_color) {
            kmat = e->pvar; // no material: the particle's color (Color over Life)
            if (!e->mat_used[kmat]) svm_compile_material_particle_color(o->color, e->pcol);
        } else if (kmat < 0 || kmat >= s->material_count) {
            kmat = s->material_count + i;
            if (!e->mat_used[kmat]) svm_default_surface(o->color, e->kmats + kmat * KMAT_SIZE);
        }
        e->mat_used[kmat] = true;
        if (e->pin && e->mat_part) e->mat_part[kmat] = true;
        if (layers) kmat = layer_material(e, i, kmat);
        else if (e->pin && e->pin->tinted && kmat < s->material_count && e->hm) kmat = tint_material(e, kmat);
        const float* rec = kmat >= e->nmats ? e->hm->var[kmat - e->nmats].kmat
                         : kmat < s->material_count ? e->comp[kmat].kmat
                                                    : (kmat == e->pvar ? e->pcol->kmat : e->kmats + kmat * KMAT_SIZE);
        bool emissive = (kget_int(rec, KMAT_FLAGS) & KMAT_FLAG_EMISSIVE) != 0;
        vec3 face_n = mesh_face_normal(m, fi);
        vec3 fn = v3_norm(mat4_mul_dir(normal_m, face_n));
        if (n < 3) continue;
        uint32_t small[3 * 62], *tris = n <= 64 ? small : malloc(sizeof *tris * 3 * (n - 2));
        if (!tris) continue;
        mesh_face_triangles(m, fi, fs, tris); // as mesh_rebuild: a fan, or ear clipping on concave faces
        for (uint32_t k = 0; k + 2 < n; k++) {
            uint32_t corner[3] = { tris[3 * k], tris[3 * k + 1], tris[3 * k + 2] };
            vec3 p[3];
            for (int c = 0; c < 3; c++) {
                p[c] = mat4_mul_point(model, m->co[m->loops[corner[c]]]);
                if (sub_vel) { // (m/s, world space, as render_motion_capture reads it)
                    const float* vv = sub_vel->data + (size_t)m->loops[corner[c]] * 3;
                    p[c] = v3_add(p[c], v3_scale(v3(vv[0], vv[1], vv[2]), e->sub_tau));
                }
            }
            if (v3_len(v3_cross(v3_sub(p[1], p[0]), v3_sub(p[2], p[0]))) < 1e-14f) continue; // degenerate
            float* mr = NULL;
            if (mo >= 0) { // its motion record
                if (e->mb_rec_n + (size_t)e->mb_stride > e->mb_rec_cap) {
                    size_t cap = e->mb_rec_cap ? e->mb_rec_cap * 2 : 4096;
                    while (cap < e->mb_rec_n + (size_t)e->mb_stride) cap *= 2;
                    float* nr = realloc(e->mb_rec, sizeof(float) * cap);
                    if (!nr) continue;
                    e->mb_rec = nr;
                    e->mb_rec_cap = cap;
                }
                mr = e->mb_rec + e->mb_rec_n;
                e->mb_rec_n += (size_t)e->mb_stride;
                memset(mr, 0, sizeof(float) * (size_t)e->mb_stride);
                kput_int(mr, KMT_OBJECT, mo);
                kput_int(mr, KMT_DEFORM, deform ? 1 : 0);
            }
            uint32_t ti = out->ntris++;
            render_attrs_triangle(e->attrs, ti, fi, corner);
            float* pv = out->verts + (size_t)ti * 9;
            float* a = out->tri_attr + (size_t)ti * RENDER_TRI_ATTR;
            for (int c = 0; c < 3; c++) {
                kput3(pv, c * 3, p[c]);
                const float* cn = m->rverts[rb + (corner[c] - fs)].nrm; // the corner normals the viewport shows
                vec3 nn = face_smooth ? v3_norm(mat4_mul_dir(normal_m, v3(cn[0], cn[1], cn[2]))) : fn;
                kput3(a, c * 3, nn);
                a[9 + c * 2] = m->uv ? m->uv[corner[c]][0] : 0.0f;
                a[10 + c * 2] = m->uv ? m->uv[corner[c]][1] : 0.0f;
                if (mr) {
                    uint32_t vi = m->loops[corner[c]];
                    kput3(mr, KMT_NORMALS + c * 3, face_smooth ? v3(cn[0], cn[1], cn[2]) : face_n);
                    if (deform)
                        for (int st = 0; st < mot->steps; st++)
                            kput3(mr, KMT_POS + st * 9 + c * 3, mot->co[i][(size_t)st * mot->vcount[i] + vi]);
                    else
                        kput3(mr, KMT_POS + c * 3, m->co[vi]);
                }
            }
            kput_int(a, 15, kmat);
            kput_int(a, 16, i);
            bool tri_em = emissive;
            if (tri_em && ember_attr) { // a burning object: only the triangles with embers light the scene
                float em = 0.0f;
                for (int c = 0; c < 3; c++) em = maxf(em, ember_attr->data[m->loops[corner[c]] * ember_attr->comps]);
                tri_em = em > 0.02f;
            }
            kput_int(a, 17, tri_em ? e->nlamps + e->ntri_lights++ : -1);
            if (e->pin) {
                kput_int(a, 18, e->info_rec);
                kput_int(a, 19, KPRIM_PART_MESH);
            }
        }
        if (tris != small) free(tris);
    }
}

// S35: hair object k of the frame's strands has the same strands at every motion step (the same object, counts and
// segments) and they are somewhere else at some step.
static bool hair_step_moves(const Scene* s, const RenderMotion* mot, const HairRender* hair, int k) {
    const HairRenderObj* r = &hair->o[k];
    int K = mot->steps;
    size_t np = (size_t)r->strands * ((size_t)r->segs + 1);
    for (int st = 0; st < K; st++) {
        const HairRender* hs = &mot->hair[st];
        if (hs->count != hair->count || hs->o[k].object != r->object || hs->o[k].strands != r->strands ||
            hs->o[k].segs != r->segs || hs->o[k].tris != r->tris || !hs->o[k].pts)
            return false;
    }
    const HairRenderObj* a = &mot->hair[0].o[k];
    mat4 ma = mot->m[(size_t)r->object * K];
    float scale = 1.0f;
    for (size_t p = 0; p < np; p += 7) scale = maxf(scale, v3_len(mat4_mul_point(ma, a->pts[p])));
    (void)s;
    for (int st = 1; st < K; st++) {
        const HairRenderObj* b = &mot->hair[st].o[k];
        mat4 mb = mot->m[(size_t)r->object * K + st];
        for (size_t p = 0; p < np; p++)
            if (v3_len(v3_sub(mat4_mul_point(ma, a->pts[p]), mat4_mul_point(mb, b->pts[p]))) > 1e-5f * scale) return true;
    }
    return false;
}

// S35: hair object k's ribbons at motion step st (9 floats of world positions per triangle, in hair_render_emit's
// order): the step's strands, taken from the frame's transform of the hair object to the step's. NULL without memory.
static float* hair_step_verts(const Scene* s, const RenderMotion* mot, int st, int k, const RenderCamera* cam,
                              HairRenderMaterial material, void* user) {
    const HairRender* hs = &mot->hair[st];
    const HairRenderObj* r = &hs->o[k];
    float* v = malloc(sizeof(float) * 9 * ((size_t)r->tris + 1));
    float* a = calloc((size_t)RENDER_TRI_ATTR * ((size_t)r->tris + 1), sizeof(float));
    if (!v || !a) {
        free(v), free(a);
        return NULL;
    }
    hair_render_emit(s, hs, k, cam, v, a, 0, material, user);
    free(a);
    mat4 mf = object_matrix(&s->objects[r->object]), inv, mk = mot->m[(size_t)r->object * mot->steps + st];
    if (memcmp(&mf, &mk, sizeof mf) != 0 && mat4_inverse(mf, &inv)) {
        mat4 x = mat4_mul(mk, inv);
        for (size_t p = 0; p < (size_t)r->tris * 3; p++) {
            vec3 w = mat4_mul_point(x, v3(v[p * 3], v[p * 3 + 1], v[p * 3 + 2]));
            v[p * 3] = w.x, v[p * 3 + 1] = w.y, v[p * 3 + 2] = w.z;
        }
    }
    return v;
}

static bool scene_build(const Scene* s, const RenderCamera* cam_override, int samples_override, RenderScene* out,
                        char* err, size_t err_cap, const Mesh* const* rmesh, const ParticleSpheres* sp,
                        const ParticleInstance* inst, int ninst, const RenderMotion* mot) {
    memset(out, 0, sizeof *out);
    const RenderSettings* rs = &s->render;
    RenderCamera cam;
    if (cam_override) {
        cam = *cam_override;
    } else {
        int ci = final_camera(s);
        if (ci < 0) {
            set_err(err, err_cap, N_("A cena não tem câmera. Adicione uma em Adicionar > Câmera."));
            return false;
        }
        render_camera_from_scene(s, ci, rs->res_x * rs->res_percent / 100, rs->res_y * rs->res_percent / 100, &cam);
        final_window(&cam);
    }
    int w = cam.width, h = cam.height;
    if (w < 1 || h < 1 || w > 16384 || h > 16384) {
        set_err(err, err_cap, N_("Resolução inválida."));
        return false;
    }
    out->w = w;
    out->h = h;
    out->samples = samples_override > 0 ? samples_override : (rs->samples > 0 ? rs->samples : 1);

    // Materials: the scene's, then one default (diffuse, object color) per mesh object that needs it.
    int nobj = s->object_count;
    // + 1: the default surface with the particle's color (svm_compile_material_particle_color), at material_count + nobj
    int nmats = s->material_count + nobj + 1, pvar = s->material_count + nobj;
    SvmCompiled pcol;
    memset(&pcol, 0, sizeof pcol);
    int ncomp = s->material_count;
    SvmCompiled* comp = calloc((size_t)(ncomp ? ncomp : 1), sizeof *comp);
    float* kmats = calloc((size_t)(nmats ? nmats : 1) * KMAT_SIZE, sizeof(float));
    bool* mat_used = calloc((size_t)(nmats ? nmats : 1), sizeof *mat_used);
    uint32_t total = 0;
    int nlamps = 0;
    for (int i = 0; i < nobj; i++) {
        const Object* o = &s->objects[i];
        if (!object_renders(o)) continue;
        if (rmesh[i]) total += rmesh[i]->tri_count;
        task_step(0.3f * (float)(i + 1) / (float)nobj); // the first object_eval_mesh deforms (skinning on demand)
    }
    for (int k = 0; k < ninst; k++) {
        const Mesh* im = inst[k].mesh ? inst[k].mesh : object_eval_mesh(s, &s->objects[inst[k].object]);
        if (im) total += im->tri_count;
    }
    RenderVolumes vols; // volume objects (render_volume.h): their grids and boxes
    // S35: with the option (or at the Real-Time engine's sub-frame) the gas velocity comes along, for the kernel's shift
    bool vel_extra = mot && mot->steps && mot->blur && mot->extra;
    float sub_tau = mot && mot->steps ? 0.0f : render_motion_subframe;
    smoke_sim_want_velocity(vel_extra || sub_tau != 0.0f);
    float vol_pad = 0.0f; // the farthest moment of the shutter from the frame (s)
    if (vel_extra) {
        float fq = s->fps > 0.0f ? s->fps : 24.0f, fr = (float)s->frame_current;
        vol_pad = maxf(fabsf(mot->frames[0] - fr), fabsf(mot->frames[mot->steps - 1] - fr)) / fq;
    } else {
        vol_pad = fabsf(sub_tau);
    }
    if (!render_volumes_build((Scene*)s, &vols, vol_pad)) memset(&vols, 0, sizeof vols);
    smoke_sim_want_velocity(false);
    total += (uint32_t)vols.count * 12;
    HairRender hair; // strands and scattered objects (hair_render.h)
    if (!hair_render_begin(s, &hair)) {
        set_err(err, err_cap, N_("Memória insuficiente para a cena."));
        free(comp), free(kmats), free(mat_used);
        return false;
    }
    if ((uint64_t)total + hair.tris > 0x7fffffffu) {
        hair_render_free(&hair);
        free(comp), free(kmats), free(mat_used);
        set_err(err, err_cap, N_("Hair demais para a renderização."));
        return false;
    }
    total += hair.tris;
    GrassRender grr; // grass fields: the blades the camera sees (grass_render.h)
    if (!grass_render_begin(s, &cam, &grr) || (uint64_t)total + grr.tris > 0x7fffffffu) {
        grass_render_free(&grr);
        memset(&grr, 0, sizeof grr);
    }
    total += grr.tris;
    // The rain's drops (rain.h): only in the final render (the viewports draw them on the GPU)
    int rain_drops = !cam_override && s->rain.enabled ? rain_drop_count(&s->rain) : 0;
    int rain_tris = rain_drops ? rain_render_count(s, &cam, rain_drops) : 0;
    if ((uint64_t)total + (uint64_t)rain_tris > 0x7fffffffu) rain_tris = 0;
    total += (uint32_t)rain_tris;
    // spheres after the triangles (+ a placeholder), a placeholder before moving triangles (motion blur)
    size_t room = (size_t)total + 1 + (sp ? (size_t)sp->count + 1 : 0);
    out->verts = malloc(sizeof(float) * 9 * (room ? room : 1));
    out->tri_attr = calloc((size_t)RENDER_TRI_ATTR * (room ? room : 1), sizeof(float));
    if (!comp || !kmats || !mat_used || !out->verts || !out->tri_attr) {
        hair_render_free(&hair);
        grass_render_free(&grr);
        build_fail(out, comp, 0, kmats, mat_used, err, err_cap, N_("Memória insuficiente para a cena."));
        return false;
    }
    int prog_size = 0;
    ImageTable images;
    images.n = 0;
    static RenderAttrs attrs; // the mesh attributes the materials read (render_attr.h); scene_build runs on one thread
    render_attrs_begin(&attrs, room);
    for (int i = 0; i < ncomp; i++) {
        svm_compile_material_ex(s->materials[i].tree, &comp[i], render_force_svm, image_table_id, &images);
        prog_size += svm_compiled_size(&comp[i]);
        task_step(0.3f + 0.1f * (float)(i + 1) / (float)ncomp);
    }
    // The lights (render_light.c): which ones, their channels, linking sets, gobos (into the image table) and IES tables
    RenderLights rl;
    bool live = tl_next_live; // render_next_build_live
    tl_next_live = false;
    bool patchable = tl_next_patch; // render_next_build_patchable
    tl_next_patch = false;
    if (!render_lights_prepare(s, live, &rl, image_table_id, &images)) {
        hair_render_free(&hair);
        build_fail(out, comp, ncomp, kmats, mat_used, err, err_cap, N_("Memória insuficiente para a cena."));
        return false;
    }
    nlamps = rl.nlamps;
    out->aov = rl.aov;
    // The World (world.h): a constant color stays KD_WORLD; otherwise its tree is a material record of its own (the
    // last one), whose surface program the kernel runs for the rays that leave the scene, and an importance map.
    // A tree with a Volume gets the record too (the world volume).
    float world_rgb[3];
    bool world_const = world_constant_radiance(&s->world, rs, world_rgb);
    const NodeTree* wt = s->world.tree;
    int wo = wt ? nodetree_world_output(wt) : -1;
    bool world_volume = wo >= 0 && shgroup_input_source_linked(wt, wo, 1);
    SvmCompiled wcomp;
    memset(&wcomp, 0, sizeof wcomp);
    wcomp.surface_entry = wcomp.volume_entry = -1;
    bool world_rec = wt && (!world_const || world_volume);
    if (world_rec) {
        svm_compile_world(wt, &wcomp, image_table_id, &images);
        prog_size += svm_compiled_size(&wcomp);
    }
    // The rain (rain.h): its block in kfloats (the header and the map's cells), read by the rain's nodes and the "wet every
    // material" programs
    int rain_floats = s->rain.enabled && rain_map_get((Scene*)s) != NULL ? rain_block_floats(s) : 0;
    bool raining = rain_floats > 0;
    bool world_prog = world_rec && !world_const && wcomp.surface_entry >= 0;
    int world_env_w = 0; // the largest environment texture (the map's Auto resolution)
    NodeTree* wflat = NULL; // the ones inside node groups too
    const NodeTree* wsee = wt && shgroup_flatten(wt, &wflat, NULL, 0) && wflat ? wflat : wt;
    for (int i = 0; wsee && i < wsee->node_count; i++) {
        const Node* wn = &wsee->nodes[i];
        const TlImage* im = wn->type == NODE_TEX_ENVIRONMENT && wn->image[0] ? image_cache_get(wn->image) : NULL;
        if (im && im->width > world_env_w) world_env_w = im->width;
        int sw = sky_node_width(wn);
        if (sw > world_env_w) world_env_w = sw;
    }
    free(wflat);
    int map_w = world_prog ? world_map_width(&s->world, world_env_w) : 0;
    if (world_prog && map_w == 0) map_w = 64; // Sampling None: no light, a coarse map for Render X's cache prepass
    int map_h = map_w / 2;
    size_t map_floats = map_w ? (size_t)(map_h + 1) + (size_t)map_h * (map_w + 1) + (size_t)3 * map_w * map_h : 0;
    bool world_light = world_prog && s->world.sampling != WORLD_SAMPLING_NONE;

    // Particle Info records: the strands', the spheres', then the instanced meshes' (one per particle instance)
    uint32_t hair_info_floats = hair.info_floats;
    uint32_t sphere_info_floats = sp && sp->info ? (uint32_t)sp->count * KINFO_PART_SIZE_REC : 0;
    uint32_t inst_info_floats = 0;
    for (int k = 0; k < ninst; k++)
        if (inst[k].particle) inst_info_floats += KINFO_PART_SIZE_REC;
    uint32_t inst_info_at = 0;
    bool* mat_part = calloc((size_t)nmats, sizeof *mat_part); // materials of particle primitives (Object Info reads them)
    // Triangles: world positions, corner normals (smooth or flat), UVs, material, object, light. The objects, then the
    // instances of Object-render particle systems (their object's mesh at each particle).
    // Moving objects (motion blur) come last, after the hair: triangles mb_first .. ntris - 1.
    EmitCtx ec;
    memset(&ec, 0, sizeof ec);
    ec.s = s;
    ec.out = out;
    ec.attrs = &attrs;
    ec.comp = comp;
    ec.kmats = kmats;
    ec.mat_used = mat_used;
    ec.nlamps = nlamps;
    ec.mot = mot;
    ec.pvar = pvar;
    ec.pcol = &pcol;
    ec.mat_part = mat_part;
    HairMatCtx hm = { s, kmats, mat_used, nobj + 1, &images, NULL, NULL, 0, 0 }; // nobj + 1: the variants after pvar
    bool* layered = calloc((size_t)(nobj ? nobj : 1), sizeof *layered); // objects with a Burn / Wet Layer layer
    for (int i = 0; layered && i < nobj; i++) layered[i] = surface_layers_on(s, i);
    ec.hm = &hm;
    ec.layered = layered;
    ec.nmats = nmats;
    int* motion_obj = mot && mot->steps ? malloc(sizeof(int) * ((size_t)nobj + 1)) : NULL; // object -> motion object
    int *mo_first = NULL, *mo_count = NULL; // rigid motion objects: their triangles (mo_count 0: it deforms)
    int nmo = 0;
    bool any_deform = false;
    for (int i = 0; motion_obj && i < nobj; i++) {
        motion_obj[i] = -1;
        const Object* o = &s->objects[i];
        if (!mot->kind[i] || !o->visible || !rmesh[i]) continue;
        motion_obj[i] = nmo++;
        any_deform = any_deform || (mot->kind[i] & MOT_DEFORM);
    }
    // S35 (RenderSettings.mb_extra): instances and hair move over the shutter too. An instance that moves (a particle's
    // by its velocity, a collection's with its empty and its object) is a rigid motion object of its own; the hair
    // whose strands differ between the steps goes, with its ribbons at every step, in one motion object that stays
    // still (the world's).
    int nmo_obj = nmo, nxmo = 0, mo_world = -1;
    int *inst_mo = NULL, *inst_rec = NULL;
    mat4* xmo = NULL;
    bool* hair_moves = NULL;
    ec.sub_tau = sub_tau;
    float sfps = s->fps > 0.0f ? s->fps : 24.0f;
    if (vel_extra && motion_obj) {
        int K0 = mot->steps;
        inst_mo = malloc(sizeof(int) * ((size_t)ninst + 1));
        inst_rec = malloc(sizeof(int) * ((size_t)ninst + 1));
        xmo = malloc(sizeof(mat4) * ((size_t)ninst + 1) * (size_t)K0);
        hair_moves = calloc((size_t)hair.count + 1, sizeof *hair_moves);
        if (!inst_mo || !inst_rec || !xmo || !hair_moves) {
            free(inst_mo), free(inst_rec), free(xmo), free(hair_moves);
            inst_mo = inst_rec = NULL, xmo = NULL, hair_moves = NULL;
        }
        for (int k = 0; inst_mo && k < ninst; k++) {
            inst_mo[k] = -1;
            mat4 xs[MB_MAX_STEPS];
            bool moves = false;
            if (inst[k].particle && !inst[k].mesh) {
                vec3 v = v3(inst[k].info[KINFO_PART_VELOCITY], inst[k].info[KINFO_PART_VELOCITY + 1], inst[k].info[KINFO_PART_VELOCITY + 2]);
                moves = v3_len(v) > 1e-6f;
                for (int st = 0; moves && st < K0; st++)
                    xs[st] = mat4_mul(mat4_translate(v3_scale(v, (mot->frames[st] - (float)s->frame_current) / sfps)), inst[k].m);
            } else if (!inst[k].particle && !inst[k].mesh && inst[k].owner1 > 0 && inst[k].owner1 <= nobj) {
                int E = inst[k].owner1 - 1, O = inst[k].object;
                mat4 ei, oi;
                moves = ((mot->kind[E] | mot->kind[O]) & MOT_XFORM) && mat4_inverse(object_matrix(&s->objects[E]), &ei) &&
                        mat4_inverse(object_matrix(&s->objects[O]), &oi);
                for (int st = 0; moves && st < K0; st++) // m = E * (the collection's part) * O: each end at the step
                    xs[st] = mat4_mul(mat4_mul(mat4_mul(mot->m[(size_t)E * K0 + st], ei), inst[k].m), mat4_mul(oi, mot->m[(size_t)O * K0 + st]));
            }
            if (!moves) continue;
            inst_mo[k] = nmo_obj + nxmo;
            memcpy(xmo + (size_t)nxmo * K0, xs, sizeof(mat4) * (size_t)K0);
            nxmo++;
        }
        bool any_hair = false;
        for (int k = 0; hair_moves && mot->hair && k < hair.count; k++) {
            hair_moves[k] = hair.o[k].strands && hair.o[k].tris && hair_step_moves(s, mot, &hair, k);
            any_hair = any_hair || hair_moves[k];
        }
        nmo = nmo_obj + nxmo;
        if (any_hair) mo_world = nmo++, any_deform = true;
    }
    ec.mb_stride = KMT_POS + 9 * (any_deform ? mot->steps : 1);
    for (int it = 0; it < nobj + ninst; it++) {
        int i = it < nobj ? it : inst[it - nobj].object;
        const ParticleInstance* pin = it >= nobj && inst[it - nobj].particle ? &inst[it - nobj] : NULL;
        int info_rec = -1; // its Particle Info record (every particle instance has one, in order)
        if (pin) {
            info_rec = (int)(hair_info_floats + sphere_info_floats + inst_info_at);
            inst_info_at += KINFO_PART_SIZE_REC;
        }
        const Object* o = &s->objects[i];
        const Mesh* m = it < nobj ? (o->visible ? rmesh[i] : NULL) : inst[it - nobj].mesh ? inst[it - nobj].mesh : object_eval_mesh(s, o);
        if (!m || (it < nobj && motion_obj && motion_obj[i] >= 0)) continue;
        if (it >= nobj && inst_mo) { // S35: an instance that moves is written with the moving triangles, below
            inst_rec[it - nobj] = info_rec;
            if (inst_mo[it - nobj] >= 0) continue;
        }
        if (it < nobj) task_step(0.4f + 0.55f * (float)i / (float)nobj);
        ec.pin = pin;
        ec.info_rec = info_rec;
        mat4 model = it < nobj ? object_matrix(o) : inst[it - nobj].m;
        if (pin && !pin->mesh && sub_tau != 0.0f) // S35, the Real-Time engine's sub-frame: the particle along its velocity
            model = mat4_mul(mat4_translate(v3_scale(v3(pin->info[KINFO_PART_VELOCITY], pin->info[KINFO_PART_VELOCITY + 1],
                                                        pin->info[KINFO_PART_VELOCITY + 2]), sub_tau)), model);
        emit_mesh(&ec, i, m, model, -1);
        ec.pin = NULL;
    }
    // Volume objects: a box around their active voxels, of their material (only its volume: a volume object without one
    // shows nothing, as in Blender); the material varies in space by the grids
    for (int v = 0; v < vols.count; v++) {
        const RenderVolumeObject* rv = &vols.obj[v];
        const Object* o = &s->objects[rv->object];
        int kmat = object_material(o, 0);
        if (kmat < 0 || kmat >= s->material_count) {
            kmat = s->material_count + rv->object;
            if (!mat_used[kmat]) svm_default_volume(kmats + kmat * KMAT_SIZE);
        }
        float* rec = kmat < s->material_count ? comp[kmat].kmat : kmats + kmat * KMAT_SIZE;
        int mf = kget_int(rec, KMAT_FLAGS);
        if (!(mf & KMAT_FLAG_VOLUME)) continue;
        kput_int(rec, KMAT_FLAGS, mf | KMAT_FLAG_VOLUME_HETERO);
        mat_used[kmat] = true;
        vec3 box[36];
        render_volume_box(rv, object_matrix(o), box);
        for (int t = 0; t < 12; t++) {
            vec3* p = &box[t * 3];
            vec3 fn = v3_norm(v3_cross(v3_sub(p[1], p[0]), v3_sub(p[2], p[0])));
            uint32_t ti = out->ntris++;
            float* pv = out->verts + (size_t)ti * 9;
            float* a = out->tri_attr + (size_t)ti * RENDER_TRI_ATTR;
            for (int c = 0; c < 3; c++) {
                kput3(pv, c * 3, p[c]);
                kput3(a, c * 3, fn);
                a[9 + c * 2] = a[10 + c * 2] = 0.0f;
            }
            kput_int(a, 15, kmat);
            kput_int(a, 16, rv->object);
            kput_int(a, 17, -1);
        }
    }
    // Hair: ribbons facing the camera and scattered objects (never lights); the strands' info records go after the node
    // programs (KD_INFO_OFFSET), then the spheres'
    float* hair_info = hair_info_floats ? malloc(sizeof(float) * hair_info_floats) : NULL;
    {
        uint32_t info_at = 0;
        for (int k = 0; k < hair.count; k++) {
            HairRenderObj* ho = &hair.o[k];
            ho->info_first = info_at;
            if (ho->info && hair_info) memcpy(hair_info + info_at, ho->info, sizeof(float) * ho->strands * KINFO_HAIR_SIZE);
            info_at += ho->info ? ho->strands * KINFO_HAIR_SIZE : 0;
        }
        for (int k = 0; k < hair.count; k++) {
            if (!hair.o[k].tris || (hair_moves && hair_moves[k])) continue; // (S35: the moving ones with the moving triangles)
            hair_render_emit(s, &hair, k, &cam, out->verts, out->tri_attr, out->ntris, hair_material, &hm);
            out->ntris += hair.o[k].tris;
            ec.any_smooth = true;
        }
    }
    // Grass: the blades as hair primitives (info records after the instances' ones), each field with its material (the
    // scene's named one, or one made from its colors: a variant after the hair's and the World's record)
    uint32_t grass_info_floats = grr.info_floats;
    float* grass_info = grass_info_floats ? calloc(grass_info_floats, sizeof(float)) : NULL;
    SvmCompiled* gvar = calloc((size_t)grr.count + 1, sizeof *gvar); // + the rain's drops
    int ngvar = 0;
    if (grass_info_floats && (!grass_info || !gvar)) grass_info_floats = 0;
    for (int k = 0, info_at = 0; grass_info_floats && k < grr.count; k++) {
        NodeTree* gt = NULL;
        int kmat = grass_render_material(s, &grr, k, &gt);
        if (kmat >= 0) {
            mat_used[kmat] = true;
        } else if (gt) {
            svm_compile_material_ex(gt, &gvar[ngvar], true, image_table_id, &images);
            kmat = nmats + hm.nvar + (world_rec ? 1 : 0) + ngvar++;
            free(gt);
        } else {
            kmat = s->material_count + grr.fl[k].object;
            if (!mat_used[kmat]) svm_default_surface(s->objects[grr.fl[k].object].color, kmats + kmat * KMAT_SIZE);
            mat_used[kmat] = true;
        }
        uint32_t first_rec = hair_info_floats + sphere_info_floats + inst_info_floats + (uint32_t)info_at;
        grass_render_emit(s, &grr, k, out->verts, out->tri_attr, out->ntris, kmat, grass_info + info_at, first_rec);
        out->ntris += grr.fl[k].tris;
        info_at += (int)(grr.fl[k].blades * KINFO_HAIR_SIZE);
        ec.any_smooth = true;
    }
    if (rain_tris > 0 && gvar) { // the drops, with their water material (a variant after the grass')
        NodeTree* rtree = rain_render_material(s);
        if (rtree) {
            rain_context_clear(); // the drops themselves don't get the "wet every material" coat
            svm_compile_material_ex(rtree, &gvar[ngvar], true, image_table_id, &images);
            rain_context_set(s);
            int kmat = nmats + hm.nvar + (world_rec ? 1 : 0) + ngvar++;
            free(rtree);
            rain_render_emit(s, &cam, rain_drops, out->verts, out->tri_attr, out->ntris, kmat, 0, rain_tris);
            out->ntris += (uint32_t)rain_tris;
        }
    }
    grass_render_free(&grr);
    // The moving objects (motion blur): their triangles last, each with its record (kernel_motion.h)
    out->mb_first = out->ntris;
    if (nmo > 0) {
        if (out->ntris == 0 && mot->blur) { // the static triangles are never empty (the GPU's level): a degenerate one
            memset(out->verts, 0, sizeof(float) * 9);
            kput_int(out->tri_attr, 15, 0);
            kput_int(out->tri_attr, 16, 0);
            kput_int(out->tri_attr, 17, -1);
            out->ntris = out->mb_first = 1;
        }
        mo_first = calloc((size_t)nmo, sizeof *mo_first);
        mo_count = calloc((size_t)nmo, sizeof *mo_count);
        for (int i = 0; i < nobj; i++) {
            int mo = motion_obj[i];
            if (mo < 0) continue;
            uint32_t first = out->ntris;
            emit_mesh(&ec, i, rmesh[i], object_matrix(&s->objects[i]), mo);
            bool deform = (mot->kind[i] & MOT_DEFORM) && mot->co[i] && mot->vcount[i] == rmesh[i]->vert_count;
            if (mo_first && mo_count && !deform) { // rigid: traced in its space (kernel_motion.h: mb_object_ray)
                mo_first[mo] = (int)first;
                mo_count[mo] = (int)(out->ntris - first);
            }
        }
        // S35: the hair that moves, its ribbons at every step (world positions: the motion object stays still)
        for (int k = 0; mo_world >= 0 && k < hair.count; k++) {
            if (!hair_moves[k]) continue;
            uint32_t first = out->ntris, nt = hair.o[k].tris;
            size_t need = (size_t)nt * (size_t)ec.mb_stride;
            if (ec.mb_rec_n + need > ec.mb_rec_cap) {
                size_t cap = ec.mb_rec_cap ? ec.mb_rec_cap * 2 : 4096;
                while (cap < ec.mb_rec_n + need) cap *= 2;
                float* nr = realloc(ec.mb_rec, sizeof(float) * cap);
                if (!nr) { // without memory it shows nothing (the static part is already written)
                    hair_moves[k] = false;
                    continue;
                }
                ec.mb_rec = nr;
                ec.mb_rec_cap = cap;
            }
            hair_render_emit(s, &hair, k, &cam, out->verts, out->tri_attr, first, hair_material, &hm);
            float* base = ec.mb_rec + ec.mb_rec_n;
            memset(base, 0, sizeof(float) * need);
            for (int st = 0; st < mot->steps; st++) {
                float* sv = hair_step_verts(s, mot, st, k, &cam, hair_material, &hm);
                for (uint32_t t = 0; t < nt; t++)
                    memcpy(base + (size_t)t * ec.mb_stride + KMT_POS + st * 9, (sv ? sv : out->verts + (size_t)first * 9) + (size_t)t * 9,
                           sizeof(float) * 9);
                free(sv);
            }
            for (uint32_t t = 0; t < nt; t++) {
                float* mr = base + (size_t)t * ec.mb_stride;
                kput_int(mr, KMT_OBJECT, mo_world);
                kput_int(mr, KMT_DEFORM, 1);
                memcpy(mr + KMT_NORMALS, out->tri_attr + (size_t)(first + t) * RENDER_TRI_ATTR, sizeof(float) * 9);
            }
            ec.mb_rec_n += need;
            out->ntris += nt;
            ec.any_smooth = true;
        }
        // S35: the instances that move, each a rigid motion object
        for (int k = 0; inst_mo && mo_first && mo_count && k < ninst; k++) {
            int mo = inst_mo[k];
            if (mo < 0) continue;
            const Mesh* m = object_eval_mesh(s, &s->objects[inst[k].object]);
            if (!m) continue;
            uint32_t first = out->ntris;
            ec.pin = inst[k].particle ? &inst[k] : NULL;
            ec.info_rec = inst_rec[k];
            ec.rigid_only = true;
            emit_mesh(&ec, inst[k].object, m, inst[k].m, mo);
            ec.rigid_only = false;
            ec.pin = NULL;
            mo_first[mo] = (int)first;
            mo_count[mo] = (int)(out->ntris - first);
        }
    }
    hair_render_free(&hair);
    out->mb_count = out->ntris - out->mb_first;
    render_attrs_end_compile(&attrs);
    // without memory the strands' records stay zeros (kfloats is cleared), the offsets of the others hold

    // Spheres (Halo particles) after the triangles: center and radius in the triangle record, material and object in the
    // attributes. A scene of spheres alone gets one degenerate triangle first (the GPU's triangle level is never empty,
    // and both renderers then count the same primitives).
    if (sp && sp->count) {
        if (out->ntris == 0) {
            memset(out->verts, 0, sizeof(float) * 9);
            kput_int(out->tri_attr, 15, 0);
            kput_int(out->tri_attr, 16, 0);
            kput_int(out->tri_attr, 17, -1);
            out->ntris = 1;
        }
        for (int k = 0; k < sp->count; k++) {
            uint32_t pi = out->ntris + (uint32_t)k;
            float* pv = out->verts + (size_t)pi * 9;
            float* a = out->tri_attr + (size_t)pi * RENDER_TRI_ATTR;
            memset(pv, 0, sizeof(float) * 9);
            memcpy(pv, sp->data + (size_t)k * 4, sizeof(float) * 4);
            if (sp->info && (vel_extra || sub_tau != 0.0f)) { // S35: its velocity (Particle Info's, m/s)
                const float* pvel = sp->info + (size_t)k * KINFO_PART_SIZE_REC + KINFO_PART_VELOCITY;
                if (vel_extra) memcpy(pv + 4, pvel, sizeof(float) * 3); // the kernel places it at the path's time
                else
                    for (int a = 0; a < 3; a++) pv[a] += pvel[a] * sub_tau; // the Real-Time engine's sub-frame
            }
            int ob = sp->object[k] >= 0 && sp->object[k] < nobj ? sp->object[k] : 0;
            int kmat = sp->material[k];
            if (kmat == PART_MAT_PARTICLE_COLOR) {
                kmat = pvar;
                if (!mat_used[kmat]) svm_compile_material_particle_color(s->objects[ob].color, &pcol);
            } else if (kmat < 0 || kmat >= s->material_count) {
                kmat = s->material_count + ob;
                if (!mat_used[kmat]) svm_default_surface(s->objects[ob].color, kmats + kmat * KMAT_SIZE);
            }
            mat_used[kmat] = true;
            if (mat_part) mat_part[kmat] = true;
            kput_int(a, 15, kmat);
            kput_int(a, 16, ob);
            kput_int(a, 17, -1);
            kput_int(a, 18, sp->info ? (int)(hair_info_floats + (uint32_t)k * KINFO_PART_SIZE_REC) : -1);
            kput_int(a, 19, KPRIM_PARTICLE);
        }
        out->nspheres = (uint32_t)sp->count;
    }

    // Layout: [ fixed | materials | lights | light CDF | objects | images | node programs ].
    int nlights = nlamps + ec.ntri_lights + (world_light ? 1 : 0); // the background light last
    int world_mat = world_rec ? nmats + hm.nvar : -1;  // the World's record after the materials
    uint32_t mat_off = KFLOATS_FIXED, light_off = mat_off + (uint32_t)(nmats + hm.nvar + (world_rec ? 1 : 0) + ngvar) * KMAT_SIZE;
    // the light tree after the CDF (kernel_lighttree.h; Render > Light Tree, with 2 lights or more)
    // (TLENDER_NO_LIGHT_TREE=1: off everywhere, the A/B of the benchmarks)
    // From 8 lights on: with fewer (the bench-heavy's 3 lamps and the World) it cost 20% of the time and gained nothing.
    uint32_t tree_floats = rs->light_tree && nlights >= RENDER_LIGHT_TREE_MIN && !getenv("TLENDER_NO_LIGHT_TREE")
                               ? render_light_tree_floats(nlights)
                               : 0;
    uint32_t cdf_off = light_off + (uint32_t)nlights * KL_SIZE, tree_off = cdf_off + (uint32_t)nlights + 1;
    uint32_t obj_off = tree_off + tree_floats;
    uint32_t img_off = obj_off + (uint32_t)(nobj ? nobj : 1) * KOBJ_SIZE;
    int tile_recs = 0; // UDIM tile records, after the image records
    out->ntex = 0;
    for (int i = 0; i < images.n; i++) {
        const TlImage* im = images.img[i];
        if (im->tile_count == 0) out->ntex += image_kernel_words(im);
        for (int k = 0; k < im->tile_count; k++)
            if (im->tile[k] && im->tile[k]->texels) {
                out->ntex += image_kernel_words(im->tile[k]);
                tile_recs++;
            }
    }
    uint32_t prog_off = img_off + (uint32_t)(images.n + tile_recs) * KIMG_SIZE;
    for (int v = 0; v < hm.nvar; v++) prog_size += svm_compiled_size(&hm.var[v]);
    for (int v = 0; v < ngvar; v++) prog_size += svm_compiled_size(&gvar[v]);
    if (mat_used[pvar]) prog_size += svm_compiled_size(&pcol);
    uint32_t info_off = prog_off + (uint32_t)prog_size;
    uint32_t grid_off = info_off + hair_info_floats + sphere_info_floats + inst_info_floats + grass_info_floats;
    uint32_t attr_off = grid_off + vols.floats;
    uint32_t map_off = attr_off + render_attrs_floats(&attrs, out->ntris);
    // Motion blur (kernel_motion.h): the moving objects' transforms, the moving triangles' records, the camera at every
    // step, the shutter curve's table
    int K = mot ? mot->steps : 0;
    float shutter_table[SHUTTER_TABLE_SIZE];
    bool shutter = K && mot->blur && !mot->rolling_only && render_motion_shutter_table(rs->mb_curve, shutter_table);
    bool cam_moves = K && mot->cam_moves && !cam_override;
    uint32_t mo_off = map_off + (uint32_t)map_floats;
    uint32_t mt_off = mo_off + (uint32_t)(nmo * K * KMO_SIZE);
    uint32_t mc_off = mt_off + (uint32_t)ec.mb_rec_n;
    uint32_t ms_off = mc_off + (cam_moves ? (uint32_t)(K * KMC_SIZE) : 0);
    uint32_t lt_off = ms_off + (shutter ? SHUTTER_TABLE_SIZE : 0); // the lights' IES tables
    uint32_t rain_off = lt_off + (uint32_t)rl.floats; // the rain's block
    uint32_t fog_off = rain_off + (uint32_t)rain_floats; // volumetric fog and the lamps' volumetric records (render_fog.c)
    out->nkfloats = fog_off + (uint32_t)render_fog_floats(s, &rl);
    out->kfloats = calloc(out->nkfloats, sizeof(float));
    out->tex = calloc(out->ntex ? out->ntex : 4, sizeof(uint32_t)); // 16 bytes at least: the real time engine uploads that much
    if (!out->kfloats || !out->tex || out->ntex > 0x7FFFFFFF) {
        svm_compiled_free(&wcomp);
        for (int v = 0; v < hm.nvar; v++) svm_compiled_free(&hm.var[v]);
        for (int v = 0; v < ngvar; v++) svm_compiled_free(&gvar[v]);
        free(gvar);
        free(grass_info);
        free(hm.var);
        free(hm.var_src);
        free(layered);
        svm_compiled_free(&pcol);
        free(mat_part);
        free(hair_info);
        render_lights_free(&rl);
        free(motion_obj);
        free(mo_first);
        free(mo_count);
        free(ec.mb_rec);
        free(inst_mo), free(inst_rec), free(xmo), free(hair_moves);
        render_attrs_free(&attrs);
        build_fail(out, comp, ncomp, kmats, mat_used, err, err_cap,
                   out->ntex > 0x7FFFFFFF ? N_("Imagens grandes demais para a renderização.") : N_("Memória insuficiente para a cena."));
        return false;
    }
    float* f = out->kfloats;
    memcpy(f, render_tables(), sizeof(float) * LUT_SIZE);
    float* kd = f + KD_OFFSET;

    render_pack_camera(kd, &cam);
    kput3(kd, KD_WORLD, v3(world_rgb[0], world_rgb[1], world_rgb[2]));
    kput_int(kd, KD_WORLD_MAT, world_prog ? world_mat : -1);
    kput_int(kd, KD_WORLD_LIGHT, world_light ? nlights - 1 : -1);
    kput_int(kd, KD_WORLD_MAP, map_w ? (int)map_off : -1);
    kput_int(kd, KD_WORLD_MAP_W, map_w);
    kput_int(kd, KD_WORLD_MAP_H, map_h);
    int bounces[6] = { rs->max_bounces, rs->diffuse_bounces, rs->glossy_bounces, rs->transmission_bounces,
                       rs->volume_bounces, rs->transparent_bounces };
    for (int k = 0; k < 6; k++) kput_int(kd, KD_MAX_BOUNCE + k, bounces[k] >= 0 ? bounces[k] : 0);
    kd[KD_CLAMP_DIRECT] = 0.0f;    // Cycles defaults: off
    kd[KD_CLAMP_INDIRECT] = getenv("TLENDER_NO_CLAMP") ? 0.0f : 10.0f; // and 10 (the tests' bias checks: off)
    kd[KD_VOL_STEP] = rs->volume_step > 1e-4f ? rs->volume_step : 1e-4f;
    if (vols.min_voxel > 0.0f && vols.min_voxel < kd[KD_VOL_STEP]) kd[KD_VOL_STEP] = vols.min_voxel; // grids: a voxel per step
    kput_int(kd, KD_VOL_MAX_STEPS, rs->volume_max_steps > 0 ? rs->volume_max_steps : 1);
    kput_int(kd, KD_NUM_MATERIALS, nmats + hm.nvar + (world_rec ? 1 : 0) + ngvar);
    kput_int(kd, KD_NUM_LIGHTS, nlights);
    kput_int(kd, KD_NUM_LAMPS, nlamps);
    kput_int(kd, KD_NUM_IMAGES, images.n);
    kput_int(kd, KD_IMAGE_OFFSET, (int)img_off);
    size_t tex_at = 0;
    uint32_t tile_at = img_off + (uint32_t)images.n * KIMG_SIZE;
    for (int i = 0; i < images.n; i++) {
        const TlImage* im = images.img[i];
        float* rec = f + img_off + i * KIMG_SIZE;
        if (im->tile_count > 0) { // UDIM: its readable tiles, each one a record of its own
            int n = 0;
            kput_int(rec, KIMG_OFFSET, (int)tile_at);
            for (int k = 0; k < im->tile_count; k++) {
                const TlImage* t = im->tile[k];
                if (!t || !t->texels) continue; // a missing tile reads magenta, like a tile that is not there
                float* tr = f + tile_at;
                kput_int(tr, KIMG_OFFSET, (int)tex_at);
                kput_int(tr, KIMG_WIDTH, t->width);
                kput_int(tr, KIMG_HEIGHT, t->height);
                kput_int(tr, KIMG_TILES, im->tile_number[k]);
                int fmt;
                const uint32_t* src = image_kernel_texels(t, (ImageTexels)images.kind[i], &fmt);
                kput_int(tr, KIMG_FORMAT, fmt);
                memcpy(out->tex + tex_at, src, sizeof(uint32_t) * image_kernel_words(t));
                tex_at += image_kernel_words(t);
                tile_at += KIMG_SIZE;
                n++;
            }
            kput_int(rec, KIMG_TILES, n);
            continue;
        }
        kput_int(rec, KIMG_OFFSET, (int)tex_at);
        kput_int(rec, KIMG_WIDTH, im->width);
        kput_int(rec, KIMG_HEIGHT, im->height);
        int fmt;
        const uint32_t* src = image_kernel_texels(im, (ImageTexels)images.kind[i], &fmt);
        kput_int(rec, KIMG_FORMAT, fmt);
        memcpy(out->tex + tex_at, src, sizeof(uint32_t) * image_kernel_words(im));
        tex_at += image_kernel_words(im);
    }
    kput_int(kd, KD_NUM_OBJECTS, nobj);
    kput_int(kd, KD_MAT_OFFSET, (int)mat_off);
    kput_int(kd, KD_LIGHT_OFFSET, (int)light_off);
    kput_int(kd, KD_CDF_OFFSET, (int)cdf_off);
    kput_int(kd, KD_OBJ_OFFSET, (int)obj_off);
    render_pixel_filter_table(f + FILTER_TABLE_OFFSET, rs->filter_type, rs->filter_width); // both engines

    // The incremental update's record (render_patch_apply): filled while the parts are written
    RenderPatch* pt = patchable ? calloc(1, sizeof *pt) : NULL;
    if (pt) {
        pt->prog_at = calloc((size_t)(ncomp ? ncomp : 1), sizeof(int));
        pt->prog_size = calloc((size_t)(ncomp ? ncomp : 1), sizeof(int));
        pt->power = calloc((size_t)nlights + 1, sizeof(float));
        pt->light_mat = malloc(sizeof(int) * ((size_t)nlights + 1));
        pt->light_obj = malloc(sizeof(int) * ((size_t)nlights + 1));
        if (!pt->prog_at || !pt->prog_size || !pt->power || !pt->light_mat || !pt->light_obj) {
            render_patch_free(pt);
            pt = NULL;
        }
    }
    // Materials and their node programs.
    uint32_t at = prog_off;
    out->node_groups = 0;
    for (int i = 0; i < ncomp; i++) {
        if (pt) {
            pt->prog_at[i] = (int)at;
            pt->prog_size[i] = svm_compiled_size(&comp[i]);
        }
        svm_compiled_emit(&comp[i], f, (int)at, f + mat_off + i * KMAT_SIZE);
        if (svm_compiled_size(&comp[i]) > 0) out->node_groups |= comp[i].node_groups;
        at += (uint32_t)svm_compiled_size(&comp[i]);
    }
    for (int k = s->material_count; k < nmats; k++)
        if (mat_used[k] && k != pvar) memcpy(f + mat_off + k * KMAT_SIZE, kmats + k * KMAT_SIZE, sizeof(float) * KMAT_SIZE);
    if (mat_used[pvar]) { // the particle color default
        svm_compiled_emit(&pcol, f, (int)at, f + mat_off + pvar * KMAT_SIZE);
        out->node_groups |= pcol.node_groups;
        at += (uint32_t)svm_compiled_size(&pcol);
    }
    for (int v = 0; v < hm.nvar; v++) { // the hair's surface color variants
        svm_compiled_emit(&hm.var[v], f, (int)at, f + mat_off + (nmats + v) * KMAT_SIZE);
        out->node_groups |= hm.var[v].node_groups;
        at += (uint32_t)svm_compiled_size(&hm.var[v]);
    }
    if (world_rec) { // the World's record
        svm_compiled_emit(&wcomp, f, (int)at, f + mat_off + world_mat * KMAT_SIZE);
        out->node_groups |= wcomp.node_groups; // its interpreter cases too (KERNEL_NODE_GROUPS)
        at += (uint32_t)svm_compiled_size(&wcomp);
    }
    for (int v = 0; v < ngvar; v++) { // the grass fields' own materials
        svm_compiled_emit(&gvar[v], f, (int)at, f + mat_off + (nmats + hm.nvar + (world_rec ? 1 : 0) + v) * KMAT_SIZE);
        out->node_groups |= gvar[v].node_groups;
        at += (uint32_t)svm_compiled_size(&gvar[v]);
    }
    // Info records: the strands', then the spheres'
    kput_int(kd, KD_INFO_OFFSET, (int)info_off);
    if (hair_info) memcpy(f + info_off, hair_info, sizeof(float) * hair_info_floats);
    if (sphere_info_floats) memcpy(f + info_off + hair_info_floats, sp->info, sizeof(float) * sphere_info_floats);
    for (int k = 0, at_i = 0; k < ninst; k++) // the instanced meshes' (in the order their triangles took them)
        if (inst[k].particle) {
            memcpy(f + info_off + hair_info_floats + sphere_info_floats + at_i, inst[k].info, sizeof(float) * KINFO_PART_SIZE_REC);
            at_i += KINFO_PART_SIZE_REC;
        }
    if (grass_info_floats)
        memcpy(f + info_off + hair_info_floats + sphere_info_floats + inst_info_floats, grass_info, sizeof(float) * grass_info_floats);
    // The volume objects' grids (kernel_grid.h)
    render_volumes_emit(&vols, f, grid_off);
    kput_int(kd, KD_NUM_GRIDS, vols.grids);
    kput_int(kd, KD_GRID_OFFSET, (int)grid_off);
    for (int v = 0; v < vols.count; v++) {
        float* g = f + obj_off + vols.obj[v].object * KOBJ_SIZE;
        kput_int(g, KOBJ_GRIDS, vols.obj[v].first_grid);
        kput_int(g, KOBJ_NGRIDS, vols.obj[v].grid_count);
    }
    kput_int(kd, KD_ATTR_OFFSET, (int)attr_off);
    kput_int(kd, KD_RAIN_DATA, raining ? (int)rain_off : 0);
    if (raining) rain_kernel_data(s, f + rain_off);
    kd[KD_SCENE_TIME] = (float)(s->frame_current - 1) / (s->fps > 0.0f ? s->fps : 24.0f);
    render_attrs_write(&attrs, f, attr_off, out->ntris);
    render_attrs_free(&attrs);
    // the world volume: the World tree's Volume, else (no tree) the material of RenderSettings.world_volume
    int wv = wt ? (world_volume ? world_mat : -1) : rs->world_volume;
    if (wv < 0 || (!wt && wv >= s->material_count) || !(kget_int(f + mat_off + wv * KMAT_SIZE, KMAT_FLAGS) & KMAT_FLAG_VOLUME))
        wv = -1;
    kput_int(kd, KD_WORLD_VOLUME, wv);
    int flags = wv >= 0 ? KD_FLAG_VOLUMES : 0;
    for (int k = 0; k < nmats + hm.nvar + (world_rec ? 1 : 0) + ngvar; k++)
        if (k >= nmats || mat_used[k]) {
            int mf = kget_int(f + mat_off + k * KMAT_SIZE, KMAT_FLAGS);
            if ((mf & KMAT_FLAG_SHADOW_PASS) && k != world_mat) flags |= KD_FLAG_TRANSPARENT_SHADOWS;
            if (mf & KMAT_FLAG_VOLUME) flags |= KD_FLAG_VOLUMES;
            if (mf & KMAT_FLAG_HAIR) flags |= KD_FLAG_HAIR;
            if (mf & KMAT_FLAG_SSS) flags |= KD_FLAG_SSS;
            if ((mf & KMAT_FLAG_EMIT_SHADOWED) && k != world_mat) flags |= KD_FLAG_EMIT_SHADOWED; // a key plane's footage
            const float* rec = f + mat_off + k * KMAT_SIZE;
            if (kget_int(rec, KMAT_SVM_SURFACE) >= 0 || kget_int(rec, KMAT_SVM_VOLUME) >= 0) flags |= KD_FLAG_SVM;
            // the shading sites a program reaches (SVMG_SHADOW, SVMG_EMIT: kernel_svm_types.h)
            if (kget_int(rec, KMAT_SVM_SURFACE) >= 0 && k != world_mat) {
                if (mf & KMAT_FLAG_SHADOW_PASS) out->node_groups |= SVMG_SHADOW;
                if (mf & KMAT_FLAG_EMISSIVE) out->node_groups |= SVMG_EMIT;
            }
        }
    // The hair feature also turns on the primitives' info records (KTriangle.info/kind): hair ribbons always, particle
    // spheres when a used material reads Particle Info
    if (hair_info_floats || grass_info_floats) flags |= KD_FLAG_HAIR;
    // spheres and instanced meshes when a used material reads Particle Info (or Object Info: the particle's color)
    for (int k = 0; (sphere_info_floats || inst_info_floats) && !(flags & KD_FLAG_HAIR) && k < s->material_count; k++) {
        const NodeTree* t = mat_used[k] ? s->materials[k].tree : NULL;
        const ShGroup* used[64]; // the nodes inside the node groups too
        int nused = t ? shgroup_used(t, used, 64) : 0;
        for (int u = -1; t && u < nused; u++) {
            const NodeTree* in = u < 0 ? t : used[u]->tree;
            for (int n = 0; n < in->node_count; n++)
                if (in->nodes[n].type == NODE_PARTICLE_INFO || in->nodes[n].type == NODE_HAIR_INFO ||
                    (in->nodes[n].type == NODE_OBJECT_INFO && mat_part && mat_part[k]))
                    flags |= KD_FLAG_HAIR;
        }
    }
    if (mat_used[pvar]) flags |= KD_FLAG_HAIR; // the particle color default reads Particle Info
    svm_compiled_free(&pcol);
    free(mat_part);
    for (int v = 0; v < hm.nvar; v++) svm_compiled_free(&hm.var[v]);
    free(hm.var);
    for (int v = 0; v < ngvar; v++) svm_compiled_free(&gvar[v]);
    free(gvar);
    free(grass_info);
    free(hm.var_src);
    free(layered);
    free(hair_info);
    if (ec.any_smooth) flags |= KD_FLAG_SMOOTH;
    if (out->nspheres) flags |= KD_FLAG_SPHERES;
    if (rs->film_transparent) flags |= KD_FLAG_FILM_TRANSPARENT;
    kput_int(kd, KD_FLAGS, flags);
    kput_int(kd, KD_NUM_TRIS, (int)out->ntris);

    // Motion blur (kernel_motion.h)
    kput_int(kd, KD_MB_STEPS, K);
    kput_int(kd, KD_MB_FIRST, (int)out->mb_first);
    kput_int(kd, KD_MB_COUNT, K ? (int)out->mb_count : 0);
    kput_int(kd, KD_MB_TRI_OFFSET, (int)mt_off);
    kput_int(kd, KD_MB_TRI_STRIDE, ec.mb_stride);
    kput_int(kd, KD_MB_OBJ_OFFSET, (int)mo_off);
    kput_int(kd, KD_MB_CAM_OFFSET, cam_moves ? (int)mc_off : -1);
    kput_int(kd, KD_MB_SHUTTER_OFFSET, shutter ? (int)ms_off : -1);
    kd[KD_MB_ROLLING] = K && mot->blur && rs->mb_rolling == MB_ROLLING_TOP ? clampf(rs->mb_rolling_duration, 0.0f, 1.0f) : -1.0f;
    int roll_bits = 0; // R5: the footage's rolling shutter alone: duration 0 (a line is read in an instant), its axis
    if (K && mot->rolling_only) {
        kd[KD_MB_ROLLING] = 0.0f;
        int ax = rs->rolling_axis;
        roll_bits = (ax == ROLL_COLS_LEFT || ax == ROLL_COLS_RIGHT ? KD_MB_ROLL_COLUMNS : 0) |
                    (ax == ROLL_ROWS_BOTTOM || ax == ROLL_COLS_RIGHT ? KD_MB_ROLL_REVERSE : 0);
    }
    // the Vector pass only without motion blur, as Cycles' (a blurred pixel sees the object part of the time)
    kput_int(kd, KD_MB_FLAGS, (K && mot->blur ? KD_MB_BLUR : 0) | (K && !mot->blur && rs->pass_vector ? KD_MB_VECTOR : 0) | roll_bits);
    out->mb_blur = K && mot->blur && out->mb_count > 0;
    out->mb_segments = K ? K - 1 : 0;
    out->mb_vector_frames = K ? mot->interval : 0.0f;
    for (int i = 0; motion_obj && i < nobj; i++) {
        if (motion_obj[i] < 0) continue;
        for (int k = 0; k < K; k++)
            render_motion_decompose(mot->m[(size_t)i * K + k], f + mo_off + (motion_obj[i] * K + k) * KMO_SIZE);
    }
    for (int x = 0; x < nxmo; x++) // S35: the moving instances', then the still one of the hair
        for (int k = 0; k < K; k++) render_motion_decompose(xmo[(size_t)x * K + k], f + mo_off + ((nmo_obj + x) * K + k) * KMO_SIZE);
    for (int k = 0; mo_world >= 0 && k < K; k++) render_motion_decompose(mat4_identity(), f + mo_off + (mo_world * K + k) * KMO_SIZE);
    out->mb_vel_base = vel_extra ? (mot->frames[0] - (float)s->frame_current) / sfps : sub_tau;
    out->mb_vel_span = vel_extra ? mot->interval / sfps : 0.0f;
    kd[KD_MB_VEL_BASE] = out->mb_vel_base;
    kd[KD_MB_VEL_SPAN] = out->mb_vel_span;
    free(inst_mo), free(inst_rec), free(xmo), free(hair_moves);
    if (ec.mb_rec_n) memcpy(f + mt_off, ec.mb_rec, sizeof(float) * ec.mb_rec_n);
    // Rigid motion objects: their triangles' range and bounds in their space, and where the GPU puts them in its rigid
    // level (side by side along x, apart, so a ray inside one's bounds only meets its triangles)
    float shift_x = 0.0f;
    for (int mo = 0; mo_count && mo < nmo; mo++) {
        if (mo_count[mo] <= 0) continue;
        vec3 lo = v3(1e30f, 1e30f, 1e30f), hi = v3(-1e30f, -1e30f, -1e30f);
        for (int t = mo_first[mo]; t < mo_first[mo] + mo_count[mo]; t++) {
            const float* r = ec.mb_rec + (size_t)(t - (int)out->mb_first) * (size_t)ec.mb_stride + KMT_POS;
            for (int c = 0; c < 3; c++) {
                lo = vmin(lo, v3(r[c * 3], r[c * 3 + 1], r[c * 3 + 2]));
                hi = vmax(hi, v3(r[c * 3], r[c * 3 + 1], r[c * 3 + 2]));
            }
        }
        vec3 pad = v3_add(v3_scale(v3_sub(hi, lo), 1e-4f), v3(1e-6f, 1e-6f, 1e-6f));
        lo = v3_sub(lo, pad);
        hi = v3_add(hi, pad);
        vec3 shift = v3(shift_x - lo.x, 0.0f, 0.0f);
        shift_x += (hi.x - lo.x) * 1.5f + 1.0f;
        for (int k = 0; k < K; k++) {
            float* r = f + mo_off + (mo * K + k) * KMO_SIZE;
            kput_int(r, KMO_FIRST, mo_first[mo]);
            kput_int(r, KMO_COUNT, mo_count[mo]);
            kput3(r, KMO_SHIFT, shift);
            kput3(r, KMO_BMIN, lo);
            kput3(r, KMO_BMAX, hi);
        }
    }
    out->mb_nobj = nmo;
    for (int k = 0; cam_moves && k < K; k++) {
        RenderCamera windowed = mot->cam[k];
        final_window(&windowed);
        const RenderCamera* c = &windowed;
        float* r = f + mc_off + k * KMC_SIZE;
        kput3(r, KMC_POS, c->pos);
        mat4 frame = mat4_identity(); // columns right, up, -forward
        frame.m[0] = c->right.x, frame.m[1] = c->right.y, frame.m[2] = c->right.z;
        frame.m[4] = c->up.x, frame.m[5] = c->up.y, frame.m[6] = c->up.z;
        frame.m[8] = -c->fwd.x, frame.m[9] = -c->fwd.y, frame.m[10] = -c->fwd.z;
        float dec[KMO_SIZE];
        render_motion_decompose(frame, dec);
        for (int q = 0; q < 4; q++) r[KMC_ROT + q] = dec[KMO_ROT + q];
        r[KMC_HALF] = c->half_w;
        r[KMC_HALF + 1] = c->half_h;
    }
    if (shutter) memcpy(f + ms_off, shutter_table, sizeof shutter_table);
    if (out->mb_blur) kput_int(kd, KD_FLAGS, kget_int(kd, KD_FLAGS) | KD_FLAG_SPHERES); // the GPU's box candidates
    // Linear bounds in each time segment (deforming objects: each triangle's; rigid ones: the object's box): the boxes at
    // the segment's ends, widened by sub-samples so the interpolated box holds it all along (rotations bulge out of the
    // straight path). The other kind's entries are NaN (inactive boxes on the GPU, left out on the CPU).
    if (out->mb_blur) {
        int S = out->mb_segments;
        out->mb_bounds = malloc(sizeof(float) * 12 * (size_t)S * out->mb_count);
        out->mb_obj_bounds = malloc(sizeof(float) * 12 * (size_t)S * (size_t)(nmo ? nmo : 1));
        if (!out->mb_bounds || !out->mb_obj_bounds) {
            out->mb_blur = false;
            kput_int(kd, KD_MB_FLAGS, kget_int(kd, KD_MB_FLAGS) & ~KD_MB_BLUR);
        } else {
            KernelGlobals kgb;
            memset(&kgb, 0, sizeof kgb);
            kgb.f = f;
            enum { SUB = 8 };
            vec3 lo[SUB + 1], hi[SUB + 1];
            for (int sg = 0; sg < S; sg++) {
                for (uint32_t t = 0; t < out->mb_count; t++) {
                    int prim = (int)(out->mb_first + t);
                    float* b = out->mb_bounds + ((size_t)sg * out->mb_count + t) * 12;
                    int mo = kget_int(ec.mb_rec + (size_t)t * (size_t)ec.mb_stride, KMT_OBJECT);
                    if (mo_count && mo >= 0 && mo < nmo && mo_count[mo] > 0) {
                        for (int q = 0; q < 12; q++) b[q] = NAN;
                        continue;
                    }
                    for (int q = 0; q <= SUB; q++) {
                        float tt = q == SUB ? (float)(sg + 1) / (float)S : ((float)sg + (float)q / SUB) / (float)S;
                        KTriPos tp = mb_positions(&kgb, prim, tt);
                        lo[q] = vmin(tp.p0, vmin(tp.p1, tp.p2));
                        hi[q] = vmax(tp.p0, vmax(tp.p1, tp.p2));
                    }
                    motion_linear_bounds(lo, hi, SUB, b);
                }
                for (int mo = 0; mo < nmo; mo++) {
                    float* b = out->mb_obj_bounds + ((size_t)sg * nmo + mo) * 12;
                    if (!mo_count || mo_count[mo] <= 0) {
                        for (int q = 0; q < 12; q++) b[q] = NAN;
                        continue;
                    }
                    const float* r = f + mo_off + mo * K * KMO_SIZE;
                    vec3 bl = v3(r[KMO_BMIN], r[KMO_BMIN + 1], r[KMO_BMIN + 2]), bh = v3(r[KMO_BMAX], r[KMO_BMAX + 1], r[KMO_BMAX + 2]);
                    for (int q = 0; q <= SUB; q++) {
                        float tt = q == SUB ? (float)(sg + 1) / (float)S : ((float)sg + (float)q / SUB) / (float)S;
                        MbXform x = mb_object_xform(&kgb, mo, mb_segment(&kgb, tt));
                        lo[q] = v3(1e30f, 1e30f, 1e30f);
                        hi[q] = v3(-1e30f, -1e30f, -1e30f);
                        for (int c = 0; c < 8; c++) {
                            vec3 p = mb_point(x, v3(c & 1 ? bh.x : bl.x, c & 2 ? bh.y : bl.y, c & 4 ? bh.z : bl.z));
                            lo[q] = vmin(lo[q], p);
                            hi[q] = vmax(hi[q], p);
                        }
                    }
                    motion_linear_bounds(lo, hi, SUB, b);
                }
            }
        }
    }

    // Render X (kernel_renderx.h). The cache doesn't handle media: scenes with volumes trace every bounce.
    bool rx = rs->engine == RENDER_ENGINE_X;
    int xflags = 0;
    if (rx && rs->x_gi_cache && !(flags & KD_FLAG_VOLUMES) && rl.aov.count == 0 && !rl.vol_aov) xflags |= KD_X_CACHE;
    if ((rx || rs->adaptive) && rs->x_threshold > 0.0f) xflags |= KD_X_ADAPTIVE; // both path tracers
    kput_int(kd, KD_ENGINE, rx ? KENGINE_X : KENGINE_RT);
    { // blue noise across the screen (kernel_random.h): the job's samples rounded up to a power of 2
        int L = 1;
        while (L < out->samples && L < (1 << 16)) L <<= 1;
        // OFF by default (TLENDER_BLUE_NOISE=1 turns it on): with it the converged light volume of tlender_tests
        // volumetrics came out 0.2% higher at 256 and at 4096 samples alike (a bias, not noise), only with the shared seed
        // and the Morton index together; the cause is not found yet (path tracers' note, "Falta")
        kput_int(kd, KD_BLUE_NOISE, getenv("TLENDER_BLUE_NOISE") && !getenv("TLENDER_NO_BLUE_NOISE") ? L : 0);
    }
    kput_int(kd, KD_X_FLAGS, xflags);
    kd[KD_X_CACHE_RADIUS] = rs->x_cache_radius > 1.0f ? rs->x_cache_radius : 1.0f;
    kput_int(kd, KD_X_CACHE_MASK, RX_CACHE_ENTRIES - 1);
    kd[KD_X_THRESHOLD] = rs->x_threshold;
    kput_int(kd, KD_X_MIN_SAMPLES, rs->x_min_samples > 1 ? rs->x_min_samples : 1);
    kd[KD_X_DIRECT_CUTOFF] = RX_DIRECT_CUTOFF;
    kput_int(kd, KD_X_CACHE_STRIDE, RX_CACHE_PIXEL_STRIDE);
    kput_int(kd, KD_X_CACHE_PASSES, rs->x_cache_passes > 0 ? rs->x_cache_passes : 1);


    // Objects: texture space, transforms, color and a random number (Object Info).
    for (int i = 0; i < nobj; i++) {
        const Object* o = &s->objects[i];
        float* g = f + obj_off + i * KOBJ_SIZE;
        mat4 model = object_matrix(o), inv;
        if (!mat4_inverse(model, &inv)) inv = mat4_identity();
        kput_rows(g + KOBJ_TFM, model);
        kput_rows(g + KOBJ_ITFM, inv);
        g[KOBJ_COLOR] = o->color[0];
        g[KOBJ_COLOR + 1] = o->color[1];
        g[KOBJ_COLOR + 2] = o->color[2];
        g[KOBJ_RANDOM] = (float)(hash_u32((kuint)i * 2654435761u + 17u) >> 8) * (1.0f / 16777216.0f);
        // Generated coordinates: object space mapped from the mesh bounds to 0..1.
        vec3 bmin = v3(0, 0, 0), bmax = v3(1, 1, 1);
        if (rmesh[i]) {
            bmin = rmesh[i]->bmin;
            bmax = rmesh[i]->bmax;
        }
        texspace_rows(g + KOBJ_GENERATED, &inv, bmin, bmax);
    }

    // Lights, picked in proportion to their power: lamps, then emissive triangles. A sun's "power" is
    // what it sends through the scene's cross-section.
    double power_sum = 0.0;
    float scene_r2 = 1.0f;
    if (out->ntris) {
        vec3 lo = v3(out->verts[0], out->verts[1], out->verts[2]), hi = lo;
        for (size_t k = 0; k < (size_t)out->ntris * 3; k++) {
            vec3 p = v3(out->verts[k * 3], out->verts[k * 3 + 1], out->verts[k * 3 + 2]);
            lo = vmin(lo, p);
            hi = vmax(hi, p);
        }
        scene_r2 = fmaxf(0.25f * v3_dot(v3_sub(hi, lo), v3_sub(hi, lo)), 1.0f);
    }
    render_lights_write_tables(s, &rl, f, lt_off);
    render_lights_write_lamps(s, &rl, f, kd, light_off, cdf_off, lt_off,
                              v3(world_rgb[0], world_rgb[1], world_rgb[2]), // the World portals show (a constant one)
                              scene_r2, &power_sum);
    render_fog_write(s, &rl, cam.pos, f, fog_off, kd);
    for (uint32_t t = 0; t < out->ntris; t++) {
        const float* a = out->tri_attr + (size_t)t * RENDER_TRI_ATTR;
        int light = kget_int(a, 17);
        if (light < 0) continue;
        const float* p = out->verts + (size_t)t * 9;
        vec3 e1 = v3(p[3] - p[0], p[4] - p[1], p[5] - p[2]), e2 = v3(p[6] - p[0], p[7] - p[1], p[8] - p[2]);
        float area = 0.5f * v3_len(v3_cross(e1, e2));
        float* l = f + light_off + light * KL_SIZE;
        kput_int(l, KL_TYPE, KLIGHT_TRIANGLE);
        kput_int(l, KL_POS, (int)t);
        l[KL_AREA] = area;
        render_lights_write_triangle(&rl, l, kget_int(a, 16)); // its object's light channel and linking
        int mat = kget_int(a, 15);
        float est = f[mat_off + mat * KMAT_SIZE + KMAT_EMISSION_ESTIMATE];
        float pw = fmaxf(est, 1e-3f) * area * TL_PI * 2.0f; // two-sided diffuse emitter
        f[cdf_off + light] = pw;
        power_sum += pw;
    }
    // The World's importance map and background light (kernel_world.h); its "power" is what it sends through the
    // scene's cross-section, like a sun's (a uniform world of radiance L gives the irradiance pi L on every face).
    svm_compiled_free(&wcomp);
    if (map_w) {
        double avg = world_map_build(out, map_off, map_w, map_h);
        if (world_light) {
            float* l = f + light_off + (nlights - 1) * KL_SIZE;
            kput_int(l, KL_TYPE, KLIGHT_BACKGROUND);
            render_lights_write_background(s, &rl, l); // every object sees it; the World's light channel
            float pw = (float)(avg * TL_PI * TL_PI * scene_r2);
            f[cdf_off + nlights - 1] = fmaxf(pw, 0.0f);
            power_sum += fmaxf(pw, 0.0f);
        }
    }
    if (pt) memcpy(pt->power, f + cdf_off, sizeof(float) * (size_t)nlights); // before the CDF sums them
    if (tree_floats) { // the light tree from the same powers; the triangle lights' boxes from their corners
        float* box = calloc((size_t)nlights * 6, sizeof(float));
        if (box) {
            for (uint32_t t = 0; t < out->ntris; t++) {
                int light = kget_int(out->tri_attr + (size_t)t * RENDER_TRI_ATTR, 17);
                if (light < 0 || light >= nlights) continue;
                const float* vp = out->verts + (size_t)t * 9;
                for (int k = 0; k < 3; k++) {
                    box[light * 6 + k] = fminf(fminf(vp[k], vp[3 + k]), vp[6 + k]);
                    box[light * 6 + 3 + k] = fmaxf(fmaxf(vp[k], vp[3 + k]), vp[6 + k]);
                }
            }
        }
        if (box && render_light_tree_build(f, tree_off, light_off, f + cdf_off, nlights, scene_r2, box) > 0)
            kput_int(kd, KD_LTREE_OFFSET, (int)tree_off);
        if (pt && box) {
            pt->tree_off = kget_int(kd, KD_LTREE_OFFSET) > 0 ? tree_off : 0;
            pt->light_box = box;
            box = NULL;
        }
        free(box);
    }
    {
        double acc = 0.0;
        for (int k = 0; k < nlights; k++) {
            float p = f[cdf_off + k];
            f[cdf_off + k] = (float)(power_sum > 0.0 ? acc / power_sum : (double)k / nlights);
            acc += p;
        }
        f[cdf_off + nlights] = 1.0f;
    }

    render_lights_write_objects(&rl, f, obj_off, nobj); // light and shadow linking sets
    if (pt) { // the incremental update's copy of the parts it rewrites (render_patch_apply)
        pt->head_n = info_off;
        pt->tail_off = lt_off;
        pt->tail_n = (uint32_t)rl.floats;
        pt->head = malloc(sizeof(float) * (pt->head_n ? pt->head_n : 1));
        pt->tail = malloc(sizeof(float) * (pt->tail_n ? pt->tail_n : 1));
        if (!pt->head || !pt->tail) {
            render_patch_free(pt);
            pt = NULL;
        }
    }
    if (pt) {
        memcpy(pt->head, f, sizeof(float) * pt->head_n);
        if (pt->tail_n) memcpy(pt->tail, f + lt_off, sizeof(float) * pt->tail_n);
        pt->mat_off = mat_off;
        pt->light_off = light_off;
        pt->cdf_off = cdf_off;
        pt->obj_off = obj_off;
        pt->nobj = nobj;
        pt->ncomp = ncomp;
        pt->nlights = nlights;
        pt->nlamps = nlamps;
        for (int k = 0; k <= nlights; k++) pt->light_mat[k] = pt->light_obj[k] = -1;
        for (uint32_t t = 0; t < out->ntris; t++) {
            const float* a = out->tri_attr + (size_t)t * RENDER_TRI_ATTR;
            int light = kget_int(a, 17);
            if (light < nlamps || light >= nlights) continue;
            pt->light_mat[light] = kget_int(a, 15);
            pt->light_obj[light] = kget_int(a, 16);
        }
        pt->rain_off = raining ? rain_off : 0;
        pt->rain_rev = raining && rain_map_peek(s) ? rain_map_peek(s)->revision : -1;
        pt->nimg = images.n;
        for (int i = 0; i < images.n; i++) {
            pt->img[i] = images.img[i];
            pt->img_kind[i] = images.kind[i];
            pt->img_rev[i] = images.img[i]->revision;
            pt->img_gpurev[i] = images.img[i]->gpu_rev;
        }
        pt->live = rl.live;
        pt->variants = hm.nvar > 0; // the hair's surface color variants come from the scene's materials
        pt->world_const = world_const;
        pt->world_rec = world_rec;
        memcpy(pt->world_rgb, world_rgb, sizeof world_rgb);
        pt->scene_r2 = scene_r2;
        pt->min_voxel = vols.min_voxel;
        pt->groups = out->node_groups;
        pt->aov_count = rl.aov.count;
        pt->rs = *rs;
        pt->dirty_lo = pt->dirty_hi = 0;
        out->patch = pt;
    }
    render_lights_free(&rl);
    render_volumes_free(&vols);
    for (int i = 0; i < ncomp; i++) svm_compiled_free(&comp[i]);
    free(comp);
    free(kmats);
    free(mat_used);
    free(motion_obj);
    free(mo_first);
    free(mo_count);
    free(ec.mb_rec);
    return true;
}


// The meshes the render shows: the render's modifier results (render levels, the Render toggles) where they differ
// from the viewport's; objects out of the render (Blender's hide_render: boolean cutters) have none.
static bool render_scene_build_impl(const Scene* s, const RenderCamera* cam_override, int samples_override, RenderScene* out,
                                    char* err, size_t err_cap);

// The sky context (sky.h): the Sky nodes compiled below follow this scene's time and sun object.
bool render_scene_build_ex(const Scene* s, const RenderCamera* cam_override, int samples_override, RenderScene* out,
                           char* err, size_t err_cap) {
    sky_context_set(s);
    rain_context_set(s);
    if (s->rain.enabled) rain_map_get((Scene*)s); // before the materials compile: their programs read it
    RenderViewAsked outer = tl_view;
    tl_view = tl_next_view; // render_next_build_view
    memset(&tl_next_view, 0, sizeof tl_next_view);
    bool ok = render_scene_build_impl(s, cam_override, samples_override, out, err, err_cap);
    tl_view = outer;
    sky_context_clear();
    rain_context_clear();
    return ok;
}

static bool render_scene_build_impl(const Scene* s, const RenderCamera* cam_override, int samples_override, RenderScene* out,
                                    char* err, size_t err_cap) {
    // Movies and image sequences show the frame of this scene frame (decoded now: F12, Ctrl+F12, the rendered viewport)
    imagelib_update_frames(s, s->frame_current, true, 0);
    int n = s->object_count;
    const Mesh** rmesh = calloc((size_t)(n ? n : 1), sizeof *rmesh);
    Mesh** own = calloc((size_t)(n ? n : 1), sizeof *own);
    if (!rmesh || !own) {
        free(rmesh);
        free(own);
        set_err(err, err_cap, N_("Memória insuficiente para a cena."));
        return false;
    }
    for (int i = 0; i < n; i++) {
        const Object* o = &s->objects[i];
        if (!object_renders(o) || !object_has_mesh(o)) continue;
        // the final render (no camera override; the viewport passes its own) takes the render levels
        if (!cam_override && o->type == OBJ_MESH) own[i] = mods_eval_render((Scene*)s, i);
        rmesh[i] = own[i] ? own[i] : object_eval_mesh(s, o);
    }
    // Particles at this frame: spheres (Halo) and object instances (Object render), the final render with the render
    // visibility; the instanced triangles are capped (each one is a world-space copy: ~120 bytes).
    ParticleSpheres sp;
    memset(&sp, 0, sizeof sp);
    ParticleInstance* inst = NULL;
    int ninst = 0, dropped = 0;
    if (s->particles.count) {
        particles_render_spheres((Scene*)s, !cam_override, &sp);
        inst = particles_render_instances((Scene*)s, !cam_override, &ninst, RENDER_MAX_INSTANCED_TRIS, &dropped);
        if (dropped) fprintf(stderr, "[Tlender] partículas: %d instâncias além do limite de triângulos ficaram fora\n", dropped);
    }
    liquid_render_spheres((Scene*)s, &sp); // the liquids' whitewater
    granular_render_spheres((Scene*)s, !cam_override, &sp); // the deformable terrains' loose grains
    // Empties instancing a collection (collection.h): its objects' meshes at the empty, after the particles
    int ncoll = 0;
    CollInstance* ci = scene_coll_instances(s, !cam_override, &ncoll);
    if (ncoll) {
        ParticleInstance* all = realloc(inst, sizeof *all * (size_t)(ninst + ncoll));
        if (all) {
            inst = all;
            for (int k = 0; k < ncoll; k++) {
                memset(&inst[ninst + k], 0, sizeof inst[ninst + k]);
                inst[ninst + k].m = ci[k].m;
                inst[ninst + k].object = ci[k].object;
                inst[ninst + k].particle = inst[ninst + k].particle_color = false;
                inst[ninst + k].mesh = NULL;
                inst[ninst + k].owner1 = ci[k].owner + 1;
            }
            ninst += ncoll;
        }
    }
    free(ci);
    // Crowds (crowd.h): every agent's meshes at its pose, as mesh instances with their Particle Info (Object Info's
    // Random and Color vary per agent); their meshes are freed after the build
    crowd_render_instances((Scene*)s, !cam_override, &inst, &ninst);
    // Motion blur: the scene's motion over the shutter (render_motion.h; it puts the scene back as it was)
    RenderMotion mot;
    int rw = s->render.res_x * s->render.res_percent / 100, rh = s->render.res_y * s->render.res_percent / 100;
    if (!render_motion_capture((Scene*)s, rmesh, !cam_override, cam_override ? -1 : final_camera(s), rw, rh, &mot))
        memset(&mot, 0, sizeof mot);
    if (mot.hair) // S35: the capture evaluated the scene's deformations at the sub-frames and back: the meshes again
        for (int i = 0; i < n; i++)
            if (rmesh[i] && !own[i]) rmesh[i] = object_eval_mesh(s, &s->objects[i]);
    bool ok = scene_build(s, cam_override, samples_override, out, err, err_cap, rmesh, &sp, inst, ninst, &mot);
    render_motion_free(&mot);
    particles_spheres_free(&sp);
    free(inst);
    crowd_render_free();
    for (int i = 0; i < n; i++) mods_mesh_delete(own[i]);
    free(own);
    free(rmesh);
    return ok;
}

void render_scene_free(RenderScene* rs) {
    render_patch_free(rs->patch);
    free(rs->kfloats);
    free(rs->verts);
    free(rs->tri_attr);
    free(rs->tex);
    free(rs->mb_bounds);
    free(rs->mb_obj_bounds);
    memset(rs, 0, sizeof *rs);
}

// --- Incremental updates (render.h: RenderPatch) ----------------------------------------------------------------------

bool render_light_tree_probe(const RenderScene* rs, vec3 P, vec3 N, int draws, double* pdf_sum, double* freq_err,
                             double* pick_err) {
    KernelGlobals kg;
    memset(&kg, 0, sizeof kg);
    kg.f = rs->kfloats;
    if (kd_int(&kg, KD_LTREE_OFFSET) <= 0) return false;
    int n = kd_int(&kg, KD_NUM_LIGHTS);
    int* count = calloc((size_t)n, sizeof(int));
    if (!count) return false;
    double sum = 0.0, perr = 0.0;
    for (int i = 0; i < draws; i++) {
        LightPick lp = light_pick(&kg, P, N, ((float)i + 0.5f) / (float)draws);
        if (lp.li < 0 || lp.li >= n) continue;
        count[lp.li]++;
        float q = light_pick_pdf(&kg, P, N, lp.li);
        double e = fabs((double)lp.pdf - q) / fmax((double)q, 1e-12);
        if (e > perr) perr = e;
    }
    double ferr = 0.0;
    for (int li = 0; li < n; li++) {
        double q = light_pick_pdf(&kg, P, N, li);
        sum += q;
        double e = fabs((double)count[li] / draws - q);
        if (e > ferr) ferr = e;
    }
    free(count);
    *pdf_sum = sum;
    *freq_err = ferr;
    *pick_err = perr;
    return true;
}

void render_patch_free(RenderPatch* p) {
    if (!p) return;
    free(p->head);
    free(p->tail);
    free(p->prog_at);
    free(p->prog_size);
    free(p->light_mat);
    free(p->light_obj);
    free(p->power);
    free(p->light_box);
    free(p);
}

void render_settings_struct_key(const RenderSettings* in, RenderSettings* o) {
    *o = *in;
    // what changes no kfloats (the display, the output, the denoisers, the samples: the viewport has its own)
    o->samples = 0;
    o->res_x = o->res_y = o->res_percent = 0; // a camera view: the viewport's camera hash
    o->exposure = 0.0f;
    o->view_transform = o->look = 0;
    o->gamma = 0.0f;
    o->denoise = 0;
    o->denoise_prefilter = 0;
    memset(&o->out, 0, sizeof o->out);
    memset(o->dlss, 0, sizeof o->dlss);
    memset(&o->rt, 0, sizeof o->rt);
    // what RPATCH_SETTINGS rewrites
    o->max_bounces = o->diffuse_bounces = o->glossy_bounces = o->transmission_bounces = 0;
    o->volume_bounces = o->transparent_bounces = 0;
    o->volume_step = 0.0f;
    o->volume_max_steps = 0;
    memset(o->world_color, 0, sizeof o->world_color);
    o->world_strength = 0.0f;
    o->x_min_samples = 0;
    o->x_threshold = in->x_threshold > 0.0f ? 1.0f : 0.0f; // adaptive or not: the job's buffers
    o->x_cache_radius = 0.0f;
    o->filter_type = 0;
    o->filter_width = 0.0f;
}

typedef struct PatchImages {
    const RenderPatch* p;
    bool fail;
} PatchImages;

// The image ids of the build's table (image_table_id): an image it doesn't have takes a new build.
static int patch_image_id(void* user, const char* path, int kind) {
    PatchImages* c = user;
    const TlImage* im = image_cache_get(path);
    bool any_tile = false;
    for (int k = 0; im && k < im->tile_count && !any_tile; k++) any_tile = im->tile[k] && im->tile[k]->texels;
    if (!im || (!im->texels && !any_tile)) return -1;
    for (int i = 0; i < c->p->nimg; i++)
        if (c->p->img[i] == im && c->p->img_kind[i] == kind) return i;
    c->fail = true;
    return -1;
}

static void patch_dirty(RenderPatch* p, uint32_t lo, uint32_t hi) {
    if (lo < p->dirty_lo) p->dirty_lo = lo;
    if (hi > p->dirty_hi) p->dirty_hi = hi;
}

bool render_patch_apply(const Scene* s, RenderPatch* p, unsigned what) {
    p->dirty_lo = 0xffffffffu;
    p->dirty_hi = 0;
    p->tail_dirty = false;
    if (!p->head || s->object_count != p->nobj || s->material_count != p->ncomp) return false;
    for (int i = 0; i < p->nimg; i++) // a reloaded image (or a movie's next frame): new texels
        if ((uint32_t)((const TlImage*)p->img[i])->revision != p->img_rev[i] || ((const TlImage*)p->img[i])->gpu_rev != p->img_gpurev[i]) return false;
    float* f = p->head;
    float* kd = f + KD_OFFSET;
    PatchImages ids = { p, false };
    bool cdf = false;
    bool world_asked = (what & RPATCH_WORLD) != 0;
    p->rain_dirty = false;
    if (what & RPATCH_RAIN) { // the rain's header and the time (the frame played): the same map, or a new build
        const RainMap* rm = s->rain.enabled ? rain_map_peek(s) : NULL;
        if (s->rain.enabled || p->rain_off) { // without the rain: only the time (clouds the wind moves, kernel_sky.h)
            if (!p->rain_off || !rm || rm->revision != p->rain_rev) return false;
            rain_kernel_header(s, p->rain_hdr);
            p->rain_dirty = true;
        }
        kd[KD_SCENE_TIME] = (float)(s->frame_current - 1) / (s->fps > 0.0f ? s->fps : 24.0f);
        patch_dirty(p, KD_OFFSET + KD_SCENE_TIME, KD_OFFSET + KD_SCENE_TIME + 1);
    }
    if (what & RPATCH_SETTINGS) {
        RenderSettings a, b;
        render_settings_struct_key(&p->rs, &a);
        render_settings_struct_key(&s->render, &b);
        if (memcmp(&a, &b, sizeof a) != 0) return false; // the engine, motion blur, the cache...: a new build
        const RenderSettings* rs = &s->render;
        int bounces[6] = { rs->max_bounces, rs->diffuse_bounces, rs->glossy_bounces, rs->transmission_bounces,
                           rs->volume_bounces, rs->transparent_bounces };
        for (int k = 0; k < 6; k++) kput_int(kd, KD_MAX_BOUNCE + k, bounces[k] >= 0 ? bounces[k] : 0);
        kd[KD_VOL_STEP] = rs->volume_step > 1e-4f ? rs->volume_step : 1e-4f;
        if (p->min_voxel > 0.0f && p->min_voxel < kd[KD_VOL_STEP]) kd[KD_VOL_STEP] = p->min_voxel;
        kput_int(kd, KD_VOL_MAX_STEPS, rs->volume_max_steps > 0 ? rs->volume_max_steps : 1);
        kd[KD_X_CACHE_RADIUS] = rs->x_cache_radius > 1.0f ? rs->x_cache_radius : 1.0f;
        kd[KD_X_THRESHOLD] = rs->x_threshold;
        kput_int(kd, KD_X_MIN_SAMPLES, rs->x_min_samples > 1 ? rs->x_min_samples : 1);
        render_pixel_filter_table(f + FILTER_TABLE_OFFSET, rs->filter_type, rs->filter_width);
        patch_dirty(p, KD_OFFSET, FILTER_TABLE_OFFSET + FILTER_TABLE_SIZE);
        p->rs = *rs;
        what |= RPATCH_WORLD; // its color (without a World tree) is a render setting
    }
    if (what & RPATCH_MATERIALS) {
        if (p->variants) return false; // the hair's surface color variants are made from them
        for (int i = 0; i < p->ncomp; i++) {
            SvmCompiled c;
            svm_compile_material_ex(s->materials[i].tree, &c, render_force_svm, patch_image_id, &ids);
            int size = svm_compiled_size(&c);
            float rec[KMAT_SIZE];
            memset(rec, 0, sizeof rec);
            bool ok = !ids.fail && size == p->prog_size[i] && (size == 0 || (c.node_groups & ~p->groups) == 0);
            if (ok) svm_compiled_emit(&c, f, p->prog_at[i], rec);
            svm_compiled_free(&c);
            if (!ok) return false;
            float* old = f + p->mat_off + i * KMAT_SIZE;
            int of = kget_int(old, KMAT_FLAGS), nf = kget_int(rec, KMAT_FLAGS) | (of & KMAT_FLAG_VOLUME_HETERO);
            // its flags make the kernel's variant and which triangles are lights: those take a new build
            if (nf != of || (old[KMAT_EMISSION_ESTIMATE] > 0.0f) != (rec[KMAT_EMISSION_ESTIMATE] > 0.0f)) return false;
            kput_int(rec, KMAT_FLAGS, nf);
            memcpy(old, rec, sizeof rec);
            patch_dirty(p, p->mat_off + (uint32_t)i * KMAT_SIZE, p->mat_off + (uint32_t)(i + 1) * KMAT_SIZE);
            if (size) patch_dirty(p, (uint32_t)p->prog_at[i], (uint32_t)(p->prog_at[i] + size));
        }
        for (int k = p->nlamps; k < p->nlights; k++) { // the emissive triangles' power (as the scene build)
            int m = p->light_mat[k];
            if (m < 0 || m >= p->ncomp) continue;
            float area = f[p->light_off + k * KL_SIZE + KL_AREA];
            float est = f[p->mat_off + m * KMAT_SIZE + KMAT_EMISSION_ESTIMATE];
            p->power[k] = fmaxf(est, 1e-3f) * area * TL_PI * 2.0f;
        }
        cdf = true;
    }
    if (what & RPATCH_WORLD) {
        float rgb[3];
        bool wc = world_constant_radiance(&s->world, &s->render, rgb);
        if (wc && p->world_const && !p->world_rec) {
            kput3(kd, KD_WORLD, v3(rgb[0], rgb[1], rgb[2]));
            memcpy(p->world_rgb, rgb, sizeof rgb);
            patch_dirty(p, KD_OFFSET, KD_OFFSET + KD_SIZE);
            what |= RPATCH_LIGHTS; // the portals send it
        } else if (world_asked) {
            return false; // a World of nodes: its program, importance map and light
        }
    }
    if (what & (RPATCH_LIGHTS | RPATCH_OBJECTS)) {
        RenderLights rl;
        if (!render_lights_prepare(s, p->live, &rl, patch_image_id, &ids)) return false;
        if (ids.fail || rl.nlamps != p->nlamps || rl.floats != (int)p->tail_n || rl.aov.count != p->aov_count) {
            render_lights_free(&rl);
            return false;
        }
        int bits = KD_FLAG_LAMPS | KD_FLAG_LIGHT_EXTRA | KD_FLAG_LINKING | KD_FLAG_SHADOW_LINKING | KD_FLAG_PORTALS |
                   KD_FLAG_LIGHTGROUPS;
        float kd2[KD_SIZE];
        memcpy(kd2, kd, sizeof kd2);
        kput_int(kd2, KD_FLAGS, kget_int(kd, KD_FLAGS) & ~bits);
        double ps = 0.0;
        render_lights_write_lamps(s, &rl, f, kd2, p->light_off, p->cdf_off, p->tail_off,
                                  v3(p->world_rgb[0], p->world_rgb[1], p->world_rgb[2]), p->scene_r2, &ps);
        if (kget_int(kd2, KD_FLAGS) != kget_int(kd, KD_FLAGS)) { // another kernel variant
            render_lights_free(&rl);
            return false;
        }
        kput_int(kd, KD_LG_COUNT, kget_int(kd2, KD_LG_COUNT));
        kput_int(kd, KD_LG_WORLD, kget_int(kd2, KD_LG_WORLD));
        for (int k = 0; k < p->nlamps; k++) p->power[k] = f[p->cdf_off + k];
        if (p->tail_n) { // the IES tables, written as at their place in kfloats
            render_lights_write_tables(s, &rl, p->tail - p->tail_off, p->tail_off);
            p->tail_dirty = true;
        }
        int bg = kget_int(kd, KD_WORLD_LIGHT);
        for (int k = p->nlamps; k < p->nlights; k++) { // emissive triangles and the World: their channel and linking
            float* l = f + p->light_off + k * KL_SIZE;
            if (k == bg) render_lights_write_background(s, &rl, l);
            else if (p->light_obj[k] >= 0) render_lights_write_triangle(&rl, l, p->light_obj[k]);
        }
        render_lights_write_objects(&rl, f, p->obj_off, p->nobj);
        render_lights_free(&rl);
        // the records of the objects a move doesn't rebuild the scene for (lights, cameras, empties: viewport_hash.c)
        for (int i = 0; i < p->nobj; i++) {
            const Object* o = &s->objects[i];
            if (o->type != OBJ_LIGHT && o->type != OBJ_CAMERA && o->type != OBJ_EMPTY) continue;
            float* g = f + p->obj_off + i * KOBJ_SIZE;
            mat4 model = object_matrix(o), inv;
            if (!mat4_inverse(model, &inv)) inv = mat4_identity();
            kput_rows(g + KOBJ_TFM, model);
            kput_rows(g + KOBJ_ITFM, inv);
            texspace_rows(g + KOBJ_GENERATED, &inv, v3(0, 0, 0), v3(1, 1, 1));
        }
        patch_dirty(p, KD_OFFSET, KD_OFFSET + KD_SIZE);
        patch_dirty(p, p->light_off, p->cdf_off + (uint32_t)p->nlights + 1);
        patch_dirty(p, p->obj_off, p->obj_off + (uint32_t)p->nobj * KOBJ_SIZE);
        cdf = true;
    }
    if (cdf) { // the CDF from every light's share (as the scene build)
        double sum = 0.0, acc = 0.0;
        for (int k = 0; k < p->nlights; k++) sum += p->power[k];
        for (int k = 0; k < p->nlights; k++) {
            f[p->cdf_off + k] = (float)(sum > 0.0 ? acc / sum : (double)k / p->nlights);
            acc += p->power[k];
        }
        f[p->cdf_off + p->nlights] = 1.0f;
        patch_dirty(p, p->cdf_off, p->cdf_off + (uint32_t)p->nlights + 1);
        if (p->tree_off && p->light_box) { // the light tree from the new powers and places
            render_light_tree_build(f, p->tree_off, p->light_off, p->power, p->nlights, p->scene_r2, p->light_box);
            patch_dirty(p, p->tree_off, p->tree_off + render_light_tree_floats(p->nlights));
        }
    }
    if (p->dirty_hi > p->head_n) p->dirty_hi = p->head_n;
    return true;
}

RenderJob* render_start(const Scene* s, int threads, char* err, size_t err_cap) {
    return render_start_ex(s, NULL, 0, threads, err, err_cap);
}

RenderJob* render_start_ex(const Scene* s, const RenderCamera* cam, int samples, int threads, char* err, size_t err_cap) {
    double t0 = tl_time_seconds(); // the timing includes scene conversion and BVH build
    RenderJob* job = calloc(1, sizeof *job);
    task_step_push(0.0f, 0.7f); // the scene, then the BVH (render_start from the app runs as a busy task)
    bool built = render_scene_build_ex(s, cam, samples, &job->rs, err, err_cap);
    task_step_pop();
    if (!built) {
        free(job);
        return NULL;
    }
    const RenderScene* rs = &job->rs;
    int w = rs->w, h = rs->h;
    job->w = w;
    job->h = h;
    job->samples = rs->samples;
    job->tris = malloc(sizeof *job->tris * (rs->ntris ? rs->ntris : 1));
    uint32_t nstatic = 0;
    for (uint32_t i = 0; i < rs->ntris; i++) {
        if (rs->mb_blur && i >= rs->mb_first && i < rs->mb_first + rs->mb_count) continue; // motion blur: trace_motion
        RTri* t = &job->tris[nstatic++];
        const float* p = rs->verts + (size_t)i * 9;
        t->v0 = v3(p[0], p[1], p[2]);
        t->e1 = v3_sub(v3(p[3], p[4], p[5]), t->v0);
        t->e2 = v3_sub(v3(p[6], p[7], p[8]), t->v0);
        t->prim = (int)i;
    }
    job->ntris = nstatic;
    task_step(0.75f);
    bvh_create(job);
    sphere_bvh_create(job);
    if (rs->mb_blur && rs->mb_count && rs->mb_segments > 0) { // the moving triangles: a BVH per time segment
        job->mb = calloc((size_t)rs->mb_segments, sizeof *job->mb);
        job->mb_objs = calloc((size_t)(rs->mb_nobj ? rs->mb_nobj : 1), sizeof *job->mb_objs); // the rigid objects' BVHs
        if (!job->mb_objs) {
            free(job->mb);
            job->mb = NULL;
        }
        for (int k = 0; job->mb && k < rs->mb_segments; k++) motion_bvh_create(&job->mb[k], rs, k);
        for (int mo = 0; job->mb && mo < rs->mb_nobj; mo++) object_bvh_create(&job->mb_objs[mo], rs, mo);
        job->kg.mb = job->mb;
        job->kg.mb_objs = job->mb_objs;
        job->kg.mb_segments = job->mb ? rs->mb_segments : 0;
    }
    task_step(1.0f);
    job->kg.f = rs->kfloats;
    job->kg.node_groups = rs->node_groups;
    job->kg.verts = rs->verts;
    job->kg.attr = rs->tri_attr;
    job->kg.tex = rs->tex;
    job->kg.tris = job->tris;
    job->kg.nodes = job->nodes;
    job->kg.nnodes = job->nnodes;
    job->kg.spheres = job->spheres;
    job->kg.snodes = job->snodes;
    job->kg.nsnodes = job->nsnodes;
    job->aov = rs->aov; // light channels (render_light.c)
    job->nlg = kd_int(&job->kg, KD_LG_COUNT);
    if (job->nlg > 0) job->lg = calloc((size_t)job->nlg * w * h * 3, sizeof *job->lg);

    job->tiles_x = (w + TILE - 1) / TILE;
    job->tiles_y = (h + TILE - 1) / TILE;
    job->ntiles = job->tiles_x * job->tiles_y;
    job->accum = calloc((size_t)w * h * 3, sizeof *job->accum);
    job->aux = calloc((size_t)w * h * AUX_FLOATS, sizeof *job->aux);
    job->tile_count = calloc((size_t)job->ntiles, sizeof *job->tile_count);
    job->tile_lock = calloc((size_t)job->ntiles, sizeof *job->tile_lock);
    bool rx_ok = true;
    int xflags = kd_int(&job->kg, KD_X_FLAGS);
    if (kd_int(&job->kg, KD_ENGINE) == KENGINE_X) {
        if (xflags & KD_X_CACHE) {
            job->cache = calloc(2, RX_CACHE_BYTES); // finished cache, then the table being built
            job->kg.cache = job->cache;
            job->kg.cache_build = job->cache ? job->cache + RX_CACHE_BYTES / 4 : NULL;
            job->cache_items = kd_int(&job->kg, KD_X_CACHE_PASSES) * job->ntiles;
            rx_ok = job->cache != NULL;
        }
    }
    if (xflags & KD_X_ADAPTIVE) { // both path tracers (the Ray Tracing with its Noise Threshold on)
        job->adaptive = true;
        job->min_samples = kd_int(&job->kg, KD_X_MIN_SAMPLES);
        job->threshold = kd_float(&job->kg, KD_X_THRESHOLD);
        job->even = calloc((size_t)w * h * 3, sizeof *job->even);
        job->tile_even = calloc((size_t)job->ntiles, sizeof *job->tile_even);
        job->conv = calloc((size_t)w * h, sizeof *job->conv);
        rx_ok = rx_ok && job->even && job->tile_even && job->conv;
    }
    if (!job->accum || !job->aux || !job->tile_count || !job->tile_lock || !rx_ok || (job->nlg > 0 && !job->lg)) {
        set_err(err, err_cap, N_("Memória insuficiente para essa resolução."));
        render_free(job);
        return NULL;
    }

    job->nthreads = threads > 0 ? threads : tl_cpu_count();
    job->threads = calloc((size_t)job->nthreads, sizeof *job->threads);
    job->active_workers = job->nthreads;
    job->t_start = t0;
    for (int i = 0; i < job->nthreads; i++) {
        job->threads[i] = tl_thread_start(worker, job);
        if (!job->threads[i]) tl_atomic_add(&job->active_workers, -1);
    }
    if (tl_atomic_load(&job->active_workers) <= 0) {
        set_err(err, err_cap, N_("Não foi possível criar as threads de renderização."));
        render_free(job);
        return NULL;
    }
    return job;
}

void render_cancel(RenderJob* job) {
    if (job) tl_atomic_store(&job->cancel, 1);
}

void render_get_status(RenderJob* job, RenderStatus* st) {
    memset(st, 0, sizeof *st);
    if (!job) return;
    st->finished = tl_atomic_load(&job->finished) != 0;
    st->cancelled = tl_atomic_load(&job->cancel) != 0;
    st->width = job->w;
    st->height = job->h;
    st->samples_total = job->samples;
    st->samples_done = tl_atomic_load(&job->completed_items) / job->ntiles;
    st->threads = job->nthreads;
    st->triangles = job->ntris;
    st->elapsed = (st->finished ? job->t_end : tl_time_seconds()) - job->t_start;
    if (job->cache_items > 0 && job->ntiles > 0) { // Render X prepass: items are (iteration, tile)
        int done = tl_atomic_load(&job->cache_done);
        if (done > job->cache_items) done = job->cache_items;
        st->prepass_total = job->cache_items / job->ntiles;
        st->prepass_done = done / job->ntiles;
        st->prepass_fraction = (float)done / (float)job->cache_items;
    }
}

float render_tonemap(float x, float exposure, int view_transform) {
    ColorView v = { view_transform, LOOK_NONE, exposure, 1.0f };
    float in[3] = { x, x, x }, out[3];
    cm_display(&v, in, out);
    return out[0];
}

void render_resolve(RenderJob* job, const ColorView* view, uint8_t* rgba) {
    // Lookup table over linear values would lose range; the per-pixel cost is fine at these sizes.
    for (int tile = 0; tile < job->ntiles; tile++) {
        int tx = tile % job->tiles_x, ty = tile / job->tiles_x;
        int x0 = tx * TILE, y0 = ty * TILE;
        int x1 = x0 + TILE < job->w ? x0 + TILE : job->w;
        int y1 = y0 + TILE < job->h ? y0 + TILE : job->h;
        lock_tile(job, tile);
        int count = tl_atomic_load(&job->tile_count[tile]);
        for (int y = y0; y < y1; y++)
            for (int x = x0; x < x1; x++) {
                uint8_t* dst = &rgba[((size_t)y * job->w + x) * 4];
                if (count == 0) { // not rendered yet: Blender-like dark checker
                    uint8_t c = (((x >> 4) + (y >> 4)) & 1) ? 38 : 30;
                    dst[0] = dst[1] = dst[2] = c;
                    dst[3] = 255;
                    continue;
                }
                const float* acc = &job->accum[((size_t)y * job->w + x) * 3];
                float inv = 1.0f / (float)count;
                float c[3] = { acc[0] * inv, acc[1] * inv, acc[2] * inv }, o[3];
                cm_display(view, c, o);
                for (int k = 0; k < 3; k++) dst[k] = (uint8_t)(o[k] * 255.0f + 0.5f);
                dst[3] = 255;
            }
        unlock_tile(job, tile);
    }
}

void render_read(RenderJob* job, float* color, float* albedo, float* normal) {
    for (int tile = 0; tile < job->ntiles; tile++) {
        int tx = tile % job->tiles_x, ty = tile / job->tiles_x;
        int x0 = tx * TILE, y0 = ty * TILE;
        int x1 = x0 + TILE < job->w ? x0 + TILE : job->w;
        int y1 = y0 + TILE < job->h ? y0 + TILE : job->h;
        lock_tile(job, tile);
        int count = tl_atomic_load(&job->tile_count[tile]);
        float inv = count ? 1.0f / (float)count : 0.0f;
        for (int y = y0; y < y1; y++)
            for (int x = x0; x < x1; x++) {
                size_t p = (size_t)y * job->w + x;
                for (int k = 0; k < 3; k++) {
                    if (color) color[p * 3 + k] = job->accum[p * 3 + k] * inv;
                    if (albedo) albedo[p * 3 + k] = job->aux[p * AUX_FLOATS + k] * inv;
                    if (normal) normal[p * 3 + k] = job->aux[p * AUX_FLOATS + 3 + k] * inv;
                }
            }
        unlock_tile(job, tile);
    }
}


// Film > Transparent: the mean alpha of every pixel (1 where nothing let the World through, or without the option).
void render_read_alpha(RenderJob* job, float* alpha) {
    for (int tile = 0; tile < job->ntiles; tile++) {
        int x0, y0, x1, y1;
        tile_bounds(job, tile, &x0, &y0, &x1, &y1);
        lock_tile(job, tile);
        int count = tl_atomic_load(&job->tile_count[tile]);
        float inv = count ? 1.0f / (float)count : 0.0f;
        for (int y = y0; y < y1; y++)
            for (int x = x0; x < x1; x++) {
                size_t p = (size_t)y * job->w + x;
                alpha[p] = count ? job->aux[p * AUX_FLOATS + 8] * inv : 1.0f;
            }
        unlock_tile(job, tile);
    }
}
int render_channel_count(RenderJob* job) { return job ? job->nlg : 0; }
int render_volume_channel(RenderJob* job) { return job && job->nlg > 0 ? kd_int(&job->kg, KD_AOV_VOLUME) : -1; }

void render_channel_map(RenderJob* job, LightAovMap* out) {
    if (job) *out = job->aov;
    else memset(out, 0, sizeof *out);
}

void render_read_channels(RenderJob* job, float* out) {
    if (!job || job->nlg <= 0) return;
    size_t npix = (size_t)job->w * job->h;
    for (int tile = 0; tile < job->ntiles; tile++) {
        int tx = tile % job->tiles_x, ty = tile / job->tiles_x;
        int x0 = tx * TILE, y0 = ty * TILE;
        int x1 = x0 + TILE < job->w ? x0 + TILE : job->w;
        int y1 = y0 + TILE < job->h ? y0 + TILE : job->h;
        lock_tile(job, tile);
        int count = tl_atomic_load(&job->tile_count[tile]);
        float inv = count ? 1.0f / (float)count : 0.0f;
        for (int c = 0; c < job->nlg; c++)
            for (int y = y0; y < y1; y++)
                for (int x = x0; x < x1; x++) {
                    size_t p = (size_t)c * npix + (size_t)y * job->w + x;
                    for (int k = 0; k < 3; k++) out[p * 3 + k] = job->lg[p * 3 + k] * inv;
                }
        unlock_tile(job, tile);
    }
}

// The Vector pass from the sums of the image motion (pixels over the motion interval, y down): Blender's convention,
// pixels per frame towards the previous frame (x, y) and the next one (z, w), y up.
void render_vectors_from_motion(float mx, float my, float frames, float* out4) {
    float s = frames > 0.0f ? 1.0f / frames : 0.0f;
    float vx = mx * s, vy = -my * s;
    out4[0] = -vx;
    out4[1] = -vy;
    out4[2] = vx;
    out4[3] = vy;
}

void render_read_vectors(RenderJob* job, float* vec4) {
    float frames = job->rs.mb_vector_frames;
    for (int tile = 0; tile < job->ntiles; tile++) {
        int tx = tile % job->tiles_x, ty = tile / job->tiles_x;
        int x0 = tx * TILE, y0 = ty * TILE;
        int x1 = x0 + TILE < job->w ? x0 + TILE : job->w;
        int y1 = y0 + TILE < job->h ? y0 + TILE : job->h;
        lock_tile(job, tile);
        int count = tl_atomic_load(&job->tile_count[tile]);
        float inv = count ? 1.0f / (float)count : 0.0f;
        for (int y = y0; y < y1; y++)
            for (int x = x0; x < x1; x++) {
                size_t p = (size_t)y * job->w + x;
                render_vectors_from_motion(job->aux[p * AUX_FLOATS + 6] * inv, job->aux[p * AUX_FLOATS + 7] * inv, frames,
                                           vec4 + p * 4);
            }
        unlock_tile(job, tile);
    }
}

void render_tonemap_image(const float* color, int w, int h, float exposure, int view_transform, uint8_t* rgba) {
    ColorView v = { view_transform, LOOK_NONE, exposure, 1.0f };
    cm_display_image_u8(&v, color, w, h, rgba, w, false);
}

void render_tonemap_image_fast(const float* color, int w, int h, float exposure, int view_transform, uint8_t* rgba,
                               int stride) {
    ColorView v = { view_transform, LOOK_NONE, exposure, 1.0f };
    cm_display_image_u8(&v, color, w, h, rgba, stride, true);
}

void render_tonemap_view(const float* color, int w, int h, const ColorView* view, uint8_t* rgba, int stride, bool fast) {
    cm_display_image_u8(view, color, w, h, rgba, stride, fast);
}

void render_average(RenderJob* job, float out_rgb[3]) {
    double sum[3] = { 0, 0, 0 };
    size_t n = 0;
    for (int y = 0; y < job->h; y++)
        for (int x = 0; x < job->w; x++) {
            int tile = (y / TILE) * job->tiles_x + (x / TILE);
            int count = job->tile_count[tile];
            if (!count) continue;
            const float* acc = &job->accum[((size_t)y * job->w + x) * 3];
            for (int k = 0; k < 3; k++) sum[k] += acc[k] / count;
            n++;
        }
    for (int k = 0; k < 3; k++) out_rgb[k] = n ? (float)(sum[k] / (double)n) : 0.0f;
}

void render_free(RenderJob* job) {
    if (!job) return;
    render_cancel(job);
    for (int i = 0; i < job->nthreads; i++) tl_thread_join(job->threads[i]);
    free(job->threads);
    free((void*)job->tile_count);
    free((void*)job->tile_lock);
    free(job->accum);
    free(job->lg);
    free(job->aux);
    for (int k = 0; job->mb && k < job->rs.mb_segments; k++) motion_bvh_free(&job->mb[k]);
    free(job->mb);
    for (int mo = 0; job->mb_objs && mo < job->rs.mb_nobj; mo++) object_bvh_free(&job->mb_objs[mo]);
    free(job->mb_objs);
    free(job->cache);
    free(job->even);
    free(job->tile_even);
    free((void*)job->conv);
    free(job->tris);
    free(job->nodes_mem);
    free(job->spheres);
    free(job->snodes);
    render_scene_free(&job->rs);
    free(job);
}

// ---------------------------------------------------------------------------
// One node tree on the CPU outside a render (render.h): the tree compiled into a kernel block of its own (tables,
// KernelData, one material, one object, its images, the program), read by the shared kernel's shader entry points.
// ---------------------------------------------------------------------------

struct RenderShaderEval {
    KernelGlobals kg;
    float* f;
    uint32_t* tex;
    bool surface, volume; // the programs it has
};

RenderShaderEval* render_shader_eval_new(const NodeTree* t, int mode, int node, int sock, mat4 object_to_world, vec3 bmin,
                                         vec3 bmax) {
    RenderShaderEval* e = calloc(1, sizeof *e);
    if (!e) return NULL;
    ImageTable images;
    images.n = 0;
    SvmCompiled c;
    if (mode == RSE_WORLD) svm_compile_world(t, &c, image_table_id, &images);
    else if (mode == RSE_PREVIEW) svm_compile_preview(t, node, sock, &c, image_table_id, &images);
    else svm_compile_material_ex(t, &c, true, image_table_id, &images);
    int tile_recs = 0;
    size_t ntex = 0;
    for (int i = 0; i < images.n; i++) {
        const TlImage* im = images.img[i];
        if (im->tile_count == 0) ntex += image_kernel_words(im);
        for (int k = 0; k < im->tile_count; k++)
            if (im->tile[k] && im->tile[k]->texels) ntex += image_kernel_words(im->tile[k]), tile_recs++;
    }
    uint32_t mat_off = KFLOATS_FIXED, obj_off = mat_off + KMAT_SIZE, img_off = obj_off + KOBJ_SIZE;
    uint32_t prog_off = img_off + (uint32_t)(images.n + tile_recs) * KIMG_SIZE;
    uint32_t n = prog_off + (uint32_t)svm_compiled_size(&c) + 1;
    e->f = calloc(n, sizeof(float));
    e->tex = malloc(sizeof(uint32_t) * (ntex ? ntex : 1));
    if (!e->f || !e->tex) {
        svm_compiled_free(&c);
        render_shader_eval_free(e);
        return NULL;
    }
    float* f = e->f;
    memcpy(f, render_tables(), sizeof(float) * LUT_SIZE);
    float* kd = f + KD_OFFSET;
    kput_int(kd, KD_NUM_MATERIALS, 1);
    kput_int(kd, KD_MAT_OFFSET, (int)mat_off);
    kput_int(kd, KD_NUM_OBJECTS, 1);
    kput_int(kd, KD_OBJ_OFFSET, (int)obj_off);
    kput_int(kd, KD_NUM_IMAGES, images.n);
    kput_int(kd, KD_IMAGE_OFFSET, (int)img_off);
    kput_int(kd, KD_WORLD_MAT, mode == RSE_WORLD ? 0 : -1);
    kput_int(kd, KD_WORLD_LIGHT, -1);
    kput_int(kd, KD_WORLD_MAP, -1);
    kput_int(kd, KD_WORLD_VOLUME, -1);
    kd[KD_PIXEL_BASE] = 0.002f; // a footprint for Bump
    kd[KD_CAM_HALF_W] = kd[KD_CAM_HALF_H] = 1.0f;
    kput3(kd, KD_CAM_FWD, v3(0, 0, -1));
    kput3(kd, KD_CAM_RIGHT, v3(1, 0, 0));
    kput3(kd, KD_CAM_UP, v3(0, 1, 0));
    size_t tex_at = 0;
    uint32_t tile_at = img_off + (uint32_t)images.n * KIMG_SIZE;
    for (int i = 0; i < images.n; i++) {
        const TlImage* im = images.img[i];
        float* rec = f + img_off + i * KIMG_SIZE;
        int fmt;
        if (im->tile_count > 0) {
            int cnt = 0;
            kput_int(rec, KIMG_OFFSET, (int)tile_at);
            for (int k = 0; k < im->tile_count; k++) {
                const TlImage* ti = im->tile[k];
                if (!ti || !ti->texels) continue;
                float* tr = f + tile_at;
                const uint32_t* src = image_kernel_texels(ti, (ImageTexels)images.kind[i], &fmt);
                kput_int(tr, KIMG_OFFSET, (int)tex_at);
                kput_int(tr, KIMG_WIDTH, ti->width);
                kput_int(tr, KIMG_HEIGHT, ti->height);
                kput_int(tr, KIMG_TILES, im->tile_number[k]);
                kput_int(tr, KIMG_FORMAT, fmt);
                memcpy(e->tex + tex_at, src, sizeof(uint32_t) * image_kernel_words(ti));
                tex_at += image_kernel_words(ti);
                tile_at += KIMG_SIZE;
                cnt++;
            }
            kput_int(rec, KIMG_TILES, cnt);
            continue;
        }
        const uint32_t* src = image_kernel_texels(im, (ImageTexels)images.kind[i], &fmt);
        kput_int(rec, KIMG_OFFSET, (int)tex_at);
        kput_int(rec, KIMG_WIDTH, im->width);
        kput_int(rec, KIMG_HEIGHT, im->height);
        kput_int(rec, KIMG_FORMAT, fmt);
        memcpy(e->tex + tex_at, src, sizeof(uint32_t) * image_kernel_words(im));
        tex_at += image_kernel_words(im);
    }
    // the object: its transform and texture space (the box bmin..bmax)
    float* g = f + obj_off;
    mat4 inv;
    if (!mat4_inverse(object_to_world, &inv)) inv = mat4_identity();
    kput_rows(g + KOBJ_TFM, object_to_world);
    kput_rows(g + KOBJ_ITFM, inv);
    g[KOBJ_COLOR] = g[KOBJ_COLOR + 1] = g[KOBJ_COLOR + 2] = 0.8f;
    texspace_rows(g + KOBJ_GENERATED, &inv, bmin, bmax);
    svm_compiled_emit(&c, f, (int)prog_off, f + mat_off);
    e->surface = (kget_int(f + mat_off, KMAT_FLAGS) & KMAT_FLAG_SURFACE) != 0;
    e->volume = (kget_int(f + mat_off, KMAT_FLAGS) & KMAT_FLAG_VOLUME) != 0;
    svm_compiled_free(&c);
    e->kg.f = e->f;
    e->kg.tex = e->tex;
    e->kg.node_groups = SVMG_ALL; // outside a render every interpreter case runs
    return e;
}

void render_shader_eval_free(RenderShaderEval* e) {
    if (!e) return;
    free(e->f);
    free(e->tex);
    free(e);
}

bool render_shader_eval_has_volume(const RenderShaderEval* e) { return e && e->volume; }

void render_shader_eval_world(const RenderShaderEval* e, vec3 d, float rgb[3]) {
    ShadingData sd = shading_setup_background(&e->kg, v3_norm(d));
    sd.mat = 0;
    Closure c = shader_eval_surface(&e->kg, sd, false);
    vec3 L = v3_is_finite(c.emission) ? v3_clamp_min(c.emission, 0.0f) : v3_zero();
    rgb[0] = L.x, rgb[1] = L.y, rgb[2] = L.z;
}

static ShadingData eval_point(const KernelGlobals* kg, vec3 P, vec3 N, vec3 wo, float u, float v, int path) {
    ShadingData sd;
    memset(&sd, 0, sizeof sd);
    sd.P = P;
    sd.Po = P;
    sd.N = sd.Ng = v3_norm(N);
    sd.wo = v3_norm(wo);
    vec3 t = v3_cross(v3(0, 0, 1), sd.N);
    sd.dPdu = v3_dot(t, t) > 1e-8f ? v3_norm(t) : v3(1, 0, 0);
    sd.uv = make_float2(u, v);
    sd.generated = object_generated(kg, 0, P);
    sd.mat = 0;
    sd.object = 0;
    sd.prim = -1;
    sd.light = -1;
    sd.info = -1;
    sd.kind = KPRIM_MESH;
    sd.ray_t = 1.0f;
    sd.footprint = 0.002f;
    sd.path_flag = path;
    return sd;
}

void render_shader_eval_shade(const RenderShaderEval* e, vec3 P, vec3 N, vec3 wo, float u, float v, float rgb[3]) {
    const KernelGlobals* kg = &e->kg;
    ShadingData sd = eval_point(kg, P, N, wo, u, v, PATH_CAMERA);
    Closure c = shader_eval_surface(kg, sd, true);
    c.sss_diffuse = true; // subsurface as the diffuse it averages to (no random walk in a preview)
    // a key and a fill light (sun-like irradiance) and an ambient term, the look of Blender's preview spheres
    vec3 L = c.emission;
    vec3 keys[2] = { v3_norm(v3(-0.5f, -0.6f, 0.8f)), v3_norm(v3(0.7f, -0.5f, 0.2f)) }; // the camera looks along +Y
    float power[2] = { 2.4f, 0.6f };
    for (int k = 0; k < 2 && c.n > 0; k++) {
        BsdfEval be = closure_eval(kg, c, sd, keys[k]);
        if (v3_is_finite(be.f)) L = v3_add(L, v3_scale(be.f, power[k]));
    }
    L = v3_add(L, v3_scale(c.albedo, 0.18f));
    L = v3_add(L, v3_scale(c.transparent, 0.5f)); // what shows through: a gray background
    if (!v3_is_finite(L)) L = v3(1, 0, 1);
    rgb[0] = fmaxf(L.x, 0.0f), rgb[1] = fmaxf(L.y, 0.0f), rgb[2] = fmaxf(L.z, 0.0f);
}

static float pbr_lum(vec3 c) { return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z; }

void render_shader_eval_pbr(const RenderShaderEval* e, vec3 P, vec3 N, vec3 T, float u, float v, RenderPbr* out) {
    const KernelGlobals* kg = &e->kg;
    ShadingData sd = eval_point(kg, P, N, v3_norm(N), u, v, PATH_CAMERA);
    if (v3_dot(T, T) > 1e-12f) sd.dPdu = v3_norm(T);
    Closure c = shader_eval_surface(kg, sd, true);
    vec3 diff = v3(0, 0, 0), metal = v3(0, 0, 0), nsum = v3(0, 0, 0), tint = v3(0, 0, 0);
    float metal_w = 0.0f, diff_w = 0.0f, rough_sum = 0.0f, rough_w = 0.0f;
    for (int i = 0; i < c.n && i < KMAX_LOBES; i++) {
        const Lobe* l = &c.lobes[i];
        float w = pbr_lum(l->weight);
        if (!(w > 0.0f) || !isfinite(w)) continue;
        nsum = v3_add(nsum, v3_scale(l->N, w));
        switch (l->type) {
        case LOBE_DIFFUSE: case LOBE_TRANSLUCENT: case LOBE_TOON_DIFFUSE: case LOBE_HAIR_TOON: case LOBE_SUBSURFACE:
            diff = v3_add(diff, v3_mul(l->weight, l->f0)), diff_w += w; // the weight is the mix's, the color is f0
            break;
        case LOBE_GGX: case LOBE_TOON_GLOSSY: case LOBE_HAIR_HUANG: case LOBE_HAIR_CHIANG: case LOBE_HAIR_REFLECT:
            rough_sum += sqrtf(fmaxf(l->alpha_x, 0.0f)) * w, rough_w += w;
            if (l->fresnel == FRESNEL_F82 || l->fresnel == FRESNEL_CONDUCTOR) metal = v3_add(metal, v3_mul(l->weight, l->f0)), metal_w += w;
            break;
        case LOBE_GLASS: // water, ice: the tint it lets through is the color
            rough_sum += sqrtf(fmaxf(l->alpha_x, 0.0f)) * w, rough_w += w;
            tint = v3_add(tint, v3_mul(l->weight, l->tint_t));
            break;
        default: break;
        }
    }
    vec3 base = v3_add(diff, metal);
    if (!(diff_w + metal_w > 0.0f)) base = pbr_lum(tint) > 0.0f ? tint : c.albedo;
    out->metallic = metal_w + diff_w > 0.0f ? metal_w / (metal_w + diff_w) : 0.0f;
    out->roughness = rough_w > 0.0f ? rough_sum / rough_w : 0.5f;
    vec3 n = v3_dot(nsum, nsum) > 1e-12f ? v3_norm(nsum) : sd.N;
    vec3 em = c.emission;
    float b[3] = { base.x, base.y, base.z }, nn[3] = { n.x, n.y, n.z }, ee[3] = { em.x, em.y, em.z };
    for (int k = 0; k < 3; k++) {
        out->base[k] = isfinite(b[k]) ? fminf(fmaxf(b[k], 0.0f), 1.0f) : 0.0f;
        out->normal[k] = isfinite(nn[k]) ? nn[k] : 0.0f;
        out->emission[k] = isfinite(ee[k]) ? fmaxf(ee[k], 0.0f) : 0.0f;
    }
    out->roughness = isfinite(out->roughness) ? fminf(fmaxf(out->roughness, 0.0f), 1.0f) : 0.5f;
    out->metallic = isfinite(out->metallic) ? fminf(fmaxf(out->metallic, 0.0f), 1.0f) : 0.0f;
}

void render_shader_eval_value(const RenderShaderEval* e, vec3 P, vec3 N, vec3 T, float u, float v, float rgb[3]) {
    const KernelGlobals* kg = &e->kg;
    ShadingData sd = eval_point(kg, P, N, v3_norm(N), u, v, PATH_CAMERA);
    if (v3_dot(T, T) > 1e-12f) sd.dPdu = v3_norm(T);
    Closure c = shader_eval_surface(kg, sd, false); // a value's preview program: its value is the emission
    float L[3] = { c.emission.x, c.emission.y, c.emission.z };
    for (int k = 0; k < 3; k++) rgb[k] = isfinite(L[k]) ? L[k] : 0.0f;
}

void render_shader_eval_volume(const RenderShaderEval* e, vec3 P, float out[7]) {
    const KernelGlobals* kg = &e->kg;
    ShadingData sd = eval_point(kg, P, v3(0, 0, 1), v3(0, 0, 1), 0.0f, 0.0f, PATH_VOLUME);
    VolumeCoeffs v = volume_finalize(shader_eval_volume(kg, sd));
    v.sigma_t = v3_max(v.sigma_t, v.sigma_s);
    float st = (v.sigma_t.x + v.sigma_t.y + v.sigma_t.z) / 3.0f;
    out[0] = v3_is_finite(v.sigma_t) ? fmaxf(st, 0.0f) : 0.0f;
    float ss[3] = { v.sigma_s.x, v.sigma_s.y, v.sigma_s.z }, tt[3] = { v.sigma_t.x, v.sigma_t.y, v.sigma_t.z };
    float em[3] = { v.emission.x, v.emission.y, v.emission.z };
    for (int k = 0; k < 3; k++) {
        out[1 + k] = tt[k] > 1e-8f && isfinite(ss[k]) ? fminf(fmaxf(ss[k] / tt[k], 0.0f), 1.0f) : 0.0f;
        out[4 + k] = isfinite(em[k]) ? fmaxf(em[k], 0.0f) : 0.0f;
    }
}

void render_shader_eval_volume_coeffs(const RenderShaderEval* e, vec3 P, float out[10]) {
    const KernelGlobals* kg = &e->kg;
    ShadingData sd = eval_point(kg, P, v3(0, 0, 1), v3(0, 0, 1), 0.0f, 0.0f, PATH_VOLUME);
    VolumeCoeffs v = volume_finalize(shader_eval_volume(kg, sd));
    v.sigma_t = v3_max(v.sigma_t, v.sigma_s);
    vec3 c[3] = { v.sigma_t, v.sigma_s, v.emission };
    for (int i = 0; i < 3; i++) {
        bool ok = v3_is_finite(c[i]);
        out[i * 3] = ok ? fmaxf(c[i].x, 0.0f) : 0.0f;
        out[i * 3 + 1] = ok ? fmaxf(c[i].y, 0.0f) : 0.0f;
        out[i * 3 + 2] = ok ? fmaxf(c[i].z, 0.0f) : 0.0f;
    }
    out[9] = isfinite(v.g) ? fminf(fmaxf(v.g, -0.99f), 0.99f) : 0.0f;
}

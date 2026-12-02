// Mesh maps of a texture set (Substance Painter's Bake Mesh Maps): the low poly's UV islands are rasterized in tiles
// of 32x32 pixels (antialiasing = aa x aa samples per pixel), each sample is a point on the low poly; a ray from its
// cage (the averaged vertex normals, Substance's "Average Normals") finds the high poly, whose normal, position, IDs
// and occlusion fill the maps. Without a high poly the low poly is its own high poly.
//
// - Ray casting: a binned-SAH BVH of the high poly in world space (built with the top levels serial and the subtrees
//   on the thread pool), closest hit for the projection and the thickness, any hit for the occlusion.
// - Projection: from P + Nc * frontal along -Nc up to P - Nc * rear (Nc: the cage normal), the first hit from the
//   outside (Blender's cage extrusion and Marmoset's "furthest out" pick); a miss keeps the low poly.
// - Tangent space: the one Tlender's Normal Map node reads (svm_normal_map): per low triangle the UV tangent dPdu made
//   orthogonal to the shading normal (smooth corner normals or the face's normal, as render.c builds the triangles),
//   the bitangent cross(N, T) signed by the UV map's handedness (dvdP); DirectX flips it. Baking and reading back
//   through the node returns the high poly's normal (tested).
// - AO and bent normal: cosine-weighted rays around the high normal (Hammersley set rotated per pixel, spread over the
//   antialiasing samples so a pixel gets ao_rays in all), up to ao_distance. Thickness: the same rays into the
//   surface, the mean of min(hit distance, D) / D.
// - Curvature from the baked normals and positions (the divergence of the normal over the surface): for neighbor
//   pixels j of i on the same surface, κ ≈ mean of dot(n_j - n_i, p_j - p_i) / |p_j - p_i|² (exactly 1/R on a sphere).
// - Dilation: the empty pixels next to filled ones take their average, `dilation` passes (Substance's dilation).
#include "meshmaps.h"

#include <float.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "material.h"
#include "math3d.h"
#include "meshmaps_gpu.h"
#include "mesh.h"
#include "platform.h"
#include "scene.h"
#include "sculpt.h"
#include "tasks.h"

#define MM_MIN(a, b) ((a) < (b) ? (a) : (b))
#define MM_MAX(a, b) ((a) > (b) ? (a) : (b))

static inline vec3 mm_neg(vec3 a) { return v3(-a.x, -a.y, -a.z); }

void teximage_free(TexImage* im) {
    if (!im) return;
    free(im->data);
    memset(im, 0, sizeof *im);
}

bool teximage_alloc(TexImage* im, int w, int h, int channels) {
    teximage_free(im);
    if (w <= 0 || h <= 0 || channels <= 0) return false;
    im->data = calloc((size_t)w * h * channels, sizeof(float));
    if (!im->data) return false;
    im->width = w;
    im->height = h;
    im->channels = channels;
    return true;
}

void meshmaps_free(MeshMapSet* maps) {
    if (!maps) return;
    for (int i = 0; i < MESHMAP_COUNT; i++) teximage_free(&maps->map[i]);
}

static const int g_channels[MESHMAP_COUNT] = { 3, 3, 3, 1, 1, 3, 1, 1, 3, 1 };

int meshmaps_channels(MeshMapType t) { return t >= 0 && t < MESHMAP_COUNT ? g_channels[t] : 0; }

void meshmaps_settings_default(MeshMapSettings* set) {
    memset(set, 0, sizeof *set);
    set->width = set->height = 2048;
    set->uv_tile = 0;
    set->material_slot = -1;
    set->map_mask = (1u << MESHMAP_COUNT) - 1u;
    set->high_count = 0;
    set->match_by_name = false;
    set->max_frontal = 0.01f;
    set->max_rear = 0.01f;
    set->antialiasing = 1;
    set->ao_rays = 64;
    set->ao_distance = 0.1f;
    set->dilation = 16;
    set->id_source = 0;
    set->normal_directx = false;
    set->thickness_distance = 0.25f;
    set->curvature_scale = 0.02f;
    set->seed = 0;
    set->cage_reach = 4.0f;
}

// --- Hashing and sample sets ------------------------------------------------------------------------------------

static inline uint32_t mm_hash(uint32_t x) { // lowbias32
    x ^= x >> 16;
    x *= 0x7feb352dU;
    x ^= x >> 15;
    x *= 0x846ca68bU;
    x ^= x >> 16;
    return x;
}
static inline float mm_u01(uint32_t h) { return (float)(h >> 8) * (1.0f / 16777216.0f); }
static inline float radical_inverse(uint32_t i) {
    i = (i << 16) | (i >> 16);
    i = ((i & 0x55555555u) << 1) | ((i & 0xAAAAAAAAu) >> 1);
    i = ((i & 0x33333333u) << 2) | ((i & 0xCCCCCCCCu) >> 2);
    i = ((i & 0x0F0F0F0Fu) << 4) | ((i & 0xF0F0F0F0u) >> 4);
    i = ((i & 0x00FF00FFu) << 8) | ((i & 0xFF00FF00u) >> 8);
    return (float)i * 2.3283064365386963e-10f;
}

// Cosine-weighted direction around n from (u1, u2).
static inline vec3 cosine_dir(vec3 n, float u1, float u2) {
    float s = n.z >= 0.0f ? 1.0f : -1.0f;
    float a = -1.0f / (s + n.z), bb = n.x * n.y * a;
    vec3 t = v3(1.0f + s * n.x * n.x * a, s * bb, -s * n.x), b = v3(bb, s + n.y * n.y * a, -n.y);
    float r = sqrtf(u1), phi = 6.28318530718f * u2;
    float x = r * cosf(phi), y = r * sinf(phi), z = sqrtf(MM_MAX(0.0f, 1.0f - u1));
    return v3(t.x * x + b.x * y + n.x * z, t.y * x + b.y * y + n.y * z, t.z * x + b.z * y + n.z * z);
}

// --- BVH ---------------------------------------------------------------------------------------------------------

typedef struct BNode {
    float lo[3];
    uint32_t a; // leaf: first triangle (leaf order); inner: first child (the second is a + 1)
    float hi[3];
    uint32_t n; // triangles in the leaf, 0: inner
} BNode;

typedef struct BTri {
    float p0[3], e1[3], e2[3];
} BTri;

typedef struct Bvh {
    BNode* nodes;
    uint32_t node_count;
    BTri* tris;     // leaf order
    uint32_t* id;   // leaf order -> source triangle
    uint32_t ntri;
} Bvh;

typedef struct BuildRef {
    float lo[3], hi[3], c[3];
} BuildRef;

#define BVH_BINS 16
#define BVH_LEAF 4

typedef struct BuildCtx {
    const BuildRef* ref;
    uint32_t* idx;
} BuildCtx;

static void range_bounds(const BuildCtx* b, uint32_t begin, uint32_t end, float lo[3], float hi[3], float clo[3],
                         float chi[3]) {
    for (int k = 0; k < 3; k++) lo[k] = clo[k] = FLT_MAX, hi[k] = chi[k] = -FLT_MAX;
    for (uint32_t i = begin; i < end; i++) {
        const BuildRef* r = &b->ref[b->idx[i]];
        for (int k = 0; k < 3; k++) {
            lo[k] = MM_MIN(lo[k], r->lo[k]);
            hi[k] = MM_MAX(hi[k], r->hi[k]);
            clo[k] = MM_MIN(clo[k], r->c[k]);
            chi[k] = MM_MAX(chi[k], r->c[k]);
        }
    }
}

static inline float half_area(const float lo[3], const float hi[3]) {
    float dx = hi[0] - lo[0], dy = hi[1] - lo[1], dz = hi[2] - lo[2];
    if (dx < 0) return 0.0f;
    return dx * dy + dy * dz + dz * dx;
}

// Binned SAH split of [begin, end): the partition point, or 0 for a leaf. Bounds of the range given.
static uint32_t bvh_split(const BuildCtx* b, uint32_t begin, uint32_t end, const float lo[3], const float hi[3],
                          const float clo[3], const float chi[3], bool force) {
    uint32_t n = end - begin;
    if (n <= 1) return 0;
    int best_axis = -1, best_bin = 0;
    float best_cost = FLT_MAX;
    for (int axis = 0; axis < 3; axis++) {
        float ext = chi[axis] - clo[axis];
        if (!(ext > 1e-30f)) continue;
        float scale = (float)BVH_BINS / ext;
        uint32_t cnt[BVH_BINS] = { 0 };
        float blo[BVH_BINS][3], bhi[BVH_BINS][3];
        for (int i = 0; i < BVH_BINS; i++)
            for (int k = 0; k < 3; k++) blo[i][k] = FLT_MAX, bhi[i][k] = -FLT_MAX;
        for (uint32_t i = begin; i < end; i++) {
            const BuildRef* r = &b->ref[b->idx[i]];
            int bi = (int)((r->c[axis] - clo[axis]) * scale);
            bi = bi < 0 ? 0 : (bi >= BVH_BINS ? BVH_BINS - 1 : bi);
            cnt[bi]++;
            for (int k = 0; k < 3; k++) {
                blo[bi][k] = MM_MIN(blo[bi][k], r->lo[k]);
                bhi[bi][k] = MM_MAX(bhi[bi][k], r->hi[k]);
            }
        }
        float rarea[BVH_BINS];
        uint32_t rcnt[BVH_BINS];
        float alo[3] = { FLT_MAX, FLT_MAX, FLT_MAX }, ahi[3] = { -FLT_MAX, -FLT_MAX, -FLT_MAX };
        uint32_t ac = 0;
        for (int i = BVH_BINS - 1; i > 0; i--) {
            ac += cnt[i];
            for (int k = 0; k < 3; k++) alo[k] = MM_MIN(alo[k], blo[i][k]), ahi[k] = MM_MAX(ahi[k], bhi[i][k]);
            rarea[i] = half_area(alo, ahi);
            rcnt[i] = ac;
        }
        for (int k = 0; k < 3; k++) alo[k] = FLT_MAX, ahi[k] = -FLT_MAX;
        ac = 0;
        for (int i = 0; i < BVH_BINS - 1; i++) {
            ac += cnt[i];
            for (int k = 0; k < 3; k++) alo[k] = MM_MIN(alo[k], blo[i][k]), ahi[k] = MM_MAX(ahi[k], bhi[i][k]);
            if (ac == 0 || rcnt[i + 1] == 0) continue;
            float cost = half_area(alo, ahi) * (float)ac + rarea[i + 1] * (float)rcnt[i + 1];
            if (cost < best_cost) best_cost = cost, best_axis = axis, best_bin = i;
        }
    }
    uint32_t mid;
    if (best_axis < 0) {
        if (!force && n <= 16) return 0;
        mid = begin + n / 2; // every centroid in the same place: split in two
        return mid;
    }
    float leaf_cost = half_area(lo, hi) * (float)n;
    if (!force && n <= BVH_LEAF) return 0;
    if (!force && n <= 16 && leaf_cost <= best_cost + half_area(lo, hi) * 0.5f) return 0;
    float scale = (float)BVH_BINS / (chi[best_axis] - clo[best_axis]);
    uint32_t i = begin, j = end;
    while (i < j) {
        const BuildRef* r = &b->ref[b->idx[i]];
        int bi = (int)((r->c[best_axis] - clo[best_axis]) * scale);
        bi = bi < 0 ? 0 : (bi >= BVH_BINS ? BVH_BINS - 1 : bi);
        if (bi <= best_bin) i++;
        else {
            j--;
            uint32_t t = b->idx[i];
            b->idx[i] = b->idx[j];
            b->idx[j] = t;
        }
    }
    mid = i;
    if (mid == begin || mid == end) mid = begin + n / 2;
    return mid;
}

// A subtree built into its own array: node 0 is its root.
typedef struct SubTree {
    uint32_t begin, end;
    uint32_t top_slot; // the top-level node it replaces
    BNode* nodes;
    uint32_t count;
    bool ok;
} SubTree;

static void build_rec(const BuildCtx* b, BNode* nodes, uint32_t* count, uint32_t node, uint32_t begin, uint32_t end,
                      int depth) {
    float lo[3], hi[3], clo[3], chi[3];
    range_bounds(b, begin, end, lo, hi, clo, chi);
    BNode* nd = &nodes[node];
    memcpy(nd->lo, lo, sizeof lo);
    memcpy(nd->hi, hi, sizeof hi);
    uint32_t mid = depth < 60 ? bvh_split(b, begin, end, lo, hi, clo, chi, false) : 0;
    if (!mid) {
        nd->a = begin;
        nd->n = end - begin;
        return;
    }
    uint32_t c = *count;
    *count += 2;
    nd->a = c;
    nd->n = 0;
    build_rec(b, nodes, count, c, begin, mid, depth + 1);
    build_rec(b, nodes, count, c + 1, mid, end, depth + 1);
}

typedef struct SubJobs {
    const BuildCtx* b;
    SubTree* st;
} SubJobs;

static void sub_job(void* arg, int i) {
    SubJobs* j = arg;
    SubTree* t = &j->st[i];
    uint32_t n = t->end - t->begin;
    t->nodes = malloc(sizeof(BNode) * (size_t)(2 * n + 1));
    if (!t->nodes) return;
    t->count = 1;
    build_rec(j->b, t->nodes, &t->count, 0, t->begin, t->end, 8);
    t->ok = true;
}

typedef struct PackJob {
    Bvh* bvh;
    const vec3* p;
} PackJob;

static void pack_job(void* arg, int blk) {
    PackJob* j = arg;
    uint32_t a = (uint32_t)blk * 65536u, e = MM_MIN(a + 65536u, j->bvh->ntri);
    for (uint32_t i = a; i < e; i++) {
        uint32_t t = j->bvh->id[i];
        vec3 p0 = j->p[3 * t], p1 = j->p[3 * t + 1], p2 = j->p[3 * t + 2];
        BTri* bt = &j->bvh->tris[i];
        bt->p0[0] = p0.x, bt->p0[1] = p0.y, bt->p0[2] = p0.z;
        bt->e1[0] = p1.x - p0.x, bt->e1[1] = p1.y - p0.y, bt->e1[2] = p1.z - p0.z;
        bt->e2[0] = p2.x - p0.x, bt->e2[1] = p2.y - p0.y, bt->e2[2] = p2.z - p0.z;
    }
}

typedef struct RefJob {
    BuildRef* ref;
    const vec3* p;
    uint32_t n;
} RefJob;

static void ref_job(void* arg, int blk) {
    RefJob* j = arg;
    uint32_t a = (uint32_t)blk * 65536u, e = MM_MIN(a + 65536u, j->n);
    for (uint32_t i = a; i < e; i++) {
        vec3 p0 = j->p[3 * i], p1 = j->p[3 * i + 1], p2 = j->p[3 * i + 2];
        BuildRef* r = &j->ref[i];
        r->lo[0] = MM_MIN(p0.x, MM_MIN(p1.x, p2.x)), r->hi[0] = MM_MAX(p0.x, MM_MAX(p1.x, p2.x));
        r->lo[1] = MM_MIN(p0.y, MM_MIN(p1.y, p2.y)), r->hi[1] = MM_MAX(p0.y, MM_MAX(p1.y, p2.y));
        r->lo[2] = MM_MIN(p0.z, MM_MIN(p1.z, p2.z)), r->hi[2] = MM_MAX(p0.z, MM_MAX(p1.z, p2.z));
        for (int k = 0; k < 3; k++) r->c[k] = 0.5f * (r->lo[k] + r->hi[k]);
    }
}

static void bvh_free(Bvh* b) {
    free(b->nodes);
    free(b->tris);
    free(b->id);
    memset(b, 0, sizeof *b);
}

typedef struct TopJob {
    const BuildCtx* b;
    BNode* top;
    uint32_t (*range)[2];
    uint32_t* mids; // 0: the node becomes a subtree
    uint32_t first, target;
} TopJob;

static void top_job(void* arg, int i) {
    TopJob* j = arg;
    uint32_t k = j->first + (uint32_t)i, begin = j->range[k][0], end = j->range[k][1];
    float lo[3], hi[3], clo[3], chi[3];
    range_bounds(j->b, begin, end, lo, hi, clo, chi);
    memcpy(j->top[k].lo, lo, sizeof lo);
    memcpy(j->top[k].hi, hi, sizeof hi);
    j->mids[k] = end - begin <= j->target ? 0 : bvh_split(j->b, begin, end, lo, hi, clo, chi, true);
}

// Triangles p[3 * i .. 3 * i + 2] (world).
static bool bvh_build(Bvh* bvh, const vec3* p, uint32_t ntri) {
    memset(bvh, 0, sizeof *bvh);
    if (ntri == 0) return true;
    BuildRef* ref = malloc(sizeof *ref * ntri);
    bvh->id = malloc(sizeof(uint32_t) * ntri);
    if (!ref || !bvh->id) {
        free(ref);
        bvh_free(bvh);
        return false;
    }
    bvh->ntri = ntri;
    int blocks = (int)((ntri + 65535u) / 65536u);
    RefJob rj = { ref, p, ntri };
    tl_parallel_for(blocks, ref_job, &rj);
    for (uint32_t i = 0; i < ntri; i++) bvh->id[i] = i;
    BuildCtx b = { ref, bvh->id };

    // Top levels breadth first, a level's nodes in parallel (their ranges are disjoint), until the pending ranges are
    // small enough for the pool.
    uint32_t target = MM_MAX(4096u, ntri / (uint32_t)(tl_pool_threads() * 8));
    uint32_t top_cap = 64, top_count = 1, sub_cap = 64, sub_count = 0;
    BNode* top = malloc(sizeof *top * top_cap);
    uint32_t(*range)[2] = malloc(sizeof *range * top_cap);
    uint32_t* mids = malloc(sizeof(uint32_t) * top_cap);
    SubTree* st = malloc(sizeof *st * sub_cap);
    bool ok = top && range && st && mids;
    if (ok) {
        range[0][0] = 0, range[0][1] = ntri;
        for (uint32_t lb = 0, le = 1; lb < le && ok; lb = le, le = top_count) {
            TopJob tj = { &b, top, range, mids, lb, target };
            tl_parallel_for((int)(le - lb), top_job, &tj);
            for (uint32_t k = lb; k < le && ok; k++) {
                uint32_t begin = range[k][0], end = range[k][1];
                if (!mids[k]) { // a subtree for the pool
                    if (sub_count == sub_cap) {
                        SubTree* g = realloc(st, sizeof *st * (sub_cap *= 2));
                        if (!g) { ok = false; break; }
                        st = g;
                    }
                    SubTree t = { begin, end, k, NULL, 0, false };
                    st[sub_count++] = t;
                    top[k].a = top[k].n = 0;
                    continue;
                }
                if (top_count + 2 > top_cap) {
                    top_cap *= 2;
                    BNode* g = realloc(top, sizeof *top * top_cap);
                    uint32_t(*gr)[2] = realloc(range, sizeof *range * top_cap);
                    uint32_t* gm = realloc(mids, sizeof(uint32_t) * top_cap);
                    if (g) top = g;
                    if (gr) range = gr;
                    if (gm) mids = gm;
                    if (!g || !gr || !gm) { ok = false; break; }
                }
                top[k].a = top_count;
                top[k].n = 0;
                range[top_count][0] = begin, range[top_count][1] = mids[k];
                range[top_count + 1][0] = mids[k], range[top_count + 1][1] = end;
                top_count += 2;
            }
        }
    }
    free(mids);
    if (ok) {
        SubJobs sj = { &b, st };
        tl_parallel_for((int)sub_count, sub_job, &sj);
        uint32_t total = top_count;
        for (uint32_t i = 0; i < sub_count; i++) {
            if (!st[i].ok) ok = false;
            else total += st[i].count - 1;
        }
        if (ok) bvh->nodes = malloc(sizeof(BNode) * total);
        if (ok && bvh->nodes) {
            memcpy(bvh->nodes, top, sizeof(BNode) * top_count);
            uint32_t base = top_count;
            for (uint32_t i = 0; i < sub_count; i++) {
                SubTree* t = &st[i];
                // local node c >= 1 goes to base + c - 1; the root to its top slot
                for (uint32_t c = 0; c < t->count; c++) {
                    BNode nd = t->nodes[c];
                    if (nd.n == 0) nd.a = base + nd.a - 1;
                    bvh->nodes[c == 0 ? t->top_slot : base + c - 1] = nd;
                }
                base += t->count - 1;
            }
            bvh->node_count = total;
        } else ok = false;
    }
    if (st)
        for (uint32_t i = 0; i < sub_count; i++) free(st[i].nodes);
    free(st);
    free(top);
    free(range);
    free(ref);
    if (ok) {
        bvh->tris = malloc(sizeof(BTri) * ntri);
        if (!bvh->tris) ok = false;
        else {
            PackJob pj = { bvh, p };
            tl_parallel_for(blocks, pack_job, &pj);
        }
    }
    if (!ok) bvh_free(bvh);
    return ok;
}

typedef struct Ray {
    float o[3], d[3], inv[3];
} Ray;

static inline Ray make_ray(vec3 o, vec3 d) {
    Ray r;
    r.o[0] = o.x, r.o[1] = o.y, r.o[2] = o.z;
    r.d[0] = d.x, r.d[1] = d.y, r.d[2] = d.z;
    for (int k = 0; k < 3; k++) {
        float v = r.d[k];
        r.inv[k] = fabsf(v) > 1e-30f ? 1.0f / v : (v < 0 ? -1e30f : 1e30f);
    }
    return r;
}

static inline bool node_hit(const BNode* nd, const Ray* r, float tmax, float* tnear) {
    float t0 = (nd->lo[0] - r->o[0]) * r->inv[0], t1 = (nd->hi[0] - r->o[0]) * r->inv[0];
    float tmin_ = MM_MIN(t0, t1), tmax_ = MM_MAX(t0, t1);
    t0 = (nd->lo[1] - r->o[1]) * r->inv[1], t1 = (nd->hi[1] - r->o[1]) * r->inv[1];
    float a = MM_MIN(t0, t1), c = MM_MAX(t0, t1);
    tmin_ = MM_MAX(tmin_, a), tmax_ = MM_MIN(tmax_, c);
    t0 = (nd->lo[2] - r->o[2]) * r->inv[2], t1 = (nd->hi[2] - r->o[2]) * r->inv[2];
    a = MM_MIN(t0, t1), c = MM_MAX(t0, t1);
    tmin_ = MM_MAX(tmin_, a), tmax_ = MM_MIN(tmax_, c);
    tmin_ = MM_MAX(tmin_, 0.0f);
    tmax_ = MM_MIN(tmax_, tmax);
    *tnear = tmin_;
    return tmin_ <= tmax_;
}

// Möller-Trumbore, both sides. t in (tmin, tbest).
static inline bool tri_hit(const BTri* t, const Ray* r, float tmin, float tbest, float* tt, float* uu, float* vv) {
    float px = r->d[1] * t->e2[2] - r->d[2] * t->e2[1];
    float py = r->d[2] * t->e2[0] - r->d[0] * t->e2[2];
    float pz = r->d[0] * t->e2[1] - r->d[1] * t->e2[0];
    float det = t->e1[0] * px + t->e1[1] * py + t->e1[2] * pz;
    if (fabsf(det) < 1e-30f) return false;
    float inv = 1.0f / det;
    float sx = r->o[0] - t->p0[0], sy = r->o[1] - t->p0[1], sz = r->o[2] - t->p0[2];
    float u = (sx * px + sy * py + sz * pz) * inv;
    if (u < 0.0f || u > 1.0f) return false;
    float qx = sy * t->e1[2] - sz * t->e1[1];
    float qy = sz * t->e1[0] - sx * t->e1[2];
    float qz = sx * t->e1[1] - sy * t->e1[0];
    float v = (r->d[0] * qx + r->d[1] * qy + r->d[2] * qz) * inv;
    if (v < 0.0f || u + v > 1.0f) return false;
    float d = (t->e2[0] * qx + t->e2[1] * qy + t->e2[2] * qz) * inv;
    if (!(d > tmin && d < tbest)) return false;
    *tt = d, *uu = u, *vv = v;
    return true;
}

// Closest hit in (tmin, tmax): the source triangle (UINT32_MAX none) and its barycentrics (of corners 1 and 2).
static uint32_t bvh_closest(const Bvh* b, vec3 o, vec3 d, float tmin, float tmax, float* t_out, float* u_out,
                            float* v_out) {
    if (!b->node_count) return UINT32_MAX;
    Ray r = make_ray(o, d);
    uint32_t stack[64];
    int sp = 0;
    uint32_t node = 0, best = UINT32_MAX;
    float tbest = tmax, tn;
    if (!node_hit(&b->nodes[0], &r, tbest, &tn)) return UINT32_MAX;
    for (;;) {
        const BNode* nd = &b->nodes[node];
        if (nd->n) {
            for (uint32_t i = nd->a, e = nd->a + nd->n; i < e; i++) {
                float t, u, v;
                if (tri_hit(&b->tris[i], &r, tmin, tbest, &t, &u, &v)) tbest = t, best = i, *u_out = u, *v_out = v;
            }
        } else {
            float ta, tb;
            bool ha = node_hit(&b->nodes[nd->a], &r, tbest, &ta), hb = node_hit(&b->nodes[nd->a + 1], &r, tbest, &tb);
            if (ha && hb) {
                uint32_t nearer = ta <= tb ? nd->a : nd->a + 1;
                if (sp < 64) stack[sp++] = nearer == nd->a ? nd->a + 1 : nd->a;
                node = nearer;
                continue;
            }
            if (ha || hb) {
                node = ha ? nd->a : nd->a + 1;
                continue;
            }
        }
        // pop, skipping nodes beyond the best hit
        bool found = false;
        while (sp > 0) {
            uint32_t c = stack[--sp];
            if (node_hit(&b->nodes[c], &r, tbest, &tn)) {
                node = c;
                found = true;
                break;
            }
        }
        if (!found) break;
    }
    if (best == UINT32_MAX) return UINT32_MAX;
    *t_out = tbest;
    return b->id[best];
}

static bool bvh_occluded(const Bvh* b, vec3 o, vec3 d, float tmin, float tmax) {
    if (!b->node_count) return false;
    Ray r = make_ray(o, d);
    uint32_t stack[64];
    int sp = 0;
    uint32_t node = 0;
    float tn;
    if (!node_hit(&b->nodes[0], &r, tmax, &tn)) return false;
    for (;;) {
        const BNode* nd = &b->nodes[node];
        if (nd->n) {
            for (uint32_t i = nd->a, e = nd->a + nd->n; i < e; i++) {
                float t, u, v;
                if (tri_hit(&b->tris[i], &r, tmin, tmax, &t, &u, &v)) return true;
            }
        } else {
            float ta, tb;
            bool ha = node_hit(&b->nodes[nd->a], &r, tmax, &ta), hb = node_hit(&b->nodes[nd->a + 1], &r, tmax, &tb);
            if (ha && hb) {
                uint32_t nearer = ta <= tb ? nd->a : nd->a + 1;
                if (sp < 64) stack[sp++] = nearer == nd->a ? nd->a + 1 : nd->a;
                node = nearer;
                continue;
            }
            if (ha || hb) {
                node = ha ? nd->a : nd->a + 1;
                continue;
            }
        }
        if (sp == 0) break;
        node = stack[--sp];
    }
    return false;
}

// --- Triangles of the objects ------------------------------------------------------------------------------------

// The high poly side: world triangles, their shading normals (corner normals as render.c makes them) and ID colors.
typedef struct HighSet {
    vec3* p;      // 3 per triangle
    vec3* n;      // 3 per triangle: shading normals
    uint32_t* idc; // per triangle: ID color (RGBA8)
    uint32_t ntri, cap;
} HighSet;

// The low poly side: the triangles that are baked.
typedef struct LowTri {
    vec3 p[3], n[3], c[3]; // world positions, shading normals, cage normals
    float uv[3][2];        // already moved into the tile
    vec3 dpdu, dvdp;       // the Normal Map node's tangent and UV gradient (svm_normal_map)
    float texel;           // world size of one pixel on it
    float a[3], bu[3], bv[3]; // barycentric weight k = a[k] + bu[k] * u + bv[k] * v (pixels)
    uint32_t idc;          // its ID color (without a high poly)
    uint32_t v[3];         // its mesh vertices (the sharp edges)
    float ek[3];           // edge c (v[c], v[c + 1]): its sharpness, + convex, - concave, 0 smooth (low_edges)
} LowTri;

static uint32_t pack_rgb(float r, float g, float b) {
    uint32_t R = (uint32_t)(MM_MAX(0.0f, MM_MIN(1.0f, r)) * 255.0f + 0.5f);
    uint32_t G = (uint32_t)(MM_MAX(0.0f, MM_MIN(1.0f, g)) * 255.0f + 0.5f);
    uint32_t B = (uint32_t)(MM_MAX(0.0f, MM_MIN(1.0f, b)) * 255.0f + 0.5f);
    return R | (G << 8) | (B << 16) | 0xFF000000u;
}

// A color from an id: a hue walking by the golden ratio, saturated and bright (the ID map's distinct colors).
static uint32_t id_color(uint32_t id) {
    float h = mm_u01(mm_hash(id * 0x9E3779B9u + 0x632BE5ABu)) * 6.0f;
    float s = 0.55f + 0.4f * mm_u01(mm_hash(id + 0x2545F491u)), v = 0.85f + 0.15f * mm_u01(mm_hash(id ^ 0x85EBCA6Bu));
    int i = (int)h;
    float f = h - (float)i, p = v * (1 - s), q = v * (1 - s * f), t = v * (1 - s * (1 - f));
    float r, g, b;
    switch (i % 6) {
    case 0: r = v, g = t, b = p; break;
    case 1: r = q, g = v, b = p; break;
    case 2: r = p, g = v, b = t; break;
    case 3: r = p, g = q, b = v; break;
    case 4: r = t, g = p, b = v; break;
    default: r = v, g = p, b = q; break;
    }
    return pack_rgb(r, g, b);
}

static uint32_t name_hash(const char* s) {
    uint32_t h = 2166136261u;
    for (; *s; s++) h = (h ^ (uint8_t)*s) * 16777619u;
    return h;
}

static uint32_t uf_find(uint32_t* p, uint32_t x) {
    while (p[x] != x) {
        p[x] = p[p[x]];
        x = p[x];
    }
    return x;
}

// Normal matrix (inverse transpose) of a world matrix.
static mat4 normal_matrix(mat4 model) {
    mat4 inv, nm;
    if (!mat4_inverse(model, &inv)) inv = mat4_identity();
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++) nm.m[c * 4 + r] = inv.m[r * 4 + c];
    return nm;
}

static bool high_grow(HighSet* h, uint32_t more) {
    if (h->ntri + more <= h->cap) return true;
    uint32_t cap = MM_MAX(h->cap * 2, h->ntri + more);
    vec3* p = realloc(h->p, sizeof(vec3) * 3 * (size_t)cap);
    if (p) h->p = p;
    vec3* n = realloc(h->n, sizeof(vec3) * 3 * (size_t)cap);
    if (n) h->n = n;
    uint32_t* c = realloc(h->idc, sizeof(uint32_t) * cap);
    if (c) h->idc = c;
    if (!p || !n || !c) return false;
    h->cap = cap;
    return true;
}

// Visits every render triangle of a mesh object as render.c makes them: corners (loops), shading normals.
typedef void (*TriVisit)(void* user, uint32_t face, const uint32_t corner[3], const vec3 p[3], const vec3 n[3]);

static void visit_triangles(const Mesh* m, mat4 model, TriVisit fn, void* user) {
    mat4 nm = normal_matrix(model);
    bool smooth = m->normals_domain != MESH_NORMALS_FACE && m->rvert_count == m->loop_count;
    bool custom = m->wn.on && m->rvert_count == m->loop_count;
    uint32_t small[3 * 62];
    for (uint32_t fi = 0, rb = 0; fi < m->face_count; rb += m->face_size[fi], fi++) {
        uint32_t fs = m->face_start[fi], n = m->face_size[fi];
        if (n < 3) continue;
        bool face_smooth = custom || (smooth && mesh_face_smooth(m, fi));
        vec3 fnorm = v3_norm(mat4_mul_dir(nm, mesh_face_normal(m, fi)));
        uint32_t* tris = n <= 64 ? small : malloc(sizeof *tris * 3 * (n - 2));
        if (!tris) continue;
        mesh_face_triangles(m, fi, fs, tris);
        for (uint32_t k = 0; k + 2 < n; k++) {
            uint32_t corner[3] = { tris[3 * k], tris[3 * k + 1], tris[3 * k + 2] };
            vec3 p[3], nn[3];
            for (int c = 0; c < 3; c++) {
                p[c] = mat4_mul_point(model, m->co[m->loops[corner[c]]]);
                if (face_smooth) {
                    const float* cn = m->rverts[rb + (corner[c] - fs)].nrm;
                    nn[c] = v3_norm(mat4_mul_dir(nm, v3(cn[0], cn[1], cn[2])));
                } else nn[c] = fnorm;
            }
            if (v3_len(v3_cross(v3_sub(p[1], p[0]), v3_sub(p[2], p[0]))) < 1e-14f) continue;
            fn(user, fi, corner, p, nn);
        }
        if (tris != small) free(tris);
    }
}

typedef struct HighVisit {
    HighSet* h;
    const Scene* s;
    const Object* o;
    const Mesh* m;
    int obj;
    int id_source;
    const uint32_t* part; // per vertex: its loose part (id_source 3)
    const int32_t* fset;
    int fset_seed;
    bool fail;
} HighVisit;

static uint32_t face_id_color(const HighVisit* v, uint32_t face, uint32_t corner0) {
    switch (v->id_source) {
    case 1: return id_color(name_hash(v->o->name));
    case 2: {
        int fs = v->fset ? v->fset[face] : 1;
        float rgb[3];
        sculpt_fset_color(fs, v->fset_seed, rgb);
        return pack_rgb(rgb[0], rgb[1], rgb[2]);
    }
    case 3: return id_color(v->part ? v->part[v->m->loops[corner0]] * 7919u + (uint32_t)v->obj * 104729u : 0u);
    default: {
        int mi = object_material(v->o, v->m->face_mat ? v->m->face_mat[face] : 0);
        if (mi >= 0 && mi < v->s->material_count) {
            float c[3];
            material_viewport_color(&v->s->materials[mi], c);
            return pack_rgb(c[0], c[1], c[2]);
        }
        return pack_rgb(v->o->color[0], v->o->color[1], v->o->color[2]);
    }
    }
}

// What the ID colors of an object's faces need (its loose parts, face sets). False without memory.
static bool id_ctx_init(HighVisit* v, HighSet* h, const Scene* s, int oi, const Mesh* m, int id_source) {
    memset(v, 0, sizeof *v);
    v->h = h, v->s = s, v->o = &s->objects[oi], v->m = m, v->obj = oi, v->id_source = id_source;
    if (id_source == 3 && m->vert_count) { // loose parts: union of the vertices of each face
        uint32_t* part = malloc(sizeof(uint32_t) * m->vert_count);
        if (!part) return false;
        for (uint32_t i = 0; i < m->vert_count; i++) part[i] = i;
        for (uint32_t f = 0; f < m->face_count; f++) {
            uint32_t fs = m->face_start[f], a = uf_find(part, m->loops[fs]);
            for (uint32_t k = 1; k < m->face_size[f]; k++) {
                uint32_t b = uf_find(part, m->loops[fs + k]);
                if (a != b) part[b] = a;
            }
        }
        for (uint32_t i = 0; i < m->vert_count; i++) part[i] = uf_find(part, i);
        v->part = part;
    }
    if (id_source == 2 && m->sd) {
        v->fset = sculpt_fsets(m);
        v->fset_seed = m->sd->fset_seed;
    }
    return true;
}

// The triangles of a high object in parallel (blocks of faces at known offsets: every triangle of every face is kept,
// a degenerate one is never hit). The same corners and normals as visit_triangles / render.c.
typedef struct HighFill {
    HighSet* h;
    const HighVisit* v;
    const Mesh* m;
    mat4 model, nm;
    const uint32_t* tri_start; // per face block: its first triangle
    const uint32_t* rv_start;  // and its first render vertex (rverts are per corner, in face order)
    bool smooth, custom;
    volatile int32_t fail;
} HighFill;

#define HIGH_BLOCK 4096u

static void high_fill_job(void* arg, int blk) {
    HighFill* f = arg;
    const Mesh* m = f->m;
    uint32_t f0 = (uint32_t)blk * HIGH_BLOCK, f1 = MM_MIN(f0 + HIGH_BLOCK, m->face_count);
    uint32_t t = f->tri_start[blk], rb = f->rv_start[blk];
    uint32_t small[3 * 62];
    for (uint32_t fi = f0; fi < f1; rb += m->face_size[fi], fi++) {
        uint32_t fs = m->face_start[fi], n = m->face_size[fi];
        if (n < 3) continue;
        bool face_smooth = f->custom || (f->smooth && mesh_face_smooth(m, fi));
        vec3 fnorm = v3_norm(mat4_mul_dir(f->nm, mesh_face_normal(m, fi)));
        uint32_t* tris = n <= 64 ? small : malloc(sizeof *tris * 3 * (n - 2));
        if (!tris) {
            tl_atomic_store(&f->fail, 1);
            return;
        }
        mesh_face_triangles(m, fi, fs, tris);
        uint32_t idc = face_id_color(f->v, fi, m->face_start[fi]);
        for (uint32_t k = 0; k + 2 < n; k++, t++) {
            for (int c = 0; c < 3; c++) {
                uint32_t corner = tris[3 * k + c];
                f->h->p[3 * t + c] = mat4_mul_point(f->model, m->co[m->loops[corner]]);
                if (face_smooth) {
                    const float* cn = m->rverts[rb + (corner - fs)].nrm;
                    f->h->n[3 * t + c] = v3_norm(mat4_mul_dir(f->nm, v3(cn[0], cn[1], cn[2])));
                } else f->h->n[3 * t + c] = fnorm;
            }
            f->h->idc[t] = idc;
        }
        if (tris != small) free(tris);
    }
}

static bool add_high_object(HighSet* h, const Scene* s, int oi, int id_source) {
    const Object* o = &s->objects[oi];
    const Mesh* m = object_eval_mesh(s, o);
    if (!m || m->face_count == 0) return true;
    HighVisit v;
    if (!id_ctx_init(&v, h, s, oi, m, id_source)) return false;
    int blocks = (int)((m->face_count + HIGH_BLOCK - 1) / HIGH_BLOCK);
    uint32_t* start = malloc(sizeof(uint32_t) * (size_t)(blocks + 1) * 2);
    bool ok = start != NULL;
    uint32_t total = 0, corners = 0;
    for (int b = 0; ok && b < blocks; b++) {
        start[b] = h->ntri + total, start[blocks + 1 + b] = corners;
        uint32_t f1 = MM_MIN((uint32_t)(b + 1) * HIGH_BLOCK, m->face_count);
        for (uint32_t fi = (uint32_t)b * HIGH_BLOCK; fi < f1; fi++)
            total += m->face_size[fi] >= 3 ? m->face_size[fi] - 2 : 0, corners += m->face_size[fi];
    }
    ok = ok && high_grow(h, total);
    if (ok) {
        mat4 model = object_matrix(o);
        HighFill f = { h, &v, m, model, normal_matrix(model), start, start + blocks + 1,
                       m->normals_domain != MESH_NORMALS_FACE && m->rvert_count == m->loop_count,
                       m->wn.on && m->rvert_count == m->loop_count, 0 };
        tl_parallel_for(blocks, high_fill_job, &f);
        ok = !f.fail;
        if (ok) h->ntri += total;
    }
    free(start);
    free((void*)v.part);
    return ok;
}
// --- Low poly ------------------------------------------------------------------------------------------------------

typedef struct LowVisit {
    const Mesh* m;
    mat4 model, nm;
    const vec3* cage;  // per vertex, world (averaged face normals)
    int slot;
    float tile_u, tile_v;
    int W, H;
    LowTri* tris;
    uint32_t count, cap;
    const HighVisit* idv; // the ID colors of its faces
    bool fail;
} LowVisit;

static void low_visit(void* user, uint32_t face, const uint32_t corner[3], const vec3 p[3], const vec3 n[3]) {
    LowVisit* v = user;
    const Mesh* m = v->m;
    if (v->fail) return;
    if (v->slot >= 0 && (m->face_mat ? m->face_mat[face] : 0) != v->slot) return;
    if (v->count == v->cap) {
        uint32_t cap = v->cap ? v->cap * 2 : 1024;
        LowTri* g = realloc(v->tris, sizeof *g * cap);
        if (!g) {
            v->fail = true;
            return;
        }
        v->tris = g, v->cap = cap;
    }
    LowTri* t = &v->tris[v->count];
    for (int c = 0; c < 3; c++) {
        t->p[c] = p[c];
        t->n[c] = n[c];
        t->c[c] = v->cage[m->loops[corner[c]]];
        t->v[c] = m->loops[corner[c]];
        t->ek[c] = 0.0f;
        t->uv[c][0] = (m->uv ? m->uv[corner[c]][0] : 0.0f) - v->tile_u;
        t->uv[c][1] = (m->uv ? m->uv[corner[c]][1] : 0.0f) - v->tile_v;
    }
    // The Normal Map node's tangent and UV gradient (shading_setup in kernel_integrator.h)
    vec3 e1 = v3_sub(p[1], p[0]), e2 = v3_sub(p[2], p[0]);
    float du1 = t->uv[1][0] - t->uv[0][0], dv1 = t->uv[1][1] - t->uv[0][1];
    float du2 = t->uv[2][0] - t->uv[0][0], dv2 = t->uv[2][1] - t->uv[0][1];
    float det = du1 * dv2 - dv1 * du2;
    t->dpdu = fabsf(det) > 1e-12f ? v3_norm(v3_scale(v3_sub(v3_scale(e1, dv2), v3_scale(e2, dv1)), 1.0f / det))
                                  : v3_norm(e1);
    vec3 nc = v3_cross(e1, e2);
    float nn = v3_dot(nc, nc);
    vec3 ga = nn > 0.0f ? v3_scale(v3_cross(e2, nc), 1.0f / nn) : v3(0, 0, 0);
    vec3 gb = nn > 0.0f ? v3_scale(v3_cross(nc, e1), 1.0f / nn) : v3(0, 0, 0);
    t->dvdp = v3_add(v3_scale(ga, dv1), v3_scale(gb, dv2));
    // UV (pixels) -> barycentrics
    float x0 = t->uv[0][0] * v->W, y0 = t->uv[0][1] * v->H;
    float x1 = t->uv[1][0] * v->W, y1 = t->uv[1][1] * v->H;
    float x2 = t->uv[2][0] * v->W, y2 = t->uv[2][1] * v->H;
    float d = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0);
    if (!(fabsf(d) > 1e-12f)) return; // no area in the UV map
    float id = 1.0f / d;
    // weight of corner 1: ((x - x0)(y2 - y0) - (x2 - x0)(y - y0)) / d; corner 2: ((x1 - x0)(y - y0) - (x - x0)(y1 - y0)) / d
    t->bu[1] = (y2 - y0) * id, t->bv[1] = -(x2 - x0) * id, t->a[1] = -(x0 * (y2 - y0) - (x2 - x0) * y0) * id;
    t->bu[2] = -(y1 - y0) * id, t->bv[2] = (x1 - x0) * id, t->a[2] = (-(x1 - x0) * y0 + x0 * (y1 - y0)) * id;
    t->bu[0] = -t->bu[1] - t->bu[2], t->bv[0] = -t->bv[1] - t->bv[2], t->a[0] = 1.0f - t->a[1] - t->a[2];
    float area3 = 0.5f * sqrtf(nn), areap = 0.5f * fabsf(d);
    t->texel = sqrtf(area3 / areap);
    t->idc = v->idv ? face_id_color(v->idv, face, corner[0]) : 0xFFFFFFFFu;
    v->count++;
}

// Sharp mesh edges (Substance's curvature from the mesh): each low triangle edge gets its convexity from the dihedral
// angle to the face across it (+ convex, - concave, 0 below ~15°), so the curvature also sees the hard edges that UV
// seams cut (the texel neighbors of the normal-based curvature are on the other side of the UV map there).
typedef struct EdgeEnt {
    uint64_t key;        // (min vertex + 1) << 32 | max vertex, 0 empty
    vec3 n[2], c[2];     // the normals and centroids of the (first two) triangles on it
    int count;
} EdgeEnt;

static vec3 mesh_tri_normal(const Mesh* m, uint32_t a, uint32_t b, uint32_t c, vec3* centroid) {
    vec3 pa = m->co[a], pb = m->co[b], pc = m->co[c];
    *centroid = v3_scale(v3_add(v3_add(pa, pb), pc), 1.0f / 3.0f);
    vec3 n = v3_cross(v3_sub(pb, pa), v3_sub(pc, pa));
    float l = v3_len(n);
    return l > 1e-20f ? v3_scale(n, 1.0f / l) : v3(0, 0, 0);
}

static void low_edges(const Mesh* m, LowTri* tris, uint32_t n) {
    uint32_t nt = m->rindex_count / 3;
    if (!m->co || !m->loops || !nt) return;
    size_t cap = 1;
    while (cap < (size_t)nt * 4) cap <<= 1;
    EdgeEnt* tab = calloc(cap, sizeof *tab);
    if (!tab) return;
    for (uint32_t t = 0; t < nt; t++) {
        uint32_t v[3];
        for (int k = 0; k < 3; k++) v[k] = m->loops[m->rindices[3 * t + k]];
        vec3 cen, nrm = mesh_tri_normal(m, v[0], v[1], v[2], &cen);
        for (int k = 0; k < 3; k++) {
            uint32_t a = v[k], b = v[(k + 1) % 3];
            if (a == b) continue;
            uint64_t key = ((uint64_t)(a < b ? a : b) + 1) << 32 | (a < b ? b : a);
            size_t h = (size_t)(key * 11400714819323198485ull) & (cap - 1);
            while (tab[h].key && tab[h].key != key) h = (h + 1) & (cap - 1);
            EdgeEnt* e = &tab[h];
            e->key = key;
            if (e->count < 2) e->n[e->count] = nrm, e->c[e->count] = cen;
            e->count++;
        }
    }
    const float lo = 0.966f, hi = 0.643f; // cos 15°, cos 50°: from smooth to fully sharp
    for (uint32_t i = 0; i < n; i++) {
        LowTri* lt = &tris[i];
        vec3 cen, n0 = mesh_tri_normal(m, lt->v[0], lt->v[1], lt->v[2], &cen);
        for (int k = 0; k < 3; k++) {
            uint32_t a = lt->v[k], b = lt->v[(k + 1) % 3];
            uint64_t key = ((uint64_t)(a < b ? a : b) + 1) << 32 | (a < b ? b : a);
            size_t h = (size_t)(key * 11400714819323198485ull) & (cap - 1);
            while (tab[h].key && tab[h].key != key) h = (h + 1) & (cap - 1);
            const EdgeEnt* e = &tab[h];
            if (e->key != key || e->count != 2) continue; // open or non-manifold: left out
            int o = v3_dot(e->n[0], n0) < v3_dot(e->n[1], n0) ? 0 : 1; // the other face: the one turned away more
            float d = v3_dot(e->n[o], n0);
            if (d >= lo) continue;
            float s = d <= hi ? 1.0f : (lo - d) / (lo - hi);
            s = s * s * (3.0f - 2.0f * s);
            bool convex = v3_dot(n0, v3_sub(e->c[o], cen)) < 0.0f;
            lt->ek[k] = convex ? s : -s;
        }
    }
    free(tab);
}

static float seg_dist(vec3 p, vec3 a, vec3 b) {
    vec3 ab = v3_sub(b, a);
    float l2 = v3_dot(ab, ab), t = l2 > 0 ? v3_dot(v3_sub(p, a), ab) / l2 : 0.0f;
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    return v3_len(v3_sub(p, v3_add(a, v3_scale(ab, t))));
}

// The sharp edges of a low triangle at a point of it: the strongest (signed), fading over the edge width
static float edge_term(const LowTri* t, float b1, float b2, float width) {
    float best = 0.0f;
    if (t->ek[0] == 0.0f && t->ek[1] == 0.0f && t->ek[2] == 0.0f) return 0.0f;
    float b0 = 1.0f - b1 - b2;
    vec3 P = v3_add(v3_add(v3_scale(t->p[0], b0), v3_scale(t->p[1], b1)), v3_scale(t->p[2], b2));
    for (int k = 0; k < 3; k++) {
        if (t->ek[k] == 0.0f) continue;
        float d = seg_dist(P, t->p[k], t->p[(k + 1) % 3]);
        if (d >= width) continue;
        float f = 1.0f - d / width, v = t->ek[k] * f * f;
        if (fabsf(v) > fabsf(best)) best = v;
    }
    return best;
}

// --- Baking ---------------------------------------------------------------------------------------------------------

#define TILE 32

typedef struct Sample {
    int tri;
    float b1, b2;
} Sample;

typedef struct BakeJob {
    const MeshMapSettings* set;
    const Bvh* bvh;
    const HighSet* high; // NULL: the low poly is its own high poly (the triangles of the whole low object)
    bool use_high;       // a projection ray (high polys given)
    LowTri* low;
    uint32_t nlow;
    uint32_t* bin_start; // CSR: low triangles of each tile
    uint32_t* bin_tri;
    int tiles_x, tiles_y, W, H, aa;
    mat4 inv_model, model_t; // world -> low object, its 3x3 transposed (normals to object space)
    vec3 bmin, bsize;        // low object bounds (position map)
    float diag, front, rear, ao_dist, thick_dist;
    const float* cage_k;       // I34: per low vertex, the painted cage's factor on front / rear (NULL: 1)
    unsigned mask;
    bool need_ao, need_thick, need_world; // the rays / buffers some map needs
    // outputs
    float* out[MESHMAP_COUNT];
    float* cover;              // per pixel: covered fraction
    float* wpos;               // curvature: world position, world normal, texel size per pixel
    float* wnrm;
    float* wtexel;
    float* wedge;              // curvature: the sharp mesh edges near the pixel (-1 concave .. 1 convex), NULL
    float edge_width;          // world distance an edge reaches
    int task_id;
    volatile int32_t done, cancel, oom;
    // GPU rays (meshmaps_gpu.c): the tiles of a band write one record per sample (12 floats) instead of tracing
    float* rec;
    const float* rec_out;
    int band0; // the band's first tile
} BakeJob;

typedef struct SampleOut {
    vec3 tn;      // high normal in the low's tangent space
    vec3 wn;      // high normal, world
    vec3 pos;     // world position of the hit
    float height; // signed distance along the cage normal
    uint32_t idc;
    int ao_rays, ao_vis;
    vec3 bent;
    int th_rays;
    float th_sum;
} SampleOut;

static void eval_sample(const BakeJob* j, const LowTri* t, float b1, float b2, uint32_t pix, int sub, SampleOut* so,
                        float* rec) {
    float b0 = 1.0f - b1 - b2;
    vec3 P = v3_add(v3_add(v3_scale(t->p[0], b0), v3_scale(t->p[1], b1)), v3_scale(t->p[2], b2));
    vec3 Ns = v3_norm(v3_add(v3_add(v3_scale(t->n[0], b0), v3_scale(t->n[1], b1)), v3_scale(t->n[2], b2)));
    vec3 Nc = v3_norm(v3_add(v3_add(v3_scale(t->c[0], b0), v3_scale(t->c[1], b1)), v3_scale(t->c[2], b2)));
    if (v3_dot(Nc, Nc) < 0.5f) Nc = Ns;
    vec3 Ng = v3_norm(v3_cross(v3_sub(t->p[1], t->p[0]), v3_sub(t->p[2], t->p[0])));

    vec3 hp = P, hn = Ns, hng = Ng;
    float height = 0.0f;
    uint32_t idc = j->use_high ? 0xFF000000u : t->idc; // a miss is black, as Substance's
    const HighSet* h = j->high;
    bool hit = false;
    if (j->use_high) {
        float k = j->cage_k ? j->cage_k[t->v[0]] * b0 + j->cage_k[t->v[1]] * b1 + j->cage_k[t->v[2]] * b2 : 1.0f; // I34
        float front = j->front * k, rear = j->rear * k;
        vec3 o = v3_add(P, v3_scale(Nc, front));
        float tt, u, v;
        uint32_t ht = bvh_closest(j->bvh, o, mm_neg(Nc), 0.0f, front + rear, &tt, &u, &v);
        if (ht != UINT32_MAX) {
            hit = true;
            float w = 1.0f - u - v;
            const vec3* hpp = &h->p[3 * ht];
            const vec3* hnn = &h->n[3 * ht];
            hp = v3_add(v3_add(v3_scale(hpp[0], w), v3_scale(hpp[1], u)), v3_scale(hpp[2], v));
            hn = v3_norm(v3_add(v3_add(v3_scale(hnn[0], w), v3_scale(hnn[1], u)), v3_scale(hnn[2], v)));
            hng = v3_norm(v3_cross(v3_sub(hpp[1], hpp[0]), v3_sub(hpp[2], hpp[0])));
            if (v3_dot(hn, hn) < 0.5f) hn = hng;
            if (v3_dot(hng, hn) < 0.0f) hng = mm_neg(hng);
            idc = h->idc[ht];
            height = front - tt;
        }
    }
    so->idc = idc;
    so->wn = hn;
    so->pos = hp;
    so->height = height;
    // tangent space of the low (svm_normal_map)
    vec3 T = v3_sub(t->dpdu, v3_scale(Ns, v3_dot(t->dpdu, Ns)));
    if (v3_dot(T, T) > 1e-12f) T = v3_norm(T);
    else {
        float s = Ns.z >= 0.0f ? 1.0f : -1.0f, a = -1.0f / (s + Ns.z);
        T = v3(1.0f + s * Ns.x * Ns.x * a, s * Ns.x * Ns.y * a, -s * Ns.x);
    }
    vec3 B = v3_cross(Ns, T);
    float sign = (v3_dot(B, t->dvdp) < 0.0f ? -1.0f : 1.0f) * (j->set->normal_directx ? -1.0f : 1.0f);
    so->tn = v3(v3_dot(hn, T), sign * v3_dot(hn, B), v3_dot(hn, Ns));

    so->ao_rays = so->ao_vis = so->th_rays = 0;
    so->th_sum = 0.0f;
    so->bent = v3(0, 0, 0);
    if (!j->need_ao && !j->need_thick) return;
    int nrays = j->set->ao_rays > 0 ? j->set->ao_rays : 1, aa2 = j->aa * j->aa;
    uint32_t key = mm_hash(pix * 0x9E3779B1u ^ j->set->seed * 0x85EBCA77u);
    float r1 = mm_u01(key), r2 = mm_u01(mm_hash(key + 0x68E31DA4u));
    if (rec) { // the GPU traces the same rays (meshmaps_rays.comp)
        rec[0] = hp.x, rec[1] = hp.y, rec[2] = hp.z, rec[3] = hn.x, rec[4] = hn.y, rec[5] = hn.z;
        rec[6] = hng.x, rec[7] = hng.y, rec[8] = hng.z, rec[9] = r1, rec[10] = r2, rec[11] = (float)sub;
        return;
    }
    float eps = 1e-4f * j->diag;
    vec3 ofs = v3_scale(hng, eps);
    for (int i = sub; i < nrays; i += aa2) {
        float u1 = (float)i / (float)nrays + r1, u2 = radical_inverse((uint32_t)i) + r2;
        u1 -= floorf(u1), u2 -= floorf(u2);
        if (j->need_ao) {
            vec3 d = cosine_dir(hn, u1, u2);
            so->ao_rays++;
            bool occ = v3_dot(d, hng) <= 0.0f ? true : bvh_occluded(j->bvh, v3_add(hp, ofs), d, 0.0f, j->ao_dist);
            if (!occ) {
                so->ao_vis++;
                so->bent = v3_add(so->bent, d);
            }
        }
        if (j->need_thick) {
            vec3 d = cosine_dir(mm_neg(hn), u1, u2);
            float tt = j->thick_dist, uu, vv, th;
            if (v3_dot(d, hng) >= 0.0f) continue; // leaves the surface at once (a tilted shading normal)
            if (bvh_closest(j->bvh, v3_sub(hp, ofs), d, 0.0f, j->thick_dist, &th, &uu, &vv) != UINT32_MAX) tt = th;
            so->th_rays++;
            so->th_sum += tt / j->thick_dist;
        }
    }
}

static inline vec3 xform_dir_t(mat4 mt, vec3 n) { return v3_norm(mat4_mul_dir(mt, n)); }

static void bake_tile(void* arg, int ti) {
    BakeJob* j = arg;
    if (tl_atomic_load(&j->cancel)) return;
    int tx = ti % j->tiles_x, ty = ti / j->tiles_x;
    int x0 = tx * TILE, y0 = ty * TILE, x1 = MM_MIN(x0 + TILE, j->W), y1 = MM_MIN(y0 + TILE, j->H);
    int aa = j->aa, aa2 = aa * aa;
    float* rec = j->rec ? j->rec + (size_t)(ti - j->band0) * TILE * TILE * aa2 * 12 : NULL;
    if (rec)
        for (int k = 0; k < TILE * TILE * aa2; k++) rec[(size_t)k * 12 + 11] = -1.0f;
    uint32_t nb = j->bin_start[ti + 1] - j->bin_start[ti];
    if (nb) {
        Sample* smp = malloc(sizeof(Sample) * (size_t)TILE * TILE * aa2);
        if (!smp) {
            tl_atomic_store(&j->oom, 1), tl_atomic_store(&j->cancel, 1);
            return;
        }
        for (int i = 0; i < TILE * TILE * aa2; i++) smp[i].tri = -1;
        float inv = 1.0f / (float)aa;
        for (uint32_t k = j->bin_start[ti]; k < j->bin_start[ti + 1]; k++) {
            uint32_t tri = j->bin_tri[k];
            const LowTri* t = &j->low[tri];
            float lx = FLT_MAX, hx = -FLT_MAX, ly = FLT_MAX, hy = -FLT_MAX;
            for (int c = 0; c < 3; c++) {
                float x = t->uv[c][0] * j->W, y = t->uv[c][1] * j->H;
                lx = MM_MIN(lx, x), hx = MM_MAX(hx, x), ly = MM_MIN(ly, y), hy = MM_MAX(hy, y);
            }
            int px0 = MM_MAX(x0, (int)floorf(lx)), px1 = MM_MIN(x1 - 1, (int)floorf(hx));
            int py0 = MM_MAX(y0, (int)floorf(ly)), py1 = MM_MIN(y1 - 1, (int)floorf(hy));
            for (int py = py0; py <= py1; py++)
                for (int px = px0; px <= px1; px++)
                    for (int sy = 0; sy < aa; sy++)
                        for (int sx = 0; sx < aa; sx++) {
                            Sample* s = &smp[((py - y0) * TILE + (px - x0)) * aa2 + sy * aa + sx];
                            if (s->tri >= 0) continue;
                            float u = (float)px + ((float)sx + 0.5f) * inv, v = (float)py + ((float)sy + 0.5f) * inv;
                            float w1 = t->a[1] + t->bu[1] * u + t->bv[1] * v;
                            float w2 = t->a[2] + t->bu[2] * u + t->bv[2] * v;
                            const float e = -1e-5f;
                            if (w1 < e || w2 < e || 1.0f - w1 - w2 < e) continue;
                            s->tri = (int)tri, s->b1 = w1, s->b2 = w2;
                        }
        }
        unsigned mask = j->mask;
        for (int py = y0; py < y1; py++)
            for (int px = x0; px < x1; px++) {
                const Sample* ps = &smp[((py - y0) * TILE + (px - x0)) * aa2];
                int covered = 0, ao_rays = 0, ao_vis = 0, th_rays = 0;
                float th = 0.0f, height = 0.0f, texel = 0.0f;
                float edge = 0.0f;
                vec3 tn = v3(0, 0, 0), wn = v3(0, 0, 0), pos = v3(0, 0, 0), bent = v3(0, 0, 0), idc = v3(0, 0, 0);
                uint32_t pix = (uint32_t)py * (uint32_t)j->W + (uint32_t)px;
                for (int s = 0; s < aa2; s++) {
                    if (ps[s].tri < 0) continue;
                    const LowTri* t = &j->low[ps[s].tri];
                    SampleOut so;
                    eval_sample(j, t, ps[s].b1, ps[s].b2, pix, s, &so,
                                rec ? rec + ((size_t)((py - y0) * TILE + (px - x0)) * aa2 + s) * 12 : NULL);
                    covered++;
                    tn = v3_add(tn, so.tn), wn = v3_add(wn, so.wn), pos = v3_add(pos, so.pos);
                    bent = v3_add(bent, so.bent);
                    height += so.height;
                    texel += t->texel;
                    if (j->wedge) edge += edge_term(t, ps[s].b1, ps[s].b2, MM_MAX(j->edge_width, 1.5f * t->texel));
                    ao_rays += so.ao_rays, ao_vis += so.ao_vis, th_rays += so.th_rays, th += so.th_sum;
                    uint32_t c = so.idc;
                    idc = v3_add(idc, v3((float)(c & 255) / 255.0f, (float)((c >> 8) & 255) / 255.0f,
                                         (float)((c >> 16) & 255) / 255.0f));
                }
                size_t p = pix;
                j->cover[p] = (float)covered / (float)aa2;
                if (!covered) continue;
                float ic = 1.0f / (float)covered;
                wn = v3_norm(wn);
                if (mask & (1u << MESHMAP_NORMAL)) {
                    vec3 n = v3_norm(tn);
                    float* o = j->out[MESHMAP_NORMAL] + p * 3;
                    o[0] = n.x * 0.5f + 0.5f, o[1] = n.y * 0.5f + 0.5f, o[2] = n.z * 0.5f + 0.5f;
                }
                if (mask & (1u << MESHMAP_WORLD_NORMAL)) {
                    vec3 n = xform_dir_t(j->model_t, wn);
                    float* o = j->out[MESHMAP_WORLD_NORMAL] + p * 3;
                    o[0] = n.x * 0.5f + 0.5f, o[1] = n.y * 0.5f + 0.5f, o[2] = n.z * 0.5f + 0.5f;
                }
                if (mask & (1u << MESHMAP_ID)) {
                    float* o = j->out[MESHMAP_ID] + p * 3;
                    o[0] = idc.x * ic, o[1] = idc.y * ic, o[2] = idc.z * ic;
                }
                if (!rec && (mask & (1u << MESHMAP_AO))) j->out[MESHMAP_AO][p] = ao_rays ? (float)ao_vis / (float)ao_rays : 1.0f;
                if (mask & (1u << MESHMAP_POSITION)) {
                    vec3 lp = mat4_mul_point(j->inv_model, v3_scale(pos, ic));
                    float* o = j->out[MESHMAP_POSITION] + p * 3;
                    o[0] = j->bsize.x > 0 ? (lp.x - j->bmin.x) / j->bsize.x : 0.5f;
                    o[1] = j->bsize.y > 0 ? (lp.y - j->bmin.y) / j->bsize.y : 0.5f;
                    o[2] = j->bsize.z > 0 ? (lp.z - j->bmin.z) / j->bsize.z : 0.5f;
                    for (int k = 0; k < 3; k++) o[k] = MM_MAX(0.0f, MM_MIN(1.0f, o[k]));
                }
                if (!rec && (mask & (1u << MESHMAP_THICKNESS))) j->out[MESHMAP_THICKNESS][p] = th_rays ? th / (float)th_rays : 1.0f;
                if (mask & (1u << MESHMAP_HEIGHT)) {
                    float range = MM_MAX(j->front, j->rear);
                    float hv = range > 0 ? 0.5f + 0.5f * height * ic / range : 0.5f;
                    j->out[MESHMAP_HEIGHT][p] = MM_MAX(0.0f, MM_MIN(1.0f, hv));
                }
                if (!rec && (mask & (1u << MESHMAP_BENT_NORMAL))) {
                    vec3 b = v3_dot(bent, bent) > 1e-12f ? bent : wn;
                    vec3 n = xform_dir_t(j->model_t, b);
                    float* o = j->out[MESHMAP_BENT_NORMAL] + p * 3;
                    o[0] = n.x * 0.5f + 0.5f, o[1] = n.y * 0.5f + 0.5f, o[2] = n.z * 0.5f + 0.5f;
                }
                if (mask & (1u << MESHMAP_OPACITY)) j->out[MESHMAP_OPACITY][p] = j->cover[p];
                if (j->need_world) {
                    float* wp = j->wpos + p * 3;
                    wp[0] = pos.x * ic, wp[1] = pos.y * ic, wp[2] = pos.z * ic;
                    float* wq = j->wnrm + p * 3;
                    wq[0] = wn.x, wq[1] = wn.y, wq[2] = wn.z;
                    j->wtexel[p] = texel * ic;
                    if (j->wedge) j->wedge[p] = edge * ic;
                }
            }
        free(smp);
    }

    int32_t d = tl_atomic_add(&j->done, 1);
    if (j->task_id && (d & 15) == 0) {
        task_set_progress(j->task_id, 0.1f + 0.8f * (float)d / (float)(j->tiles_x * j->tiles_y));
        if (task_cancel_requested(j->task_id)) tl_atomic_store(&j->cancel, 1);
    }
}

// A band's tiles: k-th tile of the band (GPU rays).
static void band_tile(void* arg, int k) {
    BakeJob* j = arg;
    bake_tile(j, j->band0 + k);
}

// After the GPU traced a band: AO, thickness and bent normal of its pixels from the samples' results.
static void band_finish(void* arg, int k) {
    BakeJob* j = arg;
    int ti = j->band0 + k, aa2 = j->aa * j->aa;
    int tx = ti % j->tiles_x, ty = ti / j->tiles_x;
    int x0 = tx * TILE, y0 = ty * TILE, x1 = MM_MIN(x0 + TILE, j->W), y1 = MM_MIN(y0 + TILE, j->H);
    size_t base = (size_t)k * TILE * TILE * aa2;
    for (int py = y0; py < y1; py++)
        for (int px = x0; px < x1; px++) {
            size_t p = (size_t)py * j->W + px;
            if (j->cover[p] <= 0.0f) continue;
            float ao_rays = 0, ao_vis = 0, th_rays = 0, th = 0;
            vec3 bent = v3(0, 0, 0), hn = v3(0, 0, 0);
            size_t s0 = base + ((size_t)(py - y0) * TILE + (px - x0)) * aa2;
            for (int s = 0; s < aa2; s++) {
                const float* in = j->rec + (s0 + s) * 12;
                if (in[11] < 0.0f) continue;
                const float* o = j->rec_out + (s0 + s) * 8;
                ao_rays += o[0], ao_vis += o[1], bent = v3_add(bent, v3(o[2], o[3], o[4]));
                th_rays += o[5], th += o[6];
                hn = v3_add(hn, v3(in[3], in[4], in[5]));
            }
            unsigned mask = j->mask;
            if (mask & (1u << MESHMAP_AO)) j->out[MESHMAP_AO][p] = ao_rays > 0 ? ao_vis / ao_rays : 1.0f;
            if (mask & (1u << MESHMAP_THICKNESS)) j->out[MESHMAP_THICKNESS][p] = th_rays > 0 ? th / th_rays : 1.0f;
            if (mask & (1u << MESHMAP_BENT_NORMAL)) {
                vec3 b = v3_dot(bent, bent) > 1e-12f ? bent : hn;
                vec3 n = xform_dir_t(j->model_t, b);
                float* o = j->out[MESHMAP_BENT_NORMAL] + p * 3;
                o[0] = n.x * 0.5f + 0.5f, o[1] = n.y * 0.5f + 0.5f, o[2] = n.z * 0.5f + 0.5f;
            }
        }
}

// Curvature: per pixel from the neighbors' world normals and positions (radius 1 and 2).
typedef struct CurvJob {
    BakeJob* j;
    float* out;
} CurvJob;

static void curv_row(void* arg, int y) {
    CurvJob* c = arg;
    BakeJob* j = c->j;
    int W = j->W, H = j->H;
    float scale = j->set->curvature_scale * j->diag;
    for (int x = 0; x < W; x++) {
        size_t p = (size_t)y * W + x;
        if (j->cover[p] <= 0.0f) continue;
        const float* pi = j->wpos + p * 3;
        const float* ni = j->wnrm + p * 3;
        float lim = 4.0f * j->wtexel[p];
        float sum = 0.0f, wsum = 0.0f;
        for (int r = 1; r <= 2; r++)
            for (int dy = -r; dy <= r; dy++)
                for (int dx = -r; dx <= r; dx++) {
                    if (MM_MAX(abs(dx), abs(dy)) != r) continue;
                    int xx = x + dx, yy = y + dy;
                    if (xx < 0 || yy < 0 || xx >= W || yy >= H) continue;
                    size_t q = (size_t)yy * W + xx;
                    if (j->cover[q] <= 0.0f) continue;
                    const float* pj = j->wpos + q * 3;
                    const float* nj = j->wnrm + q * 3;
                    float d0 = pj[0] - pi[0], d1 = pj[1] - pi[1], d2 = pj[2] - pi[2];
                    float dd = d0 * d0 + d1 * d1 + d2 * d2;
                    if (!(dd > 1e-24f) || dd > lim * lim * (float)(r * r)) continue;
                    float k = ((nj[0] - ni[0]) * d0 + (nj[1] - ni[1]) * d1 + (nj[2] - ni[2]) * d2) / dd;
                    float w = 1.0f / (float)r;
                    sum += k * w, wsum += w;
                }
        float k = wsum > 0 ? sum / wsum : 0.0f;
        float v = 0.5f + 0.5f * k * scale;
        if (j->wedge && fabsf(j->wedge[p]) > fabsf(v - 0.5f) * 2.0f) v = 0.5f + 0.5f * j->wedge[p]; // a sharp mesh edge
        c->out[p] = MM_MAX(0.0f, MM_MIN(1.0f, v));
    }
}

// Dilation: `passes` rounds; each empty pixel next to filled ones (8 neighbors) takes their average.
typedef struct DilJob {
    float** maps;
    const int* ch;
    int nmaps, W, H;
    const uint8_t* filled;
    uint8_t* next;
    volatile int32_t changed;
} DilJob;

static void dil_row(void* arg, int y) {
    DilJob* d = arg;
    int W = d->W, H = d->H, any = 0;
    for (int x = 0; x < W; x++) {
        size_t p = (size_t)y * W + x;
        d->next[p] = d->filled[p];
        if (d->filled[p]) continue;
        int nn = 0;
        size_t nb[8];
        for (int dy = -1; dy <= 1; dy++)
            for (int dx = -1; dx <= 1; dx++) {
                if (!dx && !dy) continue;
                int xx = x + dx, yy = y + dy;
                if (xx < 0 || yy < 0 || xx >= W || yy >= H) continue;
                size_t q = (size_t)yy * W + xx;
                if (d->filled[q]) nb[nn++] = q;
            }
        if (!nn) continue;
        float inv = 1.0f / (float)nn;
        for (int m = 0; m < d->nmaps; m++) {
            int ch = d->ch[m];
            float* im = d->maps[m];
            for (int c = 0; c < ch; c++) {
                float s = 0;
                for (int k = 0; k < nn; k++) s += im[nb[k] * ch + c];
                im[p * ch + c] = s * inv;
            }
        }
        d->next[p] = 1;
        any = 1;
    }
    if (any) tl_atomic_store(&d->changed, 1);
}

static void dilate(float** maps, const int* ch, int nmaps, int W, int H, const float* cover, int passes) {
    if (passes <= 0 || nmaps == 0) return;
    size_t n = (size_t)W * H;
    uint8_t* a = malloc(n);
    uint8_t* b = malloc(n);
    if (!a || !b) {
        free(a), free(b);
        return;
    }
    for (size_t i = 0; i < n; i++) a[i] = cover[i] > 0.0f;
    for (int pass = 0; pass < passes; pass++) {
        // Rows write only their own pixels and read the previous pass's mask: values of a pixel filled in this pass
        // are never read by its neighbors in the same pass (they test `filled`).
        DilJob d = { maps, ch, nmaps, W, H, a, b, 0 };
        tl_parallel_for(H, dil_row, &d);
        uint8_t* t = a;
        a = b, b = t;
        if (!d.changed) break;
    }
    free(a), free(b);
}

// --- Cage normals ----------------------------------------------------------------------------------------------

typedef struct CageVisit {
    vec3* acc;
    const Mesh* m;
} CageVisit;

static void cage_visit(void* user, uint32_t face, const uint32_t corner[3], const vec3 p[3], const vec3 n[3]) {
    (void)face, (void)n;
    CageVisit* c = user;
    vec3 fn = v3_cross(v3_sub(p[1], p[0]), v3_sub(p[2], p[0])); // area weighted
    for (int k = 0; k < 3; k++) {
        uint32_t v = c->m->loops[corner[k]];
        c->acc[v] = v3_add(c->acc[v], fn);
    }
}

// --- By mesh name ----------------------------------------------------------------------------------------------

static void base_name(const char* name, const char* suffix, char* out, size_t cap) {
    snprintf(out, cap, "%s", name);
    size_t n = strlen(out), sl = strlen(suffix);
    if (n >= sl) {
        bool match = true;
        for (size_t i = 0; i < sl; i++) {
            char a = out[n - sl + i], b = suffix[i];
            if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
            if (a != b) match = false;
        }
        if (match) out[n - sl] = 0;
    }
}

// --- Entry -------------------------------------------------------------------------------------------------------

static bool fail(char* err, size_t cap, const char* msgid) {
    if (err && cap) snprintf(err, cap, "%s", TR(msgid));
    return false;
}

bool meshmaps_bake(const Scene* s, int low_object, const MeshMapSettings* set, MeshMapSet* out, int task_id, char* err,
                   size_t err_cap) {
    if (err && err_cap) err[0] = 0;
    if (!s || !set || !out) return fail(err, err_cap, N_("Parâmetros inválidos."));
    if (low_object < 0 || low_object >= s->object_count) return fail(err, err_cap, N_("Objeto low poly inválido."));
    const Object* lo = &s->objects[low_object];
    if (!object_has_mesh(lo)) return fail(err, err_cap, N_("O low poly precisa ser uma malha."));
    const Mesh* lm = object_eval_mesh(s, lo);
    if (!lm || lm->face_count == 0) return fail(err, err_cap, N_("O low poly não tem faces."));
    if (!mesh_has_uv(lm)) return fail(err, err_cap, N_("O low poly não tem mapa UV."));
    int W = set->width, H = set->height;
    if (W < 8 || H < 8 || W > 8192 || H > 8192) return fail(err, err_cap, N_("Tamanho dos mapas inválido."));
    int aa = set->antialiasing <= 1 ? 1 : (set->antialiasing <= 2 ? 2 : (set->antialiasing <= 4 ? 4 : 8));
    unsigned mask = set->map_mask & ((1u << MESHMAP_COUNT) - 1u);
    double t0 = tl_time_seconds();

    task_set_progress(task_id, 0.0f);

    mat4 model = object_matrix(lo), inv_model, model_t;
    if (!mat4_inverse(model, &inv_model)) inv_model = mat4_identity();
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++) model_t.m[c * 4 + r] = model.m[r * 4 + c];
    // world bounds of the low poly: the distances are relative to its diagonal
    vec3 wlo = v3(FLT_MAX, FLT_MAX, FLT_MAX), whi = v3(-FLT_MAX, -FLT_MAX, -FLT_MAX);
    vec3 blo = v3(FLT_MAX, FLT_MAX, FLT_MAX), bhi = v3(-FLT_MAX, -FLT_MAX, -FLT_MAX);
    for (uint32_t i = 0; i < lm->vert_count; i++) {
        vec3 w = mat4_mul_point(model, lm->co[i]);
        wlo = v3_min(wlo, w), whi = v3_max(whi, w);
        blo = v3_min(blo, lm->co[i]), bhi = v3_max(bhi, lm->co[i]);
    }
    float diag = v3_len(v3_sub(whi, wlo));
    if (!(diag > 0.0f)) diag = 1.0f;

    // The high polys (a copy of the list: by name may drop some)
    int highs[64], nh = 0;
    for (int i = 0; i < set->high_count && i < 64; i++) {
        int oi = set->high_objects[i];
        if (oi < 0 || oi >= s->object_count || oi == low_object || !object_has_mesh(&s->objects[oi])) continue;
        highs[nh++] = oi;
    }
    if (set->match_by_name && nh > 0) {
        char lb[128], hb[128];
        base_name(lo->name, "_low", lb, sizeof lb);
        int kept[64], nk = 0;
        for (int i = 0; i < nh; i++) {
            base_name(s->objects[highs[i]].name, "_high", hb, sizeof hb);
            if (strcmp(lb, hb) == 0) kept[nk++] = highs[i];
        }
        if (nk > 0) {
            memcpy(highs, kept, sizeof(int) * nk);
            nh = nk;
        }
    }

    // Cage normals of the low poly (per vertex, world)
    vec3* cage = calloc(lm->vert_count ? lm->vert_count : 1, sizeof(vec3));
    if (!cage) return fail(err, err_cap, N_("Memória insuficiente para assar os mapas."));
    CageVisit cv = { cage, lm };
    visit_triangles(lm, model, cage_visit, &cv);
    for (uint32_t i = 0; i < lm->vert_count; i++) cage[i] = v3_norm(cage[i]);

    // Low triangles in the tile
    LowVisit lv;
    memset(&lv, 0, sizeof lv);
    lv.m = lm, lv.model = model, lv.cage = cage, lv.slot = set->material_slot, lv.W = W, lv.H = H;
    if (set->uv_tile >= 1001) {
        lv.tile_u = (float)((set->uv_tile - 1001) % 10);
        lv.tile_v = (float)((set->uv_tile - 1001) / 10);
    }
    HighVisit idv;
    if (!id_ctx_init(&idv, NULL, s, low_object, lm, set->id_source)) lv.fail = true;
    else {
        lv.idv = &idv;
        visit_triangles(lm, model, low_visit, &lv);
        free((void*)idv.part);
    }
    free(cage);
    if (lv.fail) {
        free(lv.tris);
        return fail(err, err_cap, N_("Memória insuficiente para assar os mapas."));
    }

    // The high side and its BVH
    HighSet hs;
    memset(&hs, 0, sizeof hs);
    bool ok = true;
    if (nh > 0) {
        for (int i = 0; i < nh && ok; i++) ok = add_high_object(&hs, s, highs[i], set->id_source);
    } else ok = add_high_object(&hs, s, low_object, set->id_source);
    task_set_progress(task_id, 0.03f);
    double t_high = tl_time_seconds();
    Bvh bvh;
    memset(&bvh, 0, sizeof bvh);
    // The CPU BVH answers the projection rays (with high polys) and the AO / thickness rays without a GPU; with the low
    // poly alone and a GPU it is not needed (made later if the GPU fails).
    bool rays_needed = (mask & ((1u << MESHMAP_AO) | (1u << MESHMAP_BENT_NORMAL) | (1u << MESHMAP_THICKNESS))) != 0;
    bool cpu_bvh = nh > 0 || !rays_needed || set->cpu_rays || !mmgpu_available();
    if (ok && cpu_bvh && (nh > 0 || rays_needed)) ok = bvh_build(&bvh, hs.p, hs.ntri);
    task_set_progress(task_id, 0.1f);
    double t_bvh = tl_time_seconds();

    // Bins: low triangles per tile
    int tiles_x = (W + TILE - 1) / TILE, tiles_y = (H + TILE - 1) / TILE, ntiles = tiles_x * tiles_y;
    uint32_t* bin_start = ok ? calloc((size_t)ntiles + 1, sizeof(uint32_t)) : NULL;
    uint32_t* bin_tri = NULL;
    if (bin_start) {
        for (int pass = 0; pass < 2 && ok; pass++) {
            if (pass == 1) {
                for (int i = 0; i < ntiles; i++) bin_start[i + 1] += bin_start[i];
                bin_tri = malloc(sizeof(uint32_t) * (bin_start[ntiles] ? bin_start[ntiles] : 1));
                if (!bin_tri) {
                    ok = false;
                    break;
                }
            }
            uint32_t* fillp = NULL;
            if (pass == 1) {
                fillp = malloc(sizeof(uint32_t) * (size_t)ntiles);
                if (!fillp) {
                    ok = false;
                    break;
                }
                memcpy(fillp, bin_start, sizeof(uint32_t) * (size_t)ntiles);
            }
            for (uint32_t t = 0; t < lv.count; t++) {
                const LowTri* lt = &lv.tris[t];
                float lx = FLT_MAX, hx = -FLT_MAX, ly = FLT_MAX, hy = -FLT_MAX;
                for (int c = 0; c < 3; c++) {
                    lx = MM_MIN(lx, lt->uv[c][0] * W), hx = MM_MAX(hx, lt->uv[c][0] * W);
                    ly = MM_MIN(ly, lt->uv[c][1] * H), hy = MM_MAX(hy, lt->uv[c][1] * H);
                }
                if (hx < 0 || hy < 0 || lx >= (float)W || ly >= (float)H) continue;
                int bx0 = MM_MAX(0, (int)floorf(lx) / TILE), bx1 = MM_MIN(tiles_x - 1, (int)floorf(hx) / TILE);
                int by0 = MM_MAX(0, (int)floorf(ly) / TILE), by1 = MM_MIN(tiles_y - 1, (int)floorf(hy) / TILE);
                if (lx < 0) bx0 = 0;
                if (ly < 0) by0 = 0;
                for (int by = by0; by <= by1; by++)
                    for (int bx = bx0; bx <= bx1; bx++) {
                        int b = by * tiles_x + bx;
                        if (pass == 0) bin_start[b + 1]++;
                        else bin_tri[fillp[b]++] = t;
                    }
            }
            free(fillp);
        }
    } else ok = false;

    // Outputs
    MeshMapSet res;
    memset(&res, 0, sizeof res);
    BakeJob j;
    memset(&j, 0, sizeof j);
    j.set = set, j.bvh = &bvh, j.high = &hs, j.use_high = nh > 0, j.low = lv.tris, j.nlow = lv.count;
    j.bin_start = bin_start, j.bin_tri = bin_tri, j.tiles_x = tiles_x, j.tiles_y = tiles_y, j.W = W, j.H = H, j.aa = aa;
    j.inv_model = inv_model, j.model_t = model_t, j.bmin = blo, j.bsize = v3_sub(bhi, blo);
    j.diag = diag, j.front = set->max_frontal * diag, j.rear = set->max_rear * diag;
    // I34: the painted cage, a vertex group of the low poly
    float* cage_k = NULL;
    int cage_g = set->cage_group[0] ? mesh_vgroup_find(lm, set->cage_group) : -1;
    if (cage_g >= 0 && lm->vert_count && (cage_k = malloc(sizeof *cage_k * lm->vert_count)) != NULL) {
        float reach = set->cage_reach > 0.0f ? set->cage_reach : 4.0f;
        const float* w = lm->vgroups[cage_g].w;
        for (uint32_t i = 0; i < lm->vert_count; i++) cage_k[i] = 1.0f + MM_MAX(0.0f, MM_MIN(1.0f, w ? w[i] : 0.0f)) * (reach - 1.0f);
    }
    j.cage_k = cage_k;
    j.ao_dist = set->ao_distance > 0.0f ? set->ao_distance * diag : FLT_MAX;
    j.thick_dist = (set->thickness_distance > 0.0f ? set->thickness_distance : 0.25f) * diag;
    j.mask = mask;
    j.need_ao = (mask & ((1u << MESHMAP_AO) | (1u << MESHMAP_BENT_NORMAL))) != 0;
    j.need_thick = (mask & (1u << MESHMAP_THICKNESS)) != 0;
    j.need_world = (mask & (1u << MESHMAP_CURVATURE)) != 0;
    j.task_id = task_id;
    size_t npix = (size_t)W * H;
    for (int m = 0; m < MESHMAP_COUNT && ok; m++)
        if (mask & (1u << m)) {
            ok = teximage_alloc(&res.map[m], W, H, g_channels[m]);
            j.out[m] = res.map[m].data;
        }
    if (ok) {
        j.cover = calloc(npix, sizeof(float));
        ok = j.cover != NULL;
    }
    if (ok && j.need_world) {
        j.wpos = malloc(sizeof(float) * 3 * npix);
        j.wnrm = malloc(sizeof(float) * 3 * npix);
        j.wtexel = malloc(sizeof(float) * npix);
        ok = j.wpos && j.wnrm && j.wtexel;
        if (ok && nh == 0) { // the mesh itself: its sharp edges add to the curvature (with a high poly its details give it)
            j.wedge = calloc(npix, sizeof(float));
            j.edge_width = 0.006f * j.diag;
            if (j.wedge) low_edges(lm, lv.tris, lv.count);
        }
    }
    bool cancelled = false;
    if (ok) {
        // neutral values where nothing is baked (before the dilation fills the margins)
        for (int m = 0; m < MESHMAP_COUNT; m++) {
            if (!j.out[m]) continue;
            float* o = j.out[m];
            int ch = g_channels[m];
            float v0 = m == MESHMAP_AO || m == MESHMAP_THICKNESS ? 1.0f : (m == MESHMAP_OPACITY ? 0.0f : 0.5f);
            for (size_t p = 0; p < npix; p++)
                for (int c = 0; c < ch; c++)
                    o[p * ch + c] = (m == MESHMAP_NORMAL && c == 2) ? 1.0f : (m == MESHMAP_ID ? 0.0f : v0);
        }
        // AO / thickness rays on the GPU when there is one (minutes on the CPU with millions of triangles at 4K): bands
        // of tiles, each tile writing its samples' records, then one trace and the accumulation.
        MmGpu* g = NULL;
        size_t per_tile = (size_t)TILE * TILE * aa * aa;
        int band = (int)MM_MAX(1, MM_MIN((size_t)ntiles, ((size_t)2 << 20) / per_tile));
        if ((j.need_ao || j.need_thick) && !set->cpu_rays) g = mmgpu_create((const float*)hs.p, hs.ntri, (size_t)band * per_tile);
        if (getenv("TLENDER_MESHMAPS_VERBOSE"))
            printf("meshmaps: raios %s (%u triângulos, lote de %d blocos)\n", g ? "na GPU" : "na CPU", hs.ntri, band);
        if (g) {
            MmGpuParams gp = { (uint32_t)(set->ao_rays > 0 ? set->ao_rays : 1), (uint32_t)(aa * aa),
                               (j.need_ao ? 1u : 0u) | (j.need_thick ? 2u : 0u),
                               j.ao_dist < 1e30f ? j.ao_dist : 1e30f, j.thick_dist, 1e-4f * diag };
            j.rec = mmgpu_input(g);
            j.rec_out = mmgpu_output(g);
            for (int b0 = 0; b0 < ntiles && !tl_atomic_load(&j.cancel); b0 += band) {
                int n = MM_MIN(band, ntiles - b0);
                j.band0 = b0;
                tl_parallel_for(n, band_tile, &j);
                if (tl_atomic_load(&j.cancel)) break;
                if (!mmgpu_trace(g, (size_t)n * per_tile, &gp)) {
                    tl_atomic_store(&j.oom, 1), tl_atomic_store(&j.cancel, 1);
                    break;
                }
                tl_parallel_for(n, band_finish, &j);
            }
            mmgpu_free(g);
            j.rec = NULL;
            j.rec_out = NULL;
        } else {
            if ((nh > 0 || rays_needed) && !bvh.node_count && hs.ntri && !bvh_build(&bvh, hs.p, hs.ntri)) tl_atomic_store(&j.oom, 1);
            else tl_parallel_for(ntiles, bake_tile, &j);
        }
        cancelled = tl_atomic_load(&j.cancel) != 0;
        if (tl_atomic_load(&j.oom)) ok = false, cancelled = false;
    }
    double t_tiles = tl_time_seconds();
    if (ok && !cancelled && j.need_world && j.out[MESHMAP_CURVATURE]) {
        CurvJob cj = { &j, j.out[MESHMAP_CURVATURE] };
        tl_parallel_for(H, curv_row, &cj);
    }
    if (ok && !cancelled) {
        task_set_progress(task_id, 0.92f);
        float* maps[MESHMAP_COUNT];
        int ch[MESHMAP_COUNT], nm = 0;
        for (int m = 0; m < MESHMAP_COUNT; m++)
            if (j.out[m] && m != MESHMAP_OPACITY) maps[nm] = j.out[m], ch[nm++] = g_channels[m];
        dilate(maps, ch, nm, W, H, j.cover, set->dilation);
        task_set_progress(task_id, 1.0f);
    }
    if (getenv("TLENDER_MESHMAPS_VERBOSE"))
        printf("meshmaps: high %.3f s, BVH %.3f s, blocos %.3f s, curvatura e dilação %.3f s\n", t_high - t0,
               t_bvh - t_high, t_tiles - t_bvh, tl_time_seconds() - t_tiles);

    free(j.cover);
    free(cage_k);
    free(j.wpos);
    free(j.wnrm);
    free(j.wtexel);
    free(j.wedge);
    free(bin_start);
    free(bin_tri);
    bvh_free(&bvh);
    free(hs.p);
    free(hs.n);
    free(hs.idc);
    free(lv.tris);
    if (cancelled && ok) {
        meshmaps_free(&res);
        return fail(err, err_cap, N_("Cancelado."));
    }
    if (!ok) {
        meshmaps_free(&res);
        return fail(err, err_cap, N_("Memória insuficiente para assar os mapas."));
    }
    meshmaps_free(out);
    *out = res;
    return true;
}

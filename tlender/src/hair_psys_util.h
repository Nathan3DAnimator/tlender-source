// Helpers shared by the Blender hair reproductions (hair_psys.c: legacy particles, hair_bnodes.c: the hair node
// groups): Blender's drand48 random numbers (BLI_rng, RandomNumberGenerator) and a kd-tree with its nearest-n search
// (BLI_kdtree: sorted by distance, the index breaking ties). Static: each file gets its own copy. Needs k_noise_hash
// (hair_psys_tables.inc) for rng_srandom.
#pragma once
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef float f3[3];

static inline float kd_dist2(const float a[3], const float b[3]) {
    float d0 = a[0] - b[0], d1 = a[1] - b[1], d2 = a[2] - b[2];
    return d0 * d0 + d1 * d1 + d2 * d2;
}

typedef struct BRng { uint64_t x; } BRng;
static void rng_seed(BRng* r, uint32_t seed) { r->x = ((uint64_t)seed << 16) | 0x330Eu; }
static void rng_step(BRng* r) { r->x = (0x5DEECE66Dull * r->x + 0xBu) & 0x0000FFFFFFFFFFFFull; }
static int32_t rng_int(BRng* r) {
    rng_step(r);
    return (int32_t)(r->x >> 17);
}
static uint32_t rng_uint(BRng* r) {
    rng_step(r);
    return (uint32_t)(r->x >> 17);
}
static float rng_float(BRng* r) { return (float)rng_int(r) / 2147483648.0f; }
static void rng_srandom(BRng* r, uint32_t seed) {
    rng_seed(r, seed + k_noise_hash[seed & 255]);
    seed = rng_uint(r);
    rng_seed(r, seed + k_noise_hash[seed & 255]);
    seed = rng_uint(r);
    rng_seed(r, seed + k_noise_hash[seed & 255]);
}

// ---------------------------------------------------------------------------------------------------------------------
// A small kd-tree (the 3 nearest parents)
// ---------------------------------------------------------------------------------------------------------------------

typedef struct KdNode { float co[3]; int index; int left, right; uint8_t axis; } KdNode;
typedef struct KdTree { KdNode* n; int count, root; } KdTree;

static int kd_build(KdNode* n, int* idx, int count, int depth) {
    if (count <= 0) return -1;
    int axis = depth % 3;
    // median by selection (simple sort of the range)
    for (int i = 1; i < count; i++) { // insertion sort is fine for the parents (thousands); quickselect would do too
        int v = idx[i], j = i - 1;
        while (j >= 0 && n[idx[j]].co[axis] > n[v].co[axis]) {
            idx[j + 1] = idx[j];
            j--;
        }
        idx[j + 1] = v;
    }
    int mid = count / 2, me = idx[mid];
    n[me].axis = (uint8_t)axis;
    n[me].left = kd_build(n, idx, mid, depth + 1);
    n[me].right = kd_build(n, idx + mid + 1, count - mid - 1, depth + 1);
    return me;
}

static int cmp_axis_ctx_axis; // (kd_make runs on one thread at a time)
static const KdNode* cmp_axis_nodes;
static int cmp_axis(const void* a, const void* b) {
    float x = cmp_axis_nodes[*(const int*)a].co[cmp_axis_ctx_axis], y = cmp_axis_nodes[*(const int*)b].co[cmp_axis_ctx_axis];
    return x < y ? -1 : x > y ? 1 : (*(const int*)a - *(const int*)b);
}
static int kd_build_fast(KdNode* n, int* idx, int count, int depth) {
    if (count <= 0) return -1;
    int axis = depth % 3;
    cmp_axis_ctx_axis = axis, cmp_axis_nodes = n;
    qsort(idx, (size_t)count, sizeof *idx, cmp_axis);
    int mid = count / 2, me = idx[mid];
    n[me].axis = (uint8_t)axis;
    n[me].left = kd_build_fast(n, idx, mid, depth + 1);
    n[me].right = kd_build_fast(n, idx + mid + 1, count - mid - 1, depth + 1);
    return me;
}

typedef struct KdNear { int index; float dist; } KdNear;

static void kd_insert_near(KdNear* best, int* nb, int k, int index, float d2) {
    int i;
    if (*nb < k) {
        i = (*nb)++;
    } else {
        if (d2 > best[k - 1].dist || (d2 == best[k - 1].dist && index > best[k - 1].index)) return;
        i = k - 1;
    }
    while (i > 0 && (best[i - 1].dist > d2 || (best[i - 1].dist == d2 && best[i - 1].index > index))) {
        best[i] = best[i - 1];
        i--;
    }
    best[i].index = index, best[i].dist = d2;
}

static void kd_search(const KdTree* t, int node, const float co[3], KdNear* best, int* nb, int k) {
    if (node < 0) return;
    const KdNode* n = &t->n[node];
    float d2 = kd_dist2(n->co, co);
    if (*nb < k || d2 < best[*nb - 1].dist || (d2 == best[*nb - 1].dist && n->index < best[*nb - 1].index))
        kd_insert_near(best, nb, k, n->index, d2);
    float diff = co[n->axis] - n->co[n->axis];
    int first = diff < 0 ? n->left : n->right, second = diff < 0 ? n->right : n->left;
    kd_search(t, first, co, best, nb, k);
    if (*nb < k || diff * diff <= best[*nb - 1].dist) kd_search(t, second, co, best, nb, k);
}

static int kd_nearest(const KdTree* t, const float co[3], KdNear* out, int k) {
    int nb = 0;
    kd_search(t, t->root, co, out, &nb, k);
    for (int i = 0; i < nb; i++) out[i].dist = sqrtf(out[i].dist);
    return nb;
}

static bool kd_make(KdTree* t, const f3* pts, const int* ids, int count) {
    t->n = malloc(sizeof *t->n * (count ? count : 1));
    int* idx = malloc(sizeof *idx * (count ? count : 1));
    if (!t->n || !idx) {
        free(t->n);
        free(idx);
        t->n = NULL;
        return false;
    }
    for (int i = 0; i < count; i++) {
        memcpy(t->n[i].co, pts[i], sizeof(float) * 3);
        t->n[i].index = ids ? ids[i] : i;
        t->n[i].left = t->n[i].right = -1;
        idx[i] = i;
    }
    t->count = count;
    t->root = count > 64 ? kd_build_fast(t->n, idx, count, 0) : kd_build(t->n, idx, count, 0);
    free(idx);
    return true;
}


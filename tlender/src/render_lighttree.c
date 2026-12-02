// The light tree (kernel/kernel_lighttree.h): a binary tree over the lights, built on the CPU at every scene build and
// light patch. Distant lights (suns, the World) go under one side of the root with a constant importance; the local
// ones (points, spots, areas, portals, emissive triangles) under the other, split along the widest axis of their
// centroids at the cut that minimizes energy x box area (the SAOH of Conty & Kulla, without the orientation term).
#include "render_lighttree.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "kernel/kernel_types.h"

#define LT_PI 3.14159265358979

typedef struct LtItem {
    float lo[3], hi[3], c[3];
    float axis[3], theta_o, theta_e;
    float energy;
    bool distant;
    int light;
} LtItem;

typedef struct LtBuild {
    float* f;
    uint32_t base; // the first node
    int next;      // nodes written
    LtItem* items;
    int depth;
} LtBuild;

static void put_int(float* f, uint32_t at, int v) { memcpy(&f[at], &v, sizeof v); }
static int get_int(const float* f, uint32_t at) {
    int v;
    memcpy(&v, &f[at], sizeof v);
    return v;
}

static float dot3(const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
static void norm3(float* a) {
    float l = sqrtf(dot3(a, a));
    if (l > 0.0f)
        for (int k = 0; k < 3; k++) a[k] /= l;
    else
        a[0] = 0.0f, a[1] = 0.0f, a[2] = 1.0f;
}

// The cone holding cones a and b (Conty & Kulla 2018, "Importance Sampling of Many Lights with Adaptive Tree Splitting").
static void cone_union(const float* aa, float ta, const float* ab, float tb, float* out, float* tout) {
    if (ta < tb) {
        const float* t = aa;
        aa = ab;
        ab = t;
        float x = ta;
        ta = tb;
        tb = x;
    }
    if (ta >= (float)LT_PI) {
        memcpy(out, aa, 12);
        *tout = (float)LT_PI;
        return;
    }
    float d = dot3(aa, ab);
    float td = acosf(fminf(fmaxf(d, -1.0f), 1.0f));
    if (fminf(td + tb, (float)LT_PI) <= ta) {
        memcpy(out, aa, 12);
        *tout = ta;
        return;
    }
    float to = 0.5f * (ta + td + tb);
    if (to >= (float)LT_PI || td > (float)LT_PI - 1e-3f) {
        memcpy(out, aa, 12);
        *tout = (float)LT_PI;
        return;
    }
    float tr = to - ta; // rotate a's axis toward b's by tr
    float perp[3] = { ab[0] - aa[0] * d, ab[1] - aa[1] * d, ab[2] - aa[2] * d };
    float pl = sqrtf(dot3(perp, perp));
    if (pl < 1e-6f) {
        memcpy(out, aa, 12);
        *tout = to;
        return;
    }
    for (int k = 0; k < 3; k++) out[k] = aa[k] * cosf(tr) + perp[k] / pl * sinf(tr);
    norm3(out);
    *tout = to;
}

static void item_union(const LtItem* a, int n, LtItem* u) {
    *u = a[0];
    for (int i = 1; i < n; i++) {
        for (int k = 0; k < 3; k++) {
            u->lo[k] = fminf(u->lo[k], a[i].lo[k]);
            u->hi[k] = fmaxf(u->hi[k], a[i].hi[k]);
        }
        float ax[3], t;
        cone_union(u->axis, u->theta_o, a[i].axis, a[i].theta_o, ax, &t);
        memcpy(u->axis, ax, 12);
        u->theta_o = t;
        u->theta_e = fmaxf(u->theta_e, a[i].theta_e);
        u->energy += a[i].energy;
    }
}

// by the centroid along one axis (one comparator per axis: builds may run on several threads at once)
static int cmp_along(const LtItem* a, const LtItem* b, int k) {
    if (a->c[k] < b->c[k]) return -1;
    if (a->c[k] > b->c[k]) return 1;
    return a->light - b->light; // stable: the same tree on every build
}
static int cmp_x(const void* a, const void* b) { return cmp_along(a, b, 0); }
static int cmp_y(const void* a, const void* b) { return cmp_along(a, b, 1); }
static int cmp_z(const void* a, const void* b) { return cmp_along(a, b, 2); }

static float box_area(const float* lo, const float* hi) {
    float e0 = hi[0] - lo[0], e1 = hi[1] - lo[1], e2 = hi[2] - lo[2];
    return 2.0f * (e0 * e1 + e1 * e2 + e2 * e0) + 1e-12f;
}

static void write_node(LtBuild* b, int node, const LtItem* u, int left, int right, int parent) {
    float* r = b->f + b->base + (uint32_t)node * LTN_SIZE;
    for (int k = 0; k < 3; k++) {
        r[LTN_LO + k] = u->lo[k];
        r[LTN_HI + k] = u->hi[k];
        r[LTN_AXIS + k] = u->axis[k];
    }
    r[LTN_THETA_O] = u->theta_o;
    r[LTN_THETA_E] = u->theta_e;
    r[LTN_ENERGY] = u->energy;
    put_int(r, LTN_LEFT, left);
    put_int(r, LTN_RIGHT, right);
    put_int(r, LTN_PARENT, parent);
    put_int(r, LTN_FLAGS, u->distant ? LTNF_DISTANT : 0);
}

// Builds the subtree of items [0, n) as node `node` (already reserved); returns nothing, fills b->depth.
static void build_range(LtBuild* b, LtItem* it, int n, int node, int parent, int depth) {
    if (depth > b->depth) b->depth = depth;
    LtItem u;
    item_union(it, n, &u);
    if (n == 1) {
        write_node(b, node, &u, -(it[0].light + 1), -1, parent);
        return;
    }
    int cut = n / 2;
    if (!u.distant) {
        // the widest axis of the centroids, then the cut of least energy x area (median past depth 36: the kernel walks
        // at most 64 levels)
        float clo[3] = { it[0].c[0], it[0].c[1], it[0].c[2] }, chi[3] = { it[0].c[0], it[0].c[1], it[0].c[2] };
        for (int i = 1; i < n; i++)
            for (int k = 0; k < 3; k++) {
                clo[k] = fminf(clo[k], it[i].c[k]);
                chi[k] = fmaxf(chi[k], it[i].c[k]);
            }
        int ax = 0;
        for (int k = 1; k < 3; k++)
            if (chi[k] - clo[k] > chi[ax] - clo[ax]) ax = k;
        qsort(it, (size_t)n, sizeof *it, ax == 0 ? cmp_x : ax == 1 ? cmp_y : cmp_z);
        if (depth < 36 && n > 2) {
            float* right_cost = malloc(sizeof(float) * (size_t)n);
            if (right_cost) {
                float lo[3], hi[3], e = 0.0f;
                for (int i = n - 1; i >= 1; i--) {
                    for (int k = 0; k < 3; k++) {
                        lo[k] = i == n - 1 ? it[i].lo[k] : fminf(lo[k], it[i].lo[k]);
                        hi[k] = i == n - 1 ? it[i].hi[k] : fmaxf(hi[k], it[i].hi[k]);
                    }
                    e += it[i].energy;
                    right_cost[i] = (e + 1e-6f) * box_area(lo, hi);
                }
                float best = INFINITY;
                e = 0.0f;
                for (int i = 0; i < n - 1; i++) {
                    for (int k = 0; k < 3; k++) {
                        lo[k] = i == 0 ? it[i].lo[k] : fminf(lo[k], it[i].lo[k]);
                        hi[k] = i == 0 ? it[i].hi[k] : fmaxf(hi[k], it[i].hi[k]);
                    }
                    e += it[i].energy;
                    float cost = (e + 1e-6f) * box_area(lo, hi) + right_cost[i + 1];
                    if (cost < best) {
                        best = cost;
                        cut = i + 1;
                    }
                }
                free(right_cost);
            }
        }
    }
    int left = b->next++, right = b->next++;
    write_node(b, node, &u, left, right, parent);
    build_range(b, it, cut, left, node, depth + 1);
    build_range(b, it + cut, n - cut, right, node, depth + 1);
}

uint32_t render_light_tree_floats(int nlights) {
    if (nlights < 2) return 0;
    return (uint32_t)(LT_HEADER + (2 * nlights - 1) * LTN_SIZE + nlights);
}

int render_light_tree_build(float* f, uint32_t tree_off, uint32_t light_off, const float* power, int nlights,
                            float scene_r2, const float* boxes) {
    if (nlights < 2 || !f || !power) return 0;
    LtItem* items = calloc((size_t)nlights, sizeof *items);
    if (!items) return 0;
    int ndist = 0;
    float r2 = scene_r2 > 1e-8f ? scene_r2 : 1.0f;
    for (int i = 0; i < nlights; i++) {
        const float* l = f + light_off + (uint32_t)i * KL_SIZE;
        LtItem* t = &items[i];
        t->light = i;
        t->energy = power[i] > 0.0f && isfinite(power[i]) ? power[i] : 0.0f;
        t->axis[2] = 1.0f;
        t->theta_o = (float)LT_PI;
        t->theta_e = (float)(LT_PI * 0.5);
        int type = get_int(l, KL_TYPE);
        float P[3] = { l[KL_POS], l[KL_POS + 1], l[KL_POS + 2] };
        float ext[3] = { 0.0f, 0.0f, 0.0f };
        if (type == KLIGHT_SUN || type == KLIGHT_BACKGROUND) {
            // its power as the scene build gives it: the root splits distant and local lights by power, as the pick
            // without the tree did (the suns' share of the samples unchanged: blend-materials PrincipledPBR against
            // Cycles moved 10% when the tree gave a sun every pick); among the distant ones, by power too
            t->distant = true;
            (void)r2;
            ndist++;
            continue;
        }
        if (type == KLIGHT_TRIANGLE) { // two-sided: every direction
            const float* bx = boxes ? boxes + (size_t)i * 6 : NULL;
            for (int k = 0; k < 3; k++) {
                t->lo[k] = bx ? bx[k] : 0.0f;
                t->hi[k] = bx ? bx[3 + k] : 0.0f;
            }
        } else if (type == KLIGHT_AREA) { // one side, around its direction
            const float* u = l + KL_AXIS_U;
            const float* w = l + KL_AXIS_V;
            for (int k = 0; k < 3; k++) {
                float e = 0.5f * (fabsf(u[k]) + fabsf(w[k]));
                t->lo[k] = P[k] - e;
                t->hi[k] = P[k] + e;
                t->axis[k] = l[KL_DIR + k];
            }
            norm3(t->axis);
            t->theta_o = 0.0f;
        } else { // point and spot: a sphere
            float r = fmaxf(l[KL_RADIUS], 0.0f);
            for (int k = 0; k < 3; k++) ext[k] = r;
            for (int k = 0; k < 3; k++) {
                t->lo[k] = P[k] - ext[k];
                t->hi[k] = P[k] + ext[k];
            }
            if (type == KLIGHT_SPOT) {
                for (int k = 0; k < 3; k++) t->axis[k] = l[KL_DIR + k];
                norm3(t->axis);
                t->theta_o = acosf(fminf(fmaxf(l[KL_COS_HALF], -1.0f), 1.0f));
            }
        }
        for (int k = 0; k < 3; k++) t->c[k] = 0.5f * (t->lo[k] + t->hi[k]);
    }
    // distant ones first, then the local ones (stable order)
    LtItem* sorted = malloc(sizeof(LtItem) * (size_t)nlights);
    if (!sorted) {
        free(items);
        return 0;
    }
    int a = 0, z = ndist;
    for (int i = 0; i < nlights; i++) sorted[items[i].distant ? a++ : z++] = items[i];
    LtBuild b = { f, tree_off + LT_HEADER, 1, sorted, 0 };
    put_int(f, tree_off, 2 * nlights - 1);
    if (ndist > 0 && ndist < nlights) { // the root: the distant side and the local side
        int left = b.next++, right = b.next++;
        LtItem u;
        item_union(sorted, nlights, &u);
        u.distant = false;
        write_node(&b, 0, &u, left, right, -1);
        put_int(f, b.base + LTN_FLAGS, LTNF_BY_POWER);
        build_range(&b, sorted, ndist, left, 0, 1);
        build_range(&b, sorted + ndist, nlights - ndist, right, 0, 1);
    } else {
        build_range(&b, sorted, nlights, 0, -1, 0);
    }
    // each light's leaf
    uint32_t leaf_off = b.base + (uint32_t)(2 * nlights - 1) * LTN_SIZE;
    for (int nd = 0; nd < 2 * nlights - 1; nd++) {
        int left = get_int(f, b.base + (uint32_t)nd * LTN_SIZE + LTN_LEFT);
        if (left < 0) put_int(f, leaf_off + (uint32_t)(-left - 1), nd);
    }
    free(sorted);
    free(items);
    return b.depth + 1;
}

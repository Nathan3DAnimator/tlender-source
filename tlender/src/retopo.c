// Retopology core (retopo.h): the target surface's BVH and the manual tools' geometry.
#include "retopo.h"

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"
#include "retopo_settings.h"
#include "mesh_attr.h"
#include "sculpt.h"
#include "shapekey.h"

// ---------------------------------------------------------------------------
// Target surface
// ---------------------------------------------------------------------------

void retopo_surface_free(RetopoSurface* s) {
    free(s->p);
    free(s->tri);
    free(s->tn);
    free(s->tri_face);
    free(s->bmin);
    free(s->bmax);
    free(s->child);
    free(s->count);
    free(s->order);
    memset(s, 0, sizeof *s);
}

uint64_t retopo_surface_key(const Mesh* m, mat4 world) {
    uint64_t h = 1469598103934665603ull;
    uint64_t parts[5] = { (uint64_t)(uintptr_t)m, m->revision, m->topo_stamp, m->vert_count, m->deform_serial };
    for (int i = 0; i < 5; i++) h = (h ^ parts[i]) * 1099511628211ull;
    const unsigned char* b = (const unsigned char*)world.m;
    for (size_t i = 0; i < sizeof world.m; i++) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

#define LEAF_TRIS 4
#define SAH_BINS 12

typedef struct BvhBuild {
    RetopoSurface* s;
    float (*cen)[3];
    float (*tlo)[3], (*thi)[3]; // per triangle bounds
} BvhBuild;

static void node_bounds(BvhBuild* b, uint32_t node, uint32_t first, uint32_t count, float clo[3], float chi[3]) {
    RetopoSurface* s = b->s;
    float lo[3] = { FLT_MAX, FLT_MAX, FLT_MAX }, hi[3] = { -FLT_MAX, -FLT_MAX, -FLT_MAX };
    for (int a = 0; a < 3; a++) {
        clo[a] = FLT_MAX;
        chi[a] = -FLT_MAX;
    }
    for (uint32_t i = first; i < first + count; i++) {
        uint32_t t = s->order[i];
        for (int a = 0; a < 3; a++) {
            lo[a] = b->tlo[t][a] < lo[a] ? b->tlo[t][a] : lo[a];
            hi[a] = b->thi[t][a] > hi[a] ? b->thi[t][a] : hi[a];
            clo[a] = b->cen[t][a] < clo[a] ? b->cen[t][a] : clo[a];
            chi[a] = b->cen[t][a] > chi[a] ? b->cen[t][a] : chi[a];
        }
    }
    memcpy(s->bmin[node], lo, sizeof lo);
    memcpy(s->bmax[node], hi, sizeof hi);
}

static float box_area(const float lo[3], const float hi[3]) {
    float dx = hi[0] - lo[0], dy = hi[1] - lo[1], dz = hi[2] - lo[2];
    if (dx < 0.0f) return 0.0f;
    return dx * dy + dy * dz + dz * dx;
}

// Splits [first, first + count) by binned SAH (the median when the centroids collapse); returns the left count.
static uint32_t split_items(BvhBuild* b, uint32_t first, uint32_t count, const float clo[3], const float chi[3]) {
    RetopoSurface* s = b->s;
    int axis = 0;
    for (int a = 1; a < 3; a++)
        if (chi[a] - clo[a] > chi[axis] - clo[axis]) axis = a;
    float ext = chi[axis] - clo[axis];
    if (!(ext > 1e-20f)) return count / 2;
    struct { float lo[3], hi[3]; uint32_t n; } bins[SAH_BINS];
    for (int k = 0; k < SAH_BINS; k++) {
        bins[k].n = 0;
        for (int a = 0; a < 3; a++) {
            bins[k].lo[a] = FLT_MAX;
            bins[k].hi[a] = -FLT_MAX;
        }
    }
    float scale = (float)SAH_BINS / ext;
    for (uint32_t i = first; i < first + count; i++) {
        uint32_t t = s->order[i];
        int k = (int)((b->cen[t][axis] - clo[axis]) * scale);
        k = k < 0 ? 0 : (k >= SAH_BINS ? SAH_BINS - 1 : k);
        bins[k].n++;
        for (int a = 0; a < 3; a++) {
            bins[k].lo[a] = fminf(bins[k].lo[a], b->tlo[t][a]);
            bins[k].hi[a] = fmaxf(bins[k].hi[a], b->thi[t][a]);
        }
    }
    float right_area[SAH_BINS];
    uint32_t right_n[SAH_BINS];
    float lo[3] = { FLT_MAX, FLT_MAX, FLT_MAX }, hi[3] = { -FLT_MAX, -FLT_MAX, -FLT_MAX };
    uint32_t n = 0;
    for (int k = SAH_BINS - 1; k > 0; k--) {
        n += bins[k].n;
        for (int a = 0; a < 3; a++) {
            lo[a] = fminf(lo[a], bins[k].lo[a]);
            hi[a] = fmaxf(hi[a], bins[k].hi[a]);
        }
        right_area[k] = box_area(lo, hi);
        right_n[k] = n;
    }
    float best = FLT_MAX;
    int best_k = -1;
    for (int a = 0; a < 3; a++) {
        lo[a] = FLT_MAX;
        hi[a] = -FLT_MAX;
    }
    n = 0;
    for (int k = 0; k < SAH_BINS - 1; k++) {
        n += bins[k].n;
        for (int a = 0; a < 3; a++) {
            lo[a] = fminf(lo[a], bins[k].lo[a]);
            hi[a] = fmaxf(hi[a], bins[k].hi[a]);
        }
        if (!n || !right_n[k + 1]) continue;
        float cost = box_area(lo, hi) * (float)n + right_area[k + 1] * (float)right_n[k + 1];
        if (cost < best) {
            best = cost;
            best_k = k;
        }
    }
    if (best_k < 0) return count / 2;
    float split = clo[axis] + (float)(best_k + 1) / scale;
    uint32_t i = first, j = first + count;
    while (i < j) {
        if (b->cen[s->order[i]][axis] < split) {
            i++;
        } else {
            j--;
            uint32_t tmp = s->order[i];
            s->order[i] = s->order[j];
            s->order[j] = tmp;
        }
    }
    uint32_t left = i - first;
    if (left == 0 || left == count) left = count / 2;
    return left;
}

typedef struct BvhTask {
    uint32_t node, first, count;
    uint32_t next_node; // the subtree's node range: nodes from next_node on
} BvhTask;

// Builds the subtree of `node` with nodes allocated from *next (children in pairs).
static void build_subtree(BvhBuild* b, uint32_t node, uint32_t first, uint32_t count, uint32_t* next) {
    RetopoSurface* s = b->s;
    BvhTask stack[96];
    int sp = 0;
    stack[sp++] = (BvhTask){ node, first, count, 0 };
    while (sp) {
        BvhTask t = stack[--sp];
        float clo[3], chi[3];
        node_bounds(b, t.node, t.first, t.count, clo, chi);
        if (t.count <= LEAF_TRIS || sp >= 94) {
            s->child[t.node] = t.first;
            s->count[t.node] = t.count;
            continue;
        }
        uint32_t left = split_items(b, t.first, t.count, clo, chi);
        uint32_t c0 = *next;
        *next += 2;
        s->child[t.node] = c0;
        s->count[t.node] = 0;
        stack[sp++] = (BvhTask){ c0, t.first, left, 0 };
        stack[sp++] = (BvhTask){ c0 + 1, t.first + left, t.count - left, 0 };
    }
}

typedef struct SubJob {
    BvhBuild* b;
    BvhTask* tasks;
} SubJob;

static void sub_job(void* arg, int i) {
    SubJob* j = arg;
    BvhTask* t = &j->tasks[i];
    uint32_t next = t->next_node;
    build_subtree(j->b, t->node, t->first, t->count, &next);
}

typedef struct PrepJob {
    RetopoSurface* s;
    BvhBuild* b;
    uint32_t chunk;
} PrepJob;

static void prep_job(void* arg, int c) {
    PrepJob* j = arg;
    RetopoSurface* s = j->s;
    uint32_t t0 = (uint32_t)c * j->chunk, t1 = t0 + j->chunk < s->tri_count ? t0 + j->chunk : s->tri_count;
    for (uint32_t t = t0; t < t1; t++) {
        vec3 a = s->p[s->tri[t][0]], b = s->p[s->tri[t][1]], d = s->p[s->tri[t][2]];
        vec3 lo = v3_min(a, v3_min(b, d)), hi = v3_max(a, v3_max(b, d));
        j->b->tlo[t][0] = lo.x, j->b->tlo[t][1] = lo.y, j->b->tlo[t][2] = lo.z;
        j->b->thi[t][0] = hi.x, j->b->thi[t][1] = hi.y, j->b->thi[t][2] = hi.z;
        j->b->cen[t][0] = (a.x + b.x + d.x) / 3.0f;
        j->b->cen[t][1] = (a.y + b.y + d.y) / 3.0f;
        j->b->cen[t][2] = (a.z + b.z + d.z) / 3.0f;
        vec3 n = v3_cross(v3_sub(b, a), v3_sub(d, a));
        float l = v3_len(n);
        s->tn[t] = l > 0.0f ? v3_scale(n, 1.0f / l) : v3(0, 0, 1);
        s->order[t] = t;
    }
}

static bool build_bvh(RetopoSurface* s) {
    uint32_t n = s->tri_count;
    uint32_t cap = 2 * n + 2;
    s->bmin = malloc(sizeof *s->bmin * cap);
    s->bmax = malloc(sizeof *s->bmax * cap);
    s->child = malloc(sizeof *s->child * cap);
    s->count = malloc(sizeof *s->count * cap);
    s->order = malloc(sizeof *s->order * (n + 1));
    s->tn = malloc(sizeof *s->tn * (n + 1));
    BvhBuild b = { s, malloc(sizeof *b.cen * (n + 1)), malloc(sizeof *b.tlo * (n + 1)), malloc(sizeof *b.thi * (n + 1)) };
    if (!s->bmin || !s->bmax || !s->child || !s->count || !s->order || !s->tn || !b.cen || !b.tlo || !b.thi) {
        free(b.cen);
        free(b.tlo);
        free(b.thi);
        return false;
    }
    PrepJob pj = { s, &b, 16384 };
    tl_parallel_for((int)((n + pj.chunk - 1) / pj.chunk), prep_job, &pj);
    // top levels serially until there are enough subtrees for the threads, then the subtrees in parallel
    uint32_t next = 1;
    BvhTask* front = malloc(sizeof *front * 1024);
    BvhTask* nf = malloc(sizeof *nf * 1024);
    if (!front || !nf) {
        free(front);
        free(nf);
        free(b.cen);
        free(b.tlo);
        free(b.thi);
        return false;
    }
    int fc = 0;
    front[fc++] = (BvhTask){ 0, 0, n, 0 };
    int want = tl_pool_threads() * 8;
    while (fc && fc < want && fc * 2 <= 1024) {
        int nn = 0;
        bool split_any = false;
        for (int i = 0; i < fc; i++) {
            BvhTask t = front[i];
            float clo[3], chi[3];
            node_bounds(&b, t.node, t.first, t.count, clo, chi);
            if (t.count <= 4096) { // small enough: stays for the parallel phase as it is
                nf[nn++] = t;
                continue;
            }
            uint32_t left = split_items(&b, t.first, t.count, clo, chi);
            uint32_t c0 = next;
            next += 2;
            s->child[t.node] = c0;
            s->count[t.node] = 0;
            nf[nn++] = (BvhTask){ c0, t.first, left, 0 };
            nf[nn++] = (BvhTask){ c0 + 1, t.first + left, t.count - left, 0 };
            split_any = true;
        }
        BvhTask* tmp = front;
        front = nf;
        nf = tmp;
        fc = nn;
        if (!split_any) break;
    }
    for (int i = 0; i < fc; i++) { // each subtree gets 2 * count nodes
        front[i].next_node = next;
        next += 2 * front[i].count;
    }
    SubJob sj = { &b, front };
    tl_parallel_for(fc, sub_job, &sj);
    s->node_count = next;
    free(front);
    free(nf);
    free(b.cen);
    free(b.tlo);
    free(b.thi);
    vec3 lo = v3(s->bmin[0][0], s->bmin[0][1], s->bmin[0][2]), hi = v3(s->bmax[0][0], s->bmax[0][1], s->bmax[0][2]);
    s->diag = n ? v3_len(v3_sub(hi, lo)) : 0.0f;
    return true;
}

bool retopo_surface_build_raw(RetopoSurface* s, const vec3* p, uint32_t nv, const uint32_t (*tri)[3], uint32_t nt) {
    retopo_surface_free(s);
    s->p = malloc(sizeof *s->p * (nv + 1));
    s->tri = malloc(sizeof *s->tri * (nt + 1));
    s->tri_face = malloc(sizeof *s->tri_face * (nt + 1));
    if (!s->p || !s->tri || !s->tri_face) {
        retopo_surface_free(s);
        return false;
    }
    memcpy(s->p, p, sizeof *p * nv);
    memcpy(s->tri, tri, sizeof *tri * nt);
    for (uint32_t t = 0; t < nt; t++) s->tri_face[t] = t;
    s->vert_count = nv;
    s->tri_count = nt;
    if (!build_bvh(s)) {
        retopo_surface_free(s);
        return false;
    }
    return true;
}

typedef struct XformJob {
    RetopoSurface* s;
    const Mesh* m;
    mat4 w;
    uint32_t chunk;
} XformJob;

static void xform_job(void* arg, int c) {
    XformJob* j = arg;
    uint32_t v0 = (uint32_t)c * j->chunk, v1 = v0 + j->chunk < j->m->vert_count ? v0 + j->chunk : j->m->vert_count;
    for (uint32_t v = v0; v < v1; v++) j->s->p[v] = mat4_mul_point(j->w, j->m->co[v]);
}

bool retopo_surface_build(RetopoSurface* s, const Mesh* m, mat4 world) {
    retopo_surface_free(s);
    uint32_t nt = 0;
    for (uint32_t f = 0; f < m->face_count; f++) nt += m->face_size[f] >= 3 ? m->face_size[f] - 2 : 0;
    s->p = malloc(sizeof *s->p * (m->vert_count + 1));
    s->tri = malloc(sizeof *s->tri * (nt + 1));
    s->tri_face = malloc(sizeof *s->tri_face * (nt + 1));
    if (!s->p || !s->tri || !s->tri_face) {
        retopo_surface_free(s);
        return false;
    }
    XformJob xj = { s, m, world, 65536 };
    tl_parallel_for((int)((m->vert_count + xj.chunk - 1) / xj.chunk), xform_job, &xj);
    // the faces' own triangles (rindices) when they follow the loops, else fans
    bool by_loops = m->rvert_count == m->loop_count && m->tri_count == nt && m->rindices && m->tri_face;
    if (by_loops) {
        for (uint32_t t = 0; t < nt; t++) {
            for (int k = 0; k < 3; k++) s->tri[t][k] = m->loops[m->rindices[t * 3 + k]];
            s->tri_face[t] = m->tri_face[t];
        }
    } else {
        uint32_t t = 0;
        for (uint32_t f = 0; f < m->face_count; f++) {
            uint32_t st = m->face_start[f], k = m->face_size[f];
            for (uint32_t i = 1; i + 1 < k; i++) {
                s->tri[t][0] = m->loops[st];
                s->tri[t][1] = m->loops[st + i];
                s->tri[t][2] = m->loops[st + i + 1];
                s->tri_face[t++] = f;
            }
        }
    }
    s->vert_count = m->vert_count;
    s->tri_count = nt;
    if (!build_bvh(s)) {
        retopo_surface_free(s);
        return false;
    }
    s->key = retopo_surface_key(m, world);
    return true;
}

static bool ray_box(const float* lo, const float* hi, vec3 ro, vec3 inv, float tmax) {
    float t0 = 0.0f, t1 = tmax;
    float o[3] = { ro.x, ro.y, ro.z }, iv[3] = { inv.x, inv.y, inv.z };
    for (int a = 0; a < 3; a++) {
        float ta = (lo[a] - o[a]) * iv[a], tb = (hi[a] - o[a]) * iv[a];
        if (ta > tb) {
            float t = ta;
            ta = tb;
            tb = t;
        }
        t0 = ta > t0 ? ta : t0;
        t1 = tb < t1 ? tb : t1;
        if (t0 > t1) return false;
    }
    return true;
}

float retopo_surface_ray(const RetopoSurface* s, vec3 ro, vec3 rd, vec3* hit, vec3* normal, uint32_t* tri) {
    if (!s->node_count) return -1.0f;
    vec3 inv = v3(rd.x != 0.0f ? 1.0f / rd.x : 1e30f, rd.y != 0.0f ? 1.0f / rd.y : 1e30f, rd.z != 0.0f ? 1.0f / rd.z : 1e30f);
    uint32_t stack[128];
    int sp = 0;
    stack[sp++] = 0;
    float best = FLT_MAX;
    uint32_t bt = UINT32_MAX;
    while (sp) {
        uint32_t nd = stack[--sp];
        if (!ray_box(s->bmin[nd], s->bmax[nd], ro, inv, best)) continue;
        if (s->count[nd]) {
            for (uint32_t i = s->child[nd]; i < s->child[nd] + s->count[nd]; i++) {
                uint32_t t = s->order[i];
                vec3 a = s->p[s->tri[t][0]], b = s->p[s->tri[t][1]], c = s->p[s->tri[t][2]];
                vec3 e1 = v3_sub(b, a), e2 = v3_sub(c, a), pv = v3_cross(rd, e2);
                float det = v3_dot(e1, pv);
                if (fabsf(det) < 1e-20f) continue;
                float id = 1.0f / det;
                vec3 tv = v3_sub(ro, a);
                float u = v3_dot(tv, pv) * id;
                if (u < 0.0f || u > 1.0f) continue;
                vec3 q = v3_cross(tv, e1);
                float v = v3_dot(rd, q) * id;
                if (v < 0.0f || u + v > 1.0f) continue;
                float d = v3_dot(e2, q) * id;
                if (d > 0.0f && d < best) {
                    best = d;
                    bt = t;
                }
            }
        } else if (sp < 126) {
            stack[sp++] = s->child[nd];
            stack[sp++] = s->child[nd] + 1;
        }
    }
    if (bt == UINT32_MAX) return -1.0f;
    if (hit) *hit = v3_add(ro, v3_scale(rd, best));
    if (normal) *normal = s->tn[bt];
    if (tri) *tri = bt;
    return best;
}

// Closest point of triangle abc to p (Ericson, Real-Time Collision Detection 5.1.5).
static vec3 closest_on_tri(vec3 p, vec3 a, vec3 b, vec3 c) {
    vec3 ab = v3_sub(b, a), ac = v3_sub(c, a), ap = v3_sub(p, a);
    float d1 = v3_dot(ab, ap), d2 = v3_dot(ac, ap);
    if (d1 <= 0.0f && d2 <= 0.0f) return a;
    vec3 bp = v3_sub(p, b);
    float d3 = v3_dot(ab, bp), d4 = v3_dot(ac, bp);
    if (d3 >= 0.0f && d4 <= d3) return b;
    float vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) {
        float v = d1 / (d1 - d3);
        return v3_add(a, v3_scale(ab, v));
    }
    vec3 cp = v3_sub(p, c);
    float d5 = v3_dot(ab, cp), d6 = v3_dot(ac, cp);
    if (d6 >= 0.0f && d5 <= d6) return c;
    float vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) {
        float w = d2 / (d2 - d6);
        return v3_add(a, v3_scale(ac, w));
    }
    float va = d3 * d6 - d5 * d4;
    if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) {
        float w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
        return v3_add(b, v3_scale(v3_sub(c, b), w));
    }
    float denom = 1.0f / (va + vb + vc);
    float v = vb * denom, w = vc * denom;
    return v3_add(a, v3_add(v3_scale(ab, v), v3_scale(ac, w)));
}

static float box_dist2(const float* lo, const float* hi, vec3 p) {
    float pv[3] = { p.x, p.y, p.z }, d = 0.0f;
    for (int a = 0; a < 3; a++) {
        float e = pv[a] < lo[a] ? lo[a] - pv[a] : (pv[a] > hi[a] ? pv[a] - hi[a] : 0.0f);
        d += e * e;
    }
    return d;
}

bool retopo_surface_nearest(const RetopoSurface* s, vec3 p, float max_dist, vec3* out, vec3* normal, uint32_t* tri) {
    if (!s->node_count) return false;
    float best = max_dist < 1e18f ? max_dist * max_dist : FLT_MAX;
    uint32_t bt = UINT32_MAX;
    vec3 bp = p;
    uint32_t stack[128];
    int sp = 0;
    stack[sp++] = 0;
    while (sp) {
        uint32_t nd = stack[--sp];
        if (box_dist2(s->bmin[nd], s->bmax[nd], p) >= best) continue;
        if (s->count[nd]) {
            for (uint32_t i = s->child[nd]; i < s->child[nd] + s->count[nd]; i++) {
                uint32_t t = s->order[i];
                vec3 q = closest_on_tri(p, s->p[s->tri[t][0]], s->p[s->tri[t][1]], s->p[s->tri[t][2]]);
                vec3 d = v3_sub(q, p);
                float d2 = v3_dot(d, d);
                if (d2 < best) {
                    best = d2;
                    bt = t;
                    bp = q;
                }
            }
        } else if (sp < 126) { // nearer child last (popped first)
            uint32_t c0 = s->child[nd], c1 = c0 + 1;
            float a0 = box_dist2(s->bmin[c0], s->bmax[c0], p), a1 = box_dist2(s->bmin[c1], s->bmax[c1], p);
            if (a0 < a1) {
                stack[sp++] = c1;
                stack[sp++] = c0;
            } else {
                stack[sp++] = c0;
                stack[sp++] = c1;
            }
        }
    }
    if (bt == UINT32_MAX) return false;
    if (out) *out = bp;
    if (normal) *normal = s->tn[bt];
    if (tri) *tri = bt;
    return true;
}

vec3 retopo_surface_normal_at(const RetopoSurface* s, uint32_t tri, vec3 p) {
    (void)p;
    return tri < s->tri_count ? s->tn[tri] : v3(0, 0, 1);
}

// ---------------------------------------------------------------------------
// Projection and relaxation
// ---------------------------------------------------------------------------

void retopo_ctx_init(RetopoCtx* c, Mesh* m, mat4 obj, const RetopoSurface* surf) {
    memset(c, 0, sizeof *c);
    c->m = m;
    c->obj = obj;
    if (!mat4_inverse(obj, &c->inv)) c->inv = mat4_identity();
    c->surf = surf;
    c->mirror_dist = 1e-3f;
}

static vec3 keep_mirror(const RetopoCtx* c, vec3 local, vec3 before) {
    if (c->mirror_x && fabsf(before.x) <= c->mirror_dist) local.x = 0.0f;
    if (c->mirror_x && local.x < 0.0f && before.x >= 0.0f) local.x = 0.0f; // clipping: never crosses the plane
    return local;
}

vec3 retopo_snap_local(const RetopoCtx* c, vec3 world) {
    vec3 q = world;
    if (c->surf && c->surf->node_count) retopo_surface_nearest(c->surf, world, FLT_MAX, &q, NULL, NULL);
    vec3 l = mat4_mul_point(c->inv, q);
    if (c->mirror_x && fabsf(mat4_mul_point(c->inv, world).x) <= c->mirror_dist) l.x = 0.0f;
    return l;
}

typedef struct ProjJob {
    RetopoCtx* c;
    const uint32_t* verts;
    uint32_t n, chunk;
    uint32_t moved;
} ProjJob;

static void proj_job(void* arg, int k) {
    ProjJob* j = arg;
    RetopoCtx* c = j->c;
    uint32_t i0 = (uint32_t)k * j->chunk, i1 = i0 + j->chunk < j->n ? i0 + j->chunk : j->n;
    for (uint32_t i = i0; i < i1; i++) {
        uint32_t v = j->verts ? j->verts[i] : i;
        if (v >= c->m->vert_count) continue;
        vec3 before = c->m->co[v];
        vec3 w = mat4_mul_point(c->obj, before), q;
        if (!retopo_surface_nearest(c->surf, w, FLT_MAX, &q, NULL, NULL)) continue;
        c->m->co[v] = keep_mirror(c, mat4_mul_point(c->inv, q), before);
    }
}

uint32_t retopo_project_verts(RetopoCtx* c, const uint32_t* verts, uint32_t n) {
    if (!c->surf || !c->surf->node_count) return 0;
    if (!verts) n = c->m->vert_count;
    ProjJob j = { c, verts, n, 1024, 0 };
    tl_parallel_for((int)((n + j.chunk - 1) / j.chunk), proj_job, &j);
    if (verts && n < c->m->vert_count / 2) mesh_update_positions_verts(c->m, verts, n);
    else mesh_update_positions(c->m);
    return n;
}

// Per vertex: its neighbors along edges (CSR) and whether it is on a boundary (an edge with one face).
typedef struct VertGraph {
    uint32_t* start;
    uint32_t* nb;
    uint8_t* boundary;
} VertGraph;

static void graph_free(VertGraph* g) {
    free(g->start);
    free(g->nb);
    free(g->boundary);
    memset(g, 0, sizeof *g);
}

static bool graph_build(VertGraph* g, const Mesh* m) {
    memset(g, 0, sizeof *g);
    uint32_t nv = m->vert_count;
    g->start = calloc(nv + 2, sizeof *g->start);
    g->boundary = calloc(nv + 1, 1);
    uint8_t* eb = retopo_boundary_edges(m);
    if (!g->start || !g->boundary || (!eb && m->edge_count)) {
        free(eb);
        graph_free(g);
        return false;
    }
    for (uint32_t e = 0; e < m->edge_count; e++) {
        g->start[m->edges[e][0] + 1]++;
        g->start[m->edges[e][1] + 1]++;
        if (eb[e]) g->boundary[m->edges[e][0]] = g->boundary[m->edges[e][1]] = 1;
    }
    for (uint32_t e = 0; e < m->loose_count; e++) {
        g->start[m->loose[e][0] + 1]++;
        g->start[m->loose[e][1] + 1]++;
        g->boundary[m->loose[e][0]] = g->boundary[m->loose[e][1]] = 1;
    }
    free(eb);
    for (uint32_t v = 0; v < nv; v++) g->start[v + 1] += g->start[v];
    g->nb = malloc(sizeof *g->nb * (g->start[nv] + 1));
    uint32_t* at = malloc(sizeof *at * (nv + 1));
    if (!g->nb || !at) {
        free(at);
        graph_free(g);
        return false;
    }
    memcpy(at, g->start, sizeof *at * nv);
    for (uint32_t e = 0; e < m->edge_count; e++) {
        uint32_t a = m->edges[e][0], b = m->edges[e][1];
        g->nb[at[a]++] = b;
        g->nb[at[b]++] = a;
    }
    for (uint32_t e = 0; e < m->loose_count; e++) {
        uint32_t a = m->loose[e][0], b = m->loose[e][1];
        g->nb[at[a]++] = b;
        g->nb[at[b]++] = a;
    }
    free(at);
    return true;
}

typedef struct RelaxJob {
    RetopoCtx* c;
    const VertGraph* g;
    const float* weights;
    const vec3* in;
    vec3* out;
    float strength;
    bool lock_boundary;
    uint32_t chunk;
} RelaxJob;

static void relax_job(void* arg, int k) {
    RelaxJob* j = arg;
    RetopoCtx* c = j->c;
    Mesh* m = c->m;
    uint32_t v0 = (uint32_t)k * j->chunk, v1 = v0 + j->chunk < m->vert_count ? v0 + j->chunk : m->vert_count;
    for (uint32_t v = v0; v < v1; v++) {
        vec3 p = j->in[v];
        j->out[v] = p;
        float w = j->weights ? j->weights[v] : 1.0f;
        if (w <= 0.0f) continue;
        if (j->lock_boundary && j->g->boundary[v]) { // stays, but on the surface
            vec3 q;
            if (c->surf && c->surf->node_count && retopo_surface_nearest(c->surf, mat4_mul_point(c->obj, p), FLT_MAX, &q, NULL, NULL))
                j->out[v] = keep_mirror(c, mat4_mul_point(c->inv, q), p);
            continue;
        }
        uint32_t a = j->g->start[v], b = j->g->start[v + 1];
        if (b - a < 2) continue;
        vec3 avg = v3(0, 0, 0);
        for (uint32_t i = a; i < b; i++) avg = v3_add(avg, j->in[j->g->nb[i]]);
        avg = v3_scale(avg, 1.0f / (float)(b - a));
        vec3 np = v3_add(p, v3_scale(v3_sub(avg, p), clampf(w * j->strength, 0.0f, 1.0f)));
        vec3 wp = mat4_mul_point(c->obj, np), q;
        if (c->surf && c->surf->node_count && retopo_surface_nearest(c->surf, wp, FLT_MAX, &q, NULL, NULL))
            np = mat4_mul_point(c->inv, q);
        j->out[v] = keep_mirror(c, np, p);
    }
}

uint32_t retopo_relax(RetopoCtx* c, const float* weights, int iterations, float strength, bool lock_boundary) {
    Mesh* m = c->m;
    VertGraph g;
    if (!m->vert_count || !graph_build(&g, m)) return 0;
    vec3* tmp = malloc(sizeof *tmp * m->vert_count);
    if (!tmp) {
        graph_free(&g);
        return 0;
    }
    RelaxJob j = { c, &g, weights, m->co, tmp, strength, lock_boundary, 2048 };
    int chunks = (int)((m->vert_count + j.chunk - 1) / j.chunk);
    for (int it = 0; it < iterations; it++) {
        j.in = m->co;
        j.out = tmp;
        tl_parallel_for(chunks, relax_job, &j);
        memcpy(m->co, tmp, sizeof *tmp * m->vert_count);
    }
    free(tmp);
    uint32_t moved = 0;
    for (uint32_t v = 0; v < m->vert_count; v++) moved += (!weights || weights[v] > 0.0f) ? 1 : 0;
    graph_free(&g);
    mesh_update_positions(m);
    return moved;
}

// ---------------------------------------------------------------------------
// Topology helpers
// ---------------------------------------------------------------------------

uint8_t* retopo_boundary_edges(const Mesh* m) {
    uint8_t* out = calloc(m->edge_count + 1, 1);
    uint32_t* le = mesh_loop_edges(m);
    uint16_t* cnt = calloc(m->edge_count + 1, sizeof *cnt);
    if (!out || !le || !cnt) {
        free(out);
        free(le);
        free(cnt);
        return NULL;
    }
    for (uint32_t l = 0; l < m->loop_count; l++)
        if (le[l] < m->edge_count && cnt[le[l]] < 60000) cnt[le[l]]++;
    for (uint32_t e = 0; e < m->edge_count; e++) out[e] = cnt[e] == 1;
    free(le);
    free(cnt);
    return out;
}

uint32_t retopo_nearest_vert(const Mesh* m, vec3 p, float dist, uint32_t skip) {
    uint32_t best = UINT32_MAX;
    float bd = dist * dist;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        if (v == skip) continue;
        vec3 d = v3_sub(m->co[v], p);
        float d2 = v3_dot(d, d);
        if (d2 <= bd) {
            bd = d2;
            best = v;
        }
    }
    return best;
}

uint32_t retopo_vert_weld(Mesh* m, vec3 local, float weld) {
    uint32_t v = weld > 0.0f ? retopo_nearest_vert(m, local, weld, UINT32_MAX) : UINT32_MAX;
    if (v != UINT32_MAX) return v;
    v = mesh_add_vert(m, local);
    m->vsel[v] = false;
    return v;
}

static bool face_exists(const Mesh* m, const uint32_t* verts, int n) {
    for (uint32_t f = 0; f < m->face_count; f++) {
        if ((int)m->face_size[f] != n) continue;
        uint32_t s = m->face_start[f];
        int hit = 0;
        for (int i = 0; i < n; i++)
            for (int k = 0; k < n; k++)
                if (m->loops[s + k] == verts[i]) {
                    hit++;
                    break;
                }
        if (hit == n) return true;
    }
    return false;
}

// +1 when an existing face uses the directed edge a -> b (the new face must use b -> a), -1 for b -> a, 0 none.
static int edge_use(const Mesh* m, uint32_t a, uint32_t b) {
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s = m->face_start[f], n = m->face_size[f];
        for (uint32_t i = 0; i < n; i++) {
            uint32_t x = m->loops[s + i], y = m->loops[s + (i + 1) % n];
            if (x == a && y == b) return 1;
            if (x == b && y == a) return -1;
        }
    }
    return 0;
}

uint32_t retopo_add_face(RetopoCtx* c, const uint32_t* verts_in, int n) {
    Mesh* m = c->m;
    if (n < 3 || n > 64) return UINT32_MAX;
    uint32_t verts[64];
    memcpy(verts, verts_in, sizeof *verts * (size_t)n);
    for (int i = 0; i < n; i++) {
        if (verts[i] >= m->vert_count) return UINT32_MAX;
        for (int k = i + 1; k < n; k++)
            if (verts[i] == verts[k]) return UINT32_MAX;
    }
    if (face_exists(m, verts, n)) return UINT32_MAX;
    // winding: the neighbors' first, else the surface's normal
    int vote = 0;
    for (int i = 0; i < n; i++) vote += edge_use(m, verts[i], verts[(i + 1) % n]);
    bool flip = vote > 0;
    if (vote == 0) {
        vec3 nn = v3(0, 0, 0), cen = v3(0, 0, 0);
        for (int i = 0; i < n; i++) {
            vec3 a = mat4_mul_point(c->obj, m->co[verts[i]]), b = mat4_mul_point(c->obj, m->co[verts[(i + 1) % n]]);
            nn = v3_add(nn, v3_cross(a, b));
            cen = v3_add(cen, a);
        }
        cen = v3_scale(cen, 1.0f / (float)n);
        vec3 sn;
        if (c->surf && c->surf->node_count && retopo_surface_nearest(c->surf, cen, FLT_MAX, NULL, &sn, NULL))
            flip = v3_dot(nn, sn) < 0.0f;
    }
    if (flip)
        for (int i = 0; i < n / 2; i++) {
            uint32_t t = verts[i];
            verts[i] = verts[n - 1 - i];
            verts[n - 1 - i] = t;
        }
    mesh_add_face(m, verts, (uint32_t)n);
    // a loose edge now on the face goes (it is a face edge)
    uint32_t w = 0;
    for (uint32_t e = 0; e < m->loose_count; e++) {
        bool on = false;
        for (int i = 0; i < n && !on; i++) {
            uint32_t a = verts[i], b = verts[(i + 1) % n];
            on = (m->loose[e][0] == a && m->loose[e][1] == b) || (m->loose[e][0] == b && m->loose[e][1] == a);
        }
        if (!on) {
            m->loose[w][0] = m->loose[e][0];
            m->loose[w++][1] = m->loose[e][1];
        }
    }
    m->loose_count = w;
    return m->face_count - 1;
}

// Resamples a polyline into n points evenly spaced by arc length (closed: the loop, n points without the repeat).
static void resample(const vec3* in, int k, bool closed, int n, vec3* out) {
    if (k <= 0 || n <= 0) return;
    if (k == 1) {
        for (int i = 0; i < n; i++) out[i] = in[0];
        return;
    }
    int segs = closed ? k : k - 1;
    float total = 0.0f;
    for (int i = 0; i < segs; i++) total += v3_len(v3_sub(in[(i + 1) % k], in[i]));
    float step = total / (float)(closed ? n : (n > 1 ? n - 1 : 1));
    int seg = 0;
    float seg_start = 0.0f;
    for (int i = 0; i < n; i++) {
        float d = step * (float)i;
        while (seg < segs - 1) {
            float l = v3_len(v3_sub(in[(seg + 1) % k], in[seg]));
            if (seg_start + l >= d) break;
            seg_start += l;
            seg++;
        }
        vec3 a = in[seg], b = in[(seg + 1) % k];
        float l = v3_len(v3_sub(b, a));
        float t = l > 0.0f ? clampf((d - seg_start) / l, 0.0f, 1.0f) : 0.0f;
        out[i] = v3_add(a, v3_scale(v3_sub(b, a), t));
    }
}

static float polyline_length(const vec3* p, int n, bool closed) {
    float t = 0.0f;
    for (int i = 0; i + 1 < n; i++) t += v3_len(v3_sub(p[i + 1], p[i]));
    if (closed && n > 2) t += v3_len(v3_sub(p[0], p[n - 1]));
    return t;
}

// ---------------------------------------------------------------------------
// PolyStrips
// ---------------------------------------------------------------------------

uint32_t retopo_strip(RetopoCtx* c, const vec3* stroke, int n, float width, int segments, float weld) {
    Mesh* m = c->m;
    if (n < 2 || width <= 0.0f) return 0;
    float len = polyline_length(stroke, n, false);
    if (len < width * 0.25f) return 0;
    int seg = segments > 0 ? segments : (int)fmaxf(1.0f, roundf(len / width));
    if (seg > 512) seg = 512;
    vec3* pts = malloc(sizeof *pts * (size_t)(seg + 1));
    uint32_t* left = malloc(sizeof *left * (size_t)(seg + 1));
    uint32_t* right = malloc(sizeof *right * (size_t)(seg + 1));
    if (!pts || !left || !right) {
        free(pts);
        free(left);
        free(right);
        return 0;
    }
    resample(stroke, n, false, seg + 1, pts);
    mesh_select_all(m, false);
    for (int i = 0; i <= seg; i++) {
        vec3 tan = v3_sub(pts[i < seg ? i + 1 : i], pts[i > 0 ? i - 1 : i]);
        vec3 nrm = v3(0, 0, 1), q;
        if (c->surf && c->surf->node_count) retopo_surface_nearest(c->surf, pts[i], FLT_MAX, &q, &nrm, NULL);
        vec3 side = v3_cross(tan, nrm);
        float sl = v3_len(side);
        side = sl > 0.0f ? v3_scale(side, 0.5f * width / sl) : v3(0.5f * width, 0, 0);
        // the ends weld to existing vertices (a strip continued from another)
        float wl = (i == 0 || i == seg) ? weld : 0.0f;
        left[i] = retopo_vert_weld(m, retopo_snap_local(c, v3_add(pts[i], side)), wl);
        right[i] = retopo_vert_weld(m, retopo_snap_local(c, v3_sub(pts[i], side)), wl);
        m->vsel[left[i]] = m->vsel[right[i]] = true;
    }
    uint32_t made = 0;
    for (int i = 0; i < seg; i++) {
        uint32_t q[4] = { left[i], right[i], right[i + 1], left[i + 1] };
        if (retopo_add_face(c, q, 4) != UINT32_MAX) made++;
    }
    free(pts);
    free(left);
    free(right);
    mesh_rebuild(m);
    return made;
}

// ---------------------------------------------------------------------------
// Strokes
// ---------------------------------------------------------------------------

// The selected edges that form one chain (open or closed), in order; returns its vertex count (0: none or several).
static int selected_chain(const Mesh* m, uint32_t** out, bool* closed) {
    *out = NULL;
    *closed = false;
    uint32_t nv = m->vert_count;
    uint32_t* deg = calloc(nv + 1, sizeof *deg);
    uint32_t (*pairs)[2] = NULL;
    uint32_t np = 0, cap = 0;
    if (!deg) return 0;
    for (int pass = 0; pass < 2; pass++) {
        uint32_t ne = pass ? m->loose_count : m->edge_count;
        for (uint32_t e = 0; e < ne; e++) {
            uint32_t a = pass ? m->loose[e][0] : m->edges[e][0], b = pass ? m->loose[e][1] : m->edges[e][1];
            if (!m->vsel[a] || !m->vsel[b]) continue;
            if (np == cap) {
                cap = cap ? cap * 2 : 64;
                void* nb = realloc(pairs, sizeof *pairs * cap);
                if (!nb) {
                    free(pairs);
                    free(deg);
                    return 0;
                }
                pairs = nb;
            }
            pairs[np][0] = a;
            pairs[np++][1] = b;
            deg[a]++;
            deg[b]++;
        }
    }
    // only chains: every vertex of degree 1 or 2 (selected faces would make degree 3+)
    uint32_t start = UINT32_MAX, ends = 0, used = 0;
    for (uint32_t v = 0; v < nv; v++) {
        if (!deg[v]) continue;
        if (deg[v] > 2) {
            free(deg);
            free(pairs);
            return 0;
        }
        used++;
        if (deg[v] == 1) {
            ends++;
            if (start == UINT32_MAX) start = v;
        }
    }
    if (!np || (ends != 0 && ends != 2)) {
        free(deg);
        free(pairs);
        return 0;
    }
    *closed = ends == 0;
    if (start == UINT32_MAX) start = pairs[0][0];
    uint32_t* chain = malloc(sizeof *chain * (used + 1));
    if (!chain) {
        free(deg);
        free(pairs);
        return 0;
    }
    int k = 0;
    uint32_t prev = UINT32_MAX, cur = start;
    while (k < (int)used) {
        chain[k++] = cur;
        uint32_t nxt = UINT32_MAX;
        for (uint32_t i = 0; i < np && nxt == UINT32_MAX; i++) {
            if (pairs[i][0] == cur && pairs[i][1] != prev) nxt = pairs[i][1];
            else if (pairs[i][1] == cur && pairs[i][0] != prev) nxt = pairs[i][0];
        }
        if (nxt == UINT32_MAX || nxt == start) break;
        prev = cur;
        cur = nxt;
    }
    free(deg);
    free(pairs);
    if (k != (int)used) { // several chains
        free(chain);
        return 0;
    }
    *out = chain;
    return k;
}

uint32_t retopo_strokes(RetopoCtx* c, const vec3* stroke, int n, float spacing, float weld) {
    Mesh* m = c->m;
    if (n < 2 || spacing <= 0.0f) return 0;
    uint32_t* chain;
    bool closed;
    int k = selected_chain(m, &chain, &closed);
    uint32_t before = m->vert_count;
    if (k < 2) { // a new chain
        float len = polyline_length(stroke, n, false);
        int cnt = (int)fmaxf(2.0f, roundf(len / spacing) + 1.0f);
        if (cnt > 1024) cnt = 1024;
        vec3* pts = malloc(sizeof *pts * (size_t)cnt);
        if (!pts) return 0;
        resample(stroke, n, false, cnt, pts);
        mesh_select_all(m, false);
        uint32_t prev = UINT32_MAX;
        for (int i = 0; i < cnt; i++) {
            float wl = (i == 0 || i == cnt - 1) ? weld : 0.0f;
            uint32_t v = retopo_vert_weld(m, retopo_snap_local(c, pts[i]), wl);
            m->vsel[v] = true;
            if (prev != UINT32_MAX && prev != v) mesh_add_loose_edge(m, prev, v);
            prev = v;
        }
        free(pts);
        mesh_rebuild(m);
        return m->vert_count - before;
    }
    // a grid from the chain to the stroke: the stroke resampled to the chain's count, matched by direction
    vec3* far = malloc(sizeof *far * (size_t)k);
    vec3* cw = malloc(sizeof *cw * (size_t)k);
    if (!far || !cw) {
        free(far);
        free(cw);
        free(chain);
        return 0;
    }
    for (int i = 0; i < k; i++) cw[i] = mat4_mul_point(c->obj, m->co[chain[i]]);
    resample(stroke, n, closed, k, far);
    if (c->surf && c->surf->node_count)
        for (int i = 0; i < k; i++) retopo_surface_nearest(c->surf, far[i], FLT_MAX, &far[i], NULL, NULL);
    if (!closed) { // reversed when the stroke runs the other way along the chain
        float d0 = v3_len(v3_sub(far[0], cw[0])) + v3_len(v3_sub(far[k - 1], cw[k - 1]));
        float d1 = v3_len(v3_sub(far[0], cw[k - 1])) + v3_len(v3_sub(far[k - 1], cw[0]));
        if (d1 < d0)
            for (int i = 0; i < k / 2; i++) {
                vec3 t = far[i];
                far[i] = far[k - 1 - i];
                far[k - 1 - i] = t;
            }
    } else { // rotate the closed stroke to the best match
        int best_s = 0;
        float bd = FLT_MAX;
        for (int s = 0; s < k; s++) {
            float d = 0.0f;
            for (int i = 0; i < k; i++) d += v3_len(v3_sub(far[(i + s) % k], cw[i]));
            if (d < bd) {
                bd = d;
                best_s = s;
            }
        }
        vec3* tmp = malloc(sizeof *tmp * (size_t)k);
        if (tmp) {
            for (int i = 0; i < k; i++) tmp[i] = far[(i + best_s) % k];
            memcpy(far, tmp, sizeof *tmp * (size_t)k);
            free(tmp);
        }
    }
    float dist = 0.0f;
    for (int i = 0; i < k; i++) dist += v3_len(v3_sub(far[i], cw[i]));
    dist /= (float)k;
    int rows = (int)fmaxf(1.0f, roundf(dist / spacing));
    if (rows > 256) rows = 256;
    uint32_t* prev = malloc(sizeof *prev * (size_t)k);
    uint32_t* cur = malloc(sizeof *cur * (size_t)k);
    if (!prev || !cur) {
        free(prev);
        free(cur);
        free(far);
        free(cw);
        free(chain);
        return 0;
    }
    memcpy(prev, chain, sizeof *prev * (size_t)k);
    mesh_select_all(m, false);
    for (int r = 1; r <= rows; r++) {
        float t = (float)r / (float)rows;
        for (int i = 0; i < k; i++) {
            vec3 p = v3_add(cw[i], v3_scale(v3_sub(far[i], cw[i]), t));
            cur[i] = retopo_vert_weld(m, retopo_snap_local(c, p), r == rows ? weld : 0.0f);
        }
        int segs = closed ? k : k - 1;
        for (int i = 0; i < segs; i++) {
            int j = (i + 1) % k;
            uint32_t q[4] = { prev[i], prev[j], cur[j], cur[i] };
            retopo_add_face(c, q, 4);
        }
        memcpy(prev, cur, sizeof *prev * (size_t)k);
    }
    for (int i = 0; i < k; i++) m->vsel[prev[i]] = true;
    free(prev);
    free(cur);
    free(far);
    free(cw);
    free(chain);
    mesh_rebuild(m);
    return m->vert_count - before;
}

// ---------------------------------------------------------------------------
// Contours
// ---------------------------------------------------------------------------

typedef struct SliceSeg {
    vec3 a, b;
    uint64_t ka, kb; // edge keys of the two ends (the polyline is chained by them)
} SliceSeg;

static uint64_t ekey(uint32_t a, uint32_t b) {
    return a < b ? ((uint64_t)a << 32) | b : ((uint64_t)b << 32) | a;
}

static int cmp_u64(const void* x, const void* y) {
    uint64_t a = *(const uint64_t*)x, b = *(const uint64_t*)y;
    return a < b ? -1 : (a > b);
}

bool retopo_contour_loop(const RetopoSurface* s, vec3 a, vec3 b, vec3 view, int count, vec3* out, bool* closed) {
    if (!s->node_count || count < 3) return false;
    vec3 dir = v3_sub(b, a);
    vec3 nrm = v3_cross(dir, view);
    float nl = v3_len(nrm);
    if (nl < 1e-12f) return false;
    nrm = v3_scale(nrm, 1.0f / nl);
    float off = v3_dot(nrm, a);
    // triangles the plane crosses (the BVH's boxes culled by the plane)
    SliceSeg* segs = NULL;
    uint32_t ns = 0, cap = 0;
    uint32_t stack[128];
    int sp = 0;
    stack[sp++] = 0;
    while (sp) {
        uint32_t nd = stack[--sp];
        const float* lo = s->bmin[nd];
        const float* hi = s->bmax[nd];
        vec3 cc = v3((lo[0] + hi[0]) * 0.5f, (lo[1] + hi[1]) * 0.5f, (lo[2] + hi[2]) * 0.5f);
        vec3 ext = v3((hi[0] - lo[0]) * 0.5f, (hi[1] - lo[1]) * 0.5f, (hi[2] - lo[2]) * 0.5f);
        float r = ext.x * fabsf(nrm.x) + ext.y * fabsf(nrm.y) + ext.z * fabsf(nrm.z);
        if (fabsf(v3_dot(nrm, cc) - off) > r) continue;
        if (!s->count[nd]) {
            if (sp < 126) {
                stack[sp++] = s->child[nd];
                stack[sp++] = s->child[nd] + 1;
            }
            continue;
        }
        for (uint32_t i = s->child[nd]; i < s->child[nd] + s->count[nd]; i++) {
            uint32_t t = s->order[i];
            float d[3];
            for (int k = 0; k < 3; k++) {
                d[k] = v3_dot(nrm, s->p[s->tri[t][k]]) - off;
                if (d[k] == 0.0f) d[k] = 1e-12f; // vertices on the plane count as above (no double crossings)
            }
            vec3 pts[2];
            uint64_t keys[2];
            int np = 0;
            for (int k = 0; k < 3 && np < 2; k++) {
                int k2 = (k + 1) % 3;
                if ((d[k] < 0.0f) == (d[k2] < 0.0f)) continue;
                float tt = d[k] / (d[k] - d[k2]);
                vec3 pa = s->p[s->tri[t][k]], pb = s->p[s->tri[t][k2]];
                pts[np] = v3_add(pa, v3_scale(v3_sub(pb, pa), tt));
                keys[np++] = ekey(s->tri[t][k], s->tri[t][k2]);
            }
            if (np != 2) continue;
            if (ns == cap) {
                cap = cap ? cap * 2 : 1024;
                void* nb = realloc(segs, sizeof *segs * cap);
                if (!nb) {
                    free(segs);
                    return false;
                }
                segs = nb;
            }
            segs[ns++] = (SliceSeg){ pts[0], pts[1], keys[0], keys[1] };
        }
    }
    if (!ns) {
        free(segs);
        return false;
    }
    // chain the segments by their shared edge keys: per key the (up to two) segments
    uint64_t* keys = malloc(sizeof *keys * ns * 2);
    if (!keys) {
        free(segs);
        return false;
    }
    for (uint32_t i = 0; i < ns; i++) {
        keys[i * 2] = segs[i].ka;
        keys[i * 2 + 1] = segs[i].kb;
    }
    qsort(keys, ns * 2, sizeof *keys, cmp_u64);
    uint32_t nk = 0;
    for (uint32_t i = 0; i < ns * 2; i++)
        if (!nk || keys[nk - 1] != keys[i]) keys[nk++] = keys[i];
    int32_t (*by_key)[2] = malloc(sizeof *by_key * nk);
    uint8_t* used = calloc(ns, 1);
    if (!by_key || !used) {
        free(by_key);
        free(used);
        free(keys);
        free(segs);
        return false;
    }
    for (uint32_t i = 0; i < nk; i++) by_key[i][0] = by_key[i][1] = -1;
    for (uint32_t i = 0; i < ns; i++) {
        uint64_t kk[2] = { segs[i].ka, segs[i].kb };
        for (int e = 0; e < 2; e++) {
            uint32_t lo = 0, hi = nk;
            while (lo < hi) {
                uint32_t mid = (lo + hi) / 2;
                if (keys[mid] < kk[e]) lo = mid + 1;
                else hi = mid;
            }
            if (by_key[lo][0] < 0) by_key[lo][0] = (int32_t)i;
            else by_key[lo][1] = (int32_t)i;
        }
    }
    // the stroke's middle: the loop through the segment nearest to it (within the stroke on screen)
    vec3 mid = v3_scale(v3_add(a, b), 0.5f);
    float dl = v3_len(dir);
    vec3 du = v3_scale(dir, 1.0f / (dl > 0.0f ? dl : 1.0f));
    float best = FLT_MAX;
    uint32_t seed = UINT32_MAX;
    for (uint32_t i = 0; i < ns; i++) {
        vec3 p = v3_scale(v3_add(segs[i].a, segs[i].b), 0.5f);
        // the distance to the stroke's line in the plane, across the view (depth along view ignored)
        vec3 dd = v3_sub(p, mid);
        float along = v3_dot(dd, du);
        if (fabsf(along) > dl * 0.5f) continue;
        vec3 perp = v3_sub(dd, v3_scale(du, along));
        float depth = fabsf(v3_dot(perp, view));
        float d = depth; // nearest to the eye side doesn't matter: the loop is the same around the part
        (void)d;
        float lateral = v3_len(v3_sub(perp, v3_scale(view, v3_dot(perp, view))));
        float score = lateral * 1000.0f + depth;
        if (score < best) {
            best = score;
            seed = i;
        }
    }
    if (seed == UINT32_MAX) {
        free(by_key);
        free(used);
        free(keys);
        free(segs);
        return false;
    }
    // walk both ways from the seed
    vec3* poly = malloc(sizeof *poly * (ns + 2));
    if (!poly) {
        free(by_key);
        free(used);
        free(keys);
        free(segs);
        return false;
    }
    uint32_t pc = 0;
    bool is_closed = false;
    // forward from seed.kb
    vec3* fwd = malloc(sizeof *fwd * (ns + 2));
    vec3* bwd = malloc(sizeof *bwd * (ns + 2));
    uint32_t fc = 0, bc = 0;
    if (!fwd || !bwd) {
        free(fwd);
        free(bwd);
        free(poly);
        free(by_key);
        free(used);
        free(keys);
        free(segs);
        return false;
    }
    used[seed] = 1;
    for (int side = 0; side < 2; side++) {
        uint64_t k = side == 0 ? segs[seed].kb : segs[seed].ka;
        vec3* arr = side == 0 ? fwd : bwd;
        uint32_t* cnt = side == 0 ? &fc : &bc;
        while (true) {
            uint32_t lo = 0, hi = nk;
            while (lo < hi) {
                uint32_t md = (lo + hi) / 2;
                if (keys[md] < k) lo = md + 1;
                else hi = md;
            }
            int32_t nxt = -1;
            for (int e = 0; e < 2; e++)
                if (by_key[lo][e] >= 0 && !used[by_key[lo][e]]) nxt = by_key[lo][e];
            if (nxt < 0) {
                if (side == 0 && (by_key[lo][0] == (int32_t)seed || by_key[lo][1] == (int32_t)seed) && fc > 1)
                    is_closed = true;
                break;
            }
            used[nxt] = 1;
            SliceSeg* sg = &segs[nxt];
            if (sg->ka == k) {
                arr[(*cnt)++] = sg->b;
                k = sg->kb;
            } else {
                arr[(*cnt)++] = sg->a;
                k = sg->ka;
            }
            if (side == 0 && k == segs[seed].ka) { // came around
                is_closed = true;
                break;
            }
        }
        if (is_closed) break;
    }
    // polyline: bwd reversed, seed a, seed b, fwd
    for (uint32_t i = bc; i > 0; i--) poly[pc++] = bwd[i - 1];
    poly[pc++] = segs[seed].a;
    poly[pc++] = segs[seed].b;
    for (uint32_t i = 0; i < fc; i++) poly[pc++] = fwd[i];
    if (is_closed && pc > 2) pc--; // the last point repeats the first
    if (closed) *closed = is_closed;
    // start at the point nearest the stroke's start, going in the direction of the stroke on the near side
    if (is_closed) {
        uint32_t s0 = 0;
        float bd2 = FLT_MAX;
        for (uint32_t i = 0; i < pc; i++) {
            vec3 d = v3_sub(poly[i], a);
            float l = v3_dot(d, d) - v3_dot(d, view) * v3_dot(d, view); // ignore depth
            if (l < bd2) {
                bd2 = l;
                s0 = i;
            }
        }
        vec3* rot = malloc(sizeof *rot * pc);
        if (rot) {
            for (uint32_t i = 0; i < pc; i++) rot[i] = poly[(s0 + i) % pc];
            memcpy(poly, rot, sizeof *rot * pc);
            free(rot);
        }
        // the loop goes the stroke's way (toward b from a)
        if (pc > 2 && v3_dot(v3_sub(poly[1], poly[0]), du) < 0.0f)
            for (uint32_t i = 1; i < (pc + 1) / 2; i++) {
                vec3 t = poly[i];
                poly[i] = poly[pc - i];
                poly[pc - i] = t;
            }
    }
    resample(poly, (int)pc, is_closed, count, out);
    free(fwd);
    free(bwd);
    free(poly);
    free(by_key);
    free(used);
    free(keys);
    free(segs);
    return pc >= 3;
}

uint32_t retopo_contour_add(RetopoCtx* c, const vec3* ring, int count, bool closed) {
    Mesh* m = c->m;
    if (count < 3) return 0;
    uint32_t* chain;
    bool chain_closed;
    int k = selected_chain(m, &chain, &chain_closed);
    uint32_t* nv = malloc(sizeof *nv * (size_t)count);
    if (!nv) {
        free(chain);
        return 0;
    }
    vec3* rl = malloc(sizeof *rl * (size_t)count);
    if (!rl) {
        free(nv);
        free(chain);
        return 0;
    }
    for (int i = 0; i < count; i++) rl[i] = mat4_mul_point(c->inv, ring[i]);
    int shift = 0;
    bool reverse = false;
    bool bridge = k == count && chain_closed == closed;
    if (bridge) { // the rotation / direction of the new ring that best matches the selected one
        float bd = FLT_MAX;
        for (int rv = 0; rv < 2; rv++)
            for (int s = 0; s < (closed ? count : 1); s++) {
                float d = 0.0f;
                for (int i = 0; i < count; i++) {
                    int j = rv ? (s - i + count) % count : (s + i) % count;
                    if (!closed) j = rv ? count - 1 - i : i;
                    d += v3_len(v3_sub(rl[j], m->co[chain[i]]));
                }
                if (d < bd) {
                    bd = d;
                    shift = s;
                    reverse = rv;
                }
            }
    }
    mesh_select_all(m, false);
    for (int i = 0; i < count; i++) {
        int j = i;
        if (bridge) {
            j = reverse ? (shift - i + count) % count : (shift + i) % count;
            if (!closed) j = reverse ? count - 1 - i : i;
        }
        vec3 p = rl[j];
        if (c->mirror_x && fabsf(p.x) <= c->mirror_dist) p.x = 0.0f;
        nv[i] = mesh_add_vert(m, p);
    }
    uint32_t made = 0;
    int segs = closed ? count : count - 1;
    if (bridge) {
        for (int i = 0; i < segs; i++) {
            int j = (i + 1) % count;
            uint32_t q[4] = { chain[i], chain[j], nv[j], nv[i] };
            if (retopo_add_face(c, q, 4) != UINT32_MAX) made++;
        }
    } else {
        for (int i = 0; i < segs; i++) mesh_add_loose_edge(m, nv[i], nv[(i + 1) % count]);
    }
    for (int i = 0; i < count; i++) m->vsel[nv[i]] = true;
    free(rl);
    free(nv);
    free(chain);
    mesh_rebuild(m);
    return made;
}

// ---------------------------------------------------------------------------
// Patches
// ---------------------------------------------------------------------------

// The selected boundary loop in order (boundary edges with both ends selected forming one closed chain).
static int selected_boundary_loop(const Mesh* m, uint32_t** out) {
    *out = NULL;
    uint8_t* eb = retopo_boundary_edges(m);
    if (!eb) return 0;
    uint32_t nv = m->vert_count;
    uint32_t* nxt = malloc(sizeof *nxt * (nv + 1));
    uint32_t* deg = calloc(nv + 1, sizeof *deg);
    if (!nxt || !deg) {
        free(eb);
        free(nxt);
        free(deg);
        return 0;
    }
    for (uint32_t v = 0; v < nv; v++) nxt[v] = UINT32_MAX;
    // boundary edges keep the face's direction: follow the reverse of each face's directed boundary edge
    uint32_t* le = mesh_loop_edges(m);
    if (!le) {
        free(eb);
        free(nxt);
        free(deg);
        return 0;
    }
    uint32_t start = UINT32_MAX, count = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s = m->face_start[f], n = m->face_size[f];
        for (uint32_t i = 0; i < n; i++) {
            uint32_t e = le[s + i];
            if (e >= m->edge_count || !eb[e]) continue;
            uint32_t a = m->loops[s + i], b = m->loops[s + (i + 1) % n];
            if (!m->vsel[a] || !m->vsel[b]) continue;
            nxt[b] = a; // the hole goes the other way
            deg[a]++;
            deg[b]++;
            if (start == UINT32_MAX) start = b;
            count++;
        }
    }
    free(le);
    free(eb);
    for (uint32_t v = 0; v < nv; v++)
        if (deg[v] && deg[v] != 2) {
            free(nxt);
            free(deg);
            return 0;
        }
    free(deg);
    if (start == UINT32_MAX || count < 3) {
        free(nxt);
        return 0;
    }
    uint32_t* loop = malloc(sizeof *loop * (count + 1));
    if (!loop) {
        free(nxt);
        return 0;
    }
    int k = 0;
    uint32_t v = start;
    do {
        loop[k++] = v;
        v = nxt[v];
    } while (v != UINT32_MAX && v != start && k < (int)count);
    free(nxt);
    if (v != start || k != (int)count) {
        free(loop);
        return 0;
    }
    *out = loop;
    return k;
}

// Turn angle at each loop vertex (radians, in the plane of the loop's normal): the 4 sharpest are the corners.
static void loop_corners(const vec3* p, int n, int corners[4]) {
    vec3 nrm = v3(0, 0, 0);
    for (int i = 0; i < n; i++) nrm = v3_add(nrm, v3_cross(p[i], p[(i + 1) % n]));
    float* ang = malloc(sizeof *ang * (size_t)n);
    for (int i = 0; i < 4; i++) corners[i] = (i * n) / 4;
    if (!ang) return;
    for (int i = 0; i < n; i++) {
        vec3 a = v3_sub(p[i], p[(i - 1 + n) % n]), b = v3_sub(p[(i + 1) % n], p[i]);
        float la = v3_len(a), lb = v3_len(b);
        float d = la > 0.0f && lb > 0.0f ? clampf(v3_dot(a, b) / (la * lb), -1.0f, 1.0f) : 1.0f;
        float t = acosf(d);
        if (v3_dot(v3_cross(a, b), nrm) < 0.0f) t = -t;
        ang[i] = t;
    }
    bool taken[4096] = { 0 };
    for (int c = 0; c < 4; c++) {
        int best = -1;
        for (int i = 0; i < n && i < 4096; i++) {
            if (taken[i]) continue;
            bool near = false; // corners at least 1 apart
            for (int k = 0; k < c; k++) near |= abs(corners[k] - i) < 1;
            if (near) continue;
            if (best < 0 || ang[i] > ang[best]) best = i;
        }
        if (best < 0) best = (c * n) / 4;
        corners[c] = best;
        if (best < 4096) taken[best] = true;
    }
    // in loop order
    for (int i = 0; i < 4; i++)
        for (int k = i + 1; k < 4; k++)
            if (corners[k] < corners[i]) {
                int t = corners[i];
                corners[i] = corners[k];
                corners[k] = t;
            }
    free(ang);
}

uint32_t retopo_patch(RetopoCtx* c) {
    Mesh* m = c->m;
    uint32_t* loop;
    int n = selected_boundary_loop(m, &loop);
    if (n < 3) return 0;
    uint32_t first_new = m->vert_count;
    uint32_t made = 0;
    vec3* p = malloc(sizeof *p * (size_t)n);
    if (!p) {
        free(loop);
        return 0;
    }
    for (int i = 0; i < n; i++) p[i] = m->co[loop[i]];
    int cs[4];
    bool grid = false;
    int a = 0, b = 0;
    if (n >= 4 && n % 2 == 0) {
        loop_corners(p, n, cs);
        int s0 = cs[1] - cs[0], s1 = cs[2] - cs[1], s2 = cs[3] - cs[2], s3 = n - cs[3] + cs[0];
        if (s0 == s2 && s1 == s3 && s0 > 0 && s1 > 0) {
            grid = true;
            a = s0;
            b = s1;
        }
    }
    mesh_select_all(m, false);
    if (grid) {
        // Coons patch: the grid (a + 1) x (b + 1) from the four sides
        int rot = cs[0];
        uint32_t* G = malloc(sizeof *G * (size_t)((a + 1) * (b + 1)));
        if (!G) {
            free(p);
            free(loop);
            return 0;
        }
#define L(i) loop[((i) + rot) % n]
#define P(i) m->co[L(i)]
        for (int i = 0; i <= a; i++) {
            G[0 * (a + 1) + i] = L(i);              // bottom: 0..a
            G[b * (a + 1) + i] = L(2 * a + b - i);  // top, reversed
        }
        for (int j = 0; j <= b; j++) {
            G[j * (a + 1) + a] = L(a + j);          // right
            G[j * (a + 1) + 0] = L((2 * a + 2 * b - j) % n); // left, reversed
        }
        for (int j = 1; j < b; j++)
            for (int i = 1; i < a; i++) {
                float u = (float)i / (float)a, v = (float)j / (float)b;
                vec3 bot = P(i), top = P(2 * a + b - i), lft = P((2 * a + 2 * b - j) % n), rgt = P(a + j);
                vec3 c00 = P(0), c10 = P(a), c11 = P(a + b), c01 = P(2 * a + b);
                vec3 lu = v3_add(v3_scale(lft, 1.0f - u), v3_scale(rgt, u));
                vec3 lv = v3_add(v3_scale(bot, 1.0f - v), v3_scale(top, v));
                vec3 bl = v3_add(v3_add(v3_scale(c00, (1 - u) * (1 - v)), v3_scale(c10, u * (1 - v))),
                                 v3_add(v3_scale(c01, (1 - u) * v), v3_scale(c11, u * v)));
                vec3 q = v3_sub(v3_add(lu, lv), bl);
                G[j * (a + 1) + i] = mesh_add_vert(m, q);
            }
#undef P
#undef L
        for (int j = 0; j < b; j++)
            for (int i = 0; i < a; i++) {
                uint32_t q[4] = { G[j * (a + 1) + i], G[j * (a + 1) + i + 1], G[(j + 1) * (a + 1) + i + 1],
                                  G[(j + 1) * (a + 1) + i] };
                if (retopo_add_face(c, q, 4) != UINT32_MAX) made++;
            }
        free(G);
    } else {
        // rings inset toward the middle while the loop is large, then a ladder (one triangle if odd)
        vec3 cen = v3(0, 0, 0);
        float perim = 0.0f;
        for (int i = 0; i < n; i++) {
            cen = v3_add(cen, p[i]);
            perim += v3_len(v3_sub(p[(i + 1) % n], p[i]));
        }
        cen = v3_scale(cen, 1.0f / (float)n);
        float edge = perim / (float)n, rad = 0.0f;
        for (int i = 0; i < n; i++) rad += v3_len(v3_sub(p[i], cen));
        rad /= (float)n;
        int rings = (int)fmaxf(0.0f, floorf(rad / edge - 1.0f));
        if (n <= 6) rings = 0;
        if (rings > 32) rings = 32;
        uint32_t* cur = malloc(sizeof *cur * (size_t)n);
        uint32_t* nxt = malloc(sizeof *nxt * (size_t)n);
        if (!cur || !nxt) {
            free(cur);
            free(nxt);
            free(p);
            free(loop);
            return 0;
        }
        memcpy(cur, loop, sizeof *cur * (size_t)n);
        for (int r = 1; r <= rings; r++) {
            float t = (float)r / (float)(rings + 1);
            for (int i = 0; i < n; i++) nxt[i] = mesh_add_vert(m, v3_add(p[i], v3_scale(v3_sub(cen, p[i]), t)));
            for (int i = 0; i < n; i++) {
                int j = (i + 1) % n;
                uint32_t q[4] = { cur[i], cur[j], nxt[j], nxt[i] };
                if (retopo_add_face(c, q, 4) != UINT32_MAX) made++;
            }
            memcpy(cur, nxt, sizeof *cur * (size_t)n);
        }
        // ladder: two chains of n/2 joined by quads (the ends are edges of the loop)
        int h = n / 2;
        for (int i = 0; i + 1 < h; i++) {
            uint32_t q[4] = { cur[i], cur[i + 1], cur[(n - 2 - i + n) % n], cur[(n - 1 - i + n) % n] };
            if (n % 2) { // odd: the last step of the far chain is one longer: a triangle at the end
                q[2] = cur[(n - 2 - i + n) % n];
                q[3] = cur[(n - 1 - i + n) % n];
            }
            if (retopo_add_face(c, q, 4) != UINT32_MAX) made++;
        }
        if (n % 2) {
            uint32_t t[3] = { cur[h - 1], cur[h], cur[h + 1] };
            if (retopo_add_face(c, t, 3) != UINT32_MAX) made++;
        }
        free(cur);
        free(nxt);
    }
    mesh_rebuild(m);
    // the inside on the surface, relaxed with the loop fixed
    if (m->vert_count > first_new) {
        float* w = calloc(m->vert_count, sizeof *w);
        if (w) {
            for (uint32_t v = first_new; v < m->vert_count; v++) w[v] = 1.0f;
            retopo_project_verts(c, NULL, 0);
            retopo_relax(c, w, 8, 0.6f, true);
            free(w);
        }
    }
    for (int i = 0; i < n; i++) m->vsel[loop[i]] = true;
    for (uint32_t v = first_new; v < m->vert_count; v++) m->vsel[v] = true;
    free(p);
    free(loop);
    m->overlay_dirty = true;
    return made;
}

// ---------------------------------------------------------------------------
// Quad Draw / Poly Build
// ---------------------------------------------------------------------------

uint32_t retopo_extend_edge(RetopoCtx* c, uint32_t e, vec3 pa, vec3 pb, float weld) {
    Mesh* m = c->m;
    if (e >= m->edge_count) return UINT32_MAX;
    uint32_t a = m->edges[e][0], b = m->edges[e][1];
    uint32_t na = retopo_vert_weld(m, retopo_snap_local(c, pa), weld);
    uint32_t nb = retopo_vert_weld(m, retopo_snap_local(c, pb), weld);
    if (na == a || na == b || nb == a || nb == b) return UINT32_MAX;
    uint32_t q[4] = { a, b, nb, na };
    uint32_t f = na == nb ? UINT32_MAX : retopo_add_face(c, q, 4);
    if (na == nb) {
        uint32_t t[3] = { a, b, na };
        f = retopo_add_face(c, t, 3);
    }
    mesh_select_all(m, false);
    m->vsel[na] = m->vsel[nb] = true;
    mesh_rebuild(m);
    return f;
}

uint32_t retopo_fill_verts(RetopoCtx* c, const uint32_t* verts, int n) {
    Mesh* m = c->m;
    if (n < 3 || n > 16) return UINT32_MAX;
    // sorted by angle around the center, in the plane of the surface normal there
    vec3 cen = v3(0, 0, 0);
    for (int i = 0; i < n; i++) cen = v3_add(cen, mat4_mul_point(c->obj, m->co[verts[i]]));
    cen = v3_scale(cen, 1.0f / (float)n);
    vec3 nrm = v3(0, 0, 1);
    if (c->surf && c->surf->node_count) retopo_surface_nearest(c->surf, cen, FLT_MAX, NULL, &nrm, NULL);
    vec3 ax = v3_cross(nrm, fabsf(nrm.x) < 0.9f ? v3(1, 0, 0) : v3(0, 1, 0));
    ax = v3_norm(ax);
    vec3 ay = v3_cross(nrm, ax);
    uint32_t vs[16];
    float an[16];
    for (int i = 0; i < n; i++) {
        vec3 d = v3_sub(mat4_mul_point(c->obj, m->co[verts[i]]), cen);
        vs[i] = verts[i];
        an[i] = atan2f(v3_dot(d, ay), v3_dot(d, ax));
    }
    for (int i = 0; i < n; i++)
        for (int k = i + 1; k < n; k++)
            if (an[k] < an[i]) {
                float t = an[i];
                an[i] = an[k];
                an[k] = t;
                uint32_t u = vs[i];
                vs[i] = vs[k];
                vs[k] = u;
            }
    uint32_t f = retopo_add_face(c, vs, n);
    if (f != UINT32_MAX) {
        mesh_select_all(m, false);
        for (int i = 0; i < n; i++) m->vsel[vs[i]] = true;
        mesh_rebuild(m);
    }
    return f;
}

uint32_t retopo_insert_loop(RetopoCtx* c, uint32_t e0, float t) {
    Mesh* m = c->m;
    if (e0 >= m->edge_count) return 0;
    // the quad ring through e0: per ring face, the two ring edges oriented the same way (x -> y)
    uint32_t nf = m->face_count;
    uint8_t* done = calloc(nf + 1, 1);
    uint32_t* le = mesh_loop_edges(m);
    // edge -> faces (at most 2 used here)
    uint32_t (*ef)[2] = malloc(sizeof *ef * (m->edge_count + 1));
    if (!done || !le || !ef) {
        free(done);
        free(le);
        free(ef);
        return 0;
    }
    for (uint32_t e = 0; e < m->edge_count; e++) ef[e][0] = ef[e][1] = UINT32_MAX;
    for (uint32_t f = 0; f < nf; f++)
        for (uint32_t i = 0; i < m->face_size[f]; i++) {
            uint32_t e = le[m->face_start[f] + i];
            if (e >= m->edge_count) continue;
            if (ef[e][0] == UINT32_MAX) ef[e][0] = f;
            else if (ef[e][1] == UINT32_MAX && ef[e][0] != f) ef[e][1] = f;
        }
    // new vertex per cut edge (x, y oriented): key by edge
    uint32_t* cutv = malloc(sizeof *cutv * (m->edge_count + 1));
    uint32_t* cutx = malloc(sizeof *cutx * (m->edge_count + 1)); // the edge's "a side" vertex
    if (!cutv || !cutx) {
        free(done);
        free(le);
        free(ef);
        free(cutv);
        free(cutx);
        return 0;
    }
    for (uint32_t e = 0; e < m->edge_count; e++) cutv[e] = cutx[e] = UINT32_MAX;
    uint32_t cuts = 0;
    uint32_t ecount = m->edge_count;
    uint32_t (*edges)[2] = malloc(sizeof *edges * (ecount + 1));
    if (!edges) {
        free(done);
        free(le);
        free(ef);
        free(cutv);
        free(cutx);
        return 0;
    }
    memcpy(edges, m->edges, sizeof *edges * ecount);
    // walk from e0 both ways
    for (int side = 0; side < 2; side++) {
        uint32_t e = e0, x = edges[e0][0];
        if (cutx[e0] == UINT32_MAX) {
            cutx[e0] = x;
            cutv[e0] = UINT32_MAX - 1; // made below
        }
        while (true) {
            uint32_t f = ef[e][side == 0 ? 0 : 1];
            if (e != e0) f = done[ef[e][0]] ? ef[e][1] : ef[e][0];
            if (f == UINT32_MAX || done[f] || m->face_size[f] != 4) break;
            done[f] = 1;
            uint32_t s = m->face_start[f];
            int k = -1;
            for (int i = 0; i < 4; i++)
                if (le[s + i] == e) k = i;
            if (k < 0) break;
            uint32_t a = m->loops[s + k], b = m->loops[s + (k + 1) % 4];
            uint32_t o = le[s + (k + 2) % 4];
            if (o >= ecount) break;
            // opposite edge (k+2): its vertices c = loops[k+2] (next to b), d = loops[k+3] (next to a)
            uint32_t cc = m->loops[s + (k + 2) % 4], dd = m->loops[s + (k + 3) % 4];
            uint32_t xe = cutx[e];
            uint32_t ox = xe == a ? dd : cc; // the vertex across from x
            (void)b;
            if (cutx[o] != UINT32_MAX) break; // closed ring
            cutx[o] = ox;
            cutv[o] = UINT32_MAX - 1;
            e = o;
        }
    }
    // the new vertices
    for (uint32_t e = 0; e < ecount; e++) {
        if (cutv[e] != UINT32_MAX - 1) continue;
        uint32_t x = cutx[e], y = edges[e][0] == x ? edges[e][1] : edges[e][0];
        vec3 p = v3_add(m->co[x], v3_scale(v3_sub(m->co[y], m->co[x]), t));
        cutv[e] = mesh_add_vert(m, p);
        m->vsel[cutv[e]] = true;
        cuts++;
    }
    // rewrite the faces: ring quads split in two; other faces with a cut edge get the new vertex inserted
    uint32_t total = m->loop_count + cuts * 4 + 16;
    uint32_t* nl = malloc(sizeof *nl * total);
    uint32_t (*fs)[2] = malloc(sizeof *fs * (nf * 2 + 4));
    uint16_t* fm = malloc(sizeof *fm * (nf * 2 + 4));
    uint8_t* ff = malloc(sizeof *ff * (nf * 2 + 4));
    if (!nl || !fs || !fm || !ff) {
        free(nl);
        free(fs);
        free(fm);
        free(ff);
        free(done);
        free(le);
        free(ef);
        free(cutv);
        free(cutx);
        free(edges);
        return 0;
    }
    uint32_t L = 0, F = 0;
    for (uint32_t f = 0; f < nf; f++) {
        uint32_t s = m->face_start[f], n = m->face_size[f];
        if (done[f]) {
            int k = -1, k2 = -1;
            for (int i = 0; i < 4; i++)
                if (le[s + i] < ecount && cutv[le[s + i]] != UINT32_MAX) {
                    if (k < 0) k = i;
                    else k2 = i;
                }
            if (k >= 0 && k2 == (k + 2) % 4) {
                uint32_t v0 = m->loops[s + k], v1 = m->loops[s + (k + 1) % 4], v2 = m->loops[s + (k + 2) % 4],
                         v3_ = m->loops[s + (k + 3) % 4];
                uint32_t ca = cutv[le[s + k]], cb = cutv[le[s + k2]];
                uint32_t q1[4] = { v0, ca, cb, v3_ }, q2[4] = { ca, v1, v2, cb };
                for (int h = 0; h < 2; h++) {
                    fs[F][0] = L;
                    fs[F][1] = 4;
                    fm[F] = m->face_mat[f];
                    ff[F] = m->fflag ? m->fflag[f] : 0;
                    memcpy(nl + L, h ? q2 : q1, sizeof q1);
                    L += 4;
                    F++;
                }
                continue;
            }
        }
        fs[F][0] = L;
        fm[F] = m->face_mat[f];
        ff[F] = m->fflag ? m->fflag[f] : 0;
        uint32_t c0 = L;
        for (uint32_t i = 0; i < n; i++) {
            nl[L++] = m->loops[s + i];
            uint32_t e = le[s + i];
            if (e < ecount && cutv[e] != UINT32_MAX && L < total) nl[L++] = cutv[e];
        }
        fs[F][1] = L - c0;
        F++;
    }
    // rebuild the face arrays (UVs and loop flags reset: the retopo mesh has none yet)
    m->face_count = 0;
    m->loop_count = 0;
    for (uint32_t f = 0; f < F; f++) {
        mesh_add_face(m, nl + fs[f][0], fs[f][1]);
        m->face_mat[m->face_count - 1] = fm[f];
        m->fflag[m->face_count - 1] = ff[f];
    }
    mesh_rebuild(m);
    // the new vertices on the surface
    uint32_t* nvv = malloc(sizeof *nvv * (cuts + 1));
    if (nvv) {
        uint32_t k = 0;
        for (uint32_t e = 0; e < ecount; e++)
            if (cutv[e] != UINT32_MAX) nvv[k++] = cutv[e];
        for (uint32_t v = 0; v < m->vert_count; v++) m->vsel[v] = false;
        for (uint32_t i = 0; i < k; i++) m->vsel[nvv[i]] = true;
        retopo_project_verts(c, nvv, k);
        free(nvv);
    }
    free(nl);
    free(fs);
    free(fm);
    free(ff);
    free(done);
    free(le);
    free(ef);
    free(cutv);
    free(cutx);
    free(edges);
    m->overlay_dirty = true;
    return cuts;
}

// Removes vertex v, which no face or loose edge uses any more: the last vertex takes its index. Everything per vertex
// follows (positions, selection, groups, shape keys, the sculpt data, the attributes), and the old edges are renumbered
// (mesh_rebuild matches their flags by vertex pair). The caller rebuilds.
static void remove_unused_vert(Mesh* m, uint32_t v) {
    uint32_t old = m->vert_count, last = old - 1;
    uint32_t* remap = malloc(sizeof *remap * (old ? old : 1));
    if (remap)
        for (uint32_t i = 0; i < old; i++) remap[i] = i == v ? UINT32_MAX : (i == last ? v : i);
    if (v != last) {
        m->co[v] = m->co[last];
        m->vsel[v] = m->vsel[last];
        for (uint32_t l = 0; l < m->loop_count; l++)
            if (m->loops[l] == last) m->loops[l] = v;
        for (uint32_t e = 0; e < m->loose_count; e++)
            for (int k = 0; k < 2; k++)
                if (m->loose[e][k] == last) m->loose[e][k] = v;
        for (int g = 0; g < m->vgroup_count; g++) m->vgroups[g].w[v] = m->vgroups[g].w[last];
    }
    for (uint32_t e = 0; e < m->edge_count; e++) {
        uint32_t a = m->edges[e][0], b = m->edges[e][1];
        if (a == v || b == v) { // gone: its flags too
            m->edges[e][0] = m->edges[e][1] = UINT32_MAX;
            if (m->eflag) m->eflag[e] = 0;
            if (m->ecrease) m->ecrease[e] = 0.0f;
            if (m->ebweight) m->ebweight[e] = 0.0f;
            continue;
        }
        a = a == last ? v : a;
        b = b == last ? v : b;
        m->edges[e][0] = a < b ? a : b;
        m->edges[e][1] = a < b ? b : a;
    }
    if (m->vgroup_count) mesh_weights_changed(m);
    m->vert_count = old - 1;
    if (remap) {
        if (m->sk) shapekeys_remap(m, remap, old);
        if (m->sd) sculpt_data_remap_verts(m, remap, old, old - 1);
        if (m->attrs) mesh_attrs_remap_verts(m, remap, old, old - 1);
    }
    free(remap);
}

bool retopo_delete_vert(Mesh* m, uint32_t v) {
    if (v >= m->vert_count) return false;
    mesh_select_all(m, false);
    m->vsel[v] = true;
    bool in_face = false;
    for (uint32_t l = 0; l < m->loop_count && !in_face; l++) in_face = m->loops[l] == v;
    bool loose = false;
    for (uint32_t e = 0; e < m->loose_count && !loose; e++) loose = m->loose[e][0] == v || m->loose[e][1] == v;
    if (!in_face && !loose) { // a free dot: drop it (the last vertex takes its index)
        remove_unused_vert(m, v);
        mesh_select_all(m, false);
        mesh_rebuild(m);
        return true;
    }
    return mesh_delete(m, SELECT_VERTEX) > 0;
}

bool retopo_delete_face(Mesh* m, uint32_t f) {
    if (f >= m->face_count) return false;
    mesh_select_all(m, false);
    uint32_t s = m->face_start[f];
    for (uint32_t i = 0; i < m->face_size[f]; i++) m->vsel[m->loops[s + i]] = true;
    return mesh_delete(m, SELECT_FACE) > 0;
}

// ---------------------------------------------------------------------------
// Quality
// ---------------------------------------------------------------------------

typedef struct DistJob {
    const Mesh* m;
    mat4 obj;
    const RetopoSurface* t;
    float* d;
    uint32_t chunk;
} DistJob;

static void dist_job(void* arg, int k) {
    DistJob* j = arg;
    uint32_t v0 = (uint32_t)k * j->chunk, v1 = v0 + j->chunk < j->m->vert_count ? v0 + j->chunk : j->m->vert_count;
    for (uint32_t v = v0; v < v1; v++) {
        vec3 w = mat4_mul_point(j->obj, j->m->co[v]), q;
        j->d[v] = retopo_surface_nearest(j->t, w, FLT_MAX, &q, NULL, NULL) ? v3_len(v3_sub(q, w)) : 0.0f;
    }
}

void retopo_quality(const Mesh* m, mat4 obj, const RetopoSurface* target, RetopoQuality* q) {
    memset(q, 0, sizeof *q);
    q->verts = m->vert_count;
    q->faces = m->face_count;
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t n = m->face_size[f];
        if (n == 4) q->quads++;
        else if (n == 3) q->tris++;
        else q->ngons++;
    }
    q->quad_pct = m->face_count ? 100.0f * (float)q->quads / (float)m->face_count : 0.0f;
    // valences
    uint32_t* val = calloc(m->vert_count + 1, sizeof *val);
    uint8_t* bnd = calloc(m->vert_count + 1, 1);
    uint8_t* eb = retopo_boundary_edges(m);
    uint8_t* used = calloc(m->vert_count + 1, 1);
    if (val && bnd && used && (eb || !m->edge_count)) {
        for (uint32_t e = 0; e < m->edge_count; e++) {
            val[m->edges[e][0]]++;
            val[m->edges[e][1]]++;
            if (eb[e]) bnd[m->edges[e][0]] = bnd[m->edges[e][1]] = 1;
        }
        for (uint32_t l = 0; l < m->loop_count; l++) used[m->loops[l]] = 1;
        uint32_t counted = 0;
        for (uint32_t v = 0; v < m->vert_count; v++) {
            if (!used[v]) continue;
            counted++;
            if (bnd[v]) q->irregular += (val[v] != 3 && val[v] != 2) ? 1 : 0;
            else q->irregular += val[v] != 4 ? 1 : 0;
        }
        q->irregular_pct = counted ? 100.0f * (float)q->irregular / (float)counted : 0.0f;
    }
    free(val);
    free(bnd);
    free(eb);
    free(used);
    // angles of the quads, edge lengths
    double dev = 0.0, el = 0.0, el2 = 0.0;
    uint32_t ncorner = 0;
    float amin = 180.0f;
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s = m->face_start[f], n = m->face_size[f];
        for (uint32_t i = 0; i < n; i++) {
            vec3 p0 = m->co[m->loops[s + (i + n - 1) % n]], p1 = m->co[m->loops[s + i]], p2 = m->co[m->loops[s + (i + 1) % n]];
            vec3 a = v3_sub(p0, p1), b = v3_sub(p2, p1);
            float la = v3_len(a), lb = v3_len(b);
            if (la <= 0.0f || lb <= 0.0f) continue;
            float ang = acosf(clampf(v3_dot(a, b) / (la * lb), -1.0f, 1.0f)) * 57.29578f;
            amin = fminf(amin, ang);
            if (n == 4) {
                dev += fabs(ang - 90.0);
                ncorner++;
            }
        }
    }
    for (uint32_t e = 0; e < m->edge_count; e++) {
        double l = v3_len(v3_sub(m->co[m->edges[e][0]], m->co[m->edges[e][1]]));
        el += l;
        el2 += l * l;
    }
    q->angle_dev = ncorner ? (float)(dev / ncorner) : 0.0f;
    q->angle_min = amin;
    if (m->edge_count) {
        double mean = el / m->edge_count, var = el2 / m->edge_count - mean * mean;
        q->edge_cv = mean > 0.0 ? (float)(sqrt(var > 0.0 ? var : 0.0) / mean) : 0.0f;
    }
    if (target && target->node_count && m->vert_count) {
        float* d = malloc(sizeof *d * m->vert_count);
        if (d) {
            DistJob j = { m, obj, target, d, 1024 };
            tl_parallel_for((int)((m->vert_count + j.chunk - 1) / j.chunk), dist_job, &j);
            double sum = 0.0;
            float mx = 0.0f;
            for (uint32_t v = 0; v < m->vert_count; v++) {
                sum += d[v];
                mx = fmaxf(mx, d[v]);
            }
            float diag = target->diag > 0.0f ? target->diag : 1.0f;
            q->dist_mean = (float)(sum / m->vert_count) / diag;
            q->dist_max = mx / diag;
            free(d);
        }
    }
}

// ---------------------------------------------------------------------------
// Scene settings (retopo_settings.h)
// ---------------------------------------------------------------------------

void scene_retopo_defaults(SceneRetopo* r) {
    memset(r, 0, sizeof *r);
    r->overlay = true;
    r->offset = 0.05f;
    r->alpha = 0.45f;
    r->project = true;
    r->all_visible = true;
    r->auto_faces = 5000;
    r->auto_adaptive = 0.0f;
    r->auto_pure_quads = true;
    r->auto_sharp_angle = 35.0f * TL_PI / 180.0f;
    r->auto_detect_sharp = true;
    r->auto_keep_boundary = true;
    r->auto_curvature = 0.5f;
    r->auto_guide_strength = 0.8f;
    r->auto_smooth = 20;
}

void scene_retopo_free(SceneRetopo* r) {
    free(r->guide_pts);
    free(r->guide_start);
    scene_retopo_defaults(r);
}

void scene_retopo_clear_guides(SceneRetopo* r) {
    free(r->guide_pts);
    free(r->guide_start);
    r->guide_pts = NULL;
    r->guide_start = NULL;
    r->guide_count = r->pts_count = r->pts_cap = r->start_cap = 0;
}

bool scene_retopo_add_guide(SceneRetopo* r, const vec3* p, uint32_t n) {
    if (n < 2) return false;
    if (r->pts_count + n > r->pts_cap) {
        uint32_t cap = r->pts_cap ? r->pts_cap : 256;
        while (cap < r->pts_count + n) cap *= 2;
        vec3* np = realloc(r->guide_pts, sizeof *np * cap);
        if (!np) return false;
        r->guide_pts = np;
        r->pts_cap = cap;
    }
    if (r->guide_count + 2 > r->start_cap) {
        uint32_t cap = r->start_cap ? r->start_cap * 2 : 16;
        uint32_t* ns = realloc(r->guide_start, sizeof *ns * cap);
        if (!ns) return false;
        r->guide_start = ns;
        r->start_cap = cap;
    }
    if (!r->guide_count) r->guide_start[0] = 0;
    memcpy(r->guide_pts + r->pts_count, p, sizeof *p * n);
    r->pts_count += n;
    r->guide_count++;
    r->guide_start[r->guide_count] = r->pts_count;
    return true;
}

void scene_retopo_remove_last_guide(SceneRetopo* r) {
    if (!r->guide_count) return;
    r->guide_count--;
    r->pts_count = r->guide_start[r->guide_count];
}

uint32_t retopo_merge_verts(Mesh* m, uint32_t from, uint32_t to) {
    if (from == to || from >= m->vert_count || to >= m->vert_count) return to;
    // faces: from -> to, repeated corners dropped, faces under 3 corners dropped
    uint32_t nf = m->face_count;
    uint32_t* nl = malloc(sizeof *nl * (m->loop_count + 1));
    uint32_t (*fs)[2] = malloc(sizeof *fs * (nf + 1));
    uint16_t* fm = malloc(sizeof *fm * (nf + 1));
    uint8_t* ff = malloc(nf + 1);
    if (!nl || !fs || !fm || !ff) {
        free(nl);
        free(fs);
        free(fm);
        free(ff);
        return to;
    }
    uint32_t L = 0, F = 0;
    for (uint32_t f = 0; f < nf; f++) {
        uint32_t s = m->face_start[f], n = m->face_size[f], c0 = L;
        for (uint32_t i = 0; i < n; i++) {
            uint32_t v = m->loops[s + i] == from ? to : m->loops[s + i];
            if (L > c0 && nl[L - 1] == v) continue;
            nl[L++] = v;
        }
        if (L - c0 > 1 && nl[L - 1] == nl[c0]) L--;
        bool rep = false;
        for (uint32_t i = c0; i < L && !rep; i++)
            for (uint32_t k = i + 1; k < L; k++) rep |= nl[i] == nl[k];
        if (L - c0 < 3 || rep) {
            L = c0;
            continue;
        }
        fs[F][0] = c0;
        fs[F][1] = L - c0;
        fm[F] = m->face_mat[f];
        ff[F] = m->fflag ? m->fflag[f] : 0;
        F++;
    }
    m->face_count = 0;
    m->loop_count = 0;
    for (uint32_t f = 0; f < F; f++) {
        mesh_add_face(m, nl + fs[f][0], fs[f][1]);
        m->face_mat[m->face_count - 1] = fm[f];
        m->fflag[m->face_count - 1] = ff[f];
    }
    free(nl);
    free(fs);
    free(fm);
    free(ff);
    uint32_t w = 0;
    for (uint32_t e = 0; e < m->loose_count; e++) {
        uint32_t a = m->loose[e][0] == from ? to : m->loose[e][0], b = m->loose[e][1] == from ? to : m->loose[e][1];
        if (a == b) continue;
        bool dup = false;
        for (uint32_t k = 0; k < w && !dup; k++) dup = (m->loose[k][0] == a && m->loose[k][1] == b) || (m->loose[k][0] == b && m->loose[k][1] == a);
        if (dup) continue;
        m->loose[w][0] = a;
        m->loose[w++][1] = b;
    }
    m->loose_count = w;
    // the freed slot takes the last vertex
    uint32_t last = m->vert_count - 1;
    remove_unused_vert(m, from); // no face or loose edge uses it now
    if (to == last) to = from;
    mesh_rebuild(m);
    return to;
}

bool retopo_surface_build_many(RetopoSurface* s, const Mesh* const* ms, const mat4* world, int n) {
    if (n == 1) return retopo_surface_build(s, ms[0], world[0]);
    retopo_surface_free(s);
    uint32_t nv = 0, nt = 0;
    for (int k = 0; k < n; k++) {
        nv += ms[k]->vert_count;
        for (uint32_t f = 0; f < ms[k]->face_count; f++) nt += ms[k]->face_size[f] >= 3 ? ms[k]->face_size[f] - 2 : 0;
    }
    s->p = malloc(sizeof *s->p * (nv + 1));
    s->tri = malloc(sizeof *s->tri * (nt + 1));
    s->tri_face = malloc(sizeof *s->tri_face * (nt + 1));
    if (!s->p || !s->tri || !s->tri_face) {
        retopo_surface_free(s);
        return false;
    }
    uint32_t vb = 0, t = 0;
    for (int k = 0; k < n; k++) {
        const Mesh* m = ms[k];
        for (uint32_t v = 0; v < m->vert_count; v++) s->p[vb + v] = mat4_mul_point(world[k], m->co[v]);
        bool by_loops = m->rvert_count == m->loop_count && m->rindices && m->tri_face;
        uint32_t mt = 0;
        for (uint32_t f = 0; f < m->face_count; f++) mt += m->face_size[f] >= 3 ? m->face_size[f] - 2 : 0;
        if (by_loops && m->tri_count == mt) {
            for (uint32_t i = 0; i < mt; i++, t++) {
                for (int c = 0; c < 3; c++) s->tri[t][c] = vb + m->loops[m->rindices[i * 3 + c]];
                s->tri_face[t] = m->tri_face[i];
            }
        } else {
            for (uint32_t f = 0; f < m->face_count; f++) {
                uint32_t st = m->face_start[f], fk = m->face_size[f];
                for (uint32_t i = 1; i + 1 < fk; i++, t++) {
                    s->tri[t][0] = vb + m->loops[st];
                    s->tri[t][1] = vb + m->loops[st + i];
                    s->tri[t][2] = vb + m->loops[st + i + 1];
                    s->tri_face[t] = f;
                }
            }
        }
        vb += m->vert_count;
    }
    s->vert_count = nv;
    s->tri_count = t;
    if (!build_bvh(s)) {
        retopo_surface_free(s);
        return false;
    }
    uint64_t key = 1469598103934665603ull;
    for (int k = 0; k < n; k++) key = (key ^ retopo_surface_key(ms[k], world[k])) * 1099511628211ull;
    s->key = key;
    return true;
}

void scene_retopo_object_renamed(SceneRetopo* r, const char* old_name, const char* new_name) {
    if (!old_name || !new_name) return;
    if (r->target[0] && strcmp(r->target, old_name) == 0) snprintf(r->target, sizeof r->target, "%s", new_name);
    if (r->mesh[0] && strcmp(r->mesh, old_name) == 0) snprintf(r->mesh, sizeof r->mesh, "%s", new_name);
}

// Automatic retopology (autoretopo.h): the input, the hierarchy and the two fields. The mesh side (extraction,
// cleanup, relaxation) is autoretopo_mesh.c.
#include "autoretopo_internal.h"

#include <float.h>
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"
#include "tasks.h"

void autoretopo_params_default(AutoRetopoParams* p) {
    memset(p, 0, sizeof *p);
    p->target_faces = 5000;
    p->adaptive = 0.0f;
    p->pure_quads = true;
    p->sharp_angle = TL_DEG2RAD(35.0f);
    p->detect_sharp = true;
    p->keep_boundary = true;
    p->use_sharp_edges = true;
    p->use_seams = false;
    p->use_materials = false;
    p->use_regions = true;
    p->curvature_align = 0.5f;
    p->guide_strength = 0.8f;
    p->smooth_iterations = 20;
    p->exact_count = true;
    p->seed = 1;
}

// ---------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------



bool ar_progress(ArContext* c, float f) {
    if (c->task) {
        task_set_progress(c->task, c->prog_lo + (c->prog_hi - c->prog_lo) * clampf(f, 0.0f, 1.0f));
        if (task_cancel_requested(c->task)) c->cancelled = true;
    }
    return !c->cancelled;
}

static float envf(const char* name, float def) { // tuning knobs for experiments
    const char* s = getenv(name);
    return s ? (float)atof(s) : def;
}

static void stage(ArContext* c, float lo, float hi, const char* detail) {
    c->prog_lo = lo;
    c->prog_hi = hi;
    if (c->task) {
        task_set_detail(c->task, detail);
        task_set_progress(c->task, lo);
    }
}

// LSD radix sort of 64-bit keys with a 32-bit payload (vals may be NULL), 16 bits per pass, passes skipped when the
// digit is the same everywhere.
static bool sort_kv(uint64_t* keys, uint32_t* vals, uint32_t n) {
    if (n < 2) return true;
    uint64_t* k2 = malloc(sizeof *k2 * n);
    uint32_t* v2 = vals ? malloc(sizeof *v2 * n) : NULL;
    uint32_t* cnt = malloc(sizeof *cnt * 65537);
    if (!k2 || (vals && !v2) || !cnt) {
        free(k2);
        free(v2);
        free(cnt);
        return false;
    }
    uint64_t* ka = keys;
    uint32_t* va = vals;
    uint64_t* kb = k2;
    uint32_t* vb = v2;
    for (int pass = 0; pass < 4; pass++) {
        int sh = pass * 16;
        memset(cnt, 0, sizeof *cnt * 65537);
        for (uint32_t i = 0; i < n; i++) cnt[((ka[i] >> sh) & 0xffff) + 1]++;
        bool trivial = false;
        for (int d = 1; d <= 65536; d++)
            if (cnt[d] == n) trivial = true;
        if (trivial) continue;
        for (int d = 0; d < 65536; d++) cnt[d + 1] += cnt[d];
        for (uint32_t i = 0; i < n; i++) {
            uint32_t d = (uint32_t)((ka[i] >> sh) & 0xffff), at = cnt[d]++;
            kb[at] = ka[i];
            if (va) vb[at] = va[i];
        }
        uint64_t* tk = ka;
        ka = kb;
        kb = tk;
        uint32_t* tv = va;
        va = vb;
        vb = tv;
    }
    if (ka != keys) {
        memcpy(keys, ka, sizeof *keys * n);
        if (vals) memcpy(vals, va, sizeof *vals * n);
    }
    free(k2);
    free(v2);
    free(cnt);
    return true;
}

void ar_sort_u64(uint64_t* keys, uint32_t n) { sort_kv(keys, NULL, n); }

static uint64_t ekey(uint32_t a, uint32_t b) {
    return a < b ? ((uint64_t)a << 32) | b : ((uint64_t)b << 32) | a;
}

static uint32_t hash_u64(uint64_t k) {
    k ^= k >> 33;
    k *= 0xff51afd7ed558ccdull;
    k ^= k >> 33;
    k *= 0xc4ceb9fe1a85ec53ull;
    k ^= k >> 33;
    return (uint32_t)k;
}

// Open addressing map uint64 -> uint32 (UINT32_MAX: absent).
typedef struct U64Map {
    uint64_t* k;
    uint32_t* v;
    uint32_t cap, count; // cap a power of 2
} U64Map;

static bool map_init(U64Map* m, uint32_t expect) {
    uint32_t cap = 64;
    while (cap < expect * 2 + 16) cap <<= 1;
    m->k = malloc(sizeof *m->k * cap);
    m->v = malloc(sizeof *m->v * cap);
    m->cap = cap;
    m->count = 0;
    if (!m->k || !m->v) return false;
    memset(m->k, 0xff, sizeof *m->k * cap);
    return true;
}

static void map_free(U64Map* m) {
    free(m->k);
    free(m->v);
    memset(m, 0, sizeof *m);
}

static bool map_grow(U64Map* m) {
    U64Map n;
    if (!map_init(&n, m->cap)) return false;
    for (uint32_t i = 0; i < m->cap; i++) {
        if (m->k[i] == UINT64_MAX) continue;
        uint32_t h = hash_u64(m->k[i]) & (n.cap - 1);
        while (n.k[h] != UINT64_MAX) h = (h + 1) & (n.cap - 1);
        n.k[h] = m->k[i];
        n.v[h] = m->v[i];
        n.count++;
    }
    map_free(m);
    *m = n;
    return true;
}

static uint32_t map_get(const U64Map* m, uint64_t key) {
    if (!m->cap) return UINT32_MAX;
    uint32_t h = hash_u64(key) & (m->cap - 1);
    while (m->k[h] != UINT64_MAX) {
        if (m->k[h] == key) return m->v[h];
        h = (h + 1) & (m->cap - 1);
    }
    return UINT32_MAX;
}

static bool map_put(U64Map* m, uint64_t key, uint32_t val) {
    if ((m->count + 1) * 2 > m->cap && !map_grow(m)) return false;
    uint32_t h = hash_u64(key) & (m->cap - 1);
    while (m->k[h] != UINT64_MAX) {
        if (m->k[h] == key) {
            m->v[h] = val;
            return true;
        }
        h = (h + 1) & (m->cap - 1);
    }
    m->k[h] = key;
    m->v[h] = val;
    m->count++;
    return true;
}

static vec3 tangent_proj(vec3 v, vec3 n) { return v3_sub(v, v3_scale(n, v3_dot(n, v))); }

static vec3 safe_norm(vec3 v, vec3 fallback) {
    float l = v3_len(v);
    return l > 1e-20f ? v3_scale(v, 1.0f / l) : fallback;
}

// Any unit tangent at normal n.
static vec3 any_tangent(vec3 n) {
    vec3 a = fabsf(n.x) < 0.9f ? v3(1, 0, 0) : v3(0, 1, 0);
    return safe_norm(tangent_proj(a, n), v3(1, 0, 0));
}

// ---------------------------------------------------------------------------
// Field primitives (Instant Meshes)
// ---------------------------------------------------------------------------

vec3 ar_rotate90(vec3 q, vec3 n, int k) {
    k &= 3;
    vec3 t = v3_cross(n, q);
    switch (k) {
    case 0: return q;
    case 1: return t;
    case 2: return v3_scale(q, -1.0f);
    default: return v3_scale(t, -1.0f);
    }
}

// The best matching representatives of two 4-RoSy directions: a ~ b.
static void compat_orient(vec3 q0, vec3 n0, vec3 q1, vec3 n1, vec3* a, vec3* b) {
    vec3 A[2] = { q0, v3_cross(n0, q0) }, B[2] = { q1, v3_cross(n1, q1) };
    float best = -1.0f;
    int bi = 0, bj = 0;
    for (int i = 0; i < 2; i++)
        for (int j = 0; j < 2; j++) {
            float s = fabsf(v3_dot(A[i], B[j]));
            if (s > best) {
                best = s;
                bi = i;
                bj = j;
            }
        }
    float dp = v3_dot(A[bi], B[bj]);
    *a = A[bi];
    *b = dp < 0.0f ? v3_scale(B[bj], -1.0f) : B[bj];
}

void ar_compat_orient_index(vec3 q0, vec3 n0, vec3 q1, vec3 n1, int* r0, int* r1) {
    vec3 A[2] = { q0, v3_cross(n0, q0) }, B[2] = { q1, v3_cross(n1, q1) };
    float best = -1.0f;
    int bi = 0, bj = 0;
    for (int i = 0; i < 2; i++)
        for (int j = 0; j < 2; j++) {
            float s = fabsf(v3_dot(A[i], B[j]));
            if (s > best) {
                best = s;
                bi = i;
                bj = j;
            }
        }
    *r0 = bi;
    *r1 = bj + (v3_dot(A[bi], B[bj]) < 0.0f ? 2 : 0);
}

// The point nearest both tangent planes (Instant Meshes' middle_point).
static vec3 middle_point(vec3 p0, vec3 n0, vec3 p1, vec3 n1) {
    float n0p1 = v3_dot(n0, p1), n0p0 = v3_dot(n0, p0), n1p0 = v3_dot(n1, p0), n1p1 = v3_dot(n1, p1);
    float n0n1 = v3_dot(n0, n1), denom = 1.0f / (1.0f - n0n1 * n0n1 + 1e-4f);
    float l0 = 2.0f * (n0p1 - n0p0 - n0n1 * (n1p0 - n1p1)) * denom;
    float l1 = 2.0f * (n1p0 - n1p1 - n0n1 * (n0p1 - n0p0)) * denom;
    return v3_sub(v3_scale(v3_add(p0, p1), 0.5f), v3_scale(v3_add(v3_scale(n0, l0), v3_scale(n1, l1)), 0.25f));
}

static vec3 position_floor(vec3 o, vec3 q, vec3 t, vec3 p, float s, float inv, int* iu, int* iv) {
    vec3 d = v3_sub(p, o);
    float u = floorf(v3_dot(q, d) * inv), v = floorf(v3_dot(t, d) * inv);
    if (iu) *iu = (int)u;
    if (iv) *iv = (int)v;
    return v3_add(o, v3_add(v3_scale(q, u * s), v3_scale(t, v * s)));
}

static vec3 position_round(vec3 o, vec3 q, vec3 t, vec3 p, float s, float inv) {
    vec3 d = v3_sub(p, o);
    float u = roundf(v3_dot(q, d) * inv), v = roundf(v3_dot(t, d) * inv);
    return v3_add(o, v3_add(v3_scale(q, u * s), v3_scale(t, v * s)));
}

static void compat_position(vec3 p0, vec3 n0, vec3 q0, vec3 o0, vec3 p1, vec3 n1, vec3 q1, vec3 o1, float s, vec3* a,
                            vec3* b) {
    float inv = 1.0f / s;
    vec3 t0 = v3_cross(n0, q0), t1 = v3_cross(n1, q1);
    vec3 mid = middle_point(p0, n0, p1, n1);
    vec3 f0 = position_floor(o0, q0, t0, mid, s, inv, NULL, NULL);
    vec3 f1 = position_floor(o1, q1, t1, mid, s, inv, NULL, NULL);
    float best = FLT_MAX;
    vec3 ba = f0, bb = f1;
    for (int i = 0; i < 4; i++) {
        vec3 x = v3_add(f0, v3_scale(v3_add(v3_scale(q0, (float)(i & 1)), v3_scale(t0, (float)((i & 2) >> 1))), s));
        for (int j = 0; j < 4; j++) {
            vec3 y = v3_add(f1, v3_scale(v3_add(v3_scale(q1, (float)(j & 1)), v3_scale(t1, (float)((j & 2) >> 1))), s));
            vec3 d = v3_sub(x, y);
            float cost = v3_dot(d, d);
            if (cost < best) {
                best = cost;
                ba = x;
                bb = y;
            }
        }
    }
    *a = ba;
    *b = bb;
}

bool ar_compat_position_index(vec3 p0, vec3 n0, vec3 q0, vec3 o0, vec3 p1, vec3 n1, vec3 q1, vec3 o1, float s, int s0[2],
                              int s1[2], float* error) {
    float inv = 1.0f / s;
    vec3 t0 = v3_cross(n0, q0), t1 = v3_cross(n1, q1);
    vec3 mid = middle_point(p0, n0, p1, n1);
    int u0, v0, u1, v1;
    vec3 f0 = position_floor(o0, q0, t0, mid, s, inv, &u0, &v0);
    vec3 f1 = position_floor(o1, q1, t1, mid, s, inv, &u1, &v1);
    float best = FLT_MAX;
    int bi = 0, bj = 0;
    for (int i = 0; i < 4; i++) {
        vec3 x = v3_add(f0, v3_scale(v3_add(v3_scale(q0, (float)(i & 1)), v3_scale(t0, (float)((i & 2) >> 1))), s));
        for (int j = 0; j < 4; j++) {
            vec3 y = v3_add(f1, v3_scale(v3_add(v3_scale(q1, (float)(j & 1)), v3_scale(t1, (float)((j & 2) >> 1))), s));
            vec3 d = v3_sub(x, y);
            float cost = v3_dot(d, d);
            if (cost < best) {
                best = cost;
                bi = i;
                bj = j;
            }
        }
    }
    s0[0] = u0 + (bi & 1);
    s0[1] = v0 + ((bi & 2) >> 1);
    s1[0] = u1 + (bj & 1);
    s1[1] = v1 + ((bj & 2) >> 1);
    if (error) *error = sqrtf(best);
    return true;
}

float ar_lattice_spacing(const ArContext* c, int level, uint32_t i) { return c->lv[level].scale[i]; }

// ---------------------------------------------------------------------------
// Input: weld, symmetry cut, refinement, edges and features
// ---------------------------------------------------------------------------

static bool push_vert(ArContext* c, vec3 p, uint8_t plane) {
    if (c->nv == c->nv_cap) {
        uint32_t cap = c->nv_cap ? c->nv_cap * 2 : 1024;
        void* a = realloc(c->p, sizeof *c->p * cap);
        if (!a) return false;
        c->p = a;
        void* b = realloc(c->vplane, cap);
        if (!b) return false;
        c->vplane = b;
        c->nv_cap = cap;
    }
    c->p[c->nv] = p;
    c->vplane[c->nv] = plane;
    c->nv++;
    return true;
}

static bool push_tri(ArContext* c, uint32_t a, uint32_t b, uint32_t d, int32_t region) {
    if (a == b || b == d || a == d) return true;
    if (c->nt == c->nt_cap) {
        uint32_t cap = c->nt_cap ? c->nt_cap * 2 : 1024;
        void* x = realloc(c->tri, sizeof *c->tri * cap);
        if (!x) return false;
        c->tri = x;
        void* y = realloc(c->tri_region, sizeof *c->tri_region * cap);
        if (!y) return false;
        c->tri_region = y;
        c->nt_cap = cap;
    }
    c->tri[c->nt][0] = a;
    c->tri[c->nt][1] = b;
    c->tri[c->nt][2] = d;
    c->tri_region[c->nt] = region;
    c->nt++;
    return true;
}

// The input's vertices welded by exact position, its faces as triangles; the marked edges (sharp / seams) as welded
// pairs in `marked`.
static bool gather_input(ArContext* c, const Mesh* in, U64Map* marked, double* area_total) {
    const AutoRetopoParams* p = c->prm;
    U64Map pos;
    uint32_t* remap = malloc(sizeof *remap * (in->vert_count + 1));
    if (!remap || !map_init(&pos, in->vert_count)) {
        free(remap);
        return false;
    }
    for (uint32_t v = 0; v < in->vert_count; v++) {
        vec3 q = in->co[v];
        if (q.x == 0.0f) q.x = 0.0f; // -0 = +0
        if (q.y == 0.0f) q.y = 0.0f;
        if (q.z == 0.0f) q.z = 0.0f;
        uint32_t bx, by, bz;
        memcpy(&bx, &q.x, 4);
        memcpy(&by, &q.y, 4);
        memcpy(&bz, &q.z, 4);
        uint64_t key = ((uint64_t)bx * 0x9E3779B97F4A7C15ull) ^ ((uint64_t)by << 21) ^ ((uint64_t)bz * 0xC2B2AE3D27D4EB4Full);
        if (key == UINT64_MAX) key--;
        uint32_t got = map_get(&pos, key);
        if (got != UINT32_MAX && memcmp(&c->p[got], &q, sizeof q) == 0) {
            remap[v] = got;
            continue;
        }
        if (got != UINT32_MAX) key ^= (uint64_t)v << 1; // a rare hash clash: keep it apart
        if (!push_vert(c, q, 0) || !map_put(&pos, key, c->nv - 1)) {
            map_free(&pos);
            free(remap);
            return false;
        }
        remap[v] = c->nv - 1;
    }
    map_free(&pos);
    // marked edges
    if (in->eflag && (p->use_sharp_edges || p->use_seams)) {
        uint8_t want = (p->use_sharp_edges ? MESH_EDGE_SHARP : 0) | (p->use_seams ? MESH_EDGE_SEAM : 0);
        for (uint32_t e = 0; e < in->edge_count; e++)
            if (in->eflag[e] & want) map_put(marked, ekey(remap[in->edges[e][0]], remap[in->edges[e][1]]), 1);
    }
    uint32_t tbuf[3 * 64];
    double area = 0.0;
    for (uint32_t f = 0; f < in->face_count; f++) {
        uint32_t s = in->face_start[f], n = in->face_size[f];
        if (n < 3) continue;
        int32_t region = 0;
        if (p->use_regions && p->face_region) region = p->face_region[f] * 1031;
        if (p->use_materials && in->face_mat) region += in->face_mat[f] + 1;
        uint32_t* out = n <= 64 ? tbuf : malloc(sizeof *out * 3 * (n - 2));
        if (!out) {
            free(remap);
            return false;
        }
        mesh_face_triangles(in, f, s, out);
        for (uint32_t t = 0; t < n - 2; t++) {
            uint32_t a = remap[in->loops[out[3 * t]]], b = remap[in->loops[out[3 * t + 1]]], d = remap[in->loops[out[3 * t + 2]]];
            vec3 nn = v3_cross(v3_sub(c->p[b], c->p[a]), v3_sub(c->p[d], c->p[a]));
            float ar = 0.5f * v3_len(nn);
            if (!(ar > 0.0f)) continue;
            area += ar;
            if (!push_tri(c, a, b, d, region)) {
                if (out != tbuf) free(out);
                free(remap);
                return false;
            }
        }
        if (out != tbuf) free(out);
    }
    free(remap);
    *area_total = area;
    return c->nt > 0;
}

// Cuts the triangles at coordinate `axis` = 0, keeping the positive side; the cut vertices lie exactly on the plane.
static bool clip_axis(ArContext* c, int axis, float eps, U64Map* marked) {
    uint8_t bit = (uint8_t)(1 << axis);
    for (uint32_t v = 0; v < c->nv; v++) {
        float x = v3_get(c->p[v], axis);
        if (fabsf(x) <= eps) {
            v3_set(&c->p[v], axis, 0.0f);
            c->vplane[v] |= bit;
        }
    }
    U64Map mids;
    if (!map_init(&mids, 1024)) return false;
    uint32_t (*old)[3] = c->tri;
    int32_t* oreg = c->tri_region;
    uint32_t ont = c->nt;
    c->tri = NULL;
    c->tri_region = NULL;
    c->nt = c->nt_cap = 0;
    bool ok = true;
    for (uint32_t t = 0; t < ont && ok; t++) {
        uint32_t v[3] = { old[t][0], old[t][1], old[t][2] };
        float d[3];
        int pos = 0, neg = 0;
        for (int k = 0; k < 3; k++) {
            d[k] = v3_get(c->p[v[k]], axis);
            pos += d[k] > 0.0f;
            neg += d[k] < 0.0f;
        }
        if (!neg) {
            ok = push_tri(c, v[0], v[1], v[2], oreg[t]);
            continue;
        }
        if (!pos) continue;
        // Sutherland-Hodgman on the triangle: the polygon on the positive side (3 or 4 vertices)
        uint32_t poly[4];
        int np = 0;
        for (int k = 0; k < 3 && ok; k++) {
            int k2 = (k + 1) % 3;
            if (d[k] >= 0.0f) poly[np++] = v[k];
            if ((d[k] > 0.0f && d[k2] < 0.0f) || (d[k] < 0.0f && d[k2] > 0.0f)) {
                uint64_t key = ekey(v[k], v[k2]);
                uint32_t mv = map_get(&mids, key);
                if (mv == UINT32_MAX) {
                    float tt = d[k] / (d[k] - d[k2]);
                    vec3 q = v3_add(c->p[v[k]], v3_scale(v3_sub(c->p[v[k2]], c->p[v[k]]), tt));
                    v3_set(&q, axis, 0.0f);
                    ok = push_vert(c, q, bit) && map_put(&mids, key, c->nv - 1);
                    mv = c->nv - 1;
                    if (ok && map_get(marked, key) != UINT32_MAX) { // a marked edge cut in two stays marked
                        map_put(marked, ekey(v[k], mv), 1);
                        map_put(marked, ekey(mv, v[k2]), 1);
                    }
                }
                if (np < 4) poly[np++] = mv;
            }
        }
        if (np >= 3) ok = ok && push_tri(c, poly[0], poly[1], poly[2], oreg[t]);
        if (np == 4) ok = ok && push_tri(c, poly[0], poly[2], poly[3], oreg[t]);
    }
    free(old);
    free(oreg);
    map_free(&mids);
    return ok && c->nt > 0;
}

// Splits every edge longer than max_len (in passes, red-green: 1, 2 or 3 split edges per triangle) until none is.
static bool refine(ArContext* c, float max_len, U64Map* marked) {
    float l2 = max_len * max_len;
    for (int pass = 0; pass < 24; pass++) {
        if (!ar_progress(c, (float)pass / 24.0f)) return false;
        U64Map mids;
        if (!map_init(&mids, c->nt)) return false;
        uint32_t split = 0;
        for (uint32_t t = 0; t < c->nt; t++)
            for (int k = 0; k < 3; k++) {
                uint32_t a = c->tri[t][k], b = c->tri[t][(k + 1) % 3];
                vec3 d = v3_sub(c->p[b], c->p[a]);
                if (v3_dot(d, d) <= l2) continue;
                uint64_t key = ekey(a, b);
                if (map_get(&mids, key) != UINT32_MAX) continue;
                if (!push_vert(c, v3_scale(v3_add(c->p[a], c->p[b]), 0.5f), (uint8_t)(c->vplane[a] & c->vplane[b])) ||
                    !map_put(&mids, key, c->nv - 1)) {
                    map_free(&mids);
                    return false;
                }
                if (map_get(marked, key) != UINT32_MAX) {
                    map_put(marked, ekey(a, c->nv - 1), 1);
                    map_put(marked, ekey(c->nv - 1, b), 1);
                }
                split++;
            }
        if (!split) {
            map_free(&mids);
            return true;
        }
        if ((uint64_t)c->nt * 4 > 60000000ull) { // a guard against runaway refinement
            map_free(&mids);
            return true;
        }
        uint32_t (*old)[3] = c->tri;
        int32_t* oreg = c->tri_region;
        uint32_t ont = c->nt;
        c->tri = NULL;
        c->tri_region = NULL;
        c->nt = c->nt_cap = 0;
        bool ok = true;
        for (uint32_t t = 0; t < ont && ok; t++) {
            uint32_t v[3] = { old[t][0], old[t][1], old[t][2] }, m[3];
            int ns = 0;
            for (int k = 0; k < 3; k++) {
                m[k] = map_get(&mids, ekey(v[k], v[(k + 1) % 3]));
                ns += m[k] != UINT32_MAX;
            }
            int32_t r = oreg[t];
            if (ns == 0) {
                ok = push_tri(c, v[0], v[1], v[2], r);
            } else if (ns == 3) {
                ok = push_tri(c, v[0], m[0], m[2], r) && push_tri(c, m[0], v[1], m[1], r) &&
                     push_tri(c, m[2], m[1], v[2], r) && push_tri(c, m[0], m[1], m[2], r);
            } else if (ns == 1) {
                int k = m[0] != UINT32_MAX ? 0 : (m[1] != UINT32_MAX ? 1 : 2);
                uint32_t a = v[k], b = v[(k + 1) % 3], d = v[(k + 2) % 3], mm = m[k];
                ok = push_tri(c, a, mm, d, r) && push_tri(c, mm, b, d, r);
            } else { // two: the corner between the split edges is cut off, the rest is a quad split by its short diagonal
                int k = m[0] == UINT32_MAX ? 1 : (m[1] == UINT32_MAX ? 2 : 0); // edges k and k+1 are split
                uint32_t a = v[k], b = v[(k + 1) % 3], d = v[(k + 2) % 3];
                uint32_t m0 = m[k], m1 = m[(k + 1) % 3];
                ok = push_tri(c, m0, b, m1, r);
                float da = v3_len(v3_sub(c->p[m1], c->p[a])), dd = v3_len(v3_sub(c->p[m0], c->p[d]));
                if (da < dd) ok = ok && push_tri(c, a, m0, m1, r) && push_tri(c, a, m1, d, r);
                else ok = ok && push_tri(c, a, m0, d, r) && push_tri(c, m0, m1, d, r);
            }
        }
        free(old);
        free(oreg);
        map_free(&mids);
        if (!ok) return false;
    }
    return true;
}

// Unique edges with flags (1 feature, 2 boundary, 4 on a symmetry plane) and the level 0 graph.
static bool analyze_edges(ArContext* c, U64Map* marked) {
    const AutoRetopoParams* p = c->prm;
    uint32_t nh = c->nt * 3;
    uint64_t* keys = malloc(sizeof *keys * nh);
    uint32_t* vals = malloc(sizeof *vals * nh);
    if (!keys || !vals) {
        free(keys);
        free(vals);
        return false;
    }
    for (uint32_t t = 0; t < c->nt; t++)
        for (int k = 0; k < 3; k++) {
            keys[t * 3 + k] = ekey(c->tri[t][k], c->tri[t][(k + 1) % 3]);
            vals[t * 3 + k] = t;
        }
    if (!sort_kv(keys, vals, nh)) {
        free(keys);
        free(vals);
        return false;
    }
    uint32_t ne = 0;
    for (uint32_t i = 0; i < nh; i++)
        if (!i || keys[i] != keys[i - 1]) ne++;
    c->ekeys = malloc(sizeof *c->ekeys * (ne + 1));
    c->eflag = calloc(ne + 1, 1);
    if (!c->ekeys || !c->eflag) {
        free(keys);
        free(vals);
        return false;
    }
    float cos_sharp = cosf(p->sharp_angle);
    uint32_t e = 0;
    for (uint32_t i = 0; i < nh;) {
        uint32_t j = i;
        while (j < nh && keys[j] == keys[i]) j++;
        uint64_t k = keys[i];
        uint32_t a = (uint32_t)(k >> 32), b = (uint32_t)k;
        uint8_t fl = 0;
        uint32_t cnt = j - i;
        uint8_t plane = c->vplane[a] & c->vplane[b];
        if (cnt == 1) {
            if (plane) fl |= 1 | 4;
            else if (p->keep_boundary) fl |= 1 | 2;
            else fl |= 2;
        } else if (cnt == 2) {
            uint32_t t0 = vals[i], t1 = vals[i + 1];
            if (p->detect_sharp) {
                vec3 n0 = v3_cross(v3_sub(c->p[c->tri[t0][1]], c->p[c->tri[t0][0]]), v3_sub(c->p[c->tri[t0][2]], c->p[c->tri[t0][0]]));
                vec3 n1 = v3_cross(v3_sub(c->p[c->tri[t1][1]], c->p[c->tri[t1][0]]), v3_sub(c->p[c->tri[t1][2]], c->p[c->tri[t1][0]]));
                n0 = safe_norm(n0, v3(0, 0, 1));
                n1 = safe_norm(n1, v3(0, 0, 1));
                if (v3_dot(n0, n1) < cos_sharp) fl |= 1;
            }
            if (c->tri_region[t0] != c->tri_region[t1]) fl |= 1;
            if (map_get(marked, k) != UINT32_MAX) fl |= 1;
        } else {
            fl |= 1; // non-manifold
        }
        c->ekeys[e] = k;
        c->eflag[e] = fl;
        e++;
        i = j;
    }
    c->ne = ne;
    free(keys);
    free(vals);
    return true;
}

// ---------------------------------------------------------------------------
// Levels
// ---------------------------------------------------------------------------

static void level_free(ArLevel* l) {
    free(l->p);
    free(l->nrm);
    free(l->area);
    free(l->adj_start);
    free(l->adj);
    free(l->adj_w);
    free(l->q);
    free(l->o);
    free(l->scale);
    free(l->ctype);
    free(l->cdir);
    free(l->cpt);
    free(l->gw);
    free(l->gdir);
    free(l->curv);
    free(l->up);
    free(l->down);
    free(l->col_start);
    free(l->col_verts);
    memset(l, 0, sizeof *l);
}

static bool level_alloc(ArLevel* l, uint32_t n) {
    memset(l, 0, sizeof *l);
    l->n = n;
    size_t N = (size_t)n + 1;
    l->p = malloc(sizeof *l->p * N);
    l->nrm = malloc(sizeof *l->nrm * N);
    l->area = malloc(sizeof *l->area * N);
    l->q = malloc(sizeof *l->q * N);
    l->o = malloc(sizeof *l->o * N);
    l->scale = malloc(sizeof *l->scale * N);
    l->ctype = calloc(N, 1);
    l->cdir = calloc(N, sizeof *l->cdir);
    l->cpt = calloc(N, sizeof *l->cpt);
    l->gw = calloc(N, sizeof *l->gw);
    l->gdir = calloc(N, sizeof *l->gdir);
    l->curv = calloc(N, sizeof *l->curv);
    l->adj_start = calloc(N + 1, sizeof *l->adj_start);
    return l->p && l->nrm && l->area && l->q && l->o && l->scale && l->ctype && l->cdir && l->cpt && l->gw && l->gdir &&
           l->curv && l->adj_start;
}

// CSR adjacency from unique sorted keys (a < b) and weights (NULL: 1).
static bool level_set_adjacency(ArLevel* l, const uint64_t* keys, const float* w, uint32_t ne) {
    memset(l->adj_start, 0, sizeof *l->adj_start * (l->n + 2));
    for (uint32_t e = 0; e < ne; e++) {
        l->adj_start[(uint32_t)(keys[e] >> 32) + 1]++;
        l->adj_start[(uint32_t)keys[e] + 1]++;
    }
    for (uint32_t i = 0; i < l->n; i++) l->adj_start[i + 1] += l->adj_start[i];
    uint32_t tot = l->adj_start[l->n];
    l->adj = malloc(sizeof *l->adj * (tot + 1));
    l->adj_w = malloc(sizeof *l->adj_w * (tot + 1));
    uint32_t* at = malloc(sizeof *at * (l->n + 1));
    if (!l->adj || !l->adj_w || !at) {
        free(at);
        return false;
    }
    memcpy(at, l->adj_start, sizeof *at * l->n);
    for (uint32_t e = 0; e < ne; e++) {
        uint32_t a = (uint32_t)(keys[e] >> 32), b = (uint32_t)keys[e];
        float ww = w ? w[e] : 1.0f;
        l->adj[at[a]] = b;
        l->adj_w[at[a]++] = ww;
        l->adj[at[b]] = a;
        l->adj_w[at[b]++] = ww;
    }
    free(at);
    double sum = 0.0;
    uint32_t cnt = 0;
    for (uint32_t i = 0; i < l->n; i++)
        for (uint32_t k = l->adj_start[i]; k < l->adj_start[i + 1]; k++)
            if (l->adj[k] > i) {
                sum += v3_len(v3_sub(l->p[l->adj[k]], l->p[i]));
                cnt++;
            }
    l->mean_edge = cnt ? (float)(sum / cnt) : 0.0f;
    return true;
}

// Greedy coloring: no two neighbors share a color (Gauss-Seidel sweeps in parallel per color).
static bool level_color(ArLevel* l) {
    uint16_t* col = malloc(sizeof *col * (l->n + 1));
    if (!col) return false;
    int colors = 0;
    for (uint32_t i = 0; i < l->n; i++) {
        uint64_t used[4] = { 0, 0, 0, 0 };
        for (uint32_t k = l->adj_start[i]; k < l->adj_start[i + 1]; k++) {
            uint32_t j = l->adj[k];
            if (j < i && col[j] < 256) used[col[j] >> 6] |= 1ull << (col[j] & 63);
        }
        int c = 0;
        while (c < 255 && (used[c >> 6] >> (c & 63) & 1)) c++;
        col[i] = (uint16_t)c;
        colors = c + 1 > colors ? c + 1 : colors;
    }
    l->colors = colors;
    l->col_start = calloc((size_t)colors + 2, sizeof *l->col_start);
    l->col_verts = malloc(sizeof *l->col_verts * (l->n + 1));
    if (!l->col_start || !l->col_verts) {
        free(col);
        return false;
    }
    for (uint32_t i = 0; i < l->n; i++) l->col_start[col[i] + 1]++;
    for (int c = 0; c < colors; c++) l->col_start[c + 1] += l->col_start[c];
    uint32_t* at = malloc(sizeof *at * ((size_t)colors + 1));
    if (!at) {
        free(col);
        return false;
    }
    memcpy(at, l->col_start, sizeof *at * (size_t)colors);
    for (uint32_t i = 0; i < l->n; i++) l->col_verts[at[col[i]]++] = i;
    free(at);
    free(col);
    return true;
}

// Level 0 from the refined input: positions, normals, areas, features, curvature.
static bool build_level0(ArContext* c) {
    ArLevel* l = &c->lv[0];
    if (!level_alloc(l, c->nv)) return false;
    memcpy(l->p, c->p, sizeof *l->p * c->nv);
    memset(l->nrm, 0, sizeof *l->nrm * c->nv);
    memset(l->area, 0, sizeof *l->area * c->nv);
    for (uint32_t t = 0; t < c->nt; t++) {
        vec3 a = c->p[c->tri[t][0]], b = c->p[c->tri[t][1]], d = c->p[c->tri[t][2]];
        vec3 n = v3_cross(v3_sub(b, a), v3_sub(d, a));
        float ar = 0.5f * v3_len(n);
        for (int k = 0; k < 3; k++) {
            uint32_t v = c->tri[t][k];
            l->nrm[v] = v3_add(l->nrm[v], n);
            l->area[v] += ar / 3.0f;
        }
    }
    for (uint32_t v = 0; v < c->nv; v++) l->nrm[v] = safe_norm(l->nrm[v], v3(0, 0, 1));
    if (!level_set_adjacency(l, c->ekeys, NULL, c->ne)) return false;
    // features per vertex: the feature edges at it
    uint32_t* fc = calloc(c->nv + 1, sizeof *fc);
    vec3* fd0 = calloc(c->nv + 1, sizeof *fd0);
    vec3* fd1 = calloc(c->nv + 1, sizeof *fd1);
    if (!fc || !fd0 || !fd1) {
        free(fc);
        free(fd0);
        free(fd1);
        return false;
    }
    for (uint32_t e = 0; e < c->ne; e++) {
        if (!(c->eflag[e] & 1)) continue;
        uint32_t a = (uint32_t)(c->ekeys[e] >> 32), b = (uint32_t)c->ekeys[e];
        vec3 d = safe_norm(v3_sub(c->p[b], c->p[a]), v3(1, 0, 0));
        uint32_t ends[2] = { a, b };
        for (int k = 0; k < 2; k++) {
            uint32_t v = ends[k];
            vec3 dv = k == 0 ? d : v3_scale(d, -1.0f); // pointing away from v
            if (fc[v] == 0) fd0[v] = dv;
            else if (fc[v] == 1) fd1[v] = dv;
            fc[v]++;
        }
    }
    for (uint32_t v = 0; v < c->nv; v++) {
        l->cpt[v] = c->p[v];
        if (!fc[v]) continue;
        if (fc[v] == 2 && v3_dot(fd0[v], fd1[v]) < -0.7f) { // a straight enough line (within ~45 degrees)
            l->ctype[v] = AR_LINE;
            l->cdir[v] = safe_norm(tangent_proj(v3_sub(fd1[v], fd0[v]), l->nrm[v]), fd1[v]);
        } else {
            l->ctype[v] = AR_CORNER;
            l->cdir[v] = safe_norm(tangent_proj(fd0[v], l->nrm[v]), any_tangent(l->nrm[v]));
        }
    }
    free(fc);
    free(fd0);
    free(fd1);
    // curvature tensor from the normal curvature along each edge
    for (uint32_t i = 0; i < c->nv; i++) {
        vec3 n = l->nrm[i];
        float T[7] = { 0 };
        for (uint32_t k = l->adj_start[i]; k < l->adj_start[i + 1]; k++) {
            vec3 e = v3_sub(l->p[l->adj[k]], l->p[i]);
            float L2 = v3_dot(e, e);
            if (L2 <= 0.0f) continue;
            float kappa = -2.0f * v3_dot(n, e) / L2;
            vec3 t = safe_norm(tangent_proj(e, n), any_tangent(n));
            T[0] += kappa * t.x * t.x;
            T[1] += kappa * t.x * t.y;
            T[2] += kappa * t.x * t.z;
            T[3] += kappa * t.y * t.y;
            T[4] += kappa * t.y * t.z;
            T[5] += kappa * t.z * t.z;
            T[6] += 1.0f;
        }
        memcpy(l->curv[i], T, sizeof T);
    }
    return true;
}

// The principal direction (largest |curvature|) in the tangent plane, its anisotropy 0..1 and magnitude.
static vec3 principal_dir(const float T6[7], vec3 n, float* aniso, float* mag) {
    vec3 u = any_tangent(n), v = v3_cross(n, u);
    float w = T6[6] > 0.0f ? 1.0f / T6[6] : 0.0f;
    // M = T restricted to (u, v)
#define TM(a, b) ((a).x * ((b).x * T6[0] + (b).y * T6[1] + (b).z * T6[2]) + (a).y * ((b).x * T6[1] + (b).y * T6[3] + (b).z * T6[4]) + \
                  (a).z * ((b).x * T6[2] + (b).y * T6[4] + (b).z * T6[5]))
    float a = TM(u, u) * w, b = TM(u, v) * w, d = TM(v, v) * w;
#undef TM
    // the average of kappa t t^T over edges spread evenly: eigenvalues (3 k1 + k2) / 8 and (k1 + 3 k2) / 8 along the
    // principal directions, so a cylinder gives an anisotropy of 1/3 (scaled to 1) and a sphere 0
    float tr = 0.5f * (a + d), dev = sqrtf(0.25f * (a - d) * (a - d) + b * b);
    float th = 0.5f * atan2f(2.0f * b, a - d);
    float l1 = fabsf(tr + dev), l2 = fabsf(tr - dev);
    if (aniso) *aniso = fminf(1.0f, 3.0f * (2.0f * dev) / (l1 + l2 + 2.0f * dev + 1e-12f));
    if (mag) *mag = l1 + l2 + 2.0f * dev; // sphere: k, cylinder: 3/4 k, saddle: k
    return v3_add(v3_scale(u, cosf(th)), v3_scale(v, sinf(th)));
}

// Guides near level 0's vertices: soft orientation constraints.
static void apply_guides(ArContext* c) {
    const AutoRetopoParams* p = c->prm;
    if (!p->guides || p->guide_count <= 0 || p->guide_strength <= 0.0f) return;
    ArLevel* l = &c->lv[0];
    float R = 1.5f * c->h_extract;
    // segments in a hash grid of cell R
    uint32_t nseg = 0;
    for (int g = 0; g < p->guide_count; g++) nseg += p->guides[g].n > 1 ? (uint32_t)(p->guides[g].n - 1) : 0;
    if (!nseg) return;
    vec3 (*seg)[2] = malloc(sizeof *seg * nseg);
    if (!seg) return;
    uint32_t k = 0;
    for (int g = 0; g < p->guide_count; g++)
        for (int i = 0; i + 1 < p->guides[g].n; i++) {
            vec3 a = p->guides[g].p[i], b = p->guides[g].p[i + 1];
            for (int ax = 0; ax < 3; ax++) // the guides on the mirrored side work on the kept one
                if (p->symmetry & (1 << ax)) {
                    v3_set(&a, ax, fabsf(v3_get(a, ax)));
                    v3_set(&b, ax, fabsf(v3_get(b, ax)));
                }
            seg[k][0] = a;
            seg[k][1] = b;
            k++;
        }
    for (uint32_t v = 0; v < l->n; v++) {
        float best = R;
        vec3 dir = v3(0, 0, 0);
        for (uint32_t s = 0; s < nseg; s++) {
            vec3 a = seg[s][0], b = seg[s][1], ab = v3_sub(b, a);
            float L2 = v3_dot(ab, ab);
            float t = L2 > 0.0f ? clampf(v3_dot(v3_sub(l->p[v], a), ab) / L2, 0.0f, 1.0f) : 0.0f;
            float d = v3_len(v3_sub(l->p[v], v3_add(a, v3_scale(ab, t))));
            if (d < best) {
                best = d;
                dir = ab;
            }
        }
        if (best < R) {
            vec3 t = tangent_proj(dir, l->nrm[v]);
            if (v3_len(t) < 1e-12f) continue;
            l->gw[v] = p->guide_strength * (1.0f - best / R);
            l->gdir[v] = v3_norm(t);
        }
    }
    free(seg);
}

typedef struct MatchJob {
    const ArLevel* f;
    const uint64_t* keys;
    uint64_t* skeys;
    uint32_t ne, chunk;
} MatchJob;

static void score_job(void* arg, int k) {
    MatchJob* j = arg;
    uint32_t e0 = (uint32_t)k * j->chunk, e1 = e0 + j->chunk < j->ne ? e0 + j->chunk : j->ne;
    for (uint32_t e = e0; e < e1; e++) {
        uint32_t a = (uint32_t)(j->keys[e] >> 32), b = (uint32_t)j->keys[e];
        float aa = j->f->area[a], ab = j->f->area[b];
        float ratio = aa > ab ? (ab > 0.0f ? aa / ab : 1e6f) : (aa > 0.0f ? ab / aa : 1e6f);
        float sc = v3_dot(j->f->nrm[a], j->f->nrm[b]) * ratio;
        // features don't merge across: a corner never merges with a free vertex' neighbor of another feature
        if (j->f->ctype[a] && j->f->ctype[b] && j->f->ctype[a] != j->f->ctype[b]) sc -= 1000.0f;
        uint32_t bits;
        memcpy(&bits, &sc, 4);
        bits = (bits & 0x80000000u) ? ~bits : (bits | 0x80000000u); // ascending order of the float
        j->skeys[e] = ((uint64_t)(~bits) << 32) | e; // descending score
    }
}

// The next coarser level: neighbors merged in pairs (Instant Meshes' downsample_graph).
static bool downsample(ArContext* c, int li) {
    ArLevel* f = &c->lv[li];
    ArLevel* g = &c->lv[li + 1];
    // unique edges of f (a < b)
    uint32_t ne = 0;
    for (uint32_t i = 0; i < f->n; i++)
        for (uint32_t k = f->adj_start[i]; k < f->adj_start[i + 1]; k++) ne += f->adj[k] > i;
    uint64_t* keys = malloc(sizeof *keys * (ne + 1));
    uint64_t* skeys = malloc(sizeof *skeys * (ne + 1));
    if (!keys || !skeys) {
        free(keys);
        free(skeys);
        return false;
    }
    uint32_t e = 0;
    for (uint32_t i = 0; i < f->n; i++)
        for (uint32_t k = f->adj_start[i]; k < f->adj_start[i + 1]; k++)
            if (f->adj[k] > i) keys[e++] = ((uint64_t)i << 32) | f->adj[k];
    MatchJob mj = { f, keys, skeys, ne, 65536 };
    tl_parallel_for((int)((ne + mj.chunk - 1) / mj.chunk), score_job, &mj);
    if (!sort_kv(skeys, NULL, ne)) {
        free(keys);
        free(skeys);
        return false;
    }
    f->up = malloc(sizeof *f->up * (f->n + 1));
    if (!f->up) {
        free(keys);
        free(skeys);
        return false;
    }
    for (uint32_t i = 0; i < f->n; i++) f->up[i] = UINT32_MAX;
    uint32_t nc = 0;
    uint32_t (*pairs)[2] = malloc(sizeof *pairs * (f->n + 1));
    if (!pairs) {
        free(keys);
        free(skeys);
        return false;
    }
    for (uint32_t s = 0; s < ne; s++) {
        uint32_t ei = (uint32_t)skeys[s];
        uint32_t a = (uint32_t)(keys[ei] >> 32), b = (uint32_t)keys[ei];
        if (f->up[a] != UINT32_MAX || f->up[b] != UINT32_MAX) continue;
        f->up[a] = f->up[b] = nc;
        pairs[nc][0] = a;
        pairs[nc][1] = b;
        nc++;
    }
    for (uint32_t i = 0; i < f->n; i++)
        if (f->up[i] == UINT32_MAX) {
            f->up[i] = nc;
            pairs[nc][0] = i;
            pairs[nc][1] = UINT32_MAX;
            nc++;
        }
    free(skeys);
    if (!level_alloc(g, nc)) {
        free(keys);
        free(pairs);
        return false;
    }
    for (uint32_t i = 0; i < nc; i++) {
        uint32_t a = pairs[i][0], b = pairs[i][1];
        if (b == UINT32_MAX) {
            g->p[i] = f->p[a];
            g->nrm[i] = f->nrm[a];
            g->area[i] = f->area[a];
            g->ctype[i] = f->ctype[a];
            g->cdir[i] = f->cdir[a];
            g->cpt[i] = f->cpt[a];
            g->gw[i] = f->gw[a];
            g->gdir[i] = f->gdir[a];
            memcpy(g->curv[i], f->curv[a], sizeof g->curv[i]);
            g->scale[i] = f->scale[a];
            continue;
        }
        float wa = f->area[a], wb = f->area[b], ws = wa + wb > 0.0f ? wa + wb : 1.0f;
        g->p[i] = v3_scale(v3_add(v3_scale(f->p[a], wa), v3_scale(f->p[b], wb)), 1.0f / ws);
        g->nrm[i] = safe_norm(v3_add(v3_scale(f->nrm[a], wa), v3_scale(f->nrm[b], wb)), f->nrm[a]);
        g->area[i] = wa + wb;
        uint32_t src = f->ctype[b] > f->ctype[a] ? b : a;
        g->ctype[i] = f->ctype[src];
        g->cdir[i] = safe_norm(tangent_proj(f->cdir[src], g->nrm[i]), any_tangent(g->nrm[i]));
        g->cpt[i] = f->cpt[src];
        uint32_t gs = f->gw[b] > f->gw[a] ? b : a;
        g->gw[i] = f->gw[gs];
        g->gdir[i] = f->gdir[gs];
        for (int k = 0; k < 7; k++) g->curv[i][k] = f->curv[a][k] + f->curv[b][k];
        g->scale[i] = (f->scale[a] * wa + f->scale[b] * wb) / ws;
    }
    free(pairs);
    // coarse edges: the fine ones mapped, unique, weights summed
    uint32_t nk = 0;
    for (uint32_t k = 0; k < ne; k++) {
        uint32_t a = f->up[(uint32_t)(keys[k] >> 32)], b = f->up[(uint32_t)keys[k]];
        if (a != b) keys[nk++] = ekey(a, b);
    }
    if (!sort_kv(keys, NULL, nk)) {
        free(keys);
        return false;
    }
    uint32_t u = 0;
    float* w = malloc(sizeof *w * (nk + 1));
    if (!w) {
        free(keys);
        return false;
    }
    for (uint32_t k = 0; k < nk; k++) {
        if (u && keys[u - 1] == keys[k]) {
            w[u - 1] += 1.0f;
            continue;
        }
        keys[u] = keys[k];
        w[u++] = 1.0f;
    }
    bool ok = level_set_adjacency(g, keys, w, u);
    free(keys);
    free(w);
    return ok;
}

// ---------------------------------------------------------------------------
// Fields
// ---------------------------------------------------------------------------

typedef struct SweepJob {
    ArContext* c;
    ArLevel* l;
    int color;
    uint32_t chunk;
    float curv_w;
} SweepJob;

static void orient_one(ArContext* c, ArLevel* l, uint32_t i, float curv_w) {
    vec3 n = l->nrm[i];
    if (l->ctype[i]) {
        l->q[i] = safe_norm(tangent_proj(l->cdir[i], n), l->q[i]);
        return;
    }
    vec3 qi = l->q[i];
    float ws = 0.0f;
    for (uint32_t k = l->adj_start[i]; k < l->adj_start[i + 1]; k++) {
        uint32_t j = l->adj[k];
        float w = l->adj_w[k];
        vec3 a, b;
        compat_orient(qi, n, l->q[j], l->nrm[j], &a, &b);
        qi = v3_add(v3_scale(a, ws), v3_scale(b, w));
        ws += w;
        qi = safe_norm(tangent_proj(qi, n), a);
    }
    // soft constraints: guides, then the principal curvature direction where the surface bends one way
    if (l->gw[i] > 0.0f && ws > 0.0f) {
        vec3 a, b;
        compat_orient(qi, n, l->gdir[i], n, &a, &b);
        float w = ws * 4.0f * l->gw[i];
        qi = safe_norm(tangent_proj(v3_add(v3_scale(a, ws), v3_scale(b, w)), n), a);
    }
    if (curv_w > 0.0f && ws > 0.0f && l->curv[i][6] > 0.0f) {
        float an, mag;
        vec3 d = principal_dir(l->curv[i], n, &an, &mag);
        float w = ws * curv_w * an * an;
        if (w > 1e-6f) {
            vec3 a, b;
            compat_orient(qi, n, d, n, &a, &b);
            qi = safe_norm(tangent_proj(v3_add(v3_scale(a, ws), v3_scale(b, w)), n), a);
        }
    }
    l->q[i] = qi;
    (void)c;
}

static void orient_job(void* arg, int k) {
    SweepJob* j = arg;
    ArLevel* l = j->l;
    uint32_t s = l->col_start[j->color], e = l->col_start[j->color + 1];
    uint32_t a = s + (uint32_t)k * j->chunk, b = a + j->chunk < e ? a + j->chunk : e;
    for (uint32_t t = a; t < b; t++) orient_one(j->c, l, l->col_verts[t], j->curv_w);
}

static void position_one(ArLevel* l, uint32_t i) {
    vec3 n = l->nrm[i], p = l->p[i], q = l->q[i];
    float s = l->scale[i], inv = 1.0f / s;
    if (l->ctype[i] == AR_CORNER) {
        l->o[i] = l->cpt[i];
        return;
    }
    vec3 sum = l->o[i];
    float ws = 0.0f;
    for (uint32_t k = l->adj_start[i]; k < l->adj_start[i + 1]; k++) {
        uint32_t j = l->adj[k];
        float w = l->adj_w[k];
        vec3 a, b;
        compat_position(p, n, q, sum, l->p[j], l->nrm[j], l->q[j], l->o[j], s, &a, &b);
        sum = v3_scale(v3_add(v3_scale(a, ws), v3_scale(b, w)), 1.0f / (ws + w));
        ws += w;
        sum = v3_sub(sum, v3_scale(n, v3_dot(n, v3_sub(sum, p))));
    }
    if (l->ctype[i] == AR_LINE) { // on the feature line, rounded along it only
        vec3 d = l->cdir[i];
        sum = v3_add(l->cpt[i], v3_scale(d, v3_dot(v3_sub(sum, l->cpt[i]), d)));
        float u = roundf(v3_dot(d, v3_sub(p, sum)) * inv);
        l->o[i] = v3_add(sum, v3_scale(d, u * s));
        return;
    }
    l->o[i] = position_round(sum, q, v3_cross(n, q), p, s, inv);
}

static void position_job(void* arg, int k) {
    SweepJob* j = arg;
    ArLevel* l = j->l;
    uint32_t s = l->col_start[j->color], e = l->col_start[j->color + 1];
    uint32_t a = s + (uint32_t)k * j->chunk, b = a + j->chunk < e ? a + j->chunk : e;
    for (uint32_t t = a; t < b; t++) position_one(l, l->col_verts[t]);
}

static void sweep(ArContext* c, ArLevel* l, bool orient) {
    for (int col = 0; col < l->colors; col++) {
        uint32_t cnt = l->col_start[col + 1] - l->col_start[col];
        if (!cnt) continue;
        SweepJob j = { c, l, col, 2048, c->prm->curvature_align };
        int chunks = (int)((cnt + j.chunk - 1) / j.chunk);
        if (chunks <= 1) {
            for (uint32_t t = l->col_start[col]; t < l->col_start[col + 1]; t++) {
                if (orient) orient_one(c, l, l->col_verts[t], j.curv_w);
                else position_one(l, l->col_verts[t]);
            }
        } else {
            tl_parallel_for(chunks, orient ? orient_job : position_job, &j);
        }
    }
}

static bool solve_orientation(ArContext* c) {
    int top = c->nlevels - 1;
    ArLevel* t = &c->lv[top];
    uint32_t seed = c->prm->seed * 2654435761u + 12345u;
    for (uint32_t i = 0; i < t->n; i++) { // random start
        seed = seed * 1664525u + 1013904223u;
        float a = (float)(seed >> 8) / 16777216.0f * 6.2831853f;
        vec3 u = any_tangent(t->nrm[i]), v = v3_cross(t->nrm[i], u);
        t->q[i] = v3_add(v3_scale(u, cosf(a)), v3_scale(v, sinf(a)));
    }
    int total = 0, done = 0;
    for (int l = top; l >= c->extract_level; l--) total += l == top ? (int)envf("TLR_TOPIT", 40) : (int)envf("TLR_IT", 12);
    for (int l = top; l >= c->extract_level; l--) {
        ArLevel* L = &c->lv[l];
        if (l < top) {
            ArLevel* P = &c->lv[l + 1];
            for (uint32_t i = 0; i < L->n; i++)
                L->q[i] = safe_norm(tangent_proj(P->q[L->up[i]], L->nrm[i]), any_tangent(L->nrm[i]));
        }
        int iters = l == top ? (int)envf("TLR_TOPIT", 40) : (int)envf("TLR_IT", 12);
        for (int it = 0; it < iters; it++) {
            sweep(c, L, true);
            if (!ar_progress(c, (float)(++done) / (float)total)) return false;
        }
    }
    return true;
}


// TLENDER_RETOPO_DEBUG: the orientation field's singular triangles of level 0 (when it was solved down to it).
static void debug_singularities(ArContext* c) {
    if (c->extract_level != 0) return;
    ArLevel* l = &c->lv[0];
    uint32_t sing = 0, idx[4] = { 0, 0, 0, 0 };
    for (uint32_t t = 0; t < c->nt; t++) {
        int sum = 0;
        for (int k = 0; k < 3; k++) {
            uint32_t a = c->tri[t][k], b = c->tri[t][(k + 1) % 3];
            int r0, r1;
            ar_compat_orient_index(l->q[a], l->nrm[a], l->q[b], l->nrm[b], &r0, &r1);
            sum += r1 - r0;
        }
        sum = ((sum % 4) + 4) % 4;
        if (sum) {
            sing++;
            idx[sum]++;
        }
    }
    printf("    [campo] %u triângulos singulares (índice 1:%u 2:%u 3:%u) de %u\n", sing, idx[1], idx[2], idx[3], c->nt);
}
static bool solve_positions(ArContext* c) {
    int top = c->nlevels - 1;
    ArLevel* t = &c->lv[top];
    for (uint32_t i = 0; i < t->n; i++) t->o[i] = t->p[i];
    int total = 0, done = 0;
    for (int l = top; l >= c->extract_level; l--) total += l == top ? (int)envf("TLR_TOPIT", 40) : (int)envf("TLR_IT", 12);
    for (int l = top; l >= c->extract_level; l--) {
        ArLevel* L = &c->lv[l];
        if (l < top) {
            ArLevel* P = &c->lv[l + 1];
            for (uint32_t i = 0; i < L->n; i++) {
                vec3 o = P->o[L->up[i]];
                L->o[i] = v3_sub(o, v3_scale(L->nrm[i], v3_dot(L->nrm[i], v3_sub(o, L->p[i]))));
            }
        }
        int iters = l == top ? (int)envf("TLR_TOPIT", 40) : (int)envf("TLR_IT", 12);
        for (int it = 0; it < iters; it++) {
            sweep(c, L, false);
            if (!ar_progress(c, (float)(++done) / (float)total)) return false;
        }
    }
    return true;
}

// Per vertex lattice spacing: h_extract, smaller where the surface curves (adaptive), the total count kept.
static void set_scales(ArContext* c) {
    const AutoRetopoParams* p = c->prm;
    for (int li = 0; li < c->nlevels; li++) {
        ArLevel* l = &c->lv[li];
        for (uint32_t i = 0; i < l->n; i++) l->scale[i] = c->h_extract;
    }
    if (p->adaptive <= 0.0f) return;
    // the curvature magnitude at the extraction level (its tensors sum the finer ones: smoother)
    for (int li = 0; li < c->nlevels; li++) {
        ArLevel* l = &c->lv[li];
        double sa = 0.0, sw = 0.0;
        float* f = malloc(sizeof *f * (l->n + 1));
        if (!f) return;
        for (uint32_t i = 0; i < l->n; i++) {
            float an, mag;
            principal_dir(l->curv[i], l->nrm[i], &an, &mag);
            float k = fminf(mag * c->h_extract, 3.0f);
            f[i] = 1.0f / (1.0f + 3.0f * p->adaptive * k);
            sa += l->area[i] / (f[i] * f[i]);
            sw += l->area[i];
        }
        float norm = sw > 0.0 ? (float)sqrt(sa / sw) : 1.0f; // keeps sum(area / s^2)
        for (uint32_t i = 0; i < l->n; i++) l->scale[i] = c->h_extract * clampf(f[i] * norm, 0.25f, 3.0f);
        free(f);
    }
}

// ---------------------------------------------------------------------------
// The run
// ---------------------------------------------------------------------------

static void context_free(ArContext* c) {
    free(c->p);
    free(c->tri);
    free(c->tri_region);
    free(c->vplane);
    for (int i = 0; i < c->nlevels; i++) level_free(&c->lv[i]);
    free(c->lv);
    free(c->ekeys);
    free(c->eflag);
    ar_features_free(&c->feat);
    retopo_surface_free(&c->surf);
}

int autoretopo_run(const Mesh* in, const AutoRetopoParams* prm, Mesh* out, AutoRetopoStats* stats, int task) {
    AutoRetopoStats st;
    memset(&st, 0, sizeof st);
    ArContext c;
    memset(&c, 0, sizeof c);
    c.prm = prm;
    c.task = task;
    c.stats = &st;
    double t0 = tl_time_seconds(), t = t0;
    int result = 0;
    U64Map marked;
    if (!in || !in->face_count || prm->target_faces < 4 || !map_init(&marked, 256)) goto done;
    stage(&c, 0.0f, 0.08f, "1/6");
    double area = 0.0;
    if (!gather_input(&c, in, &marked, &area)) goto done;
    st.input_tris = c.nt;
    vec3 lo = c.p[0], hi = c.p[0];
    for (uint32_t v = 1; v < c.nv; v++) {
        lo = v3_min(lo, c.p[v]);
        hi = v3_max(hi, c.p[v]);
    }
    float diag = v3_len(v3_sub(hi, lo));
    c.h = sqrtf((float)area / (float)prm->target_faces);
    c.h_extract = prm->pure_quads ? 2.0f * c.h : c.h;
    for (int ax = 0; ax < 3; ax++)
        if (prm->symmetry & (1 << ax))
            if (!clip_axis(&c, ax, diag * 1e-6f, &marked)) goto done;
    float fmin = prm->adaptive > 0.0f ? 1.0f / (1.0f + 3.0f * prm->adaptive * 3.0f) : 1.0f;
    if (!refine(&c, envf("TLR_REFINE", 0.5f) * c.h_extract * fmaxf(fmin, 0.25f), &marked)) goto done;
    if (!ar_progress(&c, 1.0f)) goto done;
    if (!analyze_edges(&c, &marked)) goto done;
    st.work_verts = c.nv;
    st.t_prepare = tl_time_seconds() - t;
    t = tl_time_seconds();

    // hierarchy
    stage(&c, 0.08f, 0.18f, "2/6");
    c.lv = calloc(32, sizeof *c.lv);
    if (!c.lv || !build_level0(&c)) goto done;
    c.nlevels = 1;
    for (uint32_t i = 0; i < c.lv[0].n; i++) c.lv[0].scale[i] = c.h_extract;
    apply_guides(&c);
    while (c.nlevels < 30 && c.lv[c.nlevels - 1].n > 32) {
        uint32_t before = c.lv[c.nlevels - 1].n;
        if (!downsample(&c, c.nlevels - 1)) goto done;
        c.nlevels++;
        if (!ar_progress(&c, (float)c.nlevels / 20.0f)) goto done;
        if (c.lv[c.nlevels - 1].n > before * 9 / 10) break;
    }
    set_scales(&c);
    // the extraction level: the coarsest whose edges are well below the smallest lattice spacing
    float smin = c.h_extract;
    for (uint32_t i = 0; i < c.lv[0].n; i++) smin = fminf(smin, c.lv[0].scale[i]);
    c.extract_level = 0;
    for (int li = 1; li < c.nlevels; li++)
        if (c.lv[li].mean_edge <= envf("TLR_EXL", 0.3f) * smin) c.extract_level = li;
    for (int li = c.extract_level; li < c.nlevels; li++)
        if (!level_color(&c.lv[li])) goto done;
    st.levels = c.nlevels;
    st.extract_level = c.extract_level;
    st.t_hierarchy = tl_time_seconds() - t;
    t = tl_time_seconds();

    stage(&c, 0.18f, 0.48f, "3/6");
    if (!solve_orientation(&c)) goto done;
    st.t_orient = tl_time_seconds() - t;
    if (getenv("TLENDER_RETOPO_DEBUG")) debug_singularities(&c);

    ArMesh am;
    memset(&am, 0, sizeof am);
    int mirror_mul = 1;
    for (int ax = 0; ax < 3; ax++) mirror_mul *= (prm->symmetry & (1 << ax)) ? 2 : 1;
    for (int pass = 0; pass < 2; pass++) {
        t = tl_time_seconds();
        stage(&c, pass ? 0.62f : 0.48f, pass ? 0.72f : 0.62f, "4/6");
        if (!solve_positions(&c)) goto done;
        st.t_position += tl_time_seconds() - t;
        t = tl_time_seconds();
        stage(&c, pass ? 0.72f : 0.62f, pass ? 0.8f : 0.72f, "5/6");
        ar_mesh_free(&am);
        if (!ar_extract(&c, &am)) {
            ar_mesh_free(&am);
            goto done;
        }
        if (getenv("TLENDER_RETOPO_DEBUG")) ar_debug_mesh("extraida", &am);
        if (!ar_cleanup(&c, &am)) {
            ar_mesh_free(&am);
            goto done;
        }
        st.t_extract += tl_time_seconds() - t;
        if (getenv("TLENDER_RETOPO_DEBUG")) ar_debug_mesh("limpa", &am);
        st.passes = pass + 1;
        // the faces it will end with
        uint32_t final_faces = 0;
        for (uint32_t f = 0; f < am.nf; f++) final_faces += prm->pure_quads ? am.fstart[f + 1] - am.fstart[f] : 1;
        final_faces *= (uint32_t)mirror_mul;
        float ratio = (float)final_faces / (float)prm->target_faces;
        if (!prm->exact_count || pass == 1 || (ratio > 0.9f && ratio < 1.1f) || final_faces == 0) break;
        float k = sqrtf(ratio);
        c.h *= k;
        c.h_extract *= k;
        for (int li = 0; li < c.nlevels; li++)
            for (uint32_t i = 0; i < c.lv[li].n; i++) c.lv[li].scale[i] *= k;
    }
    t = tl_time_seconds();
    stage(&c, 0.8f, 1.0f, "6/6");
    if (!retopo_surface_build_raw(&c.surf, c.p, c.nv, (const uint32_t(*)[3])c.tri, c.nt) || !ar_features_build(&c)) {
        ar_mesh_free(&am);
        goto done;
    }
    if (prm->pure_quads && !ar_subdivide(&c, &am)) {
        ar_mesh_free(&am);
        goto done;
    }
    ar_relax(&c, &am, getenv("TLR_SMOOTH") ? atoi(getenv("TLR_SMOOTH")) : prm->smooth_iterations);
    if (c.cancelled || !ar_mirror(&c, &am) || !ar_to_mesh(&am, out)) {
        ar_mesh_free(&am);
        goto done;
    }
    ar_mesh_free(&am);
    st.t_smooth = tl_time_seconds() - t;
    st.scale = c.h;
    result = 1;
done:
    if (c.cancelled) result = -1;
    st.t_total = tl_time_seconds() - t0;
    if (stats) *stats = st;
    map_free(&marked);
    context_free(&c);
    return result;
}

void ar_sort_kv_public(uint64_t* keys, uint32_t* vals, uint32_t n) { sort_kv(keys, vals, n); }

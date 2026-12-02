// Voxel Remesh (Blender's, ZBrush's DynaMesh): the mesh's signed distance in a sparse narrow band of voxels (blocks
// of 8^3 around the surface; each voxel's sign from the angle-weighted pseudonormal of its nearest feature), then a
// quad mesh by surface nets (a vertex per cell the surface crosses, a quad per crossed grid edge; quads like OpenVDB's
// volumeToMesh gives Blender). The mask, face sets, materials and smooth shading are carried over from the nearest
// point of the old surface; the volume is kept by a uniform scale when asked. Every step runs over the thread pool
// and the result doesn't depend on the threads.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "mesh_topo.h"
#include "platform.h"
#include "sculpt.h"
#include "sculpt_intern.h"
#include "tasks.h"

#define BS 8
#define BS3 (BS * BS * BS)
#define CHUNK 4096

// TLENDER_SCULPT_PROFILE: the phases' times
static double s_prof_t;
static void rprof(const char* phase) {
    static int on = -1;
    if (on < 0) on = getenv("TLENDER_SCULPT_PROFILE") != NULL;
    double t = tl_time_seconds();
    if (on && phase) printf("remesh %s: %.1f ms\n", phase, (t - s_prof_t) * 1e3);
    s_prof_t = t;
}

typedef struct Tri3 {
    vec3 a, b, c;
    vec3 n;        // unit face normal
    vec3 en[3];    // edge pseudonormals: ab, bc, ca
    uint32_t va, vb, vc;
    uint32_t face;
} Tri3;

typedef struct Remesh {
    const Mesh* m;
    float h, band;
    vec3 origin;          // voxel (0,0,0) at origin
    int nx, ny, nz;       // voxel counts
    Tri3* tris;
    uint32_t tri_count;
    vec3* vpn;            // vertex pseudonormals
    // blocks: sorted keys, their triangles (CSR) and distances
    uint64_t* keys;
    uint32_t block_count;
    uint32_t* bt_start;
    uint32_t* bt;
    float* dist;          // block_count * BS3 (NAN: not computed)
    uint32_t* near_tri;   // per voxel: the nearest triangle (reprojection)
    // the key -> block hash
    uint64_t* hkeys;
    uint32_t* hvals;
    uint32_t hcap;
    // output
    int32_t* cell_vert;   // block_count * BS3: the vertex of each cell, -1
    uint32_t* bv_count;   // per block: its cells' vertices, then their first index
    uint32_t* bq_count;   // per block: its quads, then their first index
    vec3* out_co;
    uint32_t (*out_quad)[4];
    uint32_t vcount, qcount;
    volatile int32_t fail;
} Remesh;

static inline uint64_t bkey(int bx, int by, int bz) {
    return ((uint64_t)(uint32_t)(bx + 1) << 42) | ((uint64_t)(uint32_t)(by + 1) << 21) | (uint64_t)(uint32_t)(bz + 1);
}
static inline int key_x(uint64_t k) { return (int)((k >> 42) & 0x1fffff) - 1; }
static inline int key_y(uint64_t k) { return (int)((k >> 21) & 0x1fffff) - 1; }
static inline int key_z(uint64_t k) { return (int)(k & 0x1fffff) - 1; }

static inline uint32_t hslot(uint64_t k, uint32_t cap) {
    uint64_t h = k * 0x9E3779B97F4A7C15ull;
    return (uint32_t)(h >> 32) & (cap - 1);
}

static uint32_t block_of(const Remesh* r, int bx, int by, int bz) {
    if (bx < -1 || by < -1 || bz < -1) return UINT32_MAX;
    uint64_t k = bkey(bx, by, bz);
    uint32_t i = hslot(k, r->hcap);
    while (r->hkeys[i] != UINT64_MAX) {
        if (r->hkeys[i] == k) return r->hvals[i];
        i = (i + 1) & (r->hcap - 1);
    }
    return UINT32_MAX;
}

static inline float voxel_d(const Remesh* r, int x, int y, int z) {
    int bx = x >= 0 ? x / BS : -1, by = y >= 0 ? y / BS : -1, bz = z >= 0 ? z / BS : -1;
    if (x < 0 || y < 0 || z < 0) return NAN;
    uint32_t b = block_of(r, bx, by, bz);
    if (b == UINT32_MAX) return NAN;
    return r->dist[(size_t)b * BS3 + (size_t)((x - bx * BS) * BS * BS + (y - by * BS) * BS + (z - bz * BS))];
}

static inline vec3 voxel_pos(const Remesh* r, int x, int y, int z) {
    return v3(r->origin.x + (float)x * r->h, r->origin.y + (float)y * r->h, r->origin.z + (float)z * r->h);
}

static bool hash_init(Remesh* r, uint32_t cap) {
    free(r->hkeys), free(r->hvals);
    r->hcap = cap;
    r->hkeys = malloc(sizeof *r->hkeys * cap);
    r->hvals = malloc(sizeof *r->hvals * cap);
    if (!r->hkeys || !r->hvals) return false;
    for (uint32_t i = 0; i < cap; i++) r->hkeys[i] = UINT64_MAX;
    return true;
}

// Twice the slots, the keys inserted again (the values are given after the keys are sorted)
static bool hash_grow(Remesh* r) {
    uint64_t* old = r->hkeys;
    uint32_t oc = r->hcap;
    r->hkeys = NULL;
    if (!hash_init(r, oc * 2)) {
        free(old);
        return false;
    }
    for (uint32_t i = 0; i < oc; i++) {
        if (old[i] == UINT64_MAX) continue;
        uint32_t s = hslot(old[i], r->hcap);
        while (r->hkeys[s] != UINT64_MAX) s = (s + 1) & (r->hcap - 1);
        r->hkeys[s] = old[i];
    }
    free(old);
    return true;
}

// --- the triangles and their pseudonormals ---

static bool build_tris(Remesh* r) {
    const Mesh* m = r->m;
    uint32_t T = 0;
    for (uint32_t f = 0; f < m->face_count; f++) T += m->face_size[f] >= 3 ? m->face_size[f] - 2 : 0;
    r->tris = malloc(sizeof *r->tris * (T ? T : 1));
    r->vpn = calloc(m->vert_count ? m->vert_count : 1, sizeof *r->vpn);
    if (!r->tris || !r->vpn) return false;
    uint32_t t = 0, buf[3 * 256];
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t n = m->face_size[f], s = m->face_start[f];
        if (n < 3) continue;
        uint32_t* out = n - 2 <= 256 ? buf : malloc(sizeof *out * 3 * (n - 2));
        if (!out) return false;
        mesh_face_triangles(m, f, 0, out);
        for (uint32_t i = 0; i < n - 2; i++, t++) {
            Tri3* q = &r->tris[t];
            q->va = m->loops[s + out[3 * i]];
            q->vb = m->loops[s + out[3 * i + 1]];
            q->vc = m->loops[s + out[3 * i + 2]];
            q->a = m->co[q->va], q->b = m->co[q->vb], q->c = m->co[q->vc];
            vec3 nn = v3_cross(v3_sub(q->b, q->a), v3_sub(q->c, q->a));
            float l = v3_len(nn);
            q->n = l > 1e-30f ? v3_scale(nn, 1.0f / l) : v3(0, 0, 1);
            q->face = f;
        }
        if (out != buf) free(out);
    }
    r->tri_count = T;
    // vertex pseudonormals: the face normals weighted by the corner angles
    for (uint32_t i = 0; i < T; i++) {
        Tri3* q = &r->tris[i];
        vec3 p[3] = { q->a, q->b, q->c };
        uint32_t v[3] = { q->va, q->vb, q->vc };
        for (int k = 0; k < 3; k++) {
            vec3 e1 = v3_norm(v3_sub(p[(k + 1) % 3], p[k])), e2 = v3_norm(v3_sub(p[(k + 2) % 3], p[k]));
            float ang = acosf(clampf(v3_dot(e1, e2), -1.0f, 1.0f));
            r->vpn[v[k]] = v3_add(r->vpn[v[k]], v3_scale(q->n, ang));
        }
    }
    // edge pseudonormals: the sum of the two faces' normals (by vertex pair)
    uint64_t* ek = malloc(sizeof *ek * 3 * (size_t)(T ? T : 1));
    uint32_t* ei = malloc(sizeof *ei * 3 * (size_t)(T ? T : 1));
    if (!ek || !ei) {
        free(ek), free(ei);
        return false;
    }
    uint32_t cap = 16;
    while (cap < 6 * T) cap *= 2;
    uint64_t* hk = malloc(sizeof *hk * cap);
    vec3* hn = malloc(sizeof *hn * cap);
    if (!hk || !hn) {
        free(ek), free(ei), free(hk), free(hn);
        return false;
    }
    for (uint32_t i = 0; i < cap; i++) hk[i] = UINT64_MAX;
    for (uint32_t i = 0; i < T; i++) {
        uint32_t v[3] = { r->tris[i].va, r->tris[i].vb, r->tris[i].vc };
        for (int k = 0; k < 3; k++) {
            uint32_t a = v[k], b = v[(k + 1) % 3];
            uint64_t key = a < b ? ((uint64_t)a << 32) | b : ((uint64_t)b << 32) | a;
            uint32_t s = hslot(key, cap);
            while (hk[s] != UINT64_MAX && hk[s] != key) s = (s + 1) & (cap - 1);
            if (hk[s] == UINT64_MAX) {
                hk[s] = key;
                hn[s] = v3(0, 0, 0);
            }
            hn[s] = v3_add(hn[s], r->tris[i].n);
            ek[3 * i + k] = key;
            ei[3 * i + k] = s;
        }
    }
    for (uint32_t i = 0; i < T; i++)
        for (int k = 0; k < 3; k++) r->tris[i].en[k] = v3_norm(hn[ei[3 * i + k]]);
    free(ek), free(ei), free(hk), free(hn);
    for (uint32_t v = 0; v < m->vert_count; v++) r->vpn[v] = v3_norm(r->vpn[v]);
    return true;
}

// The closest point of triangle q to p (Ericson's), with the feature's pseudonormal
static vec3 closest_tri(const Remesh* r, const Tri3* q, vec3 p, vec3* pn, float bary[3]) {
    vec3 a = q->a, b = q->b, c = q->c;
    vec3 ab = v3_sub(b, a), ac = v3_sub(c, a), ap = v3_sub(p, a);
    float d1 = v3_dot(ab, ap), d2 = v3_dot(ac, ap);
    if (d1 <= 0.0f && d2 <= 0.0f) {
        *pn = r->vpn[q->va];
        bary[0] = 1, bary[1] = bary[2] = 0;
        return a;
    }
    vec3 bp = v3_sub(p, b);
    float d3 = v3_dot(ab, bp), d4 = v3_dot(ac, bp);
    if (d3 >= 0.0f && d4 <= d3) {
        *pn = r->vpn[q->vb];
        bary[1] = 1, bary[0] = bary[2] = 0;
        return b;
    }
    float vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) {
        float v = d1 / (d1 - d3);
        *pn = q->en[0];
        bary[0] = 1 - v, bary[1] = v, bary[2] = 0;
        return v3_add(a, v3_scale(ab, v));
    }
    vec3 cp = v3_sub(p, c);
    float d5 = v3_dot(ab, cp), d6 = v3_dot(ac, cp);
    if (d6 >= 0.0f && d5 <= d6) {
        *pn = r->vpn[q->vc];
        bary[2] = 1, bary[0] = bary[1] = 0;
        return c;
    }
    float vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) {
        float w = d2 / (d2 - d6);
        *pn = q->en[2];
        bary[0] = 1 - w, bary[2] = w, bary[1] = 0;
        return v3_add(a, v3_scale(ac, w));
    }
    float va = d3 * d6 - d5 * d4;
    if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) {
        float w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
        *pn = q->en[1];
        bary[1] = 1 - w, bary[2] = w, bary[0] = 0;
        return v3_add(b, v3_scale(v3_sub(c, b), w));
    }
    float den = 1.0f / (va + vb + vc), v = vb * den, w = vc * den;
    *pn = q->n;
    bary[0] = 1 - v - w, bary[1] = v, bary[2] = w;
    return v3_add(a, v3_add(v3_scale(ab, v), v3_scale(ac, w)));
}

// --- the blocks each triangle reaches ---

typedef struct PairJob {
    Remesh* r;
    uint32_t* count; // per chunk
    uint64_t* pkey;
    uint32_t* ptri;
} PairJob;

static void tri_blocks(const Remesh* r, const Tri3* q, int* b0, int* b1) {
    vec3 mn = v3_min(v3_min(q->a, q->b), q->c), mx = v3_max(v3_max(q->a, q->b), q->c);
    for (int k = 0; k < 3; k++) {
        float lo = (v3_get(mn, k) - r->band - v3_get(r->origin, k)) / r->h, hi = (v3_get(mx, k) + r->band - v3_get(r->origin, k)) / r->h;
        int vlo = (int)floorf(lo), vhi = (int)ceilf(hi);
        if (vlo < 0) vlo = 0;
        int lim = k == 0 ? r->nx - 1 : (k == 1 ? r->ny - 1 : r->nz - 1);
        if (vhi > lim) vhi = lim;
        b0[k] = vlo / BS;
        b1[k] = vhi / BS;
    }
}

static void pair_count(void* arg, int c) {
    PairJob* j = arg;
    Remesh* r = j->r;
    uint32_t a = (uint32_t)c * CHUNK, b = a + CHUNK < r->tri_count ? a + CHUNK : r->tri_count, n = 0;
    for (uint32_t t = a; t < b; t++) {
        int b0[3], b1[3];
        tri_blocks(r, &r->tris[t], b0, b1);
        n += (uint32_t)((b1[0] - b0[0] + 1) * (b1[1] - b0[1] + 1) * (b1[2] - b0[2] + 1));
    }
    j->count[c] = n;
}

static void pair_fill(void* arg, int c) {
    PairJob* j = arg;
    Remesh* r = j->r;
    uint32_t a = (uint32_t)c * CHUNK, b = a + CHUNK < r->tri_count ? a + CHUNK : r->tri_count, o = j->count[c];
    for (uint32_t t = a; t < b; t++) {
        int b0[3], b1[3];
        tri_blocks(r, &r->tris[t], b0, b1);
        for (int x = b0[0]; x <= b1[0]; x++)
            for (int y = b0[1]; y <= b1[1]; y++)
                for (int z = b0[2]; z <= b1[2]; z++) {
                    j->pkey[o] = bkey(x, y, z);
                    j->ptri[o++] = t;
                }
    }
}

static int cmp_u64(const void* a, const void* b) {
    uint64_t x = *(const uint64_t*)a, y = *(const uint64_t*)b;
    return x < y ? -1 : (x > y);
}

// --- distances ---

static void block_dist(void* arg, int bi) {
    Remesh* r = arg;
    float* d = r->dist + (size_t)bi * BS3;
    uint32_t* nt = r->near_tri + (size_t)bi * BS3;
    float* ad = malloc(sizeof *ad * BS3); // |d| so far
    if (!ad) {
        tl_atomic_store(&r->fail, 1);
        return;
    }
    for (int i = 0; i < BS3; i++) d[i] = NAN, ad[i] = 1e30f, nt[i] = UINT32_MAX;
    uint64_t k = r->keys[bi];
    int bx = key_x(k) * BS, by = key_y(k) * BS, bz = key_z(k) * BS;
    float h = r->h, band = r->band;
    for (uint32_t q = r->bt_start[bi]; q < r->bt_start[bi + 1]; q++) {
        uint32_t t = r->bt[q];
        const Tri3* tr = &r->tris[t];
        vec3 mn = v3_min(v3_min(tr->a, tr->b), tr->c), mx = v3_max(v3_max(tr->a, tr->b), tr->c);
        int lo[3], hi[3];
        for (int a = 0; a < 3; a++) {
            int base = a == 0 ? bx : (a == 1 ? by : bz);
            lo[a] = (int)floorf((v3_get(mn, a) - band - v3_get(r->origin, a)) / h) - base;
            hi[a] = (int)ceilf((v3_get(mx, a) + band - v3_get(r->origin, a)) / h) - base;
            if (lo[a] < 0) lo[a] = 0;
            if (hi[a] > BS - 1) hi[a] = BS - 1;
        }
        for (int x = lo[0]; x <= hi[0]; x++)
            for (int y = lo[1]; y <= hi[1]; y++)
                for (int z = lo[2]; z <= hi[2]; z++) {
                    vec3 p = voxel_pos(r, bx + x, by + y, bz + z);
                    vec3 pn;
                    float bary[3];
                    vec3 cp = closest_tri(r, tr, p, &pn, bary);
                    vec3 dv = v3_sub(p, cp);
                    float l = v3_len(dv);
                    if (l > band) continue;
                    int i = x * BS * BS + y * BS + z;
                    if (l < ad[i] || (l == ad[i] && t < nt[i])) {
                        ad[i] = l;
                        d[i] = v3_dot(dv, pn) >= 0.0f ? l : -l;
                        nt[i] = t;
                    }
                }
    }
    free(ad);
}

// --- surface nets ---

// The 27 blocks around one (itself in the middle): a voxel or cell at local coordinates -BS..2BS-1 without hashing
typedef struct Nbr {
    uint32_t b[27];
} Nbr;

static void nbr_build(const Remesh* r, int bi, Nbr* n) {
    uint64_t k = r->keys[bi];
    int bx = key_x(k), by = key_y(k), bz = key_z(k);
    for (int dx = -1; dx <= 1; dx++)
        for (int dy = -1; dy <= 1; dy++)
            for (int dz = -1; dz <= 1; dz++) {
                int i = (dx + 1) * 9 + (dy + 1) * 3 + (dz + 1);
                n->b[i] = (dx | dy | dz) == 0 ? (uint32_t)bi
                          : (bx + dx < 0 || by + dy < 0 || bz + dz < 0) ? UINT32_MAX
                                                                        : block_of(r, bx + dx, by + dy, bz + dz);
            }
}

// The index (block * BS3 + local) of local coordinates around the block, UINT32_MAX when that block is missing
static inline size_t nbr_at(const Nbr* n, int x, int y, int z) {
    int ox = x < 0 ? 0 : (x < BS ? 1 : 2), oy = y < 0 ? 0 : (y < BS ? 1 : 2), oz = z < 0 ? 0 : (z < BS ? 1 : 2);
    uint32_t b = n->b[ox * 9 + oy * 3 + oz];
    if (b == UINT32_MAX) return (size_t)-1;
    x -= (ox - 1) * BS, y -= (oy - 1) * BS, z -= (oz - 1) * BS;
    return (size_t)b * BS3 + (size_t)(x * BS * BS + y * BS + z);
}

static const int CORNER[8][3] = { { 0, 0, 0 }, { 1, 0, 0 }, { 0, 1, 0 }, { 1, 1, 0 }, { 0, 0, 1 }, { 1, 0, 1 }, { 0, 1, 1 }, { 1, 1, 1 } };
static const int EDGE[12][2] = { { 0, 1 }, { 2, 3 }, { 4, 5 }, { 6, 7 }, { 0, 2 }, { 1, 3 }, { 4, 6 }, { 5, 7 }, { 0, 4 }, { 1, 5 }, { 2, 6 }, { 3, 7 } };

static inline float nbr_d(const Remesh* r, const Nbr* n, int x, int y, int z) {
    size_t i = nbr_at(n, x, y, z);
    return i == (size_t)-1 ? NAN : r->dist[i];
}

// The vertex of the cell at local (x, y, z) (global gx, gy, gz) when the surface crosses it: the mean of its edges'
// crossings
static bool cell_vertex(const Remesh* r, const Nbr* nb, int x, int y, int z, int gx, int gy, int gz, vec3* out) {
    float d[8];
    int neg = 0;
    for (int c = 0; c < 8; c++) {
        d[c] = nbr_d(r, nb, x + CORNER[c][0], y + CORNER[c][1], z + CORNER[c][2]);
        if (d[c] != d[c]) return false; // unknown corner: the surface doesn't cross here
        neg += d[c] < 0.0f;
    }
    if (neg == 0 || neg == 8) return false;
    if (!out) return true;
    vec3 s = v3(0, 0, 0);
    int n = 0;
    for (int e = 0; e < 12; e++) {
        float a = d[EDGE[e][0]], b = d[EDGE[e][1]];
        if ((a < 0.0f) == (b < 0.0f)) continue;
        float t = a / (a - b);
        const int* ca = CORNER[EDGE[e][0]];
        const int* cb = CORNER[EDGE[e][1]];
        s = v3_add(s, v3((float)ca[0] + ((float)cb[0] - (float)ca[0]) * t, (float)ca[1] + ((float)cb[1] - (float)ca[1]) * t,
                         (float)ca[2] + ((float)cb[2] - (float)ca[2]) * t));
        n++;
    }
    s = v3_scale(s, 1.0f / (float)n);
    *out = v3(r->origin.x + ((float)gx + s.x) * r->h, r->origin.y + ((float)gy + s.y) * r->h, r->origin.z + ((float)gz + s.z) * r->h);
    return true;
}

static void cells_count(void* arg, int bi) {
    Remesh* r = arg;
    Nbr nb;
    nbr_build(r, bi, &nb);
    uint32_t n = 0;
    int32_t* cv = r->cell_vert + (size_t)bi * BS3;
    for (int x = 0; x < BS; x++)
        for (int y = 0; y < BS; y++)
            for (int z = 0; z < BS; z++) {
                bool has = cell_vertex(r, &nb, x, y, z, 0, 0, 0, NULL);
                cv[x * BS * BS + y * BS + z] = has ? 1 : -1;
                n += has;
            }
    r->bv_count[bi] = n;
}

static void cells_fill(void* arg, int bi) {
    Remesh* r = arg;
    Nbr nb;
    nbr_build(r, bi, &nb);
    uint64_t k = r->keys[bi];
    int bx = key_x(k) * BS, by = key_y(k) * BS, bz = key_z(k) * BS;
    uint32_t o = r->bv_count[bi];
    int32_t* cv = r->cell_vert + (size_t)bi * BS3;
    for (int x = 0; x < BS; x++)
        for (int y = 0; y < BS; y++)
            for (int z = 0; z < BS; z++) {
                int i = x * BS * BS + y * BS + z;
                if (cv[i] < 0) continue;
                cell_vertex(r, &nb, x, y, z, bx + x, by + y, bz + z, &r->out_co[o]);
                cv[i] = (int32_t)o++;
            }
}

// A crossed grid edge from local voxel (x, y, z) along axis gives the quad of the 4 cells around it, wound by the
// sign (all quads the same way around their edge's axis; the volume fixes the overall side later).
static int edge_quad(const Remesh* r, const Nbr* nb, int x, int y, int z, int axis, uint32_t q[4]) {
    float a = nbr_d(r, nb, x, y, z);
    float b = nbr_d(r, nb, x + (axis == 0), y + (axis == 1), z + (axis == 2));
    if (a != a || b != b || (a < 0.0f) == (b < 0.0f)) return 0;
    int u = (axis + 1) % 3, v = (axis + 2) % 3;
    static const int off[4][2] = { { 0, 0 }, { -1, 0 }, { -1, -1 }, { 0, -1 } };
    int32_t c[4];
    for (int i = 0; i < 4; i++) {
        int p[3] = { x, y, z };
        p[u] += off[i][0];
        p[v] += off[i][1];
        size_t at = nbr_at(nb, p[0], p[1], p[2]);
        if (at == (size_t)-1) return 0;
        c[i] = r->cell_vert[at];
        if (c[i] < 0) return 0;
    }
    if (a < 0.0f) {
        q[0] = (uint32_t)c[0], q[1] = (uint32_t)c[1], q[2] = (uint32_t)c[2], q[3] = (uint32_t)c[3];
    } else {
        q[0] = (uint32_t)c[0], q[1] = (uint32_t)c[3], q[2] = (uint32_t)c[2], q[3] = (uint32_t)c[1];
    }
    return 1;
}

static void quads_count(void* arg, int bi) {
    Remesh* r = arg;
    Nbr nb;
    nbr_build(r, bi, &nb);
    uint32_t n = 0, q[4];
    for (int x = 0; x < BS; x++)
        for (int y = 0; y < BS; y++)
            for (int z = 0; z < BS; z++)
                for (int a = 0; a < 3; a++) n += (uint32_t)edge_quad(r, &nb, x, y, z, a, q);
    r->bq_count[bi] = n;
}

static void quads_fill(void* arg, int bi) {
    Remesh* r = arg;
    Nbr nb;
    nbr_build(r, bi, &nb);
    uint32_t o = r->bq_count[bi];
    for (int x = 0; x < BS; x++)
        for (int y = 0; y < BS; y++)
            for (int z = 0; z < BS; z++)
                for (int a = 0; a < 3; a++)
                    if (edge_quad(r, &nb, x, y, z, a, r->out_quad[o])) o++;
}

// The quad's winding against the axis convention: the right-handed (x, y, z) cells give the orientation; fix by
// comparing with the gradient at its center (once for all: flip all when they point inward).
static double mesh_volume(const vec3* co, const uint32_t (*quads)[4], uint32_t n) {
    double v = 0.0;
    for (uint32_t i = 0; i < n; i++) {
        vec3 a = co[quads[i][0]], b = co[quads[i][1]], c = co[quads[i][2]], d = co[quads[i][3]];
        v += v3_dot(a, v3_cross(b, c)) + v3_dot(a, v3_cross(c, d));
    }
    return v / 6.0;
}

double sculpt_voxel_estimate(const Mesh* m, float voxel_size) {
    if (voxel_size <= 0.0f) return 1e30;
    vec3 d = v3_sub(m->bmax, m->bmin);
    return ((double)d.x / voxel_size + 4.0) * ((double)d.y / voxel_size + 4.0) * ((double)d.z / voxel_size + 4.0);
}

typedef struct Reproj {
    Remesh* r;
    const float* mask;
    const int32_t* fs;
    float* out_mask;
    uint32_t* vtri;  // per new vertex: the nearest old triangle
} Reproj;

#define REPROJ_CHUNK 512

// The nearest triangle the distance field found for a voxel (UINT32_MAX outside the band)
static inline uint32_t voxel_tri(const Remesh* r, int x, int y, int z) {
    if (x < 0 || y < 0 || z < 0) return UINT32_MAX;
    int bx = x / BS, by = y / BS, bz = z / BS;
    uint32_t b = block_of(r, bx, by, bz);
    if (b == UINT32_MAX) return UINT32_MAX;
    return r->near_tri[(size_t)b * BS3 + (size_t)((x - bx * BS) * BS * BS + (y - by * BS) * BS + (z - bz * BS))];
}

// The nearest old triangle of a new vertex: among the nearest triangles of the voxels around its cell (the distance
// field's), or, without any, among the triangles of its block
static void reproj_chunk(void* arg, int c) {
    Reproj* j = arg;
    Remesh* r = j->r;
    uint32_t a = (uint32_t)c * REPROJ_CHUNK, b = a + REPROJ_CHUNK < r->vcount ? a + REPROJ_CHUNK : r->vcount;
    for (uint32_t v = a; v < b; v++) {
        vec3 p = r->out_co[v];
        int x = (int)floorf((p.x - r->origin.x) / r->h), y = (int)floorf((p.y - r->origin.y) / r->h), z = (int)floorf((p.z - r->origin.z) / r->h);
        uint32_t best = UINT32_MAX;
        float bd = 1e30f, bb[3] = { 1, 0, 0 };
        uint32_t cand[64];
        int nc = 0;
        for (int dx = -1; dx <= 2; dx++)
            for (int dy = -1; dy <= 2; dy++)
                for (int dz = -1; dz <= 2; dz++) {
                    uint32_t t = voxel_tri(r, x + dx, y + dy, z + dz);
                    bool seen = t == UINT32_MAX;
                    for (int k = 0; k < nc && !seen; k++) seen = cand[k] == t;
                    if (!seen) cand[nc++] = t;
                }
        for (int k = 0; k < nc; k++) {
            uint32_t t = cand[k];
            vec3 pn;
            float bary[3];
            vec3 cp = closest_tri(r, &r->tris[t], p, &pn, bary);
            vec3 d = v3_sub(p, cp);
            float l = v3_dot(d, d);
            if (l < bd || (l == bd && t < best)) bd = l, best = t, bb[0] = bary[0], bb[1] = bary[1], bb[2] = bary[2];
        }
        uint32_t bi = nc ? UINT32_MAX : block_of(r, x / BS, y / BS, z / BS);
        if (bi != UINT32_MAX)
            for (uint32_t q = r->bt_start[bi]; q < r->bt_start[bi + 1]; q++) {
                uint32_t t = r->bt[q];
                vec3 pn;
                float bary[3];
                vec3 cp = closest_tri(r, &r->tris[t], p, &pn, bary);
                vec3 d = v3_sub(p, cp);
                float l = v3_dot(d, d);
                if (l < bd || (l == bd && t < best)) bd = l, best = t, bb[0] = bary[0], bb[1] = bary[1], bb[2] = bary[2];
            }
        j->vtri[v] = best;
        if (j->out_mask) {
            float mv = 0.0f;
            if (best != UINT32_MAX && j->mask) {
                const Tri3* t = &r->tris[best];
                mv = bb[0] * j->mask[t->va] + bb[1] * j->mask[t->vb] + bb[2] * j->mask[t->vc];
            }
            j->out_mask[v] = mv;
        }
    }
}

static void remesh_free(Remesh* r) {
    free(r->tris), free(r->vpn), free(r->keys), free(r->bt_start), free(r->bt), free(r->dist), free(r->near_tri);
    free(r->hkeys), free(r->hvals), free(r->cell_vert), free(r->bv_count), free(r->bq_count), free(r->out_co), free(r->out_quad);
}

bool sculpt_voxel_remesh(Mesh* m, float voxel_size, bool preserve_volume, bool keep_mask, bool keep_fsets, char* err,
                         int err_cap) {
    if (err && err_cap) err[0] = '\0';
    if (!m || !m->face_count) return false;
    if (m->sk) {
        snprintf(err, (size_t)err_cap, "%s", TR("Remova as shape keys antes do remesh"));
        return false;
    }
    if (m->sd && m->sd->mr) {
        snprintf(err, (size_t)err_cap, "%s", TR("Aplique ou remova o multires antes do remesh"));
        return false;
    }
    if (voxel_size <= 0.0f) return false;
    Remesh r;
    memset(&r, 0, sizeof r);
    r.m = m;
    rprof(NULL);
    r.h = voxel_size;
    r.band = voxel_size * 1.75f; // a crossed edge's ends are within one voxel diagonal of the surface
    vec3 mn = m->co[0], mx = m->co[0];
    for (uint32_t v = 1; v < m->vert_count; v++) mn = v3_min(mn, m->co[v]), mx = v3_max(mx, m->co[v]);
    r.origin = v3_sub(mn, v3(3 * r.h, 3 * r.h, 3 * r.h));
    vec3 size = v3_sub(mx, r.origin);
    double nx = size.x / r.h + 4, ny = size.y / r.h + 4, nz = size.z / r.h + 4;
    if (nx > 1.6e6 || ny > 1.6e6 || nz > 1.6e6) {
        snprintf(err, (size_t)err_cap, "%s", TR("Tamanho do voxel pequeno demais para este objeto"));
        return false;
    }
    r.nx = (int)nx, r.ny = (int)ny, r.nz = (int)nz;
    bool ok = build_tris(&r);
    // pairs (block, triangle), then the blocks sorted by key and their triangles
    int tchunks = (int)((r.tri_count + CHUNK - 1) / CHUNK);
    PairJob pj = { &r, calloc((size_t)(tchunks ? tchunks : 1) + 1, sizeof(uint32_t)), NULL, NULL };
    uint64_t total = 0;
    if (ok && pj.count) {
        if (tchunks > 1) tl_parallel_for(tchunks, pair_count, &pj);
        else if (tchunks) pair_count(&pj, 0);
        for (int c = 0; c < tchunks; c++) {
            uint32_t n = pj.count[c];
            pj.count[c] = (uint32_t)total;
            total += n;
        }
        if (total > 0x7fffffffu) {
            snprintf(err, (size_t)err_cap, "%s", TR("Tamanho do voxel pequeno demais para este objeto"));
            ok = false;
        }
    } else {
        ok = false;
    }
    if (ok) {
        pj.pkey = malloc(sizeof *pj.pkey * (total ? total : 1));
        pj.ptri = malloc(sizeof *pj.ptri * (total ? total : 1));
        ok = pj.pkey && pj.ptri;
    }
    if (ok) {
        if (tchunks > 1) tl_parallel_for(tchunks, pair_fill, &pj);
        else if (tchunks) pair_fill(&pj, 0);
        // the unique keys: a hash, then sorted (the block order is the keys' order: deterministic)
        uint32_t nb = 0;
        ok = hash_init(&r, 4096);
        for (uint64_t i = 0; ok && i < total; i++) {
            uint64_t k = pj.pkey[i];
            uint32_t s = hslot(k, r.hcap);
            while (r.hkeys[s] != UINT64_MAX && r.hkeys[s] != k) s = (s + 1) & (r.hcap - 1);
            if (r.hkeys[s] == UINT64_MAX) {
                r.hkeys[s] = k;
                nb++;
                if (nb * 2 > r.hcap) ok = hash_grow(&r);
            }
        }
        if (ok) {
            r.keys = malloc(sizeof *r.keys * (nb ? nb : 1));
            ok = r.keys != NULL;
        }
        if (ok) {
            uint32_t n = 0;
            for (uint32_t i = 0; i < r.hcap; i++)
                if (r.hkeys[i] != UINT64_MAX) r.keys[n++] = r.hkeys[i];
            qsort(r.keys, nb, sizeof *r.keys, cmp_u64);
            r.block_count = nb;
            for (uint32_t b = 0; b < nb; b++) {
                uint32_t s = hslot(r.keys[b], r.hcap);
                while (r.hkeys[s] != r.keys[b]) s = (s + 1) & (r.hcap - 1);
                r.hvals[s] = b;
            }
            // the triangles of each block (counting sort by block)
            r.bt_start = calloc((size_t)nb + 1, sizeof *r.bt_start);
            r.bt = malloc(sizeof *r.bt * (total ? total : 1));
            ok = r.bt_start && r.bt;
            for (uint64_t i = 0; ok && i < total; i++) r.bt_start[block_of(&r, key_x(pj.pkey[i]), key_y(pj.pkey[i]), key_z(pj.pkey[i])) + 1]++;
            for (uint32_t b = 0; ok && b < nb; b++) r.bt_start[b + 1] += r.bt_start[b];
            uint32_t* fill = ok ? malloc(sizeof *fill * (nb ? nb : 1)) : NULL;
            if (fill) {
                memcpy(fill, r.bt_start, sizeof *fill * nb);
                for (uint64_t i = 0; i < total; i++) {
                    uint32_t b = block_of(&r, key_x(pj.pkey[i]), key_y(pj.pkey[i]), key_z(pj.pkey[i]));
                    r.bt[fill[b]++] = pj.ptri[i];
                }
                free(fill);
            } else {
                ok = false;
            }
        }
    }
    free(pj.count), free(pj.pkey), free(pj.ptri);
    rprof("pares e blocos");
    task_step(0.25f);
    // distances
    if (ok) {
        r.dist = malloc(sizeof *r.dist * (size_t)r.block_count * BS3);
        r.near_tri = malloc(sizeof *r.near_tri * (size_t)r.block_count * BS3);
        ok = r.dist && r.near_tri;
        if (!ok) snprintf(err, (size_t)err_cap, "%s", TR("Memória insuficiente"));
    }
    if (ok) {
        if (r.block_count > 1) tl_parallel_for((int)r.block_count, block_dist, &r);
        else if (r.block_count) block_dist(&r, 0);
        ok = !r.fail;
    }
    rprof("distâncias");
    task_step(0.55f);
    // the cells' vertices, then the quads
    if (ok) {
        r.cell_vert = malloc(sizeof *r.cell_vert * (size_t)r.block_count * BS3);
        r.bv_count = malloc(sizeof *r.bv_count * ((size_t)r.block_count + 1));
        r.bq_count = malloc(sizeof *r.bq_count * ((size_t)r.block_count + 1));
        ok = r.cell_vert && r.bv_count && r.bq_count;
    }
    if (ok) {
        int nb = (int)r.block_count;
        if (nb > 1) tl_parallel_for(nb, cells_count, &r);
        else if (nb) cells_count(&r, 0);
        uint64_t vt = 0;
        for (int b = 0; b < nb; b++) {
            uint32_t n = r.bv_count[b];
            r.bv_count[b] = (uint32_t)vt;
            vt += n;
        }
        r.vcount = (uint32_t)vt;
        r.out_co = malloc(sizeof *r.out_co * (vt ? vt : 1));
        ok = r.out_co && vt < 0x7fffffffu;
        if (ok) {
            if (nb > 1) tl_parallel_for(nb, cells_fill, &r);
            else if (nb) cells_fill(&r, 0);
            if (nb > 1) tl_parallel_for(nb, quads_count, &r);
            else if (nb) quads_count(&r, 0);
            uint64_t qt = 0;
            for (int b = 0; b < nb; b++) {
                uint32_t n = r.bq_count[b];
                r.bq_count[b] = (uint32_t)qt;
                qt += n;
            }
            r.qcount = (uint32_t)qt;
            r.out_quad = malloc(sizeof *r.out_quad * (qt ? qt : 1));
            ok = r.out_quad != NULL && qt < 0x3fffffffu;
            if (ok) {
                if (nb > 1) tl_parallel_for(nb, quads_fill, &r);
                else if (nb) quads_fill(&r, 0);
            }
        }
    }
    rprof("surface nets");
    task_step(0.8f);
    if (ok && (r.qcount == 0 || r.vcount == 0)) {
        snprintf(err, (size_t)err_cap, "%s", TR("O remesh não gerou nenhuma face (tamanho do voxel grande demais?)"));
        ok = false;
    }
    if (!ok) {
        if (err && !err[0]) snprintf(err, (size_t)err_cap, "%s", TR("Memória insuficiente"));
        remesh_free(&r);
        return false;
    }
    // winding: outward (the volume positive)
    double vol_new = mesh_volume(r.out_co, (const uint32_t(*)[4])r.out_quad, r.qcount);
    if (vol_new < 0.0) {
        for (uint32_t i = 0; i < r.qcount; i++) {
            uint32_t t = r.out_quad[i][1];
            r.out_quad[i][1] = r.out_quad[i][3];
            r.out_quad[i][3] = t;
        }
        vol_new = -vol_new;
    }
    if (preserve_volume) {
        double vol_old = 0.0;
        for (uint32_t t = 0; t < r.tri_count; t++) vol_old += v3_dot(r.tris[t].a, v3_cross(r.tris[t].b, r.tris[t].c));
        vol_old = fabs(vol_old / 6.0);
        if (vol_new > 1e-30 && vol_old > 1e-30) {
            float s = (float)cbrt(vol_old / vol_new);
            vec3 cen = v3(0, 0, 0);
            for (uint32_t v = 0; v < r.vcount; v++) cen = v3_add(cen, r.out_co[v]);
            cen = v3_scale(cen, 1.0f / (float)r.vcount);
            for (uint32_t v = 0; v < r.vcount; v++) r.out_co[v] = v3_add(cen, v3_scale(v3_sub(r.out_co[v], cen), s));
        }
    }
    // the new mesh: the attributes from the nearest old triangle
    Reproj rj = { &r, keep_mask ? sculpt_mask(m) : NULL, keep_fsets ? sculpt_fsets(m) : NULL, NULL,
                  malloc(sizeof(uint32_t) * (r.vcount ? r.vcount : 1)) };
    if (rj.mask) rj.out_mask = malloc(sizeof(float) * r.vcount);
    int vchunks = (int)((r.vcount + REPROJ_CHUNK - 1) / REPROJ_CHUNK);
    if (rj.vtri) {
        if (vchunks > 1) tl_parallel_for(vchunks, reproj_chunk, &rj);
        else reproj_chunk(&rj, 0);
    }
    Mesh out;
    mesh_reset(&out);
    uint32_t V = r.vcount, Q = r.qcount;
    out.co = r.out_co;
    r.out_co = NULL;
    out.vert_count = out.vert_cap = V;
    out.vsel = calloc(V, sizeof *out.vsel);
    out.loops = malloc(sizeof *out.loops * 4 * (size_t)Q);
    out.uv = calloc(4 * (size_t)Q, sizeof *out.uv);
    out.lflag = calloc(4 * (size_t)Q, 1);
    out.face_start = malloc(sizeof *out.face_start * Q);
    out.face_size = malloc(sizeof *out.face_size * Q);
    out.face_mat = calloc(Q, sizeof *out.face_mat);
    out.face_pick = calloc(Q, sizeof *out.face_pick);
    out.fflag = calloc(Q, 1);
    if (!out.vsel || !out.loops || !out.uv || !out.lflag || !out.face_start || !out.face_size || !out.face_mat ||
        !out.face_pick || !out.fflag) {
        mesh_free(&out);
        free(rj.vtri), free(rj.out_mask);
        remesh_free(&r);
        snprintf(err, (size_t)err_cap, "%s", TR("Memória insuficiente"));
        return false;
    }
    out.loop_count = out.loop_cap = 4 * Q;
    out.face_count = out.face_cap = Q;
    uint32_t smooth = 0;
    for (uint32_t f = 0; f < m->face_count; f++) smooth += mesh_face_smooth(m, f);
    bool sm = smooth * 2 > m->face_count;
    const int32_t* ofs = rj.fs;
    int32_t* nfs = ofs ? malloc(sizeof *nfs * Q) : NULL;
    for (uint32_t q = 0; q < Q; q++) {
        memcpy(out.loops + 4 * (size_t)q, r.out_quad[q], sizeof(uint32_t) * 4);
        out.face_start[q] = 4 * q;
        out.face_size[q] = 4;
        uint32_t t = rj.vtri ? rj.vtri[r.out_quad[q][0]] : UINT32_MAX;
        uint32_t of = t != UINT32_MAX ? r.tris[t].face : 0;
        out.face_mat[q] = m->face_mat ? m->face_mat[of] : 0;
        out.fflag[q] = sm ? MESH_FACE_SMOOTH : 0;
        if (nfs) nfs[q] = ofs[of];
    }
    out.auto_smooth = m->auto_smooth;
    out.auto_smooth_angle = m->auto_smooth_angle;
    out.no_uv = true; // the remesh has no UVs (Blender's neither)
    memcpy(out.uv_name, m->uv_name, sizeof out.uv_name);
    mesh_rebuild(&out);
    // keep the settings and the carried data
    MeshSculptData keep = m->sd ? *m->sd : (MeshSculptData){ 0 };
    bool had = m->sd != NULL;
    float* nmask = rj.out_mask;
    rj.out_mask = NULL;
    mesh_replace_geometry(m, &out);
    mesh_free(&out);
    MeshSculptData* sd = sculpt_data_get(m);
    if (sd) {
        if (had) {
            sd->voxel_size = keep.voxel_size;
            sd->voxel_adaptivity = keep.voxel_adaptivity;
            sd->fset_seed = keep.fset_seed;
            sd->fset_default = keep.fset_default;
            sd->remesh_fix_poles = keep.remesh_fix_poles;
            sd->remesh_preserve_volume = keep.remesh_preserve_volume;
            sd->remesh_preserve_mask = keep.remesh_preserve_mask;
            sd->remesh_preserve_fsets = keep.remesh_preserve_fsets;
        }
        if (nmask) {
            free(sd->mask);
            sd->mask = nmask;
            sd->mask_n = sd->mask_cap = V;
            nmask = NULL;
        }
        if (nfs) {
            free(sd->fset);
            sd->fset = nfs;
            sd->fset_n = sd->fset_cap = Q;
            nfs = NULL;
        }
        sd->revision++;
    }
    free(nmask);
    free(nfs);
    free(rj.vtri);
    remesh_free(&r);
    rprof("reprojetar e trocar a malha");
    task_step(1.0f);
    return true;
}

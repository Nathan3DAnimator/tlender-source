// The MLS-MPM substeps on the CPU (the GPU runs the same kernel: shaders/granular.comp). Per substep:
//   1. blocks: every particle's stencil (3x3x3 nodes from floor(x - 0.5)) touches at most 2x2x2 grid blocks of 4^3
//      nodes: they are put in a hash table (open addressing, compare-and-swap), a slot each;
//   2. P2G: each particle adds mass and momentum (with the MLS-MPM stress term) to its 27 nodes as fixed-point
//      integers (atomic adds: the sum is the same in any order, so the result doesn't depend on the threads);
//   3. the grid update: velocity, gravity and fields, the bed and the colliders (kernel/granular_kernel.h);
//   4. G2P: velocity and affine matrix back, advection, the deformation gradient and the plastic projection.
#include "granular_internal.h"

#include <stdlib.h>
#include <string.h>

#include "platform.h"

#define CHUNK 1024

void gmpm_cpu_free(GranularGridCpu* g) {
    free(g->keys);
    free(g->slot_of);
    free(g->slot_key);
    free(g->nodes);
    free(g->fb_part);
    memset(g, 0, sizeof *g);
}

static bool grid_ensure(GranularGridCpu* g, int blocks) {
    int cap = 1024;
    while (cap < blocks * 2) cap *= 2;
    if (cap <= g->cap && blocks <= g->slot_cap) return true;
    if (cap < g->cap) cap = g->cap;
    int slot_cap = cap / 2;
    gmpm_cpu_free(g);
    g->keys = malloc(sizeof(uint32_t) * (size_t)cap);
    g->slot_of = malloc(sizeof(int32_t) * (size_t)cap);
    g->slot_key = malloc(sizeof(uint32_t) * (size_t)slot_cap);
    g->nodes = malloc(sizeof(int32_t) * 4 * GK_BLOCK_NODES * (size_t)slot_cap);
    if (!g->keys || !g->slot_of || !g->slot_key || !g->nodes) {
        gmpm_cpu_free(g);
        return false;
    }
    g->cap = cap;
    g->slot_cap = slot_cap;
    return true;
}

// The slot of a block, inserting it (-1: the table is full or the block is out of range)
static int grid_slot(GranularGridCpu* g, int bx, int by, int bz, bool insert) {
    if (!gk_block_valid(bx, by, bz)) return -1;
    uint32_t key = gk_block_key(bx, by, bz);
    uint32_t mask = (uint32_t)g->cap - 1u, h = gk_hash(key) & mask;
    volatile int32_t* keys = (volatile int32_t*)g->keys;
    volatile int32_t* slot_of = (volatile int32_t*)g->slot_of;
    for (int probe = 0; probe < g->cap; probe++) {
        uint32_t k = (uint32_t)tl_atomic_load(&keys[h]);
        if (k == key) {
            int32_t s;
            while ((s = tl_atomic_load(&slot_of[h])) == -1) { // being inserted by another thread
            }
            return s;
        }
        if (k == GK_KEY_EMPTY) {
            if (!insert) return -1;
            if (tl_atomic_cas(&keys[h], (int32_t)GK_KEY_EMPTY, (int32_t)key)) {
                int s = tl_atomic_add(&g->slots, 1) - 1;
                if (s >= g->slot_cap) {
                    g->full = true;
                    s = -2;
                } else {
                    g->slot_key[s] = key;
                }
                tl_atomic_store(&slot_of[h], s);
                return s;
            }
            probe--; // somebody else took it: look at this entry again
            continue;
        }
        h = (h + 1u) & mask;
    }
    g->full = true;
    return -2;
}

typedef struct MpmJob {
    GranularDomain* d;
    float dt;
    float t;  // the substep's end within the frame (colliders)
} MpmJob;

static inline vec3 grid_pos(const GranularDomain* d, const float* p) {
    float inv = 1.0f / d->cell;
    return v3((p[0] - d->origin.x) * inv, (p[1] - d->origin.y) * inv, (p[2] - d->zmin) * inv);
}

static void blocks_chunk(void* arg, int k) {
    MpmJob* jb = arg;
    GranularDomain* d = jb->d;
    int a = k * CHUNK, b = a + CHUNK < d->count ? a + CHUNK : d->count;
    for (int i = a; i < b; i++) {
        vec3 xg = grid_pos(d, d->p + (size_t)i * GKP_FLOATS);
        int bx = (int)floorf(xg.x - 0.5f), by = (int)floorf(xg.y - 0.5f), bz = (int)floorf(xg.z - 0.5f);
        int x0 = bx >> 2, x1 = (bx + 2) >> 2, y0 = by >> 2, y1 = (by + 2) >> 2, z0 = bz >> 2, z1 = (bz + 2) >> 2;
        for (int zz = z0; zz <= z1; zz++)
            for (int yy = y0; yy <= y1; yy++)
                for (int xx = x0; xx <= x1; xx++) grid_slot(&d->grid, xx, yy, zz, true);
    }
}

static void clear_slots(void* arg, int k) {
    MpmJob* jb = arg;
    GranularGridCpu* g = &jb->d->grid;
    int a = k * 64, b = a + 64 < g->slots ? a + 64 : g->slots;
    if (b > a) memset(g->nodes + (size_t)a * GK_BLOCK_NODES * 4, 0, sizeof(int32_t) * 4 * GK_BLOCK_NODES * (size_t)(b - a));
}

static GMat3 load_m9(const float* m) { return gm3(v3(m[0], m[1], m[2]), v3(m[3], m[4], m[5]), v3(m[6], m[7], m[8])); }
static void store_m9(float* m, GMat3 a) {
    m[0] = a.r0.x, m[1] = a.r0.y, m[2] = a.r0.z;
    m[3] = a.r1.x, m[4] = a.r1.y, m[5] = a.r1.z;
    m[6] = a.r2.x, m[7] = a.r2.y, m[8] = a.r2.z;
}

static void p2g_chunk(void* arg, int k) {
    MpmJob* jb = arg;
    GranularDomain* d = jb->d;
    GranularGridCpu* g = &d->grid;
    const float* w = d->world;
    float inv_dx = w[GKW_INV_DX], dx = w[GKW_DX], inv_rho = w[GKW_INV_RHO];
    int a = k * CHUNK, b = a + CHUNK < d->count ? a + CHUNK : d->count;
    for (int i = a; i < b; i++) {
        const float* p = d->p + (size_t)i * GKP_FLOATS;
        vec3 xg = grid_pos(d, p);
        GKWeights wt = gk_weights(xg);
        int bx = (int)floorf(xg.x - 0.5f), by = (int)floorf(xg.y - 0.5f), bz = (int)floorf(xg.z - 0.5f);
        int slots[8];
        int x0 = bx >> 2, y0 = by >> 2, z0 = bz >> 2;
        for (int q = 0; q < 8; q++)
            slots[q] = grid_slot(g, x0 + (q & 1), y0 + ((q >> 1) & 1), z0 + (q >> 2), false);
        float mf = p[GKP_X + 3];
        vec3 v = v3(p[GKP_V], p[GKP_V + 1], p[GKP_V + 2]);
        GMat3 tau = gk_tau(v3(p[GKP_TAU], p[GKP_TAU + 1], p[GKP_TAU + 2]), v3(p[GKP_TAU + 3], p[GKP_TAU + 4], p[GKP_TAU + 5]));
        GMat3 aff = gk_affine(load_m9(p + GKP_C), tau, jb->dt, inv_dx, inv_rho);
        for (int kk = 0; kk < 3; kk++)
            for (int jj = 0; jj < 3; jj++)
                for (int ii = 0; ii < 3; ii++) {
                    int nx = bx + ii, ny = by + jj, nz = bz + kk;
                    int q = ((nx >> 2) - x0) | (((ny >> 2) - y0) << 1) | (((nz >> 2) - z0) << 2);
                    int s = slots[q];
                    if (s < 0) continue;
                    float wgt = gk_w(wt, ii, jj, kk) * mf;
                    vec3 dpos = v3(((float)ii - wt.fx.x) * dx, ((float)jj - wt.fx.y) * dx, ((float)kk - wt.fx.z) * dx);
                    vec3 mom = v3_add(v, gm3_mulv(aff, dpos));
                    float l = v3_len(mom);
                    if (l > 150.0f) mom = v3_scale(mom, 150.0f / l);
                    int local = (nx & 3) | ((ny & 3) << 2) | ((nz & 3) << 4);
                    volatile int32_t* node = (volatile int32_t*)(g->nodes + ((size_t)s * GK_BLOCK_NODES + local) * 4);
                    tl_atomic_add(&node[0], gk_fix(wgt, GK_FIX_M));
                    tl_atomic_add(&node[1], gk_fix(wgt * mom.x, GK_FIX_P));
                    tl_atomic_add(&node[2], gk_fix(wgt * mom.y, GK_FIX_P));
                    tl_atomic_add(&node[3], gk_fix(wgt * mom.z, GK_FIX_P));
                }
    }
}

static void update_slots(void* arg, int k) {
    MpmJob* jb = arg;
    GranularDomain* d = jb->d;
    GranularGridCpu* g = &d->grid;
    const float* w = d->world;
    int a = k * 16, b = a + 16 < g->slots ? a + 16 : g->slots;
    float dx = w[GKW_DX];
    vec3 o = v3(w[GKW_ORIGIN], w[GKW_ORIGIN + 1], w[GKW_ORIGIN + 2]);
    int64_t* fb = d->fb_count && g->fb_part ? g->fb_part + (size_t)k * GK_FB_MAX * GK_FB_SUMS : NULL;
    if (fb) memset(fb, 0, sizeof(int64_t) * GK_FB_MAX * GK_FB_SUMS);
    for (int s = a; s < b; s++) {
        uint32_t key = g->slot_key[s];
        int bx = (int)(key & 2047u), by = (int)((key >> 11) & 2047u), bz = (int)(key >> 22);
        for (int n = 0; n < GK_BLOCK_NODES; n++) {
            int32_t* node = g->nodes + ((size_t)s * GK_BLOCK_NODES + n) * 4;
            if (node[0] <= 0) {
                node[1] = node[2] = node[3] = 0;
                continue;
            }
            float m = (float)node[0] / GK_FIX_M;
            vec3 mom = v3((float)node[1] / GK_FIX_P, (float)node[2] / GK_FIX_P, (float)node[3] / GK_FIX_P);
            int lx = n & 3, ly = (n >> 2) & 3, lz = n >> 4;
            vec3 pw = v3(o.x + (float)(bx * 4 + lx) * dx, o.y + (float)(by * 4 + ly) * dx, o.z + (float)(bz * 4 + lz) * dx);
            GKNode u = gk_node_update(w, mom, m, pw, jb->dt, jb->t);
            vec3 v = u.v;
            if (fb && u.fb >= 0)
                for (int q = 0; q < GK_FB_SUMS; q++) fb[u.fb * GK_FB_SUMS + q] += gk_fb_value(w, pw, m, u.dv, q);
            memcpy(&node[1], &v.x, 4);
            memcpy(&node[2], &v.y, 4);
            memcpy(&node[3], &v.z, 4);
        }
    }
}

static void g2p_chunk(void* arg, int k) {
    MpmJob* jb = arg;
    GranularDomain* d = jb->d;
    GranularGridCpu* g = &d->grid;
    const float* w = d->world;
    float inv_dx = w[GKW_INV_DX], dx = w[GKW_DX];
    GKMat mat = gk_material(w);
    int a = k * CHUNK, b = a + CHUNK < d->count ? a + CHUNK : d->count;
    for (int i = a; i < b; i++) {
        float* p = d->p + (size_t)i * GKP_FLOATS;
        vec3 xg = grid_pos(d, p);
        GKWeights wt = gk_weights(xg);
        int bx = (int)floorf(xg.x - 0.5f), by = (int)floorf(xg.y - 0.5f), bz = (int)floorf(xg.z - 0.5f);
        int slots[8];
        int x0 = bx >> 2, y0 = by >> 2, z0 = bz >> 2;
        for (int q = 0; q < 8; q++)
            slots[q] = grid_slot(g, x0 + (q & 1), y0 + ((q >> 1) & 1), z0 + (q >> 2), false);
        vec3 v = v3_zero();
        GMat3 bm = gm3_zero();
        for (int kk = 0; kk < 3; kk++)
            for (int jj = 0; jj < 3; jj++)
                for (int ii = 0; ii < 3; ii++) {
                    int nx = bx + ii, ny = by + jj, nz = bz + kk;
                    int q = ((nx >> 2) - x0) | (((ny >> 2) - y0) << 1) | (((nz >> 2) - z0) << 2);
                    int s = slots[q];
                    if (s < 0) continue;
                    int local = (nx & 3) | ((ny & 3) << 2) | ((nz & 3) << 4);
                    const int32_t* node = g->nodes + ((size_t)s * GK_BLOCK_NODES + local) * 4;
                    vec3 vi;
                    memcpy(&vi.x, &node[1], 4);
                    memcpy(&vi.y, &node[2], 4);
                    memcpy(&vi.z, &node[3], 4);
                    float wgt = gk_w(wt, ii, jj, kk);
                    vec3 dpos = v3(((float)ii - wt.fx.x) * dx, ((float)jj - wt.fx.y) * dx, ((float)kk - wt.fx.z) * dx);
                    v = v3_add(v, v3_scale(vi, wgt));
                    bm = gm3_add(bm, gm3_outer(v3_scale(vi, wgt), dpos));
                }
        GMat3 c = gm3_scale(bm, 4.0f * inv_dx * inv_dx);
        GKPV pv = gk_particle_project(w, v3_add(v3(p[0], p[1], p[2]), v3_scale(v, jb->dt)), v, jb->t);
        vec3 xb = pv.x;
        v = pv.v;
        GMat3 f = gm3_mul(gm3_add(gm3_identity(), gm3_scale(c, jb->dt)), load_m9(p + GKP_F));
        GKPlastic r = gk_plasticity(mat, f, p[GKP_V + 3], jb->dt);
        GMat3 tau = gm3_sym_from(r.u, r.tau_d);
        p[0] = xb.x, p[1] = xb.y, p[2] = xb.z;
        p[4] = v.x, p[5] = v.y, p[6] = v.z, p[7] = r.plastic;
        store_m9(p + GKP_F, r.f);
        store_m9(p + GKP_C, c);
        p[GKP_TAU] = tau.r0.x;
        p[GKP_TAU + 1] = tau.r1.y;
        p[GKP_TAU + 2] = tau.r2.z;
        p[GKP_TAU + 3] = tau.r0.y;
        p[GKP_TAU + 4] = tau.r0.z;
        p[GKP_TAU + 5] = tau.r1.z;
    }
}

void gmpm_cpu_substeps(GranularDomain* d, int substeps, float dt, GranularStepStats* st) {
    if (!d->count) return;
    int chunks = (d->count + CHUNK - 1) / CHUNK;
    // a block holds 64 nodes; a dense layer of particles (8 per cell) touches about count / 8 / 64 * 3.4 blocks
    int est = d->count / 64 + 64;
    if (d->grid.slots > est) est = d->grid.slots;
    if (!grid_ensure(&d->grid, est)) return;
    MpmJob jb = { d, dt, 0.0f };
    for (int s = 0; s < substeps; s++) {
        jb.t = (float)(s + 1) / (float)substeps;
        for (int attempt = 0; attempt < 4; attempt++) {
            memset(d->grid.keys, 0xFF, sizeof(uint32_t) * (size_t)d->grid.cap);
            memset(d->grid.slot_of, 0xFF, sizeof(int32_t) * (size_t)d->grid.cap);
            d->grid.slots = 0;
            d->grid.full = false;
            tl_parallel_for(chunks, blocks_chunk, &jb);
            if (!d->grid.full) break;
            if (!grid_ensure(&d->grid, d->grid.slot_cap * 2)) return;
        }
        tl_parallel_for((d->grid.slots + 63) / 64, clear_slots, &jb);
        tl_parallel_for(chunks, p2g_chunk, &jb);
        int ujobs = (d->grid.slots + 15) / 16;
        if (d->fb_count && ujobs > d->grid.fb_part_cap) { // two-way coupling: integer sums per job, added in order
            int64_t* np = realloc(d->grid.fb_part, sizeof(int64_t) * GK_FB_MAX * GK_FB_SUMS * (size_t)ujobs);
            if (np) d->grid.fb_part = np, d->grid.fb_part_cap = ujobs;
        }
        tl_parallel_for(ujobs, update_slots, &jb);
        if (d->fb_count && d->grid.fb_part && ujobs <= d->grid.fb_part_cap)
            for (int j = 0; j < ujobs; j++)
                for (int q = 0; q < GK_FB_MAX * GK_FB_SUMS; q++)
                    d->fb[q / GK_FB_SUMS][q % GK_FB_SUMS] += d->grid.fb_part[(size_t)j * GK_FB_MAX * GK_FB_SUMS + q];
        tl_parallel_for(chunks, g2p_chunk, &jb);
    }
    if (st) st->blocks = d->grid.slots;
}

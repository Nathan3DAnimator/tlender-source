// The realistic hair solver ("realistic", hair_dynamics.h): the method is in hair_sim_kernel.h; here its state,
// the frame's inputs (targets, root frames, the grid and the surface field's bounds) and the CPU reference, which runs
// the kernel on the thread pool when there is no GPU (hair_physics_gpu.c runs the same kernel there).
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "kernel/particle_kernel.h"
#include "hair_physics_internal.h"
#include "i18n.h"
#include "platform.h"

// --- The kernel on the CPU ---------------------------------------------------------------------------------------------

typedef struct HSGlobals {
    const float* par;
    const uint32_t* start;
    const float* rest;
    const float* tgt;
    const float* root;
    float* pos;
    float* prev;
    int32_t* grid;
    uint32_t* sdfu;
    float* sdf;
    const vec3* verts;
    const uint32_t* tris;
    PKGlobals pk;
} HSGlobals;

#define HS_ARG const HSGlobals* hs
#define HS_PK (&hs->pk)
static inline float hs_par(HS_ARG, int i) { return hs->par[i]; }
static inline kuint hs_start(HS_ARG, int c) { return hs->start[c]; }
static inline float hs_rest(HS_ARG, int i) { return hs->rest[i]; }
static inline float hs_tgt(HS_ARG, int i) { return hs->tgt[i]; }
static inline float hs_root(HS_ARG, int i) { return hs->root[i]; }
static inline vec3 hs_p(HS_ARG, int i) { return v3(hs->pos[4 * i], hs->pos[4 * i + 1], hs->pos[4 * i + 2]); }
static inline void hs_set_p(HS_ARG, int i, vec3 v) { hs->pos[4 * i] = v.x, hs->pos[4 * i + 1] = v.y, hs->pos[4 * i + 2] = v.z; }
static inline vec3 hs_q(HS_ARG, int i) { return v3(hs->prev[4 * i], hs->prev[4 * i + 1], hs->prev[4 * i + 2]); }
static inline void hs_set_q(HS_ARG, int i, vec3 v) { hs->prev[4 * i] = v.x, hs->prev[4 * i + 1] = v.y, hs->prev[4 * i + 2] = v.z; }
static inline int hs_grid(HS_ARG, int i) { return tl_atomic_load((volatile int32_t*)&hs->grid[i]); }
static inline int hs_grid_add(HS_ARG, int i, int v) { return tl_atomic_add((volatile int32_t*)&hs->grid[i], v) - v; }
static inline kuint hs_sdfu(HS_ARG, int i) { return (kuint)tl_atomic_load((volatile int32_t*)&hs->sdfu[i]); }
static inline void hs_sdfu_min(HS_ARG, int i, kuint v) {
    volatile int32_t* p = (volatile int32_t*)&hs->sdfu[i];
    for (;;) { // the values are below 2^31: as signed ints they order the same
        int32_t cur = tl_atomic_load(p);
        if (cur <= (int32_t)v || tl_atomic_cas(p, cur, (int32_t)v)) return;
    }
}
static inline float hs_sdf(HS_ARG, int i) { return hs->sdf[i]; }
static inline void hs_set_sdf(HS_ARG, int i, float v) { hs->sdf[i] = v; }
static inline vec3 hs_vert(HS_ARG, int i) { return hs->verts[i]; }
static inline kuint hs_tri(HS_ARG, int i) { return hs->tris[i]; }

#include "hair_sim_kernel.h"

// The particle kernel's system buffer: only the field weights (all 1) and no charge.
static float g_pk_sys[PKS_HEADER];

static void globals(HpState* st, HSGlobals* g) {
    memset(g, 0, sizeof *g);
    g->par = st->par;
    g->start = st->start;
    g->rest = st->rest;
    g->tgt = st->tgt;
    g->root = st->root;
    g->pos = st->pos;
    g->prev = st->prev;
    g->grid = st->grid;
    g->sdfu = st->sdfu;
    g->sdf = st->sdf;
    g->verts = st->verts;
    g->tris = st->tris;
    if (g_pk_sys[PKS_WEIGHTS] == 0.0f)
        for (int k = 0; k < PK_FIELD_COUNT; k++) g_pk_sys[PKS_WEIGHTS + k] = 1.0f;
    g->pk.sys = g_pk_sys;
    static const float empty[PKW_HEADER] = { 0 };
    g->pk.world = st->phys ? st->phys : empty;
}

#define CHUNK 64

typedef struct CpuJob {
    const HSGlobals* g;
    int count, k, pass;
} CpuJob;

static void job_splat(void* arg, int b) {
    CpuJob* j = arg;
    for (int i = b * 1024, e = i + 1024 < j->count ? i + 1024 : j->count; i < e; i++)
        if (j->g->rest[i * HSR_SIZE + HSR_LEN] > 0.0f) hs_splat(j->g, i);
}
static void job_strands(void* arg, int b) {
    CpuJob* j = arg;
    for (int c = b * CHUNK, e = c + CHUNK < j->count ? c + CHUNK : j->count; c < e; c++) hs_strand_substep(j->g, c, j->k);
}
static void job_sdf_tris(void* arg, int b) {
    CpuJob* j = arg;
    for (int t = b * 256, e = t + 256 < j->count ? t + 256 : j->count; t < e; t++) hs_sdf_triangle(j->g, t, j->pass);
}
static void job_sdf_sign(void* arg, int b) {
    CpuJob* j = arg;
    for (int v = b * 4096, e = v + 4096 < j->count ? v + 4096 : j->count; v < e; v++) hs_sdf_sign(j->g, v);
}

static int blocks(int n, int per) { return (n + per - 1) / per; }

static bool grow(void** p, size_t* cap, size_t need, size_t elem);

static bool cpu_frame(HpState* st, int substeps, bool sdf, bool grid) {
    // the CPU's own grid and field (the GPU keeps its own)
    if (sdf) {
        size_t cells = (size_t)st->par[HSP_SDF_RES] * (size_t)st->par[HSP_SDF_RES + 1] * (size_t)st->par[HSP_SDF_RES + 2];
        if (!grow((void**)&st->sdf, &st->sdf_cap, cells, sizeof *st->sdf) ||
            !grow((void**)&st->sdfu, &st->sdfu_cap, 2 * cells, sizeof *st->sdfu))
            sdf = false;
    }
    if (grid) {
        size_t ints = 4 * (size_t)st->par[HSP_GRID_RES] * (size_t)st->par[HSP_GRID_RES + 1] * (size_t)st->par[HSP_GRID_RES + 2] + HS_GRID_HEAD;
        if (!grow((void**)&st->grid, &st->grid_cap, ints, sizeof *st->grid)) grid = false;
    }
    int fl = (int)st->par[HSP_FLAGS];
    if (!sdf) fl &= ~HSF_SDF;
    if (!grid) fl &= ~HSF_GRID;
    st->par[HSP_FLAGS] = (float)fl;
    HSGlobals g;
    globals(st, &g);
    CpuJob j = { &g, 0, 0, 0 };
    if (sdf) {
        size_t cells = (size_t)st->par[HSP_SDF_RES] * (size_t)st->par[HSP_SDF_RES + 1] * (size_t)st->par[HSP_SDF_RES + 2];
        for (size_t v = 0; v < 2 * cells; v++) st->sdfu[v] = HS_NONE;
        j.count = (int)st->tri_count;
        for (j.pass = 0; j.pass < 2; j.pass++) tl_parallel_for(blocks(j.count, 256), job_sdf_tris, &j);
        j.count = (int)cells;
        tl_parallel_for(blocks(j.count, 4096), job_sdf_sign, &j);
    }
    for (int k = 0; k < substeps; k++) {
        if (grid) {
            size_t ints = 4 * (size_t)hs_grid_cells(&g) + HS_GRID_HEAD;
            memset(st->grid, 0, sizeof *st->grid * ints);
            j.count = (int)st->n;
            tl_parallel_for(blocks(j.count, 1024), job_splat, &j);
        }
        j.count = (int)st->curves;
        j.k = k;
        tl_parallel_for(blocks(j.count, CHUNK), job_strands, &j);
    }
    return true;
}

// --- The state -----------------------------------------------------------------------------------------------------------

static void hp_destroy(void* s) {
    HpState* st = s;
    if (!st) return;
    hp_gpu_destroy(st->gpu);
    free(st->start);
    free(st->pos);
    free(st->prev);
    free(st->rest);
    free(st->tgt);
    free(st->root);
    free(st->p3);
    free(st->grid);
    free(st->sdfu);
    free(st->sdf);
    free(st);
}

static void sync_p3(HpState* st) {
    for (uint32_t i = 0; i < st->n; i++) st->p3[i] = v3(st->pos[4 * i], st->pos[4 * i + 1], st->pos[4 * i + 2]);
}

static vec3 qrot(const float q[4], vec3 v) { // x y z w
    HsQuat h = hs_quat(v3(q[0], q[1], q[2]), q[3]);
    return hs_qrot(h, v);
}

// The hair-hair grid's cell (kept for the whole simulation: about 40 along the hair's largest side, no smaller than a
// segment) and every point's density at rest in it (the positions are the targets), the volume preservation's reference.
static void rest_density(HpState* st) {
    vec3 lo = v3(1e30f, 1e30f, 1e30f), hi = v3(-1e30f, -1e30f, -1e30f);
    double seg = 0.0;
    uint32_t nseg = 0;
    for (uint32_t i = 0; i < st->n; i++) {
        lo = v3_min(lo, st->p3[i]), hi = v3_max(hi, st->p3[i]);
        float l = st->rest[(size_t)i * HSR_SIZE + HSR_LEN];
        if (l > 0.0f) seg += l, nseg++;
    }
    float ext = fmaxf(hi.x - lo.x, fmaxf(hi.y - lo.y, hi.z - lo.z));
    if (!nseg || !(ext > 0.0f) || ext > 1e6f) {
        st->grid_cell = 0.0f;
        return;
    }
    float cell = fmaxf(ext / 40.0f, (float)(seg / nseg));
    st->grid_cell = cell;
    float* P = st->par;
    int res[3];
    for (int k = 0; k < 3; k++) {
        res[k] = (int)ceilf((((const float*)&hi)[k] - ((const float*)&lo)[k]) / cell) + 4;
        if (res[k] > 96) res[k] = 96;
    }
    P[HSP_GRID_MIN] = lo.x - 2.0f * cell, P[HSP_GRID_MIN + 1] = lo.y - 2.0f * cell, P[HSP_GRID_MIN + 2] = lo.z - 2.0f * cell;
    P[HSP_GRID_CELL] = cell;
    for (int k = 0; k < 3; k++) P[HSP_GRID_RES + k] = (float)res[k];
    size_t ints = 4 * (size_t)res[0] * res[1] * res[2] + HS_GRID_HEAD;
    if (!grow((void**)&st->grid, &st->grid_cap, ints, sizeof *st->grid)) return;
    memset(st->grid, 0, sizeof *st->grid * ints);
    HSGlobals g;
    globals(st, &g);
    CpuJob j = { &g, (int)st->n, 0, 0 };
    tl_parallel_for(blocks(j.count, 1024), job_splat, &j);
    for (uint32_t i = 0; i < st->n; i++) {
        HsGridSample s = hs_grid_sample(&g, st->p3[i]);
        st->rest[(size_t)i * HSR_SIZE + HSR_RHO0] = s.ok ? s.rho : 0.0f;
    }
}

// The positions at the targets, and the rest data from them: each segment's direction in its root frame, its length,
// and the stiffness of the point along the strand (the root's to the tip's).
static void hp_reset(void* s, const HairSimInput* in) {
    HpState* st = s;
    const HairGuides* g = in->guides;
    const HairDynamics* d = in->settings;
    static const float ident[4] = { 0, 0, 0, 1 };
    for (uint32_t i = 0; i < st->n; i++) {
        vec3 t = in->target[i];
        st->pos[4 * i] = st->prev[4 * i] = t.x;
        st->pos[4 * i + 1] = st->prev[4 * i + 1] = t.y;
        st->pos[4 * i + 2] = st->prev[4 * i + 2] = t.z;
        st->pos[4 * i + 3] = st->prev[4 * i + 3] = 0.0f;
    }
    float stiff = clampf(d->stiffness, 0.0f, 1.0f), bend = clampf(d->bend, 0.0f, 1.0f);
    float tip = clampf(d->tip_stiffness, 0.0f, 1.0f);
    for (uint32_t c = 0; c < st->curves; c++) {
        uint32_t a = g->start[c], e = g->start[c + 1];
        const float* q = in->root_q ? in->root_q + 4 * c : ident;
        float inv[4] = { -q[0], -q[1], -q[2], q[3] };
        for (uint32_t i = a; i < e; i++) {
            float* r = st->rest + (size_t)i * HSR_SIZE;
            memset(r, 0, sizeof(float) * HSR_SIZE);
            if (i == a) continue;
            vec3 seg = v3_sub(in->target[i], in->target[i - 1]);
            float len = v3_len(seg);
            vec3 dir = qrot(inv, len > 1e-12f ? v3_scale(seg, 1.0f / len) : v3(0, 0, 1));
            float s01 = e - a > 1 ? (float)(i - a) / (float)(e - a - 1) : 1.0f;
            float prof = 1.0f + (tip - 1.0f) * s01; // the root's stiffness to the tip's
            r[HSR_DIR] = dir.x, r[HSR_DIR + 1] = dir.y, r[HSR_DIR + 2] = dir.z;
            r[HSR_LEN] = len;
            r[HSR_GLOBAL] = stiff * prof;
            r[HSR_LOCAL] = bend * prof;
        }
    }
    sync_p3(st);
    rest_density(st);
    st->upload_state = st->upload_rest = true;
}

static void* hp_create(const HairSimInput* in) {
    HpState* st = calloc(1, sizeof *st);
    if (!st) return NULL;
    const HairGuides* g = in->guides;
    st->n = g->pt_count;
    st->curves = g->count;
    size_t n = st->n ? st->n : 1, c = st->curves ? st->curves : 1;
    st->start = malloc(sizeof *st->start * (c + 1));
    st->pos = malloc(sizeof(float) * 4 * n);
    st->prev = malloc(sizeof(float) * 4 * n);
    st->rest = malloc(sizeof(float) * HSR_SIZE * n);
    st->tgt = malloc(sizeof(float) * HST_SIZE * n);
    st->root = malloc(sizeof(float) * 8 * c);
    st->p3 = malloc(sizeof *st->p3 * n);
    if (!st->start || !st->pos || !st->prev || !st->rest || !st->tgt || !st->root || !st->p3) {
        hp_destroy(st);
        return NULL;
    }
    memcpy(st->start, g->start, sizeof *st->start * (st->curves + 1));
    hp_reset(st, in);
    return st;
}

static const vec3* hp_points(const void* s) { return ((const HpState*)s)->p3; }

static size_t hp_state_size(const void* s) { return sizeof(vec3) * 2u * ((const HpState*)s)->n; }

static void hp_save(const void* s, void* dst) {
    const HpState* st = s;
    vec3* d = dst;
    for (uint32_t i = 0; i < st->n; i++) {
        d[i] = v3(st->pos[4 * i], st->pos[4 * i + 1], st->pos[4 * i + 2]);
        d[st->n + i] = v3(st->prev[4 * i], st->prev[4 * i + 1], st->prev[4 * i + 2]);
    }
}

static void hp_load(void* s, const void* src) {
    HpState* st = s;
    const vec3* d = src;
    for (uint32_t i = 0; i < st->n; i++) {
        st->pos[4 * i] = d[i].x, st->pos[4 * i + 1] = d[i].y, st->pos[4 * i + 2] = d[i].z;
        st->prev[4 * i] = d[st->n + i].x, st->prev[4 * i + 1] = d[st->n + i].y, st->prev[4 * i + 2] = d[st->n + i].z;
    }
    sync_p3(st);
    st->upload_state = true;
}

static void put_3x4(float* dst, mat4 m) {
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 4; c++) dst[r * 4 + c] = m.m[c * 4 + r];
}

static bool grow(void** p, size_t* cap, size_t need, size_t elem) {
    if (*cap >= need && *p) return true;
    size_t c = need + need / 2;
    void* n = realloc(*p, c * elem);
    if (!n) return false;
    *p = n;
    *cap = c;
    return true;
}

// One frame: the targets and root frames of both ends, the parameters, the grid around the hair and the surface field
// around it, then the substeps (the GPU, else the CPU).
static void hp_frame(void* s, const HairSimInput* in) {
    HpState* st = s;
    const HairDynamics* d = in->settings;
    double t0 = tl_time_seconds();
    static const float ident[4] = { 0, 0, 0, 1 };
    vec3 lo = v3(1e30f, 1e30f, 1e30f), hi = v3(-1e30f, -1e30f, -1e30f);
    double seg = 0.0;
    uint32_t nseg = 0;
    for (uint32_t i = 0; i < st->n; i++) {
        vec3 a = in->prev_target ? in->prev_target[i] : in->target[i], b = in->target[i];
        float* t = st->tgt + (size_t)i * HST_SIZE;
        t[0] = a.x, t[1] = a.y, t[2] = a.z, t[3] = 0.0f;
        t[4] = b.x, t[5] = b.y, t[6] = b.z, t[7] = 0.0f;
        vec3 p = st->p3[i];
        lo = v3_min(lo, v3_min(p, b)), hi = v3_max(hi, v3_max(p, b));
        float l = st->rest[(size_t)i * HSR_SIZE + HSR_LEN];
        if (l > 0.0f) seg += l, nseg++;
    }
    for (uint32_t c = 0; c < st->curves; c++) {
        const float* q0 = in->prev_root_q ? in->prev_root_q + 4 * c : (in->root_q ? in->root_q + 4 * c : ident);
        const float* q1 = in->root_q ? in->root_q + 4 * c : ident;
        memcpy(st->root + 8 * c, q0, sizeof(float) * 4);
        memcpy(st->root + 8 * c + 4, q1, sizeof(float) * 4);
    }
    float* P = st->par;
    memset(P, 0, sizeof st->par);
    int sub = in->substeps > 0 ? in->substeps : 1;
    P[HSP_POINTS] = (float)st->n;
    P[HSP_CURVES] = (float)st->curves;
    P[HSP_DT] = in->dt;
    P[HSP_SUBSTEPS] = (float)sub;
    P[HSP_DAMP] = 1.0f - clampf(d->damping, 0.0f, 1.0f);
    P[HSP_ITERS] = (float)(d->iterations > 0 ? d->iterations : 1);
    P[HSP_STRETCH] = fmaxf(d->stretch, 0.0f);
    P[HSP_GRAVITY] = in->gravity.x, P[HSP_GRAVITY + 1] = in->gravity.y, P[HSP_GRAVITY + 2] = in->gravity.z;
    P[HSP_FRICTION] = clampf(d->friction, 0.0f, 1.0f);
    P[HSP_VOLUME] = clampf(d->volume, 0.0f, 1.0f);
    P[HSP_SURF_FRICT] = clampf(d->surface_friction, 0.0f, 1.0f);
    P[HSP_MARGIN] = in->margin;
    P[HSP_RADIUS] = in->radius;
    P[HSP_STEP] = (float)in->step;
    P[HSP_AIR] = clampf(d->air, 0.0f, 1.0f);
    int flags = 0;
    st->phys = in->phys;
    st->phys_count = in->phys_count;
    st->phys_key = in->phys_key;
    if (in->phys && in->phys_count >= PKW_HEADER) {
        int ne, nn; // ints stored as the floats' bits (particle_kernel.h)
        memcpy(&ne, &in->phys[PKW_EFF_COUNT], sizeof ne);
        memcpy(&nn, &in->phys[PKW_NODE_COUNT], sizeof nn);
        if (ne > 0) flags |= HSF_FIELDS;
        if (nn > 0) flags |= HSF_COLLIDERS;
    }
    if (hp_gpu_has_colliders()) flags |= HSF_GPU_COLLIDERS; // S2 (the GPU solver reads them; the CPU reference does not)
    if (in->motion_on && in->follow > 0.0f) {
        flags |= HSF_FOLLOW;
        P[HSP_FOLLOW] = in->follow;
        put_3x4(P + HSP_MOTION, in->motion);
    }
    // The region of the hair (its points now and its targets), a little larger
    float ext = fmaxf(hi.x - lo.x, fmaxf(hi.y - lo.y, hi.z - lo.z));
    if (!(ext > 0.0f) || ext > 1e6f) ext = 1.0f, lo = v3(-0.5f, -0.5f, -0.5f), hi = v3(0.5f, 0.5f, 0.5f);
    float mean_seg = nseg ? (float)(seg / nseg) : ext * 0.05f;
    // The hair-hair grid: about 40 cells along the largest side, no smaller than a segment
    bool grid = (P[HSP_FRICTION] > 0.0f || P[HSP_VOLUME] > 0.0f) && nseg > 0;
    if (grid) {
        float cell = st->grid_cell > 0.0f ? st->grid_cell : fmaxf(ext / 40.0f, mean_seg);
        vec3 gmin = v3_sub(lo, v3(2.0f * cell, 2.0f * cell, 2.0f * cell));
        int res[3];
        for (int k = 0; k < 3; k++) {
            float e = ((const float*)&hi)[k] - ((const float*)&lo)[k];
            res[k] = (int)ceilf(e / cell) + 4;
            if (res[k] > 96) res[k] = 96; // a strand flung far: the grid stops there (the points past it ignore it)
        }
        P[HSP_GRID_MIN] = gmin.x, P[HSP_GRID_MIN + 1] = gmin.y, P[HSP_GRID_MIN + 2] = gmin.z;
        P[HSP_GRID_CELL] = cell;
        for (int k = 0; k < 3; k++) P[HSP_GRID_RES + k] = (float)res[k];
        P[HSP_MOVING] = (float)nseg;
        flags |= HSF_GRID;
    }
    // The surface field: about 64 voxels along the hair's largest side, exact within 3 voxels of the triangles
    st->verts = NULL, st->tris = NULL, st->vert_count = st->tri_count = 0;
    const HairSurfaceIn* sf = in->surf;
    if (sf && sf->verts && sf->tris && sf->tri_count && d->collide_surface) {
        float cell = ext / 64.0f;
        float band = 3.0f;
        vec3 smin = v3_sub(lo, v3(band * cell, band * cell, band * cell));
        int res[3];
        for (int k = 0; k < 3; k++) res[k] = (int)ceilf((((const float*)&hi)[k] - ((const float*)&lo)[k]) / cell) + 2 * (int)band + 1;
        size_t cells = (size_t)res[0] * res[1] * res[2];
        bool ok = cells > 0;
        if (ok) {
            P[HSP_SDF_MIN] = smin.x, P[HSP_SDF_MIN + 1] = smin.y, P[HSP_SDF_MIN + 2] = smin.z;
            P[HSP_SDF_CELL] = cell;
            for (int k = 0; k < 3; k++) P[HSP_SDF_RES + k] = (float)res[k];
            P[HSP_SDF_BAND] = band;
            P[HSP_TRIS] = (float)sf->tri_count;
            put_3x4(P + HSP_SURF_M, sf->to_world);
            st->verts = sf->verts, st->vert_count = sf->vert_count;
            st->tris = sf->tris, st->tri_count = sf->tri_count;
            st->surf_key = sf->key, st->surf_topo = sf->topo;
            flags |= HSF_SDF;
        }
    }
    P[HSP_FLAGS] = (float)flags;
    bool ran = false;
    st->last_gpu = false;
    if (d->gpu && !st->gpu_failed) {
        if (st->gpu && !hp_gpu_current(st->gpu)) { // made on another device (detached since): let go
            hp_gpu_destroy(st->gpu);
            st->gpu = NULL;
        }
        if (!st->gpu && hp_gpu_available()) {
            st->gpu = hp_gpu_create(st);
            st->upload_state = st->upload_rest = true;
        }
        if (st->gpu) {
            ran = hp_gpu_frame(st->gpu, st, sub, (flags & HSF_SDF) != 0, (flags & HSF_GRID) != 0);
            if (!ran) {
                st->gpu_failed = true;
                hp_gpu_destroy(st->gpu);
                st->gpu = NULL;
            }
            st->last_gpu = ran;
        }
    }
    if (!ran) {
        if (st->gpu) st->upload_state = true; // the GPU's copy is older now
        cpu_frame(st, sub, (flags & HSF_SDF) != 0, (flags & HSF_GRID) != 0);
    }
    sync_p3(st);
    st->last_ms = (tl_time_seconds() - t0) * 1e3;
}

// A substep alone (the solvers' generic path: tests, a caller without frames): one frame of one substep.
static void hp_step(void* s, const HairSimInput* in) {
    HairSimInput one = *in;
    one.substeps = 1;
    hp_frame(s, &one);
}

static const char* hp_device(const void* s, double* ms) {
    const HpState* st = s;
    if (ms) *ms = st->last_ms;
    return st->last_gpu ? N_("GPU") : N_("CPU");
}

const HairSolver g_hair_realistic = {
    "realistic",   N_("Fios realistas (GPU)"), hp_create, hp_reset, hp_step, hp_points, hp_destroy, hp_state_size,
    hp_save,       hp_load,                    true,      hp_frame, hp_device
};

// --- Tests: the CPU and the GPU on the same frames ------------------------------------------------------------------------

bool hair_physics_force_cpu(void* state, bool cpu) {
    HpState* st = state;
    if (!st) return false;
    bool was = st->gpu_failed;
    st->gpu_failed = cpu;
    if (cpu && st->gpu) {
        hp_gpu_destroy(st->gpu);
        st->gpu = NULL;
    }
    return was;
}

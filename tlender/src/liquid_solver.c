// The liquid solver on the CPU (liquid_internal.h has the method). Every pass runs on the thread pool in a fixed order
// of work (by slices of the grid, blocks of 8^3 cells in 8 colours, or chunks of particles reduced in index order), so
// the result is the same on any thread count.
#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "liquid_internal.h"
#include "platform.h"

#define CHUNK 4096

static inline int imin(int a, int b) { return a < b ? a : b; }
static inline int imax(int a, int b) { return a > b ? a : b; }
static inline float clampf_(float x, float a, float b) { return x < a ? a : x > b ? b : x; }
static void lq_for(int count, size_t work, void (*fn)(void*, int), void* arg);

static uint32_t hash32(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}
static float rnd01(uint32_t a, uint32_t b, uint32_t c) {
    uint32_t h = hash32(a * 0x9E3779B1u ^ hash32(b + 0x85EBCA77u * c));
    return (float)(h >> 8) * (1.0f / 16777216.0f);
}

// ---------------------------------------------------------------------------------------------------------------------
// Allocation
// ---------------------------------------------------------------------------------------------------------------------

bool lq_grid_make(LqGrid* g, vec3 lo, vec3 hi, int resolution) {
    memset(g, 0, sizeof *g);
    vec3 size = v3_sub(hi, lo);
    float L = fmaxf(size.x, fmaxf(size.y, size.z));
    if (!(L > 1e-6f) || resolution < 4) return false;
    if (resolution > 1024) resolution = 1024;
    g->h = L / (float)resolution;
    g->rx = imax(1, (int)ceilf(size.x / g->h - 1e-3f));
    g->ry = imax(1, (int)ceilf(size.y / g->h - 1e-3f));
    g->rz = imax(1, (int)ceilf(size.z / g->h - 1e-3f));
    // one ghost layer on every side (the walls or the open air), padded to blocks
    g->nx = (g->rx + 2 + 7) & ~7;
    g->ny = (g->ry + 2 + 7) & ~7;
    g->nz = (g->rz + 2 + 7) & ~7;
    g->sx = g->nx + 1, g->sy = g->ny + 1, g->sz = g->nz + 1;
    g->nodes = (size_t)g->sx * g->sy * g->sz;
    g->bx = g->nx / 8, g->by = g->ny / 8, g->bz = g->nz / 8;
    g->origin = v3_sub(lo, v3(g->h, g->h, g->h));
    return true;
}

static void* zalloc(size_t n) { return calloc(n ? n : 1, 1); }

bool lq_particles_reserve(LqParticles* p, int count) {
    if (count <= p->cap) return true;
    int cap = p->cap ? p->cap : 1024;
    while (cap < count) cap += cap / 2 + 1024;
#define GROW(f, t, k)                                                                                                       \
    do {                                                                                                                    \
        void* q = realloc(p->f, sizeof(t) * (size_t)(k) * (size_t)cap);                                                     \
        if (!q) return false;                                                                                               \
        p->f = q;                                                                                                           \
    } while (0)
    GROW(px, float, 1); GROW(py, float, 1); GROW(pz, float, 1); GROW(id, uint32_t, 1);
    GROW(vx, float, 1); GROW(vy, float, 1); GROW(vz, float, 1); GROW(c, float, 9);
    GROW(visc, float, 1); GROW(age, float, 1); GROW(life, float, 1);
#undef GROW
    p->cap = cap;
    return true;
}

void lq_particles_free(LqParticles* p) {
    free(p->px), free(p->py), free(p->pz), free(p->id), free(p->vx), free(p->vy), free(p->vz), free(p->c);
    free(p->visc), free(p->age), free(p->life);
    memset(p, 0, sizeof *p);
}

bool lq_ww_reserve(LqWhitewater* w, int count) {
    if (count <= w->cap) return true;
    int cap = w->cap ? w->cap : 1024;
    while (cap < count) cap += cap / 2 + 1024;
#define GROW(f, t)                                                                                                          \
    do {                                                                                                                    \
        void* q = realloc(w->f, sizeof(t) * (size_t)cap);                                                                   \
        if (!q) return false;                                                                                               \
        w->f = q;                                                                                                           \
    } while (0)
    GROW(px, float); GROW(py, float); GROW(pz, float); GROW(vx, float); GROW(vy, float); GROW(vz, float);
    GROW(life, float); GROW(type, uint8_t);
#undef GROW
    w->cap = cap;
    return true;
}

void lq_ww_free(LqWhitewater* w) {
    free(w->px), free(w->py), free(w->pz), free(w->vx), free(w->vy), free(w->vz), free(w->life), free(w->type);
    memset(w, 0, sizeof *w);
}

static void sources_free(LqSources* s) {
    free(s->solid), free(s->sphi), free(s->flow), free(s->body);
    for (int c = 0; c < 3; c++) free(s->svel[c]), free(s->fvel[c]), free(s->sadv[c]);
    free(s->sadh);
    memset(s, 0, sizeof *s);
}

static void levels_free(LqSim* s) {
    for (int l = 0; l < LQ_MG_LEVELS; l++) {
        if (l > 0) free(s->mg[l].type), free(s->mg[l].x), free(s->mg[l].b), free(s->mg[l].d);
        free(s->mg[l].r);
        memset(&s->mg[l], 0, sizeof s->mg[l]);
    }
    s->mg_levels = 0;
}

void lq_sim_free(LqSim* s) {
    for (int c = 0; c < 3; c++) free(s->u[c]), free(s->uold[c]), free(s->wsum[c]), free(s->theta[c]);
    free(s->cell_start), free(s->cnt), free(s->type), free(s->phi), free(s->cvisc);
    free(s->pr), free(s->rhs), free(s->cr), free(s->cz), free(s->cd), free(s->cq), free(s->diag);
    free(s->valid[0]), free(s->valid[1]);
    free(s->key), free(s->order);
    free(s->flows);
    free(s->bodies), free(s->btri), free(s->btri_body);
    levels_free(s);
    sources_free(&s->src);
    lq_particles_free(&s->p);
    lq_particles_free(&s->tmp);
    lq_ww_free(&s->ww);
    lq_ww_scratch_free(s);
    memset(s, 0, sizeof *s);
}

bool lq_sim_alloc(LqSim* s) {
    const LqGrid* g = &s->g;
    size_t n = g->nodes, cells = (size_t)g->nx * g->ny * g->nz;
    bool ok = true;
    for (int c = 0; c < 3; c++) {
        ok &= (s->u[c] = zalloc(n * 4)) != NULL;
        ok &= (s->uold[c] = zalloc(n * 4)) != NULL;
        ok &= (s->wsum[c] = zalloc(n * 4)) != NULL;
        ok &= (s->theta[c] = zalloc(n * 4)) != NULL;
        ok &= (s->src.svel[c] = zalloc(n * 4)) != NULL;
        ok &= (s->src.fvel[c] = zalloc(n * 4)) != NULL;
        ok &= (s->src.sadv[c] = zalloc(n * 4)) != NULL;
    }
    ok &= (s->src.sadh = zalloc(n * 4)) != NULL;
    ok &= (s->cell_start = zalloc((cells + 1) * 4)) != NULL;
    ok &= (s->cnt = zalloc(n * 4)) != NULL;
    ok &= (s->type = zalloc(n)) != NULL;
    ok &= (s->phi = zalloc(n * 4)) != NULL;
    ok &= (s->cvisc = zalloc(n * 4)) != NULL;
    ok &= (s->pr = zalloc(n * 4)) != NULL;
    ok &= (s->rhs = zalloc(n * 4)) != NULL;
    ok &= (s->cr = zalloc(n * 4)) != NULL;
    ok &= (s->cz = zalloc(n * 4)) != NULL;
    ok &= (s->cd = zalloc(n * 4)) != NULL;
    ok &= (s->cq = zalloc(n * 4)) != NULL;
    ok &= (s->diag = zalloc(n * 4)) != NULL;
    ok &= (s->valid[0] = zalloc(n * 3)) != NULL;
    ok &= (s->valid[1] = zalloc(n * 3)) != NULL;
    ok &= (s->src.solid = zalloc(n)) != NULL;
    ok &= (s->src.sphi = zalloc(n * 4)) != NULL;
    ok &= (s->src.flow = zalloc(n * 2)) != NULL;
    ok &= (s->src.body = zalloc(n * 2)) != NULL;
    // multigrid levels: level 0 is the grid itself (its arrays are the CG's); the coarser ones own theirs
    int lx = g->nx, ly = g->ny, lz = g->nz;
    s->mg_levels = 0;
    for (int l = 0; l < LQ_MG_LEVELS && ok; l++) {
        LqLevel* L = &s->mg[l];
        L->nx = lx, L->ny = ly, L->nz = lz;
        if (l == 0) {
            // the grid's own arrays and index space (type, diagonal; x and b are the CG's vectors at each call)
            L->sx = g->sx, L->sy = g->sy;
            L->n = n;
            ok &= (L->r = zalloc(L->n * 4)) != NULL;
        } else {
            L->sx = lx, L->sy = ly;
            L->n = (size_t)lx * ly * lz;
            ok &= (L->type = zalloc(L->n)) != NULL;
            ok &= (L->x = zalloc(L->n * 4)) != NULL;
            ok &= (L->b = zalloc(L->n * 4)) != NULL;
            ok &= (L->r = zalloc(L->n * 4)) != NULL;
            ok &= (L->d = zalloc(L->n * 4)) != NULL;
        }
        s->mg_levels = l + 1;
        if (lx <= 8 || ly <= 8 || lz <= 8) break;
        lx = (lx + 1) / 2, ly = (ly + 1) / 2, lz = (lz + 1) / 2;
    }
    if (!ok) return false;
    for (size_t i = 0; i < n; i++) s->src.flow[i] = -1, s->src.body[i] = -1, s->src.sphi[i] = 1e9f;
    return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// Sorting (block-major cells, then id)
// ---------------------------------------------------------------------------------------------------------------------

static inline void cell_of(const LqGrid* g, float x, float y, float z, int* i, int* j, int* k) {
    float inv = 1.0f / g->h;
    *i = imin(imax((int)floorf((x - g->origin.x) * inv), 0), g->nx - 1);
    *j = imin(imax((int)floorf((y - g->origin.y) * inv), 0), g->ny - 1);
    *k = imin(imax((int)floorf((z - g->origin.z) * inv), 0), g->nz - 1);
}

typedef struct SortCtx {
    LqSim* s;
} SortCtx;

static void key_chunk(void* arg, int c) {
    LqSim* s = ((SortCtx*)arg)->s;
    int a = c * CHUNK, b = imin(a + CHUNK, s->p.count);
    for (int p = a; p < b; p++) {
        int i, j, k;
        cell_of(&s->g, s->p.px[p], s->p.py[p], s->p.pz[p], &i, &j, &k);
        s->key[p] = lq_cell_key(&s->g, i, j, k);
    }
}

// Inside each cell of a block, the particles in id order (insertion sort: a cell holds a few)
static void sort_block(void* arg, int b) {
    LqSim* s = ((SortCtx*)arg)->s;
    for (int c = 0; c < LQ_BLOCK_CELLS; c++) {
        int k0 = s->cell_start[b * LQ_BLOCK_CELLS + c], k1 = s->cell_start[b * LQ_BLOCK_CELLS + c + 1];
        for (int x = k0 + 1; x < k1; x++) {
            int v = s->order[x];
            uint32_t id = s->p.id[v];
            int y = x - 1;
            while (y >= k0 && s->p.id[s->order[y]] > id) {
                s->order[y + 1] = s->order[y];
                y--;
            }
            s->order[y + 1] = v;
        }
    }
}

static void permute_chunk(void* arg, int c) {
    LqSim* s = ((SortCtx*)arg)->s;
    int a = c * CHUNK, b = imin(a + CHUNK, s->p.count);
    LqParticles* d = &s->tmp;
    const LqParticles* p = &s->p;
    for (int x = a; x < b; x++) {
        int q = s->order[x];
        d->px[x] = p->px[q], d->py[x] = p->py[q], d->pz[x] = p->pz[q], d->id[x] = p->id[q];
        d->vx[x] = p->vx[q], d->vy[x] = p->vy[q], d->vz[x] = p->vz[q];
        memcpy(d->c + 9 * (size_t)x, p->c + 9 * (size_t)q, 9 * sizeof(float));
        d->visc[x] = p->visc[q], d->age[x] = p->age[q], d->life[x] = p->life[q];
    }
}

static void count_cells(void* arg, int k) {
    LqSim* s = ((SortCtx*)arg)->s;
    const LqGrid* g = &s->g;
    for (int j = 0; j < g->ny; j++)
        for (int i = 0; i < g->nx; i++) {
            uint32_t key = lq_cell_key(g, i, j, k);
            s->cnt[lq_idx(g, i, j, k)] = s->cell_start[key + 1] - s->cell_start[key];
        }
}

void lq_sort_particles(LqSim* s) {
    const LqGrid* g = &s->g;
    int n = s->p.count;
    size_t cells = (size_t)g->nx * g->ny * g->nz;
    SortCtx ctx = { s };
    free(s->key), free(s->order);
    s->key = malloc(sizeof *s->key * (size_t)(n ? n : 1));
    s->order = malloc(sizeof *s->order * (size_t)(n ? n : 1));
    if (!s->key || !s->order || !lq_particles_reserve(&s->tmp, n)) return;
    tl_parallel_for((n + CHUNK - 1) / CHUNK, key_chunk, &ctx);
    memset(s->cell_start, 0, sizeof *s->cell_start * (cells + 1));
    for (int p = 0; p < n; p++) s->cell_start[s->key[p] + 1]++;
    for (size_t c = 0; c < cells; c++) s->cell_start[c + 1] += s->cell_start[c];
    // stable scatter (the cursors in cr: a scratch of the grid's size is enough for cells <= nodes)
    int32_t* cur = (int32_t*)s->cr;
    memcpy(cur, s->cell_start, sizeof *cur * cells);
    for (int p = 0; p < n; p++) s->order[cur[s->key[p]]++] = p;
    tl_parallel_for(g->bx * g->by * g->bz, sort_block, &ctx);
    tl_parallel_for((n + CHUNK - 1) / CHUNK, permute_chunk, &ctx);
    LqParticles t = s->p;
    int count = s->p.count;
    s->p = s->tmp;
    s->tmp = t;
    s->p.count = count;
    tl_parallel_for(g->nz, count_cells, &ctx);
}

// ---------------------------------------------------------------------------------------------------------------------
// P2G (APIC) per block, into a 10^3 tile, the tiles added in 8 colours
// ---------------------------------------------------------------------------------------------------------------------

typedef struct P2GCtx {
    LqSim* s;
    int color;
} P2GCtx;

static void p2g_block(void* arg, int bi) {
    P2GCtx* c = arg;
    LqSim* s = c->s;
    const LqGrid* g = &s->g;
    int bx = bi % g->bx, by = (bi / g->bx) % g->by, bz = bi / (g->bx * g->by);
    if (((bx & 1) | ((by & 1) << 1) | ((bz & 1) << 2)) != c->color) return;
    int b = bx + g->bx * (by + g->by * bz);
    int p0 = s->cell_start[b * LQ_BLOCK_CELLS], p1 = s->cell_start[(b + 1) * LQ_BLOCK_CELLS];
    if (p0 == p1) return;
    float mom[3][LQ_TILE * LQ_TILE * LQ_TILE], wt[3][LQ_TILE * LQ_TILE * LQ_TILE];
    memset(mom, 0, sizeof mom);
    memset(wt, 0, sizeof wt);
    int B[3] = { bx * 8 - 1, by * 8 - 1, bz * 8 - 1 };
    float inv = 1.0f / g->h;
    for (int p = p0; p < p1; p++) {
        float gp[3] = { (s->p.px[p] - g->origin.x) * inv, (s->p.py[p] - g->origin.y) * inv, (s->p.pz[p] - g->origin.z) * inv };
        float v[3] = { s->p.vx[p], s->p.vy[p], s->p.vz[p] };
        const float* C = s->p.c + 9 * (size_t)p;
        for (int a = 0; a < 3; a++) {
            // the a-face of node (i,j,k) sits at (i,j,k) + 0.5 on the two other axes
            float o[3];
            int base[3];
            float f[3];
            for (int d = 0; d < 3; d++) {
                o[d] = gp[d] - (d == a ? 0.0f : 0.5f);
                base[d] = (int)floorf(o[d]);
                f[d] = o[d] - (float)base[d];
            }
            for (int dz = 0; dz < 2; dz++)
                for (int dy = 0; dy < 2; dy++)
                    for (int dx = 0; dx < 2; dx++) {
                        float w = (dx ? f[0] : 1.0f - f[0]) * (dy ? f[1] : 1.0f - f[1]) * (dz ? f[2] : 1.0f - f[2]);
                        // node offset from the particle (m)
                        float rx = ((float)dx - f[0]) * g->h, ry = ((float)dy - f[1]) * g->h, rz = ((float)dz - f[2]) * g->h;
                        float va = v[a] + C[3 * a + 0] * rx + C[3 * a + 1] * ry + C[3 * a + 2] * rz;
                        int ti = base[0] + dx - B[0], tj = base[1] + dy - B[1], tk = base[2] + dz - B[2];
                        if (ti < 0 || tj < 0 || tk < 0 || ti >= LQ_TILE || tj >= LQ_TILE || tk >= LQ_TILE) continue;
                        int t = ti + LQ_TILE * (tj + LQ_TILE * tk);
                        mom[a][t] += w * va;
                        wt[a][t] += w;
                    }
        }
    }
    for (int tk = 0; tk < LQ_TILE; tk++)
        for (int tj = 0; tj < LQ_TILE; tj++)
            for (int ti = 0; ti < LQ_TILE; ti++) {
                int i = B[0] + ti, j = B[1] + tj, k = B[2] + tk;
                if (i < 0 || j < 0 || k < 0 || i >= g->sx || j >= g->sy || k >= g->sz) continue;
                int t = ti + LQ_TILE * (tj + LQ_TILE * tk);
                size_t id = lq_idx(g, i, j, k);
                for (int a = 0; a < 3; a++)
                    if (wt[a][t] != 0.0f) {
                        s->u[a][id] += mom[a][t];
                        s->wsum[a][id] += wt[a][t];
                    }
            }
}

static void p2g_normalize(void* arg, int k) {
    LqSim* s = ((SortCtx*)arg)->s;
    const LqGrid* g = &s->g;
    for (int j = 0; j < g->sy; j++)
        for (int i = 0; i < g->sx; i++) {
            size_t id = lq_idx(g, i, j, k);
            for (int a = 0; a < 3; a++) {
                float w = s->wsum[a][id];
                s->u[a][id] = w > 1e-9f ? s->u[a][id] / w : 0.0f;
            }
        }
}

static void p2g(LqSim* s) {
    for (int a = 0; a < 3; a++) {
        memset(s->u[a], 0, s->g.nodes * 4);
        memset(s->wsum[a], 0, s->g.nodes * 4);
    }
    P2GCtx c = { s, 0 };
    int blocks = s->g.bx * s->g.by * s->g.bz;
    for (c.color = 0; c.color < 8; c.color++) tl_parallel_for(blocks, p2g_block, &c);
    SortCtx sc = { s };
    tl_parallel_for(s->g.sz, p2g_normalize, &sc);
}

// ---------------------------------------------------------------------------------------------------------------------
// Cells: types, viscosity, liquid SDF
// ---------------------------------------------------------------------------------------------------------------------

static inline bool real_cell(const LqGrid* g, int i, int j, int k) {
    return i >= 1 && j >= 1 && k >= 1 && i <= g->rx && j <= g->ry && k <= g->rz;
}

// the ghost cell's type: a wall (border on) or the open air
static inline uint8_t ghost_type(const LqSim* s, int i, int j, int k) {
    const LqGrid* g = &s->g;
    uint8_t b = s->set.borders;
    if (i < 1) return (b & 1) ? LQC_SOLID : LQC_AIR;
    if (i > g->rx) return (b & 2) ? LQC_SOLID : LQC_AIR;
    if (j < 1) return (b & 4) ? LQC_SOLID : LQC_AIR;
    if (j > g->ry) return (b & 8) ? LQC_SOLID : LQC_AIR;
    if (k < 1) return (b & 16) ? LQC_SOLID : LQC_AIR;
    return (b & 32) ? LQC_SOLID : LQC_AIR;
}

static void classify_slice(void* arg, int k) {
    LqSim* s = ((SortCtx*)arg)->s;
    const LqGrid* g = &s->g;
    float base = s->set.viscosity;
    for (int j = 0; j < g->sy; j++)
        for (int i = 0; i < g->sx; i++) {
            size_t id = lq_idx(g, i, j, k);
            uint8_t t;
            if (i >= g->nx || j >= g->ny || k >= g->nz) t = LQC_SOLID;
            else if (!real_cell(g, i, j, k)) t = ghost_type(s, i, j, k);
            else if (s->src.solid[id]) t = LQC_SOLID;
            else t = s->cnt[id] > 0 ? LQC_FLUID : LQC_AIR;
            s->type[id] = t;
            float v = base;
            if (t == LQC_FLUID) {
                uint32_t key = lq_cell_key(g, i, j, k);
                int a = s->cell_start[key], b = s->cell_start[key + 1];
                double sum = 0.0;
                for (int p = a; p < b; p++) sum += s->p.visc[p];
                if (b > a) v = (float)(sum / (b - a));
            }
            s->cvisc[id] = v;
        }
}

// Liquid SDF at the cell centers (Zhu & Bridson: |x - x_avg| - r over the particles within R = 1.4 h, the kernel
// (1 - s^2)^3), for the free surface's face fractions and the surface tension's curvature. Smooth for a flat surface of
// jittered particles (the nearest particle's distance makes every column's fraction differ: noise at rest); r = 0.246 R
// puts the zero on the surface of a uniform distribution (the kernel's centroid depth in a half ball).
static void phi_slice(void* arg, int k) {
    LqSim* s = ((SortCtx*)arg)->s;
    const LqGrid* g = &s->g;
    float h = g->h, R = 1.4f * h * fmaxf(s->set.particle_radius, 0.25f), R2 = R * R, r = 0.246f * R;
    float far = 3.0f * h;
    for (int j = 0; j < g->ny; j++)
        for (int i = 0; i < g->nx; i++) {
            size_t id = lq_idx(g, i, j, k);
            // only next to the free surface (the fractions read the liquid / air pairs; with surface tension the
            // curvature reads one more ring): deep liquid -r, far air 3 h
            {
                bool fl = s->type[id] == LQC_FLUID, other = false;
                bool ring = s->set.surface_tension > 0.0f;
                for (int dk = -1; dk <= 1 && !other; dk++)
                    for (int dj = -1; dj <= 1 && !other; dj++)
                        for (int di = -1; di <= 1; di++) {
                            if (!ring && abs(di) + abs(dj) + abs(dk) != 1) continue;
                            int a = i + di, b = j + dj, c2 = k + dk;
                            if (a < 0 || b < 0 || c2 < 0 || a >= g->nx || b >= g->ny || c2 >= g->nz) continue;
                            uint8_t tq = s->type[lq_idx(g, a, b, c2)];
                            if (tq != LQC_SOLID && (tq == LQC_FLUID) != fl) {
                                other = true;
                                break;
                            }
                        }
                if (!other) {
                    s->phi[id] = fl ? -r : far;
                    continue;
                }
            }
            float cx = g->origin.x + (i + 0.5f) * h, cy = g->origin.y + (j + 0.5f) * h, cz = g->origin.z + (k + 0.5f) * h;
            float ws = 0.0f, sx = 0.0f, sy = 0.0f, sz = 0.0f;
            for (int dk = -1; dk <= 1; dk++)
                for (int dj = -1; dj <= 1; dj++)
                    for (int di = -1; di <= 1; di++) {
                        int a = i + di, b = j + dj, c = k + dk;
                        if (a < 0 || b < 0 || c < 0 || a >= g->nx || b >= g->ny || c >= g->nz) continue;
                        uint32_t key = lq_cell_key(g, a, b, c);
                        for (int p = s->cell_start[key]; p < s->cell_start[key + 1]; p++) {
                            float dx = s->p.px[p] - cx, dy = s->p.py[p] - cy, dz = s->p.pz[p] - cz;
                            float d2 = dx * dx + dy * dy + dz * dz;
                            if (d2 >= R2) continue;
                            float t = 1.0f - d2 / R2, w = t * t * t;
                            ws += w, sx += w * dx, sy += w * dy, sz += w * dz;
                        }
                    }
            if (ws <= 1e-12f) {
                s->phi[id] = far;
                continue;
            }
            float inv = 1.0f / ws;
            s->phi[id] = sqrtf(sx * sx * inv * inv + sy * sy * inv * inv + sz * sz * inv * inv) - r;
        }
}

// ---------------------------------------------------------------------------------------------------------------------
// Grid velocity: extrapolation, gravity, boundary conditions, viscosity
// ---------------------------------------------------------------------------------------------------------------------

// The two cells of an a-face of node (i,j,k): (i,j,k) - e_a and (i,j,k)
static inline void face_cells(const LqGrid* g, int a, int i, int j, int k, size_t* lo, size_t* hi, bool* has_lo, bool* has_hi) {
    int li = i - (a == 0), lj = j - (a == 1), lk = k - (a == 2);
    *has_lo = li >= 0 && lj >= 0 && lk >= 0;
    *has_hi = i < g->nx && j < g->ny && k < g->nz;
    *lo = *has_lo ? lq_idx(g, li, lj, lk) : 0;
    *hi = *has_hi ? lq_idx(g, i, j, k) : 0;
}

typedef struct ExtCtx {
    LqSim* s;
    float** u;
    uint8_t* in;   // valid marks (3 per node)
    uint8_t* out;
} ExtCtx;

static void mark_valid_slice(void* arg, int k) {
    ExtCtx* c = arg;
    LqSim* s = c->s;
    const LqGrid* g = &s->g;
    for (int j = 0; j < g->sy; j++)
        for (int i = 0; i < g->sx; i++) {
            size_t id = lq_idx(g, i, j, k);
            for (int a = 0; a < 3; a++) {
                size_t lo, hi;
                bool hl, hh;
                face_cells(g, a, i, j, k, &lo, &hi, &hl, &hh);
                uint8_t tl = hl ? s->type[lo] : LQC_SOLID, th = hh ? s->type[hi] : LQC_SOLID;
                bool solid = tl == LQC_SOLID || th == LQC_SOLID;
                bool v = !solid && (tl == LQC_FLUID || th == LQC_FLUID);
                // solid faces are valid (their velocity is the solid's)
                c->in[3 * id + a] = (uint8_t)(v || solid);
            }
        }
}

static void extrap_slice(void* arg, int k) {
    ExtCtx* c = arg;
    LqSim* s = c->s;
    const LqGrid* g = &s->g;
    for (int j = 0; j < g->sy; j++)
        for (int i = 0; i < g->sx; i++) {
            size_t id = lq_idx(g, i, j, k);
            for (int a = 0; a < 3; a++) {
                if (c->in[3 * id + a]) {
                    c->out[3 * id + a] = 1;
                    continue;
                }
                float sum = 0.0f;
                int n = 0;
                static const int off[6][3] = { { -1, 0, 0 }, { 1, 0, 0 }, { 0, -1, 0 }, { 0, 1, 0 }, { 0, 0, -1 }, { 0, 0, 1 } };
                for (int q = 0; q < 6; q++) {
                    int x = i + off[q][0], y = j + off[q][1], z = k + off[q][2];
                    if (x < 0 || y < 0 || z < 0 || x >= g->sx || y >= g->sy || z >= g->sz) continue;
                    size_t nb = lq_idx(g, x, y, z);
                    if (c->in[3 * nb + a]) sum += c->u[a][nb], n++;
                }
                if (n) {
                    c->u[a][id] = sum / (float)n;
                    c->out[3 * id + a] = 1;
                } else c->out[3 * id + a] = 0;
            }
        }
}

// Extrapolates the velocities of the valid faces (next to the liquid) into the air, `layers` faces deep. The values
// written in a layer read only the previous layer's (two mark buffers, the sweep in place reads new values only from
// faces valid before: the order doesn't matter).
static void extrapolate(LqSim* s, float** u, int layers) {
    ExtCtx c = { s, u, s->valid[0], s->valid[1] };
    tl_parallel_for(s->g.sz, mark_valid_slice, &c);
    for (int l = 0; l < layers; l++) {
        // a value written now must not be read in the same layer: write into a copy for the faces newly valid
        // (the faces read are the ones `in` marks, never written in this layer), so in place is exact
        tl_parallel_for(s->g.sz, extrap_slice, &c);
        uint8_t* t = c.in;
        c.in = c.out;
        c.out = t;
    }
}

typedef struct FaceCtx {
    LqSim* s;
    float dt;
} FaceCtx;

// Gravity on the faces next to the liquid, then the solid faces take the solids' velocity
static void forces_bc_slice(void* arg, int k) {
    FaceCtx* c = arg;
    LqSim* s = c->s;
    const LqGrid* g = &s->g;
    float gv[3] = { s->gravity.x * c->dt, s->gravity.y * c->dt, s->gravity.z * c->dt };
    for (int j = 0; j < g->sy; j++)
        for (int i = 0; i < g->sx; i++) {
            size_t id = lq_idx(g, i, j, k);
            for (int a = 0; a < 3; a++) {
                size_t lo, hi;
                bool hl, hh;
                face_cells(g, a, i, j, k, &lo, &hi, &hl, &hh);
                uint8_t tl = hl ? s->type[lo] : LQC_SOLID, th = hh ? s->type[hi] : LQC_SOLID;
                if (tl == LQC_SOLID || th == LQC_SOLID) {
                    s->u[a][id] = s->src.svel[a][id];
                    continue;
                }
                // gravity and, on faces away from the solids, the force fields' acceleration (liquid.c keeps it in svel)
                if (tl == LQC_FLUID || th == LQC_FLUID) s->u[a][id] += gv[a] + s->src.svel[a][id] * c->dt;
                // next to a sticky effector: the liquid clings (pulled toward it) and goes along with it, sliding off slowly
                if (s->src.any_adh && hl && hh && (tl == LQC_FLUID || th == LQC_FLUID)) {
                    size_t ci = s->src.sadh[lo] >= s->src.sadh[hi] ? lo : hi;
                    float adh = s->src.sadh[ci];
                    if (adh > 0.0f) {
                        float vs = s->src.sadv[a][ci];
                        s->u[a][id] = vs + (s->u[a][id] - vs) * expf(-adh * LQ_ADH_DRAG * c->dt);
                        float na = clampf_((s->src.sphi[hi] - s->src.sphi[lo]) / g->h, -1.0f, 1.0f);
                        s->u[a][id] -= na * adh * LQ_ADH_PULL * c->dt;
                    }
                }
            }
        }
}

typedef struct ViscCtx {
    LqSim* s;
    float dt;
    int color;
    float** ustar;
} ViscCtx;

// Implicit viscosity, (1 + 6 alpha) u - alpha * sum(u_nb) = u*, by red-black Gauss-Seidel with over-relaxation
// (LiquiGen's viscosity iterations and overrelaxation), per face component, on the faces next to the liquid.
static void visc_slice(void* arg, int k) {
    ViscCtx* c = arg;
    LqSim* s = c->s;
    const LqGrid* g = &s->g;
    float k0 = c->dt / (g->h * g->h);
    for (int j = 0; j < g->sy; j++)
        for (int i = 0; i < g->sx; i++) {
            if (((i + j + k) & 1) != c->color) continue;
            size_t id = lq_idx(g, i, j, k);
            for (int a = 0; a < 3; a++) {
                size_t lo, hi;
                bool hl, hh;
                face_cells(g, a, i, j, k, &lo, &hi, &hl, &hh);
                uint8_t tl = hl ? s->type[lo] : LQC_SOLID, th = hh ? s->type[hi] : LQC_SOLID;
                if (tl == LQC_SOLID || th == LQC_SOLID) continue;
                if (tl != LQC_FLUID || th != LQC_FLUID) continue; // inside the liquid only (free surface: no stress)
                float nu = 0.5f * (s->cvisc[lo] + s->cvisc[hi]);
                float alpha = nu * k0;
                if (alpha <= 0.0f) continue;
                static const int off[6][3] = { { -1, 0, 0 }, { 1, 0, 0 }, { 0, -1, 0 }, { 0, 1, 0 }, { 0, 0, -1 }, { 0, 0, 1 } };
                float sum = 0.0f;
                for (int q = 0; q < 6; q++) {
                    int x = i + off[q][0], y = j + off[q][1], z = k + off[q][2];
                    if (x < 0 || y < 0 || z < 0 || x >= g->sx || y >= g->sy || z >= g->sz) {
                        sum += s->u[a][id];
                        continue;
                    }
                    sum += s->u[a][lq_idx(g, x, y, z)];
                }
                float target = (c->ustar[a][id] + alpha * sum) / (1.0f + 6.0f * alpha);
                s->u[a][id] += 1.5f * (target - s->u[a][id]);
            }
        }
}

// ---------------------------------------------------------------------------------------------------------------------
// Pressure
// ---------------------------------------------------------------------------------------------------------------------

typedef struct PresCtx {
    LqSim* s;
    float dt;
    double* partial;
    float* x;
    float* y;
    float alpha;
    int color;
    int level;
} PresCtx;

// The free surface's fraction of a face between a liquid and an air cell, clamped to [0.5, 1]: the surface sits
// between the face and the air cell's center. Below 0.5 the particles' jitter makes the fraction of each column differ
// (measured: a resting box of water then moves at 0.2-0.3 m/s at 24 cells; with the clamp it stays still); the
// surface inside the liquid cell is the cell's own business (its particles).
static inline float face_theta(const LqSim* s, size_t fluid, size_t air) {
    float pf = s->phi[fluid], pa = s->phi[air];
    if (pf < 0.0f && pa > 0.0f) return clampf_(pf / (pf - pa), 0.5f, 1.0f);
    return 1.0f;
}

// Curvature of the liquid SDF at a cell (the surface tension), clamped to 1/h
static float curvature(const LqSim* s, int i, int j, int k) {
    const LqGrid* g = &s->g;
    if (i < 1 || j < 1 || k < 1 || i >= g->nx - 1 || j >= g->ny - 1 || k >= g->nz - 1) return 0.0f;
#define P(a, b, c) s->phi[lq_idx(g, a, b, c)]
    float h = g->h;
    float px = (P(i + 1, j, k) - P(i - 1, j, k)) / (2 * h), py = (P(i, j + 1, k) - P(i, j - 1, k)) / (2 * h);
    float pz = (P(i, j, k + 1) - P(i, j, k - 1)) / (2 * h);
    float pxx = (P(i + 1, j, k) - 2 * P(i, j, k) + P(i - 1, j, k)) / (h * h);
    float pyy = (P(i, j + 1, k) - 2 * P(i, j, k) + P(i, j - 1, k)) / (h * h);
    float pzz = (P(i, j, k + 1) - 2 * P(i, j, k) + P(i, j, k - 1)) / (h * h);
    float pxy = (P(i + 1, j + 1, k) - P(i + 1, j - 1, k) - P(i - 1, j + 1, k) + P(i - 1, j - 1, k)) / (4 * h * h);
    float pxz = (P(i + 1, j, k + 1) - P(i + 1, j, k - 1) - P(i - 1, j, k + 1) + P(i - 1, j, k - 1)) / (4 * h * h);
    float pyz = (P(i, j + 1, k + 1) - P(i, j + 1, k - 1) - P(i, j - 1, k + 1) + P(i, j - 1, k - 1)) / (4 * h * h);
#undef P
    float g2 = px * px + py * py + pz * pz;
    if (g2 < 1e-12f) return 0.0f;
    float kappa = (pxx * (py * py + pz * pz) + pyy * (px * px + pz * pz) + pzz * (px * px + py * py) - 2 * px * py * pxy -
                   2 * px * pz * pxz - 2 * py * pz * pyz) /
                  (g2 * sqrtf(g2));
    return clampf_(kappa, -1.0f / h, 1.0f / h);
}

static const int NB[6][3] = { { -1, 0, 0 }, { 1, 0, 0 }, { 0, -1, 0 }, { 0, 1, 0 }, { 0, 0, -1 }, { 0, 0, 1 } };

// The face of node idx between cell (i,j,k) and its neighbor q: the face's node and axis
static inline size_t nb_face(const LqGrid* g, int i, int j, int k, int q, int* axis) {
    *axis = q >> 1;
    int fi = i + (q == 1), fj = j + (q == 3), fk = k + (q == 5);
    return lq_idx(g, fi, fj, fk);
}

// The operator's diagonal (with the free surface's 1/theta), the right side (-h div u + the divergence control +
// the surface tension's jump)
static void assemble_slice(void* arg, int k) {
    PresCtx* c = arg;
    LqSim* s = c->s;
    const LqGrid* g = &s->g;
    float h = g->h;
    float ppc = (float)(s->set.particles_per_axis * s->set.particles_per_axis * s->set.particles_per_axis);
    float sigma = s->set.surface_tension > 0.0f ? s->set.surface_tension * c->dt / 1000.0f : 0.0f; // p dt / rho
    for (int j = 0; j < g->ny; j++)
        for (int i = 0; i < g->nx; i++) {
            size_t id = lq_idx(g, i, j, k);
            s->pr[id] = 0.0f;
            if (s->type[id] != LQC_FLUID) {
                s->diag[id] = 0.0f, s->rhs[id] = 0.0f;
                continue;
            }
            float diag = 0.0f, rhs = 0.0f, div = 0.0f;
            int full = 0;
            for (int q = 0; q < 6; q++) {
                int x = i + NB[q][0], y = j + NB[q][1], z = k + NB[q][2];
                size_t nb = lq_idx(g, x, y, z);
                int axis;
                size_t f = nb_face(g, i, j, k, q, &axis);
                float sgn = (q & 1) ? 1.0f : -1.0f;
                div += sgn * s->u[axis][f];
                uint8_t t = s->type[nb];
                if (t == LQC_SOLID) continue;
                if (t == LQC_FLUID) {
                    diag += 1.0f;
                    full++;
                } else {
                    float th = face_theta(s, id, nb);
                    s->theta[axis][f] = th;
                    diag += 1.0f / th;
                    if (sigma > 0.0f) {
                        float kap = (1.0f - th) * curvature(s, i, j, k) + th * curvature(s, x, y, z);
                        rhs += sigma * kap / th;
                    }
                }
            }
            rhs += -h * div;
            // divergence control: a crowded cell (more particles than seeded) expands, a sparse one inside contracts, at a
            // rate per second (not per substep: with 1 / dt more substeps made it stronger, and a wall impact blew up)
            float dens = (float)s->cnt[id] / ppc;
            float target = 0.0f;
            if (dens > 1.0f) target = s->set.compression * LQ_DENSITY_RATE * fminf(dens - 1.0f, 1.0f);
            else if (full == 6 && s->set.decompression > 0.0f) target = -s->set.decompression * LQ_DENSITY_RATE * (1.0f - dens);
            rhs += h * h * target;
            s->diag[id] = diag + 1e-6f;
            s->rhs[id] = rhs;
        }
}

// y = A x on the fluid cells
static void matvec_slice(void* arg, int k) {
    PresCtx* c = arg;
    LqSim* s = c->s;
    const LqGrid* g = &s->g;
    for (int j = 0; j < g->ny; j++)
        for (int i = 0; i < g->nx; i++) {
            size_t id = lq_idx(g, i, j, k);
            if (s->type[id] != LQC_FLUID) {
                c->y[id] = 0.0f;
                continue;
            }
            float v = s->diag[id] * c->x[id];
            for (int q = 0; q < 6; q++) {
                size_t nb = lq_idx(g, i + NB[q][0], j + NB[q][1], k + NB[q][2]);
                if (s->type[nb] == LQC_FLUID) v -= c->x[nb];
            }
            c->y[id] = v;
        }
}

// Dot products by slices, summed in slice order (deterministic)
static void dot_slice(void* arg, int k) {
    PresCtx* c = arg;
    LqSim* s = c->s;
    const LqGrid* g = &s->g;
    double sum = 0.0;
    for (int j = 0; j < g->ny; j++)
        for (int i = 0; i < g->nx; i++) {
            size_t id = lq_idx(g, i, j, k);
            if (s->type[id] == LQC_FLUID) sum += (double)c->x[id] * (double)c->y[id];
        }
    c->partial[k] = sum;
}

static double dot(LqSim* s, float* x, float* y, double* partial) {
    PresCtx c = { s, 0, partial, x, y, 0, 0, 0 };
    lq_for(s->g.nz, (size_t)s->g.nx * s->g.ny * s->g.nz, dot_slice, &c);
    double sum = 0.0;
    for (int k = 0; k < s->g.nz; k++) sum += partial[k];
    return sum;
}

typedef struct AxpyCtx {
    LqSim* s;
    float *x, *y, *z;
    float a;
    int mode;
} AxpyCtx;

// mode 0: x += a y; 1: x = y + a x (the CG's direction update); 2: x = y + a z (search direction from z)
static void axpy_slice(void* arg, int k) {
    AxpyCtx* c = arg;
    const LqGrid* g = &c->s->g;
    for (int j = 0; j < g->ny; j++)
        for (int i = 0; i < g->nx; i++) {
            size_t id = lq_idx(g, i, j, k);
            if (c->s->type[id] != LQC_FLUID) continue;
            if (c->mode == 0) c->x[id] += c->a * c->y[id];
            else c->x[id] = c->y[id] + c->a * c->x[id];
        }
}

static void axpy(LqSim* s, float* x, float a, float* y, int mode) {
    AxpyCtx c = { s, x, y, NULL, a, mode };
    lq_for(s->g.nz, (size_t)s->g.nx * s->g.ny * s->g.nz, axpy_slice, &c);
}

// --- Multigrid preconditioner (McAdams et al. 2010) -------------------------------------------------------------------
// Level 0 is the grid itself (its types, its diagonal with the free surface's 1/theta, its index space); a coarser
// cell is air if any of its 8 children is air, else liquid if any is liquid, else solid; its diagonal counts the
// non-solid neighbours. A V-cycle of red-black Gauss-Seidel (red then black before, black then red after: symmetric,
// as CG needs), the trilinear prolongation and its transpose for the restriction.
static inline size_t lidx(const LqLevel* L, int i, int j, int k) { return (size_t)i + (size_t)L->sx * ((size_t)j + (size_t)L->sy * k); }

// Small levels run on the caller (waking the pool costs more than the work)
static void lq_for(int count, size_t work, void (*fn)(void*, int), void* arg) {
    if (work < 40000) {
        for (int i = 0; i < count; i++) fn(arg, i);
    } else tl_parallel_for(count, fn, arg);
}

static void mg_setup(LqSim* s) {
    LqLevel* L0 = &s->mg[0];
    L0->type = s->type;
    L0->d = s->diag;
    for (int l = 1; l < s->mg_levels; l++) {
        LqLevel *F = &s->mg[l - 1], *C = &s->mg[l];
        for (int k = 0; k < C->nz; k++)
            for (int j = 0; j < C->ny; j++)
                for (int i = 0; i < C->nx; i++) {
                    bool air = false, fluid = false;
                    for (int c = 0; c < 8; c++) {
                        int x = 2 * i + (c & 1), y = 2 * j + ((c >> 1) & 1), z = 2 * k + (c >> 2);
                        if (x >= F->nx || y >= F->ny || z >= F->nz) continue;
                        uint8_t t = F->type[lidx(F, x, y, z)];
                        air |= t == LQC_AIR;
                        fluid |= t == LQC_FLUID;
                    }
                    C->type[lidx(C, i, j, k)] = air ? LQC_AIR : fluid ? LQC_FLUID : LQC_SOLID;
                }
        for (int k = 0; k < C->nz; k++)
            for (int j = 0; j < C->ny; j++)
                for (int i = 0; i < C->nx; i++) {
                    float d = 1e-6f;
                    for (int q = 0; q < 6; q++) {
                        int x = i + NB[q][0], y = j + NB[q][1], z = k + NB[q][2];
                        if (x < 0 || y < 0 || z < 0 || x >= C->nx || y >= C->ny || z >= C->nz) continue;
                        if (C->type[lidx(C, x, y, z)] != LQC_SOLID) d += 1.0f;
                    }
                    C->d[lidx(C, i, j, k)] = d;
                }
    }
}

typedef struct MgCtx {
    LqSim* s;
    int level;
    int color;
} MgCtx;

static void gs_slice(void* arg, int k) {
    MgCtx* c = arg;
    LqLevel* L = &c->s->mg[c->level];
    size_t sx = (size_t)L->sx, sxy = (size_t)L->sx * L->sy;
    for (int j = 0; j < L->ny; j++)
        for (int i = (j + k + c->color) & 1; i < L->nx; i += 2) {
            size_t id = lidx(L, i, j, k);
            if (L->type[id] != LQC_FLUID) continue;
            float sum = L->b[id];
            if (i > 0 && L->type[id - 1] == LQC_FLUID) sum += L->x[id - 1];
            if (i < L->nx - 1 && L->type[id + 1] == LQC_FLUID) sum += L->x[id + 1];
            if (j > 0 && L->type[id - sx] == LQC_FLUID) sum += L->x[id - sx];
            if (j < L->ny - 1 && L->type[id + sx] == LQC_FLUID) sum += L->x[id + sx];
            if (k > 0 && L->type[id - sxy] == LQC_FLUID) sum += L->x[id - sxy];
            if (k < L->nz - 1 && L->type[id + sxy] == LQC_FLUID) sum += L->x[id + sxy];
            L->x[id] = sum / L->d[id];
        }
}

static void gs(LqSim* s, int level, int color) {
    MgCtx c = { s, level, color };
    LqLevel* L = &s->mg[level];
    lq_for(L->nz, (size_t)L->nx * L->ny * L->nz, gs_slice, &c);
}

static void residual_slice(void* arg, int k) {
    MgCtx* c = arg;
    LqLevel* L = &c->s->mg[c->level];
    size_t sx = (size_t)L->sx, sxy = (size_t)L->sx * L->sy;
    for (int j = 0; j < L->ny; j++)
        for (int i = 0; i < L->nx; i++) {
            size_t id = lidx(L, i, j, k);
            if (L->type[id] != LQC_FLUID) {
                L->r[id] = 0.0f;
                continue;
            }
            float v = L->d[id] * L->x[id];
            if (i > 0 && L->type[id - 1] == LQC_FLUID) v -= L->x[id - 1];
            if (i < L->nx - 1 && L->type[id + 1] == LQC_FLUID) v -= L->x[id + 1];
            if (j > 0 && L->type[id - sx] == LQC_FLUID) v -= L->x[id - sx];
            if (j < L->ny - 1 && L->type[id + sx] == LQC_FLUID) v -= L->x[id + sx];
            if (k > 0 && L->type[id - sxy] == LQC_FLUID) v -= L->x[id - sxy];
            if (k < L->nz - 1 && L->type[id + sxy] == LQC_FLUID) v -= L->x[id + sxy];
            L->r[id] = L->b[id] - v;
        }
}

// coarse b = 1/2 P^T r (the trilinear prolongation's transpose; 4 from the doubled spacing, 1/8 its weights' sum)
static void restrict_slice(void* arg, int k) {
    MgCtx* c = arg;
    LqLevel *F = &c->s->mg[c->level], *C = &c->s->mg[c->level + 1];
    static const float W[4] = { 0.25f, 0.75f, 0.75f, 0.25f };
    for (int j = 0; j < C->ny; j++)
        for (int i = 0; i < C->nx; i++) {
            size_t id = lidx(C, i, j, k);
            C->x[id] = 0.0f;
            if (C->type[id] != LQC_FLUID) {
                C->b[id] = 0.0f;
                continue;
            }
            float sum = 0.0f;
            for (int dz = 0; dz < 4; dz++) {
                int z = 2 * k - 1 + dz;
                if (z < 0 || z >= F->nz) continue;
                for (int dy = 0; dy < 4; dy++) {
                    int y = 2 * j - 1 + dy;
                    if (y < 0 || y >= F->ny) continue;
                    float wyz = W[dy] * W[dz];
                    for (int dx = 0; dx < 4; dx++) {
                        int x = 2 * i - 1 + dx;
                        if (x < 0 || x >= F->nx) continue;
                        sum += W[dx] * wyz * F->r[lidx(F, x, y, z)];
                    }
                }
            }
            C->b[id] = 0.5f * sum;
        }
}

static void prolong_slice(void* arg, int k) {
    MgCtx* c = arg;
    LqLevel *F = &c->s->mg[c->level], *C = &c->s->mg[c->level + 1];
    for (int j = 0; j < F->ny; j++)
        for (int i = 0; i < F->nx; i++) {
            size_t id = lidx(F, i, j, k);
            if (F->type[id] != LQC_FLUID) continue;
            // the nearest coarse cell and the one beyond on each axis (3/4, 1/4)
            int ci = i >> 1, cj = j >> 1, ck = k >> 1;
            int oi = (i & 1) ? ci + 1 : ci - 1, oj = (j & 1) ? cj + 1 : cj - 1, ok = (k & 1) ? ck + 1 : ck - 1;
            float sum = 0.0f;
            for (int q = 0; q < 8; q++) {
                int x = (q & 1) ? oi : ci, y = (q & 2) ? oj : cj, z = (q & 4) ? ok : ck;
                if (x < 0 || y < 0 || z < 0 || x >= C->nx || y >= C->ny || z >= C->nz) continue;
                float w = ((q & 1) ? 0.25f : 0.75f) * ((q & 2) ? 0.25f : 0.75f) * ((q & 4) ? 0.25f : 0.75f);
                sum += w * C->x[lidx(C, x, y, z)];
            }
            F->x[id] += sum;
        }
}

static void zero_slice(void* arg, int k) {
    MgCtx* c = arg;
    LqLevel* L = &c->s->mg[c->level];
    for (int j = 0; j < L->ny; j++) memset(L->x + lidx(L, 0, j, k), 0, sizeof(float) * (size_t)L->nx);
}

static void vcycle(LqSim* s, int level) {
    LqLevel* L = &s->mg[level];
    size_t work = (size_t)L->nx * L->ny * L->nz;
    MgCtx c = { s, level, 0 };
    if (level == 0) lq_for(L->nz, work, zero_slice, &c); // coarser levels: x zeroed by the restriction
    if (level == s->mg_levels - 1) {
        for (int it = 0; it < 4; it++) gs(s, level, 0), gs(s, level, 1), gs(s, level, 1), gs(s, level, 0);
        return;
    }
    for (int it = 0; it < LQ_MG_SMOOTH; it++) gs(s, level, 0), gs(s, level, 1);
    lq_for(L->nz, work, residual_slice, &c);
    LqLevel* C = &s->mg[level + 1];
    lq_for(C->nz, (size_t)C->nx * C->ny * C->nz * 8, restrict_slice, &c);
    vcycle(s, level + 1);
    lq_for(L->nz, work, prolong_slice, &c);
    for (int it = 0; it < LQ_MG_SMOOTH; it++) gs(s, level, 1), gs(s, level, 0);
}

// z = M^-1 r (level 0 works in the grid's arrays: b = r, x = z)
static void precondition(LqSim* s, float* r, float* z) {
    LqLevel* L0 = &s->mg[0];
    L0->b = r;
    L0->x = z;
    vcycle(s, 0);
}
static void solve_pressure(LqSim* s, float dt) {
    const LqGrid* g = &s->g;
    double* partial = malloc(sizeof(double) * (size_t)g->nz);
    if (!partial) return;
    PresCtx c = { s, dt, partial, NULL, NULL, 0, 0, 0 };
    for (int a = 0; a < 3; a++)
        for (size_t i = 0; i < g->nodes; i++) s->theta[a][i] = 1.0f;
    tl_parallel_for(g->nz, assemble_slice, &c);
    mg_setup(s);
    // r = b, x = 0
    memcpy(s->cr, s->rhs, g->nodes * 4);
    double bnorm = sqrt(dot(s, s->cr, s->cr, partial));
    s->stats.cg_iterations = 0;
    s->stats.cg_residual = 0.0f;
    if (bnorm < 1e-12) {
        free(partial);
        return;
    }
    precondition(s, s->cr, s->cz);
    memcpy(s->cd, s->cz, g->nodes * 4);
    double rz = dot(s, s->cr, s->cz, partial);
    int maxit = s->set.pressure_iterations > 0 ? s->set.pressure_iterations : 60;
    double tol = s->set.pressure_tolerance > 0.0f ? s->set.pressure_tolerance : 1e-4;
    double res = 1.0;
    int it;
    for (it = 0; it < maxit; it++) {
        c.x = s->cd, c.y = s->cq;
        lq_for(g->nz, (size_t)g->nx * g->ny * g->nz, matvec_slice, &c);
        double dq = dot(s, s->cd, s->cq, partial);
        if (fabs(dq) < 1e-30) break;
        float alpha = (float)(rz / dq);
        axpy(s, s->pr, alpha, s->cd, 0);
        axpy(s, s->cr, -alpha, s->cq, 0);
        res = sqrt(dot(s, s->cr, s->cr, partial)) / bnorm;
        if (res < tol) {
            it++;
            break;
        }
        precondition(s, s->cr, s->cz);
        double rz2 = dot(s, s->cr, s->cz, partial);
        float beta = (float)(rz2 / rz);
        rz = rz2;
        axpy(s, s->cd, beta, s->cz, 1); // d = z + beta d
    }
    s->stats.cg_iterations = it;
    s->stats.cg_residual = (float)res;
    free(partial);
}

// u -= grad p on the faces next to the liquid (the ghost pressure across the free surface)
static void project_slice(void* arg, int k) {
    PresCtx* c = arg;
    LqSim* s = c->s;
    const LqGrid* g = &s->g;
    float inv_h = 1.0f / g->h;
    float sigma = s->set.surface_tension > 0.0f ? s->set.surface_tension * c->dt / 1000.0f : 0.0f;
    for (int j = 0; j < g->sy; j++)
        for (int i = 0; i < g->sx; i++) {
            size_t id = lq_idx(g, i, j, k);
            for (int a = 0; a < 3; a++) {
                size_t lo, hi;
                bool hl, hh;
                face_cells(g, a, i, j, k, &lo, &hi, &hl, &hh);
                if (!hl || !hh) continue;
                uint8_t tl = s->type[lo], th = s->type[hi];
                if (tl == LQC_SOLID || th == LQC_SOLID) continue;
                if (tl != LQC_FLUID && th != LQC_FLUID) continue;
                float dp;
                if (tl == LQC_FLUID && th == LQC_FLUID) dp = s->pr[hi] - s->pr[lo];
                else {
                    float t = s->theta[a][id];
                    float qi = 0.0f;
                    if (sigma > 0.0f) {
                        int li = i - (a == 0), lj = j - (a == 1), lk = k - (a == 2);
                        float kl = curvature(s, li, lj, lk), kh = curvature(s, i, j, k);
                        qi = sigma * (tl == LQC_FLUID ? (1.0f - t) * kl + t * kh : t * kl + (1.0f - t) * kh);
                    }
                    dp = tl == LQC_FLUID ? (qi - s->pr[lo]) / t : (s->pr[hi] - qi) / t;
                }
                s->u[a][id] -= dp * inv_h;
            }
        }
}

// ---------------------------------------------------------------------------------------------------------------------
// G2P and advection
// ---------------------------------------------------------------------------------------------------------------------

// Trilinear sample of an a-face array at a grid position (cells); grad: the gradient (per cell) when not NULL
static inline float sample_face(const LqGrid* g, const float* f, int a, float gx, float gy, float gz, float* grad) {
    float o[3] = { gx - (a == 0 ? 0.0f : 0.5f), gy - (a == 1 ? 0.0f : 0.5f), gz - (a == 2 ? 0.0f : 0.5f) };
    int b[3];
    float t[3];
    int lim[3] = { g->sx - 2, g->sy - 2, g->sz - 2 };
    for (int d = 0; d < 3; d++) {
        b[d] = (int)floorf(o[d]);
        if (b[d] < 0) b[d] = 0, o[d] = 0.0f;
        if (b[d] > lim[d]) b[d] = lim[d], o[d] = (float)lim[d] + 1.0f;
        t[d] = o[d] - (float)b[d];
    }
    float v = 0.0f, gr[3] = { 0, 0, 0 };
    for (int q = 0; q < 8; q++) {
        int dx = q & 1, dy = (q >> 1) & 1, dz = q >> 2;
        float wx = dx ? t[0] : 1.0f - t[0], wy = dy ? t[1] : 1.0f - t[1], wz = dz ? t[2] : 1.0f - t[2];
        float val = f[lq_idx(g, b[0] + dx, b[1] + dy, b[2] + dz)];
        v += wx * wy * wz * val;
        if (grad) {
            gr[0] += (dx ? 1.0f : -1.0f) * wy * wz * val;
            gr[1] += wx * (dy ? 1.0f : -1.0f) * wz * val;
            gr[2] += wx * wy * (dz ? 1.0f : -1.0f) * val;
        }
    }
    if (grad) grad[0] = gr[0], grad[1] = gr[1], grad[2] = gr[2];
    return v;
}

// Trilinear sample of a cell-centered array
static inline float sample_cell(const LqGrid* g, const float* f, float gx, float gy, float gz) {
    float o[3] = { gx - 0.5f, gy - 0.5f, gz - 0.5f };
    int b[3];
    float t[3];
    int lim[3] = { g->nx - 2, g->ny - 2, g->nz - 2 };
    for (int d = 0; d < 3; d++) {
        b[d] = (int)floorf(o[d]);
        if (b[d] < 0) b[d] = 0, o[d] = 0.0f;
        if (b[d] > lim[d]) b[d] = lim[d], o[d] = (float)lim[d] + 1.0f;
        t[d] = o[d] - (float)b[d];
    }
    float v = 0.0f;
    for (int q = 0; q < 8; q++) {
        int dx = q & 1, dy = (q >> 1) & 1, dz = q >> 2;
        v += (dx ? t[0] : 1.0f - t[0]) * (dy ? t[1] : 1.0f - t[1]) * (dz ? t[2] : 1.0f - t[2]) *
             f[lq_idx(g, b[0] + dx, b[1] + dy, b[2] + dz)];
    }
    return v;
}

typedef struct PartCtx {
    LqSim* s;
    float dt;
    uint8_t* dead;
    uint8_t* ball; // ballistic this substep (spray)
} PartCtx;

static void g2p_chunk(void* arg, int ch) {
    PartCtx* c = arg;
    LqSim* s = c->s;
    const LqGrid* g = &s->g;
    float inv = 1.0f / g->h, fr = s->set.flip_ratio;
    int a0 = ch * CHUNK, a1 = imin(a0 + CHUNK, s->p.count);
    // viscous damping of the affine part's strain (very viscous liquids keep their shape: the symmetric part of C decays
    // implicitly; the rotation stays)
    float k0 = c->dt * inv * inv * 4.0f;
    float cmax = 1.0f / c->dt;
    for (int p = a0; p < a1; p++) {
        float gx = (s->p.px[p] - g->origin.x) * inv, gy = (s->p.py[p] - g->origin.y) * inv, gz = (s->p.pz[p] - g->origin.z) * inv;
        // a particle with no liquid next to its cell is spray: ballistic this substep (an isolated cell's projection
        // and FLIP's delta fed a lone particle at a wall until it ran away at 100 m/s)
        int ci = imin(imax((int)floorf(gx), 1), g->nx - 2), cj = imin(imax((int)floorf(gy), 1), g->ny - 2);
        int ck = imin(imax((int)floorf(gz), 1), g->nz - 2);
        bool alone = true;
        for (int q = 0; q < 6 && alone; q++) alone = s->type[lq_idx(g, ci + NB[q][0], cj + NB[q][1], ck + NB[q][2])] != LQC_FLUID;
        c->ball[p] = (uint8_t)alone;
        if (alone) {
            s->p.vx[p] += s->gravity.x * c->dt, s->p.vy[p] += s->gravity.y * c->dt, s->p.vz[p] += s->gravity.z * c->dt;
            memset(s->p.c + 9 * (size_t)p, 0, 9 * sizeof(float));
            continue;
        }
        float v[3], dv[3], C[9];
        for (int a = 0; a < 3; a++) {
            float gr[3];
            v[a] = sample_face(g, s->u[a], a, gx, gy, gz, gr);
            dv[a] = v[a] - sample_face(g, s->uold[a], a, gx, gy, gz, NULL);
            C[3 * a + 0] = gr[0] * inv, C[3 * a + 1] = gr[1] * inv, C[3 * a + 2] = gr[2] * inv;
        }
        float nu = s->p.visc[p];
        if (nu > 1e-4f) {
            float damp = 1.0f / (1.0f + nu * k0);
            for (int a = 0; a < 3; a++)
                for (int b = a; b < 3; b++) {
                    float sym = 0.5f * (C[3 * a + b] + C[3 * b + a]), anti = 0.5f * (C[3 * a + b] - C[3 * b + a]);
                    C[3 * a + b] = sym * damp + anti;
                    C[3 * b + a] = sym * damp - anti;
                }
        }
        // a velocity gradient that would fold a cell in one substep is noise: the affine part is limited to 1 / dt
        float cn = 0.0f;
        for (int e = 0; e < 9; e++) cn += C[e] * C[e];
        if (cn > cmax * cmax) {
            float k = cmax / sqrtf(cn);
            for (int e = 0; e < 9; e++) C[e] *= k;
        }
        float pv[3] = { s->p.vx[p], s->p.vy[p], s->p.vz[p] };
        for (int a = 0; a < 3; a++) v[a] = v[a] + fr * (pv[a] + dv[a] - v[a]);
        s->p.vx[p] = v[0], s->p.vy[p] = v[1], s->p.vz[p] = v[2];
        memcpy(s->p.c + 9 * (size_t)p, C, sizeof C);
    }
}

static inline vec3 grid_vel(const LqSim* s, vec3 x) {
    const LqGrid* g = &s->g;
    float inv = 1.0f / g->h;
    float gx = (x.x - g->origin.x) * inv, gy = (x.y - g->origin.y) * inv, gz = (x.z - g->origin.z) * inv;
    return v3(sample_face(g, s->u[0], 0, gx, gy, gz, NULL), sample_face(g, s->u[1], 1, gx, gy, gz, NULL),
              sample_face(g, s->u[2], 2, gx, gy, gz, NULL));
}

// Distance to the solids at a world position (the domain's closed walls included)
static float solid_dist(const LqSim* s, vec3 x) {
    const LqGrid* g = &s->g;
    float inv = 1.0f / g->h;
    float d = sample_cell(g, s->src.sphi, (x.x - g->origin.x) * inv, (x.y - g->origin.y) * inv, (x.z - g->origin.z) * inv);
    float lo[3] = { g->origin.x + g->h, g->origin.y + g->h, g->origin.z + g->h };
    float hi[3] = { lo[0] + g->rx * g->h, lo[1] + g->ry * g->h, lo[2] + g->rz * g->h };
    float xs[3] = { x.x, x.y, x.z };
    for (int a = 0; a < 3; a++) {
        if (s->set.borders & (1 << (2 * a))) d = fminf(d, xs[a] - lo[a]);
        if (s->set.borders & (2 << (2 * a))) d = fminf(d, hi[a] - xs[a]);
    }
    return d;
}

static void advect_chunk(void* arg, int ch) {
    PartCtx* c = arg;
    LqSim* s = c->s;
    const LqGrid* g = &s->g;
    float dt = c->dt, h = g->h;
    float margin = 0.1f * h;
    float lo[3] = { g->origin.x + h, g->origin.y + h, g->origin.z + h };
    float hi[3] = { lo[0] + g->rx * h, lo[1] + g->ry * h, lo[2] + g->rz * h };
    int a0 = ch * CHUNK, a1 = imin(a0 + CHUNK, s->p.count);
    for (int p = a0; p < a1; p++) {
        vec3 x = v3(s->p.px[p], s->p.py[p], s->p.pz[p]);
        if (c->ball[p]) x = v3_add(x, v3_scale(v3(s->p.vx[p], s->p.vy[p], s->p.vz[p]), dt)); // spray: its own velocity
        else {
            vec3 v1 = grid_vel(s, x);
            vec3 xm = v3_add(x, v3_scale(v1, 0.5f * dt));
            vec3 v2 = grid_vel(s, xm);
            x = v3_add(x, v3_scale(v2, dt));
        }
        // solids: pushed out along the distance's gradient, the velocity into them removed
        float d = solid_dist(s, x);
        if (d < margin) {
            float e = 0.25f * h;
            vec3 n = v3(solid_dist(s, v3(x.x + e, x.y, x.z)) - solid_dist(s, v3(x.x - e, x.y, x.z)),
                        solid_dist(s, v3(x.x, x.y + e, x.z)) - solid_dist(s, v3(x.x, x.y - e, x.z)),
                        solid_dist(s, v3(x.x, x.y, x.z + e)) - solid_dist(s, v3(x.x, x.y, x.z - e)));
            float nl = v3_len(n);
            if (nl > 1e-12f) {
                n = v3_scale(n, 1.0f / nl);
                x = v3_add(x, v3_scale(n, margin - d));
                float vn = s->p.vx[p] * n.x + s->p.vy[p] * n.y + s->p.vz[p] * n.z;
                if (vn < 0.0f) s->p.vx[p] -= vn * n.x, s->p.vy[p] -= vn * n.y, s->p.vz[p] -= vn * n.z;
            }
        }
        float xs[3] = { x.x, x.y, x.z };
        bool out = false;
        for (int a = 0; a < 3; a++) {
            bool wl = (s->set.borders & (1 << (2 * a))) != 0, wh = (s->set.borders & (2 << (2 * a))) != 0;
            if (xs[a] < lo[a] + 1e-4f * h) {
                if (wl) xs[a] = lo[a] + 1e-4f * h;
                else out = true;
            }
            if (xs[a] > hi[a] - 1e-4f * h) {
                if (wh) xs[a] = hi[a] - 1e-4f * h;
                else out = true;
            }
        }
        s->p.px[p] = xs[0], s->p.py[p] = xs[1], s->p.pz[p] = xs[2];
        s->p.age[p] += dt;
        if (s->p.life[p] >= 0.0f) {
            s->p.life[p] -= dt;
            if (s->p.life[p] < 0.0f) out = true;
        }
        if (!isfinite(xs[0]) || !isfinite(xs[1]) || !isfinite(xs[2])) out = true;
        // outflow cells drain
        if (!out) {
            int i, j, k;
            cell_of(g, xs[0], xs[1], xs[2], &i, &j, &k);
            int f = s->src.flow[lq_idx(g, i, j, k)];
            if (f >= 0 && f < s->flow_count && s->flows[f].behavior == LIQ_FLOW_OUTFLOW) out = true;
        }
        c->dead[p] = (uint8_t)out;
    }
}

static void compact(LqSim* s, const uint8_t* dead) {
    LqParticles* p = &s->p;
    int w = 0;
    for (int r = 0; r < p->count; r++) {
        if (dead[r]) continue;
        if (w != r) {
            p->px[w] = p->px[r], p->py[w] = p->py[r], p->pz[w] = p->pz[r], p->id[w] = p->id[r];
            p->vx[w] = p->vx[r], p->vy[w] = p->vy[r], p->vz[w] = p->vz[r];
            memcpy(p->c + 9 * (size_t)w, p->c + 9 * (size_t)r, 9 * sizeof(float));
            p->visc[w] = p->visc[r], p->age[w] = p->age[r], p->life[w] = p->life[r];
        }
        w++;
    }
    p->count = w;
}

// ---------------------------------------------------------------------------------------------------------------------
// Emission
// ---------------------------------------------------------------------------------------------------------------------

static void recount(LqSim* s) {
    const LqGrid* g = &s->g;
    memset(s->cnt, 0, g->nodes * 4);
    for (int p = 0; p < s->p.count; p++) {
        int i, j, k;
        cell_of(g, s->p.px[p], s->p.py[p], s->p.pz[p], &i, &j, &k);
        s->cnt[lq_idx(g, i, j, k)]++;
    }
}

// The cell of a sort key (block-major)
static inline void key_cell(const LqGrid* g, uint32_t key, int* i, int* j, int* k) {
    uint32_t b = key >> 9, w = key & 511u;
    *i = (int)(b % (uint32_t)g->bx) * 8 + (int)(w & 7u);
    *j = (int)((b / (uint32_t)g->bx) % (uint32_t)g->by) * 8 + (int)((w >> 3) & 7u);
    *k = (int)(b / (uint32_t)(g->bx * g->by)) * 8 + (int)(w >> 6);
}

// The particles of the empty flow cells of a kind (geometry: once; inflow: every substep), in cell key order (the GPU
// numbers them the same way: the ids match)
void lq_emit(LqSim* s, bool geometry) {
    const LqGrid* g = &s->g;
    if (!s->flow_count) return;
    recount(s);
    int n = s->set.particles_per_axis < 1 ? 1 : s->set.particles_per_axis > 4 ? 4 : s->set.particles_per_axis;
    float sub = g->h / (float)n;
    uint32_t cells = (uint32_t)((size_t)g->nx * g->ny * g->nz);
    for (int pass = 0; pass < 2; pass++) {
        int add = 0;
        uint32_t seed = (uint32_t)s->step_index;
        for (uint32_t key = 0; key < cells; key++) {
            int i, j, k;
            key_cell(g, key, &i, &j, &k);
            if (i < 1 || j < 1 || k < 1 || i > g->rx || j > g->ry || k > g->rz) continue;
            size_t id = lq_idx(g, i, j, k);
            int f = s->src.flow[id];
            if (f < 0 || f >= s->flow_count) continue;
            const LqFlow* fl = &s->flows[f];
            if ((geometry ? fl->behavior != LIQ_FLOW_GEOMETRY : fl->behavior != LIQ_FLOW_INFLOW) || s->cnt[id] > 0 || s->src.solid[id]) continue;
            if (!pass) {
                add += n * n * n;
                continue;
            }
            for (int c = 0; c < n * n * n; c++) {
                int a = c % n, b = (c / n) % n, d = c / (n * n);
                uint32_t cell = (uint32_t)id;
                float jx = 0.15f + 0.7f * rnd01(cell, (uint32_t)c, seed * 3u + 0u);
                float jy = 0.15f + 0.7f * rnd01(cell, (uint32_t)c, seed * 3u + 1u);
                float jz = 0.15f + 0.7f * rnd01(cell, (uint32_t)c, seed * 3u + 2u);
                int q = s->p.count++;
                s->p.px[q] = g->origin.x + i * g->h + (a + jx) * sub;
                s->p.py[q] = g->origin.y + j * g->h + (b + jy) * sub;
                s->p.pz[q] = g->origin.z + k * g->h + (d + jz) * sub;
                s->p.id[q] = s->next_id++;
                s->p.vx[q] = s->src.fvel[0][id], s->p.vy[q] = s->src.fvel[1][id], s->p.vz[q] = s->src.fvel[2][id];
                memset(s->p.c + 9 * (size_t)q, 0, 9 * sizeof(float));
                s->p.visc[q] = fl->viscosity > 0.0f ? fl->viscosity : (s->set.use_viscosity ? s->set.viscosity : 0.0f);
                s->p.age[q] = 0.0f;
                s->p.life[q] = fl->lifetime > 0.0f ? fl->lifetime : -1.0f;
            }
        }
        if (!pass && (!add || !lq_particles_reserve(&s->p, s->p.count + add))) return;
    }
}

void lq_sim_seed(LqSim* s) {
    s->p.count = 0;
    s->ww.count = 0;
    s->next_id = 1;
    s->step_index = 0;
    lq_emit(s, true);
    lq_emit(s, false);
    s->geometry_done = true;
    lq_sort_particles(s);
}

// ---------------------------------------------------------------------------------------------------------------------
// Two-way coupling: the pressure's force on the buoyant bodies' cells
// ---------------------------------------------------------------------------------------------------------------------

void lq_body_forces_begin(LqSim* s) {
    for (int b = 0; s->bodies && b < s->body_cap; b++) memset(&s->bodies[b], 0, sizeof s->bodies[b]);
}

// The liquid's pressure (Pa, >= 0) at a point of a body's surface: each fluid cell around it extrapolated
// hydrostatically to the point (p + rho g.(x - c)), weighted by the inverse squared distance. 0 where no liquid is near
// (dry) or the extrapolation goes negative (above the water). pr is p dt / rho (liquid_solver.c's projection).
static float surface_pressure(const LqSim* s, vec3 x, float pscale) {
    const LqGrid* g = &s->g;
    int ci = (int)floorf((x.x - g->origin.x) / g->h), cj = (int)floorf((x.y - g->origin.y) / g->h);
    int ck = (int)floorf((x.z - g->origin.z) / g->h);
    float sw = 0.0f, sp = 0.0f;
    for (int dk = -1; dk <= 1; dk++)
        for (int dj = -1; dj <= 1; dj++)
            for (int di = -1; di <= 1; di++) {
                int i = ci + di, j = cj + dj, k = ck + dk;
                if (i < 0 || j < 0 || k < 0 || i >= g->sx || j >= g->sy || k >= g->sz) continue;
                size_t id = lq_idx(g, i, j, k);
                if (s->type[id] != LQC_FLUID) continue;
                vec3 c = v3(g->origin.x + (i + 0.5f) * g->h, g->origin.y + (j + 0.5f) * g->h, g->origin.z + (k + 0.5f) * g->h);
                vec3 dx = v3_sub(x, c);
                float p = s->pr[id] * pscale + 1000.0f * v3_dot(s->gravity, dx);
                float w = 1.0f / (v3_dot(dx, dx) + 0.25f * g->h * g->h);
                sp += w * p, sw += w;
            }
    if (sw <= 0.0f) return 0.0f;
    float p = sp / sw;
    return p > 0.0f ? p : 0.0f;
}

// One substep: the pressure integrated over each floating body's real surface (its triangles, sampled about every half
// cell: a continuous buoyancy, where the voxelized faces would step by rho g A h per layer of cells), times dt; the
// body's volume and the liquid's velocity next to it from its cells.
void lq_body_forces(LqSim* s, float dt) {
    const LqGrid* g = &s->g;
    if (!s->bodies || !s->src.body_cells || dt <= 0.0f) return;
    float pscale = 1000.0f / dt;
    for (int b = 0; b < s->body_cap; b++) s->bodies[b].volume = 0.0f;
    for (int k = 1; k <= g->rz; k++)
        for (int j = 1; j <= g->ry; j++)
            for (int i = 1; i <= g->rx; i++) {
                size_t id = lq_idx(g, i, j, k);
                int b = s->src.body[id];
                if (b < 0 || b >= s->body_cap) continue;
                LqBody* body = &s->bodies[b];
                body->volume += g->h * g->h * g->h;
                for (int q = 0; q < 6; q++) {
                    int ni = i + NB[q][0], nj = j + NB[q][1], nk = k + NB[q][2];
                    size_t nb = lq_idx(g, ni, nj, nk);
                    if (s->type[nb] != LQC_FLUID) continue;
                    vec3 u = v3(0.5f * (s->u[0][nb] + s->u[0][lq_idx(g, ni + 1, nj, nk)]), 0.5f * (s->u[1][nb] + s->u[1][lq_idx(g, ni, nj + 1, nk)]),
                                0.5f * (s->u[2][nb] + s->u[2][lq_idx(g, ni, nj, nk + 1)]));
                    body->u_acc = v3_add(body->u_acc, v3_scale(u, dt));
                    body->u_w += dt;
                }
            }
    for (int t = 0; t < s->nbtri; t++) {
        int b = s->btri_body[t];
        if (b < 0 || b >= s->body_cap) continue;
        LqBody* body = &s->bodies[b];
        const float* tr = s->btri + 9 * (size_t)t;
        vec3 a = v3(tr[0], tr[1], tr[2]), e1 = v3(tr[3] - tr[0], tr[4] - tr[1], tr[5] - tr[2]), e2 = v3(tr[6] - tr[0], tr[7] - tr[1], tr[8] - tr[2]);
        vec3 n = v3_cross(e1, e2);
        float area = 0.5f * v3_len(n);
        if (area <= 0.0f) continue;
        n = v3_scale(n, 0.5f / area); // unit
        float edge = fmaxf(v3_len(e1), fmaxf(v3_len(e2), v3_len(v3_sub(e2, e1))));
        int N = (int)ceilf(edge / (0.5f * g->h));
        N = N < 1 ? 1 : N > 48 ? 48 : N;
        float sub = area / (float)(N * N);
        // the N^2 sub-triangles' centroids: (i + 1/3, j + 1/3) up and (i + 2/3, j + 2/3) down, in units of 1/N
        for (int i = 0; i < N; i++)
            for (int j = 0; i + j < N; j++)
                for (int up = 0; up < 2; up++) {
                    if (up && i + j + 2 > N) continue;
                    float u = ((float)i + (up ? 2.0f : 1.0f) / 3.0f) / (float)N, v = ((float)j + (up ? 2.0f : 1.0f) / 3.0f) / (float)N;
                    vec3 x = v3_add(a, v3_add(v3_scale(e1, u), v3_scale(e2, v)));
                    float p = surface_pressure(s, x, pscale);
                    body->area_acc += sub * dt;
                    if (p <= 0.0f) continue;
                    vec3 f = v3_scale(n, -p * sub);
                    body->f_acc = v3_add(body->f_acc, v3_scale(f, dt));
                    body->p_acc = v3_add(body->p_acc, v3_scale(x, p * sub * dt));
                    body->w_acc += p * sub * dt;
                    body->wet_acc += sub * dt;
                }
    }
    for (int b = 0; b < s->body_cap; b++)
        if (s->bodies[b].volume > 0.0f) s->bodies[b].t_acc += dt;
}

// The frame's means, and each body's waterline area (its columns of cells)
void lq_body_forces_end(LqSim* s) {
    const LqGrid* g = &s->g;
    if (!s->bodies) return;
    for (int b = 0; b < s->body_cap; b++) {
        LqBody* body = &s->bodies[b];
        body->force = body->t_acc > 0.0f ? v3_scale(body->f_acc, 1.0f / body->t_acc) : v3(0, 0, 0);
        body->point = body->w_acc > 0.0f ? v3_scale(body->p_acc, 1.0f / body->w_acc) : v3(0, 0, 0);
        body->fluid_vel = body->u_w > 0.0f ? v3_scale(body->u_acc, 1.0f / body->u_w) : v3(0, 0, 0);
        body->wet = body->area_acc > 0.0f ? body->wet_acc / body->area_acc : 0.0f;
        body->area = 0.0f;
    }
    if (!s->src.body_cells) return;
    for (int j = 1; j <= g->ry; j++)
        for (int i = 1; i <= g->rx; i++) {
            int last = -1;
            for (int k = 1; k <= g->rz; k++) {
                int b = s->src.body[lq_idx(g, i, j, k)];
                if (b < 0 || b >= s->body_cap || b == last) continue;
                s->bodies[b].area += g->h * g->h;
                last = b;
            }
        }
}

// ---------------------------------------------------------------------------------------------------------------------
// Step
// ---------------------------------------------------------------------------------------------------------------------

float lq_max_speed(const LqSim* s) {
    float m = 0.0f;
    for (int p = 0; p < s->p.count; p++) {
        float v2 = s->p.vx[p] * s->p.vx[p] + s->p.vy[p] * s->p.vy[p] + s->p.vz[p] * s->p.vz[p];
        if (v2 > m) m = v2;
    }
    return sqrtf(m);
}

static double now_ms(void) { return tl_time_seconds() * 1000.0; }

static void substep(LqSim* s, float dt) {
    SortCtx sc = { s };
    double t0 = now_ms();
    lq_sort_particles(s);
    double t1 = now_ms();
    p2g(s);
    tl_parallel_for(s->g.sz, classify_slice, &sc);
    tl_parallel_for(s->g.nz, phi_slice, &sc);
    // the old velocities extrapolated like the new ones (FLIP's delta reads both outside the liquid)
    extrapolate(s, s->u, 2);
    for (int a = 0; a < 3; a++) memcpy(s->uold[a], s->u[a], s->g.nodes * 4);
    double t2 = now_ms();
    FaceCtx fc = { s, dt };
    tl_parallel_for(s->g.sz, forces_bc_slice, &fc);
    bool visc = false;
    for (int p = 0; p < s->p.count && !visc; p += 64) visc = s->p.visc[p] > 0.0f;
    if (visc || (s->set.use_viscosity && s->set.viscosity > 0.0f)) {
        float* us[3];
        bool ok = true;
        for (int a = 0; a < 3; a++) ok &= (us[a] = malloc(s->g.nodes * 4)) != NULL;
        if (ok) {
            for (int a = 0; a < 3; a++) memcpy(us[a], s->u[a], s->g.nodes * 4);
            int iters = s->set.viscosity_iterations > 0 ? s->set.viscosity_iterations : 30;
            for (int it = 0; it < iters; it++)
                for (int col = 0; col < 2; col++) {
                    ViscCtx vc = { s, dt, col, us };
                    tl_parallel_for(s->g.sz, visc_slice, &vc);
                }
        }
        for (int a = 0; a < 3; a++) free(us[a]);
    }
    solve_pressure(s, dt);
    PresCtx pc = { s, dt, NULL, NULL, NULL, 0, 0, 0 };
    tl_parallel_for(s->g.sz, project_slice, &pc);
    lq_body_forces(s, dt);
    s->stats.last_dt = dt;
    double t3 = now_ms();
    int layers = (int)ceilf(s->set.cfl) + 2;
    extrapolate(s, s->u, layers);
    extrapolate(s, s->uold, layers);
    uint8_t* dead = calloc((size_t)(s->p.count ? s->p.count : 1), 1);
    uint8_t* ball = calloc((size_t)(s->p.count ? s->p.count : 1), 1);
    PartCtx c = { s, dt, dead, ball };
    int chunks = (s->p.count + CHUNK - 1) / CHUNK;
    if (dead && ball) {
        tl_parallel_for(chunks, g2p_chunk, &c);
        tl_parallel_for(chunks, advect_chunk, &c);
        compact(s, dead);
    }
    free(dead), free(ball);
    s->step_index++;
    lq_emit(s, false);
    double t4 = now_ms();
    s->stats.ms_sort += t1 - t0, s->stats.ms_p2g += t2 - t1, s->stats.ms_pressure += t3 - t2, s->stats.ms_g2p += t4 - t3;
}

void lq_sim_step_frame(LqSim* s) {
    double t0 = now_ms();
    float frame_dt = s->set.time_scale / (s->fps > 0.0f ? s->fps : 24.0f);
    int smin = s->set.substeps_min > 0 ? s->set.substeps_min : 1, smax = s->set.substeps_max >= smin ? s->set.substeps_max : smin;
    float t = 0.0f;
    s->stats.substeps = 0;
    lq_body_forces_begin(s);
    s->stats.ms_sort = s->stats.ms_p2g = s->stats.ms_pressure = s->stats.ms_g2p = 0.0;
    float cfl = s->set.cfl > 0.1f ? s->set.cfl : 1.0f;
    while (t < frame_dt * 0.9999f && s->stats.substeps < smax) {
        float vmax = lq_max_speed(s) + sqrtf(fmaxf(v3_len(s->gravity), 1e-6f) * s->g.h);
        float dt = cfl * s->g.h / vmax;
        dt = clampf_(dt, frame_dt / (float)smax, frame_dt / (float)smin);
        if (t + dt > frame_dt) dt = frame_dt - t;
        if (s->stats.substeps == smax - 1) dt = frame_dt - t;
        substep(s, dt);
        t += dt;
        s->stats.substeps++;
    }
    lq_sort_particles(s); // the state at the frame: sorted (the surface and the display read cells)
    lq_body_forces_end(s);
    s->frame++;
    s->stats.max_speed = lq_max_speed(s);
    int fluid = 0;
    for (size_t i = 0; i < s->g.nodes; i++) fluid += s->type[i] == LQC_FLUID;
    s->stats.fluid_cells = fluid;
    s->stats.ms_total = now_ms() - t0;
}

float lq_cell_divergence(const LqSim* s, int i, int j, int k) {
    const LqGrid* g = &s->g;
    float d = 0.0f;
    for (int a = 0; a < 3; a++) {
        size_t lo = lq_idx(g, i, j, k), hi = lq_idx(g, i + (a == 0), j + (a == 1), k + (a == 2));
        d += s->u[a][hi] - s->u[a][lo];
    }
    return d / g->h;
}

uint64_t lq_state_hash(const LqSim* s) {
    uint64_t h = 1469598103934665603ull;
#define H(ptr, bytes)                                                                                                       \
    do {                                                                                                                    \
        const uint8_t* q = (const uint8_t*)(ptr);                                                                           \
        for (size_t z = 0; z < (size_t)(bytes); z++) h = (h ^ q[z]) * 1099511628211ull;                                     \
    } while (0)
    size_t n = (size_t)s->p.count;
    H(&s->p.count, sizeof s->p.count);
    H(s->p.px, n * 4); H(s->p.py, n * 4); H(s->p.pz, n * 4); H(s->p.id, n * 4);
    H(s->p.vx, n * 4); H(s->p.vy, n * 4); H(s->p.vz, n * 4); H(s->p.c, n * 36);
#undef H
    return h;
}

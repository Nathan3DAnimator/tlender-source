// Whitewater: spray, foam and bubbles as secondary particles (Ihmsen et al. 2012, "Unified spray, foam and bubbles for
// particle-based fluids", the method of Mantaflow's secondary particles and LiquiGen's Whitewater node), once per frame
// from the liquid's particles (the CPU's, or the positions and velocities read back from the GPU).
//
// The particles are binned into the simulation's cells with integer sums (fixed-point velocities, atomic adds: the same
// result in any order, so the GPU's order inside a cell does not matter). Per cell: the mean velocity, the density, the
// surface normal (the density's gradient) and Ihmsen's potentials: trapped air (the velocity differences of the
// neighbours, larger where they move toward each other), wave crests (the curvature of convex surfaces moving outward)
// and the kinetic energy. Emission = energy * (trapped air rate + wave crest rate) * dt, its fraction by a hash of the
// frame and the cell; the new ones start in their cell with its velocity. Each whitewater particle then is spray (few
// liquid particles around: ballistic with air drag), bubble (inside: buoyancy against gravity and drag toward the
// liquid) or foam (at the surface: carried by the liquid, ageing), and dies when its life ends, it leaves the domain or
// enters a solid.
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "liquid_internal.h"
#include "platform.h"

#define WW_VSCALE 1024.0f // fixed point of the binned velocities
#define WW_VMAX 100.0f

struct LqWwScratch {
    size_t nodes;
    int32_t* cnt;
    int32_t* vs[3];   // fixed-point velocity sums
    float* v[3];      // mean velocity (fluid cells)
    float* n[3];      // surface normal (unit, 0 inside)
    uint8_t* surf;    // 1 at the surface
    int32_t* emit;    // new particles of each cell, then their first index
};

static uint32_t ww_hash(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}
static float ww_rnd(uint32_t a, uint32_t b, uint32_t c) {
    uint32_t h = ww_hash(a * 0x9E3779B1u ^ ww_hash(b + 0x85EBCA77u * c));
    return (float)(h >> 8) * (1.0f / 16777216.0f);
}

void lq_ww_scratch_free(LqSim* s) {
    struct LqWwScratch* w = s->wws;
    if (!w) return;
    free(w->cnt), free(w->surf), free(w->emit);
    for (int a = 0; a < 3; a++) free(w->vs[a]), free(w->v[a]), free(w->n[a]);
    free(w);
    s->wws = NULL;
}

static struct LqWwScratch* scratch(LqSim* s) {
    if (s->wws && s->wws->nodes == s->g.nodes) return s->wws;
    lq_ww_scratch_free(s);
    struct LqWwScratch* w = calloc(1, sizeof *w);
    if (!w) return NULL;
    size_t n = s->g.nodes;
    w->nodes = n;
    w->cnt = malloc(n * 4), w->surf = malloc(n), w->emit = malloc(n * 4);
    bool ok = w->cnt && w->surf && w->emit;
    for (int a = 0; a < 3; a++) {
        w->vs[a] = malloc(n * 4), w->v[a] = malloc(n * 4), w->n[a] = malloc(n * 4);
        ok = ok && w->vs[a] && w->v[a] && w->n[a];
    }
    s->wws = w;
    if (!ok) {
        lq_ww_scratch_free(s);
        return NULL;
    }
    return w;
}

typedef struct WwCtx {
    LqSim* s;
    struct LqWwScratch* w;
    const LqWwInput* in;
    const LiquidSettings* ls;
    float dt;
    uint32_t frame;
    int chunk;
    int ppc;          // particles of a full cell
    int new_count;    // first index of the new ones
    float lt_scale;
} WwCtx;

static inline bool cell_of(const LqGrid* g, float x, float y, float z, int* i, int* j, int* k) {
    *i = (int)floorf((x - g->origin.x) / g->h);
    *j = (int)floorf((y - g->origin.y) / g->h);
    *k = (int)floorf((z - g->origin.z) / g->h);
    return *i >= 1 && *j >= 1 && *k >= 1 && *i <= g->rx && *j <= g->ry && *k <= g->rz;
}

static void bin_chunk(void* arg, int c) {
    WwCtx* x = arg;
    const LqGrid* g = &x->s->g;
    struct LqWwScratch* w = x->w;
    int a = c * x->chunk, b = a + x->chunk;
    if (b > x->in->count) b = x->in->count;
    for (int p = a; p < b; p++) {
        int i, j, k;
        if (!cell_of(g, x->in->px[p], x->in->py[p], x->in->pz[p], &i, &j, &k)) continue;
        size_t id = lq_idx(g, i, j, k);
        tl_atomic_add(&w->cnt[id], 1);
        const float v[3] = { x->in->vx[p], x->in->vy[p], x->in->vz[p] };
        for (int q = 0; q < 3; q++) {
            float t = v[q] < -WW_VMAX ? -WW_VMAX : v[q] > WW_VMAX ? WW_VMAX : v[q];
            tl_atomic_add(&w->vs[q][id], (int32_t)lrintf(t * WW_VSCALE));
        }
    }
}

static void mean_slice(void* arg, int k) {
    WwCtx* x = arg;
    const LqGrid* g = &x->s->g;
    struct LqWwScratch* w = x->w;
    for (int j = 0; j < g->sy; j++)
        for (int i = 0; i < g->sx; i++) {
            size_t id = lq_idx(g, i, j, k);
            int n = w->cnt[id];
            for (int q = 0; q < 3; q++) w->v[q][id] = n ? (float)w->vs[q][id] / (WW_VSCALE * (float)n) : 0.0f;
        }
}

static inline float density(const WwCtx* x, int i, int j, int k) {
    const LqGrid* g = &x->s->g;
    if (i < 0 || j < 0 || k < 0 || i >= g->sx || j >= g->sy || k >= g->sz) return 0.0f;
    float r = (float)x->w->cnt[lq_idx(g, i, j, k)] / (float)x->ppc;
    return r > 1.0f ? 1.0f : r;
}

static void normal_slice(void* arg, int k) {
    WwCtx* x = arg;
    const LqGrid* g = &x->s->g;
    struct LqWwScratch* w = x->w;
    for (int j = 0; j < g->sy; j++)
        for (int i = 0; i < g->sx; i++) {
            size_t id = lq_idx(g, i, j, k);
            w->surf[id] = 0;
            w->n[0][id] = w->n[1][id] = w->n[2][id] = 0.0f;
            if (!w->cnt[id] || k < 1 || k >= g->sz - 1 || j < 1 || j >= g->sy - 1 || i < 1 || i >= g->sx - 1) continue;
            bool surf = false;
            static const int NB[6][3] = { { -1, 0, 0 }, { 1, 0, 0 }, { 0, -1, 0 }, { 0, 1, 0 }, { 0, 0, -1 }, { 0, 0, 1 } };
            for (int q = 0; q < 6 && !surf; q++) {
                size_t nb = lq_idx(g, i + NB[q][0], j + NB[q][1], k + NB[q][2]);
                surf = !w->cnt[nb] && !x->s->src.solid[nb];
            }
            if (!surf) continue;
            float gx = density(x, i + 1, j, k) - density(x, i - 1, j, k);
            float gy = density(x, i, j + 1, k) - density(x, i, j - 1, k);
            float gz = density(x, i, j, k + 1) - density(x, i, j, k - 1);
            float l = sqrtf(gx * gx + gy * gy + gz * gz);
            if (l < 1e-6f) continue;
            w->surf[id] = 1;
            w->n[0][id] = -gx / l, w->n[1][id] = -gy / l, w->n[2][id] = -gz / l;
        }
}

static inline float clamp_pot(float v, float lo, float hi) {
    if (hi <= lo) return v >= hi ? 1.0f : 0.0f;
    return (fminf(v, hi) - fminf(v, lo)) / (hi - lo);
}

// The new particles of a cell (Ihmsen's potentials)
static int cell_emission(const WwCtx* x, int i, int j, int k) {
    const LqGrid* g = &x->s->g;
    const struct LqWwScratch* w = x->w;
    const LiquidSettings* ls = x->ls;
    size_t id = lq_idx(g, i, j, k);
    if (!w->cnt[id]) return 0;
    float vi[3] = { w->v[0][id], w->v[1][id], w->v[2][id] };
    float e = 0.5f * (vi[0] * vi[0] + vi[1] * vi[1] + vi[2] * vi[2]);
    float pe = clamp_pot(e, ls->ww_energy_min, ls->ww_energy_max);
    if (pe <= 0.0f) return 0;
    float ta = 0.0f, wc = 0.0f;
    bool surf = w->surf[id] != 0;
    float ni[3] = { w->n[0][id], w->n[1][id], w->n[2][id] };
    float vl = sqrtf(2.0f * e);
    float vn = vl > 1e-6f ? (vi[0] * ni[0] + vi[1] * ni[1] + vi[2] * ni[2]) / vl : 0.0f;
    for (int dk = -1; dk <= 1; dk++)
        for (int dj = -1; dj <= 1; dj++)
            for (int di = -1; di <= 1; di++) {
                if (!di && !dj && !dk) continue;
                int a = i + di, b = j + dj, c = k + dk;
                if (a < 1 || b < 1 || c < 1 || a > g->rx || b > g->ry || c > g->rz) continue;
                size_t nb = lq_idx(g, a, b, c);
                if (!w->cnt[nb]) continue;
                float dist = sqrtf((float)(di * di + dj * dj + dk * dk));
                float wgt = 1.0f - dist / 2.0f; // r = 2 cells
                float xij[3] = { -(float)di / dist, -(float)dj / dist, -(float)dk / dist }; // x_i - x_j, unit
                float vij[3] = { vi[0] - w->v[0][nb], vi[1] - w->v[1][nb], vi[2] - w->v[2][nb] };
                float l = sqrtf(vij[0] * vij[0] + vij[1] * vij[1] + vij[2] * vij[2]);
                if (l > 1e-6f) ta += l * (1.0f - (vij[0] * xij[0] + vij[1] * xij[1] + vij[2] * xij[2]) / l) * wgt;
                if (surf && w->surf[nb]) {
                    // convex: the neighbour lies behind the normal
                    float nd = -(xij[0] * ni[0] + xij[1] * ni[1] + xij[2] * ni[2]);
                    if (nd < 0.0f)
                        wc += (1.0f - (ni[0] * w->n[0][nb] + ni[1] * w->n[1][nb] + ni[2] * w->n[2][nb])) * wgt;
                }
            }
    float pta = clamp_pot(ta, ls->ww_trapped_air_min, ls->ww_trapped_air_max);
    float pwc = surf && vn >= 0.6f ? clamp_pot(wc, ls->ww_wave_crest_min, ls->ww_wave_crest_max) : 0.0f;
    float n = pe * (ls->ww_trapped_air_rate * pta + ls->ww_wave_crest_rate * pwc) * x->dt;
    if (n <= 0.0f) return 0;
    int whole = (int)n;
    if (ww_rnd(x->frame, (uint32_t)id, 0x51u) < n - (float)whole) whole++;
    return whole > 64 ? 64 : whole;
}

static void count_slice(void* arg, int k) {
    WwCtx* x = arg;
    const LqGrid* g = &x->s->g;
    for (int j = 0; j < g->sy; j++)
        for (int i = 0; i < g->sx; i++) {
            size_t id = lq_idx(g, i, j, k);
            bool real = i >= 1 && j >= 1 && k >= 1 && i <= g->rx && j <= g->ry && k <= g->rz;
            x->w->emit[id] = real ? cell_emission(x, i, j, k) : 0;
        }
}

// The liquid's velocity at x (weighted trilinear over the fluid cells' centres) and the liquid's density around it
static bool sample(const WwCtx* x, float px, float py, float pz, float u[3], float* dens) {
    const LqGrid* g = &x->s->g;
    const struct LqWwScratch* w = x->w;
    float fx = (px - g->origin.x) / g->h - 0.5f, fy = (py - g->origin.y) / g->h - 0.5f, fz = (pz - g->origin.z) / g->h - 0.5f;
    int i0 = (int)floorf(fx), j0 = (int)floorf(fy), k0 = (int)floorf(fz);
    float tx = fx - (float)i0, ty = fy - (float)j0, tz = fz - (float)k0;
    float sw = 0.0f, su[3] = { 0, 0, 0 }, sd = 0.0f;
    for (int c = 0; c < 8; c++) {
        int i = i0 + (c & 1), j = j0 + ((c >> 1) & 1), k = k0 + (c >> 2);
        if (i < 0 || j < 0 || k < 0 || i >= g->sx || j >= g->sy || k >= g->sz) continue;
        float wt = ((c & 1) ? tx : 1.0f - tx) * (((c >> 1) & 1) ? ty : 1.0f - ty) * ((c >> 2) ? tz : 1.0f - tz);
        size_t id = lq_idx(g, i, j, k);
        float r = (float)w->cnt[id] / (float)x->ppc;
        sd += wt * (r > 1.0f ? 1.0f : r);
        if (!w->cnt[id]) continue;
        sw += wt;
        for (int q = 0; q < 3; q++) su[q] += wt * w->v[q][id];
    }
    *dens = sd;
    if (sw <= 1e-6f) return false;
    for (int q = 0; q < 3; q++) u[q] = su[q] / sw;
    return true;
}

static void advect_chunk(void* arg, int c) {
    WwCtx* x = arg;
    LqSim* s = x->s;
    const LqGrid* g = &s->g;
    const LiquidSettings* ls = x->ls;
    LqWhitewater* ww = &s->ww;
    int a = c * x->chunk, b = a + x->chunk;
    if (b > x->new_count) b = x->new_count;
    vec3 grav = s->gravity;
    for (int p = a; p < b; p++) {
        float pos[3] = { ww->px[p], ww->py[p], ww->pz[p] }, vel[3] = { ww->vx[p], ww->vy[p], ww->vz[p] };
        float sp = sqrtf(vel[0] * vel[0] + vel[1] * vel[1] + vel[2] * vel[2]);
        int sub = (int)ceilf(sp * x->dt / g->h);
        sub = sub < 1 ? 1 : sub > 8 ? 8 : sub;
        float dt = x->dt / (float)sub;
        uint8_t type = ww->type[p];
        float life = ww->life[p];
        for (int st = 0; st < sub && life > 0.0f; st++) {
            float u[3], dens;
            bool in_liquid = sample(x, pos[0], pos[1], pos[2], u, &dens);
            type = dens < 0.15f || !in_liquid ? LQW_SPRAY : dens > 0.6f ? LQW_BUBBLE : LQW_FOAM;
            if (type == LQW_SPRAY) {
                float kd = fminf(ls->ww_spray_drag * dt, 1.0f);
                for (int q = 0; q < 3; q++) vel[q] += ((const float*)&grav)[q] * dt - vel[q] * kd;
                if (!ls->ww_spray) life = 0.0f; // not wanted: gone when it flies off
            } else if (type == LQW_BUBBLE) {
                float kd = fminf(ls->ww_bubble_drag, 1.0f);
                for (int q = 0; q < 3; q++) vel[q] += -ls->ww_bubble_buoyancy * ((const float*)&grav)[q] * dt + kd * (u[q] - vel[q]);
                if (!ls->ww_bubbles) life = 0.0f;
            } else {
                for (int q = 0; q < 3; q++) vel[q] = u[q];
                life -= dt * (ls->ww_foam_decay > 0.0f ? ls->ww_foam_decay : 1.0f) * x->lt_scale;
                if (!ls->ww_foam) life = 0.0f;
            }
            if (type != LQW_FOAM) life -= dt * 0.25f;
            for (int q = 0; q < 3; q++) pos[q] += vel[q] * dt;
            int i, j, k;
            if (!cell_of(g, pos[0], pos[1], pos[2], &i, &j, &k) || s->src.solid[lq_idx(g, i, j, k)]) life = 0.0f;
        }
        ww->px[p] = pos[0], ww->py[p] = pos[1], ww->pz[p] = pos[2];
        ww->vx[p] = vel[0], ww->vy[p] = vel[1], ww->vz[p] = vel[2];
        ww->life[p] = life;
        ww->type[p] = type;
    }
}

typedef struct SpawnCell {
    size_t id;
    int first, n;
} SpawnCell;

typedef struct SpawnCtx {
    WwCtx* x;
    const SpawnCell* cells;
    int count, chunk;
} SpawnCtx;

static void spawn_chunk(void* arg, int c) {
    SpawnCtx* sc = arg;
    WwCtx* x = sc->x;
    LqSim* s = x->s;
    const LqGrid* g = &s->g;
    const struct LqWwScratch* w = x->w;
    const LiquidSettings* ls = x->ls;
    LqWhitewater* ww = &s->ww;
    int a = c * sc->chunk, b = a + sc->chunk;
    if (b > sc->count) b = sc->count;
    for (int q = a; q < b; q++) {
        const SpawnCell* cell = &sc->cells[q];
        size_t id = cell->id;
        int i = (int)(id % (size_t)g->sx), j = (int)((id / (size_t)g->sx) % (size_t)g->sy), k = (int)(id / ((size_t)g->sx * g->sy));
        for (int e = 0; e < cell->n; e++) {
            int p = cell->first + e;
            uint32_t seed = (uint32_t)id * 64u + (uint32_t)e;
            ww->px[p] = g->origin.x + ((float)i + ww_rnd(x->frame, seed, 1)) * g->h;
            ww->py[p] = g->origin.y + ((float)j + ww_rnd(x->frame, seed, 2)) * g->h;
            ww->pz[p] = g->origin.z + ((float)k + ww_rnd(x->frame, seed, 3)) * g->h;
            ww->vx[p] = w->v[0][id], ww->vy[p] = w->v[1][id], ww->vz[p] = w->v[2][id];
            float t = ww_rnd(x->frame, seed, 4);
            ww->life[p] = ls->ww_lifetime_min + (ls->ww_lifetime_max - ls->ww_lifetime_min) * t;
            ww->type[p] = w->surf[id] ? LQW_FOAM : LQW_BUBBLE;
        }
    }
}

void lq_whitewater_frame(LqSim* s, const LqWwInput* in, float dt, int frame) {
    const LiquidSettings* ls = &s->set;
    if (!ls->ww_spray && !ls->ww_foam && !ls->ww_bubbles) {
        s->ww.count = 0;
        return;
    }
    struct LqWwScratch* w = scratch(s);
    if (!w || dt <= 0.0f) return;
    const LqGrid* g = &s->g;
    size_t n = g->nodes;
    memset(w->cnt, 0, n * 4);
    for (int a = 0; a < 3; a++) memset(w->vs[a], 0, n * 4);
    WwCtx x = { s, w, in, ls, dt, (uint32_t)frame, 16384, 1, 0, 1.0f };
    int ppa = ls->particles_per_axis > 0 ? ls->particles_per_axis : 2;
    x.ppc = ppa * ppa * ppa;
    if (in->count > 0) tl_parallel_for((in->count + x.chunk - 1) / x.chunk, bin_chunk, &x);
    tl_parallel_for(g->sz, mean_slice, &x);
    tl_parallel_for(g->sz, normal_slice, &x);
    // the old ones move first (the new ones start in their cells at the end of the frame)
    x.new_count = s->ww.count;
    x.chunk = 4096;
    if (s->ww.count) tl_parallel_for((s->ww.count + x.chunk - 1) / x.chunk, advect_chunk, &x);
    // the dead go (in order)
    int keep = 0;
    LqWhitewater* ww = &s->ww;
    for (int p = 0; p < ww->count; p++) {
        if (ww->life[p] <= 0.0f) continue;
        if (keep != p) {
            ww->px[keep] = ww->px[p], ww->py[keep] = ww->py[p], ww->pz[keep] = ww->pz[p];
            ww->vx[keep] = ww->vx[p], ww->vy[keep] = ww->vy[p], ww->vz[keep] = ww->vz[p];
            ww->life[keep] = ww->life[p], ww->type[keep] = ww->type[p];
        }
        keep++;
    }
    ww->count = keep;
    // emission
    tl_parallel_for(g->sz, count_slice, &x);
    int room = ls->ww_max - ww->count, total = 0, ncells = 0;
    for (size_t id = 0; id < n && total < room; id++)
        if (w->emit[id] > 0) {
            int e = w->emit[id];
            if (total + e > room) e = room - total;
            total += e, ncells++;
        }
    if (total <= 0) return;
    if (!lq_ww_reserve(ww, ww->count + total)) return;
    SpawnCell* cells = malloc(sizeof *cells * (size_t)ncells);
    if (!cells) return;
    int at = ww->count, c = 0;
    for (size_t id = 0; id < n && c < ncells; id++)
        if (w->emit[id] > 0) {
            int e = w->emit[id];
            if (at + e > ww->count + total) e = ww->count + total - at;
            cells[c++] = (SpawnCell){ id, at, e };
            at += e;
        }
    SpawnCtx sc = { &x, cells, ncells, 1024 };
    tl_parallel_for((ncells + sc.chunk - 1) / sc.chunk, spawn_chunk, &sc);
    free(cells);
    ww->count += total;
}

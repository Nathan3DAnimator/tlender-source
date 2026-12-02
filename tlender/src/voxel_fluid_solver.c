// The voxel fluids' solver (voxel_fluid.h): integer cellular automata for the liquid (Minecraft's levels or by mass)
// and the gas, and the blocks as quads. No scene here: voxel_fluid.c feeds the sources and obstacles and keeps frames.
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"
#include "voxel_fluid.h"

enum { K_OPEN = 0, K_SOLID = 1, K_VOID = 2 };

// +x, -x, +y, -y (the opposite of d is d ^ 1)
static const int DX[4] = { 1, -1, 0, 0 };
static const int DY[4] = { 0, 0, 1, -1 };

static size_t cells(const VoxGrid* g) { return (size_t)g->nx * (size_t)g->ny * (size_t)g->nz; }

bool vox_grid_alloc(VoxGrid* g, int nx, int ny, int nz) {
    memset(g, 0, sizeof *g);
    if (nx < 1 || ny < 1 || nz < 1) return false;
    g->nx = nx, g->ny = ny, g->nz = nz;
    size_t n = cells(g);
    g->solid = calloc(n, 1);
    g->lq = calloc(n, 1);
    g->mass = calloc(n, sizeof *g->mass);
    g->gas = calloc(n, sizeof *g->gas);
    g->src = calloc(n, 1);
    g->src_gas = calloc(n, 1);
    g->work = malloc(n * sizeof *g->work);
    g->work2 = malloc(n * sizeof *g->work2);
    g->tmp8 = malloc(n);
    if (!g->solid || !g->lq || !g->mass || !g->gas || !g->src || !g->src_gas || !g->work || !g->work2 || !g->tmp8) {
        vox_grid_free(g);
        return false;
    }
    return true;
}

void vox_grid_free(VoxGrid* g) {
    free(g->solid), free(g->lq), free(g->mass), free(g->gas), free(g->src), free(g->src_gas);
    free(g->work), free(g->work2), free(g->tmp8);
    memset(g, 0, sizeof *g);
}

void vox_grid_clear(VoxGrid* g) {
    size_t n = cells(g);
    if (!n || !g->solid) return;
    memset(g->solid, 0, n), memset(g->lq, 0, n), memset(g->src, 0, n), memset(g->src_gas, 0, n);
    memset(g->mass, 0, n * sizeof *g->mass), memset(g->gas, 0, n * sizeof *g->gas);
}

void vox_rules_from(const VoxelFluidSettings* d, VoxRules* r) {
    memset(r, 0, sizeof *r);
    r->rule = d->liquid_rule;
    r->reach = d->liquid_reach < 1 ? 1 : d->liquid_reach > 7 ? 7 : d->liquid_reach;
    r->search = d->liquid_search < 0 ? 0 : d->liquid_search > 8 ? 8 : d->liquid_search;
    r->infinite = d->infinite_sources;
    float f = d->liquid_flow < 0.0f ? 0.0f : d->liquid_flow > 1.0f ? 1.0f : d->liquid_flow;
    r->flow = (int)(f * 256.0f + 0.5f);
    float b = d->gas_buoyancy < -1.0f ? -1.0f : d->gas_buoyancy > 1.0f ? 1.0f : d->gas_buoyancy;
    r->buoyancy = (int)(b * 256.0f + (b < 0.0f ? -0.5f : 0.5f));
    float sp = d->gas_spread < 0.0f ? 0.0f : d->gas_spread > 1.0f ? 1.0f : d->gas_spread;
    r->spread = (int)(sp * 256.0f + 0.5f);
    // the fraction lost per second, per update at gas_rate updates per second
    float diss = d->gas_dissipation < 0.0f ? 0.0f : d->gas_dissipation > 1.0f ? 1.0f : d->gas_dissipation;
    float rate = d->gas_rate > 0.01f ? d->gas_rate : 0.01f;
    double keep = 1.0;
    if (diss > 0.0f) {
        double per_s = 1.0 - (double)diss;
        keep = per_s <= 0.0 ? 0.0 : exp2(log2(per_s) / (double)rate);
    }
    r->keep = (int)(keep * 65536.0 + 0.5);
    if (r->keep > 65536) r->keep = 65536;
    r->borders = d->borders;
}

static inline int kind_at(const VoxGrid* g, const VoxRules* r, int i, int j, int k) {
    if (i < 0) return (r->borders & 1) ? K_SOLID : K_VOID;
    if (i >= g->nx) return (r->borders & 2) ? K_SOLID : K_VOID;
    if (j < 0) return (r->borders & 4) ? K_SOLID : K_VOID;
    if (j >= g->ny) return (r->borders & 8) ? K_SOLID : K_VOID;
    if (k < 0) return (r->borders & 16) ? K_SOLID : K_VOID;
    if (k >= g->nz) return (r->borders & 32) ? K_SOLID : K_VOID;
    return g->solid[vox_idx(g, i, j, k)] ? K_SOLID : K_OPEN;
}

bool vox_has_liquid(const VoxGrid* g, const VoxRules* r, size_t c) {
    return r->rule == VOX_RULE_MASS ? g->mass[c] >= VOX_ONE / 2 : (g->lq[c] & VOX_L_PRESENT) != 0;
}

// The block holds liquid for the drawing (the mass rule shows thin layers too)
static bool shows_liquid(const VoxGrid* g, const VoxRules* r, size_t c) {
    return r->rule == VOX_RULE_MASS ? g->mass[c] >= VOX_ONE / 32 : (g->lq[c] & VOX_L_PRESENT) != 0;
}

// --- sources ------------------------------------------------------------------------------------------------------------

void vox_apply_liquid_sources(VoxGrid* g, const VoxRules* r) {
    size_t n = cells(g);
    for (size_t c = 0; c < n; c++) {
        uint8_t s = g->src[c];
        if (r->rule == VOX_RULE_LEVELS && (g->lq[c] & VOX_L_HELD) && !(s & VOX_SRC_LIQUID))
            g->lq[c] = VOX_L_PRESENT | 1; // the object left: a flowing block (the update decides if it stays)
        if (!s || g->solid[c]) continue;
        if (s & VOX_SRC_DRAIN) {
            g->lq[c] = 0, g->mass[c] = 0, g->gas[c] = 0;
            continue;
        }
        if (!(s & VOX_SRC_LIQUID)) continue;
        if (r->rule == VOX_RULE_MASS) {
            if (g->mass[c] < VOX_ONE) g->mass[c] = VOX_ONE;
        } else g->lq[c] = VOX_L_PRESENT | VOX_L_SOURCE | VOX_L_HELD;
    }
}

static bool gas_open(const VoxGrid* g, const VoxRules* r, size_t c) { return !g->solid[c] && !vox_has_liquid(g, r, c); }

void vox_apply_gas_sources(VoxGrid* g, const VoxRules* r) {
    size_t n = cells(g);
    for (size_t c = 0; c < n; c++) {
        uint8_t s = g->src[c];
        if (!s || g->solid[c]) continue;
        if (s & VOX_SRC_DRAIN) {
            g->gas[c] = 0;
            continue;
        }
        if (!(s & VOX_SRC_GAS) || !gas_open(g, r, c)) continue;
        uint16_t v = (uint16_t)(((uint32_t)g->src_gas[c] * VOX_ONE + 127) / 255);
        if (g->gas[c] < v) g->gas[c] = v;
    }
}

void vox_clear_solids(VoxGrid* g) {
    size_t n = cells(g);
    for (size_t c = 0; c < n; c++)
        if (g->solid[c]) g->lq[c] = 0, g->mass[c] = 0, g->gas[c] = 0;
}

// Liquid entering a block pushes its gas to the block above (top to bottom: each moves once)
static void displace_gas(VoxGrid* g, const VoxRules* r) {
    for (int k = g->nz - 1; k >= 0; k--)
        for (int j = 0; j < g->ny; j++)
            for (int i = 0; i < g->nx; i++) {
                size_t c = vox_idx(g, i, j, k);
                if (!g->gas[c] || !vox_has_liquid(g, r, c)) continue;
                if (k + 1 < g->nz) {
                    size_t a = vox_idx(g, i, j, k + 1);
                    if (gas_open(g, r, a)) {
                        uint32_t v = (uint32_t)g->gas[a] + g->gas[c];
                        g->gas[a] = (uint16_t)(v > VOX_ONE ? VOX_ONE : v);
                    }
                }
                g->gas[c] = 0;
            }
}

// --- liquid: Minecraft's levels -----------------------------------------------------------------------------------------

static inline int lq_dist(uint8_t v) { return (v & (VOX_L_SOURCE | VOX_L_FALL)) ? 0 : (v & VOX_L_LEVEL); }

// Spreads sideways: a source always, a flowing block only over something solid (above a drop it falls instead)
static bool lq_spreads(const VoxGrid* g, const VoxRules* r, int i, int j, int k) {
    uint8_t v = g->lq[vox_idx(g, i, j, k)];
    if (!(v & VOX_L_PRESENT)) return false;
    if (v & VOX_L_SOURCE) return true;
    return kind_at(g, r, i, j, k - 1) == K_SOLID;
}

// A drop: the liquid could go down from this open block
static bool lq_hole(const VoxGrid* g, const VoxRules* r, int i, int j, int k) { return kind_at(g, r, i, j, k - 1) != K_SOLID; }

// Steps from (pi, pj) over open blocks at height k to the nearest drop (Minecraft's slope distance), search + 1 when
// there is none within `search`
static int lq_slope(const VoxGrid* g, const VoxRules* r, int pi, int pj, int k) {
    enum { RAD = 8, W = 2 * RAD + 1 };
    int search = r->search;
    if (search <= 0) return 1;
    uint8_t seen[W * W];
    memset(seen, 0, sizeof seen);
    int qi[W * W], qj[W * W];
    int head = 0, tail = 0;
    qi[tail] = pi, qj[tail] = pj, tail++;
    seen[RAD * W + RAD] = 1;
    for (int depth = 1; depth <= search; depth++) {
        int end = tail;
        for (; head < end; head++)
            for (int d = 0; d < 4; d++) {
                int ni = qi[head] + DX[d], nj = qj[head] + DY[d];
                int oi = ni - pi + RAD, oj = nj - pj + RAD;
                if (oi < 0 || oi >= W || oj < 0 || oj >= W || seen[oj * W + oi]) continue;
                seen[oj * W + oi] = 1;
                int kd = kind_at(g, r, ni, nj, k);
                if (kd == K_VOID) return depth;
                if (kd != K_OPEN || (g->lq[vox_idx(g, ni, nj, k)] & VOX_L_SOURCE)) continue;
                if (lq_hole(g, r, ni, nj, k)) return depth;
                if (tail < W * W) qi[tail] = ni, qj[tail] = nj, tail++;
            }
    }
    return search + 1;
}

// The directions a spreading block sends its liquid to: those toward the nearest drop (all open ones when none is near)
static int lq_pref(const VoxGrid* g, const VoxRules* r, int i, int j, int k) {
    int best = INT_MAX, mask = 0;
    for (int d = 0; d < 4; d++) {
        int pi = i + DX[d], pj = j + DY[d];
        int kd = kind_at(g, r, pi, pj, k);
        if (kd == K_SOLID) continue;
        int dist;
        if (kd == K_VOID) dist = 0;
        else {
            if (g->lq[vox_idx(g, pi, pj, k)] & VOX_L_SOURCE) continue;
            dist = lq_hole(g, r, pi, pj, k) ? 0 : lq_slope(g, r, pi, pj, k);
        }
        if (dist < best) best = dist, mask = 1 << d;
        else if (dist == best) mask |= 1 << d;
    }
    return mask;
}

typedef struct VoxPass {
    VoxGrid* g;
    const VoxRules* r;
} VoxPass;

// The directions of the spreading blocks of layer k (only where some neighbour may take liquid)
static void levels_pref_layer(void* arg, int k) {
    VoxPass* p = arg;
    VoxGrid* g = p->g;
    const VoxRules* r = p->r;
    int32_t* pref = g->work;
    for (int j = 0; j < g->ny; j++)
        for (int i = 0; i < g->nx; i++) {
            size_t c = vox_idx(g, i, j, k);
            pref[c] = 0;
            if (!lq_spreads(g, r, i, j, k)) continue;
            int dc = lq_dist(g->lq[c]);
            bool room = false;
            for (int d = 0; d < 4 && !room; d++) {
                int ni = i + DX[d], nj = j + DY[d];
                int kd = kind_at(g, r, ni, nj, k);
                if (kd == K_VOID) room = true;
                else if (kd == K_OPEN) {
                    uint8_t nv = g->lq[vox_idx(g, ni, nj, k)];
                    room = !(nv & VOX_L_PRESENT) || (!(nv & (VOX_L_SOURCE | VOX_L_FALL)) && lq_dist(nv) > dc + 1);
                }
            }
            if (room && dc + 1 <= r->reach) pref[c] = lq_pref(g, r, i, j, k);
        }
}

// The new blocks of layer k from the old ones (tmp8)
static void levels_new_layer(void* arg, int k) {
    VoxPass* p = arg;
    VoxGrid* g = p->g;
    const VoxRules* r = p->r;
    const int32_t* pref = g->work;
    uint8_t* nw = g->tmp8;
    for (int j = 0; j < g->ny; j++)
        for (int i = 0; i < g->nx; i++) {
            size_t c = vox_idx(g, i, j, k);
            uint8_t v = g->lq[c];
            if (g->solid[c]) {
                nw[c] = 0;
                continue;
            }
            if (v & VOX_L_SOURCE) { // a source never runs out
                nw[c] = v;
                continue;
            }
            if (k + 1 < g->nz && (g->lq[vox_idx(g, i, j, k + 1)] & VOX_L_PRESENT)) { // liquid above: it falls in
                nw[c] = VOX_L_PRESENT | VOX_L_FALL;
                continue;
            }
            int best = INT_MAX, sources = 0;
            for (int d = 0; d < 4; d++) {
                int ni = i + DX[d], nj = j + DY[d];
                if (ni < 0 || nj < 0 || ni >= g->nx || nj >= g->ny) continue;
                size_t nc = vox_idx(g, ni, nj, k);
                uint8_t nv = g->lq[nc];
                if (!(nv & VOX_L_PRESENT)) continue;
                if (nv & VOX_L_SOURCE) sources++;
                // a block with liquid takes its level from any neighbour (Minecraft's getNewLiquid); an empty one
                // only gets liquid from a neighbour spreading toward it
                bool feeds = (v & VOX_L_PRESENT) ? true : ((pref[nc] >> (d ^ 1)) & 1) != 0;
                if (feeds && lq_dist(nv) + 1 < best) best = lq_dist(nv) + 1;
            }
            if (r->infinite && sources >= 2) {
                int kb = kind_at(g, r, i, j, k - 1);
                if (kb == K_SOLID || (kb == K_OPEN && (g->lq[vox_idx(g, i, j, k - 1)] & VOX_L_SOURCE))) {
                    nw[c] = VOX_L_PRESENT | VOX_L_SOURCE;
                    continue;
                }
            }
            nw[c] = best <= r->reach ? (uint8_t)(VOX_L_PRESENT | best) : 0;
        }
}

// Every block's new state from the old ones (a synchronous automaton: the order of the blocks doesn't matter, so the
// layers run in parallel with the same result)
static void levels_step(VoxGrid* g, const VoxRules* r) {
    VoxPass p = { g, r };
    tl_parallel_for(g->nz, levels_pref_layer, &p);
    tl_parallel_for(g->nz, levels_new_layer, &p);
    memcpy(g->lq, g->tmp8, cells(g));
}

// --- liquid: by mass (the cellular water of Tom Forsyth / w-shadow, in integers) ------------------------------------------

#define VOX_COMPRESS (VOX_ONE / 50) // a full block under another holds 2% more
#define VOX_MINFLOW (VOX_ONE / 100)

static int32_t stable_state(int32_t total) {
    if (total <= VOX_ONE) return VOX_ONE;
    if (total < 2 * VOX_ONE + VOX_COMPRESS)
        return (int32_t)(((int64_t)VOX_ONE * VOX_ONE + (int64_t)total * VOX_COMPRESS) / (VOX_ONE + VOX_COMPRESS));
    return (total + VOX_COMPRESS) / 2;
}

static inline int32_t clampi(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : v > hi ? hi : v; }

static void mass_step(VoxGrid* g, const VoxRules* r) {
    size_t n = cells(g);
    int32_t* nm = g->work;
    for (size_t c = 0; c < n; c++) nm[c] = g->mass[c];
    for (int k = 0; k < g->nz; k++)
        for (int j = 0; j < g->ny; j++)
            for (int i = 0; i < g->nx; i++) {
                size_t c = vox_idx(g, i, j, k);
                int32_t m = g->mass[c];
                if (m <= 0 || g->solid[c]) continue;
                int32_t rem = m;
                // down
                int kb = kind_at(g, r, i, j, k - 1);
                if (kb == K_OPEN) {
                    size_t b = vox_idx(g, i, j, k - 1);
                    int32_t f = stable_state(rem + g->mass[b]) - g->mass[b];
                    if (f > VOX_MINFLOW) f /= 2;
                    f = clampi(f, 0, rem < VOX_ONE ? rem : VOX_ONE);
                    nm[c] -= f, nm[b] += f, rem -= f;
                } else if (kb == K_VOID) {
                    nm[c] -= rem, rem = 0;
                }
                if (rem <= 0) continue;
                // sideways: evens out with each neighbour
                for (int d = 0; d < 4 && rem > 0; d++) {
                    int ni = i + DX[d], nj = j + DY[d];
                    int kd = kind_at(g, r, ni, nj, k);
                    if (kd == K_SOLID) continue;
                    int32_t other = kd == K_OPEN ? g->mass[vox_idx(g, ni, nj, k)] : 0;
                    int32_t f = (m - other) / 4;
                    if (f > VOX_MINFLOW) f /= 2;
                    f = (int32_t)(((int64_t)f * r->flow) >> 8);
                    f = clampi(f, 0, rem);
                    if (!f) continue;
                    nm[c] -= f, rem -= f;
                    if (kd == K_OPEN) nm[vox_idx(g, ni, nj, k)] += f;
                }
                if (rem <= 0) continue;
                // up: what a full block under pressure can't hold
                int ka = kind_at(g, r, i, j, k + 1);
                if (ka == K_OPEN) {
                    size_t a = vox_idx(g, i, j, k + 1);
                    int32_t f = rem - stable_state(rem + g->mass[a]);
                    if (f > VOX_MINFLOW) f /= 2;
                    f = clampi(f, 0, rem < VOX_ONE ? rem : VOX_ONE);
                    nm[c] -= f, nm[a] += f, rem -= f;
                } else if (ka == K_VOID && rem > VOX_ONE) {
                    nm[c] -= rem - VOX_ONE;
                }
            }
    for (size_t c = 0; c < n; c++) g->mass[c] = (uint16_t)clampi(nm[c], 0, 65535);
}

void vox_liquid_step(VoxGrid* g, const VoxRules* r) {
    if (r->rule == VOX_RULE_MASS) mass_step(g, r);
    else levels_step(g, r);
    displace_gas(g, r);
}

// --- gas ------------------------------------------------------------------------------------------------------------------

static inline int32_t share(int32_t diff, int w) {
    // diff * w / 2048 rounded toward zero on both sides (the same on the two blocks of a face: nothing made or lost)
    return diff >= 0 ? (int32_t)(((int64_t)diff * w) >> 11) : -(int32_t)(((int64_t)(-diff) * w) >> 11);
}

// What block (i, j, k) sends one block up (or down) by its buoyancy: a share of its gas, as much as the block there has
// room for (all of the share through an open border)
static int32_t buoy_out(const VoxGrid* g, const VoxRules* r, int i, int j, int k) {
    size_t c = vox_idx(g, i, j, k);
    int32_t v = g->gas[c];
    if (!v || !gas_open(g, r, c)) return 0;
    int dz = r->buoyancy > 0 ? 1 : -1;
    int32_t f = (int32_t)(((int64_t)v * abs(r->buoyancy) + 255) >> 8);
    if (f > v) f = v;
    int kt = kind_at(g, r, i, j, k + dz);
    if (kt == K_VOID) return f;
    if (kt != K_OPEN) return 0;
    size_t t = vox_idx(g, i, j, k + dz);
    if (!gas_open(g, r, t)) return 0;
    int32_t room = VOX_ONE - g->gas[t];
    return f < room ? (f > 0 ? f : 0) : (room > 0 ? room : 0);
}

static void gas_buoy_layer(void* arg, int k) {
    VoxPass* p = arg;
    VoxGrid* g = p->g;
    const VoxRules* r = p->r;
    int dz = r->buoyancy > 0 ? 1 : -1;
    for (int j = 0; j < g->ny; j++)
        for (int i = 0; i < g->nx; i++) {
            size_t c = vox_idx(g, i, j, k);
            int32_t v = g->gas[c];
            if (r->buoyancy) {
                v -= buoy_out(g, r, i, j, k);
                int kb = k - dz; // the block whose share comes here
                if (kb >= 0 && kb < g->nz && gas_open(g, r, c)) v += buoy_out(g, r, i, j, kb);
            }
            g->work[c] = v;
        }
}

// Every face between two open blocks evens them out (the vertical faces half as fast): gathered per block, the share
// of a face the same on its two blocks (rounded toward zero both ways), so nothing is made or lost
static void gas_spread_layer(void* arg, int k) {
    VoxPass* p = arg;
    VoxGrid* g = p->g;
    const VoxRules* r = p->r;
    const int32_t* a = g->work;
    int32_t* b = g->work2;
    int ws[3] = { r->spread, r->spread, r->spread / 2 };
    for (int j = 0; j < g->ny; j++)
        for (int i = 0; i < g->nx; i++) {
            size_t c = vox_idx(g, i, j, k);
            int32_t v = a[c];
            if (r->spread > 0 && gas_open(g, r, c))
                for (int ax = 0; ax < 3; ax++)
                    for (int sgn = -1; sgn <= 1; sgn += 2) {
                        int ni = i + (ax == 0 ? sgn : 0), nj = j + (ax == 1 ? sgn : 0), nk = k + (ax == 2 ? sgn : 0);
                        int kd = kind_at(g, r, ni, nj, nk);
                        if (kd == K_VOID) {
                            v -= share(a[c], ws[ax]); // out by an open border
                            continue;
                        }
                        if (kd != K_OPEN) continue;
                        size_t nc = vox_idx(g, ni, nj, nk);
                        if (gas_open(g, r, nc)) v -= share(a[c] - a[nc], ws[ax]);
                    }
            if (r->keep < 65536) { // fading
                v = (int32_t)(((int64_t)v * r->keep) >> 16);
                if (v < 8) v = 0;
            }
            b[c] = gas_open(g, r, c) ? v : 0;
        }
}

void vox_gas_step(VoxGrid* g, const VoxRules* r) {
    VoxPass p = { g, (VoxRules*)r };
    tl_parallel_for(g->nz, gas_buoy_layer, &p);
    tl_parallel_for(g->nz, gas_spread_layer, &p);
    size_t n = cells(g);
    for (size_t c = 0; c < n; c++) g->gas[c] = (uint16_t)clampi(g->work2[c], 0, VOX_ONE);
}

// --- drawing --------------------------------------------------------------------------------------------------------------

float vox_liquid_height(const VoxGrid* g, const VoxRules* r, int i, int j, int k) {
    size_t c = vox_idx(g, i, j, k);
    if (g->solid[c] || !shows_liquid(g, r, c)) return 0.0f;
    if (k + 1 < g->nz && shows_liquid(g, r, vox_idx(g, i, j, k + 1))) return 1.0f;
    if (r->rule == VOX_RULE_MASS) {
        float h = (float)g->mass[c] / (float)VOX_ONE;
        return h > 1.0f ? 1.0f : h;
    }
    int d = lq_dist(g->lq[c]);
    int amount = 8 - d * 8 / (r->reach + 1);
    if (amount < 1) amount = 1;
    return (float)amount / 9.0f;
}

void vox_totals(const VoxGrid* g, const VoxRules* r, float gas_threshold, VoxTotals* t) {
    memset(t, 0, sizeof *t);
    int thr = (int)(gas_threshold * VOX_ONE);
    if (thr < 1) thr = 1;
    for (int k = 0; k < g->nz; k++)
        for (int j = 0; j < g->ny; j++)
            for (int i = 0; i < g->nx; i++) {
                size_t c = vox_idx(g, i, j, k);
                if (r->rule == VOX_RULE_MASS) t->liquid += (double)g->mass[c] / VOX_ONE;
                if (shows_liquid(g, r, c)) {
                    t->liquid_blocks++;
                    if (r->rule == VOX_RULE_LEVELS) {
                        t->liquid += vox_liquid_height(g, r, i, j, k);
                        if (g->lq[c] & VOX_L_SOURCE) t->source_blocks++;
                    }
                }
                t->gas += (double)g->gas[c] / VOX_ONE;
                if (g->gas[c] >= thr) t->gas_blocks++;
            }
}

// The height of the liquid at a top corner (ci, cj) of layer k: Minecraft's average of the four blocks around it (full
// ones weigh more, air counts as empty, solid not at all; liquid above any of them: 1)
static float corner_height(const VoxGrid* g, const VoxRules* r, int ci, int cj, int k) {
    float tot = 0.0f, cnt = 0.0f;
    for (int b = cj - 1; b <= cj; b++)
        for (int a = ci - 1; a <= ci; a++) {
            if (a < 0 || b < 0 || a >= g->nx || b >= g->ny) continue;
            size_t c = vox_idx(g, a, b, k);
            if (g->solid[c]) continue;
            if (k + 1 < g->nz && shows_liquid(g, r, vox_idx(g, a, b, k + 1))) return 1.0f;
            float h = vox_liquid_height(g, r, a, b, k);
            if (h >= 0.8f) tot += h * 10.0f, cnt += 10.0f;
            else tot += h, cnt += 1.0f;
        }
    return cnt > 0.0f ? tot / cnt : 0.0f;
}

static bool push_quad(VoxMesh* m, const float p[4][3], const float uv[4][2], const float dens[4], int mat) {
    if (m->quads == m->cap) {
        int cap = m->cap ? m->cap * 2 : 1024;
        float* pos = realloc(m->pos, sizeof(float) * 12 * (size_t)cap);
        if (!pos) return false;
        m->pos = pos;
        float* u = realloc(m->uv, sizeof(float) * 8 * (size_t)cap);
        if (!u) return false;
        m->uv = u;
        float* d = realloc(m->dens, sizeof(float) * 4 * (size_t)cap);
        if (!d) return false;
        m->dens = d;
        uint8_t* mt = realloc(m->mat, (size_t)cap);
        if (!mt) return false;
        m->mat = mt;
        m->cap = cap;
    }
    int q = m->quads++;
    memcpy(m->pos + 12 * q, p, sizeof(float) * 12);
    memcpy(m->uv + 8 * q, uv, sizeof(float) * 8);
    memcpy(m->dens + 4 * q, dens, sizeof(float) * 4);
    m->mat[q] = (uint8_t)mat;
    return true;
}

// The corners of each face in counter-clockwise order seen from outside, as (x, y, z) in {0, 1} (z = 1: the top, the
// liquid's corner height there), and the UV axes of the face
static const int8_t FACE[6][4][3] = {
    { { 1, 0, 0 }, { 1, 1, 0 }, { 1, 1, 1 }, { 1, 0, 1 } }, // +x
    { { 0, 0, 0 }, { 0, 0, 1 }, { 0, 1, 1 }, { 0, 1, 0 } }, // -x
    { { 0, 1, 0 }, { 0, 1, 1 }, { 1, 1, 1 }, { 1, 1, 0 } }, // +y
    { { 0, 0, 0 }, { 1, 0, 0 }, { 1, 0, 1 }, { 0, 0, 1 } }, // -y
    { { 0, 0, 1 }, { 1, 0, 1 }, { 1, 1, 1 }, { 0, 1, 1 } }, // +z (top)
    { { 0, 0, 0 }, { 0, 1, 0 }, { 1, 1, 0 }, { 1, 0, 0 } }, // -z (bottom)
};
static const int8_t FACE_DIR[6][3] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };

static bool emit_face(VoxMesh* m, int f, int i, int j, int k, const float top[2][2], float dens_const, int mat) {
    float p[4][3], uv[4][2], dn[4];
    for (int v = 0; v < 4; v++) {
        int x = FACE[f][v][0], y = FACE[f][v][1], z = FACE[f][v][2];
        float h = z ? (top ? top[x][y] : 1.0f) : 0.0f;
        p[v][0] = (float)(i + x), p[v][1] = (float)(j + y), p[v][2] = (float)k + h;
        // UV: the face's own square (the side faces' height cut like the liquid)
        if (f >= 4) uv[v][0] = (float)x, uv[v][1] = (float)y;
        else uv[v][0] = (float)(f < 2 ? y : x), uv[v][1] = h;
        dn[v] = top ? top[x][y] : dens_const; // the liquid: the height of its column's corner; the gas: its density
    }
    return push_quad(m, (const float(*)[3])p, (const float(*)[2])uv, dn, mat);
}

bool vox_build_mesh(const VoxGrid* g, const VoxRules* r, bool smooth_top, float gas_threshold, VoxMesh* out) {
    out->quads = 0;
    int thr = (int)(gas_threshold * VOX_ONE);
    if (thr < 1) thr = 1;
    for (int k = 0; k < g->nz; k++)
        for (int j = 0; j < g->ny; j++)
            for (int i = 0; i < g->nx; i++) {
                size_t c = vox_idx(g, i, j, k);
                if (g->solid[c]) continue;
                float h = vox_liquid_height(g, r, i, j, k);
                if (h > 0.0f) {
                    float top[2][2];
                    for (int y = 0; y < 2; y++)
                        for (int x = 0; x < 2; x++) top[x][y] = smooth_top ? corner_height(g, r, i + x, j + y, k) : h;
                    if (h >= 1.0f) // liquid above: full height (the corners too)
                        for (int y = 0; y < 2; y++)
                            for (int x = 0; x < 2; x++) top[x][y] = 1.0f;
                    for (int f = 0; f < 6; f++) {
                        int ni = i + FACE_DIR[f][0], nj = j + FACE_DIR[f][1], nk = k + FACE_DIR[f][2];
                        bool inside = ni >= 0 && nj >= 0 && nk >= 0 && ni < g->nx && nj < g->ny && nk < g->nz;
                        if (inside) {
                            size_t nc = vox_idx(g, ni, nj, nk);
                            if (shows_liquid(g, r, nc)) continue;         // the faces between liquid blocks
                            if (g->solid[nc] && !(f == 4 && h < 1.0f)) continue; // hidden by a solid (not a low top)
                        }
                        if (!emit_face(out, f, i, j, k, (const float(*)[2])top, 0.0f, 0)) return false;
                    }
                    continue;
                }
                if (g->gas[c] < thr) continue;
                float dens = (float)g->gas[c] / VOX_ONE;
                for (int f = 0; f < 6; f++) {
                    int ni = i + FACE_DIR[f][0], nj = j + FACE_DIR[f][1], nk = k + FACE_DIR[f][2];
                    bool inside = ni >= 0 && nj >= 0 && nk >= 0 && ni < g->nx && nj < g->ny && nk < g->nz;
                    if (inside) {
                        size_t nc = vox_idx(g, ni, nj, nk);
                        if (g->solid[nc] || shows_liquid(g, r, nc) || g->gas[nc] >= thr) continue;
                    }
                    if (!emit_face(out, f, i, j, k, NULL, dens, 1)) return false;
                }
            }
    return true;
}

void vox_mesh_free(VoxMesh* m) {
    free(m->pos), free(m->uv), free(m->dens), free(m->mat);
    memset(m, 0, sizeof *m);
}

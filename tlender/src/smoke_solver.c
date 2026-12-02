// The gas solver on the CPU (smoke.h): the reference the GPU solver (shaders/smoke.comp) follows step by step, and the
// fallback without a GPU. Cells in parallel through tl_parallel_for, each written from what the previous pass left, so
// the result does not depend on the thread count (red-black Gauss-Seidel: reds from blacks, then blacks from reds).
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "kernel/particle_kernel.h" // pk_curl_noise (the shared kernel of the particles)
#include "physics.h"
#include "platform.h"
#include "smoke.h"
#include "smoke_internal.h"
#include "volume_grid.h"

#define SMOKE_MG_LEVELS 8
#define SMOKE_MG_PRE 2
#define SMOKE_MG_POST 2
#define SMOKE_MG_COARSE 40

static inline int clampi(int v, int a, int b) { return v < a ? a : v > b ? b : v; }
static inline float clampf_(float v, float a, float b) { return v < a ? a : v > b ? b : v; }

// --- Layout -------------------------------------------------------------------------------------------------------------

static inline size_t cells(const SmokeGrid* g) { return (size_t)g->n[0] * g->n[1] * g->n[2]; }
static inline size_t faces(const SmokeGrid* g) { return (size_t)(g->n[0] + 1) * (g->n[1] + 1) * (g->n[2] + 1); }
static inline size_t ci(const SmokeGrid* g, int i, int j, int k) { return (size_t)i + (size_t)g->n[0] * ((size_t)j + (size_t)g->n[1] * k); }
static inline size_t fi(const SmokeGrid* g, int i, int j, int k) {
    return (size_t)i + (size_t)(g->n[0] + 1) * ((size_t)j + (size_t)(g->n[1] + 1) * k);
}

static bool alloc_fields(SmokeGrid* g) {
    size_t nc = cells(g), nf = faces(g);
    g->vel = calloc(nf * 3, sizeof(float));
    g->scal = calloc(nc * 4, sizeof(float));
    g->q = calloc(nc, sizeof(float));
    g->solid = calloc(nc, 1);
    g->solid_vel = calloc(nc * 3, sizeof(float));
    g->div_src = calloc(nc, sizeof(float));
    return g->vel && g->scal && g->q && g->solid && g->solid_vel && g->div_src;
}

static void free_fields(SmokeGrid* g) {
    free(g->vel), free(g->scal), free(g->q), free(g->solid), free(g->solid_vel), free(g->div_src);
    g->vel = g->scal = g->q = g->solid_vel = g->div_src = NULL;
    g->solid = NULL;
}

bool smoke_grid_init(SmokeGrid* g, const int vres[3], float h, vec3 lo) {
    memset(g, 0, sizeof *g);
    for (int a = 0; a < 3; a++) {
        g->vres[a] = vres[a] < 16 ? 16 : (vres[a] + 15) / 16 * 16;
        g->n[a] = g->vres[a];
    }
    g->h = h;
    g->lo = lo;
    if (!alloc_fields(g)) {
        smoke_grid_free(g);
        return false;
    }
    return true;
}

void smoke_grid_free(SmokeGrid* g) {
    free_fields(g);
    free(g->tmp);
    g->tmp = NULL;
    g->tmp_cap = 0;
}

bool smoke_grid_copy(SmokeGrid* dst, const SmokeGrid* src) {
    SmokeGrid c = *src;
    c.tmp = NULL;
    c.tmp_cap = 0;
    if (!alloc_fields(&c)) {
        free_fields(&c);
        return false;
    }
    size_t nc = cells(src), nf = faces(src);
    memcpy(c.vel, src->vel, nf * 3 * sizeof(float));
    memcpy(c.scal, src->scal, nc * 4 * sizeof(float));
    memcpy(c.q, src->q, nc * sizeof(float));
    memcpy(c.solid, src->solid, nc);
    memcpy(c.solid_vel, src->solid_vel, nc * 3 * sizeof(float));
    memcpy(c.div_src, src->div_src, nc * sizeof(float));
    *dst = c;
    return true;
}

bool smoke_grid_resize(SmokeGrid* g, const int box_lo[3], const int n[3]) {
    if (box_lo[0] == g->box_lo[0] && box_lo[1] == g->box_lo[1] && box_lo[2] == g->box_lo[2] && n[0] == g->n[0] &&
        n[1] == g->n[1] && n[2] == g->n[2])
        return true;
    SmokeGrid ng = *g;
    for (int a = 0; a < 3; a++) ng.box_lo[a] = box_lo[a], ng.n[a] = n[a];
    ng.tmp = NULL;
    ng.tmp_cap = 0;
    if (!alloc_fields(&ng)) {
        free_fields(&ng);
        return false;
    }
    int d[3];
    for (int a = 0; a < 3; a++) d[a] = g->box_lo[a] - ng.box_lo[a];
    for (int k = 0; k <= ng.n[2]; k++)
        for (int j = 0; j <= ng.n[1]; j++)
            for (int i = 0; i <= ng.n[0]; i++) {
                int oi = i - d[0], oj = j - d[1], ok = k - d[2];
                bool in_f = oi >= 0 && oj >= 0 && ok >= 0 && oi <= g->n[0] && oj <= g->n[1] && ok <= g->n[2];
                if (in_f)
                    for (int c = 0; c < 3; c++) ng.vel[fi(&ng, i, j, k) * 3 + c] = g->vel[fi(g, oi, oj, ok) * 3 + c];
                if (i < ng.n[0] && j < ng.n[1] && k < ng.n[2] && oi < g->n[0] && oj < g->n[1] && ok < g->n[2] && in_f) {
                    size_t a = ci(&ng, i, j, k), b = ci(g, oi, oj, ok);
                    for (int c = 0; c < 4; c++) ng.scal[a * 4 + c] = g->scal[b * 4 + c];
                    ng.q[a] = g->q[b];
                }
            }
    free_fields(g);
    free(g->tmp);
    *g = ng;
    return true;
}

static float* scratch(SmokeGrid* g, size_t floats) {
    if (g->tmp_cap < floats) {
        float* t = realloc(g->tmp, floats * sizeof(float));
        if (!t) return NULL;
        g->tmp = t;
        g->tmp_cap = floats;
    }
    return g->tmp;
}

// --- Sampling (positions in cells of the allocated box: cell (i, j, k) has its center at (i + .5, j + .5, k + .5)) -------

// Trilinear over a scalar channel at cell centers; cells outside the box read zero (open borders bring in nothing).
static float sample_scalar(const SmokeGrid* g, const float* f, int stride, int ch, float x, float y, float z) {
    x -= 0.5f, y -= 0.5f, z -= 0.5f;
    float fx = floorf(x), fy = floorf(y), fz = floorf(z);
    int i = (int)fx, j = (int)fy, k = (int)fz;
    float tx = x - fx, ty = y - fy, tz = z - fz, r = 0.0f;
    for (int n = 0; n < 8; n++) {
        int a = i + (n & 1), b = j + ((n >> 1) & 1), c = k + ((n >> 2) & 1);
        if (a < 0 || b < 0 || c < 0 || a >= g->n[0] || b >= g->n[1] || c >= g->n[2]) continue;
        float w = ((n & 1) ? tx : 1 - tx) * ((n & 2) ? ty : 1 - ty) * ((n & 4) ? tz : 1 - tz);
        r += w * f[ci(g, a, b, c) * stride + ch];
    }
    return r;
}

// Min and max of the 8 cells of a trilinear sample (MacCormack's clamp).
static void scalar_range(const SmokeGrid* g, const float* f, int stride, int ch, float x, float y, float z, float* lo, float* hi) {
    x -= 0.5f, y -= 0.5f, z -= 0.5f;
    int i = (int)floorf(x), j = (int)floorf(y), k = (int)floorf(z);
    float mn = 1e30f, mx = -1e30f;
    for (int n = 0; n < 8; n++) {
        int a = i + (n & 1), b = j + ((n >> 1) & 1), c = k + ((n >> 2) & 1);
        float v = (a < 0 || b < 0 || c < 0 || a >= g->n[0] || b >= g->n[1] || c >= g->n[2]) ? 0.0f : f[ci(g, a, b, c) * stride + ch];
        mn = fminf(mn, v), mx = fmaxf(mx, v);
    }
    *lo = mn, *hi = mx;
}

// One velocity component (MAC) at a position; clamped to the box (the border velocity extends outside).
static float sample_face(const SmokeGrid* g, const float* vel, int c, float x, float y, float z) {
    float p[3] = { x - 0.5f, y - 0.5f, z - 0.5f };
    p[c] += 0.5f; // component c lives at i - 1/2 along c: its own grid is shifted by half a cell
    int lim[3] = { g->n[0] - 1, g->n[1] - 1, g->n[2] - 1 };
    lim[c] = g->n[c];
    int b[3];
    float t[3];
    for (int a = 0; a < 3; a++) {
        float v = clampf_(p[a], 0.0f, (float)lim[a]);
        float f = floorf(v);
        b[a] = (int)f;
        if (b[a] >= lim[a]) b[a] = lim[a] > 0 ? lim[a] - 1 : 0;
        t[a] = v - (float)b[a];
    }
    float r = 0.0f;
    for (int n = 0; n < 8; n++) {
        int ii = b[0] + (n & 1), jj = b[1] + ((n >> 1) & 1), kk = b[2] + ((n >> 2) & 1);
        if (ii > lim[0]) ii = lim[0];
        if (jj > lim[1]) jj = lim[1];
        if (kk > lim[2]) kk = lim[2];
        float w = ((n & 1) ? t[0] : 1 - t[0]) * ((n & 2) ? t[1] : 1 - t[1]) * ((n & 4) ? t[2] : 1 - t[2]);
        r += w * vel[fi(g, ii, jj, kk) * 3 + c];
    }
    return r;
}

static void sample_vel(const SmokeGrid* g, const float* vel, float x, float y, float z, float out[3]) {
    for (int c = 0; c < 3; c++) out[c] = sample_face(g, vel, c, x, y, z);
}

// RK2 trace from p by s * dt (cells / s: velocity / h), s = -1 back, +1 forward.
static void trace(const SmokeGrid* g, const float* vel, float dt_h, float s, const float p[3], float out[3]) {
    float v1[3], m[3], v2[3];
    sample_vel(g, vel, p[0], p[1], p[2], v1);
    for (int a = 0; a < 3; a++) m[a] = p[a] + s * 0.5f * dt_h * v1[a];
    sample_vel(g, vel, m[0], m[1], m[2], v2);
    for (int a = 0; a < 3; a++) out[a] = p[a] + s * dt_h * v2[a];
}

// --- Advection ------------------------------------------------------------------------------------------------------------

typedef struct AdvJob {
    SmokeGrid* g;
    const SmokeDomain* d;
    float dt_h;
    const float* vel;   // the velocity that moves things
    const float* src;   // the field before (scalars: 4 per cell; velocity: 3 per face)
    const float* fwd;   // pass 1's result (MacCormack's second pass)
    float* dst;
    int pass;           // 0: semi-Lagrangian, 1: MacCormack correction
} AdvJob;

static void adv_scalars_rows(void* user, int start, int end) {
    AdvJob* J = user;
    SmokeGrid* g = J->g;
    for (int row = start; row < end; row++) {
        int j = row % g->n[1], k = row / g->n[1];
        for (int i = 0; i < g->n[0]; i++) {
            size_t c = ci(g, i, j, k);
            float p[3] = { i + 0.5f, j + 0.5f, k + 0.5f }, b[3];
            if (g->solid[c]) {
                for (int ch = 0; ch < 4; ch++) J->dst[c * 4 + ch] = 0.0f;
                continue;
            }
            trace(g, J->vel, J->dt_h, -1.0f, p, b);
            if (J->pass == 0) {
                for (int ch = 0; ch < 4; ch++) J->dst[c * 4 + ch] = sample_scalar(g, J->src, 4, ch, b[0], b[1], b[2]);
            } else {
                float f[3];
                trace(g, J->vel, J->dt_h, 1.0f, p, f);
                for (int ch = 0; ch < 4; ch++) {
                    float fwd = J->fwd[c * 4 + ch];
                    float back = sample_scalar(g, J->fwd, 4, ch, f[0], f[1], f[2]);
                    float v = fwd + 0.5f * (J->src[c * 4 + ch] - back), lo, hi;
                    scalar_range(g, J->src, 4, ch, b[0], b[1], b[2], &lo, &hi);
                    J->dst[c * 4 + ch] = (v < lo || v > hi) ? fwd : v;
                }
            }
        }
    }
}

static void adv_vel_rows(void* user, int start, int end) {
    AdvJob* J = user;
    SmokeGrid* g = J->g;
    for (int row = start; row < end; row++) {
        int j = row % (g->n[1] + 1), k = row / (g->n[1] + 1);
        for (int i = 0; i <= g->n[0]; i++) {
            size_t f = fi(g, i, j, k);
            for (int c = 0; c < 3; c++) {
                // face position of component c: (i, j + .5, k + .5) for u...
                float p[3] = { i + 0.5f, j + 0.5f, k + 0.5f }, b[3];
                p[c] -= 0.5f;
                trace(g, J->vel, J->dt_h, -1.0f, p, b);
                float fwd = sample_face(g, J->src, c, b[0], b[1], b[2]);
                if (J->pass == 0) {
                    J->dst[f * 3 + c] = fwd;
                } else {
                    float fw = J->fwd[f * 3 + c], q[3];
                    trace(g, J->vel, J->dt_h, 1.0f, p, q);
                    float back = sample_face(g, J->fwd, c, q[0], q[1], q[2]);
                    float v = fw + 0.5f * (J->src[f * 3 + c] - back);
                    // clamp: the 8 face values around the departure point
                    float pp[3] = { b[0] - 0.5f, b[1] - 0.5f, b[2] - 0.5f };
                    pp[c] += 0.5f;
                    int lim[3] = { g->n[0] - 1, g->n[1] - 1, g->n[2] - 1 };
                    lim[c] = g->n[c];
                    int bb[3];
                    for (int a = 0; a < 3; a++) bb[a] = clampi((int)floorf(clampf_(pp[a], 0.0f, (float)lim[a])), 0, lim[a]);
                    float lo = 1e30f, hi = -1e30f;
                    for (int n = 0; n < 8; n++) {
                        int ii = clampi(bb[0] + (n & 1), 0, lim[0]), jj = clampi(bb[1] + ((n >> 1) & 1), 0, lim[1]),
                            kk = clampi(bb[2] + ((n >> 2) & 1), 0, lim[2]);
                        float s = J->src[fi(g, ii, jj, kk) * 3 + c];
                        lo = fminf(lo, s), hi = fmaxf(hi, s);
                    }
                    J->dst[f * 3 + c] = (v < lo || v > hi) ? fw : v;
                }
            }
        }
    }
}

void smoke_grid_advect(SmokeGrid* g, const SmokeDomain* d, float dt) {
    size_t nc = cells(g), nf = faces(g);
    float* t = scratch(g, nc * 8 + nf * 6);
    if (!t) return;
    float *s_fwd = t, *s_out = t + nc * 4, *v_fwd = t + nc * 8, *v_out = v_fwd + nf * 3;
    AdvJob J = { g, d, dt / g->h, g->vel, g->scal, NULL, s_fwd, 0 };
    int rows_c = g->n[1] * g->n[2], rows_f = (g->n[1] + 1) * (g->n[2] + 1);
    bool mac = d->advection != SMOKE_ADV_SEMI_LAGRANGE;
    // scalars
    smoke_par_rows(rows_c, 4, adv_scalars_rows, &J);
    if (mac) {
        J.pass = 1, J.fwd = s_fwd, J.dst = s_out;
        smoke_par_rows(rows_c, 4, adv_scalars_rows, &J);
        memcpy(g->scal, s_out, nc * 4 * sizeof(float));
    } else {
        memcpy(g->scal, s_fwd, nc * 4 * sizeof(float));
    }
    // velocity (by itself)
    AdvJob V = { g, d, dt / g->h, g->vel, g->vel, NULL, v_fwd, 0 };
    smoke_par_rows(rows_f, 4, adv_vel_rows, &V);
    if (mac) {
        V.pass = 1, V.fwd = v_fwd, V.dst = v_out;
        smoke_par_rows(rows_f, 4, adv_vel_rows, &V);
        memcpy(g->vel, v_out, nf * 3 * sizeof(float));
    } else {
        memcpy(g->vel, v_fwd, nf * 3 * sizeof(float));
    }
}

// --- Sources, combustion, decay ----------------------------------------------------------------------------------------

// Value noise for the emission variation (cheap, smooth), 0..1.
static float hash3(int x, int y, int z, uint32_t seed) {
    uint32_t h = (uint32_t)x * 73856093u ^ (uint32_t)y * 19349663u ^ (uint32_t)z * 83492791u ^ seed * 2654435761u;
    h ^= h >> 13;
    h *= 0x5bd1e995u;
    h ^= h >> 15;
    return (float)(h & 0xffffff) / 16777215.0f;
}

static float value_noise(float x, float y, float z, uint32_t seed) {
    float fx = floorf(x), fy = floorf(y), fz = floorf(z);
    int i = (int)fx, j = (int)fy, k = (int)fz;
    float tx = x - fx, ty = y - fy, tz = z - fz;
    tx = tx * tx * (3 - 2 * tx), ty = ty * ty * (3 - 2 * ty), tz = tz * tz * (3 - 2 * tz);
    float r = 0;
    for (int n = 0; n < 8; n++) {
        float w = ((n & 1) ? tx : 1 - tx) * ((n & 2) ? ty : 1 - ty) * ((n & 4) ? tz : 1 - tz);
        r += w * hash3(i + (n & 1), j + ((n >> 1) & 1), k + ((n >> 2) & 1), seed);
    }
    return r;
}

static float smoke_emitter_noise(const SmokeObject* o, vec3 p, float time, float seed) {
    if (o->noise <= 0.0f) return 1.0f;
    float s = 1.0f / fmaxf(o->noise_scale, 1e-3f);
    float n = value_noise(p.x * s + time * 0.7f, p.y * s - time * 0.3f, p.z * s + time * 1.1f, (uint32_t)seed);
    return fmaxf(0.0f, 1.0f + o->noise * (2.0f * n - 1.0f));
}

typedef struct SrcJob {
    SmokeGrid* g;
    const SmokeDomain* d;
    const SmokeStepInput* in;
} SrcJob;

static void sources_rows(void* user, int start, int end) {
    SrcJob* J = user;
    SmokeGrid* g = J->g;
    const SmokeDomain* d = J->d;
    const SmokeStepInput* in = J->in;
    float dt = in->dt;
    float e_smoke = expf(-d->smoke_dissipation * dt), e_temp = expf(-d->temperature_cooling * dt);
    float e_flame = expf(-d->flame_dissipation * dt), e_fuel = expf(-d->fuel_dissipation * dt);
    float burn_frac = 1.0f - expf(-d->burn_rate * dt);
    for (int row = start; row < end; row++) {
        int j = row % g->n[1], k = row / g->n[1];
        for (int i = 0; i < g->n[0]; i++) {
            size_t c = ci(g, i, j, k);
            float* s = &g->scal[c * 4];
            float src = 0.0f;
            int vi = i + g->box_lo[0], vj = j + g->box_lo[1], vk = k + g->box_lo[2];
            g->solid[c] = 0;
            g->solid_vel[c * 3] = g->solid_vel[c * 3 + 1] = g->solid_vel[c * 3 + 2] = 0.0f;
            for (int e = 0; e < in->emitter_count; e++) {
                const SmokeFrameEmitter* em = &in->emitters[e];
                int li = vi - em->lo[0], lj = vj - em->lo[1], lk = vk - em->lo[2];
                if (li < 0 || lj < 0 || lk < 0 || li >= em->dim[0] || lj >= em->dim[1] || lk >= em->dim[2]) continue;
                float w = em->weight[(size_t)li + (size_t)em->dim[0] * ((size_t)lj + (size_t)em->dim[1] * lk)];
                if (w <= 0.0f) continue;
                if (em->collider) {
                    if (w >= 0.5f) {
                        g->solid[c] = 1;
                        vec3 p = v3((vi + 0.5f) * g->h + g->lo.x, (vj + 0.5f) * g->h + g->lo.y, (vk + 0.5f) * g->h + g->lo.z);
                        vec3 v = v3_add(em->lin_vel, v3_cross(em->ang_vel, v3_sub(p, em->center)));
                        g->solid_vel[c * 3] = v.x, g->solid_vel[c * 3 + 1] = v.y, g->solid_vel[c * 3 + 2] = v.z;
                    }
                    continue;
                }
                const SmokeObject* o = &em->set;
                if (o->noise > 0.0f) {
                    vec3 p = v3((vi + 0.5f) * g->h + g->lo.x, (vj + 0.5f) * g->h + g->lo.y, (vk + 0.5f) * g->h + g->lo.z);
                    w *= smoke_emitter_noise(o, p, in->time, em->noise_seed);
                }
                float add[4] = { o->density, o->temperature, o->fuel, o->flame };
                for (int ch = 0; ch < 4; ch++) {
                    float a = add[ch];
                    if (a == 0.0f) continue;
                    if (o->mode == SMOKE_EMIT_ADD) s[ch] += a * w * dt;
                    else if (o->mode == SMOKE_EMIT_MAX) s[ch] = fmaxf(s[ch], a * w);
                    else s[ch] += (a - s[ch]) * fminf(w, 1.0f);
                }
                src += o->expansion * w;
            }
            if (g->solid[c]) {
                s[0] = s[1] = s[2] = s[3] = 0.0f;
                g->div_src[c] = 0.0f;
                continue;
            }
            // combustion: fuel above the ignition temperature burns into heat, flame, smoke and expansion
            if (s[2] > 0.0f && s[1] >= d->ignition_temperature) {
                float burnt = s[2] * burn_frac;
                s[2] -= burnt;
                s[1] += d->heat_release * burnt;
                s[3] = fminf(1.0f, s[3] + d->flame_gain * burnt);
                s[0] += d->smoke_gain * burnt;
                if (dt > 0.0f) src += d->expansion * burnt / dt;
            }
            s[0] *= e_smoke, s[1] *= e_temp, s[3] *= e_flame, s[2] *= e_fuel;
            for (int ch = 0; ch < 4; ch++)
                if (!(s[ch] > 0.0f)) s[ch] = 0.0f; // also NaN
            g->div_src[c] = src;
        }
    }
}

// Does the emitter move the gas (an initial / normal velocity, or its own motion with a factor)?
bool smoke_emitter_moves(const SmokeFrameEmitter* em) {
    const SmokeObject* o = &em->set;
    if (em->collider || o->velocity_influence <= 0.0f) return false;
    return v3_len(o->velocity) > 0.0f || o->velocity_normal != 0.0f ||
           (o->velocity_factor != 0.0f && (v3_len(em->lin_vel) > 0.0f || v3_len(em->ang_vel) > 0.0f));
}

typedef struct EmitVelJob {
    SmokeGrid* g;
    const SmokeStepInput* in;
} EmitVelJob;

// The emitted velocity, per face (as the GPU's pass): each emitter that moves the gas pulls the face toward its
// velocity by its weight in the face's cells (the minus side, then the plus side).
static void emit_vel_rows(void* user, int start, int end) {
    EmitVelJob* J = user;
    SmokeGrid* g = J->g;
    const SmokeStepInput* in = J->in;
    for (int row = start; row < end; row++) {
        int j = row % (g->n[1] + 1), k = row / (g->n[1] + 1);
        for (int i = 0; i <= g->n[0]; i++) {
            int f3[3] = { i, j, k };
            float* u = &g->vel[fi(g, i, j, k) * 3];
            for (int c = 0; c < 3; c++) {
                bool skip = false;
                for (int e2 = 0; e2 < 3; e2++)
                    if (e2 != c && f3[e2] >= g->n[e2]) skip = true;
                if (skip) continue;
                for (int e = 0; e < in->emitter_count; e++) {
                    const SmokeFrameEmitter* em = &in->emitters[e];
                    if (!smoke_emitter_moves(em)) continue;
                    const SmokeObject* o = &em->set;
                    for (int side = 0; side < 2; side++) {
                        int cc[3] = { i, j, k };
                        if (side == 0) cc[c] -= 1;
                        if (cc[0] < 0 || cc[1] < 0 || cc[2] < 0 || cc[0] >= g->n[0] || cc[1] >= g->n[1] || cc[2] >= g->n[2]) continue;
                        int vi = cc[0] + g->box_lo[0], vj = cc[1] + g->box_lo[1], vk = cc[2] + g->box_lo[2];
                        int li = vi - em->lo[0], lj = vj - em->lo[1], lk = vk - em->lo[2];
                        if (li < 0 || lj < 0 || lk < 0 || li >= em->dim[0] || lj >= em->dim[1] || lk >= em->dim[2]) continue;
                        size_t wi = (size_t)li + (size_t)em->dim[0] * ((size_t)lj + (size_t)em->dim[1] * lk);
                        float w = em->weight[wi] * o->velocity_influence;
                        if (w <= 0.0f) continue;
                        vec3 p = v3((vi + 0.5f) * g->h + g->lo.x, (vj + 0.5f) * g->h + g->lo.y, (vk + 0.5f) * g->h + g->lo.z);
                        vec3 v = v3_add(o->velocity, v3_scale(v3_add(em->lin_vel, v3_cross(em->ang_vel, v3_sub(p, em->center))),
                                                              o->velocity_factor));
                        if (em->normal && o->velocity_normal != 0.0f)
                            v = v3_add(v, v3_scale(v3(em->normal[wi * 3], em->normal[wi * 3 + 1], em->normal[wi * 3 + 2]),
                                                   o->velocity_normal));
                        float vv[3] = { v.x, v.y, v.z };
                        u[c] += (vv[c] - u[c]) * fminf(w, 1.0f);
                    }
                }
            }
        }
    }
}

static void emit_velocity(SmokeGrid* g, const SmokeStepInput* in) {
    bool any = false;
    for (int e = 0; e < in->emitter_count; e++) any |= smoke_emitter_moves(&in->emitters[e]);
    if (!any) return;
    EmitVelJob J = { g, in };
    smoke_par_rows((g->n[1] + 1) * (g->n[2] + 1), 4, emit_vel_rows, &J);
}

void smoke_grid_sources(SmokeGrid* g, const SmokeDomain* d, const SmokeStepInput* in) {
    SrcJob J = { g, d, in };
    smoke_par_rows(g->n[1] * g->n[2], 4, sources_rows, &J);
    emit_velocity(g, in);
}

// --- Forces -------------------------------------------------------------------------------------------------------------

typedef struct ForceJob {
    SmokeGrid* g;
    const SmokeDomain* d;
    const SmokeStepInput* in;
    float* cell_force; // 3 per cell (vorticity, noise, fields), then spread to the faces
    float* curl;       // 4 per cell: curl and its magnitude
} ForceJob;

static void cell_velocity(const SmokeGrid* g, int i, int j, int k, float v[3]) {
    i = clampi(i, 0, g->n[0] - 1), j = clampi(j, 0, g->n[1] - 1), k = clampi(k, 0, g->n[2] - 1);
    v[0] = 0.5f * (g->vel[fi(g, i, j, k) * 3] + g->vel[fi(g, i + 1, j, k) * 3]);
    v[1] = 0.5f * (g->vel[fi(g, i, j, k) * 3 + 1] + g->vel[fi(g, i, j + 1, k) * 3 + 1]);
    v[2] = 0.5f * (g->vel[fi(g, i, j, k) * 3 + 2] + g->vel[fi(g, i, j, k + 1) * 3 + 2]);
}

static void curl_rows(void* user, int start, int end) {
    ForceJob* J = user;
    SmokeGrid* g = J->g;
    float inv2h = 0.5f / g->h;
    for (int row = start; row < end; row++) {
        int j = row % g->n[1], k = row / g->n[1];
        for (int i = 0; i < g->n[0]; i++) {
            float xp[3], xm[3], yp[3], ym[3], zp[3], zm[3];
            cell_velocity(g, i + 1, j, k, xp), cell_velocity(g, i - 1, j, k, xm);
            cell_velocity(g, i, j + 1, k, yp), cell_velocity(g, i, j - 1, k, ym);
            cell_velocity(g, i, j, k + 1, zp), cell_velocity(g, i, j, k - 1, zm);
            float wx = (yp[2] - ym[2] - (zp[1] - zm[1])) * inv2h;
            float wy = (zp[0] - zm[0] - (xp[2] - xm[2])) * inv2h;
            float wz = (xp[1] - xm[1] - (yp[0] - ym[0])) * inv2h;
            float* o = &J->curl[ci(g, i, j, k) * 4];
            o[0] = wx, o[1] = wy, o[2] = wz, o[3] = sqrtf(wx * wx + wy * wy + wz * wz);
        }
    }
}

static float content(const float* s) { return s[0] + fabsf(s[1]) + s[3] + s[2]; }

static void cell_force_rows(void* user, int start, int end) {
    ForceJob* J = user;
    SmokeGrid* g = J->g;
    const SmokeDomain* d = J->d;
    const SmokeStepInput* in = J->in;
    float h = g->h;
    float nscale = d->noise_scale > 1e-4f ? d->noise_scale : 1e-4f;
    float t = in->time * d->noise_speed;
    for (int row = start; row < end; row++) {
        int j = row % g->n[1], k = row / g->n[1];
        for (int i = 0; i < g->n[0]; i++) {
            size_t c = ci(g, i, j, k);
            float f[3] = { 0, 0, 0 };
            if (g->solid[c]) {
                J->cell_force[c * 3] = J->cell_force[c * 3 + 1] = J->cell_force[c * 3 + 2] = 0.0f;
                continue;
            }
            const float* s = &g->scal[c * 4];
            float mask = clampf_(content(s) * 4.0f, 0.0f, 1.0f);
            float m = 1.0f - d->noise_mask * (1.0f - mask);
            // vorticity confinement (Fedkiw et al. 2001): f = eps h (N x w), N = grad|w| / |grad|w||
            if (d->vorticity > 0.0f) {
                int ip = clampi(i + 1, 0, g->n[0] - 1), im = clampi(i - 1, 0, g->n[0] - 1);
                int jp = clampi(j + 1, 0, g->n[1] - 1), jm = clampi(j - 1, 0, g->n[1] - 1);
                int kp = clampi(k + 1, 0, g->n[2] - 1), km = clampi(k - 1, 0, g->n[2] - 1);
                float gx = J->curl[ci(g, ip, j, k) * 4 + 3] - J->curl[ci(g, im, j, k) * 4 + 3];
                float gy = J->curl[ci(g, i, jp, k) * 4 + 3] - J->curl[ci(g, i, jm, k) * 4 + 3];
                float gz = J->curl[ci(g, i, j, kp) * 4 + 3] - J->curl[ci(g, i, j, km) * 4 + 3];
                float gl = sqrtf(gx * gx + gy * gy + gz * gz);
                if (gl > 1e-8f) {
                    gx /= gl, gy /= gl, gz /= gl;
                    const float* w = &J->curl[c * 4];
                    float e = d->vorticity * h * m;
                    f[0] += e * (gy * w[2] - gz * w[1]);
                    f[1] += e * (gz * w[0] - gx * w[2]);
                    f[2] += e * (gx * w[1] - gy * w[0]);
                }
            }
            if (d->noise_strength > 0.0f && m > 0.0f) {
                vec3 pw = mat4_mul_point(in->to_world, v3((float)(i + g->box_lo[0]) + 0.5f, (float)(j + g->box_lo[1]) + 0.5f,
                                                          (float)(k + g->box_lo[2]) + 0.5f));
                pw = v3_add(pw, v3(0.31f * t, -0.17f * t, -0.9f * t));
                vec3 n = pk_curl_noise(pw, 1.0f / nscale, d->noise_octaves > 0 ? d->noise_octaves : 1, 1234567u);
                n = mat4_mul_dir(in->world_dir_to_domain, n);
                float a = d->noise_strength * m;
                f[0] += a * n.x, f[1] += a * n.y, f[2] += a * n.z;
            }
            if (d->disturbance > 0.0f || d->shredding > 0.0f) { // S9: shaping
                int ip = clampi(i + 1, 0, g->n[0] - 1), im = clampi(i - 1, 0, g->n[0] - 1);
                int jp = clampi(j + 1, 0, g->n[1] - 1), jm = clampi(j - 1, 0, g->n[1] - 1);
                int kp = clampi(k + 1, 0, g->n[2] - 1), km = clampi(k - 1, 0, g->n[2] - 1);
                const float *sxp = &g->scal[ci(g, ip, j, k) * 4], *sxm = &g->scal[ci(g, im, j, k) * 4];
                const float *syp = &g->scal[ci(g, i, jp, k) * 4], *sym = &g->scal[ci(g, i, jm, k) * 4];
                const float *szp = &g->scal[ci(g, i, j, kp) * 4], *szm = &g->scal[ci(g, i, j, km) * 4];
                if (d->disturbance > 0.0f) {
                    // the front: the edge of the gas (its content falls across the cell) moving toward the clear side
                    float ex = 0.5f * (content(sxp) - content(sxm)), ey = 0.5f * (content(syp) - content(sym));
                    float ez = 0.5f * (content(szp) - content(szm));
                    float el = sqrtf(ex * ex + ey * ey + ez * ez);
                    float front = 0.0f;
                    if (el > 1e-6f) {
                        float v[3];
                        cell_velocity(g, i, j, k, v);
                        float vl = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
                        float out = -(v[0] * ex + v[1] * ey + v[2] * ez) / (el * (vl + 0.05f));
                        front = clampf_(el * 4.0f, 0.0f, 1.0f) * clampf_(out, 0.0f, 1.0f);
                    }
                    float fr = clampf_(d->disturbance_front, 0.0f, 1.0f);
                    float w = (1.0f - fr) * mask + fr * front;
                    if (w > 0.0f) {
                        vec3 pw = mat4_mul_point(in->to_world, v3((float)(i + g->box_lo[0]) + 0.5f, (float)(j + g->box_lo[1]) + 0.5f,
                                                                  (float)(k + g->box_lo[2]) + 0.5f));
                        float ts = in->time * 3.0f; // it changes fast: a push, not a flow
                        pw = v3_add(pw, v3(-0.53f * ts, 0.71f * ts, 0.37f * ts));
                        float ds = d->disturbance_scale > 1e-4f ? d->disturbance_scale : 1e-4f;
                        vec3 n = mat4_mul_dir(in->world_dir_to_domain, pk_curl_noise(pw, 1.0f / ds, 1, 7654321u));
                        float a = d->disturbance * w;
                        f[0] += a * n.x, f[1] += a * n.y, f[2] += a * n.z;
                    }
                }
                if (d->shredding > 0.0f) {
                    // along the heat gradient (temperature + flame): toward the heat where it changes sharply (more than 1/4
                    // across a cell), away from it where it changes softly
                    float tx = 0.5f * (sxp[1] + sxp[3] - sxm[1] - sxm[3]), ty = 0.5f * (syp[1] + syp[3] - sym[1] - sym[3]);
                    float tz = 0.5f * (szp[1] + szp[3] - szm[1] - szm[3]);
                    float tl = sqrtf(tx * tx + ty * ty + tz * tz);
                    if (tl > 1e-6f) {
                        float a = d->shredding * clampf_(tl * 8.0f - 1.0f, -1.0f, 1.0f) * clampf_((fabsf(s[1]) + s[3]) * 4.0f, 0.0f, 1.0f) / tl;
                        f[0] += a * tx, f[1] += a * ty, f[2] += a * tz;
                    }
                }
            }
            if ((d->wind.x != 0.0f || d->wind.y != 0.0f || d->wind.z != 0.0f) && mask > 0.0f) {
                f[0] += in->wind.x * mask, f[1] += in->wind.y * mask, f[2] += in->wind.z * mask;
            }
            if (in->world && in->world->fields > 0) {
                vec3 pw = mat4_mul_point(in->to_world, v3((float)(i + g->box_lo[0]) + 0.5f, (float)(j + g->box_lo[1]) + 0.5f,
                                                          (float)(k + g->box_lo[2]) + 0.5f));
                float v[3];
                cell_velocity(g, i, j, k, v);
                vec3 vw = mat4_mul_dir(in->domain_dir_to_world, v3(v[0], v[1], v[2]));
                vec3 fw = phys_world_force(in->world, NULL, pw, vw, h, 0.0f, (int)c, 0);
                vec3 fd = mat4_mul_dir(in->world_dir_to_domain, fw);
                f[0] += fd.x * mask, f[1] += fd.y * mask, f[2] += fd.z * mask;
            }
            J->cell_force[c * 3] = f[0], J->cell_force[c * 3 + 1] = f[1], J->cell_force[c * 3 + 2] = f[2];
        }
    }
}

static void face_force_rows(void* user, int start, int end) {
    ForceJob* J = user;
    SmokeGrid* g = J->g;
    const SmokeDomain* d = J->d;
    const SmokeStepInput* in = J->in;
    float dt = in->dt;
    float gs = d->gravity_scale;
    float glen = v3_len(in->gravity);
    vec3 up = glen > 0.0f ? v3_scale(in->gravity, -1.0f / glen) : v3(0, 0, 1);
    float upv[3] = { up.x, up.y, up.z };
    float damp = expf(-d->velocity_damping * dt) * (1.0f - in->hold); // S29: "hold the frame"
    for (int row = start; row < end; row++) {
        int j = row % (g->n[1] + 1), k = row / (g->n[1] + 1);
        for (int i = 0; i <= g->n[0]; i++) {
            size_t f = fi(g, i, j, k);
            for (int c = 0; c < 3; c++) {
                int I[3] = { i, j, k };
                // the two cells of the face: a (minus side) and b
                int b[3] = { i, j, k }, a[3] = { i, j, k };
                a[c] -= 1;
                bool skip = false;
                for (int e = 0; e < 3; e++)
                    if (e != c && I[e] >= g->n[e]) skip = true;
                if (skip) continue;
                bool ina = a[c] >= 0, inb = b[c] < g->n[c];
                size_t ca = ina ? ci(g, a[0], a[1], a[2]) : 0, cb = inb ? ci(g, b[0], b[1], b[2]) : 0;
                float sa_t = ina ? g->scal[ca * 4 + 1] : 0.0f, sb_t = inb ? g->scal[cb * 4 + 1] : 0.0f;
                float sa_d = ina ? g->scal[ca * 4] : 0.0f, sb_d = inb ? g->scal[cb * 4] : 0.0f;
                float T = 0.5f * (sa_t + sb_t), rho = 0.5f * (sa_d + sb_d);
                float acc = glen * gs * (d->buoyancy_heat * T - d->buoyancy_density * rho) * upv[c];
                float cf = 0.5f * ((ina ? J->cell_force[ca * 3 + c] : 0.0f) + (inb ? J->cell_force[cb * 3 + c] : 0.0f));
                float* u = &g->vel[f * 3 + c];
                *u = (*u + dt * (acc + cf)) * damp;
            }
        }
    }
}

void smoke_grid_forces(SmokeGrid* g, const SmokeDomain* d, const SmokeStepInput* in) {
    size_t nc = cells(g);
    float* t = scratch(g, nc * 7);
    if (!t) return;
    ForceJob J = { g, d, in, t, t + nc * 3 };
    if (d->vorticity > 0.0f) smoke_par_rows(g->n[1] * g->n[2], 4, curl_rows, &J);
    smoke_par_rows(g->n[1] * g->n[2], 2, cell_force_rows, &J);
    smoke_par_rows((g->n[1] + 1) * (g->n[2] + 1), 4, face_force_rows, &J);
}

// --- Pressure projection: multigrid ------------------------------------------------------------------------------------

typedef struct MgLevel {
    int n[3];
    float *q, *b, *r;
    uint8_t* solid;
} MgLevel;

typedef struct MgCtx {
    MgLevel lv[SMOKE_MG_LEVELS];
    int levels;
    uint8_t walls; // closed walls (SmokeWall bits)
    int parity, level;
} MgCtx;

static inline size_t lci(const MgLevel* L, int i, int j, int k) { return (size_t)i + (size_t)L->n[0] * ((size_t)j + (size_t)L->n[1] * k); }

// The cell's neighbor along axis a, side s (-1 / +1): its index, or -1 for an open border (Dirichlet 0) and -2 for a
// closed one / a solid (Neumann).
static inline long long nb_of(const MgCtx* M, const MgLevel* L, int i, int j, int k, int a, int s) {
    int p[3] = { i, j, k };
    p[a] += s;
    if (p[a] < 0 || p[a] >= L->n[a]) {
        int bit = 1 << (a * 2 + (s > 0 ? 1 : 0));
        return (M->walls & bit) ? -2 : -1;
    }
    size_t n = lci(L, p[0], p[1], p[2]);
    return L->solid[n] ? -2 : (long long)n;
}

static void mg_smooth_rows(void* user, int start, int end) {
    MgCtx* M = user;
    MgLevel* L = &M->lv[M->level];
    for (int row = start; row < end; row++) {
        int j = row % L->n[1], k = row / L->n[1];
        for (int i = (j + k + M->parity) & 1; i < L->n[0]; i += 2) {
            size_t c = lci(L, i, j, k);
            if (L->solid[c]) {
                L->q[c] = 0.0f;
                continue;
            }
            float sum = L->b[c], diag = 0.0f;
            for (int a = 0; a < 3; a++)
                for (int s = -1; s <= 1; s += 2) {
                    long long n = nb_of(M, L, i, j, k, a, s);
                    if (n == -2) continue;
                    diag += n >= 0 ? 1.0f : 2.0f; // open border: p = 0 on the face (the same place on every level)
                    if (n >= 0) sum += L->q[n];
                }
            L->q[c] = diag > 0.0f ? sum / diag : 0.0f;
        }
    }
}

static void mg_smooth(MgCtx* M, int level, int sweeps) {
    M->level = level;
    MgLevel* L = &M->lv[level];
    for (int s = 0; s < sweeps; s++)
        for (int p = 0; p < 2; p++) {
            M->parity = p;
            smoke_par_rows(L->n[1] * L->n[2], 4, mg_smooth_rows, M);
        }
}

static void mg_residual_rows(void* user, int start, int end) {
    MgCtx* M = user;
    MgLevel* L = &M->lv[M->level];
    for (int row = start; row < end; row++) {
        int j = row % L->n[1], k = row / L->n[1];
        for (int i = 0; i < L->n[0]; i++) {
            size_t c = lci(L, i, j, k);
            if (L->solid[c]) {
                L->r[c] = 0.0f;
                continue;
            }
            float aq = 0.0f;
            for (int a = 0; a < 3; a++)
                for (int s = -1; s <= 1; s += 2) {
                    long long n = nb_of(M, L, i, j, k, a, s);
                    if (n == -2) continue;
                    aq += n >= 0 ? L->q[c] - L->q[n] : 2.0f * L->q[c]; // open border: zero on the face
                }
            L->r[c] = L->b[c] - aq;
        }
    }
}

static void mg_restrict_rows(void* user, int start, int end) { // r of level -> b of level + 1 (q of level + 1 = 0)
    MgCtx* M = user;
    MgLevel *F = &M->lv[M->level], *C = &M->lv[M->level + 1];
    for (int row = start; row < end; row++) {
        int j = row % C->n[1], k = row / C->n[1];
        for (int i = 0; i < C->n[0]; i++) {
            float sum = 0.0f;
            for (int n = 0; n < 8; n++) sum += F->r[lci(F, 2 * i + (n & 1), 2 * j + ((n >> 1) & 1), 2 * k + ((n >> 2) & 1))];
            size_t c = lci(C, i, j, k);
            C->b[c] = C->solid[c] ? 0.0f : 0.5f * sum;
            C->q[c] = 0.0f;
        }
    }
}

static void mg_prolong_rows(void* user, int start, int end) { // q of level + 1 added to q of level (trilinear)
    MgCtx* M = user;
    MgLevel *F = &M->lv[M->level], *C = &M->lv[M->level + 1];
    for (int row = start; row < end; row++) {
        int j = row % F->n[1], k = row / F->n[1];
        for (int i = 0; i < F->n[0]; i++) {
            size_t f = lci(F, i, j, k);
            if (F->solid[f]) continue;
            int I[3] = { i >> 1, j >> 1, k >> 1 }, o[3] = { (i & 1) ? 1 : -1, (j & 1) ? 1 : -1, (k & 1) ? 1 : -1 };
            float v = 0.0f;
            for (int n = 0; n < 8; n++) {
                int p[3];
                float w = 1.0f, sign = 1.0f;
                for (int a = 0; a < 3; a++) {
                    bool far = (n >> a) & 1;
                    p[a] = I[a] + (far ? o[a] : 0);
                    if (p[a] < 0 || p[a] >= C->n[a]) {
                        // outside: an open border's ghost is the mirror (zero on the face), a closed one's the same value
                        int bit = 1 << (a * 2 + (p[a] < 0 ? 0 : 1));
                        if (!(M->walls & bit)) sign = -sign;
                        p[a] = clampi(p[a], 0, C->n[a] - 1);
                    }
                    w *= far ? 0.25f : 0.75f;
                }
                v += sign * w * C->q[lci(C, p[0], p[1], p[2])];
            }
            F->q[f] += v;
        }
    }
}

static void mg_vcycle(MgCtx* M, int level) {
    MgLevel* L = &M->lv[level];
    if (level == M->levels - 1) {
        mg_smooth(M, level, SMOKE_MG_COARSE);
        return;
    }
    mg_smooth(M, level, SMOKE_MG_PRE);
    M->level = level;
    smoke_par_rows(L->n[1] * L->n[2], 4, mg_residual_rows, M);
    M->level = level;
    MgLevel* C = &M->lv[level + 1];
    smoke_par_rows(C->n[1] * C->n[2], 4, mg_restrict_rows, M);
    mg_vcycle(M, level + 1);
    M->level = level;
    smoke_par_rows(L->n[1] * L->n[2], 4, mg_prolong_rows, M);
    mg_smooth(M, level, SMOKE_MG_POST);
}

typedef struct DivJob {
    SmokeGrid* g;
    float* b;
    float h;
} DivJob;

static float face_div(const SmokeGrid* g, int i, int j, int k) {
    return (g->vel[fi(g, i + 1, j, k) * 3] - g->vel[fi(g, i, j, k) * 3] + g->vel[fi(g, i, j + 1, k) * 3 + 1] -
            g->vel[fi(g, i, j, k) * 3 + 1] + g->vel[fi(g, i, j, k + 1) * 3 + 2] - g->vel[fi(g, i, j, k) * 3 + 2]) /
           g->h;
}

static void rhs_rows(void* user, int start, int end) {
    DivJob* J = user;
    SmokeGrid* g = J->g;
    float h2 = g->h * g->h;
    for (int row = start; row < end; row++) {
        int j = row % g->n[1], k = row / g->n[1];
        for (int i = 0; i < g->n[0]; i++) {
            size_t c = ci(g, i, j, k);
            J->b[c] = g->solid[c] ? 0.0f : -h2 * (face_div(g, i, j, k) - g->div_src[c]);
        }
    }
}

// Solid faces take the collider's velocity, closed walls zero.
static void enforce_boundaries(SmokeGrid* g, uint8_t walls) {
    for (int k = 0; k <= g->n[2]; k++)
        for (int j = 0; j <= g->n[1]; j++)
            for (int i = 0; i <= g->n[0]; i++) {
                int I[3] = { i, j, k };
                for (int c = 0; c < 3; c++) {
                    bool skip = false;
                    for (int e = 0; e < 3; e++)
                        if (e != c && I[e] >= g->n[e]) skip = true;
                    if (skip) continue;
                    int a[3] = { i, j, k };
                    a[c] -= 1;
                    bool ina = a[c] >= 0, inb = I[c] < g->n[c];
                    float* u = &g->vel[fi(g, i, j, k) * 3 + c];
                    if (!ina && (walls & (1 << (c * 2)))) {
                        *u = 0.0f;
                        continue;
                    }
                    if (!inb && (walls & (1 << (c * 2 + 1)))) {
                        *u = 0.0f;
                        continue;
                    }
                    size_t ca = ina ? ci(g, a[0], a[1], a[2]) : 0, cb = inb ? ci(g, i, j, k) : 0;
                    bool sa = ina && g->solid[ca], sb = inb && g->solid[cb];
                    if (sa && sb) *u = 0.5f * (g->solid_vel[ca * 3 + c] + g->solid_vel[cb * 3 + c]);
                    else if (sa) *u = g->solid_vel[ca * 3 + c];
                    else if (sb) *u = g->solid_vel[cb * 3 + c];
                }
            }
}

typedef struct GradJob {
    SmokeGrid* g;
    uint8_t walls;
} GradJob;

static void grad_rows(void* user, int start, int end) {
    GradJob* J = user;
    SmokeGrid* g = J->g;
    float ih = 1.0f / g->h;
    for (int row = start; row < end; row++) {
        int j = row % (g->n[1] + 1), k = row / (g->n[1] + 1);
        for (int i = 0; i <= g->n[0]; i++) {
            int I[3] = { i, j, k };
            for (int c = 0; c < 3; c++) {
                bool skip = false;
                for (int e = 0; e < 3; e++)
                    if (e != c && I[e] >= g->n[e]) skip = true;
                if (skip) continue;
                int a[3] = { i, j, k };
                a[c] -= 1;
                bool ina = a[c] >= 0, inb = I[c] < g->n[c];
                if ((!ina && (J->walls & (1 << (c * 2)))) || (!inb && (J->walls & (1 << (c * 2 + 1))))) continue;
                size_t ca = ina ? ci(g, a[0], a[1], a[2]) : 0, cb = inb ? ci(g, i, j, k) : 0;
                if ((ina && g->solid[ca]) || (inb && g->solid[cb])) continue;
                float qa = ina ? g->q[ca] : 0.0f, qb = inb ? g->q[cb] : 0.0f;
                // an open border face is half a cell from its cell's center (p = 0 on the face)
                g->vel[fi(g, i, j, k) * 3 + c] -= (qb - qa) * ((ina && inb) ? ih : 2.0f * ih);
            }
        }
    }
}

void smoke_grid_project(SmokeGrid* g, const SmokeDomain* d, float dt, int vcycles) {
    (void)dt;
    enforce_boundaries(g, d->closed_walls);
    // levels: halve while every size stays even and >= 4
    MgCtx M;
    memset(&M, 0, sizeof M);
    M.walls = d->closed_walls;
    int n[3] = { g->n[0], g->n[1], g->n[2] };
    size_t total = 0;
    int levels = 0;
    while (levels < SMOKE_MG_LEVELS) {
        M.lv[levels].n[0] = n[0], M.lv[levels].n[1] = n[1], M.lv[levels].n[2] = n[2];
        total += (size_t)n[0] * n[1] * n[2];
        levels++;
        if ((n[0] & 1) || (n[1] & 1) || (n[2] & 1) || n[0] < 8 || n[1] < 8 || n[2] < 8) break;
        n[0] /= 2, n[1] /= 2, n[2] /= 2;
    }
    M.levels = levels;
    float* buf = malloc(total * 3 * sizeof(float));
    uint8_t* sbuf = malloc(total);
    if (!buf || !sbuf) {
        free(buf);
        free(sbuf);
        return;
    }
    size_t off = 0;
    for (int l = 0; l < levels; l++) {
        MgLevel* L = &M.lv[l];
        size_t nn = (size_t)L->n[0] * L->n[1] * L->n[2];
        L->q = buf + off * 3;
        L->b = L->q + nn;
        L->r = L->b + nn;
        L->solid = sbuf + off;
        off += nn;
    }
    // level 0: the grid's solids and pressure (warm start); coarser: solid when every child is
    memcpy(M.lv[0].solid, g->solid, cells(g));
    memcpy(M.lv[0].q, g->q, cells(g) * sizeof(float));
    for (int l = 1; l < levels; l++) {
        MgLevel *F = &M.lv[l - 1], *C = &M.lv[l];
        for (int k = 0; k < C->n[2]; k++)
            for (int j = 0; j < C->n[1]; j++)
                for (int i = 0; i < C->n[0]; i++) {
                    int all = 1;
                    for (int q = 0; q < 8; q++) all &= F->solid[lci(F, 2 * i + (q & 1), 2 * j + ((q >> 1) & 1), 2 * k + ((q >> 2) & 1))];
                    C->solid[lci(C, i, j, k)] = (uint8_t)all;
                }
    }
    DivJob D = { g, M.lv[0].b, g->h };
    smoke_par_rows(g->n[1] * g->n[2], 4, rhs_rows, &D);
    for (int v = 0; v < vcycles; v++) mg_vcycle(&M, 0);
    memcpy(g->q, M.lv[0].q, cells(g) * sizeof(float));
    GradJob G = { g, d->closed_walls };
    smoke_par_rows((g->n[1] + 1) * (g->n[2] + 1), 4, grad_rows, &G);
    float vmax;
    float div = smoke_grid_divergence(g, &vmax);
    g->residual = (double)div * g->h / fmax((double)vmax, 1e-3);
    free(buf);
    free(sbuf);
}

float smoke_grid_divergence(const SmokeGrid* g, float* max_speed) {
    float worst = 0.0f, vmax = 0.0f;
    for (int k = 0; k < g->n[2]; k++)
        for (int j = 0; j < g->n[1]; j++)
            for (int i = 0; i < g->n[0]; i++) {
                size_t c = ci(g, i, j, k);
                if (g->solid[c]) continue;
                worst = fmaxf(worst, fabsf(face_div(g, i, j, k) - g->div_src[c]));
            }
    size_t nf = faces(g);
    for (size_t f = 0; f < nf * 3; f++) vmax = fmaxf(vmax, fabsf(g->vel[f]));
    if (max_speed) *max_speed = vmax;
    return worst;
}

float smoke_grid_total(const SmokeGrid* g, int channel) {
    double s = 0.0;
    size_t nc = cells(g);
    for (size_t c = 0; c < nc; c++) s += g->scal[c * 4 + channel];
    return (float)(s * (double)g->h * g->h * g->h);
}

// --- The step ------------------------------------------------------------------------------------------------------------

void smoke_grid_step(SmokeGrid* g, const SmokeDomain* d, const SmokeStepInput* in) {
    static int prof = -1;
    if (prof < 0) prof = getenv("TLENDER_SMOKE_PROFILE") != NULL;
    double t0 = prof ? tl_time_seconds() : 0.0;
    smoke_grid_advect(g, d, in->dt);
    double t1 = prof ? tl_time_seconds() : 0.0;
    smoke_grid_sources(g, d, in);
    double t2 = prof ? tl_time_seconds() : 0.0;
    smoke_grid_forces(g, d, in);
    double t3 = prof ? tl_time_seconds() : 0.0;
    smoke_grid_project(g, d, in->dt, d->pressure_iterations > 0 ? d->pressure_iterations : 1);
    if (prof)
        fprintf(stderr, "[smoke cpu step] %dx%dx%d: advect %.2f ms, sources %.2f, forces %.2f, project %.2f\n", g->n[0], g->n[1], g->n[2],
                (t1 - t0) * 1e3, (t2 - t1) * 1e3, (t3 - t2) * 1e3, (tl_time_seconds() - t3) * 1e3);
    g->steps++;
}

// --- Adaptive box --------------------------------------------------------------------------------------------------------

void smoke_grid_needed_box(const SmokeGrid* g, const SmokeFrameEmitter* em, int count, int margin, float threshold, int lo[3],
                           int n[3]) {
    int a[3] = { 1 << 30, 1 << 30, 1 << 30 }, b[3] = { -(1 << 30), -(1 << 30), -(1 << 30) };
    bool any = false;
    for (int k = 0; k < g->n[2]; k++)
        for (int j = 0; j < g->n[1]; j++)
            for (int i = 0; i < g->n[0]; i++) {
                const float* s = &g->scal[ci(g, i, j, k) * 4];
                if (content(s) <= threshold) continue;
                int p[3] = { i + g->box_lo[0], j + g->box_lo[1], k + g->box_lo[2] };
                for (int x = 0; x < 3; x++) a[x] = p[x] < a[x] ? p[x] : a[x], b[x] = p[x] > b[x] ? p[x] : b[x];
                any = true;
            }
    for (int e = 0; e < count; e++) {
        if (em[e].collider) continue;
        for (int x = 0; x < 3; x++) {
            a[x] = em[e].lo[x] < a[x] ? em[e].lo[x] : a[x];
            int hi = em[e].lo[x] + em[e].dim[x] - 1;
            b[x] = hi > b[x] ? hi : b[x];
        }
        any = true;
    }
    if (!any) { // nothing yet: a small box in the middle
        for (int x = 0; x < 3; x++) {
            lo[x] = (g->vres[x] / 2 - 8) / 16 * 16;
            if (lo[x] < 0) lo[x] = 0;
            n[x] = 16 < g->vres[x] ? 16 : g->vres[x];
        }
        return;
    }
    for (int x = 0; x < 3; x++) {
        int l = (a[x] - margin) / 16 * 16, hh = b[x] + margin + 1;
        if (a[x] - margin < 0) l = 0;
        hh = (hh + 15) / 16 * 16;
        if (l < 0) l = 0;
        if (hh > g->vres[x]) hh = g->vres[x];
        if (hh - l < 16) {
            if (l + 16 <= g->vres[x]) hh = l + 16;
            else l = hh - 16;
        }
        lo[x] = l;
        n[x] = hh - l;
    }
}

// --- Export ------------------------------------------------------------------------------------------------------------

bool smoke_grid_to_volume(const SmokeGrid* g, mat4 index_to_world, bool with_velocity, VolumeGridSet* out) {
    memset(out, 0, sizeof *out);
    float h = g->h;
    static const char* names[4] = { "density", "temperature", "fuel", "flame" };
    VolumeGrid* grids[4];
    for (int c = 0; c < 4; c++) {
        grids[c] = volume_set_add(out, names[c], VG_FLOAT, h);
        if (!grids[c]) return false;
        grids[c]->grid_class = VG_CLASS_FOG;
        grids[c]->xform = index_to_world;
    }
    VolumeGrid* vg = NULL;
    if (with_velocity) {
        vg = volume_set_add(out, "velocity", VG_VEC3, h);
        if (!vg) return false;
        vg->xform = index_to_world;
    }
    for (int k = 0; k < g->n[2]; k++)
        for (int j = 0; j < g->n[1]; j++)
            for (int i = 0; i < g->n[0]; i++) {
                const float* s = &g->scal[ci(g, i, j, k) * 4];
                if (content(s) <= 1e-6f) continue;
                int p[3] = { i + g->box_lo[0], j + g->box_lo[1], k + g->box_lo[2] };
                for (int c = 0; c < 4; c++)
                    if (s[c] != 0.0f && !volume_grid_set(grids[c], p[0], p[1], p[2], &s[c])) return false;
                if (vg) {
                    float v[3];
                    cell_velocity(g, i, j, k, v);
                    if (!volume_grid_set(vg, p[0], p[1], p[2], v)) return false;
                }
            }
    return true;
}

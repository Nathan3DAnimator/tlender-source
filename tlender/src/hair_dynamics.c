// Hair dynamics: the solver registry, the built-in strand and spring solvers and the frame cache (hair_dynamics.h).
#include "hair_dynamics.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <stdio.h>

#include "i18n.h"
#include "platform.h"

#define MAX_SOLVERS 16

static const HairSolver* g_solvers[MAX_SOLVERS];
static int g_solver_count;

// --- The spring solver ----------------------------------------------------------------------------------------------

typedef struct SpringState {
    uint32_t n;
    vec3* p;    // current
    vec3* prev; // previous (Verlet)
    float* rest_len; // per point: the rest length of the segment before it
} SpringState;

static void spring_destroy(void* s) {
    SpringState* st = s;
    if (!st) return;
    free(st->p);
    free(st->prev);
    free(st->rest_len);
    free(st);
}

static void spring_reset(void* s, const HairSimInput* in) {
    SpringState* st = s;
    const HairGuides* g = in->guides;
    memcpy(st->p, in->target, sizeof *st->p * st->n);
    memcpy(st->prev, in->target, sizeof *st->prev * st->n);
    for (uint32_t c = 0; c < g->count; c++)
        for (uint32_t i = g->start[c]; i < g->start[c + 1]; i++)
            st->rest_len[i] = i == g->start[c] ? 0.0f : v3_len(v3_sub(g->pts[i], g->pts[i - 1]));
}

static void* spring_create(const HairSimInput* in) {
    SpringState* st = calloc(1, sizeof *st);
    if (!st) return NULL;
    st->n = in->guides->pt_count;
    st->p = malloc(sizeof *st->p * (st->n ? st->n : 1));
    st->prev = malloc(sizeof *st->prev * (st->n ? st->n : 1));
    st->rest_len = malloc(sizeof *st->rest_len * (st->n ? st->n : 1));
    if (!st->p || !st->prev || !st->rest_len) {
        spring_destroy(st);
        return NULL;
    }
    spring_reset(st, in);
    return st;
}

static void spring_step(void* s, const HairSimInput* in) {
    SpringState* st = s;
    const HairGuides* g = in->guides;
    const HairDynamics* d = in->settings;
    float dt = in->dt, damp = 1.0f - clampf(d->damping, 0.0f, 1.0f);
    float stiff = clampf(d->stiffness, 0.0f, 1.0f);
    mat4 inv;
    bool inv_ok = mat4_inverse(in->to_world, &inv), forces = in->force && inv_ok;
    for (uint32_t c = 0; c < g->count; c++) {
        uint32_t a = g->start[c], b = g->start[c + 1];
        st->p[a] = st->prev[a] = in->target[a]; // the root rides on the surface
        for (uint32_t i = a + 1; i < b; i++) {
            vec3 v = v3_sub(st->p[i], st->prev[i]);
            vec3 acc = in->gravity;
            if (forces) {
                vec3 wp = mat4_mul_point(in->to_world, st->p[i]);
                vec3 wv = mat4_mul_dir(in->to_world, v3_scale(v, 1.0f / fmaxf(dt, 1e-6f)));
                acc = v3_add(acc, mat4_mul_dir(inv, in->force(in->force_user, wp, wv)));
            }
            vec3 np = v3_add(v3_add(st->p[i], v3_scale(v, damp)), v3_scale(acc, dt * dt));
            st->prev[i] = st->p[i];
            st->p[i] = np;
        }
        // Shape: a pull toward the rest shape on the posed surface (stronger near the root, like a stiff hair base)
        for (uint32_t i = a + 1; i < b; i++) {
            float f = (float)(b - i) / (float)(b - a);
            float k = stiff * (0.35f + 0.65f * f);
            st->p[i] = v3_add(st->p[i], v3_scale(v3_sub(in->target[i], st->p[i]), k));
        }
        // Length constraints, from the root out (the root does not move)
        for (int it = 0; it < (d->iterations > 0 ? d->iterations : 1); it++)
            for (uint32_t i = a + 1; i < b; i++) {
                vec3 e = v3_sub(st->p[i], st->p[i - 1]);
                float l = v3_len(e), r = st->rest_len[i];
                if (l < 1e-9f) continue;
                vec3 corr = v3_scale(e, (l - r) / l);
                if (i - 1 == a) {
                    st->p[i] = v3_sub(st->p[i], corr);
                } else {
                    st->p[i] = v3_sub(st->p[i], v3_scale(corr, 0.5f));
                    st->p[i - 1] = v3_add(st->p[i - 1], v3_scale(corr, 0.5f));
                }
            }
        // Colliders: each point's step since the last one, against them in world space (after the constraints, so a
        // point that ends in a collider is put back on its surface)
        if (in->collide && inv_ok)
            for (uint32_t i = a + 1; i < b; i++) {
                vec3 from = mat4_mul_point(in->to_world, st->prev[i]), to = mat4_mul_point(in->to_world, st->p[i]);
                if (!in->collide(in->collide_user, from, &to, in->radius)) continue;
                st->p[i] = mat4_mul_point(inv, to);
                st->prev[i] = st->p[i]; // the hit takes the speed (no bounce: hair rests on what it hits)
            }
    }
}

static const vec3* spring_points(const void* s) { return ((const SpringState*)s)->p; }

static size_t spring_state_size(const void* s) { return sizeof(vec3) * 2u * ((const SpringState*)s)->n; }

static void spring_save(const void* s, void* dst) {
    const SpringState* st = s;
    memcpy(dst, st->p, sizeof(vec3) * st->n);
    memcpy((vec3*)dst + st->n, st->prev, sizeof(vec3) * st->n);
}

static void spring_load(void* s, const void* src) {
    SpringState* st = s;
    memcpy(st->p, src, sizeof(vec3) * st->n);
    memcpy(st->prev, (const vec3*)src + st->n, sizeof(vec3) * st->n);
}

static const HairSolver g_spring = { "spring",       N_("Mola (simples)"), spring_create, spring_reset,
                                     spring_step,    spring_points,        spring_destroy, spring_state_size,
                                     spring_save,    spring_load,          false };

// --- The strand solver (world space) --------------------------------------------------------------------------------

static vec3 lerp3(vec3 a, vec3 b, float t) { return v3_add(a, v3_scale(v3_sub(b, a), t)); }

// The rest lengths are the targets' (world space: the object's scale included).
static void strand_reset(void* s, const HairSimInput* in) {
    SpringState* st = s;
    const HairGuides* g = in->guides;
    memcpy(st->p, in->target, sizeof *st->p * st->n);
    memcpy(st->prev, in->target, sizeof *st->prev * st->n);
    for (uint32_t c = 0; c < g->count; c++)
        for (uint32_t i = g->start[c]; i < g->start[c + 1]; i++)
            st->rest_len[i] = i == g->start[c] ? 0.0f : v3_len(v3_sub(in->target[i], in->target[i - 1]));
}

static void* strand_create(const HairSimInput* in) {
    SpringState* st = spring_create(in);
    if (st) strand_reset(st, in);
    return st;
}

// v turned by the rotation that takes the unit vector a to the unit vector b (Rodrigues with k = a x b).
static vec3 rotate_between(vec3 a, vec3 b, vec3 v) {
    float c = v3_dot(a, b);
    if (c < -0.9999f) { // half a turn about an axis perpendicular to a
        vec3 k = fabsf(a.x) < 0.9f ? v3_cross(a, v3(1, 0, 0)) : v3_cross(a, v3(0, 1, 0));
        k = v3_norm(k);
        return v3_sub(v3_scale(k, 2.0f * v3_dot(k, v)), v);
    }
    vec3 k = v3_cross(a, b);
    return v3_add(v3_add(v3_scale(v, c), v3_cross(k, v)), v3_scale(k, v3_dot(k, v) / (1.0f + c)));
}

static void strand_step(void* s, const HairSimInput* in) {
    SpringState* st = s;
    const HairGuides* g = in->guides;
    const HairDynamics* d = in->settings;
    float dt = in->dt, damp = 1.0f - clampf(d->damping, 0.0f, 1.0f);
    float stiff = clampf(d->stiffness, 0.0f, 1.0f), bend = clampf(d->bend, 0.0f, 1.0f);
    float stretch = fmaxf(d->stretch, 0.0f);
    int iters = d->iterations > 0 ? d->iterations : 1;
    // Inertia: the part of the object's own motion the points follow (0 with full inertia)
    if (in->motion_on && in->follow > 0.0f)
        for (uint32_t i = 0; i < st->n; i++) {
            st->p[i] = lerp3(st->p[i], mat4_mul_point(in->motion, st->p[i]), in->follow);
            st->prev[i] = lerp3(st->prev[i], mat4_mul_point(in->motion, st->prev[i]), in->follow);
        }
    for (uint32_t c = 0; c < g->count; c++) {
        uint32_t a = g->start[c], b = g->start[c + 1];
        if (b <= a) continue;
        // The root rides on the surface: its move this substep is a velocity the strand inherits through the constraints
        st->prev[a] = st->p[a];
        st->p[a] = in->target[a];
        for (uint32_t i = a + 1; i < b; i++) {
            vec3 v = v3_scale(v3_sub(st->p[i], st->prev[i]), damp);
            vec3 acc = in->gravity;
            if (in->force) acc = v3_add(acc, in->force(in->force_user, st->p[i], v3_scale(v, 1.0f / fmaxf(dt, 1e-6f))));
            st->prev[i] = st->p[i];
            st->p[i] = v3_add(v3_add(st->p[i], v), v3_scale(acc, dt * dt));
        }
        // A weak pull to the rest shape on the posed surface (stronger near the root)
        if (stiff > 0.0f)
            for (uint32_t i = a + 1; i < b; i++) {
                float f = (float)(b - i) / (float)(b - a);
                st->p[i] = lerp3(st->p[i], in->target[i], stiff * (0.35f + 0.65f * f));
            }
        for (int it = 0; it < iters; it++) {
            // Bending: each point toward where its rest segment puts it, turned like the segment before it (the first
            // segment keeps the root's orientation on the surface)
            if (bend > 0.0f)
                for (uint32_t i = a + 1; i < b; i++) {
                    vec3 rest = v3_sub(in->target[i], in->target[i - 1]);
                    if (i >= a + 2) {
                        vec3 t0 = v3_sub(in->target[i - 1], in->target[i - 2]), c0 = v3_sub(st->p[i - 1], st->p[i - 2]);
                        float lt = v3_len(t0), lc = v3_len(c0);
                        if (lt > 1e-9f && lc > 1e-9f) rest = rotate_between(v3_scale(t0, 1.0f / lt), v3_scale(c0, 1.0f / lc), rest);
                    }
                    vec3 want = v3_add(st->p[i - 1], rest);
                    vec3 corr = v3_scale(v3_sub(want, st->p[i]), bend);
                    if (i - 1 == a) {
                        st->p[i] = v3_add(st->p[i], corr);
                    } else { // shared with the point before (it moves the other way: the pair turns about its middle)
                        st->p[i] = v3_add(st->p[i], v3_scale(corr, 0.5f));
                        st->p[i - 1] = v3_sub(st->p[i - 1], v3_scale(corr, 0.5f));
                    }
                }
            // Lengths
            for (uint32_t i = a + 1; i < b; i++) {
                vec3 e = v3_sub(st->p[i], st->p[i - 1]);
                float l = v3_len(e), r = st->rest_len[i];
                if (l < 1e-9f) continue;
                vec3 corr = v3_scale(e, (l - r) / l);
                if (i - 1 == a) {
                    st->p[i] = v3_sub(st->p[i], corr);
                } else {
                    st->p[i] = v3_sub(st->p[i], v3_scale(corr, 0.5f));
                    st->p[i - 1] = v3_add(st->p[i - 1], v3_scale(corr, 0.5f));
                }
            }
        }
        // Stretch limit from the root out (follow the leader); the move mostly leaves the velocity alone, so the limit
        // does not throw the strand (Mueller et al. 2012's damping of the correction)
        for (uint32_t i = a + 1; i < b; i++) {
            vec3 e = v3_sub(st->p[i], st->p[i - 1]);
            float l = v3_len(e), lim = st->rest_len[i] * (1.0f + stretch);
            if (l <= lim || l < 1e-9f) continue;
            vec3 np = v3_add(st->p[i - 1], v3_scale(e, lim / l));
            vec3 dlt = v3_sub(np, st->p[i]);
            st->p[i] = np;
            st->prev[i] = v3_add(st->prev[i], v3_scale(dlt, 0.9f));
        }
        // The own surface: pushed out, the velocity into it taken away (the hair slides on the skin)
        if (in->surface)
            for (uint32_t i = a + 1; i < b; i++) {
                vec3 q = st->p[i];
                if (!in->surface(in->surface_user, &q, in->margin)) continue;
                vec3 dlt = v3_sub(q, st->p[i]);
                float dl = v3_len(dlt);
                st->p[i] = q;
                st->prev[i] = v3_add(st->prev[i], dlt);
                if (dl > 1e-9f) {
                    vec3 n = v3_scale(dlt, 1.0f / dl), v = v3_sub(st->p[i], st->prev[i]);
                    float vn = v3_dot(v, n);
                    if (vn < 0.0f) st->prev[i] = v3_add(st->prev[i], v3_scale(n, vn));
                }
            }
        // Colliders (physics.h), as the spring solver
        if (in->collide)
            for (uint32_t i = a + 1; i < b; i++) {
                vec3 to = st->p[i];
                if (!in->collide(in->collide_user, st->prev[i], &to, in->radius)) continue;
                st->p[i] = to;
                st->prev[i] = to;
            }
    }
}

static const HairSolver g_strand = { "strand",    N_("Fios (inércia)"), strand_create, strand_reset,
                                     strand_step, spring_points,        spring_destroy, spring_state_size,
                                     spring_save, spring_load,          true };

// --- Registry -------------------------------------------------------------------------------------------------------

extern const HairSolver g_hair_realistic; // hair_physics.c

static void ensure_builtin(void) {
    if (g_solver_count == 0) {
        g_solvers[g_solver_count++] = &g_hair_realistic;
        g_solvers[g_solver_count++] = &g_strand;
        g_solvers[g_solver_count++] = &g_spring;
    }
}

bool hair_solver_register(const HairSolver* s) {
    ensure_builtin();
    if (!s || !s->name || hair_solver_find(s->name) || g_solver_count >= MAX_SOLVERS) return false;
    g_solvers[g_solver_count++] = s;
    return true;
}

const HairSolver* hair_solver_find(const char* name) {
    ensure_builtin();
    for (int i = 0; i < g_solver_count; i++)
        if (name && strcmp(g_solvers[i]->name, name) == 0) return g_solvers[i];
    return NULL;
}

int hair_solver_count(void) {
    ensure_builtin();
    return g_solver_count;
}

const HairSolver* hair_solver_at(int i) {
    ensure_builtin();
    return i >= 0 && i < g_solver_count ? g_solvers[i] : NULL;
}

// --- The simulation -------------------------------------------------------------------------------------------------

void hair_sim_cache_clear(HairSim* sim) {
    if (!sim) return;
    for (int i = 0; i < sim->cache_count; i++) free(sim->cache[i].data);
    sim->cache_count = 0;
    sim->cache_bytes = 0;
}

void hair_sim_free(HairSim* sim) {
    if (!sim) return;
    if (sim->solver && sim->state) sim->solver->destroy(sim->state);
    hair_sim_cache_clear(sim);
    free(sim->cache);
    free(sim->prev_target);
    free(sim->out);
    free(sim->sub_target);
    free(sim->prev_rootq);
    free(sim->rootq);
    free(sim);
}

bool hair_sim_active(const HairSim* sim) { return sim && sim->state; }

int hair_sim_cached_frames(const HairSim* sim) { return sim ? sim->cache_count : 0; }

const vec3* hair_sim_points(const HairSim* sim) {
    if (!sim || !sim->state) return NULL;
    return sim->solver->world_space ? sim->out : sim->solver->points(sim->state);
}

static uint64_t fnv(uint64_t k, const void* data, size_t n) {
    const unsigned char* b = data;
    for (size_t i = 0; i < n; i++) k = (k ^ b[i]) * 1099511628211ull;
    return k;
}

// The same idea a word at a time (large arrays: the targets, the guides' points).
static uint64_t fnv_words(uint64_t k, const void* data, size_t n) {
    const unsigned char* b = data;
    size_t w = n / 8;
    for (size_t i = 0; i < w; i++) {
        uint64_t x;
        memcpy(&x, b + 8 * i, 8);
        k = (k ^ x) * 1099511628211ull;
        k ^= k >> 29;
    }
    return fnv(k, b + 8 * w, n - 8 * w);
}

static uint64_t layout_key(const HairGuides* g) {
    uint64_t k = 1469598103934665603ull;
    for (uint32_t c = 0; c <= g->count; c++) k = (k ^ (g->start ? g->start[c] : 0)) * 1099511628211ull;
    return k;
}

static uint64_t settings_key(const HairDynamics* d, const HairGuides* g, int frame_start, float fps) {
    uint64_t k = 1469598103934665603ull;
    k = fnv(k, &d->stiffness, sizeof d->stiffness);
    k = fnv(k, &d->damping, sizeof d->damping);
    k = fnv(k, &d->gravity, sizeof d->gravity);
    k = fnv(k, &d->iterations, sizeof d->iterations);
    k = fnv(k, &d->substeps, sizeof d->substeps);
    k = fnv(k, &d->bend, sizeof d->bend);
    k = fnv(k, &d->inertia, sizeof d->inertia);
    k = fnv(k, &d->stretch, sizeof d->stretch);
    k = fnv(k, &d->collide_surface, sizeof d->collide_surface);
    k = fnv(k, &d->collide_distance, sizeof d->collide_distance);
    k = fnv(k, &d->tip_stiffness, sizeof d->tip_stiffness);
    k = fnv(k, &d->friction, sizeof d->friction);
    k = fnv(k, &d->volume, sizeof d->volume);
    k = fnv(k, &d->surface_friction, sizeof d->surface_friction);
    k = fnv(k, &d->air, sizeof d->air);
    k = fnv(k, d->solver, strlen(d->solver));
    k = fnv(k, &frame_start, sizeof frame_start);
    k = fnv(k, &fps, sizeof fps);
    if (g->pts) k = fnv_words(k, g->pts, sizeof *g->pts * g->pt_count);
    return k;
}

static bool solver_caches(const HairSim* sim) { return sim->solver->state_size && sim->solver->save && sim->solver->load; }

static HairSimFrame* cache_find(HairSim* sim, int frame) {
    int lo = 0, hi = sim->cache_count - 1;
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        if (sim->cache[m].frame == frame) return &sim->cache[m];
        if (sim->cache[m].frame < frame) lo = m + 1;
        else hi = m - 1;
    }
    return NULL;
}

// The latest cached frame before `frame`, NULL.
static HairSimFrame* cache_before(HairSim* sim, int frame) {
    HairSimFrame* best = NULL;
    for (int i = 0; i < sim->cache_count && sim->cache[i].frame < frame; i++) best = &sim->cache[i];
    return best;
}

// Drops the cached frames from `frame` on.
static void cache_drop_from(HairSim* sim, int frame) {
    int keep = 0;
    while (keep < sim->cache_count && sim->cache[keep].frame < frame) keep++;
    for (int i = keep; i < sim->cache_count; i++) {
        sim->cache_bytes -= sim->cache[i].size;
        free(sim->cache[i].data);
    }
    sim->cache_count = keep;
}

// --- The disk bake: one file per frame, the cache entry as it is (hair_NNNNNN.tlhs) ---
typedef struct DiskHeader {
    char magic[4];   // TLHS
    uint32_t version, points, curves;
    int32_t frame, pad;
    uint64_t hash, size;
} DiskHeader;

static void disk_name(const HairSim* sim, int frame, char* out, size_t cap) {
    snprintf(out, cap, "%s/hair_%06d.tlhs", sim->dir, frame);
}

static bool disk_write(const HairSim* sim, const HairSimFrame* e) {
    char path[400];
    disk_name(sim, e->frame, path, sizeof path);
    FILE* f = tl_fopen(path, "wb");
    if (!f) return false;
    DiskHeader h = { { 'T', 'L', 'H', 'S' }, 1, sim->points, sim->curves, e->frame, 0, e->hash, e->size };
    bool ok = fwrite(&h, sizeof h, 1, f) == 1 && fwrite(e->data, 1, e->size, f) == e->size;
    return fclose(f) == 0 && ok;
}

static HairSimFrame* cache_slot(HairSim* sim, int frame); // below

// A baked frame from its file into the cache (NULL: none, or of another layout).
static HairSimFrame* disk_load(HairSim* sim, int frame) {
    if (!sim->dir[0]) return NULL;
    char path[400];
    disk_name(sim, frame, path, sizeof path);
    FILE* f = tl_fopen(path, "rb");
    if (!f) return NULL;
    DiskHeader h;
    HairSimFrame* e = NULL;
    if (fread(&h, sizeof h, 1, f) == 1 && memcmp(h.magic, "TLHS", 4) == 0 && h.version == 1 && h.points == sim->points &&
        h.curves == sim->curves && h.frame == frame && h.size > 0 && h.size < ((uint64_t)1 << 32)) {
        void* d = malloc((size_t)h.size);
        if (d && fread(d, 1, (size_t)h.size, f) == h.size && (e = cache_slot(sim, frame)) != NULL) {
            sim->cache_bytes += (size_t)h.size - e->size;
            free(e->data);
            e->data = d, e->size = (size_t)h.size, e->hash = h.hash;
            d = NULL;
        }
        free(d);
    }
    fclose(f);
    return e;
}

typedef struct DelCtx {
    const char* dir;
    int count;
} DelCtx;

static void del_one(void* user, const char* name) {
    DelCtx* c = user;
    size_t l = strlen(name);
    if (strncmp(name, "hair_", 5) != 0 || l < 10 || strcmp(name + l - 5, ".tlhs") != 0) return;
    char path[600];
    snprintf(path, sizeof path, "%s/%s", c->dir, name);
    tl_remove_file(path);
    c->count++;
}

int hair_sim_disk_delete(const char* dir) {
    DelCtx c = { dir, 0 };
    if (dir && dir[0]) tl_list_dir(dir, del_one, &c);
    return c.count;
}

// The cache entry of `frame`, made (empty) when missing; NULL without memory.
static HairSimFrame* cache_slot(HairSim* sim, int frame) {
    HairSimFrame* e = cache_find(sim, frame);
    if (e) return e;
    if (sim->cache_count == sim->cache_cap) {
        int cap = sim->cache_cap ? sim->cache_cap * 2 : 64;
        HairSimFrame* n = realloc(sim->cache, sizeof *n * (size_t)cap);
        if (!n) return NULL;
        sim->cache = n, sim->cache_cap = cap;
    }
    int at = sim->cache_count;
    while (at > 0 && sim->cache[at - 1].frame > frame) at--;
    memmove(sim->cache + at + 1, sim->cache + at, sizeof *sim->cache * (size_t)(sim->cache_count - at));
    e = &sim->cache[at];
    memset(e, 0, sizeof *e);
    e->frame = frame;
    sim->cache_count++;
    return e;
}

static void cache_store(HairSim* sim, int frame, int frame_start, uint64_t hash) {
    if (!solver_caches(sim)) return;
    size_t ss = sim->solver->state_size(sim->state), size = ss;
    bool world = sim->solver->world_space;
    size_t qb = sim->prev_rootq ? sizeof(float) * 4 * sim->curves : 0; // whole-frame solvers: the root frames
    if (world) size += sizeof(vec3) * sim->points + sizeof(mat4) + qb;
    HairSimFrame* e = cache_find(sim, frame);
    if (!e && !sim->baking && sim->cache_bytes + size > (size_t)HAIR_SIM_CACHE_MB * 1024u * 1024u && (frame - frame_start) % 8 != 0) return;
    if (!e && !(e = cache_slot(sim, frame))) return;
    if (e->size != size) {
        void* d = realloc(e->data, size);
        if (!d) return;
        sim->cache_bytes += size - e->size;
        e->data = d, e->size = size;
    }
    e->hash = hash;
    sim->solver->save(sim->state, e->data);
    if (world) {
        memcpy((char*)e->data + ss, sim->prev_target, sizeof(vec3) * sim->points);
        memcpy((char*)e->data + ss + sizeof(vec3) * sim->points, &sim->prev_world, sizeof(mat4));
        if (qb) memcpy((char*)e->data + ss + sizeof(vec3) * sim->points + sizeof(mat4), sim->prev_rootq, qb);
    }
    if (sim->baking && sim->dir[0]) disk_write(sim, e);
}

// The state, targets and matrix of a cached frame back in the simulation.
static void cache_restore(HairSim* sim, const HairSimFrame* e) {
    sim->solver->load(sim->state, e->data);
    if (sim->solver->world_space) {
        size_t ss = sim->solver->state_size(sim->state);
        memcpy(sim->prev_target, (const char*)e->data + ss, sizeof(vec3) * sim->points);
        memcpy(&sim->prev_world, (const char*)e->data + ss + sizeof(vec3) * sim->points, sizeof(mat4));
        if (sim->prev_rootq && e->size >= ss + sizeof(vec3) * sim->points + sizeof(mat4) + sizeof(float) * 4 * sim->curves)
            memcpy(sim->prev_rootq, (const char*)e->data + ss + sizeof(vec3) * sim->points + sizeof(mat4), sizeof(float) * 4 * sim->curves);
    }
    sim->frame = e->frame;
    sim->from_start = true;
}

// The simulated points back in the surface's space (world-space solvers).
static void sim_output(HairSim* sim, mat4 to_world) {
    if (!sim->solver->world_space) return;
    const vec3* p = sim->solver->points(sim->state);
    mat4 inv;
    if (!mat4_inverse(to_world, &inv)) inv = mat4_identity();
    for (uint32_t i = 0; i < sim->points; i++) sim->out[i] = mat4_mul_point(inv, p[i]);
}

int hair_sim_resume(HairSim* sim, int frame, int frame_start) {
    if (frame <= frame_start) return frame;
    if (!sim || !sim->state) return frame_start;
    if (sim->from_start && (sim->frame == frame || sim->frame == frame - 1)) return frame;
    if (!solver_caches(sim)) return frame; // no cache: it continues from where it is (as before v41)
    if (cache_find(sim, frame)) return frame;
    HairSimFrame* e = cache_before(sim, frame);
    if (sim->from_start && sim->frame < frame && (!e || sim->frame > e->frame)) return sim->frame + 1;
    if (!e) return frame_start;
    cache_restore(sim, e);
    return e->frame + 1;
}

bool hair_sim_update(HairSim** simp, const HairDynamics* settings, const HairGuides* guides, const vec3* target, int frame,
                     int frame_start, float fps, mat4 to_world, const HairSimEnv* env) {
    const HairSolver* solver = hair_solver_find(settings->solver);
    if (!solver) solver = hair_solver_at(0);
    HairSim* sim = *simp;
    uint64_t lk = layout_key(guides), sk = settings_key(settings, guides, frame_start, fps);
    uint32_t n = guides->pt_count;
    bool world = solver->world_space;
    HairSimInput in;
    memset(&in, 0, sizeof in);
    in.guides = guides;
    in.target = target;
    in.settings = settings;
    in.to_world = world ? mat4_identity() : to_world;
    if (env) {
        in.force = env->force;
        in.force_user = env->force_user;
        in.collide = env->collide;
        in.collide_user = env->collide_user;
        if (world && settings->collide_surface) in.surface = env->surface, in.surface_user = env->surface_user;
    }
    in.radius = env && env->radius > 0.0f ? env->radius : 0.001f;
    in.margin = fmaxf(settings->collide_distance, in.radius);
    mat4 inv;
    vec3 g = v3_scale(env ? env->gravity : v3(0.0f, 0.0f, -9.81f), settings->gravity);
    in.gravity = world ? g : (mat4_inverse(to_world, &inv) ? mat4_mul_dir(inv, g) : g);
    int sub = settings->substeps > 0 ? settings->substeps : 1;
    in.dt = 1.0f / (fps > 0.0f ? fps : 24.0f) / (float)sub;
    // Whole-frame solvers (the GPU's): the frame's root frames (identity without the scene's), the surface and the
    // physics world
    bool whole = world && solver->frame;
    uint32_t nc = guides->count;
    float* rq = NULL;
    if (whole) {
        rq = malloc(sizeof(float) * 4 * (nc ? nc : 1));
        if (!rq) return false;
        for (uint32_t c = 0; c < nc; c++) {
            if (env && env->root_q) memcpy(rq + 4 * c, env->root_q + 4 * c, sizeof(float) * 4);
            else rq[4 * c] = rq[4 * c + 1] = rq[4 * c + 2] = 0.0f, rq[4 * c + 3] = 1.0f;
        }
        in.root_q = rq;
        in.substeps = sub;
        in.step = env ? env->step : frame;
        if (env) {
            in.surf = env->surf;
            in.phys = env->phys;
            in.phys_count = env->phys_count;
            in.phys_key = env->key;
        }
    }
    // World-space solvers get the targets in world space
    vec3* wt = NULL;
    if (world) {
        wt = malloc(sizeof *wt * (n ? n : 1));
        if (!wt) {
            free(rq);
            return false;
        }
        for (uint32_t i = 0; i < n; i++) wt[i] = mat4_mul_point(to_world, target[i]);
        in.target = wt;
    }
    uint64_t fh = fnv_words(1469598103934665603ull, in.target, sizeof *in.target * n);
    if (rq) fh = fnv_words(fh, rq, sizeof(float) * 4 * nc);
    fh = fnv(fh, &in.gravity, sizeof in.gravity);
    fh = fnv(fh, &to_world, sizeof to_world);
    if (env) fh = fnv(fh, &env->key, sizeof env->key);
    bool changed = true;
    bool fresh = false;
    if (!sim || sim->solver != solver || sim->layout != lk || sim->points != n || !sim->state) {
        hair_sim_free(sim);
        sim = *simp = calloc(1, sizeof *sim);
        if (!sim) goto done;
        sim->solver = solver;
        sim->layout = lk;
        sim->points = n;
        if (world) {
            sim->prev_target = malloc(sizeof *sim->prev_target * (n ? n : 1));
            sim->out = malloc(sizeof *sim->out * (n ? n : 1));
            sim->sub_target = malloc(sizeof *sim->sub_target * (n ? n : 1));
            if (!sim->prev_target || !sim->out || !sim->sub_target) goto done;
        }
        if (whole) {
            sim->curves = nc;
            sim->prev_rootq = malloc(sizeof(float) * 4 * (nc ? nc : 1));
            if (!sim->prev_rootq) goto done;
        }
        sim->state = solver->create(&in);
        if (!sim->state) goto done;
        sim->settings = sk;
        fresh = true; // reset below, unless a baked frame is shown
    }
    sim->baking = env && env->baking;
    snprintf(sim->dir, sizeof sim->dir, "%s", env && env->bake_dir ? env->bake_dir : "");
    // Baked: the frames come from the bake (memory, else its files); nothing is simulated or cleared
    if (settings->baked && !sim->baking) {
        sim->settings = sk;
        if (frame == sim->frame && !fresh) {
            changed = false;
            goto done;
        }
        HairSimFrame* e = cache_find(sim, frame);
        if (!e) e = disk_load(sim, frame);
        if (e) {
            cache_restore(sim, e);
            sim_output(sim, to_world);
            goto done;
        }
        if (!fresh && frame > frame_start) { // past the baked range: the last baked frame stays
            changed = false;
            goto done;
        }
    }
    if (fresh) goto reset;
    if (sim->settings != sk) { // other settings or rest shapes: the cache is of another simulation
        hair_sim_cache_clear(sim);
        sim->settings = sk;
        goto reset;
    }
    if (frame <= frame_start) {
        HairSimFrame* e = cache_find(sim, frame);
        if (e && e->hash == fh) { // the first frame with the same inputs: the cache stays
            changed = frame != sim->frame || !sim->from_start;
            if (changed) {
                cache_restore(sim, e);
                sim_output(sim, to_world);
            }
            goto done;
        }
        goto reset;
    }
    if (frame == sim->frame) {
        changed = false;
        goto done;
    }
    {
        HairSimFrame* e = cache_find(sim, frame);
        if (e && e->hash == fh) { // cached with these inputs
            cache_restore(sim, e);
            if (world) memcpy(sim->prev_target, wt, sizeof *wt * n), sim->prev_world = to_world;
            if (whole) memcpy(sim->prev_rootq, rq, sizeof(float) * 4 * nc);
            sim_output(sim, to_world);
            goto done;
        }
        if (e) cache_drop_from(sim, frame); // made with other inputs: it and what came after are stale
        if (frame != sim->frame + 1) {      // not the next frame: from the latest cached frame before (or the targets)
            HairSimFrame* b = solver_caches(sim) ? cache_before(sim, frame) : NULL;
            if (b) cache_restore(sim, b);
            else if (solver_caches(sim) || frame < sim->frame) goto reset;
            sim->from_start = sim->from_start && b && b->frame == frame - 1;
        }
    }
    // One frame: the substeps, the roots (targets) moving from the last frame's place to this one's. The part of the
    // object's rigid motion the strands follow (1 - inertia) moves them and those starting places at once.
    bool moved = false;
    mat4 motion = mat4_identity();
    float follow = 1.0f - clampf(settings->inertia, 0.0f, 1.0f);
    if (world && follow > 0.0f && mat4_inverse(sim->prev_world, &inv)) {
        motion = mat4_mul(to_world, inv);
        moved = true;
        for (uint32_t i = 0; i < n; i++)
            sim->prev_target[i] = lerp3(sim->prev_target[i], mat4_mul_point(motion, sim->prev_target[i]), follow);
    }
    if (whole) { // the solver runs the substeps (and interpolates the roots and their frames) itself
        in.target = wt;
        in.prev_target = sim->prev_target;
        in.prev_root_q = sim->prev_rootq;
        in.motion_on = moved;
        in.follow = follow;
        in.motion = motion;
        solver->frame(sim->state, &in);
        sub = 0;
    }
    for (int k = 0; k < sub; k++) {
        if (world) {
            float t = (float)(k + 1) / (float)sub;
            for (uint32_t i = 0; i < n; i++) sim->sub_target[i] = lerp3(sim->prev_target[i], wt[i], t);
            in.target = sim->sub_target;
            in.motion_on = k == 0 && moved;
            in.follow = follow;
            in.motion = motion;
        }
        solver->step(sim->state, &in);
    }
    sim->frame = frame;
    if (world) memcpy(sim->prev_target, wt, sizeof *wt * n), sim->prev_world = to_world;
    if (whole) memcpy(sim->prev_rootq, rq, sizeof(float) * 4 * nc);
    sim_output(sim, to_world);
    if (sim->from_start) cache_store(sim, frame, frame_start, fh);
    goto done;
reset:
    in.target = world ? wt : target;
    solver->reset(sim->state, &in);
    sim->frame = frame;
    sim->from_start = frame <= frame_start;
    if (world) memcpy(sim->prev_target, wt, sizeof *wt * n), sim->prev_world = to_world;
    if (whole) memcpy(sim->prev_rootq, rq, sizeof(float) * 4 * nc);
    sim_output(sim, to_world);
    if (sim->from_start) {
        cache_drop_from(sim, frame);
        cache_store(sim, frame, frame_start, fh);
    }
done:
    free(wt);
    free(rq);
    return sim && sim->state && changed;
}


bool hair_sim_has_frame(HairSim* sim, int frame) { return sim && cache_find(sim, frame) != NULL; }
size_t hair_sim_cache_bytes(const HairSim* sim) { return sim ? sim->cache_bytes : 0; }
const char* hair_sim_device(const HairSim* sim, double* ms) {
    if (ms) *ms = 0.0;
    if (!sim || !sim->state || !sim->solver->device) return NULL;
    return sim->solver->device(sim->state, ms);
}

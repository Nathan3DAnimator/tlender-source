// Collisions between particles on the CPU (kernel/particle_contact.h has the method): the collision data of the system
// buffer (the header's PKS_COL_*, the object shapes as sets of spheres), and one substep's contacts: the hashed grid
// sorted by cell, the Jacobi iterations, the push out of the mesh colliders, the velocity pass, and the particles of
// other systems as obstacles (one-way: the earlier systems in the list, at the frame being simulated).
#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kernel/particle_kernel.h"
#include "particles.h"
#include "platform.h"
#include "scene.h"
#include "shape_spheres.h"

// --- The kernel's accessors (particle_contact.h) over PKGlobals ----------------------------------------------------
// (k: a slot of the sorted grid, the particle items[k]; the CPU reads the arrays by particle)
static inline vec3 pkc_x(const PKGlobals* pk, int k) {
    size_t j = pk->items[k];
    return v3(pk->snap[j * 4], pk->snap[j * 4 + 1], pk->snap[j * 4 + 2]);
}
static inline float pkc_size(const PKGlobals* pk, int k) { return pk->snap[(size_t)pk->items[k] * 4 + 3]; }
static inline PQuat pkc_q(const PKGlobals* pk, int k) {
    if (!pk->qsnap) return pq(1.0f, v3_zero());
    const float* q = pk->qsnap + (size_t)pk->items[k] * 4;
    return pq(q[0], v3(q[1], q[2], q[3]));
}
static inline vec3 pkc_vpre(const PKGlobals* pk, int k) {
    size_t j = pk->items[k];
    return v3(pk->vpre[j * 4], pk->vpre[j * 4 + 1], pk->vpre[j * 4 + 2]);
}
static inline vec3 pkc_v(const PKGlobals* pk, int k) {
    size_t j = pk->items[k];
    return v3(pk->vsnap[j * 4], pk->vsnap[j * 4 + 1], pk->vsnap[j * 4 + 2]);
}
static inline int pkc_start(const PKGlobals* pk, int h) { return (int)pk->start[h]; }
static inline int pkc_item(const PKGlobals* pk, int k) { return (int)pk->items[k]; }
static inline int pkc_cell(const PKGlobals* pk, int k, int axis) { return pk->cells[(size_t)pk->items[k] * 3 + axis]; }
#include "kernel/particle_contact.h"

static uint64_t fnv(uint64_t h, const void* p, size_t n) {
    const uint8_t* b = p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

static void put_int(float* f, int i, int v) { memcpy(&f[i], &v, sizeof v); }

// --- The shapes ------------------------------------------------------------------------------------------------------

// The objects whose shapes the particles take: the chosen object, else what they instance (one per pick object; the
// whole collection as one shape). *whole: one shape from all of them.
static int shape_objects(const Scene* s, const ParticleSettings* ps, int* objs, bool* whole) {
    *whole = false;
    if (ps->pcol_object >= 0 && ps->pcol_object < s->object_count && object_has_mesh(&s->objects[ps->pcol_object])) {
        objs[0] = ps->pcol_object;
        return 1;
    }
    int n = particles_instance_objects(s, ps, objs, NULL, TL_PART_MAX_PICK);
    *whole = ps->render_type == PART_RENDER_COLLECTION && ps->use_whole_collection && n > 1;
    return n;
}

static bool uses_shapes(const Scene* s, const ParticleSettings* ps) {
    if (!ps->use_self_collision || ps->pcol_shape != PCOL_SHAPE_OBJECT) return false;
    int objs[TL_PART_MAX_PICK];
    bool whole;
    return shape_objects(s, ps, objs, &whole) > 0;
}

static int shape_count(const Scene* s, const ParticleSettings* ps) {
    int objs[TL_PART_MAX_PICK];
    bool whole;
    int n = shape_objects(s, ps, objs, &whole);
    return whole ? 1 : n;
}

int particles_collide_extra_floats(Scene* s, int system) {
    const ParticleSettings* ps = &s->particles.settings[s->particles.systems[system].settings];
    if (!uses_shapes(s, ps)) return 0;
    int k = ps->pcol_spheres > 0 ? (ps->pcol_spheres < SHAPE_MAX_SPHERES ? ps->pcol_spheres : SHAPE_MAX_SPHERES) : 1;
    return shape_count(s, ps) * (PKCS_SIZE + 4 * k);
}

// The world triangles of an object's mesh through a matrix
static int object_tris(const Scene* s, int object, mat4 m, vec3** tris, int* cap, int n) {
    const Mesh* me = object_eval_mesh(s, &s->objects[object]);
    if (!me || !me->rindices) return n;
    int need = n + (int)me->tri_count;
    if (need > *cap) {
        int c = *cap ? *cap : 1024;
        while (c < need) c *= 2;
        vec3* nt = realloc(*tris, sizeof *nt * 3 * (size_t)c);
        if (!nt) return n;
        *tris = nt;
        *cap = c;
    }
    for (uint32_t t = 0; t < me->tri_count; t++)
        for (int k = 0; k < 3; k++) {
            const float* p = me->rverts[me->rindices[t * 3 + k]].pos;
            (*tris)[((size_t)n + t) * 3 + k] = mat4_mul_point(m, v3(p[0], p[1], p[2]));
        }
    return need;
}

// The key of the shapes: the objects, their meshes, their parts, the sphere count
static uint64_t shapes_key(const Scene* s, const ParticleSettings* ps) {
    uint64_t h = 1469598103934665603ull;
    int objs[TL_PART_MAX_PICK];
    bool whole;
    int n = shape_objects(s, ps, objs, &whole);
    h = fnv(h, &n, sizeof n);
    h = fnv(h, &whole, sizeof whole);
    h = fnv(h, &ps->pcol_spheres, sizeof ps->pcol_spheres);
    h = fnv(h, &ps->instance_scale, sizeof ps->instance_scale);
    for (int k = 0; k < n; k++) {
        const Mesh* me = object_eval_mesh(s, &s->objects[objs[k]]);
        h = fnv(h, &me, sizeof me);
        if (me) h = fnv(h, &me->revision, sizeof me->revision);
        mat4 part = particles_object_part(s, ps, objs[k]);
        h = fnv(h, part.m, sizeof part.m);
    }
    return h;
}

// The shapes into rt->shapes: per shape the entry (first sphere, count, bound, volume radius) then the spheres, offsets
// relative to the start of the block.
static bool build_shapes(Scene* s, const ParticleSettings* ps, ParticleRuntime* rt) {
    uint64_t key = shapes_key(s, ps);
    if (rt->shapes && rt->shape_key == key) return true;
    int objs[TL_PART_MAX_PICK];
    bool whole;
    int n = shape_objects(s, ps, objs, &whole);
    int ns = whole ? 1 : n;
    int k = ps->pcol_spheres > 0 ? (ps->pcol_spheres < SHAPE_MAX_SPHERES ? ps->pcol_spheres : SHAPE_MAX_SPHERES) : 1;
    int floats = ns * (PKCS_SIZE + 4 * k);
    float* f = calloc((size_t)(floats > 0 ? floats : 1), sizeof *f);
    if (!f) return false;
    vec3* tris = NULL;
    int cap = 0, at = ns * PKCS_SIZE;
    rt->shape_err = 0.0f;
    for (int e = 0; e < ns; e++) {
        int nt = 0;
        for (int o = whole ? 0 : e; o < (whole ? n : e + 1); o++) {
            mat4 part = particles_object_part(s, ps, objs[o]);
            for (int c = 0; c < 15; c++)
                if (c % 4 != 3) part.m[c] *= ps->instance_scale; // the instance scale is in the shape; the size per particle
            nt = object_tris(s, objs[o], part, &tris, &cap, nt);
        }
        ShapeSpheres sh;
        shape_spheres_build(tris, nt, k, 24, &sh);
        float* entry = f + e * PKCS_SIZE;
        put_int(entry, 0, at); // relative: made absolute when written into the system buffer
        put_int(entry, 1, sh.count);
        entry[2] = sh.bound;
        entry[3] = sh.vol_radius;
        for (int i = 0; i < sh.count && i < k; i++) memcpy(f + at + i * 4, sh.s[i], sizeof(float) * 4);
        at += k * 4;
        if (sh.err_mean > rt->shape_err) rt->shape_err = sh.err_mean;
    }
    free(tris);
    free(rt->shapes);
    rt->shapes = f;
    rt->shape_floats = floats;
    rt->shape_count = ns;
    rt->shape_key = key;
    return true;
}

int particles_collide_build(Scene* s, int system, ParticleRuntime* rt, int at) {
    const ParticleSystem* sys = &s->particles.systems[system];
    const ParticleSettings* ps = &s->particles.settings[sys->settings];
    float* f = rt->sys;
    int flags = 0;
    if (ps->use_self_collision) flags |= PKCF_SELF;
    if (sys->collide_with_count > 0) flags |= PKCF_OTHERS;
    bool shapes = uses_shapes(s, ps) && build_shapes(s, ps, rt);
    if (shapes) {
        flags |= PKCF_SHAPE;
        if (ps->use_rotations) flags |= PKCF_ROT;
    }
    put_int(f, PKS_COL_FLAGS, flags);
    f[PKS_COL_RADIUS] = ps->pcol_radius_mode == PCOL_RADIUS_CUSTOM ? fmaxf(ps->pcol_radius, 1e-5f) : 0.0f;
    f[PKS_COL_RFAC] = ps->pcol_radius_factor;
    f[PKS_COL_REST] = fminf(fmaxf(ps->pcol_restitution, 0.0f), 1.0f);
    f[PKS_COL_FRICT] = fmaxf(ps->pcol_friction, 0.0f);
    f[PKS_COL_DAMP] = fminf(fmaxf(ps->pcol_damping, 0.0f), 1.0f);
    f[PKS_COL_STICK] = fmaxf(ps->pcol_stickiness, 0.0f);
    put_int(f, PKS_COL_ITER, ps->pcol_iterations > 0 ? (ps->pcol_iterations < 64 ? ps->pcol_iterations : 64) : 1);
    put_int(f, PKS_COL_SHAPES, shapes ? rt->shape_count : 0);
    put_int(f, PKS_COL_SHAPE_OFF, at);
    // the largest radius: the particle size is the largest size (size_random only lowers it)
    float rmax;
    if (shapes) {
        rmax = 0.0f;
        for (int e = 0; e < rt->shape_count; e++) rmax = fmaxf(rmax, rt->shapes[e * PKCS_SIZE + 2]);
        rmax *= ps->particle_size;
        memcpy(f + at, rt->shapes, sizeof *f * (size_t)rt->shape_floats);
        for (int e = 0; e < rt->shape_count; e++) { // the sphere offsets absolute
            int rel;
            memcpy(&rel, &f[at + e * PKCS_SIZE], sizeof rel);
            put_int(f, at + e * PKCS_SIZE, rel + at);
        }
        at += rt->shape_floats;
    } else {
        rmax = ps->pcol_radius_mode == PCOL_RADIUS_CUSTOM ? fmaxf(ps->pcol_radius, 1e-5f) : ps->particle_size * ps->pcol_radius_factor;
    }
    f[PKS_COL_CELL] = fmaxf(2.0f * rmax, 1e-4f);
    int t = 1024;
    while (t < 2 * ps->count && t < (1 << 24)) t <<= 1;
    put_int(f, PKS_COL_HASH, t);
    return at;
}

float particles_collide_radius(const ParticleSettings* ps) {
    return ps->pcol_radius_mode == PCOL_RADIUS_CUSTOM ? fmaxf(ps->pcol_radius, 1e-5f) : ps->particle_size * ps->pcol_radius_factor;
}

// --- One substep -----------------------------------------------------------------------------------------------------

typedef struct PartCollideCPU {
    int count;
    uint32_t hash;
    float* snap;     // 4 per particle
    float* qsnap;
    float* vpre;
    float* ppre;     // positions after the step (4)
    float* vsnap;
    float* dth;      // rotation corrections summed over the iterations (4)
    int32_t* cells;
    uint32_t* start; // hash + 1
    uint32_t* items;
    int* alive;
    int nalive;
} PartCollideCPU;

void particles_collide_free(ParticleRuntime* rt) {
    PartCollideCPU* c = rt->col;
    if (c) {
        free(c->snap), free(c->qsnap), free(c->vpre), free(c->ppre), free(c->vsnap), free(c->dth);
        free(c->cells), free(c->start), free(c->items), free(c->alive);
        free(c);
    }
    rt->col = NULL;
    free(rt->shapes);
    rt->shapes = NULL;
    rt->shape_key = 0;
}

static bool col_alloc(ParticleRuntime* rt, uint32_t hash) {
    PartCollideCPU* c = rt->col;
    if (c && c->count == rt->count && c->hash == hash && (rt->rot != NULL) == (c->qsnap != NULL)) return true;
    if (c) {
        void* sh = rt->shapes;
        rt->shapes = NULL; // keep the shapes
        uint64_t sk = rt->shape_key;
        particles_collide_free(rt);
        rt->shapes = sh;
        rt->shape_key = sk;
    }
    c = calloc(1, sizeof *c);
    if (!c) return false;
    size_t n = (size_t)(rt->count > 0 ? rt->count : 1);
    c->count = rt->count;
    c->hash = hash;
    c->snap = malloc(sizeof(float) * 4 * n);
    c->vpre = malloc(sizeof(float) * 4 * n);
    c->ppre = malloc(sizeof(float) * 4 * n);
    c->vsnap = malloc(sizeof(float) * 4 * n);
    c->dth = calloc(4 * n, sizeof(float));
    if (rt->rot) c->qsnap = malloc(sizeof(float) * 4 * n);
    c->cells = malloc(sizeof(int32_t) * 3 * n);
    c->start = malloc(sizeof(uint32_t) * ((size_t)hash + 1));
    c->items = malloc(sizeof(uint32_t) * n);
    c->alive = malloc(sizeof(int) * n);
    rt->col = c;
    return c->snap && c->vpre && c->ppre && c->vsnap && c->dth && (!rt->rot || c->qsnap) && c->cells && c->start && c->items && c->alive;
}

#define CBLOCK 2048

typedef struct ColJob {
    ParticleRuntime* rt;
    PartCollideCPU* c;
    PKGlobals g;
    float dt;
    bool meshes;
    const float* obst;  // other systems' particles: 4 per particle (position, radius)
    int nobst;
    const uint32_t* ostart;
    const uint32_t* oitems;
    float ocell;
    uint32_t omask;
} ColJob;

// The radius a particle meets the meshes with (as pk_collide)
static float mesh_radius(const PKGlobals* g, int p, float size) {
    int cf = pks_int(g, PKS_COL_FLAGS);
    if (cf & PKCF_SHAPE) return pks(g, pks_int(g, PKS_COL_SHAPE_OFF) + pkc_shape(g, p) * PKCS_SIZE + 3) * size;
    return pkc_radius(g, size);
}

// Contacts with the obstacles (other systems' particles: spheres of their own radius, infinite mass)
static vec3 obstacle_delta(const ColJob* j, int i, int slot, vec3 x, float size, float* n_out) {
    vec3 d = v3_zero();
    float n = 0.0f;
    const PKGlobals* g = &j->g;
    bool shapes = (pks_int(g, PKS_COL_FLAGS) & PKCF_SHAPE) != 0;
    int k = pkc_shape(g, i);
    PQuat q = pkc_qi(g, slot);
    float bound = pkc_bound(g, k, size);
    int cx = (int)floorf(x.x / j->ocell), cy = (int)floorf(x.y / j->ocell), cz = (int)floorf(x.z / j->ocell);
    int e = pks_int(g, PKS_COL_SHAPE_OFF) + k * PKCS_SIZE;
    for (int dz = -1; dz <= 1; dz++)
        for (int dy = -1; dy <= 1; dy++)
            for (int dx = -1; dx <= 1; dx++) {
                uint32_t h = pkc_hash(cx + dx, cy + dy, cz + dz, j->omask);
                for (uint32_t t = j->ostart[h]; t < j->ostart[h + 1]; t++) {
                    const float* o = j->obst + (size_t)j->oitems[t] * 4;
                    vec3 xo = v3(o[0], o[1], o[2]);
                    if ((int)floorf(xo.x / j->ocell) != cx + dx || (int)floorf(xo.y / j->ocell) != cy + dy ||
                        (int)floorf(xo.z / j->ocell) != cz + dz)
                        continue;
                    vec3 dd = v3_sub(x, xo);
                    float l = v3_len(dd);
                    if (l >= bound + o[3]) continue;
                    if (!shapes) {
                        float pen = pkc_radius(g, size) + o[3] - l;
                        if (pen <= 0.0f) continue;
                        d = v3_madd(d, l > 1e-9f ? v3_scale(dd, 1.0f / l) : v3(0, 0, 1), pen);
                        n += 1.0f;
                        continue;
                    }
                    int fi = pks_int(g, e), ni = pks_int(g, e + 1);
                    float best = 0.0f;
                    vec3 bn = v3_zero();
                    for (int a = 0; a < ni; a++) {
                        vec3 ca = v3_add(x, pq_rotate(q, v3_scale(pks3(g, fi + a * 4), size)));
                        vec3 da = v3_sub(ca, xo);
                        float la = v3_len(da), pen = pks(g, fi + a * 4 + 3) * size + o[3] - la;
                        if (pen > best) best = pen, bn = la > 1e-9f ? v3_scale(da, 1.0f / la) : v3(0, 0, 1);
                    }
                    if (best > 0.0f) {
                        d = v3_madd(d, bn, best);
                        n += 1.0f;
                    }
                }
            }
    *n_out = n;
    return d;
}

static void position_block(void* arg, int b) {
    ColJob* j = arg;
    PartCollideCPU* c = j->c;
    int end = (b + 1) * CBLOCK < c->nalive ? (b + 1) * CBLOCK : c->nalive;
    bool self = (pks_int(&j->g, PKS_COL_FLAGS) & PKCF_SELF) != 0;
    for (int a = b * CBLOCK; a < end; a++) {
        int i = (int)c->items[a]; // in grid order (the slot a)
        vec3 x = pkc_x(&j->g, a);
        float size = pkc_size(&j->g, a);
        PKDelta d;
        if (self) {
            d = pkc_solve_position(&j->g, a);
        } else {
            d.dx = d.dth = v3_zero();
            d.n = 0.0f;
        }
        if (j->nobst) {
            float no = 0.0f;
            vec3 od = obstacle_delta(j, i, a, x, size, &no);
            if (no > 0.0f) d.dx = v3_add(d.dx, v3_scale(od, 1.0f / no)); // the obstacles don't move: all of it here
        }
        vec3 nx = v3_add(x, d.dx);
        // a correction never pushes a particle through a mesh collider
        if (j->meshes && v3_dot(d.dx, d.dx) > 0.0f) {
            PKHit h = pk_collide_segment(&j->g, x, nx, mesh_radius(&j->g, i, size), -1);
            if (h.hit) nx = v3_add(v3_mix(x, nx, h.t), v3_scale(h.n, PK_COLLISION_MIN_DISTANCE));
        }
        float* p = j->rt->pos + (size_t)i * 4;
        p[0] = nx.x, p[1] = nx.y, p[2] = nx.z;
        if (c->qsnap && v3_dot(d.dth, d.dth) > 0.0f) {
            float ang = v3_len(d.dth);
            PQuat q = pq_norm(pq_mul(pq_axis_angle(d.dth, ang), pkc_q(&j->g, a)));
            float* r = j->rt->rot + (size_t)i * 4;
            r[0] = q.w, r[1] = q.v.x, r[2] = q.v.y, r[3] = q.v.z;
            float* t = c->dth + (size_t)i * 4;
            t[0] += d.dth.x, t[1] += d.dth.y, t[2] += d.dth.z;
        }
    }
}

static void velocity_block(void* arg, int b) {
    ColJob* j = arg;
    PartCollideCPU* c = j->c;
    int end = (b + 1) * CBLOCK < c->nalive ? (b + 1) * CBLOCK : c->nalive;
    bool self = (pks_int(&j->g, PKS_COL_FLAGS) & PKCF_SELF) != 0;
    for (int a = b * CBLOCK; a < end; a++) {
        int i = (int)c->items[a];
        vec3 dv = self ? pkc_solve_velocity(&j->g, a, j->dt) : v3_zero();
        float* v = j->rt->vel + (size_t)i * 4;
        v[0] += dv.x, v[1] += dv.y, v[2] += dv.z;
    }
}

// Snapshots of the alive particles (positions and sizes, rotations), in parallel
typedef struct SnapJob {
    ParticleRuntime* rt;
    PartCollideCPU* c;
    int what; // 0: positions (+ rotations), 1: velocities, 2: the state after the step (ppre, vpre) and the cells
    float cell;
} SnapJob;

static void snap_block(void* arg, int b) {
    SnapJob* j = arg;
    PartCollideCPU* c = j->c;
    int end = (b + 1) * CBLOCK < c->nalive ? (b + 1) * CBLOCK : c->nalive;
    for (int a = b * CBLOCK; a < end; a++) {
        size_t i = (size_t)c->alive[a];
        const float* p = j->rt->pos + i * 4;
        const float* v = j->rt->vel + i * 4;
        if (j->what == 0 || j->what == 2) {
            c->snap[i * 4] = p[0], c->snap[i * 4 + 1] = p[1], c->snap[i * 4 + 2] = p[2], c->snap[i * 4 + 3] = v[3];
            if (c->qsnap) memcpy(c->qsnap + i * 4, j->rt->rot + i * 4, sizeof(float) * 4);
        }
        if (j->what == 1) memcpy(c->vsnap + i * 4, v, sizeof(float) * 4);
        if (j->what == 2) {
            memcpy(c->ppre + i * 4, p, sizeof(float) * 4);
            memcpy(c->vpre + i * 4, v, sizeof(float) * 4);
            c->cells[i * 3] = pkc_cell_of(p[0], j->cell);
            c->cells[i * 3 + 1] = pkc_cell_of(p[1], j->cell);
            c->cells[i * 3 + 2] = pkc_cell_of(p[2], j->cell);
            if (c->qsnap) c->dth[i * 4] = c->dth[i * 4 + 1] = c->dth[i * 4 + 2] = 0.0f;
        }
    }
}

typedef struct VelJob {
    ParticleRuntime* rt;
    PartCollideCPU* c;
    float inv_dt;
} VelJob;

// v += (x - x after the step) / dt; the turn from the contacts into the angular velocity
static void move_to_vel_block(void* arg, int b) {
    VelJob* j = arg;
    PartCollideCPU* c = j->c;
    int end = (b + 1) * CBLOCK < c->nalive ? (b + 1) * CBLOCK : c->nalive;
    for (int a = b * CBLOCK; a < end; a++) {
        size_t i = (size_t)c->alive[a];
        float* p = j->rt->pos + i * 4;
        float* v = j->rt->vel + i * 4;
        for (int k = 0; k < 3; k++) v[k] += (p[k] - c->ppre[i * 4 + k]) * j->inv_dt;
        if (c->qsnap && j->rt->ave)
            for (int k = 0; k < 3; k++) j->rt->ave[i * 4 + k] += c->dth[i * 4 + k] * j->inv_dt;
    }
}

// The grid of a point set (counting sort by bucket, index order inside a bucket)
static void grid_build(const float* pts, int stride, const int* idx, int n, float cell, uint32_t hash, uint32_t* start,
                       uint32_t* items) {
    memset(start, 0, sizeof *start * ((size_t)hash + 1));
    uint32_t mask = hash - 1;
    for (int a = 0; a < n; a++) {
        const float* p = pts + (size_t)(idx ? idx[a] : a) * stride;
        start[pkc_hash(pkc_cell_of(p[0], cell), pkc_cell_of(p[1], cell), pkc_cell_of(p[2], cell), mask) + 1]++;
    }
    for (uint32_t h = 0; h < hash; h++) start[h + 1] += start[h];
    uint32_t* fill = malloc(sizeof *fill * hash);
    if (!fill) return;
    memcpy(fill, start, sizeof *fill * hash);
    for (int a = 0; a < n; a++) {
        int i = idx ? idx[a] : a;
        const float* p = pts + (size_t)i * stride;
        items[fill[pkc_hash(pkc_cell_of(p[0], cell), pkc_cell_of(p[1], cell), pkc_cell_of(p[2], cell), mask)]++] = (uint32_t)i;
    }
    free(fill);
}

bool particles_collide_substep(Scene* s, int system, ParticleRuntime* rt, float t0, float t1, const float* obst, int nobst) {
    const ParticleSettings* ps = &s->particles.settings[s->particles.systems[system].settings];
    PKGlobals g = { rt->sys, s->particles_rt ? s->particles_rt->world.data : NULL };
    int flags = pks_int(&g, PKS_COL_FLAGS);
    if (!(flags & PKCF_SELF) && nobst == 0) return true;
    uint32_t hash = (uint32_t)pks_int(&g, PKS_COL_HASH);
    if (!col_alloc(rt, hash)) return false;
    PartCollideCPU* c = rt->col;
    float dt = (t1 - t0) * ps->timestep;
    if (dt <= 0.0f) return true;
    // the alive particles at t1, in index order
    int hi = particles_born_count(ps, t1);
    if (hi > rt->count) hi = rt->count;
    c->nalive = 0;
    for (int p = 0; p < hi; p++)
        if (pk_birth_time(&g, p) <= t1 && rt->pos[(size_t)p * 4 + 3] > t1) c->alive[c->nalive++] = p;
    if (c->nalive == 0) return true;
    float cell = pks(&g, PKS_COL_CELL);
    int blocks = (c->nalive + CBLOCK - 1) / CBLOCK;
    SnapJob sj = { rt, c, 2, cell };
    tl_parallel_for(blocks, snap_block, &sj);
    grid_build(c->ppre, 4, c->alive, c->nalive, cell, hash, c->start, c->items);
    g.snap = c->snap;
    g.qsnap = c->qsnap;
    g.vpre = c->vpre;
    g.vsnap = c->vsnap;
    g.start = c->start;
    g.items = c->items;
    g.cells = c->cells;
    ColJob j;
    memset(&j, 0, sizeof j);
    j.rt = rt;
    j.c = c;
    j.g = g;
    j.dt = dt;
    j.meshes = (pks_int(&g, PKS_FLAGS) & PKF_COLLIDE) != 0 && g.world && pkw_int(&g, PKW_NODE_COUNT) > 0;
    // the obstacles' grid
    uint32_t* ostart = NULL;
    uint32_t* oitems = NULL;
    if (nobst > 0) {
        float omax = 0.0f;
        for (int k = 0; k < nobst; k++) omax = fmaxf(omax, obst[k * 4 + 3]);
        j.ocell = fmaxf(cell, 2.0f * omax);
        uint32_t oh = 1024;
        while (oh < (uint32_t)(2 * nobst) && oh < (1u << 24)) oh <<= 1;
        ostart = malloc(sizeof *ostart * ((size_t)oh + 1));
        oitems = malloc(sizeof *oitems * (size_t)nobst);
        if (ostart && oitems) {
            grid_build(obst, 4, NULL, nobst, j.ocell, oh, ostart, oitems);
            j.obst = obst;
            j.nobst = nobst;
            j.ostart = ostart;
            j.oitems = oitems;
            j.omask = oh - 1;
        }
    }
    int iters = pks_int(&g, PKS_COL_ITER);
    for (int it = 0; it < iters; it++) {
        if (it > 0) {
            sj.what = 0;
            tl_parallel_for(blocks, snap_block, &sj);
        }
        tl_parallel_for(blocks, position_block, &j);
    }
    VelJob vj = { rt, c, 1.0f / dt };
    tl_parallel_for(blocks, move_to_vel_block, &vj);
    sj.what = 0; // the final positions and the velocities for the velocity pass
    tl_parallel_for(blocks, snap_block, &sj);
    sj.what = 1;
    tl_parallel_for(blocks, snap_block, &sj);
    j.g = g;
    tl_parallel_for(blocks, velocity_block, &j);
    free(ostart);
    free(oitems);
    return true;
}

uint64_t particles_collide_key(const Scene* s, const ParticleSettings* ps) { return shapes_key(s, ps); }

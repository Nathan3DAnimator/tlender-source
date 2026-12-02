// Particle simulation kernel shared by the CPU (particles.c, on the thread pool) and the GPU (shaders/particles.comp):
// the same code, in the C11/GLSL dialect of kernel_compat.h, steps one particle from one time to the next. Everything a
// step reads comes from two float arrays (ints stored as their bits):
//   - the system buffer (PKS_*): the particle settings, the emitter (its matrices at both ends of the step and its
//     triangles / vertices / volume points in its own space) and the modules (Niagara-style local forces);
//   - the world buffer (PKW_*): the force fields of the scene (PKE_*) and the colliders (triangles in world space, a BVH,
//     the collision settings of each object), shared by every system of a frame (physics.c builds it).
// Each side provides, before including this file:
//   float pks(PK_ARG, int i);  // system buffer
//   float pkw(PK_ARG, int i);  // world buffer
// (C: this file defines both over PKGlobals.)
//
// Time is in frames; a frame lasts `timestep` seconds of simulation (Blender's ParticleSettings.timestep, 0.04 by
// default, independent of the scene's fps). Particle p is born at start + (end - start) * p / count and dies at birth +
// lifetime * (1 - lifetime_random * rand): its birth comes from its index, so a state needs only position, velocity and
// the time it dies (lowered by a collision that kills it). Every random number is a hash of (seed, particle, dimension),
// so the CPU and the GPU draw the same ones in any order.
//
// Formulas: Blender 5.1's legacy particles (particle_system.cc: psys_get_birth_coords, integrate_particle,
// basic_force_cb, collision_response) and force fields (effect.cc: get_effector_data, effector_falloff,
// do_physical_effector). Differences: the turbulence noise, the brownian and noise randomness (hashed per particle and
// step instead of one RNG stream), collisions against the colliders as they are at the end of the step (Blender follows
// moving triangles with Newton-Raphson), rotations integrate the angular velocity directly.
#ifndef PARTICLE_KERNEL_H
#define PARTICLE_KERNEL_H

#include "kernel_compat.h"
#include "kernel_random.h"

#ifndef KERNEL_GLSL
typedef struct PKGlobals {
    const float* sys;
    const float* world;
    // collisions between particles (particles_collide.c, kernel/particle_contact.h): the snapshots and the grid
    const float* snap;      // 4 per particle: position xyz, size
    const float* qsnap;     // 4: rotation wxyz (NULL without rotations)
    const float* vpre;      // 4: velocity before the contacts
    const float* vsnap;     // 4: velocity snapshot
    const uint32_t* start;  // PKS_COL_HASH + 1 bucket starts
    const uint32_t* items;  // the alive particles by bucket (index order inside a bucket)
    const int32_t* cells;   // 3 per particle: its cell
} PKGlobals;
#define PK_ARG const PKGlobals* pk
static inline float pks(PK_ARG, int i) { return pk->sys[i]; }
static inline float pkw(PK_ARG, int i) { return pk->world[i]; }
#else
#define PK_ARG int pk
#endif

// --- System buffer ---------------------------------------------------------------------------------------------------
#define PKS_COUNT 0        // int: particles
#define PKS_SEED 1         // int
#define PKS_START 2        // emission start frame
#define PKS_END 3          // emission end frame
#define PKS_LIFE 4         // frames
#define PKS_LIFE_RAND 5
#define PKS_EMIT_FROM 6    // int: PK_FROM_*
#define PKS_DISTR 7        // int: PK_DISTR_*
#define PKS_FLAGS 8        // int: PKF_*
#define PKS_PHYS 9         // int: PK_PHYS_*
#define PKS_NORMAL 10      // normal velocity
#define PKS_TANGENT 11
#define PKS_TAN_PHASE 12
#define PKS_OBJ_ALIGN 13   // 3: velocity along the emitter's X/Y/Z
#define PKS_OBFAC 16       // emitter velocity factor
#define PKS_RANDFAC 17     // random velocity
#define PKS_SIZE 18
#define PKS_SIZE_RAND 19
#define PKS_MASS 20
#define PKS_DRAG 21
#define PKS_BROWN 22
#define PKS_DAMP 23
#define PKS_INTEGRATOR 24  // int: PK_INT_*
#define PKS_TIMESTEP 25    // seconds per frame
#define PKS_GRAVITY 26     // 3: scene gravity * the gravity weight
#define PKS_WEIGHTS 29     // PK_FIELD_COUNT: [0] all, [type] per field type
#define PKS_ROT_MODE 43    // int: PK_ROT_*
#define PKS_ROT_RAND 44
#define PKS_PHASE 45
#define PKS_PHASE_RAND 46
#define PKS_AVE_MODE 47    // int: PK_AVE_*
#define PKS_AVE_FAC 48
#define PKS_M0 49          // 12: emitter object -> world at the start of the step (rows of a 3x4)
#define PKS_M1 61          // 12: at the end of the step
#define PKS_STEP_SEC 73    // seconds of the step (emitter velocity)
#define PKS_EM_TRIS 74     // int: emitter triangles (18 floats: 3 positions, 3 normals; object space)
#define PKS_EM_TRI_OFF 75  // int
#define PKS_EM_CDF_OFF 76  // int: tris + 1 floats, area CDF 0..1
#define PKS_EM_VERTS 77    // int: vertices (6 floats: position, normal)
#define PKS_EM_VERT_OFF 78 // int
#define PKS_EM_VOL 79      // int: volume points (3 floats; a pool the particles index)
#define PKS_EM_VOL_OFF 80  // int
#define PKS_MOD_COUNT 81   // int
#define PKS_MOD_OFF 82     // int
#define PKS_CHARGE 83      // the particles' own charge (Charge fields)
#define PKS_STEP_INDEX 84  // int: step counter (noise and brownian randomness)
#define PKS_EM_SIZE 85     // emitter bounding radius (volume pool fallback)
#define PKS_PICK_COUNT 86  // int: objects a particle picks from (Collection render; 0 or 1: one object)
#define PKS_PICK_FLAGS 87  // int: PKP_*
#define PKS_PICK_OFF 88    // int: PICK_COUNT + 1 cumulative counts (floats; the last one is the total)
#define PKS_COL_FLAGS 89   // int: PKCF_* (collisions between particles, particle_contact.h)
#define PKS_COL_RADIUS 90  // custom sphere radius (m); 0: the particle size times PKS_COL_RFAC
#define PKS_COL_RFAC 91
#define PKS_COL_REST 92    // restitution 0..1
#define PKS_COL_FRICT 93   // friction 0..1
#define PKS_COL_DAMP 94    // damping of the relative velocity 0..1
#define PKS_COL_STICK 95   // stickiness (m/s)
#define PKS_COL_SHAPE_OFF 96 // int: the object shapes (PKCS_* per pick object, then their spheres)
#define PKS_COL_SHAPES 97  // int: shape entries (one per pick object; 0: spheres)
#define PKS_COL_CELL 98    // grid cell size (m): twice the largest radius
#define PKS_COL_HASH 99    // int: hash table size (a power of two)
#define PKS_COL_ITER 100   // int: contact iterations per substep
#define PKS_HEADER 112

#define PK_FROM_VERT 0
#define PK_FROM_FACE 1
#define PK_FROM_VOLUME 2

#define PK_DISTR_JIT 0
#define PK_DISTR_RAND 1

#define PKF_EMIT_RANDOM 1
#define PKF_EVEN 2
#define PKF_ROTATIONS 4
#define PKF_DIE_ON_COL 8
#define PKF_SIZE_DEFL 16
#define PKF_SIZE_MASS 32
#define PKF_COLLIDE 64     // test the colliders

#define PKP_RANDOM 1       // pick at random (by the counts); else in turn (p modulo the total, Blender's order)

#define PKCF_SELF 1        // the particles of the system collide with each other
#define PKCF_SHAPE 2       // with the shapes of objects (sets of spheres), else one sphere each
#define PKCF_OTHERS 4      // with the particles of other systems (obstacles, CPU)
#define PKCF_ROT 8         // the shapes turn with the particles (rotations on)
#define PKCS_SIZE 4        // shape entry: first sphere (int, from PKS_COL_SHAPE_OFF), count (int), bounding radius, 0

#define PK_PHYS_NONE 0
#define PK_PHYS_NEWTON 1
#define PK_PHYS_BOIDS 3    // Blender's values (2 = Keyed, 4 = Fluid)

#define PK_INT_EULER 0
#define PK_INT_MIDPOINT 1
#define PK_INT_RK4 2
#define PK_INT_VERLET 3

#define PK_ROT_NONE 0
#define PK_ROT_NOR 1
#define PK_ROT_VEL 2
#define PK_ROT_GLOB_X 3
#define PK_ROT_GLOB_Y 4
#define PK_ROT_GLOB_Z 5
#define PK_ROT_OB_X 6
#define PK_ROT_OB_Y 7
#define PK_ROT_OB_Z 8

#define PK_AVE_NONE 0
#define PK_AVE_VELOCITY 1
#define PK_AVE_HORIZONTAL 2
#define PK_AVE_VERTICAL 3
#define PK_AVE_GLOBAL_X 4
#define PK_AVE_GLOBAL_Y 5
#define PK_AVE_GLOBAL_Z 6
#define PK_AVE_RAND 7

// Modules (local forces of one system, Niagara-style): type, flags, 18 parameters. Positions are in the emitter's space.
#define PK_MOD_SIZE 20
#define PKM_TYPE 0
#define PKM_P 2
#define PK_MOD_TURBULENCE 1  // P: strength, scale (m), speed (noise drift per second), octaves, seed
#define PK_MOD_VORTEX 2      // P: strength, pull (towards the axis), axis xyz, center xyz
#define PK_MOD_ATTRACTOR 3   // P: strength, radius (no force beyond, 0 = everywhere), kill radius, center xyz
#define PK_MOD_WIND 4        // P: strength, direction xyz (world), gust (noise amount), gust scale
#define PK_MOD_DRAG 5        // P: linear, quadratic
#define PK_MOD_SPEED_LIMIT 6 // P: max speed, min speed
#define PK_MOD_GROUND 7      // P: height (world Z), bounce, friction, kill
#define PK_MOD_KILL_BOX 8    // P: kill inside (1) or outside (0), min xyz, max xyz (world)
#define PK_MOD_SIZE_LIFE 9   // P: size at birth, size at death (factors; display and render)
#define PK_MOD_COLOR_LIFE 10 // P: color at birth rgb, color at death rgb (display and render)
#define PK_MOD_EXPRESSION 11 // CPU only (particles.c)
#define PK_MOD_TYPES 12

// --- World buffer ----------------------------------------------------------------------------------------------------
#define PKW_EFF_COUNT 0
#define PKW_EFF_OFF 1
#define PKW_TRI_COUNT 2
#define PKW_TRI_OFF 3
#define PKW_NODE_COUNT 4
#define PKW_NODE_OFF 5
#define PKW_COL_COUNT 6
#define PKW_COL_OFF 7
#define PKW_FRAME 8         // frame the world was built for
#define PKW_HEADER 16

// Force field types (Blender's PFIELD_* values: the effector weights are indexed by them).
#define PK_FIELD_NONE 0
#define PK_FIELD_FORCE 1
#define PK_FIELD_VORTEX 2
#define PK_FIELD_MAGNET 3
#define PK_FIELD_WIND 4
#define PK_FIELD_GUIDE 5
#define PK_FIELD_TEXTURE 6
#define PK_FIELD_HARMONIC 7
#define PK_FIELD_CHARGE 8
#define PK_FIELD_LENNARDJ 9
#define PK_FIELD_BOID 10
#define PK_FIELD_TURBULENCE 11
#define PK_FIELD_DRAG 12
#define PK_FIELD_FLUIDFLOW 13
#define PK_FIELD_COUNT 14

#define PK_SHAPE_POINT 0
#define PK_SHAPE_PLANE 1
#define PK_SHAPE_SURFACE 2
#define PK_SHAPE_POINTS 3
#define PK_SHAPE_LINE 4

#define PK_FALL_SPHERE 0
#define PK_FALL_TUBE 1
#define PK_FALL_CONE 2

#define PK_ZDIR_BOTH 0
#define PK_ZDIR_POS 1
#define PK_ZDIR_NEG 2

#define PKE_USEMIN 1
#define PKE_USEMAX 2
#define PKE_USEMINR 4
#define PKE_USEMAXR 8
#define PKE_GRAVITATION 16
#define PKE_GLOBAL_CO 32
#define PKE_DO_LOCATION 64

#define PKE_TYPE 0
#define PKE_SHAPE 1
#define PKE_FALLOFF 2
#define PKE_ZDIR 3
#define PKE_FLAGS 4
#define PKE_STRENGTH 5
#define PKE_FLOW 6
#define PKE_NOISE 7
#define PKE_SEED 8
#define PKE_FSIZE 9    // turbulence size, harmonic rest length (Blender's f_size)
#define PKE_DAMP 10    // harmonic damping, drag's linear term
#define PKE_POWER 11
#define PKE_MINDIST 12
#define PKE_MAXDIST 13
#define PKE_MINRAD 14
#define PKE_MAXRAD 15
#define PKE_POWER_R 16
#define PKE_LOC 17     // 3: object location
#define PKE_NOR 20     // 3: object Z axis, normalized
#define PKE_SIZE 24

#define PKT_SIZE 10    // collider triangle: 3 positions, collider index
#define PKN_SIZE 8     // BVH node: bounds min, max, first child (inner) or first triangle (leaf), triangle count (0 = inner)
#define PKC_SIZE 8     // collider: damping, damping random, friction, friction random, permeability, stickiness, flags
#define PKC_KILL 1
#define PKC_CULL 2

#define PK_MAX_COLLISIONS 10
#define PK_COLLISION_MIN_RADIUS 0.001f
#define PK_COLLISION_MIN_DISTANCE 0.0001f

// Random dimensions (Blender's psys_frand offsets where it has one)
#define PKR_SIZE 1
#define PKR_POS0 2
#define PKR_POS1 3
#define PKR_POS2 4
#define PKR_POS3 5
#define PKR_VEL 10     // 10, 11, 12
#define PKR_AVE 13     // 13, 14, 15
#define PKR_ROT 16     // 16..19
#define PKR_PHASE 20
#define PKR_LIFE 21
#define PKR_BROWN 30   // 30..32 (per step)
#define PKR_NOISE 33   // per step
#define PKR_COLLIDE 40 // per step and collision: 40 + 3 * k
#define PKR_PICK 80    // the object picked from a collection

// The state of one particle. dead / unborn come from the times; qw, qv: rotation quaternion.
KSTRUCT(PState)
struct PState {
    vec3 co;
    vec3 vel;
    float die;  // frame it dies (or died)
    float qw;
    vec3 qv;
    vec3 ave;   // angular velocity (radians per second around its direction)
};

// --- Buffer access -----------------------------------------------------------------------------------------------------
KFN int pks_int(PK_ARG, int i) { return kfloat_as_int(pks(pk, i)); }
KFN int pkw_int(PK_ARG, int i) { return kfloat_as_int(pkw(pk, i)); }
KFN vec3 pks3(PK_ARG, int i) { return v3(pks(pk, i), pks(pk, i + 1), pks(pk, i + 2)); }
KFN vec3 pkw3(PK_ARG, int i) { return v3(pkw(pk, i), pkw(pk, i + 1), pkw(pk, i + 2)); }
// Point and direction through a 3x4 matrix stored at off (rows)
KFN vec3 pk_xform_point(PK_ARG, int off, vec3 p) {
    return v3(pks(pk, off) * p.x + pks(pk, off + 1) * p.y + pks(pk, off + 2) * p.z + pks(pk, off + 3),
              pks(pk, off + 4) * p.x + pks(pk, off + 5) * p.y + pks(pk, off + 6) * p.z + pks(pk, off + 7),
              pks(pk, off + 8) * p.x + pks(pk, off + 9) * p.y + pks(pk, off + 10) * p.z + pks(pk, off + 11));
}
KFN vec3 pk_xform_dir(PK_ARG, int off, vec3 d) {
    return v3(pks(pk, off) * d.x + pks(pk, off + 1) * d.y + pks(pk, off + 2) * d.z,
              pks(pk, off + 4) * d.x + pks(pk, off + 5) * d.y + pks(pk, off + 6) * d.z,
              pks(pk, off + 8) * d.x + pks(pk, off + 9) * d.y + pks(pk, off + 10) * d.z);
}
KFN vec3 pk_matrix_axis(PK_ARG, int off, int axis) { return v3(pks(pk, off + axis), pks(pk, off + 4 + axis), pks(pk, off + 8 + axis)); }

// --- Randomness ------------------------------------------------------------------------------------------------------
KFN float pk_rand(kuint seed, int p, int dim) { return u32_to_unit(hash_combine(hash_combine(seed, KUINT(p)), KUINT(dim))); }
KFN float pk_rand_step(kuint seed, int p, int dim, int step) {
    return u32_to_unit(hash_combine(hash_combine(hash_combine(seed, KUINT(p)), KUINT(dim)), KUINT(step) * 0x9e3779b9u));
}
// A bijection of 0..n-1 (cycle walking over the next power of two): the emission order of jittered particles when
// Random is on.
KFN int pk_permute(int p, int n, kuint seed) {
    if (n <= 1) return 0;
    kuint mask = 1u;
    while (mask < KUINT(n - 1)) mask = (mask << 1u) | 1u;
    kuint x = KUINT(p);
    for (int k = 0; k < 64; k++) {
        // a 4-round Feistel-free permutation: xorshift-multiply steps are bijective on the masked domain
        x ^= hash_u32(seed) & mask;
        x = (x * 0x2c1b3c6du + 0x297a2d39u) & mask;
        x ^= x >> 3u;
        x = (x * 0x5bd1e995u) & mask;
        x ^= (x >> 5u) & mask;
        if (x < KUINT(n)) return KINT(x);
    }
    return p;
}

// The object a particle shows / collides as among PKS_PICK_COUNT ones (Collection render): in turn (p modulo the total
// of the counts, each object for its count in a row: Blender's order) or at random by the counts. 0 with one object.
KFN int pk_pick(PK_ARG, int p) {
    int n = pks_int(pk, PKS_PICK_COUNT);
    if (n <= 1) return 0;
    int off = pks_int(pk, PKS_PICK_OFF);
    float total = pks(pk, off + n);
    if (!(total > 0.0f)) return 0;
    float x;
    if ((pks_int(pk, PKS_PICK_FLAGS) & PKP_RANDOM) != 0) x = pk_rand(KUINT(pks_int(pk, PKS_SEED)), p, PKR_PICK) * total;
    else x = KFLOAT(p % kmaxi(KINT(total), 1)) + 0.5f;
    int lo = 0, hi = n - 1; // the first k with cum[k + 1] > x
    for (int k = 0; k < 40; k++) {
        if (lo >= hi) break;
        int mid = (lo + hi) / 2;
        if (pks(pk, off + mid + 1) <= x) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

// The collision shape of particle p: its picked object's when every pick object has one, else the only one (0).
KFN int pkc_shape(PK_ARG, int p) { return pks_int(pk, PKS_COL_SHAPES) > 1 ? pk_pick(pk, p) : 0; }

// --- Birth -----------------------------------------------------------------------------------------------------------
KFN float pk_birth_time(PK_ARG, int p) {
    int n = pks_int(pk, PKS_COUNT);
    float start = pks(pk, PKS_START), end = pks(pk, PKS_END);
    return start + (end - start) * (KFLOAT(p) / KFLOAT(kmaxi(n, 1)));
}
KFN float pk_lifetime(PK_ARG, int p) {
    kuint seed = KUINT(pks_int(pk, PKS_SEED));
    return pks(pk, PKS_LIFE) * (1.0f - pks(pk, PKS_LIFE_RAND) * pk_rand(seed, p, PKR_LIFE));
}
KFN float pk_size(PK_ARG, int p) {
    kuint seed = KUINT(pks_int(pk, PKS_SEED));
    return pks(pk, PKS_SIZE) * (1.0f - pks(pk, PKS_SIZE_RAND) * pk_rand(seed, p, PKR_SIZE));
}

// Quaternion helpers (w, v)
KSTRUCT(PQuat)
struct PQuat {
    float w;
    vec3 v;
};
KFN PQuat pq(float w, vec3 v) {
    PQuat q;
    q.w = w;
    q.v = v;
    return q;
}
KFN PQuat pq_mul(PQuat a, PQuat b) {
    return pq(a.w * b.w - v3_dot(a.v, b.v), v3_add(v3_add(v3_scale(b.v, a.w), v3_scale(a.v, b.w)), v3_cross(a.v, b.v)));
}
KFN PQuat pq_norm(PQuat q) {
    float l = sqrtf(q.w * q.w + v3_dot(q.v, q.v));
    return l > 1e-12f ? pq(q.w / l, v3_scale(q.v, 1.0f / l)) : pq(1.0f, v3_zero());
}
KFN PQuat pq_axis_angle(vec3 axis, float angle) {
    vec3 a = v3_norm(axis);
    return pq(cosf(angle * 0.5f), v3_scale(a, sinf(angle * 0.5f)));
}
KFN vec3 pq_rotate(PQuat q, vec3 v) {
    vec3 t = v3_scale(v3_cross(q.v, v), 2.0f);
    return v3_add(v3_add(v, v3_scale(t, q.w)), v3_cross(q.v, t));
}
// Rotation taking +X to dir (Blender's vec_to_quat with OB_POSX, OB_POSZ: X along the vector, Z kept up)
KFN PQuat pq_track_x(vec3 dir) {
    vec3 x = v3_norm(dir);
    if (v3_dot(x, x) < 0.5f) return pq(1.0f, v3_zero());
    vec3 up = fabsf(x.z) > 0.999f ? v3(0.0f, 1.0f, 0.0f) : v3(0.0f, 0.0f, 1.0f);
    vec3 y = v3_norm(v3_cross(up, x));
    vec3 z = v3_cross(x, y);
    // matrix [x y z] (columns) to quaternion
    float tr = x.x + y.y + z.z;
    PQuat q;
    if (tr > 0.0f) {
        float s = sqrtf(tr + 1.0f) * 2.0f;
        q = pq(0.25f * s, v3((y.z - z.y) / s, (z.x - x.z) / s, (x.y - y.x) / s));
    } else if (x.x > y.y && x.x > z.z) {
        float s = sqrtf(1.0f + x.x - y.y - z.z) * 2.0f;
        q = pq((y.z - z.y) / s, v3(0.25f * s, (y.x + x.y) / s, (z.x + x.z) / s));
    } else if (y.y > z.z) {
        float s = sqrtf(1.0f + y.y - x.x - z.z) * 2.0f;
        q = pq((z.x - x.z) / s, v3((y.x + x.y) / s, 0.25f * s, (z.y + y.z) / s));
    } else {
        float s = sqrtf(1.0f + z.z - x.x - y.y) * 2.0f;
        q = pq((x.y - y.x) / s, v3((z.x + x.z) / s, (z.y + y.z) / s, 0.25f * s));
    }
    return pq_norm(q);
}

// Where on the emitter particle p starts (object space): position, normal, tangent.
KSTRUCT(PKEmit)
struct PKEmit {
    vec3 co, nor, tan;
};
KFN int pk_cdf_find(PK_ARG, int off, int n, float u) {
    int lo = 0, hi = n - 1;
    for (int k = 0; k < 40; k++) {
        if (lo >= hi) break;
        int mid = (lo + hi) / 2;
        if (pks(pk, off + mid + 1) <= u) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}
KFN PKEmit pk_emit_point(PK_ARG, int p) {
    PKEmit e;
    e.co = v3_zero();
    e.nor = v3(0.0f, 0.0f, 1.0f);
    e.tan = v3(1.0f, 0.0f, 0.0f);
    kuint seed = KUINT(pks_int(pk, PKS_SEED));
    int n = pks_int(pk, PKS_COUNT), flags = pks_int(pk, PKS_FLAGS), from = pks_int(pk, PKS_EMIT_FROM);
    bool emit_random = (flags & PKF_EMIT_RANDOM) != 0;
    bool jit = pks_int(pk, PKS_DISTR) == PK_DISTR_JIT;
    // the stratum of the particle along the emitter (jittered) or a random spot
    int order = jit && emit_random ? pk_permute(p, n, seed) : p;
    float u = jit || !emit_random ? (KFLOAT(order) + pk_rand(seed, p, PKR_POS0)) / KFLOAT(kmaxi(n, 1)) : pk_rand(seed, p, PKR_POS0);
    u = fminf(u, 0.99999994f);
    if (from == PK_FROM_VERT) {
        int nv = pks_int(pk, PKS_EM_VERTS);
        if (nv <= 0) return e;
        int v = kmini(KINT(u * KFLOAT(nv)), nv - 1);
        int b = pks_int(pk, PKS_EM_VERT_OFF) + v * 6;
        e.co = pks3(pk, b);
        e.nor = pks3(pk, b + 3);
        e.tan = v3_norm(v3_cross(v3_dot(e.nor, e.nor) > 0.5f && fabsf(e.nor.z) < 0.999f ? v3(0.0f, 0.0f, 1.0f) : v3(0.0f, 1.0f, 0.0f), e.nor));
        return e;
    }
    if (from == PK_FROM_VOLUME && pks_int(pk, PKS_EM_VOL) > 0) {
        int nvol = pks_int(pk, PKS_EM_VOL);
        int k = kmini(KINT(u * KFLOAT(nvol)), nvol - 1);
        e.co = pks3(pk, pks_int(pk, PKS_EM_VOL_OFF) + k * 3);
        return e;
    }
    int nt = pks_int(pk, PKS_EM_TRIS);
    if (nt <= 0) return e;
    int t;
    float f;
    if ((flags & PKF_EVEN) != 0) {
        int cdf = pks_int(pk, PKS_EM_CDF_OFF);
        t = pk_cdf_find(pk, cdf, nt, u);
        float lo = pks(pk, cdf + t), hi = pks(pk, cdf + t + 1);
        f = hi > lo ? ksaturate((u - lo) / (hi - lo)) : 0.5f;
    } else {
        float x = u * KFLOAT(nt);
        t = kmini(KINT(x), nt - 1);
        f = ksaturate(x - KFLOAT(t));
    }
    // a point in the triangle: the stratum's fraction and a second random number through the square-root mapping
    float r1 = jit ? f : pk_rand(seed, p, PKR_POS1), r2 = pk_rand(seed, p, PKR_POS2);
    float s = sqrtf(r1);
    float a = 1.0f - s, b = s * (1.0f - r2), c = s * r2;
    int tb = pks_int(pk, PKS_EM_TRI_OFF) + t * 18;
    vec3 p0 = pks3(pk, tb), p1 = pks3(pk, tb + 3), p2 = pks3(pk, tb + 6);
    e.co = v3_add(v3_add(v3_scale(p0, a), v3_scale(p1, b)), v3_scale(p2, c));
    e.nor = v3_norm(v3_add(v3_add(v3_scale(pks3(pk, tb + 9), a), v3_scale(pks3(pk, tb + 12), b)), v3_scale(pks3(pk, tb + 15), c)));
    if (v3_dot(e.nor, e.nor) < 0.5f) e.nor = v3_norm(v3_cross(v3_sub(p1, p0), v3_sub(p2, p0)));
    e.tan = v3_norm(v3_sub(p1, p0));
    if (from == PK_FROM_VOLUME) e.co = v3_sub(e.co, v3_scale(e.nor, pks(pk, PKS_EM_SIZE) * 0.5f * pk_rand(seed, p, PKR_POS3)));
    return e;
}

// The state at birth (Blender's psys_get_birth_coords): the emitter between its two matrices at fraction t of the step.
KFN PState pk_birth_state(PK_ARG, int p, float frac) {
    kuint seed = KUINT(pks_int(pk, PKS_SEED));
    PKEmit e = pk_emit_point(pk, p);
    vec3 a = pk_xform_point(pk, PKS_M0, e.co), b = pk_xform_point(pk, PKS_M1, e.co);
    vec3 loc = v3_mix(a, b, frac);
    vec3 nor = v3_norm(v3_mix(pk_xform_dir(pk, PKS_M0, e.nor), pk_xform_dir(pk, PKS_M1, e.nor), frac));
    PState s;
    s.co = loc;
    vec3 vel = v3_zero();
    float step_sec = pks(pk, PKS_STEP_SEC);
    float obfac = pks(pk, PKS_OBFAC);
    if (obfac != 0.0f && step_sec > 0.0f) vel = v3_scale(v3_sub(b, a), obfac / step_sec);
    float normfac = pks(pk, PKS_NORMAL);
    if (normfac != 0.0f) vel = v3_madd(vel, nor, normfac);
    float tanfac = pks(pk, PKS_TANGENT);
    if (tanfac != 0.0f) {
        // the tangent turned around the normal by the phase (Blender's vtan/utan with phase)
        float ph = K_PI * pks(pk, PKS_TAN_PHASE);
        vec3 t1 = v3_norm(pk_xform_dir(pk, PKS_M1, e.tan));
        vec3 t2 = v3_cross(nor, t1);
        vec3 vt = v3_add(v3_scale(t1, -cosf(ph)), v3_scale(t2, -sinf(ph)));
        vt = v3_norm(v3_sub(vt, v3_scale(nor, v3_dot(vt, nor))));
        vel = v3_madd(vel, vt, tanfac);
    }
    for (int k = 0; k < 3; k++) {
        float f = pks(pk, PKS_OBJ_ALIGN + k);
        if (f != 0.0f) vel = v3_madd(vel, v3_norm(pk_matrix_axis(pk, PKS_M1, k)), f);
    }
    float randfac = pks(pk, PKS_RANDFAC);
    vec3 r_vel = v3_zero();
    if (randfac != 0.0f || pks_int(pk, PKS_PHYS) == PK_PHYS_BOIDS) {
        r_vel = v3(2.0f * (pk_rand(seed, p, PKR_VEL) - 0.5f), 2.0f * (pk_rand(seed, p, PKR_VEL + 1) - 0.5f),
                   2.0f * (pk_rand(seed, p, PKR_VEL + 2) - 0.5f));
        r_vel = v3_norm(pk_xform_dir(pk, PKS_M1, r_vel));
        vel = v3_madd(vel, r_vel, randfac);
    }
    if (pks_int(pk, PKS_PHYS) == PK_PHYS_BOIDS) vel = v3_scale(nor, 0.0f); // boids start still (they choose)
    s.vel = vel;
    s.die = pk_birth_time(pk, p) + pk_lifetime(pk, p);
    // rotation
    s.qw = 1.0f;
    s.qv = v3_zero();
    s.ave = v3_zero();
    int flags = pks_int(pk, PKS_FLAGS);
    if ((flags & PKF_ROTATIONS) != 0) {
        int mode = pks_int(pk, PKS_ROT_MODE);
        vec3 rv = v3(1.0f, 0.0f, 0.0f);
        if (mode == PK_ROT_NOR) rv = nor;
        else if (mode == PK_ROT_VEL) rv = v3_dot(vel, vel) > 0.0f ? vel : nor;
        else if (mode >= PK_ROT_GLOB_X && mode <= PK_ROT_GLOB_Z) rv = mode == PK_ROT_GLOB_X ? v3(1.0f, 0.0f, 0.0f) : (mode == PK_ROT_GLOB_Y ? v3(0.0f, 1.0f, 0.0f) : v3(0.0f, 0.0f, 1.0f));
        else if (mode >= PK_ROT_OB_X) rv = pk_matrix_axis(pk, PKS_M1, mode - PK_ROT_OB_X);
        PQuat q = mode == PK_ROT_NONE ? pq(1.0f, v3_zero()) : pq_track_x(rv);
        float rr = pks(pk, PKS_ROT_RAND);
        if (rr != 0.0f) {
            PQuat r = pq_norm(pq(2.0f * (pk_rand(seed, p, PKR_ROT) - 0.5f),
                                 v3(2.0f * (pk_rand(seed, p, PKR_ROT + 1) - 0.5f), 2.0f * (pk_rand(seed, p, PKR_ROT + 2) - 0.5f),
                                    2.0f * (pk_rand(seed, p, PKR_ROT + 3) - 0.5f))));
            // normalized linear blend toward the random rotation (Blender's interp_qt_qtqt)
            if (q.w * r.w + v3_dot(q.v, r.v) < 0.0f) r = pq(-r.w, v3_neg(r.v));
            q = pq_norm(pq(kmix(q.w, r.w, rr), v3_mix(q.v, r.v, rr)));
        }
        float phase = pks(pk, PKS_PHASE) + pks(pk, PKS_PHASE_RAND) * pk_rand(seed, p, PKR_PHASE);
        q = pq_mul(q, pq_axis_angle(v3(1.0f, 0.0f, 0.0f), phase * K_PI));
        s.qw = q.w;
        s.qv = q.v;
        int am = pks_int(pk, PKS_AVE_MODE);
        vec3 av = v3_zero();
        if (am == PK_AVE_VELOCITY) av = vel;
        else if (am == PK_AVE_HORIZONTAL) av = v3_cross(vel, v3(0.0f, 0.0f, 1.0f));
        else if (am == PK_AVE_VERTICAL) av = v3_cross(v3_cross(vel, v3(0.0f, 0.0f, 1.0f)), vel);
        else if (am == PK_AVE_GLOBAL_X) av = v3(1.0f, 0.0f, 0.0f);
        else if (am == PK_AVE_GLOBAL_Y) av = v3(0.0f, 1.0f, 0.0f);
        else if (am == PK_AVE_GLOBAL_Z) av = v3(0.0f, 0.0f, 1.0f);
        else if (am == PK_AVE_RAND)
            av = pk_xform_dir(pk, PKS_M1, v3(2.0f * (pk_rand(seed, p, PKR_AVE) - 0.5f), 2.0f * (pk_rand(seed, p, PKR_AVE + 1) - 0.5f),
                                            2.0f * (pk_rand(seed, p, PKR_AVE + 2) - 0.5f)));
        s.ave = v3_scale(v3_norm(av), pks(pk, PKS_AVE_FAC));
    }
    return s;
}

// --- Noise -------------------------------------------------------------------------------------------------------------
// Gradient (Perlin) noise with its analytic derivatives, gradients from a hash of the lattice point (no table: the same
// numbers on both sides). Returns (value, d/dx, d/dy, d/dz) in a struct; value about -1..1.
KSTRUCT(PNoise)
struct PNoise {
    float v;
    vec3 d;
};
KFN vec3 pk_grad(int ix, int iy, int iz, kuint seed) {
    // one hash per lattice point (spatial-hash primes), a corner direction of the cube from three of its bits
    kuint h = hash_u32((KUINT(ix) * 73856093u) ^ (KUINT(iy) * 19349663u) ^ (KUINT(iz) * 83492791u) ^ seed);
    return v3(KFLOAT(h & 1u) * 2.0f - 1.0f, KFLOAT((h >> 1u) & 1u) * 2.0f - 1.0f, KFLOAT((h >> 2u) & 1u) * 2.0f - 1.0f);
}
KFN PNoise pk_noise_d(vec3 p, kuint seed) {
    float fx = floorf(p.x), fy = floorf(p.y), fz = floorf(p.z);
    int ix = KINT(fx), iy = KINT(fy), iz = KINT(fz);
    vec3 f = v3(p.x - fx, p.y - fy, p.z - fz);
    // quintic fade and its derivative
    vec3 u = v3(f.x * f.x * f.x * (f.x * (f.x * 6.0f - 15.0f) + 10.0f), f.y * f.y * f.y * (f.y * (f.y * 6.0f - 15.0f) + 10.0f),
                f.z * f.z * f.z * (f.z * (f.z * 6.0f - 15.0f) + 10.0f));
    vec3 du = v3(30.0f * f.x * f.x * (f.x * (f.x - 2.0f) + 1.0f), 30.0f * f.y * f.y * (f.y * (f.y - 2.0f) + 1.0f),
                 30.0f * f.z * f.z * (f.z * (f.z - 2.0f) + 1.0f));
    vec3 g000 = pk_grad(ix, iy, iz, seed), g100 = pk_grad(ix + 1, iy, iz, seed), g010 = pk_grad(ix, iy + 1, iz, seed);
    vec3 g110 = pk_grad(ix + 1, iy + 1, iz, seed), g001 = pk_grad(ix, iy, iz + 1, seed), g101 = pk_grad(ix + 1, iy, iz + 1, seed);
    vec3 g011 = pk_grad(ix, iy + 1, iz + 1, seed), g111 = pk_grad(ix + 1, iy + 1, iz + 1, seed);
    float v000 = v3_dot(g000, f), v100 = v3_dot(g100, v3(f.x - 1.0f, f.y, f.z)), v010 = v3_dot(g010, v3(f.x, f.y - 1.0f, f.z));
    float v110 = v3_dot(g110, v3(f.x - 1.0f, f.y - 1.0f, f.z)), v001 = v3_dot(g001, v3(f.x, f.y, f.z - 1.0f));
    float v101 = v3_dot(g101, v3(f.x - 1.0f, f.y, f.z - 1.0f)), v011 = v3_dot(g011, v3(f.x, f.y - 1.0f, f.z - 1.0f));
    float v111 = v3_dot(g111, v3(f.x - 1.0f, f.y - 1.0f, f.z - 1.0f));
    float k0 = v000, k1 = v100 - v000, k2 = v010 - v000, k3 = v001 - v000, k4 = v000 - v100 - v010 + v110;
    float k5 = v000 - v010 - v001 + v011, k6 = v000 - v100 - v001 + v101, k7 = -v000 + v100 + v010 - v110 + v001 - v101 - v011 + v111;
    vec3 g0 = g000, g1 = v3_sub(g100, g000), g2 = v3_sub(g010, g000), g3 = v3_sub(g001, g000);
    vec3 g4 = v3_add(v3_sub(v3_sub(g000, g100), g010), g110), g5 = v3_add(v3_sub(v3_sub(g000, g010), g001), g011);
    vec3 g6 = v3_add(v3_sub(v3_sub(g000, g100), g001), g101);
    vec3 g7 = v3_add(v3_sub(v3_add(v3_sub(v3_add(v3_sub(v3_add(v3_neg(g000), g100), g010), g110), g001), g101), g011), g111);
    PNoise n;
    n.v = k0 + k1 * u.x + k2 * u.y + k3 * u.z + k4 * u.x * u.y + k5 * u.y * u.z + k6 * u.z * u.x + k7 * u.x * u.y * u.z;
    vec3 gsum = v3_add(v3_add(v3_add(g0, v3_scale(g1, u.x)), v3_add(v3_scale(g2, u.y), v3_scale(g3, u.z))),
                       v3_add(v3_add(v3_scale(g4, u.x * u.y), v3_scale(g5, u.y * u.z)), v3_add(v3_scale(g6, u.z * u.x), v3_scale(g7, u.x * u.y * u.z))));
    vec3 dk = v3(du.x * (k1 + k4 * u.y + k6 * u.z + k7 * u.y * u.z), du.y * (k2 + k5 * u.z + k4 * u.x + k7 * u.z * u.x),
                 du.z * (k3 + k6 * u.x + k5 * u.y + k7 * u.x * u.y));
    n.d = v3_add(gsum, dk);
    return n;
}
// Turbulence in 0..1 (three octaves, like Blender's BLI_noise_generic_turbulence(size, x, y, z, 2, false, ...))
KFN float pk_turbulence(vec3 p, float size, kuint seed) {
    float s = size != 0.0f ? 1.0f / size : 1.0f;
    vec3 q = v3_scale(p, s);
    float sum = 0.0f, amp = 1.0f, fsc = 1.0f;
    for (int k = 0; k <= 2; k++) {
        sum += amp * (0.5f + 0.5f * pk_noise_d(v3_scale(q, fsc), seed).v);
        amp *= 0.5f;
        fsc *= 2.0f;
    }
    return sum * (1.0f / 1.75f);
}
// Curl of three noise potentials: a divergence-free swirl (Bridson's curl noise), octaves summed.
KFN vec3 pk_curl_noise(vec3 p, float scale, int octaves, kuint seed) {
    vec3 c = v3_zero();
    float amp = 1.0f, fsc = 1.0f / fmaxf(scale, 1e-4f);
    for (int k = 0; k < 6; k++) {
        if (k >= octaves) break;
        vec3 q = v3_scale(p, fsc);
        PNoise a = pk_noise_d(q, seed), b = pk_noise_d(v3_add(q, v3(31.416f, 47.853f, 12.793f)), hash_u32(seed + 1u));
        PNoise d = pk_noise_d(v3_add(q, v3(-19.1f, 7.31f, 61.07f)), hash_u32(seed + 2u));
        c = v3_add(c, v3_scale(v3(d.d.y - b.d.z, a.d.z - d.d.x, b.d.x - a.d.y), amp));
        amp *= 0.5f;
        fsc *= 2.0f;
    }
    return c;
}

// --- Force fields (effect.cc) ------------------------------------------------------------------------------------------
KFN float pk_falloff_func(float fac, bool usemin, float mindist, bool usemax, float maxdist, float power) {
    if (usemax && fac > maxdist) return 0.0f;
    if (usemin && fac < mindist) return 1.0f;
    if (!usemin) mindist = 0.0f;
    return powf(1.0f + fac - mindist, -power);
}
// Blender's wind_func: the strength noise, with a hash in place of its RNG stream.
KFN float pk_wind_func(kuint h, float strength) {
    int random = KINT((hash_u32(h) + 1u) % 128u);
    float force = u32_to_unit(hash_u32(h + 77u)) + 1.0f;
    float sign = KFLOAT(random) > 64.0f ? 1.0f : -1.0f;
    return sign * (KFLOAT(random) / force) * strength / 128.0f;
}

// Force of every field of the world buffer on a point (BKE_effectors_apply for one particle): position P, velocity V
// (m/s), size, charge, the particle's index and the step (noise).
KFN vec3 pk_effectors(PK_ARG, vec3 P, vec3 V, float psize, float charge, int p, int step) {
    vec3 total = v3_zero();
    int ne = pkw_int(pk, PKW_EFF_COUNT), off = pkw_int(pk, PKW_EFF_OFF);
    for (int i = 0; i < ne; i++) {
        int b = off + i * PKE_SIZE;
        int type = pkw_int(pk, b + PKE_TYPE), shape = pkw_int(pk, b + PKE_SHAPE), flags = pkw_int(pk, b + PKE_FLAGS);
        float wt = pks(pk, PKS_WEIGHTS) * pks(pk, PKS_WEIGHTS + type);
        if (wt == 0.0f) continue;
        vec3 obloc = pkw3(pk, b + PKE_LOC), nor = pkw3(pk, b + PKE_NOR);
        // get_effector_data: the effector's point for this particle
        vec3 loc = obloc;
        if (shape == PK_SHAPE_PLANE || shape == PK_SHAPE_LINE) {
            vec3 temp = v3_sub(P, obloc);
            vec3 translate = v3_scale(nor, v3_dot(temp, nor));
            if (type == PK_FIELD_VORTEX || shape == PK_SHAPE_LINE) loc = v3_add(obloc, translate);
            else loc = v3_sub(P, translate);
        }
        vec3 vtp = v3_sub(P, loc);
        float distance = v3_len(vtp);
        float fsize = pkw(pk, b + PKE_FSIZE);
        if (type == PK_FIELD_HARMONIC && fsize != 0.0f && distance > 0.0f) vtp = v3_scale(vtp, (distance - fsize) / distance);
        vec3 vtp2 = v3_sub(P, obloc);
        // effector_falloff
        float falloff = wt;
        float fac = v3_dot(nor, vtp2);
        int zdir = pkw_int(pk, b + PKE_ZDIR);
        if ((zdir == PK_ZDIR_POS && fac < 0.0f) || (zdir == PK_ZDIR_NEG && fac > 0.0f)) continue;
        int ft = pkw_int(pk, b + PKE_FALLOFF);
        bool usemin = (flags & PKE_USEMIN) != 0, usemax = (flags & PKE_USEMAX) != 0;
        float power = pkw(pk, b + PKE_POWER), mind = pkw(pk, b + PKE_MINDIST), maxd = pkw(pk, b + PKE_MAXDIST);
        if (ft == PK_FALL_SPHERE) {
            falloff *= pk_falloff_func(distance, usemin, mind, usemax, maxd, power);
        } else {
            falloff *= pk_falloff_func(fabsf(fac), usemin, mind, usemax, maxd, power);
            if (falloff != 0.0f) {
                float r_fac = ft == PK_FALL_TUBE ? v3_len(v3_sub(vtp2, v3_scale(nor, fac)))
                                                 : ksafe_acos(fac / fmaxf(v3_len(vtp2), 1e-20f)) * (180.0f / K_PI);
                falloff *= pk_falloff_func(r_fac, (flags & PKE_USEMINR) != 0, pkw(pk, b + PKE_MINRAD), (flags & PKE_USEMAXR) != 0,
                                           pkw(pk, b + PKE_MAXRAD), pkw(pk, b + PKE_POWER_R));
            }
        }
        if (falloff <= 0.0f) continue;
        // do_physical_effector
        float strength = pkw(pk, b + PKE_STRENGTH), damp = pkw(pk, b + PKE_DAMP), noise = pkw(pk, b + PKE_NOISE);
        if (noise > 0.0f) {
            kuint h = hash_combine(hash_combine(KUINT(pkw_int(pk, b + PKE_SEED)), KUINT(p)), KUINT(step) * 2654435761u + KUINT(i));
            strength += pk_wind_func(h, noise);
            if (type == PK_FIELD_HARMONIC || type == PK_FIELD_DRAG) damp += pk_wind_func(h ^ 0x5bd1e995u, noise);
        }
        vec3 force = vtp;
        vec3 temp;
        if (type == PK_FIELD_WIND) {
            force = v3_scale(nor, strength * falloff);
        } else if (type == PK_FIELD_FORCE) {
            force = v3_norm(force);
            if ((flags & PKE_GRAVITATION) != 0) strength = distance < 1.1920929e-7f ? 0.0f : strength / (distance * distance);
            force = v3_scale(force, strength * falloff);
        } else if (type == PK_FIELD_VORTEX) {
            if (shape == PK_SHAPE_POINT) {
                force = v3_scale(v3_norm(v3_cross(nor, vtp)), strength * distance * falloff);
            } else {
                temp = v3_scale(v3_cross(nor, vtp2), strength * falloff);
                force = v3_scale(v3_cross(nor, temp), strength * falloff);
                temp = v3_sub(temp, V);
                force = v3_add(force, temp);
            }
        } else if (type == PK_FIELD_MAGNET) {
            temp = shape == PK_SHAPE_POINT || shape == PK_SHAPE_LINE ? v3_cross(nor, vtp) : nor;
            temp = v3_scale(v3_norm(temp), strength * falloff);
            force = v3_cross(V, temp);
        } else if (type == PK_FIELD_HARMONIC) {
            force = v3_add(v3_scale(force, -strength * falloff), v3_scale(V, -damp * 2.0f * sqrtf(fabsf(strength))));
        } else if (type == PK_FIELD_CHARGE) {
            force = v3_scale(force, charge * strength * falloff);
        } else if (type == PK_FIELD_LENNARDJ) {
            float lf = powf(psize / fmaxf(distance, 1e-20f), 6.0f);
            lf = -lf * (1.0f - lf) / fmaxf(distance, 1e-20f);
            force = v3_scale(force, strength * fminf(lf, 2.0f));
        } else if (type == PK_FIELD_TURBULENCE) {
            vec3 tp = (flags & PKE_GLOBAL_CO) != 0 ? P : v3_add(vtp2, nor);
            kuint ts = KUINT(pkw_int(pk, b + PKE_SEED));
            force = v3(-1.0f + 2.0f * pk_turbulence(v3(tp.x, tp.y, tp.z), fsize, ts),
                       -1.0f + 2.0f * pk_turbulence(v3(tp.y, tp.z, tp.x), fsize, ts),
                       -1.0f + 2.0f * pk_turbulence(v3(tp.z, tp.x, tp.y), fsize, ts));
            force = v3_scale(force, strength * falloff);
        } else if (type == PK_FIELD_DRAG) {
            float vl = v3_len(V);
            force = vl > 0.0f ? v3_scale(V, 1.0f / vl) : v3_zero();
            strength = fminf(strength, 2.0f);
            damp = fminf(damp, 2.0f);
            force = v3_scale(force, -falloff * vl * (strength * vl + damp));
        } else {
            continue;
        }
        if ((flags & PKE_DO_LOCATION) != 0) {
            total = v3_add(total, force);
            float flow = pkw(pk, b + PKE_FLOW);
            if (type != PK_FIELD_HARMONIC && type != PK_FIELD_DRAG && flow != 0.0f) total = v3_madd(total, V, -flow * falloff);
        }
    }
    return total;
}

// --- Modules (local forces) ------------------------------------------------------------------------------------------
KFN vec3 pk_module_forces(PK_ARG, vec3 P, vec3 V, int p, float tsec) {
    vec3 f = v3_zero();
    int nm = pks_int(pk, PKS_MOD_COUNT), off = pks_int(pk, PKS_MOD_OFF);
    for (int i = 0; i < nm; i++) {
        int b = off + i * PK_MOD_SIZE;
        int type = pks_int(pk, b + PKM_TYPE);
        int q = b + PKM_P;
        if (type == PK_MOD_TURBULENCE) {
            float strength = pks(pk, q), scale = pks(pk, q + 1), speed = pks(pk, q + 2);
            int oct = kmaxi(KINT(pks(pk, q + 3)), 1);
            kuint seed = KUINT(KINT(pks(pk, q + 4)));
            vec3 at = v3_add(P, v3(0.0f, 0.0f, -speed * tsec));
            f = v3_madd(f, pk_curl_noise(at, scale, oct, seed), strength);
        } else if (type == PK_MOD_VORTEX) {
            vec3 axis = v3_norm(pk_xform_dir(pk, PKS_M1, pks3(pk, q + 2)));
            vec3 c = pk_xform_point(pk, PKS_M1, pks3(pk, q + 5));
            vec3 r = v3_sub(P, c);
            r = v3_sub(r, v3_scale(axis, v3_dot(r, axis)));
            float rl = v3_len(r);
            if (rl > 1e-6f) {
                f = v3_madd(f, v3_norm(v3_cross(axis, r)), pks(pk, q));
                f = v3_madd(f, v3_scale(r, 1.0f / rl), -pks(pk, q + 1));
            }
        } else if (type == PK_MOD_ATTRACTOR) {
            vec3 c = pk_xform_point(pk, PKS_M1, pks3(pk, q + 3));
            vec3 d = v3_sub(c, P);
            float dl = v3_len(d), radius = pks(pk, q + 1);
            if (dl > 1e-6f && (radius <= 0.0f || dl < radius)) {
                float w = radius > 0.0f ? 1.0f - dl / radius : 1.0f;
                f = v3_madd(f, v3_scale(d, 1.0f / dl), pks(pk, q) * w);
            }
        } else if (type == PK_MOD_WIND) {
            vec3 dir = v3_norm(pks3(pk, q + 1));
            float gust = pks(pk, q + 4);
            float g = gust != 0.0f ? 1.0f + gust * pk_noise_d(v3_add(v3_scale(P, 1.0f / fmaxf(pks(pk, q + 5), 1e-3f)), v3(tsec, tsec * 0.7f, 0.0f)), 7u).v : 1.0f;
            vec3 rel = v3_sub(v3_scale(dir, pks(pk, q) * g), V); // drags the particle toward the wind's speed
            f = v3_add(f, rel);
        } else if (type == PK_MOD_DRAG) {
            float vl = v3_len(V);
            f = v3_madd(f, V, -(pks(pk, q) + pks(pk, q + 1) * vl));
        }
    }
    return f;
}

// --- Colliders ---------------------------------------------------------------------------------------------------------
KSTRUCT(PKHit)
struct PKHit {
    bool hit;
    float t;      // fraction of the segment
    vec3 n;       // the triangle's normal, toward the side the particle came from
    int collider;
    int tri;
};
// Closest triangle crossed by the segment a -> b (a sphere of radius r: the triangles' planes moved toward a by r).
KFN PKHit pk_collide_segment(PK_ARG, vec3 a, vec3 b, float r, int skip_collider) {
    PKHit h;
    h.hit = false;
    h.t = 2.0f;
    h.n = v3_zero();
    h.collider = -1;
    h.tri = -1;
    int nn = pkw_int(pk, PKW_NODE_COUNT);
    if (nn <= 0) return h;
    int noff = pkw_int(pk, PKW_NODE_OFF), toff = pkw_int(pk, PKW_TRI_OFF), coff = pkw_int(pk, PKW_COL_OFF);
    vec3 d = v3_sub(b, a);
    vec3 inv = v3(1.0f / (fabsf(d.x) > 1e-20f ? d.x : 1e-20f), 1.0f / (fabsf(d.y) > 1e-20f ? d.y : 1e-20f), 1.0f / (fabsf(d.z) > 1e-20f ? d.z : 1e-20f));
    int stack[48];
    int sp = 0;
    stack[sp++] = 0;
    for (int guard = 0; guard < 1000000; guard++) {
        if (sp == 0) break;
        int ni = stack[--sp];
        int nb = noff + ni * PKN_SIZE;
        vec3 bmin = v3_sub(pkw3(pk, nb), v3_splat(r)), bmax = v3_add(pkw3(pk, nb + 3), v3_splat(r));
        vec3 t0 = v3_mul(v3_sub(bmin, a), inv), t1 = v3_mul(v3_sub(bmax, a), inv);
        vec3 tn = v3_min(t0, t1), tf = v3_max(t0, t1);
        float tenter = fmaxf(fmaxf(tn.x, tn.y), fmaxf(tn.z, 0.0f)), texit = fminf(fminf(tf.x, tf.y), fminf(tf.z, h.t));
        if (tenter > texit) continue;
        int first = pkw_int(pk, nb + 6), count = pkw_int(pk, nb + 7);
        if (count == 0) {
            if (sp < 46) {
                stack[sp++] = first;
                stack[sp++] = first + 1;
            }
            continue;
        }
        for (int k = 0; k < count; k++) {
            int tb = toff + (first + k) * PKT_SIZE;
            int col = pkw_int(pk, tb + 9);
            if (col == skip_collider) continue;
            vec3 p0 = pkw3(pk, tb), p1 = pkw3(pk, tb + 3), p2 = pkw3(pk, tb + 6);
            vec3 n = v3_cross(v3_sub(p1, p0), v3_sub(p2, p0));
            float nl = v3_len(n);
            if (nl <= 0.0f) continue;
            n = v3_scale(n, 1.0f / nl);
            float da = v3_dot(v3_sub(a, p0), n);
            float side = da >= 0.0f ? 1.0f : -1.0f;
            if (side < 0.0f && (pkw_int(pk, coff + col * PKC_SIZE + 6) & PKC_CULL) != 0) continue;
            float d0 = da * side - r, d1 = v3_dot(v3_sub(b, p0), n) * side - r;
            if (d1 >= 0.0f || d0 < -r) continue; // ends in front, or already behind the far side
            float t = d0 <= 0.0f ? 0.0f : d0 / (d0 - d1);
            if (t >= h.t) continue;
            // the crossing point inside the triangle (on its plane)
            vec3 x = v3_sub(v3_madd(a, d, t), v3_scale(n, side * r));
            vec3 c0 = v3_cross(v3_sub(p1, p0), v3_sub(x, p0)), c1 = v3_cross(v3_sub(p2, p1), v3_sub(x, p1)), c2 = v3_cross(v3_sub(p0, p2), v3_sub(x, p2));
            float e = -1e-6f * nl;
            if (v3_dot(c0, n) < e || v3_dot(c1, n) < e || v3_dot(c2, n) < e) continue;
            h.hit = true;
            h.t = t;
            h.n = v3_scale(n, side);
            h.collider = col;
            h.tri = first + k;
        }
    }
    return h;
}

// --- One step ----------------------------------------------------------------------------------------------------------
// mods: the modules' force, evaluated once at the start of the step (explicit: the curl noise is the costly part)
KFN vec3 pk_accel(PK_ARG, vec3 P, vec3 V, float psize, float mass, int p, int step, vec3 mods) {
    kuint seed = KUINT(pks_int(pk, PKS_SEED));
    vec3 force = pk_effectors(pk, P, V, psize, pks(pk, PKS_CHARGE), p, step);
    force = v3_add(force, mods);
    float drag = pks(pk, PKS_DRAG);
    if (drag != 0.0f) force = v3_madd(force, V, -drag * psize * psize * v3_len(V));
    float brown = pks(pk, PKS_BROWN);
    if (brown != 0.0f)
        force = v3_add(force, v3_scale(v3(pk_rand_step(seed, p, PKR_BROWN, step) - 0.5f, pk_rand_step(seed, p, PKR_BROWN + 1, step) - 0.5f,
                                          pk_rand_step(seed, p, PKR_BROWN + 2, step) - 0.5f), brown));
    return v3_add(v3_scale(force, 1.0f / mass), pks3(pk, PKS_GRAVITY));
}

// Collisions of the move from s0 to s (Blender's collision_check / collision_response). t0, t1: frames of the move.
KFN PState pk_collide(PK_ARG, int p, PState s0, PState s, float t0, float t1, float psize, int step) {
    float total = (t1 - t0) * pks(pk, PKS_TIMESTEP);
    if (total <= 0.0f) return s;
    kuint seed = KUINT(pks_int(pk, PKS_SEED));
    int flags = pks_int(pk, PKS_FLAGS);
    float radius = (flags & PKF_SIZE_DEFL) != 0 || pks_int(pk, PKS_PHYS) == PK_PHYS_BOIDS ? psize : PK_COLLISION_MIN_RADIUS;
    int cflags = pks_int(pk, PKS_COL_FLAGS);
    if ((cflags & PKCF_SELF) != 0) { // colliding particles meet the meshes with their own size: the sphere, or the shape's
        float cr = pks(pk, PKS_COL_RADIUS); // equal-volume radius (PKCS entry's 4th float)
        radius = (cflags & PKCF_SHAPE) != 0 ? pks(pk, pks_int(pk, PKS_COL_SHAPE_OFF) + pkc_shape(pk, p) * PKCS_SIZE + 3) * psize
                                            : (cr > 0.0f ? cr : psize * pks(pk, PKS_COL_RFAC));
    }
    vec3 acc = v3_scale(v3_sub(s.vel, s0.vel), 1.0f / total);
    vec3 co1 = s0.co, co2 = s.co, ve1 = s0.vel;
    float f0 = 0.0f;
    int skip = -1;
    int coff = pkw_int(pk, PKW_COL_OFF);
    for (int k = 0; k < PK_MAX_COLLISIONS; k++) {
        PKHit h = pk_collide_segment(pk, co1, co2, radius, skip);
        if (!h.hit) return s;
        int cb = coff + h.collider * PKC_SIZE;
        float x = h.t;
        float f = f0 + x * (1.0f - f0);
        float dt1 = (f - f0) * total, dt2 = (1.0f - f) * total;
        bool through = pk_rand_step(seed, p, PKR_COLLIDE + 3 * k, step) < pkw(pk, cb + 4);
        vec3 co = v3_mix(co1, co2, x);
        if (!through && ((flags & PKF_DIE_ON_COL) != 0 || (pkw_int(pk, cb + 6) & PKC_KILL) != 0)) {
            s.die = t0 + (t1 - t0) * f;
            s.co = co;
            s.vel = v3_mix(s0.vel, s.vel, f);
            return s;
        }
        if (through) {
            skip = h.collider;
            co1 = co;
            f0 = f;
            continue;
        }
        float damp = ksaturate(pkw(pk, cb) + pkw(pk, cb + 1) * 2.0f * (pk_rand_step(seed, p, PKR_COLLIDE + 3 * k + 1, step) - 0.5f));
        float frict = ksaturate(pkw(pk, cb + 2) + pkw(pk, cb + 3) * 2.0f * (pk_rand_step(seed, p, PKR_COLLIDE + 3 * k + 2, step) - 0.5f));
        float stick = pkw(pk, cb + 5);
        vec3 v0 = v3_madd(ve1, acc, dt1);
        float v0_dot = v3_dot(h.n, v0);
        vec3 v0_tan = v3_madd(v0, h.n, -v0_dot);
        if (frict > 0.0f) v0_tan = v3_scale(v0_tan, 1.0f - frict);
        if (v0_dot < 0.0f) v0_dot = fminf(v0_dot + stick, 0.0f);
        v0_dot *= 1.0f - damp;
        vec3 v0_nor = v0_dot > 0.0f ? v3_scale(h.n, v0_dot) : v3_scale(h.n, -v0_dot);
        v0 = v3_add(v0_nor, v0_tan);
        // keep it on its side of the surface
        int tb = pkw_int(pk, PKW_TRI_OFF) + h.tri * PKT_SIZE;
        vec3 tp0 = pkw3(pk, tb);
        float dist = v3_dot(v3_sub(co, tp0), h.n);
        if (dist < radius + PK_COLLISION_MIN_DISTANCE) co = v3_madd(co, h.n, radius + PK_COLLISION_MIN_DISTANCE - dist);
        s.co = v3_add(v3_madd(co, v0, dt2), v3_scale(acc, 0.5f * dt2 * dt2));
        s.vel = v3_madd(v0, acc, dt2);
        dist = v3_dot(v3_sub(s.co, tp0), h.n);
        if (dist < radius + PK_COLLISION_MIN_DISTANCE) s.co = v3_madd(s.co, h.n, radius + PK_COLLISION_MIN_DISTANCE - dist);
        float dv = v3_dot(h.n, s.vel);
        if (dv < 0.0f) s.vel = v3_madd(s.vel, h.n, -dv);
        s.vel = v3_madd(s.vel, h.n, -stick);
        co1 = co;
        co2 = s.co;
        ve1 = v0;
        f0 = f;
    }
    return s;
}

// The modules that act after the move: speed limit, ground plane, kill box.
KFN PState pk_module_post(PK_ARG, PState s, float t1, float psize) {
    int nm = pks_int(pk, PKS_MOD_COUNT), off = pks_int(pk, PKS_MOD_OFF);
    for (int i = 0; i < nm; i++) {
        int b = off + i * PK_MOD_SIZE;
        int type = pks_int(pk, b + PKM_TYPE);
        int q = b + PKM_P;
        if (type == PK_MOD_SPEED_LIMIT) {
            float vl = v3_len(s.vel), mx = pks(pk, q), mn = pks(pk, q + 1);
            if (mx > 0.0f && vl > mx) s.vel = v3_scale(s.vel, mx / vl);
            else if (mn > 0.0f && vl > 1e-9f && vl < mn) s.vel = v3_scale(s.vel, mn / vl);
        } else if (type == PK_MOD_GROUND) {
            float hgt = pks(pk, q) + psize * 0.0f;
            if (s.co.z < hgt) {
                if (pks(pk, q + 3) != 0.0f) {
                    s.die = fminf(s.die, t1);
                } else {
                    s.co.z = hgt + (hgt - s.co.z) * pks(pk, q + 1);
                    if (s.vel.z < 0.0f) s.vel.z = -s.vel.z * pks(pk, q + 1);
                    float fr = 1.0f - ksaturate(pks(pk, q + 2));
                    s.vel.x *= fr;
                    s.vel.y *= fr;
                }
            }
        } else if (type == PK_MOD_KILL_BOX) {
            vec3 mn = pks3(pk, q + 1), mx = pks3(pk, q + 4);
            bool inside = s.co.x >= mn.x && s.co.y >= mn.y && s.co.z >= mn.z && s.co.x <= mx.x && s.co.y <= mx.y && s.co.z <= mx.z;
            if (inside == (pks(pk, q) != 0.0f)) s.die = fminf(s.die, t1);
        }
    }
    return s;
}

// One particle from frame t0 to t1 (one substep): birth, integration, collisions, rotation, death. s: its state at t0
// (anything for an unborn particle). Boids are moved by particles.c (they read their neighbors).
KFN PState pk_step(PK_ARG, int p, PState s, float t0, float t1, int step) {
    float birth = pk_birth_time(pk, p);
    if (birth > t1) return s;                    // unborn
    float tstart = t0;
    if (birth > t0) {                            // born during the step
        float span = t1 - t0;
        s = pk_birth_state(pk, p, span > 0.0f ? (birth - t0) / span : 1.0f);
        tstart = birth;
    }
    if (s.die <= tstart) return s;               // dead
    int phys = pks_int(pk, PKS_PHYS);
    if (phys == PK_PHYS_NONE) {                  // follows the emitter
        float die = s.die;
        s = pk_birth_state(pk, p, 1.0f);
        s.die = die;
        return s;
    }
    if (phys != PK_PHYS_NEWTON) return s;
    float tend = fminf(t1, s.die);
    float dt = (tend - tstart) * pks(pk, PKS_TIMESTEP);
    if (dt <= 0.0f) return s;
    float psize = pk_size(pk, p);
    int flags = pks_int(pk, PKS_FLAGS);
    float mass = (flags & PKF_SIZE_MASS) != 0 ? pks(pk, PKS_MASS) * psize : pks(pk, PKS_MASS);
    mass = fmaxf(mass, 1e-6f);
    float tsec = tstart * pks(pk, PKS_TIMESTEP);
    PState s0 = s;
    int integ = pks_int(pk, PKS_INTEGRATOR);
    if (integ == PK_INT_VERLET && birth > t0) integ = PK_INT_EULER; // its first step (Blender)
    vec3 mods = pks_int(pk, PKS_MOD_COUNT) > 0 ? pk_module_forces(pk, s.co, s.vel, p, tsec) : v3_zero();
    vec3 a0 = pk_accel(pk, s.co, s.vel, psize, mass, p, step, mods);
    if (integ == PK_INT_EULER || integ == PK_INT_VERLET) {
        s.co = v3_madd(s0.co, s0.vel, dt);
        s.vel = v3_madd(s0.vel, a0, dt);
        if (integ == PK_INT_VERLET) { // Blender's: velocity first, then position from it
            s.vel = v3_madd(s0.vel, a0, dt);
            s.co = v3_madd(s0.co, s.vel, dt);
        }
    } else if (integ == PK_INT_MIDPOINT) {
        vec3 c1 = v3_madd(s0.co, s0.vel, dt * 0.5f), v1 = v3_madd(s0.vel, a0, dt * 0.5f);
        vec3 a1 = pk_accel(pk, c1, v1, psize, mass, p, step, mods);
        s.co = v3_madd(s0.co, v1, dt);
        s.vel = v3_madd(s0.vel, a1, dt);
    } else {
        vec3 dx0 = v3_scale(s0.vel, dt), dv0 = v3_scale(a0, dt);
        vec3 c1 = v3_madd(s0.co, dx0, 0.5f), v1 = v3_madd(s0.vel, dv0, 0.5f);
        vec3 a1 = pk_accel(pk, c1, v1, psize, mass, p, step, mods);
        vec3 dx1 = v3_scale(v3_madd(s0.vel, dv0, 0.5f), dt), dv1 = v3_scale(a1, dt);
        vec3 c2 = v3_madd(s0.co, dx1, 0.5f), v2 = v3_madd(s0.vel, dv1, 0.5f);
        vec3 a2 = pk_accel(pk, c2, v2, psize, mass, p, step, mods);
        vec3 dx2 = v3_scale(v3_madd(s0.vel, dv1, 0.5f), dt), dv2 = v3_scale(a2, dt);
        vec3 c3 = v3_add(s0.co, dx2), v3v = v3_add(s0.vel, dv2);
        vec3 a3 = pk_accel(pk, c3, v3v, psize, mass, p, step, mods);
        vec3 dx3 = v3_scale(v3_add(s0.vel, dv2), dt), dv3 = v3_scale(a3, dt);
        s.co = v3_add(v3_add(v3_madd(s0.co, dx0, 1.0f / 6.0f), v3_scale(dx1, 1.0f / 3.0f)), v3_add(v3_scale(dx2, 1.0f / 3.0f), v3_scale(dx3, 1.0f / 6.0f)));
        s.vel = v3_add(v3_add(v3_madd(s0.vel, dv0, 1.0f / 6.0f), v3_scale(dv1, 1.0f / 3.0f)), v3_add(v3_scale(dv2, 1.0f / 3.0f), v3_scale(dv3, 1.0f / 6.0f)));
    }
    float damp = pks(pk, PKS_DAMP);
    if (damp != 0.0f) s.vel = v3_scale(s.vel, 1.0f - damp * 25.0f * dt);
    if ((flags & PKF_COLLIDE) != 0) s = pk_collide(pk, p, s0, s, tstart, tend, psize, step);
    s = pk_module_post(pk, s, t1, psize);
    if ((flags & PKF_ROTATIONS) != 0) {
        float w = v3_len(s.ave);
        if (w > 0.0f) {
            PQuat q = pq_mul(pq_axis_angle(s.ave, w * dt), pq(s.qw, s.qv));
            q = pq_norm(q);
            s.qw = q.w;
            s.qv = q.v;
        }
    }
    return s;
}

#endif

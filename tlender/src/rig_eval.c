// Rig evaluation: the dependency graph of drivers, objects and bones, and the constraints' math (Blender's: spaces,
// Child Of, Armature, Transformation, Track To, Locked Track, Limit Distance, Maintain Volume, Action, the copy /
// limit / track family, IK and Spline IK).
//
// Bones are grouped in units: a bone alone, or every bone of the IK and Spline IK chains that share bones (a chain is
// solved at once). Each armature keeps a plan (Armature.rig: units, resolved targets, a local order) that
// armature_update uses on its own; the scene's graph (Scene.rig_rt) orders units, objects and drivers together and
// is rebuilt only when the structure hash changes. Every node keeps a hash of what it reads: a node whose inputs and
// predecessors didn't change is skipped. Nothing is allocated per evaluation.
#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "animprop.h"
#include "material.h"
#include "modifier.h"
#include "nodes.h"
#include "world.h"
#include "i18n.h"
#include "ik_solver.h"
#include "platform.h"
#include "rig.h"
#include "rig_euler.h"
#include "rigphys.h"
#include "scene.h"
#include "track_scene.h"

// ---------------------------------------------------------------------------
// Hashing
// ---------------------------------------------------------------------------

static uint64_t hmix(uint64_t h, uint64_t v) {
    h ^= v;
    h *= 0xff51afd7ed558ccdull;
    return h ^ (h >> 31);
}
static uint64_t hint(uint64_t h, int v) { return hmix(h, (uint64_t)(uint32_t)v); }
static uint64_t hptr(uint64_t h, const void* p) { return hmix(h, (uint64_t)(uintptr_t)p); }
static uint64_t hfloats(uint64_t h, const float* f, int n) {
    for (int i = 0; i < n; i++) {
        uint32_t u;
        memcpy(&u, &f[i], sizeof u);
        h = hmix(h, u);
    }
    return h;
}
static uint64_t hstr(uint64_t h, const char* s) {
    uint64_t w = 0;
    int k = 0;
    for (; *s; s++) {
        w = (w << 8) | (uint8_t)*s;
        if (++k == 8) {
            h = hmix(h, w);
            w = 0;
            k = 0;
        }
    }
    return hmix(h, w ^ 0x5bd1e995u);
}
static uint64_t hbytes(uint64_t h, const void* p, size_t n) {
    const uint8_t* b = p;
    while (n >= 8) {
        uint64_t w;
        memcpy(&w, b, 8);
        h = hmix(h, w);
        b += 8;
        n -= 8;
    }
    uint64_t w = 0;
    for (size_t i = 0; i < n; i++) w = (w << 8) | b[i];
    return hmix(h, w);
}

// ---------------------------------------------------------------------------
// Matrices
// ---------------------------------------------------------------------------

static vec3 mat_col(mat4 m, int c) { return v3(m.m[c * 4], m.m[c * 4 + 1], m.m[c * 4 + 2]); }
static vec3 mat_pos(mat4 m) { return v3(m.m[12], m.m[13], m.m[14]); }
static void set_col(mat4* m, int c, vec3 v) {
    m->m[c * 4] = v.x;
    m->m[c * 4 + 1] = v.y;
    m->m[c * 4 + 2] = v.z;
}
static void set_pos(mat4* m, vec3 p) { set_col(m, 3, p); }

static mat4 inv_or_identity(mat4 m) {
    mat4 inv;
    return mat4_inverse(m, &inv) ? inv : mat4_identity();
}

// The channels as a matrix (Blender's BKE_pchan_to_mat4: a connected bone's location is ignored).
static mat4 chan_matrix(const Bone* b) {
    float q[4];
    memcpy(q, b->quat, sizeof q);
    quat_normalize(q);
    vec3 loc = b->connected && b->parent >= 0 ? v3(0, 0, 0) : b->loc;
    return mat4_mul(mat4_translate(loc), mat4_mul(mat4_from_quat(q), mat4_scale(b->scale)));
}

static mat4 compose_q(vec3 loc, const float q[4], vec3 scale) {
    return mat4_mul(mat4_translate(loc), mat4_mul(mat4_from_quat(q), mat4_scale(scale)));
}

// loc * rot (a rotation in a mat4) * scale, as Blender's loc_rot_size_to_mat4.
static mat4 compose_m(vec3 loc, mat4 rot, vec3 scale) {
    mat4 r = rot;
    for (int c = 0; c < 3; c++) set_col(&r, c, v3_scale(mat_col(rot, c), v3_get(scale, c)));
    set_pos(&r, loc);
    r.m[3] = r.m[7] = r.m[11] = 0.0f;
    r.m[15] = 1.0f;
    return r;
}

static void split_q(mat4 m, vec3* loc, float q[4], vec3* scale) {
    mat4 rot;
    mat4_decompose(m, loc, &rot, scale);
    quat_from_mat4(rot, q);
}

// m0 toward m1 by t: location and scale linearly, rotation along the shorter arc (Blender's interp_m4_m4m4).
// Polar decomposition of a mat4's 3x3 part, M = U * P (U a rotation, P symmetric: the stretch in U's frame), as
// Blender's mat3_polar_decompose: P = sqrt(M^T M) by Jacobi eigenvectors, U = M P^-1, both negated on an axis flip.
// False when M is singular.
static bool polar_decompose(mat4 m, double U[3][3], double P[3][3]) {
    double M[3][3], A[3][3], V[3][3] = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) M[i][j] = m.m[j * 4 + i];
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) A[i][j] = M[0][i] * M[0][j] + M[1][i] * M[1][j] + M[2][i] * M[2][j];
    for (int sweep = 0; sweep < 30; sweep++) {
        double off = fabs(A[0][1]) + fabs(A[0][2]) + fabs(A[1][2]);
        if (off < 1e-30) break;
        for (int p = 0; p < 2; p++)
            for (int q = p + 1; q < 3; q++) {
                if (fabs(A[p][q]) < 1e-300) continue;
                double theta = (A[q][q] - A[p][p]) / (2.0 * A[p][q]);
                double tt = (theta >= 0 ? 1.0 : -1.0) / (fabs(theta) + sqrt(theta * theta + 1.0));
                double c = 1.0 / sqrt(tt * tt + 1.0), s = tt * c;
                for (int k = 0; k < 3; k++) { // A = J^T A J
                    double akp = A[k][p], akq = A[k][q];
                    A[k][p] = c * akp - s * akq;
                    A[k][q] = s * akp + c * akq;
                }
                for (int k = 0; k < 3; k++) {
                    double apk = A[p][k], aqk = A[q][k];
                    A[p][k] = c * apk - s * aqk;
                    A[q][k] = s * apk + c * aqk;
                }
                for (int k = 0; k < 3; k++) {
                    double vkp = V[k][p], vkq = V[k][q];
                    V[k][p] = c * vkp - s * vkq;
                    V[k][q] = s * vkp + c * vkq;
                }
            }
    }
    double sv[3];
    for (int i = 0; i < 3; i++) {
        if (A[i][i] <= 1e-24) return false;
        sv[i] = sqrt(A[i][i]);
    }
    double Pi[3][3];
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) {
            P[i][j] = Pi[i][j] = 0.0;
            for (int k = 0; k < 3; k++) {
                P[i][j] += V[i][k] * sv[k] * V[j][k];
                Pi[i][j] += V[i][k] / sv[k] * V[j][k];
            }
        }
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) U[i][j] = M[i][0] * Pi[0][j] + M[i][1] * Pi[1][j] + M[i][2] * Pi[2][j];
    double det = U[0][0] * (U[1][1] * U[2][2] - U[1][2] * U[2][1]) - U[0][1] * (U[1][0] * U[2][2] - U[1][2] * U[2][0]) +
                 U[0][2] * (U[1][0] * U[2][1] - U[1][1] * U[2][0]);
    if (det < 0.0)
        for (int i = 0; i < 3; i++)
            for (int j = 0; j < 3; j++) {
                U[i][j] = -U[i][j];
                P[i][j] = -P[i][j];
            }
    return true;
}

// Blender's interp_m4_m4m4 (how a constraint's influence blends): location linear, the rotation of the polar
// decomposition by quaternion (the short way), its stretch linear.
static mat4 blend_mat(mat4 m0, mat4 m1, float t) {
    if (t >= 1.0f) return m1;
    if (t <= 0.0f) return m0;
    double U0[3][3], P0[3][3], U1[3][3], P1[3][3];
    vec3 loc = v3_add(mat_pos(m0), v3_scale(v3_sub(mat_pos(m1), mat_pos(m0)), t));
    if (!polar_decompose(m0, U0, P0) || !polar_decompose(m1, U1, P1)) { // a zero scale: by axes
        vec3 l0, l1, s0, s1;
        float q0[4], q1[4], q[4];
        split_q(m0, &l0, q0, &s0);
        split_q(m1, &l1, q1, &s1);
        quat_slerp(q0, q1, t, q);
        return compose_q(loc, q, v3_add(s0, v3_scale(v3_sub(s1, s0), t)));
    }
    mat4 r0 = mat4_identity(), r1 = mat4_identity();
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) {
            r0.m[j * 4 + i] = (float)U0[i][j];
            r1.m[j * 4 + i] = (float)U1[i][j];
        }
    float q0[4], q1[4], q[4];
    quat_from_mat4(r0, q0);
    quat_from_mat4(r1, q1);
    quat_slerp(q0, q1, t, q);
    mat4 u = mat4_from_quat(q), out = mat4_identity();
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) {
            double v = 0.0;
            for (int k = 0; k < 3; k++) v += (double)u.m[k * 4 + i] * (P0[k][j] + (P1[k][j] - P0[k][j]) * t);
            out.m[j * 4 + i] = (float)v;
        }
    set_pos(&out, loc);
    return out;
}

// Rotation q about point p, applied to m.
static mat4 rotate_about(mat4 m, const float q[4], vec3 p) {
    mat4 r = mat4_mul(mat4_translate(p), mat4_mul(mat4_from_quat(q), mat4_translate(v3_scale(p, -1.0f))));
    return mat4_mul(r, m);
}

// The rotation of m with its columns normalized (no scale).
static mat4 rot_of(mat4 m) {
    mat4 r;
    mat4_decompose(m, NULL, &r, NULL);
    return r;
}

// Euler XYZ of a rotation: of Blender's two solutions, the one with the smaller sum of angles (mat3_normalized_to_eulO).
static vec3 euler_best(mat4 r) {
    float cy = hypotf(r.m[0], r.m[1]);
    vec3 e1, e2;
    if (cy > 16.0f * 1.1920929e-7f) {
        e1 = v3(atan2f(r.m[6], r.m[10]), atan2f(-r.m[2], cy), atan2f(r.m[1], r.m[0]));
        e2 = v3(atan2f(-r.m[6], -r.m[10]), atan2f(-r.m[2], -cy), atan2f(-r.m[1], -r.m[0]));
    } else {
        e1 = v3(atan2f(-r.m[9], r.m[5]), atan2f(-r.m[2], cy), 0.0f);
        e2 = e1;
    }
    float s1 = fabsf(e1.x) + fabsf(e1.y) + fabsf(e1.z), s2 = fabsf(e2.x) + fabsf(e2.y) + fabsf(e2.z);
    return s1 > s2 ? e2 : e1;
}

static vec3 mat_scale_of(mat4 m) { return v3(v3_len(mat_col(m, 0)), v3_len(mat_col(m, 1)), v3_len(mat_col(m, 2))); }

// The 3x3 part of a times the 3x3 part of b; the translation of b stays (Blender's mul_m4_m3m4).
static mat4 mul3_keep_pos(mat4 a, mat4 b) {
    mat4 a3 = a;
    a3.m[12] = a3.m[13] = a3.m[14] = 0.0f;
    mat4 r = mat4_mul(a3, b);
    set_pos(&r, mat_pos(b));
    return r;
}

// Blender's mul_m4_m4m4_split_channels: locations add, rotations multiply, scales multiply per axis.
static mat4 mul_split(mat4 a, mat4 b) {
    vec3 la, lb, sa, sb;
    mat4 ra, rb;
    mat4_decompose(a, &la, &ra, &sa);
    mat4_decompose(b, &lb, &rb, &sb);
    return compose_m(v3_add(la, lb), mat4_mul(ra, rb), v3_mul(sa, sb));
}

// Blender's mul_m4_m4m4_aligned_scale: b's location through a, rotations multiply, scales multiply per axis.
static mat4 mul_aligned(mat4 a, mat4 b) {
    vec3 la, lb, sa, sb;
    mat4 ra, rb;
    mat4_decompose(a, &la, &ra, &sa);
    mat4_decompose(b, &lb, &rb, &sb);
    return compose_m(mat4_mul_point(a, lb), mat4_mul(ra, rb), v3_mul(sa, sb));
}

// ---------------------------------------------------------------------------
// Runtime structures
// ---------------------------------------------------------------------------

// A constraint's targets, resolved by name when the plan is built.
typedef struct ConRes {
    int tarm;            // armature slot of the target bones (the owner's own armature too), -1: none
    int tarm_obj;        // its object (scene index), -1 for the owner's armature alone
    int tobj;            // target object when the target is an object (not one of its bones), -1
    int tbone;           // target bone, -1
    int desc_of;         // the target bone is a descendant of this owner bone (same armature), -1: see desc_target
    int pole;            // IK pole bone (in the target armature), -1
    int list[TL_CON_LIST_MAX];
    int list_count;
    int action;          // Action: the scene's action slot, -1
    int sobj, sarm, sbone; // Custom space: its object (scene index), that object's armature slot and bone, -1
    bool ok;             // it has what it needs to run
    bool external;       // it reads another object or armature: the armature alone uses the cached matrices
    mat4 cache;          // the main target's matrix (in the space it was asked for) at the last scene evaluation
    mat4 list_cache[TL_CON_LIST_MAX]; // Armature: deform matrices (world); Spline IK: controls (owner's pose space)
} ConRes;

typedef struct RigArm {
    uint64_t key;        // the armature's structure it was built for
    bool scene_built;    // targets in other objects resolved (built by rig_evaluate)
    int object;          // its armature object (scene builds), -1
    int nb;
    int* res_start;      // nb + 1: the constraints of bone b are res[res_start[b] ...]
    ConRes* res;
    int unit_count;
    int* unit_of;        // nb
    int* mem_start;      // unit_count + 1
    int* mem;            // nb, each unit's bones parents first
    int* sol_start;      // unit_count + 1
    int* sol;            // bone * TL_BONE_MAX_CONSTRAINTS + constraint: IK and Spline IK, shallow chains first
    int* order;          // unit_count: evaluation order
    uint8_t* cycle;      // nb: 1 the bone is in a dependency cycle; 2 a constraint of it reads a bone below it or it is
                         // read so (no cycle in the graph, desc_target; Blender's is one: shown as one)
    uint8_t* ik_done;    // nb: solved by a Standard IK earlier in this evaluation of its unit (Blender's POSE_DONE: a later
                         // IK tree sharing the bone starts from that result instead of the bone's FK)
    mat4 world;          // the armature object's world matrix at the last scene evaluation
    bool any_constraint;
    // Profiler (rig_profile_*): ms per evaluation of each bone's FK and of each of its constraints (smoothed), and
    // how many times they ran; prof[b * (1 + TL_BONE_MAX_CONSTRAINTS)] is the FK, + 1 + k constraint k.
    float* prof;
    uint32_t* prof_runs;
    // What the B-Bone shapes were last computed from in the scene's graph (rig_evaluate skips them when unchanged)
    uint64_t bbone_hash;
    bool touched;        // a unit of it was evaluated by this rig_evaluate
    // Poses held from outside (rig_pin_*: the bone physics' output). A pinned bone gets pin[b] after its FK and
    // constraints, which still run: pin_anim[b] keeps that animated pose for the simulation to read. What depends on it
    // (children, constraints targeting it, drivers reading it) is evaluated on the pinned pose. NULL: none ever pinned.
    mat4* pin;
    mat4* pin_anim;
    uint8_t* pin_on;
    int pins;            // how many are on
    bool pin_dirty;      // a pin changed since rig_pins_changed was asked
} RigArm;
#define PROF_STRIDE (1 + TL_BONE_MAX_CONSTRAINTS)

enum { NODE_DRIVER = 0, NODE_OBJECT, NODE_UNIT };
typedef struct RigNode {
    uint8_t kind;
    int a, b;            // driver; object; armature slot and unit
} RigNode;

typedef struct DriverRt {
    DriverExpr expr;
    bool ok;             // compiled and every variable resolved
    char error[128];
    float* out;          // the driven value's address (for an animatable property of animprop.h: oref.ptr)
    int out_prop;        // custom property index (clamped by it), -1
    bool out_influence;  // an influence or weight: 0..1
    bool out_typed;      // an animatable property (animprop.h): written through oref (its type and range)
    AnimPropRef oref;
    const float* src[TL_DRIVER_VARS][2]; // Single Property sources (the address; typed ones read through sref)
    bool src_typed[TL_DRIVER_VARS][2];
    AnimPropRef sref[TL_DRIVER_VARS][2];
    int tobj[TL_DRIVER_VARS][2];         // resolved targets (object, armature slot, bone)
    int tarm[TL_DRIVER_VARS][2];
    int tbone[TL_DRIVER_VARS][2];
    float raw, value, var_value[TL_DRIVER_VARS];
    bool var_missing[TL_DRIVER_VARS]; // no target: the variable reads 0 and the driver still runs (as Blender's)
    bool structural;     // writes what the graph is built from (a constraint's mute, the IK's tail or chain)
    bool ranged;         // the output has a range of its own that may change (a shape key's slider): rig_channel_range
    bool batch;          // reads only properties no other driver writes: evaluated first, in one loop
    bool eval_error;
    float prof_ms;       // profiler: ms per evaluation (smoothed) and evaluations
    uint32_t prof_runs;
} DriverRt;

static float dr_out_value(const DriverRt* dr) { return dr->out_typed ? animprop_get(&dr->oref) : *dr->out; }
static float dr_src_value(const DriverRt* dr, int v, int t) {
    if (!dr->src[v][t]) return 0.0f;
    return dr->src_typed[v][t] ? animprop_get(&dr->sref[v][t]) : *dr->src[v][t];
}

typedef struct RigRuntime {
    uint64_t key;
    bool built;
    int builds;
    RigNode* node;       // evaluation order
    int node_count;
    int* pred_start;     // node_count + 1 (positions in the order)
    int* pred;
    uint8_t* changed;
    uint64_t* hash;
    bool hash_valid;
    int batch_count;     // the first nodes: property-only drivers
    DriverRt* drv;
    int drv_count;
    mat4* obj_parent;    // per object: parent world * parent inverse, without the object's own constraints
    uint8_t* obj_cycle;
    int* hung;           // objects hung on a bone that has constraints (checked after the graph ran), and how many
    int hung_n;
    int* node_of_obj;    // per object: its position in the order, -1 when it takes no part
    int obj_count;
    int* ocon_start;     // object_count + 1: object i's constraints are Scene.rig.ocons[ocon_start[i] ...]
    ConRes* ocres;       // their targets
    RigArm** arm_rig;    // per armature slot: the plan the graph was built with
    int arm_cap;
    int cycles;
    char cycle_text[600];
    bool structural;     // a driver writes what the graph is built from: evaluated again when it changed it
    bool again;
    volatile int32_t evaluated;
    int units;
    // Parallel evaluation (by dependencies: a node runs once all its predecessors ran). Kept with the graph, nothing
    // allocated per evaluation: successors by position, predecessor counts, the queue of ready nodes.
    int* succ_start;     // node_count + 1
    int* succ;
    int32_t* npred;
    volatile int32_t* remaining;
    int* queue;
    volatile int32_t* qready; // the slot holds a node
    volatile int32_t qwrite, qread;
    bool parallel_ok;    // no cycles, no two drivers writing one channel, large enough
    bool last_parallel;  // how the last evaluation ran
    double last_ms;      // its time
    double busy_ms;      // the last evaluation that evaluated something
    int busy_evaluated;
    // Kept across rebuilds: the parallel mode (RIG_PARALLEL_*) and the profiler's time limit
    int parallel_mode;
    double profile_until;
    // Cached playback (I9; see the memo below). The settings are kept across rebuilds, the tables are not.
    bool memo_on, memo_verify;
    bool lag;            // rig_set_lag: playing frame after frame, a target below its owner is read as the last frame left it
    int32_t memo_budget_kb;       // 0: the default
    struct RigMemo* memo;         // per node
    uint64_t* out_hash;           // per node: the hash of what it put out
    uint8_t* memo_ok;             // per node: its result may be remembered
    int memo_nodes;
    volatile int32_t memo_kb, memo_entries;
    volatile int32_t memo_hits, memo_misses, memo_bad; // of the last evaluation (bad: verify found a different result)
    long long memo_hits_all, memo_misses_all;          // since the program started
} RigRuntime;

typedef struct Ctx {
    Scene* s;            // NULL: an armature on its own (armature_update)
    RigRuntime* rt;
    float frame;
    bool profile;        // time bones, constraints and drivers (rig_profile_*)
} Ctx;

// Smoothed ms per evaluation (the profiler).
static void prof_add(float* p, uint32_t* runs, double seconds) {
    float ms = (float)(seconds * 1000.0);
    *p = *runs ? *p + 0.1f * (ms - *p) : ms;
    (*runs)++;
}

static void rigarm_free(RigArm* r) {
    if (!r) return;
    free(r->res_start);
    free(r->res);
    free(r->unit_of);
    free(r->mem_start);
    free(r->mem);
    free(r->sol_start);
    free(r->sol);
    free(r->order);
    free(r->cycle);
    free(r->ik_done);
    free(r->prof);
    free(r->prof_runs);
    free(r->pin);
    free(r->pin_anim);
    free(r->pin_on);
    free(r);
}

void armature_rig_free(Armature* a) {
    rigarm_free(a->rig);
    a->rig = NULL;
}

// ---------------------------------------------------------------------------
// Bones
// ---------------------------------------------------------------------------

// Rest and FK pose of a bone from its parent's current pose (with what it inherits: bone_parent_xf).
static void bone_fk(Armature* a, int i) {
    Bone* b = &a->bones[i];
    b->rest = bone_rest_matrix(b->head, b->tail, b->roll);
    b->length = v3_len(v3_sub(b->tail, b->head));
    b->pose = armature_local_to_pose(a, i, a->rest_position ? mat4_identity() : chan_matrix(b));
}

static int bone_depth(const Armature* a, int i) {
    int d = 0;
    for (int j = a->bones[i].parent; j >= 0 && d <= a->bone_count; j = a->bones[j].parent) d++;
    return d;
}

#define IK_MAX 64

// The bones of an IK / Spline IK chain, root first; returns the count.
static int chain_bones(const Armature* a, int eff, int chain, int* out) {
    int n = 0, j = eff, limit = chain > 0 ? chain : a->bone_count;
    while (j >= 0 && n < limit && n < IK_MAX) {
        out[n++] = j;
        j = a->bones[j].parent;
    }
    for (int k = 0; k < n / 2; k++) {
        int t = out[k];
        out[k] = out[n - 1 - k];
        out[n - 1 - k] = t;
    }
    return n;
}

static bool is_solver(int type) { return type == CON_IK || type == CON_SPLINE_IK; }

// The bones of a solver's chain, root first, the owner last. The Standard IK counts the chain from its tip as Blender
// does: without "use tail" the owner is not in the solved chain, so it has one bone more (the owner follows it).
static int ik_chain(const Armature* a, int eff, const BoneConstraint* c, int* out) {
    if (c->type == CON_IK && c->ik_solver == IK_SOLVER_STANDARD && !c->use_tail)
        return chain_bones(a, eff, c->chain > 0 ? c->chain + 1 : 0, out);
    return chain_bones(a, eff, c->chain, out);
}

// The structure of an armature: what its plan depends on (bones, parents, constraint types and targets).
static uint64_t arm_key(const Armature* a) {
    uint64_t h = hint(0x9e3779b97f4a7c15ull, a->bone_count);
    for (int b = 0; b < a->bone_count; b++) {
        const Bone* bone = &a->bones[b];
        h = hint(h, bone->parent);
        h = hint(h, bone->con_count);
        for (int k = 0; k < bone->con_count; k++) {
            const BoneConstraint* c = &bone->cons[k];
            h = hint(h, c->type | (c->enabled ? 256 : 0));
            if (c->type == CON_NONE) continue;
            h = hstr(h, c->target_obj);
            h = hstr(h, c->target);
            if (c->type == CON_IK) {
                h = hstr(h, c->pole);
                h = hint(h, c->chain);
                h = hint(h, c->ik_solver | c->use_tail << 4); // the chain's bones depend on them
            }
            if (c->type == CON_SPLINE_IK) h = hint(h, c->chain);
            if (constraint_uses_list(c->type)) h = hstr(h, c->list.names);
            if (c->type == CON_ACTION) h = hstr(h, c->act.action);
        }
    }
    return h;
}

// ---------------------------------------------------------------------------
// Plan of an armature
// ---------------------------------------------------------------------------

// Object by name (open addressing, built once per graph build).
typedef struct NameMap {
    int* slot;
    int cap;
    const Scene* s;
} NameMap;

static uint32_t name_hash(const char* s) {
    uint32_t h = 2166136261u;
    for (; *s; s++) h = (h ^ (uint8_t)*s) * 16777619u;
    return h;
}

static bool namemap_build(NameMap* m, const Scene* s) {
    m->s = s;
    m->cap = 16;
    while (m->cap < s->object_count * 2) m->cap *= 2;
    m->slot = malloc(sizeof *m->slot * (size_t)m->cap);
    if (!m->slot) return false;
    for (int i = 0; i < m->cap; i++) m->slot[i] = -1;
    for (int i = 0; i < s->object_count; i++) {
        uint32_t k = name_hash(s->objects[i].name) & (uint32_t)(m->cap - 1);
        while (m->slot[k] >= 0) k = (k + 1) & (uint32_t)(m->cap - 1);
        m->slot[k] = i;
    }
    return true;
}

static int namemap_find(const NameMap* m, const char* name) {
    if (!m || !m->slot || !name || !name[0]) return -1;
    uint32_t k = name_hash(name) & (uint32_t)(m->cap - 1);
    while (m->slot[k] >= 0) {
        if (strcmp(m->s->objects[m->slot[k]].name, name) == 0) return m->slot[k];
        k = (k + 1) & (uint32_t)(m->cap - 1);
    }
    return -1;
}

static int object_arm_slot(const Scene* s, int obj) {
    if (obj < 0 || obj >= s->object_count) return -1;
    const Object* o = &s->objects[obj];
    if (o->type != OBJ_ARMATURE || o->armature < 0 || o->armature >= s->armature_cap || !s->armatures[o->armature].used)
        return -1;
    return o->armature;
}

// Targets of every constraint of the armature. names: NULL for an armature on its own (targets in other objects and
// actions stay unresolved until the next scene build).
static void resolve_targets(RigArm* ra, const Scene* s, const NameMap* names, int arm_slot, const Armature* a) {
    for (int b = 0; b < a->bone_count; b++)
        for (int k = 0; k < a->bones[b].con_count; k++) {
            const BoneConstraint* c = &a->bones[b].cons[k];
            ConRes* r = &ra->res[ra->res_start[b] + k];
            r->tarm = arm_slot;
            r->tarm_obj = ra->object;
            r->tobj = r->tbone = r->pole = r->action = r->desc_of = -1;
            r->list_count = 0;
            r->ok = false;
            r->external = false;
            r->sobj = r->sarm = r->sbone = -1;
            if (c->space_obj[0] && (c->owner_space == CON_SPACE_CUSTOM || c->target_space == CON_SPACE_CUSTOM)) {
                bool mine = s && ra->object >= 0 && ra->object < s->object_count && strcmp(s->objects[ra->object].name, c->space_obj) == 0;
                int so = mine ? ra->object : namemap_find(names, c->space_obj);
                if (so >= 0) {
                    r->sobj = so;
                    r->sarm = mine ? arm_slot : object_arm_slot(s, so);
                    const Armature* sa = mine ? a : r->sarm >= 0 ? &s->armatures[r->sarm] : NULL;
                    r->sbone = sa && c->space_bone[0] ? armature_find_bone(sa, c->space_bone) : -1;
                    if (!mine) r->external = true;
                }
            }
            const Armature* ta = a;
            if (c->target_obj[0]) {
                int o = namemap_find(names, c->target_obj);
                if (o < 0) continue; // unknown here: the constraint does nothing
                r->external = true;
                int slot = object_arm_slot(s, o);
                bool wants_bone = c->target[0] || constraint_uses_list(c->type);
                if (slot >= 0 && wants_bone) {
                    r->tarm = slot;
                    r->tarm_obj = o;
                    ta = &s->armatures[slot];
                } else {
                    r->tobj = o;
                    r->tarm = -1;
                    r->tarm_obj = -1;
                    ta = NULL;
                }
            }
            if (c->type == CON_ACTION) {
                r->action = s ? scene_find_action(s, c->act.action) : -1;
                if (r->action < 0) continue;
                r->external = true;
            }
            if (constraint_uses_list(c->type)) {
                if (!ta) continue;
                int n = con_list_count(c);
                for (int j = 0; j < n; j++) {
                    char nm[TL_BONE_NAME_LEN];
                    con_list_get(c, j, nm);
                    int tb = armature_find_bone(ta, nm);
                    r->list[r->list_count++] = tb;
                }
                r->ok = c->type == CON_ARMATURE ? r->list_count > 0 : r->list_count >= 2;
                for (int j = 0; j < r->list_count && r->ok; j++) r->ok = r->list[j] >= 0;
                continue;
            }
            if (!constraint_has_target(c->type)) {
                r->ok = true;
                continue;
            }
            if (ta) {
                r->tbone = armature_find_bone(ta, c->target);
                if (r->tbone < 0 || (ta == a && r->tbone == b)) continue;
                if (c->type == CON_IK) r->pole = armature_find_bone(ta, c->pole);
                if (ta == a && !is_solver(c->type))
                    for (int p = a->bones[r->tbone].parent, n = 0; p >= 0 && p < a->bone_count && n < a->bone_count; p = a->bones[p].parent, n++)
                        if (p == b) {
                            r->desc_of = b;
                            break;
                        }
            }
            r->ok = r->tbone >= 0 || r->tobj >= 0;
        }
}

// Marks (2) the bones of a constraint reading a bone below its owner: no cycle in Tlender's graph (desc_target), one
// in Blender's depsgraph, so the rig check and the bone panel still say so.
static void mark_desc_cycles(RigArm* ra, const Armature* a) {
    for (int b = 0; b < a->bone_count; b++)
        for (int k = 0; k < a->bones[b].con_count; k++) {
            const ConRes* r = &ra->res[ra->res_start[b] + k];
            if (r->desc_of < 0 || !a->bones[b].cons[k].enabled) continue;
            ra->cycle[b] |= 2;
            ra->cycle[r->tbone] |= 2;
        }
}

static int find_root(int* uf, int x) {
    while (uf[x] != x) {
        uf[x] = uf[uf[x]];
        x = uf[x];
    }
    return x;
}

typedef struct Edges {
    int *from, *to;
    int count, cap;
    bool failed;
} Edges;

static void edge_add(Edges* e, int f, int t) {
    if (f < 0 || t < 0 || f == t || e->failed) return;
    if (e->count == e->cap) {
        int cap = e->cap ? e->cap * 2 : 256;
        int* nf = realloc(e->from, sizeof *nf * (size_t)cap);
        if (nf) e->from = nf;
        int* nt = realloc(e->to, sizeof *nt * (size_t)cap);
        if (nt) e->to = nt;
        if (!nf || !nt) {
            e->failed = true;
            return;
        }
        e->cap = cap;
    }
    e->from[e->count] = f;
    e->to[e->count] = t;
    e->count++;
}

// Kahn's topological sort of n nodes into order (n entries). Nodes on a dependency cycle (reached from it and reaching
// it again) get in_cycle set; when the sort stalls, the lowest such node is placed as if its pending inputs were cut,
// so what depends on the cycle still comes after it. Returns how many nodes are on cycles. Build time only.
static int topo_sort(int n, const Edges* e, int* order, uint8_t* in_cycle) {
    int* indeg = calloc((size_t)n + 1, sizeof *indeg);
    int* outdeg = calloc((size_t)n + 1, sizeof *outdeg);
    int* start = calloc((size_t)n + 2, sizeof *start);
    int* rstart = calloc((size_t)n + 2, sizeof *rstart);
    int* adj = malloc(sizeof *adj * (size_t)(e->count ? e->count : 1));
    int* radj = malloc(sizeof *radj * (size_t)(e->count ? e->count : 1));
    int* fill = calloc((size_t)n + 1, sizeof *fill);
    int* queue = malloc(sizeof *queue * (size_t)(n ? n : 1));
    uint8_t* placed = calloc((size_t)n + 1, 1);
    uint8_t* gone = calloc((size_t)n + 1, 1);
    int cyc = 0;
    if (!indeg || !outdeg || !start || !rstart || !adj || !radj || !fill || !queue || !placed || !gone) {
        for (int i = 0; i < n; i++) order[i] = i;
        goto out;
    }
    for (int k = 0; k < e->count; k++) {
        indeg[e->to[k]]++;
        outdeg[e->from[k]]++;
        start[e->from[k] + 1]++;
        rstart[e->to[k] + 1]++;
    }
    for (int i = 0; i < n; i++) {
        start[i + 1] += start[i];
        rstart[i + 1] += rstart[i];
    }
    for (int k = 0; k < e->count; k++) adj[start[e->from[k]] + fill[e->from[k]]++] = e->to[k];
    memset(fill, 0, sizeof *fill * (size_t)(n + 1));
    for (int k = 0; k < e->count; k++) radj[rstart[e->to[k]] + fill[e->to[k]]++] = e->from[k];
    // Nodes on cycles: peel those with no inputs left, then those with no outputs left; what stays is on a cycle (or
    // between two cycles).
    {
        int* deg = fill;
        int qh = 0, qt = 0;
        memcpy(deg, indeg, sizeof *deg * (size_t)n);
        for (int i = 0; i < n; i++)
            if (deg[i] == 0) queue[qt++] = i, gone[i] = 1;
        while (qh < qt) {
            int v = queue[qh++];
            for (int k = start[v]; k < start[v + 1]; k++)
                if (--deg[adj[k]] == 0 && !gone[adj[k]]) queue[qt++] = adj[k], gone[adj[k]] = 1;
        }
        qh = qt = 0;
        // every count first, then the marks: a node marked while others were still counting was left out of their count
        // and then taken off it again below, which peeled nodes of a cycle (a cycle with outputs read by earlier nodes
        // went unreported)
        for (int i = 0; i < n; i++) {
            deg[i] = 0;
            if (gone[i]) continue;
            for (int k = start[i]; k < start[i + 1]; k++) deg[i] += !gone[adj[k]];
        }
        for (int i = 0; i < n; i++)
            if (!gone[i] && deg[i] == 0) queue[qt++] = i, gone[i] = 2;
        while (qh < qt) {
            int v = queue[qh++];
            for (int k = rstart[v]; k < rstart[v + 1]; k++) {
                int u = radj[k];
                if (!gone[u] && --deg[u] == 0) queue[qt++] = u, gone[u] = 2;
            }
        }
        for (int i = 0; i < n; i++)
            if (!gone[i]) {
                if (in_cycle) in_cycle[i] = 1;
                cyc++;
            }
    }
    int head = 0, tail = 0, next_forced = 0;
    for (int i = 0; i < n; i++)
        if (indeg[i] == 0) {
            order[tail++] = i;
            placed[i] = 1;
        }
    while (tail < n) {
        while (head < tail) {
            int v = order[head++];
            for (int k = start[v]; k < start[v + 1]; k++) {
                int w = adj[k];
                if (--indeg[w] == 0 && !placed[w]) {
                    order[tail++] = w;
                    placed[w] = 1;
                }
            }
        }
        if (tail >= n) break;
        // stalled: the lowest node on a cycle goes next (any unplaced node if none is flagged)
        int pick = -1;
        for (int i = next_forced; i < n && pick < 0; i++)
            if (!placed[i] && !gone[i]) pick = i;
        for (int i = 0; i < n && pick < 0; i++)
            if (!placed[i]) pick = i;
        if (pick < 0) break;
        next_forced = pick;
        order[tail++] = pick;
        placed[pick] = 1;
    }
out:
    free(indeg);
    free(outdeg);
    free(start);
    free(rstart);
    free(adj);
    free(radj);
    free(fill);
    free(queue);
    free(placed);
    free(gone);
    return cyc;
}

// Units, solvers and resolved targets of an armature; the local order (parents and the armature's own targets).
static RigArm* rigarm_build(const Scene* s, const NameMap* names, int arm_slot, int object, const Armature* a,
                            uint64_t key) {
    int nb = a->bone_count;
    RigArm* ra = calloc(1, sizeof *ra);
    if (!ra) return NULL;
    ra->key = key;
    ra->scene_built = names != NULL;
    ra->object = object;
    ra->nb = nb;
    ra->world = mat4_identity();
    int total = 0;
    ra->res_start = malloc(sizeof(int) * (size_t)(nb + 1));
    for (int b = 0; b < nb && ra->res_start; b++) {
        ra->res_start[b] = total;
        total += a->bones[b].con_count;
    }
    if (ra->res_start) ra->res_start[nb] = total;
    ra->res = calloc((size_t)(total ? total : 1), sizeof *ra->res);
    ra->unit_of = malloc(sizeof(int) * (size_t)(nb ? nb : 1));
    ra->mem_start = malloc(sizeof(int) * (size_t)(nb + 2));
    ra->mem = malloc(sizeof(int) * (size_t)(nb ? nb : 1));
    ra->cycle = calloc((size_t)(nb ? nb : 1), 1);
    ra->ik_done = calloc((size_t)(nb ? nb : 1), 1);
    ra->prof = calloc((size_t)(nb ? nb : 1) * PROF_STRIDE, sizeof *ra->prof);
    ra->prof_runs = calloc((size_t)(nb ? nb : 1) * PROF_STRIDE, sizeof *ra->prof_runs);
    int* uf = malloc(sizeof(int) * (size_t)(nb ? nb : 1));
    int* depth = malloc(sizeof(int) * (size_t)(nb ? nb : 1));
    if (!ra->res_start || !ra->res || !ra->unit_of || !ra->mem_start || !ra->mem || !ra->cycle || !ra->ik_done ||
        !ra->prof || !ra->prof_runs || !uf || !depth) {
        free(uf);
        free(depth);
        rigarm_free(ra);
        return NULL;
    }
    for (int i = 0; i < total; i++) ra->res[i].cache = mat4_identity();
    resolve_targets(ra, s, names, arm_slot, a);
    // Units: the bones of chains that share bones form one.
    int nsol = 0;
    for (int b = 0; b < nb; b++) {
        uf[b] = b;
        depth[b] = bone_depth(a, b);
    }
    for (int b = 0; b < nb; b++)
        for (int k = 0; k < a->bones[b].con_count; k++) {
            const BoneConstraint* c = &a->bones[b].cons[k];
            ra->any_constraint |= c->enabled;
            if (!c->enabled || !is_solver(c->type)) continue;
            nsol++;
            int ch[IK_MAX];
            int m = ik_chain(a, b, c, ch);
            for (int j = 1; j < m; j++) {
                int r0 = find_root(uf, ch[0]), r1 = find_root(uf, ch[j]);
                if (r0 != r1) uf[r1] = r0;
            }
        }
    int nu = 0;
    int* root_unit = malloc(sizeof(int) * (size_t)(nb ? nb : 1));
    int* count = calloc((size_t)nb + 1, sizeof(int));
    if (!root_unit || !count) {
        free(root_unit);
        free(count);
        free(uf);
        free(depth);
        rigarm_free(ra);
        return NULL;
    }
    for (int b = 0; b < nb; b++) root_unit[b] = -1;
    for (int b = 0; b < nb; b++) {
        int r = find_root(uf, b);
        if (root_unit[r] < 0) root_unit[r] = nu++;
        ra->unit_of[b] = root_unit[r];
        count[ra->unit_of[b]]++;
    }
    ra->unit_count = nu;
    ra->mem_start[0] = 0;
    for (int u = 0; u < nu; u++) ra->mem_start[u + 1] = ra->mem_start[u] + count[u];
    // members parents first: by depth, then index (bones in index order are stable within a depth)
    memset(count, 0, sizeof(int) * (size_t)(nb + 1));
    int maxd = 0;
    for (int b = 0; b < nb; b++) maxd = depth[b] > maxd ? depth[b] : maxd;
    for (int d = 0; d <= maxd; d++)
        for (int b = 0; b < nb; b++)
            if (depth[b] == d) {
                int u = ra->unit_of[b];
                ra->mem[ra->mem_start[u] + count[u]++] = b;
            }
    // solvers per unit, shallow chain roots first
    ra->sol_start = calloc((size_t)nu + 2, sizeof(int));
    ra->sol = malloc(sizeof(int) * (size_t)(nsol ? nsol : 1));
    ra->order = malloc(sizeof(int) * (size_t)(nu ? nu : 1));
    if (!ra->sol_start || !ra->sol || !ra->order) {
        free(root_unit);
        free(count);
        free(uf);
        free(depth);
        rigarm_free(ra);
        return NULL;
    }
    for (int b = 0; b < nb; b++)
        for (int k = 0; k < a->bones[b].con_count; k++)
            if (a->bones[b].cons[k].enabled && is_solver(a->bones[b].cons[k].type)) ra->sol_start[ra->unit_of[b] + 1]++;
    for (int u = 0; u < nu; u++) ra->sol_start[u + 1] += ra->sol_start[u];
    memset(count, 0, sizeof(int) * (size_t)(nb + 1));
    for (int d = 0; d <= maxd; d++)
        for (int b = 0; b < nb; b++)
            for (int k = 0; k < a->bones[b].con_count; k++) {
                const BoneConstraint* c = &a->bones[b].cons[k];
                if (!c->enabled || !is_solver(c->type)) continue;
                int ch[IK_MAX];
                ik_chain(a, b, c, ch);
                if (depth[ch[0]] != d) continue;
                int u = ra->unit_of[b];
                ra->sol[ra->sol_start[u] + count[u]++] = b * TL_BONE_MAX_CONSTRAINTS + k;
            }
    free(root_unit);
    free(count);
    free(uf);
    free(depth);
    // Local order: parents and targets in this armature first.
    Edges e = { 0 };
    for (int b = 0; b < nb; b++) {
        int u = ra->unit_of[b];
        if (a->bones[b].parent >= 0) edge_add(&e, ra->unit_of[a->bones[b].parent], u);
        for (int k = 0; k < a->bones[b].con_count; k++) {
            const ConRes* r = &ra->res[ra->res_start[b] + k];
            if (!a->bones[b].cons[k].enabled || !r->ok || r->external) continue;
            if (r->tbone >= 0 && r->desc_of < 0) edge_add(&e, ra->unit_of[r->tbone], u);
            if (r->sbone >= 0 && r->sobj == ra->object && r->sbone < nb) edge_add(&e, ra->unit_of[r->sbone], u); // custom space
            if (r->pole >= 0) edge_add(&e, ra->unit_of[r->pole], u);
            for (int j = 0; j < r->list_count; j++)
                if (r->list[j] >= 0) edge_add(&e, ra->unit_of[r->list[j]], u);
        }
    }
    uint8_t* ucyc = calloc((size_t)nu + 1, 1);
    topo_sort(nu, &e, ra->order, ucyc);
    if (ucyc)
        for (int b = 0; b < nb; b++) ra->cycle[b] = ucyc[ra->unit_of[b]] ? 1 : 0;
    free(ucyc);
    mark_desc_cycles(ra, a);
    free(e.from);
    free(e.to);
    return ra;
}

// ---------------------------------------------------------------------------
// Spaces and targets
// ---------------------------------------------------------------------------

static mat4 arm_world(const Ctx* x, const RigArm* ra) {
    if (x->s && ra->object >= 0 && ra->object < x->s->object_count) return object_matrix(&x->s->objects[ra->object]);
    return ra->world;
}

// Parent world * parent inverse of an object, without its own constraints (the "local" space of objects).
static mat4 obj_parent_of(const Ctx* x, int obj) {
    return x->rt && obj >= 0 && obj < x->rt->obj_count ? x->rt->obj_parent[obj] : mat4_identity();
}

// The world matrix of a constraint's custom space: its object's, times its bone's pose (BKE_constraint_mat_convertspace)
static mat4 custom_space(const Ctx* x, const RigArm* ra, const Armature* own, const ConRes* r) {
    if (r->sobj < 0) return mat4_identity();
    bool mine = ra && r->sobj == ra->object;
    mat4 ow = mine ? arm_world(x, ra) : x->s && r->sobj < x->s->object_count ? object_matrix(&x->s->objects[r->sobj]) : mat4_identity();
    const Armature* sa = mine ? own : x->s && r->sarm >= 0 ? &x->s->armatures[r->sarm] : NULL;
    if (sa && r->sbone >= 0 && r->sbone < sa->bone_count) ow = mat4_mul(ow, sa->bones[r->sbone].pose);
    return ow;
}

// A bone's pose (armature space) into a constraint space and back; tw: its armature object's world matrix; cs: the
// custom space's world matrix.
static mat4 bone_to_space(const Armature* a, int i, mat4 tw, mat4 m, int space, mat4 cs) {
    switch (space) {
    case CON_SPACE_CUSTOM: return mat4_mul(inv_or_identity(cs), mat4_mul(tw, m));
    case CON_SPACE_WORLD: return mat4_mul(tw, m);
    case CON_SPACE_LOCAL_PARENT: return mat4_mul(inv_or_identity(a->bones[i].rest), m);
    case CON_SPACE_LOCAL: return armature_pose_to_local(a, i, m);
    default: return m;
    }
}

static mat4 bone_from_space(const Armature* a, int i, mat4 tw, mat4 m, int space, mat4 cs) {
    switch (space) {
    case CON_SPACE_CUSTOM: return mat4_mul(inv_or_identity(tw), mat4_mul(cs, m));
    case CON_SPACE_WORLD: return mat4_mul(inv_or_identity(tw), m);
    case CON_SPACE_LOCAL_PARENT: return mat4_mul(a->bones[i].rest, m);
    case CON_SPACE_LOCAL: return armature_local_to_pose(a, i, m);
    default: return m;
    }
}

// Objects have world and local spaces (pose and local with parent are the world).
static mat4 obj_to_space(const Ctx* x, int obj, mat4 w, int space, mat4 cs) {
    if (space == CON_SPACE_CUSTOM) return mat4_mul(inv_or_identity(cs), w);
    return space == CON_SPACE_LOCAL ? mat4_mul(inv_or_identity(obj_parent_of(x, obj)), w) : w;
}

static mat4 obj_from_space(const Ctx* x, int obj, mat4 m, int space, mat4 cs) {
    if (space == CON_SPACE_CUSTOM) return mat4_mul(cs, m);
    return space == CON_SPACE_LOCAL ? mat4_mul(obj_parent_of(x, obj), m) : m;
}

// Blender moves the target point of these toward the bone's tail (head_tail).
static bool uses_head_tail(int type) {
    return type == CON_COPY_LOCATION || type == CON_COPY_TRANSFORMS || type == CON_DAMPED_TRACK || type == CON_STRETCH_TO ||
           type == CON_TRACK_TO || type == CON_LOCKED_TRACK || type == CON_LIMIT_DISTANCE || type == CON_IK;
}

// The armature that holds a constraint's target bones and its world matrix.
static const Armature* target_armature(const Ctx* x, const Armature* a, const RigArm* ra, const ConRes* r,
                                       const BoneConstraint* c, mat4* tw) {
    if (c->target_obj[0] && x->s && r->tarm >= 0 && r->tarm_obj >= 0) {
        *tw = object_matrix(&x->s->objects[r->tarm_obj]);
        return &x->s->armatures[r->tarm];
    }
    *tw = ra ? arm_world(x, ra) : mat4_identity();
    return a;
}

// A target bone below its owner (a wire whose every bone has a Damped Track toward its own child: the FNAF rigs of
// NovaBandit) is a cycle: Blender reads the child as the last evaluation left it, so the wire lags and drifts while it
// moves and settles where each child sits where the FK of the owner's current pose puts it (a Damped Track toward a
// connected child then changes nothing). That settled pose, read straight: the chain from the owner down to the target
// by FK from the owner's pose as it is now (its constraints before this one included), the target's own constraints
// left out. No edge from the target to the owner, so no cycle; the unit hash reads the chain's channels.
static mat4 desc_target(const Armature* a, int owner, int target) {
    int chain[64], n = 0;
    for (int i = target; i >= 0 && i != owner && n < 64; i = a->bones[i].parent) chain[n++] = i;
    mat4 p = a->bones[owner].pose;
    for (int j = n - 1; j >= 0; j--) {
        const Bone* b = &a->bones[chain[j]];
        BoneParentXf xf;
        bone_parent_xf(b, &a->bones[b->parent], p, &xf);
        p = bone_parent_xf_apply(&xf, a->rest_position ? mat4_identity() : chan_matrix(b));
    }
    return p;
}

// The main target as a matrix in `space` (a bone's head moved toward its tail when the type uses head_tail). An
// armature on its own reads targets in other objects from the last scene evaluation.
static bool target_matrix(const Ctx* x, const Armature* a, const RigArm* ra, ConRes* r, const BoneConstraint* c,
                          int space, mat4* out) {
    if (!r->ok) return false;
    if (r->external && !x->s) {
        *out = r->cache;
        return true;
    }
    mat4 m;
    if (r->tobj >= 0) {
        m = obj_to_space(x, r->tobj, object_matrix(&x->s->objects[r->tobj]), space, custom_space(x, ra, a, r));
    } else if (r->tbone >= 0) {
        mat4 tw;
        const Armature* ta = target_armature(x, a, ra, r, c, &tw);
        if (!ta || r->tbone >= ta->bone_count) return false;
        const Bone* tb = &ta->bones[r->tbone];
        // playing, the pose the last frame left (Blender's lag: the wire drags behind the hand); else where it settles
        mat4 p = r->desc_of >= 0 && ta == a && !(x->rt && x->rt->lag) ? desc_target(a, r->desc_of, r->tbone) : tb->pose;
        if (uses_head_tail(c->type) && c->head_tail != 0.0f) {
            vec3 h = mat_pos(p), t = mat4_mul_point(p, v3(0, tb->length, 0));
            set_pos(&p, v3_add(h, v3_scale(v3_sub(t, h), c->head_tail)));
        }
        m = bone_to_space(ta, r->tbone, tw, p, space, custom_space(x, ra, a, r));
    } else {
        return false;
    }
    if (r->external) r->cache = m;
    *out = m;
    return true;
}

// ---------------------------------------------------------------------------
// Constraint math (owner and target already in their spaces)
// ---------------------------------------------------------------------------

static mat4 con_copy_location(const BoneConstraint* c, mat4 m, mat4 t) {
    vec3 p = mat_pos(m), tp = mat_pos(t);
    for (int k = 0; k < 3; k++) {
        if (!c->axis[k]) continue;
        float v = c->invert[k] ? -v3_get(tp, k) : v3_get(tp, k);
        v3_set(&p, k, c->offset ? v3_get(p, k) + v : v);
    }
    set_pos(&m, p);
    return m;
}

// Blender's mat4_to_loc_rot_size: the axes normalized (a mirroring matrix gives negative sizes) and their lengths.
static mat4 rot_size_of(mat4 m, vec3* size) {
    mat4 r = mat4_identity();
    vec3 s = mat_scale_of(m);
    for (int k = 0; k < 3; k++) set_col(&r, k, v3_get(s, k) > 0.0f ? v3_scale(mat_col(m, k), 1.0f / v3_get(s, k)) : v3(0, 0, 0));
    if (mat4_det3(r) < 0.0f) {
        for (int k = 0; k < 3; k++) set_col(&r, k, v3_scale(mat_col(r, k), -1.0f));
        s = v3_scale(s, -1.0f);
    }
    *size = s;
    return r;
}

static mat4 loc_rot_size(vec3 loc, mat4 rot, vec3 size) {
    mat4 r = rot;
    for (int k = 0; k < 3; k++) set_col(&r, k, v3_scale(mat_col(rot, k), v3_get(size, k)));
    set_pos(&r, loc);
    return r;
}

// Copy Rotation (Blender's rotlike_evaluate): the target's rotation (shear taken out) as Euler angles in the order
// given, compatible with the owner's, axis by axis, then mixed. Files of before v87 with "offset" add (some axes) or
// multiply before (all of them), as they did.
static mat4 con_copy_rotation(const BoneConstraint* c, mat4 m, mat4 t, int order) {
    int mix = c->mix;
    bool all = c->axis[0] && c->axis[1] && c->axis[2] && !c->invert[0] && !c->invert[1] && !c->invert[2];
    if (mix == COPYROT_REPLACE && c->offset) mix = all ? COPYROT_BEFORE : COPYROT_ADD;
    vec3 loc = mat_pos(m), size;
    mat4 oldrot = rot_size_of(m, &size);
    vec3 obeul = euler_order_from_mat(m, order);
    mat4 tm = t;
    mat4_ortho_stable(&tm, 1, true);
    vec3 eul = euler_order_from_mat_compatible(tm, obeul, order);
    vec3 defeul = mix == COPYROT_REPLACE || mix == COPYROT_OFFSET ? obeul : v3(0, 0, 0);
    for (int k = 0; k < 3; k++) {
        if (!c->axis[k]) {
            v3_set(&eul, k, v3_get(defeul, k));
            continue;
        }
        if (mix == COPYROT_OFFSET) euler_order_rotate(&eul, order, k, v3_get(obeul, k));
        if (c->invert[k]) v3_set(&eul, k, -v3_get(eul, k));
    }
    if (mix == COPYROT_ADD) eul = v3_add(eul, obeul);
    euler_compatible(&eul, obeul);
    mat4 newrot = euler_order_to_mat(eul, order);
    if (mix == COPYROT_BEFORE) newrot = mat4_mul(newrot, oldrot);
    else if (mix == COPYROT_AFTER) newrot = mat4_mul(oldrot, newrot);
    return loc_rot_size(loc, newrot, size);
}

// Copy Scale (Blender's sizelike_evaluate): the axes of the owner rescaled to the target's sizes (to a power, uniform,
// multiplied or, Blender 2.7's offset, added).
static mat4 con_copy_scale(const BoneConstraint* c, mat4 m, mat4 t) {
    vec3 obsize = mat_scale_of(m), size;
    if (c->uniform) {
        float total = 1.0f;
        if (c->axis[0] && c->axis[1] && c->axis[2]) {
            total = fabsf(mat4_det3(t));
        } else {
            vec3 ts = mat_scale_of(t);
            for (int k = 0; k < 3; k++)
                if (c->axis[k]) total *= v3_get(ts, k);
        }
        float u = cbrtf(total);
        size = v3(u, u, u);
    } else {
        size = mat_scale_of(t);
    }
    float power = c->power > 0.0f ? c->power : 1.0f;
    if (power != 1.0f) size = v3(powf(size.x, power), powf(size.y, power), powf(size.z, power));
    if (c->offset) size = c->scale_add ? v3_sub(v3_add(size, obsize), v3(1, 1, 1)) : v3_mul(size, obsize);
    mat4 r = m;
    for (int k = 0; k < 3; k++)
        if ((c->axis[k] || c->uniform) && v3_get(obsize, k) != 0.0f)
            set_col(&r, k, v3_scale(mat_col(m, k), v3_get(size, k) / v3_get(obsize, k)));
    return r;
}

// Copy Transforms (Blender's translike_evaluate): the target's matrix, or combined with the owner's.
static mat4 con_copy_transforms(const BoneConstraint* c, mat4 m, mat4 t) {
    if (c->remove_shear) mat4_ortho_stable(&t, 1, false);
    switch (c->mix) {
    case COPYXF_BEFORE_FULL: return mat4_mul(t, m);
    case COPYXF_AFTER_FULL: return mat4_mul(m, t);
    case COPYXF_BEFORE: return mul_aligned(t, m);
    case COPYXF_AFTER: return mul_aligned(m, t);
    case COPYXF_BEFORE_SPLIT: return mul_split(t, m);
    case COPYXF_AFTER_SPLIT: return mul_split(m, t);
    default: return t;
    }
}

// Damped Track (shortest rotation of an axis toward the target) and Stretch To (Y, then stretched).
static mat4 con_track_stretch(const BoneConstraint* c, mat4 m, mat4 t, float length) {
    int axis = c->type == CON_STRETCH_TO ? 1 : (c->track < 0 || c->track > 5 ? 1 : c->track);
    vec3 dir_now = mat_col(m, axis % 3);
    if (axis >= 3) dir_now = v3_scale(dir_now, -1.0f);
    vec3 head = mat_pos(m), want = v3_sub(mat_pos(t), head);
    if (v3_len(want) < 1e-8f || v3_len(dir_now) < 1e-8f) return m;
    float q[4];
    quat_between(dir_now, want, q);
    mat4 r = rotate_about(m, q, head);
    return r;
}

// Stretch To (Blender's stretchto_evaluate): in Swing mode the owner's axes made orthogonal around Y first (their
// lengths kept); Y pointed at the target and scaled to its distance over the rest length, X / Z by the bulge.
static mat4 con_stretch_to(const BoneConstraint* c, mat4 m, mat4 t, float length) {
    if (c->stretch_keep == 0) mat4_ortho_stable(&m, 1, false); // Swing only (Blender 2.91+)
    vec3 size = mat_scale_of(m), head = mat_pos(m), vec = v3_sub(mat_pos(t), head);
    float dist = v3_len(vec);
    if (dist < 1e-8f || size.y < 1e-12f) return m;
    vec = v3_scale(vec, 1.0f / dist);
    dist /= size.y;
    float rest = c->rest_length > 0.0f ? c->rest_length : length;
    if (rest <= 0.0f) return m;
    float bulge = powf(rest / dist, c->volume);
    if (bulge > 1.0f && c->bulge_max_on) {
        float bmax = fmaxf(c->bulge_max, 1.0f), hard = fminf(bulge, bmax), range = bmax - 1.0f;
        float soft = 1.0f + range * atanf((bulge - 1.0f) * (range > 0.0f ? 1.0f / range : 0.0f)) / 1.57079633f;
        bulge = c->bulge_smooth * soft + (1.0f - c->bulge_smooth) * hard;
    }
    if (bulge < 1.0f && c->bulge_min_on) {
        float bmin = clampf(c->bulge_min, 0.0f, 1.0f), hard = fmaxf(bulge, bmin), range = 1.0f - bmin;
        float soft = 1.0f - range * atanf((1.0f - bulge) * (range > 0.0f ? 1.0f / range : 0.0f)) / 1.57079633f;
        bulge = c->bulge_smooth * soft + (1.0f - c->bulge_smooth) * hard;
    }
    vec3 scale = v3(1.0f, dist / rest, 1.0f);
    switch (c->volume_mode) {
    case 1: scale.x = bulge; break;
    case 2: scale.z = bulge; break;
    case 3: break;
    default: scale.x = scale.z = sqrtf(bulge); break;
    }
    vec3 nx = v3_scale(mat_col(m, 0), 1.0f / fmaxf(size.x, 1e-30f)), ny = v3_scale(mat_col(m, 1), 1.0f / size.y);
    vec3 nz = v3_scale(mat_col(m, 2), 1.0f / fmaxf(size.z, 1e-30f));
    mat4 rot = mat4_identity();
    if (c->stretch_keep == 1) { // keep X: Z orthogonal to the old X and the new Y
        vec3 orth = v3_norm(v3_cross(nx, vec));
        set_col(&rot, 0, v3_norm(v3_cross(vec, orth)));
        set_col(&rot, 1, vec);
        set_col(&rot, 2, orth);
    } else if (c->stretch_keep == 2) { // keep Z
        vec3 orth = v3_norm(v3_cross(nz, vec));
        set_col(&rot, 0, v3_scale(orth, -1.0f));
        set_col(&rot, 1, vec);
        set_col(&rot, 2, v3_norm(v3_cross(v3_scale(orth, -1.0f), vec)));
    } else { // swing: the shortest turn of Y toward the target
        set_col(&rot, 0, nx);
        set_col(&rot, 1, ny);
        set_col(&rot, 2, nz);
        float q[4];
        quat_between(ny, vec, q);
        rot = mat4_mul(mat4_from_quat(q), rot);
    }
    return loc_rot_size(head, rot, v3_mul(size, scale));
}

// Blender's limits: the minimum first, then the maximum (a maximum below the minimum wins).
static float limit_clamp(float v, float lo, float hi) {
    if (v < lo) v = lo;
    if (v > hi) v = hi;
    return v;
}

static float wrap_angle(float a) {
    float b = a + 3.14159265f;
    return b - floorf(b / 6.28318531f) * 6.28318531f - 3.14159265f;
}

// Blender 4.2+'s Limit Rotation (clamp_angle): the angle stays when the range covers it on the circle, else the
// angularly nearer bound.
static float limit_angle(float a, float lo, float hi) {
    if (hi - lo >= 6.28318531f) return a;
    if (hi <= lo) return lo;
    float min_w = wrap_angle(lo - a), max_w = wrap_angle(hi - a);
    if (min_w <= 0.0f && max_w >= 0.0f) return a; // inside the range
    return fabsf(min_w) < fabsf(max_w) ? a + min_w : a + max_w;
}

// Limit Location / Rotation / Scale (Blender's loclimit, rotlimit and sizelimit_evaluate): the location clamped in
// place, the scale by rescaling the axes, the rotation as Euler angles in the order given (shear taken out).
static mat4 con_limit(const BoneConstraint* c, mat4 m, int order) {
    if (c->type == CON_LIMIT_LOCATION) {
        vec3 loc = mat_pos(m);
        for (int k = 0; k < 3; k++)
            if (c->axis[k]) v3_set(&loc, k, limit_clamp(v3_get(loc, k), c->min[k], c->max[k]));
        set_pos(&m, loc);
        return m;
    }
    if (c->type == CON_LIMIT_SCALE) {
        vec3 sc = mat_scale_of(m);
        for (int k = 0; k < 3; k++) {
            float s = v3_get(sc, k);
            if (c->axis[k] && s != 0.0f) set_col(&m, k, v3_scale(mat_col(m, k), limit_clamp(s, c->min[k], c->max[k]) / s));
        }
        return m;
    }
    mat4 r = m;
    mat4_ortho_stable(&r, 1, true);
    vec3 e = euler_order_from_mat(r, order), size = mat_scale_of(m);
    for (int k = 0; k < 3; k++)
        if (c->axis[k])
            v3_set(&e, k, c->wrap_limit ? limit_angle(v3_get(e, k), c->min[k], c->max[k]) : limit_clamp(v3_get(e, k), c->min[k], c->max[k]));
    return loc_rot_size(mat_pos(m), euler_order_to_mat(e, order), size);
}

// Location / rotation / scale channels of a matrix left out of a Child Of: zero, zero and one.
static mat4 childof_filter(mat4 m, uint16_t ch) {
    if ((ch & CHILDOF_ALL) == CHILDOF_ALL) return m;
    vec3 loc = mat_pos(m), eul = euler_best(rot_of(m)), size = mat_scale_of(m);
    for (int k = 0; k < 3; k++) {
        if (!(ch & (1u << k))) v3_set(&loc, k, 0.0f);
        if (!(ch & (8u << k))) v3_set(&eul, k, 0.0f);
        if (!(ch & (64u << k))) v3_set(&size, k, 1.0f);
    }
    return compose_m(loc, mat4_euler_xyz(eul), size);
}

// Child Of (Blender's childof_evaluate): parent * inverse * owner, the result in world space whatever the owner's
// space; channels left out are taken from neither matrix. The pending Set Inverse stores the parent's inverse (times
// the armature's world matrix for bones, as Blender does); it is filtered like the parent every time, so the first
// evaluation after it gives what the next ones (and a saved file) give.
static mat4 con_child_of(BoneConstraint* c, mat4 par, mat4 m, bool bone_owner, mat4 arm_w) {
    uint16_t ch = c->childof.channels;
    par = childof_filter(par, ch);
    if (c->childof.set_inverse) {
        mat4 pi = inv_or_identity(par);
        c->childof.inverse = bone_owner ? mat4_mul(pi, arm_w) : pi;
        c->childof.set_inverse = false;
    }
    mat4 inv = childof_filter(c->childof.inverse, ch);
    mat4 r = mat4_mul(par, mat4_mul(inv, m));
    for (int k = 0; k < 3; k++)
        if (!(ch & (1u << k))) r.m[12 + k] = m.m[12 + k];
    return r;
}

// Transformation (Blender's transform_evaluate): a range of the target's location / rotation / scale mapped onto a
// range of the owner's, axis by axis.
static mat4 con_transformation(const BoneConstraint* c, mat4 m, mat4 t) {
    vec3 dvec;
    if (c->xform.from == 2) {
        dvec = mat_scale_of(t);
        if (mat4_det3(t) < 0.0f) dvec = v3_scale(dvec, -1.0f);
    } else if (c->xform.from == 1) {
        dvec = euler_best(rot_of(t));
    } else {
        dvec = mat_pos(t);
    }
    float sval[3];
    for (int i = 0; i < 3; i++) {
        float lo = c->xform.from_min[i], hi = c->xform.from_max[i], v = v3_get(dvec, i);
        if (!c->xform.extrapolate) {
            if (v < lo) v = lo;
            else if (v > hi) v = hi;
        }
        sval[i] = hi - lo != 0.0f ? (v - lo) / (hi - lo) : 0.0f;
    }
    vec3 loc, size, nv;
    mat4 rot;
    mat4_decompose(m, &loc, &rot, &size);
    for (int i = 0; i < 3; i++) {
        int src = c->xform.map[i] < 3 ? c->xform.map[i] : i;
        v3_set(&nv, i, c->xform.to_min[i] + sval[src] * (c->xform.to_max[i] - c->xform.to_min[i]));
    }
    switch (c->xform.to) {
    case 2:
        size = c->xform.mix == MIX_MULTIPLY ? v3_mul(size, nv) : nv;
        break;
    case 1:
        switch (c->xform.mix) {
        case MIX_REPLACE: rot = mat4_euler_xyz(nv); break;
        case MIX_BEFORE: rot = mat4_mul(mat4_euler_xyz(nv), rot); break;
        case MIX_AFTER: rot = mat4_mul(rot, mat4_euler_xyz(nv)); break;
        default: rot = mat4_euler_xyz(v3_add(nv, euler_best(rot))); break; // add
        }
        break;
    default: loc = c->xform.mix == MIX_REPLACE ? nv : v3_add(loc, nv); break;
    }
    return compose_m(loc, rot, size);
}

static int basis_cross(int n, int m) {
    switch (n - m) {
    case 1:
    case -2: return 1;
    case -1:
    case 2: return -1;
    default: return 0;
    }
}

// Blender's vectomat: the track axis along vec, the up axis as close to up as it can be.
static mat4 vectomat(vec3 vec, vec3 target_up, int axis, int upflag, bool target_z) {
    vec3 n = vec;
    float l = v3_len(n);
    n = l > 0.0f ? v3_scale(n, 1.0f / l) : v3(0, 0, 1);
    if (axis > 2) axis -= 3;
    else n = v3_scale(n, -1.0f);
    vec3 u = target_z ? target_up : v3(0, 0, 1);
    float nn = v3_dot(n, n);
    vec3 proj = v3_sub(u, v3_scale(n, nn > 0.0f ? v3_dot(u, n) / nn : 0.0f));
    float pl = v3_len(proj);
    proj = pl > 0.0f ? v3_scale(proj, 1.0f / pl) : v3(0, 1, 0);
    vec3 right = v3_norm(v3_cross(proj, n));
    mat4 m = mat4_identity();
    if (axis != upflag) {
        int ri = 3 - axis - upflag;
        set_col(&m, ri, v3_scale(right, (float)basis_cross(axis, upflag)));
        set_col(&m, upflag, proj);
        set_col(&m, axis, n);
    }
    return m;
}

static mat4 con_track_to(const BoneConstraint* c, mat4 m, mat4 t) {
    vec3 size = mat_scale_of(m);
    mat4 plain = mat4_scale(size); // rotation cleared, scale kept
    set_pos(&plain, mat_pos(m));
    int up = c->xform.up < 3 ? c->xform.up : 2;
    mat4 tot = vectomat(v3_sub(mat_pos(m), mat_pos(t)), mat_col(t, 2), c->track, up, c->xform.target_z);
    return mul3_keep_pos(tot, plain);
}

static mat4 con_locked_track(const BoneConstraint* c, mat4 m, mat4 t) {
    int lock = c->xform.up < 3 ? c->xform.up : 2, track = c->track % 3;
    if (track == lock) return m;
    vec3 vec = v3_sub(mat_pos(t), mat_pos(m)), lax = mat_col(m, lock);
    float ll = v3_dot(lax, lax);
    if (ll <= 0.0f) return m;
    vec3 tr = v3_norm(v3_sub(vec, v3_scale(lax, v3_dot(vec, lax) / ll)));
    if (c->track >= 3) tr = v3_scale(tr, -1.0f);
    mat4 tot = mat4_identity();
    set_col(&tot, lock, v3_norm(lax));
    set_col(&tot, track, tr);
    int third = 3 - lock - track;
    set_col(&tot, third, v3_cross(mat_col(tot, (third + 1) % 3), mat_col(tot, (third + 2) % 3)));
    // keep the heading: the owner's rotation is replaced, its scale stays
    mat4 nrm = mat4_identity();
    for (int k = 0; k < 3; k++) set_col(&nrm, k, v3_norm(mat_col(m, k)));
    mat4 inv;
    if (!mat4_inverse(nrm, &inv)) return m;
    mat4 tmp = mat4_mul(tot, inv);
    if (fabsf(mat4_det3(tmp)) == 0.0f) tmp = mat4_identity();
    return mul3_keep_pos(tmp, m);
}

static mat4 con_limit_distance(BoneConstraint* c, mat4 m, mat4 t) {
    vec3 o = mat_pos(m), tp = mat_pos(t);
    float dist = v3_len(v3_sub(o, tp));
    if (c->dist.distance == 0.0f) c->dist.distance = dist; // Blender keeps the first distance
    float d = c->dist.distance, sfac = 1.0f;
    bool clamp = false;
    if (c->dist.mode == LIMITDIST_OUTSIDE) clamp = dist <= d;
    else if (c->dist.mode == LIMITDIST_ON_SURFACE) clamp = fabsf(dist - d) > 1e-6f * fmaxf(1.0f, d);
    else clamp = dist >= d;
    if (!clamp) return m;
    if (dist != 0.0f) sfac = d / dist;
    set_pos(&m, v3_add(tp, v3_scale(v3_sub(o, tp), sfac)));
    return m;
}

static mat4 con_maintain_volume(const BoneConstraint* c, mat4 m) {
    vec3 s = mat_scale_of(m);
    int f = c->vol.free_axis < 3 ? c->vol.free_axis : 1;
    float total = 1.0f, sf = v3_get(s, f);
    if (c->vol.mode == VOLUME_UNIFORM) total = sf * sf * sf;
    else if (c->vol.mode == VOLUME_SINGLE_AXIS) total = sf;
    else total = s.x * s.y * s.z;
    if (total == 0.0f) return m;
    float fac = sqrtf(fabsf(c->volume / total));
    for (int k = 0; k < 3; k++)
        if (k != f) set_col(&m, k, v3_scale(mat_col(m, k), fac));
    return m;
}

// A channel of a matrix (ConChannel): location, Euler rotation or scale.
static float matrix_channel(mat4 t, int ch) {
    if (ch <= CONCH_LOC_Z) return v3_get(mat_pos(t), ch);
    if (ch <= CONCH_ROT_Z) return v3_get(euler_best(rot_of(t)), ch - CONCH_ROT_X);
    return v3_get(mat_scale_of(t), (ch - CONCH_SCALE_X) % 3);
}

// The channels of a bone ("" = the object) in an action at a frame, as a matrix (rest values where unkeyed).
static mat4 action_pose(const Action* act, const char* bone, bool is_bone, float frame) {
    float v[CH_PROP];
    for (int ch = 0; ch < CH_PROP; ch++) {
        const FCurve* cu = action_find_curve_c(act, bone, ch, NULL);
        v[ch] = cu && cu->count ? fcurve_eval(cu, frame) : anim_channel_default(ch);
    }
    vec3 loc = v3(v[CH_LOC_X], v[CH_LOC_Y], v[CH_LOC_Z]), sc = v3(v[CH_SCALE_X], v[CH_SCALE_Y], v[CH_SCALE_Z]);
    if (!is_bone) return mat4_trs(loc, v3(v[CH_ROT_X], v[CH_ROT_Y], v[CH_ROT_Z]), sc);
    float q[4] = { v[CH_ROT_W], v[CH_ROT_X], v[CH_ROT_Y], v[CH_ROT_Z] };
    quat_normalize(q);
    return compose_q(loc, q, sc);
}

// Action (Blender's actcon): the target's channel picks a frame of the action, whose pose of the owner mixes in.
static mat4 con_action(const Ctx* x, const BoneConstraint* c, const ConRes* r, mat4 m, mat4 t, const char* bone,
                       bool is_bone) {
    const Action* act = x->s ? scene_action_c(x->s, r->action) : NULL;
    if (!act) return m;
    float v = matrix_channel(t, c->act.channel), range = c->act.max - c->act.min;
    float s = range != 0.0f ? (v - c->act.min) / range : 0.0f;
    s = clampf(s, 0.0f, 1.0f);
    float frame = c->act.frame_start + s * (c->act.frame_end - c->act.frame_start);
    mat4 a = action_pose(act, is_bone ? bone : "", is_bone, frame);
    switch (c->act.mix) {
    case ACTMIX_BEFORE_FULL: return mat4_mul(a, m);
    case ACTMIX_BEFORE: return mul_aligned(a, m);
    case ACTMIX_AFTER_FULL: return mat4_mul(m, a);
    case ACTMIX_AFTER: return mul_aligned(m, a);
    case ACTMIX_AFTER_SPLIT: return mul_split(m, a);
    default: return mul_split(a, m); // before, split channels
    }
}

// ---------------------------------------------------------------------------
// Bone constraints, IK and Spline IK
// ---------------------------------------------------------------------------

// The Armature constraint (Blender's armdef): the weighted mean of the targets' deform matrices (world, normalized by
// the total weight) applied to the owner.
static mat4 con_armature(const Ctx* x, const Armature* a, const RigArm* ra, ConRes* r, const BoneConstraint* c, mat4 mw) {
    mat4 tw;
    const Armature* ta = target_armature(x, a, ra, r, c, &tw);
    mat4 sum;
    memset(&sum, 0, sizeof sum);
    float wsum = 0.0f;
    mat4 tw_inv = inv_or_identity(tw);
    for (int j = 0; j < r->list_count; j++) {
        float w = c->list.weight[j];
        if (w <= 0.0f || r->list[j] < 0) continue;
        mat4 d;
        if (r->external && !x->s) {
            d = r->list_cache[j];
        } else {
            const Bone* tb = &ta->bones[r->list[j]];
            d = mat4_mul(tw, mat4_mul(tb->pose, mat4_mul(inv_or_identity(tb->rest), tw_inv)));
            if (r->external) r->list_cache[j] = d;
        }
        for (int e = 0; e < 16; e++) sum.m[e] += d.m[e] * w;
        wsum += w;
    }
    if (wsum <= 0.0f) return mw;
    for (int e = 0; e < 16; e++) sum.m[e] /= wsum;
    return mat4_mul(sum, mw);
}

static void apply_bone_constraint(Ctx* x, Armature* a, RigArm* ra, int i, int k) {
    Bone* b = &a->bones[i];
    BoneConstraint* c = &b->cons[k];
    if (!c->enabled || c->influence <= 0.0f || is_solver(c->type)) return;
    ConRes* r = &ra->res[ra->res_start[i] + k];
    if (!r->ok) return;
    mat4 w = arm_world(x, ra), m = b->pose, t = mat4_identity(), res;
    int order = c->euler_order ? c->euler_order : b->rot_order ? b->rot_order : ROT_ORDER_XYZ; // "Auto": the bone's
    int os = c->owner_space;
    if (constraint_has_target(c->type) && !target_matrix(x, a, ra, r, c, c->target_space, &t)) return;
    mat4 cs = os == CON_SPACE_CUSTOM ? custom_space(x, ra, a, r) : mat4_identity();
    mat4 mo = bone_to_space(a, i, w, m, os, cs);
    bool world_result = false;
    switch (c->type) {
    case CON_COPY_LOCATION: res = con_copy_location(c, mo, t); break;
    case CON_COPY_ROTATION: res = con_copy_rotation(c, mo, t, order); break;
    case CON_COPY_SCALE: res = con_copy_scale(c, mo, t); break;
    case CON_COPY_TRANSFORMS: res = con_copy_transforms(c, mo, t); break;
    case CON_DAMPED_TRACK: res = con_track_stretch(c, mo, t, b->length); break;
    case CON_STRETCH_TO: res = con_stretch_to(c, mo, t, b->length); break;
    case CON_LIMIT_LOCATION:
    case CON_LIMIT_ROTATION:
    case CON_LIMIT_SCALE: res = con_limit(c, mo, order); break;
    case CON_CHILD_OF:
        res = con_child_of(c, t, mo, true, w);
        world_result = true;
        break;
    case CON_ARMATURE:
        res = con_armature(x, a, ra, r, c, mat4_mul(w, m));
        world_result = true;
        break;
    case CON_TRANSFORMATION: res = con_transformation(c, mo, t); break;
    case CON_TRACK_TO: res = con_track_to(c, mo, t); break;
    case CON_LOCKED_TRACK: res = con_locked_track(c, mo, t); break;
    case CON_LIMIT_DISTANCE: res = con_limit_distance(c, mo, t); break;
    case CON_MAINTAIN_VOLUME: res = con_maintain_volume(c, mo); break;
    case CON_ACTION: res = con_action(x, c, r, mo, t, b->name, true); break;
    default: return;
    }
    mat4 out = world_result ? mat4_mul(inv_or_identity(w), res) : bone_from_space(a, i, w, res, os, cs);
    b->pose = blend_mat(m, out, clampf(c->influence, 0.0f, 1.0f));
}

// Over a Bake to Keys the keys already hold the pose after the constraints: they apply only as much as the bake's layer
// is off (rigphys.h).
static float baked_factor(const Ctx* x, const Armature* a, const RigArm* ra, int i) {
    if (!x->s || ra->object < 0 || !a->dyn.baked_keys) return 1.0f;
    return bonesim_baked_constraints(x->s, ra->object, i, x->frame);
}

// A bone's constraints in order. A connected bone keeps its head where it was (Blender's BKE_pose_where_is_bone:
// "prevent constraints breaking a chain").
static void apply_stack(Ctx* x, Armature* a, RigArm* ra, int i) {
    Bone* b = &a->bones[i];
    float f = b->con_count ? baked_factor(x, a, ra, i) : 1.0f;
    if (f <= 0.0f) return;
    mat4 before = b->pose;
    bool keep_head = b->con_count && b->connected && b->parent >= 0;
    vec3 head = mat_pos(b->pose);
    for (int k = 0; k < b->con_count; k++) {
        if (!x->profile) {
            apply_bone_constraint(x, a, ra, i, k);
            continue;
        }
        double t0 = tl_time_seconds();
        apply_bone_constraint(x, a, ra, i, k);
        prof_add(&ra->prof[i * PROF_STRIDE + 1 + k], &ra->prof_runs[i * PROF_STRIDE + 1 + k], tl_time_seconds() - t0);
    }
    if (keep_head) set_pos(&b->pose, head);
    if (f < 1.0f) b->pose = blend_mat(before, b->pose, f);
}

// A target's point in the owner armature's space (its head toward the tail by head_tail).
static bool target_point_pose(const Ctx* x, const Armature* a, const RigArm* ra, ConRes* r, const BoneConstraint* c,
                              vec3* out) {
    mat4 m;
    if (!r->external) {
        if (!target_matrix(x, a, ra, r, c, CON_SPACE_POSE, &m)) return false;
        *out = mat_pos(m);
        return true;
    }
    if (!target_matrix(x, a, ra, r, c, CON_SPACE_WORLD, &m)) return false;
    *out = mat4_mul_point(inv_or_identity(arm_world(x, ra)), mat_pos(m));
    return true;
}

// FABRIK on the joints of the chain, the bend turned toward the pole (the joint faces the pole, plus the pole
// angle), then each bone turned about its head so its segment follows the solved one: the shortest rotation keeps
// the twist of the FK pose. The chain's root pose is final when this runs.
static void solve_ik(Ctx* x, Armature* a, RigArm* ra, int eff, int k) {
    BoneConstraint* c = &a->bones[eff].cons[k];
    ConRes* r = &ra->res[ra->res_start[eff] + k];
    if (!r->ok || !c->enabled || c->influence <= 0.0f) return;
    int ch[IK_MAX];
    int m = chain_bones(a, eff, c->chain, ch);
    if (m < 1) return;
    for (int j = 1; j < m; j++) {
        bone_fk(a, ch[j]);
        apply_stack(x, a, ra, ch[j]);
    }
    int segs = c->use_tail ? m : m - 1;
    if (segs < 1) return;
    vec3 J[IK_MAX + 1], P[IK_MAX + 1], T;
    float L[IK_MAX];
    if (!target_point_pose(x, a, ra, r, c, &T)) return;
    for (int j = 0; j < m; j++) J[j] = bone_pose_head(&a->bones[ch[j]]);
    if (c->use_tail) J[m] = bone_pose_tail(&a->bones[eff]);
    float total = 0.0f;
    for (int j = 0; j < segs; j++) {
        L[j] = v3_len(v3_sub(J[j + 1], J[j]));
        total += L[j];
    }
    if (total < 1e-8f) return;
    float reach = v3_len(v3_sub(T, J[0])), stretch = 1.0f;
    if (c->stretch && reach > total) {
        stretch = reach / total;
        for (int j = 0; j < segs; j++) L[j] *= stretch;
        total = reach;
    }
    memcpy(P, J, sizeof P[0] * (size_t)(segs + 1));
    if (reach >= total) { // out of reach: straight toward the target
        vec3 d = v3_norm(v3_sub(T, J[0]));
        for (int j = 0; j < segs; j++) P[j + 1] = v3_add(P[j], v3_scale(d, L[j]));
    } else {
        int iters = c->iterations > 0 ? (c->iterations < 256 ? c->iterations : 256) : 32;
        for (int it = 0; it < iters; it++) {
            P[segs] = T;
            for (int j = segs - 1; j >= 0; j--) {
                vec3 d = v3_sub(P[j], P[j + 1]);
                float l = v3_len(d);
                d = l > 1e-9f ? v3_scale(d, 1.0f / l) : v3(0, 0, 1);
                P[j] = v3_add(P[j + 1], v3_scale(d, L[j]));
            }
            P[0] = J[0];
            for (int j = 0; j < segs; j++) {
                vec3 d = v3_sub(P[j + 1], P[j]);
                float l = v3_len(d);
                d = l > 1e-9f ? v3_scale(d, 1.0f / l) : v3(0, 0, 1);
                P[j + 1] = v3_add(P[j], v3_scale(d, L[j]));
            }
            if (v3_len(v3_sub(P[segs], T)) < 1e-6f) break;
        }
    }
    if (r->pole >= 0 && segs >= 2) {
        mat4 tw;
        const Armature* ta = target_armature(x, a, ra, r, c, &tw);
        vec3 pole = bone_pose_head(&ta->bones[r->pole]);
        if (r->external) pole = mat4_mul_point(inv_or_identity(arm_world(x, ra)), mat4_mul_point(tw, pole));
        vec3 axis = v3_sub(P[segs], P[0]);
        if (v3_len(axis) > 1e-8f) {
            axis = v3_norm(axis);
            vec3 v = v3_sub(P[1], P[0]), wv = v3_sub(pole, P[0]);
            v = v3_sub(v, v3_scale(axis, v3_dot(v, axis)));
            wv = v3_sub(wv, v3_scale(axis, v3_dot(wv, axis)));
            if (v3_len(v) > 1e-6f && v3_len(wv) > 1e-6f) {
                v = v3_norm(v);
                wv = v3_norm(wv);
                float ang = atan2f(v3_dot(v3_cross(v, wv), axis), v3_dot(v, wv)) + c->pole_angle;
                float q[4];
                quat_from_axis_angle(axis, ang, q);
                mat4 rm = mat4_from_quat(q);
                for (int j = 1; j < segs; j++) P[j] = v3_add(P[0], mat4_mul_dir(rm, v3_sub(P[j], P[0])));
            }
        }
    }
    vec3 local_next[IK_MAX]; // each segment's far joint in its bone's space (FK pose)
    for (int j = 0; j < segs; j++) {
        mat4 inv;
        if (!mat4_inverse(a->bones[ch[j]].pose, &inv)) return;
        local_next[j] = mat4_mul_point(inv, J[j + 1]);
    }
    float infl = clampf(c->influence, 0.0f, 1.0f), id[4] = { 1, 0, 0, 0 };
    for (int j = 0; j < m; j++) {
        Bone* b = &a->bones[ch[j]];
        if (j > 0) { // follows its solved parent
            bone_fk(a, ch[j]);
            apply_stack(x, a, ra, ch[j]);
        }
        if (j >= segs) continue;
        vec3 head = mat_pos(b->pose);
        vec3 now = v3_sub(mat4_mul_point(b->pose, local_next[j]), head), want = v3_sub(P[j + 1], head);
        float q[4], qi[4];
        quat_between(now, want, q);
        quat_slerp(id, q, infl, qi);
        b->pose = rotate_about(b->pose, qi, head);
        if (stretch != 1.0f) b->pose = mat4_mul(b->pose, mat4_scale(v3(1.0f, 1.0f + (stretch - 1.0f) * infl, 1.0f)));
    }
}

// 3x3 rows of a mat4 and back (the solver works in double).
static void m3d_from(mat4 m, double r[3][3]) {
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) r[i][j] = m.m[j * 4 + i];
}

// The transpose of a mat4's 3x3 part (no translation).
static mat4 rot3_transpose(mat4 m) {
    mat4 r = mat4_identity();
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) r.m[j * 4 + i] = m.m[i * 4 + j];
    return r;
}

// A mat4 with its axes normalized (Blender's normalize_m3 / normalize_m4: no orthogonalization).
static mat4 normalized_axes(mat4 m) {
    for (int c = 0; c < 3; c++) {
        vec3 v = mat_col(m, c);
        float l = v3_len(v);
        if (l > 0.0f) set_col(&m, c, v3_scale(v, 1.0f / l));
    }
    return m;
}

// The quaternion of a rotation matrix (columns normalized) and its blend (Blender's interp_qt_qtqt: the short way).
static void rot_quat(mat4 m, float q[4]) { quat_from_mat4(normalized_axes(m), q); }

// Blender's blend_m3_m3m3: rotation by quaternion, scale linear.
static mat4 blend_m3(mat4 dst, mat4 src, float t) {
    float qd[4], qs[4], q[4];
    rot_quat(dst, qd);
    rot_quat(src, qs);
    quat_slerp(qd, qs, t, q);
    vec3 sd = v3(v3_len(mat_col(dst, 0)), v3_len(mat_col(dst, 1)), v3_len(mat_col(dst, 2)));
    vec3 ss = v3(v3_len(mat_col(src, 0)), v3_len(mat_col(src, 1)), v3_len(mat_col(src, 2)));
    return compose_m(v3(0, 0, 0), mat4_from_quat(q), v3_add(sd, v3_scale(v3_sub(ss, sd), t)));
}

// A target (or the pole) in the owner armature's space, its head moved toward the tail by head_tail.
static bool target_pose_matrix(const Ctx* x, const Armature* a, const RigArm* ra, ConRes* r, const BoneConstraint* c,
                               mat4* out) {
    if (!r->external) return target_matrix(x, a, ra, r, c, CON_SPACE_POSE, out);
    mat4 m;
    if (!target_matrix(x, a, ra, r, c, CON_SPACE_WORLD, &m)) return false;
    *out = mat4_mul(inv_or_identity(arm_world(x, ra)), m);
    return true;
}

// Blender's Standard IK (ik_solver.c, as the IK constraint's legacy solver runs it): the chain from its tip up, after the
// FK and the stacks of its bones, solved in the space of the root's parent with the root's head at the origin; the
// result as Blender applies it: pose = parent's new pose * the bone's offset from its parent before solving * the basis
// change (stretch as a uniform scale, the children compensating their parent's; non-uniform scale kept by axis).
static void solve_ik_standard(Ctx* x, Armature* a, RigArm* ra, int eff, int k) {
    BoneConstraint* c = &a->bones[eff].cons[k];
    ConRes* r = &ra->res[ra->res_start[eff] + k];
    if (!r->ok || !c->enabled || c->influence <= 0.0f) return;
    int ch[IK_MAX];
    int m = ik_chain(a, eff, c, ch);
    int segs = c->use_tail ? m : m - 1;
    if (segs < 1) return;
    // Blender solves the IK trees of a root one after the other; a bone an earlier tree solved keeps that pose (POSE_DONE)
    for (int j = 1; j < m; j++) {
        if (j < segs && ra->ik_done[ch[j]]) continue;
        bone_fk(a, ch[j]);
        apply_stack(x, a, ra, ch[j]);
    }
    mat4 tm;
    if (!target_pose_matrix(x, a, ra, r, c, &tm)) return;
    // The tree's space
    const Bone* root = &a->bones[ch[0]];
    mat4 rootmat = root->parent >= 0 ? normalized_axes(a->bones[root->parent].pose) : mat4_identity();
    set_pos(&rootmat, mat_pos(root->pose));
    mat4 goalinv = inv_or_identity(rootmat);
    IkBone ib[IK_MAX];
    mat4 pre[IK_MAX];
    float lengths[IK_MAX];
    bool hasstretch = false;
    for (int j = 0; j < segs; j++) {
        const Bone* b = &a->bones[ch[j]];
        IkBone* s = &ib[j];
        memset(s, 0, sizeof *s);
        pre[j] = b->pose;
        s->parent = j - 1;
        unsigned dof = 0;
        for (int ax = 0; ax < 3; ax++)
            if (!(b->ik_lock & (1u << ax))) dof |= 1u << ax;
        if (c->stretch && b->ik_stretch > 0.0f) {
            dof |= IKS_TRANS_Y;
            hasstretch = true;
        }
        s->dof = dof;
        s->limit = b->ik_limit & 7u;
        for (int ax = 0; ax < 3; ax++) {
            s->min[ax] = b->ik_min[ax];
            s->max[ax] = b->ik_max[ax];
            s->stiffness[ax] = b->ik_stiffness[ax];
        }
        s->stretch_stiffness = 1.0 - (double)(b->ik_stretch * b->ik_stretch);
        mat4 rbone = b->pose, rpar = b->parent >= 0 ? a->bones[b->parent].pose : mat4_identity();
        lengths[j] = b->length * v3_len(mat_col(rbone, 1));
        s->length = lengths[j];
        rbone = normalized_axes(rbone);
        rpar = normalized_axes(rpar);
        rbone.m[12] = rbone.m[13] = rbone.m[14] = rpar.m[12] = rpar.m[13] = rpar.m[14] = 0.0f;
        mat4 rest = b->rest, prest = b->parent >= 0 ? a->bones[b->parent].rest : mat4_identity();
        rest.m[12] = rest.m[13] = rest.m[14] = prest.m[12] = prest.m[13] = prest.m[14] = 0.0f;
        mat4 bone_mat = mat4_mul(rot3_transpose(normalized_axes(prest)), normalized_axes(rest));
        mat4 ipar = inv_or_identity(rpar);
        mat4 basis = mat4_mul(rot3_transpose(bone_mat), mat4_mul(ipar, rbone));
        m3d_from(bone_mat, s->rest);
        m3d_from(basis, s->basis);
        if (j > 0 && b->parent >= 0) {
            vec3 st = mat4_mul_dir(normalized_axes(ipar), v3_sub(mat_pos(b->pose), bone_pose_tail(&a->bones[b->parent])));
            s->start[0] = st.x, s->start[1] = st.y, s->start[2] = st.z;
        }
    }
    // The goal
    float infl = clampf(c->influence, 0.0f, 1.0f);
    IkGoal g;
    memset(&g, 0, sizeof g);
    g.tip = segs - 1;
    g.use_pos = c->ik_use_location;
    g.use_rot = c->ik_use_rotation;
    g.weight = c->ik_weight;
    g.orient_weight = c->ik_orient_weight;
    mat4 goal = mat4_mul(goalinv, tm);
    vec3 gpos = mat_pos(goal);
    mat4 grot = normalized_axes(goal);
    bool resultblend = false;
    if (r->pole >= 0) {
        mat4 tw;
        const Armature* ta = target_armature(x, a, ra, r, c, &tw);
        const Bone* pb = &ta->bones[r->pole];
        vec3 ph = bone_pose_head(pb), pole = v3_add(ph, v3_scale(v3_sub(bone_pose_tail(pb), ph), c->head_tail));
        if (r->external) pole = mat4_mul_point(inv_or_identity(arm_world(x, ra)), mat4_mul_point(tw, pole));
        pole = mat4_mul_point(goalinv, pole);
        g.use_pole = true;
        g.pole[0] = pole.x, g.pole[1] = pole.y, g.pole[2] = pole.z;
        g.pole_angle = c->pole_angle;
        resultblend = true;
    } else if (infl != 1.0f) { // blend the goal toward the tip's own place
        const Bone* tip = &a->bones[ch[segs - 1]];
        mat4 end = tip->pose;
        set_pos(&end, bone_pose_tail(tip));
        mat4 wp = mat4_mul(goalinv, end);
        gpos = v3_add(v3_scale(gpos, infl), v3_scale(mat_pos(wp), 1.0f - infl));
        float q1[4], q2[4], q[4];
        rot_quat(grot, q1);
        rot_quat(wp, q2);
        quat_slerp(q1, q2, 1.0f - infl, q);
        grot = mat4_from_quat(q);
    }
    g.pos[0] = gpos.x, g.pos[1] = gpos.y, g.pos[2] = gpos.z;
    m3d_from(grot, g.rot);
    ik_solve(ib, segs, &g, 1, c->iterations);
    // Apply (Blender's make_dmats + where_is_ik_bone)
    mat4 chan[IK_MAX];
    for (int j = 0; j < segs; j++) {
        const Bone* b = &a->bones[ch[j]];
        mat4 par = j > 0 ? pre[j - 1] : b->parent >= 0 ? a->bones[b->parent].pose : mat4_identity();
        chan[j] = b->parent >= 0 ? mat4_mul(inv_or_identity(par), pre[j]) : pre[j];
    }
    float stretch_of[IK_MAX];
    for (int j = 0; j < segs; j++) {
        Bone* b = &a->bones[ch[j]];
        mat4 ik = mat4_identity();
        for (int i = 0; i < 3; i++)
            for (int jj = 0; jj < 3; jj++) ik.m[jj * 4 + i] = (float)ib[j].basis_change[i][jj];
        if (hasstretch) {
            float parent_stretch = j > 0 ? stretch_of[j - 1] : 1.0f;
            stretch_of[j] = c->stretch && b->ik_stretch > 0.0f && lengths[j] != 0.0f
                                ? ((float)ib[j].trans_change[1] + lengths[j]) / lengths[j]
                                : 1.0f;
            float st = parent_stretch == 0.0f ? 1.0f : stretch_of[j] / parent_stretch;
            for (int cc = 0; cc < 3; cc++) set_col(&ik, cc, v3_scale(mat_col(ik, cc), st));
        }
        if (resultblend && infl != 1.0f) ik = blend_m3(mat4_identity(), ik, infl);
        mat4 p = b->parent >= 0 ? mat4_mul(a->bones[b->parent].pose, chan[j]) : chan[j];
        vec3 sc = v3(v3_len(mat_col(p, 0)), v3_len(mat_col(p, 1)), v3_len(mat_col(p, 2)));
        // as if the bone had a uniform scale (the solver doesn't know non-uniform scale), then its own back
        set_col(&p, 0, v3_scale(v3_norm(mat_col(p, 0)), sc.y));
        set_col(&p, 2, v3_scale(v3_norm(mat_col(p, 2)), sc.y));
        p = mat4_mul(p, ik);
        vec3 iks = v3(v3_len(mat_col(ik, 0)), v3_len(mat_col(ik, 1)), v3_len(mat_col(ik, 2)));
        set_col(&p, 0, v3_scale(v3_norm(mat_col(p, 0)), sc.x * iks.x));
        set_col(&p, 2, v3_scale(v3_norm(mat_col(p, 2)), sc.z * iks.z));
        b->pose = p;
        ra->ik_done[ch[j]] = 1;
    }
    for (int j = segs; j < m; j++) { // the owner when it is not in the solved chain: follows it
        bone_fk(a, ch[j]);
        apply_stack(x, a, ra, ch[j]);
    }
}

// Twist of a rotation about its Y axis (the swing-twist split, Blender's quat_split_swing_and_twist).
static float twist_y(const float q_in[4]) {
    float q[4];
    memcpy(q, q_in, sizeof q);
    if (q[0] < 0.0f)
        for (int k = 0; k < 4; k++) q[k] = -q[k];
    return 2.0f * atan2f(q[2], q[0]);
}

#define SPLINE_STEPS 16
#define SPLINE_PTS (SPLINE_STEPS * (TL_CON_LIST_MAX - 1) + 1)

// Spline IK: the chain laid along a cubic Bezier through the heads of the control bones (handles along each control's
// Y axis, or Catmull-Rom without them), each bone turned from its FK pose by the shortest rotation onto the curve
// (its twist kept), plus the controls' twist about their Y axes spread along the chain. Y scale: fit the curve,
// none or the original; X/Z: none, original, inverse or volume preserving (Blender's modes).
static void solve_spline(Ctx* x, Armature* a, RigArm* ra, int eff, int k) {
    BoneConstraint* c = &a->bones[eff].cons[k];
    ConRes* r = &ra->res[ra->res_start[eff] + k];
    if (!r->ok || !c->enabled || c->influence <= 0.0f || r->list_count < 2) return;
    int ch[IK_MAX];
    int m = chain_bones(a, eff, c->chain, ch);
    if (m < 1) return;
    // Controls in the owner's space.
    int nc = r->list_count < TL_CON_LIST_MAX ? r->list_count : TL_CON_LIST_MAX;
    vec3 P[TL_CON_LIST_MAX], Y[TL_CON_LIST_MAX];
    float tw[TL_CON_LIST_MAX];
    mat4 tw_m;
    const Armature* ta = target_armature(x, a, ra, r, c, &tw_m);
    mat4 to_owner = r->external ? mat4_mul(inv_or_identity(arm_world(x, ra)), tw_m) : mat4_identity();
    for (int j = 0; j < nc; j++) {
        mat4 cm;
        const Bone* cb = &ta->bones[r->list[j]];
        if (r->external && !x->s) cm = r->list_cache[j];
        else {
            cm = r->external ? mat4_mul(to_owner, cb->pose) : cb->pose;
            if (r->external) r->list_cache[j] = cm;
        }
        P[j] = mat_pos(cm);
        Y[j] = mat_col(cm, 1);
        tw[j] = twist_y(cb->quat);
    }
    // Handles
    vec3 hin[TL_CON_LIST_MAX], hout[TL_CON_LIST_MAX];
    for (int j = 0; j < nc; j++) {
        vec3 dir;
        if (c->list.use_ctrl_rot && v3_len(Y[j]) > 1e-8f) dir = v3_norm(Y[j]);
        else {
            vec3 d = j == 0 ? v3_sub(P[1], P[0]) : j == nc - 1 ? v3_sub(P[j], P[j - 1]) : v3_sub(P[j + 1], P[j - 1]);
            dir = v3_len(d) > 1e-8f ? v3_norm(d) : v3(0, 0, 1);
        }
        float lin = j > 0 ? v3_len(v3_sub(P[j], P[j - 1])) / 3.0f : 0.0f;
        float lout = j < nc - 1 ? v3_len(v3_sub(P[j + 1], P[j])) / 3.0f : 0.0f;
        hin[j] = v3_sub(P[j], v3_scale(dir, lin));
        hout[j] = v3_add(P[j], v3_scale(dir, lout));
    }
    // Arc length table
    vec3 pts[SPLINE_PTS];
    float arc[SPLINE_PTS];
    int np = 0;
    float ctrl_arc[TL_CON_LIST_MAX];
    for (int sgm = 0; sgm < nc - 1; sgm++) {
        vec3 b0 = P[sgm], b1 = hout[sgm], b2 = hin[sgm + 1], b3 = P[sgm + 1];
        for (int i = sgm == 0 ? 0 : 1; i <= SPLINE_STEPS; i++) {
            float t = (float)i / SPLINE_STEPS, u = 1.0f - t;
            vec3 p = v3_add(v3_add(v3_scale(b0, u * u * u), v3_scale(b1, 3.0f * u * u * t)),
                            v3_add(v3_scale(b2, 3.0f * u * t * t), v3_scale(b3, t * t * t)));
            arc[np] = np ? arc[np - 1] + v3_len(v3_sub(p, pts[np - 1])) : 0.0f;
            pts[np++] = p;
        }
        ctrl_arc[sgm] = arc[sgm * SPLINE_STEPS];
    }
    ctrl_arc[nc - 1] = arc[np - 1];
    float curve_len = arc[np - 1];
    if (curve_len < 1e-8f) return;
    vec3 end_dir = v3_norm(v3_sub(pts[np - 1], pts[np - 2]));
    // Joints along the curve
    float rest_len[IK_MAX], total = 0.0f;
    for (int i = 0; i < m; i++) {
        rest_len[i] = a->bones[ch[i]].length;
        total += rest_len[i];
    }
    if (total < 1e-8f) return;
    float u[IK_MAX + 1];
    float cum = 0.0f;
    for (int i = 0; i <= m; i++) {
        if (c->list.y_scale == SPLINE_Y_FIT_CURVE)
            u[i] = (c->list.even ? (float)i / (float)m : cum / total) * curve_len;
        else
            u[i] = cum;
        if (i < m) cum += rest_len[i];
    }
    vec3 J[IK_MAX + 1];
    int seg = 0;
    for (int i = 0; i <= m; i++) {
        if (u[i] >= curve_len) {
            J[i] = v3_add(pts[np - 1], v3_scale(end_dir, u[i] - curve_len));
            continue;
        }
        while (seg < np - 2 && arc[seg + 1] < u[i]) seg++;
        float span = arc[seg + 1] - arc[seg], f = span > 0.0f ? (u[i] - arc[seg]) / span : 0.0f;
        J[i] = v3_add(pts[seg], v3_scale(v3_sub(pts[seg + 1], pts[seg]), f));
    }
    // Twist of the controls relative to the first, at a curve position
    float infl = clampf(c->influence, 0.0f, 1.0f), prev_twist = 0.0f;
    for (int i = 0; i < m; i++) {
        Bone* b = &a->bones[ch[i]];
        if (i > 0) { // follows its solved parent
            bone_fk(a, ch[i]);
            apply_stack(x, a, ra, ch[i]);
        }
        mat4 fk = b->pose;
        vec3 loc0, sc0;
        mat4 r0;
        mat4_decompose(fk, &loc0, &r0, &sc0);
        vec3 d0 = mat_col(r0, 1), d = v3_sub(J[i + 1], J[i]);
        float len = v3_len(d);
        if (len < 1e-9f) continue;
        d = v3_scale(d, 1.0f / len);
        float q[4];
        quat_between(d0, d, q);
        mat4 rot = mat4_mul(mat4_from_quat(q), r0);
        if (c->list.use_ctrl_rot) {
            float mid = 0.5f * (u[i] + u[i + 1]), twist = tw[nc - 1] - tw[0];
            for (int j = 0; j < nc - 1; j++)
                if (mid <= ctrl_arc[j + 1] || j == nc - 2) {
                    float span = ctrl_arc[j + 1] - ctrl_arc[j], f = span > 0.0f ? clampf((mid - ctrl_arc[j]) / span, 0.0f, 1.0f) : 0.0f;
                    twist = tw[j] + (tw[j + 1] - tw[j]) * f - tw[0];
                    break;
                }
            float tq[4];
            quat_from_axis_angle(d, twist - prev_twist, tq);
            rot = mat4_mul(mat4_from_quat(tq), rot);
            prev_twist = twist;
        }
        float sy = c->list.y_scale == SPLINE_Y_FIT_CURVE ? (rest_len[i] > 1e-9f ? len / rest_len[i] : 1.0f)
                   : c->list.y_scale == SPLINE_Y_BONE_ORIGINAL ? sc0.y : 1.0f;
        float sx = 1.0f, sz = 1.0f;
        switch (c->list.xz_scale) {
        case SPLINE_XZ_BONE_ORIGINAL: sx = sc0.x, sz = sc0.z; break;
        case SPLINE_XZ_INVERSE: sx = sz = sy > 1e-6f ? 1.0f / sy : 1.0f; break;
        case SPLINE_XZ_VOLUME: sx = sz = sy > 1e-6f ? 1.0f / sqrtf(sy) : 1.0f; break;
        default: break;
        }
        b->pose = blend_mat(fk, compose_m(J[i], rot, v3(sx, sy, sz)), infl);
    }
}

// A unit: its bones' FK and constraints (parents first), then its IK / Spline IK chains.
static inline bool pinned(const RigArm* ra, int i) { return ra->pins > 0 && ra->pin_on[i]; }
static bool unit_pinned(const RigArm* ra, int u) {
    if (!ra || ra->pins <= 0) return false;
    for (int k = ra->mem_start[u]; k < ra->mem_start[u + 1]; k++)
        if (ra->pin_on[ra->mem[k]]) return true;
    return false;
}

static void eval_unit(Ctx* x, Armature* a, RigArm* ra, int u) {
    bool any_pin = false;
    for (int k = ra->mem_start[u]; k < ra->mem_start[u + 1]; k++) {
        int i = ra->mem[k];
        ra->ik_done[i] = 0;
        double t0 = x->profile ? tl_time_seconds() : 0.0;
        bone_fk(a, i);
        if (x->profile) prof_add(&ra->prof[i * PROF_STRIDE], &ra->prof_runs[i * PROF_STRIDE], tl_time_seconds() - t0);
        if (!a->rest_position) apply_stack(x, a, ra, i);
        if (!a->rest_position && pinned(ra, i)) { // the physics' pose: the bones after it build on it
            ra->pin_anim[i] = a->bones[i].pose;
            a->bones[i].pose = ra->pin[i];
            any_pin = true;
        }
    }
    if (a->rest_position) return;
    // an IK in the unit solves from the animated poses; the pinned bones keep the physics' pose over it
    if (any_pin && ra->sol_start[u + 1] > ra->sol_start[u])
        for (int k = ra->mem_start[u]; k < ra->mem_start[u + 1]; k++)
            if (pinned(ra, ra->mem[k])) a->bones[ra->mem[k]].pose = ra->pin_anim[ra->mem[k]];
    for (int k = ra->sol_start[u]; k < ra->sol_start[u + 1]; k++) {
        int bone = ra->sol[k] / TL_BONE_MAX_CONSTRAINTS, con = ra->sol[k] % TL_BONE_MAX_CONSTRAINTS;
        double t0 = x->profile ? tl_time_seconds() : 0.0;
        const BoneConstraint* sc = &a->bones[bone].cons[con];
        if (baked_factor(x, a, ra, bone) <= 0.0f) continue; // the bake keyed the chain's result
        if (sc->type == CON_IK && sc->ik_solver == IK_SOLVER_STANDARD) solve_ik_standard(x, a, ra, bone, con);
        else if (sc->type == CON_IK) solve_ik(x, a, ra, bone, con);
        else solve_spline(x, a, ra, bone, con);
        if (x->profile) {
            int p = bone * PROF_STRIDE + 1 + con;
            prof_add(&ra->prof[p], &ra->prof_runs[p], tl_time_seconds() - t0);
        }
    }
    if (any_pin && ra->sol_start[u + 1] > ra->sol_start[u])
        for (int k = ra->mem_start[u]; k < ra->mem_start[u + 1]; k++) {
            int i = ra->mem[k];
            if (!pinned(ra, i)) continue;
            ra->pin_anim[i] = a->bones[i].pose; // the animated pose after the IK
            a->bones[i].pose = ra->pin[i];
        }
}

// --- Poses held from outside (rig.h) ---------------------------------------------------------------------------------------

static bool pin_alloc(RigArm* ra) {
    if (ra->pin) return true;
    ra->pin = calloc((size_t)ra->nb, sizeof *ra->pin);
    ra->pin_anim = calloc((size_t)ra->nb, sizeof *ra->pin_anim);
    ra->pin_on = calloc((size_t)ra->nb, 1);
    if (ra->pin && ra->pin_anim && ra->pin_on) return true;
    free(ra->pin), free(ra->pin_anim), free(ra->pin_on);
    ra->pin = ra->pin_anim = NULL, ra->pin_on = NULL;
    return false;
}

bool rig_pin_set(Armature* a, int bone, const mat4* pose) {
    RigArm* ra = a ? a->rig : NULL;
    if (!ra || ra->nb != a->bone_count || bone < 0 || bone >= ra->nb) return false;
    if (!pose) {
        if (ra->pin_on && ra->pin_on[bone]) ra->pin_on[bone] = 0, ra->pins--, ra->pin_dirty = true;
        return true;
    }
    if (!pin_alloc(ra)) return false;
    if (!ra->pin_on[bone]) ra->pin_anim[bone] = a->bones[bone].pose, ra->pin_on[bone] = 1, ra->pins++, ra->pin_dirty = true;
    else if (memcmp(ra->pin[bone].m, pose->m, sizeof pose->m) != 0) ra->pin_dirty = true;
    ra->pin[bone] = *pose;
    return true;
}

bool rig_pins_changed(Armature* a) {
    RigArm* ra = a ? a->rig : NULL;
    if (!ra || !ra->pin_dirty) return false;
    ra->pin_dirty = false;
    return true;
}

void rig_pin_clear(Armature* a) {
    RigArm* ra = a ? a->rig : NULL;
    if (!ra || !ra->pins) return;
    memset(ra->pin_on, 0, (size_t)ra->nb);
    ra->pins = 0;
    ra->pin_dirty = true;
}

int rig_pin_count(const Armature* a) { return a && a->rig && a->rig->nb == a->bone_count ? a->rig->pins : 0; }

bool rig_pin_animated(const Armature* a, int bone, mat4* out) {
    const RigArm* ra = a ? a->rig : NULL;
    if (!ra || ra->nb != a->bone_count || bone < 0 || bone >= ra->nb || !pinned(ra, bone)) return false;
    *out = ra->pin_anim[bone];
    return true;
}

// armature_update: the plan of the armature alone (rebuilt when its structure changed), every unit in its order.
void armature_constraints(Armature* a) {
    if (a->bone_count == 0 || a->rest_position) return;
    uint64_t key = arm_key(a);
    if (!a->rig || a->rig->key != key || a->rig->nb != a->bone_count) {
        RigArm* ra = rigarm_build(NULL, NULL, -1, -1, a, key);
        if (a->rig && ra) ra->world = a->rig->world;
        armature_rig_free(a);
        a->rig = ra;
    }
    RigArm* ra = a->rig;
    if (!ra || !ra->any_constraint) return;
    Ctx x = { 0 };
    for (int k = 0; k < ra->unit_count; k++) eval_unit(&x, a, ra, ra->order[k]);
}

// ---------------------------------------------------------------------------
// Object constraints
// ---------------------------------------------------------------------------

// Camera Solver: the clip it follows (by name, or the scene's active one), NULL
static const MovieClip* solver_clip(const Scene* s, const BoneConstraint* c) {
    const TrackingData* t = s ? s->tracking : NULL;
    if (!t || !t->clip_count) return NULL;
    if (c->solver.active_clip || !c->solver.clip[0]) return t->active_clip >= 0 && t->active_clip < t->clip_count ? &t->clips[t->active_clip] : NULL;
    for (int i = 0; i < t->clip_count; i++)
        if (strcmp(t->clips[i].name, c->solver.clip) == 0) return &t->clips[i];
    return NULL;
}

// Blender's camerasolver_evaluate: the owner's matrix times the solved camera's at the scene frame (clip frame =
// frame - start + 1), the solution interpolated between solved frames and held at its ends.
static bool con_camera_solver(const Ctx* x, const BoneConstraint* c, mat4 own, mat4* out) {
    const MovieClip* clip = solver_clip(x->s, c);
    const TrackObject* o = clip ? &clip->objects[0] : NULL;
    if (!o || o->cam_count == 0) return false;
    float f = (float)(x->s->frame_current - clip->frame_start + 1);
    if (f < (float)o->cams[0].frame) f = (float)o->cams[0].frame;
    if (f > (float)o->cams[o->cam_count - 1].frame) f = (float)o->cams[o->cam_count - 1].frame;
    mat4 cam;
    if (!track_camera_world(clip, f, &cam)) return false;
    *out = mat4_mul(own, cam);
    return true;
}

static void apply_object_constraint(Ctx* x, int obj, BoneConstraint* c, ConRes* r, mat4* w) {
    if (c->type == CON_CAMERA_SOLVER) { // no target; the world matrix through the solved camera
        mat4 res;
        if (c->enabled && c->influence > 0.0f && con_camera_solver(x, c, *w, &res))
            *w = blend_mat(*w, res, clampf(c->influence, 0.0f, 1.0f));
        return;
    }
    if (!c->enabled || c->influence <= 0.0f || !r->ok) return;
    mat4 t = mat4_identity(), res;
    int os = c->owner_space, order = c->euler_order ? c->euler_order : ROT_ORDER_XYZ;
    if (constraint_has_target(c->type) && !target_matrix(x, NULL, NULL, r, c, c->target_space, &t)) return;
    mat4 cs = os == CON_SPACE_CUSTOM ? custom_space(x, NULL, NULL, r) : mat4_identity();
    mat4 mo = obj_to_space(x, obj, *w, os, cs);
    bool world_result = false;
    switch (c->type) {
    case CON_COPY_LOCATION: res = con_copy_location(c, mo, t); break;
    case CON_COPY_ROTATION: res = con_copy_rotation(c, mo, t, order); break;
    case CON_COPY_SCALE: res = con_copy_scale(c, mo, t); break;
    case CON_COPY_TRANSFORMS: res = con_copy_transforms(c, mo, t); break;
    case CON_DAMPED_TRACK: res = con_track_stretch(c, mo, t, 1.0f); break;
    case CON_STRETCH_TO: res = con_stretch_to(c, mo, t, 1.0f); break;
    case CON_LIMIT_LOCATION:
    case CON_LIMIT_ROTATION:
    case CON_LIMIT_SCALE: res = con_limit(c, mo, order); break;
    case CON_CHILD_OF:
        res = con_child_of(c, t, mo, false, mat4_identity());
        world_result = true;
        break;
    case CON_TRANSFORMATION: res = con_transformation(c, mo, t); break;
    case CON_TRACK_TO: res = con_track_to(c, mo, t); break;
    case CON_LOCKED_TRACK: res = con_locked_track(c, mo, t); break;
    case CON_LIMIT_DISTANCE: res = con_limit_distance(c, mo, t); break;
    case CON_MAINTAIN_VOLUME: res = con_maintain_volume(c, mo); break;
    case CON_ACTION: res = con_action(x, c, r, mo, t, "", false); break;
    default: return;
    }
    mat4 out = world_result ? res : obj_from_space(x, obj, res, os, cs);
    *w = blend_mat(*w, out, clampf(c->influence, 0.0f, 1.0f));
}

// ---------------------------------------------------------------------------
// The scene's graph
// ---------------------------------------------------------------------------

static RigRuntime* runtime(Scene* s) {
    if (!s->rig_rt) s->rig_rt = calloc(1, sizeof(RigRuntime));
    return s->rig_rt;
}

static void memo_free(RigRuntime* rt);
static void runtime_clear(RigRuntime* rt) {
    free(rt->node);
    free(rt->pred_start);
    free(rt->pred);
    free(rt->changed);
    free(rt->hash);
    free(rt->drv);
    free(rt->obj_parent);
    free(rt->obj_cycle);
    free(rt->hung);
    rt->hung = NULL;
    rt->hung_n = 0;
    free(rt->arm_rig);
    free(rt->ocres);
    free(rt->ocon_start);
    free(rt->node_of_obj);
    free(rt->succ_start);
    free(rt->succ);
    free(rt->npred);
    free((void*)rt->remaining);
    free(rt->queue);
    free((void*)rt->qready);
    memo_free(rt);
    int builds = rt->builds, mode = rt->parallel_mode;
    double profile_until = rt->profile_until;
    bool memo_on = rt->memo_on, memo_verify = rt->memo_verify, again = rt->again, lag = rt->lag;
    long long hits_all = rt->memo_hits_all, misses_all = rt->memo_misses_all;
    int32_t memo_budget_kb = rt->memo_budget_kb;
    memset(rt, 0, sizeof *rt);
    rt->again = again;
    rt->builds = builds;
    rt->parallel_mode = mode;
    rt->profile_until = profile_until;
    rt->memo_on = memo_on;
    rt->memo_verify = memo_verify;
    rt->lag = lag;
    rt->memo_budget_kb = memo_budget_kb;
    rt->memo_hits_all = hits_all;
    rt->memo_misses_all = misses_all;
}

void rig_runtime_free(Scene* s) {
    if (!s->rig_rt) return;
    runtime_clear(s->rig_rt);
    free(s->rig_rt);
    s->rig_rt = NULL;
}

static void memo_empty(RigRuntime* rt);
void rig_mark_dirty(Scene* s) {
    if (s->rig_rt) s->rig_rt->hash_valid = false;
    if (s->rig_rt) memo_empty(s->rig_rt); // something no hash sees changed: nothing remembered is safe
}

void rig_invalidate(Scene* s) {
    if (s->rig_rt) s->rig_rt->hash_valid = false;
    if (s->rig_rt) memo_empty(s->rig_rt);
    for (int i = 0; i < s->armature_cap; i++)
        if (s->armatures[i].used) armature_rig_free(&s->armatures[i]);
}

static uint64_t con_struct_hash(uint64_t h, const BoneConstraint* c) {
    h = hint(h, c->type | (c->enabled ? 256 : 0));
    h = hstr(h, c->target_obj);
    h = hstr(h, c->target);
    if (c->type == CON_ACTION) h = hstr(h, c->act.action);
    return h;
}

static uint64_t scene_key(const Scene* s) {
    const RigData* r = &s->rig;
    uint64_t h = hint(0x2545f4914f6cdd1dull, s->object_count);
    h = hptr(h, s->objects);
    h = hint(h, (int)r->revision);
    h = hptr(h, r->props);
    h = hint(h, r->prop_count);
    h = hptr(h, r->drivers);
    h = hint(h, r->driver_count);
    h = hptr(h, r->ocons);
    h = hint(h, r->ocon_count);
    for (int i = 0; i < r->ocon_count; i++) h = con_struct_hash(hint(h, r->ocons[i].object), &r->ocons[i].c);
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        h = hint(h, (int)o->type | (o->parent_type << 4) | ((o->parent + 1) << 8));
        if (o->type == OBJ_ARMATURE) h = hint(h, o->armature);
        if (o->parent >= 0 && o->parent_type == PARENT_BONE) h = hstr(h, o->parent_bone);
    }
    for (int i = 0; i < s->armature_cap; i++) {
        const Armature* a = &s->armatures[i];
        if (!a->used) continue;
        h = hmix(h, arm_key(a));
        h = hptr(h, a->bones);
    }
    // Drivers on any animatable property (animprop.h) resolve paths through modifiers, material slots and node trees:
    // where those live and what the paths name
    if (r->driver_count) {
        h = hptr(h, s->mods.items);
        h = hint(h, s->mods.count);
        for (int i = 0; i < s->mods.count; i++) h = hstr(hint(h, s->mods.items[i].object ^ (s->mods.items[i].type << 16)), s->mods.items[i].name);
        h = hptr(h, s->materials);
        h = hint(h, s->material_count);
        for (int i = 0; i < s->material_count; i++) {
            const NodeTree* t = s->materials[i].tree;
            h = hptr(h, t);
            for (int k = 0; t && k < t->node_count; k++) h = hint(h, t->nodes[k].type);
        }
        const NodeTree* wt = s->world.tree;
        h = hptr(h, wt);
        for (int k = 0; wt && k < wt->node_count; k++) h = hint(h, wt->nodes[k].type);
        for (int i = 0; i < s->object_count; i++) {
            const Object* o = &s->objects[i];
            h = hint(h, o->slot_count);
            for (int k = 0; k < o->slot_count && k < TL_MAX_SLOTS; k++) h = hint(h, o->mat_slots[k]);
        }
    }
    return h;
}

static uint64_t con_values_hash(uint64_t h, const BoneConstraint* c) {
    h = hfloats(h, &c->influence, 1);
    h = hfloats(h, &c->head_tail, 1);
    h = hfloats(h, &c->pole_angle, 1);
    h = hint(h, c->iterations ^ (c->use_tail << 16) ^ (c->stretch << 17) ^ (c->offset << 18) ^ (c->track << 20) ^
                    (c->owner_space << 24) ^ (c->target_space << 28));
    h = hint(h, c->axis[0] | c->axis[1] << 1 | c->axis[2] << 2 | c->invert[0] << 3 | c->invert[1] << 4 | c->invert[2] << 5);
    h = hfloats(h, c->min, 3);
    h = hfloats(h, c->max, 3);
    h = hfloats(h, &c->volume, 1);
    switch (c->type) {
    case CON_IK:
        h = hint(h, c->ik_solver | c->ik_use_location << 4 | c->ik_use_rotation << 5);
        h = hfloats(h, &c->ik_weight, 1);
        return hfloats(h, &c->ik_orient_weight, 1);
    case CON_CHILD_OF: return hbytes(h, &c->childof, sizeof c->childof);
    case CON_TRANSFORMATION:
    case CON_TRACK_TO:
    case CON_LOCKED_TRACK: return hbytes(h, &c->xform, sizeof c->xform);
    case CON_LIMIT_DISTANCE: return hbytes(h, &c->dist, sizeof c->dist);
    case CON_MAINTAIN_VOLUME: return hbytes(h, &c->vol, sizeof c->vol);
    case CON_ACTION: return hbytes(h, &c->act, sizeof c->act);
    case CON_CAMERA_SOLVER: return hbytes(h, &c->solver, sizeof c->solver);
    case CON_ARMATURE:
    case CON_SPLINE_IK:
        h = hfloats(h, c->list.weight, TL_CON_LIST_MAX);
        return hint(h, c->list.y_scale | c->list.xz_scale << 4 | c->list.even << 8 | c->list.use_ctrl_rot << 9);
    default: return h;
    }
}

static uint64_t unit_hash(const Armature* a, const RigArm* ra, int u) {
    uint64_t h = hint(0x51afd7ed558ccdull, a->rest_position);
    for (int k = ra->mem_start[u]; k < ra->mem_start[u + 1]; k++) {
        const Bone* b = &a->bones[ra->mem[k]];
        h = hfloats(h, &b->head.x, 3);
        h = hfloats(h, &b->tail.x, 3);
        h = hfloats(h, &b->roll, 1);
        h = hfloats(h, &b->loc.x, 3);
        h = hfloats(h, b->quat, 4);
        h = hfloats(h, &b->scale.x, 3);
        h = hint(h, b->ik_lock | b->ik_limit << 4);
        h = hfloats(h, b->ik_min, 3);
        h = hfloats(h, b->ik_max, 3);
        h = hfloats(h, b->ik_stiffness, 3);
        h = hfloats(h, &b->ik_stretch, 1);
        for (int c = 0; c < b->con_count; c++) {
            h = con_values_hash(h, &b->cons[c]);
            const ConRes* r = &ra->res[ra->res_start[ra->mem[k]] + c];
            for (int i = r->desc_of >= 0 ? r->tbone : -1, n = 0; i >= 0 && i != r->desc_of && n < 64; i = a->bones[i].parent, n++) {
                const Bone* d = &a->bones[i]; // what desc_target reads
                h = hfloats(h, &d->head.x, 3);
                h = hfloats(h, &d->tail.x, 3);
                h = hfloats(h, &d->roll, 1);
                h = hfloats(h, &d->loc.x, 3);
                h = hfloats(h, d->quat, 4);
                h = hfloats(h, &d->scale.x, 3);
            }
        }
        if (pinned(ra, ra->mem[k])) h = hfloats(hint(h, 0x50494e), ra->pin[ra->mem[k]].m, 16);
    }
    return h;
}

static uint64_t object_hash(const Scene* s, const RigRuntime* rt, int i) {
    const Object* o = &s->objects[i];
    uint64_t h = hfloats(0x9e3779b97f4a7c15ull, &o->loc.x, 3);
    h = hfloats(h, &o->rot.x, 3);
    h = hfloats(h, &o->scale.x, 3);
    if (o->parent >= 0) h = hfloats(h, o->parent_inv.m, 16);
    for (int k = rt->ocon_start[i]; k < rt->ocon_start[i + 1]; k++) {
        const BoneConstraint* c = &s->rig.ocons[k].c;
        h = con_values_hash(h, c);
        if (c->type == CON_CAMERA_SOLVER) { // follows the frame and the clip's solution
            h = hint(h, s->frame_current);
            const MovieClip* clip = solver_clip(s, c);
            h = hint(h, clip ? (int)clip->revision + 1 : 0);
        }
    }
    return h;
}

static uint64_t driver_hash(const Scene* s, const RigRuntime* rt, int d) {
    const Driver* drv = &s->rig.drivers[d];
    const DriverRt* dr = &rt->drv[d];
    uint64_t h = hint(0x7f4a7c159e3779b9ull, drv->enabled | drv->use_curve << 1 | drv->type << 2);
    float frame = (float)s->frame_current;
    h = hfloats(h, &frame, 1);
    for (int v = 0; v < drv->var_count; v++)
        for (int t = 0; t < 2; t++) {
            if (dr->src[v][t]) {
                float sv = dr_src_value(dr, v, t);
                h = hfloats(h, &sv, 1);
            }
            // Transform channels read as keyed (no edge to the target's node): their values are the input
            const DriverVar* var = &drv->vars[v];
            bool channels = var->type == DVAR_TRANSFORM ? t == 0 && var->t[0].space == DSPACE_TRANSFORM
                                                        : var->type == DVAR_DISTANCE && var->t[t].space == DSPACE_TRANSFORM;
            int o = dr->tobj[v][t];
            if (!channels || dr->src[v][t] || o < 0 || o >= s->object_count) continue;
            if (dr->tbone[v][t] >= 0) {
                const Bone* b = &s->armatures[dr->tarm[v][t]].bones[dr->tbone[v][t]];
                h = hfloats(h, &b->loc.x, 3);
                h = hfloats(h, b->quat, 4);
                h = hfloats(h, &b->scale.x, 3);
            } else {
                const Object* ob = &s->objects[o];
                h = hfloats(h, &ob->loc.x, 3);
                h = hfloats(h, &ob->rot.x, 3);
                h = hfloats(h, &ob->scale.x, 3);
            }
        }
    // The output channel as it is now: something else wrote it (the start of a drag restored, undo) re-runs the driver
    if (dr->out) {
        float ov = dr_out_value(dr);
        h = hfloats(h, &ov, 1);
    }
    h = hint(h, drv->curve.count);
    h = hint(h, drv->gen_order | drv->gen_factorised << 8 | drv->gen_additive << 9);
    h = hfloats(h, drv->gen_coef, 2 * TL_DRIVER_GEN_MAX);
    if (drv->fmod_count) h = hbytes(h, drv->fmod, sizeof drv->fmod[0] * (size_t)drv->fmod_count);
    if (drv->curve.count) h = hbytes(h, drv->curve.keys, sizeof drv->curve.keys[0] * (size_t)drv->curve.count);
    return h;
}

// --- Drivers ---

static void driver_error(DriverRt* dr, const char* msg) {
    if (!dr->error[0]) snprintf(dr->error, sizeof dr->error, "%s", msg);
    dr->ok = false;
}

// A variable without a target: shown as the driver's error, the driver still runs with 0 for it (Blender's)
static void driver_var_missing(DriverRt* dr, int v, const char* msg) {
    if (!dr->error[0]) snprintf(dr->error, sizeof dr->error, "%s", msg);
    dr->var_missing[v] = true;
}

// The typed value a driver reads or writes that rig_channel_ptr has no float for (animprop.h, rig_animprop.c)
static bool typed_resolve(Scene* s, int object, const char* bone, int channel, const char* prop, AnimPropRef* out) {
    if (channel != CH_PROP || !prop) return false;
    if (!(bone && bone[0]) && animprop_resolve(s, object, prop, out)) return true;
    return rig_prop_resolve(s, object, bone, prop, out);
}

static bool structural_prop(const char* prop) {
    const char* dot = strncmp(prop, "con", 3) == 0 ? strchr(prop, '.') : NULL;
    return dot && (strcmp(dot, ".mute") == 0 || strcmp(dot, ".use_tail") == 0 || strcmp(dot, ".chain_count") == 0);
}

static void driver_resolve(Scene* s, RigRuntime* rt, int d) {
    Driver* drv = &s->rig.drivers[d];
    DriverRt* dr = &rt->drv[d];
    memset(dr, 0, sizeof *dr);
    dr->ok = true;
    dr->out_prop = -1;
    dr->out = rig_channel_ptr(s, drv->object, drv->bone, drv->channel, drv->prop);
    if (!dr->out && typed_resolve(s, drv->object, drv->bone, drv->channel, drv->prop, &dr->oref)) {
        dr->out = (float*)dr->oref.ptr; // any animatable property (animprop.h): typed and in its range
        dr->out_typed = true;
        dr->structural = drv->channel == CH_PROP && structural_prop(drv->prop);
    }
    if (!dr->out) driver_error(dr, TR("O canal do driver não existe"));
    if (drv->channel == CH_PROP && dr->out) {
        if (strncmp(drv->prop, "con", 3) == 0 && drv->prop[3] >= '0' && drv->prop[3] <= '9') {
            const char* dot = strchr(drv->prop, '.'); // an influence or weight ("con2", "con2.w1"); the rest has its own range
            dr->out_influence = !dot || (dot[1] == 'w' && dot[2] >= '0' && dot[2] <= '9');
        }
        else dr->out_prop = rig_prop_find(s, drv->object, drv->bone, drv->prop);
        float lo, hi;
        dr->ranged = !dr->out_typed && rig_channel_range(s, drv->object, drv->bone, drv->prop, &lo, &hi);
    }
    // an expression needs no variables ("frame", Blender's #frame); the other types sum / average them
    if (drv->var_count == 0 && drv->type != DRIVER_EXPR) driver_error(dr, TR("O driver não tem variáveis"));
    const char* names[TL_DRIVER_VARS];
    for (int v = 0; v < drv->var_count; v++) {
        const DriverVar* var = &drv->vars[v];
        names[v] = var->name;
        int nt = var->type == DVAR_ROT_DIFF || var->type == DVAR_DISTANCE ? 2 : 1;
        for (int t = 0; t < 2; t++) dr->tobj[v][t] = dr->tarm[v][t] = dr->tbone[v][t] = -1;
        for (int t = 0; t < nt; t++) {
            const DriverTarget* tg = &var->t[t];
            bool single = var->type == DVAR_SINGLE_PROP || var->type == DVAR_CONTEXT;
            bool scene_prop = single && tg->object == TL_OWNER_SCENE && tg->channel == CH_PROP;
            if (!scene_prop && (tg->object < 0 || tg->object >= s->object_count)) {
                char msg[96];
                snprintf(msg, sizeof msg, TR("A variável '%s' não tem alvo"), var->name);
                driver_var_missing(dr, v, msg);
                continue;
            }
            if (single) {
                dr->src[v][t] = tg->object >= 0 ? rig_channel_ptr(s, tg->object, tg->bone, tg->channel, tg->prop) : NULL;
                if (!dr->src[v][t] && typed_resolve(s, tg->object, tg->bone, tg->channel, tg->prop, &dr->sref[v][t])) {
                    dr->src[v][t] = (const float*)dr->sref[v][t].ptr;
                    dr->src_typed[v][t] = true;
                }
                if (!dr->src[v][t]) {
                    char msg[96];
                    snprintf(msg, sizeof msg, TR("A variável '%s' lê um canal que não existe"), var->name);
                    driver_var_missing(dr, v, msg);
                }
                continue;
            }
            dr->tobj[v][t] = tg->object;
            if (tg->bone[0]) {
                int slot = object_arm_slot(s, tg->object);
                int b = slot >= 0 ? armature_find_bone(&s->armatures[slot], tg->bone) : -1;
                if (b < 0) {
                    char msg[96];
                    snprintf(msg, sizeof msg, TR("A variável '%s' aponta para um osso que não existe"), var->name);
                    driver_var_missing(dr, v, msg);
                    dr->tobj[v][t] = -1;
                    continue;
                }
                dr->tarm[v][t] = slot;
                dr->tbone[v][t] = b;
            }
        }
    }
    drv->invalid = false; // Blender clears it when it builds the relations (the file's flag too); a missing target sets it again
    if (drv->type == DRIVER_EXPR && dr->ok) {
        char err[128];
        if (!driver_expr_compile(drv->expr, names, drv->var_count, &dr->expr, err, sizeof err)) driver_error(dr, err);
    }
}

// The matrix of a driver variable's target in a space.
static mat4 dvar_matrix(const Ctx* x, const DriverRt* dr, int v, int t, int space) {
    Scene* s = x->s;
    int obj = dr->tobj[v][t];
    const Object* o = &s->objects[obj];
    if (dr->tbone[v][t] >= 0) {
        const Armature* a = &s->armatures[dr->tarm[v][t]];
        int i = dr->tbone[v][t];
        const Bone* b = &a->bones[i];
        switch (space) {
        case DSPACE_TRANSFORM: return chan_matrix(b);
        case DSPACE_LOCAL: return armature_pose_to_local(a, i, b->pose);
        case DSPACE_POSE: return b->pose;
        default: return mat4_mul(object_matrix(o), b->pose);
        }
    }
    switch (space) {
    case DSPACE_TRANSFORM: return object_local_matrix(o);
    case DSPACE_LOCAL: return mat4_mul(inv_or_identity(obj_parent_of(x, obj)), object_matrix(o));
    default: return object_matrix(o);
    }
}

// A Transform Channel's value of a matrix (Blender's dvar_eval_transChan). auto_order: the Euler order of "Auto" (the
// target bone's own, RotOrder; XYZ for quaternion bones and objects).
static float transform_value(mat4 m, int transform, int rot_mode, int auto_order) {
    if (transform <= DT_LOC_Z) return v3_get(mat_pos(m), transform - DT_LOC_X);
    if (transform >= DT_SCALE_X) {
        vec3 sc = mat_scale_of(m);
        if (transform == DT_SCALE_AVG) return cbrtf(sc.x * sc.y * sc.z);
        return v3_get(sc, transform - DT_SCALE_X);
    }
    mat4 r = rot_of(m);
    int order = rot_mode == DROT_EULER ? auto_order : rot_mode >= DROT_EULER_XYZ && rot_mode <= DROT_EULER_ZYX
                                                          ? ROT_ORDER_XYZ + (rot_mode - DROT_EULER_XYZ) : 0;
    if (order && transform != DT_ROT_W) {
        vec3 e = order == ROT_ORDER_XYZ ? euler_best(r) : euler_order_from_mat(r, order);
        return v3_get(e, transform - DT_ROT_X);
    }
    float q[4];
    quat_from_mat4(r, q);
    if (q[0] < 0.0f)
        for (int k = 0; k < 4; k++) q[k] = -q[k];
    if (rot_mode == DROT_QUATERNION || transform == DT_ROT_W || order) return transform == DT_ROT_W ? q[0] : q[1 + transform - DT_ROT_X];
    // swing and twist: the twist about the axis, the swing's other components as 2 asin (Blender's pseudo-angles)
    int axis = rot_mode == DROT_SWING_TWIST_X ? 0 : rot_mode == DROT_SWING_TWIST_Z ? 2 : 1;
    float t = atan2f(q[1 + axis], q[0]);
    if (transform - DT_ROT_X == axis) return 2.0f * t;
    float ti[4] = { cosf(t), 0.0f, 0.0f, 0.0f }, sw[4];
    ti[1 + axis] = -sinf(t);
    quat_mul(q, ti, sw);
    return 2.0f * asinf(clampf(sw[1 + transform - DT_ROT_X], -1.0f, 1.0f));
}

static float dvar_position_dist(const Ctx* x, const DriverRt* dr, const DriverVar* var, int v) {
    vec3 p[2];
    for (int t = 0; t < 2; t++) {
        int space = var->t[t].space;
        if (space == DSPACE_TRANSFORM) {
            const Object* o = &x->s->objects[dr->tobj[v][t]];
            p[t] = dr->tbone[v][t] >= 0 ? x->s->armatures[dr->tarm[v][t]].bones[dr->tbone[v][t]].loc : o->loc;
        } else {
            p[t] = mat_pos(dvar_matrix(x, dr, v, t, space));
        }
    }
    return v3_len(v3_sub(p[0], p[1]));
}

static float dvar_rot_diff(const Ctx* x, const DriverRt* dr, int v) {
    float q[2][4];
    for (int t = 0; t < 2; t++) quat_from_mat4(rot_of(dvar_matrix(x, dr, v, t, DSPACE_WORLD)), q[t]);
    float inv[4], d[4];
    quat_conjugate(q[0], inv);
    quat_mul(inv, q[1], d);
    float ang = fabsf(2.0f * acosf(clampf(d[0], -1.0f, 1.0f)));
    return ang > TL_PI ? 2.0f * TL_PI - ang : ang;
}

// The Generator modifier of a driver's curve (Blender's fcm_generator_evaluate) at the driver's value x.
float driver_generator(const Driver* drv, float x, float value) {
    int n = drv->gen_order < TL_DRIVER_GEN_MAX ? drv->gen_order : TL_DRIVER_GEN_MAX;
    float r;
    if (drv->gen_factorised) {
        r = 1.0f;
        for (int i = 0; i < n; i++) r *= drv->gen_coef[2 * i] * x + drv->gen_coef[2 * i + 1];
    } else {
        r = 0.0f;
        float p = 1.0f;
        for (int i = 0; i <= n; i++, p *= x) r += drv->gen_coef[i] * p;
    }
    return drv->gen_additive ? value + r : r;
}

// Blender's eval_fmodifier_influence
static float fmod_influence(const DriverFMod* m, float t) {
    float inf = m->use_influence ? m->influence : 1.0f;
    if (m->use_range) {
        float a = m->range[0], b = m->range[1];
        if (t < a || t > b) return 0.0f;
        if (m->range[2] != 0.0f && t <= a + m->range[2]) return inf * (t - a) / m->range[2];
        if (m->range[3] != 0.0f && t >= b - m->range[3]) return inf * (t - b) / -m->range[3];
    }
    return inf;
}

static bool fmod_in_range(const DriverFMod* m, float t) { return !m->use_range || (t >= m->range[0] && t <= m->range[1]); }

static float fmod_value(const DriverFMod* m, float t, float v) {
    switch (m->type) {
    case DFM_GENERATOR: {
        float r;
        int n = m->order;
        if (m->mode == 1) {
            r = 1.0f;
            for (int i = 0; i < n && 2 * i + 1 < 8; i++) r *= m->p[2 * i] * t + m->p[2 * i + 1];
        } else {
            r = 0.0f;
            float pw = 1.0f;
            for (int i = 0; i <= n && i < 8; i++, pw *= t) r += m->p[i] * pw;
        }
        return m->additive ? v + r : r;
    }
    case DFM_FN_GENERATOR: {
        double arg = (double)m->p[1] * t + m->p[2], f;
        switch (m->mode) {
        case DFN_COS: f = cos(arg); break;
        case DFN_TAN: f = tan(arg); break;
        case DFN_SQRT:
            if (arg < 0.0) return v;
            f = sqrt(arg);
            break;
        case DFN_LN:
            if (arg <= 0.0) return v;
            f = log(arg);
            break;
        case DFN_SINC: f = arg != 0.0 ? sin(TL_PI * arg) / (TL_PI * arg) : 1.0; break;
        default: f = sin(arg); break;
        }
        float r = m->p[0] * (float)f + m->p[3];
        return m->additive ? v + r : r;
    }
    case DFM_LIMITS:
        if ((m->use & 4) && v < m->p[2]) v = m->p[2];
        if ((m->use & 8) && v > m->p[3]) v = m->p[3];
        return v;
    case DFM_ENVELOPE: {
        int n = m->env_count;
        if (n <= 0) return v;
        float lo, hi;
        if (m->env[0][0] >= t) lo = m->env[0][1], hi = m->env[0][2];
        else if (m->env[n - 1][0] <= t) lo = m->env[n - 1][1], hi = m->env[n - 1][2];
        else {
            lo = m->env[0][1], hi = m->env[0][2];
            for (int i = 0; i + 1 < n; i++)
                if (m->env[i][0] <= t && m->env[i + 1][0] >= t) {
                    float d = m->env[i + 1][0] - m->env[i][0], a = d != 0.0f ? (t - m->env[i][0]) / d : 0.0f;
                    lo = (1.0f - a) * m->env[i][1] + a * m->env[i + 1][1];
                    hi = (1.0f - a) * m->env[i][2] + a * m->env[i + 1][2];
                    break;
                }
        }
        float range = m->p[2] - m->p[1];
        if (range == 0.0f) return v;
        float fac = (v - (m->p[0] + m->p[1])) / range;
        return lo + fac * (hi - lo);
    }
    default: return v;
    }
}

float driver_curve_value(const Driver* drv, float x) {
    // the time modifiers, last to first, move where the curve is read
    float t = x;
    for (int i = drv->fmod_count - 1; i >= 0; i--) {
        const DriverFMod* m = &drv->fmod[i];
        if (m->mute || !fmod_in_range(m, t)) continue;
        float nt = t;
        if (m->type == DFM_STEPPED) {
            if ((m->use & 1) && t < m->p[2]) continue;
            if ((m->use & 2) && t > m->p[3]) continue;
            if (m->p[0] == 0.0f) continue;
            nt = (float)(int)((t - m->p[1]) / m->p[0]) * m->p[0] + m->p[1];
        } else if (m->type == DFM_LIMITS) {
            if ((m->use & 1) && t <= m->p[0]) nt = m->p[0];
            if ((m->use & 2) && t >= m->p[1]) nt = m->p[1];
        } else {
            continue;
        }
        float inf = fmod_influence(m, t);
        t = inf * nt + (1.0f - inf) * t;
    }
    float v;
    if (drv->use_curve && drv->curve.count) {
        const FCurve* c = &drv->curve;
        float first = c->keys[0].frame, last = c->keys[c->count - 1].frame, period = last - first;
        bool cyc = (c->post == EXTRAP_CYCLE || c->post == EXTRAP_CYCLE_OFFSET) && c->count >= 2 && period > 0.0f;
        double n = cyc && t > last ? (double)(t - first) / period : 0.0;
        if (n > 0.0 && n == floor(n)) { // Blender's Cycles: the exact end of a cycle is the last key, not the next's first
            v = fcurve_eval(c, last);
            if (c->post == EXTRAP_CYCLE_OFFSET) v += (float)(n - 1.0) * (c->keys[c->count - 1].value - c->keys[0].value);
        } else {
            v = fcurve_eval(c, t);
        }
    } else { // no keys: the driver's value, unless a modifier restricted to a range is out of it
        v = x;
        for (int i = 0; i < drv->fmod_count; i++)
            if (drv->fmod[i].use_range && !fmod_in_range(&drv->fmod[i], x)) v = 0.0f;
    }
    if (drv->gen_order) v = driver_generator(drv, t, v);
    for (int i = 0; i < drv->fmod_count; i++) {
        const DriverFMod* m = &drv->fmod[i];
        if (m->mute || m->type == DFM_STEPPED || !fmod_in_range(m, t)) continue;
        float nv = fmod_value(m, t, v), inf = fmod_influence(m, t);
        v = inf * nv + (1.0f - inf) * v;
    }
    return v;
}

static bool eval_driver(Ctx* x, int d) {
    Scene* s = x->s;
    Driver* drv = &s->rig.drivers[d];
    DriverRt* dr = &x->rt->drv[d];
    if (!drv->enabled || !dr->ok || !dr->out) return false;
    // A variable with no target (a bone that is not there): Blender's driver runs once with it 0, flags itself invalid
    // and then leaves the value alone (a key or a slider set by hand stays) until its relations are built again
    bool missing = false;
    for (int v = 0; v < drv->var_count; v++) missing |= dr->var_missing[v];
    if (missing && drv->invalid) return false;
    if (missing) drv->invalid = true;
    float vals[TL_DRIVER_VARS];
    for (int v = 0; v < drv->var_count; v++) {
        const DriverVar* var = &drv->vars[v];
        float val = 0.0f;
        if (dr->var_missing[v]) {
            vals[v] = dr->var_value[v] = 0.0f;
            continue;
        }
        switch (var->type) {
        case DVAR_SINGLE_PROP:
        case DVAR_CONTEXT: val = dr_src_value(dr, v, 0); break;
        case DVAR_TRANSFORM:
            val = transform_value(dvar_matrix(x, dr, v, 0, var->t[0].space), var->t[0].transform, var->rot_mode,
                                  dr->tbone[v][0] >= 0 && s->armatures[dr->tarm[v][0]].bones[dr->tbone[v][0]].rot_order > 0
                                      ? s->armatures[dr->tarm[v][0]].bones[dr->tbone[v][0]].rot_order : ROT_ORDER_XYZ);
            break;
        case DVAR_ROT_DIFF: val = dvar_rot_diff(x, dr, v); break;
        case DVAR_DISTANCE: val = dvar_position_dist(x, dr, var, v); break;
        default: break;
        }
        vals[v] = dr->var_value[v] = val;
    }
    float raw = 0.0f;
    int n = drv->var_count;
    switch (drv->type) {
    case DRIVER_AVERAGE:
    case DRIVER_SUM:
        for (int v = 0; v < n; v++) raw += vals[v];
        if (drv->type == DRIVER_AVERAGE && n) raw /= (float)n;
        break;
    case DRIVER_MIN:
    case DRIVER_MAX:
        raw = n ? vals[0] : 0.0f;
        for (int v = 1; v < n; v++) raw = drv->type == DRIVER_MIN ? fminf(raw, vals[v]) : fmaxf(raw, vals[v]);
        break;
    default: {
        bool ok = true;
        raw = driver_expr_eval(&dr->expr, vals, x->frame, &ok);
        dr->eval_error = !ok;
        if (!ok) return false; // Blender leaves the channel as it was
        break;
    }
    }
    dr->raw = raw;
    float value = driver_curve_value(drv, raw);
    if (drv->round == DROUND_BOOL) value = value > 1.0f - FLT_EPSILON ? 1.0f : 0.0f; // an int / bool Tlender keeps as a float
    else if (drv->round == DROUND_INT && isfinite(value)) {
        value = truncf(value);
        if (drv->round_hi > drv->round_lo) value = clampf(value, drv->round_lo, drv->round_hi);
    }
    if (dr->out_prop >= 0 && dr->out_prop < s->rig.prop_count) {
        // as a typed property (animprop_quantize_driven): Blender's write of a driver's value, not the keys' rounding
        const CustomProp* p = &s->rig.props[dr->out_prop];
        if (p->type == PROP_BOOL) value = value > 1.0f - FLT_EPSILON ? 1.0f : 0.0f;
        else if (p->type == PROP_INT && isfinite(value)) value = truncf(value);
        value = rig_prop_clamp(p, value);
    } else if (dr->out_influence) value = clampf(value, 0.0f, 1.0f);
    float lo, hi;
    if (dr->ranged && rig_channel_range(s, drv->object, drv->bone, drv->prop, &lo, &hi)) value = clampf(value, lo, hi);
    if (dr->out_typed) {
        dr->value = animprop_quantize_driven(&dr->oref, value);
        return animprop_set(s, &dr->oref, dr->value);
    }
    dr->value = value;
    bool changed = *dr->out != value;
    *dr->out = value;
    return changed;
}

// --- Build ---

static int unit_node(const RigRuntime* rt, const int* unit_base, int slot, const Scene* s, int bone) {
    if (slot < 0 || bone < 0 || !rt->arm_rig[slot]) return -1;
    const RigArm* ra = rt->arm_rig[slot];
    if (bone >= ra->nb) return -1;
    (void)s;
    return unit_base[slot] + ra->unit_of[bone];
}

static void cycle_append(RigRuntime* rt, const char* text) {
    size_t used = strlen(rt->cycle_text);
    if (used + strlen(text) + 3 >= sizeof rt->cycle_text) return;
    snprintf(rt->cycle_text + used, sizeof rt->cycle_text - used, "%s%s", used ? ", " : "", text);
}

static void build(Scene* s, RigRuntime* rt, uint64_t key) {
    runtime_clear(rt);
    rt->builds++;
    rt->key = key;
    rt->built = true;
    int no = s->object_count, nd = s->rig.driver_count, nslot = s->armature_cap;
    NameMap names = { 0 };
    namemap_build(&names, s);
    rt->obj_count = no;
    rt->obj_parent = malloc(sizeof(mat4) * (size_t)(no ? no : 1));
    rt->obj_cycle = calloc((size_t)(no ? no : 1), 1);
    free(rt->hung); // the list of this build (rig_evaluate)
    rt->hung = NULL;
    rt->hung_n = 0;
    rt->node_of_obj = malloc(sizeof(int) * (size_t)(no ? no : 1));
    rt->ocon_start = calloc((size_t)no + 2, sizeof(int));
    rt->arm_cap = nslot;
    rt->arm_rig = calloc((size_t)(nslot ? nslot : 1), sizeof(RigArm*));
    rt->drv_count = nd;
    rt->drv = calloc((size_t)(nd ? nd : 1), sizeof(DriverRt));
    rt->ocres = calloc((size_t)(s->rig.ocon_count ? s->rig.ocon_count : 1), sizeof(ConRes));
    int* unit_base = calloc((size_t)(nslot ? nslot : 1), sizeof(int));
    uint8_t* relevant = calloc((size_t)(no ? no : 1), 1);
    if (!rt->obj_parent || !rt->obj_cycle || !rt->node_of_obj || !rt->ocon_start || !rt->arm_rig || !rt->drv ||
        !rt->ocres || !unit_base || !relevant) {
        free(unit_base);
        free(relevant);
        free(names.slot);
        runtime_clear(rt);
        return;
    }
    for (int i = 0; i < no; i++) rt->obj_parent[i] = mat4_identity();
    // Object constraints as one run per object, in the objects' order (ocon_start below). A file saved with them in
    // the order they were added, or copies appended at the end, are put in order here, each stack keeping its own.
    for (int k = 1; k < s->rig.ocon_count; k++) {
        if (s->rig.ocons[k - 1].object <= s->rig.ocons[k].object) continue;
        ObjConstraint moved = s->rig.ocons[k];
        int j = k;
        for (; j > 0 && s->rig.ocons[j - 1].object > moved.object; j--) s->rig.ocons[j] = s->rig.ocons[j - 1];
        s->rig.ocons[j] = moved;
    }
    for (int k = 0; k < s->rig.ocon_count; k++) {
        int o = s->rig.ocons[k].object;
        if (o >= 0 && o < no) rt->ocon_start[o + 1]++;
    }
    for (int i = 0; i < no; i++) rt->ocon_start[i + 1] += rt->ocon_start[i];
    // Plans of the armatures (with their objects: the first object using each).
    for (int i = 0; i < no; i++) {
        int slot = object_arm_slot(s, i);
        if (slot < 0 || rt->arm_rig[slot]) continue;
        Armature* a = &s->armatures[slot];
        RigArm* ra = rigarm_build(s, &names, slot, i, a, arm_key(a));
        armature_rig_free(a);
        a->rig = ra;
        rt->arm_rig[slot] = ra;
    }
    int nu = 0;
    for (int slot = 0; slot < nslot; slot++) {
        unit_base[slot] = nd + no + nu;
        if (rt->arm_rig[slot]) nu += rt->arm_rig[slot]->unit_count;
    }
    rt->units = nu;
    int total = nd + no + nu;
    // Object constraint targets
    for (int k = 0; k < s->rig.ocon_count; k++) {
        const BoneConstraint* c = &s->rig.ocons[k].c;
        ConRes* r = &rt->ocres[k];
        r->tarm = r->tarm_obj = r->tobj = r->tbone = r->pole = r->action = r->desc_of = -1;
        r->sobj = r->sarm = r->sbone = -1;
        r->cache = mat4_identity();
        if (c->space_obj[0] && (c->owner_space == CON_SPACE_CUSTOM || c->target_space == CON_SPACE_CUSTOM)) {
            int so = namemap_find(&names, c->space_obj);
            if (so >= 0) {
                r->sobj = so;
                r->sarm = object_arm_slot(s, so);
                r->sbone = r->sarm >= 0 && c->space_bone[0] ? armature_find_bone(&s->armatures[r->sarm], c->space_bone) : -1;
            }
        }
        if (c->type == CON_ACTION) {
            r->action = scene_find_action(s, c->act.action);
            if (r->action < 0) continue;
        }
        if (!constraint_has_target(c->type)) {
            r->ok = true;
            continue;
        }
        int o = namemap_find(&names, c->target_obj);
        if (o < 0 || o == s->rig.ocons[k].object) continue;
        int slot = object_arm_slot(s, o);
        if (slot >= 0 && c->target[0]) {
            r->tarm = slot;
            r->tarm_obj = o;
            r->tbone = armature_find_bone(&s->armatures[slot], c->target);
            r->ok = r->tbone >= 0;
        } else {
            r->tobj = o;
            r->ok = true;
        }
    }
    // Drivers
    for (int d = 0; d < nd; d++) driver_resolve(s, rt, d);
    // Edges
    Edges e = { 0 };
#define OBJ_NODE(i) (nd + (i))
    for (int i = 0; i < no; i++) {
        const Object* o = &s->objects[i];
        if (o->parent >= 0 && o->parent < no && o->parent != i) {
            relevant[i] = relevant[o->parent] = 1;
            edge_add(&e, OBJ_NODE(o->parent), OBJ_NODE(i));
            if (o->parent_type == PARENT_BONE) {
                int slot = object_arm_slot(s, o->parent);
                int b = slot >= 0 ? armature_find_bone(&s->armatures[slot], o->parent_bone) : -1;
                if (b >= 0 && s->armatures[slot].bones[b].con_count > 0) { // its pose may come after its node (rig_evaluate)
                    if (!rt->hung) rt->hung = malloc(sizeof *rt->hung * (size_t)(no ? no : 1));
                    if (rt->hung) rt->hung[rt->hung_n++] = i;
                }
                edge_add(&e, unit_node(rt, unit_base, slot, s, b), OBJ_NODE(i));
                // and after the bones its constraints read (an IK toward another bone of the rig is solved once that bone
                // is in place, possibly in a later unit): a piston's cylinder hung on a bone whose IK aims at its partner
                // read the bone before the IK (the NovaBandit FNAF rigs: the cylinders up to 1.3 m off)
                const Armature* pa = slot >= 0 ? &s->armatures[slot] : NULL;
                for (int k = 0; pa && b >= 0 && k < pa->bones[b].con_count; k++) {
                    const BoneConstraint* c = &pa->bones[b].cons[k];
                    int t = c->target[0] ? armature_find_bone(pa, c->target) : -1;
                    int pl = c->pole[0] ? armature_find_bone(pa, c->pole) : -1;
                    if (t >= 0 && t != b) edge_add(&e, unit_node(rt, unit_base, slot, s, t), OBJ_NODE(i));
                    if (pl >= 0 && pl != b) edge_add(&e, unit_node(rt, unit_base, slot, s, pl), OBJ_NODE(i));
                }
            }
        }
        if (rt->ocon_start[i + 1] > rt->ocon_start[i]) relevant[i] = 1;
        for (int k = rt->ocon_start[i]; k < rt->ocon_start[i + 1]; k++) {
            const ConRes* r = &rt->ocres[k];
            if (!r->ok) continue;
            if (r->tobj >= 0) {
                relevant[r->tobj] = 1;
                edge_add(&e, OBJ_NODE(r->tobj), OBJ_NODE(i));
            }
            if (r->tarm_obj >= 0) {
                relevant[r->tarm_obj] = 1;
                edge_add(&e, OBJ_NODE(r->tarm_obj), OBJ_NODE(i));
                edge_add(&e, unit_node(rt, unit_base, r->tarm, s, r->tbone), OBJ_NODE(i));
            }
        }
    }
    for (int slot = 0; slot < nslot; slot++) {
        RigArm* ra = rt->arm_rig[slot];
        if (!ra) continue;
        const Armature* a = &s->armatures[slot];
        relevant[ra->object] = 1;
        for (int b = 0; b < a->bone_count; b++) {
            int u = unit_base[slot] + ra->unit_of[b];
            if (a->bones[b].parent >= 0) edge_add(&e, unit_base[slot] + ra->unit_of[a->bones[b].parent], u);
            bool any = false;
            for (int k = 0; k < a->bones[b].con_count; k++) {
                const ConRes* r = &ra->res[ra->res_start[b] + k];
                if (!a->bones[b].cons[k].enabled || !r->ok) continue;
                any = true;
                int ts = r->tarm >= 0 ? r->tarm : slot;
                if (r->tbone >= 0 && r->desc_of < 0) edge_add(&e, unit_node(rt, unit_base, ts, s, r->tbone), u);
                if (r->pole >= 0) edge_add(&e, unit_node(rt, unit_base, ts, s, r->pole), u);
                for (int j = 0; j < r->list_count; j++) edge_add(&e, unit_node(rt, unit_base, ts, s, r->list[j]), u);
                if (r->tobj >= 0) {
                    relevant[r->tobj] = 1;
                    edge_add(&e, OBJ_NODE(r->tobj), u);
                }
                if (r->tarm_obj >= 0 && r->tarm_obj != ra->object) {
                    relevant[r->tarm_obj] = 1;
                    edge_add(&e, OBJ_NODE(r->tarm_obj), u);
                }
            }
            if (any) edge_add(&e, OBJ_NODE(ra->object), u); // world spaces need the armature object's matrix
        }
    }
    // Driver edges: writer -> reader of the same value, sources -> driver, driver -> the owner of its channel. The
    // Euler channels of one bone share its quaternion: their drivers run one after the other.
    rt->structural = false;
    for (int d = 0; d < nd; d++) {
        const Driver* drv = &s->rig.drivers[d];
        const DriverRt* dr = &rt->drv[d];
        if (!dr->ok) continue;
        rt->structural |= dr->structural;
        if (dr->out_typed && dr->oref.store == APS_BONE_EULER)
            for (int w = d + 1; w < nd; w++)
                if (rt->drv[w].ok && rt->drv[w].out_typed && rt->drv[w].oref.store == APS_BONE_EULER && rt->drv[w].oref.ptr == dr->oref.ptr) {
                    edge_add(&e, d, w);
                    break;
                }
        int oslot = drv->bone[0] ? object_arm_slot(s, drv->object) : -1;
        int ob = oslot >= 0 ? armature_find_bone(&s->armatures[oslot], drv->bone) : -1;
        if (drv->object >= 0) { // the scene's own properties (TL_OWNER_SCENE) have no node
            int owner = ob >= 0 ? unit_node(rt, unit_base, oslot, s, ob) : OBJ_NODE(drv->object);
            relevant[drv->object] = 1;
            edge_add(&e, d, owner);
        }
        for (int v = 0; v < drv->var_count; v++) {
            const DriverVar* var = &drv->vars[v];
            for (int t = 0; t < 2; t++) {
                if (dr->src[v][t]) {
                    for (int w = 0; w < nd; w++)
                        if (w != d && rt->drv[w].out == dr->src[v][t]) edge_add(&e, w, d);
                    continue;
                }
                int o = dr->tobj[v][t];
                if (o < 0) continue;
                relevant[o] = 1;
                bool channels_only = var->type == DVAR_TRANSFORM ? var->t[0].space == DSPACE_TRANSFORM
                                     : var->type == DVAR_DISTANCE && var->t[t].space == DSPACE_TRANSFORM;
                if (channels_only) { // the keyed channels: only drivers writing them come first
                    for (int w = 0; w < nd; w++) {
                        const Driver* wd = &s->rig.drivers[w];
                        bool chan = wd->channel < CH_PROP || (rt->drv[w].out_typed && rt->drv[w].oref.store == APS_BONE_EULER);
                        if (w != d && wd->object == o && chan && strcmp(wd->bone, var->t[t].bone) == 0)
                            edge_add(&e, w, d);
                    }
                    continue;
                }
                edge_add(&e, OBJ_NODE(o), d);
                if (dr->tbone[v][t] >= 0) edge_add(&e, unit_node(rt, unit_base, dr->tarm[v][t], s, dr->tbone[v][t]), d);
            }
        }
    }
#undef OBJ_NODE
    // Order
    int* order = malloc(sizeof(int) * (size_t)(total ? total : 1));
    uint8_t* cyc = calloc((size_t)(total ? total : 1), 1);
    if (!order || !cyc || e.failed) {
        free(order);
        free(cyc);
        free(e.from);
        free(e.to);
        free(unit_base);
        free(relevant);
        free(names.slot);
        runtime_clear(rt);
        return;
    }
    rt->cycles = topo_sort(total, &e, order, cyc);
    // Nodes in the order: drivers that only read properties first (the batch), then the rest; objects that take no
    // part in the rig are left out (their parent matrix is the identity).
    rt->node = malloc(sizeof(RigNode) * (size_t)(total ? total : 1));
    int* pos = malloc(sizeof(int) * (size_t)(total ? total : 1));
    if (!rt->node || !pos) {
        free(pos);
        free(order);
        free(cyc);
        free(e.from);
        free(e.to);
        free(unit_base);
        free(relevant);
        free(names.slot);
        runtime_clear(rt);
        return;
    }
    for (int i = 0; i < total; i++) pos[i] = -1;
    int n = 0;
    for (int d = 0; d < nd; d++) {
        DriverRt* dr = &rt->drv[d];
        const Driver* drv = &s->rig.drivers[d];
        bool batch = dr->ok && !cyc[d];
        for (int v = 0; v < drv->var_count && batch; v++) {
            batch = (drv->vars[v].type == DVAR_SINGLE_PROP || drv->vars[v].type == DVAR_CONTEXT) && dr->src[v][0];
            for (int w = 0; w < nd && batch; w++) batch = rt->drv[w].out != dr->src[v][0];
        }
        dr->batch = batch;
        if (batch) {
            pos[d] = n;
            rt->node[n++] = (RigNode){ NODE_DRIVER, d, 0 };
        }
    }
    rt->batch_count = n;
    for (int i = 0; i < no; i++) {
        rt->node_of_obj[i] = -1;
        if (!relevant[i]) s->objects[i].parent_mat = mat4_identity();
    }
    for (int k = 0; k < total; k++) {
        int id = order[k];
        if (pos[id] >= 0) continue;
        if (id < nd) {
            rt->node[n] = (RigNode){ NODE_DRIVER, id, 0 };
        } else if (id < nd + no) {
            if (!relevant[id - nd]) continue;
            rt->node[n] = (RigNode){ NODE_OBJECT, id - nd, 0 };
            rt->node_of_obj[id - nd] = n;
            rt->obj_cycle[id - nd] = cyc[id];
        } else {
            int slot = 0;
            while (slot + 1 < nslot && (!rt->arm_rig[slot] || id >= unit_base[slot] + rt->arm_rig[slot]->unit_count)) slot++;
            rt->node[n] = (RigNode){ NODE_UNIT, slot, id - unit_base[slot] };
        }
        pos[id] = n++;
    }
    rt->node_count = n;
    // Each armature evaluates its units in the scene's order (also when on its own).
    for (int slot = 0; slot < nslot; slot++) {
        RigArm* ra = rt->arm_rig[slot];
        if (!ra) continue;
        int w = 0;
        for (int k = 0; k < n; k++)
            if (rt->node[k].kind == NODE_UNIT && rt->node[k].a == slot) ra->order[w++] = rt->node[k].b;
        for (int b = 0; b < ra->nb; b++) ra->cycle[b] = cyc[unit_base[slot] + ra->unit_of[b]] ? 1 : 0;
        mark_desc_cycles(ra, &s->armatures[slot]);
    }
    // Predecessors by position (for the dirty flags).
    rt->pred_start = calloc((size_t)n + 2, sizeof(int));
    rt->pred = malloc(sizeof(int) * (size_t)(e.count ? e.count : 1));
    rt->changed = calloc((size_t)(n ? n : 1), 1);
    rt->hash = calloc((size_t)(n ? n : 1), sizeof(uint64_t));
    if (rt->pred_start && rt->pred && rt->changed && rt->hash) {
        for (int k = 0; k < e.count; k++)
            if (pos[e.from[k]] >= 0 && pos[e.to[k]] >= 0) rt->pred_start[pos[e.to[k]] + 1]++;
        for (int k = 0; k < n; k++) rt->pred_start[k + 1] += rt->pred_start[k];
        int* fill = calloc((size_t)n + 1, sizeof(int));
        if (fill) {
            for (int k = 0; k < e.count; k++) {
                int f = pos[e.from[k]], t = pos[e.to[k]];
                if (f >= 0 && t >= 0) rt->pred[rt->pred_start[t] + fill[t]++] = f;
            }
            free(fill);
        }
    }
    // Parallel evaluation: the successors of each node and the scheduler's arrays, sized once here. It runs only on a
    // graph without cycles whose order has every predecessor first (the serial order is then one of its schedules)
    // and where no two drivers write one value, so each node computes what it computes in the serial loop.
    rt->succ_start = calloc((size_t)n + 2, sizeof(int));
    rt->succ = malloc(sizeof(int) * (size_t)(e.count ? e.count : 1));
    rt->npred = malloc(sizeof(int32_t) * (size_t)(n ? n : 1));
    rt->remaining = malloc(sizeof(int32_t) * (size_t)(n ? n : 1));
    rt->queue = malloc(sizeof(int) * (size_t)(n ? n : 1));
    rt->qready = malloc(sizeof(int32_t) * (size_t)(n ? n : 1));
    rt->parallel_ok = rt->pred_start && rt->pred && rt->succ_start && rt->succ && rt->npred && rt->remaining &&
                      rt->queue && rt->qready && rt->cycles == 0 && n >= RIG_PARALLEL_MIN_NODES;
    for (int k = 0; k < n && rt->parallel_ok; k++) {
        rt->npred[k] = rt->pred_start[k + 1] - rt->pred_start[k];
        for (int p = rt->pred_start[k]; p < rt->pred_start[k + 1]; p++) {
            if (rt->pred[p] >= k) rt->parallel_ok = false;
            rt->succ_start[rt->pred[p] + 1]++;
        }
    }
    for (int d = 0; d < nd && rt->parallel_ok; d++)
        for (int w = d + 1; w < nd && rt->parallel_ok; w++)
            if (rt->drv[d].ok && rt->drv[d].out && rt->drv[d].out == rt->drv[w].out) rt->parallel_ok = false;
    // A driven property whose change asks for more (animprop_set marks the scene: modifiers, visibility) runs serially
    for (int d = 0; d < nd && rt->parallel_ok; d++)
        if (rt->drv[d].out_typed && (rt->drv[d].oref.dirty & (APD_MODS | APD_VISIBILITY))) rt->parallel_ok = false;
    if (rt->parallel_ok) {
        for (int k = 0; k < n; k++) rt->succ_start[k + 1] += rt->succ_start[k];
        int* fill = calloc((size_t)n + 1, sizeof(int));
        if (fill) {
            for (int k = 0; k < n; k++)
                for (int p = rt->pred_start[k]; p < rt->pred_start[k + 1]; p++)
                    rt->succ[rt->succ_start[rt->pred[p]] + fill[rt->pred[p]]++] = k;
            free(fill);
        } else {
            rt->parallel_ok = false;
        }
    }
    // Readable list of what is in a cycle.
    for (int id = 0; id < total && rt->cycles; id++) {
        if (!cyc[id]) continue;
        char txt[160];
        if (id < nd) {
            const Driver* drv = &s->rig.drivers[id];
            char lbl[128];
            rig_channel_label(s, drv->object, drv->bone, drv->channel, drv->prop, lbl, sizeof lbl);
            snprintf(txt, sizeof txt, "%s %s", TR("driver"), lbl);
        } else if (id < nd + no) {
            snprintf(txt, sizeof txt, "%s", s->objects[id - nd].name);
        } else {
            int slot = 0;
            while (slot + 1 < nslot && (!rt->arm_rig[slot] || id >= unit_base[slot] + rt->arm_rig[slot]->unit_count)) slot++;
            const RigArm* ra = rt->arm_rig[slot];
            int u = id - unit_base[slot];
            snprintf(txt, sizeof txt, "%s > %s", s->objects[ra->object].name,
                     s->armatures[slot].bones[ra->mem[ra->mem_start[u]]].name);
        }
        cycle_append(rt, txt);
    }
    rt->hash_valid = false;
    free(pos);
    free(order);
    free(cyc);
    free(e.from);
    free(e.to);
    free(unit_base);
    free(relevant);
    free(names.slot);
}

// --- Evaluation ---

static float mat4_max_diff(mat4 a, mat4 b) {
    float d = 0.0f;
    for (int q = 0; q < 16; q++) d = fmaxf(d, fabsf(a.m[q] - b.m[q]));
    return d;
}

static void eval_object(Ctx* x, int i) {
    Scene* s = x->s;
    RigRuntime* rt = x->rt;
    Object* o = &s->objects[i];
    if (o->parent >= s->object_count || o->parent == i) o->parent = -1;
    mat4 p = mat4_identity();
    if (o->parent >= 0 && !rt->obj_cycle[i]) p = mat4_mul(scene_parent_world(s, o), o->parent_inv);
    rt->obj_parent[i] = p;
    o->parent_mat = p;
    if (rt->ocon_start[i + 1] == rt->ocon_start[i]) return;
    mat4 l = object_local_matrix(o), w = mat4_mul(p, l), linv;
    for (int k = rt->ocon_start[i]; k < rt->ocon_start[i + 1]; k++)
        apply_object_constraint(x, i, &s->rig.ocons[k].c, &rt->ocres[k], &w);
    // The constraints' result is folded into the parent matrix, so object_matrix (parent_mat * local) gives it.
    if (mat4_inverse(l, &linv)) o->parent_mat = mat4_mul(w, linv);
}

// ---------------------------------------------------------------------------
// Cached playback (I9): the result of a node, remembered by what it was computed from
// ---------------------------------------------------------------------------
// With the memo on (rig_memo_enable: playback and the background fill of the timeline), a node that has to run looks
// its result up first. The key is the hash of its own inputs (the one the graph already keeps), the hashes of what its
// predecessors PUT OUT (so an input of theirs no hash knows about still changes the key here), and the frame (what
// reads the time: baked dynamics, drivers). Only what a node writes is kept: the pose matrices of a unit's bones (not
// vertices), an object's parent matrix. Playing a range again finds every node; changing a key changes the inputs only
// on the frames the key reaches, so only those run again. Units with a Spline IK, an Action or an Armature constraint
// read data no hash covers (a curve's shape, an action's keys): they always run, and their output hash carries what
// they gave to the nodes after them. The memo is emptied when the graph is rebuilt or marked dirty.
#define MEMO_UNIT_FLOATS 33 // per bone: pose, rest, length

typedef struct RigMemo {
    uint64_t* key;      // 0: free
    uint64_t* out;      // the output hash that goes with the entry
    float* data;        // cap * stride
    int cap, count, stride;
} RigMemo;

static void memo_free(RigRuntime* rt) {
    for (int k = 0; rt->memo && k < rt->memo_nodes; k++) {
        free(rt->memo[k].key), free(rt->memo[k].out), free(rt->memo[k].data);
    }
    free(rt->memo);
    free(rt->out_hash);
    free(rt->memo_ok);
    rt->memo = NULL;
    rt->out_hash = NULL;
    rt->memo_ok = NULL;
    rt->memo_nodes = 0;
    rt->memo_kb = 0;
    rt->memo_entries = 0;
}

static void memo_empty(RigRuntime* rt) {
    for (int k = 0; rt->memo && k < rt->memo_nodes; k++) {
        RigMemo* m = &rt->memo[k];
        if (m->key) memset(m->key, 0, sizeof(uint64_t) * (size_t)m->cap);
        m->count = 0;
    }
    rt->memo_entries = 0;
}

static bool memo_type_ok(int type) {
    return type != CON_SPLINE_IK && type != CON_ACTION && type != CON_ARMATURE;
}

// The tables of the graph as built now: one per node, and which nodes may be remembered.
static bool memo_prepare(Scene* s, RigRuntime* rt) {
    if (rt->memo && rt->memo_nodes == rt->node_count) return true;
    memo_free(rt);
    int n = rt->node_count;
    rt->memo = calloc((size_t)(n ? n : 1), sizeof(RigMemo));
    rt->out_hash = calloc((size_t)(n ? n : 1), sizeof(uint64_t));
    rt->memo_ok = calloc((size_t)(n ? n : 1), 1);
    if (!rt->memo || !rt->out_hash || !rt->memo_ok) {
        memo_free(rt);
        return false;
    }
    rt->memo_nodes = n;
    for (int k = 0; k < n; k++) {
        const RigNode* nd = &rt->node[k];
        if (nd->kind == NODE_UNIT) {
            const Armature* a = &s->armatures[nd->a];
            const RigArm* ra = rt->arm_rig[nd->a];
            bool ok = true;
            int members = ra->mem_start[nd->b + 1] - ra->mem_start[nd->b];
            for (int q = ra->mem_start[nd->b]; q < ra->mem_start[nd->b + 1] && ok; q++) {
                const Bone* b = &a->bones[ra->mem[q]];
                for (int c = 0; c < b->con_count && ok; c++) ok = memo_type_ok(b->cons[c].type);
            }
            rt->memo_ok[k] = ok && members > 0;
            rt->memo[k].stride = members * MEMO_UNIT_FLOATS;
        } else if (nd->kind == NODE_OBJECT) {
            bool ok = true;
            for (int c = rt->ocon_start[nd->a]; c < rt->ocon_start[nd->a + 1] && ok; c++) ok = memo_type_ok(s->rig.ocons[c].c.type);
            rt->memo_ok[k] = ok;
            rt->memo[k].stride = 32;
        }
    }
    return true;
}

// What a node wrote, as floats (the memo's entry) and its hash (what the nodes after it key on).
static void memo_read_outputs(const Scene* s, const RigRuntime* rt, const RigNode* nd, float* d) {
    if (nd->kind == NODE_UNIT) {
        const Armature* a = &s->armatures[nd->a];
        const RigArm* ra = rt->arm_rig[nd->a];
        for (int q = ra->mem_start[nd->b]; q < ra->mem_start[nd->b + 1]; q++, d += MEMO_UNIT_FLOATS) {
            const Bone* b = &a->bones[ra->mem[q]];
            memcpy(d, b->pose.m, sizeof(float) * 16);
            memcpy(d + 16, b->rest.m, sizeof(float) * 16);
            d[32] = b->length;
        }
    } else {
        memcpy(d, s->objects[nd->a].parent_mat.m, sizeof(float) * 16);
        memcpy(d + 16, rt->obj_parent[nd->a].m, sizeof(float) * 16);
    }
}

static void memo_write_outputs(Scene* s, RigRuntime* rt, const RigNode* nd, const float* d) {
    if (nd->kind == NODE_UNIT) {
        Armature* a = &s->armatures[nd->a];
        const RigArm* ra = rt->arm_rig[nd->a];
        for (int q = ra->mem_start[nd->b]; q < ra->mem_start[nd->b + 1]; q++, d += MEMO_UNIT_FLOATS) {
            Bone* b = &a->bones[ra->mem[q]];
            memcpy(b->pose.m, d, sizeof(float) * 16);
            memcpy(b->rest.m, d + 16, sizeof(float) * 16);
            b->length = d[32];
        }
    } else {
        memcpy(s->objects[nd->a].parent_mat.m, d, sizeof(float) * 16);
        memcpy(rt->obj_parent[nd->a].m, d + 16, sizeof(float) * 16);
    }
}

static uint64_t memo_out_hash(const Scene* s, const RigRuntime* rt, const RigNode* nd, uint64_t own) {
    if (nd->kind == NODE_DRIVER) { // its value (0 when it writes nothing) and its inputs
        const DriverRt* dr = &rt->drv[nd->a];
        uint64_t h = hmix(0x6a09e667f3bcc909ull, own);
        if (!dr->out) return h;
        float ov = dr_out_value(dr);
        return hfloats(h, &ov, 1);
    }
    if (nd->kind == NODE_OBJECT) { // the parent matrix and the object's own channels: its world matrix
        uint64_t h = hfloats(0xbb67ae8584caa73bull, s->objects[nd->a].parent_mat.m, 16);
        return hmix(h, own);
    }
    const Armature* a = &s->armatures[nd->a];
    const RigArm* ra = rt->arm_rig[nd->a];
    uint64_t h = 0x3c6ef372fe94f82bull;
    for (int q = ra->mem_start[nd->b]; q < ra->mem_start[nd->b + 1]; q++) h = hfloats(h, a->bones[ra->mem[q]].pose.m, 16);
    return h;
}

static int memo_find(const RigMemo* m, uint64_t key) {
    if (!m->cap) return -1;
    uint32_t mask = (uint32_t)m->cap - 1, i = (uint32_t)(key ^ (key >> 32)) & mask;
    for (int probe = 0; probe < m->cap; probe++, i = (i + 1) & mask) {
        if (m->key[i] == key) return (int)i;
        if (m->key[i] == 0) return -1;
    }
    return -1;
}

// Adds (or replaces) an entry; returns its slot, -1 without memory. One node at a time touches its own table.
static int memo_put(RigRuntime* rt, RigMemo* m, uint64_t key) {
    int at = memo_find(m, key);
    if (at >= 0) return at;
    if ((m->count + 1) * 4 > m->cap * 3) { // grow and rehash
        int nc = m->cap ? m->cap * 2 : 64;
        uint64_t* nk = calloc((size_t)nc, sizeof(uint64_t));
        uint64_t* no = calloc((size_t)nc, sizeof(uint64_t));
        float* ndt = malloc(sizeof(float) * (size_t)nc * (size_t)(m->stride ? m->stride : 1));
        if (!nk || !no || !ndt) {
            free(nk), free(no), free(ndt);
            return -1;
        }
        uint32_t mask = (uint32_t)nc - 1;
        for (int i = 0; i < m->cap; i++) {
            if (!m->key[i]) continue;
            uint32_t j = (uint32_t)(m->key[i] ^ (m->key[i] >> 32)) & mask;
            while (nk[j]) j = (j + 1) & mask;
            nk[j] = m->key[i];
            no[j] = m->out[i];
            memcpy(ndt + (size_t)j * m->stride, m->data + (size_t)i * m->stride, sizeof(float) * (size_t)m->stride);
        }
        tl_atomic_add(&rt->memo_kb, (int32_t)(((size_t)(nc - m->cap) * (16 + sizeof(float) * (size_t)m->stride)) >> 10));
        free(m->key), free(m->out), free(m->data);
        m->key = nk, m->out = no, m->data = ndt, m->cap = nc;
    }
    uint32_t mask = (uint32_t)m->cap - 1, i = (uint32_t)(key ^ (key >> 32)) & mask;
    while (m->key[i]) i = (i + 1) & mask;
    m->key[i] = key;
    m->count++;
    tl_atomic_add(&rt->memo_entries, 1);
    return (int)i;
}

void rig_set_lag(Scene* s, bool on) {
    RigRuntime* rt = runtime(s);
    if (!rt || rt->lag == on) return;
    rt->lag = on;
    rt->hash_valid = false; // stopped: evaluated again where the wires settle
}

void rig_memo_enable(Scene* s, bool on) {
    RigRuntime* rt = runtime(s);
    if (!rt || rt->memo_on == on) return;
    rt->memo_on = on;
    rt->hash_valid = false; // the first pass gives every node its output hash (and leaves no stale state behind)
}

bool rig_memo_enabled(const Scene* s) { return s->rig_rt && s->rig_rt->memo_on; }

void rig_memo_clear(Scene* s) {
    if (s->rig_rt) memo_empty(s->rig_rt);
}

void rig_memo_verify(Scene* s, bool on) {
    RigRuntime* rt = runtime(s);
    if (rt) rt->memo_verify = on;
}

void rig_memo_budget(Scene* s, size_t bytes) {
    RigRuntime* rt = runtime(s);
    if (rt) rt->memo_budget_kb = (int32_t)(bytes >> 10);
}

RigMemoStats rig_memo_stats(const Scene* s) {
    RigMemoStats st = { 0 };
    const RigRuntime* rt = s->rig_rt;
    if (!rt) return st;
    st.on = rt->memo_on;
    st.hits = rt->memo_hits;
    st.misses = rt->memo_misses;
    st.hits_all = rt->memo_hits_all;
    st.misses_all = rt->memo_misses_all;
    st.verify_bad = rt->memo_bad;
    st.entries = rt->memo_entries;
    st.bytes = (size_t)rt->memo_kb << 10;
    st.nodes = rt->node_count;
    for (int k = 0; rt->memo_ok && k < rt->memo_nodes; k++) st.memo_nodes += rt->memo_ok[k];
    return st;
}

// A unit with an enabled constraint whose target is a bone below its owner (desc_target).
static bool unit_reads_below(const Armature* a, const RigArm* ra, int u) {
    if (!ra) return false;
    for (int k = ra->mem_start[u]; k < ra->mem_start[u + 1]; k++) {
        int b = ra->mem[k];
        for (int c = 0; c < a->bones[b].con_count; c++)
            if (ra->res[ra->res_start[b] + c].desc_of >= 0 && a->bones[b].cons[c].enabled) return true;
    }
    return false;
}

// One node of the graph: evaluated when a predecessor changed or its own inputs did (else marked unchanged).
static void eval_node(Ctx* x, int k, bool full) {
    Scene* s = x->s;
    RigRuntime* rt = x->rt;
    const RigNode* nd = &rt->node[k];
    bool dirty = full;
    for (int p = rt->pred_start[k]; p < rt->pred_start[k + 1] && !dirty; p++) dirty = rt->changed[rt->pred[p]];
    uint64_t h;
    switch (nd->kind) {
    case NODE_DRIVER: h = driver_hash(s, rt, nd->a); break;
    case NODE_OBJECT: h = object_hash(s, rt, nd->a); break;
    default: h = unit_hash(&s->armatures[nd->a], rt->arm_rig[nd->a], nd->b); break;
    }
    // playing with the lag on, a unit with a target below its owner depends on the frame before: it always runs, and
    // what it gives is not kept
    bool lagging = rt->lag && nd->kind == NODE_UNIT && unit_reads_below(&s->armatures[nd->a], rt->arm_rig[nd->a], nd->b);
    if (!dirty && !lagging && h == rt->hash[k]) {
        rt->changed[k] = 0;
        return;
    }
    // Cached playback (I9): the same inputs, the same outputs of the predecessors, the same frame: the result is known
    bool memo = rt->memo_on && rt->memo != NULL && !lagging;
    // a unit with a pinned bone: its result is not kept (the animated pose under the pin would not come back with it);
    // its output hash still goes to the units after it
    bool memo_here = memo && rt->memo_ok[k] && !(nd->kind == NODE_UNIT && unit_pinned(rt->arm_rig[nd->a], nd->b));
    uint64_t mkey = 0;
    float* verify = NULL;
    if (memo_here) {
        mkey = hfloats(hmix(0x9b05688c2b3e6c1full, h), &x->frame, 1);
        for (int p = rt->pred_start[k]; p < rt->pred_start[k + 1]; p++) mkey = hmix(mkey, rt->out_hash[rt->pred[p]]);
        if (mkey == 0) mkey = 1;
        RigMemo* m = &rt->memo[k];
        int at = memo_find(m, mkey);
        if (at >= 0 && !rt->memo_verify) {
            memo_write_outputs(s, rt, nd, m->data + (size_t)at * m->stride);
            rt->out_hash[k] = m->out[at];
            rt->hash[k] = h;
            rt->changed[k] = 1;
            if (nd->kind == NODE_UNIT) rt->arm_rig[nd->a]->touched = true;
            tl_atomic_add(&rt->memo_hits, 1);
            return;
        }
        if (at >= 0 && (verify = malloc(sizeof(float) * (size_t)m->stride)) != NULL) // checked against the real result below
            memcpy(verify, m->data + (size_t)at * m->stride, sizeof(float) * (size_t)m->stride);
    }
    tl_atomic_add(&rt->evaluated, 1);
    switch (nd->kind) {
    case NODE_DRIVER: {
        double t0 = x->profile ? tl_time_seconds() : 0.0;
        rt->changed[k] = eval_driver(x, nd->a);
        if (x->profile) prof_add(&rt->drv[nd->a].prof_ms, &rt->drv[nd->a].prof_runs, tl_time_seconds() - t0);
        break;
    }
    case NODE_OBJECT:
        eval_object(x, nd->a);
        rt->changed[k] = 1;
        break;
    default: {
        RigArm* ra = rt->arm_rig[nd->a];
        eval_unit(x, &s->armatures[nd->a], ra, nd->b);
        ra->touched = true; // the same value from any thread
        rt->changed[k] = 1;
        break;
    }
    }
    // the inputs as they are now (a driver writes its own owner's inputs, and its output, which its hash reads)
    rt->hash[k] = nd->kind == NODE_UNIT ? unit_hash(&s->armatures[nd->a], rt->arm_rig[nd->a], nd->b)
                  : nd->kind == NODE_OBJECT ? object_hash(s, rt, nd->a)
                                            : driver_hash(s, rt, nd->a);
    if (memo) {
        rt->out_hash[k] = memo_out_hash(s, rt, nd, rt->hash[k]);
        if (memo_here) {
            RigMemo* m = &rt->memo[k];
            if (verify) {
                float* now = malloc(sizeof(float) * (size_t)m->stride);
                if (now) {
                    memo_read_outputs(s, rt, nd, now);
                    if (memcmp(now, verify, sizeof(float) * (size_t)m->stride) != 0) tl_atomic_add(&rt->memo_bad, 1);
                    else tl_atomic_add(&rt->memo_hits, 1);
                    free(now);
                }
                free(verify);
            } else {
                tl_atomic_add(&rt->memo_misses, 1);
            }
            int at = memo_put(rt, m, mkey);
            if (at >= 0) {
                memo_read_outputs(s, rt, nd, m->data + (size_t)at * m->stride);
                m->out[at] = rt->out_hash[k];
            }
        }
    } else {
        free(verify);
    }
}

// The parallel scheduler: nodes enter the queue when their last predecessor finishes; every worker takes the next
// slot and waits until a node is published there (one always will be: the graph has no cycles).
static void queue_push(RigRuntime* rt, int k) {
    int slot = tl_atomic_add(&rt->qwrite, 1) - 1;
    rt->queue[slot] = k;
    tl_atomic_store(&rt->qready[slot], 1);
}

typedef struct ParJob {
    Ctx* x;
    bool full;
} ParJob;

static void par_worker(void* arg, int worker) {
    (void)worker;
    ParJob* j = arg;
    RigRuntime* rt = j->x->rt;
    for (;;) {
        int slot = tl_atomic_add(&rt->qread, 1) - 1;
        if (slot >= rt->node_count) return;
        while (!tl_atomic_load(&rt->qready[slot])) tl_cpu_relax();
        int k = rt->queue[slot];
        eval_node(j->x, k, j->full);
        for (int i = rt->succ_start[k]; i < rt->succ_start[k + 1]; i++)
            if (tl_atomic_add(&rt->remaining[rt->succ[i]], -1) == 0) queue_push(rt, rt->succ[i]);
    }
}

// What an armature's B-Bone shapes read besides its poses (never 0).
static uint64_t bbone_hash(const Armature* a) {
    uint64_t h = hint(0x6a09e667f3bcc909ull, a->bone_count);
    for (int i = 0; i < a->bone_count; i++) {
        const Bone* b = &a->bones[i];
        if (b->bbone_segments <= 1) continue;
        h = hint(h, i ^ b->bbone_segments << 16 ^ b->bbone_mapping << 24);
        h = hfloats(h, &b->bbone_x, 1);
        h = hfloats(h, &b->bbone_z, 1);
        h = hbytes(h, &b->bbone_rest, sizeof b->bbone_rest);
        h = hbytes(h, &b->bbone_pose, sizeof b->bbone_pose);
        for (int e = 0; e < 2; e++) {
            h = hint(h, b->bbone_handle_type[e] | b->bbone_handle_scale[e] << 8 | b->bbone_handle_ease[e] << 16);
            h = hstr(h, b->bbone_handle[e]);
        }
        h = hint(h, b->bbone_inherit_end_roll | b->bbone_scale_easing << 1);
    }
    return h ? h : 1;
}

void rig_set_parallel(Scene* s, int mode) {
    RigRuntime* rt = runtime(s);
    if (rt) rt->parallel_mode = mode;
}

void rig_profile_request(Scene* s, double seconds) {
    RigRuntime* rt = runtime(s);
    if (rt) rt->profile_until = tl_time_seconds() + seconds;
}

bool rig_profile_active(const Scene* s) { return s->rig_rt && s->rig_rt->profile_until > tl_time_seconds(); }

void rig_profile_reset(Scene* s) {
    RigRuntime* rt = s->rig_rt;
    if (!rt) return;
    for (int i = 0; i < rt->arm_cap; i++) {
        RigArm* ra = rt->arm_rig[i];
        if (!ra) continue;
        memset(ra->prof, 0, sizeof *ra->prof * (size_t)(ra->nb ? ra->nb : 1) * PROF_STRIDE);
        memset(ra->prof_runs, 0, sizeof *ra->prof_runs * (size_t)(ra->nb ? ra->nb : 1) * PROF_STRIDE);
    }
    for (int d = 0; d < rt->drv_count; d++) rt->drv[d].prof_ms = 0, rt->drv[d].prof_runs = 0;
}

static int prof_cmp(const void* pa, const void* pb) {
    const RigProfItem *a = pa, *b = pb;
    return a->ms < b->ms ? 1 : a->ms > b->ms ? -1 : 0;
}

int rig_profile_items(const Scene* s, int object, RigProfItem* out, int cap) {
    const RigRuntime* rt = s->rig_rt;
    if (!rt || cap <= 0) return 0;
    int n = 0;
    for (int i = 0; i < rt->arm_cap; i++) {
        const RigArm* ra = rt->arm_rig[i];
        if (!ra || (object >= 0 && ra->object != object)) continue;
        const Armature* a = &s->armatures[i];
        for (int b = 0; b < ra->nb && b < a->bone_count; b++)
            for (int k = 0; k <= a->bones[b].con_count && k < PROF_STRIDE; k++) {
                int p = b * PROF_STRIDE + k;
                if (!ra->prof_runs[p]) continue;
                RigProfItem it = { k ? RIGPROF_CONSTRAINT : RIGPROF_BONE, ra->object, b, k - 1, -1, ra->prof[p],
                                   ra->prof_runs[p] };
                if (n < cap) out[n++] = it;
                else if (it.ms > out[cap - 1].ms) out[cap - 1] = it; // keeps the largest: sorted below
                if (n == cap) qsort(out, (size_t)n, sizeof *out, prof_cmp);
            }
    }
    for (int d = 0; d < rt->drv_count; d++) {
        if (!rt->drv[d].prof_runs) continue;
        const Driver* drv = &s->rig.drivers[d];
        if (object >= 0 && drv->object != object) continue;
        RigProfItem it = { RIGPROF_DRIVER, drv->object, -1, -1, d, rt->drv[d].prof_ms, rt->drv[d].prof_runs };
        if (n < cap) out[n++] = it;
        else if (it.ms > out[cap - 1].ms) out[cap - 1] = it;
        if (n == cap) qsort(out, (size_t)n, sizeof *out, prof_cmp);
    }
    qsort(out, (size_t)n, sizeof *out, prof_cmp);
    return n;
}

void rig_evaluate(Scene* s) {
    RigRuntime* rt = runtime(s);
    if (!rt) {
        for (int i = 0; i < s->armature_cap; i++)
            if (s->armatures[i].used) armature_update(&s->armatures[i]);
        return;
    }
    uint64_t key = scene_key(s);
    bool rebuild = !rt->built || rt->key != key || rt->arm_cap != s->armature_cap || rt->obj_count != s->object_count;
    for (int i = 0; i < s->armature_cap && !rebuild; i++)
        if (rt->arm_rig[i] && (s->armatures[i].rig != rt->arm_rig[i] || !rt->arm_rig[i]->scene_built)) rebuild = true;
    if (rebuild) build(s, rt, key);
    if (!rt->built) return;
    double t0 = tl_time_seconds();
    Ctx x = { s, rt, (float)s->frame_current, rt->profile_until > t0 };
    if (rt->memo_on) {
        if (!memo_prepare(s, rt)) rt->memo_on = false;
        else if (rt->memo_kb > (rt->memo_budget_kb > 0 ? rt->memo_budget_kb : 256 * 1024)) memo_empty(rt); // over the budget: start again
    }
    rt->memo_hits = rt->memo_misses = 0;
    bool full = !rt->hash_valid;
    int last = full ? rt->node_count : rt->evaluated;
    rt->evaluated = 0;
    for (int i = 0; i < rt->arm_cap; i++)
        if (rt->arm_rig[i]) rt->arm_rig[i]->touched = false;
    // In parallel when the graph allows it and it pays: the last evaluation ran many nodes (playback, everything
    // dirty). Idle frames and a dragged control touch few nodes, and waking the pool costs more than they do. The
    // profiler times the serial loop.
    bool par = rt->parallel_ok && !x.profile && rt->parallel_mode != RIG_PARALLEL_OFF && tl_pool_threads() > 1;
    if (par) par = rt->parallel_mode == RIG_PARALLEL_ON || last >= RIG_PARALLEL_MIN_NODES;
    rt->last_parallel = par;
    if (par) {
        memcpy((void*)rt->remaining, rt->npred, sizeof(int32_t) * (size_t)rt->node_count);
        memset((void*)rt->qready, 0, sizeof(int32_t) * (size_t)rt->node_count);
        rt->qwrite = rt->qread = 0;
        for (int k = 0; k < rt->node_count; k++)
            if (rt->npred[k] == 0) queue_push(rt, k);
        ParJob job = { &x, full };
        tl_parallel_for(tl_pool_threads(), par_worker, &job);
    } else {
        for (int k = 0; k < rt->node_count; k++) eval_node(&x, k, full);
    }
    rt->hash_valid = true;
    // Objects hung on a bone read it when their node ran; a bone whose pose its constraints set later (an IK toward
    // another bone of the rig, solved once that one is in place) left its parts behind: the NovaBandit FNAF pistons'
    // cylinders 0.5 to 2.5 off their bones. Those hung on a bone with constraints are checked against the final pose,
    // and the objects under one that moved run again (a parent matrix each; nothing for the rigs without them).
    {
        uint8_t* moved = NULL;
        for (int h = 0; h < rt->hung_n; h++) {
            int i = rt->hung[h];
            Object* o = &s->objects[i];
            if (i >= s->object_count || o->parent < 0 || o->parent >= s->object_count || o->parent == i || rt->obj_cycle[i]) continue;
            mat4 want = mat4_mul(scene_parent_world(s, o), o->parent_inv);
            bool cons = rt->ocon_start[i + 1] > rt->ocon_start[i];
            if (mat4_max_diff(want, cons ? rt->obj_parent[i] : o->parent_mat) < 1e-6f) continue;
            if (cons) eval_object(&x, i);
            else rt->obj_parent[i] = o->parent_mat = want;
            if (!moved) moved = calloc((size_t)s->object_count + 1, 1);
            if (moved) moved[i] = 1;
        }
        for (int pass = 0; moved && pass < 8; pass++) { // the objects under the ones that moved, a level each pass
            bool more = false;
            for (int i = 0; i < s->object_count; i++) {
                Object* o = &s->objects[i];
                if (moved[i] || o->parent < 0 || o->parent >= s->object_count || !moved[o->parent] || rt->obj_cycle[i]) continue;
                eval_object(&x, i);
                moved[i] = 1;
                more = true;
            }
            if (!more) break;
        }
        free(moved);
    }
    rt->memo_hits_all += rt->memo_hits;
    rt->memo_misses_all += rt->memo_misses;
    // Armatures no object uses keep the old behavior; the others get their B-Bone shapes from the final pose, again
    // only when a unit of theirs ran or a B-Bone setting changed (the pose values are not in the unit hashes).
    for (int i = 0; i < s->armature_cap; i++) {
        Armature* a = &s->armatures[i];
        if (!a->used) continue;
        RigArm* ra = i < rt->arm_cap ? rt->arm_rig[i] : NULL;
        if (!ra) {
            armature_update(a);
            continue;
        }
        ra->world = arm_world(&x, ra); // what armature_update reads for targets in other objects
        uint64_t bh = bbone_hash(a);
        if (!ra->touched && bh == ra->bbone_hash) continue;
        armature_bbone_update(a);
        ra->bbone_hash = bh;
    }
    rt->last_ms = (tl_time_seconds() - t0) * 1000.0;
    if (rt->evaluated) {
        rt->busy_ms = rt->last_ms;
        rt->busy_evaluated = rt->evaluated;
    }
    // A driver muted or unmuted a constraint (Rigify's IK switches): the graph of the new structure runs once more,
    // as Blender's depsgraph has the constraint's relations either way
    if (rt->structural && !rt->again && scene_key(s) != rt->key) {
        rt->again = true;
        rig_evaluate(s);
        rt->again = false;
    }
}

int rig_cycle_count(const Scene* s) { return s->rig_rt ? s->rig_rt->cycles : 0; }
const char* rig_cycle_text(const Scene* s) { return s->rig_rt ? s->rig_rt->cycle_text : ""; }

bool rig_bone_in_cycle(const Scene* s, const Armature* a, int bone) {
    (void)s;
    return a->rig && bone >= 0 && bone < a->rig->nb && a->rig->cycle[bone];
}

RigStats rig_stats(const Scene* s) {
    RigStats st = { 0 };
    const RigRuntime* rt = s->rig_rt;
    if (!rt) return st;
    st.nodes = rt->node_count;
    st.units = rt->units;
    st.drivers = rt->drv_count;
    st.batch_drivers = rt->batch_count;
    st.cycles = rt->cycles;
    st.evaluated = rt->evaluated;
    st.builds = rt->builds;
    st.parallel = rt->last_parallel;
    st.ms = rt->last_ms;
    st.busy_ms = rt->busy_ms;
    st.busy_evaluated = rt->busy_evaluated;
    return st;
}

const char* rig_driver_error(const Scene* s, int driver) {
    const RigRuntime* rt = s->rig_rt;
    if (!rt || driver < 0 || driver >= rt->drv_count) return NULL;
    if (rt->drv[driver].error[0]) return rt->drv[driver].error;
    if (rt->drv[driver].eval_error) return TR("Erro ao avaliar (divisão por zero ou fora do domínio)");
    return NULL;
}

float rig_driver_last_value(const Scene* s, int driver) {
    const RigRuntime* rt = s->rig_rt;
    return rt && driver >= 0 && driver < rt->drv_count ? rt->drv[driver].raw : 0.0f;
}

bool rig_driver_out(const Scene* s, int driver, float* value) {
    const RigRuntime* rt = s->rig_rt;
    if (!rt || driver < 0 || driver >= rt->drv_count || !rt->drv[driver].ok || !rt->drv[driver].out) return false;
    *value = dr_out_value(&rt->drv[driver]);
    return true;
}

float rig_driver_var_value(const Scene* s, int driver, int var) {
    const RigRuntime* rt = s->rig_rt;
    if (!rt || driver < 0 || driver >= rt->drv_count || var < 0 || var >= TL_DRIVER_VARS) return 0.0f;
    return rt->drv[driver].var_value[var];
}

// --- Child Of ---

static BoneConstraint* childof_at(Scene* s, int object, int bone, int con) {
    if (bone < 0) return con >= 0 && con < s->rig.ocon_count ? &s->rig.ocons[con].c : NULL;
    if (object < 0 || object >= s->object_count) return NULL;
    Armature* a = object_armature(s, &s->objects[object]);
    if (!a || bone >= a->bone_count || con < 0 || con >= a->bones[bone].con_count) return NULL;
    return &a->bones[bone].cons[con];
}

void rig_childof_set_inverse(Scene* s, int object, int bone, int con) {
    BoneConstraint* c = childof_at(s, object, bone, con);
    if (!c || c->type != CON_CHILD_OF) return;
    c->childof.set_inverse = true; // the next evaluation computes it from the matrices of that moment
    rig_evaluate(s);
}

void rig_childof_clear_inverse(Scene* s, int object, int bone, int con) {
    BoneConstraint* c = childof_at(s, object, bone, con);
    if (!c || c->type != CON_CHILD_OF) return;
    c->childof.inverse = mat4_identity();
    c->childof.set_inverse = false;
    rig_evaluate(s);
}

int rig_bone_unit(const Armature* a, int bone) {
    return a->rig && bone >= 0 && bone < a->rig->nb ? a->rig->unit_of[bone] : -1;
}

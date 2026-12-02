// The rigid body solver (no Scene: rigidbody.c feeds it from the objects). Shapes (rb_shape.c), collision
// (rb_collide.c) and the world with its step (rb_solver.c).
//
// The step is Box2D v3's "soft step" in 3D (Catto 2024, also Rapier/Avian): per frame a few collision steps, each
// with substeps that integrate, solve the contacts and joints once with soft (spring-damper) position correction and
// relax them once without it; warm starting from the persistent contact points; restitution after the substeps.
// Contacts are made once per collision step and their separation is updated from the bodies' motion in each
// substep (relative anchors), speculative up to the distance the pair can close in a step. Constraints are coloured
// (no two of one colour share a dynamic body), so each colour is solved in parallel and the result does not depend
// on the thread count. Islands (contacts and joints) sleep together.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "rb_math.h"

// --- Shapes ----------------------------------------------------------------------------------------------------------
typedef enum RbShapeKind { RBK_SPHERE = 0, RBK_CAPSULE, RBK_HULL, RBK_MESH, RBK_COMPOUND } RbShapeKind;

typedef struct RbFace {
    vec3 n;           // outward unit normal
    float d;          // plane: dot(n, p) = d
    int first, count; // indices into RbHull.fv (counter-clockwise seen from outside)
} RbFace;

typedef struct RbHull {
    int vert_count, face_count, edge_count;
    vec3* verts;
    RbFace* faces;
    int* fv;          // face vertex indices
    int* edges;       // pairs of vertex indices (a < b)
    int* edge_faces;  // 2 per edge: the face going a -> b and the one going b -> a
    int* adj;         // vertex adjacency (CSR, adj_start[vert_count + 1]) for hill climbing supports
    int* adj_start;
} RbHull;

typedef struct RbBvhNode {
    vec3 lo, hi;
    int left;         // < 0: leaf, -left - 1 = first item; else the left child (right = left + 1)
    int count;        // items of a leaf
} RbBvhNode;

typedef struct RbMesh {
    int vert_count, tri_count;
    vec3* verts;
    uint32_t* tris;   // 3 per triangle
    vec3* tri_n;      // face normals
    uint8_t* tri_flags; // bit e: edge e (v[e], v[e+1]) is internal and not concave (normal snapping)
    RbBvhNode* nodes;
    int node_count;
    int* items;       // triangle order of the leaves
} RbMesh;

typedef struct RbShape RbShape;
typedef struct RbChild {
    RbShape* shape;
    rbx xf;           // in the compound's space
} RbChild;

struct RbShape {
    int kind;         // RbShapeKind
    float radius;     // rounding: sphere / capsule radius, margin of cones and meshes
    float half_h;     // capsule: half length of the core segment (along Z)
    RbHull hull;
    RbMesh mesh;
    RbChild* children;
    int child_count;
    vec3 lo, hi;      // local bounds (rounding included)
    float volume;     // m^3 (Calculate Mass)
    vec3 inertia;     // diagonal inertia per kg (Bullet's formulas: boxes of the bounds for hulls, meshes, compounds)
    bool is_box;      // a hull made by rb_shape_box (the box-box SAT)
    vec3 box_half;
};

RbShape* rb_shape_sphere(float r);
RbShape* rb_shape_capsule(float r, float half_h); // core segment from -half_h to +half_h on Z
RbShape* rb_shape_box(vec3 half);
RbShape* rb_shape_cylinder(float r, float half_h, int segments); // Z axis
RbShape* rb_shape_cone(float r, float half_h, int segments, float margin); // apex at +half_h
// Convex hull of points (quickhull, coplanar triangles merged into polygons, at most 128 vertices); NULL if flat.
RbShape* rb_shape_hull(const vec3* pts, int n, float radius);
// Triangle mesh (static or kinematic bodies), with margin as its rounding.
RbShape* rb_shape_mesh(const vec3* verts, int nv, const uint32_t* tris, int nt, float margin);
// New vertex positions, same topology (deforming passive meshes): bounds refit.
void rb_shape_mesh_update(RbShape* s, const vec3* verts);
RbShape* rb_shape_compound(const RbChild* children, int n); // takes the child shapes
void rb_shape_free(RbShape* s);
// Bullet's inertia for the kinds (box of the bounds for hulls/meshes/compounds unless exact is set).
void rb_shape_mass_props(RbShape* s);
size_t rb_shape_memory(const RbShape* s);

// Convex support in the shape's space (core, without the rounding).
vec3 rb_hull_support(const RbHull* h, vec3 d);

// --- Collision -------------------------------------------------------------------------------------------------------
#define RB_MAX_POINTS 4

typedef struct RbPoint {
    vec3 pa, pb;      // on A and B (world) before the rounding is removed: the contact is the midpoint
    vec3 n;           // A to B
    float sep;        // signed distance (negative: penetration)
    uint32_t id;      // feature id (warm start match)
} RbPoint;

typedef struct RbManifoldOut {
    int count;
    RbPoint p[RB_MAX_POINTS];
} RbManifoldOut;

// Contact points between shape a at xa and b at xb, up to `margin` apart (speculative). Returns the count.
int rb_collide(const RbShape* a, rbx xa, const RbShape* b, rbx xb, float margin, RbManifoldOut* out);
// Reduces up to n points to RB_MAX_POINTS (deepest, then spread).
int rb_reduce_points(RbPoint* p, int n);
// Ray against a shape (local or world through xf): distance in [0, maxt] or -1.
float rb_raycast(const RbShape* s, rbx xf, vec3 o, vec3 d, float maxt, vec3* normal);
// GJK distance between two convex cores (sphere, capsule, hull), witness points on each core (world).
float rb_gjk_distance(const RbShape* a, rbx xa, const RbShape* b, rbx xb, vec3* pa, vec3* pb);

// --- World -----------------------------------------------------------------------------------------------------------
typedef enum RbBodyKind { RBB_STATIC = 0, RBB_KINEMATIC = 1, RBB_DYNAMIC = 2 } RbBodyKind;

typedef struct RbBodyDesc {
    int kind;
    RbShape* shape;   // owned by the caller (the world keeps the pointer)
    rbx xf;
    vec3 v, w;
    float mass;
    float friction, restitution;
    float lin_damping, ang_damping;
    uint32_t collision_mask;    // collide when masks intersect
    bool can_sleep, start_asleep;
    float sleep_lin, sleep_ang; // thresholds (m/s, rad/s)
    float sleep_time;           // seconds below them before sleeping
    bool bullet;                // continuous collision against static bodies (fast small bodies)
    int user;                   // the object
} RbBodyDesc;

typedef struct RbBody {
    int kind;
    RbShape* shape;
    rbx xf;           // now
    rbx xf0;          // at the start of the collision step
    vec3 v, w;
    rbx kin_from, kin_to; // kinematic: moves from one to the other over the frame
    float inv_mass;
    vec3 inv_inertia; // local diagonal
    rbsym inv_iw;     // world inverse inertia
    float friction, restitution, lin_damping, ang_damping;
    uint32_t mask;
    bool can_sleep, asleep, bullet;
    float sleep_lin, sleep_ang, sleep_time, sleep_timer;
    vec3 lo, hi;      // world bounds at the step's start, grown by the motion (broadphase)
    int island;       // this step's island (dynamic bodies), -1
    int solver;       // index in the solver arrays this step, -1 (static or asleep)
    int user;
    float ext;        // smallest half extent (continuous collision)
    vec3 force, torque; // external, for the next step (cleared after)
    bool enabled;     // false: removed from the simulation (fracture pieces...)
} RbBody;

typedef enum RbJointType {
    RBJ_FIXED = 0, RBJ_POINT, RBJ_HINGE, RBJ_SLIDER, RBJ_PISTON, RBJ_GENERIC, RBJ_GENERIC_SPRING, RBJ_MOTOR
} RbJointType;

typedef struct RbJointDesc {
    int type;
    int a, b;          // bodies (-1: the world)
    rbx frame_a, frame_b; // the joint frame in each body's space (world space for -1)
    bool collide;      // the two bodies collide
    bool breakable;
    float break_impulse; // per reference step (ref_dt)
    bool use_limit[6];
    float lo[6], hi[6];
    bool use_spring[6];
    float stiffness[6], damping[6];
    int spring_type;   // 0: Bullet's old 6DofSpring (damping as velocity factor), 1: SPRING2
    bool motor_lin, motor_ang;
    float motor_lin_v, motor_ang_v, motor_lin_max, motor_ang_max; // max impulse per reference step
    bool chain;        // interlocked chain links (rb_solver.c): each tip (chain_tip_a/b on its body's Z) within chain_hole of the
                       // other's centre segment (Z in +-chain_st), the bend within hi[3], the twist within lo/hi[5]
    float chain_st, chain_hole, chain_tip_a, chain_tip_b;
    float chain_wire;  // the wire's radius: the friction torque where the links hook (chain joints and their end pins)
    int user;          // the constraint index
} RbJointDesc;

typedef struct RbJoint {
    RbJointDesc d;
    bool broken, enabled;
    float lambda[6][2]; // accumulated impulses per axis (lock/limit lower, upper or spring/motor)
    float motor_lambda[2];
    float spring_lambda[6];
    float step_impulse[6]; // |impulse| per axis over the current collision step
    float max_break;       // largest per-reference-step impulse seen this frame
    vec3 break_point;
} RbJoint;

// A persistent contact point (the narrowphase's result, kept for the next step's warm start).
typedef struct RbCPoint {
    vec3 ra, rb;          // anchors from the centres at the step's start
    vec3 la;              // anchor in A's local space (match)
    vec3 n;               // A to B
    vec3 tw;              // tangent impulse (world), warm start
    float adjusted_sep;   // separation - dot(rb - ra, n)
    float ni;             // normal impulse of the last substep, warm start
    float total_ni;       // sum over the last step (events)
    uint32_t id;
} RbCPoint;

// The contact of a pair whose bounds overlap (count 0: not touching), sorted by key.
typedef struct RbContact {
    uint64_t key;         // a << 32 | b
    int a, b;             // bodies
    float friction, restitution;
    float first_speed;    // approach speed in the step the contact began (events)
    uint8_t count;
    bool fresh;           // first step the pair touches
    RbCPoint p[RB_MAX_POINTS];
} RbContact;

typedef struct RbEventContact {
    int a, b;             // body indices (users are looked up by the caller)
    vec3 point, n;
    float impulse;
    float rel_speed;
} RbEventContact;

typedef struct RbEventBreak {
    int joint;
    vec3 point;
    float impulse;
} RbEventBreak;

typedef struct RbStats {
    int bodies, awake, contacts, points, joints, islands, colors, overflow;
    double ms_broad, ms_narrow, ms_solve, ms_total;
    double ms_part[8]; // islands, solver bodies, prepare, colour, substeps, finish, sleep, events
    int par_helpers, par_helper_blocks, par_driver_blocks;
} RbStats;

typedef struct RbWorld RbWorld;

typedef struct RbSettings {
    vec3 gravity;
    int steps;            // collision steps per frame
    int substeps;         // solver substeps per collision step
    float ref_dt;         // Bullet's internal step (breaking and motor impulses are per this step)
    float contact_hertz;  // soft contact stiffness (Box2D: 30, capped at a quarter of the substep rate)
    float contact_damping;
    float joint_hertz, joint_damping;
    float max_push;       // m/s: the fastest a penetration is pushed out
    float restitution_threshold; // m/s
    float speculative;    // base speculative distance (m)
    bool parallel;
} RbSettings;

void rb_settings_defaults(RbSettings* s);
RbWorld* rb_world_create(void);
void rb_world_free(RbWorld* w);
void rb_world_clear(RbWorld* w); // bodies and joints (keeps the memory)
int rb_body_add(RbWorld* w, const RbBodyDesc* d);
RbBody* rb_body(RbWorld* w, int i);
int rb_body_count(const RbWorld* w);
void rb_body_wake(RbWorld* w, int i);
void rb_body_set_pose(RbWorld* w, int i, rbx xf); // teleports (a body that comes back into the world)
// Moves a kinematic body over the next frame (from its current pose to `to`).
void rb_body_set_kinematic_target(RbWorld* w, int i, rbx to);
void rb_body_set_mass(RbWorld* w, int i, float mass);
int rb_joint_add(RbWorld* w, const RbJointDesc* d);
RbJoint* rb_joint(RbWorld* w, int i);
int rb_joint_count(const RbWorld* w);
// Advances one frame of dt seconds (the settings' steps and substeps). Events of the frame are kept until the next.
void rb_world_step(RbWorld* w, const RbSettings* s, float dt);
int rb_world_contact_events(const RbWorld* w, const RbEventContact** out);
int rb_world_break_events(const RbWorld* w, const RbEventBreak** out);
const RbStats* rb_world_stats(const RbWorld* w);
size_t rb_world_memory(const RbWorld* w);
// The persistent contacts (debug drawing, tests).
int rb_world_contacts(const RbWorld* w, const RbContact** out);
// Forgets the contacts (after the bodies were moved by hand: no warm start from the old ones).
void rb_world_reset_contacts(RbWorld* w);

// Warm start state (exact resume of a cached frame): the contacts and the joint impulses.
size_t rb_world_warm_size(const RbWorld* w);
void rb_world_warm_save(const RbWorld* w, void* out);
bool rb_world_warm_load(RbWorld* w, const void* in, size_t size);

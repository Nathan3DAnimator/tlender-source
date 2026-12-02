// Rigid bodies (Blender's Rigid Body World, ob.rigid_body and the rigid body constraints), the data shared by the
// physics wave: the rigid body session implements the solver; destruction, foliage, chains and the other simulations
// read and write these settings and listen to the events of the last step.
//
// Contract (2026-10-23): the data and its functions live in rigidbody_data.c (complete); the solver and the events in
// rigidbody.c (the scene side) over the engine of rb_engine.h (rb_shape.c, rb_collide.c, rb_solver.c, rb_wide.c). New
// fields go at the end of the structs.
// Numbers and defaults are Blender's RNA ones (rigidbody.cc); the DNA keeps a few others (blend_import_rigid.c).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "math3d.h"

struct Scene;

typedef enum RigidBodyType { RB_NONE = 0, RB_ACTIVE = 1, RB_PASSIVE = 2 } RigidBodyType; // RB_NONE: not a rigid body
// Blender's RB_SHAPE_* numbers.
typedef enum RigidShape {
    RB_SHAPE_BOX = 0, RB_SHAPE_SPHERE = 1, RB_SHAPE_CAPSULE = 2, RB_SHAPE_CYLINDER = 3, RB_SHAPE_CONE = 4,
    RB_SHAPE_CONVEXH = 5, RB_SHAPE_TRIMESH = 6, RB_SHAPE_COMPOUND = 7, RB_SHAPE_COUNT
} RigidShape;
typedef enum RigidMeshSource { RB_SOURCE_BASE = 0, RB_SOURCE_DEFORM = 1, RB_SOURCE_FINAL = 2 } RigidMeshSource;

// ob.rigid_body (Blender's RigidBodyOb), with its defaults (rigid_body_defaults).
typedef struct RigidBodySettings {
    uint8_t type;            // RigidBodyType
    uint8_t shape;           // RigidShape (Convex Hull for Add Active on meshes, as Blender)
    uint8_t mesh_source;     // RigidMeshSource (Mesh shape)
    bool enabled;            // dynamic (Blender's "Dynamic", true)
    bool kinematic;          // animated: follows its own animation and pushes the others
    bool use_margin;
    bool use_deactivation;   // can sleep
    bool start_deactivated;  // asleep until something hits it
    bool use_deform;         // the shape follows the deformed mesh (Mesh shape)
    float mass;              // 1 kg
    float friction;          // 0.5
    float restitution;       // 0 (Bounciness)
    float linear_damping;    // 0.04
    float angular_damping;   // 0.1
    float margin;            // 0.04
    float deactivate_linear_velocity;  // 0.4
    float deactivate_angular_velocity; // 0.5
    uint32_t collision_collections;    // bit mask (bit 0 = Blender's collection 1)
    // Physics wave extensions (not in Blender)
    uint32_t cluster;        // destruction: id of the fractured object the piece came from (0: none)
    float density;           // > 0: mass = density * volume (kg/m^3) when the mass is computed
} RigidBodySettings;

// Blender's RBC_TYPE_* numbers.
typedef enum RigidConstraintType {
    RBC_FIXED = 0, RBC_POINT = 1, RBC_HINGE = 2, RBC_SLIDER = 3, RBC_PISTON = 4, RBC_GENERIC = 5, RBC_GENERIC_SPRING = 6,
    RBC_MOTOR = 7, RBC_TYPE_COUNT
} RigidConstraintType;
enum { RBC_AXIS_LIN_X = 0, RBC_AXIS_LIN_Y, RBC_AXIS_LIN_Z, RBC_AXIS_ANG_X, RBC_AXIS_ANG_Y, RBC_AXIS_ANG_Z, RBC_AXES };

// A rigid body constraint (Blender's RigidBodyCon). Blender keeps one per empty object; here they live in the world's
// array (destruction makes thousands of glue constraints), with an optional owner object for the ones made in the UI.
typedef struct RigidConstraint {
    uint8_t type;             // RigidConstraintType
    bool enabled;             // true
    bool disable_collisions;  // true: the two bodies don't collide with each other
    bool breakable;           // breaks above breaking_threshold (impulse)
    bool use_override_solver_iterations;
    int solver_iterations;    // 10
    int object1, object2;     // object indices (remapped on delete/duplicate), -1: none
    int owner;                // the empty that shows it (Blender's constraint object), -1: world-level (glue)
    float breaking_threshold; // 10
    mat4 frame;               // the constraint's frame in world space at creation (pivot + axes; the owner's matrix)
    bool use_limit[RBC_AXES];
    float limit_lo[RBC_AXES], limit_hi[RBC_AXES]; // m / radians
    bool use_spring[RBC_AXES];
    float spring_stiffness[RBC_AXES];  // 10
    float spring_damping[RBC_AXES];    // 0.5
    int spring_type;          // 0: Blender 2.7, 1: Blender 2.8 (SPRING2, default)
    bool use_motor_lin, use_motor_ang;
    float motor_lin_target_velocity, motor_ang_target_velocity; // 1
    float motor_lin_max_impulse, motor_ang_max_impulse;         // 1
    uint32_t group;           // destruction: glue cluster (0: none)
    bool chain_link;          // Tlender: a generic joint of interlocked chain links: each tip stays in the other's hole (the
                              // geometry below, in the links' space), the bend within limit_hi[ANG_X], the twist within the ANG_Z
                              // limits (rb_solver.c); Blender gets the generic joint with its Euler limits
    float chain_st, chain_hole, chain_tip; // the hole's centre segment (Z in +-st) and radius, the tip on Z (+ upper link)
} RigidConstraint;

// Blender's Rigid Body World (scene.rigidbody_world), plus the constraints.
typedef struct RigidWorld {
    bool enabled;             // true (the world exists as soon as a body is added)
    int collection;           // Scene.colls index of the bodies (-1: every object with a rigid body)
    float time_scale;         // 1
    int substeps;             // 10 per frame (Blender's substeps_per_frame)
    int solver_iterations;    // 10
    bool use_split_impulse;
    int frame_start, frame_end; // the cache range (1..250)
    RigidConstraint* constraints;
    int constraint_count, constraint_cap;
    uint32_t revision;        // bumped by every change of bodies or constraints (the solver rebuilds what it keeps)
    void* rt;                 // runtime of the solver (rigidbody.c): never copied, freed by rigid_world_free
    // Tlender (not in Blender)
    bool auto_sleep;          // bodies at rest sleep even without Deactivation (Box2D's thresholds): faster, same look
    int cache_mb;             // memory budget of the real time cache (MB)
    bool show_shapes, show_contacts; // viewport overlays: the collision shapes, the contact points
    bool bake_disk;           // Bake writes the frames into bake_dir (else in memory)
    char bake_dir[260];
    // false (Blender's, measured): the inertia of the collision shape before the object's scale, as Bullet computes it
    // in Blender (a cube scaled to a domino turns like the unscaled cube); true: the scaled shape's (physical)
    bool scaled_inertia;
} RigidWorld;

void rigid_body_defaults(RigidBodySettings* rb, int type); // Blender's Add Active / Add Passive defaults
void rigid_world_defaults(RigidWorld* w);
void rigid_world_free(RigidWorld* w);                     // constraints and runtime
bool rigid_world_copy(RigidWorld* dst, const RigidWorld* src); // the data (undo); the runtime is not copied
void rigid_constraint_defaults(RigidConstraint* c, int type);
// Adds a constraint between two objects (either may be -1: to the world) with its frame; returns its index or -1.
int rigid_constraint_add(struct Scene* s, int type, int object1, int object2, mat4 frame);
void rigid_constraint_remove(struct Scene* s, int index);
// Object indices changed: remap[i] = the new index of object i, -1 removed (constraints to removed objects go).
void rigid_objects_remapped(struct Scene* s, const int* remap, int old_count);
int rigid_body_count(const struct Scene* s); // objects with a rigid body
const char* rigid_shape_name(int shape);     // msgid
const char* rigid_constraint_type_name(int type);
// The settings as Blender's RNA names (files, tests): "mass=2;friction=0.3"...
int rigid_body_params(const RigidBodySettings* rb, char* out, int cap);
void rigid_body_set_params(RigidBodySettings* rb, const char* list);

// --- Events of the last simulated step (rigidbody.c) -----------------------------------------------------------
typedef struct RigidContact {
    int a, b;                 // objects (b -1: a static collider that is not a rigid body)
    vec3 point, normal;       // normal from b to a
    float impulse;            // N*s over the frame
    float rel_speed;          // m/s along the normal at first contact
} RigidContact;
typedef struct RigidBreak {
    int constraint;           // index in RigidWorld.constraints (now disabled)
    int a, b;
    vec3 point;
    float impulse;
} RigidBreak;
// The contacts / breaks of the frame the world last reached (valid until the next step). Return the count.
int rigid_frame_contacts(const struct Scene* s, const RigidContact** out);
int rigid_frame_breaks(const struct Scene* s, const RigidBreak** out);
// The simulated velocity of a body now (false: not simulated).
bool rigid_body_velocity(const struct Scene* s, int object, vec3* linear, vec3* angular);
// Bodies added while simulating (dynamic fracture): start with this velocity on the next step.
void rigid_body_set_initial_velocity(struct Scene* s, int object, vec3 linear, vec3 angular);
// Two-way coupling (liquids' buoyancy and drag, granular media pushing back...): a force in N at a world point,
// accumulated and applied by the solver over its next frame, then cleared. Simulations of the FIELDS stage run after the
// rigid bodies, so the force of frame f acts in step f+1.
void rigid_body_add_force(struct Scene* s, int object, vec3 force, vec3 point_world);

// --- Solver, cache and bake (rigidbody.c) --------------------------------------------------------------------------
// The SimType "RIGID" (sim_registry.c). The simulation writes the bodies' world matrices through Object.parent_mat
// (the objects' loc/rot keep the start state, as Blender keeps the original transforms); kinematic and passive bodies
// follow their own transforms.
void rigidbody_sim_register(void);
void rigid_runtime_free(RigidWorld* w);
// The world at `frame` from the last valid state (the frames between simulated as by playing). Returns the frames
// simulated. With kinematic bodies the scene is evaluated at each frame between (as scene_hair_catch_up).
int rigid_catch_up(struct Scene* s, int frame);
// Forgets the cache (not the bake); the next evaluation starts again from the start frame.
void rigid_reset_cache(struct Scene* s);
bool rigid_bake(struct Scene* s, int task_id, char* err, int cap); // every frame of the range (memory or bake_dir)
void rigid_free_bake(struct Scene* s);
bool rigid_is_baked(const struct Scene* s);
// The object is simulated now (its matrix comes from the solver at this frame).
bool rigid_object_simulated(const struct Scene* s, int object);
// The world matrix the object had before the simulation moved it (its own transform under its parent).
mat4 rigid_object_rest_matrix(const struct Scene* s, int object);
// Debug overlays: the contact points of the shown frame (point, normal pairs), the collision shape of an object as
// line segments (pairs of world points). Return the count written.
int rigid_debug_contacts(const struct Scene* s, vec3* pts, vec3* nrm, int cap);
int rigid_shape_lines(const struct Scene* s, int object, vec3* out, int cap);
// Indices of objects changed (scene.c through rigid_objects_remapped / duplicate).
void rigid_rt_objects_remapped(struct Scene* s, const int* remap, int old_count);
// Duplicate: constraints between duplicated objects get a copy between the copies (copy_of[original] = its copy, -1).
void rigid_objects_duplicated(struct Scene* s, const int* copy_of, int count);
// Objects of tmp appended to dst at base (io_scene_merge: importers, paste): its constraints follow (indices + base)
// and, when dst had no rigid bodies, its world settings come along.
void rigid_world_merge(struct Scene* dst, const struct Scene* tmp, int base);
// Volume of an object's collision shape (m^3) for Calculate Mass; 0 when it has none.
float rigid_shape_volume(const struct Scene* s, int object);
// Last step's statistics.
typedef struct RigidInfo {
    int bodies, awake, contacts, points, joints, broken, frames_cached;
    double ms_step;
    size_t memory;
    int live_frame;
    bool baked;
} RigidInfo;
void rigid_info(const struct Scene* s, RigidInfo* out);
// The world and a constraint as Blender's RNA names (the .tlend file): "substeps_per_frame=10;..." / "type=2;...".
int rigid_world_params(const RigidWorld* w, char* out, int cap);
void rigid_world_set_params(RigidWorld* w, const char* list);
int rigid_constraint_params(const RigidConstraint* c, char* out, int cap);
void rigid_constraint_set_params(RigidConstraint* c, const char* list);
// Debug: the contact points between two simulated objects now (point, normal from a to b, separation).
int rigid_debug_pair(const struct Scene* s, int a, int b, vec3* pts, vec3* nrm, float* sep, int cap);

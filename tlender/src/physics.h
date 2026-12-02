// Physics shared by the simulations (particles now; hair, cloth and rigid bodies later): force fields and colliders as
// object settings (Blender's PartDeflect: Object.field and Object.collision), the world they make at a moment of the
// scene (PhysWorld: a flat float buffer the CPU and the GPU read the same way, kernel/particle_kernel.h), and the open
// interface for what comes next.
//
// Using it from another simulation (hair, cloth...):
//   PhysWorld w = {0};
//   phys_world_build(&w, scene, frame, PHYS_WORLD_ALL);       // fields and colliders of the scene at that frame
//   vec3 f = phys_world_force(&w, &weights, p, v, size, 0, index, step); // the fields' force on a point (N per kg)
//   PhysHit h; if (phys_world_raycast(&w, a, b, radius, -1, &h)) ... // the first collider the segment a->b meets
//   phys_world_free(&w);
// The same buffer goes to a compute shader as is (pk_effectors / pk_collide_segment in kernel/particle_kernel.h).
//
// Extending: a new field type = a value in PhysFieldType (Blender's number if it has one), its force in pk_effectors
// (particle_kernel.h, shared with the GPU) and its UI entry (ui_physics.c). New solvers register through PhysSolver
// (below): a name and a step callback over a PhysBodies view (positions, velocities, masses), so a cloth or rigid body
// solver reuses the fields, the colliders and the integrators of this file.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "math3d.h"

struct Scene;
struct Object;

// Force field types (Blender's ob.field.type; same numbers as PFIELD_*).
typedef enum PhysFieldType {
    FIELD_NONE = 0, FIELD_FORCE = 1, FIELD_VORTEX = 2, FIELD_MAGNET = 3, FIELD_WIND = 4, FIELD_HARMONIC = 7,
    FIELD_CHARGE = 8, FIELD_LENNARDJ = 9, FIELD_TURBULENCE = 11, FIELD_DRAG = 12, FIELD_TYPE_MAX = 14
} PhysFieldType;
typedef enum PhysFieldShape { FIELD_SHAPE_POINT = 0, FIELD_SHAPE_PLANE = 1, FIELD_SHAPE_LINE = 4 } PhysFieldShape;
typedef enum PhysFalloff { FIELD_FALL_SPHERE = 0, FIELD_FALL_TUBE = 1, FIELD_FALL_CONE = 2 } PhysFalloff;
typedef enum PhysZDir { FIELD_Z_BOTH = 0, FIELD_Z_POS = 1, FIELD_Z_NEG = 2 } PhysZDir;

// Blender's ob.field (PartDeflect's force field part), with its defaults (physics_field_defaults).
typedef struct PhysField {
    uint8_t type;        // PhysFieldType (FIELD_NONE: the object is not a field)
    uint8_t shape;       // PhysFieldShape (Point; Plane for Wind and Vortex)
    uint8_t falloff;     // PhysFalloff
    uint8_t z_dir;       // PhysZDir
    float strength;      // 1 (Drag: the quadratic factor)
    float flow;          // 0 (Wind 1): drags the particles toward still air
    float noise;         // 0: random strength
    int seed;            // 46 (Blender's)
    float size;          // Turbulence: noise size; Harmonic: rest length (Blender's f_size), 0
    float damping;       // Harmonic: damping; Drag: the linear factor; 1
    float falloff_power; // 0: 1 / (1 + r - min)^power
    float distance_min, distance_max;
    float radial_min, radial_max, radial_falloff; // Tube / Cone
    bool use_min_distance, use_max_distance, use_radial_min, use_radial_max;
    bool use_gravitation;   // Force: 1 / r^2 (Blender's use_gravity_falloff)
    bool use_global_coords; // Turbulence: noise in world coordinates
    bool apply_to_location; // true
    bool apply_to_rotation; // true (kept for files; particle rotations don't take field torque)
} PhysField;

// Blender's ob.collision (PartDeflect's collision part; the Collision modifier switches it on).
typedef struct PhysCollision {
    bool use;               // the object collides (its Collision modifier)
    bool kill;              // kills the particles that hit it (use_particle_kill)
    bool cull;              // only the side the normals face (use_culling, true)
    float damping;          // 0..1, damping_factor (0: elastic)
    float damping_random;
    float friction, friction_random;
    float permeability;     // 0..1: chance to pass through
    float stickiness;       // m/s pulled toward the surface
    float thickness_outer, thickness_inner; // the cloth keeps this far out; pushes out from this deep (single sided); 0.02, 0.2
    // Soft bodies and cloth (Blender's collision "Softbody & Cloth" settings; cloth.c)
    float cloth_friction;   // cloth_friction (5)
    float cloth_damping;    // damping (0.1): of the approaching speed
    bool use_normal;        // single sided: the normals tell the outside (false; closed meshes are single sided anyway)
} PhysCollision;

void phys_field_defaults(PhysField* f, int type);  // Blender's Add > Force Field defaults for the type
void phys_collision_defaults(PhysCollision* c);
const char* phys_field_type_name(int type);        // msgid ("Força", "Vento"...)
const char* phys_field_type_id(int type);          // Blender's id ("FORCE", "WIND"...), NULL for unknown types
int phys_field_type_from_id(const char* id);       // -1
bool phys_field_type_valid(int type);
// The settings as Blender's RNA names ("strength=1;shape=PLANE"...): files and tests; unknown names are skipped.
int phys_field_params(const PhysField* f, char* out, int cap);
void phys_field_set_params(PhysField* f, const char* list);
int phys_collision_params(const PhysCollision* c, char* out, int cap);
void phys_collision_set_params(PhysCollision* c, const char* list);

// Effector weights of a simulation (Blender's EffectorWeights): all (index 0), gravity, and one per field type.
typedef struct PhysWeights {
    float all;           // 1
    float gravity;       // 1
    float type[FIELD_TYPE_MAX]; // 1 each (index by PhysFieldType)
} PhysWeights;
void phys_weights_defaults(PhysWeights* w);

// --- The world of a moment ----------------------------------------------------------------------------------------
enum { PHYS_WORLD_FIELDS = 1, PHYS_WORLD_COLLIDERS = 2, PHYS_WORLD_ALL = 3 };

typedef struct PhysWorld {
    float* data;          // the world buffer (PKW_* in particle_kernel.h): fields, collider triangles, BVH, settings
    int count, cap;       // floats
    int fields, tris, nodes, colliders;
    uint64_t key;         // what it was built from (transforms, meshes, settings); equal keys = equal buffers
    vec3 gravity;         // the scene's gravity (m/s^2)
} PhysWorld;

// Builds the world of the scene as it is now (the caller has evaluated it at `frame`): every object with a field
// (visible ones) and every mesh object with collision (its evaluated mesh in world space). Skips the build when the key
// did not change. False without memory (the world is left empty).
bool phys_world_build(PhysWorld* w, const struct Scene* s, float frame, int what);
// The same with every object's own animation evaluated at frame (anim_target_values; parents as they are now): the
// world of another frame without evaluating the scene there (simulations stepping many frames).
bool phys_world_build_at(PhysWorld* w, const struct Scene* s, float frame, int what);
void phys_world_free(PhysWorld* w);
// S2: while a filter is set, phys_world_build leaves out the collider objects it returns true for (a solver that takes
// them as signed distance grids made on the GPU, sim_sdf.h). NULL: none. Set it around the build and clear it after.
void phys_world_set_collider_skip(bool (*fn)(void* user, int object), void* user);
// An object's world matrix at a frame through its own animation (the parent as it is now).
mat4 phys_object_matrix_at(const struct Scene* s, int object, float frame);
// The force of the world's fields on a point, as a particle of `size` and `charge` would take it (N; divide by mass).
vec3 phys_world_force(const PhysWorld* w, const PhysWeights* weights, vec3 pos, vec3 vel, float size, float charge, int index,
                      int step);
typedef struct PhysHit {
    float t;      // fraction of the segment
    vec3 normal;  // toward the side the segment came from
    int object;   // the collider object
} PhysHit;
// The first collider triangle the segment a -> b crosses (a sphere of radius r); skip_object -1.
bool phys_world_raycast(const PhysWorld* w, vec3 a, vec3 b, float radius, int skip_object, PhysHit* hit);
int phys_world_collider_object(const PhysWorld* w, int collider); // collider index -> object index

// --- Open interface for future solvers -------------------------------------------------------------------------------
// A view of bodies to move: positions, velocities and masses (any of them strided, so particles, hair points or cloth
// vertices fit), with what the step may use.
typedef struct PhysBodies {
    vec3* pos;
    vec3* vel;
    const float* mass;    // NULL: 1
    const float* radius;  // NULL: 0.001
    int count;
    int stride;           // in elements of pos / vel (1: packed)
} PhysBodies;
typedef enum PhysIntegrator { PHYS_INT_EULER = 0, PHYS_INT_MIDPOINT = 1, PHYS_INT_RK4 = 2, PHYS_INT_VERLET = 3 } PhysIntegrator;
typedef struct PhysStepContext {
    const PhysWorld* world;
    const PhysWeights* weights;
    float dt;             // seconds
    int step;             // a counter (randomness)
    int integrator;       // PhysIntegrator
    bool collide;
    void* user;
} PhysStepContext;
typedef struct PhysSolver {
    const char* id;       // "NEWTON", "BOIDS", ... (a future "CLOTH", "HAIR", "RIGID")
    const char* name;     // msgid
    // Moves the bodies by ctx->dt; false when it can't (missing data).
    bool (*step)(const PhysStepContext* ctx, PhysBodies* bodies);
} PhysSolver;
// Registry: the Newtonian solver is built in; others register at startup (not saved: files name the id).
bool phys_solver_register(const PhysSolver* s);
const PhysSolver* phys_solver_find(const char* id);
int phys_solver_count(void);
const PhysSolver* phys_solver_at(int i);
// The built-in Newtonian step over bodies: the world's fields + gravity, the integrator, the colliders (bounce).
bool phys_newton_step(const PhysStepContext* ctx, PhysBodies* bodies);

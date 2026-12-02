// Particle systems (Blender's legacy particle system, extended with ideas from Houdini POPs, Niagara, VFX Graph and
// X-Particles; see CLAUDE.md "Sistema de partículas"):
//   - ParticleSettings: what the particles are and do (Blender's ParticleSettings datablock: emission, velocity,
//     rotation, physics, field weights, display, render) plus a stack of modules (Niagara-style local forces, limits,
//     kills and over-life curves) and an optional expression (Houdini's POP Wrangle, CPU);
//   - ParticleSystem: a settings datablock emitted by a mesh object (Blender's ParticleSystem; a "Particle System" item
//     in the object's modifier stack points to it by uid);
//   - the runtime (not saved, not undone): the state of every particle (attributes in arrays: position + death time,
//     velocity + size, and rotation / angular velocity when used), the frame it is at, and the cache.
// A system keeps a fixed pool of `count` particles; particle p is born at a time that comes from p alone (birth =
// start + (end - start) * p / count), so a frame's state is a pure function of the settings and the scene: the
// simulation is deterministic (same result on every thread count, on the GPU within float rounding, after jumping
// around the timeline).
//
// Cache: like Blender's point cache, but bounded: the state of every frame while it fits the memory budget of the
// system, else a checkpoint every K frames, and a frame in between is simulated again from the checkpoint before it
// (exactly the same, by determinism). Bake keeps every frame (memory, or a folder on disk when use_disk_cache) and
// freezes the system. Only the particles born and not dead at a frame are stored (a range of indices).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "math3d.h"
#include "physics.h"

struct Scene;
struct Object;

#define TL_PSYS_NAME_LEN 64
#define TL_PART_MAX_MODULES 16
#define TL_PART_EXPR_LEN 256
#define TL_PART_PATH_LEN 260
#define TL_PART_MAX_WEIGHTS 32  // objects of an instanced collection with their own count
#define TL_PART_MAX_COLLIDE 8   // other systems a system collides with
#define TL_PART_MAX_PICK 64     // objects of an instanced collection a particle picks from

typedef enum PartEmitFrom { PART_FROM_VERT = 0, PART_FROM_FACE = 1, PART_FROM_VOLUME = 2 } PartEmitFrom;
typedef enum PartDistr { PART_DISTR_JIT = 0, PART_DISTR_RAND = 1 } PartDistr;
typedef enum PartPhysics { PART_PHYS_NONE = 0, PART_PHYS_NEWTON = 1, PART_PHYS_BOIDS = 3 } PartPhysics;
// Viewport display (Blender's display_method; its numbers) plus Tlender's sprite (camera-facing disc)
typedef enum PartDisplay {
    PART_DISPLAY_NONE = 0, PART_DISPLAY_RENDER = 1, PART_DISPLAY_DOT = 2, PART_DISPLAY_CIRCLE = 3, PART_DISPLAY_CROSS = 4,
    PART_DISPLAY_AXIS = 5,
    PART_DISPLAY_SPHERE = 6, // a sphere of the particle size, whatever the render shows
    PART_DISPLAY_OBJECT = 7, // the instanced object or collection (as Render: Object / Collection), whatever the render shows
    PART_DISPLAY_COUNT
} PartDisplay;
// Render as (Blender's render_type): Halo is drawn and rendered as spheres of the particle size (Cycles skips halos;
// spheres are what users expect from it), Object instances a mesh object.
// Collection instances the objects of a collection (collection.h): one picked per particle, or the whole collection.
typedef enum PartRender {
    PART_RENDER_NONE = 0, PART_RENDER_HALO = 1, PART_RENDER_OBJECT = 2, PART_RENDER_COLLECTION = 3, PART_RENDER_COUNT
} PartRender;
// Collisions between particles: the shape of a particle (a sphere, or the shape of an object as a set of spheres)
typedef enum PartColShape { PCOL_SHAPE_SPHERE = 0, PCOL_SHAPE_OBJECT = 1 } PartColShape;
// The sphere's radius: the particle size times a factor, or a custom radius
typedef enum PartColRadius { PCOL_RADIUS_SIZE = 0, PCOL_RADIUS_CUSTOM = 1 } PartColRadius;
// The weight of one object of an instanced collection (Blender's ParticleDupliWeight: object and count)
typedef struct PartInstWeight {
    int object;
    int count;
} PartInstWeight;
typedef enum PartDisplayColor { PART_COLOR_MATERIAL = 0, PART_COLOR_VELOCITY = 1, PART_COLOR_AGE = 2 } PartDisplayColor;

// Modules (kernel/particle_kernel.h PK_MOD_*): type and up to 18 parameters (their meaning per type is there; positions
// are in the emitter's space).
typedef struct ParticleModule {
    uint8_t type;   // PK_MOD_*
    bool on;
    float p[18];
} ParticleModule;

// Boids (Blender's BoidSettings, the rules of its default state, simplified into weights)
typedef struct BoidSettings {
    float air_speed_max, air_speed_min, air_acc_max, air_personal_space; // 10, 0, 0.5, 1
    float separate, flock, cohesion, goal, avoid, avoid_collision, level; // rule weights
    float range;          // neighbor radius (m), Blender's flock range
    int goal_object, avoid_object; // object index, -1
    float max_neighbors;  // neighbors read per boid (16)
} BoidSettings;

typedef struct ParticleSettings {
    char name[TL_PSYS_NAME_LEN];
    bool used;            // slot in use
    int users;            // runtime: systems using it (recounted)
    // Emission
    int count;            // 1000
    float frame_start, frame_end; // 1, 200
    float lifetime, lifetime_random; // 50, 0
    uint8_t emit_from;    // PartEmitFrom (Faces)
    uint8_t distribution; // PartDistr (Jittered)
    bool use_emit_random, use_even_distribution; // true, true
    int seed;             // the settings' seed (the system adds its own)
    // Velocity
    float normal_factor, tangent_factor, tangent_phase; // 1, 0, 0
    vec3 object_align_factor;
    float object_factor, factor_random;
    // Rotation
    bool use_rotations;
    uint8_t rotation_mode, angular_velocity_mode; // PK_ROT_* (Velocity), PK_AVE_* (Velocity)
    float rotation_factor_random, phase_factor, phase_factor_random, angular_velocity_factor;
    // Physics
    uint8_t physics_type; // PartPhysics (Newtonian)
    uint8_t integrator;   // PK_INT_* (Midpoint)
    float mass, particle_size, size_random; // 1, 0.05, 0
    bool use_multiply_size_mass, use_size_deflect, use_die_on_collision;
    float drag_factor, brownian_factor, damping; // 0
    float timestep;       // 0.04 s per frame
    int subframes;        // 0
    float charge;         // the particles' charge for Charge fields (Blender: a Charge field on the settings)
    bool use_collision;   // the scene's colliders act (true)
    PhysWeights weights;  // effector weights (gravity, all, per type)
    BoidSettings boids;
    // Display
    uint8_t display_method;  // PartDisplay (Rendered)
    uint8_t display_color;   // PartDisplayColor
    float display_size;      // 0.1 (Circle / Cross / Axis), dots in pixels: 3
    int display_percentage;  // 100
    bool show_unborn, use_dead;
    // Render
    uint8_t render_type;     // PartRender (Halo)
    int material_slot;       // 1-based slot of the emitter (1)
    int instance_object;     // Object render: the mesh object instanced, -1
    bool use_rotation_instance, use_scale_instance; // false, true
    float instance_scale;    // 1 (multiplies the particle size for objects)
    // Collection render (Blender's instance_collection, use_whole_collection, use_collection_pick_random,
    // use_collection_count with its weights): each particle shows one object of the collection (in turn, or at
    // random), or every object of it.
    int instance_collection; // -1
    bool use_whole_collection, use_collection_pick_random, use_collection_count;
    PartInstWeight inst_weights[TL_PART_MAX_WEIGHTS];
    int inst_weight_count;
    float display_tri_budget; // Object display: millions of triangles drawn at most (the shown share drops; 20)
    // Collisions between particles (particles_collide.c, kernel/particle_contact.h): within the system and with the
    // systems ParticleSystem.collide_with lists; position-based contacts on a hashed grid sorted by cell
    bool use_self_collision;
    uint8_t pcol_shape;        // PartColShape
    uint8_t pcol_radius_mode;  // PartColRadius
    float pcol_radius;         // custom radius (m; 0.05)
    float pcol_radius_factor;  // times the particle size (1)
    int pcol_object;           // the shape object (-1: the instanced object, or each particle's collection object)
    int pcol_spheres;          // spheres per object shape (16)
    float pcol_restitution;    // elasticity 0..1 (0.5)
    float pcol_friction;       // 0..1 (0.3)
    float pcol_damping;        // 0..1: of the relative velocity at a contact (0)
    float pcol_stickiness;     // m/s taken from separating contacts: particles cling together (0)
    int pcol_iterations;       // contact iterations per substep (4)
    // Modules and expression
    ParticleModule modules[TL_PART_MAX_MODULES];
    int module_count;
    char expression[TL_PART_EXPR_LEN]; // "vz += 1 if pz < 0 else 0" style; empty: none (CPU)
    float color[3];          // display color (Material mode without a material)
} ParticleSettings;

// The cache of a system (Blender's point cache settings)
typedef struct ParticleCacheSettings {
    int frame_start, frame_end; // 1, 250
    bool baked;                 // the frames are frozen (bake)
    bool use_disk_cache;        // bake to a folder (next to the .tlend, or the user's folder)
    char path[TL_PART_PATH_LEN]; // disk folder (empty: automatic)
    int budget_mb;              // memory for the frames before checkpoints thin out (512)
} ParticleCacheSettings;

typedef struct ParticleSystem {
    char name[TL_PSYS_NAME_LEN];
    uint32_t uid;               // stable id (the modifier item points to it)
    int object;                 // the emitter (mesh object)
    int settings;               // index into ParticleData.settings
    int seed;                   // 0
    bool show_viewport, show_render; // true, true
    ParticleCacheSettings cache;
    bool use_gpu;               // simulate on the GPU in the viewport (the app falls back to the CPU when it can't)
    // Collisions with other systems (their particles are obstacles: one-way, they don't feel this one): by uid,
    // only systems earlier in the list (they are simulated first)
    uint32_t collide_with[TL_PART_MAX_COLLIDE];
    int collide_with_count;
} ParticleSystem;

typedef struct ParticleData {
    ParticleSettings* settings; // slots (used)
    int settings_cap;
    ParticleSystem* systems;    // in order (grouped by emitter, order of creation)
    int count, cap;
    uint32_t next_uid;
    uint32_t revision;          // bumped by every change through these functions
} ParticleData;

// --- Data -------------------------------------------------------------------------------------------------------------
void particle_settings_defaults(ParticleSettings* ps);
void particle_data_free(ParticleData* d);
bool particle_data_copy(ParticleData* dst, const ParticleData* src); // deep (undo); false without memory
int particles_add_settings(struct Scene* s, const char* name);      // a settings slot with the defaults, -1
int particles_copy_settings(struct Scene* s, int src);              // a copy with a unique name, -1
// A new system on a mesh object with new settings (Blender's "+" in the Particles tab), and its modifier item. Returns
// the system index, -1.
int particles_add_system(struct Scene* s, int object);
// Removes the system (and its modifier item); its settings stay while another system uses them (else freed).
void particles_remove_system(struct Scene* s, int index);
int particles_find_uid(const struct Scene* s, uint32_t uid);  // system index, -1
// Drops the system of a uid without touching the modifier stack (mods_remove calls it for its Particle System items).
void particles_forget_uid(struct Scene* s, uint32_t uid);
int particles_systems_of(const struct Scene* s, int object, int* out, int cap);
void particles_touch(struct Scene* s, int index);              // a change on its settings: its cache is outdated
void particles_settings_touch(struct Scene* s, int settings);  // every system using the settings
const char* particle_display_name(int display); // msgid
// Upkeep (scene.c, the file readers, the modifier stack)
void particles_objects_removed(struct Scene* s, const int* remap, int old_count);
void particles_objects_duplicated(struct Scene* s, const int* copy_of, int count);
void particles_count_users(struct Scene* s);
// Appending src into dst (io_scene_merge): its settings (unique names) and systems (new uids), objects shifted by base;
// the stack items from first_mod on (src's, already appended) follow the new uids.
void particles_merge(struct Scene* dst, struct Scene* src, int base, int first_mod);
// Settings by Blender's RNA names ("count=1000;frame_end=200"...; modules as "mod0=TYPE,on,p0,p1..."); unknown names are
// skipped (newer files).
int particle_settings_params(const ParticleSettings* ps, char* out, int cap);
void particle_settings_set_params(ParticleSettings* ps, const char* list);
bool particle_settings_set_param(ParticleSettings* ps, const char* name, const char* value);

// Presets (intuitive starting points): the system's settings set up for one effect; may add force fields or a ground
// collider to the scene (returns how many objects it added).
typedef enum ParticlePreset {
    PART_PRESET_DEFAULT = 0, PART_PRESET_RAIN, PART_PRESET_SPARKS, PART_PRESET_DUST, PART_PRESET_EXPLOSION,
    PART_PRESET_SMOKE, PART_PRESET_SWARM, PART_PRESET_SNOW, PART_PRESET_FOUNTAIN, PART_PRESET_COUNT
} ParticlePreset;
const char* particle_preset_name(int preset); // msgid
int particles_apply_preset(struct Scene* s, int system, int preset);
const char* particle_module_name(int type);   // msgid
void particle_module_defaults(ParticleModule* m, int type);

// --- Simulation ------------------------------------------------------------------------------------------------------
// One frame's stored state: particles lo..hi-1 (the ones born and not dead), PART_FLOATS per particle (+4 with rotations).
typedef struct ParticleFrame {
    int frame;
    int lo, hi;
    float* data;          // pos.xyz, die, vel.xyz, size [, quat wxyz, ave.xyz, 0]
    bool on_disk;         // baked to disk: data is NULL until read
} ParticleFrame;

// The runtime of a system: its particles at `frame`, as arrays of 4 floats per particle (attributes by array).
typedef struct ParticleRuntime {
    uint32_t uid;
    int count;            // particles allocated
    float* pos;           // x, y, z, die frame
    float* vel;           // vx, vy, vz (m/s), size
    float* rot;           // quaternion w, x, y, z (NULL without rotations)
    float* ave;           // angular velocity x, y, z, 0 (NULL without rotations)
    float frame;          // the frame of the state (-1e30: none)
    int step;             // steps taken since the start (randomness)
    uint64_t key;         // settings, emitter, seed, timestep...: the state and cache belong to it
    uint64_t world_key;   // the fields and colliders the cache was made with
    // the system buffer (particle_kernel.h): settings, emitter geometry, modules
    float* sys;
    int sys_count, sys_cap;
    uint64_t emitter_key; // the emitter mesh the geometry was taken from
    int geo_floats;       // floats of emitter geometry (after the header and modules)
    int geo_end;          // where the geometry ends: the pick table and the collision shapes come after it
    // emitter matrices per frame (anim_target_values), 12 floats each, for frames fstart.. (cache range)
    float* em_mats;
    int em_first, em_count;
    uint64_t em_key;
    // cache
    ParticleFrame* frames;
    int frame_count, frame_cap;
    int cache_every;      // checkpoint interval (1: every frame)
    size_t cache_bytes;
    // stats of the current frame
    int alive;
    double sim_ms;        // last step's time
    bool baking;          // a bake is running: every frame stays in the cache
    bool on_gpu;          // the viewport simulates it on the GPU (particles_gpu.c); the CPU state may be behind
    float gpu_frame;      // the GPU's frame (-1e30)
    bool outdated;        // the GPU state must restart (settings or world changed)
    uint32_t gpu_serial;  // bumped when the CPU state changed in a way the GPU must take (upload)
    // collisions between particles (particles_collide.c): the object shapes as sets of spheres (made when their key
    // changes) and the CPU's buffers
    float* shapes;
    int shape_floats, shape_count;
    uint64_t shape_key;
    float shape_err;      // the shapes' mean surface error (relative to their size)
    struct PartCollideCPU* col;
    char error[128];
} ParticleRuntime;

typedef struct ParticlesRuntime {
    ParticleRuntime* items;
    int count, cap;
    PhysWorld world;      // fields and colliders of the frame being simulated
    float world_frame;
    bool gpu;             // the viewport simulates the systems that allow it on the GPU (set by the renderer)
    void* gpu_ctx;        // particles_gpu.c state (owned by the renderer)
    // Set by the app: the state of a GPU-simulated system at a frame, read back (part_gpu_sync). particles_state_at
    // tries it first for those systems (the render, the exporters), the CPU simulation is the fallback.
    bool (*gpu_sync)(void* user, struct Scene* s, int system, float frame);
    void* gpu_user;
} ParticlesRuntime;

#define PART_FLOATS 8     // per particle and frame without rotations
#define PART_FLOATS_ROT 16

// The scene's runtime (created on first use; scene_clear frees it).
ParticlesRuntime* particles_runtime_get(struct Scene* s);
void particles_runtime_free(struct Scene* s);
ParticleRuntime* particles_runtime_of(struct Scene* s, int system); // created on first use; NULL without memory
const ParticleRuntime* particles_runtime_peek(const struct Scene* s, int system);

// Brings every system's state to the scene's current frame (scene_evaluate calls it after the deformations). Systems the
// viewport simulates on the GPU only get their buffers ready (particles_gpu.c steps them).
void particles_evaluate(struct Scene* s);
// The state of one system at frame on the CPU (render, export, tests): from the cache, else simulated from the checkpoint
// before it (or the start). The scene must be evaluated at that frame. False without memory.
bool particles_state_at(struct Scene* s, int system, float frame);
// The system buffer and the world up to date for frame (GPU path and tests). False without memory.
bool particles_prepare(struct Scene* s, int system, float frame);
// Simulate the state from its frame one frame forward (substeps included), on the thread pool.
bool particles_step_frame(struct Scene* s, int system);
// Clears the system's cache and state (settings changed). Baked systems keep it.
void particles_cache_clear(struct Scene* s, int system);
// Bake (Blender's): every frame of the cache range into memory (or disk with use_disk_cache), the system frozen.
// progress(user, 0..1) may be NULL. False on failure (err: translated).
bool particles_bake(struct Scene* s, int system, void (*progress)(void* user, float f), void* user, char* err, int cap);
void particles_bake_free(struct Scene* s, int system); // Free Bake
// The disk folder of a system's bake (its path, or next to file_path: "<file>_particles/<system>"), UTF-8.
void particles_cache_dir(const struct Scene* s, int system, const char* file_path, char* out, int cap);
// The folder file_path refers to for the disk caches (set by the app when saving / opening). May be "".
void particles_set_file_path(const char* path);

// Particle p of a system is shown at the runtime's frame (born, not dead; or unborn / dead with show_unborn / use_dead).
bool particles_shown(const ParticleSettings* ps, const ParticleRuntime* rt, int p);
// The age of particle p at the runtime's frame as a fraction of its life (0 at birth, 1 at death).
float particles_age(const ParticleSystem* sys, const ParticleSettings* ps, const ParticleRuntime* rt, int p);
// Size factor and color of the over-life modules at an age (1 and the settings' color without them).
float particles_size_factor(const ParticleSettings* ps, float age);
vec3 particles_color(const ParticleSettings* ps, float age, vec3 vel);
// The world matrix of the emitter at a frame (its own animation; the parent as it is now).
mat4 particles_emitter_matrix(const struct Scene* s, int object, float frame);

// --- Render ----------------------------------------------------------------------------------------------------------
// The spheres (Halo) of every renderable system at the scene's current frame: center xyz, radius, material per sphere.
// Object instances (Object render) are flattened into world triangles by render.c through particles_instances.
typedef struct ParticleSpheres {
    float* data;          // 4 floats per sphere
    int* material;        // scene material index (-1: default; PART_MAT_PARTICLE_COLOR: the default with the particle's color)
    int* object;          // emitter object
    float* info;          // Particle Info: KINFO_PART_SIZE_REC floats per sphere (index, random, age, lifetime...), or NULL
    int count;
} ParticleSpheres;
bool particles_render_spheres(struct Scene* s, bool render, ParticleSpheres* out);
void particles_spheres_free(ParticleSpheres* sp);
// A material request: Cycles' default surface whose color is the particle's (Particle Info's Color, the Color over Life
// module): spheres and instanced meshes without a material of a system with that module.
#define PART_MAT_PARTICLE_COLOR (-2)
#define PART_INFO_FLOATS 17 // = KINFO_PART_SIZE_REC (kernel_types.h)
typedef struct ParticleInstance {
    mat4 m;               // instance world matrix
    int object;           // the instanced object
    bool particle;        // a particle's instance (info below); false: a collection instance
    bool particle_color;  // its triangles without a material take the particle's color (PART_MAT_PARTICLE_COLOR)
    float info[PART_INFO_FLOATS]; // Particle Info (KINFO_PART_*), when particle
    const struct Mesh* mesh; // the mesh it shows (a crowd agent's pose, crowd.h), NULL: the object's evaluated mesh
    uint32_t slot_mask;   // crowd agents: the material slots it shows (bit per slot; a part split by the agent's colors), 0: all
    bool tinted;          // crowd agents: its materials' colors times Particle Info's Color over the slot's own (render.c)
    int owner1;           // a collection instance: its instancing empty + 1 (S35: it moves with it over the shutter), 0: none
} ParticleInstance;
// Instances of Object render systems; count in *n (malloc'd, NULL when none). max_tris: the triangle budget (the
// instances beyond it are dropped; *dropped counts them).
ParticleInstance* particles_render_instances(struct Scene* s, bool render, int* n, uint64_t max_tris, int* dropped);

// The objects a system instances (Object: its object; Collection: the collection's objects with a mesh, recursive, in
// its order) and their counts (Blender's dupliweights with use_collection_count, else 1). Returns how many (<= cap).
int particles_instance_objects(const struct Scene* s, const ParticleSettings* ps, int* objs, int* counts, int cap);
int particles_collection_objects(const struct Scene* s, const ParticleSettings* ps, int* objs, int* counts, int cap);
// The part of an instance from its object (Blender's Object Rotation / Object Scale, and with Whole Collection where
// the object is in the collection): object space -> the particle's space at size 1.
mat4 particles_object_part(const struct Scene* s, const ParticleSettings* ps, int object);
// The settings the viewport instances with: Display As Object shows the render's object or collection even when the
// render is something else (its instance object, or its collection when it has one).
ParticleSettings particles_display_settings(const ParticleSettings* ps);
// The instance's world matrix: the part scaled by the particle size, turned by its rotation (quat wxyz, NULL: none),
// at its position.
mat4 particles_instance_matrix(mat4 part, vec3 pos, const float* quat, float size);
// Collisions between particles (particles_collide.c): the floats the system buffer needs after the pick table, and
// writing them at `at` (the header's PKS_COL_*); returns where it ended (-1 without memory).
int particles_collide_extra_floats(struct Scene* s, int system);
int particles_collide_build(struct Scene* s, int system, ParticleRuntime* rt, int at);
// One substep's contacts (after the particles moved): within the system, and against obst (4 floats per particle of
// other systems: position, radius). False without memory.
bool particles_collide_substep(struct Scene* s, int system, ParticleRuntime* rt, float t0, float t1, const float* obst, int nobst);
void particles_collide_free(ParticleRuntime* rt);
float particles_collide_radius(const ParticleSettings* ps); // the sphere radius at the particle size
uint64_t particles_collide_key(const struct Scene* s, const ParticleSettings* ps); // what the object shapes are made from
// Alive particles of every system at the current frame (status bar)
int particles_alive_total(const struct Scene* s);
// The expression module: compile check (err with the column); variables px py pz vx vy vz age life size id t
bool particles_expression_check(const char* text, char* err, int cap);

// --- For the GPU path (particles_gpu.c) -----------------------------------------------------------------------------
int particles_born_count(const ParticleSettings* ps, float t); // particles 0..n-1 may be born at t (+ a margin)
int particles_substeps(const ParticleSettings* ps);            // steps per frame
// The emitter's matrices at t0 and t1 (rows of two 3x4, as PKS_M0 / PKS_M1)
void particles_step_matrices(const ParticleRuntime* rt, float t0, float t1, float out[24]);
bool particles_runtime_alloc(struct Scene* s, int system);     // the state arrays for the settings' count
// The CPU state was filled from elsewhere (the GPU) for frame: counts the alive ones, keeps it in the cache.
void particles_runtime_adopt(struct Scene* s, int system, float frame);
// The world (fields, colliders) for a frame in the scene's runtime (particles_runtime_get(s)->world).
bool particles_world_for(struct Scene* s, int system, float frame);
// The GPU can simulate these settings (Newtonian or none, no expression): the viewport then steps them there.
bool particles_gpu_capable(const ParticleSettings* ps);
// The frame particle p is born at (start + (end - start) * p / count)
float particles_settings_birth(const ParticleSettings* ps, int p);

// Hair dynamics with an open scope: a solver per guide curve, chosen by name (Hair.dyn.solver) from a registry, so
// the advanced physics can come later as another solver without touching the hair data. The children follow the
// simulated guides (their shapes go back to the rest space, then the interpolation runs as usual).
//
// Built-in solvers:
//  "realistic" (the default since v59, hair_physics.c): the whole frame at once on the GPU (CPU reference: the same
//    kernel, hair_sim_kernel.h): TressFX / Frostbite style strands with global and local shape (frames carried from the
//    root triangle), follow the leader, hair-hair friction and volume on a grid, the deformed surface as a signed
//    distance field, the scene's fields and colliders.
//  "strand" (the default before v59): world space, so moving or turning the object or its armature makes the hair lag and swing
//    (inertia, blended with the object's rigid motion by HairDynamics.inertia). Verlet points; the roots ride on the
//    posed surface interpolated across the substeps (their velocity enters the strands), a weak pull to the rest shape,
//    local bending constraints (each segment keeps its angle to the one before it, carried by that one's rotation),
//    inextensible lengths with a stretch limit, the scene's fields and colliders and the hair's own surface.
//  "spring" (files before v41): Verlet in the surface's space pulled back to the rest shape (no inertia).
// The scene's physics (physics.h: Scene.gravity, the force fields and the colliders of the particles) reach a solver
// through HairSimEnv: the forces as an acceleration at a point, the colliders as a callback that moves a point's step
// out of them (scene_evaluate_hair fills it from a PhysWorld), and the own surface as a push-out callback.
//
// Cache: every simulated frame's state is kept (HairSim.cache, like the particles' point cache; past a budget only
// every 8th frame), keyed by a hash of that frame's inputs (targets, gravity, the physics world). Going back to a
// cached frame restores it; a frame that cannot be reached by one step is caught up by evaluating the scene at the
// frames between (scene_hair_catch_up, called by app_set_frame before a frame change): playback, a jump on the
// timeline and the sequence render (Ctrl+F12) give the same result.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "hair.h"
#include "math3d.h"

struct Scene;

// Force on a point (world space, newtons per kilogram, i.e. an acceleration) at a position and velocity; NULL none.
typedef vec3 (*HairForceFn)(void* user, vec3 pos, vec3 vel);
// A point's step from -> *to (world space) against the colliders: true when it hit one and *to was moved to the
// surface (sliding along it); NULL none.
typedef bool (*HairCollideFn)(void* user, vec3 from, vec3* to, float radius);
// A point (world space) out of the hair's own surface by at least `margin`: true when *p was moved.
typedef bool (*HairPushFn)(void* user, vec3* p, float margin);

// What the scene gives a simulation besides the guides (hair_sim_update; NULL: Blender's -9.81 m/s^2 down, nothing else).
typedef struct HairSimEnv {
    vec3 gravity;          // world space, m/s^2 (Scene.gravity, zero without use_gravity); times HairDynamics.gravity
    HairForceFn force;     // the force fields
    void* force_user;
    HairCollideFn collide; // the colliders
    void* collide_user;
    float radius;          // the points' collision radius (m)
    HairPushFn surface;    // the hair's own surface (HairDynamics.collide_surface), NULL
    void* surface_user;
    uint64_t key;          // what else the step depends on (the physics world's key): part of the cache's check
    // For the solvers that step a whole frame at once (HairSolver.frame, the GPU's): v59
    const float* root_q;   // per curve: its root triangle's frame on the posed surface (world; quaternion x y z w)
    const struct HairSurfaceIn* surf; // the deformed surface to keep out of (HairDynamics.collide_surface), NULL
    const float* phys;     // the physics world buffer (physics.h's PhysWorld.data: fields and colliders), NULL
    int phys_count;
    int step;              // the frame (the fields' noise)
    // The bake: the folder of its files (resolved, "" or NULL: memory), and whether this evaluation is baking (every
    // frame kept, past the budget, and written to the folder)
    const char* bake_dir;
    bool baking;
} HairSimEnv;

// The deformed surface for a whole-frame solver: object space vertices, their triangles (vertex indices), the matrix to
// world, and keys (`key` changes when the vertices move, `topo` when the triangles do).
typedef struct HairSurfaceIn {
    const vec3* verts;
    uint32_t vert_count;
    const uint32_t* tris;
    uint32_t tri_count;
    mat4 to_world;
    uint64_t key, topo;
} HairSurfaceIn;

// What a solver gets every step. Positions in the surface object's space, deformed (world space for a world_space
// solver: then to_world is the identity); `target` is each point's rest shape carried by its root triangle's
// deformation (where the guide is at rest on the posed surface), for a world_space solver interpolated to the substep.
typedef struct HairSimInput {
    const HairGuides* guides;  // curve offsets (start), counts
    const vec3* target;        // per point: its rest place on the deformed surface (pts layout)
    const HairDynamics* settings;
    vec3 gravity;              // in the solver's space (m/s^2): the environment's gravity * settings->gravity
    float dt;                  // seconds of this step
    HairForceFn force;         // external forces (physics.h), NULL
    void* force_user;
    HairCollideFn collide;     // colliders (physics.h), NULL
    void* collide_user;
    float radius;              // collision radius of the points
    mat4 to_world;             // solver space to world (for the forces and the colliders)
    HairPushFn surface;        // own surface (world_space solvers), NULL
    void* surface_user;
    float margin;              // its distance (m)
    // World-space solvers, before the first substep of a frame: the object's rigid motion over the frame and how much of
    // it the points follow (1 - inertia); `motion_on` false on the other substeps.
    mat4 motion;
    float follow;
    bool motion_on;
    // Whole-frame solvers (HairSolver.frame): last frame's targets and root frames, this frame's root frames (`target`
    // is this frame's), the substeps (dt is one substep), the surface, the physics world and the frame
    const vec3* prev_target;
    const float* root_q;      // per curve x y z w (world)
    const float* prev_root_q;
    int substeps;
    const HairSurfaceIn* surf;
    const float* phys;
    int phys_count;
    uint64_t phys_key;
    int step;
} HairSimInput;

// A solver: its state is opaque. `reset` puts the points at the targets (the first frame).
typedef struct HairSolver {
    const char* name;  // stored in files ("strand", "spring")
    const char* label; // msgid
    void* (*create)(const HairSimInput* in);
    void (*reset)(void* state, const HairSimInput* in);
    void (*step)(void* state, const HairSimInput* in);
    const vec3* (*points)(const void* state); // current positions (pts layout)
    void (*destroy)(void* state);
    // Optional: the state as bytes for the frame cache (NULL: no cache, jumps start over at the targets)
    size_t (*state_size)(const void* state);
    void (*save)(const void* state, void* dst);
    void (*load)(void* state, const void* src);
    bool world_space;  // simulates in world space (inertia): targets, gravity, fields given in world space
    // Optional (v59): a whole frame at once (all its substeps; the GPU solver), instead of `step` per substep
    void (*frame)(void* state, const HairSimInput* in);
    // Optional: where the last frame ran ("GPU" / "CPU", a msgid) and how long it took (ms)
    const char* (*device)(const void* state, double* ms);
} HairSolver;

bool hair_solver_register(const HairSolver* s); // false when the name is taken or the registry is full
const HairSolver* hair_solver_find(const char* name);
int hair_solver_count(void);
const HairSolver* hair_solver_at(int i);

typedef struct HairSimFrame {
    int frame;
    uint64_t hash;   // the inputs of that frame (hair_sim_update)
    void* data;      // the solver's state, plus the world targets and matrix of the frame (world_space solvers)
    size_t size;
} HairSimFrame;

#define HAIR_SIM_CACHE_MB 256

// The simulation of one hair (in its runtime): the solver's state, the frame it shows and the cache.
typedef struct HairSim {
    const HairSolver* solver;
    void* state;
    int frame;          // the frame simulated last
    uint32_t points;    // pts layout it was made for
    uint64_t layout;    // guides' counts it was made for
    uint64_t settings;  // the settings and rest shapes it was made for (a change clears the cache)
    bool from_start;    // the state comes from the first frame by steps (a reset mid-timeline is not cached)
    // World-space solvers: the previous frame's world targets and matrix, and the points back in the surface's space
    vec3* prev_target;
    mat4 prev_world;
    vec3* out;
    vec3* sub_target;   // scratch: a substep's targets
    float* prev_rootq;  // whole-frame solvers: last frame's root frames (4 per curve)
    float* rootq;       // scratch: this frame's (identity when the scene gives none)
    uint32_t curves;
    bool baking;        // this evaluation bakes (hair_sim_update from HairSimEnv.baking)
    char dir[300];      // the disk bake's folder ("" none)
    HairSimFrame* cache;  // sorted by frame
    int cache_count, cache_cap;
    size_t cache_bytes;
} HairSim;

void hair_sim_free(HairSim* sim);
bool hair_sim_active(const HairSim* sim);
// Brings the simulation to `frame`: the first frame (or a new layout) resets it to the targets; the next frame steps
// (substeps); a cached frame whose inputs match is restored; otherwise it continues from the latest cached frame
// before it with one step (scene_hair_catch_up evaluates the frames between first). Returns true when the points
// changed.
bool hair_sim_update(HairSim** sim, const HairDynamics* settings, const HairGuides* guides, const vec3* target, int frame,
                     int frame_start, float fps, mat4 to_world, const HairSimEnv* env);
// The positions in the surface object's space (deformed), pts layout.
const vec3* hair_sim_points(const HairSim* sim);
// The first frame from which the simulation must be stepped one frame at a time to show `frame` exactly (the state put
// there when it comes from the cache), or `frame` itself when it can be shown directly.
int hair_sim_resume(HairSim* sim, int frame, int frame_start);
void hair_sim_cache_clear(HairSim* sim);
bool hair_sim_has_frame(HairSim* sim, int frame);  // in the cache (memory)
size_t hair_sim_cache_bytes(const HairSim* sim);
// Where the solver's last frame ran ("GPU"/"CPU", msgids; NULL when it does not say) and its time (ms).
const char* hair_sim_device(const HairSim* sim, double* ms);
// Deletes the bake files (hair_*.tlhs) of a folder; returns how many.
int hair_sim_disk_delete(const char* dir);
int hair_sim_cached_frames(const HairSim* sim);

// Before showing `frame` (app_set_frame, the sequence render): evaluates the scene at the frames between each hair
// simulation's last valid state and `frame`, so the dynamics reach it as by playing. The scene's current frame is
// left at `frame` (not evaluated: the caller evaluates it). Returns the frames evaluated.
int scene_hair_catch_up(struct Scene* s, int frame);

// S2: the colliders the last scene_evaluate_hair gave the GPU solver as signed distance grids made on the GPU
// (sim_sdf.h): how many, and the time of making them (wall clock and on the GPU, ms).
int hair_sdf_stats(double* wall_ms, double* gpu_ms);
// Where the last scene_evaluate_hair spent its time (ms, summed over the hairs): the bench and the dynamics panel.
typedef struct HairEvalProfile {
    double runtime_ms;  // hair_runtime (children table, guide table from the guides)
    double targets_ms;  // the rest shapes on the posed surface (and the deformed surface it needs)
    double surface_ms;  // the own surface's collider
    double sim_ms;      // the solver (all substeps)
    double back_ms;     // the simulated guides back to the rest space and their guide table
    double total_ms;
    int simulated;      // hairs that stepped
} HairEvalProfile;
const HairEvalProfile* hair_eval_profile(void);

// The GPU the hair simulations run on (the app's device, attached by the renderer; the tests attach theirs). Without one
// the GPU solver runs its CPU reference.
#include <vulkan/vulkan.h>
void hair_sim_gpu_attach(VkPhysicalDevice gpu, VkDevice device, VkQueue queue, uint32_t family);
void hair_sim_gpu_detach(void);
VkDevice hair_sim_gpu_device(void); // the attached one, VK_NULL_HANDLE

// The bake (hair_scene.c): every frame of the scene's range simulated from the first and kept (memory, or files with
// HairDynamics.bake_disk), then played back with the settings locked until it is freed. Blocking (task: tasks.h, 0).
bool scene_hair_bake(struct Scene* s, int obj, int task, char* err, int cap);
void scene_hair_free_bake(struct Scene* s, int obj);
// The bake files' folder of a hair object: HairDynamics.bake_dir, else <scene file>_hair/<object> (the config folder for
// a scene without a file).
void hair_bake_dir(const struct Scene* s, int obj, char* out, int cap);
void hair_sim_set_file_path(const char* path); // the scene file (app.c, on open and save)
void hair_sim_register(void);                  // sim_registry.c

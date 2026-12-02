// Simulations of the scene (rigid bodies, destruction, foliage, cloth and soft bodies, smoke and fire, liquids,
// granular media...): the registry the scene evaluation, the timeline's cache bar, Bake all and the jumps on the
// timeline go through. Each simulation keeps its own data and runtime (its own file); this only knows the callbacks.
//
// The contract of the physics wave (2026-10-23): every simulation registers one SimType in sim_registry.c (one line)
// and its UI (Physics tab panel, Add > Simulation presets, Object > Quick Effects) in app_sim_registry.c (app_sim.h).
//
// Real time and cache, the same for all: while the timeline moves forward one frame at a time `evaluate` advances the
// simulation one frame and stores it in its cache (memory budget of its own); a frame already cached (or baked) is
// restored instead of simulated; a jump goes through `catch_up` (the frames in between simulated, as by playing). Bake
// fills every frame of the range (memory or disk) and freezes the simulation until Free Bake.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct Scene;

// When scene_evaluate calls a simulation (scene.c):
//   TRANSFORMS: first, before the deformations (rigid bodies and destruction move objects; call scene_update_world).
//   GEOMETRY:   after the deformations and the modifier stacks (cloth, soft bodies, ropes replace a deformed mesh).
//   FIELDS:     last, after the hair and the particles (smoke, liquids, granular: they read the evaluated meshes).
typedef enum SimStage { SIM_STAGE_TRANSFORMS = 0, SIM_STAGE_GEOMETRY = 1, SIM_STAGE_FIELDS = 2, SIM_STAGE_COUNT } SimStage;

// State of a frame in a simulation's cache (the timeline's cache bar, like Blender's).
typedef enum SimFrameState {
    SIM_FRAME_NONE = 0,     // not simulated
    SIM_FRAME_CACHED = 1,   // in the real time cache
    SIM_FRAME_BAKED = 2,    // baked (memory or disk)
    SIM_FRAME_OUTDATED = 3, // cached, but a setting changed since (Blender's outdated cache)
} SimFrameState;

typedef struct SimStats {
    int elements;           // bodies, particles, vertices, active voxels... (what the simulation counts)
    int frames_cached;
    size_t memory;          // bytes of cache (memory) + runtime
    double ms_step;         // last step (wall clock, ms)
    bool gpu;               // the last step ran on the GPU
    bool baked;
    char info[128];         // one line for the UI ("12 400 corpos, 3 ilhas ativas")
} SimStats;

typedef struct SimType {
    const char* id;         // "RIGID", "DESTRUCTION", "FOLIAGE", "CLOTH", "SOFTBODY", "ROPE", "SMOKE", "LIQUID", "GRANULAR"
    const char* name;       // msgid ("Corpos rígidos")
    int icon;               // UiIcon (int: the core doesn't include the UI)
    int stage;              // SimStage
    int order;              // within the stage (smaller first): rigid 10, destruction 20, foliage 30, cloth 40...
    // Instances of this type in the scene (worlds, domains, systems): what the cache bar and Bake all list.
    int (*count)(const struct Scene* s);
    // Name of instance i (and the object it belongs to, -1 for a scene-wide one).
    void (*instance)(const struct Scene* s, int i, char* name, int cap, int* object);
    // The scene is at s->frame_current (evaluated up to this stage): advance, restore or reset to reach it.
    void (*evaluate)(struct Scene* s);
    // A jump to `frame` (app_set_frame, Ctrl+F12): simulate the frames between the last valid state and it, as by
    // playing. Returns the frames simulated. NULL: evaluate handles jumps itself.
    int (*catch_up)(struct Scene* s, int frame);
    void (*reset)(struct Scene* s, int i);    // forgets the cache (not the bake) of instance i (-1: all)
    // Bake instance i over its range: blocking, progress and cancel through tasks.h (task_id may be 0). False with
    // a message on failure or cancel.
    bool (*bake)(struct Scene* s, int i, int task_id, char* err, int cap);
    void (*free_bake)(struct Scene* s, int i);
    // The state of `count` frames from `start` (SimFrameState per frame). Returns how many it wrote.
    int (*frame_states)(const struct Scene* s, int i, int start, int count, uint8_t* out);
    void (*stats)(const struct Scene* s, int i, SimStats* out);
    // The scene is being freed or cleared: free the runtime this type keeps for it (caches, GPU state).
    void (*scene_freed)(struct Scene* s);
    // (Session C, 2026-10-24; both optional, NULL: never.)
    // The first frame this type must simulate (step) to show `frame`, INT_MAX when it is shown as it is (cached,
    // baked, out of range). What sim_background_tick walks toward.
    int (*pending)(struct Scene* s, int frame);
    // The type writes the deformed copy of this mesh object itself (the liquid's surface, the terrain's heights):
    // scene_evaluate leaves its Mesh.deformed alone instead of turning it off.
    bool (*owns_mesh)(const struct Scene* s, int object);
    // (Plan item S3; all three or none.) The bake of instance i a frame at a time, into the one disk cache (simcache.h:
    // a .tlsim per instance), so it runs between UI frames, is interrupted without losing what is done and goes on later
    // (sim_bake.h drives it). A type without them bakes only through `bake`, in one blocking call.
    // Starts the bake, or finds one cut short that is still valid: the frame range and the first frame still to
    // simulate (`next`; end + 1 when the bake is already whole). On return the scene was evaluated at next - 1.
    bool (*bake_begin)(struct Scene* s, int i, int* start, int* end, int* next, char* err, int cap);
    // The scene was just evaluated at `frame` (the frames come in order from `next`): true when the frame is in the file.
    bool (*bake_frame)(struct Scene* s, int i, int frame, char* err, int cap);
    // The bake ended: done (every frame written: the instance is baked) or stopped (the file stays for the next time).
    void (*bake_end)(struct Scene* s, int i, bool done);
} SimType;

// Registry (up to 32 types; registering an id again replaces it). The built-in ones register on first use.
bool sim_type_register(const SimType* t);
int sim_type_count(void);
const SimType* sim_type_at(int i);
const SimType* sim_type_find(const char* id);
void sim_register_builtin(void); // sim_registry.c: one line per simulation of the wave

// scene_evaluate: every type of the stage, in order.
void sim_evaluate_stage(struct Scene* s, int stage);
// app_set_frame: every type's catch_up; returns the frames simulated.
int sim_catch_up(struct Scene* s, int frame);
// Bake all (every instance of every type, in stage order), free all bakes, reset all caches.
bool sim_bake_all(struct Scene* s, int task_id, char* err, int cap);
void sim_free_all_bakes(struct Scene* s);
void sim_reset_all(struct Scene* s);
void sim_scene_freed(struct Scene* s);
// The scene at `frame`: the animation applied, the world matrices and the evaluation (what a bake does per frame).
void sim_eval_frame(struct Scene* s, int frame);
// The scene's file changed (opened, saved, new: "" or NULL): where every simulation's disk cache goes.
void sim_set_scene_file(const char* tlend_path);
// Sum of every instance's stats (the status line of the Physics tab).
void sim_stats_total(const struct Scene* s, SimStats* out);

// --- Moving simulations and simulating between UI frames (session C, 2026-10-24) ---
//
// Interactive: on while the app transforms objects (G/R/S, the manipulator). The simulations neither reset nor step
// then: each keeps showing the frame it has, carried along with its domain (the data lives in the domain's space), and
// the change is seen when the move ends (the keys differ: outdated, simulated again).
void sim_set_interactive(bool on);
bool sim_interactive(void);
// The armature object being posed (Pose Mode with the timeline stopped; -1 none): its bone physics shows the Animated
// layer, so its simulated bones can be posed and keyed; playing (or out of Pose Mode) the physics follows those keys.
void sim_set_posing(int object);
int sim_posing(void);
// Deferred: the app sets it. An evaluation that would simulate the frames up to a jump on the spot (a setting or an
// object changed away from the start frame) only shows what it has; sim_background_tick then simulates the missing
// frames a slice at a time, so the UI never freezes. Off (tests, scripts): simulated at once, as before.
void sim_set_deferred(bool on);
bool sim_deferred(void);
// Simulates toward the scene's frame for up to `budget` seconds (whole frames: one may pass it), then evaluates the
// scene at its frame again. True while frames are still missing. Nothing while interactive.
bool sim_background_tick(struct Scene* s, double budget);
// The first frame some type must step to show `frame` (the types' pending), INT_MAX when none.
int sim_pending(struct Scene* s, int frame);
// Some type writes this mesh object's deformed copy itself (SimType.owns_mesh).
bool sim_owns_mesh(const struct Scene* s, int object);
// True while sim_background_tick (or a catch up) evaluates the frames before the shown one: nothing of them is drawn, so the
// simulations may skip their display work (the liquid's surface, the terrain's mesh).
bool sim_ticking(void);
// The speed-ups of session S3 (cached voxelized colliders and emitters, the static colliders merged, the bakes written on
// threads, the GPU's sparse blocks): on by default; off with TLENDER_SIM_LEGACY=1 or sim_set_fast(false) (A/B and the
// tests that the results do not change).
void sim_set_fast(bool on);
bool sim_fast(void);

// Scene evaluation graph, object level (I45): what scene_evaluate did, how long each stage and each object took, and
// which objects form an island (a character: what is tied by parenting, Armature modifiers, constraints and modifier
// references).
//
// The rig's own graph (rig.h: drivers, objects, bones; dirty hashes, thread pool, profiler) evaluates transforms and
// poses. This is the layer after it: the deformations (shape keys, Armature modifier) and the modifier stacks. A mesh
// is deformed again only when what it reads changed (Mesh.deform_key); the ones that changed are independent of each
// other once the rig ran, so they run on the thread pool, one mesh per item. The result is the serial loop's, bit for
// bit: each mesh runs the same function on its own data.
#pragma once

#include <stdbool.h>
#include <stdint.h>

struct Scene;

// Stages of scene_evaluate, in order.
enum {
    SCENE_STAGE_RIG = 0,     // collections, transforms, the rig graph
    SCENE_STAGE_CURVES,
    SCENE_STAGE_SIM_MOVE,    // rigid bodies and destruction
    SCENE_STAGE_DEFORM,      // shape keys and Armature modifiers
    SCENE_STAGE_MODIFIERS,   // the stacks that make geometry
    SCENE_STAGE_SIM_GEOMETRY,
    SCENE_STAGE_HAIR,
    SCENE_STAGE_PARTICLES,
    SCENE_STAGE_FIELDS,
    SCENE_STAGE_COUNT
};
const char* scene_stage_name(int stage); // msgid

// Deformations on the thread pool. AUTO (the default): when two or more small meshes changed in one evaluation and
// together they have at least SCENE_PARALLEL_MIN_VERTS vertices. A large mesh already splits its own vertices among
// the threads, and Muscles & Fat reads the simulation: those run one after the other. OFF / ON (any size) are for
// tests and measurements.
enum { SCENE_PARALLEL_AUTO = 0, SCENE_PARALLEL_OFF, SCENE_PARALLEL_ON };
#define SCENE_PARALLEL_MIN_VERTS 4000
void scene_eval_set_parallel(struct Scene* s, int mode);
int scene_eval_parallel_mode(const struct Scene* s);

typedef struct SceneEvalStats {
    int deform_nodes;    // meshes with a deformation in the last evaluation
    int deformed;        // of them, the ones computed again (the others were clean)
    int deferred;        // left for whoever reads them (GPU skinning draws them without the CPU copy)
    bool parallel;       // the deformations of the last evaluation ran on the thread pool
    double ms;           // the last evaluation
    double stage_ms[SCENE_STAGE_COUNT];
    // The last evaluation that deformed something (in playback most interface frames have nothing to do)
    int busy_deformed;
    bool busy_parallel;
    double busy_deform_ms;
    uint32_t evaluations;
} SceneEvalStats;
SceneEvalStats scene_eval_stats(const struct Scene* s);

// --- Profiler: cost per node (an object's deformation or modifier stack), always measured -------------------------
enum { SCENE_NODE_DEFORM = 0, SCENE_NODE_MODIFIERS, SCENE_NODE_KINDS };
typedef struct SceneProfItem {
    int object;
    int kind;       // SCENE_NODE_*
    float ms;       // per evaluation, smoothed
    float last_ms;
    uint32_t runs;
} SceneProfItem;
// The most expensive first. Returns how many.
int scene_eval_profile_items(const struct Scene* s, SceneProfItem* out, int cap);
void scene_eval_profile_reset(struct Scene* s);
// Smoothed ms of a stage per evaluation that spent time in it.
float scene_eval_stage_ms(const struct Scene* s, int stage);

// --- Islands -------------------------------------------------------------------------------------------------------
// island_of[object] (object_count entries): objects tied by parent, Armature modifier, constraint targets and
// modifier references share a number (0..count-1, in order of first object). Returns the count; 0 without memory.
int scene_eval_islands(const struct Scene* s, int* island_of);
// Objects evaluated again when `object` changes (its island without itself is the upper bound; this follows the
// direction: children, the meshes its armature deforms, who targets it, who references it in a modifier).
// out may be NULL. Returns how many.
int scene_eval_dependents(const struct Scene* s, int object, int* out, int cap);

// --- For scene.c and modifier_eval.c -------------------------------------------------------------------------------
void scene_eval_begin(struct Scene* s);
void scene_eval_stage(struct Scene* s, int stage, double seconds);
void scene_eval_node(struct Scene* s, int object, int kind, double seconds);
void scene_eval_deform_done(struct Scene* s, int nodes, int deformed, int deferred, bool parallel);
void scene_eval_end(struct Scene* s, double seconds);
void scene_eval_free(struct Scene* s);

// --- The modifier stack by object ----------------------------------------------------------------------------------
// The items of each object (indices into Scene.mods.items, in stack order), for the stack as it was when built: valid
// while the stack keeps its items array, count and revision and the scene its object count (mods_* bump the revision;
// a stack copied back by undo is a new array). scene_evaluate builds it again after mods_sync; nothing else builds it (the
// pool threads only read it). mods_of_object, mods_find, mods_object_uses_stack... use it: with 10 000 objects and
// 2 500 modifiers each of those scanned the whole stack once per object, ~70 ms of an evaluation with nothing to do.
void scene_eval_mods_index(struct Scene* s);
// The object's items and *n, or NULL when the index is not valid (the caller scans the stack).
const int* scene_eval_mods_of(const struct Scene* s, int object, int* n);

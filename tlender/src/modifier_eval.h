// Evaluating the modifier stacks (modifier.h). scene_evaluate keeps its own fast path for meshes that only have the
// Armature / Mesh Sequence Cache modifiers (GPU skinning, deformation on demand); the objects with a modifier that
// makes geometry go through mods_evaluate, which writes the result into the mesh's deformed copy. Each object keeps a
// cache (Mesh.mod_cache): the key of the inputs of its result (the mesh's revisions, every active modifier's settings,
// the referenced objects' meshes and placement relative to it, the armature's pose) and the result of the stages
// before the first Armature / Cache (the "static" part), so moving the object evaluates nothing and playing an
// animation evaluates only the stages from the Armature on.
#pragma once
#include <stdbool.h>

#include "modifier.h"

struct Scene;
struct Mesh;

// Evaluates the objects whose stacks make geometry, the referenced objects (cutters, mirror objects) first; the
// object in Edit Mode (edit_object, -1) shows only the modifiers on in Edit Mode. scene_evaluate calls it.
void mods_evaluate(struct Scene* s, int edit_object);
// The object goes through mods_evaluate (a modifier besides Armature / Mesh Sequence Cache is on now).
bool mods_object_uses_stack(const struct Scene* s, int object, bool editmode);
// One modifier alone on a mesh (Apply): false when it changes nothing (out is then empty).
bool mod_eval_single(struct Scene* s, int object, const Modifier* md, const struct Mesh* in, struct Mesh* out, bool render);
// The render's mesh when the render stack differs from the viewport's (render levels, the Render toggles): a new mesh
// (the caller frees it with mods_mesh_delete), else NULL (object_eval_mesh is the render's).
struct Mesh* mods_eval_render(struct Scene* s, int object);
// The stack evaluated for an exporter: with_deform false leaves the Armature / Cache out. NULL when no modifier changes
// the mesh (use the mesh itself). Freed with mods_mesh_delete.
struct Mesh* mods_eval_export(struct Scene* s, int object, bool with_deform, bool render);
void mods_mesh_delete(struct Mesh* m);
// Statistics of the last evaluation of an object (the panel shows them): milliseconds and the stages run.
double mods_last_ms(const struct Scene* s, int object);
// Stages run by the last evaluation of an object (the others came from the cache).
int mods_last_ran(const struct Scene* s, int object);
// A mesh shared by several objects with stacks (linked duplicates): the first object's result is the mesh's deformed
// copy; each other object's is its own. mods_object_result: that object's result (the mesh itself when its stack
// changed nothing), NULL when the object is the first one or has none of its own (object_eval_mesh asks it first).
const struct Mesh* mods_object_result(const struct Mesh* m, int object);
// The other objects' results of a mesh (their GPU buffers are released with the mesh's). Returns how many (all of them,
// even past cap).
int mods_slot_meshes(const struct Mesh* m, struct Mesh** out, int cap);
// Stacks evaluated on the thread pool by the last mods_evaluate (tests): the stacks that read nothing outside their
// object, on meshes no other object uses (modifier_eval.c, par_safe).
int mods_parallel_last(void);
// Solidify stages after a deformation evaluated by their positions only, on the topology of the frame before (tests).
uint32_t mods_solidify_fast_hits(void);
uint32_t mods_deform_fast_hits(void); // deformers (Displace, Delta Mush, Lattice...) written into their last output
// How many times the stack of an object was really evaluated (benchmarks: a cached frame does not count).
uint32_t mods_eval_count(const struct Scene* s, int object);
// Stage outputs reused as topology templates from frame to frame (on by default; off for benchmarks).
void mods_set_templates(bool on);
// Every stage that runs written to the log with its time and path (TLENDER_MOD_LOG turns it on too; measurements).
void mods_set_stage_log(bool on);
// Subdivision stages evaluated by their stencil tables, tables built and tables that failed their check (tests).
void mods_stencil_stats(uint32_t* hits, uint32_t* builds, uint32_t* fails);

// A modifier type whose stage is computed elsewhere (a simulation: cloth.c's Cloth, Soft Body and Rope): key mixes into
// the stage's key what its result depends on (the frame, the simulation's serial), run makes the stage's output from its
// input (false: nothing changed, the input passes through). One per type; registering again replaces it.
typedef struct ModStageHook {
    uint64_t (*key)(struct Scene* s, int object, const Modifier* md, uint64_t h);
    bool (*run)(struct Scene* s, int object, const Modifier* md, const struct Mesh* in, struct Mesh* out, bool render);
} ModStageHook;
void mods_register_stage(int type, const ModStageHook* hook);
// Evaluates one object's stack now (its cached stages before the first changed one are kept): a simulation that moved
// on calls it so the stages after it (a Subdivision after the Cloth) follow.
void mods_evaluate_object(struct Scene* s, int object, int edit_object);

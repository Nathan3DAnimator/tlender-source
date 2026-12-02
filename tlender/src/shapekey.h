// Shape keys (Blender's Key / KeyBlock of a mesh). The first key is the reference ("Basis"): in Relative mode each other
// key adds value * vertex group weight * (key - its relative key); in Absolute mode the keys are interpolated by the
// evaluation time (Linear, Cardinal, B-Spline, Catmull-Rom between neighbor keys, Blender's key_curve_position_weights).
// Shape Key Lock (Blender's "show_only_shape_key") shows the active key alone: reference + weight * (key - reference).
//
// Storage: each key keeps only the vertices where it differs from the mesh's vertices (Mesh.co), as sorted
// (vertex, offset) pairs, so many sparse keys (correctives, visemes) cost little. In Object Mode Mesh.co is the Basis
// and the Basis keeps no offsets. In Edit Mode Mesh.co holds the active key (what the tools edit, as Blender's BMesh),
// every key is an offset from it and `orig` keeps where each vertex was when Edit Mode began (new vertices: where they
// were made), so leaving Edit Mode writes the active key and moves the keys relative to it along, as Blender does
// (BM_mesh_bm_to_me: the offset is propagated to the dependent keys when no vertex was added).
//
// The topology functions of mesh.c keep the keys: new vertices sit on themselves in every key (mesh_add_vert),
// copies take their source's offsets (mesh_dup_vert), interpolated vertices blend them (mesh_vert_interp), compaction
// renumbers them (mesh_vert_remap).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "math3d.h"

struct Mesh;

#define TL_SHAPEKEY_NAME_LEN 64

// Blender's KeyBlock.interpolation (Absolute mode), same order.
typedef enum ShapeKeyInterp { SK_INTERP_LINEAR = 0, SK_INTERP_CARDINAL, SK_INTERP_BSPLINE, SK_INTERP_CATMULL_ROM, SK_INTERP_COUNT } ShapeKeyInterp;

typedef struct ShapeKey {
    char name[TL_SHAPEKEY_NAME_LEN];
    float value;                 // Blender's curval (keyable: key_blocks["name"].value), within [slider_min, slider_max]
    float slider_min, slider_max; // the value's range (0..1; Blender allows -10..10)
    char vgroup[TL_SHAPEKEY_NAME_LEN]; // vertex group that weights the key ("": none; a missing group: none)
    int relative;                // the key it is relative to (index; 0 = the Basis)
    bool mute;
    bool lock_shape;             // Blender 4.1+'s Lock Shape: the key can't be edited (Edit Mode refuses)
    bool select;                 // UI only
    uint8_t interp;              // ShapeKeyInterp (Absolute mode)
    float pos;                   // Absolute mode position (Blender's kb->pos: the frame shown is pos * 100)
    // offsets from Mesh.co, by vertex (sorted, no duplicates)
    uint32_t n, cap;
    uint32_t* vi;
    vec3* d;
    int* shared;                 // copy on write: how many keys share vi/d (NULL: this one only)
} ShapeKey;

typedef struct ShapeKeys {
    char name[TL_SHAPEKEY_NAME_LEN]; // the Key datablock's name ("Key"), for the .blend
    ShapeKey* keys;
    int count, cap;
    int active;                  // Blender's object.active_shape_key_index (kept on the mesh here)
    bool use_relative;           // Relative (true, Blender's default) or Absolute
    float eval_time;             // Absolute mode: the evaluation time (keyable: "eval_time"); keys at pos * 100
    bool show_only;              // Shape Key Lock (Blender's object.show_only_shape_key)
    bool edit_mode;              // Blender's object.use_shape_key_edit_mode: the values also apply in Edit Mode
    uint32_t revision;           // bumped on every change of the offsets, relative keys, groups or mode
    // Edit Mode state (see the top): the key loaded into Mesh.co (-1: Object Mode) and the vertices' positions when it
    // began (orig_cap entries, follows the vertex capacity; orig_new marks vertices made in Edit Mode)
    int edit_key;
    vec3* orig;
    uint8_t* orig_new;
    uint32_t orig_cap;
} ShapeKeys;

// --- Keys (Blender's Shape Keys panel) ------------------------------------------------------------------------------

// The key list of m (created empty: Relative, "Key") or NULL without memory.
ShapeKeys* shapekeys_ensure(struct Mesh* m);
void shapekeys_free(ShapeKeys* sk);
bool shapekeys_copy(ShapeKeys** dst, const ShapeKeys* src); // deep copy (NULL src: *dst NULL); false without memory
// Adds a key named name ("": "Key N"; the first one is "Basis") at the end. from_mix: its shape is the current mix
// (Blender's New Shape From Mix / "New Combined"), else the Basis. Made active. Returns its index, -1 without memory.
int shapekey_add(struct Mesh* m, const char* name, bool from_mix);
// Removes key k (Blender's shape_key_remove): the keys relative to it become relative to the Basis; removing the Basis
// makes the next key the reference (the mesh takes its shape). The last key removes the list.
void shapekey_remove(struct Mesh* m, int k);
// Removes every key; apply_mix keeps the current mix as the mesh's shape (Apply All), else the Basis (Delete All).
void shapekeys_clear_all(struct Mesh* m, bool apply_mix);
// Duplicate (Blender's shape_key_copy): a copy of key k after the last, made active. Returns its index.
int shapekey_duplicate(struct Mesh* m, int k);
// Move (Blender's shape_key_move): dir -1 up, +1 down, -2 right after the Basis ("Move After Basis"), +2 last. The
// Basis does not move and nothing moves above it. Relative keys follow by identity. Returns the new index.
int shapekey_move(struct Mesh* m, int k, int dir);
// Make Basis: key k becomes the reference (first; the mesh takes its shape; it and the old Basis become relative to it).
void shapekey_make_basis(struct Mesh* m, int k);
// Apply to Basis (Blender 4.4+): the Basis and the keys that depend on it take key k's current effect
// (value * weight * (key - relative)), then k is removed.
void shapekey_apply_to_basis(struct Mesh* m, int k);
// Unique name among the keys ("name", "name.001"...), except key `except`.
void shapekey_unique_name(const ShapeKeys* sk, int except, const char* base, char* out);
// Renames key k (made unique); old_name receives the previous name (for the animation paths), may be NULL.
void shapekey_rename(struct Mesh* m, int k, const char* name, char* old_name);
int shapekey_find(const struct Mesh* m, const char* name);
// Clear Shape Key Weights: every value 0.
void shapekeys_clear_values(struct Mesh* m);
// Retime (Blender's shape_key_retime): Absolute mode positions 0, 0.1, 0.2... in list order.
void shapekeys_retime(struct Mesh* m);
// Flip (Blender's shape_key_mirror, spatial): key k mirrored in X, vertex pairs found by the Basis positions (within
// 2e-5). Returns how many pairs/center vertices were mirrored; *failed: vertices without a mirror.
int shapekey_flip(struct Mesh* m, int k, int* failed);
// Copy from Objects (Blender's shape_key_transfer, Offset): a new key on dst named after src's active key, the Basis
// of dst plus src's active key minus src's Basis. Same vertex counts. Returns the key, -1.
int shapekey_transfer(struct Mesh* dst, const struct Mesh* src);
// Lock All / Unlock All
void shapekeys_lock_all(struct Mesh* m, bool lock);
// Value setter: clamped to the key's range.
void shapekey_set_value(struct Mesh* m, int k, float v);
// The key's range changed: the value comes back inside it (Blender's slider_min/max setters).
void shapekey_set_range(struct Mesh* m, int k, float lo, float hi);
// Key k's shape from its offsets to every vertex of the mesh (d[v]: the key's position minus Mesh.co; zeros are not
// kept). For rebuilding the keys after the mesh's topology changed (modifier.c: applying a modifier key by key).
void shapekey_set_offsets(struct Mesh* m, int k, const vec3* d);
// Marks a direct change of the offsets / relative keys / groups / mode (the evaluation follows it).
void shapekeys_touch(struct Mesh* m);

// --- Positions ------------------------------------------------------------------------------------------------------

// The key's own shape (absolute positions, Blender's KeyBlock.data): Mesh.co + its offsets. out: vert_count.
void shapekey_positions(const struct Mesh* m, int k, vec3* out);
// Sets the key's shape from absolute positions (vertices equal to Mesh.co keep no offset). In Edit Mode this writes the
// key's layer as Blender would (the value it had when Edit Mode began), so leaving keeps it.
bool shapekey_set_positions(struct Mesh* m, int k, const vec3* pos);
// The dense offsets of key k from Mesh.co (zeros where it has none).
void shapekey_offsets(const struct Mesh* m, int k, vec3* out);
// Sparse: (vertex, offset) pairs of key k from the Basis (copies; n returned). For exporters.
uint32_t shapekey_basis_offsets(const struct Mesh* m, int k, uint32_t** vi, vec3** d);

// --- Evaluation -----------------------------------------------------------------------------------------------------

// The keys change the shape (Object Mode, at least one key besides the Basis).
bool shapekeys_active(const struct Mesh* m);
// Hash of everything the evaluated shape depends on (values, mode, offsets, groups, vertices).
uint64_t shapekeys_eval_hash(const struct Mesh* m);
// The evaluated vertices (Blender's BKE_key_evaluate_object): out vert_count entries. Large meshes in threads.
void shapekeys_evaluate(const struct Mesh* m, vec3* out);

// For the GPU (skin.comp): per vertex, the (slot, offset) pairs whose sum weighted by this frame's slot weights gives
// the shape: Relative: each key's offsets and its relative key's, negated, times the vertex group weight, in the key's
// slot; Lock: the active key's minus the Basis's; Absolute: every key's own. slot weights (shapekeys_slot_weights): the
// clamped values, 1 for the locked key, the Absolute interpolation weights.
typedef struct ShapeGpuEntry {
    uint32_t slot;
    float d[3];
} ShapeGpuEntry;
typedef struct ShapeGpuTables {
    uint32_t vert_count, entry_count, slot_count;
    uint32_t* vstart; // vert_count + 1
    ShapeGpuEntry* e;
} ShapeGpuTables;
bool shapekeys_gpu_tables(const struct Mesh* m, ShapeGpuTables* t);
void shapekeys_gpu_tables_free(ShapeGpuTables* t);
// What the tables depend on (offsets, groups, weights, mode, the locked key): rebuilt when it changes.
uint64_t shapekeys_gpu_layout_key(const struct Mesh* m);
// This frame's weight of each slot (count entries).
void shapekeys_slot_weights(const struct Mesh* m, float* w);
// Blender's key_curve_position_weights (Absolute mode).
void shapekey_curve_weights(float t, float data[4], int interp);

// --- Edit Mode (see the top) ----------------------------------------------------------------------------------------

// Entering: Mesh.co takes the active key's shape. False when the mesh has no keys (nothing to do).
bool shapekeys_edit_begin(struct Mesh* m);
// Leaving: the active key takes Mesh.co, the keys depending on it follow (when no vertex was added), Mesh.co goes back
// to the Basis.
void shapekeys_edit_end(struct Mesh* m);
// The active key is locked (Lock Shape) while editing: the tools refuse to move vertices.
bool shapekeys_edit_locked(const struct Mesh* m);
// Blend from Shape (Edit Mode, the selected vertices): add: vertex += blend * (key - its relative key) as the key was
// when Edit Mode began; else toward the key by blend. Returns how many vertices moved.
uint32_t shapekeys_blend_from_shape(struct Mesh* m, int k, float blend, bool add);
// Propagate to Shapes (Edit Mode): the selected vertices of every other key take their place in the edited key.
uint32_t shapekeys_propagate_to_all(struct Mesh* m);
// Blender's dependent keys: the keys whose relative chain reaches key k (k excluded). marked: count entries.
bool shapekeys_dependents(const ShapeKeys* sk, int k, bool* marked);

// --- Topology (mesh.c) ----------------------------------------------------------------------------------------------

void shapekeys_grow(struct Mesh* m, uint32_t old_cap, uint32_t new_cap); // the vertex capacity grew
void shapekeys_vert_added(struct Mesh* m, uint32_t v);                  // a new vertex: no offsets
void shapekeys_vert_copy(struct Mesh* m, uint32_t dst, uint32_t src);    // dst (a new, last vertex) takes src's offsets
// dst (a new, last vertex) takes the blend of the sources' offsets (weights summing to 1).
void shapekeys_vert_interp(struct Mesh* m, uint32_t dst, const uint32_t* src, const float* w, int n);
// The vertices renumbered: remap[v] (old count entries) is v's new index or UINT32_MAX (removed); order kept.
void shapekeys_remap(struct Mesh* m, const uint32_t* remap, uint32_t old_count);
// Memory used by the offsets (bytes; the UI shows it).
size_t shapekeys_memory(const ShapeKeys* sk);

// The animation path of a key's value (Blender's): key_blocks["name"].value; parse returns the name, false otherwise.
void shapekey_value_path(const char* name, char* out, int cap);
bool shapekey_parse_value_path(const char* path, char* name, int cap);
#define SHAPEKEY_EVAL_TIME_PATH "eval_time"

// Copy / paste. extract: dst (an empty mesh being filled with src's vertices renumbered by remap, UINT32_MAX = left
// out, order kept) gets src's keys with the offsets of those vertices (in Edit Mode, the shapes the keys would have).
// append: src's vertices were added to dst from index base (moved by xf): their offsets go to dst's keys of the same
// names (the source's Basis to dst's Basis); keys dst lacks are added.
bool shapekeys_extract(const struct Mesh* src, struct Mesh* dst, const uint32_t* remap);
void shapekeys_append(struct Mesh* dst, const struct Mesh* src, uint32_t base, mat4 xf);

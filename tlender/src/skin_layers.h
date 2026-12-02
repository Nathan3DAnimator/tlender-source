// Skin weights in layers (plan item I19; the idea of layered skinning tools: each layer holds weights of its own, a
// mask and an opacity, and the layers above cover the ones below where they have weight). The mesh's vertex groups
// always hold the result of the layers (what the Armature modifier, the files and the exporters read); a mesh without
// layers works as before. Also here: locked groups, copying a vertex's weights, transferring weights between meshes
// and the Geodesic Voxel Bind (skin_voxel.c).
//
// Editing: every weight tool that exists (the brush, Mirror, Smooth, Normalize...) works on vertex groups. With
// layers, skin_edit_begin puts the active layer's own weights in the groups, the tool runs, and skin_edit_end takes
// them back into the layer and writes the result of all layers to the groups. Without layers both do nothing.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "armature.h"
#include "mesh.h"

typedef struct SkinLayer {
    char name[TL_VGROUP_NAME_LEN];
    bool enabled;
    float opacity; // 0..1
    float* mask;   // per vertex 0..1, NULL: 1 everywhere
    float** w;     // per vertex group: vert_count weights, NULL: the layer has no weight in the group
} SkinLayer;

typedef struct SkinLayers {
    SkinLayer* layers; // 0 is the bottom one
    int count, active;
    uint32_t vert_count; // what the layers' arrays are for
    int group_count;
    char (*gnames)[TL_VGROUP_NAME_LEN]; // the groups the arrays are for, by name (groups added, removed, renamed)
    uint8_t* locked;     // per group: the weight tools leave it alone
    bool editing;        // the groups hold the active layer (between skin_edit_begin and skin_edit_end)
    uint64_t revision;   // unique per change (undo shares snapshots of the same revision)
} SkinLayers;

void skin_free(SkinLayers* sl);
SkinLayers* skin_copy(const SkinLayers* sl); // NULL for NULL or without memory
// The layers' arrays follow the mesh's groups (by name). Returns false when the vertex count changed: the layers were
// replaced by one base layer made of the groups as they are (the topology tools keep the groups, not the layers).
bool skin_sync(Mesh* m);

// Locked groups (Blender's lock icon of a vertex group). They work with or without layers.
bool skin_group_locked(const Mesh* m, int group);
void skin_group_set_locked(Mesh* m, int group, bool locked);
int skin_locked_count(const Mesh* m);
// Around a weight tool: the locked groups come back as they were. renormalize: each vertex whose other weights were
// changed has them scaled to fill what the locked ones leave of 1.
typedef struct SkinLockGuard {
    float** saved; // per group, NULL for the unlocked
    float* other;  // per vertex: the sum of the unlocked weights before
    int groups;
    uint32_t verts;
} SkinLockGuard;
void skin_lock_begin(SkinLockGuard* g, const Mesh* m);
void skin_lock_end(SkinLockGuard* g, Mesh* m, bool renormalize);
// Around any weight tool that works on the vertex groups: the active layer goes into the groups and the locked
// groups are kept (begin); they come back, the layer takes the groups and the result is written (end).
void skin_tool_begin(Mesh* m, SkinLockGuard* g);
void skin_tool_end(Mesh* m, SkinLockGuard* g, bool renormalize);

// Layers
static inline bool skin_layers_on(const Mesh* m) { return m->skl && m->skl->count > 0; }
bool skin_layers_enable(Mesh* m);  // one base layer made of the groups as they are
void skin_layers_flatten(Mesh* m); // the layers go, the groups keep their result
int skin_layer_add(Mesh* m, const char* name); // empty, above the active one, made active; -1
bool skin_layer_remove(Mesh* m, int layer);
int skin_layer_duplicate(Mesh* m, int layer);  // the copy, above it; -1
bool skin_layer_move(Mesh* m, int layer, int dir); // +1 up, -1 down
void skin_layer_set_active(Mesh* m, int layer);
void skin_layer_set_opacity(Mesh* m, int layer, float opacity);
void skin_layer_set_enabled(Mesh* m, int layer, bool enabled);
void skin_layer_rename(Mesh* m, int layer, const char* name);
// The layer's mask: from a vertex group's weights (of the result), from the selected vertices (1 on them, 0 off) or
// none (the layer acts everywhere).
void skin_layer_mask_from_group(Mesh* m, int layer, int group);
void skin_layer_mask_from_selection(Mesh* m, int layer);
void skin_layer_mask_clear(Mesh* m, int layer);
float skin_layer_weight(const Mesh* m, int layer, int group, uint32_t vert); // the layer's own weight
// Writes a weight of a layer directly (tests, file readers); skin_layers_compose afterwards.
bool skin_layer_set_weight(Mesh* m, int layer, int group, uint32_t vert, float w);
// The groups become the result of the layers, top to bottom: a layer takes from what is still free of each vertex the
// part opacity * mask * (its weights' sum, at most 1), split among its groups in proportion.
void skin_layers_compose(Mesh* m);
void skin_edit_begin(Mesh* m);
void skin_edit_end(Mesh* m);

// The weights of vertex `from` go to the selected vertices (Blender's Copy Active to Selected), locked groups aside.
// Returns how many vertices changed.
uint32_t skin_copy_vertex_weights(Mesh* m, uint32_t from);
// Weights of src onto dst by the closest point of src's surface (weights blended inside the triangle), groups matched
// by name and made when missing. src_to_dst: src's object space to dst's. only_selected: dst's selected vertices.
// max_dist > 0: farther vertices keep what they have. Locked groups of dst stay. Returns the vertices written.
uint32_t skin_transfer_weights(const Mesh* src, mat4 src_to_dst, Mesh* dst, bool only_selected, float max_dist);

// Geodesic Voxel Bind (Dionne and de Lasa, 2013: the distances from each bone run inside the solid voxels of the mesh,
// so that a bone does not reach across a gap, as between two legs). resolution: voxels along the longest side (16 to
// 256). falloff 0..1: how fast the weight drops with the distance. max_influences: the largest weights kept per vertex.
// Groups named after the deform bones are made when missing; the weights sum to 1. rel: armature space to the mesh's.
typedef struct SkinVoxelStats {
    int res[3];
    uint32_t solid;      // solid voxels
    int bones;           // deform bones with a distance field
    uint32_t unreached;  // vertices no bone reached (they take the closest bone in a straight line)
    double seconds;
} SkinVoxelStats;
int skin_voxel_bind(const Armature* a, mat4 rel, Mesh* m, int resolution, float falloff, int max_influences, SkinVoxelStats* stats);

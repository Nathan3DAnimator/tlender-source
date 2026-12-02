// Sculpt layers (plan item I30, the idea of ZBrush's 3D Layers): each layer keeps a displacement per vertex, mixed into
// the mesh by its weight. Mesh.co is always the mixed shape (what the sculpt session, the modifiers, the render and the
// files see); the layers only remember how much of each one is in it, so a weight can change later and switching a
// layer off brings back the shape without it.
//
// Recording: while a layer is active and recording, what the brushes did since the last fold belongs to it. The fold
// is lazy: rec_base is Mesh.co at the last fold, and (Mesh.co - rec_base) / weight goes into the active layer's
// displacement when anything about the layers changes (and before saving). Undo restores Mesh.co and the layers
// together (the layers are shared by reference with the undo steps, copied on write like the multires levels), so a
// stroke undone simply leaves the pending part.
//
// The layers belong to one topology: when the vertex count changes under them (dyntopo, a remesh), they are stale and
// ignored (sculpt_layers_get returns NULL), like the other sculpt arrays. Renumbered vertices (the sculpt's reorder,
// deleting vertices) carry them.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "math3d.h"

struct Mesh;

#define SCULPT_LAYER_NAME_LEN 64
#define SCULPT_LAYERS_MAX 64

typedef struct SculptLayer {
    char name[SCULPT_LAYER_NAME_LEN];
    float weight;   // the layer's strength in the mix (1; ZBrush's slider goes past 1 and below 0: -10..10 here)
    bool enabled;   // off: the layer is out of the mix (its weight kept)
    vec3* d;        // per vertex: the displacement at weight 1
} SculptLayer;

typedef struct SculptLayers {
    int refs;          // the mesh and the undo steps that share it
    uint32_t verts;    // the vertex count the arrays belong to
    SculptLayer* items;
    int count;
    int active;        // the selected layer, -1: none
    bool recording;    // the active layer takes the strokes (else they shape the mesh under the layers)
    vec3* rec_base;    // Mesh.co at the last fold (verts entries)
} SculptLayers;

// The mesh's layers when they fit its vertices, else NULL.
const SculptLayers* sculpt_layers_get(const struct Mesh* m);
SculptLayers* sculpt_layers_ref(SculptLayers* l); // one more user (NULL stays NULL)
void sculpt_layers_unref(SculptLayers* l);        // frees on the last one

// Each change folds the pending strokes first and moves Mesh.co by the layer's change in the mix (the caller updates the
// mesh's render data / the sculpt session). Indices out of range or stale layers: false.
int sculpt_layers_add(struct Mesh* m, const char* name);            // made active and recording; its index or -1
bool sculpt_layers_set_weight(struct Mesh* m, int layer, float weight);
bool sculpt_layers_set_enabled(struct Mesh* m, int layer, bool on);
bool sculpt_layers_set_active(struct Mesh* m, int layer, bool recording); // -1: no layer (the strokes shape the base)
bool sculpt_layers_rename(struct Mesh* m, int layer, const char* name);
bool sculpt_layers_remove(struct Mesh* m, int layer); // the layer and its shape go away
bool sculpt_layers_bake(struct Mesh* m, int layer);   // its shape (at its weight) stays in the mesh, the layer goes
bool sculpt_layers_fold(struct Mesh* m);              // the pending strokes into the recording layer (saving calls it)
// The layer's effective factor in the mix (0 when off).
float sculpt_layer_factor(const SculptLayer* l);

// mesh.c / sculpt.c hooks (sculpt.c's sculpt_data_* forward to them): renumbered vertices, one vertex appended.
void sculpt_layers_remap(struct Mesh* m, const uint32_t* remap, uint32_t old_count, uint32_t new_count);
void sculpt_layers_vert_added(struct Mesh* m);

// The .tlend (fileio.c: an optional block at the end of the file, per mesh with layers): "slayers <mesh> <count>
// <active> <recording> <verts>", then per layer "sl <weight> <enabled> <name>" and "sld <n> <i x y z>..." (its n non-zero
// displacements, folded: the pending strokes are written into the recording layer, so the base is Mesh.co).
void sculpt_layers_write(const struct Mesh* m, int file_mesh, void* file);
// The reader's side: an empty set for verts vertices (layers appended by sculpt_layers_append with zero displacements),
// installed on the mesh (rec_base = Mesh.co) by sculpt_layers_install, which takes it (false: it doesn't fit, freed).
SculptLayers* sculpt_layers_new(uint32_t verts);
SculptLayer* sculpt_layers_append(SculptLayers* l, const char* name, float weight, bool enabled);
bool sculpt_layers_install(struct Mesh* m, SculptLayers* l, int active, bool recording);

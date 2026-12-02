// The skin layers in the app (plan item I19; skin_layers.h): the operations behind the "Camadas de pesos" panel of a
// mesh's Data tab, the lock of a vertex group, copy and paste of a vertex's weights, the transfer between meshes and
// the Geodesic Voxel Bind. Each one evaluates the scene and pushes its undo step.
#pragma once
#include <stdbool.h>

#include "app.h"

void app_skin_layers_enable(App* app, bool on); // on: one base layer from the groups; off: flatten
void app_skin_layer_add(App* app);
void app_skin_layer_remove(App* app);    // the active layer
void app_skin_layer_duplicate(App* app); // the active layer
void app_skin_layer_move(App* app, int dir);
void app_skin_layer_set_active(App* app, int layer);
// done false while the slider is dragged (no undo step yet)
void app_skin_layer_opacity(App* app, int layer, float opacity, bool done);
void app_skin_layer_enabled(App* app, int layer, bool enabled);
void app_skin_layer_rename(App* app, int layer, const char* name);
void app_skin_layer_mask(App* app, int layer, int how); // 0 none, 1 the active group's weights, 2 the selected vertices
void app_skin_group_lock(App* app, int group, bool locked);
// Edit Mode: Copy takes the weights of the one selected vertex (by group name); Paste gives them to the selected ones.
void app_skin_copy_vertex(App* app);
void app_skin_paste_vertex(App* app);
bool app_skin_has_copy(void);
// The other selected mesh's weights onto the active mesh, by the closest point of its surface.
void app_skin_transfer(App* app);
// Geodesic Voxel Bind of object `object` (a mesh) to armature a; rel: armature space to the mesh's.
typedef struct SkinVoxelSettings {
    int resolution;      // voxels along the longest side (64)
    float falloff;       // 0..1 (0.2)
    int max_influences;  // 4
} SkinVoxelSettings;
SkinVoxelSettings* app_skin_voxel_settings(void);
bool app_skin_voxel_bind(App* app, int object, const Armature* a, mat4 rel);
void app_skin_voxel_bind_active(App* app); // the painted or active mesh, with the armature that deforms it
void app_skin_free(void);

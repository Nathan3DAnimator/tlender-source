// Materials: a name and a shader node tree, like Blender's (whose materials always use nodes).
// Objects reference materials through slots (Object.mat_slots); faces pick a slot with
// Mesh.face_mat. An object without materials renders like Cycles' default surface: a diffuse
// BSDF with the object's viewport color (0.8 gray by default).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "gpencil_material.h"
#include "nodes.h"


#define TL_MAX_SLOTS 128 // material slots per object (imported models join many materials); also in mesh.h
#define TL_MAT_NAME_LEN 64

#define MAT_MAX_OVERRIDES 32

typedef struct Material {
    char name[TL_MAT_NAME_LEN];
    NodeTree* tree; // owned; every material has one (Principled BSDF -> Material Output by default)
    // Material instances (material_instance.h, Unreal's Material Instances): 1 + the index of the material this one is an
    // instance of (0: an ordinary material). An instance's tree is a copy of its parent's kept in sync, with the values of
    // the parameters it overrides (by name) set apart. Zero-initialized: not an instance.
    int instance_of;
    int override_count;
    char overrides[MAT_MAX_OVERRIDES][NODE_LABEL_LEN];
    uint64_t parent_key, self_key; // the trees' hashes at the last sync (material_instance.c)
    // A Grease Pencil material (gpencil_material.h): the style of strokes and fills; the node tree is not read for them
    bool is_gpencil;
    MaterialGpStyle gp;
} Material;

// Blender's new material: Principled BSDF connected to the Material Output. False without memory.
bool material_init(Material* m, const char* name);
void material_free(Material* m);
bool material_copy(Material* dst, const Material* src); // deep copy (dst must not own a tree), the instance fields too
// Not an instance any more (a copy into another scene, where the parent's index means nothing); the tree stays.
void material_detach_instance(Material* m);
// Color for the Solid viewport: Base Color of the Principled BSDF on the surface, else 0.8 gray.
void material_viewport_color(const Material* m, float out[3]);
// The same color with the Principled BSDF's Metallic and Roughness when not linked (0 and 0.5 otherwise, Blender's
// defaults): what Solid's specular and Material Preview use.
void material_viewport_pbr(const Material* m, float color[3], float* metallic, float* roughness);
// The Material Output's Volume is linked (a volume: Principled Volume, Fire...) / and its Surface is not (a volume only:
// Material Preview ray marches it instead of drawing the faces).
bool material_has_volume(const Material* m);
bool material_volume_only(const Material* m);

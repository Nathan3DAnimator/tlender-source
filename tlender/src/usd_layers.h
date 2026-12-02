// USD as a scene format of its own (plan item P6): a USD stage imported into the scene stays linked to its files, and
// File > Export > USD with "Só as edições" writes what changed as a layer over the stage instead of a flattened copy.
//
// The link (Scene.usd_link) keeps the stage's root file, the axes/units conversion of the import, and per object the
// prim that holds its transform (and its data prim), its local matrix, visibility and material as they came in; per
// material its prim and surface shader with the values that came in. Saving compares the scene with that:
// - a moved object: `over` with xformOpOrder = [xformOp:transform] (the matrix in the stage's units and axes);
// - hidden: visibility = invisible (shown again: inherited); deleted: active = false;
// - another material of the stage on its slot: rel material:binding on the data prim;
// - a material's values edited (UsdPreviewSurface or MaterialX Standard Surface): its shader's inputs;
// - objects the stage did not have: a layer of their own written by the USD exporter (in the stage's axes and units)
//   and added to the sublayers.
// The edit layer is a new file whose subLayers list the stage's root: the source files are never rewritten. Saving
// again into an edit layer (its documentation says it is one) merges into it. Animated transforms, a new parent and
// several material slots are not written (reported).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

#include "io_common.h"

#define USD_LINK_PATH 512
#define USD_EDIT_LAYER_DOC "Tlender: camada de edições"

typedef struct UsdLinkObj {
    char name[TL_NAME_LEN];
    char parent[TL_NAME_LEN];       // the parent object's name when imported ("" root)
    char xf[USD_LINK_PATH];         // the prim of its transform
    char data[USD_LINK_PATH];       // its data prim ("" none / the same prim)
    char material[TL_MAT_NAME_LEN]; // slot 0's material when imported ("" none)
    float local[16];                // object_local_matrix when imported
    bool animated;                  // its xformOps are animated: transform edits not written
    bool hidden;
    bool multi_slot;                // several material slots (GeomSubsets): bindings not written
    bool world;                     // its prim sits under the root while the object has a parent (a new object of a
                                    // layer written by Tlender): the prim's transform is the object's world matrix
} UsdLinkObj;

typedef enum UsdLinkShader { USD_SHADER_PREVIEW = 0, USD_SHADER_MTLX_SS, USD_SHADER_MTLX_OPENPBR, USD_SHADER_OTHER } UsdLinkShader;

#define USD_LINK_MAT_VALUES 12
typedef struct UsdLinkMat {
    char name[TL_MAT_NAME_LEN];
    char prim[USD_LINK_PATH];   // the Material
    char shader[USD_LINK_PATH]; // its surface shader
    int shader_kind;            // UsdLinkShader
    float v[USD_LINK_MAT_VALUES]; // base color (3), metallic, roughness, ior, alpha, emission (3), coat, coat roughness
} UsdLinkMat;

typedef struct UsdLink {
    char root[1024];            // the stage's root layer file
    float root_xf[16];          // the import's conversion of the root prims (file -> Tlender)
    UsdLinkObj* objs;
    int nobj, objcap;
    UsdLinkMat* mats;
    int nmat, matcap;
    int added;                  // layers of new objects written so far (their numbering)
} UsdLink;

void usd_link_free(UsdLink* l);                // and the struct
UsdLink* usd_link_copy(const UsdLink* l);      // deep copy, NULL for NULL or without memory
UsdLinkObj* usd_link_add_obj(UsdLink* l);      // a zeroed entry, NULL without memory
UsdLinkMat* usd_link_add_mat(UsdLink* l);
// The values a link keeps of a material (io_pbr_from_material).
void usd_link_mat_values(const Material* m, float v[USD_LINK_MAT_VALUES]);
// Takes the scene's current state as the link's (after an import has filled the paths and names, after a save).
void usd_link_snapshot(UsdLink* l, const Scene* s);

// .tlend: the optional block "usdlink ..." (fileio.c; read with a line reader over the file's own).
void usd_link_write(FILE* f, const UsdLink* l);
typedef bool (*UsdLinkNextLine)(void* user, char* out, size_t cap);
UsdLink* usd_link_read(const char* first_line, UsdLinkNextLine next, void* user);

// What differs from the stage, counted (the export window shows it).
typedef struct UsdEditCounts {
    int moved, hidden, shown, deleted, rebound, materials, added;
    int skipped_animated, skipped_parent, skipped_slots, skipped_material; // edits a layer can't say (reported)
} UsdEditCounts;
void usd_link_count_edits(const Scene* s, UsdEditCounts* c);

// Writes the scene's edits as a layer at `path` (.usda or .usdc, by the options' variant) over the linked stage; the
// link then points at it. False with err (no link, the path is the stage's own source file, a package, I/O).
bool usd_layers_save(Scene* s, const char* path, const IoExportOptions* opt, IoReport* rep, char* err, size_t err_cap);

// The exporter's entry with hooks (io_usd_export.c): `conv` replaces the conversion of the options (the stage's axes
// and units), on_object gets each written object's prims.
typedef struct UsdExportHooks {
    const mat4* conv;
    const char* root_name;       // the root prim ("root" when NULL)
    void (*on_object)(void* user, int obj, const char* xf_path, const char* data_path);
    void* user;
} UsdExportHooks;
bool usd_export_ex(Scene* s, const char* path, const IoExportOptions* opt, IoReport* rep, char* err, size_t err_cap,
                   const UsdExportHooks* hooks);

// Tlender's asset types (asset_types.c) and "Mark as Asset": the selection, a material, an image, an action or a pose
// captured into a library. Objects and materials are stored as a small .tlend ("scene.tlend" / "material.tlend") with
// the image files they use beside it ("tex/<name>"); dependencies list the image assets made for those images (the
// same bytes are stored once: the pack deduplicates them).
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "asset.h"

struct Scene;

// Type ids (AssetType.id)
#define ASSET_TYPE_OBJECT "object"     // objects (a piece of a scene): also loose .tlend files
#define ASSET_TYPE_MATERIAL "material"
#define ASSET_TYPE_IMAGE "image"       // PNG / JPEG textures
#define ASSET_TYPE_HDRI "hdri"         // Radiance .hdr / OpenEXR environments
#define ASSET_TYPE_ACTION "action"
#define ASSET_TYPE_POSE "pose"
#define ASSET_TYPE_MODEL "model"       // files of the importers (.blend, FBX, glTF, USD, Alembic, OBJ, PLY, STL)

// Captures into library lib (returns the new entry, -1 with a message). name NULL: from the data.
// The objects of the mask (NULL: the selected ones) with what they use; their combined bottom center is the origin.
int asset_capture_objects(AssetDB* db, int lib, const struct Scene* s, const bool* mask, const char* name,
                          const char* catalog, char* err, size_t err_cap);
int asset_capture_material(AssetDB* db, int lib, const struct Scene* s, int material, const char* catalog, char* err,
                           size_t err_cap);
int asset_capture_image(AssetDB* db, int lib, const char* path, const char* catalog, char* err, size_t err_cap);
int asset_capture_action(AssetDB* db, int lib, const struct Scene* s, int action, bool as_pose, const char* catalog,
                         char* err, size_t err_cap);
// The pose of an armature object's bones (the selected ones when any) as a pose asset (an action keyed on frame 1).
int asset_capture_pose(AssetDB* db, int lib, const struct Scene* s, int object, const char* name, const char* catalog,
                       char* err, size_t err_cap);

// Decodes a Radiance .hdr (RGBE, flat or RLE) into float RGB (malloc'd, top row first). NULL when it isn't one.
float* asset_hdr_decode(const uint8_t* data, size_t n, int* w, int* h);

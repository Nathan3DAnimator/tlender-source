// The texturing's assets in the asset database (asset.h): the types of the Texturing shelf (texture materials, smart
// materials, smart masks, brushes, alphas, generators, procedurals, filters; textures are the database's images),
// the built-in texturing library (texlib.c's tables, in a pack made in memory), applying an asset to a texture set or
// a brush, the thumbnails (material spheres with the composite baked to images; alphas and procedurals from their
// images) and saving to a library ("Create smart material", "Save brush"...). No UI; also in the tests.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "asset.h"
#include "texlib.h"

struct Scene;
struct TexBrush;

// Type ids (AssetType.id); the files they store: "builtin.txt" ("builtin:<texlib id>" / "texgen:<id>") for the built-in
// ones, texlib's text formats (.tlmat, .tlsmat, .tlsmask, .tlbrush: also loose files of a library folder) and alpha PNGs.
#define TEXASSET_MATERIAL "tex-material"
#define TEXASSET_SMART_MATERIAL "smart-material"
#define TEXASSET_SMART_MASK "smart-mask"
#define TEXASSET_BRUSH "tex-brush"
#define TEXASSET_ALPHA "alpha"
#define TEXASSET_GENERATOR "tex-generator"
#define TEXASSET_PROCEDURAL "tex-procedural"
#define TEXASSET_FILTER "tex-filter"

// Registers the types and the "generators" category (after asset_types_register_builtin; once).
void texasset_register(void);
// The bits (asset type indices) of the Texturing shelf's types, with the database's images.
uint64_t texasset_type_mask(void);
// The texlib type (TexAssetType) of an asset type index, -1 for others.
int texasset_lib_type(int asset_type);
// Adds the built-in texturing library (read-only, made in memory; ids from texlib's ids, the same every run).
int texasset_add_builtin_library(AssetDB* db);

// The texlib asset an entry stands for (its files extracted first: entry dir / main file). False for other types.
bool texasset_resolve(AssetDB* db, int entry, TexAsset* out, char* err, size_t err_cap);

// Where a brush-like asset goes (ASSET_TARGET_CUSTOM's custom, or the hook below for drops on the viewport)
typedef struct TexAssetTarget {
    struct TexBrush* brush;   // brushes and alphas: this brush
} TexAssetTarget;
// The app's active brush for alphas and brushes dropped outside the shelf (NULL: none).
void texasset_set_brush_hook(struct TexBrush* (*fn)(void));

// Saving to a library (asset_add): the active layer as a smart material / its mask as a smart mask, a fill layer's fill
// as a material, a brush, an image file as an alpha. Returns the new entry, -1 with err.
int texasset_save_smart_material(AssetDB* db, int lib, const TexSet* t, int layer, const char* name, const char* catalog,
                                 char* err, size_t err_cap);
int texasset_save_smart_mask(AssetDB* db, int lib, const TexLayer* l, const char* name, const char* catalog, char* err,
                             size_t err_cap);
int texasset_save_material(AssetDB* db, int lib, const TexFill* fill, const char* name, const char* catalog, char* err,
                           size_t err_cap);
int texasset_save_brush(AssetDB* db, int lib, const struct TexBrush* b, const char* name, const char* catalog, char* err,
                        size_t err_cap);
int texasset_import_alpha(AssetDB* db, int lib, const char* png_path, const char* catalog, char* err, size_t err_cap);
// The alpha image of a brush's alpha key ("builtin:<id>" or "asset:<32 hex>": an alpha asset of db), NULL.
const TexImage* texasset_alpha_image(AssetDB* db, const char* key);
// The name to show for a brush's alpha key (texlib's msgid, or the asset's name), NULL when unknown.
const char* texasset_alpha_name(AssetDB* db, const char* key);
// Imports a PBR material from loose texture files (texpbr.h: channels by the file names; packed maps by theirs): a
// texture material whose images are packed with it. name "" takes the files' shared name. Returns the entry, -1 with err.
int texasset_import_pbr(AssetDB* db, int lib, const char* const* files, int count, const char* name, const char* catalog,
                        char* err, size_t err_cap);

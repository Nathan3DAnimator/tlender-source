// Cryptomatte (plan item M5b): ID mattes of the render by object, material and asset, in the open Cryptomatte format
// (Friedman & Jones 2015; the specification 1.2.0): each name becomes a 32-bit hash (MurmurHash3_32) stored as a
// float, and each pixel keeps its `levels` best (id, coverage) pairs. A matte of some names is the sum of the
// coverages whose id is one of theirs: antialiased edges without a pass per object.
//   - the passes are computed on the CPU by camera rays over the rendered meshes (like render_layers.h: no kernel
//     change, the render's own camera), one ray per pixel and aa x aa where the id under it changes;
//   - object: the object's name; material: the material of the face hit; asset: the name of the object's topmost
//     parent (Blender's Asset: a character's parts under one name);
//   - the EXR carries them as "<ViewLayer>.CryptoObject00.r/g/b/a"... (two pairs per layer of four channels, 32-bit
//     floats) with the metadata the readers look for (imageout_exr.c), and the compositor's Cryptomatte nodes read
//     them from the render (compositor.h).
// No depth of field, motion blur or transparency in the mattes (the first hit of a pinhole ray); curves, hair,
// particles, volumes and collection instances have no id yet (S36 extends it).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "render.h"

typedef enum CryptoKind { CRYPTO_OBJECT = 0, CRYPTO_MATERIAL, CRYPTO_ASSET, CRYPTO_KIND_COUNT } CryptoKind;
#define CRYPTO_MAX_LEVELS 16
#define CRYPTO_NAME_LEN 64

typedef struct CryptoPass {
    int kind;
    int w, h, levels; // levels: (id, coverage) pairs per pixel, best coverage first
    float* ranks;     // w * h * levels * 2, top row first
    // the manifest: the names that have an id in this pass
    char (*names)[CRYPTO_NAME_LEN];
    uint32_t* hashes;
    int name_count;
} CryptoPass;

struct Scene;

uint32_t crypto_hash(const char* name);    // MurmurHash3_32 of the UTF-8 name, seed 0
float crypto_hash_float(uint32_t hash);    // the id as stored: the hash's bits as a float, never denormal, inf or NaN
float crypto_name_id(const char* name);
const char* crypto_kind_name(int kind);    // "CryptoObject", "CryptoMaterial", "CryptoAsset"
const char* crypto_kind_label(int kind);   // msgid
// The 7 hex digits that key a layer's metadata ("cryptomatte/<id>/name"): from the hash of the layer's full name.
void crypto_layer_key(const char* layer_name, char out[8]);

// One pass of the scene through the camera. aa: samples per side at the pixels where the id changes (4: 16 rays).
bool crypto_render(const struct Scene* s, const RenderCamera* cam, int kind, int levels, int aa, volatile int* cancel, CryptoPass* out);
void crypto_pass_free(CryptoPass* p);

// A list of mattes as the nodes keep it (Blender's matte_id): names separated by commas; "<1.5e-12>" is an id itself.
// Returns how many ids were written (at most cap).
int crypto_parse_ids(const char* list, float* ids, int cap);
// Adds or removes a name (or "<id>") in such a list; false when nothing changed (already there / not there / full).
bool crypto_list_add(char* list, size_t cap, const char* name);
bool crypto_list_remove(char* list, size_t cap, const char* name);
// The matte of some ids: per pixel, the sum of the coverages whose id is one of them (w * h, top row first).
void crypto_matte(const CryptoPass* p, const float* ids, int n, float* matte);
// The id with the most coverage at a pixel (0: nothing there) and the name it came from (NULL: not in the manifest).
float crypto_pick(const CryptoPass* p, int x, int y);
const char* crypto_name_of(const CryptoPass* p, float id);
// The manifest as the metadata carries it: {"name":"hex hash",...} (malloc'd).
char* crypto_manifest_json(const CryptoPass* p);

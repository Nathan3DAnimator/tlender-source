// Inside the USD importer/exporter (io_usd.h): an in-memory model of USD layers (prims, properties, typed values and
// time samples), the readers and writers of the three file kinds (usda text, usdc "crate" binary, usdz package) and
// the composition of a stage (sublayers, references, payloads, inherits, variant selections) into one flat tree that
// the converters walk.
//
// Everything a stage reads lives in its arena and goes away with usd_stage_free. Value arrays are typed (USD's crate
// type enum) and stored the way C reads them: halves widened to float, quaternions as (w, x, y, z), matrices row-major
// (USD's GfMatrix layout, which is Tlender's column-major mat4 for the same transform).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "io_usd.h"

// --- Arena ---------------------------------------------------------------------------------------------------------
typedef struct UsdArena {
    struct UsdBlock* blocks; // chunks, newest first
    char* cur;
    size_t left;
    void** big;              // separately allocated large buffers
    int big_count, big_cap;
} UsdArena;

void* ua_alloc(UsdArena* a, size_t n);                 // zeroed, 16-byte aligned; NULL without memory
void* ua_alloc_raw(UsdArena* a, size_t n);             // not zeroed (large arrays)
char* ua_strdup(UsdArena* a, const char* s);
char* ua_strndup(UsdArena* a, const char* s, size_t n);
void ua_free(UsdArena* a);

// --- Values --------------------------------------------------------------------------------------------------------
// Element types: the crate file's TypeEnum (1..57), plus UT_PATH for arrays of paths (PathVector, list ops of paths).
enum {
    UT_NONE = 0, UT_BOOL = 1, UT_UCHAR, UT_INT, UT_UINT, UT_INT64, UT_UINT64, UT_HALF, UT_FLOAT, UT_DOUBLE,
    UT_STRING = 10, UT_TOKEN, UT_ASSET, UT_MATRIX2D, UT_MATRIX3D, UT_MATRIX4D, UT_QUATD, UT_QUATF, UT_QUATH,
    UT_VEC2D = 19, UT_VEC2F, UT_VEC2H, UT_VEC2I, UT_VEC3D, UT_VEC3F, UT_VEC3H, UT_VEC3I, UT_VEC4D, UT_VEC4F,
    UT_VEC4H, UT_VEC4I = 30,
    UT_DICT = 31, UT_TOKEN_LISTOP, UT_STRING_LISTOP, UT_PATH_LISTOP, UT_REFERENCE_LISTOP, UT_INT_LISTOP,
    UT_INT64_LISTOP, UT_UINT_LISTOP, UT_UINT64_LISTOP, UT_PATH_VECTOR = 40, UT_TOKEN_VECTOR, UT_SPECIFIER,
    UT_PERMISSION, UT_VARIABILITY, UT_VARIANT_SELECTION = 45, UT_TIME_SAMPLES, UT_PAYLOAD, UT_DOUBLE_VECTOR,
    UT_LAYER_OFFSET_VECTOR, UT_STRING_VECTOR = 50, UT_VALUE_BLOCK, UT_VALUE, UT_UNREGISTERED,
    UT_UNREGISTERED_LISTOP, UT_PAYLOAD_LISTOP = 55, UT_TIMECODE = 56, UT_PATH_EXPRESSION = 57,
    UT_PATH = 100,
};

typedef struct UsdRef {
    const char* asset;   // "" for an internal reference
    const char* prim;    // "" = the layer's defaultPrim
    double offset, scale;
    const struct UsdLayer* layer; // where it was authored (relative assets, internal references)
} UsdRef;

typedef struct UsdDict {
    int n;
    const char** keys;
    struct UsdValue* vals;
} UsdDict;

// A value: one element (array false, n = 1) or an array of n elements of `type`. Storage of an element:
// bool/uchar 1 byte; int/uint int32; int64/uint64 int64; half/float float; double/timecode double; vectors and
// quaternions their components (quaternions w x y z); matrices N x N doubles row-major; strings, tokens, assets and
// paths const char*; references/payloads UsdRef; dictionaries one UsdDict (p points to it, n = 1); specifier,
// variability and permission one int32. UT_VALUE_BLOCK: None (no value, n = 0). List ops keep their items (prepended,
// explicit, appended, added; not the deleted ones) as an array of the item type.
typedef struct UsdValue {
    uint16_t type;
    bool array;
    uint32_t n;
    void* p;
} UsdValue;

int usd_type_comps(int type);    // components of an element (3 for vec3f, 4 for quats, 16 for matrix4d...)
int usd_type_storage(int type);  // bytes of one component in memory (1, 4, 8, or sizeof(char*))
bool usd_type_is_float(int type); // half/float components (stored as float)
bool usd_type_is_double(int type);
bool usd_type_is_int(int type);
bool usd_type_is_string(int type);
const char* usd_type_name(int type); // "float3", "token"... (crate types only)
// Parses a USD type name ("point3f[]", "token", "matrix4d"): the element type (role types map to their storage) and
// whether it is an array. False for unknown names.
bool usd_type_from_name(const char* name, int* type, bool* array);

// Numeric reads (any numeric storage converted). out gets min(count, components * elements) values; returns how many.
int usd_value_floats(const UsdValue* v, float* out, int count);
int usd_value_doubles(const UsdValue* v, double* out, int count);
int usd_value_ints(const UsdValue* v, int* out, int count);
double usd_value_double(const UsdValue* v, double def);
const char* usd_value_str(const UsdValue* v, int i); // string/token/asset/path element i, NULL
bool usd_value_is_num(const UsdValue* v);
int usd_value_elems(const UsdValue* v);              // n (0 when none / blocked)

// --- Prims and properties ------------------------------------------------------------------------------------------
typedef struct UsdLayer UsdLayer;

typedef struct UsdProp {
    const char* name;
    const char* type_name;      // attribute type ("float3[]"); NULL for relationships
    bool rel, custom, uniform;
    UsdValue def;               // the default (type 0: none; UT_VALUE_BLOCK: blocked)
    int nsamples, scap;
    double* times;
    UsdValue* samples;
    const char** targets;       // relationship targets / attribute connections (absolute paths)
    int ntargets;
    bool has_targets;           // authored (an empty list blocks weaker ones)
    const char* interpolation;  // primvar metadata, NULL
    const char* color_space;    // colorSpace metadata (MaterialX image files: "srgb_texture"...), NULL
    int element_size;           // 0: not authored
    UsdLayer* layer;            // where the default came from (asset paths resolve against it)
} UsdProp;

typedef struct UsdPrim UsdPrim;
typedef struct UsdVariantSet {
    const char* name;
    UsdPrim** variants;         // each a container prim named after the variant
    int n, cap;
} UsdVariantSet;

typedef struct UsdMeta {        // other metadata (kept for writing and for customData lookups)
    const char* key;
    UsdValue v;
} UsdMeta;

enum { USD_SPEC_DEF = 0, USD_SPEC_OVER = 1, USD_SPEC_CLASS = 2 };

struct UsdPrim {
    const char* name;
    const char* type_name;      // "" when typeless
    uint8_t spec;               // USD_SPEC_*
    bool defined;               // some opinion is a def (after composition)
    bool active, has_active, instanceable, has_instanceable;
    const char* kind;
    UsdPrim* parent;
    UsdPrim** kids;
    int nkids, kcap;
    UsdProp** props;
    int nprops, pcap;
    const char** api;           // applied API schemas
    int napi;
    UsdRef* refs;               // references, then payloads (is_payload)
    bool* ref_payload;
    int nrefs;
    const char** inherits;      // inherits and specializes (paths)
    int ninherits;
    UsdVariantSet* vsets;
    int nvsets;
    const char** vsel_set;      // variant selections
    const char** vsel_val;
    int nvsel;
    UsdMeta* meta;
    int nmeta;
    UsdLayer* layer;            // the layer of its strongest opinion
    const UsdPrim* proto;       // the prim its first reference brought in (instances of one prototype share it), NULL
    // Composition state
    bool composed, is_variant;
    int vsets_applied;
    // Converter state
    const char* path;           // absolute path (usd_assign_paths)
    int obj;                    // Tlender object, -1
    int user;
};

// --- Layers and stage ----------------------------------------------------------------------------------------------
typedef struct UsdZipEntry {
    const char* name;           // path inside the package
    size_t offset, size;        // stored data
} UsdZipEntry;

typedef struct UsdZip {
    const uint8_t* data;        // the whole package (owned by the stage)
    size_t size;
    UsdZipEntry* entries;
    int count;
    char path[1024];            // the package file
} UsdZip;

struct UsdLayer {
    char path[1024];            // absolute file path (or "package.usdz[inner.usdc]")
    char dir[1024];             // where relative asset paths start (inside a package: the folder in it)
    const UsdZip* zip;          // the package this layer is in, NULL
    UsdPrim* root;              // pseudo-root: its kids are the root prims
    const char* up_axis;        // NULL: not authored
    double mpu, start, end, tcps, fps;
    bool has_mpu, has_start, has_end, has_tcps, has_fps;
    const char* default_prim;
    const char* doc;
    const char** sublayers;
    int nsub;
    bool crate;                 // read from a usdc file
};

typedef struct UsdStage {
    UsdArena arena;
    UsdLayer** layers;          // every layer read (cache by path)
    int nlayers, lcap;
    UsdLayer* root_layer;
    UsdPrim* root;              // the composed tree
    UsdZip** zips;
    int nzips, zcap;
    char tex_dir[1024];         // where packaged textures go (usd_resolve_asset)
    // Counts of what composition met
    int refs_followed, refs_missing, payloads, variants, inherits, instances, sublayers;
    int depth;
    char err[256];
} UsdStage;

void usd_stage_init(UsdStage* st);
void usd_stage_free(UsdStage* st);
// Reads a file (usda/usdc/usdz, by its first bytes) into a new layer; `from` is the layer it is referenced from (its
// package and folder first). NULL with the reason in st->err.
UsdLayer* usd_load_layer(UsdStage* st, const char* path, const UsdLayer* from);
// One file as it is: its own specs, its subLayers list kept (not composed). NULL for a package or with st->err.
UsdLayer* usd_load_layer_alone(UsdStage* st, const char* path);
// The whole stage of a root file: sublayers merged, references/payloads/inherits followed, variants applied. False
// with st->err.
bool usd_open_stage(UsdStage* st, const char* path);
// Every prim's absolute path (prim->path) from st->root down; returns the number of prims.
int usd_assign_paths(UsdStage* st);
UsdPrim* usd_find_prim(UsdStage* st, UsdPrim* root, const char* path); // absolute path from the pseudo-root
// The file an asset path of a layer names: a file next to the layer, or an entry of its package written to
// st->tex_dir. False when it does not exist.
bool usd_resolve_asset(UsdStage* st, const UsdLayer* layer, const char* asset, char* out, size_t cap);
// The prim's local-to-world matrix at time t as USD computes it (xformOps up the hierarchy, resetXformStack), column-major
// (io_usd_import.c).
void usd_prim_world(const UsdPrim* p, double t, double out[16]);

// Tree building (readers, the exporter)
UsdLayer* usd_new_layer(UsdStage* st, const char* path);
UsdPrim* usd_new_prim(UsdArena* a, UsdPrim* parent, const char* name, const char* type_name, int spec);
UsdPrim* usd_child(const UsdPrim* p, const char* name);
UsdProp* usd_prop(const UsdPrim* p, const char* name);
UsdProp* usd_add_prop(UsdArena* a, UsdPrim* p, const char* name); // the existing one or a new one
bool usd_add_api(UsdArena* a, UsdPrim* p, const char* api);
bool usd_has_api(const UsdPrim* p, const char* api);
void usd_add_target(UsdArena* a, UsdProp* pr, const char* path);
void usd_add_sample(UsdArena* a, UsdProp* pr, double t, UsdValue v);
UsdVariantSet* usd_vset(UsdArena* a, UsdPrim* p, const char* name, bool create);
UsdPrim* usd_variant(UsdArena* a, UsdVariantSet* vs, const char* name, bool create);
void usd_set_vsel(UsdArena* a, UsdPrim* p, const char* set, const char* sel);
void usd_add_meta(UsdArena* a, UsdPrim* p, const char* key, UsdValue v);
const UsdMeta* usd_meta(const UsdPrim* p, const char* key);

// Value builders (data copied into the arena)
UsdValue usd_v_float(UsdArena* a, int type, const float* comps);   // float/vecNf/quatf (w x y z)/half types
UsdValue usd_v_double(UsdArena* a, int type, const double* comps); // double/vecNd/matrix/quatd
UsdValue usd_v_int(UsdArena* a, int type, const int* comps);
UsdValue usd_v_bool(UsdArena* a, bool b);
UsdValue usd_v_str(UsdArena* a, int type, const char* s);          // string/token/asset
UsdValue usd_v_array(UsdArena* a, int type, const void* data, uint32_t n); // copy of n elements' storage
UsdValue usd_v_array_ref(int type, void* data, uint32_t n);         // no copy (the data outlives the value)
UsdValue usd_v_strs(UsdArena* a, int type, const char* const* s, uint32_t n);

// --- Files ---------------------------------------------------------------------------------------------------------
bool usda_parse(UsdStage* st, UsdLayer* layer, const char* text, size_t len);
bool usdc_parse(UsdStage* st, UsdLayer* layer, const uint8_t* data, size_t len);
bool usd_zip_open(UsdZip* z, UsdArena* a, const uint8_t* data, size_t size); // the central directory
const UsdZipEntry* usd_zip_find(const UsdZip* z, const char* name);

// Writers: the layer's tree with its metadata. usda to a FILE; usdc into a growing buffer (malloc'd, *out).
bool usda_write(const UsdLayer* layer, FILE* f);
bool usdc_write(const UsdLayer* layer, uint8_t** out, size_t* out_len);
typedef struct UsdZipFile { const char* name; const uint8_t* data; size_t size; } UsdZipFile;
bool usd_zip_write(FILE* f, const UsdZipFile* files, int count); // stored entries, data aligned to 64 bytes

// --- Compression (crate) -------------------------------------------------------------------------------------------
// LZ4 block format, framed like USD's TfFastCompression (a chunk count byte, then the block).
size_t usd_lz4_bound(size_t n);
size_t usd_lz4_compress(const uint8_t* src, size_t n, uint8_t* dst); // TfFastCompression framing; returns size
bool usd_lz4_decompress(const uint8_t* src, size_t n, uint8_t* dst, size_t cap, size_t* out_len);
// USD's integer coding (Usd_IntegerCompression): deltas, the most common one, 2-bit codes, then 1/2/4 (8) byte values.
size_t usd_int_encoded_bound(size_t n, bool wide);
size_t usd_int_encode(const void* ints, size_t n, bool wide, uint8_t* out); // wide: int64
bool usd_int_decode(const uint8_t* in, size_t len, size_t n, bool wide, void* out);

// Half floats
float usd_half_to_float(uint16_t h);
uint16_t usd_float_to_half(float f);

// --- Fast number parsing (usda) ------------------------------------------------------------------------------------
double usd_parse_double(const char* s, const char* end, const char** after);

// --- MaterialX in UsdShade (io_usd_mtlx.c, plan item P6) -------------------------------------------------------------
struct MtlxGraph;
// The network as Shader prims under the Material (info:id = the MaterialX nodedef) and outputs:mtlx:surface; asset
// maps an image file to the asset path written (NULL: as is).
bool usd_mtlx_write(UsdArena* a, UsdPrim* mat, const struct MtlxGraph* g, const char* (*asset)(void* user, const char* path),
                    void* user);
UsdPrim* usd_mtlx_surface(UsdStage* st, UsdPrim* mat); // the shader outputs:mtlx:surface reaches, NULL
// The network under a Material (image files resolved to absolute paths); false without a MaterialX surface.
bool usd_mtlx_read(UsdStage* st, UsdPrim* mat, struct MtlxGraph* g);

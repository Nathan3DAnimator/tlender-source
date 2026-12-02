// Alembic internals shared by io_abc*.c: the Ogawa container (io_abc_ogawa.c: a memory-mapped reader and a streaming
// writer) and Alembic's object / property / sample / time sampling layer on top of it (AbcCoreOgawa), without the
// Alembic library.
//
// Ogawa: a 16-byte header ("Ogawa", 0xff when the file was closed, version 0 1, the root group's position), then data
// blocks (uint64 size + bytes) and groups (uint64 count + one uint64 entry per child; the top bit marks data, 0 is an
// empty group, the top bit alone empty data). Little-endian, no alignment.
//
// AbcCoreOgawa: the root group has [0] the Ogawa file version (int32 0), [1] the library version (int32, e.g. 10803),
// [2] the top object, then the archive metadata, the time samplings and the indexed metadata. An object is a group
// with [0] its properties (a compound), [1..n] its children and a last data with the children's headers (+ 32 bytes of
// hashes). A compound is a group with its properties' groups and a last data with their headers. A scalar property's
// group has one data per stored sample, an array property's a data + dimensions pair per stored sample; every sample's
// data starts with a 16-byte key (a hash of it), which readers skip.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

// --- Ogawa reader ---------------------------------------------------------------------------------
#define OG_DATA_BIT 0x8000000000000000ull
#define OG_EMPTY_DATA OG_DATA_BIT

typedef struct OgFile {
    const uint8_t* data;
    uint64_t size;
    void* file;    // the OS handles of the mapping (NULL when the file was read into `owned`)
    void* mapping;
    uint8_t* owned;
} OgFile;

// Opens and maps the file (read only, kept until og_close). False with a translated message in err (not an Ogawa file,
// an HDF5 Alembic, can't open).
bool og_open(OgFile* f, const char* path, char* err, size_t err_cap);
// Over bytes in memory (not copied; og_close does not free them).
bool og_open_memory(OgFile* f, const void* data, uint64_t size, char* err, size_t err_cap);
void og_close(OgFile* f);
uint64_t og_root(const OgFile* f);
// Children of a group entry (0 for an empty group or a bad position).
uint64_t og_group_count(const OgFile* f, uint64_t group);
uint64_t og_group_child(const OgFile* f, uint64_t group, uint64_t i); // 0 if out of range
static inline bool og_is_data(uint64_t entry) { return (entry & OG_DATA_BIT) != 0; }
// Bytes of a data entry (NULL with *size 0 for empty or bad data).
const uint8_t* og_data(const OgFile* f, uint64_t entry, uint64_t* size);

// --- Ogawa writer ---------------------------------------------------------------------------------
typedef struct OgWriter {
    FILE* f;
    uint64_t pos;
    bool failed;
    char* buf;     // write buffer
    size_t used, cap;
} OgWriter;
bool ogw_open(OgWriter* w, const char* path);
// A data block from parts concatenated (n parts). Returns its entry (OG_EMPTY_DATA when the size is 0).
uint64_t ogw_data(OgWriter* w, int n, const void* const* parts, const uint64_t* sizes);
uint64_t ogw_group(OgWriter* w, const uint64_t* children, uint64_t n); // 0 when n == 0
// Writes the header with the root group and closes; false if anything failed.
bool ogw_close(OgWriter* w, uint64_t root);
void ogw_abort(OgWriter* w);

// --- Alembic: reading -------------------------------------------------------------------------------
typedef enum AbcPod {
    ABC_BOOL = 0, ABC_U8, ABC_I8, ABC_U16, ABC_I16, ABC_U32, ABC_I32, ABC_U64, ABC_I64, ABC_F16, ABC_F32, ABC_F64,
    ABC_STRING, ABC_WSTRING, ABC_POD_COUNT
} AbcPod;
int abc_pod_size(int pod); // bytes of one value (strings: 1)

typedef enum AbcPropType { ABC_COMPOUND = 0, ABC_SCALAR = 1, ABC_ARRAY = 2 } AbcPropType;

typedef struct AbcTimeSampling {
    double tpc;          // time per cycle (acyclic: DBL_MAX / 32)
    double* times;       // stored times
    uint32_t ntimes;
    uint32_t max_samples; // most samples any property with it has
    bool acyclic;
} AbcTimeSampling;

typedef struct AbcProp {
    const char* name;
    const char* meta;     // serialized metadata ("key=value;...")
    uint8_t ptype;        // AbcPropType
    uint8_t pod, extent;
    bool scalar_like, homogenous;
    uint32_t nsamples, first, last, ts;
    uint64_t group;       // the property's group entry
    struct AbcProp* props; // compound: its properties
    int nprops;
} AbcProp;

typedef struct AbcObject {
    const char* name;
    const char* full;     // "/A/B"
    const char* meta;
    AbcProp top;          // the object's properties (a compound)
    struct AbcObject* children;
    int nchildren;
    struct AbcObject* parent;
} AbcObject;

typedef struct AbcArena AbcArena;

typedef struct AbcArchive {
    OgFile f;
    int32_t ogawa_version, library_version;
    AbcTimeSampling* ts;
    int nts;
    const char* meta;     // the archive's metadata
    AbcObject root;       // "ABC", full name "/"
    AbcArena* arena;
    int object_count;
} AbcArchive;

// Opens the file and reads every object and property header (not the samples). False with a translated message.
bool abc_open(AbcArchive* a, const char* path, char* err, size_t err_cap);
bool abc_open_memory(AbcArchive* a, const void* data, uint64_t size, char* err, size_t err_cap);
void abc_close(AbcArchive* a);

// A metadata value ("" when missing); true if the key is there.
bool abc_meta_get(const char* meta, const char* key, char* out, size_t cap);
bool abc_meta_is(const char* meta, const char* key, const char* value);
// The object's schema ("AbcGeom_PolyMesh_v1"...; "" for plain objects).
const char* abc_object_schema(const AbcObject* o, char* buf, size_t cap);
const AbcProp* abc_prop_find(const AbcProp* compound, const char* name);
const AbcObject* abc_object_find(const AbcArchive* a, const char* full);

// Sample times: the time of sample i of a property with time sampling ts.
double abc_ts_time(const AbcTimeSampling* ts, uint32_t i);
// The samples around time t (Alembic's getFloorIndex / getCeilIndex) and the blend between them (0: i0 alone).
void abc_ts_interp(const AbcTimeSampling* ts, uint32_t nsamples, double t, uint32_t* i0, uint32_t* i1, double* bias);
const AbcTimeSampling* abc_prop_ts(const AbcArchive* a, const AbcProp* p);

// The data of sample i (clamped to the samples there are), without the key. Arrays: *count = elements (extent
// values each, from the dimensions or the size); scalars: *count = 1. *stored = the stored sample index (samples that
// repeat share it). NULL when empty or bad (*count 0).
const uint8_t* abc_sample(const AbcArchive* a, const AbcProp* p, uint32_t i, uint64_t* count, uint32_t* stored);
// The same converted: values as float / double / int32 (pod of any numeric type; out has count * extent values, malloc'd
// by the caller via the returned count — these allocate: free the result). NULL without data or memory.
float* abc_sample_f32(const AbcArchive* a, const AbcProp* p, uint32_t i, uint64_t* count);
double* abc_sample_f64(const AbcArchive* a, const AbcProp* p, uint32_t i, uint64_t* count);
int32_t* abc_sample_i32(const AbcArchive* a, const AbcProp* p, uint32_t i, uint64_t* count);
// Values of a numeric pod at index k as double.
double abc_pod_value(int pod, const uint8_t* data, uint64_t k);
// Is the property's value the same in every sample (one stored sample)?
static inline bool abc_prop_constant(const AbcProp* p) { return p->nsamples <= 1 || (p->first == 0 && p->last == 0); }

// --- Alembic: writing ------------------------------------------------------------------------------
typedef struct AwProp AwProp;
typedef struct AwObject AwObject;
typedef struct AwArchive AwArchive;

// A new archive at path; meta = the archive's metadata. NULL if the file can't be created.
AwArchive* aw_create(const char* path, const char* meta);
// Adds a time sampling (uniform when n == 1, cyclic otherwise; tpc = time per cycle); returns its index (0 is the
// identity sampling every archive has).
uint32_t aw_add_time_sampling(AwArchive* a, double tpc, const double* times, uint32_t n);
AwObject* aw_top(AwArchive* a);
AwObject* aw_object(AwArchive* a, AwObject* parent, const char* name, const char* meta);
AwProp* aw_object_props(AwObject* o); // the object's top compound
AwProp* aw_compound(AwArchive* a, AwProp* parent, const char* name, const char* meta);
AwProp* aw_scalar(AwArchive* a, AwProp* parent, const char* name, const char* meta, int pod, int extent, uint32_t ts);
AwProp* aw_array(AwArchive* a, AwProp* parent, const char* name, const char* meta, int pod, int extent, uint32_t ts);
// Appends a sample: scalars take extent values, arrays count elements of extent values (strings: NUL-separated text
// of `bytes` bytes, count strings). A sample equal to the previous one is stored once.
void aw_sample(AwArchive* a, AwProp* p, const void* data, uint64_t count);
void aw_sample_str(AwArchive* a, AwProp* p, const char* text); // a scalar string
// The previous sample again (nothing hashed or written: the next change stores the repeats).
void aw_sample_repeat(AwArchive* a, AwProp* p);
uint32_t aw_prop_samples(const AwProp* p);
// Writes the groups, headers, time samplings and metadata; frees everything. False if writing failed.
bool aw_close(AwArchive* a);
void aw_abort(AwArchive* a);

// --- Shared by the importer, the Mesh Sequence Cache and the exporter ---------------------------------------------
// (io_abc_ogawa.c leaves it out: it includes windows.h, whose names clash with the scene's)
#ifndef ABC_CORE_ONLY
#include "scene.h"

// Double matrices: column-major with column vectors, the same 16 numbers as Imath's row-major row-vector M44d.
typedef struct DM { double m[16]; } DM;
void abc_dm_identity(DM* m);
DM abc_dm_mul(const DM* a, const DM* b);
bool abc_dm_inverse(const DM* a, DM* out);
DM abc_dm_from_mat4(mat4 a);
mat4 abc_dm_to_mat4(const DM* a);

bool abc_is(const AbcObject* o, const char* schema);
bool abc_is_xform(const AbcObject* o);
bool abc_is_mesh(const AbcObject* o);   // PolyMesh or SubD
const AbcProp* abc_geom(const AbcObject* o); // the ".geom" compound
uint32_t abc_floor_sample(const AbcArchive* a, const AbcProp* p, double t);
// The file-space world matrix of an Xform (its inherited chain) at time t, samples blended (identity for NULL).
DM abc_file_world(const AbcArchive* a, const AbcObject* xform, double t);
// The rotation from the file's axes to Tlender's (io_axis_to_tlender) as a column-major 3x3.
void abc_axes_matrix(int forward, int up, float R[9]);

typedef struct AbcFaceSets {
    int count, dropped;
    char names[TL_MAX_SLOTS][TL_MAT_NAME_LEN];
} AbcFaceSets;
// Fills an empty mesh (mesh_reset) from a PolyMesh / SubD at time t: vertices rotated by R, faces in Tlender's winding,
// UVs, face sets as slots (sets may be NULL), *smooth = not mostly flat face-varying normals. Rebuilt; false on bad
// data (the mesh may hold part of it).
bool abc_mesh_build(const AbcArchive* a, const AbcObject* o, double t, const float R[9], Mesh* m, AbcFaceSets* sets,
                    bool* smooth);
#endif

// Shared by the FBX files (io_fbx*.c): zlib, double matrices, the parsed document (binary and ASCII) and the writer.
#pragma once
#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "io_fbx.h"
#include "platform.h"

// --- zlib (io_fbx_zlib.c) ----------------------------------------------------------------------------------------------
uint32_t fbx_adler32(const uint8_t* p, size_t n);
// A zlib stream into exactly out_len bytes (FBX arrays know their size). False on any error or size mismatch.
bool fbx_inflate(const uint8_t* in, size_t in_len, uint8_t* out, size_t out_len);
bool fbx_inflate_raw(const uint8_t* in, size_t in_len, uint8_t* out, size_t out_len); // raw deflate (zip entries)
// A zlib stream of the data (malloc'd), NULL without memory.
uint8_t* fbx_deflate(const uint8_t* in, size_t n, size_t* out_len);
void fbx_deflate_thread_free(void); // frees the calling thread's compression tables (threads that end)

// --- Double matrices (column-major, like mat4: m[col * 4 + row]) -------------------------------------------------------
typedef struct dmat4 { double m[16]; } dmat4;

static inline dmat4 dm_identity(void) {
    dmat4 r;
    memset(&r, 0, sizeof r);
    r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1.0;
    return r;
}

static inline dmat4 dm_mul(dmat4 a, dmat4 b) {
    dmat4 r;
    for (int c = 0; c < 4; c++)
        for (int k = 0; k < 4; k++)
            r.m[c * 4 + k] = a.m[0 * 4 + k] * b.m[c * 4 + 0] + a.m[1 * 4 + k] * b.m[c * 4 + 1] +
                             a.m[2 * 4 + k] * b.m[c * 4 + 2] + a.m[3 * 4 + k] * b.m[c * 4 + 3];
    return r;
}

static inline dmat4 dm_translate(double x, double y, double z) {
    dmat4 r = dm_identity();
    r.m[12] = x;
    r.m[13] = y;
    r.m[14] = z;
    return r;
}

static inline dmat4 dm_scale(double x, double y, double z) {
    dmat4 r = dm_identity();
    r.m[0] = x;
    r.m[5] = y;
    r.m[10] = z;
    return r;
}

static inline bool dm_is_identity(dmat4 a) {
    dmat4 i = dm_identity();
    return memcmp(&a, &i, sizeof a) == 0;
}

// Rotation of one axis (0 X, 1 Y, 2 Z), radians.
dmat4 dm_rot_axis(int axis, double a);
// Euler rotation applied in the order of the axes (Blender's and FBX's convention: "XZY" turns about X first, then Z,
// then Y: R = Ry * Rz * Rx). order holds three axis indices. Angles in radians, per axis X, Y, Z.
dmat4 dm_euler(const int order[3], double x, double y, double z);
dmat4 dm_inverse(dmat4 a);  // the identity when singular (Blender's inverted_safe gives a near one)
dmat4 dm_normalized(dmat4 a); // the 3x3 columns made unit length (Blender's Matrix.normalized)
// Blender's Matrix.decompose: location, rotation quaternion (w, x, y, z; w >= 0) and scale (negative with a mirroring
// matrix).
void dm_decompose(dmat4 m, double loc[3], double quat[4], double scale[3]);
dmat4 dm_from_quat(const double q[4]);
// Quaternion.to_euler('XYZ') (the smallest of the two solutions), or with a compatible previous value (prev != NULL).
void dm_quat_to_euler_xyz(const double q[4], const double* prev, double out[3]);
static inline dmat4 dm_from_mat4(mat4 a) {
    dmat4 r;
    for (int i = 0; i < 16; i++) r.m[i] = a.m[i];
    return r;
}
static inline mat4 dm_to_mat4(dmat4 a) {
    mat4 r;
    for (int i = 0; i < 16; i++) r.m[i] = (float)a.m[i];
    return r;
}

// --- Parsed document (io_fbx_read.c) -----------------------------------------------------------------------------------
// Property types are the binary file's: Y int16, C bool/char, I int32, F float, D double, L int64, S string, R raw
// bytes, and the arrays f d l i b. ASCII files give D/L for numbers, S for strings and 'd' arrays of decoded doubles.
typedef struct FbxProp {
    char type;
    uint8_t encoding;     // arrays of binary files: 0 raw, 1 zlib
    uint32_t count;       // array elements; string / raw byte length
    uint32_t comp_len;    // arrays: bytes in the file
    union {
        int64_t i;
        double d;
        const uint8_t* p; // arrays and raw bytes: into the file (or decoded doubles for ASCII); strings: NUL-ended copy
    };
} FbxProp;

typedef struct FbxNode {
    const char* name;
    FbxProp* props;
    uint32_t nprops;
    struct FbxNode* child; // first child
    struct FbxNode* next;  // next sibling
} FbxNode;

typedef struct FbxChunk FbxChunk;

typedef struct FbxDoc {
    uint8_t* data; // the file
    size_t size;
    bool ascii;
    int version;   // 7400...
    FbxNode root;  // the top-level nodes are its children
    FbxChunk* arena;
} FbxDoc;

// Reads and parses a file (binary or ASCII). False with a translated message.
bool fbx_doc_load(FbxDoc* d, const char* path, char* err, size_t err_cap);
// Parses a buffer the document takes (freed with it).
bool fbx_doc_parse(FbxDoc* d, uint8_t* data, size_t size, char* err, size_t err_cap);
void fbx_doc_free(FbxDoc* d);

const FbxNode* fbx_find(const FbxNode* n, const char* name);    // first child with that name
const FbxNode* fbx_find_next(const FbxNode* n, const char* name); // next sibling after n with that name
static inline const FbxProp* fbx_prop(const FbxNode* n, uint32_t i) { return n && i < n->nprops ? &n->props[i] : NULL; }
int64_t fbx_prop_int(const FbxProp* p, int64_t def);
double fbx_prop_num(const FbxProp* p, double def);
const char* fbx_prop_str(const FbxProp* p); // "" when not a string
// The first property of a child node ("Version: 232" -> 232).
int64_t fbx_child_int(const FbxNode* n, const char* name, int64_t def);
double fbx_child_num(const FbxNode* n, const char* name, double def);
const char* fbx_child_str(const FbxNode* n, const char* name);
bool fbx_is_array(const FbxProp* p);
// Arrays converted to the wanted type (malloc'd; *count elements), NULL when not an array, empty, corrupt or without
// memory (count 0).
double* fbx_array_f64(const FbxProp* p, size_t* count);
int32_t* fbx_array_i32(const FbxProp* p, size_t* count);
int64_t* fbx_array_i64(const FbxProp* p, size_t* count);
// An object's name and class ("Cube\0\1Model" in binary files, "Model::Cube" in ASCII ones).
void fbx_name_class(const FbxProp* p, char* name, size_t cap, char* cls, size_t cls_cap);

// --- Writer (io_fbx_write.c) ---------------------------------------------------------------------------------------------
typedef struct FbxWriterLevel {
    size_t start;          // binary: offset of the node record
    size_t props_start;
    uint32_t nprops;
    bool children, props_closed, always_sentinel;
} FbxWriterLevel;

typedef struct FbxWriter {
    bool ascii;
    int version;           // 7400 (32-bit offsets) or 7500+ (64-bit)
    bool compress;         // zlib arrays above 128 bytes (binary)
    uint8_t* buf;
    size_t len, cap;
    bool oom;
    int depth;
    FbxWriterLevel stack[32];
} FbxWriter;

void fw_init(FbxWriter* w, bool ascii, int version);
void fw_free(FbxWriter* w);
void fw_begin(FbxWriter* w, const char* name);
void fw_end(FbxWriter* w);
void fw_i16(FbxWriter* w, int16_t v);
void fw_bool(FbxWriter* w, bool v);  // 'C' 0/1 (ASCII: T/F... written as Y/N like the SDK? as 1/0)
void fw_char(FbxWriter* w, char v);  // 'C'
void fw_i32(FbxWriter* w, int32_t v);
void fw_i64(FbxWriter* w, int64_t v);
void fw_f32(FbxWriter* w, float v);
void fw_f64(FbxWriter* w, double v);
void fw_str(FbxWriter* w, const char* s);
void fw_name(FbxWriter* w, const char* name, const char* cls); // "name\0\1cls" / "cls::name"
void fw_raw(FbxWriter* w, const void* data, size_t n);
void fw_arr_i32(FbxWriter* w, const int32_t* v, size_t n);
void fw_arr_i64(FbxWriter* w, const int64_t* v, size_t n);
void fw_arr_f32(FbxWriter* w, const float* v, size_t n);
void fw_arr_f64(FbxWriter* w, const double* v, size_t n);
// Finishes the file (root sentinel and footer for binary files) and writes it atomically. False with the message.
bool fw_save(FbxWriter* w, const char* path, char* err, size_t err_cap);

// Properties70 helpers: P: "name", "type", "label", "flags", values...
void fw_p_int(FbxWriter* w, const char* name, int32_t v);
void fw_p_enum(FbxWriter* w, const char* name, int32_t v);
void fw_p_bool(FbxWriter* w, const char* name, bool v);
void fw_p_double(FbxWriter* w, const char* name, double v);
void fw_p_number(FbxWriter* w, const char* name, double v, bool animatable);
void fw_p_string(FbxWriter* w, const char* name, const char* v);
void fw_p_color(FbxWriter* w, const char* name, const double* rgb);
void fw_p_vec3(FbxWriter* w, const char* name, const char* type, const char* label, const char* flags, const double* v);
void fw_p_time(FbxWriter* w, const char* name, int64_t v);
void fw_p_object(FbxWriter* w, const char* name);

// Ticks per second of FBX times ("KTime") before 7700 and from 8000 (or with TCDefinition 0).
#define FBX_KTIME_V7 46186158000ll
#define FBX_KTIME_V8 141120000ll

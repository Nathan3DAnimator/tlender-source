// glTF internals shared by io_gltf.c (the file: GLB/JSON, buffers, accessors, axes), io_gltf_import.c and
// io_gltf_export.c.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "io_gltf.h"
#include "io_json.h"

// glTF enums
enum {
    GLTF_BYTE = 5120, GLTF_UNSIGNED_BYTE = 5121, GLTF_SHORT = 5122, GLTF_UNSIGNED_SHORT = 5123,
    GLTF_UNSIGNED_INT = 5125, GLTF_FLOAT = 5126,
    GLTF_ARRAY_BUFFER = 34962, GLTF_ELEMENT_ARRAY_BUFFER = 34963,
    GLTF_NEAREST = 9728, GLTF_LINEAR = 9729,
    GLTF_REPEAT = 10497, GLTF_CLAMP_TO_EDGE = 33071, GLTF_MIRRORED_REPEAT = 33648,
};
#define GLB_MAGIC 0x46546C67u // "glTF"
#define GLB_CHUNK_JSON 0x4E4F534Au
#define GLB_CHUNK_BIN 0x004E4942u

// Blender's light unit conversion (KHR_lights_punctual "Standard" mode): W <-> lm with 683 lm/W.
#define GLTF_WATTS_TO_LUMENS 683.0f

typedef struct GltfBuffer {
    const uint8_t* data;
    size_t len;
    uint8_t* owned; // freed with the document (decoded data URIs, files)
} GltfBuffer;

typedef struct GltfDoc {
    JsonDoc json;
    const JsonValue* root;
    uint8_t* file;
    size_t file_len;
    GltfBuffer* buffers;
    int buffer_count;
    bool glb;
    char path[1024];
    char dir[1024];
    // Arrays of the root (NULL when missing)
    const JsonValue *nodes, *meshes, *accessors, *views, *materials, *textures, *images, *samplers, *skins,
        *animations, *cameras, *scenes, *lights;
} GltfDoc;

// Reads a .glb or .gltf (and its buffers). False with a translated message.
bool gltf_doc_load(GltfDoc* d, const char* path, char* err, size_t err_cap);
// The same from memory (GLB or JSON text; external buffers are read relative to dir).
bool gltf_doc_parse(GltfDoc* d, const uint8_t* data, size_t len, const char* dir, char* err, size_t err_cap);
void gltf_doc_free(GltfDoc* d);
const JsonValue* gltf_item(const JsonValue* array, int index); // NULL when out of range

// Accessors. comps: of its type (SCALAR 1 ... MAT4 16). The reads apply the byte stride, normalization (to 0..1 /
// -1..1) and sparse substitution; bounds are checked (false on any error). Output malloc'd (caller frees).
typedef struct GltfAccessorInfo {
    int count, comps, ctype;
    bool normalized;
    double min[16], max[16];
    bool has_min, has_max;
} GltfAccessorInfo;
bool gltf_accessor_info(const GltfDoc* d, int index, GltfAccessorInfo* out);
float* gltf_read_floats(const GltfDoc* d, int index, int* count, int* comps);
uint32_t* gltf_read_uints(const GltfDoc* d, int index, int* count, int* comps); // integer components as is
// Bytes of a buffer view (images): NULL when invalid.
const uint8_t* gltf_view_bytes(const GltfDoc* d, int view, size_t* len);

// Base64 (data URIs): decoded bytes (malloc'd) / encoded text (malloc'd, NUL-terminated).
uint8_t* gltf_base64_decode(const char* s, size_t n, size_t* out_len);
char* gltf_base64_encode(const uint8_t* data, size_t len);
// Percent-decoding of a URI path ("my%20image.png").
void gltf_uri_decode(const char* uri, char* out, size_t cap);

// --- Axes (Blender's, glTF is +Y up) -----------------------------------------------------------
// glTF -> Tlender: x, -z, y (Blender's convert_loc / convert_quat / convert_scale / convert_matrix).
static inline vec3 gltf_loc_in(const float* v) { return v3(v[0], -v[2], v[1]); }
static inline void gltf_quat_in(const float* xyzw, float out[4]) {
    out[0] = xyzw[3];
    out[1] = xyzw[0];
    out[2] = -xyzw[2];
    out[3] = xyzw[1];
}
static inline vec3 gltf_scale_in(const float* v) { return v3(v[0], v[2], v[1]); }
mat4 gltf_matrix_in(const float m[16]); // column-major glTF matrix -> Tlender
// Tlender -> glTF
static inline void gltf_loc_out(vec3 v, float out[3]) {
    out[0] = v.x;
    out[1] = v.z;
    out[2] = -v.y;
}
static inline void gltf_quat_out(const float wxyz[4], float out[4]) { // glTF x y z w
    out[0] = wxyz[1];
    out[1] = wxyz[3];
    out[2] = -wxyz[2];
    out[3] = wxyz[0];
}
static inline void gltf_scale_out(vec3 v, float out[3]) {
    out[0] = v.x;
    out[1] = v.z;
    out[2] = v.y;
}
mat4 gltf_matrix_out(mat4 m); // conjugation by the axis change

// Rotations of Blender's importer/exporter: +90 degrees about X (cameras, lights and bones: the BLENDER bone heuristic)
// and its inverse, as quaternions (w x y z).
extern const float GLTF_QX90[4], GLTF_QXM90[4];

// Translation, rotation (w x y z) and scale of a matrix (negative determinant: every scale axis negated, like
// mathutils' decompose).
void gltf_decompose(mat4 m, vec3* t, float q[4], vec3* s);
mat4 gltf_trs(vec3 t, const float q[4], vec3 s);

// Writes `len` bytes to `path` atomically (a temporary file + rename). False on failure.
bool gltf_write_file(const char* path, const void* a, size_t alen, const void* b, size_t blen);
// Creates a folder (its parent must exist); true when it exists afterwards.
bool gltf_make_dir(const char* path);

// --- VRM spring bones (io_gltf_vrm.c) ----------------------------------------------------------
// A VRM joint's settings (VRMC_springBone joint, or a VRM 0.x bone group), gravity_dir in glTF axes.
typedef struct VrmJoint {
    float hit_radius, stiffness, gravity_power, gravity_dir[3], drag;
} VrmJoint;
typedef struct BoneDynamics BoneDynamics;
void gltf_vrm_joint_default(VrmJoint* j); // the spec's defaults (stiffness 1, down, drag 0.5)
// Between a joint and the Bone Simulation of the bone at it (length: the bone's world length, m).
void gltf_vrm_joint_to_dynamics(const VrmJoint* j, float length, BoneDynamics* d);
void gltf_vrm_dynamics_to_joint(const BoneDynamics* d, float length, VrmJoint* j);
// The file's VRMC_springBone (or VRM 0.x secondaryAnimation) on the import scene's bones (node_object / node_bone: the
// armature object and bone of each glTF node, -1). Returns the springs read (reported in rep).
int gltf_vrm_import(const GltfDoc* d, Scene* s, const int* node_object, const int* node_bone, IoReport* rep);

// The importer with the folder for the images it extracts (embedded or data URIs); NULL: next to the file
// ("<name>_textures"), or Tlender's cache folder when that cannot be written. Tests point it to a temporary folder.
bool gltf_import_file_ex(Scene* s, const char* path, const IoImportOptions* opt, IoReport* rep, const char* image_dir,
                         char* err, size_t err_cap);

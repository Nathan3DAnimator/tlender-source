// Export to the Rivora Engine (.rasset, plan item A9): the exchange format of RealEngine.md, version 1, as the Tlender
// writes it. The engine side reads it with the same layout (notas-dev/formato-rasset.md has the whole description).
//
// The file is little-endian and is used in place (mmap): a 64-byte header, a table of chunks and the chunks, each one
// 16-byte aligned. Every reference inside the file is an absolute byte offset (u64) or, for names, an offset into the
// "STR " chunk (u32, 0 = ""). Axes and units are the Tlender's: right-handed, +Z up, -Y forward, meters, linear colors.
//
// Chunks (tag, count = number of records):
//   "STR "  UTF-8 strings, each ending in 0 (the first byte is 0: the empty name)
//   "NODE"  RNode[]      the scene's objects: parent, kind, local TRS at the exported frame
//   "MESH"  RMesh[]      triangles split by material, vertex attributes and skin
//   "MATL"  RMaterial[]  metallic-roughness PBR (the Principled BSDF's terms)
//   "TEXR"  RTexture[]   a texture used by a material input: the image's bytes (PNG, JPEG, EXR... as on disk)
//   "SKEL"  RSkeleton[]  bones with their rest pose
//   "LGHT"  RLight[], "CAMR" RCamera[]
//   "ANIM"  RAnim[]      sampled animation: per frame the local TRS of nodes and bones
//   "MRPH"  RMorph[]     the meshes' morph targets (shape keys): per vertex of the mesh, the offset from its base shape
//   "MWGT"  RMorphTrack[] sampled morph weights: per animation and morph target, the key's value per frame
//   "BLOB"  the arrays the records point to
// A newer version may add chunks and grow records at their end (the size of a record is the chunk size / count); a
// reader skips chunks it does not know. A change that breaks this raises RASSET_VERSION.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "io_formats.h"

#define RASSET_VERSION 1
#define RASSET_MAGIC "RASSET\0\0"

typedef struct RAssetHeader {
    char magic[8];         // RASSET_MAGIC
    uint32_t version;      // RASSET_VERSION
    uint32_t chunk_count;  // RChunk entries right after the header
    uint64_t file_size;
    uint32_t axes;         // 0: right-handed, +Z up, -Y forward (the Tlender's)
    float meters_per_unit; // 1
    uint32_t source;       // 1: written by the Tlender
    uint32_t flags;        // reserved (0)
    uint8_t reserved[24];
} RAssetHeader;

typedef struct RChunk {
    char tag[4];
    uint32_t count;
    uint64_t offset, size;
} RChunk;

typedef enum RNodeKind { RNODE_EMPTY = 0, RNODE_MESH, RNODE_SKELETON, RNODE_LIGHT, RNODE_CAMERA } RNodeKind;

// TRS: t[3], r[4] (quaternion x, y, z, w), s[3]; the matrix is T * R * S.
typedef struct RNode {
    uint32_t name;
    int32_t parent;        // node index, -1: a root
    uint32_t kind;         // RNodeKind
    int32_t ref;           // mesh, skeleton, light or camera index (-1: none)
    float t[3], r[4], s[3]; // local to the parent node (world for roots)
    uint32_t flags;        // bit 0: hidden
    uint32_t reserved;
} RNode;

typedef struct RSubmesh {
    uint32_t first_index, index_count;
    int32_t material;      // -1: none
    uint32_t reserved;
} RSubmesh;

enum { RMESH_NORMALS = 1u << 0, RMESH_UVS = 1u << 1, RMESH_SKIN = 1u << 2 };

// A vertex is one corner kind (position, normal, UV): split where those differ. Arrays (file offsets, 0: absent):
// positions f32[3], normals f32[3], uvs f32[2] (V up, as in the Tlender), joints u16[4] and weights f32[4] (normalized;
// all 0: the vertex follows the skeleton node without a bone), indices u32 (triangles), submeshes RSubmesh[],
// source u32 (the Tlender vertex each one came from: the live link updates by it).
// Skinned world position = skeleton node world * sum(w * bone pose (skeleton space) * bone inv_bind) * bind * p.
typedef struct RMesh {
    uint32_t name;
    uint32_t vertex_count, index_count, submesh_count;
    int32_t skeleton;      // -1: not skinned
    uint32_t flags;        // RMESH_*
    uint64_t positions, normals, uvs, joints, weights, indices, submeshes, source;
    float bind[16];        // column-major: the mesh's space -> the skeleton node's space at bind time
    float bounds_min[3], bounds_max[3];
} RMesh;

enum { RMAT_ALPHA_BLEND = 1u << 0, RMAT_DOUBLE_SIDED = 1u << 1, RMAT_APPROXIMATED = 1u << 2 };

typedef struct RMaterial {
    uint32_t name;
    uint32_t flags;        // RMAT_*
    float base_color[4];   // linear RGB, alpha
    float metallic, roughness, ior, alpha_cutoff; // alpha_cutoff > 0: alpha clip
    float emission[3], emission_strength;
    float normal_strength, transmission, coat, coat_roughness;
    float specular_ior_level, sheen, sheen_roughness, subsurface;
    // textures (RTexture index, -1: none): base color, metallic, roughness, normal, emission, alpha, transmission
    int32_t tex[7];
    uint32_t reserved;
} RMaterial;

enum { RTEX_BASE = 0, RTEX_METALLIC, RTEX_ROUGHNESS, RTEX_NORMAL, RTEX_EMISSION, RTEX_ALPHA, RTEX_TRANSMISSION, RTEX_COUNT };
enum { RTEX_NON_COLOR = 1u << 0, RTEX_CLOSEST = 1u << 1 };

typedef struct RTexture {
    uint32_t name;         // the image's file name
    uint32_t path;         // where it was on the Tlender's disk (informational)
    uint32_t ext;          // "png", "jpg", "exr"... ("" unknown)
    int32_t channel;       // -1: RGB; 0..2: R/G/B; 3: alpha
    uint32_t flags;        // RTEX_*
    uint32_t extension;    // 0 repeat, 1 extend, 2 clip, 3 mirror (the Image Texture node's)
    float offset[2], scale[2], rotation; // uv' = R(rotation) * S * uv + offset
    uint32_t reserved;
    uint64_t data, size;   // the image file's bytes (0, 0: not found on export)
} RTexture;

enum { RBONE_DEFORM = 1u << 0 };

typedef struct RBone {
    uint32_t name;
    int32_t parent;        // bone index, -1: a root (its TRS is in the skeleton node's space)
    float t[3], r[4], s[3]; // rest, local to the parent bone
    float inv_bind[16];    // column-major: the inverse of the rest pose in the skeleton node's space
    float length;
    uint32_t flags;        // RBONE_*
} RBone;

typedef struct RSkeleton {
    uint32_t name;
    uint32_t bone_count;
    uint64_t bones;        // RBone[]
} RSkeleton;

typedef enum RLightType { RLIGHT_POINT = 0, RLIGHT_SUN, RLIGHT_SPOT, RLIGHT_AREA } RLightType;

// The light shines along its node's -Z.
typedef struct RLight {
    uint32_t name;
    uint32_t type;         // RLightType
    float color[3];
    float power;           // W (sun: W/m^2)
    float radius;          // point and spot: soft shadow size (m)
    float spot_size, spot_blend; // full cone angle (radians), edge softness 0..1
    uint32_t area_shape;   // 0 square, 1 rectangle, 2 disk, 3 ellipse
    float size_x, size_y;  // area (m)
    uint32_t reserved[2];
} RLight;

typedef enum RCameraType { RCAM_PERSPECTIVE = 0, RCAM_ORTHOGRAPHIC, RCAM_PANORAMIC } RCameraType;

// The camera looks along its node's -Z with +Y up.
typedef struct RCamera {
    uint32_t name;
    uint32_t type;         // RCameraType
    float lens_mm, sensor_w, sensor_h;
    float yfov;            // perspective: vertical field of view of the render frame (radians)
    float aspect;          // render width / height
    float ortho_half_w, ortho_half_h;
    float clip_start, clip_end;
    float shift_x, shift_y;
    float focus_distance, fstop; // depth of field (fstop 0: off)
    uint32_t reserved;
} RCamera;

enum { RTRACK_NODE = 0, RTRACK_BONE = 1 };

typedef struct RTrack {
    uint32_t kind;         // RTRACK_*
    uint32_t node;         // the node (bones: their skeleton's node)
    uint32_t bone;
    uint32_t sample_count; // 1 (constant) or the animation's frame_count
    uint64_t samples;      // f32[10] per sample: t[3], r[4] (x, y, z, w), s[3], local like RNode / RBone
} RTrack;

typedef struct RAnim {
    uint32_t name;
    float fps;
    int32_t frame_start;   // first frame (scene frames); one sample per frame step
    uint32_t frame_count;
    int32_t frame_step;
    uint32_t track_count;
    uint64_t tracks;       // RTrack[]
} RAnim;

// Morph targets (added after version 1 as new chunks: a reader that does not know them shows the base shapes). The
// skinned position of a vertex adds sum(weight * delta) to its base position before the skin.
typedef struct RMorph {
    uint32_t name;         // the shape key's name ("jawOpen")
    uint32_t mesh;         // the RMesh it belongs to
    uint32_t flags;        // 0
    uint32_t reserved;
    uint64_t deltas;       // f32[3] per vertex of the mesh (its vertex_count), mesh space
    float weight;          // the key's value at export (no animation)
    float range_min, range_max; // the slider's range
    uint32_t reserved2;
} RMorph;

typedef struct RMorphTrack {
    uint32_t anim;         // the RAnim
    uint32_t morph;        // the RMorph
    uint32_t sample_count; // 1 (constant) or the animation's frame_count
    uint32_t reserved;
    uint64_t samples;      // f32 per sample: the weight
} RMorphTrack;

// Writes the scene (or what the options select) to `path` (atomically). The scene is left as it was.
bool rasset_export_file(Scene* s, const char* path, const IoExportOptions* opt, IoReport* rep, char* err, size_t err_cap);
extern const IoFormat g_io_rasset;

// --- Reading (the test reader of the format; the engine has its own) ---------------------------------------------
typedef struct RAssetView {
    const uint8_t* data;
    size_t size;
    const RAssetHeader* hdr;
    const char* strs;
    size_t str_size;
    const RNode* nodes;
    const RMesh* meshes;
    const RMaterial* materials;
    const RTexture* textures;
    const RSkeleton* skeletons;
    const RLight* lights;
    const RCamera* cameras;
    const RAnim* anims;
    uint32_t node_count, mesh_count, material_count, texture_count, skeleton_count, light_count, camera_count, anim_count;
    const RMorph* morphs;
    const RMorphTrack* morph_tracks;
    uint32_t morph_count, morph_track_count;
} RAssetView;

// Checks the header, the chunk table and every offset and index of the records against the size (a damaged file is
// refused with a message); the view points into data.
bool rasset_view(const void* data, size_t size, RAssetView* v, char* err, size_t err_cap);
const char* rasset_str(const RAssetView* v, uint32_t off);
// An array of the file (offset checked by rasset_view): NULL for 0.
const void* rasset_at(const RAssetView* v, uint64_t off);
// T * R * S as a column-major matrix (the TRS of RNode, RBone and the samples).
void rasset_trs_matrix(const float t[3], const float r[4], const float s[3], float out[16]);

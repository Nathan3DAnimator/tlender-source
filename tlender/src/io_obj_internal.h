// Shared by the mesh interchange formats (io_obj.c, io_ply.c, io_stl.c; io_obj_util.c): whole-file reading, fast number
// parsing and formatting, output buffers with an atomic write, vertex welding, building a Mesh straight from arrays and
// gathering what an exporter writes. Not part of the public API (io_obj.h).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "io_obj.h"

// --- Reading ---------------------------------------------------------------------------------
// The whole file in memory, followed by "\n\0" (a last line always ends and text scanning can stop at the 0).
typedef struct IomFile {
    char* data;
    size_t size; // without the two padding bytes
} IomFile;
bool iom_read_file(const char* path, IomFile* f);
void iom_file_free(IomFile* f);
// The file name without folder and extension ("C:/a/b.obj" -> "b"), the default object name.
void iom_file_stem(const char* path, char* out, size_t cap);
bool iom_file_exists(const char* path);

static inline bool iom_is_space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v'; }
static inline const char* iom_skip_space(const char* p) {
    while (iom_is_space(*p)) p++;
    return p;
}
static inline const char* iom_next_line(const char* p, const char* end) {
    while (p < end && *p != '\n') p++;
    return p < end ? p + 1 : end;
}
// Number at p (after optional spaces/tabs): returns the end of it, or NULL when there is none (p not moved). Decimal
// and exponent forms, "inf"/"nan" read as 0. Correctly rounded for up to 19 significant digits.
const char* iom_parse_float(const char* p, float* out);
const char* iom_parse_double(const char* p, double* out);
const char* iom_parse_int(const char* p, int64_t* out);
// The keyword at the start of a line (letters, digits, '_'): its length; p must point at it.
static inline int iom_word_len(const char* p) {
    int n = 0;
    while ((p[n] >= 'a' && p[n] <= 'z') || (p[n] >= 'A' && p[n] <= 'Z') || (p[n] >= '0' && p[n] <= '9') || p[n] == '_' ||
           p[n] == '#')
        n++;
    return n;
}

// Splits [data, data + size) into up to `max_chunks` pieces that start at line beginnings (not after a line that ends
// with the continuation backslash when `continuation`). starts has max_chunks + 1 entries; returns the count.
int iom_split_lines(const char* data, size_t size, int max_chunks, bool continuation, size_t* starts);

// --- Writing ---------------------------------------------------------------------------------
typedef struct IomBuf {
    char* data;
    size_t len, cap;
    bool fail; // out of memory: further writes are dropped
} IomBuf;
void iom_buf_free(IomBuf* b);
// Room for n more bytes: the write position, NULL (and fail) without memory. Advance len by what was written.
char* iom_buf_need(IomBuf* b, size_t n);
void iom_buf_put(IomBuf* b, const char* s, size_t n);
void iom_buf_puts(IomBuf* b, const char* s);
void iom_buf_printf(IomBuf* b, const char* fmt, ...);
// Number writers on a raw pointer (the caller reserved room: 40 bytes per number is always enough). They return the
// end. iom_put_fixed: printf("%.<dec>f") (dec <= 9); iom_put_g: the shortest text that reads back as the same float.
char* iom_put_fixed(char* o, float v, int dec);
char* iom_put_g(char* o, float v);
char* iom_put_uint(char* o, uint64_t v);
static inline char* iom_put_int(char* o, int64_t v) {
    if (v < 0) {
        *o++ = '-';
        return iom_put_uint(o, (uint64_t)(-v));
    }
    return iom_put_uint(o, (uint64_t)v);
}
// Writes the buffers in order to path through "<path>.tmp" (replaced atomically). False with a translated message.
bool iom_write_file(const char* path, IomBuf* const* parts, int count, char* err, size_t err_cap);

// --- Algorithms ------------------------------------------------------------------------------
// rep[i] = the first j <= i with key j equal to key i, for n keys given by a 64-bit hash and an equality callback (on
// equal hashes). Parallel (partitions by hash); the result does not depend on the threads. False without memory.
bool iom_dedupe(uint32_t n, const uint64_t* hash, bool (*equal)(const void* ctx, uint32_t a, uint32_t b),
                const void* ctx, uint32_t* rep);
// Welds exactly equal positions (-0 = 0): remap[i] = the new index of point i, new indices in order of first use.
// Returns the number of distinct points (first[k] = the first point of new index k when first is not NULL), or
// UINT32_MAX without memory.
uint32_t iom_weld_exact(const float (*pos)[3], uint32_t n, uint32_t* remap, uint32_t* first);
// Welds points closer than dist (Blender's Merge by Distance: each point goes to the first earlier point kept within
// dist). Returns the count of kept points, UINT32_MAX without memory.
uint32_t iom_weld_distance(const float (*pos)[3], uint32_t n, float dist, uint32_t* remap, uint32_t* first);
uint64_t iom_hash64(uint64_t x);

// --- Building meshes ---------------------------------------------------------------------------
// m becomes a mesh with exactly nv vertices (selected), nf faces and nl loops (UVs, flags, materials and pick
// assignments zeroed; loops and face_start/face_size left for the caller), sized to them. False (m freed) without
// memory. Call mesh_rebuild when filled.
bool iom_mesh_alloc(Mesh* m, uint32_t nv, uint32_t nf, uint32_t nl);
// A mesh object for an import scene: the mesh moves into a new slot (m is zeroed), named name, transformed by the
// axes and scale of the options like Blender's importers do (on the object, not the vertices). Returns the object
// index, -1 without memory (m freed).
int iom_add_mesh_object(Scene* s, const char* name, Mesh* m, const IoImportOptions* opt);
// Angle-weighted vertex normals (Tlender's smooth shading of all-smooth meshes), malloc'd; NULL without memory.
vec3* iom_vertex_normals(const Mesh* m);
// Face normals (Newell), malloc'd; NULL without memory.
vec3* iom_face_normals(const Mesh* m);

// --- Exporting ---------------------------------------------------------------------------------
typedef struct IomObj {
    int object;
    const Mesh* m;   // the evaluated mesh (apply_deform) or the rest mesh
    mat4 xf;         // mesh space -> file space (world, axes, scale)
    mat4 nxf;        // normals: inverse transpose of xf (normalize after)
    bool mirrored;   // negative determinant: faces are written reversed, as Blender does
    uint8_t smooth;  // MeshNormalsDomain: normals per face (flat), per vertex (all smooth) or per corner (mixed)
} IomObj;
// The normals an exporter writes for e (by e->smooth: per face, vertex or corner), malloc'd, *count of them; NULL
// without memory. iom_normal_item: the one of a corner (loop) of face f.
vec3* iom_normal_items(const IomObj* e, uint32_t* count);
static inline uint32_t iom_normal_item(const IomObj* e, uint32_t loop, uint32_t f) {
    return e->smooth == MESH_NORMALS_POINT ? e->m->loops[loop] : e->smooth == MESH_NORMALS_CORNER ? loop : f;
}
// The mesh objects an exporter writes (io_export_object_mask, OBJ_MESH with faces or vertices). *out is malloc'd
// (free it); returns the count, -1 without memory.
int iom_export_objects(Scene* s, const IoExportOptions* opt, IomObj** out);
static inline vec3 iom_xf_point(const mat4* m, vec3 p) {
    return v3(m->m[0] * p.x + m->m[4] * p.y + m->m[8] * p.z + m->m[12],
              m->m[1] * p.x + m->m[5] * p.y + m->m[9] * p.z + m->m[13],
              m->m[2] * p.x + m->m[6] * p.y + m->m[10] * p.z + m->m[14]);
}
static inline vec3 iom_xf_dir(const mat4* m, vec3 p) {
    return v3(m->m[0] * p.x + m->m[4] * p.y + m->m[8] * p.z, m->m[1] * p.x + m->m[5] * p.y + m->m[9] * p.z,
              m->m[2] * p.x + m->m[6] * p.y + m->m[10] * p.z);
}
// The mesh has a UV map worth writing (some UV is not zero).
bool iom_mesh_has_uvs(const Mesh* m);
// Corners of a face in written order (reversed when mirrored) into out (face_size entries): loop indices.
static inline void iom_face_loops(const Mesh* m, uint32_t f, bool mirrored, uint32_t* out) {
    uint32_t s = m->face_start[f], n = m->face_size[f];
    for (uint32_t i = 0; i < n; i++) out[i] = mirrored ? s + (n - i) % n : s + i;
}

// --- MTL (io_obj_mtl.c) ------------------------------------------------------------------------
// Texture maps of an MTL material, Blender's MTLTexMapType order.
enum { MT_COLOR, MT_METALLIC, MT_SPECULAR, MT_SPEC_EXP, MT_ROUGHNESS, MT_SHEEN, MT_REFLECTION, MT_NORMAL, MT_ALPHA,
       MT_EMISSION, MTL_TEX_COUNT };
typedef struct MtlTex {
    char path[TL_IMAGE_PATH_LEN]; // resolved against the MTL's folder
    float offset[3], scale[3];    // -o, -s
    bool clamp, sphere, valid;
} MtlTex;
// As read; -1 = not in the file (Blender's MTLMaterial).
typedef struct MtlMat {
    char name[TL_MAT_NAME_LEN];
    float kd[3], ka[3], ks[3], ke[3], tf[3];
    float ns, ni, d, tr, pr, pm, ps, pc, pcr, aniso, anisor, bump;
    int illum;
    MtlTex tex[MTL_TEX_COUNT];
    int ignored_maps; // map_Ka, disp, decal
} MtlMat;
typedef struct MtlLib {
    MtlMat* mats;
    int count, cap;
} MtlLib;
typedef struct MtlStats {
    int missing_images, specular_maps, sheen_maps, sphere_maps, ignored_maps;
    int approximated, copy_failed;
} MtlStats;
bool mtl_read(const char* path, MtlLib* lib); // appends the file's materials; false if it cannot be read
void mtl_lib_free(MtlLib* lib);
const MtlMat* mtl_find(const MtlLib* lib, const char* name);
// A Principled BSDF material from an MTL entry (NULL: one the libraries do not have, Blender's defaults), named name.
int mtl_make_material(Scene* s, const MtlMat* m, const char* name, MtlStats* st);
// One "newmtl" block, converted like Blender's exporter (pbr: the PBR extension instead of Ns/Ka).
void mtl_write_material(IomBuf* b, const Material* mat, bool pbr, const char* mtl_path, int path_mode, MtlStats* st);

// Tests: the number of parallel text blocks (0 = automatic by size and threads; 1 = serial).
extern int g_iom_text_blocks;

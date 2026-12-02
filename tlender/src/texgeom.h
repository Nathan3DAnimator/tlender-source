// The mesh as the texturing sees it (no UI, also in the tests):
// - the position map of a texture set: for each texel of each UV tile, the render triangle of the set's material slot
//   that covers it and its barycentric coordinates, made by rasterizing the UVs (block-sparse like the planes, with a
//   few texels of dilation around the islands so painting and filtering bleed past the seams); per block the object
//   space bounds of its texels, so a brush dab only visits the blocks under it;
// - the geometry maps of a set when nothing was baked (position and object normal per texel), for triplanar fills and
//   the generators;
// - an occlusion buffer: the depth of the mesh in a view, rasterized on the CPU in parallel, so a brush paints only
//   what the eye sees.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "math3d.h"
#include "meshmaps.h"
#include "texstore.h"

struct Mesh;
struct TexSet;

#define TEXPOS_NONE 0xffffffffu

typedef struct TexPosBlock {
    uint32_t tri[TEX_BLOCK_TEXELS];  // render triangle (Mesh.rindices / 3), TEXPOS_NONE: no surface here
    uint32_t bary[TEX_BLOCK_TEXELS]; // barycentrics of corners 1 and 2 as two half floats (may lie a bit outside
                                     // the triangle in the dilation)
    float bmin[3], bmax[3];          // object space bounds of the texels
    int covered;                     // texels with a triangle
} TexPosBlock;

typedef struct TexPosMap {
    int width, height, tiles, bw, bh;
    int tile_numbers[64];            // UDIM numbers of the slices (first 64)
    TexPosBlock** blocks;            // bw * bh * tiles (NULL: no texel of the slot here)
    const struct Mesh* mesh;         // the mesh it was made from (positions and normals are read from its rverts)
    uint32_t mesh_rev, uv_rev;
    uint64_t key;
    int slot;
    int dilation;
    int64_t texels;                  // covered texels (dilation included)
    double build_ms;
} TexPosMap;

// The position map of a set on a mesh (render data current: Mesh.rverts, rindices, tri_face; uv per loop = per rvert),
// slot = the set's material slot (-1: every face), dilation in texels. NULL without memory.
TexPosMap* texposmap_build(const struct Mesh* m, int slot, int width, int height, const int* tiles, int tile_count,
                           int dilation);
void texposmap_free(TexPosMap* pm);
uint64_t texposmap_key(const struct Mesh* m, int slot, int width, int height, const int* tiles, int tile_count);
// The surface at a texel (false: none): object space position and smooth normal.
bool texposmap_point(const TexPosMap* pm, int tile, int x, int y, vec3* pos, vec3* nrm);
// The triangle and barycentrics stored at a texel's index in a block.
static inline bool texpos_texel(const TexPosBlock* b, int i, uint32_t* tri, float* b1, float* b2);
// Position / normal on a render triangle at barycentrics (b1, b2) of corners 1, 2.
vec3 texgeom_tri_point(const struct Mesh* m, uint32_t tri, float b1, float b2);
vec3 texgeom_tri_normal(const struct Mesh* m, uint32_t tri, float b1, float b2); // smooth (the render normals)
vec3 texgeom_tri_face_normal(const struct Mesh* m, uint32_t tri);

// Geometry maps (MESHMAP_POSITION, MESHMAP_WORLD_NORMAL, MESHMAP_OPACITY) of one tile at w x h (the position map is
// sampled at the nearest texel), into out (allocated). False without memory.
bool texgeom_maps(const TexPosMap* pm, int tile, int w, int h, MeshMapSet* out);

// --- Occlusion ---

typedef struct TexDepth {
    int width, height;   // the view in pixels
    float* z;            // Vulkan NDC depth (0 near .. 1 far), 1 where nothing is
    uint32_t* tri;       // the render triangle seen at each pixel (TEXPOS_NONE: none): picking, cloning
    mat4 mvp;            // object -> clip of the mesh it was made with
    uint64_t key;        // the view and the mesh it was made for
    double build_ms;
} TexDepth;

// Depth of a mesh's triangles (every slot) seen through mvp in a w x h view (pixel (0, 0) at the top-left, y down).
bool texdepth_build(TexDepth* d, const struct Mesh* m, mat4 mvp, int w, int h);
void texdepth_free(TexDepth* d);
// The surface under a pixel: triangle and barycentrics of corners 1 and 2. False on the background.
bool texdepth_pick(const TexDepth* d, const struct Mesh* m, float sx, float sy, uint32_t* tri, float* b1, float* b2);
// Object point -> pixel and depth; false behind the eye.
bool texdepth_project(mat4 mvp, int w, int h, vec3 p, float* sx, float* sy, float* sz);
// The point is visible (its depth no farther than the buffer's plus a bias). Points off the view: not visible.
bool texdepth_visible(const TexDepth* d, float sx, float sy, float sz, float bias);

static inline float texpos_half(uint32_t w, int hi) {
    uint16_t h = (uint16_t)(hi ? w >> 16 : w & 0xffffu);
    return tex_f16_to_f32(h);
}
static inline bool texpos_texel(const TexPosBlock* b, int i, uint32_t* tri, float* b1, float* b2) {
    if (!b || b->tri[i] == TEXPOS_NONE) return false;
    *tri = b->tri[i];
    *b1 = texpos_half(b->bary[i], 0);
    *b2 = texpos_half(b->bary[i], 1);
    return true;
}

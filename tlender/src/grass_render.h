// Grass in the path tracer (render.c): the blades of the tiles the camera sees, by the same plan and level of detail
// as the viewport (grass.h) from the render camera, under the field's triangle budget, as triangles with the shared
// kernel's points (grass_kernel.h). Each blade is a hair primitive (KPRIM_HAIR: UV across and from the root to
// the tip, an info record: Hair Info's Intercept, Random, Length and the blade's color as Surface Color), so the hair
// shaders and Hair Info work on grass; the field's own material (none named) is made from its colors.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "grass.h"
#include "render.h"

struct NodeTree;

typedef struct GrassRenderField {
    GrassField* f;
    int object;
    mat4 model;
    GrassDraw* draws;
    int ndraw;
    uint32_t* draw_blades; // per draw: its blades that pass the per blade cut (prefix: blades before it)
    uint32_t* draw_tris;   // per draw: triangles before it
    float scale;
    uint32_t blades, tris;
} GrassRenderField;

typedef struct GrassRender {
    GrassRenderField* fl;
    int count;
    uint32_t tris;        // every field's
    uint32_t info_floats; // KINFO_HAIR_SIZE per blade
    vec3 eye;
} GrassRender;

// The fields the render shows (visible, not hidden from the render), planned from the camera. False without memory.
bool grass_render_begin(const struct Scene* s, const RenderCamera* cam, GrassRender* gr);
void grass_render_free(GrassRender* gr);
// Field k's material: the scene material named in its settings (>= 0), or -1 with *tree the one made from its colors
// (malloc'd; the caller compiles and frees it).
int grass_render_material(const struct Scene* s, const GrassRender* gr, int k, struct NodeTree** tree);
// Writes field k's triangles from tri `first` on (verts: 9 floats each, attr: RENDER_TRI_ATTR each) with material
// kmat, and its info records at info (KINFO_HAIR_SIZE floats per blade), the first one being record `info_first`.
void grass_render_emit(const struct Scene* s, const GrassRender* gr, int k, float* verts, float* attr, uint32_t first,
                       int kmat, float* info, uint32_t info_first);

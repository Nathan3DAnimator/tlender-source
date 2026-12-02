// Hair in the path tracer (render.c): strands as ribbons of triangles that face the camera (2 per segment, Cycles'
// "Ribbon" curve shape; the corner normals lean to the sides so the shading looks round), and scattered objects as
// copies of their triangles. Made on the CPU with hair.c (the same strands as the viewport's GPU), in threads.
// Every strand has an info record (Hair Info, the Principled Hair BSDF's random number, the surface color: KINFO_HAIR_*)
// and its material by Hair.mat_mode (own, the surface face's, own colored by the surface: hair_shade.h).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "render.h"

typedef struct HairRenderObj {
    int object;          // the hair object
    vec3* pts;           // strands: segs + 1 points each, hair object space
    float* radius;
    uint32_t strands;
    int segs;
    float* info;         // strands: KINFO_HAIR_SIZE floats each
    uint32_t info_first; // where its records start among the render's info records (set before hair_render_emit)
    uint8_t mat_mode;    // HairMaterialMode
    int surface;         // the surface object
    uint8_t* slot;       // HAIR_MAT_SURFACE: per strand, the surface face's material slot
    float* mats;         // instances: 12 floats each (hair object space)
    uint32_t inst;
    uint32_t obj_start[HAIR_MAX_INSTANCE_OBJECTS + 1];
    int src[HAIR_MAX_INSTANCE_OBJECTS]; // the instanced objects (-1: missing)
    uint32_t tris;       // triangles it adds
} HairRenderObj;

typedef struct HairRender {
    HairRenderObj* o;
    int count;
    uint32_t tris;
    uint32_t info_floats; // the strands' info records together
} HairRender;

// The hair objects the render shows (visible, not hidden from the render): their strands and instances.
// The Rendered viewport builds its scene with this on (app.c): the strands of the viewport (its segments, the display
// fraction and the viewport's modifiers) instead of the render's, many fewer while the timeline plays.
extern bool hair_render_viewport;
bool hair_render_begin(const Scene* s, HairRender* hr);
void hair_render_free(HairRender* hr);

// Material of the render for an object's slot (render.c's: the slot's material, or the object's default).
// surface_color: the variant whose shaders take their color from the strands' surface color (svm_compile.h).
typedef int (*HairRenderMaterial)(void* user, int object, int slot, bool surface_color);

// Writes hair object k's triangles from tri `first` on: 9 floats of positions per triangle and RENDER_TRI_ATTR of
// attributes (corner normals, UVs: strand side and position along it, material, object, no light, info record, kind).
void hair_render_emit(const Scene* s, const HairRender* hr, int k, const RenderCamera* cam, float* verts, float* attr,
                      uint32_t first, HairRenderMaterial material, void* user);

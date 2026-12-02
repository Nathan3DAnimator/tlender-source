// Shared by gpencil_gpu.c and renderer_gpencil.c (not part of the Grease Pencil API).
#pragma once
#include "gpencil_draw.h"
#include "gpencil_gpu.h"

// What one block holds (struct, capacities and caches): gp_block_memory() is the sum over the live blocks (gpencil.c;
// gpencil_undo.c takes the scene's away).
size_t gp_block_bytes(const GpBlock* b);

// dst, just made from src with only point positions changed by an affine map (same strokes and counts), takes a copy of
// src's fill triangles: the map keeps a polygon's triangulation, so G / R / S never ear-clips again. Nothing without
// memory or without a fill in src (dst then makes its own when asked).
void gp_block_keep_fill(GpBlock* dst, const GpBlock* src);

// What an object shows at scene_frame, in draw order (layers bottom to top; per layer its onion ghosts, the farthest
// first, then the shown keyframe): fn per drawing, with ghost_alpha 1 for the shown one. Hidden layers are skipped. False
// as soon as fn says so. Shared by gp_build_object and the viewport's draw lists.
typedef bool (*GpRangeFn)(void* arg, int layer, int ghost_side, float ghost_alpha, struct GpDrawing* d);
bool gp_walk_ranges(const struct GpData* g, int scene_frame, bool ghosts, GpRangeFn fn, void* arg);

// Moves a block build made at point_base 0 to its place: every index and `other` offset (what gp_build_block does; the
// viewport calls it once it knows the entry's place in its chunk, which depends on the build's size).
void gp_build_rebase(GpBuild* b, uint32_t point_base);

// A fill or a line of one stroke in a build's indices (the F12 composites them one by one).
typedef struct GpSpan {
    uint32_t first_index, index_count;
    int range;  // index in GpBuild.ranges (its opacity and tint)
    int stroke; // a serial of the stroke in the build (its fill and its line have the same)
} GpSpan;
// Picking (gpencil_draw.c), shared with Edit Mode (gpencil_edit.c). gp_pick_strokes: gp_pick_px that also says which
// stroke (layer, its keyframe shown, the drawing's index; layer NULL: not wanted; set only when one is within max_px or
// nearly: read them only when the result is >= 0); editable: locked layers are out too. gp_screen_point: an object-space
// point in UI pixels, false behind the eye. gp_screen_box: an object-space box's screen rectangle {x0, y0, x1, y1}, false
// when a corner does not project.
float gp_pick_strokes(const struct Scene* s, const struct Object* o, const struct View3D* v, int scene_frame, float mx,
                      float my, float max_px, bool editable, int* layer, int* frame_index, int* stroke);
bool gp_screen_point(const struct View3D* v, const mat4* mvp, vec3 p, float* x, float* y);
bool gp_screen_box(const struct View3D* v, const mat4* mvp, vec3 lo, vec3 hi, float rect[4]);

// gp_expand_vertex of the four corners of point i at once (the shared work done once): out[c] is vertex 4 * i + c. The
// F12 raster calls it; gp_expand_vertex picks from it.
void gp_expand_point(const struct GpGpuPoint* pts, uint32_t count, int i, const struct GpPush* pc,
                     struct GpVertexOut out[4]);

// gp_build_object with the spans (*spans malloc'd, the caller frees it).
bool gp_build_object_spans(struct Scene* s, int object, int scene_frame, bool ghosts, GpBuild* out, GpSpan** spans,
                           int* span_count);

// The build of the stroke being drawn (GpLiveStroke) with its object's material and the active layer's opacity and
// tint: one range (none while it has no points). False without memory or without the object.
bool gp_build_live(const struct Scene* s, const struct GpLiveStroke* live, GpBuild* out);

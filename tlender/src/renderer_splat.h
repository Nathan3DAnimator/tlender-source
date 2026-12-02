// Gaussian splats in the viewport (sugestão #73): the objects that show splats (Object.show_splats: a mesh of points
// with splat_color, splat_scale and splat_rot, as io_ply.c reads 3DGS files) drawn as alpha-blended Gaussian quads in
// back-to-front order, over and under the meshes by depth (tested, not written).
#pragma once
#include "renderer.h"

typedef struct SplatRenderer SplatRenderer;
struct Scene;
struct View3D;

SplatRenderer* splat_renderer_create(VkCtx* ctx);
void splat_renderer_destroy(SplatRenderer* sr, VkCtx* ctx);
// Before the render pass (renderer_prepare): the splats of every object in one device buffer, uploaded when an object,
// its points or their attributes change. Returns how many there are.
uint32_t splat_renderer_prepare(SplatRenderer* sr, Renderer* r, VkCtx* ctx, const struct Scene* s);
// In the view's pass: sorted for this view (again when it moved) and drawn. slot: the view's slot (one order per view).
void splat_renderer_draw(SplatRenderer* sr, VkCtx* ctx, VkCommandBuffer cmd, const struct View3D* v, int slot);
// The back-to-front order of n centers (xyz each) seen from eye along fwd: a 16-bit counting sort of the depths (also
// the tests'). tmp: n uint16 of scratch; out: n indices.
void splat_sort(const float* centers, uint32_t n, vec3 eye, vec3 fwd, uint16_t* tmp, uint32_t* out);
// One splat's record as drawn: center + opacity and the three scaled axes in world space with the color (16 floats),
// from its object's matrix, its point, rotation (w x y z), scales and color.
void splat_record(mat4 world, vec3 p, const float* rot, const float* scale, float size, const float* rgba, float* out16);

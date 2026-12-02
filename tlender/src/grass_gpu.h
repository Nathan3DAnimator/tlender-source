// Grass fields in the viewport (grass.h): each field's roots, parameters, wind and trampled grid in GPU memory, and
// per view a plan (the tiles in the frustum, how much of each one and with how many segments) drawn as one multi-draw
// indirect of triangle strips made by shaders/grass.vert. Also into the Solid shadow's map (the blades cast shadows).
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <vulkan/vulkan.h>

#include "math3d.h"

struct VkCtx;
struct Scene;
struct View3D;

typedef struct GrassGpu GrassGpu;

// main_pass: the renderer's render pass; view_layout: its set 0 (view.glsl). NULL without memory or pipelines.
GrassGpu* grass_gpu_create(struct VkCtx* ctx, VkRenderPass main_pass, VkDescriptorSetLayout view_layout);
void grass_gpu_destroy(GrassGpu* g, struct VkCtx* ctx);
// Before the render pass: the uploads of what changed (roots, the frame's parameters and grids).
void grass_gpu_prepare(GrassGpu* g, struct VkCtx* ctx, VkCommandBuffer cmd, struct Scene* s);
// The fields in a view (set 0, the view block, already bound with a compatible layout).
void grass_gpu_draw(GrassGpu* g, struct VkCtx* ctx, VkCommandBuffer cmd, struct Scene* s, const struct View3D* v);
// Into the shadow map (shadow_pass: its render pass, viewproj: the light's): the blades the view sees.
void grass_gpu_draw_shadow(GrassGpu* g, struct VkCtx* ctx, VkCommandBuffer cmd, struct Scene* s, const struct View3D* v,
                           VkRenderPass shadow_pass, mat4 viewproj);
// The last frame's numbers (every view): blades and triangles drawn, draws, the CPU time of the plans (ms).
void grass_gpu_stats(const GrassGpu* g, double* blades, double* tris, int* draws, double* ms);

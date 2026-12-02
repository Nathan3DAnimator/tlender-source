// The deformable terrain's part of the viewport (granular_draw.c): the solver on the renderer's device and the loose
// grains drawn over the solid meshes. renderer.c calls these three.
#pragma once
#include <vulkan/vulkan.h>

#include "vkctx.h"

struct Scene;
struct View3D;

void granular_draw_init(VkCtx* ctx);    // renderer_init: attaches the GPU solver, the grains' pipeline
void granular_draw_destroy(VkCtx* ctx); // renderer_shutdown (device idle)
void granular_draw(VkCtx* ctx, VkCommandBuffer cmd, struct Scene* s, const struct View3D* v); // inside the render pass

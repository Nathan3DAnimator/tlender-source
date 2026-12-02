// The rain in the viewport (rain.h): the drops, splashes and drips drawn on the GPU from a hash (shaders/rain.vert).
#pragma once
#include <vulkan/vulkan.h>

struct VkCtx;
struct Scene;
struct View3D;
struct RainSettings;

typedef struct RainGpu RainGpu;

RainGpu* rain_gpu_create(struct VkCtx* ctx, VkRenderPass main_pass);
void rain_gpu_destroy(RainGpu* g, struct VkCtx* ctx);
// Before the render pass: the height map and the drips when the scene's map changed.
void rain_gpu_prepare(RainGpu* g, struct VkCtx* ctx, VkCommandBuffer cmd, struct Scene* s);
// Inside the render pass, after the surfaces (depth tested against them). viewport_h: the view's height in pixels.
void rain_gpu_draw(RainGpu* g, struct VkCtx* ctx, VkCommandBuffer cmd, struct Scene* s, const struct View3D* v, float viewport_h);
void rain_gpu_stats(const RainGpu* g, int* drops, int* drips);



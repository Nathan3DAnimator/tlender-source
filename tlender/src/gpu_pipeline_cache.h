// The viewport's pipeline cache (renderer.c keeps it on disk as viewport_pipelines.bin), shared with the GPU modules
// that make their pipelines at start-up (skinning, particles, liquids, terrain, hair, texture paint): without it their
// compute pipelines compiled cold at every start, many seconds on a phone (bug #138). VK_NULL_HANDLE until the renderer
// sets it (the tests and the command line: no cache, as before). A Vulkan pipeline cache is internally synchronized, so
// any thread may compile through it.
#pragma once
#include <vulkan/vulkan.h>

void gpu_pipeline_cache_set(VkPipelineCache cache);
VkPipelineCache gpu_pipeline_cache(void);

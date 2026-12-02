// The live Texture Graph outputs ("texgraph:<graph>/<output>" images, texgraph.h) made on the GPU (texgraph_gpu.h):
// installed by the app when the device is ok (and by the tests). Then
// - the image cache's first load of an output evaluates it on the GPU (read back once: the cache's texels);
// - texgraph_live_refresh hands a changed graph to the GPU: its cached outputs are evaluated (only the nodes whose
//   hash changed) and packed on the GPU, and their entries get image_cache_gpu_touch (no reload, no new revision);
// - the GPU renderers copy the packed texels buffer to buffer (image_gpu_source); everything else reads them back on
//   demand (image_texels / image_kernel_texels: the CPU path tracer, F12, the Solid viewport's textures).
// TLENDER_TEXGRAPH_GPU=0 keeps the CPU's way.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <vulkan/vulkan.h>

struct TexGraphGpu;

bool texgraph_live_gpu_install(VkPhysicalDevice gpu, VkDevice device, VkQueue queue, uint32_t family);
void texgraph_live_gpu_shutdown(void); // before the device goes
struct TexGraphGpu* texgraph_live_gpu(void); // NULL when not installed
// The last live evaluation on the GPU: graphs done, its GPU and CPU times (ms), nodes redone.
typedef struct TexGraphLiveGpuStats {
    int graphs, nodes_run, nodes_cpu, touched, reloaded, failed;
    double gpu_ms, cpu_ms;
} TexGraphLiveGpuStats;
void texgraph_live_gpu_stats(TexGraphLiveGpuStats* out);

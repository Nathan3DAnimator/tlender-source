#include "gpu_pipeline_cache.h"

static VkPipelineCache g_cache;

void gpu_pipeline_cache_set(VkPipelineCache cache) { g_cache = cache; }
VkPipelineCache gpu_pipeline_cache(void) { return g_cache; }

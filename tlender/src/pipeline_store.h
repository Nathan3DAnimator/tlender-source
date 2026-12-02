// The GPU kernels kept once: one driver cache (VkPipelineCache) per pipeline, in a file named by what the pipeline is.
//
// Before, every kernel went into one cache file per engine (gpu_pipelines.bin, rt_pipelines.bin): it only grew (225 MB
// after a few updates), was read whole at every start and written whole after each kernel compiled. Now the key of a
// pipeline is a hash of its SPIR-V (the module the driver gets, after the specialization: spirv_spec.h), its
// specialization data and the GPU and driver (vendor, device, driver version, pipelineCacheUUID): after an update of
// Tlender only the pipelines whose SPIR-V changed compile again; after a driver update every key changes and the warm-up
// compiles them again in the background. Files live next to the specialized modules ("<config>/kernels/<key>.pc"); the
// ones not used for longest go first when the folder grows past its budget.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <vulkan/vulkan.h>

typedef struct PipeStore {
    VkPipelineCache cache; // VK_NULL_HANDLE without a folder (the caller uses its own cache)
    char path[1200];
    bool had_file;         // the file was there and valid for this GPU and driver
} PipeStore;

uint64_t pipe_store_key(VkPhysicalDevice gpu, const uint32_t* code, size_t code_size, const void* extra, size_t extra_size);
// Opens the pipeline's cache (from its file when there is one). dir NULL or "": nothing (ps->cache stays null).
void pipe_store_open(PipeStore* ps, VkDevice dev, VkPhysicalDevice gpu, const char* dir, uint64_t key);
// After the pipeline was created: writes the file when the driver compiled it (no file, or a slow create despite it),
// marks it used otherwise; then destroys the cache.
void pipe_store_close(PipeStore* ps, VkDevice dev, bool created, double seconds);
// The folder's budget: past it (bytes of .pc and .spv files), the files used longest ago go. Once per run.
void pipe_store_prune(const char* dir, int64_t budget_bytes);

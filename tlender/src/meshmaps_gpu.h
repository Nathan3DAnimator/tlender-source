// The occlusion / thickness rays of the mesh maps on the GPU (meshmaps_gpu.c), for meshmaps.c.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct MmGpu MmGpu;

typedef struct MmGpuParams {
    uint32_t rays, aa2, flags; // flags: 1 AO + bent normal, 2 thickness
    float ao_dist, thick_dist, eps;
} MmGpuParams;

// The bake's own headless device with ray queries (made on the first call). False without one.
bool mmgpu_available(void);
// The occluders (9 floats per triangle, world) and room for max_samples records. Takes the device until mmgpu_free
// (other bakes wait). NULL without a device or memory.
MmGpu* mmgpu_create(const float* tri, uint32_t ntri, size_t max_samples);
float* mmgpu_input(MmGpu* g);         // 12 floats per sample (written by the caller)
const float* mmgpu_output(MmGpu* g);  // 8 floats per sample (after mmgpu_trace)
size_t mmgpu_capacity(const MmGpu* g);
bool mmgpu_trace(MmGpu* g, size_t count, const MmGpuParams* p);
void mmgpu_free(MmGpu* g);

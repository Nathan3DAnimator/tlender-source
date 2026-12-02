// The liquid solver's GPU device (liquid_gpu.c): made by the renderer on the app's device (or by the tests on a headless
// one) and handed to the simulation with liquid_set_gpu (liquid.h).
#pragma once
#include <stdbool.h>
#include <vulkan/vulkan.h>

#include "liquid.h"

// The pipelines and the per-domain state; never NULL without memory, liquid_gpu_ok tells whether it works.
LiquidGpu* liquid_gpu_create(VkPhysicalDevice gpu, VkDevice device, VkQueue queue, uint32_t family);
void liquid_gpu_destroy(LiquidGpu* d); // waits for the device
bool liquid_gpu_ok(const LiquidGpu* d);
const char* liquid_gpu_error(const LiquidGpu* d);
double liquid_gpu_last_ms(const LiquidGpu* d); // the last frame's step (wall clock, ms)
// Timestamps after every pass, summed by pass (benchmarks): on, then print the table.
void liquid_gpu_profile(LiquidGpu* d, bool on);
void liquid_gpu_profile_print(const LiquidGpu* d);

// The gas solver on the GPU (shaders/smoke.comp): the same steps as smoke_solver.c on 3D images, one domain per
// SmokeGpuGrid. A frame is recorded into the grid's own command buffer and submitted with its fence (asynchronous: the
// UI goes on while it runs); the next frame, or a collect, waits for it and reads back the frame's packed render data
// (the occupied 8^3 bricks as half floats). The renderer samples the live scalar image directly (smoke_gpu_display).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <vulkan/vulkan.h>

#include "smoke.h"

// The render data of a frame: the occupied bricks of 8^3 cells, half floats (density, temperature | fuel, flame).
typedef struct SmokePacked {
    int count;              // bricks
    int32_t* origin;        // 3 per brick: its first cell in the virtual grid (multiples of 8)
    uint32_t* data;         // SMOKE_BRICK_WORDS per brick: per cell (x fastest) 2 words of half pairs
    bool any;               // something above the threshold
    int lo[3], hi[3];       // the occupied cells (virtual grid), when any
    float max_speed;        // m/s (the GPU's max face speed; the CPU's)
} SmokePacked;
#define SMOKE_BRICK_WORDS 1024

void smoke_packed_free(SmokePacked* p);
size_t smoke_packed_bytes(const SmokePacked* p);
bool smoke_packed_copy(SmokePacked* dst, const SmokePacked* src);
// From a CPU grid (the same bricks the GPU packs).
bool smoke_grid_pack(const SmokeGrid* g, float threshold, SmokePacked* out);
// A brick's cell value (4 floats).
void smoke_packed_cell(const SmokePacked* p, int brick, int cell, float out[4]);
// As sparse grids ("density", "temperature", "fuel", "flame"), index -> space by index_to_space.
bool smoke_packed_to_volume(const SmokePacked* p, mat4 index_to_space, struct VolumeGridSet* out);
// From sparse grids (a baked frame read back): the bricks of the cells where any of the four grids is active.
bool smoke_packed_from_volume(const struct VolumeGridSet* set, SmokePacked* out);

typedef struct SmokeGpu SmokeGpu;
typedef struct SmokeGpuGrid SmokeGpuGrid;

SmokeGpu* smoke_gpu_create(VkPhysicalDevice gpu, VkDevice device, VkQueue queue, uint32_t family, char* err, int cap);
void smoke_gpu_destroy(SmokeGpu* s); // waits for the device
// The context the simulations use (the app's renderer device, the tests' headless one); NULL: CPU only.
void smoke_gpu_set_default(SmokeGpu* s);
SmokeGpu* smoke_gpu_default(void); // made by the factory on the first call when one is set (not at startup: ~0.2 s)
// Who makes the default context the first time it is asked for (the app's volume view). NULL clears it.
void smoke_gpu_set_default_factory(SmokeGpu* (*make)(void* user), void* user);

SmokeGpuGrid* smoke_gpu_grid_create(SmokeGpu* s, const int vres[3], float h, vec3 lo, bool vel32);
void smoke_gpu_grid_destroy(SmokeGpu* s, SmokeGpuGrid* g); // freed after its work is done
// The grid's box now (as the last submitted frame left it).
void smoke_gpu_grid_box(const SmokeGpuGrid* g, int box_lo[3], int n[3]);
bool smoke_gpu_grid_vel32(const SmokeGpuGrid* g);
// One frame: nsteps substeps (each its own SmokeStepInput: dt, time, emitters...), with the box moved / resized to
// box_lo / n first (keeping what overlaps). Waits for the grid's previous frame (collect it before if you need it).
// reset: the state cleared first (a new simulation). Submitted, not waited.
bool smoke_gpu_frame(SmokeGpu* s, SmokeGpuGrid* g, const SmokeDomain* d, const SmokeStepInput* steps, int nsteps,
                     const int box_lo[3], const int n[3], bool reset, const float* phys_world, int phys_count);
// Waits for the last frame (if any is pending) and reads its packed render data back. False when nothing was pending.
// S2: the colliders of the next frames as signed distance grids made on the GPU (sdf_gpu.h's set buffer, sampled in
// world space; VK_NULL_HANDLE: none), bound by the next smoke_gpu_frame. smoke_gpu_wait waits for the frame in
// flight without collecting it (before the set's buffer is written again).
void smoke_gpu_grid_set_sdf(SmokeGpu* s, SmokeGpuGrid* g, VkBuffer set);
void smoke_gpu_wait(SmokeGpu* s, SmokeGpuGrid* g);
bool smoke_gpu_collect(SmokeGpu* s, SmokeGpuGrid* g, SmokePacked* out);
bool smoke_gpu_pending(const SmokeGpuGrid* g);
// The submitted frame has finished on the GPU (a collect would not wait).
bool smoke_gpu_frame_done(const SmokeGpu* s, const SmokeGpuGrid* g);
// Measured GPU time of the last collected frame (ms), 0 without timestamps.
double smoke_gpu_last_ms(const SmokeGpuGrid* g);
// Reads the whole state back into a CPU grid of the same box (tests: CPU x GPU, the divergence). Blocking.
bool smoke_gpu_read_state(SmokeGpu* s, SmokeGpuGrid* g, SmokeGrid* out);
// Blocking: the max |div u - S| after the last step (1/s) and the max face speed, on the GPU.
bool smoke_gpu_divergence(SmokeGpu* s, SmokeGpuGrid* g, float* div, float* max_speed);
// The renderer's view of the live scalars: the current image (density, temperature, fuel, flame; GENERAL layout,
// written by compute), its box. False before the first frame.
bool smoke_gpu_display(const SmokeGpuGrid* g, VkImageView* scal, int box_lo[3], int n[3], uint64_t* serial);
size_t smoke_gpu_grid_memory(const SmokeGpuGrid* g);

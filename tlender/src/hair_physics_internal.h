// The realistic hair solver (hair_physics.c, the CPU reference) and its GPU side (hair_physics_gpu.c): the state they
// share. The kernel is hair_sim_kernel.h.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <vulkan/vulkan.h>

#include "hair_dynamics.h"
#include "kernel/kernel_compat.h"
#include "hair_sim_kernel_layout.h"

typedef struct HpGpu HpGpu;

typedef struct HpState {
    uint32_t n, curves;
    uint32_t* start;    // curves + 1
    float* pos;         // 4 per point (xyz, 0): the current positions (world)
    float* prev;        // 4 per point: the previous ones (Verlet)
    float* rest;        // HSR_SIZE per point
    float* tgt;         // HST_SIZE per point: the frame's targets
    float* root;        // 8 per curve: the root frames
    vec3* p3;           // the positions as vec3 (HairSolver.points)
    float par[HSP_SIZE];
    float grid_cell;    // the hair-hair grid's cell, fixed at the reset (the rest densities are in its cells)
    // The CPU path's grid and field
    int32_t* grid;
    size_t grid_cap;    // ints
    uint32_t* sdfu;
    float* sdf;
    size_t sdf_cap;     // voxels
    size_t sdfu_cap;    // two per voxel
    // The surface and the physics world of the frame (pointers into the caller's data, valid during a frame)
    const vec3* verts;
    uint32_t vert_count;
    const uint32_t* tris;
    uint32_t tri_count;
    uint64_t surf_key, surf_topo;
    const float* phys;
    int phys_count;
    uint64_t phys_key;
    HpGpu* gpu;         // NULL: the CPU
    bool gpu_failed;    // the GPU could not run it: the CPU from then on
    bool upload_state;  // the positions changed on the CPU (reset, cache): the GPU takes them before its next frame
    bool upload_rest;   // the rest data changed
    double last_ms;     // the last frame's time
    bool last_gpu;      // where it ran
} HpState;

// The GPU side (hair_physics_gpu.c): NULL when no device is attached or it failed.
HpGpu* hp_gpu_create(const HpState* st);
void hp_gpu_destroy(HpGpu* g);
// One frame of `substeps` on the GPU, the positions read back into st->pos / prev. False on failure (the CPU then).
bool hp_gpu_frame(HpGpu* g, HpState* st, int substeps, bool sdf, bool grid);
bool hp_gpu_available(void);
// S2: the colliders of the next frames as signed distance grids made on the GPU (VK_NULL_HANDLE: none)
void hp_gpu_set_colliders(VkBuffer set);
bool hp_gpu_has_colliders(void);
bool hp_gpu_current(const HpGpu* g); // made on the device attached now

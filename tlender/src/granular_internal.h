// The GranularDomain's insides, shared by granular.c (columns, tiles, frames), granular_mpm.c (the CPU solver) and
// granular_gpu.c (the GPU solver).
#pragma once
#include "granular.h"

// the world buffer accessors of the kernel on the CPU
#define GK_ARG const float* gk
#define gkw(g, i) ((g)[(i)])
#include "kernel/granular_kernel.h"

typedef struct GranularGpuDomain GranularGpuDomain;

// The sparse grid of the CPU solver: open addressing on block keys, a slot per block
typedef struct GranularGridCpu {
    uint32_t* keys;      // cap
    int32_t* slot_of;    // cap: the block's slot
    uint32_t* slot_key;  // slots: the block's key
    int32_t* nodes;      // slots * 64 * 4: mass, momentum xyz (fixed point); velocities (float bits) after the update
    int cap;             // hash capacity (power of two)
    int slot_cap;
    volatile int32_t slots;
    bool full;
    int64_t* fb_part;       // feedback sums per update job (GK_FB_MAX * GK_FB_SUMS each), added after the pass
    int fb_part_cap;
} GranularGridCpu;

struct GranularDomain {
    // columns
    int nx, ny;
    float cell, spacing, hp; // column size, grain spacing (cell / 2), height of one deposited grain (cell / 8)
    vec3 origin;             // corner of column (0, 0); z: the grid's bottom (node origin)
    float* rest;
    float* bed;              // the static part
    float* height;           // the surface
    float* dens;             // density ratio of the column's top layer (compacted snow > 1)
    float* elastic;          // trails: height that springs back once nothing presses
    float* contact;          // trails / wake: the colliders' lowest point over each column this frame (scratch)
    uint8_t* attrs;          // 4 per column
    // tiles of GRAN_TILE x GRAN_TILE columns
    int tx, ty;
    uint8_t* tile_active;
    uint16_t* tile_calm;     // frames in a row below the settle speed
    uint8_t* tile_dirty;     // heights changed this frame
    uint8_t* tile_touch;     // a collider reaches it this frame
    uint8_t* tile_settle;    // settling now (its particles go back to the columns)
    float* tile_speed;       // the fastest particle of the tile (last frame)
    // particles (GKP_FLOATS each). Without on_gpu: all of them. With on_gpu the GPU holds gpu_count particles and
    // p[0..count) are new ones spawned on the CPU, appended by the next GPU step.
    float* p;
    int count, cap;
    bool on_gpu;
    int gpu_count;
    bool cpu_dirty;          // unused by the solvers; kept for the scene side (the state changed by hand)
    // a read-only copy of every particle while the GPU holds them (gd_particles: the cache's checkpoints, tests);
    // valid until the state changes
    float* mirror;
    int mirror_cap;
    bool mirror_valid;
    // per column from the particles of the last frame (fixed point: grains, volume * 4096)
    int32_t* col_n;
    int32_t* col_vol;
    uint32_t* col_top;       // the highest particle of each column (gk_ordered; 0: none)
    // settings
    GranularSettings gs;
    GranularModel model;
    int mode;
    vec3 gravity;
    bool use_gpu;
    float zmin;              // the grid's bottom = origin.z
    // colliders and fields of the next frame
    const GranularCollider* col[GRAN_MAX_COLLIDERS];
    mat4 col_inv[GRAN_MAX_COLLIDERS]; // world -> local at the frame's end
    bool col_moving[GRAN_MAX_COLLIDERS];
    int ncol;
    float* field;
    int fnx, fny, fnz;
    vec3 forigin;
    float fcell;
    // the frame's world buffer (GKW_*)
    float* world;
    int world_count, world_cap;
    GranularGridCpu grid;
    GranularGpuDomain* gpu;
    // the visible grains of the last frame: x y z size
    float* grains;
    int grain_count, grain_cap;
    uint32_t frames;         // frames stepped (randomness of the spawn)
    uint32_t next_seed;
    // two-way coupling of the last frame: the sums of each feedback slot (GK_FB_*) and its object
    int64_t fb[GK_FB_MAX][GK_FB_SUMS];
    int fb_object[GK_FB_MAX];
    int fb_count;
    float fb_frame_dt;
    // the splashes (S4): ballistic grains thrown by an impact in the trails mode (8 floats each: x y z, volume, v xyz,
    // radius), put back into the columns where they land; and the heights before the spike limit (scratch)
    float* sp;
    int sp_count, sp_cap;
    float* raw_height;
};

// granular_mpm.c: the substeps on the CPU
void gmpm_cpu_substeps(GranularDomain* d, int substeps, float dt, GranularStepStats* st);
void gmpm_cpu_free(GranularGridCpu* g);
// granular.c: the world buffer for the frame (header, bed, colliders, fields)
bool gd_build_world(GranularDomain* d, float frame_dt);
// granular_gpu.c
bool ggpu_step(GranularDomain* d, int substeps, float dt, GranularStepStats* st);
bool ggpu_finish_frame(GranularDomain* d, const uint8_t* settle_tiles); // remove settled, visible grains
bool ggpu_download(GranularDomain* d);                                 // the particles back to d->p
bool ggpu_read(GranularDomain* d, float* out);                         // a copy of the GPU particles, state kept
void ggpu_domain_free(GranularGpuDomain* g);
// the particles' per column / per tile reduction on the CPU (the GPU does its own)
void gd_reduce_cpu(GranularDomain* d);
bool gd_reserve(GranularDomain* d, int count);

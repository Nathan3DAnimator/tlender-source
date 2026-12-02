// Volume objects in the renders (render.c): their grids packed into kfloats as brick maps (kernel/kernel_grid.h) and the
// box each one is entered through (12 triangles of its material, inside its active voxels).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "math3d.h"

struct Scene;

// The kernel's attribute id of a grid name (KGRID_ID_* for the standard ones, a hash with the top bit set otherwise).
int kgrid_name_id(const char* name);

typedef struct RenderVolumeObject {
    int object;
    vec3 lo, hi;        // the box in the object's space (the active voxels, a little margin)
    int first_grid, grid_count;
    float voxel;        // the smallest voxel (world, m): the ray marching step
} RenderVolumeObject;

typedef struct RenderVolumes {
    RenderVolumeObject* obj;
    int count;
    float* data;        // the grid records, tables and bricks, relative to their own start (offsets fixed on emit)
    uint32_t floats;
    int grids;          // records at the start of data
    float min_voxel;    // over every grid (world, m), 0 without grids
} RenderVolumes;

// Gathers the grids of every rendered volume object at the scene's frame. False without memory.
// motion_seconds (S35, motion blur of volumes): the box of a volume with a "velocity" grid grows by its fastest voxel
// times this, so the gas the shutter sees outside the frame's box is inside it (0: the frame's box).
bool render_volumes_build(struct Scene* s, RenderVolumes* out, float motion_seconds);
// Writes data at kfloats offset `at` (the records' table / data offsets become absolute).
void render_volumes_emit(const RenderVolumes* rv, float* f, uint32_t at);
void render_volumes_free(RenderVolumes* rv);
// The box of a volume object for the renders (rv's), as 12 triangles: their world corners (36 vec3).
void render_volume_box(const RenderVolumeObject* v, mat4 model, vec3 out[36]);

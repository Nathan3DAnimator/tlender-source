// Colliders as signed distance grids made on the GPU (S2 of the plan): the triangles of a mesh whose vertices are
// already in a GPU buffer (the GPU skinning's positions, skin_gpu_positions) become a grid of (velocity, distance) per
// cell in world space, without the deformed mesh ever coming to the CPU (shaders/sdf_build.comp). A frame's colliders
// share one buffer (SdfSet) that every solver binds as is and samples with shaders/sdf_sample.glsl; the same layout
// read back is sampled on the CPU by sdf_buffer_sample (tests, and the solvers' CPU side).
//
// The set's buffer (floats):
//   [0] colliders (int bits)   [1] serial (int bits)
//   [SDF_HDR + c * SDF_COL_STRIDE ...] collider c:
//     +0..2 world position of the center of cell (0, 0, 0)   +3 cell size (m)
//     +4..6 nx, ny, nz (int bits)   +7 index of the cells' first float (int bits)
//     +8 band (m: the distances are exact up to it, +-band beyond)   +9 friction   +10 object (int bits)
//     +11 shell thickness of the rows an open mesh leaves without an inside
//     +12 kind (int bits): SDF_KIND_COLLIDER or SDF_KIND_TARGET (a shape the simulation is driven to, S29)
//     +16..27 local -> world (3 rows of 4)   +28..39 the last frame's
//   cells: 4 floats each (velocity x, y, z in m/s, distance in m: < 0 inside), index x + nx (y + ny z)
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <vulkan/vulkan.h>

#include "math3d.h"

#define SDF_MAX_COLLIDERS 8
#define SDF_HDR 16
#define SDF_COL_STRIDE 48
#define SDF_HEADER_FLOATS (SDF_HDR + SDF_COL_STRIDE * SDF_MAX_COLLIDERS)
#define SDF_MAX_TRIS (1u << 20)       // the triangle's index shares 32 bits with its distance (sdf_build.comp)
#define SDF_MAX_CELLS (160 * 160 * 160) // per collider
#define SDF_KIND_COLLIDER 0
#define SDF_KIND_TARGET 1

typedef struct SdfGridDesc {
    vec3 lo;         // world position of the center of cell (0, 0, 0)
    float cell;
    int dim[3];
    float band;      // m
    float friction;
    float thickness; // m: open meshes (0: they do not collide where their rows do not close)
    int object;      // the scene's object (-1)
    int kind;        // SDF_KIND_*
    bool spread;     // the distances beyond the band are filled in too (approximate; costs more): shape targets
} SdfGridDesc;

// A grid around the box lo..hi (world) with a margin of `band_cells` cells: cells of `cell` m, made larger until no
// axis has more than max_axis cells and the grid no more than SDF_MAX_CELLS.
void sdf_grid_fit(vec3 lo, vec3 hi, float cell, int max_axis, int band_cells, SdfGridDesc* g);

typedef struct SdfDevice SdfDevice;
// The pipeline on an existing device (the app's: the one the solvers and the skinning run on). NULL when it can't.
SdfDevice* sdf_device_create(VkPhysicalDevice gpu, VkDevice device, VkQueue queue, uint32_t family);
void sdf_device_destroy(SdfDevice* d); // waits for the device

// One collider's triangles (3 vertex indices each) and its vertices of the last frame (for the velocity).
typedef struct SdfMesh SdfMesh;
SdfMesh* sdf_mesh_create(SdfDevice* d, const uint32_t* tris, uint32_t ntris, uint32_t nverts);
void sdf_mesh_free(SdfDevice* d, SdfMesh* m);
void sdf_mesh_reset(SdfMesh* m); // the next frame has no velocity (a jump in time)
// A mesh that does not deform: key says what its vertices are (0: unknown, always rebuilt). When a record finds the
// same key, grid, matrix and place in the set as the mesh's last one, the grid in the buffer is kept as it is.
void sdf_mesh_set_static(SdfMesh* m, uint64_t key);

// Vertices that do not come from the GPU skinning (a rigid object: uploaded once, only its matrix changes; a mesh
// deformed on the CPU: uploaded each frame) in a buffer sdf_set_record takes.
typedef struct SdfPoints SdfPoints;
SdfPoints* sdf_points_create(SdfDevice* d, const vec3* p, uint32_t n);
void sdf_points_update(SdfPoints* pts, const vec3* p); // the same count; nothing may be reading them on the GPU
VkBuffer sdf_points_buffer(const SdfPoints* pts);
void sdf_points_free(SdfDevice* d, SdfPoints* pts);

typedef struct SdfSet SdfSet;
SdfSet* sdf_set_create(SdfDevice* d);
void sdf_set_free(SdfDevice* d, SdfSet* s);
// The grids of this frame's colliders (n <= SDF_MAX_COLLIDERS): the buffers grow here, before anything is recorded
// (a growth waits for the device and changes sdf_set_buffer: sdf_set_serial tells). False without memory.
bool sdf_set_layout(SdfDevice* d, SdfSet* s, const SdfGridDesc* g, int n);
// Records collider i: its grid from `positions` (3 floats per vertex in the mesh's local space, e.g.
// skin_gpu_positions) moved by to_world (3 rows of 4); dt (s) since the mesh's last record gives the velocities.
void sdf_set_record(SdfDevice* d, SdfSet* s, VkCommandBuffer cmd, int i, SdfMesh* m, VkBuffer positions,
                    const float to_world[12], float dt);
// After the last collider: the buffer is ready for the compute shaders recorded after this in cmd (or later).
void sdf_set_finish(SdfDevice* d, SdfSet* s, VkCommandBuffer cmd);
VkBuffer sdf_set_buffer(const SdfSet* s);
VkDeviceSize sdf_set_bytes(const SdfSet* s);
uint64_t sdf_set_serial(const SdfSet* s); // changes when the buffer is another one
int sdf_set_count(const SdfSet* s);
const SdfGridDesc* sdf_set_grid(const SdfSet* s, int i);
// An empty set (no colliders) to bind when there is nothing: the samplers return "far".
bool sdf_set_clear(SdfDevice* d, SdfSet* s);

// The set written into the solid grids of a staggered solver on the GPU (shaders/sdf_stamp.comp; the liquid's layout:
// one index per node i + sx (j + sy k), a cell and its three lower faces): src's bit 0 is set in the cells whose
// center is inside a collider, sphi takes the smaller distance, svel's xyz take the surface's velocity on the faces
// of those cells. The grid is world aligned: the center of cell (i, j, k) is origin + (i + 0.5, j + 0.5, k + 0.5) h.
typedef struct SdfStampGrid {
    VkBuffer src, sphi, svel; // uint, float, vec4 per node
    int nx, ny, nz;           // cells
    int sx, sy;               // node strides
    int nodes;
    vec3 origin;
    float h;
} SdfStampGrid;
typedef struct SdfStamp SdfStamp;
SdfStamp* sdf_stamp_create(SdfDevice* d);
void sdf_stamp_free(SdfDevice* d, SdfStamp* st);
// Records the pass into cmd (the grids' uploads before it must be visible to compute shaders; a barrier follows).
// Nothing recorded with this stamp may still be running.
void sdf_stamp_record(SdfDevice* d, SdfStamp* st, VkCommandBuffer cmd, const SdfSet* set, const SdfStampGrid* g);

// Runs fn(cmd, user) in a command buffer of the device, submits and waits; the GPU time of the commands (timestamp
// queries, ms) in *gpu_ms when given.
bool sdf_device_run(SdfDevice* d, void (*fn)(VkCommandBuffer cmd, void* user), void* user, double* gpu_ms);
// The whole buffer read back (malloc'd: sdf_set_bytes / 4 floats). Waits for the device.
float* sdf_set_read(SdfDevice* d, SdfSet* s);

// The layout sampled on the CPU, the same math as sdf_sample.glsl: the smallest distance over the colliders whose
// grid holds p (trilinear), the velocity there, the gradient (unit, pointing out) and the collider; false outside
// every grid (*dist is then a large number).
bool sdf_buffer_sample(const float* set, vec3 p, float* dist, vec3* vel, vec3* normal, int* collider);
// The same over the grids of a kind (sdf_buffer_sample: the colliders).
bool sdf_buffer_sample_kind(const float* set, int kind, vec3 p, float* dist, vec3* vel, vec3* normal, int* collider);

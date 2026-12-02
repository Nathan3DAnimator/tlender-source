// The scene's colliders as GPU signed distance grids for the solvers (S2 of the plan; sdf_gpu.h makes the grids).
// A solver instance keeps a SimColClient and, each frame, gives it the objects it collides with: a mesh deformed only
// by an Armature modifier is skinned on the GPU here (skin.h: only the bone matrices are uploaded, the deformed mesh
// is never computed on the CPU); a rigid mesh uploads its vertices once and then only its matrix; anything else (other
// modifiers, shape keys, Preserve Volume, Muscles & Fat) uploads the vertices the CPU deformed. The result is one
// buffer (SdfSet) the solver's compute shaders sample.
//
// Off by default: Scene.sim_gpu_colliders turns it on (Physics > Simulations of the scene); the solvers keep their
// CPU colliders otherwise, and for what the grids do not cover.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <vulkan/vulkan.h>

#include "sdf_gpu.h"

struct Scene;

// The device the solvers run on (the renderer attaches it at startup, the tests theirs).
bool simcol_attach(VkPhysicalDevice gpu, VkDevice device, VkQueue queue, uint32_t family);
void simcol_detach(void);
bool simcol_available(void);
SdfDevice* simcol_device(void);
// The scene asks for GPU colliders and the device can make them.
bool simcol_enabled(const struct Scene* s);
// A mesh object the grids can take (triangles within SDF_MAX_TRIS).
bool simcol_object_ok(const struct Scene* s, int object);

typedef struct SimColClient SimColClient;
SimColClient* simcol_client_create(void);
void simcol_client_free(SimColClient* c);

typedef struct SimColObject {
    int object;
    float friction;
    float thickness; // m: where an open mesh has no inside (0: one cell)
    // S29 (the rest zero for a collider): a shape target (SDF_KIND_TARGET) is not a collider (simcol_client_has says
    // no); spread fills the distances beyond the band; with use_box the grid also covers box_lo..box_hi (world), so
    // every point of a domain finds the way to the shape; cell > 0 is this object's own cell size.
    int kind;
    bool spread;
    bool use_box;
    vec3 box_lo, box_hi;
    float cell;
} SimColObject;

// The grids of the objects (at most SDF_MAX_COLLIDERS; the rest are left out and *left_out says how many) for the
// scene as it is evaluated now: cells of about `cell` m, velocities over dt seconds since the last update (reset: no
// velocities, e.g. the simulation's first frame). Submits and waits (nothing of the client may be in use on the GPU).
// NULL when it could not; with no objects the set is empty.
SdfSet* simcol_client_update(SimColClient* c, struct Scene* s, const SimColObject* objects, int n, float cell, float dt, bool reset,
                             int* left_out);
SdfSet* simcol_client_set(const SimColClient* c);       // the last update's
SdfStamp* simcol_client_stamp(SimColClient* c);         // for the solvers that take the set as a stamp (made once)
bool simcol_client_has(const SimColClient* c, int object); // the last update took this object
// The last update: GPU time (ms), wall time of the whole call (ms), and how many colliders came from the GPU skinning
// (their vertices never were on the CPU) / were rigid (only the matrix) / had their vertices uploaded.
typedef struct SimColStats {
    double gpu_ms, wall_ms;
    int skinned, rigid, uploaded;
    int cells;
} SimColStats;
SimColStats simcol_client_stats(const SimColClient* c);
// Totals since the program started (the health panel and the tests).
int simcol_total_updates(void);

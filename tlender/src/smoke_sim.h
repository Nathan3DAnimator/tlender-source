// The smoke simulation in the scene (sim.h's "SMOKE"): every Volume object whose source is a simulation is a domain;
// the emitters and colliders are Object.smoke of the other objects. smoke_sim.c keeps one runtime per domain (by
// VolumeData.uid): the live state (CPU SmokeGrid or GPU SmokeGpuGrid), the frames simulated so far (the render data as
// SmokePacked, under the domain's memory budget), the bake on disk.
//
//   - Playing: one frame simulated per frame of the timeline (substeps inside), cached.
//   - A cached frame is shown from the cache; a jump forward simulates the frames in between (catch_up), a jump back
//     to a frame no longer cached simulates from the start.
//   - A settings change (domain, an emitter's settings, a static emitter moved) outdates the cache: the next
//     evaluation simulates again from the start (the timeline shows the old frames as outdated until then).
//   - Bake: every frame of the range written as OpenVDB files (density, temperature, fuel, flame, half floats by
//     default) and read back from there until Free Bake.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "smoke.h"
#include "sim.h"
#include "smoke_gpu.h"
#include "volume_grid.h"

struct Scene;

void smoke_sim_register(void); // sim_registry.c

// The domain of a volume object: its frame (domain -> world: the object's rotation and translation), its size (m:
// 2 x the object's scale), its virtual grid (resolution, voxel, corner in the domain frame).
void smoke_domain_frame(const struct Scene* s, int object, float frame, mat4* dom_to_world, vec3* size);
void smoke_domain_grid(const SmokeDomain* d, vec3 size, int vres[3], float* h, vec3* lo);
// Virtual cell index -> the object's space (the grids' transform for the render) and -> world (VDB export).
mat4 smoke_index_to_object(const struct Scene* s, int object);
mat4 smoke_index_to_world(const struct Scene* s, int object);

// The grids of the domain at the scene's frame (density, temperature, fuel, flame; object space), NULL when nothing.
const VolumeGridSet* smoke_sim_grids(struct Scene* s, int object);
uint64_t smoke_sim_key(struct Scene* s, int object); // changes when the frame's data change
// The packed data of the scene's frame (the viewport's upload), NULL.
const SmokePacked* smoke_sim_packed(struct Scene* s, int object, uint64_t* key);
// The same without waiting for the GPU: while the frame is still being simulated, the latest frame before it (the
// viewport: the UI never waits for the solver; the key changes when the frame arrives).
const SmokePacked* smoke_sim_packed_nowait(struct Scene* s, int object, uint64_t* key);

// What the viewport draws: the live GPU scalars when the frame is the live state's, else the frame's packed bricks.
typedef struct SmokeDisplay {
    bool gpu;                 // view / box valid
    void* view;               // VkImageView of the scalars (GENERAL layout, written by compute)
    int box_lo[3], n[3];      // the live box (virtual cells)
    const SmokePacked* packed; // !gpu: the frame's bricks
    uint64_t key;             // changes with the content
    int vres[3];
    float h;
    vec3 lo;                  // domain-frame corner of the virtual grid
    mat4 dom_to_object;       // domain frame -> object space (the inverse scale)
    const SmokeDomain* settings;
} SmokeDisplay;
bool smoke_sim_display(struct Scene* s, int object, SmokeDisplay* out);

// The scene's evaluation for one domain (tests; the SimType does all of them).
void smoke_sim_evaluate_domain(struct Scene* s, int object);
void smoke_sim_reset(struct Scene* s, int object);
bool smoke_sim_bake(struct Scene* s, int object, int task_id, char* err, int cap);
void smoke_sim_free_bake(struct Scene* s, int object);
bool smoke_sim_is_baked(struct Scene* s, int object);
// The scene frame's grids as one VDB (world space), for File > Export.
bool smoke_sim_export_vdb(struct Scene* s, int object, const char* path, bool half, char* err, int cap);
// Where disk bakes go (next to the .tlend), "" for the temp folder.
void smoke_sim_set_file_path(const char* path);
void smoke_sim_bake_dir(const struct Scene* s, int object, char* out, int cap);
// Stats of a domain (the Physics panel)
void smoke_sim_domain_stats(struct Scene* s, int object, SimStats* out);
// S2: the last simulated frame's colliders taken as signed distance grids made on the GPU (sim_sdf.h): how many, the
// time of making them (wall clock, and on the GPU). False when the domain has no runtime.
bool smoke_sim_sdf_stats(const struct Scene* s, int object, int* count, double* wall_ms, double* gpu_ms);
// Simulate with the CPU even when a GPU is there (tests)
void smoke_sim_force_cpu(bool on);
// S35: while on, smoke_sim_grids also gives the gas velocity ("velocity", vec3, per second in the object's space) of a
// domain whose live solver state is the frame shown (the renders' motion blur of volumes turns it on around their build).
void smoke_sim_want_velocity(bool on);

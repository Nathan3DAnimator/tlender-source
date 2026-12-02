// GPU skinning of the viewport: the Armature modifier in a compute shader (shaders/skin.comp), like Blender's GPU
// subdivision / skinning. A mesh's influences go to the GPU once per change of its weights (CSR, at most `limit` per
// vertex, renormalized); a frame uploads only the matrices of the bones and B-Bone segments (armature_deform_matrices)
// and the shader writes the render vertices and edge lines the viewport draws, without coming back to the CPU. The
// deformed mesh on the CPU (object_eval_mesh) is computed only when something reads it.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <vulkan/vulkan.h>

#include "mesh.h"
#include "shapekey.h"

#define SKIN_DEFAULT_LIMIT 4  // influences per vertex on the GPU (Preferences: 4, 8 or all)

// --- Tables (CPU, no device) ---

typedef struct SkinInfl {
    uint32_t mat;  // matrix of the table; wb > 0 blends with mat + 1 (a B-Bone's two joints)
    float wa, wb;  // weights divided by the vertex's total
} SkinInfl;

typedef struct SkinTables {
    uint32_t vert_count, infl_count;
    uint32_t* vstart;     // vert_count + 1
    SkinInfl* infl;
    uint32_t over_limit;  // vertices that had more influences than the limit (their smallest were dropped)
} SkinTables;

// The influences of m (mesh_update_influences, B-Bone mapping already done: armature_deform_layout) for the matrix
// table l: the groups that move nothing are left out, at most limit per vertex (0: all) keeping the largest, divided
// by their sum. A vertex whose weights sum to almost nothing keeps no influence (it stays, as on the CPU). l NULL: no
// influences (a mesh deformed by its shape keys only).
bool skin_tables_build(const Mesh* m, const DeformLayout* l, int limit, SkinTables* t);
void skin_tables_free(SkinTables* t);
// Preserve Volume mixed per vertex (I20): every vertex with influences gets one more at the end, whose mat is
// SKIN_INFL_DQ_BLEND and whose wa is blend[v] (how much of the dual quaternion result). False without memory.
#define SKIN_INFL_DQ_BLEND 0xffffffffu
bool skin_tables_add_dq_blend(SkinTables* t, const float* blend);
// The tables applied on the CPU (the shader's math): what the GPU must give, also with a limit.
void skin_tables_deform(const SkinTables* t, const vec3* co, const float (*mats)[12], vec3* out);

// Muscles & Fat (rigphys.h): per vertex a few region entries; a frame gives each region two 3 x 4 matrices (24 floats:
// [m R | jiggle] then [k R | 0]) and the vertex moves by M1 (o, fat) + M2 (a, 0), added after the skinning.
typedef struct SkinTissueEnt {
    uint32_t region;
    float fat;             // weight of the region's jiggle
    float ox, oy, oz;      // the muscle's offset (rest, object space)
    float ax, ay, az;      // the skin slide's offset
} SkinTissueEnt;
typedef struct SkinTissueTables {
    uint32_t vert_count, entry_count, region_count;
    const uint32_t* vstart; // vert_count + 1
    const SkinTissueEnt* e;
} SkinTissueTables;
// The shader's math on the CPU: adds the displacements of the regions to co.
void skin_tissue_apply(const SkinTissueTables* t, const float* regions, vec3* co);

// A reduced surface of the mesh for animating (View3D.anim_proxy): vertex clustering on a grid sized for about
// target_tris triangles; each cell keeps one of its vertices, so the triangles index the mesh's own vertices (drawn
// from the skinned positions, flat shaded by the screen-space derivatives). malloc'd, *count indices (3 per
// triangle); NULL when none is left.
uint32_t* skin_proxy_triangles(const Mesh* m, uint32_t target_tris, uint32_t* count);

// --- Device ---

typedef struct SkinDevice {
    VkPhysicalDevice gpu;
    VkDevice device;
    VkQueue queue;
    uint32_t family;
    VkCommandPool pool;  // static uploads (one-shot, waited)
    VkFence fence;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout layout;
    VkPipeline pipeline;
    VkPhysicalDeviceMemoryProperties mem;
    VkDeviceSize max_storage;  // maxStorageBufferRange: meshes beyond it stay on the CPU
    uint64_t frame;            // frames recorded (deferred destruction)
    struct SkinGpu** dead;     // freed while frames in flight may still use them
    uint64_t* dead_frame;
    int dead_count, dead_cap;
    bool ok;
    char error[128];
} SkinDevice;

// Pipeline and layouts on an existing device; false (with error) when the device can't run it: the caller keeps the
// CPU deformation.
bool skin_device_init(SkinDevice* d, VkPhysicalDevice gpu, VkDevice device, VkQueue queue, uint32_t family);
void skin_device_destroy(SkinDevice* d); // the device must be idle
// Destroys what was freed at least `frames` frames ago (call once per frame, after waiting for that frame's fence).
void skin_device_collect(SkinDevice* d, uint32_t frames);

// --- A skinned mesh ---

typedef struct SkinGpu SkinGpu;

#define SKIN_SLOTS 2 // matrix buffers in flight (TL_FRAMES_IN_FLIGHT)

// Brings the mesh's static buffers (rest positions, tables, faces, loops, edges, the smooth shading's corner fans) up
// to date: built again only when key changes (weights, topology, limit, matrix layout); the upload waits for the GPU.
// g may be NULL (created).
// Returns NULL when it fails (no memory, larger than the device allows).
// shapes (NULL: none): the shape key tables (shapekeys_gpu_tables), applied before the bones each frame with the slot
// weights given to skin_gpu_record. A mesh with shape keys and no armature has empty tables and mat_count 0.
SkinGpu* skin_gpu_sync(SkinDevice* d, SkinGpu* g, const Mesh* m, const SkinTables* t, uint32_t mat_count,
                      const ShapeGpuTables* shapes, uint64_t key);
// The same with the Muscles & Fat tables (NULL: none; their layout must be part of key).
SkinGpu* skin_gpu_sync_ex(SkinDevice* d, SkinGpu* g, const Mesh* m, const SkinTables* t, uint32_t mat_count,
                          const ShapeGpuTables* shapes, const SkinTissueTables* tissue, uint64_t key);
uint64_t skin_gpu_key(const SkinGpu* g);
// Records one skinning into cmd (outside a render pass): the matrices written to the slot's host buffer, then the
// passes (vertices; face and fan normals of a smooth mesh; corners; edges) and a barrier for the vertex input. Faces
// and edges are skipped when not wanted; mats NULL skips the vertices (the positions of the last skinning stay: the
// edge lines alone, written when they start to be shown); shape_w: this frame's shape key slot weights (NULL: none).
void skin_gpu_record(SkinDevice* d, SkinGpu* g, VkCommandBuffer cmd, uint32_t slot, const float (*mats)[12],
                     const float* shape_w, bool faces, bool edges);
// The same with this frame's Muscles & Fat region matrices (24 floats per region; NULL: the tissue is left out).
void skin_gpu_record_ex(SkinDevice* d, SkinGpu* g, VkCommandBuffer cmd, uint32_t slot, const float (*mats)[12],
                        const float* shape_w, const float* tissue, bool faces, bool edges);
bool skin_gpu_has_tissue(const SkinGpu* g);
// Preserve Volume: the matrix table is armature_deform_dq_table's (dual quaternions), with its armature space matrices
// at slot dq_slot (2 * mat_count); 0: plain matrices.
void skin_gpu_set_dq(SkinGpu* g, uint32_t dq_slot);
// ...mixed per vertex with the plain matrices (I20): the table is armature_deform_dq_table_blend's, whose plain
// matrices start at slot lin_slot (2 * mat_count + 2), and the tables carry each vertex's mix
// (skin_tables_add_dq_blend). 0: all dual quaternion.
void skin_gpu_set_dq_blend(SkinGpu* g, uint32_t lin_slot);
// Tests: skin_gpu_run with the tissue matrices.
bool skin_gpu_run_ex(SkinDevice* d, SkinGpu* g, const float (*mats)[12], const float* shape_w, const float* tissue, vec3* pos,
                     MeshVertex* rverts, double* gpu_ms);
VkBuffer skin_gpu_vertices(const SkinGpu* g); // MeshVertex per face corner (the mesh's rverts order)
VkBuffer skin_gpu_lines(const SkinGpu* g);    // 2 line vertices (pos, color) per edge
VkBuffer skin_gpu_positions(const SkinGpu* g); // the skinned vertices (3 floats each; the proxies draw them)
// Releases g (deferred until the frames that may use it are done).
void skin_gpu_free(SkinDevice* d, SkinGpu* g);
// Tests: records, submits and waits for one skinning, then reads the positions and render vertices back.
bool skin_gpu_run(SkinDevice* d, SkinGpu* g, const float (*mats)[12], const float* shape_w, vec3* pos, MeshVertex* rverts,
                  double* gpu_ms);

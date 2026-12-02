// Hair in the viewport: the strands and instances made on the GPU (shaders/hair.comp, the math of hair_gen.h) from
// the children's table and the guides, and drawn from there (lines for the strands, the instanced objects' meshes for
// a scatter). Per hair, the static data (children's records, the surface at rest) goes up once per change; a frame
// uploads only what moved (the guides after sculpting or dynamics, the surface's deformed vertices when it is not
// skinned on the GPU: with the GPU skinning the shader reads the skinned positions directly). The points are made
// again only when one of their inputs changed: a still scene costs only the draw.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <vulkan/vulkan.h>

#include "math3d.h"

struct Renderer;
struct Scene;
struct View3D;
struct VkCtx;
struct Hair;
struct Mesh;
struct EditOverlay;

typedef struct HairGpu HairGpu;

typedef struct HairDevice {
    VkPhysicalDevice gpu;
    VkDevice device;
    VkQueue queue;
    uint32_t family;
    VkCommandPool pool; // one-shot uploads
    VkFence fence;
    VkPhysicalDeviceMemoryProperties mem;
    VkDeviceSize max_storage;
    VkDescriptorSetLayout comp_dsl;
    VkPipelineLayout comp_layout;
    VkPipeline comp;
    // Drawing (hair_device_init_draw): one storage buffer (points or instance matrices) + the mesh push constants
    VkDescriptorSetLayout draw_dsl;
    VkPipelineLayout draw_layout;
    VkPipeline strands, inst;
    HairGpu** items;      // per hair (Hair.gpu_uid), dropped when unused for a while
    int item_count, item_cap;
    HairGpu** dead;
    uint64_t* dead_frame;
    int dead_count, dead_cap;
    uint64_t frame;
    uint32_t next_uid;
    bool ok, draw_ok;
    char error[128];
    // The last frame: points made (strands' points or instances), strands and instances drawn, CPU time of the update
    uint64_t made, drawn_strands, drawn_inst;
    double update_ms;
    // Line vertices written by the CPU each frame (the guides over the strands): a host buffer per frame in flight
    VkBuffer lines[2];
    VkDeviceMemory lines_mem[2];
    void* lines_map[2];
    VkDeviceSize lines_cap[2], lines_used;
    // The Real-Time engine's device (hair_device_init_rt): the hairs by Hair.gpu_uid_rt, the ribbon pipeline
    bool rt;
    VkDescriptorSetLayout rib_dsl;
    VkPipelineLayout rib_layout;
    VkPipeline rib;
} HairDevice;

bool hair_device_init(HairDevice* d, VkPhysicalDevice gpu, VkDevice device, VkQueue queue, uint32_t family);
// The draw pipelines for a render pass (the viewport's); false when they can't be made (no hair drawn).
bool hair_device_init_draw(HairDevice* d, VkRenderPass rp);
void hair_device_destroy(HairDevice* d); // the device must be idle
// Frees what was released `frames` frames ago and the hairs unused for long (call once per frame).
void hair_device_collect(HairDevice* d, uint32_t frames);

// The frame's hair work, recorded outside the render pass after the skinning (renderer_prepare): every visible hair
// object's buffers brought up to date and its points made where an input changed.
void hair_gpu_prepare(struct Renderer* r, struct VkCtx* ctx, VkCommandBuffer cmd, struct Scene* s);
// Draws the hair objects of one view (inside the render pass), with the level of detail of that view: the guides (Sculpt
// Mode, Show Guides), then the strands and instances when `strands` (off in Rendered, whose image already has them).
void hair_gpu_draw(struct Renderer* r, struct VkCtx* ctx, VkCommandBuffer cmd, struct Scene* s, const struct View3D* v,
                   const struct EditOverlay* edit, vec3 light, bool strands);

// Tests: one hair made on the GPU and read back: `count` strands of segs + 1 points (strands), or `count` 3x4
// matrices (instances), in the surface's space, for the surface at rest or deformed by def (NULL: rest).
// Returns the count, or -1 on failure; *out malloc'd (out NULL: not read back, the benches). gpu_ms: the compute's time.
int64_t hair_gpu_run(HairDevice* d, const struct Hair* h, const struct Mesh* rest, const vec3* def, float** out,
                     double* gpu_ms);
// The strands' layout on the GPU: 0 a thread per strand writing through shared memory (the default), 2 a thread per
// point (bench-hair compares them).
extern int hair_gpu_layout;

// The Real-Time engine's hair (rt_dynamic.c): a HairDevice of its own on the engine's device (the hairs by
// Hair.gpu_uid_rt; no draws, no dynamics attached), the strands made by hair.comp and then the ribbons facing the camera
// as corners (MeshVertex: position, normal; two per point, left then right): the path tracer's ribbons (hair_render.c),
// written into the engine's corner buffer, which makes the triangles from them and refits the hair's level.
bool hair_device_init_rt(HairDevice* d, VkPhysicalDevice gpu, VkDevice device, VkQueue queue, uint32_t family);
typedef struct HairRibbonJob {
    struct Hair* h;
    const struct Mesh* rest;  // its surface at rest
    const vec3* def;          // the surface's vertices deformed on the CPU, NULL
    VkBuffer def_buf;         // or skinned on the GPU (wins), VK_NULL_HANDLE
    uint64_t def_key;         // what the deformation is (the points are made again when it changes)
    uint32_t strands;         // the converted strands (hair_viewport_strands under the engine's limit)
    vec3 cam;                 // camera position in the hair's space (orthographic: the direction toward the camera)
    bool ortho;
    float lod_dist;           // full density within this distance in the hair's space (0: off; only with Hair.lod)
    float widen;              // ribbon width factor (the strands drawn cover for the ones the limit leaves out)
    VkBuffer dst;             // the engine's corner buffer
    uint32_t dst_corner;      // the hair's first corner in it
} HairRibbonJob;
// Records the hair's strands (when an input changed) and its ribbons into cmd; false when the hair can't be made (its
// corners are left as they were).
bool hair_rt_record(HairDevice* d, VkCommandBuffer cmd, uint32_t slot, const HairRibbonJob* j);

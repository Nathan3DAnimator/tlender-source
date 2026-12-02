// The texturing on the GPU: the layer stacks of the painted object's texture sets composited by a compute shader
// (shaders/texcomp.comp, the same program as the CPU's texcomp.c) and drawn in the viewport from there (texpaint.frag),
// without reading anything back.
//
// - The planes' blocks (texstore.h) are mirrored in one pool buffer: a block goes up when it is new or its version
//   changed (each block remembers its slot and the version uploaded); freed blocks give their slot back.
// - Per texture set: an output texture per channel (R8 / RGBA8 / R16F / RGBA16F like the channel's format, a layer per
//   UV tile, mipmapped), the programs, plane tables and block tables in one buffer.
// - A frame composites only what changed: a channel whose program changed is done whole; else only the blocks of the
//   planes it reads that went up this frame (a brush dab: a few blocks). The height channel's slope goes into the
//   normal texture by a second pass (on the blocks around the changed ones), then the mipmaps are made again.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <vulkan/vulkan.h>

#include "math3d.h"
#include "texpaint.h"

struct Scene;
struct View3D;
struct Mesh;
struct Object;
struct Renderer;
struct VkCtx;

#define TEXGPU_DISPLAY TCH_COUNT // the output slot of the mask view

// What the Texture Paint mode shows (EditOverlay.texpaint).
typedef enum TexDisplayMode { TDM_MATERIAL = 0, TDM_CHANNEL, TDM_MASK } TexDisplayMode;

typedef struct TexGpuView {
    TexProject* project;      // the painted object's project (the object is EditOverlay.object)
    int display;              // TexDisplayMode
    int channel;              // TDM_CHANNEL: the channel shown
    int mask_set, mask_layer; // TDM_MASK: the set and layer whose mask is shown
    bool freeze_derived;      // a stroke is running: derived planes keep their last result (filters, generators)
    // the region a dragged asset would go onto (texdrop.h), tinted over the object: render indices into the mesh's
    // vertex buffer (3 per triangle), hl_key changes with them; hl_count 0: nothing
    const uint32_t* hl_idx;
    uint32_t hl_count;
    uint64_t hl_key;
} TexGpuView;

typedef struct TexGpu TexGpu;

TexGpu* texgpu_create(VkPhysicalDevice gpu, VkDevice device, VkQueue queue, uint32_t family);
// The viewport's draw pipeline (the main render pass and the shade pipelines' view set layout). False: not drawn.
bool texgpu_init_draw(TexGpu* g, VkRenderPass rp, VkDescriptorSetLayout view_layout);
void texgpu_destroy(TexGpu* g); // device idle
bool texgpu_ok(const TexGpu* g);
const char* texgpu_error(const TexGpu* g);

// The frame's work (outside the render pass): the sets of view->project brought up to date and composited where they
// changed. slot: the frame in flight (VkCtx.frame). False when nothing could be done (no project, an error).
bool texgpu_prepare(TexGpu* g, VkCommandBuffer cmd, int slot, struct Scene* s, const TexGpuView* view);
// Frees what was released frames ago and the sets unused for a while (once a frame).
void texgpu_collect(TexGpu* g, int slot);

// Draws the painted object (inside the render pass): its material slots that have a texture set with the set's
// textures, the others not (returns false: the caller draws the object as usual). vbo/ibo + per slot ranges: the
// textured mesh's buffers (viewtex vertices: position, normal, uv).
typedef void (*TexGpuPushFn)(VkCommandBuffer cmd, VkPipelineLayout layout, const struct View3D* v, mat4 model,
                             const float* color, float metallic, float roughness, int flags);
bool texgpu_draw(TexGpu* g, VkCommandBuffer cmd, const struct View3D* v, mat4 model, VkBuffer vbo, VkBuffer ibo,
                 const uint32_t* slot_first, const uint32_t* slot_count, bool xray, const TexGpuView* view, TexGpuPushFn push);
// One tile of a set's output as a 2D image view (gray outputs swizzled to gray): the UI's ImGui textures (2D view).
VkImageView texgpu_output_view(TexGpu* g, uint32_t set_uid, int output, int tile, int* w, int* h);
VkPipelineLayout texgpu_draw_layout(const TexGpu* g);


// --- Tests and bench ---
// Composites a set now (one-shot submit, waited) and reads one output back as floats (w * h * 4, row 0 the bottom).
// full: everything (else only what changed since the last call). gpu_ms: the GPU time of the composite (timestamps).
bool texgpu_composite_now(TexGpu* g, struct Scene* s, TexProject* p, bool full, double* gpu_ms);
bool texgpu_read_output(TexGpu* g, uint32_t set_uid, int output, int tile, float* out);
// Statistics of the last prepare: blocks uploaded, blocks composited, pool bytes, CPU time (ms).
void texgpu_stats(const TexGpu* g, int* uploaded, int* composited, int64_t* pool_bytes, double* cpu_ms);

// Viewport shading and the screen-space overlays (overlay.h, studiolight.h) on the GPU:
//  - the view block (ViewUbo, view.glsl) of every 3D view and frame, with the MatCap array and the shadow map, set 0
//    of the shade pipelines (Solid's Studio / MatCap / Flat lighting and Material Preview's PBR);
//  - per view, before the main render pass: the selection outline's ids and depth (the selected meshes only) and the
//    geometry of Solid's effects (ids, normals and depth of every mesh: the objects' outline, cavity, shadow); once a
//    frame the shadow map;
//  - in the main pass, full-screen passes from those targets (comp.frag), Material Preview's world, the Rendered
//    view's image and depth-only meshes (the overlays hide behind the rendered surfaces).
#include "gpencil_gpu.h"
#include "renderer_internal.h"
#include "crowd_gpu.h"
#include "grass_gpu.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GLFW_INCLUDE_VULKAN
#include <GLFW/glfw3.h>

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include <cimgui.h>
#include <cimgui_impl.h>

#include "material.h"
#include "matpreview.h"
#include "mesh_attr.h"
#include "mesh_pointiness.h"
#include "render_attr.h"
#include "studiolight.h"
#include "texstore.h"
#include "viewtex.h"
#include "world_preview.h"

static const uint32_t ov_mesh_vert_spv[] =
#include "mesh.vert.inc"
    ;
static const uint32_t shade_frag_spv[] =
#include "shade.frag.inc"
    ;
static const uint32_t id_frag_spv[] =
#include "id.frag.inc"
    ;
static const uint32_t geom_frag_spv[] =
#include "geom.frag.inc"
    ;
static const uint32_t depth_frag_spv[] =
#include "depth.frag.inc"
    ;
static const uint32_t fullscreen_vert_spv[] =
#include "fullscreen.vert.inc"
    ;
static const uint32_t comp_frag_spv[] =
#include "comp.frag.inc"
    ;
static const uint32_t world_frag_spv[] =
#include "world.frag.inc"
    ;
static const uint32_t image_frag_spv[] =
#include "image.frag.inc"
    ;

#define MATCAP_SIZE 256
#define PREVIEW_CELL 64
#define PREVIEW_COLS 8
#define SHADOW_SIZE 2048
#define CACHE_IDLE_FRAMES 240 // per-mesh caches unused this long are freed
#define CACHE_KINDS 32 // MeshCache.kind is below this (0 slots, 1 wire edges, 2.. normals, 16 the UVs)
#define CH_EMPTY 0     // RendererOverlay.cache_hash: a free slot
#define CH_DEAD (-1)   // a slot whose entry was forgotten (the probe goes past it)
#define COMP_SETS (RENDERER_VIEW_SLOTS * TL_FRAMES_IN_FLIGHT)

// The view block, laid out as view.glsl's std140 ViewData.
typedef struct ViewUbo {
    float view[16], inv_viewproj[16], shadow_mat[16];
    float rect[4], eye[4], fwd[4];
    int32_t mode[4];
    float params[4];
    float studio_dir[4][4], studio_diff[4][4], studio_spec[4][4];
    float ambient[4];
    float sky[4], horizon[4], ground[4];
    float lobe_dir[STUDIO_HDRI_LOBES][4], lobe_col[STUDIO_HDRI_LOBES][4];
    float outline_active[4], outline_selected[4];
    float outline[4], shade_outline[4];
    float cavity[4], cavity2[4], shadow_dir[4], bg[4];
    float fog_a[4], fog_b[4], fog_c[4], fog_d[4]; // Material Preview's height fog (view.glsl)
} ViewUbo;

typedef struct OvImage {
    VkImage image;
    VkDeviceMemory memory;
    VkImageView view;
    uint32_t w, h;
} OvImage;

typedef struct ViewTargets {
    uint32_t w, h;
    OvImage sel_id, sel_depth, geom_id, geom_nrm, geom_depth;
    VkFramebuffer sel_fb, geom_fb;
    uint64_t sel_frame, geom_frame; // the frame (VkCtx.frame_number + 1) they were drawn in, 0 never
    uint64_t used;
    VkDescriptorSet set[TL_FRAMES_IN_FLIGHT];
    uint64_t set_written[TL_FRAMES_IN_FLIGHT]; // the frame each set was written in (written once: it may be bound already)
} ViewTargets;

// Per mesh: the triangles grouped by material slot (Material color with several slots), the edges the wireframe
// threshold keeps, and the Edit Mode normals' lines.
typedef struct MeshCache {
    const Mesh* mesh;
    int kind; // 0 slots, 1 wire edges, 2 normals
    uint64_t key, used;
    GpuBuffer buf;
    uint32_t count;
    uint32_t first[TL_MAX_SLOTS], slot_count[TL_MAX_SLOTS];
} MeshCache;

typedef struct ImageGarbage {
    OvImage img;
    VkFramebuffer fb;
    uint64_t frame;
} ImageGarbage;

struct RendererOverlay {
    StudioHdri scene_hdri; // the scene's World fitted (world_preview.h), for the views with Scene World
    bool scene_hdri_ok;
    OvImage world_map;     // the World itself (world_preview_sky_map): the background and sharp reflections
    uint64_t world_map_key;
    float scene_exposure;  // the scene's exposure (stops) the Scene World is shown with
    FogSettings view_fog;  // the scene's fog (or the World volume's) for Material Preview
    bool view_fog_on;
    VkDescriptorSetLayout view_set_layout, comp_set_layout, img_set_layout, smp_set_layout;
    VkPipelineLayout comp_layout, img_layout;
    VkDescriptorPool pool;
    VkDescriptorSet view_set[TL_FRAMES_IN_FLIGHT];
    GpuBuffer ubo[TL_FRAMES_IN_FLIGHT];
    void* ubo_map[TL_FRAMES_IN_FLIGHT];
    uint32_t ubo_stride;
    VkSampler nearest, linear, shadow_cmp;
    VkFormat depth_format;
    OvImage matcaps, shadow, dummy_uint, dummy_rgba, dummy_depth, preview;
    uint32_t matcap_layers;
    VkFramebuffer shadow_fb;
    VkRenderPass sel_pass, geom_pass, shadow_pass;
    VkPipeline shade[2][2]; // [backface culling][X-ray]
    VkPipeline depth_only, world, image, comp[4];
    VkPipeline sel, geom, shadow_pipe;
    // The same passes for the Sculpt Mode leaves (SculptVertex: 32 bytes, position and normal where MeshVertex has them)
    VkPipeline sel_sc, geom_sc, shadow_sc, depth_only_sc;
    ViewTargets targets[RENDERER_VIEW_SLOTS];
    mat4 shadow_vp;
    vec3 shadow_dir;
    uint64_t shadow_frame;
    float shadow_bias;
    bool shadow_valid;
    uint64_t set_frame[TL_FRAMES_IN_FLIGHT]; // the frame whose view set was last written
    MeshCache* caches;
    int cache_count, cache_cap;
    // (mesh, kind) -> index + 1 into caches, open addressing (cache_get): a scan of 10 000 meshes' caches for each of
    // them was ~45 ms a pass of renderer_prepare. Rebuilt whenever caches is compacted.
    int* cache_hash;
    int cache_hcap; // a power of two, at least twice cache_count; 0: none yet
    int cache_dead; // slots marked CH_DEAD since the last rebuild
    ImageGarbage* garbage;
    int garbage_count, garbage_cap;
    VkDescriptorSet preview_imgui; // the previews' atlas as an ImGui texture (made on first request)
    VkDescriptorSet img_dummy;     // the image pipeline's set while a Rendered view has no image
    VkDescriptorSet smp_set;       // and its sampler (set 1)
};

static uint64_t frame_tag(const VkCtx* ctx) { return ctx->frame_number + 1; }

// ---------------------------------------------------------------------------
// Images and one-time uploads
// ---------------------------------------------------------------------------

static bool image_create(VkCtx* ctx, OvImage* img, uint32_t w, uint32_t h, uint32_t layers, VkFormat format,
                         VkImageUsageFlags usage, VkImageAspectFlags aspect) {
    memset(img, 0, sizeof *img);
    VkImageCreateInfo ii = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    ii.imageType = VK_IMAGE_TYPE_2D;
    ii.format = format;
    ii.extent.width = w;
    ii.extent.height = h;
    ii.extent.depth = 1;
    ii.mipLevels = 1;
    ii.arrayLayers = layers;
    ii.samples = VK_SAMPLE_COUNT_1_BIT;
    ii.tiling = VK_IMAGE_TILING_OPTIMAL;
    ii.usage = usage;
    ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(ctx->device, &ii, NULL, &img->image) != VK_SUCCESS) return false;
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(ctx->device, img->image, &req);
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = vkctx_find_memory(ctx, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (vkAllocateMemory(ctx->device, &ai, NULL, &img->memory) != VK_SUCCESS) {
        vkDestroyImage(ctx->device, img->image, NULL);
        img->image = VK_NULL_HANDLE;
        return false;
    }
    vkBindImageMemory(ctx->device, img->image, img->memory, 0);
    VkImageViewCreateInfo vi = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    vi.image = img->image;
    vi.viewType = layers > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
    vi.format = format;
    vi.subresourceRange.aspectMask = aspect;
    vi.subresourceRange.levelCount = 1;
    vi.subresourceRange.layerCount = layers;
    if (vkCreateImageView(ctx->device, &vi, NULL, &img->view) != VK_SUCCESS) {
        vkDestroyImage(ctx->device, img->image, NULL);
        vkFreeMemory(ctx->device, img->memory, NULL);
        memset(img, 0, sizeof *img);
        return false;
    }
    img->w = w;
    img->h = h;
    return true;
}

static void image_destroy(VkCtx* ctx, OvImage* img) {
    if (img->view) vkDestroyImageView(ctx->device, img->view, NULL);
    if (img->image) vkDestroyImage(ctx->device, img->image, NULL);
    if (img->memory) vkFreeMemory(ctx->device, img->memory, NULL);
    memset(img, 0, sizeof *img);
}

static void image_barrier(VkCommandBuffer cmd, VkImage image, VkImageAspectFlags aspect, uint32_t layers, VkImageLayout from,
                          VkImageLayout to, VkAccessFlags src_access, VkAccessFlags dst_access, VkPipelineStageFlags src,
                          VkPipelineStageFlags dst) {
    VkImageMemoryBarrier b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
    b.oldLayout = from;
    b.newLayout = to;
    b.srcAccessMask = src_access;
    b.dstAccessMask = dst_access;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange.aspectMask = aspect;
    b.subresourceRange.levelCount = 1;
    b.subresourceRange.layerCount = layers;
    vkCmdPipelineBarrier(cmd, src, dst, 0, 0, NULL, 0, NULL, 1, &b);
}

// Records with a one-time command buffer and waits for it (initialization only).
static VkCommandBuffer one_shot_begin(VkCtx* ctx, VkCommandPool* pool) {
    VkCommandPoolCreateInfo pi = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
    pi.queueFamilyIndex = ctx->queue_family;
    pi.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    vk_check(vkCreateCommandPool(ctx->device, &pi, NULL, pool), "vkCreateCommandPool(overlay)");
    VkCommandBufferAllocateInfo ai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
    ai.commandPool = *pool;
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount = 1;
    VkCommandBuffer cmd;
    vk_check(vkAllocateCommandBuffers(ctx->device, &ai, &cmd), "vkAllocateCommandBuffers(overlay)");
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &bi);
    return cmd;
}

static void one_shot_end(VkCtx* ctx, VkCommandPool pool, VkCommandBuffer cmd) {
    vkEndCommandBuffer(cmd);
    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    vkQueueSubmit(ctx->queue, 1, &si, VK_NULL_HANDLE);
    vkQueueWaitIdle(ctx->queue);
    vkDestroyCommandPool(ctx->device, pool, NULL);
}

// Layers (w x h each, texel_bytes per texel of format) uploaded and left in SHADER_READ_ONLY.
static bool upload_texels(VkCtx* ctx, OvImage* img, const void* texels, uint32_t w, uint32_t h, uint32_t layers, VkFormat format,
                          uint32_t texel_bytes) {
    if (!image_create(ctx, img, w, h, layers, format, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                      VK_IMAGE_ASPECT_COLOR_BIT))
        return false;
    GpuBuffer staging = { 0 };
    VkDeviceSize size = (VkDeviceSize)w * h * layers * texel_bytes;
    if (!gpu_buffer_create(ctx, &staging, texels, size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT)) {
        image_destroy(ctx, img);
        return false;
    }
    VkCommandPool pool;
    VkCommandBuffer cmd = one_shot_begin(ctx, &pool);
    image_barrier(cmd, img->image, VK_IMAGE_ASPECT_COLOR_BIT, layers, VK_IMAGE_LAYOUT_UNDEFINED,
                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                  VK_PIPELINE_STAGE_TRANSFER_BIT);
    VkBufferImageCopy copy = { 0 };
    copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    copy.imageSubresource.layerCount = layers;
    copy.imageExtent.width = w;
    copy.imageExtent.height = h;
    copy.imageExtent.depth = 1;
    vkCmdCopyBufferToImage(cmd, staging.buffer, img->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    image_barrier(cmd, img->image, VK_IMAGE_ASPECT_COLOR_BIT, layers, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                  VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    one_shot_end(ctx, pool, cmd);
    gpu_buffer_destroy(ctx, &staging);
    return true;
}

// RGBA8 layers.
static bool upload_rgba(VkCtx* ctx, OvImage* img, const uint32_t* texels, uint32_t w, uint32_t h, uint32_t layers) {
    return upload_texels(ctx, img, texels, w, h, layers, VK_FORMAT_R8G8B8A8_UNORM, 4);
}

static void release_image_later(RendererOverlay* ov, VkCtx* ctx, OvImage* img, VkFramebuffer* fb) {
    if (!img->image && !(fb && *fb)) return;
    if (ov->garbage_count == ov->garbage_cap) {
        int cap = ov->garbage_cap ? ov->garbage_cap * 2 : 32;
        ImageGarbage* g = realloc(ov->garbage, sizeof *g * (size_t)cap);
        if (!g) { // no memory to wait: release now (rare)
            vkDeviceWaitIdle(ctx->device);
            if (fb && *fb) vkDestroyFramebuffer(ctx->device, *fb, NULL);
            image_destroy(ctx, img);
            if (fb) *fb = VK_NULL_HANDLE;
            return;
        }
        ov->garbage = g;
        ov->garbage_cap = cap;
    }
    ImageGarbage* g = &ov->garbage[ov->garbage_count++];
    g->img = *img;
    g->fb = fb ? *fb : VK_NULL_HANDLE;
    g->frame = ctx->frame_number;
    memset(img, 0, sizeof *img);
    if (fb) *fb = VK_NULL_HANDLE;
}

// ---------------------------------------------------------------------------
// Render passes and pipelines
// ---------------------------------------------------------------------------

static VkRenderPass make_pass(VkCtx* ctx, const VkFormat* colors, uint32_t ncolor, VkFormat depth) {
    VkAttachmentDescription att[4];
    VkAttachmentReference refs[3];
    memset(att, 0, sizeof att);
    for (uint32_t i = 0; i < ncolor; i++) {
        att[i].format = colors[i];
        att[i].samples = VK_SAMPLE_COUNT_1_BIT;
        att[i].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        att[i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        att[i].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        att[i].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        att[i].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        att[i].finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        refs[i].attachment = i;
        refs[i].layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    }
    VkAttachmentDescription* d = &att[ncolor];
    d->format = depth;
    d->samples = VK_SAMPLE_COUNT_1_BIT;
    d->loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    d->storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    d->stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    d->stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    d->initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    d->finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    VkAttachmentReference dref = { ncolor, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sub = { 0 };
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = ncolor;
    sub.pColorAttachments = ncolor ? refs : NULL;
    sub.pDepthStencilAttachment = &dref;
    // The previous frame's full-screen passes read these images; the next ones read them after this pass.
    VkSubpassDependency deps[2] = { { 0 } };
    deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    deps[0].dstSubpass = 0;
    deps[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                           VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    deps[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
    deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    deps[1].srcSubpass = 0;
    deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    deps[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    deps[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    VkRenderPassCreateInfo ci = { VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
    ci.attachmentCount = ncolor + 1;
    ci.pAttachments = att;
    ci.subpassCount = 1;
    ci.pSubpasses = &sub;
    ci.dependencyCount = 2;
    ci.pDependencies = deps;
    VkRenderPass pass = VK_NULL_HANDLE;
    vk_check(vkCreateRenderPass(ctx->device, &ci, NULL, &pass), "vkCreateRenderPass(overlay)");
    return pass;
}

static VkFramebuffer make_fb(VkCtx* ctx, VkRenderPass pass, const VkImageView* views, uint32_t n, uint32_t w, uint32_t h) {
    VkFramebufferCreateInfo fi = { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
    fi.renderPass = pass;
    fi.attachmentCount = n;
    fi.pAttachments = views;
    fi.width = w;
    fi.height = h;
    fi.layers = 1;
    VkFramebuffer fb = VK_NULL_HANDLE;
    if (vkCreateFramebuffer(ctx->device, &fi, NULL, &fb) != VK_SUCCESS) return VK_NULL_HANDLE;
    return fb;
}

static VkSampler make_sampler(VkCtx* ctx, VkFilter filter, bool compare) {
    VkSamplerCreateInfo si = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
    si.magFilter = si.minFilter = filter;
    si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    si.maxLod = 0.0f;
    if (compare) {
        si.compareEnable = VK_TRUE;
        si.compareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
    }
    VkSampler s = VK_NULL_HANDLE;
    vk_check(vkCreateSampler(ctx->device, &si, NULL, &s), "vkCreateSampler(overlay)");
    return s;
}

static VkDescriptorSetLayout make_set_layout(VkCtx* ctx, const VkDescriptorType* types, uint32_t n) {
    VkDescriptorSetLayoutBinding b[8];
    memset(b, 0, sizeof b);
    for (uint32_t i = 0; i < n; i++) {
        b[i].binding = i;
        b[i].descriptorType = types[i];
        b[i].descriptorCount = 1;
        b[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    VkDescriptorSetLayoutCreateInfo ci = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    ci.bindingCount = n;
    ci.pBindings = b;
    VkDescriptorSetLayout l = VK_NULL_HANDLE;
    vk_check(vkCreateDescriptorSetLayout(ctx->device, &ci, NULL, &l), "vkCreateDescriptorSetLayout(overlay)");
    return l;
}

static VkPipelineLayout make_layout(VkCtx* ctx, const VkDescriptorSetLayout* sets, uint32_t n) {
    // The same push range as every other layout of the renderer: binding sets stays compatible across pipelines.
    VkPushConstantRange range = { VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 128 };
    VkPipelineLayoutCreateInfo li = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    li.setLayoutCount = n;
    li.pSetLayouts = sets;
    li.pushConstantRangeCount = 1;
    li.pPushConstantRanges = &range;
    VkPipelineLayout l = VK_NULL_HANDLE;
    vk_check(vkCreatePipelineLayout(ctx->device, &li, NULL, &l), "vkCreatePipelineLayout(overlay)");
    return l;
}

VkDescriptorSetLayout renderer_view_set_layout(Renderer* r, VkCtx* ctx) {
    if (!r->ov) {
        r->ov = calloc(1, sizeof *r->ov);
        if (!r->ov) return VK_NULL_HANDLE;
    }
    if (!r->ov->view_set_layout) {
        // the block, the MatCaps, the shadow map, the Scene World's map
        VkDescriptorType t[4] = { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                  VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER };
        r->ov->view_set_layout = make_set_layout(ctx, t, 4);
    }
    return r->ov->view_set_layout;
}

static PipelineDesc mesh_desc(void) {
    PipelineDesc d = { 0 };
    d.vs = ov_mesh_vert_spv;
    d.vs_size = sizeof ov_mesh_vert_spv;
    d.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    d.stride = sizeof(MeshVertex);
    d.attrs[0] = (VkVertexInputAttributeDescription){ 0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0 };
    d.attrs[1] = (VkVertexInputAttributeDescription){ 1, 0, VK_FORMAT_R32G32B32_SFLOAT, sizeof(float) * 3 };
    d.depth_write = true;
    return d;
}

static PipelineDesc fullscreen_desc(const uint32_t* fs, size_t fs_size) {
    PipelineDesc d = { 0 };
    d.vs = fullscreen_vert_spv;
    d.vs_size = sizeof fullscreen_vert_spv;
    d.fs = fs;
    d.fs_size = fs_size;
    d.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    d.no_vertex_input = true;
    return d;
}

static void make_previews(Renderer* r, VkCtx* ctx) {
    RendererOverlay* ov = r->ov;
    int cells = matcap_count() + studio_light_count() + studio_hdri_count();
    int rows = (cells + PREVIEW_COLS - 1) / PREVIEW_COLS;
    uint32_t w = PREVIEW_COLS * PREVIEW_CELL, h = (uint32_t)rows * PREVIEW_CELL;
    uint32_t* atlas = calloc((size_t)w * h, 4);
    uint32_t* cell = malloc((size_t)PREVIEW_CELL * PREVIEW_CELL * 4);
    if (!atlas || !cell) {
        free(atlas);
        free(cell);
        return;
    }
    int k = 0;
    for (int kind = 0; kind < 3; kind++) {
        int n = kind == 0 ? matcap_count() : kind == 1 ? studio_light_count() : studio_hdri_count();
        for (int i = 0; i < n; i++, k++) {
            studio_preview_render(kind, i, PREVIEW_CELL, cell);
            int cx = (k % PREVIEW_COLS) * PREVIEW_CELL, cy = (k / PREVIEW_COLS) * PREVIEW_CELL;
            for (int y = 0; y < PREVIEW_CELL; y++)
                memcpy(atlas + (size_t)(cy + y) * w + cx, cell + (size_t)y * PREVIEW_CELL, PREVIEW_CELL * 4);
        }
    }
    upload_rgba(ctx, &ov->preview, atlas, w, h, 1);
    free(atlas);
    free(cell);
}

bool renderer_overlay_init(Renderer* r, VkCtx* ctx) {
    if (!renderer_view_set_layout(r, ctx)) return false;
    RendererOverlay* ov = r->ov;
    ov->depth_format = VK_FORMAT_D32_SFLOAT;
    VkFormatProperties fp;
    vkGetPhysicalDeviceFormatProperties(ctx->gpu, VK_FORMAT_D32_SFLOAT, &fp);
    if (!(fp.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)) ov->depth_format = ctx->depth_format;

    VkDescriptorType ct[5] = { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                               VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                               VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER };
    ov->comp_set_layout = make_set_layout(ctx, ct, 5);
    // The Rendered image's sets, like the ImGui backend's (1.92): a sampled image (an ImGui texture binds here) and a
    // sampler apart
    VkDescriptorType it[1] = { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE }, st[1] = { VK_DESCRIPTOR_TYPE_SAMPLER };
    ov->img_set_layout = make_set_layout(ctx, it, 1);
    ov->smp_set_layout = make_set_layout(ctx, st, 1);
    VkDescriptorSetLayout cl[2] = { ov->view_set_layout, ov->comp_set_layout };
    ov->comp_layout = make_layout(ctx, cl, 2);
    VkDescriptorSetLayout il[2] = { ov->img_set_layout, ov->smp_set_layout };
    ov->img_layout = make_layout(ctx, il, 2);
    r->shade_layout = make_layout(ctx, &ov->view_set_layout, 1);

    VkDescriptorPoolSize sizes[4] = { { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, TL_FRAMES_IN_FLIGHT },
                                      { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1 }, { VK_DESCRIPTOR_TYPE_SAMPLER, 1 },
                                      { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 3 * TL_FRAMES_IN_FLIGHT + 5 * COMP_SETS } };
    VkDescriptorPoolCreateInfo pi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    pi.maxSets = TL_FRAMES_IN_FLIGHT + COMP_SETS + 2;
    pi.poolSizeCount = 4;
    pi.pPoolSizes = sizes;
    vk_check(vkCreateDescriptorPool(ctx->device, &pi, NULL, &ov->pool), "vkCreateDescriptorPool(overlay)");
    VkDescriptorSetLayout vl[TL_FRAMES_IN_FLIGHT];
    for (int i = 0; i < TL_FRAMES_IN_FLIGHT; i++) vl[i] = ov->view_set_layout;
    VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
    ai.descriptorPool = ov->pool;
    ai.descriptorSetCount = TL_FRAMES_IN_FLIGHT;
    ai.pSetLayouts = vl;
    vk_check(vkAllocateDescriptorSets(ctx->device, &ai, ov->view_set), "vkAllocateDescriptorSets(view)");
    for (int s = 0; s < RENDERER_VIEW_SLOTS; s++) {
        VkDescriptorSetLayout l2[TL_FRAMES_IN_FLIGHT];
        for (int i = 0; i < TL_FRAMES_IN_FLIGHT; i++) l2[i] = ov->comp_set_layout;
        ai.pSetLayouts = l2;
        vk_check(vkAllocateDescriptorSets(ctx->device, &ai, ov->targets[s].set), "vkAllocateDescriptorSets(comp)");
    }

    // The view blocks: one host-visible buffer per frame in flight, a block per view slot.
    uint32_t align = (uint32_t)ctx->gpu_props.limits.minUniformBufferOffsetAlignment;
    if (align < 16) align = 16;
    ov->ubo_stride = ((uint32_t)sizeof(ViewUbo) + align - 1) / align * align;
    for (int i = 0; i < TL_FRAMES_IN_FLIGHT; i++) {
        if (!gpu_buffer_create(ctx, &ov->ubo[i], NULL, (VkDeviceSize)ov->ubo_stride * RENDERER_VIEW_SLOTS,
                               VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT))
            return false;
        vkMapMemory(ctx->device, ov->ubo[i].memory, 0, VK_WHOLE_SIZE, 0, &ov->ubo_map[i]);
    }
    ov->nearest = make_sampler(ctx, VK_FILTER_NEAREST, false);
    ov->linear = make_sampler(ctx, VK_FILTER_LINEAR, false);
    ov->shadow_cmp = make_sampler(ctx, VK_FILTER_LINEAR, true);

    // MatCaps: one layer each.
    int nm = matcap_count();
    uint32_t* texels = malloc((size_t)MATCAP_SIZE * MATCAP_SIZE * 4 * (size_t)nm);
    if (texels) {
        for (int i = 0; i < nm; i++) matcap_render(i, MATCAP_SIZE, texels + (size_t)i * MATCAP_SIZE * MATCAP_SIZE);
        if (upload_rgba(ctx, &ov->matcaps, texels, MATCAP_SIZE, MATCAP_SIZE, (uint32_t)nm)) ov->matcap_layers = (uint32_t)nm;
        free(texels);
    }
    make_previews(r, ctx);
    // Stand-ins for the targets a view doesn't have (1 x 1, in the layouts the shaders read).
    image_create(ctx, &ov->dummy_uint, 1, 1, 1, VK_FORMAT_R32_UINT, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                 VK_IMAGE_ASPECT_COLOR_BIT);
    image_create(ctx, &ov->dummy_rgba, 1, 1, 1, VK_FORMAT_R16G16B16A16_SFLOAT,
                 VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    image_create(ctx, &ov->dummy_depth, 1, 1, 1, ov->depth_format,
                 VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_IMAGE_ASPECT_DEPTH_BIT);
    {
        VkCommandPool pool;
        VkCommandBuffer cmd = one_shot_begin(ctx, &pool);
        VkImage colors[2] = { ov->dummy_uint.image, ov->dummy_rgba.image };
        for (int i = 0; i < 2; i++) {
            if (!colors[i]) continue;
            image_barrier(cmd, colors[i], VK_IMAGE_ASPECT_COLOR_BIT, 1, VK_IMAGE_LAYOUT_UNDEFINED,
                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
                          VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
            VkClearColorValue zero = { { 0 } };
            VkImageSubresourceRange range = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            vkCmdClearColorImage(cmd, colors[i], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &range);
            image_barrier(cmd, colors[i], VK_IMAGE_ASPECT_COLOR_BIT, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                          VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                          VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
        }
        if (ov->dummy_depth.image)
            image_barrier(cmd, ov->dummy_depth.image, VK_IMAGE_ASPECT_DEPTH_BIT, 1, VK_IMAGE_LAYOUT_UNDEFINED,
                          VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, 0, VK_ACCESS_SHADER_READ_BIT,
                          VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
        one_shot_end(ctx, pool, cmd);
    }

    {
        VkDescriptorSetAllocateInfo di = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
        di.descriptorPool = ov->pool;
        di.descriptorSetCount = 1;
        di.pSetLayouts = &ov->img_set_layout;
        if (vkAllocateDescriptorSets(ctx->device, &di, &ov->img_dummy) == VK_SUCCESS && ov->dummy_rgba.view) {
            VkDescriptorImageInfo ii = { VK_NULL_HANDLE, ov->dummy_rgba.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
            VkWriteDescriptorSet w = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
            w.dstSet = ov->img_dummy;
            w.descriptorCount = 1;
            w.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
            w.pImageInfo = &ii;
            vkUpdateDescriptorSets(ctx->device, 1, &w, 0, NULL);
        }
        di.pSetLayouts = &ov->smp_set_layout;
        if (vkAllocateDescriptorSets(ctx->device, &di, &ov->smp_set) == VK_SUCCESS) {
            VkDescriptorImageInfo ii = { ov->linear, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED };
            VkWriteDescriptorSet w = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
            w.dstSet = ov->smp_set;
            w.descriptorCount = 1;
            w.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
            w.pImageInfo = &ii;
            vkUpdateDescriptorSets(ctx->device, 1, &w, 0, NULL);
        }
    }

    // Passes and their pipelines
    VkFormat sel_fmt[1] = { VK_FORMAT_R32_UINT };
    VkFormat geom_fmt[2] = { VK_FORMAT_R32_UINT, VK_FORMAT_R16G16B16A16_SFLOAT };
    ov->sel_pass = make_pass(ctx, sel_fmt, 1, ov->depth_format);
    ov->geom_pass = make_pass(ctx, geom_fmt, 2, ov->depth_format);
    ov->shadow_pass = make_pass(ctx, NULL, 0, ov->depth_format);

    PipelineDesc d = mesh_desc();
    d.fs = shade_frag_spv;
    d.fs_size = sizeof shade_frag_spv;
    for (int cull = 0; cull < 2; cull++)
        for (int xray = 0; xray < 2; xray++) {
            PipelineDesc e = d;
            e.cull_back = cull != 0;
            e.depth_write = !xray;
            e.dynamic_blend = xray != 0; // the X-ray alpha of the view
            ov->shade[cull][xray] = rnd_make_pipeline(ctx, r->shade_layout, &e);
        }
    PipelineDesc dep = mesh_desc();
    dep.fs = depth_frag_spv;
    dep.fs_size = sizeof depth_frag_spv;
    dep.no_color_write = true;
    ov->depth_only = rnd_make_pipeline(ctx, r->layout, &dep);
    PipelineDesc sel = mesh_desc();
    sel.fs = id_frag_spv;
    sel.fs_size = sizeof id_frag_spv;
    sel.render_pass = ov->sel_pass;
    ov->sel = rnd_make_pipeline(ctx, r->layout, &sel);
    PipelineDesc geo = mesh_desc();
    geo.fs = geom_frag_spv;
    geo.fs_size = sizeof geom_frag_spv;
    geo.render_pass = ov->geom_pass;
    geo.color_count = 2;
    ov->geom = rnd_make_pipeline(ctx, r->layout, &geo);
    PipelineDesc sh = mesh_desc();
    sh.fs = depth_frag_spv;
    sh.fs_size = sizeof depth_frag_spv;
    sh.render_pass = ov->shadow_pass;
    sh.no_color = true;
    sh.depth_bias = true;
    ov->shadow_pipe = rnd_make_pipeline(ctx, r->layout, &sh);
    // Sculpt Mode leaves: the same shaders, read with the SculptVertex stride (32 bytes)
    dep.stride = sel.stride = geo.stride = sh.stride = 32;
    ov->depth_only_sc = rnd_make_pipeline(ctx, r->layout, &dep);
    ov->sel_sc = rnd_make_pipeline(ctx, r->layout, &sel);
    ov->geom_sc = rnd_make_pipeline(ctx, r->layout, &geo);
    ov->shadow_sc = rnd_make_pipeline(ctx, r->layout, &sh);

    PipelineDesc w = fullscreen_desc(world_frag_spv, sizeof world_frag_spv);
    w.no_depth_test = true;
    ov->world = rnd_make_pipeline(ctx, r->shade_layout, &w);
    PipelineDesc im = fullscreen_desc(image_frag_spv, sizeof image_frag_spv);
    im.no_depth_test = true;
    ov->image = rnd_make_pipeline(ctx, ov->img_layout, &im);
    for (int m = 0; m < 4; m++) {
        PipelineDesc c = fullscreen_desc(comp_frag_spv, sizeof comp_frag_spv);
        // The selection outline tests the scene's depth (visible, then hidden); Solid's effects come right after the
        // meshes they mark (the geometry pass drew the same), so they need no test
        c.depth_compare = m == 1 ? DEPTH_GREATER : m >= 2 ? DEPTH_ALWAYS : DEPTH_LEQUAL;
        c.blend_mode = m == 2 ? BLEND_MUL2 : BLEND_ALPHA;
        ov->comp[m] = rnd_make_pipeline(ctx, ov->comp_layout, &c);
    }
    return true;
}

static void free_cache(Renderer* r, VkCtx* ctx, MeshCache* c) { rnd_defer_destroy(r, ctx, &c->buf); }

static void free_targets(RendererOverlay* ov, VkCtx* ctx, ViewTargets* t, bool now) {
    OvImage* imgs[5] = { &t->sel_id, &t->sel_depth, &t->geom_id, &t->geom_nrm, &t->geom_depth };
    if (now) {
        if (t->sel_fb) vkDestroyFramebuffer(ctx->device, t->sel_fb, NULL);
        if (t->geom_fb) vkDestroyFramebuffer(ctx->device, t->geom_fb, NULL);
        t->sel_fb = t->geom_fb = VK_NULL_HANDLE;
        for (int i = 0; i < 5; i++) image_destroy(ctx, imgs[i]);
    } else {
        release_image_later(ov, ctx, &t->sel_id, &t->sel_fb);
        release_image_later(ov, ctx, &t->sel_depth, NULL);
        release_image_later(ov, ctx, &t->geom_id, &t->geom_fb);
        release_image_later(ov, ctx, &t->geom_nrm, NULL);
        release_image_later(ov, ctx, &t->geom_depth, NULL);
    }
    t->w = t->h = 0;
    t->sel_frame = t->geom_frame = 0;
}

void renderer_overlay_release_imgui(Renderer* r) {
    if (r->ov && r->ov->preview_imgui) {
        ImGui_ImplVulkan_RemoveTexture(r->ov->preview_imgui);
        r->ov->preview_imgui = VK_NULL_HANDLE;
    }
}

void renderer_overlay_shutdown(Renderer* r, VkCtx* ctx) {
    RendererOverlay* ov = r->ov;
    if (!ov) return;
    for (int s = 0; s < RENDERER_VIEW_SLOTS; s++) free_targets(ov, ctx, &ov->targets[s], true);
    for (int i = 0; i < ov->garbage_count; i++) {
        if (ov->garbage[i].fb) vkDestroyFramebuffer(ctx->device, ov->garbage[i].fb, NULL);
        image_destroy(ctx, &ov->garbage[i].img);
    }
    free(ov->garbage);
    for (int i = 0; i < ov->cache_count; i++) gpu_buffer_destroy(ctx, &ov->caches[i].buf);
    free(ov->caches);
    free(ov->cache_hash);
    if (ov->shadow_fb) vkDestroyFramebuffer(ctx->device, ov->shadow_fb, NULL);
    OvImage* imgs[7] = { &ov->matcaps, &ov->shadow, &ov->dummy_uint, &ov->dummy_rgba, &ov->dummy_depth, &ov->preview, &ov->world_map };
    for (int i = 0; i < 7; i++) image_destroy(ctx, imgs[i]);
    VkPipeline pipes[13] = { ov->shade[0][0], ov->shade[0][1], ov->shade[1][0], ov->shade[1][1], ov->depth_only, ov->world,
                             ov->image, ov->comp[0], ov->comp[1], ov->comp[2], ov->comp[3], ov->sel, ov->geom };
    for (int i = 0; i < 13; i++)
        if (pipes[i]) vkDestroyPipeline(ctx->device, pipes[i], NULL);
    if (ov->shadow_pipe) vkDestroyPipeline(ctx->device, ov->shadow_pipe, NULL);
    VkPipeline sculpt_pipes[4] = { ov->sel_sc, ov->geom_sc, ov->shadow_sc, ov->depth_only_sc };
    for (int i = 0; i < 4; i++)
        if (sculpt_pipes[i]) vkDestroyPipeline(ctx->device, sculpt_pipes[i], NULL);
    VkRenderPass passes[3] = { ov->sel_pass, ov->geom_pass, ov->shadow_pass };
    for (int i = 0; i < 3; i++)
        if (passes[i]) vkDestroyRenderPass(ctx->device, passes[i], NULL);
    for (int i = 0; i < TL_FRAMES_IN_FLIGHT; i++) gpu_buffer_destroy(ctx, &ov->ubo[i]);
    VkSampler samplers[3] = { ov->nearest, ov->linear, ov->shadow_cmp };
    for (int i = 0; i < 3; i++)
        if (samplers[i]) vkDestroySampler(ctx->device, samplers[i], NULL);
    if (ov->pool) vkDestroyDescriptorPool(ctx->device, ov->pool, NULL);
    if (ov->comp_layout) vkDestroyPipelineLayout(ctx->device, ov->comp_layout, NULL);
    if (ov->img_layout) vkDestroyPipelineLayout(ctx->device, ov->img_layout, NULL);
    if (r->shade_layout) vkDestroyPipelineLayout(ctx->device, r->shade_layout, NULL);
    VkDescriptorSetLayout sl[4] = { ov->view_set_layout, ov->comp_set_layout, ov->img_set_layout, ov->smp_set_layout };
    for (int i = 0; i < 4; i++)
        if (sl[i]) vkDestroyDescriptorSetLayout(ctx->device, sl[i], NULL);
    free(ov);
    r->ov = NULL;
}

static bool ch_rebuild(RendererOverlay* ov);

// Images released while frames in flight may read them; caches and targets no view used for a while.
void renderer_overlay_collect(Renderer* r, VkCtx* ctx) {
    RendererOverlay* ov = r->ov;
    if (!ov) return;
    int k = 0;
    for (int i = 0; i < ov->garbage_count; i++) {
        ImageGarbage* g = &ov->garbage[i];
        if (ctx->frame_number < g->frame + TL_FRAMES_IN_FLIGHT + 1) {
            ov->garbage[k++] = *g;
            continue;
        }
        if (g->fb) vkDestroyFramebuffer(ctx->device, g->fb, NULL);
        image_destroy(ctx, &g->img);
    }
    ov->garbage_count = k;
    k = 0;
    for (int i = 0; i < ov->cache_count; i++) {
        MeshCache* c = &ov->caches[i];
        if (!c->mesh) continue; // forgotten (its buffer already went)
        if (ctx->frame_number > c->used + CACHE_IDLE_FRAMES) {
            free_cache(r, ctx, c);
            continue;
        }
        ov->caches[k++] = *c;
    }
    bool moved = k != ov->cache_count;
    ov->cache_count = k;
    if (moved && ov->cache_hcap) ch_rebuild(ov); // the entries moved down
    for (int s = 0; s < RENDERER_VIEW_SLOTS; s++) {
        ViewTargets* t = &ov->targets[s];
        if (t->w && ctx->frame_number > t->used + CACHE_IDLE_FRAMES) free_targets(ov, ctx, t, false);
    }
}

// A mesh is gone (or its buffers are being rebuilt): its caches go too (marked dead: the next collect compacts them).
static int ch_find(const RendererOverlay* ov, const Mesh* m, int kind, int* slot);

void renderer_overlay_forget_mesh(Renderer* r, VkCtx* ctx, const Mesh* m) {
    RendererOverlay* ov = r->ov;
    if (!ov || !m) return;
    if (!ov->cache_hcap) { // no table (no memory for it): the scan
        int k = 0;
        for (int i = 0; i < ov->cache_count; i++) {
            if (ov->caches[i].mesh == m) {
                free_cache(r, ctx, &ov->caches[i]);
                continue;
            }
            ov->caches[k++] = ov->caches[i];
        }
        ov->cache_count = k;
        return;
    }
    for (int kind = 0; kind < CACHE_KINDS; kind++) {
        int slot, i = ch_find(ov, m, kind, &slot);
        if (i < 0) continue;
        free_cache(r, ctx, &ov->caches[i]);
        ov->caches[i].mesh = NULL; // dead: never matched again, dropped by renderer_overlay_collect
        ov->caches[i].kind = -1;
        ov->cache_hash[slot] = CH_DEAD;
        ov->cache_dead++;
    }
}

static uint32_t ch_hash(const Mesh* m, int kind) {
    uint64_t x = ((uint64_t)(uintptr_t)m >> 3) ^ ((uint64_t)(uint32_t)kind * 0x9E3779B97F4A7C15ull);
    x ^= x >> 31;
    x *= 0xBF58476D1CE4E5B9ull;
    x ^= x >> 29;
    return (uint32_t)x;
}

// The table again for the live entries (after a compaction, or when it fills up); false without memory (no table:
// the callers scan).
static bool ch_rebuild(RendererOverlay* ov) {
    int want = 64;
    while (want < ov->cache_count * 2 + 2) want *= 2;
    if (want != ov->cache_hcap || !ov->cache_hash) {
        int* t = realloc(ov->cache_hash, sizeof *t * (size_t)want);
        if (!t) {
            free(ov->cache_hash);
            ov->cache_hash = NULL;
            ov->cache_hcap = 0;
            return false;
        }
        ov->cache_hash = t;
        ov->cache_hcap = want;
    }
    memset(ov->cache_hash, 0, sizeof *ov->cache_hash * (size_t)want);
    ov->cache_dead = 0;
    uint32_t mask = (uint32_t)want - 1;
    for (int i = 0; i < ov->cache_count; i++) {
        if (!ov->caches[i].mesh) continue;
        uint32_t p = ch_hash(ov->caches[i].mesh, ov->caches[i].kind) & mask;
        while (ov->cache_hash[p] != CH_EMPTY) p = (p + 1) & mask;
        ov->cache_hash[p] = i + 1;
    }
    return true;
}

// The entry of (m, kind) and its slot in the table, or -1 (*slot: the first free or dead slot of the probe, -1 none)
static int ch_find(const RendererOverlay* ov, const Mesh* m, int kind, int* slot) {
    uint32_t mask = (uint32_t)ov->cache_hcap - 1, p = ch_hash(m, kind) & mask;
    *slot = -1;
    for (int n = 0; n < ov->cache_hcap; n++, p = (p + 1) & mask) {
        int v = ov->cache_hash[p];
        if (v == CH_EMPTY) {
            if (*slot < 0) *slot = (int)p;
            return -1;
        }
        if (v == CH_DEAD) {
            if (*slot < 0) *slot = (int)p;
            continue;
        }
        const MeshCache* c = &ov->caches[v - 1];
        if (c->mesh == m && c->kind == kind) {
            *slot = (int)p;
            return v - 1;
        }
    }
    return -1;
}

static MeshCache* cache_get(RendererOverlay* ov, const Mesh* m, int kind) {
    if (!ov->cache_hcap) ch_rebuild(ov);
    int slot = -1;
    if (ov->cache_hcap) {
        int i = ch_find(ov, m, kind, &slot);
        if (i >= 0) return &ov->caches[i];
    } else {
        for (int i = 0; i < ov->cache_count; i++)
            if (ov->caches[i].mesh == m && ov->caches[i].kind == kind) return &ov->caches[i];
    }
    if (ov->cache_count == ov->cache_cap) {
        int cap = ov->cache_cap ? ov->cache_cap * 2 : 16;
        MeshCache* c = realloc(ov->caches, sizeof *c * (size_t)cap);
        if (!c) return NULL;
        ov->caches = c;
        ov->cache_cap = cap;
    }
    int at = ov->cache_count++;
    MeshCache* c = &ov->caches[at];
    memset(c, 0, sizeof *c);
    c->mesh = m;
    c->kind = kind;
    if (ov->cache_hcap) {
        if ((ov->cache_count + ov->cache_dead) * 2 > ov->cache_hcap || slot < 0) ch_rebuild(ov); // takes the new one
        else ov->cache_hash[slot] = at + 1;
    }
    return c;
}

static uint64_t mix_key(const uint64_t* parts, int n) {
    uint64_t h = 1469598103934665603ull;
    for (int i = 0; i < n; i++) h = (h ^ parts[i]) * 1099511628211ull;
    return h | 1;
}

// ---------------------------------------------------------------------------
// The view block
// ---------------------------------------------------------------------------

static void v4(float* out, float x, float y, float z, float w) {
    out[0] = x;
    out[1] = y;
    out[2] = z;
    out[3] = w;
}

static void fill_ubo(RendererOverlay* ov, ViewUbo* u, const VkCtx* ctx, const View3D* v, const EditOverlay* edit,
                     const OverlayVis* vis) {
    memset(u, 0, sizeof *u);
    const ViewShading* sh = &v->shade;
    memcpy(u->view, v->view.m, sizeof u->view);
    memcpy(u->inv_viewproj, v->inv_viewproj.m, sizeof u->inv_viewproj);
    memcpy(u->shadow_mat, ov->shadow_vp.m, sizeof u->shadow_mat);
    int px, py, pw, ph;
    renderer_view_pixels(v, &px, &py, &pw, &ph);
    v4(u->rect, (float)px, (float)py, (float)pw, (float)ph);
    v4(u->eye, v->eye.x, v->eye.y, v->eye.z, v->ortho ? 1.0f : 0.0f);
    v4(u->fwd, v->forward.x, v->forward.y, v->forward.z, 0.0f);
    int light = v->shading == VP_MATERIAL ? 3 : sh->light;
    u->mode[0] = light;
    u->mode[1] = ov->matcap_layers ? (sh->matcap >= 0 && (uint32_t)sh->matcap < ov->matcap_layers ? sh->matcap : 0) : 0;
    u->mode[2] = (sh->matcap_flip ? 1 : 0) | (sh->specular ? 2 : 0) | (vis->face_orientation ? 4 : 0);
    const StudioLight* sl = studio_light_get(sh->studio);
    for (int i = 0; i < 4; i++) {
        vec3 d = v3_norm(v3(sl->dir[i][0], sl->dir[i][1], sl->dir[i][2]));
        v4(u->studio_dir[i], d.x, d.y, d.z, sl->smooth[i]);
        v4(u->studio_diff[i], sl->diffuse[i][0], sl->diffuse[i][1], sl->diffuse[i][2], 0.0f);
        v4(u->studio_spec[i], sl->specular[i][0], sl->specular[i][1], sl->specular[i][2], 0.0f);
    }
    v4(u->ambient, sl->ambient[0], sl->ambient[1], sl->ambient[2], 0.0f);
    StudioHdri h;
    bool scene_world = v->shading == VP_MATERIAL && sh->scene_world && ov->scene_hdri_ok; // Blender's Scene World
    if (scene_world) h = ov->scene_hdri;
    else studio_hdri_rotate(studio_hdri_get(sh->hdri), sh->hdri_rotation, &h);
    u->mode[3] = h.lobe_count;
    v4(u->sky, h.sky[0], h.sky[1], h.sky[2], scene_world ? 1.0f : sh->hdri_opacity);
    v4(u->horizon, h.horizon[0], h.horizon[1], h.horizon[2], 0.0f);
    v4(u->ground, h.ground[0], h.ground[1], h.ground[2], 0.0f);
    for (int i = 0; i < h.lobe_count && i < STUDIO_HDRI_LOBES; i++) {
        vec3 d = v3_norm(v3(h.lobe_dir[i][0], h.lobe_dir[i][1], h.lobe_dir[i][2]));
        float a = h.lobe_sharp[i] / (2.0f * TL_PI); // energy -> amplitude
        v4(u->lobe_dir[i], d.x, d.y, d.z, h.lobe_sharp[i]);
        v4(u->lobe_col[i], h.lobe_col[i][0] * a, h.lobe_col[i][1] * a, h.lobe_col[i][2] * a, 0.0f);
    }
    // the Scene World with the scene's exposure (a physical sky is as bright as Cycles'), its own map when there is one
    v4(u->params, sh->xray_alpha, vis->shadow ? sh->shadow_intensity : 0.0f,
       scene_world ? exp2f(ov->scene_exposure) : sh->hdri_strength, scene_world ? 0.0f : sh->hdri_blur);
    if (scene_world && ov->world_map.view) u->mode[2] |= 8; // VF_WORLD_MAP (view.glsl)
    static const float sel[4] = { 0.95f, 0.46f, 0.06f, 1.0f }, act[4] = { 1.0f, 0.67f, 0.25f, 1.0f };
    memcpy(u->outline_active, act, sizeof act);
    memcpy(u->outline_selected, sel, sizeof sel);
    bool see_through = shading_xray(sh, v->shading, v->xray);
    float width = edit && edit->outline_width > 0.0f ? edit->outline_width : 1.0f;
    v4(u->outline, width, see_through ? 1.0f : 0.35f, 0.0f, 0.0f);
    v4(u->shade_outline, sh->outline_color[0], sh->outline_color[1], sh->outline_color[2], 1.0f);
    int ctype = sh->cavity_type == CAVITY_WORLD ? 1 : sh->cavity_type == CAVITY_SCREEN ? 2 : 3;
    v4(u->cavity, sh->cavity_ridge, sh->cavity_valley, sh->curvature_ridge, sh->curvature_valley);
    float scale = edit && edit->ui_scale > 0.0f ? edit->ui_scale : 1.0f;
    v4(u->cavity2, vis->cavity ? (float)ctype : 0.0f, 10.0f * scale * v->fb_scale_x, 0.0f, 0.0f);
    v4(u->shadow_dir, ov->shadow_dir.x, ov->shadow_dir.y, ov->shadow_dir.z, ov->shadow_bias);
    float bg[3] = { ctx->clear_color[0], ctx->clear_color[1], ctx->clear_color[2] };
    if (sh->background == SHADING_BG_VIEWPORT) memcpy(bg, sh->background_color, sizeof bg);
    v4(u->bg, bg[0], bg[1], bg[2], 1.0f);
    if (ov->view_fog_on && v->shading == VP_MATERIAL) { // the height fog (Material Preview only, like EEVEE's volumetrics)
        const FogSettings* g = &ov->view_fog;
        v4(u->fog_a, g->density, g->height, g->falloff, g->start);
        v4(u->fog_b, g->distance, g->anisotropy, 1.0f, 0.0f);
        v4(u->fog_c, g->color[0], g->color[1], g->color[2], 0.0f);
        v4(u->fog_d, g->emission[0], g->emission[1], g->emission[2], 0.0f);
    }
}

// The frame's view set: this frame's blocks, the MatCaps, the shadow map (or the stand-in) and the Scene World's map.
static void update_view_set(RendererOverlay* ov, VkCtx* ctx) {
    uint32_t f = ctx->frame;
    VkDescriptorBufferInfo bi = { ov->ubo[f].buffer, 0, sizeof(ViewUbo) };
    VkDescriptorImageInfo mi = { ov->linear, ov->matcaps.view ? ov->matcaps.view : VK_NULL_HANDLE,
                                 VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkDescriptorImageInfo si = { ov->shadow_cmp, ov->shadow.view ? ov->shadow.view : ov->dummy_depth.view,
                                 VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL };
    VkDescriptorImageInfo wi = { ov->linear, ov->world_map.view ? ov->world_map.view : ov->dummy_rgba.view,
                                 VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkWriteDescriptorSet w[4] = { { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET }, { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET },
                                  { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET }, { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET } };
    for (int i = 0; i < 4; i++) {
        w[i].dstSet = ov->view_set[f];
        w[i].dstBinding = (uint32_t)i;
        w[i].descriptorCount = 1;
        w[i].descriptorType = i == 0 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    }
    w[0].pBufferInfo = &bi;
    w[1].pImageInfo = &mi;
    w[2].pImageInfo = &si;
    w[3].pImageInfo = &wi;
    // without MatCaps or the stand-in (no memory): those bindings keep their last value
    uint32_t n = 0;
    for (int i = 0; i < 4; i++)
        if (i == 0 || w[i].pImageInfo->imageView) w[n++] = w[i];
    vkUpdateDescriptorSets(ctx->device, n, w, 0, NULL);
    ov->set_frame[f] = frame_tag(ctx);
}

void renderer_overlay_frame(Renderer* r, VkCtx* ctx) {
    if (r->ov && r->ov->set_frame[ctx->frame] != frame_tag(ctx)) update_view_set(r->ov, ctx);
}

// Writes the view's block for this frame and binds set 0 for the shade pipelines.
void rnd_view_bind(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, const View3D* v, int slot, const EditOverlay* edit,
                   const OverlayVis* vis) {
    RendererOverlay* ov = r->ov;
    if (!ov || slot < 0 || slot >= RENDERER_VIEW_SLOTS) return;
    renderer_overlay_frame(r, ctx);
    uint32_t f = ctx->frame, off = ov->ubo_stride * (uint32_t)slot;
    fill_ubo(ov, (ViewUbo*)((char*)ov->ubo_map[f] + off), ctx, v, edit, vis);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->shade_layout, 0, 1, &ov->view_set[f], 1, &off);
}

VkPipeline rnd_shade_pipeline(Renderer* r, const View3D* v, bool xray) {
    if (!r->ov) return r->mesh_pipeline;
    return r->ov->shade[v->shade.backface_culling ? 1 : 0][xray ? 1 : 0];
}

VkPipeline rnd_depth_pipeline(Renderer* r) { return r->ov ? r->ov->depth_only : VK_NULL_HANDLE; }
VkDescriptorSetLayout rnd_image_set_layout(Renderer* r) { return r->ov ? r->ov->img_set_layout : VK_NULL_HANDLE; }
VkPipeline rnd_depth_sculpt_pipeline(Renderer* r) { return r->ov ? r->ov->depth_only_sc : VK_NULL_HANDLE; }

// ---------------------------------------------------------------------------
// Prepasses
// ---------------------------------------------------------------------------

static bool ensure_targets(RendererOverlay* ov, VkCtx* ctx, ViewTargets* t, uint32_t w, uint32_t h, bool geom) {
    if (t->w != w || t->h != h) free_targets(ov, ctx, t, false);
    t->w = w;
    t->h = h;
    VkImageUsageFlags cu = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    VkImageUsageFlags du = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    if (!geom && !t->sel_fb) {
        if (!image_create(ctx, &t->sel_id, w, h, 1, VK_FORMAT_R32_UINT, cu, VK_IMAGE_ASPECT_COLOR_BIT) ||
            !image_create(ctx, &t->sel_depth, w, h, 1, ov->depth_format, du, VK_IMAGE_ASPECT_DEPTH_BIT)) {
            image_destroy(ctx, &t->sel_id);
            image_destroy(ctx, &t->sel_depth);
            return false;
        }
        VkImageView views[2] = { t->sel_id.view, t->sel_depth.view };
        t->sel_fb = make_fb(ctx, ov->sel_pass, views, 2, w, h);
    }
    if (geom && !t->geom_fb) {
        if (!image_create(ctx, &t->geom_id, w, h, 1, VK_FORMAT_R32_UINT, cu, VK_IMAGE_ASPECT_COLOR_BIT) ||
            !image_create(ctx, &t->geom_nrm, w, h, 1, VK_FORMAT_R16G16B16A16_SFLOAT, cu, VK_IMAGE_ASPECT_COLOR_BIT) ||
            !image_create(ctx, &t->geom_depth, w, h, 1, ov->depth_format, du, VK_IMAGE_ASPECT_DEPTH_BIT)) {
            image_destroy(ctx, &t->geom_id);
            image_destroy(ctx, &t->geom_nrm);
            image_destroy(ctx, &t->geom_depth);
            return false;
        }
        VkImageView views[3] = { t->geom_id.view, t->geom_nrm.view, t->geom_depth.view };
        t->geom_fb = make_fb(ctx, ov->geom_pass, views, 3, w, h);
    }
    return geom ? t->geom_fb != VK_NULL_HANDLE : t->sel_fb != VK_NULL_HANDLE;
}

static void begin_pass(VkCommandBuffer cmd, VkRenderPass pass, VkFramebuffer fb, uint32_t w, uint32_t h, uint32_t ncolor) {
    VkClearValue clear[3];
    memset(clear, 0, sizeof clear);
    clear[ncolor].depthStencil.depth = 1.0f;
    VkRenderPassBeginInfo bi = { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
    bi.renderPass = pass;
    bi.framebuffer = fb;
    bi.renderArea.extent.width = w;
    bi.renderArea.extent.height = h;
    bi.clearValueCount = ncolor + 1;
    bi.pClearValues = clear;
    vkCmdBeginRenderPass(cmd, &bi, VK_SUBPASS_CONTENTS_INLINE);
    VkViewport vp = { 0.0f, 0.0f, (float)w, (float)h, 0.0f, 1.0f };
    VkRect2D sc = { { 0, 0 }, { w, h } };
    vkCmdSetViewport(cmd, 0, 1, &vp);
    vkCmdSetScissor(cmd, 0, 1, &sc);
}

// Draws the meshes of a view (those its main pass shows solid) with `mvp_of` = viewproj, each with an id. pipe: the
// bound pipeline; sculpt_pipe: its twin for the Sculpt Mode leaves, which draw the sculpted object as the main pass does
// (its mesh only gets a stroke at the end: drawn from the mesh, the outline and the effects lagged behind the brush and
// showed over the surface).
typedef enum PrepassSet { PP_SELECTED = 0, PP_ALL } PrepassSet;

static int draw_prepass_meshes(Renderer* r, VkCommandBuffer cmd, Scene* s, const View3D* v, const EditOverlay* edit,
                               mat4 viewproj, PrepassSet which, VkPipeline pipe, VkPipeline sculpt_pipe) {
    int mode = edit ? edit->mode : MODE_OBJECT, drawn = 0;
    int mode_object = edit && edit->object >= 0 && edit->object < s->object_count ? edit->object : -1;
    VkDeviceSize zero = 0;
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        if (!rnd_object_solid(r, s, v, edit, i)) continue;
        if (which == PP_SELECTED && (!o->selected || rnd_in_mode(s, edit, i))) continue;
        bool painted = (mode == MODE_WEIGHT_PAINT || mode == MODE_VERTEX_PAINT) && i == mode_object;
        const struct SculptSession* ss = sculpt_pipe ? rnd_sculpt_of(s, edit, i) : NULL;
        VkBuffer vb = VK_NULL_HANDLE, ib = VK_NULL_HANDLE;
        uint32_t count = 0;
        const Mesh* dm = NULL;
        if (!ss && !rnd_mesh_buffers(r, s, v, o, painted, &vb, &ib, &count, &dm)) continue;
        mat4 model = object_matrix(o);
        mat4 mvp = mat4_mul(viewproj, model), inv;
        if (!ss && rnd_object_culled(r, s, v, o, dm, mvp, painted)) continue; // out of this pass's view
        float id = which == PP_SELECTED ? (float)overlay_outline_id(i, i == s->active) : (float)(i + 1);
        float col[3] = { id, 0.0f, 0.0f };
        MeshPush p;
        if (!mat4_inverse(model, &inv)) inv = mat4_identity();
        memcpy(p.mvp, mvp.m, sizeof p.mvp);
        float* cols[3] = { p.n0, p.n1, p.n2 };
        for (int c = 0; c < 3; c++) {
            cols[c][0] = inv.m[0 * 4 + c];
            cols[c][1] = inv.m[1 * 4 + c];
            cols[c][2] = inv.m[2 * 4 + c];
            cols[c][3] = 0.0f;
        }
        memcpy(p.color, col, sizeof col);
        p.color[3] = mat4_det3(model) < 0.0f ? -1.0f : 1.0f;
        if (ss) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, sculpt_pipe);
            vkCmdPushConstants(cmd, r->layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof p, &p);
            bool ok = rnd_sculpt_leaves(r, cmd, ss);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
            drawn += ok;
            continue;
        }
        vkCmdPushConstants(cmd, r->layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof p, &p);
        vkCmdBindVertexBuffers(cmd, 0, 1, &vb, &zero);
        vkCmdBindIndexBuffer(cmd, ib, 0, VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexed(cmd, count, 1, 0, 0, 0);
        drawn++;
    }
    return drawn;
}

static bool any_selected_solid(Renderer* r, Scene* s, const View3D* v, const EditOverlay* edit) {
    int mode = edit ? edit->mode : MODE_OBJECT;
    int mode_object = edit ? edit->object : -1;
    for (int i = 0; i < s->object_count; i++)
        if (s->objects[i].selected && !rnd_in_mode(s, edit, i) && rnd_object_solid(r, s, v, edit, i))
            return true;
    return false;
}

static bool any_solid(Renderer* r, Scene* s, const View3D* v, const EditOverlay* edit) {
    for (int i = 0; i < s->object_count; i++)
        if (rnd_object_solid(r, s, v, edit, i)) return true;
    return false;
}

// The shadow map, once a frame: the visible meshes seen from the light (an orthographic box around them).
static void shadow_pass(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, Scene* s, const View3D* v, const EditOverlay* edit) {
    RendererOverlay* ov = r->ov;
    if (ov->shadow_frame == frame_tag(ctx)) return;
    ov->shadow_frame = frame_tag(ctx);
    ov->shadow_valid = false;
    if (!ov->shadow.image) {
        if (!image_create(ctx, &ov->shadow, SHADOW_SIZE, SHADOW_SIZE, 1, ov->depth_format,
                          VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_DEPTH_BIT))
            return;
        ov->shadow_fb = make_fb(ctx, ov->shadow_pass, &ov->shadow.view, 1, SHADOW_SIZE, SHADOW_SIZE);
        update_view_set(ov, ctx); // the map exists now: this frame's set reads it
    }
    vec3 lo = v3(1e30f, 1e30f, 1e30f), hi = v3(-1e30f, -1e30f, -1e30f);
    bool any = false;
    for (int i = 0; i < s->object_count; i++) {
        if (!rnd_object_solid(r, s, v, edit, i)) continue;
        const Object* o = &s->objects[i];
        const Mesh* m = object_eval_mesh(s, o);
        if (!m || !m->vert_count) continue;
        mat4 w = object_matrix(o);
        for (int c = 0; c < 8; c++) {
            vec3 p = v3(c & 1 ? m->bmax.x : m->bmin.x, c & 2 ? m->bmax.y : m->bmin.y, c & 4 ? m->bmax.z : m->bmin.z);
            p = mat4_mul_point(w, p);
            lo = v3(fminf(lo.x, p.x), fminf(lo.y, p.y), fminf(lo.z, p.z));
            hi = v3(fmaxf(hi.x, p.x), fmaxf(hi.y, p.y), fmaxf(hi.z, p.z));
        }
        any = true;
    }
    if (!any) return;
    vec3 c = v3_scale(v3_add(lo, hi), 0.5f);
    float radius = v3_len(v3_sub(hi, lo)) * 0.5f + 1e-3f;
    vec3 l = v3_norm(v3(v->shade.light_dir[0], v->shade.light_dir[1], v->shade.light_dir[2]));
    if (v3_len(l) < 0.5f) l = v3(0.57735f, 0.57735f, 0.57735f);
    vec3 up = fabsf(l.z) > 0.95f ? v3(0, 1, 0) : v3(0, 0, 1);
    mat4 view = mat4_look_at(v3_add(c, v3_scale(l, radius * 2.0f)), c, up);
    mat4 proj = mat4_ortho(-radius, radius, -radius, radius, radius * 0.5f, radius * 3.5f);
    ov->shadow_vp = mat4_mul(proj, view);
    ov->shadow_dir = l;
    ov->shadow_bias = 2.0f * radius / (float)SHADOW_SIZE * 1.5f; // the normal offset: 1.5 texels
    begin_pass(cmd, ov->shadow_pass, ov->shadow_fb, SHADOW_SIZE, SHADOW_SIZE, 0);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, ov->shadow_pipe);
    draw_prepass_meshes(r, cmd, s, v, edit, ov->shadow_vp, PP_ALL, ov->shadow_pipe, ov->shadow_sc);
    grass_gpu_draw_shadow(r->grass, ctx, cmd, s, v, ov->shadow_pass, ov->shadow_vp); // the grass blades cast it too
    crowd_gpu_draw_shadow(r->crowd, ctx, cmd, s, v, ov->shadow_pass, ov->shadow_vp); // and the crowds' agents
    vkCmdEndRenderPass(cmd);
    ov->shadow_valid = true;
}

static void view_prepass(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, Scene* s, const View3D* v, int slot,
                         const EditOverlay* edit);

void renderer_view_prepass(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, Scene* s, const View3D* v, int slot,
                           const EditOverlay* edit) {
    bool local = rnd_local_begin(s, v); // Local View: only its objects
    view_prepass(r, ctx, cmd, s, v, slot, edit);
    rnd_dof_view(r, ctx, cmd, s, v, slot, edit); // looking through a camera with depth of field: the scene, blurred
    if (r->gpencil) // the view's Grease Pencil into its layer target, laid over the scene in the main pass
        gp_view_prepass(r->gpencil, r, ctx, cmd, s, v, slot, edit ? edit->gp_live : NULL,
                        edit && edit->gp_onion && v->show_gp_onion);
    rnd_local_end(s, local);
}

static void view_prepass(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, Scene* s, const View3D* v, int slot,
                         const EditOverlay* edit) {
    RendererOverlay* ov = r->ov;
    if (!ov || slot < 0 || slot >= RENDERER_VIEW_SLOTS) return;
    double t0 = tl_time_seconds();
    renderer_overlay_frame(r, ctx);
    ViewTargets* t = &ov->targets[slot];
    int mode = edit ? edit->mode : MODE_OBJECT;
    bool editing = mode == MODE_EDIT && edit && edit->object >= 0;
    OverlayVis vis = overlay_visibility(&v->ov, &v->shade, v->show_grid, v->show_bones, v->shading, v->xray, editing);
    int px, py, pw, ph;
    renderer_view_pixels(v, &px, &py, &pw, &ph);
    if (pw < 1 || ph < 1) return;
    t->used = ctx->frame_number;
    if (vis.outline && any_selected_solid(r, s, v, edit) && ensure_targets(ov, ctx, t, (uint32_t)pw, (uint32_t)ph, false)) {
        begin_pass(cmd, ov->sel_pass, t->sel_fb, t->w, t->h, 1);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, ov->sel);
        draw_prepass_meshes(r, cmd, s, v, edit, v->viewproj, PP_SELECTED, ov->sel, ov->sel_sc);
        vkCmdEndRenderPass(cmd);
        t->sel_frame = frame_tag(ctx);
    }
    if (vis.shadow) shadow_pass(r, ctx, cmd, s, v, edit);
    if ((vis.shade_outline || vis.cavity || vis.shadow || vol_render_wants_depth(r->volumes, s, v)) && any_solid(r, s, v, edit) &&
        ensure_targets(ov, ctx, t, (uint32_t)pw, (uint32_t)ph, true)) {
        begin_pass(cmd, ov->geom_pass, t->geom_fb, t->w, t->h, 2);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, ov->geom);
        draw_prepass_meshes(r, cmd, s, v, edit, v->viewproj, PP_ALL, ov->geom, ov->geom_sc);
        vkCmdEndRenderPass(cmd);
        t->geom_frame = frame_tag(ctx);
    }
    r->prepass_ms += (tl_time_seconds() - t0) * 1000.0;
}

// ---------------------------------------------------------------------------
// Full-screen passes in the main render pass
// ---------------------------------------------------------------------------

static void bind_comp(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, int slot) {
    RendererOverlay* ov = r->ov;
    ViewTargets* t = &ov->targets[slot];
    uint64_t now = frame_tag(ctx);
    bool sel = t->sel_frame == now, geom = t->geom_frame == now;
    VkDescriptorImageInfo img[5] = {
        { ov->nearest, sel ? t->sel_id.view : ov->dummy_uint.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { ov->nearest, sel ? t->sel_depth.view : ov->dummy_depth.view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL },
        { ov->nearest, geom ? t->geom_id.view : ov->dummy_uint.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { ov->nearest, geom ? t->geom_nrm.view : ov->dummy_rgba.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { ov->nearest, geom ? t->geom_depth.view : ov->dummy_depth.view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL },
    };
    VkDescriptorSet set = t->set[ctx->frame];
    VkWriteDescriptorSet w[5];
    for (int i = 0; i < 5; i++) {
        memset(&w[i], 0, sizeof w[i]);
        w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[i].dstSet = set;
        w[i].dstBinding = (uint32_t)i;
        w[i].descriptorCount = 1;
        w[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w[i].pImageInfo = &img[i];
    }
    if (t->set_written[ctx->frame] != now) { // once a frame: after binding, an update would invalidate the commands
        vkUpdateDescriptorSets(ctx->device, 5, w, 0, NULL);
        t->set_written[ctx->frame] = now;
    }
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, ov->comp_layout, 1, 1, &set, 0, NULL);
}

static void comp_draw(Renderer* r, VkCommandBuffer cmd, int mode) {
    float push[4] = { (float)mode, 0, 0, 0 };
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->ov->comp[mode]);
    vkCmdPushConstants(cmd, r->ov->comp_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof push, push);
    vkCmdDraw(cmd, 3, 1, 0, 0);
}

bool rnd_effects(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, int slot, const OverlayVis* vis) {
    RendererOverlay* ov = r->ov;
    if (!ov || slot < 0 || slot >= RENDERER_VIEW_SLOTS || ov->targets[slot].geom_frame != frame_tag(ctx)) return false;
    bind_comp(r, ctx, cmd, slot);
    if (vis->cavity || (vis->shadow && ov->shadow_valid)) comp_draw(r, cmd, 2);
    if (vis->shade_outline) comp_draw(r, cmd, 3);
    return true;
}

VkImageView rnd_view_scene_depth(Renderer* r, VkCtx* ctx, int slot) {
    RendererOverlay* ov = r->ov;
    if (!ov || slot < 0 || slot >= RENDERER_VIEW_SLOTS || ov->targets[slot].geom_frame != frame_tag(ctx)) return VK_NULL_HANDLE;
    return ov->targets[slot].geom_depth.view;
}

bool rnd_selection_outline(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, int slot) {
    RendererOverlay* ov = r->ov;
    if (!ov || slot < 0 || slot >= RENDERER_VIEW_SLOTS || ov->targets[slot].sel_frame != frame_tag(ctx)) return false;
    bind_comp(r, ctx, cmd, slot);
    comp_draw(r, cmd, 0);
    comp_draw(r, cmd, 1);
    return true;
}

void rnd_world_background(Renderer* r, VkCommandBuffer cmd) {
    if (!r->ov) return;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->ov->world);
    vkCmdDraw(cmd, 3, 1, 0, 0);
}

void rnd_view_background(Renderer* r, VkCommandBuffer cmd, const View3D* v, const ViewImage* img, const float bg[3]) {
    if (!r->ov) return;
    int px, py, pw, ph;
    renderer_view_pixels(v, &px, &py, &pw, &ph);
    float push[12] = { (float)px, (float)py, (float)pw, (float)ph, 0, 0, 0, 0, bg[0], bg[1], bg[2], 1.0f };
    bool has = img && img->set;
    if (has) {
        push[4] = img->u;
        push[5] = img->v;
        push[6] = 1.0f;
    }
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->ov->image);
    // The image's own set (the ImGui texture), or a stand-in the shader doesn't read: the binding must be valid
    VkDescriptorSet sets[2] = { has ? img->set : r->ov->img_dummy, r->ov->smp_set };
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->ov->img_layout, 0, 2, sets, 0, NULL);
    vkCmdPushConstants(cmd, r->ov->img_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof push, push);
    vkCmdDraw(cmd, 3, 1, 0, 0);
}

// ---------------------------------------------------------------------------
// Per-mesh caches: material slots, wireframe threshold, Edit Mode normals
// ---------------------------------------------------------------------------

bool rnd_slot_ranges(Renderer* r, VkCtx* ctx, const Mesh* m, VkBuffer* ibo, const uint32_t** first, const uint32_t** count) {
    RendererOverlay* ov = r->ov;
    if (!ov || !m->rindex_count) return false;
    MeshCache* c = cache_get(ov, m, 0);
    if (!c) return false;
    // The triangles grouped by slot depend on the topology and the faces' slots, not on the positions: the revision
    // (every frame of a deformed mesh) rebuilt and uploaded this index buffer each frame, and freed the last one (most
    // of renderer_collect_garbage's ~3 ms a frame in a character with many materials). The slots by their contents.
    uint64_t slots = 1469598103934665603ull;
    if (m->face_mat) {
        const uint16_t* fm = m->face_mat;
        uint32_t nf = m->face_count, i = 0;
        for (; i + 4 <= nf; i += 4) {
            uint64_t w;
            memcpy(&w, fm + i, sizeof w);
            slots = (slots ^ w) * 1099511628211ull;
        }
        for (; i < nf; i++) slots = (slots ^ fm[i]) * 1099511628211ull;
    }
    uint64_t parts[6] = { m->rindex_count, m->topo_stamp, (uint64_t)(uintptr_t)m->face_mat, slots, m->tri_count,
                          (uint64_t)(uintptr_t)m->tri_face };
    uint64_t key = mix_key(parts, 6);
    c->used = ctx->frame_number;
    if (c->key != key || !c->buf.buffer) {
        rnd_defer_destroy(r, ctx, &c->buf);
        uint32_t* idx = malloc(sizeof(uint32_t) * m->rindex_count);
        if (!idx) return false;
        viewtex_group_triangles(m, idx, c->first, c->slot_count);
        bool ok = gpu_buffer_create(ctx, &c->buf, idx, sizeof(uint32_t) * m->rindex_count, VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
        free(idx);
        if (!ok) return false;
        c->key = key;
    }
    *ibo = c->buf.buffer;
    *first = c->first;
    *count = c->slot_count;
    return true;
}

// IEEE half of a float (round to nearest; overflow to infinity, tiny values to zero: colors and factors)
static uint16_t half_of(float f) {
    uint32_t x;
    memcpy(&x, &f, sizeof x);
    uint32_t sign = (x >> 16) & 0x8000u;
    int32_t e = (int32_t)((x >> 23) & 0xff) - 127 + 15;
    uint32_t mant = x & 0x7fffffu;
    if (((x >> 23) & 0xff) == 0xff) return (uint16_t)(sign | 0x7c00u | (mant ? 0x200u : 0u));
    if (e >= 31) return (uint16_t)(sign | 0x7c00u);
    if (e <= 0) return (uint16_t)sign;
    uint32_t h = sign | (uint32_t)e << 10 | mant >> 13;
    if (mant & 0x1000u) h++; // rounds (a carry into the exponent is still right)
    return (uint16_t)h;
}

// One Material Preview attribute of a mesh: the named one (or, for a color with no name, the first color attribute) of
// the drawn mesh or its base, the one written last
static const MeshAttr* mp_attr(const Mesh* m, const Mesh* base, const char* name, bool color, const Mesh** owner) {
    if (name[0]) return mesh_attr_pick(m, base, name, owner);
    if (!color) return NULL;
    const MeshAttr* a = mesh_attr_first_color(m);
    const MeshAttr* b = base && base != m && base->loop_count == m->loop_count && base->vert_count == m->vert_count
                            ? mesh_attr_first_color(base) : NULL;
    *owner = m;
    if (b && (!a || b->revision > a->revision)) a = b, *owner = base;
    return a;
}

bool rnd_uv_buffer(Renderer* r, VkCtx* ctx, const Mesh* m, const Mesh* base, bool make, VkBuffer* vb) {
    RendererOverlay* ov = r->ov;
    if (!ov || !m->rvert_count) return false;
    MeshCache* c = cache_get(ov, m, 16); // kind 16: past the normals' (2 + kind)
    if (!c) return false;
    int na;
    const char (*names)[64];
    const bool* colors;
    rnd_mp_attr_names(r, &na, &names, &colors);
    const MeshAttr* at[MATPREVIEW_ATTRS] = { 0 };
    const Mesh* own[MATPREVIEW_ATTRS] = { 0 };
    uint64_t parts[6 + 3 * MATPREVIEW_ATTRS] = { m->uv_revision, m->rvert_count, m->topo_stamp, (uint64_t)(uintptr_t)m->uv,
                                                 m->loop_count };
    bool pointy[MATPREVIEW_ATTRS] = { 0 }; // the Geometry node's Pointiness (computed here, from the mesh drawn)
    for (int k = 0; k < na && k < MATPREVIEW_ATTRS; k++) {
        pointy[k] = !colors[k] && strcmp(names[k], RENDER_ATTR_POINTINESS) == 0;
        if (pointy[k]) { // it follows the positions: edited vertices (Edit Mode) and deformations compute it again
            uint64_t moved[4] = { m->revision, m->ov_pos_serial, m != base && base ? base->deform_serial : 0, (uint64_t)(uintptr_t)m->co };
            parts[5 + 3 * MATPREVIEW_ATTRS] = mix_key(moved, 4) | 1;
        }
        at[k] = pointy[k] ? NULL : mp_attr(m, base, names[k], colors[k], &own[k]);
        parts[5 + k * 3] = (uint64_t)(uintptr_t)at[k];
        parts[6 + k * 3] = at[k] ? at[k]->revision : 0;
        uint64_t h = 1469598103934665603ull; // the name: another material reads another attribute
        for (const char* p = names[k]; *p; p++) h = (h ^ (uint8_t)*p) * 1099511628211ull;
        parts[7 + k * 3] = h ^ (uint64_t)colors[k];
    }
    uint64_t key = mix_key(parts, 6 + 3 * MATPREVIEW_ATTRS);
    c->used = ctx->frame_number;
    if (c->key != key || !c->buf.buffer) {
        if (!make) return false; // drawing (inside the render pass): renderer_prepare makes it
        uint8_t* buf = calloc(m->rvert_count, RND_MP_CORNER_BYTES); // render vertex i = loop i
        if (!buf) return false;
        const uint16_t miss[4] = { 0, 0, 0, 0x3c00 }; // 0 0 0 1
        for (uint32_t i = 0; i < m->rvert_count; i++) {
            uint8_t* o = buf + (size_t)i * RND_MP_CORNER_BYTES;
            if (m->uv && i < m->loop_count) memcpy(o, m->uv[i], sizeof(float) * 2);
            memcpy(o + 8, miss, sizeof miss);
            memcpy(o + 16, miss, sizeof miss);
        }
        float* point = NULL;
        for (int k = 0; k < MATPREVIEW_ATTRS; k++) {
            if (pointy[k]) {
                point = malloc(sizeof *point * ((size_t)m->vert_count + 1));
                if (!point) continue; // reads as missing
                mesh_pointiness(m, point);
                for (uint32_t l = 0; l < m->loop_count && l < m->rvert_count; l++) {
                    uint16_t p = half_of(point[m->loops[l]]);
                    uint16_t h[4] = { p, p, p, half_of(1.0f) };
                    memcpy(buf + (size_t)l * RND_MP_CORNER_BYTES + 8 + k * 8, h, sizeof h);
                }
                free(point);
                continue;
            }
            if (!at[k]) continue;
            for (uint32_t f = 0; f < m->face_count; f++)
                for (uint32_t l = m->face_start[f]; l < m->face_start[f] + m->face_size[f] && l < m->rvert_count; l++) {
                    float v[4];
                    mesh_attr_corner_value(own[k], at[k], f, l, v);
                    uint16_t h[4] = { half_of(v[0]), half_of(v[1]), half_of(v[2]), half_of(v[3]) };
                    memcpy(buf + (size_t)l * RND_MP_CORNER_BYTES + 8 + k * 8, h, sizeof h);
                }
        }
        VkDeviceSize size = (VkDeviceSize)RND_MP_CORNER_BYTES * m->rvert_count;
        bool ok = rnd_device_buffer_min(r, ctx, &c->buf, size, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT) &&
                  rnd_upload_data(r, ctx, c->buf.buffer, 0, buf, size);
        free(buf);
        if (!ok) return false;
        c->key = key;
    }
    *vb = c->buf.buffer;
    return true;
}

bool rnd_wire_edges(Renderer* r, VkCtx* ctx, const Mesh* m, float threshold, VkBuffer* ibo, uint32_t* index_count) {
    RendererOverlay* ov = r->ov;
    if (!ov || !m->edge_count) return false;
    MeshCache* c = cache_get(ov, m, 1);
    if (!c) return false;
    uint32_t q = (uint32_t)(threshold * 1000.0f + 0.5f);
    uint64_t parts[5] = { m->revision, m->edge_count, m->topo_stamp, q, m->deform_serial };
    uint64_t key = mix_key(parts, 5);
    c->used = ctx->frame_number;
    if (c->key != key || !c->buf.buffer) {
        rnd_defer_destroy(r, ctx, &c->buf);
        uint32_t* keep = malloc(sizeof(uint32_t) * m->edge_count);
        uint32_t (*pairs)[2] = malloc(sizeof *pairs * m->edge_count);
        if (!keep || !pairs) {
            free(keep);
            free(pairs);
            return false;
        }
        uint32_t n = overlay_wire_edges(m, threshold, keep);
        for (uint32_t i = 0; i < n; i++) memcpy(pairs[i], m->edges[keep[i]], sizeof pairs[i]);
        bool ok = n && gpu_buffer_create(ctx, &c->buf, pairs, sizeof pairs[0] * n, VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
        free(keep);
        free(pairs);
        c->count = ok ? n * 2 : 0;
        c->key = key;
        if (!ok) return false;
    }
    *ibo = c->buf.buffer;
    *index_count = c->count;
    return c->count > 0;
}

typedef struct NormalJob {
    const Mesh* m;
    const MeshAdjacency* adj;
    LineVertex* out;
    float size;
    int kind; // 0 vertex normals, 1 face normals, 2 corner normals
    const float* col;
} NormalJob;

#define NORMAL_CHUNK 16384

static uint32_t normal_count(const Mesh* m, int kind) {
    return kind == 0 ? m->vert_count : kind == 1 ? m->face_count : m->rvert_count;
}

static void normals_chunk(void* arg, int ci) {
    NormalJob* j = arg;
    const Mesh* m = j->m;
    uint32_t n = normal_count(m, j->kind);
    uint32_t a = (uint32_t)ci * NORMAL_CHUNK, b = a + NORMAL_CHUNK < n ? a + NORMAL_CHUNK : n;
    for (uint32_t i = a; i < b; i++) {
        vec3 p, nrm = v3(0, 0, 0);
        if (j->kind == 0) {
            p = m->co[i];
            for (uint32_t k = j->adj->start[i]; k < j->adj->start[i + 1]; k++) nrm = v3_add(nrm, mesh_face_normal(m, j->adj->face[k]));
            nrm = v3_len(nrm) > 1e-12f ? v3_norm(nrm) : v3(0, 0, 1);
        } else if (j->kind == 1) {
            p = mesh_face_center(m, i);
            nrm = mesh_face_normal(m, i);
        } else { // the corners' (split) normals: the render vertices'
            p = v3(m->rverts[i].pos[0], m->rverts[i].pos[1], m->rverts[i].pos[2]);
            nrm = v3(m->rverts[i].nrm[0], m->rverts[i].nrm[1], m->rverts[i].nrm[2]);
        }
        vec3 q = v3_add(p, v3_scale(nrm, j->size));
        LineVertex va = { { p.x, p.y, p.z }, { j->col[0], j->col[1], j->col[2], j->col[3] } };
        LineVertex vb = { { q.x, q.y, q.z }, { j->col[0], j->col[1], j->col[2], j->col[3] } };
        j->out[(size_t)i * 2] = va;
        j->out[(size_t)i * 2 + 1] = vb;
    }
}

// Lines of the Edit Mode's vertex (kind 0), face (1) or corner (2) normals of the edited mesh, rebuilt when the shape or
// the size changes (Blender's normal display: object space, `size` long).
bool rnd_normal_lines(Renderer* r, VkCtx* ctx, Mesh* m, int kind, float size, uint64_t shape_key, VkBuffer* vb,
                      uint32_t* vcount) {
    RendererOverlay* ov = r->ov;
    if (!ov) return false;
    uint32_t n = normal_count(m, kind);
    if (!n) return false;
    MeshCache* c = cache_get(ov, m, 2 + kind);
    if (!c) return false;
    uint32_t qs;
    memcpy(&qs, &size, sizeof qs);
    uint64_t parts[5] = { shape_key, n, m->topo_stamp, qs, (uint64_t)kind };
    uint64_t key = mix_key(parts, 5);
    c->used = ctx->frame_number;
    if (c->key != key || !c->buf.buffer) {
        rnd_defer_destroy(r, ctx, &c->buf);
        // Blender's theme: vertex normals blue, split normals violet, face normals cyan
        static const float vcol[4] = { 0.13f, 0.59f, 0.97f, 1.0f }, fcol[4] = { 0.13f, 0.86f, 0.86f, 1.0f },
                           lcol[4] = { 0.86f, 0.46f, 1.0f, 1.0f };
        NormalJob j = { m, kind == 0 ? mesh_adjacency(m) : NULL, malloc(sizeof(LineVertex) * 2 * (size_t)n), size, kind,
                        kind == 0 ? vcol : kind == 1 ? fcol : lcol };
        if (!j.out || (kind == 0 && !j.adj)) {
            free(j.out);
            return false;
        }
        int chunks = (int)((n + NORMAL_CHUNK - 1) / NORMAL_CHUNK);
        if (chunks > 1) tl_parallel_for(chunks, normals_chunk, &j);
        else normals_chunk(&j, 0);
        bool ok = gpu_buffer_create(ctx, &c->buf, j.out, sizeof(LineVertex) * 2 * (size_t)n, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
        free(j.out);
        if (!ok) return false;
        c->key = key;
        c->count = n * 2;
    }
    *vb = c->buf.buffer;
    *vcount = c->count;
    return true;
}

// ---------------------------------------------------------------------------
// Previews for the UI
// ---------------------------------------------------------------------------

VkDescriptorSet renderer_preview_texture(Renderer* r, int kind, int index, float uv[4]) {
    RendererOverlay* ov = r->ov;
    if (!ov || !ov->preview.view) return VK_NULL_HANDLE;
    if (!ov->preview_imgui) ov->preview_imgui = ImGui_ImplVulkan_AddTexture(ov->preview.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    int base = kind == 0 ? 0 : kind == 1 ? matcap_count() : matcap_count() + studio_light_count();
    int n = kind == 0 ? matcap_count() : kind == 1 ? studio_light_count() : studio_hdri_count();
    int k = base + (index < 0 ? 0 : index >= n ? n - 1 : index);
    float cw = (float)PREVIEW_CELL / (float)ov->preview.w, ch = (float)PREVIEW_CELL / (float)ov->preview.h;
    uv[0] = (float)(k % PREVIEW_COLS) * cw;
    uv[1] = (float)(k / PREVIEW_COLS) * ch;
    uv[2] = uv[0] + cw;
    uv[3] = uv[1] + ch;
    return ov->preview_imgui;
}

void rnd_set_scene_world(Renderer* r, VkCtx* ctx, const StudioHdri* h, const float* map, uint64_t key, float exposure) {
    RendererOverlay* ov = r->ov;
    if (!ov) return;
    ov->scene_hdri_ok = h != NULL;
    if (h) ov->scene_hdri = *h;
    ov->scene_exposure = exposure;
    if (!map || (ov->world_map.image && key == ov->world_map_key)) return;
    // a new World: its map in half floats (RGBA16F), the old one released once no frame reads it
    int w = WORLD_PREVIEW_SKY_W, hh = WORLD_PREVIEW_SKY_H;
    uint16_t* t = malloc(sizeof(uint16_t) * 4 * (size_t)w * hh);
    if (!t) return;
    for (size_t i = 0; i < (size_t)w * hh; i++) {
        for (int k = 0; k < 3; k++) t[i * 4 + k] = tex_f32_to_f16(fminf(map[i * 3 + k], 65000.0f));
        t[i * 4 + 3] = tex_f32_to_f16(1.0f);
    }
    release_image_later(ov, ctx, &ov->world_map, NULL);
    if (upload_texels(ctx, &ov->world_map, t, (uint32_t)w, (uint32_t)hh, 1, VK_FORMAT_R16G16B16A16_SFLOAT, 8))
        ov->world_map_key = key;
    free(t);
    for (int i = 0; i < TL_FRAMES_IN_FLIGHT; i++) ov->set_frame[i] = 0; // each frame's set reads the new map
}

void rnd_set_view_fog(Renderer* r, const FogSettings* f) {
    RendererOverlay* ov = r->ov;
    if (!ov) return;
    ov->view_fog_on = f != NULL;
    if (f) ov->view_fog = *f;
}

// Volume objects in the 3D viewport (renderer.h's vol_render_*): each visible volume object's bricks (volume_object_
// display: a smoke simulation's frame or a VDB's grids) uploaded into a 3D texture (RGBA16F: density, temperature,
// fuel, flame) once per change, and its box ray marched by shaders/volume_view.frag over what is drawn, ending at the
// meshes inside it (the view's depth from the geometry prepass), self-shadowed toward one light.
//
// The texture spans the occupied bricks; the upload copies the bricks straight from the packed data (one region each)
// after clearing the image, so empty space costs nothing on the CPU. One image per frame in flight (the slot's fence
// has passed when the frame starts: no image is written while a frame in flight samples it).
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "node_preview.h"
#include "render.h"
#include "render_tables.h"
#include "renderer.h"
#include "renderer_internal.h"
#include "scene.h"
#include "smoke_gpu.h"
#include "tasks.h"
#include "smoke_sim.h"
#include "volume_object.h"
#include "kernel/kernel_types.h"

static const uint32_t vview_vert_spv[] =
#include "volume_view.vert.inc"
    ;
static const uint32_t vview_frag_spv[] =
#include "volume_view.frag.inc"
    ;

#define VV_MAX_ENTRIES 32
#define VV_MAX_DRAWS 64 // per frame
#define VV_UBO_STRIDE 512
#define VV_RAMP_W 256
#define VV_RAMP_ROWS SMOKE_FIRE_COUNT

typedef struct VolUbo { // shaders/volume_view.glsl
    float tex_to_clip[16];
    float clip_to_tex[16];
    float tex_to_world[16];
    float viewport[4];
    float dim[4];
    float light_dir[4];
    float light_color[4];
    float ambient[4];
    float smoke[4];
    float flame[4];
    float mode[4];        // x: 1 a material's volume (vol: albedo rgb + extinction, vol_emit: emission); y: more lights
    float more_dir[3][4]; // S11: the scene's next lights
    float more_color[3][4];
} VolUbo;

typedef struct VolTex {
    VkImage image;
    VkDeviceMemory memory;
    VkImageView view;
    int dim[3];
    int lo[3];            // virtual cell of texel 0
    uint64_t key;         // what it holds (0: nothing)
    bool valid;
    GpuBuffer staging;
    void* staging_map;
    VkDescriptorSet set;  // set 1: this image + the ramp
} VolTex;

// A mesh with a volume material (Material Preview): its volume baked over the object's box on the CPU (render.h's
// RenderShaderEval) into two 3D textures, one copy per frame in flight.
typedef struct MatVolTex {
    VkImage image[2];
    VkDeviceMemory memory[2];
    VkImageView view[2];
    int dim[3];
    uint64_t key;
    bool valid;
    GpuBuffer staging;
    void* staging_map;
    VkDescriptorSet set;
} MatVolTex;

typedef struct MatVolEntry {
    bool used;
    int object;
    uint64_t key, seen;   // what data holds (0: nothing), the frame it was last wanted
    int dim[3];
    uint16_t* data;       // half floats: dim voxels x 8 (albedo rgb, extinction; emission rgb, 0)
    vec3 bmin, bmax;      // the object-space box
    MatVolTex tex[TL_FRAMES_IN_FLIGHT];
} MatVolEntry;
#define VV_MAX_MATVOL 16
struct VolView;
static void matvol_free(struct VolView* vv, VkCtx* ctx, MatVolEntry* me);

typedef struct VolEntry {
    uint32_t uid;
    bool used;
    uint64_t seen;        // the frame it was last drawn
    VolTex tex[TL_FRAMES_IN_FLIGHT];
} VolEntry;

struct VolView {
    VkDescriptorSetLayout set0, set1;
    VkPipelineLayout layout;
    VkPipeline pipeline;
    VkDescriptorPool pool;
    VkSampler linear, nearest;
    VkImage ramp_image;
    VkDeviceMemory ramp_memory;
    VkImageView ramp_view;
    bool ramp_ready;
    GpuBuffer ramp_staging;
    VkImage dummy_depth;  // 1x1 R32 (no depth bound)
    VkDeviceMemory dummy_memory;
    VkImageView dummy_view;
    bool dummy_ready;
    GpuBuffer ubo[TL_FRAMES_IN_FLIGHT];
    void* ubo_map[TL_FRAMES_IN_FLIGHT];
    uint32_t ubo_used[TL_FRAMES_IN_FLIGHT];
    uint64_t ubo_frame[TL_FRAMES_IN_FLIGHT];
    // set 0 per (view slot, frame): the block + the depth
    VkDescriptorSet view_set[RENDERER_VIEW_SLOTS][TL_FRAMES_IN_FLIGHT];
    VkImageView view_set_depth[RENDERER_VIEW_SLOTS][TL_FRAMES_IN_FLIGHT];
    uint64_t view_set_frame[RENDERER_VIEW_SLOTS][TL_FRAMES_IN_FLIGHT];
    VolEntry entry[VV_MAX_ENTRIES];
    MatVolEntry matvol[VV_MAX_MATVOL];
    struct SmokeGpu* smoke; // the simulations' device (the renderer's), made on first use (make_smoke_gpu)
    VkCtx* smoke_ctx;
    GpuBuffer box_lines;    // the unit cube's 12 edges (LineVertex)
    bool ok;
    double upload_ms;
};

static bool image_create(VkCtx* ctx, VkImageType type, VkFormat fmt, uint32_t w, uint32_t h, uint32_t d, VkImageUsageFlags usage,
                         VkImage* img, VkDeviceMemory* mem, VkImageView* view) {
    VkImageCreateInfo ii = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    ii.imageType = type;
    ii.format = fmt;
    ii.extent.width = w;
    ii.extent.height = h;
    ii.extent.depth = d;
    ii.mipLevels = 1;
    ii.arrayLayers = 1;
    ii.samples = VK_SAMPLE_COUNT_1_BIT;
    ii.tiling = VK_IMAGE_TILING_OPTIMAL;
    ii.usage = usage;
    ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(ctx->device, &ii, NULL, img) != VK_SUCCESS) return false;
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(ctx->device, *img, &req);
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = vkctx_find_memory(ctx, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (vkAllocateMemory(ctx->device, &ai, NULL, mem) != VK_SUCCESS) {
        vkDestroyImage(ctx->device, *img, NULL);
        *img = VK_NULL_HANDLE;
        return false;
    }
    vkBindImageMemory(ctx->device, *img, *mem, 0);
    VkImageViewCreateInfo vi = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    vi.image = *img;
    vi.viewType = type == VK_IMAGE_TYPE_3D ? VK_IMAGE_VIEW_TYPE_3D : VK_IMAGE_VIEW_TYPE_2D;
    vi.format = fmt;
    vi.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    vi.subresourceRange.levelCount = 1;
    vi.subresourceRange.layerCount = 1;
    if (vkCreateImageView(ctx->device, &vi, NULL, view) != VK_SUCCESS) {
        vkDestroyImage(ctx->device, *img, NULL);
        vkFreeMemory(ctx->device, *mem, NULL);
        *img = VK_NULL_HANDLE;
        return false;
    }
    return true;
}

static void image_destroy(VkCtx* ctx, VkImage* img, VkDeviceMemory* mem, VkImageView* view) {
    if (*view) vkDestroyImageView(ctx->device, *view, NULL);
    if (*img) vkDestroyImage(ctx->device, *img, NULL);
    if (*mem) vkFreeMemory(ctx->device, *mem, NULL);
    *view = VK_NULL_HANDLE;
    *img = VK_NULL_HANDLE;
    *mem = VK_NULL_HANDLE;
}

static void barrier(VkCommandBuffer cmd, VkImage img, VkImageLayout from, VkImageLayout to, VkAccessFlags src_a, VkAccessFlags dst_a,
                    VkPipelineStageFlags src, VkPipelineStageFlags dst) {
    VkImageMemoryBarrier b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
    b.oldLayout = from;
    b.newLayout = to;
    b.srcAccessMask = src_a;
    b.dstAccessMask = dst_a;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = img;
    b.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    b.subresourceRange.levelCount = 1;
    b.subresourceRange.layerCount = 1;
    vkCmdPipelineBarrier(cmd, src, dst, 0, 0, NULL, 0, NULL, 1, &b);
}

// --- Setup -----------------------------------------------------------------------------------------------------------

static VkPipeline make_pipeline(VkCtx* ctx, VkPipelineLayout layout) {
    VkShaderModule v = rnd_make_module(ctx->device, vview_vert_spv, sizeof vview_vert_spv);
    VkShaderModule f = rnd_make_module(ctx->device, vview_frag_spv, sizeof vview_frag_spv);
    VkPipelineShaderStageCreateInfo st[2] = { { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO },
                                              { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO } };
    st[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    st[0].module = v;
    st[0].pName = "main";
    st[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    st[1].module = f;
    st[1].pName = "main";
    VkPipelineVertexInputStateCreateInfo vi = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
    vp.viewportCount = 1;
    vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE; // the fragment keeps only the exit face (robust to the winding and inside the box)
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rs.lineWidth = 1.0f;
    rs.depthClampEnable = VK_FALSE;
    VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
    ms.rasterizationSamples = vkctx_samples_for(ctx->render_pass); // the window's MSAA
    VkPipelineDepthStencilStateCreateInfo ds = { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
    ds.depthTestEnable = VK_FALSE;
    ds.depthWriteEnable = VK_FALSE;
    VkPipelineColorBlendAttachmentState blend = { 0 };
    blend.colorWriteMask = 0xF;
    blend.blendEnable = VK_TRUE; // premultiplied
    blend.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
    blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend.colorBlendOp = VK_BLEND_OP_ADD;
    blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend.alphaBlendOp = VK_BLEND_OP_ADD;
    VkPipelineColorBlendStateCreateInfo cb = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
    cb.attachmentCount = 1;
    cb.pAttachments = &blend;
    VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dy = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
    dy.dynamicStateCount = 2;
    dy.pDynamicStates = dyn;
    VkGraphicsPipelineCreateInfo ci = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
    ci.stageCount = 2;
    ci.pStages = st;
    ci.pVertexInputState = &vi;
    ci.pInputAssemblyState = &ia;
    ci.pViewportState = &vp;
    ci.pRasterizationState = &rs;
    ci.pMultisampleState = &ms;
    ci.pDepthStencilState = &ds;
    ci.pColorBlendState = &cb;
    ci.pDynamicState = &dy;
    ci.layout = layout;
    ci.renderPass = ctx->render_pass;
    VkPipeline p = VK_NULL_HANDLE;
    vkCreateGraphicsPipelines(ctx->device, VK_NULL_HANDLE, 1, &ci, NULL, &p);
    vkDestroyShaderModule(ctx->device, v, NULL);
    vkDestroyShaderModule(ctx->device, f, NULL);
    return p;
}

static SmokeGpu* make_smoke_gpu(void* user) {
    VolView* vv = user;
    char err[256] = "";
    VkCtx* ctx = vv->smoke_ctx;
    vv->smoke = smoke_gpu_create(ctx->gpu, ctx->device, ctx->queue, ctx->queue_family, err, sizeof err);
    if (!vv->smoke && err[0]) fprintf(stderr, "[Tlender] fumaça na GPU indisponível (%s)\n", err);
    return vv->smoke;
}

VolView* vol_render_create(VkCtx* ctx) {
    VolView* vv = calloc(1, sizeof *vv);
    if (!vv) return NULL;
    VkDescriptorSetLayoutBinding b0[2] = {
        { 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, NULL },
        { 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL } };
    VkDescriptorSetLayoutBinding b1[3] = { { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL },
                                           { 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL },
                                           { 2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL } };
    VkDescriptorSetLayoutCreateInfo li = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    li.bindingCount = 2;
    li.pBindings = b0;
    bool ok = vkCreateDescriptorSetLayout(ctx->device, &li, NULL, &vv->set0) == VK_SUCCESS;
    li.bindingCount = 3;
    li.pBindings = b1;
    ok = ok && vkCreateDescriptorSetLayout(ctx->device, &li, NULL, &vv->set1) == VK_SUCCESS;
    VkDescriptorSetLayout sets[2] = { vv->set0, vv->set1 };
    VkPipelineLayoutCreateInfo pl = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    pl.setLayoutCount = 2;
    pl.pSetLayouts = sets;
    ok = ok && vkCreatePipelineLayout(ctx->device, &pl, NULL, &vv->layout) == VK_SUCCESS;
    if (ok) vv->pipeline = make_pipeline(ctx, vv->layout);
    ok = ok && vv->pipeline;
    VkDescriptorPoolSize ps[2] = { { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, RENDERER_VIEW_SLOTS * TL_FRAMES_IN_FLIGHT },
                                   { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                     RENDERER_VIEW_SLOTS * TL_FRAMES_IN_FLIGHT + (VV_MAX_ENTRIES + VV_MAX_MATVOL) * TL_FRAMES_IN_FLIGHT * 3 } };
    VkDescriptorPoolCreateInfo pi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    pi.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    pi.maxSets = RENDERER_VIEW_SLOTS * TL_FRAMES_IN_FLIGHT + (VV_MAX_ENTRIES + VV_MAX_MATVOL) * TL_FRAMES_IN_FLIGHT;
    pi.poolSizeCount = 2;
    pi.pPoolSizes = ps;
    ok = ok && vkCreateDescriptorPool(ctx->device, &pi, NULL, &vv->pool) == VK_SUCCESS;
    VkSamplerCreateInfo si = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
    si.magFilter = si.minFilter = VK_FILTER_LINEAR;
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    si.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
    si.maxLod = 0.0f;
    ok = ok && vkCreateSampler(ctx->device, &si, NULL, &vv->linear) == VK_SUCCESS;
    si.magFilter = si.minFilter = VK_FILTER_NEAREST;
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    ok = ok && vkCreateSampler(ctx->device, &si, NULL, &vv->nearest) == VK_SUCCESS;
    ok = ok && image_create(ctx, VK_IMAGE_TYPE_2D, VK_FORMAT_R32G32B32A32_SFLOAT, VV_RAMP_W, VV_RAMP_ROWS, 1,
                            VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, &vv->ramp_image, &vv->ramp_memory, &vv->ramp_view);
    ok = ok && image_create(ctx, VK_IMAGE_TYPE_2D, VK_FORMAT_R32_SFLOAT, 1, 1, 1, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                            &vv->dummy_depth, &vv->dummy_memory, &vv->dummy_view);
    if (ok) {
        float* ramp = malloc(sizeof(float) * 4 * VV_RAMP_W * VV_RAMP_ROWS);
        ok = ramp != NULL;
        for (int r = 0; ok && r < VV_RAMP_ROWS; r++)
            for (int x = 0; x < VV_RAMP_W; x++) {
                float* p = ramp + ((size_t)r * VV_RAMP_W + x) * 4;
                smoke_fire_ramp(r, (float)x / (VV_RAMP_W - 1), p);
                p[3] = 1.0f;
            }
        ok = ok && gpu_buffer_create(ctx, &vv->ramp_staging, ramp, sizeof(float) * 4 * VV_RAMP_W * VV_RAMP_ROWS, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
        free(ramp);
    }
    for (int i = 0; ok && i < TL_FRAMES_IN_FLIGHT; i++) {
        ok = gpu_buffer_create(ctx, &vv->ubo[i], NULL, (VkDeviceSize)VV_UBO_STRIDE * VV_MAX_DRAWS, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT) &&
             vkMapMemory(ctx->device, vv->ubo[i].memory, 0, VK_WHOLE_SIZE, 0, &vv->ubo_map[i]) == VK_SUCCESS;
    }
    if (!ok) {
        fprintf(stderr, "[Tlender] volumes na vista indisponíveis\n");
        vol_render_destroy(vv, ctx);
        return NULL;
    }
    {
        LineVertex lv[24];
        static const int E[12][2] = { { 0, 1 }, { 2, 3 }, { 4, 5 }, { 6, 7 }, { 0, 2 }, { 1, 3 }, { 4, 6 }, { 5, 7 }, { 0, 4 }, { 1, 5 }, { 2, 6 }, { 3, 7 } };
        for (int e = 0; e < 12; e++)
            for (int k = 0; k < 2; k++) {
                int c = E[e][k];
                LineVertex* p = &lv[e * 2 + k];
                p->pos[0] = (float)(c & 1), p->pos[1] = (float)((c >> 1) & 1), p->pos[2] = (float)((c >> 2) & 1);
                p->col[0] = p->col[1] = p->col[2] = p->col[3] = 1.0f;
            }
        gpu_buffer_create(ctx, &vv->box_lines, lv, sizeof lv, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    }
    // The smoke solver's device: made when a simulation first asks for it (its pipelines took ~0.2 s of the startup)
    vv->smoke_ctx = ctx;
    smoke_gpu_set_default_factory(make_smoke_gpu, vv);
    vv->ok = true;
    return vv;
}

static void entry_free(VolView* vv, VkCtx* ctx, VolEntry* e) {
    for (int f = 0; f < TL_FRAMES_IN_FLIGHT; f++) {
        VolTex* t = &e->tex[f];
        image_destroy(ctx, &t->image, &t->memory, &t->view);
        if (t->staging_map) vkUnmapMemory(ctx->device, t->staging.memory);
        gpu_buffer_destroy(ctx, &t->staging);
        if (t->set) vkFreeDescriptorSets(ctx->device, vv->pool, 1, &t->set);
    }
    memset(e, 0, sizeof *e);
}

void vol_render_destroy(VolView* vv, VkCtx* ctx) {
    if (!vv) return;
    vkDeviceWaitIdle(ctx->device);
    for (int k = 0; k < VV_MAX_MATVOL; k++)
        if (vv->matvol[k].used) matvol_free(vv, ctx, &vv->matvol[k]);
    smoke_gpu_set_default_factory(NULL, NULL);
    if (vv->smoke) {
        smoke_gpu_set_default(NULL);
        smoke_gpu_destroy(vv->smoke);
    }
    for (int i = 0; i < VV_MAX_ENTRIES; i++)
        if (vv->entry[i].used) entry_free(vv, ctx, &vv->entry[i]);
    for (int i = 0; i < TL_FRAMES_IN_FLIGHT; i++) {
        if (vv->ubo_map[i]) vkUnmapMemory(ctx->device, vv->ubo[i].memory);
        gpu_buffer_destroy(ctx, &vv->ubo[i]);
    }
    gpu_buffer_destroy(ctx, &vv->ramp_staging);
    gpu_buffer_destroy(ctx, &vv->box_lines);
    image_destroy(ctx, &vv->ramp_image, &vv->ramp_memory, &vv->ramp_view);
    image_destroy(ctx, &vv->dummy_depth, &vv->dummy_memory, &vv->dummy_view);
    if (vv->linear) vkDestroySampler(ctx->device, vv->linear, NULL);
    if (vv->nearest) vkDestroySampler(ctx->device, vv->nearest, NULL);
    if (vv->pool) vkDestroyDescriptorPool(ctx->device, vv->pool, NULL);
    if (vv->pipeline) vkDestroyPipeline(ctx->device, vv->pipeline, NULL);
    if (vv->layout) vkDestroyPipelineLayout(ctx->device, vv->layout, NULL);
    if (vv->set0) vkDestroyDescriptorSetLayout(ctx->device, vv->set0, NULL);
    if (vv->set1) vkDestroyDescriptorSetLayout(ctx->device, vv->set1, NULL);
    free(vv);
}

// --- Per frame ---------------------------------------------------------------------------------------------------------

static bool object_drawn(const Scene* s, const View3D* v, int i) {
    const Object* o = &s->objects[i];
    return o->type == OBJ_VOLUME && o->visible && (!v || v->shading != VP_RENDERED);
}

bool vol_render_wants_depth(const VolView* vv, const Scene* s, const View3D* v) {
    if (!vv || !vv->ok || v->shading == VP_RENDERED || shading_xray(&v->shade, v->shading, v->xray)) return false;
    for (int i = 0; i < s->object_count; i++)
        if (object_drawn(s, v, i)) return true;
    for (int k = 0; v->shading == VP_MATERIAL && k < VV_MAX_MATVOL; k++)
        if (vv->matvol[k].used && vv->matvol[k].data) return true;
    return false;
}

static VolEntry* entry_for(VolView* vv, VkCtx* ctx, uint32_t uid) {
    VolEntry* free_e = NULL;
    for (int i = 0; i < VV_MAX_ENTRIES; i++) {
        if (vv->entry[i].used && vv->entry[i].uid == uid) return &vv->entry[i];
        if (!vv->entry[i].used && !free_e) free_e = &vv->entry[i];
    }
    if (!free_e) { // the one seen longest ago
        free_e = &vv->entry[0];
        for (int i = 1; i < VV_MAX_ENTRIES; i++)
            if (vv->entry[i].seen < free_e->seen) free_e = &vv->entry[i];
        vkDeviceWaitIdle(ctx->device);
        entry_free(vv, ctx, free_e);
    }
    free_e->used = true;
    free_e->uid = uid;
    return free_e;
}

static bool tex_upload(VolView* vv, VkCtx* ctx, VkCommandBuffer cmd, VolTex* t, const SmokePacked* p, uint64_t key) {
    int lo[3], hi[3];
    for (int a = 0; a < 3; a++) lo[a] = hi[a] = p->origin[a];
    for (int b = 1; b < p->count; b++)
        for (int a = 0; a < 3; a++) {
            int o = p->origin[b * 3 + a];
            if (o < lo[a]) lo[a] = o;
            if (o > hi[a]) hi[a] = o;
        }
    int dim[3] = { hi[0] - lo[0] + 8, hi[1] - lo[1] + 8, hi[2] - lo[2] + 8 };
    uint32_t maxd = ctx->gpu_props.limits.maxImageDimension3D;
    if ((uint32_t)dim[0] > maxd || (uint32_t)dim[1] > maxd || (uint32_t)dim[2] > maxd) return false;
    // bricks scattered far apart (a stray leaf of a VDB): a dense image of gigabytes; not shown rather than exhausting the GPU
    if ((double)dim[0] * dim[1] * dim[2] > (double)(1u << 27)) return false;
    // keep the image when it is big enough (grown by bricks: playing a growing plume reallocates rarely)
    if (!t->image || t->dim[0] < dim[0] || t->dim[1] < dim[1] || t->dim[2] < dim[2] ||
        (size_t)t->dim[0] * t->dim[1] * t->dim[2] > 4 * (size_t)dim[0] * dim[1] * dim[2]) {
        image_destroy(ctx, &t->image, &t->memory, &t->view);
        int alloc[3];
        for (int a = 0; a < 3; a++) alloc[a] = dim[a] + 16 > (int)maxd ? dim[a] : dim[a] + 16; // room to grow
        if (!image_create(ctx, VK_IMAGE_TYPE_3D, VK_FORMAT_R16G16B16A16_SFLOAT, (uint32_t)alloc[0], (uint32_t)alloc[1],
                          (uint32_t)alloc[2], VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, &t->image, &t->memory, &t->view))
            return false;
        memcpy(t->dim, alloc, sizeof alloc);
        if (t->set) vkFreeDescriptorSets(ctx->device, vv->pool, 1, &t->set), t->set = VK_NULL_HANDLE;
    }
    if (!t->set) {
        VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
        ai.descriptorPool = vv->pool;
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &vv->set1;
        if (vkAllocateDescriptorSets(ctx->device, &ai, &t->set) != VK_SUCCESS) return false;
        VkDescriptorImageInfo ii[3] = { { vv->linear, t->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
                                        { vv->linear, vv->ramp_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
                                        { vv->linear, t->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } }; // unused
        VkWriteDescriptorSet w[3] = { { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET }, { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET },
                                      { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET } };
        for (int k = 0; k < 3; k++) {
            w[k].dstSet = t->set;
            w[k].dstBinding = (uint32_t)k;
            w[k].descriptorCount = 1;
            w[k].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            w[k].pImageInfo = &ii[k];
        }
        vkUpdateDescriptorSets(ctx->device, 3, w, 0, NULL);
    }
    size_t bytes = (size_t)p->count * SMOKE_BRICK_WORDS * sizeof(uint32_t);
    if (t->staging.size < bytes) {
        if (t->staging_map) vkUnmapMemory(ctx->device, t->staging.memory), t->staging_map = NULL;
        gpu_buffer_destroy(ctx, &t->staging);
        if (!gpu_buffer_create(ctx, &t->staging, NULL, bytes + bytes / 4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT) ||
            vkMapMemory(ctx->device, t->staging.memory, 0, VK_WHOLE_SIZE, 0, &t->staging_map) != VK_SUCCESS)
            return false;
    }
    memcpy(t->staging_map, p->data, bytes);
    VkBufferImageCopy* reg = malloc(sizeof *reg * (size_t)p->count);
    if (!reg) return false;
    for (int b = 0; b < p->count; b++) {
        memset(&reg[b], 0, sizeof reg[b]);
        reg[b].bufferOffset = (VkDeviceSize)b * SMOKE_BRICK_WORDS * sizeof(uint32_t);
        reg[b].bufferRowLength = 8;
        reg[b].bufferImageHeight = 8;
        reg[b].imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        reg[b].imageSubresource.layerCount = 1;
        reg[b].imageOffset.x = p->origin[b * 3] - lo[0];
        reg[b].imageOffset.y = p->origin[b * 3 + 1] - lo[1];
        reg[b].imageOffset.z = p->origin[b * 3 + 2] - lo[2];
        reg[b].imageExtent.width = reg[b].imageExtent.height = reg[b].imageExtent.depth = 8;
    }
    barrier(cmd, t->image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    VkClearColorValue zero = { { 0, 0, 0, 0 } };
    VkImageSubresourceRange range = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    vkCmdClearColorImage(cmd, t->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &range);
    VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
    mb.srcAccessMask = mb.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    vkCmdCopyBufferToImage(cmd, t->staging.buffer, t->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, (uint32_t)p->count, reg);
    free(reg);
    barrier(cmd, t->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    memcpy(t->lo, lo, sizeof lo);
    t->key = key;
    t->valid = true;
    return true;
}


// --- Volume materials of meshes (Material Preview) -----------------------------------------------------------------

static uint16_t to_half(float f) {
    uint32_t x;
    memcpy(&x, &f, sizeof x);
    uint32_t s = (x >> 16) & 0x8000u, e = (x >> 23) & 0xffu, m = x & 0x7fffffu;
    if (e == 0xffu) return (uint16_t)(s | 0x7c00u | (m ? 0x200u : 0));
    int ne = (int)e - 127 + 15;
    if (ne >= 31) return (uint16_t)(s | 0x7c00u);
    if (ne <= 0) return (uint16_t)s; // tiny values: zero
    return (uint16_t)(s | (uint32_t)ne << 10 | m >> 13);
}

typedef struct MatVolBake {
    const RenderShaderEval* e;
    MatVolEntry* entry;
    mat4 model;
} MatVolBake;

static void matvol_bake_slice(void* arg, int z) {
    MatVolBake* b = arg;
    MatVolEntry* me = b->entry;
    vec3 ext = v3_sub(me->bmax, me->bmin);
    for (int y = 0; y < me->dim[1]; y++)
        for (int x = 0; x < me->dim[0]; x++) {
            vec3 pl = v3(me->bmin.x + ext.x * ((float)x + 0.5f) / (float)me->dim[0], me->bmin.y + ext.y * ((float)y + 0.5f) / (float)me->dim[1],
                         me->bmin.z + ext.z * ((float)z + 0.5f) / (float)me->dim[2]);
            float v[7];
            render_shader_eval_volume(b->e, mat4_mul_point(b->model, pl), v);
            uint16_t* o = me->data + (((size_t)z * me->dim[1] + y) * me->dim[0] + x) * 4;
            uint16_t* oe = o + (size_t)me->dim[0] * me->dim[1] * me->dim[2] * 4; // the emission image after the first
            o[0] = to_half(v[1]), o[1] = to_half(v[2]), o[2] = to_half(v[3]), o[3] = to_half(v[0]);
            oe[0] = to_half(v[4]), oe[1] = to_half(v[5]), oe[2] = to_half(v[6]), oe[3] = 0;
        }
}

static uint64_t fnv64(uint64_t h, const void* p, size_t n) {
    const uint8_t* b = p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

// The object's volume over its box: 48 cells along its longest side (main thread: the tree is compiled here, the cells
// evaluated in the thread pool). The key: the material's tree, the object's transform and box.
static void matvol_update(MatVolEntry* me, const Scene* s, int obj) {
    const Object* o = &s->objects[obj];
    int mi = object_volume_material(s, o);
    const Mesh* m = object_eval_mesh(s, o);
    if (mi < 0 || !m) return;
    const NodeTree* t = s->materials[mi].tree;
    mat4 model = object_matrix(o);
    vec3 bmin = m->bmin, bmax = m->bmax;
    uint64_t key = fnv64(node_preview_hash(t, nodetree_output_node(t), 0, 0), model.m, sizeof model.m);
    key = fnv64(fnv64(key, &bmin, sizeof bmin), &bmax, sizeof bmax) | 1;
    if (me->key == key && me->data) return;
    vec3 ext = v3_sub(bmax, bmin);
    float longest = fmaxf(ext.x, fmaxf(ext.y, ext.z));
    if (!(longest > 1e-6f)) return;
    int dim[3];
    float e3[3] = { ext.x, ext.y, ext.z };
    for (int a = 0; a < 3; a++) dim[a] = (int)fminf(fmaxf(48.0f * e3[a] / longest + 0.5f, 4.0f), 48.0f);
    size_t voxels = (size_t)dim[0] * dim[1] * dim[2];
    uint16_t* data = malloc(sizeof(uint16_t) * 8 * voxels);
    RenderShaderEval* e = data ? render_shader_eval_new(t, RSE_MATERIAL, -1, -1, model, bmin, bmax) : NULL;
    if (!e || !render_shader_eval_has_volume(e)) {
        free(data);
        render_shader_eval_free(e);
        return;
    }
    free(me->data);
    me->data = data;
    memcpy(me->dim, dim, sizeof dim);
    me->bmin = bmin;
    me->bmax = bmax;
    MatVolBake b = { e, me, model };
    tl_parallel_for(dim[2], matvol_bake_slice, &b);
    render_shader_eval_free(e);
    me->key = key;
}

static void matvol_tex_free(VolView* vv, VkCtx* ctx, MatVolTex* t) {
    for (int k = 0; k < 2; k++) image_destroy(ctx, &t->image[k], &t->memory[k], &t->view[k]);
    if (t->staging_map) vkUnmapMemory(ctx->device, t->staging.memory), t->staging_map = NULL;
    gpu_buffer_destroy(ctx, &t->staging);
    if (t->set) vkFreeDescriptorSets(ctx->device, vv->pool, 1, &t->set), t->set = VK_NULL_HANDLE;
    t->valid = false;
    t->key = 0;
}

static void matvol_free(VolView* vv, VkCtx* ctx, MatVolEntry* me) {
    for (int f = 0; f < TL_FRAMES_IN_FLIGHT; f++) matvol_tex_free(vv, ctx, &me->tex[f]);
    free(me->data);
    memset(me, 0, sizeof *me);
}

static bool matvol_upload(VolView* vv, VkCtx* ctx, VkCommandBuffer cmd, MatVolEntry* me, MatVolTex* t) {
    if (!t->image[0] || memcmp(t->dim, me->dim, sizeof t->dim) != 0) {
        matvol_tex_free(vv, ctx, t);
        for (int k = 0; k < 2; k++)
            if (!image_create(ctx, VK_IMAGE_TYPE_3D, VK_FORMAT_R16G16B16A16_SFLOAT, (uint32_t)me->dim[0], (uint32_t)me->dim[1],
                              (uint32_t)me->dim[2], VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, &t->image[k],
                              &t->memory[k], &t->view[k]))
                return false;
        memcpy(t->dim, me->dim, sizeof t->dim);
        VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
        ai.descriptorPool = vv->pool;
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &vv->set1;
        if (vkAllocateDescriptorSets(ctx->device, &ai, &t->set) != VK_SUCCESS) return false;
        VkDescriptorImageInfo ii[3] = { { vv->linear, t->view[0], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
                                        { vv->linear, vv->ramp_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
                                        { vv->linear, t->view[1], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } };
        VkWriteDescriptorSet w[3];
        for (int k = 0; k < 3; k++) {
            memset(&w[k], 0, sizeof w[k]);
            w[k].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w[k].dstSet = t->set;
            w[k].dstBinding = (uint32_t)k;
            w[k].descriptorCount = 1;
            w[k].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            w[k].pImageInfo = &ii[k];
        }
        vkUpdateDescriptorSets(ctx->device, 3, w, 0, NULL);
    }
    size_t voxels = (size_t)me->dim[0] * me->dim[1] * me->dim[2], bytes = sizeof(uint16_t) * 8 * voxels;
    if (t->staging.size < bytes) {
        if (t->staging_map) vkUnmapMemory(ctx->device, t->staging.memory), t->staging_map = NULL;
        gpu_buffer_destroy(ctx, &t->staging);
        if (!gpu_buffer_create(ctx, &t->staging, NULL, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT) ||
            vkMapMemory(ctx->device, t->staging.memory, 0, VK_WHOLE_SIZE, 0, &t->staging_map) != VK_SUCCESS)
            return false;
    }
    memcpy(t->staging_map, me->data, bytes);
    for (int k = 0; k < 2; k++) {
        barrier(cmd, t->image[k], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
        VkBufferImageCopy r = { 0 };
        r.bufferOffset = (VkDeviceSize)k * bytes / 2;
        r.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        r.imageSubresource.layerCount = 1;
        r.imageExtent.width = (uint32_t)me->dim[0];
        r.imageExtent.height = (uint32_t)me->dim[1];
        r.imageExtent.depth = (uint32_t)me->dim[2];
        vkCmdCopyBufferToImage(cmd, t->staging.buffer, t->image[k], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
        barrier(cmd, t->image[k], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    }
    t->key = me->key;
    t->valid = true;
    return true;
}

static bool matvol_drawn(const Scene* s, int i) {
    const Object* o = &s->objects[i];
    return o->visible && object_has_mesh(o) && object_volume_material(s, o) >= 0;
}

// The meshes with volume materials, baked and uploaded (only while some view shows Material Preview).
static void matvol_prepare(VolView* vv, VkCtx* ctx, VkCommandBuffer cmd, Scene* s, bool material_preview) {
    uint32_t f = ctx->frame;
    for (int i = 0; material_preview && i < s->object_count; i++) {
        if (!matvol_drawn(s, i)) continue;
        MatVolEntry* me = NULL;
        for (int k = 0; k < VV_MAX_MATVOL && !me; k++)
            if (vv->matvol[k].used && vv->matvol[k].object == i) me = &vv->matvol[k];
        for (int k = 0; k < VV_MAX_MATVOL && !me; k++)
            if (!vv->matvol[k].used) {
                me = &vv->matvol[k];
                me->used = true;
                me->object = i;
            }
        if (!me) break;
        me->seen = ctx->frame_number;
        matvol_update(me, s, i);
        MatVolTex* t = &me->tex[f];
        if (me->data && (!t->valid || t->key != me->key) && !matvol_upload(vv, ctx, cmd, me, t)) t->valid = false;
    }
    for (int k = 0; k < VV_MAX_MATVOL; k++) // gone, or not wanted for a while
        if (vv->matvol[k].used && vv->matvol[k].seen + 240 < ctx->frame_number)
            matvol_free(vv, ctx, &vv->matvol[k]);
}

void vol_render_prepare(VolView* vv, VkCtx* ctx, VkCommandBuffer cmd, Scene* s, bool material_preview) {
    if (!vv || !vv->ok) return;
    double t0 = tl_time_seconds();
    if (!vv->ramp_ready) {
        barrier(cmd, vv->ramp_image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
        VkBufferImageCopy r = { 0 };
        r.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        r.imageSubresource.layerCount = 1;
        r.imageExtent.width = VV_RAMP_W;
        r.imageExtent.height = VV_RAMP_ROWS;
        r.imageExtent.depth = 1;
        vkCmdCopyBufferToImage(cmd, vv->ramp_staging.buffer, vv->ramp_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
        barrier(cmd, vv->ramp_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
        barrier(cmd, vv->dummy_depth, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
        VkClearColorValue one = { { 1, 1, 1, 1 } };
        VkImageSubresourceRange range = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        vkCmdClearColorImage(cmd, vv->dummy_depth, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &one, 1, &range);
        barrier(cmd, vv->dummy_depth, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
        vv->ramp_ready = true;
    }
    uint32_t f = ctx->frame;
    for (int i = 0; i < s->object_count; i++) {
        if (!object_drawn(s, NULL, i)) continue;
        const VolumeData* vd = object_volume_c(s, &s->objects[i]);
        if (!vd) continue;
        VolumeDisplay disp;
        VolEntry* e = entry_for(vv, ctx, vd->uid);
        e->seen = ctx->frame_number;
        VolTex* t = &e->tex[f];
        if (!volume_object_display(s, i, &disp)) {
            t->valid = false;
            continue;
        }
        if (t->valid && t->key == disp.key) continue;
        if (!tex_upload(vv, ctx, cmd, t, disp.packed, disp.key)) t->valid = false;
    }
    matvol_prepare(vv, ctx, cmd, s, material_preview);
    // entries no longer in the scene (deleted, other scenes) after a while
    for (int i = 0; i < VV_MAX_ENTRIES; i++)
        if (vv->entry[i].used && vv->entry[i].seen + 240 < ctx->frame_number) entry_free(vv, ctx, &vv->entry[i]);
    vv->upload_ms = (tl_time_seconds() - t0) * 1000.0;
}

static void mat_copy(float* dst, mat4 m) { memcpy(dst, m.m, sizeof m.m); }

// The light the volume is lit by in the viewport: the first visible light of the scene (a sun's direction, the others'
// toward the volume), or the view's key light. Its color by the world brightness.

// The lights of a volume's draw: the first as before, the others after it (S11).
static void ubo_lights(VolUbo* u, const Scene* s, vec3 center, vec3 key, mat4 world_to_tex) {
    vec3 dir[4], col[4];
    int n = volume_view_lights(s, center, key, dir, col);
    for (int k = 0; k < n; k++) {
        vec3 lt = mat4_mul_dir(world_to_tex, dir[k]);
        float ll = v3_len(lt);
        lt = ll > 0.0f ? v3_scale(lt, 1.0f / ll) : v3(0, 0, 1);
        float* d = k == 0 ? u->light_dir : u->more_dir[k - 1];
        float* c = k == 0 ? u->light_color : u->more_color[k - 1];
        d[0] = lt.x, d[1] = lt.y, d[2] = lt.z, d[3] = 1.0f;
        c[0] = col[k].x * 1.1f, c[1] = col[k].y * 1.1f, c[2] = col[k].z * 1.1f, c[3] = 1.0f;
    }
    u->mode[1] = (float)(n - 1);
}

void vol_render_draw(VolView* vv, VkCtx* ctx, VkCommandBuffer cmd, Renderer* r, Scene* s, const View3D* v, int slot, vec3 key_light) {
    if (!vv || !vv->ok || v->shading == VP_RENDERED || slot < 0 || slot >= RENDERER_VIEW_SLOTS) return;
    uint32_t f = ctx->frame;
    if (vv->ubo_frame[f] != ctx->frame_number + 1) vv->ubo_frame[f] = ctx->frame_number + 1, vv->ubo_used[f] = 0;
    bool any = false;
    for (int i = 0; i < s->object_count && !any; i++) any = object_drawn(s, v, i);
    for (int k = 0; v->shading == VP_MATERIAL && k < VV_MAX_MATVOL && !any; k++) any = vv->matvol[k].used && vv->matvol[k].tex[f].valid;
    if (!any) return;
    // set 0 of this view: the block and the scene's depth (once a frame per view)
    VkImageView depth = shading_xray(&v->shade, v->shading, v->xray) ? VK_NULL_HANDLE : rnd_view_scene_depth(r, ctx, slot);
    VkDescriptorSet* vs = &vv->view_set[slot][f];
    if (!*vs) {
        VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
        ai.descriptorPool = vv->pool;
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &vv->set0;
        if (vkAllocateDescriptorSets(ctx->device, &ai, vs) != VK_SUCCESS) return;
    }
    if (vv->view_set_frame[slot][f] != ctx->frame_number + 1) {
        VkDescriptorBufferInfo bi = { vv->ubo[f].buffer, 0, sizeof(VolUbo) };
        VkDescriptorImageInfo ii = { vv->nearest, depth ? depth : vv->dummy_view,
                                     depth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        VkWriteDescriptorSet w[2] = { { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET }, { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET } };
        w[0].dstSet = w[1].dstSet = *vs;
        w[0].dstBinding = 0;
        w[0].descriptorCount = 1;
        w[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
        w[0].pBufferInfo = &bi;
        w[1].dstBinding = 1;
        w[1].descriptorCount = 1;
        w[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w[1].pImageInfo = &ii;
        vkUpdateDescriptorSets(ctx->device, 2, w, 0, NULL);
        vv->view_set_frame[slot][f] = ctx->frame_number + 1;
        vv->view_set_depth[slot][f] = depth;
    }
    bool has_depth = vv->view_set_depth[slot][f] != VK_NULL_HANDLE;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vv->pipeline);
    int px, py, pw, ph;
    renderer_view_pixels(v, &px, &py, &pw, &ph);
    float ambient = 0.35f + 0.25f * fminf(s->render.world_strength, 2.0f);
    for (int i = 0; i < s->object_count; i++) {
        if (!object_drawn(s, v, i)) continue;
        const VolumeData* vd = object_volume_c(s, &s->objects[i]);
        VolEntry* e = NULL;
        for (int k = 0; vd && k < VV_MAX_ENTRIES && !e; k++)
            if (vv->entry[k].used && vv->entry[k].uid == vd->uid) e = &vv->entry[k];
        if (!e || !e->tex[f].valid || vv->ubo_used[f] >= VV_MAX_DRAWS) continue;
        VolTex* t = &e->tex[f];
        VolumeDisplay disp;
        if (!volume_object_display(s, i, &disp)) continue;
        // texture [0, 1]^3 -> virtual index (texel centers at lo + i) -> object -> world
        mat4 tex_to_index = mat4_mul(mat4_translate(v3((float)t->lo[0] - 0.5f, (float)t->lo[1] - 0.5f, (float)t->lo[2] - 0.5f)),
                                     mat4_scale(v3((float)t->dim[0], (float)t->dim[1], (float)t->dim[2])));
        mat4 tex_to_world = mat4_mul(object_matrix(&s->objects[i]), mat4_mul(disp.index_to_object, tex_to_index));
        mat4 tex_to_clip = mat4_mul(v->viewproj, tex_to_world), clip_to_tex, world_to_tex;
        if (!mat4_inverse(tex_to_clip, &clip_to_tex) || !mat4_inverse(tex_to_world, &world_to_tex)) continue;
        vec3 center = mat4_mul_point(tex_to_world, v3(0.5f, 0.5f, 0.5f));
        VolUbo u;
        memset(&u, 0, sizeof u);
        mat_copy(u.tex_to_clip, tex_to_clip);
        mat_copy(u.clip_to_tex, clip_to_tex);
        mat_copy(u.tex_to_world, tex_to_world);
        u.viewport[0] = (float)px, u.viewport[1] = (float)py, u.viewport[2] = (float)pw, u.viewport[3] = (float)ph;
        u.dim[0] = (float)t->dim[0], u.dim[1] = (float)t->dim[1], u.dim[2] = (float)t->dim[2];
        u.dim[3] = has_depth ? 1.0f : 0.0f;
        ubo_lights(&u, s, center, key_light, world_to_tex);
        u.ambient[0] = u.ambient[1] = u.ambient[2] = ambient * 0.45f;
        u.ambient[3] = 1.0f; // steps per texel
        u.smoke[0] = disp.smoke_color.x, u.smoke[1] = disp.smoke_color.y, u.smoke[2] = disp.smoke_color.z;
        u.smoke[3] = disp.density * 5.0f; // Blender's Quick Smoke material density
        u.flame[0] = 20.0f * disp.flame;
        u.flame[1] = ((float)(disp.fire_color < 0 || disp.fire_color >= VV_RAMP_ROWS ? 0 : disp.fire_color) + 0.5f) / VV_RAMP_ROWS;
        u.mode[2] = (float)disp.toon; // S31: the toon look's bands
        u.flame[2] = 768.0f;
        u.flame[3] = 6.0f;
        uint32_t off = vv->ubo_used[f]++ * VV_UBO_STRIDE;
        memcpy((char*)vv->ubo_map[f] + off, &u, sizeof u);
        VkDescriptorSet sets[2] = { *vs, t->set };
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vv->layout, 0, 2, sets, 1, &off);
        vkCmdDraw(cmd, 36, 1, 0, 0);
    }
    // Material Preview: the meshes with volume materials, their box ray marched like a volume object's
    for (int k = 0; v->shading == VP_MATERIAL && k < VV_MAX_MATVOL; k++) {
        MatVolEntry* me = &vv->matvol[k];
        MatVolTex* t = &me->tex[f];
        if (!me->used || !t->valid || me->object >= s->object_count || !matvol_drawn(s, me->object) || vv->ubo_used[f] >= VV_MAX_DRAWS)
            continue;
        vec3 ext = v3_sub(me->bmax, me->bmin);
        mat4 tex_to_world = mat4_mul(object_matrix(&s->objects[me->object]), mat4_mul(mat4_translate(me->bmin), mat4_scale(ext)));
        mat4 tex_to_clip = mat4_mul(v->viewproj, tex_to_world), clip_to_tex, world_to_tex;
        if (!mat4_inverse(tex_to_clip, &clip_to_tex) || !mat4_inverse(tex_to_world, &world_to_tex)) continue;
        vec3 center = mat4_mul_point(tex_to_world, v3(0.5f, 0.5f, 0.5f));
        VolUbo u;
        memset(&u, 0, sizeof u);
        mat_copy(u.tex_to_clip, tex_to_clip);
        mat_copy(u.clip_to_tex, clip_to_tex);
        mat_copy(u.tex_to_world, tex_to_world);
        u.viewport[0] = (float)px, u.viewport[1] = (float)py, u.viewport[2] = (float)pw, u.viewport[3] = (float)ph;
        u.dim[0] = (float)me->dim[0], u.dim[1] = (float)me->dim[1], u.dim[2] = (float)me->dim[2];
        u.dim[3] = has_depth ? 1.0f : 0.0f;
        ubo_lights(&u, s, center, key_light, world_to_tex);
        u.ambient[0] = u.ambient[1] = u.ambient[2] = ambient * 0.45f;
        u.ambient[3] = 2.0f; // steps per texel (a coarse grid)
        u.smoke[3] = 1.0f;   // the extinction is in world units already
        u.flame[2] = 384.0f;
        u.flame[3] = 6.0f;
        u.mode[0] = 1.0f;
        uint32_t off = vv->ubo_used[f]++ * VV_UBO_STRIDE;
        memcpy((char*)vv->ubo_map[f] + off, &u, sizeof u);
        VkDescriptorSet sets[2] = { *vs, t->set };
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vv->layout, 0, 2, sets, 1, &off);
        vkCmdDraw(cmd, 36, 1, 0, 0);
    }
}

double vol_render_upload_ms(const VolView* vv) { return vv ? vv->upload_ms : 0.0; }

// The volume object's box as lines (the line pipeline is bound by the caller, its push for this object given as mvp).
void vol_render_box_lines(VolView* vv, VkCtx* ctx, VkCommandBuffer cmd, Renderer* r, Scene* s, int object, mat4 mvp,
                          const float color[4], bool ortho) {
    (void)ctx;
    if (!vv || !vv->box_lines.buffer) return;
    vec3 lo, hi;
    if (!volume_object_bounds(s, object, &lo, &hi)) return;
    mat4 box = mat4_mul(mat4_translate(lo), mat4_scale(v3_sub(hi, lo)));
    rnd_line_push(cmd, r->layout, mat4_mul(mvp, box), color, NULL, false, ortho, 0.0f);
    VkDeviceSize zero = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &vv->box_lines.buffer, &zero);
    vkCmdDraw(cmd, 24, 1, 0, 0);
}

// Grease Pencil in the viewport (gpencil_gpu.h): the blocks' GPU data in sub-allocated chunks, one draw list per object,
// the live stroke's ring, and per view a layer target the strokes are drawn into and laid over the scene from (or, as
// the fallback, one pipeline straight into the window). It needs only rnd_upload_data, rnd_defer_destroy and rnd_pipeline_cache of the renderer (the tests
// draw offscreen with their own).
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gpencil_internal.h"
#include "renderer_internal.h"
#include "scene.h"
#include "view3d.h"

static const uint32_t gpencil_vert_spv[] =
#include "gpencil.vert.inc"
    ;
static const uint32_t gpencil_frag_spv[] =
#include "gpencil.frag.inc"
    ;
static const uint32_t gpencil_composite_vert_spv[] =
#include "gpencil_composite.vert.inc"
    ;
static const uint32_t gpencil_composite_frag_spv[] =
#include "gpencil_composite.frag.inc"
    ;

#define GP_POOL_SETS 64
#define GP_MAX_POOLS 64
#define GP_BUCKETS 4096                      // the block entries' hash
#define GP_STRIDE ((uint32_t)sizeof(GpGpuPoint)) // every place in a chunk is a multiple of it

typedef struct GpSpace { // a free range of a chunk
    uint32_t off, size;
} GpSpace;

typedef struct GpChunk {
    GpuBuffer buf;       // device memory, STORAGE | INDEX; no buffer: the slot is free
    VkDescriptorSet set; // binds the whole chunk; written once
    int pool;
    uint32_t size;
    GpSpace* free;       // sorted by off, neighbors merged
    int free_count, free_cap;
} GpChunk;

typedef struct GpDeferred { // a range the frames in flight may still read
    int chunk;
    uint32_t off, size;
    uint64_t frame;
} GpDeferred;

typedef struct GpEntry { // one block's GPU data with one object style
    uint64_t revision, style;
    int chunk;           // -1: nothing in the GPU (nothing shows, or past the limits)
    uint32_t off, size, first_index, index_count;
    uint64_t used;       // VkCtx.frame_number of the last prepare whose lists held it
    int strokes;         // the block's: how far the layer pass's stroke ordinals go
    float lo[3], hi[3], radius; // the points' box and widest radius (object space): the layer pass's render area
    uint32_t* lines;     // GpBuild.stroke_lines: per stroke, first index (from first_index) and count of its line; owned
    struct GpEntry* next;
} GpEntry;

typedef struct GpListRange { // one (layer, shown keyframe or ghost): one push, one draw per block
    int layer, ghost_side;
    float ghost_alpha;
    int first, count;    // entries[first .. first + count - 1]
} GpListRange;

typedef struct GpList { // what draws an object: plain memory, no GPU handle
    uint32_t uid;        // GpData.uid
    uint64_t key;        // gp_build_key
    bool seen;           // used by the last prepare
    GpListRange* ranges;
    int range_count, range_cap;
    GpEntry** entries;   // alive while the list is: a prepare never drops an entry a list holds
    int entry_count, entry_cap;
} GpList;

typedef struct GpShown { // an object of the last prepare and what draws it
    int object;
    uint32_t uid;
    uint64_t key;
} GpShown;

typedef struct GpOldSet {
    VkDescriptorSet set;
    int pool;
    uint64_t frame;
} GpOldSet;

typedef struct GpLiveSlot {
    GpuBuffer buf;       // host visible: the points, then the indices
    VkDescriptorSet set;
    int pool;
    VkDeviceSize pt_bytes, idx_off;
    uint32_t idx_count;
    GpDrawRange range;
    int object;
    float lo[3], hi[3], radius;
    uint64_t hash;       // of the stroke's GPU data: the layer pass's key
} GpLiveSlot;

typedef struct GpImage {
    VkImage image;
    VkDeviceMemory memory;
    VkImageView view;
} GpImage;

typedef struct GpTarget { // a view's layer: no framebuffer, no target
    GpImage color, z, depth;
    VkFramebuffer fb;
    VkDescriptorSet set; // the composite's: color and z
    int w, h;
    uint64_t bytes;
} GpTarget;

typedef struct GpOldTarget {
    GpTarget t;
    uint64_t frame;
} GpOldTarget;

typedef struct GpViewSlot { // one 3D view area
    GpTarget t;
    uint64_t key;       // what the target holds (0: nothing)
    uint64_t drawn;     // frame_number + 1 of the last prepass that left the slot ready (0: never)
    uint64_t prepassed; // frame_number of the last prepass
    uint64_t used;      // frame_number of the last prepass with something to show
    const View3D* view; // whose prepass it was
    bool empty;         // nothing to show in that prepass
    VkRect2D box;       // the target's texels that hold it
} GpViewSlot;

struct GpView {
    VkDevice device;
    VkDescriptorSetLayout set_layout;
    VkPipelineLayout layout;
    VkPipeline pipeline;
    VkDescriptorPool pools[GP_MAX_POOLS];
    int pool_count;
    GpChunk* chunks;     // slots (an entry names its chunk by index)
    int chunk_count, chunk_cap;
    GpDeferred* deferred;
    int deferred_count, deferred_cap;
    GpEntry* buckets[GP_BUCKETS];
    int entry_count, drawable_count; // all, and those with data in a chunk
    uint64_t resident;   // bytes of the entries
    GpList* lists;
    int list_count, list_cap;
    GpShown* shown;
    int shown_count, shown_cap;
    GpOldSet* old;
    int old_count, old_cap;
    GpLiveSlot live[TL_FRAMES_IN_FLIGHT];
    uint64_t max_points;  // by maxStorageBufferRange and maxDrawIndexedIndexValue
    uint32_t chunk_bytes; // a chunk's size, and the largest a block of its own may take
    uint32_t block_limit;
    bool limit_logged;
    int rebuilt;
    uint64_t bytes;
    // the layer targets (NULL pipelines: no independentBlend or they could not be made: the direct path only)
    VkRenderPass layer_pass;
    VkPipeline layer_pipeline, composite_pipeline;
    VkDescriptorSetLayout composite_set_layout;
    VkPipelineLayout composite_layout;
    VkDescriptorPool composite_pool;
    VkSampler sampler;
    VkFormat depth_format;
    GpViewSlot slots[RENDERER_VIEW_SLOTS];
    GpOldTarget* old_targets;
    int old_target_count, old_target_cap;
    bool fallback_logged;
    int passes, layer_strokes, clears; // this frame's
};

static VkShaderModule gp_module(VkDevice device, const uint32_t* code, size_t size) {
    VkShaderModuleCreateInfo ci = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    ci.codeSize = size;
    ci.pCode = code;
    VkShaderModule m = VK_NULL_HANDLE;
    if (vkCreateShaderModule(device, &ci, NULL, &m) != VK_SUCCESS) return VK_NULL_HANDLE;
    return m;
}

enum { GP_PIPE_DIRECT, GP_PIPE_LAYER, GP_PIPE_COMPOSITE };

static VkPipeline gp_pipeline(GpView* gv, VkRenderPass rp, int kind) {
    bool composite = kind == GP_PIPE_COMPOSITE, layer = kind == GP_PIPE_LAYER;
    VkShaderModule vs = composite ? gp_module(gv->device, gpencil_composite_vert_spv, sizeof gpencil_composite_vert_spv)
                                  : gp_module(gv->device, gpencil_vert_spv, sizeof gpencil_vert_spv);
    VkShaderModule fs = composite ? gp_module(gv->device, gpencil_composite_frag_spv, sizeof gpencil_composite_frag_spv)
                                  : gp_module(gv->device, gpencil_frag_spv, sizeof gpencil_frag_spv);
    VkPipelineShaderStageCreateInfo stages[2] = { { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO },
                                                  { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO } };
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vs;
    stages[0].pName = "main";
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fs;
    stages[1].pName = "main";
    VkPipelineVertexInputStateCreateInfo vi = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
    vp.viewportCount = 1;
    vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
    ms.rasterizationSamples = layer ? VK_SAMPLE_COUNT_1_BIT : vkctx_samples_for(rp);
    VkPipelineDepthStencilStateCreateInfo ds = { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
    ds.depthTestEnable = VK_TRUE;
    ds.depthWriteEnable = layer ? VK_TRUE : VK_FALSE; // the layer pass: against its own depth, never the scene's
    ds.depthCompareOp = layer ? VK_COMPARE_OP_LESS : VK_COMPARE_OP_LESS_OR_EQUAL;
    VkPipelineColorBlendAttachmentState blend = { 0 };
    blend.blendEnable = VK_TRUE;
    blend.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend.colorBlendOp = VK_BLEND_OP_ADD;
    blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend.alphaBlendOp = VK_BLEND_OP_ADD;
    blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT |
                           VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendAttachmentState two[2] = { blend, { 0 } };
    if (layer) { // premultiplied src-over; the z output replaces (independentBlend)
        two[0].srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
        two[1].colorWriteMask = VK_COLOR_COMPONENT_R_BIT;
    }
    VkPipelineColorBlendStateCreateInfo cb = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
    cb.attachmentCount = layer ? 2 : 1;
    cb.pAttachments = two;
    VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dy = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
    dy.dynamicStateCount = 2;
    dy.pDynamicStates = dyn;
    VkGraphicsPipelineCreateInfo ci = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
    ci.stageCount = 2;
    ci.pStages = stages;
    ci.pVertexInputState = &vi;
    ci.pInputAssemblyState = &ia;
    ci.pViewportState = &vp;
    ci.pRasterizationState = &rs;
    ci.pMultisampleState = &ms;
    ci.pDepthStencilState = &ds;
    ci.pColorBlendState = &cb;
    ci.pDynamicState = &dy;
    ci.layout = composite ? gv->composite_layout : gv->layout;
    ci.renderPass = rp;
    VkPipeline p = VK_NULL_HANDLE;
    if (vs && fs && vkCreateGraphicsPipelines(gv->device, rnd_pipeline_cache(), 1, &ci, NULL, &p) != VK_SUCCESS)
        p = VK_NULL_HANDLE;
    if (vs) vkDestroyShaderModule(gv->device, vs, NULL);
    if (fs) vkDestroyShaderModule(gv->device, fs, NULL);
    return p;
}

// The layer pass: color (premultiplied) and z kept for the composite, its own depth thrown away (gpencil_gpu.h)
static bool layer_pass_create(GpView* gv) {
    VkAttachmentDescription att[3] = { 0 };
    att[0].format = VK_FORMAT_R8G8B8A8_SRGB;
    att[1].format = VK_FORMAT_R32_SFLOAT;
    att[2].format = gv->depth_format;
    for (int i = 0; i < 3; i++) {
        att[i].samples = VK_SAMPLE_COUNT_1_BIT;
        att[i].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        att[i].storeOp = i < 2 ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
        att[i].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        att[i].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        att[i].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        att[i].finalLayout = i < 2 ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                                   : VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    }
    VkAttachmentReference color[2] = { { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL },
                                       { 1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL } };
    VkAttachmentReference depth = { 2, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sub = { 0 };
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = 2;
    sub.pColorAttachments = color;
    sub.pDepthStencilAttachment = &depth;
    VkSubpassDependency deps[2] = { { 0 }, { 0 } };
    deps[0].srcSubpass = VK_SUBPASS_EXTERNAL; // the earlier composite's reads (write after read), the depth's writes
    deps[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                           VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    deps[0].srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                           VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    deps[1].srcSubpass = 0; // the composite, later in the same command buffer
    deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    deps[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    deps[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    VkRenderPassCreateInfo rc = { VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
    rc.attachmentCount = 3;
    rc.pAttachments = att;
    rc.subpassCount = 1;
    rc.pSubpasses = &sub;
    rc.dependencyCount = 2;
    rc.pDependencies = deps;
    return vkCreateRenderPass(gv->device, &rc, NULL, &gv->layer_pass) == VK_SUCCESS;
}

static void layer_release(GpView* gv) { // the pass, the pipelines and what the composite binds (not the targets)
    if (gv->layer_pipeline) vkDestroyPipeline(gv->device, gv->layer_pipeline, NULL);
    if (gv->composite_pipeline) vkDestroyPipeline(gv->device, gv->composite_pipeline, NULL);
    if (gv->composite_layout) vkDestroyPipelineLayout(gv->device, gv->composite_layout, NULL);
    if (gv->composite_set_layout) vkDestroyDescriptorSetLayout(gv->device, gv->composite_set_layout, NULL);
    if (gv->composite_pool) vkDestroyDescriptorPool(gv->device, gv->composite_pool, NULL); // with its sets
    if (gv->sampler) vkDestroySampler(gv->device, gv->sampler, NULL);
    if (gv->layer_pass) vkDestroyRenderPass(gv->device, gv->layer_pass, NULL);
    gv->layer_pipeline = gv->composite_pipeline = VK_NULL_HANDLE;
    gv->composite_layout = VK_NULL_HANDLE;
    gv->composite_set_layout = VK_NULL_HANDLE;
    gv->composite_pool = VK_NULL_HANDLE;
    gv->sampler = VK_NULL_HANDLE;
    gv->layer_pass = VK_NULL_HANDLE;
}

#define GP_TARGET_SETS (RENDERER_VIEW_SLOTS * (TL_FRAMES_IN_FLIGHT + 2)) // a resize drag retires one a frame per view

static bool layer_create(GpView* gv, VkRenderPass rp) {
    VkDescriptorSetLayoutBinding b[2] = {
        { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL },
        { 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL }
    };
    VkDescriptorSetLayoutCreateInfo sl = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    sl.bindingCount = 2;
    sl.pBindings = b;
    if (vkCreateDescriptorSetLayout(gv->device, &sl, NULL, &gv->composite_set_layout) != VK_SUCCESS) return false;
    VkPushConstantRange pr = { VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(GpCompositePush) };
    VkPipelineLayoutCreateInfo pl = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    pl.setLayoutCount = 1;
    pl.pSetLayouts = &gv->composite_set_layout;
    pl.pushConstantRangeCount = 1;
    pl.pPushConstantRanges = &pr;
    if (vkCreatePipelineLayout(gv->device, &pl, NULL, &gv->composite_layout) != VK_SUCCESS) return false;
    VkDescriptorPoolSize size = { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2 * GP_TARGET_SETS };
    VkDescriptorPoolCreateInfo pi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    pi.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    pi.maxSets = GP_TARGET_SETS;
    pi.poolSizeCount = 1;
    pi.pPoolSizes = &size;
    if (vkCreateDescriptorPool(gv->device, &pi, NULL, &gv->composite_pool) != VK_SUCCESS) return false;
    VkSamplerCreateInfo sci = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
    sci.magFilter = sci.minFilter = VK_FILTER_NEAREST;
    sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (vkCreateSampler(gv->device, &sci, NULL, &gv->sampler) != VK_SUCCESS) return false;
    if (!layer_pass_create(gv)) return false;
    gv->layer_pipeline = gp_pipeline(gv, gv->layer_pass, GP_PIPE_LAYER);
    gv->composite_pipeline = gp_pipeline(gv, rp, GP_PIPE_COMPOSITE);
    return gv->layer_pipeline && gv->composite_pipeline;
}

GpView* gp_view_create(struct Renderer* r, VkCtx* ctx, VkRenderPass rp) {
    (void)r;
    GpView* gv = calloc(1, sizeof *gv);
    if (!gv) return NULL;
    gv->device = ctx->device;
    VkDescriptorSetLayoutBinding b = { 0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, NULL };
    VkDescriptorSetLayoutCreateInfo sl = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    sl.bindingCount = 1;
    sl.pBindings = &b;
    VkPushConstantRange pr = { VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(GpPush) };
    VkPipelineLayoutCreateInfo pl = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    pl.setLayoutCount = 1;
    pl.pSetLayouts = &gv->set_layout;
    pl.pushConstantRangeCount = 1;
    pl.pPushConstantRanges = &pr;
    if (vkCreateDescriptorSetLayout(gv->device, &sl, NULL, &gv->set_layout) != VK_SUCCESS ||
        vkCreatePipelineLayout(gv->device, &pl, NULL, &gv->layout) != VK_SUCCESS ||
        !(gv->pipeline = gp_pipeline(gv, rp, GP_PIPE_DIRECT))) {
        fprintf(stderr, "[Tlender] Grease Pencil na GPU indisponível\n");
        gp_view_destroy(gv, ctx);
        return NULL;
    }
    // a draw's index v is a point v >> 2: the limits of the storage buffer and of the index values
    uint64_t range = ctx->gpu_props.limits.maxStorageBufferRange;
    uint64_t max_index = ctx->gpu_props.limits.maxDrawIndexedIndexValue;
    uint64_t by_range = range / sizeof(GpGpuPoint), by_index = (max_index + 1) / 4;
    gv->max_points = by_range < by_index ? by_range : by_index;
    uint64_t limit = gv->max_points * GP_STRIDE;
    if (limit > (1u << 31)) limit = (1u << 31);
    gv->block_limit = (uint32_t)(limit / GP_STRIDE * GP_STRIDE);
    gv->chunk_bytes = (GP_GPU_CHUNK_BYTES < gv->block_limit ? GP_GPU_CHUNK_BYTES : gv->block_limit) / GP_STRIDE * GP_STRIDE;
    gv->depth_format = VK_FORMAT_D16_UNORM; // mandatory in Vulkan, and what makes a stroke's depth level exact
    // the layer pass writes two attachments, one blended: vkctx.c enables independentBlend whenever the device has it
    if (!ctx->gpu_features.independentBlend || !layer_create(gv, rp)) {
        fprintf(stderr, "[Tlender] Grease Pencil: sem camada por vista%s; o desenho vai direto na janela\n",
                ctx->gpu_features.independentBlend ? "" : " (a placa não tem independentBlend)");
        gv->fallback_logged = true;
        layer_release(gv);
    }
    return gv;
}

// --- The layer targets ---------------------------------------------------------------------------------------------------

static void image_destroy(VkDevice device, GpImage* im) {
    if (im->view) vkDestroyImageView(device, im->view, NULL);
    if (im->image) vkDestroyImage(device, im->image, NULL);
    if (im->memory) vkFreeMemory(device, im->memory, NULL);
    memset(im, 0, sizeof *im);
}

// bytes (may be NULL): what it takes from device memory, 0 when it got lazily allocated memory (transient only)
static bool image_create(VkCtx* ctx, GpImage* im, VkFormat format, VkImageUsageFlags usage, VkImageAspectFlags aspect,
                         int w, int h, uint64_t* bytes) {
    VkImageCreateInfo ci = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = format;
    ci.extent.width = (uint32_t)w, ci.extent.height = (uint32_t)h, ci.extent.depth = 1;
    ci.mipLevels = ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = usage;
    ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(ctx->device, &ci, NULL, &im->image) != VK_SUCCESS) return false;
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(ctx->device, im->image, &req);
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = UINT32_MAX;
    bool lazy = false;
    if (usage & VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT) { // nothing at all on a tiler
        VkPhysicalDeviceMemoryProperties mem;
        vkGetPhysicalDeviceMemoryProperties(ctx->gpu, &mem);
        for (uint32_t i = 0; i < mem.memoryTypeCount && !lazy; i++)
            if ((req.memoryTypeBits & (1u << i)) &&
                (mem.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT))
                ai.memoryTypeIndex = i, lazy = true;
    }
    if (!lazy) ai.memoryTypeIndex = vkctx_find_memory(ctx, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (vkAllocateMemory(ctx->device, &ai, NULL, &im->memory) != VK_SUCCESS ||
        vkBindImageMemory(ctx->device, im->image, im->memory, 0) != VK_SUCCESS)
        return false;
    VkImageViewCreateInfo vi = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    vi.image = im->image;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = format;
    vi.subresourceRange.aspectMask = aspect;
    vi.subresourceRange.levelCount = vi.subresourceRange.layerCount = 1;
    if (vkCreateImageView(ctx->device, &vi, NULL, &im->view) != VK_SUCCESS) return false;
    if (bytes && !lazy) *bytes += req.size;
    return true;
}

static void target_destroy(GpView* gv, GpTarget* t) {
    if (t->fb) vkDestroyFramebuffer(gv->device, t->fb, NULL);
    if (t->set) vkFreeDescriptorSets(gv->device, gv->composite_pool, 1, &t->set);
    image_destroy(gv->device, &t->color);
    image_destroy(gv->device, &t->z);
    image_destroy(gv->device, &t->depth);
    memset(t, 0, sizeof *t);
}

// A target no new frame will use: destroyed once the frames in flight are over
static void target_retire(GpView* gv, VkCtx* ctx, GpViewSlot* sl) {
    sl->key = 0;
    sl->drawn = 0;
    if (!sl->t.fb) return;
    if (gv->old_target_count == gv->old_target_cap) {
        int cap = gv->old_target_cap ? gv->old_target_cap * 2 : 16;
        GpOldTarget* p = realloc(gv->old_targets, sizeof *p * (size_t)cap);
        if (p) gv->old_targets = p, gv->old_target_cap = cap;
    }
    if (gv->old_target_count < gv->old_target_cap) {
        gv->old_targets[gv->old_target_count++] = (GpOldTarget){ sl->t, ctx->frame_number };
    } else { // without memory for the list: wait for the GPU instead
        vkDeviceWaitIdle(gv->device);
        target_destroy(gv, &sl->t);
    }
    memset(&sl->t, 0, sizeof sl->t);
}

static bool target_make(GpView* gv, VkCtx* ctx, GpTarget* t, int w, int h) {
    memset(t, 0, sizeof *t);
    t->w = w, t->h = h;
    VkImageUsageFlags read = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                             VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    bool ok = image_create(ctx, &t->color, VK_FORMAT_R8G8B8A8_SRGB, read, VK_IMAGE_ASPECT_COLOR_BIT, w, h, &t->bytes) &&
              image_create(ctx, &t->z, VK_FORMAT_R32_SFLOAT, read, VK_IMAGE_ASPECT_COLOR_BIT, w, h, &t->bytes) &&
              image_create(ctx, &t->depth, gv->depth_format,
                           VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT,
                           VK_IMAGE_ASPECT_DEPTH_BIT, w, h, &t->bytes);
    if (ok) {
        VkImageView views[3] = { t->color.view, t->z.view, t->depth.view };
        VkFramebufferCreateInfo fc = { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
        fc.renderPass = gv->layer_pass;
        fc.attachmentCount = 3;
        fc.pAttachments = views;
        fc.width = (uint32_t)w, fc.height = (uint32_t)h, fc.layers = 1;
        ok = vkCreateFramebuffer(gv->device, &fc, NULL, &t->fb) == VK_SUCCESS;
    }
    if (ok) {
        VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
        ai.descriptorPool = gv->composite_pool;
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &gv->composite_set_layout;
        ok = vkAllocateDescriptorSets(gv->device, &ai, &t->set) == VK_SUCCESS;
        if (!ok) t->set = VK_NULL_HANDLE;
    }
    if (!ok) {
        target_destroy(gv, t);
        return false;
    }
    VkDescriptorImageInfo img[2] = { { gv->sampler, t->color.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
                                     { gv->sampler, t->z.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } };
    VkWriteDescriptorSet wr[2];
    memset(wr, 0, sizeof wr);
    for (int i = 0; i < 2; i++) {
        wr[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        wr[i].dstSet = t->set;
        wr[i].dstBinding = (uint32_t)i;
        wr[i].descriptorCount = 1;
        wr[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        wr[i].pImageInfo = &img[i];
    }
    vkUpdateDescriptorSets(gv->device, 2, wr, 0, NULL); // once: never updated again
    return true;
}

// In gp_view_prepare: the retired targets whose frames are over, then the slots that keep one for nothing
static void targets_collect(GpView* gv, VkCtx* ctx, bool anything) {
    int keep = 0;
    for (int i = 0; i < gv->old_target_count; i++) {
        if (ctx->frame_number >= gv->old_targets[i].frame + TL_FRAMES_IN_FLIGHT) target_destroy(gv, &gv->old_targets[i].t);
        else gv->old_targets[keep++] = gv->old_targets[i];
    }
    gv->old_target_count = keep;
    uint64_t now = ctx->frame_number;
    for (int i = 0; i < RENDERER_VIEW_SLOTS; i++) {
        GpViewSlot* sl = &gv->slots[i];
        if (!sl->t.fb) continue;
        bool closed = sl->prepassed + 1 < now; // no prepass in the frame before
        if (!anything || closed || sl->used + GP_GPU_IDLE_FRAMES <= now) target_retire(gv, ctx, sl);
    }
}

// A set no new frame will bind: freed once the frames in flight are over
static void set_retire(GpView* gv, VkCtx* ctx, VkDescriptorSet* set, int pool) {
    if (!*set) return;
    if (gv->old_count == gv->old_cap) {
        int cap = gv->old_cap ? gv->old_cap * 2 : 32;
        GpOldSet* p = realloc(gv->old, sizeof *p * (size_t)cap);
        if (p) gv->old = p, gv->old_cap = cap;
    }
    if (gv->old_count < gv->old_cap) // without memory the set stays in its pool until the view goes
        gv->old[gv->old_count++] = (GpOldSet){ *set, pool, ctx->frame_number };
    *set = VK_NULL_HANDLE;
}

static void list_free(GpList* l) {
    free(l->ranges);
    free(l->entries);
    memset(l, 0, sizeof *l);
}

void gp_view_destroy(GpView* gv, VkCtx* ctx) {
    if (!gv) return;
    for (int i = 0; i < gv->chunk_count; i++) {
        gpu_buffer_destroy(ctx, &gv->chunks[i].buf);
        free(gv->chunks[i].free);
    }
    for (int i = 0; i < gv->list_count; i++) list_free(&gv->lists[i]);
    for (int i = 0; i < GP_BUCKETS; i++)
        for (GpEntry *e = gv->buckets[i], *next; e; e = next) {
            next = e->next;
            free(e->lines);
            free(e);
        }
    for (int i = 0; i < TL_FRAMES_IN_FLIGHT; i++) gpu_buffer_destroy(ctx, &gv->live[i].buf);
    for (int i = 0; i < gv->pool_count; i++) vkDestroyDescriptorPool(gv->device, gv->pools[i], NULL); // with their sets
    for (int i = 0; i < RENDERER_VIEW_SLOTS; i++) target_destroy(gv, &gv->slots[i].t);
    for (int i = 0; i < gv->old_target_count; i++) target_destroy(gv, &gv->old_targets[i].t);
    free(gv->old_targets);
    layer_release(gv);
    if (gv->pipeline) vkDestroyPipeline(gv->device, gv->pipeline, NULL);
    if (gv->layout) vkDestroyPipelineLayout(gv->device, gv->layout, NULL);
    if (gv->set_layout) vkDestroyDescriptorSetLayout(gv->device, gv->set_layout, NULL);
    free(gv->chunks);
    free(gv->deferred);
    free(gv->lists);
    free(gv->shown);
    free(gv->old);
    free(gv);
}

static bool set_alloc(GpView* gv, VkDescriptorSet* set, int* pool) {
    VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
    ai.descriptorSetCount = 1;
    ai.pSetLayouts = &gv->set_layout;
    for (int i = 0; i < gv->pool_count; i++) {
        ai.descriptorPool = gv->pools[i];
        if (vkAllocateDescriptorSets(gv->device, &ai, set) == VK_SUCCESS) {
            *pool = i;
            return true;
        }
    }
    if (gv->pool_count == GP_MAX_POOLS) return false;
    VkDescriptorPoolSize size = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, GP_POOL_SETS };
    VkDescriptorPoolCreateInfo pi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    pi.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    pi.maxSets = GP_POOL_SETS;
    pi.poolSizeCount = 1;
    pi.pPoolSizes = &size;
    if (vkCreateDescriptorPool(gv->device, &pi, NULL, &gv->pools[gv->pool_count]) != VK_SUCCESS) return false;
    *pool = gv->pool_count++;
    ai.descriptorPool = gv->pools[*pool];
    return vkAllocateDescriptorSets(gv->device, &ai, set) == VK_SUCCESS;
}

static void set_write(GpView* gv, VkDescriptorSet set, VkBuffer buf, VkDeviceSize range) {
    VkDescriptorBufferInfo bi = { buf, 0, range };
    VkWriteDescriptorSet w = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
    w.dstSet = set;
    w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    w.pBufferInfo = &bi;
    vkUpdateDescriptorSets(gv->device, 1, &w, 0, NULL);
}

// Room for one more element of a malloc'd array
static bool arr_room(void** arr, int* cap, int count, size_t size) {
    if (count < *cap) return true;
    int nc = *cap ? *cap * 2 : 16;
    void* p = realloc(*arr, size * (size_t)nc);
    if (!p) return false;
    *arr = p;
    *cap = nc;
    return true;
}

// --- Chunks ------------------------------------------------------------------------------------------------------------

// A range back to its chunk's free list (first fit order, neighbors merged). Without memory it stays out until the view
// goes.
static void chunk_give(GpChunk* c, uint32_t off, uint32_t size) {
    int i = 0;
    while (i < c->free_count && c->free[i].off < off) i++;
    bool left = i > 0 && c->free[i - 1].off + c->free[i - 1].size == off;
    bool right = i < c->free_count && off + size == c->free[i].off;
    if (left) {
        c->free[i - 1].size += size + (right ? c->free[i].size : 0);
        if (right) memmove(c->free + i, c->free + i + 1, sizeof *c->free * (size_t)(--c->free_count - i));
    } else if (right) {
        c->free[i].off = off;
        c->free[i].size += size;
    } else if (arr_room((void**)&c->free, &c->free_cap, c->free_count, sizeof *c->free)) {
        memmove(c->free + i + 1, c->free + i, sizeof *c->free * (size_t)(c->free_count - i));
        c->free[i] = (GpSpace){ off, size };
        c->free_count++;
    }
}

static int chunk_new(GpView* gv, VkCtx* ctx, uint32_t size) {
    int at = 0;
    while (at < gv->chunk_count && gv->chunks[at].buf.buffer) at++;
    if (at == gv->chunk_count) {
        if (!arr_room((void**)&gv->chunks, &gv->chunk_cap, gv->chunk_count, sizeof *gv->chunks)) return -1;
        memset(&gv->chunks[gv->chunk_count++], 0, sizeof *gv->chunks);
    }
    GpChunk* c = &gv->chunks[at];
    if (!arr_room((void**)&c->free, &c->free_cap, 0, sizeof *c->free)) return -1;
    if (!gpu_buffer_create_device(ctx, &c->buf, size, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT)) {
        gpu_buffer_destroy(ctx, &c->buf);
        return -1;
    }
    if (!set_alloc(gv, &c->set, &c->pool)) {
        gpu_buffer_destroy(ctx, &c->buf);
        c->set = VK_NULL_HANDLE;
        return -1;
    }
    set_write(gv, c->set, c->buf.buffer, size);
    c->size = size;
    c->free[0] = (GpSpace){ 0, size };
    c->free_count = 1;
    return at;
}

// size bytes (a multiple of GP_STRIDE, <= block_limit): first fit, else a new chunk (of its own size when bigger)
static bool chunk_take(GpView* gv, VkCtx* ctx, uint32_t size, int* chunk, uint32_t* off) {
    for (int i = 0; i < gv->chunk_count; i++) {
        GpChunk* c = &gv->chunks[i];
        for (int k = 0; c->buf.buffer && k < c->free_count; k++) {
            if (c->free[k].size < size) continue;
            *chunk = i;
            *off = c->free[k].off;
            c->free[k].off += size;
            c->free[k].size -= size;
            if (!c->free[k].size) memmove(c->free + k, c->free + k + 1, sizeof *c->free * (size_t)(--c->free_count - k));
            return true;
        }
    }
    int at = chunk_new(gv, ctx, size > gv->chunk_bytes ? size : gv->chunk_bytes);
    if (at < 0) return false;
    GpChunk* c = &gv->chunks[at];
    *chunk = at;
    *off = 0;
    c->free[0] = (GpSpace){ size, c->size - size };
    c->free_count = c->size > size ? 1 : 0;
    return true;
}

// The ranges no frame in flight reads any more go back; the empty chunks beyond the first are released (deferred)
static void chunks_collect(GpView* gv, struct Renderer* r, VkCtx* ctx) {
    int keep = 0;
    for (int i = 0; i < gv->deferred_count; i++) {
        const GpDeferred* d = &gv->deferred[i];
        if (ctx->frame_number >= d->frame + TL_FRAMES_IN_FLIGHT) chunk_give(&gv->chunks[d->chunk], d->off, d->size);
        else gv->deferred[keep++] = *d;
    }
    gv->deferred_count = keep;
    int live = 0;
    for (int i = 0; i < gv->chunk_count; i++) live += gv->chunks[i].buf.buffer != VK_NULL_HANDLE;
    for (int i = gv->chunk_count - 1; i >= 0 && live > 1; i--) {
        GpChunk* c = &gv->chunks[i];
        if (!c->buf.buffer || c->free_count != 1 || c->free[0].size != c->size) continue;
        rnd_defer_destroy(r, ctx, &c->buf);
        set_retire(gv, ctx, &c->set, c->pool);
        c->free_count = 0;
        c->size = 0;
        live--;
    }
}

// --- Block entries -----------------------------------------------------------------------------------------------------

static uint32_t entry_bucket(uint64_t revision, uint64_t style) {
    return (uint32_t)(((revision * 0x9E3779B97F4A7C15ULL) ^ style) >> 20) % GP_BUCKETS;
}

// The points' box and widest radius (object space)
static void build_bounds(const GpBuild* b, float lo[3], float hi[3], float* radius) {
    *radius = 0.0f;
    for (int k = 0; k < 3; k++) lo[k] = hi[k] = b->pt_count ? b->pts[0].pos[k] : 0.0f;
    for (uint32_t i = 0; i < b->pt_count; i++) {
        const GpGpuPoint* p = &b->pts[i];
        for (int k = 0; k < 3; k++) {
            if (p->pos[k] < lo[k]) lo[k] = p->pos[k];
            if (p->pos[k] > hi[k]) hi[k] = p->pos[k];
        }
        if (p->radius > *radius) *radius = p->radius;
    }
}

// The block's data for the object's style: the resident one, else built, placed and uploaded. NULL without memory or
// with a failed upload (nothing kept).
static GpEntry* entry_get(GpView* gv, struct Renderer* r, VkCtx* ctx, const Scene* s, const Object* o, GpBlock* b,
                          uint64_t style) {
    uint32_t h = entry_bucket(b->revision, style);
    for (GpEntry* e = gv->buckets[h]; e; e = e->next)
        if (e->revision == b->revision && e->style == style) {
            e->used = ctx->frame_number;
            return e;
        }
    GpBuild bb;
    if (!gp_build_block(s, o, b, 0, &bb)) return NULL;
    GpEntry* e = calloc(1, sizeof *e);
    if (!e) {
        gp_build_free(&bb);
        return NULL;
    }
    e->revision = b->revision;
    e->style = style;
    e->chunk = -1;
    e->used = ctx->frame_number;
    e->strokes = b->stroke_count;
    build_bounds(&bb, e->lo, e->hi, &e->radius);
    e->lines = bb.stroke_lines; // the entry keeps them (Edit Mode's highlight)
    bb.stroke_lines = NULL;
    uint64_t pb = (uint64_t)bb.pt_count * GP_STRIDE, ib = (uint64_t)bb.idx_count * sizeof(uint32_t);
    uint64_t size = (pb + ib + GP_STRIDE - 1) / GP_STRIDE * GP_STRIDE;
    bool ok = true;
    if (ib && size > gv->block_limit) { // remembered with no data: not built again every frame
        if (!gv->limit_logged)
            fprintf(stderr, "[Tlender] Grease Pencil: um bloco de %u pontos passa do limite da GPU e não aparece\n",
                    bb.pt_count);
        gv->limit_logged = true;
    } else if (ib) {
        uint8_t* data = malloc((size_t)(pb + ib));
        int chunk = -1;
        uint32_t off = 0;
        ok = data && chunk_take(gv, ctx, (uint32_t)size, &chunk, &off);
        if (ok) {
            gp_build_rebase(&bb, off / GP_STRIDE);
            memcpy(data, bb.pts, (size_t)pb);
            memcpy(data + pb, bb.idx, (size_t)ib);
            ok = rnd_upload_data(r, ctx, gv->chunks[chunk].buf.buffer, off, data, pb + ib);
            if (!ok) chunk_give(&gv->chunks[chunk], off, (uint32_t)size); // nothing was queued: free right away
        }
        if (ok) {
            e->chunk = chunk;
            e->off = off;
            e->size = (uint32_t)size;
            e->first_index = (uint32_t)((off + pb) / sizeof(uint32_t));
            e->index_count = bb.idx_count;
            gv->resident += size;
            gv->drawable_count++;
            gv->bytes += pb + ib;
            gv->rebuilt++;
        }
        free(data);
    }
    gp_build_free(&bb);
    if (!ok) {
        free(e->lines);
        free(e);
        return NULL;
    }
    e->next = gv->buckets[h];
    gv->buckets[h] = e;
    gv->entry_count++;
    return e;
}

// Out of the cache (no list holds it); its range goes back once the frames in flight are over
static void entry_drop(GpView* gv, VkCtx* ctx, GpEntry* e) {
    GpEntry** at = &gv->buckets[entry_bucket(e->revision, e->style)];
    while (*at != e) at = &(*at)->next;
    *at = e->next;
    if (e->chunk >= 0) {
        // without memory the range stays out of its chunk until the view goes
        if (arr_room((void**)&gv->deferred, &gv->deferred_cap, gv->deferred_count, sizeof *gv->deferred))
            gv->deferred[gv->deferred_count++] = (GpDeferred){ e->chunk, e->off, e->size, ctx->frame_number };
        gv->resident -= e->size;
        gv->drawable_count--;
    }
    gv->entry_count--;
    free(e->lines);
    free(e);
}

static int older_first(const void* a, const void* b) {
    uint64_t x = (*(GpEntry* const*)a)->used, y = (*(GpEntry* const*)b)->used;
    return x < y ? -1 : x > y ? 1 : 0;
}

// After the lists: what none held for GP_GPU_IDLE_FRAMES frames goes, and past the budget the least recently used of what
// this frame doesn't hold
static void entries_evict(GpView* gv, VkCtx* ctx) {
    uint64_t now = ctx->frame_number;
    for (int i = 0; i < GP_BUCKETS; i++)
        for (GpEntry *e = gv->buckets[i], *next; e; e = next) {
            next = e->next;
            if (e->used < now && now - e->used >= GP_GPU_IDLE_FRAMES) entry_drop(gv, ctx, e);
        }
    if (gv->resident <= GP_GPU_BUDGET_BYTES) return;
    GpEntry** old = malloc(sizeof *old * (size_t)gv->entry_count);
    if (!old) return;
    int n = 0;
    for (int i = 0; i < GP_BUCKETS; i++)
        for (GpEntry* e = gv->buckets[i]; e; e = e->next)
            if (e->used < now && e->chunk >= 0) old[n++] = e;
    qsort(old, (size_t)n, sizeof *old, older_first);
    for (int i = 0; i < n && gv->resident > GP_GPU_BUDGET_BYTES; i++) entry_drop(gv, ctx, old[i]);
    free(old);
}

// --- Draw lists --------------------------------------------------------------------------------------------------------

typedef struct ListWalk {
    GpView* gv;
    struct Renderer* r;
    VkCtx* ctx;
    const Scene* s;
    const Object* o;
    uint64_t style;
    GpList* list;
} ListWalk;

static bool list_range(void* arg, int layer, int side, float ghost_alpha, GpDrawing* d) {
    ListWalk* w = arg;
    GpList* l = w->list;
    if (!d->block_count) return true;
    if (!arr_room((void**)&l->ranges, &l->range_cap, l->range_count, sizeof *l->ranges)) return false;
    GpListRange* range = &l->ranges[l->range_count];
    *range = (GpListRange){ layer, side, ghost_alpha, l->entry_count, 0 };
    for (int j = 0; j < d->block_count; j++) {
        if (!arr_room((void**)&l->entries, &l->entry_cap, l->entry_count, sizeof *l->entries)) return false;
        GpEntry* e = entry_get(w->gv, w->r, w->ctx, w->s, w->o, d->blocks[j], w->style);
        if (!e) return false;
        if (e->chunk < 0) continue;
        l->entries[l->entry_count++] = e;
        range->count++;
    }
    if (range->count) l->range_count++;
    return true;
}

// The list of an object at the scene frame, complete (only the blocks without an entry are built and uploaded). False
// without memory or with a failed upload (out empty; what was uploaded stays for the next try).
static bool list_make(GpView* gv, struct Renderer* r, VkCtx* ctx, Scene* s, int object, bool ghosts, uint64_t key,
                      GpList* out) {
    memset(out, 0, sizeof *out);
    const Object* o = &s->objects[object];
    const GpData* g = object_gpencil_c(s, o);
    ListWalk w = { gv, r, ctx, s, o, gp_object_style_key(s, o), out };
    if (!g || !gp_walk_ranges(g, s->frame_current, ghosts, list_range, &w)) {
        list_free(out);
        return false;
    }
    out->uid = g->uid;
    out->key = key;
    out->seen = true;
    return true;
}

static GpList* list_find(GpView* gv, uint32_t uid, uint64_t key) {
    for (int i = 0; i < gv->list_count; i++)
        if (gv->lists[i].uid == uid && gv->lists[i].key == key) return &gv->lists[i];
    return NULL;
}

// The lists of the shown objects: the ones kept, then the new ones (made complete BEFORE any old one goes; when one can't
// be made, an old list of the same data goes on drawing), then the rest dropped and the unused entries aged out.
static void lists_prepare(GpView* gv, struct Renderer* r, VkCtx* ctx, Scene* s, bool ghosts) {
    int n = gv->shown_count;
    for (int k = 0; k < n; k++) {
        GpList* l = list_find(gv, gv->shown[k].uid, gv->shown[k].key);
        if (l) l->seen = true;
    }
    for (int k = 0; k < n; k++) {
        GpShown* sh = &gv->shown[k];
        if (list_find(gv, sh->uid, sh->key)) continue;
        // the room first: the entries a new list takes are held by it before anything else runs
        GpList made;
        if (arr_room((void**)&gv->lists, &gv->list_cap, gv->list_count, sizeof *gv->lists) &&
            list_make(gv, r, ctx, s, sh->object, ghosts, sh->key, &made)) {
            gv->lists[gv->list_count++] = made;
            continue;
        }
        for (int i = 0; i < gv->list_count; i++)
            if (gv->lists[i].uid == sh->uid) {
                gv->lists[i].seen = true; // tried again next frame
                sh->key = gv->lists[i].key;
                break;
            }
    }
    int w = 0; // the lists of what changed or is gone (delete, undo, a new file)
    for (int i = 0; i < gv->list_count; i++) {
        if (!gv->lists[i].seen) {
            list_free(&gv->lists[i]);
            continue;
        }
        for (int k = 0; k < gv->lists[i].entry_count; k++) gv->lists[i].entries[k]->used = ctx->frame_number;
        gv->lists[w++] = gv->lists[i];
    }
    gv->list_count = w;
    entries_evict(gv, ctx);
}

// FNV over 32-bit words (every size here is a multiple of 4)
static uint64_t hash_words(uint64_t h, const void* data, size_t bytes) {
    const uint32_t* p = data;
    for (size_t i = 0; i < bytes / 4; i++) h = (h ^ p[i]) * 1099511628211ULL;
    return h;
}

static void live_prepare(GpView* gv, VkCtx* ctx, Scene* s, const GpLiveStroke* live) {
    GpLiveSlot* sl = &gv->live[ctx->frame % TL_FRAMES_IN_FLIGHT]; // its fence was waited: the GPU is done with it
    sl->idx_count = 0;
    if (!live || live->count <= 0) return;
    GpBuild b;
    if (!gp_build_live(s, live, &b)) return;
    if (b.range_count && b.pt_count <= gv->max_points) {
        VkDeviceSize pb = (VkDeviceSize)b.pt_count * sizeof(GpGpuPoint), ib = (VkDeviceSize)b.idx_count * sizeof(uint32_t);
        if (pb > sl->pt_bytes || sl->idx_off + ib > sl->buf.size || !sl->buf.buffer) {
            VkDeviceSize cap = (pb * 2 + 65535) & ~(VkDeviceSize)65535;
            gpu_buffer_destroy(ctx, &sl->buf); // this slot's frame is over: nothing reads it
            sl->pt_bytes = 0;
            bool made = false;
            // 12 indices per point (4 bytes each) against its 48 bytes: the points' size is enough
            if (gpu_buffer_create(ctx, &sl->buf, NULL, cap + cap, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                  VK_BUFFER_USAGE_INDEX_BUFFER_BIT) &&
                (sl->set || set_alloc(gv, &sl->set, &sl->pool))) {
                sl->buf.size = cap + cap;
                sl->pt_bytes = cap;
                sl->idx_off = cap;
                set_write(gv, sl->set, sl->buf.buffer, cap); // only now that the new buffer exists
                made = true;
            }
            if (!made) { // no set may go on naming the destroyed buffer
                gpu_buffer_destroy(ctx, &sl->buf);
                set_retire(gv, ctx, &sl->set, sl->pool);
            }
        }
        if (sl->pt_bytes >= pb && sl->idx_off + ib <= sl->buf.size) {
            void* mapped = NULL;
            if (vkMapMemory(ctx->device, sl->buf.memory, 0, sl->buf.size, 0, &mapped) == VK_SUCCESS) {
                // the shader's pts.length() is the bound range: the rest is zeroed so no stale point is a neighbor
                memcpy(mapped, b.pts, (size_t)pb);
                memset((char*)mapped + pb, 0, (size_t)(sl->pt_bytes - pb));
                memcpy((char*)mapped + sl->idx_off, b.idx, (size_t)ib);
                vkUnmapMemory(ctx->device, sl->buf.memory);
                sl->idx_count = b.idx_count;
                sl->range = b.ranges[0];
                sl->object = live->object;
                build_bounds(&b, sl->lo, sl->hi, &sl->radius);
                sl->hash = hash_words(hash_words(1469598103934665603ULL, b.pts, (size_t)pb), b.idx, (size_t)ib);
                gv->bytes += pb + ib;
            }
        }
    }
    gp_build_free(&b);
}

void gp_view_prepare(GpView* gv, struct Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, Scene* s,
                     const struct GpLiveStroke* live, bool onion) {
    (void)cmd; // the uploads go through rnd_upload_data
    if (!gv) return;
    gv->rebuilt = 0;
    gv->bytes = 0;
    int keep = 0;
    for (int i = 0; i < gv->old_count; i++) {
        if (ctx->frame_number >= gv->old[i].frame + TL_FRAMES_IN_FLIGHT)
            vkFreeDescriptorSets(gv->device, gv->pools[gv->old[i].pool], 1, &gv->old[i].set);
        else gv->old[keep++] = gv->old[i];
    }
    gv->old_count = keep;
    chunks_collect(gv, r, ctx);
    for (int i = 0; i < gv->list_count; i++) gv->lists[i].seen = false;
    gv->shown_count = 0;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        const GpData* g = o->type == OBJ_GPENCIL && o->visible ? object_gpencil_c(s, o) : NULL;
        if (!g) continue;
        if (gv->shown_count == gv->shown_cap) {
            int cap = gv->shown_cap ? gv->shown_cap * 2 : 16;
            GpShown* p = realloc(gv->shown, sizeof *p * (size_t)cap);
            if (!p) break;
            gv->shown = p, gv->shown_cap = cap;
        }
        gv->shown[gv->shown_count++] = (GpShown){ i, g->uid, gp_build_key(s, i, s->frame_current, onion) };
    }
    lists_prepare(gv, r, ctx, s, onion);
    live_prepare(gv, ctx, s, live);
    gv->passes = gv->layer_strokes = gv->clears = 0;
    targets_collect(gv, ctx, gv->shown_count > 0 || gv->live[ctx->frame % TL_FRAMES_IN_FLIGHT].idx_count > 0);
}

static void gp_push(const View3D* v, mat4 model, int w, int h, const GpDrawRange* range, GpPush* pc) {
    memset(pc, 0, sizeof *pc);
    mat4 mvp = mat4_mul(v->viewproj, model);
    memcpy(pc->mvp, mvp.m, sizeof pc->mvp);
    mat4 inv;
    if (!mat4_inverse(model, &inv)) inv = mat4_identity();
    bool ortho = v->ortho || (v->camera_view && v->cam_ortho);
    vec3 eye = ortho ? mat4_mul_dir(inv, v3_scale(v->forward, -1.0f)) : mat4_mul_point(inv, v->eye);
    pc->eye[0] = eye.x, pc->eye[1] = eye.y, pc->eye[2] = eye.z, pc->eye[3] = ortho ? 0.0f : 1.0f;
    memcpy(pc->tint, range->tint, sizeof pc->tint);
    pc->viewport[0] = (float)w, pc->viewport[1] = (float)h;
    pc->opacity = range->opacity;
    pc->min_px = 0.5f;
    pc->flags = range->ghost_side ? GPPUSH_GHOST : 0;
}

// The range as it looks now: the layer's opacity and tint (or the onion's color) of this moment. False for a layer that
// is gone (an old list kept after a failed upload). Only layer, ghost_side, opacity and tint of out are used.
static bool range_look(const GpData* g, const GpListRange* range, GpDrawRange* out) {
    if (range->layer < 0 || range->layer >= g->layer_count) return false;
    const GpLayer* l = &g->layers[range->layer];
    memset(out, 0, sizeof *out);
    out->layer = range->layer;
    out->ghost_side = range->ghost_side;
    out->opacity = l->opacity * range->ghost_alpha;
    if (range->ghost_side && g->onion.use_colors) {
        const float* c = range->ghost_side < 0 ? g->onion.color_before : g->onion.color_after;
        out->tint[0] = c[0], out->tint[1] = c[1], out->tint[2] = c[2], out->tint[3] = 1.0f;
    } else {
        memcpy(out->tint, l->tint, sizeof out->tint);
    }
    return true;
}

typedef struct GpSorted {
    float depth;
    int shown;
} GpSorted;

static int back_to_front(const void* a, const void* b) {
    float x = ((const GpSorted*)a)->depth, y = ((const GpSorted*)b)->depth;
    return x < y ? 1 : x > y ? -1 : 0;
}

// What a view draws, in order: per shown object back to front its ranges, the live stroke among its object's
typedef struct GpPlan {
    const Scene* s;
    const View3D* v;
    bool onion;
    int w, h;                // the view's size in framebuffer pixels
    GpSorted* sorted;
    GpSorted local[64];
    int count;
    const GpLiveSlot* live;  // NULL: the view doesn't show the stroke being drawn
} GpPlan;

static bool plan_make(GpView* gv, const VkCtx* ctx, const Scene* s, const View3D* v, bool onion, GpPlan* p) {
    p->s = s, p->v = v, p->onion = onion;
    int px, py;
    renderer_view_pixels(v, &px, &py, &p->w, &p->h);
    p->count = 0;
    p->sorted = gv->shown_count > 64 ? malloc(sizeof *p->sorted * (size_t)gv->shown_count) : p->local;
    if (!p->sorted) return false;
    for (int i = 0; i < gv->shown_count; i++) {
        int oi = gv->shown[i].object;
        if (oi >= s->object_count || !s->objects[oi].visible || !view3d_shows(v, &s->objects[oi])) continue;
        p->sorted[p->count].shown = i;
        p->sorted[p->count++].depth = v3_dot(v3_sub(object_world_pos(&s->objects[oi]), v->eye), v->forward);
    }
    qsort(p->sorted, (size_t)p->count, sizeof *p->sorted, back_to_front);
    const GpLiveSlot* sl = &gv->live[ctx->frame % TL_FRAMES_IN_FLIGHT];
    bool live = sl->idx_count && sl->set && sl->object >= 0 && sl->object < s->object_count &&
                view3d_shows(v, &s->objects[sl->object]);
    p->live = live ? sl : NULL;
    return true;
}

static void plan_free(GpPlan* p) {
    if (p->sorted != p->local) free(p->sorted);
}

// One (object, layer, shown keyframe or ghost) of the plan, or the live stroke (entries NULL)
typedef struct GpItem {
    GpPush pc;
    GpEntry* const* entries;
    int count;
    const GpLiveSlot* live;
    mat4 model;
    uint32_t uid;
    uint64_t key;
} GpItem;

typedef void (*GpItemFn)(void* arg, const GpItem* item);

static void plan_live(const GpPlan* p, GpItemFn fn, void* arg) {
    GpItem it;
    memset(&it, 0, sizeof it);
    it.model = object_matrix(&p->s->objects[p->live->object]);
    gp_push(p->v, it.model, p->w, p->h, &p->live->range, &it.pc);
    const GpData* g = object_gpencil_c(p->s, &p->s->objects[p->live->object]);
    if (g && g->in_front) it.pc.flags |= GPPUSH_FRONT;
    it.live = p->live;
    fn(arg, &it);
}

// The stroke being drawn comes in its object right after what its layer shows (ghosts, then the keyframe), where it will
// land on release: before the first range of a layer above, even when its own layer shows nothing yet
static void plan_walk(GpView* gv, const GpPlan* p, GpItemFn fn, void* arg) {
    bool live_drawn = !p->live;
    for (int k = 0; k < p->count; k++) {
        const GpShown* sh = &gv->shown[p->sorted[k].shown];
        const GpList* list = list_find(gv, sh->uid, sh->key);
        const GpData* g = object_gpencil_c(p->s, &p->s->objects[sh->object]);
        if (!list || !g || g->uid != sh->uid) continue;
        GpItem it;
        memset(&it, 0, sizeof it);
        it.model = object_matrix(&p->s->objects[sh->object]);
        it.uid = sh->uid;
        it.key = sh->key;
        bool mine = !live_drawn && p->live->object == sh->object;
        for (int j = 0; j < list->range_count; j++) {
            const GpListRange* range = &list->ranges[j];
            if (mine && !live_drawn && range->layer > p->live->range.layer) {
                plan_live(p, fn, arg);
                live_drawn = true;
            }
            GpDrawRange now;
            if ((!p->onion && range->ghost_side) || !range_look(g, range, &now)) continue;
            gp_push(p->v, it.model, p->w, p->h, &now, &it.pc);
            if (g->in_front) it.pc.flags |= GPPUSH_FRONT;
            it.entries = list->entries + range->first;
            it.count = range->count;
            fn(arg, &it);
        }
        if (mine && !live_drawn) {
            plan_live(p, fn, arg);
            live_drawn = true;
        }
    }
    if (!live_drawn) plan_live(p, fn, arg); // its object has nothing in the lists yet
}

typedef struct GpRecord { // recording the draws of a plan, into the window or into a layer target
    GpView* gv;
    VkCommandBuffer cmd;
    int bound;       // the chunk whose set and indices are bound (-1: none)
    bool layer;
    uint32_t n, per_clear; // the layer pass: the strokes since the last depth clear, and how many fit
    float band;
    VkRect2D box;
} GpRecord;

// One draw of `strokes` strokes. In the layer pass it is made twice (interiors, then edges) with the strokes' ordinals.
static void record_draw(GpRecord* rc, GpPush pc, uint32_t strokes, uint32_t index_count, uint32_t first_index) {
    if (!rc->layer) {
        vkCmdDrawIndexed(rc->cmd, index_count, 1, first_index, 0, 0);
        return;
    }
    if (rc->n + strokes > rc->per_clear && rc->n) { // the bands ran out: a fresh depth, still over what is there
        VkClearAttachment at = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, { { { 1.0f, 0 } } } };
        at.clearValue.depthStencil.depth = 1.0f;
        VkClearRect rect = { rc->box, 0, 1 };
        vkCmdClearAttachments(rc->cmd, 1, &at, 1, &rect);
        rc->n = 0;
        rc->gv->clears++;
    }
    pc.pad0 = rc->n;
    pc.pad1[0] = rc->band;
    for (int edges = 0; edges < 2; edges++) {
        pc.flags = (pc.flags & (GPPUSH_GHOST | GPPUSH_FRONT)) | GPPUSH_LAYER | (edges ? GPPUSH_EDGES : 0);
        vkCmdPushConstants(rc->cmd, rc->gv->layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                           sizeof pc, &pc);
        vkCmdDrawIndexed(rc->cmd, index_count, 1, first_index, 0, 0);
    }
    rc->n += strokes;
    rc->gv->layer_strokes += (int)strokes;
}

static void record_item(void* arg, const GpItem* it) {
    GpRecord* rc = arg;
    GpView* gv = rc->gv;
    if (!rc->layer) // kept across the sets: the same layout
        vkCmdPushConstants(rc->cmd, gv->layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                           sizeof it->pc, &it->pc);
    if (it->live) {
        vkCmdBindDescriptorSets(rc->cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, gv->layout, 0, 1, &it->live->set, 0, NULL);
        vkCmdBindIndexBuffer(rc->cmd, it->live->buf.buffer, it->live->idx_off, VK_INDEX_TYPE_UINT32);
        rc->bound = -1;
        record_draw(rc, it->pc, 1, it->live->idx_count, it->live->range.first_index);
        return;
    }
    for (int i = 0; i < it->count; i++) {
        const GpEntry* e = it->entries[i];
        if (e->chunk != rc->bound) {
            rc->bound = e->chunk;
            const GpChunk* c = &gv->chunks[rc->bound];
            vkCmdBindDescriptorSets(rc->cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, gv->layout, 0, 1, &c->set, 0, NULL);
            vkCmdBindIndexBuffer(rc->cmd, c->buf.buffer, 0, VK_INDEX_TYPE_UINT32);
        }
        record_draw(rc, it->pc, (uint32_t)e->strokes, e->index_count, e->first_index);
    }
}

void gp_view_draw(GpView* gv, struct Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, const Scene* s, const View3D* v,
                  bool onion) {
    (void)r;
    if (!gv) return;
    if (!gv->shown_count && !gv->live[ctx->frame % TL_FRAMES_IN_FLIGHT].idx_count) return;
    GpPlan plan;
    if (!plan_make(gv, ctx, s, v, onion, &plan)) return;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, gv->pipeline);
    GpRecord rc = { gv, cmd, -1 };
    plan_walk(gv, &plan, record_item, &rc);
    plan_free(&plan);
}

// --- The layer pass and the composite --------------------------------------------------------------------------------

typedef struct GpSurvey { // what a view's layer would hold: its key and the screen box
    int w, h;
    uint64_t key;
    float x0, y0, x1, y1; // pixels
} GpSurvey;

// The box's eight corners on screen, grown by the radius (miter and caps) in object space; the whole view when a corner
// is behind the eye
static void survey_box(GpSurvey* sv, const GpPush* pc, const float lo[3], const float hi[3], float radius) {
    const float* m = pc->mvp;
    float grow = radius * 1.5f;
    for (int c = 0; c < 8; c++) {
        float x = (c & 1) ? hi[0] + grow : lo[0] - grow, y = (c & 2) ? hi[1] + grow : lo[1] - grow;
        float z = (c & 4) ? hi[2] + grow : lo[2] - grow;
        float cx = m[0] * x + m[4] * y + m[8] * z + m[12], cy = m[1] * x + m[5] * y + m[9] * z + m[13];
        float cw = m[3] * x + m[7] * y + m[11] * z + m[15];
        if (!(cw > 1e-4f)) {
            sv->x0 = sv->y0 = 0.0f, sv->x1 = (float)sv->w, sv->y1 = (float)sv->h;
            return;
        }
        float px = (cx / cw * 0.5f + 0.5f) * (float)sv->w, py = (cy / cw * 0.5f + 0.5f) * (float)sv->h;
        sv->x0 = px < sv->x0 ? px : sv->x0, sv->x1 = px > sv->x1 ? px : sv->x1;
        sv->y0 = py < sv->y0 ? py : sv->y0, sv->y1 = py > sv->y1 ? py : sv->y1;
    }
}

static void survey_item(void* arg, const GpItem* it) {
    GpSurvey* sv = arg;
    // the push has the matrices, the eye, the view's size and the layer's opacity and tint (the onion's colors)
    sv->key = hash_words(sv->key, &it->pc, sizeof it->pc);
    if (it->live) {
        sv->key = hash_words(sv->key, &it->live->hash, sizeof it->live->hash);
        survey_box(sv, &it->pc, it->live->lo, it->live->hi, it->live->radius);
        return;
    }
    sv->key = hash_words(sv->key, &it->uid, sizeof it->uid);
    sv->key = hash_words(sv->key, &it->key, sizeof it->key);
    sv->key = hash_words(sv->key, &it->count, sizeof it->count);
    for (int i = 0; i < it->count; i++) survey_box(sv, &it->pc, it->entries[i]->lo, it->entries[i]->hi, it->entries[i]->radius);
}

void gp_view_prepass(GpView* gv, struct Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, const Scene* s, const View3D* v,
                     int slot, const struct GpLiveStroke* live, bool onion) {
    (void)r, (void)live; // the stroke being drawn is in this frame's ring since gp_view_prepare
    if (!gv || !gv->layer_pipeline || slot < 0 || slot >= RENDERER_VIEW_SLOTS) return;
    GpViewSlot* sl = &gv->slots[slot];
    sl->drawn = 0;
    sl->prepassed = ctx->frame_number;
    int px, py, w, h;
    renderer_view_pixels(v, &px, &py, &w, &h);
    if (w < 1 || h < 1) return;
    GpPlan plan;
    if (!plan_make(gv, ctx, s, v, onion, &plan)) return;
    GpSurvey sv = { w, h, 1469598103934665603ULL, 1e30f, 1e30f, -1e30f, -1e30f };
    plan_walk(gv, &plan, survey_item, &sv);
    // 4 px more: the antialiased edge and the lines widened to the thinnest width
    int x0 = sv.x0 - 4.0f > 0.0f ? (int)(sv.x0 - 4.0f) : 0, y0 = sv.y0 - 4.0f > 0.0f ? (int)(sv.y0 - 4.0f) : 0;
    int x1 = sv.x1 + 5.0f < (float)w ? (int)(sv.x1 + 5.0f) : w, y1 = sv.y1 + 5.0f < (float)h ? (int)(sv.y1 + 5.0f) : h;
    if (!(sv.x1 >= sv.x0) || x1 <= x0 || y1 <= y0) { // nothing on screen: no pass, nothing to lay over
        sl->empty = true;
        sl->view = v;
        sl->drawn = ctx->frame_number + 1;
        plan_free(&plan);
        return;
    }
    if (sl->t.fb && (sl->t.w != w || sl->t.h != h)) target_retire(gv, ctx, sl);
    if (!sl->t.fb && !target_make(gv, ctx, &sl->t, w, h)) {
        if (!gv->fallback_logged)
            fprintf(stderr, "[Tlender] Grease Pencil: sem memória para a camada da vista; o desenho vai direto na janela\n");
        gv->fallback_logged = true;
        plan_free(&plan);
        return;
    }
    sl->empty = false;
    sl->view = v;
    sl->used = ctx->frame_number;
    sl->drawn = ctx->frame_number + 1;
    uint32_t on = onion ? 1u : 0u;
    uint64_t key = hash_words(sv.key, &on, sizeof on);
    if (!key) key = 1;
    if (key == sl->key) { // a still view: last frame's pass stands
        plan_free(&plan);
        return;
    }
    sl->key = key;
    sl->box = (VkRect2D){ { x0, y0 }, { (uint32_t)(x1 - x0), (uint32_t)(y1 - y0) } };
    VkClearValue clears[3];
    memset(clears, 0, sizeof clears);
    clears[1].color.float32[0] = 1.0f;
    clears[2].depthStencil.depth = 1.0f;
    VkRenderPassBeginInfo bi = { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
    bi.renderPass = gv->layer_pass;
    bi.framebuffer = sl->t.fb;
    bi.renderArea = sl->box;
    bi.clearValueCount = 3;
    bi.pClearValues = clears;
    vkCmdBeginRenderPass(cmd, &bi, VK_SUBPASS_CONTENTS_INLINE);
    VkViewport vp = { 0.0f, 0.0f, (float)w, (float)h, 0.0f, 1.0f };
    vkCmdSetViewport(cmd, 0, 1, &vp);
    vkCmdSetScissor(cmd, 0, 1, &sl->box);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, gv->layer_pipeline);
    GpRecord rc = { gv, cmd, -1, true, 0, gp_layer_strokes_per_clear(gv->depth_format), gp_layer_band(gv->depth_format),
                    sl->box };
    plan_walk(gv, &plan, record_item, &rc);
    vkCmdEndRenderPass(cmd);
    gv->passes++;
    plan_free(&plan);
}

// The part of the window the view's draws are clipped to (rnd_view_bind's scissor)
static bool view_scissor(const VkCtx* ctx, const View3D* v, VkRect2D* out, int* px, int* py) {
    int pw, ph;
    renderer_view_pixels(v, px, py, &pw, &ph);
    out->offset.x = *px < 0 ? 0 : *px;
    out->offset.y = *py < 0 ? 0 : *py;
    int w = *px + pw - out->offset.x, h = *py + ph - out->offset.y;
    if (out->offset.x + w > (int)ctx->extent.width) w = (int)ctx->extent.width - out->offset.x;
    if (out->offset.y + h > (int)ctx->extent.height) h = (int)ctx->extent.height - out->offset.y;
    out->extent.width = w > 0 ? (uint32_t)w : 0;
    out->extent.height = h > 0 ? (uint32_t)h : 0;
    return w > 0 && h > 0;
}

void gp_view_draw_slot(GpView* gv, struct Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, const Scene* s,
                       const View3D* v, int slot, bool onion) {
    if (!gv) return;
    GpViewSlot* sl = slot >= 0 && slot < RENDERER_VIEW_SLOTS ? &gv->slots[slot] : NULL;
    if (!sl || sl->drawn != ctx->frame_number + 1 || sl->view != v) { // no layer this frame: straight into the window
        gp_view_draw(gv, r, ctx, cmd, s, v, onion);
        return;
    }
    if (sl->empty) return;
    VkRect2D view;
    int px, py;
    if (!view_scissor(ctx, v, &view, &px, &py)) return;
    // only the box the pass drew holds anything: the composite is clipped to it
    int x0 = px + sl->box.offset.x, y0 = py + sl->box.offset.y;
    int x1 = x0 + (int)sl->box.extent.width, y1 = y0 + (int)sl->box.extent.height;
    int vx1 = view.offset.x + (int)view.extent.width, vy1 = view.offset.y + (int)view.extent.height;
    x0 = x0 > view.offset.x ? x0 : view.offset.x, y0 = y0 > view.offset.y ? y0 : view.offset.y;
    x1 = x1 < vx1 ? x1 : vx1, y1 = y1 < vy1 ? y1 : vy1;
    if (x1 <= x0 || y1 <= y0) return;
    VkRect2D clip = { { x0, y0 }, { (uint32_t)(x1 - x0), (uint32_t)(y1 - y0) } };
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, gv->composite_pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, gv->composite_layout, 0, 1, &sl->t.set, 0, NULL);
    GpCompositePush pc = { { px, py }, { sl->t.w, sl->t.h } };
    vkCmdPushConstants(cmd, gv->composite_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc, &pc);
    vkCmdSetScissor(cmd, 0, 1, &clip);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdSetScissor(cmd, 0, 1, &view);
}

// Edit Mode's highlight (gpencil_gpu.h): the selected strokes' own indices again, as a thin line over everything
void gp_view_draw_selection(GpView* gv, struct Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, const Scene* s,
                            const View3D* v, int object, const float color[4]) {
    (void)r, (void)ctx;
    if (!gv || object < 0 || object >= s->object_count) return;
    const Object* o = &s->objects[object];
    const GpData* g = o->type == OBJ_GPENCIL && o->visible && view3d_shows(v, o) ? object_gpencil_c(s, o) : NULL;
    if (!g) return;
    uint64_t style = 0;
    GpPush pc;
    bool bound_pipeline = false;
    int bound = -1;
    for (int li = 0; li < g->layer_count; li++) {
        const GpLayer* l = &g->layers[li];
        int at = l->hide ? -1 : gp_layer_frame_at(l, s->frame_current);
        const GpDrawing* d = at >= 0 ? l->frames[at].drawing : NULL;
        if (!d || !d->sel_count) continue;
        for (int j = 0; j < d->block_count; j++) {
            const GpBlock* bk = d->blocks[j];
            const uint8_t* sel = d->sel + d->block_first[j];
            if (!memchr(sel, 1, (size_t)bk->stroke_count)) continue;
            if (!style) style = gp_object_style_key(s, o);
            const GpEntry* e = gv->buckets[entry_bucket(bk->revision, style)];
            while (e && !(e->revision == bk->revision && e->style == style)) e = e->next;
            if (!e || e->chunk < 0 || !e->lines) continue; // not uploaded (yet): the next frame
            if (!bound_pipeline) {
                bound_pipeline = true;
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, gv->pipeline);
                GpDrawRange look;
                memset(&look, 0, sizeof look);
                memcpy(look.tint, color, sizeof(float) * 3);
                look.tint[3] = 1.0f;
                look.opacity = color[3];
                int px, py, w, h;
                renderer_view_pixels(v, &px, &py, &w, &h);
                gp_push(v, object_matrix(o), w, h, &look, &pc);
                pc.flags = GPPUSH_SELECT | GPPUSH_FRONT;
                // a thin line that stays visible on dense screens (the signature carries no interface scale)
                pc.min_px = 1.5f * (v->fb_scale_x > 1.0f ? v->fb_scale_x : 1.0f);
            }
            if (e->chunk != bound) {
                bound = e->chunk;
                const GpChunk* c = &gv->chunks[bound];
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, gv->layout, 0, 1, &c->set, 0, NULL);
                vkCmdBindIndexBuffer(cmd, c->buf.buffer, 0, VK_INDEX_TYPE_UINT32);
            }
            vkCmdPushConstants(cmd, gv->layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc, &pc);
            // one draw per run of selected strokes whose lines touch (a fill between them breaks the run)
            uint32_t first = 0, count = 0;
            for (int k = 0; k < bk->stroke_count && k < e->strokes; k++) {
                if (!sel[k] || !e->lines[2 * k + 1]) continue;
                if (count && first + count == e->lines[2 * k]) {
                    count += e->lines[2 * k + 1];
                    continue;
                }
                if (count) vkCmdDrawIndexed(cmd, count, 1, e->first_index + first, 0, 0);
                first = e->lines[2 * k], count = e->lines[2 * k + 1];
            }
            if (count) vkCmdDrawIndexed(cmd, count, 1, e->first_index + first, 0, 0);
        }
    }
}

void gp_view_layer_stats(const GpView* gv, int* passes, int* strokes, int* clears) {
    if (passes) *passes = gv ? gv->passes : 0;
    if (strokes) *strokes = gv ? gv->layer_strokes : 0;
    if (clears) *clears = gv ? gv->clears : 0;
}

void gp_view_layer_memory(const GpView* gv, uint64_t* bytes, int* targets) {
    uint64_t total = 0;
    int n = 0;
    for (int i = 0; gv && i < RENDERER_VIEW_SLOTS; i++)
        if (gv->slots[i].t.fb) total += gv->slots[i].t.bytes, n++;
    if (bytes) *bytes = total;
    if (targets) *targets = n;
}

static float srgb_to_linear(float c) { return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f); }

bool gp_view_layer_read(GpView* gv, VkCtx* ctx, int slot, float* rgba, float* z, int w, int h) {
    if (!gv || slot < 0 || slot >= RENDERER_VIEW_SLOTS || !rgba || !z) return false;
    const GpViewSlot* sl = &gv->slots[slot];
    if (!sl->t.fb || !sl->key || sl->t.w != w || sl->t.h != h) return false;
    size_t pixels = (size_t)w * h;
    GpuBuffer back;
    if (!gpu_buffer_create(ctx, &back, NULL, pixels * 8, VK_BUFFER_USAGE_TRANSFER_DST_BIT)) return false;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandPoolCreateInfo pi = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
    pi.queueFamilyIndex = ctx->queue_family;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    bool ok = vkCreateCommandPool(gv->device, &pi, NULL, &pool) == VK_SUCCESS;
    if (ok) {
        VkCommandBufferAllocateInfo ai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
        ai.commandPool = pool;
        ai.commandBufferCount = 1;
        ok = vkAllocateCommandBuffers(gv->device, &ai, &cmd) == VK_SUCCESS;
    }
    if (ok) {
        VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
        vkBeginCommandBuffer(cmd, &bi);
        VkImageMemoryBarrier ib[2];
        memset(ib, 0, sizeof ib);
        for (int i = 0; i < 2; i++) {
            ib[i].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            ib[i].srcAccessMask = 0;
            ib[i].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            ib[i].oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            ib[i].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            ib[i].srcQueueFamilyIndex = ib[i].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            ib[i].image = i ? sl->t.z.image : sl->t.color.image;
            ib[i].subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            ib[i].subresourceRange.levelCount = ib[i].subresourceRange.layerCount = 1;
        }
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL,
                             2, ib);
        for (int i = 0; i < 2; i++) {
            VkBufferImageCopy region = { 0 };
            region.bufferOffset = (VkDeviceSize)i * pixels * 4;
            region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            region.imageSubresource.layerCount = 1;
            region.imageExtent.width = (uint32_t)w, region.imageExtent.height = (uint32_t)h, region.imageExtent.depth = 1;
            vkCmdCopyImageToBuffer(cmd, ib[i].image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, back.buffer, 1, &region);
            ib[i].srcAccessMask = 0;
            ib[i].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            ib[i].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            ib[i].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        }
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, NULL, 0, NULL,
                             2, ib);
        VkMemoryBarrier host = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, NULL, VK_ACCESS_TRANSFER_WRITE_BIT,
                                 VK_ACCESS_HOST_READ_BIT };
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0, NULL, 0, NULL);
        vkEndCommandBuffer(cmd);
        VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
        si.commandBufferCount = 1;
        si.pCommandBuffers = &cmd;
        ok = vkQueueSubmit(ctx->queue, 1, &si, VK_NULL_HANDLE) == VK_SUCCESS && vkQueueWaitIdle(ctx->queue) == VK_SUCCESS;
    }
    void* mapped = NULL;
    ok = ok && vkMapMemory(gv->device, back.memory, 0, VK_WHOLE_SIZE, 0, &mapped) == VK_SUCCESS;
    if (ok) {
        const uint8_t* c = mapped;
        const float* depth = (const float*)((const uint8_t*)mapped + pixels * 4);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                size_t i = (size_t)y * w + x;
                bool in = x >= sl->box.offset.x && y >= sl->box.offset.y &&
                          x < sl->box.offset.x + (int)sl->box.extent.width &&
                          y < sl->box.offset.y + (int)sl->box.extent.height; // outside the pass's area: nothing
                for (int k = 0; k < 3; k++) rgba[4 * i + k] = in ? srgb_to_linear((float)c[4 * i + k] / 255.0f) : 0.0f;
                rgba[4 * i + 3] = in ? (float)c[4 * i + 3] / 255.0f : 0.0f;
                z[i] = in ? depth[i] : 1.0f;
            }
        vkUnmapMemory(gv->device, back.memory);
    }
    if (pool) vkDestroyCommandPool(gv->device, pool, NULL);
    gpu_buffer_destroy(ctx, &back);
    return ok;
}

void gp_view_stats(const GpView* gv, int* rebuilt, uint64_t* bytes) {
    if (rebuilt) *rebuilt = gv ? gv->rebuilt : 0;
    if (bytes) *bytes = gv ? gv->bytes : 0;
}

void gp_view_memory(const GpView* gv, uint64_t* resident, int* entries, int* chunks) {
    int live = 0;
    for (int i = 0; gv && i < gv->chunk_count; i++) live += gv->chunks[i].buf.buffer != VK_NULL_HANDLE;
    if (resident) *resident = gv ? gv->resident : 0;
    if (entries) *entries = gv ? gv->drawable_count : 0;
    if (chunks) *chunks = live;
}

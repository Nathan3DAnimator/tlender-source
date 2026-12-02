// Hair in the viewport (hair_gpu.h): buffers per hair, the compute dispatches and the draws.
#include "hair_gpu_internal.h"
#include "gpu_pipeline_cache.h"
#include "vkctx.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hair.h"
#include "hair_dynamics.h"
#include "platform.h"

int hair_gpu_layout = 0;
static uint32_t g_next_uid = 1; // the HairGpu ids of every device (main thread)

static const uint32_t hair_comp_spv[] =
#include "hair.comp.inc"
    ;
static const uint32_t hair_vert_spv[] =
#include "hair.vert.inc"
    ;
static const uint32_t hair_frag_spv[] =
#include "hair.frag.inc"
    ;
static const uint32_t hair_inst_vert_spv[] =
#include "hair_inst.vert.inc"
    ;
static const uint32_t hair_ribbon_comp_spv[] =
#include "hair_ribbon.comp.inc"
    ;
static const uint32_t mesh_frag_spv[] =
#include "mesh.frag.inc"
    ;

#define HG_BINDINGS 6
enum { B_REC = 0, B_GUIDES, B_REST, B_DEF, B_OUT, B_PARAMS };

typedef struct HairPush {
    uint32_t mode, count, segs, flags;
    float straight, inst_scale, inst_random, inst_tilt;
} HairPush;

typedef struct RibbonPush { // hair_ribbon.comp
    float cam[4];
    uint32_t count, segs, out_base, pad;
    float r_root, r_tip, widen, lod_dist;
} RibbonPush;


// ---------------------------------------------------------------------------
// Buffers
// ---------------------------------------------------------------------------

static void buf_destroy(HairDevice* d, HBuf* b) {
    if (b->map) vkUnmapMemory(d->device, b->mem);
    if (b->buf) vkDestroyBuffer(d->device, b->buf, NULL);
    if (b->mem) vkFreeMemory(d->device, b->mem, NULL);
    memset(b, 0, sizeof *b);
}

static bool buf_create(HairDevice* d, HBuf* b, VkDeviceSize size, VkBufferUsageFlags usage, bool host) {
    memset(b, 0, sizeof *b);
    if (size < 16) size = 16;
    VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    bi.size = size;
    bi.usage = usage;
    bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(d->device, &bi, NULL, &b->buf) != VK_SUCCESS) return false;
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(d->device, b->buf, &req);
    VkMemoryPropertyFlags want = host ? VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
                                      : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    uint32_t type = UINT32_MAX;
    for (uint32_t i = 0; i < d->mem.memoryTypeCount && type == UINT32_MAX; i++)
        if ((req.memoryTypeBits & (1u << i)) && (d->mem.memoryTypes[i].propertyFlags & want) == want) type = i;
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = type;
    if (type == UINT32_MAX || vkAllocateMemory(d->device, &ai, NULL, &b->mem) != VK_SUCCESS) {
        vkDestroyBuffer(d->device, b->buf, NULL);
        b->buf = VK_NULL_HANDLE;
        return false;
    }
    vkBindBufferMemory(d->device, b->buf, b->mem, 0);
    b->size = size;
    if (host && vkMapMemory(d->device, b->mem, 0, size, 0, &b->map) != VK_SUCCESS) {
        buf_destroy(d, b);
        return false;
    }
    return true;
}

// A host buffer of at least `size` (grown by half again, so growing a little doesn't make a new one every time).
static bool host_fit(HairDevice* d, HBuf* b, VkDeviceSize size, VkBufferUsageFlags usage) {
    if (b->buf && b->size >= size) return true;
    buf_destroy(d, b);
    return buf_create(d, b, size + size / 2, usage, true);
}

static VkCommandBuffer once_begin(HairDevice* d) {
    VkCommandBufferAllocateInfo ai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
    ai.commandPool = d->pool;
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount = 1;
    VkCommandBuffer cmd;
    if (vkAllocateCommandBuffers(d->device, &ai, &cmd) != VK_SUCCESS) return VK_NULL_HANDLE;
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &bi);
    return cmd;
}

static bool once_end(HairDevice* d, VkCommandBuffer cmd) {
    vkEndCommandBuffer(cmd);
    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    vkResetFences(d->device, 1, &d->fence);
    bool ok = vkQueueSubmit(d->queue, 1, &si, d->fence) == VK_SUCCESS &&
              vkWaitForFences(d->device, 1, &d->fence, VK_TRUE, UINT64_MAX) == VK_SUCCESS;
    vkFreeCommandBuffers(d->device, d->pool, 1, &cmd);
    return ok;
}

// A device buffer filled with data (a staging copy, waited for).
static void gpu_release(HairDevice* d, HairGpu* g);

// A buffer a frame still in flight may read (its descriptor sets): destroyed two frames later, with the hairs given
// back. Destroying it at once made the GPU read freed memory (the driver reset it: a moving surface while playing).
static void hbuf_retire(HairDevice* d, HBuf* b) {
    if (!b->buf) return;
    HairGpu* old = calloc(1, sizeof *old);
    if (!old) {
        vkDeviceWaitIdle(d->device);
        buf_destroy(d, b);
        return;
    }
    old->rest = *b;
    memset(b, 0, sizeof *b);
    gpu_release(d, old);
}

static bool device_upload(HairDevice* d, HBuf* b, const void* data, VkDeviceSize size, VkBufferUsageFlags usage) {
    hbuf_retire(d, b);
    if (size > d->max_storage) return false;
    HBuf stage;
    if (!buf_create(d, &stage, size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true)) return false;
    if (size) memcpy(stage.map, data, (size_t)size);
    bool ok = buf_create(d, b, size, usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT, false);
    if (ok) {
        VkCommandBuffer cmd = once_begin(d);
        ok = cmd != VK_NULL_HANDLE;
        if (ok && size) {
            VkBufferCopy c = { 0, 0, size };
            vkCmdCopyBuffer(cmd, stage.buf, b->buf, 1, &c);
        }
        ok = ok && once_end(d, cmd);
    }
    buf_destroy(d, &stage);
    if (!ok) buf_destroy(d, b);
    return ok;
}

// ---------------------------------------------------------------------------
// Device
// ---------------------------------------------------------------------------

static bool fail(HairDevice* d, const char* what) {
    snprintf(d->error, sizeof d->error, "%s", what);
    d->ok = false;
    return false;
}

static VkShaderModule module(VkDevice device, const uint32_t* code, size_t size) {
    VkShaderModuleCreateInfo ci = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    ci.codeSize = size;
    ci.pCode = code;
    VkShaderModule m = VK_NULL_HANDLE;
    if (vkCreateShaderModule(device, &ci, NULL, &m) != VK_SUCCESS) return VK_NULL_HANDLE;
    return m;
}

static bool device_init(HairDevice* d, VkPhysicalDevice gpu, VkDevice device, VkQueue queue, uint32_t family, bool rt) {
    memset(d, 0, sizeof *d);
    d->gpu = gpu;
    d->device = device;
    d->queue = queue;
    d->family = family;
    d->next_uid = 1;
    vkGetPhysicalDeviceMemoryProperties(gpu, &d->mem);
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(gpu, &props);
    d->max_storage = props.limits.maxStorageBufferRange;
    d->rt = rt;
    if (!rt) hair_sim_gpu_attach(gpu, device, queue, family); // the hair dynamics run on the same device
    VkCommandPoolCreateInfo pi = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
    pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT | VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    pi.queueFamilyIndex = family;
    if (vkCreateCommandPool(device, &pi, NULL, &d->pool) != VK_SUCCESS) return fail(d, "command pool");
    VkFenceCreateInfo fi = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    if (vkCreateFence(device, &fi, NULL, &d->fence) != VK_SUCCESS) return fail(d, "fence");
    VkDescriptorSetLayoutBinding b[HG_BINDINGS];
    for (int i = 0; i < HG_BINDINGS; i++)
        b[i] = (VkDescriptorSetLayoutBinding){ (uint32_t)i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL };
    VkDescriptorSetLayoutCreateInfo li = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    li.bindingCount = HG_BINDINGS;
    li.pBindings = b;
    if (vkCreateDescriptorSetLayout(device, &li, NULL, &d->comp_dsl) != VK_SUCCESS) return fail(d, "descriptor set layout");
    VkPushConstantRange pr = { VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(HairPush) };
    VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    pli.setLayoutCount = 1;
    pli.pSetLayouts = &d->comp_dsl;
    pli.pushConstantRangeCount = 1;
    pli.pPushConstantRanges = &pr;
    if (vkCreatePipelineLayout(device, &pli, NULL, &d->comp_layout) != VK_SUCCESS) return fail(d, "pipeline layout");
    VkShaderModule m = module(device, hair_comp_spv, sizeof hair_comp_spv);
    if (!m) return fail(d, "shader module");
    VkComputePipelineCreateInfo ci = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
    ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    ci.stage.module = m;
    ci.stage.pName = "main";
    ci.layout = d->comp_layout;
    VkResult r = vkCreateComputePipelines(device, gpu_pipeline_cache(), 1, &ci, NULL, &d->comp);
    vkDestroyShaderModule(device, m, NULL);
    if (r != VK_SUCCESS) return fail(d, "compute pipeline");
    if (rt) { // the ribbons: the points in, the engine's corners out
        VkDescriptorSetLayoutBinding rb[2];
        for (int i = 0; i < 2; i++)
            rb[i] = (VkDescriptorSetLayoutBinding){ (uint32_t)i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL };
        li.bindingCount = 2;
        li.pBindings = rb;
        if (vkCreateDescriptorSetLayout(device, &li, NULL, &d->rib_dsl) != VK_SUCCESS) return fail(d, "descriptor set layout");
        VkPushConstantRange rpr = { VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(RibbonPush) };
        pli.pSetLayouts = &d->rib_dsl;
        pli.pPushConstantRanges = &rpr;
        if (vkCreatePipelineLayout(device, &pli, NULL, &d->rib_layout) != VK_SUCCESS) return fail(d, "pipeline layout");
        m = module(device, hair_ribbon_comp_spv, sizeof hair_ribbon_comp_spv);
        if (!m) return fail(d, "shader module");
        ci.stage.module = m;
        ci.layout = d->rib_layout;
        r = vkCreateComputePipelines(device, gpu_pipeline_cache(), 1, &ci, NULL, &d->rib);
        vkDestroyShaderModule(device, m, NULL);
        if (r != VK_SUCCESS) return fail(d, "compute pipeline");
    }
    d->ok = true;
    return true;
}

bool hair_device_init(HairDevice* d, VkPhysicalDevice gpu, VkDevice device, VkQueue queue, uint32_t family) {
    return device_init(d, gpu, device, queue, family, false);
}

bool hair_device_init_rt(HairDevice* d, VkPhysicalDevice gpu, VkDevice device, VkQueue queue, uint32_t family) {
    return device_init(d, gpu, device, queue, family, true);
}

static VkPipeline draw_pipeline(HairDevice* d, VkRenderPass rp, const uint32_t* vs, size_t vs_size, const uint32_t* fs,
                                size_t fs_size, bool lines) {
    VkShaderModule v = module(d->device, vs, vs_size), f = module(d->device, fs, fs_size);
    VkPipeline p = VK_NULL_HANDLE;
    if (v && f) {
        VkPipelineShaderStageCreateInfo st[2] = { { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO },
                                                  { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO } };
        st[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
        st[0].module = v;
        st[0].pName = "main";
        st[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        st[1].module = f;
        st[1].pName = "main";
        VkVertexInputBindingDescription bind = { 0, sizeof(float) * 6, VK_VERTEX_INPUT_RATE_VERTEX }; // MeshVertex
        VkVertexInputAttributeDescription attrs[2] = { { 0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0 },
                                                       { 1, 0, VK_FORMAT_R32G32B32_SFLOAT, sizeof(float) * 3 } };
        VkPipelineVertexInputStateCreateInfo vi = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
        if (!lines) { // the instanced mesh's vertices; strands read their points from the buffer
            vi.vertexBindingDescriptionCount = 1;
            vi.pVertexBindingDescriptions = &bind;
            vi.vertexAttributeDescriptionCount = 2;
            vi.pVertexAttributeDescriptions = attrs;
        }
        VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
        ia.topology = lines ? VK_PRIMITIVE_TOPOLOGY_LINE_LIST : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo vp = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
        vp.viewportCount = 1;
        vp.scissorCount = 1;
        VkPipelineRasterizationStateCreateInfo rs = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
        rs.polygonMode = VK_POLYGON_MODE_FILL;
        rs.cullMode = VK_CULL_MODE_NONE;
        rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        rs.lineWidth = 1.0f;
        VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
        ms.rasterizationSamples = vkctx_samples_for(rp); // the window's MSAA in its pass
        VkPipelineDepthStencilStateCreateInfo ds = { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
        ds.depthTestEnable = VK_TRUE;
        ds.depthWriteEnable = VK_TRUE;
        ds.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
        VkPipelineColorBlendAttachmentState blend = { 0 };
        blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT |
                               VK_COLOR_COMPONENT_A_BIT;
        VkPipelineColorBlendStateCreateInfo cb = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
        cb.attachmentCount = 1;
        cb.pAttachments = &blend;
        VkDynamicState dyn[3] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_LINE_WIDTH };
        VkPipelineDynamicStateCreateInfo dy = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
        dy.dynamicStateCount = lines ? 3 : 2;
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
        ci.layout = d->draw_layout;
        ci.renderPass = rp;
        if (vkCreateGraphicsPipelines(d->device, gpu_pipeline_cache(), 1, &ci, NULL, &p) != VK_SUCCESS) p = VK_NULL_HANDLE;
    }
    if (v) vkDestroyShaderModule(d->device, v, NULL);
    if (f) vkDestroyShaderModule(d->device, f, NULL);
    return p;
}

bool hair_device_init_draw(HairDevice* d, VkRenderPass rp) {
    if (!d->ok) return false;
    // 0: the points (or instance matrices), 1: the per-strand colors of the material modes
    VkDescriptorSetLayoutBinding b[2] = { { 0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, NULL },
                                          { 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, NULL } };
    VkDescriptorSetLayoutCreateInfo li = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    li.bindingCount = 2;
    li.pBindings = b;
    if (vkCreateDescriptorSetLayout(d->device, &li, NULL, &d->draw_dsl) != VK_SUCCESS) return false;
    VkPushConstantRange pr = { VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(DrawPush) };
    VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    pli.setLayoutCount = 1;
    pli.pSetLayouts = &d->draw_dsl;
    pli.pushConstantRangeCount = 1;
    pli.pPushConstantRanges = &pr;
    if (vkCreatePipelineLayout(d->device, &pli, NULL, &d->draw_layout) != VK_SUCCESS) return false;
    d->strands = draw_pipeline(d, rp, hair_vert_spv, sizeof hair_vert_spv, hair_frag_spv, sizeof hair_frag_spv, true);
    d->inst = draw_pipeline(d, rp, hair_inst_vert_spv, sizeof hair_inst_vert_spv, mesh_frag_spv, sizeof mesh_frag_spv, false);
    d->draw_ok = d->strands && d->inst;
    return d->draw_ok;
}

static void gpu_destroy_now(HairDevice* d, HairGpu* g) {
    if (!g) return;
    buf_destroy(d, &g->rec);
    buf_destroy(d, &g->rest);
    buf_destroy(d, &g->out);
    buf_destroy(d, &g->colors);
    for (int s = 0; s < HG_SLOTS; s++) {
        buf_destroy(d, &g->guides[s]);
        buf_destroy(d, &g->params[s]);
        buf_destroy(d, &g->def[s]);
        buf_destroy(d, &g->cpu_out[s]);
    }
    if (g->pool) vkDestroyDescriptorPool(d->device, g->pool, NULL);
    free(g);
}

static void gpu_release(HairDevice* d, HairGpu* g) {
    if (d->dead_count == d->dead_cap) {
        int cap = d->dead_cap ? d->dead_cap * 2 : 8;
        HairGpu** nd = realloc(d->dead, sizeof *nd * (size_t)cap);
        uint64_t* nf = nd ? realloc(d->dead_frame, sizeof *nf * (size_t)cap) : NULL;
        if (nd) d->dead = nd;
        if (nf) d->dead_frame = nf;
        if (!nd || !nf) {
            vkDeviceWaitIdle(d->device);
            gpu_destroy_now(d, g);
            return;
        }
        d->dead_cap = cap;
    }
    d->dead[d->dead_count] = g;
    d->dead_frame[d->dead_count++] = d->frame;
}

void hair_device_collect(HairDevice* d, uint32_t frames) {
    d->frame++;
    int w = 0;
    for (int i = 0; i < d->item_count; i++) { // hairs not drawn for 10 seconds or so give their memory back
        HairGpu* g = d->items[i];
        if (d->frame - g->last_frame > 600) gpu_release(d, g);
        else d->items[w++] = g;
    }
    d->item_count = w;
    w = 0;
    for (int i = 0; i < d->dead_count; i++) {
        if (d->frame - d->dead_frame[i] > frames) {
            gpu_destroy_now(d, d->dead[i]);
        } else {
            d->dead[w] = d->dead[i];
            d->dead_frame[w++] = d->dead_frame[i];
        }
    }
    d->dead_count = w;
}

void hair_device_destroy(HairDevice* d) {
    if (d->device && hair_sim_gpu_device() == d->device) hair_sim_gpu_detach();
    for (int i = 0; i < d->item_count; i++) gpu_destroy_now(d, d->items[i]);
    for (int i = 0; i < d->dead_count; i++) gpu_destroy_now(d, d->dead[i]);
    free(d->items);
    free(d->dead);
    free(d->dead_frame);
    if (d->strands) vkDestroyPipeline(d->device, d->strands, NULL);
    if (d->inst) vkDestroyPipeline(d->device, d->inst, NULL);
    if (d->draw_layout) vkDestroyPipelineLayout(d->device, d->draw_layout, NULL);
    if (d->draw_dsl) vkDestroyDescriptorSetLayout(d->device, d->draw_dsl, NULL);
    for (int s = 0; s < 2; s++) {
        HBuf b = { d->lines[s], d->lines_mem[s], d->lines_cap[s], d->lines_map[s] };
        buf_destroy(d, &b);
    }
    if (d->rib) vkDestroyPipeline(d->device, d->rib, NULL);
    if (d->rib_layout) vkDestroyPipelineLayout(d->device, d->rib_layout, NULL);
    if (d->rib_dsl) vkDestroyDescriptorSetLayout(d->device, d->rib_dsl, NULL);
    if (d->comp) vkDestroyPipeline(d->device, d->comp, NULL);
    if (d->comp_layout) vkDestroyPipelineLayout(d->device, d->comp_layout, NULL);
    if (d->comp_dsl) vkDestroyDescriptorSetLayout(d->device, d->comp_dsl, NULL);
    if (d->fence) vkDestroyFence(d->device, d->fence, NULL);
    if (d->pool) vkDestroyCommandPool(d->device, d->pool, NULL);
    memset(d, 0, sizeof *d);
}

// ---------------------------------------------------------------------------
// A hair's state
// ---------------------------------------------------------------------------

HairGpu* hg_gpu_get(HairDevice* d, Hair* h) {
    uint32_t uid = d->rt ? h->gpu_uid_rt : h->gpu_uid;
    if (uid)
        for (int i = 0; i < d->item_count; i++)
            if (d->items[i]->uid == uid) return d->items[i];
    if (d->item_count == d->item_cap) {
        int cap = d->item_cap ? d->item_cap * 2 : 8;
        HairGpu** n = realloc(d->items, sizeof *n * (size_t)cap);
        if (!n) return NULL;
        d->items = n;
        d->item_cap = cap;
    }
    HairGpu* g = calloc(1, sizeof *g);
    if (!g) return NULL;
    VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, (HG_BINDINGS + 2) * HG_SLOTS };
    VkDescriptorPoolCreateInfo dpi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    dpi.maxSets = 2 * HG_SLOTS;
    dpi.poolSizeCount = 1;
    dpi.pPoolSizes = &ps;
    bool ok = vkCreateDescriptorPool(d->device, &dpi, NULL, &g->pool) == VK_SUCCESS;
    VkDescriptorSetLayout l[2 * HG_SLOTS];
    VkDescriptorSetLayout second = d->rib_dsl ? d->rib_dsl : d->draw_dsl; // the draw sets, or the RT's ribbon sets
    for (int s = 0; s < HG_SLOTS; s++) l[s] = d->comp_dsl, l[HG_SLOTS + s] = second;
    VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
    ai.descriptorPool = g->pool;
    ai.descriptorSetCount = second ? 2 * HG_SLOTS : HG_SLOTS;
    ai.pSetLayouts = l;
    VkDescriptorSet sets[2 * HG_SLOTS];
    ok = ok && vkAllocateDescriptorSets(d->device, &ai, sets) == VK_SUCCESS;
    if (!ok) {
        gpu_destroy_now(d, g);
        return NULL;
    }
    for (int s = 0; s < HG_SLOTS; s++) {
        g->cset[s] = sets[s];
        g->dset[s] = second ? sets[HG_SLOTS + s] : VK_NULL_HANDLE;
    }
    g->uid = g_next_uid++; // unique across devices: a scene the Real-Time engine lends to another view finds none of the other's
    if (d->rt) h->gpu_uid_rt = g->uid;
    else h->gpu_uid = g->uid;
    d->items[d->item_count++] = g;
    return g;
}

uint64_t hg_fnv(uint64_t h, const void* p, size_t n) {
    const unsigned char* c = p;
    for (size_t i = 0; i < n; i++) h = (h ^ c[i]) * 1099511628211ull;
    return h;
}

static uint64_t rest_key(const Mesh* m) {
    uint64_t k = hg_fnv(1469598103934665603ull, &m->topo_stamp, sizeof m->topo_stamp);
    k = hg_fnv(k, &m->revision, sizeof m->revision);
    k = hg_fnv(k, &m->vert_count, sizeof m->vert_count);
    uint32_t step = m->vert_count > 4096 ? m->vert_count / 4096 : 1;
    for (uint32_t v = 0; v < m->vert_count; v += step) k = hg_fnv(k, &m->co[v], sizeof m->co[v]);
    return k;
}

void hg_colors_sync(HairDevice* d, HairGpu* g, const float* rgb, uint32_t n, uint64_t key) {
    if (!rgb || !n) { // a dummy for the binding
        if (!g->colors.buf) buf_create(d, &g->colors, 16, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false);
        g->colors_count = 0;
        g->colors_key = 0;
        return;
    }
    if (g->colors.buf && g->colors_key == key && g->colors_count == n) return;
    vkQueueWaitIdle(d->queue); // a frame in flight may still read the old buffer
    if (device_upload(d, &g->colors, rgb, sizeof(float) * 3 * (VkDeviceSize)n, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT)) {
        g->colors_key = key;
        g->colors_count = n;
    } else {
        buf_create(d, &g->colors, 16, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false);
        g->colors_count = 0;
        g->colors_key = 0;
    }
    for (int s = 0; s < HG_SLOTS; s++) g->dset_colors[s] = VK_NULL_HANDLE;
}

void hg_write_set(HairDevice* d, VkDescriptorSet set, uint32_t binding, VkBuffer buf) {
    VkDescriptorBufferInfo info = { buf, 0, VK_WHOLE_SIZE };
    VkWriteDescriptorSet w = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
    w.dstSet = set;
    w.dstBinding = binding;
    w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    w.pBufferInfo = &info;
    vkUpdateDescriptorSets(d->device, 1, &w, 0, NULL);
}

#define PARAMS_CAP (4 + HAIR_MAX_MODS * 8)

// Brings g up to date and records its compute when an input changed. False when the hair can't be shown.
bool hg_gpu_update(HairDevice* d, HairGpu* g, VkCommandBuffer cmd, uint32_t slot, const HairIn* in) {
    Hair* h = in->h;
    struct HairRuntime* rt = h->rt;
    const HairChildren* ch = hair_runtime_children(rt);
    const HairGuideTable* gt = hair_runtime_guides(rt);
    if (!ch || !gt) return false;
    VkBufferUsageFlags sto = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    g->instances = h->kind == HAIR_INSTANCES;
    // Guides only (no children): the CPU makes the few strands, uploaded as they are
    if (!g->instances && hair_cpu_strands(h)) {
        int segs = h->segments_view;
        uint64_t key = hg_fnv(hg_fnv(hg_fnv(2, &gt->serial, sizeof gt->serial), &in->def_key, sizeof in->def_key), &segs, sizeof segs);
        key = hg_fnv(key, &h->revision, sizeof h->revision);
        if (g->out_cpu && g->out_key == key) return g->drawn > 0;
        vec3* pts = NULL;
        uint32_t n = hair_eval_strands(h, in->rest, in->def, segs, true, false, &pts, NULL);
        g->out_cpu = true;
        g->out_key = key;
        g->drawn = 0;
        g->segs = (uint32_t)segs;
        if (!n) {
            free(pts);
            return false;
        }
        uint32_t s2 = slot % HG_SLOTS;
        VkDeviceSize size = sizeof(float) * 3 * (VkDeviceSize)n * (segs + 1);
        if (!host_fit(d, &g->cpu_out[s2], size, sto)) {
            free(pts);
            return false;
        }
        memcpy(g->cpu_out[s2].map, pts, (size_t)size);
        free(pts);
        g->out_slot = s2;
        g->drawn = n;
        return true;
    }
    g->out_cpu = false;
    if (ch->count == 0) {
        g->drawn = 0;
        return false;
    }
    // Static: the records and the surface at rest
    if (!g->rec.buf || g->rec_key != ch->key || g->rec_count != ch->count) {
        if (!device_upload(d, &g->rec, ch->c, sizeof(HairChild) * (VkDeviceSize)ch->count, sto)) return false;
        g->rec_key = ch->key;
        g->rec_count = ch->count;
        g->out_key = 0;
    }
    uint64_t rk = rest_key(in->rest);
    if (!g->rest.buf || g->rest_key != rk || g->rest_verts != in->rest->vert_count) {
        if (!device_upload(d, &g->rest, in->rest->co, sizeof(float) * 3 * (VkDeviceSize)in->rest->vert_count, sto)) return false;
        g->rest_key = rk;
        g->rest_verts = in->rest->vert_count;
        g->out_key = 0;
    }
    // Per slot: guides, parameters, the CPU's deformed vertices
    uint32_t s2 = slot % HG_SLOTS;
    VkDeviceSize gsize = sizeof(float) * HAIR_GUIDE_STRIDE * (VkDeviceSize)(gt->count ? gt->count : 1);
    if (!host_fit(d, &g->guides[s2], gsize, sto)) return false;
    if (g->guide_serial[s2] != gt->serial || !g->guide_serial[s2]) {
        if (gt->count) memcpy(g->guides[s2].map, gt->f, sizeof(float) * HAIR_GUIDE_STRIDE * gt->count);
        g->guide_serial[s2] = gt->serial;
    }
    float params[PARAMS_CAP];
    int np = hair_gen_params(h, false, params, PARAMS_CAP);
    if (!host_fit(d, &g->params[s2], sizeof params, sto)) return false;
    memcpy(g->params[s2].map, params, sizeof(float) * (size_t)np);
    VkBuffer def = in->def_buf;
    if (!def && in->def) {
        VkDeviceSize ds = sizeof(float) * 3 * (VkDeviceSize)in->rest->vert_count;
        if (!host_fit(d, &g->def[s2], ds, sto)) return false;
        if (g->def_key[s2] != in->def_key) {
            memcpy(g->def[s2].map, in->def, (size_t)ds);
            g->def_key[s2] = in->def_key;
        }
        def = g->def[s2].buf;
    }
    // What to make: strands (the display fraction's prefix) or every instance
    uint32_t segs = (uint32_t)(h->segments_view < 1 ? 1 : (h->segments_view > HAIR_MAX_SEGMENTS ? HAIR_MAX_SEGMENTS : h->segments_view));
    uint32_t count = ch->count;
    if (!g->instances && !in->full && h->display_fraction < 1.0f)
        count = (uint32_t)((double)ch->count * (h->display_fraction > 0.0f ? h->display_fraction : 0.0f));
    if (!g->instances && in->limit && count > in->limit) count = in->limit;
    if (count == 0) {
        g->drawn = 0;
        return false;
    }
    HairPush pc;
    memset(&pc, 0, sizeof pc);
    pc.mode = g->instances ? 1u : (hair_gpu_layout == 2 ? 2u : 0u);
    pc.segs = segs;
    pc.flags = (def ? 1u : 0u) | (h->inst_align ? 2u : 0u) | (h->inst_spin ? 4u : 0u) | (hair_gpu_layout == 3 ? 8u : 0u);
    double sl = 0.0;
    for (uint32_t c = 0; c < gt->count; c++) sl += gt->f[(size_t)c * HAIR_GUIDE_STRIDE + 3];
    pc.straight = gt->count ? (float)(sl / gt->count) : 0.05f;
    pc.inst_scale = h->inst_scale;
    pc.inst_random = h->inst_scale_random;
    pc.inst_tilt = h->inst_rot_random;
    pc.count = pc.mode == 2u ? count * (segs + 1) : count; // a thread per child (or per point)
    uint64_t key = hg_fnv(1469598103934665603ull, &g->rec_key, sizeof g->rec_key);
    key = hg_fnv(key, &g->rest_key, sizeof g->rest_key);
    key = hg_fnv(key, &gt->serial, sizeof gt->serial);
    key = hg_fnv(key, params, sizeof(float) * (size_t)np);
    key = hg_fnv(key, &in->def_key, sizeof in->def_key);
    key = hg_fnv(key, &pc, sizeof pc);
    if (g->out_key == key && g->out.buf) return true;
    VkDeviceSize osize = g->instances ? sizeof(float) * 12 * (VkDeviceSize)count : sizeof(float) * 3 * (VkDeviceSize)count * (segs + 1);
    if (osize > d->max_storage) return false;
    if (!g->out.buf || g->out.size < osize) {
        if (g->out.buf) { // the previous frame may still draw it
            HairGpu* old = calloc(1, sizeof *old);
            if (old) {
                old->out = g->out;
                memset(&g->out, 0, sizeof g->out);
                gpu_release(d, old);
            } else {
                vkDeviceWaitIdle(d->device);
                buf_destroy(d, &g->out);
            }
        }
        // read back by the tests and the bakes (vkCmdCopyBuffer from it): a transfer source too
        if (!buf_create(d, &g->out, osize + osize / 4, sto | VK_BUFFER_USAGE_TRANSFER_SRC_BIT, false)) return false;
    }
    VkBuffer binds[HG_BINDINGS] = { g->rec.buf, g->guides[s2].buf, g->rest.buf, def ? def : g->rest.buf, g->out.buf,
                                    g->params[s2].buf };
    for (int b = 0; b < HG_BINDINGS; b++) hg_write_set(d, g->cset[s2], (uint32_t)b, binds[b]);
    // The previous frame's draw reads `out` (write after read); a skinning before writes `def` (read after write)
    VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
    mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, d->comp);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, d->comp_layout, 0, 1, &g->cset[s2], 0, NULL);
    vkCmdPushConstants(cmd, d->comp_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
    uint32_t groups = (pc.count + 31) / 32, gx = groups < 65535 ? groups : 65535; // hair.comp: 32 per group
    vkCmdDispatch(cmd, gx, (groups + gx - 1) / gx, 1);
    mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    g->out_key = key;
    g->drawn = count;
    g->segs = segs;
    memcpy(g->obj_start, ch->obj_start, sizeof g->obj_start);
    d->made += pc.count;
    return true;
}

// ---------------------------------------------------------------------------
// Tests
// ---------------------------------------------------------------------------

int64_t hair_gpu_run(HairDevice* d, const Hair* hc, const Mesh* rest, const vec3* def, float** out, double* gpu_ms) {
    if (out) *out = NULL;
    Hair* h = (Hair*)hc;
    if (!d->ok || !h->rt) return -1;
    HairGpu* g = hg_gpu_get(d, h);
    if (!g) return -1;
    HairIn in;
    memset(&in, 0, sizeof in);
    in.h = h;
    in.rest = rest;
    in.def = def;
    static uint64_t serial;
    in.def_key = def ? 12345 + ++serial : 0; // a new deformation every call
    in.full = true;
    VkQueryPool qp = VK_NULL_HANDLE;
    VkQueryPoolCreateInfo qi = { VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO };
    qi.queryType = VK_QUERY_TYPE_TIMESTAMP;
    qi.queryCount = 2;
    if (gpu_ms) vkCreateQueryPool(d->device, &qi, NULL, &qp);
    g->out_key = 0; // made again
    VkCommandBuffer cmd = once_begin(d);
    if (!cmd) return -1;
    if (qp) {
        vkCmdResetQueryPool(cmd, qp, 0, 2);
        vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, qp, 0);
    }
    bool ok = hg_gpu_update(d, g, cmd, 0, &in) && !g->out_cpu;
    if (qp) vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, qp, 1);
    HBuf rb = { 0 };
    VkDeviceSize size = 0;
    if (ok && out) {
        size = g->instances ? sizeof(float) * 12 * (VkDeviceSize)g->drawn : sizeof(float) * 3 * (VkDeviceSize)g->drawn * (g->segs + 1);
        ok = buf_create(d, &rb, size, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true);
        if (ok) {
            VkBufferCopy c = { 0, 0, size };
            vkCmdCopyBuffer(cmd, g->out.buf, rb.buf, 1, &c);
        }
    }
    ok = once_end(d, cmd) && ok;
    int64_t n = -1;
    if (ok && out) {
        *out = malloc((size_t)size);
        if (*out) {
            memcpy(*out, rb.map, (size_t)size);
            n = g->drawn;
        }
    }
    if (ok && !out) n = g->drawn;
    buf_destroy(d, &rb);
    if (qp) {
        uint64_t ts[2] = { 0, 0 };
        VkPhysicalDeviceProperties props;
        vkGetPhysicalDeviceProperties(d->gpu, &props);
        if (vkGetQueryPoolResults(d->device, qp, 0, 2, sizeof ts, ts, sizeof ts[0], VK_QUERY_RESULT_64_BIT) == VK_SUCCESS)
            *gpu_ms = (double)(ts[1] - ts[0]) * props.limits.timestampPeriod * 1e-6;
        vkDestroyQueryPool(d->device, qp, NULL);
    }
    return n;
}

HairGpu* hg_gpu_find(HairDevice* d, const Hair* h) {
    uint32_t uid = d->rt ? h->gpu_uid_rt : h->gpu_uid;
    if (!uid) return NULL;
    for (int i = 0; i < d->item_count; i++)
        if (d->items[i]->uid == uid) return d->items[i];
    return NULL;
}

void* hg_lines_alloc(HairDevice* d, uint32_t slot, VkDeviceSize bytes, VkBuffer* buf, VkDeviceSize* offset) {
    uint32_t s2 = slot % 2;
    VkDeviceSize need = d->lines_used + bytes;
    if (!d->lines[s2] || need > d->lines_cap[s2]) {
        // a larger buffer; the old one may be read by this frame's earlier draws and the frame before: released later
        if (d->lines[s2]) {
            HairGpu* old = calloc(1, sizeof *old);
            if (!old) return NULL;
            old->out = (HBuf){ d->lines[s2], d->lines_mem[s2], d->lines_cap[s2], d->lines_map[s2] };
            gpu_release(d, old);
        }
        HBuf b;
        VkDeviceSize cap = need * 2 > 65536 ? need * 2 : 65536;
        if (!buf_create(d, &b, cap, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, true)) {
            d->lines[s2] = VK_NULL_HANDLE, d->lines_mem[s2] = VK_NULL_HANDLE, d->lines_map[s2] = NULL, d->lines_cap[s2] = 0;
            return NULL;
        }
        d->lines[s2] = b.buf, d->lines_mem[s2] = b.mem, d->lines_map[s2] = b.map, d->lines_cap[s2] = b.size;
        d->lines_used = 0;
    }
    *buf = d->lines[s2];
    *offset = d->lines_used;
    void* p = (char*)d->lines_map[s2] + d->lines_used;
    d->lines_used += (bytes + 15) & ~(VkDeviceSize)15;
    return p;
}

// ---------------------------------------------------------------------------
// The Real-Time engine's ribbons
// ---------------------------------------------------------------------------

bool hair_rt_record(HairDevice* d, VkCommandBuffer cmd, uint32_t slot, const HairRibbonJob* j) {
    if (!d->ok || !d->rib || !j->h || !j->rest || !j->strands) return false;
    Hair* h = j->h;
    if (h->kind != HAIR_STRANDS || !hair_runtime(h, j->rest)) return false;
    HairGpu* g = hg_gpu_get(d, h);
    if (!g) return false;
    g->last_frame = d->frame;
    HairIn in;
    memset(&in, 0, sizeof in);
    in.h = h;
    in.rest = j->rest;
    in.def = j->def;
    in.def_buf = j->def_buf;
    in.def_key = j->def_key;
    in.limit = j->strands;
    if (!hg_gpu_update(d, g, cmd, slot, &in) || g->drawn != j->strands) return false;
    VkBuffer pts = g->out_cpu ? g->cpu_out[g->out_slot].buf : g->out.buf;
    uint32_t s2 = slot % HG_SLOTS;
    hg_write_set(d, g->dset[s2], 0, pts);
    hg_write_set(d, g->dset[s2], 1, j->dst);
    RibbonPush pc;
    memset(&pc, 0, sizeof pc);
    pc.cam[0] = j->cam.x, pc.cam[1] = j->cam.y, pc.cam[2] = j->cam.z, pc.cam[3] = j->ortho ? 1.0f : 0.0f;
    pc.count = j->strands;
    pc.segs = g->segs;
    pc.out_base = j->dst_corner * 6u;
    pc.r_root = h->radius_root;
    pc.r_tip = h->radius_tip;
    pc.widen = j->widen > 0.0f ? j->widen : 1.0f;
    pc.lod_dist = h->lod ? j->lod_dist : 0.0f;
    // hair.comp wrote the points (or the CPU's upload); the engine's frame may still read the corners it writes
    VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
    mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_HOST_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, d->rib);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, d->rib_layout, 0, 1, &g->dset[s2], 0, NULL);
    vkCmdPushConstants(cmd, d->rib_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
    uint32_t groups = (pc.count + 63) / 64, gx = groups < 65535 ? groups : 65535;
    vkCmdDispatch(cmd, gx, (groups + gx - 1) / gx, 1);
    mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0, NULL, 0,
                         NULL);
    d->made += pc.count;
    return true;
}

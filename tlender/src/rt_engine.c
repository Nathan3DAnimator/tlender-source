// Real-time engine (rt_engine.h): Vulkan side. One descriptor set layout for every pass (shaders/rt_common.glsl), two
// sets that swap the history images each frame, a ring of two command buffers per view. The shading modules (the
// kernel with or without node programs, with or without hair) compile on a thread of their own; everything else is
// small and compiles in milliseconds when the first view is made.
#include "rt_gpu.h"
#include "rt_vol.h"
#include "render_fog.h"
#include "kernel/kernel_fog.h"
#include "render_motion.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "platform.h"
#include "rain.h"
#include "pipeline_store.h"
#include "spirv_spec.h"

#include "kernel/kernel_types.h"
#include "kernel/kernel_svm_types.h"

static const uint32_t rt_vis_vert_spv[] =
#include "rt_vis.vert.inc"
    ;
static const uint32_t rt_vis_frag_spv[] =
#include "rt_vis.frag.inc"
    ;
static const uint32_t rt_cull_spv[] =
#include "rt_cull.comp.inc"
    ;
static const uint32_t rt_hiz_spv[] =
#include "rt_hiz.comp.inc"
    ;
static const uint32_t rt_cache_spv[] =
#include "rt_cache.comp.inc"
    ;
static const uint32_t rt_filter_spv[] =
#include "rt_filter.comp.inc"
    ;
static const uint32_t rt_tsr_spv[] =
#include "rt_tsr.comp.inc"
    ;
static const uint32_t rt_post_spv[] =
#include "rt_post.comp.inc"
    ;
static const uint32_t rt_debug_spv[] =
#include "rt_debug.comp.inc"
    ;
static const uint32_t rt_dyn_spv[] =
#include "rt_dyn.comp.inc"
    ;
// The shading modules: [node programs][hair], and the same with MegaLights (m)
static const uint32_t rt_shade_00_spv[] =
#include "rt_shade_00.comp.inc"
    ;
static const uint32_t rt_shade_10_spv[] =
#include "rt_shade_10.comp.inc"
    ;
static const uint32_t rt_shade_01_spv[] =
#include "rt_shade_01.comp.inc"
    ;
static const uint32_t rt_shade_11_spv[] =
#include "rt_shade_11.comp.inc"
    ;
static const uint32_t rt_shade_00m_spv[] =
#include "rt_shade_00m.comp.inc"
    ;
static const uint32_t rt_shade_10m_spv[] =
#include "rt_shade_10m.comp.inc"
    ;
static const uint32_t rt_shade_01m_spv[] =
#include "rt_shade_01m.comp.inc"
    ;
static const uint32_t rt_shade_11m_spv[] =
#include "rt_shade_11m.comp.inc"
    ;

#define RT_MAX_DEVICES 4
static RtDev g_devs[RT_MAX_DEVICES];

// ---------------------------------------------------------------------------
// Vulkan helpers
// ---------------------------------------------------------------------------

static int find_memory(GpuDevice* d, uint32_t bits, VkMemoryPropertyFlags want) {
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(d->gpu, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) return (int)i;
    return -1;
}

bool rt_buf_create(GpuDevice* d, RtBuf* b, VkDeviceSize size, VkBufferUsageFlags usage, VkMemoryPropertyFlags props) {
    memset(b, 0, sizeof *b);
    if (size < 16) size = 16;
    VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    bi.size = size;
    bi.usage = usage;
    if (vkCreateBuffer(d->device, &bi, NULL, &b->buf) != VK_SUCCESS) return false;
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(d->device, b->buf, &req);
    int type = find_memory(d, req.memoryTypeBits, props);
    if (type < 0) return false;
    VkMemoryAllocateFlagsInfo flags = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO };
    flags.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = (uint32_t)type;
    if (usage & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT) ai.pNext = &flags;
    if (vkAllocateMemory(d->device, &ai, NULL, &b->mem) != VK_SUCCESS) return false;
    vkBindBufferMemory(d->device, b->buf, b->mem, 0);
    b->size = size;
    if (usage & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT) {
        VkBufferDeviceAddressInfo info = { VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO };
        info.buffer = b->buf;
        b->addr = vkGetBufferDeviceAddress(d->device, &info);
    }
    return true;
}

void rt_buf_destroy(GpuDevice* d, RtBuf* b) {
    if (b->buf) vkDestroyBuffer(d->device, b->buf, NULL);
    if (b->mem) vkFreeMemory(d->device, b->mem, NULL);
    memset(b, 0, sizeof *b);
}

VkCommandBuffer rt_begin_once(GpuDevice* d) {
    VkCommandBufferAllocateInfo ai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
    ai.commandPool = d->pool;
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount = 1;
    VkCommandBuffer cmd;
    vkAllocateCommandBuffers(d->device, &ai, &cmd);
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &bi);
    return cmd;
}

bool rt_end_once(GpuDevice* d, VkCommandBuffer cmd) {
    vkEndCommandBuffer(cmd);
    VkFenceCreateInfo fi = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    VkFence fence;
    vkCreateFence(d->device, &fi, NULL, &fence);
    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    bool ok = vkQueueSubmit(d->queue, 1, &si, fence) == VK_SUCCESS &&
              vkWaitForFences(d->device, 1, &fence, VK_TRUE, UINT64_MAX) == VK_SUCCESS;
    vkDestroyFence(d->device, fence, NULL);
    vkFreeCommandBuffers(d->device, d->pool, 1, &cmd);
    return ok;
}

// Device-local buffer filled through a staging buffer.
bool rt_buf_upload(GpuDevice* d, RtBuf* dst, const void* data, size_t size, VkBufferUsageFlags usage) {
    if (!rt_buf_create(d, dst, size, usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
        return false;
    if (!data || !size) return true;
    RtBuf st;
    if (!rt_buf_create(d, &st, size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))
        return false;
    void* p = NULL;
    vkMapMemory(d->device, st.mem, 0, VK_WHOLE_SIZE, 0, &p);
    memcpy(p, data, size);
    vkUnmapMemory(d->device, st.mem);
    VkCommandBuffer cmd = rt_begin_once(d);
    VkBufferCopy region = { 0, 0, size };
    vkCmdCopyBuffer(cmd, st.buf, dst->buf, 1, &region);
    bool ok = rt_end_once(d, cmd);
    rt_buf_destroy(d, &st);
    return ok;
}

static void image_destroy(GpuDevice* d, RtImage* im) {
    for (int i = 0; i < RT_HIZ_MIPS; i++)
        if (im->mips[i]) vkDestroyImageView(d->device, im->mips[i], NULL);
    if (im->view) vkDestroyImageView(d->device, im->view, NULL);
    if (im->img) vkDestroyImage(d->device, im->img, NULL);
    if (im->mem) vkFreeMemory(d->device, im->mem, NULL);
    memset(im, 0, sizeof *im);
}

// A 2D (or 3D, depth > 1) image with `levels` mips, a view of all of them and one per mip (mips <= RT_HIZ_MIPS).
static bool image_create(GpuDevice* d, RtImage* im, int w, int h, int depth, int levels, VkFormat fmt, VkImageUsageFlags usage) {
    memset(im, 0, sizeof *im);
    bool is_depth = fmt == VK_FORMAT_D32_SFLOAT;
    VkImageCreateInfo ii = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    ii.imageType = depth > 1 ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
    ii.format = fmt;
    ii.extent = (VkExtent3D){ (uint32_t)w, (uint32_t)h, (uint32_t)depth };
    ii.mipLevels = (uint32_t)levels;
    ii.arrayLayers = 1;
    ii.samples = VK_SAMPLE_COUNT_1_BIT;
    ii.tiling = VK_IMAGE_TILING_OPTIMAL;
    ii.usage = usage;
    ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(d->device, &ii, NULL, &im->img) != VK_SUCCESS) return false;
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(d->device, im->img, &req);
    int type = find_memory(d, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = (uint32_t)(type < 0 ? 0 : type);
    if (type < 0 || vkAllocateMemory(d->device, &ai, NULL, &im->mem) != VK_SUCCESS) return false;
    vkBindImageMemory(d->device, im->img, im->mem, 0);
    VkImageViewCreateInfo vi = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    vi.image = im->img;
    vi.viewType = depth > 1 ? VK_IMAGE_VIEW_TYPE_3D : VK_IMAGE_VIEW_TYPE_2D;
    vi.format = fmt;
    vi.subresourceRange.aspectMask = is_depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
    vi.subresourceRange.levelCount = (uint32_t)levels;
    vi.subresourceRange.layerCount = 1;
    if (vkCreateImageView(d->device, &vi, NULL, &im->view) != VK_SUCCESS) return false;
    for (int i = 0; i < levels && levels > 1; i++) {
        vi.subresourceRange.baseMipLevel = (uint32_t)i;
        vi.subresourceRange.levelCount = 1;
        if (vkCreateImageView(d->device, &vi, NULL, &im->mips[i]) != VK_SUCCESS) return false;
    }
    im->fmt = fmt;
    im->w = w;
    im->h = h;
    im->d = depth;
    im->levels = levels;
    return true;
}

void rt_barrier_all(VkCommandBuffer cmd) {
    VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
    mb.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mb, 0, NULL,
                         0, NULL);
}

static void image_layout(VkCommandBuffer cmd, VkImage img, VkImageAspectFlags aspect, uint32_t levels, VkImageLayout from,
                         VkImageLayout to) {
    VkImageMemoryBarrier b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
    b.oldLayout = from;
    b.newLayout = to;
    b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = img;
    b.subresourceRange.aspectMask = aspect;
    b.subresourceRange.levelCount = levels;
    b.subresourceRange.layerCount = 1;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL,
                         1, &b);
}

// ---------------------------------------------------------------------------
// Devices and pipelines
// ---------------------------------------------------------------------------

static RtDev* dev_of(GpuDevice* d, bool create) {
    for (int i = 0; i < RT_MAX_DEVICES; i++)
        if (g_devs[i].d == d) return &g_devs[i];
    if (!create) return NULL;
    for (int i = 0; i < RT_MAX_DEVICES; i++)
        if (!g_devs[i].d) {
            memset(&g_devs[i], 0, sizeof g_devs[i]);
            g_devs[i].d = d;
            return &g_devs[i];
        }
    return NULL;
}

static VkShaderModule module_of(GpuDevice* d, const uint32_t* code, size_t size) {
    VkShaderModuleCreateInfo smi = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    smi.codeSize = size;
    smi.pCode = code;
    // cold measurements (TLENDER_COLD_PIPES=1): a module the driver's own cache never saw
    uint32_t* nonce = spirv_cold_pipes() ? spirv_with_nonce(code, size, &smi.codeSize) : NULL;
    if (nonce) smi.pCode = nonce;
    VkShaderModule sm = VK_NULL_HANDLE;
    vkCreateShaderModule(d->device, &smi, NULL, &sm);
    free(nonce);
    return sm;
}

static bool compute_pipeline_spec(RtDev* r, const uint32_t* code, size_t size, const VkSpecializationInfo* spec,
                                  VkPipeline* out) {
    // the pipeline's own driver cache (pipeline_store.h), keyed by its module and specialization data
    uint32_t sdata[8] = { 0 };
    if (spec && spec->dataSize <= sizeof sdata) memcpy(sdata, spec->pData, spec->dataSize);
    PipeStore ps;
    pipe_store_open(&ps, r->d->device, r->d->gpu, spirv_cold_pipes() ? NULL : r->d->spv_dir,
                    pipe_store_key(r->d->gpu, code, size, sdata, sizeof sdata));
    VkShaderModule sm = module_of(r->d, code, size);
    if (!sm) {
        pipe_store_close(&ps, r->d->device, false, 0.0);
        return false;
    }
    VkComputePipelineCreateInfo cpi = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
    cpi.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    cpi.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    cpi.stage.module = sm;
    cpi.stage.pName = "main";
    cpi.stage.pSpecializationInfo = spec;
    cpi.layout = r->layout;
    double tc = tl_time_seconds();
    VkResult res = vkCreateComputePipelines(r->d->device, ps.cache ? ps.cache : r->pcache, 1, &cpi, NULL, out);
    pipe_store_close(&ps, r->d->device, res == VK_SUCCESS, tl_time_seconds() - tc);
    vkDestroyShaderModule(r->d->device, sm, NULL);
    return res == VK_SUCCESS;
}
static bool compute_pipeline(RtDev* r, const uint32_t* code, size_t size, VkPipeline* out) {
    return compute_pipeline_spec(r, code, size, NULL, out);
}

static VkRenderPass make_render_pass(GpuDevice* d, bool clear) {
    VkAttachmentDescription at[2];
    memset(at, 0, sizeof at);
    at[0].format = VK_FORMAT_R32_UINT;
    at[0].samples = VK_SAMPLE_COUNT_1_BIT;
    at[0].loadOp = clear ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
    at[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    at[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    at[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    at[0].initialLayout = clear ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_GENERAL;
    at[0].finalLayout = VK_IMAGE_LAYOUT_GENERAL;
    at[1] = at[0];
    at[1].format = VK_FORMAT_D32_SFLOAT;
    at[1].initialLayout = clear ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    at[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    VkAttachmentReference cref = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkAttachmentReference dref = { 1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sp = { 0 };
    sp.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sp.colorAttachmentCount = 1;
    sp.pColorAttachments = &cref;
    sp.pDepthStencilAttachment = &dref;
    VkSubpassDependency dep[2];
    memset(dep, 0, sizeof dep);
    dep[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    dep[0].dstSubpass = 0;
    dep[0].srcStageMask = dep[0].dstStageMask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    dep[0].srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    dep[0].dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    dep[1] = dep[0];
    dep[1].srcSubpass = 0;
    dep[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    VkRenderPassCreateInfo rpi = { VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
    rpi.attachmentCount = 2;
    rpi.pAttachments = at;
    rpi.subpassCount = 1;
    rpi.pSubpasses = &sp;
    rpi.dependencyCount = 2;
    rpi.pDependencies = dep;
    VkRenderPass rp = VK_NULL_HANDLE;
    vkCreateRenderPass(d->device, &rpi, NULL, &rp);
    return rp;
}

static bool vis_pipeline(RtDev* r) {
    VkShaderModule vs = module_of(r->d, rt_vis_vert_spv, sizeof rt_vis_vert_spv);
    VkShaderModule fs = module_of(r->d, rt_vis_frag_spv, sizeof rt_vis_frag_spv);
    if (!vs || !fs) return false;
    VkPipelineShaderStageCreateInfo st[2] = { { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO },
                                              { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO } };
    st[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    st[0].module = vs;
    st[0].pName = "main";
    st[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    st[1].module = fs;
    st[1].pName = "main";
    VkPipelineVertexInputStateCreateInfo vin = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
    vp.viewportCount = vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE; // two-sided, as the path tracer
    rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo ds = { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
    ds.depthTestEnable = ds.depthWriteEnable = VK_TRUE;
    ds.depthCompareOp = VK_COMPARE_OP_GREATER; // reverse Z
    VkPipelineColorBlendAttachmentState cba = { 0 };
    cba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT;
    VkPipelineColorBlendStateCreateInfo cb = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
    cb.attachmentCount = 1;
    cb.pAttachments = &cba;
    VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dy = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
    dy.dynamicStateCount = 2;
    dy.pDynamicStates = dyn;
    VkGraphicsPipelineCreateInfo gp = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
    gp.stageCount = 2;
    gp.pStages = st;
    gp.pVertexInputState = &vin;
    gp.pInputAssemblyState = &ia;
    gp.pViewportState = &vp;
    gp.pRasterizationState = &rs;
    gp.pMultisampleState = &ms;
    gp.pDepthStencilState = &ds;
    gp.pColorBlendState = &cb;
    gp.pDynamicState = &dy;
    gp.layout = r->layout;
    gp.renderPass = r->rp_clear;
    bool ok = vkCreateGraphicsPipelines(r->d->device, r->pcache, 1, &gp, NULL, &r->vis) == VK_SUCCESS;
    vkDestroyShaderModule(r->d->device, vs, NULL);
    vkDestroyShaderModule(r->d->device, fs, NULL);
    return ok;
}

static bool ensure_layout(RtDev* r) {
    if (r->layout) return true;
    VkDescriptorSetLayoutBinding b[B_COUNT];
    memset(b, 0, sizeof b);
    for (uint32_t i = 0; i < B_COUNT; i++) {
        b[i].binding = i;
        b[i].descriptorCount = 1;
        b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
        if (i == B_TLAS) b[i].descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
        else if (i == B_FRAME) b[i].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        else if (i <= B_STATS || i == B_VERTS0 || i == B_ATTR0 || i == B_XFORM || i == B_GEOFIRST || i == B_VPREV ||
                 i == B_CORNERS || i == B_DYN || i == B_RANGES || i == B_LGRID || i == B_VT || i == B_VT_PHYS || i == B_VT_FB ||
                 i == B_LOD)
            b[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        else if (i == B_DEPTH || i == B_LUT || i == B_TSR_PREV_TEX || i == B_BLOOM_TEX || i == B_TSR_TEX) b[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        else b[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        if (i == B_HIZ) b[i].descriptorCount = RT_HIZ_MIPS;
        if (i == B_BLOOM) b[i].descriptorCount = RT_BLOOM_MIPS;
    }
    VkDescriptorSetLayoutCreateInfo li = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    li.bindingCount = B_COUNT;
    li.pBindings = b;
    if (vkCreateDescriptorSetLayout(r->d->device, &li, NULL, &r->dsl) != VK_SUCCESS) return false;
    VkPushConstantRange range = { VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                                  sizeof(RtPush) };
    VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    pli.setLayoutCount = 1;
    pli.pSetLayouts = &r->dsl;
    pli.pushConstantRangeCount = 1;
    pli.pPushConstantRanges = &range;
    if (vkCreatePipelineLayout(r->d->device, &pli, NULL, &r->layout) != VK_SUCCESS) return false;
    if (!r->pcache) {
        VkPipelineCacheCreateInfo ci = { VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO };
        vkCreatePipelineCache(r->d->device, &ci, NULL, &r->pcache);
    }
    VkSamplerCreateInfo si = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
    si.magFilter = si.minFilter = VK_FILTER_NEAREST;
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    si.maxLod = 16.0f;
    vkCreateSampler(r->d->device, &si, NULL, &r->nearest);
    si.magFilter = si.minFilter = VK_FILTER_LINEAR;
    vkCreateSampler(r->d->device, &si, NULL, &r->linear);
    return true;
}

void rt_dev_save_cache(RtDev* r) {
    if (!r->pcache || !r->path[0]) return;
    size_t n = 0;
    if (vkGetPipelineCacheData(r->d->device, r->pcache, &n, NULL) != VK_SUCCESS || n == 0) return;
    void* data = malloc(n);
    if (!data) return;
    if (vkGetPipelineCacheData(r->d->device, r->pcache, &n, data) == VK_SUCCESS) {
        char tmp[1100];
        snprintf(tmp, sizeof tmp, "%s.tmp", r->path);
        FILE* f = tl_fopen(tmp, "wb");
        if (f) {
            bool ok = fwrite(data, 1, n, f) == n;
            ok = fclose(f) == 0 && ok;
            if (!ok || !tl_replace_file(tmp, r->path)) tl_remove_file(tmp);
        }
    }
    free(data);
}

static bool make_shade(RtDev* r, int slot) {
    static const uint32_t* const code[SHADE_FIXED] = { rt_shade_00_spv,  rt_shade_10_spv,  rt_shade_01_spv,  rt_shade_11_spv,
                                                       rt_shade_00m_spv, rt_shade_10m_spv, rt_shade_01m_spv, rt_shade_11m_spv };
    static const size_t sizes[SHADE_FIXED] = { sizeof rt_shade_00_spv,  sizeof rt_shade_10_spv,  sizeof rt_shade_01_spv,
                                               sizeof rt_shade_11_spv,  sizeof rt_shade_00m_spv, sizeof rt_shade_10m_spv,
                                               sizeof rt_shade_01m_spv, sizeof rt_shade_11m_spv };
    int m = slot < SHADE_FIXED ? slot : r->shade_module[slot];
    if (slot < SHADE_FIXED) return compute_pipeline(r, code[m], sizes[m], &r->shade[slot]);
    // a scene's node groups: the constant frozen and the other groups' code removed before the driver sees it, kept in
    // the path tracer's folder of specialized modules (the next start reads it back)
    SpirvConst sc = { 0, r->shade_groups[slot] };
    size_t ssize = 0;
    uint32_t* special = spirv_specialize_cached(spirv_cold_pipes() ? NULL : r->d->spv_dir, code[m], sizes[m], &sc, 1, &ssize);
    // without the optimizer (Tlender Mobile) the driver gets the constant and folds it itself
    VkSpecializationMapEntry entry = { 0, 0, sizeof(uint32_t) };
    VkSpecializationInfo spec = { 1, &entry, sizeof(uint32_t), &sc.value };
    bool ok = special ? compute_pipeline(r, special, ssize, &r->shade[slot])
                      : compute_pipeline_spec(r, code[m], sizes[m], &spec, &r->shade[slot]);
    free(special);
    return ok;
}

// Learned compile times (<rt cache>.times): "signature", then "module seconds" and "m module groups seconds".
static void rt_times_signature(RtDev* r, char* out, size_t cap) {
    VkPhysicalDeviceProperties p;
    vkGetPhysicalDeviceProperties(r->d->gpu, &p);
    snprintf(out, cap, "%08x %08x %08x rt1", p.vendorID, p.deviceID, p.driverVersion);
}

static void rt_load_times(RtDev* r) {
    char path[1100], sig[64], line[128];
    if (!r->path[0]) return;
    snprintf(path, sizeof path, "%s.times", r->path);
    FILE* f = tl_fopen(path, "r");
    if (!f) return;
    rt_times_signature(r, sig, sizeof sig);
    if (fgets(line, sizeof line, f) && strncmp(line, sig, strlen(sig)) == 0) {
        int m;
        unsigned g;
        float secs;
        while (fgets(line, sizeof line, f)) {
            if (line[0] == 'm') {
                if (sscanf(line + 1, "%d %x %f", &m, &g, &secs) == 3 && m >= 0 && m < SHADE_FIXED && secs > 0.0f &&
                    secs < 3600.0f && r->learned_count < (int)(sizeof r->learned / sizeof r->learned[0]))
                    r->learned[r->learned_count++] = (struct RtLearned){ m, g, secs };
            } else if (sscanf(line, "%d %f", &m, &secs) == 2 && m >= 0 && m < SHADE_FIXED && secs > 0.0f && secs < 3600.0f)
                r->fixed_secs[m] = secs;
        }
    }
    fclose(f);
}

static void rt_save_times(RtDev* r) {
    if (!r->path[0]) return;
    char path[1100], tmp[1120], sig[64];
    snprintf(path, sizeof path, "%s.times", r->path);
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE* f = tl_fopen(tmp, "w");
    if (!f) return;
    rt_times_signature(r, sig, sizeof sig);
    fprintf(f, "%s\n", sig);
    for (int i = 0; i < SHADE_FIXED; i++)
        if (r->fixed_secs[i] > 0.0f) fprintf(f, "%d %.3f\n", i, r->fixed_secs[i]);
    for (int i = 0; i < r->learned_count; i++)
        fprintf(f, "m %d %x %.3f\n", r->learned[i].module, r->learned[i].groups, r->learned[i].secs);
    bool ok = fclose(f) == 0;
    if (!ok || !tl_replace_file(tmp, path)) tl_remove_file(tmp);
}

// The one compile thread learns each time the driver really compiled (a module from the cache comes back in < 1 s).
static void rt_learn(RtDev* r, int slot, float secs) {
    if (secs < 1.0f) return;
    if (slot < SHADE_FIXED) r->fixed_secs[slot] = secs;
    else {
        struct RtLearned k = { r->shade_module[slot], r->shade_groups[slot], secs };
        int cap = (int)(sizeof r->learned / sizeof r->learned[0]), at = 0;
        while (at < r->learned_count && !(r->learned[at].module == k.module && r->learned[at].groups == k.groups)) at++;
        if (at == r->learned_count && at < cap) r->learned_count++;
        if (at >= cap) at = cap - 1;
        for (int i = at; i > 0; i--) r->learned[i] = r->learned[i - 1];
        r->learned[0] = k;
    }
    rt_save_times(r);
}

// Expected compile time of a slot, cold (RTX 3060, 16 threads, 2026-11-14, on its own thread beside the path tracers'
// warm-up): the module without nodes 25-51 s, MegaLights 31 s, the extended one (hair) 52 s, both 65 s; with every
// node group 153 s (the extended one 272 s, under load); a scene's groups: the module without nodes and ~2 s a group
// (each one learned after the first time).
static double rt_expected_seconds(const RtDev* r, int slot) {
    int m = slot < SHADE_FIXED ? slot : r->shade_module[slot];
    if (slot < SHADE_FIXED && r->fixed_secs[m] > 0.0f) return r->fixed_secs[m];
    if (slot >= SHADE_FIXED)
        for (int i = 0; i < r->learned_count; i++)
            if (r->learned[i].module == m && r->learned[i].groups == r->shade_groups[slot]) return r->learned[i].secs;
    int plain = m & ~1; // the same module without nodes
    double base = r->fixed_secs[plain] > 0.0f ? r->fixed_secs[plain] : 30.0 + ((m & 2) ? 22.0 : 0.0) + ((m & 4) ? 5.0 : 0.0);
    if (!(m & 1)) return base;
    if (slot < SHADE_FIXED) return base + 135.0;
    int n = 0;
    for (uint32_t g = r->shade_groups[slot] & SVMG_OPS; g; g &= g - 1) n++;
    return base + 3.0 + 2.0 * n;
}

#define SHADE_WARM_ORDER (1 << 24)
static void files_lock(RtDev* r) {
    while (!tl_atomic_cas(&r->files_lock, 0, 1)) tl_sleep_seconds(0.001);
}
static void files_unlock(RtDev* r) { tl_atomic_store(&r->files_lock, 0); }

// Two compile threads: one takes anything (the view's modules first, then the warm-up's, then the idle ones), the other
// only what a view asked for, so entering the Rendered view never waits for a warm-up module already in the driver
// (up to ~1 min each cold).
static int shade_worker_run(RtDev* r, bool view_only) {
    tl_thread_set_low_priority(!view_only); // the warm-up in the background: the UI and a render keep the CPU
    while (!tl_atomic_load(&r->quit)) {
        if (tl_atomic_load(&r->d->pipe_wanted_busy) > 0) { // a path tracer kernel someone waits for compiles: it goes first
            tl_sleep_seconds(0.02);
            continue;
        }
        // the wanted ones first (a view's own module, the start-up's modules), in the order asked for; then the idle ones
        int slot = -1;
        for (int want = SHADE_WANTED; slot < 0 && want != -1; want = want == SHADE_WANTED && !view_only ? SHADE_IDLE : -1) {
            int best = -1;
            for (int i = 0; i < SHADE_SLOTS; i++)
                if (tl_atomic_load(&r->shade_state[i]) == want && (!view_only || r->shade_order[i] < SHADE_WARM_ORDER) &&
                    (best < 0 || r->shade_order[i] < r->shade_order[best]))
                    best = i;
            if (best >= 0 && tl_atomic_cas(&r->shade_state[best], want, SHADE_BUSY)) slot = best;
        }
        if (slot < 0) {
            tl_sleep_seconds(0.02);
            continue;
        }
        double t0 = tl_time_seconds();
        r->shade_t0[slot] = t0;
        bool ok = make_shade(r, slot);
        double dt = tl_time_seconds() - t0;
        r->shade_t1[slot] = tl_time_seconds();
        if (spirv_cold_pipes())
            printf("[Tlender] Tempo real: slot %d (módulo %d, grupos 0x%05x) em %.2f s, esperado %.1f s\n", slot,
                   slot < SHADE_FIXED ? slot : r->shade_module[slot], slot < SHADE_FIXED ? SVMG_ALL : r->shade_groups[slot], dt,
                   rt_expected_seconds(r, slot));
        files_lock(r); // (the module itself is in its own file: pipeline_store.h)
        if (ok) rt_learn(r, slot, (float)dt);
        tl_atomic_store(&r->shade_state[slot], ok ? SHADE_READY : SHADE_FAILED);
        files_unlock(r);
    }
    return 0;
}
static int shade_worker(void* arg) { return shade_worker_run(arg, false); }
static int shade_worker_view(void* arg) { return shade_worker_run(arg, true); }

// Queues a slot (want: SHADE_WANTED, or SHADE_IDLE behind them; a slot only moves up). What a view asks for goes before
// what the start-up warm-up asked for (warm: its order is after any view's), so entering the Rendered view never waits
// for minutes of other modules. Main thread.
static void shade_queue_ex(RtDev* r, int slot, int want, bool warm) {
    int s0 = tl_atomic_load(&r->shade_state[slot]);
    int32_t order = ++r->shade_order_next + (warm ? SHADE_WARM_ORDER : 0);
    if (s0 == SHADE_NONE || (s0 == SHADE_IDLE && want == SHADE_WANTED) ||
        (!warm && s0 == want && r->shade_order[slot] >= SHADE_WARM_ORDER))
        r->shade_order[slot] = order;
    tl_atomic_cas(&r->shade_state[slot], SHADE_NONE, want);
    if (want == SHADE_WANTED) tl_atomic_cas(&r->shade_state[slot], SHADE_IDLE, SHADE_WANTED);
    int s = tl_atomic_load(&r->shade_state[slot]);
    if (want == SHADE_WANTED && (s == SHADE_WANTED || s == SHADE_BUSY) && !tl_atomic_load(&r->shade_in_batch[slot])) {
        r->shade_weight[slot] = (float)rt_expected_seconds(r, slot);
        tl_atomic_store(&r->shade_in_batch[slot], 1);
        r->batch_open = true;
    }
    if (!r->thread) r->thread = tl_thread_start(shade_worker, r);
    if (!warm && want == SHADE_WANTED && r->thread && !r->thread_view) r->thread_view = tl_thread_start(shade_worker_view, r);
    if (!r->thread && want == SHADE_WANTED) { // no threads: here
        if (tl_atomic_cas(&r->shade_state[slot], SHADE_WANTED, SHADE_BUSY))
            tl_atomic_store(&r->shade_state[slot], make_shade(r, slot) ? SHADE_READY : SHADE_FAILED);
    }
}
static void shade_queue(RtDev* r, int slot, int want) { shade_queue_ex(r, slot, want, false); }
static void shade_request(RtDev* r, int slot) { shade_queue_ex(r, slot, SHADE_WANTED, false); }
static void shade_warm(RtDev* r, int slot, int want) { shade_queue_ex(r, slot, want, true); }

// <rt cache>.recent: the scene modules (module, node groups) views used lately, newest first, one per line.
static void rt_load_recent(RtDev* r) {
    char path[1100], line[64];
    if (!r->path[0]) return;
    snprintf(path, sizeof path, "%s.recent", r->path);
    FILE* f = tl_fopen(path, "r");
    if (!f) return;
    int m;
    unsigned g;
    while (r->recent_count < 8 && fgets(line, sizeof line, f))
        if (sscanf(line, "%d %x", &m, &g) == 2 && m >= 0 && m < SHADE_FIXED && (m & 1)) {
            r->recent_module[r->recent_count] = m;
            r->recent_groups[r->recent_count++] = g & SVMG_ALL;
        }
    fclose(f);
}

static void rt_remember(RtDev* r, int module, uint32_t groups) {
    if (!r->path[0] || !(module & 1)) return;
    int at = 0;
    while (at < r->recent_count && !(r->recent_module[at] == module && r->recent_groups[at] == groups)) at++;
    if (at == 0 && r->recent_count > 0) return; // already the newest
    if (at == r->recent_count && at == 8) at--;
    else if (at == r->recent_count) r->recent_count++;
    for (int i = at; i > 0; i--) {
        r->recent_module[i] = r->recent_module[i - 1];
        r->recent_groups[i] = r->recent_groups[i - 1];
    }
    r->recent_module[0] = module;
    r->recent_groups[0] = groups;
    char path[1100], tmp[1120];
    snprintf(path, sizeof path, "%s.recent", r->path);
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE* f = tl_fopen(tmp, "w");
    if (!f) return;
    for (int i = 0; i < r->recent_count; i++) fprintf(f, "%d %x\n", r->recent_module[i], r->recent_groups[i]);
    bool ok = fclose(f) == 0;
    if (!ok || !tl_replace_file(tmp, path)) tl_remove_file(tmp);
}

// The slot of a module with these node groups: the fixed one without nodes or with every group, else a masked one
// (made on first use; all taken: the fixed one). Main thread.
static int shade_slot(RtDev* r, int module, uint32_t groups) {
    groups &= SVMG_ALL;
    if (!(module & 1) || groups == SVMG_ALL || getenv("TLENDER_SPIRV_SPEC_OFF") || getenv("TLENDER_RT_SPEC_OFF")) return module;
    for (int i = SHADE_FIXED; i < SHADE_FIXED + r->shade_masked; i++)
        if (r->shade_module[i] == module && r->shade_groups[i] == groups) return i;
    if (r->shade_masked >= SHADE_MASKED) return module;
    int i = SHADE_FIXED + r->shade_masked++;
    r->shade_module[i] = module;
    r->shade_groups[i] = groups;
    return i;
}

// A ready slot that renders a module's materials with these groups exactly: its own (masked) one or the fixed one with
// every group; -1 without.
static int shade_ready(RtDev* r, int module, uint32_t groups) {
    int s = shade_slot(r, module, groups);
    if (tl_atomic_load(&r->shade_state[s]) == SHADE_READY) return s;
    if (s != module && tl_atomic_load(&r->shade_state[module]) == SHADE_READY) return module;
    return -1;
}

static bool ensure_base(RtDev* r) {
    if (r->base_ok) return true;
    if (!ensure_layout(r)) return false;
    r->rp_clear = make_render_pass(r->d, true);
    r->rp_load = make_render_pass(r->d, false);
    bool ok = r->rp_clear && r->rp_load && vis_pipeline(r) && compute_pipeline(r, rt_cull_spv, sizeof rt_cull_spv, &r->cull) &&
              compute_pipeline(r, rt_hiz_spv, sizeof rt_hiz_spv, &r->hiz) &&
              compute_pipeline(r, rt_cache_spv, sizeof rt_cache_spv, &r->cache) &&
              compute_pipeline(r, rt_filter_spv, sizeof rt_filter_spv, &r->filter) &&
              compute_pipeline(r, rt_tsr_spv, sizeof rt_tsr_spv, &r->tsr) &&
              compute_pipeline(r, rt_post_spv, sizeof rt_post_spv, &r->post) &&
              compute_pipeline(r, rt_dyn_spv, sizeof rt_dyn_spv, &r->dyn) &&
              compute_pipeline(r, rt_debug_spv, sizeof rt_debug_spv, &r->debug);
    r->base_ok = ok;
    return ok;
}

void rt_device_set_pipeline_cache(GpuDevice* d, const char* path) {
    RtDev* r = dev_of(d, true);
    if (!r || r->pcache) return;
    snprintf(r->path, sizeof r->path, "%s", path ? path : "");
    rt_load_times(r);
    rt_load_recent(r);
    // the shading modules keep their own files now (pipeline_store.h): a file this big is an older version's, with
    // every module in it (read whole at each start, written whole after each compile): it goes
    int64_t old_size = 0;
    if (r->path[0] && tl_file_info(r->path, &old_size, NULL) && old_size > ((int64_t)32 << 20)) {
        tl_remove_file(r->path);
        printf("[Tlender] Cache antigo do Tempo real removido (%lld MB)\n", (long long)(old_size >> 20));
    }
    VkPipelineCacheCreateInfo ci = { VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO };
    void* data = NULL;
    FILE* f = r->path[0] ? tl_fopen(r->path, "rb") : NULL;
    if (f) {
        fseek(f, 0, SEEK_END);
        long n = ftell(f);
        fseek(f, 0, SEEK_SET);
        VkPhysicalDeviceProperties p;
        vkGetPhysicalDeviceProperties(d->gpu, &p);
        if (n > (long)(16 + VK_UUID_SIZE) && (data = malloc((size_t)n)) && fread(data, 1, (size_t)n, f) == (size_t)n) {
            uint32_t h[4];
            memcpy(h, data, sizeof h);
            if (h[1] == VK_PIPELINE_CACHE_HEADER_VERSION_ONE && h[2] == p.vendorID && h[3] == p.deviceID &&
                memcmp((uint8_t*)data + 16, p.pipelineCacheUUID, VK_UUID_SIZE) == 0) {
                ci.initialDataSize = (size_t)n;
                ci.pInitialData = data;
            }
        }
        fclose(f);
    }
    if (vkCreatePipelineCache(d->device, &ci, NULL, &r->pcache) != VK_SUCCESS) r->pcache = VK_NULL_HANDLE;
    free(data);
}

void rt_device_warm(GpuDevice* d) {
    RtDev* r = dev_of(d, true);
    if (!r || !ensure_layout(r)) return;
    // The modules without node programs first (30-65 s each cold), wanted: a scene of plain materials and adding a light,
    // hair or MegaLights later never waits (U2). The ones with every node group (~2.5 min each cold) idle, behind any
    // scene's own module (rt_shade_prefetch: only its node groups, seconds): they serve a node of a new group added later.
    // first the scenes' modules used lately (<cache>.recent): after an update the usual scenes compile before anyone
    // opens them again (from the cache in a moment otherwise)
    for (int i = 0; i < r->recent_count; i++) shade_warm(r, shade_slot(r, r->recent_module[i], r->recent_groups[i]), SHADE_WANTED);
    shade_warm(r, 0, SHADE_WANTED);
    shade_warm(r, 4, SHADE_WANTED); // MegaLights (scenes with 9 lights or more)
    shade_warm(r, 2, SHADE_WANTED); // the extended module (hair, simulation textures)
    shade_warm(r, 6, SHADE_WANTED);
    shade_warm(r, 1, SHADE_IDLE);
    shade_warm(r, 3, SHADE_IDLE);
    shade_warm(r, 5, SHADE_IDLE);
    shade_warm(r, 7, SHADE_IDLE);
}

// A view's scene was loaded: its shading module (and the same without MegaLights) asked for now.
void rt_shade_prefetch(RtView* v) {
    RtDev* r = v->dev;
    if (!r) return;
    int mats = ((v->kd_flags & KD_FLAG_SVM) ? 1 : 0) + ((v->kd_flags & KD_FLAG_HAIR) ? 2 : 0);
    if (!(mats & 1)) return;
    shade_request(r, shade_slot(r, mats, v->node_groups));
    shade_queue(r, mats, SHADE_IDLE);
    rt_remember(r, mats, v->node_groups & SVMG_ALL);
}

// An int field of the KernelData at the head of a scene's floats
static int kd_int(const float* kf, int field) {
    int v;
    memcpy(&v, &kf[KD_OFFSET + field], sizeof v);
    return v;
}

bool rt_device_prefetch_scene(GpuDevice* d, const Scene* s) {
    RtDev* r = dev_of(d, true);
    if (!r || !ensure_layout(r)) return false;
    // a scene seen before (the same node programs, engine and kinds of object: gpu_scene_program_hash): its module from
    // the index at once, without converting the scene on the UI thread
    uint64_t hash = gpu_scene_program_hash(s);
    int kv = 0;
    bool kc = false;
    uint32_t kg = 0;
    if (gpu_kernel_index_find(d->pcache_path, hash, &kv, &kc, &kg) && kv >= 0 && kv < SHADE_FIXED) {
        if (kv & 1) {
            shade_request(r, shade_slot(r, kv, kg));
            if (kv & 4) shade_request(r, shade_slot(r, kv & 3, kg));
            shade_queue(r, kv, SHADE_IDLE);
        }
        return true;
    }
    RenderScene rs;
    char err[256];
    if (!render_scene_build_ex(s, NULL, 1, &rs, err, sizeof err)) return false;
    int flags = kd_int(rs.kfloats, KD_FLAGS);
    uint32_t groups = rs.node_groups & SVMG_ALL;
    int lamps = kd_int(rs.kfloats, KD_NUM_LAMPS);
    render_scene_free(&rs);
    int mats = ((flags & KD_FLAG_SVM) ? 1 : 0) + ((flags & KD_FLAG_HAIR) ? 2 : 0);
    int ml = s->render.rt.megalights;
    bool mega = ml == 2 || (ml == 1 && lamps >= 9);
    int want = mats + (mega ? 4 : 0);
    gpu_kernel_index_store(d->pcache_path, hash, want, false, groups); // the next opening finds it (above)
    if (!(mats & 1)) return true; // the modules without nodes are the warm-up's
    shade_request(r, shade_slot(r, want, groups));
    if (mega) shade_request(r, shade_slot(r, mats, groups)); // what it renders with until MegaLights' own is in
    shade_queue(r, want, SHADE_IDLE);
    rt_remember(r, want, groups);
    return true;
}

// A pool's batch once it is over: everything it ran is done (the last look may have had some running).
static TaskCompileBatch batch_finished(const TaskCompileBatch* b) {
    TaskCompileBatch f = *b;
    for (int i = 0; i < b->running; i++) f.done_real += b->run_elapsed[i];
    f.running = 0;
    f.wait_expected = 0.0;
    f.done = f.total;
    return f;
}

bool gpu_kernels_progress(GpuDevice* d, GpuKernelsProgress* out, GpuKernelsBar* bar) {
    memset(out, 0, sizeof *out);
    out->overrun = -1.0;
    GpuPipeProgress pp;
    TaskCompileBatch rtb;
    memset(&rtb, 0, sizeof rtb);
    bool pt = gpu_device_pipelines_progress(d, &pp);
    bool rt = rt_device_pipelines_progress(d, &rtb);
    if (!pt && !rt) {
        memset(bar, 0, sizeof *bar);
        return false;
    }
    // a pool that finished while the other goes on keeps its kernels in the count (before: "25 of 36" became "1 of 4")
    if (!pt && bar->pt_open && !bar->pt_over) {
        bar->last_pt = batch_finished(&bar->last_pt);
        bar->pt_over = true;
    }
    if (!rt && bar->rt_open && !bar->rt_over) {
        bar->last_rt = batch_finished(&bar->last_rt);
        bar->rt_over = true;
    }
    if (pt) {
        bar->last_pt = pp.batch;
        bar->pt_open = true;
        bar->pt_over = false;
    }
    if (rt) {
        bar->last_rt = rtb;
        bar->rt_open = true;
        bar->rt_over = false;
    }
    // the two pools run side by side (the Tempo real on one thread of its own): the longer one says what is left
    double left_pt = 0.0, left_rt = 0.0;
    if (pt) task_compile_fraction(&pp.batch, pp.threads, &left_pt);
    if (rt) task_compile_fraction(&rtb, 1, &left_rt);
    TaskCompileBatch all;
    memset(&all, 0, sizeof all);
    if (bar->pt_open) task_compile_merge(&all, &bar->last_pt);
    if (bar->rt_open) task_compile_merge(&all, &bar->last_rt);
    float f = task_compile_fraction(&all, (pt ? pp.threads : 0) + (rt ? 1 : 0), NULL);
    out->fraction = task_compile_shown(&bar->shown, &bar->shown_t, f, tl_time_seconds());
    out->done = all.done;
    out->total = all.total;
    out->remaining = left_pt > left_rt ? left_pt : left_rt;
    double over_pt = pt ? task_compile_overrun(&pp.batch) : -1.0, over_rt = rt ? task_compile_overrun(&rtb) : -1.0;
    out->overrun = over_pt > over_rt ? over_pt : over_rt;
    return true;
}

int rt_device_masked_ready(GpuDevice* d) {
    RtDev* r = dev_of(d, false);
    int n = 0;
    for (int i = SHADE_FIXED; r && i < SHADE_FIXED + r->shade_masked; i++) n += tl_atomic_load(&r->shade_state[i]) == SHADE_READY;
    return n;
}

bool rt_device_pipelines_progress(GpuDevice* d, TaskCompileBatch* b) {
    RtDev* r = dev_of(d, false);
    if (!r) return false;
    int pending = 0;
    for (int i = 0; i < SHADE_SLOTS; i++) {
        int s = tl_atomic_load(&r->shade_state[i]);
        pending += s == SHADE_WANTED || (s == SHADE_BUSY && tl_atomic_load(&r->shade_in_batch[i]));
    }
    if (pending == 0) {
        if (r->batch_open)
            for (int i = 0; i < SHADE_SLOTS; i++) tl_atomic_store(&r->shade_in_batch[i], 0);
        r->batch_open = false;
        return false;
    }
    double now = tl_time_seconds();
    for (int i = 0; i < SHADE_SLOTS; i++) {
        if (!tl_atomic_load(&r->shade_in_batch[i])) continue;
        int s = tl_atomic_load(&r->shade_state[i]);
        double w = r->shade_weight[i] > 0.0f ? r->shade_weight[i] : rt_expected_seconds(r, i);
        double t0 = r->shade_t0[i], t1 = r->shade_t1[i];
        if (s == SHADE_READY || s == SHADE_FAILED) task_compile_done(b, t1 > t0 && t0 > 0.0 ? t1 - t0 : 0.0, w);
        else if (s == SHADE_BUSY) task_compile_running(b, t0 > 0.0 ? now - t0 : 0.0, w);
        else task_compile_waiting(b, w);
    }
    return true;
}

bool rt_device_compiling(GpuDevice* d) {
    RtDev* r = dev_of(d, false);
    if (!r) return false;
    for (int i = 0; i < SHADE_SLOTS; i++) {
        int s = tl_atomic_load(&r->shade_state[i]);
        if (s == SHADE_WANTED || s == SHADE_BUSY || s == SHADE_IDLE) return true;
    }
    return false;
}

bool rt_device_pipelines_cancel(GpuDevice* d) {
    RtDev* r = dev_of(d, false);
    if (!r) return false;
    tl_atomic_store(&r->quit, 1); // nothing new starts compiling
    for (int i = 0; i < SHADE_SLOTS; i++)
        if (tl_atomic_load(&r->shade_state[i]) == SHADE_BUSY) return true;
    return rt_vol_device_busy(r);
}

void rt_device_release(GpuDevice* d) {
    RtDev* r = dev_of(d, false);
    if (!r) return;
    tl_atomic_store(&r->quit, 1);
    if (r->thread) tl_thread_join(r->thread);
    if (r->thread_view) tl_thread_join(r->thread_view);
    VkDevice dv = d->device;
    vkDeviceWaitIdle(dv);
    rt_vol_device_release(r);
    VkPipeline* p[] = { &r->vis, &r->cull, &r->hiz, &r->cache, &r->filter, &r->tsr, &r->post, &r->dyn, &r->debug };
    for (size_t i = 0; i < sizeof p / sizeof p[0]; i++)
        if (*p[i]) vkDestroyPipeline(dv, *p[i], NULL);
    for (int i = 0; i < SHADE_SLOTS; i++)
        if (r->shade[i]) vkDestroyPipeline(dv, r->shade[i], NULL);
    if (r->rp_clear) vkDestroyRenderPass(dv, r->rp_clear, NULL);
    if (r->rp_load) vkDestroyRenderPass(dv, r->rp_load, NULL);
    if (r->nearest) vkDestroySampler(dv, r->nearest, NULL);
    if (r->linear) vkDestroySampler(dv, r->linear, NULL);
    if (r->layout) vkDestroyPipelineLayout(dv, r->layout, NULL);
    if (r->dsl) vkDestroyDescriptorSetLayout(dv, r->dsl, NULL);
    if (r->pcache) vkDestroyPipelineCache(dv, r->pcache, NULL);
    free(r->lut_cache);
    memset(r, 0, sizeof *r);
}

// The shading module for the scene's features: the exact one when compiled, else the one without node programs or
// hair (queued meanwhile). NULL: nothing compiled yet. mega: the scene wants MegaLights; *ml: the module has it (a
// module without it lights the scene by 4 sampled lights meanwhile, also in a final render: only the materials wait).
static VkPipeline shade_for(RtView* v, bool* compiling, bool exact, bool mega, bool* ml) {
    RtDev* r = v->dev;
    int mats = ((v->kd_flags & KD_FLAG_SVM) ? 1 : 0) + ((v->kd_flags & KD_FLAG_HAIR) ? 2 : 0);
    int want = mats + (mega ? 4 : 0);
    uint32_t groups = v->node_groups;
    int own = shade_slot(r, want, groups); // the scene's node groups only (or the fixed module)
    shade_request(r, own);
    if (own != want) shade_queue(r, want, SHADE_IDLE); // every group, behind: a node of a new group renders with it
    *ml = mega;
    v->fallback = false;
    int s = shade_ready(r, want, groups);
    *compiling = s < 0;
    if (s >= 0) return r->shade[s];
    if (mega && (s = shade_ready(r, mats, groups)) >= 0) { // the same materials without MegaLights
        *ml = false;
        return r->shade[s];
    }
    *ml = false;
    if (tl_atomic_load(&r->shade_state[own]) == SHADE_FAILED &&
        (own == want || tl_atomic_load(&r->shade_state[want]) == SHADE_FAILED))
        *compiling = false;
    if (exact && *compiling) return VK_NULL_HANDLE; // a final render waits for the module of its materials
    for (int m = mats - 1; m >= 0; m--) {
        if ((m & mats) != m) continue; // a subset of the features
        int ms = shade_slot(r, m, groups);
        shade_request(r, ms);
        if ((s = shade_ready(r, m, groups)) >= 0) {
            v->fallback = true;
            return r->shade[s];
        }
    }
    return VK_NULL_HANDLE;
}

// ---------------------------------------------------------------------------
// Views
// ---------------------------------------------------------------------------

RtView* rt_view_create(GpuDevice* d, char* err, size_t err_cap) {
    RtDev* r = dev_of(d, true);
    if (!r || !ensure_base(r)) {
        if (err && err_cap) snprintf(err, err_cap, "%s", N_("Motor em tempo real: falha ao criar os pipelines"));
        return NULL;
    }
    RtView* v = calloc(1, sizeof *v);
    if (!v) return NULL;
    v->dev = r;
    v->d = d;
    v->auto_scale = 1.0f;
    v->static_level = -1;
    v->skin_ok = skin_device_init(&v->skin, d->gpu, d->device, d->queue, d->family); // else deformations go on the CPU
    VkMemoryPropertyFlags local = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    bool ok = rt_buf_create(d, &v->rcache, (VkDeviceSize)CACHE_ENTRIES * CACHE_STRIDE * 4,
                         VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, local) &&
              rt_buf_create(d, &v->stats, 64, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, local) &&
              rt_buf_create(d, &v->ubo, sizeof(RtFrameUbo), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                         local) &&
              rt_buf_create(d, &v->counts, 128, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (ok && vkMapMemory(d->device, v->counts.mem, 0, VK_WHOLE_SIZE, 0, &v->counts.map) == VK_SUCCESS)
        memset(v->counts.map, 0, 128);
    if (ok) {
        VkCommandBuffer cmd = rt_begin_once(d);
        vkCmdFillBuffer(cmd, v->rcache.buf, 0, VK_WHOLE_SIZE, 0);
        vkCmdFillBuffer(cmd, v->stats.buf, 0, VK_WHOLE_SIZE, 0);
        ok = rt_end_once(d, cmd);
    }
    VkCommandBufferAllocateInfo ai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
    ai.commandPool = d->pool;
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount = 2;
    ok = ok && vkAllocateCommandBuffers(d->device, &ai, v->cmd) == VK_SUCCESS;
    VkFenceCreateInfo fi = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    for (int i = 0; ok && i < 2; i++) ok = vkCreateFence(d->device, &fi, NULL, &v->fence[i]) == VK_SUCCESS;
    if (ok && d->timestamp_ns > 0.0f) {
        VkQueryPoolCreateInfo qi = { VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO };
        qi.queryType = VK_QUERY_TYPE_TIMESTAMP;
        qi.queryCount = 2 * RT_TS;
        vkCreateQueryPool(d->device, &qi, NULL, &v->qp);
    }
    VkDescriptorPoolSize sizes[4] = { { VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 2 },
                                      { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2 * 32 },
                                      { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 2 },
                                      { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 2 * (B_COUNT + RT_HIZ_MIPS + RT_BLOOM_MIPS) } };
    VkDescriptorPoolSize all[5];
    memcpy(all, sizes, sizeof sizes);
    all[4] = (VkDescriptorPoolSize){ VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2 * 5 };
    VkDescriptorPoolCreateInfo pi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    pi.maxSets = 2;
    pi.poolSizeCount = 5;
    pi.pPoolSizes = all;
    ok = ok && vkCreateDescriptorPool(d->device, &pi, NULL, &v->pool) == VK_SUCCESS;
    VkDescriptorSetLayout l2[2] = { r->dsl, r->dsl };
    VkDescriptorSetAllocateInfo dai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
    dai.descriptorPool = v->pool;
    dai.descriptorSetCount = 2;
    dai.pSetLayouts = l2;
    ok = ok && vkAllocateDescriptorSets(d->device, &dai, v->set) == VK_SUCCESS;
    if (!ok) {
        rt_view_free(v);
        if (err && err_cap) snprintf(err, err_cap, "%s", N_("Memória insuficiente"));
        return NULL;
    }
    return v;
}

void rt_view_wait(RtView* v) {
    for (int i = 0; i < 2; i++)
        if (v->inflight[i]) {
            vkWaitForFences(v->d->device, 1, &v->fence[i], VK_TRUE, UINT64_MAX);
            v->inflight[i] = false;
        }
}

static void free_images(RtView* v) {
    GpuDevice* d = v->d;
    RtImage* list[] = { &v->vis,    &v->depth,  &v->hiz,    &v->gbn[0], &v->gbn[1], &v->gbz[0], &v->gbz[1], &v->albd,
                        &v->albs,   &v->direct, &v->indd,   &v->inds,   &v->recd,   &v->recs,   &v->hdir[0], &v->hdir[1],
                        &v->hd[0],  &v->hd[1],  &v->hs[0],  &v->hs[1],  &v->mom[0], &v->mom[1], &v->tmp[0], &v->tmp[1],
                        &v->tmp[2], &v->tmp[3], &v->tmp[4], &v->tmp[5], &v->emit, &v->color,  &v->tsr[0], &v->tsr[1],
                        &v->bloom,  &v->ldr,    &v->hdr,    &v->motion, &v->resv[0], &v->resv[1], &v->over, &v->hitd, &v->hits, &v->tmp6 };
    for (size_t i = 0; i < sizeof list / sizeof list[0]; i++) image_destroy(d, list[i]);
    if (v->fb) vkDestroyFramebuffer(d->device, v->fb, NULL);
    v->fb = VK_NULL_HANDLE;
    rt_buf_destroy(d, &v->readback);
    v->w = v->h = 0;
    v->sets_written = false;
}

static void job_return(RtJob* j);
static void job_cancel_lent(RtJob* j);

void rt_view_free(RtView* v) {
    if (!v) return;
    if (v->lent_to) job_cancel_lent(v->lent_to); // its scene comes back from the final render, which stops
    GpuDevice* d = v->d;
    rt_view_wait(v);
    rt_vol_free(v);
    rt_scene_free_gpu(v);
    v->frame += 4; // every frame is done: what was freed goes now
    rt_collect_dead(v);
    for (int i = 0; i < 2; i++) rt_buf_destroy(d, &v->ring[i]);
    if (v->skin_ok) skin_device_destroy(&v->skin);
    if (v->hair_ok) hair_device_destroy(&v->hair);
    free_images(v);
    image_destroy(d, &v->lut);
    rt_buf_destroy(d, &v->rcache);
    rt_buf_destroy(d, &v->counts);
    rt_buf_destroy(d, &v->stats);
    rt_buf_destroy(d, &v->ubo);
    if (v->pool) vkDestroyDescriptorPool(d->device, v->pool, NULL);
    for (int i = 0; i < 2; i++)
        if (v->fence[i]) vkDestroyFence(d->device, v->fence[i], NULL);
    if (v->cmd[0]) vkFreeCommandBuffers(d->device, d->pool, 2, v->cmd);
    if (v->qp) vkDestroyQueryPool(d->device, v->qp, NULL);
    free(v);
}

// The images at the output size (the first time and after a resize): every one in GENERAL, the histories cleared.
static bool ensure_images(RtView* v, int w, int h) {
    if (v->w == w && v->h == h && v->vis.img) return true;
    rt_view_wait(v);
    vkQueueWaitIdle(v->d->queue); // the UI may still sample the old display image
    free_images(v);
    GpuDevice* d = v->d;
    VkImageUsageFlags st = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    // what an upscaler reads (DLSS samples its inputs as textures: storage-only images read as 0, the black image)
    VkImageUsageFlags up = st | VK_IMAGE_USAGE_SAMPLED_BIT;
    VkFormat f16 = VK_FORMAT_R16G16B16A16_SFLOAT, f32 = VK_FORMAT_R32_SFLOAT;
    int hiz_levels = 1, m = w > h ? w : h;
    while ((1 << hiz_levels) <= m && hiz_levels < RT_HIZ_MIPS) hiz_levels++;
    int bw = (w + 1) / 2 > 1 ? (w + 1) / 2 : 1, bh = (h + 1) / 2 > 1 ? (h + 1) / 2 : 1;
    bool ok = image_create(d, &v->vis, w, h, 1, 1, VK_FORMAT_R32_UINT, st | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) &&
              image_create(d, &v->depth, w, h, 1, 1, VK_FORMAT_D32_SFLOAT,
                           VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT) &&
              image_create(d, &v->hiz, w, h, 1, hiz_levels, f32, st) &&
              image_create(d, &v->albd, w, h, 1, 1, f16, up) && image_create(d, &v->albs, w, h, 1, 1, f16, up) &&
              image_create(d, &v->direct, w, h, 1, 1, f16, st) && image_create(d, &v->indd, w, h, 1, 1, f16, st) &&
              image_create(d, &v->inds, w, h, 1, 1, f16, st) && image_create(d, &v->recd, w, h, 1, 1, f16, st) &&
              image_create(d, &v->recs, w, h, 1, 1, f16, st) && image_create(d, &v->color, w, h, 1, 1, f16, up) &&
              image_create(d, &v->ldr, w, h, 1, 1, VK_FORMAT_R8G8B8A8_UNORM, st | VK_IMAGE_USAGE_SAMPLED_BIT) &&
              image_create(d, &v->hdr, w, h, 1, 1, VK_FORMAT_R32G32B32A32_SFLOAT, st) &&
              image_create(d, &v->bloom, bw, bh, 1, RT_BLOOM_MIPS, f16, st | VK_IMAGE_USAGE_SAMPLED_BIT);
    for (int i = 0; ok && i < 2; i++)
        ok = image_create(d, &v->gbn[i], w, h, 1, 1, f16, up) && image_create(d, &v->gbz[i], w, h, 1, 1, f32, up) &&
             image_create(d, &v->hdir[i], w, h, 1, 1, f16, st) && image_create(d, &v->hd[i], w, h, 1, 1, f16, st) &&
             image_create(d, &v->hs[i], w, h, 1, 1, f16, st) && image_create(d, &v->mom[i], w, h, 1, 1, f16, st) &&
             image_create(d, &v->tsr[i], w, h, 1, 1, f16, st | VK_IMAGE_USAGE_SAMPLED_BIT);
    // tmp 1, 3, 5 also hold DLSS RR's guides (albedos, normal; rt_view_frame), which it samples
    for (int i = 0; ok && i < 6; i++) ok = image_create(d, &v->tmp[i], w, h, 1, 1, f16, (i & 1) ? up : st);
    ok = ok && image_create(d, &v->emit, w, h, 1, 1, f16, st) &&
         image_create(d, &v->motion, w, h, 1, 1, VK_FORMAT_R32G32B32A32_SFLOAT, up) &&
         image_create(d, &v->resv[0], w, h, 1, 1, VK_FORMAT_R32G32B32A32_SFLOAT, st) &&
         image_create(d, &v->resv[1], w, h, 1, 1, VK_FORMAT_R32G32B32A32_SFLOAT, st) &&
         image_create(d, &v->over, w, h, 1, 1, VK_FORMAT_R32_UINT, st) &&
         image_create(d, &v->hitd, w, h, 1, 1, f16, up) && image_create(d, &v->hits, w, h, 1, 1, f16, up) &&
         image_create(d, &v->tmp6, w, h, 1, 1, f16, st);
    if (ok) {
        VkImageView at[2] = { v->vis.view, v->depth.view };
        VkFramebufferCreateInfo fi = { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
        fi.renderPass = v->dev->rp_clear;
        fi.attachmentCount = 2;
        fi.pAttachments = at;
        fi.width = (uint32_t)w;
        fi.height = (uint32_t)h;
        fi.layers = 1;
        ok = vkCreateFramebuffer(d->device, &fi, NULL, &v->fb) == VK_SUCCESS;
    }
    // the final render's readback: memory the CPU caches (reading uncached memory took tens of ms per 1080p image)
    VkMemoryPropertyFlags host = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    bool cached = ok && !getenv("TLENDER_RT_READBACK_UNCACHED") && // (tests: the 0.10 memory, to compare)
                  rt_buf_create(d, &v->readback, (VkDeviceSize)w * h * 16, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                host | VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
    if (ok && !cached) {
        rt_buf_destroy(d, &v->readback); // (a buffer without memory of that kind)
        ok = rt_buf_create(d, &v->readback, (VkDeviceSize)w * h * 16, VK_BUFFER_USAGE_TRANSFER_DST_BIT, host);
    }
    if (ok) {
        VkCommandBuffer cmd = rt_begin_once(d);
        RtImage* list[] = { &v->vis,    &v->hiz,    &v->albd,   &v->albs,   &v->direct, &v->indd,   &v->inds,
                            &v->recd,   &v->recs,   &v->color,  &v->ldr,    &v->hdr,    &v->bloom,  &v->gbn[0],
                            &v->gbn[1], &v->gbz[0], &v->gbz[1], &v->hdir[0], &v->hdir[1], &v->hd[0], &v->hd[1],
                            &v->hs[0],  &v->hs[1],  &v->mom[0], &v->mom[1], &v->tsr[0], &v->tsr[1], &v->tmp[0],
                            &v->tmp[1], &v->tmp[2], &v->tmp[3], &v->tmp[4], &v->tmp[5], &v->emit, &v->motion, &v->resv[0], &v->resv[1],
                            &v->over, &v->hitd, &v->hits, &v->tmp6 };
        VkClearColorValue zero = { { 0 } };
        for (size_t i = 0; i < sizeof list / sizeof list[0]; i++) {
            image_layout(cmd, list[i]->img, VK_IMAGE_ASPECT_COLOR_BIT, (uint32_t)list[i]->levels, VK_IMAGE_LAYOUT_UNDEFINED,
                         VK_IMAGE_LAYOUT_GENERAL);
            VkImageSubresourceRange r = { VK_IMAGE_ASPECT_COLOR_BIT, 0, (uint32_t)list[i]->levels, 0, 1 };
            vkCmdClearColorImage(cmd, list[i]->img, VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &r);
        }
        image_layout(cmd, v->depth.img, VK_IMAGE_ASPECT_DEPTH_BIT, 1, VK_IMAGE_LAYOUT_UNDEFINED,
                     VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
        ok = rt_end_once(d, cmd);
    }
    if (!ok) {
        free_images(v);
        return false;
    }
    v->w = w;
    v->h = h;
    v->serial++;
    v->have_prev = false;
    v->ldr_shader_read = false;
    v->sets_written = false;
    return true;
}

// --- The display LUT ----------------------------------------------------------------
static uint16_t f32_to_f16(float f) {
    uint32_t x;
    memcpy(&x, &f, 4);
    uint32_t sign = (x >> 16) & 0x8000u;
    int32_t e = (int32_t)((x >> 23) & 0xFF) - 127 + 15;
    uint32_t m = x & 0x7FFFFFu;
    if (e <= 0) return (uint16_t)sign;
    if (e >= 31) return (uint16_t)(sign | 0x7C00u);
    return (uint16_t)(sign | ((uint32_t)e << 10) | ((m + 0x1000u) >> 13));
}

// Blender's view (look, gamma; the exposure is applied before the LUT) for log2-spaced linear values 2^-14 .. 2^10.
static bool ensure_lut(RtView* v, const ColorView* view) {
    ColorView cv = *view;
    cv.exposure = 0.0f;
    if (v->lut_ok && cm_view_equal(&cv, &v->lut_view)) return true;
    GpuDevice* d = v->d;
    int n = LUT_N;
    size_t cnt = (size_t)n * n * n;
    float* in = malloc(sizeof(float) * 3 * cnt);
    float* out = malloc(sizeof(float) * 3 * cnt);
    uint16_t* px = malloc(sizeof(uint16_t) * 4 * cnt);
    bool ok = in && out && px;
    RtDev* rd = v->dev; // the last LUT made on this device: a final render's new view only uploads it
    bool cached = ok && rd->lut_cache && cm_view_equal(&cv, &rd->lut_cache_view);
    if (cached) memcpy(px, rd->lut_cache, sizeof(uint16_t) * 4 * cnt);
    if (ok && !cached) {
        for (int b = 0; b < n; b++)
            for (int g = 0; g < n; g++)
                for (int r = 0; r < n; r++) {
                    size_t i = ((size_t)b * n + g) * n + r;
                    in[i * 3] = exp2f((float)r / (float)(n - 1) * 24.0f - 14.0f);
                    in[i * 3 + 1] = exp2f((float)g / (float)(n - 1) * 24.0f - 14.0f);
                    in[i * 3 + 2] = exp2f((float)b / (float)(n - 1) * 24.0f - 14.0f);
                }
        cm_display_image_f(&cv, in, n * n, n, out);
        for (size_t i = 0; i < cnt; i++) {
            for (int k = 0; k < 3; k++) px[i * 4 + k] = f32_to_f16(out[i * 3 + k]);
            px[i * 4 + 3] = f32_to_f16(1.0f);
        }
        if (!rd->lut_cache) rd->lut_cache = malloc(sizeof(uint16_t) * 4 * cnt);
        if (rd->lut_cache) {
            memcpy(rd->lut_cache, px, sizeof(uint16_t) * 4 * cnt);
            rd->lut_cache_view = cv;
        }
    }
    if (ok && !v->lut.img)
        ok = image_create(d, &v->lut, n, n, n, 1, VK_FORMAT_R16G16B16A16_SFLOAT,
                          VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    RtBuf stg;
    memset(&stg, 0, sizeof stg);
    ok = ok && rt_buf_create(d, &stg, sizeof(uint16_t) * 4 * cnt, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (ok) {
        void* p = NULL;
        vkMapMemory(d->device, stg.mem, 0, VK_WHOLE_SIZE, 0, &p);
        memcpy(p, px, sizeof(uint16_t) * 4 * cnt);
        vkUnmapMemory(d->device, stg.mem);
        rt_view_wait(v);
        VkCommandBuffer cmd = rt_begin_once(d);
        image_layout(cmd, v->lut.img, VK_IMAGE_ASPECT_COLOR_BIT, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkBufferImageCopy region = { 0 };
        region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        region.imageSubresource.layerCount = 1;
        region.imageExtent = (VkExtent3D){ (uint32_t)n, (uint32_t)n, (uint32_t)n };
        vkCmdCopyBufferToImage(cmd, stg.buf, v->lut.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        image_layout(cmd, v->lut.img, VK_IMAGE_ASPECT_COLOR_BIT, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        ok = rt_end_once(d, cmd);
    }
    rt_buf_destroy(d, &stg);
    free(in);
    free(out);
    free(px);
    if (ok) {
        v->lut_ok = true;
        v->lut_view = cv;
        v->sets_written = false;
    }
    return ok;
}

// --- Descriptor sets -------------------------------------------------------------------
static void write_sets(RtView* v) {
    GpuDevice* d = v->d;
    RtDev* r = v->dev;
    for (int p = 0; p < 2; p++) {
        int c = p, o = 1 - p; // this frame's histories, last frame's
        VkWriteDescriptorSet w[B_COUNT];
        VkDescriptorBufferInfo bi[32];
        VkDescriptorImageInfo ii[B_COUNT + RT_HIZ_MIPS + RT_BLOOM_MIPS];
        int nb = 0, ni = 0, nw = 0;
        memset(w, 0, sizeof w);
        VkWriteDescriptorSetAccelerationStructureKHR asw = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR };
        asw.accelerationStructureCount = 1;
        asw.pAccelerationStructures = &v->tlas;
#define WB(binding, type, buffer)                                                                                       \
    do {                                                                                                                \
        bi[nb] = (VkDescriptorBufferInfo){ (buffer)->buf, 0, VK_WHOLE_SIZE };                                           \
        w[nw] = (VkWriteDescriptorSet){ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, v->set[p], binding, 0, 1, type,     \
                                        NULL, &bi[nb], NULL };                                                          \
        nb++, nw++;                                                                                                     \
    } while (0)
#define WI(binding, type, imgview, layout, sampler)                                                                     \
    do {                                                                                                                \
        ii[ni] = (VkDescriptorImageInfo){ sampler, imgview, layout };                                                   \
        w[nw] = (VkWriteDescriptorSet){ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, v->set[p], binding, 0, 1, type,     \
                                        &ii[ni], NULL, NULL };                                                          \
        ni++, nw++;                                                                                                     \
    } while (0)
#define WS(binding, image) WI(binding, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, (image).view, VK_IMAGE_LAYOUT_GENERAL, VK_NULL_HANDLE)
        w[nw] = (VkWriteDescriptorSet){ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, &asw, v->set[p], B_TLAS, 0, 1,
                                        VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, NULL, NULL, NULL };
        nw++;
        VkDescriptorType sbt = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        WB(B_KFLOATS, sbt, &v->kf);
        WB(B_VERTS, sbt, &v->verts);
        WB(B_ATTR, sbt, &v->attr);
        WB(B_TEX, sbt, &v->tex);
        WB(B_FRAME, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, &v->ubo);
        WB(B_CLUSTERS, sbt, &v->clusters);
        WB(B_LOD, sbt, &v->lod);
        WB(B_CULL, sbt, &v->cull);
        WB(B_RTMAT, sbt, &v->rtmat);
        WB(B_RCACHE, sbt, &v->rcache);
        WB(B_STATS, sbt, &v->stats);
        WB(B_VERTS0, sbt, &v->verts0);
        WB(B_ATTR0, sbt, &v->attr0);
        WB(B_XFORM, sbt, &v->xform);
        WB(B_GEOFIRST, sbt, &v->geofirst);
        WB(B_VPREV, sbt, &v->vprev);
        WB(B_CORNERS, sbt, &v->corners);
        WB(B_DYN, sbt, &v->dyn);
        WB(B_RANGES, sbt, &v->ranges);
        WB(B_LGRID, sbt, &v->lgrid);
        RtBuf *vt_info, *vt_phys, *vt_fb;
        rt_vt_buffers(v, &vt_info, &vt_phys, &vt_fb);
        WB(B_VT, sbt, vt_info);
        WB(B_VT_PHYS, sbt, vt_phys);
        WB(B_VT_FB, sbt, vt_fb);
        WS(B_VIS, v->vis);
        WI(B_DEPTH, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, v->depth.view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
           r->nearest);
        // the HZB's mips (the last one repeats past its count)
        int hiz0 = ni;
        for (int k = 0; k < RT_HIZ_MIPS; k++) {
            int lv = k < v->hiz.levels ? k : v->hiz.levels - 1;
            ii[ni++] = (VkDescriptorImageInfo){ VK_NULL_HANDLE, v->hiz.levels > 1 ? v->hiz.mips[lv] : v->hiz.view,
                                                VK_IMAGE_LAYOUT_GENERAL };
        }
        w[nw++] = (VkWriteDescriptorSet){ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, v->set[p], B_HIZ, 0, RT_HIZ_MIPS,
                                          VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &ii[hiz0], NULL, NULL };
        WS(B_GBN, v->gbn[c]);
        WS(B_GBZ, v->gbz[c]);
        WS(B_GBN_PREV, v->gbn[o]);
        WS(B_GBZ_PREV, v->gbz[o]);
        WS(B_ALBD, v->albd);
        WS(B_ALBS, v->albs);
        WS(B_DIRECT, v->direct);
        WS(B_INDD, v->indd);
        WS(B_INDS, v->inds);
        WS(B_RECD, v->recd);
        WS(B_RECS, v->recs);
        WS(B_HDIR, v->hdir[c]);
        WS(B_HDIR_PREV, v->hdir[o]);
        WS(B_HD, v->hd[c]);
        WS(B_HD_PREV, v->hd[o]);
        WS(B_HS, v->hs[c]);
        WS(B_HS_PREV, v->hs[o]);
        WS(B_MOM, v->mom[c]);
        WS(B_MOM_PREV, v->mom[o]);
        WS(B_TMP0, v->tmp[0]);
        WS(B_TMP1, v->tmp[1]);
        WS(B_TMP2, v->tmp[2]);
        WS(B_TMP3, v->tmp[3]);
        WS(B_TMP4, v->tmp[4]);
        WS(B_TMP5, v->tmp[5]);
        WS(B_EMIT, v->emit);
        WS(B_MOTION, v->motion);
        WS(B_RESV, v->resv[c]);
        WS(B_RESV_PREV, v->resv[o]);
        WS(B_OVER, v->over);
        WS(B_HITD, v->hitd);
        WS(B_HITS, v->hits);
        WS(B_TMP6, v->tmp6);
        WS(B_COLOR, v->color);
        WS(B_TSR, v->tsr[c]);
        WS(B_TSR_PREV, v->tsr[o]);
        int bl0 = ni;
        for (int k = 0; k < RT_BLOOM_MIPS; k++)
            ii[ni++] = (VkDescriptorImageInfo){ VK_NULL_HANDLE, v->bloom.mips[k], VK_IMAGE_LAYOUT_GENERAL };
        w[nw++] = (VkWriteDescriptorSet){ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, v->set[p], B_BLOOM, 0, RT_BLOOM_MIPS,
                                          VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &ii[bl0], NULL, NULL };
        WS(B_OUT_LDR, v->ldr);
        WS(B_OUT_HDR, v->hdr);
        WI(B_LUT, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, v->lut.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, r->linear);
        WI(B_TSR_PREV_TEX, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, v->tsr[o].view, VK_IMAGE_LAYOUT_GENERAL, r->linear);
        WI(B_BLOOM_TEX, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, v->bloom.view, VK_IMAGE_LAYOUT_GENERAL, r->linear);
        WI(B_TSR_TEX, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, v->tsr[c].view, VK_IMAGE_LAYOUT_GENERAL, r->linear);
#undef WB
#undef WI
#undef WS
        vkUpdateDescriptorSets(d->device, (uint32_t)nw, w, 0, NULL);
    }
    v->sets_written = true;
}

// ---------------------------------------------------------------------------
// One frame
// ---------------------------------------------------------------------------

// View-projection (column-major, reverse Z: depth = near / z; orthographic: 1 - z / far) with a jitter in pixels.
static void view_proj(const RenderCamera* c, int w, int h, float jx, float jy, float near, float* m) {
    memset(m, 0, sizeof(float) * 16);
    float jxn = 2.0f * jx / (float)w, jyn = 2.0f * jy / (float)h;
    vec3 r = c->right, u = c->up, f = c->fwd, p = c->pos;
    float hw = c->half_w > 1e-8f ? c->half_w : 1e-8f, hh = c->half_h > 1e-8f ? c->half_h : 1e-8f;
#define M(row, col) m[(col) * 4 + (row)]
    if (c->ortho) {
        const float far = 4000.0f;
        M(0, 0) = r.x / hw, M(0, 1) = r.y / hw, M(0, 2) = r.z / hw, M(0, 3) = -v3_dot(r, p) / hw - c->off_x / hw + jxn;
        M(1, 0) = -u.x / hh, M(1, 1) = -u.y / hh, M(1, 2) = -u.z / hh, M(1, 3) = v3_dot(u, p) / hh + c->off_y / hh + jyn;
        M(2, 0) = -f.x / far, M(2, 1) = -f.y / far, M(2, 2) = -f.z / far, M(2, 3) = 1.0f + v3_dot(f, p) / far;
        M(3, 3) = 1.0f;
    } else {
        // the shift (camera.h: a pixel maps to sx * half_w + off_x): x_ndc = (r.v / f.v - off_x) / hw
        float ox = c->off_x / hw, oy = c->off_y / hh;
        M(0, 0) = r.x / hw + (jxn - ox) * f.x, M(0, 1) = r.y / hw + (jxn - ox) * f.y, M(0, 2) = r.z / hw + (jxn - ox) * f.z;
        M(0, 3) = -v3_dot(r, p) / hw - (jxn - ox) * v3_dot(f, p);
        M(1, 0) = -u.x / hh + (jyn + oy) * f.x, M(1, 1) = -u.y / hh + (jyn + oy) * f.y, M(1, 2) = -u.z / hh + (jyn + oy) * f.z;
        M(1, 3) = v3_dot(u, p) / hh - (jyn + oy) * v3_dot(f, p);
        M(2, 3) = near;
        M(3, 0) = f.x, M(3, 1) = f.y, M(3, 2) = f.z, M(3, 3) = -v3_dot(f, p);
    }
#undef M
}

// The same projection split (view_proj = view_to_clip * world_to_view), without jitter: view space looks down -Z with
// Y up (the upscalers' convention); clip has Vulkan's Y down and reverse Z.
static void view_matrices(const RenderCamera* c, float near, float* view, float* proj) {
    memset(view, 0, sizeof(float) * 16);
    memset(proj, 0, sizeof(float) * 16);
    vec3 r = c->right, u = c->up, f = c->fwd, p = c->pos;
#define M(m, row, col) m[(col) * 4 + (row)]
    M(view, 0, 0) = r.x, M(view, 0, 1) = r.y, M(view, 0, 2) = r.z, M(view, 0, 3) = -v3_dot(r, p);
    M(view, 1, 0) = u.x, M(view, 1, 1) = u.y, M(view, 1, 2) = u.z, M(view, 1, 3) = -v3_dot(u, p);
    M(view, 2, 0) = -f.x, M(view, 2, 1) = -f.y, M(view, 2, 2) = -f.z, M(view, 2, 3) = v3_dot(f, p);
    M(view, 3, 3) = 1.0f;
    float hw = c->half_w > 1e-8f ? c->half_w : 1e-8f, hh = c->half_h > 1e-8f ? c->half_h : 1e-8f;
    if (c->ortho) {
        const float far = 4000.0f;
        M(proj, 0, 0) = 1.0f / hw, M(proj, 1, 1) = -1.0f / hh;
        M(proj, 2, 2) = 1.0f / far, M(proj, 2, 3) = 1.0f, M(proj, 3, 3) = 1.0f;
    } else {
        M(proj, 0, 0) = 1.0f / hw, M(proj, 1, 1) = -1.0f / hh;
        M(proj, 2, 3) = near, M(proj, 3, 2) = -1.0f;
    }
#undef M
}

static float halton(int i, int b) {
    float f = 1.0f, r = 0.0f;
    while (i > 0) {
        f /= (float)b;
        r += f * (float)(i % b);
        i /= b;
    }
    return r;
}

static bool camera_equal(const RenderCamera* a, const RenderCamera* b) { return memcmp(a, b, sizeof *a) == 0; }

// The view jumped (another camera, a view key, a lens change): turned over 20 degrees, a field of view 10% different, or
// the projection changed. An upscaler's history is dropped then.
static bool camera_cut(const RenderCamera* a, const RenderCamera* b) {
    float c = a->fwd.x * b->fwd.x + a->fwd.y * b->fwd.y + a->fwd.z * b->fwd.z;
    return c < 0.94f || a->ortho != b->ortho || fabsf(a->half_h - b->half_h) > 0.1f * fmaxf(a->half_h, b->half_h);
}

// The spike clamp of DLSS RR's signals (rt_filter.comp's unspike): standard deviations over their history's mean.
// MegaLights' temporal reuse: a reservoir keeps at most this many times the candidates of a frame (0.25: 20). Long
// histories kept the same light sample for dozens of frames in neighboring pixels: correlated blotches, brighter than
// the converged image, that the TSR and DLSS turned into white dots (relatório 13/11, the subway scene: TSR 58% 150 hot
// pixels a frame -> 10)
#define RT_ML_HISTORY 4
#define RT_RR_DIR_FRAMES 4.0f
#define RT_RR_SPIKE (getenv("TLENDER_RT_RR_SPIKE") ? (float)atof(getenv("TLENDER_RT_RR_SPIKE")) : 1.5f)

void rt_dispatch(VkCommandBuffer cmd, RtDev* r, VkPipeline p, const RtPush* pc, uint32_t gx, uint32_t gy) {
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, p);
    vkCmdPushConstants(cmd, r->layout, VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                       0, sizeof *pc, pc);
    vkCmdDispatch(cmd, gx ? gx : 1, gy ? gy : 1, 1);
}

static void stamp(VkCommandBuffer cmd, RtView* v, int slot, int k) {
    if (v->qp) vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, v->qp, (uint32_t)(slot * RT_TS + k));
}

RtPush rt_push_of(int a0, int a1, int a2) {
    RtPush p;
    memset(&p, 0, sizeof p);
    p.a[0] = a0;
    p.a[1] = a1;
    p.a[2] = a2;
    p.a[3] = (int32_t)CACHE_ENTRIES;
    return p;
}

static void hiz_build(VkCommandBuffer cmd, RtView* v) {
    RtDev* r = v->dev;
    for (int lv = 0; lv < v->hiz.levels; lv++) {
        int w = v->w >> lv, h = v->h >> lv;
        if (w < 1) w = 1;
        if (h < 1) h = 1;
        RtPush pc = rt_push_of(lv, 0, 0);
        rt_dispatch(cmd, r, r->hiz, &pc, (uint32_t)(w + 7) / 8, (uint32_t)(h + 7) / 8);
        rt_barrier_all(cmd);
    }
}

static void draw_vis(VkCommandBuffer cmd, RtView* v, bool clear, int iw, int ih, uint32_t list_base, VkDeviceSize cmd_offset) {
    RtDev* r = v->dev;
    VkClearValue cv[2];
    memset(cv, 0, sizeof cv);
    VkRenderPassBeginInfo rb = { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
    rb.renderPass = clear ? r->rp_clear : r->rp_load;
    rb.framebuffer = v->fb;
    rb.renderArea.extent = (VkExtent2D){ (uint32_t)iw, (uint32_t)ih };
    rb.clearValueCount = 2;
    rb.pClearValues = cv;
    vkCmdBeginRenderPass(cmd, &rb, VK_SUBPASS_CONTENTS_INLINE);
    VkViewport vp = { 0.0f, 0.0f, (float)iw, (float)ih, 0.0f, 1.0f };
    VkRect2D sc = { { 0, 0 }, { (uint32_t)iw, (uint32_t)ih } };
    vkCmdSetViewport(cmd, 0, 1, &vp);
    vkCmdSetScissor(cmd, 0, 1, &sc);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->vis);
    RtPush pc = rt_push_of((int)list_base, 0, 0);
    vkCmdPushConstants(cmd, r->layout, VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                       0, sizeof pc, &pc);
    vkCmdDrawIndirect(cmd, v->cull.buf, cmd_offset, 1, sizeof(VkDrawIndirectCommand));
    vkCmdEndRenderPass(cmd);
}

float rt_auto_scale_step(float s, double gpu_ms) {
    // toward ~5 ms of GPU (about 200 FPS), the TSR rebuilding the rest. The cost follows the pixels shaded (the area is
    // s^2): far over it, one step to the scale that fits (relatório #88: walking up to a face the 12% steps took ~2.5 s
    // at 30 FPS to get there)
    if (gpu_ms > 7.5) s *= fmaxf(0.6f, fminf(0.88f, sqrtf(5.0f / (float)gpu_ms)));
    else if (gpu_ms < 4.0) s = fmaxf(s * 1.06f, s + 1.0f / 16.0f); // at least a sixteenth: 6% of 0.5 rounded back to 0.5,
                                                                    // and the view stayed at half size for good
    s = s < 0.5f ? 0.5f : s > 1.0f ? 1.0f : s;
    return roundf(s * 16.0f) / 16.0f;
}

float rt_auto_scale_next(float s, double gpu_ms, double still_s) {
    if (still_s > 0.3) return 1.0f; // still for a moment (the pauses between the mouse's moves of an orbit don't count)
    if (still_s > 0.0) return s;     // just stopped: as it is
    return gpu_ms > 0.0 ? rt_auto_scale_step(s, gpu_ms) : s;
}

bool rt_view_frame(RtView* v, const RtFrameParams* fp) {
    if (!v->has_scene) return false;
    RtDev* r = v->dev;
    GpuDevice* d = v->d;
    const RenderCamera* cam = &fp->cam;
    int ow = cam->width > 1 ? cam->width : 1, oh = cam->height > 1 ? cam->height : 1;
    bool compiling = false;
    int mlm = getenv("TLENDER_RT_ML") ? atoi(getenv("TLENDER_RT_ML")) : fp->set.megalights; // (tests: 0 off, 2 always)
    bool ml = false;
    VkPipeline shade = shade_for(v, &compiling, fp->final, mlm == 2 || (mlm == 1 && v->active_lamps >= 9), &ml);
    v->st.compiling = compiling;
    v->st.fallback = v->fallback;
    if (!shade) return false;
    if (!ensure_images(v, ow, oh) || !ensure_lut(v, &fp->view)) return false;
    int slot = (int)(v->frame & 1);
    double tf0 = tl_time_seconds();
    if (v->inflight[slot]) {
        vkWaitForFences(d->device, 1, &v->fence[slot], VK_TRUE, UINT64_MAX);
        v->inflight[slot] = false;
        if (v->qp && (v->qp_valid & (1u << slot))) {
            uint64_t ts[RT_TS];
            if (vkGetQueryPoolResults(d->device, v->qp, (uint32_t)slot * RT_TS, RT_TS, sizeof ts, ts, sizeof ts[0],
                                      VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
                v->st.gpu_ms = (double)(ts[RT_TS - 1] - ts[0]) * d->timestamp_ns * 1e-6;
                for (int k = 0; k < RT_TS - 1; k++) v->st.pass_ms[k] = (double)(ts[k + 1] - ts[k]) * d->timestamp_ns * 1e-6;
            }
        }
        if (v->counts.map) { // the visibility's counters of that frame (rt_cull.comp)
            const uint32_t* w = (const uint32_t*)v->counts.map + slot * 16;
            v->st.drawn_clusters = w[1] + w[5];
            v->st.drawn_triangles = w[8];
        }
    }
    double tf1 = tl_time_seconds();
    rt_collect_dead(v);
    rt_vt_frame_done(v, slot); // the tiles the finished frame missed
    if (!v->sets_written) write_sets(v);
    int p = (int)(v->frame & 1);

    // shading resolution: given, or automatic toward ~5 ms of GPU per frame (the viewport keeps ~200 FPS)
    int iw = fp->internal_w > 0 ? fp->internal_w : ow, ih = fp->internal_h > 0 ? fp->internal_h : oh;
    if (fp->internal_w < 0) { // automatic
        double now = tl_time_seconds();
        // a still view (camera and scene) climbs to the full resolution: nothing moves, so the frame rate matters less
        // than the sharpness (below it the TSR stretches the image and a heavy scene stayed blurred at half size for
        // good without DLSS); moving again, the GPU time brings it down in one step
        bool at_rest = v->have_prev && camera_equal(&v->prev_cam, cam) && !rt_scene_changing(v);
        if (!at_rest) v->rest_t = now;
        if (at_rest || now - v->auto_t > 0.25) {
            float s = rt_auto_scale_next(v->auto_scale, v->st.gpu_ms, at_rest ? fmax(now - v->rest_t, 1e-6) : 0.0);
            if (s != v->auto_scale) v->auto_t = now;
            v->auto_scale = s;
        }
        iw = (int)((float)ow * v->auto_scale + 0.5f);
        ih = (int)((float)oh * v->auto_scale + 0.5f);
    }
    if (iw > ow) iw = ow;
    if (ih > oh) ih = oh;
    if (iw < 1) iw = 1;
    if (ih < 1) ih = 1;
    v->st.internal_w = iw;
    v->st.internal_h = ih;

    // the camera: still frames accumulate
    // a new shading resolution (the automatic one follows the GPU time) keeps the histories: every pass reads last
    // frame's images in its own pixels (F.lights2.yz; 0.10: the reset there flashed the noisy first frame)
    // an animation's next frame with the temporal denoise (keep_history): no reset after the warm-up, the histories go on
    // from the last frame's (reprojected), unless the camera cut
    bool cut = v->have_prev && camera_cut(&v->prev_cam, cam);
    bool reset = !v->have_prev || (fp->final && fp->warmup > 0 && v->scene_frames == fp->warmup && !fp->keep_history) ||
                 (fp->final && fp->keep_history && v->scene_frames == 0 && cut);
    bool changing = rt_scene_changing(v); // moving objects and lights keep the histories short (no ghosts)
    bool still = v->have_prev && camera_equal(&v->prev_cam, cam) && !reset && !changing;
    v->static_frames = still ? v->static_frames + 1 : 0;
    if (fp->final && v->scene_frames == 0) v->static_frames = 0;
    v->since_change = changing || reset ? 0 : v->since_change < 1000 ? v->since_change + 1 : 1000;
    int jitter_index = fp->final ? (v->scene_frames >= fp->warmup ? v->scene_frames - fp->warmup : v->scene_frames) : (int)(v->frame % 16);
    float jx = halton(jitter_index + 1, 2) - 0.5f, jy = halton(jitter_index + 1, 3) - 0.5f;
    const float near = 0.01f;
    RtFrameUbo u;
    memset(&u, 0, sizeof u);
    view_proj(cam, iw, ih, jx, jy, near, u.vp);
    view_proj(cam, iw, ih, 0.0f, 0.0f, near, u.vp_nj);
    memcpy(u.prev_vp_nj, v->have_prev ? v->prev_vp : u.vp_nj, sizeof u.prev_vp_nj);
    u.cam_pos[0] = cam->pos.x, u.cam_pos[1] = cam->pos.y, u.cam_pos[2] = cam->pos.z, u.cam_pos[3] = cam->ortho ? 1.0f : 0.0f;
    u.cam_fwd[0] = cam->fwd.x, u.cam_fwd[1] = cam->fwd.y, u.cam_fwd[2] = cam->fwd.z, u.cam_fwd[3] = cam->half_w;
    u.cam_right[0] = cam->right.x, u.cam_right[1] = cam->right.y, u.cam_right[2] = cam->right.z, u.cam_right[3] = cam->half_h;
    u.cam_up[0] = cam->up.x, u.cam_up[1] = cam->up.y, u.cam_up[2] = cam->up.z, u.cam_up[3] = near;
    const RenderCamera* pc = v->have_prev ? &v->prev_cam : cam;
    u.prev_pos[0] = pc->pos.x, u.prev_pos[1] = pc->pos.y, u.prev_pos[2] = pc->pos.z, u.prev_pos[3] = pc->ortho ? 1.0f : 0.0f;
    u.prev_fwd[0] = pc->fwd.x, u.prev_fwd[1] = pc->fwd.y, u.prev_fwd[2] = pc->fwd.z;
    u.res[0] = iw, u.res[1] = ih, u.res[2] = ow, u.res[3] = oh;
    const RtSettings* set = &fp->set;
    // Screen traces only while the view changes: still (and in F12) the image is the average of every frame so far,
    // and reading it back fed its early dark frames into the GI (the closed room came out 3.7% dark); the cache, which
    // converges then, does the job.
    int flags =(set->gi ? RTF_GI : 0) | (set->shadows ? RTF_SHADOWS : 0) | (set->denoise ? RTF_DENOISE : 0) |
                (set->bloom ? RTF_BLOOM : 0) | (set->auto_exposure ? RTF_AUTO_EXPOSURE : 0) | RTF_REFLECTIONS |
                ((set->indirect_full || (fp->final && !fp->final_blocks)) ? RTF_INDIRECT_FULL : 0) | (reset ? RTF_RESET : 0) |
                (v->static_frames > 0 || fp->final ? RTF_STATIC : 0) |
                (fp->final && v->scene_frames < fp->warmup ? RTF_WARMUP : 0) | (v->lights_changed ? RTF_LIGHTS_CHANGED : 0) |
                (set->screen_traces && !(v->static_frames > 0 || fp->final) ? RTF_SCREEN_TRACES : 0) | (v->vt ? RTF_VT : 0) |
                (fp->scene && fp->scene->render.film_transparent ? RTF_FILM_TRANSPARENT : 0);
    // a ray reconstruction (DLSS RR) takes the noisy light instead of the engine's filters; when it declined the last
    // frames (its feature being made, or it failed), the engine's denoiser runs for the TSR in its place. 0.11: its
    // guides are the true albedos (the shading writes them), its signals lose their spikes first (rt_filter.comp's
    // unspike, against the temporal pass's histories)
    bool raw = v->up_fn && v->up_raw && v->up_misses < 2;
    bool rr_fix = raw && !getenv("TLENDER_RT_RR_OLD"); // (tests: the 0.10 inputs, to compare)
    // 0.26: RR's direct light is its temporal history over RT_RR_DIR_FRAMES frames, not this frame's ReSTIR sample: the raw
    // MegaLights signal (one light sample per pixel, reused in time and space) blinked under RR as white dots (the user's
    // subway scene: 264 blinking pixels a frame -> 21). TLENDER_RT_RR_DIR_FRAMES=0: the raw signal (0.25)
    // Only with MegaLights: with every lamp sampled each frame (few lights) the raw signal is what RR handles best (the demo
    // scene: blinking 293 raw, 635 from the history)
    float rr_dir_frames = getenv("TLENDER_RT_RR_DIR_FRAMES") ? (float)atof(getenv("TLENDER_RT_RR_DIR_FRAMES")) : RT_RR_DIR_FRAMES;
    if (!ml) rr_dir_frames = 0.0f;
    // and filtered by the direct light's two a-trous steps too: the ReSTIR estimate is correlated noise (blotches) RR resolves
    // into dots, the engine's own wavelet knows it (the subway scene, RR moving: 530 hot pixels a frame -> 51; still 70 -> 16,
    // blinking 22 -> 0). TLENDER_RT_RR_DIR_ATROUS=0: without (only the short history)
    bool rr_dir_atrous = ml && rr_dir_frames > 0.0f && set->denoise &&
                         !(getenv("TLENDER_RT_RR_DIR_ATROUS") && atoi(getenv("TLENDER_RT_RR_DIR_ATROUS")) == 0);
    // and its indirect light is traced per pixel: one path per 2x2 block (the engine's own reconstruction spreads it) is a
    // structured noise RR resolved into dots (hot pixels per frame 570 -> 222 on the demo scene, rt_final.c)
    if (rr_fix) flags |= RTF_RR_GUIDES | (getenv("TLENDER_RT_RR_BLOCKS") ? 0 : RTF_INDIRECT_FULL);
    if (ml) flags |= RTF_MEGALIGHTS;
    if (fp->accumulate) flags |= RTF_ACCUM;
    // (the plain mean has no reprojection: it starts again where the reset was, after the warm-up)
    if (fp->accumulate && fp->keep_history && v->scene_frames == fp->warmup) flags |= RTF_ACCUM_RESTART;
    if (!changing && !v->lights_changed && v->since_change >= 16 && !fp->final) flags |= RTF_CAMERA_ONLY;
    v->st.megalights = ml;
    int hist = fp->final ? (set->final_frames > 1 ? set->final_frames : 2) : v->static_frames > 0 ? 256 : 32;
    // the first frame of an animation's next frame (temporal): the last frame's histories weigh at most hist_cap frames
    // (the counts grow again from there: rt_tsr.comp, rt_filter.comp)
    if (fp->final && fp->keep_history && fp->hist_cap > 0 && v->scene_frames == 0 && hist > fp->hist_cap) hist = fp->hist_cap;
    u.frame[0] = (int32_t)v->frame, u.frame[1] = flags, u.frame[2] = hist;
    u.frame[3] = set->spec_bounces > 0 ? set->spec_bounces : 1;
    u.jitter[0] = jx, u.jitter[1] = jy;
    u.jitter[2] = v->have_prev ? v->prev_jx : jx, u.jitter[3] = v->have_prev ? v->prev_jy : jy;
    u.p0[0] = set->cache_cell > 1.0f ? set->cache_cell : 1.0f;
    u.p0[1] = exp2f(fp->view.exposure);
    u.p0[2] = set->bloom_intensity;
    u.p0[3] = (v->static_frames > 0 || fp->final) ? 0.0f : 0.1f;
    u.p1[0] = set->trace_roughness;
    u.p1[1] = set->exposure_speed;
    const char* dbg = getenv("TLENDER_RT_DEBUG");
    u.p1[3] = dbg ? (float)atoi(dbg) : 0.0f;
    u.lights[0] = v->active_lamps;
    u.lights[1] = set->ml_candidates > 0 ? set->ml_candidates : 8;
    u.lights[2] = getenv("TLENDER_RT_ML_NB") ? atoi(getenv("TLENDER_RT_ML_NB")) : 2; // spatial neighbors reused (MegaLights)
    u.lights[3] = v->lgrid_dim;
    u.lights2[0] = v->c.lamp_end;
    u.lights2[1] = v->have_prev ? v->prev_iw : iw; // last frame's shading resolution: its images are read in its pixels
    u.lights2[2] = v->have_prev ? v->prev_ih : ih;
    // MegaLights' history: at most RT_ML_HISTORY x the candidates (0.25: 20; TLENDER_RT_ML_CAP=20 measures it)
    u.lights2[3] = getenv("TLENDER_RT_ML_CAP") ? atoi(getenv("TLENDER_RT_ML_CAP")) : RT_ML_HISTORY;
    u.cam_off[0] = cam->off_x, u.cam_off[1] = cam->off_y; // the shift, a lens sample (rt_job_step), a window of the camera
    FogSettings fog_set; // the scene's fog or the World's volume as one (render_fog.h)
    if (fp->scene && rt_fog_settings(fp->scene, &fog_set)) { // the fog on the lights' shadow rays (rt_shade.comp), centered like the froxels'
        float fr[KFOG_SIZE];
        render_fog_record_settings(&fog_set, cam->pos, 0.0f, fr);
        u.fog_a[0] = fr[KFOG_DENSITY], u.fog_a[1] = fr[KFOG_HEIGHT], u.fog_a[2] = fr[KFOG_FALLOFF], u.fog_a[3] = fr[KFOG_START];
        u.fog_b[0] = fr[KFOG_DISTANCE], u.fog_b[1] = fr[KFOG_CENTER], u.fog_b[2] = fr[KFOG_CENTER + 1], u.fog_b[3] = fr[KFOG_CENTER + 2];
        u.fog_c[0] = fr[KFOG_ALBEDO], u.fog_c[1] = fr[KFOG_ALBEDO + 1], u.fog_c[2] = fr[KFOG_ALBEDO + 2], u.fog_c[3] = fr[KFOG_ANISO];
    }
    // the cluster LOD cut (rt_cull.comp): its threshold in pixels of the shading resolution
    u.lod[0] = (float)ih / (2.0f * (cam->half_h > 1e-6f ? cam->half_h : 1e-6f));
    u.lod[1] = set->nanite_error > 0.05f ? set->nanite_error : 0.05f;
    u.lod[2] = set->nanite && !getenv("TLENDER_RT_LOD_OFF") ? 1.0f : 0.0f;
    u.view[0] = fp->view_mode;
    u.view[1] = (int32_t)(v->c.nlod ? v->c.lod_first : v->c.tri_cap);
    u.view[2] = (int32_t)v->nclusters;
    u.view[3] = (int32_t)(v->c.nlod ? v->c.lod_first + v->c.nlod : 0);
    u.grid[0] = v->lgrid_org[0], u.grid[1] = v->lgrid_org[1], u.grid[2] = v->lgrid_org[2], u.grid[3] = v->lgrid_cell;
    rt_vt_ubo(v, u.vt);
    u.p2[0] = fp->final ? 0.0f : 0.15f; // least history weight of moving pixels
    u.p2[1] = 0.03f;                    // disocclusion: relative depth tolerance
    u.p2[2] = 0.02f;                    // screen traces: thickness of a depth sample (relative)
    u.p2[3] = getenv("TLENDER_RT_NO_OBJECT_MOTION") ? 1.0f : 0.0f; // tests: the camera's motion only (the old engine)
    float kd[KD_SIZE];
    memcpy(kd, v->kd, sizeof kd);
    RenderCamera kc = *cam;
    kc.width = iw;
    kc.height = ih;
    render_pack_camera(kd, &kc);

    VkCommandBuffer cmd = v->cmd[slot];
    vkResetCommandBuffer(cmd, 0);
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &bi);
    if (v->qp) {
        vkCmdResetQueryPool(cmd, v->qp, (uint32_t)slot * RT_TS, RT_TS);
        vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, v->qp, (uint32_t)slot * RT_TS);
    }
    rt_barrier_all(cmd); // last frame's commands (and the UI sampling the display image) before anything here
    if (v->ldr_shader_read)
        image_layout(cmd, v->ldr.img, VK_IMAGE_ASPECT_COLOR_BIT, 1, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                     VK_IMAGE_LAYOUT_GENERAL);
    vkCmdUpdateBuffer(cmd, v->ubo.buf, 0, sizeof u, &u);
    vkCmdUpdateBuffer(cmd, v->kf.buf, sizeof(float) * KD_OFFSET, sizeof kd, kd);
    uint32_t draw_cmds[16] = { 3u * RT_CLUSTER_TRIS, 0, 0, 0, 3u * RT_CLUSTER_TRIS, 0, 0, 0 }; // [8]: triangles drawn (rt_cull.comp)
    vkCmdUpdateBuffer(cmd, v->cull.buf, 0, sizeof draw_cmds, draw_cmds);
    rt_barrier_all(cmd);
    rt_scene_record(cmd, v, slot); // moved, deformed, added objects and lights (before the culling reads the clusters)
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, r->layout, 0, 1, &v->set[p], 0, NULL);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->layout, 0, 1, &v->set[p], 0, NULL);

    // visibility: last frame's clusters, the HZB, the rest that it doesn't hide, the bits for the next frame
    if (fp->view_mode == RT_VIEW_OVERDRAW) { // the overdraw view counts this frame's fragments (rt_vis.frag)
        VkClearColorValue zero = { { 0 } };
        VkImageSubresourceRange rr = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        vkCmdClearColorImage(cmd, v->over.img, VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &rr);
        rt_barrier_all(cmd);
    }
    uint32_t n = v->nclusters, cg = (n + 63) / 64;
    RtPush cp = rt_push_of(1, (int)n, 0);
    rt_dispatch(cmd, r, r->cull, &cp, cg, 1);
    rt_barrier_all(cmd);
    draw_vis(cmd, v, true, iw, ih, 0, 0);
    rt_barrier_all(cmd);
    hiz_build(cmd, v);
    cp = rt_push_of(2, (int)n, 0);
    rt_dispatch(cmd, r, r->cull, &cp, cg, 1);
    rt_barrier_all(cmd);
    draw_vis(cmd, v, false, iw, ih, n, 16);
    rt_barrier_all(cmd);
    hiz_build(cmd, v);
    cp = rt_push_of(3, (int)n, 0);
    rt_dispatch(cmd, r, r->cull, &cp, cg, 1);
    rt_barrier_all(cmd);
    if (v->counts.buf) { // what was drawn (the stats read it when the frame is done)
        VkBufferCopy rg = { 0, (VkDeviceSize)slot * 64, 64 };
        vkCmdCopyBuffer(cmd, v->cull.buf, v->counts.buf, 1, &rg);
    }
    stamp(cmd, v, slot, 1);

    // shading, the radiance cache, the denoiser, the TSR, the post
    uint32_t gx = (uint32_t)(iw + 7) / 8, gy = (uint32_t)(ih + 7) / 8;
    RtPush sp = rt_push_of(0, 0, 0);
    if (v->scene_new) {
        RtPush cr = rt_push_of(1, 0, 0);
        rt_dispatch(cmd, r, r->cache, &cr, CACHE_ENTRIES / 64, 1);
        rt_barrier_all(cmd);
        v->scene_new = false;
    }
    rt_dispatch(cmd, r, shade, &sp, gx, gy);
    rt_barrier_all(cmd);
    if (!(flags & RTF_INDIRECT_FULL) && set->gi) { // the indirect paths of the 2x2 blocks, one thread each
        RtPush bp = rt_push_of(1, 0, 0);
        uint32_t bx = (uint32_t)(iw + 1) / 2, by = (uint32_t)(ih + 1) / 2;
        rt_dispatch(cmd, r, shade, &bp, (bx + 7) / 8, (by + 7) / 8);
        rt_barrier_all(cmd);
    }
    stamp(cmd, v, slot, 2);
    rt_vt_record_feedback(cmd, v, slot); // the tiles the shading missed go back to the host
    // the cache: right after objects or lights changed (and the frames before it gave other light), its cells
    // catch up fast for a few frames, then average slowly again
    RtPush cr = rt_push_of(0, !fp->final && v->since_change < 12 ? 1 : 0, 0);
    rt_dispatch(cmd, r, r->cache, &cr, CACHE_ENTRIES / 64, 1);
    RtPush fpush = rt_push_of(0, 0, 0); // reconstruct
    rt_dispatch(cmd, r, r->filter, &fpush, gx, gy);
    rt_barrier_all(cmd);
    fpush = rt_push_of(1, fp->final ? 1000 : v->since_change, 0); // temporal (frames since the scene changed)
    if (rr_fix && rr_dir_frames > 0.0f) fpush.b[2] = rr_dir_frames; // the direct light's history RR is given: short
    if (!raw || rr_fix) rt_dispatch(cmd, r, r->filter, &fpush, gx, gy); // (RR: its histories hold the raw signals' spikes)
    rt_barrier_all(cmd);
    if (rr_fix && rr_dir_atrous) { // DLSS RR with MegaLights: the direct light's two a-trous steps too (tmp6 for tmp5)
        for (int i = 0; i < 2; i++) {
            fpush = rt_push_of(2 | ((i & 1) << 8), 1 << i, 2);
            fpush.b[3] = 1.0f;
            rt_dispatch(cmd, r, r->filter, &fpush, gx, gy);
            rt_barrier_all(cmd);
        }
    }
    if (set->denoise && !raw) {
        for (int i = 0; i < 4; i++) { // diffuse: 4 steps (1, 2, 4, 8), specular: 2 (1, 2)
            fpush = rt_push_of(2 | ((i & 1) << 8), 1 << i, 0);
            rt_dispatch(cmd, r, r->filter, &fpush, gx, gy);
            if (i < 2) { // specular indirect and direct light: 2 steps (1, 2)
                fpush = rt_push_of(2 | ((i & 1) << 8), 1 << i, 1);
                rt_dispatch(cmd, r, r->filter, &fpush, gx, gy);
                fpush = rt_push_of(2 | ((i & 1) << 8), 1 << i, 2);
                rt_dispatch(cmd, r, r->filter, &fpush, gx, gy);
            }
            rt_barrier_all(cmd);
        }
    }
    fpush = rt_push_of(3, raw ? 1 : 0, 0); // composite (raw: the unfiltered signals)
    if (rr_fix) fpush.b[0] = RT_RR_SPIKE, fpush.b[1] = 0.02f; // the signals' spikes held under their histories, RR's normal guide (tmp3)
    if (rr_fix && rr_dir_frames > 0.0f) fpush.b[2] = 1.0f; // RR given the direct light's short history (above)
    rt_dispatch(cmd, r, r->filter, &fpush, gx, gy);
    rt_barrier_all(cmd);
    rt_vol_record_pre(cmd, v, fp, p, iw, ih, ow, oh); // volume objects, the fog's froxels, the depth of field (rt_vol.c)
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, r->layout, 0, 1, &v->set[p], 0, NULL);
    stamp(cmd, v, slot, 3);
    bool upscaled = false;
    if (v->up_fn) { // DLSS and the like (rt_engine.h): the frame's inputs, the output the post pass reads
        RtUpscaleInputs ui;
        memset(&ui, 0, sizeof ui);
        ui.cmd = cmd;
        ui.color = v->color.img, ui.color_view = v->color.view;
        ui.depth = v->gbz[p].img, ui.depth_view = v->gbz[p].view;
        ui.motion = v->motion.img, ui.motion_view = v->motion.view;
        ui.albedo = v->albd.img, ui.albedo_view = v->albd.view;
        ui.albedo_spec = v->albs.img, ui.albedo_spec_view = v->albs.view;
        ui.hw_depth = v->depth.img, ui.hw_depth_view = v->depth.view;
        view_matrices(cam, near, ui.world_to_view, ui.view_to_clip);
        ui.raw = raw;
        ui.normal = v->gbn[p].img, ui.normal_view = v->gbn[p].view;
        if (rr_fix) { // the guides the shading and the composite wrote for it
            ui.albedo = v->tmp[1].img, ui.albedo_view = v->tmp[1].view;
            ui.albedo_spec = v->tmp[5].img, ui.albedo_spec_view = v->tmp[5].view;
            ui.normal = v->tmp[3].img, ui.normal_view = v->tmp[3].view;
            if (!getenv("TLENDER_RT_RR_NO_HITDIST")) { // the hit distances (0.26; the variable: without, to compare)
                ui.hit_diffuse = v->hitd.img, ui.hit_diffuse_view = v->hitd.view;
                ui.hit_specular = v->hits.img, ui.hit_specular_view = v->hits.view;
            }
        }
        ui.output = v->tsr[p].img, ui.output_view = v->tsr[p].view;
        ui.iw = iw, ui.ih = ih, ui.ow = ow, ui.oh = oh;
        ui.img_w = v->w, ui.img_h = v->h;
        ui.jitter_x = jx, ui.jitter_y = jy;
        ui.reset = reset || cut; // a cut (the camera jumped): no history to blend (DLSS dragged the old view along)
        ui.still = still;
        upscaled = v->up_fn(v->up_user, &ui);
        v->up_misses = upscaled ? 0 : v->up_misses < 1000 ? v->up_misses + 1 : 1000;
        rt_barrier_all(cmd);
        // DLSS records its own pipelines and descriptor sets into this command buffer (to evaluate, and to create its
        // feature): the engine's set goes back before the TSR and the post pass (without it they read NGX's bindings,
        // and the image came out black)
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, r->layout, 0, 1, &v->set[p], 0, NULL);
    }
    if (!upscaled) {
        RtPush tp = rt_push_of(0, 0, 0);
        rt_dispatch(cmd, r, r->tsr, &tp, (uint32_t)(ow + 7) / 8, (uint32_t)(oh + 7) / 8);
        rt_barrier_all(cmd);
    }
    rt_vol_record_mb(cmd, v, fp, p, iw, ih, ow, oh); // the motion blur into the displayed image (the history stays sharp)
    stamp(cmd, v, slot, 4);
    if (set->auto_exposure) {
        RtPush ep = rt_push_of(0, 0, 0);
        rt_dispatch(cmd, r, r->post, &ep, 1, 1);
        rt_barrier_all(cmd);
    }
    if (set->bloom && set->bloom_intensity > 0.0f) {
        for (int m = 0; m < RT_BLOOM_MIPS; m++) {
            int bw = v->bloom.w >> m, bh = v->bloom.h >> m;
            RtPush bp = rt_push_of(1, m, 0);
            rt_dispatch(cmd, r, r->post, &bp, (uint32_t)((bw > 1 ? bw : 1) + 7) / 8, (uint32_t)((bh > 1 ? bh : 1) + 7) / 8);
            rt_barrier_all(cmd);
        }
        for (int m = RT_BLOOM_MIPS - 2; m >= 0; m--) {
            int bw = v->bloom.w >> m, bh = v->bloom.h >> m;
            RtPush bp = rt_push_of(2, m, 0);
            rt_dispatch(cmd, r, r->post, &bp, (uint32_t)((bw > 1 ? bw : 1) + 7) / 8, (uint32_t)((bh > 1 ? bh : 1) + 7) / 8);
            rt_barrier_all(cmd);
        }
    }
    RtPush op = rt_push_of(3, 0, 0);
    rt_dispatch(cmd, r, r->post, &op, (uint32_t)(ow + 7) / 8, (uint32_t)(oh + 7) / 8);
    rt_vol_record_post(cmd, v, p);
    if (fp->view_mode >= RT_VIEW_NANITE_CLUSTERS && fp->view_mode <= RT_VIEW_OVERDRAW) { // a view mode over the image
        rt_barrier_all(cmd);
        RtPush dp = rt_push_of(0, 0, 0);
        rt_dispatch(cmd, r, r->debug, &dp, (uint32_t)(ow + 7) / 8, (uint32_t)(oh + 7) / 8);
    }
    image_layout(cmd, v->ldr.img, VK_IMAGE_ASPECT_COLOR_BIT, 1, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    stamp(cmd, v, slot, 5);
    vkEndCommandBuffer(cmd);
    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    vkResetFences(d->device, 1, &v->fence[slot]);
    if (vkQueueSubmit(d->queue, 1, &si, v->fence[slot]) != VK_SUCCESS) return false;
    if (getenv("TLENDER_RT_FRAME_PROFILE"))
        printf("  [rt_view_frame: espera %.2f ms, gravar e enviar %.2f ms]\n", (tf1 - tf0) * 1e3, (tl_time_seconds() - tf1) * 1e3);
    v->inflight[slot] = true;
    if (v->qp) v->qp_valid |= 1u << slot;
    v->ldr_shader_read = true;
    memcpy(v->prev_vp, u.vp_nj, sizeof v->prev_vp);
    v->prev_cam = *cam;
    v->have_prev = true;
    v->prev_iw = iw;
    v->prev_jx = jx;
    v->prev_jy = jy;
    v->prev_ih = ih;
    v->frame++;
    v->scene_frames++;
    v->st.frames = v->scene_frames;
    v->lights_changed = false;
    return true;
}

void rt_view_set_upscaler(RtView* v, RtUpscaleFn fn, void* user, bool replaces_denoiser) {
    if (fn != v->up_fn || user != v->up_user) {
        v->have_prev = false; // the output's history is the other upscaler's: every history starts again
        v->up_misses = 0;
    }
    v->up_fn = fn;
    v->up_user = user;
    v->up_raw = fn && replaces_denoiser;
}

VkImageView rt_view_output(const RtView* v, int* w, int* h, uint32_t* serial) {
    if (w) *w = v->w;
    if (h) *h = v->h;
    if (serial) *serial = v->serial;
    return v->ldr_shader_read ? v->ldr.view : VK_NULL_HANDLE;
}

// Copies an output image (GENERAL or SHADER_READ_ONLY) to the readback buffer, after this view's frames.
static bool read_image(RtView* v, RtImage* im, VkImageLayout layout, size_t texel) {
    if (!im->img) return false;
    rt_view_wait(v);
    GpuDevice* d = v->d;
    VkCommandBuffer cmd = rt_begin_once(d);
    rt_barrier_all(cmd);
    if (layout != VK_IMAGE_LAYOUT_GENERAL)
        image_layout(cmd, im->img, VK_IMAGE_ASPECT_COLOR_BIT, 1, layout, VK_IMAGE_LAYOUT_GENERAL);
    VkBufferImageCopy region = { 0 };
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.layerCount = 1;
    region.imageExtent = (VkExtent3D){ (uint32_t)v->w, (uint32_t)v->h, 1 };
    vkCmdCopyImageToBuffer(cmd, im->img, VK_IMAGE_LAYOUT_GENERAL, v->readback.buf, 1, &region);
    if (layout != VK_IMAGE_LAYOUT_GENERAL)
        image_layout(cmd, im->img, VK_IMAGE_ASPECT_COLOR_BIT, 1, VK_IMAGE_LAYOUT_GENERAL, layout);
    (void)texel;
    return rt_end_once(d, cmd);
}

void rt_view_read_hdr(RtView* v, float* rgb) {
    size_t n = (size_t)v->w * v->h;
    if (!read_image(v, &v->hdr, VK_IMAGE_LAYOUT_GENERAL, 16)) {
        memset(rgb, 0, n * 12);
        return;
    }
    float* p = NULL;
    vkMapMemory(v->d->device, v->readback.mem, 0, VK_WHOLE_SIZE, 0, (void**)&p);
    for (size_t i = 0; i < n; i++) {
        rgb[i * 3] = p[i * 4];
        rgb[i * 3 + 1] = p[i * 4 + 1];
        rgb[i * 3 + 2] = p[i * 4 + 2];
    }
    vkUnmapMemory(v->d->device, v->readback.mem);
}


// Film > Transparent: the alpha the post pass keeps in the HDR output (1 without it).
static void rt_view_read_alpha(RtView* v, float* alpha) {
    size_t n = (size_t)v->w * v->h;
    float* p = NULL;
    if (!read_image(v, &v->hdr, VK_IMAGE_LAYOUT_GENERAL, 16) ||
        vkMapMemory(v->d->device, v->readback.mem, 0, VK_WHOLE_SIZE, 0, (void**)&p) != VK_SUCCESS) {
        for (size_t i = 0; i < n; i++) alpha[i] = 1.0f;
        return;
    }
    for (size_t i = 0; i < n; i++) alpha[i] = p[i * 4 + 3];
    vkUnmapMemory(v->d->device, v->readback.mem);
}
void rt_view_read_ldr(RtView* v, uint8_t* rgba) {
    size_t n = (size_t)v->w * v->h;
    if (!read_image(v, &v->ldr, v->ldr_shader_read ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_GENERAL, 4)) {
        memset(rgba, 0, n * 4);
        return;
    }
    void* p = NULL;
    vkMapMemory(v->d->device, v->readback.mem, 0, VK_WHOLE_SIZE, 0, &p);
    memcpy(rgba, p, n * 4);
    vkUnmapMemory(v->d->device, v->readback.mem);
}

void rt_view_stats(const RtView* v, RtStats* st) {
    *st = v->st;
    st->active_lamps = v->active_lamps;
    st->levels = v->nlv;
    st->instances = (int)v->ninst;
    rt_view_vt_stats(v, &st->vt);
}

// ---------------------------------------------------------------------------
// Final renders
// ---------------------------------------------------------------------------

struct RtJob {
    RtView* v;
    RtView* lender; // the view whose scene this job borrowed (rt_view_swap_scene), given back when the frames are done
    RtFrameParams p;
    int total, done;
    int settle;    // frames that only brought the virtual textures' tiles in
    uint32_t triangles;
    double t0, t_end, t_ready, t_first; // start, end, set up, first frame submitted
    bool cancelled, finished, started, settled;
    // R2: the lens (depth of field) and the shutter (motion blur) sampled one frame at a time, the TSR averaging them
    RenderCamera cam0;     // the camera without a lens sample
    int cam_index;         // the scene camera (-1: the camera was given)
    bool lens;             // depth of field by lens samples
    Scene* mb_scene;       // motion blur: the scene evaluated at each frame's time (rt_job_set_scene_motion), NULL: none
    float mb_frame;        // the scene frame rendered
    float shutter[SHUTTER_TABLE_SIZE];
    bool shutter_curve;
    double gpu_sum, pass_sum[5]; // GPU time of the frames (rt_job_times)
    int gpu_n;
    double budget; // s: the time limit (rt_job_set_time_budget), 0: every frame
    double t_count;  // when the frames that count began (after the warm-up and the resolution fit)
    bool fitted;     // the job chose the shading resolution (job_fit_resolution)
    bool keep; // the borrowed scene stays when the frames are done (the next frame of an animation: rt_job_restart)
};

// The borrowed scene back to its view (its frames are done; the job keeps its images to read).
static void job_return(RtJob* j) {
    if (!j->lender) return;
    j->lender->lent_to = NULL;
    rt_view_swap_scene(j->lender, j->v);
    j->lender = NULL;
}

RtJob* rt_job_start(GpuDevice* d, const Scene* s, const RenderCamera* cam, char* err, size_t err_cap) {
    return rt_job_start_lent(d, s, cam, NULL, err, err_cap);
}

RtJob* rt_job_start_lent(GpuDevice* d, const Scene* s, const RenderCamera* cam, RtView* lender, char* err, size_t err_cap) {
    RtJob* j = calloc(1, sizeof *j);
    if (!j) return NULL;
    j->t0 = tl_time_seconds();
    if (!cam && render_find_camera(s) < 0) { // as the path tracers: no scene camera, no final render (objects[-1] was read)
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("A cena não tem câmera. Adicione uma em Adicionar > Câmera."));
        free(j);
        return NULL;
    }
    j->v = rt_view_create(d, err, err_cap);
    if (j->v && lender) j->v->plain = lender->plain; // the app's final-render view: full quality (RtView.plain)
    RenderCamera c;
    if (cam) c = *cam;
    else {
        int ci = render_find_camera(s);
        const RenderSettings* rs = &s->render;
        int w = rs->res_x * rs->res_percent / 100, h = rs->res_y * rs->res_percent / 100;
        render_camera_from_scene(s, ci, w > 0 ? w : 1, h > 0 ? h : 1, &c);
    }
    if (!j->v) {
        rt_job_free(j);
        return NULL;
    }
    // A view that has this scene converted (the Rendered viewport, or the one the app keeps between final renders)
    // lends it: no conversion, the radiance cache already warm, the virtual textures' tiles in; the sync brings it to
    // this moment (moves, deformations, the frame of an animation) or converts what it can't update in place.
    bool warm = false;
    if (lender && lender->has_scene && lender->d == d) {
        bool cold = lender->scene_cold; // a prewarmed scene: converted, never rendered
        lender->scene_cold = false;
        rt_view_swap_scene(lender, j->v);
        j->lender = lender;
        lender->lent_to = j;
        if (s->rain.enabled) rain_map_get((Scene*)s); // a final render: the rain's map up to date (no worker build pending)
        RtSyncInfo si;
        if (!rt_view_sync(j->v, s, &c, &si, err, err_cap)) {
            rt_job_free(j);
            return NULL;
        }
        warm = !si.rebuilt && !cold;
    } else if (!rt_view_set_scene(j->v, s, &c, err, err_cap)) {
        rt_job_free(j);
        return NULL;
    } else if (lender && !lender->has_scene && lender->d == d) {
        j->lender = lender; // an empty keeper: it takes this scene for the next final render
        lender->lent_to = j;
    }
    j->triangles = j->v->ntris;
    j->p.cam = c;
    j->p.set = s->render.rt;
    if (j->v->plain) j->p.set.nanite = 0; // every triangle (no LOD hierarchy converted either)
    j->p.view = render_color_view(&s->render);
    j->p.final = true;
    j->p.scene = s;
    j->cam0 = c;
    j->cam_index = cam ? -1 : render_find_camera(s);
    j->lens = rt_vol_dof_active(&j->p) && !c.ortho; // orthographic: the viewport's gather (a lens shears the projection)
    j->p.accumulate = j->lens;
    int frames = s->render.rt.final_frames > 0 ? s->render.rt.final_frames : 1;
    int pct = s->render.rt.final_percent;
    if (pct > 0 && pct < 100) { // shaded smaller, rebuilt by the TSR from the jittered frames
        j->p.internal_w = (c.width * pct + 50) / 100;
        j->p.internal_h = (c.height * pct + 50) / 100;
    }
    j->p.warmup = s->render.rt.gi ? (warm ? 4 : frames / 2 < 4 ? 4 : frames / 2 > 32 ? 32 : frames / 2) : 0;
    j->total = frames + j->p.warmup;
    rt_vt_set_budget(j->v, true);
    j->settled = !j->v->vt;
    j->t_ready = tl_time_seconds();
    return j;
}

RtView* rt_job_lender(const RtJob* j) { return j ? j->lender : NULL; }

static void job_cancel_lent(RtJob* j) {
    job_return(j);
    j->cancelled = true;
}

// A frame can be submitted without waiting: the slot it reuses is free.
// wait: up to that many seconds for it (0: just look).
static bool view_ready(RtView* v, double wait) {
    int slot = (int)(v->frame & 1);
    if (!v->inflight[slot]) return true;
    if (wait <= 0.0) return vkGetFenceStatus(v->d->device, v->fence[slot]) == VK_SUCCESS;
    return vkWaitForFences(v->d->device, 1, &v->fence[slot], VK_TRUE, (uint64_t)(wait * 1e9)) == VK_SUCCESS;
}

// Halton points
static float halton_j(int i, int b) {
    float f = 1.0f, r = 0.0f;
    for (; i > 0; i /= b) {
        f /= (float)b;
        r += f * (float)(i % b);
    }
    return r;
}

// The lens point (unit radius) of sample u: kernel_camera.h's camera_sample_aperture
static void job_aperture(const RenderCamera* c, float ux, float uy, float* x, float* y) {
    float bx, by;
    if (c->blades < 3) {
        float a = 2.0f * ux - 1.0f, b = 2.0f * uy - 1.0f, rr, th;
        if (a == 0.0f && b == 0.0f) rr = th = 0.0f;
        else if (fabsf(a) > fabsf(b)) rr = a, th = 0.785398163f * (b / a);
        else rr = b, th = 1.570796327f - 0.785398163f * (a / b);
        bx = rr * cosf(th), by = rr * sinf(th);
    } else {
        float bl = (float)c->blades, corner = floorf(ux * bl), uu = sqrtf(ux * bl - corner), vv = uy * uu;
        uu = 1.0f - uu;
        float angle = 3.14159265f / bl;
        float px = (uu + vv) * cosf(angle), py = (uu - vv) * sinf(angle);
        float rot = c->blade_rot + corner * 2.0f * 3.14159265f / bl, cr = cosf(rot), sr = sinf(rot);
        bx = cr * px - sr * py, by = sr * px + cr * py;
    }
    bx *= c->aperture_ratio > 1e-6f ? 1.0f / c->aperture_ratio : 1.0f;
    *x = bx * c->aperture;
    *y = by * c->aperture;
}

// This frame's camera and scene: a final render that samples the shutter evaluates the scene at its time, one that samples
// the lens moves the camera on it and shifts the image so the focus plane stays (the path tracers' thin lens).
static RenderMotionScrub* job_frame_setup(RtJob* j) {
    RenderMotionScrub* m = NULL;
    if (!j->p.accumulate) return NULL;
    int fi = j->v->scene_frames - j->p.warmup; // < 0: warming the radiance cache (the plain camera, the frame itself)
    RenderCamera c = j->cam0;
    if (j->mb_scene) {
        Scene* s = j->mb_scene;
        float u = fi < 0 ? 0.5f : fmodf(0.5f + (float)fi * 0.6180339887f, 1.0f);
        float t = render_motion_shutter_frame(&s->render, j->mb_frame, u, j->shutter_curve ? j->shutter : NULL);
        m = render_motion_scrub_begin(s);
        render_motion_scrub_to(m, s, t);
        if (j->cam_index >= 0) render_camera_from_scene(s, j->cam_index, j->cam0.width, j->cam0.height, &c);
        RtSyncInfo si;
        char err[192];
        if (s->rain.enabled) rain_map_get(s); // the rain's map of this moment (no worker build pending)
        // S35 (RenderSettings.mb_extra): what moves by a velocity (particles, simulated surfaces, the gas of volumes) is
        // put at this sample's moment by the conversion (render.c), which the structure hash then asks for again
        if (s->render.mb_extra && fi >= 0 && s->fps > 0.0f) render_motion_subframe = (t - j->mb_frame) / s->fps;
        int frames_so_far = j->v->scene_frames;
        rt_view_sync(j->v, s, &c, &si, err, sizeof err); // the scene goes back after the frame is recorded
        // a conversion in the middle of the accumulation (S35) is the same scene at another moment: the frames go on
        if (si.rebuilt && render_motion_subframe != 0.0f) j->v->scene_frames = frames_so_far;
        render_motion_subframe = 0.0f;
    }
    if (j->lens && fi >= 0) {
        float lx, ly;
        job_aperture(&c, halton_j(fi + 1, 5), halton_j(fi + 1, 7), &lx, &ly);
        c.pos = v3_add(c.pos, v3_add(v3_scale(c.right, lx), v3_scale(c.up, ly)));
        c.off_x -= lx / c.focus;
        c.off_y -= ly / c.focus;
        c.aperture = 0.0f; // the lens is sampled: no gather on top
    }
    j->p.cam = c;
    return m;
}

void rt_job_set_scene_motion(RtJob* j, Scene* s) {
    if (!j || !s) return;
    const RenderSettings* rs = &s->render;
    if (!rs->motion_blur || !(rs->mb_shutter > 1e-4f) || !rs->rt.motion_blur) return;
    j->mb_scene = s;
    j->mb_frame = (float)s->frame_current;
    j->shutter_curve = render_motion_shutter_table(rs->mb_curve, j->shutter);
    j->p.accumulate = true;
}

static void job_fit_resolution(RtJob* j);

bool rt_job_step(RtJob* j) {
    if (j->finished) return false;
    if (j->cancelled) {
        rt_view_wait(j->v);
        job_return(j);
        j->finished = true;
        j->t_end = tl_time_seconds();
        return false;
    }
    double t0 = tl_time_seconds();
    while (j->done < j->total && tl_time_seconds() - t0 < 0.03) {
        // the GPU is still on the frame before the last: waited for within this step's 30 ms (0.10 returned at once, and
        // a UI frame of 60 Hz sent two frames at most: cheap frames waited for the UI), else back to the UI
        double slice = 0.03 - (tl_time_seconds() - t0);
        if (!view_ready(j->v, slice > 0.002 ? slice : 0.0)) return true;
        RenderMotionScrub* scrub = job_frame_setup(j);
        bool framed = rt_view_frame(j->v, &j->p);
        if (scrub) render_motion_scrub_end(scrub, j->mb_scene);
        if (!framed) { // the shading module is still compiling
            tl_sleep_seconds(0.002);
            if (tl_time_seconds() - t0 > 0.03) return true;
            continue;
        }
        if (j->t_first == 0.0) j->t_first = tl_time_seconds();
        if (j->v->st.gpu_ms > 0.0 && j->done + j->settle > 1) { // (the last finished frame's timestamps)
            j->gpu_sum += j->v->st.gpu_ms;
            for (int k = 0; k < 5; k++) j->pass_sum[k] += j->v->st.pass_ms[k];
            j->gpu_n++;
        }
        if (!j->settled) { // virtual textures: frames until every tile the camera reads is in the pool, then the frames count
            j->settle++;
            if (!j->v->vt || (j->settle > 3 && rt_vt_missing(j->v) == 0) || j->settle > 400) {
                j->settled = true;
                j->v->scene_frames = 0;
                j->v->have_prev = false; // the histories start over (no tails in them)
            }
            continue;
        }
        j->done++;
        if (j->budget > 0.0 && j->done == j->p.warmup) job_fit_resolution(j);
        if (j->budget > 0.0 && j->done < j->total && j->done >= j->p.warmup + RT_FINAL_MIN_FRAMES) {
            // the next frame (and the two the GPU still has) would pass the limit: the image so far is the render
            double now = tl_time_seconds();
            double per = j->t_count > 0.0 ? (now - j->t_count) / (double)(j->done - j->p.warmup) : (now - j->t_first) / (double)(j->done + j->settle);
            double tail = 0.05 + 0.05 * (double)j->p.cam.width * j->p.cam.height / 2073600.0; // the readback, the display, the app
            if (now - j->t0 + 3.0 * per + tail > j->budget) j->total = j->done;
        }
    }
    if (j->done >= j->total) {
        rt_view_wait(j->v);
        if (!j->keep) job_return(j);
        j->finished = true;
        j->t_end = tl_time_seconds();
        if (getenv("TLENDER_RT_JOB_PROFILE"))
            printf("  [rt_job: preparo %.0f ms, espera do shader %.0f ms, %d quadros (%d de texturas) em %.0f ms]\n",
                   (j->t_ready - j->t0) * 1e3, (j->t_first - j->t_ready) * 1e3, j->total, j->settle, (j->t_end - j->t_first) * 1e3);
        return false;
    }
    return true;
}

static void job_apply_budget(RtJob* j) {
    j->p.final_blocks = j->budget > 0.0;
    j->t_count = 0.0;
    if (j->fitted) { // the last run's fit: chosen again after this run's warm-up
        j->p.internal_w = j->p.internal_h = 0;
        j->fitted = false;
    }
    if (!(j->budget > 0.0)) return;
    // the radiance cache's fast warm-up (EMA 0.35) is 97% there in 8 frames; a warm one (lent, the last frame's) in 2
    int warm = j->p.warmup > 4 ? 8 : j->p.warmup > 2 ? 2 : j->p.warmup;
    if (j->p.warmup > warm) {
        j->total -= j->p.warmup - warm;
        j->p.warmup = warm;
    }
}

// With a time limit, once the warm-up is done: how long a frame takes at the full resolution (the GPU is waited for, so
// the warm-up frames measure it), and when about 16 frames that count don't fit in the time left, they shade smaller
// (down to half the size) and the TSR rebuilds the full resolution from their jitter (Resolução do render final does
// the same by hand). The histories start over after the warm-up anyway: nothing blends across the change.
#define RT_FINAL_FIT_FRAMES 16
static void job_fit_resolution(RtJob* j) {
    rt_view_wait(j->v);
    double now = tl_time_seconds();
    j->t_count = now;
    if (j->p.internal_w > 0) return; // DLSS's size, or the render's percentage
    int ow = j->p.cam.width, oh = j->p.cam.height, n = j->done + j->settle;
    double per = n > 0 ? (now - j->t_first) / n : 0.0;
    double tail = 0.05 + 0.05 * (double)ow * oh / 2073600.0;
    double left = j->budget - (now - j->t0) - tail;
    int want = j->total - j->done < RT_FINAL_FIT_FRAMES ? j->total - j->done : RT_FINAL_FIT_FRAMES;
    if (!(per > 0.0) || want < 1 || left >= per * want) return;
    double s = sqrt((left > per ? left / per : 1.0) / want);
    s = s < 0.5 ? 0.5 : s;
    if (s > 0.95) return;
    j->p.internal_w = (int)(ow * s + 0.5);
    j->p.internal_h = (int)(oh * s + 0.5);
    j->fitted = true;
}

void rt_job_set_time_budget(RtJob* j, double seconds) {
    if (!j) return;
    j->budget = seconds > 0.0 ? seconds : 0.0;
    job_apply_budget(j);
}

void rt_job_keep_scene(RtJob* j, bool keep) {
    if (!j) return;
    j->keep = keep;
    if (!keep && j->finished) job_return(j);
}

bool rt_job_restart(RtJob* j, const Scene* s, RtView* lender, char* err, size_t err_cap) {
    if (!j || !j->finished || j->cancelled || !j->v || j->cam_index < 0) return false;
    int ci = render_find_camera(s);
    if (ci < 0) return false;
    const RenderSettings* rs = &s->render;
    int w = rs->res_x * rs->res_percent / 100, h = rs->res_y * rs->res_percent / 100;
    if (w != j->cam0.width || h != j->cam0.height) return false; // a new size: a new job
    if (!j->v->has_scene) { // its scene went back when it finished: borrowed again (rt_job_start_lent)
        if (!lender || !lender->has_scene || lender->d != j->v->d || lender->lent_to) return false;
        rt_view_swap_scene(lender, j->v);
        j->lender = lender;
        lender->lent_to = j;
    }
    RenderCamera c;
    render_camera_from_scene(s, ci, w, h, &c);
    double t0 = tl_time_seconds();
    if (s->rain.enabled) rain_map_get((Scene*)s);
    RtSyncInfo si;
    if (!rt_view_sync(j->v, s, &c, &si, err, err_cap)) return false;
    j->t0 = t0;
    j->t_first = j->t_end = 0.0;
    j->done = j->settle = 0;
    j->gpu_sum = 0.0, j->gpu_n = 0;
    memset(j->pass_sum, 0, sizeof j->pass_sum);
    j->finished = j->started = false;
    j->settled = !j->v->vt;
    j->triangles = j->v->ntris;
    j->cam_index = ci;
    j->p.cam = j->cam0 = c;
    j->p.set = rs->rt;
    if (j->v->plain) j->p.set.nanite = 0;
    j->p.view = render_color_view(rs);
    j->p.scene = s;
    j->lens = rt_vol_dof_active(&j->p) && !c.ortho;
    j->p.accumulate = j->lens;
    j->mb_scene = NULL; // rt_job_set_scene_motion again for this frame
    j->p.keep_history = false, j->p.hist_cap = 0; // rt_job_set_temporal for an animation's next frame
    int frames = rs->rt.final_frames > 0 ? rs->rt.final_frames : 1;
    j->p.warmup = rs->rt.gi ? (si.rebuilt ? (frames / 2 < 4 ? 4 : frames / 2 > 32 ? 32 : frames / 2) : 4) : 0;
    j->total = frames + j->p.warmup;
    j->v->scene_frames = 0; // the warm-up frames, then the histories start over (rt_view_frame's reset)
    job_apply_budget(j);
    j->t_ready = tl_time_seconds();
    return true;
}

bool rt_job_set_temporal(RtJob* j, bool on) {
    if (!j) return false;
    j->p.keep_history = on && j->v && j->v->have_prev;
    j->p.hist_cap = j->p.keep_history ? RT_TEMPORAL_FRAMES : 0;
    return j->p.keep_history;
}

RtView* rt_job_view(RtJob* j) { return j ? j->v : NULL; }

void rt_job_set_internal(RtJob* j, int w, int h) {
    if (!j) return;
    j->p.internal_w = w;
    j->p.internal_h = h;
}

void rt_job_cancel(RtJob* j) {
    if (j) j->cancelled = true;
}

void rt_job_status(RtJob* j, RenderStatus* st) {
    memset(st, 0, sizeof *st);
    st->finished = j->finished;
    st->cancelled = j->cancelled;
    st->width = j->p.cam.width;
    st->height = j->p.cam.height;
    st->samples_done = j->done;
    st->samples_total = j->total;
    st->triangles = j->triangles;
    st->elapsed = (j->finished ? j->t_end : tl_time_seconds()) - j->t0;
    st->compiling = j->v && j->done == 0 && j->v->st.compiling;
}

void rt_job_read(RtJob* j, float* color, float* albedo, float* normal) {
    size_t n = (size_t)j->p.cam.width * j->p.cam.height;
    if (j->v && j->v->w == j->p.cam.width && j->v->h == j->p.cam.height) rt_view_read_hdr(j->v, color);
    else memset(color, 0, n * 12);
    if (albedo) memset(albedo, 0, n * 12);
    if (normal) memset(normal, 0, n * 12);
}


void rt_job_read_alpha(RtJob* j, float* alpha) {
    size_t n = (size_t)j->p.cam.width * j->p.cam.height;
    if (j->v && j->v->w == j->p.cam.width && j->v->h == j->p.cam.height) rt_view_read_alpha(j->v, alpha);
    else
        for (size_t i = 0; i < n; i++) alpha[i] = 1.0f;
}
void rt_job_times(const RtJob* j, RtJobTimes* t) {
    memset(t, 0, sizeof *t);
    t->prep_ms = (j->t_ready - j->t0) * 1e3;
    t->shader_ms = j->t_first > 0.0 ? (j->t_first - j->t_ready) * 1e3 : 0.0;
    t->frames_ms = j->t_first > 0.0 ? ((j->finished ? j->t_end : tl_time_seconds()) - j->t_first) * 1e3 : 0.0;
    t->frames = j->total;
    t->warmup = j->p.warmup;
    t->internal_w = j->p.internal_w, t->internal_h = j->p.internal_h;
    if (j->gpu_n) {
        t->gpu_ms = j->gpu_sum / j->gpu_n;
        for (int k = 0; k < 5; k++) t->pass_ms[k] = j->pass_sum[k] / j->gpu_n;
    }
}

void rt_job_free(RtJob* j) {
    if (!j) return;
    if (j->v) job_return(j);
    rt_view_free(j->v);
    free(j);
}

void rt_view_idle(RtView* v) {
    if (v) vkQueueWaitIdle(v->d->queue);
}

bool rt_view_has_scene(const RtView* v) { return v && v->has_scene; }
bool rt_view_lent(const RtView* v) { return v && v->lent_to; }

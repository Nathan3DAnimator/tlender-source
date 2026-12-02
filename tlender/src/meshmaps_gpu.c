// The occlusion / thickness rays of the mesh maps on the GPU (ray query, shaders/meshmaps_rays.comp): measured on a
// high poly of 5 M triangles at 4K, 64 rays, the CPU BVH takes minutes and the GPU seconds. The bake has a headless
// device of its own (gpu_device_create_headless), made on first use and kept: a bake may run on a worker thread while
// the app submits to its own device's queue, and one VkQueue must not be used by two threads at once. One bake at a
// time uses it (a spin lock); the others wait.
#include "meshmaps_gpu.h"

#include <stdlib.h>
#include <string.h>

#include "gpu_render.h"
#include "platform.h"

static const uint32_t meshmaps_rays_spv[] =
#include "meshmaps_rays.comp.inc"
    ;

static GpuDevice g_dev;
static volatile int32_t g_state; // 0 not tried, 1 ready, -1 unavailable, 2 being made
static volatile int32_t g_lock;

typedef struct MBuf {
    VkBuffer buf;
    VkDeviceMemory mem;
    VkDeviceSize size;
    VkDeviceAddress addr;
} MBuf;

struct MmGpu {
    GpuDevice* d;
    MBuf verts, blas_buf, tlas_buf, in, out;
    VkAccelerationStructureKHR blas, tlas;
    VkDescriptorSetLayout dsl;
    VkDescriptorPool dpool;
    VkDescriptorSet ds;
    VkPipelineLayout layout;
    VkPipeline pipeline;
    VkCommandBuffer cmd;
    VkFence fence;
    size_t cap; // samples the in / out buffers hold
    void *in_map, *out_map;
};

static int find_memory(GpuDevice* d, uint32_t bits, VkMemoryPropertyFlags want, VkMemoryPropertyFlags fallback) {
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(d->gpu, &mp);
    for (int pass = 0; pass < 2; pass++) {
        VkMemoryPropertyFlags props = pass == 0 ? want : fallback;
        for (uint32_t i = 0; i < mp.memoryTypeCount; i++)
            if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & props) == props) return (int)i;
    }
    return -1;
}

static bool mbuf_create(GpuDevice* d, MBuf* b, VkDeviceSize size, VkBufferUsageFlags usage, VkMemoryPropertyFlags want,
                        VkMemoryPropertyFlags fallback) {
    memset(b, 0, sizeof *b);
    if (size < 16) size = 16;
    VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    bi.size = size;
    bi.usage = usage;
    bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(d->device, &bi, NULL, &b->buf) != VK_SUCCESS) return false;
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(d->device, b->buf, &req);
    int type = find_memory(d, req.memoryTypeBits, want, fallback);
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

static void mbuf_destroy(GpuDevice* d, MBuf* b) {
    if (b->buf) vkDestroyBuffer(d->device, b->buf, NULL);
    if (b->mem) vkFreeMemory(d->device, b->mem, NULL);
    memset(b, 0, sizeof *b);
}

static VkCommandBuffer begin_once(GpuDevice* d) {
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

static bool end_once(GpuDevice* d, VkCommandBuffer cmd) {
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

// Device-local buffer filled through a staging buffer, in chunks (a high poly of millions of triangles).
static bool upload(GpuDevice* d, MBuf* dst, const void* data, size_t size, VkBufferUsageFlags usage) {
    if (!mbuf_create(d, dst, size, usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                     VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
        return false;
    size_t chunk = size < ((size_t)64 << 20) ? size : ((size_t)64 << 20);
    MBuf st;
    VkMemoryPropertyFlags host = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    if (!mbuf_create(d, &st, chunk, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, host, host)) return false;
    void* p = NULL;
    bool ok = vkMapMemory(d->device, st.mem, 0, VK_WHOLE_SIZE, 0, &p) == VK_SUCCESS;
    for (size_t off = 0; ok && off < size; off += chunk) {
        size_t n = size - off < chunk ? size - off : chunk;
        memcpy(p, (const char*)data + off, n);
        VkCommandBuffer cmd = begin_once(d);
        VkBufferCopy region = { 0, off, n };
        vkCmdCopyBuffer(cmd, st.buf, dst->buf, 1, &region);
        ok = end_once(d, cmd);
    }
    if (p) vkUnmapMemory(d->device, st.mem);
    mbuf_destroy(d, &st);
    return ok;
}

bool mmgpu_available(void) {
    for (;;) {
        int32_t s = tl_atomic_load(&g_state);
        if (s == 1) return true;
        if (s == -1) return false;
        if (s == 0 && tl_atomic_cas(&g_state, 0, 2)) {
            char err[256];
            bool ok = gpu_device_create_headless(&g_dev, err, sizeof err) && g_dev.create_as != NULL;
            tl_atomic_store(&g_state, ok ? 1 : -1);
            return ok;
        }
        tl_yield();
    }
}

static void mm_lock(void) {
    while (!tl_atomic_cas(&g_lock, 0, 1)) tl_yield();
}
static void mm_unlock(void) { tl_atomic_store(&g_lock, 0); }

void mmgpu_free(MmGpu* g) {
    if (!g) return;
    GpuDevice* d = g->d;
    vkDeviceWaitIdle(d->device);
    if (g->in_map) vkUnmapMemory(d->device, g->in.mem);
    if (g->out_map) vkUnmapMemory(d->device, g->out.mem);
    if (g->fence) vkDestroyFence(d->device, g->fence, NULL);
    if (g->cmd) vkFreeCommandBuffers(d->device, d->pool, 1, &g->cmd);
    if (g->pipeline) vkDestroyPipeline(d->device, g->pipeline, NULL);
    if (g->layout) vkDestroyPipelineLayout(d->device, g->layout, NULL);
    if (g->dpool) vkDestroyDescriptorPool(d->device, g->dpool, NULL);
    if (g->dsl) vkDestroyDescriptorSetLayout(d->device, g->dsl, NULL);
    if (g->tlas) d->destroy_as(d->device, g->tlas, NULL);
    if (g->blas) d->destroy_as(d->device, g->blas, NULL);
    mbuf_destroy(d, &g->tlas_buf);
    mbuf_destroy(d, &g->blas_buf);
    mbuf_destroy(d, &g->verts);
    mbuf_destroy(d, &g->in);
    mbuf_destroy(d, &g->out);
    free(g);
    mm_unlock();
}

static bool build_as(MmGpu* g, uint32_t ntri) {
    GpuDevice* d = g->d;
    VkAccelerationStructureGeometryKHR geo = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR };
    geo.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
    geo.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
    geo.geometry.triangles.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
    geo.geometry.triangles.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
    geo.geometry.triangles.vertexData.deviceAddress = g->verts.addr;
    geo.geometry.triangles.vertexStride = sizeof(float) * 3;
    geo.geometry.triangles.maxVertex = ntri * 3 - 1;
    geo.geometry.triangles.indexType = VK_INDEX_TYPE_NONE_KHR;
    VkAccelerationStructureBuildGeometryInfoKHR bi = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR };
    bi.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    bi.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    bi.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    bi.geometryCount = 1;
    bi.pGeometries = &geo;
    VkAccelerationStructureBuildSizesInfoKHR bsz = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR };
    d->as_sizes(d->device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &bi, &ntri, &bsz);
    VkBufferUsageFlags storage = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    VkMemoryPropertyFlags local = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    if (!mbuf_create(d, &g->blas_buf, bsz.accelerationStructureSize, storage, local, local)) return false;
    VkAccelerationStructureCreateInfoKHR ci = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR };
    ci.buffer = g->blas_buf.buf;
    ci.size = bsz.accelerationStructureSize;
    ci.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    if (d->create_as(d->device, &ci, NULL, &g->blas) != VK_SUCCESS) return false;

    VkAccelerationStructureInstanceKHR inst;
    memset(&inst, 0, sizeof inst);
    inst.transform.matrix[0][0] = inst.transform.matrix[1][1] = inst.transform.matrix[2][2] = 1.0f;
    inst.mask = 0xFF;
    inst.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
    VkAccelerationStructureDeviceAddressInfoKHR adr = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR };
    adr.accelerationStructure = g->blas;
    inst.accelerationStructureReference = d->as_address(d->device, &adr);
    VkBufferUsageFlags input = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
                               VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    MBuf instances, scratch;
    if (!upload(d, &instances, &inst, sizeof inst, input)) return false;
    VkAccelerationStructureGeometryKHR tgeo = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR };
    tgeo.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    tgeo.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
    tgeo.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
    tgeo.geometry.instances.data.deviceAddress = instances.addr;
    VkAccelerationStructureBuildGeometryInfoKHR tbi = bi;
    tbi.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    tbi.pGeometries = &tgeo;
    uint32_t one = 1;
    VkAccelerationStructureBuildSizesInfoKHR tsz = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR };
    d->as_sizes(d->device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &tbi, &one, &tsz);
    bool ok = mbuf_create(d, &g->tlas_buf, tsz.accelerationStructureSize, storage, local, local);
    ci.buffer = g->tlas_buf.buf;
    ci.size = tsz.accelerationStructureSize;
    ci.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    if (ok && d->create_as(d->device, &ci, NULL, &g->tlas) != VK_SUCCESS) ok = false;
    VkDeviceSize align = d->as_props.minAccelerationStructureScratchOffsetAlignment;
    if (align < 1) align = 1;
    VkDeviceSize ss = bsz.buildScratchSize > tsz.buildScratchSize ? bsz.buildScratchSize : tsz.buildScratchSize;
    if (ok && !mbuf_create(d, &scratch, ss + align, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                           local, local))
        ok = false;
    if (ok) {
        VkDeviceAddress sa = (scratch.addr + align - 1) & ~(align - 1);
        VkCommandBuffer cmd = begin_once(d);
        bi.dstAccelerationStructure = g->blas;
        bi.scratchData.deviceAddress = sa;
        VkAccelerationStructureBuildRangeInfoKHR range = { 0 };
        range.primitiveCount = ntri;
        const VkAccelerationStructureBuildRangeInfoKHR* pr = &range;
        d->cmd_build_as(cmd, 1, &bi, &pr);
        VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
        mb.srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
        mb.dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                             VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, 0, 1, &mb, 0, NULL, 0, NULL);
        tbi.dstAccelerationStructure = g->tlas;
        tbi.scratchData.deviceAddress = sa;
        VkAccelerationStructureBuildRangeInfoKHR trange = { 0 };
        trange.primitiveCount = 1;
        const VkAccelerationStructureBuildRangeInfoKHR* ptr = &trange;
        d->cmd_build_as(cmd, 1, &tbi, &ptr);
        ok = end_once(d, cmd);
        mbuf_destroy(d, &scratch);
    }
    mbuf_destroy(d, &instances);
    return ok;
}

static bool make_pipeline(MmGpu* g) {
    GpuDevice* d = g->d;
    VkDescriptorSetLayoutBinding b[3];
    memset(b, 0, sizeof b);
    b[0].binding = 0, b[0].descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
    b[1].binding = 1, b[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    b[2].binding = 2, b[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    for (int i = 0; i < 3; i++) b[i].descriptorCount = 1, b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    VkDescriptorSetLayoutCreateInfo li = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    li.bindingCount = 3;
    li.pBindings = b;
    if (vkCreateDescriptorSetLayout(d->device, &li, NULL, &g->dsl) != VK_SUCCESS) return false;
    VkPushConstantRange pr = { VK_SHADER_STAGE_COMPUTE_BIT, 0, 32 };
    VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    pli.setLayoutCount = 1;
    pli.pSetLayouts = &g->dsl;
    pli.pushConstantRangeCount = 1;
    pli.pPushConstantRanges = &pr;
    if (vkCreatePipelineLayout(d->device, &pli, NULL, &g->layout) != VK_SUCCESS) return false;
    VkShaderModuleCreateInfo si = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    si.codeSize = sizeof meshmaps_rays_spv;
    si.pCode = meshmaps_rays_spv;
    VkShaderModule mod;
    if (vkCreateShaderModule(d->device, &si, NULL, &mod) != VK_SUCCESS) return false;
    VkComputePipelineCreateInfo ci = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
    ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    ci.stage.module = mod;
    ci.stage.pName = "main";
    ci.layout = g->layout;
    VkResult r = vkCreateComputePipelines(d->device, VK_NULL_HANDLE, 1, &ci, NULL, &g->pipeline);
    vkDestroyShaderModule(d->device, mod, NULL);
    if (r != VK_SUCCESS) return false;
    VkDescriptorPoolSize ps[2] = { { VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1 }, { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2 } };
    VkDescriptorPoolCreateInfo pi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    pi.maxSets = 1;
    pi.poolSizeCount = 2;
    pi.pPoolSizes = ps;
    if (vkCreateDescriptorPool(d->device, &pi, NULL, &g->dpool) != VK_SUCCESS) return false;
    VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
    ai.descriptorPool = g->dpool;
    ai.descriptorSetCount = 1;
    ai.pSetLayouts = &g->dsl;
    if (vkAllocateDescriptorSets(d->device, &ai, &g->ds) != VK_SUCCESS) return false;
    VkCommandBufferAllocateInfo cai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
    cai.commandPool = d->pool;
    cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cai.commandBufferCount = 1;
    if (vkAllocateCommandBuffers(d->device, &cai, &g->cmd) != VK_SUCCESS) return false;
    VkFenceCreateInfo fi = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    return vkCreateFence(d->device, &fi, NULL, &g->fence) == VK_SUCCESS;
}

MmGpu* mmgpu_create(const float* tri, uint32_t ntri, size_t max_samples) {
    if (!ntri || !mmgpu_available()) return NULL;
    mm_lock();
    MmGpu* g = calloc(1, sizeof *g);
    if (!g) {
        mm_unlock();
        return NULL;
    }
    g->d = &g_dev;
    GpuDevice* d = g->d;
    VkBufferUsageFlags input = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
                               VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    VkMemoryPropertyFlags host = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    VkMemoryPropertyFlags cached = host | VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    g->cap = max_samples ? max_samples : 1;
    bool ok = upload(d, &g->verts, tri, sizeof(float) * 9 * (size_t)ntri, input) && build_as(g, ntri) && make_pipeline(g) &&
              mbuf_create(d, &g->in, sizeof(float) * 12 * g->cap, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, host, host) &&
              mbuf_create(d, &g->out, sizeof(float) * 8 * g->cap, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, cached, host);
    ok = ok && vkMapMemory(d->device, g->in.mem, 0, VK_WHOLE_SIZE, 0, &g->in_map) == VK_SUCCESS &&
         vkMapMemory(d->device, g->out.mem, 0, VK_WHOLE_SIZE, 0, &g->out_map) == VK_SUCCESS;
    if (ok) {
        VkWriteDescriptorSetAccelerationStructureKHR asw = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR };
        asw.accelerationStructureCount = 1;
        asw.pAccelerationStructures = &g->tlas;
        VkDescriptorBufferInfo bin = { g->in.buf, 0, VK_WHOLE_SIZE }, bout = { g->out.buf, 0, VK_WHOLE_SIZE };
        VkWriteDescriptorSet w[3];
        memset(w, 0, sizeof w);
        for (int i = 0; i < 3; i++) {
            w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w[i].dstSet = g->ds;
            w[i].dstBinding = (uint32_t)i;
            w[i].descriptorCount = 1;
            w[i].descriptorType = i == 0 ? VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        }
        w[0].pNext = &asw;
        w[1].pBufferInfo = &bin;
        w[2].pBufferInfo = &bout;
        vkUpdateDescriptorSets(d->device, 3, w, 0, NULL);
    }
    if (!ok) {
        mmgpu_free(g);
        return NULL;
    }
    return g;
}

float* mmgpu_input(MmGpu* g) { return g ? (float*)g->in_map : NULL; }
const float* mmgpu_output(MmGpu* g) { return g ? (const float*)g->out_map : NULL; }
size_t mmgpu_capacity(const MmGpu* g) { return g ? g->cap : 0; }

bool mmgpu_trace(MmGpu* g, size_t count, const MmGpuParams* p) {
    if (!g || count > g->cap) return false;
    if (count == 0) return true;
    GpuDevice* d = g->d;
    // One submission per chunk of about 4 M rays: well under the TDR limit (2 s on Windows) on any GPU.
    size_t per = ((size_t)4 << 20) / (size_t)(p->rays ? p->rays : 1);
    if (per < 4096) per = 4096;
    for (size_t first = 0; first < count; first += per) {
        size_t n = count - first < per ? count - first : per;
        struct {
            uint32_t count, nrays, aa2, flags;
            float ao_dist, thick_dist, eps;
            uint32_t first;
        } pc = { (uint32_t)n, p->rays, p->aa2, p->flags, p->ao_dist, p->thick_dist, p->eps, (uint32_t)first };
        vkResetFences(d->device, 1, &g->fence);
        vkResetCommandBuffer(g->cmd, 0);
        VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(g->cmd, &bi);
        vkCmdBindPipeline(g->cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g->pipeline);
        vkCmdBindDescriptorSets(g->cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g->layout, 0, 1, &g->ds, 0, NULL);
        vkCmdPushConstants(g->cmd, g->layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
        vkCmdDispatch(g->cmd, (uint32_t)((n + 63) / 64), 1, 1);
        VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
        mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        mb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(g->cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
        vkEndCommandBuffer(g->cmd);
        VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
        si.commandBufferCount = 1;
        si.pCommandBuffers = &g->cmd;
        if (vkQueueSubmit(d->queue, 1, &si, g->fence) != VK_SUCCESS) return false;
        if (vkWaitForFences(d->device, 1, &g->fence, VK_TRUE, UINT64_MAX) != VK_SUCCESS) return false;
    }
    return true;
}

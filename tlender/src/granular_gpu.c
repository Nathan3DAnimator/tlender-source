// The deformable terrain's MLS-MPM on the GPU (shaders/granular.comp, the same kernel as granular_mpm.c). The solver
// uses an attached device (the renderer's, or the tests' headless one) with its own command buffer and fence: a frame
// is recorded, submitted and waited for inside the scene's evaluation, like the particles' GPU sync.
//   - The particles stay on the GPU between frames (two buffers: the compaction writes the kept ones to the other);
//     the ones the CPU spawns are appended by the next step; the CPU copy is brought back only when asked
//     (gd_particles: the cache's checkpoints, the tests).
//   - Per frame the CPU gets the per column sums and the per tile speeds (the heightfield, settling) and the visible
//     grains (a host buffer the compaction writes).
#include "granular_internal.h"
#include "gpu_pipeline_cache.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#include "gpu_render.h"
#include "platform.h"

static const uint32_t granular_comp_spv[] =
#include "granular.comp.inc"
    ;

#define PASSES 15
#define BINDINGS 19
#define FB_BYTES (GK_FB_MAX * GK_FB_SUMS * 8)
#define PSTRIDE (GKP_FLOATS * sizeof(float)) // bytes per particle

typedef struct GBuf {
    VkBuffer buf;
    VkDeviceMemory mem;
    VkDeviceSize size;
    void* map;
} GBuf;

typedef struct GGpuDev {
    bool ok;
    VkPhysicalDevice gpu;
    VkDevice device;
    VkQueue queue;
    uint32_t family;
    VkPhysicalDeviceMemoryProperties mem;
    VkCommandPool pool;
    VkCommandBuffer cmd;
    VkFence fence;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout layout;
    VkPipeline pipe[PASSES];
    VkDescriptorPool dpool;
    VkQueryPool query;
    float ts_ns;
    GranularGpuDomain** doms; // live domain states (freed / brought back on detach)
    int dom_count, dom_cap;
} GGpuDev;

static GGpuDev g_dev;

struct GranularGpuDomain {
    GranularDomain* owner;
    GBuf part[2];           // device, particles (cur and the compaction's target)
    int cur;
    int pcap;               // particles per buffer
    GBuf world;             // host
    GBuf keys, slot_of, slot_key, nodes, ctr, coln, colvol, tspeed; // device
    GBuf pkey, order, segs;  // device: the per frame sort of the particles by block
    GBuf coltop;             // device: the highest particle per column
    GBuf fb;                 // device: the two-way coupling sums (GK_FB_MAX * GK_FB_SUMS 64-bit, as lo/hi uints)
    GBuf settle, heights;   // host
    GBuf grains;            // host (the compaction writes it)
    GBuf rb;                // host readback: ctr, coln, colvol, tspeed
    GBuf stage;             // host, uploads and downloads
    int hcap, scap, ncols, ntiles, grain_cap, grain_need;
    VkDescriptorSet set[2];
    bool sets_dirty;
    bool overflow;
};

// ---------------------------------------------------------------------------
// Buffers
// ---------------------------------------------------------------------------

static uint32_t find_mem(uint32_t bits, VkMemoryPropertyFlags props) {
    for (uint32_t i = 0; i < g_dev.mem.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (g_dev.mem.memoryTypes[i].propertyFlags & props) == props) return i;
    return UINT32_MAX;
}

static void gbuf_free(GBuf* b) {
    if (b->map) vkUnmapMemory(g_dev.device, b->mem);
    if (b->buf) vkDestroyBuffer(g_dev.device, b->buf, NULL);
    if (b->mem) vkFreeMemory(g_dev.device, b->mem, NULL);
    memset(b, 0, sizeof *b);
}

static bool gbuf_make(GBuf* b, VkDeviceSize size, bool host) {
    gbuf_free(b);
    if (size < 64) size = 64;
    if (vk_debug_alloc_fails(size)) return false; // simulated GPU memory shortage (gpu_render.h)
    VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    bi.size = size;
    bi.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
               VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
    if (vkCreateBuffer(g_dev.device, &bi, NULL, &b->buf) != VK_SUCCESS) return false;
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(g_dev.device, b->buf, &req);
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = host ? find_mem(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT |
                                                                VK_MEMORY_PROPERTY_HOST_CACHED_BIT)
                              : find_mem(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (host && ai.memoryTypeIndex == UINT32_MAX)
        ai.memoryTypeIndex = find_mem(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (ai.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(g_dev.device, &ai, NULL, &b->mem) != VK_SUCCESS) {
        vkDestroyBuffer(g_dev.device, b->buf, NULL);
        memset(b, 0, sizeof *b);
        return false;
    }
    vkBindBufferMemory(g_dev.device, b->buf, b->mem, 0);
    if (host && vkMapMemory(g_dev.device, b->mem, 0, VK_WHOLE_SIZE, 0, &b->map) != VK_SUCCESS) {
        gbuf_free(b);
        return false;
    }
    b->size = size;
    return true;
}

// At least size bytes (grown by half again when replaced); *changed set when it was made again
static bool gbuf_fit(GBuf* b, VkDeviceSize size, bool host, bool* changed) {
    if (b->buf && b->size >= size) return true;
    if (changed) *changed = true;
    return gbuf_make(b, size + size / 2, host);
}

// ---------------------------------------------------------------------------
// Device
// ---------------------------------------------------------------------------

bool granular_gpu_available(void) { return g_dev.ok; }

bool granular_gpu_attach(void* physical_device, void* device, void* queue, uint32_t family, char* err, int cap) {
    granular_gpu_detach();
    if (!physical_device || !device || !queue) return false;
    memset(&g_dev, 0, sizeof g_dev);
    g_dev.gpu = (VkPhysicalDevice)physical_device;
    g_dev.device = (VkDevice)device;
    g_dev.queue = (VkQueue)queue;
    g_dev.family = family;
    vkGetPhysicalDeviceMemoryProperties(g_dev.gpu, &g_dev.mem);
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(g_dev.gpu, &props);
    g_dev.ts_ns = props.limits.timestampPeriod;
    const char* what = NULL;
    VkCommandPoolCreateInfo pi = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
    pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pi.queueFamilyIndex = family;
    if (vkCreateCommandPool(g_dev.device, &pi, NULL, &g_dev.pool) != VK_SUCCESS) what = "command pool";
    VkCommandBufferAllocateInfo cai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
    cai.commandPool = g_dev.pool;
    cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cai.commandBufferCount = 1;
    if (!what && vkAllocateCommandBuffers(g_dev.device, &cai, &g_dev.cmd) != VK_SUCCESS) what = "command buffer";
    VkFenceCreateInfo fi = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    if (!what && vkCreateFence(g_dev.device, &fi, NULL, &g_dev.fence) != VK_SUCCESS) what = "fence";
    VkDescriptorSetLayoutBinding b[BINDINGS];
    for (int i = 0; i < BINDINGS; i++)
        b[i] = (VkDescriptorSetLayoutBinding){ (uint32_t)i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL };
    VkDescriptorSetLayoutCreateInfo li = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    li.bindingCount = BINDINGS;
    li.pBindings = b;
    if (!what && vkCreateDescriptorSetLayout(g_dev.device, &li, NULL, &g_dev.dsl) != VK_SUCCESS) what = "descriptor set layout";
    VkPushConstantRange pr = { VK_SHADER_STAGE_COMPUTE_BIT, 0, 48 };
    VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    pli.setLayoutCount = 1;
    pli.pSetLayouts = &g_dev.dsl;
    pli.pushConstantRangeCount = 1;
    pli.pPushConstantRanges = &pr;
    if (!what && vkCreatePipelineLayout(g_dev.device, &pli, NULL, &g_dev.layout) != VK_SUCCESS) what = "pipeline layout";
    if (!what) {
        VkShaderModuleCreateInfo si = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
        si.codeSize = sizeof granular_comp_spv;
        si.pCode = granular_comp_spv;
        VkShaderModule mod;
        if (vkCreateShaderModule(g_dev.device, &si, NULL, &mod) != VK_SUCCESS) {
            what = "shader module";
        } else {
            for (int p = 0; p < PASSES && !what; p++) {
                int val = p;
                VkSpecializationMapEntry me = { 0, 0, sizeof(int) };
                VkSpecializationInfo spec = { 1, &me, sizeof val, &val };
                VkComputePipelineCreateInfo ci = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
                ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
                ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
                ci.stage.module = mod;
                ci.stage.pName = "main";
                ci.stage.pSpecializationInfo = &spec;
                ci.layout = g_dev.layout;
                if (vkCreateComputePipelines(g_dev.device, gpu_pipeline_cache(), 1, &ci, NULL, &g_dev.pipe[p]) != VK_SUCCESS)
                    what = "compute pipeline";
            }
            vkDestroyShaderModule(g_dev.device, mod, NULL);
        }
    }
    VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 64 * BINDINGS * 2 };
    VkDescriptorPoolCreateInfo dpi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    dpi.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    dpi.maxSets = 64 * 2;
    dpi.poolSizeCount = 1;
    dpi.pPoolSizes = &ps;
    if (!what && vkCreateDescriptorPool(g_dev.device, &dpi, NULL, &g_dev.dpool) != VK_SUCCESS) what = "descriptor pool";
    if (!what && g_dev.ts_ns > 0.0f) {
        VkQueryPoolCreateInfo qi = { VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO };
        qi.queryType = VK_QUERY_TYPE_TIMESTAMP;
        qi.queryCount = 16;
        if (vkCreateQueryPool(g_dev.device, &qi, NULL, &g_dev.query) != VK_SUCCESS) g_dev.query = VK_NULL_HANDLE;
    }
    if (what) {
        if (err && cap > 0) snprintf(err, (size_t)cap, "granular: %s", what);
        g_dev.ok = true; // let detach free what was made
        granular_gpu_detach();
        return false;
    }
    g_dev.ok = true;
    return true;
}

static void domain_release(GranularGpuDomain* g) {
    GBuf* bs[] = { &g->part[0], &g->part[1], &g->world, &g->keys, &g->slot_of, &g->slot_key, &g->nodes, &g->ctr, &g->coln, &g->pkey, &g->order, &g->segs, &g->coltop, &g->fb,
                   &g->colvol, &g->tspeed, &g->settle, &g->heights, &g->grains, &g->rb, &g->stage };
    for (size_t k = 0; k < sizeof bs / sizeof bs[0]; k++) gbuf_free(bs[k]);
    if (g->set[0]) vkFreeDescriptorSets(g_dev.device, g_dev.dpool, 2, g->set);
    g->set[0] = g->set[1] = VK_NULL_HANDLE;
}

void granular_gpu_detach(void) {
    if (!g_dev.ok) return;
    vkDeviceWaitIdle(g_dev.device);
    // the domains keep their particles: brought back to the CPU first
    while (g_dev.dom_count) {
        GranularGpuDomain* g = g_dev.doms[0];
        if (g->owner) {
            ggpu_download(g->owner);
            g->owner->gpu = NULL;
        }
        ggpu_domain_free(g);
    }
    free(g_dev.doms);
    for (int p = 0; p < PASSES; p++)
        if (g_dev.pipe[p]) vkDestroyPipeline(g_dev.device, g_dev.pipe[p], NULL);
    if (g_dev.query) vkDestroyQueryPool(g_dev.device, g_dev.query, NULL);
    if (g_dev.dpool) vkDestroyDescriptorPool(g_dev.device, g_dev.dpool, NULL);
    if (g_dev.layout) vkDestroyPipelineLayout(g_dev.device, g_dev.layout, NULL);
    if (g_dev.dsl) vkDestroyDescriptorSetLayout(g_dev.device, g_dev.dsl, NULL);
    if (g_dev.fence) vkDestroyFence(g_dev.device, g_dev.fence, NULL);
    if (g_dev.pool) vkDestroyCommandPool(g_dev.device, g_dev.pool, NULL);
    memset(&g_dev, 0, sizeof g_dev);
}

void ggpu_domain_free(GranularGpuDomain* g) {
    if (!g) return;
    if (g_dev.ok) {
        domain_release(g);
        for (int i = 0; i < g_dev.dom_count; i++)
            if (g_dev.doms[i] == g) {
                g_dev.doms[i] = g_dev.doms[--g_dev.dom_count];
                break;
            }
    }
    free(g);
}

static GranularGpuDomain* domain_get(GranularDomain* d) {
    if (d->gpu) return d->gpu;
    GranularGpuDomain* g = calloc(1, sizeof *g);
    if (!g) return NULL;
    if (g_dev.dom_count == g_dev.dom_cap) {
        int cap = g_dev.dom_cap ? g_dev.dom_cap * 2 : 8;
        GranularGpuDomain** n = realloc(g_dev.doms, sizeof *n * (size_t)cap);
        if (!n) {
            free(g);
            return NULL;
        }
        g_dev.doms = n;
        g_dev.dom_cap = cap;
    }
    g_dev.doms[g_dev.dom_count++] = g;
    g->owner = d;
    g->sets_dirty = true;
    d->gpu = g;
    return g;
}

// ---------------------------------------------------------------------------
// Recording
// ---------------------------------------------------------------------------

typedef struct PushC {
    float dt, t;
    int count, hmask, scap, ncols, ntiles, tx, show, grain_cap;
    float radius;
    int sorting;
} PushC;

static void begin_cmd(void) {
    vkResetCommandBuffer(g_dev.cmd, 0);
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(g_dev.cmd, &bi);
}

static bool submit_wait(void) {
    vkEndCommandBuffer(g_dev.cmd);
    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
    si.commandBufferCount = 1;
    si.pCommandBuffers = &g_dev.cmd;
    vkResetFences(g_dev.device, 1, &g_dev.fence);
    if (vkQueueSubmit(g_dev.queue, 1, &si, g_dev.fence) != VK_SUCCESS) return false;
    return vkWaitForFences(g_dev.device, 1, &g_dev.fence, VK_TRUE, UINT64_MAX) == VK_SUCCESS;
}

static void barrier(void) {
    VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
    mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT |
                       VK_ACCESS_TRANSFER_READ_BIT;
    vkCmdPipelineBarrier(g_dev.cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 1, &mb, 0, NULL, 0, NULL);
}

static void dispatch(int pass, const PushC* pc, uint32_t threads) {
    vkCmdBindPipeline(g_dev.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_dev.pipe[pass]);
    vkCmdPushConstants(g_dev.cmd, g_dev.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof *pc, pc);
    uint32_t groups = (threads + 63u) / 64u;
    if (groups) vkCmdDispatch(g_dev.cmd, groups, 1, 1);
}

static void dispatch_blocks(int pass, const PushC* pc, GranularGpuDomain* g, uint32_t ctr_index) {
    vkCmdBindPipeline(g_dev.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_dev.pipe[pass]);
    vkCmdPushConstants(g_dev.cmd, g_dev.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof *pc, pc);
    vkCmdDispatchIndirect(g_dev.cmd, g->ctr.buf, ctr_index * sizeof(uint32_t));
}

static void write_sets(GranularGpuDomain* g) {
    if (!g->set[0]) {
        VkDescriptorSetLayout l[2] = { g_dev.dsl, g_dev.dsl };
        VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
        ai.descriptorPool = g_dev.dpool;
        ai.descriptorSetCount = 2;
        ai.pSetLayouts = l;
        if (vkAllocateDescriptorSets(g_dev.device, &ai, g->set) != VK_SUCCESS) return;
    }
    for (int s = 0; s < 2; s++) {
        const GBuf* bs[BINDINGS] = { &g->world, &g->part[s], &g->part[1 - s], &g->keys, &g->slot_of, &g->slot_key, &g->nodes, &g->ctr,
                                     &g->coln, &g->colvol, &g->tspeed, &g->settle, &g->heights, &g->grains, &g->pkey, &g->order,
                                     &g->segs, &g->coltop, &g->fb };
        VkDescriptorBufferInfo bi[BINDINGS];
        VkWriteDescriptorSet w[BINDINGS];
        for (int k = 0; k < BINDINGS; k++) {
            bi[k] = (VkDescriptorBufferInfo){ bs[k]->buf, 0, VK_WHOLE_SIZE };
            w[k] = (VkWriteDescriptorSet){ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
            w[k].dstSet = g->set[s];
            w[k].dstBinding = (uint32_t)k;
            w[k].descriptorCount = 1;
            w[k].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            w[k].pBufferInfo = &bi[k];
        }
        vkUpdateDescriptorSets(g_dev.device, BINDINGS, w, 0, NULL);
    }
    g->sets_dirty = false;
}

static int pow2_at_least(int x) {
    int p = 1024;
    while (p < x) p *= 2;
    return p;
}

// Sizes every buffer for `particles` particles; keeps the particles of the current buffer when it grows
static bool domain_fit(GranularDomain* d, GranularGpuDomain* g, int particles) {
    bool ch = false;
    int ncols = d->nx * d->ny, ntiles = d->tx * d->ty;
    if (particles > g->pcap || !g->order.buf) { // order: the last of the group (a failed one left it null)
        int cap = g->pcap ? g->pcap : 65536;
        while (cap < particles) cap *= 2;
        GBuf nb[2];
        memset(nb, 0, sizeof nb);
        if (!gbuf_make(&nb[0], (VkDeviceSize)cap * PSTRIDE, false) || !gbuf_make(&nb[1], (VkDeviceSize)cap * PSTRIDE, false)) {
            gbuf_free(&nb[0]);
            gbuf_free(&nb[1]);
            return false;
        }
        if (d->on_gpu && d->gpu_count) { // keep the state
            begin_cmd();
            VkBufferCopy cp = { 0, 0, (VkDeviceSize)d->gpu_count * PSTRIDE };
            vkCmdCopyBuffer(g_dev.cmd, g->part[g->cur].buf, nb[0].buf, 1, &cp);
            if (!submit_wait()) return false;
        }
        gbuf_free(&g->part[0]);
        gbuf_free(&g->part[1]);
        g->part[0] = nb[0];
        g->part[1] = nb[1];
        g->cur = 0;
        g->pcap = cap;
        if (!gbuf_make(&g->pkey, (VkDeviceSize)cap * 8, false) || !gbuf_make(&g->order, (VkDeviceSize)cap * 4, false)) return false;
        ch = true;
    }
    int want_s = pow2_at_least(particles / 24 + 2048);
    if (g->overflow) want_s = g->scap * 2;
    if (want_s > g->scap || !g->nodes.buf || !g->segs.buf) {
        g->scap = want_s;
        g->hcap = want_s * 2;
        if (!gbuf_make(&g->keys, (VkDeviceSize)g->hcap * 4, false) || !gbuf_make(&g->slot_of, (VkDeviceSize)g->hcap * 4, false) ||
            !gbuf_make(&g->slot_key, (VkDeviceSize)g->scap * 4, false) ||
            !gbuf_make(&g->nodes, (VkDeviceSize)g->scap * GK_BLOCK_NODES * 16, false) ||
            !gbuf_make(&g->segs, (VkDeviceSize)g->scap * 16, false))
            return false;
        g->overflow = false;
        ch = true;
    }
    if (!g->ctr.buf && !gbuf_make(&g->ctr, 64, false)) return false;
    if (!g->fb.buf) {
        if (!gbuf_make(&g->fb, FB_BYTES, false)) return false;
        ch = true;
    }
    // the sizes are kept only once every buffer exists: out of GPU memory, a buffer left null was copied from next step
    // (the driver crashed: several terrains at once)
    if (g->ncols != ncols || g->ntiles != ntiles || !g->coln.buf || !g->rb.buf) {
        g->ncols = g->ntiles = -1;
        if (!gbuf_make(&g->coln, (VkDeviceSize)ncols * 4, false) || !gbuf_make(&g->colvol, (VkDeviceSize)ncols * 4, false) ||
            !gbuf_make(&g->tspeed, (VkDeviceSize)ntiles * 4, false) || !gbuf_make(&g->settle, (VkDeviceSize)ntiles * 4, true) ||
            !gbuf_make(&g->heights, (VkDeviceSize)ncols * 4, true) || !gbuf_make(&g->coltop, (VkDeviceSize)ncols * 4, false) ||
            !gbuf_make(&g->rb, 64 + (VkDeviceSize)(3 * ncols + ntiles) * 4 + FB_BYTES, true))
            return false;
        g->ncols = ncols;
        g->ntiles = ntiles;
        ch = true;
    }
    if (!gbuf_fit(&g->world, (VkDeviceSize)d->world_count * 4, true, &ch)) return false;
    int gc = g->grain_cap ? g->grain_cap : 65536;
    int want_g = (d->gs.show == GRAN_SHOW_ALL ? particles : particles / 4) + 4096;
    if (g->grain_need + g->grain_need / 4 > want_g) want_g = g->grain_need + g->grain_need / 4;
    while (gc < want_g) gc *= 2;
    if (gc > g->grain_cap || !g->grains.buf) {
        g->grain_cap = gc;
        if (!gbuf_make(&g->grains, (VkDeviceSize)gc * 16, true)) return false;
        ch = true;
    }
    if (ch) g->sets_dirty = true;
    if (g->sets_dirty) write_sets(g);
    return g->set[0] != VK_NULL_HANDLE;
}

// ---------------------------------------------------------------------------
// A frame
// ---------------------------------------------------------------------------

bool ggpu_step(GranularDomain* d, int substeps, float dt, GranularStepStats* st) {
    if (!g_dev.ok) return false;
    GranularGpuDomain* g = domain_get(d);
    if (!g) return false;
    if (!d->on_gpu) d->gpu_count = 0; // everything in the CPU copy goes up
    int pending = d->count, total = d->gpu_count + pending;
    if (!domain_fit(d, g, total)) return false;
    memcpy(g->world.map, d->world, sizeof(float) * (size_t)d->world_count);
    if (pending) {
        bool ch = false;
        if (!gbuf_fit(&g->stage, (VkDeviceSize)pending * PSTRIDE, true, &ch)) return false;
        memcpy(g->stage.map, d->p, (size_t)pending * PSTRIDE);
    }
    begin_cmd();
    if (pending) {
        VkBufferCopy cp = { 0, (VkDeviceSize)d->gpu_count * PSTRIDE, (VkDeviceSize)pending * PSTRIDE };
        vkCmdCopyBuffer(g_dev.cmd, g->stage.buf, g->part[g->cur].buf, 1, &cp);
        barrier();
    }
    vkCmdBindDescriptorSets(g_dev.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_dev.layout, 0, 1, &g->set[g->cur], 0, NULL);
    vkCmdFillBuffer(g_dev.cmd, g->ctr.buf, 0, 64, 0);
    vkCmdFillBuffer(g_dev.cmd, g->fb.buf, 0, FB_BYTES, 0);
    barrier();
    if (g_dev.query) {
        vkCmdResetQueryPool(g_dev.cmd, g_dev.query, 0, 16);
        vkCmdWriteTimestamp(g_dev.cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, g_dev.query, 0);
    }
    PushC pc = { dt, 0.0f, total, g->hcap - 1, g->scap, d->nx * d->ny, d->tx * d->ty, d->tx, d->gs.show, g->grain_cap,
                 d->spacing * 0.5f * d->gs.grain_scale, 0 };
    // TLENDER_GRAN_PROFILE: the passes of the first substep timed one by one
    static int profile = -1;
    if (profile < 0) profile = getenv("TLENDER_GRAN_PROFILE") != NULL;
#define PROF(k) \
    if (profile && s == 0 && g_dev.query) vkCmdWriteTimestamp(g_dev.cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, g_dev.query, 2 + (k))
    for (int s = 0; s < substeps && total; s++) {
        pc.t = (float)(s + 1) / (float)substeps;
        pc.sorting = s == 0; // the particles sorted by block once per frame
        PROF(0);
        dispatch(0, &pc, (uint32_t)(g->hcap > g->scap ? g->hcap : g->scap));
        barrier();
        PROF(1);
        dispatch(1, &pc, (uint32_t)total);
        barrier();
        if (s == 0) {
            dispatch(10, &pc, (uint32_t)total);
            barrier();
            dispatch(11, &pc, 64);
            barrier();
            dispatch(12, &pc, (uint32_t)total);
            barrier();
        }
        PROF(2);
        dispatch(2, &pc, 1);
        barrier();
        dispatch_blocks(3, &pc, g, 4);
        barrier();
        PROF(3);
        dispatch_blocks(13, &pc, g, 7);
        barrier();
        PROF(4);
        dispatch_blocks(5, &pc, g, 4);
        barrier();
        PROF(5);
        dispatch_blocks(14, &pc, g, 7);
        barrier();
        PROF(6);
    }
#undef PROF
    if (g_dev.query) vkCmdWriteTimestamp(g_dev.cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, g_dev.query, 1);
    int ncols = d->nx * d->ny, ntiles = d->tx * d->ty;
    dispatch(7, &pc, (uint32_t)(ncols > ntiles ? ncols : ntiles));
    barrier();
    dispatch(8, &pc, (uint32_t)total);
    barrier();
    VkBufferCopy c0 = { 0, 0, 64 };
    VkBufferCopy c1 = { 0, 64, (VkDeviceSize)ncols * 4 };
    VkBufferCopy c2 = { 0, 64 + (VkDeviceSize)ncols * 4, (VkDeviceSize)ncols * 4 };
    VkBufferCopy c3 = { 0, 64 + (VkDeviceSize)ncols * 8, (VkDeviceSize)ntiles * 4 };
    vkCmdCopyBuffer(g_dev.cmd, g->ctr.buf, g->rb.buf, 1, &c0);
    vkCmdCopyBuffer(g_dev.cmd, g->coln.buf, g->rb.buf, 1, &c1);
    vkCmdCopyBuffer(g_dev.cmd, g->colvol.buf, g->rb.buf, 1, &c2);
    vkCmdCopyBuffer(g_dev.cmd, g->tspeed.buf, g->rb.buf, 1, &c3);
    VkBufferCopy c4 = { 0, 64 + (VkDeviceSize)ncols * 8 + (VkDeviceSize)ntiles * 4, (VkDeviceSize)ncols * 4 };
    vkCmdCopyBuffer(g_dev.cmd, g->coltop.buf, g->rb.buf, 1, &c4);
    size_t fb_at = 64 + (size_t)ncols * 12 + (size_t)ntiles * 4;
    VkBufferCopy c5 = { 0, (VkDeviceSize)fb_at, FB_BYTES };
    vkCmdCopyBuffer(g_dev.cmd, g->fb.buf, g->rb.buf, 1, &c5);
    if (!submit_wait()) return false;
    const unsigned char* rb = g->rb.map;
    uint32_t ctr[16];
    memcpy(ctr, rb, sizeof ctr);
    memcpy(d->col_n, rb + 64, (size_t)ncols * 4);
    memcpy(d->col_vol, rb + 64 + (size_t)ncols * 4, (size_t)ncols * 4);
    memcpy(d->tile_speed, rb + 64 + (size_t)ncols * 8, (size_t)ntiles * 4);
    memcpy(d->col_top, rb + 64 + (size_t)ncols * 8 + (size_t)ntiles * 4, (size_t)ncols * 4);
    for (int k = 0; k < d->fb_count; k++) // 64-bit sums as (lo, hi) uints
        for (int q = 0; q < GK_FB_SUMS; q++) {
            uint32_t lohi[2];
            memcpy(lohi, rb + fb_at + ((size_t)k * GK_FB_SUMS + q) * 8, 8);
            d->fb[k][q] = (int64_t)(((uint64_t)lohi[1] << 32) | lohi[0]);
        }
    if (ctr[1]) {
        g->overflow = true;
        fprintf(stderr, "[Tlender] terreno: a grade passou de %d blocos; dobrando para o próximo quadro\n", g->scap);
    }
    if (st) {
        st->blocks = (int)(ctr[0] < (uint32_t)g->scap ? ctr[0] : (uint32_t)g->scap);
        st->gpu = true;
        if (g_dev.query) {
            uint64_t ts[2];
            if (vkGetQueryPoolResults(g_dev.device, g_dev.query, 0, 2, sizeof ts, ts, sizeof ts[0], VK_QUERY_RESULT_64_BIT) == VK_SUCCESS)
                st->ms_gpu = (double)(ts[1] - ts[0]) * g_dev.ts_ns * 1e-6;
        if (profile && g_dev.query) {
            uint64_t tp[7];
            if (vkGetQueryPoolResults(g_dev.device, g_dev.query, 2, 7, sizeof tp, tp, sizeof tp[0], VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
                static const char* names[6] = { "limpar hash", "blocos+ordenar", "args+limpar nós", "P2G", "grade", "G2P" };
                printf("    perfil do subpasso (%d partículas, %u blocos):", total, ctr[0]);
                for (int k = 0; k < 6; k++) printf(" %s %.3f ms;", names[k], (double)(tp[k + 1] - tp[k]) * g_dev.ts_ns * 1e-6);
                printf("\n");
            }
        }
        }
    }
    d->gpu_count = total;
    d->count = 0;
    d->on_gpu = true;
    return true;
}

bool ggpu_finish_frame(GranularDomain* d, const uint8_t* settle_tiles) {
    GranularGpuDomain* g = d->gpu;
    if (!g_dev.ok || !g || !d->on_gpu) return false;
    int ntiles = d->tx * d->ty, ncols = d->nx * d->ny;
    uint32_t* st = g->settle.map;
    for (int t = 0; t < ntiles; t++) st[t] = settle_tiles[t];
    memcpy(g->heights.map, d->height, (size_t)ncols * 4);
    // the bed in the world buffer is still this frame's (the compaction reads only the header)
    // the copy to the other buffer only when something goes (a tile settled) or every 16 frames (the ones that left the
    // terrain); otherwise the pass only lists the grains
    bool compact = (d->frames & 15u) == 0;
    for (int t = 0; t < ntiles && !compact; t++) compact = settle_tiles[t] != 0;
    PushC pc = { 0.0f, 0.0f, d->gpu_count, g->hcap - 1, g->scap, ncols, ntiles, d->tx, d->gs.show, g->grain_cap,
                 d->spacing * 0.5f * d->gs.grain_scale, compact ? 1 : 0 };
    begin_cmd();
    vkCmdBindDescriptorSets(g_dev.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_dev.layout, 0, 1, &g->set[g->cur], 0, NULL);
    dispatch(9, &pc, (uint32_t)d->gpu_count);
    barrier();
    VkBufferCopy c0 = { 0, 0, 64 };
    vkCmdCopyBuffer(g_dev.cmd, g->ctr.buf, g->rb.buf, 1, &c0);
    if (!submit_wait()) return false;
    uint32_t ctr[16];
    memcpy(ctr, g->rb.map, sizeof ctr);
    if (compact) {
        g->cur = 1 - g->cur;
        d->gpu_count = (int)ctr[2];
    }
    int grains = (int)(ctr[3] < (uint32_t)g->grain_cap ? ctr[3] : (uint32_t)g->grain_cap);
    g->grain_need = (int)ctr[3]; // the next frame's buffer fits them (domain_fit)
    if (grains > d->grain_cap) {
        float* gr = realloc(d->grains, sizeof(float) * 4 * (size_t)grains);
        if (!gr) grains = d->grain_cap;
        else {
            d->grains = gr;
            d->grain_cap = grains;
        }
    }
    if (d->gs.show == GRAN_SHOW_NONE) grains = 0;
    if (grains) memcpy(d->grains, g->grains.map, (size_t)grains * 16);
    d->grain_count = grains;
    return true;
}

bool ggpu_download(GranularDomain* d) {
    GranularGpuDomain* g = d->gpu;
    if (!d->on_gpu) return true;
    if (!g_dev.ok || !g) {
        d->on_gpu = false;
        d->gpu_count = 0;
        return false;
    }
    int n = d->gpu_count, pending = d->count;
    if (!gd_reserve(d, n + pending)) return false;
    if (n) {
        if (!gbuf_fit(&g->stage, (VkDeviceSize)n * PSTRIDE, true, NULL)) return false;
        begin_cmd();
        VkBufferCopy cp = { 0, 0, (VkDeviceSize)n * PSTRIDE };
        vkCmdCopyBuffer(g_dev.cmd, g->part[g->cur].buf, g->stage.buf, 1, &cp);
        if (!submit_wait()) return false;
        if (pending) memmove(d->p + (size_t)n * GKP_FLOATS, d->p, (size_t)pending * PSTRIDE);
        memcpy(d->p, g->stage.map, (size_t)n * PSTRIDE);
    }
    d->count = n + pending;
    d->gpu_count = 0;
    d->on_gpu = false;
    return true;
}

bool ggpu_read(GranularDomain* d, float* out) {
    GranularGpuDomain* g = d->gpu;
    if (!d->on_gpu || !g_dev.ok || !g) return false;
    int n = d->gpu_count;
    if (!n) return true;
    if (!gbuf_fit(&g->stage, (VkDeviceSize)n * PSTRIDE, true, NULL)) return false;
    begin_cmd();
    VkBufferCopy cp = { 0, 0, (VkDeviceSize)n * PSTRIDE };
    vkCmdCopyBuffer(g_dev.cmd, g->part[g->cur].buf, g->stage.buf, 1, &cp);
    if (!submit_wait()) return false;
    memcpy(out, g->stage.map, (size_t)n * PSTRIDE);
    return true;
}

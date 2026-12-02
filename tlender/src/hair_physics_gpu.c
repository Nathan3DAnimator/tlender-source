// The realistic hair solver on the GPU (hair_physics_internal.h): shaders/hair_sim.comp runs the kernel of
// hair_sim_kernel.h. The device is the app's (attached by the renderer) or the tests'; a frame is one command
// buffer (the uploads, the field's build, the substeps' grid and strands, the positions copied back), submitted and
// waited for: the scene's evaluation gets the frame's guides at once, as from the CPU.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hair_physics_internal.h"
#include "kernel/particle_kernel.h"
#include "platform.h"

static const uint32_t hair_sim_spv[] =
#include "hair_sim.comp.inc"
    ;

#define NB 14
enum { B_PAR = 0, B_START, B_REST, B_TGT, B_ROOT, B_POS, B_PREV, B_GRID, B_SDFU, B_SDF, B_VERTS, B_TRIS, B_PKS, B_PKW };

typedef struct HpPush {
    int mode, count, k, pad;
} HpPush;

typedef struct HpDev {
    bool attached, init, failed;
    uint32_t gen;       // bumped on every attach: a solver's GPU objects of another device are let go
    VkPhysicalDevice gpu;
    VkDevice device;
    VkQueue queue;
    uint32_t family;
    VkPhysicalDeviceMemoryProperties mem;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout layout;
    VkPipeline pipe;
    VkCommandPool pool;
} HpDev;

static HpDev g_dev;

typedef struct HpBuf {
    VkBuffer buf;
    VkDeviceMemory mem;
    VkDeviceSize size;
    void* map;
} HpBuf;

struct HpGpu {
    HpBuf dev[NB];      // device local
    HpBuf stage;        // the frame's uploads
    HpBuf back;         // the positions read back
    VkDescriptorPool dpool;
    VkDescriptorSet set;
    VkCommandBuffer cmd;
    VkFence fence;
    uint64_t phys_key;  // what the world buffer holds
    const float* phys_ptr;
    int phys_count;
    uint64_t surf_key, topo_key;
    bool have_surf;
    VkBuffer sdf_bound; // S2: what binding NB points at
    HpBuf sdf_none;     // an empty set of GPU colliders
    uint32_t gen;
};

void hair_sim_gpu_attach(VkPhysicalDevice gpu, VkDevice device, VkQueue queue, uint32_t family) {
    static uint32_t gen;
    if (g_dev.attached && g_dev.device == device && g_dev.queue == queue) return;
    hair_sim_gpu_detach();
    memset(&g_dev, 0, sizeof g_dev);
    g_dev.gen = ++gen;
    g_dev.attached = gpu && device && queue;
    g_dev.gpu = gpu;
    g_dev.device = device;
    g_dev.queue = queue;
    g_dev.family = family;
}

// The solvers' states keep their GPU objects; they are let go here only with the device (scene_clear frees the states
// first in the app and the tests).
void hair_sim_gpu_detach(void) {
    if (g_dev.init) {
        vkDeviceWaitIdle(g_dev.device);
        if (g_dev.pipe) vkDestroyPipeline(g_dev.device, g_dev.pipe, NULL);
        if (g_dev.layout) vkDestroyPipelineLayout(g_dev.device, g_dev.layout, NULL);
        if (g_dev.dsl) vkDestroyDescriptorSetLayout(g_dev.device, g_dev.dsl, NULL);
        if (g_dev.pool) vkDestroyCommandPool(g_dev.device, g_dev.pool, NULL);
    }
    memset(&g_dev, 0, sizeof g_dev);
}

static bool dev_init(void) {
    if (g_dev.init) return true;
    if (!g_dev.attached || g_dev.failed) return false;
    g_dev.failed = true;
    vkGetPhysicalDeviceMemoryProperties(g_dev.gpu, &g_dev.mem);
    VkCommandPoolCreateInfo pi = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
    pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pi.queueFamilyIndex = g_dev.family;
    if (vkCreateCommandPool(g_dev.device, &pi, NULL, &g_dev.pool) != VK_SUCCESS) return false;
    VkDescriptorSetLayoutBinding b[NB + 1]; // + the GPU colliders' set (S2)
    for (int i = 0; i < NB + 1; i++)
        b[i] = (VkDescriptorSetLayoutBinding){ (uint32_t)i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL };
    VkDescriptorSetLayoutCreateInfo li = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    li.bindingCount = NB + 1;
    li.pBindings = b;
    if (vkCreateDescriptorSetLayout(g_dev.device, &li, NULL, &g_dev.dsl) != VK_SUCCESS) return false;
    VkPushConstantRange pr = { VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(HpPush) };
    VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    pli.setLayoutCount = 1;
    pli.pSetLayouts = &g_dev.dsl;
    pli.pushConstantRangeCount = 1;
    pli.pPushConstantRanges = &pr;
    if (vkCreatePipelineLayout(g_dev.device, &pli, NULL, &g_dev.layout) != VK_SUCCESS) return false;
    VkShaderModuleCreateInfo mi = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    mi.codeSize = sizeof hair_sim_spv;
    mi.pCode = hair_sim_spv;
    VkShaderModule m;
    if (vkCreateShaderModule(g_dev.device, &mi, NULL, &m) != VK_SUCCESS) return false;
    VkComputePipelineCreateInfo ci = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
    ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    ci.stage.module = m;
    ci.stage.pName = "main";
    ci.layout = g_dev.layout;
    VkResult r = vkCreateComputePipelines(g_dev.device, VK_NULL_HANDLE, 1, &ci, NULL, &g_dev.pipe);
    vkDestroyShaderModule(g_dev.device, m, NULL);
    if (r != VK_SUCCESS) return false;
    g_dev.failed = false;
    g_dev.init = true;
    return true;
}

bool hp_gpu_available(void) { return g_dev.attached && !g_dev.failed; }

static void buf_free(HpBuf* b) {
    if (b->map) vkUnmapMemory(g_dev.device, b->mem);
    if (b->buf) vkDestroyBuffer(g_dev.device, b->buf, NULL);
    if (b->mem) vkFreeMemory(g_dev.device, b->mem, NULL);
    memset(b, 0, sizeof *b);
}

static bool buf_make(HpBuf* b, VkDeviceSize size, VkBufferUsageFlags usage, bool host) {
    memset(b, 0, sizeof *b);
    if (size < 64) size = 64;
    VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    bi.size = size;
    bi.usage = usage;
    bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(g_dev.device, &bi, NULL, &b->buf) != VK_SUCCESS) return false;
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(g_dev.device, b->buf, &req);
    VkMemoryPropertyFlags want = host ? VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
                                      : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    uint32_t type = UINT32_MAX;
    if (host) // cached host memory reads back faster
        for (uint32_t i = 0; i < g_dev.mem.memoryTypeCount && type == UINT32_MAX; i++)
            if ((req.memoryTypeBits & (1u << i)) &&
                (g_dev.mem.memoryTypes[i].propertyFlags & (want | VK_MEMORY_PROPERTY_HOST_CACHED_BIT)) == (want | VK_MEMORY_PROPERTY_HOST_CACHED_BIT))
                type = i;
    for (uint32_t i = 0; i < g_dev.mem.memoryTypeCount && type == UINT32_MAX; i++)
        if ((req.memoryTypeBits & (1u << i)) && (g_dev.mem.memoryTypes[i].propertyFlags & want) == want) type = i;
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = type;
    if (type == UINT32_MAX || vkAllocateMemory(g_dev.device, &ai, NULL, &b->mem) != VK_SUCCESS) {
        vkDestroyBuffer(g_dev.device, b->buf, NULL);
        b->buf = VK_NULL_HANDLE;
        return false;
    }
    vkBindBufferMemory(g_dev.device, b->buf, b->mem, 0);
    b->size = size;
    if (host && vkMapMemory(g_dev.device, b->mem, 0, size, 0, &b->map) != VK_SUCCESS) {
        buf_free(b);
        return false;
    }
    return true;
}

// A device buffer of at least `size` (grown by half again); true when it is new (the descriptor set changes).
static bool dev_fit(HpGpu* g, int i, VkDeviceSize size, bool* changed) {
    if (g->dev[i].buf && g->dev[i].size >= size) return true;
    buf_free(&g->dev[i]);
    *changed = true;
    return buf_make(&g->dev[i], size + size / 2,
                    VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT, false);
}

// S2: the colliders of the next frames as signed distance grids made on the GPU (sdf_gpu.h's set buffer; the caller
// keeps it alive and unchanged while a frame runs: hp_gpu_frame waits for its own).
static VkBuffer g_sdf_set;
void hp_gpu_set_colliders(VkBuffer set) { g_sdf_set = set; }
bool hp_gpu_has_colliders(void) { return g_sdf_set != VK_NULL_HANDLE; }

void hp_gpu_destroy(HpGpu* g) {
    if (!g) return;
    if (g_dev.init && g->gen == g_dev.gen) {
        if (g->fence) vkWaitForFences(g_dev.device, 1, &g->fence, VK_TRUE, UINT64_MAX);
        for (int i = 0; i < NB; i++) buf_free(&g->dev[i]);
        buf_free(&g->sdf_none);
        buf_free(&g->stage);
        buf_free(&g->back);
        if (g->dpool) vkDestroyDescriptorPool(g_dev.device, g->dpool, NULL);
        if (g->cmd) vkFreeCommandBuffers(g_dev.device, g_dev.pool, 1, &g->cmd);
        if (g->fence) vkDestroyFence(g_dev.device, g->fence, NULL);
    }
    free(g);
}

HpGpu* hp_gpu_create(const HpState* st) {
    (void)st;
    if (!dev_init()) return NULL;
    HpGpu* g = calloc(1, sizeof *g);
    if (!g) return NULL;
    g->gen = g_dev.gen;
    VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, NB + 1 };
    VkDescriptorPoolCreateInfo dpi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    dpi.maxSets = 1;
    dpi.poolSizeCount = 1;
    dpi.pPoolSizes = &ps;
    bool ok = vkCreateDescriptorPool(g_dev.device, &dpi, NULL, &g->dpool) == VK_SUCCESS;
    VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
    ai.descriptorPool = g->dpool;
    ai.descriptorSetCount = 1;
    ai.pSetLayouts = &g_dev.dsl;
    ok = ok && vkAllocateDescriptorSets(g_dev.device, &ai, &g->set) == VK_SUCCESS;
    VkCommandBufferAllocateInfo ci = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
    ci.commandPool = g_dev.pool;
    ci.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ci.commandBufferCount = 1;
    ok = ok && vkAllocateCommandBuffers(g_dev.device, &ci, &g->cmd) == VK_SUCCESS;
    VkFenceCreateInfo fi = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    ok = ok && vkCreateFence(g_dev.device, &fi, NULL, &g->fence) == VK_SUCCESS;
    if (!ok) {
        hp_gpu_destroy(g);
        return NULL;
    }
    return g;
}

// The stage's room: the uploads of the frame are packed one after the other (16 byte aligned), each copied to its
// buffer at the start of the command buffer.
typedef struct Upload {
    int buf;
    VkDeviceSize src, size;
} Upload;

static void barrier(VkCommandBuffer cmd) {
    VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
    mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
}

static void dispatch(VkCommandBuffer cmd, int mode, int count, int k) {
    if (count <= 0) return;
    HpPush pc = { mode, count, k, 0 };
    vkCmdPushConstants(cmd, g_dev.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
    uint32_t groups = ((uint32_t)count + 63u) / 64u, gx = groups < 65535u ? groups : 65535u;
    vkCmdDispatch(cmd, gx, (groups + gx - 1) / gx, 1);
    barrier(cmd);
}

bool hp_gpu_frame(HpGpu* g, HpState* st, int substeps, bool sdf, bool grid) {
    if (!g || !g_dev.init || g->gen != g_dev.gen) return false;
    size_t n = st->n ? st->n : 1, nc = st->curves ? st->curves : 1;
    size_t gcells = grid ? (size_t)st->par[HSP_GRID_RES] * (size_t)st->par[HSP_GRID_RES + 1] * (size_t)st->par[HSP_GRID_RES + 2] : 1;
    size_t scells = sdf ? (size_t)st->par[HSP_SDF_RES] * (size_t)st->par[HSP_SDF_RES + 1] * (size_t)st->par[HSP_SDF_RES + 2] : 1;
    static float pk_sys[PKS_HEADER];
    if (pk_sys[PKS_WEIGHTS] == 0.0f)
        for (int k = 0; k < PK_FIELD_COUNT; k++) pk_sys[PKS_WEIGHTS + k] = 1.0f;
    static const float empty_world[PKW_HEADER];
    const float* world = st->phys && st->phys_count >= PKW_HEADER ? st->phys : empty_world;
    int world_count = st->phys && st->phys_count >= PKW_HEADER ? st->phys_count : PKW_HEADER;
    uint64_t wkey = st->phys ? st->phys_key ^ ((uint64_t)world_count << 40) : 1;
    // Sizes of the device buffers
    VkDeviceSize sizes[NB] = {
        sizeof(float) * HSP_SIZE, sizeof(uint32_t) * (nc + 1), sizeof(float) * HSR_SIZE * n, sizeof(float) * HST_SIZE * n,
        sizeof(float) * 8 * nc, sizeof(float) * 4 * n, sizeof(float) * 4 * n, sizeof(int32_t) * (4 * gcells + HS_GRID_HEAD),
        sizeof(uint32_t) * 2 * scells, sizeof(float) * scells, sizeof(float) * 3 * (st->vert_count ? st->vert_count : 1),
        sizeof(uint32_t) * 3 * (st->tri_count ? st->tri_count : 1), sizeof(float) * PKS_HEADER, sizeof(float) * (size_t)world_count
    };
    bool changed = false;
    for (int i = 0; i < NB; i++)
        if (!dev_fit(g, i, sizes[i], &changed)) return false;
    if (changed) { // a buffer is new: everything that lives on the GPU goes up again, and the set points at them
        st->upload_state = st->upload_rest = true;
        g->phys_key = 0, g->have_surf = false;
        for (int i = 0; i < NB; i++) {
            VkDescriptorBufferInfo info = { g->dev[i].buf, 0, VK_WHOLE_SIZE };
            VkWriteDescriptorSet w = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
            w.dstSet = g->set;
            w.dstBinding = (uint32_t)i;
            w.descriptorCount = 1;
            w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            w.pBufferInfo = &info;
            vkUpdateDescriptorSets(g_dev.device, 1, &w, 0, NULL);
        }
    }
    { // S2: the GPU colliders' set of this frame (hp_gpu_set_colliders), or an empty one
        if (!g->sdf_none.buf) {
            if (!buf_make(&g->sdf_none, 64, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true)) return false;
            memset(g->sdf_none.map, 0, 64);
        }
        VkBuffer want = g_sdf_set ? g_sdf_set : g->sdf_none.buf;
        if (g->sdf_bound != want) {
            VkDescriptorBufferInfo info = { want, 0, VK_WHOLE_SIZE };
            VkWriteDescriptorSet w = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
            w.dstSet = g->set;
            w.dstBinding = NB;
            w.descriptorCount = 1;
            w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            w.pBufferInfo = &info;
            vkUpdateDescriptorSets(g_dev.device, 1, &w, 0, NULL);
            g->sdf_bound = want;
        }
    }
    // The uploads
    Upload up[NB];
    int nup = 0;
    VkDeviceSize total = 0;
#define ADD(b, sz) (up[nup].buf = (b), up[nup].src = total, up[nup].size = (sz), total += ((sz) + 15) & ~(VkDeviceSize)15, nup++)
    ADD(B_PAR, sizes[B_PAR]);
    ADD(B_TGT, sizeof(float) * HST_SIZE * st->n);
    ADD(B_ROOT, sizeof(float) * 8 * st->curves);
    if (st->upload_rest) {
        ADD(B_START, sizeof(uint32_t) * (st->curves + 1));
        ADD(B_REST, sizeof(float) * HSR_SIZE * st->n);
        ADD(B_PKS, sizeof pk_sys);
    }
    if (st->upload_state) {
        ADD(B_POS, sizeof(float) * 4 * st->n);
        ADD(B_PREV, sizeof(float) * 4 * st->n);
    }
    bool world_up = g->phys_key != wkey || g->phys_ptr != world || g->phys_count != world_count;
    if (world_up) ADD(B_PKW, sizeof(float) * (size_t)world_count);
    bool verts_up = sdf && (!g->have_surf || g->surf_key != st->surf_key);
    bool tris_up = sdf && (!g->have_surf || g->topo_key != st->surf_topo);
    if (verts_up) ADD(B_VERTS, sizeof(float) * 3 * st->vert_count);
    if (tris_up) ADD(B_TRIS, sizeof(uint32_t) * 3 * st->tri_count);
#undef ADD
    if (!g->stage.buf || g->stage.size < total) {
        buf_free(&g->stage);
        if (!buf_make(&g->stage, total + total / 2, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true)) return false;
    }
    VkDeviceSize back_size = sizeof(float) * 8 * st->n;
    if (!g->back.buf || g->back.size < back_size) {
        buf_free(&g->back);
        if (!buf_make(&g->back, back_size, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true)) return false;
    }
    for (int u = 0; u < nup; u++) {
        void* dst = (char*)g->stage.map + up[u].src;
        const void* src = NULL;
        switch (up[u].buf) {
        case B_PAR: src = st->par; break;
        case B_TGT: src = st->tgt; break;
        case B_ROOT: src = st->root; break;
        case B_START: src = st->start; break;
        case B_REST: src = st->rest; break;
        case B_PKS: src = pk_sys; break;
        case B_POS: src = st->pos; break;
        case B_PREV: src = st->prev; break;
        case B_PKW: src = world; break;
        case B_VERTS: src = st->verts; break;
        case B_TRIS: src = st->tris; break;
        }
        if (src && up[u].size) memcpy(dst, src, (size_t)up[u].size);
    }
    VkCommandBuffer cmd = g->cmd;
    vkResetCommandBuffer(cmd, 0);
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &bi);
    for (int u = 0; u < nup; u++) {
        if (!up[u].size) continue;
        VkBufferCopy c = { up[u].src, 0, up[u].size };
        vkCmdCopyBuffer(cmd, g->stage.buf, g->dev[up[u].buf].buf, 1, &c);
    }
    barrier(cmd);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_dev.pipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_dev.layout, 0, 1, &g->set, 0, NULL);
    if (sdf) {
        dispatch(cmd, 0, (int)(2 * scells), 0);
        dispatch(cmd, 1, (int)st->tri_count, 0);
        dispatch(cmd, 2, (int)st->tri_count, 0);
        dispatch(cmd, 3, (int)scells, 0);
    }
    for (int k = 0; k < substeps; k++) {
        if (grid) {
            dispatch(cmd, 4, (int)(4 * gcells + HS_GRID_HEAD), k);
            dispatch(cmd, 5, (int)st->n, k);
        }
        dispatch(cmd, 6, (int)st->curves, k);
    }
    VkBufferCopy c0 = { 0, 0, sizeof(float) * 4 * st->n }, c1 = { 0, sizeof(float) * 4 * st->n, sizeof(float) * 4 * st->n };
    vkCmdCopyBuffer(cmd, g->dev[B_POS].buf, g->back.buf, 1, &c0);
    vkCmdCopyBuffer(cmd, g->dev[B_PREV].buf, g->back.buf, 1, &c1);
    VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
    mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    vkEndCommandBuffer(cmd);
    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    vkResetFences(g_dev.device, 1, &g->fence);
    if (vkQueueSubmit(g_dev.queue, 1, &si, g->fence) != VK_SUCCESS) return false;
    if (vkWaitForFences(g_dev.device, 1, &g->fence, VK_TRUE, 10ull * 1000000000ull) != VK_SUCCESS) return false;
    memcpy(st->pos, g->back.map, sizeof(float) * 4 * st->n);
    memcpy(st->prev, (const char*)g->back.map + sizeof(float) * 4 * st->n, sizeof(float) * 4 * st->n);
    st->upload_state = st->upload_rest = false;
    g->phys_key = wkey, g->phys_ptr = world, g->phys_count = world_count;
    if (sdf) g->have_surf = true, g->surf_key = st->surf_key, g->topo_key = st->surf_topo;
    return true;
}

bool hp_gpu_current(const HpGpu* g) { return g && g_dev.init && g->gen == g_dev.gen; }

VkDevice hair_sim_gpu_device(void) { return g_dev.attached ? g_dev.device : VK_NULL_HANDLE; }

#include "particles_gpu.h"
#include "gpu_pipeline_cache.h"

#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kernel/particle_kernel.h"
#include "platform.h"
#include "scene.h"

static const uint32_t particles_comp_spv[] =
#include "particles.comp.inc"
    ;
static const uint32_t particles_contact_spv[] =
#include "particles_contact.comp.inc"
    ;

#define NO_FRAME (-1e30f)
#define BINDINGS 12 // 0 sys, 1 world, 2-5 state, 6 display, 7 pick list, 8-11 the contacts' grid, items, cells, aux

typedef struct PBuf {
    VkBuffer buf;
    VkDeviceMemory mem;
    VkDeviceSize size;
    void* map;
} PBuf;

typedef struct PartGpuDead {
    PBuf b;
    uint64_t frame;
} PartGpuDead;

typedef struct Checkpoint {
    int frame;
    PBuf state[4];
} Checkpoint;

struct PartGpuSys {
    uint32_t uid;
    int count;
    bool rot;
    PBuf state[4];               // pos, vel, rot, ave (device)
    PBuf sys[PART_GPU_SLOTS];    // host
    PBuf world[PART_GPU_SLOTS];
    PBuf disp[PART_GPU_SLOTS];
    PBuf stage[PART_GPU_SLOTS];  // CPU state uploads
    // collisions between particles (particles_contact.comp): the grid (starts, cursors, block sums), the items, the
    // cells and the snapshots; sized by the count and the hash table
    PBuf col[4];
    int col_hash;
    // the display's pick list (particles grouped by the object they show, Collection render): device, made on the CPU
    PBuf pick;
    uint64_t pick_key;
    uint32_t pick_start[TL_PART_MAX_PICK + 1];
    int pick_objects;
    uint64_t sys_key[PART_GPU_SLOTS], world_key[PART_GPU_SLOTS];
    VkDescriptorSet set[PART_GPU_SLOTS];
    bool set_dirty[PART_GPU_SLOTS];
    float frame;                 // the frame of the GPU state (NO_FRAME: none)
    int step;
    bool from_cpu;               // the state came from the CPU (upload)
    uint32_t cpu_serial;         // the CPU state uploaded
    Checkpoint* cps;
    int cp_count, cp_cap, cp_every;
    bool seen;                   // touched this frame (systems that left are freed)
};

// ---------------------------------------------------------------------------
// Buffers
// ---------------------------------------------------------------------------

static uint32_t find_mem(const PartGpuDevice* d, uint32_t bits, VkMemoryPropertyFlags props) {
    for (uint32_t i = 0; i < d->mem.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (d->mem.memoryTypes[i].propertyFlags & props) == props) return i;
    return UINT32_MAX;
}

static bool pbuf_create(PartGpuDevice* d, PBuf* b, VkDeviceSize size, bool host, VkBufferUsageFlags usage) {
    memset(b, 0, sizeof *b);
    if (size < 16) size = 16;
    VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    bi.size = size;
    bi.usage = usage;
    if (vkCreateBuffer(d->device, &bi, NULL, &b->buf) != VK_SUCCESS) return false;
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(d->device, b->buf, &req);
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = find_mem(d, req.memoryTypeBits,
                                  host ? VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
                                       : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (ai.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(d->device, &ai, NULL, &b->mem) != VK_SUCCESS) {
        vkDestroyBuffer(d->device, b->buf, NULL);
        memset(b, 0, sizeof *b);
        return false;
    }
    vkBindBufferMemory(d->device, b->buf, b->mem, 0);
    if (host && vkMapMemory(d->device, b->mem, 0, VK_WHOLE_SIZE, 0, &b->map) != VK_SUCCESS) {
        vkFreeMemory(d->device, b->mem, NULL);
        vkDestroyBuffer(d->device, b->buf, NULL);
        memset(b, 0, sizeof *b);
        return false;
    }
    b->size = size;
    return true;
}

static void pbuf_destroy_now(PartGpuDevice* d, PBuf* b) {
    if (b->map) vkUnmapMemory(d->device, b->mem);
    if (b->buf) vkDestroyBuffer(d->device, b->buf, NULL);
    if (b->mem) vkFreeMemory(d->device, b->mem, NULL);
    memset(b, 0, sizeof *b);
}

// Freed after the frames in flight are done with it
static void pbuf_release(PartGpuDevice* d, PBuf* b) {
    if (!b->buf) return;
    if (d->dead_count == d->dead_cap) {
        int cap = d->dead_cap ? d->dead_cap * 2 : 32;
        PartGpuDead* nd = realloc(d->dead, sizeof *nd * (size_t)cap);
        if (!nd) {
            vkDeviceWaitIdle(d->device);
            pbuf_destroy_now(d, b);
            return;
        }
        d->dead = nd;
        d->dead_cap = cap;
    }
    d->dead[d->dead_count].b = *b;
    d->dead[d->dead_count].frame = d->frame;
    d->dead_count++;
    memset(b, 0, sizeof *b);
}

void part_gpu_collect(PartGpuDevice* d, uint32_t frames) {
    int w = 0;
    for (int i = 0; i < d->dead_count; i++) {
        if (d->dead[i].frame + frames <= d->frame) pbuf_destroy_now(d, &d->dead[i].b);
        else d->dead[w++] = d->dead[i];
    }
    d->dead_count = w;
}

// A host buffer of at least size bytes (grown by half again), released when replaced
static bool host_fit(PartGpuDevice* d, PBuf* b, VkDeviceSize size, bool* replaced) {
    if (b->buf && b->size >= size) return true;
    pbuf_release(d, b);
    if (replaced) *replaced = true;
    return pbuf_create(d, b, size + size / 2, true, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
}

// ---------------------------------------------------------------------------
// Device
// ---------------------------------------------------------------------------

static bool fail(PartGpuDevice* d, const char* what) {
    snprintf(d->error, sizeof d->error, "particles: %s", what);
    d->ok = false;
    return false;
}

bool part_gpu_init(PartGpuDevice* d, VkPhysicalDevice gpu, VkDevice device, VkQueue queue, uint32_t family) {
    memset(d, 0, sizeof *d);
    d->gpu = gpu;
    d->device = device;
    d->queue = queue;
    d->family = family;
    d->checkpoint_budget = (size_t)256 << 20;
    d->steps_per_frame = 40000000ull;
    vkGetPhysicalDeviceMemoryProperties(gpu, &d->mem);
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(gpu, &props);
    d->max_storage = props.limits.maxStorageBufferRange;
    VkCommandPoolCreateInfo pi = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
    pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT | VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    pi.queueFamilyIndex = family;
    if (vkCreateCommandPool(device, &pi, NULL, &d->pool) != VK_SUCCESS) return fail(d, "command pool");
    VkFenceCreateInfo fi = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    if (vkCreateFence(device, &fi, NULL, &d->fence) != VK_SUCCESS) return fail(d, "fence");
    VkDescriptorSetLayoutBinding b[BINDINGS];
    for (int i = 0; i < BINDINGS; i++)
        b[i] = (VkDescriptorSetLayoutBinding){ (uint32_t)i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
                                               VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_VERTEX_BIT, NULL };
    VkDescriptorSetLayoutCreateInfo li = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    li.bindingCount = BINDINGS;
    li.pBindings = b;
    if (vkCreateDescriptorSetLayout(device, &li, NULL, &d->dsl) != VK_SUCCESS) return fail(d, "descriptor set layout");
    VkPushConstantRange pr = { VK_SHADER_STAGE_COMPUTE_BIT, 0, 128 };
    VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    pli.setLayoutCount = 1;
    pli.pSetLayouts = &d->dsl;
    pli.pushConstantRangeCount = 1;
    pli.pPushConstantRanges = &pr;
    if (vkCreatePipelineLayout(device, &pli, NULL, &d->layout) != VK_SUCCESS) return fail(d, "pipeline layout");
    VkShaderModuleCreateInfo si = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    si.codeSize = sizeof particles_comp_spv;
    si.pCode = particles_comp_spv;
    VkShaderModule mod;
    if (vkCreateShaderModule(device, &si, NULL, &mod) != VK_SUCCESS) return fail(d, "shader module");
    VkComputePipelineCreateInfo ci = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
    ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    ci.stage.module = mod;
    ci.stage.pName = "main";
    ci.layout = d->layout;
    VkResult r = vkCreateComputePipelines(device, gpu_pipeline_cache(), 1, &ci, NULL, &d->pipeline);
    vkDestroyShaderModule(device, mod, NULL);
    if (r != VK_SUCCESS) return fail(d, "compute pipeline");
    si.codeSize = sizeof particles_contact_spv;
    si.pCode = particles_contact_spv;
    if (vkCreateShaderModule(device, &si, NULL, &mod) != VK_SUCCESS) return fail(d, "contact shader module");
    ci.stage.module = mod;
    for (int m = 0; m < 13 && r == VK_SUCCESS; m++) // constants: 0 object shapes, 1 the pass, 2 mesh colliders
        for (int v = 0; v < 4 && r == VK_SUCCESS; v++) {
            if (v > 0 && m != 7 && m != 11) continue;  // only POSITION (7) and VELOCITY (11) have variants
            if (v > 1 && m != 7) continue;             // mesh colliders only in POSITION
            int vals[3] = { v & 1, m, (v >> 1) & 1 };
            VkSpecializationMapEntry me[3] = { { 0, 0, sizeof(int) }, { 1, sizeof(int), sizeof(int) }, { 2, 2 * sizeof(int), sizeof(int) } };
            VkSpecializationInfo spec = { 3, me, sizeof vals, vals };
            ci.stage.pSpecializationInfo = &spec;
            r = vkCreateComputePipelines(device, gpu_pipeline_cache(), 1, &ci, NULL, &d->contact_pipeline[m][v]);
        }
    vkDestroyShaderModule(device, mod, NULL);
    if (r != VK_SUCCESS) return fail(d, "contact pipeline");
    VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 256 * BINDINGS * PART_GPU_SLOTS };
    VkDescriptorPoolCreateInfo dpi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    dpi.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    dpi.maxSets = 256 * PART_GPU_SLOTS;
    dpi.poolSizeCount = 1;
    dpi.pPoolSizes = &ps;
    if (vkCreateDescriptorPool(device, &dpi, NULL, &d->dpool) != VK_SUCCESS) return fail(d, "descriptor pool");
    d->ok = true;
    return true;
}

static void sys_free(PartGpuDevice* d, PartGpuSys* g, bool now) {
    if (!g) return;
    for (int k = 0; k < 4; k++) now ? pbuf_destroy_now(d, &g->state[k]) : pbuf_release(d, &g->state[k]);
    for (int k = 0; k < 4; k++) now ? pbuf_destroy_now(d, &g->col[k]) : pbuf_release(d, &g->col[k]);
    now ? pbuf_destroy_now(d, &g->pick) : pbuf_release(d, &g->pick);
    for (int s = 0; s < PART_GPU_SLOTS; s++) {
        PBuf* bs[4] = { &g->sys[s], &g->world[s], &g->disp[s], &g->stage[s] };
        for (int k = 0; k < 4; k++) now ? pbuf_destroy_now(d, bs[k]) : pbuf_release(d, bs[k]);
        if (g->set[s]) vkFreeDescriptorSets(d->device, d->dpool, 1, &g->set[s]);
    }
    for (int c = 0; c < g->cp_count; c++)
        for (int k = 0; k < 4; k++) now ? pbuf_destroy_now(d, &g->cps[c].state[k]) : pbuf_release(d, &g->cps[c].state[k]);
    free(g->cps);
    free(g);
}

void part_gpu_destroy(PartGpuDevice* d) {
    for (int i = 0; i < d->sys_count; i++) sys_free(d, d->sys[i], true);
    free(d->sys);
    for (int i = 0; i < d->dead_count; i++) pbuf_destroy_now(d, &d->dead[i].b);
    free(d->dead);
    if (d->dpool) vkDestroyDescriptorPool(d->device, d->dpool, NULL);
    if (d->pipeline) vkDestroyPipeline(d->device, d->pipeline, NULL);
    for (int m = 0; m < 13; m++)
        for (int v = 0; v < 4; v++)
            if (d->contact_pipeline[m][v]) vkDestroyPipeline(d->device, d->contact_pipeline[m][v], NULL);
    if (d->layout) vkDestroyPipelineLayout(d->device, d->layout, NULL);
    if (d->dsl) vkDestroyDescriptorSetLayout(d->device, d->dsl, NULL);
    if (d->fence) vkDestroyFence(d->device, d->fence, NULL);
    if (d->pool) vkDestroyCommandPool(d->device, d->pool, NULL);
    memset(d, 0, sizeof *d);
}

void part_gpu_reset_all(PartGpuDevice* d) {
    for (int i = 0; i < d->sys_count; i++) sys_free(d, d->sys[i], false);
    d->sys_count = 0;
}

bool part_gpu_supported(const ParticleSettings* ps) { return particles_gpu_capable(ps); }

PartGpuSys* part_gpu_find(PartGpuDevice* d, uint32_t uid) {
    for (int i = 0; i < d->sys_count; i++)
        if (d->sys[i]->uid == uid) return d->sys[i];
    return NULL;
}
VkDescriptorSet part_gpu_set(const PartGpuSys* g, uint32_t slot) { return g->set[slot % PART_GPU_SLOTS]; }
int part_gpu_count(const PartGpuSys* g) { return g->count; }
bool part_gpu_has_rot(const PartGpuSys* g) { return g->rot; }
bool part_gpu_ready(const PartGpuSys* g) { return g && g->frame != NO_FRAME && g->state[0].buf; }

// The system's GPU state for its settings: buffers sized to the count (new ones start without a frame).
static PartGpuSys* sys_get(PartGpuDevice* d, uint32_t uid, int count, bool rot) {
    PartGpuSys* g = part_gpu_find(d, uid);
    if (g && (g->count != count || g->rot != rot)) {
        for (int i = 0; i < d->sys_count; i++)
            if (d->sys[i] == g) d->sys[i] = d->sys[--d->sys_count];
        sys_free(d, g, false);
        g = NULL;
    }
    if (g) return g;
    if ((VkDeviceSize)count * 16 > d->max_storage) return NULL;
    if (d->sys_count == d->sys_cap) {
        int cap = d->sys_cap ? d->sys_cap * 2 : 8;
        PartGpuSys** ns = realloc(d->sys, sizeof *ns * (size_t)cap);
        if (!ns) return NULL;
        d->sys = ns;
        d->sys_cap = cap;
    }
    g = calloc(1, sizeof *g);
    if (!g) return NULL;
    g->uid = uid;
    g->count = count;
    g->rot = rot;
    g->frame = NO_FRAME;
    VkDeviceSize sz = (VkDeviceSize)(count > 0 ? count : 1) * 16;
    VkBufferUsageFlags use = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    bool ok = true;
    for (int k = 0; k < 4; k++) ok &= pbuf_create(d, &g->state[k], (k >= 2 && !rot) ? 16 : sz, false, use);
    ok &= pbuf_create(d, &g->pick, 16, true, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT); // binding 7 is always valid
    for (int s = 0; s < PART_GPU_SLOTS && ok; s++) {
        ok &= pbuf_create(d, &g->disp[s], sizeof(float) * PART_DISP_FLOATS, true, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
        ai.descriptorPool = d->dpool;
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &d->dsl;
        ok &= vkAllocateDescriptorSets(d->device, &ai, &g->set[s]) == VK_SUCCESS;
        g->set_dirty[s] = true;
    }
    if (!ok) {
        sys_free(d, g, false);
        return NULL;
    }
    d->sys[d->sys_count++] = g;
    return g;
}

static void write_set(PartGpuDevice* d, PartGpuSys* g, uint32_t slot) {
    PBuf* bufs[BINDINGS] = { &g->sys[slot], &g->world[slot], &g->state[0], &g->state[1], &g->state[2], &g->state[3], &g->disp[slot],
                             &g->pick,          &g->col[0],     &g->col[1],     &g->col[2],     &g->col[3] };
    VkDescriptorBufferInfo bi[BINDINGS];
    VkWriteDescriptorSet w[BINDINGS];
    int n = 0;
    for (int i = 0; i < BINDINGS; i++) {
        if (!bufs[i]->buf) continue; // sys / world not there yet (a CPU system): written when they come
        bi[n] = (VkDescriptorBufferInfo){ bufs[i]->buf, 0, VK_WHOLE_SIZE };
        w[n] = (VkWriteDescriptorSet){ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
        w[n].dstSet = g->set[slot];
        w[n].dstBinding = (uint32_t)i;
        w[n].descriptorCount = 1;
        w[n].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w[n].pBufferInfo = &bi[n];
        n++;
    }
    vkUpdateDescriptorSets(d->device, (uint32_t)n, w, 0, NULL);
    g->set_dirty[slot] = false;
}

// ---------------------------------------------------------------------------
// Recording
// ---------------------------------------------------------------------------

typedef struct PartPush {
    float m[24];
    float t0, t1, step_sec;
    int32_t step, hi, mode, rot, pad;
} PartPush;

static void barrier(VkCommandBuffer cmd, VkPipelineStageFlags src, VkAccessFlags sa, VkPipelineStageFlags dst, VkAccessFlags da) {
    VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
    mb.srcAccessMask = sa;
    mb.dstAccessMask = da;
    vkCmdPipelineBarrier(cmd, src, dst, 0, 1, &mb, 0, NULL, 0, NULL);
}

#define ALL_READS (VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT)
#define ALL_STAGES (VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT)

// Upload the slot's system and world buffers when they changed; false without memory.
static bool upload_inputs(PartGpuDevice* d, PartGpuSys* g, const ParticleRuntime* rt, const PhysWorld* w, uint32_t slot) {
    uint64_t skey = rt->key ^ (rt->emitter_key * 31u) ^ (uint64_t)rt->sys_count ^ ((uint64_t)rt->em_count << 40);
    if (!g->sys[slot].buf || g->sys_key[slot] != skey) {
        bool replaced = false;
        if (!host_fit(d, &g->sys[slot], sizeof(float) * (size_t)rt->sys_count, &replaced)) return false;
        memcpy(g->sys[slot].map, rt->sys, sizeof(float) * (size_t)rt->sys_count);
        g->sys_key[slot] = skey;
        if (replaced) g->set_dirty[slot] = true;
    }
    if (!g->world[slot].buf || g->world_key[slot] != w->key) {
        bool replaced = false;
        if (!host_fit(d, &g->world[slot], sizeof(float) * (size_t)(w->count > 0 ? w->count : 16), &replaced)) return false;
        memcpy(g->world[slot].map, w->data, sizeof(float) * (size_t)w->count);
        g->world_key[slot] = w->key;
        if (replaced) g->set_dirty[slot] = true;
    }
    if (g->set_dirty[slot]) write_set(d, g, slot);
    return true;
}

static void dispatch(PartGpuDevice* d, PartGpuSys* g, VkCommandBuffer cmd, uint32_t slot, const PartPush* pc, int threads) {
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, d->pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, d->layout, 0, 1, &g->set[slot], 0, NULL);
    vkCmdPushConstants(cmd, d->layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof *pc, pc);
    vkCmdDispatch(cmd, (uint32_t)((threads + 255) / 256), 1, 1);
    barrier(cmd, ALL_STAGES, ALL_READS, ALL_STAGES, ALL_READS);
}


// --- Collisions between particles (particles_contact.comp) -----------------------------------------------------------
typedef struct ContactPush {
    float t1, dt;
    int32_t mode, hi, n, hash, nsums, rot;
    int32_t shapes, meshes; // not in the shader's block: the pipeline variant (pushed size stops before them)
} ContactPush;

enum { CM_CLEAR, CM_COUNT, CM_SCAN_LOCAL, CM_SCAN_TOP, CM_SCAN_ADD, CM_SCATTER, CM_SORT, CM_POSITION, CM_SNAP, CM_MOVE_VEL, CM_VSNAP,
       CM_VELOCITY, CM_GATHER };

static int col_sums(int hash) { return (hash + 1 + 2047) / 2048; }

// The contacts' buffers for the count and the hash table (device; the sets are written again)
static bool col_buffers(PartGpuDevice* d, PartGpuSys* g, int hash) {
    if (g->col[0].buf && g->col_hash == hash) return true;
    for (int k = 0; k < 4; k++) pbuf_release(d, &g->col[k]);
    VkDeviceSize n = (VkDeviceSize)(g->count > 0 ? g->count : 1);
    VkDeviceSize sizes[4] = { sizeof(uint32_t) * ((VkDeviceSize)hash * 2 + 1 + (VkDeviceSize)col_sums(hash)), sizeof(uint32_t) * n, 16 * 2 * n,
                              16 * 6 * n };
    VkBufferUsageFlags use = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    for (int k = 0; k < 4; k++)
        if (sizes[k] > d->max_storage || !pbuf_create(d, &g->col[k], sizes[k], false, use)) {
            for (int j = 0; j < 4; j++) pbuf_release(d, &g->col[j]);
            return false;
        }
    g->col_hash = hash;
    for (int s = 0; s < PART_GPU_SLOTS; s++) g->set_dirty[s] = true;
    return true;
}

static void cdispatch(PartGpuDevice* d, PartGpuSys* g, VkCommandBuffer cmd, uint32_t slot, ContactPush* pc, int mode, int groups) {
    pc->mode = mode;
    int v = mode == CM_POSITION ? pc->shapes | pc->meshes << 1 : mode == CM_VELOCITY ? pc->shapes : 0;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, d->contact_pipeline[mode][v]);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, d->layout, 0, 1, &g->set[slot], 0, NULL);
    vkCmdPushConstants(cmd, d->layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, offsetof(ContactPush, shapes), pc);
    vkCmdDispatch(cmd, (uint32_t)(groups > 0 ? groups : 1), 1, 1);
    barrier(cmd, ALL_STAGES, ALL_READS, ALL_STAGES, ALL_READS);
}

// One substep's contacts: the grid (count, scan, scatter, sort), the iterations, the velocities. False without memory.
static bool record_contacts(PartGpuDevice* d, PartGpuSys* g, VkCommandBuffer cmd, uint32_t slot, const ParticleRuntime* rt, float t1,
                            float dt, int hi) {
    int hash, iters;
    memcpy(&hash, &rt->sys[PKS_COL_HASH], sizeof hash);
    memcpy(&iters, &rt->sys[PKS_COL_ITER], sizeof iters);
    if (hash < 1 || hi <= 0 || dt <= 0.0f || !d->contact_pipeline[CM_POSITION][3]) return true;
    if (!col_buffers(d, g, hash)) return false;
    if (g->set_dirty[slot]) write_set(d, g, slot);
    int cflags;
    memcpy(&cflags, &rt->sys[PKS_COL_FLAGS], sizeof cflags);
    int pks_flags;
    memcpy(&pks_flags, &rt->sys[PKS_FLAGS], sizeof pks_flags);
    ContactPush pc = { t1, dt, 0, hi, g->count, hash, col_sums(hash), g->rot ? 1 : 0, (cflags & PKCF_SHAPE) ? 1 : 0,
                       (pks_flags & PKF_COLLIDE) ? 1 : 0 };
    int pg = (hi + 255) / 256;
    cdispatch(d, g, cmd, slot, &pc, CM_CLEAR, (2 * hash + 1 + 255) / 256);
    cdispatch(d, g, cmd, slot, &pc, CM_COUNT, pg);
    cdispatch(d, g, cmd, slot, &pc, CM_SCAN_LOCAL, pc.nsums);
    cdispatch(d, g, cmd, slot, &pc, CM_SCAN_TOP, 1);
    cdispatch(d, g, cmd, slot, &pc, CM_SCAN_ADD, pc.nsums);
    cdispatch(d, g, cmd, slot, &pc, CM_SCATTER, pg);
    cdispatch(d, g, cmd, slot, &pc, CM_SORT, (hash + 255) / 256);
    cdispatch(d, g, cmd, slot, &pc, CM_GATHER, pg);
    for (int it = 0; it < iters; it++) {
        if (it > 0) cdispatch(d, g, cmd, slot, &pc, CM_SNAP, pg);
        cdispatch(d, g, cmd, slot, &pc, CM_POSITION, pg);
    }
    cdispatch(d, g, cmd, slot, &pc, CM_MOVE_VEL, pg);
    cdispatch(d, g, cmd, slot, &pc, CM_SNAP, pg);
    cdispatch(d, g, cmd, slot, &pc, CM_VSNAP, pg);
    cdispatch(d, g, cmd, slot, &pc, CM_VELOCITY, pg);
    return true;
}

static bool self_collides(const ParticleRuntime* rt) {
    int flags;
    memcpy(&flags, &rt->sys[PKS_COL_FLAGS], sizeof flags);
    return (flags & PKCF_SELF) != 0;
}

static void copy_state(VkCommandBuffer cmd, PartGpuSys* g, PBuf* src, PBuf* dst) {
    int n = g->rot ? 4 : 2;
    for (int k = 0; k < n; k++) {
        VkBufferCopy c = { 0, 0, src[k].size < dst[k].size ? src[k].size : dst[k].size };
        vkCmdCopyBuffer(cmd, src[k].buf, dst[k].buf, 1, &c);
    }
    barrier(cmd, ALL_STAGES, ALL_READS, ALL_STAGES, ALL_READS);
}

static void drop_checkpoints(PartGpuDevice* d, PartGpuSys* g) {
    for (int c = 0; c < g->cp_count; c++)
        for (int k = 0; k < 4; k++) pbuf_release(d, &g->cps[c].state[k]);
    g->cp_count = 0;
}

static void maybe_checkpoint(PartGpuDevice* d, PartGpuSys* g, VkCommandBuffer cmd, const ParticleSystem* sys) {
    int f = (int)g->frame;
    if (g->cp_every <= 0) {
        size_t per = (size_t)g->count * 16 * (g->rot ? 4 : 2);
        int frames = sys->cache.frame_end - sys->cache.frame_start + 1;
        size_t need = per * (size_t)(frames > 0 ? frames : 1);
        g->cp_every = per > d->checkpoint_budget ? 1 << 30 : (int)((need + d->checkpoint_budget - 1) / d->checkpoint_budget);
        if (g->cp_every < 1) g->cp_every = 1;
    }
    if ((f - sys->cache.frame_start) % g->cp_every != 0) return;
    for (int c = 0; c < g->cp_count; c++)
        if (g->cps[c].frame == f) return;
    if (g->cp_count == g->cp_cap) {
        int cap = g->cp_cap ? g->cp_cap * 2 : 8;
        Checkpoint* nc = realloc(g->cps, sizeof *nc * (size_t)cap);
        if (!nc) return;
        g->cps = nc;
        g->cp_cap = cap;
    }
    Checkpoint* cp = &g->cps[g->cp_count];
    memset(cp, 0, sizeof *cp);
    cp->frame = f;
    int n = g->rot ? 4 : 2;
    VkBufferUsageFlags use = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    for (int k = 0; k < n; k++)
        if (!pbuf_create(d, &cp->state[k], g->state[k].size, false, use)) {
            for (int j = 0; j < k; j++) pbuf_release(d, &cp->state[j]);
            return;
        }
    copy_state(cmd, g, g->state, cp->state);
    g->cp_count++;
}

// Records steps of system i toward frame `target`, at most max_steps; returns the steps recorded (-1: failure).
// A world that changes from one step to the next ends the batch after one step (one world buffer per slot).
static int record(PartGpuDevice* d, VkCommandBuffer cmd, Scene* s, int i, PartGpuSys* g, uint32_t slot, float target,
                  int max_steps) {
    ParticleRuntime* rt = particles_runtime_of(s, i);
    const ParticleSystem* sys = &s->particles.systems[i];
    const ParticleSettings* ps = &s->particles.settings[sys->settings];
    if (!rt || !rt->sys || !rt->em_mats) return -1;
    ParticlesRuntime* pr = particles_runtime_get(s);
    int done = 0;
    // The contact buffers before anything of this system is recorded: made at the first contact pass they marked the
    // descriptor set dirty and it was written with the step's dispatch already in the command buffer, which
    // invalidates the command buffer (the validation layer: "not in the recording state"; NVIDIA lets it pass).
    if (self_collides(rt)) {
        int hash;
        memcpy(&hash, &rt->sys[PKS_COL_HASH], sizeof hash);
        if (hash >= 1 && d->contact_pipeline[CM_POSITION][3] && !col_buffers(d, g, hash)) return -1;
    }
    float start = (float)sys->cache.frame_start;
    // where to start from: the state, a checkpoint before the target, or the cache start
    if (g->frame == NO_FRAME || g->frame > target) {
        int best = -1;
        for (int c = 0; c < g->cp_count; c++)
            if ((float)g->cps[c].frame <= target && (best < 0 || g->cps[c].frame > g->cps[best].frame)) best = c;
        if (best >= 0) {
            copy_state(cmd, g, g->cps[best].state, g->state);
            g->frame = (float)g->cps[best].frame;
            g->step = (g->cps[best].frame - sys->cache.frame_start) * particles_substeps(ps);
        } else {
            if (!particles_world_for(s, i, start) || !upload_inputs(d, g, rt, &pr->world, slot)) return -1;
            PartPush pc = { 0 };
            particles_step_matrices(rt, start, start, pc.m);
            pc.mode = 1;
            pc.rot = g->rot ? 1 : 0;
            dispatch(d, g, cmd, slot, &pc, g->count);
            g->frame = start;
            g->step = 0;
            maybe_checkpoint(d, g, cmd, sys);
        }
        g->from_cpu = false;
    }
    int sub = particles_substeps(ps);
    uint64_t first_world = 0;
    while (g->frame < target && done < max_steps) {
        float f = g->frame;
        if (!particles_world_for(s, i, f + 1.0f)) return -1;
        if (done > 0 && pr->world.key != first_world) break; // the world moves: one step per batch
        first_world = pr->world.key;
        if (!upload_inputs(d, g, rt, &pr->world, slot)) return -1;
        for (int k = 0; k < sub; k++) {
            PartPush pc = { 0 };
            pc.t0 = f + (float)k / (float)sub;
            pc.t1 = f + (float)(k + 1) / (float)sub;
            particles_step_matrices(rt, pc.t0, pc.t1, pc.m);
            pc.step_sec = (pc.t1 - pc.t0) * ps->timestep;
            pc.step = g->step++;
            pc.hi = particles_born_count(ps, pc.t1);
            if (pc.hi > g->count) pc.hi = g->count;
            pc.rot = g->rot ? 1 : 0;
            dispatch(d, g, cmd, slot, &pc, pc.hi);
            if (self_collides(rt) && !record_contacts(d, g, cmd, slot, rt, pc.t1, pc.step_sec, pc.hi)) return -1;
        }
        g->frame = f + 1.0f;
        maybe_checkpoint(d, g, cmd, sys);
        done++;
    }
    return done;
}

static void write_disp(PartGpuSys* g, const ParticleSystem* sys, const ParticleSettings* ps, const Scene* s, float frame,
                       uint32_t slot) {
    float* d = g->disp[slot].map;
    if (!d) return;
    memset(d, 0, sizeof(float) * PART_DISP_FLOATS);
    d[0] = frame;
    d[1] = ps->frame_start;
    d[2] = ps->frame_end - ps->frame_start;
    d[3] = (float)(ps->count > 0 ? ps->count : 1);
    int pct = ps->display_percentage > 0 ? ps->display_percentage : 1;
    d[4] = pct >= 100 ? 1.0f : 100.0f / (float)pct;
    d[5] = (float)ps->display_color;
    d[6] = ps->color[0];
    d[7] = ps->color[1];
    d[8] = ps->color[2];
    // the emitter's material color in Material mode (Blender shows the material's viewport color)
    if (ps->display_color == PART_COLOR_MATERIAL && sys->object >= 0 && sys->object < s->object_count) {
        int mat = object_material(&s->objects[sys->object], ps->material_slot - 1);
        if (mat >= 0 && mat < s->material_count) material_viewport_color(&s->materials[mat], &d[6]);
    }
    d[9] = ps->show_unborn ? 1.0f : 0.0f;
    d[10] = ps->use_dead ? 1.0f : 0.0f;
    d[12] = ps->display_size;
    for (int m = 0; m < ps->module_count; m++) {
        const ParticleModule* md = &ps->modules[m];
        if (!md->on) continue;
        if (md->type == PK_MOD_SIZE_LIFE) {
            d[14] = 1.0f;
            d[15] = md->p[0];
            d[16] = md->p[1];
        }
        if (md->type == PK_MOD_COLOR_LIFE) {
            d[17] = 1.0f;
            memcpy(&d[18], md->p, sizeof(float) * 6);
        }
    }
    d[24] = 0.1f; // 10 m/s is red
    // the instanced objects (Object / Collection render, and the Object display): each one's part (particles_object_part:
    // Object Rotation / Scale, the place in a whole collection) as the rows of a 3x4 at PART_DISP_OBJ + 16 k
    int objs[TL_PART_MAX_PICK];
    ParticleSettings rs = particles_display_settings(ps);
    int no = particles_instance_objects(s, &rs, objs, NULL, TL_PART_MAX_PICK);
    for (int k = 0; k < no; k++) {
        mat4 m = particles_object_part(s, &rs, objs[k]);
        float* t = d + PART_DISP_OBJ + k * 16;
        for (int r = 0; r < 3; r++)
            for (int c = 0; c < 4; c++) t[r * 4 + c] = m.m[c * 4 + r];
    }
    d[36] = ps->instance_scale;
    d[37] = g->rot ? 1.0f : 0.0f;
}

// The display's pick list (Collection render picking one object per particle): the particles grouped by the object they
// show (pk_pick, the same the render uses), each group in index order; host memory, made again when the pick changes.
static void update_pick(PartGpuDevice* d, PartGpuSys* g, const ParticleRuntime* rt) {
    if (!rt || !rt->sys || rt->sys_count <= PKS_HEADER) return;
    PKGlobals pk = { rt->sys, NULL };
    int n = pks_int(&pk, PKS_PICK_COUNT);
    if (n <= 1 || n > TL_PART_MAX_PICK) {
        g->pick_objects = 0;
        return;
    }
    uint64_t key = 1469598103934665603ull;
    int seed = pks_int(&pk, PKS_SEED), flags = pks_int(&pk, PKS_PICK_FLAGS), off = pks_int(&pk, PKS_PICK_OFF);
    int parts[4] = { g->count, seed, flags, n };
    for (int i = 0; i < 4; i++) key = (key ^ (uint64_t)(uint32_t)parts[i]) * 1099511628211ull;
    for (int k = 0; k <= n; k++) {
        uint32_t b;
        memcpy(&b, &rt->sys[off + k], sizeof b);
        key = (key ^ b) * 1099511628211ull;
    }
    if (g->pick.buf && g->pick_key == key) return;
    bool replaced = false;
    if (!host_fit(d, &g->pick, sizeof(uint32_t) * (VkDeviceSize)(g->count > 0 ? g->count : 1), &replaced)) return;
    uint32_t cnt[TL_PART_MAX_PICK + 1] = { 0 };
    int* which = malloc(sizeof *which * (size_t)(g->count > 0 ? g->count : 1));
    if (!which) return;
    for (int p = 0; p < g->count; p++) cnt[(which[p] = pk_pick(&pk, p)) + 1]++;
    for (int k = 0; k < n; k++) cnt[k + 1] += cnt[k];
    memcpy(g->pick_start, cnt, sizeof(uint32_t) * (size_t)(n + 1));
    uint32_t* out = g->pick.map;
    for (int p = 0; p < g->count; p++) out[cnt[which[p]]++] = (uint32_t)p;
    free(which);
    g->pick_objects = n;
    g->pick_key = key;
    for (int s = 0; s < PART_GPU_SLOTS; s++) g->set_dirty[s] = true;
}

int part_gpu_pick_groups(const PartGpuSys* g, uint32_t start[TL_PART_MAX_PICK + 1]) {
    if (!g->pick_objects) return 0;
    memcpy(start, g->pick_start, sizeof(uint32_t) * (size_t)(g->pick_objects + 1));
    return g->pick_objects;
}

void part_gpu_frame(PartGpuDevice* d, VkCommandBuffer cmd, Scene* s, uint32_t slot) {
    double t0 = tl_time_seconds();
    d->frame++;
    d->last_steps = 0;
    slot %= PART_GPU_SLOTS;
    ParticlesRuntime* pr = s->particles.count ? particles_runtime_get(s) : s->particles_rt;
    if (pr) pr->gpu = d->ok;
    for (int k = 0; k < d->sys_count; k++) d->sys[k]->seen = false;
    for (int i = 0; d->ok && pr && i < s->particles.count; i++) {
        const ParticleSystem* sys = &s->particles.systems[i];
        if (sys->settings < 0 || sys->settings >= s->particles.settings_cap) continue;
        const ParticleSettings* ps = &s->particles.settings[sys->settings];
        ParticleRuntime* rt = particles_runtime_of(s, i);
        if (!rt) continue;
        bool want_gpu = sys->use_gpu && !sys->cache.baked && part_gpu_supported(ps) && ps->count > 0 && sys->collide_with_count == 0;
        if (!sys->show_viewport || ps->display_method == PART_DISPLAY_NONE) {
            rt->on_gpu = false;
            continue;
        }
        PartGpuSys* g = sys_get(d, rt->uid, ps->count, ps->use_rotations);
        if (!g) {
            rt->on_gpu = false;
            continue;
        }
        g->seen = true;
        float target = (float)s->frame_current;
        if (target < sys->cache.frame_start) target = (float)sys->cache.frame_start;
        if (target > sys->cache.frame_end) target = (float)sys->cache.frame_end;
        if (want_gpu) {
            if (!rt->on_gpu) { // just switched from the CPU: start the GPU state over
                g->frame = NO_FRAME;
                drop_checkpoints(d, g);
            }
            rt->on_gpu = true;
            if (rt->outdated) {
                g->frame = NO_FRAME;
                g->cp_every = 0;
                drop_checkpoints(d, g);
                rt->outdated = false;
            }
            if (g->frame != target) {
                int budget = (int)(d->steps_per_frame / ((uint64_t)ps->count * (uint64_t)particles_substeps(ps) * (ps->use_self_collision ? (uint64_t)(4 + 2 * ps->pcol_iterations) : 1u) + 1));
                if (budget < 1) budget = 1;
                int n = record(d, cmd, s, i, g, slot, target, budget);
                if (n < 0) rt->on_gpu = false;
                else d->last_steps += n;
            }
            rt->gpu_frame = g->frame;
        } else {
            rt->on_gpu = false;
            // the CPU state (particles_evaluate made it) uploaded when it changed
            if (rt->pos && rt->count == g->count && (g->cpu_serial != rt->gpu_serial || !g->from_cpu || g->frame != rt->frame)) {
                size_t sz = (size_t)g->count * 16;
                int n = g->rot ? 4 : 2;
                if (host_fit(d, &g->stage[slot], (VkDeviceSize)sz * (size_t)n, NULL)) {
                    const float* src[4] = { rt->pos, rt->vel, rt->rot, rt->ave };
                    for (int k = 0; k < n; k++) memcpy((char*)g->stage[slot].map + sz * (size_t)k, src[k], sz);
                    barrier(cmd, ALL_STAGES, ALL_READS, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
                    for (int k = 0; k < n; k++) {
                        VkBufferCopy c = { sz * (size_t)k, 0, sz };
                        vkCmdCopyBuffer(cmd, g->stage[slot].buf, g->state[k].buf, 1, &c);
                    }
                    barrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, ALL_STAGES, ALL_READS);
                    g->cpu_serial = rt->gpu_serial;
                    g->from_cpu = true;
                    g->frame = rt->frame;
                    drop_checkpoints(d, g);
                }
            }
            if (g->set_dirty[slot]) write_set(d, g, slot);
        }
        update_pick(d, g, rt);
        write_disp(g, sys, ps, s, g->frame == NO_FRAME ? target : g->frame, slot);
        if (g->set_dirty[slot]) write_set(d, g, slot);
    }
    // systems that left (removed, or the scene changed)
    for (int k = 0; k < d->sys_count;) {
        if (d->sys[k]->seen) {
            k++;
            continue;
        }
        sys_free(d, d->sys[k], false);
        d->sys[k] = d->sys[--d->sys_count];
    }
    d->last_ms = (tl_time_seconds() - t0) * 1000.0;
}

// ---------------------------------------------------------------------------
// Blocking
// ---------------------------------------------------------------------------

static VkCommandBuffer one_shot_begin(PartGpuDevice* d) {
    VkCommandBufferAllocateInfo ai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
    ai.commandPool = d->pool;
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount = 1;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    if (vkAllocateCommandBuffers(d->device, &ai, &cmd) != VK_SUCCESS) return VK_NULL_HANDLE;
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &bi);
    return cmd;
}

static bool one_shot_end(PartGpuDevice* d, VkCommandBuffer cmd) {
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

bool part_gpu_sync(PartGpuDevice* d, Scene* s, int system, float frame, double* gpu_ms) {
    return part_gpu_sync_ex(d, s, system, frame, true, gpu_ms);
}

bool part_gpu_sync_ex(PartGpuDevice* d, Scene* s, int system, float frame, bool readback, double* gpu_ms) {
    if (gpu_ms) *gpu_ms = 0.0;
    if (!d->ok || system < 0 || system >= s->particles.count) return false;
    const ParticleSystem* sys = &s->particles.systems[system];
    const ParticleSettings* ps = &s->particles.settings[sys->settings];
    if (!part_gpu_supported(ps) || ps->count <= 0 || sys->cache.baked || sys->collide_with_count > 0) return false;
    if (!particles_prepare(s, system, frame)) return false;
    ParticleRuntime* rt = particles_runtime_of(s, system);
    PartGpuSys* g = sys_get(d, rt->uid, ps->count, ps->use_rotations);
    if (!g) return false;
    g->seen = true;
    if (rt->outdated || g->from_cpu) {
        g->frame = NO_FRAME;
        g->cp_every = 0;
        drop_checkpoints(d, g);
        rt->outdated = false;
        g->from_cpu = false;
    }
    float target = floorf(frame);
    if (target < sys->cache.frame_start) target = (float)sys->cache.frame_start;
    if (target > sys->cache.frame_end) target = (float)sys->cache.frame_end;
    vkQueueWaitIdle(d->queue); // the frames in flight may use slot 0's inputs
    double t0 = tl_time_seconds();
    int budget = (int)(d->steps_per_frame * 4 / ((uint64_t)ps->count * (uint64_t)particles_substeps(ps) * (ps->use_self_collision ? (uint64_t)(4 + 2 * ps->pcol_iterations) : 1u) + 1));
    if (budget < 1) budget = 1;
    while (g->frame != target) {
        VkCommandBuffer cmd = one_shot_begin(d);
        if (!cmd) return false;
        int n = record(d, cmd, s, system, g, 0, target, budget);
        if (!one_shot_end(d, cmd) || n < 0) return false;
        d->frame += PART_GPU_SLOTS; // what the steps released is no longer in use
        part_gpu_collect(d, PART_GPU_SLOTS);
        if (n == 0 && g->frame != target) return false;
    }
    if (gpu_ms) *gpu_ms = (tl_time_seconds() - t0) * 1000.0;
    if (!readback) return true;
    // read back
    size_t sz = (size_t)g->count * 16;
    int nb = g->rot ? 4 : 2;
    PBuf rb;
    if (!pbuf_create(d, &rb, (VkDeviceSize)sz * (size_t)nb, true, VK_BUFFER_USAGE_TRANSFER_DST_BIT)) return false;
    VkCommandBuffer cmd = one_shot_begin(d);
    if (!cmd) {
        pbuf_destroy_now(d, &rb);
        return false;
    }
    barrier(cmd, ALL_STAGES, ALL_READS, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    for (int k = 0; k < nb; k++) {
        VkBufferCopy c = { 0, sz * (size_t)k, sz };
        vkCmdCopyBuffer(cmd, g->state[k].buf, rb.buf, 1, &c);
    }
    bool ok = one_shot_end(d, cmd) && particles_runtime_alloc(s, system);
    if (ok) {
        rt = particles_runtime_of(s, system);
        float* dst[4] = { rt->pos, rt->vel, rt->rot, rt->ave };
        for (int k = 0; k < nb; k++) memcpy(dst[k], (const char*)rb.map + sz * (size_t)k, sz);
        particles_runtime_adopt(s, system, target);
        rt->gpu_serial++;
        g->cpu_serial = rt->gpu_serial; // the CPU now holds what the GPU has: nothing to upload
    }
    pbuf_destroy_now(d, &rb);
    return ok;
}

// The liquid solver on the GPU (shaders/liquid*.comp): the same passes as liquid_solver.c's substep, recorded into a
// command buffer per substep (blocking: the scene's evaluation waits for it, as the particles' part_gpu_sync does), on
// the renderer's device (or the tests' headless one). The particles live on the GPU between frames; the CPU reads them
// back for the checkpoints and when the GPU stops. Deterministic: the sort orders each cell by particle id, P2G sums in
// fixed point per tile with the tiles in 8 colours, the dot products in fixed trees.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#include "liquid_internal.h"
#include "gpu_pipeline_cache.h"
#include "platform.h"
#include "sdf_gpu.h"
#include "sim.h"

static const uint32_t liquid_comp_spv[] =
#include "liquid.comp.inc"
    ;
static const uint32_t liquid_p2g_spv[] =
#include "liquid_p2g.comp.inc"
    ;
static const uint32_t liquid_scan_spv[] =
#include "liquid_scan.comp.inc"
    ;
static const uint32_t liquid_surf_spv[] =
#include "liquid_surf.comp.inc"
    ;
static const uint32_t liquid_ww_spv[] =
#include "liquid_ww.comp.inc"
    ;

#define BINDINGS 29
enum {
    B_U = 0, B_UO, B_ACC, B_CELL, B_PHI, B_PCG, B_THETA, B_SRC, B_SPHI, B_SVEL, B_FVEL, B_CSTART, B_COUNT,
    B_PA_POS, B_PA_VEL, B_PA_C, B_PB_POS, B_PB_VEL, B_PB_C, B_KEY, B_SCR, B_MGF, B_MGT, B_FLOW, B_OUT, B_SPHI2,
    B_SIX, B_SVERT, B_SQUAD
};
// liquid.comp modes (the shader's M_*)
enum {
    M_CLEAR_COUNT = 0, M_KEY, M_COPY_COUNT, M_SCATTER, M_CELLSORT, M_PERMUTE, M_CLEAR_ACC, M_NORMALIZE, M_CLASSIFY,
    M_PHI, M_MARK_VALID, M_EXTRAP, M_COPY_UO, M_FORCES_BC, M_VISC_COPY, M_VISC, M_ASSEMBLE, M_MATVEC, M_CG_ALPHA,
    M_CG_UPDATE, M_CG_CHECK, M_CG_BETA, M_CG_DIR, M_CG_INIT, M_MG_GS, M_MG_RESID, M_MG_RESTRICT, M_MG_PROLONG,
    M_MG_TYPES, M_MG_DIAG, M_MG_ZERO, M_PROJECT, M_G2P, M_ADVECT, M_RECOUNT, M_EMIT_FLAG, M_EMIT, M_EMIT_FINAL,
    M_DISPLAY, M_COPY_D, M_BLOCK_FLAG, M_BLOCK_DILATE, M_BLOCK_LIST, M_COUNT
};
enum { S_LOCAL = 0, S_ADD = 1, R_DOT = 2, R_FINAL = 3 };
enum { SF_FLAGS = 0, SF_PHI, SF_SMOOTH, SF_VFLAG, SF_VERT, SF_QCOUNT, SF_QUAD, SF_COUNT };

#define SCR_COUNT 0
#define SCR_NEXTID 1
#define SCR_CONV 4
#define SCR_ITER 5
#define SCR_MAXV 6
#define SCR_SCAL 8
#define SCR_PART 64
#define SCR_SUMS 65600
#define MGT_BASE (SCR_SUMS - 64)
#define SCR_BLOCKS (SCR_SUMS + 3 * 70000) // the active blocks: flags, their scan, the list (liquid_common.glsl)
#define SCR_WORDS (SCR_BLOCKS + 3 * 65600 + 16)
#define PCGS_RZ 0
#define PCGS_DQ 1
#define PCGS_RR 4
#define PCGS_RZNEW 6
#define PCGS_TOL 7
#define PCG_R 2
#define PCG_Z 3
#define PCG_D 4
#define PCG_Q 5

typedef struct Push {
    int32_t dims[4], str[4], real[4];
    float oh[4], gdt[4], par[4];
    int32_t misc[4];
    float par2[4];
} Push;

typedef struct GBuf {
    VkBuffer buf;
    VkDeviceMemory mem;
    VkDeviceSize size;
    void* map;
} GBuf;

typedef struct LqGpuSim {
    uint32_t uid;
    int nx, ny, nz, rx, ry, rz, sx, sy, sz;
    uint32_t N, ncells;
    int cap;                  // particles the buffers hold
    int levels;
    int ldims[LQ_MG_LEVELS][3];
    uint32_t loff[LQ_MG_LEVELS], ln[LQ_MG_LEVELS], ltoff[LQ_MG_LEVELS];
    GBuf b[BINDINGS];
    VkDescriptorSet set[2];
    int parity;               // set[parity] has the current particles as "A"
    int count;                // alive particles (after the last readback of the counters)
    int cg_last;              // CG iterations of the last substep (the next first chunk; session S3)
    // S2: the GPU colliders of the next frame (sdf_gpu.h; set by lq_gpu_set_sdf before each step, not owned)
    struct SdfDevice* sdf_dev;
    struct SdfSet* sdf_set;
    struct SdfStamp* sdf_stamp;
    bool sdf_stamped;         // the solid grids on the GPU hold a stamp (the next upload must not be skipped)
    uint32_t next_id;
    uint64_t src_key;         // the sources uploaded
    int flows;
    // the surface grid
    int mx, my, mz;
    uint32_t M;
    int vcap, qcap;
    float timings[8];
    // S16: the whitewater on the GPU (lq_gpu_ww_frame): its buffers (WW_*), the current pair of particle buffers
    GBuf* w;
    VkDescriptorSet wset;
    int ww_cap, ww_count, ww_cur;
    uint32_t ww_nodes;
    bool ww_valid;            // the GPU holds the whitewater of the state (else s->ww is uploaded first)
} LqGpuSim;

struct LiquidGpu {
    VkPhysicalDevice gpu;
    VkDevice device;
    VkQueue queue;
    uint32_t family;
    VkPhysicalDeviceMemoryProperties mem;
    VkDeviceSize max_storage;
    VkCommandPool pool;
    VkFence fence;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout layout;
    VkDescriptorPool dpool;
    VkPipeline main[M_COUNT];
    VkPipeline act[M_COUNT]; // the variants over the active blocks (NULL: the pass has none)
    VkPipeline dot_act;
    VkPipeline p2g;
    VkPipeline scan[4][3];
    VkPipeline surf[SF_COUNT];
    // S16: the whitewater's pipeline (shaders/liquid_ww.comp, its own bindings; the pass is a push constant)
    VkDescriptorSetLayout wdsl;
    VkPipelineLayout wlayout;
    VkDescriptorPool wpool;
    VkPipeline wpipe;
    double ww_ms, ww_ms_read;
    bool ww_trunc;
    GBuf stage;               // host visible: uploads and readbacks
    GBuf small;               // host visible: the counters after each substep
    LqGpuSim** sims;
    int sim_count, sim_cap;
    bool ok;
    char error[128];
    double last_gpu_ms;
    // profiling (liquid_gpu_profile): a timestamp after every pass, the time summed by pass
    bool profile;
    VkQueryPool qp;
    float ts_ns;
    int qcount;
    int qtag[4096];
    double prof_ms[128];
    int prof_n[128];
};

static void ww_pipeline(LiquidGpu* d);
static bool ww_read_full(LiquidGpu* d, LqGpuSim* g, LqWhitewater* out);

// ---------------------------------------------------------------------------------------------------------------------
// Buffers
// ---------------------------------------------------------------------------------------------------------------------

static uint32_t find_mem(const LiquidGpu* d, uint32_t bits, VkMemoryPropertyFlags props) {
    for (uint32_t i = 0; i < d->mem.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (d->mem.memoryTypes[i].propertyFlags & props) == props) return i;
    return UINT32_MAX;
}

static void gbuf_free(LiquidGpu* d, GBuf* b) {
    if (b->map) vkUnmapMemory(d->device, b->mem);
    if (b->buf) vkDestroyBuffer(d->device, b->buf, NULL);
    if (b->mem) vkFreeMemory(d->device, b->mem, NULL);
    memset(b, 0, sizeof *b);
}

static bool gbuf_make(LiquidGpu* d, GBuf* b, VkDeviceSize size, bool host) {
    gbuf_free(d, b);
    if (size < 16) size = 16;
    size = (size + 15) & ~(VkDeviceSize)15;
    VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    bi.size = size;
    bi.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (vkCreateBuffer(d->device, &bi, NULL, &b->buf) != VK_SUCCESS) return false;
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(d->device, b->buf, &req);
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = find_mem(d, req.memoryTypeBits,
                                  host ? VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT
                                       : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (ai.memoryTypeIndex == UINT32_MAX && host)
        ai.memoryTypeIndex = find_mem(d, req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (ai.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(d->device, &ai, NULL, &b->mem) != VK_SUCCESS) {
        vkDestroyBuffer(d->device, b->buf, NULL);
        memset(b, 0, sizeof *b);
        return false;
    }
    vkBindBufferMemory(d->device, b->buf, b->mem, 0);
    if (host && vkMapMemory(d->device, b->mem, 0, VK_WHOLE_SIZE, 0, &b->map) != VK_SUCCESS) {
        gbuf_free(d, b);
        return false;
    }
    b->size = size;
    return true;
}

static bool stage_fit(LiquidGpu* d, VkDeviceSize size) {
    if (d->stage.buf && d->stage.size >= size) return true;
    return gbuf_make(d, &d->stage, size + size / 4, true);
}

// ---------------------------------------------------------------------------------------------------------------------
// Device
// ---------------------------------------------------------------------------------------------------------------------

static bool fail(LiquidGpu* d, const char* what) {
    snprintf(d->error, sizeof d->error, "liquid gpu: %s", what);
    d->ok = false;
    return false;
}

static VkPipeline make_pipeline3(LiquidGpu* d, VkShaderModule m, int c0, int c1, int c2) {
    VkSpecializationMapEntry me[3] = { { 0, 0, sizeof(int) }, { 1, sizeof(int), sizeof(int) }, { 2, 2 * sizeof(int), sizeof(int) } };
    int vals[3] = { c0, c1, c2 };
    VkSpecializationInfo spec = { 3, me, sizeof vals, vals };
    VkComputePipelineCreateInfo ci = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
    ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    ci.stage.module = m;
    ci.stage.pName = "main";
    ci.stage.pSpecializationInfo = &spec;
    ci.layout = d->layout;
    VkPipeline p = VK_NULL_HANDLE;
    if (vkCreateComputePipelines(d->device, gpu_pipeline_cache(), 1, &ci, NULL, &p) != VK_SUCCESS) return VK_NULL_HANDLE;
    return p;
}
static VkPipeline make_pipeline(LiquidGpu* d, VkShaderModule m, int mode, int target) { return make_pipeline3(d, m, mode, target, 0); }

static VkShaderModule module(LiquidGpu* d, const uint32_t* code, size_t size) {
    VkShaderModuleCreateInfo ci = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    ci.codeSize = size;
    ci.pCode = code;
    VkShaderModule m = VK_NULL_HANDLE;
    vkCreateShaderModule(d->device, &ci, NULL, &m);
    return m;
}

LiquidGpu* liquid_gpu_create(VkPhysicalDevice gpu, VkDevice device, VkQueue queue, uint32_t family) {
    LiquidGpu* d = calloc(1, sizeof *d);
    if (!d) return NULL;
    d->gpu = gpu, d->device = device, d->queue = queue, d->family = family;
    d->ok = true;
    vkGetPhysicalDeviceMemoryProperties(gpu, &d->mem);
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(gpu, &props);
    d->max_storage = props.limits.maxStorageBufferRange;
    VkCommandPoolCreateInfo pi = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
    pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT | VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    pi.queueFamilyIndex = family;
    VkFenceCreateInfo fi = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    VkDescriptorSetLayoutBinding b[BINDINGS];
    for (int i = 0; i < BINDINGS; i++) {
        memset(&b[i], 0, sizeof b[i]);
        b[i].binding = (uint32_t)i;
        b[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        b[i].descriptorCount = 1;
        b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_VERTEX_BIT;
    }
    VkDescriptorSetLayoutCreateInfo li = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    li.bindingCount = BINDINGS;
    li.pBindings = b;
    VkPushConstantRange range = { VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Push) };
    VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, BINDINGS * 64 };
    VkDescriptorPoolCreateInfo dpi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    dpi.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    dpi.maxSets = 64;
    dpi.poolSizeCount = 1;
    dpi.pPoolSizes = &ps;
    if (vkCreateCommandPool(device, &pi, NULL, &d->pool) != VK_SUCCESS || vkCreateFence(device, &fi, NULL, &d->fence) != VK_SUCCESS ||
        vkCreateDescriptorSetLayout(device, &li, NULL, &d->dsl) != VK_SUCCESS)
        return fail(d, "device objects"), d;
    pli.setLayoutCount = 1;
    pli.pSetLayouts = &d->dsl;
    pli.pushConstantRangeCount = 1;
    pli.pPushConstantRanges = &range;
    if (vkCreatePipelineLayout(device, &pli, NULL, &d->layout) != VK_SUCCESS || vkCreateDescriptorPool(device, &dpi, NULL, &d->dpool) != VK_SUCCESS)
        return fail(d, "layout"), d;
    VkShaderModule mm = module(d, liquid_comp_spv, sizeof liquid_comp_spv);
    VkShaderModule mp = module(d, liquid_p2g_spv, sizeof liquid_p2g_spv);
    VkShaderModule ms = module(d, liquid_scan_spv, sizeof liquid_scan_spv);
    VkShaderModule mf = module(d, liquid_surf_spv, sizeof liquid_surf_spv);
    bool ok = mm && mp && ms && mf;
    for (int m = 0; m < M_COUNT && ok; m++) ok = (d->main[m] = make_pipeline(d, mm, m, 0)) != VK_NULL_HANDLE;
    // the passes of the fine grid's pressure and velocity also over the active blocks only
    static const int ACT[] = { M_PHI, M_MARK_VALID, M_EXTRAP, M_COPY_UO, M_FORCES_BC, M_VISC_COPY, M_VISC, M_ASSEMBLE, M_MATVEC,
                               M_CG_UPDATE, M_CG_DIR, M_COPY_D, M_MG_ZERO, M_MG_GS, M_MG_RESID, M_MG_PROLONG, M_PROJECT };
    for (size_t k = 0; k < sizeof ACT / sizeof ACT[0] && ok; k++) ok = (d->act[ACT[k]] = make_pipeline(d, mm, ACT[k], 1)) != VK_NULL_HANDLE;
    if (ok) ok = (d->dot_act = make_pipeline3(d, ms, R_DOT, 0, 1)) != VK_NULL_HANDLE;
    if (ok) ok = (d->p2g = make_pipeline(d, mp, 0, 0)) != VK_NULL_HANDLE;
    for (int m = 0; m < 4 && ok; m++)
        for (int t = 0; t < 3 && ok; t++)
            if (m < 2 || t == 0) ok = (d->scan[m][t] = make_pipeline(d, ms, m, t)) != VK_NULL_HANDLE;
    for (int m = 0; m < SF_COUNT && ok; m++) ok = (d->surf[m] = make_pipeline(d, mf, m, 0)) != VK_NULL_HANDLE;
    if (mm) vkDestroyShaderModule(device, mm, NULL);
    if (mp) vkDestroyShaderModule(device, mp, NULL);
    if (ms) vkDestroyShaderModule(device, ms, NULL);
    if (mf) vkDestroyShaderModule(device, mf, NULL);
    if (!ok) return fail(d, "pipelines"), d;
    if (!gbuf_make(d, &d->small, 64 * 4, true)) return fail(d, "memory"), d;
    ww_pipeline(d); // S16 (without it the whitewater stays on the CPU)
    return d;
}

static void ww_free(LiquidGpu* d, LqGpuSim* g);
static void sim_free(LiquidGpu* d, LqGpuSim* g) {
    ww_free(d, g);
    for (int i = 0; i < BINDINGS; i++) gbuf_free(d, &g->b[i]);
    for (int i = 0; i < 2; i++)
        if (g->set[i]) vkFreeDescriptorSets(d->device, d->dpool, 1, &g->set[i]);
    free(g);
}

void liquid_gpu_destroy(LiquidGpu* d) {
    if (!d) return;
    vkDeviceWaitIdle(d->device);
    for (int i = 0; i < d->sim_count; i++) sim_free(d, d->sims[i]);
    free(d->sims);
    gbuf_free(d, &d->stage);
    gbuf_free(d, &d->small);
    for (int m = 0; m < M_COUNT; m++)
        if (d->main[m]) vkDestroyPipeline(d->device, d->main[m], NULL);
    for (int m = 0; m < M_COUNT; m++)
        if (d->act[m]) vkDestroyPipeline(d->device, d->act[m], NULL);
    if (d->dot_act) vkDestroyPipeline(d->device, d->dot_act, NULL);
    if (d->p2g) vkDestroyPipeline(d->device, d->p2g, NULL);
    for (int m = 0; m < 4; m++)
        for (int t = 0; t < 3; t++)
            if (d->scan[m][t]) vkDestroyPipeline(d->device, d->scan[m][t], NULL);
    for (int m = 0; m < SF_COUNT; m++)
        if (d->surf[m]) vkDestroyPipeline(d->device, d->surf[m], NULL);
    if (d->wpipe) vkDestroyPipeline(d->device, d->wpipe, NULL);
    if (d->wpool) vkDestroyDescriptorPool(d->device, d->wpool, NULL);
    if (d->wlayout) vkDestroyPipelineLayout(d->device, d->wlayout, NULL);
    if (d->wdsl) vkDestroyDescriptorSetLayout(d->device, d->wdsl, NULL);
    if (d->dpool) vkDestroyDescriptorPool(d->device, d->dpool, NULL);
    if (d->layout) vkDestroyPipelineLayout(d->device, d->layout, NULL);
    if (d->dsl) vkDestroyDescriptorSetLayout(d->device, d->dsl, NULL);
    if (d->fence) vkDestroyFence(d->device, d->fence, NULL);
    if (d->pool) vkDestroyCommandPool(d->device, d->pool, NULL);
    free(d);
}

bool liquid_gpu_ok(const LiquidGpu* d) { return d && d->ok; }
const char* liquid_gpu_error(const LiquidGpu* d) { return d ? d->error : "no device"; }
double liquid_gpu_last_ms(const LiquidGpu* d) { return d ? d->last_gpu_ms : 0.0; }

static LqGpuSim* sim_find(LiquidGpu* d, uint32_t uid) {
    for (int i = 0; i < d->sim_count; i++)
        if (d->sims[i]->uid == uid) return d->sims[i];
    return NULL;
}

void lq_gpu_set_sdf(LiquidGpu* d, uint32_t uid, struct SdfDevice* dev, struct SdfSet* set, struct SdfStamp* stamp) {
    LqGpuSim* g = d && d->ok ? sim_find(d, uid) : NULL;
    if (!g) return;
    g->sdf_dev = dev;
    g->sdf_set = dev && stamp ? set : NULL;
    g->sdf_stamp = stamp;
}

void lq_gpu_forget(LiquidGpu* d, uint32_t uid) {
    if (!d) return;
    for (int i = 0; i < d->sim_count; i++)
        if (d->sims[i]->uid == uid) {
            vkQueueWaitIdle(d->queue);
            sim_free(d, d->sims[i]);
            d->sims[i] = d->sims[--d->sim_count];
            return;
        }
}

// ---------------------------------------------------------------------------------------------------------------------
// The state of a domain on the GPU
// ---------------------------------------------------------------------------------------------------------------------

static void write_sets(LiquidGpu* d, LqGpuSim* g) {
    for (int s = 0; s < 2; s++) {
        if (!g->set[s]) {
            VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
            ai.descriptorPool = d->dpool;
            ai.descriptorSetCount = 1;
            ai.pSetLayouts = &d->dsl;
            if (vkAllocateDescriptorSets(d->device, &ai, &g->set[s]) != VK_SUCCESS) continue;
        }
        VkDescriptorBufferInfo bi[BINDINGS];
        VkWriteDescriptorSet w[BINDINGS];
        for (int i = 0; i < BINDINGS; i++) {
            int src = i;
            // the other parity swaps the particles' A and B
            if (s == 1 && i >= B_PA_POS && i <= B_PA_C) src = i + 3;
            else if (s == 1 && i >= B_PB_POS && i <= B_PB_C) src = i - 3;
            bi[i].buffer = g->b[src].buf;
            bi[i].offset = 0;
            bi[i].range = VK_WHOLE_SIZE;
            memset(&w[i], 0, sizeof w[i]);
            w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w[i].dstSet = g->set[s];
            w[i].dstBinding = (uint32_t)i;
            w[i].descriptorCount = 1;
            w[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            w[i].pBufferInfo = &bi[i];
        }
        vkUpdateDescriptorSets(d->device, BINDINGS, w, 0, NULL);
    }
}

// Grid buffers for s's grid, particle buffers for at least `cap` particles; the surface buffers for the mesh scale
static LqGpuSim* sim_get(LiquidGpu* d, uint32_t uid, const LqSim* s, int cap) {
    LqGpuSim* g = sim_find(d, uid);
    const LqGrid* gr = &s->g;
    bool grid_same = g && g->nx == gr->nx && g->ny == gr->ny && g->nz == gr->nz && g->rx == gr->rx && g->ry == gr->ry && g->rz == gr->rz;
    int ms = s->set.mesh_scale < 1 ? 1 : s->set.mesh_scale > 4 ? 4 : s->set.mesh_scale;
    int mx = gr->nx * ms + 1, my = gr->ny * ms + 1, mz = gr->nz * ms + 1;
    if (g && grid_same && g->cap >= cap && g->mx == mx && g->my == my && g->mz == mz) return g;
    if (!g) {
        if (d->sim_count == d->sim_cap) {
            int nc = d->sim_cap ? d->sim_cap * 2 : 4;
            LqGpuSim** n = realloc(d->sims, sizeof *n * (size_t)nc);
            if (!n) return NULL;
            d->sims = n;
            d->sim_cap = nc;
        }
        g = calloc(1, sizeof *g);
        if (!g) return NULL;
        g->uid = uid;
        d->sims[d->sim_count++] = g;
    }
    vkQueueWaitIdle(d->queue);
    g->nx = gr->nx, g->ny = gr->ny, g->nz = gr->nz, g->rx = gr->rx, g->ry = gr->ry, g->rz = gr->rz;
    g->sx = gr->sx, g->sy = gr->sy, g->sz = gr->sz;
    g->N = (uint32_t)gr->nodes;
    g->ncells = (uint32_t)((size_t)gr->nx * gr->ny * gr->nz);
    if (cap < 1024) cap = 1024;
    g->cap = cap;
    g->mx = mx, g->my = my, g->mz = mz;
    g->M = (uint32_t)((size_t)mx * my * mz);
    if (!g->vcap) g->vcap = 65536;
    if (!g->qcap) g->qcap = 65536;
    // the multigrid levels (the same as the CPU's)
    g->levels = s->mg_levels;
    uint32_t off = 0, toff = 0;
    for (int l = 0; l < g->levels; l++) {
        g->ldims[l][0] = s->mg[l].nx, g->ldims[l][1] = s->mg[l].ny, g->ldims[l][2] = s->mg[l].nz;
        g->ln[l] = l == 0 ? 0 : (uint32_t)((size_t)s->mg[l].nx * s->mg[l].ny * s->mg[l].nz);
        g->loff[l] = off, g->ltoff[l] = toff;
        off += 4 * g->ln[l];
        toff += g->ln[l];
    }
    VkDeviceSize N = g->N, C = (VkDeviceSize)g->cap;
    VkDeviceSize sizes[BINDINGS] = {
        [B_U] = 16 * N, [B_UO] = 16 * N, [B_ACC] = 32 * N, [B_CELL] = 4 * N, [B_PHI] = 4 * N, [B_PCG] = 32 * N,
        [B_THETA] = 16 * N, [B_SRC] = 4 * N, [B_SPHI] = 4 * N, [B_SVEL] = 16 * N, [B_FVEL] = 16 * N,
        [B_CSTART] = 4 * ((VkDeviceSize)g->ncells + 2), [B_COUNT] = 4 * ((VkDeviceSize)g->ncells + 1),
        [B_PA_POS] = 16 * C, [B_PA_VEL] = 16 * C, [B_PA_C] = 48 * C, [B_PB_POS] = 16 * C, [B_PB_VEL] = 16 * C, [B_PB_C] = 48 * C,
        [B_KEY] = 8 * C, [B_SCR] = 4 * SCR_WORDS, [B_MGF] = 4 * ((VkDeviceSize)off + 4), [B_MGT] = 4 * ((VkDeviceSize)toff + 4),
        [B_FLOW] = 16 * 256, [B_OUT] = 16 * (VkDeviceSize)(s->set.display_max > 0 ? s->set.display_max : 1000000),
        [B_SPHI2] = 8 * (VkDeviceSize)g->M, [B_SIX] = 4 * (2 * (VkDeviceSize)g->M + 4),
        [B_SVERT] = 16 * (VkDeviceSize)g->vcap, [B_SQUAD] = 16 * (VkDeviceSize)g->qcap,
    };
    for (int i = 0; i < BINDINGS; i++) {
        if (sizes[i] > d->max_storage) {
            snprintf(d->error, sizeof d->error, "liquid gpu: buffer %d too large", i);
            lq_gpu_forget(d, uid);
            return NULL;
        }
        if (g->b[i].buf && g->b[i].size >= sizes[i]) continue;
        if (!gbuf_make(d, &g->b[i], sizes[i], false)) {
            snprintf(d->error, sizeof d->error, "liquid gpu: out of GPU memory");
            lq_gpu_forget(d, uid);
            return NULL;
        }
    }
    write_sets(d, g);
    g->src_key = 0;
    return g;
}

// ---------------------------------------------------------------------------------------------------------------------
// Recording
// ---------------------------------------------------------------------------------------------------------------------

typedef struct Rec {
    LiquidGpu* d;
    LqGpuSim* g;
    const LqSim* s;
    VkCommandBuffer cmd;
    Push pc;
    VkPipeline bound;
    bool active; // the fine grid's passes over the active blocks (their variants)
} Rec;

static void barrier(VkCommandBuffer cmd) {
    VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
    mb.srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT;
    mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT |
                       VK_ACCESS_HOST_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, NULL, 0,
                         NULL);
}

static void bind_set(Rec* r) {
    vkCmdBindDescriptorSets(r->cmd, VK_PIPELINE_BIND_POINT_COMPUTE, r->d->layout, 0, 1, &r->g->set[r->g->parity], 0, NULL);
}

// The tag of a pipeline for the profile: liquid.comp's modes, then P2G, the scans and the surface's
static int pipe_tag(const LiquidGpu* d, VkPipeline p) {
    for (int m = 0; m < M_COUNT; m++)
        if (d->main[m] == p || d->act[m] == p) return m;
    if (d->p2g == p) return M_COUNT;
    for (int m = 0; m < 4; m++)
        for (int t = 0; t < 3; t++)
            if (d->scan[m][t] == p) return M_COUNT + 1 + m;
    for (int m = 0; m < SF_COUNT; m++)
        if (d->surf[m] == p) return M_COUNT + 5 + m;
    return 127;
}

static const char* tag_name(int t) {
    static const char* const main[M_COUNT] = { "clear_count", "key", "copy_count", "scatter", "cellsort", "permute", "clear_acc",
                                               "normalize", "classify", "phi", "mark_valid", "extrap", "copy_uo", "forces_bc",
                                               "visc_copy", "visc", "assemble", "matvec", "cg_alpha", "cg_update", "cg_check",
                                               "cg_beta", "cg_dir", "cg_init", "mg_gs", "mg_resid", "mg_restrict", "mg_prolong",
                                               "mg_types", "mg_diag", "mg_zero", "project", "g2p", "advect", "recount", "emit_flag",
                                               "emit", "emit_final", "display", "copy_d", "block_flag", "block_dilate",
                                               "block_list" };
    static const char* const other[] = { "p2g", "scan_local", "scan_add", "dot", "dot_final", "sf_flags", "sf_phi", "sf_smooth",
                                         "sf_vflag", "sf_vert", "sf_qcount", "sf_quad" };
    if (t < M_COUNT) return main[t];
    if (t - M_COUNT < (int)(sizeof other / sizeof other[0])) return other[t - M_COUNT];
    return "?";
}

void liquid_gpu_profile(LiquidGpu* d, bool on) {
    if (!d) return;
    if (on && !d->qp) {
        VkQueryPoolCreateInfo qi = { VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO };
        qi.queryType = VK_QUERY_TYPE_TIMESTAMP;
        qi.queryCount = 4096;
        if (vkCreateQueryPool(d->device, &qi, NULL, &d->qp) != VK_SUCCESS) return;
        VkPhysicalDeviceProperties props;
        vkGetPhysicalDeviceProperties(d->gpu, &props);
        d->ts_ns = props.limits.timestampPeriod;
    }
    d->profile = on && d->qp;
    memset(d->prof_ms, 0, sizeof d->prof_ms);
    memset(d->prof_n, 0, sizeof d->prof_n);
}

void liquid_gpu_profile_print(const LiquidGpu* d) {
    if (!d) return;
    double total = 0;
    for (int t = 0; t < 128; t++) total += d->prof_ms[t];
    for (int round = 0; round < 128; round++) {
        int best = -1;
        for (int t = 0; t < 128; t++)
            if (d->prof_n[t] > 0 && d->prof_ms[t] >= 0 && (best < 0 || d->prof_ms[t] > d->prof_ms[best])) best = t;
        if (best < 0 || d->prof_ms[best] < total * 0.005) break;
        printf("    %-12s %8.1f ms (%5.1f%%) %6d passes\n", tag_name(best), d->prof_ms[best], 100.0 * d->prof_ms[best] / total, d->prof_n[best]);
        ((LiquidGpu*)d)->prof_ms[best] = -d->prof_ms[best] - 1.0; // printed
    }
    for (int t = 0; t < 128; t++)
        if (d->prof_ms[t] < 0) ((LiquidGpu*)d)->prof_ms[t] = -d->prof_ms[t] - 1.0;
    printf("    total GPU    %8.1f ms\n", total);
}

static void run(Rec* r, VkPipeline p, uint32_t groups) {
    if (!groups) return;
    if (p != r->bound) {
        vkCmdBindPipeline(r->cmd, VK_PIPELINE_BIND_POINT_COMPUTE, p);
        r->bound = p;
    }
    vkCmdPushConstants(r->cmd, r->d->layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof r->pc, &r->pc);
    // past the dispatch limit: rows of 65535 workgroups (the shaders' gid() / wgid())
    if (groups > 65535u) vkCmdDispatch(r->cmd, 65535u, (groups + 65534u) / 65535u, 1);
    else vkCmdDispatch(r->cmd, groups, 1, 1);
    LiquidGpu* d = r->d;
    if (d->profile && d->qcount < 4095) {
        vkCmdWriteTimestamp(r->cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, d->qp, (uint32_t)d->qcount);
        d->qtag[d->qcount++] = pipe_tag(d, p);
    }
    barrier(r->cmd);
}

static uint32_t groups_of(uint64_t n) { return (uint32_t)((n + 255) / 256); }

static uint32_t blocks_of(const LqGpuSim* g) { return (uint32_t)((g->nx / 8) * (g->ny / 8) * (g->nz / 8)); }

static void pass(Rec* r, int mode, uint64_t threads) {
    // two workgroups per block; Gauss-Seidel: one per block and colour
    if (r->active && r->d->act[mode]) run(r, r->d->act[mode], (mode == M_MG_GS ? 1 : 2) * blocks_of(r->g));
    else run(r, r->d->main[mode], groups_of(threads));
}
static void pass_misc(Rec* r, int mode, uint64_t threads, int a, int b, int c, int w) {
    r->pc.misc[0] = a, r->pc.misc[1] = b, r->pc.misc[2] = c, r->pc.misc[3] = w;
    pass(r, mode, threads);
}

// Exclusive scan of n uints of target (0 g_cstart, 1 g_six, 2 g_scr) from base, the total at base + n; `lvl` picks
// the scratch area of the block sums
static void scan(Rec* r, int target, uint32_t base, uint32_t n, int lvl) {
    uint32_t nb = (n + 1023) / 1024;
    if (nb <= 1) {
        r->pc.misc[0] = (int)base, r->pc.misc[1] = (int)n, r->pc.misc[2] = 0, r->pc.misc[3] = 1;
        run(r, r->d->scan[S_LOCAL][target], 1);
        return;
    }
    uint32_t sums = SCR_SUMS + (uint32_t)lvl * 70000u;
    r->pc.misc[0] = (int)base, r->pc.misc[1] = (int)n, r->pc.misc[2] = (int)sums, r->pc.misc[3] = 0;
    run(r, r->d->scan[S_LOCAL][target], nb);
    scan(r, 2, sums, nb, lvl + 1);
    r->pc.misc[0] = (int)base, r->pc.misc[1] = (int)n, r->pc.misc[2] = (int)sums, r->pc.misc[3] = 0;
    run(r, r->d->scan[S_ADD][target], groups_of(n));
}

static void dot(Rec* r, int a, int b, int slot) {
    uint32_t np = r->active ? 256u : (r->g->N + 1023) / 1024; // active: 256 workgroups walk the blocks
    r->pc.misc[0] = a, r->pc.misc[1] = b, r->pc.misc[2] = 0, r->pc.misc[3] = 0;
    run(r, r->active ? r->d->dot_act : r->d->scan[R_DOT][0], np);
    r->pc.misc[0] = 0, r->pc.misc[1] = 0, r->pc.misc[2] = (int)np, r->pc.misc[3] = slot;
    run(r, r->d->scan[R_FINAL][0], 1);
}

static void push_base(Rec* r, float dt) {
    const LqSim* s = r->s;
    const LqGpuSim* g = r->g;
    Push* p = &r->pc;
    memset(p, 0, sizeof *p);
    p->dims[0] = g->nx, p->dims[1] = g->ny, p->dims[2] = g->nz, p->dims[3] = (int32_t)g->ncells;
    p->str[0] = g->sx, p->str[1] = g->sy, p->str[2] = (int32_t)g->N, p->str[3] = g->cap;
    p->real[0] = g->rx, p->real[1] = g->ry, p->real[2] = g->rz, p->real[3] = s->set.borders;
    p->oh[0] = s->g.origin.x, p->oh[1] = s->g.origin.y, p->oh[2] = s->g.origin.z, p->oh[3] = s->g.h;
    p->gdt[0] = s->gravity.x, p->gdt[1] = s->gravity.y, p->gdt[2] = s->gravity.z, p->gdt[3] = dt;
    p->par[0] = s->set.flip_ratio, p->par[1] = s->set.use_viscosity ? s->set.viscosity : 0.0f;
    p->par[2] = s->set.compression, p->par[3] = s->set.decompression;
    int ppa = s->set.particles_per_axis < 1 ? 1 : s->set.particles_per_axis > 4 ? 4 : s->set.particles_per_axis;
    p->par2[0] = s->set.surface_tension > 0.0f ? s->set.surface_tension * dt / 1000.0f : 0.0f;
    p->par2[1] = (float)(ppa * ppa * ppa);
    p->par2[2] = s->set.particle_radius;
    p->par2[3] = (float)(uint32_t)s->step_index;
}

// The counting sort of the particles by cell (then id): the alive ones into B, then B becomes A
static void rec_sort(Rec* r) {
    LqGpuSim* g = r->g;
    pass(r, M_CLEAR_COUNT, g->ncells);
    pass(r, M_KEY, (uint64_t)g->cap);
    pass(r, M_COPY_COUNT, g->ncells);
    scan(r, 0, 0, g->ncells, 0);
    pass(r, M_SCATTER, (uint64_t)g->cap);
    pass(r, M_PERMUTE, (uint64_t)g->cap);
    g->parity ^= 1;
    bind_set(r);
}

// z = M^-1 r: the V-cycle (the same steps as the CPU's), one dispatch per step on every level. The coarse levels were
// once one dispatch of a single workgroup with barriers between the steps (liquid_mg.comp, ~11% faster a frame), but
// on the RTX 3060 that kernel gave different results from the same input now and then (more often under load and after
// a simulation with a floating body): the CG then took other iterations and the whitewater differed run to run
// (notas-dev/subchat-liquido-gpu-estado.md).
static void rec_vcycle(Rec* r, int l) {
    LqGpuSim* g = r->g;
    bool was = r->active;
    if (l > 0) r->active = false; // the coarse levels are small: dense
    uint64_t cells = (uint64_t)g->ldims[l][0] * g->ldims[l][1] * g->ldims[l][2];
    uint64_t gs_threads = (uint64_t)((g->ldims[l][0] + 1) / 2) * g->ldims[l][1] * g->ldims[l][2];
    if (l == 0) pass_misc(r, M_MG_ZERO, g->N, 0, 0, 0, 0);
    if (l == g->levels - 1) {
        for (int it = 0; it < 4; it++) {
            pass_misc(r, M_MG_GS, gs_threads, 0, l, 0, 0);
            pass_misc(r, M_MG_GS, gs_threads, 1, l, 0, 0);
            pass_misc(r, M_MG_GS, gs_threads, 1, l, 0, 0);
            pass_misc(r, M_MG_GS, gs_threads, 0, l, 0, 0);
        }
        r->active = was;
        return;
    }
    for (int it = 0; it < LQ_MG_SMOOTH; it++) {
        pass_misc(r, M_MG_GS, gs_threads, 0, l, 0, 0);
        pass_misc(r, M_MG_GS, gs_threads, 1, l, 0, 0);
    }
    pass_misc(r, M_MG_RESID, cells, 0, l, 0, 0);
    uint64_t coarse = (uint64_t)g->ldims[l + 1][0] * g->ldims[l + 1][1] * g->ldims[l + 1][2];
    bool a = r->active;
    r->active = false;
    pass_misc(r, M_MG_RESTRICT, coarse, 0, l, 0, 0);
    r->active = a;
    rec_vcycle(r, l + 1);
    pass_misc(r, M_MG_PROLONG, cells, 0, l, 0, 0);
    for (int it = 0; it < LQ_MG_SMOOTH; it++) {
        pass_misc(r, M_MG_GS, gs_threads, 1, l, 0, 0);
        pass_misc(r, M_MG_GS, gs_threads, 0, l, 0, 0);
    }
    r->active = was;
}

static void rec_extrapolate(Rec* r, int target, int layers) {
    LqGpuSim* g = r->g;
    pass(r, M_MARK_VALID, g->N);
    for (int l = 0; l < layers; l++) pass_misc(r, M_EXTRAP, g->N, target, l & 1, 0, 0);
}

// A substep in three parts, each its own submission: up to the pressure solve's start, chunks of CG iterations (the
// host stops at the convergence: recording all of them costs ~5 us per empty dispatch), then the rest.
static void rec_substep_begin(Rec* r, float dt, bool viscosity) {
    LqGpuSim* g = r->g;
    const LqSim* s = r->s;
    push_base(r, dt);
    vkCmdFillBuffer(r->cmd, g->b[B_SCR].buf, SCR_MAXV * 4, 4, 0); // the advection's max speed
    barrier(r->cmd);
    rec_sort(r);
    // P2G
    pass(r, M_CLEAR_ACC, g->N);
    int bx = g->nx / 8, by = g->ny / 8, bz = g->nz / 8;
    uint32_t hblocks = (uint32_t)(((bx + 1) / 2) * ((by + 1) / 2) * ((bz + 1) / 2));
    for (int c = 0; c < 8; c++) {
        r->pc.misc[0] = c;
        run(r, r->d->p2g, hblocks);
    }
    pass(r, M_NORMALIZE, g->N);
    pass(r, M_CLASSIFY, g->N);
    // the active blocks (liquid in them or next to them): the fine grid's passes from here run only there
    uint32_t nb = blocks_of(g);
    pass(r, M_BLOCK_FLAG, nb);
    pass(r, M_BLOCK_DILATE, nb);
    scan(r, 2, SCR_BLOCKS + 65600, nb, 0);
    pass(r, M_BLOCK_LIST, (uint64_t)nb + 1);
    r->active = true;
    pass(r, M_PHI, g->N);
    rec_extrapolate(r, 0, 2);
    pass(r, M_COPY_UO, g->N);
    pass(r, M_FORCES_BC, g->N);
    if (viscosity) {
        pass(r, M_VISC_COPY, g->N);
        int iters = s->set.viscosity_iterations > 0 ? s->set.viscosity_iterations : 30;
        for (int it = 0; it < iters; it++) {
            pass_misc(r, M_VISC, g->N, 0, 0, 0, 0);
            pass_misc(r, M_VISC, g->N, 1, 0, 0, 0);
        }
    }
    // pressure: the multigrid's coarse types and diagonals, then PCG with the convergence test on the GPU
    pass(r, M_ASSEMBLE, g->N);
    for (int l = 1; l < g->levels; l++) {
        uint64_t cells = (uint64_t)g->ldims[l][0] * g->ldims[l][1] * g->ldims[l][2];
        pass_misc(r, M_MG_TYPES, cells, 0, l, 0, 0);
        pass_misc(r, M_MG_DIAG, cells, 0, l, 0, 0);
    }
    vkCmdFillBuffer(r->cmd, g->b[B_SCR].buf, SCR_CONV * 4, 8, 0);
    float tol = s->set.pressure_tolerance > 0.0f ? s->set.pressure_tolerance : 1e-4f;
    uint32_t tbits;
    memcpy(&tbits, &tol, 4);
    vkCmdFillBuffer(r->cmd, g->b[B_SCR].buf, (SCR_SCAL + PCGS_TOL) * 4, 4, tbits);
    barrier(r->cmd);
    dot(r, PCG_R, PCG_R, PCGS_RR);
    pass(r, M_CG_INIT, 1);
    rec_vcycle(r, 0);
    pass(r, M_COPY_D, g->N);
    dot(r, PCG_R, PCG_Z, PCGS_RZ);
}

static void rec_cg(Rec* r, int iters, int maxit) {
    LqGpuSim* g = r->g;
    for (int it = 0; it < iters; it++) {
        pass(r, M_MATVEC, g->N);
        dot(r, PCG_D, PCG_Q, PCGS_DQ);
        pass(r, M_CG_ALPHA, 1);
        pass(r, M_CG_UPDATE, g->N);
        dot(r, PCG_R, PCG_R, PCGS_RR);
        pass_misc(r, M_CG_CHECK, 1, 0, 0, 0, maxit);
        rec_vcycle(r, 0);
        dot(r, PCG_R, PCG_Z, PCGS_RZNEW);
        pass(r, M_CG_BETA, 1);
        pass(r, M_CG_DIR, g->N);
    }
}

static void rec_substep_end(Rec* r, int max_emit) {
    LqGpuSim* g = r->g;
    const LqSim* s = r->s;
    pass(r, M_PROJECT, g->N);
    int layers = (int)ceilf(s->set.cfl) + 2;
    rec_extrapolate(r, 2, layers); // u and u_old together
    pass(r, M_G2P, (uint64_t)g->cap);
    pass(r, M_ADVECT, (uint64_t)g->cap);
    // inflow: the empty inflow cells (counted after the advection) emit
    if (max_emit > 0) {
        pass(r, M_CLEAR_COUNT, g->ncells);
        pass(r, M_RECOUNT, (uint64_t)g->cap);
        r->pc.par2[3] = (float)(uint32_t)(s->step_index + 1);
        pass_misc(r, M_EMIT_FLAG, g->ncells, LIQ_FLOW_INFLOW, 0, 0, 0);
        scan(r, 0, 0, g->ncells, 0);
        pass(r, M_EMIT, g->ncells);
        pass(r, M_EMIT_FINAL, 1);
    }
}

static VkCommandBuffer cmd_begin(LiquidGpu* d) {
    VkCommandBufferAllocateInfo ai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
    ai.commandPool = d->pool;
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount = 1;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    if (vkAllocateCommandBuffers(d->device, &ai, &cmd) != VK_SUCCESS) return VK_NULL_HANDLE;
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &bi);
    if (d->profile) {
        vkCmdResetQueryPool(cmd, d->qp, 0, 4096);
        vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, d->qp, 0);
        d->qcount = 1;
        d->qtag[0] = -1;
    }
    return cmd;
}

static bool cmd_end(LiquidGpu* d, VkCommandBuffer cmd) {
    vkEndCommandBuffer(cmd);
    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    vkResetFences(d->device, 1, &d->fence);
    bool ok = vkQueueSubmit(d->queue, 1, &si, d->fence) == VK_SUCCESS &&
              vkWaitForFences(d->device, 1, &d->fence, VK_TRUE, 10ull * 1000000000ull) == VK_SUCCESS;
    vkFreeCommandBuffers(d->device, d->pool, 1, &cmd);
    if (!ok) fail(d, "submit");
    if (ok && d->profile && d->qcount > 1) {
        static uint64_t ts[4096];
        if (vkGetQueryPoolResults(d->device, d->qp, 0, (uint32_t)d->qcount, sizeof(uint64_t) * (size_t)d->qcount, ts, sizeof(uint64_t),
                                  VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT) == VK_SUCCESS)
            for (int q = 1; q < d->qcount; q++) {
                int t = d->qtag[q];
                if (t < 0 || t >= 128) continue;
                d->prof_ms[t] += (double)(ts[q] - ts[q - 1]) * d->ts_ns * 1e-6;
                d->prof_n[t]++;
            }
        d->qcount = 0;
    }
    return ok;
}

// The counters (count, next id, CG iterations, max speed) into the small host buffer
static void rec_counters(Rec* r) {
    VkBufferCopy cp = { 0, 0, 32 * 4 };
    vkCmdCopyBuffer(r->cmd, r->g->b[B_SCR].buf, r->d->small.buf, 1, &cp);
    barrier(r->cmd);
}

static void read_counters(LiquidGpu* d, LqGpuSim* g, LqSim* s) {
    const uint32_t* c = d->small.map;
    g->count = (int)c[SCR_COUNT];
    g->next_id = c[SCR_NEXTID];
    s->p.count = g->count;
    s->next_id = g->next_id;
    s->stats.cg_iterations = (int)c[SCR_ITER];
    float res;
    memcpy(&res, &c[SCR_SCAL + PCGS_TOL + 1], 4);
    s->stats.cg_residual = res;
}

// ---------------------------------------------------------------------------------------------------------------------
// The entry points of liquid.c
// ---------------------------------------------------------------------------------------------------------------------

bool lq_gpu_supported(LiquidGpu* d, const LqSim* s) {
    if (!d || !d->ok) return false;
    if ((uint64_t)s->g.nodes * 48 > d->max_storage) return false;
    return true;
}

// Floating bodies: the substep's pressure (the CG's solution), cell types and velocities into the CPU arrays, then the
// bodies' forces summed there (liquid_solver.c's lq_body_forces, the same sum as the CPU solver's).
static bool read_body_pressure(LiquidGpu* d, LqGpuSim* g, LqSim* s, float dt) {
    size_t N = g->N;
    if (!stage_fit(d, (VkDeviceSize)N * 24 + 64)) return fail(d, "staging memory");
    VkCommandBuffer cmd = cmd_begin(d);
    if (!cmd) return false;
    VkBufferCopy cp[3] = { { 0 /* PCG_P (liquid_common.glsl): the first vector */, 0, N * 4 }, { 0, N * 4, N * 4 }, { 0, N * 8, N * 16 } };
    vkCmdCopyBuffer(cmd, g->b[B_PCG].buf, d->stage.buf, 1, &cp[0]);
    vkCmdCopyBuffer(cmd, g->b[B_CELL].buf, d->stage.buf, 1, &cp[1]);
    vkCmdCopyBuffer(cmd, g->b[B_U].buf, d->stage.buf, 1, &cp[2]);
    barrier(cmd);
    if (!cmd_end(d, cmd)) return false;
    const float* pr = d->stage.map;
    const uint32_t* cell = (const uint32_t*)(pr + N);
    const float* u = pr + 2 * N;
    for (size_t i = 0; i < N && i < s->g.nodes; i++) {
        s->pr[i] = pr[i];
        s->type[i] = (uint8_t)(cell[i] & 3u);
        s->u[0][i] = u[4 * i], s->u[1][i] = u[4 * i + 1], s->u[2][i] = u[4 * i + 2];
    }
    lq_body_forces(s, dt);
    return true;
}
// The particles (SoA on the CPU) into the A buffers, the counters
bool lq_gpu_upload(LiquidGpu* d, uint32_t uid, LqSim* s) {
    if (!d || !d->ok) return false;
    int need = s->p.count + s->p.count / 2 + 65536;
    LqGpuSim* g = sim_get(d, uid, s, need);
    if (!g) return false;
    int n = s->p.count;
    VkDeviceSize bytes = (VkDeviceSize)n * 80 + 4 * SCR_WORDS;
    if (!stage_fit(d, bytes)) return fail(d, "staging memory");
    float* pos = d->stage.map;
    float* vel = pos + 4 * (size_t)n;
    float* cc = vel + 4 * (size_t)n;
    for (int p = 0; p < n; p++) {
        pos[4 * p] = s->p.px[p], pos[4 * p + 1] = s->p.py[p], pos[4 * p + 2] = s->p.pz[p];
        memcpy(&pos[4 * p + 3], &s->p.id[p], 4);
        vel[4 * p] = s->p.vx[p], vel[4 * p + 1] = s->p.vy[p], vel[4 * p + 2] = s->p.vz[p], vel[4 * p + 3] = s->p.visc[p];
        const float* C = s->p.c + 9 * (size_t)p;
        float* o = cc + 12 * (size_t)p;
        o[0] = C[0], o[1] = C[1], o[2] = C[2], o[3] = s->p.age[p];
        o[4] = C[3], o[5] = C[4], o[6] = C[5], o[7] = 0.0f;
        o[8] = C[6], o[9] = C[7], o[10] = C[8], o[11] = s->p.life[p];
    }
    uint32_t* scr = (uint32_t*)(cc + 12 * (size_t)n);
    memset(scr, 0, 64 * 4);
    scr[SCR_COUNT] = (uint32_t)n;
    scr[SCR_NEXTID] = s->next_id;
    s->stats.max_speed = lq_max_speed(s);
    VkCommandBuffer cmd = cmd_begin(d);
    if (!cmd) return false;
    g->parity = 0;
    VkBufferCopy cp[4] = { { 0, 0, (VkDeviceSize)n * 16 },
                           { (VkDeviceSize)n * 16, 0, (VkDeviceSize)n * 16 },
                           { (VkDeviceSize)n * 32, 0, (VkDeviceSize)n * 48 },
                           { (VkDeviceSize)n * 80, 0, 64 * 4 } };
    if (n) {
        vkCmdCopyBuffer(cmd, d->stage.buf, g->b[B_PA_POS].buf, 1, &cp[0]);
        vkCmdCopyBuffer(cmd, d->stage.buf, g->b[B_PA_VEL].buf, 1, &cp[1]);
        vkCmdCopyBuffer(cmd, d->stage.buf, g->b[B_PA_C].buf, 1, &cp[2]);
    }
    vkCmdCopyBuffer(cmd, d->stage.buf, g->b[B_SCR].buf, 1, &cp[3]);
    // level table: 8 words per level at MGT_BASE
    uint32_t table[8 * LQ_MG_LEVELS];
    memset(table, 0, sizeof table);
    for (int l = 0; l < g->levels; l++) {
        table[8 * l + 0] = (uint32_t)g->ldims[l][0], table[8 * l + 1] = (uint32_t)g->ldims[l][1], table[8 * l + 2] = (uint32_t)g->ldims[l][2];
        table[8 * l + 3] = g->loff[l], table[8 * l + 4] = g->ln[l], table[8 * l + 5] = g->ltoff[l];
    }
    vkCmdUpdateBuffer(cmd, g->b[B_SCR].buf, MGT_BASE * 4, sizeof table, table);
    // theta starts at 1 (the projection resets what it reads)
    vkCmdFillBuffer(cmd, g->b[B_THETA].buf, 0, VK_WHOLE_SIZE, 0x3F800000u);
    barrier(cmd);
    bool ok = cmd_end(d, cmd);
    g->count = n;
    g->next_id = s->next_id;
    g->src_key = 0;
    g->ww_valid = false; // S16: s->ww goes up with the next whitewater frame
    return ok;
}

// The sources of the frame (when they changed) and the flows
static bool upload_sources(LiquidGpu* d, LqGpuSim* g, const LqSim* s, VkCommandBuffer cmd) {
    uint64_t key = s->src.key;
    if (key && key == g->src_key) return true;
    size_t N = g->N;
    VkDeviceSize bytes = (VkDeviceSize)N * 40 + 16 * 256;
    if (!stage_fit(d, bytes)) return fail(d, "staging memory");
    uint32_t* src = d->stage.map;
    float* sphi = (float*)(src + N);
    float* svel = sphi + N;
    float* fvel = svel + 4 * N;
    float* flow = fvel + 4 * N;
    for (size_t i = 0; i < N; i++) {
        src[i] = (s->src.solid[i] ? 1u : 0u) | ((uint32_t)(s->src.flow[i] + 1) << 8);
        sphi[i] = s->src.sphi[i];
        svel[4 * i] = s->src.svel[0][i], svel[4 * i + 1] = s->src.svel[1][i], svel[4 * i + 2] = s->src.svel[2][i];
        svel[4 * i + 3] = s->src.sadh[i]; // w: the adhesion of a sticky effector next to the cell
        fvel[4 * i] = s->src.fvel[0][i], fvel[4 * i + 1] = s->src.fvel[1][i], fvel[4 * i + 2] = s->src.fvel[2][i], fvel[4 * i + 3] = 0.0f;
        if (s->src.sadh[i] > 0.0f && s->src.flow[i] < 0) { // not an inflow: fvel holds the sticky effector's velocity (w = 1)
            fvel[4 * i] = s->src.sadv[0][i], fvel[4 * i + 1] = s->src.sadv[1][i], fvel[4 * i + 2] = s->src.sadv[2][i];
            fvel[4 * i + 3] = 1.0f;
        }
    }
    memset(flow, 0, 16 * 256);
    for (int f = 0; f < s->flow_count && f < 256; f++) {
        flow[4 * f] = (float)s->flows[f].behavior;
        flow[4 * f + 1] = s->flows[f].viscosity;
        flow[4 * f + 2] = s->flows[f].lifetime;
    }
    VkBufferCopy cp[5] = { { 0, 0, N * 4 }, { N * 4, 0, N * 4 }, { N * 8, 0, N * 16 }, { N * 24, 0, N * 16 }, { N * 40, 0, 16 * 256 } };
    vkCmdCopyBuffer(cmd, d->stage.buf, g->b[B_SRC].buf, 1, &cp[0]);
    vkCmdCopyBuffer(cmd, d->stage.buf, g->b[B_SPHI].buf, 1, &cp[1]);
    vkCmdCopyBuffer(cmd, d->stage.buf, g->b[B_SVEL].buf, 1, &cp[2]);
    vkCmdCopyBuffer(cmd, d->stage.buf, g->b[B_FVEL].buf, 1, &cp[3]);
    vkCmdCopyBuffer(cmd, d->stage.buf, g->b[B_FLOW].buf, 1, &cp[4]);
    barrier(cmd);
    g->src_key = key;
    return true;
}

static int inflow_cells(const LqSim* s) {
    int n = 0;
    for (size_t i = 0; i < s->g.nodes; i++) {
        int f = s->src.flow[i];
        if (f >= 0 && f < s->flow_count && s->flows[f].behavior == LIQ_FLOW_INFLOW) n++;
    }
    return n;
}

bool lq_gpu_step_frame(LiquidGpu* d, uint32_t uid, LqSim* s) {
    if (!d || !d->ok) return false;
    LqGpuSim* g = sim_find(d, uid);
    if (!g) return false;
    double t0 = tl_time_seconds();
    int ppa = s->set.particles_per_axis < 1 ? 1 : s->set.particles_per_axis > 4 ? 4 : s->set.particles_per_axis;
    int max_emit = inflow_cells(s) * ppa * ppa * ppa;
    int smax = s->set.substeps_max >= 1 ? s->set.substeps_max : 1;
    // room for a frame's emission: grow (the state comes back through the CPU) before the buffers fill up
    if (g->count + (int64_t)max_emit * smax > g->cap) {
        if (!lq_gpu_read_particles(d, uid, s) || !lq_gpu_upload(d, uid, s)) return false;
        g = sim_find(d, uid);
        if (!g) return false;
    }
    bool viscosity = s->set.use_viscosity && s->set.viscosity > 0.0f;
    for (int i = 0; !viscosity && i < s->flow_count; i++) viscosity = s->flows[i].viscosity > 0.0f;
    float frame_dt = s->set.time_scale / (s->fps > 0.0f ? s->fps : 24.0f);
    int smin = s->set.substeps_min > 0 ? s->set.substeps_min : 1;
    if (smax < smin) smax = smin;
    float cfl = s->set.cfl > 0.1f ? s->set.cfl : 1.0f;
    float t = 0.0f;
    s->stats.substeps = 0;
    s->stats.ms_sort = s->stats.ms_p2g = s->stats.ms_pressure = s->stats.ms_g2p = 0.0;
    float vmax = s->stats.max_speed;
    lq_body_forces_begin(s);
    bool first = true;
    while (t < frame_dt * 0.9999f && s->stats.substeps < smax) {
        float vm = vmax + sqrtf(fmaxf(v3_len(s->gravity), 1e-6f) * s->g.h);
        float dt = cfl * s->g.h / vm;
        float lo = frame_dt / (float)smax, hi = frame_dt / (float)smin;
        dt = dt < lo ? lo : dt > hi ? hi : dt;
        if (t + dt > frame_dt) dt = frame_dt - t;
        if (s->stats.substeps == smax - 1) dt = frame_dt - t;
        VkCommandBuffer cmd = cmd_begin(d);
        if (!cmd) return false;
        Rec r = { d, g, s, cmd, { 0 }, VK_NULL_HANDLE };
        if (first && (g->sdf_set || g->sdf_stamped)) g->src_key = 0; // the stamp below changes the grids in place
        if (first && !upload_sources(d, g, s, cmd)) {
            vkEndCommandBuffer(cmd);
            vkFreeCommandBuffers(d->device, d->pool, 1, &cmd);
            return false;
        }
        if (first) { // S2: the GPU colliders over what the CPU voxelized
            g->sdf_stamped = false;
            if (g->sdf_set && g->sdf_stamp && sdf_set_count(g->sdf_set) > 0) {
                SdfStampGrid sg = { g->b[B_SRC].buf, g->b[B_SPHI].buf, g->b[B_SVEL].buf, g->nx, g->ny, g->nz, g->sx, g->sy, (int)g->N, s->g.origin, s->g.h };
                sdf_stamp_record(g->sdf_dev, g->sdf_stamp, cmd, g->sdf_set, &sg);
                g->sdf_stamped = true;
            }
        }
        first = false;
        bind_set(&r);
        double ta = tl_time_seconds();
        rec_substep_begin(&r, dt, viscosity);
        // fast paths (session S3): the substep's start and the first CG chunk in one submission, the chunk as long as the
        // last substep needed (the CG passes do nothing once converged: the same result, fewer waits on a shared GPU)
        bool merge = sim_fast();
        if (!merge) {
            if (!cmd_end(d, r.cmd)) return false;
        }
        double tb = tl_time_seconds();
        if (!merge) {
            r.cmd = cmd_begin(d);
            if (!r.cmd) return false;
            r.bound = VK_NULL_HANDLE;
            bind_set(&r);
        }
        // CG in chunks: the first one short (the multigrid often converges in a handful), then 4 at a time
        int maxit = s->set.pressure_iterations > 0 ? s->set.pressure_iterations : 60;
        int done = 0, chunk = 6;
        if (merge && g->cg_last > 4) chunk = g->cg_last + 2;
        while (done < maxit) {
            int k = done + chunk > maxit ? maxit - done : chunk;
            rec_cg(&r, k, maxit);
            rec_counters(&r);
            if (!cmd_end(d, r.cmd)) return false;
            done += k;
            chunk = 4;
            if (((const uint32_t*)d->small.map)[SCR_CONV]) break;
            r.cmd = cmd_begin(d);
            if (!r.cmd) return false;
            r.bound = VK_NULL_HANDLE;
            bind_set(&r);
        }
        g->cg_last = (int)((const uint32_t*)d->small.map)[SCR_ITER];
        double tc = tl_time_seconds();
        r.cmd = cmd_begin(d);
        if (!r.cmd) return false;
        r.bound = VK_NULL_HANDLE;
        bind_set(&r);
        rec_substep_end(&r, max_emit);
        rec_counters(&r);
        if (!cmd_end(d, r.cmd)) return false;
        read_counters(d, g, s);
        double td = tl_time_seconds();
        s->stats.ms_p2g += (tb - ta) * 1000.0, s->stats.ms_pressure += (tc - tb) * 1000.0, s->stats.ms_g2p += (td - tc) * 1000.0;
        uint32_t vb = ((const uint32_t*)d->small.map)[SCR_MAXV];
        memcpy(&vmax, &vb, 4);
        s->step_index++;
        t += dt;
        s->stats.substeps++;
        s->stats.last_dt = dt;
        // floating bodies: the substep's pressure back to the CPU, the bodies' forces summed there
        if (s->src.body_cells > 0 && !read_body_pressure(d, g, s, dt)) return false;
    }
    // the frame's state sorted (the surface and the display read cells), compacted
    VkCommandBuffer cmd = cmd_begin(d);
    if (!cmd) return false;
    Rec r = { d, g, s, cmd, { 0 }, VK_NULL_HANDLE };
    push_base(&r, frame_dt);
    bind_set(&r);
    rec_sort(&r);
    rec_counters(&r);
    if (!cmd_end(d, cmd)) return false;
    read_counters(d, g, s);
    lq_body_forces_end(s);
    s->frame++;
    s->stats.max_speed = vmax;
    s->stats.ms_total = (tl_time_seconds() - t0) * 1000.0;
    d->last_gpu_ms = s->stats.ms_total;
    return true;
}

bool lq_gpu_read_particles(LiquidGpu* d, uint32_t uid, LqSim* s) {
    if (!d || !d->ok) return false;
    LqGpuSim* g = sim_find(d, uid);
    if (!g) return false;
    int n = g->count;
    if (!stage_fit(d, (VkDeviceSize)n * 80 + 64) || !lq_particles_reserve(&s->p, n)) return false;
    VkCommandBuffer cmd = cmd_begin(d);
    if (!cmd) return false;
    int a = g->parity == 0 ? 0 : 3; // the current particles' buffers
    VkBufferCopy cp[3] = { { 0, 0, (VkDeviceSize)n * 16 }, { 0, (VkDeviceSize)n * 16, (VkDeviceSize)n * 16 },
                           { 0, (VkDeviceSize)n * 32, (VkDeviceSize)n * 48 } };
    if (n) {
        vkCmdCopyBuffer(cmd, g->b[B_PA_POS + a].buf, d->stage.buf, 1, &cp[0]);
        vkCmdCopyBuffer(cmd, g->b[B_PA_VEL + a].buf, d->stage.buf, 1, &cp[1]);
        vkCmdCopyBuffer(cmd, g->b[B_PA_C + a].buf, d->stage.buf, 1, &cp[2]);
    }
    barrier(cmd);
    if (!cmd_end(d, cmd)) return false;
    const float* pos = d->stage.map;
    const float* vel = pos + 4 * (size_t)n;
    const float* cc = vel + 4 * (size_t)n;
    for (int p = 0; p < n; p++) {
        s->p.px[p] = pos[4 * p], s->p.py[p] = pos[4 * p + 1], s->p.pz[p] = pos[4 * p + 2];
        memcpy(&s->p.id[p], &pos[4 * p + 3], 4);
        s->p.vx[p] = vel[4 * p], s->p.vy[p] = vel[4 * p + 1], s->p.vz[p] = vel[4 * p + 2], s->p.visc[p] = vel[4 * p + 3];
        const float* o = cc + 12 * (size_t)p;
        float* C = s->p.c + 9 * (size_t)p;
        C[0] = o[0], C[1] = o[1], C[2] = o[2], s->p.age[p] = o[3];
        C[3] = o[4], C[4] = o[5], C[5] = o[6];
        C[6] = o[8], C[7] = o[9], C[8] = o[10], s->p.life[p] = o[11];
    }
    s->p.count = n;
    s->next_id = g->next_id;
    lq_sort_particles(s);
    if (g->ww_valid && !ww_read_full(d, g, &s->ww)) return false; // S16: the exact whitewater comes along
    return true;
}

static bool read_pv(LiquidGpu* d, uint32_t uid, LqParticles* out, bool with_age) {
    if (!d || !d->ok) return false;
    LqGpuSim* g = sim_find(d, uid);
    if (!g) return false;
    int n = g->count;
    if (!stage_fit(d, (VkDeviceSize)n * (with_age ? 80 : 32) + 64) || !lq_particles_reserve(out, n)) return false;
    VkCommandBuffer cmd = cmd_begin(d);
    if (!cmd) return false;
    int a = g->parity == 0 ? 0 : 3;
    VkBufferCopy cp[3] = { { 0, 0, (VkDeviceSize)n * 16 }, { 0, (VkDeviceSize)n * 16, (VkDeviceSize)n * 16 },
                           { 0, (VkDeviceSize)n * 32, (VkDeviceSize)n * 48 } };
    if (n) {
        vkCmdCopyBuffer(cmd, g->b[B_PA_POS + a].buf, d->stage.buf, 1, &cp[0]);
        vkCmdCopyBuffer(cmd, g->b[B_PA_VEL + a].buf, d->stage.buf, 1, &cp[1]);
        if (with_age) vkCmdCopyBuffer(cmd, g->b[B_PA_C + a].buf, d->stage.buf, 1, &cp[2]); // the age is C's 4th float
    }
    barrier(cmd);
    if (!cmd_end(d, cmd)) return false;
    const float* pos = d->stage.map;
    const float* vel = pos + 4 * (size_t)n;
    const float* cc = vel + 4 * (size_t)n;
    for (int p = 0; p < n; p++) {
        out->px[p] = pos[4 * p], out->py[p] = pos[4 * p + 1], out->pz[p] = pos[4 * p + 2];
        out->vx[p] = vel[4 * p], out->vy[p] = vel[4 * p + 1], out->vz[p] = vel[4 * p + 2];
        if (with_age) out->age[p] = cc[12 * (size_t)p + 3];
    }
    out->count = n;
    return true;
}

bool lq_gpu_read_pv(LiquidGpu* d, uint32_t uid, LqParticles* out) { return read_pv(d, uid, out, false); }
bool lq_gpu_read_pva(LiquidGpu* d, uint32_t uid, LqParticles* out) { return read_pv(d, uid, out, true); }

bool lq_gpu_display(LiquidGpu* d, uint32_t uid, const LqSim* s, int max, uint8_t color_by, float* pos, float* val, int* count) {
    if (!d || !d->ok) return false;
    LqGpuSim* g = sim_find(d, uid);
    if (!g) return false;
    if (max < 1) max = 1;
    // by id: every stride-th id has a slot (ids of drained particles leave empty slots)
    uint32_t ids = g->next_id > 0 ? g->next_id : 1;
    uint32_t stride = ids > (uint32_t)max ? (ids + (uint32_t)max - 1) / (uint32_t)max : 1;
    int slots = (int)((ids + stride - 1) / stride);
    if (slots > max) slots = max;
    if ((VkDeviceSize)slots * 16 > g->b[B_OUT].size) slots = (int)(g->b[B_OUT].size / 16);
    if (!stage_fit(d, (VkDeviceSize)slots * 16 + 16)) return false;
    VkCommandBuffer cmd = cmd_begin(d);
    if (!cmd) return false;
    Rec r = { d, g, s, cmd, { 0 }, VK_NULL_HANDLE };
    push_base(&r, 0.0f);
    bind_set(&r);
    vkCmdFillBuffer(cmd, g->b[B_OUT].buf, 0, (VkDeviceSize)slots * 16 + 16, 0x7FC00000u); // NaN: empty
    barrier(cmd);
    pass_misc(&r, M_DISPLAY, (uint64_t)g->count, (int)stride, color_by, slots, 0);
    VkBufferCopy cp = { 0, 0, (VkDeviceSize)slots * 16 };
    if (slots) vkCmdCopyBuffer(cmd, g->b[B_OUT].buf, d->stage.buf, 1, &cp);
    barrier(cmd);
    if (!cmd_end(d, cmd)) return false;
    const float* o = d->stage.map;
    int n = 0;
    for (int q = 0; q < slots; q++) {
        if (o[4 * q] != o[4 * q]) continue;
        pos[3 * n] = o[4 * q], pos[3 * n + 1] = o[4 * q + 1], pos[3 * n + 2] = o[4 * q + 2];
        val[n] = o[4 * q + 3];
        n++;
    }
    *count = n;
    return true;
}

// Taubin relaxation of the GPU's mesh on the CPU (as liquid_surface.c's)
void lq_surface_relax(LqSurface* m, int passes);

bool lq_gpu_surface(LiquidGpu* d, uint32_t uid, const LqSim* s, LqSurface* out) {
    memset(out, 0, sizeof *out);
    if (!d || !d->ok) return false;
    LqGpuSim* g = sim_find(d, uid);
    if (!g) return false;
    int ppa = s->set.particles_per_axis < 1 ? 1 : s->set.particles_per_axis;
    float spacing = s->g.h / (float)ppa, rad = s->set.mesh_radius > 0.05f ? s->set.mesh_radius : 1.0f;
    int ms = s->set.mesh_scale < 1 ? 1 : s->set.mesh_scale > 4 ? 4 : s->set.mesh_scale;
    float hs = s->g.h / (float)ms;
    for (int attempt = 0; attempt < 3; attempt++) {
        VkCommandBuffer cmd = cmd_begin(d);
        if (!cmd) return false;
        Rec r = { d, g, s, cmd, { 0 }, VK_NULL_HANDLE };
        push_base(&r, 0.0f);
        bind_set(&r);
        Push* p = &r.pc;
        run(&r, d->surf[SF_FLAGS], groups_of(g->N));
        p->misc[0] = g->mx, p->misc[1] = g->my, p->misc[2] = g->mz, p->misc[3] = 0;
        p->par[0] = hs, p->par[1] = 2.0f * spacing * rad, p->par[2] = 0.85f * spacing * rad, p->par[3] = 3.0f * p->par[1];
        p->gdt[1] = s->set.mesh_dilate * hs;
        p->dims[3] = g->vcap;
        p->str[3] = g->qcap;
        run(&r, d->surf[SF_PHI], groups_of(g->M));
        int passes = s->set.mesh_smooth < 0 ? 0 : s->set.mesh_smooth > 16 ? 16 : s->set.mesh_smooth;
        for (int it = 0; it < passes; it++) {
            p->misc[3] = it & 1; // first half -> second half, and back
            run(&r, d->surf[SF_SMOOTH], groups_of(g->M));
        }
        if (passes & 1) {
            p->misc[3] = 2;
            run(&r, d->surf[SF_SMOOTH], groups_of(g->M));
        }
        p->misc[3] = 0;
        run(&r, d->surf[SF_VFLAG], groups_of(g->M));
        Push keep = r.pc;
        scan(&r, 1, 0, g->M, 0);
        r.pc = keep;
        run(&r, d->surf[SF_VERT], groups_of(g->M));
        run(&r, d->surf[SF_QCOUNT], groups_of(g->M));
        scan(&r, 1, g->M + 1, g->M, 0);
        r.pc = keep;
        run(&r, d->surf[SF_QUAD], groups_of(g->M));
        // the totals
        VkBufferCopy cp[2] = { { (VkDeviceSize)g->M * 4, 0, 4 }, { ((VkDeviceSize)g->M * 2 + 1) * 4, 4, 4 } };
        vkCmdCopyBuffer(cmd, g->b[B_SIX].buf, d->small.buf, 2, cp);
        barrier(cmd);
        if (!cmd_end(d, cmd)) return false;
        const uint32_t* tot = d->small.map;
        int nv = (int)tot[0], nq = (int)tot[1];
        if (nv > g->vcap || nq > g->qcap) {
            // more than the buffers hold: grow and do it again
            vkQueueWaitIdle(d->queue);
            g->vcap = nv + nv / 2, g->qcap = nq + nq / 2;
            if (!gbuf_make(d, &g->b[B_SVERT], 16 * (VkDeviceSize)g->vcap, false) || !gbuf_make(d, &g->b[B_SQUAD], 16 * (VkDeviceSize)g->qcap, false))
                return fail(d, "out of GPU memory");
            write_sets(d, g);
            continue;
        }
        if (!stage_fit(d, (VkDeviceSize)(nv + nq) * 16 + 16)) return false;
        cmd = cmd_begin(d);
        if (!cmd) return false;
        VkBufferCopy cv = { 0, 0, (VkDeviceSize)nv * 16 }, cq = { 0, (VkDeviceSize)nv * 16, (VkDeviceSize)nq * 16 };
        if (nv) vkCmdCopyBuffer(cmd, g->b[B_SVERT].buf, d->stage.buf, 1, &cv);
        if (nq) vkCmdCopyBuffer(cmd, g->b[B_SQUAD].buf, d->stage.buf, 1, &cq);
        barrier(cmd);
        if (!cmd_end(d, cmd)) return false;
        out->pos = malloc(sizeof(float) * 3 * (size_t)(nv ? nv : 1));
        out->quads = malloc(sizeof(uint32_t) * 4 * (size_t)(nq ? nq : 1));
        if (!out->pos || !out->quads) {
            lq_surface_free(out);
            return false;
        }
        const float* vp = d->stage.map;
        for (int v = 0; v < nv; v++) out->pos[3 * v] = vp[4 * v], out->pos[3 * v + 1] = vp[4 * v + 1], out->pos[3 * v + 2] = vp[4 * v + 2];
        memcpy(out->quads, (const uint8_t*)d->stage.map + (size_t)nv * 16, (size_t)nq * 16);
        out->vert_count = nv, out->quad_count = nq;
        lq_surface_relax(out, s->set.mesh_smooth_vertices);
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------------------------------------------------
// S16: the whitewater on the GPU (shaders/liquid_ww.comp; liquid_whitewater.c is the same method on the CPU)
// ---------------------------------------------------------------------------------------------------------------------
// From the solver's particles where they are: nothing of the liquid is read back. The whitewater lives in two pairs of
// buffers (positions + life, velocities + type) that swap each frame; the frame's result is quantized on the GPU for
// the cache (8 bytes each) and that is all that comes back, with the counters. The exact state (velocities, lives) is
// read only when the state leaves the GPU (lq_gpu_read_particles: checkpoints, the CPU taking over).

enum { WW_CNT = 0, WW_VS, WW_V, WW_N, WW_EMIT, WW_SCAN, WW_BSUM, WW_PA, WW_VA, WW_PB, WW_VB, WW_FLAG, WW_CTR, WW_Q, WW_PAR, WW_BUFS };
enum { WM_BIN = 0, WM_MEAN_NORMAL, WM_ADVECT, WM_SCAN_A, WM_SCAN_B, WM_SCAN_C, WM_COMPACT, WM_EMIT_COUNT, WM_SPAWN, WM_FINAL, WM_QUANT };
#define WW_BINDINGS 18
#define WW_PAR_VEC4 10
#define WWC_OLD 0
#define WWC_ALIVE 1
#define WWC_EMIT 2
#define WWC_NEW 3
#define WW_SMALL 32 // the counters' words in d->small (the solver's take the first 32)

typedef struct WwPush {
    int32_t mode, n, target, pad;
} WwPush;

static void ww_pipeline(LiquidGpu* d) {
    VkDescriptorSetLayoutBinding b[WW_BINDINGS];
    for (int i = 0; i < WW_BINDINGS; i++) {
        memset(&b[i], 0, sizeof b[i]);
        b[i].binding = (uint32_t)i;
        b[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        b[i].descriptorCount = 1;
        b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    VkDescriptorSetLayoutCreateInfo li = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    li.bindingCount = WW_BINDINGS;
    li.pBindings = b;
    if (vkCreateDescriptorSetLayout(d->device, &li, NULL, &d->wdsl) != VK_SUCCESS) return;
    VkPushConstantRange range = { VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(WwPush) };
    VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    pli.setLayoutCount = 1;
    pli.pSetLayouts = &d->wdsl;
    pli.pushConstantRangeCount = 1;
    pli.pPushConstantRanges = &range;
    if (vkCreatePipelineLayout(d->device, &pli, NULL, &d->wlayout) != VK_SUCCESS) return;
    VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, WW_BINDINGS * 16 };
    VkDescriptorPoolCreateInfo dpi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    dpi.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    dpi.maxSets = 16;
    dpi.poolSizeCount = 1;
    dpi.pPoolSizes = &ps;
    if (vkCreateDescriptorPool(d->device, &dpi, NULL, &d->wpool) != VK_SUCCESS) return;
    VkShaderModule m = module(d, liquid_ww_spv, sizeof liquid_ww_spv);
    if (!m) return;
    VkComputePipelineCreateInfo ci = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
    ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    ci.stage.module = m;
    ci.stage.pName = "main";
    ci.layout = d->wlayout;
    if (vkCreateComputePipelines(d->device, gpu_pipeline_cache(), 1, &ci, NULL, &d->wpipe) != VK_SUCCESS) d->wpipe = VK_NULL_HANDLE;
    vkDestroyShaderModule(d->device, m, NULL);
}

static void ww_free(LiquidGpu* d, LqGpuSim* g) {
    if (g->w)
        for (int i = 0; i < WW_BUFS; i++) gbuf_free(d, &g->w[i]);
    free(g->w);
    g->w = NULL;
    if (g->wset) vkFreeDescriptorSets(d->device, d->wpool, 1, &g->wset);
    g->wset = VK_NULL_HANDLE;
    g->ww_cap = g->ww_count = 0;
    g->ww_nodes = 0;
    g->ww_valid = false;
}

static uint32_t ww_blocks(uint32_t n) { return (n + 255u) / 256u; }

// The buffers for the grid's nodes and `cap` whitewater particles (the current ones copied into the new pair)
static bool ww_buffers(LiquidGpu* d, LqGpuSim* g, int cap) {
    if (!g->w && !(g->w = calloc(WW_BUFS, sizeof(GBuf)))) return false;
    VkDeviceSize N = g->N, C = (VkDeviceSize)cap;
    if (g->ww_nodes != g->N) {
        VkDeviceSize sz[WW_SCAN] = { 4 * N, 16 * N, 16 * N, 16 * N, 4 * N };
        for (int i = 0; i < WW_SCAN; i++)
            if (!gbuf_make(d, &g->w[i], sz[i], false)) return false;
        g->ww_nodes = g->N;
        gbuf_free(d, &g->w[WW_SCAN]); // the scan and the block sums depend on both
    }
    if (g->ww_cap >= cap && g->w[WW_SCAN].buf) return true;
    if (!g->w[WW_CTR].buf && !gbuf_make(d, &g->w[WW_CTR], 64, false)) return false;
    if (!g->w[WW_PAR].buf && !gbuf_make(d, &g->w[WW_PAR], 16 * WW_PAR_VEC4, false)) return false;
    VkDeviceSize big = N > C ? N : C;
    GBuf np[4];
    memset(np, 0, sizeof np);
    bool ok = gbuf_make(d, &np[0], 16 * C, false) && gbuf_make(d, &np[1], 16 * C, false) && gbuf_make(d, &np[2], 16 * C, false) &&
              gbuf_make(d, &np[3], 16 * C, false);
    if (ok && g->ww_valid && g->ww_count > 0 && g->w[WW_PA].buf) { // the current ones into the new pair
        VkCommandBuffer cmd = cmd_begin(d);
        ok = cmd != VK_NULL_HANDLE;
        if (ok) {
            int cp = g->ww_cur ? WW_PB : WW_PA;
            VkBufferCopy c = { 0, 0, 16 * (VkDeviceSize)g->ww_count };
            vkCmdCopyBuffer(cmd, g->w[cp].buf, np[0].buf, 1, &c);
            vkCmdCopyBuffer(cmd, g->w[cp + 1].buf, np[1].buf, 1, &c);
            barrier(cmd);
            ok = cmd_end(d, cmd);
        }
    }
    if (!ok) {
        for (int i = 0; i < 4; i++) gbuf_free(d, &np[i]);
        return false;
    }
    for (int i = 0; i < 4; i++) gbuf_free(d, &g->w[WW_PA + i]);
    g->w[WW_PA] = np[0], g->w[WW_VA] = np[1], g->w[WW_PB] = np[2], g->w[WW_VB] = np[3];
    g->ww_cur = 0;
    ok = gbuf_make(d, &g->w[WW_SCAN], 4 * (N + C), false) && gbuf_make(d, &g->w[WW_BSUM], 4 * ((VkDeviceSize)ww_blocks((uint32_t)big) + 2), false) &&
         gbuf_make(d, &g->w[WW_FLAG], 4 * C, false) && gbuf_make(d, &g->w[WW_Q], 8 * C, false);
    if (!ok) return false;
    g->ww_cap = cap;
    return true;
}

static void ww_write_set(LiquidGpu* d, LqGpuSim* g) {
    if (!g->wset) {
        VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
        ai.descriptorPool = d->wpool;
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &d->wdsl;
        if (vkAllocateDescriptorSets(d->device, &ai, &g->wset) != VK_SUCCESS) return;
    }
    int a = g->parity == 0 ? 0 : 3; // the solver's current particles
    int cur = g->ww_cur ? WW_PB : WW_PA, oth = g->ww_cur ? WW_PA : WW_PB;
    VkBuffer bufs[WW_BINDINGS] = { g->b[B_PA_POS + a].buf, g->b[B_SRC].buf, g->w[WW_CNT].buf, g->w[WW_VS].buf, g->w[WW_V].buf,
                                   g->w[WW_N].buf, g->w[WW_EMIT].buf, g->w[WW_SCAN].buf, g->w[WW_BSUM].buf, g->w[cur].buf,
                                   g->w[cur + 1].buf, g->w[oth].buf, g->w[oth + 1].buf, g->w[WW_FLAG].buf, g->w[WW_CTR].buf,
                                   g->w[WW_Q].buf, g->w[WW_PAR].buf, g->b[B_PA_VEL + a].buf };
    VkDescriptorBufferInfo bi[WW_BINDINGS];
    VkWriteDescriptorSet w[WW_BINDINGS];
    for (int i = 0; i < WW_BINDINGS; i++) {
        bi[i] = (VkDescriptorBufferInfo){ bufs[i], 0, VK_WHOLE_SIZE };
        memset(&w[i], 0, sizeof w[i]);
        w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[i].dstSet = g->wset;
        w[i].dstBinding = (uint32_t)i;
        w[i].descriptorCount = 1;
        w[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w[i].pBufferInfo = &bi[i];
    }
    vkUpdateDescriptorSets(d->device, WW_BINDINGS, w, 0, NULL);
}

static void ww_pass(LiquidGpu* d, VkCommandBuffer cmd, int mode, uint32_t n, int target, uint32_t groups) {
    WwPush pc = { mode, (int32_t)n, target, 0 };
    vkCmdPushConstants(cmd, d->wlayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
    if (groups) vkCmdDispatch(cmd, groups, 1, 1);
    barrier(cmd);
}

// The exclusive scan of n values (target 0: the nodes' emission, 1: the whitewater's flags) into WW_SCAN, the total
// into the counters (WWC_EMIT / WWC_ALIVE)
static void ww_scan(LiquidGpu* d, VkCommandBuffer cmd, uint32_t n, int target) {
    uint32_t nb = ww_blocks(n);
    ww_pass(d, cmd, WM_SCAN_A, n, target, nb ? nb : 1);
    ww_pass(d, cmd, WM_SCAN_B, nb, target, 1);
    ww_pass(d, cmd, WM_SCAN_C, n, target, nb ? nb : 1);
}

static bool ww_upload(LiquidGpu* d, LqGpuSim* g, const LqWhitewater* w) {
    int n = w->count;
    g->ww_count = 0;
    if (n <= 0) return true;
    if (!stage_fit(d, (VkDeviceSize)n * 32)) return false;
    float* p = d->stage.map;
    float* v = p + 4 * (size_t)n;
    for (int i = 0; i < n; i++) {
        p[4 * i] = w->px[i], p[4 * i + 1] = w->py[i], p[4 * i + 2] = w->pz[i], p[4 * i + 3] = w->life[i];
        v[4 * i] = w->vx[i], v[4 * i + 1] = w->vy[i], v[4 * i + 2] = w->vz[i], v[4 * i + 3] = (float)w->type[i];
    }
    VkCommandBuffer cmd = cmd_begin(d);
    if (!cmd) return false;
    int cur = g->ww_cur ? WW_PB : WW_PA;
    VkBufferCopy c0 = { 0, 0, 16 * (VkDeviceSize)n }, c1 = { 16 * (VkDeviceSize)n, 0, 16 * (VkDeviceSize)n };
    vkCmdCopyBuffer(cmd, d->stage.buf, g->w[cur].buf, 1, &c0);
    vkCmdCopyBuffer(cmd, d->stage.buf, g->w[cur + 1].buf, 1, &c1);
    barrier(cmd);
    if (!cmd_end(d, cmd)) return false;
    g->ww_count = n;
    return true;
}

static bool ww_read_full(LiquidGpu* d, LqGpuSim* g, LqWhitewater* out) {
    int n = g->ww_count;
    if (!lq_ww_reserve(out, n > 0 ? n : 1)) return false;
    if (n > 0) {
        if (!stage_fit(d, (VkDeviceSize)n * 32)) return false;
        VkCommandBuffer cmd = cmd_begin(d);
        if (!cmd) return false;
        int cur = g->ww_cur ? WW_PB : WW_PA;
        VkBufferCopy c0 = { 0, 0, 16 * (VkDeviceSize)n }, c1 = { 0, 16 * (VkDeviceSize)n, 16 * (VkDeviceSize)n };
        vkCmdCopyBuffer(cmd, g->w[cur].buf, d->stage.buf, 1, &c0);
        vkCmdCopyBuffer(cmd, g->w[cur + 1].buf, d->stage.buf, 1, &c1);
        barrier(cmd);
        if (!cmd_end(d, cmd)) return false;
        const float* p = d->stage.map;
        const float* v = p + 4 * (size_t)n;
        for (int i = 0; i < n; i++) {
            out->px[i] = p[4 * i], out->py[i] = p[4 * i + 1], out->pz[i] = p[4 * i + 2], out->life[i] = p[4 * i + 3];
            out->vx[i] = v[4 * i], out->vy[i] = v[4 * i + 1], out->vz[i] = v[4 * i + 2], out->type[i] = (uint8_t)v[4 * i + 3];
        }
    }
    out->count = n;
    return true;
}

bool lq_gpu_ww_supported(LiquidGpu* d) { return d && d->ok && d->wpipe; }

bool lq_gpu_ww_frame(LiquidGpu* d, uint32_t uid, LqSim* s, float dt, int frame) {
    if (!lq_gpu_ww_supported(d) || dt <= 0.0f) return false;
    LqGpuSim* g = sim_find(d, uid);
    if (!g) return false;
    const LiquidSettings* ls = &s->set;
    double t0 = tl_time_seconds();
    d->ww_trunc = false;
    if (!ls->ww_spray && !ls->ww_foam && !ls->ww_bubbles) { // as the CPU: none wanted, none kept
        s->ww.count = 0;
        g->ww_count = 0;
        g->ww_valid = true;
        d->ww_ms = d->ww_ms_read = 0.0;
        return true;
    }
    int wmax = ls->ww_max > 0 ? ls->ww_max : 0;
    int have = g->ww_valid ? g->ww_count : s->ww.count;
    int64_t want = (int64_t)have * 2 + 65536;
    int cap = (int)(want < wmax ? want : wmax > 0 ? wmax : 1);
    if (cap < have) cap = have;
    if (cap < 1024) cap = 1024;
    if (!ww_buffers(d, g, g->ww_cap >= cap ? g->ww_cap : cap)) return false;
    if (!g->ww_valid && !ww_upload(d, g, &s->ww)) return false;
    ww_write_set(d, g);
    if (!g->wset) return false;
    // the frame's settings
    float par[4 * WW_PAR_VEC4];
    memset(par, 0, sizeof par);
    int ppa = ls->particles_per_axis > 0 ? ls->particles_per_axis : 2;
    float* q = par;
    q[0] = (float)s->g.sx, q[1] = (float)s->g.sy, q[2] = (float)s->g.sz, q[3] = (float)s->g.nodes;
    q[4] = (float)s->g.rx, q[5] = (float)s->g.ry, q[6] = (float)s->g.rz, q[7] = (float)(ppa * ppa * ppa);
    q[8] = s->g.origin.x, q[9] = s->g.origin.y, q[10] = s->g.origin.z, q[11] = s->g.h;
    q[12] = s->gravity.x, q[13] = s->gravity.y, q[14] = s->gravity.z, q[15] = dt;
    q[16] = ls->ww_energy_min, q[17] = ls->ww_energy_max, q[18] = ls->ww_trapped_air_min, q[19] = ls->ww_trapped_air_max;
    q[20] = ls->ww_wave_crest_min, q[21] = ls->ww_wave_crest_max, q[22] = ls->ww_trapped_air_rate, q[23] = ls->ww_wave_crest_rate;
    q[24] = ls->ww_lifetime_min, q[25] = ls->ww_lifetime_max, q[26] = ls->ww_spray_drag, q[27] = ls->ww_bubble_buoyancy;
    q[28] = ls->ww_bubble_drag, q[29] = ls->ww_foam_decay;
    uint32_t fr = (uint32_t)frame, flags = (ls->ww_spray ? 1u : 0u) | (ls->ww_foam ? 2u : 0u) | (ls->ww_bubbles ? 4u : 0u);
    uint32_t room = (uint32_t)(g->ww_cap < wmax ? g->ww_cap : wmax);
    memcpy(&q[30], &fr, 4), memcpy(&q[31], &flags, 4);
    // the cache's quantization box (liquid.c frame_make): the domain's inside
    vec3 lo = v3_add(s->g.origin, v3(s->g.h, s->g.h, s->g.h));
    q[32] = lo.x, q[33] = lo.y, q[34] = lo.z;
    memcpy(&q[35], &room, 4);
    q[36] = (float)s->g.rx * s->g.h, q[37] = (float)s->g.ry * s->g.h, q[38] = (float)s->g.rz * s->g.h;
    uint32_t ctr[16];
    memset(ctr, 0, sizeof ctr);
    ctr[WWC_OLD] = (uint32_t)g->ww_count;
    uint32_t N = g->N, old = (uint32_t)g->ww_count, np = (uint32_t)g->count;
    VkCommandBuffer cmd = cmd_begin(d);
    if (!cmd) return false;
    vkCmdUpdateBuffer(cmd, g->w[WW_PAR].buf, 0, sizeof par, par);
    vkCmdUpdateBuffer(cmd, g->w[WW_CTR].buf, 0, sizeof ctr, ctr);
    vkCmdFillBuffer(cmd, g->w[WW_CNT].buf, 0, VK_WHOLE_SIZE, 0);
    vkCmdFillBuffer(cmd, g->w[WW_VS].buf, 0, VK_WHOLE_SIZE, 0);
    barrier(cmd);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, d->wpipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, d->wlayout, 0, 1, &g->wset, 0, NULL);
    ww_pass(d, cmd, WM_BIN, np, 0, ww_blocks(np));
    ww_pass(d, cmd, WM_MEAN_NORMAL, N, 0, ww_blocks(N));
    // the old ones move first, the dead go (their order kept), then the new ones in the order of their cells
    ww_pass(d, cmd, WM_ADVECT, old, 0, ww_blocks(old));
    ww_scan(d, cmd, old, 1);
    ww_pass(d, cmd, WM_COMPACT, old, 0, ww_blocks(old));
    ww_pass(d, cmd, WM_EMIT_COUNT, N, 0, ww_blocks(N));
    ww_scan(d, cmd, N, 0);
    ww_pass(d, cmd, WM_SPAWN, N, 0, ww_blocks(N));
    ww_pass(d, cmd, WM_FINAL, 1, 0, 1);
    ww_pass(d, cmd, WM_QUANT, (uint32_t)g->ww_cap, 0, ww_blocks((uint32_t)g->ww_cap));
    VkBufferCopy cc = { 0, WW_SMALL * 4, 16 * 4 };
    vkCmdCopyBuffer(cmd, g->w[WW_CTR].buf, d->small.buf, 1, &cc);
    barrier(cmd);
    if (!cmd_end(d, cmd)) return false;
    const uint32_t* c = (const uint32_t*)d->small.map + WW_SMALL;
    int n = (int)c[WWC_NEW];
    // the emission was cut by the buffers, not by the maximum: they grow for the next frame (the CPU would have kept them)
    if ((int64_t)c[WWC_ALIVE] + c[WWC_EMIT] > (int64_t)room && room < (uint32_t)wmax) d->ww_trunc = true;
    g->ww_cur ^= 1;
    g->ww_count = n;
    g->ww_valid = true;
    double t1 = tl_time_seconds();
    // the result for the cache: the quantized positions and types (s->ww holds them dequantized; the velocities and lives
    // stay on the GPU)
    if (!lq_ww_reserve(&s->ww, n > 0 ? n : 1)) return false;
    if (n > 0) {
        if (!stage_fit(d, (VkDeviceSize)n * 8)) return false;
        cmd = cmd_begin(d);
        if (!cmd) return false;
        VkBufferCopy cq = { 0, 0, 8 * (VkDeviceSize)n };
        vkCmdCopyBuffer(cmd, g->w[WW_Q].buf, d->stage.buf, 1, &cq);
        barrier(cmd);
        if (!cmd_end(d, cmd)) return false;
        const uint32_t* r = d->stage.map;
        float sx = q[36] / 65535.0f, sy = q[37] / 65535.0f, sz = q[38] / 65535.0f;
        for (int i = 0; i < n; i++) {
            uint32_t a = r[2 * i], b = r[2 * i + 1];
            s->ww.px[i] = lo.x + (float)(a & 0xFFFFu) * sx, s->ww.py[i] = lo.y + (float)(a >> 16) * sy;
            s->ww.pz[i] = lo.z + (float)(b & 0xFFFFu) * sz;
            s->ww.vx[i] = s->ww.vy[i] = s->ww.vz[i] = 0.0f;
            s->ww.life[i] = 1.0f;
            s->ww.type[i] = (uint8_t)(b >> 16);
        }
    }
    s->ww.count = n;
    double t2 = tl_time_seconds();
    d->ww_ms = (t1 - t0) * 1000.0, d->ww_ms_read = (t2 - t1) * 1000.0;
    return true;
}

void lq_gpu_ww_last(const LiquidGpu* d, double* ms, double* ms_read, bool* truncated) {
    if (ms) *ms = d ? d->ww_ms : 0.0;
    if (ms_read) *ms_read = d ? d->ww_ms_read : 0.0;
    if (truncated) *truncated = d && d->ww_trunc;
}

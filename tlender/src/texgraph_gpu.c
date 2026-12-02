// The Texture Graph on the GPU (texgraph_gpu.h): pool of float images, per-node hashes and kept results, the dispatch
// of every node type (texgraph.c's eval, node by node), the packed outputs and the CPU fallback.
#include "texgraph_gpu.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "kernel/kernel_types.h"
#include "kernel/texgen_kernel.h"
#include "platform.h"
#include "spirv_spec.h"
#include "texgen.h"
#include "texgen_internal.h"

static const uint32_t tgg_pix_spv[] =
#include "texgraph.comp.inc"
    ;
static const uint32_t tgg_box_spv[] =
#include "texgraph_box.comp.inc"
    ;
static const uint32_t tgg_poi_spv[] =
#include "texgraph_poisson.comp.inc"
    ;

// shaders/texgraph.comp's OP_*
enum { OP_PROC = 0, OP_GEN, OP_BLEND, OP_PIX, OP_FIELD, OP_LUMA, OP_PACK, OP_COPY };
// shaders/texgraph_poisson.comp's OP_*
enum { PO_DIV = 0, PO_RESTRICT, PO_UPSAMPLE, PO_GS, PO_CLEAR, PO_SOLVE, PO_REDUCE, PO_STAT, PO_FINAL };
enum { SH_PIX = 0, SH_BOX, SH_POI, SH_COUNT };

typedef struct PcPix {
    int32_t W, H, ch0, ch1, ch2, cho, cmask;
    uint32_t seed;
    int32_t poff, i0, i1, i2;
    float f0, f1;
    int32_t pad0, pad1;
    float c0[4], c1[4], c2[4];
} PcPix;
typedef struct PcBox {
    int32_t W, H, ch, r, cols, konst, pad0, pad1;
    float k[4];
} PcBox;
typedef struct PcPoi {
    int32_t op, W, H, ch, konst, i0, i1, n;
    float f0, pad0, pad1, pad2;
    float k[4];
} PcPoi;

#define TGG_SLOTS 3
#define TGG_SETS 1024           // descriptor sets per command buffer
#define TGG_PAR_FLOATS (1 << 16) // parameter floats per command buffer
#define TGG_PIPES 256
#define TGG_GRAPHS 32
#define TGG_MAX_NODES 1024

typedef struct Buf {
    VkBuffer b;
    VkDeviceMemory m;
    VkDeviceSize size;
    void* map;
} Buf;

// A pooled device buffer: in use by a kept result (or by this evaluation), or free since `serial`.
typedef struct PoolBuf {
    Buf buf;
    bool used;
    uint64_t serial; // the last submission that used it
    uint32_t eval;   // the last evaluation that took it (texgraph_gpu_eval's count)
} PoolBuf;

// An image: a pool buffer, or a constant (Uniform color: no buffer).
typedef struct Img {
    int pb; // pool index, -1 constant / none
    int w, h, ch;
    bool konst;
    float k[4];
} Img;

typedef struct NodeRes {
    uint64_t hash;
    bool valid;
    Img img;
    int alias;          // an Output: the node whose image it is (-1)
    uint32_t changed;   // the evaluation that last made it
    uint32_t run;       // evaluations in a row that made it (animated: 2 or more)
    bool pinned;        // the image of an output this evaluation asked for: kept over the budget until the next one
} NodeRes;

typedef struct Packed {
    int node;
    int format; // KIMG_FORMAT_*
    Buf buf;
    int w, h;
    uint64_t hash; // the image packed (its node's hash)
    uint32_t rev;
} Packed;

typedef struct Graph {
    uint64_t key;
    bool used;
    int n;
    NodeRes* res;
    Packed out[16];
    int nout;
    uint32_t evals;
    uint64_t last_use; // the serial of its last evaluation (the oldest goes when the table is full)
} Graph;

typedef struct Slot {
    VkCommandBuffer cmd;
    VkFence fence;
    bool busy;
    uint64_t serial;
    VkDescriptorPool dpool;
    Buf par;
    uint32_t par_at;
    VkQueryPool qp;
    bool timed;
} Slot;

typedef struct Pipe {
    int shader, op, impl;
    VkPipeline p;
} Pipe;

struct TexGraphGpu {
    VkPhysicalDevice gpu;
    VkDevice device;
    VkQueue queue;
    uint32_t family;
    VkPhysicalDeviceMemoryProperties mem;
    VkDeviceSize max_storage;
    float ts_period;
    bool ok;
    char error[160];
    char warning[256];
    VkCommandPool cmd_pool;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout layout;
    VkShaderModule mod[SH_COUNT];
    Pipe pipes[TGG_PIPES];
    int npipes;
    Slot slot[TGG_SLOTS];
    int cur;            // the slot being recorded, -1
    uint64_t serial, done_serial;
    Buf dummy, stage;   // an unbound binding's buffer; host staging (read back and CPU uploads)
    Buf stat;           // the Poisson's mean and deviation
    PoolBuf* pool;
    int npool, cpool;
    Graph graphs[TGG_GRAPHS];
    int64_t budget;
    uint32_t evals; // evaluations so far (the pool keeps what the last ones used)
    char force_cpu[64];
    TexGraphGpuStats st;
    uint64_t eval_first_serial; // the submissions of the last evaluation (timestamps)
    uint64_t eval_last_serial;
    double eval_gpu_ms;
};

// ======================================================================================================================
// Vulkan helpers
// ======================================================================================================================

static bool fail(TexGraphGpu* g, const char* what) {
    snprintf(g->error, sizeof g->error, "%s", what);
    g->ok = false;
    return false;
}

static uint32_t mem_type(TexGraphGpu* g, uint32_t bits, VkMemoryPropertyFlags want) {
    for (uint32_t i = 0; i < g->mem.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (g->mem.memoryTypes[i].propertyFlags & want) == want) return i;
    return UINT32_MAX;
}

static void buf_destroy(TexGraphGpu* g, Buf* b) {
    if (b->map) vkUnmapMemory(g->device, b->m);
    if (b->b) vkDestroyBuffer(g->device, b->b, NULL);
    if (b->m) vkFreeMemory(g->device, b->m, NULL);
    memset(b, 0, sizeof *b);
}

#define USE_ALL (VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT)

static bool buf_create(TexGraphGpu* g, Buf* b, VkDeviceSize size, VkBufferUsageFlags usage, int host) {
    memset(b, 0, sizeof *b);
    if (size < 64) size = 64;
    VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    bi.size = size;
    bi.usage = usage;
    if (vkCreateBuffer(g->device, &bi, NULL, &b->b) != VK_SUCCESS) return false;
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(g->device, b->b, &req);
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = UINT32_MAX;
    if (host == 2) // read back: cached when there is such a type
        ai.memoryTypeIndex = mem_type(g, req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT |
                                                                VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
    if (ai.memoryTypeIndex == UINT32_MAX)
        ai.memoryTypeIndex = mem_type(g, req.memoryTypeBits, host ? VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
                                                                  : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (ai.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(g->device, &ai, NULL, &b->m) != VK_SUCCESS) {
        vkDestroyBuffer(g->device, b->b, NULL);
        b->b = VK_NULL_HANDLE;
        return false;
    }
    vkBindBufferMemory(g->device, b->b, b->m, 0);
    b->size = size;
    if (host && vkMapMemory(g->device, b->m, 0, size, 0, &b->map) != VK_SUCCESS) {
        buf_destroy(g, b);
        return false;
    }
    return true;
}

static VkShaderModule module(VkDevice device, const uint32_t* code, size_t size) {
    VkShaderModuleCreateInfo ci = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    ci.codeSize = size;
    ci.pCode = code;
    VkShaderModule m = VK_NULL_HANDLE;
    vkCreateShaderModule(device, &ci, NULL, &m);
    return m;
}

// The pipeline of a shader with its OP / IMPL constants (texgraph.comp: frozen in the SPIR-V first, spirv_spec.h)
static VkPipeline pipeline(TexGraphGpu* g, int shader, int op, int impl) {
    for (int i = 0; i < g->npipes; i++)
        if (g->pipes[i].shader == shader && g->pipes[i].op == op && g->pipes[i].impl == impl) return g->pipes[i].p;
    if (g->npipes >= TGG_PIPES) return VK_NULL_HANDLE;
    VkComputePipelineCreateInfo ci = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
    ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    ci.stage.pName = "main";
    ci.layout = g->layout;
    VkShaderModule own = VK_NULL_HANDLE;
    uint32_t consts[2] = { (uint32_t)op, (uint32_t)impl };
    VkSpecializationMapEntry me[2] = { { 0, 0, 4 }, { 1, 4, 4 } };
    VkSpecializationInfo si = { 2, me, sizeof consts, consts };
    if (shader == SH_PIX) {
        SpirvConst sc[2] = { { 0, (uint32_t)op }, { 1, (uint32_t)impl } };
        size_t sz = 0;
        uint32_t* code = spirv_specialize(tgg_pix_spv, sizeof tgg_pix_spv, sc, 2, &sz);
        if (code) {
            own = module(g->device, code, sz);
            free(code);
        }
        ci.stage.module = own ? own : g->mod[SH_PIX];
        ci.stage.pSpecializationInfo = own ? NULL : &si;
    } else
        ci.stage.module = g->mod[shader];
    VkPipeline p = VK_NULL_HANDLE;
    VkResult r = vkCreateComputePipelines(g->device, VK_NULL_HANDLE, 1, &ci, NULL, &p);
    if (own) vkDestroyShaderModule(g->device, own, NULL);
    if (r != VK_SUCCESS) return VK_NULL_HANDLE;
    g->pipes[g->npipes++] = (Pipe){ shader, op, impl, p };
    return p;
}

// --- Submissions --------------------------------------------------------------------------------------------------

static void slot_wait(TexGraphGpu* g, Slot* s) {
    if (!s->busy) return;
    if (vkWaitForFences(g->device, 1, &s->fence, VK_TRUE, 10ull * 1000000000ull) != VK_SUCCESS) { // 10 s: lost
        fprintf(stderr, "[Tlender] grafo de texturas na GPU: a GPU não terminou em 10 s\n");
        fail(g, "GPU timeout");
    }
    s->busy = false;
    if (s->serial > g->done_serial) g->done_serial = s->serial;
    if (s->timed && s->serial >= g->eval_first_serial && s->serial <= g->eval_last_serial) {
        uint64_t ts[2];
        if (vkGetQueryPoolResults(g->device, s->qp, 0, 2, sizeof ts, ts, sizeof ts[0], VK_QUERY_RESULT_64_BIT) == VK_SUCCESS)
            g->eval_gpu_ms += (double)(ts[1] - ts[0]) * g->ts_period * 1e-6;
    }
    s->timed = false;
}

static void poll_done(TexGraphGpu* g) {
    for (int i = 0; i < TGG_SLOTS; i++) {
        Slot* s = &g->slot[i];
        if (s->busy && vkGetFenceStatus(g->device, s->fence) == VK_SUCCESS) slot_wait(g, s);
    }
}

// The command buffer being recorded (begun on the next free slot: after every earlier submission's work)
static VkCommandBuffer rec(TexGraphGpu* g) {
    if (g->cur >= 0) return g->slot[g->cur].cmd;
    int best = 0;
    for (int i = 0; i < TGG_SLOTS; i++) // the oldest one
        if (g->slot[i].serial < g->slot[best].serial) best = i;
    Slot* s = &g->slot[best];
    slot_wait(g, s);
    vkResetDescriptorPool(g->device, s->dpool, 0);
    s->par_at = 0;
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkResetCommandBuffer(s->cmd, 0);
    vkBeginCommandBuffer(s->cmd, &bi);
    vkCmdResetQueryPool(s->cmd, s->qp, 0, 2);
    vkCmdWriteTimestamp(s->cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, s->qp, 0);
    // after every earlier use of these buffers (the renderers' copies of the packed outputs, earlier evaluations)
    VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, NULL, VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_MEMORY_READ_BIT,
                           VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT };
    vkCmdPipelineBarrier(s->cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                         1, &mb, 0, NULL, 0, NULL);
    s->serial = ++g->serial;
    g->cur = best;
    return s->cmd;
}

static void submit(TexGraphGpu* g) {
    if (g->cur < 0) return;
    Slot* s = &g->slot[g->cur];
    // what this wrote, for the later submissions' reads (shaders, copies, the host)
    VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, NULL, VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
                           VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_HOST_READ_BIT };
    vkCmdPipelineBarrier(s->cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_ALL_COMMANDS_BIT | VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    vkCmdWriteTimestamp(s->cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, s->qp, 1);
    vkEndCommandBuffer(s->cmd);
    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
    si.commandBufferCount = 1;
    si.pCommandBuffers = &s->cmd;
    vkResetFences(g->device, 1, &s->fence);
    VkResult r = vkQueueSubmit(g->queue, 1, &si, s->fence);
    if (r != VK_SUCCESS) { // nothing will signal its fence: not waited for (the evaluator stops: ok false)
        fprintf(stderr, "[Tlender] grafo de texturas na GPU: vkQueueSubmit falhou (%d)\n", (int)r);
        fail(g, "vkQueueSubmit");
    }
    s->busy = r == VK_SUCCESS;
    s->timed = s->busy;
    g->cur = -1;
}

void texgraph_gpu_wait(TexGraphGpu* g) {
    if (!g) return;
    submit(g);
    for (int i = 0; i < TGG_SLOTS; i++) slot_wait(g, &g->slot[i]);
}

static void submit_wait(TexGraphGpu* g) { texgraph_gpu_wait(g); }

// A barrier between two dispatches (the next reads what the last wrote; a reused buffer is written after its reads)
static void dep(TexGraphGpu* g) {
    VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, NULL, VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
                           VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT };
    vkCmdPipelineBarrier(rec(g), VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
}

// Parameter floats for this command buffer (a new one when it is full); their offset in floats
static int32_t params_put(TexGraphGpu* g, const float* p, int n) {
    rec(g);
    Slot* s = &g->slot[g->cur];
    if (s->par_at + (uint32_t)n > TGG_PAR_FLOATS) {
        submit(g);
        rec(g);
        s = &g->slot[g->cur];
    }
    int32_t at = (int32_t)s->par_at;
    if (n > 0) memcpy((float*)s->par.map + at, p, sizeof(float) * (size_t)n);
    s->par_at += (uint32_t)((n + 3) & ~3);
    return at;
}

// One dispatch: up to 6 buffers (NULL: the dummy), push constants, groups.
static bool dispatch(TexGraphGpu* g, int shader, int op, int impl, VkBuffer* bufs, int nbuf, const void* pc, size_t pcs, uint32_t gx,
                     uint32_t gy, uint32_t gz) {
    VkPipeline p = pipeline(g, shader, op, impl);
    if (!p) return fail(g, "pipeline");
    rec(g);
    Slot* s = &g->slot[g->cur];
    VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
    ai.descriptorPool = s->dpool;
    ai.descriptorSetCount = 1;
    ai.pSetLayouts = &g->dsl;
    VkDescriptorSet set;
    if (vkAllocateDescriptorSets(g->device, &ai, &set) != VK_SUCCESS) { // this command buffer's sets are used up
        submit(g);
        rec(g);
        s = &g->slot[g->cur];
        ai.descriptorPool = s->dpool;
        if (vkAllocateDescriptorSets(g->device, &ai, &set) != VK_SUCCESS) return fail(g, "descriptor set");
    }
    VkDescriptorBufferInfo bi[6];
    VkWriteDescriptorSet w[6];
    memset(w, 0, sizeof w);
    for (int i = 0; i < 6; i++) {
        VkBuffer b = i < nbuf && bufs[i] ? bufs[i] : g->dummy.b;
        if (i == 4 && (i >= nbuf || !bufs[i])) b = s->par.b; // the parameters by default
        bi[i] = (VkDescriptorBufferInfo){ b, 0, VK_WHOLE_SIZE };
        w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[i].dstSet = set;
        w[i].dstBinding = (uint32_t)i;
        w[i].descriptorCount = 1;
        w[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w[i].pBufferInfo = &bi[i];
    }
    vkUpdateDescriptorSets(g->device, 6, w, 0, NULL);
    vkCmdBindPipeline(s->cmd, VK_PIPELINE_BIND_POINT_COMPUTE, p);
    vkCmdBindDescriptorSets(s->cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g->layout, 0, 1, &set, 0, NULL);
    vkCmdPushConstants(s->cmd, g->layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, (uint32_t)pcs, pc);
    vkCmdDispatch(s->cmd, gx, gy, gz);
    dep(g);
    g->st.dispatches++;
    return true;
}

// ======================================================================================================================
// Pool
// ======================================================================================================================

static int pool_get(TexGraphGpu* g, VkDeviceSize bytes) {
    if (bytes < 64) bytes = 64;
    poll_done(g);
    int best = -1;
    for (int i = 0; i < g->npool; i++) {
        PoolBuf* p = &g->pool[i];
        if (p->used || !p->buf.b || p->buf.size < bytes || p->buf.size > bytes + bytes / 4) continue;
        if (best < 0 || p->buf.size < g->pool[best].buf.size) best = i;
    }
    if (best < 0) {
        for (int i = 0; i < g->npool && best < 0; i++)
            if (!g->pool[i].buf.b) best = i;
        if (best < 0) {
            if (g->npool == g->cpool) {
                int nc = g->cpool ? g->cpool * 2 : 32;
                PoolBuf* q = realloc(g->pool, sizeof *q * (size_t)nc);
                if (!q) return -1;
                memset(q + g->cpool, 0, sizeof *q * (size_t)(nc - g->cpool));
                g->pool = q;
                g->cpool = nc;
            }
            best = g->npool++;
        }
        if (!buf_create(g, &g->pool[best].buf, bytes, USE_ALL, 0)) {
            // out of device memory: free what is free (finished) and try once more
            for (int i = 0; i < g->npool; i++)
                if (!g->pool[i].used && g->pool[i].buf.b && g->pool[i].serial <= g->done_serial) buf_destroy(g, &g->pool[i].buf);
            if (!buf_create(g, &g->pool[best].buf, bytes, USE_ALL, 0)) return -1;
        }
        g->st.pool_bytes += (int64_t)g->pool[best].buf.size;
    }
    g->pool[best].used = true;
    g->pool[best].serial = g->serial + 1;
    g->pool[best].eval = g->evals;
    return best;
}

static void pool_put(TexGraphGpu* g, int i) {
    if (i < 0 || i >= g->npool) return;
    g->pool[i].used = false;
    g->pool[i].serial = g->cur >= 0 ? g->slot[g->cur].serial : g->serial; // still read by those commands
}

static VkBuffer img_buf(TexGraphGpu* g, const Img* im) { return im && !im->konst && im->pb >= 0 ? g->pool[im->pb].buf.b : VK_NULL_HANDLE; }
static VkDeviceSize img_bytes(const Img* im) { return sizeof(float) * (VkDeviceSize)im->w * im->h * im->ch; }

static bool img_new(TexGraphGpu* g, Img* im, int w, int h, int ch) {
    memset(im, 0, sizeof *im);
    im->w = w, im->h = h, im->ch = ch;
    im->pb = pool_get(g, sizeof(float) * (VkDeviceSize)w * h * ch);
    return im->pb >= 0;
}
static void img_drop(TexGraphGpu* g, Img* im) {
    if (!im->konst && im->pb >= 0) pool_put(g, im->pb);
    im->pb = -1;
}

// ======================================================================================================================
// Create / destroy
// ======================================================================================================================

TexGraphGpu* texgraph_gpu_create(VkPhysicalDevice gpu, VkDevice device, VkQueue queue, uint32_t family) {
    TexGraphGpu* g = calloc(1, sizeof *g);
    if (!g) return NULL;
    g->gpu = gpu, g->device = device, g->queue = queue, g->family = family;
    g->cur = -1;
    g->budget = (int64_t)2 << 30;
    g->ok = true;
    vkGetPhysicalDeviceMemoryProperties(gpu, &g->mem);
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(gpu, &props);
    g->max_storage = props.limits.maxStorageBufferRange;
    g->ts_period = props.limits.timestampPeriod;
    VkCommandPoolCreateInfo pi = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
    pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pi.queueFamilyIndex = family;
    if (vkCreateCommandPool(device, &pi, NULL, &g->cmd_pool) != VK_SUCCESS) return fail(g, "command pool"), g;
    VkDescriptorSetLayoutBinding b[6];
    for (int i = 0; i < 6; i++) b[i] = (VkDescriptorSetLayoutBinding){ (uint32_t)i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL };
    VkDescriptorSetLayoutCreateInfo li = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    li.bindingCount = 6;
    li.pBindings = b;
    if (vkCreateDescriptorSetLayout(device, &li, NULL, &g->dsl) != VK_SUCCESS) return fail(g, "layout"), g;
    VkPushConstantRange pr = { VK_SHADER_STAGE_COMPUTE_BIT, 0, 128 };
    VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    pli.setLayoutCount = 1;
    pli.pSetLayouts = &g->dsl;
    pli.pushConstantRangeCount = 1;
    pli.pPushConstantRanges = &pr;
    if (vkCreatePipelineLayout(device, &pli, NULL, &g->layout) != VK_SUCCESS) return fail(g, "pipeline layout"), g;
    g->mod[SH_PIX] = module(device, tgg_pix_spv, sizeof tgg_pix_spv);
    g->mod[SH_BOX] = module(device, tgg_box_spv, sizeof tgg_box_spv);
    g->mod[SH_POI] = module(device, tgg_poi_spv, sizeof tgg_poi_spv);
    if (!g->mod[0] || !g->mod[1] || !g->mod[2]) return fail(g, "shader"), g;
    for (int i = 0; i < TGG_SLOTS; i++) {
        Slot* s = &g->slot[i];
        VkCommandBufferAllocateInfo ai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
        ai.commandPool = g->cmd_pool;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = 1;
        if (vkAllocateCommandBuffers(device, &ai, &s->cmd) != VK_SUCCESS) return fail(g, "command buffer"), g;
        VkFenceCreateInfo fi = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
        if (vkCreateFence(device, &fi, NULL, &s->fence) != VK_SUCCESS) return fail(g, "fence"), g;
        VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 6 * TGG_SETS };
        VkDescriptorPoolCreateInfo dpi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
        dpi.maxSets = TGG_SETS;
        dpi.poolSizeCount = 1;
        dpi.pPoolSizes = &ps;
        if (vkCreateDescriptorPool(device, &dpi, NULL, &s->dpool) != VK_SUCCESS) return fail(g, "descriptor pool"), g;
        if (!buf_create(g, &s->par, sizeof(float) * TGG_PAR_FLOATS, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, 1)) return fail(g, "parameters"), g;
        VkQueryPoolCreateInfo qi = { VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO };
        qi.queryType = VK_QUERY_TYPE_TIMESTAMP;
        qi.queryCount = 2;
        if (vkCreateQueryPool(device, &qi, NULL, &s->qp) != VK_SUCCESS) return fail(g, "query pool"), g;
    }
    if (!buf_create(g, &g->dummy, 256, USE_ALL, 0) || !buf_create(g, &g->stat, 256, USE_ALL, 0)) return fail(g, "buffers"), g;
    return g;
}

bool texgraph_gpu_ok(const TexGraphGpu* g) { return g && g->ok; }
const char* texgraph_gpu_error(const TexGraphGpu* g) { return g ? g->error : "no device"; }
const char* texgraph_gpu_warning(const TexGraphGpu* g) { return g ? g->warning : ""; }
void texgraph_gpu_set_budget(TexGraphGpu* g, int64_t bytes) {
    if (g) g->budget = bytes;
}
void texgraph_gpu_force_cpu(TexGraphGpu* g, const char* kernel_id) {
    if (g) snprintf(g->force_cpu, sizeof g->force_cpu, "%s", kernel_id ? kernel_id : "");
}

static void graph_free(TexGraphGpu* g, Graph* gr) {
    for (int i = 0; i < gr->n; i++) img_drop(g, &gr->res[i].img);
    free(gr->res);
    for (int i = 0; i < gr->nout; i++) buf_destroy(g, &gr->out[i].buf); // the caller waited
    memset(gr, 0, sizeof *gr);
}

void texgraph_gpu_destroy(TexGraphGpu* g) {
    if (!g) return;
    if (g->device) {
        texgraph_gpu_wait(g);
        vkDeviceWaitIdle(g->device); // a renderer's frame may still copy from the packed outputs
        for (int i = 0; i < TGG_GRAPHS; i++)
            if (g->graphs[i].used) graph_free(g, &g->graphs[i]);
        for (int i = 0; i < g->npool; i++) buf_destroy(g, &g->pool[i].buf);
        for (int i = 0; i < TGG_SLOTS; i++) {
            Slot* s = &g->slot[i];
            if (s->fence) vkDestroyFence(g->device, s->fence, NULL);
            if (s->dpool) vkDestroyDescriptorPool(g->device, s->dpool, NULL);
            if (s->qp) vkDestroyQueryPool(g->device, s->qp, NULL);
            buf_destroy(g, &s->par);
        }
        buf_destroy(g, &g->dummy);
        buf_destroy(g, &g->stat);
        buf_destroy(g, &g->stage);
        for (int i = 0; i < g->npipes; i++) vkDestroyPipeline(g->device, g->pipes[i].p, NULL);
        for (int i = 0; i < SH_COUNT; i++)
            if (g->mod[i]) vkDestroyShaderModule(g->device, g->mod[i], NULL);
        if (g->layout) vkDestroyPipelineLayout(g->device, g->layout, NULL);
        if (g->dsl) vkDestroyDescriptorSetLayout(g->device, g->dsl, NULL);
        if (g->cmd_pool) vkDestroyCommandPool(g->device, g->cmd_pool, NULL);
    }
    free(g->pool);
    free(g);
}

// ======================================================================================================================
// Graphs, hashes
// ======================================================================================================================

// n node results, none made yet (no pool buffer: pb -1)
static NodeRes* res_new(int n) {
    NodeRes* r = calloc((size_t)(n ? n : 1), sizeof *r);
    for (int i = 0; r && i < (n ? n : 1); i++) r[i].img.pb = -1, r[i].alias = -1;
    return r;
}

static Graph* graph_get(TexGraphGpu* g, uint64_t key, int n) {
    Graph* free_one = NULL;
    for (int i = 0; i < TGG_GRAPHS; i++) {
        Graph* gr = &g->graphs[i];
        if (gr->used && gr->key == key) {
            if (gr->n != n) { // nodes added or removed: indices moved, start over
                for (int k = 0; k < gr->n; k++) img_drop(g, &gr->res[k].img);
                free(gr->res);
                gr->res = res_new(n);
                gr->n = gr->res ? n : 0;
            }
            return gr->res ? gr : NULL;
        }
        if (!gr->used && !free_one) free_one = gr;
    }
    if (!free_one) { // full: the graph used longest ago goes
        for (int i = 0; i < TGG_GRAPHS; i++)
            if (!free_one || g->graphs[i].last_use < free_one->last_use) free_one = &g->graphs[i];
        texgraph_gpu_wait(g);
        graph_free(g, free_one);
    }
    free_one->res = res_new(n);
    if (!free_one->res) return NULL;
    free_one->used = true;
    free_one->key = key;
    free_one->n = n;
    return free_one;
}

static Graph* graph_find(const TexGraphGpu* g, uint64_t key) {
    for (int i = 0; i < TGG_GRAPHS; i++)
        if (g->graphs[i].used && g->graphs[i].key == key) return (Graph*)&g->graphs[i];
    return NULL;
}

void texgraph_gpu_forget(TexGraphGpu* g, uint64_t key) {
    Graph* gr = g ? graph_find(g, key) : NULL;
    if (!gr) return;
    texgraph_gpu_wait(g);
    graph_free(g, gr);
}

static uint64_t fnv(uint64_t h, const void* p, size_t n) {
    const uint8_t* b = p;
    for (size_t k = 0; k < n; k++) h = (h ^ b[k]) * 1099511628211ull;
    return h;
}

typedef struct Eval {
    TexGraphGpu* g;
    Graph* gr;
    const NodeTree* t;
    const TexGraphCtx* ctx;
    uint64_t* hash;
    uint8_t* hstate; // 0 not yet, 1 being made, 2 done
    uint8_t* state;  // evaluation: 0 not yet, 1 being made, 2 done
    char* err;
    size_t cap;
    int* uses;       // links from each node not consumed yet (an Output's do not count: it shows the image)
    bool over;       // the kept results were over the budget when this began: free what is no longer needed at once
} Eval;

static int link_from(const NodeTree* t, int node, int sock, int* from_sock) {
    int l = nodetree_input_link(t, node, sock);
    if (l < 0) return -1;
    if (from_sock) *from_sock = t->links[l].from_sock;
    return t->links[l].from;
}

// What a node's image is made of: its type and values, its inputs' hashes, the size and the seed
static uint64_t node_hash(Eval* e, int node) {
    if (e->hstate[node] == 2) return e->hash[node];
    if (e->hstate[node] == 1) return 0; // a cycle: the evaluation says so
    e->hstate[node] = 1;
    const Node* n = &e->t->nodes[node];
    uint64_t h = 1469598103934665603ull;
    h = fnv(h, &n->type, sizeof n->type);
    h = fnv(h, n->in, sizeof n->in);
    h = fnv(h, n->prop, sizeof n->prop);
    int wh[3] = { e->ctx->width, e->ctx->height, (int)e->ctx->seed };
    h = fnv(h, wh, sizeof wh);
    for (int s = 0; s < NODE_MAX_IN; s++) {
        int fs = 0, from = link_from(e->t, node, s, &fs);
        if (from < 0) continue;
        uint64_t u[3] = { (uint64_t)s, (uint64_t)fs, node_hash(e, from) };
        h = fnv(h, u, sizeof u);
    }
    e->hash[node] = h ? h : 1;
    e->hstate[node] = 2;
    return e->hash[node];
}

static const char* node_name(const Node* n) {
    const NodeDef* d = node_def(n->type);
    return n->label[0] ? n->label : d ? TR(d->label) : "?";
}

// ======================================================================================================================
// Node evaluation
// ======================================================================================================================

static bool eval(Eval* e, int node);

// The image of an input (NULL when nothing is linked; false on an error)
static bool input(Eval* e, int node, int sock, const Img** out) {
    *out = NULL;
    int from = link_from(e->t, node, sock, NULL);
    if (from < 0) return true;
    if (!eval(e, from)) return false;
    NodeRes* r = &e->gr->res[from];
    *out = r->alias >= 0 ? &e->gr->res[r->alias].img : &r->img;
    return true;
}

static void pc_input(PcPix* pc, VkBuffer* bufs, TexGraphGpu* g, int slot, const Img* im) {
    if (!im) return;
    int* ch = slot == 0 ? &pc->ch0 : slot == 1 ? &pc->ch1 : &pc->ch2;
    *ch = im->ch;
    if (im->konst) {
        pc->cmask |= 1 << slot;
        memcpy(slot == 0 ? pc->c0 : slot == 1 ? pc->c1 : pc->c2, im->k, sizeof im->k);
    } else
        bufs[slot] = img_buf(g, im);
}

static uint32_t groups(int n, int per) { return (uint32_t)((n + per - 1) / per); }

static bool pix(TexGraphGpu* g, int op, int impl, PcPix* pc, VkBuffer* bufs, Img* out, VkBuffer outu) {
    bufs[3] = out ? img_buf(g, out) : VK_NULL_HANDLE;
    bufs[5] = outu;
    return dispatch(g, SH_PIX, op, impl, bufs, 6, pc, sizeof *pc, groups(pc->W, 16), groups(pc->H, 16), 1);
}

// texgen's box blur (tg_blur_image): 3 x (rows, columns), src -> out (a new image), the passes alternating with a
// scratch image
static bool box_blur(TexGraphGpu* g, const Img* src, Img* out, float sigma) {
    int W = src->w, H = src->h, ch = src->ch;
    if (!img_new(g, out, W, H, ch)) return false;
    float wi = sqrtf(4.0f * sigma * sigma + 1.0f);
    int r = (int)tg_floor((wi - 1.0f) * 0.5f + 0.5f);
    if (r < 1) r = 1;
    int rx = r < (W - 1) / 2 ? r : (W - 1) / 2, ry = r < (H - 1) / 2 ? r : (H - 1) / 2;
    int pass_cols[6], np = 0;
    if (sigma >= 0.3f)
        for (int p = 0; p < 3; p++) {
            if (rx > 0) pass_cols[np++] = 0;
            if (ry > 0) pass_cols[np++] = 1;
        }
    if (np == 0) { // a copy
        PcPix pc;
        memset(&pc, 0, sizeof pc);
        pc.W = W, pc.H = H, pc.cho = ch;
        VkBuffer bufs[6] = { 0 };
        pc_input(&pc, bufs, g, 0, src);
        return pix(g, OP_COPY, 0, &pc, bufs, out, VK_NULL_HANDLE);
    }
    Img tmp = { -1 };
    if (np > 1 && !img_new(g, &tmp, W, H, ch)) {
        img_drop(g, out);
        return false;
    }
    const Img* cur = src;
    bool ok = true;
    for (int i = 0; i < np && ok; i++) {
        Img* dst = ((np - 1 - i) % 2 == 0) ? out : &tmp;
        PcBox pc;
        memset(&pc, 0, sizeof pc);
        pc.W = W, pc.H = H, pc.ch = ch, pc.cols = pass_cols[i], pc.r = pass_cols[i] ? ry : rx;
        VkBuffer bufs[6] = { 0 };
        if (cur->konst) {
            pc.konst = 1;
            memcpy(pc.k, cur->k, sizeof pc.k);
        } else
            bufs[0] = img_buf(g, cur);
        bufs[1] = img_buf(g, dst);
        int len = pc.cols ? H : W, lines = pc.cols ? W : H;
        ok = dispatch(g, SH_BOX, 0, 0, bufs, 2, &pc, sizeof pc, groups(lines * ((len + 31) / 32), 64), 1, 1);
        cur = dst;
    }
    if (tmp.pb >= 0) img_drop(g, &tmp);
    if (!ok) img_drop(g, out);
    return ok;
}

static bool poi(TexGraphGpu* g, PcPoi* pc, VkBuffer a, VkBuffer b, int threads) {
    VkBuffer bufs[3] = { a, b, g->stat.b };
    uint32_t n = groups(threads, 256), gx = n, gy = 1;
    if (n > 65535) gx = 65535, gy = groups((int)n, 65535);
    if (pc->op == PO_GS) { // a thread per pixel of one color
        n = groups(((pc->W + 1) / 2) * pc->H, 256);
        gx = n > 65535 ? 65535 : n, gy = n > 65535 ? groups((int)n, 65535) : 1;
    }
    return dispatch(g, SH_POI, 0, 0, bufs, 3, pc, sizeof *pc, gx, gy, 1);
}

// lap(h) = f (W x H, periodic) coarse to fine (texgen_filters.c poisson_pyramid); h a new image
static bool pyramid(TexGraphGpu* g, const Img* f, Img* h) {
    int W = f->w, H = f->h;
    if (!img_new(g, h, W, H, 1)) return false;
    PcPoi pc;
    memset(&pc, 0, sizeof pc);
    pc.W = W, pc.H = H;
    if (W <= 32 || H <= 32 || (W & 1) || (H & 1)) {
        int iters = W <= 32 && H <= 32 ? 400 : 200;
        if (W * H <= 4096) {
            pc.op = PO_SOLVE, pc.i0 = iters;
            return dispatch(g, SH_POI, 0, 0, (VkBuffer[3]){ img_buf(g, f), img_buf(g, h), g->stat.b }, 3, &pc, sizeof pc, 1, 1, 1);
        }
        pc.op = PO_CLEAR;
        if (!poi(g, &pc, img_buf(g, f), img_buf(g, h), W * H)) return false;
        for (int it = 0; it < iters; it++)
            for (int c = 0; c < 2; c++) {
                pc.op = PO_GS, pc.i0 = c;
                if (!poi(g, &pc, img_buf(g, f), img_buf(g, h), W * H)) return false;
            }
        return true;
    }
    int w2 = W / 2, h2 = H / 2;
    Img f2, c;
    if (!img_new(g, &f2, w2, h2, 1)) return false;
    pc.op = PO_RESTRICT;
    bool ok = poi(g, &pc, img_buf(g, f), img_buf(g, &f2), w2 * h2);
    ok = ok && pyramid(g, &f2, &c);
    img_drop(g, &f2);
    if (!ok) return false;
    pc.op = PO_UPSAMPLE, pc.W = W, pc.H = H;
    ok = poi(g, &pc, img_buf(g, &c), img_buf(g, h), W * H);
    img_drop(g, &c);
    int iters = W * H > (1 << 20) ? 8 : 16;
    for (int it = 0; it < iters && ok; it++)
        for (int k = 0; k < 2 && ok; k++) {
            pc.op = PO_GS, pc.i0 = k;
            ok = poi(g, &pc, img_buf(g, f), img_buf(g, h), W * H);
        }
    return ok;
}

// Height from normal (texgen_filters.c height_from_normal)
static bool height_from_normal(TexGraphGpu* g, const Img* src, float strength, bool directx, Img* out) {
    int W = src->w, H = src->h;
    Img f, h;
    if (!img_new(g, &f, W, H, 1)) return false;
    PcPoi pc;
    memset(&pc, 0, sizeof pc);
    pc.op = PO_DIV, pc.W = W, pc.H = H, pc.ch = src->ch, pc.f0 = directx ? 1.0f : 0.0f;
    if (src->konst) pc.konst = 1, memcpy(pc.k, src->k, sizeof pc.k);
    bool ok = poi(g, &pc, src->konst ? VK_NULL_HANDLE : img_buf(g, src), img_buf(g, &f), W * H);
    ok = ok && pyramid(g, &f, &h);
    img_drop(g, &f);
    if (!ok) return false;
    // the mean, then the largest deviation from it: partial results per 256 x 64 pixels, then one workgroup
    int N = W * H, per = 64, parts = (int)groups(N, 256 * per);
    Img part;
    ok = img_new(g, &part, parts, 1, 1);
    for (int mode = 0; mode < 2 && ok; mode++) {
        memset(&pc, 0, sizeof pc);
        pc.op = PO_REDUCE, pc.i0 = per, pc.i1 = mode, pc.n = N;
        ok = dispatch(g, SH_POI, 0, 0, (VkBuffer[3]){ img_buf(g, &h), img_buf(g, &part), g->stat.b }, 3, &pc, sizeof pc, (uint32_t)parts, 1, 1);
        memset(&pc, 0, sizeof pc);
        pc.op = PO_STAT, pc.i0 = mode, pc.n = parts, pc.f0 = (float)N;
        ok = ok && dispatch(g, SH_POI, 0, 0, (VkBuffer[3]){ img_buf(g, &part), g->dummy.b, g->stat.b }, 3, &pc, sizeof pc, 1, 1, 1);
    }
    if (part.pb >= 0) img_drop(g, &part);
    ok = ok && img_new(g, out, W, H, 1);
    if (ok) {
        memset(&pc, 0, sizeof pc);
        pc.op = PO_FINAL, pc.W = W, pc.H = H, pc.f0 = strength;
        ok = poi(g, &pc, img_buf(g, &h), img_buf(g, out), W * H);
        if (!ok) img_drop(g, out);
    }
    img_drop(g, &h);
    return ok;
}

// --- Read back, upload -----------------------------------------------------------------------------------------------

static bool stage_fit(TexGraphGpu* g, VkDeviceSize bytes) {
    if (g->stage.b && g->stage.size >= bytes) return true;
    texgraph_gpu_wait(g); // the staging buffer may be in use by a submission
    buf_destroy(g, &g->stage);
    VkDeviceSize s = (VkDeviceSize)1 << 20;
    while (s < bytes) s *= 2;
    return buf_create(g, &g->stage, s, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, 2);
}

static bool read_buf(TexGraphGpu* g, VkBuffer b, VkDeviceSize bytes, void* out) {
    if (!stage_fit(g, bytes)) {
        snprintf(g->warning, sizeof g->warning, "%s", "read back: no host memory");
        return false;
    }
    VkCommandBuffer cmd = rec(g);
    VkBufferCopy c = { 0, 0, bytes };
    vkCmdCopyBuffer(cmd, b, g->stage.b, 1, &c);
    submit_wait(g);
    memcpy(out, g->stage.map, (size_t)bytes);
    if (g->stage.size > ((VkDeviceSize)256 << 20)) buf_destroy(g, &g->stage); // big read backs are rare: not kept
    return true;
}

static bool img_read(TexGraphGpu* g, const Img* im, TexImage* out) {
    if (!teximage_alloc(out, im->w, im->h, im->ch)) return false;
    size_t px = (size_t)im->w * im->h;
    if (im->konst) {
        for (size_t i = 0; i < px; i++)
            for (int c = 0; c < im->ch; c++) out->data[i * im->ch + c] = im->k[c];
        return true;
    }
    if (!read_buf(g, img_buf(g, im), img_bytes(im), out->data)) {
        teximage_free(out);
        return false;
    }
    return true;
}

static bool img_upload(TexGraphGpu* g, const TexImage* src, Img* out) {
    if (!img_new(g, out, src->width, src->height, src->channels)) return false;
    VkDeviceSize bytes = img_bytes(out);
    if (!stage_fit(g, bytes)) return false;
    submit_wait(g); // the staging buffer is free
    memcpy(g->stage.map, src->data, (size_t)bytes);
    VkCommandBuffer cmd = rec(g);
    VkBufferCopy c = { 0, 0, bytes };
    vkCmdCopyBuffer(cmd, g->stage.b, img_buf(g, out), 1, &c);
    dep(g);
    submit_wait(g); // the staging buffer is reused right away by the next one
    return true;
}

// --- Nodes ------------------------------------------------------------------------------------------------------------

bool texgraph_gpu_node_supported(const TexGraphGpu* g, const NodeTree* t, int node, int width, int height) {
    if (!g || !t || node < 0 || node >= t->node_count) return false;
    int type = t->nodes[node].type;
    if (type == TEXG_NODE_OUTPUT || type == TEXG_NODE_UNIFORM || type == TEXG_NODE_BLEND) return true;
    const TexGenDef* k = texnode_kernel(type);
    if (!k) return false;
    if (g->force_cpu[0] && strcmp(g->force_cpu, k->id) == 0) return false;
    int impl = texgen_impl(k);
    if (impl < 0) return false;
    if ((VkDeviceSize)width * height * 4 * sizeof(float) > g->max_storage) return false; // an RGBA float image
    // Height from normal: the CPU's sweeps of an odd width read a pixel of their own color (sequential, in place)
    if (impl == TG_FILTER_BASE + TGF_HEIGHT_FROM_NORMAL) {
        int W = width, H = height;
        while (!(W <= 32 || H <= 32 || (W & 1) || (H & 1))) W /= 2, H /= 2;
        if ((W & 1) || (H & 1)) return false;
    }
    return true;
}

// A node the GPU does not run: its input read back, texgen on the CPU, the result uploaded
static bool eval_cpu(Eval* e, int node, const TexGenDef* k, const Img* src, Img* out) {
    TexGraphGpu* g = e->g;
    double t0 = tl_time_seconds();
    const Node* n = &e->t->nodes[node];
    float params[4 * NODE_MAX_IN];
    unsigned seed = 0;
    texnode_params(n, params, &seed);
    TexGenInput in;
    memset(&in, 0, sizeof in);
    in.width = e->ctx->width, in.height = e->ctx->height;
    MeshMapSet none;
    memset(&none, 0, sizeof none);
    in.maps = &none;
    in.seed = e->ctx->seed + seed;
    in.uv_scale = 1.0f;
    TexImage s = { 0 }, o = { 0 };
    if (src) {
        if (!img_read(g, src, &s)) return false;
        in.src = &s;
    }
    char ke[160] = "";
    bool ok = texgen_eval(k, params, &in, &o, ke, sizeof ke);
    teximage_free(&s);
    if (!ok) {
        snprintf(e->err, e->cap, "%s: %s", node_name(n), ke[0] ? ke : TR("falhou."));
        return false;
    }
    ok = img_upload(g, &o, out);
    teximage_free(&o);
    g->st.nodes_cpu++;
    g->st.cpu_ms += (tl_time_seconds() - t0) * 1000.0;
    snprintf(g->warning, sizeof g->warning, TR("%s: avaliado na CPU (a GPU não faz este node neste tamanho)."), node_name(n));
    return ok;
}

static bool eval_kernel(Eval* e, int node, const TexGenDef* k, Img* out) {
    TexGraphGpu* g = e->g;
    const Node* n = &e->t->nodes[node];
    int W = e->ctx->width, H = e->ctx->height;
    float params[4 * NODE_MAX_IN];
    memset(params, 0, sizeof params);
    unsigned nseed = 0;
    texnode_params(n, params, &nseed);
    const Img* src = NULL;
    if (k->kind == TEXGEN_FILTER) {
        if (!input(e, node, 0, &src)) return false;
        if (!src) {
            snprintf(e->err, e->cap, TR("%s: o filtro precisa de uma imagem."), node_name(n));
            return false;
        }
    }
    if (!texgraph_gpu_node_supported(g, e->t, node, W, H)) return eval_cpu(e, node, k, src, out);
    int impl = texgen_impl(k);
    PcPix pc;
    memset(&pc, 0, sizeof pc);
    pc.W = W, pc.H = H;
    pc.seed = tg_hash1((e->ctx->seed + nseed) * 0x9e3779b9u + 0x632be5abu);
    pc.poff = params_put(g, params, 4 * (k->param_count > 0 ? k->param_count : 1));
    VkBuffer bufs[6] = { 0 };
    if (k->kind != TEXGEN_FILTER) {
        pc.cho = 1;
        pc.i0 = k->param_count;
        if (!img_new(g, out, W, H, 1)) return false;
        bool ok = pix(g, k->kind == TEXGEN_PROCEDURAL ? OP_PROC : OP_GEN, impl, &pc, bufs, out, VK_NULL_HANDLE);
        if (!ok) img_drop(g, out);
        return ok;
    }
    int f = impl - TG_FILTER_BASE;
    int ch = k->out_channels == 4 ? src->ch : k->out_channels;
    if (f == TGF_HEIGHT_FROM_NORMAL) return height_from_normal(g, src, params[0], params[4] >= 0.5f, out);
    if (f == TGF_BLUR) return box_blur(g, src, out, params[0] * 0.5f);
    Img aux = { -1 }, aux2 = { -1 };
    bool ok = true;
    pc.cho = ch;
    if (f == TGF_SHARPEN || (f == TGF_MASK_BLUR && params[8] >= 0.5f)) {
        ok = box_blur(g, src, &aux, (f == TGF_SHARPEN ? params[4] : params[0]) * 0.5f);
        if (ok) bufs[1] = img_buf(g, &aux), pc.ch1 = aux.ch;
    } else if (f == TGF_WARP || f == TGF_SLOPE_BLUR) {
        int kind = f == TGF_WARP ? 0 : ((int)floorf(params[12] + 0.5f) == 0 ? 1 : 2);
        PcPix fp = pc;
        fp.cho = 2;
        VkBuffer fb[6] = { 0 };
        if (kind == 2) { // the image's own luminance, slightly blurred, is the slope
            Img luma;
            PcPix lp;
            memset(&lp, 0, sizeof lp);
            lp.W = W, lp.H = H, lp.cho = 1;
            VkBuffer lb[6] = { 0 };
            pc_input(&lp, lb, g, 0, src);
            ok = img_new(g, &luma, W, H, 1) && pix(g, OP_LUMA, 0, &lp, lb, &luma, VK_NULL_HANDLE);
            ok = ok && box_blur(g, &luma, &aux2, 1.0f);
            if (luma.pb >= 0) img_drop(g, &luma);
            if (ok) fb[0] = img_buf(g, &aux2), fp.ch0 = 1;
        }
        fp.i0 = kind;
        ok = ok && img_new(g, &aux, W, H, 2) && pix(g, OP_FIELD, 0, &fp, fb, &aux, VK_NULL_HANDLE);
        if (ok) bufs[1] = img_buf(g, &aux), pc.ch1 = 2;
    } else if (f == TGF_CURVES) {
        float lut[TG_CURVE_LUT];
        tg_curves_table(params, lut);
        pc.i0 = params_put(g, lut, TG_CURVE_LUT);
    }
    pc_input(&pc, bufs, g, 0, src);
    ok = ok && img_new(g, out, W, H, ch);
    ok = ok && pix(g, OP_PIX, f, &pc, bufs, out, VK_NULL_HANDLE);
    if (aux.pb >= 0) img_drop(g, &aux);
    if (aux2.pb >= 0) img_drop(g, &aux2);
    return ok;
}

static bool eval_blend(Eval* e, int node, Img* out) {
    TexGraphGpu* g = e->g;
    const Node* n = &e->t->nodes[node];
    const Img *fg, *bg, *mask;
    if (!input(e, node, 0, &fg) || !input(e, node, 1, &bg) || !input(e, node, 2, &mask)) return false;
    if (!fg || !bg) {
        snprintf(e->err, e->cap, TR("%s: faltam o primeiro plano e o fundo."), node_name(n));
        return false;
    }
    int ch = fg->ch > bg->ch ? fg->ch : bg->ch;
    if (ch == 3) ch = 4;
    PcPix pc;
    memset(&pc, 0, sizeof pc);
    pc.W = e->ctx->width, pc.H = e->ctx->height, pc.cho = ch;
    pc.i0 = (int)(n->in[3][0] + 0.5f);
    pc.f0 = n->in[4][0];
    VkBuffer bufs[6] = { 0 };
    pc_input(&pc, bufs, g, 0, fg);
    pc_input(&pc, bufs, g, 1, bg);
    pc_input(&pc, bufs, g, 2, mask);
    if (!img_new(g, out, pc.W, pc.H, ch)) return false;
    bool ok = pix(g, OP_BLEND, 0, &pc, bufs, out, VK_NULL_HANDLE);
    if (!ok) img_drop(g, out);
    return ok;
}

static bool eval(Eval* e, int node) {
    if (e->state[node] == 2) return true;
    const Node* n = &e->t->nodes[node];
    if (e->state[node] == 1) {
        snprintf(e->err, e->cap, TR("%s: o grafo tem um ciclo."), node_name(n));
        return false;
    }
    e->state[node] = 1;
    NodeRes* r = &e->gr->res[node];
    uint64_t h = node_hash(e, node);
    if (r->valid && r->hash == h) { // kept: its inputs need nothing either
        if (r->alias >= 0 && !(e->state[r->alias] == 2 || eval(e, r->alias))) return false;
        e->state[node] = 2;
        e->g->st.nodes_reused++;
        return true;
    }
    Img img;
    memset(&img, 0, sizeof img);
    img.pb = -1;
    int alias = -1;
    bool ok = true;
    const TexGenDef* k = texnode_kernel(n->type);
    if (n->type == TEXG_NODE_OUTPUT) {
        int from = link_from(e->t, node, 0, NULL);
        const Img* in = NULL;
        ok = input(e, node, 0, &in);
        if (ok && !in) {
            snprintf(e->err, e->cap, TR("%s: nada ligado na saída."), node_name(n));
            ok = false;
        }
        if (ok) alias = e->gr->res[from].alias >= 0 ? e->gr->res[from].alias : from;
    } else if (n->type == TEXG_NODE_UNIFORM) {
        img.konst = true;
        img.w = e->ctx->width, img.h = e->ctx->height;
        img.ch = n->in[0][0] >= 0.5f ? 4 : 1;
        memcpy(img.k, n->in[1], sizeof img.k);
    } else if (n->type == TEXG_NODE_BLEND) {
        ok = eval_blend(e, node, &img);
    } else if (k) {
        ok = eval_kernel(e, node, k, &img);
    } else {
        snprintf(e->err, e->cap, TR("%s: node que o grafo de texturas não conhece."), node_name(n));
        ok = false;
    }
    if (!ok && !e->err[0]) snprintf(e->err, e->cap, "%s", e->g->ok ? TR("Memória insuficiente.") : e->g->error);
    if (ok && e->uses) // its inputs are done for: over the budget, an image made this time goes back to the pool now
        for (int sk = 0; sk < NODE_MAX_IN; sk++) {
            int from = link_from(e->t, node, sk, NULL);
            if (from < 0 || n->type == TEXG_NODE_OUTPUT || --e->uses[from] > 0 || !e->over) continue;
            NodeRes* fr = &e->gr->res[from];
            if (fr->changed != e->gr->evals || fr->run < 2 || fr->pinned || fr->img.konst || fr->img.pb < 0) continue;
            img_drop(e->g, &fr->img);
            fr->valid = false;
        }
    if (ok) {
        img_drop(e->g, &r->img); // the old image (the commands recorded before read it: the pool keeps it until then)
        r->img = img;
        r->alias = alias;
        // animated: its hash changed in evaluations in a row (made again with the same hash: it was let go, not animated)
        if (r->hash != h) r->run = r->changed + 1 == e->gr->evals ? r->run + 1 : 1;
        r->hash = h;
        r->valid = true;
        r->changed = e->gr->evals;
        e->g->st.nodes_run++;
    }
    e->state[node] = ok ? 2 : 0;
    return ok;
}

// --- Packed outputs -----------------------------------------------------------------------------------------------

static Packed* packed_of(Graph* gr, int node) {
    for (int i = 0; i < gr->nout; i++)
        if (gr->out[i].node == node) return &gr->out[i];
    return NULL;
}

static bool pack(Eval* e, int node, int format) {
    TexGraphGpu* g = e->g;
    Graph* gr = e->gr;
    NodeRes* r = &gr->res[node];
    const Img* im = r->alias >= 0 ? &gr->res[r->alias].img : &r->img;
    Packed* p = packed_of(gr, node);
    if (!p) {
        if (gr->nout >= (int)(sizeof gr->out / sizeof gr->out[0])) return false;
        p = &gr->out[gr->nout++];
        memset(p, 0, sizeof *p);
        p->node = node;
    }
    int words = format == KIMG_FORMAT_RGBA16 ? 2 : 1;
    VkDeviceSize bytes = sizeof(uint32_t) * (VkDeviceSize)im->w * im->h * words;
    if (p->buf.b && p->hash == r->hash && p->format == format && p->w == im->w && p->h == im->h) return true; // as it is
    if (!p->buf.b || p->buf.size != bytes) {
        texgraph_gpu_wait(g); // a renderer may still copy from the old one: its frame is submitted, wait for it
        buf_destroy(g, &p->buf);
        if (!buf_create(g, &p->buf, bytes, USE_ALL, 0)) return false;
    }
    PcPix pc;
    memset(&pc, 0, sizeof pc);
    pc.W = im->w, pc.H = im->h, pc.i0 = format == KIMG_FORMAT_RGBA16 ? 1 : 0;
    VkBuffer bufs[6] = { 0 };
    pc_input(&pc, bufs, g, 0, im);
    if (!pix(g, OP_PACK, 0, &pc, bufs, NULL, p->buf.b)) return false;
    p->format = format, p->w = im->w, p->h = im->h, p->hash = r->hash;
    p->rev++;
    return true;
}

// Over the budget: the kept results of the nodes made most recently go first (the animated ones), never the ones
// this evaluation needs for its outputs' packs (they are packed already when this runs)
static void keep_budget(TexGraphGpu* g) {
    for (;;) {
        int64_t kept = 0;
        Graph* wg = NULL;
        int wn = -1;
        for (int i = 0; i < TGG_GRAPHS; i++) {
            Graph* gr = &g->graphs[i];
            if (!gr->used) continue;
            for (int k = 0; k < gr->n; k++) {
                NodeRes* r = &gr->res[k];
                if (!r->valid || r->img.konst || r->img.pb < 0) continue;
                kept += (int64_t)img_bytes(&r->img);
                if (r->pinned) continue;
                // the animated ones first (made most times in a row), then the ones made last
                if (!wg || r->run > wg->res[wn].run || (r->run == wg->res[wn].run && r->changed > wg->res[wn].changed)) wg = gr, wn = k;
            }
        }
        g->st.kept_bytes = kept;
        if (kept <= g->budget || !wg) return;
        img_drop(g, &wg->res[wn].img);
        wg->res[wn].valid = false;
        for (int k = 0; k < wg->n; k++) // the outputs showing it are made again next time
            if (wg->res[k].alias == wn) wg->res[k].valid = false;
    }
}

// Free pool buffers that the last evaluations did not take (an animated graph takes the same ones every frame: kept,
// so nothing is allocated again), or all of them beyond keep_free (finished ones only)
static void pool_trim(TexGraphGpu* g, int64_t keep_free, bool recent_too) {
    poll_done(g);
    int64_t free_bytes = 0;
    for (int i = g->npool - 1; i >= 0; i--) {
        PoolBuf* p = &g->pool[i];
        if (p->used || !p->buf.b) continue;
        bool recent = !recent_too && g->evals - p->eval < 3;
        if (recent || free_bytes + (int64_t)p->buf.size <= keep_free) {
            free_bytes += (int64_t)p->buf.size;
            continue;
        }
        if (p->serial > g->done_serial) continue; // a submission still reads it
        g->st.pool_bytes -= (int64_t)p->buf.size;
        buf_destroy(g, &p->buf);
    }
}

void texgraph_gpu_trim(TexGraphGpu* g, int64_t keep_bytes) {
    if (!g) return;
    texgraph_gpu_wait(g);
    int64_t b = g->budget;
    g->budget = keep_bytes;
    keep_budget(g);
    g->budget = b;
    pool_trim(g, 0, true);
}

bool texgraph_gpu_eval(TexGraphGpu* g, uint64_t key, const NodeTree* t, const TexGraphCtx* ctx, const int* nodes, int n,
                       const int* packs, char* err, size_t cap) {
    char local[256] = "";
    if (!err || !cap) err = local, cap = sizeof local;
    err[0] = 0;
    if (!texgraph_gpu_ok(g)) {
        snprintf(err, cap, "%s", g ? g->error : "GPU");
        return false;
    }
    if (!t || ctx->width < 1 || ctx->height < 1 || ctx->maps || t->node_count > TGG_MAX_NODES) {
        snprintf(err, cap, "%s", TR("Nada para avaliar."));
        return false;
    }
    double t0 = tl_time_seconds();
    int dispatches0 = g->st.dispatches;
    memset(&g->st, 0, sizeof g->st - 2 * sizeof(int64_t)); // the sizes stay
    (void)dispatches0;
    g->warning[0] = 0;
    Graph* gr = graph_get(g, key, t->node_count);
    if (!gr) {
        snprintf(err, cap, "%s", TR("Memória insuficiente."));
        return false;
    }
    gr->evals++;
    g->evals++;
    gr->last_use = g->serial + 1;
    int N = t->node_count;
    Eval e = { g, gr, t, ctx, calloc((size_t)N + 1, sizeof(uint64_t)), calloc((size_t)N + 1, 1), calloc((size_t)N + 1, 1), err, cap };
    e.uses = calloc((size_t)N + 1, sizeof(int));
    for (int l = 0; e.uses && l < t->link_count; l++)
        if (t->links[l].from >= 0 && t->links[l].from < N && t->nodes[t->links[l].to].type != TEXG_NODE_OUTPUT) e.uses[t->links[l].from]++;
    int64_t kept = 0;
    for (int i = 0; i < TGG_GRAPHS; i++)
        for (int k = 0; g->graphs[i].used && k < g->graphs[i].n; k++) {
            const NodeRes* r = &g->graphs[i].res[k];
            if (r->valid && !r->img.konst && r->img.pb >= 0) kept += (int64_t)img_bytes(&r->img);
        }
    e.over = kept > g->budget || (int64_t)ctx->width * ctx->height * 16 * N > g->budget; // or an RGBA float per node would be
    { const char* fe = getenv("TLENDER_TEXGRAPH_FREE"); if (fe && fe[0] == '0') e.over = false; } // tests: off
    bool ok = e.hash && e.hstate && e.state;
    for (int i = 0; i < gr->n; i++) gr->res[i].pinned = false;
    g->eval_first_serial = g->serial + 1;
    g->eval_last_serial = UINT64_MAX; // every submission of this evaluation (some are waited inside it)
    g->eval_gpu_ms = 0.0;
    for (int i = 0; ok && i < (nodes ? n : N); i++) {
        int node = nodes ? nodes[i] : i;
        if (node < 0 || node >= N || (!nodes && t->nodes[node].type != TEXG_NODE_OUTPUT)) continue;
        ok = eval(&e, node);
        int fmt = packs ? packs[i] : TEXG_PACK_NONE;
        if (ok && fmt == TEXG_PACK_NONE) { // what the caller reads next (texgraph_gpu_read) stays until the next evaluation
            NodeRes* r = &gr->res[node];
            gr->res[r->alias >= 0 ? r->alias : node].pinned = true;
        }
        if (ok && fmt != TEXG_PACK_NONE && t->nodes[node].type == TEXG_NODE_OUTPUT) ok = pack(&e, node, fmt);
        if (!ok && !err[0]) snprintf(err, cap, "%s", g->ok ? TR("Memória insuficiente.") : g->error);
    }
    if (!ok) snprintf(e.err, e.cap, "%s", err); // already there
    submit(g);
    g->eval_last_serial = g->serial;
    keep_budget(g);
    pool_trim(g, (int64_t)512 << 20, false);
    free(e.hash), free(e.hstate), free(e.state), free(e.uses);
    g->st.cpu_ms += (tl_time_seconds() - t0) * 1000.0;
    return ok;
}

bool texgraph_gpu_read(TexGraphGpu* g, uint64_t key, int node, TexImage* out) {
    memset(out, 0, sizeof *out);
    Graph* gr = g ? graph_find(g, key) : NULL;
    if (!gr || node < 0 || node >= gr->n || !gr->res[node].valid) return false;
    NodeRes* r = &gr->res[node];
    const Img* im = r->alias >= 0 ? &gr->res[r->alias].img : &r->img;
    if (!im->konst && im->pb < 0) return false;
    return img_read(g, im, out);
}

bool texgraph_gpu_packed(const TexGraphGpu* g, uint64_t key, int node, TexGraphGpuPacked* out) {
    Graph* gr = g ? graph_find(g, key) : NULL;
    Packed* p = gr ? packed_of(gr, node) : NULL;
    if (!p || !p->buf.b) return false;
    out->buffer = p->buf.b;
    out->bytes = sizeof(uint32_t) * (VkDeviceSize)p->w * p->h * (p->format == KIMG_FORMAT_RGBA16 ? 2 : 1);
    out->format = p->format, out->width = p->w, out->height = p->h, out->rev = p->rev;
    return true;
}

bool texgraph_gpu_read_packed(TexGraphGpu* g, uint64_t key, int node, uint32_t* words, size_t count) {
    TexGraphGpuPacked p;
    if (!texgraph_gpu_packed(g, key, node, &p) || p.bytes > count * sizeof(uint32_t)) return false;
    return read_buf(g, p.buffer, p.bytes, words);
}

void texgraph_gpu_stats(TexGraphGpu* g, TexGraphGpuStats* out) {
    if (!g) {
        memset(out, 0, sizeof *out);
        return;
    }
    poll_done(g);
    *out = g->st;
    out->gpu_ms = g->eval_gpu_ms;
}

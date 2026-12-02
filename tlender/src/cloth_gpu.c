// The cloth solver's frame on the GPU (shaders/cloth.comp runs kernel/cloth_kernel.h, the CPU's method): every substep
// of the frame in one submission (begin, bounds, the colors' solves and commits, Chebyshev, end), the state staying on
// the GPU between frames. The solver has a compute-only device of its own (device_create below, made on first use
// and kept, like the mesh maps' bake): the simulation runs inside the scene evaluation, which may happen while the
// app's queue is busy with a frame, and on any thread (bakes). One frame at a time uses it (a spin lock).
//
// Per frame the CPU uploads what it changed: the dynamic tail of the data (collider triangles, contact records), the
// pins' targets and the external accelerations; the static part (elements, colors, tethers) once per solver and
// whenever the hinges' stable stiffness is set again; the state only when the CPU changed it (reset, restore from the
// cache). The positions, velocities and last accelerations come back at the end (the cache, the mesh).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#include "cloth_internal.h"
#include "kernel/cloth_layout.h"
#include "platform.h"

static const uint32_t cloth_comp_spv[] =
#include "cloth.comp.inc"
    ;

enum {
    B_X, B_XT, B_Y, B_TGT, B_SMG, B_FD, B_IX, B_XNEW, B_VEL, B_APREV, B_AEXT, B_TGT0, B_TGT1, B_VINFO, B_COLORS, B_CL, B_CLF,
    B_CLM, B_VCL, B_XK, B_XK1, B_FD4, B_SG, B_SV, B_SFILL, B_SSUM, B_VSUM, B_SARGS, CG_BINDINGS
};
enum { M_PARAMS, M_BEGIN, M_BOUND, M_SOLVE, M_COMMIT, M_END, M_CLUSTER, M_GOAL, M_CHEB, M_DETECT, M_SG_CLEAR, M_SG_COUNT,
       M_SG_SCAN1, M_SG_SCAN2, M_SG_SCAN3, M_SG_SCATTER, M_SDETECT, M_VOL1, M_VOL2, M_STRAIN, M_SCHECK, M_SARGS, CG_MODES };

typedef struct CgPush {
    int first, count, n;
    float h, t0, t1, shape_k;
    int clusters;
    float w;
    int inplace; // SOLVE writes x directly (no self contacts: nothing couples the vertices of a color)
} CgPush;

typedef struct ClothDevice {
    VkInstance instance;
    VkPhysicalDevice gpu;
    VkDevice device;
    VkQueue queue;
    uint32_t family;
    VkCommandPool pool;
    char name[256];
} ClothDevice;
static ClothDevice g_dev;
static volatile int32_t g_state; // 0 not tried, 1 ready, -1 unavailable, 2 being made
static volatile int32_t g_lock;
static VkDescriptorSetLayout g_dsl;
static VkPipelineLayout g_layout;
static VkPipeline g_pipe[CG_MODES];
static VkPhysicalDeviceMemoryProperties g_mem;

typedef struct CgBuf {
    VkBuffer buf;
    VkDeviceMemory mem;
    VkDeviceSize size;
} CgBuf;

typedef struct ClothGpu ClothGpu;
struct ClothGpu {
    CgBuf b[CG_BINDINGS];
    CgBuf staging;      // uploads (write-combined is fine)
    void* map;
    CgBuf readback;     // the state coming back: cached host memory (reading write-combined memory takes tens of ms)
    void* rmap;
    bool rcoherent;
    VkDescriptorPool pool;
    VkDescriptorSet set;
    VkCommandBuffer cmd;
    VkFence fence;
    bool desc_dirty;
    bool static_ok;      // the static part of fd / ix and the per-vertex constants are on the GPU
    float static_h;      // the substep the static part was uploaded with (the hinges' stiffness)
    int static_fd, static_ix;
};

static int find_memory(uint32_t bits, VkMemoryPropertyFlags want) {
    for (uint32_t i = 0; i < g_mem.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (g_mem.memoryTypes[i].propertyFlags & want) == want) return (int)i;
    return -1;
}

static void buf_destroy(CgBuf* b) {
    if (b->buf) vkDestroyBuffer(g_dev.device, b->buf, NULL);
    if (b->mem) vkFreeMemory(g_dev.device, b->mem, NULL);
    memset(b, 0, sizeof *b);
}

static bool buf_create(CgBuf* b, VkDeviceSize size, VkBufferUsageFlags usage, VkMemoryPropertyFlags want) {
    memset(b, 0, sizeof *b);
    if (size < 64) size = 64;
    VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    bi.size = size;
    bi.usage = usage;
    bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(g_dev.device, &bi, NULL, &b->buf) != VK_SUCCESS) return false;
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(g_dev.device, b->buf, &req);
    int type = find_memory(req.memoryTypeBits, want);
    if (type < 0) {
        buf_destroy(b);
        return false;
    }
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = (uint32_t)type;
    if (vkAllocateMemory(g_dev.device, &ai, NULL, &b->mem) != VK_SUCCESS) {
        buf_destroy(b);
        return false;
    }
    vkBindBufferMemory(g_dev.device, b->buf, b->mem, 0);
    b->size = size;
    return true;
}

// A compute-only Vulkan 1.2 device without a window (the first GPU with a compute queue; discrete ones first).
static bool device_create(void) {
    VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO };
    app.pApplicationName = "Tlender cloth";
    app.apiVersion = VK_API_VERSION_1_2;
    VkInstanceCreateInfo ici = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
    ici.pApplicationInfo = &app;
    if (vkCreateInstance(&ici, NULL, &g_dev.instance) != VK_SUCCESS) return false;
    uint32_t n = 0;
    vkEnumeratePhysicalDevices(g_dev.instance, &n, NULL);
    VkPhysicalDevice* gpus = calloc(n ? n : 1, sizeof *gpus);
    if (!gpus) return false;
    vkEnumeratePhysicalDevices(g_dev.instance, &n, gpus);
    for (int pass = 0; pass < 2 && !g_dev.gpu; pass++)
        for (uint32_t i = 0; i < n && !g_dev.gpu; i++) {
            VkPhysicalDeviceProperties p;
            vkGetPhysicalDeviceProperties(gpus[i], &p);
            if (pass == 0 && p.deviceType != VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) continue;
            if (p.apiVersion < VK_API_VERSION_1_2) continue;
            uint32_t qn = 0;
            vkGetPhysicalDeviceQueueFamilyProperties(gpus[i], &qn, NULL);
            VkQueueFamilyProperties* q = calloc(qn ? qn : 1, sizeof *q);
            if (!q) continue;
            vkGetPhysicalDeviceQueueFamilyProperties(gpus[i], &qn, q);
            for (uint32_t f = 0; f < qn; f++)
                if (q[f].queueFlags & VK_QUEUE_COMPUTE_BIT) {
                    g_dev.gpu = gpus[i];
                    g_dev.family = f;
                    snprintf(g_dev.name, sizeof g_dev.name, "%s", p.deviceName);
                    break;
                }
            free(q);
        }
    free(gpus);
    if (!g_dev.gpu) return false;
    float prio = 1.0f;
    VkDeviceQueueCreateInfo qi = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO };
    qi.queueFamilyIndex = g_dev.family;
    qi.queueCount = 1;
    qi.pQueuePriorities = &prio;
    VkDeviceCreateInfo dci = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO };
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qi;
    if (vkCreateDevice(g_dev.gpu, &dci, NULL, &g_dev.device) != VK_SUCCESS) return false;
    vkGetDeviceQueue(g_dev.device, g_dev.family, 0, &g_dev.queue);
    VkCommandPoolCreateInfo pi = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
    pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pi.queueFamilyIndex = g_dev.family;
    return vkCreateCommandPool(g_dev.device, &pi, NULL, &g_dev.pool) == VK_SUCCESS;
}

const char* cloth_gpu_name(void) { return cloth_gpu_available() ? g_dev.name : ""; }

static bool pipelines_create(void) {
    vkGetPhysicalDeviceMemoryProperties(g_dev.gpu, &g_mem);
    VkDescriptorSetLayoutBinding b[CG_BINDINGS];
    for (int i = 0; i < CG_BINDINGS; i++)
        b[i] = (VkDescriptorSetLayoutBinding){ (uint32_t)i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL };
    VkDescriptorSetLayoutCreateInfo li = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    li.bindingCount = CG_BINDINGS;
    li.pBindings = b;
    if (vkCreateDescriptorSetLayout(g_dev.device, &li, NULL, &g_dsl) != VK_SUCCESS) return false;
    VkPushConstantRange pr = { VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(CgPush) };
    VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    pli.setLayoutCount = 1;
    pli.pSetLayouts = &g_dsl;
    pli.pushConstantRangeCount = 1;
    pli.pPushConstantRanges = &pr;
    if (vkCreatePipelineLayout(g_dev.device, &pli, NULL, &g_layout) != VK_SUCCESS) return false;
    VkShaderModuleCreateInfo si = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    si.codeSize = sizeof cloth_comp_spv;
    si.pCode = cloth_comp_spv;
    VkShaderModule mod;
    if (vkCreateShaderModule(g_dev.device, &si, NULL, &mod) != VK_SUCCESS) return false;
    VkComputePipelineCreateInfo ci = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
    ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    ci.stage.module = mod;
    ci.stage.pName = "main";
    ci.layout = g_layout;
    bool ok = true;
    for (int m = 0; m < CG_MODES && ok; m++) {
        int val = m;
        VkSpecializationMapEntry me = { 0, 0, sizeof(int) };
        VkSpecializationInfo spec = { 1, &me, sizeof val, &val };
        ci.stage.pSpecializationInfo = &spec;
        ok = vkCreateComputePipelines(g_dev.device, VK_NULL_HANDLE, 1, &ci, NULL, &g_pipe[m]) == VK_SUCCESS;
    }
    vkDestroyShaderModule(g_dev.device, mod, NULL);
    return ok;
}

bool cloth_gpu_available(void) {
    const char* off = getenv("TLENDER_CLOTH_NO_GPU");
    if (off && off[0] == '1') return false;
    for (;;) {
        int32_t s = tl_atomic_load(&g_state);
        if (s == 1) return true;
        if (s == -1) return false;
        if (s == 0 && tl_atomic_cas(&g_state, 0, 2)) {
            bool ok = device_create() && pipelines_create();
            tl_atomic_store(&g_state, ok ? 1 : -1);
            return ok;
        }
        tl_yield();
    }
}

static void cg_lock(void) {
    while (!tl_atomic_cas(&g_lock, 0, 1)) tl_yield();
}
static void cg_unlock(void) { tl_atomic_store(&g_lock, 0); }

void cloth_gpu_release(ClothSim* s) {
    ClothGpu* g = s ? s->gpu : NULL;
    if (!g) return;
    cg_lock();
    vkQueueWaitIdle(g_dev.queue);
    for (int i = 0; i < CG_BINDINGS; i++) buf_destroy(&g->b[i]);
    if (g->map) vkUnmapMemory(g_dev.device, g->staging.mem);
    buf_destroy(&g->staging);
    if (g->rmap) vkUnmapMemory(g_dev.device, g->readback.mem);
    buf_destroy(&g->readback);
    if (g->pool) vkDestroyDescriptorPool(g_dev.device, g->pool, NULL);
    if (g->cmd) vkFreeCommandBuffers(g_dev.device, g_dev.pool, 1, &g->cmd);
    if (g->fence) vkDestroyFence(g_dev.device, g->fence, NULL);
    cg_unlock();
    free(g);
    s->gpu = NULL;
}

// The device buffer of binding k at least `bytes` long (made again larger: the descriptor set and the static part follow)
static bool ensure(ClothGpu* g, int k, VkDeviceSize bytes) {
    if (g->b[k].buf && g->b[k].size >= bytes) return true;
    buf_destroy(&g->b[k]);
    VkDeviceSize sz = bytes + bytes / 4 + 256;
    if (!buf_create(&g->b[k], sz,
                    VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                        (k == B_SARGS ? VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT : 0),
                    VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
        return false;
    g->desc_dirty = true;
    if (k == B_FD || k == B_IX || k == B_VINFO || k == B_COLORS || k == B_CL || k == B_CLM || k == B_VCL) g->static_ok = false;
    if (k == B_X || k == B_VEL || k == B_APREV || k == B_CLF) g->static_ok = false; // the state too (see the caller)
    return true;
}

static ClothGpu* gpu_get(ClothSim* s) {
    if (s->gpu) return s->gpu;
    ClothGpu* g = calloc(1, sizeof *g);
    if (!g) return NULL;
    VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, CG_BINDINGS };
    VkDescriptorPoolCreateInfo dpi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    dpi.maxSets = 1;
    dpi.poolSizeCount = 1;
    dpi.pPoolSizes = &ps;
    VkCommandBufferAllocateInfo ai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
    ai.commandPool = g_dev.pool;
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount = 1;
    VkFenceCreateInfo fi = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    if (vkCreateDescriptorPool(g_dev.device, &dpi, NULL, &g->pool) != VK_SUCCESS ||
        vkAllocateCommandBuffers(g_dev.device, &ai, &g->cmd) != VK_SUCCESS || vkCreateFence(g_dev.device, &fi, NULL, &g->fence) != VK_SUCCESS) {
        s->gpu = g;
        cloth_gpu_release(s);
        return NULL;
    }
    VkDescriptorSetAllocateInfo dai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
    dai.descriptorPool = g->pool;
    dai.descriptorSetCount = 1;
    dai.pSetLayouts = &g_dsl;
    if (vkAllocateDescriptorSets(g_dev.device, &dai, &g->set) != VK_SUCCESS) {
        s->gpu = g;
        cloth_gpu_release(s);
        return NULL;
    }
    s->gpu = g;
    return g;
}

static void write_descriptors(ClothGpu* g) {
    VkDescriptorBufferInfo bi[CG_BINDINGS];
    VkWriteDescriptorSet w[CG_BINDINGS];
    for (int k = 0; k < CG_BINDINGS; k++) {
        bi[k] = (VkDescriptorBufferInfo){ g->b[k == B_FD4 ? B_FD : k].buf, 0, VK_WHOLE_SIZE }; // FD4: the float data as vec4
        w[k] = (VkWriteDescriptorSet){ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
        w[k].dstSet = g->set;
        w[k].dstBinding = (uint32_t)k;
        w[k].descriptorCount = 1;
        w[k].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w[k].pBufferInfo = &bi[k];
    }
    vkUpdateDescriptorSets(g_dev.device, CG_BINDINGS, w, 0, NULL);
    g->desc_dirty = false;
}

// --- Staging: the uploads of the frame, then the read back ---
typedef struct Upload {
    int binding;
    VkDeviceSize dst, size;
    const void* src;
} Upload;

static void barrier(VkCommandBuffer cmd, VkPipelineStageFlags src, VkAccessFlags sa, VkPipelineStageFlags dst, VkAccessFlags da) {
    VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
    mb.srcAccessMask = sa;
    mb.dstAccessMask = da;
    vkCmdPipelineBarrier(cmd, src, dst, 0, 1, &mb, 0, NULL, 0, NULL);
}

static void dispatch(VkCommandBuffer cmd, int mode, CgPush* pc) {
    if (pc->count <= 0) return;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_pipe[mode]);
    vkCmdPushConstants(cmd, g_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof *pc, pc);
    vkCmdDispatch(cmd, (uint32_t)((pc->count + 63) / 64), 1, 1);
    barrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
}

// The same through the indirect arguments at `offset` of the strain limit's buffer (zero groups: the pass is skipped)
static void dispatch_indirect(VkCommandBuffer cmd, int mode, CgPush* pc, VkBuffer args, VkDeviceSize offset) {
    if (pc->count <= 0) return;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_pipe[mode]);
    vkCmdPushConstants(cmd, g_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof *pc, pc);
    vkCmdDispatchIndirect(cmd, args, offset);
    barrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
}

float cloth_cheb_rho(void); // cloth_solver.c

bool cloth_gpu_frame(ClothSim* s, const ClothStepInput* in, int substeps, int iterations) {
    if (!cloth_gpu_available()) return false;
    cg_lock();
    ClothGpu* g = gpu_get(s);
    if (!g) {
        cg_unlock();
        s->gpu_failed = true;
        return false;
    }
    int n = s->n;
    size_t v4 = sizeof(vec4) * (size_t)n;
    size_t members = s->cl_count ? (size_t)(s->cl[s->cl_count - 1].start + s->cl[s->cl_count - 1].count) : 0;
    bool ok = true;
    const int vec_bindings[] = { B_X, B_XT, B_Y, B_TGT, B_SMG, B_XNEW, B_VEL, B_APREV, B_AEXT, B_TGT0, B_TGT1, B_VINFO, B_XK, B_XK1 };
    bool had_state = g->b[B_X].buf != NULL;
    for (size_t k = 0; k < sizeof vec_bindings / sizeof vec_bindings[0] && ok; k++) ok = ensure(g, vec_bindings[k], v4);
    ok = ok && ensure(g, B_FD, sizeof(float) * (size_t)s->fd_count) && ensure(g, B_IX, sizeof(uint32_t) * (size_t)s->ix_count) &&
         ensure(g, B_COLORS, sizeof(int) * (size_t)(n ? n : 1)) && ensure(g, B_CL, sizeof(vec4) * (size_t)(s->cl_count + 1)) &&
         ensure(g, B_CLF, sizeof(vec4) * 2 * (size_t)(s->cl_count + 1)) && ensure(g, B_CLM, sizeof(vec4) * 2 * (members + 1)) &&
         ensure(g, B_VCL, sizeof(uint32_t) * ((size_t)n + 1 + members + 1));
    uint32_t sg_blocks = (s->sg_buckets + 1 + 1023) / 1024; // the self collision grid (allocated even when off: every binding is bound)
    ok = ok && ensure(g, B_SG, sizeof(uint32_t) * (size_t)sg_blocks * 1024) && ensure(g, B_SV, sizeof(uint32_t) * (size_t)(n ? n : 1)) &&
         ensure(g, B_SFILL, sizeof(uint32_t) * (size_t)s->sg_buckets) && ensure(g, B_SSUM, sizeof(uint32_t) * ((size_t)sg_blocks + 1));
    int vol_blocks = (s->tri_count + 1023) / 1024;
    ok = ok && ensure(g, B_VSUM, sizeof(float) * (size_t)(vol_blocks + 1));
    ok = ok && ensure(g, B_SARGS, sizeof(uint32_t) * (4 + 4 * (size_t)s->color_count)); // the strain limit's indirect passes
    if (!ok) {
        cg_unlock();
        s->gpu_failed = true;
        return false;
    }
    if (!had_state || !g->static_ok) s->gpu_state_valid = false;
    if (g->desc_dirty) write_descriptors(g);
    bool upload_static = !g->static_ok || g->static_h != s->hinge_h || g->static_fd != s->fd_static || g->static_ix != s->ix_static ||
                         s->static_dirty; // (a weld turned on or off: S20)
    s->static_dirty = false;
    double tp0 = tl_time_seconds();
    // The uploads: tables built on the CPU into one staging buffer
    vec4* aext = malloc(v4);
    vec4* tgt0 = malloc(v4);
    vec4* tgt1 = malloc(v4);
    vec4* vinfo = upload_static ? malloc(v4) : NULL;
    vec4* vel = !s->gpu_state_valid ? malloc(v4) : NULL;
    vec4* aprev = !s->gpu_state_valid ? malloc(v4) : NULL;
    vec4* cl = NULL;
    vec4* clf = NULL;
    vec4* clm = NULL;
    uint32_t* vcl = NULL;
    if (!aext || !tgt0 || !tgt1 || (upload_static && !vinfo) || (!s->gpu_state_valid && (!vel || !aprev))) ok = false;
    for (int i = 0; ok && i < n; i++) {
        aext[i] = (vec4){ s->a_ext[i].x, s->a_ext[i].y, s->a_ext[i].z, 0.0f };
        vec3 a = in->target0 ? in->target0[i] : s->rest[i], b = in->target1 ? in->target1[i] : s->rest[i];
        tgt0[i] = (vec4){ a.x, a.y, a.z, 0.0f };
        tgt1[i] = (vec4){ b.x, b.y, b.z, 0.0f };
        if (vinfo) {
            int fl = s->vflag[i];
            float flf;
            memcpy(&flf, &fl, sizeof flf);
            vinfo[i] = (vec4){ s->mass[i], s->pin_k[i], flf, s->mat.air };
        }
        if (vel) {
            vel[i] = (vec4){ s->vel[i].x, s->vel[i].y, s->vel[i].z, 0.0f };
            aprev[i] = (vec4){ s->a_prev[i].x, s->a_prev[i].y, s->a_prev[i].z, 0.0f };
        }
    }
    if (ok && upload_static && s->cl_count) {
        cl = malloc(sizeof *cl * (size_t)s->cl_count);
        clm = malloc(sizeof *clm * 2 * members);
        vcl = malloc(sizeof *vcl * ((size_t)n + 1 + members));
        ok = cl && clm && vcl;
        for (int c = 0; ok && c < s->cl_count; c++) {
            float a, b;
            memcpy(&a, &s->cl[c].start, sizeof a);
            memcpy(&b, &s->cl[c].count, sizeof b);
            cl[c] = (vec4){ a, b, s->cl[c].mass, 0.0f };
            for (int q = s->cl[c].start; q < s->cl[c].start + s->cl[c].count; q++) {
                float vb, cb;
                memcpy(&vb, &s->cl_members[q], sizeof vb);
                memcpy(&cb, &c, sizeof cb);
                clm[q * 2] = (vec4){ s->cl_rest[q].x, s->cl_rest[q].y, s->cl_rest[q].z, vb };
                clm[q * 2 + 1] = (vec4){ cb, 0.0f, 0.0f, 0.0f };
            }
        }
        if (ok) {
            memcpy(vcl, s->vcl_start, sizeof *vcl * ((size_t)n + 1));
            memcpy(vcl + n + 1, s->vcl, sizeof *vcl * members);
        }
    }
    if (ok && !s->gpu_state_valid && s->cl_count) {
        clf = malloc(sizeof *clf * 2 * (size_t)s->cl_count);
        ok = clf != NULL;
        for (int c = 0; ok && c < s->cl_count; c++) { // the shader's quaternions are (x, y, z, w)
            clf[c * 2] = (vec4){ s->cl_q[c][1], s->cl_q[c][2], s->cl_q[c][3], s->cl_q[c][0] };
            clf[c * 2 + 1] = (vec4){ 0, 0, 0, 0 };
        }
    }
    Upload up[24];
    int nu = 0;
    if (ok) {
        if (upload_static) {
            up[nu++] = (Upload){ B_FD, 0, sizeof(float) * (size_t)s->fd_count, s->fd };
            up[nu++] = (Upload){ B_IX, 0, sizeof(uint32_t) * (size_t)s->ix_count, s->ix };
            up[nu++] = (Upload){ B_VINFO, 0, v4, vinfo };
            up[nu++] = (Upload){ B_COLORS, 0, sizeof(int) * (size_t)s->color_start[s->color_count], s->color_vert };
            if (s->cl_count) {
                up[nu++] = (Upload){ B_CL, 0, sizeof(vec4) * (size_t)s->cl_count, cl };
                up[nu++] = (Upload){ B_CLM, 0, sizeof(vec4) * 2 * members, clm };
                up[nu++] = (Upload){ B_VCL, 0, sizeof(uint32_t) * ((size_t)n + 1 + members), vcl };
            }
        } else { // the parameters and the frame's tail (collider triangles and contact records)
            up[nu++] = (Upload){ B_FD, 0, sizeof(float) * CKP_COUNT, s->fd };
            if (s->fd_count > s->fd_static)
                up[nu++] = (Upload){ B_FD, sizeof(float) * (size_t)s->fd_static, sizeof(float) * (size_t)(s->fd_count - s->fd_static),
                                     s->fd + s->fd_static };
            if (s->ix_count > s->ix_static)
                up[nu++] = (Upload){ B_IX, sizeof(uint32_t) * (size_t)s->ix_static, sizeof(uint32_t) * (size_t)(s->ix_count - s->ix_static),
                                     s->ix + s->ix_static };
        }
        up[nu++] = (Upload){ B_AEXT, 0, v4, aext };
        up[nu++] = (Upload){ B_TGT0, 0, v4, tgt0 };
        up[nu++] = (Upload){ B_TGT1, 0, v4, tgt1 };
        if (!s->gpu_state_valid) {
            up[nu++] = (Upload){ B_X, 0, v4, s->x };
            up[nu++] = (Upload){ B_VEL, 0, v4, vel };
            up[nu++] = (Upload){ B_APREV, 0, v4, aprev };
            if (s->cl_count) up[nu++] = (Upload){ B_CLF, 0, sizeof(vec4) * 2 * (size_t)s->cl_count, clf };
        }
    }
    VkDeviceSize total = 0;
    for (int k = 0; k < nu; k++) total += (up[k].size + 15) & ~(VkDeviceSize)15;
    VkDeviceSize down = 3 * v4;
    if (ok && (!g->readback.buf || g->readback.size < down)) {
        if (g->rmap) vkUnmapMemory(g_dev.device, g->readback.mem);
        g->rmap = NULL;
        buf_destroy(&g->readback);
        g->rcoherent = true;
        ok = buf_create(&g->readback, down, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        if (!ok) {
            g->rcoherent = false;
            ok = buf_create(&g->readback, down, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT) ||
                 buf_create(&g->readback, down, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        }
        ok = ok && vkMapMemory(g_dev.device, g->readback.mem, 0, VK_WHOLE_SIZE, 0, &g->rmap) == VK_SUCCESS;
    }
    if (ok && (!g->staging.buf || g->staging.size < total)) {
        if (g->map) vkUnmapMemory(g_dev.device, g->staging.mem);
        g->map = NULL;
        buf_destroy(&g->staging);
        ok = buf_create(&g->staging, total + total / 4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) &&
             vkMapMemory(g_dev.device, g->staging.mem, 0, VK_WHOLE_SIZE, 0, &g->map) == VK_SUCCESS;
    }
    if (!ok) {
        free(aext);
        free(tgt0);
        free(tgt1);
        free(vinfo);
        free(vel);
        free(aprev);
        free(cl);
        free(clf);
        free(clm);
        free(vcl);
        cg_unlock();
        s->gpu_failed = true;
        return false;
    }
    VkCommandBuffer cmd = g->cmd;
    vkResetCommandBuffer(cmd, 0);
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &bi);
    VkDeviceSize off = 0;
    for (int k = 0; k < nu; k++) {
        memcpy((char*)g->map + off, up[k].src, (size_t)up[k].size);
        VkBufferCopy c = { off, up[k].dst, up[k].size };
        vkCmdCopyBuffer(cmd, g->staging.buf, g->b[up[k].binding].buf, 1, &c);
        off += (up[k].size + 15) & ~(VkDeviceSize)15;
    }
    free(aext);
    free(tgt0);
    free(tgt1);
    free(vinfo);
    free(vel);
    free(aprev);
    free(cl);
    free(clf);
    free(clm);
    free(vcl);
    barrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_layout, 0, 1, &g->set, 0, NULL);
    float h = in->dt / (float)substeps;
    int np = cloth_strain_passes(s), nc = s->color_count;
    if (np > 0) { // the strain limit's arguments: [0] a flag, [1 .. colors] each color's groups, then x y z per color (M_SARGS)
        uint32_t* init = malloc(sizeof *init * (size_t)(1 + nc));
        if (init) {
            init[0] = 0;
            for (int c = 0; c < nc; c++) init[1 + c] = (uint32_t)((s->color_start[c + 1] - s->color_start[c] + 63) / 64);
            vkCmdUpdateBuffer(cmd, g->b[B_SARGS].buf, 0, sizeof *init * (size_t)(1 + nc), init);
            free(init);
        } else np = 0;
        barrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    }
    float rho = cloth_cheb_rho(), rho2 = rho * rho;
    CgPush pc = { 0, 0, n, h, 0, 0, s->mat.shape_stiffness / (h * h), s->cl_count, 1.0f, !s->self_active };
    for (int k = 0; k < substeps; k++) {
        pc.t0 = (float)k / (float)substeps;
        pc.t1 = (float)(k + 1) / (float)substeps;
        pc.count = 1;
        dispatch(cmd, M_PARAMS, &pc);
        pc.count = n;
        dispatch(cmd, M_BEGIN, &pc);
        if (s->fd[CKP_PON] > 0.5f) { // the substep's pressure from its starting volume
            pc.first = s->tri_count;
            pc.count = vol_blocks * 64;
            dispatch(cmd, M_VOL1, &pc);
            pc.first = vol_blocks;
            pc.count = 1;
            dispatch(cmd, M_VOL2, &pc);
            pc.first = 0;
            pc.count = n;
        }
        if (s->fd[CKP_CGRID] > 0.0f) dispatch(cmd, M_DETECT, &pc);
        if (s->self_active && k == 0) { // the frame start: the vertices' grid, then each vertex's nearest triangles
            int buckets = (int)s->sg_buckets;
            pc.count = buckets + 1;
            dispatch(cmd, M_SG_CLEAR, &pc);
            pc.count = n;
            dispatch(cmd, M_SG_COUNT, &pc);
            pc.count = (int)sg_blocks * 64;
            dispatch(cmd, M_SG_SCAN1, &pc);
            pc.count = 1;
            pc.first = (int)sg_blocks;
            dispatch(cmd, M_SG_SCAN2, &pc);
            pc.first = 0;
            pc.count = buckets + 1;
            dispatch(cmd, M_SG_SCAN3, &pc);
            pc.count = n;
            dispatch(cmd, M_SG_SCATTER, &pc);
            dispatch(cmd, M_SDETECT, &pc);
        }
        pc.count = n;
        if (s->self_active) dispatch(cmd, M_BOUND, &pc);
        float w = 1.0f;
        for (int it = 0; it < iterations; it++) {
            if (s->cl_count) {
                pc.count = s->cl_count;
                dispatch(cmd, M_CLUSTER, &pc);
                pc.count = n;
                dispatch(cmd, M_GOAL, &pc);
            }
            for (int c = 0; c < s->color_count; c++) {
                pc.first = s->color_start[c];
                pc.count = s->color_start[c + 1] - pc.first;
                dispatch(cmd, M_SOLVE, &pc);
                if (!pc.inplace) dispatch(cmd, M_COMMIT, &pc);
            }
            if (rho > 0.0f) { // (off by default: the step would only shift the iterates)
                w = it == 0 ? 1.0f : (it == 1 ? 2.0f / (2.0f - rho2) : 4.0f / (4.0f - rho2 * w));
                pc.first = 0;
                pc.count = n;
                pc.w = w;
                dispatch(cmd, M_CHEB, &pc);
            }
        }
        pc.count = n;
        if (np > 0) { // the strain limit (cloth_solver.c strain_limit_cpu): its passes only when an edge is over the limit
            pc.first = 0;
            pc.count = n;
            dispatch(cmd, M_SCHECK, &pc);
            pc.first = nc;
            pc.count = 1;
            dispatch(cmd, M_SARGS, &pc);
            barrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
                    VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                    VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_SHADER_READ_BIT);
            for (int p = 0; p < np; p++)
                for (int c = 0; c < nc; c++) {
                    pc.first = s->color_start[c];
                    pc.count = s->color_start[c + 1] - pc.first;
                    dispatch_indirect(cmd, M_STRAIN, &pc, g->b[B_SARGS].buf, sizeof(uint32_t) * (VkDeviceSize)(1 + nc + 3 * c));
                }
        }
        pc.first = 0;
        pc.count = n;
        dispatch(cmd, M_END, &pc);
    }
    barrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_TRANSFER_READ_BIT);
    VkBufferCopy back[3] = { { 0, 0, v4 }, { 0, v4, v4 }, { 0, 2 * v4, v4 } };
    vkCmdCopyBuffer(cmd, g->b[B_X].buf, g->readback.buf, 1, &back[0]);
    vkCmdCopyBuffer(cmd, g->b[B_VEL].buf, g->readback.buf, 1, &back[1]);
    vkCmdCopyBuffer(cmd, g->b[B_APREV].buf, g->readback.buf, 1, &back[2]);
    barrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
    vkEndCommandBuffer(cmd);
    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    vkResetFences(g_dev.device, 1, &g->fence);
    double t0 = tl_time_seconds();
    ok = vkQueueSubmit(g_dev.queue, 1, &si, g->fence) == VK_SUCCESS &&
         vkWaitForFences(g_dev.device, 1, &g->fence, VK_TRUE, UINT64_MAX) == VK_SUCCESS;
    s->last_gpu_ms = (tl_time_seconds() - t0) * 1000.0;
    if (getenv("TLENDER_CLOTH_PROF"))
        fprintf(stderr, "cloth gpu: estatico %d, tabelas+gravacao %.2f ms, GPU %.2f ms, %.1f MB enviados\n", (int)upload_static,
                (t0 - tp0) * 1000.0, s->last_gpu_ms, (double)total / 1048576.0);
    if (ok) {
        if (!g->rcoherent) {
            VkMappedMemoryRange mr = { VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE };
            mr.memory = g->readback.mem;
            mr.size = VK_WHOLE_SIZE;
            vkInvalidateMappedMemoryRanges(g_dev.device, 1, &mr);
        }
        const vec4* px = (const vec4*)g->rmap;
        const vec4* pv = px + n;
        const vec4* pa = pv + n;
        memcpy(s->x, px, v4);
        for (int i = 0; i < n; i++) {
            s->vel[i] = v3(pv[i].x, pv[i].y, pv[i].z);
            s->a_prev[i] = v3(pa[i].x, pa[i].y, pa[i].z);
        }
        g->static_ok = true;
        g->static_h = s->hinge_h;
        g->static_fd = s->fd_static;
        g->static_ix = s->ix_static;
        s->gpu_state_valid = true;
    } else {
        s->gpu_failed = true;
    }
    cg_unlock();
    return ok;
}

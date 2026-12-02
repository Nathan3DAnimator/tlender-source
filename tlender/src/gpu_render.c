#include "gpu_render.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kernel/kernel_types.h"
#include "kernel/kernel_svm_types.h"
#include "dlss.h"
#include "i18n.h"
#include "platform.h"
#include "pipeline_store.h"
#include "spirv_spec.h"
#include "svm_compile.h"
#include "tasks.h"

// Path tracer variants: [node programs][volumes] (see CMakeLists.txt).
static const uint32_t pt_00_spv[] =
#include "pt_00.comp.inc"
    ;
static const uint32_t pt_01_spv[] =
#include "pt_01.comp.inc"
    ;
static const uint32_t pt_10_spv[] =
#include "pt_10.comp.inc"
    ;
static const uint32_t pt_11_spv[] =
#include "pt_11.comp.inc"
    ;
// The same with the hair closures and the primitives' info records (KD_FLAG_HAIR).
static const uint32_t pt_h00_spv[] =
#include "pt_h00.comp.inc"
    ;
static const uint32_t pt_h01_spv[] =
#include "pt_h01.comp.inc"
    ;
static const uint32_t pt_h10_spv[] =
#include "pt_h10.comp.inc"
    ;
static const uint32_t pt_h11_spv[] =
#include "pt_h11.comp.inc"
    ;
// Render X irradiance cache prepass: [node programs].
static const uint32_t pt_cache_0_spv[] =
#include "pt_cache_0.comp.inc"
    ;
static const uint32_t pt_cache_1_spv[] =
#include "pt_cache_1.comp.inc"
    ;
static const uint32_t pt_cache_h0_spv[] =
#include "pt_cache_h0.comp.inc"
    ;
static const uint32_t pt_cache_h1_spv[] =
#include "pt_cache_h1.comp.inc"
    ;

const char* const GPU_RT_EXTENSIONS[GPU_RT_EXTENSION_COUNT] = {
    VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME,
    VK_KHR_RAY_QUERY_EXTENSION_NAME,
    VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME, // required by acceleration structures
};

#define TARGET_BATCH_SECONDS 0.03 // GPU time per submission: keeps the UI smooth and far from Windows' 2 s TDR

// ---------------------------------------------------------------------------
// Device support
// ---------------------------------------------------------------------------

static bool has_extension(VkPhysicalDevice gpu, const char* name) {
    uint32_t n = 0;
    vkEnumerateDeviceExtensionProperties(gpu, NULL, &n, NULL);
    VkExtensionProperties* props = calloc(n ? n : 1, sizeof *props);
    vkEnumerateDeviceExtensionProperties(gpu, NULL, &n, props);
    bool found = false;
    for (uint32_t i = 0; i < n && !found; i++) found = strcmp(props[i].extensionName, name) == 0;
    free(props);
    return found;
}

static void chain_link(RtFeatureChain* c) {
    c->rq.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR;
    c->as.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR;
    c->as.pNext = &c->rq;
    c->v12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
    c->v12.pNext = &c->as;
    c->f2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    c->f2.pNext = &c->v12;
}

bool gpu_rt_supported(VkPhysicalDevice gpu) {
    VkPhysicalDeviceProperties p;
    vkGetPhysicalDeviceProperties(gpu, &p);
    if (p.apiVersion < VK_API_VERSION_1_2) return false;
    for (int i = 0; i < GPU_RT_EXTENSION_COUNT; i++)
        if (!has_extension(gpu, GPU_RT_EXTENSIONS[i])) return false;
    RtFeatureChain c;
    memset(&c, 0, sizeof c);
    chain_link(&c);
    vkGetPhysicalDeviceFeatures2(gpu, &c.f2);
    return c.v12.bufferDeviceAddress && c.as.accelerationStructure && c.rq.rayQuery;
}

void gpu_rt_chain_init(RtFeatureChain* c, const VkPhysicalDeviceFeatures* base) {
    memset(c, 0, sizeof *c);
    chain_link(c);
    if (base) c->f2.features = *base;
    c->v12.bufferDeviceAddress = VK_TRUE;
    c->as.accelerationStructure = VK_TRUE;
    c->rq.rayQuery = VK_TRUE;
}

bool gpu_device_init(GpuDevice* d, VkInstance instance, VkPhysicalDevice gpu, VkDevice device, VkQueue queue,
                     uint32_t family) {
    memset(d, 0, sizeof *d);
    d->instance = instance;
    d->gpu = gpu;
    d->device = device;
    d->queue = queue;
    d->family = family;
    VkCommandPoolCreateInfo pi = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
    pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pi.queueFamilyIndex = family;
    if (vkCreateCommandPool(device, &pi, NULL, &d->pool) != VK_SUCCESS) return false;
    d->create_as = (PFN_vkCreateAccelerationStructureKHR)vkGetDeviceProcAddr(device, "vkCreateAccelerationStructureKHR");
    d->destroy_as = (PFN_vkDestroyAccelerationStructureKHR)vkGetDeviceProcAddr(device, "vkDestroyAccelerationStructureKHR");
    d->as_sizes =
        (PFN_vkGetAccelerationStructureBuildSizesKHR)vkGetDeviceProcAddr(device, "vkGetAccelerationStructureBuildSizesKHR");
    d->cmd_build_as =
        (PFN_vkCmdBuildAccelerationStructuresKHR)vkGetDeviceProcAddr(device, "vkCmdBuildAccelerationStructuresKHR");
    d->as_address = (PFN_vkGetAccelerationStructureDeviceAddressKHR)vkGetDeviceProcAddr(
        device, "vkGetAccelerationStructureDeviceAddressKHR");
    if (!d->create_as || !d->destroy_as || !d->as_sizes || !d->cmd_build_as || !d->as_address) return false;

    d->as_props.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR;
    VkPhysicalDeviceProperties2 p2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2 };
    p2.pNext = &d->as_props;
    vkGetPhysicalDeviceProperties2(gpu, &p2);
    snprintf(d->name, sizeof d->name, "%s", p2.properties.deviceName);
    VkQueueFamilyProperties qf[16];
    uint32_t nqf = 16;
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &nqf, qf);
    if (family < nqf && qf[family].timestampValidBits > 0) d->timestamp_ns = p2.properties.limits.timestampPeriod;
    return true;
}

bool gpu_device_create_headless(GpuDevice* d, char* err, size_t err_cap) {
    memset(d, 0, sizeof *d);
    VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO };
    app.pApplicationName = "Tlender";
    app.apiVersion = VK_API_VERSION_1_2;
    VkInstanceCreateInfo ici = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
    ici.pApplicationInfo = &app;
    const char* iexts[16]; // what DLSS asks of the instance (dlss.h; none without the SDK)
    ici.enabledExtensionCount = (uint32_t)dlss_instance_extensions(iexts, 16);
    ici.ppEnabledExtensionNames = iexts;
    VkInstance instance;
    if (vkCreateInstance(&ici, NULL, &instance) != VK_SUCCESS) {
        snprintf(err, err_cap, "%s", N_("vkCreateInstance falhou"));
        return false;
    }
    uint32_t n = 0;
    vkEnumeratePhysicalDevices(instance, &n, NULL);
    VkPhysicalDevice* gpus = calloc(n ? n : 1, sizeof *gpus);
    vkEnumeratePhysicalDevices(instance, &n, gpus);
    VkPhysicalDevice gpu = VK_NULL_HANDLE;
    uint32_t family = 0;
    for (uint32_t i = 0; i < n && !gpu; i++) {
        if (!gpu_rt_supported(gpus[i])) continue;
        uint32_t qn = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(gpus[i], &qn, NULL);
        VkQueueFamilyProperties* q = calloc(qn ? qn : 1, sizeof *q);
        vkGetPhysicalDeviceQueueFamilyProperties(gpus[i], &qn, q);
        for (uint32_t f = 0; f < qn; f++)
            if (q[f].queueFlags & VK_QUEUE_COMPUTE_BIT) { gpu = gpus[i]; family = f; break; }
        free(q);
    }
    free(gpus);
    if (!gpu) {
        vkDestroyInstance(instance, NULL);
        snprintf(err, err_cap, "%s", N_("Nenhuma GPU com ray tracing (VK_KHR_ray_query)"));
        return false;
    }
    float prio = 1.0f;
    VkDeviceQueueCreateInfo qi = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO };
    qi.queueFamilyIndex = family;
    qi.queueCount = 1;
    qi.pQueuePriorities = &prio;
    // DLSS: NGX's shaders write and read storage images without a format qualifier
    VkPhysicalDeviceFeatures have, want;
    vkGetPhysicalDeviceFeatures(gpu, &have);
    memset(&want, 0, sizeof want);
    want.shaderStorageImageWriteWithoutFormat = have.shaderStorageImageWriteWithoutFormat;
    want.shaderStorageImageReadWithoutFormat = have.shaderStorageImageReadWithoutFormat;
    want.fragmentStoresAndAtomics = have.fragmentStoresAndAtomics; // the Real-Time engine's overdraw view
    RtFeatureChain chain;
    gpu_rt_chain_init(&chain, &want);
    VkDeviceCreateInfo dci = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO };
    dci.pNext = &chain.f2;
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qi;
    const char* dexts[GPU_RT_EXTENSION_COUNT + 16];
    uint32_t dn = 0;
    for (int i = 0; i < GPU_RT_EXTENSION_COUNT; i++) dexts[dn++] = GPU_RT_EXTENSIONS[i];
    const char* dl[16];
    int ndl = dlss_device_extensions(instance, gpu, dl, 16); // what DLSS asks of the device (dlss.h)
    for (int i = 0; i < ndl; i++) {
        bool dup = false;
        for (uint32_t k = 0; k < dn; k++) dup = dup || strcmp(dexts[k], dl[i]) == 0;
        if (!dup) dexts[dn++] = dl[i];
    }
    dci.enabledExtensionCount = dn;
    dci.ppEnabledExtensionNames = dexts;
    VkDevice device;
    if (vkCreateDevice(gpu, &dci, NULL, &device) != VK_SUCCESS) {
        vkDestroyInstance(instance, NULL);
        snprintf(err, err_cap, "%s", N_("vkCreateDevice (ray tracing) falhou"));
        return false;
    }
    VkQueue queue;
    vkGetDeviceQueue(device, family, 0, &queue);
    if (!gpu_device_init(d, instance, gpu, device, queue, family)) {
        vkDestroyDevice(device, NULL);
        vkDestroyInstance(instance, NULL);
        snprintf(err, err_cap, "%s", N_("Funções de ray tracing indisponíveis"));
        return false;
    }
    d->owns_device = true;
    return true;
}

void gpu_device_destroy(GpuDevice* d) {
    if (!d->device) return;
    // A compile in progress finishes first (the driver call cannot be interrupted).
    tl_atomic_store(&d->pipe_quit, 1);
    for (int i = 0; i < (int)(sizeof d->pipe_thread / sizeof d->pipe_thread[0]); i++) tl_thread_join(d->pipe_thread[i]);
    vkDeviceWaitIdle(d->device);
    if (d->pcache) vkDestroyPipelineCache(d->device, d->pcache, NULL);
    for (int i = 0; i < (int)(sizeof d->pt_pipeline / sizeof d->pt_pipeline[0]); i++)
        if (d->pt_pipeline[i]) vkDestroyPipeline(d->device, d->pt_pipeline[i], NULL);
    for (int i = 0; i < (int)(sizeof d->pt_cache_pipeline / sizeof d->pt_cache_pipeline[0]); i++)
        if (d->pt_cache_pipeline[i]) vkDestroyPipeline(d->device, d->pt_cache_pipeline[i], NULL);
    for (int i = 0; i < d->masked_count; i++)
        if (d->pt_masked[i]) vkDestroyPipeline(d->device, d->pt_masked[i], NULL);
    if (d->pt_layout) vkDestroyPipelineLayout(d->device, d->pt_layout, NULL);
    if (d->pt_dsl) vkDestroyDescriptorSetLayout(d->device, d->pt_dsl, NULL);
    if (d->pool) vkDestroyCommandPool(d->device, d->pool, NULL);
    if (d->owns_device) {
        vkDestroyDevice(d->device, NULL);
        vkDestroyInstance(d->instance, NULL);
    }
    memset(d, 0, sizeof *d);
}

// ---------------------------------------------------------------------------
// Buffers and one-shot commands
// ---------------------------------------------------------------------------

typedef struct GBuf {
    VkBuffer buf;
    VkDeviceMemory mem;
    VkDeviceSize size;
    VkDeviceAddress addr;
} GBuf;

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

static uint64_t g_fail_above;  // simulated GPU memory shortage: allocations above this many bytes fail (0: none)
static uint32_t g_fail_one_in, g_fail_count;
static bool g_fail_env;

void vk_debug_alloc_fail_set(uint64_t above_bytes, uint32_t one_in) {
    g_fail_env = true;
    g_fail_above = above_bytes;
    g_fail_one_in = one_in;
}

bool vk_debug_alloc_fails(uint64_t size) {
    if (!g_fail_env) {
        g_fail_env = true;
        const char* e = getenv("TLENDER_GPU_FAIL_ABOVE_MB");
        if (e) g_fail_above = (uint64_t)(atof(e) * 1048576.0);
        e = getenv("TLENDER_GPU_FAIL_ONE_IN");
        if (e) g_fail_one_in = (uint32_t)atoi(e);
    }
    if (g_fail_above && size > g_fail_above) return true;
    return g_fail_one_in > 1 && ++g_fail_count % g_fail_one_in == 0;
}

static bool gbuf_create(GpuDevice* d, GBuf* b, VkDeviceSize size, VkBufferUsageFlags usage, VkMemoryPropertyFlags want,
                        VkMemoryPropertyFlags fallback) {
    memset(b, 0, sizeof *b);
    if (size < 16) size = 16;
    if (vk_debug_alloc_fails(size)) return false;
    VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    bi.size = size;
    bi.usage = usage;
    bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(d->device, &bi, NULL, &b->buf) != VK_SUCCESS) return false;
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(d->device, b->buf, &req);
    int type = find_memory(d, req.memoryTypeBits, want, fallback);
    if (type < 0) {
        vkDestroyBuffer(d->device, b->buf, NULL);
        b->buf = VK_NULL_HANDLE;
        return false;
    }
    VkMemoryAllocateFlagsInfo flags = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO };
    flags.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = (uint32_t)type;
    if (usage & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT) ai.pNext = &flags;
    if (vkAllocateMemory(d->device, &ai, NULL, &b->mem) != VK_SUCCESS) {
        vkDestroyBuffer(d->device, b->buf, NULL); // out of GPU memory: nothing left behind
        b->buf = VK_NULL_HANDLE;
        b->mem = VK_NULL_HANDLE;
        return false;
    }
    vkBindBufferMemory(d->device, b->buf, b->mem, 0);
    b->size = size;
    if (usage & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT) {
        VkBufferDeviceAddressInfo info = { VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO };
        info.buffer = b->buf;
        b->addr = vkGetBufferDeviceAddress(d->device, &info);
    }
    return true;
}

static void gbuf_destroy(GpuDevice* d, GBuf* b) {
    if (b->buf) vkDestroyBuffer(d->device, b->buf, NULL);
    if (b->mem) vkFreeMemory(d->device, b->mem, NULL);
    memset(b, 0, sizeof *b);
}

static bool gbuf_write(GpuDevice* d, GBuf* b, const void* data, size_t size) {
    void* p = NULL;
    if (vkMapMemory(d->device, b->mem, 0, VK_WHOLE_SIZE, 0, &p) != VK_SUCCESS) return false;
    memcpy(p, data, size);
    vkUnmapMemory(d->device, b->mem);
    return true;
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

// Device-local buffer filled through a temporary staging buffer.
static bool upload_buffer(GpuDevice* d, GBuf* dst, const void* data, size_t size, VkBufferUsageFlags usage) {
    if (!gbuf_create(d, dst, size, usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                     VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
        return false;
    GBuf staging;
    VkMemoryPropertyFlags host = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    if (!gbuf_create(d, &staging, size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, host, host)) return false;
    gbuf_write(d, &staging, data, size);
    VkCommandBuffer cmd = begin_once(d);
    VkBufferCopy region = { 0, 0, size };
    vkCmdCopyBuffer(cmd, staging.buf, dst->buf, 1, &region);
    bool ok = end_once(d, cmd);
    gbuf_destroy(d, &staging);
    return ok;
}

// ---------------------------------------------------------------------------
// Render job
// ---------------------------------------------------------------------------

typedef struct PtPush {
    int32_t dims[4]; // width, height, first sample, samples in this dispatch
    int32_t mode[4]; // PT_MODE_*, cache prepass iteration, adaptive sampling on, DLSS guides on (as in pt.comp)
} PtPush;

#define PT_MODE_RENDER 0
#define PT_MODE_ADAPTIVE 2
#define PT_BINDINGS 12 // 0 the TLAS, 1-9 buffers, 10 the rigid motion objects' level (kernel_motion.h), 11 the DLSS guides

static int kd_get_int(const float* kd, int field) {
    int v;
    memcpy(&v, &kd[field], sizeof v);
    return v;
}

struct GpuRenderJob {
    GpuDevice* d;
    int w, h, samples;
    uint32_t ntris;
    PtPush push;

    // kf: kernel data (kfloats), verts: triangle positions (also the BLAS input), attr: triangle attributes;
    // Render X: even (even samples + converged flag), cache (irradiance cache), stats (host-visible active count)
    GBuf blas_buf, tlas_buf, kf, verts, attr, accum, aux, readback, tex, even, cache, stats;
    // DLSS Ray Reconstruction guides (pt.comp binding 11, 4 vec4 per pixel): bound at 16 bytes until a view asks for them
    GBuf guides;
    bool guides_on;
    uint32_t* stats_map;
    bool rx_cache, rx_adaptive;
    int rx_passes, rx_stride, rx_min_samples;
    // Prepass passes submitted and finished, and per submission: all in the first batch without async_pipelines (the
    // tests, a headless render); in the app a few at a time, so that the progress shows and a batch stays short.
    int rx_pass_next, rx_pass_done, rx_chunk, inflight_passes;
    bool check_inflight; // the batch in flight ends with an adaptive check
    bool converged;      // the last check found no pixel left to sample
    VkAccelerationStructureKHR blas, tlas;
    VkAccelerationStructureKHR sblas; // the spheres' boxes (particles), NULL without spheres
    GBuf sblas_buf;
    VkAccelerationStructureKHR mblas[MB_MAX_STEPS]; // motion blur: the deforming triangles' boxes of each time segment
    GBuf mblas_buf[MB_MAX_STEPS];
    int nmblas;
    VkAccelerationStructureKHR oblas[MB_MAX_STEPS]; // the rigid objects' boxes of each time segment
    GBuf oblas_buf[MB_MAX_STEPS];
    int noblas;
    VkAccelerationStructureKHR rblas, otlas; // their triangles in their space, and its top level (binding 10)
    GBuf rblas_buf, otlas_buf;
    float vector_frames; // RenderScene.mb_vector_frames (the Vector pass)
    VkDescriptorSetLayout dsl;
    VkDescriptorPool dpool;
    VkDescriptorSet ds;
    VkPipelineLayout layout;
    VkPipeline pipeline;
    VkPipeline cache_pipeline; // Render X prepass, NULL without the cache

    VkCommandBuffer cmd;
    VkFence fence;
    VkQueryPool timestamps; // start and end of each batch (NULL without timestamp support)
    bool inflight, cleared, cancelled, finished;
    bool discard;        // the batch in flight belongs to a camera replaced by gpu_render_restart
    int inflight_samples;
    int done, batch;
    double t_start, t_end, t_submit;
    double batch_target; // GPU seconds per submission
    double sample_gpu;   // GPU seconds per sample of the last batch (timestamps), 0 = unknown
    size_t max_px;       // pixels the image buffers hold
    float kd[KD_SIZE];   // KernelData; the camera part changes on restart
    bool kd_dirty;       // upload kd before the next batch
    int variant;         // kernel variant (device pipeline slot)
    // Light channels (KD_LG_COUNT): after the image in the accumulation buffer, max_px vec4 each (w x h used)
    int nlg;
    LightAovMap aov;
    uint32_t groups;     // the node groups of its programs (SVMG_*): with nodes, the pipeline of those groups
    int slot, cslot;     // its render and prepass (-1 without) compile slots
    bool pending;        // waiting for the pipeline (async_pipelines): no batch until it is compiled
    bool fallback;       // rendering with a ready variant with more features while its own compiles (job_pipeline_poll)
    bool simplified;     // ...with a variant without node programs (materials as their constant Principled): its samples
                         // are dropped when the job's own kernel is in (start_over)
    RenderPatch* patch;  // the incremental update's copy of kfloats (render_next_build_patchable), NULL without
    uint32_t kfu_lo, kfu_hi; // its parts the next batch uploads (record_patch_updates), and the IES tables
    bool kfu_tail, kfu_rain;
};
static void record_patch_updates(GpuRenderJob* j);

// A bottom level of one geometry (triangles, or the spheres' boxes): sizes, buffer and structure. The build is recorded
// later with the returned info.
static bool make_blas(GpuDevice* d, VkAccelerationStructureGeometryKHR* geo, uint32_t count, GBuf* buf,
                      VkAccelerationStructureKHR* as, VkAccelerationStructureBuildGeometryInfoKHR* bi,
                      VkAccelerationStructureBuildSizesInfoKHR* bsz) {
    memset(bi, 0, sizeof *bi);
    bi->sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
    bi->type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    bi->flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    bi->mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    bi->geometryCount = 1;
    bi->pGeometries = geo;
    memset(bsz, 0, sizeof *bsz);
    bsz->sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
    d->as_sizes(d->device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, bi, &count, bsz);
    VkBufferUsageFlags storage = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    VkMemoryPropertyFlags local = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    if (!gbuf_create(d, buf, bsz->accelerationStructureSize, storage, local, local)) return false;
    VkAccelerationStructureCreateInfoKHR ci = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR };
    ci.buffer = buf->buf;
    ci.size = bsz->accelerationStructureSize;
    ci.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    return d->create_as(d->device, &ci, NULL, as) == VK_SUCCESS;
}

// Boxes (6 floats each) from linear bounds (12 floats each): the box over the whole segment; NaN stays NaN (inactive).
static void boxes_from_bounds(const float* lb, uint32_t n, float* box) {
    for (uint32_t k = 0; k < n; k++)
        for (int a = 0; a < 3; a++) {
            const float* q = lb + (size_t)k * 12;
            box[k * 6 + a] = q[0] != q[0] ? q[0] : fminf(q[a], q[6 + a]);
            box[k * 6 + 3 + a] = q[0] != q[0] ? q[0] : fmaxf(q[3 + a], q[9 + a]);
        }
}

static uint32_t count_finite(const float* lb, uint32_t n) {
    uint32_t c = 0;
    for (uint32_t k = 0; k < n; k++) c += lb[(size_t)k * 12] == lb[(size_t)k * 12];
    return c;
}

// A top level over n instances (inst[k]: its bottom level, mask, custom index), its build recorded later.
static bool make_tlas(GpuDevice* d, const VkAccelerationStructureKHR* blas, const uint32_t* mask, const uint32_t* custom,
                      uint32_t n, GBuf* instances, GBuf* buf, VkAccelerationStructureKHR* as,
                      VkAccelerationStructureGeometryKHR* geo, VkAccelerationStructureBuildGeometryInfoKHR* bi,
                      VkAccelerationStructureBuildSizesInfoKHR* sz) {
    VkAccelerationStructureInstanceKHR* inst = calloc(n ? n : 1, sizeof *inst);
    if (!inst) return false;
    for (uint32_t k = 0; k < n; k++) {
        inst[k].transform.matrix[0][0] = inst[k].transform.matrix[1][1] = inst[k].transform.matrix[2][2] = 1.0f;
        inst[k].mask = mask[k];
        inst[k].instanceCustomIndex = custom[k];
        inst[k].flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
        VkAccelerationStructureDeviceAddressInfoKHR adr = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR };
        adr.accelerationStructure = blas[k];
        inst[k].accelerationStructureReference = d->as_address(d->device, &adr);
    }
    VkBufferUsageFlags input = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
                               VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    bool ok = upload_buffer(d, instances, inst, sizeof inst[0] * n, input);
    free(inst);
    if (!ok) return false;
    memset(geo, 0, sizeof *geo);
    geo->sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
    geo->geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    geo->flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
    geo->geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
    geo->geometry.instances.arrayOfPointers = VK_FALSE;
    geo->geometry.instances.data.deviceAddress = instances->addr;
    memset(bi, 0, sizeof *bi);
    bi->sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
    bi->type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    bi->flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    bi->mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    bi->geometryCount = 1;
    bi->pGeometries = geo;
    memset(sz, 0, sizeof *sz);
    sz->sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
    d->as_sizes(d->device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, bi, &n, sz);
    VkBufferUsageFlags storage = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    VkMemoryPropertyFlags local = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    if (!gbuf_create(d, buf, sz->accelerationStructureSize, storage, local, local)) return false;
    VkAccelerationStructureCreateInfoKHR ci = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR };
    ci.buffer = buf->buf;
    ci.size = sz->accelerationStructureSize;
    ci.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    return d->create_as(d->device, &ci, NULL, as) == VK_SUCCESS;
}

// The acceleration structures: the static triangles in world space, the spheres' boxes and, with motion blur, for each
// time segment the boxes of the triangles of deforming objects and of the rigid objects (intersected in the shader), all
// in one top level (binding 0); and the rigid objects' triangles in their own space, side by side (KMO_SHIFT), in a level
// of their own (binding 10) that the shader traces a ray taken into an object's space through (pt.comp: BOX_CANDIDATE).
static bool build_acceleration(GpuRenderJob* j, const RenderScene* rs) {
    GpuDevice* d = j->d;
    uint32_t ntris = rs->ntris ? rs->ntris : 1; // an empty scene gets one degenerate (inactive) triangle
    uint32_t nsph = rs->nspheres;
    // Motion blur: the moving triangles leave the triangle level
    uint32_t nstatic = rs->mb_blur ? rs->mb_first : ntris;
    int nseg = rs->mb_blur ? rs->mb_segments : 0;
    if (nseg > MB_MAX_STEPS - 1) nseg = MB_MAX_STEPS - 1;
    uint32_t nmov = nseg ? rs->mb_count : 0, nmo = nseg && rs->mb_obj_bounds ? (uint32_t)rs->mb_nobj : 0;
    bool tri_boxes = nmov && count_finite(rs->mb_bounds, nmov) > 0;
    bool obj_boxes = nmo && count_finite(rs->mb_obj_bounds, nmo) > 0;
    // Triangle positions, then the spheres' records (center, radius), which the shader reads as primitives after them
    size_t vbytes = sizeof(float) * 9 * ((size_t)ntris + nsph);
    float* v = calloc(1, vbytes);
    if (!v) return false;
    memcpy(v, rs->verts, sizeof(float) * 9 * rs->ntris);
    if (nsph) memcpy(v + (size_t)ntris * 9, rs->verts + (size_t)rs->ntris * 9, sizeof(float) * 9 * nsph);
    VkBufferUsageFlags input = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
                               VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    GBuf instances, oinstances, scratch, aabbs, maabbs, oaabbs, rverts;
    memset(&instances, 0, sizeof instances);
    memset(&oinstances, 0, sizeof oinstances);
    memset(&scratch, 0, sizeof scratch);
    memset(&aabbs, 0, sizeof aabbs);
    memset(&maabbs, 0, sizeof maabbs);
    memset(&oaabbs, 0, sizeof oaabbs);
    memset(&rverts, 0, sizeof rverts);
    // The vertex buffer stays alive: the shader reads positions from it too.
    bool ok = upload_buffer(d, &j->verts, v, vbytes, input | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    if (ok && nsph) { // the spheres' boxes
        float* box = malloc(sizeof(float) * 6 * nsph);
        ok = box != NULL;
        for (uint32_t k = 0; ok && k < nsph; k++) {
            const float* sp = v + ((size_t)ntris + k) * 9;
            float r = sp[3];
            for (int a = 0; a < 3; a++) { // S35: over the whole shutter when it moves (its velocity: floats 4..6)
                float c0 = sp[a] + sp[4 + a] * rs->mb_vel_base, c1 = c0 + sp[4 + a] * rs->mb_vel_span;
                box[k * 6 + a] = (c0 < c1 ? c0 : c1) - r;
                box[k * 6 + 3 + a] = (c0 > c1 ? c0 : c1) + r;
            }
        }
        ok = ok && upload_buffer(d, &aabbs, box, sizeof(float) * 6 * nsph, input);
        free(box);
    }
    if (ok && tri_boxes) { // the deforming objects' triangles' boxes over each time segment, segment after segment
        float* box = malloc(sizeof(float) * 6 * nmov * (size_t)nseg);
        ok = box != NULL;
        for (int s = 0; ok && s < nseg; s++) boxes_from_bounds(rs->mb_bounds + (size_t)s * nmov * 12, nmov, box + (size_t)s * nmov * 6);
        ok = ok && upload_buffer(d, &maabbs, box, sizeof(float) * 6 * nmov * (size_t)nseg, input);
        free(box);
    }
    if (ok && obj_boxes) { // the rigid objects' boxes, and their triangles in their space (the others inactive: NaN)
        float* box = malloc(sizeof(float) * 6 * nmo * (size_t)nseg);
        float* rv = malloc(sizeof(float) * 9 * (size_t)rs->mb_count);
        ok = box && rv;
        for (int s = 0; ok && s < nseg; s++) boxes_from_bounds(rs->mb_obj_bounds + (size_t)s * nmo * 12, nmo, box + (size_t)s * nmo * 6);
        const float* kd = rs->kfloats + KD_OFFSET;
        int K = kd_get_int(kd, KD_MB_STEPS), obj_off = kd_get_int(kd, KD_MB_OBJ_OFFSET);
        int tri_off = kd_get_int(kd, KD_MB_TRI_OFFSET), stride = kd_get_int(kd, KD_MB_TRI_STRIDE);
        for (uint32_t t = 0; ok && t < rs->mb_count; t++) {
            const float* r = rs->kfloats + tri_off + (size_t)t * stride;
            const float* o = rs->kfloats + obj_off + (size_t)kd_get_int(r, KMT_OBJECT) * K * KMO_SIZE;
            for (int c = 0; c < 9; c++)
                rv[t * 9 + c] = kd_get_int(o, KMO_COUNT) > 0 ? r[KMT_POS + c] + o[KMO_SHIFT + c % 3] : NAN;
        }
        ok = ok && upload_buffer(d, &oaabbs, box, sizeof(float) * 6 * nmo * (size_t)nseg, input) &&
             upload_buffer(d, &rverts, rv, sizeof(float) * 9 * rs->mb_count, input);
        free(box);
        free(rv);
    }
    free(v);
    GBuf verts = j->verts;

    // Bottom levels: the static triangles, the spheres' boxes, and per time segment the moving boxes
    VkAccelerationStructureGeometryKHR geo = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR };
    geo.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
    geo.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
    geo.geometry.triangles.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
    geo.geometry.triangles.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
    geo.geometry.triangles.vertexData.deviceAddress = verts.addr;
    geo.geometry.triangles.vertexStride = sizeof(float) * 3;
    geo.geometry.triangles.maxVertex = nstatic * 3 - 1;
    geo.geometry.triangles.indexType = VK_INDEX_TYPE_NONE_KHR;
    enum { MAXB = 3 + 2 * MB_MAX_STEPS };
    VkAccelerationStructureGeometryKHR bgeo[MAXB];
    VkAccelerationStructureBuildGeometryInfoKHR bi[MAXB];
    VkAccelerationStructureBuildSizesInfoKHR bsz[MAXB];
    VkAccelerationStructureKHR* bas[MAXB];
    GBuf* bbuf[MAXB];
    uint32_t bcount[MAXB], bmask[MAXB], bcustom[MAXB];
    bool btop[MAXB]; // an instance of the main top level
    int nb = 0;
    bgeo[nb] = geo;
    bas[nb] = &j->blas;
    bbuf[nb] = &j->blas_buf;
    bcount[nb] = nstatic;
    bmask[nb] = nseg ? 0x01u : 0xFFu; // with motion blur a ray's mask picks its time segment (pt.comp: ray_mask)
    btop[nb] = true;
    bcustom[nb++] = 0;
    VkAccelerationStructureGeometryKHR agep = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR };
    agep.geometryType = VK_GEOMETRY_TYPE_AABBS_KHR;
    agep.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
    agep.geometry.aabbs.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_AABBS_DATA_KHR;
    agep.geometry.aabbs.stride = sizeof(float) * 6;
    if (ok && nsph) {
        bgeo[nb] = agep;
        bgeo[nb].geometry.aabbs.data.deviceAddress = aabbs.addr;
        bas[nb] = &j->sblas;
        bbuf[nb] = &j->sblas_buf;
        bcount[nb] = nsph;
        bmask[nb] = nseg ? 0x02u : 0xFFu;
        btop[nb] = true;
        bcustom[nb++] = 0; // custom index 0: spheres, 1: deforming triangles, 2: rigid objects
    }
    for (int s = 0; ok && tri_boxes && s < nseg; s++) {
        bgeo[nb] = agep;
        bgeo[nb].geometry.aabbs.data.deviceAddress = maabbs.addr + sizeof(float) * 6 * nmov * (VkDeviceSize)s;
        bas[nb] = &j->mblas[s];
        bbuf[nb] = &j->mblas_buf[s];
        bcount[nb] = nmov;
        bmask[nb] = 0x04u << s;
        btop[nb] = true;
        bcustom[nb++] = 1;
    }
    j->nmblas = tri_boxes ? nseg : 0;
    for (int s = 0; ok && obj_boxes && s < nseg; s++) {
        bgeo[nb] = agep;
        bgeo[nb].geometry.aabbs.data.deviceAddress = oaabbs.addr + sizeof(float) * 6 * nmo * (VkDeviceSize)s;
        bas[nb] = &j->oblas[s];
        bbuf[nb] = &j->oblas_buf[s];
        bcount[nb] = nmo;
        bmask[nb] = 0x04u << s;
        btop[nb] = true;
        bcustom[nb++] = 2;
    }
    j->noblas = obj_boxes ? nseg : 0;
    if (ok && obj_boxes) { // the rigid objects' triangles, in the level of binding 10
        bgeo[nb] = geo;
        bgeo[nb].geometry.triangles.vertexData.deviceAddress = rverts.addr;
        bgeo[nb].geometry.triangles.maxVertex = rs->mb_count * 3 - 1;
        bas[nb] = &j->rblas;
        bbuf[nb] = &j->rblas_buf;
        bcount[nb] = rs->mb_count;
        bmask[nb] = 0xFFu;
        btop[nb] = false;
        bcustom[nb++] = 0;
    }
    for (int b = 0; ok && b < nb; b++) {
        ok = make_blas(d, &bgeo[b], bcount[b], bbuf[b], bas[b], &bi[b], &bsz[b]);
        bi[b].pGeometries = &bgeo[b];
    }

    // Top levels: identity instances of the bottom levels
    VkAccelerationStructureKHR top[MAXB];
    uint32_t tmask[MAXB], tcustom[MAXB], ntop = 0;
    for (int b = 0; b < nb; b++)
        if (btop[b]) {
            top[ntop] = *bas[b];
            tmask[ntop] = bmask[b];
            tcustom[ntop++] = bcustom[b];
        }
    VkAccelerationStructureGeometryKHR tgeo, ogeo;
    VkAccelerationStructureBuildGeometryInfoKHR tbi, obi;
    VkAccelerationStructureBuildSizesInfoKHR tsz, osz;
    uint32_t one = 0xFFu, zero = 0;
    ok = ok && make_tlas(d, top, tmask, tcustom, ntop, &instances, &j->tlas_buf, &j->tlas, &tgeo, &tbi, &tsz);
    ok = ok && (!obj_boxes || make_tlas(d, &j->rblas, &one, &zero, 1, &oinstances, &j->otlas_buf, &j->otlas, &ogeo,
                                        &obi, &osz));

    // One scratch buffer, reused by every build (a barrier separates them).
    VkMemoryPropertyFlags local = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    VkDeviceSize align = d->as_props.minAccelerationStructureScratchOffsetAlignment;
    if (align < 1) align = 1;
    VkDeviceSize scratch_size = ok ? tsz.buildScratchSize : 0;
    if (ok && obj_boxes && osz.buildScratchSize > scratch_size) scratch_size = osz.buildScratchSize;
    for (int b = 0; ok && b < nb; b++)
        if (bsz[b].buildScratchSize > scratch_size) scratch_size = bsz[b].buildScratchSize;
    ok = ok && gbuf_create(d, &scratch, scratch_size + align,
                           VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, local, local);
    if (ok) {
        VkDeviceAddress scratch_addr = (scratch.addr + align - 1) & ~(align - 1);
        VkCommandBuffer cmd = begin_once(d);
        VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
        mb.srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
        mb.dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
        for (int b = 0; b < nb; b++) {
            bi[b].dstAccelerationStructure = *bas[b];
            bi[b].scratchData.deviceAddress = scratch_addr;
            VkAccelerationStructureBuildRangeInfoKHR range = { 0 };
            range.primitiveCount = bcount[b];
            const VkAccelerationStructureBuildRangeInfoKHR* pr = &range;
            d->cmd_build_as(cmd, 1, &bi[b], &pr);
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                                 VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, 0, 1, &mb, 0, NULL, 0, NULL);
        }
        tbi.dstAccelerationStructure = j->tlas;
        tbi.scratchData.deviceAddress = scratch_addr;
        VkAccelerationStructureBuildRangeInfoKHR trange = { 0 };
        trange.primitiveCount = ntop;
        const VkAccelerationStructureBuildRangeInfoKHR* ptr = &trange;
        d->cmd_build_as(cmd, 1, &tbi, &ptr);
        if (obj_boxes) {
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                                 VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, 0, 1, &mb, 0, NULL, 0, NULL);
            obi.dstAccelerationStructure = j->otlas;
            obi.scratchData.deviceAddress = scratch_addr;
            VkAccelerationStructureBuildRangeInfoKHR orange = { 0 };
            orange.primitiveCount = 1;
            const VkAccelerationStructureBuildRangeInfoKHR* por = &orange;
            d->cmd_build_as(cmd, 1, &obi, &por);
        }
        ok = end_once(d, cmd);
    }
    gbuf_destroy(d, &instances);
    gbuf_destroy(d, &oinstances);
    gbuf_destroy(d, &scratch);
    gbuf_destroy(d, &aabbs);
    gbuf_destroy(d, &maabbs);
    gbuf_destroy(d, &oaabbs);
    gbuf_destroy(d, &rverts);
    return ok;
}

// Compute pipeline from one of the embedded SPIR-V modules, with the specialization constants lamps (0), Render X (1)
// smooth shading (2), spheres (3), hair (4), the node groups (5, SVMG_*) and the lighting extras (6).
static bool make_pipeline(GpuDevice* d, const uint32_t* code, size_t size, int lamps, int renderx, int smooth, int spheres,
                          int hair, unsigned groups, int extras, int sss, bool fast, VkPipeline* out) {
    VkShaderModuleCreateInfo smi = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    smi.codeSize = size;
    smi.pCode = code;
    int32_t consts[8] = { lamps, renderx, smooth, spheres, hair, (int32_t)groups, extras, sss };
    VkSpecializationMapEntry entries[8];
    for (uint32_t i = 0; i < 8; i++) entries[i] = (VkSpecializationMapEntry){ i, i * (uint32_t)sizeof consts[0], sizeof consts[0] };
    VkSpecializationInfo spec = { 8, entries, sizeof consts, consts };
    // The module specialized here first (spirv_spec.h: the driver then compiles only the code that runs); the driver
    // gets the original and the constants only if that fails. Cold measurements make it again every time.
    const char* env = getenv("TLENDER_COLD_PIPES");
    bool cold = env && env[0] == '1';
    SpirvConst sc[8];
    for (int i = 0; i < 8; i++) sc[i] = (SpirvConst){ (uint32_t)i, (uint32_t)consts[i] };
    size_t ssize = 0;
    double ts = tl_time_seconds();
    uint32_t* special = getenv("TLENDER_SPIRV_SPEC_OFF") ? NULL
                      : spirv_specialize_cached(cold ? NULL : d->spv_dir, code, size, sc, 8, &ssize);
    if (cold) printf("[Tlender] especializado em %.2f s: %zu -> %zu bytes\n", tl_time_seconds() - ts, size, special ? ssize : size);
    if (special) {
        smi.codeSize = ssize;
        smi.pCode = special;
    }
    // the pipeline's own driver cache, keyed by the module it gets and its constants (pipeline_store.h)
    PipeStore ps;
    pipe_store_open(&ps, d->device, d->gpu, cold ? NULL : d->spv_dir,
                    pipe_store_key(d->gpu, smi.pCode, smi.codeSize, consts, sizeof consts));
    uint32_t* nonce = cold ? spirv_with_nonce(smi.pCode, smi.codeSize, &smi.codeSize) : NULL;
    if (nonce) smi.pCode = nonce;
    VkShaderModule sm;
    VkResult mr = vkCreateShaderModule(d->device, &smi, NULL, &sm);
    free(nonce);
    free(special);
    if (mr != VK_SUCCESS) {
        pipe_store_close(&ps, d->device, false, 0.0);
        return false;
    }
    VkComputePipelineCreateInfo cpi = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
    cpi.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    cpi.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    cpi.stage.module = sm;
    cpi.stage.pName = "main";
    cpi.stage.pSpecializationInfo = &spec;
    cpi.layout = d->pt_layout;
    if (fast) cpi.flags = VK_PIPELINE_CREATE_DISABLE_OPTIMIZATION_BIT; // compiles quickly, renders slowly
    double tc = tl_time_seconds();
    VkResult r = vkCreateComputePipelines(d->device, ps.cache ? ps.cache : d->pcache, 1, &cpi, NULL, out);
    pipe_store_close(&ps, d->device, r == VK_SUCCESS, tl_time_seconds() - tc);
    vkDestroyShaderModule(d->device, sm, NULL);
    return r == VK_SUCCESS;
}

// --- Pipelines built in the background -------------------------------------------------------
// Variants: sss * 256 + extras * 128 + hair * 64 + spheres * 32 + smooth * 16 + renderx * 8 + lamps * 4 + nodes * 2 + volumes; nodes and volumes pick the SPIR-V,
// lamps, Render X, smooth shading, spheres and the lighting extras are specialization constants. Prepass variants: extras * 32 +
// hair * 16 + spheres * 8 + smooth * 4 + lamps * 2 + nodes. Slots (the compile queue, the learned times file): 0-31 the variants without spheres, 32-39
// their prepass, 40-71 the variants with spheres, 72-79 their prepass, 80-143 the variants with hair, 144-159 their
// prepass, 160-287 the variants with the lighting extras, 288-319 their prepass, 320-575 the variants with subsurface
// scattering (sss * 256), 576-639 their prepass (sss * 64) (the slots of older files keep their meaning).
// Then GPU_PIPE_MASKED slots of the pipelines with fewer node groups (masked_slot: a variant or prepass with nodes, and
// its groups).
#define PIPE_SLOTS GPU_PIPE_ALL
static volatile int32_t g_times_lock; // the times file (<cache>.times): compile threads write it
static void times_lock(void) {
    while (!tl_atomic_cas(&g_times_lock, 0, 1)) tl_sleep_seconds(0.001);
}
static void times_unlock(void) { tl_atomic_store(&g_times_lock, 0); }
static bool slot_is_masked(int s) { return s >= GPU_PIPE_SLOTS; }
static int slot_of_variant(int v) {
    return v < 32 ? v : v < 64 ? 40 + (v - 32) : v < 128 ? 80 + (v - 64) : v < 256 ? 160 + (v - 128) : 320 + (v - 256);
}
static int slot_of_cache(int c) { return c < 8 ? 32 + c : c < 16 ? 72 + (c - 8) : c < 32 ? 144 + (c - 16) : c < 64 ? 288 + (c - 32) : 576 + (c - 64); }
static bool slot_is_cache_fixed(int s) {
    return (s >= 32 && s < 40) || (s >= 72 && s < 80) || (s >= 144 && s < 160) || (s >= 288 && s < 320) || (s >= 576 && s < 640);
}
static int slot_index_fixed(int s) {
    return s < 32 ? s : s < 40 ? s - 32 : s < 72 ? 32 + (s - 40) : s < 80 ? 8 + (s - 72) : s < 144 ? 64 + (s - 80) : s < 160 ? 16 + (s - 144)
         : s < 288 ? 128 + (s - 160) : s < 320 ? 32 + (s - 288) : s < 576 ? 256 + (s - 320) : 64 + (s - 576);
}
static bool slot_is_cache(const GpuDevice* d, int s) {
    return slot_is_masked(s) ? d->masked_cache[s - GPU_PIPE_SLOTS] : slot_is_cache_fixed(s);
}
// The variant (or prepass index) a slot compiles
static int slot_index(const GpuDevice* d, int s) {
    return slot_is_masked(s) ? d->masked_index[s - GPU_PIPE_SLOTS] : slot_index_fixed(s);
}
static uint32_t slot_groups(const GpuDevice* d, int s) {
    return slot_is_masked(s) ? d->masked_groups[s - GPU_PIPE_SLOTS] : SVMG_ALL;
}
static VkPipeline* slot_pipeline(GpuDevice* d, int s) {
    if (slot_is_masked(s)) return &d->pt_masked[s - GPU_PIPE_SLOTS];
    return slot_is_cache_fixed(s) ? &d->pt_cache_pipeline[slot_index_fixed(s)] : &d->pt_pipeline[slot_index_fixed(s)];
}
// The slot of a variant (cache: its prepass index) with these node groups: the fixed one with every group, or a masked
// one (created on first use; when they are all taken, the fixed one). Main thread.
static int masked_slot(GpuDevice* d, int index, bool cache, uint32_t groups) {
    int fixed = cache ? slot_of_cache(index) : slot_of_variant(index);
    bool nodes = cache ? (index & 1) != 0 : (index & 2) != 0;
    groups &= SVMG_ALL;
    if (!nodes || groups == SVMG_ALL) return fixed;
    for (int i = 0; i < d->masked_count; i++)
        if (d->masked_index[i] == index && d->masked_cache[i] == cache && d->masked_groups[i] == groups)
            return GPU_PIPE_SLOTS + i;
    if (d->masked_count >= GPU_PIPE_MASKED) return fixed;
    int i = d->masked_count;
    d->masked_index[i] = index;
    d->masked_cache[i] = cache;
    d->masked_groups[i] = groups;
    d->masked_count = i + 1;
    return GPU_PIPE_SLOTS + i;
}
// Compile threads: the driver compiles each pipeline on one CPU thread, so the cold warm-up (31 big variants: ~3 min on
// an RTX 3060, over an hour on a slower CPU with a new GPU's compiler; tlender-reports 11, 12 and 14) goes as wide as the
// CPU allows: half its threads (the other half keeps the app and the jobs going), at least 3, at most 8, and ~1.5 GB of
// free memory each (a big kernel's compile takes about that in the driver). The warm-up takes all but one: one is
// always free for what a job waits for. TLENDER_PIPE_THREADS overrides (benches).
static int pipe_thread_count(void) {
    const char* env = getenv("TLENDER_PIPE_THREADS");
    int n = env && atoi(env) > 0 ? atoi(env) : tl_cpu_count() / 2;
    double mem = tl_free_memory_gb();
    if (!(env && atoi(env) > 0) && mem > 0.0 && n > (int)(mem / 1.5)) n = (int)(mem / 1.5);
    return n < 3 ? 3 : (n > 8 ? 8 : n);
}
#define PIPE_THREADS (d->pipe_threads)
// A slot's state; the waiting ones by priority (IDLE < WARM < WANTED: pipe_request only moves them up)
enum { PIPE_NONE, PIPE_IDLE, PIPE_WARM, PIPE_WANTED, PIPE_BUSY, PIPE_READY, PIPE_FAILED };

static bool ensure_layout(GpuDevice* d) {
    if (d->pt_layout) return true;
    VkDescriptorSetLayoutBinding b[PT_BINDINGS];
    memset(b, 0, sizeof b);
    for (uint32_t i = 0; i < PT_BINDINGS; i++) {
        b[i].binding = i;
        b[i].descriptorType = i == 0 || i == 10 ? VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        b[i].descriptorCount = 1;
        b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    VkDescriptorSetLayoutCreateInfo li = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    li.bindingCount = PT_BINDINGS;
    li.pBindings = b;
    if (!d->pt_dsl && vkCreateDescriptorSetLayout(d->device, &li, NULL, &d->pt_dsl) != VK_SUCCESS) return false;
    VkPushConstantRange range = { VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(PtPush) };
    VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    pli.setLayoutCount = 1;
    pli.pSetLayouts = &d->pt_dsl;
    pli.pushConstantRangeCount = 1;
    pli.pPushConstantRanges = &range;
    return vkCreatePipelineLayout(d->device, &pli, NULL, &d->pt_layout) == VK_SUCCESS;
}

static bool make_slot(GpuDevice* d, int slot) {
    static const uint32_t* const code[8] = { pt_00_spv,  pt_01_spv,  pt_10_spv,  pt_11_spv,
                                             pt_h00_spv, pt_h01_spv, pt_h10_spv, pt_h11_spv };
    static const size_t sizes[8] = { sizeof pt_00_spv,  sizeof pt_01_spv,  sizeof pt_10_spv,  sizeof pt_11_spv,
                                     sizeof pt_h00_spv, sizeof pt_h01_spv, sizeof pt_h10_spv, sizeof pt_h11_spv };
    static const uint32_t* const cache_code[4] = { pt_cache_0_spv, pt_cache_1_spv, pt_cache_h0_spv, pt_cache_h1_spv };
    static const size_t cache_sizes[4] = { sizeof pt_cache_0_spv, sizeof pt_cache_1_spv, sizeof pt_cache_h0_spv,
                                           sizeof pt_cache_h1_spv };
    int v = slot_index(d, slot);
    uint32_t groups = slot_groups(d, slot);
    if (!slot_is_cache(d, slot)) {
        int m = (v & 3) | (((v >> 6) & 1) << 2); // the hair bit picks the hair module
        return make_pipeline(d, code[m], sizes[m], (v >> 2) & 1, (v >> 3) & 1, (v >> 4) & 1, (v >> 5) & 1,
                             (v >> 6) & 1, groups, (v >> 7) & 1, (v >> 8) & 1, false, slot_pipeline(d, slot));
    }
    int m = (v & 1) | (((v >> 4) & 1) << 1);
    return make_pipeline(d, cache_code[m], cache_sizes[m],
                         (v >> 1) & 1, 1, (v >> 2) & 1, (v >> 3) & 1, (v >> 4) & 1, groups, (v >> 5) & 1, (v >> 6) & 1, false,
                         slot_pipeline(d, slot));
}

// Cold compile times with the modules specialized first (spirv_spec.h; RTX 3060, 16 threads, 2026-10-29): ~2 s for a
// variant without nodes, ~2 min with every node group; each machine learns its own, kept next to the cache with the GPU
// it was measured on. A masked slot: its variant without nodes plus ~1.2 s per node group (measured: Principled alone
// 3.8 s, Principled + image + mapping + math 5.8 s, a .blend with 12 groups and subsurface 17 s).
// 2026-11-14 (0.27, alone, cold): variant 0 6.1 s, with Render X 14.6 s, the hair module 24 s, both 29 s; side by
// side with the warm-up's other compiles each takes 2-4x that (the bar scales the expected times by the real ones:
// task_compile_fraction).
static double default_pipe_seconds(const GpuDevice* d, int slot) {
    int v = slot_index(d, slot);
    if (slot_is_cache(d, slot)) return v & 1 ? 90.0 : ((v >> 4) & 1 ? 12.0 : 5.0); // prepass: nodes, hair
    bool nodes = (v >> 1) & 1, volumes = v & 1;
    if (nodes) return volumes ? 150.0 : 120.0;
    double t = 6.0 + ((v >> 3) & 1 ? 8.0 : 0.0) + ((v >> 6) & 1 ? 16.0 : 0.0); // Render X, the hair module
    return volumes ? t + 2.0 : t;
}

// The learned time of a scene kernel (masked slot), 0 when it never compiled here.
static float learned_seconds(const GpuDevice* d, int index, bool cache, uint32_t groups) {
    for (int i = 0; i < d->learned_count; i++)
        if (d->learned[i].index == index && d->learned[i].cache == cache && d->learned[i].groups == groups)
            return d->learned[i].secs;
    return 0.0f;
}

static double fixed_expected_seconds(const GpuDevice* d, int slot) {
    return d->pipe_secs[slot] > 0.0f ? d->pipe_secs[slot] : default_pipe_seconds(d, slot);
}

double gpu_device_pipeline_expected_seconds(const GpuDevice* d, int slot) {
    if (slot < 0 || slot >= PIPE_SLOTS) return 1.0;
    if (!slot_is_masked(slot)) return fixed_expected_seconds(d, slot);
    int i = slot - GPU_PIPE_SLOTS, n = 0;
    bool cache = d->masked_cache[i];
    float learned = learned_seconds(d, d->masked_index[i], cache, d->masked_groups[i]);
    if (learned > 0.0f) return learned;
    for (uint32_t g = d->masked_groups[i] & SVMG_OPS; g; g &= g - 1) n++;
    int plain = cache ? slot_of_cache(d->masked_index[i] & ~1) : slot_of_variant(d->masked_index[i] & ~2); // without nodes
    return fixed_expected_seconds(d, plain) + 1.0 + 1.2 * n;
}

static void times_signature(GpuDevice* d, char* out, size_t cap) {
    VkPhysicalDeviceProperties p;
    vkGetPhysicalDeviceProperties(d->gpu, &p);
    // "s1": the times of the specialized modules (spirv_spec.h); the older ones, minutes for what now takes seconds, go
    snprintf(out, cap, "%08x %08x %08x s1", p.vendorID, p.deviceID, p.driverVersion);
    // (the scene kernels' lines, "m index prepass groups seconds", came later: older readers skip them)
}

static void load_times(GpuDevice* d) {
    char path[1100], sig[64], line[128];
    snprintf(path, sizeof path, "%s.times", d->pcache_path);
    FILE* f = d->pcache_path[0] ? tl_fopen(path, "r") : NULL;
    if (!f) return;
    times_signature(d, sig, sizeof sig);
    if (fgets(line, sizeof line, f) && strncmp(line, sig, strlen(sig)) == 0) { // another GPU or driver: defaults
        int slot, cache;
        unsigned groups;
        float secs;
        while (fgets(line, sizeof line, f)) {
            if (line[0] == 'm') {
                if (sscanf(line + 1, "%d %d %x %f", &slot, &cache, &groups, &secs) == 4 && slot >= 0 && slot < 512 &&
                    secs > 0.0f && secs < 3600.0f && d->learned_count < GPU_LEARNED_KERNELS)
                    d->learned[d->learned_count++] = (struct GpuLearnedKernel){ slot, cache != 0, groups & SVMG_ALL, secs };
            } else if (sscanf(line, "%d %f", &slot, &secs) == 2 && slot >= 0 && slot < GPU_PIPE_SLOTS && secs > 0.0f &&
                       secs < 3600.0f)
                d->pipe_secs[slot] = secs;
        }
    }
    fclose(f);
}

// <cache>.recent: one scene kernel per line, "index prepass groups", newest first (GpuDevice.recent_*).
static void load_recent(GpuDevice* d) {
    char path[1100], line[128];
    snprintf(path, sizeof path, "%s.recent", d->pcache_path);
    FILE* f = d->pcache_path[0] ? tl_fopen(path, "r") : NULL;
    if (!f) return;
    int index, cache;
    unsigned groups;
    while (d->recent_count < GPU_RECENT_KERNELS && fgets(line, sizeof line, f))
        if (sscanf(line, "%d %d %x", &index, &cache, &groups) == 3 && index >= 0 && index < (cache ? 128 : 512)) {
            d->recent_index[d->recent_count] = index;
            d->recent_cache[d->recent_count] = cache != 0;
            d->recent_groups[d->recent_count++] = groups & SVMG_ALL;
        }
    fclose(f);
}

// A job's (or a prefetch's) kernel goes to the front of the list; a fixed slot needs none (the warm-up or the idle
// compiles have it). Main thread.
static void remember_kernel(GpuDevice* d, int slot) {
    if (slot < 0 || !slot_is_masked(slot) || !d->pcache_path[0]) return;
    int index = slot_index(d, slot);
    bool cache = slot_is_cache(d, slot);
    uint32_t groups = slot_groups(d, slot);
    int at = 0;
    while (at < d->recent_count &&
           !(d->recent_index[at] == index && d->recent_cache[at] == cache && d->recent_groups[at] == groups))
        at++;
    if (at == 0 && d->recent_count > 0) return; // already the newest
    if (at == d->recent_count && at == GPU_RECENT_KERNELS) at--; // full: the oldest goes
    else if (at == d->recent_count) d->recent_count++;
    for (int i = at; i > 0; i--) {
        d->recent_index[i] = d->recent_index[i - 1];
        d->recent_cache[i] = d->recent_cache[i - 1];
        d->recent_groups[i] = d->recent_groups[i - 1];
    }
    d->recent_index[0] = index;
    d->recent_cache[0] = cache;
    d->recent_groups[0] = groups;
    char path[1100], tmp[1120];
    snprintf(path, sizeof path, "%s.recent", d->pcache_path);
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE* f = tl_fopen(tmp, "w");
    if (!f) return;
    for (int i = 0; i < d->recent_count; i++)
        fprintf(f, "%d %d %x\n", d->recent_index[i], d->recent_cache[i] ? 1 : 0, d->recent_groups[i]);
    bool ok = fclose(f) == 0;
    if (!ok || !tl_replace_file(tmp, path)) tl_remove_file(tmp);
}

static void save_times(GpuDevice* d, int slot) {
    if (!d->pcache_path[0]) return;
    char path[1100], tmp[1120], sig[64];
    snprintf(path, sizeof path, "%s.times", d->pcache_path);
    snprintf(tmp, sizeof tmp, "%s.tmp%d", path, slot);
    FILE* f = tl_fopen(tmp, "w");
    if (!f) return;
    times_signature(d, sig, sizeof sig);
    fprintf(f, "%s\n", sig);
    for (int i = 0; i < GPU_PIPE_SLOTS; i++)
        if (d->pipe_secs[i] > 0.0f) fprintf(f, "%d %.3f\n", i, d->pipe_secs[i]);
    for (int i = 0; i < d->learned_count; i++)
        fprintf(f, "m %d %d %x %.3f\n", d->learned[i].index, d->learned[i].cache ? 1 : 0, d->learned[i].groups,
                d->learned[i].secs);
    bool ok = fclose(f) == 0;
    if (!ok || !tl_replace_file(tmp, path)) tl_remove_file(tmp);
}

// A scene kernel's time, kept by what it compiles (the newest first; full: the oldest goes).
static void learn_kernel(GpuDevice* d, int slot, float secs) {
    if (!d->pcache_path[0]) return;
    times_lock();
    struct GpuLearnedKernel k = { slot_index(d, slot), slot_is_cache(d, slot), slot_groups(d, slot), secs };
    int at = 0;
    while (at < d->learned_count && !(d->learned[at].index == k.index && d->learned[at].cache == k.cache &&
                                      d->learned[at].groups == k.groups))
        at++;
    if (at == d->learned_count && at < GPU_LEARNED_KERNELS) d->learned_count++;
    if (at >= GPU_LEARNED_KERNELS) at = GPU_LEARNED_KERNELS - 1;
    for (int i = at; i > 0; i--) d->learned[i] = d->learned[i - 1];
    d->learned[0] = k;
    save_times(d, slot);
    times_unlock();
}

// One slot on a compile thread (or the caller without threads): its time is learned when the driver really compiled
// it (a pipeline found in the cache comes back fast and says nothing about the next cold compile; with the big kernels a hit
// still takes ~0.5 s, so the time must also be a fair part of the expected one).
static bool compile_slot(GpuDevice* d, int slot) {
    double t0 = tl_time_seconds();
    d->pipe_t0[slot] = t0;
    bool ok = !d->debug_fail_compiles && make_slot(d, slot);
    double dt = tl_time_seconds() - t0;
    if (spirv_cold_pipes())
        printf("[Tlender] slot %d (%s %d, grupos 0x%05x) em %.2f s, esperado %.1f s\n", slot, slot_is_cache(d, slot) ? "pré-passe" : "variante",
               slot_index(d, slot), slot_groups(d, slot), dt, gpu_device_pipeline_expected_seconds(d, slot));
    d->pipe_t1[slot] = tl_time_seconds();
    if (ok && !slot_is_masked(slot) && dt > 0.3 && dt > 0.25 * default_pipe_seconds(d, slot)) {
        times_lock(); // (several compile threads write the file)
        d->pipe_secs[slot] = (float)dt;
        save_times(d, slot);
        times_unlock();
    } else if (ok && slot_is_masked(slot) && dt > 0.5) learn_kernel(d, slot, (float)dt);
    return ok;
}
// The waiting slot of a state that was asked for first (pipe_order), taken (PIPE_BUSY); -1 without one.
static int take_slot(GpuDevice* d, int want) {
    for (int tries = 0; tries < 8; tries++) {
        int best = -1;
        for (int i = 0; i < PIPE_SLOTS; i++)
            if (tl_atomic_load(&d->pipe_state[i]) == want && (best < 0 || d->pipe_order[i] < d->pipe_order[best])) best = i;
        if (best < 0) return -1;
        if (tl_atomic_cas(&d->pipe_state[best], want, PIPE_BUSY)) return best;
    }
    return -1;
}

// A compile thread: wanted pipelines (a job waits for them, or the open scene will: gpu_device_prefetch_scene) first,
// then the warm-up, then the idle ones (the kernels with every node group, which only spare a later wait). The warm-up
// and the idle ones never take the last free thread (pipe_warming), so what a job waits for starts compiling at once;
// the idle ones take one thread at most, and both run below normal priority (the UI and the wanted compile keep the CPU).
static int pipe_worker(void* arg) {
    GpuDevice* d = arg;
    while (!tl_atomic_load(&d->pipe_quit)) {
        // counted as busy before it is taken: the threads that wake together at start-up saw no wanted compile yet and
        // took six of the warm-up's beside the scene's (23 s instead of ~10 s)
        tl_atomic_add(&d->pipe_wanted_busy, 1);
        int slot = take_slot(d, PIPE_WANTED);
        bool seat = false, idle = false, wanted = slot >= 0;
        if (!wanted) tl_atomic_add(&d->pipe_wanted_busy, -1);
        // While a wanted kernel compiles nothing else starts: the driver's compiles slow each other down (the scene's
        // kernel of a .blend: 17 s alone, 31 s beside the warm-up), and the warm-up's are a few seconds each.
        if (slot < 0 && tl_atomic_load(&d->pipe_wanted_busy) == 0) {
            seat = tl_atomic_add(&d->pipe_warming, 1) <= PIPE_THREADS - 1;
            if (seat) slot = take_slot(d, PIPE_WARM);
            if (seat && slot < 0) {
                idle = tl_atomic_add(&d->pipe_idling, 1) <= 1;
                if (idle) slot = take_slot(d, PIPE_IDLE);
                if (slot < 0) {
                    tl_atomic_add(&d->pipe_idling, -1);
                    idle = false;
                }
            }
            if (slot < 0) {
                tl_atomic_add(&d->pipe_warming, -1);
                seat = false;
            }
        }
        if (slot < 0) {
            tl_sleep_seconds(0.02);
            continue;
        }
        tl_thread_set_low_priority(seat);
        bool ok = compile_slot(d, slot);
        tl_thread_set_low_priority(false);
        tl_atomic_store(&d->pipe_state[slot], ok ? PIPE_READY : PIPE_FAILED);
        if (wanted) tl_atomic_add(&d->pipe_wanted_busy, -1);
        if (seat) tl_atomic_add(&d->pipe_warming, -1);
        if (idle) tl_atomic_add(&d->pipe_idling, -1);
    }
    return 0;
}

// Queues a slot (want: PIPE_IDLE, PIPE_WARM or PIPE_WANTED; a slot already queued moves up, never down) and starts the
// compile threads on first use. The progress bar counts what is wanted or warms up, not the idle compiles. Main thread.
static void pipe_request(GpuDevice* d, int slot, int want) {
    if (!ensure_layout(d)) {
        tl_atomic_store(&d->pipe_state[slot], PIPE_FAILED);
        return;
    }
    d->pipe_order[slot] = ++d->pipe_order_next; // set before the state: a worker reads it once the slot is waiting
    tl_atomic_cas(&d->pipe_state[slot], PIPE_NONE, want);
    if (want >= PIPE_WARM) tl_atomic_cas(&d->pipe_state[slot], PIPE_IDLE, want);
    if (want == PIPE_WANTED) tl_atomic_cas(&d->pipe_state[slot], PIPE_WARM, PIPE_WANTED);
    int s = tl_atomic_load(&d->pipe_state[slot]);
    if (want >= PIPE_WARM && (s == PIPE_WARM || s == PIPE_WANTED || s == PIPE_BUSY) && !tl_atomic_load(&d->pipe_in_batch[slot])) {
        d->pipe_weight[slot] = (float)gpu_device_pipeline_expected_seconds(d, slot);
        tl_atomic_store(&d->pipe_in_batch[slot], 1);
        d->pipe_batch_open = true;
    }
    if (!d->pipe_threads) d->pipe_threads = pipe_thread_count();
    for (int i = 0; i < PIPE_THREADS; i++)
        if (!d->pipe_thread[i]) d->pipe_thread[i] = tl_thread_start(pipe_worker, d);
    if (!d->pipe_thread[0] && want >= PIPE_WARM) { // no threads: compile here
        int s = tl_atomic_load(&d->pipe_state[slot]);
        if (s == PIPE_WARM || s == PIPE_WANTED) {
            tl_atomic_store(&d->pipe_state[slot], PIPE_BUSY);
            tl_atomic_store(&d->pipe_state[slot], compile_slot(d, slot) ? PIPE_READY : PIPE_FAILED);
        }
    }
}

static int pipe_wait(GpuDevice* d, int slot) {
    pipe_request(d, slot, PIPE_WANTED);
    int s;
    while ((s = tl_atomic_load(&d->pipe_state[slot])) != PIPE_READY && s != PIPE_FAILED) tl_sleep_seconds(0.005);
    return s;
}

// The prepass index of a variant
static int cache_index(int variant) {
    return ((variant >> 8) & 1) * 64 + ((variant >> 7) & 1) * 32 + ((variant >> 6) & 1) * 16 + ((variant >> 5) & 1) * 8 + ((variant >> 4) & 1) * 4 + ((variant >> 2) & 1) * 2 +
           ((variant >> 1) & 1);
}

// Non-blocking: queues the render slot and the prepass slot (cslot, -1 without); true once both are compiled (*failed:
// they cannot be).
static bool device_pipeline_ready(GpuDevice* d, int rslot, int cslot, bool* failed) {
    pipe_request(d, rslot, PIPE_WANTED);
    if (cslot >= 0) pipe_request(d, cslot, PIPE_WANTED);
    int a = tl_atomic_load(&d->pipe_state[rslot]);
    int b = cslot >= 0 ? tl_atomic_load(&d->pipe_state[cslot]) : PIPE_READY;
    *failed = a == PIPE_FAILED || b == PIPE_FAILED;
    return a == PIPE_READY && b == PIPE_READY;
}

// Blocking: the render slot's pipeline (and the prepass slot's, cslot >= 0).
static bool device_pipeline(GpuDevice* d, int rslot, int cslot) {
    if (pipe_wait(d, rslot) != PIPE_READY) return false;
    return cslot < 0 || pipe_wait(d, cslot) == PIPE_READY;
}

void gpu_device_set_pipeline_cache(GpuDevice* d, const char* path) {
    if (d->pcache) return;
    snprintf(d->pcache_path, sizeof d->pcache_path, "%s", path ? path : "");
    spirv_spec_dir(d->pcache_path, d->spv_dir, sizeof d->spv_dir);
    load_times(d);
    load_recent(d);
    // Each pipeline keeps its own driver cache in the "kernels" folder (pipeline_store.h). The one file of every
    // kernel this path used to hold (225 MB after a few updates, read whole at each start and written whole after each
    // compile) is not used any more: it goes. What it held compiles again once, in the background.
    if (d->pcache_path[0] && tl_file_info(d->pcache_path, NULL, NULL)) {
        tl_remove_file(d->pcache_path);
        printf("[Tlender] Cache antigo dos kernels removido (agora um arquivo por kernel em %s)\n", d->spv_dir);
    }
    VkPipelineCacheCreateInfo ci = { VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO };
    if (vkCreatePipelineCache(d->device, &ci, NULL, &d->pcache) != VK_SUCCESS) d->pcache = VK_NULL_HANDLE;
}

void gpu_device_warm_pipelines(GpuDevice* d) {
    // The kernels without node programs of both engines at start-up (a few seconds each, cold), kept on disk: a scene of
    // plain materials renders at once, and adding a light, a volume, particles or hair to it never waits. The kernels
    // with node programs depend on the scene's nodes: the open scene's own are asked for when it is loaded
    // (gpu_device_prefetch_scene) and a job asks for its own; the ones with every node group (minutes each, cold) only
    // compile idle, after the scene's (prefetch_idle). Before (0.12) the warm-up compiled those first: 31 variants, over
    // 30 minutes cold on a fast CPU, and the scene's kernel waited behind them (tlender-reports 11, 12 and 14).
    // In order: the common Ray Tracing and Render X ones (with the prepass), with volumes, then single extra features.
    static const int base[] = { 20, 16, 4, 0, 28, 24, 12, 8, 21, 17, 5, 1, 29, 25, 13, 9,
                                52, 84, 148, 276, 60, 92, 156, 284 }; // spheres, hair, light extras, subsurface
    if (d->warm_t0 <= 0.0) d->warm_t0 = tl_time_seconds();
    // first the scenes' kernels used lately (<cache>.recent): from the disk in a moment, or after an update compiled
    // before anyone opens those scenes again
    for (int i = 0; i < d->recent_count; i++)
        pipe_request(d, masked_slot(d, d->recent_index[i], d->recent_cache[i], d->recent_groups[i]), PIPE_WARM);
    for (size_t i = 0; i < sizeof base / sizeof base[0]; i++) {
        pipe_request(d, slot_of_variant(base[i]), PIPE_WARM);
        if ((base[i] & 8) && !(base[i] & 1)) pipe_request(d, slot_of_cache(cache_index(base[i])), PIPE_WARM); // volumes turn the cache off
    }
}

double gpu_device_warm_seconds(const GpuDevice* d) { return d->warm_seconds; }

// Waiting or compiling, not counting the idle ones (a busy slot is idle when nothing asked for it: not in the batch)
static bool slot_pending(GpuDevice* d, int i) {
    int s = tl_atomic_load(&d->pipe_state[i]);
    return s == PIPE_WARM || s == PIPE_WANTED || (s == PIPE_BUSY && tl_atomic_load(&d->pipe_in_batch[i]));
}

int gpu_device_pipelines_pending(GpuDevice* d) {
    int n = 0;
    for (int i = 0; i < PIPE_SLOTS; i++) n += slot_pending(d, i);
    return n;
}

bool gpu_device_pipelines_progress(GpuDevice* d, GpuPipeProgress* p) {
    memset(p, 0, sizeof *p);
    int pending = 0;
    for (int i = 0; i < PIPE_SLOTS; i++) pending += slot_pending(d, i);
    if (pending == 0) { // the batch is over: the next request starts a new one
        if (d->warm_t0 > 0.0 && d->warm_seconds <= 0.0) { // the start-up warm-up is done (the log says how long)
            d->warm_seconds = tl_time_seconds() - d->warm_t0;
            printf("[Tlender] Kernels da GPU prontos em %.1f s\n", d->warm_seconds);
        }
        if (d->pipe_batch_open)
            for (int i = 0; i < PIPE_SLOTS; i++) tl_atomic_store(&d->pipe_in_batch[i], 0);
        d->pipe_batch_open = false;
        d->pipe_shown = 0.0f;
        return false;
    }
    // Seconds of work (task_compile_fraction): the finished ones by their real time, the running ones by their time so
    // far, the waiting ones by their expected time scaled by how the others did.
    double now = tl_time_seconds();
    for (int i = 0; i < PIPE_SLOTS; i++) {
        if (!tl_atomic_load(&d->pipe_in_batch[i])) continue;
        int s = tl_atomic_load(&d->pipe_state[i]);
        double w = d->pipe_weight[i] > 0.0f ? d->pipe_weight[i] : gpu_device_pipeline_expected_seconds(d, i);
        double t0 = d->pipe_t0[i], t1 = d->pipe_t1[i];
        if (s == PIPE_READY || s == PIPE_FAILED) task_compile_done(&p->batch, t1 > t0 && t0 > 0.0 ? t1 - t0 : 0.0, w);
        else if (s == PIPE_BUSY) {
            task_compile_running(&p->batch, t0 > 0.0 ? now - t0 : 0.0, w);
            p->busy++;
        } else task_compile_waiting(&p->batch, w);
    }
    p->done = p->batch.done;
    p->total = p->batch.total;
    // side by side: the warm-up leaves one thread free, a wanted compile runs alone
    p->threads = tl_atomic_load(&d->pipe_wanted_busy) > 0 ? 1 : (PIPE_THREADS > 1 ? PIPE_THREADS - 1 : 1);
    float f = task_compile_fraction(&p->batch, p->threads, &p->remaining);
    p->fraction = task_compile_shown(&d->pipe_shown, &d->pipe_shown_t, f, now);
    return p->total > 0;
}

bool gpu_device_prepare_pipeline(GpuDevice* d, int variant) { return device_pipeline(d, slot_of_variant(variant), -1); }
bool gpu_device_prepare_pipeline_groups(GpuDevice* d, int variant, uint32_t groups) {
    return device_pipeline(d, masked_slot(d, variant, false, groups), -1);
}

bool gpu_device_pipelines_cancel(GpuDevice* d) {
    tl_atomic_store(&d->pipe_quit, 1);
    for (int i = 0; i < PIPE_SLOTS; i++)
        if (tl_atomic_load(&d->pipe_state[i]) == PIPE_BUSY) return true;
    return false;
}

static bool create_pipeline(GpuRenderJob* j, int rslot, int cslot) {
    GpuDevice* d = j->d;
    if (!device_pipeline(d, rslot, cslot)) return false;
    j->dsl = d->pt_dsl;
    j->layout = d->pt_layout;
    j->pipeline = *slot_pipeline(d, rslot);
    if (cslot >= 0) j->cache_pipeline = *slot_pipeline(d, cslot);
    VkDescriptorPoolSize sizes[2] = { { VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 2 },
                                      { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, PT_BINDINGS - 2 } };
    VkDescriptorPoolCreateInfo pi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    pi.maxSets = 1;
    pi.poolSizeCount = 2;
    pi.pPoolSizes = sizes;
    if (vkCreateDescriptorPool(d->device, &pi, NULL, &j->dpool) != VK_SUCCESS) return false;
    VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
    ai.descriptorPool = j->dpool;
    ai.descriptorSetCount = 1;
    ai.pSetLayouts = &j->dsl;
    if (vkAllocateDescriptorSets(d->device, &ai, &j->ds) != VK_SUCCESS) return false;

    VkWriteDescriptorSetAccelerationStructureKHR asw[2] = { { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR },
                                                            { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR } };
    asw[0].accelerationStructureCount = asw[1].accelerationStructureCount = 1;
    asw[0].pAccelerationStructures = &j->tlas;
    asw[1].pAccelerationStructures = j->otlas ? &j->otlas : &j->tlas; // without rigid motion objects: any valid level
    GBuf* bufs[PT_BINDINGS] = { NULL, &j->kf, &j->verts, &j->attr, &j->accum, &j->aux, &j->tex, &j->even, &j->cache, &j->stats, NULL, &j->guides };
    VkDescriptorBufferInfo infos[PT_BINDINGS];
    VkWriteDescriptorSet w[PT_BINDINGS];
    memset(w, 0, sizeof w);
    for (int i = 0; i < PT_BINDINGS; i++) {
        w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[i].dstSet = j->ds;
        w[i].dstBinding = (uint32_t)i;
        w[i].descriptorCount = 1;
        if (i == 0 || i == 10) {
            w[i].descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
            w[i].pNext = &asw[i == 10];
        } else {
            infos[i].buffer = bufs[i]->buf;
            infos[i].offset = 0;
            infos[i].range = VK_WHOLE_SIZE;
            w[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            w[i].pBufferInfo = &infos[i];
        }
    }
    vkUpdateDescriptorSets(d->device, PT_BINDINGS, w, 0, NULL);
    return true;
}

GpuRenderJob* gpu_render_start(GpuDevice* d, const Scene* s, char* err, size_t err_cap) {
    return gpu_render_start_ex(d, s, NULL, 0, err, err_cap);
}

// The kernel variant of a scene from its KernelData (the bits of slot_of_variant).
static int kernel_variant(const float* kd) {
    int f = kd_get_int(kd, KD_FLAGS);
    bool rx = kd_get_int(kd, KD_ENGINE) == KENGINE_X;
    int extras = KD_FLAG_LIGHT_EXTRA | KD_FLAG_LINKING | KD_FLAG_SHADOW_LINKING | KD_FLAG_PORTALS | KD_FLAG_LIGHTGROUPS | KD_FLAG_FOG | KD_FLAG_LVOL;
    return (f & KD_FLAG_SSS ? 256 : 0) | (f & extras ? 128 : 0) | (f & KD_FLAG_HAIR ? 64 : 0) | (f & KD_FLAG_SPHERES ? 32 : 0) |
           (f & KD_FLAG_SMOOTH ? 16 : 0) | (rx ? 8 : 0) | (f & KD_FLAG_LAMPS ? 4 : 0) | (f & KD_FLAG_SVM ? 2 : 0) |
           (f & KD_FLAG_VOLUMES ? 1 : 0);
}

// Behind a scene's own kernels (masked slots: its node groups only), the same variants with every node group, idle: once
// compiled, a node of another group added to the scene renders with them at once while its own kernel compiles.
static void queue_full_kernels(GpuDevice* d, int slot, int cslot) {
    if (!d->async_pipelines) return;
    if (slot_is_masked(slot)) pipe_request(d, slot_of_variant(slot_index(d, slot)), PIPE_IDLE);
    if (cslot >= 0 && slot_is_masked(cslot)) pipe_request(d, slot_of_cache(slot_index(d, cslot)), PIPE_IDLE);
}

// --- Kernels by the hash of the scene's node programs (gpu_render.h) ---------------------------------------------------

static uint64_t hash_bytes(uint64_t h, const void* data, size_t n) {
    const unsigned char* p = data;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

uint64_t gpu_scene_program_hash(const Scene* s) {
    uint64_t h = 1469598103934665603ull;
    int engine = s->render.engine;
    h = hash_bytes(h, &engine, sizeof engine);
    h = hash_bytes(h, &s->material_count, sizeof s->material_count);
    for (int i = 0; i < s->material_count; i++) {
        const NodeTree* t = s->materials[i].tree;
        if (!t) continue;
        SvmCompiled c;
        svm_compile_material(t, &c, false);
        // the instructions and where they start; the constants (colors, values) are not part of it
        h = hash_bytes(h, &c.code_len, sizeof c.code_len);
        if (c.code_len > 0) h = hash_bytes(h, c.code, sizeof *c.code * (size_t)c.code_len);
        h = hash_bytes(h, &c.surface_entry, sizeof c.surface_entry);
        h = hash_bytes(h, &c.volume_entry, sizeof c.volume_entry);
        h = hash_bytes(h, &c.node_groups, sizeof c.node_groups);
        svm_compiled_free(&c);
    }
    // the kinds of object there are (lights, volumes, hair and curves turn kernel features on)
    unsigned kinds = 0;
    for (int i = 0; i < s->object_count; i++) kinds |= 1u << (s->objects[i].type & 31);
    h = hash_bytes(h, &kinds, sizeof kinds);
    return h ? h : 1;
}

typedef struct KernelIndexEntry {
    uint64_t hash;
    int variant, cache;
    uint32_t groups;
} KernelIndexEntry;

static int kernel_index_read(const char* cache_path, KernelIndexEntry* e) {
    char path[1100];
    if (!cache_path || !cache_path[0]) return 0;
    snprintf(path, sizeof path, "%s.scenes", cache_path);
    FILE* f = tl_fopen(path, "r");
    if (!f) return 0;
    int n = 0;
    unsigned long long hash;
    int variant, cache;
    unsigned groups;
    while (n < GPU_KERNEL_INDEX_MAX && fscanf(f, "%llx %d %d %x", &hash, &variant, &cache, &groups) == 4)
        if (variant >= 0 && variant < 512) e[n++] = (KernelIndexEntry){ hash, variant, cache != 0, groups };
    fclose(f);
    return n;
}

bool gpu_kernel_index_find(const char* cache_path, uint64_t hash, int* variant, bool* rx_cache, uint32_t* groups) {
    KernelIndexEntry e[GPU_KERNEL_INDEX_MAX];
    int n = kernel_index_read(cache_path, e);
    for (int i = 0; i < n; i++)
        if (e[i].hash == hash) {
            if (variant) *variant = e[i].variant;
            if (rx_cache) *rx_cache = e[i].cache != 0;
            if (groups) *groups = e[i].groups;
            return true;
        }
    return false;
}

bool gpu_kernel_index_store(const char* cache_path, uint64_t hash, int variant, bool rx_cache, uint32_t groups) {
    if (!cache_path || !cache_path[0]) return false;
    KernelIndexEntry e[GPU_KERNEL_INDEX_MAX];
    int n = kernel_index_read(cache_path, e);
    if (n > 0 && e[0].hash == hash && e[0].variant == variant && (e[0].cache != 0) == rx_cache && e[0].groups == groups) return true;
    char path[1100], tmp[1120];
    snprintf(path, sizeof path, "%s.scenes", cache_path);
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE* f = tl_fopen(tmp, "w");
    if (!f) return false;
    fprintf(f, "%016llx %d %d %x\n", (unsigned long long)hash, variant, rx_cache ? 1 : 0, groups); // the newest first
    int kept = 1;
    for (int i = 0; i < n && kept < GPU_KERNEL_INDEX_MAX; i++) {
        if (e[i].hash == hash) continue; // its old kernel
        fprintf(f, "%016llx %d %d %x\n", (unsigned long long)e[i].hash, e[i].variant, e[i].cache, e[i].groups);
        kept++;
    }
    bool ok = fclose(f) == 0;
    if (!ok || !tl_replace_file(tmp, path)) {
        tl_remove_file(tmp);
        return false;
    }
    return true;
}

// The same variant without node programs (a few seconds), asked for beside a scene's kernel with nodes: the simplified
// image (ready_simplified) shows in seconds even before the warm-up compiled it.
static void request_plain(GpuDevice* d, int variant, bool rx_cache) {
    if (!(variant & 2) || !d->async_pipelines) return;
    pipe_request(d, slot_of_variant(variant & ~2), PIPE_WANTED);
    if (rx_cache) pipe_request(d, slot_of_cache(cache_index(variant & ~2)), PIPE_WANTED);
}

bool gpu_device_prefetch_known(GpuDevice* d, const Scene* s, int* variant, uint32_t* groups) {
    int v = 0;
    bool rx_cache = false;
    uint32_t g = 0;
    if (!gpu_kernel_index_find(d->pcache_path, gpu_scene_program_hash(s), &v, &rx_cache, &g)) return false;
    request_plain(d, v, rx_cache);
    pipe_request(d, masked_slot(d, v, false, g), PIPE_WANTED);
    if (rx_cache) pipe_request(d, masked_slot(d, cache_index(v), true, g), PIPE_WANTED);
    if (variant) *variant = v;
    if (groups) *groups = g;
    return true;
}

bool gpu_device_prefetch_scene(GpuDevice* d, const Scene* s, int* variant, uint32_t* groups) {
    RenderScene rs;
    char err[256];
    if (!render_scene_build_ex(s, NULL, 1, &rs, err, sizeof err)) return false;
    const float* kd = rs.kfloats + KD_OFFSET;
    int v = kernel_variant(kd);
    uint32_t g = rs.node_groups;
    bool rx_cache = kd_get_int(kd, KD_ENGINE) == KENGINE_X && (kd_get_int(kd, KD_X_FLAGS) & KD_X_CACHE) != 0;
    render_scene_free(&rs);
    int slot = masked_slot(d, v, false, g);
    int cslot = rx_cache ? masked_slot(d, cache_index(v), true, g) : -1;
    request_plain(d, v, rx_cache);
    pipe_request(d, slot, PIPE_WANTED);
    if (cslot >= 0) pipe_request(d, cslot, PIPE_WANTED);
    remember_kernel(d, slot);
    remember_kernel(d, cslot);
    gpu_kernel_index_store(d->pcache_path, gpu_scene_program_hash(s), v, rx_cache, g); // for the next opening (prefetch_known)
    queue_full_kernels(d, slot, cslot);
    if (variant) *variant = v;
    if (groups) *groups = g;
    return true;
}

GpuRenderJob* gpu_render_start_ex(GpuDevice* d, const Scene* s, const RenderCamera* cam, int samples, char* err,
                                  size_t err_cap) {
    GpuRenderJob* j = gpu_render_create(d, s, cam, samples, err, err_cap);
    if (j) gpu_render_step(j); // first batch starts right away
    return j;
}

GpuRenderJob* gpu_render_create(GpuDevice* d, const Scene* s, const RenderCamera* cam, int samples, char* err,
                                size_t err_cap) {
    double t0 = tl_time_seconds(); // includes scene conversion and acceleration structure builds
    RenderScene rs;
    task_step_push(0.0f, 0.7f); // the scene, then the acceleration structures and buffers on the GPU
    bool built = render_scene_build_ex(s, cam, samples, &rs, err, err_cap);
    task_step_pop();
    if (!built) return NULL;
    GpuRenderJob* j = calloc(1, sizeof *j);
    j->d = d;
    j->w = rs.w;
    j->h = rs.h;
    j->samples = rs.samples;
    j->ntris = rs.ntris;
    j->vector_frames = rs.mb_vector_frames;
    j->groups = rs.node_groups;
    j->batch = 1;
    j->batch_target = TARGET_BATCH_SECONDS;
    j->t_start = t0;
    j->push.dims[0] = rs.w;
    j->push.dims[1] = rs.h;
    j->max_px = (size_t)rs.w * rs.h;
    memcpy(j->kd, rs.kfloats + KD_OFFSET, sizeof j->kd);
    j->nlg = kd_get_int(j->kd, KD_LG_COUNT);
    j->aov = rs.aov;
    bool rx = kd_get_int(j->kd, KD_ENGINE) == KENGINE_X;
    j->rx_cache = rx && (kd_get_int(j->kd, KD_X_FLAGS) & KD_X_CACHE) != 0;
    j->rx_adaptive = (kd_get_int(j->kd, KD_X_FLAGS) & KD_X_ADAPTIVE) != 0; // both path tracers
    j->rx_passes = kd_get_int(j->kd, KD_X_CACHE_PASSES);
    j->rx_stride = kd_get_int(j->kd, KD_X_CACHE_STRIDE);
    j->rx_chunk = d->async_pipelines ? 2 : (j->rx_passes > 0 ? j->rx_passes : 1);
    j->rx_min_samples = kd_get_int(j->kd, KD_X_MIN_SAMPLES);

    // Kernel data and triangle attributes: the same arrays the CPU renderer reads.
    VkBufferUsageFlags sb = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    uint32_t nt = (rs.ntris ? rs.ntris : 1) + rs.nspheres; // the spheres' attributes after the triangles'
    float* attr = calloc((size_t)nt * RENDER_TRI_ATTR, sizeof(float));
    memcpy(attr, rs.tri_attr, sizeof(float) * RENDER_TRI_ATTR * rs.ntris);
    if (rs.nspheres)
        memcpy(attr + (size_t)(rs.ntris ? rs.ntris : 1) * RENDER_TRI_ATTR, rs.tri_attr + (size_t)rs.ntris * RENDER_TRI_ATTR,
               sizeof(float) * RENDER_TRI_ATTR * rs.nspheres);
    task_step(0.75f);
    bool ok = build_acceleration(j, &rs) && upload_buffer(d, &j->kf, rs.kfloats, sizeof(float) * rs.nkfloats, sb) &&
              upload_buffer(d, &j->attr, attr, sizeof(float) * RENDER_TRI_ATTR * nt, sb) &&
              upload_buffer(d, &j->tex, rs.tex, sizeof(uint32_t) * (rs.ntex ? rs.ntex : 1), sb); // rs.tex has room for one
    free(attr);
    j->patch = rs.patch; // kept: gpu_render_patch
    j->kfu_lo = 0xffffffffu;
    rs.patch = NULL;
    render_scene_free(&rs);

    size_t px = (size_t)j->w * j->h;
    VkMemoryPropertyFlags local = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    VkBufferUsageFlags rw = sb | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    VkMemoryPropertyFlags host = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    ok = ok && gbuf_create(d, &j->accum, px * 16 * (size_t)(1 + j->nlg), rw, local, local) && gbuf_create(d, &j->aux, px * 48, rw, local, local) &&
         gbuf_create(d, &j->readback, px * (j->nlg > 3 ? 16 * (size_t)(1 + j->nlg) : 64), VK_BUFFER_USAGE_TRANSFER_DST_BIT, host | VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
                     host) &&
         // Render X's buffers; the Ray Tracing engine binds them at the minimum size.
         gbuf_create(d, &j->even, j->rx_adaptive ? px * 16 : 16, rw, local, local) &&
         gbuf_create(d, &j->cache, j->rx_cache ? RX_CACHE_BYTES * 2 : 16, rw, local, local) && // finished + being built
         gbuf_create(d, &j->stats, 16, rw, host, host) &&
         gbuf_create(d, &j->guides, 16, rw, local, local) &&
         vkMapMemory(d->device, j->stats.mem, 0, VK_WHOLE_SIZE, 0, (void**)&j->stats_map) == VK_SUCCESS;
    j->variant = kernel_variant(j->kd);
    j->slot = masked_slot(d, j->variant, false, j->groups);
    j->cslot = j->rx_cache ? masked_slot(d, cache_index(j->variant), true, j->groups) : -1;
    queue_full_kernels(d, j->slot, j->cslot);
    remember_kernel(d, j->slot);
    remember_kernel(d, j->cslot);
    // A kernel that failed to compile before is tried again by every new job (the failure may have been passing)
    tl_atomic_cas(&d->pipe_state[j->slot], PIPE_FAILED, PIPE_NONE);
    if (j->cslot >= 0) tl_atomic_cas(&d->pipe_state[j->cslot], PIPE_FAILED, PIPE_NONE);
    if (ok && d->async_pipelines) {
        bool failed = false;
        j->pending = !device_pipeline_ready(d, j->slot, j->cslot, &failed);
        ok = !failed && (j->pending || create_pipeline(j, j->slot, j->cslot));
    } else if (ok) {
        ok = create_pipeline(j, j->slot, j->cslot);
    }
    if (ok) {
        VkCommandBufferAllocateInfo ai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
        ai.commandPool = d->pool;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = 1;
        VkFenceCreateInfo fi = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
        ok = vkAllocateCommandBuffers(d->device, &ai, &j->cmd) == VK_SUCCESS &&
             vkCreateFence(d->device, &fi, NULL, &j->fence) == VK_SUCCESS;
        if (ok && d->timestamp_ns > 0.0f) {
            VkQueryPoolCreateInfo qi = { VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO };
            qi.queryType = VK_QUERY_TYPE_TIMESTAMP;
            qi.queryCount = 2;
            if (vkCreateQueryPool(d->device, &qi, NULL, &j->timestamps) != VK_SUCCESS) j->timestamps = VK_NULL_HANDLE;
        }
    }
    if (!ok) {
        snprintf(err, err_cap, "%s", N_("Falha ao preparar a renderização na GPU (memória de vídeo?)"));
        gpu_render_free(j);
        return NULL;
    }
    return j;
}

bool gpu_render_restart(GpuRenderJob* j, const RenderCamera* cam, int samples) {
    if (!j || cam->width < 1 || cam->height < 1 || (size_t)cam->width * cam->height > j->max_px) return false;
    render_pack_camera(j->kd, cam);
    j->kd_dirty = true;
    j->w = cam->width;
    j->h = cam->height;
    j->push.dims[0] = cam->width;
    j->push.dims[1] = cam->height;
    if (samples > 0) j->samples = samples;
    if (j->inflight) j->discard = true; // collected (and dropped) by the next step
    j->done = 0;
    j->batch = 1;
    j->cleared = j->cancelled = j->finished = j->converged = false;
    j->t_start = tl_time_seconds();
    return true;
}

double gpu_render_sample_seconds(const GpuRenderJob* j) { return j ? j->sample_gpu : 0.0; }

// The batch in flight finished: count its samples, unless a restart replaced its camera.
static bool retire_batch(GpuRenderJob* j) {
    j->inflight = false;
    bool checked = j->check_inflight;
    j->check_inflight = false;
    if (j->discard) {
        j->discard = false;
        return false;
    }
    j->converged = checked && *j->stats_map == 0; // Render X: no pixel left to sample
    return true;
}

static void collect_batch(GpuRenderJob* j) {
    j->rx_pass_done += j->inflight_passes;
    if (j->inflight_samples <= 0) { // prepass passes only: their GPU time sets how many go in the next submission
        uint64_t ts[2];
        if (j->inflight_passes > 0 && j->timestamps &&
            vkGetQueryPoolResults(j->d->device, j->timestamps, 0, 2, sizeof ts, ts, sizeof ts[0], VK_QUERY_RESULT_64_BIT) ==
                VK_SUCCESS &&
            ts[1] > ts[0]) {
            double per_pass = (double)(ts[1] - ts[0]) * j->d->timestamp_ns * 1e-9 / (double)j->inflight_passes;
            double want = j->batch_target / per_pass;
            j->rx_chunk = want < 1.0 ? 1 : (want > 64.0 ? 64 : (int)want);
        }
        return;
    }
    j->done += j->inflight_samples;
    double per_sample = (tl_time_seconds() - j->t_submit) / (double)j->inflight_samples;
    uint64_t ts[2];
    if (j->timestamps && vkGetQueryPoolResults(j->d->device, j->timestamps, 0, 2, sizeof ts, ts, sizeof ts[0],
                                               VK_QUERY_RESULT_64_BIT) == VK_SUCCESS && ts[1] > ts[0]) {
        // GPU time, not the wall clock: an interactive caller polls once per UI frame, which would hide
        // how fast the batch really was.
        per_sample = (double)(ts[1] - ts[0]) * j->d->timestamp_ns * 1e-9 / (double)j->inflight_samples;
        j->sample_gpu = per_sample;
    }
    if (per_sample > 0.0) {
        double want = j->batch_target / per_sample;
        j->batch = want < 1.0 ? 1 : (want > 256.0 ? 256 : (int)want);
    }
    if (j->converged) j->done = j->samples;
}

static void finish(GpuRenderJob* j) {
    if (!j->finished) {
        j->finished = true;
        j->t_end = tl_time_seconds();
    }
}

// A compiled render slot (cache: a prepass slot) with every feature of `index` (its bits: the feature code is there, the
// scene's flags skip it) and every node group of `groups` (a fixed slot has them all), the closest one: it renders the
// same image while the job's own slot compiles. -1 when none is ready.
static int ready_superset(GpuDevice* d, int own, int index, uint32_t groups, bool cache) {
    int best = -1, best_extra = 1 << 30;
    for (int s = 0; s < GPU_PIPE_SLOTS + d->masked_count; s++) {
        if (s == own || slot_is_cache(d, s) != cache) continue;
        int v = slot_index(d, s);
        uint32_t g = slot_groups(d, s);
        if ((v & index) != index || (g & groups) != groups) continue;
        if (tl_atomic_load(&d->pipe_state[s]) != PIPE_READY || !*slot_pipeline(d, s)) continue;
        int extra = 0; // a feature costs more than a node group
        for (int b = v & ~index; b; b &= b - 1) extra += 32;
        for (uint32_t b = g & ~groups; b; b &= b - 1) extra++;
        if (extra < best_extra) {
            best = s;
            best_extra = extra;
        }
    }
    return best;
}

// The ready slots a job can render with while its own compile: the render one, and Render X's prepass one (the start-up
// warm-up compiles the prepass of every feature: before, a job with the cache waited for its own). False: none yet.
static bool ready_fallback(GpuRenderJob* j, int* rslot, int* cslot) {
    *rslot = ready_superset(j->d, j->slot, j->variant, j->groups, false);
    *cslot = j->rx_cache ? ready_superset(j->d, j->cslot, cache_index(j->variant), j->groups, true) : -1;
    return *rslot >= 0 && (!j->rx_cache || *cslot >= 0);
}

// A ready fixed slot without node programs and with every other feature of `index` (the nodes bit: 2 for a variant, 1
// for a prepass), -1 without: the warm-up compiles these at start-up (a few seconds each), so one is nearly always there.
static int ready_plain(GpuDevice* d, int index, bool cache) {
    int nodes = cache ? 1 : 2, want = index & ~nodes, best = -1, best_extra = 1 << 30;
    for (int s = 0; s < GPU_PIPE_SLOTS; s++) {
        if (slot_is_cache(d, s) != cache) continue;
        int v = slot_index(d, s);
        if ((v & nodes) || (v & want) != want) continue;
        if (tl_atomic_load(&d->pipe_state[s]) != PIPE_READY || !*slot_pipeline(d, s)) continue;
        int extra = 0;
        for (int b = v & ~want; b; b &= b - 1) extra++;
        if (extra < best_extra) {
            best = s;
            best_extra = extra;
        }
    }
    return best;
}

// The scene's materials simplified while their kernel compiles (the Rendered view and F12 show an image at once instead
// of "compiling"): a variant without node programs. TLENDER_NO_SIMPLIFIED=1 waits as before.
static bool ready_simplified(GpuRenderJob* j, int* rslot, int* cslot) {
    if (!(j->variant & 2) || getenv("TLENDER_NO_SIMPLIFIED")) return false;
    *rslot = ready_plain(j->d, j->variant, false);
    *cslot = j->rx_cache ? ready_plain(j->d, cache_index(j->variant), true) : -1;
    return *rslot >= 0 && (!j->rx_cache || *cslot >= 0);
}

// The samples made with the simplified kernel go: the job starts over with its own (as a restart with the same camera).
static void start_over(GpuRenderJob* j) {
    if (j->inflight) j->discard = true; // collected (and dropped) by the next step
    j->done = 0;
    j->batch = 1;
    j->cleared = j->finished = j->converged = false;
}

// The job's pipeline once the compile threads have it (async_pipelines). False while it is still compiling and no
// slot with more features is ready to render meanwhile (fallback: the job renders with that one and takes its own
// between two batches, once compiled).
static bool job_pipeline_poll(GpuRenderJob* j) {
    if (!j->pending && !j->fallback) return true;
    bool failed = false;
    if (device_pipeline_ready(j->d, j->slot, j->cslot, &failed)) {
        if (j->fallback) {
            j->pipeline = *slot_pipeline(j->d, j->slot);
            if (j->cslot >= 0) j->cache_pipeline = *slot_pipeline(j->d, j->cslot);
            j->fallback = false;
            if (j->simplified) start_over(j);
            j->simplified = false;
            return true;
        }
        j->pending = false;
        if (!create_pipeline(j, j->slot, j->cslot)) {
            j->cancelled = true;
            return false;
        }
        return true;
    }
    int rs = -1, cs = -1;
    if (failed) {
        // The driver could not compile the job's kernel (out of memory, a lost compile): a ready kernel with more
        // features renders the same image, for good; without one the job ends cancelled (the caller says so). Before,
        // the job was cancelled even with a generic kernel ready, and the Rendered viewport stayed on its last pass.
        if (j->fallback && !j->simplified) { // already rendering with one: keep it
            j->fallback = false;
            return true;
        }
        if (ready_fallback(j, &rs, &cs)) {
            if (j->fallback) { // was simplified: the samples so far go
                j->pipeline = *slot_pipeline(j->d, rs);
                if (cs >= 0) j->cache_pipeline = *slot_pipeline(j->d, cs);
                start_over(j);
            } else if (!create_pipeline(j, rs, cs)) {
                j->cancelled = true;
                return false;
            }
            j->pending = j->fallback = j->simplified = false;
            return true;
        }
        if (j->fallback) { // only the simplified materials can render: better than no image, for good
            j->fallback = false;
            return true;
        }
        j->cancelled = true;
        return false;
    }
    if (j->fallback && !j->simplified) return true;
    if (ready_fallback(j, &rs, &cs)) { // a kernel with more features: the same image
        if (j->fallback) { // was simplified: the samples so far go
            j->pipeline = *slot_pipeline(j->d, rs);
            if (cs >= 0) j->cache_pipeline = *slot_pipeline(j->d, cs);
            start_over(j);
        } else if (!create_pipeline(j, rs, cs)) {
            j->cancelled = true;
            return false;
        }
        j->pending = false;
        j->fallback = true;
        j->simplified = false;
        return true;
    }
    if (j->fallback) return true; // simplified, still
    if (!ready_simplified(j, &rs, &cs)) {
        if (!getenv("TLENDER_NO_SIMPLIFIED")) request_plain(j->d, j->variant, j->rx_cache);
        return false;
    }
    if (!create_pipeline(j, rs, cs)) {
        j->cancelled = true;
        return false;
    }
    j->pending = false;
    j->fallback = true;
    j->simplified = true;
    return true;
}

bool gpu_render_step(GpuRenderJob* j) {
    GpuDevice* d = j->d;
    if (j->inflight) {
        if (vkGetFenceStatus(d->device, j->fence) != VK_SUCCESS) return true; // still running
        if (retire_batch(j)) collect_batch(j);
    }
    if (!j->cancelled && !job_pipeline_poll(j) && !j->cancelled) return true; // the driver is still compiling
    // the simplified samples are never the image: with them all made, the job waits for its own kernel (start_over)
    if (!j->cancelled && j->done >= j->samples && j->fallback && j->simplified) return true;
    if (j->cancelled || j->done >= j->samples) {
        finish(j);
        return false;
    }
    int n = j->samples - j->done < j->batch ? j->samples - j->done : j->batch;
    // Render X: the adaptive check runs after every batch once the pixels may stop.
    bool check = j->rx_adaptive && j->done + n >= j->rx_min_samples;
    vkResetCommandBuffer(j->cmd, 0);
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(j->cmd, &bi);
    if (j->timestamps) {
        vkCmdResetQueryPool(j->cmd, j->timestamps, 0, 2);
        vkCmdWriteTimestamp(j->cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, j->timestamps, 0);
    }
    vkCmdBindPipeline(j->cmd, VK_PIPELINE_BIND_POINT_COMPUTE, j->pipeline);
    vkCmdBindDescriptorSets(j->cmd, VK_PIPELINE_BIND_POINT_COMPUTE, j->layout, 0, 1, &j->ds, 0, NULL);
    record_patch_updates(j); // lights and materials rewritten (gpu_render_patch), before the KernelData
    if (j->kd_dirty) { // new camera (gpu_render_restart); the barrier below makes it visible to the shader
        vkCmdUpdateBuffer(j->cmd, j->kf.buf, sizeof(float) * KD_OFFSET, sizeof j->kd, j->kd);
        j->kd_dirty = false;
    }
    bool prepass = false;
    if (!j->cleared) {
        vkCmdFillBuffer(j->cmd, j->accum.buf, 0, VK_WHOLE_SIZE, 0);
        vkCmdFillBuffer(j->cmd, j->aux.buf, 0, VK_WHOLE_SIZE, 0);
        if (j->guides_on) vkCmdFillBuffer(j->cmd, j->guides.buf, 0, VK_WHOLE_SIZE, 0);
        if (j->rx_adaptive) vkCmdFillBuffer(j->cmd, j->even.buf, 0, VK_WHOLE_SIZE, 0);
        if (j->rx_cache) vkCmdFillBuffer(j->cmd, j->cache.buf, 0, VK_WHOLE_SIZE, 0);
        j->cleared = true;
        j->rx_pass_next = j->rx_pass_done = 0;
    }
    // Render X: the prepass passes still to run come first; the samples start in the batch that runs the last ones.
    int passes = 0;
    if (j->rx_cache && j->rx_pass_next < j->rx_passes) {
        passes = j->rx_passes - j->rx_pass_next < j->rx_chunk ? j->rx_passes - j->rx_pass_next : j->rx_chunk;
        prepass = true;
    }
    bool render = !prepass || j->rx_pass_next + passes >= j->rx_passes;
    if (!render) {
        n = 0;
        check = false;
    }
    if (check) vkCmdFillBuffer(j->cmd, j->stats.buf, 0, VK_WHOLE_SIZE, 0);
    // The fills above and the previous batch (an earlier submission) wrote buffers the shader reads.
    VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
    mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(j->cmd, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    VkMemoryBarrier cb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER }; // between dispatches of this batch
    cb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    cb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    PtPush push = j->push;
    push.mode[2] = j->rx_adaptive;
    push.mode[3] = j->guides_on;
    if (prepass) { // Render X: irradiance cache, one iteration per dispatch (each one reads the previous ones)
        vkCmdBindPipeline(j->cmd, VK_PIPELINE_BIND_POINT_COMPUTE, j->cache_pipeline); // same layout: the set stays
        uint32_t bx = (uint32_t)((j->w + j->rx_stride - 1) / j->rx_stride), by = (uint32_t)((j->h + j->rx_stride - 1) / j->rx_stride);
        VkMemoryBarrier to_copy = { VK_STRUCTURE_TYPE_MEMORY_BARRIER }, from_copy = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
        to_copy.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        to_copy.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
        from_copy.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        from_copy.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        VkBufferCopy publish = { RX_CACHE_BYTES, 0, RX_CACHE_BYTES }; // table being built -> finished cache
        for (int it = j->rx_pass_next; it < j->rx_pass_next + passes; it++) {
            push.mode[1] = it;
            vkCmdPushConstants(j->cmd, j->layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof push, &push);
            vkCmdDispatch(j->cmd, (bx + 7) / 8, (by + 7) / 8, 1);
            vkCmdPipelineBarrier(j->cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &to_copy,
                                 0, NULL, 0, NULL);
            vkCmdCopyBuffer(j->cmd, j->cache.buf, j->cache.buf, 1, &publish);
            vkCmdPipelineBarrier(j->cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1,
                                 &from_copy, 0, NULL, 0, NULL);
        }
        j->rx_pass_next += passes;
        vkCmdBindPipeline(j->cmd, VK_PIPELINE_BIND_POINT_COMPUTE, j->pipeline);
    }
    if (render) {
        push.mode[0] = PT_MODE_RENDER;
        push.dims[2] = j->done;
        push.dims[3] = n;
        vkCmdPushConstants(j->cmd, j->layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof push, &push);
        vkCmdDispatch(j->cmd, (uint32_t)(j->w + 7) / 8, (uint32_t)(j->h + 7) / 8, 1);
    }
    if (check) {
        vkCmdPipelineBarrier(j->cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &cb, 0,
                             NULL, 0, NULL);
        push.mode[0] = PT_MODE_ADAPTIVE;
        vkCmdPushConstants(j->cmd, j->layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof push, &push);
        vkCmdDispatch(j->cmd, (uint32_t)(j->w + 7) / 8, (uint32_t)(j->h + 7) / 8, 1);
        VkMemoryBarrier hb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER }; // the count is read by the host
        hb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        hb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(j->cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &hb, 0, NULL, 0,
                             NULL);
    }
    if (j->timestamps) vkCmdWriteTimestamp(j->cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, j->timestamps, 1);
    vkEndCommandBuffer(j->cmd);
    vkResetFences(d->device, 1, &j->fence);
    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
    si.commandBufferCount = 1;
    si.pCommandBuffers = &j->cmd;
    if (vkQueueSubmit(d->queue, 1, &si, j->fence) != VK_SUCCESS) {
        j->cancelled = true;
        finish(j);
        return false;
    }
    j->inflight = true;
    j->inflight_samples = n;
    j->inflight_passes = passes;
    j->check_inflight = check;
    j->t_submit = tl_time_seconds();
    return true;
}

bool gpu_render_collect(GpuRenderJob* j) {
    if (j->inflight) {
        if (vkGetFenceStatus(j->d->device, j->fence) != VK_SUCCESS) return false;
        if (retire_batch(j)) collect_batch(j);
        if (j->cancelled || j->done >= j->samples) finish(j);
    }
    return true;
}

void gpu_render_wait(GpuRenderJob* j) {
    for (;;) {
        if (j->inflight) vkWaitForFences(j->d->device, 1, &j->fence, VK_TRUE, UINT64_MAX);
        if (j->pending && !j->cancelled) {
            device_pipeline(j->d, j->slot, j->cslot);
            job_pipeline_poll(j);
        }
        if (!gpu_render_step(j)) return;
    }
}

void gpu_render_cancel(GpuRenderJob* j) {
    if (j) j->cancelled = true;
}

void gpu_render_get_status(GpuRenderJob* j, RenderStatus* st) {
    memset(st, 0, sizeof *st);
    if (!j) return;
    st->finished = j->finished;
    st->cancelled = j->cancelled;
    st->width = j->w;
    st->height = j->h;
    st->samples_done = j->done;
    st->samples_total = j->samples;
    st->threads = 0; // GPU
    st->triangles = j->ntris;
    st->elapsed = (j->finished ? j->t_end : tl_time_seconds()) - j->t_start;
    st->compiling = j->pending && !j->cancelled;
    st->fallback = j->fallback && !j->cancelled;
    st->simplified = j->simplified && !j->cancelled;
    if ((j->pending || j->simplified) && !j->cancelled) { // the job's own kernel: what the image waits for
        GpuDevice* d = j->d;
        double x = d->pipe_weight[j->slot] > 0.0f ? d->pipe_weight[j->slot] : gpu_device_pipeline_expected_seconds(d, j->slot);
        int s = tl_atomic_load(&d->pipe_state[j->slot]);
        double e = s == PIPE_BUSY && d->pipe_t0[j->slot] > 0.0 ? tl_time_seconds() - d->pipe_t0[j->slot] : 0.0;
        double left = s == PIPE_READY ? 0.0 : (x > e ? x - e : 0.25 * e + 0.5);
        st->kernel_fraction = e + left > 0.0 ? (float)(e / (e + left)) : 0.0f;
        st->kernel_left = (float)left;
    }
    if (j->rx_cache && j->rx_passes > 0) {
        st->prepass_total = j->rx_passes;
        st->prepass_done = j->cleared ? j->rx_pass_done : 0;
        st->prepass_fraction = (float)st->prepass_done / (float)j->rx_passes;
    }
}

static void read_images(GpuRenderJob* j, float* color, float* albedo, float* normal, float* vec4, float* alpha) {
    GpuDevice* d = j->d;
    if (j->inflight) {
        vkWaitForFences(d->device, 1, &j->fence, VK_TRUE, UINT64_MAX);
        if (retire_batch(j)) collect_batch(j);
        if (j->cancelled || j->done >= j->samples) finish(j);
    }
    size_t px = (size_t)j->w * j->h;
    if (!j->cleared || j->done == 0) {
        if (color) memset(color, 0, px * 12);
        if (albedo) memset(albedo, 0, px * 12);
        if (normal) memset(normal, 0, px * 12);
        if (vec4) memset(vec4, 0, px * 16);
        if (alpha) for (size_t i = 0; i < px; i++) alpha[i] = 1.0f;
        return;
    }
    VkCommandBuffer cmd = begin_once(d);
    VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
    mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, NULL, 0,
                         NULL);
    VkBufferCopy c1 = { 0, 0, px * 16 }, c2 = { 0, px * 16, px * 48 };
    vkCmdCopyBuffer(cmd, j->accum.buf, j->readback.buf, 1, &c1);
    if (albedo || normal || vec4 || alpha) vkCmdCopyBuffer(cmd, j->aux.buf, j->readback.buf, 1, &c2);
    mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    end_once(d, cmd);

    float* m = NULL;
    if (vkMapMemory(d->device, j->readback.mem, 0, VK_WHOLE_SIZE, 0, (void**)&m) != VK_SUCCESS) return;
    const float* acc = m;
    const float* aux = m + px * 4;
    for (size_t i = 0; i < px; i++) {
        float count = acc[i * 4 + 3];
        float inv = count > 0.0f ? 1.0f / count : 0.0f;
        for (int k = 0; k < 3; k++) {
            if (color) color[i * 3 + k] = acc[i * 4 + k] * inv;
            if (albedo) albedo[i * 3 + k] = aux[i * 8 + k] * inv;
            if (normal) normal[i * 3 + k] = aux[i * 8 + 4 + k] * inv;
        }
        if (vec4) render_vectors_from_motion(aux[i * 8 + 3] * inv, aux[i * 8 + 7] * inv, j->vector_frames, vec4 + i * 4);
        if (alpha) alpha[i] = count > 0.0f ? aux[px * 8 + i * 4] * inv : 1.0f; // after the guides (pt.comp)
    }
    vkUnmapMemory(d->device, j->readback.mem);
}


int gpu_render_channel_count(const GpuRenderJob* j) { return j ? j->nlg : 0; }
int gpu_render_volume_channel(const GpuRenderJob* j) { return j && j->nlg > 0 ? kd_get_int(j->kd, KD_AOV_VOLUME) : -1; }

void gpu_render_channel_map(const GpuRenderJob* j, LightAovMap* out) {
    if (j) *out = j->aov;
    else memset(out, 0, sizeof *out);
}

void gpu_render_read_channels(GpuRenderJob* j, float* out) {
    if (!j || j->nlg <= 0) return;
    GpuDevice* d = j->d;
    if (j->inflight) {
        vkWaitForFences(d->device, 1, &j->fence, VK_TRUE, UINT64_MAX);
        if (retire_batch(j)) collect_batch(j);
        if (j->cancelled || j->done >= j->samples) finish(j);
    }
    size_t px = (size_t)j->w * j->h;
    if (!j->cleared || j->done == 0) {
        memset(out, 0, px * 12 * (size_t)j->nlg);
        return;
    }
    VkCommandBuffer cmd = begin_once(d);
    VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
    mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, NULL, 0,
                         NULL);
    VkBufferCopy c1 = { 0, 0, px * 16 * (size_t)(1 + j->nlg) };
    vkCmdCopyBuffer(cmd, j->accum.buf, j->readback.buf, 1, &c1);
    mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    end_once(d, cmd);
    float* m = NULL;
    if (vkMapMemory(d->device, j->readback.mem, 0, VK_WHOLE_SIZE, 0, (void**)&m) != VK_SUCCESS) return;
    for (int c = 0; c < j->nlg; c++) {
        const float* ch = m + (size_t)(1 + c) * px * 4;
        float* o = out + (size_t)c * px * 3;
        for (size_t i = 0; i < px; i++) {
            float count = m[i * 4 + 3];
            float inv = count > 0.0f ? 1.0f / count : 0.0f;
            for (int k = 0; k < 3; k++) o[i * 3 + k] = ch[i * 4 + k] * inv;
        }
    }
    vkUnmapMemory(d->device, j->readback.mem);
}
void gpu_render_read(GpuRenderJob* j, float* color, float* albedo, float* normal) { read_images(j, color, albedo, normal, NULL, NULL); }

void gpu_render_read_alpha(GpuRenderJob* j, float* alpha) { read_images(j, NULL, NULL, NULL, NULL, alpha); }

void gpu_render_read_vectors(GpuRenderJob* j, float* vec4) { read_images(j, NULL, NULL, NULL, vec4, NULL); }

GpuRenderJob* gpu_render_replace(GpuRenderJob** slot, GpuDevice* d, const Scene* s, const RenderCamera* cam, int samples,
                                 char* err, size_t err_cap) {
    GpuRenderJob* old = *slot;
    *slot = NULL; // first: the UI drawn from inside the build (busy_pump) reads it
    gpu_render_free(old);
    *slot = gpu_render_create(d, s, cam, samples, err, err_cap);
    return *slot;
}

void gpu_render_free(GpuRenderJob* j) {
    if (!j) return;
    GpuDevice* d = j->d;
    if (j->inflight) vkWaitForFences(d->device, 1, &j->fence, VK_TRUE, UINT64_MAX);
    if (j->fence) vkDestroyFence(d->device, j->fence, NULL);
    if (j->timestamps) vkDestroyQueryPool(d->device, j->timestamps, NULL);
    if (j->cmd) vkFreeCommandBuffers(d->device, d->pool, 1, &j->cmd);
    if (j->dpool) vkDestroyDescriptorPool(d->device, j->dpool, NULL);
    if (j->tlas) d->destroy_as(d->device, j->tlas, NULL);
    if (j->blas) d->destroy_as(d->device, j->blas, NULL);
    if (j->sblas) d->destroy_as(d->device, j->sblas, NULL);
    gbuf_destroy(d, &j->sblas_buf);
    for (int s = 0; s < j->nmblas; s++) {
        if (j->mblas[s]) d->destroy_as(d->device, j->mblas[s], NULL);
        gbuf_destroy(d, &j->mblas_buf[s]);
    }
    for (int s = 0; s < j->noblas; s++) {
        if (j->oblas[s]) d->destroy_as(d->device, j->oblas[s], NULL);
        gbuf_destroy(d, &j->oblas_buf[s]);
    }
    if (j->otlas) d->destroy_as(d->device, j->otlas, NULL);
    if (j->rblas) d->destroy_as(d->device, j->rblas, NULL);
    gbuf_destroy(d, &j->otlas_buf);
    gbuf_destroy(d, &j->rblas_buf);
    render_patch_free(j->patch);
    gbuf_destroy(d, &j->guides);
    if (j->stats_map) vkUnmapMemory(d->device, j->stats.mem);
    GBuf* bufs[12] = { &j->blas_buf, &j->tlas_buf, &j->kf, &j->verts, &j->attr, &j->accum, &j->aux, &j->readback, &j->tex,
                       &j->even, &j->cache, &j->stats };
    for (int i = 0; i < 12; i++) gbuf_destroy(d, bufs[i]);
    free(j);
}

void gpu_render_set_batch_target(GpuRenderJob* j, double seconds) {
    if (j && seconds > 0.0) j->batch_target = seconds;
}

// Tests: compiles a path tracer module read from a SPIR-V file with the given specialization constants (lamps, Render X,
// smooth, spheres, hair) and no pipeline cache; the seconds it took, < 0 on failure.
double gpu_device_compile_spirv_file(GpuDevice* d, const char* path, const int consts[6], bool fast) {
    FILE* f = tl_fopen(path, "rb");
    if (!f || !ensure_layout(d)) {
        if (f) fclose(f);
        return -1.0;
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint32_t* code = malloc((size_t)n + 4);
    bool ok = code && fread(code, 1, (size_t)n, f) == (size_t)n;
    fclose(f);
    double t0 = tl_time_seconds();
    VkPipeline p = VK_NULL_HANDLE;
    VkPipelineCache keep = d->pcache;
    d->pcache = VK_NULL_HANDLE;
    ok = ok && make_pipeline(d, code, (size_t)n, consts[0], consts[1], consts[2], consts[3], consts[4], (unsigned)consts[5], 0, 0, fast, &p);
    d->pcache = keep;
    double dt = tl_time_seconds() - t0;
    if (p) vkDestroyPipeline(d->device, p, NULL);
    free(code);
    return ok ? dt : -1.0;
}

// --- DLSS Ray Reconstruction (dlss_view.c) ------------------------------------------------

bool gpu_render_set_guides(GpuRenderJob* j, bool on) {
    if (!j) return false;
    if (!on) {
        j->guides_on = false;
        return true;
    }
    GpuDevice* d = j->d;
    VkDeviceSize need = (VkDeviceSize)j->max_px * 64;
    if (j->guides.size < need) {
        if (j->inflight) vkWaitForFences(d->device, 1, &j->fence, VK_TRUE, UINT64_MAX); // the batch reads the old one
        if (j->inflight && retire_batch(j)) collect_batch(j);
        gbuf_destroy(d, &j->guides);
        VkBufferUsageFlags rw = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        if (!gbuf_create(d, &j->guides, need, rw, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) &&
            !gbuf_create(d, &j->guides, 16, rw, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
            return false;
        if (j->ds) {
            VkDescriptorBufferInfo bi = { j->guides.buf, 0, VK_WHOLE_SIZE };
            VkWriteDescriptorSet w = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
            w.dstSet = j->ds;
            w.dstBinding = 11;
            w.descriptorCount = 1;
            w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            w.pBufferInfo = &bi;
            vkUpdateDescriptorSets(d->device, 1, &w, 0, NULL);
        }
        if (j->guides.size < need) return false;
    }
    if (!j->guides_on) {
        j->guides_on = true;
        if (j->cleared) { // the samples so far have no guides: start over
            if (j->inflight) j->discard = true;
            j->done = 0;
            j->batch = 1;
            j->cleared = j->cancelled = j->finished = j->converged = false;
            j->t_start = tl_time_seconds();
        }
    }
    return true;
}

bool gpu_render_buffers(const GpuRenderJob* j, GpuRenderBuffers* out) {
    memset(out, 0, sizeof *out);
    if (!j || !j->cleared || j->done == 0 || j->inflight) return false;
    out->accum = j->accum.buf;
    out->aux = j->aux.buf;
    out->guides = j->guides_on ? j->guides.buf : VK_NULL_HANDLE;
    out->width = j->w;
    out->height = j->h;
    out->samples = j->done;
    return true;
}

// --- Incremental updates and resizing (the Rendered viewport) ------------------------------------------------------------

// The batch in flight finished (waiting for it): what it rendered is of the old scene or size, the restart drops it.
static void wait_inflight(GpuRenderJob* j) {
    if (!j->inflight) return;
    vkWaitForFences(j->d->device, 1, &j->fence, VK_TRUE, UINT64_MAX);
    j->inflight = false;
    j->discard = false;
    j->check_inflight = false;
}

bool gpu_render_patch(GpuRenderJob* j, const Scene* s, unsigned what) {
    if (!j || !j->patch) return false;
    RenderPatch* p = j->patch;
    double t0 = tl_time_seconds();
    if (!render_patch_apply(s, p, what)) { // a new build: the copy is of no use any more
        render_patch_free(p);
        j->patch = NULL;
        return false;
    }
    // The parts go up with the job's next batch (record_patch_updates): the copy lives in the command buffer, nothing here
    // waits for the GPU (an upload of its own waited for the queue: 2-140 ms on a busy GPU, the whole patch took 0.04 ms)
    if (p->dirty_hi > p->dirty_lo) {
        if (p->dirty_lo < j->kfu_lo) j->kfu_lo = p->dirty_lo;
        if (p->dirty_hi > j->kfu_hi) j->kfu_hi = p->dirty_hi;
    }
    j->kfu_tail = j->kfu_tail || p->tail_dirty;
    j->kfu_rain = j->kfu_rain || p->rain_dirty;
    if (getenv("TLENDER_PATCH_PROFILE"))
        printf("[patch] 0x%x: %u floats + %u, %.3f ms\n", what, p->dirty_hi > p->dirty_lo ? p->dirty_hi - p->dirty_lo : 0,
               p->tail_dirty ? p->tail_n : 0, (tl_time_seconds() - t0) * 1000.0);
    // the KernelData the batches upload (gpu_render_restart packs the camera into it: the caller restarts the job)
    memcpy(j->kd, p->head + KD_OFFSET, sizeof j->kd);
    j->kd_dirty = true;
    j->nlg = kd_get_int(j->kd, KD_LG_COUNT);
    return true;
}

// Records the patched parts of kfloats (gpu_render_patch) into the batch about to be submitted, before the KernelData
// (the camera of gpu_render_restart wins over the build's in the KD block), after the earlier batches stop reading them.
static void record_patch_updates(GpuRenderJob* j) {
    RenderPatch* p = j->patch;
    if (!p || (j->kfu_hi <= j->kfu_lo && !j->kfu_tail && !j->kfu_rain)) return;
    VkMemoryBarrier war = { VK_STRUCTURE_TYPE_MEMORY_BARRIER }; // the previous batches' reads before these writes
    war.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
    war.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(j->cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &war, 0, NULL, 0,
                         NULL);
    for (int part = 0; part < 3; part++) { // the head, the IES tables, the rain's header
        const float* src = part == 0 ? p->head + j->kfu_lo : part == 1 ? p->tail : p->rain_hdr;
        size_t off = sizeof(float) * (part == 0 ? j->kfu_lo : part == 1 ? p->tail_off : p->rain_off);
        size_t size = part == 0   ? (j->kfu_hi > j->kfu_lo ? sizeof(float) * (j->kfu_hi - j->kfu_lo) : 0)
                      : part == 1 ? (j->kfu_tail ? sizeof(float) * p->tail_n : 0)
                                  : (j->kfu_rain ? sizeof p->rain_hdr : 0);
        for (size_t at = 0; at < size; at += 65536) { // vkCmdUpdateBuffer takes 64 KB at most
            size_t n = size - at < 65536 ? size - at : 65536;
            vkCmdUpdateBuffer(j->cmd, j->kf.buf, off + at, n, (const char*)src + at);
        }
    }
    j->kfu_lo = 0xffffffffu;
    j->kfu_hi = 0;
    j->kfu_tail = j->kfu_rain = false;
}

bool gpu_render_patchable(const GpuRenderJob* j) { return j && j->patch; }

bool gpu_render_resize(GpuRenderJob* j, int w, int h) {
    if (!j || w < 1 || h < 1) return false;
    size_t px = (size_t)w * h;
    if (px <= j->max_px) return true;
    GpuDevice* d = j->d;
    // The buffers are read by the batch in flight and by passes other code submitted on the queue (dlss_view.c)
    wait_inflight(j);
    vkQueueWaitIdle(d->queue);
    px += px / 4; // room for a few more resizes (dragging an area's border grows it a little every frame)
    VkMemoryPropertyFlags local = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    VkBufferUsageFlags rw = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    VkMemoryPropertyFlags host = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    gbuf_destroy(d, &j->accum);
    gbuf_destroy(d, &j->aux);
    gbuf_destroy(d, &j->readback);
    if (j->rx_adaptive) gbuf_destroy(d, &j->even);
    bool guides = j->guides.size > 16;
    if (guides) gbuf_destroy(d, &j->guides);
    bool ok = gbuf_create(d, &j->accum, px * 16 * (size_t)(1 + j->nlg), rw, local, local) &&
              gbuf_create(d, &j->aux, px * 48, rw, local, local) &&
              gbuf_create(d, &j->readback, px * (j->nlg > 3 ? 16 * (size_t)(1 + j->nlg) : 64),
                          VK_BUFFER_USAGE_TRANSFER_DST_BIT, host | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, host) &&
              (!j->rx_adaptive || gbuf_create(d, &j->even, px * 16, rw, local, local)) &&
              (!guides || gbuf_create(d, &j->guides, px * 64, rw, local, local));
    if (!ok) {
        j->cancelled = true;
        j->max_px = 0;
        return false;
    }
    j->max_px = px;
    j->cleared = false;
    if (j->ds) { // the set points at the new buffers (bindings 4, 5, 7 and 11)
        GBuf* bufs[4] = { &j->accum, &j->aux, &j->even, &j->guides };
        const uint32_t binding[4] = { 4, 5, 7, 11 };
        VkDescriptorBufferInfo bi[4];
        VkWriteDescriptorSet wr[4];
        memset(wr, 0, sizeof wr);
        for (int i = 0; i < 4; i++) {
            bi[i] = (VkDescriptorBufferInfo){ bufs[i]->buf, 0, VK_WHOLE_SIZE };
            wr[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            wr[i].dstSet = j->ds;
            wr[i].dstBinding = binding[i];
            wr[i].descriptorCount = 1;
            wr[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            wr[i].pBufferInfo = &bi[i];
        }
        vkUpdateDescriptorSets(d->device, 4, wr, 0, NULL);
    }
    return true;
}

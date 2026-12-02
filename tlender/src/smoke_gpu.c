// The gas solver on the GPU (smoke_gpu.h): images, descriptor sets, the passes of a step and the readback.
#include "smoke_gpu.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kernel/particle_kernel.h" // PKS_HEADER / PKS_WEIGHTS: the system buffer the force fields read
#include "platform.h"
#include "sim.h"
#include "smoke_internal.h"
#include "volume_grid.h"

static const uint32_t smoke16_spv[] =
#include "smoke16.comp.inc"
    ;
static const uint32_t smoke32_spv[] =
#include "smoke32.comp.inc"
    ;

enum {
    M_ADV_SCAL1 = 0, M_ADV_SCAL2, M_ADV_VEL1, M_ADV_VEL2, M_SOURCES, M_EMIT_VEL, M_CURL, M_CELL_FORCE, M_FACE_FORCE, M_RHS,
    M_SMOOTH, M_RESTRICT, M_PROLONG, M_COARSE, M_GRADIENT, M_FLAGS_DOWN, M_PACK, M_COPY, M_DIVERGENCE, M_CLEAR, M_TARGET, M_COUNT
};

// smoke.comp's P_* (params per substep)
enum {
    P_H = 0, P_DT = 1, P_TIME = 2, P_LO = 3, P_BOX_LO = 6, P_GRAV = 9, P_WIND = 12, P_TO_WORLD = 15, P_W2D = 27, P_D2W = 36,
    P_BUOY_HEAT = 45, P_BUOY_DENS, P_GRAV_SCALE, P_IGNITION, P_BURN, P_HEAT, P_FLAME_GAIN, P_SMOKE_GAIN, P_EXPANSION,
    P_E_SMOKE, P_E_TEMP, P_E_FLAME, P_E_FUEL, P_VORT, P_NOISE, P_NOISE_SCALE, P_NOISE_SPEED, P_NOISE_OCT, P_NOISE_MASK,
    P_DAMP, P_MACCORMACK, P_FIELDS, P_THRESHOLD, P_SDF, P_TGT, P_TGT_STICK, P_DIST, P_DIST_SCALE, P_DIST_FRONT, P_SHRED, P_COUNT
};
#define MAX_SUBSTEPS 32
#define EM_STRIDE 36
#define MG_LEVELS 8
#define COARSE_MAX 2048
#define COARSE_SWEEPS 40
#define OUT_BRICKS 16
#define SET0_BINDINGS 24
#define SET1_BINDINGS 6
#define THRESHOLD 1e-4f

typedef struct GBuf {
    VkBuffer buf;
    VkDeviceMemory mem;
    VkDeviceSize size;
    void* map;
} GBuf;

typedef struct GImg {
    VkImage img;
    VkDeviceMemory mem;
    VkImageView view;
    int w, h, d;
    VkFormat fmt;
    bool pooled;           // its memory is a part of an arena (not freed with it)
    VkMemoryRequirements req; // while unbound (alloc_images)
} GImg;

typedef struct GArena {
    VkDeviceMemory mem;
    VkDeviceSize size;
    uint32_t type;
} GArena;

struct SmokeGpu {
    VkPhysicalDevice gpu;
    VkDevice device;
    VkQueue queue;
    uint32_t family;
    VkPhysicalDeviceMemoryProperties mem;
    float ts_period;
    bool timestamps;
    VkDescriptorSetLayout dsl0, dsl1;
    VkPipelineLayout layout;
    VkPipeline pipe[2][M_COUNT]; // [vel32][mode]
    VkSampler lin_edge, lin_border;
    VkCommandPool pool;
    // dummy images for unused bindings (resize sources outside a resize)
    GImg dummy_vel[2], dummy_scal, dummy_r32;
    GBuf sdf_none;         // an empty set of GPU colliders (S2) for the grids without one
    bool dummies_ready;
};

typedef struct Level {
    int n[3];
    GImg q, b, f;
} Level;

struct SmokeGpuGrid {
    int vres[3];
    float h;
    vec3 lo;
    bool vel32;
    int box_lo[3], n[3];
    bool alloc;            // images exist for n
    GImg vel[3], scal[3];  // [0], [1]: the ping-pong pair, [2]: F (MacCormack's forward pass, scratch)
    GImg curl, aux, svel;
    Level lv[MG_LEVELS];
    int levels;
    int vpar, spar;        // which of vel[0..1] / scal[0..1] is A
    VkDescriptorPool dpool;
    VkDescriptorSet set0[4]; // (vpar << 1) | spar
    VkDescriptorSet set1[MG_LEVELS];
    GBuf params, emitters, world, sys, out, read;
    GBuf outd;             // device-local: the pack writes here, a copy brings what is used to `out`
    GBuf em_dev;           // device-local copy of `emitters` (the shaders read it): the weights copied only when a data_key changes
    uint64_t em_key;       // the weights in em_dev (0: none)
    VkDeviceSize em_header_bytes, em_data_bytes; // this frame: always copied / copied when the key changed (0: kept)
    int out_cap;           // bricks the out buffer holds
    VkCommandBuffer cmd;
    VkFence fence;
    VkQueryPool qpool;
    bool pending;
    bool ready;            // a frame has been submitted (display)
    bool layouts_ready;    // images in GENERAL
    uint64_t serial;
    double last_ms;
    bool has_solids;       // a collider this frame: the multigrid reads the solid flags
    VkBuffer sdf_buf;      // S2: this frame's GPU colliders (sdf_gpu.h's set), VK_NULL_HANDLE: none
    bool copied_all;       // the frame's copy brought the bricks' data too (no second submission in collect)
    // old images of a resize, freed after the frame that copied them
    GImg old_vel, old_scal, old_q;
    GArena arena[2];       // the images of the box are bound in arena[arena_cur] (session S3)
    int arena_cur;
    bool has_old;
};

static SmokeGpu* g_default;
static SmokeGpu* (*g_factory)(void* user);
static void* g_factory_user;
void smoke_gpu_set_default(SmokeGpu* s) { g_default = s; }
void smoke_gpu_set_default_factory(SmokeGpu* (*make)(void* user), void* user) {
    g_factory = make;
    g_factory_user = user;
}
SmokeGpu* smoke_gpu_default(void) {
    if (!g_default && g_factory) {
        SmokeGpu* (*make)(void*) = g_factory;
        g_factory = NULL; // once: a failure leaves the CPU solver
        g_default = make(g_factory_user);
    }
    return g_default;
}

// --- Memory -------------------------------------------------------------------------------------------------------------

static uint32_t find_mem(const SmokeGpu* s, uint32_t bits, VkMemoryPropertyFlags props) {
    for (uint32_t i = 0; i < s->mem.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (s->mem.memoryTypes[i].propertyFlags & props) == props) return i;
    return UINT32_MAX;
}

static bool buf_create(SmokeGpu* s, GBuf* b, VkDeviceSize size, bool host, VkBufferUsageFlags usage) {
    memset(b, 0, sizeof *b);
    if (size < 64) size = 64;
    VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    bi.size = size;
    bi.usage = usage;
    if (vkCreateBuffer(s->device, &bi, NULL, &b->buf) != VK_SUCCESS) return false;
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(s->device, b->buf, &req);
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    ai.allocationSize = req.size;
    VkMemoryPropertyFlags want = host ? VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
                                      : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    ai.memoryTypeIndex = UINT32_MAX;
    if (host) ai.memoryTypeIndex = find_mem(s, req.memoryTypeBits, want | VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
    if (ai.memoryTypeIndex == UINT32_MAX) ai.memoryTypeIndex = find_mem(s, req.memoryTypeBits, want);
    if (ai.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(s->device, &ai, NULL, &b->mem) != VK_SUCCESS) {
        vkDestroyBuffer(s->device, b->buf, NULL);
        memset(b, 0, sizeof *b);
        return false;
    }
    vkBindBufferMemory(s->device, b->buf, b->mem, 0);
    if (host && vkMapMemory(s->device, b->mem, 0, VK_WHOLE_SIZE, 0, &b->map) != VK_SUCCESS) {
        vkFreeMemory(s->device, b->mem, NULL);
        vkDestroyBuffer(s->device, b->buf, NULL);
        memset(b, 0, sizeof *b);
        return false;
    }
    b->size = size;
    return true;
}

static void buf_destroy(SmokeGpu* s, GBuf* b) {
    if (b->map) vkUnmapMemory(s->device, b->mem);
    if (b->buf) vkDestroyBuffer(s->device, b->buf, NULL);
    if (b->mem) vkFreeMemory(s->device, b->mem, NULL);
    memset(b, 0, sizeof *b);
}

static bool buf_fit(SmokeGpu* s, GBuf* b, VkDeviceSize size) {
    if (b->buf && b->size >= size) return true;
    buf_destroy(s, b);
    return buf_create(s, b, size + size / 4, true, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
}

// A host buffer that is copied from (the staging of a device-local one).
static bool buf_fit_src(SmokeGpu* s, GBuf* b, VkDeviceSize size) {
    if (b->buf && b->size >= size) return true;
    buf_destroy(s, b);
    return buf_create(s, b, size + size / 4, true, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
}

static bool img_create(SmokeGpu* s, GImg* im, int w, int h, int d, VkFormat fmt) {
    memset(im, 0, sizeof *im);
    VkImageCreateInfo ci = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    ci.imageType = VK_IMAGE_TYPE_3D;
    ci.format = fmt;
    ci.extent = (VkExtent3D){ (uint32_t)w, (uint32_t)h, (uint32_t)d };
    ci.mipLevels = 1;
    ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
               VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(s->device, &ci, NULL, &im->img) != VK_SUCCESS) return false;
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(s->device, im->img, &req);
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = find_mem(s, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (ai.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(s->device, &ai, NULL, &im->mem) != VK_SUCCESS) {
        vkDestroyImage(s->device, im->img, NULL);
        memset(im, 0, sizeof *im);
        return false;
    }
    vkBindImageMemory(s->device, im->img, im->mem, 0);
    VkImageViewCreateInfo vi = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    vi.image = im->img;
    vi.viewType = VK_IMAGE_VIEW_TYPE_3D;
    vi.format = fmt;
    vi.subresourceRange = (VkImageSubresourceRange){ VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    if (vkCreateImageView(s->device, &vi, NULL, &im->view) != VK_SUCCESS) {
        vkFreeMemory(s->device, im->mem, NULL);
        vkDestroyImage(s->device, im->img, NULL);
        memset(im, 0, sizeof *im);
        return false;
    }
    im->w = w, im->h = h, im->d = d;
    im->fmt = fmt;
    return true;
}

static void img_destroy(SmokeGpu* s, GImg* im) {
    if (im->view) vkDestroyImageView(s->device, im->view, NULL);
    if (im->img) vkDestroyImage(s->device, im->img, NULL);
    if (im->mem && !im->pooled) vkFreeMemory(s->device, im->mem, NULL);
    memset(im, 0, sizeof *im);
}

// --- Image arenas (session S3) ---------------------------------------------------------------------------------------------
// A growing domain reallocates its ~30 images every few frames; vkAllocateMemory / vkFreeMemory took 30 ms to 5 s each time
// on a busy GPU (measured in the house scene). The images of a box are bound into one arena instead, and a grid keeps two:
// a resize builds the new images in the arena the old ones are not in (the copy reads the old ones), and the memory is
// only allocated again when a box needs more than an arena has (with room to grow).

static void arena_free(SmokeGpu* s, GArena* a) {
    if (a->mem) vkFreeMemory(s->device, a->mem, NULL);
    memset(a, 0, sizeof *a);
}

// Creates the image without memory (its requirements in im->req).
static bool img_create_unbound(SmokeGpu* s, GImg* im, int w, int h, int d, VkFormat fmt) {
    memset(im, 0, sizeof *im);
    VkImageCreateInfo ci = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    ci.imageType = VK_IMAGE_TYPE_3D;
    ci.format = fmt;
    ci.extent = (VkExtent3D){ (uint32_t)w, (uint32_t)h, (uint32_t)d };
    ci.mipLevels = 1;
    ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
               VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(s->device, &ci, NULL, &im->img) != VK_SUCCESS) return false;
    vkGetImageMemoryRequirements(s->device, im->img, &im->req);
    im->w = w, im->h = h, im->d = d;
    im->fmt = fmt;
    return true;
}

static bool img_bind(SmokeGpu* s, GImg* im, VkDeviceMemory mem, VkDeviceSize offset) {
    if (vkBindImageMemory(s->device, im->img, mem, offset) != VK_SUCCESS) return false;
    im->mem = mem;
    im->pooled = true;
    VkImageViewCreateInfo vi = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    vi.image = im->img;
    vi.viewType = VK_IMAGE_VIEW_TYPE_3D;
    vi.format = im->fmt;
    vi.subresourceRange = (VkImageSubresourceRange){ VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    return vkCreateImageView(s->device, &vi, NULL, &im->view) == VK_SUCCESS;
}

// Binds the images (created unbound) into the arena, growing it first when they don't fit (nothing may live in it then).
// cap: what the images of the whole domain would take (the arena grows at least to twice its size, up to that).
static bool arena_bind(SmokeGpu* s, GArena* a, GImg** ims, int count, VkDeviceSize cap) {
    VkDeviceSize total = 0;
    uint32_t bits = 0xffffffffu;
    for (int i = 0; i < count; i++) {
        VkDeviceSize al = ims[i]->req.alignment ? ims[i]->req.alignment : 1;
        total = (total + al - 1) / al * al + ims[i]->req.size;
        bits &= ims[i]->req.memoryTypeBits;
    }
    uint32_t type = find_mem(s, bits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (type == UINT32_MAX) return false;
    if (!a->mem || a->size < total || a->type != type) {
        VkDeviceSize prev = a->size;
        arena_free(s, a);
        VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
        ai.allocationSize = total + total / 4;
        if (prev * 2 > ai.allocationSize) ai.allocationSize = prev * 2 < cap ? prev * 2 : (cap > ai.allocationSize ? cap : ai.allocationSize);
        ai.memoryTypeIndex = type;
        if (vkAllocateMemory(s->device, &ai, NULL, &a->mem) != VK_SUCCESS) {
            ai.allocationSize = total; // no room for the slack
            if (vkAllocateMemory(s->device, &ai, NULL, &a->mem) != VK_SUCCESS) {
                a->mem = VK_NULL_HANDLE;
                return false;
            }
        }
        a->size = ai.allocationSize;
        a->type = type;
    }
    VkDeviceSize off = 0;
    for (int i = 0; i < count; i++) {
        VkDeviceSize al = ims[i]->req.alignment ? ims[i]->req.alignment : 1;
        off = (off + al - 1) / al * al;
        if (!img_bind(s, ims[i], a->mem, off)) return false;
        off += ims[i]->req.size;
    }
    return true;
}

static size_t img_bytes(const GImg* im) {
    size_t px = im->fmt == VK_FORMAT_R32G32B32A32_SFLOAT ? 16 : im->fmt == VK_FORMAT_R16G16B16A16_SFLOAT ? 8 : 4;
    return (size_t)im->w * im->h * im->d * px;
}

// --- Device ---------------------------------------------------------------------------------------------------------------

static bool make_pipelines(SmokeGpu* s, int v32, char* err, int cap) {
    VkShaderModuleCreateInfo si = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    si.codeSize = v32 ? sizeof smoke32_spv : sizeof smoke16_spv;
    si.pCode = v32 ? smoke32_spv : smoke16_spv;
    VkShaderModule mod;
    if (vkCreateShaderModule(s->device, &si, NULL, &mod) != VK_SUCCESS) {
        snprintf(err, (size_t)cap, "smoke: shader module");
        return false;
    }
    VkResult r = VK_SUCCESS;
    for (int m = 0; m < M_COUNT && r == VK_SUCCESS; m++) {
        int vals[4] = { m, 8, 8, 4 };
        if (m == M_PACK || m == M_COARSE) vals[3] = 8;
        VkSpecializationMapEntry me[4] = { { 0, 0, 4 }, { 1, 4, 4 }, { 2, 8, 4 }, { 3, 12, 4 } };
        VkSpecializationInfo spec = { 4, me, sizeof vals, vals };
        VkComputePipelineCreateInfo ci = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
        ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        ci.stage.module = mod;
        ci.stage.pName = "main";
        ci.stage.pSpecializationInfo = &spec;
        ci.layout = s->layout;
        r = vkCreateComputePipelines(s->device, VK_NULL_HANDLE, 1, &ci, NULL, &s->pipe[v32][m]);
    }
    vkDestroyShaderModule(s->device, mod, NULL);
    if (r != VK_SUCCESS) snprintf(err, (size_t)cap, "smoke: compute pipeline");
    return r == VK_SUCCESS;
}

SmokeGpu* smoke_gpu_create(VkPhysicalDevice gpu, VkDevice device, VkQueue queue, uint32_t family, char* err, int cap) {
    SmokeGpu* s = calloc(1, sizeof *s);
    if (!s) return NULL;
    s->gpu = gpu, s->device = device, s->queue = queue, s->family = family;
    vkGetPhysicalDeviceMemoryProperties(gpu, &s->mem);
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(gpu, &props);
    s->ts_period = props.limits.timestampPeriod;
    s->timestamps = props.limits.timestampComputeAndGraphics;
    // the formats: rgba16f / rgba32f storage and linear filtering
    VkFormatProperties fp;
    vkGetPhysicalDeviceFormatProperties(gpu, VK_FORMAT_R16G16B16A16_SFLOAT, &fp);
    VkFormatFeatureFlags need = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    if ((fp.optimalTilingFeatures & need) != need) {
        snprintf(err, (size_t)cap, "smoke: rgba16f 3D images unsupported");
        free(s);
        return NULL;
    }
    VkDescriptorSetLayoutBinding b0[SET0_BINDINGS];
    for (int i = 0; i < SET0_BINDINGS; i++) {
        VkDescriptorType t = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        if (i == 3 || i == 4 || i == 8 || i == 9) t = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        if ((i >= 13 && i <= 17) || i == 23) t = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; // 23: the SDF colliders (S2)
        b0[i] = (VkDescriptorSetLayoutBinding){ (uint32_t)i, t, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL };
    }
    VkDescriptorSetLayoutBinding b1[SET1_BINDINGS];
    for (int i = 0; i < SET1_BINDINGS; i++)
        b1[i] = (VkDescriptorSetLayoutBinding){ (uint32_t)i, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL };
    VkDescriptorSetLayoutCreateInfo li = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    li.bindingCount = SET0_BINDINGS;
    li.pBindings = b0;
    bool ok = vkCreateDescriptorSetLayout(device, &li, NULL, &s->dsl0) == VK_SUCCESS;
    li.bindingCount = SET1_BINDINGS;
    li.pBindings = b1;
    ok = ok && vkCreateDescriptorSetLayout(device, &li, NULL, &s->dsl1) == VK_SUCCESS;
    VkDescriptorSetLayout sets[2] = { s->dsl0, s->dsl1 };
    VkPushConstantRange pr = { VK_SHADER_STAGE_COMPUTE_BIT, 0, 80 };
    VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    pli.setLayoutCount = 2;
    pli.pSetLayouts = sets;
    pli.pushConstantRangeCount = 1;
    pli.pPushConstantRanges = &pr;
    ok = ok && vkCreatePipelineLayout(device, &pli, NULL, &s->layout) == VK_SUCCESS;
    if (!ok) {
        snprintf(err, (size_t)cap, "smoke: layouts");
        smoke_gpu_destroy(s);
        return NULL;
    }
    if (!make_pipelines(s, 0, err, cap) || !make_pipelines(s, 1, err, cap)) {
        smoke_gpu_destroy(s);
        return NULL;
    }
    VkSamplerCreateInfo sc = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
    sc.magFilter = sc.minFilter = VK_FILTER_LINEAR;
    sc.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sc.addressModeU = sc.addressModeV = sc.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sc.maxLod = 0.0f;
    ok = vkCreateSampler(device, &sc, NULL, &s->lin_edge) == VK_SUCCESS;
    sc.addressModeU = sc.addressModeV = sc.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    sc.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
    ok = ok && vkCreateSampler(device, &sc, NULL, &s->lin_border) == VK_SUCCESS;
    VkCommandPoolCreateInfo pi = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
    pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pi.queueFamilyIndex = family;
    ok = ok && vkCreateCommandPool(device, &pi, NULL, &s->pool) == VK_SUCCESS;
    ok = ok && img_create(s, &s->dummy_vel[0], 1, 1, 1, VK_FORMAT_R16G16B16A16_SFLOAT) &&
         img_create(s, &s->dummy_vel[1], 1, 1, 1, VK_FORMAT_R32G32B32A32_SFLOAT) &&
         img_create(s, &s->dummy_scal, 1, 1, 1, VK_FORMAT_R16G16B16A16_SFLOAT) && img_create(s, &s->dummy_r32, 1, 1, 1, VK_FORMAT_R32_SFLOAT);
    ok = ok && buf_create(s, &s->sdf_none, 64, true, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    if (ok) memset(s->sdf_none.map, 0, 64); // no colliders
    if (!ok) {
        snprintf(err, (size_t)cap, "smoke: samplers / pool");
        smoke_gpu_destroy(s);
        return NULL;
    }
    return s;
}

void smoke_gpu_destroy(SmokeGpu* s) {
    if (!s) return;
    vkDeviceWaitIdle(s->device);
    for (int v = 0; v < 2; v++)
        for (int m = 0; m < M_COUNT; m++)
            if (s->pipe[v][m]) vkDestroyPipeline(s->device, s->pipe[v][m], NULL);
    img_destroy(s, &s->dummy_vel[0]);
    img_destroy(s, &s->dummy_vel[1]);
    img_destroy(s, &s->dummy_scal);
    img_destroy(s, &s->dummy_r32);
    buf_destroy(s, &s->sdf_none);
    if (s->lin_edge) vkDestroySampler(s->device, s->lin_edge, NULL);
    if (s->lin_border) vkDestroySampler(s->device, s->lin_border, NULL);
    if (s->pool) vkDestroyCommandPool(s->device, s->pool, NULL);
    if (s->layout) vkDestroyPipelineLayout(s->device, s->layout, NULL);
    if (s->dsl0) vkDestroyDescriptorSetLayout(s->device, s->dsl0, NULL);
    if (s->dsl1) vkDestroyDescriptorSetLayout(s->device, s->dsl1, NULL);
    if (g_default == s) g_default = NULL;
    free(s);
}

// --- Grid -----------------------------------------------------------------------------------------------------------------

SmokeGpuGrid* smoke_gpu_grid_create(SmokeGpu* s, const int vres[3], float h, vec3 lo, bool vel32) {
    SmokeGpuGrid* g = calloc(1, sizeof *g);
    if (!g) return NULL;
    for (int a = 0; a < 3; a++) g->vres[a] = vres[a] < 16 ? 16 : (vres[a] + 15) / 16 * 16;
    g->h = h;
    g->lo = lo;
    g->vel32 = vel32;
    VkCommandBufferAllocateInfo ai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
    ai.commandPool = s->pool;
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount = 1;
    VkFenceCreateInfo fi = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    bool ok = vkAllocateCommandBuffers(s->device, &ai, &g->cmd) == VK_SUCCESS && vkCreateFence(s->device, &fi, NULL, &g->fence) == VK_SUCCESS;
    if (ok && s->timestamps) {
        VkQueryPoolCreateInfo qi = { VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO };
        qi.queryType = VK_QUERY_TYPE_TIMESTAMP;
        qi.queryCount = 8;
        if (vkCreateQueryPool(s->device, &qi, NULL, &g->qpool) != VK_SUCCESS) g->qpool = VK_NULL_HANDLE;
    }
    ok = ok && buf_create(s, &g->params, sizeof(float) * P_COUNT * MAX_SUBSTEPS, true, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    ok = ok && buf_fit_src(s, &g->emitters, 1024) && buf_fit(s, &g->world, 256) && buf_fit(s, &g->sys, sizeof(float) * PKS_HEADER);
    ok = ok && buf_create(s, &g->em_dev, 1024, false, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    if (!ok) {
        smoke_gpu_grid_destroy(s, g);
        return NULL;
    }
    return g;
}

static void free_images(SmokeGpu* s, SmokeGpuGrid* g) {
    for (int i = 0; i < 3; i++) img_destroy(s, &g->vel[i]), img_destroy(s, &g->scal[i]);
    img_destroy(s, &g->curl);
    img_destroy(s, &g->aux);
    img_destroy(s, &g->svel);
    for (int l = 0; l < MG_LEVELS; l++) img_destroy(s, &g->lv[l].q), img_destroy(s, &g->lv[l].b), img_destroy(s, &g->lv[l].f);
    if (g->dpool) vkDestroyDescriptorPool(s->device, g->dpool, NULL);
    g->dpool = VK_NULL_HANDLE;
    g->alloc = false;
}

static void free_old(SmokeGpu* s, SmokeGpuGrid* g) {
    if (!g->has_old) return;
    img_destroy(s, &g->old_vel);
    img_destroy(s, &g->old_scal);
    img_destroy(s, &g->old_q);
    g->has_old = false;
}

void smoke_gpu_grid_destroy(SmokeGpu* s, SmokeGpuGrid* g) {
    if (!g) return;
    if (g->pending) vkWaitForFences(s->device, 1, &g->fence, VK_TRUE, UINT64_MAX);
    vkQueueWaitIdle(s->queue); // the renderer may still sample the scalars
    free_images(s, g);
    free_old(s, g);
    buf_destroy(s, &g->params), buf_destroy(s, &g->emitters), buf_destroy(s, &g->world), buf_destroy(s, &g->sys);
    buf_destroy(s, &g->out), buf_destroy(s, &g->read), buf_destroy(s, &g->outd), buf_destroy(s, &g->em_dev);
    arena_free(s, &g->arena[0]), arena_free(s, &g->arena[1]);
    if (g->qpool) vkDestroyQueryPool(s->device, g->qpool, NULL);
    if (g->fence) vkDestroyFence(s->device, g->fence, NULL);
    if (g->cmd) vkFreeCommandBuffers(s->device, s->pool, 1, &g->cmd);
    free(g);
}

void smoke_gpu_grid_box(const SmokeGpuGrid* g, int box_lo[3], int n[3]) {
    for (int a = 0; a < 3; a++) box_lo[a] = g->box_lo[a], n[a] = g->n[a];
}
bool smoke_gpu_grid_vel32(const SmokeGpuGrid* g) { return g->vel32; }
bool smoke_gpu_pending(const SmokeGpuGrid* g) { return g && g->pending; }
bool smoke_gpu_frame_done(const SmokeGpu* s, const SmokeGpuGrid* g) {
    return !g || !g->pending || vkGetFenceStatus(s->device, g->fence) == VK_SUCCESS;
}
double smoke_gpu_last_ms(const SmokeGpuGrid* g) { return g ? g->last_ms : 0.0; }

size_t smoke_gpu_grid_memory(const SmokeGpuGrid* g) {
    if (!g || !g->alloc) return 0;
    size_t m = 0;
    for (int i = 0; i < 3; i++) m += img_bytes(&g->vel[i]) + img_bytes(&g->scal[i]);
    m += img_bytes(&g->curl) + img_bytes(&g->aux) + img_bytes(&g->svel);
    for (int l = 0; l < g->levels; l++) m += img_bytes(&g->lv[l].q) + img_bytes(&g->lv[l].b) + img_bytes(&g->lv[l].f);
    return m + (size_t)g->out.size;
}

static void write_img(VkWriteDescriptorSet* w, VkDescriptorImageInfo* ii, VkDescriptorSet set, int binding, VkImageView view,
                      VkSampler sampler) {
    ii->sampler = sampler;
    ii->imageView = view;
    ii->imageLayout = VK_IMAGE_LAYOUT_GENERAL;
    memset(w, 0, sizeof *w);
    w->sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w->dstSet = set;
    w->dstBinding = (uint32_t)binding;
    w->descriptorCount = 1;
    w->descriptorType = sampler ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    w->pImageInfo = ii;
}

static void write_buf(VkWriteDescriptorSet* w, VkDescriptorBufferInfo* bi, VkDescriptorSet set, int binding, const GBuf* b) {
    bi->buffer = b->buf;
    bi->offset = 0;
    bi->range = VK_WHOLE_SIZE;
    memset(w, 0, sizeof *w);
    w->sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w->dstSet = set;
    w->dstBinding = (uint32_t)binding;
    w->descriptorCount = 1;
    w->descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    w->pBufferInfo = bi;
}

// The descriptor sets of the current images and buffers (after an allocation, a resize or a buffer growing).
static void write_sets(SmokeGpu* s, SmokeGpuGrid* g) {
    VkImageView dv = s->dummy_vel[g->vel32 ? 1 : 0].view;
    for (int v = 0; v < 4; v++) {
        int vp = v >> 1, sp = v & 1;
        VkDescriptorSet set = g->set0[v];
        VkWriteDescriptorSet w[SET0_BINDINGS];
        VkDescriptorImageInfo ii[SET0_BINDINGS];
        VkDescriptorBufferInfo bi[SET0_BINDINGS];
        int k = 0;
        write_img(&w[k], &ii[k], set, 0, g->vel[vp].view, VK_NULL_HANDLE), k++;
        write_img(&w[k], &ii[k], set, 1, g->vel[1 - vp].view, VK_NULL_HANDLE), k++;
        write_img(&w[k], &ii[k], set, 2, g->vel[2].view, VK_NULL_HANDLE), k++;
        write_img(&w[k], &ii[k], set, 3, g->vel[vp].view, s->lin_edge), k++;
        write_img(&w[k], &ii[k], set, 4, g->vel[2].view, s->lin_edge), k++;
        write_img(&w[k], &ii[k], set, 5, g->scal[sp].view, VK_NULL_HANDLE), k++;
        write_img(&w[k], &ii[k], set, 6, g->scal[1 - sp].view, VK_NULL_HANDLE), k++;
        write_img(&w[k], &ii[k], set, 7, g->scal[2].view, VK_NULL_HANDLE), k++;
        write_img(&w[k], &ii[k], set, 8, g->scal[sp].view, s->lin_border), k++;
        write_img(&w[k], &ii[k], set, 9, g->scal[2].view, s->lin_border), k++;
        write_img(&w[k], &ii[k], set, 10, g->curl.view, VK_NULL_HANDLE), k++;
        write_img(&w[k], &ii[k], set, 11, g->aux.view, VK_NULL_HANDLE), k++;
        write_img(&w[k], &ii[k], set, 12, g->svel.view, VK_NULL_HANDLE), k++;
        write_buf(&w[k], &bi[k], set, 13, &g->em_dev), k++;
        write_buf(&w[k], &bi[k], set, 14, &g->world), k++;
        write_buf(&w[k], &bi[k], set, 15, &g->sys), k++;
        write_buf(&w[k], &bi[k], set, 16, &g->outd), k++;
        write_buf(&w[k], &bi[k], set, 17, &g->params), k++;
        write_img(&w[k], &ii[k], set, 18, g->lv[0].q.view, VK_NULL_HANDLE), k++;
        write_img(&w[k], &ii[k], set, 19, g->lv[0].f.view, VK_NULL_HANDLE), k++;
        write_img(&w[k], &ii[k], set, 20, g->has_old ? g->old_vel.view : dv, VK_NULL_HANDLE), k++;
        write_img(&w[k], &ii[k], set, 21, g->has_old ? g->old_scal.view : s->dummy_scal.view, VK_NULL_HANDLE), k++;
        write_img(&w[k], &ii[k], set, 22, g->has_old ? g->old_q.view : s->dummy_r32.view, VK_NULL_HANDLE), k++;
        { // the GPU colliders' set of this frame, or the empty one
            bi[k].buffer = g->sdf_buf ? g->sdf_buf : s->sdf_none.buf;
            bi[k].offset = 0, bi[k].range = VK_WHOLE_SIZE;
            memset(&w[k], 0, sizeof w[k]);
            w[k].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w[k].dstSet = set, w[k].dstBinding = 23, w[k].descriptorCount = 1;
            w[k].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            w[k].pBufferInfo = &bi[k];
            k++;
        }
        vkUpdateDescriptorSets(s->device, (uint32_t)k, w, 0, NULL);
    }
    for (int l = 0; l < g->levels; l++) {
        int c = l + 1 < g->levels ? l + 1 : l;
        VkWriteDescriptorSet w[6];
        VkDescriptorImageInfo ii[6];
        write_img(&w[0], &ii[0], g->set1[l], 0, g->lv[l].q.view, VK_NULL_HANDLE);
        write_img(&w[1], &ii[1], g->set1[l], 1, g->lv[l].b.view, VK_NULL_HANDLE);
        write_img(&w[2], &ii[2], g->set1[l], 2, g->lv[l].f.view, VK_NULL_HANDLE);
        write_img(&w[3], &ii[3], g->set1[l], 3, g->lv[c].q.view, VK_NULL_HANDLE);
        write_img(&w[4], &ii[4], g->set1[l], 4, g->lv[c].b.view, VK_NULL_HANDLE);
        write_img(&w[5], &ii[5], g->set1[l], 5, g->lv[c].f.view, VK_NULL_HANDLE);
        vkUpdateDescriptorSets(s->device, 6, w, 0, NULL);
    }
}

// arena >= 0: the images bound into g->arena[arena] (else their own memory, the legacy path)
static bool alloc_images(SmokeGpu* s, SmokeGpuGrid* g, const int n[3], int arena) {
    GImg* bind[64];
    int nb = 0;
#define IMG_NEW(im, w_, h_, d_, f_) (arena >= 0 ? (img_create_unbound(s, (im), (w_), (h_), (d_), (f_)) && (bind[nb++] = (im), true)) : img_create(s, (im), (w_), (h_), (d_), (f_)))
    VkFormat vf = g->vel32 ? VK_FORMAT_R32G32B32A32_SFLOAT : VK_FORMAT_R16G16B16A16_SFLOAT;
    bool ok = true;
    for (int i = 0; i < 3 && ok; i++)
        ok = IMG_NEW(&g->vel[i], n[0] + 1, n[1] + 1, n[2] + 1, vf) &&
             IMG_NEW(&g->scal[i], n[0], n[1], n[2], VK_FORMAT_R16G16B16A16_SFLOAT);
    ok = ok && IMG_NEW(&g->curl, n[0], n[1], n[2], VK_FORMAT_R16G16B16A16_SFLOAT) &&
         IMG_NEW(&g->aux, n[0], n[1], n[2], VK_FORMAT_R32_SFLOAT) &&
         IMG_NEW(&g->svel, n[0], n[1], n[2], VK_FORMAT_R16G16B16A16_SFLOAT);
    // multigrid levels: halve while every size stays even and >= 4 (the CPU's rule)
    int m[3] = { n[0], n[1], n[2] }, L = 0;
    while (ok && L < MG_LEVELS) {
        Level* lv = &g->lv[L];
        for (int a = 0; a < 3; a++) lv->n[a] = m[a];
        ok = IMG_NEW(&lv->q, m[0], m[1], m[2], VK_FORMAT_R32_SFLOAT) && IMG_NEW(&lv->b, m[0], m[1], m[2], VK_FORMAT_R32_SFLOAT) &&
             IMG_NEW(&lv->f, m[0], m[1], m[2], VK_FORMAT_R32_UINT);
        L++;
        if ((m[0] & 1) || (m[1] & 1) || (m[2] & 1) || m[0] < 8 || m[1] < 8 || m[2] < 8) break;
        m[0] /= 2, m[1] /= 2, m[2] /= 2;
    }
    g->levels = L;
#undef IMG_NEW
    if (ok && arena >= 0) {
        double whole = (double)g->vres[0] * g->vres[1] * g->vres[2] / ((double)n[0] * n[1] * n[2]);
        VkDeviceSize sum = 0;
        for (int i = 0; i < nb; i++) sum += bind[i]->req.size;
        ok = arena_bind(s, &g->arena[arena], bind, nb, (VkDeviceSize)((double)sum * whole * 1.05));
    }
    int bricks = (n[0] / 8) * (n[1] / 8) * (n[2] / 8);
    VkDeviceSize out_bytes = (VkDeviceSize)(OUT_BRICKS + (size_t)bricks * (4 + SMOKE_BRICK_WORDS)) * 4;
    if (!g->out.buf || g->out.size < out_bytes) {
        buf_destroy(s, &g->out);
        buf_destroy(s, &g->outd);
        if (arena >= 0) out_bytes += out_bytes / 2; // room to grow (the arenas' reason)
        ok = ok && buf_create(s, &g->out, out_bytes, true, VK_BUFFER_USAGE_TRANSFER_DST_BIT) &&
             buf_create(s, &g->outd, out_bytes, false,
                        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    }
    g->out_cap = bricks;
    if (ok) {
        VkDescriptorPoolSize ps[3] = { { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 4 * SET0_BINDINGS + MG_LEVELS * SET1_BINDINGS },
                                       { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4 * 4 },
                                       { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 4 * 6 } };
        VkDescriptorPoolCreateInfo dpi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
        dpi.maxSets = 4 + MG_LEVELS;
        dpi.poolSizeCount = 3;
        dpi.pPoolSizes = ps;
        ok = vkCreateDescriptorPool(s->device, &dpi, NULL, &g->dpool) == VK_SUCCESS;
        VkDescriptorSetLayout l0[4] = { s->dsl0, s->dsl0, s->dsl0, s->dsl0 }, l1[MG_LEVELS];
        for (int i = 0; i < MG_LEVELS; i++) l1[i] = s->dsl1;
        VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
        ai.descriptorPool = g->dpool;
        ai.descriptorSetCount = 4;
        ai.pSetLayouts = l0;
        ok = ok && vkAllocateDescriptorSets(s->device, &ai, g->set0) == VK_SUCCESS;
        ai.descriptorSetCount = (uint32_t)g->levels;
        ai.pSetLayouts = l1;
        ok = ok && vkAllocateDescriptorSets(s->device, &ai, g->set1) == VK_SUCCESS;
    }
    if (!ok) {
        free_images(s, g);
        return false;
    }
    for (int a = 0; a < 3; a++) g->n[a] = n[a];
    g->alloc = true;
    g->layouts_ready = false;
    g->vpar = g->spar = 0;
    return true;
}

// --- Recording ------------------------------------------------------------------------------------------------------------

typedef struct PushC {
    int32_t n[4], ln[4], cn[4], shift[4], oldn[4];
} PushC;

static void barrier(VkCommandBuffer cmd) {
    VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
    mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
}

static void dispatch(SmokeGpu* s, SmokeGpuGrid* g, int mode, const PushC* pc, int level, int x, int y, int z) {
    VkCommandBuffer cmd = g->cmd;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s->pipe[g->vel32 ? 1 : 0][mode]);
    VkDescriptorSet sets[2] = { g->set0[(g->vpar << 1) | g->spar], g->set1[level < g->levels ? level : 0] };
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s->layout, 0, 2, sets, 0, NULL);
    vkCmdPushConstants(cmd, s->layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof *pc, pc);
    int lz = (mode == M_PACK || mode == M_COARSE) ? 8 : 4;
    uint32_t gx = (uint32_t)((x + 7) / 8), gy = (uint32_t)((y + 7) / 8), gz = (uint32_t)((z + lz - 1) / lz);
    if (mode == M_COARSE) gx = gy = gz = 1;
    vkCmdDispatch(cmd, gx, gy, gz);
    barrier(cmd);
}

static void base_push(const SmokeGpuGrid* g, PushC* pc, int step, uint8_t walls) {
    memset(pc, 0, sizeof *pc);
    for (int a = 0; a < 3; a++) pc->n[a] = g->n[a];
    pc->n[3] = step * P_COUNT;
    pc->oldn[3] = walls;
}

static void cells_dispatch(SmokeGpu* s, SmokeGpuGrid* g, int mode, const PushC* pc) {
    dispatch(s, g, mode, pc, 0, g->n[0], g->n[1], g->n[2]);
}
static void faces_dispatch(SmokeGpu* s, SmokeGpuGrid* g, int mode, const PushC* pc) {
    dispatch(s, g, mode, pc, 0, g->n[0] + 1, g->n[1] + 1, g->n[2] + 1);
}

static void level_push(const SmokeGpuGrid* g, PushC* pc, int l, int w) {
    for (int a = 0; a < 3; a++) {
        pc->ln[a] = g->lv[l].n[a];
        pc->cn[a] = l + 1 < g->levels ? g->lv[l + 1].n[a] : g->lv[l].n[a];
    }
    pc->ln[3] = w;
    pc->shift[3] = g->has_solids ? 1 : 0;
}

static int level_cells(const SmokeGpuGrid* g, int l) { return g->lv[l].n[0] * g->lv[l].n[1] * g->lv[l].n[2]; }

static void smooth(SmokeGpu* s, SmokeGpuGrid* g, PushC* pc, int l, int sweeps) {
    for (int k = 0; k < sweeps; k++)
        for (int p = 0; p < 2; p++) {
            level_push(g, pc, l, p);
            dispatch(s, g, M_SMOOTH, pc, l, (g->lv[l].n[0] + 1) / 2, g->lv[l].n[1], g->lv[l].n[2]); // the cells of one color
        }
}

static void vcycle(SmokeGpu* s, SmokeGpuGrid* g, PushC* pc, int l) {
    if (l == g->levels - 1) {
        if (level_cells(g, l) <= COARSE_MAX) {
            level_push(g, pc, l, COARSE_SWEEPS);
            dispatch(s, g, M_COARSE, pc, l, 1, 1, 1);
        } else {
            smooth(s, g, pc, l, COARSE_SWEEPS);
        }
        return;
    }
    smooth(s, g, pc, l, 2);
    level_push(g, pc, l, 0);
    dispatch(s, g, M_RESTRICT, pc, l, g->lv[l + 1].n[0], g->lv[l + 1].n[1], g->lv[l + 1].n[2]);
    vcycle(s, g, pc, l + 1);
    level_push(g, pc, l, 0);
    dispatch(s, g, M_PROLONG, pc, l, g->lv[l].n[0], g->lv[l].n[1], g->lv[l].n[2]);
    smooth(s, g, pc, l, 2);
}

static void rows3(float* dst, mat4 m) { // rows of the 3x4 of a column-major mat4
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 4; c++) dst[r * 4 + c] = m.m[c * 4 + r];
}
static void rows3x3(float* dst, mat4 m) {
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) dst[r * 3 + c] = m.m[c * 4 + r];
}

static void fill_params(const SmokeGpuGrid* g, const SmokeDomain* d, const SmokeStepInput* in, float* p, bool fields) {
    memset(p, 0, sizeof(float) * P_COUNT);
    float dt = in->dt;
    p[P_H] = g->h;
    p[P_DT] = dt;
    p[P_TIME] = in->time;
    p[P_LO] = g->lo.x, p[P_LO + 1] = g->lo.y, p[P_LO + 2] = g->lo.z;
    for (int a = 0; a < 3; a++) p[P_BOX_LO + a] = (float)g->box_lo[a];
    p[P_GRAV] = in->gravity.x, p[P_GRAV + 1] = in->gravity.y, p[P_GRAV + 2] = in->gravity.z;
    p[P_WIND] = in->wind.x, p[P_WIND + 1] = in->wind.y, p[P_WIND + 2] = in->wind.z;
    rows3(&p[P_TO_WORLD], in->to_world);
    rows3x3(&p[P_W2D], in->world_dir_to_domain);
    rows3x3(&p[P_D2W], in->domain_dir_to_world);
    p[P_BUOY_HEAT] = d->buoyancy_heat;
    p[P_BUOY_DENS] = d->buoyancy_density;
    p[P_GRAV_SCALE] = d->gravity_scale;
    p[P_IGNITION] = d->ignition_temperature;
    p[P_BURN] = 1.0f - expf(-d->burn_rate * dt);
    p[P_HEAT] = d->heat_release;
    p[P_FLAME_GAIN] = d->flame_gain;
    p[P_SMOKE_GAIN] = d->smoke_gain;
    p[P_EXPANSION] = d->expansion;
    p[P_E_SMOKE] = expf(-d->smoke_dissipation * dt);
    p[P_E_TEMP] = expf(-d->temperature_cooling * dt);
    p[P_E_FLAME] = expf(-d->flame_dissipation * dt);
    p[P_E_FUEL] = expf(-d->fuel_dissipation * dt);
    p[P_VORT] = d->vorticity;
    p[P_NOISE] = d->noise_strength;
    p[P_NOISE_SCALE] = d->noise_scale;
    p[P_NOISE_SPEED] = d->noise_speed;
    p[P_NOISE_OCT] = (float)(d->noise_octaves > 0 ? d->noise_octaves : 1);
    p[P_NOISE_MASK] = d->noise_mask;
    p[P_DIST] = d->disturbance; // S9: shaping
    p[P_DIST_SCALE] = d->disturbance_scale;
    p[P_DIST_FRONT] = d->disturbance_front;
    p[P_SHRED] = d->shredding;
    p[P_DAMP] = expf(-d->velocity_damping * dt) * (1.0f - in->hold); // S29: "hold the frame"
    p[P_TGT] = in->target_weight * d->target_strength; // S29: the shape target (in the SDF set as SDF_KIND_TARGET)
    p[P_TGT_STICK] = in->target_weight * (d->target_stick < 0.0f ? 0.0f : d->target_stick > 1.0f ? 1.0f : d->target_stick);
    p[P_MACCORMACK] = d->advection != SMOKE_ADV_SEMI_LAGRANGE ? 1.0f : 0.0f;
    p[P_FIELDS] = fields ? 1.0f : 0.0f;
    p[P_THRESHOLD] = THRESHOLD;
}

static float int_bits(int v) {
    float f;
    memcpy(&f, &v, 4);
    return f;
}

// The emitters buffer: count, the headers, then the weights (and normals)
static bool upload_emitters(SmokeGpu* s, SmokeGpuGrid* g, const SmokeFrameEmitter* em, int count) {
    // the weights' identity: when every emitter has a data_key and they are the same as in em_dev, only the headers go
    uint64_t key = 0xcbf29ce484222325ull ^ (uint64_t)count;
    for (int e = 0; e < count && key; e++) {
        if (!em[e].data_key) key = 0;
        else key = (key ^ em[e].data_key ^ ((uint64_t)(em[e].normal != NULL) << 63)) * 0x100000001b3ull;
    }
    size_t floats = 1 + (size_t)count * EM_STRIDE;
    for (int e = 0; e < count; e++) {
        size_t n = (size_t)em[e].dim[0] * em[e].dim[1] * em[e].dim[2];
        floats += n + (em[e].normal ? n * 3 : 0);
    }
    if (!buf_fit_src(s, &g->emitters, floats * 4)) return false;
    if (g->em_dev.size < floats * 4) {
        buf_destroy(s, &g->em_dev);
        if (!buf_create(s, &g->em_dev, floats * 4 + floats, false, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT))
            return false;
        g->em_key = 0;
    }
    bool same = key && key == g->em_key;
    g->em_header_bytes = (1 + (VkDeviceSize)count * EM_STRIDE) * 4;
    g->em_data_bytes = same ? 0 : floats * 4 - g->em_header_bytes;
    g->em_key = key;
    float* f = g->emitters.map;
    f[0] = int_bits(count);
    size_t data = 1 + (size_t)count * EM_STRIDE;
    for (int e = 0; e < count; e++) {
        const SmokeFrameEmitter* m = &em[e];
        float* h = &f[1 + (size_t)e * EM_STRIDE];
        memset(h, 0, sizeof(float) * EM_STRIDE);
        for (int a = 0; a < 3; a++) h[a] = int_bits(m->lo[a]), h[3 + a] = int_bits(m->dim[a]);
        size_t n = (size_t)m->dim[0] * m->dim[1] * m->dim[2];
        h[6] = int_bits((int)data);
        if (!same) memcpy(&f[data], m->weight, n * 4);
        data += n;
        h[7] = int_bits(-1);
        if (m->normal) {
            h[7] = int_bits((int)data);
            memcpy(&f[data], m->normal, n * 12);
            data += n * 3;
        }
        h[8] = int_bits((m->collider ? 1 : 0) | (smoke_emitter_moves(m) ? 2 : 0));
        h[9] = int_bits(m->set.mode);
        h[10] = m->set.density, h[11] = m->set.temperature, h[12] = m->set.fuel, h[13] = m->set.flame;
        h[14] = m->set.expansion;
        h[15] = m->set.velocity_influence;
        h[16] = m->set.noise;
        h[17] = m->set.noise_scale;
        h[18] = m->noise_seed;
        h[19] = m->set.velocity.x, h[20] = m->set.velocity.y, h[21] = m->set.velocity.z;
        h[22] = m->set.velocity_normal;
        h[23] = m->set.velocity_factor;
        h[24] = m->lin_vel.x, h[25] = m->lin_vel.y, h[26] = m->lin_vel.z;
        h[27] = m->ang_vel.x, h[28] = m->ang_vel.y, h[29] = m->ang_vel.z;
        h[30] = m->center.x, h[31] = m->center.y, h[32] = m->center.z;
    }
    return true;
}

static void begin_cmd(SmokeGpuGrid* g) {
    vkResetCommandBuffer(g->cmd, 0);
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(g->cmd, &bi);
    // the renderer (or the previous frame) may still read what this frame writes
    VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
    mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_HOST_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(g->cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT | VK_PIPELINE_STAGE_HOST_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1,
                         &mb, 0, NULL, 0, NULL);
}

static void to_general(SmokeGpu* s, SmokeGpuGrid* g, VkCommandBuffer cmd) {
    VkImageMemoryBarrier b[64];
    int k = 0;
    GImg* all[16 + 3 * MG_LEVELS];
    int na = 0;
    for (int i = 0; i < 3; i++) all[na++] = &g->vel[i], all[na++] = &g->scal[i];
    all[na++] = &g->curl, all[na++] = &g->aux, all[na++] = &g->svel;
    for (int l = 0; l < g->levels; l++) all[na++] = &g->lv[l].q, all[na++] = &g->lv[l].b, all[na++] = &g->lv[l].f;
    GImg* dum[4] = { &s->dummy_vel[0], &s->dummy_vel[1], &s->dummy_scal, &s->dummy_r32 };
    if (!s->dummies_ready)
        for (int i = 0; i < 4; i++) all[na++] = dum[i];
    for (int i = 0; i < na && k < 64; i++) {
        VkImageMemoryBarrier* m = &b[k++];
        memset(m, 0, sizeof *m);
        m->sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        m->srcAccessMask = 0;
        m->dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        m->oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        m->newLayout = VK_IMAGE_LAYOUT_GENERAL;
        m->srcQueueFamilyIndex = m->dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        m->image = all[i]->img;
        m->subresourceRange = (VkImageSubresourceRange){ VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    }
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, NULL, 0, NULL,
                         (uint32_t)k, b);
    s->dummies_ready = true;
    g->layouts_ready = true;
}

static bool submit(SmokeGpu* s, SmokeGpuGrid* g) {
    if (vkEndCommandBuffer(g->cmd) != VK_SUCCESS) return false;
    vkResetFences(s->device, 1, &g->fence);
    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
    si.commandBufferCount = 1;
    si.pCommandBuffers = &g->cmd;
    if (vkQueueSubmit(s->queue, 1, &si, g->fence) != VK_SUCCESS) return false;
    g->pending = true;
    return true;
}

static void wait_pending(SmokeGpu* s, SmokeGpuGrid* g) {
    if (!g->pending) return;
    vkWaitForFences(s->device, 1, &g->fence, VK_TRUE, UINT64_MAX);
    g->pending = false;
    if (g->qpool) {
        uint64_t ts[7];
        if (vkGetQueryPoolResults(s->device, g->qpool, 0, 7, sizeof ts, ts, sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
            g->last_ms = (double)(ts[1] - ts[0]) * s->ts_period * 1e-6;
            static int prof = -1;
            if (prof < 0) prof = getenv("TLENDER_SMOKE_PROFILE") != NULL;
            if (prof) { // the first substep's stages, then the rest (the pack)
                double ms[4];
                for (int i = 0; i < 4; i++) ms[i] = (double)(ts[i + 3] - ts[i + 2]) * s->ts_period * 1e-6;
                fprintf(stderr, "[smoke gpu] %dx%dx%d: total %.2f ms, advect %.2f, sources %.2f, forces %.2f, project %.2f, rest %.2f\n",
                        g->n[0], g->n[1], g->n[2], g->last_ms, (double)(ts[3] - ts[0]) * s->ts_period * 1e-6, ms[1], ms[2], ms[3],
                        (double)(ts[1] - ts[6]) * s->ts_period * 1e-6);
            }
        }
    }
    free_old(s, g);
}

// The header of outd (count 0, empty bounds, speeds 0) written by the command buffer, before the shaders use it.
static void out_header_reset(SmokeGpuGrid* g) {
    uint32_t h[OUT_BRICKS];
    memset(h, 0, sizeof h);
    for (int i = 1; i <= 3; i++) h[i] = 0xffffffffu;
    vkCmdUpdateBuffer(g->cmd, g->outd.buf, 0, sizeof h, h);
    VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
    mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(g->cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
}

// outd [offset, offset + size) to the same place of the host buffer, visible to the host when the fence signals.
static void out_copy(SmokeGpuGrid* g, VkDeviceSize offset, VkDeviceSize size) {
    VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
    mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    vkCmdPipelineBarrier(g->cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    VkBufferCopy r = { offset, offset, size };
    if (size > 0) vkCmdCopyBuffer(g->cmd, g->outd.buf, g->out.buf, 1, &r);
    mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    vkCmdPipelineBarrier(g->cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
}

bool smoke_gpu_frame(SmokeGpu* s, SmokeGpuGrid* g, const SmokeDomain* d, const SmokeStepInput* steps, int nsteps,
                     const int box_lo[3], const int n[3], bool reset, const float* phys_world, int phys_count) {
    if (nsteps > MAX_SUBSTEPS) nsteps = MAX_SUBSTEPS;
    wait_pending(s, g);
    bool resized = false;
    int shift[3] = { 0, 0, 0 }, oldn[3] = { g->n[0], g->n[1], g->n[2] };
    if (!g->alloc || n[0] != g->n[0] || n[1] != g->n[1] || n[2] != g->n[2] || box_lo[0] != g->box_lo[0] ||
        box_lo[1] != g->box_lo[1] || box_lo[2] != g->box_lo[2]) {
        if (g->alloc && !reset) { // keep the overlap: the current A images move to "old", the rest is freed
            g->old_vel = g->vel[g->vpar];
            g->old_scal = g->scal[g->spar];
            g->old_q = g->lv[0].q;
            memset(&g->vel[g->vpar], 0, sizeof(GImg));
            memset(&g->scal[g->spar], 0, sizeof(GImg));
            memset(&g->lv[0].q, 0, sizeof(GImg));
            g->has_old = true;
            for (int a = 0; a < 3; a++) shift[a] = box_lo[a] - g->box_lo[a];
            resized = true;
        }
        double tr0 = tl_time_seconds();
        vkQueueWaitIdle(s->queue); // the renderer may sample the images being replaced
        double tr1 = tl_time_seconds();
        free_images(s, g);
        double tr2 = tl_time_seconds();
        int arena = -1;
        if (sim_fast()) arena = resized ? g->arena_cur ^ 1 : g->arena_cur;
        if (!alloc_images(s, g, n, arena)) {
            free_old(s, g);
            return false;
        }
        if (arena >= 0) g->arena_cur = arena;
        reset = reset || !resized;
        if (getenv("TLENDER_SMOKE_PROFILE")) fprintf(stderr, "[smoke resize] %dx%dx%d: %.2f ms (wait %.2f, free %.2f)\n", n[0], n[1], n[2],
                                                     (tl_time_seconds() - tr0) * 1000.0, (tr1 - tr0) * 1000.0, (tr2 - tr1) * 1000.0);
    }
    for (int a = 0; a < 3; a++) g->box_lo[a] = box_lo[a];
    // buffers: params, emitters, the world and the weights
    float* P = g->params.map;
    for (int k = 0; k < nsteps; k++) fill_params(g, d, &steps[k], P + (size_t)k * P_COUNT, phys_world && phys_count > 0);
    if (!upload_emitters(s, g, nsteps > 0 ? steps[0].emitters : NULL, nsteps > 0 ? steps[0].emitter_count : 0)) return false;
    g->has_solids = g->sdf_buf != VK_NULL_HANDLE; // the GPU colliders (S2) or a voxelized one
    for (int k = 0; k < nsteps; k++) {
        float* pk = P + (size_t)k * P_COUNT;
        pk[P_SDF] = g->sdf_buf ? 1.0f : 0.0f;
        if (!g->sdf_buf) pk[P_TGT] = pk[P_TGT_STICK] = 0.0f; // no set: no target
    }
    for (int e = 0; nsteps > 0 && e < steps[0].emitter_count; e++) g->has_solids |= steps[0].emitters[e].collider;
    if (phys_world && phys_count > 0) {
        if (!buf_fit(s, &g->world, (VkDeviceSize)phys_count * 4)) return false;
        memcpy(g->world.map, phys_world, (size_t)phys_count * 4);
    }
    float* sys = g->sys.map;
    memset(sys, 0, sizeof(float) * PKS_HEADER);
    sys[PKS_WEIGHTS] = 1.0f;
    for (int i = 1; i < 14 && PKS_WEIGHTS + i < PKS_HEADER; i++) sys[PKS_WEIGHTS + i] = 1.0f;
    write_sets(s, g);
    begin_cmd(g);
    { // the emitters' headers every frame, their weights when they changed
        VkBufferCopy rg = { 0, 0, g->em_header_bytes + g->em_data_bytes };
        vkCmdCopyBuffer(g->cmd, g->emitters.buf, g->em_dev.buf, 1, &rg);
        VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
        mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(g->cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    }
    if (g->qpool) {
        vkCmdResetQueryPool(g->cmd, g->qpool, 0, 8);
        vkCmdWriteTimestamp(g->cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, g->qpool, 0);
    }
    if (!g->layouts_ready) to_general(s, g, g->cmd);
    PushC pc;
    base_push(g, &pc, 0, d->closed_walls);
    if (reset || resized) {
        if (resized) {
            for (int a = 0; a < 3; a++) pc.shift[a] = shift[a], pc.oldn[a] = oldn[a];
            faces_dispatch(s, g, M_COPY, &pc);
            // the other images of the new box start empty
        }
        // clear what the copy doesn't fill: B, F, curl, aux, flags... (the clear writes A too: copy after)
        if (!resized) faces_dispatch(s, g, M_CLEAR, &pc);
    }
    bool mac = d->advection != SMOKE_ADV_SEMI_LAGRANGE;
    int vcycles = d->pressure_iterations > 0 ? d->pressure_iterations : 1;
    for (int k = 0; k < nsteps; k++) {
        if (g->qpool && k == 0) vkCmdWriteTimestamp(g->cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, g->qpool, 2);
        base_push(g, &pc, k, d->closed_walls);
        // 1. advection (scalars and velocity, by the velocity at the start of the step)
        pc.cn[3] = mac ? 0 : 1;
        cells_dispatch(s, g, M_ADV_SCAL1, &pc);
        if (mac) cells_dispatch(s, g, M_ADV_SCAL2, &pc);
        faces_dispatch(s, g, M_ADV_VEL1, &pc);
        if (mac) faces_dispatch(s, g, M_ADV_VEL2, &pc);
        g->vpar ^= 1, g->spar ^= 1;
        if (g->sdf_buf && steps[k].target_weight > 0.0f && d->target_strength != 0.0f) { // S29: the shape target carries the scalars
            cells_dispatch(s, g, M_TARGET, &pc);
            g->spar ^= 1;
        }
        if (g->qpool && k == 0) vkCmdWriteTimestamp(g->cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, g->qpool, 3);
        // 2. sources, combustion, decay; the emitted velocity
        cells_dispatch(s, g, M_SOURCES, &pc);
        faces_dispatch(s, g, M_EMIT_VEL, &pc);
        if (g->qpool && k == 0) vkCmdWriteTimestamp(g->cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, g->qpool, 4);
        // 3. forces
        if (d->vorticity > 0.0f) cells_dispatch(s, g, M_CURL, &pc);
        cells_dispatch(s, g, M_CELL_FORCE, &pc);
        faces_dispatch(s, g, M_FACE_FORCE, &pc);
        if (g->qpool && k == 0) vkCmdWriteTimestamp(g->cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, g->qpool, 5);
        // 4. projection: the coarse levels' solids, the right-hand side, the V-cycles, the gradient
        for (int l = 0; l + 1 < g->levels; l++) {
            level_push(g, &pc, l, 0);
            dispatch(s, g, M_FLAGS_DOWN, &pc, l, g->lv[l + 1].n[0], g->lv[l + 1].n[1], g->lv[l + 1].n[2]);
        }
        base_push(g, &pc, k, d->closed_walls);
        dispatch(s, g, M_RHS, &pc, 0, g->n[0], g->n[1], g->n[2]);
        for (int v = 0; v < vcycles; v++) vcycle(s, g, &pc, 0);
        base_push(g, &pc, k, d->closed_walls);
        faces_dispatch(s, g, M_GRADIENT, &pc);
        if (g->qpool && k == 0) vkCmdWriteTimestamp(g->cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, g->qpool, 6);
    }
    // the render data: occupied bricks packed on the GPU (outd), the header and the brick list copied to the host now,
    // the bricks' data by smoke_gpu_collect (only the used ones)
    out_header_reset(g);
    base_push(g, &pc, nsteps > 0 ? nsteps - 1 : 0, d->closed_walls);
    pc.cn[0] = g->out_cap;
    dispatch(s, g, M_PACK, &pc, 0, g->n[0], g->n[1], g->n[2]);
    // the header and the brick list; with the fast paths also every brick's data slot (the used ones are a prefix: copying
    // the box's capacity in this command buffer is cheaper than a second submission and wait on a shared GPU)
    g->copied_all = sim_fast();
    out_copy(g, 0, (VkDeviceSize)(OUT_BRICKS + (size_t)g->out_cap * 4 + (g->copied_all ? (size_t)g->out_cap * SMOKE_BRICK_WORDS : 0)) * 4);
    if (g->qpool) vkCmdWriteTimestamp(g->cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, g->qpool, 1);
    if (!submit(s, g)) return false;
    g->ready = true;
    g->serial++;
    return true;
}

static int cmp_brick(const void* a, const void* b) {
    const int32_t *x = a, *y = b;
    for (int c = 2; c >= 0; c--)
        if (x[c] != y[c]) return x[c] < y[c] ? -1 : 1;
    return 0;
}

bool smoke_gpu_collect(SmokeGpu* s, SmokeGpuGrid* g, SmokePacked* out) {
    memset(out, 0, sizeof *out);
    if (!g->pending) return false;
    double c0 = tl_time_seconds();
    wait_pending(s, g);
    double c1 = tl_time_seconds();
    const uint32_t* o = g->out.map;
    int count = (int)o[0];
    if (count > g->out_cap) count = g->out_cap;
    out->any = o[1] != 0xffffffffu && count > 0;
    if (out->any)
        for (int a = 0; a < 3; a++) {
            out->lo[a] = (int)o[1 + a] - (1 << 20) + g->box_lo[a];
            out->hi[a] = (int)o[4 + a] - (1 << 20) + g->box_lo[a];
        }
    memcpy(&out->max_speed, &o[8], 4);
    if (count <= 0) return true;
    if (!g->copied_all) { // the used part of the bricks' data (the frame's copy brought only the header and the list)
        VkDeviceSize off = (VkDeviceSize)(OUT_BRICKS + (size_t)g->out_cap * 4) * 4;
        begin_cmd(g);
        out_copy(g, off, (VkDeviceSize)count * SMOKE_BRICK_WORDS * 4);
        VkQueryPool q = g->qpool;
        g->qpool = VK_NULL_HANDLE; // no timestamps in this one
        bool ok = submit(s, g);
        if (ok) wait_pending(s, g);
        g->qpool = q;
        if (!ok) return false;
    }
    double c2 = tl_time_seconds();
    out->origin = malloc(sizeof(int32_t) * 3 * (size_t)count);
    out->data = malloc(sizeof(uint32_t) * SMOKE_BRICK_WORDS * (size_t)count);
    int* order = malloc(sizeof(int) * 4 * (size_t)count);
    if (!out->origin || !out->data || !order) {
        free(order);
        smoke_packed_free(out);
        return false;
    }
    // sorted by brick (the GPU's order depends on scheduling: the cache must not)
    for (int b = 0; b < count; b++) {
        for (int a = 0; a < 3; a++) order[b * 4 + a] = (int32_t)o[OUT_BRICKS + b * 4 + a];
        order[b * 4 + 3] = b;
    }
    qsort(order, (size_t)count, sizeof(int) * 4, cmp_brick);
    const uint32_t* data = o + OUT_BRICKS + (size_t)g->out_cap * 4;
    for (int b = 0; b < count; b++) {
        int src = order[b * 4 + 3];
        for (int a = 0; a < 3; a++) out->origin[b * 3 + a] = order[b * 4 + a];
        memcpy(out->data + (size_t)b * SMOKE_BRICK_WORDS, data + (size_t)src * SMOKE_BRICK_WORDS, SMOKE_BRICK_WORDS * 4);
    }
    free(order);
    out->count = count;
    static int prof = -1;
    if (prof < 0) prof = getenv("TLENDER_SMOKE_PROFILE") != NULL;
    if (prof)
        fprintf(stderr, "[smoke collect] %d bricks: wait %.2f ms, copy %.2f ms, sort + memcpy %.2f ms\n", count, (c1 - c0) * 1000.0,
                (c2 - c1) * 1000.0, (tl_time_seconds() - c2) * 1000.0);
    return true;
}

bool smoke_gpu_display(const SmokeGpuGrid* g, VkImageView* scal, int box_lo[3], int n[3], uint64_t* serial) {
    if (!g || !g->ready || !g->alloc) return false;
    *scal = g->scal[g->spar].view;
    for (int a = 0; a < 3; a++) box_lo[a] = g->box_lo[a], n[a] = g->n[a];
    if (serial) *serial = g->serial;
    return true;
}

// --- Blocking readbacks (tests) -------------------------------------------------------------------------------------------

static bool read_image(SmokeGpu* s, SmokeGpuGrid* g, const GImg* im, void* dst, size_t bytes) {
    if (!g->read.buf || g->read.size < bytes) { // the image is copied into it: a transfer destination
        buf_destroy(s, &g->read);
        if (!buf_create(s, &g->read, bytes + bytes / 4, true, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT))
            return false;
    }
    wait_pending(s, g);
    begin_cmd(g);
    VkBufferImageCopy r;
    memset(&r, 0, sizeof r);
    r.imageSubresource = (VkImageSubresourceLayers){ VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    r.imageExtent = (VkExtent3D){ (uint32_t)im->w, (uint32_t)im->h, (uint32_t)im->d };
    vkCmdCopyImageToBuffer(g->cmd, im->img, VK_IMAGE_LAYOUT_GENERAL, g->read.buf, 1, &r);
    VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
    mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    vkCmdPipelineBarrier(g->cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    if (!submit(s, g)) return false;
    wait_pending(s, g);
    memcpy(dst, g->read.map, bytes);
    return true;
}

static float h2f(uint16_t h) {
    uint32_t sgn = (uint32_t)(h & 0x8000) << 16, e = (h >> 10) & 0x1f, m = h & 0x3ff, bits;
    if (e == 0) {
        if (m == 0) bits = sgn;
        else {
            e = 113;
            while (!(m & 0x400)) m <<= 1, e--;
            bits = sgn | (e << 23) | ((m & 0x3ff) << 13);
        }
    } else if (e == 31) bits = sgn | 0x7f800000u | (m << 13);
    else bits = sgn | ((e + 112) << 23) | (m << 13);
    float f;
    memcpy(&f, &bits, 4);
    return f;
}

bool smoke_gpu_read_state(SmokeGpu* s, SmokeGpuGrid* g, SmokeGrid* out) {
    if (!g->alloc) return false;
    int vres[3] = { g->vres[0], g->vres[1], g->vres[2] };
    if (!smoke_grid_init(out, vres, g->h, g->lo)) return false;
    if (!smoke_grid_resize(out, g->box_lo, g->n)) return false;
    size_t nc = (size_t)g->n[0] * g->n[1] * g->n[2], nf = (size_t)(g->n[0] + 1) * (g->n[1] + 1) * (g->n[2] + 1);
    size_t vb = nf * (g->vel32 ? 16 : 8);
    uint8_t* tmp = malloc(vb > nc * 8 ? vb : nc * 8);
    if (!tmp) return false;
    bool ok = read_image(s, g, &g->vel[g->vpar], tmp, vb);
    for (size_t f = 0; ok && f < nf; f++)
        for (int c = 0; c < 3; c++) {
            if (g->vel32) memcpy(&out->vel[f * 3 + c], tmp + f * 16 + c * 4, 4);
            else {
                uint16_t h;
                memcpy(&h, tmp + f * 8 + c * 2, 2);
                out->vel[f * 3 + c] = h2f(h);
            }
        }
    ok = ok && read_image(s, g, &g->scal[g->spar], tmp, nc * 8);
    for (size_t c = 0; ok && c < nc; c++)
        for (int ch = 0; ch < 4; ch++) {
            uint16_t h;
            memcpy(&h, tmp + c * 8 + ch * 2, 2);
            out->scal[c * 4 + ch] = h2f(h);
        }
    ok = ok && read_image(s, g, &g->lv[0].q, out->q, nc * 4);
    ok = ok && read_image(s, g, &g->aux, out->div_src, nc * 4);
    uint32_t* fl = malloc(nc * 4);
    ok = ok && fl && read_image(s, g, &g->lv[0].f, fl, nc * 4);
    for (size_t c = 0; ok && c < nc; c++) out->solid[c] = fl[c] ? 1 : 0;
    free(fl);
    free(tmp);
    return ok;
}

void smoke_gpu_grid_set_sdf(SmokeGpu* s, SmokeGpuGrid* g, VkBuffer set) {
    if (!s || !g) return;
    g->sdf_buf = set; // bound by the next frame's write_sets (after its wait for the one in flight)
}

void smoke_gpu_wait(SmokeGpu* s, SmokeGpuGrid* g) {
    // only the wait: the frame stays pending for smoke_gpu_collect
    if (s && g && g->pending) vkWaitForFences(s->device, 1, &g->fence, VK_TRUE, UINT64_MAX);
}

bool smoke_gpu_divergence(SmokeGpu* s, SmokeGpuGrid* g, float* div, float* max_speed) {
    if (!g->alloc) return false;
    wait_pending(s, g);
    write_sets(s, g);
    begin_cmd(g);
    uint32_t* out = g->out.map;
    out_header_reset(g);
    PushC pc;
    base_push(g, &pc, 0, 0);
    dispatch(s, g, M_DIVERGENCE, &pc, 0, g->n[0], g->n[1], g->n[2]);
    out_copy(g, 0, OUT_BRICKS * 4);
    if (!submit(s, g)) return false;
    wait_pending(s, g);
    memcpy(div, &out[9], 4);
    memcpy(max_speed, &out[8], 4);
    return true;
}

// --- Packed render data -------------------------------------------------------------------------------------------------

void smoke_packed_free(SmokePacked* p) {
    free(p->origin);
    free(p->data);
    memset(p, 0, sizeof *p);
}

size_t smoke_packed_bytes(const SmokePacked* p) {
    return (size_t)p->count * (12 + SMOKE_BRICK_WORDS * 4) + sizeof *p;
}

bool smoke_packed_copy(SmokePacked* dst, const SmokePacked* src) {
    *dst = *src;
    dst->origin = NULL, dst->data = NULL;
    if (!src->count) return true;
    dst->origin = malloc(sizeof(int32_t) * 3 * (size_t)src->count);
    dst->data = malloc(sizeof(uint32_t) * SMOKE_BRICK_WORDS * (size_t)src->count);
    if (!dst->origin || !dst->data) {
        smoke_packed_free(dst);
        return false;
    }
    memcpy(dst->origin, src->origin, sizeof(int32_t) * 3 * (size_t)src->count);
    memcpy(dst->data, src->data, sizeof(uint32_t) * SMOKE_BRICK_WORDS * (size_t)src->count);
    return true;
}

static uint16_t f2h(float f) {
    uint32_t x;
    memcpy(&x, &f, 4);
    uint32_t sgn = (x >> 16) & 0x8000, e = (x >> 23) & 0xff, m = x & 0x7fffff;
    if (e == 0xff) return (uint16_t)(sgn | 0x7c00 | (m ? 0x200 : 0));
    int ee = (int)e - 112;
    if (ee >= 31) return (uint16_t)(sgn | 0x7c00);
    if (ee <= 0) {
        if (ee < -10) return (uint16_t)sgn;
        m |= 0x800000;
        int sh = 14 - ee;
        uint32_t hm = m >> sh, rem = m & ((1u << sh) - 1), half = 1u << (sh - 1);
        if (rem > half || (rem == half && (hm & 1))) hm++;
        return (uint16_t)(sgn | hm);
    }
    uint32_t hm = m >> 13, rem = m & 0x1fff, h = sgn | ((uint32_t)ee << 10) | hm;
    if (rem > 0x1000 || (rem == 0x1000 && (hm & 1))) h++;
    return (uint16_t)h;
}

void smoke_packed_cell(const SmokePacked* p, int brick, int cell, float out[4]) {
    const uint32_t* w = p->data + (size_t)brick * SMOKE_BRICK_WORDS + (size_t)cell * 2;
    out[0] = h2f((uint16_t)(w[0] & 0xffff)), out[1] = h2f((uint16_t)(w[0] >> 16));
    out[2] = h2f((uint16_t)(w[1] & 0xffff)), out[3] = h2f((uint16_t)(w[1] >> 16));
}

typedef struct PackJob {
    const SmokeGrid* g;
    float threshold;
    uint8_t* occ;      // per brick of the box
} PackJob;

static void occ_rows(void* user, int start, int end) {
    PackJob* J = user;
    const SmokeGrid* g = J->g;
    int bx = g->n[0] / 8, by = g->n[1] / 8;
    for (int b = start; b < end; b++) {
        int i0 = (b % bx) * 8, j0 = ((b / bx) % by) * 8, k0 = (b / (bx * by)) * 8;
        bool occ = false;
        for (int k = k0; k < k0 + 8 && !occ; k++)
            for (int j = j0; j < j0 + 8 && !occ; j++)
                for (int i = i0; i < i0 + 8; i++) {
                    const float* s = &g->scal[((size_t)i + (size_t)g->n[0] * ((size_t)j + (size_t)g->n[1] * k)) * 4];
                    if (s[0] + fabsf(s[1]) + s[3] + s[2] > J->threshold) {
                        occ = true;
                        break;
                    }
                }
        J->occ[b] = occ;
    }
}

bool smoke_grid_pack(const SmokeGrid* g, float threshold, SmokePacked* out) {
    memset(out, 0, sizeof *out);
    if (threshold <= 0.0f) threshold = THRESHOLD;
    int bx = g->n[0] / 8, by = g->n[1] / 8, bz = g->n[2] / 8, nb = bx * by * bz;
    uint8_t* occ = calloc((size_t)(nb ? nb : 1), 1);
    if (!occ) return false;
    PackJob J = { g, threshold, occ };
    smoke_par_rows(nb, 1, occ_rows, &J);
    int count = 0;
    for (int b = 0; b < nb; b++) count += occ[b];
    if (count) {
        out->origin = malloc(sizeof(int32_t) * 3 * (size_t)count);
        out->data = malloc(sizeof(uint32_t) * SMOKE_BRICK_WORDS * (size_t)count);
        if (!out->origin || !out->data) {
            free(occ);
            smoke_packed_free(out);
            return false;
        }
    }
    // in brick order z, y, x (as the GPU's after sorting)
    int k = 0;
    for (int b = 0; b < nb; b++) {
        if (!occ[b]) continue;
        int i0 = (b % bx) * 8, j0 = ((b / bx) % by) * 8, k0 = (b / (bx * by)) * 8;
        out->origin[k * 3] = i0 + g->box_lo[0], out->origin[k * 3 + 1] = j0 + g->box_lo[1], out->origin[k * 3 + 2] = k0 + g->box_lo[2];
        uint32_t* w = out->data + (size_t)k * SMOKE_BRICK_WORDS;
        for (int c = 0; c < 512; c++) {
            int i = i0 + (c & 7), j = j0 + ((c >> 3) & 7), kk = k0 + (c >> 6);
            const float* s = &g->scal[((size_t)i + (size_t)g->n[0] * ((size_t)j + (size_t)g->n[1] * kk)) * 4];
            w[c * 2] = (uint32_t)f2h(s[0]) | ((uint32_t)f2h(s[1]) << 16);
            w[c * 2 + 1] = (uint32_t)f2h(s[2]) | ((uint32_t)f2h(s[3]) << 16);
            if (s[0] + fabsf(s[1]) + s[3] + s[2] > threshold) {
                int p[3] = { i + g->box_lo[0], j + g->box_lo[1], kk + g->box_lo[2] };
                for (int a = 0; a < 3; a++) {
                    if (!out->any || p[a] < out->lo[a]) out->lo[a] = p[a];
                    if (!out->any || p[a] > out->hi[a]) out->hi[a] = p[a];
                }
                out->any = true;
            }
        }
        k++;
    }
    out->count = count;
    // the GPU sorts by (z, y, x) of the brick origins: the same order here (bricks were walked x fastest)
    float vmax = 0.0f;
    size_t nf = (size_t)(g->n[0] + 1) * (g->n[1] + 1) * (g->n[2] + 1) * 3;
    for (size_t f = 0; f < nf; f++) vmax = fmaxf(vmax, fabsf(g->vel[f]));
    out->max_speed = vmax;
    free(occ);
    return true;
}

bool smoke_packed_to_volume(const SmokePacked* p, mat4 index_to_space, VolumeGridSet* out) {
    memset(out, 0, sizeof *out);
    static const char* names[4] = { "density", "temperature", "fuel", "flame" };
    VolumeGrid* gr[4];
    float h = v3_len(mat4_mul_dir(index_to_space, v3(1, 0, 0)));
    for (int c = 0; c < 4; c++) {
        gr[c] = volume_set_add(out, names[c], VG_FLOAT, h);
        if (!gr[c]) return false;
        gr[c]->grid_class = VG_CLASS_FOG;
        gr[c]->xform = index_to_space;
    }
    for (int b = 0; b < p->count; b++) {
        const int32_t* o = &p->origin[b * 3];
        VolumeLeaf* lf[4] = { NULL, NULL, NULL, NULL };
        for (int cell = 0; cell < 512; cell++) {
            float v[4];
            smoke_packed_cell(p, b, cell, v);
            for (int c = 0; c < 4; c++) {
                if (v[c] == 0.0f) continue;
                if (!lf[c]) lf[c] = volume_grid_touch_leaf(gr[c], o[0], o[1], o[2]);
                if (!lf[c]) return false;
                lf[c]->values[cell] = v[c];
                lf[c]->active[cell >> 6] |= 1ull << (cell & 63);
            }
        }
    }
    return true;
}

bool smoke_packed_from_volume(const VolumeGridSet* set, SmokePacked* out) {
    memset(out, 0, sizeof *out);
    static const char* names[4] = { "density", "temperature", "fuel", "flame" };
    const VolumeGrid* gr[4];
    for (int c = 0; c < 4; c++) gr[c] = volume_set_find(set, names[c]);
    // the union of the leaves (origins), deduplicated through a sort
    int total = 0;
    for (int c = 0; c < 4; c++) total += gr[c] ? gr[c]->leaf_count : 0;
    int32_t* org = malloc(sizeof(int32_t) * 4 * (size_t)(total ? total : 1));
    if (!org) return false;
    int n = 0;
    for (int c = 0; c < 4; c++)
        for (int l = 0; gr[c] && l < gr[c]->leaf_count; l++) {
            for (int a = 0; a < 3; a++) org[n * 4 + a] = gr[c]->leaves[l].origin[a];
            org[n * 4 + 3] = 0;
            n++;
        }
    qsort(org, (size_t)n, sizeof(int32_t) * 4, cmp_brick);
    int u = 0;
    for (int i = 0; i < n; i++)
        if (i == 0 || cmp_brick(&org[i * 4], &org[(u - 1) * 4]) != 0) memmove(&org[u++ * 4], &org[i * 4], sizeof(int32_t) * 4);
    if (u) {
        out->origin = malloc(sizeof(int32_t) * 3 * (size_t)u);
        out->data = calloc((size_t)u * SMOKE_BRICK_WORDS, sizeof(uint32_t));
        if (!out->origin || !out->data) {
            free(org);
            smoke_packed_free(out);
            return false;
        }
    }
    for (int b = 0; b < u; b++) {
        for (int a = 0; a < 3; a++) out->origin[b * 3 + a] = org[b * 4 + a];
        uint32_t* w = out->data + (size_t)b * SMOKE_BRICK_WORDS;
        float vals[4][512];
        for (int c = 0; c < 4; c++) {
            const VolumeLeaf* lf = gr[c] ? volume_grid_leaf(gr[c], org[b * 4], org[b * 4 + 1], org[b * 4 + 2]) : NULL;
            for (int cell = 0; cell < 512; cell++) vals[c][cell] = lf ? lf->values[cell] : 0.0f;
        }
        for (int cell = 0; cell < 512; cell++) {
            w[cell * 2] = (uint32_t)f2h(vals[0][cell]) | ((uint32_t)f2h(vals[1][cell]) << 16);
            w[cell * 2 + 1] = (uint32_t)f2h(vals[2][cell]) | ((uint32_t)f2h(vals[3][cell]) << 16);
            if (vals[0][cell] + fabsf(vals[1][cell]) + vals[2][cell] + vals[3][cell] > THRESHOLD) {
                int p[3] = { org[b * 4] + (cell & 7), org[b * 4 + 1] + ((cell >> 3) & 7), org[b * 4 + 2] + (cell >> 6) };
                for (int a = 0; a < 3; a++) {
                    if (!out->any || p[a] < out->lo[a]) out->lo[a] = p[a];
                    if (!out->any || p[a] > out->hi[a]) out->hi[a] = p[a];
                }
                out->any = true;
            }
        }
    }
    out->count = u;
    free(org);
    return true;
}

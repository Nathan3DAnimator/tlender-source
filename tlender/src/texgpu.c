// The texturing's GPU composite and its viewport drawing (texgpu.h).
#include "texgpu.h"
#include "gpu_pipeline_cache.h"
#include "vkctx.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"
#include "scene.h"
#include "texcomp.h"
#include "view3d.h"

static const uint32_t texcomp_comp_spv[] =
#include "texcomp.comp.inc"
    ;
static const uint32_t tex_vert_spv[] =
#include "tex.vert.inc"
    ;
static const uint32_t texpaint_frag_spv[] =
#include "texpaint.frag.inc"
    ;

#define OUTS (TCH_COUNT + 1)
#define GARBAGE_FRAMES 4
#define CLASS_WORDS(c) (4096u << (c)) // block sizes: R8, RG8/R16F, RGBA8/RG16F/R32F, RGBA16F
enum { OF_R8 = 0, OF_RGBA8, OF_R16F, OF_RGBA16F };

typedef struct GBuf {
    VkBuffer buf;
    VkDeviceMemory mem;
    VkDeviceSize size;
    void* map;
} GBuf;

typedef struct GImage {
    VkImage image;
    VkDeviceMemory mem;
    VkImageView view; // 2D array
    VkImageView* layer_view; // per tile (the 2D view's ImGui textures), lazy
    VkFormat format;
    int ofmt, w, h, layers, levels;
    VkImageLayout layout;
} GImage;

typedef struct PlaneTrack {
    const TexPlane* plane;
    uint32_t rev;
    TexBlock** table; // the blocks it had at the last upload
    int nblocks;
    bool seen;
} PlaneTrack;

typedef struct GSet {
    uint32_t proj, uid;
    int w, h, tiles;
    int tile_numbers[64];
    GImage out[OUTS];
    bool has[OUTS];
    uint64_t prog_key[OUTS];   // the last composite (ops + planes); 0: never
    GBuf meta;                 // device
    VkDescriptorSet comp[2];   // per frame slot
    uint64_t comp_gen[2];      // the buffers' generation each was written with
    VkDescriptorSet draw;
    uint64_t draw_gen;
    GBuf tilemap;              // device: 1000 ints
    PlaneTrack* tracks;
    int ntracks, ctracks;
    uint64_t last_used;
    uint32_t revision;         // TexSet.revision seen
} GSet;

typedef struct Garbage {
    int kind; // 0 buffer, 1 image, 2 view, 3 descriptor set (comp pool), 4 descriptor set (draw pool)
    GBuf buf;
    GImage img;
    VkImageView view;
    VkDescriptorSet set;
    uint64_t frame;
} Garbage;

struct TexGpu {
    VkPhysicalDevice gpu;
    VkDevice device;
    VkQueue queue;
    uint32_t family;
    VkPhysicalDeviceMemoryProperties mem;
    VkDeviceSize max_storage;
    float timestamp_ns;
    VkQueryPool queries;
    VkCommandPool pool;
    VkFence fence;
    uint16_t id;
    bool ok, draw_ok;
    char error[160];
    // compute
    VkDescriptorSetLayout comp_dsl;
    VkPipelineLayout comp_layout;
    VkPipeline comp;
    VkDescriptorPool comp_pool;
    VkSampler nearest, linear;
    // the block pool
    GBuf blocks;
    uint32_t pool_words, pool_used; // capacity, high water mark
    uint32_t* free_list[4];
    int free_count[4], free_cap[4];
    uint64_t gen;              // bumped when the pool or the scratch buffer is replaced
    GBuf scratch;
    GBuf stage[2];             // per frame slot (host)
    VkDeviceSize stage_used;
    VkDeviceSize stage_need;   // what a frame that ran out of staging needed (the next one asks for more)
    // drawing
    VkDescriptorSetLayout draw_dsl;
    VkPipelineLayout draw_layout;
    VkPipeline draw_pipe, draw_xray;
    VkDescriptorPool draw_pool;
    GImage dummy;              // 1x1 for the channels a set does not have
    // sets
    GSet** sets;
    int nsets, csets;
    Garbage* garbage;
    int ngarbage, cgarbage;
    uint64_t frame;
    // last prepare
    int stat_uploaded, stat_composited;
    double stat_ms;
};

static int g_next_dev = 1;

// --- Basic objects ------------------------------------------------------------------------------------------------

static bool fail(TexGpu* g, const char* what) {
    snprintf(g->error, sizeof g->error, "%s", what);
    return false;
}

static uint32_t mem_type(TexGpu* g, uint32_t bits, VkMemoryPropertyFlags want) {
    for (uint32_t i = 0; i < g->mem.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (g->mem.memoryTypes[i].propertyFlags & want) == want) return i;
    return UINT32_MAX;
}

static void buf_destroy(TexGpu* g, GBuf* b) {
    if (b->map) vkUnmapMemory(g->device, b->mem);
    if (b->buf) vkDestroyBuffer(g->device, b->buf, NULL);
    if (b->mem) vkFreeMemory(g->device, b->mem, NULL);
    memset(b, 0, sizeof *b);
}

static bool buf_create(TexGpu* g, GBuf* b, VkDeviceSize size, VkBufferUsageFlags usage, bool host) {
    memset(b, 0, sizeof *b);
    if (size < 64) size = 64;
    VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    bi.size = size;
    bi.usage = usage;
    if (vkCreateBuffer(g->device, &bi, NULL, &b->buf) != VK_SUCCESS) return false;
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(g->device, b->buf, &req);
    VkMemoryPropertyFlags want = host ? VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
                                      : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = mem_type(g, req.memoryTypeBits, want);
    if (ai.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(g->device, &ai, NULL, &b->mem) != VK_SUCCESS) {
        vkDestroyBuffer(g->device, b->buf, NULL);
        b->buf = VK_NULL_HANDLE;
        return false;
    }
    vkBindBufferMemory(g->device, b->buf, b->mem, 0);
    b->size = size;
    if (host && vkMapMemory(g->device, b->mem, 0, size, 0, &b->map) != VK_SUCCESS) {
        buf_destroy(g, b);
        return false;
    }
    return true;
}

static void image_destroy(TexGpu* g, GImage* im) {
    if (im->layer_view)
        for (int i = 0; i < im->layers; i++)
            if (im->layer_view[i]) vkDestroyImageView(g->device, im->layer_view[i], NULL);
    free(im->layer_view);
    if (im->view) vkDestroyImageView(g->device, im->view, NULL);
    if (im->image) vkDestroyImage(g->device, im->image, NULL);
    if (im->mem) vkFreeMemory(g->device, im->mem, NULL);
    memset(im, 0, sizeof *im);
}

static VkFormat ofmt_vk(int ofmt) {
    return ofmt == OF_R8 ? VK_FORMAT_R8_UNORM : ofmt == OF_RGBA8 ? VK_FORMAT_R8G8B8A8_UNORM
           : ofmt == OF_R16F ? VK_FORMAT_R16_SFLOAT : VK_FORMAT_R16G16B16A16_SFLOAT;
}
static int ofmt_bytes(int ofmt) { return ofmt == OF_R8 ? 1 : ofmt == OF_RGBA8 ? 4 : ofmt == OF_R16F ? 2 : 8; }

static bool format_mips(TexGpu* g, VkFormat f) {
    VkFormatProperties fp;
    vkGetPhysicalDeviceFormatProperties(g->gpu, f, &fp);
    VkFormatFeatureFlags need = VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT |
                                VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    return (fp.optimalTilingFeatures & need) == need;
}

static bool image_create(TexGpu* g, GImage* im, int ofmt, int w, int h, int layers, bool mips) {
    memset(im, 0, sizeof *im);
    im->format = ofmt_vk(ofmt);
    im->ofmt = ofmt;
    im->w = w;
    im->h = h;
    im->layers = layers;
    int levels = 1;
    if (mips && format_mips(g, im->format))
        for (int s = w > h ? w : h; s > 1; s >>= 1) levels++;
    im->levels = levels;
    VkImageCreateInfo ci = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = im->format;
    ci.extent = (VkExtent3D){ (uint32_t)w, (uint32_t)h, 1 };
    ci.mipLevels = (uint32_t)levels;
    ci.arrayLayers = (uint32_t)layers;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(g->device, &ci, NULL, &im->image) != VK_SUCCESS) return false;
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(g->device, im->image, &req);
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = mem_type(g, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (ai.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(g->device, &ai, NULL, &im->mem) != VK_SUCCESS) {
        image_destroy(g, im);
        return false;
    }
    vkBindImageMemory(g->device, im->image, im->mem, 0);
    VkImageViewCreateInfo vi = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    vi.image = im->image;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    vi.format = im->format;
    vi.subresourceRange = (VkImageSubresourceRange){ VK_IMAGE_ASPECT_COLOR_BIT, 0, (uint32_t)levels, 0, (uint32_t)layers };
    if (vkCreateImageView(g->device, &vi, NULL, &im->view) != VK_SUCCESS) {
        image_destroy(g, im);
        return false;
    }
    im->layout = VK_IMAGE_LAYOUT_UNDEFINED;
    return true;
}

static VkCommandBuffer once_begin(TexGpu* g) {
    VkCommandBufferAllocateInfo ai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
    ai.commandPool = g->pool;
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount = 1;
    VkCommandBuffer cmd;
    if (vkAllocateCommandBuffers(g->device, &ai, &cmd) != VK_SUCCESS) return VK_NULL_HANDLE;
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &bi);
    return cmd;
}

static bool once_end(TexGpu* g, VkCommandBuffer cmd) {
    vkEndCommandBuffer(cmd);
    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    vkResetFences(g->device, 1, &g->fence);
    bool ok = vkQueueSubmit(g->queue, 1, &si, g->fence) == VK_SUCCESS &&
              vkWaitForFences(g->device, 1, &g->fence, VK_TRUE, UINT64_MAX) == VK_SUCCESS;
    vkFreeCommandBuffers(g->device, g->pool, 1, &cmd);
    return ok;
}

static void barrier(VkCommandBuffer cmd, VkPipelineStageFlags src, VkAccessFlags sa, VkPipelineStageFlags dst, VkAccessFlags da) {
    VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
    mb.srcAccessMask = sa;
    mb.dstAccessMask = da;
    vkCmdPipelineBarrier(cmd, src, dst, 0, 1, &mb, 0, NULL, 0, NULL);
}

static void image_layout(VkCommandBuffer cmd, GImage* im, VkImageLayout to, int base_level, int levels,
                         VkPipelineStageFlags src, VkAccessFlags sa, VkPipelineStageFlags dst, VkAccessFlags da) {
    VkImageMemoryBarrier b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
    b.oldLayout = im->layout == VK_IMAGE_LAYOUT_UNDEFINED ? VK_IMAGE_LAYOUT_UNDEFINED : im->layout;
    b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = im->image;
    b.subresourceRange = (VkImageSubresourceRange){ VK_IMAGE_ASPECT_COLOR_BIT, (uint32_t)base_level, (uint32_t)levels, 0,
                                                    (uint32_t)im->layers };
    b.srcAccessMask = sa;
    b.dstAccessMask = da;
    vkCmdPipelineBarrier(cmd, src, dst, 0, 0, NULL, 0, NULL, 1, &b);
}

static void defer_buf(TexGpu* g, GBuf* b) {
    if (!b->buf) return;
    if (g->ngarbage == g->cgarbage) {
        int c = g->cgarbage ? g->cgarbage * 2 : 32;
        Garbage* n = realloc(g->garbage, sizeof *n * (size_t)c);
        if (!n) {
            vkDeviceWaitIdle(g->device);
            buf_destroy(g, b);
            return;
        }
        g->garbage = n;
        g->cgarbage = c;
    }
    Garbage* x = &g->garbage[g->ngarbage++];
    memset(x, 0, sizeof *x);
    x->kind = 0;
    x->buf = *b;
    x->frame = g->frame;
    memset(b, 0, sizeof *b);
}

static void defer_image(TexGpu* g, GImage* im) {
    if (!im->image) return;
    if (g->ngarbage == g->cgarbage) {
        int c = g->cgarbage ? g->cgarbage * 2 : 32;
        Garbage* n = realloc(g->garbage, sizeof *n * (size_t)c);
        if (!n) {
            vkDeviceWaitIdle(g->device);
            image_destroy(g, im);
            return;
        }
        g->garbage = n;
        g->cgarbage = c;
    }
    Garbage* x = &g->garbage[g->ngarbage++];
    memset(x, 0, sizeof *x);
    x->kind = 1;
    x->img = *im;
    x->frame = g->frame;
    memset(im, 0, sizeof *im);
}

static void defer_set(TexGpu* g, VkDescriptorSet set, int kind) {
    if (!set) return;
    if (g->ngarbage == g->cgarbage) {
        int c = g->cgarbage ? g->cgarbage * 2 : 32;
        Garbage* n = realloc(g->garbage, sizeof *n * (size_t)c);
        if (!n) return; // leaked into the pool until destroy
        g->garbage = n;
        g->cgarbage = c;
    }
    Garbage* x = &g->garbage[g->ngarbage++];
    memset(x, 0, sizeof *x);
    x->kind = kind;
    x->set = set;
    x->frame = g->frame;
}

void texgpu_collect(TexGpu* g, int slot) {
    (void)slot;
    if (!g) return;
    g->frame++;
    int k = 0;
    for (int i = 0; i < g->ngarbage; i++) {
        Garbage* x = &g->garbage[i];
        if (g->frame - x->frame < GARBAGE_FRAMES) {
            g->garbage[k++] = *x;
            continue;
        }
        if (x->kind == 0) buf_destroy(g, &x->buf);
        else if (x->kind == 1) image_destroy(g, &x->img);
        else if (x->kind == 3) vkFreeDescriptorSets(g->device, g->comp_pool, 1, &x->set);
        else if (x->kind == 4) vkFreeDescriptorSets(g->device, g->draw_pool, 1, &x->set);
    }
    g->ngarbage = k;
    // returned block slots
    TexDeadSlot dead[256];
    int n;
    while ((n = texstore_take_dead(dead, 256)) > 0) {
        for (int i = 0; i < n; i++) {
            if (dead[i].dev != g->id) continue;
            int cls = dead[i].fmt == TPF_R8 ? 0 : (dead[i].fmt == TPF_RG8 || dead[i].fmt == TPF_R16F) ? 1 : dead[i].fmt == TPF_RGBA16F ? 3 : 2;
            if (g->free_count[cls] == g->free_cap[cls]) {
                int c = g->free_cap[cls] ? g->free_cap[cls] * 2 : 256;
                uint32_t* f = realloc(g->free_list[cls], sizeof *f * (size_t)c);
                if (!f) continue;
                g->free_list[cls] = f;
                g->free_cap[cls] = c;
            }
            g->free_list[cls][g->free_count[cls]++] = dead[i].slot;
        }
        if (n < 256) break;
    }
}

// --- Device -------------------------------------------------------------------------------------------------------

static VkShaderModule module(VkDevice device, const uint32_t* code, size_t size) {
    VkShaderModuleCreateInfo ci = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    ci.codeSize = size;
    ci.pCode = code;
    VkShaderModule m = VK_NULL_HANDLE;
    vkCreateShaderModule(device, &ci, NULL, &m);
    return m;
}

typedef struct CompPush {
    uint32_t prog, planes, list, out_base, out_fmt, kind, mode;
    float strength;
} CompPush;

TexGpu* texgpu_create(VkPhysicalDevice gpu, VkDevice device, VkQueue queue, uint32_t family) {
    TexGpu* g = calloc(1, sizeof *g);
    if (!g) return NULL;
    g->gpu = gpu;
    g->device = device;
    g->queue = queue;
    g->family = family;
    g->id = (uint16_t)(g_next_dev++);
    vkGetPhysicalDeviceMemoryProperties(gpu, &g->mem);
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(gpu, &props);
    g->max_storage = props.limits.maxStorageBufferRange;
    g->timestamp_ns = props.limits.timestampPeriod;
    VkCommandPoolCreateInfo pi = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
    pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT | VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    pi.queueFamilyIndex = family;
    if (vkCreateCommandPool(device, &pi, NULL, &g->pool) != VK_SUCCESS) return fail(g, "command pool"), g;
    VkFenceCreateInfo fi = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    if (vkCreateFence(device, &fi, NULL, &g->fence) != VK_SUCCESS) return fail(g, "fence"), g;
    VkQueryPoolCreateInfo qi = { VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO };
    qi.queryType = VK_QUERY_TYPE_TIMESTAMP;
    qi.queryCount = 2;
    vkCreateQueryPool(device, &qi, NULL, &g->queries);
    VkDescriptorSetLayoutBinding b[5] = {
        { 0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
        { 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
        { 2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
        { 3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
        { 4, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
    };
    VkDescriptorSetLayoutCreateInfo li = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    li.bindingCount = 5;
    li.pBindings = b;
    if (vkCreateDescriptorSetLayout(device, &li, NULL, &g->comp_dsl) != VK_SUCCESS) return fail(g, "layout"), g;
    VkPushConstantRange pr = { VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(CompPush) };
    VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    pli.setLayoutCount = 1;
    pli.pSetLayouts = &g->comp_dsl;
    pli.pushConstantRangeCount = 1;
    pli.pPushConstantRanges = &pr;
    if (vkCreatePipelineLayout(device, &pli, NULL, &g->comp_layout) != VK_SUCCESS) return fail(g, "pipeline layout"), g;
    VkShaderModule m = module(device, texcomp_comp_spv, sizeof texcomp_comp_spv);
    if (!m) return fail(g, "shader"), g;
    VkComputePipelineCreateInfo ci = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
    ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    ci.stage.module = m;
    ci.stage.pName = "main";
    ci.layout = g->comp_layout;
    VkResult r = vkCreateComputePipelines(device, gpu_pipeline_cache(), 1, &ci, NULL, &g->comp);
    vkDestroyShaderModule(device, m, NULL);
    if (r != VK_SUCCESS) return fail(g, "compute pipeline"), g;
    VkDescriptorPoolSize ps[2] = { { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 3 * 512 },
                                   { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2 * 512 } };
    VkDescriptorPoolCreateInfo dpi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    dpi.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    dpi.maxSets = 512;
    dpi.poolSizeCount = 2;
    dpi.pPoolSizes = ps;
    if (vkCreateDescriptorPool(device, &dpi, NULL, &g->comp_pool) != VK_SUCCESS) return fail(g, "descriptor pool"), g;
    VkSamplerCreateInfo si = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
    si.magFilter = si.minFilter = VK_FILTER_NEAREST;
    si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    si.maxLod = 0.0f;
    if (vkCreateSampler(device, &si, NULL, &g->nearest) != VK_SUCCESS) return fail(g, "sampler"), g;
    si.magFilter = si.minFilter = VK_FILTER_LINEAR;
    si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    si.maxLod = 16.0f;
    if (vkCreateSampler(device, &si, NULL, &g->linear) != VK_SUCCESS) return fail(g, "sampler"), g;
    // a 1x1 image for the missing inputs (made in the first prepare: it needs a command buffer to set its layout)
    if (!image_create(g, &g->dummy, OF_RGBA8, 1, 1, 1, false)) return fail(g, "image"), g;
    g->ok = true;
    return g;
}

bool texgpu_ok(const TexGpu* g) { return g && g->ok; }
const char* texgpu_error(const TexGpu* g) { return g ? g->error : "no device"; }

static void set_destroy(TexGpu* g, GSet* s, bool now) {
    for (int i = 0; i < OUTS; i++) {
        if (now) image_destroy(g, &s->out[i]);
        else defer_image(g, &s->out[i]);
    }
    if (now) {
        buf_destroy(g, &s->meta);
        buf_destroy(g, &s->tilemap);
    } else {
        defer_buf(g, &s->meta);
        defer_buf(g, &s->tilemap);
        defer_set(g, s->comp[0], 3);
        defer_set(g, s->comp[1], 3);
        defer_set(g, s->draw, 4);
    }
    for (int i = 0; i < s->ntracks; i++) free(s->tracks[i].table);
    free(s->tracks);
    free(s);
}

void texgpu_destroy(TexGpu* g) {
    if (!g) return;
    for (int i = 0; i < g->nsets; i++) set_destroy(g, g->sets[i], true);
    free(g->sets);
    for (int i = 0; i < g->ngarbage; i++) {
        if (g->garbage[i].kind == 0) buf_destroy(g, &g->garbage[i].buf);
        else if (g->garbage[i].kind == 1) image_destroy(g, &g->garbage[i].img);
    }
    free(g->garbage);
    buf_destroy(g, &g->blocks);
    buf_destroy(g, &g->scratch);
    buf_destroy(g, &g->stage[0]);
    buf_destroy(g, &g->stage[1]);
    image_destroy(g, &g->dummy);
    for (int c = 0; c < 4; c++) free(g->free_list[c]);
    if (g->draw_pipe) vkDestroyPipeline(g->device, g->draw_pipe, NULL);
    if (g->draw_xray) vkDestroyPipeline(g->device, g->draw_xray, NULL);
    if (g->draw_layout) vkDestroyPipelineLayout(g->device, g->draw_layout, NULL);
    if (g->draw_dsl) vkDestroyDescriptorSetLayout(g->device, g->draw_dsl, NULL);
    if (g->draw_pool) vkDestroyDescriptorPool(g->device, g->draw_pool, NULL);
    if (g->comp) vkDestroyPipeline(g->device, g->comp, NULL);
    if (g->comp_layout) vkDestroyPipelineLayout(g->device, g->comp_layout, NULL);
    if (g->comp_dsl) vkDestroyDescriptorSetLayout(g->device, g->comp_dsl, NULL);
    if (g->comp_pool) vkDestroyDescriptorPool(g->device, g->comp_pool, NULL);
    if (g->nearest) vkDestroySampler(g->device, g->nearest, NULL);
    if (g->linear) vkDestroySampler(g->device, g->linear, NULL);
    if (g->queries) vkDestroyQueryPool(g->device, g->queries, NULL);
    if (g->fence) vkDestroyFence(g->device, g->fence, NULL);
    if (g->pool) vkDestroyCommandPool(g->device, g->pool, NULL);
    free(g);
}

// --- The block pool -----------------------------------------------------------------------------------------------

static int fmt_class(int fmt) {
    return fmt == TPF_R8 ? 0 : (fmt == TPF_RG8 || fmt == TPF_R16F) ? 1 : fmt == TPF_RGBA16F ? 3 : 2;
}

// Room for `words` more words in the pool buffer: grown by half again (the old content copied in cmd).
static bool pool_reserve(TexGpu* g, VkCommandBuffer cmd, uint32_t words) {
    uint64_t need = (uint64_t)g->pool_used + words;
    if (g->blocks.buf && need <= g->pool_words) return true;
    uint64_t cap = g->pool_words ? g->pool_words : (16u << 20); // 64 MB to start
    while (cap < need) cap += cap / 2;
    if (cap * 4 > g->max_storage) cap = g->max_storage / 4;
    if (cap < need) return fail(g, "pool full");
    GBuf nb;
    if (!buf_create(g, &nb, cap * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                         VK_BUFFER_USAGE_TRANSFER_SRC_BIT, false))
        return fail(g, "pool memory");
    if (g->blocks.buf && g->pool_used) {
        VkBufferCopy c = { 0, 0, (VkDeviceSize)g->pool_used * 4 };
        barrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
        vkCmdCopyBuffer(cmd, g->blocks.buf, nb.buf, 1, &c);
    }
    defer_buf(g, &g->blocks);
    g->blocks = nb;
    g->pool_words = (uint32_t)cap;
    g->gen++;
    return true;
}

static bool pool_alloc(TexGpu* g, VkCommandBuffer cmd, int fmt, uint32_t* slot) {
    int c = fmt_class(fmt);
    if (g->free_count[c] > 0) {
        *slot = g->free_list[c][--g->free_count[c]];
        return true;
    }
    uint32_t words = CLASS_WORDS(c);
    if (!pool_reserve(g, cmd, words)) return false;
    *slot = g->pool_used;
    g->pool_used += words;
    return true;
}

// Staging memory of this frame (grown when needed: the slot's previous frame is done).
static void* stage_take(TexGpu* g, int slot, VkDeviceSize bytes, VkDeviceSize* offset) {
    GBuf* s = &g->stage[slot];
    VkDeviceSize at = (g->stage_used + 15) & ~(VkDeviceSize)15;
    if (!s->buf || at + bytes > s->size) {
        if (at + bytes > g->stage_need) g->stage_need = at + bytes;
        return NULL;
    }
    *offset = at;
    g->stage_used = at + bytes;
    return (uint8_t*)s->map + at;
}

static bool stage_fit(TexGpu* g, int slot, VkDeviceSize bytes) {
    GBuf* s = &g->stage[slot];
    if (s->buf && s->size >= bytes) return true;
    // the old one may still hold this frame's earlier copies: only grow at the start of a frame (bytes = the total)
    VkDeviceSize cap = s->size ? s->size : (8u << 20);
    while (cap < bytes) cap *= 2;
    defer_buf(g, s);
    return buf_create(g, s, cap, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true);
}

// --- Sets ---------------------------------------------------------------------------------------------------------

static GSet* set_find(TexGpu* g, uint32_t uid) {
    for (int i = 0; i < g->nsets; i++)
        if (g->sets[i]->uid == uid) return g->sets[i];
    return NULL;
}

static int out_format(const TexSet* t, int out) {
    if (out == TEXGPU_DISPLAY) return OF_R8;
    if (out == TCH_NORMAL) return OF_RGBA16F; // the normal with the height
    bool color = texchannel_def(out)->kind != TCK_GRAY;
    bool b8 = texformat_8bit(t->ch[out].format);
    return color ? (b8 ? OF_RGBA8 : OF_RGBA16F) : (b8 ? OF_R8 : OF_R16F);
}

static bool output_wanted(const TexSet* t, int out) {
    if (out == TEXGPU_DISPLAY) return true;
    if (out == TCH_NORMAL) return t->ch[TCH_NORMAL].on || t->ch[TCH_HEIGHT].on;
    return t->ch[out].on;
}

// The set's GPU state, made again when its size, tiles or channels' formats changed.
static GSet* set_get(TexGpu* g, VkCommandBuffer cmd, const TexProject* p, const TexSet* t) {
    GSet* s = set_find(g, t->uid);
    bool same = s && s->w == t->width && s->h == t->height && s->tiles == t->tile_count;
    for (int o = 0; same && o < OUTS; o++) {
        bool want = output_wanted(t, o);
        same = s->has[o] == want && (!want || s->out[o].ofmt == out_format(t, o));
    }
    if (same) return s;
    if (s) { // recreate
        for (int i = 0; i < g->nsets; i++)
            if (g->sets[i] == s) {
                g->sets[i] = g->sets[--g->nsets];
                break;
            }
        set_destroy(g, s, false);
    }
    s = calloc(1, sizeof *s);
    if (!s) return NULL;
    s->proj = p->uid;
    s->uid = t->uid;
    s->w = t->width;
    s->h = t->height;
    s->tiles = t->tile_count;
    for (int i = 0; i < t->tile_count && i < 64; i++) s->tile_numbers[i] = t->tiles[i];
    for (int o = 0; o < OUTS; o++) {
        if (!output_wanted(t, o)) continue;
        if (!image_create(g, &s->out[o], out_format(t, o), t->width, t->height, t->tile_count, o != TEXGPU_DISPLAY)) {
            set_destroy(g, s, true);
            fail(g, "texture memory");
            return NULL;
        }
        s->has[o] = true;
        // start in shader-read layout with the channel's default (cleared), so the first draw has something
        image_layout(cmd, &s->out[o], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, s->out[o].levels, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                     0, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
        s->out[o].layout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        VkClearColorValue cc;
        const float* d = o < TCH_COUNT ? texchannel_def(o)->def : (const float[3]){ 0, 0, 0 };
        cc.float32[0] = d[0];
        cc.float32[1] = d[1];
        cc.float32[2] = d[2];
        cc.float32[3] = 1.0f;
        VkImageSubresourceRange rr = { VK_IMAGE_ASPECT_COLOR_BIT, 0, (uint32_t)s->out[o].levels, 0, (uint32_t)s->out[o].layers };
        vkCmdClearColorImage(cmd, s->out[o].image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &cc, 1, &rr);
        image_layout(cmd, &s->out[o], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0, s->out[o].levels,
                     VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                     VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
        s->out[o].layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }
    if (!buf_create(g, &s->tilemap, 1000 * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, false)) {
        set_destroy(g, s, true);
        return NULL;
    }
    if (g->nsets == g->csets) {
        int c = g->csets ? g->csets * 2 : 8;
        GSet** n = realloc(g->sets, sizeof *n * (size_t)c);
        if (!n) {
            set_destroy(g, s, true);
            return NULL;
        }
        g->sets = n;
        g->csets = c;
    }
    g->sets[g->nsets++] = s;
    return s;
}

static PlaneTrack* track_of(GSet* s, const TexPlane* p) {
    for (int i = 0; i < s->ntracks; i++)
        if (s->tracks[i].plane == p) return &s->tracks[i];
    if (s->ntracks == s->ctracks) {
        int c = s->ctracks ? s->ctracks * 2 : 32;
        PlaneTrack* n = realloc(s->tracks, sizeof *n * (size_t)c);
        if (!n) return NULL;
        s->tracks = n;
        s->ctracks = c;
    }
    PlaneTrack* t = &s->tracks[s->ntracks++];
    memset(t, 0, sizeof *t);
    t->plane = p;
    return t;
}

// --- One frame ----------------------------------------------------------------------------------------------------

typedef struct OutWork {
    int out;
    TexProgram pr;
    uint32_t* remap;       // program plane index -> the set's plane list
    bool full;
    int* blocks;           // block indices (tile * bw * bh + by * bw + bx)
    int nblocks;
    uint32_t prog_at, list_at; // word offsets in meta
    uint64_t key;
} OutWork;

typedef struct Upload {
    VkDeviceSize src;
    uint32_t dst_word, words;
} Upload;

typedef struct SetWork {
    GSet* gs;
    TexSet* t;
    OutWork out[OUTS];
    int nout;
    const TexPlane** planes; // the set's plane list (every output's planes)
    int nplanes, cplanes;
    uint8_t* plane_dirty_blocks; // per plane * blocks: changed this frame
    uint32_t planes_at, tables_at, meta_words;
    int nb; // blocks of one plane (all tiles)
} SetWork;

static uint64_t fnv(uint64_t h, const void* d, size_t n) {
    const uint8_t* p = d;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

static int plane_index(SetWork* w, const TexPlane* p) {
    for (int i = 0; i < w->nplanes; i++)
        if (w->planes[i] == p) return i;
    if (w->nplanes == w->cplanes) {
        int c = w->cplanes ? w->cplanes * 2 : 32;
        const TexPlane** n = realloc((void*)w->planes, sizeof *n * (size_t)c);
        if (!n) return -1;
        w->planes = n;
        w->cplanes = c;
    }
    w->planes[w->nplanes] = p;
    return w->nplanes++;
}

static void work_free(SetWork* w) {
    for (int i = 0; i < w->nout; i++) {
        texprogram_free(&w->out[i].pr);
        free(w->out[i].remap);
        free(w->out[i].blocks);
    }
    free((void*)w->planes);
    free(w->plane_dirty_blocks);
    memset(w, 0, sizeof *w);
}

// The programs and plane list of a set this frame.
static bool work_build(TexGpu* g, SetWork* w, Scene* s, TexProject* p, TexSet* t, const TexGpuView* view) {
    w->t = t;
    for (int o = 0; o < OUTS; o++) {
        if (!w->gs->has[o]) continue;
        OutWork* ow = &w->out[w->nout];
        memset(ow, 0, sizeof *ow);
        ow->out = o;
        bool ok;
        if (o == TEXGPU_DISPLAY) {
            int layer = view && view->display == TDM_MASK && p->active_set == (int)(t - p->sets) ? t->active : -1;
            ok = texcomp_mask_program(s, p, t, layer, &ow->pr);
        } else if (o == TCH_NORMAL && !t->ch[TCH_NORMAL].on) {
            ok = texcomp_program(s, p, t, TCH_NORMAL, &ow->pr); // the flat base only (no layer reads a channel that is off)
        } else {
            ok = texcomp_program(s, p, t, o, &ow->pr);
        }
        if (!ok) continue;
        ow->remap = malloc(sizeof(uint32_t) * (size_t)(ow->pr.plane_count ? ow->pr.plane_count : 1));
        if (!ow->remap) {
            texprogram_free(&ow->pr);
            continue;
        }
        for (int i = 0; i < ow->pr.plane_count; i++) ow->remap[i] = (uint32_t)plane_index(w, ow->pr.planes[i]);
        w->nout++;
    }
    (void)g;
    return true;
}

// Uploads the blocks of the set's planes that are new or changed; marks the blocks whose table entry changed.
static bool work_upload(TexGpu* g, VkCommandBuffer cmd, int slot, SetWork* w, Upload** ups, int* nups, int* cups) {
    GSet* gs = w->gs;
    int bw = (gs->w + TEX_BLOCK - 1) / TEX_BLOCK, bh = (gs->h + TEX_BLOCK - 1) / TEX_BLOCK;
    w->nb = bw * bh * gs->tiles;
    w->plane_dirty_blocks = calloc((size_t)(w->nplanes ? w->nplanes : 1) * (size_t)w->nb, 1);
    if (!w->plane_dirty_blocks) return false;
    for (int pi = 0; pi < w->nplanes; pi++) {
        const TexPlane* pl = w->planes[pi];
        PlaneTrack* tr = track_of(gs, pl);
        if (!tr) return false;
        tr->seen = true;
        int n = pl->bw * pl->bh * pl->tiles;
        bool fresh = !tr->table || tr->nblocks != n;
        if (fresh) {
            free(tr->table);
            tr->table = calloc((size_t)n, sizeof *tr->table);
            tr->nblocks = n;
            if (!tr->table) return false;
        }
        if (!fresh && tr->rev == pl->revision) continue;
        bool def_changed = fresh;
        for (int b = 0; b < n; b++) {
            TexBlock* blk = pl->blocks[b];
            bool changed = blk != tr->table[b];
            if (blk) {
                if (blk->gpu_dev != g->id || blk->gpu_slot == TEX_NO_SLOT) {
                    uint32_t sl;
                    if (!pool_alloc(g, cmd, pl->fmt, &sl)) return false;
                    blk->gpu_slot = sl;
                    blk->gpu_dev = g->id;
                    blk->gpu_gen = 0;
                }
                if (blk->gpu_gen != blk->gen) {
                    uint32_t words = (uint32_t)texfmt_block_words(pl->fmt);
                    VkDeviceSize at;
                    void* dst = stage_take(g, slot, (VkDeviceSize)words * 4, &at);
                    if (!dst) return false;
                    memcpy(dst, blk->data, (size_t)words * 4);
                    if (*nups == *cups) {
                        int c = *cups ? *cups * 2 : 256;
                        Upload* nu = realloc(*ups, sizeof *nu * (size_t)c);
                        if (!nu) return false;
                        *ups = nu;
                        *cups = c;
                    }
                    (*ups)[(*nups)++] = (Upload){ at, blk->gpu_slot, words };
                    blk->gpu_gen = blk->gen;
                    changed = true;
                    g->stat_uploaded++;
                }
            }
            tr->table[b] = blk;
            if (changed && b < w->nb) w->plane_dirty_blocks[(size_t)pi * w->nb + b] = 1;
        }
        if (def_changed) memset(w->plane_dirty_blocks + (size_t)pi * w->nb, 1, (size_t)w->nb);
        tr->rev = pl->revision;
    }
    return true;
}

static uint64_t out_key(const OutWork* ow, const SetWork* w) {
    uint64_t h = fnv(1469598103934665603ull, ow->pr.ops, sizeof(uint32_t) * (size_t)ow->pr.words);
    for (int i = 0; i < ow->pr.plane_count; i++) {
        const TexPlane* p = ow->pr.planes[i];
        h = fnv(h, &p, sizeof p);
        h = fnv(h, p->def, sizeof p->def);
    }
    h = fnv(h, &ow->out, sizeof ow->out);
    h = fnv(h, &w->t->height_strength, sizeof w->t->height_strength);
    return h;
}

static void add_block(OutWork* ow, uint8_t* mark, int b) {
    if (mark[b]) return;
    mark[b] = 1;
    ow->blocks[ow->nblocks++] = b;
}

// Which blocks each output composites this frame.
static bool work_dirty(SetWork* w) {
    GSet* gs = w->gs;
    int bw = (gs->w + TEX_BLOCK - 1) / TEX_BLOCK, bh = (gs->h + TEX_BLOCK - 1) / TEX_BLOCK, per = bw * bh;
    uint8_t* mark = malloc((size_t)w->nb);
    if (!mark) return false;
    OutWork* height = NULL;
    OutWork* normal = NULL;
    for (int i = 0; i < w->nout; i++) {
        OutWork* ow = &w->out[i];
        ow->blocks = malloc(sizeof(int) * (size_t)w->nb);
        if (!ow->blocks) {
            free(mark);
            return false;
        }
        memset(mark, 0, (size_t)w->nb);
        ow->key = out_key(ow, w);
        ow->full = gs->prog_key[ow->out] != ow->key;
        if (ow->full) {
            for (int b = 0; b < w->nb; b++) ow->blocks[ow->nblocks++] = b;
        } else {
            for (int k = 0; k < ow->pr.plane_count; k++) {
                const uint8_t* d = w->plane_dirty_blocks + (size_t)ow->remap[k] * w->nb;
                for (int b = 0; b < w->nb; b++)
                    if (d[b]) add_block(ow, mark, b);
            }
        }
        if (ow->out == TCH_HEIGHT) height = ow;
        if (ow->out == TCH_NORMAL) normal = ow;
    }
    // the normal texture holds the height's slope: blocks around a changed height block are done again
    if (normal && height && height->nblocks && !normal->full) {
        memset(mark, 0, (size_t)w->nb);
        for (int k = 0; k < normal->nblocks; k++) mark[normal->blocks[k]] = 1;
        for (int k = 0; k < height->nblocks; k++) {
            int b = height->blocks[k], tile = b / per, r = b % per, by = r / bw, bx = r % bw;
            for (int dy = -1; dy <= 1; dy++)
                for (int dx = -1; dx <= 1; dx++) {
                    int x = (bx + dx + bw) % bw, y = (by + dy + bh) % bh;
                    add_block(normal, mark, tile * per + y * bw + x);
                }
        }
    }
    free(mark);
    return true;
}

static uint32_t f_bits(float f) {
    uint32_t u;
    memcpy(&u, &f, 4);
    return u;
}

// meta: [plane table][block tables][programs][block lists]
static bool work_meta(TexGpu* g, VkCommandBuffer cmd, int slot, SetWork* w, Upload** ups, int* nups, int* cups) {
    GSet* gs = w->gs;
    uint32_t words = 0;
    w->planes_at = 0;
    words += 12u * (uint32_t)w->nplanes;
    w->tables_at = words;
    for (int i = 0; i < w->nplanes; i++) words += (uint32_t)(w->planes[i]->bw * w->planes[i]->bh * w->planes[i]->tiles);
    for (int i = 0; i < w->nout; i++) {
        w->out[i].prog_at = words;
        words += (uint32_t)w->out[i].pr.words + 1;
    }
    for (int i = 0; i < w->nout; i++) {
        w->out[i].list_at = words;
        words += (uint32_t)w->out[i].nblocks + 1;
    }
    w->meta_words = words;
    VkDeviceSize at;
    uint32_t* m = stage_take(g, slot, (VkDeviceSize)words * 4, &at);
    if (!m) return false;
    uint32_t table = w->tables_at;
    for (int i = 0; i < w->nplanes; i++) {
        const TexPlane* p = w->planes[i];
        uint32_t* e = m + 12 * i;
        e[0] = p->fmt;
        e[1] = (uint32_t)p->bw;
        e[2] = (uint32_t)p->bh;
        e[3] = (uint32_t)p->tiles;
        for (int k = 0; k < 4; k++) e[4 + k] = f_bits(p->def[k]);
        e[8] = table;
        e[9] = e[10] = e[11] = 0;
        int n = p->bw * p->bh * p->tiles;
        for (int b = 0; b < n; b++) m[table + b] = p->blocks[b] ? p->blocks[b]->gpu_slot : TEX_NO_SLOT;
        table += (uint32_t)n;
    }
    for (int i = 0; i < w->nout; i++) {
        OutWork* ow = &w->out[i];
        uint32_t* o = m + ow->prog_at;
        memcpy(o, ow->pr.ops, sizeof(uint32_t) * (size_t)ow->pr.words);
        o[ow->pr.words] = 0; // TKO_END
        for (int k = 0; k < ow->pr.words; k += 8) // plane operands -> the set's list
            if (o[k] == 6 || o[k] == 10) o[k + 1] = ow->remap[o[k + 1]];
        uint32_t* l = m + ow->list_at;
        int bw = (gs->w + TEX_BLOCK - 1) / TEX_BLOCK, per = bw * ((gs->h + TEX_BLOCK - 1) / TEX_BLOCK);
        for (int k = 0; k < ow->nblocks; k++) {
            int b = ow->blocks[k], tile = b / per, r = b % per;
            l[k] = ((uint32_t)tile << 20) | ((uint32_t)(r / bw) << 10) | (uint32_t)(r % bw);
        }
    }
    if (!gs->meta.buf || gs->meta.size < (VkDeviceSize)words * 4) {
        defer_buf(g, &gs->meta);
        if (!buf_create(g, &gs->meta, (VkDeviceSize)words * 4 * 2, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, false))
            return fail(g, "meta memory");
        gs->comp_gen[0] = gs->comp_gen[1] = 0;
    }
    if (*nups == *cups) {
        int c = *cups ? *cups * 2 : 256;
        Upload* nu = realloc(*ups, sizeof *nu * (size_t)c);
        if (!nu) return false;
        *ups = nu;
        *cups = c;
    }
    (*ups)[(*nups)++] = (Upload){ at, 0xffffffffu, words }; // meta: dst_word marks "the set's meta"
    (void)cmd;
    return true;
}

static void update_comp_set(TexGpu* g, GSet* gs, int slot) {
    uint64_t gen = g->gen * 1000003ull + (uint64_t)(uintptr_t)gs->meta.buf;
    if (gs->comp[slot] && gs->comp_gen[slot] == gen) return;
    if (!gs->comp[slot]) {
        VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
        ai.descriptorPool = g->comp_pool;
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &g->comp_dsl;
        if (vkAllocateDescriptorSets(g->device, &ai, &gs->comp[slot]) != VK_SUCCESS) return;
    }
    VkDescriptorBufferInfo bi[3] = { { g->blocks.buf, 0, VK_WHOLE_SIZE }, { gs->meta.buf, 0, VK_WHOLE_SIZE },
                                     { g->scratch.buf, 0, VK_WHOLE_SIZE } };
    VkDescriptorImageInfo ii[2] = {
        { g->nearest, gs->has[TCH_NORMAL] ? gs->out[TCH_NORMAL].view : g->dummy.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { g->nearest, gs->has[TCH_HEIGHT] ? gs->out[TCH_HEIGHT].view : g->dummy.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
    };
    VkWriteDescriptorSet wr[5];
    for (int i = 0; i < 5; i++) {
        wr[i] = (VkWriteDescriptorSet){ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
        wr[i].dstSet = gs->comp[slot];
        wr[i].dstBinding = (uint32_t)i;
        wr[i].descriptorCount = 1;
        if (i < 3) {
            wr[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            wr[i].pBufferInfo = &bi[i];
        } else {
            wr[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            wr[i].pImageInfo = &ii[i - 3];
        }
    }
    vkUpdateDescriptorSets(g->device, 5, wr, 0, NULL);
    gs->comp_gen[slot] = gen;
}

static uint32_t out_row_words(int ofmt) { return ofmt == OF_R8 ? 32u : ofmt == OF_R16F ? 64u : ofmt == OF_RGBA8 ? 128u : 256u; }

// Composites the outputs' blocks into scratch (at *scratch_word), then copies them into the textures.
static void work_dispatch(TexGpu* g, VkCommandBuffer cmd, int slot, SetWork* w, uint32_t* scratch_at, bool height_pass) {
    GSet* gs = w->gs;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g->comp);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g->comp_layout, 0, 1, &gs->comp[slot], 0, NULL);
    for (int i = 0; i < w->nout; i++) {
        OutWork* ow = &w->out[i];
        if (!ow->nblocks) continue;
        if (height_pass && ow->out != TCH_NORMAL) continue;
        int ofmt = gs->out[ow->out].ofmt;
        CompPush pc = { w->out[i].prog_at, w->planes_at, w->out[i].list_at, *scratch_at, (uint32_t)ofmt,
                        (uint32_t)ow->pr.kind, height_pass ? 1u : 0u,
                        w->t->height_strength * (float)gs->w / 256.0f };
        vkCmdPushConstants(cmd, g->comp_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
        uint32_t row = out_row_words(ofmt);
        vkCmdDispatch(cmd, (row + 31) / 32, 16, (uint32_t)ow->nblocks);
        g->stat_composited += ow->nblocks;
        *scratch_at += row * 128u * (uint32_t)ow->nblocks;
    }
}

static void work_copy(TexGpu* g, VkCommandBuffer cmd, SetWork* w, uint32_t* scratch_at, bool height_pass) {
    GSet* gs = w->gs;
    int bw = (gs->w + TEX_BLOCK - 1) / TEX_BLOCK, per = bw * ((gs->h + TEX_BLOCK - 1) / TEX_BLOCK);
    for (int i = 0; i < w->nout; i++) {
        OutWork* ow = &w->out[i];
        if (!ow->nblocks) continue;
        if (height_pass && ow->out != TCH_NORMAL) continue;
        GImage* im = &gs->out[ow->out];
        uint32_t row = out_row_words(im->ofmt), bwords = row * 128u;
        VkBufferImageCopy* rg = malloc(sizeof *rg * (size_t)ow->nblocks);
        if (!rg) continue;
        for (int k = 0; k < ow->nblocks; k++) {
            int b = ow->blocks[k], tile = b / per, r = b % per;
            rg[k] = (VkBufferImageCopy){ 0 };
            rg[k].bufferOffset = ((VkDeviceSize)*scratch_at + (VkDeviceSize)k * bwords) * 4;
            rg[k].bufferRowLength = 128;
            rg[k].bufferImageHeight = 128;
            rg[k].imageSubresource = (VkImageSubresourceLayers){ VK_IMAGE_ASPECT_COLOR_BIT, 0, (uint32_t)tile, 1 };
            rg[k].imageOffset = (VkOffset3D){ (r % bw) * TEX_BLOCK, (r / bw) * TEX_BLOCK, 0 };
            rg[k].imageExtent = (VkExtent3D){ TEX_BLOCK, TEX_BLOCK, 1 };
        }
        image_layout(cmd, im, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, im->levels,
                     VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
                     VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
        im->layout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        vkCmdCopyBufferToImage(cmd, g->scratch.buf, im->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, (uint32_t)ow->nblocks, rg);
        free(rg);
        *scratch_at += bwords * (uint32_t)ow->nblocks;
        // mipmaps (the whole chain: a block's region at each level)
        for (int lv = 1; lv < im->levels; lv++) {
            VkImageMemoryBarrier b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
            b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.image = im->image;
            b.subresourceRange = (VkImageSubresourceRange){ VK_IMAGE_ASPECT_COLOR_BIT, (uint32_t)(lv - 1), 1, 0, (uint32_t)im->layers };
            b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            b.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b);
            int sw = im->w >> (lv - 1), sh = im->h >> (lv - 1);
            int dw = sw > 1 ? sw / 2 : 1, dh = sh > 1 ? sh / 2 : 1;
            VkImageBlit bl = { 0 };
            bl.srcSubresource = (VkImageSubresourceLayers){ VK_IMAGE_ASPECT_COLOR_BIT, (uint32_t)(lv - 1), 0, (uint32_t)im->layers };
            bl.srcOffsets[1] = (VkOffset3D){ sw < 1 ? 1 : sw, sh < 1 ? 1 : sh, 1 };
            bl.dstSubresource = (VkImageSubresourceLayers){ VK_IMAGE_ASPECT_COLOR_BIT, (uint32_t)lv, 0, (uint32_t)im->layers };
            bl.dstOffsets[1] = (VkOffset3D){ dw, dh, 1 };
            vkCmdBlitImage(cmd, im->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, im->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                           1, &bl, VK_FILTER_LINEAR);
        }
        // every level to shader read (the last one is still TRANSFER_DST, the others TRANSFER_SRC)
        if (im->levels > 1) {
            VkImageMemoryBarrier b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
            b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.image = im->image;
            b.subresourceRange = (VkImageSubresourceRange){ VK_IMAGE_ASPECT_COLOR_BIT, 0, (uint32_t)(im->levels - 1), 0, (uint32_t)im->layers };
            b.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                 VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, NULL, 0, NULL, 1, &b);
        }
        VkImageMemoryBarrier b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
        b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = im->image;
        b.subresourceRange = (VkImageSubresourceRange){ VK_IMAGE_ASPECT_COLOR_BIT, (uint32_t)(im->levels - 1), 1, 0, (uint32_t)im->layers };
        b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, NULL, 0, NULL, 1, &b);
        im->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }
}

static uint32_t scratch_need(const SetWork* w, bool height_pass) {
    uint32_t words = 0;
    for (int i = 0; i < w->nout; i++) {
        if (height_pass && w->out[i].out != TCH_NORMAL) continue;
        words += out_row_words(w->gs->out[w->out[i].out].ofmt) * 128u * (uint32_t)w->out[i].nblocks;
    }
    return words;
}

static void tilemap_upload(TexGpu* g, int slot, GSet* gs, Upload** ups, int* nups, int* cups, VkCommandBuffer cmd) {
    VkDeviceSize at;
    int32_t* m = stage_take(g, slot, 4000, &at);
    if (!m) return;
    for (int i = 0; i < 1000; i++) m[i] = -1;
    for (int i = 0; i < gs->tiles && i < 64; i++)
        if (gs->tile_numbers[i] >= 1001 && gs->tile_numbers[i] < 2001) m[gs->tile_numbers[i] - 1001] = i;
    if (gs->tiles == 1) m[0] = 0;
    VkBufferCopy c = { at, 0, 4000 };
    vkCmdCopyBuffer(cmd, g->stage[slot].buf, gs->tilemap.buf, 1, &c);
    (void)ups;
    (void)nups;
    (void)cups;
}

bool texgpu_prepare(TexGpu* g, VkCommandBuffer cmd, int slot, Scene* s, const TexGpuView* view) {
    if (!g || !g->ok || !view || !view->project) return false;
    double t0 = tl_time_seconds();
    slot &= 1;
    g->stat_uploaded = g->stat_composited = 0;
    g->stage_used = 0;
    TexProject* p = view->project;
    texcomp_freeze_derived = view->freeze_derived;
    // the dummy image's layout (once)
    if (g->dummy.layout == VK_IMAGE_LAYOUT_UNDEFINED) {
        image_layout(cmd, &g->dummy, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0, 1, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0,
                     VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
        g->dummy.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }
    // what came before (the previous frame's composites and copies) is done with the buffers rewritten below
    barrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT);
    SetWork* works = calloc((size_t)(p->set_count ? p->set_count : 1), sizeof *works);
    if (!works) return false;
    // the programs first, then the staging sized for what goes up (the blocks without a current copy, the tables)
    int nw = 0;
    for (int i = 0; i < p->set_count; i++) {
        TexSet* t = &p->sets[i];
        GSet* gs = set_get(g, cmd, p, t);
        if (!gs) continue;
        gs->last_used = g->frame;
        SetWork* w = &works[nw++];
        w->gs = gs;
        work_build(g, w, s, p, t, view);
    }
    VkDeviceSize want = 1u << 20;
    for (int i = 0; i < nw; i++) {
        SetWork* w = &works[i];
        int bw = (w->gs->w + TEX_BLOCK - 1) / TEX_BLOCK, bh = (w->gs->h + TEX_BLOCK - 1) / TEX_BLOCK;
        want += 4000 + (VkDeviceSize)w->nplanes * 48;
        for (int k = 0; k < w->nout; k++) want += (VkDeviceSize)w->out[k].pr.words * 4 + (VkDeviceSize)bw * bh * w->gs->tiles * 4 + 64;
        for (int pi = 0; pi < w->nplanes; pi++) {
            const TexPlane* pl = w->planes[pi];
            int n = pl->bw * pl->bh * pl->tiles;
            want += (VkDeviceSize)n * 4;
            size_t bytes = texfmt_block_words(pl->fmt) * 4;
            for (int b = 0; b < n; b++) {
                const TexBlock* blk = pl->blocks[b];
                if (blk && (blk->gpu_dev != g->id || blk->gpu_slot == TEX_NO_SLOT || blk->gpu_gen != blk->gen)) want += bytes + 16;
            }
        }
    }
    if (g->stage_need > want) want = g->stage_need + g->stage_need / 2;
    g->stage_need = 0;
    if (!stage_fit(g, slot, want)) {
        for (int i = 0; i < nw; i++) work_free(&works[i]);
        free(works);
        return fail(g, "staging memory");
    }
    Upload* ups = NULL;
    int nups = 0, cups = 0;
    bool ok = true;
    for (int i = 0; i < nw && ok; i++) {
        SetWork* w = &works[i];
        GSet* gs = w->gs;
        ok = work_upload(g, cmd, slot, w, &ups, &nups, &cups) && work_dirty(w) && work_meta(g, cmd, slot, w, &ups, &nups, &cups);
        if (ok && gs->revision == 0) tilemap_upload(g, slot, gs, &ups, &nups, &cups, cmd);
        gs->revision = w->t->revision ? w->t->revision : 1;
    }
    // block and meta copies (also those staged before running out: their blocks count as uploaded)
    if (nups) {
        VkBufferCopy* pc = malloc(sizeof *pc * (size_t)nups);
        int npc = 0;
        for (int k = 0; pc && k < nups; k++)
            if (ups[k].dst_word != 0xffffffffu)
                pc[npc++] = (VkBufferCopy){ ups[k].src, (VkDeviceSize)ups[k].dst_word * 4, (VkDeviceSize)ups[k].words * 4 };
        if (pc && npc) vkCmdCopyBuffer(cmd, g->stage[slot].buf, g->blocks.buf, (uint32_t)npc, pc);
        free(pc);
        int wi = 0;
        for (int k = 0; k < nups; k++)
            if (ups[k].dst_word == 0xffffffffu && wi < nw) {
                VkBufferCopy c = { ups[k].src, 0, (VkDeviceSize)ups[k].words * 4 };
                vkCmdCopyBuffer(cmd, g->stage[slot].buf, works[wi].gs->meta.buf, 1, &c);
                wi++;
            }
    }
    free(ups);
    // scratch for this frame (both passes)
    uint32_t need = 0;
    for (int i = 0; i < nw; i++) need += scratch_need(&works[i], false) + scratch_need(&works[i], true);
    if (ok && need && (!g->scratch.buf || g->scratch.size < (VkDeviceSize)need * 4)) {
        VkDeviceSize cap = g->scratch.size ? g->scratch.size : (16u << 20);
        while (cap < (VkDeviceSize)need * 4) cap *= 2;
        defer_buf(g, &g->scratch);
        if (!buf_create(g, &g->scratch, cap, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT, false))
            ok = fail(g, "scratch memory");
        g->gen++;
    }
    // a project with no block painted yet has no pool: the compute read binding 0 as a null buffer (the driver reset
    // the GPU: entering Texture Paint on a new mesh)
    if (ok && need && !g->blocks.buf) ok = pool_reserve(g, cmd, 1);
    for (int i = 0; ok && i < nw; i++) ok = works[i].gs->meta.buf != VK_NULL_HANDLE;
    if (ok && need) {
        barrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_ACCESS_SHADER_READ_BIT);
        for (int i = 0; i < nw; i++) update_comp_set(g, works[i].gs, slot);
        uint32_t at = 0;
        uint32_t starts[64];
        for (int i = 0; i < nw && i < 64; i++) {
            starts[i] = at;
            work_dispatch(g, cmd, slot, &works[i], &at, false);
        }
        barrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_ACCESS_TRANSFER_READ_BIT);
        for (int i = 0; i < nw && i < 64; i++) {
            uint32_t c = starts[i];
            work_copy(g, cmd, &works[i], &c, false);
        }
        // the height pass on the normal texture's composited blocks
        uint32_t at2 = at;
        uint32_t starts2[64];
        bool any2 = false;
        for (int i = 0; i < nw && i < 64; i++) {
            starts2[i] = at2;
            if (works[i].gs->has[TCH_HEIGHT] && works[i].t->ch[TCH_HEIGHT].on) {
                work_dispatch(g, cmd, slot, &works[i], &at2, true);
                any2 = true;
            }
        }
        if (any2) {
            barrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                    VK_ACCESS_TRANSFER_READ_BIT);
            for (int i = 0; i < nw && i < 64; i++) {
                if (!(works[i].gs->has[TCH_HEIGHT] && works[i].t->ch[TCH_HEIGHT].on)) continue;
                uint32_t c = starts2[i];
                work_copy(g, cmd, &works[i], &c, true);
            }
        }
    }
    for (int i = 0; i < nw; i++) {
        if (ok)
            for (int k = 0; k < works[i].nout; k++) works[i].gs->prog_key[works[i].out[k].out] = works[i].out[k].key;
        work_free(&works[i]);
    }
    // the copies above (blocks, tables, textures) before the frame's draws
    barrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
    free(works);
    texcomp_freeze_derived = false;
    g->stat_ms = (tl_time_seconds() - t0) * 1000.0;
    return ok;
}

// --- Drawing ------------------------------------------------------------------------------------------------------

bool texgpu_init_draw(TexGpu* g, VkRenderPass rp, VkDescriptorSetLayout view_layout) {
    if (!g || !g->ok) return false;
    VkDescriptorSetLayoutBinding b[9];
    for (int i = 0; i < 8; i++)
        b[i] = (VkDescriptorSetLayoutBinding){ (uint32_t)i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL };
    b[8] = (VkDescriptorSetLayoutBinding){ 8, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL };
    VkDescriptorSetLayoutCreateInfo li = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    li.bindingCount = 9;
    li.pBindings = b;
    if (vkCreateDescriptorSetLayout(g->device, &li, NULL, &g->draw_dsl) != VK_SUCCESS) return false;
    VkDescriptorSetLayout sets[2] = { view_layout, g->draw_dsl };
    VkPushConstantRange pr = { VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 128 };
    VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    pli.setLayoutCount = 2;
    pli.pSetLayouts = sets;
    pli.pushConstantRangeCount = 1;
    pli.pPushConstantRanges = &pr;
    if (vkCreatePipelineLayout(g->device, &pli, NULL, &g->draw_layout) != VK_SUCCESS) return false;
    VkDescriptorPoolSize ps[2] = { { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 8 * 128 }, { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 128 } };
    VkDescriptorPoolCreateInfo dpi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    dpi.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    dpi.maxSets = 128;
    dpi.poolSizeCount = 2;
    dpi.pPoolSizes = ps;
    if (vkCreateDescriptorPool(g->device, &dpi, NULL, &g->draw_pool) != VK_SUCCESS) return false;
    VkShaderModule vs = module(g->device, tex_vert_spv, sizeof tex_vert_spv);
    VkShaderModule fs = module(g->device, texpaint_frag_spv, sizeof texpaint_frag_spv);
    if (!vs || !fs) return false;
    for (int xray = 0; xray < 2; xray++) {
        VkPipelineShaderStageCreateInfo st[2] = { { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO },
                                                  { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO } };
        st[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
        st[0].module = vs;
        st[0].pName = "main";
        st[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        st[1].module = fs;
        st[1].pName = "main";
        VkVertexInputBindingDescription bind = { 0, sizeof(float) * 8, VK_VERTEX_INPUT_RATE_VERTEX };
        VkVertexInputAttributeDescription attrs[3] = { { 0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0 },
                                                       { 1, 0, VK_FORMAT_R32G32B32_SFLOAT, sizeof(float) * 3 },
                                                       { 2, 0, VK_FORMAT_R32G32_SFLOAT, sizeof(float) * 6 } };
        VkPipelineVertexInputStateCreateInfo vi = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
        vi.vertexBindingDescriptionCount = 1;
        vi.pVertexBindingDescriptions = &bind;
        vi.vertexAttributeDescriptionCount = 3;
        vi.pVertexAttributeDescriptions = attrs;
        VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
        ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo vp = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
        vp.viewportCount = 1;
        vp.scissorCount = 1;
        VkPipelineRasterizationStateCreateInfo rs = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
        rs.polygonMode = VK_POLYGON_MODE_FILL;
        rs.cullMode = VK_CULL_MODE_NONE;
        rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        rs.lineWidth = 1.0f;
        VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
        ms.rasterizationSamples = vkctx_samples_for(rp); // the window's MSAA in its pass
        VkPipelineDepthStencilStateCreateInfo ds = { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
        ds.depthTestEnable = VK_TRUE;
        ds.depthWriteEnable = xray ? VK_FALSE : VK_TRUE;
        ds.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
        VkPipelineColorBlendAttachmentState blend = { 0 };
        blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        if (xray) {
            blend.blendEnable = VK_TRUE;
            blend.srcColorBlendFactor = VK_BLEND_FACTOR_CONSTANT_ALPHA;
            blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA;
            blend.colorBlendOp = VK_BLEND_OP_ADD;
            blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
            blend.alphaBlendOp = VK_BLEND_OP_ADD;
        }
        VkPipelineColorBlendStateCreateInfo cb = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
        cb.attachmentCount = 1;
        cb.pAttachments = &blend;
        VkDynamicState dyn[3] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_BLEND_CONSTANTS };
        VkPipelineDynamicStateCreateInfo dy = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
        dy.dynamicStateCount = xray ? 3 : 2;
        dy.pDynamicStates = dyn;
        VkGraphicsPipelineCreateInfo ci = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
        ci.stageCount = 2;
        ci.pStages = st;
        ci.pVertexInputState = &vi;
        ci.pInputAssemblyState = &ia;
        ci.pViewportState = &vp;
        ci.pRasterizationState = &rs;
        ci.pMultisampleState = &ms;
        ci.pDepthStencilState = &ds;
        ci.pColorBlendState = &cb;
        ci.pDynamicState = &dy;
        ci.layout = g->draw_layout;
        ci.renderPass = rp;
        if (vkCreateGraphicsPipelines(g->device, gpu_pipeline_cache(), 1, &ci, NULL, xray ? &g->draw_xray : &g->draw_pipe) != VK_SUCCESS)
            break;
    }
    vkDestroyShaderModule(g->device, vs, NULL);
    vkDestroyShaderModule(g->device, fs, NULL);
    g->draw_ok = g->draw_pipe && g->draw_xray;
    return g->draw_ok;
}

VkPipelineLayout texgpu_draw_layout(const TexGpu* g) { return g ? g->draw_layout : VK_NULL_HANDLE; }

static VkDescriptorSet draw_set(TexGpu* g, GSet* gs, int display_out) {
    uint64_t gen = (uint64_t)display_out * 7919u + (uint64_t)(uintptr_t)gs->out[0].image;
    if (gs->draw && gs->draw_gen == gen) return gs->draw;
    if (gs->draw) defer_set(g, gs->draw, 4);
    gs->draw = VK_NULL_HANDLE;
    VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
    ai.descriptorPool = g->draw_pool;
    ai.descriptorSetCount = 1;
    ai.pSetLayouts = &g->draw_dsl;
    if (vkAllocateDescriptorSets(g->device, &ai, &gs->draw) != VK_SUCCESS) return VK_NULL_HANDLE;
    static const int CH[7] = { TCH_BASE_COLOR, TCH_METALLIC, TCH_ROUGHNESS, TCH_NORMAL, TCH_EMISSIVE, TCH_OPACITY, TCH_AO };
    VkDescriptorImageInfo ii[8];
    for (int i = 0; i < 7; i++)
        ii[i] = (VkDescriptorImageInfo){ g->linear, gs->has[CH[i]] ? gs->out[CH[i]].view : g->dummy.view,
                                         VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    int d = display_out >= 0 && display_out < OUTS && gs->has[display_out] ? display_out : TCH_BASE_COLOR;
    ii[7] = (VkDescriptorImageInfo){ g->linear, gs->has[d] ? gs->out[d].view : g->dummy.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkDescriptorBufferInfo bi = { gs->tilemap.buf, 0, VK_WHOLE_SIZE };
    VkWriteDescriptorSet wr[9];
    for (int i = 0; i < 9; i++) {
        wr[i] = (VkWriteDescriptorSet){ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
        wr[i].dstSet = gs->draw;
        wr[i].dstBinding = (uint32_t)i;
        wr[i].descriptorCount = 1;
        if (i < 8) {
            wr[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            wr[i].pImageInfo = &ii[i];
        } else {
            wr[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            wr[i].pBufferInfo = &bi;
        }
    }
    vkUpdateDescriptorSets(g->device, 9, wr, 0, NULL);
    gs->draw_gen = gen;
    return gs->draw;
}

bool texgpu_draw(TexGpu* g, VkCommandBuffer cmd, const View3D* v, mat4 model, VkBuffer vbo, VkBuffer ibo,
                 const uint32_t* slot_first, const uint32_t* slot_count, bool xray, const TexGpuView* view, TexGpuPushFn push) {
    if (!g || !g->draw_ok || !view || !view->project || !vbo || !ibo) return false;
    TexProject* p = view->project;
    VkDeviceSize zero = 0;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, xray ? g->draw_xray : g->draw_pipe);
    if (xray) {
        float bc[4] = { 0, 0, 0, v->shade.xray_alpha };
        vkCmdSetBlendConstants(cmd, bc);
    }
    vkCmdBindVertexBuffers(cmd, 0, 1, &vbo, &zero);
    vkCmdBindIndexBuffer(cmd, ibo, 0, VK_INDEX_TYPE_UINT32);
    bool any = false;
    for (int k = 0; k < TL_MAX_SLOTS; k++) {
        if (!slot_count[k]) continue;
        TexSet* t = NULL;
        for (int i = 0; i < p->set_count && !t; i++)
            if (p->sets[i].slot == k) t = &p->sets[i];
        if (!t && p->set_count && k >= p->set_count) t = &p->sets[p->set_count - 1];
        GSet* gs = t ? set_find(g, t->uid) : NULL;
        if (!gs) continue;
        int display = view->display == TDM_CHANNEL ? view->channel : view->display == TDM_MASK ? TEXGPU_DISPLAY : -1;
        if (display >= 0 && display < TCH_COUNT && !gs->has[display]) display = TCH_BASE_COLOR;
        VkDescriptorSet ds = draw_set(g, gs, display >= 0 ? display : TCH_BASE_COLOR);
        if (!ds) continue;
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g->draw_layout, 1, 1, &ds, 0, NULL);
        int flags = 0;
        if (t->ch[TCH_BASE_COLOR].format == TCF_SRGB8) flags |= 1;
        if (t->ch[TCH_EMISSIVE].format == TCF_SRGB8) flags |= 2;
        if (gs->has[TCH_NORMAL]) flags |= 4;
        if (gs->has[TCH_EMISSIVE]) flags |= 8;
        if (gs->has[TCH_OPACITY]) flags |= 16;
        if (gs->has[TCH_AO]) flags |= 32;
        if (gs->has[TCH_METALLIC]) flags |= 64;
        if (gs->has[TCH_ROUGHNESS]) flags |= 128;
        if (t->udim) flags |= 256;
        int dmode = view->display == TDM_CHANNEL ? 1 : view->display == TDM_MASK ? 2 : 0;
        bool gray = display == TEXGPU_DISPLAY || (display >= 0 && display < TCH_COUNT && texchannel_def(display)->kind == TCK_GRAY);
        float color[3] = { gray ? 1.0f : 0.0f, 0, 0 };
        push(cmd, g->draw_layout, v, model, color, (float)dmode, (float)flags, 0);
        vkCmdDrawIndexed(cmd, slot_count[k], 1, slot_first[k], 0, 0);
        any = true;
    }
    return any;
}

VkImageView texgpu_output_view(TexGpu* g, uint32_t set_uid, int output, int tile, int* w, int* h) {
    GSet* gs = g ? set_find(g, set_uid) : NULL;
    if (!gs || output < 0 || output >= OUTS || !gs->has[output] || tile < 0 || tile >= gs->tiles) return VK_NULL_HANDLE;
    GImage* im = &gs->out[output];
    if (!im->layer_view) im->layer_view = calloc((size_t)im->layers, sizeof *im->layer_view);
    if (!im->layer_view) return VK_NULL_HANDLE;
    if (!im->layer_view[tile]) {
        VkImageViewCreateInfo vi = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
        vi.image = im->image;
        vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vi.format = im->format;
        vi.subresourceRange = (VkImageSubresourceRange){ VK_IMAGE_ASPECT_COLOR_BIT, 0, (uint32_t)im->levels, (uint32_t)tile, 1 };
        if (im->ofmt == OF_R8 || im->ofmt == OF_R16F)
            vi.components = (VkComponentMapping){ VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_R,
                                                  VK_COMPONENT_SWIZZLE_ONE };
        if (vkCreateImageView(g->device, &vi, NULL, &im->layer_view[tile]) != VK_SUCCESS) return VK_NULL_HANDLE;
    }
    if (w) *w = im->w;
    if (h) *h = im->h;
    return im->layer_view[tile];
}

// --- Tests --------------------------------------------------------------------------------------------------------

bool texgpu_composite_now(TexGpu* g, Scene* s, TexProject* p, bool full, double* gpu_ms) {
    if (!g || !g->ok) return false;
    if (full)
        for (int i = 0; i < g->nsets; i++) memset(g->sets[i]->prog_key, 0, sizeof g->sets[i]->prog_key);
    TexGpuView view;
    memset(&view, 0, sizeof view);
    view.project = p;
    VkCommandBuffer cmd = once_begin(g);
    if (!cmd) return false;
    if (g->queries) {
        vkCmdResetQueryPool(cmd, g->queries, 0, 2);
        vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, g->queries, 0);
    }
    bool ok = texgpu_prepare(g, cmd, 0, s, &view);
    if (g->queries) vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, g->queries, 1);
    ok = once_end(g, cmd) && ok;
    if (gpu_ms && g->queries) {
        uint64_t ts[2] = { 0, 0 };
        if (vkGetQueryPoolResults(g->device, g->queries, 0, 2, sizeof ts, ts, sizeof ts[0], VK_QUERY_RESULT_64_BIT) == VK_SUCCESS)
            *gpu_ms = (double)(ts[1] - ts[0]) * g->timestamp_ns * 1e-6;
    }
    texgpu_collect(g, 0);
    return ok;
}

bool texgpu_read_output(TexGpu* g, uint32_t set_uid, int output, int tile, float* out) {
    GSet* gs = g ? set_find(g, set_uid) : NULL;
    if (!gs || output < 0 || output >= OUTS || !gs->has[output]) return false;
    GImage* im = &gs->out[output];
    int bytes = ofmt_bytes(im->ofmt);
    GBuf rb;
    if (!buf_create(g, &rb, (VkDeviceSize)im->w * im->h * bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true)) return false;
    VkCommandBuffer cmd = once_begin(g);
    image_layout(cmd, im, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, 0, im->levels, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                 VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    VkBufferImageCopy c = { 0 };
    c.imageSubresource = (VkImageSubresourceLayers){ VK_IMAGE_ASPECT_COLOR_BIT, 0, (uint32_t)tile, 1 };
    c.imageExtent = (VkExtent3D){ (uint32_t)im->w, (uint32_t)im->h, 1 };
    vkCmdCopyImageToBuffer(cmd, im->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rb.buf, 1, &c);
    im->layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    image_layout(cmd, im, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0, im->levels, VK_PIPELINE_STAGE_TRANSFER_BIT,
                 VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_ACCESS_SHADER_READ_BIT);
    im->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    bool ok = once_end(g, cmd);
    if (ok) {
        const uint8_t* src = rb.map;
        for (size_t i = 0; i < (size_t)im->w * im->h; i++) {
            float* o = out + 4 * i;
            if (im->ofmt == OF_R8) o[0] = o[1] = o[2] = src[i] / 255.0f, o[3] = 1.0f;
            else if (im->ofmt == OF_RGBA8)
                for (int k = 0; k < 4; k++) o[k] = src[4 * i + k] / 255.0f;
            else if (im->ofmt == OF_R16F) {
                uint16_t hv;
                memcpy(&hv, src + 2 * i, 2);
                o[0] = o[1] = o[2] = tex_f16_to_f32(hv);
                o[3] = 1.0f;
            } else
                for (int k = 0; k < 4; k++) {
                    uint16_t hv;
                    memcpy(&hv, src + 8 * i + 2 * k, 2);
                    o[k] = tex_f16_to_f32(hv);
                }
        }
    }
    buf_destroy(g, &rb);
    return ok;
}

void texgpu_stats(const TexGpu* g, int* uploaded, int* composited, int64_t* pool_bytes, double* cpu_ms) {
    if (uploaded) *uploaded = g ? g->stat_uploaded : 0;
    if (composited) *composited = g ? g->stat_composited : 0;
    if (pool_bytes) *pool_bytes = g ? (int64_t)g->pool_used * 4 : 0;
    if (cpu_ms) *cpu_ms = g ? g->stat_ms : 0;
}


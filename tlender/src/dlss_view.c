// DLSS for the path tracers' images (dlss_view.h): inputs built on the GPU from a job's buffers, Ray Reconstruction or
// a passthrough, and the display through the scene's view transform.
#include "dlss_view.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "math3d.h"
#include "platform.h"

static const uint32_t dlss_prep_spv[] =
#include "dlss_prep.comp.inc"
    ;
static const uint32_t dlss_post_spv[] =
#include "dlss_post.comp.inc"
    ;

#define LUT_N 48
#define PREP_HW_DEPTH 1
#define PREP_NO_MOTION 2

typedef struct Img {
    VkImage img;
    VkDeviceMemory mem;
    VkImageView view;
    VkFormat fmt;
    int w, h;
} Img;

typedef struct PrepPush {
    int32_t dims[4];
    float cur_pos[4], cur_fwd[4], cur_right[4];
    float prev_pos[4], prev_fwd[4], prev_right[4];
} PrepPush;

typedef struct PostPush {
    int32_t dims[4];
    float p0[4];
} PostPush;

enum { IM_COLOR, IM_DIFFUSE, IM_SPECULAR, IM_NORMAL, IM_DEPTH, IM_MOTION, IM_RENDER_COUNT };

struct DlssView {
    GpuDevice* d;
    VkDescriptorSetLayout prep_dsl, post_dsl;
    VkPipelineLayout prep_layout, post_layout;
    VkPipeline prep, post;
    VkDescriptorPool pool;
    VkDescriptorSet prep_set[2], post_set[2];
    VkSampler linear;
    VkCommandBuffer cmd[2];
    VkFence fence[2];
    bool inflight[2];
    int slot, last_slot;
    VkQueryPool ts;
    double gpu_ms;
    // images at the render size, and at the output size (out: scene linear, ldr: the display)
    Img rimg[IM_RENDER_COUNT], out, ldr, lut;
    int rw, rh, ow, oh;
    bool fresh; // just created: their layout is undefined
    uint32_t serial;
    bool lut_ok;
    ColorView lut_view;
    DlssFeature* feat;
    DlssQuality fq;
    bool feat_new; // created this frame: no history yet
    bool feat_failed; // NGX refused an evaluation: passthrough until the feature is made again
    RenderCamera prev;
    bool have_prev;
    bool used_dlss;
    char error[256];
};

// --- Vulkan helpers ----------------------------------------------------------------------------

static uint32_t mem_type(GpuDevice* d, uint32_t bits, VkMemoryPropertyFlags want) {
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(d->gpu, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) return i;
    return UINT32_MAX;
}

static void img_destroy(GpuDevice* d, Img* im) {
    if (im->view) vkDestroyImageView(d->device, im->view, NULL);
    if (im->img) vkDestroyImage(d->device, im->img, NULL);
    if (im->mem) vkFreeMemory(d->device, im->mem, NULL);
    memset(im, 0, sizeof *im);
}

static bool img_create(GpuDevice* d, Img* im, int w, int h, int depth, VkFormat fmt, VkImageUsageFlags usage) {
    memset(im, 0, sizeof *im);
    VkImageCreateInfo ii = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    ii.imageType = depth > 1 ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
    ii.format = fmt;
    ii.extent = (VkExtent3D){ (uint32_t)w, (uint32_t)h, (uint32_t)depth };
    ii.mipLevels = 1;
    ii.arrayLayers = 1;
    ii.samples = VK_SAMPLE_COUNT_1_BIT;
    ii.tiling = VK_IMAGE_TILING_OPTIMAL;
    ii.usage = usage;
    ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(d->device, &ii, NULL, &im->img) != VK_SUCCESS) return false;
    VkMemoryRequirements mr;
    vkGetImageMemoryRequirements(d->device, im->img, &mr);
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    ai.allocationSize = mr.size;
    ai.memoryTypeIndex = mem_type(d, mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (ai.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(d->device, &ai, NULL, &im->mem) != VK_SUCCESS ||
        vkBindImageMemory(d->device, im->img, im->mem, 0) != VK_SUCCESS) {
        img_destroy(d, im);
        return false;
    }
    VkImageViewCreateInfo vi = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    vi.image = im->img;
    vi.viewType = depth > 1 ? VK_IMAGE_VIEW_TYPE_3D : VK_IMAGE_VIEW_TYPE_2D;
    vi.format = fmt;
    vi.subresourceRange = (VkImageSubresourceRange){ VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    if (vkCreateImageView(d->device, &vi, NULL, &im->view) != VK_SUCCESS) {
        img_destroy(d, im);
        return false;
    }
    im->fmt = fmt;
    im->w = w;
    im->h = h;
    return true;
}

static void layout_barrier(VkCommandBuffer cmd, VkImage img, VkImageLayout from, VkImageLayout to, VkAccessFlags src_access,
                           VkAccessFlags dst_access, VkPipelineStageFlags src, VkPipelineStageFlags dst) {
    VkImageMemoryBarrier b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
    b.oldLayout = from;
    b.newLayout = to;
    b.srcAccessMask = src_access;
    b.dstAccessMask = dst_access;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = img;
    b.subresourceRange = (VkImageSubresourceRange){ VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    vkCmdPipelineBarrier(cmd, src, dst, 0, 0, NULL, 0, NULL, 1, &b);
}

static VkCommandBuffer begin_once(GpuDevice* d) {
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

static bool end_once(GpuDevice* d, VkCommandBuffer cmd) {
    vkEndCommandBuffer(cmd);
    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    VkFenceCreateInfo fi = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    VkFence fence = VK_NULL_HANDLE;
    vkCreateFence(d->device, &fi, NULL, &fence);
    bool ok = vkQueueSubmit(d->queue, 1, &si, fence) == VK_SUCCESS &&
              vkWaitForFences(d->device, 1, &fence, VK_TRUE, UINT64_MAX) == VK_SUCCESS;
    vkDestroyFence(d->device, fence, NULL);
    vkFreeCommandBuffers(d->device, d->pool, 1, &cmd);
    return ok;
}

static bool compute_pipeline(GpuDevice* d, const uint32_t* code, size_t size, VkPipelineLayout layout, VkPipeline* out) {
    VkShaderModuleCreateInfo smi = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    smi.codeSize = size;
    smi.pCode = code;
    VkShaderModule sm = VK_NULL_HANDLE;
    if (vkCreateShaderModule(d->device, &smi, NULL, &sm) != VK_SUCCESS) return false;
    VkComputePipelineCreateInfo cpi = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
    cpi.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    cpi.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    cpi.stage.module = sm;
    cpi.stage.pName = "main";
    cpi.layout = layout;
    VkResult r = vkCreateComputePipelines(d->device, VK_NULL_HANDLE, 1, &cpi, NULL, out);
    vkDestroyShaderModule(d->device, sm, NULL);
    return r == VK_SUCCESS;
}

static bool make_layout(GpuDevice* d, const VkDescriptorType* types, int n, uint32_t push_size, VkDescriptorSetLayout* dsl,
                        VkPipelineLayout* pl) {
    VkDescriptorSetLayoutBinding b[16];
    memset(b, 0, sizeof b);
    for (int i = 0; i < n; i++) {
        b[i].binding = (uint32_t)i;
        b[i].descriptorType = types[i];
        b[i].descriptorCount = 1;
        b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    VkDescriptorSetLayoutCreateInfo li = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    li.bindingCount = (uint32_t)n;
    li.pBindings = b;
    if (vkCreateDescriptorSetLayout(d->device, &li, NULL, dsl) != VK_SUCCESS) return false;
    VkPushConstantRange range = { VK_SHADER_STAGE_COMPUTE_BIT, 0, push_size };
    VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    pli.setLayoutCount = 1;
    pli.pSetLayouts = dsl;
    pli.pushConstantRangeCount = 1;
    pli.pPushConstantRanges = &range;
    return vkCreatePipelineLayout(d->device, &pli, NULL, pl) == VK_SUCCESS;
}

// --- Create / free ---------------------------------------------------------------------------

DlssView* dlss_view_create(GpuDevice* d, char* err, size_t err_cap) {
    DlssView* v = calloc(1, sizeof *v);
    if (!v) return NULL;
    v->d = d;
    const VkDescriptorType SB = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, SI = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                           CIS = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    VkDescriptorType prep_t[9] = { SB, SB, SB, SI, SI, SI, SI, SI, SI };
    VkDescriptorType post_t[4] = { CIS, CIS, SI, SI };
    bool ok = make_layout(d, prep_t, 9, sizeof(PrepPush), &v->prep_dsl, &v->prep_layout) &&
              make_layout(d, post_t, 4, sizeof(PostPush), &v->post_dsl, &v->post_layout) &&
              compute_pipeline(d, dlss_prep_spv, sizeof dlss_prep_spv, v->prep_layout, &v->prep) &&
              compute_pipeline(d, dlss_post_spv, sizeof dlss_post_spv, v->post_layout, &v->post);
    VkDescriptorPoolSize sizes[3] = { { SB, 6 }, { SI, 12 + 4 }, { CIS, 4 } };
    VkDescriptorPoolCreateInfo pi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    pi.maxSets = 4;
    pi.poolSizeCount = 3;
    pi.pPoolSizes = sizes;
    ok = ok && vkCreateDescriptorPool(d->device, &pi, NULL, &v->pool) == VK_SUCCESS;
    for (int s = 0; ok && s < 2; s++) {
        VkDescriptorSetLayout ls[2] = { v->prep_dsl, v->post_dsl };
        VkDescriptorSet sets[2];
        VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
        ai.descriptorPool = v->pool;
        ai.descriptorSetCount = 2;
        ai.pSetLayouts = ls;
        ok = vkAllocateDescriptorSets(d->device, &ai, sets) == VK_SUCCESS;
        v->prep_set[s] = sets[0];
        v->post_set[s] = sets[1];
    }
    VkSamplerCreateInfo si = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
    si.magFilter = si.minFilter = VK_FILTER_LINEAR;
    si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    si.maxLod = 0.0f;
    ok = ok && vkCreateSampler(d->device, &si, NULL, &v->linear) == VK_SUCCESS;
    VkCommandBufferAllocateInfo cai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
    cai.commandPool = d->pool;
    cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cai.commandBufferCount = 2;
    ok = ok && vkAllocateCommandBuffers(d->device, &cai, v->cmd) == VK_SUCCESS;
    VkFenceCreateInfo fi = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    for (int s = 0; ok && s < 2; s++) ok = vkCreateFence(d->device, &fi, NULL, &v->fence[s]) == VK_SUCCESS;
    if (ok && d->timestamp_ns > 0.0f) {
        VkQueryPoolCreateInfo qi = { VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO };
        qi.queryType = VK_QUERY_TYPE_TIMESTAMP;
        qi.queryCount = 4;
        if (vkCreateQueryPool(d->device, &qi, NULL, &v->ts) != VK_SUCCESS) v->ts = VK_NULL_HANDLE;
    }
    v->last_slot = -1;
    if (!ok) {
        if (err) snprintf(err, err_cap, "%s", TR("DLSS: não foi possível criar os recursos da GPU"));
        dlss_view_free(v);
        return NULL;
    }
    return v;
}

static void wait_slot(DlssView* v, int s) {
    if (!v->inflight[s]) return;
    vkWaitForFences(v->d->device, 1, &v->fence[s], VK_TRUE, UINT64_MAX);
    v->inflight[s] = false;
    uint64_t t[2];
    if (v->ts && vkGetQueryPoolResults(v->d->device, v->ts, (uint32_t)s * 2, 2, sizeof t, t, sizeof t[0],
                                       VK_QUERY_RESULT_64_BIT) == VK_SUCCESS && t[1] > t[0])
        v->gpu_ms = (double)(t[1] - t[0]) * v->d->timestamp_ns * 1e-6;
}

void dlss_view_wait(DlssView* v) {
    if (!v) return;
    wait_slot(v, 0);
    wait_slot(v, 1);
}

static void free_images(DlssView* v) {
    for (int i = 0; i < IM_RENDER_COUNT; i++) img_destroy(v->d, &v->rimg[i]);
    img_destroy(v->d, &v->out);
    img_destroy(v->d, &v->ldr);
    v->rw = v->rh = v->ow = v->oh = 0;
}

void dlss_view_free(DlssView* v) {
    if (!v) return;
    GpuDevice* d = v->d;
    dlss_view_wait(v);
    vkQueueWaitIdle(d->queue); // the UI may still sample the display image
    dlss_feature_free(v->feat);
    free_images(v);
    img_destroy(d, &v->lut);
    for (int s = 0; s < 2; s++)
        if (v->fence[s]) vkDestroyFence(d->device, v->fence[s], NULL);
    if (v->cmd[0]) vkFreeCommandBuffers(d->device, d->pool, 2, v->cmd);
    if (v->ts) vkDestroyQueryPool(d->device, v->ts, NULL);
    if (v->linear) vkDestroySampler(d->device, v->linear, NULL);
    if (v->pool) vkDestroyDescriptorPool(d->device, v->pool, NULL);
    if (v->prep) vkDestroyPipeline(d->device, v->prep, NULL);
    if (v->post) vkDestroyPipeline(d->device, v->post, NULL);
    if (v->prep_layout) vkDestroyPipelineLayout(d->device, v->prep_layout, NULL);
    if (v->post_layout) vkDestroyPipelineLayout(d->device, v->post_layout, NULL);
    if (v->prep_dsl) vkDestroyDescriptorSetLayout(d->device, v->prep_dsl, NULL);
    if (v->post_dsl) vkDestroyDescriptorSetLayout(d->device, v->post_dsl, NULL);
    free(v);
}

// --- Images and the display LUT ------------------------------------------------------------------

static bool ensure_images(DlssView* v, int rw, int rh, int ow, int oh) {
    if (rw == v->rw && rh == v->rh && ow == v->ow && oh == v->oh && v->ldr.img) return true;
    dlss_view_wait(v);
    vkQueueWaitIdle(v->d->queue); // the UI may still sample the old display image
    free_images(v);
    const VkImageUsageFlags rwu = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    const VkFormat fmts[IM_RENDER_COUNT] = { VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R16G16B16A16_SFLOAT,
                                             VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R16G16B16A16_SFLOAT,
                                             VK_FORMAT_R32_SFLOAT, VK_FORMAT_R16G16B16A16_SFLOAT };
    bool ok = true;
    for (int i = 0; ok && i < IM_RENDER_COUNT; i++) ok = img_create(v->d, &v->rimg[i], rw, rh, 1, fmts[i], rwu);
    ok = ok && img_create(v->d, &v->out, ow, oh, 1, VK_FORMAT_R16G16B16A16_SFLOAT, rwu) &&
         img_create(v->d, &v->ldr, ow, oh, 1, VK_FORMAT_R8G8B8A8_UNORM,
                    VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    if (!ok) {
        free_images(v);
        snprintf(v->error, sizeof v->error, "%s", TR("DLSS: sem memória de vídeo para as imagens"));
        return false;
    }
    v->rw = rw;
    v->rh = rh;
    v->ow = ow;
    v->oh = oh;
    v->fresh = true;
    v->have_prev = false;
    v->serial++;
    return true;
}

static uint16_t f32_to_f16(float f) {
    uint32_t x;
    memcpy(&x, &f, 4);
    uint32_t sign = (x >> 16) & 0x8000u;
    int32_t e = (int32_t)((x >> 23) & 0xFF) - 127 + 15;
    uint32_t m = x & 0x7FFFFFu;
    if (e <= 0) return (uint16_t)sign;
    if (e >= 31) return (uint16_t)(sign | 0x7C00u);
    return (uint16_t)(sign | ((uint32_t)e << 10) | ((m + 0x1000u) >> 13));
}

static float f16_to_f32(uint16_t h) {
    uint32_t sign = (uint32_t)(h & 0x8000u) << 16, e = (h >> 10) & 0x1Fu, m = h & 0x3FFu, x;
    if (e == 0) {
        if (m == 0) x = sign;
        else { // subnormal
            int s = -1;
            do {
                s++;
                m <<= 1;
            } while ((m & 0x400u) == 0);
            x = sign | ((uint32_t)(127 - 15 - s) << 23) | ((m & 0x3FFu) << 13);
        }
    } else if (e == 31) {
        x = sign | 0x7F800000u | (m << 13);
    } else {
        x = sign | ((e + 127 - 15) << 23) | (m << 13);
    }
    float f;
    memcpy(&f, &x, 4);
    return f;
}

// Blender's view (look, gamma; the exposure goes before the LUT) for log2-spaced values 2^-14 .. 2^10, as rt_post.comp.
static bool ensure_lut(DlssView* v, const ColorView* view) {
    ColorView cv = *view;
    cv.exposure = 0.0f;
    if (v->lut_ok && cm_view_equal(&cv, &v->lut_view)) return true;
    GpuDevice* d = v->d;
    int n = LUT_N;
    size_t cnt = (size_t)n * n * n;
    float* in = malloc(sizeof(float) * 3 * cnt);
    float* out = malloc(sizeof(float) * 3 * cnt);
    uint16_t* px = malloc(sizeof(uint16_t) * 4 * cnt);
    bool ok = in && out && px;
    if (ok) {
        for (int b = 0; b < n; b++)
            for (int g = 0; g < n; g++)
                for (int r = 0; r < n; r++) {
                    size_t i = ((size_t)b * n + g) * n + r;
                    in[i * 3] = exp2f((float)r / (float)(n - 1) * 24.0f - 14.0f);
                    in[i * 3 + 1] = exp2f((float)g / (float)(n - 1) * 24.0f - 14.0f);
                    in[i * 3 + 2] = exp2f((float)b / (float)(n - 1) * 24.0f - 14.0f);
                }
        cm_display_image_f(&cv, in, n * n, n, out);
        for (size_t i = 0; i < cnt; i++) {
            for (int k = 0; k < 3; k++) px[i * 4 + k] = f32_to_f16(out[i * 3 + k]);
            px[i * 4 + 3] = f32_to_f16(1.0f);
        }
    }
    dlss_view_wait(v);
    if (ok && !v->lut.img)
        ok = img_create(d, &v->lut, n, n, n, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    VkBuffer stg = VK_NULL_HANDLE;
    VkDeviceMemory smem = VK_NULL_HANDLE;
    if (ok) {
        VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
        bi.size = sizeof(uint16_t) * 4 * cnt;
        bi.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        ok = vkCreateBuffer(d->device, &bi, NULL, &stg) == VK_SUCCESS;
        VkMemoryRequirements mr;
        if (ok) vkGetBufferMemoryRequirements(d->device, stg, &mr);
        VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
        ai.allocationSize = ok ? mr.size : 0;
        ai.memoryTypeIndex = ok ? mem_type(d, mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) : 0;
        ok = ok && ai.memoryTypeIndex != UINT32_MAX && vkAllocateMemory(d->device, &ai, NULL, &smem) == VK_SUCCESS &&
             vkBindBufferMemory(d->device, stg, smem, 0) == VK_SUCCESS;
        void* p = NULL;
        ok = ok && vkMapMemory(d->device, smem, 0, VK_WHOLE_SIZE, 0, &p) == VK_SUCCESS;
        if (ok) {
            memcpy(p, px, sizeof(uint16_t) * 4 * cnt);
            vkUnmapMemory(d->device, smem);
        }
    }
    if (ok) {
        VkCommandBuffer cmd = begin_once(d);
        ok = cmd != VK_NULL_HANDLE;
        if (ok) {
            layout_barrier(cmd, v->lut.img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
                           VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
            VkBufferImageCopy region = { 0 };
            region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            region.imageSubresource.layerCount = 1;
            region.imageExtent = (VkExtent3D){ (uint32_t)n, (uint32_t)n, (uint32_t)n };
            vkCmdCopyBufferToImage(cmd, stg, v->lut.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
            layout_barrier(cmd, v->lut.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                           VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                           VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
            ok = end_once(d, cmd);
        }
    }
    if (stg) vkDestroyBuffer(d->device, stg, NULL);
    if (smem) vkFreeMemory(d->device, smem, NULL);
    free(in);
    free(out);
    free(px);
    if (ok) {
        v->lut_ok = true;
        v->lut_view = cv;
    } else {
        snprintf(v->error, sizeof v->error, "%s", TR("DLSS: não foi possível montar a gestão de cor"));
    }
    return ok;
}

// --- Frame -----------------------------------------------------------------------------------

static void cam_push(const RenderCamera* c, float pos[4], float fwd[4], float right[4]) {
    pos[0] = c->pos.x, pos[1] = c->pos.y, pos[2] = c->pos.z, pos[3] = c->ortho ? 1.0f : 0.0f;
    fwd[0] = c->fwd.x, fwd[1] = c->fwd.y, fwd[2] = c->fwd.z, fwd[3] = c->half_w;
    right[0] = c->right.x, right[1] = c->right.y, right[2] = c->right.z, right[3] = c->half_h;
}

// World -> view (x right, y up, z forward, D3D's left-handed view) and view -> clip (D3D, depth 0..1), as math3d.h's
// column-major mat4 memory (the same floats as D3D's row-major, row-vector matrices DLSS reads).
static void cam_matrices(const RenderCamera* c, float wv[16], float vc[16]) {
    vec3 up = v3_norm(v3_cross(c->right, c->fwd));
    vec3 r = v3_norm(c->right), f = v3_norm(c->fwd);
    memset(wv, 0, sizeof(float) * 16);
    float rows[3][3] = { { r.x, r.y, r.z }, { up.x, up.y, up.z }, { f.x, f.y, f.z } };
    for (int i = 0; i < 3; i++) {
        wv[0 * 4 + i] = rows[i][0]; // column 0 holds x of each output row (column-major: m[col * 4 + row])
        wv[1 * 4 + i] = rows[i][1];
        wv[2 * 4 + i] = rows[i][2];
        wv[3 * 4 + i] = -(rows[i][0] * c->pos.x + rows[i][1] * c->pos.y + rows[i][2] * c->pos.z);
    }
    wv[15] = 1.0f;
    memset(vc, 0, sizeof(float) * 16);
    float n = 0.01f, fa = 10000.0f;
    if (c->ortho) {
        vc[0] = 1.0f / c->half_w;
        vc[5] = 1.0f / c->half_h;
        vc[10] = 1.0f / (fa - n);
        vc[14] = -n / (fa - n);
        vc[15] = 1.0f;
    } else {
        vc[0] = 1.0f / c->half_w;
        vc[5] = 1.0f / c->half_h;
        vc[10] = fa / (fa - n);
        vc[11] = 1.0f;
        vc[14] = -n * fa / (fa - n);
    }
}

static DlssImage dimg(const Img* im) {
    DlssImage d = { im->img, im->view, im->fmt, im->w, im->h };
    return d;
}

static void write_prep_set(DlssView* v, int s, const GpuRenderBuffers* b) {
    VkDescriptorBufferInfo bi[3] = { { b->accum, 0, VK_WHOLE_SIZE }, { b->aux, 0, VK_WHOLE_SIZE }, { b->guides, 0, VK_WHOLE_SIZE } };
    VkDescriptorImageInfo ii[IM_RENDER_COUNT];
    VkWriteDescriptorSet w[9];
    memset(w, 0, sizeof w);
    int n = 0;
    for (int i = 0; i < 3; i++, n++) {
        w[n].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[n].dstSet = v->prep_set[s];
        w[n].dstBinding = (uint32_t)i;
        w[n].descriptorCount = 1;
        w[n].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w[n].pBufferInfo = &bi[i];
    }
    for (int i = 0; i < IM_RENDER_COUNT; i++, n++) {
        ii[i] = (VkDescriptorImageInfo){ VK_NULL_HANDLE, v->rimg[i].view, VK_IMAGE_LAYOUT_GENERAL };
        w[n].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[n].dstSet = v->prep_set[s];
        w[n].dstBinding = (uint32_t)(3 + i);
        w[n].descriptorCount = 1;
        w[n].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        w[n].pImageInfo = &ii[i];
    }
    vkUpdateDescriptorSets(v->d->device, (uint32_t)n, w, 0, NULL);
}

static void write_post_set(DlssView* v, int s, bool use_dlss) {
    VkWriteDescriptorSet w[4];
    memset(w, 0, sizeof w);
    int n = 0;
    VkDescriptorImageInfo pi[4] = {
        { v->linear, use_dlss ? v->out.view : v->rimg[IM_COLOR].view, VK_IMAGE_LAYOUT_GENERAL },
        { v->linear, v->lut.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { VK_NULL_HANDLE, v->ldr.view, VK_IMAGE_LAYOUT_GENERAL },
        { VK_NULL_HANDLE, v->out.view, VK_IMAGE_LAYOUT_GENERAL },
    };
    for (int i = 0; i < 4; i++, n++) {
        w[n].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[n].dstSet = v->post_set[s];
        w[n].dstBinding = (uint32_t)i;
        w[n].descriptorCount = 1;
        w[n].descriptorType = i < 2 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        w[n].pImageInfo = &pi[i];
    }
    vkUpdateDescriptorSets(v->d->device, (uint32_t)n, w, 0, NULL);
}

bool dlss_view_frame(DlssView* v, const DlssViewFrame* f) {
    v->error[0] = 0;
    GpuRenderBuffers b;
    if (!gpu_render_buffers(f->job, &b)) return false; // nothing new, or a batch in flight
    if (!b.guides) {
        snprintf(v->error, sizeof v->error, "%s", TR("DLSS: o job não guarda as guias"));
        return false;
    }
    int ow = f->out_w > 0 ? f->out_w : b.width, oh = f->out_h > 0 ? f->out_h : b.height;
    int s = v->slot;
    wait_slot(v, s);
    if (!ensure_images(v, b.width, b.height, ow, oh) || !ensure_lut(v, &f->view)) return false;
    GpuDevice* d = v->d;
    VkCommandBuffer cmd = v->cmd[s];
    vkResetCommandBuffer(cmd, 0);
    VkCommandBufferBeginInfo cbi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    cbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &cbi);
    if (v->ts) {
        vkCmdResetQueryPool(cmd, v->ts, (uint32_t)s * 2, 2);
        vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, v->ts, (uint32_t)s * 2);
    }
    // The feature (Ray Reconstruction) for these sizes and quality: created in this command buffer
    bool want = f->dlss && dlss_available(DLSS_MODE_RR);
    if (!want && v->feat) {
        dlss_view_wait(v);
        dlss_feature_free(v->feat);
        v->feat = NULL;
    }
    if (want) {
        int fi_w, fi_h, fo_w, fo_h;
        dlss_feature_size(v->feat, &fi_w, &fi_h, &fo_w, &fo_h);
        if (!v->feat || fi_w != b.width || fi_h != b.height || fo_w != ow || fo_h != oh || v->fq != f->quality) {
            if (v->feat) {
                dlss_view_wait(v);
                vkQueueWaitIdle(d->queue);
                dlss_feature_free(v->feat);
            }
            double t0 = tl_time_seconds();
            v->feat = dlss_feature_create(cmd, DLSS_MODE_RR, f->quality, b.width, b.height, ow, oh, DLSS_FLAG_HDR | DLSS_FLAG_MV_LOW_RES);
            fprintf(stderr, "[Tlender] DLSS RR: recurso %dx%d -> %dx%d criado em %.0f ms\n", b.width, b.height, ow, oh,
                    (tl_time_seconds() - t0) * 1000.0);
            v->feat_failed = false;
            v->fq = f->quality;
            v->feat_new = true;
            if (!v->feat) snprintf(v->error, sizeof v->error, "%s", TR(dlss_status()));
        }
    }
    bool use_dlss = v->feat != NULL && !v->feat_failed;
    write_prep_set(v, s, &b);

    // The job's last batch (an earlier submission) wrote the buffers; the UI sampled the display image.
    VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
    mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, // (no fragment stage: the tests' queue may be compute only)
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    if (v->fresh) {
        for (int i = 0; i < IM_RENDER_COUNT; i++)
            layout_barrier(cmd, v->rimg[i].img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, 0,
                           VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
        layout_barrier(cmd, v->out.img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, 0, VK_ACCESS_SHADER_WRITE_BIT,
                       VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
    }
    layout_barrier(cmd, v->ldr.img, v->fresh ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                   VK_IMAGE_LAYOUT_GENERAL, 0, VK_ACCESS_SHADER_WRITE_BIT,
                   VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
    v->fresh = false;

    bool reset = f->reset || !v->have_prev || v->feat_new;
    PrepPush pp;
    memset(&pp, 0, sizeof pp);
    pp.dims[0] = b.width;
    pp.dims[1] = b.height;
    pp.dims[2] = reset ? PREP_NO_MOTION : 0;
    cam_push(&f->cam, pp.cur_pos, pp.cur_fwd, pp.cur_right);
    cam_push(v->have_prev ? &v->prev : &f->cam, pp.prev_pos, pp.prev_fwd, pp.prev_right);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, v->prep);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, v->prep_layout, 0, 1, &v->prep_set[s], 0, NULL);
    vkCmdPushConstants(cmd, v->prep_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pp, &pp);
    vkCmdDispatch(cmd, (uint32_t)(b.width + 7) / 8, (uint32_t)(b.height + 7) / 8, 1);
    mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mb, 0, NULL, 0,
                         NULL);
    if (use_dlss) {
        DlssEval e;
        memset(&e, 0, sizeof e);
        e.color = dimg(&v->rimg[IM_COLOR]);
        e.output = dimg(&v->out);
        e.depth = dimg(&v->rimg[IM_DEPTH]);
        e.motion = dimg(&v->rimg[IM_MOTION]);
        e.diffuse_albedo = dimg(&v->rimg[IM_DIFFUSE]);
        e.specular_albedo = dimg(&v->rimg[IM_SPECULAR]);
        e.normal_roughness = dimg(&v->rimg[IM_NORMAL]);
        e.pre_exposure = 1.0f;
        e.frame_ms = f->frame_ms;
        e.reset = reset;
        cam_matrices(&f->cam, e.world_to_view, e.view_to_clip);
        if (!dlss_evaluate(cmd, v->feat, &e)) { // this frame and the next ones show the passthrough
            use_dlss = false;
            v->feat_failed = true;
            snprintf(v->error, sizeof v->error, "%s", TR(dlss_status()));
        }
        mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0, NULL, 0,
                             NULL);
    }
    write_post_set(v, s, use_dlss);
    PostPush qp;
    memset(&qp, 0, sizeof qp);
    qp.dims[0] = ow;
    qp.dims[1] = oh;
    qp.dims[2] = use_dlss ? 0 : 1;
    qp.p0[0] = exp2f(f->view.exposure);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, v->post);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, v->post_layout, 0, 1, &v->post_set[s], 0, NULL);
    vkCmdPushConstants(cmd, v->post_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof qp, &qp);
    vkCmdDispatch(cmd, (uint32_t)(ow + 7) / 8, (uint32_t)(oh + 7) / 8, 1);
    // The display image for the UI; the job's next batch (a later submission) waits for the reads of its buffers.
    layout_barrier(cmd, v->ldr.img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_SHADER_WRITE_BIT,
                   VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                   VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
    mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    if (v->ts) vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, v->ts, (uint32_t)s * 2 + 1);
    vkEndCommandBuffer(cmd);
    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    vkResetFences(d->device, 1, &v->fence[s]);
    if (vkQueueSubmit(d->queue, 1, &si, v->fence[s]) != VK_SUCCESS) {
        snprintf(v->error, sizeof v->error, "%s", TR("DLSS: o envio para a GPU falhou"));
        return false;
    }
    v->inflight[s] = true;
    v->last_slot = s;
    v->slot = 1 - s;
    v->prev = f->cam;
    v->have_prev = true;
    v->feat_new = false;
    v->used_dlss = use_dlss;
    return true;
}

VkImageView dlss_view_output(const DlssView* v, int* w, int* h, uint32_t* serial) {
    if (w) *w = v ? v->ow : 0;
    if (h) *h = v ? v->oh : 0;
    if (serial) *serial = v ? v->serial : 0;
    return v && v->last_slot >= 0 ? v->ldr.view : VK_NULL_HANDLE;
}

bool dlss_view_used_dlss(const DlssView* v) { return v && v->used_dlss; }
const char* dlss_view_error(const DlssView* v) { return v ? v->error : ""; }
double dlss_view_gpu_ms(const DlssView* v) { return v ? v->gpu_ms : 0.0; }

bool dlss_view_read_hdr(DlssView* v, float* rgb) {
    if (!v || v->last_slot < 0 || !v->out.img) return false;
    GpuDevice* d = v->d;
    dlss_view_wait(v);
    VkDeviceSize size = (VkDeviceSize)v->ow * v->oh * 8;
    VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    bi.size = size;
    bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    VkBuffer buf = VK_NULL_HANDLE;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    bool ok = vkCreateBuffer(d->device, &bi, NULL, &buf) == VK_SUCCESS;
    VkMemoryRequirements mr;
    if (ok) vkGetBufferMemoryRequirements(d->device, buf, &mr);
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    if (ok) {
        ai.allocationSize = mr.size;
        ai.memoryTypeIndex = mem_type(d, mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    }
    ok = ok && ai.memoryTypeIndex != UINT32_MAX && vkAllocateMemory(d->device, &ai, NULL, &mem) == VK_SUCCESS &&
         vkBindBufferMemory(d->device, buf, mem, 0) == VK_SUCCESS;
    VkCommandBuffer cmd = ok ? begin_once(d) : VK_NULL_HANDLE;
    ok = ok && cmd;
    if (ok) {
        VkBufferImageCopy region = { 0 };
        region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        region.imageSubresource.layerCount = 1;
        region.imageExtent = (VkExtent3D){ (uint32_t)v->ow, (uint32_t)v->oh, 1 };
        vkCmdCopyImageToBuffer(cmd, v->out.img, VK_IMAGE_LAYOUT_GENERAL, buf, 1, &region);
        VkMemoryBarrier hb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
        hb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        hb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &hb, 0, NULL, 0, NULL);
        ok = end_once(d, cmd);
    }
    const uint16_t* px = NULL;
    ok = ok && vkMapMemory(d->device, mem, 0, VK_WHOLE_SIZE, 0, (void**)&px) == VK_SUCCESS;
    if (ok) {
        size_t n = (size_t)v->ow * v->oh;
        for (size_t i = 0; i < n; i++)
            for (int k = 0; k < 3; k++) rgb[i * 3 + k] = f16_to_f32(px[i * 4 + k]);
        vkUnmapMemory(d->device, mem);
    }
    if (buf) vkDestroyBuffer(d->device, buf, NULL);
    if (mem) vkFreeMemory(d->device, mem, NULL);
    return ok;
}

// Copies an image (GENERAL) to a host buffer and returns it as floats (RGBA16F or R32F), 4 per pixel.
static bool read_image(DlssView* v, const Img* im, float* rgba) {
    GpuDevice* d = v->d;
    bool half = im->fmt == VK_FORMAT_R16G16B16A16_SFLOAT;
    size_t n = (size_t)im->w * im->h;
    VkDeviceSize size = (VkDeviceSize)n * (half ? 8 : 4);
    VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    bi.size = size;
    bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    VkBuffer buf = VK_NULL_HANDLE;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    bool ok = vkCreateBuffer(d->device, &bi, NULL, &buf) == VK_SUCCESS;
    VkMemoryRequirements mr;
    if (ok) vkGetBufferMemoryRequirements(d->device, buf, &mr);
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    if (ok) {
        ai.allocationSize = mr.size;
        ai.memoryTypeIndex = mem_type(d, mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    }
    ok = ok && ai.memoryTypeIndex != UINT32_MAX && vkAllocateMemory(d->device, &ai, NULL, &mem) == VK_SUCCESS &&
         vkBindBufferMemory(d->device, buf, mem, 0) == VK_SUCCESS;
    VkCommandBuffer cmd = ok ? begin_once(d) : VK_NULL_HANDLE;
    ok = ok && cmd;
    if (ok) {
        VkBufferImageCopy region = { 0 };
        region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        region.imageSubresource.layerCount = 1;
        region.imageExtent = (VkExtent3D){ (uint32_t)im->w, (uint32_t)im->h, 1 };
        vkCmdCopyImageToBuffer(cmd, im->img, VK_IMAGE_LAYOUT_GENERAL, buf, 1, &region);
        VkMemoryBarrier hb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
        hb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        hb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &hb, 0, NULL, 0, NULL);
        ok = end_once(d, cmd);
    }
    void* p = NULL;
    ok = ok && vkMapMemory(d->device, mem, 0, VK_WHOLE_SIZE, 0, &p) == VK_SUCCESS;
    if (ok) {
        for (size_t i = 0; i < n; i++) {
            if (half)
                for (int k = 0; k < 4; k++) rgba[i * 4 + k] = f16_to_f32(((const uint16_t*)p)[i * 4 + k]);
            else {
                rgba[i * 4] = ((const float*)p)[i];
                rgba[i * 4 + 1] = rgba[i * 4 + 2] = rgba[i * 4 + 3] = 0.0f;
            }
        }
        vkUnmapMemory(d->device, mem);
    }
    if (buf) vkDestroyBuffer(d->device, buf, NULL);
    if (mem) vkFreeMemory(d->device, mem, NULL);
    return ok;
}

bool dlss_view_read_input(DlssView* v, int which, float* rgba, int* w, int* h) {
    if (!v || v->last_slot < 0 || which < 0 || which >= IM_RENDER_COUNT || !v->rimg[which].img) return false;
    dlss_view_wait(v);
    if (w) *w = v->rimg[which].w;
    if (h) *h = v->rimg[which].h;
    return rgba ? read_image(v, &v->rimg[which], rgba) : true;
}

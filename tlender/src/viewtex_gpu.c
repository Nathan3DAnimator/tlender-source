#include "viewtex.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GLFW_INCLUDE_VULKAN
#include <GLFW/glfw3.h>

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include <cimgui.h>
#include <cimgui_impl.h>

#define VIEWTEX_MAX_SETS 1024
#define VIEWTEX_UDIM_SETS 64
#define VIEWTEX_IDLE_FRAMES 600 // images unused for this many frames are released (the cache reloads them on use)

static void barrier(VkCommandBuffer cmd, VkImage image, uint32_t level, uint32_t count, uint32_t layers, VkImageLayout from,
                    VkImageLayout to, VkAccessFlags src_access, VkAccessFlags dst_access, VkPipelineStageFlags src_stage,
                    VkPipelineStageFlags dst_stage) {
    VkImageMemoryBarrier b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
    b.oldLayout = from;
    b.newLayout = to;
    b.srcAccessMask = src_access;
    b.dstAccessMask = dst_access;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    b.subresourceRange.baseMipLevel = level;
    b.subresourceRange.levelCount = count;
    b.subresourceRange.layerCount = layers;
    vkCmdPipelineBarrier(cmd, src_stage, dst_stage, 0, 0, NULL, 0, NULL, 1, &b);
}

static void destroy_now(ViewTexCache* c, VkCtx* ctx, ViewTex* t) {
    if (!t) return;
    if (t->imgui_set) ImGui_ImplVulkan_RemoveTexture(t->imgui_set);
    if (t->set) vkFreeDescriptorSets(ctx->device, t->layers ? c->udim_pool : c->pool, 1, &t->set);
    if (t->map.buffer) gpu_buffer_destroy(ctx, &t->map);
    if (t->view) vkDestroyImageView(ctx->device, t->view, NULL);
    if (t->image) vkDestroyImage(ctx->device, t->image, NULL);
    if (t->memory) vkFreeMemory(ctx->device, t->memory, NULL);
    free(t);
}

static void release(ViewTexCache* c, VkCtx* ctx, ViewTex* t) {
    if (c->garbage_count + 1 > c->garbage_cap) {
        int cap = c->garbage_cap ? c->garbage_cap * 2 : 16;
        ViewTex** g = realloc(c->garbage, sizeof *g * cap);
        uint64_t* f = realloc(c->garbage_frame, sizeof *f * cap);
        if (g) c->garbage = g;
        if (f) c->garbage_frame = f;
        if (!g || !f) { // no memory: wait for the GPU instead
            vkDeviceWaitIdle(ctx->device);
            destroy_now(c, ctx, t);
            return;
        }
        c->garbage_cap = cap;
    }
    c->garbage[c->garbage_count] = t;
    c->garbage_frame[c->garbage_count] = ctx->frame_number;
    c->garbage_count++;
}

// Device-local RGBA8 image with its mip chain made by blits, uploaded and waited for, plus its viewport descriptor.
// layers > 0: a UDIM image, `layers` array layers one after the other in texels, with its tile map.
static ViewTex* make_texture_ex(ViewTexCache* c, VkCtx* ctx, const uint32_t* texels, int w, int h, uint32_t layers,
                                const int32_t* map) {
    if (w <= 0 || h <= 0 || (uint32_t)w > ctx->gpu_props.limits.maxImageDimension2D ||
        (uint32_t)h > ctx->gpu_props.limits.maxImageDimension2D || layers > ctx->gpu_props.limits.maxImageArrayLayers ||
        (layers && !c->udim_pool))
        return NULL;
    ViewTex* t = calloc(1, sizeof *t);
    if (!t) return NULL;
    t->width = w;
    t->height = h;
    t->layers = layers;
    uint32_t nl = layers ? layers : 1;
    VkFormatProperties fp;
    vkGetPhysicalDeviceFormatProperties(ctx->gpu, VK_FORMAT_R8G8B8A8_UNORM, &fp);
    VkFormatFeatureFlags need = VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT |
                                VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    t->levels = 1;
    if ((fp.optimalTilingFeatures & need) == need)
        for (int m = w > h ? w : h; m > 1; m >>= 1) t->levels++;

    VkImageCreateInfo ii = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    ii.imageType = VK_IMAGE_TYPE_2D;
    ii.format = VK_FORMAT_R8G8B8A8_UNORM; // texels are sRGB-encoded bytes, like the swapchain and the object colors
    ii.extent = (VkExtent3D){ (uint32_t)w, (uint32_t)h, 1 };
    ii.mipLevels = t->levels;
    ii.arrayLayers = nl;
    ii.samples = VK_SAMPLE_COUNT_1_BIT;
    ii.tiling = VK_IMAGE_TILING_OPTIMAL;
    ii.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(ctx->device, &ii, NULL, &t->image) != VK_SUCCESS) goto fail;
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(ctx->device, t->image, &req);
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = vkctx_find_memory(ctx, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (vkAllocateMemory(ctx->device, &ai, NULL, &t->memory) != VK_SUCCESS) goto fail;
    vk_check(vkBindImageMemory(ctx->device, t->image, t->memory, 0), "vkBindImageMemory(viewtex)");

    VkImageViewCreateInfo vi = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    vi.image = t->image;
    vi.viewType = layers ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
    vi.format = ii.format;
    vi.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    vi.subresourceRange.levelCount = t->levels;
    vi.subresourceRange.layerCount = nl;
    if (vkCreateImageView(ctx->device, &vi, NULL, &t->view) != VK_SUCCESS) goto fail;

    // Upload: level 0 from a staging buffer, then each level blitted from the previous one. Another command buffer
    // than the frame's (it may be recording): submitted and waited for here, so the texture is ready to bind.
    GpuBuffer staging;
    if (!gpu_buffer_create(ctx, &staging, texels, (VkDeviceSize)w * h * 4 * nl, VK_BUFFER_USAGE_TRANSFER_SRC_BIT)) goto fail;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkCommandBufferAllocateInfo ci = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
    ci.commandPool = ctx->cmd_pool;
    ci.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ci.commandBufferCount = 1;
    vk_check(vkAllocateCommandBuffers(ctx->device, &ci, &cmd), "vkAllocateCommandBuffers(viewtex)");
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vk_check(vkBeginCommandBuffer(cmd, &bi), "vkBeginCommandBuffer(viewtex)");
    barrier(cmd, t->image, 0, t->levels, nl, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
            VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    VkBufferImageCopy region = { 0 };
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.layerCount = nl;
    region.imageExtent = (VkExtent3D){ (uint32_t)w, (uint32_t)h, 1 };
    vkCmdCopyBufferToImage(cmd, staging.buffer, t->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    int32_t lw = w, lh = h;
    for (uint32_t l = 1; l < t->levels; l++) {
        barrier(cmd, t->image, l - 1, 1, nl, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT);
        int32_t nw = lw > 1 ? lw / 2 : 1, nh = lh > 1 ? lh / 2 : 1;
        VkImageBlit blit = { 0 };
        blit.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        blit.srcSubresource.mipLevel = l - 1;
        blit.srcSubresource.layerCount = nl;
        blit.srcOffsets[1] = (VkOffset3D){ lw, lh, 1 };
        blit.dstSubresource = blit.srcSubresource;
        blit.dstSubresource.mipLevel = l;
        blit.dstOffsets[1] = (VkOffset3D){ nw, nh, 1 };
        vkCmdBlitImage(cmd, t->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, t->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                       1, &blit, VK_FILTER_LINEAR);
        barrier(cmd, t->image, l - 1, 1, nl, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
        lw = nw;
        lh = nh;
    }
    barrier(cmd, t->image, t->levels - 1, 1, nl, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    vk_check(vkEndCommandBuffer(cmd), "vkEndCommandBuffer(viewtex)");
    VkFence fence = VK_NULL_HANDLE;
    VkFenceCreateInfo fi = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    vk_check(vkCreateFence(ctx->device, &fi, NULL, &fence), "vkCreateFence(viewtex)");
    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    vk_check(vkQueueSubmit(ctx->queue, 1, &si, fence), "vkQueueSubmit(viewtex)");
    vk_check(vkWaitForFences(ctx->device, 1, &fence, VK_TRUE, UINT64_MAX), "vkWaitForFences(viewtex)");
    vkDestroyFence(ctx->device, fence, NULL);
    vkFreeCommandBuffers(ctx->device, ctx->cmd_pool, 1, &cmd);
    gpu_buffer_destroy(ctx, &staging);

    if (layers && !gpu_buffer_create(ctx, &t->map, map, sizeof(int32_t) * VIEWTEX_UDIM_TILES,
                                     VK_BUFFER_USAGE_STORAGE_BUFFER_BIT))
        goto fail;
    VkDescriptorSetAllocateInfo dai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
    dai.descriptorPool = layers ? c->udim_pool : c->pool;
    dai.descriptorSetCount = 1;
    dai.pSetLayouts = layers ? &c->udim_layout : &c->set_layout;
    if (vkAllocateDescriptorSets(ctx->device, &dai, &t->set) != VK_SUCCESS) {
        t->set = VK_NULL_HANDLE;
        goto fail;
    }
    VkDescriptorImageInfo di = { c->sampler, t->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkDescriptorBufferInfo bi_map = { t->map.buffer, 0, VK_WHOLE_SIZE };
    VkWriteDescriptorSet wr[2] = { { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET }, { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET } };
    wr[0].dstSet = t->set;
    wr[0].descriptorCount = 1;
    wr[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    wr[0].pImageInfo = &di;
    wr[1].dstSet = t->set;
    wr[1].dstBinding = 1;
    wr[1].descriptorCount = 1;
    wr[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    wr[1].pBufferInfo = &bi_map;
    vkUpdateDescriptorSets(ctx->device, layers ? 2 : 1, wr, 0, NULL);
    t->last_used = ctx->frame_number;
    return t;
fail:
    destroy_now(c, ctx, t);
    return NULL;
}

static ViewTex* make_texture(ViewTexCache* c, VkCtx* ctx, const uint32_t* texels, int w, int h) {
    return make_texture_ex(c, ctx, texels, w, h, 0, NULL);
}

// Straight color of an associated texel (TlImage keeps color times alpha; the textures hold straight color: opaque in
// the viewport, the real alpha in the UV Editor).
static uint32_t straight_texel(uint32_t p) {
    uint32_t a = p >> 24;
    if (a == 0 || a == 255) return p;
    uint32_t out = a << 24;
    for (int k = 0; k < 3; k++) {
        uint32_t v = ((p >> (8 * k)) & 0xFF) * 255 / a;
        out |= (v > 255 ? 255 : v) << (8 * k);
    }
    return out;
}

#define VIEWTEX_UDIM_MAX_BYTES ((size_t)768 << 20) // a UDIM texture past this is made at half the size, then a quarter...

// The array texture of a UDIM image: its readable tiles as layers (nearest-sampled to the largest tile's size) and the
// map from tile to layer.
static ViewTex* make_udim(ViewTexCache* c, VkCtx* ctx, const TlImage* img) {
    int w = 0, h = 0;
    uint32_t layers = 0;
    for (int k = 0; k < img->tile_count; k++) {
        const TlImage* t = img->tile[k];
        if (!t || !t->texels || t->width <= 0 || t->height <= 0) continue;
        if (t->width > w) w = t->width;
        if (t->height > h) h = t->height;
        layers++;
    }
    if (!layers) return NULL;
    uint32_t max_layers = ctx->gpu_props.limits.maxImageArrayLayers;
    if (layers > max_layers) layers = max_layers;
    int max_dim = (int)ctx->gpu_props.limits.maxImageDimension2D;
    while ((w > max_dim || h > max_dim || (size_t)w * h * 4 * layers > VIEWTEX_UDIM_MAX_BYTES) && (w > 1 || h > 1)) {
        w = w > 1 ? w / 2 : 1;
        h = h > 1 ? h / 2 : 1;
    }
    uint32_t* px = malloc((size_t)w * h * layers * sizeof *px);
    int32_t map[VIEWTEX_UDIM_TILES];
    if (!px) return NULL;
    for (int i = 0; i < VIEWTEX_UDIM_TILES; i++) map[i] = -1;
    uint32_t l = 0;
    for (int k = 0; k < img->tile_count && l < layers; k++) {
        const TlImage* t = img->tile[k];
        if (!t || !t->texels || t->width <= 0 || t->height <= 0) continue;
        int idx = img->tile_number[k] - IMAGE_UDIM_FIRST;
        if (idx >= 0 && idx < VIEWTEX_UDIM_TILES) map[idx] = (int32_t)l;
        uint32_t* dst = px + (size_t)w * h * l;
        for (int y = 0; y < h; y++) {
            const uint32_t* src = t->texels + (size_t)((int)(((int64_t)y * t->height) / h)) * t->width;
            for (int x = 0; x < w; x++) dst[(size_t)y * w + x] = straight_texel(src[((int64_t)x * t->width) / w]);
        }
        l++;
    }
    ViewTex* r = make_texture_ex(c, ctx, px, w, h, layers, map);
    free(px);
    return r;
}

bool viewtex_init(ViewTexCache* c, VkCtx* ctx) {
    memset(c, 0, sizeof *c);
    VkDescriptorSetLayoutBinding b = { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL };
    VkDescriptorSetLayoutCreateInfo li = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    li.bindingCount = 1;
    li.pBindings = &b;
    vk_check(vkCreateDescriptorSetLayout(ctx->device, &li, NULL, &c->set_layout), "vkCreateDescriptorSetLayout(viewtex)");
    VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VIEWTEX_MAX_SETS };
    VkDescriptorPoolCreateInfo pi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    pi.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    pi.maxSets = VIEWTEX_MAX_SETS;
    pi.poolSizeCount = 1;
    pi.pPoolSizes = &ps;
    vk_check(vkCreateDescriptorPool(ctx->device, &pi, NULL, &c->pool), "vkCreateDescriptorPool(viewtex)");
    VkDescriptorSetLayoutBinding ub[2] = { b, { 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL } };
    li.bindingCount = 2;
    li.pBindings = ub;
    vk_check(vkCreateDescriptorSetLayout(ctx->device, &li, NULL, &c->udim_layout), "vkCreateDescriptorSetLayout(viewtex udim)");
    VkDescriptorPoolSize ups[2] = { { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VIEWTEX_UDIM_SETS },
                                    { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VIEWTEX_UDIM_SETS } };
    pi.maxSets = VIEWTEX_UDIM_SETS;
    pi.poolSizeCount = 2;
    pi.pPoolSizes = ups;
    vk_check(vkCreateDescriptorPool(ctx->device, &pi, NULL, &c->udim_pool), "vkCreateDescriptorPool(viewtex udim)");
    VkSamplerCreateInfo si = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
    si.magFilter = VK_FILTER_LINEAR;
    si.minFilter = VK_FILTER_LINEAR;
    si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    si.maxLod = VK_LOD_CLAMP_NONE;
    vk_check(vkCreateSampler(ctx->device, &si, NULL, &c->sampler), "vkCreateSampler(viewtex)");
    uint32_t white = 0xFFFFFFFFu;
    c->white = make_texture(c, ctx, &white, 1, 1);
    return c->white != NULL;
}

void viewtex_release_imgui(ViewTexCache* c) {
    int n = c->count + c->garbage_count;
    for (int i = 0; i < n + 2; i++) {
        ViewTex* t = i < c->count ? c->items[i] : i < n ? c->garbage[i - c->count] : i == n ? c->white : c->grid;
        if (t && t->imgui_set) {
            ImGui_ImplVulkan_RemoveTexture(t->imgui_set);
            t->imgui_set = VK_NULL_HANDLE;
        }
    }
}

void viewtex_shutdown(ViewTexCache* c, VkCtx* ctx) {
    if (!c->pool) return;
    for (int i = 0; i < c->count; i++) destroy_now(c, ctx, c->items[i]);
    for (int i = 0; i < c->garbage_count; i++) destroy_now(c, ctx, c->garbage[i]);
    destroy_now(c, ctx, c->white);
    destroy_now(c, ctx, c->grid);
    free(c->items);
    free(c->garbage);
    free(c->garbage_frame);
    vkDestroySampler(ctx->device, c->sampler, NULL);
    vkDestroyDescriptorPool(ctx->device, c->pool, NULL);
    vkDestroyDescriptorSetLayout(ctx->device, c->set_layout, NULL);
    vkDestroyDescriptorPool(ctx->device, c->udim_pool, NULL);
    vkDestroyDescriptorSetLayout(ctx->device, c->udim_layout, NULL);
    memset(c, 0, sizeof *c);
}

void viewtex_collect_garbage(ViewTexCache* c, VkCtx* ctx) {
    int keep = 0;
    for (int i = 0; i < c->count; i++) { // images nobody drew for a while
        if (ctx->frame_number > c->items[i]->last_used + VIEWTEX_IDLE_FRAMES) release(c, ctx, c->items[i]);
        else c->items[keep++] = c->items[i];
    }
    c->count = keep;
    keep = 0;
    for (int i = 0; i < c->garbage_count; i++) {
        if (ctx->frame_number >= c->garbage_frame[i] + TL_FRAMES_IN_FLIGHT) {
            destroy_now(c, ctx, c->garbage[i]);
        } else {
            c->garbage[keep] = c->garbage[i];
            c->garbage_frame[keep] = c->garbage_frame[i];
            keep++;
        }
    }
    c->garbage_count = keep;
}

ViewTex* viewtex_image(ViewTexCache* c, VkCtx* ctx, const TlImage* img) {
    bool udim = img && image_key_is_tiled(img->path);
    if (!c->pool || !img || (!udim && (!img->texels || img->width <= 0 || img->height <= 0))) return NULL;
    for (int i = 0; i < c->count; i++) {
        ViewTex* t = c->items[i];
        if (strcmp(t->path, img->path) != 0) continue;
        if (t->revision == img->revision && t->gpu_rev == img->gpu_rev) {
            t->last_used = ctx->frame_number;
            return t;
        }
        release(c, ctx, t); // reloaded: made again below
        c->items[i] = c->items[--c->count];
        break;
    }
    ViewTex* t = NULL;
    if (udim) {
        t = make_udim(c, ctx, img);
    } else {
        size_t n = (size_t)img->width * img->height;
        uint32_t* px = malloc(n * sizeof *px);
        if (!px) return NULL;
        const uint32_t* tx = image_texels(img, IMAGE_TEXELS_ASSOCIATED); // made on the GPU: read back here
        for (size_t i = 0; i < n; i++) px[i] = straight_texel(tx[i]);
        t = make_texture(c, ctx, px, img->width, img->height);
        free(px);
    }
    if (!t) return NULL;
    if (c->count + 1 > c->cap) {
        int cap = c->cap ? c->cap * 2 : 16;
        ViewTex** items = realloc(c->items, sizeof *items * cap);
        if (!items) {
            release(c, ctx, t);
            return NULL;
        }
        c->items = items;
        c->cap = cap;
    }
    snprintf(t->path, sizeof t->path, "%s", img->path);
    t->revision = img->revision;
    t->gpu_rev = img->gpu_rev;
    c->items[c->count++] = t;
    return t;
}

ViewTex* viewtex_grid(ViewTexCache* c, VkCtx* ctx) {
    if (!c->grid && c->pool) {
        uint32_t* px = malloc(sizeof *px * VIEWTEX_GRID_SIZE * VIEWTEX_GRID_SIZE);
        if (!px) return NULL;
        viewtex_uv_grid(px, VIEWTEX_GRID_SIZE);
        c->grid = make_texture(c, ctx, px, VIEWTEX_GRID_SIZE, VIEWTEX_GRID_SIZE);
        free(px);
    }
    return c->grid;
}

static VkDescriptorSet imgui_set(ViewTex* t, int* w, int* h) {
    if (!t || t->layers) return VK_NULL_HANDLE; // ImGui draws 2D textures only
    if (!t->imgui_set) t->imgui_set = ImGui_ImplVulkan_AddTexture(t->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    if (w) *w = t->width;
    if (h) *h = t->height;
    return t->imgui_set;
}

VkDescriptorSet viewtex_imgui_id(ViewTexCache* c, VkCtx* ctx, const Scene* s, const Object* o, int slot, bool grid,
                                 int* w, int* h) {
    if (grid) return imgui_set(viewtex_grid(c, ctx), w, h);
    if (!s || !o) return VK_NULL_HANDLE;
    ViewTexSlot ts = viewtex_slot(s, o, slot, SOLID_COLOR_TEXTURE);
    return ts.image ? imgui_set(viewtex_image(c, ctx, ts.image), w, h) : VK_NULL_HANDLE;
}

VkDescriptorSet viewtex_imgui_image(ViewTexCache* c, VkCtx* ctx, const char* path, int* w, int* h) {
    if (!path || !path[0]) return VK_NULL_HANDLE;
    return imgui_set(viewtex_image(c, ctx, image_cache_get(path)), w, h);
}

VkDescriptorSet viewtex_imgui_tlimage(ViewTexCache* c, VkCtx* ctx, const TlImage* img, int* w, int* h) {
    return imgui_set(viewtex_image(c, ctx, img), w, h);
}

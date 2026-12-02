#include "render_view.h"

#include <string.h>

#define GLFW_INCLUDE_VULKAN
#include <GLFW/glfw3.h>

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include <cimgui.h>
#include <cimgui_impl.h>

static void destroy_image(VkCtx* ctx, RenderTexture* t) {
    if (t->set) ImGui_ImplVulkan_RemoveTexture(t->set);
    if (t->view) vkDestroyImageView(ctx->device, t->view, NULL);
    if (t->image) vkDestroyImage(ctx->device, t->image, NULL);
    if (t->memory) vkFreeMemory(ctx->device, t->memory, NULL);
    gpu_buffer_destroy(ctx, &t->staging);
    t->set = VK_NULL_HANDLE;
    t->view = VK_NULL_HANDLE;
    t->image = VK_NULL_HANDLE;
    t->memory = VK_NULL_HANDLE;
    t->width = t->height = 0;
    t->initialized = false;
}

static bool create_image(VkCtx* ctx, RenderTexture* t, uint32_t w, uint32_t h) {
    VkImageCreateInfo ii = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    ii.imageType = VK_IMAGE_TYPE_2D;
    ii.format = VK_FORMAT_R8G8B8A8_UNORM; // pixels are already sRGB-encoded, like the swapchain
    ii.extent = (VkExtent3D){ w, h, 1 };
    uint32_t big = w > h ? w : h, levels = 1;
    while (t->mipmaps && (big >> levels) > 0) levels++;
    t->levels = levels;
    ii.mipLevels = levels;
    ii.arrayLayers = 1;
    ii.samples = VK_SAMPLE_COUNT_1_BIT;
    ii.tiling = VK_IMAGE_TILING_OPTIMAL;
    ii.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(ctx->device, &ii, NULL, &t->image) != VK_SUCCESS) return false;
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(ctx->device, t->image, &req);
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = vkctx_find_memory(ctx, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (vkAllocateMemory(ctx->device, &ai, NULL, &t->memory) != VK_SUCCESS) return false;
    vk_check(vkBindImageMemory(ctx->device, t->image, t->memory, 0), "vkBindImageMemory(render)");

    VkImageViewCreateInfo vi = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    vi.image = t->image;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = ii.format;
    vi.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    vi.subresourceRange.levelCount = levels;
    vi.subresourceRange.layerCount = 1;
    if (vkCreateImageView(ctx->device, &vi, NULL, &t->view) != VK_SUCCESS) return false;
    if (!gpu_buffer_create(ctx, &t->staging, NULL, (VkDeviceSize)w * h * 4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT)) return false;
    t->set = ImGui_ImplVulkan_AddTexture(t->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    t->width = w;
    t->height = h;
    t->initialized = false;
    return t->set != VK_NULL_HANDLE;
}

static void barrier(VkCommandBuffer cmd, VkImage image, VkImageLayout from, VkImageLayout to, VkAccessFlags src_access,
                    VkAccessFlags dst_access, VkPipelineStageFlags src_stage, VkPipelineStageFlags dst_stage) {
    VkImageMemoryBarrier b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
    b.oldLayout = from;
    b.newLayout = to;
    b.srcAccessMask = src_access;
    b.dstAccessMask = dst_access;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    b.subresourceRange.levelCount = VK_REMAINING_MIP_LEVELS; // every level
    b.subresourceRange.layerCount = 1;
    vkCmdPipelineBarrier(cmd, src_stage, dst_stage, 0, 0, NULL, 0, NULL, 1, &b);
}


// One mip level's layout change (the render window's mip chain).
static void level_barrier(VkCommandBuffer cmd, VkImage image, uint32_t level, VkImageLayout from, VkImageLayout to,
                          VkAccessFlags src_access, VkAccessFlags dst_access) {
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
    b.subresourceRange.levelCount = 1;
    b.subresourceRange.layerCount = 1;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, to == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT : VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, NULL, 0, NULL, 1, &b);
}

bool render_texture_upload(VkCtx* ctx, RenderTexture* t, const uint8_t* rgba, uint32_t w, uint32_t h) {
    return render_texture_upload_region(ctx, t, rgba, w, h, w, h);
}

bool render_texture_upload_region(VkCtx* ctx, RenderTexture* t, const uint8_t* rgba, uint32_t w, uint32_t h,
                                  uint32_t tex_w, uint32_t tex_h) {
    if (w == 0 || h == 0 || w > tex_w || h > tex_h) return false;
    // Frames in flight may still sample the old contents: wait for them (not for the whole queue, which
    // also runs the path tracer's batches).
    vk_check(vkWaitForFences(ctx->device, TL_FRAMES_IN_FLIGHT, ctx->in_flight, VK_TRUE, UINT64_MAX),
             "vkWaitForFences(render)");
    if (t->width != tex_w || t->height != tex_h || !t->image) {
        vkQueueWaitIdle(ctx->queue);
        destroy_image(ctx, t);
        if (!create_image(ctx, t, tex_w, tex_h)) {
            destroy_image(ctx, t);
            return false;
        }
    }
    if (!t->cmd) {
        VkCommandBufferAllocateInfo ai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
        ai.commandPool = ctx->cmd_pool;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = 1;
        vk_check(vkAllocateCommandBuffers(ctx->device, &ai, &t->cmd), "vkAllocateCommandBuffers(render)");
        VkFenceCreateInfo fi = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
        vk_check(vkCreateFence(ctx->device, &fi, NULL, &t->fence), "vkCreateFence(render)");
    }

    void* mapped = NULL;
    vk_check(vkMapMemory(ctx->device, t->staging.memory, 0, (VkDeviceSize)w * h * 4, 0, &mapped), "vkMapMemory(render)");
    memcpy(mapped, rgba, (size_t)w * h * 4);
    vkUnmapMemory(ctx->device, t->staging.memory);

    vk_check(vkResetCommandBuffer(t->cmd, 0), "vkResetCommandBuffer(render)");
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vk_check(vkBeginCommandBuffer(t->cmd, &bi), "vkBeginCommandBuffer(render)");
    barrier(t->cmd, t->image, t->initialized ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, t->initialized ? VK_ACCESS_SHADER_READ_BIT : 0,
            VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT);
    VkBufferImageCopy region = { 0 };
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.layerCount = 1;
    region.imageExtent = (VkExtent3D){ w, h, 1 };
    vkCmdCopyBufferToImage(t->cmd, t->staging.buffer, t->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    if (t->levels > 1) { // the mip chain by halving blits: each level read from the one above
        int32_t mw = (int32_t)tex_w, mh = (int32_t)tex_h;
        for (uint32_t l = 1; l < t->levels; l++) {
            level_barrier(t->cmd, t->image, l - 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                          VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
            VkImageBlit b = { 0 };
            b.srcSubresource.aspectMask = b.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            b.srcSubresource.layerCount = b.dstSubresource.layerCount = 1;
            b.srcSubresource.mipLevel = l - 1;
            b.dstSubresource.mipLevel = l;
            b.srcOffsets[1] = (VkOffset3D){ mw, mh, 1 };
            mw = mw > 1 ? mw / 2 : 1;
            mh = mh > 1 ? mh / 2 : 1;
            b.dstOffsets[1] = (VkOffset3D){ mw, mh, 1 };
            vkCmdBlitImage(t->cmd, t->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, t->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                           &b, VK_FILTER_LINEAR);
            level_barrier(t->cmd, t->image, l - 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                          VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_SHADER_READ_BIT);
        }
        level_barrier(t->cmd, t->image, t->levels - 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                      VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
    } else {
        barrier(t->cmd, t->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    }
    vk_check(vkEndCommandBuffer(t->cmd), "vkEndCommandBuffer(render)");

    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
    si.commandBufferCount = 1;
    si.pCommandBuffers = &t->cmd;
    vk_check(vkResetFences(ctx->device, 1, &t->fence), "vkResetFences(render)");
    vk_check(vkQueueSubmit(ctx->queue, 1, &si, t->fence), "vkQueueSubmit(render)");
    vk_check(vkWaitForFences(ctx->device, 1, &t->fence, VK_TRUE, UINT64_MAX), "vkWaitForFences(render)");
    t->initialized = true;
    return true;
}

void render_texture_destroy(VkCtx* ctx, RenderTexture* t) {
    vkDeviceWaitIdle(ctx->device);
    destroy_image(ctx, t);
    if (t->fence) vkDestroyFence(ctx->device, t->fence, NULL);
    if (t->cmd) vkFreeCommandBuffers(ctx->device, ctx->cmd_pool, 1, &t->cmd);
    memset(t, 0, sizeof *t);
}

VkDescriptorSet render_view_texture_add(VkImageView view) {
    return view ? ImGui_ImplVulkan_AddTexture(view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) : VK_NULL_HANDLE;
}

void render_view_texture_remove(VkDescriptorSet set) {
    if (set) ImGui_ImplVulkan_RemoveTexture(set);
}

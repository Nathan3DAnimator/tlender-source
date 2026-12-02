// GPU texture showing the render result inside the UI (an ImGui image).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "vkctx.h"

typedef struct RenderTexture {
    VkImage image;
    VkDeviceMemory memory;
    VkImageView view;
    VkDescriptorSet set; // ImGui texture id
    uint32_t width, height;
    bool initialized;    // image already in SHADER_READ_ONLY layout
    bool mipmaps;        // set before the first upload: a full mip chain (the render window shrinks the image filtered)
    uint32_t levels;
    GpuBuffer staging;
    VkCommandBuffer cmd;
    VkFence fence;
} RenderTexture;

// Uploads RGBA8 pixels (recreating the texture when the size changes). Call outside frame recording.
bool render_texture_upload(VkCtx* ctx, RenderTexture* t, const uint8_t* rgba, uint32_t w, uint32_t h);
// Uploads w x h pixels into the top-left corner of a tex_w x tex_h texture (created at that size when needed),
// so an image that changes size every few frames reuses one texture.
bool render_texture_upload_region(VkCtx* ctx, RenderTexture* t, const uint8_t* rgba, uint32_t w, uint32_t h,
                                  uint32_t tex_w, uint32_t tex_h);
void render_texture_destroy(VkCtx* ctx, RenderTexture* t);
// An ImGui texture of an image another module renders (the Real-Time engine's display image, kept in
// SHADER_READ_ONLY_OPTIMAL), and its removal (no frame in flight may use it any more).
VkDescriptorSet render_view_texture_add(VkImageView view);
void render_view_texture_remove(VkDescriptorSet set);

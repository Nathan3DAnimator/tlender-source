// The camera's depth of field in the 3D view (renderer_internal.h): a view looking through a camera with depth of field
// (Material Preview, or Solid with its Depth of Field option, as Blender's EEVEE and Workbench) draws its scene before
// the main pass, into a target of the framebuffer's size with the main pass's formats (the same pipelines draw into
// it), and dof.comp blurs it at half resolution with the camera's circle of confusion (dof_view.h: the render's thin
// lens). The main pass then shows the result under the overlays, with the meshes' depth (like the Rendered image).
// With the window's MSAA (vkctx.c) the pass is the main one's multisampled twin: color and depth with the window's
// samples, the color resolved into the 1 sample image the compute reads, and dof_ms.comp (dof.comp with DOF_MS) reads the
// multisampled depth (its sample 0).
#include "renderer_internal.h"

#include <stdlib.h>
#include <string.h>

#include "dof_view.h"

static const uint32_t dof_comp_spv[] =
#include "dof.comp.inc"
    ;
static const uint32_t dof_ms_comp_spv[] =
#include "dof_ms.comp.inc"
    ;

#define DOF_TILE 16       // half resolution pixels per tile
#define DOF_MAX_RADIUS 32 // half resolution pixels (64 full pixels of radius)
#define DOF_SAMPLES 96    // per half resolution pixel at most
#define DOF_SETS (RENDERER_VIEW_SLOTS * (TL_FRAMES_IN_FLIGHT + 1))
#define DOF_GARBAGE 64

typedef struct DofImg {
    VkImage image;
    VkDeviceMemory memory;
    VkImageView view;
    uint32_t w, h;
} DofImg;

typedef struct DofSlot {
    DofImg out;                                   // the view's result (RGBA8, the view's size)
    VkDescriptorSet comp[TL_FRAMES_IN_FLIGHT];    // dof.comp's set for this view and frame
    VkDescriptorSet img[TL_FRAMES_IN_FLIGHT];     // image.frag's (a sampled image), per frame
    uint64_t frame;                               // ctx->frame_number it was made in (0: none)
    uint64_t used;
} DofSlot;

struct RendererDof {
    bool ok;
    VkRenderPass pass;
    VkSampleCountFlagBits samples;      // the main pass's (the pipelines drawing here take them)
    VkFramebuffer fb;
    DofImg color, depth;                // the scene of a view (the framebuffer's size): color 1 sample, depth `samples`
    DofImg msaa;                        // MSAA: the multisampled color drawn (resolved into color)
    DofImg half, blur, tiles, tiles2;   // half resolution (the framebuffer's half: any view fits)
    VkSampler nearest, linear;
    VkDescriptorSetLayout set_layout;
    VkPipelineLayout layout;
    VkPipeline pipe;
    VkDescriptorPool pool;
    DofSlot slots[RENDERER_VIEW_SLOTS];
    DofImg garbage[DOF_GARBAGE];
    uint64_t garbage_frame[DOF_GARBAGE];
    int garbage_count;
    VkFramebuffer fb_garbage[8];        // framebuffers of the targets the views outgrew (commands recorded may use them)
    uint64_t fb_garbage_frame[8];
    int fb_garbage_count;
    double ms;                          // the last view's CPU time to record it
};

typedef struct DofPush {
    int32_t a[4];
    int32_t b[4];
    float coc[4];
    float proj[4];
    float bokeh[4];
    float alloc[4];
} DofPush;

static bool img_create_ms(VkCtx* ctx, DofImg* img, uint32_t w, uint32_t h, VkFormat format, VkImageUsageFlags usage,
                          VkImageAspectFlags aspect, VkSampleCountFlagBits samples) {
    memset(img, 0, sizeof *img);
    VkImageCreateInfo ii = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    ii.imageType = VK_IMAGE_TYPE_2D;
    ii.format = format;
    ii.extent.width = w;
    ii.extent.height = h;
    ii.extent.depth = 1;
    ii.mipLevels = 1;
    ii.arrayLayers = 1;
    ii.samples = samples;
    ii.tiling = VK_IMAGE_TILING_OPTIMAL;
    ii.usage = usage;
    ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(ctx->device, &ii, NULL, &img->image) != VK_SUCCESS) return false;
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(ctx->device, img->image, &req);
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = vkctx_find_memory(ctx, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (vkAllocateMemory(ctx->device, &ai, NULL, &img->memory) != VK_SUCCESS) {
        vkDestroyImage(ctx->device, img->image, NULL);
        memset(img, 0, sizeof *img);
        return false;
    }
    vkBindImageMemory(ctx->device, img->image, img->memory, 0);
    VkImageViewCreateInfo vi = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    vi.image = img->image;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = format;
    vi.subresourceRange.aspectMask = aspect;
    vi.subresourceRange.levelCount = 1;
    vi.subresourceRange.layerCount = 1;
    if (vkCreateImageView(ctx->device, &vi, NULL, &img->view) != VK_SUCCESS) {
        vkDestroyImage(ctx->device, img->image, NULL);
        vkFreeMemory(ctx->device, img->memory, NULL);
        memset(img, 0, sizeof *img);
        return false;
    }
    img->w = w;
    img->h = h;
    return true;
}

static bool img_create(VkCtx* ctx, DofImg* img, uint32_t w, uint32_t h, VkFormat format, VkImageUsageFlags usage,
                       VkImageAspectFlags aspect) {
    return img_create_ms(ctx, img, w, h, format, usage, aspect, VK_SAMPLE_COUNT_1_BIT);
}

static void img_destroy_now(VkCtx* ctx, DofImg* img) {
    if (img->view) vkDestroyImageView(ctx->device, img->view, NULL);
    if (img->image) vkDestroyImage(ctx->device, img->image, NULL);
    if (img->memory) vkFreeMemory(ctx->device, img->memory, NULL);
    memset(img, 0, sizeof *img);
}

// An image frames in flight may still read: destroyed a few frames later (or now when the list is full: the device idle).
static void img_release(RendererDof* d, VkCtx* ctx, DofImg* img) {
    if (!img->image) return;
    if (d->garbage_count == DOF_GARBAGE) {
        vkDeviceWaitIdle(ctx->device);
        for (int i = 0; i < d->garbage_count; i++) img_destroy_now(ctx, &d->garbage[i]);
        d->garbage_count = 0;
    }
    d->garbage[d->garbage_count] = *img;
    d->garbage_frame[d->garbage_count++] = ctx->frame_number;
    memset(img, 0, sizeof *img);
}

static void collect_garbage(RendererDof* d, VkCtx* ctx) {
    int f = 0;
    for (int i = 0; i < d->fb_garbage_count; i++) {
        if (ctx->frame_number > d->fb_garbage_frame[i] + TL_FRAMES_IN_FLIGHT + 1) vkDestroyFramebuffer(ctx->device, d->fb_garbage[i], NULL);
        else {
            d->fb_garbage[f] = d->fb_garbage[i];
            d->fb_garbage_frame[f++] = d->fb_garbage_frame[i];
        }
    }
    d->fb_garbage_count = f;
    int k = 0;
    for (int i = 0; i < d->garbage_count; i++) {
        if (ctx->frame_number > d->garbage_frame[i] + TL_FRAMES_IN_FLIGHT + 1) img_destroy_now(ctx, &d->garbage[i]);
        else {
            d->garbage[k] = d->garbage[i];
            d->garbage_frame[k++] = d->garbage_frame[i];
        }
    }
    d->garbage_count = k;
}

static void barrier(VkCommandBuffer cmd, VkImage image, VkImageAspectFlags aspect, VkImageLayout from, VkImageLayout to,
                    VkAccessFlags sa, VkAccessFlags da, VkPipelineStageFlags ss, VkPipelineStageFlags ds) {
    VkImageMemoryBarrier b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
    b.oldLayout = from;
    b.newLayout = to;
    b.srcAccessMask = sa;
    b.dstAccessMask = da;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange.aspectMask = aspect;
    b.subresourceRange.levelCount = 1;
    b.subresourceRange.layerCount = 1;
    vkCmdPipelineBarrier(cmd, ss, ds, 0, 0, NULL, 0, NULL, 1, &b);
}

static void compute_barrier(VkCommandBuffer cmd) {
    VkMemoryBarrier m = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
    m.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    m.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &m, 0, NULL,
                         0, NULL);
}

static bool init(Renderer* r, VkCtx* ctx) {
    RendererDof* d = calloc(1, sizeof *d);
    if (!d) return false;
    r->dof = d;
    // The depth must be sampled: the main pass's format (render pass compatibility) has to allow it
    VkFormatProperties fp;
    vkGetPhysicalDeviceFormatProperties(ctx->gpu, ctx->depth_format, &fp);
    VkFormatProperties cp;
    vkGetPhysicalDeviceFormatProperties(ctx->gpu, ctx->color_format, &cp);
    if (!(fp.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) ||
        !(cp.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT))
        return false;
    // MSAA: the compute samples the multisampled depth (a GPU that cannot: no depth of field in the view)
    d->samples = ctx->samples;
    bool msaa = d->samples > VK_SAMPLE_COUNT_1_BIT;
    if (msaa) {
        VkPhysicalDeviceProperties props;
        vkGetPhysicalDeviceProperties(ctx->gpu, &props);
        if (!(props.limits.sampledImageDepthSampleCounts & (VkSampleCountFlags)d->samples)) return false;
    }
    // The render pass: the main pass's twin (vkctx.c: the same attachments, samples, resolve and dependency, so its
    // pipelines draw here; Vulkan's compatibility counts the dependencies too). The layouts start and end as the subpass
    // uses them: rnd_dof_view's barriers move them from and to the compute's reads (not the dependencies)
    VkAttachmentDescription att[3];
    memset(att, 0, sizeof att);
    att[0].format = ctx->color_format;
    att[0].samples = d->samples;
    att[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    att[0].storeOp = msaa ? VK_ATTACHMENT_STORE_OP_DONT_CARE : VK_ATTACHMENT_STORE_OP_STORE;
    att[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    att[0].initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    att[0].finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    att[1] = att[0];
    att[1].format = ctx->depth_format;
    att[1].storeOp = VK_ATTACHMENT_STORE_OP_STORE; // the compute reads it
    att[1].initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    att[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    att[2] = att[0]; // MSAA: the resolve, the color the compute reads
    att[2].samples = VK_SAMPLE_COUNT_1_BIT;
    att[2].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att[2].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkAttachmentReference cref = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkAttachmentReference dref = { 1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };
    VkAttachmentReference rref = { 2, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sub = { 0 };
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = 1;
    sub.pColorAttachments = &cref;
    sub.pResolveAttachments = msaa ? &rref : NULL;
    sub.pDepthStencilAttachment = &dref;
    VkSubpassDependency dep = { 0 }; // the main pass's (vkctx.c create_render_pass)
    dep.srcSubpass = VK_SUBPASS_EXTERNAL;
    dep.dstSubpass = 0;
    dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    dep.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    dep.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    VkRenderPassCreateInfo rp = { VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
    rp.attachmentCount = msaa ? 3 : 2;
    rp.pAttachments = att;
    rp.subpassCount = 1;
    rp.pSubpasses = &sub;
    rp.dependencyCount = 1;
    rp.pDependencies = &dep;
    if (vkCreateRenderPass(ctx->device, &rp, NULL, &d->pass) != VK_SUCCESS) return false;
    VkSamplerCreateInfo si = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
    si.magFilter = si.minFilter = VK_FILTER_NEAREST;
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (vkCreateSampler(ctx->device, &si, NULL, &d->nearest) != VK_SUCCESS) return false;
    si.magFilter = si.minFilter = VK_FILTER_LINEAR;
    if (vkCreateSampler(ctx->device, &si, NULL, &d->linear) != VK_SUCCESS) return false;
    // dof.comp's set: 0 color, 1 depth, 2 half (storage), 3 half (sampled), 4 tiles, 5 tiles2, 6 blur, 7 blur (sampled), 8 out
    static const VkDescriptorType types[9] = {
        VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
        VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,          VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
        VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,          VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
    };
    VkDescriptorSetLayoutBinding b[9];
    memset(b, 0, sizeof b);
    for (int i = 0; i < 9; i++) {
        b[i].binding = (uint32_t)i;
        b[i].descriptorType = types[i];
        b[i].descriptorCount = 1;
        b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    VkDescriptorSetLayoutCreateInfo li = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    li.bindingCount = 9;
    li.pBindings = b;
    if (vkCreateDescriptorSetLayout(ctx->device, &li, NULL, &d->set_layout) != VK_SUCCESS) return false;
    VkPushConstantRange range = { VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(DofPush) };
    VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    pli.setLayoutCount = 1;
    pli.pSetLayouts = &d->set_layout;
    pli.pushConstantRangeCount = 1;
    pli.pPushConstantRanges = &range;
    if (vkCreatePipelineLayout(ctx->device, &pli, NULL, &d->layout) != VK_SUCCESS) return false;
    VkShaderModule mod = msaa ? rnd_make_module(ctx->device, dof_ms_comp_spv, sizeof dof_ms_comp_spv)
                              : rnd_make_module(ctx->device, dof_comp_spv, sizeof dof_comp_spv);
    VkComputePipelineCreateInfo ci = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
    ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    ci.stage.module = mod;
    ci.stage.pName = "main";
    ci.layout = d->layout;
    VkResult res = vkCreateComputePipelines(ctx->device, VK_NULL_HANDLE, 1, &ci, NULL, &d->pipe);
    vkDestroyShaderModule(ctx->device, mod, NULL);
    if (res != VK_SUCCESS) return false;
    VkDescriptorPoolSize ps[3] = { { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4 * DOF_SETS },
                                   { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 5 * DOF_SETS },
                                   { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, DOF_SETS } };
    VkDescriptorPoolCreateInfo pci = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    pci.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    pci.maxSets = DOF_SETS;
    pci.poolSizeCount = 3;
    pci.pPoolSizes = ps;
    if (vkCreateDescriptorPool(ctx->device, &pci, NULL, &d->pool) != VK_SUCCESS) return false;
    d->ok = true;
    return true;
}

static void slot_free(RendererDof* d, VkCtx* ctx, DofSlot* sl) {
    img_release(d, ctx, &sl->out);
    // the sets: freed with the device idle only at shutdown; here they stay allocated for the slot's next use
    sl->frame = 0;
}

void rnd_dof_shutdown(Renderer* r, VkCtx* ctx) {
    RendererDof* d = r->dof;
    if (!d) return;
    for (int i = 0; i < RENDERER_VIEW_SLOTS; i++) img_destroy_now(ctx, &d->slots[i].out);
    for (int i = 0; i < d->garbage_count; i++) img_destroy_now(ctx, &d->garbage[i]);
    for (int i = 0; i < d->fb_garbage_count; i++) vkDestroyFramebuffer(ctx->device, d->fb_garbage[i], NULL);
    if (d->fb) vkDestroyFramebuffer(ctx->device, d->fb, NULL);
    img_destroy_now(ctx, &d->color);
    img_destroy_now(ctx, &d->depth);
    img_destroy_now(ctx, &d->msaa);
    img_destroy_now(ctx, &d->half);
    img_destroy_now(ctx, &d->blur);
    img_destroy_now(ctx, &d->tiles);
    img_destroy_now(ctx, &d->tiles2);
    if (d->pool) vkDestroyDescriptorPool(ctx->device, d->pool, NULL);
    if (d->pipe) vkDestroyPipeline(ctx->device, d->pipe, NULL);
    if (d->layout) vkDestroyPipelineLayout(ctx->device, d->layout, NULL);
    if (d->set_layout) vkDestroyDescriptorSetLayout(ctx->device, d->set_layout, NULL);
    if (d->nearest) vkDestroySampler(ctx->device, d->nearest, NULL);
    if (d->linear) vkDestroySampler(ctx->device, d->linear, NULL);
    if (d->pass) vkDestroyRenderPass(ctx->device, d->pass, NULL);
    free(d);
    r->dof = NULL;
}

// The shared targets, at least the framebuffer's size. They only grow: a smaller target drawn in the same frame (the
// playblast's, the MCP's capture, the virtual camera's monitor on the phone, 15 times a second) uses them as they are
// (the shader reads by pixel, the half resolution ones by their allocated size). When they grow, the old ones and their
// framebuffer go to the garbage: the commands of this frame already recorded still use them (destroying the
// framebuffer then lost the device: the phone's monitor of a camera with depth of field).
static bool ensure_targets(RendererDof* d, VkCtx* ctx, VkCommandBuffer cmd) {
    uint32_t w = ctx->extent.width, h = ctx->extent.height;
    if (d->color.image && d->color.w >= w && d->color.h >= h) return true;
    if (d->color.image) { // grow over both sizes
        if (d->color.w > w) w = d->color.w;
        if (d->color.h > h) h = d->color.h;
    }
    if (d->fb) {
        if (d->fb_garbage_count == 8) { // full (never in practice): wait for the GPU
            vkDeviceWaitIdle(ctx->device);
            for (int i = 0; i < d->fb_garbage_count; i++) vkDestroyFramebuffer(ctx->device, d->fb_garbage[i], NULL);
            d->fb_garbage_count = 0;
        }
        d->fb_garbage[d->fb_garbage_count] = d->fb;
        d->fb_garbage_frame[d->fb_garbage_count++] = ctx->frame_number;
        d->fb = VK_NULL_HANDLE;
    }
    DofImg* all[7] = { &d->color, &d->depth, &d->msaa, &d->half, &d->blur, &d->tiles, &d->tiles2 };
    for (int i = 0; i < 7; i++) img_release(d, ctx, all[i]);
    bool msaa = d->samples > VK_SAMPLE_COUNT_1_BIT;
    uint32_t hw = (w + 1) / 2, hh = (h + 1) / 2, tw = (hw + DOF_TILE - 1) / DOF_TILE, th = (hh + DOF_TILE - 1) / DOF_TILE;
    VkImageUsageFlags st = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    if (!img_create(ctx, &d->color, w, h, ctx->color_format, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                    VK_IMAGE_ASPECT_COLOR_BIT) ||
        !img_create_ms(ctx, &d->depth, w, h, ctx->depth_format,
                       VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_DEPTH_BIT,
                       d->samples) ||
        (msaa && !img_create_ms(ctx, &d->msaa, w, h, ctx->color_format,
                                VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT,
                                VK_IMAGE_ASPECT_COLOR_BIT, d->samples)) ||
        !img_create(ctx, &d->half, hw, hh, VK_FORMAT_R16G16B16A16_SFLOAT, st, VK_IMAGE_ASPECT_COLOR_BIT) ||
        !img_create(ctx, &d->blur, hw, hh, VK_FORMAT_R16G16B16A16_SFLOAT, st, VK_IMAGE_ASPECT_COLOR_BIT) ||
        !img_create(ctx, &d->tiles, tw, th, VK_FORMAT_R16G16_SFLOAT, st, VK_IMAGE_ASPECT_COLOR_BIT) ||
        !img_create(ctx, &d->tiles2, tw, th, VK_FORMAT_R16G16_SFLOAT, st, VK_IMAGE_ASPECT_COLOR_BIT)) {
        for (int i = 0; i < 7; i++) img_release(d, ctx, all[i]);
        return false;
    }
    // the pass's attachments: 0 the color drawn, 1 the depth, 2 (MSAA) the resolve
    VkImageView views[3] = { msaa ? d->msaa.view : d->color.view, d->depth.view, d->color.view };
    VkFramebufferCreateInfo fi = { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
    fi.renderPass = d->pass;
    fi.attachmentCount = msaa ? 3 : 2;
    fi.pAttachments = views;
    fi.width = w;
    fi.height = h;
    fi.layers = 1;
    if (vkCreateFramebuffer(ctx->device, &fi, NULL, &d->fb) != VK_SUCCESS) {
        d->fb = VK_NULL_HANDLE;
        return false;
    }
    // the half resolution images stay in GENERAL (storage and sampled)
    DofImg* gen[4] = { &d->half, &d->blur, &d->tiles, &d->tiles2 };
    for (int i = 0; i < 4; i++)
        barrier(cmd, gen[i]->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, 0,
                VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
    for (int i = 0; i < RENDERER_VIEW_SLOTS; i++) d->slots[i].frame = 0;
    return true;
}

static bool ensure_slot(Renderer* r, RendererDof* d, VkCtx* ctx, DofSlot* sl, uint32_t w, uint32_t h) {
    if (sl->out.image && (sl->out.w != w || sl->out.h != h)) img_release(d, ctx, &sl->out);
    if (!sl->out.image &&
        !img_create(ctx, &sl->out, w, h, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                    VK_IMAGE_ASPECT_COLOR_BIT))
        return false;
    VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
    ai.descriptorPool = d->pool;
    ai.descriptorSetCount = 1;
    for (int f = 0; f < TL_FRAMES_IN_FLIGHT; f++)
        if (!sl->comp[f]) {
            ai.pSetLayouts = &d->set_layout;
            if (vkAllocateDescriptorSets(ctx->device, &ai, &sl->comp[f]) != VK_SUCCESS) return false;
        }
    VkDescriptorSetLayout il = rnd_image_set_layout(r);
    for (int f = 0; f < TL_FRAMES_IN_FLIGHT; f++)
        if (!sl->img[f]) {
            if (!il) return false;
            ai.pSetLayouts = &il;
            if (vkAllocateDescriptorSets(ctx->device, &ai, &sl->img[f]) != VK_SUCCESS) return false;
        }
    return true;
}

void rnd_dof_view(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, Scene* s, const View3D* v, int slot, const EditOverlay* edit) {
    if (slot < 0 || slot >= RENDERER_VIEW_SLOTS) return;
    int px, py, pw, ph;
    renderer_view_pixels(v, &px, &py, &pw, &ph);
    DofViewParams dp;
    if (pw < 8 || ph < 8 || !dof_view_params(s, v, pw, &dp)) {
        if (r->dof) r->dof->slots[slot].frame = 0;
        return;
    }
    // the view inside the framebuffer (a floating window's view can reach past it: no depth of field then)
    if (px < 0 || py < 0 || px + pw > (int)ctx->extent.width || py + ph > (int)ctx->extent.height) return;
    if (!r->dof && !init(r, ctx)) return;
    RendererDof* d = r->dof;
    // the pass must match the main one's samples (an MSAA pass drawn by 1 sample pipelines, or the reverse, lost the
    // device on an RTX 3060 with MSAA 4x): the window's samples change only with the device, remade with the renderer
    if (!d->ok || d->samples != ctx->samples) return;
    double t0 = tl_time_seconds();
    collect_garbage(d, ctx);
    DofSlot* sl = &d->slots[slot];
    sl->frame = 0;
    if (!ensure_targets(d, ctx, cmd) || !ensure_slot(r, d, ctx, sl, (uint32_t)pw, (uint32_t)ph)) return;

    // 1. The view's scene, as the main pass would draw it, at the same place in a framebuffer of its size
    VkClearValue clear[2];
    memset(clear, 0, sizeof clear);
    clear[0].color.float32[0] = ctx->clear_color[0];
    clear[0].color.float32[1] = ctx->clear_color[1];
    clear[0].color.float32[2] = ctx->clear_color[2];
    clear[0].color.float32[3] = 1.0f;
    clear[1].depthStencil.depth = 1.0f;
    VkRenderPassBeginInfo bi = { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
    bi.renderPass = d->pass;
    bi.framebuffer = d->fb;
    bi.renderArea.offset.x = px;
    bi.renderArea.offset.y = py;
    bi.renderArea.extent.width = (uint32_t)pw;
    bi.renderArea.extent.height = (uint32_t)ph;
    bi.clearValueCount = 2;
    bi.pClearValues = clear;
    // the targets from the compute's reads (an earlier view's, this frame or the last) to the pass's layouts (their
    // contents cleared); the pass has the main one's dependency only (render pass compatibility), so the barriers here
    const VkPipelineStageFlags att_stages = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                                            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    bool msaa = d->samples > VK_SAMPLE_COUNT_1_BIT;
    barrier(cmd, d->color.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, 0,
            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, att_stages);
    if (msaa)
        barrier(cmd, d->msaa.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, att_stages);
    barrier(cmd, d->depth.image, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
            VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, 0,
            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, att_stages);
    vkCmdBeginRenderPass(cmd, &bi, VK_SUBPASS_CONTENTS_INLINE);
    rnd_draw_view_scene(r, ctx, cmd, s, v, edit, slot);
    vkCmdEndRenderPass(cmd);
    // the color (MSAA: resolved, at the color attachment output stage) and the depth, to the compute's reads
    barrier(cmd, d->color.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
    barrier(cmd, d->depth.image, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
            VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
            VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);

    // 2. The blur
    VkDescriptorImageInfo info[9] = {
        { d->nearest, d->color.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { d->nearest, d->depth.view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL },
        { VK_NULL_HANDLE, d->half.view, VK_IMAGE_LAYOUT_GENERAL },
        { d->linear, d->half.view, VK_IMAGE_LAYOUT_GENERAL },
        { VK_NULL_HANDLE, d->tiles.view, VK_IMAGE_LAYOUT_GENERAL },
        { VK_NULL_HANDLE, d->tiles2.view, VK_IMAGE_LAYOUT_GENERAL },
        { VK_NULL_HANDLE, d->blur.view, VK_IMAGE_LAYOUT_GENERAL },
        { d->linear, d->blur.view, VK_IMAGE_LAYOUT_GENERAL },
        { VK_NULL_HANDLE, sl->out.view, VK_IMAGE_LAYOUT_GENERAL },
    };
    VkWriteDescriptorSet w[10];
    memset(w, 0, sizeof w);
    static const VkDescriptorType types[9] = {
        VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
        VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,          VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
        VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,          VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
    };
    VkDescriptorSet set = sl->comp[ctx->frame];
    for (int i = 0; i < 9; i++) {
        w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[i].dstSet = set;
        w[i].dstBinding = (uint32_t)i;
        w[i].descriptorCount = 1;
        w[i].descriptorType = types[i];
        w[i].pImageInfo = &info[i];
    }
    VkDescriptorImageInfo out_info = { VK_NULL_HANDLE, sl->out.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    w[9].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w[9].dstSet = sl->img[ctx->frame];
    w[9].descriptorCount = 1;
    w[9].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    w[9].pImageInfo = &out_info;
    // this frame's sets (their last use, by this frame index, is done: vkctx_begin_frame waited for it)
    vkUpdateDescriptorSets(ctx->device, 10, w, 0, NULL);
    // the earlier frames' main passes may still read the image (submission order: after their fragment shaders)
    barrier(cmd, sl->out.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, 0,
            VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, d->pipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, d->layout, 0, 1, &set, 0, NULL);
    int hw = (pw + 1) / 2, hh = (ph + 1) / 2, tw = (hw + DOF_TILE - 1) / DOF_TILE, th = (hh + DOF_TILE - 1) / DOF_TILE;
    // the largest radius any pixel can have, for the tile dilation
    float maxr = DOF_MAX_RADIUS;
    DofPush p;
    memset(&p, 0, sizeof p);
    p.a[1] = px, p.a[2] = py, p.a[3] = DOF_TILE;
    p.b[0] = pw, p.b[1] = ph, p.b[2] = hw, p.b[3] = hh;
    p.coc[0] = dp.coc0, p.coc[1] = dp.coc_d, p.coc[2] = dp.coc_inv, p.coc[3] = maxr;
    p.proj[0] = v->proj.m[10], p.proj[1] = v->proj.m[14], p.proj[2] = v->ortho ? 1.0f : 0.0f;
    p.proj[3] = (float)((int)(maxr + DOF_TILE - 1) / DOF_TILE);
    p.bokeh[0] = (float)dp.blades, p.bokeh[1] = dp.rotation, p.bokeh[2] = 1.0f / dp.ratio, p.bokeh[3] = DOF_SAMPLES;
    p.alloc[0] = (float)d->half.w, p.alloc[1] = (float)d->half.h;
    struct { int step; uint32_t gx, gy; } steps[5] = {
        { 0, (uint32_t)(hw + 7) / 8, (uint32_t)(hh + 7) / 8 }, { 1, (uint32_t)(tw + 7) / 8, (uint32_t)(th + 7) / 8 },
        { 2, (uint32_t)(tw + 7) / 8, (uint32_t)(th + 7) / 8 }, { 3, (uint32_t)(hw + 7) / 8, (uint32_t)(hh + 7) / 8 },
        { 4, (uint32_t)(pw + 7) / 8, (uint32_t)(ph + 7) / 8 },
    };
    for (int i = 0; i < 5; i++) {
        p.a[0] = steps[i].step;
        vkCmdPushConstants(cmd, d->layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof p, &p);
        vkCmdDispatch(cmd, steps[i].gx, steps[i].gy, 1);
        if (i < 4) compute_barrier(cmd);
    }
    barrier(cmd, sl->out.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    sl->frame = ctx->frame_number;
    sl->used = ctx->frame_number;
    d->ms = (tl_time_seconds() - t0) * 1000.0;
}

bool rnd_dof_image(Renderer* r, VkCtx* ctx, int slot, ViewImage* out) {
    RendererDof* d = r->dof;
    if (!d || slot < 0 || slot >= RENDERER_VIEW_SLOTS) return false;
    DofSlot* sl = &d->slots[slot];
    if (!sl->frame || sl->frame != ctx->frame_number || !sl->img[ctx->frame]) return false;
    out->set = sl->img[ctx->frame];
    out->u = out->v = 1.0f;
    return true;
}

int renderer_dof_views(const Renderer* r, uint64_t since) {
    const RendererDof* d = r->dof;
    int n = 0;
    for (int i = 0; d && i < RENDERER_VIEW_SLOTS; i++) n += d->slots[i].used && d->slots[i].used >= since;
    return n;
}

void rnd_dof_collect(Renderer* r, VkCtx* ctx) {
    RendererDof* d = r->dof;
    if (!d) return;
    collect_garbage(d, ctx);
    for (int i = 0; i < RENDERER_VIEW_SLOTS; i++) // a view without depth of field for a while gives its image back
        if (d->slots[i].out.image && ctx->frame_number > d->slots[i].used + 240) slot_free(d, ctx, &d->slots[i]);
}

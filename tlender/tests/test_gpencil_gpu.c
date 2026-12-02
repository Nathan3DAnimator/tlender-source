// Grease Pencil's viewport (renderer_gpencil.c) drawn offscreen, with the renderer's three helpers it uses written here
// (the tests don't link renderer.c). Included by test_gpencil.c. With VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation
// every validation error counts as a failure.
#include "gpencil_gpu.h"
#include "gpencil_internal.h"
#include "gpencil_render.h"
#include "render.h"
#include "renderer_internal.h"
#include "vkctx.h"

#define GPT_W 320
#define GPT_H 240
#define GPT_GARBAGE 4096

static struct {
    VkInstance instance;
    VkDebugUtilsMessengerEXT messenger;
    VkCtx ctx;
    VkRenderPass pass;
    VkImage color, depth;
    VkDeviceMemory color_mem, depth_mem;
    VkImageView color_view, depth_view;
    VkFramebuffer fb;
    VkCommandPool pool;
    VkCommandBuffer cmd[TL_FRAMES_IN_FLIGHT];
    VkFence fence[TL_FRAMES_IN_FLIGHT];
    GpuBuffer readback;
    struct {
        GpuBuffer b;
        uint64_t frame;
    } garbage[GPT_GARBAGE];
    int garbage_count;
    bool fail_upload;          // the next uploads fail (a viewport out of memory)
    bool direct;               // frames without the layer pass: the Onda 1 path (gp_view_draw)
    int overlay;               // the object whose selection is drawn over each view, -1 none
    float clear_depth;         // the "scene": the main pass's depth
    VkCommandBuffer recording; // rnd_upload_data records its copies here
    int errors;
    // a persistent staging per frame in flight, as the app's upload ring (for the timed frames; else a buffer per upload)
    GpuBuffer ring[TL_FRAMES_IN_FLIGHT];
    uint8_t* ring_map[TL_FRAMES_IN_FLIGHT];
    uint64_t ring_at, ring_frame;
} G;
#define GPT_RING_BYTES ((uint64_t)128 << 20)

VkPipelineCache rnd_pipeline_cache(void) { return VK_NULL_HANDLE; }

void rnd_defer_destroy(Renderer* r, VkCtx* ctx, GpuBuffer* b) {
    (void)r;
    if (!b->buffer && !b->memory) return;
    if (G.garbage_count < GPT_GARBAGE) {
        G.garbage[G.garbage_count].b = *b;
        G.garbage[G.garbage_count++].frame = ctx->frame_number;
    }
    memset(b, 0, sizeof *b);
}

bool rnd_upload_data(Renderer* r, VkCtx* ctx, VkBuffer dst, VkDeviceSize dst_off, const void* data, VkDeviceSize size) {
    GpuBuffer staging;
    if (G.fail_upload) return false;
    if (G.ring_map[0]) {
        if (G.ring_frame != ctx->frame_number) G.ring_frame = ctx->frame_number, G.ring_at = 0;
        if (size <= GPT_RING_BYTES - G.ring_at) {
            int f = ctx->frame;
            memcpy(G.ring_map[f] + G.ring_at, data, (size_t)size);
            VkBufferCopy from = { G.ring_at, dst_off, size };
            vkCmdCopyBuffer(G.recording, G.ring[f].buffer, dst, 1, &from);
            G.ring_at += (size + 15) & ~(uint64_t)15;
            return true;
        }
    }
    if (!gpu_buffer_create(ctx, &staging, data, size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT)) return false;
    VkBufferCopy region = { 0, dst_off, size };
    vkCmdCopyBuffer(G.recording, staging.buffer, dst, 1, &region);
    rnd_defer_destroy(r, ctx, &staging);
    return true;
}

static void gpt_collect(bool all) {
    int keep = 0;
    for (int i = 0; i < G.garbage_count; i++) {
        if (all || G.ctx.frame_number >= G.garbage[i].frame + TL_FRAMES_IN_FLIGHT) gpu_buffer_destroy(&G.ctx, &G.garbage[i].b);
        else G.garbage[keep++] = G.garbage[i];
    }
    G.garbage_count = keep;
}

static VKAPI_ATTR VkBool32 VKAPI_CALL gpt_debug(VkDebugUtilsMessageSeverityFlagBitsEXT sev,
                                                VkDebugUtilsMessageTypeFlagsEXT type,
                                                const VkDebugUtilsMessengerCallbackDataEXT* d, void* user) {
    (void)type, (void)user;
    if (sev >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) {
        G.errors++;
        printf("    validação: %.600s\n", d->pMessage);
    }
    return VK_FALSE;
}

static bool gpt_image(VkFormat format, VkImageUsageFlags usage, VkImageAspectFlags aspect, VkImage* img,
                      VkDeviceMemory* mem, VkImageView* view) {
    VkImageCreateInfo ci = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = format;
    ci.extent.width = GPT_W, ci.extent.height = GPT_H, ci.extent.depth = 1;
    ci.mipLevels = ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.usage = usage;
    if (vkCreateImage(G.ctx.device, &ci, NULL, img) != VK_SUCCESS) return false;
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(G.ctx.device, *img, &req);
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = vkctx_find_memory(&G.ctx, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (vkAllocateMemory(G.ctx.device, &ai, NULL, mem) != VK_SUCCESS) return false;
    vkBindImageMemory(G.ctx.device, *img, *mem, 0);
    VkImageViewCreateInfo vi = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    vi.image = *img;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = format;
    vi.subresourceRange.aspectMask = aspect;
    vi.subresourceRange.levelCount = vi.subresourceRange.layerCount = 1;
    return vkCreateImageView(G.ctx.device, &vi, NULL, view) == VK_SUCCESS;
}

// A device with a graphics queue and an offscreen color + depth pass; false when the machine has none
static bool gpt_gpu_init(void) {
    G.overlay = -1;
    memset(&G, 0, sizeof G);
    VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO };
    app.apiVersion = VK_API_VERSION_1_2;
    uint32_t next = 0;
    vkEnumerateInstanceExtensionProperties(NULL, &next, NULL);
    VkExtensionProperties ext[256];
    if (next > 256) next = 256;
    vkEnumerateInstanceExtensionProperties(NULL, &next, ext);
    const char* want[1] = { VK_EXT_DEBUG_UTILS_EXTENSION_NAME };
    bool debug = false;
    for (uint32_t i = 0; i < next; i++) debug |= strcmp(ext[i].extensionName, want[0]) == 0;
    VkInstanceCreateInfo ic = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
    ic.pApplicationInfo = &app;
    ic.enabledExtensionCount = debug ? 1 : 0;
    ic.ppEnabledExtensionNames = want;
    if (vkCreateInstance(&ic, NULL, &G.instance) != VK_SUCCESS) return false;
    if (debug) {
        PFN_vkCreateDebugUtilsMessengerEXT make =
            (PFN_vkCreateDebugUtilsMessengerEXT)vkGetInstanceProcAddr(G.instance, "vkCreateDebugUtilsMessengerEXT");
        VkDebugUtilsMessengerCreateInfoEXT mi = { VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT };
        mi.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        mi.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT;
        mi.pfnUserCallback = gpt_debug;
        if (make) make(G.instance, &mi, NULL, &G.messenger);
    }
    VkPhysicalDevice gpus[16];
    uint32_t n = 16;
    vkEnumeratePhysicalDevices(G.instance, &n, gpus);
    uint32_t family = UINT32_MAX;
    for (uint32_t g = 0; g < n; g++) {
        VkQueueFamilyProperties q[16];
        uint32_t nq = 16;
        vkGetPhysicalDeviceQueueFamilyProperties(gpus[g], &nq, q);
        VkPhysicalDeviceProperties p;
        vkGetPhysicalDeviceProperties(gpus[g], &p);
        for (uint32_t i = 0; i < nq; i++)
            if ((q[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) &&
                (family == UINT32_MAX || p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU)) {
                G.ctx.gpu = gpus[g];
                family = i;
                break;
            }
    }
    if (family == UINT32_MAX) return false;
    vkGetPhysicalDeviceProperties(G.ctx.gpu, &G.ctx.gpu_props);
    VkPhysicalDeviceFeatures has, on = { 0 };
    vkGetPhysicalDeviceFeatures(G.ctx.gpu, &has);
    on.independentBlend = has.independentBlend; // as vkctx.c
    G.ctx.gpu_features = on;
    G.ctx.depth_format = VK_FORMAT_D32_SFLOAT;
    G.clear_depth = 1.0f;
    float prio = 1.0f;
    VkDeviceQueueCreateInfo qc = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO };
    qc.queueFamilyIndex = family;
    qc.queueCount = 1;
    qc.pQueuePriorities = &prio;
    VkDeviceCreateInfo dc = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO };
    dc.queueCreateInfoCount = 1;
    dc.pQueueCreateInfos = &qc;
    dc.pEnabledFeatures = &on;
    if (vkCreateDevice(G.ctx.gpu, &dc, NULL, &G.ctx.device) != VK_SUCCESS) return false;
    G.ctx.queue_family = family;
    vkGetDeviceQueue(G.ctx.device, family, 0, &G.ctx.queue);
    G.ctx.extent.width = GPT_W, G.ctx.extent.height = GPT_H;

    VkAttachmentDescription att[2] = { 0 };
    att[0].format = VK_FORMAT_R8G8B8A8_UNORM;
    att[1].format = VK_FORMAT_D32_SFLOAT;
    for (int i = 0; i < 2; i++) {
        att[i].samples = VK_SAMPLE_COUNT_1_BIT;
        att[i].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        att[i].storeOp = i ? VK_ATTACHMENT_STORE_OP_DONT_CARE : VK_ATTACHMENT_STORE_OP_STORE;
        att[i].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        att[i].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    }
    att[0].finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    att[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    VkAttachmentReference cr = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkAttachmentReference dr = { 1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sub = { 0 };
    sub.colorAttachmentCount = 1;
    sub.pColorAttachments = &cr;
    sub.pDepthStencilAttachment = &dr;
    VkSubpassDependency deps[2] = {
        { VK_SUBPASS_EXTERNAL, 0,
          VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
          VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT,
          VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
          VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, 0 },
        { 0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
          VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, 0 }
    };
    VkRenderPassCreateInfo rc = { VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
    rc.attachmentCount = 2;
    rc.pAttachments = att;
    rc.subpassCount = 1;
    rc.pSubpasses = &sub;
    rc.dependencyCount = 2;
    rc.pDependencies = deps;
    if (vkCreateRenderPass(G.ctx.device, &rc, NULL, &G.pass) != VK_SUCCESS) return false;
    if (!gpt_image(VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                   VK_IMAGE_ASPECT_COLOR_BIT, &G.color, &G.color_mem, &G.color_view) ||
        !gpt_image(VK_FORMAT_D32_SFLOAT, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_IMAGE_ASPECT_DEPTH_BIT, &G.depth,
                   &G.depth_mem, &G.depth_view))
        return false;
    VkImageView views[2] = { G.color_view, G.depth_view };
    VkFramebufferCreateInfo fc = { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
    fc.renderPass = G.pass;
    fc.attachmentCount = 2;
    fc.pAttachments = views;
    fc.width = GPT_W, fc.height = GPT_H, fc.layers = 1;
    if (vkCreateFramebuffer(G.ctx.device, &fc, NULL, &G.fb) != VK_SUCCESS) return false;
    VkCommandPoolCreateInfo pc = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
    pc.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pc.queueFamilyIndex = family;
    if (vkCreateCommandPool(G.ctx.device, &pc, NULL, &G.pool) != VK_SUCCESS) return false;
    VkCommandBufferAllocateInfo ca = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
    ca.commandPool = G.pool;
    ca.commandBufferCount = TL_FRAMES_IN_FLIGHT;
    vkAllocateCommandBuffers(G.ctx.device, &ca, G.cmd);
    VkFenceCreateInfo fi = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, NULL, VK_FENCE_CREATE_SIGNALED_BIT };
    for (int i = 0; i < TL_FRAMES_IN_FLIGHT; i++) vkCreateFence(G.ctx.device, &fi, NULL, &G.fence[i]);
    return gpu_buffer_create(&G.ctx, &G.readback, NULL, GPT_W * GPT_H * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
}

static void gpt_gpu_shutdown(void) {
    if (G.ctx.device) {
        vkDeviceWaitIdle(G.ctx.device);
        gpt_collect(true);
        gpu_buffer_destroy(&G.ctx, &G.readback);
        for (int i = 0; i < TL_FRAMES_IN_FLIGHT; i++)
            if (G.fence[i]) vkDestroyFence(G.ctx.device, G.fence[i], NULL);
        if (G.pool) vkDestroyCommandPool(G.ctx.device, G.pool, NULL);
        if (G.fb) vkDestroyFramebuffer(G.ctx.device, G.fb, NULL);
        if (G.color_view) vkDestroyImageView(G.ctx.device, G.color_view, NULL);
        if (G.depth_view) vkDestroyImageView(G.ctx.device, G.depth_view, NULL);
        if (G.color) vkDestroyImage(G.ctx.device, G.color, NULL);
        if (G.depth) vkDestroyImage(G.ctx.device, G.depth, NULL);
        if (G.color_mem) vkFreeMemory(G.ctx.device, G.color_mem, NULL);
        if (G.depth_mem) vkFreeMemory(G.ctx.device, G.depth_mem, NULL);
        if (G.pass) vkDestroyRenderPass(G.ctx.device, G.pass, NULL);
        vkDestroyDevice(G.ctx.device, NULL);
    }
    if (G.messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT destroy =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(G.instance, "vkDestroyDebugUtilsMessengerEXT");
        if (destroy) destroy(G.instance, G.messenger, NULL);
    }
    if (G.instance) vkDestroyInstance(G.instance, NULL);
    G.instance = VK_NULL_HANDLE;
    G.ctx.device = VK_NULL_HANDLE;
}

// One frame as the app runs it: wait the slot's fence, collect, prepare, the barrier of renderer_prepare's upload_flush,
// each view's layer pass (area slot = its index; a NULL view is a closed one), the main pass over gray (0.5) with each
// view's composite, submit. out (may be NULL, GPT_W x GPT_H x 4): the pixels, read back (waits).
static void gpt_frame_views(GpView* gv, Scene* s, const View3D* const* views, int count, const GpLiveStroke* live,
                            bool onion, uint8_t* out) {
    VkCtx* ctx = &G.ctx;
    uint32_t f = ctx->frame;
    vkWaitForFences(ctx->device, 1, &G.fence[f], VK_TRUE, UINT64_MAX);
    vkResetFences(ctx->device, 1, &G.fence[f]);
    gpt_collect(false);
    VkCommandBuffer cmd = G.cmd[f];
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    vkBeginCommandBuffer(cmd, &bi);
    G.recording = cmd;
    gp_view_prepare(gv, NULL, ctx, cmd, s, live, onion);
    VkMemoryBarrier post = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, NULL, VK_ACCESS_TRANSFER_WRITE_BIT,
                             VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT | VK_ACCESS_SHADER_READ_BIT };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
                             VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         0, 1, &post, 0, NULL, 0, NULL);
    for (int i = 0; i < count && !G.direct; i++)
        if (views[i]) gp_view_prepass(gv, NULL, ctx, cmd, s, views[i], i, live, onion);
    VkClearValue clears[2];
    memset(clears, 0, sizeof clears);
    for (int i = 0; i < 3; i++) clears[0].color.float32[i] = 128.0f / 255.0f;
    clears[0].color.float32[3] = 1.0f;
    clears[1].depthStencil.depth = G.clear_depth;
    VkRenderPassBeginInfo rp = { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
    rp.renderPass = G.pass;
    rp.framebuffer = G.fb;
    rp.renderArea.extent = ctx->extent;
    rp.clearValueCount = 2;
    rp.pClearValues = clears;
    vkCmdBeginRenderPass(cmd, &rp, VK_SUBPASS_CONTENTS_INLINE);
    for (int i = 0; i < count; i++) {
        const View3D* v = views[i];
        if (!v) continue;
        int px, py, pw, ph;
        renderer_view_pixels(v, &px, &py, &pw, &ph);
        VkViewport vp = { (float)px, (float)py, (float)pw, (float)ph, 0, 1 };
        int sw = px + pw > GPT_W ? GPT_W - px : pw, sh = py + ph > GPT_H ? GPT_H - py : ph;
        VkRect2D sc = { { px, py }, { (uint32_t)sw, (uint32_t)sh } };
        vkCmdSetViewport(cmd, 0, 1, &vp);
        vkCmdSetScissor(cmd, 0, 1, &sc);
        if (G.direct) gp_view_draw(gv, NULL, ctx, cmd, s, v, onion);
        else gp_view_draw_slot(gv, NULL, ctx, cmd, s, v, i, onion);
        if (G.overlay >= 0) { // Edit Mode: the selected strokes' highlight, in green
            static const float green[4] = { 0.0f, 1.0f, 0.0f, 1.0f };
            gp_view_draw_selection(gv, NULL, ctx, cmd, s, v, G.overlay, green);
        }
    }
    vkCmdEndRenderPass(cmd);
    if (out) {
        VkBufferImageCopy region = { 0 };
        region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        region.imageSubresource.layerCount = 1;
        region.imageExtent.width = GPT_W, region.imageExtent.height = GPT_H, region.imageExtent.depth = 1;
        vkCmdCopyImageToBuffer(cmd, G.color, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, G.readback.buffer, 1, &region);
        VkMemoryBarrier host = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, NULL, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT };
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0, NULL, 0, NULL);
    }
    vkEndCommandBuffer(cmd);
    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    vkQueueSubmit(ctx->queue, 1, &si, G.fence[f]);
    if (out) {
        vkWaitForFences(ctx->device, 1, &G.fence[f], VK_TRUE, UINT64_MAX);
        void* mapped = NULL;
        vkMapMemory(ctx->device, G.readback.memory, 0, VK_WHOLE_SIZE, 0, &mapped);
        memcpy(out, mapped, GPT_W * GPT_H * 4);
        vkUnmapMemory(ctx->device, G.readback.memory);
    }
    ctx->frame = (f + 1) % TL_FRAMES_IN_FLIGHT;
    ctx->frame_number++;
}

static void gpt_frame(GpView* gv, Scene* s, const View3D* v, const GpLiveStroke* live, bool onion, uint8_t* out) {
    gpt_frame_views(gv, s, &v, 1, live, onion, out);
}

// The pixel of a world point in the test's view
static const uint8_t* gpt_pixel(const uint8_t* img, const View3D* v, vec3 p) {
    float x = 0, y = 0;
    view3d_project(v, p, &x, &y);
    int ix = (int)x, iy = (int)y;
    ix = ix < 0 ? 0 : ix >= GPT_W ? GPT_W - 1 : ix;
    iy = iy < 0 ? 0 : iy >= GPT_H ? GPT_H - 1 : iy;
    return img + 4 * (iy * GPT_W + ix);
}

static void gpt_small_view(View3D* v) {
    gpt_front_view(v);
    view3d_set_rect(v, 0, 0, GPT_W, GPT_H, 1, 1);
    v->ortho = true;
    v->dist = 4.0f;
    view3d_update(v);
}

#define GPT_STROKE(k) ((uint32_t)(k) << GPGPU_STROKE_SHIFT) // in GpGpuPoint.flags: the stroke's index in its block

// The CPU side: what the buffers hold
static void test_gpencil_build(void) {
    static Scene s;
    scene_init_empty(&s);
    int o = scene_add_gpencil(&s, v3(0, 0, 0));
    GpData* g = object_gpencil(&s, &s.objects[o]);
    int k = gp_layer_frame_insert(&g->layers[0], 1, GP_KEY_KEYFRAME, NULL);
    gpt_line(g->layers[0].frames[k].drawing, 5, -1.0f, 0.5f, 0.0f, 0);
    s.frame_current = 1;
    GpBuild b;
    CHECK(gp_build_object(&s, o, 1, false, &b), "build");
    CHECK(b.pt_count == 5 && b.idx_count == 54 && b.range_count == 1 && b.ranges[0].index_count == 54 &&
              b.ranges[0].ghost_side == 0,
          "linha de 5 pontos: %u pontos, %u índices", b.pt_count, b.idx_count);
    CHECK(b.pts[0].flags == GPGPU_START && b.pts[4].flags == GPGPU_END && b.pts[3].flags == 0 && b.pts[1].color[3] == 1.0f &&
              b.pts[1].color[0] == 0.0f,
          "pontas e cor");
    static const uint32_t first12[12] = { 0, 1, 2, 1, 3, 2, 2, 3, 4, 3, 5, 4 }; // point 0's cap, then the segment 0 -> 1
    CHECK(!memcmp(b.idx, first12, sizeof first12), "junta e segmento");
    gp_build_free(&b);
    // the "Black" material shows no fill: the ear clipping never runs (before: every drawing built was filled)
    const GpDrawing* shown = g->layers[0].frames[0].drawing;
    bool none = true;
    for (int j = 0; j < shown->block_count; j++)
        for (int t = 0; t < shown->blocks[j]->stroke_count; t++)
            none = none && (!shown->blocks[j]->fill_state || shown->blocks[j]->fill_state[t] == GP_FILL_NONE);
    CHECK(none, "traço sem preenchimento não é preenchido");

    // a dot, a closed stroke and a fill
    GpDrawing* d = g->layers[0].frames[0].drawing;
    GpPoint dot = { { 0, 0, 1 }, 0.1f, 0.5f };
    gp_drawing_add_stroke(d, &dot, 1, 0, false);
    GpPoint tri[3] = { { { 0, 0, -1 }, 0.05f, 1 }, { { 1, 0, -1 }, 0.05f, 1 }, { { 0.5f, 0, -0.4f }, 0.05f, 1 } };
    float red[4] = { 1, 0, 0, 1 }, green[4] = { 0, 1, 0, 0.5f };
    int m = scene_add_gp_material(&s, "Cheio", red, green);
    s.objects[o].slot_count = 2;
    s.objects[o].mat_slots[1] = m;
    gp_drawing_add_stroke(d, tri, 3, 1, true);
    d->revision = gp_new_revision();
    CHECK(gp_build_object(&s, o, 1, false, &b), "build 2");
    CHECK(d->block_count == 1 && d->blocks[0]->fill_state && d->blocks[0]->fill_state[0] == GP_FILL_NONE &&
              d->blocks[0]->fill_state[2] == GP_FILL_MADE,
          "só o traço do material que preenche");
    CHECK(b.pt_count == 5 + 1 + 3 + 3, "ponto, preenchimento e linha fechada: %u pontos", b.pt_count);
    CHECK(b.idx_count == 54 + 6 + 3 + 36, "índices: %u", b.idx_count);
    CHECK(b.pts[5].flags == (GPT_STROKE(1) | GPGPU_START | GPGPU_END) && b.pts[5].color[3] == 0.5f, "ponto");
    CHECK(b.pts[6].flags == (GPT_STROKE(2) | GPGPU_FILL) && b.pts[6].color[1] == 1.0f && b.pts[6].color[3] == 0.5f && b.pts[6].radius == 0,
          "preenchimento antes da linha");
    CHECK(b.idx[60] % 4 == 0 && b.idx[60] / 4 >= 6 && b.idx[60] / 4 < 9, "triângulo do preenchimento");
    CHECK(b.pts[9].flags == (GPT_STROKE(2) | GPGPU_CYCLIC) && b.pts[9].other == 11 && b.pts[11].other == 9 &&
              b.pts[10].flags == GPT_STROKE(2), // the fill and the line of a stroke share its index
          "fechada");
    for (uint32_t i = 0; i < b.idx_count; i++)
        if (b.idx[i] / 4 >= b.pt_count) {
            CHECK(false, "índice fora: %u", b.idx[i]);
            break;
        }
    uint64_t key = b.key;
    gp_build_free(&b);

    // the key: the same while nothing shown changes
    CHECK(gp_build_key(&s, o, 1, false) == key && gp_build_key(&s, o, 30, false) == key, "quadro segurado: mesma chave");
    s.materials[m].gp.fill_rgba[0] = 0.5f;
    CHECK(gp_build_key(&s, o, 1, false) != key, "material muda a chave");
    key = gp_build_key(&s, o, 1, false);
    gp_frame_drawing_mutable(&g->layers[0].frames[0]);
    CHECK(gp_build_key(&s, o, 1, false) != key, "desenho muda a chave");

    // a layer's opacity and tint go by push constant: not in the key, even with the UI's gp_settings_changed
    key = gp_build_key(&s, o, 1, false);
    g->layers[0].opacity = 0.3f, g->layers[0].tint[0] = 1.0f, g->layers[0].tint[3] = 0.5f;
    gp_settings_changed(g);
    CHECK(gp_build_key(&s, o, 1, false) == key, "opacidade e tinta fora da chave");
    g->layers[0].opacity = 1.0f, g->layers[0].tint[0] = 0.0f, g->layers[0].tint[3] = 0.0f;
    g->layers[0].hide = true;
    CHECK(gp_build_key(&s, o, 1, false) != key, "ocultar a camada muda a chave");
    g->layers[0].hide = false;

    // onion: the ghosts before the shown drawing, with their colors; none without them
    int k2 = gp_layer_frame_insert(&g->layers[0], 5, GP_KEY_KEYFRAME, NULL);
    gpt_line(g->layers[0].frames[k2].drawing, 3, 0, 1, 0.5f, 0);
    int k3 = gp_layer_frame_insert(&g->layers[0], 9, GP_KEY_KEYFRAME, NULL);
    gpt_line(g->layers[0].frames[k3].drawing, 3, 0, 1, -0.5f, 0);
    CHECK(gp_build_object(&s, o, 5, true, &b) && b.range_count == 3, "onion: 3 faixas (%d)", b.range_count);
    CHECK(b.range_count == 3 && b.ranges[0].ghost_side == -1 && b.ranges[1].ghost_side == 1 && b.ranges[2].ghost_side == 0 &&
              b.ranges[0].tint[1] == g->onion.color_before[1] && b.ranges[0].tint[3] == 1.0f && b.ranges[0].opacity == 0.5f &&
              b.ranges[2].opacity == 1.0f && b.ranges[2].tint[3] == 0.0f,
          "fantasmas antes, com as cores");
    gp_build_free(&b);
    CHECK(gp_build_object(&s, o, 5, false, &b) && b.range_count == 1, "sem onion: só o quadro");
    gp_build_free(&b);
    scene_clear(&s);

    // the vertex math in an orthographic view: a horizontal segment widens by its radius up and down on screen
    View3D v;
    gpt_small_view(&v);
    GpGpuPoint pts[2];
    memset(pts, 0, sizeof pts);
    for (int i = 0; i < 2; i++) pts[i].pos[0] = i ? 1.0f : -1.0f, pts[i].radius = 0.1f, pts[i].other = -1;
    pts[0].flags = GPGPU_START, pts[1].flags = GPGPU_END;
    GpPush pc;
    memset(&pc, 0, sizeof pc);
    memcpy(pc.mvp, v.viewproj.m, sizeof pc.mvp);
    vec3 back = v3_scale(v.forward, -1.0f);
    pc.eye[0] = back.x, pc.eye[1] = back.y, pc.eye[2] = back.z;
    pc.viewport[0] = GPT_W, pc.viewport[1] = GPT_H;
    pc.opacity = 1, pc.min_px = 0.5f;
    GpVertexOut a, c, st;
    gp_expand_vertex(pts, 2, 2, &pc, &a); // point 0's out pair: left and right
    gp_expand_vertex(pts, 2, 3, &pc, &c);
    float px = 0.1f / view3d_pixel_size(&v, v3(0, 0, 0));
    float hy = fabsf(a.clip[1] / a.clip[3] - c.clip[1] / c.clip[3]) * 0.5f * GPT_H * 0.5f;
    CHECK(fabsf(a.half_px - px) < 0.01f && fabsf(hy - (px + 1.0f)) < 0.05f && a.along == 0.0f &&
              fabsf(fabsf(a.across) - (1.0f + 1.0f / px)) < 1e-4f && a.across * c.across < 0,
          "largura %g (esperado %g), com a folga %g", a.half_px, px, hy);
    gp_expand_vertex(pts, 2, 0, &pc, &st); // its in pair: pushed back by the cap
    float dx = (a.clip[0] / a.clip[3] - st.clip[0] / st.clip[3]) * 0.5f * GPT_W;
    CHECK(fabsf(dx - (px + 1.0f)) < 0.05f && st.along < -1.0f, "a ponta redonda sai %g px", dx);
    pts[0].flags |= GPGPU_FLAT_START;
    gp_expand_vertex(pts, 2, 0, &pc, &st);
    CHECK(fabsf(st.clip[0] - a.clip[0]) < 1e-6f && st.along == 0.0f, "ponta reta não sai");
    for (int i = 0; i < 2; i++) pts[i].radius = 0.001f; // thinner than a pixel: widened and fainter
    gp_expand_vertex(pts, 2, 2, &pc, &a);
    CHECK(a.half_px == 0.5f && a.fade < 0.5f && a.fade > 0.0f, "mais fina que um pixel: %g %g", a.half_px, a.fade);
    CHECK(gp_fragment_coverage(0, 0, 10, 0, true) == 1 && gp_fragment_coverage(1, 0, 10, 0, true) == 0.5f &&
              gp_fragment_coverage(1.2f, 0, 10, 0, true) == 0 && gp_fragment_coverage(0.8f, 0.8f, 10, 0, true) == 0 &&
              gp_fragment_coverage(0.8f, 0.8f, 10, 0, false) == 1 && gp_fragment_coverage(5, 5, 0, 0, true) == 1 &&
              gp_fragment_coverage(0.9f, 0, 10, 1.0f, true) < 0.1f,
          "cobertura");
}

// One block's GPU data (gp_build_block): the bytes of its part of gp_build_object, moved to its place in a chunk
static void test_gpencil_build_block(void) {
    static Scene s;
    scene_init_empty(&s);
    int o = scene_add_gpencil(&s, v3(0, 0, 0));
    float red[4] = { 1, 0, 0, 1 }, green[4] = { 0, 1, 0, 0.5f };
    int m = scene_add_gp_material(&s, "Cheio", red, green);
    s.objects[o].slot_count = 2;
    s.objects[o].mat_slots[1] = m;
    GpData* g = object_gpencil(&s, &s.objects[o]);
    gp_layer_frame_insert(&g->layers[0], 1, GP_KEY_KEYFRAME, NULL);
    GpDrawing* d = g->layers[0].frames[0].drawing;
    for (int k = 0; k < GP_BLOCK_STROKES; k++) gpt_line(d, 5, -1.0f, 0.5f, 0.001f * (float)k, 0);
    GpPoint tri[3] = { { { 0, 0, -1 }, 0.05f, 1 }, { { 1, 0, -1 }, 0.05f, 1 }, { { 0.5f, 0, -0.4f }, 0.05f, 1 } };
    gp_drawing_add_stroke(d, tri, 3, 1, true);
    CHECK(d->block_count == 2, "dois blocos: %d", d->block_count);
    GpBuild all, one;
    CHECK(gp_build_object(&s, o, 1, false, &all), "build do objeto");
    CHECK(d->block_count == 2 && gp_build_block(&s, &s.objects[o], d->blocks[1], 1000, &one), "build do bloco");
    uint32_t first = all.pt_count - one.pt_count, ifirst = all.idx_count - one.idx_count;
    bool same = one.pt_count == 3 + 3 && one.idx_count == 3 + 36 && !one.range_count;
    for (uint32_t i = 0; same && i < one.idx_count; i++)
        same = one.idx[i] - 4000 == all.idx[ifirst + i] - 4 * first;
    for (uint32_t i = 0; same && i < one.pt_count; i++) {
        GpGpuPoint a = all.pts[first + i], b = one.pts[i];
        same = (b.other < 0 && a.other < 0) || b.other - 1000 == a.other - (int)first;
        a.other = b.other = 0;
        same = same && !memcmp(&a, &b, sizeof a);
    }
    CHECK(same, "o bloco é a sua parte do objeto, deslocada: %u pontos, %u índices", one.pt_count, one.idx_count);
    uint64_t style = gp_object_style_key(&s, &s.objects[o]);
    CHECK(style && one.key == style, "chave do estilo");
    s.materials[m].gp.fill_rgba[2] = 1.0f;
    CHECK(gp_object_style_key(&s, &s.objects[o]) != style, "o material muda o estilo");
    gp_build_free(&all);
    gp_build_free(&one);
    scene_clear(&s);
}

// The viewport's cache by block: what each change sends and what stays resident
static void test_gpencil_gpu_blocks(GpView* gv, const View3D* v) {
    static uint8_t img[GPT_W * GPT_H * 4];
    static Scene s;
    scene_init_empty(&s);
    for (int i = 0; i < 4; i++) gpt_frame(gv, &s, v, NULL, false, NULL);
    uint64_t resident0 = 0;
    int entries0 = 0, chunks = 0;
    gp_view_memory(gv, &resident0, &entries0, &chunks);
    int o = scene_add_gpencil(&s, v3(0, 0, 0));
    int m = object_material(&s.objects[o], 0);
    s.materials[m].gp.stroke_rgba[1] = 1.0f; // green
    GpData* g = object_gpencil(&s, &s.objects[o]);
    gp_layer_frame_insert(&g->layers[0], 1, GP_KEY_KEYFRAME, NULL);
    GpDrawing* d = g->layers[0].frames[0].drawing;
    GpPoint p[100];
    for (int k = 0; k < 10000; k++) {
        for (int i = 0; i < 100; i++)
            p[i] = (GpPoint){ v3(-1.2f + 0.024f * (float)i, 0, -1.0f + 0.00012f * (float)k), 0.01f, 1.0f };
        gp_drawing_add_stroke(d, p, 100, 0, false);
    }
    s.frame_current = 1;
    int rebuilt = 0, entries = 0;
    uint64_t bytes = 0, resident = 0;
    gpt_frame(gv, &s, v, NULL, false, img);
    gp_view_stats(gv, &rebuilt, &bytes);
    gp_view_memory(gv, &resident, &entries, &chunks);
    CHECK(rebuilt == d->block_count && entries - entries0 >= d->block_count && chunks >= 4 && bytes > (60u << 20),
          "10 mil traços: %d blocos em %d pedaços, %.1f MiB", rebuilt, chunks, bytes / 1048576.0);
    // the first and the last block's rows (different chunks)
    CHECK(gpt_pixel(img, v, v3(0, 0, -0.98f))[1] == 255 && gpt_pixel(img, v, v3(0, 0, 0.17f))[1] == 255 &&
              gpt_pixel(img, v, v3(0, 0, 0.6f))[1] == 128,
          "os pedaços desenham");
    // a new stroke: its block alone
    d = gp_frame_drawing_mutable(&g->layers[0].frames[0]);
    for (int i = 0; i < 100; i++) p[i].co.z = 0.8f, p[i].radius = 0.04f;
    gp_drawing_add_stroke(d, p, 100, 0, false);
    gpt_frame(gv, &s, v, NULL, false, img);
    gp_view_stats(gv, &rebuilt, &bytes);
    CHECK(rebuilt == 1 && bytes <= 200000, "traço novo em 10 mil: %d bloco(s), %llu bytes", rebuilt,
          (unsigned long long)bytes);
    CHECK(gpt_pixel(img, v, v3(0, 0, 0.8f))[1] == 255, "o traço novo aparece");

    // three keyframes already seen play without a byte; 8 ghosts and an Alt+D copy add nothing to the memory
    gp_drawing_remove_stroke(gp_frame_drawing_mutable(&g->layers[0].frames[0]), 0);
    for (int k = 0; k < 8; k++) {
        int at = gp_layer_frame_insert(&g->layers[0], 5 + 4 * k, GP_KEY_KEYFRAME, NULL);
        gpt_line(g->layers[0].frames[at].drawing, 5, -1.0f, 0.5f, 0.45f + 0.07f * (float)k, 0);
    }
    for (int k = 0; k < 9; k++) {
        s.frame_current = 1 + 4 * k;
        gpt_frame(gv, &s, v, NULL, false, NULL);
    }
    int played = 0;
    uint64_t sent = 0;
    for (int i = 0; i < 9; i++) {
        s.frame_current = 1 + 4 * (i % 3);
        gpt_frame(gv, &s, v, NULL, false, i == 8 ? img : NULL);
        gp_view_stats(gv, &rebuilt, &bytes);
        played += rebuilt, sent += bytes;
    }
    CHECK(played == 0 && sent == 0, "play de 3 chaves já vistas: %d refeitos, %llu bytes", played, (unsigned long long)sent);
    CHECK(gpt_pixel(img, v, v3(0.25f, 0, 0.52f))[1] == 255 && gpt_pixel(img, v, v3(0.25f, 0, 0.45f))[1] == 128,
          "a chave do quadro 9");
    uint64_t before = 0;
    int ebefore = 0;
    gp_view_memory(gv, &before, &ebefore, NULL);
    s.frame_current = 17;
    g->onion.before = g->onion.after = 4;
    gp_settings_changed(g);
    gpt_frame(gv, &s, v, NULL, true, img);
    gp_view_stats(gv, &rebuilt, &bytes);
    gp_view_memory(gv, &resident, &entries, NULL);
    CHECK(rebuilt == 0 && bytes == 0 && resident == before && entries == ebefore, "onion com 8 fantasmas: %d, %llu -> %llu",
          rebuilt, (unsigned long long)before, (unsigned long long)resident);
    CHECK(gpt_pixel(img, v, v3(0.25f, 0, 0.45f))[1] != 128 && gpt_pixel(img, v, v3(0.25f, 0, 0.87f))[1] != 128,
          "os fantasmas das pontas");
    scene_select_only(&s, o);
    scene_update_world(&s);
    CHECK(scene_duplicate_selected_ex(&s, true) == 1, "Alt+D");
    s.objects[s.object_count - 1].loc = v3(0, 0, -0.3f);
    scene_update_world(&s);
    gpt_frame(gv, &s, v, NULL, false, img);
    gp_view_stats(gv, &rebuilt, &bytes);
    gp_view_memory(gv, &resident, &entries, NULL);
    CHECK(rebuilt == 0 && bytes == 0 && resident == before, "o Alt+D usa os mesmos blocos: %d", rebuilt);
    CHECK(gpt_pixel(img, v, v3(0.25f, 0, 0.36f))[1] == 255, "o Alt+D aparece");

    // undo brings back the same blocks: nothing sent
    static GpUndo step;
    CHECK(gp_undo_capture(&step, &s), "passo");
    g = object_gpencil(&s, &s.objects[o]);
    s.frame_current = 1;
    gpt_frame(gv, &s, v, NULL, false, NULL);
    gpt_line(gp_frame_drawing_mutable(&g->layers[0].frames[0]), 5, -1.0f, 0.5f, 1.0f, 0);
    gpt_frame(gv, &s, v, NULL, false, NULL);
    CHECK(gp_undo_restore(&step, &s), "desfazer");
    gpt_frame(gv, &s, v, NULL, false, img);
    gp_view_stats(gv, &rebuilt, &bytes);
    CHECK(rebuilt == 0 && bytes == 0 && gpt_pixel(img, v, v3(0.25f, 0, 1.0f))[1] == 128, "desfeito sem enviar: %d", rebuilt);
    gp_undo_free(&step);

    // what no list uses goes after GP_GPU_IDLE_FRAMES frames, and its place is used again
    gp_view_memory(gv, &before, &ebefore, NULL);
    for (int i = 0; i < GP_GPU_IDLE_FRAMES + 4; i++) gpt_frame(gv, &s, v, NULL, false, i == GP_GPU_IDLE_FRAMES + 3 ? img : NULL);
    gp_view_memory(gv, &resident, &entries, NULL);
    CHECK(resident < before && entries < ebefore && gpt_pixel(img, v, v3(0, 0, -0.98f))[1] == 255,
          "sem uso, sai: %d -> %d entradas", ebefore, entries);
    s.frame_current = 9;
    gpt_frame(gv, &s, v, NULL, false, img);
    gp_view_stats(gv, &rebuilt, &bytes);
    CHECK(rebuilt == 1 && gpt_pixel(img, v, v3(0.25f, 0, 0.52f))[1] == 255, "volta: %d", rebuilt);

    // everything deleted: the entries age out and one chunk stays
    scene_clear(&s);
    scene_init_empty(&s);
    for (int i = 0; i < GP_GPU_IDLE_FRAMES + 8; i++) gpt_frame(gv, &s, v, NULL, false, i == GP_GPU_IDLE_FRAMES + 7 ? img : NULL);
    gp_view_memory(gv, &resident, &entries, &chunks);
    CHECK(resident == 0 && entries == 0 && chunks <= 1 && gpt_pixel(img, v, v3(0, 0, -0.98f))[1] == 128,
          "tudo solto: %llu bytes, %d pedaços", (unsigned long long)resident, chunks);
    scene_clear(&s);
}

// --- Slice C (Onda 2): the layer per view --------------------------------------------------------------------------------

// A GP object drawing with a half transparent black stroke material: a figure eight and a back and forth hatch, both
// crossing themselves
static int gpt_self_crossing(Scene* s) {
    scene_init_empty(s);
    int o = scene_add_gpencil(s, v3(0, 0, 0));
    int m = object_material(&s->objects[o], 0);
    s->materials[m].gp.stroke_rgba[3] = 0.5f;
    GpData* g = object_gpencil(s, &s->objects[o]);
    gp_layer_frame_insert(&g->layers[0], 1, GP_KEY_KEYFRAME, NULL);
    GpDrawing* d = g->layers[0].frames[0].drawing;
    GpPoint p[80];
    for (int i = 0; i < 80; i++) {
        float t = 6.2831853f * (float)i / 79.0f;
        p[i] = (GpPoint){ v3(-0.75f + 0.5f * sinf(t), 0.15f * cosf(t), 0.55f * sinf(2.0f * t)), 0.07f, 1.0f };
    }
    gp_drawing_add_stroke(d, p, 80, 0, false);
    for (int i = 0; i < 24; i++) // back and forth over almost the same place
        p[i] = (GpPoint){ v3(i & 1 ? 1.15f : 0.25f, 0, -0.45f + 0.035f * (float)i), 0.08f, 1.0f };
    gp_drawing_add_stroke(d, p, 24, 0, false);
    s->frame_current = 1;
    scene_update_world(s);
    return o;
}

// The darkest red of the picture (black over gray 128: once at 0.5 gives 64)
static int gpt_darkest(const uint8_t* img) {
    int low = 255;
    for (int i = 0; i < GPT_W * GPT_H; i++) low = img[4 * i] < low ? img[4 * i] : low;
    return low;
}

static float gpt_max_alpha(const float* rgba, int n) {
    float hi = 0.0f;
    for (int i = 0; i < n; i++) hi = rgba[4 * i + 3] > hi ? rgba[4 * i + 3] : hi;
    return hi;
}

static void test_gpencil_layer_alpha(GpView* gv) {
    static Scene s;
    gpt_self_crossing(&s);
    static uint8_t img[GPT_W * GPT_H * 4];
    static float rgba[GPT_W * GPT_H * 4], z[GPT_W * GPT_H];
    for (int ortho = 0; ortho < 2; ortho++) {
        View3D v;
        gpt_small_view(&v);
        v.ortho = ortho != 0;
        if (!ortho) v.yaw += 0.35f, v.pitch += 0.2f;
        view3d_update(&v);
        G.direct = true; // Onda 1 (and today's fallback): a stroke darkens where it crosses itself
        gpt_frame(gv, &s, &v, NULL, false, img);
        int before = gpt_darkest(img);
        G.direct = false;
        gpt_frame(gv, &s, &v, NULL, false, img);
        int after = gpt_darkest(img);
        bool read = gp_view_layer_read(gv, &G.ctx, 0, rgba, z, GPT_W, GPT_H);
        float hi = read ? gpt_max_alpha(rgba, GPT_W * GPT_H) : 9.0f;
        printf("    \"8\" e hachura a 0,5, %s: tela mais escura %d (direto) -> %d (camada); alfa máximo %.4f\n",
               ortho ? "ortográfica" : "perspectiva", before, after, hi);
        CHECK(read && hi <= 0.5f + 2.0f / 255.0f && hi >= 0.5f - 2.0f / 255.0f, "alfa da camada: %.4f", hi);
        CHECK(after >= 62 && after <= 66 && before < 50, "sem escurecer: %d (direto %d)", after, before);
    }
    scene_clear(&s);
}

// Views, resize, still frames, camera, the scene's depth, delete, closed views
static void test_gpencil_layer_views(GpView* gv) {
    static Scene s;
    scene_init_empty(&s);
    static uint8_t img[GPT_W * GPT_H * 4];
    View3D first;
    gpt_small_view(&first);
    for (int i = 0; i < 4; i++) gpt_frame(gv, &s, &first, NULL, false, NULL);
    int o = scene_add_gpencil(&s, v3(0, 0, 0));
    int m = object_material(&s.objects[o], 0);
    s.materials[m].gp.stroke_rgba[0] = 1.0f;
    GpData* g = object_gpencil(&s, &s.objects[o]);
    gp_layer_frame_insert(&g->layers[0], 1, GP_KEY_KEYFRAME, NULL);
    gpt_line(g->layers[0].frames[0].drawing, 5, -1.0f, 0.5f, 0.0f, 0);
    s.frame_current = 1;
    scene_update_world(&s);
    View3D a, b;
    gpt_small_view(&a);
    gpt_small_view(&b);
    view3d_set_rect(&a, 0, 0, 160, GPT_H, 1, 1);
    view3d_set_rect(&b, 160, 0, 160, GPT_H, 1, 1);
    b.dist = 6.0f;
    view3d_update(&a);
    view3d_update(&b);
    const View3D* both[2] = { &a, &b };
    int passes = 0, strokes = 0, clears = 0, targets = 0;
    uint64_t bytes = 0;
    gpt_frame_views(gv, &s, both, 2, NULL, false, img);
    gp_view_layer_stats(gv, &passes, &strokes, &clears);
    gp_view_layer_memory(gv, &bytes, &targets);
    printf("    duas vistas de 160 x 240: %d alvos, %llu bytes\n", targets, (unsigned long long)bytes);
    CHECK(passes == 2 && strokes == 2 && targets == 2 && bytes >= 2u * 160u * GPT_H * 8u, "duas vistas: %d passes, %d alvos",
          passes, targets);
    CHECK(gpt_pixel(img, &a, v3(0.25f, 0, 0))[0] == 255 && gpt_pixel(img, &a, v3(0.25f, 0, 0))[1] == 0 &&
              gpt_pixel(img, &b, v3(0.25f, 0, 0))[1] == 0 && gpt_pixel(img, &b, v3(0.25f, 0, 0.5f))[1] == 128,
          "cada vista com a sua");
    int still = 0;
    for (int i = 0; i < 10; i++) {
        gpt_frame_views(gv, &s, both, 2, NULL, false, i == 9 ? img : NULL);
        gp_view_layer_stats(gv, &passes, NULL, NULL);
        still += passes;
    }
    CHECK(still == 0 && gpt_pixel(img, &a, v3(0.25f, 0, 0))[1] == 0 && gpt_pixel(img, &b, v3(0.25f, 0, 0))[1] == 0,
          "10 quadros parados: %d passes a mais, a camada fica na tela", still);
    // the shading mode doesn't touch the layer; a camera change does, in its view only; so does a layer's opacity
    a.shading = VP_RENDERED;
    gpt_frame_views(gv, &s, both, 2, NULL, false, img);
    gp_view_layer_stats(gv, &passes, NULL, NULL);
    CHECK(passes == 0 && gpt_pixel(img, &a, v3(0.25f, 0, 0))[1] == 0, "outro modo de sombra: %d", passes);
    a.shading = VP_SOLID;
    a.target.z += 0.3f;
    view3d_update(&a);
    gpt_frame_views(gv, &s, both, 2, NULL, false, img);
    gp_view_layer_stats(gv, &passes, NULL, NULL);
    CHECK(passes == 1 && gpt_pixel(img, &a, v3(0.25f, 0, 0))[0] == 255 && gpt_pixel(img, &a, v3(0.25f, 0, 0))[1] == 0 &&
              gpt_pixel(img, &a, v3(0.25f, 0, 0.3f))[1] == 128,
          "a câmera mudou: %d passe", passes);
    g->layers[0].opacity = 0.5f;
    gpt_frame_views(gv, &s, both, 2, NULL, false, img);
    gp_view_layer_stats(gv, &passes, NULL, NULL);
    CHECK(passes == 2 && abs(gpt_pixel(img, &a, v3(0.25f, 0, 0))[1] - 64) <= 2, "opacidade: %d passes", passes);
    g->layers[0].opacity = 1.0f;
    // the object moved: both again
    s.objects[o].loc = v3(0, 0, 0.2f);
    scene_update_world(&s);
    gpt_frame_views(gv, &s, both, 2, NULL, false, img);
    gp_view_layer_stats(gv, &passes, NULL, NULL);
    CHECK(passes == 2 && gpt_pixel(img, &b, v3(0.25f, 0, 0.2f))[1] == 0, "objeto movido: %d passes", passes);
    s.objects[o].loc = v3(0, 0, 0);
    scene_update_world(&s);
    // resizing, a size a frame (more than the frames in flight)
    for (int i = 0; i < 12; i++) {
        view3d_set_rect(&a, 0, 0, 100 + 5 * i, GPT_H - i, 1, 1);
        view3d_update(&a);
        gpt_frame_views(gv, &s, both, 2, NULL, false, i == 11 ? img : NULL);
        gp_view_layer_stats(gv, &passes, NULL, NULL);
        if (passes < 1) CHECK(false, "redimensionar %d sem passe", i);
    }
    gp_view_layer_memory(gv, &bytes, &targets);
    CHECK(targets == 2 && gpt_pixel(img, &a, v3(0.25f, 0, 0))[1] == 0, "redimensionada: %d alvos", targets);
    // the second view closed: its target goes
    const View3D* one[2] = { &a, NULL };
    for (int i = 0; i < 2; i++) gpt_frame_views(gv, &s, one, 2, NULL, false, NULL);
    gp_view_layer_memory(gv, &bytes, &targets);
    CHECK(targets == 1, "vista fechada: %d alvos", targets);
    for (int i = 0; i < TL_FRAMES_IN_FLIGHT + 1; i++) gpt_frame_views(gv, &s, one, 2, NULL, false, NULL);
    // an object out of the view: no pass, nothing over the scene
    a.target.x += 100.0f;
    view3d_update(&a);
    gpt_frame_views(gv, &s, one, 2, NULL, false, img);
    gp_view_layer_stats(gv, &passes, NULL, NULL);
    CHECK(passes == 0 && gpt_darkest(img) == 128, "fora da vista: %d passes", passes);
    gpt_small_view(&a);
    // deleted: the targets go at once (their memory after the frames in flight)
    scene_select_only(&s, o);
    scene_delete_selected(&s, NULL, 0);
    gpt_frame(gv, &s, &a, NULL, false, img);
    gp_view_layer_memory(gv, &bytes, &targets);
    CHECK(targets == 0 && bytes == 0 && gpt_darkest(img) == 128, "apagado: %d alvos", targets);
    for (int i = 0; i < TL_FRAMES_IN_FLIGHT + 2; i++) gpt_frame(gv, &s, &a, NULL, false, NULL);
    scene_clear(&s);
}

// The composite tests the scene's depth with the layer's: two lines at different depths, the "scene" between them
static void test_gpencil_layer_depth(GpView* gv) {
    static Scene s;
    scene_init_empty(&s);
    static uint8_t img[GPT_W * GPT_H * 4];
    View3D v;
    gpt_small_view(&v);
    float depth[2];
    for (int k = 0; k < 2; k++) { // k 0 near, 1 far, along the view's direction
        vec3 at = v3_add(v3_scale(v.forward, k ? 1.0f : -1.0f), v3(0, 0, k ? -0.4f : 0.4f));
        int o = scene_add_gpencil(&s, at);
        int m = object_material(&s.objects[o], 0);
        s.materials[m].gp.stroke_rgba[0] = 1.0f;
        GpData* g = object_gpencil(&s, &s.objects[o]);
        gp_layer_frame_insert(&g->layers[0], 1, GP_KEY_KEYFRAME, NULL);
        gpt_line(g->layers[0].frames[0].drawing, 5, -1.0f, 0.5f, 0.0f, 0);
        const float* mm = v.viewproj.m;
        float cz = mm[2] * at.x + mm[6] * at.y + mm[10] * at.z + mm[14];
        float cw = mm[3] * at.x + mm[7] * at.y + mm[11] * at.z + mm[15];
        depth[k] = cz / cw;
    }
    s.frame_current = 1;
    scene_update_world(&s);
    vec3 near_px = v3(0.25f, 0, 0.4f), far_px = v3(0.25f, 0, -0.4f);
    static const float where[3] = { 1.0f, 0.5f, 0.0f };
    for (int k = 0; k < 3; k++) {
        G.clear_depth = k == 1 ? 0.5f * (depth[0] + depth[1]) : where[k];
        gpt_frame(gv, &s, &v, NULL, false, img);
        int nr = gpt_pixel(img, &v, near_px)[1], fr = gpt_pixel(img, &v, far_px)[1];
        CHECK(nr == (k < 2 ? 0 : 128) && fr == (k < 1 ? 0 : 128), "profundidade da cena %g: perto %d, longe %d",
              G.clear_depth, nr, fr);
    }
    G.clear_depth = 1.0f;
    scene_clear(&s);
    gpt_frame(gv, &s, &v, NULL, false, NULL);
}

// More strokes than a D16 layer has bands for: the depth clears and the picture is the one a D32 layer gives
static void gpt_view_camera(const View3D* v, int w, int h, RenderCamera* c); // test_gpencil_render.c

static void test_gpencil_layer_clears(GpView* gv) {
    static Scene s;
    scene_init_empty(&s);
    int o = scene_add_gpencil(&s, v3(0, 0, 0));
    int m = object_material(&s.objects[o], 0);
    s.materials[m].gp.stroke_rgba[0] = 1.0f;
    s.materials[m].gp.stroke_rgba[3] = 0.25f;
    GpData* g = object_gpencil(&s, &s.objects[o]);
    gp_layer_frame_insert(&g->layers[0], 1, GP_KEY_KEYFRAME, NULL);
    GpDrawing* d = g->layers[0].frames[0].drawing;
    for (int k = 0; k < 12000; k++) {
        float x = -1.4f + 2.6f * (float)((k * 37) % 211) / 210.0f, zz = -1.0f + 2.0f * (float)((k * 53) % 197) / 196.0f;
        GpPoint p[3] = { { { x, 0, zz }, 0.02f, 1 }, { { x + 0.15f, 0, zz + 0.05f }, 0.02f, 1 },
                         { { x + 0.02f, 0, zz + 0.01f }, 0.02f, 1 } };
        gp_drawing_add_stroke(d, p, 3, 0, false);
    }
    s.frame_current = 1;
    View3D v;
    gpt_small_view(&v);
    CHECK(gp_layer_strokes_per_clear(VK_FORMAT_D16_UNORM) == 10921 && gp_layer_band(VK_FORMAT_D16_UNORM) == 2.0f / 65535.0f &&
              gp_layer_strokes_per_clear(VK_FORMAT_D32_SFLOAT) > 2700000,
          "faixas por formato");
    static float a[GPT_W * GPT_H * 4], za[GPT_W * GPT_H];
    int passes = 0, strokes = 0, clears = 0;
    gpt_frame(gv, &s, &v, NULL, false, NULL);
    gp_view_layer_stats(gv, &passes, &strokes, &clears);
    bool ok = gp_view_layer_read(gv, &G.ctx, 0, a, za, GPT_W, GPT_H);
    // the F12 composes stroke by stroke with no depth levels: the same picture, before and after the clear
    RenderCamera cam;
    gpt_view_camera(&v, GPT_W, GPT_H, &cam);
    GpRenderSnap* snap = gp_render_snapshot(&s, 1, NULL);
    GpRenderLayer f12;
    ok = ok && snap && gp_render_layer(snap, &cam, GPT_W, GPT_H, NULL, 4, NULL, &f12) && f12.rgba;
    if (ok) {
        double mean = 0;
        for (int i = 0; i < GPT_W * GPT_H * 4; i++) mean += fabsf(a[i] - f12.rgba[i]) * 255.0;
        mean /= GPT_W * GPT_H * 4;
        printf("    12 mil traços: %d limpeza(s) do depth D16, erro médio para o F12 %.3f/255\n", clears, mean);
        CHECK(passes == 1 && strokes == 12000 && clears == 1 && mean < 1.0, "%d traços, %d limpezas, erro %g", strokes,
              clears, mean);
        gp_render_layer_free(&f12);
    } else {
        CHECK(false, "as camadas dos 12 mil traços");
    }
    gp_render_snapshot_free(snap);
    scene_clear(&s);
    gpt_frame(gv, &s, &v, NULL, false, NULL);
}

// Slice C2: the stroke being drawn sits where it will land, right after the shown keyframe of its layer: with a layer
// above, it stays under it before and after the release (Onda 1 drew it over everything: it jumped on release)
static void test_gpencil_live_order(GpView* gv) {
    static Scene s;
    static uint8_t img[GPT_W * GPT_H * 4];
    View3D v;
    gpt_small_view(&v);
    for (int blank = 0; blank < 2; blank++) { // blank: its layer shows nothing yet (no range to follow)
        scene_init_empty(&s);
        int o = scene_add_gpencil(&s, v3(0, 0, 0));
        float red[4] = { 1, 0, 0, 1 }, green[4] = { 0, 1, 0, 1 };
        int mg = scene_add_gp_material(&s, "Verde", green, green);
        s.materials[mg].gp.show_fill = false;
        s.materials[object_material(&s.objects[o], 0)].gp.stroke_rgba[0] = red[0];
        s.objects[o].slot_count = 2;
        s.objects[o].mat_slots[1] = mg;
        GpData* g = object_gpencil(&s, &s.objects[o]);
        gp_layer_frame_insert(&g->layers[0], 1, GP_KEY_KEYFRAME, NULL);
        if (!blank) gpt_line(g->layers[0].frames[0].drawing, 5, -1.0f, 0.5f, -0.6f, 0);
        CHECK(gp_layer_add(g, NULL) >= 0 && g->layer_count == 2, "segunda camada");
        int above = g->layer_active;
        gp_layer_frame_insert(&g->layers[above], 1, GP_KEY_KEYFRAME, NULL);
        gpt_line(g->layers[above].frames[0].drawing, 5, -1.0f, 0.5f, 0.0f, 1);
        g->layer_active = 0;
        s.frame_current = 1;
        scene_update_world(&s);
        GpPoint across[2] = { { { 0.25f, 0, -0.5f }, 0.05f, 1.0f }, { { 0.25f, 0, 0.5f }, 0.05f, 1.0f } };
        GpLiveStroke ls;
        memset(&ls, 0, sizeof ls);
        ls.object = o;
        ls.pts = across;
        ls.count = 2;
        ls.serial = 7;
        vec3 cross_at = v3(0.25f, 0, 0), alone = v3(0.25f, 0, 0.4f);
        for (int direct = 0; direct < 2; direct++) {
            G.direct = direct != 0;
            gpt_frame(gv, &s, &v, &ls, false, img);
            const uint8_t* a = gpt_pixel(img, &v, cross_at);
            const uint8_t* b = gpt_pixel(img, &v, alone);
            CHECK(a[1] == 255 && a[0] == 0 && b[0] == 255 && b[1] == 0,
                  "ao vivo embaixo da camada de cima (%s%s): cruzamento %d %d", direct ? "direto" : "camada",
                  blank ? ", camada vazia" : "", a[0], a[1]);
        }
        G.direct = false;
        gp_drawing_add_stroke(gp_frame_drawing_mutable(&g->layers[0].frames[0]), across, 2, 0, false);
        gpt_frame(gv, &s, &v, NULL, false, img);
        const uint8_t* a = gpt_pixel(img, &v, cross_at);
        CHECK(a[1] == 255 && a[0] == 0 && gpt_pixel(img, &v, alone)[0] == 255, "solto, no mesmo lugar: %d %d", a[0], a[1]);
        scene_clear(&s);
        gpt_frame(gv, &s, &v, NULL, false, NULL);
    }
}

// Without independentBlend there is no layer: the Onda 1 path draws as before
// Item 3 (use): In Front draws over the scene's meshes (the scene here is in front of everything), turning it on and off
// remakes the view's layer, and a still view stays still
static void test_gpencil_in_front(GpView* gv, const char* path) {
    static Scene s;
    scene_init_empty(&s);
    static uint8_t img[GPT_W * GPT_H * 4];
    View3D v;
    gpt_small_view(&v);
    int o = scene_add_gpencil(&s, v3(0, 0, 0));
    s.materials[object_material(&s.objects[o], 0)].gp.stroke_rgba[0] = 1.0f;
    GpData* g = object_gpencil(&s, &s.objects[o]);
    gp_layer_frame_insert(&g->layers[0], 1, GP_KEY_KEYFRAME, NULL);
    gpt_line(g->layers[0].frames[0].drawing, 5, -1.0f, 0.5f, 0.0f, 0);
    s.frame_current = 1;
    scene_update_world(&s);
    vec3 at = v3(0.25f, 0, 0);
    G.clear_depth = 0.0f;
    static const bool front[3] = { false, true, false };
    for (int k = 0; k < 3; k++) {
        g->in_front = front[k];
        gpt_frame(gv, &s, &v, NULL, false, img);
        int green = gpt_pixel(img, &v, at)[1];
        CHECK(green == (front[k] ? 0 : 128), "Na frente %d (%s): verde %d", (int)front[k], path, green);
    }
    G.clear_depth = 1.0f;
    scene_clear(&s);
    gpt_frame(gv, &s, &v, NULL, false, NULL);
}

static void test_gpencil_layer_fallback(void) {
    VkBool32 had = G.ctx.gpu_features.independentBlend;
    G.ctx.gpu_features.independentBlend = VK_FALSE;
    GpView* gv = gp_view_create(NULL, &G.ctx, G.pass);
    G.ctx.gpu_features.independentBlend = had;
    CHECK(gv != NULL, "vista sem independentBlend");
    if (!gv) return;
    static Scene s;
    gpt_self_crossing(&s);
    static uint8_t img[GPT_W * GPT_H * 4];
    View3D v;
    gpt_small_view(&v);
    gpt_frame(gv, &s, &v, NULL, false, img);
    int passes = 0, targets = 0;
    gp_view_layer_stats(gv, &passes, NULL, NULL);
    gp_view_layer_memory(gv, NULL, &targets);
    CHECK(passes == 0 && targets == 0 && gpt_darkest(img) < 50, "sem independentBlend: direto (%d passes, %d alvos, %d)",
          passes, targets, gpt_darkest(img));
    test_gpencil_in_front(gv, "direto");
    vkDeviceWaitIdle(G.ctx.device);
    gp_view_destroy(gv, &G.ctx);
    scene_clear(&s);
}

// Slice M2's line ranges: per stroke of a block, the indices of its line only (never its fill), contiguous
static void test_gpencil_stroke_lines(void) {
    static Scene s;
    scene_init_empty(&s);
    int o = scene_add_gpencil(&s, v3(0, 0, 0));
    int m = object_material(&s.objects[o], 0);
    s.materials[m].gp.show_fill = true;
    s.materials[m].gp.fill_rgba[3] = 1.0f;
    GpDrawing* d = gp_drawing_new();
    gpt_line(d, 5, -1.0f, 0.5f, 0.0f, 0);
    GpPoint tri[3];
    memset(tri, 0, sizeof tri);
    tri[0].co = v3(0, 0, 0), tri[1].co = v3(1, 0, 0), tri[2].co = v3(0, 0, 1);
    for (int i = 0; i < 3; i++) tri[i].radius = 0.02f, tri[i].opacity = 1.0f;
    gp_drawing_add_stroke(d, tri, 3, 0, true);
    GpBuild b;
    CHECK(gp_build_block(&s, &s.objects[o], d->blocks[0], 0, &b), "bloco");
    CHECK(b.stroke_line_count == 2 && b.stroke_lines, "faixas por traço: %d", b.stroke_line_count);
    if (b.stroke_line_count == 2 && b.stroke_lines) {
        const uint32_t* r = b.stroke_lines;
        // 5 joins and 4 segments of 6 indices; 3 joins and 3 segments (closed), after the second stroke's one fill triangle
        // and the first's three
        CHECK(r[1] == 54 && r[3] == 36, "só a linha: %u %u", r[1], r[3]);
        CHECK(r[0] + r[1] <= r[2] && r[2] + r[3] == b.idx_count && r[2] - (r[0] + r[1]) == 3, "sem o preenchimento: %u %u %u",
              r[0], r[2], b.idx_count);
    }
    gp_build_free(&b);
    CHECK(!b.stroke_lines && !b.stroke_line_count, "libera");
    gp_drawing_release(d);
    scene_clear(&s);
}

// Edit Mode: a selection change rebuilds, uploads and re-renders nothing; the highlight shows on the selected strokes only
static void test_gpencil_selection_overlay(GpView* gv, const View3D* v) {
    static Scene s;
    scene_init_empty(&s);
    int o = scene_add_gpencil(&s, v3(0, 0, 0));
    int m = object_material(&s.objects[o], 0);
    s.materials[m].gp.stroke_rgba[0] = 1.0f; // red
    GpData* g = object_gpencil(&s, &s.objects[o]);
    gp_layer_frame_insert(&g->layers[0], 1, GP_KEY_KEYFRAME, NULL);
    GpDrawing* d = g->layers[0].frames[0].drawing;
    gpt_line(d, 5, -1.0f, 0.5f, 0.0f, 0);
    gpt_line(d, 5, -1.0f, 0.5f, 0.5f, 0);
    gpt_line(d, 5, -1.0f, 0.5f, 1.0f, 0);
    s.frame_current = 1;
    scene_update_world(&s);
    static uint8_t img[GPT_W * GPT_H * 4];
    G.overlay = o;
    for (int i = 0; i < 3; i++) gpt_frame(gv, &s, v, NULL, false, i == 2 ? img : NULL);
    const uint8_t* p = gpt_pixel(img, v, v3(0.25f, 0, 0));
    CHECK(p[0] == 255 && p[1] == 0, "sem seleção, sem realce: %d %d", p[0], p[1]);
    CHECK(gp_edit_select_all(&s, o, 1, 0) == 3, "tudo");
    gp_edit_select_all(&s, o, 1, 1);
    GpDrawing* sel = gp_frame_drawing_sel_mutable(&g->layers[0].frames[0]);
    CHECK(sel && gp_drawing_sel_set(sel, 0, true) && gp_drawing_sel_set(sel, 2, true), "o primeiro e o último");
    gpt_frame(gv, &s, v, NULL, false, img);
    int rebuilt = -1, passes = -1, strokes = 0, clears = 0;
    uint64_t bytes = 1;
    gp_view_stats(gv, &rebuilt, &bytes);
    gp_view_layer_stats(gv, &passes, &strokes, &clears);
    CHECK(rebuilt == 0 && bytes == 0 && passes == 0, "selecionar não refaz nem envia nada: %d, %llu bytes, %d passes", rebuilt,
          (unsigned long long)bytes, passes);
    const uint8_t* a = gpt_pixel(img, v, v3(0.25f, 0, 0));
    CHECK(a[1] > 200 && a[0] < 80, "realce no selecionado: %d %d %d", a[0], a[1], a[2]);
    const uint8_t* b = gpt_pixel(img, v, v3(0.25f, 0, 0.5f));
    CHECK(b[0] == 255 && b[1] == 0, "o outro fica como era: %d %d", b[0], b[1]);
    const uint8_t* c = gpt_pixel(img, v, v3(0.25f, 0, 1.0f));
    CHECK(c[1] > 200 && c[0] < 80, "e no último: %d %d", c[0], c[1]);
    // a hidden layer shows no highlight
    g->layers[0].hide = true;
    gpt_frame(gv, &s, v, NULL, false, img);
    CHECK(gpt_pixel(img, v, v3(0.25f, 0, 0))[1] == 128, "camada oculta: nada");
    G.overlay = -1;
    scene_clear(&s);
}

// G / R / S (slice M2) on the GPU: a step uploads the blocks of the selected strokes only, the highlight follows them,
// cancelling uploads nothing; then every stroke of 10 thousand moved, with the real upload (printed)
static void test_gpencil_xform_gpu(GpView* gv, const View3D* v) {
    static Scene s;
    scene_init_empty(&s);
    int o = scene_add_gpencil(&s, v3(0, 0, 0));
    int m = object_material(&s.objects[o], 0);
    s.materials[m].gp.stroke_rgba[0] = 1.0f; // red
    GpData* g = object_gpencil(&s, &s.objects[o]);
    gp_layer_frame_insert(&g->layers[0], 1, GP_KEY_KEYFRAME, NULL);
    gpt_line(g->layers[0].frames[0].drawing, 5, -1.0f, 0.5f, 0.0f, 0);
    for (int k = 1; k < 10000; k++) // far below the view
        gpt_line(g->layers[0].frames[0].drawing, 100, -1.0f, 0.02f, -50.0f - 0.001f * (float)k, 0);
    s.frame_current = 1;
    scene_update_world(&s);
    static uint8_t img[GPT_W * GPT_H * 4];
    G.overlay = o;
    GpDrawing* sel = gp_frame_drawing_sel_mutable(&g->layers[0].frames[0]);
    gp_drawing_sel_set(sel, 0, true);
    for (int i = 0; i < 3; i++) gpt_frame(gv, &s, v, NULL, false, i == 2 ? img : NULL);
    int blocks = g->layers[0].frames[0].drawing->block_count;
    GpEditXform x;
    CHECK(blocks > 100 && gp_edit_xform_begin(&x, &s, o, 1), "começa: %d blocos", blocks);
    int rebuilt = -1;
    uint64_t bytes = 0;
    for (int i = 1; i <= 3; i++) {
        mat4 xf = mat4_translate(v3(0, 0, 0.2f * (float)i));
        gp_edit_xform_set(&x, &s, &xf);
        gpt_frame(gv, &s, v, NULL, false, img);
        gp_view_stats(gv, &rebuilt, &bytes);
        CHECK(rebuilt == 1 && bytes > 0 && bytes < 1024 * 1024, "passo %d: só o bloco do selecionado: %d, %llu bytes", i,
              rebuilt, (unsigned long long)bytes);
    }
    const uint8_t* moved = gpt_pixel(img, v, v3(0.25f, 0, 0.6f));
    CHECK(moved[1] > 200 && moved[0] < 80, "o realce acompanha: %d %d %d", moved[0], moved[1], moved[2]);
    CHECK(gpt_pixel(img, v, v3(0.25f, 0, 0))[1] == 128, "e sai de onde estava");
    gp_edit_xform_end(&x, &s, false);
    gpt_frame(gv, &s, v, NULL, false, img);
    gp_view_stats(gv, &rebuilt, &bytes);
    CHECK(rebuilt == 0 && bytes == 0, "cancelar não envia nada: %d, %llu bytes", rebuilt, (unsigned long long)bytes);
    CHECK(gpt_pixel(img, v, v3(0.25f, 0, 0))[1] > 200, "de volta ao lugar");

    bool ring = true;
    for (int f = 0; f < TL_FRAMES_IN_FLIGHT; f++) {
        void* mapped = NULL;
        ring = ring && gpu_buffer_create(&G.ctx, &G.ring[f], NULL, GPT_RING_BYTES, VK_BUFFER_USAGE_TRANSFER_SRC_BIT) &&
               vkMapMemory(G.ctx.device, G.ring[f].memory, 0, VK_WHOLE_SIZE, 0, &mapped) == VK_SUCCESS;
        G.ring_map[f] = ring ? mapped : NULL;
    }
    CHECK(ring, "anel de envio");
    G.ring_frame = ~(uint64_t)0;
    gp_edit_select_all(&s, o, 1, 0);
    for (int i = 0; i < 3; i++) gpt_frame(gv, &s, v, NULL, false, img);
    double t0 = tl_time_seconds();
    for (int i = 0; i < 5; i++) gpt_frame(gv, &s, v, NULL, false, img);
    double still = (tl_time_seconds() - t0) * 1e3 / 5.0;
    CHECK(gp_edit_xform_begin(&x, &s, o, 1), "todos");
    t0 = tl_time_seconds();
    for (int i = 1; i <= 20; i++) {
        mat4 xf = mat4_translate(v3(0, 0, 0.001f * (float)i));
        gp_edit_xform_set(&x, &s, &xf);
        gpt_frame(gv, &s, v, NULL, false, img);
    }
    double step = (tl_time_seconds() - t0) * 1e3 / 20.0;
    gp_view_stats(gv, &rebuilt, &bytes);
    CHECK(rebuilt == blocks, "todos os blocos: %d de %d", rebuilt, blocks);
    printf("    G/R/S, 10 mil selecionados: quadro com envio real (set + montagem + envio + GPU + leitura) %.2f ms; "
           "parado %.2f ms; %.2f MiB por passo\n",
           step, still, (double)bytes / 1048576.0);
    gp_edit_xform_end(&x, &s, false);
    gpt_frame(gv, &s, v, NULL, false, NULL);
    vkDeviceWaitIdle(G.ctx.device);
    for (int f = 0; f < TL_FRAMES_IN_FLIGHT; f++) {
        G.ring_map[f] = NULL;
        gpu_buffer_destroy(&G.ctx, &G.ring[f]); // freeing the memory unmaps it
    }
    G.overlay = -1;
    scene_clear(&s);
}

static void test_gpencil_gpu(void) {
    printf("grease pencil: viewport\n");
    int live0 = gp_debug_live_drawings();
    test_gpencil_build();
    test_gpencil_build_block();
    test_gpencil_stroke_lines();
    CHECK(gp_debug_live_drawings() == live0, "sem vazamento no build");
    if (!gpt_gpu_init()) {
        printf("    (sem placa com fila gráfica: só a parte da CPU)\n");
        gpt_gpu_shutdown();
        return;
    }
    GpView* gv = gp_view_create(NULL, &G.ctx, G.pass);
    CHECK(gv != NULL, "pipeline");
    static Scene s;
    scene_init_empty(&s);
    int o = scene_add_gpencil(&s, v3(0, 0, 0));
    int m = object_material(&s.objects[o], 0);
    s.materials[m].gp.stroke_rgba[0] = 1.0f; // red
    GpData* g = object_gpencil(&s, &s.objects[o]);
    gp_layer_frame_insert(&g->layers[0], 1, GP_KEY_KEYFRAME, NULL);
    gpt_line(g->layers[0].frames[0].drawing, 5, -1.0f, 0.5f, 0.0f, 0);
    s.frame_current = 1;
    View3D v;
    gpt_small_view(&v);
    static uint8_t img[GPT_W * GPT_H * 4];
    int rebuilt = 0;
    uint64_t bytes = 0;
    if (gv) {
        gpt_frame(gv, &s, &v, NULL, false, img);
        gp_view_stats(gv, &rebuilt, &bytes);
        const uint8_t* p = gpt_pixel(img, &v, v3(0.25f, 0, 0));
        const uint8_t* q = gpt_pixel(img, &v, v3(0.25f, 0, 0.5f));
        CHECK(rebuilt == 1 && bytes > 0 && p[0] == 255 && p[1] == 0 && p[2] == 0, "a linha vermelha: %d %d %d", p[0], p[1], p[2]);
        CHECK(q[0] == 128 && q[1] == 128, "o fundo fica: %d %d", q[0], q[1]);
        gpt_frame(gv, &s, &v, NULL, false, NULL);
        gp_view_stats(gv, &rebuilt, &bytes);
        CHECK(rebuilt == 0 && bytes == 0, "nada mudou: nada refeito");

        // 10 frames of a drag of the layer's opacity, then of its tint: nothing rebuilt, nothing sent, the picture follows
        int made = 0;
        uint64_t sent = 0;
        for (int i = 1; i <= 10; i++) {
            g->layers[0].opacity = 1.0f - 0.05f * (float)i;
            gp_settings_changed(g);
            gpt_frame(gv, &s, &v, NULL, false, i == 10 ? img : NULL);
            gp_view_stats(gv, &rebuilt, &bytes);
            made += rebuilt, sent += bytes;
        }
        CHECK(made == 0 && sent == 0, "arrasto de opacidade: %d refeitos, %llu bytes", made, (unsigned long long)sent);
        p = gpt_pixel(img, &v, v3(0.25f, 0, 0));
        CHECK(abs(p[0] - 192) <= 2 && abs(p[1] - 64) <= 2, "meia opacidade na tela: %d %d", p[0], p[1]);
        g->layers[0].opacity = 1.0f;
        for (int i = 1; i <= 10; i++) {
            g->layers[0].tint[1] = 1.0f, g->layers[0].tint[3] = 0.1f * (float)i;
            gp_settings_changed(g);
            gpt_frame(gv, &s, &v, NULL, false, i == 10 ? img : NULL);
            gp_view_stats(gv, &rebuilt, &bytes);
            made += rebuilt, sent += bytes;
        }
        CHECK(made == 0 && sent == 0, "arrasto de tinta: %d refeitos, %llu bytes", made, (unsigned long long)sent);
        p = gpt_pixel(img, &v, v3(0.25f, 0, 0));
        CHECK(p[0] < 5 && p[1] == 255, "a tinta na tela: %d %d", p[0], p[1]);
        g->layers[0].tint[1] = 0.0f, g->layers[0].tint[3] = 0.0f;
        gp_settings_changed(g);

        // a failed upload keeps the old picture (the new one is complete before the old goes); the next frame retries
        gpt_frame(gv, &s, &v, NULL, false, NULL);
        gpt_line(gp_frame_drawing_mutable(&g->layers[0].frames[0]), 4, -1.0f, 0.4f, -0.5f, 0);
        G.fail_upload = true;
        gpt_frame(gv, &s, &v, NULL, false, img);
        G.fail_upload = false;
        CHECK(gpt_pixel(img, &v, v3(0.25f, 0, 0))[0] == 255 && gpt_pixel(img, &v, v3(0.25f, 0, 0))[1] == 0,
              "sem envio, o desenho de antes fica");
        gpt_frame(gv, &s, &v, NULL, false, img);
        CHECK(gpt_pixel(img, &v, v3(-0.4f, 0, -0.5f))[0] == 255 && gpt_pixel(img, &v, v3(-0.4f, 0, -0.5f))[1] == 0,
              "o quadro seguinte tenta de novo");
        gp_drawing_remove_stroke(gp_frame_drawing_mutable(&g->layers[0].frames[0]), 1);

        // two objects: another one with its own data and an Alt+D copy of the first moved down
        int o2 = scene_add_gpencil(&s, v3(0, 0, -1.0f));
        GpData* g2 = object_gpencil(&s, &s.objects[o2]);
        gp_layer_frame_insert(&g2->layers[0], 1, GP_KEY_KEYFRAME, NULL);
        gpt_line(g2->layers[0].frames[0].drawing, 5, -1.0f, 0.5f, 0.0f, 0);
        g = object_gpencil(&s, &s.objects[o]);
        scene_update_world(&s);
        gpt_frame(gv, &s, &v, NULL, false, img);
        gp_view_stats(gv, &rebuilt, &bytes);
        CHECK(gpt_pixel(img, &v, v3(0.25f, 0, -1.0f))[0] == 255 && gpt_pixel(img, &v, v3(0.25f, 0, 0))[0] == 255,
              "dois objetos");
        scene_select_only(&s, o2);
        scene_delete_selected(&s, NULL, 0);
        g = object_gpencil(&s, &s.objects[o]);
        gpt_frame(gv, &s, &v, NULL, false, img);
        CHECK(gpt_pixel(img, &v, v3(0.25f, 0, -1.0f))[0] == 128 && gpt_pixel(img, &v, v3(0.25f, 0, 0))[0] == 255,
              "um apagado, o outro fica");

        // drawing on it, a frame change, onion, undo: rebuilt, the old buffers and sets deferred
        static GpUndo step;
        CHECK(gp_undo_capture(&step, &s), "passo");
        for (int i = 0; i < 12; i++) { // more changes than frames in flight
            gpt_line(gp_frame_drawing_mutable(&g->layers[0].frames[0]), 4, -1.0f, 0.4f, 0.5f + 0.01f * (float)i, 0);
            gpt_frame(gv, &s, &v, NULL, false, i == 11 ? img : NULL);
            gp_view_stats(gv, &rebuilt, &bytes);
            if (rebuilt != 1) CHECK(false, "mudança %d refaz", i);
        }
        p = gpt_pixel(img, &v, v3(-0.4f, 0, 0.55f));
        CHECK(p[0] == 255 && p[1] < 40, "o traço novo aparece: %d %d", p[0], p[1]);
        gp_layer_frame_insert(&g->layers[0], 5, GP_KEY_KEYFRAME, NULL);
        gpt_line(g->layers[0].frames[1].drawing, 5, -1.0f, 0.5f, -0.8f, 0);
        s.frame_current = 5;
        gpt_frame(gv, &s, &v, NULL, false, img);
        CHECK(gpt_pixel(img, &v, v3(0.25f, 0, -0.8f))[0] == 255 && gpt_pixel(img, &v, v3(0.25f, 0, 0))[0] == 128,
              "outro quadro");
        gpt_frame(gv, &s, &v, NULL, true, img);
        p = gpt_pixel(img, &v, v3(0.25f, 0, 0));
        CHECK(p[1] > p[0] && p[1] != 128, "o fantasma de antes, verde: %d %d %d", p[0], p[1], p[2]);
        CHECK(gp_undo_restore(&step, &s), "desfazer");
        s.frame_current = 1;
        gpt_frame(gv, &s, &v, NULL, false, img);
        CHECK(gpt_pixel(img, &v, v3(-0.4f, 0, 0.55f))[0] == 128 && gpt_pixel(img, &v, v3(0.25f, 0, 0))[0] == 255,
              "desfeito na tela");
        gp_undo_free(&step);

        // the live stroke, growing past its buffer, over several frames
        GpLiveStroke ls;
        memset(&ls, 0, sizeof ls);
        ls.object = o;
        ls.count = 3000;
        ls.pts = malloc(sizeof *ls.pts * 3000);
        for (int i = 0; ls.pts && i < 3000; i++)
            ls.pts[i] = (GpPoint){ v3(-1.0f + (float)(i % 1000) * 0.002f, 0, 0.7f), 0.05f, 1.0f };
        ls.serial = 1;
        for (int i = 0; i < 4; i++) {
            ls.count = i < 2 ? 10 + 490 * i : 3000;
            gpt_frame(gv, &s, &v, &ls, false, img);
        }
        CHECK(gpt_pixel(img, &v, v3(0.25f, 0, 0.7f))[0] == 255, "o traço ao vivo aparece");
        gpt_frame(gv, &s, &v, NULL, false, img);
        CHECK(gpt_pixel(img, &v, v3(0.25f, 0, 0.7f))[0] == 128, "sem traço ao vivo");
        // closed (a Box or Circle being made): one more segment, from the last point back to the first
        GpPoint tri[3] = { { v3(-0.8f, 0, 0.45f), 0.05f, 1.0f }, { v3(0.8f, 0, 0.45f), 0.05f, 1.0f },
                           { v3(0.8f, 0, 0.85f), 0.05f, 1.0f } };
        GpLiveStroke shp = ls;
        shp.pts = tri, shp.count = 3;
        vec3 closing = v3(0.0f, 0, 0.65f); // the middle of the closing side
        uint32_t open_idx = 0;
        for (int closed = 0; closed < 2; closed++) {
            shp.cyclic = closed != 0;
            shp.serial = 100 + (uint64_t)closed;
            GpBuild lb;
            CHECK(gp_build_live(&s, &shp, &lb), "build ao vivo");
            if (!closed) open_idx = lb.idx_count;
            else CHECK(lb.idx_count == open_idx + 6 && lb.pt_count == 3 && (lb.pts[0].flags & GPGPU_CYCLIC) &&
                           lb.pts[0].other == 2 && lb.pts[2].other == 0,
                       "ao vivo fechado: %u índices (aberto %u)", lb.idx_count, open_idx);
            gp_build_free(&lb);
            gpt_frame(gv, &s, &v, &shp, false, img);
            CHECK((gpt_pixel(img, &v, closing)[0] == 255) == (closed != 0), "o lado que fecha (%d): %d", closed,
                  gpt_pixel(img, &v, closing)[0]);
        }
        free(ls.pts);

        // delete: the caches go, deferred
        scene_select_only(&s, o);
        scene_delete_selected(&s, NULL, 0);
        for (int i = 0; i < 5; i++) gpt_frame(gv, &s, &v, NULL, false, i == 4 ? img : NULL);
        CHECK(gpt_pixel(img, &v, v3(0.25f, 0, 0))[0] == 128, "apagado");
        test_gpencil_gpu_blocks(gv, &v);
        test_gpencil_selection_overlay(gv, &v);
        test_gpencil_xform_gpu(gv, &v);
        test_gpencil_layer_alpha(gv);
        test_gpencil_layer_views(gv);
        test_gpencil_layer_depth(gv);
        test_gpencil_in_front(gv, "camada");
        test_gpencil_layer_clears(gv);
        test_gpencil_live_order(gv);
        test_gpencil_layer_fallback();
        vkDeviceWaitIdle(G.ctx.device);
        gp_view_destroy(gv, &G.ctx);
    }
    scene_clear(&s);
    gpt_gpu_shutdown();
    const char* layers = getenv("VK_INSTANCE_LAYERS");
    uint32_t nl = 0;
    vkEnumerateInstanceLayerProperties(&nl, NULL);
    VkLayerProperties lp[128];
    if (nl > 128) nl = 128;
    vkEnumerateInstanceLayerProperties(&nl, lp);
    bool has = false;
    for (uint32_t i = 0; i < nl; i++) has |= strcmp(lp[i].layerName, "VK_LAYER_KHRONOS_validation") == 0;
    CHECK(!layers || !strstr(layers, "khronos_validation") || has, "a camada de validação pedida não existe");
    printf("    validação: %s, %d erro(s)\n", layers && layers[0] ? layers : "sem a camada", G.errors);
    CHECK(G.errors == 0, "erros de validação: %d", G.errors);
    CHECK(gp_debug_live_drawings() == live0, "sem vazamento: %d", gp_debug_live_drawings() - live0);
}

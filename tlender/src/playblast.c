#include "playblast.h"
#include "drawover.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "texgraph.h"
#include "app.h"
#include "app_audio.h"
#include "crashlog.h"
#include "i18n.h"
#include "imageout.h"
#include "io_common.h"
#include "platform.h"
#include "render.h"
#include "rt_engine.h"
#include "viewport_hash.h"
#include "videoout.h"
#include "ui.h"

#define PB_SLOT (RENDERER_VIEW_SLOTS - 1) // the renderer's view slot kept for the playblast (renderer.h)

static struct {
    bool running;
    int frame, start, end, saved, restore_frame;
    int w, h;
    bool video, camera;
    int camera_object;         // the still's camera (-1: the one filming)
    double rec_time;           // when the still was recorded
    OutputSettings out;
    VideoWriter* writer;
    char path[TL_PATH_MAX];    // the movie, or the last image written
    char first[TL_PATH_MAX];   // the first image (opened at the end)
    bool want, recorded;
    uint32_t rec_index;
    View3D view;
    // offscreen targets
    int gw, gh;
    VkImage color, depth, msaa;          // msaa: the multisampled color when the window has MSAA (color: its resolve)
    VkDeviceMemory color_mem, depth_mem, msaa_mem;
    VkImageView color_view, depth_view, msaa_view;
    VkSampleCountFlagBits samples; // of the targets made (the main pass's)
    VkRenderPass pass;
    VkFramebuffer fb;
    GpuBuffer readback;
    // A Rendered view of the Real-Time engine (sugestão #167): the frames drawn by a view of the engine of its own (its
    // scene converted as the viewport's: virtual textures, cluster levels), a few frames per scene frame with the
    // histories going on, as the viewport while it plays; read already through the color management
    struct RtView* rt;
    int rt_frames; // scene frames rendered so far (the first one warms the radiance cache longer)
} g_pb;

static void images_free(void);

void playblast_settings_default(PlayblastSettings* p) {
    memset(p, 0, sizeof *p);
    p->format = PB_FORMAT_OUTPUT;
    p->camera = true;
    p->percent = 100;
    p->preview = true;
    p->open_after = true;
    p->solid = true;
}

bool app_playblast_running(const App* app) {
    (void)app;
    return g_pb.running;
}

float app_playblast_progress(const App* app) {
    (void)app;
    if (!g_pb.running) return 0.0f;
    int n = g_pb.end - g_pb.start + 1;
    return n > 0 ? (float)g_pb.saved / (float)n : 0.0f;
}

// --- Offscreen targets ---------------------------------------------------------------------------------------------

static void free_targets(VkCtx* ctx) {
    if (ctx->device == VK_NULL_HANDLE) return;
    if (g_pb.fb) vkDestroyFramebuffer(ctx->device, g_pb.fb, NULL);
    if (g_pb.pass) vkDestroyRenderPass(ctx->device, g_pb.pass, NULL);
    if (g_pb.color_view) vkDestroyImageView(ctx->device, g_pb.color_view, NULL);
    if (g_pb.depth_view) vkDestroyImageView(ctx->device, g_pb.depth_view, NULL);
    if (g_pb.msaa_view) vkDestroyImageView(ctx->device, g_pb.msaa_view, NULL);
    if (g_pb.msaa) vkDestroyImage(ctx->device, g_pb.msaa, NULL);
    if (g_pb.msaa_mem) vkFreeMemory(ctx->device, g_pb.msaa_mem, NULL);
    g_pb.msaa_view = VK_NULL_HANDLE;
    g_pb.msaa = VK_NULL_HANDLE;
    g_pb.msaa_mem = VK_NULL_HANDLE;
    if (g_pb.color) vkDestroyImage(ctx->device, g_pb.color, NULL);
    if (g_pb.depth) vkDestroyImage(ctx->device, g_pb.depth, NULL);
    if (g_pb.color_mem) vkFreeMemory(ctx->device, g_pb.color_mem, NULL);
    if (g_pb.depth_mem) vkFreeMemory(ctx->device, g_pb.depth_mem, NULL);
    if (g_pb.readback.buffer) gpu_buffer_destroy(ctx, &g_pb.readback);
    g_pb.fb = VK_NULL_HANDLE;
    g_pb.pass = VK_NULL_HANDLE;
    g_pb.color_view = g_pb.depth_view = VK_NULL_HANDLE;
    g_pb.color = g_pb.depth = VK_NULL_HANDLE;
    g_pb.color_mem = g_pb.depth_mem = VK_NULL_HANDLE;
    memset(&g_pb.readback, 0, sizeof g_pb.readback);
    g_pb.gw = g_pb.gh = 0;
}

static bool make_image(VkCtx* ctx, VkFormat fmt, VkImageUsageFlags usage, VkImageAspectFlags aspect, int w, int h,
                       VkSampleCountFlagBits samples, VkImage* img,
                       VkDeviceMemory* mem, VkImageView* view) {
    VkImageCreateInfo ii = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    ii.imageType = VK_IMAGE_TYPE_2D;
    ii.format = fmt;
    ii.extent.width = (uint32_t)w;
    ii.extent.height = (uint32_t)h;
    ii.extent.depth = 1;
    ii.mipLevels = 1;
    ii.arrayLayers = 1;
    ii.samples = samples;
    ii.tiling = VK_IMAGE_TILING_OPTIMAL;
    ii.usage = usage;
    ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(ctx->device, &ii, NULL, img) != VK_SUCCESS) return false;
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(ctx->device, *img, &req);
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = vkctx_find_memory(ctx, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (vkAllocateMemory(ctx->device, &ai, NULL, mem) != VK_SUCCESS) return false;
    vkBindImageMemory(ctx->device, *img, *mem, 0);
    VkImageViewCreateInfo vi = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    vi.image = *img;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = fmt;
    vi.subresourceRange.aspectMask = aspect;
    vi.subresourceRange.levelCount = 1;
    vi.subresourceRange.layerCount = 1;
    return vkCreateImageView(ctx->device, &vi, NULL, view) == VK_SUCCESS;
}

// A render pass compatible with the main one (same formats and samples: the renderer's pipelines draw in it), whose
// color ends ready to be copied out.
// The readback buffer in cached host memory: reading the frame back from uncached (write-combined) memory took
// ~560 ms per 1080p frame on the CPU; cached it is a plain memory read. Without such a memory type, the usual buffer.
static bool create_readback(VkCtx* ctx, VkDeviceSize size) {
    memset(&g_pb.readback, 0, sizeof g_pb.readback);
    VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    bi.size = size;
    bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(ctx->device, &bi, NULL, &g_pb.readback.buffer) != VK_SUCCESS) return false;
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(ctx->device, g_pb.readback.buffer, &req);
    VkPhysicalDeviceMemoryProperties mem;
    vkGetPhysicalDeviceMemoryProperties(ctx->gpu, &mem);
    const VkMemoryPropertyFlags want =
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    uint32_t type = UINT32_MAX;
    for (uint32_t i = 0; i < mem.memoryTypeCount && type == UINT32_MAX; i++)
        if ((req.memoryTypeBits & (1u << i)) && (mem.memoryTypes[i].propertyFlags & want) == want) type = i;
    if (type == UINT32_MAX) {
        vkDestroyBuffer(ctx->device, g_pb.readback.buffer, NULL);
        return gpu_buffer_create(ctx, &g_pb.readback, NULL, size, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    }
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = type;
    if (vkAllocateMemory(ctx->device, &ai, NULL, &g_pb.readback.memory) != VK_SUCCESS ||
        vkBindBufferMemory(ctx->device, g_pb.readback.buffer, g_pb.readback.memory, 0) != VK_SUCCESS) {
        if (g_pb.readback.memory) vkFreeMemory(ctx->device, g_pb.readback.memory, NULL);
        vkDestroyBuffer(ctx->device, g_pb.readback.buffer, NULL);
        memset(&g_pb.readback, 0, sizeof g_pb.readback);
        return false;
    }
    g_pb.readback.size = size;
    return true;
}

static bool make_targets(VkCtx* ctx, int w, int h) {
    if (g_pb.gw == w && g_pb.gh == h && g_pb.fb && g_pb.samples == ctx->samples) return true;
    vkDeviceWaitIdle(ctx->device);
    free_targets(ctx);
    // The render pass is the main one's twin (the renderer's pipelines draw in it: the same attachments, samples and
    // dependency), with the color ending ready to be copied out. With the window's MSAA (vkctx.c), the samples go to
    // multisampled color and depth images and resolve into g_pb.color, the image read back.
    VkSampleCountFlagBits samples = ctx->samples;
    bool msaa = samples > VK_SAMPLE_COUNT_1_BIT;
    g_pb.samples = samples;
    if (!make_image(ctx, ctx->color_format, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                    VK_IMAGE_ASPECT_COLOR_BIT, w, h, VK_SAMPLE_COUNT_1_BIT, &g_pb.color, &g_pb.color_mem, &g_pb.color_view) ||
        !make_image(ctx, ctx->depth_format, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_IMAGE_ASPECT_DEPTH_BIT, w, h, samples,
                    &g_pb.depth, &g_pb.depth_mem, &g_pb.depth_view) ||
        (msaa && !make_image(ctx, ctx->color_format, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, VK_IMAGE_ASPECT_COLOR_BIT, w, h, samples,
                             &g_pb.msaa, &g_pb.msaa_mem, &g_pb.msaa_view))) {
        free_targets(ctx);
        return false;
    }
    VkAttachmentDescription att[3] = { 0 };
    att[0].format = ctx->color_format;
    att[0].samples = samples;
    att[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    att[0].storeOp = msaa ? VK_ATTACHMENT_STORE_OP_DONT_CARE : VK_ATTACHMENT_STORE_OP_STORE;
    att[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    att[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    att[0].finalLayout = msaa ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    att[1] = att[0];
    att[1].format = ctx->depth_format;
    att[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    att[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    att[2] = att[0]; // MSAA: the resolve, the image read back
    att[2].samples = VK_SAMPLE_COUNT_1_BIT;
    att[2].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att[2].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    att[2].finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    VkAttachmentReference cref = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkAttachmentReference dref = { 1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };
    VkAttachmentReference rref = { 2, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sub = { 0 };
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = 1;
    sub.pColorAttachments = &cref;
    sub.pResolveAttachments = msaa ? &rref : NULL;
    sub.pDepthStencilAttachment = &dref;
    VkSubpassDependency dep = { 0 }; // the main pass's (vkctx.c); the copy out has its own barrier (app_playblast_record)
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
    if (vkCreateRenderPass(ctx->device, &rp, NULL, &g_pb.pass) != VK_SUCCESS) {
        free_targets(ctx);
        return false;
    }
    VkImageView views[3] = { msaa ? g_pb.msaa_view : g_pb.color_view, g_pb.depth_view, g_pb.color_view };
    VkFramebufferCreateInfo fi = { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
    fi.renderPass = g_pb.pass;
    fi.attachmentCount = msaa ? 3 : 2;
    fi.pAttachments = views;
    fi.width = (uint32_t)w;
    fi.height = (uint32_t)h;
    fi.layers = 1;
    if (vkCreateFramebuffer(ctx->device, &fi, NULL, &g_pb.fb) != VK_SUCCESS ||
        !create_readback(ctx, (VkDeviceSize)w * h * 4)) {
        free_targets(ctx);
        return false;
    }
    g_pb.gw = w;
    g_pb.gh = h;
    return true;
}

void app_playblast_shutdown(App* app) {
    images_free();
    free_targets(&app->vk);
}

// --- The run ---------------------------------------------------------------------------------------------------------

static int g_shot_camera(void);

// The view the frame is drawn from: the copy taken at the start, through the camera of this frame when asked, no
// overlays nor gizmos, Rendered played as Material Preview.
static View3D frame_view(App* app) {
    View3D v = g_pb.view;
    v.ov.show = false;
    v.gz.show = false;
    v.show_grid = false;
    v.modal = MODAL_NONE;
    v.nav = NAV_NONE;
    v.side.open = false;
    if (v.shading == VP_RENDERED) v.shading = VP_MATERIAL;
    if (g_pb.camera) {
        app_view_camera_object_into(app, &v, g_shot_camera());
        v.cam_exact = true;
    }
    if (g_shot_camera() >= 0) { // the virtual camera's monitor on the phone: of the overlays, only the focus plane and the
        bool focus = g_pb.view.ov.show && g_pb.view.ov.camera_focus; // depth of field's limits (where it is sharp), as
        bool limits = g_pb.view.ov.show && g_pb.view.ov.camera_dof_limits; // the 3D view's options say
        memset(&v.ov, 0, sizeof v.ov);
        v.ov.show = focus || limits;
        v.ov.camera_focus = focus;
        v.ov.camera_dof_limits = limits;
        v.ov.camera_focus_only = true; // without the lights, empties and other cameras of the Extras
        v.show_bones = false;
    }
    view3d_set_rect(&v, 0.0f, 0.0f, (float)g_pb.w, (float)g_pb.h, 1.0f, 1.0f);
    view3d_update(&v);
    return v;
}

// The images are written in background threads, a few frames at a time: compressing a 1080p PNG takes ~250 ms on
// one core, the frame itself a few ms. A ring of slots; a busy slot is waited for before it takes a new frame.
enum { PB_IMG_MAX = 8 };
typedef struct PbImage {
    TlThread* thread;
    uint8_t* rgba;
    int w, h;
    char path[TL_PATH_MAX];
    OutputSettings out;
    bool ok;
    char err[192];
} PbImage;
static PbImage g_img[PB_IMG_MAX];
static int g_img_next;

static float srgb_to_linear(float c) { return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f); }

static int image_worker(void* arg) {
    PbImage* j = arg;
    size_t n = (size_t)j->w * j->h;
    float* display = malloc(n * 3 * sizeof(float));
    float* linear = malloc(n * 3 * sizeof(float));
    j->ok = false;
    if (!display || !linear) {
        snprintf(j->err, sizeof j->err, "%s", "Memória insuficiente.");
    } else {
        float lut[256];
        for (int i = 0; i < 256; i++) lut[i] = srgb_to_linear(i / 255.0f);
        for (size_t i = 0; i < n; i++)
            for (int c = 0; c < 3; c++) {
                display[i * 3 + c] = j->rgba[i * 4 + c] / 255.0f;
                linear[i * 3 + c] = lut[j->rgba[i * 4 + c]];
            }
        OutImage im = { j->w, j->h, linear, display, NULL, "ViewLayer" };
        j->ok = image_write(j->path, &im, &j->out, j->err, sizeof j->err);
    }
    free(display);
    free(linear);
    return 0;
}

static bool image_join(PbImage* j, char* err, size_t cap) {
    if (!j->thread) return true;
    tl_thread_join(j->thread);
    j->thread = NULL;
    if (!j->ok && err && !err[0]) snprintf(err, cap, "%s", j->err[0] ? j->err : "Erro ao salvar");
    return j->ok;
}

// Waits for every image in flight (the end of the playblast); false with the first error.
static bool images_join_all(char* err, size_t cap) {
    bool ok = true;
    for (int i = 0; i < PB_IMG_MAX; i++) ok = image_join(&g_img[i], err, cap) && ok;
    return ok;
}

static void images_free(void) {
    images_join_all(NULL, 0);
    for (int i = 0; i < PB_IMG_MAX; i++) {
        free(g_img[i].rgba);
        g_img[i].rgba = NULL;
    }
    g_img_next = 0;
}

static void finish(App* app, bool cancelled, const char* error) {
    char err[192] = "";
    if (g_pb.writer && !video_close(g_pb.writer, err, sizeof err) && !error) error = err;
    if (!images_join_all(err, sizeof err) && !error) error = err; // the images still being written
    images_free();
    if (g_pb.rt) rt_view_wait(g_pb.rt), rt_view_idle(g_pb.rt), rt_view_free(g_pb.rt);
    g_pb.rt = NULL;
    g_pb.writer = NULL;
    g_pb.running = false;
    g_pb.want = g_pb.recorded = false;
    app_set_frame(app, g_pb.restore_frame);
    if (error) {
        app_set_status(app, TR("Playblast interrompido: %s"), TR(error));
        return;
    }
    if (cancelled) {
        app_set_status(app, TR("Playblast cancelado: %d quadro(s) em %s"), g_pb.saved, g_pb.path);
        return;
    }
    app_set_status(app, TR("Playblast concluído: %d quadros em %s"), g_pb.saved, g_pb.path);
    if (app->playblast.open_after && g_pb.saved > 0) crash_open_file(g_pb.video ? g_pb.path : g_pb.first);
}

void app_playblast_cancel(App* app) {
    if (g_pb.running) finish(app, true, NULL);
}

static bool make_dirs(const char* path) {
    char dir[TL_PATH_MAX];
    snprintf(dir, sizeof dir, "%s", path);
    char* last = NULL;
    for (char* p = dir; *p; p++)
        if (*p == '/' || *p == '\\') last = p;
    if (!last) return true;
    *last = '\0';
    for (char* p = dir; *p; p++)
        if ((*p == '/' || *p == '\\') && p > dir && p[-1] != ':') {
            char c = *p;
            *p = '\0';
            io_make_dir(dir);
            *p = c;
        }
    return io_make_dir(dir);
}

bool app_playblast_start(App* app) {
    if (g_pb.running) return false;
    Scene* s = &app->scene;
    const PlayblastSettings* p = &app->playblast;
    g_pb.camera = p->camera && render_find_camera(s) >= 0;
    if (p->camera && !g_pb.camera) app_set_status(app, TR("A cena não tem câmera: o playblast usa a vista"));
    float pct = (float)(p->percent > 0 ? p->percent : 100) / 100.0f;
    int w, h;
    if (g_pb.camera) {
        w = (int)lroundf((float)(s->render.res_x * s->render.res_percent / 100) * pct);
        h = (int)lroundf((float)(s->render.res_y * s->render.res_percent / 100) * pct);
    } else {
        w = (int)lroundf(app->view.w * app->view.fb_scale_x * pct);
        h = (int)lroundf(app->view.h * app->view.fb_scale_y * pct);
    }
    int maxd = (int)app->vk.gpu_props.limits.maxImageDimension2D;
    if (maxd <= 0) maxd = 8192;
    if (w > maxd) w = maxd;
    if (h > maxd) h = maxd;
    w &= ~1; // even sizes for the movie encoders
    h &= ~1;
    if (w < 16 || h < 16) {
        app_set_status(app, "%s", TR("Playblast: tamanho pequeno demais"));
        return false;
    }
    g_pb.out = s->render.out;
    bool video = p->format == PB_FORMAT_VIDEO || (p->format == PB_FORMAT_OUTPUT && imf_is_video(g_pb.out.file_format));
    if (video && !imf_is_video(g_pb.out.file_format)) { // a movie while the Output saves images: H.264 in MPEG-4
        g_pb.out.file_format = IMF_FFMPEG;
        g_pb.out.video_container = VID_MPEG4;
        g_pb.out.video_codec = VCODEC_H264;
    }
    if (!video && (p->format == PB_FORMAT_IMAGES || imf_is_float(g_pb.out.file_format))) {
        g_pb.out.file_format = IMF_PNG; // the viewport's colors are display ones: 8-bit images
        g_pb.out.color_mode = IMC_RGB;
        g_pb.out.color_depth = 8;
    }
    output_settings_validate(&g_pb.out);
    if (video) {
        const char* why = NULL;
        if (video_backend(g_pb.out.video_container, g_pb.out.video_codec, &why) == VBACK_NONE) {
            app_set_status(app, "%s", TR(why ? why : "Formato de vídeo indisponível"));
            return false;
        }
    }
    int start = s->frame_start, end = s->frame_end;
    if (p->preview && s->use_preview) start = s->preview_start, end = s->preview_end;
    if (end < start) end = start;
    char dir[TL_PATH_MAX];
    app_output_base_dir(app, dir, sizeof dir);
    if (video) output_movie_path(&g_pb.out, dir, start, end, video_extension(g_pb.out.video_container), g_pb.path, sizeof g_pb.path);
    else output_frame_path(&g_pb.out, dir, start, g_pb.path, sizeof g_pb.path);
    snprintf(g_pb.first, sizeof g_pb.first, "%s", g_pb.path);
    make_dirs(g_pb.path);
    g_pb.w = w;
    g_pb.h = h;
    g_pb.video = video;
    g_pb.start = start;
    g_pb.end = end;
    g_pb.frame = start;
    g_pb.saved = 0;
    g_pb.restore_frame = s->frame_current;
    g_pb.view = app->view;
    g_pb.writer = NULL;
    g_pb.rt = NULL;
    g_pb.rt_frames = 0;
    if (app->view.shading == VP_RENDERED && s->render.engine == RENDER_ENGINE_REALTIME && app->gpu_dev_ok) {
        char err[192] = "";
        g_pb.rt = rt_view_create(&app->gpu_dev, err, sizeof err); // NULL: Material Preview as before
        if (!g_pb.rt) app_set_status(app, TR("Playblast: o Tempo real não abriu (%s); vai pela Prévia do material"), TR(err));
    }
    g_pb.running = true;
    g_pb.recorded = false;
    g_pb.want = true;
    app->playing = false;
    app_set_frame(app, start);
    texgraph_live_sync(&app->scene);
    return true;
}

// The pixels of the copied image as RGBA, top row first (the swapchain's format may be BGRA).
static bool read_pixels(App* app, uint8_t* rgba) {
    VkCtx* ctx = &app->vk;
    void* map = NULL;
    if (vkMapMemory(ctx->device, g_pb.readback.memory, 0, (VkDeviceSize)g_pb.w * g_pb.h * 4, 0, &map) != VK_SUCCESS) return false;
    const uint8_t* src = map;
    bool bgra = ctx->color_format == VK_FORMAT_B8G8R8A8_UNORM || ctx->color_format == VK_FORMAT_B8G8R8A8_SRGB;
    size_t n = (size_t)g_pb.w * g_pb.h;
    for (size_t i = 0; i < n; i++) {
        rgba[i * 4 + 0] = bgra ? src[i * 4 + 2] : src[i * 4 + 0];
        rgba[i * 4 + 1] = src[i * 4 + 1];
        rgba[i * 4 + 2] = bgra ? src[i * 4 + 0] : src[i * 4 + 2];
        rgba[i * 4 + 3] = 255;
    }
    vkUnmapMemory(ctx->device, g_pb.readback.memory);
    return true;
}


// TLENDER_PLAYBLAST_PROFILE=<file>: the time of each step per frame (measuring the playblast's speed)
static void prof(const char* what, double t0) {
    static FILE* f;
    static int tried;
    if (!tried) {
        tried = 1;
        const char* p = getenv("TLENDER_PLAYBLAST_PROFILE");
        if (p && *p) f = fopen(p, "w");
    }
    if (f) fprintf(f, "%.1f %d %s %.2f ms\n", tl_time_seconds() * 1000.0, g_pb.frame, what, (tl_time_seconds() - t0) * 1000.0), fflush(f);
}

static bool save_frame(App* app, const uint8_t* rgba, char* err, size_t cap) {
    if (g_pb.video) {
        if (!g_pb.writer) { // opened on the first frame, with the scene's sound over the range
            Scene* s = &app->scene;
            int64_t an = 0;
            float* sound = NULL;
            int arate = video_audio_rate_used(&g_pb.out), ach = g_pb.out.audio_channels == 1 ? 1 : 2;
            if (video_audio_codec_used(&g_pb.out) != ACODEC_NONE && app_audio_has_sound(app))
                sound = app_audio_render_range(app, g_pb.start, g_pb.end, arate, ach, &an);
            VideoAudio track = { sound, an, arate, ach };
            g_pb.writer = video_open_av(g_pb.path, &g_pb.out, g_pb.w, g_pb.h, s->fps, sound ? &track : NULL, err, cap);
            free(sound);
            if (!g_pb.writer) return false;
        }
        return video_write_frame(g_pb.writer, rgba, err, cap);
    }
    char dir[TL_PATH_MAX];
    app_output_base_dir(app, dir, sizeof dir);
    output_frame_path(&g_pb.out, dir, g_pb.frame, g_pb.path, sizeof g_pb.path);
    PbImage* j = &g_img[g_img_next];
    if (!image_join(j, err, cap)) return false;
    size_t bytes = (size_t)g_pb.w * g_pb.h * 4;
    if (!j->rgba || j->w != g_pb.w || j->h != g_pb.h) {
        free(j->rgba);
        j->rgba = malloc(bytes);
        if (!j->rgba) {
            snprintf(err, cap, "%s", "Memória insuficiente.");
            return false;
        }
    }
    memcpy(j->rgba, rgba, bytes);
    j->w = g_pb.w;
    j->h = g_pb.h;
    j->out = g_pb.out;
    j->err[0] = '\0';
    snprintf(j->path, sizeof j->path, "%s", g_pb.path);
    g_img_next = (g_img_next + 1) % PB_IMG_MAX;
    j->thread = tl_thread_start(image_worker, j);
    if (j->thread) return true;
    image_worker(j); // no thread: right here
    if (!j->ok) snprintf(err, cap, "%s", j->err);
    return j->ok;
}

// The frame through the Real-Time engine (a Rendered view of it): the scene synced to this frame, a few frames rendered
// with the histories going on (the TSR and the denoisers settle on the pose; the first scene frame warms the radiance
// cache), the display image read. False: it failed (err).
static bool rt_frame(App* app, uint8_t* rgba, char* err, size_t cap) {
    Scene* s = &app->scene;
    const RenderSettings* rs = &s->render;
    RenderCamera cam;
    View3D v = frame_view(app);
    int ci = g_pb.camera ? render_find_camera(s) : -1;
    if (ci >= 0) render_camera_from_scene(s, ci, g_pb.w, g_pb.h, &cam);
    else vp_camera_from_view(&v, &cam);
    cam.width = g_pb.w, cam.height = g_pb.h;
    RtSyncInfo si;
    if (!rt_view_sync(g_pb.rt, s, &cam, &si, err, cap)) return false;
    RtFrameParams fp;
    memset(&fp, 0, sizeof fp);
    fp.cam = cam;
    fp.set = rs->rt;
    fp.view = render_color_view(rs);
    fp.scene = s;
    fp.view_mode = g_pb.view.shade.rt_view;
    bool mb = rs->motion_blur && rs->mb_shutter > 1e-4f;
    int frames = g_pb.rt_frames == 0 || si.rebuilt ? 24 : 6, drawn = 0;
    double t0 = tl_time_seconds();
    while (drawn < frames && tl_time_seconds() - t0 < 120.0) { // the shading module may still be compiling
        if (mb) { // the velocities of one frame of the animation, then they hold on the repeats
            fp.mb_update = drawn == 0 && g_pb.rt_frames > 0 ? 1 : drawn == 0 ? 2 : 0;
            fp.mb_scale = fp.mb_update == 2 ? 0.0f : rs->mb_shutter;
            fp.mb_camera = ci >= 0;
        }
        if (rt_view_frame(g_pb.rt, &fp)) drawn++;
        else tl_sleep_seconds(0.005);
    }
    rt_view_wait(g_pb.rt);
    if (drawn < frames) {
        snprintf(err, cap, "%s", "O Tempo real não terminou o quadro");
        return false;
    }
    rt_view_read_ldr(g_pb.rt, rgba);
    for (size_t i = 0, n = (size_t)g_pb.w * g_pb.h; i < n; i++) rgba[i * 4 + 3] = 255;
    g_pb.rt_frames++;
    return true;
}

void app_playblast_tick(App* app) {
    if (!g_pb.running) return;
    if (igIsKeyPressed_Bool(ImGuiKey_Escape, false)) {
        app_playblast_cancel(app);
        return;
    }
    if (g_pb.rt) { // the Real-Time engine draws it here (the scene was evaluated for this frame after the last tick)
        g_pb.want = false;
        uint8_t* px = malloc((size_t)g_pb.w * g_pb.h * 4);
        char rerr[192] = "";
        double tr = tl_time_seconds();
        bool ok = px && rt_frame(app, px, rerr, sizeof rerr);
        prof("realtime", tr);
        if (!ok) {
            free(px);
            finish(app, false, rerr[0] ? rerr : "Memória insuficiente.");
            return;
        }
        const Drawover* dov = app->scene.drawover;
        if (dov && dov->in_playblast) drawover_render_rgba(dov, g_pb.frame, px, g_pb.w, g_pb.h);
        ok = save_frame(app, px, rerr, sizeof rerr);
        free(px);
        if (!ok) {
            finish(app, false, rerr[0] ? rerr : "Erro ao salvar");
            return;
        }
        g_pb.saved++;
        if (g_pb.frame >= g_pb.end) {
            finish(app, false, NULL);
            return;
        }
        g_pb.frame++;
        app_set_frame(app, g_pb.frame);
        texgraph_live_sync(&app->scene);
        return;
    }
    if (!g_pb.recorded) {
        g_pb.want = true;
        return;
    }
    VkCtx* ctx = &app->vk;
    double t0 = tl_time_seconds();
    vkWaitForFences(ctx->device, 1, &ctx->in_flight[g_pb.rec_index], VK_TRUE, UINT64_MAX);
    prof("fence", t0);
    g_pb.recorded = false;
    uint8_t* rgba = malloc((size_t)g_pb.w * g_pb.h * 4);
    char err[192] = "";
    t0 = tl_time_seconds();
    bool read = rgba && read_pixels(app, rgba);
    prof("read", t0);
    if (!read) {
        free(rgba);
        finish(app, false, "Memória insuficiente.");
        return;
    }
    const Drawover* dov = app->scene.drawover; // AN-D: the 2D drawings over the frame (the image is the camera's frame or the view)
    if (dov && dov->in_playblast) drawover_render_rgba(dov, g_pb.frame, rgba, g_pb.w, g_pb.h);
    t0 = tl_time_seconds();
    bool ok = save_frame(app, rgba, err, sizeof err);
    prof("save", t0);
    free(rgba);
    if (!ok) {
        finish(app, false, err[0] ? err : "Erro ao salvar");
        return;
    }
    g_pb.saved++;
    if (g_pb.frame >= g_pb.end) {
        finish(app, false, NULL);
        return;
    }
    g_pb.frame++;
    t0 = tl_time_seconds();
    app_set_frame(app, g_pb.frame);
    texgraph_live_sync(&app->scene); // the frame's Texture Graph images, not the last finished ones
    prof("set_frame", t0);
    g_pb.want = true;
}

// --- One still of the view (the MCP server's capture_viewport): the same offscreen drawing, one frame ---------------

static struct {
    bool active, failed;
    int camera; // the camera object (-1: the one filming)
} g_shot = { .camera = -1 };

static int g_shot_camera(void) { return g_shot.active && !g_pb.running ? g_shot.camera : -1; }

bool app_viewshot_start_camera(App* app, int max_size, int camera, char* err, size_t cap) {
    if (!app_viewshot_start(app, max_size, true, err, cap)) return false;
    g_shot.camera = camera;
    return true;
}

bool app_viewshot_start(App* app, int max_size, bool camera, char* err, size_t cap) {
    if (g_pb.running || g_shot.active) {
        snprintf(err, cap, "%s", g_pb.running ? "a playblast is running" : "a capture is running");
        return false;
    }
    Scene* s = &app->scene;
    if (camera && render_find_camera(s) < 0) {
        snprintf(err, cap, "%s", "the scene has no camera");
        return false;
    }
    float w, h;
    if (camera) {
        w = (float)(s->render.res_x * s->render.res_percent / 100);
        h = (float)(s->render.res_y * s->render.res_percent / 100);
    } else {
        w = app->view.w * app->view.fb_scale_x;
        h = app->view.h * app->view.fb_scale_y;
    }
    if (w < 16 || h < 16) {
        snprintf(err, cap, "%s", "the 3D viewport is too small (or hidden)");
        return false;
    }
    float k = max_size > 0 && (w > max_size || h > max_size) ? (float)max_size / fmaxf(w, h) : 1.0f;
    g_pb.w = (int)lroundf(w * k) & ~1;
    g_pb.h = (int)lroundf(h * k) & ~1;
    if (g_pb.w < 16) g_pb.w = 16;
    if (g_pb.h < 16) g_pb.h = 16;
    g_pb.camera = camera;
    g_pb.view = app->view;
    g_pb.frame = s->frame_current;
    g_pb.recorded = false;
    g_pb.want = true;
    g_shot.active = true;
    g_shot.failed = false;
    g_shot.camera = -1;
    return true;
}

int app_viewshot_poll(App* app, uint8_t** rgba, int* w, int* h, char* err, size_t cap) {
    if (!g_shot.active) {
        snprintf(err, cap, "%s", "no capture running");
        return -1;
    }
    if (g_shot.failed) {
        g_shot.active = false;
        snprintf(err, cap, "%s", "no video memory for the capture");
        return -1;
    }
    if (!g_pb.recorded) {
        g_pb.frame = app->scene.frame_current; // the scene may have moved meanwhile: this frame
        g_pb.want = true;
        return 0;
    }
    VkCtx* ctx = &app->vk;
    if (g_shot.camera >= 0 && vkGetFenceStatus(ctx->device, ctx->in_flight[g_pb.rec_index]) == VK_NOT_READY &&
        tl_time_seconds() - g_pb.rec_time < 0.25)
        return 0; // the monitor's still: the GPU is still on that frame, the next UI frame looks again
    vkWaitForFences(ctx->device, 1, &ctx->in_flight[g_pb.rec_index], VK_TRUE, UINT64_MAX);
    g_pb.recorded = false;
    g_shot.active = false;
    uint8_t* px = malloc((size_t)g_pb.w * g_pb.h * 4);
    if (!px || !read_pixels(app, px)) {
        free(px);
        snprintf(err, cap, "%s", "out of memory");
        return -1;
    }
    *rgba = px;
    *w = g_pb.w;
    *h = g_pb.h;
    return 1;
}

void app_playblast_record(App* app, VkCommandBuffer cmd) {
    if ((!g_pb.running && !g_shot.active) || !g_pb.want || app->scene.frame_current != g_pb.frame) return;
    if (g_pb.running && g_pb.rt) return; // the Real-Time engine draws it (rt_frame)
    prof("record", tl_time_seconds());
    VkCtx* ctx = &app->vk;
    if (!make_targets(ctx, g_pb.w, g_pb.h)) {
        if (g_shot.active) {
            g_shot.failed = true;
            g_pb.want = false;
            return;
        }
        finish(app, false, "Sem memória de vídeo para o playblast");
        return;
    }
    View3D v = frame_view(app);
    EditOverlay e;
    memset(&e, 0, sizeof e);
    e.mode = MODE_OBJECT;
    e.object = -1;
    e.paint_armature = -1;
    e.pick_bone = -1;
    e.ui_scale = 1.0f;
    e.outline_width = 1.0f;
    VkExtent2D saved = ctx->extent; // the views clip to the frame's extent: the offscreen image's here
    ctx->extent.width = (uint32_t)g_pb.w;
    ctx->extent.height = (uint32_t)g_pb.h;
    renderer_view_prepass(&app->renderer, ctx, cmd, &app->scene, &v, PB_SLOT, &e);
    VkClearValue clears[2];
    memset(clears, 0, sizeof clears);
    clears[0].color.float32[0] = ctx->clear_color[0];
    clears[0].color.float32[1] = ctx->clear_color[1];
    clears[0].color.float32[2] = ctx->clear_color[2];
    clears[0].color.float32[3] = 1.0f;
    clears[1].depthStencil.depth = 1.0f;
    VkRenderPassBeginInfo rp = { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
    rp.renderPass = g_pb.pass;
    rp.framebuffer = g_pb.fb;
    rp.renderArea.extent = ctx->extent;
    rp.clearValueCount = 2;
    rp.pClearValues = clears;
    vkCmdBeginRenderPass(cmd, &rp, VK_SUBPASS_CONTENTS_INLINE);
    renderer_draw(&app->renderer, ctx, cmd, &app->scene, &v, &e, PB_SLOT, NULL);
    vkCmdEndRenderPass(cmd);
    ctx->extent = saved;
    { // the drawn (or resolved) color, written by the pass, before the copy reads it
        VkImageMemoryBarrier ib = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
        ib.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        ib.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        ib.oldLayout = ib.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        ib.srcQueueFamilyIndex = ib.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        ib.image = g_pb.color;
        ib.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        ib.subresourceRange.levelCount = ib.subresourceRange.layerCount = 1;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0,
                             NULL, 1, &ib);
    }
    VkBufferImageCopy region = { 0 };
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.layerCount = 1;
    region.imageExtent.width = (uint32_t)g_pb.w;
    region.imageExtent.height = (uint32_t)g_pb.h;
    region.imageExtent.depth = 1;
    vkCmdCopyImageToBuffer(cmd, g_pb.color, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g_pb.readback.buffer, 1, &region);
    VkBufferMemoryBarrier b = { VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER };
    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.buffer = g_pb.readback.buffer;
    b.size = VK_WHOLE_SIZE;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, NULL, 1, &b, 0, NULL);
    g_pb.want = false;
    g_pb.recorded = true;
    g_pb.rec_index = ctx->frame;
    g_pb.rec_time = tl_time_seconds();
}

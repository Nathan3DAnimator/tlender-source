// NVIDIA DLSS through NGX on the app's Vulkan device: Super Resolution (DLSS-SR: temporal upscaling and anti-aliasing)
// and Ray Reconstruction (DLSS-RR: a denoiser for path-traced images that also upscales). The renderers use it like a
// game does: noisy color plus depth, motion vectors and guides in, a clean image at the output size out.
//   - Built only with the official SDK in external/dlss (CMake defines TL_HAVE_NGX); without it every call says
//     "unavailable" and the renderers keep OIDN / TSR.
//   - The model DLLs (nvngx_dlss.dll, nvngx_dlssd.dll) are looked for next to the executable at run time: the app runs
//     without them, on GPUs without DLSS, and on other vendors.
//   - Images are passed in VK_IMAGE_LAYOUT_GENERAL (the output written by the evaluation, the inputs read).
// Users: dlss_view.c (the path tracers: Ray Tracing and Render X, viewport and F12) and the Real-Time engine
// (rt_engine.c: dlss_evaluate in place of its denoiser/TSR).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <vulkan/vulkan.h>

typedef enum DlssMode {
    DLSS_MODE_SR = 0, // Super Resolution: anti-aliasing and upscaling of a clean image
    DLSS_MODE_RR = 1, // Ray Reconstruction: denoising (and upscaling) of a noisy path-traced image
    DLSS_MODE_COUNT
} DlssMode;

// Blender-like order of the quality presets (the UI's menu); render scale of each in dlss_render_scale.
typedef enum DlssQuality {
    DLSS_QUALITY_DLAA = 0,     // 100%: denoise / anti-alias only
    DLSS_QUALITY_QUALITY,      // 67%
    DLSS_QUALITY_BALANCED,     // 58%
    DLSS_QUALITY_PERFORMANCE,  // 50%
    DLSS_QUALITY_ULTRA_PERF,   // 33%
    DLSS_QUALITY_COUNT
} DlssQuality;

// --- Device setup (before vkCreateInstance / vkCreateDevice) -----------------------------------
// The instance and device extensions NGX asks for (only the ones available; nothing without the SDK). `out` gets
// pointers to static strings. cap: room in out.
int dlss_instance_extensions(const char** out, int cap);
int dlss_device_extensions(VkInstance instance, VkPhysicalDevice gpu, const char** out, int cap);

// --- Runtime ---------------------------------------------------------------------------------
// Starts NGX on a device (once per device; the app's, or a headless test device). data_dir: where NGX writes its logs
// (UTF-8). False when DLSS cannot run here; dlss_status says why. Main thread.
bool dlss_init(VkInstance instance, VkPhysicalDevice gpu, VkDevice device, const char* data_dir_utf8);
// The same on a thread (NGX takes ~1.5 s to start: the app opens without waiting). Until it ends, dlss_available is
// false and dlss_status says it is starting; the renderers use OIDN / TSR meanwhile.
void dlss_init_async(VkInstance instance, VkPhysicalDevice gpu, VkDevice device, const char* data_dir_utf8);
void dlss_shutdown(VkDevice device); // waits for dlss_init_async first
// The mode is ready on the device NGX was started on (the GPU, the driver and the DLL support it).
bool dlss_available(DlssMode mode);
// Why DLSS cannot run (a msgid, translated where shown), "" when it can.
const char* dlss_status(void);
// The SDK was built in (a CMake option, not a run-time check).
bool dlss_compiled(void);

const char* dlss_quality_name(DlssQuality q); // msgid
float dlss_render_scale(DlssQuality q);
// Render size of an output size: NGX's optimal one when it is running, else the preset's scale (at least 1 x 1).
void dlss_render_size(DlssMode mode, DlssQuality q, int out_w, int out_h, int* in_w, int* in_h);

// --- Features ---------------------------------------------------------------------------------
typedef struct DlssFeature DlssFeature;
enum {
    DLSS_FLAG_HDR = 1,            // color is scene-linear HDR (always, here)
    DLSS_FLAG_DEPTH_INVERTED = 2, // SR: depth 1 = near (reverse Z)
    DLSS_FLAG_AUTO_EXPOSURE = 4,  // SR: DLSS measures the exposure itself
    DLSS_FLAG_MV_JITTERED = 8,    // the motion vectors include the jitter
    DLSS_FLAG_MV_LOW_RES = 16,    // the motion vectors are at the render (input) size, not the output's
};
// Records the creation into cmd (submit it before the first evaluation). NULL when the mode is not available or NGX
// refused (dlss_status). in_w/in_h: the render size, out_w/out_h: the output.
DlssFeature* dlss_feature_create(VkCommandBuffer cmd, DlssMode mode, DlssQuality q, int in_w, int in_h, int out_w,
                                 int out_h, unsigned flags);
void dlss_feature_free(DlssFeature* f); // the device must be idle for it (no evaluation in flight)
void dlss_feature_size(const DlssFeature* f, int* in_w, int* in_h, int* out_w, int* out_h);
DlssMode dlss_feature_mode(const DlssFeature* f);

typedef struct DlssImage {
    VkImage image;
    VkImageView view;
    VkFormat format;
    int width, height;
} DlssImage;

typedef struct DlssEval {
    DlssImage color;    // noisy (RR) or aliased (SR) scene-linear color, render size
    DlssImage output;   // output size, written
    DlssImage depth;    // RR: linear view depth (m); SR: hardware depth (DLSS_FLAG_DEPTH_INVERTED: reverse Z)
    DlssImage motion;   // RG: pixels (render size) toward the previous frame: previous position = current + motion
    DlssImage exposure; // optional 1x1 R32F (SR without auto exposure); .image NULL: pre_exposure only
    // RR guides (render size): diffuse and specular albedo, world-space normal with roughness in w
    DlssImage diffuse_albedo, specular_albedo, normal_roughness;
    DlssImage diffuse_hit, specular_hit; // RR, optional (.image NULL): hit distance of the indirect rays (x, world units)
    float jitter_x, jitter_y; // sub-pixel offset of the samples in render pixels (-0.5..0.5)
    float pre_exposure;       // the color was multiplied by this (0 = 1)
    float frame_ms;           // time since the last frame (0: unknown)
    float mv_scale_x, mv_scale_y; // motion is multiplied by these to get the pixels above (0 = 1: already pixels)
    bool reset;               // no history: a cut, a new scene
    // RR: column-major (OpenGL-style, as math3d.h's mat4) world -> view and view -> clip of the current frame
    float world_to_view[16], view_to_clip[16];
} DlssEval;
// Records an evaluation into cmd. False when NGX rejected it (dlss_status).
bool dlss_evaluate(VkCommandBuffer cmd, DlssFeature* f, const DlssEval* e);
// Images of NGX's own that its feature creations left in UNDEFINED and dlss_feature_create moved to GENERAL, since the
// process started (dlss.c, NgxCapture; tests). 0 without the SDK.
int dlss_ngx_fixed_images(void);

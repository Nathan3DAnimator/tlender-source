// Real-Time engine (Render > Render Engine > Real-Time, RenderSettings.engine = RENDER_ENGINE_REALTIME): a
// GPU-driven deferred renderer for the Rendered viewport and quick final renders, built on the ideas of Unreal
// Engine 5 (CLAUDE.md, section "Unreal Engine") with the Tlender's own materials and lights:
//   - visibility buffer: clusters of RT_CLUSTER_TRIS triangles culled on the GPU (frustum and a two-pass HZB occlusion,
//     like Nanite) and drawn indirectly with vertex pulling; it holds a triangle index per pixel;
//   - one uber-shader (shaders/rt_shade.comp) builds the closure of each pixel with the shared kernel (node programs
//     through the SVM: the same materials as the path tracer, and no pipeline per material), traces the shadows of
//     every light and one indirect path with ray queries, and keeps a world-space radiance cache (Lumen's idea);
//   - a temporal + a-trous denoiser on the demodulated signals, a temporal super resolution (TSR) with jitter, bloom,
//     automatic exposure and Blender's color management (a 3D LUT baked from colormgmt.c).
// The shading modules compile in the background (one with node programs, one without, the hair ones); a frame never
// waits for a compile: until its module is ready the scene shows through the module without node programs.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "colormgmt.h"
#include "gpu_render.h"
#include "render.h"
#include "rt_settings.h"

#define RT_CLUSTER_TRIS 128

// View modes of the Rendered viewport (the shading popover; Unreal's view modes): the image, or what the engine sees.
enum {
    RT_VIEW_LIT,              // the image
    RT_VIEW_LIGHTING_ONLY,    // the light alone, on grey surfaces (no textures, no specular)
    RT_VIEW_DETAIL_LIGHTING,  // the light on a neutral material (grey diffuse, a little specular), with the normal maps
    RT_VIEW_NANITE_CLUSTERS,  // the clusters drawn, a color each
    RT_VIEW_NANITE_TRIANGLES, // the triangles drawn
    RT_VIEW_NANITE_LEVELS,    // the LOD level of each cluster (blue: the mesh itself, warmer: coarser)
    RT_VIEW_LUMEN,            // the world-space radiance cache at the visible point (magenta: no cell yet)
    RT_VIEW_LIGHT_COMPLEXITY, // how many lights reach each point (black 0, blue, green, yellow, red, white 16+)
    RT_VIEW_MEGALIGHTS,       // the light each pixel's reservoir chose (grey: MegaLights off)
    RT_VIEW_VT,               // virtual textures: green resident tiles, red the low-resolution tail, grey none
    RT_VIEW_OVERDRAW,         // fragments the raster shaded per pixel
    RT_VIEW_NORMALS,
    RT_VIEW_ALBEDO,
    RT_VIEW_COUNT
};

// Per device: the shading modules compile on a thread of their own, kept in a pipeline cache file (rt_device_* calls
// are main-thread; the cache path before the first view).
void rt_device_set_pipeline_cache(GpuDevice* d, const char* path_utf8);
void rt_device_warm(GpuDevice* d);       // queues the usual shading modules (the app does it at start)
// The Tempo real's compiles since nothing was waiting, added to a batch (tasks.h: the app shows one bar for every
// kernel); false with none (the idle ones, the modules with every node group, never count).
bool rt_device_pipelines_progress(GpuDevice* d, TaskCompileBatch* b);
// Every GPU kernel compiling (the path tracers' and the Tempo real's) as one bar: the fraction shown (never back, never
// still), done of total and the seconds left (< 0 unknown). False with nothing compiling. What app_tasks_tick shows and
// bench-warm prints. The bar's state (zeroed at first, and again by the call once nothing compiles): what it showed,
// and the pool that finished first while the other goes on (its kernels stay in the count until both are done).
typedef struct GpuKernelsBar {
    float shown;
    double shown_t;
    TaskCompileBatch last_pt, last_rt; // the last look at each pool, and what it ended with
    bool pt_open, rt_open, pt_over, rt_over;
} GpuKernelsBar;
typedef struct GpuKernelsProgress {
    float fraction;
    int done, total;
    double remaining;
    double overrun; // a compile past its expected time: how long it runs (task_compile_overrun), < 0 none
} GpuKernelsProgress;
bool gpu_kernels_progress(GpuDevice* d, GpuKernelsProgress* out, GpuKernelsBar* bar);
// A file was opened with the Tempo real as its engine: the shading module of its materials (only their node groups)
// asked for now, before any view (the scene is converted once to know them). False when it cannot be built.
bool rt_device_prefetch_scene(GpuDevice* d, const Scene* s);
int rt_device_masked_ready(GpuDevice* d); // tests: the shading modules with a scene's node groups compiled
bool rt_device_compiling(GpuDevice* d);  // some module this device asked for is still compiling
// At quit: stops the compile thread from starting another module; true if one is inside the driver's compiler now (it
// cannot be interrupted: rt_device_release would wait for it, up to minutes after an update).
bool rt_device_pipelines_cancel(GpuDevice* d);
void rt_device_release(GpuDevice* d);    // pipelines and threads (before gpu_device_destroy)

typedef struct RtView RtView;

// What a frame shows (a viewport or a final render's camera).
typedef struct RtFrameParams {
    RenderCamera cam;   // its width x height is the output resolution
    int internal_w, internal_h; // shading resolution (<= the output's; 0: the same)
    RtSettings set;
    ColorView view;     // display transform of the LDR output
    bool final;         // a final render: full indirect, long histories
    int warmup;         // final: frames that only fill the radiance cache (the histories start after them)
    // Volumetrics, depth of field and motion blur (rt_vol.h; R2)
    const struct Scene* scene; // the fog and the lamps' volumetric lights (NULL: none)
    float mb_scale;     // viewport motion blur: the shutter over the animation frames since the last image (0: none)
    int mb_update;      // 1: the animation advanced (new velocities), 0: the last ones hold (playing), 2: none
    bool mb_camera;     // the view is the scene camera: its own motion blurs too
    bool accumulate;    // a final render that samples the lens and the shutter: the TSR averages every frame
    bool final_blocks;  // a final render with a time limit: one indirect path per 2x2 block, as the viewport (0.11)
    int view_mode;      // RT_VIEW_*: a debug view in place of the image (the Rendered viewport's shading popover)
    // Temporal denoise of an animation (Ctrl+F12, rt_job_set_temporal): the next frame's histories go on from the last
    // one's, reprojected by the motion vectors (the warm-up's reset is skipped), the old frame weighing at most
    // hist_cap frames when the new one starts; a camera cut starts them over.
    bool keep_history;
    int hist_cap;
} RtFrameParams;

// The weight of the last animation frame in the next one's histories (frames): RT_TEMPORAL_FRAMES of the 64 of a frame
// is about 11% after its frames, the noise of one frame averaged with the ones before, without smearing what moves.
#define RT_TEMPORAL_FRAMES 8

// The viewport's automatic resolution: the next scale (0.5..1, sixteenths) from the current one and the last GPU frame.
float rt_auto_scale_step(float s, double gpu_ms);
// The automatic resolution's next scale: moving (still_s 0), rt_auto_scale_step by the GPU time; still for more than
// 0.3 s (camera and scene), the full resolution (the TSR doesn't bring back the detail of a smaller image: 50% kept 59%
// of the native sharpness, and a heavy scene stayed blurred without DLSS); just stopped, as it is.
float rt_auto_scale_next(float s, double gpu_ms, double still_s);
RtView* rt_view_create(GpuDevice* d, char* err, size_t err_cap);
// Converts the scene for the GPU (render_scene_build: the same triangles, materials and lights as the path tracer),
// uploads it and builds the acceleration structures. The histories and the radiance cache stay (a moved object only
// shows where its surfaces changed). Blocking.
bool rt_view_set_scene(RtView* v, const Scene* s, const RenderCamera* cam, char* err, size_t err_cap); // cam: hair ribbons face it (NULL: the scene camera)
// --- Prewarm (plan item M8a) -----------------------------------------------------------------------------------------
// A scene's conversion made ahead of the first final render, in two calls:
//   rt_prewarm_begin  reads the scene (its triangles, materials, lights and objects): on the main thread, about a
//                     seventh of a heavy scene's conversion;
//   rt_prewarm_work   the levels of detail, the clusters and the material averages, most of the time: it touches
//                     nothing but the prewarm, so a background thread runs it while the program goes on.
// The view then only weighs the lights, uploads and builds the acceleration structures (rt_view_set_prewarmed).
typedef struct RtPrewarm RtPrewarm;
RtPrewarm* rt_prewarm_begin(const Scene* s, char* err, size_t err_cap);
void rt_prewarm_work(RtPrewarm* p);
RtPrewarm* rt_prewarm_build(const Scene* s, char* err, size_t err_cap); // both, one after the other (tests, measurements)
void rt_prewarm_free(RtPrewarm* p);
double rt_prewarm_ms(const RtPrewarm* p); // how long the two calls took
// The view takes the prewarmed scene (p is freed, also on failure: false when its work is not done or failed). s: the
// scene it was begun from, unchanged since (the caller checks). The next final render warms the radiance cache in full.
bool rt_view_set_prewarmed(RtView* v, const Scene* s, RtPrewarm* p, char* err, size_t err_cap);
// What rt_view_sync did.
typedef struct RtSyncInfo {
    bool rebuilt;     // the scene was converted again
    int moved;        // objects moved (their instances; their triangles on the GPU)
    int deformed;     // deformed objects (armature, shape keys: GPU skinning; others: their corners uploaded)
    int lights;       // light records written again
    int added, removed; // objects added or removed without a conversion
    double ms;        // CPU time of the call
} RtSyncInfo;
// Brings the view's scene up to the scene: moved objects, deformations, lights, objects hidden, added or removed are
// updated in place; anything else converts the scene again. Call when something in the scene may have changed.
bool rt_view_sync(RtView* v, const Scene* s, const RenderCamera* cam, RtSyncInfo* info, char* err, size_t err_cap);
// S11 (fire_light.h): how many fire lights the last conversion made (tests, the program's own test).
int rt_fire_lights_last(void);
// An upscaler in place of the TSR (DLSS: dlss.h, session M). Recorded into the frame's command buffer after the denoiser:
// it reads the frame at the internal resolution and writes the output image (the post pass reads it); false: it did
// nothing and the TSR runs. Every image is in VK_IMAGE_LAYOUT_GENERAL and stays so.
typedef struct RtUpscaleInputs {
    VkCommandBuffer cmd;
    VkImage color;  VkImageView color_view;  // R16G16B16A16_SFLOAT, linear HDR scene light, the top-left iw x ih
    VkImage depth;  VkImageView depth_view;  // R32_SFLOAT, view depth along the camera (1e30: the sky)
    VkImage motion; VkImageView motion_view; // R32G32B32A32_SFLOAT: xy = UV now - UV last frame (unjittered), z = depth then
    VkImage albedo; VkImageView albedo_view; // R16G16B16A16_SFLOAT, diffuse albedo (guide)
    VkImage albedo_spec; VkImageView albedo_spec_view; // R16G16B16A16_SFLOAT, specular albedo (guide)
    VkImage normal; VkImageView normal_view; // R16G16B16A16_SFLOAT, world normal xyz, w = roughness (guide)
    // DLSS RR (raw): the length of the pixel's first indirect segment in world units (x), diffuse and specular channels;
    // 0: no ray there. NULL: none
    VkImage hit_diffuse; VkImageView hit_diffuse_view;
    VkImage hit_specular; VkImageView hit_specular_view;
    VkImage hw_depth; VkImageView hw_depth_view; // D32_SFLOAT, reverse Z (1 near, 0 infinitely far), the raster's;
                                                 // in VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL (not GENERAL)
    VkImage output; VkImageView output_view; // R16G16B16A16_SFLOAT, ow x oh, linear HDR (alpha: anything)
    int iw, ih, ow, oh;
    int img_w, img_h;                        // the input images' size: iw x ih is their top-left (the engine makes them
                                             // at the output size; 0: iw x ih)
    float jitter_x, jitter_y;                // this frame's sub-pixel offset of the samples (pixels, -0.5 .. 0.5)
    float world_to_view[16], view_to_clip[16]; // column-major; the projection without jitter, reverse Z, infinite far
    bool reset;                              // no history (a new size, a cut)
    bool still;                              // the camera and the scene did not change
    bool raw;                                // the engine's denoiser was skipped: `color` is this frame's noisy light
} RtUpscaleInputs;
typedef bool (*RtUpscaleFn)(void* user, const RtUpscaleInputs* in);
// fn NULL: the TSR. replaces_denoiser (a ray reconstruction like DLSS RR): the engine's temporal and spatial filters
// are skipped and `color` is the noisy light of the frame (emission + albedos x the raw direct and indirect light).
void rt_view_set_upscaler(RtView* v, RtUpscaleFn fn, void* user, bool replaces_denoiser);
// Records and submits one frame (it waits only for this view's frame two submissions ago). False with nothing
// submitted: no scene, or no shading module compiled yet.
bool rt_view_frame(RtView* v, const RtFrameParams* p);
// The display image (RGBA8, sRGB-encoded) of the last frame: in SHADER_READ_ONLY_OPTIMAL once its commands ran.
// `serial` changes when the image is recreated (a new size).
VkImageView rt_view_output(const RtView* v, int* w, int* h, uint32_t* serial);
// Scene-referred linear RGB (w x h x 3 floats) of the last frame, before the view transform. Waits for the GPU.
void rt_view_read_hdr(RtView* v, float* rgb);
void rt_view_read_ldr(RtView* v, uint8_t* rgba); // the display image (w x h x 4)
// Virtual textures (RtSettings.vt): the large images stream the tiles the frames read into a pool on the GPU.
typedef struct RtVtStats {
    int images;                 // virtual images
    uint32_t tiles, pages;      // their tiles, the pool's pages
    uint32_t resident;          // tiles in the pool
    uint32_t missing;           // tiles the last finished frame read without having them (it showed their tail)
    uint32_t uploads;           // tiles uploaded since the scene was set
    uint64_t pool_bytes;        // the pool on the GPU
    uint64_t full_bytes;        // what the virtual images would take on the GPU
    uint64_t resident_texel_bytes; // the texels kept whole (small images, the tails)
} RtVtStats;
typedef struct RtStats {
    int frames;          // since the scene was set
    double gpu_ms;       // GPU time of the last finished frame (timestamps), 0 unknown
    double pass_ms[5];   // its passes: visibility (culling, raster, HZB), shading, cache + denoiser, TSR, post
    double scene_ms;     // last rt_view_set_scene: render_scene_build, the material averages, uploads and BVH
    double scene_build_ms, scene_mat_ms, scene_gpu_ms;
    uint32_t triangles, clusters, drawn_clusters;
    bool compiling;      // the module this scene wants is not ready (a simpler one shows it)
    bool fallback;       // the frame used the module without node programs while that one compiles
    int internal_w, internal_h;
    RtSyncInfo sync;     // the last rt_view_sync
    int conversions;     // scenes converted since the view was made
    int active_lamps;    // lamps with light
    bool megalights;     // the last frame lit them by ReSTIR
    int levels, instances; // bottom levels, instances of the top level
    RtVtStats vt;
    // the cluster LOD hierarchy (rt_lod.c)
    uint32_t drawn_triangles; // triangles of the clusters the last finished frame drew
    uint32_t lod_triangles;   // coarse triangles kept besides the meshes' own
    int lod_objects;          // objects with levels
    double lod_ms;            // building it (in the conversion)
} RtStats;
void rt_view_stats(const RtView* v, RtStats* st);
// What its last frame had of the volumetrics (rt_vol.h): volume objects ray marched, froxels, fog, DOF, motion blur (v NULL: none).
void rt_view_vol_stats(const RtView* v, int* volumes, int* froxels, bool* fog, bool* dof, bool* mb);
void rt_view_vt_stats(const RtView* v, RtVtStats* st);
void rt_view_wait(RtView* v); // waits for this view's frames
void rt_view_idle(RtView* v); // waits for the whole queue (before freeing what the UI may still sample)
void rt_view_free(RtView* v);

// --- Final renders (F12, Ctrl+F12) ------------------------------------------------------
// RtSettings.final_frames frames of a still camera, the RenderJob-like interface the app polls.
typedef struct RtJob RtJob;
RtJob* rt_job_start(GpuDevice* d, const Scene* s, const RenderCamera* cam, char* err, size_t err_cap);
// The same with a view that has the scene converted (a Rendered viewport of this engine, or a view the app keeps for the
// final renders): the job borrows its scene (no conversion, its radiance cache and virtual textures warm), syncs it to the
// scene now and gives it back when its frames are done (an empty lender takes the job's scene: the next one finds it).
// The lender must not render nor be freed meanwhile (rt_job_lender says which one is lent).
RtJob* rt_job_start_lent(GpuDevice* d, const Scene* s, const RenderCamera* cam, RtView* lender, char* err, size_t err_cap);
RtView* rt_job_lender(const RtJob* j);
// Moves a view's scene into another (and back): rt_job_start_lent. Waits for both views' frames.
void rt_view_swap_scene(RtView* a, RtView* b);
bool rt_view_has_scene(const RtView* v);
// A final render's view: its scene converted at full quality, without virtual textures and without the clusters' LOD
// hierarchy (the app's view kept for F12 / Ctrl+F12; a job borrowing from it renders so). Off by default.
void rt_view_set_plain(RtView* v, bool on);
bool rt_view_lent(const RtView* v); // its scene is in a final render now: it shows its last image, renders nothing
bool rt_job_step(RtJob* j); // renders a few frames; false once done
void rt_job_cancel(RtJob* j);
// The final render's view (for an upscaler such as DLSS: rt_view_set_upscaler) and its shading resolution (0: the
// output's). Call right after rt_job_start, before the first rt_job_step.
RtView* rt_job_view(RtJob* j);
void rt_job_set_internal(RtJob* j, int w, int h);
// A time limit (RtSettings.final_time, the app sets it; 0: none): the frames stop once the next ones would pass it, after
// at least RT_FINAL_MIN_FRAMES, and the indirect light is traced per 2x2 block (the viewport's: about half the shading
// time, the same error against the path tracer in 16 frames as 64 frames of a path per pixel). Call after rt_job_start.
#define RT_FINAL_MIN_FRAMES 8
void rt_job_set_time_budget(RtJob* j, double seconds);
// A finished job renders again with the same view (no new images, the upscaler's history kept): rt_job_restart syncs
// its scene to `s` (the next frame of an animation, or the scene of a new F12), borrowing it again from `lender` when it
// gave it back. False: a new job is needed (another size, no scene camera, a cancelled or unfinished job, no lender).
// keep (Ctrl+F12): the borrowed scene stays with the job between its frames; false gives a finished job's scene back.
void rt_job_keep_scene(RtJob* j, bool keep);
bool rt_job_restart(RtJob* j, const Scene* s, RtView* lender, char* err, size_t err_cap);
// After rt_job_restart for the next frame of an animation: on, the frame continues the last one's histories (temporal
// denoise: RtFrameParams.keep_history); off (a new F12, the first frame), they start over after the warm-up. True when
// the frame goes on from the last one's histories.
bool rt_job_set_temporal(RtJob* j, bool on);
// Motion blur in a final render: the scene evaluated at each frame's time in the shutter (render_motion.h; the scene is
// put back after each one). Call right after rt_job_start; nothing when the scene has no motion blur.
void rt_job_set_scene_motion(RtJob* j, struct Scene* s);
void rt_job_status(RtJob* j, RenderStatus* st);
void rt_job_read(RtJob* j, float* color, float* albedo, float* normal); // linear RGB (albedo/normal may be NULL: zeros)
void rt_job_read_alpha(RtJob* j, float* alpha); // Film > Transparent: the alpha per pixel (1 without it)
// Where a final render's time went (ms): set up (the conversion or the sync), waiting for its shading module, its frames.
typedef struct RtJobTimes {
    double prep_ms, shader_ms, frames_ms;
    double gpu_ms, pass_ms[5]; // GPU time per frame (timestamps): all, visibility, shading, cache + denoiser, TSR, post
    int frames, warmup;
    int internal_w, internal_h; // the shading resolution of the frames that count (0: the output's)
} RtJobTimes;
void rt_job_times(const RtJob* j, RtJobTimes* t);
void rt_job_free(RtJob* j);

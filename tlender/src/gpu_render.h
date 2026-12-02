// GPU path tracer: Vulkan ray queries (RT cores) + compute shader. Same algorithm as render.c.
#pragma once
#include "tasks.h"
#include <stdbool.h>
#include <stddef.h>
#include <vulkan/vulkan.h>

#include "render.h"
#include "scene.h"

// --- Device support -----------------------------------------------------------
#define GPU_RT_EXTENSION_COUNT 3
extern const char* const GPU_RT_EXTENSIONS[GPU_RT_EXTENSION_COUNT];

typedef struct RtFeatureChain {
    VkPhysicalDeviceFeatures2 f2;
    VkPhysicalDeviceVulkan12Features v12;
    VkPhysicalDeviceAccelerationStructureFeaturesKHR as;
    VkPhysicalDeviceRayQueryFeaturesKHR rq;
} RtFeatureChain;

bool gpu_rt_supported(VkPhysicalDevice gpu);
// Fills a feature chain enabling `base` plus what ray queries need. Pass &chain.f2 as VkDeviceCreateInfo.pNext.
void gpu_rt_chain_init(RtFeatureChain* c, const VkPhysicalDeviceFeatures* base);

#define GPU_PIPE_SLOTS 640 // compile slots: the render variants and their cache prepasses (gpu_render.c)
// Then the pipelines of the node groups a scene uses (SVMG_*, the specialization constant 5): a scene with nodes compiles
// only the interpreter cases it needs (~10 s instead of ~35 s for a typical material); the ones with every group
// (the slots above) are the fallback while it compiles.
#define GPU_PIPE_MASKED 128
#define GPU_PIPE_ALL (GPU_PIPE_SLOTS + GPU_PIPE_MASKED)
#define GPU_RECENT_KERNELS 12
#define GPU_LEARNED_KERNELS 48 // scene kernels whose compile time is kept (<cache>.times)

typedef struct GpuDevice {
    VkInstance instance;
    VkPhysicalDevice gpu;
    VkDevice device;
    VkQueue queue;
    uint32_t family;
    VkCommandPool pool;
    bool owns_device; // headless device created by gpu_device_create_headless
    char name[256];
    PFN_vkCreateAccelerationStructureKHR create_as;
    PFN_vkDestroyAccelerationStructureKHR destroy_as;
    PFN_vkGetAccelerationStructureBuildSizesKHR as_sizes;
    PFN_vkCmdBuildAccelerationStructuresKHR cmd_build_as;
    PFN_vkGetAccelerationStructureDeviceAddressKHR as_address;
    VkPhysicalDeviceAccelerationStructurePropertiesKHR as_props;
    float timestamp_ns; // GPU timestamp tick in ns; 0 when the queue has no timestamps
    // Path tracer pipelines, created on first use and shared by every job
    // (index: hair * 64 + spheres * 32 + smooth * 16 + renderx * 8 + lamps * 4 + nodes * 2 + volumes)
    VkDescriptorSetLayout pt_dsl;
    VkPipelineLayout pt_layout;
    VkPipeline pt_pipeline[512];
    VkPipeline pt_cache_pipeline[128]; // Render X cache prepass (index: sss * 64 + extras * 32 + hair * 16 + spheres * 8 + smooth * 4 + lamps * 2 + nodes)
    // The driver takes from 1 s to 2 min to compile a variant (node programs inline the whole interpreter), so
    // pipelines are built by background threads (state per slot: pt_pipeline, then pt_cache_pipeline) and kept in a
    // VkPipelineCache saved to disk. With async_pipelines a job waits for its pipeline without blocking the caller.
    VkPipelineCache pcache;
    char pcache_path[1024];
    // The modules specialized for each pipeline (spirv_spec.h), next to the cache: "<its folder>/kernels". "" without.
    char spv_dir[1024];
    bool async_pipelines;
    volatile int32_t pipe_state[GPU_PIPE_ALL];
    VkPipeline pt_masked[GPU_PIPE_MASKED];   // pipelines of the masked slots
    int32_t masked_index[GPU_PIPE_MASKED];   // their variant (or prepass index); main thread, set before queueing
    uint32_t masked_groups[GPU_PIPE_MASKED]; // their node groups
    bool masked_cache[GPU_PIPE_MASKED];      // a prepass pipeline
    int masked_count;
    volatile int32_t pipe_quit;
    struct TlThread* pipe_thread[8]; // pipe_threads of them (by the CPU and the free memory)
    int pipe_threads;
    volatile int32_t pipe_warming; // compile threads busy with warm-up or idle slots
    volatile int32_t pipe_idling;  // ... with idle slots (one at most)
    volatile int32_t pipe_wanted_busy; // compile threads busy with wanted slots (nothing else starts meanwhile)
    // Progress of the compiles (gpu_device_pipelines_progress): when each one started, how long each variant took the
    // last time the driver really compiled it (learned, kept in <cache>.times next to the cache file), and how many
    // were queued since the queue was last empty (the current batch).
    volatile double pipe_t0[GPU_PIPE_ALL];
    volatile double pipe_t1[GPU_PIPE_ALL]; // and when it finished (the bar counts the real time)
    float pipe_secs[GPU_PIPE_SLOTS];
    // the scene kernels' (masked slots) times, by what they compile (a slot's number changes from run to run)
    struct GpuLearnedKernel {
        int32_t index;
        bool cache;
        uint32_t groups;
        float secs;
    } learned[GPU_LEARNED_KERNELS];
    int learned_count;
    float pipe_shown;     // the fraction the bar showed last (it never goes back within a batch)
    double pipe_shown_t;
    volatile int32_t pipe_in_batch[GPU_PIPE_ALL]; // queued since the queue was last empty
    bool pipe_batch_open;               // some slot is marked in the batch (main thread)
    float pipe_weight[GPU_PIPE_ALL];              // its expected time when queued (a time learned meanwhile doesn't move the bar back)
    bool debug_fail_compiles; // tests: every compile fails (a driver out of memory): the jobs fall back or say so
    // The warm-up's order (gpu_device_warm_pipelines): a waiting warm-up slot with a lower number compiles first (before,
    // the lowest slot index did: the variants that cover every scene came last)
    int32_t pipe_order[GPU_PIPE_ALL];
    int32_t pipe_order_next;
    // The scene kernels (masked slots) jobs asked for lately, newest first, kept in <cache>.recent: the warm-up asks for
    // them again, so after an update (a new kernel: every cache misses) the scenes in use compile before F12.
    int32_t recent_index[GPU_RECENT_KERNELS];
    uint32_t recent_groups[GPU_RECENT_KERNELS];
    bool recent_cache[GPU_RECENT_KERNELS];
    int recent_count;
    double warm_t0;  // when the warm-up started (tl_time_seconds), and how long it took until nothing was left to compile
    double warm_seconds;
} GpuDevice;

// Uses an existing device (created with the ray tracing extensions and features).
bool gpu_device_init(GpuDevice* d, VkInstance instance, VkPhysicalDevice gpu, VkDevice device, VkQueue queue,
                     uint32_t family);
// Creates its own instance and device without a window (tests, benchmarks).
bool gpu_device_create_headless(GpuDevice* d, char* err, size_t err_cap);
void gpu_device_destroy(GpuDevice* d);
// Creates the path tracer pipeline of a kernel variant now (blocking).
bool gpu_device_prepare_pipeline(GpuDevice* d, int variant);
// The same with only these node groups (SVMG_*, kernel_svm_types.h): what a scene with those nodes compiles.
bool gpu_device_prepare_pipeline_groups(GpuDevice* d, int variant, uint32_t groups);
// Tests: compile time of a path tracer module from a SPIR-V file (specialization constants: lamps, Render X, smooth,
// spheres, hair), without any cache; < 0 on failure.
double gpu_device_compile_spirv_file(GpuDevice* d, const char* path, const int consts[6], bool fast);
// Loads the pipeline cache file (if valid for this GPU and driver) and saves it there after each compilation. Call
// before the first job.
void gpu_device_set_pipeline_cache(GpuDevice* d, const char* path_utf8);
// Compiles the usual variants in the background (the ones without node programs: gpu_render.c).
void gpu_device_warm_pipelines(GpuDevice* d);
// Asks for the kernels of a scene as it would render now (its engine, features and node groups) without a job: called
// when a file is opened, so F12 finds them compiling or compiled. Builds the scene once to know them (*variant, *groups
// for the caller's log; may be NULL). False when the scene cannot be built.
bool gpu_device_prefetch_scene(GpuDevice* d, const Scene* s, int* variant, uint32_t* groups);
// --- Kernels by the hash of the scene's node programs (plan item N2d) --------------------------------------------------
// What decides a scene's kernel is only known after the scene is converted for rendering (seconds for a heavy one).
// The hash below is known at once: the node programs of every material (their instructions, not the values: a
// color changes nothing, a new node does), the engine and the kinds of object in the scene. "<cache>.scenes" keeps,
// for each hash seen, the kernel the scene ended up using; gpu_device_prefetch_scene writes it.
uint64_t gpu_scene_program_hash(const Scene* s);
// Asks for the kernel a scene with these node programs used last time, before converting it (it comes from the disk
// in a moment, or starts compiling while the scene converts). False when the hash was never seen.
bool gpu_device_prefetch_known(GpuDevice* d, const Scene* s, int* variant, uint32_t* groups);
// The index file itself (cache_path: the pipeline cache's; the newest GPU_KERNEL_INDEX_MAX hashes are kept).
#define GPU_KERNEL_INDEX_MAX 64
bool gpu_kernel_index_store(const char* cache_path, uint64_t hash, int variant, bool rx_cache, uint32_t groups);
bool gpu_kernel_index_find(const char* cache_path, uint64_t hash, int* variant, bool* rx_cache, uint32_t* groups);
// Seconds the start-up warm-up took until nothing was left to compile (0 while it runs).
double gpu_device_warm_seconds(const GpuDevice* d);
// Pipelines being compiled or queued.
int gpu_device_pipelines_pending(GpuDevice* d);
// The compiles queued since the queue was last empty: `done` of `total`, and the fraction counting the ones running by
// their expected duration (the driver gives no progress). False with nothing queued. Main thread.
// The fraction counts seconds of work (tasks.h: TaskCompileBatch), so it moves with the real time; remaining is the
// estimated seconds left (< 0 unknown), threads how many compile side by side, batch the sums (the app adds the
// Tempo real's compiles to them: one bar for every kernel).
typedef struct GpuPipeProgress {
    int done, total, busy;
    float fraction;
    double remaining;
    int threads;
    TaskCompileBatch batch;
} GpuPipeProgress;
bool gpu_device_pipelines_progress(GpuDevice* d, GpuPipeProgress* p);
// Expected compile time of a slot (0-31 path tracer variants, 32-39 Render X prepass): learned, or a default by kind.
double gpu_device_pipeline_expected_seconds(const GpuDevice* d, int slot);
// Stops the compile threads after their current pipeline. True if a driver compile is still running (it cannot be
// interrupted: an application quitting then ends the process without destroying the device).
bool gpu_device_pipelines_cancel(GpuDevice* d);

// --- Render job -------------------------------------------------------------------
typedef struct GpuRenderJob GpuRenderJob;

GpuRenderJob* gpu_render_start(GpuDevice* d, const Scene* s, char* err, size_t err_cap);
GpuRenderJob* gpu_render_start_ex(GpuDevice* d, const Scene* s, const RenderCamera* cam, int samples, char* err,
                                  size_t err_cap);
// Like gpu_render_start_ex, without submitting the first batch (the next step or restart does).
GpuRenderJob* gpu_render_create(GpuDevice* d, const Scene* s, const RenderCamera* cam, int samples, char* err,
                                size_t err_cap);
// A new build in place of the job in *slot (the Rendered viewport's rebuild, app.c): the old job is freed and *slot is
// NULL while the new one builds, then holds it (NULL when it failed; also returned). The build reports its steps
// (task_step) and the busy pump draws the UI from inside it (app_busy.c), which reads the job through that same field
// (ui_draw_viewport: gpu_render_get_status). Before, the field kept the freed job during the build (crash of 0.50_b).
GpuRenderJob* gpu_render_replace(GpuRenderJob** slot, GpuDevice* d, const Scene* s, const RenderCamera* cam, int samples,
                                 char* err, size_t err_cap);
// Starts over with another camera and resolution (at most the job's first one), keeping the scene, its acceleration
// structures and buffers: what the Rendered viewport does when only the view changes. A batch still running is
// discarded. Returns false when the resolution does not fit.
bool gpu_render_restart(GpuRenderJob* job, const RenderCamera* cam, int samples);
// GPU time of one sample in the last finished batch (timestamps), 0 when unknown.
double gpu_render_sample_seconds(const GpuRenderJob* job);
// Non-blocking: collects the finished batch and submits the next one. Returns false once done.
bool gpu_render_step(GpuRenderJob* job);
// Non-blocking: collects a finished batch without submitting the next one. True when no batch is in flight, so
// that reading the image right after costs no wait.
bool gpu_render_collect(GpuRenderJob* job);
void gpu_render_wait(GpuRenderJob* job); // blocks until every sample is done
void gpu_render_cancel(GpuRenderJob* job);
void gpu_render_get_status(GpuRenderJob* job, RenderStatus* st);
// Mean image and first-hit albedo/normal guides, float3 per pixel (guides may be NULL). Waits for the GPU.
void gpu_render_read(GpuRenderJob* job, float* color, float* albedo, float* normal);
// Light channels (light groups, the light mixer: light.h): how many, what they hold, and their means (count x w x h x
// float3). Reading waits for the GPU, like gpu_render_read.
int gpu_render_channel_count(const GpuRenderJob* job);
int gpu_render_volume_channel(const GpuRenderJob* job); // the channel of the volume AOV (S36), -1: none
void gpu_render_channel_map(const GpuRenderJob* job, LightAovMap* out);
void gpu_render_read_channels(GpuRenderJob* job, float* out);
// The Vector pass (render_read_vectors), 4 floats per pixel.
void gpu_render_read_vectors(GpuRenderJob* job, float* vec4);
// Film > Transparent: the mean alpha per pixel (render_read_alpha).
void gpu_render_read_alpha(GpuRenderJob* job, float* alpha);
void gpu_render_free(GpuRenderJob* job);
// The Rendered viewport's incremental update (render.h: RenderPatch): a job built after render_next_build_patchable(true)
// rewrites `what` (RPATCH_*) of its kernel data for the scene as it is now, without building the scene or its
// acceleration structures again; the caller restarts it (gpu_render_restart). False: it takes a new job (and the job
// can't be patched any more). gpu_render_patchable: it still can.
bool gpu_render_patch(GpuRenderJob* job, const struct Scene* s, unsigned what);
bool gpu_render_patchable(const GpuRenderJob* job);
// Bigger image buffers for w x h (an area that grew): the scene stays; the caller restarts the job at the new size.
// False when there is no memory (the job is cancelled).
bool gpu_render_resize(GpuRenderJob* job, int w, int h);
// GPU time per submission (default 30 ms); the Rendered viewport uses less to keep the UI fluid.
void gpu_render_set_batch_target(GpuRenderJob* job, double seconds);
// DLSS Ray Reconstruction (dlss_view.c): the path tracer also keeps the first surface's guides (diffuse and specular
// albedo, roughness, position, normal of the first sample, traced through the pixel center; pt.comp binding 11). Turning
// them on starts the samples over. False without memory.
bool gpu_render_set_guides(GpuRenderJob* job, bool on);
// The job's buffers, for a pass that reads the image on the GPU (no readback): accum (rgb sum, count), aux (albedo +
// motion x, normal + motion y: 2 vec4 per pixel), guides (4 vec4 per pixel, VK_NULL_HANDLE when off). False with no
// sample yet or a batch in flight (gpu_render_collect first). The pass must order itself after the job's last
// submission and before its next one with barriers (all on the device's queue).
typedef struct GpuRenderBuffers {
    VkBuffer accum, aux, guides;
    int width, height, samples;
} GpuRenderBuffers;
bool gpu_render_buffers(const GpuRenderJob* job, GpuRenderBuffers* out);

// A simulated GPU memory shortage (tests and the smoke): allocations above above_bytes fail, and 1 in one_in (0: off).
// Also from the environment: TLENDER_GPU_FAIL_ABOVE_MB, TLENDER_GPU_FAIL_ONE_IN. Every GPU buffer of the app asks it.
void vk_debug_alloc_fail_set(uint64_t above_bytes, uint32_t one_in);
bool vk_debug_alloc_fails(uint64_t size);

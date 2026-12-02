// Real-time engine: the Vulkan side shared by rt_engine.c (device, pipelines, images, frames), rt_dynamic.c (the scene
// on the GPU: bottom levels per object, instances, moves, deformations, lights, objects added and removed) and rt_vt.c
// (virtual textures). Private to the engine.
#pragma once
#include "rt_internal.h"
#include "skin.h"
#include "hair_gpu.h"
#include "platform.h"

#include "kernel/kernel_types.h"

// Bindings (shaders/rt_common.glsl)
enum {
    B_TLAS, B_KFLOATS, B_VERTS, B_ATTR, B_TEX, B_FRAME, B_CLUSTERS, B_CULL, B_RTMAT, B_RCACHE, B_STATS, B_VIS, B_DEPTH,
    B_HIZ, B_GBN, B_GBZ, B_GBN_PREV, B_GBZ_PREV, B_ALBD, B_ALBS, B_DIRECT, B_INDD, B_INDS, B_RECD, B_RECS, B_HDIR,
    B_HDIR_PREV, B_HD, B_HD_PREV, B_HS, B_HS_PREV, B_MOM, B_MOM_PREV, B_TMP0, B_TMP1, B_TMP2, B_TMP3, B_COLOR, B_TSR,
    B_TSR_PREV, B_BLOOM, B_OUT_LDR, B_OUT_HDR, B_LUT, B_TSR_PREV_TEX, B_BLOOM_TEX, B_TSR_TEX, B_VERTS0, B_ATTR0, B_XFORM,
    B_EMIT, B_TMP4, B_TMP5, B_GEOFIRST, B_VPREV, B_MOTION, B_CORNERS, B_DYN, B_RANGES, B_RESV, B_RESV_PREV, B_LGRID, B_VT,
    B_VT_PHYS, B_VT_FB, B_LOD, B_OVER, B_HITD, B_HITS, B_TMP6, B_COUNT
};
#define RT_HIZ_MIPS 13
#define RT_BLOOM_MIPS 6
#define RTF_INDIRECT_FULL 1
#define RTF_GI 2
#define RTF_AUTO_EXPOSURE 4
#define RTF_BLOOM 8
#define RTF_RESET 16
#define RTF_SHADOWS 32
#define RTF_REFLECTIONS 64
#define RTF_DENOISE 128
#define RTF_STATIC 256
#define RTF_WARMUP 512
#define RTF_LIGHTS_CHANGED 1024 // a light changed this frame: the direct light's histories are short (reactive)
#define RTF_MEGALIGHTS 2048     // direct light by ReSTIR (reservoirs, temporal and spatial reuse, the light grid)
#define RTF_SCREEN_TRACES 4096  // the first indirect bounce reads last frame's image where its hit was on screen
#define RTF_VT 8192             // some images are virtual (rt_vt.c)
#define RTF_ACCUM 16384         // a final render sampling the lens / the shutter: the TSR averages every frame (R2)
#define RTF_ACCUM_RESTART 65536 // the TSR's RTF_ACCUM mean starts over: an animation's next frame, the other histories kept (temporal)
#define RTF_FILM_TRANSPARENT 32768 // Film > Transparent (0.20): the sky is left out (alpha in the HDR output)
#define RTF_CAMERA_ONLY 262144  // only the camera moves (the scene as it was for a while): what does not depend on the view keeps its history (0.10)
#define RTF_RR_GUIDES 1073741824 // DLSS RR takes the frame: the shading writes its guides into the filter's spare images (0.11)
#define CULL_LIST 16
#define CACHE_ENTRIES (1u << 19)
#define CACHE_STRIDE 20
#define LUT_N 48
#define RT_TS 6 // timestamps per frame: start, visibility, shading, cache + denoiser, TSR, end
#define RT_XF 48 // floats per object in the move table (rt_dyn.comp)

#define SHADE_FIXED 8 // the modules: nodes (1) + hair (2) + MegaLights (4), every node group
// Then the scene's modules with only its node groups (a specialization constant, frozen before the driver like the path
// tracer's: spirv_spec.h): the module with every group took 153 s cold, a scene's few groups a fraction of that.
#define SHADE_MASKED 24
#define SHADE_SLOTS (SHADE_FIXED + SHADE_MASKED)
// IDLE: compiled after every WANTED one (the modules with every node group: the fallback for a node of a new group)
enum { SHADE_NONE, SHADE_WANTED, SHADE_BUSY, SHADE_READY, SHADE_FAILED, SHADE_IDLE };

typedef struct RtFrameUbo { // std140, as RtFrame in rt_common.glsl
    float vp[16], vp_nj[16], prev_vp_nj[16];
    float cam_pos[4], cam_fwd[4], cam_right[4], cam_up[4], prev_pos[4], prev_fwd[4];
    int32_t res[4], frame[4];
    float jitter[4], p0[4], p1[4];
    int32_t lights[4]; // active lamps, candidates per pixel (MegaLights), spatial neighbors, light grid cells per axis
    float grid[4];     // light grid origin, cell size
    int32_t vt[4];     // virtual textures: images, feedback words, frame, 0
    float p2[4];       // motion: history weight of moving pixels, disocclusion depth tolerance, screen trace thickness, 0
    int32_t lights2[4]; // the lamp slots in use (the loops stop there: the free slots after it cost 8% of the shading), 0, 0, 0
    float cam_off[4];   // the camera's shift (tangent units; orthographic: m): x, y; z, w: 0 (R2: lens samples, camera windows)
    float fog_a[4], fog_b[4], fog_c[4]; // the volumetric fog on the lights' shadow rays and the indirect paths (R2): density, height, falloff, start; distance, center; albedo, anisotropy
    float lod[4];      // cluster LOD: pixels per unit of error at distance 1, threshold (pixels), on, 0
    int32_t view[4];   // view mode (RT_VIEW_*), first coarse triangle, clusters, 0
} RtFrameUbo;

typedef struct RtPush {
    int32_t a[4];
    float b[4];
} RtPush;

typedef struct RtDev {
    GpuDevice* d;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout layout;
    VkRenderPass rp_clear, rp_load;
    VkPipeline vis, cull, hiz, cache, filter, tsr, post, dyn, debug;
    VkPipeline shade[SHADE_SLOTS];
    volatile int32_t shade_state[SHADE_SLOTS];
    int shade_module[SHADE_SLOTS];      // a masked slot's module (0..7) and node groups (main thread, before queueing)
    uint32_t shade_groups[SHADE_SLOTS];
    int shade_masked;                   // masked slots in use
    int32_t shade_order[SHADE_SLOTS];   // waiting slots compile in the order they were asked for
    int32_t shade_order_next;
    // progress (rt_device_pipelines_progress): the batch since nothing was waiting, when each started and ended, and
    // the learned times (<cache>.times: the modules by number, the masked ones by module and groups)
    volatile int32_t shade_in_batch[SHADE_SLOTS];
    volatile double shade_t0[SHADE_SLOTS], shade_t1[SHADE_SLOTS];
    float shade_weight[SHADE_SLOTS];
    float fixed_secs[SHADE_FIXED];
    struct RtLearned {
        int32_t module;
        uint32_t groups;
        float secs;
    } learned[32];
    int learned_count;
    bool batch_open;
    VkPipelineCache pcache;
    char path[1024];
    TlThread* thread;
    TlThread* thread_view;    // a second compile thread for what a view asks for only (never behind the warm-up's)
    volatile int32_t files_lock; // the two threads write the cache and times files
    int32_t recent_module[8];    // the scene modules used lately (<cache>.recent): warmed first after an update
    uint32_t recent_groups[8];
    int recent_count;
    volatile int32_t quit;
    VkSampler nearest, linear;
    bool base_ok; // the small pipelines exist
    struct RtVolDev* vold;   // the volumetrics' pipelines (rt_vol.c)
    uint16_t* lut_cache;      // the last display LUT (RGBA16F texels) and its view
    ColorView lut_cache_view;
} RtDev;

typedef struct RtBuf {
    VkBuffer buf;
    VkDeviceMemory mem;
    VkDeviceSize size;
    VkDeviceAddress addr;
    void* map; // host-visible buffers: mapped while they live
} RtBuf;

typedef struct RtImage {
    VkImage img;
    VkDeviceMemory mem;
    VkImageView view;
    VkImageView mips[RT_HIZ_MIPS];
    VkFormat fmt;
    int w, h, d, levels;
} RtImage;

// A bottom level: an object's triangles (from the triangles as converted, placed by its instance's transform; or, once
// it deforms, from the current triangles with an identity transform), or the static level (a geometry per run).
typedef struct RtLevel {
    VkAccelerationStructureKHR as;
    RtBuf own;           // its buffer (levels made after the conversion), else in the shared one
    VkDeviceSize size, build_scratch, update_scratch;
    int obj;             // its object, -1: the static level
    bool from_verts;     // made from the current triangles (an object that deforms)
    int refits;          // refits since its last build
    int still;           // frames since it last changed shape
    bool build, refit;   // this frame
} RtLevel;

// What the GPU keeps per object of the engine (RtObj).
typedef struct RtObjGpu {
    int level, inst;           // its bottom level and instance, -1
    uint32_t corner_base;      // its corners (MeshVertex) in the corner buffer, UINT32_MAX: none
    uint32_t dyn_base;         // its triangle table (4 uints per triangle) in the dyn buffer, UINT32_MAX: none
    SkinGpu* skin;             // deformed by the GPU skinning (armature, shape keys)
    uint64_t skin_key;
    bool moved, deformed;      // this frame: its transform, its shape
    bool changed_last;         // last frame (its previous triangles are copied before this frame changes them)
    bool cpu_corners;          // its corners come from the CPU this frame (rt_dynamic.c's staging)
    bool dyn;                  // its triangles are made from its corners (moves too)
    // RTO_HAIR: this frame's ribbons (the corners from the GPU: hair_rt_record), the surface's object slot (-1)
    bool hpending;
    HairRibbonJob hjob;
    int hsurf;
} RtObjGpu;

struct RtView {
    RtDev* dev;
    GpuDevice* d;
    // the scene (rt_dynamic.c)
    bool has_scene, scene_new;
    RtCpuScene c;              // the converted scene kept on the CPU: kernel data, objects, lights, triangles added
    RtObjGpu* og;              // c.obj_cap
    RtLevel* lv;
    int nlv, lv_cap;
    int static_level;          // -1: none
    RtBuf kf, verts, attr, tex, clusters, lod, cull, rtmat, aabbs, verts0, attr0, vprev, xform, corners, dyn, ranges, geofirst,
        instances, blas_all, sblas_buf, tlas_buf, scratch, lgrid;
    VkAccelerationStructureKHR sblas, tlas;
    VkAccelerationStructureInstanceKHR* inst; // the instances (CPU copy)
    uint32_t ninst, inst_cap;
    uint32_t* geofirst_cpu;    // first triangle of every geometry of every instance (its custom index: the first entry)
    uint32_t ngeo, geo_cap;
    float* xf;                 // c.obj_cap * RT_XF: per object its move, flags, matrix now (rt_dyn.comp)
    uint32_t corner_cap, corner_used, dyn_cap, dyn_used;
    VkDeviceAddress scratch_addr;
    VkDeviceSize scratch_size;
    uint64_t struct_hash;
    int* kinds;                // RTO_* of the scene's objects at the last sync (scratch)
    int kinds_cap;
    bool* hidden_cpu;          // per object: hidden (the CDF of triangle lights)
    // what the next frame uploads and records
    bool up_kf_lights, up_kf_objs, up_kf_mats, up_xf, up_tlas, up_rtmat, up_lgrid, lights_changed;
    bool up_rain;                // the rain's header (and rows rain_y0..rain_y1 of its cells) go up with the next frame
    int rain_rev, rain_y0, rain_y1; // the rain map's revision in the kfloats
    uint32_t new_tri_first, new_tri_end; // triangles added since the last frame
    uint32_t new_cl_first, new_cl_end;   // clusters added
    uint32_t new_dyn_first, new_dyn_end; // triangle table entries added
    MeshVertex* stage;                   // CPU corners of this frame (objects deformed on the CPU)
    uint32_t stage_used, stage_cap;
    uint32_t* stage_at;                  // per object: its corners in `stage`
    float* lgrid_cpu;                    // the light grid (MegaLights), lgrid_floats
    uint32_t lgrid_words;
    int lgrid_dim;
    float lgrid_org[3], lgrid_cell;
    int active_lamps;
    uint32_t nclusters;
    // upload ring: a host-visible buffer per frame slot
    RtBuf ring[2];
    VkDeviceSize ring_used;
    // buffers and levels freed while frames in flight may use them
    RtBuf dead_buf[64];
    VkAccelerationStructureKHR dead_as[64];
    uint64_t dead_frame[64];
    int ndead;
    SkinDevice skin;
    bool skin_ok;
    float kd[KD_SIZE];
    int kd_flags;
    uint32_t node_groups; // the scene's node groups (SVMG_*): its shading module carries only these
    uint32_t ntris, nsph;
    // virtual textures (rt_vt.c)
    struct RtVt* vt;
    // what every frame keeps
    RtBuf rcache, stats, ubo, readback, counts; // counts: per ring slot the visibility's counters (host-visible)
    // images at the output size (the shading resolution uses their top-left corner)
    int w, h;
    uint32_t serial;
    RtImage vis, depth, hiz, gbn[2], gbz[2], albd, albs, direct, indd, inds, recd, recs, hdir[2], hd[2], hs[2], mom[2],
        tmp[6], emit, color, tsr[2], bloom, ldr, hdr, lut, motion, resv[2], over, hitd, hits, tmp6;
    bool lut_ok;
    ColorView lut_view;
    VkFramebuffer fb;
    VkDescriptorPool pool;
    VkDescriptorSet set[2];
    bool sets_written;
    VkCommandBuffer cmd[2];
    VkFence fence[2];
    bool inflight[2];
    VkQueryPool qp;
    uint32_t qp_valid; // bit per ring slot: its timestamps were written
    uint64_t frame;    // frames submitted since the view was made (the radiance cache's clock)
    int scene_frames;  // since the scene was set
    // the camera of the last frame
    bool have_prev;
    RenderCamera prev_cam;
    float prev_vp[16];
    int prev_iw, prev_ih;
    float prev_jx, prev_jy;
    int static_frames;
    int since_change; // frames since objects or lights last changed (the cache and the histories catch up fast)
    bool ldr_shader_read; // the display image is in SHADER_READ_ONLY_OPTIMAL
    RtStats st;
    bool fallback;
    float auto_scale; // automatic internal resolution (viewport)
    double auto_t;
    double rest_t;    // when the view (camera and scene) last moved: still for a moment, the automatic one goes to 1
    RtUpscaleFn up_fn;          // DLSS and the like in place of the TSR (rt_engine.h)
    void* up_user;
    bool up_raw;                 // it replaces the denoiser too (the frame's raw light goes to it)
    int up_misses;               // frames in a row it declined (its feature being made, or it failed): RR falls back
    bool scene_changing;         // objects or lights changed this frame: the histories stay short
    // the hair's ribbons (RTO_HAIR): a hair device of the view's own, made on the first hair
    HairDevice hair;
    bool hair_ok, hair_tried;
    struct RtVol* vol;           // volumetrics, depth of field, motion blur (rt_vol.c)
    struct RtJob* lent_to;       // its scene is in this final render's view (rt_job_start_lent)
    bool scene_cold;             // its scene came from a prewarm and no frame of it was rendered: the radiance cache is empty
    // A final render's view (rt_view_set_plain): its scene is converted at full quality, without virtual textures (every
    // image whole) and without the clusters' LOD hierarchy (every triangle); a property of the view, not of its scene
    // (outside the has_scene .. vt range that rt_view_swap_scene exchanges)
    bool plain;
};

// Helpers (rt_engine.c)
void rt_dev_save_cache(RtDev* r); // writes the pipeline cache file
void rt_shade_prefetch(RtView* v); // a scene loaded into the view: its shading module asked for (rt_engine.c)
bool rt_buf_create(GpuDevice* d, RtBuf* b, VkDeviceSize size, VkBufferUsageFlags usage, VkMemoryPropertyFlags props);
void rt_buf_destroy(GpuDevice* d, RtBuf* b);
VkCommandBuffer rt_begin_once(GpuDevice* d);
bool rt_end_once(GpuDevice* d, VkCommandBuffer cmd);
bool rt_buf_upload(GpuDevice* d, RtBuf* dst, const void* data, size_t size, VkBufferUsageFlags usage);
void rt_barrier_all(VkCommandBuffer cmd);
void rt_dispatch(VkCommandBuffer cmd, RtDev* r, VkPipeline p, const RtPush* pc, uint32_t gx, uint32_t gy);
RtPush rt_push_of(int a0, int a1, int a2);
void rt_view_wait(RtView* v);

// The scene on the GPU (rt_dynamic.c)
void rt_scene_free_gpu(RtView* v);
// Uploads a converted scene (taken: c is cleared) and builds its levels.
bool rt_scene_upload(RtView* v, RtCpuScene* c, char* err, size_t err_cap);
// Records what changed since the last frame (uploads, previous triangles, skinning, moves, deformations, clusters,
// levels, the top level), before the culling reads the clusters.
void rt_scene_record(VkCommandBuffer cmd, RtView* v, int slot);
// Space in the frame slot's upload ring (the ring grows between frames): its offset, NULL without memory.
void* rt_ring_alloc(RtView* v, int slot, VkDeviceSize size, VkDeviceSize* offset);
void rt_defer_buf(RtView* v, RtBuf* b);  // destroyed two frames later
void rt_collect_dead(RtView* v);         // destroys what is old enough (after waiting for a frame's fence)
// Something in the scene changes in the next frame (objects, lights): the histories stay short.
bool rt_scene_changing(const RtView* v);

// Virtual textures (rt_vt.c): the large images stay in RAM, the tiles a frame reads go to a pool on the GPU.
bool rt_vt_setup(RtView* v);                 // after the conversion: which images are virtual (their KIMG offsets)
void rt_vt_free(RtView* v);
void rt_vt_buffers(RtView* v, RtBuf** info, RtBuf** phys, RtBuf** fb);
VkDeviceSize rt_vt_upload_size(RtView* v);   // what rt_vt_record_uploads puts in the ring
void rt_vt_record_uploads(VkCommandBuffer cmd, RtView* v, int slot);
void rt_vt_frame_done(RtView* v, int slot);  // the feedback of a finished frame: the tiles to bring next
void rt_vt_ubo(const RtView* v, int32_t out[4]);
void rt_vt_record_feedback(VkCommandBuffer cmd, RtView* v, int slot); // after the shading
void rt_vt_set_budget(RtView* v, bool final);  // tiles uploaded per frame: more for a final render
uint32_t rt_vt_missing(const RtView* v);       // tiles the last finished frame missed (and not yet brought)
const uint32_t* rt_vt_texels(const RtView* v, size_t* n); // the resident texels (plain images and tails)

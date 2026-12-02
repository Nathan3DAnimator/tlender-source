// CPU path tracer running the shared shading kernel (src/kernel/), like the GPU renderer.
// The scene is copied when the render starts, so editing can continue while it runs.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "colormgmt.h"
#include "scene.h"

typedef struct RenderJob RenderJob;

// World-space copy of everything a renderer needs, shared by the CPU and GPU renderers.
// kfloats is the kernel data buffer (layout in kernel/kernel_types.h); triangles are stored
// apart because they are large: 9 floats of positions and RENDER_TRI_ATTR floats of attributes.
#define RENDER_TRI_ATTR 20 // n0 n1 n2 (9), uv0 uv1 uv2 (6), material, object, light (ints), pad
typedef struct RenderScene {
    int w, h, samples;
    float* kfloats;
    uint32_t nkfloats;
    float* verts;    // 9 per triangle
    float* tri_attr; // RENDER_TRI_ATTR per triangle
    uint32_t ntris;
    // Spheres (particles rendered as Halo): records after the triangles in verts (center, radius) and tri_attr
    // (material, object), primitives ntris .. ntris + nspheres - 1 (KD_NUM_TRIS, KD_FLAG_SPHERES).
    uint32_t nspheres;
    uint32_t* tex; // texels of every image (KIMG_* records in kfloats point into it)
    size_t ntex;
    LightAovMap aov; // what the light channels hold (KD_LG_COUNT; render_light.c)
    // Motion blur (kernel_motion.h): triangles mb_first .. mb_first + mb_count - 1 move. mb_blur: the image is blurred
    // (they leave the static acceleration structures); without it they only feed the Vector pass. mb_bounds: each one's
    // linear bounds in each of the mb_segments time segments (segment-major; lo0, hi0, lo1, hi1: 12 floats).
    uint32_t mb_first, mb_count;
    int mb_segments;
    bool mb_blur;
    float* mb_bounds;
    // The rigid motion objects (KMO_COUNT > 0: traced in their space) of the mb_nobj motion objects: their linear bounds
    // (segment-major, NaN for the ones that deform)
    int mb_nobj;
    float* mb_obj_bounds;
    float mb_vector_frames; // frames the motion interval spans: the Vector pass is the image motion over it
    // S35 (KD_MB_VEL_*): what moves by a velocity is base + time * span seconds from the frame (spheres: their boxes
    // hold the whole path)
    float mb_vel_base, mb_vel_span;
    // The node groups (SVMG_*, kernel_svm_types.h) of every program in kfloats: the GPU job compiles a pipeline with only
    // those interpreter cases. Code that emits another program must add its groups (SvmCompiled.node_groups).
    uint32_t node_groups;
    // render_next_build_patchable: what render_patch_apply needs to rewrite the lights, the materials, a World of one
    // color and the settings that only live in the KernelData without building the scene again (NULL otherwise)
    struct RenderPatch* patch;
} RenderScene;

// Camera of a render: the scene camera, or the 3D viewport's (Rendered viewport shading).
typedef struct RenderCamera {
    vec3 pos, fwd, right, up;
    float half_w, half_h; // tangents of the half field of view, or half sizes (m) when orthographic
    bool ortho;
    int width, height;
    // camera.h's projection beyond the half sizes; all zero is a pinhole camera as above (code that fills a
    // RenderCamera by hand must clear it first). A pixel at normalized coordinates (sx, sy) maps to
    // (sx * half_w + off_x, sy * half_h + off_y) (kernel_camera.h).
    int pano;                   // panoramic: CameraPano + 1 (0: perspective / orthographic)
    float off_x, off_y;         // shift (and the viewport's window through the camera)
    float aperture, focus;      // depth of field: lens radius (m; 0 = none) and focus distance (m)
    int blades;                 // aperture blades (< 3: round)
    float blade_rot;            // radians
    float aperture_ratio;       // anamorphic ratio (0 = 1)
    float clip_start, clip_end; // m; clip_end 0 = no far clip
    float fisheye_fov, fisheye_lens;
    float poly_k[5], cyl_radius; // Fisheye Lens Polynomial, Central Cylindrical (camera.h)
} RenderCamera;

bool render_scene_build(const Scene* s, RenderScene* out, char* err, size_t err_cap);
// The next scene build on this thread (render_start_ex, gpu_render_create...) gives every light a channel of its own,
// rendered white (the Rendered viewport's live light mix, light.h). Consumed by that build.
void render_next_build_live(bool live);
// The next scene build on this thread without a camera override (the final render, render levels and all) looks through
// the object `camera` (-1: render_find_camera) and, with `region` (x, y, w, h: pixels of the full image, y from the
// top; NULL: all of it), makes only that window, 1:1: the pictures and the job's buffers have the window's size, so a
// huge image can be rendered in parts. Consumed by that build.
void render_next_build_view(int camera, const int* region);
// cam NULL: the scene camera at the output resolution; samples 0: the scene's sample count.
bool render_scene_build_ex(const Scene* s, const RenderCamera* cam, int samples, RenderScene* out, char* err,
                           size_t err_cap);
void render_camera_from_scene(const Scene* s, int cam, int w, int h, RenderCamera* out);
// The half sizes, shift, projection and clipping of a camera.h view (render_camera_from_scene; the viewport fits the
// view to its window first).
void render_camera_apply_view(RenderCamera* out, const CameraView* cv);
// Writes the camera and the image size into a KernelData block (kfloats + KD_OFFSET).
void render_pack_camera(float* kd, const RenderCamera* cam);
// Tests: compile every material to a node program, even a plain Principled BSDF.
extern bool render_force_svm;
void render_scene_free(RenderScene* rs);
// Tests of the light tree (kernel_lighttree.h) on a built scene, from point P with normal N: the sum of every light's
// pick pdf, the largest gap between how often `draws` stratified picks choose a light and its pdf, and the largest
// relative gap between the pdf a pick returns and light_pick_pdf of that light. False: the scene has no tree.
bool render_light_tree_probe(const RenderScene* rs, vec3 P, vec3 N, int draws, double* pdf_sum, double* freq_err,
                             double* pick_err);

// --- Incremental updates (the Rendered viewport: app.c, gpu_render_patch) -------------------------------------------
// A light's power, color or place, a material's values, the World's color or the bounces change a few records of
// kfloats, not the triangles: the GPU job rewrites those parts (no scene conversion, no acceleration structures).
// Before, any of them rebuilt the scene and its BVH on the UI's thread: dragging a slider of a lamp stuttered.
typedef enum RenderPatchWhat {
    RPATCH_LIGHTS = 1 << 0,    // the lamps (settings, transforms, linking, channels) and the light objects' records
    RPATCH_MATERIALS = 1 << 1, // the materials' node programs (same size and node groups) and the emissive triangles' power
    RPATCH_WORLD = 1 << 2,     // a World of one color (KD_WORLD; portals see it)
    RPATCH_SETTINGS = 1 << 3,  // bounces, volume steps, pixel filter, Render X's cache radius and minimum samples
    RPATCH_OBJECTS = 1 << 4,   // the records of the objects without geometry (lights, cameras, empties)
    RPATCH_RAIN = 1 << 5,      // the rain's header (its settings, levels and time) and the scene time (the same rain map)
} RenderPatchWhat;

typedef struct RenderPatch {
    float* head;               // kfloats [0, head_n): tables, KernelData, materials, lights, CDF, objects, images, programs
    uint32_t head_n;
    float* tail;               // kfloats [tail_off, tail_off + tail_n): the lights' IES tables
    uint32_t tail_off, tail_n;
    uint32_t mat_off, light_off, cdf_off, obj_off;
    int nobj, ncomp, nlights, nlamps;
    int* prog_at;              // per scene material: where its program starts, and its size (floats)
    int* prog_size;
    int* light_mat;            // per light: an emissive triangle's material and object, -1 otherwise
    int* light_obj;
    float* power;              // per light: its share of the power (the CDF before normalizing)
    uint32_t tree_off;         // the light tree (kernel_lighttree.h; 0: none), rebuilt when the powers change
    float* light_box;          // per light: min and max (the triangle lights' boxes the tree needs)
    const void* img[256];      // the image table (TlImage, kind) and the images' revisions at build time
    int img_kind[256];
    uint32_t img_rev[256];
    uint32_t img_gpurev[256]; // TlImage.gpu_rev (made on the GPU: the texels read back in a new build)
    int nimg;
    bool live, variants, world_const, world_rec;
    float world_rgb[3], scene_r2, min_voxel;
    uint32_t groups;           // the node groups the job's kernel has
    int aov_count;
    RenderSettings rs;         // the settings of the build
    uint32_t rain_off;         // the rain's block (0: no rain) and its map's revision at build time
    int rain_rev;
    float rain_hdr[48];        // RPATCH_RAIN: the block's header (RAIN_DATA_SIZE floats)
    // after render_patch_apply: the parts of kfloats to upload
    uint32_t dirty_lo, dirty_hi; // in head (lo >= hi: none)
    bool tail_dirty, rain_dirty;
} RenderPatch;

// The next scene build on this thread keeps a RenderPatch in RenderScene.patch (consumed by that build).
void render_next_build_patchable(bool on);
// Rewrites `what` of the patch's copy of kfloats for the scene as it is now. False: it takes a new build (the triangles,
// the image table, the kernel variant, the number of lights or a program's size changed); the copy is then unusable.
bool render_patch_apply(const Scene* s, RenderPatch* p, unsigned what);
void render_patch_free(RenderPatch* p);
// The settings fields render_patch_apply rewrites (and those that change no kfloats at all) zeroed: equal keys means
// RPATCH_SETTINGS can bring the rest up to date. The viewport's hash keeps the two apart (viewport_hash.c).
void render_settings_struct_key(const RenderSettings* in, RenderSettings* out);

typedef struct RenderStatus {
    bool finished;  // every sample done, or cancelled
    bool cancelled;
    int width, height;
    int samples_done; // complete passes over the whole image
    int samples_total;
    int threads;
    uint32_t triangles;
    double elapsed;   // seconds
    bool compiling;   // GPU: waiting for the driver to compile the kernel (first use of a variant)
    bool fallback;    // GPU: rendering with a ready kernel with more features while the scene's own compiles
    bool simplified;  // ...a kernel without node programs (each material's constant Principled): the samples start over
                      // with the scene's own once compiled
    float kernel_fraction; // GPU, compiling or simplified: how far the job's own kernel got (by its expected time),
    float kernel_left;     // ...and the seconds left (estimated)
    // Render X: the irradiance cache prepass, passes done of the total and the fraction (0 total: no prepass)
    int prepass_done, prepass_total;
    float prepass_fraction;
} RenderStatus;

// Scene camera used for rendering: the active object if it is a camera, else the first camera.
int render_find_camera(const Scene* s);
// Field of view of a camera for an image aspect ratio (Blender's 36 mm sensor, automatic fit).
void render_camera_fov(float lens_mm, float aspect, float* hfov, float* vfov);
// The pixel filter's inverse CDF (FILTER_TABLE_SIZE offsets in pixels), as Cycles' filter table: PixelFilter, width.
void render_pixel_filter_table(float* table, int type, float width);

RenderJob* render_start(const Scene* s, int threads, char* err, size_t err_cap);
RenderJob* render_start_ex(const Scene* s, const RenderCamera* cam, int samples, int threads, char* err, size_t err_cap);
void render_cancel(RenderJob* job);
void render_get_status(RenderJob* job, RenderStatus* st);
// Current mean image and first-hit albedo/normal guides, float3 per pixel (guides may be NULL).
void render_read(RenderJob* job, float* color, float* albedo, float* normal);
// The Vector pass, Blender's (the first hit's motion in pixels per frame towards the previous frame: x, y, and the next
// one: z, w; y up), 4 floats per pixel: what the compositor's Vector Blur reads. Zeros without motion data (Render >
// Motion Blur, or the Vector pass of Output > Passes). render_vectors_from_motion turns the kernel's sums into it.
void render_read_vectors(RenderJob* job, float* vec4);
// Film > Transparent (RenderSettings.film_transparent): the mean alpha per pixel (1 without it). The color stays
// premultiplied (the World left out where the alpha is below 1), as Cycles' combined pass.
void render_read_alpha(RenderJob* job, float* alpha);
void render_vectors_from_motion(float mx, float my, float frames, float* out4);
// Writes the current image as 8-bit sRGB RGBA (width * height * 4 bytes) through the scene's view (colormgmt.h).
void render_resolve(RenderJob* job, const ColorView* view, uint8_t* rgba);
// Display transform of a float3 image into 8-bit sRGB RGBA (look None, gamma 1).
void render_tonemap_image(const float* color, int w, int h, float exposure, int view_transform, uint8_t* rgba);
// Same through tables for the final encodes (within one 8-bit level), rows `stride` pixels apart: the Rendered viewport.
void render_tonemap_image_fast(const float* color, int w, int h, float exposure, int view_transform, uint8_t* rgba,
                               int stride);
// The full view (look, gamma): exact, or `fast` like render_tonemap_image_fast.
void render_tonemap_view(const float* color, int w, int h, const ColorView* view, uint8_t* rgba, int stride, bool fast);
// The color view of the scene's render settings (Blender's view_settings).
static inline ColorView render_color_view(const RenderSettings* rs) {
    ColorView v = { rs->view_transform, rs->look, rs->exposure, rs->gamma };
    return v;
}
// Linear (scene-referred) average of the current image, for tests.
void render_average(RenderJob* job, float out_rgb[3]);
void render_free(RenderJob* job); // cancels, waits for the threads and frees everything
// Light channels (light groups, the light mixer: light.h): how many, what they hold, and their means (count x w x h x
// float3, in the order of the map).
int render_channel_count(RenderJob* job);
int render_volume_channel(RenderJob* job); // the channel of the volume AOV (S36), -1: none
void render_channel_map(RenderJob* job, LightAovMap* out);
void render_read_channels(RenderJob* job, float* out);

// Display transform of one linear value (exposure in stops), result in [0, 1] sRGB-encoded.
float render_tonemap(float linear, float exposure, int view_transform);

// One node tree evaluated on the CPU outside a render (render.c): node previews, the World in Material Preview, a
// material's volume in the viewport. The tree is compiled on the main thread (the compiler and the image cache are
// not thread safe); the evaluations only read and can run on any thread.
typedef struct RenderShaderEval RenderShaderEval;
enum { RSE_MATERIAL = 0, RSE_WORLD = 1, RSE_PREVIEW = 2 };
// mode: a material tree, a World tree, or the output `sock` of `node` (RSE_PREVIEW). object_to_world and the box
// bmin..bmax (object space) give Object and Generated coordinates. NULL without memory.
RenderShaderEval* render_shader_eval_new(const NodeTree* t, int mode, int node, int sock, mat4 object_to_world, vec3 bmin,
                                         vec3 bmax);
void render_shader_eval_free(RenderShaderEval* e);
bool render_shader_eval_has_volume(const RenderShaderEval* e);
// The World's radiance seen along d (RSE_WORLD).
void render_shader_eval_world(const RenderShaderEval* e, vec3 d, float rgb[3]);
// The surface at P (normal N, toward the viewer wo, UV u v) under a key and a fill light: emission plus the lit
// closure (a preview's look).
void render_shader_eval_shade(const RenderShaderEval* e, vec3 P, vec3 N, vec3 wo, float u, float v, float rgb[3]);
// The surface's PBR terms at P (the bake of the Rivora Engine export, tlend_engine.c): base color (diffuse + metal tint, or
// what a glass lets through), roughness and metallic from the lobes, the shading normal (world, the lobes' mean) and the
// emission. T: the surface's tangent (normal maps), zero for none.
typedef struct RenderPbr { float base[3], roughness, metallic, normal[3], emission[3]; } RenderPbr;
void render_shader_eval_pbr(const RenderShaderEval* e, vec3 P, vec3 N, vec3 T, float u, float v, RenderPbr* out);
// The value of an RSE_PREVIEW evaluator of a color / value / vector output at P, unlit (its raw value).
void render_shader_eval_value(const RenderShaderEval* e, vec3 P, vec3 N, vec3 T, float u, float v, float rgb[3]);
// The volume at P: extinction (mean of the channels), scattering albedo (rgb), emission (rgb).
void render_shader_eval_volume(const RenderShaderEval* e, vec3 P, float out[7]);
// The same per channel: extinction (rgb), scattering (rgb), emission (rgb) and the phase's anisotropy g.
void render_shader_eval_volume_coeffs(const RenderShaderEval* e, vec3 P, float out[10]);

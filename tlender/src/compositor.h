// The compositor (Blender 5.x's, CPU device): evaluates a compositing node tree (comp_nodes.h) over the render's passes,
// for the Composite / Group Output result, the active Viewer and the File Outputs. No UI here (also in the tests).
//
// Values follow Blender's compositor: a socket carries a single value or an image with a domain (size and a 2D affine
// transformation in the "virtual compositing space", centered at the image's center). Pixel-wise nodes work on the
// domain of their main input and realize the others onto it; the transform nodes only change the domain; the outputs
// realize onto the render size. Images are float, 1 channel (Float) or 4 (Color: premultiplied RGBA; Vector), row 0 at
// the bottom like Blender's.
//
// Every node's outputs are cached with a hash of what produced them (its settings and the hashes of its inputs): an
// evaluation after changing one value recomputes that node and what is downstream of it only.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "nodes.h"

typedef struct Compositor Compositor;

// The render passes the Render Layers node gives (top row first, like render_read; NULL: not available).
typedef struct CompPasses {
    int width, height;
    const float* combined; // RGB, 3 per pixel (the shown image: the denoised one when there is one)
    const float* alpha;    // 1 per pixel (NULL: opaque)
    const float* noisy;    // RGB (the render before denoising), NULL: the combined
    const float* depth;    // 1 per pixel: camera Z distance (Blender's Depth)
    const float* normal;   // 3: first-hit world normal
    const float* albedo;   // 3: first-hit albedo (Diffuse Color / Denoising Albedo)
    const float* vector;   // 4: Blender's Vector pass (motion to the previous frame xy, to the next zw, in pixels)
    // The render layers' passes (render_layers.h), 1 per pixel, NULL when not computed
    const float* ao;
    const float* shadow;       // the shadow catchers' shadow (1 = no shadow)
    const float* object_matte; // the objects' coverage
    const float* catcher_matte;
    const float* volume;       // 3: the Volume pass (S36: the media seen from the camera), NULL: none
    uint64_t revision;     // changes with the pixels (a new render): the caches downstream are recomputed
} CompPasses;

// An Image node's pixels, prepared by the caller (scene linear, premultiplied RGBA, row 0 at the bottom).
typedef struct CompImagePixels {
    int width, height;
    const float* rgba;
    uint64_t revision;
} CompImagePixels;


// A movie clip's frame and what the Tracking nodes need of it (the app makes it from movieclip.h).
typedef struct CompClip {
    int width, height;
    const float* rgba;     // premultiplied linear RGBA, row 0 at the bottom (NULL: no frame)
    uint64_t revision;     // changes with the pixels and the data
    // the lens (pixels, y down): Polynomial k1 k2 k3 / Division k1 k2 / Brown + p1 p2 (movieclip.h's LensModel)
    float focal, cx, cy;
    int model;
    float k[3], p[2];
    // the 2D stabilization of the frame (pixels, x right, y down; radians; factor), and whether it is on
    bool stab;
    float stab_tx, stab_ty, stab_angle, stab_scale;
    // the shot's look (track_light.h)
    float grain[3], grain_size, blur_px, white[3];
} CompClip;
typedef struct CompInput {
    const CompPasses* passes;
    int render_w, render_h; // the compositing domain (the render's size); 0: the passes' size
    int frame;
    // The scene camera (Defocus from depth): lens and sensor in mm, focus distance in m (0: Blender's 50 mm, 36 mm, 10 m)
    float camera_lens_mm, camera_sensor_mm, focus_distance;
    // Image node pixels by path (NULL result: the node outputs black); called from the evaluating thread.
    const CompImagePixels* (*image)(void* user, const char* path);
    void* image_user;
    // Denoise node: runs the denoiser (denoise.h by default); NULL denoise: the image passes through.
    bool (*denoise)(void* user, const float* rgb, const float* albedo, const float* normal, float* out, int w, int h,
                    bool hdr);
    void* denoise_user;
    // File Output nodes write when write_files is set: the path ("//" the .tlend's folder, "####" the frame) and the
    // image (premultiplied RGBA, row 0 at the bottom) go to write_image (the app writes in the scene's output format).
    bool write_files;
    const char* blend_dir; // the .tlend's folder ("" / NULL: Documents)
    bool (*write_image)(void* user, const char* path, const float* rgba, int w, int h, char* err, size_t err_cap);
    void* write_user;
    // Mask nodes (rotoscoping, mask.h): the mask by name (NULL: the node outputs 0); called from the evaluating thread,
    // so the caller hands a snapshot that stays put during the evaluation.
    const struct Mask* (*mask)(void* user, const char* name);
    void* mask_user;
    // Cryptomatte nodes: the render's ID pass of a kind (cryptomatte.h; NULL: none, the node outputs nothing). Called
    // from the evaluating thread: the caller hands passes that stay put during the evaluation.
    const struct CryptoPass* (*crypto)(void* user, int kind);
    void* crypto_user;
    volatile int* cancel;  // set by another thread: the evaluation stops (returns false)
    size_t cache_budget;   // bytes kept between evaluations (0: 2 GB)
    // Movie clips (the Tracking nodes): a clip's frame and data by name at a scene frame (NULL: unknown clip). Called
    // from the evaluating thread.
    const struct CompClip* (*clip)(void* user, const char* name, int scene_frame);
    void* clip_user;
} CompInput;

// A result image (the caller frees rgba): RGBA premultiplied, row 0 at the bottom.
typedef struct CompImage {
    int width, height;
    float* rgba; // NULL: none
} CompImage;

typedef struct CompStats {
    double ms;              // the last evaluation
    int nodes_run, nodes_cached;
    size_t cache_bytes;
    int files_written;
    double node_ms[NT_MAX_NODES]; // time of each node in the last evaluation (0: cached / not needed)
} CompStats;

Compositor* comp_create(void);
void comp_free(Compositor* c);
void comp_clear_cache(Compositor* c);

// Evaluates the tree. composite: the Group Output / Composite node's image at the render size (rgba NULL when the tree
// has none); viewer: the active Viewer's (the tree's active node when it is a Viewer, else the first). False when
// cancelled or out of memory (err says why).
bool comp_evaluate(Compositor* c, const NodeTree* t, const CompInput* in, CompImage* composite, CompImage* viewer,
                   char* err, size_t err_cap);
const CompStats* comp_stats(const Compositor* c);

// The tree's hash of everything that changes its result (not the node positions / selection): the app evaluates
// again when it changes.
uint64_t comp_tree_hash(const NodeTree* t);
// The default tree of a new compositing setup (Blender's): Render Layers -> Group Output, and a Viewer.
void comp_tree_default(NodeTree* t);
// The node whose result shows in the Viewer: the active node when it is a Viewer, else the first Viewer; -1.
int comp_active_viewer(const NodeTree* t);
// The output node: Group Output, else Composite; -1.
int comp_output_node(const NodeTree* t);

// --- Shared with the node implementations (comp_*.c) ---------------------------------------------------------------
// Blender's filter kernels (BLI_math_filter: Box, Tent, Quad, Cubic, Catrom, Gauss, Mitch) by blur type value.
float comp_filter_kernel(int blur_type, float x);

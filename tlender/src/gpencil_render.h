// Grease Pencil in the final render (F12, Ctrl+F12, the command line's --render; plan F7, notas-dev/grease-pencil.md).
// As Blender does with Cycles, the strokes are not traced: they are rasterized after the engine's image is done (and
// after its denoise) and composited OVER it in scene linear, before the compositor and the view transform. Every
// engine (Ray Tracing CPU / GPU, Render X, Real-Time), the PC and Tlender Mobile take the same CPU path, so the image
// is the same everywhere and testable without a GPU. The raster runs gp_expand_vertex and
// gp_fragment_coverage's formula, four pixels at a time (gpencil_gpu.h: the viewport's shader math). No onion ghosts.
// Without a depth pass the strokes are on top of the
// render (Blender's behavior when the Z pass is off); depth may be given for a later step.
//
// Ownership and threads:
// - gp_render_snapshot (MAIN THREAD): builds a GpRenderSnap (malloc'd) with gp_build_object for each rendered
//   OBJ_GPENCIL object (object_renders; the render layer's exclusions) at the frame, with its world matrix. The snapshot
//   owns those arrays (no pointer into the Scene): the scene may change while the render runs.
// - gp_render_composite (ANY THREAD, the render's worker included): reads the snapshot only; writes only `rgba`.
// - gp_render_snapshot_free (any thread: it owns plain memory only). The app makes the snapshot when the render job
//   starts (the frame being rendered) and frees it after compositing; Ctrl+F12 makes one per frame.
//
// Onda 1 (the F12 in threads, composed ONCE per render): the snapshot is fixed, so the strokes become one premultiplied
// layer (gp_render_layer) made once, off the main thread (GpRenderTask); every progressive update and the final image only
// lay it over the engine's image (gp_render_layer_over*, O(pixels)). src-over is associative: layer over image equals the
// old stroke-by-stroke composite up to float rounding (tests compare with a tolerance; bands are compared byte by byte).
//
// Onda 2: the raster reads a build index as point index >> 2 (slice D's corners, gpencil_gpu.h): the bevels come from
// gp_expand_vertex like the viewport's. The per-stroke MAX stays the rule; the viewport's layer pass (slice C) matches it
// on the interiors and stays at or below it on the edges, and gp_render_layer is the reference its read-back is compared
// with (gpencil-paridade). Slice E, the known limits: the viewport lays its layer over the scene in display space (its
// window is UNORM, as for everything translucent there), so half black over white is about 128 in the viewport and 188
// here; over opaque Grease Pencil the two match (<= 2/255). And the viewport shows the strokes without the scene's view
// transform (AgX...), in Rendered too, which this composite goes through.
#pragma once
#include <stdbool.h>
#include <stdint.h>

struct Scene;
struct RenderCamera;

typedef struct GpRenderSnap GpRenderSnap;
// NULL when no rendered Grease Pencil object shows at scene_frame (nothing to composite), or without memory (*oom, may
// be NULL, says which; the render goes on without the strokes and the status bar tells).
GpRenderSnap* gp_render_snapshot(struct Scene* s, int scene_frame, bool* oom);
void gp_render_snapshot_free(GpRenderSnap* snap); // NULL-safe

// Composites the snapshot over rgba (w x h x 4 floats, linear, PREMULTIPLIED alpha as the render's Combined; top row
// first) through cam (pinhole or orthographic with shift; a panoramic camera composites nothing and returns -1).
// depth: NULL, or w x h camera distances (m) the strokes are tested against (later). Per stroke: coverage accumulated as
// the max over its triangles (no double blending at the joins), then src-over: dst = src.rgb * a + dst * (1 - a), the
// alpha the same way (Film > Transparent keeps it). Returns the strokes drawn. Onda 1: gp_render_layer (bands =
// 4 x tl_pool_threads(), depth as given) then gp_render_layer_over; 0 without memory (rgba untouched). cli.c and the tests
// keep calling it.
int gp_render_composite(const GpRenderSnap* snap, const struct RenderCamera* cam, float* rgba, int w, int h,
                        const float* depth);

// The strokes alone over TRANSPARENT: w x h x 4 floats, linear, premultiplied, top row first. Owned by whoever made it
// (gp_render_layer_free); plain memory, any thread.
typedef struct GpRenderLayer {
    float* rgba;      // malloc'd; NULL when empty
    int w, h;
    int y0, y1;       // the rows with any coverage (y0 > y1: none): the over skips the rest
    int strokes;      // strokes drawn (gp_render_composite's count); -1: panoramic camera, nothing composed
} GpRenderLayer;
// ANY THREAD: reads snap and cam only, writes only out. The image is cut in `bands` horizontal bands (>= 1) run with
// tl_parallel_for (from a pool worker or while another thread runs the pool: serially, the same result); every band runs
// every span in snapshot order on its own rows only, with its own part of the stroke buffer (w x h x 20 bytes in all), so
// the bytes are the SAME for any bands value. Each build point is expanded ONCE (its four corners together,
// gp_expand_vertex's math) per batch of at most 512 Ki vertex slots (bounded memory: about 32 bytes per slot of the batch; the vertices of a single stroke longer than
// that are expanded as drawn), not once per triangle; a span resolves only the pixels it touched (a list per band), not
// its whole box. Pixels are worked out four at a time (gpencil_simd.h). cancel: NULL or a flag another thread sets to
// non-zero (checked between batches and spans; returns false soon). depth: as gp_render_composite. False without memory
// or cancelled (out zeroed; free it anyway).
bool gp_render_layer(const GpRenderSnap* snap, const struct RenderCamera* cam, int w, int h, const float* depth, int bands,
                     volatile int32_t* cancel, GpRenderLayer* out);
void gp_render_layer_free(GpRenderLayer* l); // NULL-safe, zeroes it
// dst = layer + dst * (1 - layer.a), only rows y0..y1: interleaved rgba (w x h x 4, in place) / the app's planes (rgb
// w x h x 3 and alpha w x h; in and out may be the same arrays, else out first takes the whole of in). Any thread; same w
// and h as the layer.
void gp_render_layer_over(const GpRenderLayer* l, float* rgba);
void gp_render_layer_over_planes(const GpRenderLayer* l, const float* rgb_in, const float* alpha_in, float* rgb_out,
                                 float* alpha_out);

// The app's background composition of one render (F12) or one frame (Ctrl+F12).
// Ownership: gp_render_task_start TAKES snap (the task frees it; on NULL the caller still owns it) and copies cam; the
// task owns its thread (tl_thread_start), the layer and the cancel flag. Threads: start / layer / free on the MAIN
// THREAD only; the task's thread runs gp_render_layer(bands = 4 x tl_pool_threads()) and publishes the end with
// tl_atomic_store(done, 1) after the layer is complete (sequentially consistent atomics: the main thread's
// tl_atomic_load(done) == 1 sees the whole layer). No Scene pointer anywhere in the task.
typedef struct GpRenderTask GpRenderTask;
GpRenderTask* gp_render_task_start(GpRenderSnap* snap, const struct RenderCamera* cam, int w, int h);
// The layer when done: NULL while it runs (wait false: the progressive updates show the image without the strokes until
// then) or when it failed (*failed true, may be NULL: without memory; the status bar says so once). wait true (the final
// image): joins first. The pointer stays valid until gp_render_task_free.
const GpRenderLayer* gp_render_task_layer(GpRenderTask* t, bool wait, bool* failed);
// Sets cancel, joins, frees the snapshot, the layer and the task. NULL-safe. (app.c's gp_render_drop.)
void gp_render_task_free(GpRenderTask* t);

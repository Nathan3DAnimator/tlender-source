// Automatic rotoscoping without a learned model (roto_auto.c): what After Effects' Roto Brush and Silhouette's
// Power Mattes do, from classic computer vision.
//   - Segmentation at a frame from a box and/or clicks (foreground / background): GrabCut (Rother et al. 2004): color
//     Gaussian mixtures of the object and of the rest, a graph cut (Boykov-Kolmogorov max-flow) on the pixel grid with
//     contrast-sensitive edges, iterated; first at a working resolution, then again at full resolution in a narrow
//     band around the boundary.
//   - Edge refinement ("hair" matting): a color guided filter (He et al. 2010) on the boundary band turns the binary
//     cut into a soft alpha that follows fine detail (hair, fur, motion blur).
//   - Propagation in time: dense optical flow (a DIS-like patch inverse search, Kroeger et al. 2016, coarse to fine)
//     moves the previous frame's matte to the next frame as a prior; a graph cut in a band around the moved boundary,
//     with the color models updated from the confident pixels, finds the new boundary; then the refinement.
//   - Mattes to shapes: the matte's outline (marching squares), simplified and resampled to a fixed point count, with
//     the points of consecutive frames matched, becomes an animated spline (keys at every frame).
// No UI here (also in the tests). The learned model (SAM 2, roto_sam.h) takes over when its files are installed
// (RotoAutoParams.engine); this path works without downloads.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mask.h"
#include "roto_track.h"
#include "video_in.h"

// A color image, linear-ish RGB in 0..1 (3 floats per pixel), row 0 at the bottom.
typedef struct RotoRGB {
    int w, h;
    float* p;
} RotoRGB;
void roto_rgb_free(RotoRGB* c);
bool roto_rgb_from_rgba(RotoRGB* c, const uint8_t* rgba, int w, int h); // RGBA8 rows top first -> bottom first

typedef struct RotoAutoParams {
    int work_size;      // the working resolution's larger side (pixels)
    int iterations;     // GrabCut iterations at the key frame
    float smoothness;   // the graph cut's edge weight (GrabCut's gamma)
    float prior;        // how much the moved matte counts when propagating (0..)
    int band;           // propagation: the band around the moved boundary (working pixels)
    int refine_band;    // full resolution: the band of the second cut and of the matting (pixels)
    int matting_radius; // guided filter radius (full resolution pixels; 0: no soft edges)
    float matting_eps;  // guided filter regularization (smaller: follows the image more)
    int engine;         // RotoEngine: who segments and propagates
    // The key's fine matte after the segmentation (roto_matte.h): who mattes (RotoMatting: auto = ViTMatte when
    // installed, else the own; edge = the soft edge of before), the adaptive trimap's band and detail, ViTMatte-B.
    int matting;
    float key_band, key_detail;
    bool key_hq;
    // A2 (roto_cutout.h): the alpha kept steady in time when propagating (0..1, 0 off), the background a green / blue
    // screen (RotoScreen; its color, < 0 estimated; how much it drives the alpha) and the despill of the cutout.
    float key_temporal;
    int key_screen;
    float key_screen_rgb[3];
    float key_screen_weight;
    float key_despill;
} RotoAutoParams;
void roto_auto_params_default(RotoAutoParams* p);

// The automatic rotoscoping's engine: SAM 2 (roto_sam.h, a learned video segmentation model, when its files are
// installed) or this file's own path. Auto: SAM 2 when it is there, else the own path (the report says why).
typedef enum RotoEngine { ROTO_ENGINE_AUTO, ROTO_ENGINE_SAM, ROTO_ENGINE_OWN } RotoEngine;

// What the last roto_auto_run used (for the UI and the bench): SAM 2 or not, why not, the device, seconds per stage
// (SAM: encoder, memory attention, decoder, memory encoder, preprocessing).
typedef struct RotoAutoReport {
    bool sam;
    char device[64];
    char note[512];
    double times[5];
    int frames;
    // the fine matte: RotoMatting used (-1: none ran), its model and device, why not ViTMatte, seconds in all
    int matting;
    char matte_device[64];
    char matte_note[256];
    double t_matte;
} RotoAutoReport;
const RotoAutoReport* roto_auto_last_report(void);

// The full-resolution soft edge of a binary matte (alpha >= 128 inside): the guided filter in a band around the
// boundary (the matting of the own path, without its color cut). In place.
bool roto_auto_soften(const RotoRGB* img, const RotoAutoParams* p, uint8_t* alpha);
// He et al.'s color guided filter of p (w * h floats, the crop x0, y0 of img), radius r, regularization eps; in place.
bool roto_guided_filter(const RotoRGB* img, int x0, int y0, int w, int h, float* p, int r, float eps);

// The color models carried from frame to frame.
typedef struct RotoModel RotoModel;
RotoModel* roto_model_create(void);
void roto_model_free(RotoModel* m);

// A seed in pixels of the image: a box (x0 > x1: none) and labeled points (label 1 foreground, 0 background), each a
// disk (a pin) of radius radii[i] (NULL: `radius` for all).
typedef struct RotoSeedPx {
    float box[4];
    int count;
    const float (*pts)[3];
    float radius;
    const float* radii;
} RotoSeedPx;

// The pins' circles written into an alpha (w * h, row 0 at the bottom): 255 inside the include ones, 0 inside the
// exclude ones (what the user said wins over the segmentation).
void roto_seed_apply_pins(const RotoSeedPx* pins, int w, int h, uint8_t* alpha);

// Segments img from a seed: alpha (w * h bytes, row 0 at the bottom, 0..255). model: filled for propagation (may be
// NULL). False without memory or without anything to start from.
bool roto_auto_segment(const RotoRGB* img, const RotoSeedPx* seed, const RotoAutoParams* p, RotoModel* model,
                       uint8_t* alpha);
// The next frame's matte from the previous frame's: prev / next images (same size), prev_alpha in, next_alpha out.
bool roto_auto_propagate(const RotoRGB* prev, const uint8_t* prev_alpha, const RotoRGB* next, const RotoAutoParams* p,
                         RotoModel* model, uint8_t* next_alpha);

// Dense optical flow from b to a (for each pixel of b, where it was in a): fx, fy (w * h of b). Grey images of the same
// size. False without memory.
bool roto_flow(const RotoGray* a, const RotoGray* b, float* fx, float* fy);
// The same at most ~side pixels wide (halved until it fits), upsampled to the size of a.
bool roto_flow_limited(const RotoGray* a, const RotoGray* b, int side, float* fx, float* fy);

// The clip's frames in color (the caller frees with roto_rgb_free).
typedef bool (*RotoColorFn)(void* user, int frame, RotoRGB* out);

// Runs the automatic rotoscoping of a matte layer: the frame `from` is segmented from its seed (mask_seed_get) when
// it has no matte yet (or `resegment`), then the matte is propagated to `to` frame by frame. With SAM 2, other frames of the
// run with a seed are conditioning frames too (corrections), and its masks get the soft edge (roto_auto_soften). Progress and cancel
// through tasks.h. Returns the frames made, -1 with err.
int roto_auto_run(Mask* m, int layer, int from, int to, bool resegment, RotoColorFn get, void* user,
                  const RotoAutoParams* p, char* err, size_t err_cap);

// --- Speed (26/11/2026): quality presets, the clip from any thread and the job on a thread of its own ------------------

// What the user picks instead of engines and mattings. Fast: the segmentation and its soft edge only (SAM 2 + the guided
// filter: the preview, ~0.3 s a frame); Good: the key's fine matte (trimap + ViTMatte-S when installed, else the own
// matting) and the steadiness in time; Max: the same with ViTMatte-B when installed. The defaults
// (roto_auto_params_default) are Max (ViTMatte-B when there, else S).
typedef enum RotoQuality { ROTO_QUALITY_FAST, ROTO_QUALITY_GOOD, ROTO_QUALITY_MAX } RotoQuality;
void roto_auto_params_quality(RotoAutoParams* p, RotoQuality q); // sets matting / key_hq, the rest untouched
RotoQuality roto_auto_params_quality_of(const RotoAutoParams* p);

// A clip's frames readable from any thread (video_in.h is thread safe; a still image is read from its file): the scene
// image's path, its kind (VideoKind; VIDEO_NONE a still) and its image user (scene frame -> clip frame).
typedef struct RotoClip {
    char path[1024];
    int kind;
    ImageUser user;
    // nonzero: a frame not decoded yet is not waited for any more (the job's cancel, set by roto_job_start; NULL: waits)
    volatile int32_t* cancel;
} RotoClip;
bool roto_clip_color(void* clip, int frame, RotoRGB* out); // a RotoColorFn over a RotoClip

// The job: the automatic roto on a thread of its own, so the interface never waits for it.
//   - A pin (ROTO_JOB_SEGMENT, from == to): the frame segmented from its seed; the preview (SAM 2 + soft edge, the
//     frame's encoder output cached: a new pin on it runs only the decoder) comes at once, the fine matte when no
//     other pin came for 0.35 s (Good / Max).
//   - Propagate (ROTO_JOB_PROPAGATE): the preview frame by frame from `from` to `to` (the frames show up as they come),
//     then, with Good / Max, the fine matte of each frame (the next frame's trimap made on the CPU while the GPU mattes
//     this one). Again after a correction: it stops where SAM's mask meets the one the run before left (IoU >= 0.993 on
//     5 frames in a row, same quality and parameters) or at the next frame with pins of its own; the rest stays.
// The layer is copied when the job starts (its seeds and mattes); the frames come back through roto_job_poll, which the
// main thread calls every frame of the editor. A new job cancels the running one (what it made stays).
typedef enum RotoJobKind { ROTO_JOB_SEGMENT, ROTO_JOB_PROPAGATE, ROTO_JOB_PRELOAD } RotoJobKind;
typedef struct RotoJobInfo {
    bool running;        // a job is running or waiting to
    int job, kind;       // its number (each start a new one), RotoJobKind
    int pass;            // 1 the preview (or the only pass: no SAM, Fast), 2 the fine matte
    int done, total;     // frames of this pass
    int frame;           // the last frame done (the playhead may follow it)
    char stage[96];      // what it does now, translated ("Carregando o SAM 2", "Prévia", "Recorte fino")
    double t0, seconds;  // when it started, seconds since then (at the end: in all)
    // the end (once, by the roto_job_poll that sees it)
    bool finished, cancelled;
    int made;            // frames made in the first pass, -1 with err
    int stopped_at;      // a repropagation's early stop: the last frame redone (INT_MIN: none)
    char err[256];
    RotoAutoReport report;
} RotoJobInfo;
// Starts a job on layer `layer` (a matte layer) of m. resegment: ROTO_JOB_PROPAGATE from the seed even when `from` has a
// matte (a pin always resegments). False with err (no such layer, no memory).
bool roto_job_start(Mask* m, int layer, int kind, int from, int to, bool resegment, const RotoClip* clip,
                    const RotoAutoParams* p, char* err, size_t err_cap);
void roto_job_cancel(void); // what it made stays
bool roto_job_running(void);
// Main thread: moves the frames the job finished into their layer (mask_touch) and fills info; returns the frames
// moved. A frame whose mask or layer is not there any more (deleted, renamed, an undo) is dropped and the job cancelled.
int roto_job_poll(MaskSet* set, RotoJobInfo* info);
// The tests and the bench: polls until no job runs; info: the last end seen.
void roto_job_wait(MaskSet* set, RotoJobInfo* info);
// Loads SAM 2 (and ViTMatte unless Fast) on the job's thread when nothing runs (the editor's pin tool chosen), so the
// first pin does not wait for them (~4 s).
void roto_job_preload(const RotoAutoParams* p);

// --- The guided cut (the editor's Recortar tab and the canvas' line): its five steps -------------------------------------
// 1 Vídeo (a clip), 2 Marcar (pins or a box), 3 Propagar (more frames cut than marked), 4 Qualidade (the quality chosen
// can run: its models there), 5 Usar (an export ended well). next: the first not done (5 when all are).
#define ROTO_GUIDE_STEPS 5
typedef struct RotoGuide {
    bool done[ROTO_GUIDE_STEPS + 1]; // [1..5]
    int next;
} RotoGuide;
void roto_guide(bool clip, int seeds, int frames, bool quality_ready, bool used, RotoGuide* g);
// Whether this frame's clicks may reach the canvas, given an overlay that closes on a click outside (the splash): not
// while it is open, nor in the frame after it was (the click that closed it, whichever was drawn first). *was: the
// overlay's state the frame before (updated).
bool roto_click_gate(bool* was, bool open_now);

// --- The export (26/11/2026): the cut or the alpha as files, on threads of their own ---------------------------------------
// The formats of Exportar recorte / Exportar a sequência: the alpha alone (PNG 8 / 16 bits, OpenEXR float) or the cut
// RGBA (roto_cutout.h: the object's own color in the soft edge; PNG 16 bits, OpenEXR premultiplied).
typedef enum RotoExportFormat {
    ROTO_EXPORT_ALPHA8, ROTO_EXPORT_ALPHA16, ROTO_EXPORT_ALPHA_EXR, ROTO_EXPORT_RGBA16, ROTO_EXPORT_RGBA_EXR, ROTO_EXPORT_COUNT
} RotoExportFormat;
// The scene frames mask m and its clip both have: m's range cut to the clip's frames (a movie's or a sequence's through
// its image user; a still or a cyclic user: m's range). False when nothing is left (*first > *last).
bool roto_export_range(const Mask* m, const RotoClip* clip, int* first, int* last);
// Frames of first..last that no automatic layer (shown in the render) has a matte at: a mask with automatic layers
// exports those empty. 0 without automatic layers.
int roto_export_uncut(const Mask* m, int first, int last);
typedef struct RotoExportInfo {
    bool running;          // an export runs
    bool finished, cancelled; // the end (once, by the roto_export_poll that sees it)
    int done, total;       // frames done of the range
    int written;           // files written (at the end; -1 with err)
    int first, last, uncut; // the range and its frames without a cut (roto_export_uncut, at the start)
    char file[1100];       // the first file written: where it went
    char err[256];
    double seconds;
} RotoExportInfo;
// Copies the mask (and the clip, the parameters) and writes frames first..last of `path` ('#' the frame, no "//") on
// a few threads (the clip read in order, the cut and the files in parallel). The cut needs the clip (RGBA formats);
// the alpha does not. One export at a time: a new one cancels the old. False with err.
typedef struct RotoCutoutParams RotoCutoutParams; // roto_cutout.h
bool roto_export_start(const Mask* m, const RotoClip* clip, int first, int last, const char* path, int format,
                       const RotoCutoutParams* cp, char* err, size_t err_cap);
void roto_export_cancel(void); // the files written stay
void roto_export_poll(RotoExportInfo* info);
void roto_export_wait(RotoExportInfo* info); // the tests: until it ends; info: the end

// Converts the layer's mattes (frames first..last) into an animated spline in the layer `target` (made when -1):
// `points` points per frame, matched along the outline from frame to frame, keyed at every frame. Returns the target
// layer, -1 with err.
int roto_auto_to_spline(Mask* m, int layer, int first, int last, int target, int points, char* err, size_t err_cap);
// The outline of an alpha (w * h, threshold 128) as the largest closed polyline in pixel coordinates (row 0 at the
// bottom): n points (malloc'd xy).
int roto_alpha_outline(const uint8_t* alpha, int w, int h, float** xy);

// Intersection over union of two alphas thresholded at 128 (the tests).
double roto_iou(const uint8_t* a, const uint8_t* b, int w, int h);

// Planar tracking of mask layers (Mocha's way): the texture inside the layer's shapes is followed from frame to frame
// as a plane, a homography (8 parameters) found by direct alignment: Lucas-Kanade (Gauss-Newton on the pixels) on an
// image pyramid, with a gain and bias for the light changes and Huber weights against occluders, started from a
// constant-velocity prediction and a coarse translation search at the top of the pyramid. Every tracked frame is then
// aligned again against the reference frame (the frame the shapes were drawn on), which keeps the track from drifting.
// No UI here (also in the tests).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mask.h"

// A grey image, row 0 at the bottom (the mask's pixel space: y up).
typedef struct RotoGray {
    int w, h;
    float* p;
} RotoGray;
void roto_gray_free(RotoGray* g);
// From RGBA8 rows top first (video_in_read_rgba): Rec.709 luma, flipped to bottom first. False without memory.
bool roto_gray_from_rgba(RotoGray* g, const uint8_t* rgba, int w, int h);

typedef struct RotoTrackOptions {
    int levels;        // pyramid levels (0: automatic)
    int iterations;    // Gauss-Newton iterations per level
    int max_samples;   // template pixels used per level
    bool photometric;  // estimate gain and bias
    bool refine_ref;   // align every frame again against the reference frame
    float search;      // coarse translation search radius at the top level (pixels of that level)
} RotoTrackOptions;
void roto_track_options_default(RotoTrackOptions* o);

// Aligns the region of tmpl inside polygon poly (npoly points, tmpl pixels, y up) to img: H (row major) maps tmpl
// pixels to img pixels, the initial guess in, the result out. Returns the RMS residual of the inliers (0..1 grey
// levels), < 0 when the alignment failed (H unchanged).
float roto_track_align(const RotoGray* tmpl, const RotoGray* img, const float* poly, int npoly, float H[9],
                       const RotoTrackOptions* o);
// The same, with the fraction of the region that matched (the Tukey inliers of the finest level, 0..1; low when
// something covers the region).
float roto_track_align_ex(const RotoGray* tmpl, const RotoGray* img, const float* poly, int npoly, float H[9],
                          const RotoTrackOptions* o, float* inliers);

// The clip's frames for the tracker: a grey frame (the caller frees it with roto_gray_free). False when unreadable.
typedef bool (*RotoFrameFn)(void* user, int frame, RotoGray* out);

// Tracks a mask layer from frame `from` to `to` (either direction): fills the layer's track (homographies from its
// reference frame) and enables it. The region is the union of the layer's closed splines at `from`. Progress and
// cancel through tasks.h (task_step, task_cancel_requested of task_busy_id). Stops where the track is lost (the region
// folds, jumps in size or is mostly covered: err says the frame, the frames before stay). Returns the frames tracked,
// -1 with err.
int roto_track_layer(Mask* m, int layer, int from, int to, RotoFrameFn get, void* user, const RotoTrackOptions* o,
                     char* err, size_t err_cap);
// Moves a layer's points into the reference space of frame `ref` (the shapes stay where they are on screen): used
// when tracking starts on a frame that is not the layer's reference.
void roto_track_rebase(Mask* m, int layer, int ref);

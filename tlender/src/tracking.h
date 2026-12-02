// The 2D trackers of a movie clip (Blender's Track Markers, Detect Features) and the automatic tracking. No UI here.
//
// A tracker matches its pattern (the square of the marker's corners on its keyframe, or on the previous frame) in
// the next frame with a pyramidal Lucas-Kanade of the track's motion model (Loc, Loc+Scale, Loc+Rot, Loc+Rot+Scale,
// Affine, Perspective: a homography of the 4 corners), brightness normalized, after an optional brute force
// translation search over the search area on the coarse level (Prepass). The match is kept when its normalized
// cross-correlation reaches the track's minimum. The tracks of a frame step run in parallel on the thread pool.
#pragma once
#include <stdbool.h>

#include "movieclip.h"

typedef struct TrackRunStats {
    int frames;      // frame steps done
    int tracked;     // markers written
    int lost;        // tracks that stopped (correlation, out of the frame)
    int rekeyed;     // automatic tracks that took a new keyframe
    int decoded;     // track_auto: frames decoded (each once unless the memory budget dropped some)
    double seconds;
} TrackRunStats;

// Tracks the given tracks (indices; NULL / n 0: the selected ones of the active object) from `frame` towards dir (+1
// forward, -1 backward) for up to max_frames frames (0: to the clip's end / start, and the clip's frames_limit),
// stopping each track when it is lost. Progress goes to the busy task (tasks.h); *cancel stops it. Returns the
// frames stepped (the last frame any track reached minus `frame`, in dir).
int track_run(MovieClip* c, const int* tracks, int n, int frame, int dir, int max_frames, volatile int* cancel,
              TrackRunStats* stats);
// The frames of one automatic tracking run: each frame decoded once (on first use, in the order asked) and kept as a
// reduced gray proxy (float), the pyramid level whose long side fits max_side (a 4K clip tracks at 1920; smaller
// clips at full size), within a memory budget (half the free memory; past it the least used frames are decoded
// again when asked). The pyramids handed out have no pixels below that level (px NULL);
// the trackers stop their Lucas-Kanade there. Thread safe.
typedef struct TrackFrames TrackFrames;
TrackFrames* track_frames_new(MovieClip* c, int max_side);
void track_frames_free(TrackFrames* fr);
const ClipGray* track_frames_acquire(TrackFrames* fr, int frame);
void track_frames_release(TrackFrames* fr, const ClipGray* g);
int track_frames_level(const TrackFrames* fr); // the proxy's pyramid level (0: full size)
void track_frames_set_budget(TrackFrames* fr, size_t bytes);
int track_frames_decoded(const TrackFrames* fr); // frames decoded so far

// track_run on a run's frames (fr NULL: the clip's cache), with per track start frames (starts NULL: all at `frame`):
// a track joins when the run reaches its start (one sweep for tracks born on different frames). refill, when set, is
// called every `refill_every` frames before stepping with the frame and the live tracks; it may add tracks (indices
// returned in *add, malloc'd, count returned) that start there.
typedef int (*TrackRefillFn)(void* user, int frame, int alive, int** add);
int track_run_ex(MovieClip* c, TrackFrames* fr, const int* tracks, const int* starts, int n, int frame, int dir,
                 int max_frames, TrackRefillFn refill, void* refill_user, int refill_every, volatile int* cancel,
                 TrackRunStats* stats);
// The first level of a gray pyramid with pixels (0, or a TrackFrames proxy's level).
int track_gray_first(const ClipGray* g);

// One step: the marker of track t at `to` from its marker at `from` (|to - from| = 1). False when lost (the marker is
// then written disabled). correlation: the match's NCC.
bool track_step(MovieClip* c, int t, int from, int to, float* correlation);

// Detect Features (Blender's, Harris / Shi-Tomasi): up to `count` corners on a frame at least min_distance pixels
// apart (also from the tracks already there) and margin pixels inside the frame, stronger than threshold times the
// strongest. New tracks (selected, TRACK_AUTO) on the object; returns how many.
int track_detect(MovieClip* c, int object, int frame, int count, float min_distance, float margin, float threshold);
// The corners only (pixels, y down) sorted by strength, without making tracks (tests).
int track_detect_corners(MovieClip* c, int frame, int count, float min_distance, float margin, float threshold,
                         const float* avoid_px, int navoid, float* out_xy);

// Automatic tracking (one button): detect features on the first frame of [f0, f1], track them forward, add new ones
// where the image empties (keeping about `count` alive), track the new ones backward to f0 too, and drop the tracks
// shorter than min_length. Progress goes to the busy task. Returns the tracks made.
typedef struct AutoTrackSettings {
    int count;          // features kept alive (0: the clip's detect_count)
    int min_length;     // frames (10)
    int motion;         // TrackMotion of the new tracks (Affine)
    bool backward;      // track the features found later back to f0 (true)
    float pattern_px, search_px; // 0: the clip's defaults scaled to the frame size
    int proxy_px;       // long side the tracking works at (0: 1920, or TLENDER_TRACK_PROXY); full size when smaller
    size_t frames_budget; // bytes the run's frames may hold (0: half the free memory; tests force it tiny)
    // Dense (B3, the RealScan's KLT): thousands of translation points on a grid, forward-backward checked and
    // anchored against drift, instead of the pattern trackers (count, motion and backward are then not used)
    bool dense;
    int dense_points;   // points kept alive (0: 1500, or TLENDER_TRACK_DENSE_POINTS)
} AutoTrackSettings;
void auto_track_defaults(AutoTrackSettings* s);
int track_auto(MovieClip* c, int object, int f0, int f1, const AutoTrackSettings* s, volatile int* cancel,
               TrackRunStats* stats);

// The dense tracker's settings (in proxy pixels: the run's TrackFrames level)
typedef struct DenseTrackSettings {
    int max_points;     // alive at once (1500)
    float min_dist;     // grid cell (18)
    int win;            // LK window half size (7: 15x15)
    int levels;         // pyramid levels (5)
    float fb_max;       // forward-backward distance allowed (0.35 px)
    float ncc_min;      // the anchor is renewed under this correlation (0.88)
    float anchor_jump;  // or when the anchor moves the point more than this (0.8 px)
    int anchor_max_age; // or after so many frames (40)
    int detect_every;   // new corners every so many frames (2)
    float min_quality;  // corner strength relative to the strongest (0.02)
    int border;         // pixels (12)
} DenseTrackSettings;
void dense_track_defaults(DenseTrackSettings* s);
int track_dense(MovieClip* c, TrackFrames* fr, int object, int f0, int f1, const DenseTrackSettings* s,
                int min_length, float pattern_px, float search_px, int motion, volatile int* cancel,
                TrackRunStats* stats);

// Bilinear sample of a gray level at continuous pixel coordinates (pixel centers at integers), clamped.
float track_sample(const float* img, int w, int h, float x, float y);

// The camera solver (Blender's Solve Camera Motion / Solve Object Motion, libmv's role): structure from motion of a
// tracking object's 2D tracks. No UI here.
//
// 1. The keyframe pair (automatic: the pair of frames with many shared tracks, enough parallax, and an essential
//    matrix that explains them much better than a homography), its essential matrix by RANSAC (normalized 8 points,
//    Sampson distance), the relative pose, the triangulated bundles.
// 2. Keyframes every few frames registered outward (pose from the neighbor refined robustly, else a DLT PnP in
//    RANSAC), new bundles triangulated, bundle adjustment as the reconstruction grows.
// 3. The frames between the keyframes posed against the bundles (in parallel), then a global bundle adjustment with
//    the lens (focal length, optical center, radial k1 k2 k3 as asked; a robust Huber loss), observations far off
//    dropped and the adjustment run again.
// Without a focal length (ClipCamera.focal_mm 0) the solver tries several fields of view on the keyframes and keeps
// the one that reprojects best, then refines it. A shot without parallax (a tripod pan) is solved as rotations only.
#pragma once
#include <stdbool.h>

#include "movieclip.h"

typedef struct SolveSettings {
    int object;               // the tracking object (0: the camera)
    int keyframe_a, keyframe_b; // 0: automatic
    bool refine_focal, refine_principal, refine_k1, refine_k2, refine_k3;
    int tripod;               // 0 automatic, 1 rotations only, -1 never
    float outlier_px;         // observations reprojecting farther are dropped (and their tracks' markers kept) (3)
    int keyframe_step;        // frames between keyframes (0: automatic, about 120 keyframes at most)
    bool clean_tracks;        // remove tracks whose error stays above outlier_px after the solve
    // B1 (tracking igual ao RealScan)
    bool refine_tangential;   // the Brown lens' p1 p2 move in the adjustment (with LENS_BROWN; Polynomial has none; off)
    // Rolling shutter: 0 automatic (the clip's read-out time, ClipCamera.rolling_s, held; unknown: estimated from the
    // shot, the time and the reading direction that fit best, written into the clip), 1 the clip's only, -1 off
    int rolling;
    // Priors (0: off; k and p default to the RealScan's weak 0.2 / 0.01): the lens around the clip's values (the focal's sigma relative to it, the optical center's in
    // pixels, k's and p's) and the cameras' poses (frames with a known world pose, e.g. an ARCore take): with 2+ of them
    // solved, the solution goes to their world (rotation, scale, position) and the adjustment keeps the cameras near
    // them (prior_rot_deg / prior_pos sigmas, the RealScan's 3 degrees / 5 cm).
    float prior_focal, prior_principal_px, prior_k, prior_p;
    const struct TrackPosePrior* pose_priors;
    int pose_prior_count;
    float prior_rot_deg, prior_pos;
} SolveSettings;

// A camera's known pose for SolveSettings.pose_priors: the clip frame, world -> camera (OpenCV, as ReconCamera) and
// the camera center in the world.
typedef struct TrackPosePrior {
    int frame;
    float R[9];
    vec3 C;
} TrackPosePrior;
void solve_settings_default(SolveSettings* s);

typedef struct SolveReport {
    bool ok;
    float error;          // mean reprojection error (pixels) of every observation used
    int cameras, frames;  // solved frames of the frames with markers
    int bundles;          // reconstructed tracks
    int observations, outliers;
    int keyframe_a, keyframe_b;
    bool tripod;
    float focal_px, k[3];
    double seconds;
    // The camera only turns (tripod mode: no parallax, the points have no depth) and how far it turns (degrees, the
    // widest angle from the first solved frame); focal_note: why the focal length was not measured (TrackFocalNote),
    // the clip keeps the one it had (unknown stays unknown: 0 mm).
    float rotation_deg;
    int focal_note;
    // The rolling shutter used (seconds to read a frame, 0: global shutter; RollingAxis) and whether the solver
    // estimated it; the pose priors used (frames).
    float rolling_s;
    int rolling_axis;
    bool rolling_estimated;
    int priors_used;
    // Stretches of frames with markers that the solve could not pose (clip frames, first..last), the first ones; the
    // message names them. unsolved_reason: why the first one failed (too few trackers, none reconstructed...).
    int unsolved_count;
    int unsolved[8][2];
    char unsolved_reason[160];
    char message[384];
} SolveReport;

// Solves a tracking object: the camera (object 0) or a moving object (its poses relative to the camera; the lens is
// the camera's and is not refined). Writes the cameras into the object, the bundles into the tracks and the lens into
// the clip. Progress goes to the busy task; *cancel stops it.
bool track_solve(MovieClip* c, const SolveSettings* s, volatile int* cancel, SolveReport* r);

// Why a solve kept the initial focal length instead of measuring it
typedef enum TrackFocalNote {
    TRACK_FOCAL_MEASURED = 0,  // measured (or given and refined) as usual
    TRACK_FOCAL_TRIPOD = 1,    // tripod mode turning less than TRACK_TRIPOD_MIN_TURN_DEG: nothing to measure it with
    TRACK_FOCAL_WEAK = 2,      // the focal sweep was flat (weak parallax): every field of view fit about as well
} TrackFocalNote;
#define TRACK_TRIPOD_MIN_TURN_DEG 5.0
// Whether a solved object is in tripod mode (every camera at the same center) and its widest turn (degrees).
bool track_object_tripod(const MovieClip* c, int object, float* turn_deg);

// The stretches of a solved object's frames without a camera (the clip's frames for the camera, the frames with
// markers for a moving object): first..last pairs into out (up to cap), the count of all of them. reason: why the
// first one failed, for the warning ("" when none). The scene's keys skip them: the camera holds still there.
int track_unsolved_ranges(const MovieClip* c, int object, int (*out)[2], int cap, char* reason, size_t reason_cap);
// "1-31, 140" from such ranges.
void track_ranges_text(const int (*r)[2], int n, char* out, size_t cap);

// Mean reprojection error of a solved object now (pixels), recomputed from the cameras, bundles and lens.
float track_solve_error(const MovieClip* c, int object);
// The pixel (y down) where a reconstructed point projects in a solved frame; false when not solved / behind.
bool track_project(const MovieClip* c, int object, int frame, vec3 X, float* px, float* py);

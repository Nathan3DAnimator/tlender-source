// Movie clips and their tracking data (Blender's MovieClip + MovieTracking): the footage of a shot, the 2D trackers
// that follow features through it, the camera's lens, and the reconstructions the solver makes of the camera and of
// moving objects. No UI here (also in the tests); the trackers are in tracking.h, the solver in track_solve.h, what
// the solution does to the scene in track_scene.h.
//
// Conventions (Blender's): a marker's position is normalized to the frame (0..1), x right, y UP (origin at the bottom
// left). The lens works in pixels of the clip, x right, y DOWN (origin at the top left, OpenCV's), the camera frame of
// the reconstructions is OpenCV's too (x right, y down, z forward); track_scene.c turns it into the Tlender's
// (camera looking down -Z, y up, world Z up).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "math3d.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define TL_CLIP_NAME_LEN 64
#define TL_CLIP_PATH_LEN 512
#define TL_TRACK_NAME_LEN 64
#define TL_CLIP_EXCL 32     // stretches of frames left out of the solve
#define TL_TRACK_OBJECTS 16 // tracking objects of a clip: the camera (0) and up to 15 moving objects

// Blender's motion models of a tracker's pattern (MovieTrackingTrack.motion_model order)
typedef enum TrackMotion {
    TRACK_MOTION_PERSPECTIVE = 0, // homography of the 4 corners (planar tracking)
    TRACK_MOTION_AFFINE,
    TRACK_MOTION_LOC_ROT_SCALE,
    TRACK_MOTION_LOC_SCALE,
    TRACK_MOTION_LOC_ROT,
    TRACK_MOTION_LOC,
    TRACK_MOTION_COUNT
} TrackMotion;
// What the pattern is matched against: the marker's keyframe, or the previous frame (drifts, follows changes)
typedef enum TrackMatch { TRACK_MATCH_KEYFRAME = 0, TRACK_MATCH_PREVIOUS = 1 } TrackMatch;

enum {
    MARKER_DISABLED = 1, // the feature is not visible (lost, occluded): no position this frame
    MARKER_TRACKED = 2,  // written by the tracker (not a keyframe placed or fixed by the user)
};
typedef struct TrackMarker {
    int frame;          // the clip's frame (1..)
    float pos[2];       // normalized, y up
    float corners[4][2]; // the pattern's corners relative to pos (normalized; counter-clockwise from the bottom left)
    uint8_t flags;      // MARKER_*
    float correlation;  // the match's normalized cross-correlation (1 for keyframes)
} TrackMarker;

enum {
    TRACK_SELECTED = 1,
    TRACK_HIDDEN = 2,
    TRACK_LOCKED = 4,
    TRACK_HAS_BUNDLE = 8,  // bundle[] is its reconstructed 3D position
    TRACK_STAB_LOC = 16,   // used by the 2D stabilization's location
    TRACK_STAB_ROT = 32,   // and its rotation / scale
    TRACK_AUTO = 64,       // made by the feature detection / automatic tracking (the cleanup can remove it)
    TRACK_PREPASS = 128,   // brute force translation search before the refinement (Blender's Prepass)
    TRACK_NORMALIZE = 256, // brightness normalized match (lighting changes)
};

typedef struct MovieTrack {
    char name[TL_TRACK_NAME_LEN];
    TrackMarker* markers; // sorted by frame
    int marker_count, marker_cap;
    int object;           // its tracking object (0: the camera)
    uint32_t flags;       // TRACK_*
    uint8_t motion, match; // TrackMotion, TrackMatch
    float pattern_px, search_px; // sizes in pixels of the clip (pattern square, search square)
    float min_correlation;       // stop when the match is worse (0.75)
    float weight;                // in the bundle adjustment (1)
    float color[3];
    vec3 bundle;                 // reconstructed position (the object's reconstruction space)
    float error;                 // mean reprojection error of the bundle, pixels
} MovieTrack;

// Lens distortion models (Blender's: Polynomial, Divisions, Brown; Nuke left out)
typedef enum LensModel { LENS_POLYNOMIAL = 0, LENS_DIVISION = 1, LENS_BROWN = 2 } LensModel;
typedef struct ClipCamera {
    float sensor_mm;       // sensor width (36)
    float focal_mm;        // focal length (the solver refines it); 0 = unknown (the solver searches it)
    float principal[2];    // optical center in pixels (x right, y down); negative: the frame's center
    int model;             // LensModel
    float k[3];            // radial k1 k2 k3 (Polynomial / Brown), Division: k1 k2
    float p[2];            // Brown's tangential p1 p2
    float pixel_aspect;    // 1
    // Rolling shutter (R5): the time the sensor takes to read a whole frame, in seconds (0: a global shutter or
    // unknown), and where the reading starts on the video (RollingAxis, scene.h). The solved pose of a frame is the
    // one of its middle line.
    float rolling_s;
    int rolling_axis;
} ClipCamera;

// One solved frame of a reconstruction: the camera in the reconstruction space (OpenCV: x = R X + t, camera looks
// along +z) and its mean reprojection error.
typedef struct ReconCamera {
    int frame;
    float R[9]; // row-major world -> camera rotation
    vec3 t;
    float error;
} ReconCamera;

typedef struct TrackObject {
    char name[TL_CLIP_NAME_LEN];
    bool used;
    bool is_camera;
    float scale;          // the object's size relative to the camera's reconstruction (Blender's Object Scale)
    ReconCamera* cams;    // sorted by frame
    int cam_count, cam_cap;
    float error;          // mean reprojection error of the last solve (pixels); < 0: not solved
    int keyframe_a, keyframe_b; // the solve's initial pair (0: automatic)
    // Why the last solve kept the initial focal length (TrackFocalNote, track_solve.h; runtime, not in the file): the
    // panel warns. The tripod itself is read back from the cameras (track_object_tripod).
    uint8_t focal_note;
    mat4 orient;          // reconstruction space -> world (floor, origin, scale; camera: Tlender world)
    int scene_object;     // the scene object the solution drives (index, -1: none)
    char scene_object_name[TL_CLIP_NAME_LEN];
} TrackObject;

// 2D stabilization (Blender's MovieTrackingStabilization)
typedef struct ClipStabilization {
    bool enabled;
    int anchor_frame;
    bool use_rotation, use_scale, autoscale;
    float influence_loc, influence_rot, influence_scale;
    float target_pos[2], target_rot, target_scale; // added on top (pixels, radians, factor)
    float max_scale;
} ClipStabilization;

// The shot's look, estimated from the footage (track_light.c) for the composition: grain, blur, the light
typedef struct ClipLook {
    bool valid;
    float grain[3];     // noise standard deviation per channel (linear, 0..1 units)
    float grain_size;   // pixels (the noise's correlation)
    float blur_px;      // Gaussian sigma of the footage's softness, pixels
    float white[3];     // white balance gains that bring the CG to the plate
    float black_level;  // the plate's black (linear)
    vec3 sun_dir;       // world direction towards the sun (0: none found)
    float sun_strength, ambient[3];
    float sun_confidence; // 0..1 (shadow agreement)
    char hdri_path[TL_CLIP_PATH_LEN];
} ClipLook;

typedef struct MovieClip {
    char name[TL_CLIP_NAME_LEN];
    char path[TL_CLIP_PATH_LEN];
    int source;       // VideoKind (video_in.h): VIDEO_MOVIE / VIDEO_SEQUENCE
    int width, height; // the frames' (0 until opened)
    int frames;       // frame count
    float fps;
    int frame_start;  // scene frame showing the clip's frame 1 (Blender's frame_start)
    int frame_offset; // added to the clip frame (Blender's frame_offset)
    ClipCamera camera;
    MovieTrack* tracks;
    int track_count, track_cap;
    int active_track; // -1
    TrackObject objects[TL_TRACK_OBJECTS]; // [0] is the camera
    int active_object;
    ClipStabilization stab;
    ClipLook look;
    // Defaults of new trackers (Blender's tracking settings)
    float default_pattern_px, default_search_px, default_min_correlation;
    uint8_t default_motion, default_match;
    bool default_prepass, default_normalize;
    int frames_limit;          // tracking stops after so many frames (0: none)
    // Feature detection defaults (Detect Features)
    int detect_count;          // features wanted
    float detect_min_distance; // pixels
    float detect_margin;       // pixels from the border
    float detect_threshold;    // relative to the strongest corner (0..1)
    bool detect_dense;         // the automatic tracking is dense (B3: the RealScan's KLT, thousands of points)
    bool artake;               // opened from an ARCore take (B4, artake.h: the video's folder): the solve uses its poses
    // Frames left out of the solve (B2, the RealScan's "Excluir trecho In-Out"): first..last clip frames, sorted and
    // apart; the solver ignores their markers (no camera there: the scene's keys go across them).
    int excl[TL_CLIP_EXCL][2];
    int excl_count;
    uint32_t revision;         // bumps with any edit (the caches and the scene follow)
    void* rt;                  // runtime (frame pyramids...), never copied or saved
} MovieClip;

typedef struct TrackingData {
    MovieClip* clips;
    int clip_count, clip_cap;
    int active_clip; // -1
} TrackingData;

struct Scene;

// --- Clips ---------------------------------------------------------------------------------------------------------
TrackingData* tracking_ensure(struct Scene* s);
void tracking_free(TrackingData* t);
TrackingData* tracking_copy(const TrackingData* t); // deep copy (the runtime is not), NULL for NULL / no memory
// Replaces the scene's tracking with a copy of `from` (undo), keeping the cached frames of the same files.
void tracking_restore(struct Scene* s, const TrackingData* from);
MovieClip* tracking_active_clip(struct Scene* s);
// Opens a movie or an image sequence as a new clip (the active one); -1 with err set.
int clip_open(struct Scene* s, const char* path, char* err, size_t err_cap);
void clip_init(MovieClip* c, const char* name);
void clip_free(MovieClip* c);
bool clip_copy(MovieClip* dst, const MovieClip* src);
void clip_remove(struct Scene* s, int index);
int clip_find(const struct Scene* s, const char* name);
// Reads the file's size, frames and rate again (and the first time).
bool clip_refresh_info(MovieClip* c, char* err, size_t err_cap);
void clip_touch(MovieClip* c); // revision++
// The clip frame (1..frames) a scene frame shows, and back (Blender's BKE_movieclip_remap_scene_to_clip_frame).
int clip_scene_to_clip_frame(const MovieClip* c, int scene_frame);
int clip_clip_to_scene_frame(const MovieClip* c, int clip_frame);
// A frame as top-row-first RGBA8 (malloc'd; NULL when unreadable).
uint8_t* clip_frame_rgba(MovieClip* c, int frame, int* w, int* h);
// A frame's gray (luma) pyramid (levels halve the size; level 0 is the frame), cached and pinned until released.
// Thread safe: any thread acquires frames while others decode. NULL when unreadable.
typedef struct ClipGray {
    int levels;
    int w[8], h[8];
    float* px[8]; // row-major, top row first, 0..1
    int frame;
} ClipGray;
const ClipGray* clip_gray_acquire(MovieClip* c, int frame);
void clip_gray_release(MovieClip* c, const ClipGray* g);
// The frame's linear RGB (3 floats per pixel, top row first), cached and pinned like the gray pyramid.
const float* clip_linear_acquire(MovieClip* c, int frame, int* w, int* h);
void clip_linear_release(MovieClip* c, const float* linear);
void clip_frames_release(MovieClip* c); // drops the cached frames nobody holds
void clip_rt_free(MovieClip* c);        // frees the runtime (no frame may be held)
size_t clip_cache_bytes(const MovieClip* c);
void clip_set_cache_budget(size_t bytes); // all the clips' cached frames (default 1.5 GB)

// --- Lens ----------------------------------------------------------------------------------------------------------
// Focal length in pixels, the optical center in pixels.
float clip_focal_px(const MovieClip* c);
void clip_principal(const MovieClip* c, float* cx, float* cy);
void clip_set_focal_px(MovieClip* c, float f);
// Normalized undistorted camera coordinates (x / z, y / z) <-> distorted pixels, with the clip's lens.
void clip_distort(const ClipCamera* cam, float f, float cx, float cy, float xn, float yn, float* px, float* py);
void clip_undistort(const ClipCamera* cam, float f, float cx, float cy, float px, float py, float* xn, float* yn);
// A marker's position <-> pixels (y down).
static inline void clip_norm_to_px(const MovieClip* c, const float* n, float* px, float* py) {
    *px = n[0] * (float)c->width;
    *py = (1.0f - n[1]) * (float)c->height;
}
static inline void clip_px_to_norm(const MovieClip* c, float px, float py, float* n) {
    n[0] = px / (float)c->width;
    n[1] = 1.0f - py / (float)c->height;
}

// --- Tracks --------------------------------------------------------------------------------------------------------
// A new tracker with the clip's defaults at a position (normalized) on a frame (a keyframe marker); its index.
int clip_track_add(MovieClip* c, int object, const float* pos, int frame);
void clip_track_remove(MovieClip* c, int index);
void clip_tracks_remove_selected(MovieClip* c);
// The marker on a frame (exact), or NULL.
TrackMarker* clip_track_marker(MovieTrack* t, int frame);
const TrackMarker* clip_track_marker_c(const MovieTrack* t, int frame);
// Inserts or replaces the marker of m->frame.
TrackMarker* clip_track_set_marker(MovieTrack* t, const TrackMarker* m);
// The marker used at a frame: the exact one, else the nearest earlier (Blender shows it as "estimated"). NULL before
// the first marker or when that one is disabled.
const TrackMarker* clip_track_marker_at(const MovieTrack* t, int frame);
// Removes the markers after (dir > 0) or before (dir < 0) a frame, or all but the frame's (dir 0): Clear Track Path.
void clip_track_clear_path(MovieTrack* t, int frame, int dir);
// The track's frame range (enabled markers); false without any.
bool clip_track_range(const MovieTrack* t, int* first, int* last);
// Square pattern corners of a size in pixels around a marker (normalized).
void clip_marker_square_corners(const MovieClip* c, TrackMarker* m, float size_px);
// Tracks enabled on a frame (count), used by the UI and the solver's keyframe choice.
int clip_tracks_on_frame(const MovieClip* c, int object, int frame);
// Joins two tracks of the same feature (Blender's Join Tracks): b's markers go into a where a has none; b is removed.
bool clip_tracks_join(MovieClip* c, int a, int b);
// Removes tracks with fewer than min_frames enabled markers or a reprojection error above max_error (> 0) (Clean
// Tracks); how many.
int clip_tracks_clean(MovieClip* c, int object, int min_frames, float max_error);
void clip_track_unique_name(const MovieClip* c, char* name, size_t cap);
// Leaves the frames first..last out of the solve (on) or puts them back (off), merging/splitting the stretches; false
// when the list is full. clip_frame_excluded: whether the solve ignores a frame.
bool clip_exclude_range(MovieClip* c, int first, int last, bool on);
bool clip_frame_excluded(const MovieClip* c, int frame);
// Hides the tracks of an object whose 3D point reprojects with a mean error above max_px (the RealScan's "Excluir
// pontos acima de N px"; the solver skips hidden tracks, Alt+H brings them back); they lose the 3D point and the
// selection. How many.
int clip_tracks_hide_above(MovieClip* c, int object, float max_px);

// --- Tracking objects --------------------------------------------------------------------------------------------
int clip_object_add(MovieClip* c, const char* name); // a moving object; -1 when full
void clip_object_clear_solution(TrackObject* o);
// The reconstructed camera of a frame (exact) or NULL.
const ReconCamera* clip_object_camera(const TrackObject* o, int frame);
// Interpolated (rotation by quaternion slerp, translation linear) between the nearest solved frames; false outside.
bool clip_object_camera_at(const TrackObject* o, float frame, float R[9], vec3* t);
void clip_object_set_camera(TrackObject* o, const ReconCamera* rc);

// Mean color of a track (by name hash, Blender-like tints).
void clip_track_default_color(const char* name, float* rgb);

// The long operations stop when *cancel is set or the busy task (tasks.h) was asked to cancel (Esc).
bool track_cancelled(volatile int* cancel);

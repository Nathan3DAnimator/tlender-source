// Several angles of one scene fused into one motion (the Mocap tab's video list, PC; notas-dev/mocap-motor-embutido.md,
// "Vários vídeos"). Each angle was reconstructed on its own by RGB MoCap (ExMR: a good pose, PA ~51 mm, but the body's
// place and turn in the world drift); together they see the body from two sides:
//   1. the clocks: the angles on the reference's clock (mocap_sync.h: the sound, the 2D movement, the brightness when
//      the other two cannot; or the user's delay), done before (mfu_sync) and given in MfuView.offset;
//   2. the cameras by the actor (mocap_calibrate, the old two-camera flow's calibration: the 2D of the same instants
//      matched between the angles, every focal length searched, a bundle adjustment; the floor and the scale by the
//      actor's height, here the result's own stature): no chart, nothing measured;
//   3. the actor's 2D points triangulated (mocap_triangulate) at every instant both angles see them;
//   4. the pose: each part (the torso, each arm, each leg) from the angles weighted by how well each sees it (its 2D
//      confidence there) and by how well its limbs agree with the triangulated points (the angle error of the bones
//      after its torso is laid on the triangulated torso), smoothed over 0.3 s; the joints' rotations (each in its
//      bone's rest frame, so another angle's skeleton fits) blended, the reference's skeleton kept;
//   5. the place: the body with that pose laid on the triangulated points each frame (a rigid move, weighted by the
//      points' confidence), the moves smoothed; where no point was triangulated the angles' own placement (each mapped
//      into the shared world by the similarity that best lays it on the triangulated points) carries it.
// The result is a MocapRigMotion on the reference's frames and skeleton (RGB MoCap's axes: Y up, metres), so the scene,
// the export and the preview take it as they take one angle. Pure: no UI, no files except mfu_view_load.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "mocap_body.h"
#include "mocap_engine_scene.h"

#define MFU_MAX_VIEWS 8
#define MFU_KP 23 // COCO-WholeBody's body and feet points

// One angle
typedef struct MfuView {
    const MocapRigMotion* m; // its result (frame k at clip second k / m->fps)
    const float* obs;        // m->frames * MFU_KP * 3: the 2D of the same frames (pixels of the working video, confidence
                             // 0..1; 0 where the picture does not show the point); NULL: the angle has no 2D
    int width, height;       // the working video's
    double offset;           // the reference's clip second = offset + this clip's second (the reference: 0)
    float focal;             // pixels; 0: searched by the calibration
} MfuView;

typedef enum MfuPoseMode {
    MFU_POSE_BOTH = 0, // visibility x agreement with the triangulated points (the default, by the numbers)
    MFU_POSE_VIS,      // the 2D confidence only
    MFU_POSE_AGREE,    // the agreement only
    MFU_POSE_REF,      // the reference's pose (only the place fused)
    MFU_POSE_MEAN,     // the plain mean of the angles
} MfuPoseMode;

typedef struct MfuOptions {
    MfuPoseMode pose;
    float weight_smooth_s;  // the parts' weights (0.3 s)
    float move_smooth_s;    // the place's moves (0.2 s)
    float agree_deg;        // the agreement's width (25 degrees)
    bool aim_limbs;         // the upper and lower arms and legs turned onto the triangulated points where both angles
                            // see them well (off: the models' own angles)
    bool markers;           // where each 2D point sits on its bone learned (a second pass of the place; on)
    int min_points;         // the body's points (shoulders to ankles) a frame needs to be laid on them (4)
    bool refine_sync;       // the delays refined by the geometry (the epipolar lines of the calibrated cameras; on)
    const MocapCamCalib* cams; // the cameras already calibrated (another person of the same angles: the same world); NULL
    // Leave-out (the measurement): per reference frame, 1 = the other angles' 2D is not used there (NULL: all)
    const unsigned char* drop;
} MfuOptions;
void mfu_default_options(MfuOptions* o);

typedef struct MfuReport {
    int views, frames;
    int tri_frames;          // reference frames with the body triangulated (>= 6 points)
    float calib_px;          // the calibration's reprojection error (pixels)
    float focal[MFU_MAX_VIEWS];
    float weight[MFU_MAX_VIEWS]; // the mean share each angle got in the pose
    float scale[MFU_MAX_VIEWS];  // each angle's world against the shared one (the similarity's scale)
    double offset[MFU_MAX_VIEWS]; // the delays used (after the geometry's refinement)
    float sync_shift[MFU_MAX_VIEWS]; // what the geometry moved them by (seconds)
    double seconds;
    char message[256];
} MfuReport;

// The fused motion (out: freed with mocap_rig_motion_free). cams (NULL or MFU_MAX_VIEWS): the calibrated cameras, Z up
// world as mocap_body.h; the motion's world is that one in RGB MoCap's axes ((x, y, z) -> (x, z, -y)). False with
// rep->message.
bool mfu_fuse(const MfuView* views, int n, const MfuOptions* opt, MocapRigMotion* out, MfuReport* rep, MocapCamCalib* cams);

// The sync of the angles (mocap_sync.h): view i's 2D (obs, its frames at fps) and its source's sound (audio: the original
// video, NULL: none) with start = the clip's first second in that source. offsets[i]: the reference's clip second =
// offsets[i] + clip second of i (offsets[0] = 0); conf[i] 0..1, method[i] MOCAP_SYNC_*. False when nothing links them.
typedef struct MfuSyncView {
    const float* obs; // frames * MFU_KP * 3
    int frames;
    double fps;
    const char* audio_path; // the source video (its sound), or NULL
    double start;           // the clip's start in the source (seconds)
    const char* luma_path;  // the working video for the brightness (only used when sound and movement fail), or NULL
} MfuSyncView;
bool mfu_sync(const MfuSyncView* v, int n, double* offsets, float* conf, int* method, char* msg, size_t cap);

// --- Helpers (the tab and the tests) -----------------------------------------------------------------------------------
// A deep copy (world owned by dst)
bool mfu_motion_copy(MocapRigMotion* dst, const MocapRigMotion* src);
// Every bone moved by the same rigid transform (row major 3x3 R, t; RGB MoCap axes): the tab lays groups side by side
void mfu_motion_transform(MocapRigMotion* m, const float R[9], const float t[3]);
// A project's 2D for the fusion (tlender_points.npz: frames * MFU_KP * 3, Sapiens2's scores scaled as the fit does, only
// what the picture shows); malloc'd, NULL with err.
float* mfu_view_load_2d(const char* project, int frames, int* width, int* height, char* err, size_t cap);
// An angle's result moved by its "Ajustar à imagem" (mocap_engine_fit.h): the saved fit, or (compute) one made now from
// the project's 2D with the lens of hfov_deg (0: automatic). Where only one angle sees the body the fusion keeps that
// angle's placement, so the fitted one is the better base (real take, every other 4 s without the phone: 47 -> 27 px
// on the webcam). False (m unchanged) when there is no fit.
bool mfu_apply_fit(const char* project, const char* kind, MocapRigMotion* m, float hfov_deg, bool compute, char* err, size_t cap);
// The bones (index into m) of the COCO points the fusion uses; -1 where the rig has none
int mfu_bone_of_coco(const MocapRigMotion* m, int coco);
// The view-invariant pose difference of two motions (mean angle of the body's joint rotations, degrees) over the
// frames both have (b's frame = (a's second - offset) * fps): the same person in two angles is close; others are far.
// The tab matches people across the angles with it. Returns 180 when nothing overlaps.
float mfu_pose_distance(const MocapRigMotion* a, const MocapRigMotion* b, double offset);

// The body in several cameras (plan item MC5 of notas-dev/mocap-por-video-plano.md): the cameras calibrated by the
// actor alone, the actor's points triangulated, and the bench's joints for the skeleton solver (mocap_skel.h).
//
// CALIBRATION (mocap_calibrate): no chart, no measured positions. The actor's 2D points (MC3's 133, with confidence)
// at the same instants of the take (the sources synchronized by MC2: take time = offset + scale * source time) are
// the matches between the cameras:
//   1. each fixed camera against a reference: the essential matrix by RANSAC (8 points) for a grid of fields of view of
//      both, kept where the triangulated actor reprojects best (no focal length needed); the relative pose;
//   2. the pairs brought to one scale (the actor's points seen by both pairs) and everything refined together by the
//      bundle adjustment of the camera solver (track_ba.c: every camera with its own focal length, a robust loss);
//   3. the world: the floor from the feet's lowest points (a plane), up from it, the scale by the actor's height (the
//      eyes' height standing, 0.936 of the stature), the origin under the actor's hips at the first instant;
//   4. a camera that moves (a drone, a phone in the hand): its pose at every frame from the actor already triangulated
//      by the fixed cameras (PnP; its focal length by a search), and, with its video, the camera tracking of the scene
//      (track_auto + track_solve: the scene's own features, the actor's left out) registered to the actor's world by one
//      similarity: smooth and precise where the actor alone is few points.
// TRIANGULATION (mocap_triangulate): every point at every instant of a grid (120 Hz) from the views that see it: the
// 2D point interpolated between its frames, the views that disagree with the others thrown out (RANSAC over the pairs,
// reprojection in pixels), the rest weighted by their confidence, the point refined by Gauss-Newton; a view whose left
// and right came swapped (a back view) is turned back; an occluded point has a low confidence and is filled by the
// skeleton solver. mocap_body_joints: the 3D points as the bench's joints (MbJoint) with confidence.
//
// Cameras: x = R X + t (world to camera, OpenCV's axes: x right, y down, z forward), pixels u = f x/z + cx (the
// principal point at the frame's center, no distortion). World: Z up, meters.
#ifndef TLENDER_MOCAP_BODY_H
#define TLENDER_MOCAP_BODY_H

#include <stdbool.h>
#include <stddef.h>

#include "mocap_skel.h"

#define MBD_POINTS 133 // MC3's whole body points (COCO-WholeBody: 17 body, 6 feet, 68 face, 21 + 21 hands)

// One source's 2D body points (one person).
typedef struct MocapView {
    char name[48];
    int width, height, frames;
    double fps;                    // frame k at k / fps seconds of the source (frame_time NULL)
    const double* frame_time;      // or each frame's time (seconds of the source; variable frame rate)
    double sync_offset, sync_scale; // take seconds = offset + scale * source seconds (MC2)
    const float* kp;               // frames * MBD_POINTS * 3: x, y (pixels, row 0 on top), confidence (0: none)
    bool moving;                   // the camera moves (drone, phone in the hand)
    const char* video;             // its movie (a moving camera's scene tracking reads it; NULL: the actor alone)
} MocapView;

typedef struct MocapCamCalib {
    bool ok, moving;
    double f, cx, cy;              // pixels
    double R[9], t[3];             // a fixed camera's pose
    int frames;                    // a moving camera: a pose per source frame
    double* Rf;                    // frames * 9
    double* tf;                    // frames * 3
    unsigned char* valid;          // frames: posed
    unsigned char* mirror;         // a moving camera: frames whose 2D left/right came swapped (seen from behind)
    float rms_px;                  // the actor's points reprojected (pixels)
    bool scene_tracked;            // the moving camera's poses came from the scene's tracking
} MocapCamCalib;
void mocap_cam_calib_free(MocapCamCalib* c);
// The camera's pose at a (fractional) source frame (a fixed camera: its pose). false when not posed there.
bool mocap_cam_pose_at(const MocapCamCalib* c, double frame, double R[9], double t[3]);
// Projects a world point at a source frame; false behind the camera or not posed.
bool mocap_cam_project(const MocapCamCalib* c, double frame, const double X[3], double* u, double* v);
// The camera's center in the world at a source frame.
bool mocap_cam_center(const MocapCamCalib* c, double frame, double C[3]);
// The source frame (fractional) of a take time.
double mocap_view_frame_at(const MocapView* v, double take_time);
double mocap_view_take_time(const MocapView* v, double frame);

typedef struct MocapCalibSettings {
    float actor_height;            // meters (0: 1.75): the scale of the world
    float min_conf;                // 2D points below are not used (0.45)
    double rate;                   // the instants compared between the cameras (Hz; 15)
    bool scene_tracking;           // a moving camera with its video: also the scene's tracking (on)
    bool known_focal;              // the focal lengths are given in out[i].f (> 0) and not searched (refined)
} MocapCalibSettings;
void mocap_calib_settings_default(MocapCalibSettings* s);

typedef struct MocapCalibReport {
    int views, views_ok;
    int points, observations, outliers;
    float rms_px;                  // the bundle adjustment's final error (fixed cameras)
    float floor_tilt_deg;          // the floor plane against the actor's mean up
    float scale;                   // meters per unit of the reconstruction
    bool floor_by_hips;            // no foot seen by two cameras: the floor under the hips standing (0.713 of the body)
    double seconds;
    char message[256];
} MocapCalibReport;

// Calibrates n views (at least 2 fixed ones). out[n] (freed by mocap_cam_calib_free each). false with rep->message.
bool mocap_calibrate(const MocapView* views, int n, const MocapCalibSettings* s, MocapCamCalib* out, MocapCalibReport* rep);

// --- Triangulation -------------------------------------------------------------------------------------------------
typedef struct MocapTriSettings {
    double rate;                   // the grid (Hz; 120)
    float min_conf;                // 2D points below are not used (0.3)
    float ransac_px;               // a view farther than this (pixels at 1000 px of image width) is an outlier (12)
    bool robust;                   // RANSAC + the left/right check (off: all views by their confidence, a plain DLT)
    bool swap_lr;                  // views whose left and right came swapped turned back (on)
} MocapTriSettings;
void mocap_tri_settings_default(MocapTriSettings* s);

typedef struct MocapTri3D {
    int frames;
    double t0, rate;               // frame i at take time t0 + i / rate
    float* pts;                    // frames * MBD_POINTS * 4: x y z (m, world), confidence (0: none)
    int swaps, outliers, used;     // views turned back, observations thrown out, observations used
    int mirrored;                  // instants whose whole body came out mirrored (every view) and was turned back
} MocapTri3D;
void mocap_tri_free(MocapTri3D* t);

// Triangulates the views over the take span seen by at least two of them. false without memory or without overlap.
bool mocap_triangulate(const MocapView* views, const MocapCamCalib* cams, int n, const MocapTriSettings* s, MocapTri3D* out);

// The 3D points of one instant (MBD_POINTS * 4) as the bench's joints: joints MBJ_COUNT * 3, conf MBJ_COUNT (the
// joints no point gives, as the spine's, 0). height: the actor's (the head's joints are placed by its proportions).
void mocap_body_joints(const float* pts, float height, float* joints, float* conf);

#endif

// The body's 3D from one camera (plan item MC6, notas-dev/mocap-por-video-plano.md): MediaPipe's pose landmarks
// network (BlazePose GHUM 3D, Google, Apache 2.0; mocap_models.h: "pose3d-full" live and phone, "pose3d-heavy" high
// quality), converted from the official TFLite to ONNX by tflite_onnx.c and run by nn_runtime.c like the other mocap
// networks. It gives, per person region, 33 points in the image (with visibility) and the same 33 points in 3D
// (meters, origin between the hips). mocap_mono.c turns that per frame 3D into the take's motion (the 2D of the whole
// body network is more precise; the 3D resolves the depth).
//
// The region (MediaPipe's: centered on the hips, rotated so the body points up, square, x1.25) comes from the whole body
// points of mocap_nn.h (mocap_pose3d_roi_from_body) or from the previous frame (mocap_pose3d_roi_from_pose, MediaPipe's
// own tracking by its two alignment points); the bundle's person detector is not used.
// No UI here; one thread at a time per MocapPose3DNet.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "mocap_nn.h"

#define MOCAP_POSE3D_POINTS 33 // BlazePose: 0 nose, 1-6 eyes, 7-8 ears, 9-10 mouth, 11-22 arms and hands, 23-32 legs and feet

// A region: center and size (pixels), rotation (radians; MediaPipe's sign: the image is turned by -rot to put the body
// upright).
typedef struct MocapPose3DRoi {
    float cx, cy, w, h, rot;
} MocapPose3DRoi;

typedef struct MocapPose3D {
    MocapPose3DRoi roi;
    float presence;                         // 0..1: a person is in the region
    float kp[MOCAP_POSE3D_POINTS][3];       // pixels (x, y) and the relative depth (pixels, MediaPipe's z)
    float vis[MOCAP_POSE3D_POINTS];         // 0..1: the point is visible (not hidden, not out of the frame)
    // meters, origin between the hips, the image's axes: x right, y down, z away from the camera (the region's rotation
    // undone, as MediaPipe's WorldLandmarkProjection)
    float world[MOCAP_POSE3D_POINTS][3];
    float align[2][2];                      // the next frame's alignment points (hips' center, the body's circle), px
} MocapPose3D;

typedef struct MocapPose3DNet MocapPose3DNet;
// set: MOCAP_SET_LIVE (the full model) or MOCAP_SET_HIGH (the heavy one); the phone always takes the full one.
MocapPose3DNet* mocap_pose3d_open(int set, NnDevice device, char* err, size_t cap);
void mocap_pose3d_close(MocapPose3DNet* n);
const char* mocap_pose3d_device(const MocapPose3DNet* n);
// n regions at once (region i in frame imgs[img_of[i]], img_of NULL: all in imgs[0]).
bool mocap_pose3d_run(MocapPose3DNet* net, const MocapImage* imgs, const int* img_of, const MocapPose3DRoi* rois, int n,
                      MocapPose3D* out, char* err, size_t cap);
// Seconds spent: preparing the crops, running the network.
void mocap_pose3d_times(const MocapPose3DNet* n, double t[2]);

// The region from the whole body points (mocap_nn_body): the hips' center, upright along hips -> shoulders, the circle
// through the farthest confident body point. False when the hips or the shoulders are not confident.
bool mocap_pose3d_roi_from_body(const MocapBody2D* b, MocapPose3DRoi* out);
// The next frame's region from this frame's result (MediaPipe's tracking).
void mocap_pose3d_roi_from_pose(const MocapPose3D* p, MocapPose3DRoi* out);
// The region from a person's box (the first frame, without the body points): centered, upright, the box's long side.
void mocap_pose3d_roi_from_box(const MocapBox* b, MocapPose3DRoi* out);

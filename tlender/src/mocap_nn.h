// The mocap's 2D networks (mocap_models.h has the files): people's boxes, the 133 whole-body points and the face (478
// points + the ARKit shapes), each point with its confidence, run in batches on the GPU (nn_runtime.c: DirectML on
// the PC; on Android the fastest of NNAPI / XNNPACK / CPU, measured). Two sets: MOCAP_SET_HIGH (after recording:
// YOLOX-m + RTMW-x 384x288) and MOCAP_SET_LIVE (live and phone: YOLOX-tiny + RTMW-m 256x192); the face is the same
// in both (MediaPipe Face Landmarker, small).
//
// The pre- and post-processing are the official ones, checked against Python references (tools/mocap_nn_ref.py,
// tlender_tests mocap-nn): RTMW as MMPose's pipeline (box x1.25, the affine crop, RGB normalized, SimCC argmax, the
// confidence the smaller of the two axes' peaks), YOLOX as rtmlib/MMDeploy (letterbox at the top left with 114, BGR,
// scores > 0.3), the face as MediaPipe's graph (BlazeFace with its anchors and weighted NMS, the rect from the eyes x1.5,
// the 256 crop, the 146 points of the blendshape model in pixels).
// No UI here; thread safe per MocapNn when one thread uses it at a time.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "nn_runtime.h"

#define MOCAP_BODY_POINTS 133 // COCO-WholeBody: 17 body, 6 feet, 68 face, 21 left hand, 21 right hand
#define MOCAP_FACE_POINTS 478 // MediaPipe's face mesh (468 + the 10 of the irises)
#define MOCAP_FACE_SHAPES 52  // MediaPipe's order: "_neutral" then 51 of ARKit's (no tongueOut)

// A frame: 8 bits per channel, RGB or RGBA (channels 3 or 4), row 0 at the top, stride in bytes.
typedef struct MocapImage {
    const uint8_t* px;
    int w, h, stride, channels;
} MocapImage;

typedef struct MocapBox {
    float x0, y0, x1, y1; // pixels
    float score;
} MocapBox;

typedef struct MocapBody2D {
    MocapBox box;
    float kp[MOCAP_BODY_POINTS][2]; // pixels
    float conf[MOCAP_BODY_POINTS];  // the model's confidence (about 0..1; RTMW's SimCC peak)
} MocapBody2D;

// A face's region: center and size in pixels, rotation in radians (MediaPipe's: the eyes level), and how it was found.
typedef struct MocapFaceRoi {
    float cx, cy, w, h, rot;
    float score;
} MocapFaceRoi;

typedef struct MocapFace2D {
    MocapFaceRoi roi;
    float presence;                       // 0..1: a face is in the region
    float lm[MOCAP_FACE_POINTS][3];       // pixels (x, y) and depth (z, pixels, relative to the face center)
    float shapes[MOCAP_FACE_SHAPES];      // 0..1, MediaPipe's order (mocap_face_shape_name)
} MocapFace2D;

// The whole body in 3D from one view (RTMW3D, the high quality set): the 133 points in pixels with a confidence (as
// MocapBody2D's) and each point's depth relative to the hips (meters along the camera's axis, positive away from the
// camera; the network's SimCC over +-2.17 m, 7.5 mm a bin). The absolute depth is not known: only the differences.
typedef struct MocapBody3D {
    MocapBox box;
    float kp[MOCAP_BODY_POINTS][2];
    float conf[MOCAP_BODY_POINTS];
    float z[MOCAP_BODY_POINTS];
} MocapBody3D;

enum { MOCAP_NN_BODY = 1, MOCAP_NN_FACE = 2, MOCAP_NN_BODY3D = 4 };

typedef struct MocapNn MocapNn;
// Loads the networks of a set (MOCAP_SET_LIVE / MOCAP_SET_HIGH) for the parts asked (MOCAP_NN_BODY | MOCAP_NN_FACE).
// The models must be installed (mocap_models.h). NULL with err.
MocapNn* mocap_nn_open(int set, unsigned parts, NnDevice device, char* err, size_t cap);
void mocap_nn_close(MocapNn* m);
// The fastest device for the networks here, measured with the light body network (batch 1) and kept in the models'
// folder (best_device.txt) until the runtime changes: on Android NNAPI, XNNPACK or the CPU (NN_DEVICE_AUTO there
// takes it), on the PC the GPU or the CPU. report: the times ("NNAPI 41.0 ms, XNNPACK 18.2 ms, CPU 30.5 ms").
NnDevice mocap_nn_best_device(bool remeasure, char* report, size_t cap);
const char* mocap_nn_device(const MocapNn* m); // "DirectML (GPU)"...
// The input sizes: the detector's and the body's (w x h).
void mocap_nn_sizes(const MocapNn* m, int det[2], int body[2]);

// People in a frame (sorted by score, at most max). -1 on an error.
int mocap_nn_detect(MocapNn* m, const MocapImage* img, MocapBox* out, int max, char* err, size_t cap);
// The 133 points of n people at once: box i is in frame imgs[img_of[i]] (img_of NULL: all in imgs[0]).
bool mocap_nn_body(MocapNn* m, const MocapImage* imgs, const int* img_of, const MocapBox* boxes, int n, MocapBody2D* out,
                   char* err, size_t cap);
// The same crops through the 3D whole-body network (opened with MOCAP_NN_BODY3D; mocap_nn_has_body3d): the 133 points
// with their depths.
bool mocap_nn_body3d(MocapNn* m, const MocapImage* imgs, const int* img_of, const MocapBox* boxes, int n, MocapBody3D* out,
                     char* err, size_t cap);
bool mocap_nn_has_body3d(const MocapNn* m);

// Faces in a frame by the face detector (best for a face that fills a good part of the frame: the webcam). -1 on error.
int mocap_nn_face_detect(MocapNn* m, const MocapImage* img, MocapFaceRoi* out, int max, char* err, size_t cap);
// The face of n regions at once (frames as in mocap_nn_body): points, presence and shapes.
bool mocap_nn_face(MocapNn* m, const MocapImage* imgs, const int* img_of, const MocapFaceRoi* rois, int n, MocapFace2D* out,
                   char* err, size_t cap);
// The next frame's region from a face's points (MediaPipe's tracking: the box of the points, the eyes level, x1.5).
void mocap_face_roi_from_landmarks(const MocapFace2D* f, int img_w, int img_h, MocapFaceRoi* out);
// A face's region from the body's face points (a face small in a body video); false when they are not confident.
bool mocap_face_roi_from_body(const MocapBody2D* b, MocapFaceRoi* out);

// The next frame's box from a person's points (RTMPose's video mode: the detector only every few frames): the box of
// the confident points, x1.25 around its center, inside the frame. False when too few points are confident.
bool mocap_box_from_body(const MocapBody2D* b, int img_w, int img_h, MocapBox* out);

// The time spent so far (seconds): detector, body preparation, body network, face preparation, face networks.
void mocap_nn_times(const MocapNn* m, double t[5]);

const char* mocap_face_shape_name(int i); // "_neutral", "browDownLeft"... (MediaPipe's order)
// The shapes in ARKit's order (face_rig.h: face_arkit_name); tongueOut (not given) stays 0.
void mocap_face_shapes_to_arkit(const float mp[MOCAP_FACE_SHAPES], float arkit[52]);

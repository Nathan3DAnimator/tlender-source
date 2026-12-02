// The hands' network of the video mocap (MC8): each hand cut out of the frame at a high resolution (a 224 x 224 crop
// turned upright) and its 21 points found there by MediaPipe's hand landmarks model (Google, Apache 2.0; its 3D from
// Google's GHUM, not MANO), converted to ONNX on the user's machine (tflite_onnx.c) and run by nn_runtime.c like the
// others (DirectML on the PC; NNAPI / XNNPACK / CPU on Android). mocap_models.h's "hand-mediapipe" has the files.
//
// Where the crop comes from:
// - the body's 21 points of the hand (RTMW's 133, mocap_nn.h): mocap_hand_roi_from_body (or the wrist and the elbow
//   when the hand's points are weak);
// - the hand's own points of the previous frame: mocap_hand_roi_from_landmarks (MediaPipe's tracking);
// - a hand alone in the frame (a webcam on the hands): MediaPipe's palm detector, mocap_hand_detect.
// The pre- and post-processing are MediaPipe's (the rotated rect, RGB 0..1, the landmark projection; the palm
// detector's anchors and weighted NMS), checked against the Python references (tlender_tests mocap-hands).
// No UI; one thread per MocapHandNn at a time.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "mocap_hands.h"
#include "mocap_nn.h"

// A hand's region: center and size in pixels, rotation (radians: the hand upright, fingers up), its score, and which
// hand of the person it is (MH_LEFT / MH_RIGHT; -1 unknown)
typedef struct MocapHandRoi {
    float cx, cy, w, h, rot;
    float score;
    int hand;
} MocapHandRoi;

typedef struct MocapHand2D {
    MocapHandRoi roi;
    float presence;                  // 0..1: a hand is in the region
    float right;                     // 0..1: the model's "right hand" score. MediaPipe reads the image as a mirror
                                     // (a selfie): in a camera's own image the person's right hand scores < 0.5
    float lm[MH_POINTS][3];          // pixels (x, y), depth (z, pixels, relative to the wrist)
    float world[MH_POINTS][3];       // meters, around the hand's center, in the camera's axes (x right, y down, z ahead)
} MocapHand2D;

typedef struct MocapHandNn MocapHandNn;
// Loads the hand networks (the palm detector only when `detector`). NULL with err.
MocapHandNn* mocap_hand_nn_open(bool detector, NnDevice device, char* err, size_t cap);
void mocap_hand_nn_close(MocapHandNn* m);
const char* mocap_hand_nn_device(const MocapHandNn* m);

// Hands in a frame by the palm detector (a hand that fills a good part of the frame). -1 on an error.
int mocap_hand_detect(MocapHandNn* m, const MocapImage* img, MocapHandRoi* out, int max, char* err, size_t cap);
// The 21 points of n regions at once (frames as in mocap_nn_body: region i in imgs[img_of[i]], img_of NULL: imgs[0]).
bool mocap_hand_landmarks(MocapHandNn* m, const MocapImage* imgs, const int* img_of, const MocapHandRoi* rois, int n,
                          MocapHand2D* out, char* err, size_t cap);
// The time spent so far (seconds): the palm detector, the crops, the landmarks network.
void mocap_hand_nn_times(const MocapHandNn* m, double t[3]);

// A hand's region from the body's points (COCO-WholeBody: the hand's 21, else the wrist and the elbow). False when the
// body does not show that hand.
bool mocap_hand_roi_from_body(const MocapBody2D* b, int hand, MocapHandRoi* out);
// The next frame's region from the hand's own points (MediaPipe's HandLandmarksToRect + x2, shifted toward the fingers).
void mocap_hand_roi_from_landmarks(const MocapHand2D* h, MocapHandRoi* out);

// One camera's view of a hand for the solver (mocap_hands.h): the crop's points where the crop found the hand (its
// presence as the confidence), else the body's 21 (RTMW's confidence, a third of it: coarse). Either may be NULL.
void mocap_hand_view(const MocapHand2D* h, const MocapBody2D* b, int hand, const MhCam* cam, MhView* out);

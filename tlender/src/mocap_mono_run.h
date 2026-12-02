// MC6: one camera's frames through the networks into mocap_mono.h's points (the offline take and the live mode share
// it). A person followed over the frames: the detector every few frames, the box from the last frame's body between;
// the 133 whole-body points (mocap_nn.h) give the 2D; the 3D guess comes from BlazePose GHUM 3D (mocap_pose3d.h) in the
// region the body gives, or, for study only (TLENDER_MONO_3D=rtmw3d with its model installed), from RTMW3D on the same
// crop (mocap_nn_body3d; measured worse on 20/11: mocap_mono_run.c). No UI.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "mocap_mono.h"
#include "mocap_nn.h"
#include "mocap_pose3d.h"

typedef struct MocapMonoTracker {
    MocapNn* nn;
    MocapPose3DNet* p3;     // NULL: no 3D guess
    int det_every;          // the detector every N frames (8; 1: always)
    int since_det;
    bool have_box;
    MocapBox box;
    MocapBody2D body;       // the last frame's (valid when have_body)
    MocapPose3D pose;       // the last frame's 3D guess (valid when have_pose)
    bool have_body, have_pose;
    bool body3d;            // the 3D guess by RTMW3D (nn opened with MOCAP_NN_BODY3D; p3 stays NULL)
    MocapBody3D b3;         // its last frame (valid when have_b3)
    bool have_b3;
    MocapMonoLens lens;     // the camera (mocap_mono_tracker_set_lens; fx 0: 60 degrees across the frame), for the
                            // RTMW3D depths to become points
    float height;           // the actor's height (m; 0: 1.75)
    // The second depth pass (the high quality set): the 3D network on the mirrored frame too, mirrored back and joined
    // with the first; and the guess kept facing the way the 2D face and shoulders show (mocap_mono_run.c)
    bool flip_pass;
    uint8_t* flip_px;
    size_t flip_cap;
    int facing_fixes, flip_frames;  // guesses turned to face the camera, frames with the second pass
    double sec_detect, sec_body, sec_3d; // time spent
    int frames;
} MocapMonoTracker;

// set: MOCAP_SET_LIVE or MOCAP_SET_HIGH; with_3d: also the 3D guess. False with err (a model missing...).
bool mocap_mono_tracker_open(MocapMonoTracker* tr, int set, NnDevice device, bool with_3d, char* err, size_t cap);
void mocap_mono_tracker_close(MocapMonoTracker* tr);
// The camera and the actor (the RTMW3D guess needs them; a lens for another frame size is scaled to the frames).
void mocap_mono_tracker_set_lens(MocapMonoTracker* tr, const MocapMonoLens* lens, float height);
// One frame: obs (MMP_COUNT * 3) and prior (MMP_COUNT * 4; all zero without the guess). A frame without a person
// gives zeros and true; false only on an error (err).
bool mocap_mono_tracker_frame(MocapMonoTracker* tr, const MocapImage* img, float* obs, float* prior, char* err, size_t cap);

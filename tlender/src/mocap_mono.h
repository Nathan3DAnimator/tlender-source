// The body from one camera (plan item MC6, notas-dev/mocap-por-video-plano.md; merge note notas-dev/onda-mocap-2/mc6.md).
//
// In: per frame the 2D points of the body (mocap_nn.h's 133 whole-body points, mapped to MMP_* below) with their
// confidence, optionally a per frame 3D guess of the same points (mocap_pose3d.h: BlazePose GHUM 3D) that settles the
// depth, the lens, and for a moving camera its path from the scene's camera tracking (track_solve: rotation per frame and
// center up to scale). Out: the bench's 27 joints (mocap_bench.h, MbJoint: [frames x MBJ_COUNT x 3], meters, a world with
// Z up and the floor at z = 0), a confidence per joint, the feet's contacts, the floor and the camera in that world.
//
// How (a temporal lifting by optimization, no network of our own):
// 1. The actor's skeleton: our template (Unity's humanoid joints plus nose, eyes, ears, heels) scaled to the actor's
//    height, the limbs measured from the video (the longest the 2D shows them at their depth). Lengths are kept: bones
//    stiff, the head, the pelvis, the chest and the feet as rigid groups.
// 2. Per frame the points that best fit: the 2D (robust, by confidence), the lengths, the 3D guess as bone directions,
//    smooth acceleration over time (the whole take, offline: no lag), knees that bend forward, toes and nose forward.
//    Solved frame by frame (Gauss-Newton, 102 unknowns) in sweeps back and forth until the take settles.
// 3. The floor: the body's up on average, then a plane through the feet where they stand still. A still camera gets its
//    height and tilt from it; a moving camera (tracked: the scene's rotation and center up to scale) gets the scale that
//    keeps the standing foot still in the world.
// 4. The contacts (a foot low and still), then the take solved again with each contact's foot held in place and the feet
//    kept above the floor.
// Live (mocap_mono_live_*): the same per frame solve, causal (the previous frames predict), a running floor, contacts,
// and a light 1 euro filter: for the webcam and the phone with mocap_nn's light set.
//
// The skeleton: the lifting above keeps its own per frame fit (it needs the 2D, the guess and the lengths together:
// skel_* in mocap_mono.c), sized by the actor's profile; then (rigid_skeleton, on) the common skeleton solver of MC5
// (mocap_skel.h: fixed bones, joint limits, the floor) turns the solved joints into the actor's skeleton, offline by
// mocap_skel_fit (the joints out are that skeleton's) and live by mocap_skel_live_step (the rotations only: the joints
// out stay the lifting's, which hold the feet better live).
// Pure: no UI, no scene, no networks (mocap_mono_run.c ties it to the networks and the video).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mocap_bench.h" // MbJoint, MBJ_COUNT (the header only)
#include "mocap_skel.h"  // MocapActorProfile

// The solved points: the bench's joints, then points the 2D networks see that are not joints.
enum {
    MMP_NOSE = MBJ_COUNT, MMP_L_EYE, MMP_R_EYE, MMP_L_EAR, MMP_R_EAR, MMP_L_HEEL, MMP_R_HEEL,
    MMP_COUNT
};
const char* mocap_mono_point_name(int p);

// The lens: focal lengths and the optical center in pixels; pixel centers at integers (OpenCV's, the networks' outputs).
typedef struct MocapMonoLens {
    float fx, fy, cx, cy;
    int width, height;
} MocapMonoLens;

typedef struct MocapMonoInput {
    int frames;
    const double* t;          // take seconds per frame (ascending)
    const float* obs;         // frames * MMP_COUNT * 3: u, v (pixels), confidence 0..1 (0: not seen)
    // NULL, or frames * MMP_COUNT * 4: x, y, z (meters, the camera's axes: x right, y down, z forward; any origin: only
    // the differences are used) and a confidence 0..1 (0: none)
    const float* prior;
    MocapMonoLens lens;
    // NULL: a still camera. Else frames * 12, the scene's camera tracking: R (3x3 row major, camera -> its world; the
    // camera's axes x right, y down, z forward) then the center C in that world (any scale: solved here). A frame whose
    // R is all zero has no camera (taken from the neighbors).
    const float* cam_track;
    // The tracking's world already has the floor at z = 0 and Z up (track_orient_auto found the floor among the scene's
    // points; its scale may be anything): the scale then comes from the lower foot standing on that floor.
    bool track_floor;
} MocapMonoInput;

typedef struct MocapMonoSettings {
    float height;             // the actor's height (m), the profile's (1.75 when unknown)
    float px_sigma;           // the 2D's error at confidence 1 (pixels, 3)
    float prior_weight;       // the 3D guess (1)
    float smooth;             // the temporal smoothing (1; 0: none)
    bool measure_limbs;       // the limbs' lengths from the video (true)
    bool contacts;            // detect and hold the contacts (true)
    int sweeps;               // passes over the take per round (6)
    // The actor's profile (MC5's, measured once): each joint's distance to its parent (MbJoint order, meters); 0 for
    // the ones not known (the template's, scaled to the height). A known profile skips measure_limbs for those.
    float profile[MBJ_COUNT];
    // The last step by MC5's skeleton solver (true): the joints out come from a skeleton with fixed bones and limits,
    // and the result has each bone's rotation (rot). False: the lifting's joints as they are (no rot).
    bool rigid_skeleton;
} MocapMonoSettings;
void mocap_mono_defaults(MocapMonoSettings* s);

typedef struct MocapMonoResult {
    int frames;
    double* t;                // frames (copied from the input)
    float* joints;            // frames * MBJ_COUNT * 3: meters, world Z up, floor at z = 0
    float* conf;              // frames * MBJ_COUNT: 0..1
    uint8_t* contact;         // frames * 2: left foot, right foot on the floor
    float* points;            // frames * MMP_COUNT * 3: every solved point (world)
    float* rot;               // frames * MBJ_COUNT * 4 (w x y z), mocap_skel.h's MocapSkelFrame.rot: the hips' in the
                              // world, the others local to the parent; NULL without rigid_skeleton
    float skel_error;         // the mean distance of the lifting's joints to the skeleton's (m; 0 without it)
    MocapActorProfile profile; // the skeleton rot and the joints were fitted with (with rigid_skeleton)
    float* cam;               // frames * 12: the camera in that world: R (camera -> world, the camera's axes x right,
                              // y down, z forward), C (meters)
    float scale;              // a moving camera: meters per unit of the tracking's world (1: still)
    float cam_height;         // the camera above the floor at the first frame (m)
    float floor_tilt_deg;     // the floor's angle from the camera's horizon (the camera looking down: positive)
    float len[MMP_COUNT];     // each point's distance to its parent in the skeleton (m)
    float reproj_px;          // mean 2D error of the confident points (pixels)
    int contacts_found;       // contact spans
    double seconds;
} MocapMonoResult;
void mocap_mono_result_free(MocapMonoResult* r);

// The whole take, offline (the high quality mode). False with the reason.
bool mocap_mono_solve(const MocapMonoInput* in, const MocapMonoSettings* s, MocapMonoResult* out, char* err, size_t cap);

// --- Live --------------------------------------------------------------------------------------------------------------
typedef struct MocapMonoLive MocapMonoLive;
MocapMonoLive* mocap_mono_live_new(const MocapMonoSettings* s, const MocapMonoLens* lens);
void mocap_mono_live_free(MocapMonoLive* l);
// One frame (obs MMP_COUNT * 3, prior NULL or MMP_COUNT * 4, as in MocapMonoInput) at take time t: the joints now
// (MBJ_COUNT * 3, world, the floor at z = 0 once found; before that a floor guessed under the feet), their confidence,
// the contacts. False when the frame has too few points (the outputs hold the last pose).
bool mocap_mono_live_push(MocapMonoLive* l, double t, const float* obs, const float* prior, float* joints, float* conf,
                          uint8_t contact[2]);
// The camera in the live world (R camera -> world, C), and whether the floor is settled (enough frames seen).
bool mocap_mono_live_camera(const MocapMonoLive* l, float cam[12]);
// The last frame's bone rotations (MBJ_COUNT * 4, as MocapMonoResult.rot); false without rigid_skeleton or a frame.
bool mocap_mono_live_rot(const MocapMonoLive* l, float* rot);
// Seconds of solving so far, frames solved.
void mocap_mono_live_stats(const MocapMonoLive* l, double* seconds, int* frames);

// --- From the networks ------------------------------------------------------------------------------------------------
struct MocapBody2D;
struct MocapPose3D;
// The 133 whole-body points (mocap_nn_body) and the 3D guess (mocap_pose3d_run; NULL: none) as one frame's obs and
// prior (prior NULL: not written). min_conf: points below it count as not seen.
void mocap_mono_frame_from_nn(const struct MocapBody2D* body, const struct MocapPose3D* p3, float min_conf, float* obs,
                              float* prior);
struct MocapBody3D;
// The 3D whole-body network's frame (mocap_nn_body3d: each point's depth relative to the hips, no absolute depth) as the
// frame's prior (MMP_COUNT * 4, written whole): the hips' depth comes from the template's known lengths (the shoulders'
// and hips' width, the torso, the upper arms and legs, the shins, scaled to the height) seen through the lens, then every
// point is back-projected at its depth. Nothing written (all zero) when too few points settle the depth.
void mocap_mono_prior_from_body3d(const struct MocapBody3D* b3, const MocapMonoLens* lens, float height, float min_conf,
                                  float* prior);
// The torso's facing in a prior (camera axes: < 0 toward the camera, 0 unknown) and the depth mirrored about its mean
// (the same 2D seen the other way round).
float mocap_mono_prior_facing(const float* prior);
void mocap_mono_prior_reflect(float* prior);

// A temporal model's motion (FlowHMR's, ExMR's: the whole take at once, steady but not pinned to the picture) as the
// solver's 3D guess, so the solve keeps its depth and its smoothness and fits the 2D of the picture (20/11/2026).
// joints: mframes * MBJ_COUNT * 3 in the model's own world (Z up, meters), on a grid at mrate from mt0 (take seconds);
// conf: mframes * MBJ_COUNT (NULL: all 1). The still camera that maps that world onto the picture is found from the 2D
// (obs, frames * MMP_COUNT * 3 at the take times t): a robust perspective-n-point over every confident joint of the take,
// started from a ring of viewpoints at the distance the actor's size in pixels gives. prior (frames * MMP_COUNT * 4,
// written whole) gets each joint in the camera's axes with confidence 1; the frames the motion does not cover stay zero.
// cam: NULL or 12 floats, R (world -> camera, rows) then t; reproj_px: NULL or the median 2D distance of the confident
// joints after the fit. False when fewer than 30 joint-frames tie the motion to the picture (prior untouched).
bool mocap_mono_prior_from_motion(const float* joints, const float* conf, int mframes, double mt0, double mrate,
                                  const double* t, const float* obs, int frames, const MocapMonoLens* lens, float* prior,
                                  float cam[12], float* reproj_px);

// The model's motion pinned to the picture: each joint moved by the least that brings it onto its 2D point, across the
// camera's ray only (the depth stays the model's: one camera does not see it), the move smoothed in time and kept
// small (a model is steady and its error is centimeters). joints: frames * MBJ_COUNT * 3 at the source frames, the
// model's world, changed in place; obs as above; cam from mocap_mono_prior_from_motion. sigma_px: the 2D's error at
// confidence 1 (pixels); sigma_m: how far the model may be off (meters); smooth_s: the move's smoothing (seconds, a
// Gaussian; 0: none); rate: frames per second. A point farther than 12 sigma_px from the model is a wrong 2D (a swapped
// side, a guess) and does not pull. Returns the mean move (meters).
float mocap_mono_fit_motion_2d(float* joints, int frames, const float* obs, const MocapMonoLens* lens, const float cam[12],
                               float sigma_px, float sigma_m, float smooth_s, double rate);

// The body re-placed per frame in a prior from mocap_mono_prior_from_motion (camera axes): a temporal model's pose is
// steady but its turn and its place in the world drift (FlowHMR on a webcam take, 20/11/2026: no one still camera fits the
// whole take, 100 px against the truth's 34). Per frame the rigid move of the whole body (a turn about the hips and a
// shift) that puts its joints on the 2D, robust; the moves smoothed over smooth_s seconds (frames without enough points
// take their neighbors'), then applied to the prior. moves: NULL or frames * 6 (the turn's rotation vector, the hips'
// shift; camera axes). Returns the frames that had their own move.
int mocap_mono_prior_replace(float* prior, int frames, const double* t, const float* obs, const MocapMonoLens* lens,
                             float smooth_s, float* moves);

// One frame's obs (MMP_COUNT * 3, from mocap_mono_frame_from_nn) kept only where the picture really shows the point
// (mocap_presence_points on the body's 23 points, and strictly down each chain: a knee with its hip seen, an ankle with
// its knee, a wrist with its elbow): a webcam's legs are guesses the networks place inside the frame with a high
// confidence, and a fit to the picture that trusts them puts the body anywhere.
void mocap_mono_obs_keep_seen(float* obs, const struct MocapBody2D* body, int width, int height);

// The same re-placing on the model's own joints (the world, Z up): per frame the camera that puts that frame's body on
// its 2D, solved from the still camera cam (mocap_mono_prior_from_motion), read as a rigid move of the body in the world
// (X' = Rg^T (Rk X + tk - tg)); the moves' rotation vectors and shifts smoothed over smooth_s seconds (frames with fewer
// than 6 seen points take their neighbors'), then applied. joints: frames * MBJ_COUNT * 3 at the take times t, changed in
// place. Returns the frames with their own move.
int mocap_mono_motion_replace(float* joints, int frames, const double* t, const float* obs, const MocapMonoLens* lens,
                              const float cam[12], float smooth_s);

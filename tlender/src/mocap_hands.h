// The video mocap's hands and fingers (plan item MC8 of notas-dev/mocap-por-video-plano.md): from the 21 points of a
// hand seen in one or more cameras to the rotations of its 15 finger bones, relative to the wrist.
//
// The pieces (no UI, no scene; pure C, the same on the PC and on Android):
// - The hand model of an actor (MhHandModel): where the five finger bases sit in the hand's frame and the length of
//   the 15 bones, measured once from the take (mh_model_calibrate) and then fixed: the fingers never stretch.
// - The solver (mh_solve): the hand's pose (wrist position, hand rotation and 21 finger angles: 4 per finger, 5 for the
//   thumb) fitted by Levenberg-Marquardt to the 2D points of every camera that sees the hand (pixels, weighted by the
//   network's confidence, robust to outliers), to the network's metric 3D of the hand (MediaPipe's world landmarks,
//   one camera) and to the wrist given by the body's solver, with the anatomical limits of every joint (the PIP and
//   DIP are hinges, the MCP has two axes, the thumb's base three) and a weak prior from the previous frames.
// - The tracker (mh_track_*): frame after frame, a filter that removes the jitter without lagging the fast moves, the
//   hidden hand kept by its context (a hand that leaves every view holds its last pose and comes back blended, no
//   jumps; offline the gap is bridged from both sides), the contacts (fingertips and palm against the body's capsules
//   and against objects, the thumb against the other fingers: the pinch closed, nothing goes through the body) and the
//   held object (a sphere fitted to a grasping hand).
// - Several cameras: the solver takes them all at once (a point seen by one camera still counts); mh_triangulate is
//   the plain weighted triangulation (the starting pose and the "before" of the measures).
//
// The points: MediaPipe's and COCO-WholeBody's order (the same): 0 wrist; thumb 1 CMC, 2 MCP, 3 IP, 4 tip; index 5 MCP,
// 6 PIP, 7 DIP, 8 tip; middle 9..12; ring 13..16; little 17..20. In MocapBody2D (mocap_nn.h) the left hand is 91..111
// and the right hand 112..132.
// The bones: finger f (0 thumb .. 4 little), segment k (0 proximal, 1 intermediate, 2 distal) is bone f * 3 + k, from
// point 1 + 4f + k to point 2 + 4f + k; the order of livecap.h's LCB_*_THUMB_PROXIMAL.. (Unity's HumanBodyBones).
//
// The hand's frame (the "wrist" the rotations are relative to; right handed): origin at the wrist point, X from the
// wrist to the middle finger's MCP, Z out of the palm (palmar), Y = Z x X, which points to the thumb's side on the
// left hand and to the little finger's side on the right hand (the two hands are mirror images: every angle below
// means the same on both). The finger angles (radians): flexion > 0 bends toward the palm, abduction > 0 moves toward
// the thumb, the thumb's twist > 0 turns its pad toward the fingers.
// A bone's frame: its X along the bone (from its point to the next); at rest (all angles 0) the fingers' bones are
// the hand's frame moved to their base, the thumb's bones the thumb's rest frame (MhHandModel.thumb_rest).
// The rotation of a bone (MhHandResult.local): its frame relative to its parent's (the proximal bones: relative to the
// hand's frame, the thumb's to its rest frame), so the rest pose is the identity. MC10's retarget maps these frames to
// the rig's own rest.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MH_POINTS 21
#define MH_BONES 15
#define MH_ANGLES 21   // thumb: CMC flexion, CMC abduction, CMC twist, MCP flexion, IP flexion; then per finger:
                       // MCP flexion, MCP abduction, PIP flexion, DIP flexion
#define MH_PARAMS 27   // wrist position (3), hand rotation (3), the angles
#define MH_MAX_VIEWS 8
#define MH_MAX_COLLIDERS 32

enum { MH_LEFT = 0, MH_RIGHT = 1 };

// The angle indices
enum {
    MHA_THUMB_CMC_FLEX = 0, MHA_THUMB_CMC_ABD, MHA_THUMB_CMC_TWIST, MHA_THUMB_MCP_FLEX, MHA_THUMB_IP_FLEX,
    MHA_FINGER0 = 5, // + 4 * (finger - 1) + MHA_MCP_FLEX..
};
enum { MHA_MCP_FLEX = 0, MHA_MCP_ABD, MHA_PIP_FLEX, MHA_DIP_FLEX };

// "LeftThumbProximal".. (livecap.h's names); the LcBone of a hand's bone.
const char* mh_bone_name(int hand, int bone);
int mh_bone_lcb(int hand, int bone);
const char* mh_angle_name(int a); // "thumb CMC flexion"..
// The anatomical limits of each angle (radians).
void mh_angle_limits(int a, float* lo, float* hi);

// --- The actor's hand --------------------------------------------------------------------------------------------
typedef struct MhHandModel {
    float base[5][3];      // the thumb's CMC and the fingers' MCP in the hand's frame (m), anatomical axes: x along the
                           // hand, y toward the thumb, z palmar (the same numbers for both hands)
    float len[5][3];       // the 15 bones (m)
    float thumb_rest[3];   // the thumb's rest frame from the hand's: abduction, flexion, twist (radians)
    float tip_radius;      // a fingertip's pad (m): the contacts
    float hand_length;     // wrist to the middle finger's tip, straight (m)
} MhHandModel;

// An average adult hand scaled to a hand length (0: 0.185 m).
void mh_model_default(MhHandModel* m, float hand_length);
// Measures the actor's hand from 3D points over the take (triangulated, or the network's metric 3D): the median of
// every bone length and base position over the frames whose points are confident (w[f][p] > 0.5; w NULL: all).
// hand_length > 0 rescales the result to it (the actor's profile). Returns the frames used (0: m untouched).
int mh_model_calibrate(MhHandModel* m, int hand, const float (*pts)[MH_POINTS][3], const float (*w)[MH_POINTS],
                       int frames, float hand_length);

// --- A pose ------------------------------------------------------------------------------------------------------
typedef struct MhPose {
    float wrist[3];        // m, world
    float rot[4];          // the hand's frame in the world (w x y z)
    float a[MH_ANGLES];    // radians
} MhPose;

// The rest pose (straight open hand) at a wrist and rotation.
void mh_pose_rest(MhPose* p, const float wrist[3], const float rot[4]);
// Forward kinematics: the 21 points (world) of a pose, and (bones != NULL) each bone's frame in the world (quaternion).
void mh_pose_points(const MhHandModel* m, int hand, const MhPose* p, float pts[MH_POINTS][3], float bones[MH_BONES][4]);
// Each bone's rotation relative to its parent (quaternions w x y z; the identity at rest).
void mh_pose_local(const MhHandModel* m, int hand, const MhPose* p, float local[MH_BONES][4]);
// The hand's frame from points (wrist, index/middle/little MCP): rotation w x y z. False when degenerate.
bool mh_frame_from_points(int hand, const float pts[MH_POINTS][3], float rot[4]);
// The plain inverse: the angles read straight from 21 points (each bone's direction, no limits, no model): the
// "before" of the measures, and the solver's start.
void mh_pose_from_points(const MhHandModel* m, int hand, const float pts[MH_POINTS][3], MhPose* out);

// --- Cameras and observations ----------------------------------------------------------------------------------
// A calibrated camera, OpenCV's convention: x_cam = R * X + t (x right, y down, z forward), pixel u = fx * x / z + cx,
// v = fy * y / z + cy (continuous coordinates: pixel i spans i..i+1).
typedef struct MhCam {
    float R[9], t[3];      // row major
    float fx, fy, cx, cy;
    int width, height;
} MhCam;
bool mh_cam_project(const MhCam* c, const float X[3], float uv[2]); // false behind the camera
// A camera from a position and its right/up/forward axes and the tangents of its half field of view (the bench's
// cameras, mocap_bench.h's MbSource.cam).
void mh_cam_from_axes(MhCam* c, const float pos[3], const float fwd[3], const float right[3], const float up[3],
                      float half_w, float half_h, int width, int height);

typedef struct MhView {
    const MhCam* cam;
    float pt[MH_POINTS][2];   // pixels
    float conf[MH_POINTS];    // 0..1 (0: not seen)
} MhView;

typedef struct MhObs {
    int views;
    MhView view[MH_MAX_VIEWS];
    // The network's metric 3D of the hand (MediaPipe's world landmarks: meters, around the hand's center, in the axes
    // of camera `local3d_view`): its shape and its rotation (one camera has no other depth).
    bool has_local3d;
    int local3d_view;
    float local3d[MH_POINTS][3];
    float local3d_conf;       // 0..1
    // The wrist from the body's solver (MC5/MC6), world, and how much to trust it.
    bool has_wrist;
    float wrist[3];
    float wrist_conf;
} MhObs;

// Weighted triangulation of one point from its views (DLT on the confident ones, then Gauss-Newton on the pixels; with
// 3+ views a view far from where the others put the point is dropped). Returns the views used (< 2: none).
int mh_triangulate(const MhObs* o, int point, float min_conf, float X[3], float* err_px);

// --- The solver --------------------------------------------------------------------------------------------------
typedef struct MhSolveOpts {
    int iterations;        // Levenberg-Marquardt steps (default 12)
    float min_conf;        // points below are ignored (0.2)
    float robust_px;       // the robust kernel's scale, as a fraction of the hand's size in the view (0.06)
    float w_local3d;       // the network's 3D (1)
    float w_wrist;         // the body's wrist (2)
    float w_prior;         // the previous pose (per frame; the tracker sets it from the visibility)
    float w_coupling;      // DIP ~ 2/3 PIP, the anatomy's coupling (0.02)
    bool limits;           // the anatomical limits (true)
    int targets;           // extra 3D targets (contacts): point index, position, weight
    int target_point[16];
    float target_pos[16][3];
    float target_w[16];
} MhSolveOpts;
void mh_solve_defaults(MhSolveOpts* o);

typedef struct MhSolveStats {
    int iterations, residuals, points_seen;
    float rms_px;          // the 2D residual (pixels, mean over the views)
    float cost0, cost;
} MhSolveStats;

// Fits pose (in: the start; out: the result) to the observations. prior (NULL: none) pulls by o->w_prior.
bool mh_solve(const MhHandModel* m, int hand, const MhObs* obs, const MhPose* prior, const MhSolveOpts* o, MhPose* pose,
              MhSolveStats* st);
// A starting pose from the observations alone: the triangulated points (2+ views), or the network's 3D placed at the
// body's wrist or at the depth its size gives (one view). False when there is too little.
bool mh_initial_pose(const MhHandModel* m, int hand, const MhObs* obs, float min_conf, MhPose* out);

// --- Contacts ------------------------------------------------------------------------------------------------------
enum { MH_COL_BODY = 0, MH_COL_OBJECT = 1 };
// A capsule (a sphere when a == b): a body part (from the body's joints) or an object in the scene.
typedef struct MhCollider {
    float a[3], b[3], r;
    int id, kind;
} MhCollider;

// The contact bits of a hand: the five fingertips, the palm, and the pinch (thumb tip on another fingertip)
enum { MH_C_THUMB = 1, MH_C_INDEX = 2, MH_C_MIDDLE = 4, MH_C_RING = 8, MH_C_LITTLE = 16, MH_C_PALM = 32, MH_C_PINCH = 64 };

// --- The tracker ---------------------------------------------------------------------------------------------------
enum { MH_SEEN = 0, MH_PARTIAL, MH_HELD };

typedef struct MhHandResult {
    double t;
    MhPose pose;
    float pts[MH_POINTS][3];   // the solved points (world)
    float local[MH_BONES][4];  // each finger bone's rotation relative to its parent (w x y z)
    float conf;                // 0..1: from the images (1) .. held by context (0)
    int state;                 // MH_SEEN, MH_PARTIAL (some points hidden), MH_HELD (none seen: context)
    uint32_t contact;          // MH_C_* bits
    int contact_id[6];         // the collider of each fingertip / the palm (-1: none; -2: the held object)
    int pinch_finger;          // the finger the thumb pinches (1..4), 0 none
    float object[4];           // a held object: sphere center (world) and radius (0: none)
    float solve_ms;
} MhHandResult;

typedef struct MhTrackOpts {
    MhSolveOpts solve;
    float min_cutoff_hz;       // the One Euro filter on the angles: the cutoff at rest (0.7)
    float beta;                // and how fast it opens with speed (0.5)
    float hold_seconds;        // a hidden hand holds its pose this long, then eases to a relaxed one (1.5)
    float blend_seconds;       // a hand that comes back blends in over this (0.4)
    float contact_dist;        // a fingertip within this of a surface touches it (m, 0.010)
    float pinch_dist;          // thumb and fingertip closer than this pinch (m, 0.022: closed to 2 tip radii)
    bool contacts, objects, filter;
} MhTrackOpts;
void mh_track_defaults(MhTrackOpts* o);

typedef struct MhTracker MhTracker;
MhTracker* mh_tracker_new(const MhHandModel* m, int hand, const MhTrackOpts* o);
void mh_tracker_free(MhTracker* t);
void mh_tracker_reset(MhTracker* t);
// One frame, live (causal). cols: the body's capsules and the objects (may be NULL). Fills out.
void mh_tracker_step(MhTracker* t, double time, const MhObs* obs, const MhCollider* cols, int ncols, MhHandResult* out);

// The whole take at once (after recording): the same per frame solve, then a zero-lag smoothing (forward and
// backward), the hidden spans bridged from both sides, the contacts. obs[f] at times[f]; cols(f) gives frame f's
// colliders (NULL: none). out[frames].
typedef int (*MhCollidersFn)(void* user, int frame, MhCollider* out, int cap);
void mh_track_offline(const MhHandModel* m, int hand, const MhTrackOpts* o, const double* times, const MhObs* obs,
                      int frames, MhCollidersFn cols, void* user, MhHandResult* out);

// --- Small math shared with the bench and the tests -------------------------------------------------------------------
void mh_quat_mul(const float a[4], const float b[4], float out[4]);
void mh_quat_rotate(const float q[4], const float v[3], float out[3]);
void mh_quat_from_axis_angle(const float axis[3], float angle, float q[4]);
float mh_quat_angle(const float a[4], const float b[4]); // the angle between two rotations (radians)
void mh_quat_to_mat(const float q[4], float m[9]);
void mh_mat_to_quat(const float m[9], float q[4]);
// The distance from p to a capsule's surface (negative inside); the closest surface point and its normal.
float mh_capsule_dist(const MhCollider* c, const float p[3], float surf[3], float normal[3]);
// The sphere through points (least squares): center, radius; returns the RMS distance to it (huge when degenerate).
float mh_fit_sphere(const float (*p)[3], int n, float c[3], float* r);

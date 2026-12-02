// Locks in time and Reach (plan item AM29; Motion Check's "fix" of plan item AM8 uses the same): a hand or a foot of
// an animated character held in place over a range of frames, or moved at one frame with the change spread over the
// frames around it. The full-body solver (fbik_char.h) runs frame by frame with the hand or the foot pinned, and the
// result is keyed as plain keys on an animation layer (an additive layer with a weight is the usual choice: the
// animation below stays as it is and the layer's weight blends the correction in).
//
// One of the optional pose tools (rule 15.0 of the plan): nothing in the evaluation of a scene calls it.
#pragma once
#include <stdbool.h>

#include "charmap.h"

typedef struct Scene Scene;

typedef struct PoseLockSpec {
    int role;           // the joint that is held or moved: CR_FOOT_L / CR_FOOT_R / CR_HAND_L / CR_HAND_R
    int frame_start, frame_end; // the frames it holds over (a Reach: the one frame that was edited, both the same)
    int ease_in, ease_out;      // frames before the start and after the end over which it blends in and out (a smooth step)
    // A lock: the joint stays at `place` (armature space; has_place false: where it is at frame_start).
    // A Reach: the joint goes to where the animation has it plus `offset` (armature space) times the blend.
    bool reach;
    bool has_place;
    vec3 place, offset;
    bool rotation;      // a lock also holds the orientation the joint has at frame_start
    bool only_xy;       // a lock on the floor's plane only: the height stays the animation's (a sliding foot)
    bool floor;         // the joint is never below `floor_z` plus its standing height (a foot through the floor)
    float floor_z;      // armature space (the rig's rest floor is posedrag_rest_floor)
    bool move_hips;     // the hips give way first (a body that sank lifts back up) instead of the limbs bending
} PoseLockSpec;

typedef struct PoseLockReport {
    int frames;              // frames solved
    int bones_keyed, keys;
    float worst_error;       // how far a held joint ended from its place at full blend, meters
    float slide_before, slide_after; // the fastest a locked joint moved along the floor inside its range, m/s, before and after
    double ms_per_frame;
} PoseLockReport;

// Keys on a layer change what the frames around them evaluate to (a curve holds its first and last values and joins
// its keys). A correction keyed over [first, last] on a layer therefore also keys the frame before and the frame after
// with what they evaluate to before the correction, so nothing outside the range changes. Records the bones' channels
// at those two frames (call before keying the range) and keys them (after). `bones` lists the bones, `n` of them.
typedef struct PoseLockBounds {
    int frame[2];
    int n;
    float* values; // 10 per bone per frame
} PoseLockBounds;
bool poselock_bounds_record(Scene* s, int object, const int* bones, int n, int first, int last, PoseLockBounds* out);
int poselock_bounds_key(Scene* s, int object, const int* bones, const PoseLockBounds* b, int layer); // frees it; keys made

// How much of a spec acts at a frame: 1 inside the range, a smooth step over the ease frames, 0 outside.
float poselock_weight(const PoseLockSpec* k, int frame);
// Solves the specs over the frames they touch and keys the bones that changed on `layer` (rotation keys; location
// keys on the bones that moved), every frame, so that the layers evaluate to the solved pose. On a control rig the
// pose goes to the controls (pose_rigout.h). The scene comes back at its current frame. Returns the frames keyed (0:
// nothing to do: no map, a locked layer, a role without a bone). rep may be NULL.
int poselock_bake(Scene* s, int object, const PoseLockSpec* specs, int count, int layer, PoseLockReport* rep);

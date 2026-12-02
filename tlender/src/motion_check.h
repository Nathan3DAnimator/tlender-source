// Motion Check (plan item AM8): what makes an animated character look wrong, found by playing the animation through
// its character definition (charmap.h): a foot that slides while it stands, a joint that pops (a jump in one frame,
// or a quaternion that flips sign), a foot that goes through the floor, a joint beyond its limit (joint_limits.h).
// Each item names the role, the frames and how bad it is, and has a fix: the foot locked in place or lifted to the
// floor (pose_lock.h), the joint smoothed, the pose brought inside the limits; the fixes are plain keys on a layer.
//
// One of the optional pose tools (rule 15.0 of the plan): nothing in the evaluation of a scene calls it.
#pragma once
#include <stdbool.h>

#include "charmap.h"

typedef struct Scene Scene;

typedef enum MotionIssueKind {
    MCK_FOOT_SLIDE = 0, // a foot on the floor moving along it
    MCK_JOINT_POP,      // a joint that jumps in one frame and comes back, or whose quaternion flips sign
    MCK_FOOT_FLOOR,     // a foot below the floor
    MCK_LIMIT,          // a joint beyond its limit
    MCK_COUNT
} MotionIssueKind;
const char* motioncheck_kind_name(int kind); // msgid

typedef struct MotionIssue {
    int kind;            // MotionIssueKind
    int role;            // the foot, or the joint
    int frame_start, frame_end;
    int worst_frame;     // where "go to the frame" goes
    float value;         // the worst of it: meters per second (slide), degrees in one frame (pop), meters below the floor
                         // (floor), degrees beyond the limit (limit)
    bool flip;           // a pop that is a quaternion changing sign
} MotionIssue;

typedef struct MotionCheckParams {
    float contact_height; // an ankle this far above its standing height is still on the floor, in hip heights (0: 0.04)
    float slide_speed;    // a foot on the floor faster than this slides, in hip heights per second (0: 0.03)
    float step_speed;     // ... unless it is this fast: a step taken low, in hip heights per second (0: 1.5)
    float pop_degrees;    // a joint that turns more than this in one frame, and three times more than in the frames
                          // beside it, pops (0: 25)
    float floor_depth;    // an ankle this far below its standing height is through the floor, in hip heights (0: 0.01)
    float limit_degrees;  // beyond a limit by more than this (0: 2)
    bool has_floor;       // floor_z is given (else the rig's rest floor)
    float floor_z;        // armature space
} MotionCheckParams;

// The issues of the armature object's animation over [frame_start, frame_end], in the order of the frames. The scene
// comes back at its current frame. Returns how many (at most cap written). 0 without a character definition.
int motion_check(Scene* s, int object, int frame_start, int frame_end, const MotionCheckParams* p, MotionIssue* out, int cap);
// One line for an issue, in the interface's language.
void motion_check_text(const MotionIssue* is, char* out, size_t cap);
// The fix of an issue, keyed on `layer`: a sliding foot is locked where it stood when the slide began; a foot through
// the floor is lifted to it; a popping joint takes the turn halfway between the frames beside it (a flipped
// quaternion is keyed with the sign of the frame before); a joint beyond its limit is brought inside it. Returns the
// frames keyed (0: nothing changed). The caller makes it one undo step.
int motion_check_fix(Scene* s, int object, const MotionIssue* is, const MotionCheckParams* p, int layer);

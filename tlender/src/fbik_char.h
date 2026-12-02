// The full-body solver on a character (plan item AM4): the tree of fbik.h built from an armature's character
// definition (charmap.h), with the stiffness of each part of the body, the joint limits and the masses of the map
// (joint_limits.h), and the solved pose written back as plain pose channels (FK).
//
// The tree is the body: hips (the root, free to move), spine, chest, neck, head, clavicles, arms, hands, legs, feet
// and toes; fingers only when asked. The face (jaw, eyes) and the twist bones are never in it: they keep what they
// have. Each joint is the SKELETON bone of a role, at its place and orientation in the armature's current pose, hung
// from the bone of the role above it, whatever other bones sit between the two in the armature.
//
// Pure (no ImGui, no Scene). Nothing in the evaluation of an armature calls it.
#pragma once
#include "charmap.h"
#include "fbik.h"

enum {
    CHARIK_FINGERS = 1,   // the fingers are joints too (they bend with a hand that is dragged); else they follow the hand
    CHARIK_NO_LIMITS = 2, // the map's joint limits are left out
};

typedef struct CharIk {
    int n;
    FbikJoint joints[FBIK_MAX_JOINTS];
    int role[FBIK_MAX_JOINTS];   // the role of each joint
    int bone[FBIK_MAX_JOINTS];   // its skeleton bone in the armature
    int posed[FBIK_MAX_JOINTS];  // the bone that is posed for it (the FK control in a control rig, else the bone)
    int joint_of_role[CR_COUNT]; // -1: the role is not in the tree
    float height;                // from the lowest to the highest joint when it was built (a scale for the steps)
    bool plain;                  // every joint is posed directly and the armature has no constraints: the fast write
} CharIk;

// The stiffness a role's joint gets (1: a limb's joint; the spine, the neck and the clavicles resist more).
float charik_role_stiffness(int role);
// Builds the tree from the armature's current pose (armature_update first). False when the hips are not mapped.
bool charik_build(const Armature* a, const CharMap* m, unsigned flags, CharIk* ik);
// An effector at a role's joint as it is now: its place and orientation as the target, nothing switched on.
// False when the role is not in the tree.
bool charik_effector(const CharIk* ik, int role, FbikEffector* out);
// Parameters that fit the character's size (the step, the weight of an orientation against a place), limits on.
void charik_params(const CharIk* ik, FbikParams* out);
bool charik_solve(CharIk* ik, const FbikEffector* effectors, int count, const FbikParams* params, FbikResult* result);
// Writes the tree's pose to the pose channels of the bones posed for the roles, the bones above first, and leaves the
// armature evaluated. Bones without a role keep their channels. Returns how many bones were posed.
int charik_write_pose(Armature* a, const CharMap* m, const CharIk* ik);
// charpose_set_role_rotation (pose_ref.h) changing nothing but the rotation channel of the bone posed for the role:
// its location and scale keep their exact values (the pose tools only turn bones).
void charik_set_role_rotation(Armature* a, const CharMap* m, int role, const float q[4]);
// How far the armature's current pose is from the tree's: the largest distance between a joint and its skeleton
// bone's head (meters). What a control rig's limbs in IK make of the pose shows here.
float charik_pose_error(const Armature* a, const CharIk* ik);

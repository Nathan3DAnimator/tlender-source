// Full-body IK (plan item AM4): a solver for a whole character at once, for the optional pose tools (rule 15.0 of the
// plan). A tree of joints (the body's bones, the root free to move), a few effectors (points of joints with a place
// and an orientation to reach) and what holds the pose together: pins that must be met exactly, softer goals solved in
// what the pins leave free, a stiffness per joint, the joint limits of the character definition (joint_limits.h), a
// floor the feet do not cross, the center of mass kept over the feet and a pull toward a home pose.
//
// It is a solver of its own. The IK constraint's solvers (ik_solver.c: Blender's Standard IK; the FABRIK in rig.c) are
// not used, called or changed by it, and nothing in the evaluation of an armature calls it: only the pose tools do,
// and what they write is a plain pose.
//
// The method: damped least squares on the Jacobian in the space of the goals (a small matrix: a few rows per
// effector), in two priorities joined by a Schur complement, with the joints weighted by their stiffness; the limits
// are enforced by clamping each joint's flexion, abduction and twist after every step.
//
// Everything is in one space (the armature's), meters and radians, quaternions w x y z. No UI, no Scene, no Armature.
#pragma once
#include <stdbool.h>

#define FBIK_MAX_JOINTS 128
#define FBIK_MAX_EFFECTORS 32

typedef struct FbikJoint {
    int parent;          // index in the array (parents first), -1: the root (one root; it turns and moves)
    double pos[3];       // the joint's place (the bone's head). In: the pose to start from. Out: the solved pose.
    double rot[4];       // the bone's orientation. In and out.
    double stiffness;    // how much it resists turning: 1 a limb's joint, more for the spine; 0 counts as 1
    bool locked;         // it does not turn: it follows its parent
    // The limits of the joint (joint_limits.h): the rotation of the bone relative to its parent's, measured against
    // the canonical pose (ref, parent_ref), split in flexion about axis_a, abduction about axis_b and twist about
    // axis_d (the bone's line), each inside lim_min..lim_max. A joint that starts outside keeps where it starts.
    bool has_limit;
    double ref[4], parent_ref[4];
    double axis_d[3], axis_a[3], axis_b[3];
    double lim_min[3], lim_max[3];
    // Its share of the body's mass and where its center is, in the joint's own frame (for the balance).
    double mass, mass_center[3];
} FbikJoint;

typedef struct FbikEffector {
    int joint;
    double local[3];     // the point that reaches, in the joint's frame (0 0 0: the joint itself)
    bool use_pos, use_rot;
    double pos[3];       // where the point goes
    double rot[4];       // the orientation the joint's bone takes
    bool pin;            // met exactly, before the others (a locked hand, a planted foot); else a goal with a weight
    double weight;       // of a goal: 1 the dragged handle, less for a hint (elbow, knee); 0 counts as 1
    bool floor;          // only a floor: the point stays at or above pos[2] (no place to reach; exact, like a pin)
} FbikEffector;

typedef struct FbikParams {
    int max_iterations;      // 0: 60
    double tolerance;        // the pins' error the solver stops at, meters (0: 1e-5)
    double root_stiffness;   // of moving the root (0: 1). Bigger: the limbs give way before the hips move
    double max_step;         // how far a goal pulls in one iteration, meters (0: 0.1)
    double rot_length;       // what a radian of an orientation goal weighs against a meter (0: 0.2)
    bool use_limits;
    double home_pull;        // 0..1: how much each iteration pulls the joints back to the pose the solve started at,
                             // in what the goals leave free (keeps the body from drifting)
    bool balance;            // the center of mass is pulled over the support box (x and y, armature space)
    double support_min[2], support_max[2];
    double balance_weight;   // 0: 1
    // The comfort of the joints (0: off, as before). twist_stiffness: how much more a turn about the bone's own line
    // costs than a bend (a twisted forearm or spine reads as broken; 4 is a good value). soft_limit: the fraction of a
    // limited axis' range, at each end, in which the axis stiffens toward its end (a soft stop instead of a wall that
    // the solver slams into and then turns something else; 0.25 is a good value).
    double twist_stiffness;
    double soft_limit;
} FbikParams;

typedef struct FbikResult {
    int iterations;
    double pin_error;        // the largest distance of a pinned point from its place, meters (and of a floor crossed)
    double pin_rot_error;    // the largest angle of a pinned orientation, radians
    double goal_error;       // the largest distance of a goal's point from its place (goals of weight 1 or more: a hint
                             // with less weight is not expected to arrive)
    double com[3];           // the center of mass (when the joints have mass)
    int limited;             // how many times a limit held a joint back
} FbikResult;

// A joint with nothing set but the identity: no parent, stiffness 1, no limit, no mass.
void fbik_joint_init(FbikJoint* j);
// Solves in place: the joints' pos and rot become the solved pose. False when there is nothing to solve (no joints,
// a tree that is not parents first, no effector).
bool fbik_solve(FbikJoint* joints, int n, const FbikEffector* effectors, int count, const FbikParams* params, FbikResult* result);
// The center of mass of the joints as they are (false without mass).
bool fbik_center_of_mass(const FbikJoint* joints, int n, double com[3]);
// The three angles of a joint's limit (flexion, abduction, twist) for its orientation and its parent's.
void fbik_limit_angles(const FbikJoint* j, const double parent_rot[4], double out[3]);

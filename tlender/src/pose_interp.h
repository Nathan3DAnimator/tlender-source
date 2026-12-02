// Correctives by pose (plan item I22): the Pose Interpolator and the corrective shape made in the pose.
//
// Pose Interpolator: a set of poses of a few driver bones (their local rotations), each driving one shape key of a
// mesh. At every evaluation the current rotations are compared with the stored poses by radial basis functions (a
// Gaussian of the rotation distance, solved so that each key is exactly 1 at its own pose and 0 at the others; a
// neutral pose, without a key, holds everything at 0 there). A corrective is therefore on only around its pose, and
// the passage between poses is smooth. The interpolators live with the rig's data (RigData: drivers, constraints),
// by mesh object; the driver bones are the ones of the armature that deforms that object.
//
// Corrective made in the pose: with the character posed, a mesh sculpted as the pose should look is turned into a
// shape key by undoing the pose's deformation at each vertex (the key is applied before the Armature modifier, so the
// posed change has to be taken back to the rest shape). With the key at 1 in that pose the mesh is the sculpted one.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "armature.h"
#include "math3d.h"
#include "shapekey.h"

struct Scene;

#define TL_POSE_INTERP_DRIVERS 8
#define TL_POSE_INTERP_NAME 64
#define TL_POSE_INTERP_POSES 64

typedef struct PoseInterpPose {
    char name[TL_POSE_INTERP_NAME];
    char key[TL_SHAPEKEY_NAME_LEN];          // the shape key it drives; "": none (a neutral pose)
    float q[TL_POSE_INTERP_DRIVERS][4];      // the driver bones' local rotations at the pose (w, x, y, z)
    bool enabled;
    float weight;                            // runtime: the last result (shown in the panel)
} PoseInterpPose;

typedef struct PoseInterp {
    int object;                              // the mesh object whose shape keys it drives
    char name[TL_POSE_INTERP_NAME];
    char bones[TL_POSE_INTERP_DRIVERS][TL_BONE_NAME_LEN];
    int bone_count;
    PoseInterpPose* poses;
    int pose_count, pose_cap;
    float radius;                            // the Gaussian's width, radians (how far around a pose its key stays on)
    bool enabled;
    // runtime: the solved system (pose_count x pose_count), for the poses it was solved with
    float* solve;
    uint64_t solve_key;
    int solve_n;
} PoseInterp;

// --- Data (in Scene.rig) ---------------------------------------------------------------------------------------
int pose_interp_add(struct Scene* s, int object, const char* name); // index, -1
void pose_interp_remove(struct Scene* s, int index);
int pose_interps_of(const struct Scene* s, int object, int* out, int cap);
bool pose_interp_add_bone(struct Scene* s, int index, const char* bone);
void pose_interp_remove_bone(struct Scene* s, int index, int bone);
// A pose from the driver bones as they are now. key "": a neutral pose. Returns the pose's index, -1.
int pose_interp_add_pose(struct Scene* s, int index, const char* name, const char* key);
// A neutral pose with every driver bone at rest (no rotation), whatever the pose now. Returns its index, -1.
int pose_interp_add_neutral(struct Scene* s, int index);
void pose_interp_remove_pose(struct Scene* s, int index, int pose);
// The pose takes the driver bones' rotations as they are now.
bool pose_interp_update_pose(struct Scene* s, int index, int pose);
// The driver bones' local rotations now (bone_count quaternions). false: the object has no armature or a bone is gone.
bool pose_interp_read(const struct Scene* s, const PoseInterp* pi, float (*q)[4]);
// The weights of the poses for the rotations q (pose_count values, each clamped to 0..1). false: nothing to solve.
bool pose_interp_weights(PoseInterp* pi, const float (*q)[4], float* out);
// Every enabled interpolator sets the values of the keys it drives (scene_evaluate calls it once the rig ran).
void pose_interp_evaluate(struct Scene* s);
// Upkeep, called by rig.c
void pose_interps_free(PoseInterp* list, int count);
bool pose_interps_copy(PoseInterp** dst, int* dst_count, const PoseInterp* src, int count);
void pose_interp_free_runtime(PoseInterp* pi);

// --- Corrective made in the pose -----------------------------------------------------------------------------------
// target: vert_count positions in the mesh object's space, the shape the deformed mesh should have in the current
// pose. Makes (or rewrites) the shape key `name` on the object's mesh so that, with that key at 1 and the other keys
// as they are, the deformation gives target. The key is left at value 1. *max_err (may be NULL): the largest distance
// left between the result and target. Returns the key's index, -1 (no mesh, Edit Mode key, memory).
int corrective_from_posed(struct Scene* s, int object, const vec3* target, const char* name, float* max_err);

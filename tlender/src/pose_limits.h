// A pose kept inside the rig's own limits: a bone's Limit Location and Limit Rotation constraints in Local Space (how
// rigs set them: a face panel's sliders, an eye's aim control, a jaw, a finger) applied to its channels themselves, as
// the rig would clamp them when it evaluates. The retarget and the face map write keys through it, so no key goes past
// a limit (a curve past it is a stretch where nothing moves) and what is under a clamped bone makes up for it.
// Other owner spaces (World, Pose, Local with Parent, Custom) are left to the rig's evaluation.
#pragma once
#include "armature.h"

// The rig sets the bone's pose by a constraint that is not a limit (IK, Copy Rotation, Child Of...): left to the rig.
bool pose_bone_rig_driven(const Bone* b);
// The bone has an enabled Limit Location or Limit Rotation in Local Space.
bool pose_limit_has(const Armature* a, int bone);
// The bone's channels (loc, quat) clamped to its local limits, as Blender's loclimit / rotlimit (Euler angles in the
// constraint's order, Blender 4.2's wrapped angles when the constraint says so; a partial influence moves that part of
// the way). Returns whether a channel changed. armature_update is the caller's.
bool pose_limit_bone(Armature* a, int bone);
// Blender's Affect Transform (constraintTransLim / RotLim / SizeLim): what G/R/S and the gizmo write stopped at the
// bone's Limit Location / Rotation / Scale in Local Space that have it on, at full strength whatever the influence, so
// the channel never goes past the limit (moving back answers at once). armature_update is the caller's.
bool pose_limit_transform(Armature* a, int bone);
// A constraint with Affect Transform on that clamps something (enabled, a Limit Location / Rotation / Scale with an
// axis), whatever its space.
bool limit_transform_takes(const BoneConstraint* c);
// That constraint on the channels given (the rotation as a quaternion, its Euler order `order` unless the constraint
// sets one): the objects' share of Affect Transform (xform.c). Returns whether a channel changed.
bool limit_transform_channels(const BoneConstraint* c, vec3* loc, float q[4], vec3* scale, int order);
// Every limited bone of the armature clamped, parents first; a bone under a clamped one is turned back to the
// orientation (armature space) it had, at the place its parent now puts it, so it makes up for what its parent could
// not do (bones the rig drives by other constraints are left to them). Updates the armature. Returns the bones clamped.
int pose_limits_apply(Armature* a);

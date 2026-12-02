// The reference pose of a character (plan item AM2): which pose the rig rests in (T, A or another) and, for every role
// of its character definition (charmap.h), the orientation its bone has in the canonical T pose: arms straight along
// X, legs straight down, the rest as the rig rests. Those orientations are what a solver and a retarget compare a
// pose with, whatever pose the rig was built in; "Put in T pose" and "Put in A pose" pose the rig from them.
//
// Conventions (Blender's): the character faces -Y, +X is its left, +Z is up.
// Pure (no ImGui, no Scene); nothing in the evaluation of an armature reads any of this.
#pragma once
#include "charmap.h"

const char* charpose_name(int rest_pose); // msgid (CharRestPose)

// How far each upper arm (left, right) points below the horizontal in the rest pose, in degrees (negative: above),
// and the pose that is: T up to 20 degrees, A up to 65, else another. CRP_UNKNOWN when no upper arm is mapped.
int charpose_detect(const Armature* a, const CharMap* m, float angle_deg[2]);

// The orientation (armature space, a quaternion w x y z) of the role's skeleton bone in the canonical pose with the
// arms arm_down_deg below the horizontal (0: the T pose, 45: the A pose). false when the role has no bone.
bool charpose_role_target(const Armature* a, const CharMap* m, int role, float arm_down_deg, float out[4]);

// Measures the rest pose and stores it and every role's canonical (T pose) orientation in the map. Returns how many
// roles got one.
int charpose_update(const Armature* a, CharMap* m);

// Poses the rig in the reference pose: every mapped role's bone (its FK control in a control rig) takes its canonical
// orientation, the arms arm_down_deg below the horizontal. Bones without a role stay as they are. Returns how many
// bones were posed. The caller evaluates the armature (or the scene) afterwards.
int charpose_apply(Armature* a, const CharMap* m, float arm_down_deg);

// The rotation of a bone's pose matrix as a quaternion (the scale taken out); and of its rest matrix.
void charpose_bone_rotation(const Bone* b, bool rest, float out[4]);
// Gives the bone posed for a role (charmap_control) the armature-space rotation q for the role's SKELETON bone: the
// control turns by the same amount the skeleton bone has to. The armature must be up to date (armature_update).
void charpose_set_role_rotation(Armature* a, const CharMap* m, int role, const float q[4]);
// The mapped roles ordered so that a role's bone comes after the bones above it in the armature; returns how many.
int charpose_roles_by_depth(const Armature* a, const CharMap* m, int* out);

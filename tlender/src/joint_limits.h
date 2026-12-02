// Joint limits and masses of a character (plan item AM3), on top of its character definition (charmap.h) and its
// reference pose (pose_ref.h).
//
// Limits: each role's joint is measured against the canonical T pose, as the rotation of its bone relative to the
// bone of the role above it, split in three angles: flexion about the joint's bend axis (a knee and an elbow only bend
// one way: 0 to about 150 degrees), abduction about the other axis, and twist about the bone. A preset gives a human
// its ranges by role; each range can be edited. Clamping a pose brings every joint inside its range and changes
// nothing else. The limits are data of the map: no evaluation reads them (the IK solver's own limits, Bone.ik_min /
// ik_max, are another thing and stay as they are).
//
// Masses: the share of the body's mass each role carries (a preset by role from the anthropometric tables, or from
// the volume of the mesh each bone deforms) and where along the bone its center is. The center of mass of a pose
// comes from them (the plan's I17 reuses it).
//
// Conventions (Blender's): the character faces -Y, +X is its left, +Z is up. Angles in radians.
// Pure (no ImGui, no Scene).
#pragma once
#include "charmap.h"
#include "mesh.h"

enum { CLIM_FLEX = 0, CLIM_ABDUCT = 1, CLIM_TWIST = 2 };

// The human preset of a role's joint (radians); false for a role without limits (hips, root, eyes, jaw, twist bones).
bool charlimit_preset(int role, float mn[3], float mx[3]);
// Gives every mapped role its preset range. Returns how many roles got limits.
int charlimit_preset_human(CharMap* m);
// The three angles of a role's joint in the armature's current pose (armature_update first). false when the role has
// no bone or nothing above it to be measured against.
bool charlimit_angles(const Armature* a, const CharMap* m, int role, float out[3]);
// The joints outside their range: the role and by how much each angle is out (0 when inside). Returns how many (at
// most cap written; roles and excess may be NULL to count).
int charlimit_check(const Armature* a, const CharMap* m, int* roles, float (*excess)[3], int cap);
// Brings every joint inside its range, the bones above first: the pose channels of the bones posed (the FK controls
// in a control rig) change, nothing else. Returns how many joints were changed (0: the pose was already inside).
int charlimit_clamp(Armature* a, const CharMap* m);

// --- Masses -----------------------------------------------------------------------------------------------------------------
// The role whose mass a role's volume counts for: itself for the body's segments (hips, spine, chest, head, upper
// arm, forearm, hand, thigh, shin, foot), the hand for fingers, the foot for the toe, the limb bone for a twist bone,
// the head for the neck, jaw and eyes, the chest for the clavicle. CR_NONE for the root.
int charmass_segment(int role);
// The preset: each segment's share of the body mass and where its center is along the bone (0 its joint, 1 the next
// joint). Segments without a bone give their share to the nearest mapped segment above. Returns how many roles have mass.
int charmass_preset_human(CharMap* m);
// Adds to vol[CR_COUNT] the volume of a mesh that each role's segment deforms: every triangle's signed volume shared
// between the bones of its vertices by their weights (the groups named after the armature's bones).
void charmass_mesh_volumes(const Armature* a, const CharMap* m, const Mesh* mesh, double* vol);
// The masses from those volumes (uniform density): each segment's share of the total. false (nothing changed) when
// the total volume is not positive. The centers along the bones stay as they were (the preset's when there were none).
bool charmass_from_volumes(CharMap* m, const double* vol);
// The center of mass of the armature's current pose, armature space, and the total mass counted (the roles with a
// bone). false when no mapped role has mass.
bool charmap_center_of_mass(const Armature* a, const CharMap* m, vec3* com, float* total);

// --- For a solver (fbik.h, plan item AM4) ---------------------------------------------------------------------------------
// The frame a role's joint is measured in: the role it is measured against, the canonical orientations of the two
// bones and the bone's line, the bend axis and the side axis in the T pose (armature space, orthonormal). false when
// the joint cannot be measured (no bone, nothing above it).
typedef struct CharJointFrame {
    int parent_role;
    float ref[4], parent_ref[4];
    vec3 d, a, b;
} CharJointFrame;
bool charlimit_joint_frame(const Armature* a, const CharMap* m, int role, CharJointFrame* out);
// Gives a role's joint the three angles (flexion, abduction, twist; radians, not clamped): the bone posed for the
// role turns to them, the rest of the pose stays. The armature must be up to date; evaluate it afterwards. false when
// the joint cannot be measured.
bool charlimit_set_angles(Armature* a, const CharMap* m, int role, const float ang[3]);

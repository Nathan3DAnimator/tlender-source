// X-axis symmetry of armatures, as Blender's: the pairs of bones by name (.L/.R...), X-Axis Mirror in Edit Mode, Pose
// Mode's X mirror (with Relative), Symmetrize, Auto-Name Left/Right and Flip Names. The pose of a bone's mirror is exact
// even when the rest poses of the pair are not mirror images of each other (the channel rule of Blender then fails).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "armature.h"
#include "scene.h"

// Pairs and rest symmetry of an armature. pair[b] is the bone's mirror: another bone, b itself for a central bone
// (no side in its name) or -1 when the name has a side but the other bone doesn't exist. conv[b] (3x3, column major)
// turns a pose channel of b into the channel of pair[b]: loc' = C loc, R' = C R C^T (C = rest'^T * X flip * rest, the
// rotation parts). symmetric[b]: C is the X flip itself, so Blender's channel rule holds (loc x, quaternion y and z
// change sign) and the scale stays.
typedef struct ArmMirrorMap {
    int count;
    int* pair;
    uint8_t* symmetric;
    float (*conv)[9];
    // cache key (armature_mirror_map)
    const Armature* arm;
    uint32_t revision;
    uint64_t hash;
} ArmMirrorMap;

void arm_mirror_map_build(ArmMirrorMap* m, const Armature* a);
void arm_mirror_map_free(ArmMirrorMap* m);
// The map of an armature, kept in a small cache (rebuilt when its revision, names or rest pose change). The pointer
// stays valid until the next call with another armature. Main thread only.
const ArmMirrorMap* armature_mirror_map(const Armature* a);
// Joints / rest pose of the pair are mirror images (within 1e-4).
bool arm_mirror_rest_symmetric(const Bone* a, const Bone* b);

// The channel of the mirror of bone `from` for its channel (loc, quat w x y z, scale): the exact conversion through
// the rests (Blender's rule for symmetric pairs). quat comes out in the hemisphere of hint (the mirror's current
// quaternion, NULL: any).
void arm_mirror_channel(const ArmMirrorMap* m, int from, vec3* loc, float quat[4], vec3* scale, const float* hint);

// --- Edit Mode -------------------------------------------------------------------------------------------------------
// X-Axis Mirror after a transform: the mirror of every bone with a moved joint (moved[b]: 1 head, 2 tail) takes the
// mirrored joints, roll and envelope (Blender's transform_armature_mirror_update). When both bones of a pair moved,
// prefer (the active bone) wins, else the one with the lower index. Connected neighbors of the mirror follow.
void armature_edit_mirror_update(Armature* a, const uint8_t* moved, int prefer);
// The mirrors of the selected bones (and of the selected joints in Edit Mode) get selected too. Returns how many.
int armature_select_mirrored(Armature* a, bool edit);
// Extrude with X-Axis Mirror: armature_extrude, plus the mirrored extrusion from the mirror of each selected tail
// whose own tail isn't selected (named as the mirror of the new bone). forked (Blender's Extrude Forked, Shift+E):
// every selected tail grows a "_L" bone and its mirrored "_R" bone; only the "_L" ones end up selected, their mirrors
// follow through the X-Axis Mirror of the move that comes next. Returns the number of bones added.
int armature_extrude_mirrored(Armature* a, bool forked);
// A free pair of names "base.L"/"base.R" (or the side the name has), numbered (.001...) until both are unused.
void armature_pair_names(const Armature* a, const char* name, char* out, char* out_mirror);
// Blender's Symmetrize: every selected bone with a side in its name creates or updates its mirror: mirrored joints and
// roll, the parent's mirror (else the same central parent), connection, deform, envelope, constraints (targets and
// poles mirrored, limits flipped, IK pole angle), shape, color, collections and locks. When both bones of a pair are
// selected the source is on -X (direction -1, Blender's default) or +X (+1). The results get selected. Returns the
// number of bones created or updated.
int armature_symmetrize(Armature* a, int direction);
// Same, with the scene: a custom shape object with a mirrored name (WGT-hand.L -> WGT-hand.R) is used on the mirror.
int armature_symmetrize_ex(const Scene* s, Armature* a, int direction);
// A constraint as it is on the mirrored bone: target and pole mirrored by name (when that bone exists), limits flipped.
void bone_constraint_mirror(const Armature* a, BoneConstraint* c);

// --- Names -----------------------------------------------------------------------------------------------------------
// Blender's bone_autoside_name for the X axis: ".L" on +X, ".R" on -X by the head (by the tail when the head is on the
// axis), an old .L/.R removed first. False (out = name) for a bone on the axis.
bool bone_autoside_name(const char* name, float head_x, float tail_x, char* out, int cap);
// Renames a bone and everything that names it (Blender's ED_armature_bone_rename): constraints, vertex groups of the
// meshes it deforms, bone parents of objects, curves of the actions its armature objects use.
void scene_bone_rename(Scene* s, Armature* a, int bone, const char* name);
// Auto-Name Left/Right on the selected bones. Returns how many were renamed.
int scene_bones_autoname(Scene* s, Armature* a);
// Flip Names: the selected bones take their mirrored names (a selected pair swaps them). Returns how many.
int scene_bones_flip_names(Scene* s, Armature* a);

// --- B-Bones ----------------------------------------------------------------------------------------------------------
// The pose (or rest) values of a B-Bone as they are on its mirror: curve X and the rolls change sign (Blender's
// pose_mirror for bbone_curveinx / rollin...). A B-Bone property flips sign on the mirror (curve X, rolls).
void bbone_curve_mirror(BBoneCurve* c);
bool bbone_prop_flips(const char* prop);

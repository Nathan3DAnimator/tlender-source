// The library of source skeletons (plan item AM14): the joints of the skeletons motion usually comes in, each with the
// role it has in a character definition (charmap.h), so that a clip of any of them retargets onto any mapped rig
// without guessing: Kimodo's SOMA (30 joints), SMPL and SMPL-X, Mixamo, the Unreal Engine 5 mannequin and the CMU
// motion capture BVH files.
//
// These are tables of NAMES written here (the joint names and the hierarchy of each skeleton are public facts); no
// file, model or weight of any of them is part of Tlender. SMPL and SMPL-X are licensed for research: the tables only
// serve to read files the user already has.
//
// A ready map is exact where the analyzer would have to guess: in SOMA "LeftLeg" is the thigh, in Mixamo it is the
// shin; SMPL names its bones after the joint ("L_Knee" is the shin).
//
// One of the optional pose and motion tools (rule 15.0 of the plan). Pure (no ImGui, no Scene).
#pragma once
#include "charmap.h"

// SKL_RGBMOCAP52 and SKL_SOMA77 (plan RG, item RG6): the skeletons of the FBX files the RGB MoCap writes (Humanoid52:
// Mixamo's names without the prefix and three bones per finger; SOMA Native77 of GEM-X: metacarpals and tip joints).
typedef enum SkelLib { SKL_SOMA30 = 0, SKL_SMPL, SKL_SMPLX, SKL_MIXAMO, SKL_UE5, SKL_CMU, SKL_RGBMOCAP52, SKL_SOMA77, SKL_COUNT } SkelLib;

typedef struct SkelLibJoint {
    const char* name;
    int parent; // index in the skeleton's table (parents first), -1: the root
    int role;   // CharRole; CR_NONE: a joint without a role (an end joint, a helper, a second twist bone)
} SkelLibJoint;

const char* skellib_code(int id);   // "soma30", "smpl", "smplx", "mixamo", "ue5", "cmu", "rgbmocap52", "soma77" (the
                                    // JSON beside a BVH names it)
int skellib_from_code(const char* code); // -1
const char* skellib_name(int id);   // as shown: "Kimodo SOMA (30 juntas)"... msgid
const char* skellib_note(int id);   // what to know about it (license, where it comes from). msgid
int skellib_joint_count(int id);
const SkelLibJoint* skellib_joints(int id);

// How well an armature is this skeleton, by its bones' names (case does not matter; a "namespace:" before the name is
// ignored): how many of the skeleton's joints the armature has (returned), how many of those with a role
// (*roles_found of *roles_total), how many of the armature's bones are joints of it (*bones_matched).
int skellib_match(int id, const Armature* a, int* roles_found, int* roles_total, int* bones_matched);
// The library skeleton an armature is: every joint with a role is there, and it is the one that explains most of the
// armature's bones (a tie goes to the skeleton with fewer of its joints missing: Humanoid52 over Mixamo's 65). -1: none.
int skellib_detect(const Armature* a);
// The ready map of the skeleton on the armature: each role gets the bone named in the table (confidence 1, found by
// names, the convention set to the skeleton's code); the reference pose and the class are brought up to date. Returns
// how many roles got a bone (0: the armature has none of the joints; out is then cleared).
int skellib_map(int id, const Armature* a, CharMap* out);
// Builds the skeleton in an armature (emptied first): a bone per joint, named as the table, in the T pose, `height`
// meters tall (0: 1.7) at a person's proportions, facing -Y. For tests, and for the dummy of the test motion.
bool skellib_build(int id, Armature* out, float height);

// The test motion (plan item AM7's preview): the pose of a character at `phase` (0..1) of a step on the spot, with the
// arms swinging, posed by role from the reference pose. The armature must have the map; it is left evaluated.
void skellib_test_pose(Armature* a, const CharMap* m, float phase);
